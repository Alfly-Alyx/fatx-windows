/* Chaine complete : disque, fatxvol, gestionnaire de montage, fatxfsd.
   Usage : volumes image secteur   (image d'un disque entier avec default.xbe sur chaque partition) */
#include "fakent.h"
#include "../../driver/vol/fatxctl.h"
#include <mountdev.h>
__declspec(dllimport) HANDLE __stdcall CreateFileA(const char *, ULONG, ULONG, void *, ULONG, ULONG, HANDLE);
__declspec(dllimport) int __stdcall ReadFile(HANDLE, void *, ULONG, ULONG *, void *);
__declspec(dllimport) int __stdcall GetFileSizeEx(HANDLE, PLARGE_INTEGER);
__declspec(dllimport) char *__stdcall GetCommandLineA(void);
__declspec(dllimport) void __stdcall ExitProcess(unsigned);
__declspec(dllimport) void *__stdcall VirtualAlloc(void *, SIZE_T, ULONG, ULONG);
extern unsigned long strtoul(const char *, char **, int);
NTSTATUS NTAPI VolDriverEntry(PDRIVER_OBJECT, PUNICODE_STRING);
static UCHAR b[70000];
#define CHK(e) do { NTSTATUS s_ = (e); if (!NT_SUCCESS(s_)) die("ligne %u : %s : %08x", __LINE__, #e, s_); } while (0)
#define REF(e) do { if (NT_SUCCESS(e)) die("ligne %u : %s accepte", __LINE__, #e); } while (0)
static ULONG letters(void) { ULONG k, n = 0; for (k = 0; k < 26; k++) if (fk_letters[k].name[0]) n++; return n; }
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

    /* volume a reparer : signale une fois par montage, et encore au montage suivant */
    { extern ULONG fk_events, fk_logged; ULONG s = 0; if (fk_events || fk_logged) die("volume sain signale abime"); CHK(nt_open(&vol[0], "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f));
      CHK(nt_fsctl(&f, FSCTL_IS_VOLUME_DIRTY, 0, 0, &s, 4, &got)); if (got != 4 || s) die("volume sain dit abime"); CHK(nt_fsctl(&f, FSCTL_MARK_VOLUME_DIRTY, 0, 0, 0, 0, &got)); CHK(nt_fsctl(&f, FSCTL_MARK_VOLUME_DIRTY, 0, 0, 0, 0, &got)); nt_close(&f);
      CHK(nt_open(&vol[0], "", FILE_READ_DATA, FILE_OPEN, 0, 0, &f)); CHK(nt_fsctl(&f, FSCTL_IS_VOLUME_DIRTY, 0, 0, &s, 4, &got)); nt_close(&f); if (got != 4 || s != VOLUME_IS_DIRTY || fk_events != 1 || fk_logged != 1) die("volume abime non signale : %x, %u, %u", s, fk_events, fk_logged);
      fk_timers(); CHK(fk_removal(&d, 0)); CHK(fk_removal(&d, 1)); mountall(FALSE); if (fk_events != 2 || fk_logged != 2) die("volume abime non signale au montage : %u, %u", fk_events, fk_logged); out("volume a reparer : signale\n"); }
    racine(&d, img);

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
    if (fk_locked_resources()) die("ressources prises"); ExitProcess(0);
}
