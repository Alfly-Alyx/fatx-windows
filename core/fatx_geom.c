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

/* ---------- partition dont la taille n'est plus celle du formatage ---------- */
/* La longueur de la table se deduit de la taille de la partition. Un autre outil qui change cette taille sans toucher au
 * volume deplace donc la place ou la racine est cherchee. Rien dans l'en-tete ne le dit : on retrouve la vraie racine.
 * Agrandie : elle est restee dans ce qui passe maintenant pour la table. Reduite : elle est plus loin, apres le reste de
 * la table. Une page de la table ne se lit pas comme un dossier dont les fichiers sont attribues dans cette table. */
#define CHUNK 65536u
#define CAP   (256u << 20)                      /* une table plus longue apres une reduction n'est pas cherchee */
typedef struct {
    fatx_reader rd; void *ctx; uint64_t size, have; uint32_t sector, cs, root;
    uint32_t (*r)(const uint8_t *, int); uint8_t *b, *t;        /* t : une page lue a part, a la position have */
} scan;
typedef struct { uint32_t live, first[8], dirs[8], jnl; int nfirst, ndirs; } listing;

static const uint8_t *page_at(scan *s, uint64_t off)
{
    if (off % FATX_PAGE || off + FATX_PAGE > s->size) return NULL;
    if (s->have != off) { s->have = 1; if (s->rd(s->ctx, off, s->t, FATX_PAGE)) return NULL; s->have = off; }
    return s->t;
}
static uint32_t wide(uint32_t x, uint32_t es) { return es == 2 && x >= 0xFFF0u ? x | 0xFFFF0000u : x; }
static uint32_t link_of(scan *s, uint32_t es, uint32_t c)      /* 0 : libre ou illisible */
{
    uint64_t at = FATX_PAGE + (uint64_t)c * es; const uint8_t *p = page_at(s, at - at % FATX_PAGE);
    return p ? wide(s->r(p + at % FATX_PAGE, (int)es), es) : 0;
}
/* une entree de dossier, sans indulgence. *first : son premier cluster */
static int entry_ok(const scan *s, const uint8_t *e, uint32_t max, uint32_t *first)
{
    *first = s->r(e + 44, 4);
    return e[0] && plausible(e + 2, e[0]) && !(e[1] & 0xC8) && *first <= max && (*first || (!(e[1] & FATX_ATTR_DIR) && !s->r(e + 48, 4)));
}
/* la page p, a la position at, est-elle le debut de la racine ? g recoit alors la disposition qui va avec */
static int root_at(scan *s, const uint8_t *p, uint64_t at, fatx_geom *g, listing *l)
{
    uint64_t skip = (uint64_t)(s->root - 1) * s->cs, map; uint32_t k, i, n, max, f, wrong = 0, clean = 0, linked = 0, loose = 0, x;
    if (at < skip + 2 * FATX_PAGE || (at - skip) % FATX_PAGE) return 0;
    g->data_off = at - skip; g->fat_len = g->data_off - FATX_PAGE;
    g->entry_size = g->fat_len <= 0x20000 ? 2 : 4;
    if (g->entry_size == 4 && g->fat_len < 0x40000) return 0;
    map = g->fat_len / g->entry_size;
    if (g->entry_size == 2 && map > 0xFFEF) map = 0xFFEF;
    if (map > 0xFFFFFFEFu || g->data_off + s->cs > s->size) return 0;
    max = (uint32_t)map - 1;
    g->sector = s->sector; g->cluster_size = s->cs; g->spc = s->cs / s->sector;
    g->clusters = (s->size - g->data_off) / s->cs < max ? (uint32_t)((s->size - g->data_off) / s->cs) : max;
    if (s->root > g->clusters) return 0;
    memset(l, 0, sizeof *l);
    n = s->cs < FATX_PAGE ? s->cs : FATX_PAGE;
    for (k = 0; k < n && p[k] != 0xFF && p[k]; k += 64) {
        const uint8_t *e = p + k;
        if (e[0] == 0xE5) continue;
        if (!entry_ok(s, e, max, &f)) { wrong++; continue; }
        l->live++;
        for (i = 2u + e[0]; i < 43 && e[i] == e[i + 1]; i++) ;
        clean += e[0] == FATX_NAME_MAX || (i == 43 && (e[43] == 0xFF || !e[43]));     /* reste du nom rempli d'un seul octet */
        if (!f) continue;
        x = link_of(s, g->entry_size, f);
        if (x && (x <= max || x == 0xFFFFFFFFu)) linked++; else loose++;
        if (l->nfirst < 8) l->first[l->nfirst++] = f;
        if (e[1] & FATX_ATTR_DIR && l->ndirs < 8) l->dirs[l->ndirs++] = f;
        if (e[0] == 11 && !memcmp(e + 2, "fatxfsd.jnl", 11)) l->jnl = f;
    }
    return linked && wrong * 4 <= l->live && loose * 4 <= linked && clean * 2 >= l->live;
}
/* les dossiers et le journal que cite la racine sont-ils la ou g les place, ou la ou n les place ? */
static int agrees(scan *s, const listing *l, const fatx_geom *g, const fatx_geom *n)
{
    int i, k, score = 0; uint32_t f; const uint8_t *p;
    for (k = 0; k < 2; k++) {
        const fatx_geom *w = k ? n : g; int v = k ? -1 : 1;
        for (i = 0; i < l->ndirs; i++) {
            uint64_t at = w->data_off + (uint64_t)(l->dirs[i] - 1) * w->cluster_size, in = at % FATX_PAGE;
            if (!(p = page_at(s, at - in)) || p[in] == 0xE5) continue;
            for (f = 0; f < 64 && p[in + f] == 0xFF; f++) ;      /* un dossier vide compte aussi */
            if (f == 64 || entry_ok(s, p + in, 0xFFFFFFEFu, &f)) score += v;
        }
        if (l->jnl) {
            uint64_t at = w->data_off + (uint64_t)(l->jnl - 1) * w->cluster_size, in = at % FATX_PAGE;
            if ((p = page_at(s, at - in)) && !memcmp(p + in, "OFATXJNL", 8) && le(p + in + 32, 4) == l->jnl) score += 4 * v;
        }
    }
    return score;
}
/* lit [at, end[ dans b ; une page illisible vaut une page de zeros */
static uint32_t chunk(scan *s, uint64_t at, uint64_t end)
{
    uint32_t n = end - at < CHUNK ? (uint32_t)(end - at) : CHUNK, i;
    if (s->rd(s->ctx, at, s->b, n))
        for (i = 0; i < n; i += FATX_PAGE) if (s->rd(s->ctx, at + i, s->b + i, FATX_PAGE)) memset(s->b + i, 0, FATX_PAGE);
    return n;
}
/* ---------- changement de taille demande par Windows ---------- */
#define NOTE 384u                               /* dans le premier secteur : a la fois ecrit et efface avec l'en-tete, en une fois */
static uint32_t note_sum(const uint8_t *p)
{
    uint32_t s = 0x811C9DC5u, i;
    for (i = 0; i < 16; i++) s = (s ^ p[i]) * 0x01000193u;
    for (i = NOTE; i < NOTE + 16; i++) s = (s ^ p[i]) * 0x01000193u;
    return s;
}
int fatx_noted(const uint8_t *p, uint64_t *from)
{
    uint32_t s = 0; int i;
    if (memcmp(p + NOTE, "FATXSIZE", 8)) return 0;
    for (i = 3; i >= 0; i--) s = s << 8 | p[NOTE + 16 + i];
    if (s != note_sum(p)) return 0;
    for (*from = 0, i = 7; i >= 0; i--) *from = *from << 8 | p[NOTE + 8 + i];
    return 1;
}
void fatx_note(uint8_t *p, uint64_t from)
{
    uint32_t s; int i;
    if (!from) { if (!memcmp(p + NOTE, "FATXSIZE", 8)) memset(p + NOTE, p[NOTE - 1], 20); return; }
    memcpy(p + NOTE, "FATXSIZE", 8);
    for (i = 0; i < 8; i++) p[NOTE + 8 + i] = (uint8_t)(from >> 8 * i);
    s = note_sum(p);
    for (i = 0; i < 4; i++) p[NOTE + 16 + i] = (uint8_t)(s >> 8 * i);
}

int fatx_moved(fatx_reader rd, void *ctx, uint64_t size, uint32_t sector, uint8_t *b, fatx_geom *g)
{
    scan s; listing l, was; fatx_geom n; uint64_t at, end, top; uint32_t i, k, x, es, c, map, used = 0, big = 0, past[8], npast = 0; int there, sure; const uint8_t *p;
    memset(&s, 0, sizeof s);
    size -= size % sector;
    s.rd = rd; s.ctx = ctx; s.size = size - size % FATX_PAGE; s.sector = sector; s.b = b; s.t = b + CHUNK; s.have = 1;
    if (size < 3 * FATX_PAGE || !(p = page_at(&s, 0))) return 0;
    if (!memcmp(p, "FATX", 4)) s.r = le; else if (!memcmp(p, "XTAF", 4)) s.r = be; else return 0;
    s.root = s.r(p + 12, 4);
    if (fatx_geometry(size, sector, s.r(p + 8, 4), &n) || !s.root || s.root > n.clusters) return 0;
    if (fatx_noted(p, &at) && !fatx_geometry(at, sector, s.r(p + 8, 4), g) && (g->data_off != n.data_off || g->entry_size != n.entry_size)) return FATX_MOVED;
    s.cs = n.cluster_size; es = n.entry_size; map = (uint32_t)(n.fat_len / es);
    end = n.data_off + (uint64_t)(s.root - 1) * s.cs;           /* la ou la racine est cherchee */
    /* la racine y est-elle ? une page a part : root_at se sert de t */
    there = end + FATX_PAGE <= s.size && !rd(ctx, end, b, FATX_PAGE) && root_at(&s, b, end, g, &was) && g->data_off == n.data_off;

    /* la table, telle que la taille actuelle la donne */
    for (at = FATX_PAGE; at < n.data_off; at += k) {
        k = chunk(&s, at, n.data_off);
        for (i = 0; i < k; i += FATX_PAGE) {
            if (at + i < 2 * FATX_PAGE || !root_at(&s, b + i, at + i, g, &l)) continue;
            /* des dossiers peuvent aussi tomber juste la ou la racine est cherchee */
            sure = agrees(&s, &l, g, &n);
            if (sure < 0 || (!sure && there && l.live < 2 && end - (at + i) >= s.cs)) continue;
            return FATX_MOVED;
        }
        for (i = 0; i < k; i += es) {
            c = (uint32_t)((at - FATX_PAGE + i) / es);
            if (!c || !(x = wide(s.r(b + i, (int)es), es))) continue;
            used++;
            if (c <= n.clusters && x > n.clusters && x < map && npast < 8) past[npast++] = x;
        }
    }
    /* des chaines finissent apres la fin de la partition ? fatx_check, qui connait la taille des fichiers, voit les autres cas */
    for (i = 0; i < npast; i++) {
        for (x = past[i], k = 0; x > n.clusters && x < map && k < map; k++) x = link_of(&s, es, x);
        if (x == 0xFFFFFFFFu) { *g = n; return FATX_CUT; }
    }
    if (there || used < 2) return FATX_OK;

    /* rien la ou la racine est cherchee, alors que des clusters sont attribues : la suite de la table, puis la racine ? */
    top = s.size < CAP ? s.size : CAP;
    for (at = end - end % FATX_PAGE; at < top; at += k) {
        k = chunk(&s, at, top);
        for (i = 0; i < k; i += FATX_PAGE) {
            uint64_t o = at + i;
            if (o > n.data_off && root_at(&s, b + i, o, g, &l) && big < g->fat_len / 4 && agrees(&s, &l, g, &n) >= 0) return FATX_MOVED;
            if (o <= 0x20000) continue;         /* des entrees de 16 bits : toutes les valeurs sont possibles */
            for (x = 0; x < FATX_PAGE; x += 4) { c = s.r(b + i + x, 4); if (c < 0xFFFFFFF0u && c > big) big = c; }
            if (big >= CAP / 4) return FATX_OK;
        }
    }
    return FATX_OK;
}

/* ---------- zones que BitLocker garde dans le volume ---------- */
static uint64_t le64(const uint8_t *p) { uint64_t x = 0; int i = 8; while (i--) x = x << 8 | p[i]; return x; }
/* Pendant un chiffrement (« Encrypt-on-Write », description de libbde) : deux descripteurs, des cartes, et un journal par carte.
 * at : place des descripteurs. Rend le nombre de zones, -1 si elles sont illisibles. */
static int eow_zones(fatx_reader rd, void *ctx, uint64_t size, uint32_t sector, uint8_t *s, fatx_zone *z, const uint64_t *at)
{
    uint64_t map[6]; uint32_t i, k, n, log, len; int c = 0;
    for (k = 0; k < 2; k++) {
        if (!at[k] || at[k] % sector || at[k] > size - 4096 || rd(ctx, at[k], s, 4096) || memcmp(s, "FVE-EOW", 8)) continue;
        if (le64(s + 40) == at[0] && le64(s + 48) == at[1] && (n = (uint32_t)le(s + 32, 4)) != 0 && n <= 6) break;
    }
    if (k == 2) return -1;
    log = (uint32_t)le(s + 24, 4); len = (uint32_t)le(s + 10, 2);
    for (i = 0; i < n; i++) map[i] = le64(s + 56 + 8 * i);
    for (k = 0; k < 2; k++) { z[c].off = at[k]; z[c++].len = len; }
    for (i = 0; i < n; i++) {
        if (!map[i] || map[i] % sector || map[i] > size - 4096 || rd(ctx, map[i], s, 4096) || memcmp(s, "FVE-EOWBM", 10)) return -1;
        z[c].off = map[i]; z[c++].len = le(s + 12, 4); z[c].off = le64(s + 36); z[c++].len = log;
    }
    for (i = 0; i < (uint32_t)c; i++) { if (!z[i].len || !z[i].off || z[i].off % sector || z[i].off >= size || size - z[i].off < z[i].len) return -1; z[i].real = z[i].len; }
    return c;
}
int fatx_bitlocker_zones(fatx_reader rd, void *ctx, uint64_t size, uint32_t sector, uint8_t *s, fatx_zone *z)
{
    static const uint8_t id[16] = { 0x3B, 0xD6, 0x67, 0x49, 0x29, 0x2E, 0xD8, 0x4A, 0x83, 0x99, 0xF6, 0xA3, 0x39, 0xE3, 0xD0, 0x01 };
    static const uint8_t busy[16] = { 0x3B, 0x4D, 0xA8, 0x92, 0x80, 0xDD, 0x0E, 0x4D, 0x9E, 0x4E, 0xB1, 0xE3, 0x28, 0x4E, 0xAE, 0xD8 };
    const uint8_t *p; uint64_t eow[2] = { 0, 0 }; int i, k = 0, busy_now = 0;
    if (rd(ctx, 0, s, 4096)) return -1;
    if (!memcmp(s + 160, id, 16)) p = s + 176;
    else if (!memcmp(s + 160, busy, 16)) { p = s + 176; busy_now = 1; eow[0] = le64(s + 200); eow[1] = le64(s + 208); }
    else if (!memcmp(s + 424, id, 16)) p = s + 440;           /* BitLocker To Go */
    else return memcmp(s + 3, "-FVE-FS-", 8) ? 0 : -1;
    for (i = 0; i < 3; i++) {
        z[i].off = le64(p + 8 * i); z[i].len = z[i].real = 65536;
        if (!z[i].off || z[i].off % sector || z[i].off >= size || size - z[i].off < z[i].len) return -1;
    }
    /* chaque copie donne aussi la place du debut deplace et son nombre de secteurs */
    for (i = 0; i < 3; i++) {
        if (rd(ctx, z[i].off, s, 4096) || memcmp(s, "-FVE-FS-", 8) || le64(s + 32) != z[0].off || le64(s + 40) != z[1].off || le64(s + 48) != z[2].off) continue;
        z[3].off = le64(s + 56); z[3].len = z[3].real = (uint64_t)le(s + 28, 4) * sector;
        if (z[3].len < 65536) z[3].len = 65536;                /* 8 Kio d'ordinaire ; de la marge, un cluster ou deux */
        if (!z[3].off && !busy_now) return 3;
        if (!z[3].off) return -1;
        if (z[3].off >= size) return -1;
        if (size - z[3].off < z[3].len) z[3].len = size - z[3].off;
        if (z[3].real > z[3].len) z[3].real = z[3].len;
        if (busy_now && (k = eow_zones(rd, ctx, size, sector, s, z + 4, eow)) < 0) return -1;
        return 4 + k;
    }
    return -1;
}
uint64_t fatx_bitlocker_size(fatx_reader rd, void *ctx, const fatx_zone *z, uint8_t *s)
{
    int i, bad = 0; uint64_t n;                                /* 1 : une copie n'a pas pu etre lue, et aucune autre ne le dit */
    for (i = 0; i < 3; i++) if (rd(ctx, z[i].off, s, 4096)) bad = 1; else if (!memcmp(s, "-FVE-FS-", 8) && (n = le64(s + 16)) != 0) return n;
    return (uint64_t)bad;
}
int fatx_bitlocker_done(fatx_reader rd, void *ctx, const fatx_zone *z, uint8_t *s)
{
    int i;                                                     /* etat actuel et suivant : 4 = chiffre */
    for (i = 0; i < 3; i++) if (rd(ctx, z[i].off, s, 4096) || memcmp(s, "-FVE-FS-", 8) || le(s + 12, 2) != 4 || le(s + 14, 2) != 4) return 0;
    return 1;
}
int fatx_sealed_at(uint64_t from, uint64_t to, uint64_t at[3])
{
    from = (from + FATX_PAGE - 1) / FATX_PAGE; to /= FATX_PAGE;
    if (to < from + 3) return 0;
    at[0] = from * FATX_PAGE; at[1] = (from + to) / 2 * FATX_PAGE; at[2] = (to - 1) * FATX_PAGE; return 1;
}
int fatx_sealed(fatx_reader raw, void *rctx, fatx_reader vol, void *vctx, uint64_t from, uint64_t to, uint8_t *b)
{
    uint64_t at[3]; int i;
    if (!fatx_sealed_at(from, to, at)) return 0;
    for (i = 0; i < 3; i++) if (raw(rctx, at[i], b, FATX_PAGE) || vol(vctx, at[i], b + FATX_PAGE, FATX_PAGE) || !memcmp(b, b + FATX_PAGE, FATX_PAGE)) return 0;
    return 1;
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

/* ---------- fichiers de BitLocker ---------- */
int fatx_fve_name(const uint8_t *n, uint32_t len)
{
    uint32_t i;
    if ((len != 37 && (len != 39 || n[37] != '.' || n[38] < '0' || n[38] > '9')) || memcmp(n, "FVE2.", 5)) return 0;
    for (i = 5; i < 37; i++) if (!((n[i] >= '0' && n[i] <= '9') || ((n[i] | 32) >= 'a' && (n[i] | 32) <= 'f'))) return 0;
    return 1;
}
static const uint8_t *fve_page(fatx_fve *f, uint64_t at)
{
    uint64_t page = at - at % FATX_PAGE;
    if (f->have != page) { f->have = 1; if (f->rd(f->ctx, page, f->b, FATX_PAGE)) return NULL; f->have = page; }
    return f->b + at % FATX_PAGE;
}
static uint32_t fve_link(fatx_fve *f, uint32_t c)          /* 0 : fin, libre, defectueux ou illisible */
{
    const uint8_t *p = c && c <= f->g->clusters ? fve_page(f, FATX_PAGE + (uint64_t)c * f->g->entry_size) : NULL; uint32_t x;
    if (!p) return 0;
    x = f->big_endian ? be(p, (int)f->g->entry_size) : le(p, (int)f->g->entry_size);
    return x <= f->g->clusters ? x : 0;
}
/* dossier dont le premier cluster est c : soit le sous-dossier cherche, soit la liste des fichiers de BitLocker */
static uint32_t fve_walk(fatx_fve *f, uint32_t c, int list)
{
    static const char dir[] = "system volume information"; uint32_t i, k, steps, first, size;
    for (steps = 0; c && steps < 4096; steps++, c = fve_link(f, c))
        for (i = 0; i < f->g->cluster_size; i += 64) {
            const uint8_t *e = fve_page(f, f->g->data_off + (uint64_t)(c - 1) * f->g->cluster_size + i);
            if (!e || !e[0] || e[0] == 0xFF) return 0;
            if (e[0] > FATX_NAME_MAX) continue;                 /* efface */
            first = f->big_endian ? be(e + 44, 4) : le(e + 44, 4); size = f->big_endian ? be(e + 48, 4) : le(e + 48, 4);
            if (!first || first > f->g->clusters) continue;
            if (!list) {
                if (e[0] != sizeof dir - 1 || !(e[1] & FATX_ATTR_DIR)) continue;
                for (k = 0; k < sizeof dir - 1 && (e[2 + k] >= 'A' && e[2 + k] <= 'Z' ? e[2 + k] | 32 : e[2 + k]) == (uint8_t)dir[k]; k++) ;
                if (k == sizeof dir - 1) return first;
            } else if (!(e[1] & FATX_ATTR_DIR) && size && fatx_fve_name(e + 2, e[0]) && f->count < FATX_FVE_FILES) {
                f->entry[f->count] = f->g->data_off + (uint64_t)(c - 1) * f->g->cluster_size + i; f->first[f->count] = first; f->len[f->count++] = (size - 1) / f->g->cluster_size + 1;
            }
        }
    return 0;
}
int fatx_fve_open(fatx_fve *f, fatx_reader rd, void *ctx, const fatx_geom *g, int big, uint32_t root, uint8_t *b)
{
    f->rd = rd; f->ctx = ctx; f->g = g; f->b = b; f->have = 1; f->big_endian = big; f->count = 0; f->at = f->left = 0;
    if (root && root <= g->clusters) fve_walk(f, fve_walk(f, root, 0), 1);
    return f->count;
}
int fatx_fve_holds(fatx_fve *f, uint32_t c)
{
    uint32_t x, n; int i;
    /* presque toujours, la suite du fichier precedent */
    if (f->left && (x = fve_link(f, f->at)) == c) { f->at = c; f->left--; return 1; }
    for (i = 0; i < f->count; i++)
        for (x = f->first[i], n = f->len[i]; n && x; n--, x = fve_link(f, x)) if (x == c) { f->at = c; f->left = n - 1; return 1; }
    return 0;
}
int fatx_zones_kept(fatx_reader rd, void *ctx, const fatx_geom *g, int big, uint32_t root, const fatx_zone *z, int count, uint8_t *b)
{
    fatx_fve f;
    if (!fatx_zones_fit(g, z, count)) return 0;
    fatx_fve_open(&f, rd, ctx, g, big, root, b);
    for (; count--; z++) {
        uint64_t len = z->real ? z->real : z->len, c = (z->off - g->data_off) / g->cluster_size + 1, last = (z->off + len - 1 - g->data_off) / g->cluster_size + 1;
        for (; c <= last && c <= g->clusters; c++) {
            const uint8_t *p = fve_page(&f, FATX_PAGE + c * g->entry_size);
            if (!p) return 0;
            if ((big ? be(p, (int)g->entry_size) : le(p, (int)g->entry_size)) != (g->entry_size == 2 ? 0xFFF7u : 0xFFFFFFF7u) && !fatx_fve_holds(&f, (uint32_t)c)) return 0;
        }
    }
    return 1;
}
