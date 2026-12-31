/* Coupures simulees a partir du journal de ecrire.exe (programme natif : gcc coupure.c ../../core/fatx*.c).
 * Usage : coupure image_de_depart secteur prefixe nombre graine
 * A chaque essai, le courant est coupe apres une ecriture au hasard. Ce qui precede le dernier vidage est sur le disque ;
 * des ecritures suivantes, seule une partie des secteurs, choisie au hasard, y est aussi.
 * REPRISE=1 : le journal fatxfsd.jnl est ensuite rejoue, comme au montage, et le volume doit etre sans aucun defaut.
 * REPRISE=2 : la reprise est elle-meme coupee, jusqu'a trois fois, avant d'aller au bout.
 * REPRISE=3 : une console (le coeur fatx.c) cree, supprime et deplace des fichiers avant la reprise.
 * COPIE=prefixe : garde une image coupee sur 25, pour la monter ensuite avec le driver.
 * Un TRIM compte comme une ecriture qui detruit la zone.
 * Si le journal a des lignes S (disque sans « Suppression rapide »), les operations depuis la derniere sont toutes en cours.
 * Le volume doit rester valide, et tout fichier que les operations en cours ne touchent pas doit etre intact. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../core/fatx.h"
#include "../../core/fatx_journal.h"
typedef struct { uint64_t off; uint32_t len; uint8_t *d; } wr;
typedef struct { char *path; int dir; uint32_t seed, size; } ent;
typedef struct { ent *e; int n; } state;
static wr *W; static int nW, trims; static uint8_t *base, *img; static uint64_t size; static uint32_t sec;
static struct { int nw; int first, last; } *O; static int nO; static char **L; static int nL;
static struct { int nw, op; } *S; static int nS; static struct { int nw, op; ent e; } *Y; static int nY;   /* tout vide, un fichier vide */
static state cur;                                      /* etat du modele avant l'operation i */
static int rd(void *c, uint64_t o, void *b, size_t n) { (void)c; if (o + n > size) return 1; memcpy(b, img + o, n); return 0; }
static int wrt(void *c, uint64_t o, const void *b, size_t n) { (void)c; if (o + n > size) return 1; memcpy(img + o, b, n); return 0; }
static int fl(void *c) { (void)c; return 0; }
static void *al(void *c, size_t n) { (void)c; return malloc(n); }
static void re(void *c, void *p) { (void)c; free(p); }
static uint8_t gen(uint32_t s, uint32_t i) { uint32_t x = (s + i / 4) * 2654435761u; x ^= x >> 15; return (uint8_t)(x >> 8 * (i & 3)); }
static int find(state *s, const char *p) { int i; for (i = 0; i < s->n; i++) if (!strcmp(s->e[i].path, p)) return i; return -1; }
static void del(state *s, int i) { free(s->e[i].path); s->e[i] = s->e[--s->n]; }
static int under(const char *p, const char *d) { size_t n = strlen(d); return !strncmp(p, d, n) && p[n] == '/'; }
static void set(state *s, const char *p, int dir, uint32_t seed, uint32_t sz) { int i = find(s, p); if (i < 0) { s->e = realloc(s->e, (s->n + 1) * sizeof(ent)); i = s->n++; s->e[i].path = strdup(p); } s->e[i].dir = dir; s->e[i].seed = seed; s->e[i].size = sz; }
static void apply(state *s, char *l)
{
    char t[2000], *b; strcpy(t, l); b = strchr(t, '\t'); if (b) *b++ = 0;
    if (*l == '-') { int i = find(s, t + 2); if (i >= 0) del(s, i); }
    else if (*l == 'D') set(s, t + 2, 1, 0, 0);
    else if (*l == 'F') { uint32_t a, c; int k; sscanf(l, "F %u %u %n", &a, &c, &k); set(s, l + k, 0, a, c); }
    else { int i; if (*l == 'R' && (i = find(s, b)) >= 0) del(s, i); for (i = 0; i < s->n; i++) if (!strcmp(s->e[i].path, t + 2) || under(s->e[i].path, t + 2)) { char q[2000]; snprintf(q, sizeof q, "%s%s", b, s->e[i].path + strlen(t + 2)); free(s->e[i].path); s->e[i].path = strdup(q); } }
}
/* une operation en cours, avant celle-ci, a-t-elle deja donne cette taille a ce chemin, par exemple en renommant ? */
static int had(int first, int op, const char *p, uint32_t z)
{
    state s = { malloc((cur.n + 1) * sizeof(ent)), cur.n }; int i, j, r = 0; for (i = 0; i < s.n; i++) { s.e[i] = cur.e[i]; s.e[i].path = strdup(cur.e[i].path); }
    for (i = first; i < op && !r; i++) for (j = O[i].first; j < O[i].last; j++) { int q; apply(&s, L[j]); if ((q = find(&s, p)) >= 0 && s.e[q].size == z) r = 1; }
    while (s.n) del(&s, s.n - 1); free(s.e); return r;
}
/* chemins qu'une operation touche */
static int touched(int a, int b, const char *p)
{ int i, j; for (i = a; i <= b; i++) for (j = O[i].first; j < O[i].last; j++) { char t[2000], *q, *x = t + 2; if (*L[j] == 'F') { int k; sscanf(L[j], "F %*u %*u %n", &k); if (!strcmp(L[j] + k, p)) return 1; continue; } strcpy(t, L[j]); q = strchr(t, '\t'); if (q) *q++ = 0; if (!strcmp(x, p) || under(p, x) || (q && (!strcmp(q, p) || under(p, q)))) return 1; } return 0; }
static int cross; static void prob(void *c, int code, uint32_t cl, const char *n) { (void)c; if (code == FATX_P_DUPLICATE) cross++; else if (code < 100) printf("    probleme %d cluster %u %s\n", code, cl, n ? n : ""); }
static const fatx_io io = { 0, rd, wrt, fl, al, re, 0 };
static int intact(fatx_vol *v, ent *e)
{ fatx_node n; uint32_t o = 0, got, i; static uint8_t b[65536]; if (fatx_lookup(v, e->path, &n)) return 1; if (!!(n.attr & 16) != e->dir) return 2; if (e->dir) return 0; if (n.size != e->size) return 3;
  while (o < n.size) { if (fatx_read(v, &n, o, b, sizeof b, &got) || !got) return 4; for (i = 0; i < got; i++) if (b[i] != gen(e->seed, o + i)) return 5; o += got; } return 0; }
/* reprise du journal : les ecritures depuis le dernier vidage sont gardees, pour pouvoir couper */
static wr Q[4096]; static int nQ, left, stops, recov, touche, stale_bad;
static int jw(void *c, uint64_t o, const void *b, size_t n) { wr *q; if (o + n > size || !left) return 1; if (left > 0) left--; if (nQ == 4096) return 1; q = &Q[nQ++]; q->off = o; q->len = n; q->d = malloc(n); memcpy(q->d, img + o, n); return wrt(c, o, b, n); }
static int jf(void *c) { (void)c; if (!left) return 1; if (left > 0) left--; while (nQ) free(Q[--nQ].d); return 0; }
static const fatx_io jio = { 0, rd, jw, jf, al, re, 0 };
static int replay(int budget, fxj_report *p)
{
    fxj j; int e; left = budget; nQ = 0; e = fxj_open(&j, &jio, size, sec, p);
    if (budget >= 0 && !left) { int i; stops++; for (i = nQ - 1; i >= 0; i--) { uint32_t o; for (o = 0; o < Q[i].len; o += sec) if (lrand48() & 1) memcpy(img + Q[i].off + o, Q[i].d + o, sec); } }
    while (nQ) free(Q[--nQ].d);
    return e;
}
static ent K[16]; static int nK; static char *gone[8]; static int nG;
static int is_gone(const char *p) { int i; for (i = 0; i < nG; i++) if (!strcmp(gone[i], p) || under(p, gone[i])) return 1; return 0; }
static void console(int first, int last)
{
    static uint8_t b[300000]; fatx_vol v; int i, n = 1 + lrand48() % 8; uint32_t k; fatx_node f; for (i = 0; i < nK; i++) free(K[i].path); nK = nG = 0;
    if (fatx_mount(&v, &io, size, sec, 0)) return;
    while (n--) { int w = lrand48() % 4; ent *e = cur.n ? &cur.e[lrand48() % cur.n] : 0; char p[700];
        if (w > 1 && (!e || touched(first, last, e->path) || is_gone(e->path) || e->dir || nG == 8)) w = 0;
        if (w <= 1) { ent *q = &K[nK]; if (nK == 16) break; sprintf(p, "console%d", nK); q->seed = lrand48(); q->size = lrand48() % 3 ? lrand48() % sizeof b : lrand48() % 900; q->dir = 0;
            for (k = 0; k < q->size; k++) b[k] = gen(q->seed, k); if (fatx_create(&v, p, 32, &f)) continue; if (q->size && fatx_write(&v, &f, 0, b, q->size, 0)) { fatx_unlink(&v, p); continue; } q->path = strdup(p); nK++; }
        else if (w == 2) { if (!fatx_unlink(&v, e->path)) gone[nG++] = e->path; }
        else { sprintf(p, "bouge%d", nK); if (nK == 16 || fatx_rename(&v, e->path, p, 0)) continue; gone[nG++] = e->path; K[nK] = *e; K[nK++].path = strdup(p); } }
    fatx_unmount(&v);
}
int main(int c, char **a)
{
    FILE *f; char s[2100]; int i, t, tries, bad = 0, dup = 0, lost = 0, nchk = 0, full = 0, nflu = 0, sans = !!getenv("SANS_VIDAGE"), rep = getenv("REPRISE") ? atoi(getenv("REPRISE")) : 0; long k; (void)c;
    f = fopen(a[1], "rb"); fseek(f, 0, SEEK_END); size = ftell(f); rewind(f); base = malloc(size); img = malloc(size); if (fread(base, 1, size, f) != size) return 2; fclose(f); sec = atoi(a[2]);
    snprintf(s, sizeof s, "%s.log", a[3]); f = fopen(s, "rb"); for (;;) { wr w; if (fread(&w.off, 8, 1, f) != 1) break; if (fread(&w.len, 4, 1, f) != 1) break; if (w.len >> 31) { w.len &= 0x7fffffff; w.d = malloc(w.len); memset(w.d, 0xA5, w.len); trims++; } else { w.d = w.len ? malloc(w.len) : 0; if (w.len && fread(w.d, 1, w.len, f) != w.len) break; } if (!(nW & 1023)) W = realloc(W, (nW + 1024) * sizeof *W); W[nW++] = w; } fclose(f);
    snprintf(s, sizeof s, "%s.txt", a[3]); f = fopen(s, "r");
    while (fgets(s, sizeof s, f)) { char *p; s[strcspn(s, "\r\n")] = 0; for (p = s; *p; p++) if (*p == '\\') *p = '/';
        if (*s == 'O') { O = realloc(O, (nO + 1) * sizeof *O); sscanf(s, "O %*d %d", &O[nO].nw); O[nO].first = O[nO].last = nL; nO++; }
        else if (*s == 'S') { S = realloc(S, (nS + 1) * sizeof *S); S[nS].nw = atoi(s + 2); S[nS++].op = nO; }
        else if (*s == 'Y') { int q; Y = realloc(Y, (nY + 1) * sizeof *Y); sscanf(s, "Y %d %u %u %n", &Y[nY].nw, &Y[nY].e.seed, &Y[nY].e.size, &q); Y[nY].e.dir = 0; Y[nY].e.path = strdup(s + q); Y[nY++].op = nO - 1; }
        else { L = realloc(L, (nL + 1) * sizeof *L); L[nL++] = strdup(s); O[nO - 1].last = nL; } } fclose(f);
    tries = atoi(a[4]); srand48(atol(a[5]));
    { long *cut = malloc(tries * sizeof *cut); int m = 0, done = 0, op = 0, j; uint8_t *solid = malloc(size); memcpy(solid, base, size);
      for (i = 0; i < tries; i++) cut[i] = lrand48() % (nW + 1);
      for (i = 0; i < tries; i++) for (j = i; j > 0 && cut[j] < cut[j - 1]; j--) { k = cut[j]; cut[j] = cut[j - 1]; cut[j - 1] = k; }
      /* solid : tout ce qui precede le vidage numero done ; cur : modele avant l'operation op */
      for (t = 0; t < tries; t++) {
        fatx_vol v; fatx_report r; int e, first, last, code, b0 = bad; long fl0 = cut[t]; int mode = lrand48() % 3;
        if (sans) fl0 = fl0 > 40 ? fl0 - 40 : 0; else while (fl0 > 0 && W[fl0 - 1].len) fl0--;   /* SANS_VIDAGE : controle du test lui-meme */
        for (; done < fl0; done++) if (W[done].len) memcpy(solid + W[done].off, W[done].d, W[done].len);
        memcpy(img, solid, size);
        for (k = fl0; k < cut[t]; k++) { uint32_t o; if (mode == 0) { memcpy(img + W[k].off, W[k].d, W[k].len); continue; } if (mode == 1 && lrand48() & 1) continue; for (o = 0; o < W[k].len; o += sec) if (mode == 1 || lrand48() & 1) memcpy(img + W[k].off + o, W[k].d + o, sec); }
        first = op; while (first + 1 < nO && O[first + 1].nw < fl0) first++;       /* operation en cours au dernier vidage */
        if (nS) { for (j = 0; j + 1 < nS && S[j + 1].nw <= fl0; j++) ; first = S[j].op; }
        last = first; while (last + 1 < nO && O[last + 1].nw < cut[t]) last++;
        for (; op < first; op++) for (j = O[op].first; j < O[op].last; j++) apply(&cur, L[j]);
        nG = nK = 0;
        if (getenv("IMAGE") && cut[t] == atol(getenv("IMAGE"))) { f = fopen("/tmp/coupee.img", "wb"); fwrite(img, 1, size, f); fclose(f); }   /* IMAGE=n : garde l'image coupee avant l'ecriture n */
        if (getenv("COPIE") && t % 25 == 0) { char q[700]; snprintf(q, sizeof q, "%s%d.img", getenv("COPIE"), t / 25); f = fopen(q, "wb"); fwrite(img, 1, size, f); fclose(f); }
        if (rep) {
            fxj_report p; uint32_t before = 0;
            if (rep == 3) { console(first, last); memset(&r, 0, sizeof r); if (!fatx_mount(&v, &io, size, sec, 1)) { fatx_check(&v, 0, &r); before = r.severe; fatx_unmount(&v); } }
            if (rep == 2) for (i = lrand48() % 3 + 1; i; i--) { int n = 1 + lrand48() % 12; e = replay(n, &p); if (getenv("IMAGE") && cut[t] == atol(getenv("IMAGE"))) { snprintf(s, sizeof s, "/tmp/coupee%d.img", i); f = fopen(s, "wb"); fwrite(img, 1, size, f); fclose(f); printf("image %d : budget %d, %d, libere %u, ran %d\n", i, n, e, p.freed, p.ran); } }
            e = replay(-1, &p); recov += p.ran; touche += p.freed + p.trimmed + p.moves > 0;
            if (e && !before && !(e == FATX_ENOENT && !p.ran)) { printf("coupure %ld (mode %d) : reprise %d\n", cut[t], mode, e); bad++; continue; }
            memset(&r, 0, sizeof r); r.on_problem = prob; if (fatx_mount(&v, &io, size, sec, 1)) { printf("coupure %ld : illisible apres la reprise\n", cut[t]); bad++; continue; }
            /* une console peut prendre la suite d'un journal dont la creation a ete coupee : son cluster reste perdu */
            fatx_check(&v, 0, &r); if (r.severe > before || (r.benign && !before && !(rep == 3 && cut[t] < O[0].nw))) { printf("coupure %ld (operation %d a %d, mode %d) : apres la reprise, %u graves (%u avant), %u benins, %u clusters perdus\n", cut[t], first, last, mode, r.severe, before, r.benign, r.lost_clusters); bad++; }
            stale_bad += before > 0;
            for (i = 0; i < nK; i++) if ((code = intact(&v, &K[i]))) { printf("coupure %ld : %s, ecrit par la console, altere (%d)\n", cut[t], K[i].path, code); bad++; }
            fatx_unmount(&v); if (before) continue;
        }
        cross = 0; memset(&r, 0, sizeof r); r.on_problem = prob; e = fatx_mount(&v, &io, size, sec, 0);
        if (e) { printf("coupure %ld : montage impossible %d\n", cut[t], e); bad++; continue; }
        e = fatx_check(&v, 0, &r); if (e || (int)r.severe > cross) { printf("coupure %ld (operation %d a %d, vidage %ld, mode %d) : %u problemes graves\n", cut[t], first, last, fl0, mode, r.severe); bad++; }
        dup += !!cross; lost += r.lost_clusters;
        for (i = 0; i < cur.n; i++) if (!touched(first, last, cur.e[i].path) && !is_gone(cur.e[i].path)) { nchk++; if ((code = intact(&v, &cur.e[i]))) { printf("coupure %ld (operation %d a %d) : %s altere (%d)\n", cut[t], first, last, cur.e[i].path, code); bad++; break; } }
        for (i = 0; i < nY; i++) if (Y[i].nw <= fl0 && Y[i].op >= first && Y[i].op <= last && !touched(Y[i].op + 1, last, Y[i].e.path) && !is_gone(Y[i].e.path)) { nflu++; if ((code = intact(&v, &Y[i].e))) { printf("coupure %ld (operation %d) : %s, vide sur le disque, altere (%d)\n", cut[t], Y[i].op, Y[i].e.path, code); bad++; } }
        /* un fichier en cours qui a deja sa taille finale a aussi son contenu ; seule la derniere version compte */
        for (i = first; i <= last && !nS; i++) for (j = O[i].first; j < O[i].last; j++) if (*L[j] == 'F') {
            uint32_t sd, z; int q, i2; fatx_node n; ent x; sscanf(L[j], "F %u %u %n", &sd, &z, &q); x.path = L[j] + q; x.dir = 0; x.seed = sd; x.size = z;
            i2 = find(&cur, x.path); if (i2 >= 0 && cur.e[i2].size == z) continue; if (touched(i + 1, last, x.path) || j + 1 < O[i].last) continue;
            if (had(first, i, x.path, z)) continue;
            if (!fatx_lookup(&v, x.path, &n) && n.size == z && z) { full++; if ((code = intact(&v, &x))) { printf("coupure %ld (operation %d) : %s a sa taille mais pas son contenu (%d)\n", cut[t], i, x.path, code); bad++; } } }
        /* apres reparation : plus aucun probleme, et les memes fichiers */
        fatx_check(&v, 1, &r); fatx_check(&v, 1, &r); memset(&r, 0, sizeof r); fatx_check(&v, 0, &r); if (r.severe || r.benign) { printf("coupure %ld : reparation incomplete\n", cut[t]); bad++; }
        for (i = 0; i < cur.n && bad == b0; i++) if (!touched(first, last, cur.e[i].path) && !is_gone(cur.e[i].path) && (code = intact(&v, &cur.e[i]))) { printf("coupure %ld : %s altere par la reparation (%d)\n", cut[t], cur.e[i].path, code); bad++; }
        fatx_unmount(&v); if (bad > 8) break;
      }
      (void)m; }
    printf("%d coupures, %d erreurs, %d deplacements interrompus, %d clusters perdus en tout, %d fichiers relus, %d en cours deja complets, %d vides seuls, %d TRIM\n", tries, bad, dup, lost, nchk, full, nflu, trims); if (rep) printf("reprise : %d fois, %d avec un changement, %d coupures pendant la reprise, %d volumes deja abimes par la console\n", recov, touche, stops, stale_bad);
    return bad != 0;
}
