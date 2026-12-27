/* Tests du coeur : modele de reference, coupures simulees, images corrompues, pannes d'E/S.
 * Unite de coupure : le secteur. Entre deux flush, tout sous-ensemble des ecritures peut survivre. */
#include "../core/fatx.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define DIE(...) do { printf("ECHEC %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf(" [%s op=%d seed=%u]\n", g_what, g_op, g_seed); exit(1); } while (0)
static const char *g_what = ""; static int g_op; static unsigned g_seed;
static uint32_t rs = 1;
static uint32_t rnd(uint32_t n) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs % n; }

typedef struct { uint32_t sec, epoch; uint8_t d[4096]; } rec;
typedef struct { uint8_t *img; uint64_t size; uint32_t ss; int log; rec *r; uint32_t nr, cr, epoch; long fail_after; int hit; } disk;
static int d_rd(void *c, uint64_t o, void *b, size_t n)
{ disk *d = c; if (o % d->ss || n % d->ss || o + n > d->size) DIE("lecture hors limites ou non alignee"); memcpy(b, d->img + o, n); return 0; }
static int d_wr(void *c, uint64_t o, const void *b, size_t n)
{
    disk *d = c; size_t i;
    if (o % d->ss || n % d->ss || o + n > d->size) DIE("ecriture hors limites ou non alignee");
    if (d->fail_after >= 0 && d->fail_after-- == 0) { d->fail_after = 0; d->hit = 1; return 1; }
    if (d->log) for (i = 0; i < n; i += d->ss) {
        if (d->nr == d->cr) { d->cr = d->cr ? d->cr * 2 : 256; d->r = realloc(d->r, d->cr * sizeof *d->r); }
        d->r[d->nr].sec = (uint32_t)((o + i) / d->ss); d->r[d->nr].epoch = d->epoch;
        memcpy(d->r[d->nr++].d, (const uint8_t *)b + i, d->ss);
    }
    memcpy(d->img + o, b, n); return 0;
}
static int d_fl(void *c) { ((disk *)c)->epoch++; return 0; }
static void *d_al(void *c, size_t n) { (void)c; return malloc(n); }
static void d_re(void *c, void *p) { (void)c; free(p); }
static fatx_io mkio(disk *d) { fatx_io io = { d, d_rd, d_wr, d_fl, d_al, d_re, NULL }; return io; }

/* ---------- modele ---------- */
#define MAXF 48
typedef struct { char path[200]; int dir; uint32_t size; uint8_t *data; } ent;
typedef struct { ent e[MAXF]; int n; } model;
static void mfree(model *m) { while (m->n) free(m->e[--m->n].data); }
static void mcopy(model *a, const model *b)
{ int i; mfree(a); for (i = 0; i < b->n; i++) { a->e[i] = b->e[i]; a->e[i].data = malloc(b->e[i].size + 1); memcpy(a->e[i].data, b->e[i].data, b->e[i].size); } a->n = b->n; }
static int mfind(const model *m, const char *p) { int i; for (i = 0; i < m->n; i++) if (!strcmp(m->e[i].path, p)) return i; return -1; }
static void mdel(model *m, int i) { free(m->e[i].data); m->e[i] = m->e[--m->n]; }
static int walkv(fatx_vol *v, const fatx_node *dir, const char *pre, model *m, int depth)
{
    fatx_dir it; fatx_node n; int e;
    if ((e = fatx_opendir(v, dir, &it))) return e;
    while ((e = fatx_readdir(v, &it, &n)) > 0) {
        ent *x; uint32_t d;
        if (m->n == MAXF || depth > 40) return -99;
        x = &m->e[m->n]; snprintf(x->path, sizeof x->path, "%s/%s", pre, n.name);
        x->dir = !!(n.attr & FATX_ATTR_DIR); x->size = x->dir ? 0 : n.size;
        if (x->size > 1u << 26) return -98;
        x->data = calloc(1, x->size + 1); m->n++;
        if (x->dir) { if ((e = walkv(v, &n, x->path, m, depth + 1))) return e; }
        else { if ((e = fatx_read(v, &n, 0, x->data, x->size, &d))) return e; if (d != x->size) return -97; }
    }
    return e;
}
static int msame(const model *a, const model *b, const char *skip)
{
    int i, j;
    if (a->n != b->n) return 0;
    for (i = 0; i < a->n; i++) {
        if ((j = mfind(b, a->e[i].path)) < 0 || a->e[i].dir != b->e[j].dir) return 0;
        if (skip && !strcmp(skip, a->e[i].path)) continue;
        if (a->e[i].size != b->e[j].size || memcmp(a->e[i].data, b->e[j].data, a->e[i].size)) return 0;
    }
    return 1;
}
static int snapshot(fatx_vol *v, model *m) { fatx_node r; int e; mfree(m); if ((e = fatx_lookup(v, "/", &r))) return e; return walkv(v, &r, "", m, 0); }

/* ---------- verification d'un etat apres coupure ---------- */
static long n_states, n_repair_states;
static model ma, mb, mc, ms;  /* avant, apres, intermediaire admis, lu */
static int dup_ok, have_mid; static const char *loose;
static uint32_t SS;
static void verify(uint8_t *img, uint64_t size, int deep)
{
    disk d = { img, size, SS, 0, NULL, 0, 0, 0, -1, 0 }; fatx_io io = mkio(&d); fatx_vol v; fatx_report r; int e;
    static uint8_t *base, *work; static uint64_t cap;
    n_states++;
    if ((e = fatx_mount(&v, &io, size, SS, 0))) DIE("montage apres coupure : %d", e);
    memset(&r, 0, sizeof r);
    if ((e = fatx_check(&v, 0, &r))) DIE("check %d", e);
    if (r.severe > (dup_ok ? 1u : 0u)) DIE("%u problemes graves apres coupure", r.severe);
    if (deep) { if (cap < size) { base = realloc(base, size); work = realloc(work, size); cap = size; } memcpy(base, img, size); d.log = 1; d.epoch = 0; }
    do { if ((e = fatx_check(&v, 1, &r))) DIE("repair %d", e); } while (r.fixed && r.severe);
    fatx_unmount(&v); d.log = 0;
    if ((e = fatx_mount(&v, &io, size, SS, 1))) DIE("remontage %d", e);
    if ((e = fatx_check(&v, 0, &r)) || r.severe || r.benign) DIE("volume non sain apres reparation %d/%u/%u", e, r.severe, r.benign);
    if ((e = snapshot(&v, &ms))) DIE("lecture %d", e);
    fatx_unmount(&v);
    if (!msame(&ms, &ma, loose) && !msame(&ms, &mb, loose) && !(have_mid && msame(&ms, &mc, NULL))) {
        const model *q[4] = { &ma, &mb, &ms, &mc }; int a, b;
        for (a = 0; a < (have_mid ? 4 : 3); a++) for (b = 0; b < q[a]->n; b++) printf("%s %s %u\n", a == 0 ? "avant" : a == 1 ? "apres" : a == 2 ? "lu" : "inter", q[a]->e[b].path, q[a]->e[b].size);
        DIE("contenu ni ancien ni nouveau");
    }
    if (deep) {                                            /* coupure pendant la reparation */
        uint32_t i;
        for (i = 0; i <= d.nr; i++) {
            memcpy(work, base, size);
            n_repair_states++; verify(work, size, 0);
            if (i < d.nr) memcpy(base + (uint64_t)d.r[i].sec * SS, d.r[i].d, SS);
        }
        free(d.r);
    }
}
static void crash_all(disk *d, const uint8_t *before)
{
    static uint8_t *base, *work; static uint64_t cap; uint32_t i = 0, j, k, n, t, c;
    if (cap < d->size) { base = realloc(base, d->size); work = realloc(work, d->size); cap = d->size; }
    memcpy(base, before, d->size);
    while (i < d->nr) {
        for (j = i; j < d->nr && d->r[j].epoch == d->r[i].epoch; j++) {}
        n = j - i; t = n <= 5 ? 1u << n : n + 1 + 12;
        for (c = 0; c < t; c++) {
            memcpy(work, base, d->size);
            for (k = 0; k < n; k++) if (n <= 5 ? c >> k & 1 : c <= n ? k < c : rnd(2)) memcpy(work + (uint64_t)d->r[i + k].sec * SS, d->r[i + k].d, SS);
            verify(work, d->size, d->size < 1u << 20 && rnd(25) == 0);
        }
        for (k = i; k < j; k++) memcpy(base + (uint64_t)d->r[k].sec * SS, d->r[k].d, SS);
        i = j;
    }
    if (memcmp(base, d->img, d->size)) DIE("journal incomplet");
    d->nr = 0; d->epoch = 0;
}
static void pick_dir(const model *m, char *o) { int i = (int)rnd((uint32_t)m->n + 2); if (i < m->n && m->e[i].dir && strlen(m->e[i].path) < 60) strcpy(o, m->e[i].path); else o[0] = 0; }

static void run_model(const char *what, uint64_t size, uint32_t ss, uint32_t spc, int be, int ops, unsigned seed)
{
    disk d = { calloc(1, size), size, ss, 0, NULL, 0, 0, 0, -1, 0 }; fatx_io io = mkio(&d); fatx_vol v; int e, op, done = 0;
    uint8_t *before = malloc(size), *buf = malloc(1 << 16); long s0 = n_states;
    g_what = what; g_seed = seed; rs = seed * 2654435761u | 1; SS = ss;
    mfree(&ma); mfree(&mb);
    if ((e = fatx_format(&io, size, ss, spc, be, 0x1234))) DIE("format %d", e);
    if ((e = fatx_mount(&v, &io, size, ss, 0))) DIE("mount %d", e);
    d.log = 1; d.epoch = 0;
    for (op = 0; op < ops; op++) {
        char p[260], q[460], dir[200]; int i, k = (int)rnd(10); fatx_node n; uint32_t off, len, x;
        g_op = op; dup_ok = 0; loose = NULL; have_mid = 0; p[0] = q[0] = 0;
        mcopy(&mb, &ma); memcpy(before, d.img, size);
        i = ma.n ? (int)rnd((uint32_t)ma.n) : -1;
        if (k <= 2 || i < 0) {                             /* creer fichier ou dossier */
            if (ma.n > 30) continue;
            pick_dir(&ma, dir); snprintf(p, sizeof p, "%s/%c%u%s", dir, k ? 'f' : 'd', rnd(1000), rnd(4) ? "" : "_nom_bien_plus_long");
            if (mfind(&ma, p) >= 0) continue;
            e = k ? fatx_create(&v, p, 0, NULL) : fatx_mkdir(&v, p);
            if (!e) { ent *x2 = &mb.e[mb.n++]; strcpy(x2->path, p); x2->dir = !k; x2->size = 0; x2->data = calloc(1, 1); }
        } else if (k <= 6) {
            if (ma.e[i].dir) continue;
            if (fatx_lookup(&v, ma.e[i].path, &n)) DIE("lookup %s", ma.e[i].path);
            if (k == 6) {                                  /* tronquer / etendre */
                x = rnd(ma.e[i].size * 2 + 10); e = fatx_truncate(&v, &n, x);
                if (!e) { uint8_t *z = calloc(1, x + 1); memcpy(z, ma.e[i].data, x < ma.e[i].size ? x : ma.e[i].size); free(mb.e[i].data); mb.e[i].data = z; mb.e[i].size = x; }
            } else {                                       /* ecrire */
                int atomic = rnd(3) != 0; uint32_t old = ma.e[i].size, end;
                off = rnd(3) ? rnd(old + 1) : old + rnd(3000); len = 1 + rnd(rnd(4) ? 3000 : 20000); end = off + len;
                for (x = 0; x < len; x++) buf[x] = (uint8_t)rnd(256);
                e = fatx_write(&v, &n, off, buf, len, atomic ? FATX_W_ATOMIC : 0);
                if (e == FATX_ENOSPC && off < old) { snapshot(&v, &ms); mcopy(&mb, &ms); loose = ma.e[i].path; e = 0; }
                else if (!e) {
                    uint8_t *z = calloc(1, (end > old ? end : old) + 1); memcpy(z, ma.e[i].data, old); memcpy(z + off, buf, len);
                    free(mb.e[i].data); mb.e[i].data = z; mb.e[i].size = end > old ? end : old;
                    if (!atomic && off < old) loose = ma.e[i].path;
                    if (atomic && off < old && end > old) { mcopy(&mc, &mb); mc.e[i].size = old; have_mid = 1; }
                }
            }
            if (loose) { strcpy(q, loose); loose = q; }
        } else if (k == 7) {                               /* supprimer */
            int j, full = 0; size_t L = strlen(ma.e[i].path);
            for (j = 0; j < ma.n; j++) if (!strncmp(ma.e[j].path, ma.e[i].path, L) && ma.e[j].path[L] == '/') full = 1;
            e = fatx_unlink(&v, ma.e[i].path);
            if (full) { if (e != FATX_ENOTEMPTY) DIE("dossier non vide supprime"); } else if (!e) mdel(&mb, i);
        } else {                                           /* renommer / deplacer / remplacer */
            size_t L = strlen(ma.e[i].path); int t, j;
            pick_dir(&ma, dir); snprintf(p, sizeof p, "%s/r%u", dir, rnd(1000));
            t = rnd(3) ? -1 : (int)rnd((uint32_t)ma.n);
            if (t >= 0 && (ma.e[t].dir || ma.e[i].dir || t == i)) t = -1;
            if (t >= 0) strcpy(p, ma.e[t].path); else if (mfind(&ma, p) >= 0) continue;
            dup_ok = 1;
            e = fatx_rename(&v, ma.e[i].path, p, 1);
            if (ma.e[i].dir && !strncmp(p, ma.e[i].path, L) && p[L] == '/') { if (e != FATX_EINVAL) DIE("dossier deplace dans lui-meme (%d)", e); }
            else if (!e) {
                char old[200]; strcpy(old, ma.e[i].path);
                if (t >= 0) mdel(&mb, t);
                for (j = 0; j < mb.n; j++) if (!strncmp(mb.e[j].path, old, L) && (!mb.e[j].path[L] || mb.e[j].path[L] == '/')) {
                    snprintf(q, sizeof q, "%s%s", p, mb.e[j].path + L); snprintf(mb.e[j].path, sizeof mb.e[j].path, "%.199s", q);
                }
                q[0] = 0;
                if (!ma.e[i].dir && !ma.e[i].size) {   /* fichier vide : pas de cluster, le doublon reste (sans perte) */
                    ent *m2; mcopy(&mc, &mb); m2 = &mc.e[mc.n++]; *m2 = ma.e[i]; m2->data = calloc(1, 1); have_mid = 1;
                }
            }
        }
        if (e && e != FATX_ENOSPC && e != FATX_ENOTEMPTY && e != FATX_EINVAL) DIE("operation %d : %d", k, e);
        if (!e) done++;
        if ((e = snapshot(&v, &ms))) DIE("relecture %d", e);
        if (!msame(&ms, &mb, NULL)) DIE("contenu different du modele (op %d)", k);
        crash_all(&d, before);
        mcopy(&ma, &mb);
    }
    fatx_unmount(&v);
    printf("ok  %-34s %5d operations, %8ld etats de coupure\n", what, done, n_states - s0);
    free(d.img); free(d.r); free(before); free(buf);
}

static void fill(fatx_vol *v)
{
    char p[64]; int i; static uint8_t b[9000]; fatx_node n;
    fatx_mkdir(v, "/a"); fatx_mkdir(v, "/a/b"); fatx_mkdir(v, "/c");
    for (i = 0; i < 24; i++) { snprintf(p, sizeof p, "%s/f%d", i % 3 ? i % 3 == 1 ? "/a" : "/a/b" : "", i); if (!fatx_create(v, p, 0, &n)) fatx_write(v, &n, 0, b, 1 + rnd(9000), 0); }
}
static void run_fuzz(int rounds, int be)
{
    const uint64_t size = 192 * 1024; disk d = { calloc(1, size), size, 512, 0, NULL, 0, 0, 0, -1, 0 }; fatx_io io = mkio(&d);
    fatx_vol v; uint8_t *good = malloc(size); int i, k, mounted = 0; fatx_report r;
    g_what = "corruption"; rs = 77; SS = 512;
    if (fatx_format(&io, size, 512, 2, be, 1) || fatx_mount(&v, &io, size, 512, 0)) DIE("prep");
    fill(&v); fatx_unmount(&v); memcpy(good, d.img, size);
    for (i = 0; i < rounds; i++) {
        int e, n = 1 + (int)rnd(12), pass; g_op = i;
        memcpy(d.img, good, size);
        for (k = 0; k < n; k++) {
            uint32_t o = rnd(5) == 0 ? rnd(20) : rnd(3) ? 4096 + rnd(420) : 8192 + rnd(20000);
            if (rnd(3) == 0) { d.img[o & ~1u] = be ? 0 : (uint8_t)rnd(190); d.img[o | 1u] = be ? (uint8_t)rnd(190) : 0; } else d.img[o] = (uint8_t)rnd(256);
        }
        e = fatx_mount(&v, &io, size, 512, 0);
        if (e) continue;
        mounted++;
        snapshot(&v, &ms);
        memset(&r, 0, sizeof r);
        if ((e = fatx_check(&v, 0, &r))) DIE("check %d", e);
        for (pass = 0; pass < 8; pass++) { if ((e = fatx_check(&v, 1, &r))) DIE("repair %d", e); if (!r.severe && !r.benign) break; }
        if (pass == 8) DIE("la reparation ne converge pas");
        if ((e = snapshot(&v, &ms))) DIE("lecture apres reparation %d", e);
        fatx_unmount(&v);
    }
    printf("ok  %-34s %5d images, %d montables, toutes reparees\n", be ? "corruption aleatoire XTAF" : "corruption aleatoire FATX", rounds, mounted);
    free(d.img); free(good);
}
static void run_unplug(void)
{
    const uint64_t size = 256 * 1024; long k; fatx_vol v; fatx_report r; g_what = "panne d'E/S"; SS = 512;
    for (k = 0; k < 400; k++) {
        disk d = { calloc(1, size), size, 512, 0, NULL, 0, 0, 0, -1, 0 }; fatx_io io = mkio(&d); int e;
        g_op = (int)k; rs = 5;
        if (fatx_format(&io, size, 512, 2, 0, 1) || fatx_mount(&v, &io, size, 512, 0)) DIE("prep");
        d.fail_after = k; fill(&v);
        if (d.hit != v.failed) DIE("panne non detectee");
        if (v.failed && fatx_mkdir(&v, "/zz") != FATX_EROFS) DIE("ecriture acceptee apres panne");
        fatx_unmount(&v); d.fail_after = -1;
        memset(&r, 0, sizeof r);
        if ((e = fatx_mount(&v, &io, size, 512, 0)) || (e = fatx_check(&v, 0, &r)) || r.severe) DIE("apres panne %d/%u", e, r.severe);
        fatx_unmount(&v); free(d.img);
    }
    printf("ok  %-34s %5ld points d'arret\n", "disque debranche en cours", k);
}
static void run_limits(void)
{
    const uint64_t size = 2 << 20; disk d = { calloc(1, size), size, 512, 0, NULL, 0, 0, 0, -1, 0 }; fatx_io io = mkio(&d);
    fatx_vol v; int i, e; char p[80]; fatx_node n; fatx_geom g; fatx_report r; g_what = "limites";
    if (fatx_format(&io, size, 512, 1, 1, 1) || fatx_mount(&v, &io, size, 512, 0)) DIE("prep");
    for (i = 0; i < 4096; i++) { snprintf(p, sizeof p, "/f%d", i); if ((e = fatx_create(&v, p, 0, NULL))) DIE("creation %d : %d", i, e); }
    if (fatx_create(&v, "/trop", 0, NULL) != FATX_ENOSPC) DIE("4097e element accepte");
    if (fatx_create(&v, "/F12", 0, NULL) != FATX_EEXIST) DIE("casse");
    if (fatx_unlink(&v, "/f7") || fatx_create(&v, "/abcdefghijklmnopqrstuvwxyzabcdefghijklmnop", 0, &n)) DIE("nom de 42");
    if (fatx_create(&v, "/abcdefghijklmnopqrstuvwxyzabcdefghijklmnopq", 0, NULL) != FATX_EINVAL || fatx_create(&v, "/a:b", 0, NULL) != FATX_EINVAL) DIE("nom invalide");
    if (fatx_write(&v, &n, 0xFFFFFFF0u, "0123456789abcdef", 16, 0) != FATX_EFBIG) DIE("4 Go");
    memset(&r, 0, sizeof r); if (fatx_check(&v, 0, &r) || r.severe || r.benign || r.files != 4096) DIE("check");
    fatx_unmount(&v); free(d.img);
    /* exemples documentes par FATX Bridge (docs/FORMATTING.md) */
    if (fatx_geometry(0x4000000, 512, 8, &g) || g.entry_size != 2 || g.data_off != 0xA000) DIE("geometrie FAT16");
    if (fatx_geometry(0x80002000ull, 512, 32, &g) || g.entry_size != 4 || g.data_off != 0x82000 || g.clusters != 0x1FFE0) DIE("geometrie FAT32");
    printf("ok  limites du format et geometrie\n");
}
int main(int ac, char **av)
{
    int n = ac > 1 ? atoi(av[1]) : 400; unsigned s, S = ac > 2 ? (unsigned)atoi(av[2]) : 3;
    setvbuf(stdout, NULL, _IONBF, 0);
    run_limits(); run_unplug(); run_fuzz(n * 25, 0); run_fuzz(n * 25, 1);
    for (s = 1; s <= S; s++) {
        run_model("FATX 16 bits, clusters 1 Ko", 256 * 1024, 512, 2, 0, n, s);
        run_model("XTAF 16 bits, clusters 1 Ko", 256 * 1024, 512, 2, 1, n, s + 100);
        run_model("XTAF, clusters 512 o (dossiers longs)", 96 * 1024, 512, 1, 1, n, s + 200);
        run_model("FATX, clusters 4 Ko", 512 * 1024, 512, 8, 0, n, s + 300);
        run_model("FATX, secteurs 4 Ko", 512 * 1024, 4096, 1, 0, n, s + 400);
    }
    run_model("XTAF 32 bits (34 Mo)", 34u << 20, 512, 1, 1, n / 10, 9);
    printf("TOTAL : %ld etats de coupure verifies, dont %ld pendant une reparation\n", n_states, n_repair_states);
    return 0;
}
