/* Les fichiers FVE2 de BitLocker sur un volume FATX, avec le faux noyau.
   Noms trop longs pour FATX, acces reserve au noyau, zones deplacees dans ces fichiers, premier secteur masque.
   Usage : bitlocker secteur clusters_en_secteurs X|F */
#include "fakent.h"
#include <string.h>
#include "../../core/fatx.h"
__declspec(dllimport) unsigned long strtoul(const char *, char **, int); __declspec(dllimport) char *__stdcall GetCommandLineA(void);
__declspec(dllimport) void *__stdcall VirtualAlloc(void *, SIZE_T, ULONG, ULONG); __declspec(dllimport) __declspec(noreturn) void __stdcall ExitProcess(ULONG);
#define CHK(x) do { NTSTATUS s_ = (x); if (s_) die("bitlocker.c:%d : %s : %08x", __LINE__, #x, s_); } while (0)
#define VEUT(x, v) do { NTSTATUS s_ = (x); if (s_ != (NTSTATUS)(v)) die("bitlocker.c:%d : %s : %08x au lieu de %08x", __LINE__, #x, s_, (NTSTATUS)(v)); } while (0)
#define OUI(x) do { if (!(x)) die("bitlocker.c:%d : %s", __LINE__, #x); } while (0)
#define RW (FILE_GENERIC_READ | FILE_GENERIC_WRITE | DELETE)
#define SVI "\\System Volume Information"
enum { SIZE = 64 << 20, BASE = 1 << 20 };
static UCHAR *img, *copy; static fk_disk d[80], raw; static int nd; static ULONG sector, spc; static int be; static fatx_vol v; static VOLUME_DISK_EXTENTS ext;
static int rd(void *c, uint64_t o, void *p, size_t n) { memcpy(p, img + o, n); return 0; }
static int wr(void *c, uint64_t o, const void *p, size_t n) { memcpy(img + o, p, n); return 0; }
static int fl(void *c) { return 0; }
static void *al(void *c, size_t n) { return fk_alloc(n); }
static void re(void *c, void *p) { fk_free(p); }
static const fatx_io io = { 0, rd, wr, fl, al, re, 0 };
static const struct { const char *n; ULONG len; } NOMS[] = {
    { "FVE2.{e40ad34d-dae9-4bc7-95bd-b16218c10f72}.1", 65536 }, { "FVE2.{e40ad34d-dae9-4bc7-95bd-b16218c10f72}.2", 65536 }, { "FVE2.{e40ad34d-dae9-4bc7-95bd-b16218c10f72}.3", 65536 },
    { "FVE2.{24e6f0ae-6a00-4f73-984b-75ce9942852d}", 8192 }, { "FVE2.{da392a22-cae0-4f0f-9a30-b8830385d046}", 65536 }, { "FVE2.{aff97bac-a69b-45da-aba1-2cfbce434750}.1", 512 }, { "FVE2.{aff97bac-a69b-45da-aba1-2cfbce434750}.2", 512 },
    { "FVE2.{c9ca54a3-6983-46b7-8684-a7e5e23499e3}.6", 4096 } };
#define N (sizeof NOMS / sizeof *NOMS)
static const char *chemin(const char *n) { static char p[4][100]; static int k; k = (k + 1) % 4; strcpy(p[k], SVI "\\"); strcpy(p[k] + strlen(p[k]), n); return p[k]; }
static void court(const char *n, char *o) { for (; *n; n++) if (*n != '{' && *n != '}' && *n != '-') *o++ = *n; *o = 0; }
static fk_disk *monte(void) { fk_disk *x = &d[nd++]; fk_new_disk(x, img, SIZE, sector); CHK(fk_mount(x)); return x; }
static void calme(void) { ULONG i; fk_timers(); fk_pump(); for (i = 0; i < 400 && fk_lazy_write(i); i++) ; fk_timers(); fk_pump(); }
static void demonte(fk_disk *x) { fk_file f; ULONG g; calme(); CHK(nt_open(x, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); CHK(nt_fsctl(&f, FSCTL_LOCK_VOLUME, 0, 0, 0, 0, &g)); CHK(nt_fsctl(&f, FSCTL_DISMOUNT_VOLUME, 0, 0, 0, 0, &g)); nt_close(&f); calme(); }
/* comme fatxctl : sans verrou, une poignee par operation */
static int vrd(void *c, uint64_t o, void *p, size_t n) { ULONG g; return nt_read(c, o, p, (ULONG)n, 1, &g) ? -1 : 0; }
static int vwr(void *c, uint64_t o, const void *p, size_t n) { return nt_write(c, o, p, (ULONG)n, 1) ? -1 : 0; }
static void masque(fk_disk *x, int on) { fk_file f; fatx_io h = io; int e; CHK(nt_open(x, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); h.ctx = &f; h.read = vrd; h.write = vwr; e = on ? fatx_mask(&h, SIZE, sector) : fatx_unmask(&h, sector); if (e != !on) die("masque %d : %d", on, e); nt_close(&f); }
static NTSTATUS cree(fk_disk *x) { fk_file f; NTSTATUS s = nt_open(x, "\\ecrit", RW, FILE_OPEN_IF, 0, 0, &f); if (!s) { s = nt_write(&f, 0, "abc", 3, 0); nt_close(&f); } return s; }
/* le nom tel que le volume le montre */
static int montre(fk_disk *x, const char *n)
{
    static __declspec(align(8)) UCHAR b[8000]; fk_file f; ULONG g, k, first = 1, seen = 0; NTSTATUS s; CHK(nt_open(x, SVI, FILE_LIST_DIRECTORY, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &f));
    for (;; first = 0) { PFILE_ID_BOTH_DIR_INFORMATION e = (PVOID)b; s = nt_dir(&f, 0, !!first, b, sizeof b, &g); if (s == STATUS_NO_MORE_FILES || s == STATUS_NO_SUCH_FILE) break; CHK(s);
        for (;;) { for (k = 0; k < e->FileNameLength / 2 && e->FileName[k] == (UCHAR)n[k]; k++) ; if (k == e->FileNameLength / 2 && !n[k]) seen++; if (!e->NextEntryOffset) break; e = (PVOID)((PUCHAR)e + e->NextEntryOffset); } }
    nt_close(&f); return seen;
}
static ULONGLONG place(fk_disk *x, const char *n)        /* premier octet du fichier sur le volume ; il doit etre d'un seul tenant */
{ struct { RETRIEVAL_POINTERS_BUFFER b; LONGLONG more[20]; } r; STARTING_VCN_INPUT_BUFFER s = { 0 }; fk_file f; ULONG g; CHK(nt_open(x, chemin(n), RW, FILE_OPEN, 0, 0, &f)); CHK(nt_fsctl(&f, FSCTL_GET_RETRIEVAL_POINTERS, &s, sizeof s, &r, sizeof r, &g)); nt_close(&f); OUI(r.b.ExtentCount == 1); return v.g.data_off + r.b.Extents[0].Lcn.QuadPart * v.g.cluster_size; }
static ULONG libre(fk_disk *x, ULONG n)
{ static struct { VOLUME_BITMAP_BUFFER b; UCHAR more[40000]; } bm; STARTING_LCN_INPUT_BUFFER l = { 0 }; fk_file f; ULONG g, i, run = 0; CHK(nt_open(x, "", FILE_READ_DATA, FILE_OPEN, 0, 0, &f)); CHK(nt_fsctl(&f, FSCTL_GET_VOLUME_BITMAP, &l, sizeof l, &bm, sizeof bm, &g)); nt_close(&f);
  for (i = (ULONG)bm.b.BitmapSize.QuadPart; i-- && run < n; ) run = bm.b.Buffer[i / 8] >> (i & 7) & 1 ? 0 : run + 1; return i + 1; }
static NTSTATUS bouge(fk_disk *x, const char *n, ULONG to, int user)
{ fk_file f, h; MOVE_FILE_DATA m; ULONG g; NTSTATUS s; CHK(nt_open(x, n, RW, FILE_OPEN, 0, 0, &f)); CHK(nt_open(x, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &h)); memset(&m, 0, sizeof m); m.FileHandle = f.fo; m.StartingLcn.QuadPart = to; m.ClusterCount = 65536 / v.g.cluster_size; fk_user = (BOOLEAN)user; s = nt_fsctl(&h, FSCTL_MOVE_FILE, &m, sizeof m, 0, 0, &g); fk_user = FALSE; nt_close(&h); nt_close(&f); return s; }
/* ce que le disque montre sous BitLocker : les places des zones */
static void fve(const ULONGLONG *z, ULONG debut)
{
    static const UCHAR id[16] = { 0x3B, 0xD6, 0x67, 0x49, 0x29, 0x2E, 0xD8, 0x4A, 0x83, 0x99, 0xF6, 0xA3, 0x39, 0xE3, 0xD0, 0x01 }; UCHAR *p = raw.data + BASE; int i;
    memset(raw.data, 0xA5, (size_t)raw.size); memcpy(p + 3, "-FVE-FS-", 8); memcpy(p + 160, id, 16); memcpy(p + 176, z, 24);
    for (i = 0; i < 3; i++) { memset(p + z[i], 0, 4096); memcpy(p + z[i], "-FVE-FS-", 8); *(ULONG *)(p + z[i] + 28) = debut / sector; memcpy(p + z[i] + 32, z, 32); }
}
/* la carte donnee a BitLocker : tous les clusters jusqu'au dernier, autant que Windows en annonce, occupes des que la table les dit occupes */
static void carte(void)
{
    static struct { VOLUME_BITMAP_BUFFER b; UCHAR more[40000]; } bm; static const ULONG moins[] = { 0, 1, 3, 7, 8, 13, 31 }; ULONG t, plein, cas = 0; static UCHAR b[65536]; fatx_geom ge;
    for (t = 0; t < sizeof moins / sizeof *moins; t++) for (plein = 0; plein < 2; plein++) {
        fk_disk *x = &d[nd++]; const ULONG size = SIZE - moins[t] * sector; fk_file f; FILE_FS_SIZE_INFORMATION fs; RETRIEVAL_POINTER_BASE rb; STARTING_LCN_INPUT_BUFFER l = { 0 }; ULONG g, c, bad = 0; fatx_node n; NTSTATUS s; LONGLONG o;
        memset(img, 0, SIZE); OUI(!fatx_format(&io, size, sector, spc, be, 0x77) && !fatx_geometry(size, sector, spc, &ge));
        for (c = ge.clusters - 9; c < ge.clusters - 4; c++) { UCHAR *p = img + 4096 + c * ge.entry_size; memset(p, 0xFF, ge.entry_size); p[be ? ge.entry_size - 1 : 0] = 0xF7; }        /* comme les zones reservees au formatage */
        fk_new_disk(x, img, size, sector); CHK(fk_mount(x)); CHK(nt_open(x, "\\plein", RW, FILE_CREATE, 0, 0, &f));
        if (plein) { for (o = 0; !(s = nt_write(&f, o, b, sizeof b, 0)); o += sizeof b) ; VEUT(s, STATUS_DISK_FULL); for (; !(s = nt_write(&f, o, b, ge.cluster_size, 0)); o += ge.cluster_size) ; VEUT(s, STATUS_DISK_FULL); } else CHK(nt_write(&f, 0, b, sizeof b, 0));
        nt_close(&f); calme();
        CHK(nt_open(x, "", FILE_READ_DATA, FILE_OPEN, 0, 0, &f)); CHK(nt_fsctl(&f, FSCTL_GET_VOLUME_BITMAP, &l, sizeof l, &bm, sizeof bm, &g)); CHK(nt_fsctl(&f, FSCTL_GET_RETRIEVAL_POINTER_BASE, 0, 0, &rb, sizeof rb, &g)); CHK(nt_qvol(&f, FileFsSizeInformation, &fs, sizeof fs, 0)); nt_close(&f);
        if (bm.b.BitmapSize.QuadPart != ge.clusters || fs.TotalAllocationUnits.QuadPart != ge.clusters || rb.FileAreaOffset.QuadPart * sector != ge.data_off) die("carte : %u clusters, %u annonces, %u attendus", (ULONG)bm.b.BitmapSize.QuadPart, (ULONG)fs.TotalAllocationUnits.QuadPart, ge.clusters);
        if (size - ge.data_off - (ULONGLONG)ge.clusters * ge.cluster_size >= ge.cluster_size) die("un cluster entier oublie");
        for (c = 1; c <= ge.clusters; c++) { const UCHAR *p = img + 4096 + c * ge.entry_size; ULONG k, pris = 0; for (k = 0; k < ge.entry_size; k++) pris |= p[k]; if (!pris != !(bm.b.Buffer[(c - 1) / 8] >> ((c - 1) & 7) & 1)) die("carte : cluster %u sur %u, table %x", c, ge.clusters, pris); if (pris && c >= ge.clusters - 9 && c < ge.clusters - 4) bad++; if (plein && !pris) die("volume plein : cluster %u sur %u libre", c, ge.clusters); }
        OUI(bad == 5); demonte(x); OUI(!fatx_mount(&v, &io, size, sector, 0) && !fatx_lookup(&v, "fatxfsd.jnl", &n) && n.first && (bm.b.Buffer[(n.first - 1) / 8] >> ((n.first - 1) & 7) & 1)); fatx_unmount(&v); cas++;
    }
    out("carte du volume : %u cas, %u clusters, %u octets par entree ; jusqu'au dernier cluster, zones reservees et journal occupes\n", cas, ge.clusters, ge.entry_size);
}
/* toute place que la carte dit libre, meme juste apres des suppressions, est acceptee par FSCTL_MOVE_FILE ; prise ou apres la fin : refus. Sinon BitLocker recommence sans fin */
static void libres(void)
{
    static struct { VOLUME_BITMAP_BUFFER b; UCHAR more[40000]; } bm; static UCHAR b[65536]; fk_disk *x = &d[nd++]; fk_file f, h, m; STARTING_LCN_INPUT_BUFFER l = { 0 }; MOVE_FILE_DATA mv; ULONG i, j, g, tour, n, at, bons = 0, pris = 0; char nom[] = "\\a00";
    memset(img, 0, SIZE); OUI(!fatx_format(&io, SIZE, sector, spc, be, 0x78)); fk_new_disk(x, img, SIZE, sector); CHK(fk_mount(x)); CHK(nt_open(x, "\\bouge", RW, FILE_CREATE, 0, 0, &m)); CHK(nt_write(&m, 0, b, 512, 0)); CHK(nt_flush(&m));
    CHK(nt_open(x, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &h)); memset(&mv, 0, sizeof mv); mv.FileHandle = m.fo; mv.ClusterCount = 1;
    for (tour = 0; tour < 12; tour++) {
        for (i = 0; i < 90; i++) { nom[2] = (char)('0' + i / 10); nom[3] = (char)('0' + i % 10); CHK(nt_open(x, nom, RW, FILE_OPEN_IF, 0, 0, &f)); CHK(nt_write(&f, 0, b, sizeof b, 0)); for (j = 1; j < 8; j++) CHK(nt_write(&f, j * 65536ull, b, sizeof b, 0)); nt_close(&f); }
        if (tour & 1) calme();
        for (i = tour % 3; i < 90; i += 2) { nom[2] = (char)('0' + i / 10); nom[3] = (char)('0' + i % 10); CHK(nt_open(x, nom, RW, FILE_OPEN, 0, 0, &f)); CHK(nt_sinfo(&f, FileDispositionInformation, &(FILE_DISPOSITION_INFORMATION){ TRUE }, sizeof(FILE_DISPOSITION_INFORMATION), 0, 0)); nt_close(&f); if (i % 8 == 0 && tour & 2) { fk_timers(); fk_pump(); } }
        for (j = 0; j < 60; j++) { CHK(nt_fsctl(&h, FSCTL_GET_VOLUME_BITMAP, &l, sizeof l, &bm, sizeof bm, &g)); n = (ULONG)bm.b.BitmapSize.QuadPart; at = (ULONG)((j * 7919ull + tour * 104729ull) * 31 % n); for (i = 0; i < n && bm.b.Buffer[at / 8] >> (at & 7) & 1; i++) at = (at + 1) % n; OUI(i < n);
            mv.StartingLcn.QuadPart = at; { NTSTATUS s = nt_fsctl(&h, FSCTL_MOVE_FILE, &mv, sizeof mv, 0, 0, &g); if (s) die("place %u sur %u dite libre, deplacement %08x, tour %u", at, n, s, tour); } bons++;
            for (i = 0; !(bm.b.Buffer[at / 8] >> (at & 7) & 1); ) { if (++i > n) die("carte vide"); at = (at + 1) % n; } mv.StartingLcn.QuadPart = at; if (at != (ULONG)0) { NTSTATUS s = nt_fsctl(&h, FSCTL_MOVE_FILE, &mv, sizeof mv, 0, 0, &g); if (s != STATUS_INVALID_PARAMETER) { if (s) die("place prise %u : %08x", at, s); } else pris++; } }
        mv.StartingLcn.QuadPart = n; VEUT(nt_fsctl(&h, FSCTL_MOVE_FILE, &mv, sizeof mv, 0, 0, &g), STATUS_INVALID_PARAMETER); calme();
    }
    nt_close(&m); nt_close(&h); demonte(x); out("places dites libres : %u deplacements acceptes, aucun refus ; places prises : %u refus\n", bons, pris);
}
void start(void)
{
    char *a = GetCommandLineA(), nom[60], name[60]; fk_disk *x; fk_file f, g; ULONG i, k, got; static UCHAR b[70000], r[70000]; ULONGLONG z[4], w[4], t; fatx_node n; fatx_report rep; fatx_zone zo[FATX_ZONES]; static UCHAR page[4096]; FILE_DISPOSITION_INFORMATION di = { TRUE };
    if (*a == '"') { a++; while (*a && *a != '"') a++; if (*a) a++; } while (*a && *a != ' ') a++; sector = strtoul(a, &a, 10); spc = strtoul(a, &a, 10); while (*a == ' ') a++; be = *a == 'X';
    img = VirtualAlloc(0, SIZE, 0x3000, 4); copy = VirtualAlloc(0, SIZE, 0x3000, 4); fk_init(); fk_new_disk(&raw, VirtualAlloc(0, SIZE + BASE, 0x3000, 4), SIZE + BASE, sector);
    OUI(!fatx_format(&io, SIZE, sector, spc, be, 0x4321) && !fatx_mount(&v, &io, SIZE, sector, 1)); fatx_unmount(&v); x = monte();

    /* BitLocker ecrit dans les places de ses fichiers des que le driver les lui donne : la table et le dossier doivent deja etre sur le disque */
    CHK(nt_open(x, SVI, FILE_LIST_DIRECTORY, FILE_CREATE, FILE_DIRECTORY_FILE, FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM, &f)); nt_close(&f); calme();
    { static const char nu[] = "FVE2.{09cf57b8-9e6c-43d4-ae1f-0408882a397d}.4"; MARK_HANDLE_INFO mh; FILE_END_OF_FILE_INFORMATION eof; struct { RETRIEVAL_POINTERS_BUFFER b; LONGLONG more[20]; } p; STARTING_VCN_INPUT_BUFFER s = { 0 }; int fait = 0;
      for (k = 0; k < 4; k++) {       /* taille donnee ou ecrite ; protege avant ou apres */
          CHK(nt_open(x, chemin(nu), RW, FILE_CREATE, 0, 0, &f)); memset(&mh, 0, sizeof mh); mh.HandleInfo = MARK_HANDLE_PROTECT_CLUSTERS; if (k & 1) CHK(nt_fsctl(&f, FSCTL_MARK_HANDLE, &mh, sizeof mh, 0, 0, &got));
          eof.EndOfFile.QuadPart = 65536; if (k < 2) CHK(nt_sinfo(&f, FileEndOfFileInformation, &eof, sizeof eof, 0, 0)); else CHK(nt_write(&f, 0, b, 65536, 0)); if (!(k & 1)) CHK(nt_fsctl(&f, FSCTL_MARK_HANDLE, &mh, sizeof mh, 0, 0, &got));
          CHK(nt_fsctl(&f, FSCTL_GET_RETRIEVAL_POINTERS, &s, sizeof s, &p, sizeof p, &got)); court(nu, nom); OUI(!fatx_mount(&v, &io, SIZE, sector, 1));
          if (fatx_lookup(&v, chemin(nom), &n)) out("cas %u : absent du disque\n", k), fait++; else if (n.size != 65536 || n.first != p.b.Extents[0].Lcn.QuadPart + 1) out("cas %u : sur le disque, taille %u, cluster %u au lieu de %u\n", k, n.size, n.first, (ULONG)p.b.Extents[0].Lcn.QuadPart + 1), fait++; else { memset(&rep, 0, sizeof rep); OUI(!fatx_check(&v, 0, &rep)); if (rep.severe) out("cas %u : %u problemes\n", k, rep.severe), fait++; }
          fatx_unmount(&v); VEUT(nt_fsctl(&f, FSCTL_MARK_HANDLE, &mh, sizeof mh, 0, 0, &got), STATUS_ACCESS_DENIED); CHK(nt_sinfo(&f, FileDispositionInformation, &di, sizeof di, 0, 0)); nt_close(&f); calme();
      } if (fait) die("%d emplacements pas encore sur le disque", fait); }

    /* noms : crees par le noyau, montres en entier, gardes en court, retrouves sans tenir compte de la casse */
    for (i = 0; i < N; i++) { memset(b, (int)('a' + i), sizeof b); CHK(nt_open(x, chemin(NOMS[i].n), RW, FILE_CREATE, 0, 0, &f)); CHK(nt_write(&f, 0, b, NOMS[i].len, 0)); CHK(nt_flush(&f)); nt_close(&f); OUI(montre(x, NOMS[i].n) == 1); }
    memcpy(name, "fve2.{E40AD34D-DAE9-4BC7-95BD-B16218C10F72}.2", 46); CHK(nt_open(x, chemin(name), RW, FILE_OPEN, 0, 0, &f)); CHK(nt_read(&f, 0, r, sizeof r, 0, &got)); OUI(got == 65536 && r[0] == 'b'); nt_close(&f);
    /* renommer, comme BitLocker avec ses fichiers TEMP{...} : le noyau y a droit */
    CHK(nt_open(x, chemin("TEMP{24e6f0ae-6a00-4f73-984b-75ce99428}"), RW, FILE_CREATE, 0, 0, &f)); CHK(nt_rename(x, &f, chemin("FVE2.{93de4bce-e958-48b6-9fac-602d0294e5ef}.2"), 0)); nt_close(&f); OUI(montre(x, "FVE2.{93de4bce-e958-48b6-9fac-602d0294e5ef}.2") == 1);
    CHK(nt_open(x, chemin("FVE2.{93de4bce-e958-48b6-9fac-602d0294e5ef}.2"), RW, FILE_OPEN, 0, 0, &f)); CHK(nt_sinfo(&f, FileDispositionInformation, &di, sizeof di, 0, 0)); nt_close(&f); OUI(!montre(x, "FVE2.{93de4bce-e958-48b6-9fac-602d0294e5ef}.2"));
    /* tout autre nom de plus de 42 caracteres, et la forme courte, restent refuses */
    { static const char *non[] = { "FVE2.{e40ad34d-dae9-4bc7-95bd-b16218c10f72}.12", "FVE2.{e40ad34d-dae9-4bc7-95bd-b16218c10f7g}.1", "FVE3.{e40ad34d-dae9-4bc7-95bd-b16218c10f72}", "FVE2.{e40ad34d-dae9-4bc7-95bd-b16218c10f72}.x", "FVE2.{e40ad34ddae9--4bc7-95bd-b16218c10f72}", "FVE2.e40ad34ddae94bc795bdb16218c10f72.1", "FVE2.e40ad34ddae94bc795bdb16218c10f72", "nom de quarante-trois caracteres exactement" };
      for (i = 0; i < sizeof non / sizeof *non; i++) VEUT(nt_open(x, chemin(non[i]), RW, FILE_CREATE, 0, 0, &f), STATUS_OBJECT_NAME_INVALID); }

    /* un programme : ni ouvrir, ni creer, ni effacer, ni renommer, ni deplacer */
    fk_user = TRUE;
    for (i = 0; i < N; i++) { for (k = 0; k < 6; k++) VEUT(nt_open(x, chemin(NOMS[i].n), k == 0 ? FILE_READ_ATTRIBUTES : k == 1 ? DELETE : RW, k, 0, 0, &f), STATUS_ACCESS_DENIED); OUI(montre(x, NOMS[i].n) == 1); }
    VEUT(nt_open(x, "\\FVE2.{e40ad34d-dae9-4bc7-95bd-b16218c10f72}", RW, FILE_CREATE, 0, 0, &f), STATUS_ACCESS_DENIED); CHK(nt_open(x, SVI, FILE_LIST_DIRECTORY, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &f)); fk_related = f.fo; VEUT(nt_open(x, NOMS[0].n, RW, FILE_OPEN, 0, 0, &g), STATUS_ACCESS_DENIED); fk_related = 0; nt_close(&f);
    CHK(nt_open(x, "\\a", RW, FILE_CREATE, 0, 0, &f)); CHK(nt_write(&f, 0, b, 65536, 0)); VEUT(nt_rename(x, &f, chemin(NOMS[0].n), 1), STATUS_ACCESS_DENIED); VEUT(nt_rename(x, &f, "\\FVE2.{00000000-dae9-4bc7-95bd-b16218c10f72}", 0), STATUS_ACCESS_DENIED); CHK(nt_rename(x, &f, "\\b", 0)); nt_close(&f); fk_user = FALSE;
    t = place(x, NOMS[0].n); VEUT(bouge(x, chemin(NOMS[0].n), libre(x, 300), 1), STATUS_ACCESS_DENIED); OUI(place(x, NOMS[0].n) == t); CHK(bouge(x, "\\b", libre(x, 300), 1)); CHK(bouge(x, chemin(NOMS[0].n), libre(x, 300), 0)); OUI(place(x, NOMS[0].n) != t);
    CHK(nt_open(x, chemin(NOMS[0].n), RW, FILE_OPEN, 0, 0, &f)); CHK(nt_read(&f, 0, r, sizeof r, 0, &got)); for (i = 0; i < 65536; i++) OUI(r[i] == 'a'); nt_close(&f);
    for (i = 0; i < 4; i++) z[i] = place(x, NOMS[i].n); demonte(x);
    /* sur le disque : la forme courte */
    OUI(!fatx_mount(&v, &io, SIZE, sector, 1)); for (i = 0; i < N; i++) { court(NOMS[i].n, nom); OUI(strlen(nom) <= 42); OUI(!fatx_lookup(&v, chemin(nom), &n) && n.size == NOMS[i].len); } memset(&rep, 0, sizeof rep); OUI(!fatx_check(&v, 0, &rep) && !rep.severe); fatx_unmount(&v); out("noms et acces : bons\n");

    /* sous BitLocker : zones dans ces fichiers, puis une zone ailleurs */
    ext.NumberOfDiskExtents = 1; ext.Extents[0].DiskNumber = 7; ext.Extents[0].StartingOffset.QuadPart = BASE; fk_raw = &raw; fk_parts = &ext; fk_fve = TRUE;
    for (k = 0; k < 6; k++) {
        memcpy(w, z, sizeof w); if (k && k < 5) w[k - 1] = SIZE - 1048576 * k - 65536; fve(w, 8192); memcpy(copy, img, SIZE);
        if (k == 5) { fk_raw = 0; }                      /* disque illisible : comme avant, lecture seule */
        x = monte(); VEUT(cree(x), k ? STATUS_MEDIA_WRITE_PROTECTED : 0); OUI(montre(x, NOMS[0].n) == 1); if (k == 0) { fk_user = TRUE; CHK(nt_open(x, SVI, FILE_READ_ATTRIBUTES | DELETE, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &f)); VEUT(nt_rename(x, &f, "\\ailleurs", 0), STATUS_ACCESS_DENIED); fk_user = FALSE; nt_close(&f); }
        demonte(x); if (k && memcmp(copy, img, SIZE)) die("cas %u : ecrit", k); fk_raw = &raw;
    }
    /* reparation : les zones des fichiers sont acceptees, rien n'y est change ; une zone ailleurs est reservee si elle est libre */
    fve(z, 8192); i = fatx_bitlocker_zones(rd, 0, SIZE, sector, page, zo); OUI(!i); { UCHAR *keep = img; img = raw.data + BASE; i = fatx_bitlocker_zones(rd, 0, SIZE, sector, page, zo); img = keep; } OUI(i == 4 && zo[3].real == 8192);
    memcpy(copy, img, SIZE); OUI(!fatx_mount(&v, &io, SIZE, sector, 0)); i = fatx_reserve(&v, zo, 4, 1); if (i) die("reserver : %d", i); memset(&rep, 0, sizeof rep); OUI(!fatx_check(&v, 1, &rep)); if (rep.severe) die("%u problemes", rep.severe); fatx_unmount(&v);
    for (i = 0; i < 4; i++) OUI(!memcmp(copy + z[i], img + z[i], NOMS[i].len)); x = monte(); for (i = 0; i < 4; i++) OUI(place(x, NOMS[i].n) == z[i]); CHK(cree(x)); demonte(x);
    /* un fichier ordinaire sur la meme chaine que celui de BitLocker : jamais recopie ailleurs */
    OUI(!fatx_mount(&v, &io, SIZE, sector, 0)); court(NOMS[4].n, nom); OUI(!fatx_create(&v, "/croise", 0, &n) && !fatx_write(&v, &n, 0, b, 65536, 0)); { fatx_node o; ULONG first = n.first; OUI(!fatx_lookup(&v, chemin(nom), &o)); t = v.g.data_off + (ULONGLONG)(o.first - 1) * v.g.cluster_size; fatx_unmount(&v); { UCHAR *e = img + n.dirent + 44; memcpy(e, img + o.dirent + 44, 4); } (void)first; }
    memcpy(copy, img, SIZE); OUI(!fatx_mount(&v, &io, SIZE, sector, 0)); OUI(!fatx_reserve(&v, zo, 4, 1)); memset(&rep, 0, sizeof rep); OUI(!fatx_check(&v, 1, &rep) && rep.severe); OUI(!memcmp(copy + t, img + t, 65536)); { fatx_node o; if (!fatx_lookup(&v, chemin(nom), &o)) OUI(v.g.data_off + (ULONGLONG)(o.first - 1) * v.g.cluster_size == t); } fatx_unmount(&v); out("zones dans les fichiers de BitLocker : bonnes\n");

    /* activation : le premier secteur imite NTFS, l'original est au bout de l'en-tete */
    fk_raw = 0; fk_parts = 0; fk_fve = FALSE; memcpy(img, copy, SIZE); x = monte(); CHK(nt_open(x, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); CHK(nt_read(&f, 0, page, 4096, 1, &got));
    nt_close(&f); masque(x, 1); memcpy(b, img, 4096); OUI(fatx_masked(b) == 3584); OUI(x->dev->Flags & DO_VERIFY_VOLUME);
    x->dev->Flags |= DO_VERIFY_VOLUME; CHK(cree(x)); demonte(x); OUI(fatx_masked(img));
    /* arret pendant l'activation : le montage suivant remet l'original */
    x = monte(); OUI(!memcmp(img, page, 4096)); CHK(cree(x)); OUI(montre(x, NOMS[0].n) == 1);
    masque(x, 1); CHK(cree(x)); OUI(montre(x, NOMS[0].n) == 1); masque(x, 0); OUI(!memcmp(img, page, 4096)); OUI(!(x->dev->Flags & DO_VERIFY_VOLUME)); x->dev->Flags |= DO_VERIFY_VOLUME; CHK(cree(x)); demonte(x); x = monte(); CHK(cree(x)); demonte(x);
    OUI(!fatx_mount(&v, &io, SIZE, sector, 1)); fatx_unmount(&v); b[3584] = 0; memcpy(img, b, 4096); { fk_disk *y = &d[nd++]; fk_new_disk(y, img, SIZE, sector); VEUT(fk_mount(y), STATUS_UNRECOGNIZED_VOLUME); }
    /* fichiers juste ecrits, pas encore sur le disque, quand le premier secteur change */
    { ULONG tour, j; for (tour = 0; tour < 4; tour++) { memset(img, 0, SIZE); OUI(!fatx_format(&io, SIZE, sector, spc, be, 0x4321)); x = monte();
        for (j = 0; j < 40; j++) { strcpy(nom, "\\f00"); nom[2] += (char)(j / 10); nom[3] += (char)(j % 10); memset(b, (int)(j + 1), sizeof b); CHK(nt_open(x, nom, RW, FILE_CREATE, 0, 0, &f)); for (k = 0; k < 1 + j % 7; k++) CHK(nt_write(&f, k * 65536ull, b, 65536 - (j * 37) % 500 * (k == j % 7), 0)); nt_close(&f); if (tour & 1) { fk_timers(); fk_pump(); fk_lazy_write(j % 5); } }
        CHK(nt_open(x, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); CHK(nt_read(&f, 0, page, 4096, 1, &got)); nt_close(&f); masque(x, 1); memcpy(b, img, 4096); OUI(fatx_masked(b) == 3584);
        if (tour & 2) CHK(bouge(x, "\\f03", libre(x, 300), 0)); else { CHK(nt_open(x, "\\f05", RW, FILE_OPEN, 0, 0, &f)); nt_close(&f); }
        masque(x, 0); demonte(x);
        OUI(!fatx_mount(&v, &io, SIZE, sector, 1)); for (j = 0; j < 40; j++) { uint32_t lu; ULONG t2 = (1 + j % 7) * 65536 - (j * 37) % 500, o; nom[0] = '/'; nom[2] = (char)('0' + j / 10); nom[3] = (char)('0' + j % 10); OUI(!fatx_lookup(&v, nom, &n)); if (n.size != t2) die("tour %u, fichier %u : taille %u", tour, j, n.size); for (o = 0; o < t2; o += 65536) { ULONG w2 = min(65536, t2 - o); OUI(!fatx_read(&v, &n, o, r, w2, &lu) && lu == w2); for (k = 0; k < w2; k++) if (r[k] != j + 1) die("tour %u, fichier %u, octet %u : %u", tour, j, o + k, r[k]); } } fatx_unmount(&v); } }
    out("fichiers pas encore ecrits : bons\n");
    carte(); libres();
    if (fk_locked_resources()) die("ressources prises"); out("premier secteur masque : bon\nBITLOCKER OK\n"); ExitProcess(0);
}
