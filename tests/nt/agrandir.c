/* Agrandir un volume sous BitLocker par les outils de Windows, avec le faux noyau : reponses au noyau pendant que BitLocker chiffre la
   place ajoutee, arret avant la fin, chiffrement qui n'arrive jamais, puis volume adapte. Le disque montre le volume change par un XOR.
   Usage : agrandir secteur clusters_en_secteurs X|F ; driver compile avec FATX_GROW_BITLOCKER=1 */
#include "fakent.h"
#include <string.h>
#include "../../core/fatx_resize.h"
__declspec(dllimport) unsigned long strtoul(const char *, char **, int); __declspec(dllimport) char *__stdcall GetCommandLineA(void);
__declspec(dllimport) void *__stdcall VirtualAlloc(void *, SIZE_T, ULONG, ULONG); __declspec(dllimport) __declspec(noreturn) void __stdcall ExitProcess(ULONG);
#define CHK(x) do { NTSTATUS s_ = (x); if (s_) die("agrandir.c:%d : %s : %08x", __LINE__, #x, s_); } while (0)
#define VEUT(x, v) do { NTSTATUS s_ = (x); if (s_ != (NTSTATUS)(v)) die("agrandir.c:%d : %s : %08x au lieu de %08x", __LINE__, #x, s_, (NTSTATUS)(v)); } while (0)
#define OUI(x) do { if (!(x)) die("agrandir.c:%d : %s", __LINE__, #x); } while (0)
#define RW (FILE_GENERIC_READ | FILE_GENERIC_WRITE | DELETE)
enum { S1 = 64 << 20, S2 = 200 << 20, BASE = 1 << 20 };
static UCHAR *img, *copy, page[2 * 4096]; static fk_disk d[30], raw; static int nd, be; static ULONG sector, spc, cs; static VOLUME_DISK_EXTENTS ext; static ULONGLONG zone[4] = { 20u << 20, 30u << 20, 40u << 20, 45u << 20 };
static int rd(void *c, uint64_t o, void *p, size_t n) { memcpy(p, img + o, n); return 0; }
static int wr(void *c, uint64_t o, const void *p, size_t n) { memcpy(img + o, p, n); return 0; }
static int fl(void *c) { return 0; }
static void *al(void *c, size_t n) { return fk_alloc(n); }
static void re(void *c, void *p) { fk_free(p); }
static const fatx_io io = { 0, rd, wr, fl, al, re, 0 };
/* pour fatx_resize.c */
void *malloc(size_t n) { return VirtualAlloc(0, n, 0x3000, 4); }
void *calloc(size_t n, size_t m) { return VirtualAlloc(0, n * m, 0x3000, 4); }
void free(void *p) { }
static int brut(void *c, uint64_t o, void *p, uint32_t n) { memcpy(p, raw.data + BASE + o, n); return 0; }
static int clair(void *c, uint64_t o, void *p, uint32_t n) { memcpy(p, img + o, n); return 0; }
/* ce que le disque montre : chiffre jusqu'a la place donnee, en clair ensuite. etat : 4 = BitLocker a fini */
static void disque2(ULONGLONG chiffre, int etat, ULONGLONG connu)
{
    static const UCHAR id[16] = { 0x3B, 0xD6, 0x67, 0x49, 0x29, 0x2E, 0xD8, 0x4A, 0x83, 0x99, 0xF6, 0xA3, 0x39, 0xE3, 0xD0, 0x01 }; UCHAR *p = raw.data + BASE; ULONGLONG i;
    for (i = 0; i < S2 / 8; i++) ((ULONGLONG *)p)[i] = ((ULONGLONG *)img)[i] ^ (i * 8 < chiffre ? 0xA5A5A5A5A5A5A5A5ull : 0);
    memcpy(p + 3, "-FVE-FS-", 8); memcpy(p + 160, id, 16); memcpy(p + 176, zone, 24);
    for (i = 0; i < 3; i++) { UCHAR *z = p + zone[i]; memset(z, 0, 4096); memcpy(z, "-FVE-FS-", 8); z[12] = (UCHAR)etat; z[14] = 4; *(ULONGLONG *)(z + 16) = connu; *(ULONG *)(z + 28) = 8192 / sector; memcpy(z + 32, zone, 32); }
}
static void disque(ULONGLONG chiffre, int etat) { disque2(chiffre, etat, chiffre); }
static fatx_zone zo[4];
static fk_disk *monte(ULONGLONG taille) { fk_disk *x = &d[nd++]; fk_new_disk(x, img, taille, sector); CHK(fk_mount(x)); return x; }
static void calme(void) { ULONG i; fk_timers(); fk_pump(); for (i = 0; i < 400 && fk_lazy_write(i); i++) ; fk_timers(); fk_pump(); }
static void demonte(fk_disk *x) { fk_file f; ULONG g; calme(); CHK(nt_open(x, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); CHK(nt_fsctl(&f, FSCTL_LOCK_VOLUME, 0, 0, 0, 0, &g)); CHK(nt_fsctl(&f, FSCTL_DISMOUNT_VOLUME, 0, 0, 0, 0, &g)); nt_close(&f); calme(); }
static const char *nom(ULONG i) { static char n[8]; strcpy(n, "\\f000"); n[2] += (char)(i / 100); n[3] += (char)(i / 10 % 10); n[4] += (char)(i % 10); return n; }
static ULONG taille(ULONG i) { return (i * 77773) % 900000 + 1; }
static NTSTATUS ecrit(fk_disk *x, ULONG i)
{ static UCHAR b[65536]; fk_file f; ULONG o, n = taille(i), k; NTSTATUS s = nt_open(x, nom(i), RW, FILE_CREATE, 0, 0, &f); if (s) return s; for (o = 0; o < n && !s; o += k) { k = min(sizeof b, n - o); memset(b, (int)(i * 7 + o / 65536 + 1), k); s = nt_write(&f, o, b, k, 0); } nt_close(&f); return s; }
static void relit(fk_disk *x, ULONG de, ULONG a)
{ static UCHAR b[65536]; fk_file f; ULONG i, o, k, got; for (i = de; i < a; i++) { CHK(nt_open(x, nom(i), FILE_GENERIC_READ, FILE_OPEN, 0, 0, &f)); for (o = 0; o < taille(i); o += got) { CHK(nt_read(&f, o, b, sizeof b, 0, &got)); OUI(got == min(sizeof b, taille(i) - o)); for (k = 0; k < got; k++) if (b[k] != (UCHAR)(i * 7 + o / 65536 + 1)) die("fichier %u, octet %u", i, o + k); } nt_close(&f); } }
static void vds(int on) { static const WCHAR *was; if (on) { was = fk_program; fk_program = L"\\x\\Windows\\System32\\vds.exe"; } else fk_program = was; fk_user = (BOOLEAN)on; }
static BOOLEAN ntfs(fk_disk *x) { static struct { FILE_FS_ATTRIBUTE_INFORMATION i; WCHAR more[20]; } fa; fk_file f; CHK(nt_open(x, "\\", FILE_READ_ATTRIBUTES, FILE_OPEN, 0, 0, &f)); vds(1); CHK(nt_qvol(&f, FileFsAttributeInformation, &fa, sizeof fa, 0)); vds(0); nt_close(&f); return !memcmp(fa.i.FileSystemName, L"NTFS", 8); }
static NTSTATUS agrandit(fk_disk *x) { fk_file f; LONGLONG n = S2 / sector; ULONG g; NTSTATUS s; CHK(nt_open(x, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); vds(1); s = nt_fsctl(&f, FSCTL_EXTEND_VOLUME, &n, sizeof n, 0, 0, &g); vds(0); nt_close(&f); return s; }
static void vu(fk_disk *x, int noyau, ULONGLONG t)       /* t : 0, comme avant ; sinon, la partition entiere */
{
    static struct { VOLUME_BITMAP_BUFFER b; UCHAR more[40000]; } bm; RETRIEVAL_POINTERS_BUFFER p; RETRIEVAL_POINTER_BASE base; STARTING_VCN_INPUT_BUFFER s = { 0 }; fk_file f; ULONG g, i, total, pris; NTSTATUS st; fatx_geom geo; OUI(!fatx_geometry(S1, sector, spc, &geo)); total = (ULONG)((S2 - geo.data_off) / cs); pris = geo.clusters + 1;
    CHK(nt_open(x, "", FILE_READ_DATA, FILE_OPEN, 0, 0, &f)); fk_user = !noyau; memset(&p, 0, sizeof p); st = nt_fsctl(&f, FSCTL_GET_RETRIEVAL_POINTERS, &s, sizeof s, &p, sizeof p, &g);
    if (t) { CHK(st); OUI(g == sizeof p && p.ExtentCount == 1 && !p.StartingVcn.QuadPart && !p.Extents[0].Lcn.QuadPart && p.Extents[0].NextVcn.QuadPart == total); s.StartingVcn.QuadPart = total; VEUT(nt_fsctl(&f, FSCTL_GET_RETRIEVAL_POINTERS, &s, sizeof s, &p, sizeof p, &g), STATUS_END_OF_FILE); }
    else OUI(st || p.Extents[0].NextVcn.QuadPart != total);
    CHK(nt_fsctl(&f, FSCTL_GET_RETRIEVAL_POINTER_BASE, 0, 0, &base, sizeof base, &g)); OUI(base.FileAreaOffset.QuadPart == geo.data_off / sector);
    s.StartingVcn.QuadPart = 0; CHK(nt_fsctl(&f, FSCTL_GET_VOLUME_BITMAP, &s, sizeof s, &bm, sizeof bm, &g)); OUI(bm.b.BitmapSize.QuadPart == (t ? total : geo.clusters));
    if (t) { static struct { VOLUME_BITMAP_BUFFER b; UCHAR more[40000]; } vrai; fk_user = TRUE; CHK(nt_fsctl(&f, FSCTL_GET_VOLUME_BITMAP, &s, sizeof s, &vrai, sizeof vrai, &g)); fk_user = !noyau;       /* la vraie carte, puis la place ajoutee, libre */
        OUI(vrai.b.BitmapSize.QuadPart == geo.clusters); for (i = 0; i < total; i++) OUI((bm.b.Buffer[i / 8] >> (i & 7) & 1) == (i < geo.clusters ? vrai.b.Buffer[i / 8] >> (i & 7) & 1 : i < pris));
        for (g = 1; g < total; g += total / 9) { ULONG h, de = g & ~7u; s.StartingVcn.QuadPart = g; memset(&vrai, 0xEE, sizeof vrai); CHK(nt_fsctl(&f, FSCTL_GET_VOLUME_BITMAP, &s, sizeof s, &vrai, sizeof vrai, &h)); OUI(vrai.b.BitmapSize.QuadPart == total - de); for (i = de; i < total; i++) OUI((vrai.b.Buffer[(i - de) / 8] >> (i & 7) & 1) == (bm.b.Buffer[i / 8] >> (i & 7) & 1)); } }
    fk_user = FALSE; nt_close(&f);
}
/* comme BitLocker au montage : ses zones, marquees defectueuses au formatage, passent dans ses fichiers */
static void mettre(UCHAR *q, ULONG n, ULONG val) { ULONG j; for (j = 0; j < n; j++) q[be ? n - 1 - j : j] = (UCHAR)(val >> 8 * j); }
static void fichiers(void)
{
    static UCHAR zero[65536]; fatx_vol v; fatx_node n; fatx_fve f; char p[] = "/System Volume Information/FVE2.0123456789abcdef0123456789abcdef.0"; int i; ULONG c, k, es, der;
    OUI(!fatx_mount(&v, &io, S1, sector, 0) && !fatx_mkdir(&v, "/System Volume Information")); es = v.g.entry_size;
    for (i = 0; i < 5; i++) { p[sizeof p - 2] = (char)('0' + i); OUI(!fatx_create(&v, p, 0, &n) && !fatx_write(&v, &n, 0, zero, i < 4 ? 100 : 65536, 0)); }
    OUI(fatx_fve_open(&f, clair, 0, &v.g, be, 1, page) == 5);
    for (i = 0; i < 4; i++) {
        UCHAR *t = img + 4096; mettre(t + f.first[i] * es, es, 0); c = (ULONG)((zone[i] - v.g.data_off) / cs) + 1; der = (ULONG)((zone[i] + 65535 - v.g.data_off) / cs) + 1;
        mettre(img + f.entry[i] + 44, 4, c); mettre(img + f.entry[i] + 48, 4, (der - c + 1) * cs); for (k = c; k <= der; k++) mettre(t + k * es, es, k < der ? k + 1 : ~0u);
    }
    OUI(fatx_zones_kept(clair, 0, &v.g, be, 1, zo, 4, page) && !fatx_zones_reserved(clair, 0, &v.g, be, zo, 4, page)); fatx_unmount(&v);
}
static void vide(void) { ULONGLONG i; for (i = S1 / 8; i < S2 / 8; i++) if (((ULONGLONG *)img)[i]) die("ecrit dans la place ajoutee, a %llu", i * 8); }
/* fichiers et dossiers restes ouverts : le verrou est refuse ; apres un demontage force, l'ancien montage n'ecrit plus rien */
static ULONG verrou(fk_disk *x) { fk_file f; ULONG g; NTSTATUS s; calme(); CHK(nt_open(x, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); s = nt_fsctl(&f, FSCTL_LOCK_VOLUME, 0, 0, 0, 0, &g); nt_close(&f); return s; }
static void ouverts(void)
{
    static UCHAR b[65536]; fk_disk *x = monte(S1), *y; fk_file h[6], v; ULONG g, k, n, perdu; FILE_BASIC_INFORMATION bi; FILE_END_OF_FILE_INFORMATION ei; FILE_DISPOSITION_INFORMATION di;
    static const struct { const char *n; ULONG opt; } c[6] = { { "\\o0", FILE_NO_INTERMEDIATE_BUFFERING }, { "\\o1", 0 }, { "\\o2", 0 }, { "\\o3", FILE_DELETE_ON_CLOSE }, { "\\d4", FILE_DIRECTORY_FILE }, { "\\d5", FILE_DIRECTORY_FILE | FILE_DELETE_ON_CLOSE } };
    for (k = 0; k < 6; k++) { CHK(nt_open(x, c[k].n, RW, FILE_CREATE, c[k].opt & ~FILE_DELETE_ON_CLOSE, 0, &h[k])); memset(b, 0x11 * (k + 1), sizeof b); if (k < 4) CHK(nt_write(&h[k], 0, b, sizeof b, !k)); nt_close(&h[k]); }
    CHK(verrou(x));
    for (k = 1; k < 6; k++) { CHK(nt_open(x, c[k].n, RW, FILE_OPEN, c[k].opt & ~FILE_DELETE_ON_CLOSE, 0, &h[k])); VEUT(verrou(x), STATUS_ACCESS_DENIED); nt_close(&h[k]); CHK(verrou(x)); }
    for (k = 0; k < 6; k++) { CHK(nt_open(x, c[k].n, RW, FILE_OPEN, c[k].opt, 0, &h[k])); VEUT(verrou(x), STATUS_ACCESS_DENIED); }
    memset(b, 0x77, sizeof b); CHK(nt_write(&h[1], 0, b, 9000, 0)); CHK(nt_write(&h[2], 65536, b, 9000, 0));     /* pas encore ecrits */
    CHK(nt_open(x, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &v)); CHK(nt_fsctl(&v, FSCTL_DISMOUNT_VOLUME, 0, 0, 0, 0, &g)); nt_close(&v);
    memcpy(copy, img, S2); memset(b, 0x99, sizeof b); n = x->writes; perdu = fk_lost;
    OUI(nt_write(&h[0], 0, b, 65536, 1)); OUI(!memcmp(copy, img, S2)); OUI(nt_write(&h[1], 0, b, 65536, 0)); OUI(nt_write(&h[1], 0, b, 4096, 1));
    for (k = 1; k < 3; k++) { OUI(h[k].fo->PrivateCacheMap); fk_projete(h[k].fo, 4096, b, 20480); }     /* page modifiee sans passer par le driver, comme un fichier projete */
    calme(); OUI(!memcmp(copy, img, S2)); OUI(fk_lost > perdu); nt_flush(&h[1]); OUI(!memcmp(copy, img, S2));
    memset(&bi, 0, sizeof bi); bi.LastWriteTime.QuadPart = 130000000000000000; bi.FileAttributes = FILE_ATTRIBUTE_HIDDEN; ei.EndOfFile.QuadPart = 1000000; di.DeleteFile = TRUE;
    OUI(nt_sinfo(&h[2], FileBasicInformation, &bi, sizeof bi, 0, FALSE)); OUI(nt_sinfo(&h[2], FileEndOfFileInformation, &ei, sizeof ei, 0, FALSE)); OUI(nt_sinfo(&h[4], FileDispositionInformation, &di, sizeof di, 0, FALSE));
    y = monte(S1); relit(y, 0, 51); demonte(y); memcpy(copy, img, S2);     /* le nouveau montage passe pendant que l'ancien a encore ses fichiers */
    for (k = 0; k < 6; k++) { nt_close(&h[k]); calme(); OUI(!memcmp(copy, img, S2)); } OUI(x->writes == n);
    y = monte(S1); relit(y, 0, 51); for (k = 0; k < 6; k++) { CHK(nt_open(y, c[k].n, RW, FILE_OPEN, 0, 0, &v)); if (k < 4) CHK(nt_read(&v, 0, b, sizeof b, 0, &g)); if (k < 4) OUI(g == sizeof b && b[60000] == 0x11 * (k + 1) && b[0] == (k == 1 ? 0x77 : 0x11 * (k + 1))); di.DeleteFile = TRUE; CHK(nt_sinfo(&v, FileDispositionInformation, &di, sizeof di, 0, FALSE)); nt_close(&v); } demonte(y);
    out("fichiers et dossiers ouverts : verrou refuse, et rien d'ecrit apres un demontage force\n");
}
void start(void)
{
    char *a = GetCommandLineA(); fk_disk *x; fk_file f; ULONG i, g; fatx_zone *z = zo; uint64_t from; SHRINK_VOLUME_INFORMATION q = { 0 }; fatx_vol v; fatx_report r;
    if (*a == '"') { a++; while (*a && *a != '"') a++; if (*a) a++; } while (*a && *a != ' ') a++; sector = strtoul(a, &a, 10); spc = strtoul(a, &a, 10); while (*a == ' ') a++; be = *a == 'X'; cs = spc * 512;
    img = VirtualAlloc(0, S2, 0x3000, 4); copy = VirtualAlloc(0, S2, 0x3000, 4); fk_init(); fk_new_disk(&raw, VirtualAlloc(0, S2 + BASE, 0x3000, 4), S2 + BASE, sector);
    for (i = 0; i < 4; i++) { z[i].off = zone[i]; z[i].len = z[i].real = 65536; } OUI(!fatx_format_around(&io, S1, sector, cs / sector, be, 0x4321, z, 4)); fichiers(); fxr_zones = z; fxr_zone_count = 4;
    ext.NumberOfDiskExtents = 1; ext.Extents[0].DiskNumber = 7; ext.Extents[0].StartingOffset.QuadPart = BASE; fk_raw = &raw; fk_parts = &ext; fk_fve = TRUE; spc = cs / sector;

    /* BitLocker n'a pas fini : Windows ne voit pas NTFS. Fini : agrandir est possible, reduire est refuse */
    disque(S1, 2); x = monte(S1); fk_disk_by_path = x; for (i = 0; i < 40; i++) CHK(ecrit(x, i)); OUI(!ntfs(x)); disque(S1, 4); OUI(ntfs(x)); vu(x, 1, 0); vu(x, 0, 0);
    CHK(nt_open(x, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); q.ShrinkRequestType = ShrinkPrepare; q.NewNumberOfSectors = (60 << 20) / sector; vds(1); VEUT(nt_fsctl(&f, FSCTL_SHRINK_VOLUME, &q, sizeof q, 0, 0, &g), STATUS_NOT_SUPPORTED); vds(0); nt_close(&f);

    /* Windows agrandit la partition, puis demande au driver de suivre : seul le noyau voit la partition entiere */
    /* vds.exe n'active pas son privilege ; un autre programme, ou un utilisateur ordinaire, ne passe pas */
    x->size = S2; fk_noprivilege = fk_noadmin = TRUE; VEUT(agrandit(x), STATUS_ACCESS_DENIED); fk_noadmin = FALSE;
    { LONGLONG n = S2 / sector; CHK(nt_open(x, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); fk_user = TRUE; VEUT(nt_fsctl(&f, FSCTL_EXTEND_VOLUME, &n, sizeof n, 0, 0, &g), STATUS_ACCESS_DENIED); VEUT(nt_fsctl(&f, FSCTL_SHRINK_VOLUME, &q, sizeof q, 0, 0, &g), STATUS_ACCESS_DENIED); fk_user = FALSE; nt_close(&f); }
    CHK(agrandit(x)); fk_noprivilege = FALSE; vu(x, 1, S2); vu(x, 0, 0); for (; i < 50; i++) CHK(ecrit(x, i)); relit(x, 0, 50); calme(); vide(); disque(S1, 4); OUI(!fatx_sealed(brut, 0, clair, 0, S1, S2, page)); demonte(x); vide(); out("demande de Windows : bonne\n");

    /* arret avant que BitLocker chiffre : lecture seule, fichiers lisibles, rien d'ecrit ; la partition reprend sa taille : comme avant */
    disque(S1, 4); memcpy(copy, img, S2); x = monte(S2); relit(x, 0, 50); VEUT(ecrit(x, 60), STATUS_MEDIA_WRITE_PROTECTED); OUI(!ntfs(x)); vu(x, 2, S2); demonte(x);
    /* ou apres en avoir chiffre une partie : BitLocker est suspendu, ou se croit fini, mais ne connait pas toute la taille */
    { static const struct { ULONGLONG c; int e; ULONGLONG k; } cas[] = { { S1 + (S2 - S1) / 2, 5, S1 + (S2 - S1) / 2 }, { S1 + (S2 - S1) / 2, 4, S1 + (S2 - S1) / 2 }, { S2, 5, S2 }, { S2, 4, S2 - 4096 } }; int k;
      for (k = 0; k < 4; k++) { disque2(cas[k].c, cas[k].e, cas[k].k); x = monte(S2); relit(x, 0, 50); VEUT(ecrit(x, 60), STATUS_MEDIA_WRITE_PROTECTED); OUI(!ntfs(x)); vu(x, 2, S2); demonte(x); OUI(!memcmp(copy, img, S2)); } }
    disque(S1, 4); demonte(monte(S2)); OUI(!memcmp(copy, img, S2)); OUI(!fxr_origin(&io, sector, S2, &from) && from == S1);
    x = monte(S1); relit(x, 0, 50); CHK(ecrit(x, 50)); demonte(x); vide(); ouverts(); vide(); out("jamais chiffre : volume intact, puis comme avant\n");

    /* chiffre : le disque et le volume different aux trois places ; une seule en clair suffit a refuser */
    disque(S2, 4); OUI(fatx_sealed(brut, 0, clair, 0, S1, S2, page)); { uint64_t at[3]; int k; OUI(fatx_sealed_at(S1, S2, at)); for (k = 0; k < 3; k++) { disque(S2, 4); memcpy(raw.data + BASE + at[k], img + at[k], 4096); OUI(!fatx_sealed(brut, 0, clair, 0, S1, S2, page)); } }
    OUI(!fxr_prepare(&io, sector, S1, S2) && !fxr_slide(&io, sector, S2) && !fxr_finish(&io, sector, S2)); disque(S2, 4); x = monte(S2); relit(x, 0, 51); for (i = 51; i < 330 && !ecrit(x, i); i++) ; OUI(i > 150); relit(x, 0, i); demonte(x);
    disque(S2, 4); x = monte(S2); relit(x, 0, i); OUI(ntfs(x)); demonte(x); memset(&r, 0, sizeof r); OUI(!fatx_mount(&v, &io, S2, sector, 1) && !v.moved && fatx_check(&v, 0, &r) >= 0 && !r.severe); OUI(fatx_zones_reserved(clair, 0, &v.g, be, z, 4, page)); fatx_unmount(&v); out("agrandi et rempli : %u fichiers relus\n", i);
    /* la place ajoutee n'est en fait pas chiffree : lecture seule */
    { disque2(S2, 4, S1 + (S2 - S1) / 2); memcpy(copy, img, S2); x = monte(S2); relit(x, 0, i); OUI(!ntfs(x)); VEUT(ecrit(x, 400), STATUS_MEDIA_WRITE_PROTECTED); demonte(x); OUI(!memcmp(copy, img, S2)); }
    disque(S1, 4); memcpy(copy, img, S2); x = monte(S2); relit(x, 0, i); CHK(nt_open(x, nom(0), FILE_GENERIC_READ, FILE_OPEN, 0, 0, &f)); nt_close(&f); VEUT(nt_open(x, "\\non", RW, FILE_CREATE, 0, 0, &f), STATUS_MEDIA_WRITE_PROTECTED); demonte(x); OUI(!memcmp(copy, img, S2));
    if (fk_locked_resources()) die("ressources prises"); out("AGRANDIR OK\n"); ExitProcess(0);
}
