/* fatxctl redimensionner : agrandit ou reduit un volume FATX et sa partition. Le deplacement des donnees est dans
   core/fatx_resize.c ; ici, le volume, la table de partitions et les messages.
   Le volume est verrouille et demonte pendant tout le travail. Apres une interruption, la meme commande finit l'operation ; la
   tache planifiee « FATX for Windows\Resume » la lance quand fatxfsd.sys voit la marque laissee sur le disque. */
#include "fatxctl_int.h"
#include "../core/fatx_resize.h"
#ifndef FATX_GROW_BITLOCKER
#define FATX_GROW_BITLOCKER 0        /* agrandir sous BitLocker : pas avant que les essais l'aient prouve */
#endif
#include <stdlib.h>
#include <io.h>
#define MB (1024ull * 1024)
#define MO(n) ((unsigned long long)((n) / MB))
#define IMPOSSIBLE 3
#define WAIT 5                  /* tache planifiee seulement : fichiers ouverts */

/* ---------- acces au volume ---------- */
typedef struct { HANDLE h; const wchar_t *path; uint64_t size; uint32_t sector; DWORD error; } dev;
static int seek(dev *d, uint64_t o) { LARGE_INTEGER p; p.QuadPart = (LONGLONG)o; return SetFilePointerEx(d->h, p, NULL, FILE_BEGIN); }
/* un disque peut exiger une memoire alignee, et une image de console l'exige toujours */
#define LINED (1u << 20)
static uint8_t *lined(void) { static uint8_t *b; if (!b) b = VirtualAlloc(NULL, LINED, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); return b; }
static int rd(void *c, uint64_t o, void *b, size_t n)
{
    dev *d = c; DWORD k, m, max = (uintptr_t)b % FATX_PAGE ? LINED : 4u << 20; uint8_t *p = b, *q = max == LINED ? lined() : NULL;
    if (max == LINED && !q) { d->error = ERROR_NOT_ENOUGH_MEMORY; return 1; }
    for (; n; n -= m, p += m, o += m) { m = n < max ? (DWORD)n : max; if (!seek(d, o) || !ReadFile(d->h, q ? q : p, m, &k, NULL)) { d->error = GetLastError(); return 1; } if (k != m) { d->error = ERROR_HANDLE_EOF; return 1; } if (q) memcpy(p, q, m); }
    return 0;
}
static int wr(void *c, uint64_t o, const void *b, size_t n)
{
    dev *d = c; DWORD k, m, max = (uintptr_t)b % FATX_PAGE ? LINED : 4u << 20; const uint8_t *p = b; uint8_t *q = max == LINED ? lined() : NULL;
    if (max == LINED && !q) { d->error = ERROR_NOT_ENOUGH_MEMORY; return 1; }
    for (; n; n -= m, p += m, o += m) { m = n < max ? (DWORD)n : max; if (q) memcpy(q, p, m); if (!seek(d, o) || !WriteFile(d->h, q ? q : p, m, &k, NULL)) { d->error = GetLastError(); return 1; } if (k != m) { d->error = ERROR_WRITE_FAULT; return 1; } }
    return 0;
}
static int fl(void *c) { dev *d = c; if (FlushFileBuffers(d->h)) return 0; d->error = GetLastError(); return 1; }
static void *al(void *c, size_t n) { (void)c; return malloc(n); }
static void li(void *c, void *p) { (void)c; free(p); }
static HANDLE raw(const wchar_t *path) { return CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL); }
static void vclose(dev *d)
{
    DWORD k; if (d->h == INVALID_HANDLE_VALUE) return;
    DeviceIoControl(d->h, FSCTL_DISMOUNT_VOLUME, NULL, 0, NULL, 0, &k, NULL); DeviceIoControl(d->h, FSCTL_UNLOCK_VOLUME, NULL, 0, NULL, 0, &k, NULL);
    CloseHandle(d->h); d->h = INVALID_HANDLE_VALUE;
}
/* ouvre, verrouille et demonte. Un antivirus ou l'indexation peut tenir un fichier un instant */
static int vopen(dev *d)
{
    GET_LENGTH_INFORMATION l; DISK_GEOMETRY g; DWORD k; int i;
    for (i = 0; ; i++) {
        d->h = raw(d->path);
        if (d->h != INVALID_HANDLE_VALUE && DeviceIoControl(d->h, FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0, &k, NULL)) break;
        d->error = GetLastError(); if (d->h != INVALID_HANDLE_VALUE) CloseHandle(d->h);
        d->h = INVALID_HANDLE_VALUE; if (i == 40) return 0;
        Sleep(250);
    }
    if (DeviceIoControl(d->h, FSCTL_DISMOUNT_VOLUME, NULL, 0, NULL, 0, &k, NULL)) {
        DeviceIoControl(d->h, FSCTL_ALLOW_EXTENDED_DASD_IO, NULL, 0, NULL, 0, &k, NULL);
        if (DeviceIoControl(d->h, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &l, sizeof l, &k, NULL) && DeviceIoControl(d->h, IOCTL_DISK_GET_DRIVE_GEOMETRY, NULL, 0, &g, sizeof g, &k, NULL)) {
            d->sector = g.BytesPerSector; d->size = (uint64_t)l.Length.QuadPart / d->sector * d->sector; return 1;
        }
    }
    d->error = GetLastError(); vclose(d); return 0;
}
int resizing(const wchar_t *path)
{
    static uint8_t b[4096]; DWORD k; int r; HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    r = ReadFile(h, b, sizeof b, &k, NULL) && k == sizeof b && !memcmp(b, FXR_MAGIC, 8); CloseHandle(h); return r;
}

/* ---------- partition ---------- */
enum { P_OK, P_CONSOLE, P_UNKNOWN, P_DYNAMIC };
typedef struct { DWORD disk; LONGLONG start, length, room; int kind; DWORD error; } part;     /* room : longueur possible */
static int dynamic(const PARTITION_INFORMATION_EX *p, DWORD style)
{
    static const GUID data = { 0xEBD0A0A2, 0xB9E5, 0x4433, { 0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7 } };
    return style == PARTITION_STYLE_MBR ? p->Mbr.PartitionType == 0x42 : memcmp(&p->Gpt.PartitionType, &data, sizeof data) != 0;
}
static int container(const PARTITION_INFORMATION_EX *p) { BYTE t = p->Mbr.PartitionType; return t == 5 || t == 0xF || t == 0x85; }
static HANDLE odisk(const part *p) { wchar_t n[40]; swprintf(n, 40, L"\\\\.\\PhysicalDrive%lu", p->disk); return raw(n); }
/* la partition du volume, et jusqu'ou elle peut aller */
static int locate(HANDLE v, const wchar_t *path, part *p)
{
    static union { DRIVE_LAYOUT_INFORMATION_EX l; BYTE b[65536]; } u; VOLUME_DISK_EXTENTS x; GET_LENGTH_INFORMATION n; DWORD got, i, me = (DWORD)-1; HANDLE h; LONGLONG end; wchar_t d[3] = { path[4], path[5], 0 }, name[64] = L"";
    memset(p, 0, sizeof *p); p->kind = P_UNKNOWN;
    if (d[1] == L':') QueryDosDeviceW(d, name, 64);
    if (!wcsncmp(name, L"\\Device\\FatxVolume", 18)) return p->kind = P_CONSOLE;
    if (!DeviceIoControl(v, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, NULL, 0, &x, sizeof x, &got, NULL) || x.NumberOfDiskExtents != 1) return p->kind;
    p->disk = x.Extents[0].DiskNumber; p->start = x.Extents[0].StartingOffset.QuadPart;
    if ((h = odisk(p)) == INVALID_HANDLE_VALUE) { p->error = GetLastError(); return p->kind; }
    if (DeviceIoControl(h, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, NULL, 0, &u, sizeof u, &got, NULL) && DeviceIoControl(h, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &n, sizeof n, &got, NULL)) {
        for (i = 0; i < u.l.PartitionCount; i++) if (u.l.PartitionEntry[i].StartingOffset.QuadPart == p->start && u.l.PartitionEntry[i].PartitionLength.QuadPart && !(u.l.PartitionStyle == PARTITION_STYLE_MBR && container(&u.l.PartitionEntry[i]))) me = i;
        if (me != (DWORD)-1 && u.l.PartitionStyle <= PARTITION_STYLE_GPT) {
            p->length = u.l.PartitionEntry[me].PartitionLength.QuadPart; p->kind = dynamic(&u.l.PartitionEntry[me], u.l.PartitionStyle) ? P_DYNAMIC : P_OK;
            if (u.l.PartitionStyle == PARTITION_STYLE_GPT) end = u.l.Gpt.StartingUsableOffset.QuadPart + u.l.Gpt.UsableLength.QuadPart;
            else { end = n.Length.QuadPart - (LONGLONG)MB; if (end > 0xFFFFFFFFll * 512) { DISK_GEOMETRY g; if (DeviceIoControl(h, IOCTL_DISK_GET_DRIVE_GEOMETRY, NULL, 0, &g, sizeof g, &got, NULL) && end > 0xFFFFFFFFll * g.BytesPerSector) end = 0xFFFFFFFFll * g.BytesPerSector; } }
            for (i = 0; i < u.l.PartitionCount; i++) {
                PARTITION_INFORMATION_EX *q = &u.l.PartitionEntry[i]; LONGLONG s = q->StartingOffset.QuadPart, z = s + q->PartitionLength.QuadPart; if (i == me || !q->PartitionLength.QuadPart) continue;
                /* un lecteur logique ne sort pas de sa partition etendue, et chaque lecteur logique suivant est precede de sa propre table */
                if (u.l.PartitionStyle == PARTITION_STYLE_MBR && container(q) && s <= p->start && z > p->start) { if (z < end) end = z; }
                else if (s > p->start && s < end) end = s;
                if (u.l.PartitionStyle == PARTITION_STYLE_MBR && i >= 4 && me >= 4 && !container(q) && s > p->start && s - (LONGLONG)q->Mbr.HiddenSectors * 512 < end && s - (LONGLONG)q->Mbr.HiddenSectors * 512 > p->start) end = s - (LONGLONG)q->Mbr.HiddenSectors * 512;
            }
            p->room = end - p->start > p->length ? end - p->start : p->length;
        } else p->kind = P_CONSOLE;                                        /* sur un disque, mais dans aucune partition : disque de console */
    }
    CloseHandle(h); return p->kind;
}
/* change la longueur de la partition ; le contenu n'est pas touche. Le volume doit etre ferme */
static int setlength(part *p, LONGLONG length)
{
    DISK_GROW_PARTITION g = { 0 }; DWORD got; BOOL ok; HANDLE h = odisk(p); int i;
    if (h == INVALID_HANDLE_VALUE) { p->error = GetLastError(); return 0; }
    g.PartitionNumber = 0; g.BytesToGrow.QuadPart = length - p->length;
    { static union { DRIVE_LAYOUT_INFORMATION_EX l; BYTE b[65536]; } u; DWORD k; if (DeviceIoControl(h, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, NULL, 0, &u, sizeof u, &got, NULL)) for (k = 0; k < u.l.PartitionCount; k++) if (u.l.PartitionEntry[k].StartingOffset.QuadPart == p->start && u.l.PartitionEntry[k].PartitionNumber) g.PartitionNumber = u.l.PartitionEntry[k].PartitionNumber; }
    for (i = 0; ; i++) {                                                   /* Windows peut encore regarder le volume */
        ok = g.PartitionNumber && DeviceIoControl(h, IOCTL_DISK_GROW_PARTITION, &g, sizeof g, NULL, 0, &got, NULL); p->error = ok ? 0 : GetLastError(); if (ok || i == 12) break;
        Sleep(500);
    }
    if (ok) { p->length = length; DeviceIoControl(h, IOCTL_DISK_UPDATE_PROPERTIES, NULL, 0, NULL, 0, &got, NULL); }
    CloseHandle(h); return ok;
}

/* BitLocker sous ce volume, lu sur le disque. 1 : tout est chiffre ; 2 : chiffrement en cours, en pause, ou etat inconnu ; 3 : la partition a ete agrandie depuis */
typedef struct { dev d; uint64_t start; } under;
static int below(void *c, uint64_t o, void *b, uint32_t n) { under *u = c; return rd(&u->d, u->start + o, b, n); }
/* La place ajoutee a la partition est-elle chiffree ? Sans rien ecrire : le disque et le volume n'y montrent plus la meme chose.
   hidden et proven, sur un volume verrouille : toute la place ajoutee est relue, aucun morceau n'y est le meme sur le disque et dans le
   volume, sauf dans les zones de BitLocker ; puis ce qui y est ecrit n'arrive pas en clair sur le disque, et se relit */
static int extent(HANDLE v, under *u)
{
    VOLUME_DISK_EXTENTS x; DWORD got; wchar_t name[40]; memset(u, 0, sizeof *u);
    if (!DeviceIoControl(v, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, NULL, 0, &x, sizeof x, &got, NULL) || x.NumberOfDiskExtents != 1) return 0;
    u->start = (uint64_t)x.Extents[0].StartingOffset.QuadPart; swprintf(name, 40, L"\\\\.\\PhysicalDrive%lu", x.Extents[0].DiskNumber);
    return (u->d.h = CreateFileW(name, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_NO_BUFFERING, NULL)) != INVALID_HANDLE_VALUE;
}
static int above(void *c, uint64_t o, void *b, uint32_t n) { return rd(c, o, b, n); }
static int sealed(HANDLE v, uint64_t from, uint64_t to)
{
    uint8_t *b = VirtualAlloc(NULL, 2 * FATX_PAGE, MEM_COMMIT, PAGE_READWRITE); dev d = { v, NULL, 0, 0, 0 }; under u; int r = 0; DWORD k;
    DeviceIoControl(v, FSCTL_ALLOW_EXTENDED_DASD_IO, NULL, 0, NULL, 0, &k, NULL);
    if (b && extent(v, &u)) {
        r = fatx_sealed(below, &u, above, &d, from, to, b);
        /* et 64 autres places, lues seulement : BitLocker peut laisser en clair un morceau de ce qu'il dit avoir chiffre */
        for (k = 0; k < 64 && r; k++) { uint64_t at = (from + (to - from) / 64 * k + FATX_PAGE - 1) / FATX_PAGE * FATX_PAGE; if (at + FATX_PAGE <= to && (below(&u, at, b, FATX_PAGE) || above(&d, at, b + FATX_PAGE, FATX_PAGE) || !memcmp(b, b + FATX_PAGE, FATX_PAGE))) r = 0; }
        CloseHandle(u.d.h);
    }
    if (b) VirtualFree(b, 0, MEM_RELEASE);
    return r;
}
static int zone_at(uint64_t at) { int k; for (k = 0; k < fxr_zone_count; k++) if (at < fxr_zones[k].off + (fxr_zones[k].real ? fxr_zones[k].real : fxr_zones[k].len) && at + FATX_PAGE > fxr_zones[k].off) return 1; return 0; }
static int hidden(under *u, dev *d, uint64_t from, uint64_t to)
{
    uint8_t *b = VirtualAlloc(NULL, 2 * MB, MEM_COMMIT, PAGE_READWRITE); uint64_t at = (from + FATX_PAGE - 1) / FATX_PAGE * FATX_PAGE; uint32_t n, i; int r = b != NULL;
    for (to = to / FATX_PAGE * FATX_PAGE; r && at < to; at += n) {
        n = to - at < MB ? (uint32_t)(to - at) : (uint32_t)MB;
        if (below(u, at, b, n) || rd(d, at, b + MB, n)) { r = 0; break; }
        for (i = 0; i < n && r; i += FATX_PAGE) if (!memcmp(b + i, b + MB + i, FATX_PAGE)) {
            if (!zone_at(at + i)) { r = 0; fwprintf(stderr, T(L"place ajoutee en clair a l'octet %llu\n", L"the added space is not encrypted at byte %llu\n"), at + i); }
        }
    }
    if (b) VirtualFree(b, 0, MEM_RELEASE);
    return r;
}
static int proven(dev *d, uint64_t from, uint64_t to)
{
    static const char text[] = "FATX for Windows"; uint8_t *b = VirtualAlloc(NULL, 2 * FATX_PAGE, MEM_COMMIT, PAGE_READWRITE); under u; uint64_t at[3]; int i, k, r = 0;
    if (b && sealed(d->h, from, to) && fatx_sealed_at(from, to, at) && extent(d->h, &u)) {
        for (r = hidden(&u, d, from, to), i = 0; i < 3 && r; i++) {
            if (zone_at(at[i])) continue;                                  /* jamais sur une zone de BitLocker */
            for (k = 0; k < (int)FATX_PAGE; k += 16) memcpy(b + k, text, 16);
            if (wr(d, at[i], b, FATX_PAGE) || fl(d) || below(&u, at[i], b + FATX_PAGE, FATX_PAGE) || !memcmp(b, b + FATX_PAGE, FATX_PAGE) || rd(d, at[i], b + FATX_PAGE, FATX_PAGE) || memcmp(b, b + FATX_PAGE, FATX_PAGE)) r = 0;
        }
        CloseHandle(u.d.h);
    }
    if (b) VirtualFree(b, 0, MEM_RELEASE);
    return r;
}
static uint64_t known;                                                     /* taille que BitLocker dit avoir chiffree, 0 si inconnue */
static int bitlocker(HANDLE v)
{
    known = 0; fxr_zone_count = 0;
    static uint8_t b[4096]; static fatx_zone z[FATX_ZONES]; GET_LENGTH_INFORMATION l; DISK_GEOMETRY g; DWORD got; int n, r = 2; under u; wchar_t name[40];
    union { VOLUME_DISK_EXTENTS x; BYTE b[4096]; } e;
    if (!DeviceIoControl(v, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, NULL, 0, &e, sizeof e, &got, NULL)) { DWORD k = GetLastError(); return k == ERROR_INVALID_FUNCTION || k == ERROR_NOT_SUPPORTED ? 0 : 2; }     /* image, VeraCrypt : pas sur un disque */
    if (e.x.NumberOfDiskExtents != 1 || !DeviceIoControl(v, IOCTL_DISK_GET_DRIVE_GEOMETRY, NULL, 0, &g, sizeof g, &got, NULL) || !DeviceIoControl(v, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &l, sizeof l, &got, NULL)) return 2;
    memset(&u, 0, sizeof u); u.start = (uint64_t)e.x.Extents[0].StartingOffset.QuadPart; swprintf(name, 40, L"\\\\.\\PhysicalDrive%lu", e.x.Extents[0].DiskNumber);
    if ((u.d.h = CreateFileW(name, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL)) == INVALID_HANDLE_VALUE) return 2;
    if ((n = fatx_bitlocker_zones(below, &u, (uint64_t)l.Length.QuadPart, g.BytesPerSector, b, z)) == 0) r = 0;
    fxr_zones = z; fxr_zone_count = n > 0 ? n : 0;
    if (n > 0 && fatx_bitlocker_done(below, &u, z, b)) r = 1;
    if (n > 0) { known = fatx_bitlocker_size(below, &u, z, b); if (known && known / FATX_PAGE < (uint64_t)l.Length.QuadPart / FATX_PAGE) r = 3; }
    CloseHandle(u.d.h); return r;
}

/* ---------- messages ---------- */
static int shown = -1, quiet;
static void show(uint64_t done, uint64_t total)
{
    int p = total ? (int)(done * 100 / total) : 100, tty = _isatty(1); if (p > 100) p = 100;
    if (quiet || p == shown || (!tty && p / 10 == shown / 10 && shown >= 0)) return;
    shown = p; if (tty) wprintf(L"\r%3d %%", p); else wprintf(L"%d %%\n", p);
    if (tty && p == 100) wprintf(L"\n");
    fflush(stdout);
}
static int fail(const dev *d, const wchar_t *l, int e)
{
    if (e == FATX_ENOSPC) fwprintf(stderr, T(L"%ls : les fichiers ne tiennent pas dans cette taille\n", L"%ls the files do not fit in this size\n"), l);
    else if (e == FATX_ECORRUPT) fwprintf(stderr, T(L"%ls : volume abime ; d'abord : fatxctl reparer %ls\n", L"%ls damaged volume; run first: fatxctl repair %ls\n"), l, l);
    else if (e == FATX_EROFS) fwprintf(stderr, T(L"%ls : un autre outil a reduit la partition ; lui rendre d'abord sa taille d'origine\n", L"%ls another tool shrank the partition; give it its original size back first\n"), l);
    else if (e == FATX_EINVAL) fwprintf(stderr, T(L"%ls : taille impossible ; tailles possibles : fatxctl redimensionner %ls\n", L"%ls impossible size; to see the possible sizes: fatxctl resize %ls\n"), l, l);
    else if (e == FATX_EFORMAT) fwprintf(stderr, T(L"%ls : en-tete inhabituel, changement de taille refuse\n", L"%ls unusual header, resize refused\n"), l);
    else if (e == FATX_EMOVED) fwprintf(stderr, T(L"%ls : BitLocker a mis ses donnees sur une place du volume qui sert ; arret avant d'ecrire dessus\n", L"%ls BitLocker put its own data on a part of the volume that is in use; stopped before writing there\n"), l);
    else if (e == FATX_ENOMEM) fwprintf(stderr, T(L"%ls : pas assez de memoire\n", L"%ls not enough memory\n"), l);
    else { fwprintf(stderr, T(L"%ls : le disque ne repond plus, erreur %lu\n", L"%ls the disk no longer answers, error %lu\n"), l, d->error); return 1; }
    return e == FATX_ENOMEM ? 1 : IMPOSSIBLE;
}
static void nopart(const part *p, const wchar_t *l)
{
    if (p->kind == P_CONSOLE) fwprintf(stderr, T(L"%ls : partition d'un disque de console, sa taille est fixee par la console\n", L"%ls partition of a console disk: the console sets its size\n"), l);
    else if (p->kind == P_DYNAMIC) fwprintf(stderr, T(L"%ls : disque dynamique ou partition speciale, non pris en charge\n", L"%ls dynamic disk or special partition, not supported\n"), l);
    else fwprintf(stderr, T(L"%ls : Windows ne dit pas ou se trouve ce volume. Pour l'agrandir, utiliser le programme qui l'a ouvert (VeraCrypt Expander), puis : fatxctl redimensionner %ls\n", L"%ls Windows does not tell where this volume is. To extend it, use the program that opened it (VeraCrypt Expander), then: fatxctl resize %ls\n"), l, l);
}

/* agrandi, un volume sous BitLocker garderait en clair ce qui est ecrit dans la place ajoutee : BitLocker ne sait la chiffrer qu'avec
   ses propres fichiers, dont les noms sont trop longs pour FATX. Constate sur Server 2022, la protection est alors suspendue */
static int clear(const wchar_t *l, int bl, int grown)
{
    if (grown) fwprintf(stderr, T(L"%ls : volume sous BitLocker dont la partition a ete agrandie par un autre outil. Refuse : la place ajoutee ne serait pas chiffree. Rendre a la partition sa taille d'origine\n", L"%ls BitLocker volume whose partition was extended by another tool. Refused: the added space would not be encrypted. Give the partition its original size back\n"), l);
    else if (bl == 2) fwprintf(stderr, T(L"%ls : BitLocker n'a pas fini de chiffrer ce volume, ou son etat est inconnu. Changement de taille refuse\n", L"%ls BitLocker has not finished encrypting this volume, or its state is unknown. Resize refused\n"), l);
    else fwprintf(stderr, T(L"%ls : un volume sous BitLocker ne peut pas etre agrandi : la place ajoutee ne serait pas chiffree, et les fichiers qui s'y trouvent seraient lisibles sans la cle\n", L"%ls a BitLocker volume cannot be extended: the added space would not be encrypted, and the files there could be read without the key\n"), l);
    return IMPOSSIBLE;
}

/* ---------- operation ---------- */
/* Agrandi par Windows, sous BitLocker : attendre que la place ajoutee soit chiffree, ce qui prend une seconde, et que BitLocker la compte
   dans la taille qu'il connait : apres une coupure, il peut n'en avoir chiffre qu'une partie. Le volume sert pendant
   ce temps. Rend le nouvel etat de BitLocker */
static int awaited(HANDLE v, int bl)
{
    static uint8_t b[4096]; dev d = { v, NULL, 0, 0, 0 }; uint64_t from; GET_LENGTH_INFORMATION l; DWORD k; int i;
    if (!FATX_GROW_BITLOCKER || !bl || rd(&d, 0, b, sizeof b) || !fatx_noted(b, &from) || !DeviceIoControl(v, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &l, sizeof l, &k, NULL) || (uint64_t)l.Length.QuadPart <= from) return bl;
    for (i = 0; i < 120 && !(sealed(v, from, (uint64_t)l.Length.QuadPart) && bitlocker(v) == 1); i++) Sleep(1000);
    return bitlocker(v);
}
/* met le volume a cette taille en changeant sa partition, puis le rouvre. 0 : le volume n'a pas pu etre rouvert */
static int fit(dev *d, part *p, uint64_t size)
{
    LONGLONG n; if (d->size == size) return 1;
    if (p->kind != P_OK) return 1;
    n = p->length + ((LONGLONG)size - (LONGLONG)d->size);
    if (n <= 0 || n > p->room) return 1;
    vclose(d); setlength(p, n); return vopen(d);
}
/* Le volume convient a la taille de la partition : effacer la note laissee pour une autre taille */
static int adopt(fatx_io *io, uint32_t sector, uint64_t size)
{
    static uint8_t b[4096]; uint64_t from;
    if (io->read(io->ctx, 0, b, sector)) return 0;
    if (!fatx_noted(b, &from) || from == size) return 1;
    fatx_note(b, 0); return !io->write(io->ctx, 0, b, sector) && !io->flush(io->ctx);
}
static HANDLE below_of; static int reread(void) { int r = bitlocker(below_of); return r == 2 && !fxr_zone_count ? -1 : 0; }
/* du disque marque au volume fini */
static int carry(dev *d, part *p, fatx_io *io, const wchar_t *l)
{
    uint64_t from, to, high; int e, s = fxr_state(io, d->sector, &from, &to);
    if (s < 0) return fail(d, l, s == FATX_ECORRUPT ? FATX_EFORMAT : s);
    high = from > to ? from : to;
    if (s == FXR_MARKED || s == FXR_SLIDING) {
        if (d->size < high && !fit(d, p, high)) return fail(d, l, FATX_EIO);
        if (d->size < high) {
            if (s == FXR_MARKED && !fxr_cancel(io, d->sector, d->size)) { fwprintf(stderr, T(L"%ls : la partition n'a pas pu etre agrandie, erreur %lu ; le volume est comme avant\n", L"%ls the partition could not be extended, error %lu; the volume is as before\n"), l, p->error); return 1; }
            fwprintf(stderr, T(L"%ls : la partition doit retrouver %llu Mo pour finir\n", L"%ls the partition must be %llu MB again to finish\n"), l, MO(high)); return IMPOSSIBLE;
        }
        shown = -1; if (!quiet) wprintf(T(L"%ls : deplacement des donnees\n", L"%ls moving the data\n"), l);
        below_of = d->h; fxr_reread = fxr_zone_count ? reread : NULL; e = fxr_slide(io, d->sector, d->size); fxr_reread = NULL;
        if (e == FATX_EMOVED && fxr_state(io, d->sector, NULL, NULL) == FXR_MARKED && !fxr_cancel(io, d->sector, d->size)) { fwprintf(stderr, T(L"%ls : BitLocker a deplace ses donnees pendant la preparation ; la disposition du volume n'a pas change. Recommencer\n", L"%ls BitLocker moved its own data during the preparation; the layout of the volume has not changed. Try again\n"), l); return 1; }
        if (e) return fail(d, l, e == FATX_ECORRUPT ? FATX_EFORMAT : e);
        show(1, 1);
    }
    if (!fit(d, p, to)) return fail(d, l, FATX_EIO);
    if ((e = fxr_finish(io, d->sector, d->size)) != 0) return fail(d, l, e);
    if (d->size > to) { fwprintf(stderr, T(L"%ls : volume pret pour %llu Mo, mais la partition n'a pas pu etre reduite, erreur %lu. Volume en lecture seule. Pour rendre au volume la taille de la partition : fatxctl redimensionner %ls\n", L"%ls the volume is ready for %llu MB, but the partition could not be shrunk, error %lu. The volume is read-only. To give the volume the size of the partition again: fatxctl resize %ls\n"), l, MO(to), p->error, l); return 1; }
    return 0;
}
static int parse(const wchar_t *t, uint64_t *n)
{
    wchar_t *z; uint64_t v = _wcstoui64(t, &z, 10), u = MB; if (z == t || t[0] == L'-') return 0;
    switch (*z | 32) { case L'g': u = MB << 10; z++; break; case L't': u = MB << 20; z++; break; case L'm': z++; break; }
    if ((*z | 32) == L'b' || (*z | 32) == L'o') z++;
    if (*z || !v || v > (1ull << 60) / u) return 0;
    *n = v * u; return 1;
}
static int one(const wchar_t *path, const wchar_t *l, const wchar_t *size, int only)      /* only : 1, finir une operation ; 2, suivre une partition changee par Windows */
{
    dev d = { INVALID_HANDLE_VALUE, path, 0, 0, 0 }; fatx_io io = { &d, rd, wr, fl, al, li, NULL }; part p; HANDLE h = raw(path), lock; int e, s, rc = 0, grown, bl; const wchar_t *later = NULL; uint64_t from, to = 0, low, next, top; wchar_t r[80];
    if (h == INVALID_HANDLE_VALUE) { fwprintf(stderr, T(L"%ls : volume inaccessible, erreur %lu\n", L"%ls cannot open the volume, error %lu\n"), l, GetLastError()); return 1; }
    lock = claim(h, only); if (!lock) { CloseHandle(h); fwprintf(stderr, T(L"%ls : une optimisation ou un changement de taille est deja en cours sur ce disque\n", L"%ls an optimization or a resize is already running on this disk\n"), l); return BUSY; }
    locate(h, path, &p); bl = awaited(h, bitlocker(h)); CloseHandle(h);
    if (only == 1 && !resizing(path)) { unclaim(lock); return -1; }                /* fini entre-temps par la commande de l'utilisateur */
    if (!vopen(&d)) { if (only == 2) { unclaim(lock); return d.error == ERROR_ACCESS_DENIED || d.error == ERROR_SHARING_VIOLATION || d.error == ERROR_LOCK_VIOLATION ? WAIT : 1; } fwprintf(stderr, T(L"%ls : volume utilise par un programme ; fermer ses fichiers et ses dossiers, erreur %lu\n", L"%ls the volume is in use; close its files and folders, error %lu\n"), l, d.error); unclaim(lock); return 1; }
    if (bl) bl = bitlocker(d.h);                                            /* ses zones ont pu bouger avant le verrouillage */
    SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);
    s = fxr_state(&io, d.sector, NULL, NULL); if (s < 0) { rc = fail(&d, l, s == FATX_ECORRUPT ? FATX_EFORMAT : s); goto out; }
    if (s != FXR_NONE) { if (!quiet) wprintf(T(L"%ls : reprise du changement de taille interrompu\n", L"%ls resuming the interrupted resize\n"), l); rc = carry(&d, &p, &io, l); goto out; }
    if (only == 1) goto out;
    e = fxr_origin(&io, d.sector, d.size, &from); grown = !e; if (e && e != FATX_EINVAL) { rc = fail(&d, l, e); goto out; }
    if (bl == 3 && (!FATX_GROW_BITLOCKER || only != 2 || !grown)) { rc = clear(l, bl, 1); from = d.size; goto out; }
    if (!grown) { from = d.size; if (!adopt(&io, d.sector, d.size)) { rc = fail(&d, l, FATX_EIO); goto out; } if (only) goto out; }       /* la table garde sa longueur : remonter le volume suffit */
    if (from > d.size && size) { later = size; size = NULL; }                /* Windows a deja reduit la partition : d'abord s'y adapter */
    if (bl && (bl == 2 || (grown && !(FATX_GROW_BITLOCKER && bl == 1 && d.size > from && proven(&d, from, d.size))))) { rc = clear(l, bl, grown && bl != 2); goto undo; }
    top = p.kind == P_OK && !bl ? d.size + (uint64_t)(p.room - p.length) : d.size;
    if (size && parse(size, &to)) ;
    else if (size && wcscmp(size, L"min") && wcscmp(size, L"max")) { fwprintf(stderr, T(L"usage : fatxctl redimensionner X: [taille | min | max], par exemple 500G ou 750000M\n", L"usage: fatxctl resize X: [size | min | max], for example 500G or 750000M\n")); rc = 2; goto out; }
    else if (size && size[1] == L'a') to = top;
    else if (!size && grown) to = d.size;
    else {
        if ((e = fxr_limits(&io, d.sector, from, MB, &low, &next)) != 0) { rc = fail(&d, l, e); goto out; }
        if (!size) {
            wprintf(T(L"%ls : %llu Mo\n", L"%ls %llu MB\n"), l, MO(from));
            if (p.kind == P_OK && low < from) wprintf(T(L"reduire : jusqu'a %llu Mo\n", L"shrink: down to %llu MB\n"), MO(low)); else wprintf(T(L"reduire : impossible\n", L"shrink: not possible\n"));
            if (bl) wprintf(T(L"agrandir : impossible sous BitLocker, la place ajoutee ne serait pas chiffree\n", L"extend: not possible with BitLocker, the added space would not be encrypted\n")); else if (next && next <= top) wprintf(T(L"agrandir : de %llu a %llu Mo\n", L"extend: from %llu to %llu MB\n"), MO(next), MO(top)); else wprintf(T(L"agrandir : pas assez de place libre juste apres la partition\n", L"extend: not enough free space right after the partition\n"));
            if (p.kind != P_OK) nopart(&p, l);
            goto out;
        }
        to = low;
    }
    if (to == from && !grown) { wprintf(T(L"%ls : deja a cette taille\n", L"%ls already this size\n"), l); goto out; }
    if (to != d.size && p.kind != P_OK) { nopart(&p, l); rc = IMPOSSIBLE; goto out; }
    if (bl && !grown && to > from) { rc = clear(l, bl, 0); goto out; }
    if (to > top) { fwprintf(stderr, T(L"%ls : %llu Mo au plus, d'apres la place libre juste apres la partition\n", L"%ls %llu MB at most, from the free space right after the partition\n"), l, MO(top)); rc = IMPOSSIBLE; goto out; }
    wprintf(T(L"%ls : de %llu a %llu Mo. En cas d'interruption, rien n'est perdu : l'operation reprend au branchement du disque, ou avec la meme commande\n", L"%ls from %llu to %llu MB. If this is interrupted, nothing is lost: it resumes when the disk is plugged in, or with the same command\n"), l, MO(from), MO(to));
    if (to < from) wprintf(T(L"%ls : liberation de la fin du volume\n", L"%ls freeing the end of the volume\n"), l);
    fxr_progress = show; if ((e = from > d.size ? fxr_prepare_cut(&io, d.sector, from, to) : fxr_prepare(&io, d.sector, from, to)) != 0) { rc = fail(&d, l, e); goto undo; }
    rc = carry(&d, &p, &io, l); goto out;
undo:                                                                      /* Windows a deja change la partition, et rien n'est ecrit : lui rendre sa taille */
    /* pas si BitLocker a deja chiffre une partie de la place ajoutee, apres une coupure : le volume reste en lecture seule, et BitLocker finit */
    if (only == 2 && p.kind == P_OK && from != d.size && (!bl || (known > 1 && known <= from))) fit(&d, &p, from);
out:
    vclose(&d); SetThreadExecutionState(ES_CONTINUOUS);
    if (!rc && (to || s != FXR_NONE)) { swprintf(r, 80, L"%ls\\", path[1] == L'\\' && path[2] == L'.' ? path + 4 : path); GetVolumeInformationW(r, NULL, 0, NULL, NULL, NULL, NULL, 0); if (!quiet && (to || s != FXR_NONE)) wprintf(T(L"%ls : termine\n", L"%ls done\n"), l); }
    unclaim(lock); return !rc && later ? one(path, l, later, 0) : rc;
}
/* Agrandi ou reduit par la Gestion des disques ou diskpart : fatxfsd.sys a note la demande dans l'en-tete, avec la taille pour
   laquelle le volume est encore dispose. 1 : la partition a change depuis ; 2 : pas encore */
static int asked(const wchar_t *path)
{
    static uint8_t b[4096]; DWORD n; uint64_t from; GET_LENGTH_INFORMATION l; DISK_GEOMETRY g; int r = 0; HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    if (ReadFile(h, b, sizeof b, &n, NULL) && n == sizeof b && (!memcmp(b, "FATX", 4) || !memcmp(b, "XTAF", 4)) && fatx_noted(b, &from) && DeviceIoControl(h, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &l, sizeof l, &n, NULL) && DeviceIoControl(h, IOCTL_DISK_GET_DRIVE_GEOMETRY, NULL, 0, &g, sizeof g, &n, NULL))
        r = (uint64_t)l.Length.QuadPart / g.BytesPerSector * g.BytesPerSector != from ? 1 : 2;
    CloseHandle(h); return r;
}
/* un volume de la tache planifiee ; done : ceux deja essayes, un disque qui refuse ne doit pas la faire tourner sans fin */
static int again(const wchar_t *path, const wchar_t *l, wchar_t (*done)[80], int *n)
{
    int i, e; static int told, turns;
    if (!resizing(path)) {
        if (!(e = asked(path))) return 0;
        for (i = 0; i < *n; i++) if (!wcscmp(done[i], path)) return 0;
        if (e == 2) return turns++ < 24 ? 3 : 0;                           /* Windows va reduire la partition ; s'il ne le fait pas, la note ne gene pas */
        e = one(path, l, NULL, 2); if (e == BUSY) return 3;
        if (e != WAIT) { told = turns = 0; if (e && *n < 64) wcscpy(done[(*n)++], path); }
        if (e == WAIT) { if (!told++) report(EVENTLOG_INFORMATION_TYPE, T(L"%ls : la taille de la partition a change ; le volume suivra des que ses fichiers seront fermes", L"%ls the size of the partition has changed; the volume will follow as soon as its files are closed"), l); return 3; }
        if (e) report(EVENTLOG_WARNING_TYPE, T(L"%ls : le volume n'a pas pu suivre la taille de la partition ; ses fichiers sont intacts. Essayer : fatxctl redimensionner %ls", L"%ls the volume could not follow the size of the partition; its files are intact. Try: fatxctl resize %ls"), l, l); else report(EVENTLOG_INFORMATION_TYPE, T(L"%ls : le volume a suivi la taille de la partition", L"%ls the volume has followed the size of the partition"), l);
        return 0;
    }
    for (i = 0; i < *n; i++) if (!wcscmp(done[i], path)) return 0;
    if (*n == 64) return 0;
    wcscpy(done[(*n)++], path); if ((e = one(path, l, NULL, 1)) < 0) return 0;
    if (!e) { report(EVENTLOG_INFORMATION_TYPE, T(L"%ls : changement de taille termine", L"%ls resize finished"), l); return 0; }
    report(EVENTLOG_WARNING_TYPE, T(L"%ls : changement de taille non termine ; brancher de nouveau le disque, ou lancer fatxctl redimensionner %ls", L"%ls resize not finished; plug the disk in again, or run fatxctl resize %ls"), l, l);
    if (!resizing(path)) { --*n; return 2; }                               /* disque debranche : l'essayer encore s'il revient */
    return 1;                                                              /* Windows vient de regarder le volume : evenement 100 */
}
/* tache planifiee : tous les volumes, avec ou sans lettre, puis de nouveau, pour ceux branches entre-temps. Windows ne lance
   qu'une tache a la fois : l'evenement 100 de chaque essai manque ne la relance pas, d'ou l'attente a la fin */
static int resume(void)
{
    static wchar_t done[64][80]; wchar_t name[80], letter[80], path[8] = L"\\\\.\\X:", root[4] = L"X:\\"; HANDLE f; DWORD k, drives; int n = 0, before, failed = 0, gone, wait, slept = 0;
    SetErrorMode(SEM_FAILCRITICALERRORS); quiet = 1;
    do {
        before = n; gone = wait = 0;
        if ((f = FindFirstVolumeW(name, 80)) != INVALID_HANDLE_VALUE) {
            do {
                UINT t = GetDriveTypeW(name); if (t != DRIVE_FIXED && t != DRIVE_REMOVABLE) continue;
                if (GetVolumePathNamesForVolumeNameW(name, letter, 80, &k) && letter[0]) letter[wcslen(letter) - 1] = 0; else wcscpy(letter, name);
                name[wcslen(name) - 1] = 0; { int e = again(name, letter, done, &n); failed |= e == 1 || e == 2; gone |= e == 2; wait |= e == 3; }
            } while (FindNextVolumeW(f, name, 80));
            FindVolumeClose(f);
        }
        /* certains programmes de chiffrement donnent une lettre sans declarer le volume a Windows */
        for (drives = GetLogicalDrives(), k = 0; k < 26; k++) {
            UINT t; if (!(drives >> k & 1)) continue;
            root[0] = path[4] = (wchar_t)(L'A' + k); t = GetDriveTypeW(root); if ((t != DRIVE_FIXED && t != DRIVE_REMOVABLE) || GetVolumeNameForVolumeMountPointW(root, name, 80)) continue;
            { int e = again(path, path + 4, done, &n); failed |= e == 1 || e == 2; gone |= e == 2; wait |= e == 3; }
        }
        if (wait) Sleep(slept++ < 12 ? 5000 : 60000); else if (failed) Sleep(5000);      /* chaque verrou demande fait fermer des dossiers a l'Explorateur */
    } while (n != before || gone || wait);
    return failed;
}
int resize(const wchar_t *what, const wchar_t *size)
{
    wchar_t path[8] = L"\\\\.\\X:", l[4] = L"X:", fs[16] = L"", root[4] = L"X:\\"; fxr_progress = show;
    if (!wcscmp(what, L"reprise") || !wcscmp(what, L"resume")) return resume();
    if (!what[0] || what[1] != L':' || (what[2] && (what[2] != L'\\' || what[3]))) { fwprintf(stderr, T(L"il faut une lettre, par exemple X:\n", L"a drive letter is needed, for example X:\n")); return 2; }
    path[4] = l[0] = root[0] = what[0];
    if ((!GetVolumeInformationW(root, NULL, 0, NULL, NULL, NULL, fs, 16) || (wcscmp(fs, L"FATX") && wcscmp(fs, L"XTAF"))) && !resizing(path)) { fwprintf(stderr, T(L"%c: n'est pas un volume FATX\n", L"%c: is not a FATX volume\n"), what[0]); return 1; }
    return one(path, l, size, 0);
}
