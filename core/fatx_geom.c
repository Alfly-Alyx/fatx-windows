/* FATX for Windows - geometrie d'un volume et reconnaissance, communes aux outils et au driver. */
#include "fatx_int.h"

int fatx_geometry(uint64_t size, uint32_t sector, uint32_t spc, fatx_geom *g)
{
    uint64_t map, len;
    if ((sector != 512 && sector != 4096) || !spc || (spc & (spc - 1)) || spc > 1024 || size % sector)
        return FATX_EINVAL;
    memset(g, 0, sizeof *g);
    g->sector = sector; g->spc = spc; g->cluster_size = sector * spc;
    if (g->cluster_size > 1024u * 1024u) return FATX_EINVAL;
    map = size / g->cluster_size + 1;
    if (map >= 0xFFFFFFF0u) return FATX_EINVAL;
    g->entry_size = map < 0xFFF0u ? 2 : 4;
    len = (map * g->entry_size + FATX_PAGE - 1) / FATX_PAGE * FATX_PAGE;
    if (size < FATX_PAGE + len + g->cluster_size) return FATX_EINVAL;
    g->fat_len = len;
    g->data_off = FATX_PAGE + len;
    g->clusters = (uint32_t)((size - g->data_off) / g->cluster_size);
    if (g->clusters > map - 1) g->clusters = (uint32_t)(map - 1);
    return FATX_OK;
}

/* ---------- autre systeme, sous un ancien en-tete FATX ---------- */
/* Un disque reformate ou mis dans un RAID garde parfois son premier secteur. Signatures a une place fixe, lues par
 * pages ; elles ne peuvent pas venir d'un fichier du volume FATX, dont le contenu commence bien apres. */
static const struct { uint32_t off, len; const char *sig; } others[] = {
    { 0, 6, "LUKS\xBA\xBE" }, { 0, 4, "XFSB" }, { 0, 8, "\xFC\x4E\x2B\xA9\x01\0\0\0" }, { 32, 4, "NXSB" },
    { 3, 8, "NTFS    " }, { 3, 8, "EXFAT   " }, { 3, 8, "-FVE-FS-" }, { 3, 8, "ReFS\0\0\0\0" }, { 54, 4, "FAT1" }, { 82, 8, "FAT32   " },
    { 0, 8, "LABELONE" }, { 512, 8, "LABELONE" }, { 1024, 8, "LABELONE" }, { 1536, 8, "LABELONE" },        /* LVM */
    { 1024, 4, "H+\0\4" }, { 1024, 4, "HX\0\5" }, { 1024, 4, "\x10\x20\xF5\xF2" },                      /* HFS+, F2FS */
    { 4086, 10, "SWAPSPACE2" }, { 4086, 10, "SWAP-SPACE" },
    { 4096, 8, "\xFC\x4E\x2B\xA9\x01\0\0\0" },                                                         /* RAID Linux 1.2 */
    { 4120, 16, "\xC6\x85\x73\xF6\x4E\x1A\x45\xCA\x82\x65\xF5\x7F\x48\xBA\x6D\x81" },                  /* bcache */
    { 32768, 4, "JFS1" }, { 32769, 5, "CD001" }, { 32769, 5, "BEA01" },
    { 65536, 7, "ReIsEr4" }, { 65588, 6, "ReIsEr" }, { 65600, 8, "_BHRfS_M" }, { 65536, 4, "\x01\x16\x19\x70" }, /* GFS2 */
    { 66908, 4, "\x19\x01\x54\x19" },                                                                   /* UFS2 */
};
static uint32_t le(const uint8_t *p, int n) { uint32_t x = 0; while (n--) x = x << 8 | p[n]; return x; }
static uint32_t be(const uint8_t *p, int n) { uint32_t x = 0; while (n--) x = x << 8 | *p++; return x; }

int fatx_foreign(fatx_reader rd, void *ctx, uint64_t off, uint64_t size, uint8_t *b)
{
    uint32_t i, at, page = 1; int ok = 0;
    for (i = 0; i < sizeof others / sizeof *others; i++) {
        at = others[i].off & ~(FATX_PAGE - 1);
        if (at != page) { page = at; ok = size >= (uint64_t)at + FATX_PAGE && !rd(ctx, off + at, b, FATX_PAGE); }
        if (!ok) continue;
        if (!memcmp(b + (others[i].off - at), others[i].sig, others[i].len)) return 1;
        /* ext2, 3, 4 : la signature n'a que deux octets, on verifie aussi la version et la taille des blocs */
        if (i == 0 && b[1080] == 0x53 && b[1081] == 0xEF && le(b + 1100, 4) <= 1 && le(b + 1048, 4) <= 6) return 1;
    }
    /* ZFS laisse les 8 premiers Kio : on cherche ses blocs actifs, de 1 Kio */
    if (size >= 0x21000 && !rd(ctx, off + 0x20000, b, FATX_PAGE))
        for (i = 0; i < FATX_PAGE; i += 1024) if ((le(b + i, 4) == 0x00BAB10C && !le(b + i + 4, 4)) || (be(b + i + 4, 4) == 0x00BAB10C && !le(b + i, 4))) return 1;
    /* RAID Linux 0.90 et 1.0 : a la fin */
    if (size >= 0x20000) {
        uint64_t p = (size & ~0xFFFFull) - 0x10000;
        if (!rd(ctx, off + p, b, FATX_PAGE) && (le(b, 4) == 0xA92B4EFC || be(b, 4) == 0xA92B4EFC) && !le(b + 4, 4) && (b[8] == 90 || b[11] == 90)) return 1;
        p = (size / 512 - 16) & ~7ull;
        if (!rd(ctx, off + p * 512, b, FATX_PAGE) && !memcmp(b, "\xFC\x4E\x2B\xA9\x01\0\0\0", 8) && le(b + 144, 4) == (uint32_t)p && le(b + 148, 4) == (uint32_t)(p >> 32)) return 1;
    }
    return 0;
}

/* plus tolerant que fx_name_ok : on cherche seulement a savoir si c'est un dossier */
static int plausible(const uint8_t *s, uint32_t n)
{
    uint32_t i;
    if (n > FATX_NAME_MAX) return 0;
    for (i = 0; i < n; i++) if (s[i] < 32 || s[i] == '/' || s[i] == '\\') return 0;
    return 1;
}
int fatx_recognize(fatx_reader rd, void *ctx, uint64_t off, uint64_t size, uint32_t sector, uint8_t *b, fatx_ident *id)
{
    uint32_t (*r)(const uint8_t *, int), root, k, n, x, bad = 0, wrong = 0, live = 0, chain = 0; fatx_geom g; int media;
    size -= size % sector;
    if (off % sector || size < 3 * FATX_PAGE || rd(ctx, off, b, FATX_PAGE)) return 0;
    if (!memcmp(b, "FATX", 4)) r = le; else if (!memcmp(b, "XTAF", 4)) r = be; else return 0;
    if (id) { id->serial = r(b + 4, 4); id->big_endian = r == be; id->live = 0; }
    root = r(b + 12, 4);
    if (fatx_geometry(size, sector, r(b + 8, 4), &g) != FATX_OK || !root || root > g.clusters) return 0;
    if (fatx_foreign(rd, ctx, off, size, b)) return 0;
    /* debut de la table : marqueur de support, puis valeurs possibles */
    if (rd(ctx, off + FATX_PAGE, b, FATX_PAGE)) return 0;
    x = r(b, (int)g.entry_size);
    media = x == (g.entry_size == 2 ? 0xFFF8u : 0xFFFFFFF8u);
    n = FATX_PAGE / g.entry_size; if (n > g.clusters + 1) n = g.clusters + 1;
    for (k = 1; k < n; k++) {
        x = r(b + k * g.entry_size, (int)g.entry_size);
        if (x > g.clusters && x < (g.entry_size == 2 ? 0xFFF0u : 0xFFFFFFF0u)) bad++;
        if (k == root) chain = x;
    }
    /* debut de la racine : une taille de volume fausse la deplace, on lirait alors n'importe quoi. Un secteur
       illisible ne prouve rien contre ce volume */
    n = g.cluster_size < FATX_PAGE ? g.cluster_size : FATX_PAGE;
    if (rd(ctx, off + g.data_off + (uint64_t)(root - 1) * g.cluster_size, b, n)) return media && !bad;
    for (k = 0; k < n; k += 64) {
        const uint8_t *e = b + k;
        if (e[0] == 0xFF || e[0] == 0) break;
        if (e[0] == 0xE5) live++;
        else if (plausible(e + 2, e[0]) && r(e + 44, 4) <= g.clusters) live++;
        else wrong++;
    }
    if (id) id->live = live;
    if (media) return wrong <= live && (live || (chain && !bad));
    return !wrong && !bad && live;
}

/* ---------- zones que BitLocker garde dans le volume ---------- */
static uint64_t le64(const uint8_t *p) { uint64_t x = 0; int i = 8; while (i--) x = x << 8 | p[i]; return x; }
int fatx_bitlocker_zones(fatx_reader rd, void *ctx, uint64_t size, uint32_t sector, uint8_t *s, fatx_zone *z)
{
    static const uint8_t id[16] = { 0x3B, 0xD6, 0x67, 0x49, 0x29, 0x2E, 0xD8, 0x4A, 0x83, 0x99, 0xF6, 0xA3, 0x39, 0xE3, 0xD0, 0x01 };
    const uint8_t *p; int i;
    if (rd(ctx, 0, s, 4096)) return -1;
    if (!memcmp(s + 160, id, 16)) p = s + 176;
    else if (!memcmp(s + 424, id, 16)) p = s + 440;           /* BitLocker To Go */
    else return memcmp(s + 3, "-FVE-FS-", 8) ? 0 : -1;
    for (i = 0; i < 3; i++) {
        z[i].off = le64(p + 8 * i); z[i].len = 65536;
        if (!z[i].off || z[i].off % sector || z[i].off >= size || size - z[i].off < z[i].len) return -1;
    }
    /* chaque copie donne aussi la place du debut deplace et son nombre de secteurs */
    for (i = 0; i < 3; i++) {
        if (rd(ctx, z[i].off, s, 4096) || memcmp(s, "-FVE-FS-", 8) || le64(s + 32) != z[0].off || le64(s + 40) != z[1].off || le64(s + 48) != z[2].off) continue;
        z[3].off = le64(s + 56); z[3].len = (uint64_t)le(s + 28, 4) * sector;
        if (z[3].len < 65536) z[3].len = 65536;                /* 8 Kio d'ordinaire ; de la marge, un cluster ou deux */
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
int fatx_zones_reserved(fatx_reader rd, void *ctx, const fatx_geom *g, int big, const fatx_zone *z, int count, uint8_t *b)
{
    uint64_t have = 1;
    if (!fatx_zones_fit(g, z, count)) return 0;
    for (; count--; z++) {
        uint64_t c = (z->off - g->data_off) / g->cluster_size + 1, last = (z->off + z->len - 1 - g->data_off) / g->cluster_size + 1;
        for (; c <= last && c <= g->clusters; c++) {
            uint64_t at = FATX_PAGE + c * g->entry_size, page = at - at % FATX_PAGE; uint32_t x;
            if (page != have) { if (rd(ctx, page, b, FATX_PAGE)) return 0; have = page; }
            x = big ? be(b + at % FATX_PAGE, (int)g->entry_size) : le(b + at % FATX_PAGE, (int)g->entry_size);
            if (x != (g->entry_size == 2 ? 0xFFF7u : 0xFFFFFFF7u)) return 0;
        }
    }
    return 1;
}
