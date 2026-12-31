/* Tests du coeur : modele de reference, coupures simulees, images corrompues, pannes d'E/S.
 * Unite de coupure : le secteur. Entre deux flush, tout sous-ensemble des ecritures peut survivre. */
#include "../core/fatx_int.h"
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
#define MAXF 128
typedef struct { char path[200]; int dir; uint32_t size; uint8_t *data; } ent;
typedef struct { ent e[MAXF]; int n; } model;
static void mfree(model *m) { while (m->n) free(m->e[--m->n].data); }
static void mcopy(model *a, const model *b)
{ int i; mfree(a); for (i = 0; i < b->n; i++) { a->e[i] = b->e[i]; a->e[i].data = malloc(b->e[i].size + 1); memcpy(a->e[i].data, b->e[i].data, b->e[i].size); } a->n = b->n; }
static int mfind(const model *m, const char *p) { int i; for (i = 0; i < m->n; i++) if (!strcmp(m->e[i].path, p)) return i; return -1; }
static void mdel(model *m, int i) { free(m->e[i].data); m->e[i] = m->e[--m->n]; }
static int show_found;                 /* 0 : le dossier FOUND.nnn d'une reparation n'est pas compare */
static int walkv(fatx_vol *v, const fatx_node *dir, const char *pre, model *m, int depth)
{
    fatx_dir it; fatx_node n; int e;
    if ((e = fatx_opendir(v, dir, &it))) return e;
    while ((e = fatx_readdir(v, &it, &n)) > 0) {
        ent *x; uint32_t d;
        if (!show_found && !*pre && !strncmp(n.name, "FOUND.", 6)) continue;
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
static uint32_t used(fatx_vol *v) { uint32_t c, x, n = 0; for (c = 1; c <= v->g.clusters; c++) { if (fx_fat_get(v, c, &x)) DIE("table"); n += !!x; } return n; }
/* repare sans jamais liberer un cluster ; sain a la fin, sauf clusters perdus laisses faute de place */
static void repair(fatx_vol *v, fatx_report *r)
{
    uint32_t a = used(v), b; int e, pass = 0;
    do {
        if ((e = fatx_check(v, 1, r))) DIE("repair %d", e);
        if ((b = used(v)) < a) DIE("la reparation a libere %u clusters", a - b);
        a = b;
        if (++pass > 8) DIE("la reparation ne converge pas : %u/%u, %u perdus, %u laisses", r->severe, r->benign, r->lost_clusters, r->unsaved_clusters);
    } while (r->fixed);
    if (r->severe || r->benign != !!r->unsaved_clusters) DIE("rien de repare, mais %u/%u", r->severe, r->benign);
}
static void verify(uint8_t *img, uint64_t size, int deep)
{
    disk d = { img, size, SS, 0, NULL, 0, 0, 0, -1, 0 }; fatx_io io = mkio(&d); fatx_vol v; fatx_report r; int e;
    static uint8_t *base, *work; static uint64_t cap;
    n_states++;
    if ((e = fatx_mount(&v, &io, size, SS, 0)) || v.moved) DIE("montage apres coupure : %d, %d", e, v.moved);
    memset(&r, 0, sizeof r);
    if ((e = fatx_check(&v, 0, &r))) DIE("check %d", e);
    if (r.severe > (dup_ok ? 1u : 0u)) DIE("%u problemes graves apres coupure", r.severe);
    if (deep) { if (cap < size) { base = realloc(base, size); work = realloc(work, size); cap = size; } memcpy(base, img, size); d.log = 1; d.epoch = 0; }
    repair(&v, &r);
    fatx_unmount(&v); d.log = 0;
    if ((e = fatx_mount(&v, &io, size, SS, 1))) DIE("remontage %d", e);
    if ((e = fatx_check(&v, 0, &r)) || r.severe || r.benign != !!r.unsaved_clusters) DIE("volume non sain apres reparation %d/%u/%u", e, r.severe, r.benign);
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
    fatx_vol v; uint8_t *good = malloc(size); int i, k, mounted = 0, refused = 0; fatx_report r;
    g_what = "corruption"; rs = 77; SS = 512;
    if (fatx_format(&io, size, 512, 2, be, 1) || fatx_mount(&v, &io, size, 512, 0)) DIE("prep");
    fill(&v); fatx_unmount(&v); memcpy(good, d.img, size);
    for (i = 0; i < rounds; i++) {
        int e, n = 1 + (int)rnd(12); g_op = i;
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
        if (v.moved || (memcmp(d.img + 8, good + 8, 4) && (e = fatx_check(&v, 1, &r)) == FATX_EROFS)) {   /* taille de cluster fausse dans l'en-tete : une reparation detruirait tout */
            if (!memcmp(d.img + 8, good + 8, 4) || !v.moved || fatx_check(&v, 1, &r) != FATX_EROFS) DIE("reparation refusee a tort");
            refused++; fatx_unmount(&v); continue;
        }
        repair(&v, &r);
        if ((e = snapshot(&v, &ms))) DIE("lecture apres reparation %d", e);
        fatx_unmount(&v);
    }
    printf("ok  %-34s %5d images, %d montables, toutes reparees sauf %d dont l'en-tete ment sur la taille des clusters\n", be ? "corruption aleatoire XTAF" : "corruption aleatoire FATX", rounds, mounted, refused);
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
/* deux reparations de suite d'un dossier racine coupe : tout se retrouve dans FOUND.000, noms compris, et y reste */
static void run_lost(int be, uint32_t ss, uint32_t spc)
{
    const uint64_t size = 512 * 1024; disk d = { calloc(1, size), size, ss, 0, NULL, 0, 0, 0, -1, 0 }; fatx_io io = mkio(&d);
    fatx_vol v; fatx_report r; fatx_node n; model all = { 0 }, once = { 0 }; int i, e, k, per; char p[80]; uint8_t buf[3000], *cut;
    g_what = "racine coupee"; SS = ss; show_found = 1; rs = 9; memset(&r, 0, sizeof r);
    if (fatx_format(&io, size, ss, spc, be, 1) || fatx_mount(&v, &io, size, ss, 0)) DIE("prep");
    per = (int)v.g.cluster_size / 64;
    if (fatx_mkdir(&v, "/tot")) DIE("tot");
    for (i = 0; i < per * 4 / 3 + 6; i++) {
        snprintf(p, sizeof p, i % 5 == 4 ? "/dossier %d" : i % 5 == 3 && i > 5 ? "/dossier 4/f%d" : "/f%d", i);
        if (i % 5 == 4) { if (fatx_mkdir(&v, p)) DIE("mkdir"); continue; }
        for (k = 0; k < (int)sizeof buf; k++) buf[k] = (uint8_t)rnd(256);
        if (fatx_create(&v, p, 0, &n) || (e = fatx_write(&v, &n, 0, buf, rnd(sizeof buf), 0))) DIE("ecriture");
    }
    for (i = 0; i < 3; i++) { snprintf(p, sizeof p, i == 2 ? "/dossier %d/sous/f" : "/dossier %d/sous", per / 5 * 5 + 4); if (i != 1 && (i ? fatx_create(&v, p, 0, NULL) : fatx_mkdir(&v, p))) DIE("sous %s", p); }
    if (snapshot(&v, &all) || fatx_check(&v, 1, &r) || r.severe || r.benign) DIE("depart");
    for (k = 0; k < 3; k++) {                              /* valeur 0, hors limites, ou fin de chaine */
        fatx_vol w; cut = malloc(size); memcpy(cut, d.img, size);
        { disk c = { cut, size, ss, 0, NULL, 0, 0, 0, -1, 0 }; fatx_io ic = mkio(&c); uint32_t x; int found = 0, whole = 0;
          if (fatx_mount(&w, &ic, size, ss, 0) || fx_fat_get(&w, 1, &x) || !fx_valid(&w, x)) DIE("racine d'un seul cluster");
          if (fx_fat_set(&w, 1, k == 2 ? 0xFFFFFFFFu : k ? 0x5555 : 0) || fx_barrier(&w)) DIE("coupe");
          fatx_unmount(&w);
          if (fatx_mount(&w, &ic, size, ss, 0)) DIE("montage");
          repair(&w, &r);
          if (snapshot(&w, &once)) DIE("lecture");
          for (i = 0; i < 3; i++) { if ((e = fatx_check(&w, 1, &r)) || r.fixed || r.severe || r.benign) DIE("reparation suivante %d/%u/%u", e, r.severe, r.benign); }
          if (snapshot(&w, &ms) || !msame(&once, &ms, NULL)) DIE("contenu change par la reparation suivante");
          for (i = 0; i < all.n; i++) {                    /* chaque element : a sa place, ou dans le dossier retrouve */
              int j = mfind(&once, all.e[i].path);
              if (j < 0) { snprintf(p, sizeof p, "/FOUND.000/DIR0000.CHK%.50s", all.e[i].path); j = mfind(&once, p); found++; } else whole++;
              if (j < 0) DIE("%s introuvable", all.e[i].path);
              if (once.e[j].size != all.e[i].size || memcmp(once.e[j].data, all.e[i].data, all.e[i].size)) DIE("%s abime", all.e[i].path);
          }
          if (!found || !whole || once.n != all.n + 2) DIE("%d retrouves, %d en place, %d en tout sur %d", found, whole, once.n, all.n);
          fatx_unmount(&w); }
        free(cut);
    }
    /* disque plein : rien n'est libere ni ecrit, meme apres plusieurs reparations */
    { uint32_t c, x, lost = 0; uint8_t *before = malloc(size);
      if (fx_fat_get(&v, 1, &x) || fx_fat_set(&v, 1, 0xFFFFFFFFu)) DIE("coupe");
      for (c = 1; c <= v.g.clusters; c++) { uint32_t y; if (fx_fat_get(&v, c, &y)) DIE("table"); if (!y && fx_fat_set(&v, c, 0xFFFFFFFFu)) DIE("table"); }
      if (fx_barrier(&v)) DIE("barriere");
      fatx_unmount(&v);
      if (fatx_mount(&v, &io, size, ss, 0)) DIE("montage");
      for (i = 0; i < 3; i++) {
          memcpy(before, d.img, size);
          if (fatx_check(&v, 1, &r) || !r.lost_clusters || r.unsaved_clusters != r.lost_clusters || r.fixed || (i && lost != r.lost_clusters)) DIE("disque plein : %u perdus, %u laisses", r.lost_clusters, r.unsaved_clusters);
          lost = r.lost_clusters;
          if (memcmp(before, d.img, size)) DIE("disque plein : ecriture");
      }
      free(before); }
    fatx_unmount(&v); mfree(&all); mfree(&once); show_found = 0; free(d.img);
    printf("ok  racine coupee, reparations de suite  %s, clusters de %u octets\n", be ? "XTAF" : "FATX", ss * spc);
}
/* un volume FATX, meme abime, est reconnu ; un ancien en-tete sous un autre systeme ne l'est jamais */
static int part_rd(void *c, uint64_t o, void *b, uint32_t n) { return d_rd(c, o, b, n); }
static int ours(const uint8_t *img, uint64_t size) { static uint8_t b[FATX_PAGE]; disk d = { (uint8_t *)img, size, 512, 0, NULL, 0, 0, 0, -1, 0 }; return fatx_recognize(part_rd, &d, 0, size, 512, b, NULL); }
static void run_foreign(int be)
{
    static const struct { const char *name; uint32_t off, len; const char *sig; } t[] = {
        { "LVM", 512, 8, "LABELONE" }, { "ext4", 1080, 2, "\x53\xEF" }, { "F2FS", 1024, 4, "\x10\x20\xF5\xF2" }, { "swap", 4086, 10, "SWAPSPACE2" },
        { "RAID 1.2", 4096, 8, "\xFC\x4E\x2B\xA9\x01\0\0\0" }, { "ISO", 32769, 5, "CD001" }, { "Btrfs", 65600, 8, "_BHRfS_M" }, { "ReiserFS", 65588, 9, "ReIsEr2Fs" },
        { "ZFS", 0x20C00, 8, "\x0C\xB1\xBA\0\0\0\0\0" }, { "RAID 0.90", 0, 12, "\xFC\x4E\x2B\xA9\0\0\0\0\x5A\0\0\0" }, { "RAID 1.0", 1, 8, "\xFC\x4E\x2B\xA9\x01\0\0\0" } };
    const uint64_t size = 4u << 20; disk d = { calloc(1, size + (1u << 20)), size, 512, 0, NULL, 0, 0, 0, -1, 0 }; fatx_io io = mkio(&d); fatx_vol v; uint8_t *good = malloc(size), *b = d.img; uint32_t i, at, root; int k;
    g_what = "autre systeme"; SS = 512; rs = 3;
    if (fatx_format(&io, size, 512, 4, be, 7) || !ours(b, size)) DIE("volume vide");
    if (fatx_mount(&v, &io, size, 512, 0)) DIE("prep");
    fill(&v); root = (uint32_t)v.g.data_off; fatx_unmount(&v); memcpy(good, b, size);
    if (!ours(b, size)) DIE("volume sain");
    for (i = 0; i < sizeof t / sizeof *t; i++) {
        memcpy(b, good, size); at = t[i].off;
        if (at == 1080) { memset(b + 1024, 0, 1024); b[1048] = 2; b[1100] = 1; }
        if (at == 0) at = (uint32_t)size - 65536;
        if (at == 1) { at = (uint32_t)size - 8192; b[at + 144] = (uint8_t)(at / 512); b[at + 145] = (uint8_t)(at / 512 >> 8); }
        memcpy(b + at, t[i].sig, t[i].len);
        memcpy(b + size, b, 1u << 20);
        if (ours(b, size)) DIE("%s : reconnu", t[i].name);
        if (fatx_mount(&v, &io, size, 512, 0) != FATX_EFORMAT) DIE("%s : reparation possible", t[i].name);
        if (memcmp(b, b + size, 1u << 20)) DIE("%s : ecriture", t[i].name);
    }
    memcpy(b, good, size); b[4096 + 2] = b[4096 + 3] = 0; if (!ours(b, size)) DIE("racine coupee");
    memcpy(b, good, size); b[root + 2] = 1; if (!ours(b, size)) DIE("un nom abime");
    memcpy(b, good, size); b[4096] = b[4097] = 0; if (!ours(b, size)) DIE("marqueur de la table perdu");
    memcpy(b, good, size); for (i = 200; i < 3000; i++) b[4096 + i] = (uint8_t)rnd(256); if (!ours(b, size)) DIE("table en partie detruite");
    for (k = 0; k < 200; k++) {                    /* donnees d'un autre systeme, sans signature connue */
        memcpy(b, good, size);
        for (i = 4096; i < root + 2048u; i++) b[i] = (uint8_t)rnd(256);
        if (ours(b, size)) DIE("table et racine detruites : reconnu");
        memcpy(b + 4096, good + 4096, root - 4096); if (ours(b, size)) DIE("racine detruite, ou volume d'une autre taille : reconnu");
    }
    memcpy(b, good, size); memset(b + 4096, 0, size - 4096); if (ours(b, size)) DIE("tout a zero : reconnu");
    memcpy(b, good, size); memset(b + 4096, 0xFF, size - 4096); if (ours(b, size)) DIE("tout a FF : reconnu");
    free(d.img); free(good);
    printf("ok  ancien en-tete sous un autre systeme  %s\n", be ? "XTAF" : "FATX");
}
/* zones que BitLocker garde : jamais ecrites, meme volume plein, repare et vide */
static void wr32(uint8_t *p, uint32_t x) { int i; for (i = 0; i < 4; i++) p[i] = (uint8_t)(x >> 8 * i); }
static void run_zones(int be, uint32_t ss, uint32_t spc, int togo, uint32_t shift)
{
    const uint64_t size = 6u << 20; disk d = { calloc(1, size), size, ss, 0, NULL, 0, 0, 0, -1, 0 }; fatx_io io = mkio(&d); fatx_vol v; fatx_node n; fatx_report rep; fatx_zone z[FATX_ZONES]; uint8_t *mark = malloc(size); uint32_t i, k, done, had; int c, e; char p[20]; static uint8_t a[50000];
    static const uint8_t id[16] = { 0x3B, 0xD6, 0x67, 0x49, 0x29, 0x2E, 0xD8, 0x4A, 0x83, 0x99, 0xF6, 0xA3, 0x39, 0xE3, 0xD0, 0x01 };
    const uint32_t at[4] = { 0x100000 + shift, 0x280000 + 3 * shift, 0x401000 + 5 * shift, 0x500000 + shift }; static uint8_t w[4096]; uint8_t *b = d.img;
    g_what = "zones reservees"; SS = ss;
    if (fatx_bitlocker_zones(part_rd, &d, size, ss, w, z)) DIE("volume ordinaire");
    memcpy(b + 3, "-FVE-FS-", 8); if (fatx_bitlocker_zones(part_rd, &d, size, ss, w, z) != -1) DIE("zones inconnues");
    memcpy(b + 160, id, 16); for (i = 0; i < 3; i++) for (k = 0; k < 4; k++) b[176 + 8 * i + k] = (uint8_t)(at[i] >> 8 * k);
    if (fatx_bitlocker_zones(part_rd, &d, size, ss, w, z) != -1) DIE("zones sans copie");
    for (i = 1; i < 3; i++) { memcpy(b + at[i], "-FVE-FS-", 8); for (k = 0; k < 16; k++) b[at[i] + 32 + k / 4 * 8 + k % 4] = (uint8_t)(at[k / 4] >> 8 * (k % 4)); }      /* la premiere copie est abimee */
    if ((c = fatx_bitlocker_zones(part_rd, &d, size, ss, w, z)) != 4 || z[2].off != at[2] || z[3].off != at[3]) DIE("zones");
    /* BitLocker To Go : le debut deplace est bien plus long, et ses places sont ailleurs dans le premier secteur */
    if (togo) { memset(b, 0, 512); memcpy(b + 3, "MSWIN4.1", 8); memcpy(b + 424, id, 16); for (i = 0; i < 3; i++) for (k = 0; k < 4; k++) b[440 + 8 * i + k] = (uint8_t)(at[i] >> 8 * k);
        for (i = 1; i < 3; i++) { b[at[i] + 28] = (uint8_t)(0x98000 / ss); b[at[i] + 29] = (uint8_t)(0x98000 / ss >> 8); } if (fatx_bitlocker_zones(part_rd, &d, size, ss, w, z) != 4 || z[1].off != at[1] || z[3].off != at[3] || z[3].len != 0x98000) DIE("BitLocker To Go");
        for (i = 1; i < 3; i++) b[at[i] + 30] = 0x40;
        if (fatx_bitlocker_zones(part_rd, &d, size, ss, w, z) != 4 || z[3].len != size - at[3]) DIE("debut deplace trop long"); for (i = 1; i < 3; i++) b[at[i] + 30] = 0; memcpy(b + 160, id, 16); memcpy(b + 176, b + 440, 24); }
    /* chiffrement en cours : autre identifiant, descripteurs, deux cartes et leurs journaux */
    { static const uint8_t busy[16] = { 0x3B, 0x4D, 0xA8, 0x92, 0x80, 0xDD, 0x0E, 0x4D, 0x9E, 0x4E, 0xB1, 0xE3, 0x28, 0x4E, 0xAE, 0xD8 }; const uint32_t e[6] = { 0x30000, 0x38000, 0x40000, 0x48000, 0x50000, 0x60000 };
      memcpy(b + 160, busy, 16); if (fatx_bitlocker_zones(part_rd, &d, size, ss, w, z) != -1) DIE("chiffrement sans descripteur"); wr32(b + 200, e[0]); wr32(b + 208, e[1]);
      memcpy(b + e[1], "FVE-EOW", 8); b[e[1] + 11] = 0x10; wr32(b + e[1] + 24, 0x8000); wr32(b + e[1] + 32, 2); wr32(b + e[1] + 40, e[0]); wr32(b + e[1] + 48, e[1]); wr32(b + e[1] + 56, e[2]); wr32(b + e[1] + 64, e[3]);
      for (i = 0; i < 2; i++) { memcpy(b + e[2 + i], "FVE-EOWBM", 10); wr32(b + e[2 + i] + 12, 0x4000); wr32(b + e[2 + i] + 36, e[4 + i]); }
      if (fatx_bitlocker_zones(part_rd, &d, size, ss, w, z) != 10 || z[3].off != at[3] || z[4].off != e[0] || z[5].real != 0x1000 || z[6].off != e[2] || z[8].len != 0x4000 || z[9].off != e[5] || z[9].len != 0x8000) DIE("zones pendant un chiffrement");
      b[e[3] + 40] = 1; if (fatx_bitlocker_zones(part_rd, &d, size, ss, w, z) != -1) DIE("journal hors du volume"); memcpy(b + 160, id, 16); }
    b[178] = 0x60; if (fatx_bitlocker_zones(part_rd, &d, size, ss, w, z) != -1) DIE("zone hors du volume"); b[178] = 0x10; fatx_bitlocker_zones(part_rd, &d, size, ss, w, z); memset(b, 0, size);
    { fatx_zone y = { 4096, 512 }; if (fatx_format_around(&io, size, ss, spc, be, 1, &y, 1) != FATX_EINVAL || d.img[0]) DIE("table sur une zone"); }
    if (fatx_format_around(&io, size, ss, spc, be, 1, z, c) || fatx_mount(&v, &io, size, ss, 0) || !fatx_zones_reserved(part_rd, &d, &v.g, be, z, c, w)) DIE("prep");
    /* volume cree sans les zones : reservees tant que rien n'y est ; ensuite, fichiers nommes et rien d'ecrit */
    { fatx_vol o; uint8_t *was = malloc(size); if (fatx_format(&io, size, ss, spc, be, 1) || fatx_mount(&o, &io, size, ss, 0) || fatx_reserve(&o, z, c, 0) || fatx_zones_reserved(part_rd, &d, &o.g, be, z, c, w) || fatx_reserve(&o, z, c, 1) || !fatx_zones_reserved(part_rd, &d, &o.g, be, z, c, w)) DIE("reserver ensuite"); fatx_unmount(&o);
      if (fatx_format(&io, size, ss, spc, be, 1) || fatx_mount(&o, &io, size, ss, 0)) DIE("prep"); memset(a, 1, sizeof a);
      for (k = 0; o.free_count > 120000 / o.g.cluster_size; k++) { snprintf(p, sizeof p, "/f%u", k); if (fatx_create(&o, p, 0, &n) || fatx_write(&o, &n, 0, a, sizeof a, 0)) DIE("prep"); }
      memcpy(was, b, size); if ((e = fatx_reserve(&o, z, c, 1)) < 256 * 1024 / (int)o.g.cluster_size) DIE("clusters occupes : %d", e); memset(&rep, 0, sizeof rep); if (fatx_check(&o, 0, &rep) || rep.severe < 4 || rep.severe > 12 + z[3].len / 50000 || rep.benign) DIE("fichiers sur les zones : %u", rep.severe); fatx_unmount(&o); if (memcmp(was, b, size)) DIE("ecriture"); free(was);
      if (fatx_format_around(&io, size, ss, spc, be, 1, z, c)) DIE("prep"); }
    { uint8_t *e = b + 4096 + ((z[1].off - v.g.data_off) / v.g.cluster_size + 1) * v.g.entry_size; uint8_t o[4]; memcpy(o, e, 4); memset(e, 0, 2); if (fatx_zones_reserved(part_rd, &d, &v.g, be, z, c, w)) DIE("zone libre"); memcpy(e, o, 4); }
    had = v.free_count; memset(mark, 0, size); for (k = 0; k < 4; k++) { memset(d.img + z[k].off, 0x5A, z[k].len); memset(mark + z[k].off, 1, z[k].len); }
    if (had >= v.g.clusters - (3 * 65536 + z[3].len) / v.g.cluster_size) DIE("clusters non reserves");
    for (k = 0; k < 400; k++) { snprintf(p, sizeof p, "/f%u", k); if (fatx_create(&v, p, 0, &n)) break; for (i = 0; i < sizeof a; i++) a[i] = (uint8_t)k; if ((e = fatx_write(&v, &n, 0, a, sizeof a, 0))) { if (e != FATX_ENOSPC) DIE("ecriture %d", e); break; } }
    if (v.free_count > 60000 / v.g.cluster_size) DIE("volume pas plein : %u", v.free_count);
    memset(&rep, 0, sizeof rep); if (fatx_check(&v, 1, &rep) || rep.severe || rep.lost_clusters) DIE("reparation");
    for (i = 0; i < k; i++) { snprintf(p, sizeof p, "/f%u", i); if (fatx_lookup(&v, p, &n) || fatx_read(&v, &n, 0, a, sizeof a, &done) || done != sizeof a || a[0] != (uint8_t)i || a[done - 1] != (uint8_t)i) DIE("contenu"); if (fatx_unlink(&v, p)) DIE("effacer"); }
    snprintf(p, sizeof p, "/f%u", k); fatx_unlink(&v, p); if (v.free_count > had) DIE("zones rendues"); fatx_unmount(&v);
    for (i = 0; i < size; i++) if (mark[i] && d.img[i] != 0x5A) DIE("zone ecrite a %x", i);
    free(d.img); free(mark); printf("ok  zones reservees par BitLocker%s  %s, clusters de %u, decalage %u\n", togo ? " To Go" : "", be ? "XTAF" : "FATX", ss * spc, shift);
}
/* la partition change de taille, pas le volume : tout reste lisible, rien n'est ecrit, et tout revient avec la taille d'origine */
static void run_moved(int be, uint32_t ss, uint32_t spc, uint64_t from, uint64_t to, int files, int want)
{
    uint64_t max = from > to ? from : to; disk d = { malloc(max), from, ss, 0, NULL, 0, 0, 0, -1, 0 }; fatx_io io = mkio(&d);
    fatx_vol v; fatx_report r; fatx_node n; model all = { 0 }; int i, e; char p[80]; uint8_t buf[600], *was = malloc(max); uint64_t o;
    g_what = "partition d'une autre taille"; SS = ss; rs = 21; memset(&r, 0, sizeof r);
    for (o = 0; o < max; o++) d.img[o] = (uint8_t)rnd(256);
    if (fatx_format(&io, from, ss, spc, be, 1) || fatx_mount(&v, &io, from, ss, 0) || v.moved) DIE("prep");
    if (fatx_mkdir(&v, "/dossier")) DIE("mkdir");
    for (i = 0; i < files; i++) {
        snprintf(p, sizeof p, i % 4 == 3 ? "/dossier/f%d" : "/fichier %d", i);
        for (e = 0; e < (int)sizeof buf; e++) buf[e] = (uint8_t)rnd(256);
        if (fatx_create(&v, p, 0, &n) || fatx_write(&v, &n, 0, buf, rnd(sizeof buf), 0)) DIE("ecriture");
    }
    if ((e = snapshot(&v, &all)) || (e = fatx_check(&v, 1, &r)) || r.severe || v.moved) DIE("depart %d, %u, %d", e, r.severe, v.moved);
    fatx_unmount(&v); memcpy(was, d.img, max);
    d.size = to;
    if ((e = fatx_mount(&v, &io, to, ss, 0)) || v.moved != want) DIE("montage %d, %d au lieu de %d", e, v.moved, want);
    if (snapshot(&v, &ms) || !msame(&all, &ms, NULL)) DIE("fichiers perdus de vue");
    if (want && (fatx_mkdir(&v, "/x") != FATX_EROFS || fatx_check(&v, 1, &r) != FATX_EROFS)) DIE("ecriture acceptee");
    if (fatx_check(&v, 0, &r) || r.severe || r.benign) DIE("%u problemes graves, %u benins", r.severe, r.benign);
    fatx_unmount(&v);
    if (memcmp(was, d.img, max)) DIE("volume modifie");
    d.size = from;
    if (fatx_mount(&v, &io, from, ss, 0) || v.moved || snapshot(&v, &ms) || !msame(&all, &ms, NULL)) DIE("retour a la taille d'origine");
    fatx_unmount(&v); mfree(&all); free(d.img); free(was);
    printf("ok  %-34s %s, %u Kio puis %u Kio\n", g_what, be ? "XTAF" : "FATX", (unsigned)(from >> 10), (unsigned)(to >> 10));
}
/* tailles, clusters et contenus au hasard, sur un disque qui garde les restes des formatages precedents */
static void run_resized(int rounds)
{
    const uint64_t max = 48u << 20; uint8_t *img = calloc(1, max), *was = malloc(max); int i, k, e, nr, moved = 0, cut = 0, same = 0, lost = 0;
    g_what = "tailles au hasard"; rs = 4321;
    for (i = 0; i < rounds; i++) {
        uint32_t ss = rnd(4) ? 512 : 4096, spc = ss == 512 ? 1u << rnd(7) : 1u << rnd(4), be = rnd(2), sm = rnd(3), last = 0, u; fatx_geom ga, gb;
        uint64_t from = (uint64_t)(400 + rnd(rnd(3) ? 11000 : 3000)) * 4096, to = sm == 2 ? from + 4096 * (uint64_t)rnd(600) : (uint64_t)(400 + rnd(rnd(3) ? 11000 : 3000)) * 4096;
        disk d = { img, from, ss, 0, NULL, 0, 0, 0, -1, 0 }; fatx_io io = mkio(&d); fatx_vol v; fatx_report r; fatx_node n; char p[80]; static uint8_t buf[70000];
        g_op = i; SS = ss; memset(&r, 0, sizeof r);
        if (sm == 1) to = from > 4096 * 700 ? from - 4096 * (uint64_t)rnd(300) : from;
        if (fatx_geometry(from, ss, spc, &ga) || fatx_geometry(to, ss, spc, &gb)) continue;
        if (fatx_format(&io, from, ss, spc, (int)be, (uint32_t)i) || fatx_mount(&v, &io, from, ss, 0) || v.moved) DIE("volume neuf");
        nr = 1 + (int)rnd(rnd(2) ? 90 : 12);
        if (rnd(6) == 0) v.hint = ga.clusters - rnd(20) - 1;      /* des fichiers tout au bout */
        for (k = 0; k < nr; k++) {
            const char *in = k > 4 && rnd(3) == 0 ? "/d3" : "";
            snprintf(p, sizeof p, k % 5 == 3 ? "%s/d%d" : "%s/element %d", k % 5 == 3 ? "" : in, k);
            e = k % 5 == 3 ? fatx_mkdir(&v, p) : fatx_create(&v, p, 0, &n);
            if (!e && k % 5 != 3 && rnd(4)) e = fatx_write(&v, &n, 0, buf, 1 + rnd(rnd(3) ? 3000 : sizeof buf), 0);
            if (e == FATX_ENOSPC) break;
            if (e) DIE("ecriture %d", e);
        }
        for (k = 0; k < 6; k++) { snprintf(p, sizeof p, "/element %u", rnd((uint32_t)nr)); if ((e = fatx_unlink(&v, p)) && e != FATX_ENOENT) DIE("suppression %d", e); }
        fatx_unmount(&v);
        if (fatx_mount(&v, &io, from, ss, 0) || v.moved || fatx_check(&v, 1, &r) || r.severe || v.moved) DIE("taille d'origine : detection a tort, %d", v.moved);
        { fatx_dir it; fatx_node root; uint32_t c, x; k = 0; if (fatx_lookup(&v, "/", &root) || fatx_opendir(&v, &root, &it)) DIE("racine"); while (fatx_readdir(&v, &it, &n) > 0) k += n.first && (uint64_t)n.first * ga.entry_size < gb.fat_len;
          for (c = 1; c <= v.g.clusters; c++) { if (fx_fat_get(&v, c, &x)) DIE("table"); if (x) last = c; } }
        fatx_unmount(&v); memcpy(was, img, max); d.size = to;
        e = fatx_mount(&v, &io, to, ss, 0);
        u = ga.fat_len == gb.fat_len ? 0 : FATX_MOVED;
        if (e == FATX_EFORMAT && u) { if (memcmp(was, img, max)) DIE("volume modifie"); lost++; continue; }
        if (e) DIE("montage %d", e);
        if (u && v.moved != FATX_MOVED) { if (k) DIE("%u -> %u, clusters de %u : table de %u puis %u, non detecte (%d), %d elements", (unsigned)from, (unsigned)to, ss * spc, (unsigned)ga.fat_len, (unsigned)gb.fat_len, v.moved, k); fatx_unmount(&v); continue; }
        if (u && !k) { fatx_unmount(&v); continue; }       /* volume vide : rien a perdre */
        if (u && (v.g.data_off != ga.data_off || v.g.entry_size != ga.entry_size)) DIE("mauvaise racine");
        if (!u && v.moved && last <= gb.clusters) DIE("detection a tort");
        k = fatx_check(&v, 1, &r);
        if (u ? k != FATX_EROFS : last > gb.clusters ? k != FATX_EROFS || v.moved != FATX_CUT : k || r.severe || r.fixed) DIE("reparation %d, %u graves, %d, dernier %u sur %u", k, r.severe, v.moved, last, gb.clusters);
        if (u) moved++; else if (last > gb.clusters) cut++; else same++;
        fatx_unmount(&v);
        if ((u || last > gb.clusters) && memcmp(was, img, max)) DIE("volume modifie");
    }
    printf("ok  %-34s %5d volumes : %d deplaces, %d coupes, %d sans effet, %d refuses\n", "tailles au hasard", rounds, moved, cut, same, lost);
    free(img); free(was);
}
#define CHK_(x) do { if (!(x)) DIE("%s", #x); } while (0)
/* premier secteur imite pendant l'activation de BitLocker : coupe a chaque ecriture, l'original revient toujours */
static uint8_t mk[2][FATX_PAGE]; static int mk_left;            /* 0 : memoire du disque, 1 : disque */
static int mk_rd(void *c, uint64_t o, void *p, size_t n) { (void)c; memcpy(p, mk[0] + o, n); return 0; }
static int mk_wr(void *c, uint64_t o, const void *p, size_t n) { (void)c; if (!mk_left) return -1; mk_left--; memcpy(mk[0] + o, p, n); return 0; }
static int mk_fl(void *c) { (void)c; if (!mk_left) return -1; mk_left--; memcpy(mk[1], mk[0], FATX_PAGE); return 0; }
static void run_mask(void)
{
    static uint8_t orig[FATX_PAGE]; fatx_io io; uint32_t sec, k, cuts, lost, kept; int fill, on, e; memset(&io, 0, sizeof io); 
    io.read = mk_rd; io.write = mk_wr; io.flush = mk_fl; io.alloc = d_al; io.release = d_re;
    for (sec = 512; sec <= 4096; sec *= 8) for (fill = 0; fill < 256; fill += 255) for (on = 0; on < 2; on++) for (kept = 0; kept < 2; kept++) for (cuts = 0, e = -1; e < 0; cuts++) {
        for (k = 0; k < FATX_PAGE; k++) orig[k] = (uint8_t)(k < 600 ? (int)k * 7 : fill);
        memcpy(orig, on ? "FATX" : "XTAF", 4); memcpy(mk[0], orig, FATX_PAGE); memcpy(mk[1], orig, FATX_PAGE); mk_left = 99;
        if (!on) CHK_(!fatx_mask(&io, 1u << 28, sec) && fatx_masked(mk[1]));
        mk_left = (int)cuts; e = on ? fatx_mask(&io, 1u << 28, sec) : fatx_unmask(&io, sec); lost = e < 0;
        if (kept) memcpy(mk[1], mk[0], FATX_PAGE); else memcpy(mk[0], mk[1], FATX_PAGE);         /* l'ecriture non videe est arrivee, ou pas */
        if (!lost) CHK_(on ? e == 0 && fatx_masked(mk[1]) : e == 1 && !memcmp(mk[1], orig, FATX_PAGE));
        mk_left = 99; CHK_(fatx_unmask(&io, sec) >= 0); CHK_(!memcmp(mk[1], orig, FATX_PAGE - 512));
        for (k = FATX_PAGE - 512; k < FATX_PAGE; k++) CHK_(mk[1][k] == fill || mk[1][k] == 0xFF); }
    memcpy(mk[0], orig, FATX_PAGE); mk[0][4000] = 1; memcpy(mk[1], mk[0], FATX_PAGE); mk_left = 99; CHK_(fatx_mask(&io, 1u << 28, 512) == FATX_EINVAL && mk_left == 99);
    memset(mk[0], 5, FATX_PAGE); CHK_(fatx_mask(&io, 1u << 28, 512) == FATX_EFORMAT && !fatx_unmask(&io, 512) && mk_left == 99);
    printf("premier secteur imite : bon\n");
}
int main(int ac, char **av)
{
    int n = ac > 1 ? atoi(av[1]) : 400; unsigned s, S = ac > 2 ? (unsigned)atoi(av[2]) : 3;
    setvbuf(stdout, NULL, _IONBF, 0);
    { int be; for (be = 0; be < 2; be++) {
        run_moved(be, 512, 2, 4 << 20, 16 << 20, 20, FATX_MOVED); run_moved(be, 512, 2, 16 << 20, 4 << 20, 20, FATX_MOVED);
        run_moved(be, 512, 32, 26 << 20, 31 << 20, 120, 0);              /* la table garde sa longueur */
        run_moved(be, 512, 32, 30 << 20, 34 << 20, 120, FATX_MOVED); run_moved(be, 512, 32, 30 << 20, 70 << 20, 120, FATX_MOVED);
        run_moved(be, 512, 32, 70 << 20, 30 << 20, 120, FATX_MOVED); run_moved(be, 4096, 1, 20 << 20, 60 << 20, 100, FATX_MOVED);
        run_moved(be, 512, 1, 20 << 20, 40 << 20, 30, FATX_MOVED); run_moved(be, 512, 1, 40 << 20, 20 << 20, 30, FATX_MOVED);      /* 16 et 32 bits */
        run_moved(be, 512, 1, 40 << 20, 90 << 20, 30, FATX_MOVED); run_moved(be, 512, 1, 90 << 20, 40 << 20, 30, FATX_MOVED); } }
    run_mask(); run_resized(n * 3); run_limits(); run_zones(0, 512, 2, 0, 0); run_zones(1, 512, 32, 1, 0); run_zones(0, 4096, 4, 1, 0); run_zones(0, 512, 32, 1, 512); run_zones(1, 512, 2, 0, 3584); run_zones(0, 512, 8, 1, 1536); run_zones(1, 4096, 4, 0, 4096); run_foreign(0); run_foreign(1); run_unplug(); run_lost(0, 512, 2); run_lost(1, 512, 2); run_lost(0, 512, 4); run_lost(1, 4096, 1); run_fuzz(n * 25, 0); run_fuzz(n * 25, 1);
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
