/* Un volume que le driver a libere et note pour Windows, dont la partition vient d'etre coupee : l'adapter, puis comparer tous
 * les fichiers. Usage : adapter image secteur nouvelle_taille */
#include "../../core/fatx_resize.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static uint8_t *d; static uint64_t cap;
static int rd(void *c, uint64_t o, void *b, size_t n) { (void)c; if (o + n > cap) return 1; memcpy(b, d + o, n); return 0; }
static int wr(void *c, uint64_t o, const void *b, size_t n) { (void)c; if (o + n > cap) return 1; memcpy(d + o, b, n); return 0; }
static int fl(void *c) { (void)c; return 0; }
static void *ma(void *c, size_t n) { (void)c; return malloc(n); }
static void li(void *c, void *p) { (void)c; free(p); }
static fatx_io io = { 0, rd, wr, fl, ma, li, 0 };
static void non(const char *q, int e) { printf("ECHEC %s : %d\n", q, e); exit(1); }
static uint64_t h; static uint32_t files, dirs;
static void add(const void *p, size_t n) { const uint8_t *b = p; while (n--) h = (h ^ *b++) * 1099511628211ull; }
static void walk(fatx_vol *v, fatx_node *dir, int depth)
{
    static uint8_t b[1 << 20]; fatx_dir it; fatx_node n; int e; uint32_t o, k; if (depth > 40) non("profondeur", 0);
    if ((e = fatx_opendir(v, dir, &it))) non("dossier", e);
    while ((e = fatx_readdir(v, &it, &n)) == 1) {
        add(n.name, strlen(n.name) + 1); add(&n.attr, 1); add(&n.size, 4); add(&n.mtime, 4); add(&n.first, 4);
        if (n.attr & FATX_ATTR_DIR) { dirs++; walk(v, &n, depth + 1); continue; }
        for (files++, o = 0; o < n.size; o += k) { if ((e = fatx_read(v, &n, o, b, sizeof b, &k)) || !k) non(n.name, e); add(b, k); }
    }
    if (e) non("lecture du dossier", e);
}
static uint64_t all(uint32_t sec, const char *q, int moved)
{
    fatx_vol v; fatx_node r; fatx_report p; int e; memset(&p, 0, sizeof p); if ((e = fatx_mount(&v, &io, cap, sec, 1))) non(q, e);
    if (!moved != !v.moved) printf("%s : disposition %s\n", q, v.moved ? "notee" : "inchangee");
    if (!v.moved && ((e = fatx_check(&v, 0, &p)) < 0 || p.severe)) non(q, (int)p.severe);
    h = 14695981039346656037ull; files = dirs = 0; if ((e = fatx_lookup(&v, "/", &r))) non("racine", e); walk(&v, &r, 0); fatx_unmount(&v); return h;
}
int main(int c, char **a)
{
    FILE *f; uint32_t sec; uint64_t from, x, y; int e; if (c != 4 || !(f = fopen(a[1], "rb"))) return 2;
    sec = (uint32_t)atoi(a[2]); cap = strtoull(a[3], 0, 0); d = malloc(cap); if (fread(d, 1, cap, f) != cap) return 2;
    x = all(sec, "avant", 1); if ((e = fxr_origin(&io, sec, cap, &from))) { if (e == FATX_EINVAL) { printf("rien a adapter\n"); return 0; } non("taille d'origine", e); }
    if ((e = fxr_prepare_cut(&io, sec, from, cap)) || (e = fxr_slide(&io, sec, cap)) || (e = fxr_finish(&io, sec, cap))) non("adaptation", e);
    y = all(sec, "apres", 0); if (x != y) non("fichiers differents", 0);
    printf("adapte de %llu a %llu : %u fichiers et %u dossiers identiques\n", (unsigned long long)from, (unsigned long long)cap, files, dirs); return 0;
}
