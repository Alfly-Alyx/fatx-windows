/* ufatx.dll : formatage et verification des volumes FATX (Xbox) et XTAF (Xbox 360).
 *   FormatVolume  appelee par VolFormat, voir volfmt.h (cles de registre "FATX" et "XTAF")
 *   ChkdskEx      appelee par fatxctl verifier ; chkdsk voit un volume FATX comme RAW et ne la charge pas,
 *                 mais un module commun pour chkdsk peut l'appeler
 *   FormatEx      appelee par format X: /fs:fatx
 * Les deux dernieres ont l'interface interne de Windows, qui n'est pas documentee : tout pointeur recu
 * est controle avant usage, et l'affichage passe par la console au lieu de l'objet de Windows. */
#include <windows.h>
#include <winioctl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "volume.h"
#include "volread.h"
#include "volchk.h"
#include "../../core/fatx.h"
#include "../../core/fatx_journal.h"

/* messages dans la langue de Windows : francais, sinon anglais */
static int french(void) { static int f = -1; if (f < 0) f = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_FRENCH; return f; }
#define T(fr, en) (french() ? fr : en)
#define CHUNK 0x100000u
typedef int (*FATX_REST)(void);

/* ---------- acces au volume pour le coeur FATX ---------- */
typedef struct dev { PVOLUME v; PUCHAR buf; DWORD error; FATX_REST rest; ULONGLONG since; } dev;

/* controle automatique : le volume est referme deux fois par seconde, sinon le disque ne pourrait pas etre retire */
static BOOL d_rest(dev *d)
{
    PCWSTR name = d->v->Name; VOLUME n; DWORD e; if (!d->rest || GetTickCount64() - d->since < 500) return TRUE;
    VolumeCloseRead(d->v); d->v->Handle = INVALID_HANDLE_VALUE;
    if (!d->rest()) { d->error = ERROR_CANCELLED; return FALSE; }
    if ((e = VolumeOpenRead(name, &n)) != 0) { d->error = e; return FALSE; }
    if (n.Size != d->v->Size || n.SectorSize != d->v->SectorSize) { VolumeCloseRead(&n); d->error = ERROR_CANCELLED; return FALSE; }
    *d->v = n; d->since = GetTickCount64(); return TRUE;
}

static int d_read(void *c, uint64_t off, void *b, size_t n)
{
    dev *d = c; LARGE_INTEGER p; DWORD got, len;
    p.QuadPart = (LONGLONG)off;
    if (!d_rest(d)) return 1;
    if (!SetFilePointerEx(d->v->Handle, p, NULL, FILE_BEGIN)) { d->error = GetLastError(); return 1; }
    for (; n; n -= len, b = (char *)b + len) {
        len = n < CHUNK ? (DWORD)n : CHUNK;
        if (!ReadFile(d->v->Handle, d->buf, len, &got, NULL)) { d->error = GetLastError(); return 1; }
        if (got != len) { d->error = ERROR_READ_FAULT; return 1; }
        memcpy(b, d->buf, len);
        if (d->rest && n > len) { p.QuadPart += len; if (!d_rest(d) || !SetFilePointerEx(d->v->Handle, p, NULL, FILE_BEGIN)) return 1; }
    }
    return 0;
}
static int d_write(void *c, uint64_t off, const void *b, size_t n) { dev *d = c; DWORD e = VolumeWrite(d->v, off, b, (ULONG)n); if (e) d->error = e; return e != 0; }
static int d_flush(void *c) { dev *d = c; DWORD e = VolumeFlush(d->v); if (e) d->error = e; return e != 0; }
static void *d_alloc(void *c, size_t n) { (void)c; return HeapAlloc(GetProcessHeap(), 0, n); }
static void d_release(void *c, void *p) { (void)c; HeapFree(GetProcessHeap(), 0, p); }
static void d_now(void *c, uint16_t o[6])
{ SYSTEMTIME t; (void)c; GetLocalTime(&t); o[0] = t.wYear; o[1] = t.wMonth; o[2] = t.wDay; o[3] = t.wHour; o[4] = t.wMinute; o[5] = t.wSecond; }

static BOOL d_open(dev *d, PVOLUME v, fatx_io *io)
{
    d->v = v; d->error = 0; d->rest = NULL; d->since = GetTickCount64(); d->buf = VirtualAlloc(NULL, CHUNK, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    memset(io, 0, sizeof *io); io->ctx = d; io->read = d_read; io->write = d_write; io->flush = d_flush; io->alloc = d_alloc; io->release = d_release; io->now = d_now;
    return d->buf != NULL;
}

static void say(const char *f, ...);

/* ---------- formatage ---------- */
/* Taille par defaut : 16 Kio comme la console, plus grand au-dela de ce que les tables permettent en pratique. */
static ULONG default_cluster(ULONGLONG size) { return size <= 256ull << 30 ? 16384 : size <= 512ull << 30 ? 32768 : 65536; }

/* Un volume chiffre par BitLocker garde trois copies de ses cles au milieu des donnees : il les montre a zero et y refuse
   toute ecriture (erreur 19). Leur place est dans le premier secteur chiffre, que seul le disque physique montre.
   Rend le nombre de zones, -1 si BitLocker est la et que leur place est inconnue, ou -2 si le disque est illisible : rien ne
   dit alors si BitLocker est la. Un volume qui n'est sur aucun disque, comme une image ou un conteneur VeraCrypt, n'en a pas. */
typedef struct { HANDLE h; ULONGLONG start; } part;
static int raw_read(void *c, uint64_t off, void *b, uint32_t n)
{ part *p = c; LARGE_INTEGER at; DWORD got; at.QuadPart = p->start + off; return !SetFilePointerEx(p->h, at, NULL, FILE_BEGIN) || !ReadFile(p->h, b, n, &got, NULL) || got != n; }
enum { NO_PLACE = -101, NO_DISK = -102 };        /* a cote des erreurs FATX_E... */
static int reserved(PVOLUME v, fatx_zone *z)
{
    BYTE *m = VirtualAlloc(NULL, 3 * 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE), *b = m + 8192; VOLUME_DISK_EXTENTS *x = (VOLUME_DISK_EXTENTS *)m; DWORD got, i, k; WCHAR name[40]; part p, own = { v->Handle, 0 }; int n = 0, unknown = 0;
    if (!m) return -2;
    if (!DeviceIoControl(v->Handle, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, NULL, 0, x, 4096, &got, NULL)) { i = GetLastError(); VirtualFree(m, 0, MEM_RELEASE); return i == ERROR_INVALID_FUNCTION || i == ERROR_NOT_SUPPORTED ? 0 : -2; }
    if (!x->NumberOfDiskExtents || raw_read(&own, 0, m + 4096, 4096)) unknown = 1;
    for (i = 0; i < x->NumberOfDiskExtents; i++) {
        swprintf(name, ARRAYSIZE(name), L"\\\\.\\PhysicalDrive%lu", x->Extents[i].DiskNumber); p.start = x->Extents[i].StartingOffset.QuadPart;
        p.h = CreateFileW(name, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL); if (p.h == INVALID_HANDLE_VALUE) { unknown = 1; continue; }
        if (raw_read(&p, 0, b, 4096)) unknown = 1;
        /* le disque montre le volume tel quel : rien n'est chiffre, quoi qu'un ancien volume ait laisse dans les autres morceaux */
        else if (!unknown && !memcmp(b, m + 4096, 4096)) { CloseHandle(p.h); n = 0; break; }
        else if ((k = fatx_bitlocker_zones(raw_read, &p, v->Size, v->SectorSize, b, z)) != 0) n = x->NumberOfDiskExtents == 1 ? (int)k : -1;
        CloseHandle(p.h);
    }
    VirtualFree(m, 0, MEM_RELEASE); return n ? n : unknown ? -2 : 0;
}

static DWORD wipe(const VOLFMT_REQUEST *r, PVOLUME v, const void *zero, ULONGLONG off, ULONGLONG len, BOOL report)
{
    ULONGLONG done; ULONG n; DWORD e;
    for (done = 0; done < len; done += n) {
        n = len - done < CHUNK ? (ULONG)(len - done) : CHUNK;
        if ((e = VolumeWrite(v, off + done, zero, n)) != 0) return e;
        if (report && r->Progress && !r->Progress(r->Context, (ULONG)((done + n) * 98 / len))) return ERROR_CANCELLED;
    }
    return ERROR_SUCCESS;
}

static DWORD format_volume(const VOLFMT_REQUEST *r, PVOLUME v, BOOL be)
{
    ULONG cluster = r->BlockSize ? r->BlockSize : default_cluster(v->Size); ULONGLONG size; LARGE_INTEGER t; fatx_geom g; fatx_io io; dev d; fatx_vol old; uint32_t serial; PVOID zero; DWORD e; int k, zones; fatx_zone z[FATX_ZONES];
    if (v->SectorSize != 512 && v->SectorSize != 4096) return ERROR_NOT_SUPPORTED;
    if (cluster < v->SectorSize || cluster % v->SectorSize) return ERROR_INVALID_PARAMETER;
    size = v->Size / v->SectorSize * v->SectorSize;
    if (size < 4 * CHUNK) return ERROR_DISK_FULL;
    if (size / v->SectorSize > 0xFFFFFFFFull) return ERROR_NOT_SUPPORTED;   /* le driver compte les secteurs sur 32 bits */
    /* le premier cluster de donnees doit rester sous 2 Gio et leur nombre sous 2^28 : limites du driver */
    if (fatx_geometry(size, v->SectorSize, cluster / v->SectorSize, &g)) return size / cluster >= 0xFFFFFFE0u ? ERROR_NOT_SUPPORTED : ERROR_INVALID_PARAMETER;
    if (g.clusters >= 0x0FFFFFF0u - 2 || g.data_off > 0x7FFFFFFF) return ERROR_NOT_SUPPORTED;
    if ((zones = reserved(v, z)) == -2) { say(T("Le disque sous ce volume est illisible : impossible de savoir si BitLocker y garde des zones. Pas de formatage.\r\n", "The disk under this volume cannot be read: no way to tell whether BitLocker keeps areas there. Not formatted.\r\n")); return ERROR_NOT_SUPPORTED; }
    if (zones < 0) { say(T("Volume BitLocker dont les zones reservees sont illisibles : pas de formatage.\r\n", "BitLocker volume with unreadable reserved areas: not formatted.\r\n")); return ERROR_NOT_SUPPORTED; }
    while (!fatx_zones_fit(&g, z, zones)) {
        /* de plus grands clusters font une table plus courte */
        cluster *= 2;
        if (r->BlockSize || cluster > 65536 || fatx_geometry(size, v->SectorSize, cluster / v->SectorSize, &g)) {
            say(T("BitLocker reserve des zones que la table FATX recouvrirait : choisir des clusters plus grands.\r\n", "BitLocker reserves areas that the FATX table would cover: choose larger clusters.\r\n"));
            return r->BlockSize ? ERROR_INVALID_PARAMETER : size < 1ull << 30 ? ERROR_DISK_FULL : ERROR_NOT_SUPPORTED;
        }
    }
    zero = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, CHUNK);
    if (!zero || !d_open(&d, v, &io)) { if (zero) HeapFree(GetProcessHeap(), 0, zero); return ERROR_NOT_ENOUGH_MEMORY; }
    /* un volume FATX garde son numero de serie : c'est par lui que Windows retrouve la lettre du volume au
       demarrage suivant. Sinon, numero au hasard. */
    QueryPerformanceCounter(&t); serial = t.LowPart * 2654435761u ^ GetTickCount();
    k = fatx_mount(&old, &io, size, v->SectorSize, 1); if (!k) { if (old.serial) serial = old.serial; fatx_unmount(&old); }
    /* sans memoire, personne ne sait si c'est un volume FATX : rien n'est encore ecrit */
    if (k == FATX_ENOMEM) { VirtualFree(d.buf, 0, MEM_RELEASE); HeapFree(GetProcessHeap(), 0, zero); return ERROR_NOT_ENOUGH_MEMORY; }
    d.error = 0;
    /* les anciennes signatures d'abord : un formatage interrompu ne doit pas ressembler a un volume valide */
    e = wipe(r, v, zero, 0, CHUNK, FALSE);
    if (!e) e = wipe(r, v, zero, size - CHUNK, CHUNK, FALSE);
    if (!e) e = VolumeFlush(v);
    if (!e && !(r->Flags & VOLFMT_QUICK)) e = wipe(r, v, zero, 0, size, TRUE);
    if (!e) {
        k = fatx_format_around(&io, size, v->SectorSize, cluster / v->SectorSize, be, serial, z, zones);
        if (k) e = d.error ? d.error : k == FATX_ENOMEM ? ERROR_NOT_ENOUGH_MEMORY : ERROR_WRITE_FAULT;
    }
    VirtualFree(d.buf, 0, MEM_RELEASE); HeapFree(GetProcessHeap(), 0, zero);
    /* ERROR_ACCESS_DENIED signifie "rien n'a ete ecrit" pour VolFormat */
    return e == ERROR_ACCESS_DENIED ? ERROR_WRITE_FAULT : e;
}

DWORD WINAPI FormatVolume(const VOLFMT_REQUEST *r)
{
    VOLUME v; DWORD e; BOOL be;
    if (!r || r->Size < sizeof *r || !r->Volume || !r->FileSystem) return ERROR_INVALID_PARAMETER;
    if (!_wcsicmp(r->FileSystem, L"FATX")) be = FALSE; else if (!_wcsicmp(r->FileSystem, L"XTAF")) be = TRUE; else return ERROR_INVALID_PARAMETER;
    if (r->BlockSize && (r->BlockSize & (r->BlockSize - 1) || r->BlockSize < 4096 || r->BlockSize > 65536)) return ERROR_INVALID_PARAMETER;
    if (r->Label && r->Label[0]) return ERROR_LABEL_TOO_LONG;      /* le format n'a pas de nom de volume */
    if ((e = VolumeAcquire(r, &v)) != 0) return e;
    e = format_volume(r, &v, be);
    VolumeRelease(r, &v);
    if (!e && r->Progress) r->Progress(r->Context, 100);
    return e;
}

/* ---------- affichage pour chkdsk et format ---------- */
static void say(const char *f, ...)
{
    char s[600]; WCHAR w[600]; DWORD n; HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE); va_list a; int l;
    va_start(a, f); l = _vsnprintf(s, sizeof s - 1, f, a); va_end(a); if (l < 0) l = sizeof s - 1; s[l] = 0;
    if (h == NULL || h == INVALID_HANDLE_VALUE) return;
    for (l = 0; s[l]; l++) w[l] = (UCHAR)s[l];
    if (!WriteConsoleW(h, w, l, &n, NULL)) WriteFile(h, s, l, &n, NULL);
}

static void problem(void *c, int code, uint32_t cluster, const char *name)
{
    const char *const severe[] = { "", T("entree invalide", "invalid entry"), T("chaine de clusters rompue", "broken cluster chain"), T("fichier plus long que sa chaine", "file longer than its chain"), T("clusters partages par deux fichiers", "clusters shared by two files"),
        T("nom en double", "duplicate name"), T("valeur invalide dans la table", "invalid value in the table"), T("dossier racine invalide", "invalid root folder"),
        T("passe par une zone que BitLocker garde, ces donnees peuvent etre perdues", "uses an area that BitLocker keeps, that data may be lost") };
    (void)c;
    if (code == FATX_P_LOST || code == FATX_P_LONG_CHAIN) return;       /* comptes dans le resume */
    say(T("  %s : %s (cluster %u)\r\n", "  %s: %s (cluster %u)\r\n"), code > 0 && code < (int)ARRAYSIZE(severe) ? severe[code] : T("probleme", "problem"), name && *name ? name : "-", cluster);
}

/* rend le code d'erreur Win32 : le controle n'a pas eu lieu */
static DWORD refused(int k, DWORD error)
{
    say(T("Controle impossible : %s (%d, erreur %lu).\r\n", "Cannot check the volume: %s (%d, error %lu).\r\n"), k == FATX_EIO ? T("erreur de lecture ou d'ecriture", "read or write error") : k == FATX_EFORMAT ? T("ce n'est pas un volume FATX, ou son en-tete est detruit", "this is not a FATX volume, or its header is destroyed") : T("echec", "failure"), k, error);
    return k == FATX_EFORMAT ? ERROR_UNRECOGNIZED_VOLUME : k == FATX_ENOMEM ? ERROR_NOT_ENOUGH_MEMORY : error ? error : ERROR_READ_FAULT;
}

/* un autre outil a agrandi ou reduit la partition sans toucher au volume : une reparation y detruirait des fichiers */
static DWORD resized(void)
{
    say(T("La partition n'a plus la taille qu'elle avait au formatage : un autre outil l'a agrandie ou reduite sans adapter le volume.\r\n", "The partition no longer has the size it had when it was formatted: another tool has extended or shrunk it without adapting the volume.\r\n"));
    say(T("Rien n'est ecrit ni repare, et le volume reste en lecture seule. Partition agrandie : fatxctl redimensionner X: adapte le volume. Partition reduite : rendez-lui sa taille d'origine, ou copiez les fichiers puis formatez de nouveau.\r\n", "Nothing is written or repaired, and the volume stays read-only. If the partition was extended, fatxctl resize X: adapts the volume. If it was shrunk, give it its original size back, or copy the files and format it again.\r\n"));
    return 0;                                                           /* VOLCHK_FAILED */
}

/* *status : codes de volchk.h. Rend une erreur Win32 si le controle n'a pas pu se faire. force : demonter meme si des fichiers sont ouverts. */
static DWORD check_volume(PCWSTR path, BOOL fix, BOOL force, ULONG *status)
{
    VOLFMT_REQUEST r; VOLUME v; fatx_io io; dev d; fatx_vol f; fatx_report rep, left; DWORD e; int k, zones, kept = 0, moved = 0; fatx_zone z[FATX_ZONES];
    memset(&r, 0, sizeof r); r.Size = sizeof r; r.Volume = path; r.FileSystem = L"FATX"; memset(&rep, 0, sizeof rep); memset(&left, 0, sizeof left); rep.on_problem = problem; r.Flags = force ? VOLFMT_FORCE : 0; *status = VOLCHK_FAILED;
    /* reconnaitre le volume en lecture seule d'abord : un volume qui n'est pas FATX n'est ni verrouille, ni demonte, ni ecrit */
    if ((e = VolumeOpenRead(path, &v)) != 0) { say(T("Volume inaccessible, erreur %lu.\r\n", "Cannot open the volume, error %lu.\r\n"), e); return e; }
    if (!d_open(&d, &v, &io)) k = FATX_ENOMEM;
    else { k = fatx_mount(&f, &io, v.Size / v.SectorSize * v.SectorSize, v.SectorSize, 1); if (!k) { moved = f.moved; fatx_unmount(&f); } VirtualFree(d.buf, 0, MEM_RELEASE); }
    VolumeCloseRead(&v);
    if (k) return refused(k, d.error);
    if (moved) return resized();
    if (fix) {
        if ((e = VolumeAcquire(&r, &v)) != 0) { say(e == ERROR_ACCESS_DENIED ? T("Volume utilise par un autre programme : fermez ses fichiers et relancez.\r\n", "The volume is in use by another program: close its files and try again.\r\n") : T("Volume inaccessible en ecriture, erreur %lu.\r\n", "Cannot open the volume for writing, error %lu.\r\n"), e); return e; }
    } else if ((e = VolumeOpenRead(path, &v)) != 0) { say(T("Volume inaccessible, erreur %lu.\r\n", "Cannot open the volume, error %lu.\r\n"), e); return e; }
    if (!d_open(&d, &v, &io)) k = FATX_ENOMEM;
    else {
        k = fatx_mount(&f, &io, v.Size / v.SectorSize * v.SectorSize, v.SectorSize, !fix);
        if (!k) {
            say(T("Volume %s, serie %08X, clusters de %u octets.\r\n", "Volume %s, serial %08X, clusters of %u bytes.\r\n"), f.big_endian ? "XTAF (Xbox 360)" : "FATX (Xbox)", f.serial, f.g.cluster_size);
            /* volume cree sans tenir compte des zones de BitLocker : les reserver si rien n'y est ; sinon, ne rien ecrire */
            if ((zones = reserved(&v, z)) == -2 && !fix) zones = 0;      /* sans etre administrateur, le disque ne s'ouvre pas : le controle n'ecrit rien */
            if (zones) kept = zones == -2 ? NO_DISK : zones < 0 ? NO_PLACE : fatx_reserve(&f, z, zones, fix);
            k = kept == FATX_EIO || kept == FATX_ECORRUPT ? kept : fatx_check(&f, fix && !kept, &rep);
            if ((moved = f.moved) != 0 && k == FATX_EROFS) k = 0;      /* des fichiers continuent apres la fin de la partition */
            if (!k) say(T("%u fichiers, %u dossiers, %u clusters libres sur %u.\r\n", "%u files, %u folders, %u free clusters of %u.\r\n"), rep.files, rep.dirs, f.free_count, f.g.clusters);
            fatx_unmount(&f);
            /* relire apres une correction : ne dire « corrige » que si c'est vrai */
            if (!k && fix && !kept && !moved && rep.fixed && !(k = fatx_mount(&f, &io, v.Size / v.SectorSize * v.SectorSize, v.SectorSize, 1))) { k = fatx_check(&f, 0, &left); fatx_unmount(&f); }
        }
        /* le volume ne demande plus de reparation a Windows (FSCTL_IS_VOLUME_DIRTY) */
        if (!k && fix && !kept && !moved && !(rep.fixed ? left.severe : rep.severe)) k = fxj_repaired(&io, v.Size / v.SectorSize * v.SectorSize, v.SectorSize);
        VirtualFree(d.buf, 0, MEM_RELEASE);
    }
    if (fix) VolumeRelease(&r, &v); else VolumeCloseRead(&v);
    if (k) return refused(k, d.error);
    if (moved) return resized();
    say(T("%u probleme(s) grave(s), %u sans gravite, %u cluster(s) perdu(s), %u correction(s).\r\n", "%u serious problem(s), %u harmless, %u lost cluster(s), %u repair(s).\r\n"), rep.severe, rep.benign, rep.lost_clusters, rep.fixed);
    if (kept) {
        if (kept == NO_DISK) say(T("Le disque sous ce volume est illisible : impossible de savoir si BitLocker y garde des zones.\r\n", "The disk under this volume cannot be read: no way to tell whether BitLocker keeps areas there.\r\n"));
        else if (kept == NO_PLACE) say(T("BitLocker : places des zones reservees illisibles.\r\n", "BitLocker: the places of its reserved areas cannot be read.\r\n"));
        else say(T("BitLocker garde des zones que ce volume utilise : ce qui y a ete ecrit est perdu, et la reparation ne peut pas le retrouver.\r\n", "BitLocker keeps areas that this volume uses: what was written there is lost, and repair cannot bring it back.\r\n"));
        say(T("Rien n'est ecrit, et le volume reste en lecture seule. Copiez les fichiers, puis formatez de nouveau.\r\n", "Nothing is written, and the volume stays read-only. Copy the files, then format it again.\r\n"));
        return 0;                                                       /* VOLCHK_FAILED */
    }
    if (!rep.severe && !rep.benign) { say(T("Aucun probleme.\r\n", "No problems found.\r\n")); *status = VOLCHK_CLEAN; return 0; }
    if (rep.saved_files || rep.saved_dirs) say(T("Donnees perdues retrouvees : %u fichier(s) et %u dossier(s), dans FOUND.nnn a la racine du volume.\r\n", "Lost data was found: %u file(s) and %u folder(s), in FOUND.nnn in the root folder.\r\n"), rep.saved_files, rep.saved_dirs);
    if (fix && rep.unsaved_clusters) say(T("%u cluster(s) perdu(s) laisse(s) en l'etat : pas assez de place pour les recuperer. Rien n'est efface ; liberez de la place et relancez.\r\n", "%u lost cluster(s) left as they are: not enough room to recover them. Nothing was erased; free some space and run again.\r\n"), rep.unsaved_clusters);
    if (!fix) say(T("Lecture seule : relancez avec la reparation pour corriger.\r\n", "Read only: run again with repair to fix the problems.\r\n"));
    if (fix && rep.fixed) { *status = left.severe ? VOLCHK_FAILED : VOLCHK_FIXED; if (left.severe) say(T("Il reste %u probleme(s) grave(s).\r\n", "%u serious problem(s) left.\r\n"), left.severe); }
    else *status = rep.severe ? VOLCHK_FAILED : VOLCHK_MINOR;
    return 0;
}

/* Controle sans affichage ni ecriture, pour l'optimisation automatique : 0 sain ou sans gravite, 1 problemes graves,
   2 interrompu ou impossible. rest est appelee volume ferme ; elle rend 0 pour arreter. */
DWORD WINAPI FatxQuickCheck(PCWSTR path, FATX_REST rest)
{
    VOLUME v; fatx_io io; dev d; fatx_vol f; fatx_report rep; DWORD rc = 2; int k, moved = 0;
    memset(&rep, 0, sizeof rep);
    if (VolumeOpenRead(path, &v)) return 2;
    if (d_open(&d, &v, &io)) {
        d.rest = rest;
        k = fatx_mount(&f, &io, v.Size / v.SectorSize * v.SectorSize, v.SectorSize, 1);
        if (!k) { if (!f.moved) k = fatx_check(&f, 0, &rep); moved = f.moved; fatx_unmount(&f); }
        rc = d.error || moved ? 2 : k || rep.severe ? 1 : 0;
        VirtualFree(d.buf, 0, MEM_RELEASE);
    }
    if (v.Handle != INVALID_HANDLE_VALUE) VolumeCloseRead(&v);
    return rc;
}

/* ---------- interface interne de Windows ---------- */
typedef struct { PVOID vtable, unknown; PCWSTR string; } DSTRING;       /* WSTRING de ulib.dll */
typedef struct { USHORT a, b; ULONG flags; DSTRING *label; } FORMAT_OPTIONS;
#define FORMAT_QUICK 1u
#define CHKDSK_DISMOUNT 0x100u     /* chkdsk /x */

static BOOL readable(const void *p, SIZE_T n)
{
    MEMORY_BASIC_INFORMATION m;
    if ((ULONG_PTR)p < 0x10000 || !VirtualQuery(p, &m, sizeof m) || m.State != MEM_COMMIT || m.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return FALSE;
    return (SIZE_T)((char *)m.BaseAddress + m.RegionSize - (char *)p) >= n;
}

/* copie un nom de volume NT (\??\X:, \Device\...) sans la barre finale ; FALSE si ce n'en est pas un */
static BOOL volume_name(const DSTRING *s, WCHAR *out, ULONG max)
{
    ULONG n;
    if (!readable(s, sizeof *s)) return FALSE;
    for (n = 0; n < max - 1; n++) { if (!readable(s->string + n, sizeof(WCHAR))) return FALSE; if (!(out[n] = s->string[n])) break; }
    out[n] = 0; if (n > 4 && out[n - 1] == L'\\') out[n - 1] = 0;
    return !wcsncmp(out, L"\\??\\", 4) || !_wcsnicmp(out, L"\\Device\\", 8);
}

/* appelee par l'uraw.dll de VolFormat pour chkdsk, et par fatxctl : voir volchk.h */
BOOL WINAPI ChkdskEx(PVOLCHK_STRING volume, PVOID message, BOOLEAN fix, PVOLCHK_OPTIONS options, PULONG exit_status)
{
    WCHAR name[300]; ULONG status = VOLCHK_FAILED; DWORD e = ERROR_INVALID_PARAMETER;
    (void)message;
    if (!volume_name((const DSTRING *)volume, name, ARRAYSIZE(name))) say(T("ufatx : appel de chkdsk non reconnu par cette version.\r\n", "ufatx: unknown kind of call from chkdsk.\r\n"));
    else e = check_volume(name, fix, readable(options, sizeof *options) && options->Flags & CHKDSK_DISMOUNT, &status);
    if (readable(exit_status, sizeof *exit_status)) *exit_status = status;
    if (e) SetLastError(e);
    return e == 0;
}

BOOL WINAPI FormatEx(const DSTRING *drive, PVOID message, const FORMAT_OPTIONS *o, ULONG cluster)
{
    WCHAR name[300]; VOLFMT_REQUEST r; DWORD e;
    (void)message; (void)cluster;                                       /* sens du dernier parametre non verifie : ignore */
    if (!volume_name(drive, name, ARRAYSIZE(name)) || !readable(o, sizeof *o)) { say(T("ufatx : appel de format non reconnu par cette version.\r\n", "ufatx: unknown kind of call from format.\r\n")); return FALSE; }
    memset(&r, 0, sizeof r); r.Size = sizeof r; r.Volume = name; r.FileSystem = L"FATX"; r.Label = L""; r.Flags = o->flags & FORMAT_QUICK ? VOLFMT_QUICK : 0;
    e = FormatVolume(&r); if (e) say(T("Formatage impossible, erreur %lu.\r\n", "Cannot format, error %lu.\r\n"), e);
    return e == 0;
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD why, LPVOID x) { (void)x; if (why == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(h); return TRUE; }
