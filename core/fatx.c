/* FATX for Windows - volume, fichiers et dossiers.
 *
 * Regle de surete : une structure n'est referencee qu'apres avoir ete ecrite ET videe sur
 * le disque ; une structure n'est liberee qu'apres disparition de sa derniere reference.
 * fx_barrier() separe les etapes. Entre deux barrieres, l'ordre reel est indifferent. */
#include "fatx_int.h"

/* ---------- octets ---------- */
uint32_t fx_rd32(const fatx_vol *v, const uint8_t *p)
{
    return v->big_endian ? (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]
                         : (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
}
void fx_wr32(const fatx_vol *v, uint8_t *p, uint32_t x)
{
    int i;
    for (i = 0; i < 4; i++) p[v->big_endian ? 3 - i : i] = (uint8_t)(x >> (8 * i));
}

/* ---------- E/S ---------- */
static int dev_write(fatx_vol *v, uint64_t off, const void *buf, size_t len)
{
    if (v->readonly || v->failed) return FATX_EROFS;
    /* apres une erreur, l'etat du disque est inconnu : plus aucune ecriture */
    if (v->io.write(v->io.ctx, off, buf, len)) { v->failed = 1; return FATX_EIO; }
    return FATX_OK;
}
static int dev_read(fatx_vol *v, uint64_t off, void *buf, size_t len)
{ return v->io.read(v->io.ctx, off, buf, len) ? FATX_EIO : FATX_OK; }

/* E/S de longueur et position quelconques, lecture-modification-ecriture aux bords */
int fx_rw(fatx_vol *v, uint64_t off, void *buf, uint32_t len, int write)
{
    uint8_t *p = buf, *tmp = v->pages_mem + FATX_NPAGES * FATX_PAGE;   /* pile noyau limitee */
    uint32_t s = v->g.sector;
    if (off > v->size || len > v->size - off) return FATX_ECORRUPT;
    while (len) {
        uint32_t in = (uint32_t)(off % s), n;
        if (!in && len >= s) {
            n = len / s * s;
            TRY(write ? dev_write(v, off, p, n) : dev_read(v, off, p, n));
        } else {
            n = s - in < len ? s - in : len;
            TRY(dev_read(v, off - in, tmp, s));
            if (write) { memcpy(tmp + in, p, n); TRY(dev_write(v, off - in, tmp, s)); }
            else memcpy(p, tmp + in, n);
        }
        off += n; p += n; len -= n;
    }
    return FATX_OK;
}

/* ---------- table d'allocation (cache de pages) ---------- */
static int page_sync(fatx_vol *v, fatx_page *p)
{
    uint32_t unit = v->g.sector == 4096 ? 8 : 1, i, j, m = unit == 8 ? 0xFF : 1;
    for (i = 0; i < 8; i = j) {
        j = i + unit;
        if (!(p->dirty & m << i)) continue;
        while (j < 8 && p->dirty & m << j) j += unit;
        TRY(dev_write(v, p->off + i * 512u, p->data + i * 512u, (j - i) * 512u));
    }
    p->dirty = 0;
    return FATX_OK;
}
static int page_get(fatx_vol *v, uint64_t off, fatx_page **out)
{
    uint32_t i; fatx_page *lru = &v->page[0];
    for (i = 0; i < FATX_NPAGES; i++) {
        fatx_page *p = &v->page[i];
        if (p->used && p->off == off) { p->used = ++v->tick; *out = p; return FATX_OK; }
        if (p->used < lru->used) lru = p;
    }
    if (lru->used) TRY(page_sync(v, lru));
    lru->used = 0;
    TRY(dev_read(v, off, lru->data, FATX_PAGE));
    lru->off = off; lru->used = ++v->tick; *out = lru;
    return FATX_OK;
}
/* les marqueurs 16 bits (0xFFF0..0xFFFF) sont etendus a 32 bits */
int fx_fat_get(fatx_vol *v, uint32_t c, uint32_t *next)
{
    uint64_t o = (uint64_t)c * v->g.entry_size; fatx_page *p; const uint8_t *q;
    if (c > v->g.clusters) return FATX_ECORRUPT;
    TRY(page_get(v, FATX_PAGE + o / FATX_PAGE * FATX_PAGE, &p));
    q = p->data + o % FATX_PAGE;
    if (v->g.entry_size == 4) *next = fx_rd32(v, q);
    else {
        *next = v->big_endian ? (uint32_t)(q[0] << 8 | q[1]) : (uint32_t)(q[1] << 8 | q[0]);
        if (*next >= 0xFFF0u) *next |= 0xFFFF0000u;
    }
    return FATX_OK;
}
int fx_fat_set(fatx_vol *v, uint32_t c, uint32_t next)
{
    uint64_t o = (uint64_t)c * v->g.entry_size; fatx_page *p; uint8_t *q;
    if (v->readonly || v->failed) return FATX_EROFS;
    if (c > v->g.clusters) return FATX_ECORRUPT;
    TRY(page_get(v, FATX_PAGE + o / FATX_PAGE * FATX_PAGE, &p));
    q = p->data + o % FATX_PAGE;
    if (v->g.entry_size == 4) fx_wr32(v, q, next);
    else { q[v->big_endian ? 1 : 0] = (uint8_t)next; q[v->big_endian ? 0 : 1] = (uint8_t)(next >> 8); }
    p->dirty |= 1u << (o % FATX_PAGE / 512);
    if (c) fx_mark(v, c, next != 0);
    return FATX_OK;
}
int fx_barrier(fatx_vol *v)
{
    uint32_t i;
    if (v->readonly || v->failed) return FATX_EROFS;
    for (i = 0; i < FATX_NPAGES; i++) if (v->page[i].used && v->page[i].dirty) TRY(page_sync(v, &v->page[i]));
    if (v->io.flush(v->io.ctx)) { v->failed = 1; return FATX_EIO; }
    return FATX_OK;
}
static int chain_next(fatx_vol *v, uint32_t c, uint32_t *next)
{
    TRY(fx_fat_get(v, c, next));
    if (*next == EOC) { *next = 0; return FATX_OK; }
    return fx_valid(v, *next) && *next != c ? FATX_OK : FATX_ECORRUPT;
}

/* ---------- montage ---------- */
uint32_t fx_stamp(fatx_vol *v)
{
    uint16_t t[6] = { 2005, 1, 1, 0, 0, 0 }; int y;
    if (v->io.now) v->io.now(v->io.ctx, t);
    y = t[0] - (v->big_endian ? 1980 : 2000);
    if (y < 0) y = 0;
    if (y > 127) y = 127;
    return (uint32_t)y << 25 | (uint32_t)t[1] << 21 | (uint32_t)t[2] << 16 |
           (uint32_t)t[3] << 11 | (uint32_t)t[4] << 5 | (uint32_t)t[5] / 2;
}
/* date valide strictement superieure a t (sauf saturation) */
static uint32_t after(uint32_t t)
{
    uint32_t s = t & 31, mi = t >> 5 & 63, h = t >> 11 & 31, d = t >> 16 & 31, mo = t >> 21 & 15, y = t >> 25;
    if (++s > 29) { s = 0; if (++mi > 59) { mi = 0; if (++h > 23) { h = 0; if (++d > 28) { d = 1; if (++mo > 12) { mo = 1; if (y < 127) y++; } } } } }
    return y << 25 | mo << 21 | d << 16 | h << 11 | mi << 5 | s;
}
void fatx_unmount(fatx_vol *v)
{
    if (v->used) v->io.release(v->io.ctx, v->used);
    if (v->bounce) v->io.release(v->io.ctx, v->bounce);
    if (v->pages_mem) v->io.release(v->io.ctx, v->pages_mem);
    v->used = v->bounce = v->pages_mem = NULL;
}
static int page_read(void *v, uint64_t off, void *b, uint32_t len) { return dev_read(v, off, b, len); }
static int mount_inner(fatx_vol *v, uint32_t sector)
{
    uint32_t i, c, x; uint8_t *h;
    v->pages_mem = v->io.alloc(v->io.ctx, FATX_PAGE * (FATX_NPAGES + 1));
    if (!v->pages_mem) return FATX_ENOMEM;
    for (i = 0; i < FATX_NPAGES; i++) v->page[i].data = v->pages_mem + i * FATX_PAGE;
    h = v->pages_mem;
    TRY(dev_read(v, 0, h, FATX_PAGE));
    if (!memcmp(h, "XTAF", 4)) v->big_endian = 1;
    else if (memcmp(h, "FATX", 4)) return FATX_EFORMAT;
    v->serial = fx_rd32(v, h + 4);
    v->root = fx_rd32(v, h + 12);
    if (fatx_geometry(v->size, sector, fx_rd32(v, h + 8), &v->g) || !fx_valid(v, v->root)) return FATX_EFORMAT;
    if (fatx_foreign(page_read, v, 0, v->size, h)) return FATX_EFORMAT;          /* ne rien ecrire chez un autre */
    v->used = v->io.alloc(v->io.ctx, v->g.clusters / 8 + 1);
    v->bounce = v->io.alloc(v->io.ctx, v->g.cluster_size > FATX_PAGE ? v->g.cluster_size : FATX_PAGE);
    if (!v->used || !v->bounce) return FATX_ENOMEM;
    memset(v->used, 0, v->g.clusters / 8 + 1);
    v->free_count = v->g.clusters;
    for (c = 1; c <= v->g.clusters; c++) { TRY(fx_fat_get(v, c, &x)); if (x) fx_mark(v, c, 1); }
    fx_mark(v, v->root, 1);
    v->hint = 1;
    return FATX_OK;
}
int fatx_mount(fatx_vol *v, const fatx_io *io, uint64_t size, uint32_t sector, int readonly)
{
    int e;
    memset(v, 0, sizeof *v);
    v->io = *io; v->size = size; v->readonly = readonly;
    if ((sector != 512 && sector != 4096) || size < 3 * FATX_PAGE) return FATX_EINVAL;
    e = mount_inner(v, sector);
    if (e) fatx_unmount(v);
    return e;
}

static uint64_t le64(const uint8_t *p) { uint64_t x = 0; int i = 8; while (i--) x = x << 8 | p[i]; return x; }
int fatx_bitlocker_zones(fatx_reader rd, void *ctx, uint64_t size, uint8_t *s, fatx_zone *z)
{
    static const uint8_t id[16] = { 0x3B, 0xD6, 0x67, 0x49, 0x29, 0x2E, 0xD8, 0x4A, 0x83, 0x99, 0xF6, 0xA3, 0x39, 0xE3, 0xD0, 0x01 };
    const uint8_t *p; int i;
    if (rd(ctx, 0, s, 4096)) return -1;
    if (!memcmp(s + 160, id, 16)) p = s + 176;
    else if (!memcmp(s + 424, id, 16)) p = s + 440;           /* BitLocker To Go */
    else return memcmp(s + 3, "-FVE-FS-", 8) ? 0 : -1;
    for (i = 0; i < 3; i++) {
        z[i].off = le64(p + 8 * i); z[i].len = 65536;
        if (!z[i].off || z[i].off % 4096 || z[i].off >= size || size - z[i].off < z[i].len) return -1;
    }
    /* chaque copie donne aussi la place du debut deplace et son nombre de secteurs */
    for (i = 0; i < 3; i++) {
        if (rd(ctx, z[i].off, s, 4096) || memcmp(s, "-FVE-FS-", 8) || le64(s + 32) != z[0].off || le64(s + 40) != z[1].off || le64(s + 48) != z[2].off) continue;
        z[3].off = le64(s + 56); z[3].len = 65536;             /* 8 Kio aujourd'hui ; de la marge, un cluster ou deux */
        if (!z[3].off) return 3;
        if (z[3].off >= size) return -1;
        if (size - z[3].off < z[3].len) z[3].len = size - z[3].off;
        return 4;
    }
    return -1;
}
int fatx_zones_fit(const fatx_geom *g, const fatx_zone *z, int count)
{
    while (count--) if (z[count].off < g->data_off + g->cluster_size) return 0;
    return 1;
}
/* une entree tient dans un secteur : l'ordre des ecritures n'importe pas, l'en-tete n'est pas encore valide */
static int reserve(fatx_vol *v, uint8_t *b, const fatx_zone *z, int count)
{
    for (; count--; z++) {
        uint64_t c = (z->off - v->g.data_off) / v->g.cluster_size + 1, last = (z->off + z->len - 1 - v->g.data_off) / v->g.cluster_size + 1;
        for (; c <= last && c <= v->g.clusters; c++) {
            uint64_t at = FATX_PAGE + c * v->g.entry_size, page = at - at % FATX_PAGE; uint8_t *e = b + at % FATX_PAGE;
            TRY(dev_read(v, page, b, FATX_PAGE));
            memset(e, 0xFF, v->g.entry_size); e[v->big_endian ? v->g.entry_size - 1 : 0] = 0xF7;
            TRY(dev_write(v, page, b, FATX_PAGE));
        }
    }
    return FATX_OK;
}
int fatx_format(const fatx_io *io, uint64_t size, uint32_t sector, uint32_t spc, int be, uint32_t serial)
{ return fatx_format_around(io, size, sector, spc, be, serial, NULL, 0); }
int fatx_format_around(const fatx_io *io, uint64_t size, uint32_t sector, uint32_t spc, int be, uint32_t serial, const fatx_zone *zones, int count)
{
    fatx_vol v; uint8_t *b; uint64_t o; uint32_t n, len = 65536; int e;
    memset(&v, 0, sizeof v);
    v.io = *io; v.size = size; v.big_endian = be;
    TRY(fatx_geometry(size, sector, spc, &v.g));
    if (!fatx_zones_fit(&v.g, zones, count)) return FATX_EINVAL;
    if (!(b = io->alloc(io->ctx, len))) return FATX_ENOMEM;
    memset(b, 0, len);
    /* 1. invalider l'ancien en-tete ; 2. table et racine ; 3. en-tete valide en dernier */
    if ((e = dev_write(&v, 0, b, FATX_PAGE)) || io->flush(io->ctx)) goto out;
    for (o = 0; o < v.g.fat_len; o += n) {
        n = v.g.fat_len - o < len ? (uint32_t)(v.g.fat_len - o) : len;
        if ((e = dev_write(&v, FATX_PAGE + o, b, n))) goto out;
    }
    memset(b, 0xFF, len);
    for (o = 0; o < v.g.cluster_size; o += n) {
        n = v.g.cluster_size - o < len ? (uint32_t)(v.g.cluster_size - o) : len;
        if ((e = dev_write(&v, v.g.data_off + o, b, n))) goto out;
    }
    memset(b, 0, FATX_PAGE);
    memset(b, 0xFF, v.g.entry_size * 2);              /* entree 1 (racine) = fin de chaine */
    b[be ? v.g.entry_size - 1 : 0] = 0xF8;            /* entree 0 = marqueur de support */
    if ((e = dev_write(&v, FATX_PAGE, b, FATX_PAGE)) || (e = reserve(&v, b, zones, count))) goto out;
    if (io->flush(io->ctx)) { e = FATX_EIO; goto out; }
    memset(b, 0xFF, FATX_PAGE);
    memcpy(b, be ? "XTAF" : "FATX", 4);
    fx_wr32(&v, b + 4, serial); fx_wr32(&v, b + 8, spc); fx_wr32(&v, b + 12, 1);
    b[16] = b[17] = 0;
    if ((e = dev_write(&v, 0, b, FATX_PAGE))) goto out;
    if (io->flush(io->ctx)) e = FATX_EIO;
out:
    io->release(io->ctx, b);
    return e ? e : v.failed ? FATX_EIO : FATX_OK;
}

/* ---------- noms et entrees ---------- */
int fx_name_ok(const uint8_t *s, uint32_t n)
{
    uint32_t i;
    if (!n || n > FATX_NAME_MAX) return 0;
    if (s[0] == '.' && (n == 1 || (n == 2 && s[1] == '.'))) return 0;
    for (i = 0; i < n; i++) if (s[i] < 32 || s[i] > 126 || strchr("\"*/:<>?\\|", s[i])) return 0;
    return 1;
}
static int up(int c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }
static int same_name(const char *a, const char *b, uint32_t n)
{
    uint32_t i;
    for (i = 0; i < n; i++) if (!a[i] || up((uint8_t)a[i]) != up((uint8_t)b[i])) return 0;
    return !a[n];
}
void fx_parse(const fatx_vol *v, const uint8_t *e, uint64_t at, uint32_t parent, fatx_node *n)
{
    uint32_t len = e[0] > FATX_NAME_MAX ? FATX_NAME_MAX : e[0];
    memset(n, 0, sizeof *n);
    n->dirent = at; n->parent = parent; n->attr = e[1];
    memcpy(n->name, e + 2, len);
    n->first = fx_rd32(v, e + 0x2C); n->size = fx_rd32(v, e + 0x30);
    n->ctime = fx_rd32(v, e + 0x34); n->mtime = fx_rd32(v, e + 0x38); n->atime = fx_rd32(v, e + 0x3C);
}
static void pack(const fatx_vol *v, const fatx_node *n, uint8_t *e)
{
    size_t len = strlen(n->name);
    memset(e, 0xFF, 64);
    e[0] = (uint8_t)len; e[1] = n->attr;
    memcpy(e + 2, n->name, len);
    fx_wr32(v, e + 0x2C, n->first); fx_wr32(v, e + 0x30, n->size);
    fx_wr32(v, e + 0x34, n->ctime); fx_wr32(v, e + 0x38, n->mtime); fx_wr32(v, e + 0x3C, n->atime);
}
/* une entree tient dans un secteur : cette ecriture est le point de bascule */
int fx_dirent_put(fatx_vol *v, const fatx_node *n)
{ uint8_t e[64]; pack(v, n, e); return fx_rw(v, n->dirent, e, 64, 1); }
int fx_dirent_kill(fatx_vol *v, uint64_t at) { uint8_t d = DELETED; return fx_rw(v, at, &d, 1, 1); }
int fx_dirent_link(fatx_vol *v, uint64_t at, uint32_t first, uint32_t size)
{ uint8_t b[8]; fx_wr32(v, b, first); fx_wr32(v, b + 4, size); return fx_rw(v, at + 0x2C, b, 8, 1); }

/* ---------- parcours ---------- */
int fatx_opendir(fatx_vol *v, const fatx_node *d, fatx_dir *it)
{
    if (!(d->attr & FATX_ATTR_DIR)) return FATX_ENOTDIR;
    if (!fx_valid(v, d->first)) return FATX_ECORRUPT;
    memset(it, 0, sizeof *it);
    it->cluster = it->first = d->first;
    return FATX_OK;
}
/* avance d'une position ; 1 = emplacement lu, 0 = fin de chaine */
static int dir_slot(fatx_vol *v, fatx_dir *it, uint8_t e[64], uint64_t *at)
{
    if (it->end) return 0;
    if (it->index == v->g.cluster_size / 64) {
        uint32_t nx;
        TRY(chain_next(v, it->cluster, &nx));
        if (!nx) { it->end = 1; return 0; }
        if (++it->steps > v->g.clusters) return FATX_ECORRUPT;
        it->cluster = nx; it->index = 0;
    }
    *at = fx_off(v, it->cluster) + it->index * 64u;
    TRY(fx_rw(v, *at, e, 64, 0));
    it->index++;
    return 1;
}
int fatx_readdir(fatx_vol *v, fatx_dir *it, fatx_node *out)
{
    uint8_t e[64]; uint64_t at; int r;
    while ((r = dir_slot(v, it, e, &at)) > 0) {
        if (e[0] == 0xFF || e[0] == 0) { it->end = 1; return 0; }
        if (e[0] == DELETED || !fx_name_ok(e + 2, e[0])) continue;
        fx_parse(v, e, at, it->first, out);
        return 1;
    }
    return r;
}
static void root_node(fatx_vol *v, fatx_node *n)
{ memset(n, 0, sizeof *n); n->first = n->parent = v->root; n->attr = FATX_ATTR_DIR; }
static int find(fatx_vol *v, const fatx_node *dir, const char *name, uint32_t len, fatx_node *out)
{
    fatx_dir it; int r;
    TRY(fatx_opendir(v, dir, &it));
    while ((r = fatx_readdir(v, &it, out)) > 0) if (same_name(out->name, name, len)) return FATX_OK;
    return r < 0 ? r : FATX_ENOENT;
}
/* resout le parent ; *leaf designe le dernier composant ("" pour la racine) */
static int resolve(fatx_vol *v, const char *path, fatx_node *dir, const char **leaf, uint32_t *len)
{
    root_node(v, dir);
    for (;;) {
        const char *s; uint32_t n = 0; fatx_node nx;
        while (*path == '/' || *path == '\\') path++;
        for (s = path; *path && *path != '/' && *path != '\\'; path++) n++;
        while (*path == '/' || *path == '\\') path++;
        if (!*path) { *leaf = s; *len = n; return FATX_OK; }
        TRY(find(v, dir, s, n, &nx));
        if (!(nx.attr & FATX_ATTR_DIR)) return FATX_ENOTDIR;
        *dir = nx;
    }
}
int fatx_lookup(fatx_vol *v, const char *path, fatx_node *out)
{
    fatx_node d; const char *l; uint32_t n;
    TRY(resolve(v, path, &d, &l, &n));
    if (!n) { root_node(v, out); return FATX_OK; }
    return find(v, &d, l, n, out);
}

/* ---------- allocation ---------- */
static uint32_t next_free(fatx_vol *v, uint32_t c)
{
    uint32_t i;
    for (i = 0; i < v->g.clusters; i++) {
        c = c >= v->g.clusters ? 1 : c + 1;
        if (!fx_used(v, c)) return c;
    }
    return 0;
}
/* libere une chaine deja dereferencee sur le disque */
static int free_chain(fatx_vol *v, uint32_t c)
{
    uint32_t nx, i;
    for (i = 0; c && i <= v->g.clusters; i++) {
        TRY(fx_fat_get(v, c, &nx));
        if (nx == 0) break;
        TRY(fx_fat_set(v, c, 0));
        c = fx_valid(v, nx) ? nx : 0;
    }
    return fx_barrier(v);
}
/* cluster d'index idx ; 0 si la chaine est plus courte, *last = dernier cluster vu */
static int seek(fatx_vol *v, fatx_node *n, uint32_t idx, uint32_t *clu, uint32_t *last, uint32_t *count)
{
    uint32_t i = 0, c = n->first, nx;
    if (n->pos_clu && n->pos_idx <= idx) { i = n->pos_idx; c = n->pos_clu; }
    if (last) *last = 0;
    if (count) *count = 0;
    if (!c) { *clu = 0; return FATX_OK; }
    if (!fx_valid(v, c)) return FATX_ECORRUPT;
    for (; i < idx; i++, c = nx) {
        TRY(chain_next(v, c, &nx));
        if (!nx) { if (last) *last = c; if (count) *count = i + 1; *clu = 0; return FATX_OK; }
        if (i > v->g.clusters) return FATX_ECORRUPT;
    }
    n->pos_idx = idx; n->pos_clu = c; *clu = c;
    return FATX_OK;
}

/* ---------- lecture / ecriture ---------- */
int fatx_read(fatx_vol *v, fatx_node *n, uint32_t off, void *buf, uint32_t len, uint32_t *done)
{
    uint8_t *p = buf; uint32_t cs = v->g.cluster_size;
    *done = 0;
    if (n->attr & FATX_ATTR_DIR) return FATX_EISDIR;
    if (off >= n->size) return FATX_OK;
    if (len > n->size - off) len = n->size - off;
    while (len) {
        uint32_t c, in = off % cs, run = cs - in, nx, last;
        TRY(seek(v, n, off / cs, &c, NULL, NULL));
        if (!c) return FATX_ECORRUPT;
        for (last = c; run < len; last = nx, run += cs) {       /* regrouper les clusters contigus */
            TRY(chain_next(v, last, &nx));
            if (nx != last + 1) break;
        }
        if (run > len) run = len;
        TRY(fx_rw(v, fx_off(v, c) + in, p, run, 0));
        off += run; p += run; len -= run; *done += run;
    }
    return FATX_OK;
}

/* ecrit `count` clusters neufs couvrant [idx*cs, ...), relies entre eux et termines par `tail`.
 * Contenu = ancien contenu (old, limite a la taille du fichier), zeros, puis donnees de l'appelant. */
static int new_run(fatx_vol *v, fatx_node *n, uint32_t idx, uint32_t count, int copy_old, uint32_t tail,
                   uint64_t off, const uint8_t *buf, uint32_t len, uint32_t *first)
{
    uint32_t cs = v->g.cluster_size, i, c = v->hint, prev = 0;
    if (count > v->free_count) return FATX_ENOSPC;
    *first = 0;
    for (i = 0; i < count; i++) {
        uint64_t a = (uint64_t)(idx + i) * cs, b = a + cs, s = off > a ? off : a, e = off + len < b ? off + len : b;
        c = next_free(v, c);
        if (!c) return FATX_ECORRUPT;
        if (s <= a && e >= b) TRY(fx_rw(v, fx_off(v, c), (void *)(buf + (a - off)), cs, 1));
        else {
            memset(v->bounce, 0, cs);
            if (copy_old && a < n->size) {
                uint32_t oc, k = n->size - a < cs ? (uint32_t)(n->size - a) : cs;
                TRY(seek(v, n, idx + i, &oc, NULL, NULL));
                if (!oc) return FATX_ECORRUPT;
                TRY(fx_rw(v, fx_off(v, oc), v->bounce, k, 0));
            }
            if (s < e) memcpy(v->bounce + (s - a), buf + (s - off), (size_t)(e - s));
            TRY(fx_rw(v, fx_off(v, c), v->bounce, cs, 1));
        }
        if (prev) TRY(fx_fat_set(v, prev, c)); else *first = c;
        TRY(fx_fat_set(v, c, tail ? tail : EOC));
        prev = c;
    }
    v->hint = c;
    return fx_barrier(v);
}
static int zero_fill(fatx_vol *v, uint64_t off, uint32_t len)
{ memset(v->bounce, 0, len); return fx_rw(v, off, v->bounce, len, 1); }

static int cow(fatx_vol *v, fatx_node *n, uint32_t off, const uint8_t *buf, uint32_t len)
{
    uint32_t cs = v->g.cluster_size, i0 = off / cs, i1 = (off + len - 1) / cs, i, c, nx, old, first;
    fatx_node t = *n;
    TRY(seek(v, n, i0, &old, NULL, NULL));
    TRY(seek(v, n, i1, &c, NULL, NULL));
    if (!old || !c) return FATX_ECORRUPT;
    TRY(chain_next(v, c, &nx));
    TRY(new_run(v, n, i0, i1 - i0 + 1, 1, nx, off, buf, len, &first));
    /* bascule : une seule entree de table, ou une seule entree de dossier */
    if (i0) {
        t.pos_clu = 0;
        TRY(seek(v, &t, i0 - 1, &c, NULL, NULL));
        TRY(fx_fat_set(v, c, first));
    } else { TRY(fx_dirent_link(v, n->dirent, first, n->size)); n->first = first; }
    n->pos_clu = 0;
    TRY(fx_barrier(v));
    for (i = i0; i <= i1; i++, old = nx) { TRY(fx_fat_get(v, old, &nx)); TRY(fx_fat_set(v, old, 0)); }
    return fx_barrier(v);
}

int fatx_write(fatx_vol *v, fatx_node *n, uint32_t off, const void *buf, uint32_t len, unsigned flags)
{
    const uint8_t *p = buf; uint32_t cs = v->g.cluster_size, end, have, need, c, last = 0, first = 0, over;
    uint32_t oldsize = n->size;
    if (n->attr & FATX_ATTR_DIR || !n->dirent) return FATX_EISDIR;
    if (v->readonly || v->failed) return FATX_EROFS;
    if (!len) return FATX_OK;
    if (len > FATX_FILE_MAX - off) return FATX_EFBIG;
    end = off + len;
    over = off < oldsize ? (end < oldsize ? len : oldsize - off) : 0;   /* remplace de l'existant */
    if (over) {
        if (flags & FATX_W_ATOMIC) TRY(cow(v, n, off, p, over));
        else {
            uint32_t o = off, l = over; const uint8_t *q = p;
            while (l) {
                uint32_t in = o % cs, k = cs - in < l ? cs - in : l;
                TRY(seek(v, n, o / cs, &c, NULL, NULL));
                if (!c) return FATX_ECORRUPT;
                TRY(fx_rw(v, fx_off(v, c) + in, (void *)q, k, 1));
                o += k; q += k; l -= k;
            }
        }
    }
    if (end > oldsize) {
        need = (end - 1) / cs + 1;
        TRY(seek(v, n, need - 1, &c, &last, &have));
        if (c) have = need;
        if (need > have && need - have > v->free_count) return FATX_ENOSPC;
        /* fin des clusters deja attribues : invisible tant que la taille ne change pas */
        {
            uint64_t cap = (uint64_t)have * cs, o = oldsize, stop = end < cap ? end : cap;
            while (o < stop) {
                uint32_t in = (uint32_t)(o % cs), k, cc;
                int data = o >= off;
                uint64_t lim = data ? stop : (off < stop ? off : stop);
                k = cs - in < lim - o ? cs - in : (uint32_t)(lim - o);
                TRY(seek(v, n, (uint32_t)(o / cs), &cc, NULL, NULL));
                if (!cc) return FATX_ECORRUPT;
                if (data) TRY(fx_rw(v, fx_off(v, cc) + in, (void *)(p + (o - off)), k, 1));
                else TRY(zero_fill(v, fx_off(v, cc) + in, k));
                o += k;
            }
        }
        if (need > have) TRY(new_run(v, n, have, need - have, 0, 0, off, p, len, &first));
        else TRY(fx_barrier(v));
        if (first && have) { TRY(fx_fat_set(v, last, first)); TRY(fx_barrier(v)); }
        if (first && !have) n->first = first;
        n->size = end;
    }
    n->mtime = fx_stamp(v);
    TRY(fx_dirent_put(v, n));
    return fx_barrier(v);
}

int fatx_truncate(fatx_vol *v, fatx_node *n, uint32_t size)
{
    uint32_t c, nx, old = n->first, cs = v->g.cluster_size;
    if (n->attr & FATX_ATTR_DIR || !n->dirent) return FATX_EISDIR;
    if (v->readonly || v->failed) return FATX_EROFS;
    if (size == n->size) return FATX_OK;
    if (size > n->size) { uint8_t z = 0; return fatx_write(v, n, size - 1, &z, 1, 0); }
    n->size = size; n->mtime = fx_stamp(v); n->pos_clu = 0;
    if (!size) {
        n->first = 0;
        TRY(fx_dirent_put(v, n)); TRY(fx_barrier(v));
        return old ? free_chain(v, old) : FATX_OK;
    }
    TRY(seek(v, n, (size - 1) / cs, &c, NULL, NULL));
    if (!c) return FATX_ECORRUPT;
    TRY(fx_dirent_put(v, n)); TRY(fx_barrier(v));
    TRY(chain_next(v, c, &nx));
    if (!nx) return FATX_OK;
    TRY(fx_fat_set(v, c, EOC)); TRY(fx_barrier(v));
    return free_chain(v, nx);
}

int fatx_set_info(fatx_vol *v, fatx_node *n, uint8_t attr, uint32_t ctime, uint32_t mtime, uint32_t atime)
{
    if (!n->dirent) return FATX_OK;
    if (v->readonly || v->failed) return FATX_EROFS;
    n->attr = (uint8_t)((attr & ~FATX_ATTR_DIR) | (n->attr & FATX_ATTR_DIR));
    n->ctime = ctime; n->mtime = mtime; n->atime = atime;
    TRY(fx_dirent_put(v, n));
    return fx_barrier(v);
}

/* ---------- dossiers ---------- */
static int fill_dir(fatx_vol *v, uint32_t c)
{ memset(v->bounce, 0xFF, v->g.cluster_size); return fx_rw(v, fx_off(v, c), v->bounce, v->g.cluster_size, 1); }

/* trouve un emplacement libre, en agrandissant le dossier si besoin */
static int dir_reserve(fatx_vol *v, const fatx_node *dir, uint64_t *at)
{
    fatx_dir it; uint8_t e[64]; uint64_t o, del = 0; uint32_t live = 0, c; int r;
    TRY(fatx_opendir(v, dir, &it));
    while ((r = dir_slot(v, &it, e, &o)) > 0) {
        if (e[0] == 0xFF || e[0] == 0) {
            if (live >= FATX_DIR_MAX) return FATX_ENOSPC;
            if (del) { *at = del; return FATX_OK; }
            *at = o;
            /* l'emplacement suivant doit rester une marque de fin */
            r = dir_slot(v, &it, e, &o);
            if (r < 0) return r;
            if (r && e[0] != 0xFF && e[0] != 0) { e[0] = 0xFF; TRY(fx_rw(v, o, e, 1, 1)); TRY(fx_barrier(v)); }
            return FATX_OK;
        }
        if (e[0] == DELETED) { if (!del) del = o; } else live++;
    }
    if (r < 0) return r;
    if (live >= FATX_DIR_MAX) return FATX_ENOSPC;
    if (del) { *at = del; return FATX_OK; }
    if (!(c = next_free(v, v->hint))) return FATX_ENOSPC;
    TRY(fill_dir(v, c)); TRY(fx_fat_set(v, c, EOC)); TRY(fx_barrier(v));
    TRY(fx_fat_set(v, it.cluster, c)); TRY(fx_barrier(v));
    v->hint = c;
    *at = fx_off(v, c);
    return FATX_OK;
}
static int make(fatx_vol *v, const char *path, uint8_t attr, fatx_node *out)
{
    fatx_node d, n; const char *l; uint32_t len, c = 0; int e;
    if (v->readonly || v->failed) return FATX_EROFS;
    TRY(resolve(v, path, &d, &l, &len));
    if (!fx_name_ok((const uint8_t *)l, len)) return FATX_EINVAL;
    e = find(v, &d, l, len, &n);
    if (e != FATX_ENOENT) return e ? e : FATX_EEXIST;
    memset(&n, 0, sizeof n);
    TRY(dir_reserve(v, &d, &n.dirent));
    if (attr & FATX_ATTR_DIR) {
        if (!(c = next_free(v, v->hint))) return FATX_ENOSPC;
        TRY(fill_dir(v, c)); TRY(fx_fat_set(v, c, EOC)); TRY(fx_barrier(v));
        v->hint = c;
    }
    memcpy(n.name, l, len);
    n.attr = attr; n.first = c; n.parent = d.first;
    n.ctime = n.mtime = n.atime = fx_stamp(v);
    TRY(fx_dirent_put(v, &n)); TRY(fx_barrier(v));
    if (out) *out = n;
    return FATX_OK;
}
int fatx_create(fatx_vol *v, const char *path, uint8_t attr, fatx_node *out)
{ return make(v, path, attr & (uint8_t)~FATX_ATTR_DIR, out); }
int fatx_mkdir(fatx_vol *v, const char *path) { return make(v, path, FATX_ATTR_DIR, NULL); }

static int dir_empty(fatx_vol *v, const fatx_node *n)
{
    fatx_dir it; fatx_node x; int r;
    TRY(fatx_opendir(v, n, &it));
    r = fatx_readdir(v, &it, &x);
    return r < 0 ? r : r ? FATX_ENOTEMPTY : FATX_OK;
}
int fatx_unlink(fatx_vol *v, const char *path)
{
    fatx_node n;
    if (v->readonly || v->failed) return FATX_EROFS;
    TRY(fatx_lookup(v, path, &n));
    if (!n.dirent) return FATX_EINVAL;
    if (n.attr & FATX_ATTR_DIR) TRY(dir_empty(v, &n));
    TRY(fx_dirent_kill(v, n.dirent)); TRY(fx_barrier(v));
    return n.first ? free_chain(v, n.first) : FATX_OK;
}
/* vrai si le dossier `inner` est `top` ou se trouve dessous */
static int path_inside(fatx_vol *v, const char *path, uint32_t top)
{
    fatx_node d, x;
    root_node(v, &d);
    for (;;) {
        const char *s; uint32_t n = 0;
        while (*path == '/' || *path == '\\') path++;
        for (s = path; *path && *path != '/' && *path != '\\'; path++) n++;
        if (!n || find(v, &d, s, n, &x) || !(x.attr & FATX_ATTR_DIR)) return 0;
        if (x.first == top) return 1;
        d = x;
    }
}
int fatx_rename(fatx_vol *v, const char *from, const char *to, int replace)
{
    fatx_node s, d, t; const char *l; uint32_t len, freed = 0; uint64_t src; int e;
    if (v->readonly || v->failed) return FATX_EROFS;
    TRY(fatx_lookup(v, from, &s));
    if (!s.dirent) return FATX_EINVAL;
    TRY(resolve(v, to, &d, &l, &len));
    if (!fx_name_ok((const uint8_t *)l, len)) return FATX_EINVAL;
    e = find(v, &d, l, len, &t);
    if (e && e != FATX_ENOENT) return e;
    if (!e && t.dirent != s.dirent) {
        if (!replace) return FATX_EEXIST;
        if ((t.attr | s.attr) & FATX_ATTR_DIR) return FATX_EISDIR;
    }
    if (s.attr & FATX_ATTR_DIR && path_inside(v, to, s.first) && (e || t.dirent != s.dirent)) return FATX_EINVAL;
    src = s.dirent;
    memset(s.name, 0, sizeof s.name); memcpy(s.name, l, len);
    if (d.first == s.parent && (e || t.dirent == src)) {        /* meme dossier : un seul secteur */
        TRY(fx_dirent_put(v, &s));
        return fx_barrier(v);
    }
    /* nouvelle reference d'abord : une coupure laisse un doublon detectable, jamais une perte */
    if (e) TRY(dir_reserve(v, &d, &s.dirent));
    else { s.dirent = t.dirent; freed = t.first; }
    {   /* distingue la nouvelle entree de l'ancienne pour la reparation */
        uint32_t t0 = fx_stamp(v), t1 = after(s.atime);
        s.atime = t0 > s.atime ? t0 : t1;
    }
    TRY(fx_dirent_put(v, &s)); TRY(fx_barrier(v));
    TRY(fx_dirent_kill(v, src)); TRY(fx_barrier(v));
    return freed ? free_chain(v, freed) : FATX_OK;
}
