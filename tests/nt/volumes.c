/* Chaine complete : disque, fatxvol, gestionnaire de montage, fatxfsd.
   Usage : volumes image secteur   (image d'un disque entier avec default.xbe sur chaque partition) */
#include "fakent.h"
#include "../../core/fatx_journal.h"
#include "../../driver/vol/fatxctl.h"
#include <mountdev.h>
__declspec(dllimport) HANDLE __stdcall CreateFileA(const char *, ULONG, ULONG, void *, ULONG, ULONG, HANDLE);
__declspec(dllimport) int __stdcall ReadFile(HANDLE, void *, ULONG, ULONG *, void *);
__declspec(dllimport) int __stdcall GetFileSizeEx(HANDLE, PLARGE_INTEGER);
__declspec(dllimport) char *__stdcall GetCommandLineA(void);
__declspec(dllimport) void __stdcall ExitProcess(unsigned);
__declspec(dllimport) void *__stdcall VirtualAlloc(void *, SIZE_T, ULONG, ULONG);
__declspec(dllimport) int __stdcall VirtualFree(void *, SIZE_T, ULONG);
extern unsigned long strtoul(const char *, char **, int);
NTSTATUS NTAPI VolDriverEntry(PDRIVER_OBJECT, PUNICODE_STRING);
static UCHAR b[70000];
#define CHK(e) do { NTSTATUS s_ = (e); if (!NT_SUCCESS(s_)) die("ligne %u : %s : %08x", __LINE__, #e, s_); } while (0)
#define REF(e) do { if (NT_SUCCESS(e)) die("ligne %u : %s accepte", __LINE__, #e); } while (0)
static ULONG letters(void) { ULONG k, n = 0; for (k = 0; k < 26; k++) if (fk_letters[k].name[0]) n++; return n; }
__declspec(dllimport) void __stdcall Sleep(unsigned long);
static void settle(void) { int k; for (k = 0; k < 4; k++) { fk_timers(); while (fk_lazy_write(k)) ; fk_pump(); } }
static ULONG crc(ULONG c, const UCHAR *p, ULONG n) { while (n--) { int k; c ^= *p++; for (k = 0; k < 8; k++) c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0); } return c; }
static fk_disk vol[26]; static ULONG nvol;
static ULONG content(fk_disk *v)
{ fk_file f; ULONG c = ~0u, got; ULONGLONG o = 0; NTSTATUS st; CHK(nt_open(v, "\\default.xbe", FILE_READ_DATA, FILE_OPEN, 0, 0, &f)); while ((st = nt_read(&f, o, b, 65536, FALSE, &got)) == 0 && got) { c = crc(c, b, got); o += got; } if (st && st != STATUS_END_OF_FILE) die("lecture %08x", st); nt_close(&f); return ~c; }
static void mountall(BOOLEAN say)
{
    ULONG k; nvol = 0;
    for (k = 0; k < 26; k++) if (fk_letters[k].name[0]) {
        fk_disk *v = &vol[nvol++]; PDEVICE_OBJECT d = fk_device(fk_letters[k].name); GET_LENGTH_INFORMATION l; ULONG c; if (!d) die("volume absent");
        fk_attach(v, d); CHK(fk_ioctl(d, IOCTL_DISK_GET_LENGTH_INFO, 0, 0, &l, sizeof l)); REF(fk_ioctl(d, 0x4D004, 0, 0, b, 100)); REF(fk_ioctl(d, IOCTL_STORAGE_MANAGE_DATA_SET_ATTRIBUTES, 0, 0, b, 100));
        if (!d->Vpb || !(d->Vpb->Flags & VPB_MOUNTED)) CHK(fk_mount(v)); c = content(v); if (say) out("%c: %S %llu octets, default.xbe %08x\n", 'A' + k, fk_letters[k].name, l.Length.QuadPart, c);
    }
}
/* dossier racine dont la chaine est coupee : monte en lecture seule et a reparer, rien n'est ecrit. Puis reparation par le volume
   verrouille et demonte, comme ufatx.dll. Puis racine illisible apres le montage. Le volume 0 reste a reparer : un evenement a chaque montage. */
static void racine(fk_disk *d, UCHAR *img)
{
    extern ULONG fk_logged; static const UCHAR bad[2][4] = { { 0, 0, 0, 0 }, { 0x55, 0x55, 0x55, 0x55 } }; ULONG k, i, s, got, was, size; PARTITION_INFORMATION q; GET_LENGTH_INFORMATION l; UCHAR *v, *t, *copy, keep[4]; fk_file f, h; NTSTATUS st;
    union { FILE_FS_ATTRIBUTE_INFORMATION a; UCHAR b[200]; } u;
    CHK(fk_ioctl(vol[1].dev, IOCTL_DISK_GET_PARTITION_INFO, 0, 0, &q, sizeof q)); CHK(fk_ioctl(vol[1].dev, IOCTL_DISK_GET_LENGTH_INFO, 0, 0, &l, sizeof l));
    v = img + q.StartingOffset.QuadPart; if (memcmp(v, "FATX", 4) || *(ULONG *)(v + 12) != 1) die("volume introuvable"); copy = VirtualAlloc(0, l.Length.QuadPart, 0x3000, 4);
    size = l.Length.QuadPart / (*(ULONG *)(v + 8) * 512) < 0xFFF0 ? 2 : 4; t = v + 4096 + size;
    for (k = 0; k < 2; k++) {
        fk_timers(); CHK(fk_removal(d, 0)); memcpy(copy, t, 4); memcpy(t, bad[k], size); memcpy(keep, copy, 4); memcpy(copy, v, l.Length.QuadPart); was = fk_logged;
        CHK(fk_removal(d, 1)); mountall(FALSE); if (fk_logged != was + 2) die("racine coupee : %u evenements", fk_logged - was);
        CHK(nt_open(&vol[1], "\\", FILE_READ_DATA | SYNCHRONIZE, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &f)); CHK(nt_qvol(&f, FileFsAttributeInformation, &u, sizeof u, &got)); if (u.a.FileSystemNameLength != 8 || memcmp(u.a.FileSystemName, L"FATX", 8)) die("nom du systeme de fichiers");
        if (!(u.a.FileSystemAttributes & FILE_READ_ONLY_VOLUME)) die("volume dit inscriptible"); for (i = 0; !(st = nt_dir(&f, 0, !i, b, 4096, &got)); i++) ; if (st != STATUS_NO_MORE_FILES || !i) die("lecture de la racine : %08x", st); nt_close(&f);
        CHK(nt_open(&vol[1], "", FILE_READ_DATA, FILE_OPEN, 0, 0, &f)); s = 0; CHK(nt_fsctl(&f, FSCTL_IS_VOLUME_DIRTY, 0, 0, &s, 4, &got)); if (got != 4 || s != 1) die("racine coupee : volume dit sain"); nt_close(&f);
        REF(nt_open(&vol[1], "\\neuf.txt", FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); CHK(nt_open(&vol[1], "\\default.xbe", FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); REF(nt_write(&f, 0, "x", 1, FALSE)); REF(nt_write(&f, 0, b, 4096, TRUE)); nt_close(&f); REF(nt_open(&vol[1], "\\default.xbe", DELETE, FILE_OPEN, FILE_DELETE_ON_CLOSE, 0, &f));
        if (!nt_open(&vol[1], "\\default.xbe", DELETE, FILE_OPEN, 0, 0, &f)) { FILE_DISPOSITION_INFORMATION x = { TRUE }; REF(nt_sinfo(&f, FileDispositionInformation, &x, sizeof x, 0, FALSE)); nt_close(&f); }
        settle(); if (memcmp(copy, v, l.Length.QuadPart)) die("volume a la racine coupee modifie");
        /* reparation */
        CHK(nt_open(&vol[1], "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); CHK(nt_fsctl(&f, FSCTL_LOCK_VOLUME, 0, 0, 0, 0, &got)); CHK(nt_fsctl(&f, FSCTL_DISMOUNT_VOLUME, 0, 0, 0, 0, &got));
        memcpy(b, v + 4096, 4096); memcpy(b + size, keep, size); CHK(nt_write(&f, 4096, b, 4096, TRUE)); nt_fsctl(&f, FSCTL_UNLOCK_VOLUME, 0, 0, 0, 0, &got); nt_close(&f); if (memcmp(t, keep, size)) die("reparation non ecrite");
        fk_timers(); CHK(fk_removal(d, 0)); was = fk_logged; CHK(fk_removal(d, 1)); mountall(FALSE); if (fk_logged != was + 1) die("volume repare : %u evenements", fk_logged - was);
        CHK(nt_open(&vol[1], "\\neuf.txt", FILE_WRITE_DATA | DELETE, FILE_CREATE, FILE_DELETE_ON_CLOSE, 0, &f)); CHK(nt_write(&f, 0, "neuf", 4, FALSE)); nt_close(&f); settle();
    }
    /* support illisible apres le montage : le nom du systeme de fichiers reste donne, et le volume est signale */
    fk_timers(); CHK(fk_removal(d, 0)); CHK(fk_removal(d, 1)); CHK(fk_mount(&vol[1])); was = fk_logged; CHK(nt_open(&vol[1], "\\", FILE_READ_DATA | SYNCHRONIZE, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &f)); d->fail_reads = TRUE;
    st = nt_dir(&f, 0, TRUE, b, 4096, &got); CHK(nt_open(&vol[1], "\\", FILE_READ_ATTRIBUTES | SYNCHRONIZE, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &h)); CHK(nt_qvol(&h, FileFsAttributeInformation, &u, sizeof u, &got)); if (memcmp(u.a.FileSystemName, L"FATX", 8)) die("nom perdu");
    nt_close(&h); nt_close(&f); d->fail_reads = FALSE; if (NT_SUCCESS(st) || fk_logged != was + 1) die("racine illisible : lecture %08x, %u evenements", st, fk_logged - was); mountall(FALSE); out("racine illisible apres le montage : lecture %08x, %u evenement, nom garde\n", st, fk_logged - was);
    out("racine coupee : lecture seule, signalee, rien d'ecrit, reparee\n");
}
/* ancien en-tete FATX sous un autre systeme (ici la table et la racine recouvertes, ou un RAID Linux) : pas de volume, et s'il
   existe deja, pas de montage ; aucun evenement, rien d'ecrit. */
static void autre(fk_disk *d, UCHAR *img)
{
    extern ULONG fk_logged; ULONG k, i, n = letters(), was = fk_logged, size; PARTITION_INFORMATION q; GET_LENGTH_INFORMATION l; UCHAR *v, *keep, *copy; NTSTATUS st;
    CHK(fk_ioctl(vol[1].dev, IOCTL_DISK_GET_PARTITION_INFO, 0, 0, &q, sizeof q)); CHK(fk_ioctl(vol[1].dev, IOCTL_DISK_GET_LENGTH_INFO, 0, 0, &l, sizeof l)); size = l.Length.QuadPart;
    v = img + q.StartingOffset.QuadPart; if (memcmp(v, "FATX", 4)) die("volume introuvable"); keep = VirtualAlloc(0, size, 0x3000, 4); copy = VirtualAlloc(0, size, 0x3000, 4); fk_timers(); CHK(fk_removal(d, 0)); memcpy(keep, v, size);
    for (k = 0; k < 4; k++) {
        if (k & 1) CHK(fk_removal(d, 1));           /* impair : le volume existe avant d'etre recouvert */
        if (k < 2) memcpy(v + 4096, "\xFC\x4E\x2B\xA9\x01\0\0", 8); else for (i = 4096; i < size && i < 8 << 20; i++) v[i] = (UCHAR)(i * 2654435761u >> 13);
        memcpy(copy, v, size); was = fk_logged;
        if (k & 1) { if (letters() != n) die("volumes"); st = fk_mount(&vol[1]); if (st != STATUS_UNRECOGNIZED_VOLUME) die("autre systeme, cas %u : montage %08x", k, st); if (fk_logged != was) die("autre systeme : %u evenements", fk_logged - was); CHK(fk_removal(d, 0)); }
        else { fk_removal(d, 2); fk_pump(); if (letters()) die("disque retire"); fk_arrival(d, L"\\??\\disque0"); fk_pump(); if (letters() != n - 1) die("autre systeme, cas %u : %u volumes", k, letters()); if (fk_logged != was || memcmp(copy, v, size)) die("autre systeme : %u evenements, ou ecriture", fk_logged - was); fk_removal(d, 2); fk_pump(); memcpy(v, keep, size); fk_arrival(d, L"\\??\\disque0"); fk_pump(); memcpy(copy, v, size); mountall(FALSE); fk_timers(); CHK(fk_removal(d, 0)); memcpy(copy, v, size); }
        if (memcmp(copy, v, size)) die("autre systeme, cas %u : ecriture", k); memcpy(v, keep, size);
    }
    CHK(fk_removal(d, 1)); if (letters() != n) die("volume non retrouve"); mountall(FALSE); out("ancien en-tete sous un autre systeme : ni volume, ni montage, ni evenement, rien d'ecrit\n");
}
/* volumes trouves par leur seule place : lire n'ecrit rien, meme pas le journal, une date ou une reprise en attente. La premiere
   ecriture fait ce que le montage a laisse, sans gener un fichier deja ouvert. */
static void sprintf_(char *p, ULONG k) { memcpy(p, "\\neuf00", 8); p[5] = (char)('0' + k / 10); p[6] = (char)('0' + k % 10); }
static uint64_t base_; static UCHAR *img_;
static int vrd(void *c, uint64_t o, void *p, size_t n) { memcpy(p, img_ + base_ + o, n); return 0; }
static int vwr(void *c, uint64_t o, const void *p, size_t n) { return 1; }
static int vfl(void *c) { return 0; }
static void *val(void *c, size_t n) { return fk_alloc(n); }
static void vre(void *c, void *p) { fk_free(p); }
static ULONG untouched(fk_disk *v) { fk_file f; ULONG s = 7, got; CHK(nt_open(v, "", FILE_READ_DATA, FILE_OPEN, 0, 0, &f)); CHK(nt_fsctl(&f, FSCTL_FATX_UNTOUCHED, 0, 0, &s, 4, &got)); nt_close(&f); if (got != 4) die("FSCTL_FATX_UNTOUCHED"); return s; }
static void intact(fk_disk *d, UCHAR *img, ULONG sector)
{
    ULONG k, n, i, got, size, was, freed = 0, bad = 0; PARTITION_INFORMATION q; GET_LENGTH_INFORMATION l; UCHAR *v, *copy, *keep; fk_file f, g, h; NTSTATUS st; static UCHAR a[70000], z[70000]; fatx_io io = { 0, vrd, vwr, vfl, val, vre, 0 }; static fatx_vol fv; fatx_report r; char name[40]; FILE_POSITION_INFORMATION pos = { 0 };
    CHK(fk_ioctl(vol[1].dev, IOCTL_DISK_GET_PARTITION_INFO, 0, 0, &q, sizeof q)); CHK(fk_ioctl(vol[1].dev, IOCTL_DISK_GET_LENGTH_INFO, 0, 0, &l, sizeof l)); size = l.Length.QuadPart; img_ = img; base_ = q.StartingOffset.QuadPart; v = img + base_;
    copy = VirtualAlloc(0, size, 0x3000, 4); keep = VirtualAlloc(0, size, 0x3000, 4);
    CHK(nt_open(&vol[1], "\\temoin", FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); for (i = 0; i < sizeof a; i++) a[i] = (UCHAR)(i * 2654435761u >> 9); CHK(nt_write(&f, 0, a, sizeof a, FALSE)); nt_close(&f); settle();
    if (fk_fixed || untouched(&vol[1])) die("volume ordinaire dit intact"); fk_timers(); CHK(fk_removal(d, 0)); CHK(fk_removal(d, 1)); mountall(FALSE); settle(); memcpy(keep, v, size);
    fk_fixed = TRUE;
    for (k = 0; k < 24; k++) {
        /* pair : arrache pendant des ecritures, le journal demande une reprise ; 1, 5, 9... : volume sans journal */
        if (k % 4 == 1) { memcpy(v, keep, size); io.ctx = 0; }
        fk_removal(d, 2); fk_pump(); settle();
        if (k % 4 == 1) { UCHAR *e = v; for (i = 0; i + 13 < size; i += 64) if (!memcmp(e + i, "\x0B", 1) && !memcmp(e + i + 2, "fatxfsd.jnl", 11)) e[i] = 0xE5; }      /* ses clusters restent perdus, comme sur une console */
        memcpy(copy, v, size); fk_arrival(d, L"\\??\\disque0"); fk_pump(); mountall(FALSE);
        CHK(nt_open(&vol[1], "\\temoin", FILE_READ_DATA, FILE_OPEN, 0, 0, &h)); CHK(nt_read(&h, 0, z, 30000, FALSE, &got)); CHK(nt_sinfo(&h, FilePositionInformation, &pos, sizeof pos, 0, FALSE));
        CHK(nt_open(&vol[1], "\\", FILE_READ_DATA | FILE_WRITE_DATA | SYNCHRONIZE, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &f)); for (i = 0; !(st = nt_dir(&f, 0, !i, b, 4096, &got)); i++) ; nt_close(&f);
        content(&vol[1]); settle(); CHK(nt_open(&vol[1], "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); CHK(nt_flush(&f)); nt_close(&f); settle();
        /* Windows cherche ainsi ses propres fichiers sur chaque volume qui arrive */
        if (nt_open(&vol[1], "\\System Volume Information\\MountPointManagerRemoteDatabase", 0x12019F, FILE_OPEN, FILE_NON_DIRECTORY_FILE, 0, &f) >= 0 || nt_open(&vol[1], "\\absent.dat", 0x12019F, FILE_OPEN, 0, 0, &f) >= 0) die("fichier absent ouvert");
        if (untouched(&vol[1]) != 1) die("cas %u : volume dit modifie", k); if (memcmp(copy, v, size)) { for (i = 0; copy[i] == v[i]; i++) ; die("cas %u : ecriture au montage ou en lecture, position %x", k, i); }
        /* premiere ecriture : creer, supprimer, renommer, allonger ou dater */
        sprintf_(name, k); st = 0;
        if (k % 3 == 0) CHK(nt_open(&vol[1], name, FILE_WRITE_DATA | DELETE, FILE_CREATE, 0, 0, &g));
        else if (k % 3 == 1) { FILE_BASIC_INFORMATION x; memset(&x, 0, sizeof x); x.FileAttributes = FILE_ATTRIBUTE_HIDDEN; CHK(nt_open(&vol[1], "\\default.xbe", FILE_WRITE_ATTRIBUTES, FILE_OPEN, 0, 0, &f)); if (untouched(&vol[1]) != 1) die("ouverture prise pour une ecriture");
            { FILE_BASIC_INFORMATION y; memset(&y, 0, sizeof y); y.LastAccessTime.QuadPart = y.ChangeTime.QuadPart = -1; CHK(nt_sinfo(&f, FileBasicInformation, &y, sizeof y, 0, FALSE)); if (untouched(&vol[1]) != 1) die("dates laissees prises pour une ecriture"); }
            CHK(nt_sinfo(&f, FileBasicInformation, &x, sizeof x, 0, FALSE)); nt_close(&f); CHK(nt_open(&vol[1], name, FILE_WRITE_DATA | DELETE, FILE_CREATE, 0, 0, &g)); }
        else { CHK(nt_open(&vol[1], "\\default.xbe", FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); nt_close(&f); CHK(nt_open(&vol[1], name, FILE_WRITE_DATA | DELETE, FILE_CREATE, 0, 0, &g)); }
        if (untouched(&vol[1])) die("cas %u : volume encore dit intact", k);
        for (i = 0; i < 6; i++) { CHK(nt_write(&g, i * 60000, a, 60000, FALSE)); if (i == k % 6) settle(); }
        CHK(nt_read(&h, 0, z, sizeof z, FALSE, &got)); if (got != sizeof a || memcmp(a, z, got)) die("cas %u : fichier ouvert change", k); nt_close(&h);
        if (k % 2) { nt_close(&g); if (k % 4 == 3) { FILE_DISPOSITION_INFORMATION x = { TRUE }; CHK(nt_open(&vol[1], name, DELETE, FILE_OPEN, 0, 0, &f)); CHK(nt_sinfo(&f, FileDispositionInformation, &x, sizeof x, 0, FALSE)); nt_close(&f); } settle(); }
        /* le volume est valide, et la reprise precedente n'a rien laisse */
        memset(&r, 0, sizeof r); if ((i = fatx_mount(&fv, &io, size, sector, 1)) || (i = fatx_check(&fv, 0, &r)) || r.severe) die("cas %u : volume %d, %u problemes graves", k, i, r.severe); fatx_unmount(&fv);
        if (k % 2) { if (r.lost_clusters > (k % 4 == 1 ? 8 : freed)) die("cas %u : %u clusters perdus, %u avant", k, r.lost_clusters, freed); freed = r.lost_clusters; } else { d->removed = TRUE; fk_removal(d, 2); fk_pump(); nt_close(&g); settle(); d->removed = FALSE; fk_arrival(d, L"\\??\\disque0"); fk_pump(); }
    }
    fk_fixed = FALSE; fk_removal(d, 2); fk_pump(); fk_arrival(d, L"\\??\\disque0"); fk_pump(); mountall(FALSE); out("volumes trouves par leur place : rien d'ecrit avant la premiere ecriture demandee\n");
    /* le disque refuse tout mais accepte encore d'etre vide : le vidage d'un fichier ne doit pas rendre un succes */
    for (k = 0; k < 13; k++) {
        ULONG j; sprintf_(name, 80 + k); CHK(nt_open(&vol[1], name, FILE_WRITE_DATA | DELETE, FILE_CREATE, 0, 0, &g)); for (j = 0; j < 5; j++) CHK(nt_write(&g, j * 60000, a, 60000, FALSE)); if (k % 2) CHK(nt_flush(&g));
        CHK(nt_write(&g, k < 6 ? 300000 : 60000, a + 5, 60000, FALSE)); if (k / 2 % 3 == 1) for (j = 0; j < 40; j++) fk_lazy_write(k * 40 + j);
        d->cut_mode = 3; d->cut = d->writes + 1; if (k / 2 % 3 == 2) for (j = 0; j < 40; j++) fk_lazy_write(k * 40 + j);
        st = nt_flush(&g); if (st >= 0 && k != 9) { out("vidage, disque qui refuse, cas %u : %08x\n", k, st); bad++; }
        /* cas 9 : tout etait deja sur le disque avant le refus, il ne restait rien a ecrire */
        if (k == 9 && (st < 0 || (st = nt_read(&g, 61440, z, 57344, TRUE, &got)) < 0 || got != 57344 || memcmp(z, a + 5 + 1440, got))) die("vidage sans rien a ecrire : %08x", st);
        d->cut_mode = 0; d->cut = 0; nt_close(&g); settle();
    }
    if (bad) die("vidage rendu reussi %u fois", bad);
    /* ecriture differee perdue, puis disque de nouveau bon : le vidage suivant le dit, une fois */
    for (k = 0; k < 4; k++) {
        ULONG j, lost = fk_lost; sprintf_(name, 95 + k); CHK(nt_open(&vol[1], name, FILE_WRITE_DATA | DELETE, FILE_CREATE, 0, 0, &g)); for (j = 0; j < 5; j++) CHK(nt_write(&g, j * 60000, a, 60000, FALSE)); CHK(nt_flush(&g));
        CHK(nt_write(&g, k % 2 ? 300000 : 60000, a + 5, 60000, FALSE)); d->cut_mode = 3; d->cut = d->writes + 1; for (j = 0; j < 40; j++) fk_lazy_write(k * 40 + j); d->cut_mode = 0; d->cut = 0;
        if (fk_lost == lost) die("aucune ecriture perdue"); if (nt_flush(&g) >= 0) die("ecriture perdue non signalee, cas %u", k); CHK(nt_flush(&g)); CHK(nt_write(&g, 60000, a, 60000, FALSE)); CHK(nt_flush(&g)); nt_close(&g); settle();
    }
    /* refuse a la fermeture, que CloseHandle ne dit pas, puis noms et table refuses : un message et un evenement 50, une fois jusqu'a ce que le disque accepte de nouveau */
    for (k = 0; k < 2; k++) {
        extern ULONG fk_lost50; extern WCHAR fk_lostname[]; ULONG was = fk_lost50, n;
        d->hotplug = (BOOLEAN)k; settle(); fk_removal(d, 2); fk_pump(); fk_arrival(d, L"\\??\\disque0"); fk_pump(); mountall(FALSE); if (fk_lost50 != was) die("ecriture dite perdue sans raison : %S", fk_lostname);
        CHK(nt_open(&vol[1], "\\refuse a la fermeture", FILE_WRITE_DATA | DELETE, FILE_OPEN_IF, 0, 0, &g)); CHK(nt_write(&g, 0, a, 60000, FALSE)); CHK(nt_flush(&g)); nt_close(&g); settle(); CHK(nt_open(&vol[1], "\\refuse a la fermeture", FILE_WRITE_DATA, FILE_OPEN, 0, 0, &g)); d->cut_mode = 3; d->cut = d->writes + 1; CHK(nt_write(&g, 5, a, 50000, FALSE)); nt_close(&g);
        if (k) { n = fk_lost50 - was; out("refuse a la fermeture : %u evenement, %S\n", n, fk_lostname); if (n != 1) die("refus a la fermeture non signale"); }
        CHK(nt_open(&vol[1], "\\refuse a la fermeture 2", FILE_WRITE_DATA | DELETE, FILE_OPEN_IF, 0, 0, &g)); nt_close(&g); was = fk_lost50; for (i = 0; i < 6; i++) fk_timers(); n = fk_lost50 - was + k; out("noms refuses : %u evenement, %S\n", n, fk_lostname); if (n < 1 || n > 2) die("noms refuses non signales");
        d->cut_mode = 0; d->cut = 0; settle(); was = fk_lost50; settle(); if (fk_lost50 != was) die("refus signale apres le retour du disque");
    }
    d->hotplug = FALSE; fk_removal(d, 2); fk_pump(); fk_arrival(d, L"\\??\\disque0"); fk_pump(); mountall(FALSE);
    /* simple copie, fichier ferme, et disque qui refuse toujours : vidage du volume, verrouillage, demontage force. Chaque fichier est dit une fois, et le vidage rend l'erreur sans rien jeter */
    for (k = 0; k < 3; k++) {
        extern ULONG fk_lostfiles; ULONG was, n = 0; fk_file w; settle(); CHK(nt_open(&vol[1], "\\toujours refuse", FILE_WRITE_DATA | DELETE, FILE_OPEN_IF, 0, 0, &g)); CHK(nt_write(&g, 0, a, 60000, FALSE)); CHK(nt_flush(&g)); nt_close(&g); settle();
        CHK(nt_open(&vol[1], "\\toujours refuse", FILE_WRITE_DATA, FILE_OPEN, 0, 0, &g)); CHK(nt_write(&g, 0, a + 9, 60000, FALSE)); nt_close(&g); d->cut_mode = 3; d->cut = d->writes + 1; was = fk_lostfiles;
        CHK(nt_open(&vol[1], "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &w)); if (k == 0) { st = nt_flush(&w); if (st >= 0) die("vidage du volume : succes, donnees refusees"); n = fk_lostfiles - was; d->cut_mode = 0; d->cut = 0; CHK(nt_flush(&w)); CHK(nt_open(&vol[1], "\\toujours refuse", FILE_READ_DATA, FILE_OPEN, 0, 0, &g)); CHK(nt_read(&g, 0, z, 60000, FALSE, &got)); nt_close(&g); if (memcmp(z, a + 9, 60000)) die("vidage du volume : donnees jetees"); nt_close(&w); out("vidage du volume refuse : %08x, %u fichier signale, donnees gardees\n", st, n); continue; }
        if (k == 1) { st = nt_fsctl(&w, FSCTL_LOCK_VOLUME, 0, 0, 0, 0, &got); out("verrouillage, disque qui refuse : %08x, %u fichier signale\n", st, fk_lostfiles - was); }
        st = nt_fsctl(&w, FSCTL_DISMOUNT_VOLUME, 0, 0, 0, 0, &got); n = fk_lostfiles - was; out("demontage %s, disque qui refuse : %08x, %u fichier signale\n", k == 1 ? "verrouille" : "force", st, n); if (n != 1) die("demontage : perte non signalee");
        d->cut_mode = 0; d->cut = 0; nt_close(&w); settle(); fk_removal(d, 2); fk_pump(); fk_arrival(d, L"\\??\\disque0"); fk_pump(); mountall(FALSE);
    }
    /* disque debranche sous un volume qui reste : chaque vidage et chaque ecriture le disent des la premiere erreur */
    CHK(nt_open(&vol[1], "\\parti", FILE_WRITE_DATA | DELETE, FILE_CREATE, 0, 0, &g)); CHK(nt_write(&g, 0, a, 60000, FALSE)); CHK(nt_flush(&g)); CHK(nt_open(&vol[1], "\\parti2", FILE_WRITE_DATA | DELETE, FILE_CREATE, 0, 0, &f)); CHK(nt_flush(&f)); settle(); CHK(nt_write(&g, 60000, a, 60000, FALSE));
    d->gone = TRUE; for (i = 0; i < 40; i++) fk_lazy_write(i); for (i = 0; i < 3; i++) { if (nt_flush(&g) >= 0 || nt_flush(&f) >= 0) die("disque parti : vidage reussi, tour %u", i); if (nt_write(&f, 0, a, 60000, FALSE) >= 0 || nt_write(&g, 0, a, 60000, FALSE) >= 0) die("disque parti : ecriture acceptee, tour %u", i); }
    d->gone = FALSE; CHK(nt_write(&f, 0, a, 60000, FALSE)); CHK(nt_flush(&f)); nt_close(&f); nt_close(&g); settle(); out("ecritures perdues et disque parti : signales\n");
    /* sous BitLocker : un volume dont la table n'evite pas les zones gardees est monte en lecture seule, et n'est pas dit abime */
    { static const UCHAR id[16] = { 0x3B, 0xD6, 0x67, 0x49, 0x29, 0x2E, 0xD8, 0x4A, 0x83, 0x99, 0xF6, 0xA3, 0x39, 0xE3, 0xD0, 0x01 }; ULONGLONG zone[4], at = size; ULONG len[4] = { 65536, 65536, 65536, 6 * 65536 }; fk_disk raw; UCHAR *p = VirtualAlloc(0, base_ + size, 0x3000, 4); fatx_geom g; fatx_zone z; extern ULONG fk_logged; ULONG s, bad2, c;
      fk_new_disk(&raw, p, base_ + size, sector); fk_raw = &raw; fk_removal(d, 2); fk_pump(); settle(); memcpy(p + base_ + 3, "-FVE-FS-", 8); memcpy(p + base_ + 160, id, 16); memcpy(v, keep, size); if (fatx_mount(&fv, &io, size, sector, 1)) die("BitLocker : prep"); g = fv.g; fatx_unmount(&fv);
      for (i = 0; i < 4; i++) {       /* des places libres */
          for (at = (at - 700000 - len[i]) / sector * sector; ; at -= 65536) { ULONG used = 0; if (at < g.data_off + 300000) die("BitLocker : pas de place"); for (c = (ULONG)((at - g.data_off) / g.cluster_size) + 1; c <= (at + len[i] - 1 - g.data_off) / g.cluster_size + 1; c++) for (s = 0; s < g.entry_size; s++) used |= v[4096 + c * g.entry_size + s]; if (!used) break; }
          zone[i] = at;
      }
      memcpy(p + base_ + 176, zone, 24);
      for (k = 0; k < 4; k++) {       /* l'evenement 55 est celui de l'autre volume, et celui-ci garde l'etat abime d'un essai precedent quand son journal est lu. 0 : places illisibles, 1 : zones non evitees, 2 : reservees, sauf la fin de la plus longue, 3 : reservees */
          if (k) for (i = 0; i < 3; i++) { memcpy(p + base_ + zone[i], "-FVE-FS-", 8); memcpy(p + base_ + zone[i] + 32, zone, 32); p[base_ + zone[i] + 28] = (UCHAR)(len[3] / sector); p[base_ + zone[i] + 29] = (UCHAR)(len[3] / sector >> 8); }
          fk_removal(d, 2); fk_pump(); settle(); memcpy(v, keep, size);
          if (k >= 2) for (i = 0; i < 4; i++) for (z.off = zone[i], z.len = k == 2 && i == 3 ? 65536 : len[i], c = (ULONG)((z.off - g.data_off) / g.cluster_size) + 1; c <= (z.off + z.len - 1 - g.data_off) / g.cluster_size + 1 && c <= g.clusters; c++) memcpy(v + 4096 + c * g.entry_size, "\xF7\xFF\xFF\xFF", g.entry_size);
          memcpy(copy, v, size); bad2 = fk_logged; fk_arrival(d, L"\\??\\disque0"); fk_pump(); mountall(FALSE); CHK(nt_open(&vol[1], "\\temoin", FILE_READ_DATA, FILE_OPEN, 0, 0, &h)); CHK(nt_read(&h, 0, a, 30000, FALSE, &got)); nt_close(&h);
          sprintf_(name, 99); st = nt_open(&vol[1], name, FILE_WRITE_DATA | DELETE, FILE_CREATE, 0, 0, &f); if (st >= 0) nt_close(&f); if (st != (k == 3 ? 0 : STATUS_MEDIA_WRITE_PROTECTED)) die("BitLocker, cas %u : %08x", k, st);
          CHK(nt_open(&vol[1], "", FILE_READ_DATA, FILE_OPEN, 0, 0, &f)); CHK(nt_fsctl(&f, FSCTL_IS_VOLUME_DIRTY, 0, 0, &s, 4, &got)); nt_close(&f); if (k < 3 && (s || fk_logged != bad2 + 1)) die("BitLocker, cas %u : volume dit abime, %u, %u evenements", k, s, fk_logged - bad2);
          if (k < 3 && memcmp(copy, v, size)) die("BitLocker, cas %u : ecriture", k);
          /* une reparation : verrouiller, demonter, ecrire, puis le volume sert de nouveau */
          for (i = 0; i < 2; i++) { CHK(nt_open(&vol[1], "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); if ((st = nt_fsctl(&f, FSCTL_LOCK_VOLUME, 0, 0, 0, 0, &got)) < 0) die("BitLocker, cas %u : verrou %08x", k, st); CHK(nt_fsctl(&f, FSCTL_DISMOUNT_VOLUME, 0, 0, 0, 0, &got));
              memcpy(a, v + 4096, 4096); if ((st = nt_write(&f, 4096, a, 4096, TRUE)) < 0) die("BitLocker, cas %u : ecriture directe %08x", k, st); nt_close(&f); mountall(FALSE); if ((st = nt_open(&vol[1], "\\temoin", FILE_READ_DATA, FILE_OPEN, 0, 0, &h)) < 0) die("BitLocker, cas %u : apres demontage %08x", k, st); nt_close(&h); }
      }
      /* disque illisible, ou volume en plusieurs morceaux : lecture seule seulement si BitLocker est possible */
      { static const struct { const char *nom; UCHAR raw, fve, parts, ro; NTSTATUS st; } cas[] = {
            { "disque illisible, sans le filtre", 0, 0, 0, 0, 0 }, { "disque illisible", 0, 1, 0, 1, 0 }, { "lecture du disque en erreur", 3, 1, 0, 1, 0 }, { "lecture du disque en erreur, sans le filtre", 3, 0, 0, 0, 0 },
            { "volume sans disque", 0, 1, 0, 0, STATUS_INVALID_DEVICE_REQUEST }, { "place refusee", 0, 1, 0, 1, STATUS_ACCESS_DENIED }, { "place refusee, sans le filtre", 0, 0, 0, 0, STATUS_ACCESS_DENIED },
            { "deux morceaux en clair, reste de BitLocker au second", 1, 1, 2, 0, 0 }, { "deux morceaux en clair, dans l'autre ordre", 1, 1, 3, 0, 0 }, { "deux morceaux sous BitLocker", 2, 1, 2, 1, 0 }, { "deux morceaux, disque illisible", 0, 1, 2, 1, 0 }, { "autre chiffrement", 4, 1, 0, 0, 0 }, { "autre chiffrement, deux morceaux", 4, 1, 2, 0, 0 } };
        union { VOLUME_DISK_EXTENTS x; UCHAR o[64]; } parts;
        for (k = 0; k < sizeof cas / sizeof *cas; k++) {
            fk_raw = 0; fk_fve = FALSE; fk_parts = 0; fk_parts_status = 0; raw.gone = FALSE; settle(); fk_removal(d, 2); fk_pump(); settle(); memcpy(v, keep, size); memset(p, 0, base_ + size); memcpy(copy, v, size);
            if (cas[k].raw == 1) { memcpy(p + base_, v, 4096); memcpy(p + base_ + 1048576 + 3, "-FVE-FS-", 8); } if (cas[k].raw == 2) { memcpy(p + base_ + 3, "-FVE-FS-", 8); memcpy(p + base_ + 160, id, 16); } if (cas[k].raw == 4) memset(p + base_, 0xA7, 8192);
            memset(&parts, 0, sizeof parts); parts.x.NumberOfDiskExtents = 2; for (i = 0; i < 2; i++) { parts.x.Extents[i].DiskNumber = 7; parts.x.Extents[i].StartingOffset.QuadPart = base_ + ((cas[k].parts == 3) != (i == 1) ? 1048576 : 0); }
            if (cas[k].raw) fk_raw = &raw; raw.gone = cas[k].raw == 3; fk_fve = cas[k].fve; if (cas[k].parts) fk_parts = &parts.x; fk_parts_status = cas[k].st;
            fk_arrival(d, L"\\??\\disque0"); fk_pump(); mountall(FALSE); CHK(nt_open(&vol[1], "\\temoin", FILE_READ_DATA, FILE_OPEN, 0, 0, &h)); CHK(nt_read(&h, 0, a, 30000, FALSE, &got)); nt_close(&h);
            sprintf_(name, 99); st = nt_open(&vol[1], name, FILE_WRITE_DATA | DELETE, FILE_CREATE, 0, 0, &f); if (st >= 0) nt_close(&f); if (st != (cas[k].ro ? STATUS_MEDIA_WRITE_PROTECTED : 0)) die("%s : %08x", cas[k].nom, st);
            CHK(nt_open(&vol[1], "", FILE_READ_DATA, FILE_OPEN, 0, 0, &f)); CHK(nt_fsctl(&f, FSCTL_IS_VOLUME_DIRTY, 0, 0, &s, 4, &got)); nt_close(&f); if (cas[k].ro && (s || memcmp(copy, v, size))) die("%s : dit abime %u, ou ecrit", cas[k].nom, s);
        } raw.gone = FALSE; fk_fve = FALSE; fk_parts = 0; fk_parts_status = 0; }
      fk_raw = 0; settle(); fk_removal(d, 2); fk_pump(); memcpy(v, keep, size); fk_arrival(d, L"\\??\\disque0"); fk_pump(); mountall(FALSE); out("sous BitLocker : lecture seule si les zones ne sont pas reservees\n"); }
}
/* partition d'une autre taille que le formatage : fichiers lisibles, rien d'ecrit, volume jamais dit abime */
static UCHAR *big_; static ULONGLONG blen_;
static int brd(void *c, uint64_t o, void *p, size_t n) { if (o + n > blen_) return 1; memcpy(p, big_ + o, n); return 0; }
static int bwr(void *c, uint64_t o, const void *p, size_t n) { if (o + n > blen_) return 1; memcpy(big_ + o, p, n); return 0; }
static fk_disk sd_[28]; static ULONG nsd_;
static fk_disk *vue(ULONGLONG size, ULONG sector) { fk_disk *d = &sd_[nsd_++]; NTSTATUS st; fk_new_disk(d, big_, size, sector); if ((st = fk_mount(d)) < 0) die("taille : montage %08x", st); return d; }
static void fini(fk_disk *d) { fk_file f; ULONG got; CHK(nt_open(d, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); CHK(nt_fsctl(&f, FSCTL_LOCK_VOLUME, 0, 0, 0, 0, &got)); CHK(nt_fsctl(&f, FSCTL_DISMOUNT_VOLUME, 0, 0, 0, 0, &got)); nt_close(&f); settle(); }
static void nomme(char *p, ULONG i) { if (i % 3) memcpy(p, "\\f00", 5), p += 2; else memcpy(p, "\\dossier\\f00", 13), p += 10; p[0] = (char)('0' + i / 10); p[1] = (char)('0' + i % 10); }
static NTSTATUS cree(fk_disk *d) { fk_file f; NTSTATUS st = nt_open(d, "\\nouveau", FILE_WRITE_DATA | DELETE, FILE_OPEN_IF, 0, 0, &f); if (st >= 0) { nt_close(&f); settle(); } return st; }
static void taille(ULONG sector)
{
    const ULONGLONG size = 32 << 20; ULONG k, i, got, s; UCHAR *copy = VirtualAlloc(0, 2 * size, 0x3000, 4); fk_disk *d; fk_file f; NTSTATUS st; static UCHAR a[70000], z[70000]; static fxj j; fxj_report r;
    fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static fatx_vol fv; fatx_node n; char name[40]; big_ = VirtualAlloc(0, 2 * size, 0x3000, 4);
    for (i = 0; i < sizeof a; i++) a[i] = (UCHAR)(i * 2654435761u >> 11);
    for (k = 0; k < 14; k++) {      /* agrandie, reduite, de la bonne taille, ou un peu reduite avec un fichier au bout ; avec ou sans journal ; FATX ou XTAF */
        int mode = k < 12 ? (int)k / 4 : 3; memset(big_, 0, 2 * size); blen_ = mode == 0 ? size / 2 : mode == 1 ? 2 * size : mode == 2 ? size : size + 65536;
        if (fatx_format(&io, blen_, sector, 8192 / sector, k & 1, 0x1234 + k)) die("taille, cas %u : formatage", k);
        if (k & 2 && fxj_open(&j, &io, blen_, sector, &r)) die("taille, cas %u : journal", k);
        if (fatx_mount(&fv, &io, blen_, sector, 0) || fv.moved || fatx_mkdir(&fv, "\\dossier")) die("taille, cas %u : prep", k);
        for (i = 0; i < 90; i++) { nomme(name, i); if (mode == 3 && i == 89) fv.hint = fv.g.clusters - 12; if (fatx_create(&fv, name, 0, &n) || fatx_write(&fv, &n, 0, a + i, i == 89 ? 60000 : 5000, 0)) die("taille, cas %u : fichier %u", k, i); }
        fatx_unmount(&fv); memcpy(copy, big_, 2 * size); d = vue(size, sector);
        for (i = 0; i < 89; i++) { nomme(name, i); if ((st = nt_open(d, name, FILE_READ_DATA, FILE_OPEN, 0, 0, &f)) < 0) die("taille, cas %u, fichier %u : %08x", k, i, st); CHK(nt_read(&f, 0, z, 5000, FALSE, &got)); nt_close(&f); if (got != 5000 || memcmp(z, a + i, 5000)) die("taille, cas %u : contenu de %u", k, i); }
        if ((st = cree(d)) != (mode == 2 ? 0 : STATUS_MEDIA_WRITE_PROTECTED)) die("taille, cas %u : ecriture %08x", k, st);
        if (mode == 3 && nt_open(d, "\\f89", FILE_READ_DATA, FILE_OPEN, 0, 0, &f) >= 0) { nt_read(&f, 0, z, 60000, FALSE, &got); nt_close(&f); }        /* sa fin n'est plus dans la partition */
        CHK(nt_open(d, "", FILE_READ_DATA, FILE_OPEN, 0, 0, &f)); CHK(nt_fsctl(&f, FSCTL_IS_VOLUME_DIRTY, 0, 0, &s, 4, &got)); nt_close(&f); if (s) die("taille, cas %u : volume dit abime", k);
        /* une verification du volume le garde tel quel */
        d->dev->Flags |= DO_VERIFY_VOLUME; if ((st = nt_open(d, "\\f01", FILE_READ_DATA, FILE_OPEN, 0, 0, &f)) < 0) die("taille, cas %u : apres verification %08x", k, st); nt_close(&f);
        if ((st = cree(d)) != (mode == 2 ? 0 : STATUS_MEDIA_WRITE_PROTECTED)) die("taille, cas %u : ecriture apres verification %08x", k, st);
        settle(); fini(d); if (mode != 2 && memcmp(copy, big_, 2 * size)) die("taille, cas %u : ecriture sur le disque", k);
        /* la taille d'origine revient : tout sert de nouveau */
        d = vue(blen_, sector); CHK(nt_open(d, "\\f89", FILE_READ_DATA, FILE_OPEN, 0, 0, &f)); CHK(nt_read(&f, 0, z, 60000, FALSE, &got)); nt_close(&f); if (got != 60000 || memcmp(z, a + 89, 60000)) die("taille, cas %u : dernier fichier", k); CHK(cree(d)); fini(d);
        if (fatx_mount(&fv, &io, blen_, sector, 1) || fv.moved || fatx_lookup(&fv, "\\nouveau", &n)) die("taille, cas %u : retour a la taille d'origine", k); fatx_unmount(&fv);
    }
    VirtualFree(copy, 0, 0x8000); out("partition agrandie ou reduite sans le volume : fichiers lus, rien d'ecrit, pas dite abimee\n");
}
/* ce qui arrive pendant qu'un TRIM est parti et que le disque n'a pas encore repondu */
static int scene; static fk_disk *td; static ULONG seen; static fk_file tw; static UCHAR ta[1 << 20];
static ULONG libre(void) { FILE_FS_SIZE_INFORMATION s; fk_file f; CHK(nt_open(td, "\\", FILE_READ_ATTRIBUTES, FILE_OPEN, 0, 0, &f)); CHK(nt_qvol(&f, FileFsSizeInformation, &s, sizeof s, 0)); nt_close(&f); return (ULONG)s.AvailableAllocationUnits.QuadPart; }
static NTSTATUS remplir(const char *name, ULONG n)
{ fk_file f; ULONG i; NTSTATUS st; CHK(nt_open(td, name, FILE_WRITE_DATA | DELETE, FILE_OPEN_IF, 0, 0, &f)); for (st = 0, i = 0; i < n && st >= 0; i++) { ta[0] = (UCHAR)i; ta[1] = (UCHAR)(i >> 8); st = nt_write(&f, (ULONGLONG)i << 14, ta, 16384, FALSE); }
  if (st < 0) { FILE_DISPOSITION_INFORMATION di; di.DeleteFile = TRUE; CHK(nt_sinfo(&f, FileDispositionInformation, &di, sizeof di, 0, FALSE)); } nt_close(&f); return st; }
static void relire(const char *name, ULONG n)
{ fk_file f; ULONG i, got; CHK(nt_open(td, name, FILE_READ_DATA, FILE_OPEN, FILE_NO_INTERMEDIATE_BUFFERING, 0, &f)); for (i = 0; i < n; i++) { CHK(nt_read(&f, (ULONGLONG)i << 14, b, 16384, TRUE, &got)); if (got != 16384 || b[0] != (UCHAR)i || b[1] != (UCHAR)(i >> 8) || memcmp(b + 2, ta + 2, 16382)) die("TRIM, cas %d : bloc %u de %s detruit", scene, i, name); } nt_close(&f); }
static NTSTATUS verrou(BOOLEAN garde) { ULONG got; NTSTATUS st; CHK(nt_open(td, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &tw)); st = nt_fsctl(&tw, FSCTL_LOCK_VOLUME, 0, 0, 0, 0, &got); if (st < 0 || !garde) nt_close(&tw); return st; }
static NTSTATUS partir(void) { ULONG got; NTSTATUS st; CHK(nt_open(td, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &tw)); st = nt_fsctl(&tw, FSCTL_DISMOUNT_VOLUME, 0, 0, 0, 0, &got); nt_close(&tw); return st; }
static void pendant(fk_disk *k, ULONGLONG o, ULONGLONG l)
{
    PIRP t = IoGetTopLevelIrp(); NTSTATUS st; if (seen++) return; if (fk_locked_resources()) die("TRIM, cas %d : %u verrous pris", scene, fk_locked_resources()); IoSetTopLevelIrp(0);
    switch (scene) {
    case 0: if ((st = partir()) != STATUS_ACCESS_DENIED) die("demontage pendant un TRIM : %08x", st); break;             /* le disque ne repond pas : refuse, le volume reste */
    case 1: if ((st = verrou(FALSE)) != STATUS_ACCESS_DENIED) die("verrouillage pendant un TRIM : %08x", st); break;
    case 2: if ((st = nt_pnp(td, IRP_MN_QUERY_REMOVE_DEVICE)) != STATUS_ACCESS_DENIED) die("retrait pendant un TRIM : %08x", st); nt_pnp(td, IRP_MN_CANCEL_REMOVE_DEVICE); break;
    case 3: nt_pnp(td, IRP_MN_SURPRISE_REMOVAL); td->removed = TRUE; break;                                             /* arrachage : rien n'est libere trop tot */
    case 4: CHK(remplir("\\pendant", 100)); { ULONG n = libre(); st = remplir("\\tout", n + 1); if (st != STATUS_DISK_FULL) die("disque trop plein pendant un TRIM : %08x", st); } settle(); break;
    default: IoSetTopLevelIrp(t); fk_leave(); return;                                                                   /* 5 a 7 : le disque repond pendant que l'autre attend */
    }
    if (fk_locked_resources()) die("TRIM, cas %d : verrous restes", scene); IoSetTopLevelIrp(t);
}
static void rendre(ULONG sector)
{
    const ULONGLONG size = 64 << 20; ULONG i, n, last = 0, tour; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static fk_disk disk[24]; NTSTATUS st; fk_file f; FILE_DISPOSITION_INFORMATION di; big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size;
    for (i = 0; i < sizeof ta; i++) ta[i] = (UCHAR)(i * 2654435761u >> 13);
    for (tour = 0; tour < 24; tour++) {
        scene = tour % 8; memset(big_, 0, size); if (fatx_format(&io, size, sector, 16384 / sector, 0, 0x4321)) die("TRIM : formatage"); td = &disk[tour]; fk_new_disk(td, big_, size, sector); td->ssd = TRUE; CHK(fk_mount(td)); seen = 0;
        CHK(remplir("\\garde", 50)); CHK(remplir("\\vieux", 2000)); settle(); n = libre(); td->on_trim = pendant; td->trimmed = 0;
        CHK(nt_open(td, "\\vieux", DELETE, FILE_OPEN, 0, 0, &f)); di.DeleteFile = TRUE; CHK(nt_sinfo(&f, FileDispositionInformation, &di, sizeof di, 0, FALSE)); nt_close(&f);
        if (scene < 5) settle(); else { fk_aside(settle); if (!seen) die("TRIM pas parti"); st = scene == 5 ? partir() : scene == 6 ? verrou(TRUE) : nt_pnp(td, IRP_MN_QUERY_REMOVE_DEVICE); if (st < 0) die("TRIM, cas %d : %08x", scene, st); if (td->trimmed == 0) die("TRIM, cas %d : passe avant la fin", scene); if (scene == 6) { CHK(nt_fsctl(&tw, FSCTL_UNLOCK_VOLUME, 0, 0, 0, 0, &i)); nt_close(&tw); } fk_pump(); settle(); }
        if (!seen) die("TRIM pas envoye, cas %d", scene);
        if (scene < 3 || scene == 4 || scene == 6) { if (libre() != n + 2000 - (scene == 4 ? 100 : 0)) die("TRIM, cas %d : %u clusters libres au lieu de %u", scene, libre(), n + 2000); relire("\\garde", 50); if (scene == 4) relire("\\pendant", 100); i = libre(); CHK(remplir("\\neuf", i)); settle(); relire("\\neuf", i); CHK(nt_pnp(td, IRP_MN_QUERY_REMOVE_DEVICE)); nt_pnp(td, IRP_MN_REMOVE_DEVICE); }
        else if (scene != 3 && scene != 7) partir(); td->removed = TRUE; settle();
        if (scene == 7) {   /* deux blocs par disque de l essai */ if (tour > 15 && fk_leaks() > last + 16) fk_dump(), die("TRIM : memoire perdue, %u blocs, %u avant", fk_leaks(), last); last = fk_leaks(); }
    }
    VirtualFree(big_, 0, 0x8000); out("pendant un TRIM : aucun verrou, creation, disque plein, demontage, verrouillage, retrait et arrachage\n");
}
/* des fichiers effaces aussi vite que le disque repond : le travail de fond rend la main au bout d'une seconde, et le reste part quand meme */
static void efface(const char *n);
static void trimsans_(fk_disk *k, ULONGLONG o, ULONGLONG l)
{ static ULONG c; PIRP t; char s[20] = "\\x0"; if (++seen > 100) return; t = IoGetTopLevelIrp(); IoSetTopLevelIrp(0); s[2] = (char)('0' + c++ % 4); efface(s); Sleep(60); settle(); CHK(remplir(s, 20)); settle(); IoSetTopLevelIrp(t); }
static void trimsans(ULONG sector)
{
    const ULONGLONG size = 64 << 20; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static fk_disk disk; ULONG i, un; fatx_geom g; big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size; if (fatx_format(&io, size, sector, 16384 / sector, 0, 0x77) || fatx_geometry(size, sector, 16384 / sector, &g)) die("formatage");
    td = &disk; fk_new_disk(td, big_, size, sector); td->ssd = TRUE; CHK(fk_mount(td)); for (i = 0; i < 4; i++) { char s[4] = { '\\', 'x', (char)('0' + i), 0 }; CHK(remplir(s, 20)); } CHK(remplir("\\vieux", 500)); settle(); td->on_trim = trimsans_; seen = 0; efface("\\vieux");
    for (i = 0; i < 20 && !seen; i++) { fk_timers(); fk_pump(); } un = seen; out("  TRIM sans fin : %u commandes au premier tour\n", un); if (!un || un > 5) die("TRIM sans fin : %u commandes sans rendre la main", un);
    td->on_trim = 0; for (i = 0; i < 6; i++) settle(); { ULONG l = libre(); td->trimmed = 0; i = 0; while (i < 3) { settle(); i++; } if (td->trimmed) die("TRIM : reste envoye sans fin"); CHK(remplir("\\neuf", l)); settle(); relire("\\neuf", l); } for (i = 0; i < 4; i++) { char s[4] = { '\\', 'x', (char)('0' + i), 0 }; relire(s, 20); }
    partir(); td->removed = TRUE; settle(); VirtualFree(big_, 0, 0x8000); out("effacements sans arret pendant un TRIM : une seconde par tour au plus, puis la suite\n");
}
/* ajout que le disque refuse : le fichier reprend sa taille et ses clusters, et ne montre jamais ce que le disque avait avant (0xEE) */
static void ajout(ULONG sector)
{
    const ULONGLONG size = 32 << 20; ULONG k, i, n, got; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static fk_disk disk[48]; fk_file f; FILE_STANDARD_INFORMATION si; FILE_END_OF_FILE_INFORMATION ei; NTSTATUS st; fatx_geom g; big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size;
    for (k = 0; k < 48; k++) {      /* 16, 32 : refus a la deuxieme ou troisieme ecriture ; 1 : suppression rapide ; 2 : ecriture directe avec cache, sinon sans cache ; 4 : trou avant l'ajout ; 8 : place deja reservee, taille finale annoncee */
        ULONG opt = k & 2 ? FILE_WRITE_THROUGH : FILE_NO_INTERMEDIATE_BUFFERING, at = k & 4 ? 40960 : 8192, end = 8192; BOOLEAN nc = !(k & 2);
        memset(big_, 0, size); if (fatx_format(&io, size, sector, 16384 / sector, 0, 0x99) || fatx_geometry(size, sector, 16384 / sector, &g)) die("ajout : formatage"); memset(big_ + g.data_off + g.cluster_size, 0xEE, size - g.data_off - g.cluster_size);
        td = &disk[k]; fk_new_disk(td, big_, size, sector); td->hotplug = k & 1; CHK(fk_mount(td)); memset(ta, 0x41, sizeof ta);
        CHK(nt_open(td, "\\a", FILE_READ_DATA | FILE_WRITE_DATA, FILE_CREATE, opt, 0, &f)); CHK(nt_write(&f, 0, ta, 8192, nc)); CHK(nt_flush(&f)); nt_close(&f); settle(); n = libre();
        CHK(nt_open(td, "\\a", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, opt, 0, &f)); if (k & 8) { ei.EndOfFile.QuadPart = end = 131072; CHK(nt_sinfo(&f, FileEndOfFileInformation, &ei, sizeof ei, 0, FALSE)); CHK(nt_flush(&f)); }
        td->cut_mode = 3; td->cut = td->writes + 1 + k / 16; st = nt_write(&f, at, ta, 65536, nc); CHK(nt_qinfo(&f, FileStandardInformation, &si, sizeof si, 0)); td->cut = td->cut_mode = 0;
        out("  ajout refuse, cas %u : %08x, taille %u", k, st, (ULONG)si.EndOfFile.QuadPart); if (st >= 0) end = max(end, at + 65536); if ((k < 16 && st >= 0) || (nc && si.EndOfFile.QuadPart != end)) die("ajout sans cache, cas %u : %08x, taille %llu", k, st, si.EndOfFile.QuadPart);
        nt_close(&f); settle(); CHK(nt_open(td, "\\a", FILE_READ_DATA, FILE_OPEN, 0, 0, &f)); CHK(nt_qinfo(&f, FileStandardInformation, &si, sizeof si, 0)); out(", puis %u\n", (ULONG)si.EndOfFile.QuadPart); if (nc && si.EndOfFile.QuadPart != end) die("ajout, cas %u : taille %llu apres fermeture", k, si.EndOfFile.QuadPart);
        CHK(nt_read(&f, 0, b, 65536, FALSE, &got)); nt_close(&f); for (i = 0; i < got; i++) if (i < 8192 ? b[i] != 0x41 : (b[i] != 0 && b[i] != 0x41)) die("ajout, cas %u : anciennes donnees du disque a %u (%02x)", k, i, b[i]);
        i = (ULONG)((si.EndOfFile.QuadPart + 16383) / 16384) - 1; if (libre() != n - i) die("ajout, cas %u : %u clusters perdus", k, n - i - libre());
        partir(); td->removed = TRUE; settle();
        { static fatx_vol fv; fatx_report r; memset(&r, 0, sizeof r); if (fatx_mount(&fv, &io, size, sector, 0) || fatx_check(&fv, 0, &r) || r.severe || r.benign) die("ajout, cas %u : volume abime", k); fatx_unmount(&fv); }
    }
    VirtualFree(big_, 0, 0x8000); out("ajout refuse par le disque : ancienne taille, aucune ancienne donnee du disque, aucun cluster perdu\n");
}
/* le disque refuse une ecriture ou un vidage et perd tout ce que son cache avait accepte, puis accepte de nouveau */
static void cache_perdu(ULONG sector)
{
    const ULONGLONG size = 32 << 20; ULONG k, i, n, got, bad = 0, told = 0, late = 0; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static fk_disk disk[32]; fk_file f, h; FILE_STANDARD_INFORMATION si; NTSTATUS st; char name[20];
    for (k = 0; k < 16; k++) {      /* 1 : suppression rapide ; 2 : vidage refuse, sinon ecriture ; 4 : dossier referme avant le refus ; 8 : les minuteries passent avant le refus */
        fk_file dir; const char *why = 0; big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size; if (fatx_format(&io, size, sector, 16384 / sector, 0, 0x77)) die("cache perdu : formatage");
        td = &disk[2 * k]; fk_new_disk(td, big_, size, sector); td->hotplug = k & 1; CHK(fk_mount(td)); CHK(nt_open(td, "\\d", FILE_READ_DATA | DELETE, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f)); nt_close(&f); settle(); td->volatile_cache = TRUE; memset(ta, 0x5A, sizeof ta);
        CHK(nt_open(td, k & 4 ? "\\" : "\\d", FILE_READ_DATA, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &dir));
        CHK(nt_open(td, "\\temoin", FILE_READ_DATA | FILE_WRITE_DATA, FILE_CREATE, FILE_NO_INTERMEDIATE_BUFFERING, 0, &h)); CHK(nt_write(&h, 0, ta, 8192, TRUE)); CHK(nt_flush(&h));
        for (i = 0; i < 4; i++) { memcpy(name, "\\d\\f0", 6); name[4] = (char)('0' + i); name[5] = 0; CHK(nt_open(td, name, FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); CHK(nt_write(&f, 0, ta, 20000, FALSE)); nt_close(&f); }
        if (k & 8) { fk_timers(); fk_pump(); } CHK(nt_write(&h, 0, ta, 8192, TRUE));
        td->cut_mode = k & 2 ? 5 : 4; td->cut = td->writes + 1; st = nt_write(&h, 8192, ta, 65536, TRUE); if (!(k & 2) && st >= 0) die("cache perdu, cas %u : ecriture non refusee", k); if (k & 2) nt_flush(&h); td->cut = td->cut_mode = 0; if (td->losses != 1) die("cache perdu, cas %u : %u refus", k, td->losses);
        if (!(k & 2)) { st = nt_flush(&h); told += st < 0; }        /* le contenu accepte avant le refus n'est plus la : le vidage doit le dire, une fois */
        CHK(nt_write(&h, 0, ta, 8192, TRUE)); CHK(nt_flush(&h)); nt_close(&h); nt_close(&dir); fk_cache_lose(td, k); td->volatile_cache = FALSE; td->removed = TRUE; settle();
        td = &disk[2 * k + 1]; fk_new_disk(td, big_, size, sector); CHK(fk_mount(td)); if (nt_open(td, "\\d", FILE_READ_DATA, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &f)) why = "dossier"; else nt_close(&f);
        for (i = 0; i < 4; i++) { name[4] = (char)('0' + i); if (nt_open(td, name, FILE_READ_DATA, FILE_OPEN, 0, 0, &f)) { why = "fichier perdu"; continue; } CHK(nt_qinfo(&f, FileStandardInformation, &si, sizeof si, 0)); if (si.EndOfFile.QuadPart != 20000) why = "taille"; nt_close(&f); }
        settle(); partir(); { static fatx_vol fv; fatx_report r; memset(&r, 0, sizeof r); if (fatx_mount(&fv, &io, size, sector, 0) || fatx_check(&fv, 0, &r) || r.severe) why = "volume abime"; else fatx_unmount(&fv); }
        if (why) { bad++; out("  cache perdu, cas %u : %s\n", k, why); }
        /* ce que le montage precedent a laisse dans le cache est vide avant toute ecriture */
        td->volatile_cache = TRUE; fk_cache_put(td, size - 65536, 4096); n = td->writes; CHK(fk_mount(td)); if (td->nv) { late++; fk_cache_empty(td); }
        partir(); td->removed = TRUE; settle(); fk_cache_empty(td); VirtualFree(big_, 0, 0x8000);
    }
    if (bad || told != 8 || late) die("cache perdu : %u cas faux sur 16, %u vidages sur 8 ont annonce la perte, cache pas vide a %u montages", bad, told, late);
    out("cache du disque perdu a un refus : dossiers et fichiers gardes, perte du contenu annoncee une fois, cache vide au montage\n");
}
/* suppression rapide : la taille d'un fichier qui grandit part une fois par seconde, et jamais avant les donnees.
   Une coupure a chaque ecriture du disque, le cache du disque garde (arrachage) ou perdu en partie (courant). */
static ULONG grain;      /* chaque fichier a son contenu : un cluster echange se voit */
static void motif(ULONG off, ULONG n) { ULONG i; for (i = 0; i < n; i += 4) *(ULONG *)(ta + i) = (off + i) * 2654435761u ^ 0x5bd1e995 ^ grain; }
static void taille_tardive(ULONG sector)
{
    static const char *const quoi[8] = { "blocs de 64 Ko", "petit debut", "taille donnee avant", "ecriture directe demandee", "vidage demande", "taille donnee avant, ecriture directe", "taille donnee avant, sans cache", "ecriture directe demandee, sans cache" };
    const ULONGLONG size = 32 << 20; ULONG fixe, mode, lose, c, i, j, got, tests = 0, bad = 0; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; UCHAR *ref; static fk_disk disk[2]; ULONG most[8] = { 0 };
    big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size; if (fatx_format(&io, size, sector, 16384 / sector, 0, 0x78)) die("taille tardive : formatage"); ref = VirtualAlloc(0, size, 0x3000, 4);
    td = &disk[0]; fk_new_disk(td, big_, size, sector); td->hotplug = 1; CHK(fk_mount(td)); { fk_file f; CHK(nt_open(td, "\\temoin", FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); nt_close(&f); } settle(); partir(); td->removed = TRUE; settle(); memcpy(ref, big_, size);
    for (fixe = 0; fixe < 2; fixe++) for (mode = 0; mode < 8; mode++) if (!fixe || (mode > 2 && mode != 6)) for (lose = 0; lose < 2; lose++) for (c = 1;; c++) {
        fk_file f; FILE_STANDARD_INFORMATION si; FILE_END_OF_FILE_INFORMATION ei; ULONG off = 0, sure = 0, n; NTSTATUS st; const char *why = 0; BOOLEAN cut;
        memcpy(big_, ref, size); td = &disk[0]; fk_new_disk(td, big_, size, sector); td->hotplug = !fixe; CHK(fk_mount(td)); td->volatile_cache = TRUE;
        CHK(nt_open(td, "\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_CREATE, mode == 6 ? FILE_NO_INTERMEDIATE_BUFFERING : mode == 7 ? FILE_NO_INTERMEDIATE_BUFFERING | FILE_WRITE_THROUGH : mode == 3 || mode == 5 ? FILE_WRITE_THROUGH : 0, 0, &f)); if (mode == 2 || mode == 5 || mode == 6) { ei.EndOfFile.QuadPart = 1 << 20; CHK(nt_sinfo(&f, FileEndOfFileInformation, &ei, sizeof ei, 0, FALSE)); }
        if (mode == 1) { motif(0, 100); CHK(nt_write(&f, 0, ta, 100, FALSE)); off = 100; }
        td->cut_mode = 1; td->cut = td->writes + c;
        for (i = 0; i < 9 && !td->removed; i++) {
            ULONG v = td->flushes; motif(off & ~3u, 65536 + 4); st = nt_write(&f, off, ta + (off & 3), 65536, mode > 5); if (st < 0) { if (!td->removed) die("taille tardive : %08x", st); break; } off += 65536;
            if (mode < 3 && !td->removed && td->flushes != v) { why = "le cache du disque est vide a chaque bloc"; }
            if ((mode == 3 || mode == 5 || mode == 7) && !td->removed) sure = off;
            if (mode == 4 && nt_flush(&f) >= 0 && !td->removed) sure = off;
            if ((mode < 3 || mode == 6) && i % 3 == 2) { for (j = 0; j < 3; j++) { fk_timers(); fk_pump(); } if (!td->removed) sure = off; }
        }
        cut = td->removed; if (!cut && mode < 3 && c & 1) { nt_close(&f); sure = off; f.fo = 0; } n = td->writes; if (!cut) most[mode] = n;
        if (lose) { fk_cache_lose(td, c * 31 + mode); if (mode < 3 || mode == 6) sure = 0; } else fk_cache_empty(td); td->removed = TRUE; if (f.fo) nt_close(&f); partir(); settle();
        td->cut = td->cut_mode = 0; td->volatile_cache = FALSE; td = &disk[1]; fk_new_disk(td, big_, size, sector); td->hotplug = !fixe; CHK(fk_mount(td)); tests++;
        if ((st = nt_open(td, "\\f", FILE_READ_DATA, FILE_OPEN, 0, 0, &f)) != 0) { if (sure) why = "fichier perdu"; }
        else {
            CHK(nt_qinfo(&f, FileStandardInformation, &si, sizeof si, 0)); n = si.EndOfFile.LowPart; if (n < sure) why = "taille trop ancienne"; if (n > off + 65536) why = "taille trop grande";
            for (i = 0; i < n && !why; i += got) { static UCHAR r[65536]; if (nt_read(&f, i, r, min(65536, n - i), FALSE, &got) || !got) { why = "lecture"; break; } motif(i, got); for (j = 0; j < got; j++) if (r[j] != ta[j]) { why = "contenu absent annonce"; break; } } nt_close(&f);
        }
        settle(); partir(); { static fatx_vol fv; fatx_report r; memset(&r, 0, sizeof r); if (fatx_mount(&fv, &io, size, sector, 0) || fatx_check(&fv, 0, &r) || r.severe) why = "volume abime"; else fatx_unmount(&fv); } td->removed = TRUE; settle();
        if (why && bad++ < 12) out("  %s%s, %s, coupure %u : %s (sur %u, trouve %u, ecrit %u)\n", fixe ? "interne, " : "", quoi[mode], lose ? "cache perdu" : "arrachage", c, why, sure, n, off);
        if (!cut) break; }
    VirtualFree(big_, 0, 0x8000); VirtualFree(ref, 0, 0x8000); if (bad) die("taille tardive : %u cas faux sur %u", bad, tests);
    out("fichier qui grandit : %u coupures, taille jamais en avance sur les donnees, au plus une minuterie de retard\n", tests);
}
/* un fichier ou un dossier change pendant que fatxctl le regroupe : entre deux demandes, ou entre deux morceaux d'une meme demande */
static fk_file dm; static int dgeste, dpas, dvu, ddossier, dfaits, dneuf, drepris; static NTSTATUS detat;
static void grainde(const char *n) { grain = 0x01010101u * (UCHAR)(n[1] == 'n' ? 'f' : n[1]) + (dneuf && n[1] == 'f' ? 0x9e3779b9u : 0); }     /* dneuf : f a ete reecrit avec un autre contenu */
static NTSTATUS bouge(fk_file *f, ULONG from, ULONG to, ULONG n);
static const char *const gestes[12] = { "supprimer", "supprimer, poignee fermee", "vider", "raccourcir", "agrandir", "renommer", "remplacer le contenu", "supprimer, poignee fermee, recreer", "vider puis agrandir", "remplacer par un autre fichier", "vider, donner ses clusters, reecrire a la meme taille", "raccourcir, donner ses clusters, reecrire a la meme taille" };
static void efface(const char *n) { fk_file f; FILE_DISPOSITION_INFORMATION di; di.DeleteFile = TRUE; CHK(nt_open(td, n, DELETE, FILE_OPEN, 0, 0, &f)); CHK(nt_sinfo(&f, FileDispositionInformation, &di, sizeof di, 0, FALSE)); nt_close(&f); }
static void ecrit(const char *n, ULONG disp, ULONG off, ULONG len) { fk_file f; CHK(nt_open(td, n, FILE_READ_DATA | FILE_WRITE_DATA, disp, 0, 0, &f)); grainde(n); motif(off, len); CHK(nt_write(&f, off, ta, len, FALSE)); nt_close(&f); }
static void coupe(const char *n, ULONG len) { fk_file f; FILE_END_OF_FILE_INFORMATION ei; CHK(nt_open(td, n, FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); ei.EndOfFile.QuadPart = len; CHK(nt_sinfo(&f, FileEndOfFileInformation, &ei, sizeof ei, 0, FALSE)); nt_close(&f); }
static LONGLONG garde(const char *n) { fk_file f; FILE_STANDARD_INFORMATION si; ULONG i, got; static UCHAR r[65536]; if (nt_open(td, n, FILE_READ_DATA, FILE_OPEN, 0, 0, &f)) return -1; grainde(n); CHK(nt_qinfo(&f, FileStandardInformation, &si, sizeof si, 0)); for (i = 0; i < si.EndOfFile.LowPart; i += got) { CHK(nt_read(&f, i, r, 65536, FALSE, &got)); motif(i, got); if (memcmp(r, ta, got)) die("deplacement : contenu de %s change a %u", n, i); } nt_close(&f); return si.EndOfFile.QuadPart; }
static void petits(int faire) { ULONG i; char n[12]; memcpy(n, "\\d\\p000", 8); for (i = 0; i < 200; i++) { fk_file f; n[4] = (char)('0' + i / 100); n[5] = (char)('0' + i / 10 % 10); n[6] = (char)('0' + i % 10); if (!faire) { efface(n); continue; } CHK(nt_open(td, n, FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); CHK(nt_write(&f, 0, ta, 10, FALSE)); nt_close(&f); } }
static ULONG morceaux(fk_file *f, ULONG *n)
{ static struct { RETRIEVAL_POINTERS_BUFFER b; LONGLONG more[4000]; } rp; STARTING_VCN_INPUT_BUFFER vi; ULONG got; NTSTATUS st; vi.StartingVcn.QuadPart = 0; st = nt_fsctl(f, FSCTL_GET_RETRIEVAL_POINTERS, &vi, sizeof vi, &rp, sizeof rp, &got); if (st) { *n = 0; return 0; } *n = (ULONG)rp.b.Extents[rp.b.ExtentCount - 1].NextVcn.QuadPart; return rp.b.ExtentCount; }
static void geste(void)
{
    PIRP t = IoGetTopLevelIrp(); fk_file f; const char *n = ddossier ? "\\d" : "\\f"; if (dvu++ != dpas) return; dfaits++; if (fk_locked_resources()) die("deplacement : ressources prises entre deux morceaux"); IoSetTopLevelIrp(0);
    if (ddossier) switch (dgeste) {
    case 0: case 1: case 7: petits(0); CHK(nt_open(td, n, DELETE, FILE_OPEN, 0, 0, &f)); { FILE_DISPOSITION_INFORMATION di; di.DeleteFile = TRUE; CHK(nt_sinfo(&f, FileDispositionInformation, &di, sizeof di, 0, FALSE)); } nt_close(&f); if (dgeste) { nt_close(&dm); dm.fo = 0; } if (dgeste == 7) { CHK(nt_open(td, n, FILE_READ_DATA, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f)); nt_close(&f); petits(1); } break;
    case 2: case 3: case 6: case 8: petits(0); if (dgeste == 8) petits(1); break;
    case 4: { ULONG i; char q[12]; memcpy(q, "\\d\\q000", 8); for (i = 0; i < 150; i++) { q[4] = (char)('0' + i / 100); q[5] = (char)('0' + i / 10 % 10); q[6] = (char)('0' + i % 10); ecrit(q, FILE_CREATE, 0, 8); } } break;
    default: CHK(nt_open(td, n, DELETE | FILE_READ_ATTRIBUTES, FILE_OPEN, 0, 0, &f)); detat = nt_rename(td, &f, "\\nouveau", FALSE); nt_close(&f); }
    else switch (dgeste) {
    case 0: efface(n); break;
    case 1: case 7: efface(n); nt_close(&dm); dm.fo = 0; if (dgeste == 7) ecrit(n, FILE_CREATE, 0, 300000); break;
    case 2: coupe(n, 0); break;
    case 3: coupe(n, 90000); break;
    case 4: ecrit(n, FILE_OPEN, 400000, 200000); break;
    case 5: case 9: CHK(nt_open(td, dgeste == 9 ? "\\h" : n, DELETE | FILE_READ_ATTRIBUTES, FILE_OPEN, 0, 0, &f)); detat = nt_rename(td, &f, dgeste == 9 ? n : "\\nouveau", TRUE); nt_close(&f); if (dgeste == 5) CHK(detat); break;
    case 6: ecrit(n, FILE_OVERWRITE, 0, 200000); break;
    case 8: coupe(n, 0); ecrit(n, FILE_OPEN, 0, 500000); break;
    default: { static struct { RETRIEVAL_POINTERS_BUFFER b; LONGLONG more[4000]; } rp; STARTING_VCN_INPUT_BUFFER vi; ULONG got, i, x, pris = 0, reste = dgeste == 10 ? 0 : 160000; void (*p)(void) = fk_pause; fk_file g; char q[4] = "\\0"; NTSTATUS st;
        vi.StartingVcn.QuadPart = 0; CHK(nt_open(td, n, FILE_READ_ATTRIBUTES, FILE_OPEN, 0, 0, &f)); CHK(nt_fsctl(&f, FSCTL_GET_RETRIEVAL_POINTERS, &vi, sizeof vi, &rp, sizeof rp, &got)); nt_close(&f);
        { FILE_ALLOCATION_INFORMATION ai; CHK(nt_open(td, n, FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); ai.AllocationSize.QuadPart = reste; CHK(nt_sinfo(&f, FileAllocationInformation, &ai, sizeof ai, 0, FALSE)); nt_close(&f); }     /* rend les clusters tout de suite, meme si fatxctl a le fichier ouvert */
        for (i = 0; i < 3; i++) { fk_timers(); fk_pump(); } fk_pause = 0;     /* ses clusters sont rendus : d'autres fichiers les prennent */
        for (i = x = 0; i < 4 && x < rp.b.ExtentCount; x++) { LONGLONG a = x ? rp.b.Extents[x - 1].NextVcn.QuadPart : 0; ULONG c; if (rp.b.Extents[x].NextVcn.QuadPart <= (reste + 4095) / 4096) continue; if (a * 4096 < reste) { rp.b.Extents[x].Lcn.QuadPart += (reste + 4095) / 4096 - a; a = (reste + 4095) / 4096; } c = (ULONG)(rp.b.Extents[x].NextVcn.QuadPart - a); if (c > 8) c = 8; q[1] = (char)('0' + i++); ecrit(q, FILE_CREATE, 0, c * 4096); CHK(nt_open(td, q, FILE_READ_ATTRIBUTES, FILE_OPEN, 0, 0, &g)); st = bouge(&g, 0, (ULONG)rp.b.Extents[x].Lcn.QuadPart, c); if (st && st != STATUS_INVALID_PARAMETER) die("deplacement : reprise %08x", st); { static struct { RETRIEVAL_POINTERS_BUFFER b; LONGLONG more[4000]; } rq; LONGLONG l; CHK(nt_fsctl(&g, FSCTL_GET_RETRIEVAL_POINTERS, &vi, sizeof vi, &rq, sizeof rq, &got)); l = rq.b.Extents[0].Lcn.QuadPart - rp.b.Extents[x].Lcn.QuadPart; if (l < c && l > -(LONGLONG)c) pris++; } nt_close(&g); }
        if (!pris) die("deplacement, %s, pas %d : aucun cluster repris", gestes[dgeste], dpas); drepris++;
        fk_pause = p; if (reste) { CHK(nt_open(td, n, FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); grainde(n); motif(reste, 400000 - reste); CHK(nt_write(&f, reste, ta, 400000 - reste, FALSE)); nt_close(&f); } else { dneuf = 1; ecrit(n, FILE_OPEN, 0, 400000); } } }
    if (dpas & 1) { fk_timers(); fk_pump(); } IoSetTopLevelIrp(t);
}
static NTSTATUS bouge(fk_file *f, ULONG from, ULONG to, ULONG n) { MOVE_FILE_DATA m; fk_file v; ULONG got; NTSTATUS st; memset(&m, 0, sizeof m); m.FileHandle = f->fo; m.StartingVcn.QuadPart = from; m.StartingLcn.QuadPart = to; m.ClusterCount = n; CHK(nt_open(td, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &v)); st = nt_fsctl(&v, FSCTL_MOVE_FILE, &m, sizeof m, 0, 0, &got); nt_close(&v); return st; }
static void deplacement(ULONG sector)
{
    extern ULONG fk_events, fk_logged; const ULONGLONG size = 32 << 20; ULONG k, i, n, got, s, from, ev, jo, tests = 0; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; UCHAR *ref; static fk_disk disk; fk_file f, g; NTSTATUS st; int moment;
    ref = VirtualAlloc(0, size, 0x3000, 4); big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size; if (fatx_format(&io, size, sector, 4096 / sector, 0, 0x79)) die("deplacement : formatage");
    td = &disk; fk_new_disk(td, big_, size, sector); CHK(fk_mount(td)); CHK(nt_open(td, "\\f", FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); CHK(nt_open(td, "\\g", FILE_WRITE_DATA, FILE_CREATE, 0, 0, &g));
    for (i = 0; i < 400000; i += 40000) { grainde("\\f"); motif(i, 40000); CHK(nt_write(&f, i, ta, 40000, FALSE)); CHK(nt_flush(&f)); grainde("\\g"); motif(i, 40000); CHK(nt_write(&g, i, ta, 40000, FALSE)); CHK(nt_flush(&g)); } nt_close(&f); nt_close(&g); ecrit("\\h", FILE_CREATE, 0, 50000);
    CHK(nt_open(td, "\\d", FILE_READ_DATA, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f)); nt_close(&f); petits(1); settle(); CHK(partir()); td->removed = TRUE; settle(); memcpy(ref, big_, size);
    for (ddossier = 0; ddossier < 2; ddossier++) for (moment = 0; moment < 3; moment++) for (dgeste = 0; dgeste < (ddossier ? 10 : 12); dgeste++) for (dpas = 0; dpas < 4; dpas++) for (k = 0; k < 2; k++) {     /* moment : 0 entre deux demandes, 1 pareil et poignee rouverte, 2 pendant une demande ; k : suppression rapide */
        const char *nom = ddossier ? "\\d" : "\\f"; LONGLONG z; BOOLEAN ferme = dgeste == 1 || dgeste == 7; if (moment != 2 && ferme) continue; if (moment == 1 && dgeste == 9) continue;
        memcpy(big_, ref, size); fk_new_disk(td, big_, size, sector); td->hotplug = (UCHAR)k; CHK(fk_mount(td)); fk_pump(); ev = fk_events; jo = fk_logged; from = ddossier; detat = 0; dvu = 0; dneuf = 0; tests++;
        CHK(nt_open(td, nom, FILE_READ_ATTRIBUTES | SYNCHRONIZE, FILE_OPEN, 0, 0, &dm)); if (morceaux(&dm, &n) <= 1 + from) die("deplacement : %s deja d'un seul tenant", nom); n -= from;
        if (moment == 2) { fk_pause = geste; st = bouge(&dm, from, 5000, n); fk_pause = 0; }
        else for (st = 0, i = 0; i < n && !st; i += 3) {
            if ((int)(i / 3) == dpas * 2) { dvu = dpas; geste(); }
            if (moment == 1) { nt_close(&dm); st = nt_open(td, nom, FILE_READ_ATTRIBUTES | SYNCHRONIZE, FILE_OPEN, 0, 0, &dm); if (st) { dm.fo = 0; break; } }
            st = bouge(&dm, from + i, 5000 + i, min(3, n - i));
        }
        if (dm.fo) nt_close(&dm); if (fk_locked_resources()) die("deplacement : ressources restees prises");
        if (st == STATUS_FILE_CORRUPT_ERROR || st == STATUS_DISK_CORRUPT_ERROR) die("deplacement, %s, %s, moment %d, pas %d : %08x", nom, gestes[dgeste], moment, dpas, st);
        /* le fichier suivant passe */
        CHK(nt_open(td, "\\g", FILE_READ_ATTRIBUTES | SYNCHRONIZE, FILE_OPEN, 0, 0, &g)); morceaux(&g, &n); CHK(bouge(&g, 0, 6500, n)); if (morceaux(&g, &n) != 1) die("deplacement, %s, %s, moment %d, pas %d : fichier suivant pas regroupe", nom, gestes[dgeste], moment, dpas); nt_close(&g); if (garde("\\g") != 400000) die("deplacement : taille du fichier suivant");
        if (!ddossier) { static const LONGLONG veut[12] = { -1, -1, 0, 90000, 600000, -1, 200000, 300000, 500000, 400000, 400000, 400000 }; if (dvu > dpas || moment != 2) { z = garde("\\f"); if (dgeste == 9 && !detat) dneuf = 2; if (z != (dgeste == 9 && !detat ? 50000 : veut[dgeste])) die("deplacement, %s, moment %d, pas %d : taille %d", gestes[dgeste], moment, dpas, (int)z); if (dgeste == 5 && garde("\\nouveau") != 400000) die("deplacement : fichier renomme"); } }
        settle(); CHK(nt_open(td, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); s = 0; CHK(nt_fsctl(&f, FSCTL_IS_VOLUME_DIRTY, 0, 0, &s, 4, &got)); nt_close(&f); if (s || fk_events != ev || fk_logged != jo) die("deplacement, %s, %s, moment %d, pas %d : volume dit abime", nom, gestes[dgeste], moment, dpas);
        CHK(partir()); td->removed = TRUE; settle();
        { static fatx_vol fv; fatx_report r; memset(&r, 0, sizeof r); if (fatx_mount(&fv, &io, size, sector, 0) || fatx_check(&fv, 0, &r) || r.severe || r.lost_clusters) die("deplacement, %s, %s, moment %d, pas %d : %u problemes graves, %u clusters perdus", nom, gestes[dgeste], moment, dpas, r.severe, r.lost_clusters); fatx_unmount(&fv); }
        /* monte de nouveau : le contenu de chaque fichier vient du disque */
        fk_new_disk(td, big_, size, sector); CHK(fk_mount(td)); if (garde("\\g") != 400000) die("deplacement : fichier voisin"); garde("\\f"); garde("\\h"); garde("\\nouveau"); for (i = 0; i < 4; i++) { char q[4] = "\\0"; q[1] = (char)('0' + i); garde(q); } settle(); CHK(partir()); td->removed = TRUE; settle();
    }
    VirtualFree(big_, 0, 0x8000); VirtualFree(ref, 0, 0x8000); out("fichier ou dossier change pendant son deplacement : %u cas, %d changements, %d avec ses clusters repris par d'autres, contenu de tous les fichiers intact, volume valide, pas dit abime, le fichier suivant passe\n", tests, dfaits, drepris); grain = 0;
}
/* memoire qui grossit pendant l'usage : chaque suite est faite des centaines de fois, le nombre de blocs et d'octets ne doit plus bouger */
static const char *const suites[13] = { "creer, ecrire, lire, effacer", "dossiers", "renommer et remplacer", "demandes refusees", "deplacer des clusters", "TRIM", "lire tout le dossier", "disque qui refuse", "verrouiller et rendre", "demonter et remonter", "arracher et rebrancher", "refus puis arrachage", "ouvertures refusees" };
static void suite(int k, ULONG i, ULONGLONG size)
{
    fk_file f, g; ULONG got, n, j; NTSTATUS st; char q[40]; static UCHAR r[8192]; STARTING_LCN_INPUT_BUFFER li; static struct { VOLUME_BITMAP_BUFFER b; UCHAR more[4096]; } bm; FATX_TRIM_REQUEST tq; FATX_TRIM_RESULT tr;
    memcpy(q, "\\m0", 4); q[2] = (char)('0' + i % 7);
    switch (k) {
    case 0: ecrit(q, FILE_CREATE, 0, 1000 + i % 50 * 3000); garde(q); CHK(nt_open(td, q, FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, i & 1 ? FILE_WRITE_THROUGH : FILE_NO_INTERMEDIATE_BUFFERING, 0, &f)); CHK(nt_write(&f, 8192, ta, 8192, !(i & 1))); CHK(nt_flush(&f)); nt_close(&f); coupe(q, 5000); efface(q); break;
    case 1: CHK(nt_open(td, q, FILE_READ_DATA, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f)); nt_close(&f); strcpy(q + 3, "\\sous-dossier"); CHK(nt_open(td, q, FILE_READ_DATA, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f)); nt_close(&f); strcpy(q + 16, "\\fichier"); ecrit(q, FILE_CREATE, 0, 30000); efface(q); q[16] = 0; efface(q); q[3] = 0; efface(q); break;
    case 2: ecrit(q, FILE_CREATE, 0, 9000); ecrit("\\autre", FILE_OPEN_IF, 0, 9000); CHK(nt_open(td, q, DELETE | FILE_READ_ATTRIBUTES, FILE_OPEN, 0, 0, &f)); CHK(nt_rename(td, &f, i & 1 ? "\\autre" : "\\d\\ailleurs", TRUE)); nt_close(&f); break;
    case 3: REF(nt_open(td, "\\absent\\x", FILE_READ_DATA, FILE_OPEN, 0, 0, &f)); REF(nt_open(td, "\\absent", FILE_READ_DATA, FILE_OPEN, 0, 0, &f)); REF(nt_open(td, "\\f", FILE_READ_DATA, FILE_CREATE, 0, 0, &f)); REF(nt_open(td, "\\f", FILE_READ_DATA, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &f)); REF(nt_open(td, "\\un nom beaucoup trop long pour un volume de console, vraiment", FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f));
        CHK(nt_open(td, "\\f", FILE_READ_DATA, FILE_OPEN, 0, 0, &f)); REF(nt_rename(td, &f, "\\d", TRUE)); REF(nt_fsctl(&f, FSCTL_MOVE_FILE, 0, 0, 0, 0, &got)); nt_close(&f); break;
    case 4: settle(); CHK(nt_open(td, "\\g", FILE_READ_ATTRIBUTES, FILE_OPEN, 0, 0, &f)); CHK(bouge(&f, 0, i & 1 ? 5000 : 6000, morceaux(&f, &n) ? n : 1)); REF(bouge(&f, 0, i & 1 ? 5000 : 6000, n)); nt_close(&f); break;
    case 5: CHK(nt_open(td, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); memset(&tq, 0, sizeof tq); do { CHK(nt_fsctl(&f, FSCTL_FATX_TRIM, &tq, sizeof tq, &tr, sizeof tr, &got)); tq.FirstCluster = tr.Next; } while (tr.Next); li.StartingLcn.QuadPart = 0; CHK(nt_fsctl(&f, FSCTL_GET_VOLUME_BITMAP, &li, sizeof li, &bm, sizeof bm, &got)); nt_close(&f); break;
    case 6: CHK(nt_open(td, "\\d", FILE_READ_DATA, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &f)); for (j = 0; !(st = nt_dir(&f, j ? 0 : i & 1 ? "*" : "p1*", !j, r, sizeof r, &got)); j++) ; nt_close(&f); break;
    case 7: ecrit("\\refus", FILE_OPEN_IF, 0, 60000); CHK(nt_open(td, "\\refus", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, i & 1 ? FILE_NO_INTERMEDIATE_BUFFERING : 0, 0, &f)); td->cut_mode = 2 + (i >> 1 & 1); td->cut = td->writes + 1 + i % 4; motif(0, 131072); nt_write(&f, 0, ta, 131072, i & 1); nt_flush(&f); td->cut = td->cut_mode = 0; nt_flush(&f); nt_close(&f); break;
    case 8: CHK(nt_open(td, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); CHK(nt_fsctl(&f, FSCTL_LOCK_VOLUME, 0, 0, 0, 0, &got)); CHK(nt_fsctl(&f, FSCTL_UNLOCK_VOLUME, 0, 0, 0, 0, &got)); nt_close(&f); CHK(nt_open(td, "\\f", FILE_READ_DATA, FILE_OPEN, 0, 0, &g)); CHK(nt_open(td, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); REF(nt_fsctl(&f, FSCTL_LOCK_VOLUME, 0, 0, 0, 0, &got)); nt_close(&f); nt_close(&g); break;
    case 9: q[1] = 'k'; ecrit(q, FILE_OPEN_IF, 0, 20000); if (i & 1) CHK(nt_open(td, q, FILE_READ_DATA, FILE_OPEN, 0, 0, &g)); CHK(partir()); if (i & 1) nt_close(&g); settle(); CHK(fk_mount(td)); break;
    case 12: { static const char *const non[3] = { "\\f", "\\d", "" }; ULONG lock; fk_file h;
        for (j = 0; j < 3; j++) {       /* fichier, dossier, volume : deja ouvert, puis demande sans partage, et l'inverse */
            CHK(nt_open(td, non[j], FILE_READ_DATA | (j == 1 ? 0 : FILE_WRITE_DATA), FILE_OPEN, 0, 0, &f)); fk_share = 0; REF(nt_open(td, non[j], FILE_READ_DATA, FILE_OPEN, 0, 0, &g)); REF(nt_open(td, non[j], FILE_READ_DATA | DELETE, FILE_OPEN, 0, 0, &g)); fk_share = 7; nt_close(&f);
            fk_share = 0; st = nt_open(td, non[j], FILE_READ_DATA, FILE_OPEN, 0, 0, &f); fk_share = 7; if (st) { if (j != 2) die("ouverture seule : %08x", st); continue; } REF(nt_open(td, non[j], FILE_READ_DATA, FILE_OPEN, 0, 0, &g)); nt_close(&f);
        }
        CHK(nt_open(td, "\\f", FILE_READ_DATA, FILE_OPEN, 0, 0, &f)); fk_share = 0; REF(nt_open(td, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &g)); fk_share = 7; nt_close(&f);     /* volume seul alors qu'un fichier est ouvert */
        CHK(nt_open(td, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &h)); for (lock = 0; (st = nt_fsctl(&h, FSCTL_LOCK_VOLUME, 0, 0, 0, 0, &got)) && lock < 3; lock++) settle(); CHK(st); REF(nt_open(td, "\\f", FILE_READ_DATA, FILE_OPEN, 0, 0, &g)); REF(nt_open(td, "", FILE_READ_DATA, FILE_OPEN, 0, 0, &g)); nt_close(&h);
        REF(nt_open(td, "\\d", DELETE, FILE_OPEN, FILE_DELETE_ON_CLOSE | FILE_DIRECTORY_FILE, 0, &g) ? 1 : (nt_close(&g), STATUS_DIRECTORY_NOT_EMPTY)); REF(nt_open(td, "\\f\\x", FILE_READ_DATA, FILE_OPEN, 0, 0, &g)); REF(nt_open(td, "\\a?b", FILE_READ_DATA, FILE_OPEN_IF, 0, 0, &g));
        ecrit("\\lire", FILE_OPEN_IF, 0, 100); { FILE_BASIC_INFORMATION bi; memset(&bi, 0, sizeof bi); bi.FileAttributes = FILE_ATTRIBUTE_READONLY; CHK(nt_open(td, "\\lire", FILE_WRITE_ATTRIBUTES, FILE_OPEN, 0, 0, &f)); CHK(nt_sinfo(&f, FileBasicInformation, &bi, sizeof bi, 0, FALSE)); REF(nt_open(td, "\\lire", FILE_WRITE_DATA, FILE_OPEN, 0, 0, &g)); REF(nt_open(td, "\\lire", FILE_WRITE_DATA, FILE_OVERWRITE_IF, 0, 0, &g)); bi.FileAttributes = FILE_ATTRIBUTE_NORMAL; CHK(nt_sinfo(&f, FileBasicInformation, &bi, sizeof bi, 0, FALSE)); nt_close(&f); } break; }
    default: CHK(nt_open(td, "\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &g)); motif(0, 60000); if (k == 11) { q[1] = (char)119; td->cut_mode = 3; td->cut = td->writes + 1 + i % 5; if (!nt_open(td, q, FILE_WRITE_DATA, FILE_OPEN_IF, 0, 0, &f)) { nt_write(&f, 0, ta, 60000, FALSE); if (i & 2) nt_flush(&f); nt_close(&f); } nt_write(&g, 0, ta, 60000, FALSE); if (i & 4) settle(); } else CHK(nt_write(&g, 0, ta, 60000, FALSE)); td->removed = TRUE; nt_pnp(td, IRP_MN_SURPRISE_REMOVAL); nt_close(&g); settle(); { PDEVICE_OBJECT dev = td->dev; UCHAR *z = td->data; fk_new_disk(td, z, size, td->sector); fk_free(dev->Vpb); IoDeleteDevice(dev);     /* Windows libere le VPB avec le disque */ td->hotplug = i & 1; td->ssd = TRUE; } CHK(fk_mount(td)); }
    if (i % 5 == 0) settle();
}
static void memoire(ULONG sector)
{
    const ULONGLONG size = 32 << 20; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static fk_disk disk; int k; ULONG i, n0, n1, z0, z1, usb, bad = 0;
    for (usb = 0; usb < 2; usb++) {
        big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size; if (fatx_format(&io, size, sector, 4096 / sector, 0, 0x7A)) die("memoire : formatage"); td = &disk; fk_new_disk(td, big_, size, sector); td->hotplug = (UCHAR)usb; td->ssd = TRUE; CHK(fk_mount(td));
        CHK(nt_open(td, "\\d", FILE_READ_DATA, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &tw)); nt_close(&tw); ecrit("\\f", FILE_CREATE, 0, 300000); ecrit("\\g", FILE_CREATE, 0, 300000); petits(1); settle();
        for (k = 0; k < 13; k++) for (i = 0; i < 20; i++) suite(k, i, size);
        for (k = 0; k < 13; k++) {
            for (i = 0; i < (k < 9 || k > 11 ? 100u : 30u); i++) suite(k, i, size); settle(); CHK(verrou(FALSE)); settle(); n0 = fk_blocks(&z0, FALSE);      /* le driver garde un temps les fichiers fermes, 128 au plus : le verrouillage les rend */ for (; i < (k < 9 || k > 11 ? 500u : 100u); i++) suite(k, i, size); settle(); CHK(verrou(FALSE)); settle(); n1 = fk_blocks(&z1, TRUE);
            if (n1 > n0 || z1 > z0) { bad++; out("  memoire, %s, %s : %u blocs puis %u, %u octets puis %u\n", usb ? "suppression rapide" : "disque interne", suites[k], n0, n1, z0, z1); }
        }
        settle(); CHK(partir()); td->removed = TRUE; settle(); { static fatx_vol fv; fatx_report r; memset(&r, 0, sizeof r); if (fatx_mount(&fv, &io, size, sector, 0) || fatx_check(&fv, 0, &r) || r.severe) die("memoire : volume abime"); fatx_unmount(&fv); } VirtualFree(big_, 0, 0x8000);
    }
    if (bad) die("memoire : %u suites sur 26 grossissent", bad); out("memoire pendant l'usage : 13 suites, 500 tours (100 pour les montages), disque interne et suppression rapide, aucun bloc ni octet de plus\n");
}
/* disque debranche puis rebranche sans perdre son courant : le montage lit ce que son cache a encore, puis le courant se coupe.
   La reprise ne doit rien ecrire qui s'appuie sur ce cache. p : ecriture ou le premier branchement s'arrete ; c : le second */
static void reprise(ULONG sector)
{
    const ULONGLONG size = 32 << 20; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; UCHAR *ref; static fk_disk disk[3]; ULONG p, c, i, usb, refus, tests = 0, bad = 0, plein = 0; fk_file f;
    ref = VirtualAlloc(0, size, 0x3000, 4); big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size; if (fatx_format(&io, size, sector, 4096 / sector, 0, 0x7B)) die("reprise : formatage");
    td = &disk[0]; fk_new_disk(td, big_, size, sector); CHK(fk_mount(td)); CHK(nt_open(td, "\\d", FILE_READ_DATA, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f)); nt_close(&f); petits(1); ecrit("\\temoin", FILE_CREATE, 0, 100000); settle(); CHK(partir()); td->removed = TRUE; settle(); memcpy(ref, big_, size);
    for (usb = 0; usb < 2; usb++) for (refus = 0; refus < 2; refus++) for (p = 2; p < 60; p += 5) for (c = 1; c < 40; c += c < 12 ? 1 : 5) {
        const char *why = 0; NTSTATUS st; fk_write *v, *v0; ULONG nv, capv; memcpy(big_, ref, size); td = &disk[0]; fk_new_disk(td, big_, size, sector); td->hotplug = (UCHAR)usb; CHK(fk_mount(td)); td->volatile_cache = TRUE; tests++;
        td->cut_mode = 1; td->cut = td->writes + p; if (refus) { td->cut_mode = 5; td->cut = td->writes + 3; }
        for (i = 0; i < 12 && !td->removed; i++) { char q[8] = "\\d\\a"; q[4] = (char)('a' + i); q[5] = 0; if (!nt_open(td, q, FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)) { nt_write(&f, 0, ta, 9000 * i + 1, FALSE); nt_close(&f); } if (i % 3 == 1) { q[1] = 'd'; q[3] = 'p'; q[4] = '0'; q[5] = (char)('0' + i / 10); q[6] = (char)('0' + i % 10); q[7] = 0; if (!nt_open(td, q, DELETE, FILE_OPEN, 0, 0, &f)) { FILE_DISPOSITION_INFORMATION di; di.DeleteFile = TRUE; nt_sinfo(&f, FileDispositionInformation, &di, sizeof di, 0, FALSE); nt_close(&f); } } if (i % 4 == 3) { fk_timers(); fk_pump(); if (refus && !td->cut) { td->cut_mode = 1; td->cut = td->writes + p; } } }
        v = td->v; v0 = td->v0; nv = td->nv; capv = td->capv; td->v = td->v0 = 0; td->nv = td->capv = 0; if (nv) plein++; td->removed = TRUE; partir(); settle();
        /* second branchement : meme cache */
        td = &disk[1]; fk_new_disk(td, big_, size, sector); td->hotplug = (UCHAR)usb; td->volatile_cache = TRUE; td->v = v; td->v0 = v0; td->nv = nv; td->capv = capv; td->cut_mode = 1; td->cut = c;
        st = fk_mount(td); if (!st) { if (p & 1 && !nt_open(td, "\\d\\p051", DELETE | FILE_READ_ATTRIBUTES, FILE_OPEN, 0, 0, &f)) { nt_rename(td, &f, "\\d\\change", FALSE); nt_close(&f); fk_timers(); fk_pump(); }     /* sans rien allouer */
            if (!nt_open(td, "\\d\\apres", FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)) { nt_write(&f, 0, ta, 20000, FALSE); nt_close(&f); } if (!nt_open(td, "\\d\\p050", DELETE | FILE_READ_ATTRIBUTES, FILE_OPEN, 0, 0, &f)) { nt_rename(td, &f, "\\bouge", FALSE); nt_close(&f); } fk_timers(); fk_pump(); }
        fk_cache_lose(td, c * 97 + p); td->removed = TRUE; if (!st) partir(); settle();
        td = &disk[2]; fk_new_disk(td, big_, size, sector); CHK(fk_mount(td)); if (garde("\\temoin") != 100000) why = "fichier ancien"; if (nt_open(td, "\\d\\p150", FILE_READ_DATA, FILE_OPEN, 0, 0, &f)) why = "fichier ancien perdu"; else nt_close(&f);
        settle(); CHK(partir()); td->removed = TRUE; settle(); { static fatx_vol fv; fatx_report r; memset(&r, 0, sizeof r); if (fatx_mount(&fv, &io, size, sector, 0) || fatx_check(&fv, 0, &r) || r.severe) why = "volume abime"; else fatx_unmount(&fv); }
        if (why && bad++ < 10) out("  reprise, usb %u, refus %u, coupures %u puis %u : %s\n", usb, refus, p, c, why);
    }
    VirtualFree(big_, 0, 0x8000); VirtualFree(ref, 0, 0x8000); if (bad) die("reprise : %u cas faux sur %u", bad, tests); out("rebranche sans perte de courant, puis coupure : %u cas, dont %u avec un cache plein au montage, volume valide\n", tests, plein);
}
/* un autre programme (antivirus, indexation) ouvre et ferme le fichier entre sa creation et son ecriture : rien de plus ne part sur le disque */
static void tiers(ULONG sector)
{
    const ULONGLONG size = 32 << 20; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static fk_disk disk; ULONG k, i, got, cw[3], cf[3], cr[3]; fk_file f, g; char q[8] = "\\d\\a00";
    big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size; if (fatx_format(&io, size, sector, 4096 / sector, 0, 0x7C)) die("tiers : formatage"); td = &disk; fk_new_disk(td, big_, size, sector); td->hotplug = 1; CHK(fk_mount(td)); CHK(nt_open(td, "\\d", FILE_READ_DATA, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f)); nt_close(&f); ecrit("\\d\\premier", FILE_CREATE, 0, 5000); settle();
    for (k = 0; k < 3; k++) {       /* 0 seul ; 1 ouvert et ferme par un autre avant l'ecriture ; 2 ouvert, lu et ferme apres */
        q[3] = (char)('a' + k); cw[k] = td->writes; cf[k] = td->flushes; cr[k] = td->devctl;
        for (i = 0; i < 20; i++) { q[4] = (char)('0' + i / 10); q[5] = (char)('0' + i % 10); CHK(nt_open(td, q, FILE_READ_DATA | FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); if (k == 1) { CHK(nt_open(td, q, FILE_READ_DATA, FILE_OPEN, 0, 0, &g)); nt_close(&g); } CHK(nt_write(&f, 0, ta, 3000, FALSE)); nt_close(&f); if (k == 2) { CHK(nt_open(td, q, FILE_READ_DATA, FILE_OPEN, 0, 0, &g)); CHK(nt_read(&g, 0, b, 3000, FALSE, &got)); nt_close(&g); } }
        cw[k] = td->writes - cw[k]; cf[k] = td->flushes - cf[k]; cr[k] = td->devctl - cr[k]; settle();
    }
    out("20 petits fichiers en suppression rapide : %u ecritures et %u vidages seul, %u et %u ouverts entre-temps, %u et %u relus ; demandes au disque %u, %u, %u\n", cw[0], cf[0], cw[1], cf[1], cw[2], cf[2], cr[0], cr[1], cr[2]);
    if (cw[1] != cw[0] || cw[2] != cw[0] || cf[1] != cf[0] || cf[2] != cf[0] || cr[0] || cr[1] || cr[2]) die("tiers : une ouverture sans modification ecrit ou interroge le disque");
    CHK(partir()); td->removed = TRUE; settle(); VirtualFree(big_, 0, 0x8000);
}
/* volume chiffre dont le disque est debranche pendant que tout part a la fois : fichier recree, clusters rendus, noms, donnees, TRIM (chiffre.ps1) */
static void coffre(ULONG sector)
{
    const ULONGLONG size = 32 << 20; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; UCHAR *ref; static fk_disk disk[2]; ULONG c, i, usb, vide, tests = 0, bad = 0; fk_file f, g; UCHAR dir[2048]; ULONG got; NTSTATUS st;
    ref = VirtualAlloc(0, size, 0x3000, 4); big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size; if (fatx_format(&io, size, sector, 4096 / sector, 0, 0x7D)) die("coffre : formatage");
    td = &disk[0]; fk_new_disk(td, big_, size, sector); td->ssd = 1; CHK(fk_mount(td)); CHK(nt_open(td, "\\d", FILE_READ_DATA, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f)); nt_close(&f); petits(1); ecrit("\\temoin", FILE_CREATE, 0, 100000); ecrit("\\ouvert", FILE_CREATE, 0, 300000); settle(); CHK(partir()); td->removed = TRUE; settle(); memcpy(ref, big_, size);
    for (usb = 0; usb < 2; usb++) for (vide = 0; vide < 3; vide++) for (c = 0; c < 40; c++) {
        const char *why = 0; memcpy(big_, ref, size); td = &disk[0]; fk_new_disk(td, big_, size, sector); td->ssd = 1; td->hotplug = (UCHAR)usb; CHK(fk_mount(td)); tests++;
        if (c) { td->cut_mode = 6; td->cut = td->writes + c; }
        if (!nt_open(td, "\\ouvert", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OVERWRITE_IF, 0, 0, &f)) {
            nt_write(&f, 0, ta, 100000, FALSE); nt_write(&f, 100000, ta, 100000, FALSE); nt_write(&f, 200000, ta, 100000, FALSE); nt_flush(&f); nt_write(&f, 300000, ta, 100000, FALSE); if (!c) td->gone = TRUE;
            for (i = 0; i < vide; i++) { fk_timers(); fk_pump(); while (fk_lazy_write(c + i)); fk_pump(); }
            td->gone = TRUE; for (i = 0; i < 3; i++) { fk_timers(); fk_pump(); while (i == 1 && fk_lazy_write(c)); fk_pump(); }
            if (!nt_open(td, "\\", FILE_READ_DATA, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &g)) { nt_dir(&g, "*", TRUE, dir, sizeof dir, &got); nt_close(&g); }
            st = nt_flush(&f); if (!st) why = "vidage reussi sans disque"; nt_close(&f); fk_timers(); fk_pump();
        }
        td->gone = TRUE; if (nt_open(td, "", FILE_READ_DATA, FILE_OPEN, 0, 0, &g)) why = "volume pas ouvert"; else { nt_fsctl(&g, FSCTL_LOCK_VOLUME, 0, 0, 0, 0, 0); if (nt_fsctl(&g, FSCTL_DISMOUNT_VOLUME, 0, 0, 0, 0, 0)) why = "demontage refuse"; nt_close(&g); } fk_timers(); fk_pump(); td->removed = TRUE; settle();
        td = &disk[1]; fk_new_disk(td, big_, size, sector); CHK(fk_mount(td)); if (garde("\\temoin") != 100000) why = "fichier ancien"; settle(); CHK(partir()); td->removed = TRUE; settle();
        { static fatx_vol fv; fatx_report r; memset(&r, 0, sizeof r); if (fatx_mount(&fv, &io, size, sector, 0) || fatx_check(&fv, 0, &r) || r.severe) why = "volume abime"; else fatx_unmount(&fv); }
        if (why && bad++ < 10) out("  coffre, usb %u, minuteries %u, coupure %u : %s\n", usb, vide, c, why);
    }
    VirtualFree(big_, 0, 0x8000); VirtualFree(ref, 0, 0x8000); if (bad) die("coffre : %u cas faux sur %u", bad, tests); out("volume chiffre dont le disque part pendant une ecriture : %u cas\n", tests);
}
/* \a raccourci, \b prend les clusters rendus (le volume est plein), \a supprime, \c prend le reste : aucun cluster rendu deux fois, avant comme apres un point de reprise, avec TRIM, puis apres un nouveau montage */
static void repris(ULONG sector)
{
    const ULONGLONG size = 3 << 20; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; UCHAR *ref; static fk_disk disk[2]; fk_file f; ULONG k, how, tests = 0, total, n, i, la, lp, c; FILE_END_OF_FILE_INFORMATION ei; FILE_ALLOCATION_INFORMATION ai; static fatx_vol fv; fatx_report r; fatx_geom g; static UCHAR de[5000]; ULONG pris = 0;
    if (fatx_geometry(size, sector, 16384 / sector, &g)) die("repris : geometrie"); ref = VirtualAlloc(0, size, 0x3000, 4); big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size; dneuf = 0; if (fatx_format(&io, size, sector, 16384 / sector, 0, 0x7E)) die("repris : formatage"); memcpy(ref, big_, size);
    for (how = 0; how < 5; how++) for (k = 0; k < 128; k++) {       /* k : 1, 2, 4 point de reprise apres chaque etape ; 8 SSD ; 16 suppression rapide ; 32 \a reste ouvert jusqu'a sa suppression ; 64 \a en morceaux */
        memcpy(big_, ref, size); td = &disk[0]; fk_new_disk(td, big_, size, sector); td->ssd = (UCHAR)!!(k & 8); td->hotplug = (UCHAR)!!(k & 16); CHK(fk_mount(td)); tests++; total = libre(); la = how == 1 ? 0 : how == 2 ? 5000 : 20000;
        if (k & 64) for (i = 0; i < 20; i++) { ecrit("\\a", i ? FILE_OPEN : FILE_CREATE, i * 16384, 16384); ecrit("\\p", i ? FILE_OPEN : FILE_CREATE, i * 16384, 16384); } else ecrit("\\a", FILE_CREATE, 0, 20 * 16384);
        n = libre(); CHK(nt_open(td, "\\p", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN_IF, 0, 0, &f)); grainde("\\p"); lp = k & 64 ? 20 : 0; for (i = 0; i < n; i++) { motif((lp + i) * 16384, 16384); CHK(nt_write(&f, (ULONGLONG)(lp + i) * 16384, ta, 16384, FALSE)); } lp += n; nt_close(&f); settle(); if (libre()) die("repris : volume pas plein");
        memset(de, 0, sizeof de); if (fatx_mount(&fv, &io, size, sector, 0)) die("repris : lecture"); { fatx_node q; if (fatx_lookup(&fv, "/a", &q)) die("repris : a"); for (c = q.first; c && c < sizeof de && c <= g.clusters; c = g.entry_size == 2 ? *(USHORT *)(big_ + 4096 + 2 * c) : *(ULONG *)(big_ + 4096 + 4 * c)) de[c] = 1; } fatx_unmount(&fv);
        /* raccourcir */
        CHK(nt_open(td, "\\a", FILE_READ_DATA | FILE_WRITE_DATA | DELETE, how == 2 ? FILE_OVERWRITE : FILE_OPEN, 0, 0, &f)); grainde("\\a"); ei.EndOfFile.QuadPart = la; ai.AllocationSize.QuadPart = la;
        if (how == 2) { motif(0, la); CHK(nt_write(&f, 0, ta, la, FALSE)); } else if (how == 3) CHK(nt_sinfo(&f, FileAllocationInformation, &ai, sizeof ai, 0, FALSE)); else CHK(nt_sinfo(&f, FileEndOfFileInformation, &ei, sizeof ei, 0, FALSE));
        if (how == 4) { motif(la, 30000); CHK(nt_write(&f, la, ta, 30000, FALSE)); CHK(nt_sinfo(&f, FileEndOfFileInformation, &ei, sizeof ei, 0, FALSE)); }       /* rallonge puis raccourci encore */
        if (k & 32) CHK(nt_sinfo(&f, FileAllocationInformation, &ai, sizeof ai, 0, FALSE)); else nt_close(&f); if (k & 1) settle();       /* ouvert : la fin du fichier ne rend ses clusters qu'a la fermeture, comme FAT32 */ n = 20 - (la + 16383) / 16384;
        ecrit("\\b", FILE_CREATE, 0, n * 16384); if (k & 2) settle(); if (garde("\\b") != n * 16384) die("repris : b");
        if (k & 32) { FILE_DISPOSITION_INFORMATION di; di.DeleteFile = TRUE; CHK(nt_sinfo(&f, FileDispositionInformation, &di, sizeof di, 0, FALSE)); nt_close(&f); } else { if (garde("\\a") != la) die("repris : a raccourci"); efface("\\a"); } if (k & 4) settle();
        if (garde("\\b") != n * 16384) die("repris : b apres la suppression");
        if (20 - n) ecrit("\\c", FILE_CREATE, 0, (20 - n) * 16384); settle(); if (libre()) die("repris, cas %u %u : %u clusters libres de trop", how, k, libre());
        if (garde("\\b") != n * 16384 || (20 - n && garde("\\c") != (20 - n) * 16384) || garde("\\p") != (LONGLONG)lp * 16384) die("repris : contenu"); CHK(partir()); td->removed = TRUE; settle();
        memset(&r, 0, sizeof r); if (fatx_mount(&fv, &io, size, sector, 0) || fatx_check(&fv, 0, &r) || r.severe || r.benign) die("repris, cas %u %u : volume abime, %u et %u", how, k, r.severe, r.benign); { fatx_node q; if (fatx_lookup(&fv, "/b", &q)) die("repris : b"); for (c = q.first; c && c <= g.clusters; c = g.entry_size == 2 ? *(USHORT *)(big_ + 4096 + 2 * c) : *(ULONG *)(big_ + 4096 + 4 * c)) pris += de[c]; } fatx_unmount(&fv);
        td = &disk[1]; fk_new_disk(td, big_, size, sector); CHK(fk_mount(td)); if (garde("\\b") != n * 16384 || garde("\\a") != -1 || garde("\\p") != (LONGLONG)lp * 16384) die("repris, cas %u %u : apres remontage", how, k); efface("\\b"); efface("\\p"); if (20 - n) efface("\\c"); settle(); if (libre() != total) die("repris, cas %u %u : %u libres au lieu de %u", how, k, libre(), total); CHK(partir()); td->removed = TRUE; settle();
    }
    VirtualFree(big_, 0, 0x8000); VirtualFree(ref, 0, 0x8000); out("fichier raccourci, clusters repris, puis supprime : %u cas, %u clusters repris, aucun rendu deux fois\n", tests, pris);
}
/* volume plein, de 0 a quelques clusters libres : dossiers et fichiers crees, dossiers agrandis, fichiers allonges, effaces. Un refus ne change rien ; rien ne perd son
   contenu ; chaque fichier a juste les clusters de sa taille. \plein prend la place, et rend ou reprend un cluster de temps en temps */
#define PN 700
static struct { char p[40]; UCHAR dir, la; short pere; ULONG z; } pe[PN];
static ULONG pz, ph; static ULONG pr(ULONG n) { ph = ph * 1664525 + 1013904223; return (ph >> 12) % n; }
static void plein_lu(ULONG i) { static UCHAR r[65536]; fk_file f; FILE_STANDARD_INFORMATION si; ULONG k, got; CHK(nt_open(td, pe[i].p, pe[i].dir ? FILE_LIST_DIRECTORY : FILE_READ_DATA, FILE_OPEN, pe[i].dir ? FILE_DIRECTORY_FILE : 0, 0, &f));
    if (!pe[i].dir) { CHK(nt_qinfo(&f, FileStandardInformation, &si, sizeof si, 0)); if (si.EndOfFile.QuadPart != pe[i].z) die("plein : %s, taille %d au lieu de %u", pe[i].p, (int)si.EndOfFile.QuadPart, pe[i].z); grain = i * 0x9e3779b1u; for (k = 0; k < pe[i].z; k += got) { CHK(nt_read(&f, k, r, 65536, FALSE, &got)); motif(k, got); if (memcmp(r, ta, got)) die("plein : contenu de %s change a %u", pe[i].p, k); } } nt_close(&f); }
static void plein(ULONG sector)
{
    const ULONGLONG size = 3 << 20; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static fk_disk disk[2]; UCHAR *ref; ULONG conf, cas, op, i, k, n, refus[3] = { 0 }, faits = 0, tests = 0, c, l, serres = 0; fk_file f; NTSTATUS st; static fatx_vol fv; fatx_report r; fatx_node q;
    ref = VirtualAlloc(0, size, 0x3000, 4); big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size;
    for (conf = 0; conf < 4; conf++) { pz = conf & 1 ? sector : 16384; if (fatx_format(&io, size, sector, pz / sector, conf >> 1, 0x7D)) die("plein : formatage"); memcpy(ref, big_, size);
      for (cas = 0; cas < 100; cas++) {
        memcpy(big_, ref, size); td = &disk[0]; fk_new_disk(td, big_, size, sector); td->hotplug = (UCHAR)(cas & 1); CHK(fk_mount(td)); tests++; ph = conf * 1000 + cas; memset(pe, 0, sizeof pe);
        /* 0 : \plein ; 1 : \d, dont le dernier cluster est juste plein ; 2 : \e, vide */
        strcpy(pe[0].p, "\\plein"); strcpy(pe[1].p, "\\d"); strcpy(pe[2].p, "\\e"); pe[0].la = pe[1].la = pe[2].la = pe[1].dir = pe[2].dir = 1; pe[0].pere = pe[1].pere = pe[2].pere = -1; n = 3;
        for (i = 1; i < 3; i++) { CHK(nt_open(td, pe[i].p, FILE_LIST_DIRECTORY, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f)); nt_close(&f); }
        for (i = 0; i < pz / 64; i++, n++) { strcpy(pe[n].p, "\\d\\f000"); pe[n].p[4] += (char)(i / 100); pe[n].p[5] += (char)(i / 10 % 10); pe[n].p[6] += (char)(i % 10); pe[n].la = 1; pe[n].pere = 1; CHK(nt_open(td, pe[n].p, FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); nt_close(&f); }
        l = libre() - cas % 5; CHK(nt_open(td, pe[0].p, FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); grain = 0; for (; pe[0].z < l * pz; pe[0].z += k) { k = min(1 << 19, l * pz - pe[0].z); motif(pe[0].z, k); CHK(nt_write(&f, pe[0].z, ta, k, FALSE)); } nt_close(&f); if (cas & 2) settle(); if (libre() != cas % 5) die("plein : %u clusters libres", libre());
        for (op = 0; op < 70; op++) {
            ULONG avant = libre(), quoi = pr(16); if (!avant) serres++;
            if (quoi < 8 && n < PN) {                                            /* dossier (moitie) ou fichier, dans un dossier existant ou a la racine */
                int pere = -1; for (k = 0; k < 20; k++) { i = pr(n); if (pe[i].la && pe[i].dir && strlen(pe[i].p) < 24) { pere = (int)i; break; } } if (pr(4) == 0) pere = 1; if (pr(8) == 0) pere = -1;
                strcpy(pe[n].p, pere < 0 ? "" : pe[pere].p); l = (ULONG)strlen(pe[n].p); strcpy(pe[n].p + l, "\\n000"); pe[n].p[l + 2] += (char)(n / 100); pe[n].p[l + 3] += (char)(n / 10 % 10); pe[n].p[l + 4] += (char)(n % 10); pe[n].dir = (UCHAR)(quoi & 1); pe[n].pere = (short)pere; pe[n].z = 0;
                st = nt_open(td, pe[n].p, pe[n].dir ? FILE_LIST_DIRECTORY : FILE_WRITE_DATA, FILE_CREATE, pe[n].dir ? FILE_DIRECTORY_FILE : FILE_NON_DIRECTORY_FILE, 0, &f);
                if (!st) { nt_close(&f); pe[n].la = 1; faits++; if (pe[n].dir && !avant) die("plein : dossier cree sans cluster libre"); if (pe[n].dir && libre() >= avant) die("plein : dossier sans cluster"); n++; }
                else { if (st != STATUS_DISK_FULL) die("plein : creation refusee par %08x", st); refus[pe[n].dir]++; if (avant > 1 || (avant && !pe[n].dir)) die("plein : creation refusee avec %u clusters libres", avant); if (nt_open(td, pe[n].p, FILE_READ_ATTRIBUTES, FILE_OPEN, 0, 0, &f) != STATUS_OBJECT_NAME_NOT_FOUND) die("plein : %s reste apres un refus", pe[n].p); }
            } else if (quoi < 13) {                                              /* allonger un fichier : tout, ou rien */
                for (k = 0; k < 40; k++) { i = 1 + pr(n - 1); if (pe[i].la && !pe[i].dir) break; } if (k == 40) continue; l = 1 + pr((avant + 2) * pz); CHK(nt_open(td, pe[i].p, FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, pr(3) ? 0 : FILE_WRITE_THROUGH, 0, &f)); grain = i * 0x9e3779b1u;
                { ULONG mange = (pe[i].z + l + pz - 1) / pz - (pe[i].z + pz - 1) / pz, d = pe[i].z & 3; motif(pe[i].z - d, l + d + 3); st = nt_write(&f, pe[i].z, ta + d, l, FALSE); if (st && st != STATUS_DISK_FULL) die("plein : ecriture %08x", st); if (!st != (mange <= avant)) die("plein : %u clusters demandes, %u libres, %08x", mange, avant, st);
                  if (!st) { pe[i].z += l; faits++; } else { refus[2]++; if (libre() != avant) die("plein : ecriture refusee, %u clusters libres au lieu de %u", libre(), avant); } nt_close(&f); if (libre() != avant - (st ? 0 : mange)) die("plein : apres la fermeture, %u clusters libres, avant %u, demandes %u, %08x", libre(), avant, mange, st); }
            } else if (quoi < 14) {                                              /* \plein rend un ou deux clusters */
                FILE_END_OF_FILE_INFORMATION ei; if (avant > 4) continue; ei.EndOfFile.QuadPart = pe[0].z -= (1 + pr(2)) * pz; CHK(nt_open(td, pe[0].p, FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); CHK(nt_sinfo(&f, FileEndOfFileInformation, &ei, sizeof ei, 0, FALSE)); nt_close(&f);
            } else if (quoi < 15) {                                              /* \plein reprend tout */
                CHK(nt_open(td, pe[0].p, FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); grain = 0; motif(pe[0].z, avant * pz + pz); if (nt_write(&f, pe[0].z, ta, (avant + 1) * pz, FALSE) != STATUS_DISK_FULL) die("plein : trop ecrit"); if (avant) CHK(nt_write(&f, pe[0].z, ta, avant * pz, FALSE)); pe[0].z += avant * pz; nt_close(&f); if (libre()) die("plein : pas plein");
            } else { for (k = 0; k < 40; k++) { ULONG j; i = 3 + pr(n - 3); if (!pe[i].la) continue; for (j = 0; j < n; j++) if (pe[j].la && pe[j].pere == (short)i) break; if (j == n) break; } if (k < 40) { efface(pe[i].p); pe[i].la = 0; } }
            if (pr(6) == 0) settle();
        }
        for (i = 0; i < n; i++) if (pe[i].la) plein_lu(i);
        settle(); k = libre(); CHK(partir()); td->removed = TRUE; settle();
        memset(&r, 0, sizeof r); if (fatx_mount(&fv, &io, size, sector, 0) || fatx_check(&fv, 0, &r) || r.severe || r.benign || r.lost_clusters) die("plein, %u %u : volume abime, %u graves, %u benins, %u perdus", conf, cas, r.severe, r.benign, r.lost_clusters);
        for (i = 0; i < n; i++) if (pe[i].la) { char p[40]; for (l = 0; (p[l] = pe[i].p[l] == '\\' ? '/' : pe[i].p[l]) != 0; l++) ; if (fatx_lookup(&fv, p, &q)) die("plein : %s absent", p); if (pe[i].dir) { if (!q.first) die("plein : dossier %s sans cluster", p); continue; } if (q.size != pe[i].z) die("plein : %s, taille sur le disque", p);
            for (l = 0, c = q.first; c && c <= fv.g.clusters; l++) { const UCHAR *e = big_ + 4096 + fv.g.entry_size * c; c = fv.g.entry_size == 2 ? (conf >> 1 ? e[0] << 8 | e[1] : *(USHORT *)e) : (conf >> 1 ? _byteswap_ulong(*(ULONG *)e) : *(ULONG *)e); } if (l != (q.size + pz - 1) / pz) die("plein : %s, %u clusters pour %u octets", p, l, q.size); }
        fatx_unmount(&fv); td = &disk[1]; fk_new_disk(td, big_, size, sector); CHK(fk_mount(td)); for (i = 0; i < n; i++) if (pe[i].la) plein_lu(i); if (libre() != k) die("plein : %u clusters libres apres remontage, %u avant", libre(), k); CHK(partir()); td->removed = TRUE; settle();
      } }
    VirtualFree(big_, 0, 0x8000); VirtualFree(ref, 0, 0x8000); out("volume plein : %u cas, %u operations sans cluster libre, %u faites, refus : %u fichiers, %u dossiers, %u ecritures ; rien de perdu, aucun cluster de trop\n", tests, serres, faits, refus[0], refus[1], refus[2]);
}
/* place promise : ce que le cache a accepte, et la taille ou la place demandees d'avance, tiennent encore quand des dossiers ont pris tout le reste avant la premiere ecriture sur
   le disque. Huit fichiers de cinq clusters : 0, 1 ecrits ; 2, 3 taille demandee, debut ecrit, puis la fin ; 4, 5 taille demandee, tout ecrit ensuite ; 6, 7 place demandee, allonges ensuite */
static void promis(ULONG sector)
{
    const ULONGLONG size = 3 << 20; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static fk_disk disk[2]; fk_file f[8], g; ULONG cas, i, k, n, pris = 0, l, got; NTSTATUS st; static fatx_vol fv; fatx_report r; char p[10] = "\\c0", q[10]; FILE_END_OF_FILE_INFORMATION ei; FILE_ALLOCATION_INFORMATION ai;
    big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size;
    for (cas = 0; cas < 32; cas++) {       /* 1 XTAF ; 2 clusters d'un secteur ; 4 suppression rapide ; 8 SSD dont les clusters viennent d'etre rendus ; 16 descripteurs fermes avant la fin */
        pz = cas & 2 ? sector : 16384; l = 5 * pz; if (fatx_format(&io, size, sector, pz / sector, cas & 1, 0x7C)) die("promis : formatage"); td = &disk[0]; fk_new_disk(td, big_, size, sector); td->hotplug = (UCHAR)!!(cas & 4); td->ssd = (UCHAR)!!(cas & 8); CHK(fk_mount(td));
        CHK(nt_open(td, "\\d", FILE_LIST_DIRECTORY, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &g)); nt_close(&g); CHK(nt_open(td, "\\plein", FILE_WRITE_DATA, FILE_CREATE, 0, 0, &g)); grain = 0; for (i = 0, n = (libre() - 100) * pz; i < n; i += k) { k = min(1 << 19, n - i); motif(i, k); CHK(nt_write(&g, i, ta, k, FALSE)); } nt_close(&g); settle();
        if (cas & 8) { ei.EndOfFile.QuadPart = n - 60 * pz; CHK(nt_open(td, "\\plein", FILE_WRITE_DATA, FILE_OPEN, 0, 0, &g)); CHK(nt_sinfo(&g, FileEndOfFileInformation, &ei, sizeof ei, 0, FALSE)); nt_close(&g); n -= 60 * pz; }
        ei.EndOfFile.QuadPart = ai.AllocationSize.QuadPart = l;
        for (i = 0; i < 8; i++) { p[2] = (char)('0' + i); CHK(nt_open(td, p, FILE_READ_DATA | FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f[i])); grain = i + 1; motif(0, l); if (i < 2) CHK(nt_write(&f[i], 0, ta, l, FALSE)); else if (i < 6) CHK(nt_sinfo(&f[i], FileEndOfFileInformation, &ei, sizeof ei, 0, FALSE)); else CHK(nt_sinfo(&f[i], FileAllocationInformation, &ai, sizeof ai, 0, FALSE));
            if (i == 2 || i == 3) CHK(nt_write(&f[i], 0, ta, 1000, FALSE)); if ((cas & 16) && i < 6) { nt_close(&f[i]); CHK(nt_open(td, p, FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f[i])); } }
        for (k = 0; k < 400; k++) { strcpy(q, "\\d\\n000"); q[4] += (char)(k / 100); q[5] += (char)(k / 10 % 10); q[6] += (char)(k % 10); st = nt_open(td, q, FILE_LIST_DIRECTORY, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &g); if (st == STATUS_DISK_FULL) break; CHK(st); nt_close(&g); pris++; } if (k == 400 || libre()) die("promis, cas %u : pas plein, %u clusters libres", cas, libre());
        for (i = 2; i < 8; i++) { grain = i + 1; motif(0, l); k = i < 4 ? 1000 : 0; st = nt_write(&f[i], k, ta + k, l - k, FALSE); if (st) die("promis, cas %u, fichier %u : ecriture refusee par %08x dans une place deja accordee", cas, i, st); }
        for (i = 0; i < 8; i++) nt_close(&f[i]); settle(); CHK(partir()); td->removed = TRUE; settle();
        memset(&r, 0, sizeof r); if (fatx_mount(&fv, &io, size, sector, 0) || fatx_check(&fv, 0, &r) || r.severe || r.benign || r.lost_clusters) die("promis, cas %u : volume abime, %u et %u", cas, r.severe, r.benign); fatx_unmount(&fv);
        td = &disk[1]; fk_new_disk(td, big_, size, sector); CHK(fk_mount(td)); for (i = 0; i < 9; i++) { static UCHAR u[65536]; ULONG z = i < 8 ? l : n; p[2] = (char)('0' + i); CHK(nt_open(td, i < 8 ? p : "\\plein", FILE_READ_DATA, FILE_OPEN, 0, 0, &g)); grain = i < 8 ? i + 1 : 0; for (k = 0; k < z; k += got) { CHK(nt_read(&g, k, u, 65536, FALSE, &got)); motif(k, got); if (!got || memcmp(u, ta, got)) die("promis, cas %u : fichier %u faux a %u", cas, i, k); } nt_close(&g); } CHK(partir()); td->removed = TRUE; settle();
    }
    VirtualFree(big_, 0, 0x8000); out("place promise : %u cas, %u dossiers crees avant l'ecriture sur le disque, rien de perdu\n", cas, pris);
}
/* un disque virtuel ne rend que des blocs entiers, souvent de 32 Mio, couverts par une seule etendue ; partition a 1 Mio, volume 128 Kio plus loin, comme sous VeraCrypt */
static ULONG entiers; static void compter(fk_disk *k, ULONGLONG o, ULONGLONG l) { ULONGLONG a = o + 0x120000, e = a + l; const ULONGLONG t = 32 << 20; for (a = (a + t - 1) / t * t; a + t <= e; a += t) entiers++; }
static void blocs(ULONG sector)
{
    const ULONGLONG size = 160 << 20; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static fk_disk disk; big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size; if (fatx_format(&io, size, sector, 16384 / sector, 0, 0x7A)) die("blocs : formatage"); td = &disk; fk_new_disk(td, big_, size, sector); td->ssd = TRUE; CHK(fk_mount(td));
    CHK(remplir("\\garde", 1500)); CHK(remplir("\\plein", libre())); settle(); td->on_trim = compter; td->trimmed = entiers = 0; efface("\\plein"); settle(); settle(); if (td->trimmed < 130 << 20 || entiers < 2) die("TRIM : %u Mio, %u blocs entiers", (ULONG)(td->trimmed >> 20), entiers);
    relire("\\garde", 1500); CHK(partir()); td->removed = TRUE; settle(); VirtualFree(big_, 0, 0x8000); out("TRIM : %u blocs entiers de 32 Mio rendus sur 4\n", entiers);
}
/* ouvertures refusees, noms tous differents, volume toujours monte et jamais verrouille : rien ne doit rester en attendant le demontage */
/* le support d'un lecteur est remplace pendant que des ecritures attendent : noms, table, taille tardive, contenu, journal.
   Rien ne doit arriver sur le nouveau : autre volume, copie du meme volume (meme numero de serie) ou meme carte modifiee ailleurs.
   Le meme support remis tel quel garde tout. Et FSCTL_INVALIDATE_VOLUMES : l'ancien montage n'ecrit plus rien. */
/* la lecture d'un fichier du nouveau volume y note sa date d'acces : une seule entree, quatre octets */
static BOOLEAN pareils(UCHAR *x, UCHAR *y, ULONGLONG n) { ULONGLONG q; ULONG m = 0; if (!memcmp(x, y, n)) return TRUE; for (q = 0; q < n; q += 64) if (memcmp(x + q, y + q, 64) && (memcmp(x + q, y + q, 60) || m++)) return FALSE; return TRUE; }
enum { AUTRE, COPIE_TABLE, COPIE_NOM, COPIE_JOURNAL, PAREIL, INVALIDE };
static void remplace(ULONG sector)
{
    static const char *const quoi[6] = { "autre volume", "copie, un fichier de plus", "copie, un nom change", "copie qui a servi sous Windows", "meme support", "volumes invalides" };
    const ULONGLONG size = 32 << 20; static fk_disk disk[96]; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static fxj j; fxj_report r; fatx_node n; static fatx_vol fv; ULONG k, i, got, bad = 0; UCHAR *a, *c, *sauve = VirtualAlloc(0, size, 0x3000, 4); fk_file f[3], h, x;
    for (k = 0; k < 96; k++) {      /* 1 : suppression rapide ; 2 : XTAF ; 4 : le disque etait deja a verifier ; 8 : la minuterie est passee, le fichier grandit encore */
        ULONG kind = k >> 4; const char *why = 0; char name[20]; if (k & 4 && kind == INVALIDE) continue;
        a = big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size; if (fatx_format(&io, size, sector, 16384 / sector, k >> 1 & 1, 0x51) || fxj_open(&j, &io, size, sector, &r) || fatx_mount(&fv, &io, size, sector, 0) || fatx_mkdir(&fv, "\\d")) die("remplace : preparation");
        for (i = 0; i < 20; i++) { nomme(name, i * 3 + 1); if (fatx_create(&fv, name, 0, &n) || fatx_write(&fv, &n, 0, ta, 20000, 0)) die("remplace : fichier"); } fatx_unmount(&fv);
        c = VirtualAlloc(0, size, 0x3000, 4); memcpy(c, a, size); big_ = c;
        if (kind == AUTRE) { memset(c, 0, size); if (fatx_format(&io, size, sector, 16384 / sector, k >> 1 & 1, 0x52) || fxj_open(&j, &io, size, sector, &r)) die("remplace : autre"); }
        if (kind <= COPIE_NOM) { if (fatx_mount(&fv, &io, size, sector, 0)) die("remplace : copie"); if (kind == COPIE_NOM ? fatx_rename(&fv, "\\f01", "\\change", 0) : fatx_create(&fv, "\\enplus", 0, &n) || fatx_write(&fv, &n, 0, ta + 4096, 300000, 0)) die("remplace : copie, suite"); fatx_unmount(&fv); }
        if (kind == COPIE_JOURNAL) { td = &disk[k]; fk_new_disk(td, c, size, sector); CHK(fk_mount(td)); CHK(nt_open(td, "\\f04", DELETE, FILE_OPEN, FILE_DELETE_ON_CLOSE, 0, &h)); nt_close(&h); settle(); CHK(partir()); settle(); td->removed = TRUE; }
        td = &disk[k]; fk_new_disk(td, a, size, sector); td->dev->Characteristics |= FILE_REMOVABLE_MEDIA; td->removable = TRUE; td->hotplug = k & 1; CHK(fk_mount(td)); grain = k; motif(0, 400000);
        CHK(nt_open(td, "\\", FILE_READ_DATA, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &h));
        CHK(nt_open(td, "\\grand", FILE_READ_DATA | FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f[0])); CHK(nt_write(&f[0], 0, ta, 100000, FALSE)); if (k & 8) { fk_timers(); fk_pump(); CHK(nt_write(&f[0], 100000, ta + 100000, 200000, FALSE)); }
        CHK(nt_open(td, "\\d\\petit", FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f[1])); CHK(nt_write(&f[1], 0, ta, 30000, FALSE)); nt_close(&f[1]);
        CHK(nt_open(td, "\\f10", DELETE, FILE_OPEN, FILE_DELETE_ON_CLOSE, 0, &f[2])); nt_close(&f[2]);
        if (kind == INVALIDE) CHK(fk_invalidate(&h)); else { if (kind != PAREIL) td->data = c; td->unit = TRUE; if (k & 4) { td->dev->Flags |= DO_VERIFY_VOLUME; td->changes++; td->unit = FALSE; } }
        memcpy(sauve, td->data, size); settle(); if (kind == PAREIL) { fk_timers(); fk_pump(); settle(); }
        if (kind != PAREIL && memcmp(sauve, td->data, size)) why = "ecrit sans avoir regarde";
        /* un programme revient : le nouveau support est monte, l'ancien fichier ne marche plus */
        if (kind < PAREIL) { NTSTATUS st = nt_open(td, kind == COPIE_NOM ? "\\change" : kind == AUTRE ? "\\enplus" : "\\f07", FILE_READ_DATA, FILE_OPEN, 0, 0, &x); if (st) why = why ? why : "nouveau support illisible"; else { if (nt_read(&x, 0, b, 4096, FALSE, &got) || got != 4096) why = why ? why : "contenu"; nt_close(&x); } }
        if (kind != PAREIL) { if (nt_write(&f[0], 0, ta, 4096, FALSE) >= 0) why = why ? why : "ancien fichier encore ouvert"; if (nt_flush(&f[0]) >= 0) why = why ? why : "vidage dit reussi"; }
        else if (nt_write(&f[0], 50, ta + 50, 5000, FALSE)) why = "fichier perdu avec le meme support";
        nt_close(&f[0]); nt_close(&h); settle(); if (kind != PAREIL && !pareils(sauve, td->data, size)) why = why ? why : "ecrit ensuite"; if (td->dev->Flags & DO_VERIFY_VOLUME && kind != INVALIDE) why = why ? why : "verification jamais faite";
        if (kind != INVALIDE) { CHK(partir()); settle(); } td->removed = TRUE; settle(); big_ = td->data;
        { fatx_report q; memset(&q, 0, sizeof q); if (fatx_mount(&fv, &io, size, sector, 0) || fatx_check(&fv, 0, &q) || q.severe) why = why ? why : "volume abime"; else {
            if (kind == PAREIL) { ULONG m = k & 8 ? 300000 : 100000; uint32_t lu; if (fatx_lookup(&fv, "\\grand", &n) || n.size != m || fatx_read(&fv, &n, 0, b, 60000, &lu) || memcmp(b, ta, 60000) || fatx_lookup(&fv, "\\d\\petit", &n) || n.size != 30000 || !fatx_lookup(&fv, "\\f10", &n)) why = why ? why : "ecritures perdues"; }
            fatx_unmount(&fv); } }
        if (why) { bad++; out("  support remplace, %s, cas %u : %s\n", quoi[kind], k & 15, why); }
        VirtualFree(a, 0, 0x8000); VirtualFree(c, 0, 0x8000);
    }
    VirtualFree(sauve, 0, 0x8000); if (bad) die("support remplace : %u cas faux sur 88", bad); out("support remplace ou volumes invalides : rien n'est ecrit sur le nouveau support, le meme support garde tout\n");
}
/* FSCTL_INVALIDATE_VOLUMES avec des fichiers qui restent ouverts : l'acces suivant remonte le volume, en lecture et ecriture, sans attendre leur
   fermeture ; l'ancien montage ne marche plus et sa fermeture ne change rien au nouveau. Plusieurs fois de suite, anciens fichiers toujours ouverts. */
static const char *revenir(fk_disk *v, ULONG fois, BOOLEAN dossier)
{
    fk_file f[6], g[6], x; ULONG i, q, got; char nom[] = "\\neuf0"; const char *why = 0; NTSTATUS st; PDEVICE_OBJECT avant; motif(0, 400000);
    for (i = 0; i < fois; i++) {
        nom[5] = (char)('0' + i); CHK(nt_open(v, nom, FILE_READ_DATA | FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f[i])); CHK(nt_write(&f[i], 0, ta, 100000, FALSE)); CHK(nt_flush(&f[i])); g[i].fo = 0; if (dossier) CHK(nt_open(v, "\\", FILE_READ_DATA, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &g[i]));
        avant = v->dev->Vpb->DeviceObject; CHK(fk_invalidate(&f[i])); if (i & 1) settle();
        if (v->dev->Vpb->DeviceObject || (v->dev->Vpb->Flags & VPB_MOUNTED)) why = why ? why : "ancien montage garde par Windows";
        st = nt_open(v, "\\ecrit", FILE_READ_DATA | FILE_WRITE_DATA, i ? FILE_OPEN : FILE_CREATE, 0, 0, &x); if (st) { why = why ? why : "volume pas remonte en ecriture"; continue; } if (v->dev->Vpb->DeviceObject == avant) why = why ? why : "meme montage";
        if (nt_write(&x, i * 5000, ta + i * 5000, 5000, FALSE) || nt_flush(&x)) why = why ? why : "ecriture refusee"; nt_close(&x);
        for (q = 0; q <= i; q++) { if (nt_write(&f[q], 0, ta + 200000, 4096, FALSE) >= 0 || nt_flush(&f[q]) >= 0) why = why ? why : "ancien fichier encore en service"; }
        nom[5] = (char)('0' + i); st = nt_open(v, nom, FILE_READ_DATA, FILE_OPEN, 0, 0, &x); if (st) why = why ? why : "fichier d'avant illisible"; else { if (nt_read(&x, 0, b, 60000, FALSE, &got) || got != 60000 || memcmp(b, ta, got)) why = why ? why : "contenu d'avant"; nt_close(&x); }
    }
    for (i = 0; i < fois; i++) { if (i & 1) settle(); nt_close(&f[i]); if (g[i].fo) nt_close(&g[i]); } settle();
    st = nt_open(v, "\\ecrit", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &x); if (st) return why ? why : "volume perdu a la fermeture"; if (nt_write(&x, fois * 5000, ta + fois * 5000, 5000, FALSE) || nt_read(&x, 0, b, fois * 5000 + 5000, FALSE, &got) || got != fois * 5000 + 5000 || memcmp(b, ta, got)) why = why ? why : "contenu d'apres"; nt_close(&x); return why;
}
/* ecriture du serveur de fichiers, en deux temps : les pages du cache, remplies plus tard, puis la fin. Entre les deux : rien, volume invalide, disque
   retire, disque qui refuse, support a verifier. La taille ne doit pas annoncer un contenu pas encore recu, et la fin ne doit pas mentir. */
static ULONG contenu_f(UCHAR *photo, ULONGLONG size, ULONG sector, UCHAR *r, ULONG max)
{
    fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static fxj j; fxj_report q; static fatx_vol fv; fatx_node e; fatx_report rep; uint32_t lu; UCHAR *b = big_; ULONG n = ~0u; memset(&rep, 0, sizeof rep); big_ = photo;
    if (!fxj_open(&j, &io, size, sector, &q) && !fatx_mount(&fv, &io, size, sector, 0) && !fatx_check(&fv, 0, &rep) && !rep.severe && !fatx_lookup(&fv, "\\f", &e) && e.size <= max && !fatx_read(&fv, &e, 0, r, (ULONG)e.size, &lu)) n = lu; fatx_unmount(&fv); big_ = b; return n;
}
static void serveur(ULONG sector)
{
    static const char *const quoi[5] = { "rien", "volume invalide", "disque retire", "ecritures refusees", "support a verifier" }; const ULONGLONG size = 32 << 20; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static UCHAR r[131072], att[131072]; UCHAR *photo = VirtualAlloc(0, size, 0x3000, 4); ULONG k, n, got, bad = 0, non = 0, oui = 0; fk_file f, h; NTSTATUS st, s2; PMDL m;
    big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size;
    for (k = 0; k < 80; k++) {      /* 1 : suppression rapide ; 2 : XTAF, et un trou avant la fin ; 4 : ecriture immediate ; 8 : le fichier grandit */
        ULONG fait = k >> 4, off = k & 8 ? k & 2 ? 57344 : 40960 : 4096, len = 24576, fin = k & 8 ? off + len : 40960; BOOLEAN wt = k >> 2 & 1; const char *why = 0;
        memset(big_, 0, size); if (fatx_format(&io, size, sector, 16384 / sector, k >> 1 & 1, 0x54)) die("serveur : formatage"); td = fk_alloc(sizeof *td); fk_new_disk(td, big_, size, sector); td->hotplug = k & 1; CHK(fk_mount(td)); CHK(nt_open(td, "\\", FILE_READ_DATA, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &h));
        for (n = 0; n < sizeof att; n++) att[n] = (UCHAR)(n * 13 + (n >> 9) + 1); CHK(nt_open(td, "\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_CREATE, wt ? FILE_WRITE_THROUGH : 0, 0, &f)); CHK(nt_write(&f, 0, att, 40960, FALSE)); CHK(nt_flush(&f)); settle();
        if (!(m = nt_mdl(&f, off, len))) die("serveur, cas %u : pages refusees", k); memcpy(photo, big_, size); if (contenu_f(photo, size, sector, r, sizeof r) != 40960 || memcmp(r, att, 40960)) why = "avant la fin, le disque annonce autre chose que l'ancien fichier";
        if (off > 40960) memset(att + 40960, 0, off - 40960); for (n = off; n < off + len; n++) att[n] ^= 0x5A; memcpy(m->MappedSystemVa, att + off, len);
        switch (fait) { case 1: CHK(nt_open(td, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &tw)); CHK(nt_flush(&tw)); CHK(fk_invalidate(&h)); if (nt_flush(&tw) >= 0) why = "volume invalide, vidage du volume reussi"; nt_close(&tw); break; case 2: td->removed = TRUE; break; case 3: td->cut_mode = 3; td->cut = td->writes + 1; break; case 4: td->dev->Flags |= DO_VERIFY_VOLUME; }
        st = nt_mdl_end(&f, off, m); if (st < 0) non++; else oui++;
        if (!fait && st) why = "refusee sans raison"; if ((fait == 1 || fait == 4) && st >= 0) why = "acceptee"; if ((fait == 2 || fait == 3) && wt && st >= 0) why = "acceptee, ecriture immediate"; if (fait == 3) td->cut = td->cut_mode = 0;
        if (!fait && wt) { memcpy(photo, big_, size); if (contenu_f(photo, size, sector, r, sizeof r) != fin || memcmp(r, att, fin)) why = "ecriture immediate reussie, mais pas sur le disque"; }
        if (!fait && (nt_read(&f, 0, r, fin, FALSE, &got) || got != fin || memcmp(r, att, fin))) why = "relue fausse par le cache";
        s2 = nt_flush(&f); if (!fait && s2) why = "vidage refuse"; if (fait == 3 && !wt && st >= 0 && s2) why = "vidage refuse apres coup"; if (fait == 2 && !wt && s2 >= 0) why = "vidage reussi, disque retire";
        nt_close(&f); nt_close(&h); settle(); if (!fait || (fait == 3 && !wt)) { CHK(partir()); settle(); if (contenu_f(big_, size, sector, r, sizeof r) != fin || memcmp(r, att, fin)) why = "contenu faux a la fin"; }
        td->removed = TRUE; settle(); if (why && ++bad < 30) out("  serveur, cas %u, %s, %s : fin %08x, vidage %08x, %s\n", k & 15, quoi[fait], wt ? "ecriture immediate" : "par le cache", st, s2, why);
    }
    VirtualFree(big_, 0, 0x8000); VirtualFree(photo, 0, 0x8000); if (bad) die("serveur : %u cas faux sur 80", bad); out("ecriture du serveur de fichiers, en deux temps : 80 cas, %u acceptees et justes, %u refusees, taille jamais avant le contenu\n", oui, non);
}
/* fichier envoye par le reseau, comme le serveur de fichiers l'ecrit : blocs de 64 Kio en deux temps, plusieurs a la fois et dans le desordre, taille dite avant ou
   apres, ecriture differee et minuterie au milieu ; ferme, rouvert aussitot, relu par le cache ou sans lui, puis relu sur le disque */
static void recu(ULONG sector)
{
    const ULONGLONG size = 16 << 20; enum { LONG_ = 3000001, BLOC = 65536, ENS = 8 }; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; UCHAR *att = VirtualAlloc(0, LONG_, 0x3000, 4), *r = VirtualAlloc(0, LONG_ + 65536, 0x3000, 4); ULONG k, i, j, n, got, blocs = (LONG_ + BLOC - 1) / BLOC, bad = 0; fk_file f, g; FILE_END_OF_FILE_INFORMATION ei; fatx_vol fv; fatx_node e; uint32_t lu;
    fk_reserve = 4 << 20; for (i = 0; i < LONG_; i++) att[i] = (UCHAR)(i * 13 + (i >> 8) * 7 + (i >> 16)) | 1;
    for (k = 0; k < 192; k++) { const char *why = 0; ULONG ordre[64], rel = k >> 4 & 3; BOOLEAN vieux = k >> 6 == 1, petits = k >> 6 == 2; PMDL m[ENS]; ULONG x = k * 77 + 5;   /* 1 : suppression rapide ; 2 : desordre ; 4 : taille dite avant ; 8 : ecriture differee au milieu */
        big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size; for (i = 0; i < size; i += 1) if (i % 4096 == 0) memset(big_ + i, 0xA5, 4096); if (fatx_format(&io, size, sector, (k & 1 ? 4096 : 16384) / sector, k >> 3 & 1, 0x66)) die("recu : formatage"); td = fk_alloc(sizeof *td); fk_new_disk(td, big_, size, sector); td->hotplug = k & 1; CHK(fk_mount(td));
        if (vieux) { CHK(nt_open(td, "\\f", FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); for (i = 0; i < 20; i++) CHK(nt_write(&f, i * 40960ull, ta, 40960, FALSE)); nt_close(&f); }
        CHK(nt_open(td, "\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OVERWRITE_IF, 0, 0, &f)); if (k & 4) { ei.EndOfFile.QuadPart = LONG_; CHK(nt_sinfo(&f, FileEndOfFileInformation, &ei, sizeof ei, 0, FALSE)); }
        for (i = 0; i < blocs; i++) ordre[i] = i; if (k & 2) for (i = 0; i < blocs; i++) { j = i - i % ENS + (x = x * 1664525 + 1013904223) / 65536 % ENS; if (j < blocs) { n = ordre[i]; ordre[i] = ordre[j]; ordre[j] = n; } }
        for (i = 0; i < blocs; i += ENS) {
            for (j = i; j < i + ENS && j < blocs; j++) { ULONG o = ordre[j] * BLOC, l = min(BLOC, LONG_ - o); if (petits && ordre[j] % 3 == 1) { m[j - i] = 0; CHK(nt_write(&f, o, att + o, l, FALSE)); } else { if (!(m[j - i] = nt_mdl(&f, o, l))) die("recu : pages refusees"); memset(m[j - i]->MappedSystemVa, 0xEE, l); } }
            if (k & 8) { fk_lazy_write(i); if (i % 16 == 0) { fk_timers(); fk_pump(); } }
            for (j = min(i + ENS, blocs); j-- > i; ) { ULONG o = ordre[j] * BLOC; if (!m[j - i]) continue; memcpy(m[j - i]->MappedSystemVa, att + o, min(BLOC, LONG_ - o)); CHK(nt_mdl_end(&f, o, m[j - i])); } }
        nt_close(&f); if (rel == 3) settle(); CHK(nt_open(td, "\\f", FILE_READ_DATA, FILE_OPEN, rel & 1 ? FILE_NO_INTERMEDIATE_BUFFERING : 0, 0, &g)); memset(r, 0xDD, LONG_);
        for (i = 0; i < LONG_; i += got) { if (nt_read(&g, i, r + i, 65536, rel & 1, &got) || !got) { why = "relecture refusee"; break; } } if (!why && i != LONG_) why = "longueur fausse"; for (n = 0; !why && n < LONG_; n++) if (r[n] != att[n]) why = "rouvert aussitot, contenu faux";
        nt_close(&g); settle(); CHK(partir()); settle(); td->removed = TRUE; settle(); if (fatx_mount(&fv, &io, size, sector, 0) || fatx_lookup(&fv, "\\f", &e) || e.size != LONG_ || fatx_read(&fv, &e, 0, r, LONG_, &lu) || lu != LONG_) why = why ? why : "absent du disque"; else for (i = 0; i < LONG_; i++) if (r[i] != att[i]) { why = why ? why : "contenu faux sur le disque"; n = i; break; } fatx_unmount(&fv);
        if (why && ++bad < 20) out("  recu, cas %u : %s, octet %u, lu %02x\n", k, why, n, r[min(n, LONG_ - 1)]); VirtualFree(big_, 0, 0x8000); }
    VirtualFree(att, 0, 0x8000); VirtualFree(r, 0, 0x8000); fk_reserve = 0; if (bad) die("recu : %u cas faux sur 192", bad); out("fichier recu par le reseau, ferme, rouvert aussitot : 192 cas de 3 Mo, contenu juste, aussi sur le disque\n");
}
/* fichier raccourci a une taille quelconque puis rallonge, ou laisse par une console avec n'importe quoi apres sa fin : la place ajoutee se relit en zeros,
   par le cache, sans le cache et sur le disque */
static void queue(ULONG sector)
{
    static const ULONG fin[9] = { 1, 511, 513, 1000, 4095, 4097, 5000, 12289, 16385 }; static const char *const quoi[7] = { "nouvelle fin", "ecriture plus loin", "ecriture plus loin sans cache", "ecriture proche", "nouvelle fin sans cache", "projection", "projection, fichier pas en cache" }; const ULONGLONG size = 32 << 20; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static fxj j; fxj_report q; static fatx_vol fv; fatx_node e; uint32_t lu; static UCHAR r[131072], att[131072]; ULONG k, t, n, got, cas = 0, bad = 0; fk_file f; FILE_END_OF_FILE_INFORMATION z; NTSTATUS st;
    big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size;
    for (k = 0; k < 224; k++) for (t = 0; t < 9; t++) {     /* 1 : suppression rapide ; 2 : XTAF ; 4 : Windows garde l'ancien contenu dans la page ; 8 : plus rien en cache avant de rallonger ; 16 : fichier d'une console ; k / 32 : comment */
        ULONG par = k >> 5, vieux = fin[t], neuf = 45056, off; const char *why = 0; BOOLEAN nc = par == 2 || par == 4 || par == 6; cas++;
        memset(big_, 0xE7, size); if (fatx_format(&io, size, sector, 16384 / sector, k >> 1 & 1, 0x55)) die("queue : formatage"); for (n = 0; n < sizeof ta && n < sizeof att; n++) ta[n] = att[n] = (UCHAR)(n * 29 + (n >> 8) + 1); memset(att + vieux, 0, sizeof att - vieux);
        if (k & 16) { if (fxj_open(&j, &io, size, sector, &q) || fatx_mount(&fv, &io, size, sector, 0) || fatx_create(&fv, "\\f", 0, &e) || fatx_write(&fv, &e, 0, ta, 40960, 0) || fatx_truncate(&fv, &e, vieux)) die("queue : console"); fatx_unmount(&fv); }
        td = fk_alloc(sizeof *td); fk_new_disk(td, big_, size, sector); td->hotplug = k & 1; CHK(fk_mount(td)); fk_tail = k >> 2 & 1;
        CHK(nt_open(td, "\\f", FILE_READ_DATA | FILE_WRITE_DATA, k & 16 ? FILE_OPEN : FILE_CREATE, 0, 0, &f)); if (!(k & 16)) { CHK(nt_write(&f, 0, ta, 40960, FALSE)); CHK(nt_flush(&f)); z.EndOfFile.QuadPart = vieux; CHK(nt_sinfo(&f, FileEndOfFileInformation, &z, sizeof z, 0, FALSE)); } else CHK(nt_read(&f, 0, r, vieux, FALSE, &got));
        if (k & 8 || nc) { nt_close(&f); settle(); CHK(nt_open(td, "\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, nc ? FILE_NO_INTERMEDIATE_BUFFERING : 0, 0, &f)); if (!nc) CHK(nt_read(&f, 0, r, 1, FALSE, &got)); }
        switch (par) { case 0: case 4: z.EndOfFile.QuadPart = neuf; st = nt_sinfo(&f, FileEndOfFileInformation, &z, sizeof z, 0, FALSE); break;
        case 5: case 6: neuf = 45056; st = nt_mapping(&f, neuf); break;
        case 3: off = vieux + 7; st = nt_write(&f, off, ta, 5, FALSE); memcpy(att + off, ta, 5); neuf = off + 5; break; default: off = 40960; st = nt_write(&f, off, ta, 4096, nc); memcpy(att + off, ta, 4096); }
        if (st) die("queue, cas %u, fin %u : %08x", k, vieux, st);
        if (nt_read(&f, 0, r, nc ? 45056 : neuf, nc, &got) || got != neuf || memcmp(r, att, neuf)) why = "relu faux aussitot";
        nt_close(&f); settle(); CHK(nt_open(td, "\\f", FILE_READ_DATA, FILE_OPEN, 0, 0, &f)); if (nt_read(&f, 0, r, neuf, FALSE, &got) || got != neuf || memcmp(r, att, neuf)) why = why ? why : "relu faux apres fermeture"; nt_close(&f); settle(); CHK(partir()); settle(); td->removed = TRUE; settle(); fk_tail = FALSE;
        if (fxj_open(&j, &io, size, sector, &q) || fatx_mount(&fv, &io, size, sector, 0) || fatx_lookup(&fv, "\\f", &e) || e.size != neuf || fatx_read(&fv, &e, 0, r, neuf, &lu) || lu != neuf || memcmp(r, att, neuf)) why = why ? why : "faux sur le disque"; fatx_unmount(&fv);
        if (why && ++bad < 40) { for (n = 0; n < neuf && r[n] == att[n]; n++) ; out("  queue, cas %u, %s, fin %u, %s : %s, octet %u\n", k & 31, quoi[par], vieux, k & 16 ? "console" : "raccourci", why, n); }
    }
    VirtualFree(big_, 0, 0x8000); if (bad) die("queue : %u cas faux sur %u", bad, cas); out("fichier raccourci ou laisse par une console, puis rallonge : %u cas, toujours des zeros\n", cas);
}
/* Windows tient encore des pages d'un fichier qu'on raccourcit, un instant ou sans fin : apres un rallongement, des zeros, ou un refus net. Jamais l'ancien contenu.
   Et un fichier rallonge sans rien ecrire, garde ouvert pendant que la minuterie ecrit : sa taille est la bonne au montage suivant (perdue par un autre driver). */
static void tenues(ULONG sector)
{
    static const ULONG fin[5] = { 1, 1000, 4096, 5000, 12289 }; const ULONGLONG size = 8 << 20; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static fatx_vol fv; fatx_node e; uint32_t lu; static UCHAR r[65536], att[65536]; ULONG k, t, n, got, cas = 0, bad = 0, non = 0, oui = 0; fk_file f, g; FILE_END_OF_FILE_INFORMATION z; NTSTATUS st; const char *why;
    big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size;
    for (k = 0; k < 96; k++) for (t = 0; t < 5; t++) {   /* 1 : suppression rapide ; 2 : raccourci par l'allocation ; 4 : ferme puis rouvert avant de rallonger ; k / 8 % 4 : nouvelle fin, ecriture plus loin, projection, petite ecriture puis nouvelle fin ; k / 32 : deux refus, sans fin jusqu'au rallongement compris, sans fin puis libre */
        ULONG par = k / 8 % 4, tenu = k / 32, neuf = 45056, v = k & 2 ? (fin[t] + 4095) / 4096 * 4096 : fin[t]; why = 0; cas++; memset(big_, 0xE7, size); if (fatx_format(&io, size, sector, 4096 / sector, 0, 0x55)) die("tenues : formatage"); for (n = 0; n < sizeof att; n++) ta[n] = att[n] = (UCHAR)(n * 29 + (n >> 8) + 1) | 1; memset(att + v, 0, sizeof att - v);
        td = fk_alloc(sizeof *td); fk_new_disk(td, big_, size, sector); td->hotplug = k & 1; CHK(fk_mount(td)); CHK(nt_open(td, "\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); CHK(nt_write(&f, 0, ta, 40960, FALSE)); CHK(nt_flush(&f)); g.fo = 0; if (k & 4) { fk_keep = TRUE; CHK(nt_open(td, "\\f", FILE_READ_DATA, FILE_OPEN, 0, 0, &g)); CHK(nt_read(&g, 0, r, 40960, FALSE, &got)); }
        fk_tail = fk_vieilles = TRUE; fk_retient = tenu ? ~0u : 2; z.EndOfFile.QuadPart = v; CHK(nt_sinfo(&f, k & 2 ? FileAllocationInformation : FileEndOfFileInformation, &z, sizeof z, 0, FALSE)); if (tenu == 2) fk_retient = 0;
        if (k & 4) { nt_close(&f); CHK(nt_open(td, "\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); }
        switch (par) { case 0: z.EndOfFile.QuadPart = neuf; st = nt_sinfo(&f, FileEndOfFileInformation, &z, sizeof z, 0, FALSE); break; case 1: st = nt_write(&f, 40960, ta, 4096, FALSE); memcpy(att + 40960, ta, 4096); break; case 2: st = nt_mapping(&f, neuf); break;
        default: CHK(nt_write(&f, v, ta, 3, FALSE)); memcpy(att + v, ta, 3); z.EndOfFile.QuadPart = neuf; st = nt_sinfo(&f, FileEndOfFileInformation, &z, sizeof z, 0, FALSE); }
        fk_retient = 0; if (st) { non++; if (st != STATUS_USER_MAPPED_FILE || !tenu) why = "refus inattendu"; neuf = par == 3 ? v + 3 : v; } else oui++;
        if (!why && (nt_read(&f, 0, r, neuf, FALSE, &got) || got != neuf || memcmp(r, att, neuf))) why = "ancien contenu en memoire";
        nt_close(&f); if (g.fo) nt_close(&g); fk_keep = FALSE; settle(); CHK(partir()); settle(); td->removed = TRUE; settle(); fk_tail = fk_vieilles = FALSE;
        if (!why && (fatx_mount(&fv, &io, size, sector, 0) || fatx_lookup(&fv, "\\f", &e) || e.size != neuf || fatx_read(&fv, &e, 0, r, neuf, &lu) || lu != neuf || memcmp(r, att, neuf))) why = "faux sur le disque"; fatx_unmount(&fv);
        if (why && ++bad < 40) out("  tenues, cas %u, fin %u : %s, %08x\n", k, v, why, st); }
    if (bad) die("tenues : %u cas faux sur %u", bad, cas); if (!non || oui < cas / 2) die("tenues : %u rallonges, %u refus", oui, non); out("fichier raccourci pendant que Windows tient ses pages, puis rallonge : %u cas, %u rallonges en zeros, %u refuses, jamais l'ancien contenu\n", cas, oui, non);
    for (k = cas = 0; k < 64; k++) {   /* 1 : suppression rapide ; 2 : rien d'ecrit avant ; 4 : dernier acces en lecture seule ; 8 : vidage demande entre les deux ; 16 : allocation donnee aussi ; 32 : rallonge deux fois */
        cas++; why = 0; memset(big_, 0xE7, size); if (fatx_format(&io, size, sector, 4096 / sector, 0, 0x55)) die("tenues : formatage"); memset(att, 0, sizeof att); n = k & 2 ? 0 : 40000; memcpy(att, ta, n); td = fk_alloc(sizeof *td); fk_new_disk(td, big_, size, sector); td->hotplug = k & 1; CHK(fk_mount(td)); CHK(nt_open(td, "\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); if (n) CHK(nt_write(&f, 0, ta, n, FALSE));
        if (k & 16) { z.EndOfFile.QuadPart = 60000; CHK(nt_sinfo(&f, FileAllocationInformation, &z, sizeof z, 0, FALSE)); } for (t = 0; t < (k & 32 ? 2u : 1u); t++) { z.EndOfFile.QuadPart = 50000 + t * 1208; CHK(nt_sinfo(&f, FileEndOfFileInformation, &z, sizeof z, 0, FALSE)); for (got = 0; got < 4; got++) { while (fk_lazy_write(k)) ; fk_timers(); fk_pump(); } if (k & 8) CHK(nt_flush(&f)); } t = (ULONG)z.EndOfFile.QuadPart;
        if (k & 4) { CHK(nt_open(td, "\\f", FILE_READ_DATA, FILE_OPEN, 0, 0, &g)); nt_close(&f); fk_timers(); fk_pump(); nt_close(&g); } else nt_close(&f); settle(); CHK(partir()); settle(); td->removed = TRUE; settle();
        if (fatx_mount(&fv, &io, size, sector, 0) || fatx_lookup(&fv, "\\f", &e) || e.size != t) why = "taille"; else if (fatx_read(&fv, &e, 0, r, t, &lu) || lu != t || memcmp(r, att, t)) why = "contenu"; fatx_unmount(&fv); if (why && ++bad < 40) out("  tenues, rallonge ouvert, cas %u : %s, %u au lieu de %u\n", k, why, (ULONG)e.size, t); }
    /* annonce en retard (AdvanceOnly) apres un raccourcissement puis un rallongement, puis courant coupe : jamais l'ancien contenu */
    for (k = 0; k < 64; k++) {   /* 1 : suppression rapide ; 2 : annonce a temps ; 4 : fichier vide puis recree ; 8 : quelques octets ecrits depuis, encore en memoire ; 16 : la minuterie passe apres l'annonce ; 32 : raccourci par l'allocation */
        static fk_disk reste; ULONG v = k & 4 ? 0 : k & 32 ? 4096 : 1000, sur = 0; fxj j; fxj_report q; why = 0; if (k & 36 && (k & 36) == 36) continue; memset(big_, 0, size); if (fatx_format(&io, size, sector, 4096 / sector, 0, 0x55)) die("tenues : formatage"); td = k < 64 ? fk_alloc(sizeof *td) : &reste; fk_new_disk(td, big_, size, sector); td->hotplug = k & 1; CHK(fk_mount(td)); memset(att, 0, sizeof att); memcpy(att, ta, v);
        CHK(nt_open(td, "\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); CHK(nt_write(&f, 0, ta, 40960, FALSE)); fk_annonces = 0; fk_tard = !(k & 2); while (fk_lazy_write(k)) ; if (k & 4) { nt_close(&f); CHK(nt_open(td, "\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OVERWRITE, 0, 0, &f)); } else { z.EndOfFile.QuadPart = v; CHK(nt_sinfo(&f, k & 32 ? FileAllocationInformation : FileEndOfFileInformation, &z, sizeof z, 0, FALSE)); }
        z.EndOfFile.QuadPart = 45056; CHK(nt_sinfo(&f, FileEndOfFileInformation, &z, sizeof z, 0, FALSE)); if (k & 8) { memset(att + 20000, 0x5A, 9000); CHK(nt_write(&f, 20000, att + 20000, 9000, FALSE)); sur = 1; } fk_annonce(); if (!fk_annonces && k & 1) fk_annoncer(f.fo, 40960); if (!fk_annonces) why = "aucune annonce"; if (k & 16) { fk_timers(); fk_pump(); fk_timers(); fk_pump(); } else if (sur) sur = 2; CHK(nt_open(td, "\\autre", FILE_WRITE_DATA, FILE_CREATE, 0, 0, &g)); CHK(nt_flush(&g));
        { UCHAR *photo = VirtualAlloc(0, size, 0x3000, 4); memcpy(photo, big_, size); nt_close(&g); nt_close(&f); settle(); CHK(partir()); settle(); td->removed = TRUE; settle(); memcpy(big_, photo, size); VirtualFree(photo, 0, 0x8000); }
        if (fxj_open(&j, &io, size, sector, &q) || fatx_mount(&fv, &io, size, sector, 0) || fatx_lookup(&fv, "\\f", &e)) why = why ? why : "perdu"; else if (e.size > 45056 || fatx_read(&fv, &e, 0, r, e.size, &lu) || lu != e.size) why = why ? why : "taille"; else for (n = 0; n < e.size; n++) if (r[n] != att[n]) { why = why ? why : "ancien contenu apres une coupure"; break; }
        if (!why && sur == 1 && k & 1 && e.size < 29000) why = "ecrit puis perdu"; fatx_unmount(&fv); if (why && ++bad < 40) out("  tenues, annonce, cas %u : %s, taille %u, octet %u\n", k, why, (ULONG)e.size, n); }
    if (bad) die("tenues : annonces en retard : %u cas faux", bad); out("annonce en retard de Windows apres un raccourcissement, puis coupure : 48 cas, jamais l'ancien contenu\n");
    /* le disque demande a etre verifie pendant une copie, dont la taille est donnee avant le contenu : la copie continue */
    for (k = 0; k < 24; k++) {   /* 1 : suppression rapide ; 2 : la minuterie passe avant ; 4 : fichier deja sur le disque ; k / 8 : rien, un peu, presque tout ecrit */
        why = 0; n = k / 8 == 0 ? 0 : k / 8 == 1 ? 20000 : 49000; memset(big_, 0xE7, size); if (fatx_format(&io, size, sector, 4096 / sector, 0, 0x55)) die("tenues : formatage"); td = fk_alloc(sizeof *td); fk_new_disk(td, big_, size, sector); td->hotplug = k & 1; CHK(fk_mount(td)); if (k & 4) { CHK(nt_open(td, "\\f", FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); CHK(nt_write(&f, 0, ta + 7, 9000, FALSE)); nt_close(&f); settle(); }
        CHK(nt_open(td, "\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN_IF, 0, 0, &f)); z.EndOfFile.QuadPart = 50000; CHK(nt_sinfo(&f, FileEndOfFileInformation, &z, sizeof z, 0, FALSE)); if (n) CHK(nt_write(&f, 0, ta, n, FALSE)); if (k & 2) { fk_timers(); fk_pump(); fk_timers(); fk_pump(); }
        td->dev->Flags |= DO_VERIFY_VOLUME; st = nt_open(td, "\\", FILE_LIST_DIRECTORY, FILE_OPEN, 0, 0, &g); if (!st) nt_close(&g); if (!st) st = nt_write(&f, n, ta + n, 50000 - n, FALSE); if (st) why = "copie interrompue"; nt_close(&f); settle(); CHK(partir()); settle(); td->removed = TRUE; settle();
        if (!why && (fatx_mount(&fv, &io, size, sector, 0) || fatx_lookup(&fv, "\\f", &e) || e.size != 50000 || fatx_read(&fv, &e, 0, r, 50000, &lu) || lu != 50000 || memcmp(r, ta, 50000))) why = "faux"; fatx_unmount(&fv); if (why && ++bad < 40) out("  tenues, copie et verification, cas %u : %s, %08x\n", k, why, st); }
    if (bad) die("tenues : copies interrompues par une verification : %u sur 24", bad); out("disque a verifier pendant une copie : 24 cas, la copie continue\n");
    /* le disque demande a etre verifie pendant que Windows cree la section et garde le verrou du fichier : refus net, puis tout marche ; et un dossier, la racine ou un fichier rouvert par lui-meme avec un nom vide, comme le serveur de fichiers */
    { static const char *const par[3] = { "\\", "\\dos", "\\f" }; memset(big_, 0, size); if (fatx_format(&io, size, sector, 4096 / sector, 0, 0x55)) die("tenues : formatage"); td = fk_alloc(sizeof *td); fk_new_disk(td, big_, size, sector); CHK(fk_mount(td)); CHK(nt_open(td, "\\dos", FILE_LIST_DIRECTORY, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &g)); nt_close(&g); CHK(nt_open(td, "\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); CHK(nt_write(&f, 0, ta, 5000, FALSE));
      td->dev->Flags |= DO_VERIFY_VOLUME; st = nt_mapping(&f, 30000); if (st >= 0) die("tenues : section creee sur un disque a verifier"); CHK(nt_open(td, "\\dos", FILE_LIST_DIRECTORY, FILE_OPEN, 0, 0, &g)); nt_close(&g); CHK(nt_read(&f, 0, r, 5000, FALSE, &got)); if (td->dev->Flags & DO_VERIFY_VOLUME || got != 5000 || memcmp(r, ta, 5000)) die("tenues : pas verifie ensuite"); CHK(nt_mapping(&f, 30000));
      CHK(nt_flush(&f)); CHK(nt_image(&f, r)); if (memcmp(r, ta, 4096)) die("tenues : programme mal lu"); td->dev->Flags |= DO_VERIFY_VOLUME; if (nt_image(&f, r) >= 0) die("tenues : programme lu sur un disque a verifier"); CHK(nt_open(td, "\\dos", FILE_LIST_DIRECTORY, FILE_OPEN, 0, 0, &g)); nt_close(&g); CHK(nt_image(&f, r)); nt_close(&f);
      for (k = 0; k < 3; k++) { CHK(nt_open(td, par[k], k < 2 ? FILE_LIST_DIRECTORY : FILE_READ_DATA, FILE_OPEN, 0, 0, &g)); fk_related = g.fo; st = nt_open(td, "", k < 2 ? FILE_LIST_DIRECTORY : FILE_READ_DATA, FILE_OPEN, k < 2 ? FILE_DIRECTORY_FILE : 0, 0, &f); if (!st && f.fo->FsContext != g.fo->FsContext) die("tenues : %s rouvert par lui-meme, autre objet", par[k]); if (st) die("tenues : %s rouvert par lui-meme : %08x", par[k], st); fk_related = 0; nt_close(&f); nt_close(&g); }
      CHK(nt_open(td, "", FILE_READ_DATA, FILE_OPEN, 0, 0, &g)); fk_related = g.fo; for (k = 0; k < 4; k++) if (nt_open(td, k & 1 ? "\\f" : "f", FILE_READ_DATA, k & 2 ? FILE_OPEN_IF : FILE_OPEN, 0, 0, &f) >= 0) die("tenues : fichier ouvert par rapport au volume"); CHK(nt_open(td, "", FILE_READ_DATA, FILE_OPEN, 0, 0, &f)); fk_related = 0; nt_close(&f); nt_close(&g);
      CHK(partir()); td->removed = TRUE; settle(); }
    VirtualFree(big_, 0, 0x8000); if (bad) die("tenues : %u tailles fausses sur %u", bad, cas); out("fichier rallonge sans rien ecrire, garde ouvert pendant la minuterie : %u cas, taille et zeros justes\n", cas);
}
static void invalide(UCHAR *img, ULONGLONG total, ULONG sector)
{
    const ULONGLONG size = 32 << 20; static fk_disk disk[17]; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; ULONG k, n = letters(); fatx_report q; static fatx_vol fv; const char *why; fk_disk *d = &disk[16]; WCHAR name[] = L"\\??\\invalide"; fk_file f, h;
    for (k = 0; k < 16; k++) {      /* 1 : suppression rapide ; 2 : XTAF ; 4 : le dossier racine ouvert aussi ; 8 : cinq fois de suite */
        big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size; if (fatx_format(&io, size, sector, 16384 / sector, k >> 1 & 1, 0x53)) die("invalide : formatage"); td = &disk[k]; fk_new_disk(td, big_, size, sector); td->hotplug = k & 1; CHK(fk_mount(td));
        if ((why = revenir(td, k & 8 ? 5 : 1, !!(k & 4)))) die("volumes invalides, cas %u : %s", k, why); CHK(partir()); settle(); td->removed = TRUE; settle();
        memset(&q, 0, sizeof q); if (fatx_mount(&fv, &io, size, sector, 0) || fatx_check(&fv, 0, &q) || q.severe) die("volumes invalides, cas %u : volume abime", k); fatx_unmount(&fv); VirtualFree(big_, 0, 0x8000); }
    /* par fatxvol, puis disque arrache pendant qu'un fichier d'un ancien montage reste ouvert */
    { UCHAR *x = VirtualAlloc(0, total, 0x3000, 4); fk_disk *v; memcpy(x, img, total); fk_new_disk(d, x, total, sector); d->removable = TRUE; d->dev->Characteristics |= FILE_REMOVABLE_MEDIA; fk_arrival(d, name); fk_pump(); mountall(FALSE);
      for (k = 0; !(vol[k].dev->Characteristics & FILE_REMOVABLE_MEDIA); k++) ; v = &vol[k]; if ((why = revenir(v, 3, TRUE))) die("volumes invalides, par fatxvol : %s", why);
      CHK(nt_open(v, "\\ecrit", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); CHK(nt_flush(&f)); fk_timers(); fk_pump(); settle(); CHK(fk_invalidate(&f)); CHK(nt_open(v, "\\ecrit", FILE_READ_DATA, FILE_OPEN, 0, 0, &h)); d->gone = TRUE; d->removed = TRUE; fk_removal(d, 2); fk_pump(); settle(); nt_close(&f); settle(); nt_close(&h); settle();
      if (letters() != n) die("volumes invalides, par fatxvol : %u volumes apres l'arrachage", letters()); VirtualFree(x, 0, 0x8000); }
    out("volumes invalides, fichiers gardes ouverts : remontes en lecture et ecriture a l'acces suivant, ancien montage hors service, par fatxvol aussi\n");
}
/* Windows ecrit les pages d'un fichier pendant que la memoire manque, et les oublie si le driver rend une erreur. Jusqu'a cinq secondes rien ne doit
   etre perdu ; au-dela, le vidage suivant doit rendre l'erreur et Windows doit le dire (evenement 50). Jamais de perte sans un mot. */
static void pages(ULONG sector)
{
    extern ULONG fk_lostfiles; const ULONGLONG size = 8 << 20; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static UCHAR r[300000]; static const ULONG att[6] = { 1, 3, 99, 102, 450, 5000 }; static fatx_vol fv; fatx_node e; uint32_t lu; ULONG k, n, q, cas = 0, refus = 0, dits = 0, bad = 0, muets = 0; fk_file f; NTSTATUS st; fatx_report rep;
    big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size; for (q = 0; q < sizeof r; q++) ta[q] = (UCHAR)(q * 31 + (q >> 12) + 1);
    for (k = 0; k < 240; k++) for (n = 0; ; n++) {   /* 1 : suppression rapide ; 2 : XTAF ; 4 : fichier en morceaux ; k / 8 % 5 : ecriture differee, fil des pages modifiees, vidage demande, fermeture, demontage ; k / 40 : duree */
        ULONG b_ = att[k / 40], par = k / 8 % 5, ev; BOOLEAN juste; NTSTATUS s1 = 0; memset(big_, 0, size); if (fatx_format(&io, size, sector, 4096 / sector, k >> 1 & 1, 0x77)) die("pages : formatage"); td = fk_alloc(sizeof *td); fk_new_disk(td, big_, size, sector); td->hotplug = k & 1; fk_named(td, TRUE); CHK(fk_mount(td));
        CHK(nt_open(td, "\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); if (k & 4) { fk_file g; CHK(nt_open(td, "\\g", FILE_WRITE_DATA, FILE_CREATE, 0, 0, &g)); for (q = 0; q < 10; q++) { CHK(nt_write(&f, q * 30000, ta + q * 30000, 30000, FALSE)); CHK(nt_write(&g, q * 4096, ta, 4096, FALSE)); CHK(nt_flush(&g)); } nt_close(&g); } else CHK(nt_write(&f, 0, ta, sizeof r, FALSE));
        fk_modwriter = par == 1; fk_forget = TRUE; ev = fk_lostfiles; cas++; fk_oom_at = n; fk_oom_len = ~0u; fk_oom_back = b_; fk_oom_n = fk_oom_denied = 0; fk_oom = TRUE; if (par == 2) s1 = nt_flush(&f); else if (par == 3) nt_close(&f); else if (par == 4) { par = 5; if (!nt_open(td, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &tw)) { if (!nt_fsctl(&tw, FSCTL_DISMOUNT_VOLUME, 0, 0, 0, 0, (ULONG *)&lu)) par = 4; nt_close(&tw); } } while (fk_lazy_write(n)) ; fk_oom = FALSE; fk_modwriter = FALSE; refus += fk_oom_denied; q = fk_oom_denied; if (fk_locked_resources()) die("pages : verrou garde");
        st = par == 3 || par == 4 ? 0 : nt_flush(&f); if (!st) st = s1; if (par != 3) nt_close(&f); settle(); if (par != 4) CHK(partir()); td->removed = TRUE; settle(); fk_forget = FALSE; fk_named(td, FALSE); if ((par == 3 || par == 4) && fk_lostfiles != ev) st = -1; memset(&rep, 0, sizeof rep);
        juste = !fatx_mount(&fv, &io, size, sector, 0) && !fatx_check(&fv, 0, &rep) && !rep.severe && !fatx_lookup(&fv, "\\f", &e) && e.size == sizeof r && !fatx_read(&fv, &e, 0, r, sizeof r, &lu) && lu == sizeof r && !memcmp(r, ta, sizeof r); fatx_unmount(&fv);
        if (!juste && (st >= 0 || b_ <= 450) && bad < 40) { out("  pages, %s, attentes %u, cas %u, demande %u, %u refus : vidage %08x, %u evenements, taille %u, %u graves\n", par == 0 ? "differee" : par == 1 ? "modifiees" : par == 2 ? "vidage" : par == 3 ? "fermeture" : par == 4 ? "demontage" : "demontage refuse", b_, k % 8, n, q, st, fk_lostfiles - ev, (ULONG)e.size, rep.severe); }
        if (!juste && st >= 0) { muets++; bad++; } else if (!juste && b_ <= 450) bad++; if (!juste && st < 0) dits++; if (juste && !q && st) die("pages : vidage %08x", st);
        if (!q) break; if (n > 40) n += 7;
    }
    /* et la lecture : jamais un ancien "reussi" sans contenu */
    { ULONG lus = 0, non = 0, got; memset(big_, 0, size); if (fatx_format(&io, size, sector, 4096 / sector, 0, 0x78)) die("pages : formatage"); td = fk_alloc(sizeof *td); fk_new_disk(td, big_, size, sector); CHK(fk_mount(td)); CHK(nt_open(td, "\\f", FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); CHK(nt_write(&f, 0, ta, sizeof r, FALSE)); nt_close(&f); CHK(nt_open(td, "\\g", FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); nt_close(&f); CHK(partir()); settle();
      for (k = 0; k < 8; k++) for (n = 0; n < 60; n++) { ULONG o = k & 1 ? 8192 : 0, l = k & 1 ? 65536 : 20480; BOOLEAN nc = k >> 1 & 1; settle(); CHK(nt_open(td, "\\f", FILE_READ_DATA, FILE_OPEN, nc ? FILE_NO_INTERMEDIATE_BUFFERING : 0, 0, &f)); memset(r, 0xEE, l); fk_oom_at = n; fk_oom_len = k & 4 ? ~0u : 1; fk_oom_back = 5000; fk_oom_n = fk_oom_denied = 0; fk_oom = TRUE; st = nt_read(&f, o, r, l, nc, &got); fk_oom = FALSE;
        if (st >= 0 && (got != l || memcmp(r, ta + o, l))) die("lecture sans memoire, cas %u, demande %u : reussie sans le contenu (%u octets)", k, n, got); if (st < 0) non++; else lus++; nt_close(&f); }
      CHK(partir()); td->removed = TRUE; settle(); out("lectures sans memoire : %u justes, %u refusees, aucune reussie sans le contenu\n", lus, non); if (!non || !lus) die("lectures sans memoire : rien refuse"); }
    VirtualFree(big_, 0, 0x8000); out("pages ecrites par Windows sans memoire : %u cas, %u demandes refusees, %u pertes signalees, %u pertes sans erreur\n", cas, refus, dits, muets); if (bad) die("pages : %u cas faux", bad);
}
/* une page refusee, que Windows garde et ecrit de nouveau (mesure sous Windows Server), n'est pas une perte : ni erreur au vidage suivant, ni evenement 50.
   Si elle n'est jamais revenue, le vidage suivant le dit, sauf si le fichier a ete raccourci avant elle. */
static void refusee(ULONG sector)
{
    extern ULONG fk_lostfiles; const ULONGLONG size = 8 << 20; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static UCHAR r[300000]; static fatx_vol fv; fatx_node e; uint32_t lu; ULONG k, n, q, cas = 0, refus = 0, mem = 0, bad = 0; fk_file f; NTSTATUS st; FILE_END_OF_FILE_INFORMATION ei; const char *why; BOOLEAN oubli;
    big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size; for (q = 0; q < sizeof r; q++) ta[q] = (UCHAR)(q * 29 + (q >> 12) + 3);
    for (k = 0; k < 96; k++) for (n = 0; n < 24; n++) {   /* 1 : suppression rapide ; 2 : fil des pages modifiees ; 4 : refus du disque, sinon manque de memoire ; k / 8 % 3 : vidage, fermeture sans vidage, raccourci avant le vidage ; k / 24 % 2 : Windows oublie la page ; k / 48 : deux refus */
        ULONG par = k / 8 % 3, ev, t = sizeof r; oubli = k / 24 & 1; if (oubli && !(k & 4) && par == 1) continue; why = 0; memset(big_, 0, size); if (fatx_format(&io, size, sector, 4096 / sector, 0, 0x77)) die("refusee : formatage"); td = fk_alloc(sizeof *td); fk_new_disk(td, big_, size, sector); td->hotplug = k & 1; fk_named(td, TRUE); CHK(fk_mount(td));
        CHK(nt_open(td, "\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); CHK(nt_write(&f, 0, ta, sizeof r, FALSE)); cas++; ev = fk_lostfiles; fk_modwriter = k >> 1 & 1; fk_garde = !oubli; fk_forget = oubli; q = 0;
        if (k & 4) { td->cut = td->writes + 1; td->cut_mode = 3; fk_lazy_write(n); if (k / 48) fk_lazy_write(n * 7 + 1); q = td->writes >= td->cut; td->cut = td->cut_mode = 0; }
        else { fk_oom_at = 0; fk_oom_len = ~0u; fk_oom_back = k / 48 ? 110 : 55; fk_oom_n = fk_oom_denied = 0; fk_oom = TRUE; fk_lazy_write(n); if (k / 48) fk_lazy_write(n * 7 + 1); fk_oom = FALSE; q = fk_oom_denied; }
        refus += !!q; if (!(k & 4)) mem += !!q; if (par == 2) { t = 100; ei.EndOfFile.QuadPart = 100; CHK(nt_sinfo(&f, FileEndOfFileInformation, &ei, sizeof ei, 0, FALSE)); }
        if (!oubli && n & 1) while (fk_lazy_write(n)) ; fk_modwriter = FALSE; st = par == 1 ? 0 : nt_flush(&f); nt_close(&f); settle(); fk_forget = FALSE; fk_garde = FALSE; CHK(partir()); td->removed = TRUE; settle(); fk_named(td, FALSE);
        if (fatx_mount(&fv, &io, size, sector, 0) || fatx_lookup(&fv, "\\f", &e) || e.size != t || fatx_read(&fv, &e, 0, r, t, &lu) || lu != t || memcmp(r, ta, t)) why = "contenu faux"; fatx_unmount(&fv);
        if (!oubli) { if (!why && st) why = "erreur a tort"; if (!why && fk_lostfiles != ev) why = "evenement a tort"; } else if (why && (st < 0 || (par == 1 && k & 4))) why = 0; else if (!why && st) why = "erreur a tort, page jamais perdue";
        if (why && bad++ < 30) out("  refusee, cas %u, page %u : %s, vidage %08x, %u evenements, %u refus\n", k, n, why, st, fk_lostfiles - ev, q); }
    /* FlushViewOfFile sans memoire : le vrai code, que Windows rend au programme, puis tout est ecrit */
    memset(big_, 0, size); if (fatx_format(&io, size, sector, 4096 / sector, 0, 0x77)) die("refusee : formatage"); td = fk_alloc(sizeof *td); fk_new_disk(td, big_, size, sector); CHK(fk_mount(td)); CHK(nt_open(td, "\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); CHK(nt_write(&f, 0, ta, 20000, FALSE)); fk_oom_at = 0; fk_oom_len = ~0u; fk_oom_back = 5000; fk_oom_n = fk_oom_denied = 0; fk_oom = TRUE; st = nt_flushview(&f); fk_oom = FALSE;
    if (st != STATUS_INSUFFICIENT_RESOURCES || !fk_oom_denied) die("refusee : FlushViewOfFile %08x", st); CHK(nt_flushview(&f)); CHK(nt_flush(&f)); nt_close(&f); CHK(partir()); td->removed = TRUE; settle(); if (fatx_mount(&fv, &io, size, sector, 0) || fatx_lookup(&fv, "\\f", &e) || e.size != 20000 || fatx_read(&fv, &e, 0, r, 20000, &lu) || memcmp(r, ta, 20000)) die("refusee : FlushViewOfFile, contenu"); fatx_unmount(&fv);
    VirtualFree(big_, 0, 0x8000); if (bad) die("refusee : %u cas faux sur %u", bad, cas); if (refus < cas / 2) die("refusee : %u refus seulement", refus); if (mem < cas / 8) die("refusee : %u manques de memoire seulement", mem); out("pages refusees puis ecrites de nouveau : %u cas, %u avec refus du disque, %u sans memoire, aucune perte annoncee a tort\n", cas, refus - mem, mem);
}
/* lecture sans cache : la longueur rendue s'arrete a la fin du fichier, et rien de l'ancien contenu du disque ni du tampon ne se voit apres la fin des donnees valides */
static void directe(ULONG sector)
{
    const ULONGLONG size = 8 << 20; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static UCHAR r[40960]; static const ULONG tv[] = { 0, 1, 511, 799, 4096, 5000, 8191, 12801 }, ts[] = { 1, 799, 4096, 5001, 12801, 20480, 33333 }, to[] = { 0, 512, 4096, 8192, 100, 700, 5000 }, tl[] = { 512, 4096, 8192, 32768, 700, 5000 }; ULONG a, b, c, d, i, got, att, cas = 0, bad = 0; fk_file f; NTSTATUS st; FILE_END_OF_FILE_INFORMATION ei; const char *why; char q[16];
    big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size; if (fatx_format(&io, size, sector, 4096 / sector, 0, 0x77)) die("directe : formatage"); td = fk_alloc(sizeof *td); fk_new_disk(td, big_, size, sector); CHK(fk_mount(td)); for (i = 0; i < 40960; i++) ta[i] = 0xEE;
    CHK(nt_open(td, "\\vieux", FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); for (i = 0; i < 170; i++) CHK(nt_write(&f, i * 40960ull, ta, 40960, FALSE)); CHK(nt_flush(&f)); nt_close(&f); efface("\\vieux"); settle(); for (i = 0; i < 40960; i++) ta[i] = (UCHAR)(i * 13 + 1) | 1;
    for (a = 0; a < 8; a++) for (b = 0; b < 7; b++) for (i = 0; i < 2; i++) { ULONG v = tv[a], s = ts[b]; if (v > s) continue; memcpy(q, "\\d000", 6); q[2] += (char)a; q[3] += (char)b; q[4] += (char)i; CHK(nt_open(td, q, FILE_READ_DATA | FILE_WRITE_DATA, FILE_CREATE, i ? FILE_NO_INTERMEDIATE_BUFFERING : 0, 0, &f)); ei.EndOfFile.QuadPart = s; CHK(nt_sinfo(&f, FileEndOfFileInformation, &ei, sizeof ei, 0, FALSE)); if (v) { if (i && v % sector == 0) CHK(nt_write(&f, 0, ta, v, TRUE)); else CHK(nt_write(&f, 0, ta, v, FALSE)); }
        for (c = 0; c < 7; c++) for (d = 0; d < 6; d++) { ULONG o = to[c], l = tl[d], x; why = 0; memset(r, 0xDD, sizeof r); cas++; if (d & 1) f.fo->Flags &= ~FO_SYNCHRONOUS_IO; st = nt_read(&f, o, r, l, TRUE, &got); f.fo->Flags |= FO_SYNCHRONOUS_IO; att = o >= s ? 0 : s - o < l ? s - o : l; if (o >= s) { if (st != STATUS_END_OF_FILE) why = "pas de fin de fichier"; } else if (st) why = "refusee"; else if (got != att) why = "longueur fausse"; else for (x = 0; x < att; x++) if (r[x] != (o + x < v ? ta[o + x] : 0)) { why = o + x < v ? "contenu faux" : r[x] == 0xDD ? "tampon pas ecrit" : "ancien contenu"; break; }
            if (why && bad++ < 30) out("  directe, valide %u, taille %u, place %u, longueur %u, %s : %s, %08x, %u octets\n", v, s, o, l, i ? "sans cache" : "cache", why, st, got); }
        nt_close(&f); }
    CHK(partir()); td->removed = TRUE; settle(); VirtualFree(big_, 0, 0x8000); if (bad) die("directe : %u cas faux sur %u", bad, cas); out("lectures sans cache : %u cas, longueur et contenu justes\n", cas);
}
/* demandes sans attente : 32 ecritures ou lectures a la fois, le disque les garde toutes avant d'en finir une. Combien arrivent ensemble jusqu'au disque ? */
static void paralleles(ULONG sector)
{
    const ULONGLONG size = 8 << 20; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static UCHAR b[32][4096], voulu[1 << 20], r[1 << 20]; static IO_STATUS_BLOCK is[32]; static KEVENT ev[32]; ULONG k, n, i, t, at[32], got; fk_file f, g; NTSTATUS st;
    static const char *nom[] = { "fichier jamais lu par le cache", "fichier passe par le cache", "fichier projete par un programme", "fichier encore ouvert avec cache" };
    for (k = 0; k < 16; k++) { fk_disk *d = fk_alloc(sizeof *d); BOOLEAN lit = !!(k & 1); ULONG sorte = k >> 1 & 3; td = d; big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size; if (fatx_format(&io, size, sector, 4096 / sector, 0, 0x31)) die("paralleles : formatage"); fk_new_disk(td, big_, size, sector); td->hotplug = k >> 3; CHK(fk_mount(td));
        for (i = 0; i < sizeof voulu; i++) voulu[i] = (UCHAR)(i * 7 + i / 4096); CHK(nt_open(td, "\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_CREATE, FILE_NO_INTERMEDIATE_BUFFERING, 0, &f)); CHK(nt_write(&f, 0, voulu, sizeof voulu, TRUE)); nt_close(&f); CHK(partir()); settle(); CHK(fk_mount(td));
        if (sorte) { CHK(nt_open(td, "\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &g)); CHK(nt_read(&g, 0, r, sizeof r, FALSE, &got)); if (sorte < 3) nt_close(&g); }
        CHK(nt_open(td, "\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, FILE_NO_INTERMEDIATE_BUFFERING, 0, &f)); f.fo->Flags &= ~FO_SYNCHRONOUS_IO; fk_async = fk_tenir = TRUE; fk_tenus = fk_tenus_max = fk_serre = fk_leves = fk_travaux = 0;
        for (t = 0; t < 4; t++) { for (n = 0; n < 32; n++) { at[n] = (n * 37 + t * 11) % 256 * 4096; if (!lit) for (i = 0; i < 4096; i++) b[n][i] = voulu[at[n] + i] = (UCHAR)(i * 3 + n * 5 + t + 1); st = nt_envoi(&f, lit ? IRP_MJ_READ : IRP_MJ_WRITE, at[n], b[n], 4096, &is[n], &ev[n]); if (st && st != STATUS_PENDING) die("paralleles : %08x", st); } while (fk_lacher()) fk_pump(); fk_pump(); while (fk_lacher()) fk_pump();
            for (n = 0; n < 32; n++) { if (!ev[n].Header.SignalState) die("paralleles : demande jamais finie"); if (is[n].Status || is[n].Information != 4096) die("paralleles : %08x, %u octets", is[n].Status, (ULONG)is[n].Information); if (lit && memcmp(b[n], voulu + at[n], 4096)) die("paralleles : lu faux"); } }
        fk_tenir = fk_async = FALSE; f.fo->Flags |= FO_SYNCHRONOUS_IO; out("32 %s a la fois, %s, %s : jusqu'a %u ensemble au disque, %u attentes, %u exceptions, %u passees a un autre fil\n", lit ? "lectures" : "ecritures", nom[sorte], k >> 3 ? "suppression rapide" : "interne", fk_tenus_max, fk_serre, fk_leves, fk_travaux);
        CHK(nt_read(&f, 0, r, sizeof r, TRUE, &got)); if (got != sizeof r || memcmp(r, voulu, sizeof r)) die("paralleles : contenu faux sans cache"); if (sorte == 3) { CHK(nt_read(&g, 0, r, sizeof r, FALSE, &got)); if (memcmp(r, voulu, sizeof r)) die("paralleles : contenu faux avec cache"); nt_close(&g); }
        nt_close(&f); settle(); CHK(partir()); td->removed = TRUE; settle(); VirtualFree(big_, 0, 0x8000); }
}
/* les memes, mais le disque part ou refuse pendant qu'il en tient : chacune finit, une seule fois, avec une erreur ou un contenu juste, et aucun verrou ne reste */
static void orphelines(ULONG sector)
{
    const ULONGLONG size = 8 << 20; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static UCHAR b[16][8192], voulu[1 << 20], r[1 << 20]; static IO_STATUS_BLOCK is[16]; static KEVENT ev[16]; ULONG k, n, i, got, cas = 0, erreurs = 0, lk; fk_file f, g; NTSTATUS st;
    for (k = 0; k < 96; k++) { BOOLEAN lit = !!(k & 1), ouvert = !!(k & 2), retrait = !!(k & 4), rapide = !!(k & 8); ULONG avant = k >> 4; td = fk_alloc(sizeof *td); big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size; if (fatx_format(&io, size, sector, 4096 / sector, 0, 0x32)) die("orphelines : formatage"); fk_new_disk(td, big_, size, sector); td->hotplug = rapide; CHK(fk_mount(td));
        for (i = 0; i < sizeof voulu; i++) voulu[i] = (UCHAR)(i * 11 + i / 4096); CHK(nt_open(td, "\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_CREATE, FILE_NO_INTERMEDIATE_BUFFERING, 0, &f)); CHK(nt_write(&f, 0, voulu, sizeof voulu, TRUE)); nt_close(&f); CHK(partir()); settle(); CHK(fk_mount(td));
        if (ouvert) { CHK(nt_open(td, "\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &g)); CHK(nt_read(&g, 0, r, sizeof r, FALSE, &got)); }
        CHK(nt_open(td, "\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, FILE_NO_INTERMEDIATE_BUFFERING, 0, &f)); lk = fk_locked_resources(); f.fo->Flags &= ~FO_SYNCHRONOUS_IO; fk_async = fk_tenir = TRUE;
        for (n = 0; n < 16; n++) { ULONG l = n & 1 ? 8192 : 4096; if (n == avant * 3) { if (retrait) td->removed = TRUE; else if (lit) td->fail_reads = TRUE; else { td->cut = td->writes + 1; td->cut_mode = 3; } } for (i = 0; i < l; i++) if (!lit) b[n][i] = voulu[n * 8192 + i]; st = nt_envoi(&f, lit ? IRP_MJ_READ : IRP_MJ_WRITE, n * 8192, b[n], l, &is[n], &ev[n]); }
        for (i = 0; i < 4; i++) { while (fk_lacher()) fk_pump(); fk_pump(); }
        for (n = 0; n < 16; n++, cas++) { if (!ev[n].Header.SignalState) die("orphelines, cas %u : demande %u jamais finie", k, n); if (is[n].Status) erreurs++; else if (is[n].Information != (n & 1 ? 8192u : 4096u) || (lit && memcmp(b[n], voulu + n * 8192, is[n].Information))) die("orphelines, cas %u : demande %u, longueur ou contenu faux", k, n); }
        fk_tenir = fk_async = FALSE; f.fo->Flags |= FO_SYNCHRONOUS_IO; if (fk_locked_resources() > lk) die("orphelines, cas %u : %u verrou(s) reste(s) pris", k, fk_locked_resources() - lk);
        if (!retrait) { td->fail_reads = FALSE; td->cut = td->cut_mode = 0; CHK(nt_read(&f, 0, r, sizeof r, TRUE, &got)); if (memcmp(r, voulu, sizeof r)) die("orphelines, cas %u : contenu faux ensuite", k); }
        nt_close(&f); if (ouvert) nt_close(&g); partir(); settle(); td->removed = TRUE; settle(); VirtualFree(big_, 0, 0x8000); }
    if (erreurs < cas / 4) die("orphelines : trop peu d'erreurs, %u sur %u", erreurs, cas); out("disque qui part ou refuse pendant des demandes sans attente : %u demandes, %u erreurs rendues, toutes finies, aucun verrou reste\n", cas, erreurs);
}
/* un bloc de dossier pas lu, faute de memoire ou parce que le disque refuse, ne vaut pas "absent" ni "vide" : ni second nom, ni dossier plein efface.
   Et un volume plein sans journal, comme une console le laisse : tout s'efface. */
static void absent(ULONG sector)
{
    const ULONGLONG size = 6 << 20; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static fatx_vol fv; fatx_node e, d; fatx_report rep; UCHAR *ref = VirtualAlloc(0, size, 0x3000, 4); ULONG k, n, i, cas = 0, refus = 0, got; fk_file f, g; NTSTATUS st, s2; char q[16];
    big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size;
    if (fatx_format(&io, size, sector, 4096 / sector, 0, 0x79) || fatx_mount(&fv, &io, size, sector, 0) || fatx_mkdir(&fv, "\\d") || fatx_mkdir(&fv, "\\d\\plein")) die("absent : preparation");
    for (i = 0; i < 400; i++) { memcpy(q, "\\d\\x000", 8); q[4] = (char)('0' + i / 100); q[5] = (char)('0' + i / 10 % 10); q[6] = (char)('0' + i % 10); q[7] = 0; if (fatx_create(&fv, q, 0, &e)) die("absent : fichier"); } if (fatx_create(&fv, "\\d\\plein\\dedans", 0, &e)) die("absent : dedans"); fatx_unmount(&fv); memcpy(ref, big_, size);
    for (k = 0; k < 24; k++) for (n = 0; n < 90; n++) {     /* 1 : suppression rapide ; k / 2 % 4 : creer un nom qui existe, creer un nouveau nom, effacer un dossier plein, renommer vers un nom qui existe ; k / 8 : une demande refusee, toutes, lectures refusees par le disque */
        ULONG quoi = k / 2 % 4, par = k / 8; ULONG64 rl[32]; FILE_DISPOSITION_INFORMATION di; FILE_RENAME_INFORMATION *ri = (void *)rl; static const WCHAR vers[] = L"x390";
        memcpy(big_, ref, size); td = fk_alloc(sizeof *td); fk_new_disk(td, big_, size, sector); td->hotplug = k & 1; CHK(fk_mount(td)); g.fo = f.fo = 0; cas++; s2 = 0;
        if (par == 2) { if (n) break; td->fail_reads = TRUE; } else { fk_oom_at = n; fk_oom_len = par ? ~0u : 1; fk_oom_back = 900; fk_oom_n = fk_oom_denied = 0; fk_oom = TRUE; }
        switch (quoi) { case 0: st = nt_open(td, "\\d\\x390", FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f); break; case 1: st = nt_open(td, "\\d\\neuf", FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f); break;
        case 2: st = nt_open(td, "\\d\\plein", DELETE, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &f); if (!st) { di.DeleteFile = TRUE; st = nt_sinfo(&f, FileDispositionInformation, &di, sizeof di, 0, FALSE); } break;
        default: st = nt_open(td, "\\d\\x001", DELETE, FILE_OPEN, 0, 0, &f); if (!st) { memset(rl, 0, sizeof rl); ri->FileNameLength = 8; memcpy(ri->FileName, vers, 8); st = nt_sinfo(&f, FileRenameInformation, ri, sizeof *ri + 16, 0, FALSE); } }
        fk_oom = FALSE; td->fail_reads = FALSE; got = fk_oom_denied; if (st < 0) refus++; if (f.fo) nt_close(&f); if (st >= 0 && quoi != 1) die("absent, cas %u, demande %u : accepte", k, n);
        settle(); CHK(partir()); td->removed = TRUE; settle(); memset(&rep, 0, sizeof rep); if (fatx_mount(&fv, &io, size, sector, 0) || fatx_check(&fv, 0, &rep) || rep.severe || fatx_lookup(&fv, "\\d\\plein\\dedans", &e) || fatx_lookup(&fv, "\\d\\x390", &e) || fatx_lookup(&fv, "\\d\\x001", &d) || (!fatx_lookup(&fv, "\\d\\neuf", &e)) != (quoi == 1 && st >= 0)) die("absent, cas %u, demande %u : volume faux, %u graves", k, n, rep.severe); fatx_unmount(&fv);
        if (par != 2 && !got) break; }
    out("dossier pas lu, faute de memoire ou refus du disque : %u cas, %u demandes refusees, aucun nom double, aucun dossier plein efface\n", cas, refus);
    for (k = 0; k < 16; k++) {      /* 1 : suppression rapide ; 2 : XTAF ; 4 : d'abord le petit fichier ; 8 : racine pleine aussi */
        memset(big_, 0, size); if (fatx_format(&io, size, sector, 4096 / sector, k >> 1 & 1, 0x7B) || fatx_mount(&fv, &io, size, sector, 0) || fatx_mkdir(&fv, "\\d") || fatx_create(&fv, "\\d\\petit", 0, &e) || fatx_write(&fv, &e, 0, ta, 5000, 0)) die("sature : preparation");
        if (k & 8) for (i = 0; i < 61; i++) { memcpy(q, "\\r00", 5); q[2] = (char)('0' + i / 10); q[3] = (char)('0' + i % 10); if (fatx_create(&fv, q, 0, &e)) die("sature : racine"); }
        if (fatx_create(&fv, "\\gros", 0, &e)) die("sature : gros"); for (i = 0; !fatx_write(&fv, &e, i, ta, 4096, 0); i += 4096) ; fatx_unmount(&fv);
        td = fk_alloc(sizeof *td); fk_new_disk(td, big_, size, sector); td->hotplug = k & 1; CHK(fk_mount(td)); if (libre()) die("sature : %u clusters libres", libre());
        for (i = 0; i < 2; i++) { const char *nom = (i ^ (k >> 2 & 1)) ? "\\gros" : "\\d\\petit"; CHK(nt_open(td, nom, DELETE, FILE_OPEN, 0, 0, &f)); { FILE_DISPOSITION_INFORMATION di; di.DeleteFile = TRUE; if ((st = nt_sinfo(&f, FileDispositionInformation, &di, sizeof di, 0, FALSE))) die("sature, cas %u : effacement refuse, %08x", k, st); } nt_close(&f); if (nt_open(td, nom, FILE_READ_DATA, FILE_OPEN, 0, 0, &f) != STATUS_OBJECT_NAME_NOT_FOUND) die("sature, cas %u : fichier encore la", k); if (!i) { settle(); } }
        settle(); if (!libre()) die("sature : rien de rendu"); CHK(partir()); td->removed = TRUE; settle(); memset(&rep, 0, sizeof rep); if (fatx_mount(&fv, &io, size, sector, 0) || fatx_check(&fv, 0, &rep) || rep.severe || rep.lost_clusters || !fatx_lookup(&fv, "\\gros", &e) || !fatx_lookup(&fv, "\\d\\petit", &e)) die("sature, cas %u : volume faux", k); fatx_unmount(&fv);
    }
    VirtualFree(big_, 0, 0x8000); VirtualFree(ref, 0, 0x8000); out("volume plein sans journal : tout s'efface, 16 cas\n");
}
/* le meme par la chaine complete : lecteur de cartes, fatxvol, fatxfsd. 1 : Windows previent du changement ; 2 : le disque demande
   la verification pour lui-meme, et personne ne la fait ; sinon il refait la demande sans rien dire. */
static void lecteur(UCHAR *img, ULONGLONG size, ULONG sector)
{
    static const char *const quoi[4] = { "copie modifiee", "support vide", "autre taille", "meme support" }; static fk_disk disk[17]; ULONG k, n = letters(), first, was, bad = 0, bit; UCHAR *x[2], *sauve = VirtualAlloc(0, size, 0x3000, 4); fk_file f, g, h; WCHAR name[] = L"\\??\\carte00"; fk_disk *d = &disk[16], *v;
    x[1] = VirtualAlloc(0, size, 0x3000, 4);       /* la copie a servi : un fichier de plus sur chaque volume */
    memcpy(x[1], img, size); fk_new_disk(d, x[1], size, sector); d->removable = TRUE; d->dev->Characteristics |= FILE_REMOVABLE_MEDIA; fk_arrival(d, name); fk_pump(); if (letters() != 2 * n) die("lecteur : %u volumes", letters()); mountall(FALSE);
    for (k = 0; k < nvol; k++) if (vol[k].dev->Characteristics & FILE_REMOVABLE_MEDIA) { CHK(nt_open(&vol[k], "\\ailleurs", FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); CHK(nt_write(&f, 0, ta, 300000, FALSE)); nt_close(&f); } settle();
    fk_timers(); CHK(fk_removal(d, 0)); d->removed = TRUE; fk_removal(d, 2); fk_pump(); settle(); if (letters() != n) die("lecteur : copie encore la");
    for (k = 0; k < 16; k++) {
        ULONG kind = k >> 2; const char *why = 0; NTSTATUS st; d = &disk[k]; name[9] = (WCHAR)('1' + k / 10); name[10] = (WCHAR)('0' + k % 10); x[0] = VirtualAlloc(0, size, 0x3000, 4); memcpy(x[0], img, size);
        fk_new_disk(d, x[0], size, sector); d->removable = TRUE; d->dev->Characteristics |= FILE_REMOVABLE_MEDIA; fk_arrival(d, name); fk_pump(); if (letters() != 2 * n) die("lecteur, cas %u : %u volumes", k, letters()); mountall(FALSE);
        for (bit = 0; !(vol[bit].dev->Characteristics & FILE_REMOVABLE_MEDIA); bit++) ; first = bit; v = &vol[first]; settle(); motif(0, 400000); was = nvol;
        CHK(nt_open(v, "\\grand", FILE_READ_DATA | FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); CHK(nt_write(&f, 0, ta, 300000, FALSE)); CHK(nt_open(v, "\\petit", FILE_WRITE_DATA, FILE_CREATE, 0, 0, &g)); CHK(nt_write(&g, 0, ta, 30000, FALSE)); nt_close(&g);
        if (k & 2) d->dev->Vpb->Flags |= VPB_MOUNTED;
        if (kind != 3) { d->data = VirtualAlloc(0, size, 0x3000, 4); if (kind != 1) memcpy(d->data, x[1], size); if (kind == 2) d->size -= 1 << 20; } d->unit = TRUE; memcpy(sauve, d->data, size);
        if (k & 1) { fk_removal(d, 4); fk_pump(); } settle(); if (kind == 3) { fk_timers(); fk_pump(); settle(); }
        if (kind != 3 && memcmp(sauve, d->data, size)) why = "ecrit sans avoir regarde";
        if (kind != 3 ? nt_write(&f, 0, ta, 4096, FALSE) >= 0 : nt_write(&f, 50, ta + 50, 5000, FALSE) != 0) why = why ? why : "ancien fichier";
        if (kind == 0) { st = nt_open(v, "\\ailleurs", FILE_READ_DATA, FILE_OPEN, 0, 0, &h); if (st) why = why ? why : "copie illisible"; else nt_close(&h); }
        nt_close(&f); settle(); if (!(k & 1)) { fk_removal(d, 4); fk_pump(); settle(); }
        if (kind == 1 && letters() != n) why = why ? why : "volume garde sur un support vide"; if ((kind == 0 || kind == 3) && letters() != 2 * n) why = why ? why : "volumes perdus"; if (kind != 3 && memcmp(sauve, d->data, size)) why = why ? why : "ecrit ensuite";
        if (kind == 3) { CHK(nt_open(v, "\\grand", FILE_READ_DATA, FILE_OPEN, 0, 0, &h)); CHK(nt_read(&h, 0, b, 60000, FALSE, &bit)); if (memcmp(b, ta, 60000)) why = why ? why : "contenu"; nt_close(&h); settle(); }
        if (why) { bad++; out("  lecteur, %s, cas %u : %s\n", quoi[kind], k & 3, why); }
        fk_timers(); fk_removal(d, 0); d->removed = TRUE; fk_removal(d, 2); fk_pump(); settle(); if (letters() != n) die("lecteur : %u volumes a la fin du cas %u", letters(), k); if (d->data != x[0]) VirtualFree(d->data, 0, 0x8000); VirtualFree(x[0], 0, 0x8000);
    }
    VirtualFree(x[1], 0, 0x8000); VirtualFree(sauve, 0, 0x8000); mountall(FALSE); if (bad) die("lecteur de cartes : %u cas faux sur 16", bad); out("lecteur de cartes, avec ou sans annonce de Windows : rien sur la nouvelle carte, volumes d'une autre carte retires\n");
}
static void refusees(ULONG sector)
{
    const ULONGLONG size = 32 << 20; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static fk_disk disk; ULONG usb, i, k, n0 = 0, z0 = 0, n1, z1, bad = 0; fk_file f, g;
    static const char *const quoi[8] = { "fichier absent", "dossier absent", "sous un dossier absent", "creation d'un nom pris", "fichier ouvert comme dossier", "partage refuse", "suppression d'un fichier protege", "nom interdit" };
    for (usb = 0; usb < 2; usb++) {
        big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size; if (fatx_format(&io, size, sector, 4096 / sector, 0, 0x7E)) die("refusees : formatage"); td = &disk; fk_new_disk(td, big_, size, sector); td->hotplug = (UCHAR)usb; CHK(fk_mount(td));
        CHK(nt_open(td, "\\d", FILE_READ_DATA, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f)); nt_close(&f); petits(1); for (i = 0; i < 150; i += 3) { char q[8] = "\\d\\p000"; FILE_BASIC_INFORMATION bi; q[4] = (char)('0' + i / 100); q[5] = (char)('0' + i / 10 % 10); q[6] = (char)('0' + i % 10); memset(&bi, 0, sizeof bi); bi.FileAttributes = FILE_ATTRIBUTE_READONLY; CHK(nt_open(td, q, FILE_WRITE_ATTRIBUTES, FILE_OPEN, 0, 0, &f)); CHK(nt_sinfo(&f, FileBasicInformation, &bi, sizeof bi, 0, FALSE)); nt_close(&f); }
        for (k = 0; k < 8; k++) {
            for (i = 0; i < 3300; i++) {
                char n[24] = "\\d\\n0000", q[24] = "\\d\\p000"; NTSTATUS st; ULONG m = i % 150; n[4] = (char)('0' + i / 1000); n[5] = (char)('0' + i / 100 % 10); n[6] = (char)('0' + i / 10 % 10); n[7] = (char)('0' + i % 10); if (k == 6) m -= m % 3; q[4] = (char)('0' + m / 100); q[5] = (char)('0' + m / 10 % 10); q[6] = (char)('0' + m % 10);
                if (i == 300) { settle(); n0 = fk_blocks(&z0, FALSE); }
                switch (k) {
                case 0: st = nt_open(td, n, FILE_READ_DATA, FILE_OPEN, 0, 0, &f); break;
                case 1: st = nt_open(td, n, FILE_READ_DATA, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &f); break;
                case 2: strcpy(n + 8, "\\fichier"); st = nt_open(td, n, FILE_READ_DATA, i & 1 ? FILE_CREATE : FILE_OPEN, 0, 0, &f); break;
                case 3: st = nt_open(td, q, FILE_WRITE_DATA, FILE_CREATE, i & 1 ? FILE_DIRECTORY_FILE : 0, 0, &f); break;
                case 4: st = nt_open(td, q, FILE_READ_DATA, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &f); break;
                case 5: fk_share = 0; st = nt_open(td, q, FILE_READ_DATA, FILE_OPEN, 0, 0, &g); if (!st) { st = nt_open(td, q, FILE_READ_DATA, FILE_OPEN, 0, 0, &f); nt_close(&g); } fk_share = 7; break;
                case 6: st = nt_open(td, q, i & 1 ? FILE_WRITE_DATA : DELETE, FILE_OPEN, i & 1 ? 0 : FILE_DELETE_ON_CLOSE, 0, &f); break;
                default: n[1] = 'v'; n[2] = '?'; st = nt_open(td, n, FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f); }
                if (!st) die("ouverture acceptee : %s, %u", quoi[k], i);
            }
            settle(); n1 = fk_blocks(&z1, TRUE); if (n1 > n0 || z1 > z0) { bad++; out("  ouvertures refusees, usb %u, %s : %u blocs puis %u, %u octets puis %u\n", usb, quoi[k], n0, n1, z0, z1); }
        }
        CHK(partir()); td->removed = TRUE; settle(); VirtualFree(big_, 0, 0x8000);
    }
    if (bad) die("ouvertures refusees : %u cas sur 16 grossissent", bad); out("3000 ouvertures refusees de noms differents, 8 raisons, volume toujours monte : aucun bloc de plus\n");
}
/* memoire refusee pendant une operation et pendant son annulation : la n-ieme demande seulement, ou toutes a partir d'elle ; puis avec un
   disque qui refuse ses ecritures. Ensuite le volume sert normalement, sans marque d'erreur ni cluster perdu, et les autres fichiers sont intacts */
static const char *const gestesmem[18] = { "creer et ecrire", "creer un dossier et un fichier dedans", "agrandir par le cache", "agrandir sans le cache", "agrandir puis raccourcir", "renommer", "deplacer", "remplacer", "effacer", "reecrire", "reserver la place", "agrandir le dossier", "attributs", "lien symbolique", "jonction", "deplacer des clusters", "verrouiller et rendre", "effacer un dossier" };
static UCHAR tb[1024];
static ULONG lienmem(ULONG tag) { static REPARSE_DATA_BUFFER *r; static ULONG room[256]; const char *t = "\\??\\C:\\cible"; ULONG n = 0, o = tag == IO_REPARSE_TAG_SYMLINK ? 12 : 8; PWCHAR w; r = (void *)room; memset(room, 0, sizeof room); r->ReparseTag = tag; w = (PWCHAR)((UCHAR *)room + 8 + o); while (t[n]) { w[n] = t[n]; n++; } n *= 2; r->SymbolicLinkReparseBuffer.SubstituteNameLength = (USHORT)n; r->SymbolicLinkReparseBuffer.PrintNameOffset = (USHORT)(n + (o == 8 ? 2 : 0)); r->ReparseDataLength = (USHORT)(o + n + (o == 8 ? 4 : 0)); memcpy(tb, room, sizeof room); return 8 + r->ReparseDataLength; }
/* avec redire : une demande refusee faute de memoire est renvoyee avec de la memoire. Les reponses finales sont notees */
static BOOLEAN redire; static ULONG redites, reponses; static NTSTATUS repondu;
#define RE(e) __extension__({ NTSTATUS s_ = (e); if (redire) { if (s_ == STATUS_INSUFFICIENT_RESOURCES) { fk_oom = FALSE; redites++; s_ = (e); repondu = s_; } reponses = (reponses ^ (ULONG)s_) * 16777619u; } s_; })
#define nt_open(...) RE((nt_open)(__VA_ARGS__))
#define nt_write(...) RE((nt_write)(__VA_ARGS__))
#define nt_sinfo(...) RE((nt_sinfo)(__VA_ARGS__))
#define nt_fsctl(...) RE((nt_fsctl)(__VA_ARGS__))
#define nt_rename(...) RE((nt_rename)(__VA_ARGS__))
static void gestemem(int k)
{
    fk_file f; ULONG got, n; FILE_END_OF_FILE_INFORMATION e; FILE_ALLOCATION_INFORMATION al; FILE_DISPOSITION_INFORMATION di; FILE_BASIC_INFORMATION bi; char q[8];
    switch (k) {
    case 0: if (!nt_open(td, "\\neuf", FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)) { nt_write(&f, 0, ta, 60000, FALSE); nt_close(&f); } break;
    case 1: if (!nt_open(td, "\\e", FILE_READ_DATA, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f)) nt_close(&f); if (!nt_open(td, "\\e\\x", FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)) { nt_write(&f, 0, ta, 9000, FALSE); nt_close(&f); } break;
    case 2: case 3: if (!nt_open(td, "\\a", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, k == 3 ? FILE_NO_INTERMEDIATE_BUFFERING : 0, 0, &f)) { nt_write(&f, 40960, ta, 61440, k == 3); nt_close(&f); } break;
    case 4: if (!nt_open(td, "\\a", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)) { e.EndOfFile.QuadPart = 90000; nt_sinfo(&f, FileEndOfFileInformation, &e, sizeof e, 0, FALSE); e.EndOfFile.QuadPart = 5000; nt_sinfo(&f, FileEndOfFileInformation, &e, sizeof e, 0, FALSE); nt_close(&f); } break;
    case 5: case 6: case 7: if (!nt_open(td, "\\a", DELETE | FILE_READ_ATTRIBUTES, FILE_OPEN, 0, 0, &f)) { nt_rename(td, &f, k == 5 ? "\\b" : k == 6 ? "\\d\\a" : "\\c", k == 7); nt_close(&f); } break;
    case 8: case 17: if (!nt_open(td, k == 8 ? "\\a" : "\\v", DELETE, FILE_OPEN, 0, 0, &f)) { di.DeleteFile = TRUE; nt_sinfo(&f, FileDispositionInformation, &di, sizeof di, 0, FALSE); nt_close(&f); } break;
    case 9: if (!nt_open(td, "\\a", FILE_WRITE_DATA, FILE_OVERWRITE, 0, 0, &f)) { nt_write(&f, 0, ta, 30000, FALSE); nt_close(&f); } break;
    case 10: if (!nt_open(td, "\\a", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)) { al.AllocationSize.QuadPart = 100000; nt_sinfo(&f, FileAllocationInformation, &al, sizeof al, 0, FALSE); nt_write(&f, 40000, ta, 9000, FALSE); nt_close(&f); } break;
    case 11: memcpy(q, "\\d\\z0", 6); for (n = 0; n < 4; n++) { q[4] = (char)('0' + n); if (!nt_open(td, q, FILE_WRITE_DATA, FILE_CREATE, n == 3 ? FILE_DIRECTORY_FILE : 0, 0, &f)) nt_close(&f); } break;
    case 12: if (!nt_open(td, "\\a", FILE_WRITE_ATTRIBUTES, FILE_OPEN, 0, 0, &f)) { memset(&bi, 0, sizeof bi); bi.FileAttributes = FILE_ATTRIBUTE_HIDDEN; bi.LastWriteTime.QuadPart = 0x1d00000000000000LL; nt_sinfo(&f, FileBasicInformation, &bi, sizeof bi, 0, FALSE); nt_close(&f); } break;
    case 13: case 14: n = lienmem(k == 13 ? IO_REPARSE_TAG_SYMLINK : IO_REPARSE_TAG_MOUNT_POINT); if (!nt_open(td, "\\lien", FILE_WRITE_ATTRIBUTES | FILE_READ_ATTRIBUTES | DELETE, FILE_CREATE, (k == 14 ? FILE_DIRECTORY_FILE : 0) | FILE_OPEN_REPARSE_POINT, 0, &f)) { nt_fsctl(&f, FSCTL_SET_REPARSE_POINT, tb, n, 0, 0, &got); nt_close(&f); } break;
    case 15: if (!nt_open(td, "\\a", FILE_READ_DATA | FILE_WRITE_ATTRIBUTES, FILE_OPEN, 0, 0, &f)) { MOVE_FILE_DATA m; fk_file v; memset(&m, 0, sizeof m); m.FileHandle = f.fo; m.StartingLcn.QuadPart = 600; m.ClusterCount = 6; if (!nt_open(td, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &v)) { nt_fsctl(&v, FSCTL_MOVE_FILE, &m, sizeof m, 0, 0, &got); nt_close(&v); } nt_close(&f); } break;
    default: if (!nt_open(td, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)) { if (!nt_fsctl(&f, FSCTL_LOCK_VOLUME, 0, 0, 0, 0, &got)) nt_fsctl(&f, FSCTL_UNLOCK_VOLUME, 0, 0, 0, 0, &got); nt_close(&f); }
    }
}
#undef nt_open
#undef nt_write
#undef nt_sinfo
#undef nt_fsctl
#undef nt_rename
/* ce que le disque contient : noms, attributs, tailles et contenus, quels que soient l'ordre et la place. Le journal a part */
static ULONG le(const UCHAR *p, ULONG n) { ULONG v = 0, i; for (i = n; i--; ) v = v << 8 | p[i]; return v; }
static ULONG64 empreinte(const UCHAR *d, ULONGLONG size, ULONG sector)
{
    static ULONG dirs[200]; fatx_geom g; ULONG n = 1, k, c, i; ULONG64 sum = 0; if (fatx_geometry(size, sector, le(d + 8, 4), &g)) return 1; dirs[0] = le(d + 12, 4);
#define AT(c) (d + g.data_off + (ULONGLONG)((c) - 1) * g.cluster_size)
#define NX(c) le(d + 4096 + (ULONGLONG)(c) * g.entry_size, g.entry_size)
    for (k = 0; k < n; k++) for (c = dirs[k], i = 0; c && c <= g.clusters; i += 64) {
        const UCHAR *e; ULONG z, f, j, t; ULONG64 h = 14695981039346656037ull; if (i == g.cluster_size) { i = 0; c = NX(c); if (!c || c > g.clusters) break; } e = AT(c) + i; if (e[0] == 0xFF || !e[0]) break; if (e[0] == 0xE5 || e[0] > 42) continue; if (e[0] == 11 && !memcmp(e + 2, "fatxfsd.jnl", 11)) continue;
        for (j = 0; j < 2u + e[0]; j++) h = (h ^ e[j]) * 1099511628211ull; f = le(e + 0x2C, 4); z = le(e + 0x30, 4); h = (h ^ z ^ k << 24) * 1099511628211ull;
        if (e[1] & 16) { if (n < 200) dirs[n++] = f; } else for (j = 0; j < z; j += t) { ULONG x; if (!f || f > g.clusters) { h ^= 0x123456789ull; break; } t = min(z - j, g.cluster_size); for (x = 0; x < t; x++) h = (h ^ AT(f)[x]) * 1099511628211ull; f = NX(f); }
        sum += h; if (fk_trace) out("    [%u : %.*s, %02x, %u octets, %p]\n", k, e[0], e + 2, e[1], z, h);
    }
    return sum;
}
/* Windows garde en memoire des fichiers fermes, qui tiennent le volume. Apres un demontage force, la purge faite au retrait
   ferme le dernier : le volume doit rester jusqu'a la fin de la purge, puis partir. */
static void purge(ULONG sector)
{
    const ULONGLONG size = 32 << 20; static fk_disk disk[80]; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; ULONG k, t, maps = fk_maps(), last = 0, tenus = 0; fk_file f, h, g, r; big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size;
    for (t = 0; t < 2; t++) for (k = 0; k < 40; k++) {      /* k % 5 : arrachage, retrait, retrait demande, volumes invalides, rien ; 5 : demontage force ; 10 : suppression rapide ; 20 : un fichier reste ouvert pendant le demontage */
        ULONG fin = k % 5, n; memset(big_, 0, size); if (fatx_format(&io, size, sector, 16384 / sector, k / 10 & 1, 0x71)) die("purge : formatage"); td = &disk[t * 40 + k]; fk_new_disk(td, big_, size, sector); td->hotplug = k / 10 & 1; CHK(fk_mount(td)); fk_keep = TRUE;
        CHK(nt_open(td, "\\d", FILE_READ_DATA, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f)); nt_close(&f); CHK(nt_open(td, "\\d\\e", FILE_READ_DATA, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f)); nt_close(&f);
        CHK(nt_open(td, "\\d\\e\\f", FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); CHK(nt_write(&f, 0, ta, 50000, FALSE)); CHK(nt_open(td, "\\g", FILE_WRITE_DATA, FILE_CREATE, 0, 0, &g)); CHK(nt_write(&g, 0, ta, 50000, FALSE)); CHK(nt_open(td, "\\", FILE_READ_DATA, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &r));
        nt_close(&f); if (k < 20) nt_close(&g); if (k / 5 & 1) CHK(partir()); if (k >= 20) { nt_write(&g, 50000, ta, 50000, FALSE); nt_close(&g); } n = fk_maps() - maps; tenus += n != 0;
        switch (fin) { case 0: nt_pnp(td, IRP_MN_SURPRISE_REMOVAL); nt_close(&r); td->removed = TRUE; nt_pnp(td, IRP_MN_REMOVE_DEVICE); break; case 1: nt_close(&r); nt_pnp(td, IRP_MN_REMOVE_DEVICE); break; case 2: nt_close(&r); nt_pnp(td, IRP_MN_QUERY_REMOVE_DEVICE); nt_pnp(td, IRP_MN_REMOVE_DEVICE); break;
        case 3: CHK(fk_invalidate(&r)); nt_close(&r); break; default: nt_close(&r); if (!(k / 5 & 1)) CHK(partir()); }
        td->removed = TRUE; fk_keep = FALSE; settle(); if (fk_maps() != maps) { fk_dump(); die("purge, cas %u : %u fichiers restent en memoire", k, fk_maps() - maps); }
        if (k == 39) { if (t && fk_leaks() > last + 80) { fk_dump(); die("purge : memoire perdue, %u blocs, %u avant", fk_leaks(), last); } last = fk_leaks(); }
    }
    VirtualFree(big_, 0, 0x8000); if (!tenus) die("purge : aucun fichier garde en memoire"); out("fichiers fermes gardes en memoire : demontage force, arrachage, retrait et volumes invalides, le volume part apres la purge (%u cas sur 80 avec fichiers)\n", tenus);
}
/* Windows tient encore une page (une lecture en cours, un autre driver) : chaque operation attend une seconde au plus en tout, puis rend la main */
static void retenue(ULONG sector)
{
    static const char *const quoi[8] = { "verrouillage", "demontage force", "arrachage", "retrait demande", "remplacement", "volumes invalides", "taille valide", "verification" };
    const ULONGLONG size = 32 << 20; static fk_disk disk[32]; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; ULONG k, maps = fk_maps(), got, i; fk_file f, r; NTSTATUS st = 0; big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size;
    for (k = 0; k < 32; k++) {      /* 8 : pour toujours ; 16 : aussi les dossiers et la table */
        char q[4] = "\\a"; ULONG fin = k % 8, d; BOOLEAN court = !(k & 8); memset(big_, 0, size); if (fatx_format(&io, size, sector, 16384 / sector, 0, 0x73)) die("retenue : formatage"); td = &disk[k]; fk_new_disk(td, big_, size, sector); CHK(fk_mount(td)); fk_keep = TRUE; CHK(nt_open(td, "\\d", FILE_READ_DATA, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f)); nt_close(&f);
        for (i = 0; i < 5; i++) { q[1] = (char)('a' + i * 5); CHK(nt_open(td, q, FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); CHK(nt_write(&f, 0, ta, 50000, FALSE)); nt_close(&f); } CHK(nt_open(td, "\\", FILE_READ_DATA, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &r));
        fk_dodo = fk_retenues = 0; fk_toutes = k >> 4; fk_retient = court ? 3 : ~0u; if (fin < 4 && fin != 2) { nt_close(&r); r.fo = 0; }
        switch (fin) {
        case 0: st = verrou(TRUE); if (st >= 0) nt_close(&tw); break; case 1: st = partir(); break; case 2: nt_pnp(td, IRP_MN_SURPRISE_REMOVAL); nt_close(&r); r.fo = 0; td->removed = TRUE; st = nt_pnp(td, IRP_MN_REMOVE_DEVICE); st = 0; break;
        case 3: st = nt_pnp(td, IRP_MN_QUERY_REMOVE_DEVICE); nt_pnp(td, st < 0 ? IRP_MN_CANCEL_REMOVE_DEVICE : IRP_MN_REMOVE_DEVICE); break;
        case 4: st = nt_open(td, "\\a", FILE_WRITE_DATA, FILE_OVERWRITE, 0, 0, &f); if (st >= 0) nt_close(&f); break; case 5: st = fk_invalidate(&r); break;
        case 6: { FILE_VALID_DATA_LENGTH_INFORMATION v; FILE_END_OF_FILE_INFORMATION e; CHK(nt_open(td, "\\a", FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); e.EndOfFile.QuadPart = 90000; CHK(nt_sinfo(&f, FileEndOfFileInformation, &e, sizeof e, 0, FALSE)); v.ValidDataLength.QuadPart = 80000; st = nt_sinfo(&f, FileValidDataLengthInformation, &v, sizeof v, 0, FALSE); nt_close(&f); break; }
        default: td->dev->Flags |= DO_VERIFY_VOLUME; st = nt_open(td, "\\a", FILE_READ_DATA, FILE_OPEN, 0, 0, &f); if (st >= 0) nt_close(&f); }
        d = fk_dodo; out("  retenue, %s%s%s : %08x, %u refus, %u attentes\n", quoi[fin], court ? "" : ", sans fin", k & 16 ? ", dossiers aussi" : "", st, fk_retenues, d);
        if (d > 320) die("retenue : %s attend %u fois 10 ms", quoi[fin], d); if (court && st < 0) die("retenue : %s refuse %08x", quoi[fin], st); if (fk_locked_resources()) die("retenue : %u verrous restes", fk_locked_resources());
        fk_retient = 0; if (fin == 4 || fin > 5 || (fin < 4 && st < 0)) { if (!td->removed) for (i = 1; i < 5; i++) { q[1] = (char)('a' + i * 5); CHK(nt_open(td, q, FILE_READ_DATA, FILE_OPEN, 0, 0, &f)); CHK(nt_read(&f, 0, b, 50000, FALSE, &got)); nt_close(&f); if (got != 50000 || memcmp(b, ta, 50000)) die("retenue : contenu de %s", q); } }
        if (r.fo) nt_close(&r); if (!td->removed && fin != 1 && fin != 5) partir(); nt_pnp(td, IRP_MN_SURPRISE_REMOVAL); td->removed = TRUE; nt_pnp(td, IRP_MN_REMOVE_DEVICE); fk_keep = FALSE; settle(); if (fk_maps() != maps) { fk_dump(); die("retenue, %s : %u fichiers restent en memoire", quoi[fin], fk_maps() - maps); }
    }
    VirtualFree(big_, 0, 0x8000); out("page tenue par Windows : aucune attente sans fin, rien de perdu (32 cas)\n");
}
/* un programme cree des fichiers sans arret pendant que le volume est verrouille ou retire : chaque demande finit, avec un nombre
   d'attentes et d'ecritures borne, et tous les fichiers fermes avant la fin sont relus entiers */
static ULONG sf_n, sf_tours, sf_refus;
static void sf_cree(void)
{
    char q[6] = "\\0000"; ULONG i, j, n; fk_file f; PIRP t = IoGetTopLevelIrp(); if (++sf_tours > 200) die("creesans : attente reprise sans fin"); IoSetTopLevelIrp(0);
    for (i = 0; i < 20; i++) { for (n = sf_n, j = 4; j; j--, n /= 10) q[j] = (char)('0' + n % 10); if (nt_open(td, q, FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f) < 0) { sf_refus++; break; } CHK(nt_write(&f, 0, ta, 20000, FALSE)); nt_close(&f); sf_n++; }
    IoSetTopLevelIrp(t);
}
static void creesans(ULONG sector)
{
    static const char *const quoi[4] = { "verrouillage", "retrait demande", "demontage force", "arrachage" }; const ULONGLONG size = 64 << 20; static fk_disk disk[32]; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; ULONG k, i, j, n, w, got; fk_file f; NTSTATUS st = 0;
    big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size; motif(0, 20000);
    for (k = 0; k < 32; k++) {      /* k % 4 ; 4 : suppression rapide ; 8 : Windows garde les fichiers fermes ; 16 : dix demandes de suite */
        char q[6] = "\\0000"; static fatx_vol fv; fatx_node e; uint32_t lu; fatx_report rep; ULONG avant, most = 0, tours = 0; memset(big_, 0, size); if (fatx_format(&io, size, sector, 16384 / sector, 0, 0x76)) die("creesans : formatage"); td = &disk[k]; fk_new_disk(td, big_, size, sector); td->hotplug = k >> 2 & 1; CHK(fk_mount(td)); fk_keep = k >> 3 & 1;
        sf_n = sf_tours = sf_refus = 0; for (i = 0; i < 5; i++) sf_cree();
        for (j = 0; j < (k & 16 ? 10u : 1u); j++) {
            sf_tours = 0; w = td->writes; fk_attente = sf_cree; avant = sf_n;
            switch (k & 3) { case 0: st = verrou(FALSE); break; case 1: st = nt_pnp(td, IRP_MN_QUERY_REMOVE_DEVICE); fk_attente = 0; nt_pnp(td, IRP_MN_CANCEL_REMOVE_DEVICE); break; case 2: st = partir(); break; default: fk_attente = 0; avant = sf_n; settle(); fk_attente = sf_cree; nt_pnp(td, IRP_MN_SURPRISE_REMOVAL); td->removed = TRUE; st = nt_pnp(td, IRP_MN_REMOVE_DEVICE); }
            fk_attente = 0; w = td->writes - w; most = max(most, w); tours = max(tours, sf_tours); if (fk_locked_resources()) die("creesans : verrous restes"); if (w > 60 * 20) die("creesans, %s : %u ecritures", quoi[k & 3], w); if ((k & 3) == 3) break; sf_cree();
        }
        fk_attente = 0; fk_keep = FALSE; if (!td->removed) { settle(); CHK(partir()); td->removed = TRUE; } settle();
        memset(&rep, 0, sizeof rep); if (fatx_mount(&fv, &io, size, sector, 0) || fatx_check(&fv, 0, &rep) || rep.severe) die("creesans, cas %u : volume abime", k);
        for (i = 0; i < sf_n; i++) { for (n = i, j = 4; j; j--, n /= 10) q[j] = (char)('0' + n % 10); if (fatx_lookup(&fv, q, &e) || e.size != 20000 || fatx_read(&fv, &e, 0, b, 20000, &lu) || lu != 20000 || memcmp(b, ta, 20000)) die("creesans, cas %u : fichier %u sur %u perdu", k, i, sf_n); } fatx_unmount(&fv);
        out("  fichiers crees sans arret, %s%s%s%s : %08x, %u fichiers, %u attentes, %u ecritures au plus par demande\n", quoi[k & 3], k & 4 ? ", suppression rapide" : "", k & 8 ? ", fermes gardes" : "", k & 16 ? ", dix fois" : "", st, sf_n, tours, most);
    }
    VirtualFree(big_, 0, 0x8000); out("fichiers crees sans arret pendant un verrouillage, un retrait, un demontage force : aucune attente sans fin, rien de perdu (32 cas)\n");
}
/* un autre programme (un antivirus, par exemple) ouvre ou lit sans le cache un fichier qui vient d'etre ecrit : le reste du fichier, pas
   encore sur le disque, ne doit jamais etre jete, meme si le disque a refuse l'ecriture a ce moment-la */
static void cotesans(ULONG sector)
{
    const ULONGLONG size = 8 << 20; static fk_disk disk[192]; static UCHAR r[300000]; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static fatx_vol fv; fatx_node e; uint32_t lu; ULONG k, i, got, bad = 0, refus = 0, vague, pris = 0; fk_file f, g; NTSTATUS st; big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size; for (i = 0; i < sizeof r; i++) ta[i] = (UCHAR)(i * 29 + (i >> 12) + 5);
    for (k = 0; k < 192; k++) {     /* 1 : suppression rapide ; 2 : le fichier cree reste ouvert ; 4 : lecture d'un morceau ; 8 : ecriture d'un autre contenu, sans cache ; 16 : poignee sans cache deja ouverte, puis fermeture de l'autre ; k / 32 : aucun refus, refus passager, tout refuse, manque de memoire, page partielle, retour par la minuterie */
        ULONG quoi = k / 32; memset(big_, 0, size); if (fatx_format(&io, size, sector, 4096 / sector, 0, 0x78)) die("cotesans : formatage"); td = &disk[k]; fk_new_disk(td, big_, size, sector); td->hotplug = k & 1; CHK(fk_mount(td)); g.fo = 0; vague = 0; for (i = 0; i < sizeof r; i++) ta[i] = (UCHAR)(i * 29 + (i >> 12) + 5);
        CHK(nt_open(td, "\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); if (k & 16) CHK(nt_open(td, "\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, FILE_NO_INTERMEDIATE_BUFFERING, 0, &g)); CHK(nt_write(&f, 0, ta, sizeof r, FALSE));
        if (quoi == 1) { td->cut = td->writes + 2; td->cut_mode = 2; } if (quoi == 2 || quoi == 5) { td->cut = td->writes + 1; td->cut_mode = 3; } if (quoi == 3) { fk_oom_at = 0; fk_oom_len = ~0u; fk_oom_back = 110; fk_oom_n = fk_oom_denied = 0; fk_oom = TRUE; }
        if (!(k & 2)) nt_close(&f); if (!g.fo && nt_open(td, "\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, FILE_NO_INTERMEDIATE_BUFFERING, 0, &g)) g.fo = 0;
        if (g.fo && k & 4) for (i = 0; i < 300000 / 65536; i += 2) { st = nt_read(&g, i * 65536 + (quoi == 4 ? sector : 0), r, quoi == 4 ? sector : 16384, TRUE, &got); refus += st < 0; if (!st && got != (quoi == 4 ? sector : 16384)) die("cotesans, cas %u : lecture sans cache de %u octets, sans erreur", k, got); if (!st && memcmp(r, ta + i * 65536 + (quoi == 4 ? sector : 0), got)) die("cotesans, cas %u : lecture fausse", k); }
        if (g.fo && k & 8) { ULONG o = 65536 + (quoi == 4 ? sector : 0), l = quoi == 4 ? sector : 8192; static UCHAR neuf[8192]; for (i = 0; i < l; i++) neuf[i] = (UCHAR)(ta[o + i] ^ 0xA5); if (nt_write(&g, o, neuf, l, TRUE) < 0) { refus++; vague = o + 1; } else { memcpy(ta + o, neuf, l); pris++; } }
        if (k & 2 && k & 16) { nt_close(&f); f.fo = 0; } if (quoi == 5) { fk_timers(); fk_pump(); } refus += td->cut && td->writes >= td->cut; fk_oom = FALSE; td->cut = td->cut_mode = 0;
        if (g.fo) nt_close(&g); if (k & 2 && f.fo) nt_close(&f); settle(); CHK(partir()); td->removed = TRUE; settle();
        if (fatx_mount(&fv, &io, size, sector, 0) || fatx_lookup(&fv, "\\f", &e) || e.size != sizeof r || fatx_read(&fv, &e, 0, r, sizeof r, &lu) || lu != sizeof r || (vague && (memcpy(r + vague - 1, ta + vague - 1, quoi == 4 ? sector : 8192), 0)) || memcmp(r, ta, sizeof r)) { if (bad++ < 40) { for (i = 0; i < sizeof r && r[i] == ta[i]; i++) ; out("  cotesans, cas %u : contenu faux a %u, taille %u\n", k, i, e.size); } } fatx_unmount(&fv);
    }
    VirtualFree(big_, 0, 0x8000); if (bad || refus < 20 || pris < 40) die("cotesans : %u cas faux, %u refus", bad, refus); out("fichier neuf ouvert, lu ou ecrit sans cache par un autre programme, avec et sans refus du disque : 192 cas, %u refus, rien de jete\n", refus);
}
/* le disque refuse l'ecriture differee d'une page et Windows l'oublie (constat de ReiserFS) : CcFlushCache reussit ensuite. Le vidage demande
   apres doit rendre l'erreur si une partie du fichier n'est pas sur le disque, aussi quand le cache a ete jete entre les deux */
static void oubliees(ULONG sector)
{
    static const char *const quoi[8] = { "rien entre les deux", "autre poignee sans cache ouverte", "poignee avec cache fermee, une sans cache reste", "ecriture sans cache ailleurs", "lecture sans cache", "verrouillage essaye", "dossier renomme", "tout le fichier reecrit" };
    const ULONGLONG size = 8 << 20; static fk_disk disk[384]; static UCHAR r[300000]; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static fatx_vol fv; fatx_node e; uint32_t lu; ULONG k, i, got, bad = 0, perdus = 0, dits = 0, bons = 0; fk_file f, g, h; NTSTATUS st; big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size;
    for (k = 0; k < 384; k++) {     /* k % 8 : ce qui se passe entre le refus et le vidage ; 8 : suppression rapide ; 16 : une seule ecriture refusee, sinon toutes ; k / 32 : numero de l'ecriture refusee */
        ULONG q = k % 8; BOOLEAN faux; memset(big_, 0, size); if (fatx_format(&io, size, sector, 4096 / sector, 0, 0x7B)) die("oubliees : formatage"); td = &disk[k]; fk_new_disk(td, big_, size, sector); td->hotplug = k >> 3 & 1; CHK(fk_mount(td)); for (i = 0; i < sizeof r; i++) ta[i] = (UCHAR)(i * 41 + (i >> 12) + 3); g.fo = 0;
        CHK(nt_open(td, "\\d", FILE_READ_DATA, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &h)); nt_close(&h); CHK(nt_open(td, "\\d\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); if (q >= 2 && q <= 4) CHK(nt_open(td, "\\d\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, FILE_NO_INTERMEDIATE_BUFFERING, 0, &g));
        CHK(nt_write(&f, 0, ta, sizeof r, FALSE)); CHK(nt_flush(&f)); for (i = 0; i < sizeof r; i++) ta[i] ^= 0x5A; td->cut = td->writes + 1 + k / 32; td->cut_mode = k & 16 ? 2 : 3; fk_forget = 2; st = nt_write(&f, 0, ta, sizeof r, FALSE); fk_timers(); fk_pump(); settle(); fk_forget = 0; td->cut = td->cut_mode = 0;
        switch (q) {
        case 1: CHK(nt_open(td, "\\d\\f", FILE_READ_DATA, FILE_OPEN, FILE_NO_INTERMEDIATE_BUFFERING, 0, &g)); break;
        case 2: nt_close(&f); f.fo = 0; break;
        case 3: if (nt_write(&g, 8192, ta + 8192, 4096, TRUE) < 0) st = -1; break;
        case 4: nt_read(&g, 0, r, 65536, TRUE, &got); break;
        case 5: verrou(FALSE); break;
        case 6: if (nt_open(td, "\\d", DELETE, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &h) >= 0) { struct { FILE_RENAME_INFORMATION i; WCHAR n[8]; } ri; memset(&ri, 0, sizeof ri); ri.i.FileNameLength = 2; ri.i.FileName[0] = 'e'; nt_sinfo(&h, FileRenameInformation, &ri, sizeof ri, 0, FALSE); nt_close(&h); } break;
        case 7: st = nt_write(&f, 0, ta, sizeof r, FALSE); break; }
        if (st >= 0) st = nt_flush(f.fo ? &f : &g); if (f.fo) nt_close(&f); if (g.fo) nt_close(&g); settle(); CHK(partir()); td->removed = TRUE; settle();
        if (fatx_mount(&fv, &io, size, sector, 0) || (fatx_lookup(&fv, "\\d\\f", &e) && fatx_lookup(&fv, "\\e\\f", &e)) || e.size != sizeof r || fatx_read(&fv, &e, 0, r, sizeof r, &lu) || lu != sizeof r) die("oubliees, cas %u : fichier", k); faux = !!memcmp(r, ta, sizeof r); fatx_unmount(&fv);
        perdus += faux; if (faux && st < 0) dits++; if (!faux && st >= 0) bons++; if (faux && st >= 0 && bad++ < 40) { for (i = 0; r[i] == ta[i]; i++) ; out("  oubliees, %s, cas %u : vidage reussi, contenu faux a %u\n", quoi[q], k, i); }
    }
    VirtualFree(big_, 0, 0x8000); if (bad || perdus < 40) die("oubliees : %u vidages reussis apres une perte, %u pertes", bad, perdus); out("page refusee par le disque puis oubliee par Windows : 384 cas, %u pertes, %u dites par le vidage, %u sans perte\n", perdus, dits, bons);
}
/* la meme perte, avant tout vidage demande par un programme : l'ancien contenu du disque n'est jamais rendu sans erreur, la derniere copie, en
   memoire, n'est pas jetee, une ecriture immediate ne repond pas "reussi", et une fois le fichier reecrit ou ferme tout redevient normal */
static ULONG vi_refus, vi_bons;
static void vi_lit(fk_file *h, const UCHAR *juste, BOOLEAN sans, ULONG sector, const char *quoi, ULONG k)
{
    static UCHAR r[65536]; ULONG o, got, l; NTSTATUS st;
    for (o = 0; o < 300000; o += 65536) { l = min(65536, (300000 - o + 4095) & ~4095u); got = 0; st = nt_read(h, o, r, l, sans, &got); if (st < 0) vi_refus++; else { vi_bons++; if (got != min(l, 300000 - o) || memcmp(r, juste + o, got)) { ULONG i; for (i = 0; i < got && r[i] == juste[o + i]; i++) ; die("vieilles, %s, cas %u : ancien contenu rendu sans erreur a %u", quoi, k, o + i); } } }
}
static void vieilles(ULONG sector)
{
    static const char *const quoi[8] = { "lecture sans cache", "lecture sans cache, l'autre programme a ferme", "ecriture sans cache d'une partie de page", "taille valide", "ecriture immediate", "ecriture immediate par MDL", "volume verrouille ou ouvert seul, dossier renomme", "fichier reecrit" };
    const ULONGLONG size = 8 << 20; static fk_disk disk[384]; static UCHAR r[300000], ecrit[300000]; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static fatx_vol fv; fatx_node e; uint32_t lu; ULONG k, i, n, faux_st = 0, n_f = 0; fk_file f, g, h; NTSTATUS st; PMDL m; big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size; vi_refus = vi_bons = 0;
    for (k = 0; k < 384; k++) {     /* k % 8 : voir quoi ; 8 : suppression rapide ; 16 : une seule ecriture refusee ; k / 32 : numero de l'ecriture refusee */
        ULONG q = k % 8; BOOLEAN faux; ULONG wt = q == 4 || q == 5 ? FILE_WRITE_THROUGH : 0; memset(big_, 0, size); if (fatx_format(&io, size, sector, 4096 / sector, 0, 0x7C)) die("vieilles : formatage"); td = &disk[k]; fk_new_disk(td, big_, size, sector); td->hotplug = k >> 3 & 1; CHK(fk_mount(td)); for (i = 0; i < sizeof r; i++) ta[i] = (UCHAR)(i * 43 + (i >> 12) + 9); g.fo = 0; st = 0;
        CHK(nt_open(td, "\\d", FILE_READ_DATA, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &h)); nt_close(&h); CHK(nt_open(td, "\\d\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_CREATE, wt, 0, &f)); if ((q == 1 && !(k & 8)) || q == 2) CHK(nt_open(td, "\\d\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, FILE_NO_INTERMEDIATE_BUFFERING, 0, &g));
        CHK(nt_write(&f, 0, ta, sizeof r, FALSE)); CHK(nt_flush(&f)); for (i = 0; i < sizeof r; i++) ta[i] ^= 0x5A; td->cut = td->writes + 1 + k / 32; td->cut_mode = k & 16 ? 2 : 3;
        if (wt) {
            fk_devance = TRUE;
            for (i = 0; i < 300000; i += 32768) { ULONG l = min(32768, 300000 - i); if (k & 16 && i >= 100000) td->cut = td->cut_mode = 0;
                if (q == 4) st = nt_write(&f, i, ta + i, l, FALSE); else { if (!(m = nt_mdl(&f, i, l))) die("vieilles : pages refusees"); memcpy(m->MappedSystemVa, ta + i, l); st = nt_mdl_end(&f, i, m); }
                faux_st += st < 0; ecrit[i / 32768] = st >= 0; }
            fk_devance = FALSE; td->cut = td->cut_mode = 0;
            CHK(nt_open(td, "\\d\\f", FILE_READ_DATA, FILE_OPEN, FILE_NO_INTERMEDIATE_BUFFERING, 0, &g));
        } else { fk_forget = 2; nt_write(&f, 0, ta, sizeof r, FALSE); fk_timers(); fk_pump(); settle(); fk_forget = 0; td->cut = td->cut_mode = 0; }
        switch (q) {
        case 0: CHK(nt_open(td, "\\d\\f", FILE_READ_DATA, FILE_OPEN, FILE_NO_INTERMEDIATE_BUFFERING, 0, &g)); break;
        case 1: fk_keep = TRUE; nt_close(&f); if (!g.fo) CHK(nt_open(td, "\\d\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, FILE_NO_INTERMEDIATE_BUFFERING, 0, &g)); CHK(nt_open(td, "\\d\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); break;     /* 8 : ouverte apres la fermeture */
        case 2: for (i = 0; i < 300000 - 4096; i += 20480) { ULONG l = min(sector, 2048); memcpy(r, ta + i, 4096); for (n = 0; n < l; n++) r[n] ^= 0x11; if (sector == 512 && nt_write(&g, i, r, 512, TRUE) >= 0) memcpy(ta + i, r, 512); } break;
        case 3: { FILE_VALID_DATA_LENGTH_INFORMATION v; v.ValidDataLength.QuadPart = 300000; nt_sinfo(&f, FileValidDataLengthInformation, &v, sizeof v, 0, FALSE); break; }
        case 6: if (!(k & 8)) { USHORT p = fk_share; verrou(FALSE); fk_share = FILE_SHARE_READ; if (nt_open(td, "", FILE_READ_DATA, FILE_OPEN, 0, 0, &h) >= 0) nt_close(&h); fk_share = p; } else if (nt_open(td, "\\d", DELETE, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &h) >= 0) { struct { FILE_RENAME_INFORMATION i; WCHAR n[8]; } ri; memset(&ri, 0, sizeof ri); ri.i.FileNameLength = 2; ri.i.FileName[0] = 'e'; nt_sinfo(&h, FileRenameInformation, &ri, sizeof ri, 0, FALSE); nt_close(&h); } break;
        case 7: CHK(nt_write(&f, 0, ta, sizeof r, FALSE)); CHK(nt_open(td, "\\d\\f", FILE_READ_DATA, FILE_OPEN, FILE_NO_INTERMEDIATE_BUFFERING, 0, &g)); break; }
        n = vi_refus; if (f.fo) { vi_lit(&f, ta, FALSE, sector, quoi[q], k); if (vi_refus != n) die("vieilles, %s, cas %u : lecture avec cache refusee", quoi[q], k); } if (g.fo) vi_lit(&g, ta, TRUE, sector, quoi[q], k); if (f.fo) vi_lit(&f, ta, FALSE, sector, quoi[q], k);
        if (q == 7 && vi_refus != n) die("vieilles, cas %u : fichier reecrit, lecture encore refusee", k);
        st = nt_flush(f.fo ? &f : &g); if (q == 7 && st < 0 && nt_flush(&f) < 0) die("vieilles, cas %u : fichier reecrit, vidage toujours refuse", k);   /* le disque peut avoir perdu son cache : dit une fois */ if (f.fo) { CHK(nt_write(&f, 0, ta, 4096, FALSE)); CHK(nt_flush(&f)); }
        if (f.fo) nt_close(&f); if (g.fo) nt_close(&g); fk_keep = k >> 5 & 1; CHK(verrou(FALSE)); fk_keep = FALSE; settle(); CHK(partir()); td->removed = TRUE; settle();
        if (fatx_mount(&fv, &io, size, sector, 0) || (fatx_lookup(&fv, "\\d\\f", &e) && fatx_lookup(&fv, "\\e\\f", &e)) || e.size != sizeof r || fatx_read(&fv, &e, 0, r, sizeof r, &lu) || lu != sizeof r) die("vieilles, cas %u : fichier", k); faux = !!memcmp(r, ta, sizeof r); n_f += faux;
        if (wt) for (i = 0; i < 300000; i += 32768) if (ecrit[i / 32768] && memcmp(r + i, ta + i, min(32768, 300000 - i))) die("vieilles, %s, cas %u : ecriture immediate reussie, ancien contenu a %u", quoi[q], k, i);
        if (faux && st >= 0) die("vieilles, %s, cas %u : vidage reussi, contenu faux", quoi[q], k); fatx_unmount(&fv);
    }
    VirtualFree(big_, 0, 0x8000); if (vi_refus < 40 || vi_bons < 400 || faux_st < 20) die("vieilles : %u lectures refusees, %u bonnes, %u ecritures refusees", vi_refus, vi_bons, faux_st); out("page oubliee par Windows, avant le vidage : 384 cas, %u pertes, %u lectures refusees, %u justes, %u ecritures immediates refusees\n", n_f, vi_refus, vi_bons, faux_st);
}
/* le disque refuse une ou plusieurs ecritures pendant qu'un programme verrouille le volume, l'ouvre seul, renomme le dossier, ou pendant une
   demande de retrait : les fichiers fermes, pas encore sur le disque, sont ecrits plus tard et jamais jetes */
static void gesterefus(ULONG sector)
{
    extern ULONG fk_lostfiles;     static const char *const quoi[5] = { "verrouillage", "ouverture du volume sans partage", "dossier renomme", "retrait demande", "ecriture directe sur le volume" }; const ULONGLONG size = 8 << 20; static fk_disk disk[160]; static UCHAR r[300000]; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static fatx_vol fv; fatx_node e; uint32_t lu; ULONG k, i, bad = 0, refus = 0; fk_file f, g; NTSTATUS st = 0;
    big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size; for (i = 0; i < sizeof r; i++) ta[i] = (UCHAR)(i * 31 + (i >> 12) + 9);
    for (k = 0; k < 160; k++) {     /* k % 5 ; puis 1 : suppression rapide ; 2 : tout est refuse ; au-dela : premiere ecriture refusee */
        BOOLEAN loin = FALSE; memset(big_, 0, size); if (fatx_format(&io, size, sector, 4096 / sector, 0, 0x79)) die("gesterefus : formatage"); td = &disk[k]; fk_new_disk(td, big_, size, sector); td->hotplug = k / 5 & 1; CHK(fk_mount(td));
        CHK(nt_open(td, "\\d", FILE_READ_DATA, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f)); nt_close(&f); settle(); CHK(nt_open(td, "\\d\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); CHK(nt_write(&f, 0, ta, sizeof r, FALSE)); nt_close(&f);
        td->cut = td->writes + 1 + k / 20; td->cut_mode = k / 5 & 2 ? 3 : 2;
        switch (k % 5) { case 0: st = verrou(FALSE); break; case 1: st = nt_open(td, "", FILE_READ_DATA, FILE_OPEN, 0, 0, &g); if (st >= 0) nt_close(&g); break;
        case 2: st = nt_open(td, "\\d", DELETE, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &g); if (st >= 0) { struct { FILE_RENAME_INFORMATION i; WCHAR n[8]; } ri; memset(&ri, 0, sizeof ri); ri.i.FileNameLength = 2; ri.i.FileName[0] = 'e'; st = nt_sinfo(&g, FileRenameInformation, &ri, sizeof ri, 0, FALSE); loin = st >= 0; nt_close(&g); } break;
        case 4: { static UCHAR s0[4096]; memcpy(s0, big_, sector); st = nt_open(td, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &g); if (st >= 0) { st = nt_write(&g, 0, s0, sector, TRUE); nt_close(&g); } break; }
        default: st = nt_pnp(td, IRP_MN_QUERY_REMOVE_DEVICE); nt_pnp(td, IRP_MN_CANCEL_REMOVE_DEVICE); }
        refus += td->writes >= td->cut; td->cut = td->cut_mode = 0; settle(); settle(); CHK(partir()); td->removed = TRUE; settle();
        if (fatx_mount(&fv, &io, size, sector, 0)) die("gesterefus : volume"); if (fatx_lookup(&fv, "\\d\\f", &e) && fatx_lookup(&fv, "\\e\\f", &e)) { if (bad++ < 40) out("  gesterefus, %s, cas %u : fichier absent (%08x), d %d, e %d, \\f %d, %u evenements\n", quoi[k % 5], k, st, fatx_lookup(&fv, "\\d", &e), fatx_lookup(&fv, "\\e", &e), fatx_lookup(&fv, "\\f", &e), fk_lostfiles); }
        else if (e.size != sizeof r || fatx_read(&fv, &e, 0, r, sizeof r, &lu) || lu != sizeof r || memcmp(r, ta, sizeof r)) { if (bad++ < 40) { for (i = 0; i < sizeof r && r[i] == ta[i]; i++) ; out("  gesterefus, %s, cas %u : contenu faux a %u, taille %u (%08x)\n", quoi[k % 5], k, i, e.size, st); } } fatx_unmount(&fv);
    }
    VirtualFree(big_, 0, 0x8000); if (bad || refus < 40) die("gesterefus : %u cas faux, %u refus", bad, refus); out("disque qui refuse pendant un verrouillage, une ouverture du volume, un dossier renomme, un retrait demande, une ecriture directe : 160 cas, %u refus, rien de jete\n", refus);
}
/* suppression rapide : le disque refuse une ecriture, le programme recoit l'erreur. FlushFileBuffers ne reussit ensuite que si tout ce qui
   a ete accepte est sur le disque, et le fichier n'a que du contenu ecrit par le programme */
static void usbrefus(ULONG sector)
{
    const ULONGLONG size = 8 << 20; static fk_disk disk[480]; static UCHAR r[300000], etat[300000]; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static fatx_vol fv; fatx_node e; uint32_t lu; ULONG k, i, j, n, dits = 0, apres_ = 0, bad = 0; fk_file f; NTSTATUS st, sv; big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size;
    for (k = 0; k < 480; k++) {     /* 1 : une seule ecriture de 300 000 octets, sinon dix ; 2 : tout est refuse pendant une ecriture du programme ; 4 : disque interne ; k / 8 : numero de l'ecriture refusee */
        ULONG pas = k & 1 ? 300000 : 30000, faux = 0; memset(big_, 0, size); if (fatx_format(&io, size, sector, 4096 / sector, 0, 0x7A)) die("usbrefus : formatage"); td = &disk[k]; fk_new_disk(td, big_, size, sector); td->hotplug = !(k & 4); CHK(fk_mount(td)); for (i = 0; i < sizeof r; i++) ta[i] = (UCHAR)(i * 37 + (i >> 12) + 1) | 1;
        CHK(nt_open(td, "\\f", FILE_READ_DATA | FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); memset(etat, 0, sizeof etat); td->cut = td->writes + 1 + k / 8; td->cut_mode = k & 2 ? 3 : 2;
        for (i = 0; i < 300000; i += pas) { st = nt_write(&f, i, ta + i, pas, FALSE); memset(etat + i, st < 0 ? 2 : 1, pas); if (st < 0) { faux++; dits++; if (td->cut_mode == 3) td->cut = td->cut_mode = 0; } }
        td->cut = td->cut_mode = 0; sv = nt_flush(&f); nt_close(&f); CHK(partir()); td->removed = TRUE; settle();
        if (fatx_mount(&fv, &io, size, sector, 0) || fatx_lookup(&fv, "\\f", &e) || (e.size && (fatx_read(&fv, &e, 0, r, e.size, &lu) || lu != e.size))) { die("usbrefus, cas %u : volume", k); }
        for (i = j = n = 0; i < sizeof r; i++) { BOOLEAN bon = i < e.size && r[i] == ta[i]; if (etat[i] == 1 && !bon) j++; if (i < e.size && r[i] && !bon) n++; } fatx_unmount(&fv);
        if (sv >= 0 && faux) apres_++; if ((sv >= 0 && j) || n) { if (bad++ < 30) out("  usbrefus, cas %u : %u ecritures refusees au programme, vidage %08x, %u octets acceptes et absents, %u octets faux, taille %u\n", k, faux, sv, j, n, e.size); }
    }
    VirtualFree(big_, 0, 0x8000); if (bad || dits < 50) die("usbrefus : %u cas faux, %u erreurs rendues", bad, dits); out("ecriture refusee puis vidage : 480 cas, %u erreurs rendues au programme, %u vidages reussis ensuite, tout ce qui a ete accepte est sur le disque\n", dits, apres_);
}
/* disque lent, 20 fichiers qui grandissent : la minuterie s'arrete au bout d'une seconde et reprend ensuite, sans garder les verrous */
static void lent(ULONG sector)
{
    const ULONGLONG size = 32 << 20; static fk_disk disk; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static fk_file f[20]; ULONG i, n, w, most = 0, tours = 0; char q[4] = "\\a"; static fatx_vol fv; fatx_node e;
    big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size; if (fatx_format(&io, size, sector, 16384 / sector, 0, 0x72)) die("lent : formatage"); td = &disk; fk_new_disk(td, big_, size, sector); td->hotplug = 1; CHK(fk_mount(td)); motif(0, 200000);
    for (i = 0; i < 20; i++) { q[1] = (char)('a' + i); CHK(nt_open(td, q, FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f[i])); } fk_timers(); fk_pump(); for (i = 0; i < 20; i++) CHK(nt_write(&f[i], 0, ta, 200000, FALSE));
    fk_dirty(); fk_slow = 100; do { w = td->writes; fk_timers(); fk_pump(); w = td->writes - w; most = max(most, w); tours++; } while (w && tours < 100); fk_slow = 0;
    if (fatx_mount(&fv, &io, size, sector, 0)) die("lent : volume"); for (n = i = 0; i < 20; i++) { q[1] = (char)('a' + i); if (!fatx_lookup(&fv, q, &e) && e.size == 200000) n++; } fatx_unmount(&fv);
    for (i = 0; i < 20; i++) nt_close(&f[i]); CHK(partir()); td->removed = TRUE; settle(); VirtualFree(big_, 0, 0x8000); if (n != 20 || most > 100 || tours < 15) die("disque lent : %u tailles sur 20, %u passages, %u ecritures au plus", n, tours, most);
    out("disque lent, 20 fichiers qui grandissent : %u passages de la minuterie, %u ecritures au plus par passage, toutes les tailles ecrites\n", tours, most);
}
/* les clusters d'un dossier efface vont aussitot a un fichier : aucune page du dossier, gardee par les ecritures groupees, le journal ou apres un refus du disque, n'arrive par-dessus */
/* Apres un demontage force, un fichier reste ouvert : toute ecriture annoncee reussie serait perdue. Chacune doit etre refusee, avec ou
   sans le cache, par les deux chemins de Windows, et le disque ne change plus. Ce qui a ete ecrit avant est relu par un autre montage. */
static void apres(ULONG sector)
{
    const ULONGLONG size = 4 << 20; static fk_disk disk[48]; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; ULONG k, i, got; fk_file f[5]; UCHAR *photo = VirtualAlloc(0, size, 0x3000, 4); static UCHAR r[65536]; NTSTATUS st; PMDL mdl; FILE_END_OF_FILE_INFORMATION e; static const char *nom[5] = { "\\d\\ecrit", "\\d\\vide", "\\lu", "\\direct", "\\vidage" };
    big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size; memset(ta, 0x5A, sizeof ta); memset(tb, 0xC3, 65536);
    for (k = 0; k < 48; k++) {      /* 1 : suppression rapide ; 2 : XTAF ; 4 : la minuterie passe avant ; k / 8 : premiere demande d'apres */
        memset(big_, 0, size); if (fatx_format(&io, size, sector, 4096 / sector, k >> 1 & 1, 0x75)) die("apres : formatage"); td = &disk[k]; fk_new_disk(td, big_, size, sector); td->hotplug = k & 1; CHK(fk_mount(td));
        CHK(nt_open(td, "\\d", FILE_READ_DATA, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f[0])); nt_close(&f[0]);
        for (i = 0; i < 5; i++) { CHK(nt_open(td, nom[i], FILE_READ_DATA | FILE_WRITE_DATA, FILE_CREATE, i == 3 ? FILE_NO_INTERMEDIATE_BUFFERING : 0, 0, &f[i])); if (i != 1) CHK(nt_write(&f[i], 0, ta, 40960, i == 3)); }
        CHK(nt_read(&f[2], 0, r, 40960, FALSE, &got)); CHK(nt_flush(&f[4])); if (k & 4) settle();
        if (!(mdl = nt_mdl(&f[4], 4096, 8192))) die("apres : pages refusees"); memcpy(mdl->MappedSystemVa, ta, 8192); CHK(nt_mdl_end(&f[4], 4096, mdl)); if (!(mdl = nt_mdl(&f[0], 4096, 8192))) die("apres : pages refusees");
        CHK(nt_open(td, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &tw)); CHK(nt_fsctl(&tw, FSCTL_DISMOUNT_VOLUME, 0, 0, 0, 0, &got)); memcpy(photo, big_, size);
        memcpy(mdl->MappedSystemVa, tb, 8192); if (nt_mdl_end(&f[0], 4096, mdl) >= 0) die("apres, cas %u : pages du serveur acceptees apres le demontage", k);
        for (i = 0; i < 5; i++) { ULONG q, n; for (n = 0; n < 6; n++) { q = (n + k / 8) % 6;
            switch (q) { case 0: st = nt_write(&f[i], 0, tb, 4096, i == 3); break; case 1: st = nt_write(&f[i], 40960, tb, 8192, i == 3); break; case 2: st = nt_write(&f[i], 8192, tb, 65536, TRUE); break; case 3: st = nt_write(&f[i], 200000 & ~4095, tb, 4096, i == 3); break;
            case 4: e.EndOfFile.QuadPart = 300000; st = nt_sinfo(&f[i], FileEndOfFileInformation, &e, sizeof e, 0, FALSE); break; default: st = nt_flush(&f[i]); }
            if (st >= 0) die("apres, cas %u : fichier %u, demande %u acceptee apres le demontage (%08x)", k, i, q, st); } }
        for (i = 0; i < 5; i++) if (f[i].fo) nt_close(&f[i]); settle(); if (memcmp(photo, big_, size)) die("apres, cas %u : le disque a change", k);
        nt_close(&tw); settle(); if (memcmp(photo, big_, size)) die("apres, cas %u : le disque a change a la fermeture", k);
        for (i = 0; i < 5; i++) { CHK(nt_open(td, nom[i], FILE_READ_DATA, FILE_OPEN, 0, 0, &f[i])); st = nt_read(&f[i], 0, r, 65536, FALSE, &got); if (i == 1 ? st != STATUS_END_OF_FILE : st || got != 40960 || memcmp(r, ta, got)) die("apres, cas %u : fichier %u relu, %08x, %u", k, i, st, got); nt_close(&f[i]); }
        td->removed = TRUE; settle();
    }
    VirtualFree(big_, 0, 0x8000); VirtualFree(photo, 0, 0x8000); out("fichiers ouverts pendant un demontage force : 48 cas, 30 demandes chacun, toutes refusees, disque inchange, contenu d'avant relu\n");
}

static void reattribue(ULONG sector)
{
    const ULONGLONG size = 4 << 20; static fk_disk disk[128]; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static UCHAR r[65536]; ULONG k, i, n, got, off, pris, refus = 0; fk_file f; char q[10]; fatx_geom g; static UCHAR occupe[2048]; NTSTATUS st; BOOLEAN efface_;
    big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size; memset(ta, 0x5A, sizeof ta); ULONG reprises = 0;
    for (k = 0; k < 128; k++) {     /* 1 : suppression rapide ; 2 : XTAF ; 4 : la minuterie passe entre les deux ; 8 : ecriture sans cache ; au-dela : le disque refuse a la k-ieme ecriture et perd son cache */
        memset(big_, 0, size); if (fatx_format(&io, size, sector, 4096 / sector, k >> 1 & 1, 0x74) || fatx_geometry(size, sector, 4096 / sector, &g)) die("reattribue : formatage"); td = &disk[k]; fk_new_disk(td, big_, size, sector); td->hotplug = k & 1; td->volatile_cache = TRUE; CHK(fk_mount(td));
        CHK(nt_open(td, "\\d", FILE_READ_DATA, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f)); nt_close(&f); memcpy(q, "\\d\\x000", 8); for (i = 0; i < 300; i++) { q[4] = (char)('0' + i / 100); q[5] = (char)('0' + i / 10 % 10); q[6] = (char)('0' + i % 10); CHK(nt_open(td, q, FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); nt_close(&f); } if (k & 4) settle();
       
        if (k > 15) { td->cut_mode = 4; td->cut = td->writes + k / 16 + (k & 15) * 3; } efface_ = TRUE;
        for (i = 0; i < 300; i++) { FILE_DISPOSITION_INFORMATION di; di.DeleteFile = TRUE; q[4] = (char)('0' + i / 100); q[5] = (char)('0' + i / 10 % 10); q[6] = (char)('0' + i % 10); if (nt_open(td, q, DELETE, FILE_OPEN, 0, 0, &f)) { efface_ = FALSE; continue; } nt_sinfo(&f, FileDispositionInformation, &di, sizeof di, 0, FALSE); nt_close(&f); }
        { FILE_DISPOSITION_INFORMATION di; di.DeleteFile = TRUE; if (nt_open(td, "\\d", DELETE, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &f) || nt_sinfo(&f, FileDispositionInformation, &di, sizeof di, 0, FALSE)) efface_ = FALSE; if (f.fo) nt_close(&f); } if (k & 4) { fk_timers(); fk_pump(); }
        CHK(nt_open(td, "\\plein", FILE_READ_DATA | FILE_WRITE_DATA, FILE_CREATE, k & 8 ? FILE_NO_INTERMEDIATE_BUFFERING : 0, 0, &f)); for (off = 0, i = 0; i < 3; i++) { while (!(st = nt_write(&f, off, ta, 4096, !!(k & 8)))) off += 4096; if (st != STATUS_DISK_FULL) { refus++; i--; if (refus > 2000) die("reattribue, cas %u : %08x", k, st); } else settle(); }
        pris = off; if (efface_ && pris / 4096 + 8 < g.clusters) die("reattribue, cas %u : %u clusters sur %u", k, pris / 4096, g.clusters); reprises += efface_;
        /* apres un refus, le disque a perdu des donnees deja acceptees : un programme les recrit */
        for (i = 0; (i == 0 && k > 15) || nt_flush(&f); i++) { if (i > 5) die("reattribue, cas %u : vidage", k); for (off = 0; off < pris; off += 4096) if (nt_write(&f, off, ta, 4096, !!(k & 8))) { refus++; break; } }
        nt_close(&f); settle(); CHK(partir()); td->cut = td->cut_mode = 0; fk_cache_empty(td); td->removed = TRUE; settle(); td->volatile_cache = FALSE;
        { static fatx_vol fv; fatx_node e; uint32_t lu; fatx_report rep; memset(&rep, 0, sizeof rep); if (fatx_mount(&fv, &io, size, sector, 0) || fatx_check(&fv, 0, &rep) || rep.severe || fatx_lookup(&fv, "\\plein", &e) || e.size != pris) die("reattribue, cas %u : volume abime, %u", k, rep.severe);
          for (off = 0; off < pris; off += lu) { if (fatx_read(&fv, &e, off, r, sizeof r, &lu) || !lu) die("reattribue, cas %u : lecture", k); for (i = 0; i < lu; i++) if (r[i] != 0x5A) die("reattribue, cas %u : octet %u ecrase (%02x)", k, off + i, r[i]); } fatx_unmount(&fv); }
    }
    VirtualFree(big_, 0, 0x8000); if (reprises < 64) die("reattribue : %u dossiers effaces", reprises); out("clusters d'un dossier efface rendus a un fichier : 128 cas, %u dossiers effaces, contenu intact\n", reprises);
}
static ULONG memcas, memmal, memrefus, memsaut; static BOOLEAN memmuet; static ULONG libremem(void) { fk_file f; FILE_FS_SIZE_INFORMATION z; CHK(nt_open(td, "", FILE_READ_DATA, FILE_OPEN, 0, 0, &f)); CHK(nt_qvol(&f, FileFsSizeInformation, &z, sizeof z, 0)); nt_close(&f); return z.AvailableAllocationUnits.LowPart; }
static ULONG mcas[6]; static void dirlecas(void) { out("  cas : %s, demande %u%s, disque %u, minuterie %u, usb %u\n", gestesmem[mcas[0]], mcas[1], mcas[2] == 2 ? " et suivantes, longtemps" : mcas[2] ? " et suivantes" : "", mcas[3], mcas[4], mcas[5]); fk_oom_pile(); }
static void notecas(ULONG k, ULONG n, ULONG m, ULONG w, ULONG t, ULONG usb) { mcas[0] = k; mcas[1] = n; mcas[2] = m; mcas[3] = w; mcas[4] = t; mcas[5] = usb; fk_ondie = dirlecas; }
/* m : 0 la n-ieme demande, 1 toutes depuis elle jusqu'a ce que le driver ait attendu un peu, 2 pendant bien plus longtemps qu'il n'attend : des clusters peuvent alors rester perdus ; w : le disque refuse depuis l'ecriture w ; t : 1 la minuterie passe aussi sans memoire, 2 elle seule */
static ULONG casmem(const UCHAR *base, ULONGLONG size, ULONG sector, ULONG usb, int k, ULONG n, ULONG m, ULONG w, ULONG t)
{
    extern ULONG fk_events, fk_lostfiles; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static fk_disk disk; static fatx_vol fv; fatx_report r; fk_file f; ULONG den, perdus = fk_lostfiles, dirty = 0, got, libre, avant = 0, ev = fk_events, i, blocs; const char *mal = 0; NTSTATUS st = 0; char q[8]; static UCHAR z[40000];
    memcpy(big_, base, size); blocs = fk_leaks(); td = &disk; fk_new_disk(td, big_, size, sector); td->hotplug = (UCHAR)usb; CHK(fk_mount(td)); memcas++;
    if (w) { td->cut_mode = 3; td->cut = td->writes + w; }
    notecas(k, n, m, w, t, usb);
    fk_oom_at = n; fk_oom_len = m ? ~0u : 1; fk_oom_back = m == 2 ? 5000 : 3; fk_oom_n = fk_oom_denied = 0; fk_oom = t != 2; gestemem(k); if (t == 2) fk_oom = TRUE; if (t) { fk_timers(); fk_pump(); } fk_oom = FALSE; den = fk_oom_denied; memrefus += den; td->cut = td->cut_mode = 0;
    if (fk_locked_resources()) die("sans memoire, %s, demande %u (mode %u, disque %u, usb %u) : %u verrous gardes", gestesmem[k], n, m, w, usb, fk_locked_resources());
    settle();
#define MAL(c, s) do { if (!mal && (c)) mal = s; } while (0)
    MAL((st = nt_open(td, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)) < 0, "volume refuse"); if (st >= 0) { MAL(nt_fsctl(&f, FSCTL_IS_VOLUME_DIRTY, 0, 0, &dirty, 4, &got) < 0 || dirty, "dit abime"); nt_close(&f); }
    MAL(fk_events != ev, "signale abime"); MAL(!w && fk_lostfiles != perdus, "perte signalee a tort");
    for (i = 0; i < 3 && !mal; i++) { memcpy(q, "\\apres0", 8); q[6] = (char)('0' + i); st = nt_open(td, q, FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f); MAL(st, "creation refusee ensuite"); if (!st) { st = nt_write(&f, 0, ta, 30000, FALSE); MAL(st, "ecriture refusee ensuite"); MAL(st = nt_flush(&f), "vidage refuse ensuite"); nt_close(&f); } }
    if (!mal && !(st = nt_open(td, "\\temoin", FILE_READ_DATA, FILE_OPEN, 0, 0, &f))) { st = nt_read(&f, 0, z, 40000, FALSE, &got); grain = 0x74747474; motif(0, 40000); MAL(st || got != 40000 || memcmp(z, ta, 40000), "autre fichier change"); nt_close(&f); } else MAL(1, "autre fichier perdu");
    settle(); libre = libremem(); CHK(partir()); settle(); td->removed = TRUE; settle(); memset(&r, 0, sizeof r);
    if (fatx_mount(&fv, &io, size, sector, 0)) MAL(1, "ne se monte plus"); else { i = fatx_check(&fv, 0, &r); MAL(i || r.severe, "volume abime"); MAL(r.lost_clusters && m < 2, "clusters perdus"); avant = fv.free_count; MAL(m < 2 ? avant != libre : avant < libre, "place libre fausse"); /* apres un long manque, des clusters rendus peuvent rester pris jusqu'au montage suivant ; jamais l'inverse */ fatx_unmount(&fv); }
    MAL(!w && fk_leaks() > blocs + 2, "memoire du driver gardee");
    if (mal && memmal++ < 60 && !memmuet) out("  sans memoire, %s, usb %u, demande %u%s, disque %u, minuterie %u, %u refus : %s (%08x, graves %u, perdus %u, libres %u/%u, blocs %u/%u)\n", gestesmem[k], usb, n, m == 2 ? " et suivantes, longtemps" : m ? " et suivantes" : "", w, t, den, mal, st, r.severe, r.lost_clusters, libre, avant, fk_leaks(), blocs), fk_oom_pile();
    return den;
}
/* le meme refus du disque avec toute la memoire : ce qu'il abime seul ne compte pas */
static BOOLEAN temoinmem(const UCHAR *base, ULONGLONG size, ULONG sector, ULONG usb, int k, ULONG w) { ULONG was = memmal; memmuet = TRUE; casmem(base, size, sector, usb, k, ~0u, 0, w, 1); memmuet = FALSE; if (memmal == was) return TRUE; memmal = was; memsaut++; return FALSE; }
static void sansredite(ULONG sector, const UCHAR *base, ULONGLONG size); static void sansfin(ULONG sector, const UCHAR *base, ULONGLONG size); static void sansmonter(ULONG sector, UCHAR *base, ULONGLONG size);
static void sansmem(ULONG sector)
{
    const ULONGLONG size = 4 << 20; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static fk_disk disk; UCHAR *base = VirtualAlloc(0, size, 0x3000, 4); ULONG usb, i, n, m, w; int k; char q[12]; fk_file f;
    big_ = VirtualAlloc(0, size, 0x3000, 4); blen_ = size; if (fatx_format(&io, size, sector, 4096 / sector, 0, 0x7B)) die("sans memoire : formatage"); td = &disk; fk_new_disk(td, big_, size, sector); CHK(fk_mount(td));
    CHK(nt_open(td, "\\d", FILE_READ_DATA, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f)); nt_close(&f); CHK(nt_open(td, "\\v", FILE_READ_DATA, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f)); nt_close(&f);
    /* places libres d'un cluster : tout ce qui s'agrandit est en morceaux */
    for (i = 0; i < 62; i++) { memcpy(q, "\\d\\h00", 7); q[4] = (char)('0' + i / 10); q[5] = (char)('0' + i % 10); CHK(nt_open(td, q, FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); CHK(nt_write(&f, 0, ta, 4096, FALSE)); nt_close(&f); } settle();
    for (i = 0; i < 62; i += 2) { memcpy(q, "\\d\\h00", 7); q[4] = (char)('0' + i / 10); q[5] = (char)('0' + i % 10); efface(q); } settle(); settle();
    for (i = 0; i < 31; i++) { memcpy(q, "\\d\\i00", 7); q[4] = (char)('0' + i / 10); q[5] = (char)('0' + i % 10); CHK(nt_open(td, q, FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f)); nt_close(&f); }
    ecrit("\\temoin", FILE_CREATE, 0, 40000); ecrit("\\a", FILE_CREATE, 0, 40960); ecrit("\\c", FILE_CREATE, 0, 20000); settle(); CHK(partir()); td->removed = TRUE; settle(); memcpy(base, big_, size);
    for (usb = 0; usb < 2; usb++) for (k = 0; k < 18; k++) {
        ULONG was = memcas, bad = memmal;
        for (m = 0; m < 3; m++) for (n = 0; casmem(base, size, sector, usb, k, n, m, 0, 0); n++) ;
        for (m = 0; m < 3; m++) for (w = 1; w < 3; w++) for (n = 0; casmem(base, size, sector, usb, k, n, m, 0, w); n += 4 - w) ;
        for (w = 1; w < 8; w += 2) if (temoinmem(base, size, sector, usb, k, w)) for (n = 0; casmem(base, size, sector, usb, k, n, 1 + (n & 1), w, 1); n += 5) ;
        if (memmal != bad) out("  %s, usb %u : %u cas faux sur %u\n", gestesmem[k], usb, memmal - bad, memcas - was);
    }
    fk_ondie = 0; if (memmal) die("sans memoire : %u cas faux sur %u", memmal, memcas);
    out("memoire refusee pendant 18 operations et leur annulation, avec ou sans refus du disque : %u cas, %u demandes refusees, volume utilisable, aucun cluster perdu (%u suites sautees : le refus du disque seul y laisse deja une trace)\n", memcas, memrefus, memsaut);
    sansredite(sector, base, size); sansmonter(sector, base, size); sansfin(sector, base, size); VirtualFree(big_, 0, 0x8000); VirtualFree(base, 0, 0x8000);
}
/* une demande refusee faute de memoire n'a rien fait : renvoyee avec de la memoire, elle donne la meme reponse et le meme disque.
   Et un vidage qui repond oui sans memoire a tout mis sur le disque, cache du disque compris. v : 0 renvoyer, 1 vider le fichier, 2 vider le volume */
static ULONG casredit(const UCHAR *base, ULONGLONG size, ULONG sector, ULONG usb, int k, ULONG v, ULONG n, ULONG m, ULONG64 *e, ULONG *rep, BOOLEAN ref)
{
    extern ULONG fk_lostfiles; fk_file f, h; ULONG den = 0, perdus = fk_lostfiles; NTSTATUS st = 0, s2 = 0; ULONG64 x; const char *mal = 0; static UCHAR *copie; if (!copie) copie = VirtualAlloc(0, size, 0x3000, 4);
    memcpy(big_, base, size); fk_freeze(0x1d9000000000000ULL); td = fk_alloc(sizeof *td); fk_new_disk(td, big_, size, sector); td->hotplug = (UCHAR)usb; CHK(fk_mount(td)); memcas++; notecas(k, n, m, v, 0, usb); reponses = 0; repondu = 0x7f;
    if (v) { td->volatile_cache = TRUE; gestemem(k); CHK(nt_open(td, "\\temoin", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); CHK(nt_write(&f, 39000, ta, 30000, FALSE)); if (v == 2) CHK(nt_open(td, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &h)); }
    fk_oom_at = n; fk_oom_len = m ? ~0u : 1; fk_oom_back = 900; fk_oom_n = fk_oom_denied = 0; fk_oom = !ref;
    if (!v) { redire = TRUE; gestemem(k); redire = FALSE; } else { st = nt_flush(v == 2 ? &h : &f); if (st == STATUS_INSUFFICIENT_RESOURCES) { redites++; fk_oom = FALSE; s2 = nt_flush(v == 2 ? &h : &f); MAL(s2, "vidage refuse ensuite"); } else MAL(st, "vidage : autre reponse"); }
    fk_oom = FALSE; den = fk_oom_denied; memrefus += den; if (fk_locked_resources()) die("renvoyer : %u verrous gardes", fk_locked_resources());
    if (v) { ULONG j = td->nv; memcpy(copie, big_, size); if (j) { ULONG w; for (w = j; w--; ) memcpy(copie + td->v[w].off, td->v0[w].data, td->v[w].len); } x = empreinte(copie, size, sector); MAL(!ref && j, "cache du disque pas vide"); td->volatile_cache = FALSE; fk_cache_empty(td); if (v == 2) nt_close(&h); nt_close(&f); settle(); CHK(partir()); }
    else { settle(); CHK(partir()); settle(); x = empreinte(big_, size, sector); } td->removed = TRUE; settle(); if (ref) { *e = x; *rep = reponses; return 0; }
    MAL(!v && reponses != *rep, "autre reponse"); MAL(x != *e, "pas le meme disque"); MAL(fk_lostfiles != perdus, "perte signalee");
    if (mal && memmal++ < 60) out("  renvoyer, %s, usb %u, sorte %u, demande %u%s, %u refus : %s (%08x, %08x)\n", gestesmem[k], usb, v, n, m ? " et suivantes" : "", den, mal, v ? st : repondu, s2), fk_oom_pile();
    return den;
}
static void sansredite(ULONG sector, const UCHAR *base, ULONGLONG size)
{
    ULONG usb, v, n, m, rep; int k; ULONG64 e; memcas = memmal = memrefus = redites = 0;
    for (v = 0; v < 3; v++) for (usb = 0; usb < 2; usb++) for (k = 0; k < 18; k++) { ULONG was = memcas, bad = memmal; if (v == 2 && k == 16) continue; casredit(base, size, sector, usb, k, v, 0, 0, &e, &rep, TRUE);
        for (m = 0; m < 2; m++) for (n = 0; casredit(base, size, sector, usb, k, v, n, m, &e, &rep, FALSE); n++) ; if (memmal != bad) out("  %s, usb %u, sorte %u : %u cas faux sur %u\n", gestesmem[k], usb, v, memmal - bad, memcas - was); }
    fk_ondie = 0; fk_freeze(0); if (memmal) die("renvoyer : %u cas faux sur %u", memmal, memcas);
    out("demandes refusees faute de memoire puis renvoyees, et vidages : %u cas, %u demandes de memoire refusees, %u renvois, meme reponse et meme disque\n", memcas, memrefus, redites);
}
/* la memoire manque pendant le depart du volume : 0 demontage force, 1 verrouillage puis demontage, 2 arret de Windows. n : depuis la n-ieme demande, b : pendant b attentes du driver. Ce qui a ete fait avant doit etre sur le disque, comme avec toute la memoire */
static ULONG casfin(const UCHAR *base, UCHAR *ref, ULONGLONG size, ULONG sector, ULONG usb, int k, ULONG s, ULONG n, ULONG m, ULONG b, ULONG *refuse)
{
    extern ULONG fk_events, fk_lostfiles; fatx_io io = { 0, brd, bwr, vfl, val, vre, 0 }; static fatx_vol fv; fatx_report r; fk_file f; ULONG den, got, i, diff = 0, ou = 0, ev = fk_events, perdus = fk_lostfiles; const char *mal = 0; NTSTATUS st = 0;
    memcpy(big_, base, size); fk_freeze(0x1d9000000000000ULL); td = fk_alloc(sizeof *td); /* un montage arrete garde son disque, retire */ fk_new_disk(td, big_, size, sector); td->hotplug = (UCHAR)usb; CHK(fk_mount(td)); memcas++; notecas(k, n, m, s, b, usb); gestemem(k);
    fk_oom_at = n; fk_oom_len = m; fk_oom_back = b; fk_oom_n = fk_oom_denied = 0; fk_oom = ref != 0;
    if (s == 2) { fk_again = TRUE; st = nt_shutdown(); fk_again = FALSE; } else if (!(st = nt_open(td, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f))) { if (s == 1) st = nt_fsctl(&f, FSCTL_LOCK_VOLUME, 0, 0, 0, 0, &got); if (!st) st = nt_fsctl(&f, FSCTL_DISMOUNT_VOLUME, 0, 0, 0, 0, &got); nt_close(&f); }
    fk_oom = FALSE; den = fk_oom_denied; memrefus += den; if (fk_locked_resources()) die("depart sans memoire : %u verrous gardes", fk_locked_resources());
    if (st) { ++*refuse; settle(); if (s != 2) CHK(partir()); }
    MAL(fk_events != ev, "signale abime"); MAL(fk_lostfiles != perdus, "perte signalee"); td->removed = TRUE; settle(); memset(&r, 0, sizeof r);
    if (fatx_mount(&fv, &io, size, sector, 0)) MAL(1, "ne se monte plus"); else { i = fatx_check(&fv, 0, &r); MAL(i || r.severe, "volume abime"); MAL(r.lost_clusters, "clusters perdus"); fatx_unmount(&fv); }
    if (!ref) return 0;
    for (i = 0; i < size; i += 512) if (memcmp(big_ + i, ref + i, 512) && memcmp(big_ + (i & ~4095u), "OFATXJNL", 8)) { if (!diff++) ou = i; }
    MAL(diff, "pas le meme disque");
    if (mal && memmal++ < 60) out("  depart sans memoire, %s, usb %u, depart %u, demande %u, %u suivantes, %u attentes, %u refus : %s (%08x, graves %u, perdus %u, %u secteurs changes, le premier %x)\n", gestesmem[k], usb, s, n, m, b, den, mal, st, r.severe, r.lost_clusters, diff, ou), fk_oom_pile();
    return den;
}
static void sansfin(ULONG sector, const UCHAR *base, ULONGLONG size)
{
    UCHAR *ref = VirtualAlloc(0, size, 0x3000, 4); ULONG usb, s, n, b, refuse = 0; int k; memcas = memrefus = memmal = 0;
    for (usb = 0; usb < 2; usb++) for (k = 0; k < 18; k++) for (s = 0; s < 3; s++) {
        ULONG bad = memmal, was = memcas; casfin(base, 0, size, sector, usb, k, s, ~0u, 0, 0, &refuse); memcpy(ref, big_, size);
        for (n = 0; casfin(base, ref, size, sector, usb, k, s, n, 1, 0, &refuse); n++) ;
        for (b = 3; b < 400; b += 297) for (n = 0; casfin(base, ref, size, sector, usb, k, s, n, ~0u, b, &refuse); n += b < 4 ? 1 : 3) ;
        if (memmal != bad) out("  %s, usb %u, depart %u : %u cas faux sur %u\n", gestesmem[k], usb, s, memmal - bad, memcas - was);
    }
    fk_freeze(0); fk_ondie = 0; VirtualFree(ref, 0, 0x8000); if (memmal) die("depart sans memoire : %u cas faux sur %u", memmal, memcas);
    out("memoire refusee pendant le demontage force, le verrouillage et l'arret, jusqu'a trois secondes : %u cas, %u demandes refusees, rien de perdu (%u departs refuses, puis reussis)\n", memcas, memrefus, refuse);
}
/* la memoire manque pendant le montage. Une question sans reponse ne vaut pas non : le montage echoue, et le suivant donne ce qu'il aurait donne */
static const char *montagemem[] = { "volume sain", "protege en ecriture", "BitLocker possible", "partition agrandie", "disque amovible", "trouve a sa place seulement", "operation interrompue", "autre systeme" };
typedef struct { NTSTATUS st, cree; ULONG att, dirty, ev; ULONG64 e; } bilan;
static ULONG casmonte(const UCHAR *base, ULONGLONG size, ULONG sector, ULONG v, ULONG n, ULONG m, ULONG t, bilan *q, ULONG *refuse)
{
    extern ULONG fk_events; ULONG den, got, ev = fk_events; fk_file f; FILE_FS_ATTRIBUTE_INFORMATION *fa = (void *)tb; fk_freeze(0x1d9000000000000ULL); memcpy(big_, base, size); if (v == 7) memcpy(big_, "\xEB\x52\x90NTFS    ", 11);
    td = fk_alloc(sizeof *td); fk_new_disk(td, big_, v == 3 ? 4 * size : size, sector); td->readonly = v == 1; td->hotplug = v == 4; td->fixed = v == 5; fk_fve = v == 2; if (v == 2) { fk_parts_status = STATUS_UNSUCCESSFUL; }
    memset(q, 0, sizeof *q); memcas++; mcas[0] = v; mcas[1] = n; mcas[2] = m; mcas[3] = mcas[4] = mcas[5] = 0; fk_oom_at = n; fk_oom_len = m ? ~0u : 1; fk_oom_back = m ? t : 0; fk_oom_n = fk_oom_denied = 0; fk_oom = t != ~0u; q->st = fk_mount(td); fk_oom = FALSE; den = fk_oom_denied; memrefus += den;
    if (q->st == STATUS_INSUFFICIENT_RESOURCES) { ++*refuse; fk_timers(); fk_pump(); q->st = fk_mount(td); } memset(tb, 0, 600); q->cree = q->att = q->dirty = 0; 
    if (!q->st) { CHK(nt_open(td, "", FILE_READ_DATA, FILE_OPEN, 0, 0, &f)); CHK(nt_qvol(&f, FileFsAttributeInformation, tb, 512, 0)); q->att = fa->FileSystemAttributes; CHK(nt_fsctl(&f, FSCTL_IS_VOLUME_DIRTY, 0, 0, &q->dirty, 4, &got)); nt_close(&f);
        q->cree = nt_open(td, "\\essai", FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f); if (!q->cree) { CHK(nt_write(&f, 0, ta, 5000, FALSE)); nt_close(&f); } settle(); CHK(partir()); }
    td->removed = TRUE; settle(); q->ev = fk_events - ev; q->e = v == 3 ? 0 : empreinte(big_, size, sector); fk_fve = 0; fk_parts_status = 0; return den;
}
static void sansmonter(ULONG sector, UCHAR *base, ULONGLONG size)
{
    UCHAR *coupe = VirtualAlloc(0, size, 0x3000, 4), *b, *big = big_; ULONG v, n, m, t, refuse = 0; bilan r, q; memcas = memrefus = memmal = 0;
    big_ = VirtualAlloc(0, 4 * size, 0x3000, 4); blen_ = 4 * size;
    memcpy(big_, base, size); td = fk_alloc(sizeof *td); fk_new_disk(td, big_, size, sector); td->hotplug = 1; CHK(fk_mount(td)); gestemem(0); { fk_file f; CHK(nt_open(td, "\\a", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); CHK(nt_write(&f, 40960, ta, 61440, FALSE)); CHK(nt_flush(&f)); CHK(nt_write(&f, 102400, ta, 61440, FALSE)); td->removed = TRUE; memcpy(coupe, big_, size); nt_close(&f); } settle();
    for (v = 0; v < 8; v++) { ULONG bad = memmal, was = memcas; b = v == 6 ? coupe : base; casmonte(b, size, sector, v, 0, 0, ~0u, &r, &refuse); if (fk_trace) out("  montage, %s : %08x, creation %08x, attributs %x, abime %u, evenements %u, empreinte %p\n", montagemem[v], r.st, r.cree, r.att, r.dirty, r.ev, r.e);
        if (v == 1 || v == 2 || v == 3) { if (r.cree != STATUS_MEDIA_WRITE_PROTECTED) die("montage, %s : %08x, creation %08x", montagemem[v], r.st, r.cree); } else if (v == 7 ? r.st != STATUS_UNRECOGNIZED_VOLUME : r.st || r.cree) die("montage, %s : %08x, creation %08x", montagemem[v], r.st, r.cree);
        for (m = 0; m < 2; m++) for (t = 0; t < (m ? 3u : 1u); t++) for (n = 0; casmonte(b, size, sector, v, n, m, t == 1 ? 3 : t == 2 ? 300 : 0, &q, &refuse); n++) if (memcmp(&q, &r, sizeof q)) { if (memmal++ < 60) { out("  montage sans memoire, %s, demande %u%s, %u attentes : %08x, creation %08x, attributs %x, abime %u, evenements %u, empreinte %p ; attendu %08x, %08x, %x, %u, %u, %p\n", montagemem[v], n, m ? " et suivantes" : "", t, q.st, q.cree, q.att, q.dirty, q.ev, q.e, r.st, r.cree, r.att, r.dirty, r.ev, r.e); fk_oom_pile(); } }
        out("  montage, %s : %u cas, %u faux\n", montagemem[v], memcas - was, memmal - bad);
    }
    fk_freeze(0); VirtualFree(big_, 0, 0x8000); big_ = big; blen_ = size; VirtualFree(coupe, 0, 0x8000); if (memmal) die("montage sans memoire : %u cas faux sur %u", memmal, memcas);
    out("memoire refusee pendant le montage de 8 sortes de disques : %u cas, %u demandes refusees, meme resultat (%u montages refuses, puis refaits)\n", memcas, memrefus, refuse);
}
void start(void)
{
    char *a = GetCommandLineA(), *p; HANDLE h; LARGE_INTEGER sz; ULONG got, sec, n, k; UCHAR *img; ULONGLONG o; static fk_disk d; fk_file f; static UNICODE_STRING reg; PDRIVER_OBJECT vd; PDEVICE_OBJECT ctl; ULONG base;
    static const WCHAR path[] = L"\\??\\C:\\xbox.img";
    if (*a == '"') { a++; while (*a && *a != '"') a++; if (*a) a++; } while (*a && *a != ' ') a++; while (*a == ' ') a++; for (p = a; *p && *p != ' '; p++) ; *p++ = 0; sec = strtoul(p, 0, 10);
    h = CreateFileA(a, 0x80000000u, 1, 0, 3, 0, 0); if (h == (HANDLE)-1) { out("image illisible\n"); ExitProcess(2); }
    GetFileSizeEx(h, &sz); img = VirtualAlloc(0, sz.QuadPart, 0x3000, 4); for (o = 0; o < (ULONGLONG)sz.QuadPart; o += got) if (!ReadFile(h, img + o, 1 << 20, &got, 0) || !got) break;
    fk_init(); fk_new_disk(&d, img, sz.QuadPart, sec); vd = fk_alloc(sizeof *vd); fk_arrival(&d, L"\\??\\disque0");
    CHK(VolDriverEntry(vd, &reg)); fk_pump(); n = letters(); if (!n) die("aucun volume"); mountall(TRUE);
    CHK(fk_ioctl(ctl = fk_device(L"\\Device\\FatxVol"), IOCTL_FATXVOL_RESCAN, 0, 0, 0, 0)); if (letters() != n) die("volumes en double");

    /* volume a reparer : l'evenement 55 a chaque montage, la demande a Windows une fois, seulement si le defaut est trouve pendant l'usage ; encore sur demande, a l'ouverture de session */
    { extern ULONG fk_events, fk_logged; ULONG s = 0; if (fk_events || fk_logged) die("volume sain signale abime"); CHK(nt_open(&vol[0], "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f));
      CHK(nt_fsctl(&f, FSCTL_IS_VOLUME_DIRTY, 0, 0, &s, 4, &got)); if (got != 4 || s) die("volume sain dit abime"); CHK(nt_fsctl(&f, FSCTL_FATX_ALERT, 0, 0, &s, 4, &got)); fk_pump(); if (got != 4 || s || fk_events) die("demande pour un volume sain");
      CHK(nt_fsctl(&f, FSCTL_MARK_VOLUME_DIRTY, 0, 0, 0, 0, &got)); CHK(nt_fsctl(&f, FSCTL_MARK_VOLUME_DIRTY, 0, 0, 0, 0, &got)); nt_close(&f); fk_pump();
      CHK(nt_open(&vol[0], "", FILE_READ_DATA, FILE_OPEN, 0, 0, &f)); CHK(nt_fsctl(&f, FSCTL_IS_VOLUME_DIRTY, 0, 0, &s, 4, &got)); nt_close(&f); if (got != 4 || s != VOLUME_IS_DIRTY || fk_events != 2 || fk_logged != 1) die("volume abime non signale : %x, %u, %u", s, fk_events, fk_logged);
      fk_timers(); CHK(fk_removal(&d, 0)); CHK(fk_removal(&d, 1)); mountall(FALSE); fk_pump(); if (fk_events != 2 || fk_logged != 2) die("volume abime au montage : %u, %u", fk_events, fk_logged);
      CHK(nt_open(&vol[0], "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); CHK(nt_fsctl(&f, FSCTL_FATX_ALERT, 0, 0, &s, 4, &got)); if (got != 4 || s != 1) die("demande a l'ouverture de session"); nt_close(&f); fk_pump(); if (fk_events != 4) die("demande non envoyee");
      /* le disque part entre la demande et l'envoi */
      CHK(nt_open(&vol[0], "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); CHK(nt_fsctl(&f, FSCTL_FATX_ALERT, 0, 0, &s, 4, &got)); nt_close(&f); fk_timers(); CHK(fk_removal(&d, 0)); fk_pump(); CHK(fk_removal(&d, 1)); mountall(FALSE); fk_pump(); if (fk_events != 6) die("demande perdue");
      out("volume a reparer : signale\n"); }
    /* « memoire » en troisieme argument : seulement les refus de memoire, cinq minutes de plus */
    while (*p && *p != 'm') p++; if (*p) { sansmem(sec); ExitProcess(0); }
    racine(&d, img); autre(&d, img); refusee(sec); directe(sec); paralleles(sec); orphelines(sec); recu(sec); cotesans(sec); usbrefus(sec); oubliees(sec); vieilles(sec); gesterefus(sec); creesans(sec); tenues(sec); taille(sec); rendre(sec); trimsans(sec); ajout(sec); cache_perdu(sec); taille_tardive(sec); deplacement(sec); memoire(sec); reprise(sec); tiers(sec); coffre(sec); repris(sec); plein(sec); promis(sec); blocs(sec); remplace(sec); purge(sec); retenue(sec); lent(sec); apres(sec); serveur(sec); queue(sec); reattribue(sec); lecteur(img, sz.QuadPart, sec); invalide(img, sz.QuadPart, sec); pages(sec); absent(sec); refusees(sec); intact(&d, img, sec);

    /* retrait demande : refuse tant qu'un fichier est ouvert */
    CHK(nt_open(&vol[nvol - 1], "\\default.xbe", FILE_READ_DATA, FILE_OPEN, 0, 0, &f)); REF(fk_removal(&d, 0)); CHK(nt_read(&f, 0, b, 4096, TRUE, &got)); nt_close(&f);
    fk_timers(); CHK(fk_removal(&d, 0)); REF(fk_mount(&vol[0])); out("retrait : refuse avec un fichier ouvert, accepte ensuite\n");
    CHK(fk_removal(&d, 1)); if (letters() != n) die("lettres perdues"); mountall(FALSE); out("retrait annule : volumes de nouveau lisibles\n");
    fk_timers(); CHK(fk_removal(&d, 0)); d.removed = TRUE; fk_removal(&d, 2); fk_pump(); if (letters()) die("lettre restante"); settle(); out("retrait termine\n");
    base = fk_leaks();

    /* arrachages, fichiers ouverts */
    for (k = 0; k < 20; k++) {
        ULONG j; fk_file g[26]; d.removed = FALSE; fk_arrival(&d, L"\\??\\disque0"); fk_pump(); if (letters() != n) die("retour du disque : %u volumes", letters()); mountall(FALSE);
        for (j = 0; j < nvol; j++) CHK(nt_open(&vol[j], "\\default.xbe", FILE_READ_DATA, FILE_OPEN, 0, 0, &g[j]));
        d.removed = TRUE; if (k & 1) REF(nt_read(&g[0], 0, b, 4096, TRUE, &got));
        fk_removal(&d, 2); fk_pump(); if (letters()) die("lettre restante"); for (j = 0; j < nvol; j++) { REF(nt_read(&g[j], 4096, b, 4096, TRUE, &got)); nt_close(&g[j]); } settle();
        if (k == 1) base = fk_leaks();
    }
    if (fk_leaks() > base) die("memoire perdue : %u blocs, %u au debut", fk_leaks(), base); out("20 arrachages avec des fichiers ouverts\n");
    /* des ecritures refusees, puis le retrait : le volume abandonne doit etre rendu, et le disque suivant monte */
    { UCHAR *c = VirtualAlloc(0, sz.QuadPart, 0x3000, 4); memcpy(c, img, sz.QuadPart);
      for (k = 0; k < 120; k++) {
        ULONG j; fk_file g[26]; NTSTATUS st; d.removed = FALSE; d.cut = d.cut_mode = 0; d.hotplug = k & 1; memcpy(img, c, sz.QuadPart); fk_arrival(&d, L"\\??\\disque0"); fk_pump(); if (letters() != n) die("refus puis retrait %u : %u volumes", k, letters()); mountall(FALSE); motif(0, 60000);
        d.cut_mode = 3; d.cut = d.writes + 1 + k % 9;
        for (j = 0; j < nvol; j++) { st = nt_open(&vol[j], "\\refus", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN_IF, 0, 0, &g[j]); if (st) { g[j].fo = 0; continue; } nt_write(&g[j], 0, ta, 60000, FALSE); if (k & 2) nt_flush(&g[j]); if (k & 4) { nt_close(&g[j]); g[j].fo = 0; } }
        if (k & 8) settle(); d.removed = TRUE; fk_removal(&d, 2); fk_pump(); if (letters()) die("refus puis retrait : lettre restante"); for (j = 0; j < nvol; j++) if (g[j].fo) nt_close(&g[j]); settle();
        if (k == 16) base = fk_leaks();
      }
      if (fk_leaks() > base) die("refus puis retrait : %u blocs, %u au debut", fk_leaks(), base); d.cut = d.cut_mode = d.hotplug = 0; memcpy(img, c, sz.QuadPart); VirtualFree(c, 0, 0x8000); out("120 refus suivis d'un retrait : aucun bloc de plus, disque toujours monte ensuite\n"); }

    /* comme un disque de Windows : lettre donnee a l'arrivee, montage automatique coupe, hors connexion, partition creee, copie */
    {
        static fk_disk d2; UCHAR *copy; DISK_GEOMETRY g; ULONG j; static DRIVE_LAYOUT_INFORMATION_EX lay;
        d.removed = FALSE; fk_mm_auto = TRUE; fk_mm_next = 0; fk_arrival(&d, L"\\??\\disque0"); fk_pump(); if (letters() != n || fk_mm_next) die("lettre demandee en trop"); mountall(FALSE);
        CHK(fk_ioctl(vol[0].dev, IOCTL_DISK_GET_DRIVE_GEOMETRY, 0, 0, &g, sizeof g)); if (g.MediaType != FixedMedia || vol[0].dev->Characteristics & FILE_REMOVABLE_MEDIA) die("disque fixe vu comme amovible");
        /* hors connexion, sans puis avec un fichier ouvert */
        for (j = 0; j < 2; j++) {
            if (j) CHK(nt_open(&vol[0], "\\default.xbe", FILE_READ_DATA, FILE_OPEN, 0, 0, &f));
            d.offline = TRUE; fk_removal(&d, 3); fk_pump(); if (letters()) die("volume garde hors connexion"); if (j) { REF(nt_read(&f, 4096, b, 4096, TRUE, &got)); nt_close(&f); } settle();
            CHK(fk_ioctl(ctl, IOCTL_FATXVOL_RESCAN, 0, 0, 0, 0)); if (letters()) die("volume cree hors connexion");
            d.offline = FALSE; fk_removal(&d, 3); fk_pump(); if (letters() != n) die("volumes absents apres la remise en ligne"); mountall(FALSE);
        }
        out("hors connexion et en ligne : volumes retires et rendus\n");
        fk_removal(&d, 3); fk_pump(); if (letters() != n) die("volume perdu sans changement");
        { PARTITION_INFORMATION q; CHK(fk_ioctl(vol[0].dev, IOCTL_DISK_GET_PARTITION_INFO, 0, 0, &q, sizeof q)); lay.PartitionStyle = PARTITION_STYLE_GPT; lay.PartitionCount = 1; lay.PartitionEntry[0].PartitionStyle = PARTITION_STYLE_GPT; lay.PartitionEntry[0].StartingOffset.QuadPart = q.StartingOffset.QuadPart + sec * 2048ull; lay.PartitionEntry[0].PartitionLength.QuadPart = sec * 1024ull; }
        d.layout = &lay; fk_removal(&d, 3); fk_pump(); if (letters() != n - 1) die("partition de Windows : %u volumes au lieu de %u", letters(), n - 1); settle();
        d.layout = 0; fk_removal(&d, 3); fk_pump(); if (letters() != n) die("volume non revenu"); out("partition creee par Windows : le volume recouvert disparait\n");
        /* deux disques identiques */
        copy = VirtualAlloc(0, sz.QuadPart, 0x3000, 4); memcpy(copy, img, sz.QuadPart); fk_new_disk(&d2, copy, sz.QuadPart, sec); d2.removable = TRUE; fk_arrival(&d2, L"\\??\\disque1"); fk_pump(); if (letters() != 2 * n) die("disque copie : %u volumes", letters());
        mountall(FALSE); for (got = j = 0; j < nvol; j++) { CHK(fk_ioctl(vol[j].dev, IOCTL_DISK_GET_DRIVE_GEOMETRY, 0, 0, &g, sizeof g)); if ((g.MediaType == RemovableMedia) != !!(vol[j].dev->Characteristics & FILE_REMOVABLE_MEDIA)) die("nature du disque"); if (g.MediaType == RemovableMedia) got++; } if (got != n) die("disque amovible vu comme fixe");
        { static UCHAR id[52][512]; ULONG q, w, x; union { MOUNTDEV_UNIQUE_ID u; UCHAR z[520]; } o; for (q = 0; q < nvol; q++) { CHK(fk_ioctl(vol[q].dev, IOCTL_MOUNTDEV_QUERY_UNIQUE_ID, 0, 0, &o, sizeof o)); memcpy(id[q], o.u.UniqueId, o.u.UniqueIdLength); for (w = 0; w < q; w++) { for (x = 0; x < 512 && id[q][x] == id[w][x]; x++) ; if (x == 512) die("identifiants egaux"); } } }
        fk_timers(); CHK(fk_removal(&d2, 0)); d2.removed = TRUE; fk_removal(&d2, 2); fk_pump(); if (letters() != n) die("retrait de la copie"); out("deux disques identiques : identifiants differents, disque amovible reconnu\n");
        fk_timers(); CHK(fk_removal(&d, 0)); d.removed = TRUE; fk_removal(&d, 2); fk_pump(); settle();
        d.removed = FALSE; fk_mm_disabled = TRUE; fk_mm_next = 0; fk_arrival(&d, L"\\??\\disque0"); fk_pump(); if (letters() || fk_mm_next) die("lettre donnee sans montage automatique"); fk_mm_disabled = FALSE;
        CHK(fk_removal(&d, 0)); d.removed = TRUE; fk_removal(&d, 2); fk_pump(); settle(); fk_mm_auto = FALSE; out("montage automatique coupe : pas de lettre\n");
    }

    /* image dans un fichier */
    if (sec == 512) {
        fk_file_data = img; fk_file_size = sz.QuadPart; REF(fk_ioctl(ctl, IOCTL_FATXVOL_ATTACH, L"\\??\\C:\\absent", 26, b, 4));
        CHK(fk_ioctl(ctl, IOCTL_FATXVOL_ATTACH, (PVOID)path, sizeof path - 2, b, sizeof path)); if (*(ULONG *)b != n || letters() != n) die("volumes de l'image"); mountall(FALSE);
        CHK(nt_open(&vol[0], "\\default.xbe", FILE_READ_DATA, FILE_OPEN, 0, 0, &f)); REF(fk_ioctl(ctl, IOCTL_FATXVOL_DETACH, (PVOID)path, sizeof path - 2, 0, 0)); nt_close(&f); fk_timers();
        CHK(fk_ioctl(ctl, IOCTL_FATXVOL_DETACH, (PVOID)path, sizeof path - 2, 0, 0)); if (letters() || fk_file_open) die("image non detachee"); out("image attachee et detachee\n");
    }
    /* arret de Windows, disque qui refuse toujours : l'evenement donne le nom du fichier. A la fin : rien ne s'ecrit apres un arret */
    {
        extern ULONG fk_lost50, fk_lostfiles; ULONG was, j; NTSTATUS st; d.removed = FALSE; fk_arrival(&d, L"\\??\\disque0"); fk_pump(); mountall(FALSE); j = nvol > 1;
        CHK(nt_open(&vol[j], "\\avant l'arret", FILE_WRITE_DATA, FILE_OPEN_IF, 0, 0, &f)); CHK(nt_write(&f, 0, b, 4096, FALSE)); CHK(nt_flush(&f)); CHK(nt_write(&f, 0, b + 1, 4096, FALSE)); nt_close(&f); d.cut_mode = 3; d.cut = d.writes + 1; was = fk_lostfiles;
        st = nt_shutdown(); out("arret, disque qui refuse : %08x, %u fichier signale\n", st, fk_lostfiles - was); if (fk_lostfiles != was + 1) die("arret : perte non signalee");
    }
    if (fk_locked_resources()) die("ressources prises"); ExitProcess(0);
}
