/* FATX for Windows - changement de taille d'un volume non monte. Voir fatx_resize.h. */
#include "fatx_int.h"
#include "fatx_resize.h"
#include <stdlib.h>
uint32_t fxr_batch = 16u << 20, fxr_evacuated, fxr_moved;
void (*fxr_progress)(uint64_t, uint64_t);
const fatx_zone *fxr_zones; int fxr_zone_count; int (*fxr_reread)(void);
#define T(x) do { int t_ = (x); if (t_) { e = t_; goto fin; } } while (0)
#define ES(x) T((x) ? FATX_EIO : 0)
#define BAD 0xFFFFFFF7u
#define TOP 0xFFFFFFF0u
#define SAVED 256u                              /* place, dans le premier secteur, des octets que la marque remplace */

/* petit-boutistes, sur le disque ; 64 octets chacun */
typedef struct { char magic[8]; uint32_t version, state; uint64_t from, to, scratch; uint32_t batch, fill, header_crc, crc; uint32_t inside, table; } mark;     /* inside : la partition est deja reduite ; table : somme de la copie de l'ancienne table, a partir de FXR_SLIDING */
typedef struct { char magic[8]; uint64_t seq; uint32_t lo, hi, n, data_crc, crc; uint32_t zero[7]; } lot;
typedef char mark_size[sizeof(mark) == 64 ? 1 : -1]; typedef char lot_size[sizeof(lot) == 64 ? 1 : -1];
typedef struct {
    fatx_io io; uint32_t sec; uint64_t s1, s2, scratch; fatx_geom a, b; int be; int64_t delta;      /* a : ancienne disposition, b : nouvelle */
    uint32_t *fat, *pred, *entc, *ento; uint8_t *dir; uint32_t batch, lastbad; int inside;
} op;

static uint32_t crc(const void *p, size_t n)
{
    static uint32_t t[256]; const uint8_t *b = p; uint32_t c, i, k;
    if (!t[1]) for (i = 256; i--; t[i] = c) for (c = i, k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1)));
    for (c = ~0u; n--; ) c = c >> 8 ^ t[(c ^ *b++) & 255];
    return ~c;
}
static uint32_t r32(const op *o, const uint8_t *p) { return o->be ? (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3] : (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0]; }
static void w32(const op *o, uint8_t *p, uint32_t x) { int i; for (i = 0; i < 4; i++) p[o->be ? 3 - i : i] = (uint8_t)(x >> 8 * i); }
static uint32_t get_e(const op *o, const fatx_geom *g, const uint8_t *q)
{
    uint32_t x; if (g->entry_size == 4) return r32(o, q);
    x = o->be ? (uint32_t)(q[0] << 8 | q[1]) : (uint32_t)(q[1] << 8 | q[0]); return x >= 0xFFF0u ? x | 0xFFFF0000u : x;
}
static void put_e(const op *o, const fatx_geom *g, uint8_t *q, uint32_t x)
{ if (g->entry_size == 4) w32(o, q, x); else { q[o->be] = (uint8_t)x; q[!o->be] = (uint8_t)(x >> 8); } }
static uint64_t pa(const op *o, uint32_t c) { return o->a.data_off + (uint64_t)(c - 1) * o->a.cluster_size; }
static uint64_t pb(const op *o, uint32_t c) { return o->b.data_off + (uint64_t)(c - 1) * o->b.cluster_size; }
static int holds(uint32_t x) { return x && x != BAD; }

/* ---------- marque, a la place des 64 premiers octets de l'en-tete ---------- */
static int read_mark(const fatx_io *io, uint8_t *p, mark *m)            /* 1 : pas de marque */
{
    uint32_t c;
    if (io->read(io->ctx, 0, p, FATX_PAGE)) return FATX_EIO;
    memcpy(m, p, sizeof *m); if (memcmp(m->magic, FXR_MAGIC, 8)) return 1;
    c = m->crc; m->crc = 0; if (crc(m, sizeof *m) != c || m->version != 1 || crc(p + SAVED, sizeof *m) != m->header_crc) return FATX_ECORRUPT;
    return 0;
}
static int write_first(const fatx_io *io, uint32_t sec, const uint8_t *p)
{ return io->flush(io->ctx) || io->write(io->ctx, 0, p, sec) || io->flush(io->ctx) ? FATX_EIO : 0; }
static int write_mark(const fatx_io *io, uint32_t sec, uint8_t *p, mark *m)
{ m->crc = 0; m->crc = crc(m, sizeof *m); memcpy(p, m, sizeof *m); return write_first(io, sec, p); }
static int restore(const fatx_io *io, uint32_t sec, uint8_t *p, const mark *m)
{ memcpy(p, p + SAVED, sizeof *m); memset(p + SAVED, (int)m->fill, sizeof *m); return write_first(io, sec, p); }
int fxr_state(const fatx_io *io, uint32_t sec, uint64_t *from, uint64_t *to)
{
    uint8_t *p = malloc(FATX_PAGE); mark m; int e = p ? read_mark(io, p, &m) : FATX_ENOMEM; (void)sec; free(p);
    if (e) return e == 1 ? FXR_NONE : e;
    if (from) *from = m.inside ? m.to : m.from;
    if (to) *to = m.to;
    return (int)m.state;
}

/* ---------- disposition ---------- */
static void drop(op *o) { free(o->fat); free(o->pred); free(o->entc); free(o->ento); free(o->dir); }
static uint64_t need(const op *o) { return 2 * FATX_PAGE + o->a.fat_len + 2ull * o->batch; }
static int geometry(op *o, const uint8_t *header)
{
    int e; uint32_t spc;
    if (!memcmp(header, "XTAF", 4)) o->be = 1; else if (memcmp(header, "FATX", 4)) return FATX_EFORMAT;
    spc = r32(o, header + 8);
    if (r32(o, header + 12) != 1) return FATX_EFORMAT;                      /* racine ailleurs qu'au cluster 1 : jamais vu, pas prevu */
    if ((e = fatx_geometry(o->s1, o->sec, spc, &o->a)) || (e = fatx_geometry(o->s2, o->sec, spc, &o->b))) return e;
    o->delta = (int64_t)o->b.data_off - (int64_t)o->a.data_off;
    return 0;
}
static int table(op *o, uint64_t at)
{
    uint32_t n, i, c = 0, es = o->a.entry_size; uint64_t k; uint8_t *t = malloc(1u << 20); int e = 0;
    o->fat = calloc((size_t)o->a.clusters + 2, 4); if (!t || !o->fat) { free(t); return FATX_ENOMEM; }
    for (k = 0; k < o->a.fat_len; k += n) {
        n = o->a.fat_len - k < 1u << 20 ? (uint32_t)(o->a.fat_len - k) : 1u << 20; ES(o->io.read(o->io.ctx, at + k, t, n));
        for (i = 0; i < n && c <= o->a.clusters; i += es, c++) { o->fat[c] = get_e(o, &o->a, t + i); if (c && o->fat[c] == BAD) o->lastbad = c; }
    }
fin: free(t); return e;
}
/* 1 si ces octets touchent un cluster reserve dans l'ancienne table */
static int reserved(const op *o, uint64_t d, uint64_t n)
{
    uint64_t c, z; if (!o->lastbad || d + n <= o->a.data_off || d >= pa(o, o->lastbad) + o->a.cluster_size) return 0;
    c = d < o->a.data_off ? 1 : (d - o->a.data_off) / o->a.cluster_size + 1; z = (d + n - 1 - o->a.data_off) / o->a.cluster_size + 1;
    for (; c <= z && c <= o->lastbad; c++) if (o->fat[c] == BAD) return 1;
    return 0;
}
/* le cluster peut garder ce numero : sa place existe dans les deux tailles, hors du brouillon et des parties reservees */
static int stays(const op *o, uint32_t c)
{
    uint32_t cs = o->a.cluster_size;
    return c <= o->b.clusters && pb(o, c) + cs <= o->scratch && pa(o, c) + cs <= (o->s2 < o->s1 ? o->scratch : o->s1) && pb(o, c) + cs <= o->s2 && !reserved(o, pb(o, c), cs);
}
/* La partition est deja reduite : le brouillon est dans le volume, sur des clusters libres dans les deux dispositions */
static int plan_inside(op *o, uint32_t *homeless)
{
    uint32_t c, spare, cs = o->a.cluster_size, big; int pass;
    if (o->lastbad && pa(o, o->lastbad) + cs > o->s2) return FATX_EINVAL;
    big = fxr_batch < cs ? cs : fxr_batch - fxr_batch % cs; if (big % FATX_PAGE) big = 8 * cs;
    for (pass = 0; pass < 2; pass++) for (o->batch = big; ; o->batch /= 2) {       /* d'abord sans rien avoir a deplacer */
        if (need(o) < o->s2) {
            o->scratch = (o->s2 - need(o)) / FATX_PAGE * FATX_PAGE; *homeless = spare = 0;
            if (stays(o, 1) && !reserved(o, o->scratch, need(o))) {
                for (c = 1; c <= o->a.clusters; c++) { if (!o->fat[c]) spare += (uint32_t)stays(o, c); else if (o->fat[c] != BAD && !stays(o, c)) { ++*homeless; if (pa(o, c) + cs > o->s2) return FATX_EROFS; } }
                if (pass ? *homeless <= spare : !*homeless) return 0;
            }
        }
        if (o->batch / 2 < cs || o->batch / 2 % cs || o->batch / 2 % FATX_PAGE) break;
    }
    return FATX_ENOSPC;
}
/* s2, b et delta sont fixes. Choisit la place du brouillon, et dit si l'operation est possible. *homeless : clusters a liberer */
static int plan(op *o, uint32_t *homeless)
{
    uint64_t room = o->s1 > o->s2 ? o->s1 - o->s2 : o->s2 - o->s1, high = o->s1 > o->s2 ? o->s1 : o->s2; uint32_t c, spare = 0, cs = o->a.cluster_size;
    if (o->inside) return plan_inside(o, homeless);
    *homeless = 0;
    o->batch = fxr_batch < cs ? cs : fxr_batch - fxr_batch % cs; if (o->batch % FATX_PAGE) o->batch = 8 * cs;
    while (need(o) > room && o->batch / 2 >= cs && !(o->batch / 2 % cs) && !(o->batch / 2 % FATX_PAGE)) o->batch /= 2;
    if (need(o) > room) return FATX_EINVAL;
    o->scratch = (high - need(o)) / FATX_PAGE * FATX_PAGE;
    if (o->s2 < o->s1 && o->lastbad && pa(o, o->lastbad) + cs > o->s2) return FATX_EINVAL;      /* BitLocker perdrait ses propres donnees */
    if (!stays(o, 1)) return FATX_EINVAL;
    for (c = 1; c <= o->a.clusters; c++) { if (!o->fat[c]) spare += (uint32_t)stays(o, c); else if (o->fat[c] != BAD && !stays(o, c)) ++*homeless; }
    return *homeless > spare ? FATX_ENOSPC : 0;
}

/* ---------- liberer les places qui n'existeront plus ; le volume reste valide ---------- */
static int write_table(op *o, const uint32_t *l, uint32_t n)               /* secteurs de la table qui portent ces clusters */
{
    uint8_t s[4096]; uint32_t i, c, es = o->a.entry_size, per = o->sec / es, last = ~0u, k; int e = 0;
    for (i = 0; i < n; i++) {
        k = l[i] / per; if (k == last) continue;
        last = k; memset(s, 0, sizeof s);
        for (c = 0; c < per && (uint64_t)k * per + c <= o->a.clusters; c++) put_e(o, &o->a, s + c * es, o->fat[k * per + c]);
        ES(o->io.write(o->io.ctx, FATX_PAGE + (uint64_t)k * o->sec, s, o->sec));
    }
fin: return e;
}
static int ends(const uint8_t *e) { return e[0] == 0 || e[0] == 0xFF; }
static int tree(op *o)                                                     /* qui designe chaque cluster */
{
    uint32_t n = o->a.clusters + 1, cs = o->a.cluster_size, *stack = malloc(4ull * n), h = 0, c, k, x; uint8_t *b = malloc(cs), *seen = calloc(n, 1); int e = 0;
    o->pred = calloc(n, 4); o->entc = calloc(n, 4); o->ento = calloc(n, 4); o->dir = calloc(n, 1);
    if (!stack || !b || !seen || !o->pred || !o->entc || !o->ento || !o->dir) { e = FATX_ENOMEM; goto fin; }
    stack[h++] = 1; o->dir[1] = 1;
    while (h) {
        int end = 0;
        for (c = stack[--h]; c < TOP; c = o->fat[c]) {
            o->dir[c] = 1; if (end) continue;
            ES(o->io.read(o->io.ctx, pa(o, c), b, cs));
            for (k = 0; k < cs; k += 64) {
                if (ends(b + k)) { end = 1; break; }
                x = r32(o, b + k + 44); if (b[k] == DELETED || !x) continue;
                if (x >= n) { e = FATX_ECORRUPT; goto fin; }
                o->entc[x] = c; o->ento[x] = k;
                if (b[k + 1] & FATX_ATTR_DIR) { if (h >= n) { e = FATX_ECORRUPT; goto fin; } stack[h++] = x; }
                else for (; x < TOP; x = o->fat[x]) { if (x >= n || !o->fat[x] || seen[x]) { e = FATX_ECORRUPT; goto fin; } seen[x] = 1; }
            }
        }
    }
    for (c = 1; c < n; c++) if (o->dir[c]) seen[c] = 1;
    /* Un cluster perdu, comme une copie laissee par une interruption, peut encore designer la suite d'un vrai fichier : le couper la */
    for (c = 1, h = 0; c < n; c++) if (holds(o->fat[c]) && o->fat[c] < TOP) { x = o->fat[c]; if (x >= n) { e = FATX_ECORRUPT; goto fin; } if (seen[c] || !seen[x]) o->pred[x] = c; else { o->fat[c] = EOC; stack[h++] = c; } }
    if (h) { T(write_table(o, stack, h)); ES(o->io.flush(o->io.ctx)); }
fin: free(stack); free(b); free(seen); return e;
}
static int order(const void *a, const void *b) { uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b; return x < y ? -1 : x > y; }
#define LOT 1024u
static int evacuate(op *o, uint32_t homeless)
{
    uint32_t n = o->a.clusters, cs = o->a.cluster_size, c, y = 1, i, j, k, x, q, *l = malloc(4 * 4 * LOT), *d = l + LOT, *t = l + 2 * LOT, *to = NULL, max = (4u << 20) / cs; uint8_t *b = NULL, s[4096]; int e = 0;
    if (!homeless) goto fin;
    if (!max) max = 1;
    to = calloc((size_t)n + 1, 4); b = malloc((size_t)max * cs); if (!l || !to || !b) { e = FATX_ENOMEM; goto fin; }
    T(tree(o));
    for (c = 1; c <= n; ) {
        for (k = 0; c <= n && k < LOT; c++) if (holds(o->fat[c]) && !stays(o, c)) { while (o->fat[y] || !stays(o, y)) y++; l[k] = c; d[k++] = y; to[c] = y++; }
        if (!k) break;
        /* 1. copies, encore designees par personne */
        for (i = 0; i < k; i += j) {
            for (j = 1; !o->dir[l[i]] && i + j < k && j < max && l[i + j] == l[i] + j && d[i + j] == d[i] + j && !o->dir[l[i + j]]; j++) ;
            ES(o->io.read(o->io.ctx, pa(o, l[i]), b, (size_t)j * cs));
            if (o->dir[l[i]]) for (q = 0; q < cs && !ends(b + q); q += 64) { x = r32(o, b + q + 44); if (b[q] != DELETED && x && x <= n && to[x] && o->entc[x] == l[i] && o->ento[x] == q) w32(o, b + q + 44, to[x]); }
            ES(o->io.write(o->io.ctx, pa(o, d[i]), b, (size_t)j * cs));
        }
        for (i = 0; i < k; i++) { x = o->fat[l[i]]; o->fat[d[i]] = x < TOP && to[x] ? to[x] : x; }
        memcpy(t, d, 4 * k); qsort(t, k, 4, order); T(write_table(o, t, k)); ES(o->io.flush(o->io.ctx));
        /* 2. chaque pointeur bascule seul, dans un secteur : l'ancienne et la nouvelle chaine sont completes toutes les deux */
        for (i = q = 0; i < k; i++) {
            x = l[i];
            if (o->pred[x]) { if (!to[o->pred[x]]) { o->fat[o->pred[x]] = d[i]; t[q++] = o->pred[x]; } }
            else if (o->entc[x] && !to[o->entc[x]]) {
                uint64_t p = pa(o, o->entc[x]) + o->ento[x] / o->sec * o->sec;
                ES(o->io.read(o->io.ctx, p, s, o->sec)); w32(o, s + o->ento[x] % o->sec + 44, d[i]); ES(o->io.write(o->io.ctx, p, s, o->sec));
            }
        }
        qsort(t, q, 4, order); T(write_table(o, t, q)); ES(o->io.flush(o->io.ctx));
        /* 3. suivi en memoire, puis liberation */
        for (i = 0; i < k; i++) {
            uint32_t p = o->pred[l[i]], z = o->entc[l[i]]; o->dir[d[i]] = o->dir[l[i]];
            o->pred[d[i]] = p && to[p] ? to[p] : p; o->entc[d[i]] = z && to[z] ? to[z] : z; o->ento[d[i]] = o->ento[l[i]];
        }
        for (i = 0; i < k; i++) { x = o->fat[d[i]]; if (x < TOP) o->pred[x] = d[i]; }
        for (i = 0; i < k; i++) if (o->dir[l[i]]) {                        /* les fichiers de ce dossier sont designes depuis sa nouvelle place */
            ES(o->io.read(o->io.ctx, pa(o, d[i]), b, cs));
            for (q = 0; q < cs && !ends(b + q); q += 64) { x = r32(o, b + q + 44); if (b[q] != DELETED && x && x <= n && o->entc[x] == l[i] && o->ento[x] == q) o->entc[x] = d[i]; }
        }
        for (i = 0; i < k; i++) { o->fat[l[i]] = 0; o->pred[l[i]] = o->entc[l[i]] = 0; o->dir[l[i]] = 0; to[l[i]] = 0; }
        T(write_table(o, l, k)); ES(o->io.flush(o->io.ctx)); fxr_evacuated += k;
        if (fxr_progress) fxr_progress(fxr_evacuated, homeless);
    }
fin: free(to); free(b); free(l); return e;
}

/* ---------- BitLocker ---------- */
static int raw_read(void *c, uint64_t off, void *b, uint32_t n) { const fatx_io *io = c; return io->read(io->ctx, off, b, n); }
/* zones de BitLocker : en memoire, puis, avec write, sur le disque. Aucun autre fichier n'est dessus (load) : un cluster attribue est
   un cluster perdu, laisse par une coupure entre les deux ecritures */
static int settle(op *o, int write)
{
    fatx_fve *f; uint8_t *b, *kind, s[4096]; uint32_t c, x, n = 0, k, *l; uint64_t z, last, real; int i, e = 0;       /* kind : 1, zone ; 2, marge ; 4, fichier FVE2 */
    if (!fxr_zone_count) return 0;
    if (!fatx_zones_fit(&o->a, fxr_zones, fxr_zone_count)) return FATX_EINVAL;
    f = malloc(sizeof *f); b = malloc(FATX_PAGE); kind = calloc((size_t)o->a.clusters + 1, 1); l = malloc(4 * ((size_t)o->a.clusters + 1)); if (!f || !b || !kind || !l) { e = FATX_ENOMEM; goto fin; }
    fatx_fve_open(f, raw_read, &o->io, &o->a, o->be, 1, b); if (f->count == FATX_FVE_FILES) { e = FATX_EINVAL; goto fin; }
    for (i = 0; i < fxr_zone_count; i++) {
        z = (fxr_zones[i].off - o->a.data_off) / o->a.cluster_size + 1; last = (fxr_zones[i].off + fxr_zones[i].len - 1 - o->a.data_off) / o->a.cluster_size + 1;
        real = (fxr_zones[i].off + (fxr_zones[i].real ? fxr_zones[i].real : fxr_zones[i].len) - 1 - o->a.data_off) / o->a.cluster_size + 1;
        for (; z <= last && z <= o->a.clusters; z++) kind[z] |= z <= real ? 1 : 2;
    }
    for (i = 0; i < f->count; i++) for (c = f->first[i], k = f->len[i]; k-- && c && c <= o->a.clusters && !(kind[c] & 4); c = o->fat[c]) kind[c] |= 4;
    for (c = 1; c <= o->a.clusters; c++) if (kind[c]) {
        x = o->fat[c]; if (kind[c] & 5 && x != BAD) x = 0;
        if (!x) x = kind[c] & 3 ? BAD : 0;
        if (x != o->fat[c]) { o->fat[c] = x; l[n++] = c; }
        if (x == BAD && c > o->lastbad) o->lastbad = c;
    }
    if (!write) goto fin;
    for (i = 0; i < f->count; i++) { z = f->entry[i] / o->sec * o->sec; ES(o->io.read(o->io.ctx, z, s, o->sec)); s[f->entry[i] % o->sec] = DELETED; ES(o->io.write(o->io.ctx, z, s, o->sec)); }
    if (f->count) ES(o->io.flush(o->io.ctx));
    if (n) { T(write_table(o, l, n)); ES(o->io.flush(o->io.ctx)); }
fin: free(f); free(b); free(kind); free(l); return e;
}

/* lit l'en-tete et la table d'un volume sain */
static int load(op *o, uint8_t *p, const fatx_io *io, uint32_t sec, uint64_t from, uint64_t to)
{
    fatx_vol v; fatx_report r; int e;
    memset(&r, 0, sizeof r); o->io = *io; o->sec = sec; o->s1 = from; o->s2 = to;
    T(fatx_mount(&v, io, o->inside ? to : from, sec, 1));
    if (v.moved != (o->inside ? FATX_MOVED : 0)) { fatx_unmount(&v); return FATX_EROFS; }
    v.zones = fxr_zones; v.zone_count = fxr_zone_count;                     /* un fichier sur une zone de BitLocker : volume abime */
    e = fatx_check(&v, 0, &r); if (e >= 0) e = v.moved != (o->inside ? FATX_MOVED : 0) ? FATX_EROFS : r.severe ? FATX_ECORRUPT : 0;
    fatx_unmount(&v); if (e) return e;
    ES(io->read(io->ctx, 0, p, FATX_PAGE)); T(geometry(o, p)); T(table(o, FATX_PAGE));
fin: return e;
}
static int prepare(const fatx_io *io, uint32_t sec, uint64_t from, uint64_t to, int inside)
{
    op o; uint8_t *p = malloc(FATX_PAGE); mark m; int e = 0; uint32_t i, homeless;
    memset(&o, 0, sizeof o); fxr_evacuated = 0; if (!p) return FATX_ENOMEM;
    o.inside = inside;
    if (from == to) { e = FATX_EINVAL; goto fin; }
    T(load(&o, p, io, sec, from, to));
    for (i = 1; i < sizeof m; i++) if (p[SAVED + i] != p[SAVED]) { e = FATX_EFORMAT; goto fin; }
    if (fxr_zone_count) { T(settle(&o, 0)); T(plan(&o, &homeless)); free(o.fat); o.fat = NULL; o.lastbad = 0; T(table(&o, FATX_PAGE)); T(settle(&o, 1)); }
    T(plan(&o, &homeless)); T(evacuate(&o, homeless));
    memset(&m, 0, sizeof m); memcpy(m.magic, FXR_MAGIC, 8); m.version = 1; m.state = FXR_MARKED; m.from = from; m.to = to; m.scratch = o.scratch; m.batch = o.batch; m.fill = p[SAVED]; m.inside = (uint32_t)inside;
    memcpy(p + SAVED, p, sizeof m); m.header_crc = crc(p + SAVED, sizeof m); T(write_mark(io, sec, p, &m));
fin: drop(&o); free(p); return e;
}
int fxr_prepare(const fatx_io *io, uint32_t sec, uint64_t from, uint64_t to) { return prepare(io, sec, from, to, 0); }
int fxr_prepare_cut(const fatx_io *io, uint32_t sec, uint64_t from, uint64_t to) { return from > to ? prepare(io, sec, from, to, 1) : FATX_EINVAL; }
int fxr_limits(const fatx_io *io, uint32_t sec, uint64_t from, uint64_t unit, uint64_t *smallest, uint64_t *larger)
{
    op o; uint8_t *p = malloc(FATX_PAGE); int e = 0, k; uint32_t h; uint64_t lo, hi, x;
    memset(&o, 0, sizeof o); if (!p) return FATX_ENOMEM;
    T(load(&o, p, io, sec, from, from)); T(settle(&o, 0));
#define FITS(n) (o.s2 = (n), !geometry(&o, p) && !plan(&o, &h))
    for (lo = 0, hi = (from + unit - 1) / unit; hi - lo > 1; ) { x = lo + (hi - lo) / 2; if (FITS(x * unit)) hi = x; else lo = x; }
    *smallest = hi * unit < from ? hi * unit : from;
    for (k = 0, x = unit; k < 40 && !FITS((from / unit) * unit + x); k++) x *= 2;
    for (lo = k ? x / 2 / unit : 0, hi = x / unit; hi - lo > 1; ) { x = lo + (hi - lo) / 2; if (FITS((from / unit + x) * unit)) hi = x; else lo = x; }
    *larger = k < 40 ? (from / unit + hi) * unit : 0;
fin: drop(&o); free(p); return e;
}
int fxr_origin(const fatx_io *io, uint32_t sec, uint64_t size, uint64_t *from)
{
    op o; fatx_vol v; uint8_t *p = malloc(FATX_PAGE); int e; fatx_geom g, n; uint64_t entries, s; uint32_t c;
    memset(&o, 0, sizeof o); if (!p) return FATX_ENOMEM;
    T(fatx_mount(&v, io, size, sec, 1)); g = v.g; e = v.moved == FATX_MOVED ? 0 : FATX_EINVAL; fatx_unmount(&v); if (e) goto fin;
    ES(io->read(io->ctx, 0, p, FATX_PAGE)); if (fatx_noted(p, from)) goto fin;                        /* la taille exacte, agrandie ou reduite */
    if ((e = fatx_geometry(size, sec, g.spc, &n)) != 0) goto fin;
    if (g.data_off >= n.data_off) { e = FATX_EINVAL; goto fin; }           /* reduite : des donnees peuvent manquer */
    ES(io->read(io->ctx, 0, p, FATX_PAGE)); o.io = *io; o.sec = sec; o.a = g; if (!memcmp(p, "XTAF", 4)) o.be = 1;
    T(table(&o, FATX_PAGE));
    for (c = g.clusters; c && !o.fat[c]; c--) ;
    /* la plus petite taille qui donne cette table et contient le dernier cluster utilise : rien n'est place apres */
    entries = (g.fat_len - FATX_PAGE) / g.entry_size; if (g.entry_size == 4 && entries < 0xFFF0) entries = 0xFFEF;
    s = entries * g.cluster_size; if (s < g.data_off + (uint64_t)c * g.cluster_size) s = g.data_off + (uint64_t)c * g.cluster_size;
    if (s < g.data_off + g.cluster_size) s = g.data_off + g.cluster_size;
    if (s >= size || (e = fatx_geometry(s, sec, g.spc, &n)) || n.data_off != g.data_off || n.entry_size != g.entry_size) { e = FATX_ECORRUPT; goto fin; }
    *from = s;
fin: drop(&o); free(p); return e;
}
static int unmark(const fatx_io *io, uint32_t sec, uint64_t size, uint32_t state)
{
    uint8_t *p = malloc(FATX_PAGE); mark m; int e = p ? read_mark(io, p, &m) : FATX_ENOMEM;
    if (!e) e = m.state != state || (state == FXR_MARKED ? size < (m.inside ? m.to : m.from) : size < m.to) ? FATX_EINVAL : 0;
    if (!e) { if (state == FXR_DONE) fatx_note(p, 0); e = restore(io, sec, p, &m); }
    free(p); return e > 0 ? FATX_EINVAL : e;
}
int fxr_cancel(const fatx_io *io, uint32_t sec, uint64_t size) { return unmark(io, sec, size, FXR_MARKED); }
int fxr_finish(const fatx_io *io, uint32_t sec, uint64_t size) { return unmark(io, sec, size, FXR_DONE); }

/* ---------- glissement ---------- */
/* la copie de l'ancienne table n'est dans aucun cluster attribue : si autre chose l'a effacee, la croire perdrait tout */
static int sum(const fatx_io *io, uint64_t at, uint32_t len, uint8_t *b, uint32_t *total)
{
    uint32_t k, q, v[2]; for (v[0] = q = 0; q < len; q += k) { k = len - q < 1u << 20 ? len - q : 1u << 20; if (io->read(io->ctx, at + q, b, k)) return FATX_EIO; v[1] = crc(b, k); v[0] = crc(v, sizeof v); }
    *total = v[0]; return 0;
}
/* lit a leur ancienne place, ou ecrit a la nouvelle, les clusters utilises de [lo, hi[, par suites d'un seul tenant */
static int transfer(op *o, uint32_t lo, uint32_t hi, uint8_t *b, int write, uint32_t *count)
{
    uint32_t c, n, k = 0, cs = o->a.cluster_size, max = (4u << 20) / cs; if (!max) max = 1;
    for (c = lo; c < hi; c += n) {
        n = 1; if (!holds(o->fat[c])) continue;
        while (c + n < hi && n < max && holds(o->fat[c + n])) n++;
        if (write ? o->io.write(o->io.ctx, pb(o, c), b + (size_t)k * cs, (size_t)n * cs) : o->io.read(o->io.ctx, pa(o, c), b + (size_t)k * cs, (size_t)n * cs)) return FATX_EIO;
        k += n;
    }
    *count = k; return 0;
}
/* les zones de BitLocker sont-elles encore la ou fxr_prepare les a prevues, ou au moins sur aucune donnee ? */
static uint64_t real(int i) { return fxr_zones[i].real ? fxr_zones[i].real : fxr_zones[i].len; }
static int zoned(uint64_t d, uint64_t n) { int i; for (i = 0; i < fxr_zone_count; i++) if (d < fxr_zones[i].off + real(i) && d + n > fxr_zones[i].off) return 1; return 0; }
static int zones_hold(const op *o)
{
    int i, k; uint64_t z, n, c, cs = o->a.cluster_size, work = 2 * (uint64_t)FATX_PAGE + o->a.fat_len + 2 * (uint64_t)o->batch, top = o->a.data_off > o->b.data_off ? o->a.data_off : o->b.data_off;
    for (i = 0; i < fxr_zone_count; i++) {
        const fatx_geom *g[2]; g[0] = &o->a; g[1] = &o->b;
        z = fxr_zones[i].off; n = real(i); if (z >= o->a.data_off) {
            for (c = (z - o->a.data_off) / cs + 1; c <= o->a.clusters && o->a.data_off + (c - 1) * cs < z + n && o->fat[c] == BAD; c++) ;
            if (c > o->a.clusters || o->a.data_off + (c - 1) * cs >= z + n) { if (z + n <= o->a.data_off + o->a.clusters * cs) continue; }       /* comme prevu */
        }
        if (z < top || z + n > o->s2 || (z < o->scratch + work && z + n > o->scratch)) return 0;
        for (k = 0; k < 2; k++) for (c = (z - g[k]->data_off) / cs + 1; c <= o->a.clusters && g[k]->data_off + (c - 1) * cs < z + n; c++) if (holds(o->fat[c])) return 0;
    }
    return 1;
}
static int zones_now(const op *o) { if (fxr_reread && fxr_reread() < 0) return FATX_EIO; return zones_hold(o) ? 0 : FATX_EMOVED; }
int fxr_slide(const fatx_io *io, uint32_t sec, uint64_t size)
{
    op o; mark m; lot l, x; uint8_t *p = malloc(FATX_PAGE), *b = NULL, s[4096]; int e, i, resumed = 0; uint32_t c, n, cs, lo, hi, k, total = 0, done = 0, es; uint64_t q, tab;
    memset(&o, 0, sizeof o); memset(&l, 0, sizeof l); fxr_moved = 0; if (!p) return FATX_ENOMEM;
    e = read_mark(io, p, &m); if (e) { e = e > 0 ? FATX_EINVAL : e; goto fin; }
    if (m.state == FXR_DONE) goto fin;
    if (size < (m.from > m.to && !m.inside ? m.from : m.to)) { e = FATX_EINVAL; goto fin; }
    o.io = *io; o.sec = sec; o.s1 = m.from; o.s2 = m.to; o.batch = m.batch; o.scratch = m.scratch; T(geometry(&o, p + SAVED)); cs = o.a.cluster_size; tab = o.scratch + 2 * FATX_PAGE;
    if (!(b = malloc(o.batch < 1u << 20 ? 1u << 20 : o.batch))) { e = FATX_ENOMEM; goto fin; }
    if (m.state == FXR_SLIDING) { T(sum(io, tab, (uint32_t)o.a.fat_len, b, &k)); if (k != m.table) { e = FATX_ECORRUPT; goto fin; } }
    T(table(&o, m.state == FXR_MARKED ? FATX_PAGE : tab)); T(zones_now(&o));
    if (m.state == FXR_MARKED) {
        memset(s, 0, sizeof s); for (q = 0; q < 2 * FATX_PAGE; q += sec) ES(io->write(io->ctx, o.scratch + q, s, sec));
        for (q = 0; q < o.a.fat_len; q += k) { k = o.a.fat_len - q < 1u << 20 ? (uint32_t)(o.a.fat_len - q) : 1u << 20; ES(io->read(io->ctx, FATX_PAGE + q, b, k)); ES(io->write(io->ctx, tab + q, b, k)); }
        ES(io->flush(io->ctx)); T(sum(io, FATX_PAGE, (uint32_t)o.a.fat_len, b, &m.table)); T(sum(io, tab, (uint32_t)o.a.fat_len, b, &k)); if (k != m.table) { e = FATX_EIO; goto fin; }
        m.state = FXR_SLIDING; T(write_mark(io, sec, p, &m));
    }
    lo = 1; hi = o.a.clusters + 1;
    for (c = 1; c < hi; c++) total += (uint32_t)holds(o.fat[c]);
    for (i = 0; i < 2; i++) {
        ES(io->read(io->ctx, o.scratch + (uint64_t)i * FATX_PAGE, s, sec)); memcpy(&x, s, sizeof x); k = x.crc; x.crc = 0;
        if (!memcmp(x.magic, "RESIZLOT", 8) && crc(&x, sizeof x) == k && x.seq > l.seq) { l = x; resumed = 1; }
    }
    if (resumed) {
        if (l.lo < 1 || l.lo >= l.hi || l.hi > hi || (uint64_t)l.n * cs > o.batch) { e = FATX_ECORRUPT; goto fin; }
        ES(io->read(io->ctx, tab + o.a.fat_len + (l.seq & 1) * o.batch, b, (size_t)l.n * cs)); if (crc(b, (size_t)l.n * cs) != l.data_crc) { e = FATX_ECORRUPT; goto fin; }
        T(transfer(&o, l.lo, l.hi, b, 1, &n)); if (n != l.n) { e = FATX_ECORRUPT; goto fin; }
        if (o.delta > 0) { for (c = l.lo; c < hi; c++) done += (uint32_t)holds(o.fat[c]); hi = l.lo; } else { for (c = lo; c < l.hi; c++) done += (uint32_t)holds(o.fat[c]); lo = l.hi; }
    }
    if (o.delta) while (lo < hi) {
        for (n = 0; lo < hi && n < o.batch / cs; ) {                       /* du haut vers le bas pour agrandir, l'inverse pour reduire */
            c = o.delta > 0 ? hi - 1 : lo; if (n == 0) { x.lo = c; x.hi = c + 1; }
            if (o.delta > 0) { x.lo = c; hi--; } else { x.hi = c + 1; lo++; }
            if (holds(o.fat[c])) n++;
        }
        if (!n) break;
        T(zones_now(&o));
        T(transfer(&o, x.lo, x.hi, b, 0, &k));
        l.seq++; memcpy(l.magic, "RESIZLOT", 8); l.lo = x.lo; l.hi = x.hi; l.n = n; l.data_crc = crc(b, (size_t)n * cs); l.crc = 0; memset(l.zero, 0, sizeof l.zero); l.crc = crc(&l, sizeof l);
        ES(io->write(io->ctx, tab + o.a.fat_len + (l.seq & 1) * o.batch, b, (size_t)n * cs)); ES(io->flush(io->ctx));      /* tampon, et lot precedent a sa place */
        memset(s, 0, sizeof s); memcpy(s, &l, sizeof l); ES(io->write(io->ctx, o.scratch + (l.seq & 1) * FATX_PAGE, s, sec)); ES(io->flush(io->ctx));
        T(transfer(&o, x.lo, x.hi, b, 1, &k)); fxr_moved += n; done += n;
        if (fxr_progress) fxr_progress(done, total);
    }
    ES(io->flush(io->ctx));
    /* nouvelle table, refaite entierement a partir de la copie de l'ancienne */
    T(zones_now(&o));
    es = o.b.entry_size;
    for (q = 0, c = 0; q < o.b.fat_len; q += k) {
        k = o.b.fat_len - q < 1u << 20 ? (uint32_t)(o.b.fat_len - q) : 1u << 20; memset(b, 0, k);
        for (n = 0; n < k && c <= o.b.clusters; n += es, c++) {
            if (!c || (c <= o.a.clusters && holds(o.fat[c]))) put_e(&o, &o.b, b + n, o.fat[c]);
            else if (reserved(&o, pb(&o, c), cs) || zoned(pb(&o, c), cs)) put_e(&o, &o.b, b + n, BAD);
        }
        ES(io->write(io->ctx, FATX_PAGE + q, b, k));
    }
    m.state = FXR_DONE; T(write_mark(io, sec, p, &m));
fin: drop(&o); free(p); free(b); return e;
}
