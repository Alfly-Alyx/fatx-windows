/* Coupures simulees pendant un changement de taille. A chaque coupure, une partie au hasard des secteurs ecrits depuis le
 * dernier vidage est perdue. Usage : coupures graine essais [plein] */
#include "../../core/fatx_resize.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define MO (1ull << 20)
static uint8_t *vue, *sur, *sale; static uint64_t cap; static uint32_t *att, natt; static long reste = -1, faites; static uint32_t sect = 512;
static uint64_t gr = 1; static uint32_t al(void) { gr ^= gr << 13; gr ^= gr >> 7; gr ^= gr << 17; return (uint32_t)(gr >> 11); }
static int rd(void *c, uint64_t o, void *b, size_t n) { (void)c; if (!reste || o + n > cap || o % sect || n % sect) return 1; memcpy(b, vue + o, n); return 0; }
static int wr(void *c, uint64_t o, const void *b, size_t n)
{
    size_t k; (void)c; if (o % sect || n % sect) { printf("ECHEC ecriture non alignee\n"); exit(1); }
    if (!reste || o + n > cap) return 1;
    for (k = 0; k < n; k += sect) {
        memcpy(vue + o + k, (const uint8_t *)b + k, sect); if (!sale[(o + k) / sect]) { sale[(o + k) / sect] = 1; att[natt++] = (uint32_t)((o + k) / sect); }
        faites++; if (reste > 0 && !--reste) return 1;             /* coupure au milieu de l'ecriture */
    }
    return 0;
}
static int fl(void *c) { uint32_t i; (void)c; if (!reste) return 1; for (i = 0; i < natt; i++) { memcpy(sur + (uint64_t)att[i] * sect, vue + (uint64_t)att[i] * sect, sect); sale[att[i]] = 0; } natt = 0; return 0; }
static void couper(void) { uint32_t i, p = al() % 3; for (i = 0; i < natt; i++) { uint64_t o = (uint64_t)att[i] * sect; if (p == 0 || (p == 1 && al() & 1)) memcpy(sur + o, vue + o, sect); else memcpy(vue + o, sur + o, sect); sale[att[i]] = 0; } natt = 0; }
static void *ma(void *c, size_t n) { (void)c; return malloc(n); }
static void li(void *c, void *p) { (void)c; free(p); }
static fatx_io io = { 0, rd, wr, fl, ma, li, 0 };
static struct { char nom[64]; uint32_t n, g; } F[4000]; static int nf;
static uint8_t T[3 << 20];
static void contenu(uint32_t g, uint32_t n) { uint32_t i, x = g * 2654435761u | 1; for (i = 0; i < n; i++) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; T[i] = (uint8_t)x; } }
static void non(const char *q, int e) { printf("ECHEC %s : %d\n", q, e); exit(1); }
static void remplir(uint64_t s, uint32_t taux, int vider)
{
    static uint8_t cp[3 << 20]; fatx_vol v; fatx_node n; int e, d, i; char p[80]; uint32_t total;
    if ((e = fatx_mount(&v, &io, s, sect, 0))) non("montage", e);
    total = v.g.clusters; nf = 0;
    for (d = 0; d < 6; d++) { sprintf(p, d < 3 ? "/d%d" : "/d%d/s%d", d % 3, d); if ((e = fatx_mkdir(&v, p))) non("mkdir", e); }
    for (i = 0; i < 3900 && v.free_count > total / 100 * (100 - taux) + 3; i++) {
        uint32_t len = al() % 5 == 0 ? al() % (1 << 20) : al() % 40000, dd = al() % 7;
        if (taux >= 99 && len / v.g.cluster_size + 2 > v.free_count) len = v.g.cluster_size;
        if (dd == 6) sprintf(p, "/f%d", i); else sprintf(p, dd < 3 ? "/d%d/f%d" : "/d%d/s%d/f%d", dd % 3, dd < 3 ? i : (int)dd, i);
        contenu(i + 1, len); if ((e = fatx_create(&v, p, 0, &n)) || (len && (e = fatx_write(&v, &n, 0, T, len, 0)))) { if (e == FATX_ENOSPC) { fatx_unlink(&v, p); break; } non("ecriture", e); }
        if (al() % 4 == 0 && taux < 99) { if ((e = fatx_unlink(&v, p))) non("suppression", e); continue; }       /* des trous */
        strcpy(F[nf].nom, p); F[nf].n = len; F[nf++].g = i + 1;
    }
    if (vider) for (i = 0, d = 0; i < nf; i++) {                    /* des trous partout : les fichiers restants sont aussi en haut */
        if (al() % 100 < 65) { if ((e = fatx_unlink(&v, F[i].nom))) non("suppression", e); } else F[d++] = F[i];
    }
    if (vider) nf = d;
    fatx_unmount(&v); (void)cp;
}
static void verifier(uint64_t s, const char *q, uint32_t *perdus)
{
    static uint8_t cp[3 << 20]; fatx_vol v; fatx_node n; fatx_report r; int e, i; uint32_t lu;
    memset(&r, 0, sizeof r); if ((e = fatx_mount(&v, &io, s, sect, 1))) non(q, e);
    if (v.moved) non("pris pour une partition changee par un autre outil", v.moved);
    if ((e = fatx_check(&v, 0, &r)) < 0 || r.severe) { printf("%s : %u graves\n", q, r.severe); non(q, e); }
    if (perdus) *perdus = r.lost_clusters;
    for (i = 0; i < nf; i++) {
        if ((e = fatx_lookup(&v, F[i].nom, &n)) || n.size != F[i].n || (n.size && ((e = fatx_read(&v, &n, 0, cp, n.size, &lu)) || lu != n.size))) { printf("%s\n", F[i].nom); non(q, e); }
        contenu(F[i].g, F[i].n); if (memcmp(T, cp, F[i].n)) { printf("%s\n", F[i].nom); non(q, -99); }
    }
    fatx_unmount(&v);
}
static int rd_(void *c, uint64_t o, void *b, uint32_t n) { return reste = -1, rd(c, o, b, n); }
static int etape;       /* coupures par etat du disque, pour voir que toutes sont couvertes */
static long dedans, coupdedans, plein, coupees, limites, adaptes, renonces, vues[4], valides, evac, gliss;
static void reservees(const fatx_zone *z, int n) { int i; uint32_t k; for (i = 0; i < n; i++) for (k = 0; k < 65536; k++) if (vue[z[i].off + k] != 0x5A) non("ecriture dans une partie reservee", i); }
/* BitLocker deplace une de ses zones pendant le glissement, au quand-ieme lot */
static fatx_zone *mz; static long quand = -1; static uint64_t borne; static uint8_t photo[65536]; static long bouges, arretes, annules, effaces;
static int relire_zones(void) { if (quand >= 0 && quand-- == 0) { mz->off = al() % (uint32_t)((borne - 65536) / 4096) * 4096ull; memcpy(photo, vue + mz->off, 65536); bouges++; } return 0; }
/* Comme BitLocker sur un volume FATX : chaque zone devient un fichier \System Volume Information\FVE2.{...}.n, et un autre est ailleurs */
static void fve(uint64_t s, int be, const fatx_zone *z, int nz)
{
    fatx_vol v; fatx_node n; fatx_fve f; static uint8_t w[FATX_PAGE]; char p[90]; int e, i; uint32_t c, k, x, suite, es;
    if ((e = fatx_mount(&v, &io, s, sect, 0)) || (e = fatx_mkdir(&v, "/System Volume Information"))) non("fve", e);
    for (i = 0; i <= nz; i++) { sprintf(p, "/System Volume Information/FVE2.0123456789abcdef0123456789abcde%d.%d", i == nz, i); contenu(9, 65536); if ((e = fatx_create(&v, p, 0, &n)) || (e = fatx_write(&v, &n, 0, T, i == nz ? 8192 : 65536, 0))) non("fve, fichier", e); }
    es = v.g.entry_size; if (fatx_fve_open(&f, (fatx_reader)rd_, 0, &v.g, be, 1, w) != nz + 1) non("fve, liste", f.count);
#define E(c) (vue + 4096 + (uint64_t)(c) * es)
#define LIT(c) (es == 4 ? (be ? (uint32_t)E(c)[0] << 24 | (uint32_t)E(c)[1] << 16 | (uint32_t)E(c)[2] << 8 | E(c)[3] : (uint32_t)E(c)[3] << 24 | (uint32_t)E(c)[2] << 16 | (uint32_t)E(c)[1] << 8 | E(c)[0]) : be ? (uint32_t)(E(c)[0] << 8 | E(c)[1]) : (uint32_t)(E(c)[1] << 8 | E(c)[0]))
#define MET(q, n, x) do { uint32_t j_; for (j_ = 0; j_ < (n); j_++) (q)[be ? (n) - 1 - j_ : j_] = (uint8_t)((x) >> 8 * j_); } while (0)
    for (i = 0; i < nz; i++) {
        for (c = f.first[i], k = f.len[i]; k--; c = suite) { suite = LIT(c); MET(E(c), es, 0u); }
        x = (uint32_t)((z[i].off - v.g.data_off) / v.g.cluster_size) + 1; MET(vue + f.entry[i] + 44, 4, x);
        for (k = 1; k <= f.len[i]; k++) MET(E(x + k - 1), es, k < f.len[i] ? x + k : 0xFFFFFFFFu);
    }
    fatx_unmount(&v);
}
static long fves, entre;
int main(int ac, char **av)
{
    long essais = atol(av[2]), k, tot = 0, max = 0, impossibles = 0; uint32_t taux = ac > 3 ? 99 : 45, perdu, pmax = 0;
    static const struct { uint32_t a, b, spc, sec; } C[] = { { 20, 33, 8, 512 }, { 33, 20, 8, 512 }, { 24, 60, 32, 4096 }, { 60, 24, 32, 4096 }, { 40, 47, 8, 4096 }, { 47, 40, 8, 512 }, { 30, 31, 32, 512 }, { 250, 262, 8, 512 }, { 262, 250, 8, 512 }, { 64, 70, 16, 512 }, { 70, 64, 16, 4096 } };
    gr = strtoull(av[1], 0, 0) * 0x9E3779B97F4A7C15ull | 1; cap = 270 * MO; vue = malloc(cap); sur = malloc(cap); att = malloc(cap / 512 * 4); sale = calloc(cap / 512, 1); setvbuf(stdout, 0, _IOLBF, 0);
    for (k = 0; k < essais; k++) {
        uint32_t q = (uint32_t)(k % (sizeof C / sizeof *C)); uint64_t s1 = C[q].a * MO, s2 = C[q].b * MO, taille = s1, m1, m2; int e, etat, be = al() & 1, passes = 0; long ecr = 0; uint8_t *depart;
        sect = C[q].sec; reste = -1; natt = 0; memset(sale, 0, cap / 512); memset(vue, 0xA5, cap); fxr_batch = (al() & 1) ? 65536 : 1 << 20;
        fatx_zone z[2]; int nz = al() & 1 ? 2 : 0;                  /* parties reservees, comme celles de BitLocker */
        z[0].off = (2 + al() % 6) * MO + al() % 200 * 4096; z[1].off = (9 + al() % 8) * MO + al() % 200 * 4096; z[0].len = z[1].len = 65536;
        if (s2 < s1 && taux < 99 && al() % 4 == 0) { nz = 2; z[1].off = s2 - 65536 + 4096 * (1 + al() % (uint32_t)((s1 - s2) / 4096 - 1)); }
        int ff = nz && al() & 1;                                    /* et dans des fichiers */
        if (ff) { fatx_geom g; if ((e = fatx_geometry(s1, sect, C[q].spc * 512 / sect, &g))) non("geometrie", e); for (e = 0; e < nz; e++) z[e].off = g.data_off + (z[e].off - g.data_off) / g.cluster_size * g.cluster_size; fves++; }
        for (e = 0; e < nz; e++) z[e].real = 65536;
        fxr_zones = z; fxr_zone_count = nz;
        if ((e = fatx_format_around(&io, s1, sect, C[q].spc * 512 / sect, be, 7 + (uint32_t)k, z, nz))) non("formatage", e);
        if (ff) fve(s1, be, z, nz);
        for (e = 0; e < nz; e++) memset(vue + z[e].off, 0x5A, 65536);
        remplir(s1, s2 < s1 && taux < 99 ? 90 : taux, s2 < s1 && taux < 99); fl(0); memcpy(sur, vue, cap); depart = malloc(s1); memcpy(depart, vue, s1);
        if (taux == 99 && s2 < s1) {                                /* plein : refus, sans une seule ecriture */
            faites = 0; e = fxr_prepare(&io, sect, s1, s2); if (e != FATX_ENOSPC || faites || memcmp(depart, vue, s1)) non("reduction impossible", e);
            impossibles++; free(depart); continue;
        }
        if (nz && s2 < s1 && z[1].off + 65536 > s2) {                /* une partie reservee serait coupee : refus, sans une ecriture */
            faites = 0; e = fxr_prepare(&io, sect, s1, s2); if (e != FATX_EINVAL || faites) non("partie reservee apres la fin", e);
            coupees++; free(depart); continue;
        }
        if (k % 5 == 0) {                                           /* la taille annoncee comme limite passe, celle du dessous non */
            uint64_t bas, haut; faites = 0; if ((e = fxr_limits(&io, sect, s1, 65536, &bas, &haut)) || faites || bas > s1 || haut <= s1) non("tailles limites", e);
            if (bas > 65536 && !(e = fxr_prepare(&io, sect, s1, bas - 65536))) non("plus petit que la limite", e);
            if (faites) non("limites, ecriture", 0);
            if (haut <= cap && (e = fxr_prepare(&io, sect, s1, haut))) non("limite haute", e);
            memcpy(vue, depart, s1); if (bas < s1 && (e = fxr_prepare(&io, sect, s1, bas))) non("limite basse", e);
            limites++;
        }
        if (s2 > s1) {                                              /* un autre outil a deja agrandi la partition */
            uint64_t s0; fatx_vol v; fatx_geom g; memcpy(vue, depart, s1); memset(vue + s1, al() & 1 ? 0 : 0xA5, cap - s1);
            fatx_geometry(s2, sect, C[q].spc * 512 / sect, &g); if ((e = fatx_mount(&v, &io, s2, sect, 1))) non("montage agrandi", e);
            if (v.moved) {
                fatx_unmount(&v); if ((e = fxr_origin(&io, sect, s2, &s0)) || s0 > s1 + 4096 / g.entry_size * g.cluster_size) non("taille d'origine", e);
                if ((e = fxr_prepare(&io, sect, s0, s2)) || (e = fxr_slide(&io, sect, s2)) || (e = fxr_finish(&io, sect, s2))) { if (e != FATX_EINVAL && e != FATX_ENOSPC) non("adaptation", e); } else { verifier(s2, "adaptation", &perdu); if (perdu) non("adaptation, clusters perdus", (int)perdu); adaptes++; }
            } else fatx_unmount(&v);
        }
        if (s2 < s1 && !(nz && z[1].off + 65536 > s2 - 5 * MO)) {     /* Windows a reduit la partition, apres que le driver a libere et note la fin */
            fatx_geom g; uint64_t bas, s0, plus = al() % 3 * 65536; uint8_t *apres; memcpy(vue, depart, s1); fatx_geometry(s1, sect, C[q].spc * 512 / sect, &g); bas = (s2 - FXR_ROOM(g.fat_len)) / 65536 * 65536;
            e = fxr_prepare(&io, sect, s1, bas); if (e == FATX_ENOSPC) { plein++; goto autre; } if (e || (e = fxr_cancel(&io, sect, s1))) non("liberation", e);
            fatx_note(vue, s1); fl(0); verifier(s1, "note, pas encore reduit", 0);
            memset(vue + s2 + plus, 0xEE, cap - s2 - plus); apres = malloc(s1); memcpy(apres, vue, s1); s2 += plus;
            { fatx_vol v; if ((e = fatx_mount(&v, &io, s2, sect, 1))) non("montage reduit", e); fatx_geometry(s2, sect, C[q].spc * 512 / sect, &g); if ((v.moved != 0) != (g.data_off != v.g.data_off || g.entry_size != v.g.entry_size)) non("reduction non vue", v.moved); fatx_unmount(&v); }
            for (passes = 0; passes < 3; passes++) {
                uint64_t vieux = cap; int n = 0; memcpy(vue, apres, s1); memcpy(sur, vue, cap); natt = 0; memset(sale, 0, cap / 512); faites = 0; cap = s2;      /* rien n'est lisible apres la fin */
                for (;;) {
                    reste = passes && n < 12 ? 1 + (long)(al() % (uint32_t)(al() % 3 ? ecr : ecr / 20 + 1)) : -1;
                    etat = fxr_state(&io, sect, &m1, &m2); if (etat < 0) non("etat, dedans", etat);
                    if (etat != FXR_NONE && (m1 != s2 || m2 != s2)) non("taille annoncee, dedans", 0);
                    e = 0; if (etat == FXR_NONE) { if ((e = fxr_origin(&io, sect, s2, &s0)) == FATX_EINVAL) break; if (!e && s0 != s1) non("taille notee", 0); if (!e) e = fxr_prepare_cut(&io, sect, s0, s2); }
                    if (!e && al() % 9 == 0 && fxr_state(&io, sect, 0, 0) == FXR_MARKED) { if ((e = fxr_cancel(&io, sect, s2)) == 0) { n += 3; continue; } }
                    if (!e) e = fxr_slide(&io, sect, s2);
                    if (!e) e = fxr_finish(&io, sect, s2);
                    if (!e) break;
                    if (reste) non("reduction dedans", e);
                    couper(); reste = -1; n++; coupdedans++; if (fxr_state(&io, sect, 0, 0) == FXR_NONE) {
                        fatx_vol v; memset(&v, 0, sizeof v); if ((e = fatx_mount(&v, &io, s2, sect, 1))) non("montage apres coupure, dedans", e); fatx_unmount(&v); }
                }
                reste = -1; fl(0); verifier(s2, "reduit dedans", &perdu); if (perdu) non("dedans, clusters perdus", (int)perdu); reservees(z, nz); if (!passes) ecr = faites + 1; cap = vieux;
            }
            { uint64_t rien; if (fatx_noted(vue, &rien) && fatx_geometry(s2, sect, C[q].spc * 512 / sect, &g) == 0) { fatx_geom h; fatx_geometry(s1, sect, C[q].spc * 512 / sect, &h); if (h.data_off != g.data_off) non("note restante", 0); } }
            dedans++; s2 -= plus; free(apres); ecr = 0; memset(vue + s1, 0xA5, cap - s1);
        }
autre:
        /* une operation entiere, puis la meme avec des coupures */
        for (passes = 0; passes < 2; passes++) {
            int n = 0; memcpy(vue, depart, s1); memset(vue + s1, 0xA5, cap - s1); memcpy(sur, vue, cap); natt = 0; memset(sale, 0, cap / 512); taille = s1; faites = 0;
            for (;;) {
                reste = passes && n < 12 ? 1 + (long)(al() % (uint32_t)(al() % 3 ? ecr : ecr / 20 + 1)) : -1;
                etat = fxr_state(&io, sect, &m1, &m2); if (etat < 0) non("etat", etat);
                if (etat == FXR_NONE && taille == s2) break;
                e = 0; if (etat == FXR_NONE) e = fxr_prepare(&io, sect, s1, s2);
                if (!e && s2 > s1) taille = s2;                     /* agrandir la partition : marque deja posee */
                if (!e) e = fxr_slide(&io, sect, taille);
                if (!e) { taille = s2; e = fxr_finish(&io, sect, taille); }
                if (!e) break;
                if (e == FATX_ENOSPC && !passes) { if (faites) non("refus apres ecriture", 0); impossibles++; goto suite; }
                if (e == FATX_ENOSPC && n && reste) { renonces++; verifier(s1, "renoncement", 0); goto suite; }   /* les copies laissees par les coupures ont pris la place : le volume reste valide */
                if (reste) non("operation", e);
                couper(); reste = -1; n++; tot++; etape = fxr_state(&io, sect, 0, 0); if (etape < 0) non("etat apres coupure", etape); vues[etape]++;
                if (etape == FXR_SLIDING && al() % 4 == 0) {                 /* la copie de l'ancienne table effacee par autre chose : refus, et rien n'est ecrit */
                    uint64_t ou; long avant = faites; uint8_t garde[4096]; memcpy(&ou, vue + 32, 8); ou += 8192; memcpy(garde, vue + ou, 4096); memset(vue + ou, 0, 4096);
                    if ((e = fxr_slide(&io, sect, taille)) != FATX_ECORRUPT || faites != avant) non("copie de la table effacee", e);
                    memcpy(vue + ou, garde, 4096); effaces++;
                }
                if (etape == FXR_NONE) { valides++; verifier(taille, "volume apres coupure", 0); if (ff && taille == s1) { fatx_geom g; static uint8_t w[FATX_PAGE]; fatx_geometry(s1, sect, C[q].spc * 512 / sect, &g); entre += !fatx_zones_kept((fatx_reader)rd_, 0, &g, be, 1, z, nz, w); } }      /* encore, ou deja, un volume FATX */
            }
            if (n > max) max = n;
            if (!passes) evac += fxr_evacuated > 0, gliss += fxr_moved > 0;
            reservees(z, nz);
            { fatx_geom g; uint8_t w[4096]; if (nz && (fatx_geometry(s2, sect, C[q].spc * 512 / sect, &g) || !fatx_zones_reserved((fatx_reader)rd_, 0, &g, be, z, nz, w))) non("parties reservees dans la nouvelle table", 0); if (nz) { fatx_fve f; if (fatx_fve_open(&f, (fatx_reader)rd_, 0, &g, be, 1, w)) non("fichiers de BitLocker restants", f.count); } }
            reste = -1; fl(0); if (memcmp(vue, sur, cap)) non("harnais", 0);
            verifier(s2, passes ? "apres reprises" : "sans coupure", &perdu); if (perdu > pmax) pmax = perdu; if (!passes) { ecr = faites; if (perdu) non("clusters perdus", (int)perdu); }
        }
        /* BitLocker deplace une zone pendant l'operation : rien n'est ecrit dessus, et aucun fichier n'est perdu */
        for (passes = 0; nz && passes < 6; passes++) {
            uint64_t avant; int k = (int)(al() % (uint32_t)nz), coupe; memcpy(vue, depart, s1); memset(vue + s1, 0xA5, cap - s1); memcpy(sur, vue, cap); natt = 0; memset(sale, 0, cap / 512); reste = -1;
            if ((e = fxr_prepare(&io, sect, s1, s2)) != 0) { if (e == FATX_ENOSPC || e == FATX_EINVAL) break; non("zone deplacee, preparation", e); }
            mz = &z[k]; avant = mz->off; borne = s1 > s2 ? s1 : s2; quand = passes < 2 ? 0 : (long)(al() % 12); fxr_reread = relire_zones; e = fxr_slide(&io, sect, borne); fxr_reread = 0; coupe = mz->off != avant; quand = -1;
            if (e == FATX_EMOVED) {
                arretes++; if (memcmp(photo, vue + mz->off, 65536)) non("ecriture sur une zone deplacee", 0);
                mz->off = avant; if (fxr_state(&io, sect, 0, 0) == FXR_MARKED) { annules++; if ((e = fxr_cancel(&io, sect, borne))) non("zone deplacee, annulation", e); verifier(s1, "zone deplacee, annule", 0); continue; }
                e = fxr_slide(&io, sect, borne); coupe = 0;
            }
            if (e || (e = fxr_finish(&io, sect, borne))) non("zone deplacee", e);
            verifier(s2, "zone deplacee", 0);
            if (coupe) { fatx_geom g; uint8_t w[4096]; if (memcmp(photo, vue + mz->off, 65536)) non("ecriture sur une zone deplacee, a la fin", 0); if (fatx_geometry(s2, sect, C[q].spc * 512 / sect, &g) || mz->off + 65536 > s2 || !fatx_zones_reserved((fatx_reader)rd_, 0, &g, be, mz, 1, w)) non("zone deplacee pas reservee", 0); }
            mz->off = avant;
        }
suite:  free(depart);
    }
    printf("%ld operations, %ld coupures (%ld avant la marque ou apres la fin, volume verifie a chaque fois ; %ld marque posee, %ld glissement, %ld avant l'en-tete), au plus %ld par operation ; reductions impossibles refusees sans ecriture : %ld ; clusters perdus au plus : %u. Operations avec evacuation : %ld, avec glissement : %ld. Renoncements apres coupures repetees, volume valide : %ld. Refus, partie reservee apres la fin : %ld. Tailles limites : %ld. Partitions deja agrandies, adaptees : %ld. Partitions deja reduites par Windows : %ld, avec %ld coupures ; sans assez de place : %ld. Tous les fichiers intacts.\n", essais, tot, vues[0], vues[1], vues[2], vues[3], max, impossibles, pmax, evac, gliss, renonces, coupees, limites, adaptes, dedans, coupdedans, plein);
    printf("Zone de BitLocker deplacee pendant le glissement : %ld fois, %ld arrets avant d'ecrire dessus, dont %ld annules, tous les fichiers intacts. Copie de la table effacee : %ld refus sans ecriture\n", bouges, arretes, annules, effaces);
    printf("Zones de BitLocker dans ses fichiers : %ld operations, %ld coupures entre les fichiers et la table\n", fves, entre);
    return 0;
}
