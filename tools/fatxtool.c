/* fatxtool - format, verification et acces a une partition FATX dans une image disque. */
#define _FILE_OFFSET_BITS 64
#define _POSIX_C_SOURCE 200809L
#include "../core/fatx_parts.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <io.h>
#define seek64 _fseeki64
#define tell64 _ftelli64
#define sync_file(f) _commit(_fileno(f))
#else
#include <unistd.h>
#define seek64 fseeko
#define tell64 ftello
#define sync_file(f) fsync(fileno(f))
#endif
typedef struct { FILE *f; uint64_t base; } img;
static int rd(void *c, uint64_t o, void *b, size_t n) { img *i = c; return seek64(i->f, (long long)(i->base + o), SEEK_SET) || fread(b, 1, n, i->f) != n; }
static int wr(void *c, uint64_t o, const void *b, size_t n) { img *i = c; return seek64(i->f, (long long)(i->base + o), SEEK_SET) || fwrite(b, 1, n, i->f) != n; }
static int fl(void *c) { img *i = c; return fflush(i->f) || sync_file(i->f); }
static int prd(void *c, uint64_t o, void *b, uint32_t n) { return rd(c, o, b, n); }
static void *al(void *c, size_t n) { (void)c; return malloc(n); }
static void re(void *c, void *p) { (void)c; free(p); }
static void nw(void *c, uint16_t t[6])
{
    time_t x = time(NULL); struct tm *m = localtime(&x); (void)c;
    t[0] = (uint16_t)(m->tm_year + 1900); t[1] = (uint16_t)(m->tm_mon + 1); t[2] = (uint16_t)m->tm_mday;
    t[3] = (uint16_t)m->tm_hour; t[4] = (uint16_t)m->tm_min; t[5] = (uint16_t)(m->tm_sec > 59 ? 59 : m->tm_sec);
}
static const char *err(int e)
{
    static const char *m[] = { "ok", "erreur d'E/S", "memoire insuffisante", "partition FATX non reconnue", "introuvable",
        "existe deja", "espace insuffisant", "argument ou nom invalide", "pas un dossier", "est un dossier",
        "dossier non vide", "structure endommagee", "lecture seule", "fichier trop grand (limite 4 Go - 1)" };
    return -e < (int)(sizeof m / sizeof *m) ? m[-e] : "erreur";
}
static void prob(void *c, int code, uint32_t clu, const char *name)
{
    const char *t = "?"; (void)c;
    switch (code) {
    case FATX_P_BAD_ENTRY: t = "entree de dossier invalide"; break;
    case FATX_P_BROKEN_CHAIN: t = "chaine cassee"; break;
    case FATX_P_SHORT_CHAIN: t = "chaine plus courte que la taille"; break;
    case FATX_P_CROSSLINK: t = "clusters partages"; break;
    case FATX_P_DUPLICATE: t = "doublon (deplacement interrompu)"; break;
    case FATX_P_BAD_FAT_VALUE: t = "valeur de table invalide"; break;
    case FATX_P_ROOT: t = "racine endommagee"; break;
    case FATX_P_LONG_CHAIN: t = "chaine plus longue que la taille"; break;
    case FATX_P_LOST: printf("  clusters perdus : %u\n", clu); return;
    }
    printf("  %s (cluster %u) %s\n", t, clu, name);
}
static int usage(void)
{
    fprintf(stderr,
        "usage : fatxtool [-o offset] [-l longueur] [-s 512|4096] image commande\n"
        "  format fatx|xtaf secteurs_par_cluster   (efface la partition)\n"
        "  parts   (cherche les partitions Xbox et Xbox 360 d'un disque entier)\n"
        "  info | check | repair | ls chemin\n"
        "  get chemin fichier | put fichier chemin | mkdir chemin | rm chemin | mv ancien nouveau\n");
    return 2;
}
int main(int ac, char **av)
{
    static uint8_t buf[1 << 20];
    img im = { NULL, 0 }; uint64_t len = 0; uint32_t sec = 512; int a = 1, e, ro, sev = 0; const char *cmd;
    fatx_io io = { NULL, rd, wr, fl, al, re, nw }; fatx_vol v; fatx_node n;
    for (; a + 1 < ac && av[a][0] == '-'; a += 2) {
        if (av[a][1] == 'o') im.base = strtoull(av[a + 1], NULL, 0);
        else if (av[a][1] == 'l') len = strtoull(av[a + 1], NULL, 0);
        else if (av[a][1] == 's') sec = (uint32_t)strtoul(av[a + 1], NULL, 0);
        else return usage();
    }
    if (ac - a < 2) return usage();
    cmd = av[a + 1];
    ro = !strcmp(cmd, "parts") || !strcmp(cmd, "info") || !strcmp(cmd, "check") || !strcmp(cmd, "ls") || !strcmp(cmd, "get");
    if (!(im.f = fopen(av[a], ro ? "rb" : "r+b"))) { perror(av[a]); return 1; }
    if (!len) { seek64(im.f, 0, SEEK_END); len = (uint64_t)tell64(im.f); if (len <= im.base) return usage(); len -= im.base; len -= len % sec; }
    io.ctx = &im; a += 2; ac -= a; av += a;
    if (!strcmp(cmd, "parts")) {
        static uint8_t t[FATX_PART_SCRATCH]; fatx_part p[FATX_PART_MAX]; int i;
        for (i = 0, e = fatx_part_find(prd, &im, len, sec, t, p, FATX_PART_MAX); i < e; i++)
            printf("%-10s -o 0x%llX -l 0x%llX  %s, serie %08X\n", p[i].name, (unsigned long long)p[i].off, (unsigned long long)p[i].len, p[i].big_endian ? "Xbox 360" : "Xbox", p[i].serial);
        if (!e) printf("aucune partition FATX\n");
        goto end;
    }
    if (!strcmp(cmd, "format")) {
        if (ac != 2 || (strcmp(av[0], "fatx") && strcmp(av[0], "xtaf"))) return usage();
        e = fatx_format(&io, len, sec, (uint32_t)strtoul(av[1], NULL, 0), !strcmp(av[0], "xtaf"), (uint32_t)time(NULL) * 2654435761u);
        goto end;
    }
    if ((e = fatx_mount(&v, &io, len, sec, ro))) goto end;
    if (v.moved) fprintf(stderr, "la partition n'a plus la taille du formatage : lecture seule\n");
    if (!strcmp(cmd, "info"))
        printf("%s, clusters de %u octets, %u clusters, %u libres, table %u bits, serie %08X\n", v.big_endian ? "Xbox 360" : "Xbox",
               v.g.cluster_size, v.g.clusters, v.free_count, v.g.entry_size * 8, v.serial);
    else if (!strcmp(cmd, "check") || !strcmp(cmd, "repair")) {
        fatx_report r; memset(&r, 0, sizeof r); r.on_problem = prob;
        e = fatx_check(&v, cmd[0] == 'r', &r);
        printf("%u fichiers, %u dossiers, %u problemes graves, %u benins, %u corrections\n", r.files, r.dirs, r.severe, r.benign, r.fixed);
        if (r.saved_files || r.saved_dirs) printf("%u fichiers et %u dossiers recuperes dans FOUND.nnn, a la racine\n", r.saved_files, r.saved_dirs);
        if (cmd[0] == 'r' && r.unsaved_clusters) printf("%u clusters perdus laisses en l'etat : pas assez de place pour les recuperer\n", r.unsaved_clusters);
        sev = cmd[0] == 'c' && r.severe;
    } else if (!strcmp(cmd, "ls") && ac == 1) {
        fatx_dir it;
        if (!(e = fatx_lookup(&v, av[0], &n)) && !(e = fatx_opendir(&v, &n, &it)))
            while ((e = fatx_readdir(&v, &it, &n)) > 0) printf("%c %10u  %s\n", n.attr & FATX_ATTR_DIR ? 'd' : '-', n.size, n.name);
    } else if (!strcmp(cmd, "get") && ac == 2) {
        if (!(e = fatx_lookup(&v, av[0], &n))) {
            uint32_t o = 0, d; FILE *f = fopen(av[1], "wb");
            if (!f) { perror(av[1]); e = FATX_EIO; }
            while (!e && o < n.size && !(e = fatx_read(&v, &n, o, buf, sizeof buf, &d)) && d) { if (fwrite(buf, 1, d, f) != d) e = FATX_EIO; o += d; }
            if (f && fclose(f)) e = FATX_EIO;
        }
    } else if (!strcmp(cmd, "put") && ac == 2) {
        FILE *f = fopen(av[0], "rb"); size_t k; uint32_t o = 0;
        if (!f) { perror(av[0]); e = FATX_EIO; }
        else if (!(e = fatx_create(&v, av[1], 0, &n)))
            while (!e && (k = fread(buf, 1, sizeof buf, f)) > 0) { e = fatx_write(&v, &n, o, buf, (uint32_t)k, 0); o += (uint32_t)k; }
        if (f) fclose(f);
    } else if (!strcmp(cmd, "mkdir") && ac == 1) e = fatx_mkdir(&v, av[0]);
    else if (!strcmp(cmd, "rm") && ac == 1) e = fatx_unlink(&v, av[0]);
    else if (!strcmp(cmd, "mv") && ac == 2) e = fatx_rename(&v, av[0], av[1], 0);
    else { fatx_unmount(&v); return usage(); }
    fatx_unmount(&v);
end:
    fclose(im.f);
    if (e < 0) { fprintf(stderr, "echec : %s\n", err(e)); return 1; }
    return sev ? 3 : 0;
}
