/* FATX for Windows - recherche des partitions Xbox et Xbox 360 sur un disque entier.
 * Emplacements : Free60, xboxdevwiki, tables publiees par les outils existants. */
#include "fatx_parts.h"
#include "fatx_int.h"

#define LBA28 0x0FFFFFFFull         /* fin de F, et debut de G, sans table de partitions */

static const struct { const char *name; uint64_t off, len; int xtaf; } known[] = {
    { "C", 0x8CA80000ull, 0x1F400000ull, 0 }, { "E", 0xABE80000ull, 0x1312D6000ull, 0 },
    { "X", 0x80000ull, 0x2EE00000ull, 0 }, { "Y", 0x2EE80000ull, 0x2EE00000ull, 0 },
    { "Z", 0x5DC80000ull, 0x2EE00000ull, 0 },
    { "SystemExt", 0x10C080000ull, 0xCE30000ull, 1 }, { "SystemAux", 0x118EB0000ull, 0x8000000ull, 1 },
    { "Compat", 0x120EB0000ull, 0x10000000ull, 1 },
    { "Content", 0x130EB0000ull, 0, 1 },                /* jusqu'a la fin */
    { "Memory", 0x7FF000ull, 0, 1 },
};
#define F_OFF 0x1DD156000ull

/* plus tolerant que fx_name_ok : on cherche seulement a savoir si c'est un dossier */
static int plausible(const uint8_t *s, uint32_t n)
{
    uint32_t i;
    if (n > FATX_NAME_MAX) return 0;
    for (i = 0; i < n; i++) if (s[i] < 32 || s[i] == '/' || s[i] == '\\') return 0;
    return 1;
}

static uint32_t le32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t be32(const uint8_t *p) { return p[3] | (uint32_t)p[2] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[0] << 24; }

int fatx_part_check(fatx_part_read rd, void *ctx, uint64_t off, uint64_t len, uint32_t sector,
                    uint8_t *b, fatx_part *out)
{
    uint32_t (*r32)(const uint8_t *); uint32_t root, serial, spc, k, first; fatx_geom g; uint64_t at; int score = 0, be;
    len -= len % sector;
    if (off % sector || len < 3 * FATX_PAGE) return -1;
    if (rd(ctx, off, b, FATX_PAGE)) return -1;
    if (!memcmp(b, "FATX", 4)) be = 0; else if (!memcmp(b, "XTAF", 4)) be = 1; else return -1;
    r32 = be ? be32 : le32;
    serial = r32(b + 4); spc = r32(b + 8); root = r32(b + 12);
    if (fatx_geometry(len, sector, spc, &g) != FATX_OK || !root || root > g.clusters) return -1;
    /* la racine : une taille de partition fausse la deplace, on lirait alors n'importe quoi */
    at = off + g.data_off + (uint64_t)(root - 1) * g.cluster_size;
    if (rd(ctx, at, b, FATX_PAGE)) return -1;
    for (k = 0; k < FATX_PAGE / 64 && k * 64 < g.cluster_size; k++) {
        const uint8_t *e = b + k * 64;
        if (e[0] == 0xFF || e[0] == 0) break;
        if (e[0] != DELETED && !plausible(e + 2, e[0])) return -1;
        first = r32(e + 44);
        if (e[0] != DELETED && first > g.clusters) return -1;
        score++;
    }
    if (out) { out->off = off; out->len = len; out->serial = serial; out->big_endian = be; out->score = score; }
    return score;
}

static int add(fatx_part *out, int n, int max, const fatx_part *p, const char *name, uint32_t len)
{
    int i; uint32_t k;
    if (n >= max) return n;
    for (i = 0; i < n; i++) if (out[i].off < p->off + p->len && p->off < out[i].off + out[i].len) return n;
    out[n] = *p;
    for (k = 0; k < sizeof out[n].name - 1 && k < len && name[k]; k++) out[n].name[k] = (char)(name[k] >= ' ' && name[k] < 127 ? name[k] : '_');
    while (k && out[n].name[k - 1] == ' ') k--;
    out[n].name[k] = 0;
    return n + 1;
}

int fatx_part_find(fatx_part_read rd, void *ctx, uint64_t size, uint32_t sector,
                   uint8_t *b, fatx_part *out, int max)
{
    fatx_part p, best; uint64_t len[3], g_off = 0; int n = 0, i, k, m; uint8_t *t = b + FATX_PAGE;
    if (rd(ctx, 0, t, FATX_PAGE)) return FATX_EIO;
    /* volume seul, sans rien autour */
    if (fatx_part_check(rd, ctx, 0, size, sector, b, &p) >= 0) return add(out, n, max, &p, "Volume", 16);
    /* table ajoutee par les BIOS modifies : 16 octets de signature, 32 reserves, 14 lignes
       { nom[16], drapeaux, debut, taille, reserve } en secteurs de 512 octets */
    if (!memcmp(t, "****PARTINFO****", 16))
        for (i = 0; i < 14; i++) {
            const uint8_t *e = t + 48 + 32 * i; uint64_t o = (uint64_t)le32(e + 20) * 512, l = (uint64_t)le32(e + 24) * 512;
            if (!(le32(e + 16) & 0x80000000u) || o >= size) continue;
            if (l > size - o) l = size - o;
            if (fatx_part_check(rd, ctx, o, l, sector, b, &p) >= 0) n = add(out, n, max, &p, (const char *)e, 16);
        }
    for (i = 0; i < (int)(sizeof known / sizeof *known); i++) {
        uint64_t l;
        if (known[i].off >= size) continue;
        l = size - known[i].off; if (known[i].len && known[i].len < l) l = known[i].len;
        if (fatx_part_check(rd, ctx, known[i].off, l, sector, b, &p) >= 0 && p.big_endian == known[i].xtaf)
            n = add(out, n, max, &p, known[i].name, 16);
    }
    /* F et G : la taille de F n'est ecrite nulle part, on garde celle qui donne une racine lisible */
    if (size > F_OFF) {
        m = 0;
        for (k = 0; k < 2 && !g_off; k++)
            if ((LBA28 + k) * 512 < size && fatx_part_check(rd, ctx, (LBA28 + k) * 512, size - (LBA28 + k) * 512, sector, b, &p) >= 0) {
                g_off = (LBA28 + k) * 512; n = add(out, n, max, &p, "G", 16);
            }
        if (g_off) len[m++] = g_off - F_OFF;
        else { len[m++] = size - F_OFF; if (LBA28 * 512 < size) len[m++] = LBA28 * 512 - F_OFF; }
        memset(&best, 0, sizeof best); best.score = -1;
        for (k = 0; k < m; k++) if (fatx_part_check(rd, ctx, F_OFF, len[k], sector, b, &p) > best.score) best = p;
        if (best.score >= 0 && !best.big_endian) n = add(out, n, max, &best, "F", 16);
    }
    return n;
}
