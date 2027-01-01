/* FATX for Windows - journal des operations en cours : format et reprise. Voir fatx_journal.h. */
#include "fatx_int.h"
#include "fatx_journal.h"

#define BUF   65536u
#define BAD   0xFFFFFFF7u
#define IO(x) do { if (x) return FATX_EIO; } while (0)

typedef struct { uint64_t off; uint8_t *d; int valid; } win;
typedef struct { uint64_t at; uint32_t first, size, last, excess; } trim;   /* last = 0 : fichier vide */
typedef struct {
    fxj *j; win t, u;                           /* fenetres sur la table : parcours, et suivi des chaines */
    uint8_t *ref, *dir, *sec;                   /* clusters designes, un cluster de dossier, une page */
    uint32_t *stack; uint32_t top, cap, steps;
    trim *trims; uint32_t ntrims;
    int src, dst;
} rec;

typedef char fxj_block_size[sizeof(fxj_block) == FXJ_BLOCK ? 1 : -1];

static uint32_t rd(const fxj *j, const uint8_t *p)
{ return j->big_endian ? (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]
                       : (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0]; }
static void wr(const fxj *j, uint8_t *p, uint32_t x)
{ int i; for (i = 0; i < 4; i++) p[j->big_endian ? 3 - i : i] = (uint8_t)(x >> (8 * i)); }
static int ok(const fxj *j, uint32_t c) { return c >= 1 && c <= j->g.clusters; }
static uint64_t off(const fxj *j, uint32_t c) { return j->g.data_off + (uint64_t)(c - 1) * j->g.cluster_size; }
static int get(const uint8_t *m, uint32_t c) { return m[c >> 3] >> (c & 7) & 1; }
static void put(uint8_t *m, uint32_t c) { m[c >> 3] |= (uint8_t)(1u << (c & 7)); }
static uint32_t crc(const uint8_t *p, uint32_t n)
{ uint32_t c = 0xFFFFFFFFu; int k; while (n--) { c ^= *p++; for (k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1))); } return ~c; }
uint32_t fxj_hash(const uint8_t *e) { return crc(e, 44); }

static uint32_t entry(const fxj *j, const uint8_t *q)
{
    uint32_t x;
    if (j->g.entry_size == 4) return rd(j, q);
    x = j->big_endian ? (uint32_t)(q[0] << 8 | q[1]) : (uint32_t)(q[1] << 8 | q[0]);
    return x >= 0xFFF0u ? x | 0xFFFF0000u : x;
}
static int fat(fxj *j, win *w, uint32_t c, uint32_t *x)
{
    uint64_t o = (uint64_t)c * j->g.entry_size, b = o / BUF * BUF;
    if (!w->valid || w->off != b) {
        uint32_t n = j->g.fat_len - b < BUF ? (uint32_t)(j->g.fat_len - b) : BUF;
        w->valid = 0;
        IO(j->io.read(j->io.ctx, FATX_PAGE + b, w->d, n));
        w->off = b; w->valid = 1;
    }
    *x = entry(j, w->d + (o - b));
    return FATX_OK;
}
/* modifie quelques octets d'une page de 4 Ko, qui est aussi un nombre entier de secteurs */
static int patch(rec *r, uint64_t at, const uint8_t *d, uint32_t n)
{
    fxj *j = r->j; uint64_t s = at / j->g.sector * j->g.sector;
    IO(j->io.read(j->io.ctx, s, r->sec, j->g.sector));
    memcpy(r->sec + (at - s), d, n);
    IO(j->io.write(j->io.ctx, s, r->sec, j->g.sector));
    return FATX_OK;
}
static void set(const fxj *j, uint8_t *q, uint32_t x)
{
    if (j->g.entry_size == 4) wr(j, q, x);
    else { q[j->big_endian ? 1 : 0] = (uint8_t)x; q[j->big_endian ? 0 : 1] = (uint8_t)(x >> 8); }
}
static int patch_fat(rec *r, uint32_t c, uint32_t x)
{
    uint8_t q[4]; fxj *j = r->j;
    set(j, q, x);
    return patch(r, FATX_PAGE + (uint64_t)c * j->g.entry_size, q, j->g.entry_size);
}

int fxj_mark(fxj *j, uint32_t c, uint32_t n)
{
    uint32_t a = c >> j->b.shift, z = (c + n - 1) >> j->b.shift; int ch = 0;
    if (!n) return 0;
    for (; a <= z && a < FXJ_REGIONS; a++) if (!get(j->b.regions, a)) { put(j->b.regions, a); ch = 1; }
    return ch;
}
int fxj_commit(fxj *j)
{
    int c = !j->copy;
    j->b.seq++; j->b.crc = 0; j->b.crc = crc((uint8_t *)&j->b, FXJ_BLOCK);
    IO(j->io.write(j->io.ctx, j->data + (uint64_t)c * FXJ_BLOCK, &j->b, FXJ_BLOCK));
    IO(j->io.flush(j->io.ctx));
    j->copy = c; j->last_seq = j->b.seq; j->last_crc = j->b.crc;
    return FATX_OK;
}
int fxj_same(fxj *j)
{
    fxj_block *b = j->io.alloc(j->io.ctx, FXJ_BLOCK); int same; uint32_t k;
    if (!b) return FATX_ENOMEM;
    if (j->io.read(j->io.ctx, j->data + (uint64_t)j->copy * FXJ_BLOCK, b, FXJ_BLOCK)) { j->io.release(j->io.ctx, b); return FATX_EIO; }
    k = b->crc; b->crc = 0;
    same = b->seq == j->last_seq && k == j->last_crc && crc((uint8_t *)b, FXJ_BLOCK) == k;
    j->io.release(j->io.ctx, b);
    return same;
}
static void blank(fxj *j)
{
    uint64_t seq = j->b.seq; uint32_t flags = j->b.flags, mark = j->b.mark;
    memset(&j->b, 0, sizeof j->b);
    j->b.flags = flags; j->b.mark = mark;
    memcpy(j->b.magic, "OFATXJNL", 8);
    j->b.version = 1; j->b.seq = seq; j->b.serial = j->serial; j->b.clusters = j->g.clusters;
    j->b.self = (uint32_t)((j->data - j->g.data_off) / j->g.cluster_size) + 1;
    j->b.shift = 8;                             /* de grandes zones : moins d'ecritures du journal */
    while ((j->g.clusters >> j->b.shift) >= FXJ_REGIONS) j->b.shift++;
}
static int busy(const fxj_block *b)
{
    uint32_t i;
    if (b->move) return 1;
    for (i = 0; i < FXJ_FILES; i++) if (b->files[i]) return 1;
    for (i = 0; i < sizeof b->regions; i++) if (b->regions[i]) return 1;
    return 0;
}
static uint32_t need(const fxj *j) { return (FXJ_SIZE - 1) / j->g.cluster_size + 1; }

/* cherche un fichier a la racine, et une entree libre pour le creer */
static int find(rec *r, const char *name, uint32_t len, uint64_t *slot, uint32_t *first)
{
    fxj *j = r->j; uint32_t c = j->root, i, n = 0;
    *slot = 0; j->dirent = 0;
    for (;;) {
        IO(j->io.read(j->io.ctx, off(j, c), r->dir, j->g.cluster_size));
        for (i = 0; i < j->g.cluster_size / 64; i++, n++) {
            const uint8_t *e = r->dir + i * 64; uint32_t k;
            if (e[0] == 0xFF || e[0] == 0) {
                /* la fin de liste doit rester apres la nouvelle entree */
                if (*slot || n + 1 >= FATX_DIR_MAX) return FATX_OK;
                *slot = off(j, c) + i * 64u;
                if (i + 1 < j->g.cluster_size / 64) k = e[64] == 0xFF || e[64] == 0;
                else { TRY(fat(j, &r->t, c, &k)); k = k == EOC; }
                if (!k) *slot = 0;
                return FATX_OK;
            }
            if (e[0] == DELETED) { if (!*slot) *slot = off(j, c) + i * 64u; continue; }
            if (e[0] != len) continue;
            for (k = 0; k < len && (e[2 + k] | 32) == (name[k] | 32); k++) ;
            if (k == len) { j->dirent = off(j, c) + i * 64u; *first = e[1] & FATX_ATTR_DIR || rd(j, e + 0x30) < FXJ_SIZE ? 0 : rd(j, e + 0x2C); return FATX_OK; }
        }
        TRY(fat(j, &r->t, c, &c));
        if (c == EOC) return FATX_OK;
        if (!ok(j, c) || n > FATX_DIR_MAX * 4) return FATX_ECORRUPT;
    }
}
/* le contenu doit etre d'un seul tenant. *valid : nombre de copies lisibles */
static int load(rec *r, uint32_t first, int *valid)
{
    fxj *j = r->j; uint32_t i, n = need(j), x; int mine = 0; fxj_block *b = (fxj_block *)r->sec;
    *valid = 0;
    if (!ok(j, first) || first + n - 1 > j->g.clusters) return FATX_ENOENT;
    for (i = 0; i < n; i++) { TRY(fat(j, &r->t, first + i, &x)); if (x != (i + 1 < n ? first + i + 1 : EOC)) return FATX_ENOENT; }
    j->data = off(j, first);
    for (i = 0; i < 2; i++) {
        uint32_t k;
        IO(j->io.read(j->io.ctx, j->data + i * FXJ_BLOCK, b, FXJ_BLOCK));
        if (!memcmp(b->magic, "OFATXJNL", 8)) mine = 1;
        k = b->crc; b->crc = 0;
        if (memcmp(b->magic, "OFATXJNL", 8) || b->version != 1 || crc((uint8_t *)b, FXJ_BLOCK) != k || b->serial != j->serial ||
            b->clusters != j->g.clusters || b->self != first || b->shift > 31 || (j->g.clusters >> b->shift) >= FXJ_REGIONS) continue;
        if (!*valid || b->seq > j->b.seq) { j->b = *b; j->copy = (int)i; j->last_seq = b->seq; j->last_crc = k; }
        ++*valid;
    }
    return mine ? FATX_OK : FATX_ENOENT;        /* un fichier de l'utilisateur : ne pas y toucher */
}

static int create(rec *r, uint64_t slot)
{
    fxj *j = r->j; uint32_t n = need(j), c, x, run = 0, first = 0, last = 0, per = j->g.sector / j->g.entry_size; uint8_t e[64]; int i;
    /* toute la chaine dans un secteur de la table : elle est ecrite entierement ou pas du tout */
    for (c = 1; c <= j->g.clusters && !first; c++) {
        TRY(fat(j, &r->t, c, &x));
        if (x) { run = 0; last = c; } else run = c % per ? run + 1 : 1;
        if (run == n) first = c - n + 1;
    }
    if (!slot || !first) return FATX_ENOENT;
    if (last >= n) {                            /* creation interrompue : le contenu est la, il manque l'entree */
        int valid = 0, k = load(r, last - n + 1, &valid);
        if (k && k != FATX_ENOENT) return k;
        if (valid && !busy(&j->b)) { first = last - n + 1; goto name; }
        memset(&j->b, 0, sizeof j->b);
    }
    j->data = off(j, first);
    blank(j);
    for (i = 0; i < 2; i++) TRY(fxj_commit(j));
    IO(j->io.read(j->io.ctx, FATX_PAGE + (uint64_t)(first / per) * j->g.sector, r->sec, j->g.sector));
    for (c = 0; c < n; c++) set(j, r->sec + (first % per + c) * j->g.entry_size, c + 1 < n ? first + c + 1 : EOC);
    IO(j->io.write(j->io.ctx, FATX_PAGE + (uint64_t)(first / per) * j->g.sector, r->sec, j->g.sector));
    IO(j->io.flush(j->io.ctx));
name:
    memset(e, 0xFF, 64);
    e[0] = (uint8_t)(sizeof FXJ_NAME - 1); e[1] = FATX_ATTR_HIDDEN | FATX_ATTR_SYSTEM;
    memcpy(e + 2, FXJ_NAME, e[0]);
    wr(j, e + 0x2C, first); wr(j, e + 0x30, FXJ_SIZE);
    for (i = 0; i < 3; i++) wr(j, e + 0x34 + 4 * i, 1u << 21 | 1u << 16);
    TRY(patch(r, slot, e, 64));
    IO(j->io.flush(j->io.ctx));
    j->dirent = slot;
    return FATX_OK;
}
/* donne le nom actuel a un journal des premieres versions : un seul secteur ecrit, donc fait ou pas fait */
static int rename_old(rec *r, uint64_t slot)
{
    fxj *j = r->j; uint8_t e[44]; uint64_t s = slot / j->g.sector * j->g.sector;
    IO(j->io.read(j->io.ctx, s, r->sec, j->g.sector));
    memset(e, 0xFF, sizeof e);
    e[0] = (uint8_t)(sizeof FXJ_NAME - 1); e[1] = r->sec[slot - s + 1];
    memcpy(e + 2, FXJ_NAME, e[0]);
    TRY(patch(r, slot, e, sizeof e));
    IO(j->io.flush(j->io.ctx));
    return FATX_OK;
}
/* ---------- reprise ---------- */
static int push(rec *r, uint32_t c)
{
    if (r->top == r->cap) {
        uint32_t *n = r->j->io.alloc(r->j->io.ctx, r->cap * 2 * sizeof *n);
        if (!n) return FATX_ENOMEM;
        memcpy(n, r->stack, r->top * sizeof *n); r->j->io.release(r->j->io.ctx, r->stack);
        r->stack = n; r->cap *= 2;
    }
    r->stack[r->top++] = c;
    return FATX_OK;
}
/* un fichier note : sa chaine depasse-t-elle sa taille ? */
static int look(rec *r, uint64_t at, uint32_t first, uint32_t size)
{
    fxj *j = r->j; uint32_t i, k, c = first, x, n = size ? (size - 1) / j->g.cluster_size + 1 : 0; trim *t;
    for (i = 0; i < FXJ_FILES && j->b.files[i] != first; i++) ;
    if (i == FXJ_FILES || r->ntrims == FXJ_FILES) return FATX_OK;
    for (k = 1; k < n; k++) { TRY(fat(j, &r->u, c, &x)); if (!ok(j, x)) return FATX_OK; c = x; }
    TRY(fat(j, &r->u, c, &x));
    if (n ? !ok(j, x) : x != EOC && !ok(j, x)) return FATX_OK;       /* chaine exacte, ou defaut pour chkdsk */
    t = &r->trims[r->ntrims++];
    t->at = at; t->first = first; t->size = size; t->last = n ? c : 0; t->excess = n ? x : first;
    return FATX_OK;
}
static int scan(rec *r)
{
    fxj *j = r->j;
    TRY(push(r, j->root)); put(r->ref, j->root);
    while (r->top) {
        uint32_t c = r->stack[--r->top], i, end = 0;
        for (;;) {
            if (++r->steps > 2 * j->g.clusters + 2) return FATX_ECORRUPT;               /* boucle */
            IO(j->io.read(j->io.ctx, off(j, c), r->dir, j->g.cluster_size));
            for (i = 0; i < j->g.cluster_size / 64; i++) {
                const uint8_t *e = r->dir + i * 64; uint64_t at = off(j, c) + i * 64u; uint32_t f, z;
                if (e[0] == 0xFF || e[0] == 0) { end = 1; break; }
                if (e[0] == DELETED) continue;
                f = rd(j, e + 0x2C); z = rd(j, e + 0x30);
                if (j->b.move && f == j->b.move_first && (f || !z)) {
                    if (at == j->b.move_src && fxj_hash(e) == j->b.move_srchash) r->src = 1;
                    if (at == j->b.move_dst && fxj_hash(e) == j->b.move_dsthash) r->dst = 1;
                }
                if (!ok(j, f)) { if (f) return FATX_ECORRUPT; continue; }
                if (e[1] & FATX_ATTR_DIR) { if (!get(r->ref, f)) TRY(push(r, f)); }
                else if (e[0] <= FATX_NAME_MAX) TRY(look(r, at, f, z));
                put(r->ref, f);
            }
            if (end) break;
            TRY(fat(j, &r->t, c, &c));
            if (c == EOC) break;
            if (!ok(j, c)) return FATX_ECORRUPT;
        }
    }
    return FATX_OK;
}
static int is_cut(const rec *r, uint32_t c, uint32_t *t)
{ uint32_t i; for (i = 0; i < r->ntrims; i++) if (r->trims[i].last == c) { *t = i; return 1; } return 0; }

static int recover(rec *r, fxj_report *p)
{
    fxj *j = r->j; uint32_t i, k, c, x, y; int ch = 0; uint8_t e[64];
    TRY(scan(r));
    /* un fichier present dans les deux dossiers : l'ancienne entree disparait */
    if (r->src && r->dst) {
        e[0] = DELETED; TRY(patch(r, j->b.move_src, e, 1)); p->moves++;
        for (i = k = 0; i < r->ntrims; i++) if (r->trims[i].at != j->b.move_src) r->trims[k++] = r->trims[i];
        r->ntrims = k;
    }
    /* le meme fichier vu par deux entrees : ne pas y toucher */
    for (i = 0; i < r->ntrims; i++) for (k = 0; k < r->ntrims; k++) if (i != k && r->trims[i].first == r->trims[k].first) return FATX_ECORRUPT;
    /* les clusters en trop deviennent des clusters perdus : d'abord noter leur zone */
    for (i = 0; i < r->ntrims; i++)
        for (c = r->trims[i].excess, k = 0; ok(j, c) && k <= j->g.clusters; k++) { ch |= fxj_mark(j, c, 1); TRY(fat(j, &r->u, c, &c)); }
    if (ch) TRY(fxj_commit(j)); else IO(j->io.flush(j->io.ctx));

    /* clusters designes par la table hors des zones notees, puis par les chaines vivantes de ces zones */
    for (c = 1; c <= j->g.clusters; c++) {
        if (get(j->b.regions, c >> j->b.shift)) continue;
        TRY(fat(j, &r->t, c, &x));
        if (ok(j, x) && !is_cut(r, c, &k)) put(r->ref, x);
    }
    for (i = 0; i < r->ntrims; i++) {
        trim *t = &r->trims[i];
        if (t->last) TRY(patch_fat(r, t->last, EOC));
        else { r->ref[t->first >> 3] &= (uint8_t)~(1u << (t->first & 7)); wr(j, e, 0); TRY(patch(r, t->at + 0x2C, e, 4)); }
        p->trimmed++;
    }
    r->t.valid = r->u.valid = 0;
    if (r->ntrims) IO(j->io.flush(j->io.ctx));
    for (c = 1; c <= j->g.clusters; c++) {
        if (!get(j->b.regions, c >> j->b.shift)) { c |= (1u << j->b.shift) - 1; continue; }
        if (!get(r->ref, c)) continue;
        for (y = c;;) { TRY(fat(j, &r->u, y, &x)); if (!ok(j, x) || get(r->ref, x)) break; put(r->ref, x); if (!get(j->b.regions, x >> j->b.shift)) break; y = x; }
    }
    /* liberer ce que rien ne designe */
    for (c = 1; c <= j->g.clusters; ) {
        uint32_t per = j->g.sector / j->g.entry_size, a = c / per * per, z = a + per; int w = 0;
        if (!get(j->b.regions, c >> j->b.shift)) { c = ((c >> j->b.shift) + 1) << j->b.shift; continue; }
        IO(j->io.read(j->io.ctx, FATX_PAGE + (uint64_t)a * j->g.entry_size, r->sec, j->g.sector));
        for (; c < z && c <= j->g.clusters && get(j->b.regions, c >> j->b.shift); c++) {
            uint8_t *q = r->sec + (c - a) * j->g.entry_size;
            x = entry(j, q);
            if (!x || x == BAD || get(r->ref, c)) continue;
            memset(q, 0, j->g.entry_size); w = 1; p->freed++;
        }
        if (w) IO(j->io.write(j->io.ctx, FATX_PAGE + (uint64_t)a * j->g.entry_size, r->sec, j->g.sector));
    }
    IO(j->io.flush(j->io.ctx));
    blank(j);
    return fxj_commit(j);
}

/* Chaine de la racine coupee : rien n'est ecrit. Ses clusters peuvent sembler libres dans la table, et le journal
   prendrait leur place. */
static int root_ok(rec *r)
{
    fxj *j = r->j; uint32_t c = j->root, n;
    for (n = 0; n <= FATX_DIR_MAX; n++) { TRY(fat(j, &r->t, c, &c)); if (c == EOC) return FATX_OK; if (!ok(j, c)) break; }
    return FATX_ECORRUPT;
}

enum { FOR_USE, REPAIRED, PROVES };       /* a quoi sert l'ouverture */
static int open_inner(rec *r, uint64_t size, uint32_t sector, fxj_report *p, int mode)
{
    fxj *j = r->j; uint8_t *h = r->sec; uint64_t slot, unused; uint32_t first = 0, spc; int valid, e;
    IO(j->io.read(j->io.ctx, 0, h, FATX_PAGE));
    if (fatx_masked(h)) h += fatx_masked(h);
    if (!memcmp(h, "XTAF", 4)) j->big_endian = 1; else if (memcmp(h, "FATX", 4)) return FATX_EFORMAT;
    j->serial = rd(j, h + 4); spc = rd(j, h + 8); j->root = rd(j, h + 12);
    if (fatx_geometry(size - size % sector, sector, spc, &j->g) || !ok(j, j->root)) return FATX_EFORMAT;
    r->dir = j->io.alloc(j->io.ctx, j->g.cluster_size);
    if (!r->dir) return FATX_ENOMEM;
    if (mode != REPAIRED && (e = root_ok(r)) != 0) { p->root = e == FATX_ECORRUPT; return e; }
    TRY(find(r, FXJ_NAME, sizeof FXJ_NAME - 1, &slot, &first));
    if (mode == PROVES) {
        /* une seule copie ne suffit pas : decalee de 4 Kio, la seconde tomberait a la place de la premiere */
        if (!j->dirent) return FATX_ENOENT;
        TRY(load(r, first, &valid));
        return valid == 2 ? FATX_OK : FATX_ENOENT;
    }
    if (mode == REPAIRED) {
        if (!j->dirent) return FATX_OK;
        e = load(r, first, &valid);
        if (e == FATX_ENOENT || (!e && (!valid || !(j->b.flags & FXJ_DAMAGED)))) return FATX_OK;
        if (e) return e;
        j->b.flags &= ~FXJ_DAMAGED;
        return fxj_commit(j);
    }
    if (!j->dirent && !j->io.write) return FATX_EROFS;
    /* avant la premiere ecriture, ce que le montage precedent a laisse dans le cache du disque */
    if (!j->dirent) {
        IO(j->io.flush(j->io.ctx));
        TRY(find(r, FXJ_OLD_NAME, sizeof FXJ_OLD_NAME - 1, &unused, &first));
        if (j->dirent) {
            e = load(r, first, &valid);
            if (!e) e = rename_old(r, j->dirent);
            else if (e == FATX_ENOENT) j->dirent = 0;   /* un fichier de l'utilisateur */
            if (e && e != FATX_ENOENT) return e;
            memset(&j->b, 0, sizeof j->b);
        }
    }
    if (!j->dirent) return create(r, slot);
    TRY(load(r, first, &valid));                /* un autre fichier du meme nom : pas de journal */
    if (!j->io.write && (!valid || busy(&j->b))) return FATX_EROFS;
    if (!valid) {                               /* les deux copies illisibles : tout le volume est a regarder */
        blank(j); memset(j->b.regions, 0xFF, sizeof j->b.regions); p->damaged = 1;
    }
    if (!busy(&j->b)) return FATX_OK;
    p->ran = 1;
    IO(j->io.flush(j->io.ctx));
    r->cap = 64;
    r->stack = j->io.alloc(j->io.ctx, r->cap * sizeof *r->stack);
    r->ref = j->io.alloc(j->io.ctx, j->g.clusters / 8 + 1);
    r->trims = j->io.alloc(j->io.ctx, FXJ_FILES * sizeof *r->trims);
    if (!r->stack || !r->ref || !r->trims) return FATX_ENOMEM;
    memset(r->ref, 0, j->g.clusters / 8 + 1);
    e = recover(r, p);
    return e == FATX_ENOENT ? FATX_ECORRUPT : e;
}
static int open_any(fxj *j, const fatx_io *io, uint64_t size, uint32_t sector, fxj_report *p, int mode)
{
    rec r; int e = FATX_ENOMEM; void *m[7]; int i;
    memset(j, 0, sizeof *j); memset(&r, 0, sizeof r); memset(p, 0, sizeof *p);
    j->io = *io; r.j = j;
    if ((sector != 512 && sector != 4096) || size < 3 * FATX_PAGE) return FATX_EFORMAT;
    r.t.d = io->alloc(io->ctx, BUF); r.u.d = io->alloc(io->ctx, BUF); r.sec = io->alloc(io->ctx, FATX_PAGE);
    if (r.t.d && r.u.d && r.sec) e = open_inner(&r, size, sector, p, mode);
    m[0] = r.t.d; m[1] = r.u.d; m[2] = r.sec; m[3] = r.dir; m[4] = r.stack; m[5] = r.ref; m[6] = r.trims;
    for (i = 0; i < 7; i++) if (m[i]) io->release(io->ctx, m[i]);
    return e;
}
int fxj_open(fxj *j, const fatx_io *io, uint64_t size, uint32_t sector, fxj_report *p) { return open_any(j, io, size, sector, p, FOR_USE); }
static int once(const fatx_io *io, uint64_t size, uint32_t sector, int mode)
{
    fxj_report p; int e; fxj *j = io->alloc(io->ctx, sizeof *j);
    if (!j) return FATX_ENOMEM;
    e = open_any(j, io, size, sector, &p, mode);
    io->release(io->ctx, j);
    return e;
}
int fxj_repaired(const fatx_io *io, uint64_t size, uint32_t sector) { return once(io, size, sector, REPAIRED); }
int fxj_proves(const fatx_io *io, uint64_t size, uint32_t sector) { return once(io, size, sector, PROVES) == FATX_OK; }
