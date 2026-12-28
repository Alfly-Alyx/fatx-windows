#include "redim.h"
#include "../core/fatx_int.h"
#include <stdlib.h>
uint32_t redim_tampon = 4u << 20, redim_evacues, redim_glisses;
#define T(x) do { int t_ = (x); if (t_) { e = t_; goto fin; } } while (0)
#define ES(x) T((x) ? FATX_EIO : 0)
#define BAD 0xFFFFFFF7u
#define TOP 0xFFFFFFF0u

typedef struct { char magic[8]; uint32_t version, etat; uint64_t s1, s2, brouillon; uint32_t tampon, plein, crc, zero; } marque;     /* 56 octets */
typedef struct { char magic[8]; uint64_t seq; uint32_t lo, hi, crc_tampon, n, crc, zero; } lot;                               /* 40 octets */
typedef struct {
    fatx_io io; uint32_t sec; uint64_t s1, s2, brouillon; fatx_geom a, b; int be; int64_t delta;
    uint32_t *fat, *pred, *entc, *ento; uint8_t *dir; uint32_t tampon;
} op;

static uint32_t crc(const void *p, size_t n) { const uint8_t *b = p; uint32_t c = ~0u; int i; while (n--) { c ^= *b++; for (i = 0; i < 8; i++) c = c >> 1 ^ (0xEDB88320u & -(c & 1)); } return ~c; }
static uint32_t r32(const op *o, const uint8_t *p) { return o->be ? (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3] : (uint32_t)p[3] << 24 | p[2] << 16 | p[1] << 8 | p[0]; }
static void w32(const op *o, uint8_t *p, uint32_t x) { int i; for (i = 0; i < 4; i++) p[o->be ? 3 - i : i] = (uint8_t)(x >> 8 * i); }
static uint32_t lire_e(const op *o, const fatx_geom *g, const uint8_t *t, uint32_t c)
{
    uint32_t x; const uint8_t *q = t + (size_t)c * g->entry_size;
    if (g->entry_size == 4) return r32(o, q);
    x = o->be ? (uint32_t)(q[0] << 8 | q[1]) : (uint32_t)(q[1] << 8 | q[0]); return x >= 0xFFF0u ? x | 0xFFFF0000u : x;
}
static void mettre_e(const op *o, const fatx_geom *g, uint8_t *t, uint32_t c, uint32_t x)
{ uint8_t *q = t + (size_t)c * g->entry_size; if (g->entry_size == 4) w32(o, q, x); else { q[o->be] = (uint8_t)x; q[!o->be] = (uint8_t)(x >> 8); } }
static uint64_t pa(const op *o, uint32_t c) { return o->a.data_off + (uint64_t)(c - 1) * o->a.cluster_size; }
static uint64_t pb(const op *o, uint32_t c) { return o->b.data_off + (uint64_t)(c - 1) * o->b.cluster_size; }
static int utile(uint32_t x) { return x && x != BAD; }

/* ---------- marque, a la place de l'en-tete ---------- */
static int lire_marque(const fatx_io *io, uint32_t sec, uint8_t *p, marque *m)
{
    uint32_t c; (void)sec;
    if (io->read(io->ctx, 0, p, FATX_PAGE)) return FATX_EIO;
    memcpy(m, p, sizeof *m); if (memcmp(m->magic, "REDIMFTX", 8)) return 1;
    c = m->crc; m->crc = 0; if (crc(m, sizeof *m) != c || m->version != 1) return FATX_ECORRUPT;
    return 0;
}
static int ecrire_marque(const fatx_io *io, uint32_t sec, uint8_t *p, marque *m)
{ m->crc = 0; m->crc = crc(m, sizeof *m); memcpy(p, m, sizeof *m); return io->flush(io->ctx) || io->write(io->ctx, 0, p, sec) || io->flush(io->ctx) ? FATX_EIO : 0; }
int redim_etat(const fatx_io *io, uint32_t sec, uint64_t *s1, uint64_t *s2)
{
    uint8_t *p = malloc(FATX_PAGE); marque m; int e = p ? lire_marque(io, sec, p, &m) : FATX_ENOMEM; free(p);
    if (e) return e == 1 ? REDIM_RIEN : e;
    if (s1) *s1 = m.s1;
    if (s2) *s2 = m.s2;
    return (int)m.etat;
}

static void rendre(op *o) { free(o->fat); free(o->pred); free(o->entc); free(o->ento); free(o->dir); }
static uint64_t besoin(const op *o) { return 2 * FATX_PAGE + o->a.fat_len + 2ull * o->tampon; }
static int geometrie(op *o, const uint8_t *entete)
{
    int e; uint32_t spc;
    if (!memcmp(entete, "XTAF", 4)) o->be = 1; else if (memcmp(entete, "FATX", 4)) return FATX_EFORMAT;
    spc = r32(o, entete + 8);
    if (r32(o, entete + 12) != 1) return FATX_EINVAL;                       /* racine ailleurs qu'au cluster 1 : pas prevu */
    if ((e = fatx_geometry(o->s1, o->sec, spc, &o->a)) || (e = fatx_geometry(o->s2, o->sec, spc, &o->b))) return e;
    o->delta = (int64_t)o->b.data_off - (int64_t)o->a.data_off;
    if (o->tampon < o->a.cluster_size) o->tampon = o->a.cluster_size;
    o->tampon -= o->tampon % o->a.cluster_size; if (o->tampon % FATX_PAGE) o->tampon = 8 * o->a.cluster_size;
    return 0;
}
static int table(op *o, uint64_t ou)
{
    uint8_t *t = malloc((size_t)o->a.fat_len); uint64_t k; uint32_t c, n; int e = 0;
    o->fat = calloc((size_t)o->a.clusters + 2, 4); if (!t || !o->fat) { free(t); return FATX_ENOMEM; }
    for (k = 0; k < o->a.fat_len; k += n) { n = o->a.fat_len - k < 1u << 20 ? (uint32_t)(o->a.fat_len - k) : 1u << 20; ES(o->io.read(o->io.ctx, ou + k, t + k, n)); }
    for (c = 0; c <= o->a.clusters; c++) o->fat[c] = lire_e(o, &o->a, t, c);
fin: free(t); return e;
}
/* 1 si ces octets touchent un cluster marque defectueux dans l'ancienne table */
static int touche(const op *o, uint64_t d, uint32_t n)
{
    uint64_t c, z; if (d + n <= o->a.data_off) return 0;
    c = d < o->a.data_off ? 1 : (d - o->a.data_off) / o->a.cluster_size + 1; z = (d + n - 1 - o->a.data_off) / o->a.cluster_size + 1;
    for (; c <= z && c <= o->a.clusters; c++) if (o->fat[c] == BAD) return 1;
    return 0;
}
/* le cluster peut rester a ce numero : sa place existe dans les deux tailles, hors du brouillon et des parties reservees */
static int permis(const op *o, uint32_t c)
{
    uint32_t cs = o->a.cluster_size;
    return c <= o->b.clusters && pb(o, c) + cs <= o->brouillon && pa(o, c) + cs <= (o->s2 < o->s1 ? o->brouillon : o->s1) && pb(o, c) + cs <= o->s2 && !touche(o, pb(o, c), cs);
}

/* ---------- liberer les places qui n'existeront plus ; le volume reste valide ---------- */
static int ecrire_table(op *o, const uint32_t *l, uint32_t n)              /* secteurs de la table qui portent ces clusters */
{
    uint8_t s[4096]; uint32_t i, c, per = o->sec / o->a.entry_size, der = ~0u, k; int e = 0;
    for (i = 0; i < n; i++) {
        k = l[i] / per; if (k == der) continue;
        der = k; memset(s, 0, sizeof s);
        for (c = 0; c < per && k * per + c <= o->a.clusters; c++) mettre_e(o, &o->a, s, c, o->fat[k * per + c]);
        ES(o->io.write(o->io.ctx, FATX_PAGE + (uint64_t)k * o->sec, s, o->sec));
    }
fin: return e;
}
static int arbre(op *o)                                                    /* qui designe chaque cluster */
{
    uint32_t n = o->a.clusters + 1, cs = o->a.cluster_size, *pile = malloc(4ull * n), h = 0, c, k, x; uint8_t *b = malloc(cs), *vu = calloc(n, 1); int e = 0;
    o->pred = calloc(n, 4); o->entc = calloc(n, 4); o->ento = calloc(n, 4); o->dir = calloc(n, 1);
    if (!pile || !b || !vu || !o->pred || !o->entc || !o->ento || !o->dir) { e = FATX_ENOMEM; goto fin; }
    pile[h++] = 1; o->dir[1] = 1;
    while (h) {
        int bout = 0;
        for (c = pile[--h]; c < TOP; c = o->fat[c]) {
            o->dir[c] = 1; if (bout) continue;
            ES(o->io.read(o->io.ctx, pa(o, c), b, cs));
            for (k = 0; k < cs; k += 64) {
                if (b[k] == 0 || b[k] == 0xFF) { bout = 1; break; }
                x = r32(o, b + k + 44); if (b[k] == DELETED || !x) continue;
                if (x >= n) { e = FATX_ECORRUPT; goto fin; }
                o->entc[x] = c; o->ento[x] = k; if (b[k + 1] & FATX_ATTR_DIR) pile[h++] = x;
                else for (; x < TOP; x = o->fat[x]) { if (x >= n || !o->fat[x] || vu[x]) { e = FATX_ECORRUPT; goto fin; } vu[x] = 1; }
            }
        }
    }
    for (c = 1; c < n; c++) if (o->dir[c]) vu[c] = 1;
    /* Un cluster perdu, comme une copie laissee par une coupure, peut encore designer la suite d'un vrai fichier : le couper la */
    for (c = 1, h = 0; c < n; c++) if (utile(o->fat[c]) && o->fat[c] < TOP) { x = o->fat[c]; if (x >= n) { e = FATX_ECORRUPT; goto fin; } if (vu[c] || !vu[x]) o->pred[x] = c; else { o->fat[c] = EOC; pile[h++] = c; } }
    if (h) { T(ecrire_table(o, pile, h)); ES(o->io.flush(o->io.ctx)); }
fin: free(pile); free(b); free(vu); return e;
}
static int tri(const void *a, const void *b) { uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b; return x < y ? -1 : x > y; }
#define LOT 256u
static int evacuer(op *o)
{
    uint32_t n = o->a.clusters, cs = o->a.cluster_size, c, y = 1, i, k, x, q, manque = 0, libre = 0, l[LOT], d[LOT], t[2 * LOT], *vers = calloc((size_t)n + 1, 4); uint8_t *b = malloc(cs), s[4096]; int e = 0;
    if (!vers || !b) { e = FATX_ENOMEM; goto fin; }
    if (!permis(o, 1)) { e = FATX_EINVAL; goto fin; }
    for (c = 1; c <= n; c++) { if (!o->fat[c]) libre += permis(o, c); else if (utile(o->fat[c]) && !permis(o, c)) manque++; }
    if (manque > libre) { e = FATX_ENOSPC; goto fin; }                     /* rien n'a ete ecrit */
    if (!manque) goto fin;
    T(arbre(o));
    for (c = 1; c <= n; ) {
        for (k = 0; c <= n && k < LOT; c++) if (utile(o->fat[c]) && !permis(o, c)) { while (o->fat[y] || !permis(o, y)) y++; l[k] = c; d[k++] = y; vers[c] = y++; }
        if (!k) break;
        /* 1. copies, encore designees par personne */
        for (i = 0; i < k; i++) {
            ES(o->io.read(o->io.ctx, pa(o, l[i]), b, cs));
            if (o->dir[l[i]]) for (q = 0; q < cs; q += 64) { if (b[q] == 0 || b[q] == 0xFF) break; x = r32(o, b + q + 44); if (b[q] != DELETED && x && vers[x] && o->entc[x] == l[i] && o->ento[x] == q) w32(o, b + q + 44, vers[x]); }
            ES(o->io.write(o->io.ctx, pa(o, d[i]), b, cs));
            x = o->fat[l[i]]; o->fat[d[i]] = x < TOP && vers[x] ? vers[x] : x;
        }
        memcpy(t, d, 4 * k); qsort(t, k, 4, tri); T(ecrire_table(o, t, k)); ES(o->io.flush(o->io.ctx));
        /* 2. chaque pointeur bascule seul, dans un secteur : l'ancienne et la nouvelle chaine sont completes toutes les deux */
        for (i = q = 0; i < k; i++) {
            x = l[i];
            if (o->pred[x]) { if (!vers[o->pred[x]]) { o->fat[o->pred[x]] = d[i]; t[q++] = o->pred[x]; } }
            else if (o->entc[x] && !vers[o->entc[x]]) {
                uint64_t p = pa(o, o->entc[x]) + o->ento[x] / o->sec * o->sec;
                ES(o->io.read(o->io.ctx, p, s, o->sec)); w32(o, s + o->ento[x] % o->sec + 44, d[i]); ES(o->io.write(o->io.ctx, p, s, o->sec));
            }
        }
        qsort(t, q, 4, tri); T(ecrire_table(o, t, q)); ES(o->io.flush(o->io.ctx));
        /* 3. suivi en memoire, puis liberation */
        for (i = 0; i < k; i++) {
            uint32_t p = o->pred[l[i]]; o->dir[d[i]] = o->dir[l[i]];
            o->pred[d[i]] = p && vers[p] ? vers[p] : p; o->entc[d[i]] = o->entc[l[i]] && vers[o->entc[l[i]]] ? vers[o->entc[l[i]]] : o->entc[l[i]]; o->ento[d[i]] = o->ento[l[i]];
        }
        for (i = 0; i < k; i++) { x = o->fat[d[i]]; if (x < TOP) o->pred[x] = d[i]; }
        for (x = 1; x <= n; x++) if (o->entc[x] && vers[o->entc[x]]) o->entc[x] = vers[o->entc[x]];
        for (i = 0; i < k; i++) { o->fat[l[i]] = 0; o->pred[l[i]] = o->entc[l[i]] = 0; vers[l[i]] = 0; }
        T(ecrire_table(o, l, k)); ES(o->io.flush(o->io.ctx)); redim_evacues += k;
    }
fin: free(vers); free(b); return e;
}

int redim_prepare(const fatx_io *io, uint32_t sec, uint64_t s1, uint64_t s2)
{
    op o; fatx_vol v; fatx_report r; uint8_t *p = malloc(FATX_PAGE); marque m; int e, i; uint64_t grand = s1 > s2 ? s1 : s2;
    memset(&o, 0, sizeof o); memset(&r, 0, sizeof r); redim_evacues = 0; if (!p) return FATX_ENOMEM;
    if (s1 == s2) { e = FATX_EINVAL; goto fin; }
    T(fatx_mount(&v, io, s1, sec, 1)); e = fatx_check(&v, 0, &r); fatx_unmount(&v); if (e < 0) goto fin;
    e = 0; if (r.severe) { e = FATX_ECORRUPT; goto fin; }                  /* reparer d'abord */
    ES(io->read(io->ctx, 0, p, FATX_PAGE)); o.io = *io; o.sec = sec; o.s1 = s1; o.s2 = s2; o.tampon = redim_tampon; T(geometrie(&o, p));
    for (i = 257; i < 512; i++) if (p[i] != p[256]) { e = FATX_EFORMAT; goto fin; }
    /* le brouillon tient dans la partie que l'une des deux tailles n'a pas ; des tampons plus petits s'il le faut */
    while (besoin(&o) > (s1 > s2 ? s1 - s2 : s2 - s1) && o.tampon / 2 >= o.a.cluster_size && !(o.tampon / 2 % FATX_PAGE)) o.tampon /= 2;
    if (besoin(&o) > (s1 > s2 ? s1 - s2 : s2 - s1)) { e = FATX_EINVAL; goto fin; }
    o.brouillon = (grand - besoin(&o)) / FATX_PAGE * FATX_PAGE;
    T(table(&o, FATX_PAGE));
    if (s2 < s1 && touche(&o, o.brouillon, (uint32_t)(grand - o.brouillon))) { e = FATX_EINVAL; goto fin; }
    T(evacuer(&o));
    memset(&m, 0, sizeof m); memcpy(m.magic, "REDIMFTX", 8); m.version = 1; m.etat = REDIM_MARQUE; m.s1 = s1; m.s2 = s2; m.brouillon = o.brouillon; m.tampon = o.tampon; m.plein = p[256];
    memcpy(p + 256, p, 256); T(ecrire_marque(io, sec, p, &m));
fin: rendre(&o); free(p); return e;
}
static int entete(const fatx_io *io, uint32_t sec, uint8_t *p, const marque *m)
{ memcpy(p, p + 256, 256); memset(p + 256, (int)m->plein, 256); return io->flush(io->ctx) || io->write(io->ctx, 0, p, sec) || io->flush(io->ctx) ? FATX_EIO : 0; }
int redim_annuler(const fatx_io *io, uint32_t sec, uint64_t taille)
{
    uint8_t *p = malloc(FATX_PAGE); marque m; int e = p ? lire_marque(io, sec, p, &m) : FATX_ENOMEM;
    if (!e) e = m.etat != REDIM_MARQUE || taille != m.s1 ? FATX_EINVAL : entete(io, sec, p, &m);
    free(p); return e > 0 ? FATX_EINVAL : e;
}
int redim_finir(const fatx_io *io, uint32_t sec, uint64_t taille)
{
    uint8_t *p = malloc(FATX_PAGE); marque m; int e = p ? lire_marque(io, sec, p, &m) : FATX_ENOMEM;
    if (!e) e = m.etat != REDIM_FINI || taille != m.s2 ? FATX_EINVAL : entete(io, sec, p, &m);
    free(p); return e > 0 ? FATX_EINVAL : e;
}

/* ---------- glissement ---------- */
static int appliquer(op *o, const lot *l, const uint8_t *b)
{
    uint32_t c, n = 0, cs = o->a.cluster_size;
    for (c = l->lo; c < l->hi; c++) if (utile(o->fat[c])) { if (o->io.write(o->io.ctx, pb(o, c), b + (size_t)n * cs, cs)) return FATX_EIO; n++; }
    return n == l->n ? 0 : FATX_ECORRUPT;
}
int redim_glisser(const fatx_io *io, uint32_t sec, uint64_t taille)
{
    op o; marque m; lot l, x; uint8_t *p = malloc(FATX_PAGE), *b = NULL, *t = NULL, s[4096]; int e, i, repris = 0; uint32_t c, n, cs, lo, hi, k; uint64_t q, tab;
    memset(&o, 0, sizeof o); memset(&l, 0, sizeof l); redim_glisses = 0; if (!p) return FATX_ENOMEM;
    e = lire_marque(io, sec, p, &m); if (e) { e = e > 0 ? FATX_EINVAL : e; goto fin; }
    if (m.etat == REDIM_FINI) goto fin;
    if (taille < (m.s1 > m.s2 ? m.s1 : m.s2)) { e = FATX_EINVAL; goto fin; }
    o.io = *io; o.sec = sec; o.s1 = m.s1; o.s2 = m.s2; o.tampon = m.tampon; o.brouillon = m.brouillon; T(geometrie(&o, p + 256)); cs = o.a.cluster_size; tab = o.brouillon + 2 * FATX_PAGE;
    if (!(b = malloc(o.tampon))) { e = FATX_ENOMEM; goto fin; }
    if (m.etat == REDIM_MARQUE) {
        memset(s, 0, sizeof s); for (q = 0; q < 2 * FATX_PAGE; q += sec) ES(io->write(io->ctx, o.brouillon + q, s, sec));
        for (q = 0; q < o.a.fat_len; q += FATX_PAGE) { ES(io->read(io->ctx, FATX_PAGE + q, s, FATX_PAGE)); ES(io->write(io->ctx, tab + q, s, FATX_PAGE)); }
        m.etat = REDIM_GLISSE; T(ecrire_marque(io, sec, p, &m));
    }
    T(table(&o, tab)); lo = 1; hi = o.a.clusters + 1;
    for (i = 0; i < 2; i++) {
        ES(io->read(io->ctx, o.brouillon + i * FATX_PAGE, s, sec)); memcpy(&x, s, sizeof x); k = x.crc; x.crc = 0;
        if (!memcmp(x.magic, "REDIMLOT", 8) && crc(&x, sizeof x) == k && x.seq > l.seq) { l = x; repris = 1; }
    }
    if (repris) {
        ES(io->read(io->ctx, tab + o.a.fat_len + (l.seq & 1) * o.tampon, b, l.n * cs)); if (crc(b, (size_t)l.n * cs) != l.crc_tampon) { e = FATX_ECORRUPT; goto fin; }
        T(appliquer(&o, &l, b)); if (o.delta > 0) hi = l.lo; else lo = l.hi;
    }
    if (o.delta) while (lo < hi) {
        for (n = 0; lo < hi && n < o.tampon / cs; ) {                      /* du haut vers le bas pour agrandir, l'inverse pour reduire */
            c = o.delta > 0 ? hi - 1 : lo; if (n == 0) { x.lo = c; x.hi = c + 1; }
            if (o.delta > 0) { x.lo = c; hi--; } else { x.hi = c + 1; lo++; }
            if (utile(o.fat[c])) n++;
        }
        if (!n) break;
        for (k = 0, c = x.lo; c < x.hi; c++) if (utile(o.fat[c])) { ES(io->read(io->ctx, pa(&o, c), b + (size_t)k * cs, cs)); k++; }
        l.seq++; memcpy(l.magic, "REDIMLOT", 8); l.lo = x.lo; l.hi = x.hi; l.n = n; l.crc_tampon = crc(b, (size_t)n * cs); l.crc = 0; l.crc = crc(&l, sizeof l);
        ES(io->write(io->ctx, tab + o.a.fat_len + (l.seq & 1) * o.tampon, b, (size_t)n * cs)); ES(io->flush(io->ctx));      /* tampon, et lot precedent a sa place */
        memset(s, 0, sizeof s); memcpy(s, &l, sizeof l); ES(io->write(io->ctx, o.brouillon + (l.seq & 1) * FATX_PAGE, s, sec)); ES(io->flush(io->ctx));
        T(appliquer(&o, &l, b)); redim_glisses += n;
    }
    ES(io->flush(io->ctx));
    /* nouvelle table, refaite entierement a partir de la copie de l'ancienne */
    if (!(t = calloc(1, (size_t)o.b.fat_len))) { e = FATX_ENOMEM; goto fin; }
    mettre_e(&o, &o.b, t, 0, o.fat[0]);
    for (c = 1; c <= o.b.clusters; c++) {
        if (c <= o.a.clusters && utile(o.fat[c])) mettre_e(&o, &o.b, t, c, o.fat[c]);
        else if (touche(&o, pb(&o, c), cs)) mettre_e(&o, &o.b, t, c, BAD);
    }
    for (q = 0; q < o.b.fat_len; q += k) { k = o.b.fat_len - q < 65536 ? (uint32_t)(o.b.fat_len - q) : 65536; ES(io->write(io->ctx, FATX_PAGE + q, t + q, k)); }
    m.etat = REDIM_FINI; T(ecrire_marque(io, sec, p, &m));
fin: rendre(&o); free(p); free(b); free(t); return e;
}
