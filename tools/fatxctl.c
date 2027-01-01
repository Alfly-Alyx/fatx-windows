/* fatxctl : outils du driver FATX. Administrateur seulement.
   fatxctl attacher image | detacher image | chercher      image FATX/XTAF vue comme un disque
   fatxctl optimiser X:                                    TRIM sur un SSD, defragmentation sur un disque dur
   fatxctl trim X: | defragmenter X:                       l'un ou l'autre, sans tenir compte du type de disque
   fatxctl entretien                                       optimise tous les volumes qui en ont besoin (tache planifiee)
   fatxctl entretien oui | non                             active ou desactive l'optimisation automatique
   fatxctl verifier X: | reparer X:                        controle du volume ; chkdsk ne reconnait pas FATX
   fatxctl alerte [session]                                Windows propose de reparer les volumes abimes (tache planifiee)
   fatxctl redimensionner X: [taille | min | max]          agrandit ou reduit le volume et sa partition (fatxresize.c)
   fatxctl lettre X: Y: | lettre X: aucune                 change ou retire la lettre ; Windows la retient
   fatxctl bitlocker X: [options de manage-bde -on]        active BitLocker sur un volume deja rempli
   Rien n'est intercepte : chkdsk et defrag de Windows restent tels quels. */
#include "fatxctl_int.h"
#include <tlhelp32.h>
#include "../driver/vol/fatxctl.h"
int french(void) { static int f = -1; if (f < 0) f = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_FRENCH; return f; }
#include "../core/fatx.h"

/* ---------- volumes FATX ---------- */

static HANDLE openvol(const wchar_t *a)
{
    wchar_t root[4] = L"X:\\", dev[7] = L"\\\\.\\X:", fs[16]; HANDLE h;
    if (!a[0] || a[1] != L':' || (a[2] && (a[2] != L'\\' || a[3]))) { fwprintf(stderr, T(L"il faut une lettre, par exemple X:\n", L"a drive letter is needed, for example X:\n")); return INVALID_HANDLE_VALUE; }
    root[0] = dev[4] = a[0];
    if (!GetVolumeInformationW(root, NULL, 0, NULL, NULL, NULL, fs, 16) || (wcscmp(fs, L"FATX") && wcscmp(fs, L"XTAF"))) {
        if (resizing(dev)) { fwprintf(stderr, T(L"%c: : changement de taille non termine ; pour le finir : fatxctl redimensionner %c:\n", L"%c: a resize is not finished; to finish it: fatxctl resize %c:\n"), a[0], a[0]); return INVALID_HANDLE_VALUE; }
        fwprintf(stderr, T(L"%c: n'est pas un volume FATX\n", L"%c: is not a FATX volume\n"), a[0]); return INVALID_HANDLE_VALUE; }
    h = CreateFileW(dev, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) fwprintf(stderr, T(L"volume inaccessible, erreur %lu\n", L"cannot open the volume, error %lu\n"), GetLastError());
    return h;
}

/* 1 oui, 0 non, -1 le disque ne repond pas (cas courant en USB) */
static int property(HANDLE v, STORAGE_PROPERTY_ID id)
{
    STORAGE_PROPERTY_QUERY q = { 0 }; DWORD got = 0; union { DEVICE_TRIM_DESCRIPTOR t; DEVICE_SEEK_PENALTY_DESCRIPTOR s; } o; q.PropertyId = id; q.QueryType = PropertyStandardQuery;
    if (!DeviceIoControl(v, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof q, &o, sizeof o, &got, NULL) || got < (id == StorageDeviceTrimProperty ? sizeof o.t : sizeof o.s)) return -1;
    return id == StorageDeviceTrimProperty ? !!o.t.TrimEnabled : !!o.s.IncursSeekPenalty;
}

/* ---------- optimisation : poignees et pauses ---------- */

/* Une poignee ouverte empeche de retirer le disque. En mode automatique, le volume est donc referme apres chaque
   etape, pour un temps au moins egal a celui de l'etape : un retrait passe, et les autres programmes aussi. */
static HANDLE vol = INVALID_HANDLE_VALUE; static wchar_t root[8]; static int automatic, gone;     /* gone : le volume a ete retire */
static ULONGLONG started, activity; static DWORD peers;                                                 /* peers : volumes FATX du meme disque */

static HANDLE rawopen(void)
{
    wchar_t dev[7] = L"\\\\.\\X:"; dev[4] = root[0];
    return CreateFileW(dev, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
}
static int fatx(void)
{
    wchar_t r[4] = L"X:\\", fs[16]; r[0] = root[0];
    return GetVolumeInformationW(r, NULL, 0, NULL, NULL, NULL, fs, 16) && (!wcscmp(fs, L"FATX") || !wcscmp(fs, L"XTAF"));
}
/* lectures et ecritures de fichiers depuis le montage ; les deplacements et les lectures de dossiers n'y comptent pas */
static ULONGLONG usage(void)
{
    static union { FILESYSTEM_STATISTICS s; UCHAR b[262144]; } u; ULONGLONG n = 0; DWORD k, got, o; wchar_t dev[7] = L"\\\\.\\X:"; HANDLE h;
    for (k = 0; k < 26; k++) {
        if (!(peers >> k & 1)) continue;
        dev[4] = (wchar_t)(L'A' + k); h = CreateFileW(dev, FILE_READ_ATTRIBUTES | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL); if (h == INVALID_HANDLE_VALUE) continue;
        if (DeviceIoControl(h, FSCTL_FILESYSTEM_GET_STATISTICS, NULL, 0, &u, sizeof u, &got, NULL) && u.s.SizeOfCompleteStructure >= sizeof u.s + sizeof(FAT_STATISTICS))
            for (o = 0; o + u.s.SizeOfCompleteStructure <= got; o += u.s.SizeOfCompleteStructure) {
                FILESYSTEM_STATISTICS *f = (void *)(u.b + o); FAT_STATISTICS *t = (void *)(f + 1);
                n += (ULONGLONG)f->UserFileReads + f->UserFileWrites + t->NonCachedReads + t->NonCachedWrites;
            }
        CloseHandle(h);
    }
    return n;
}
static DWORD disk(HANDLE v) { STORAGE_DEVICE_NUMBER n; DWORD got; return DeviceIoControl(v, IOCTL_STORAGE_GET_DEVICE_NUMBER, NULL, 0, &n, sizeof n, &got, NULL) ? n.DeviceNumber : (DWORD)-1; }
static void findpeers(wchar_t letter)
{
    wchar_t keep = root[0]; DWORD d, k, all = GetLogicalDrives(); HANDLE h = rawopen(); if (h == INVALID_HANDLE_VALUE) return;
    d = disk(h); CloseHandle(h); peers = 1u << (letter - L'A');
    for (k = 0; k < 26 && d != (DWORD)-1; k++) {
        root[0] = (wchar_t)(L'A' + k); if (!(all >> k & 1) || !fatx() || (h = rawopen()) == INVALID_HANDLE_VALUE) continue;
        if (disk(h) == d) peers |= 1u << k;
        CloseHandle(h);
    }
    root[0] = keep;
}
/* rend 0 si le volume a disparu : tout s'arrete. Si un autre programme se sert du disque, attend qu'il ait fini. */
static int rest(void)
{
    ULONGLONG t; if (!automatic) return 1; if (gone) return 0;
    t = GetTickCount64() - started; if (vol != INVALID_HANDLE_VALUE) CloseHandle(vol); vol = INVALID_HANDLE_VALUE;
    Sleep(t < 100 ? 100 : t > 3000 ? 3000 : (DWORD)t);
    while ((t = usage()) != activity) { activity = t; Sleep(5000); }
    if (!fatx() || (vol = rawopen()) == INVALID_HANDLE_VALUE) { gone = 1; return 0; }
    started = GetTickCount64(); return 1;
}

/* VeraCrypt repond succes a un TRIM qu'il ne transmet pas : 1 si c'est le cas, d'apres son option « Allow TRIM command
   for non-system SSD partition/drive » (bit 0x80). Le volume le dit par son nom, \Device\VeraCryptVolumeX. */
static int trim_ignored(void)
{
    wchar_t d[3] = { root[0], L':', 0 }, name[300]; DWORD v = 0, n = sizeof v; static const wchar_t dev[] = L"\\Device\\VeraCryptVolume";
    if (!QueryDosDeviceW(d, name, 300) || wcsncmp(name, dev, wcslen(dev))) return 0;
    return RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services\\veracrypt", L"VeraCryptConfig", RRF_RT_REG_DWORD, NULL, &v, &n) || !(v & 0x80);
}
static int trim(ULONGLONG *sent)
{
    FATX_TRIM_REQUEST q = { 0 }; FATX_TRIM_RESULT r = { 0 }; DWORD got; int tries = 0;
    for (;;) {
        if (!DeviceIoControl(vol, FSCTL_FATX_TRIM, &q, sizeof q, &r, sizeof r, &got, NULL)) {
            DWORD e = GetLastError();
            if (e == ERROR_NOT_SUPPORTED) wprintf(T(L"TRIM : ce disque ne le connait pas, ou il est desactive dans Windows\n", L"TRIM: not supported by this disk, or turned off in Windows\n")); else fwprintf(stderr, T(L"TRIM : erreur %lu\n", L"TRIM: error %lu\n"), e);
            return 1;
        }
        if (r.LastStatus < 0) { fwprintf(stderr, T(L"TRIM refuse par le disque, statut %08lx\n", L"TRIM refused by the disk, status %08lx\n"), r.LastStatus); return 1; }
        if (!r.Next && (!r.Pending || ++tries > 20)) break;
        if (r.Next) q.FirstCluster = r.Next;
        else { q.FirstCluster = r.Clusters; if (!automatic) Sleep(500); }    /* des fichiers sont en cours d'ecriture : ne plus chercher, seulement envoyer */
        if (!rest()) return 1;
    }
    *sent = r.BytesSent;
    if (trim_ignored()) { wprintf(T(L"TRIM : VeraCrypt ne le transmet pas au disque. Pour une partition ou un disque chiffre, cocher dans VeraCrypt \"Autoriser la commande TRIM sur les disques SSD non systeme\"\n", L"TRIM: VeraCrypt does not pass it on to the disk. For an encrypted partition or disk, turn on \"Allow TRIM command for non-system SSD partition/drive\" in VeraCrypt\n")); return 0; }
    wprintf(T(L"TRIM : %llu Mo rendus au disque depuis le montage%ls\n", L"TRIM: %llu MB given back to the disk since the volume was mounted%ls\n"), r.BytesSent >> 20, r.Pending ? T(L", le reste sera envoye quand le volume sera au repos", L", the rest will be sent when the volume is idle") : L"");
    return 0;
}

/* ---------- defragmentation ---------- */

static UCHAR *map; static ULONG clusters, clustersize;
static ULONG files, broken, fixed, noroom, failed, progress; static ULONGLONG movedclusters, data, scattered; static int count;    /* count : mesurer sans rien deplacer */

static int loadmap(void)
{
    STARTING_LCN_INPUT_BUFFER s = { 0 }; VOLUME_BITMAP_BUFFER head, *b; DWORD got; ULONG size;
    if (!DeviceIoControl(vol, FSCTL_GET_VOLUME_BITMAP, &s, sizeof s, &head, sizeof head, &got, NULL) && GetLastError() != ERROR_MORE_DATA) return 0;
    clusters = (ULONG)head.BitmapSize.QuadPart; size = sizeof head + clusters / 8 + 8; b = malloc(size); if (!b) return 0;
    if (!DeviceIoControl(vol, FSCTL_GET_VOLUME_BITMAP, &s, sizeof s, b, size, &got, NULL)) { free(b); return 0; }
    free(map); map = malloc(clusters / 8 + 1); if (!map) { free(b); return 0; }
    memcpy(map, b->Buffer, (clusters + 7) / 8); free(b); return 1;
}
static int used(ULONG c) { return map[c / 8] >> (c & 7) & 1; }
static void mark(ULONG c, ULONG n, int u) { for (; n; n--, c++) if (u) map[c / 8] |= 1 << (c & 7); else map[c / 8] &= ~(1 << (c & 7)); }
/* la plus petite place libre d'un seul tenant qui suffit ; -1 : aucune */
static ULONG place(ULONG n)
{
    ULONG c, start = 0, run = 0, best = (ULONG)-1, len = (ULONG)-1;
    for (c = 0; c <= clusters; c++) {
        if (c < clusters && !(c & 7) && !run && map[c / 8] == 0xFF) { c += 7; continue; }
        if (c < clusters && !used(c)) { if (!run++) start = c; continue; }
        if (run >= n && run < len) { best = start; len = run; if (run == n) break; }
        run = 0;
    }
    return best;
}
static RETRIEVAL_POINTERS_BUFFER *extents(HANDLE f)
{
    STARTING_VCN_INPUT_BUFFER s = { 0 }; ULONG size = 4096; DWORD got;
    for (;;) {
        RETRIEVAL_POINTERS_BUFFER *b = malloc(size); if (!b) return NULL;
        if (DeviceIoControl(f, FSCTL_GET_RETRIEVAL_POINTERS, &s, sizeof s, b, size, &got, NULL)) return b;
        free(b); if (GetLastError() != ERROR_MORE_DATA || size > 1u << 28) return NULL;
        size *= 4;
    }
}
/* Au-dela de cette taille moyenne, des morceaux ne ralentissent plus la lecture : sans interet en automatique. */
#define LARGE_PIECE (64u << 20)
#define STEP_CLUSTERS (automatic ? (16u << 20) / clustersize : 0xFFFFFFFFu)

static HANDLE openfile(const wchar_t *path)
{ return CreateFileW(path, FILE_READ_ATTRIBUTES | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL); }

static void defragfile(const wchar_t *path, int dir)
{
    HANDLE f; RETRIEVAL_POINTERS_BUFFER *x; MOVE_FILE_DATA m = { 0 }; ULONG i, n, from = dir ? 1 : 0, to, done, step; DWORD got, e; int tries;
    if (gone) return;
    f = openfile(path); if (f == INVALID_HANDLE_VALUE) { e = GetLastError(); if (e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND && e != ERROR_DELETE_PENDING) failed++; return; }    /* efface entre-temps : rien a faire */
    files++; x = extents(f);
    if (x && x->ExtentCount) data += x->Extents[x->ExtentCount - 1].NextVcn.QuadPart;
    /* le premier cluster d'un dossier ne bouge pas : deux morceaux y sont le mieux possible */
    if (!x || x->ExtentCount <= (dir ? 2u : 1u)) { free(x); CloseHandle(f); return; }
    n = (ULONG)x->Extents[x->ExtentCount - 1].NextVcn.QuadPart - from;
    if (automatic && (ULONGLONG)n * clustersize / x->ExtentCount >= LARGE_PIECE) { free(x); CloseHandle(f); return; }
    broken++; scattered += n;
    if (count) { free(x); CloseHandle(f); return; }
    for (tries = 0; tries < 2; tries++) {
        to = place(n); if (to == (ULONG)-1) { noroom++; break; }
        for (done = 0, e = 0; done < n; done += step) {
            step = n - done < STEP_CLUSTERS ? n - done : STEP_CLUSTERS;
            m.FileHandle = f; m.StartingVcn.QuadPart = from + done; m.StartingLcn.QuadPart = to + done; m.ClusterCount = step;
            if (!DeviceIoControl(vol, FSCTL_MOVE_FILE, &m, sizeof m, NULL, 0, &got, NULL)) { e = GetLastError(); break; }
            movedclusters += step;
            if (automatic) { CloseHandle(f); f = INVALID_HANDLE_VALUE; if (!rest() || (done + step < n && (f = openfile(path)) == INVALID_HANDLE_VALUE)) { if (!gone && !fatx()) gone = 1; goto end; } }
        }
        if (!e) {
            LONGLONG v = x->StartingVcn.QuadPart;
            for (i = 0; i < x->ExtentCount; i++) { LONGLONG z = x->Extents[i].NextVcn.QuadPart, skip = v < from ? from - v : 0; if (z - v > skip) mark((ULONG)(x->Extents[i].Lcn.QuadPart + skip), (ULONG)(z - v - skip), 0); v = z; }
            mark(to, n, 1); fixed++; progress++; break;
        }
        /* la place a ete prise entre-temps : relire la carte et recommencer une fois ; en automatique, laisser */
        if (tries || automatic || !loadmap()) { failed++; if (!automatic) fwprintf(stderr, T(L"  erreur %lu : %ls\n", L"  error %lu: %ls\n"), e, path); if (automatic && !loadmap()) gone = 1; break; }
    }
end:
    free(x); if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
}
/* Ne suit jamais un lien : il est traite comme le fichier qu'il est. Le dossier est lu entierement puis referme avant
   d'en traiter le contenu : un dossier ouvert empeche aussi le retrait du disque. */
typedef struct item { struct item *next; int dir; wchar_t name[1]; } item;
static void walk(wchar_t *path, size_t n)
{
    WIN32_FIND_DATAW d; HANDLE h; size_t l; item *first = NULL, **last = &first, *i;
    if (n + 260 > 32000 || gone) return;
    wcscpy(path + n, L"*"); h = FindFirstFileExW(path, FindExInfoBasic, &d, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!wcscmp(d.cFileName, L".") || !wcscmp(d.cFileName, L"..") || !_wcsnicmp(d.cFileName, L"FVE2.{", 6)) continue;      /* fichiers de BitLocker : ils ne s'ouvrent ni ne bougent */
        l = wcslen(d.cFileName); i = malloc(sizeof *i + l * sizeof(wchar_t)); if (!i) break;
        i->next = NULL; i->dir = d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY && !(d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT); wcscpy(i->name, d.cFileName); *last = i; last = &i->next;
    } while (FindNextFileW(h, &d));
    FindClose(h);
    for (; first; first = i) {
        i = first->next; l = wcslen(first->name); wcscpy(path + n, first->name); defragfile(path, first->dir);
        if (first->dir) { path[n + l] = L'\\'; walk(path, n + l + 1); }
        free(first); if (automatic && GetTickCount64() - started > 500) rest();
    }
}
static void pass(void)
{
    static wchar_t path[32768]; files = broken = noroom = failed = progress = 0; data = scattered = 0;
    swprintf(path, 16, L"\\\\?\\%c:\\", root[0]); walk(path, wcslen(path));
}
static int defrag(void)
{
    int k; ULONG total = 0, a, b, c, e;
    movedclusters = 0;
    if (!GetDiskFreeSpaceW(root, &a, &b, &c, &e) || !loadmap()) { fwprintf(stderr, T(L"carte du volume illisible, erreur %lu\n", L"cannot read the volume bitmap, error %lu\n"), GetLastError()); return 1; }
    clustersize = a * b;
    /* un fichier range libere de la place pour un autre : recommencer tant que cela avance */
    for (k = 0; k < 5 && !gone; k++) {
        pass(); total += progress;
        wprintf(T(L"passe %d : %lu fichiers et dossiers, %lu en morceaux, %lu regroupes, %lu sans place d'un seul tenant, %lu impossibles\n", L"pass %d: %lu files and folders, %lu fragmented, %lu defragmented, %lu without a large enough free space, %lu impossible\n"), k + 1, files, broken, progress, noroom, failed);
        if (!progress || !noroom) break;
    }
    fixed = total;
    wprintf(T(L"defragmentation : %lu fichiers regroupes, %llu clusters deplaces\n", L"defragmentation: %lu files defragmented, %llu clusters moved\n"), total, movedclusters);
    return failed != 0 || gone;
}

static HMODULE ufatx(void);
/* 1 SSD, 0 disque dur, -1 le disque ne le dit pas */
static int ssd(void)
{
    int seek = property(vol, StorageDeviceSeekPenaltyProperty), trims = property(vol, StorageDeviceTrimProperty);
    wchar_t t[8]; if (GetEnvironmentVariableW(L"FATX_ESSAI", t, 8) && !wcscmp(t, L"hdd")) return 0;      /* essais : aucun disque virtuel ne se dit disque dur */
    return seek == 1 ? 0 : seek == 0 || trims == 1 ? 1 : -1;      /* des disques durs a pistes superposees acceptent TRIM : ils restent des disques durs */
}
/* Une seule optimisation a la fois par disque, commande ou automatique, quel que soit le systeme de fichiers : regle
   commune aux drivers et a VolFormat, le nom porte le numero du disque physique. Quand Windows n'en donne pas (image,
   volume chiffre), un seul nom sert pour tous ces volumes. Un volume FATX tient toujours sur un seul disque. Rend NULL
   si le disque est occupe. Se rend avec unclaim, ou avec le programme. */
static int place_on_disk(HANDLE v, DWORD *number)
{
    VOLUME_DISK_EXTENTS x; DWORD got;
    if (!DeviceIoControl(v, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, NULL, 0, &x, sizeof x, &got, NULL) || x.NumberOfDiskExtents != 1) return 0;
    *number = x.Extents[0].DiskNumber; return 1;
}
HANDLE claim(HANDLE v, int wait)
{
    wchar_t name[60]; HANDLE h; DWORD number, w;
    if (place_on_disk(v, &number)) swprintf(name, 60, L"Global\\VolFormatOptimize-Disk%lu", number);
    else wcscpy(name, L"Global\\VolFormatOptimize-NoDisk");
    if (!(h = CreateMutexW(NULL, FALSE, name))) return NULL;    /* acces refuse : tenu par la tache planifiee, qui a un autre compte */
    w = WaitForSingleObject(h, wait ? INFINITE : 0); if (w == WAIT_OBJECT_0 || w == WAIT_ABANDONED) return h;
    CloseHandle(h); return NULL;
}
void unclaim(HANDLE h) { ReleaseMutex(h); CloseHandle(h); }
static int optimise(const wchar_t *what, const wchar_t *letter)
{
    int rc, kind; ULONGLONG sent; HANDLE lock;
    if ((vol = openvol(letter)) == INVALID_HANDLE_VALUE) return 1;
    if (!(lock = claim(vol, 0))) { fwprintf(stderr, T(L"une optimisation est deja en cours sur ce disque\n", L"an optimization is already running on this disk\n")); CloseHandle(vol); return BUSY; }
    swprintf(root, 8, L"%c:\\", letter[0]); kind = ssd();
    if (!wcscmp(what, L"trim")) rc = trim(&sent);
    else if (!wcscmp(what, L"defragmenter")) rc = defrag();
    else if (kind == 1) { wprintf(T(L"SSD : TRIM, pas de defragmentation\n", L"SSD: TRIM, no defragmentation\n")); rc = trim(&sent); }
    else if (kind == 0) { wprintf(T(L"disque dur : defragmentation\n", L"hard disk: defragmentation\n")); rc = defrag(); }
    else { wprintf(T(L"le disque ne dit pas s'il est un SSD ou un disque dur : utiliser fatxctl trim ou fatxctl defragmenter\n", L"the disk does not tell whether it is an SSD or a hard disk: use fatxctl trim or fatxctl defrag\n")); rc = 3; }
    CloseHandle(vol); unclaim(lock); return rc;
}

/* mesure sans rien ecrire ni deplacer : pas besoin du verrou d'optimisation */
static int analyse(const wchar_t *letter)
{
    ULONG a, b, c, e; int kind; HANDLE v = openvol(letter); if (v == INVALID_HANDLE_VALUE) return 1;
    vol = v; kind = ssd(); CloseHandle(vol); vol = INVALID_HANDLE_VALUE;
    swprintf(root, 8, L"%c:\\", letter[0]);
    if (!GetDiskFreeSpaceW(root, &a, &b, &c, &e)) { fwprintf(stderr, T(L"volume inaccessible, erreur %lu\n", L"cannot open the volume, error %lu\n"), GetLastError()); return 1; }
    clustersize = a * b; count = 1; pass(); count = 0;
    wprintf(kind == 1 ? T(L"SSD : l'optimisation envoie un TRIM\n", L"SSD: optimizing sends a TRIM\n") : kind == 0 ? T(L"disque dur : l'optimisation defragmente\n", L"hard disk: optimizing defragments\n") : T(L"type de disque inconnu\n", L"unknown type of disk\n"));
    wprintf(T(L"%lu fichiers et dossiers, %lu en morceaux, soit %lu %% des donnees\n", L"%lu files and folders, %lu fragmented, %lu %% of the data\n"), files, broken, data ? (ULONG)(scattered * 100 / data) : 0);
    if (failed) wprintf(T(L"%lu fichiers en cours d'utilisation, non mesures\n", L"%lu files in use, not measured\n"), failed);
    return gone != 0;
}

/* ---------- optimisation automatique ---------- */

/* Lancee par la tache planifiee « FATX for Windows\Optimize », copiee sur ScheduledDefrag, celle de Windows pour NTFS :
   maintenance automatique, chaque semaine, PC inactif et sur secteur. Un disque dur est defragmente s'il en a besoin,
   un SSD recoit un TRIM complet une fois par mois. Windows arrete ce programme quand l'utilisateur revient et le
   relance plus tard ; c'est sans danger, car chaque deplacement est complet ou n'a pas eu lieu.
   Difference voulue : pas de defragmentation mensuelle des SSD. Rien si le type du disque est inconnu : Windows non plus
   (« Unknown: No operation », documentation d'Optimize-Volume). */
#define SETTINGS L"SYSTEM\\CurrentControlSet\\Services\\fatxfsd\\Parameters"
#define HISTORY L"SOFTWARE\\FATX for Windows\\Optimize"
#define MONTH (27ull * 24 * 3600 * 10000000)    /* un peu moins de quatre semaines : l'heure d'inactivite varie */
#define THRESHOLD 10            /* pour cent des donnees dans des fichiers en petits morceaux ; en dessous, ne rien deplacer */

void report(WORD type, const wchar_t *f, ...)
{
    wchar_t t[600]; const wchar_t *p = t; HANDLE h; va_list a;
    va_start(a, f); _vsnwprintf(t, 599, f, a); va_end(a); t[599] = 0; wprintf(L"%ls\n", t);
    if ((h = RegisterEventSourceW(NULL, L"FATX for Windows")) != NULL) { ReportEventW(h, type, 0, 100, NULL, 1, 0, &p, NULL); DeregisterEventSource(h); }
}
/* SSD seulement. Le volume est reconnu par son numero de serie et sa taille ; done = 1 : noter, 0 : rend 1 s'il est a traiter */
static int due(int done)
{
    wchar_t name[40]; DWORD serial = 0, n = sizeof(ULONGLONG); ULARGE_INTEGER size = { 0 }, now, last; FILETIME t;
    GetVolumeInformationW(root, NULL, 0, &serial, NULL, NULL, NULL, 0); GetDiskFreeSpaceExW(root, NULL, &size, NULL); swprintf(name, 40, L"%08lX-%llu", serial, size.QuadPart);
    GetSystemTimeAsFileTime(&t); now.LowPart = t.dwLowDateTime; now.HighPart = t.dwHighDateTime;
    if (done) { RegSetKeyValueW(HKEY_LOCAL_MACHINE, HISTORY, name, REG_QWORD, &now, sizeof now); return 0; }
    return RegGetValueW(HKEY_LOCAL_MACHINE, HISTORY, name, RRF_RT_REG_QWORD, NULL, &last, &n) || last.QuadPart > now.QuadPart || now.QuadPart - last.QuadPart >= MONTH;
}
static void maintain(wchar_t letter)
{
    wchar_t l[3] = { letter, L':', 0 }, path[7] = L"\\??\\X:"; DWORD flags = 0, state; int kind, rc; HMODULE m; DWORD (WINAPI *check)(PCWSTR, int (*)(void)); ULONGLONG sent = 0; ULONG percent;
    swprintf(root, 8, L"%c:\\", letter); gone = 0; movedclusters = 0;
    if (!fatx()) return;
    if (GetDriveTypeW(root) == DRIVE_REMOVABLE) { wprintf(T(L"%ls : support amovible, pas d'optimisation automatique\n", L"%ls removable medium, no automatic optimization\n"), l); return; }   /* « Removable FAT: No operation », meme documentation */
    if ((vol = rawopen()) == INVALID_HANDLE_VALUE) return;
    /* trouve par sa seule place sur le disque, et personne n'y a encore ecrit : le disque peut avoir ete donne a un autre
       systeme, par exemple chiffre en entier. Un TRIM ou une defragmentation y detruirait des donnees sans demande. */
    { ULONG untouched = 0; DWORD got; if (!DeviceIoControl(vol, FSCTL_FATX_UNTOUCHED, NULL, 0, &untouched, sizeof untouched, &got, NULL)) { CloseHandle(vol); vol = INVALID_HANDLE_VALUE; return; }     /* sans reponse : rien, la prochaine fois */
      if (untouched) {
        wprintf(T(L"%ls : rien n'a ete ecrit depuis le branchement, pas d'optimisation automatique\n", L"%ls nothing was written since it was plugged in, no automatic optimization\n"), l); CloseHandle(vol); vol = INVALID_HANDLE_VALUE; return; } }
    /* Volume dont personne ne dit la place : image, ou volume chiffre deverrouille. Windows n'optimise pas de lui-meme un volume
       NTFS au meme endroit. VeraCrypt ne donne la place que si l'utilisateur y autorise la defragmentation : un volume cache
       peut se trouver dans l'espace libre, et un deplacement ou un TRIM le detruirait. */
    { DWORD number; if (!place_on_disk(vol, &number)) {
        wprintf(T(L"%ls : image ou volume chiffre, pas d'optimisation automatique ; fatxctl defragmenter %ls ou fatxctl trim %ls\n", L"%ls image or encrypted volume, no automatic optimization; use fatxctl defrag %ls or fatxctl trim %ls\n"), l, l, l); CloseHandle(vol); vol = INVALID_HANDLE_VALUE; return; } }
    started = GetTickCount64(); kind = ssd(); if (kind == 1 && property(vol, StorageDeviceTrimProperty) != 1) kind = 2; CloseHandle(vol); vol = INVALID_HANDLE_VALUE;
    if (kind == 2 || (kind == 1 && trim_ignored())) return;      /* SSD sans TRIM : rien a faire, comme Windows */
    if (kind < 0) { report(EVENTLOG_INFORMATION_TYPE, T(L"%ls : pas d'optimisation, le disque ne dit pas s'il est un SSD ou un disque dur", L"%ls not optimized, the disk does not tell whether it is an SSD or a hard disk"), l); return; }
    if (kind == 1 && !due(0)) return;
    if (!GetVolumeInformationW(root, NULL, 0, NULL, NULL, &flags, NULL, 0) || flags & FILE_READ_ONLY_VOLUME) return;
    findpeers(letter); activity = usage(); if (!rest()) goto out;
    CloseHandle(vol); vol = INVALID_HANDLE_VALUE;
    /* sur un volume abime, un cluster marque libre peut contenir des donnees encore recuperables */
    path[4] = letter; m = ufatx(); check = m ? (PVOID)GetProcAddress(m, "FatxQuickCheck") : NULL; if (!check) return;
    started = GetTickCount64(); state = check(path, rest); if (vol != INVALID_HANDLE_VALUE) CloseHandle(vol);
    vol = INVALID_HANDLE_VALUE; if (state == 2) goto out;
    if (state) {
        /* le systeme de fichiers le note, et Windows peut proposer la reparation */
        HANDLE h = openvol(l);
        if (h != INVALID_HANDLE_VALUE) { DWORD got; DeviceIoControl(h, FSCTL_MARK_VOLUME_DIRTY, NULL, 0, NULL, 0, &got, NULL); CloseHandle(h); }
        report(EVENTLOG_WARNING_TYPE, T(L"%ls : pas d'optimisation, le volume a des problemes graves ; fatxctl reparer %ls", L"%ls not optimized, the volume has serious problems; run fatxctl repair %ls"), l, l); return; }
    activity = usage(); if (!rest()) goto out;
    if (kind == 1) { rc = trim(&sent); if (!rc) due(1); if (!rc) report(EVENTLOG_INFORMATION_TYPE, T(L"%ls : TRIM complet, %llu Mo rendus au disque depuis le montage", L"%ls full TRIM, %llu MB given back to the disk since the volume was mounted"), l, sent >> 20); }
    else {
        ULONG a, b, c, e; clustersize = GetDiskFreeSpaceW(root, &a, &b, &c, &e) ? a * b : 0; if (!clustersize) goto out;
        count = 1; pass(); count = 0; percent = data ? (ULONG)(scattered * 100 / data) : 0;
        if (gone) goto out;
        if (percent < THRESHOLD) { report(EVENTLOG_INFORMATION_TYPE, T(L"%ls : %lu %% des donnees en petits morceaux, defragmentation inutile", L"%ls %lu %% of the data is in small fragments, no defragmentation needed"), l, percent); goto out; }
        report(EVENTLOG_INFORMATION_TYPE, T(L"%ls : %lu %% des donnees en petits morceaux, defragmentation", L"%ls %lu %% of the data is in small fragments, defragmenting"), l, percent);
        rc = defrag(); if (!gone) report(EVENTLOG_INFORMATION_TYPE, T(L"%ls : defragmentation, %lu fichiers regroupes, %llu Mo deplaces", L"%ls defragmentation, %lu files defragmented, %llu MB moved"), l, fixed, movedclusters * clustersize >> 20);
    }
out:
    if (gone) report(EVENTLOG_INFORMATION_TYPE, T(L"%ls : optimisation interrompue, le volume a ete retire", L"%ls optimization interrupted, the volume was removed"), l);
    if (vol != INVALID_HANDLE_VALUE) CloseHandle(vol);
    vol = INVALID_HANDLE_VALUE;
}
static int upkeep(const wchar_t *what)
{
    DWORD v = 1, n = sizeof v, k, drives; LSTATUS e; HANDLE h, lock;
    if (what) {
        if (!wcscmp(what, L"oui") || !wcscmp(what, L"yes")) v = 1; else if (!wcscmp(what, L"non") || !wcscmp(what, L"no")) v = 0; else { fwprintf(stderr, T(L"usage : fatxctl entretien [oui | non]\n", L"usage: fatxctl maintain [yes | no]\n")); return 2; }
        e = RegSetKeyValueW(HKEY_LOCAL_MACHINE, SETTINGS, L"AutoOptimize", REG_DWORD, &v, sizeof v);
        if (e) { fwprintf(stderr, T(L"echec, erreur %ld\n", L"failed, error %ld\n"), e); return 1; }
        wprintf(v ? T(L"optimisation automatique activee\n", L"automatic optimization is on\n") : T(L"optimisation automatique desactivee\n", L"automatic optimization is off\n")); return 0;
    }
    if (!RegGetValueW(HKEY_LOCAL_MACHINE, SETTINGS, L"AutoOptimize", RRF_RT_REG_DWORD, NULL, &v, &n) && !v) { wprintf(T(L"optimisation automatique desactivee\n", L"automatic optimization is off\n")); return 0; }
    if (!CreateMutexW(NULL, FALSE, L"Global\\FATX-Optimisation") || GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    automatic = 1; drives = GetLogicalDrives();
    for (k = 0; k < 26; k++) {
        swprintf(root, 8, L"%c:\\", (wchar_t)(L'A' + k)); if (!(drives >> k & 1) || !fatx() || (h = rawopen()) == INVALID_HANDLE_VALUE) continue;
        lock = claim(h, 0); CloseHandle(h); if (!lock) { wprintf(T(L"%c: : une optimisation est deja en cours sur ce disque\n", L"%c: an optimization is already running on this disk\n"), root[0]); continue; }
        maintain((wchar_t)(L'A' + k)); unclaim(lock);
    }
    return 0;
}

/* ---------- verification ---------- */

static HMODULE ufatx(void)
{
    HMODULE m = LoadLibraryExW(L"ufatx.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_APPLICATION_DIR);
    if (!m) fwprintf(stderr, T(L"ufatx.dll introuvable, erreur %lu\n", L"cannot load ufatx.dll, error %lu\n"), GetLastError());
    return m;
}

/* par la fonction ChkdskEx de ufatx.dll, celle qu'un module commun pour chkdsk pourrait aussi appeler */
static DWORD verify(const wchar_t *letter, BOOLEAN fix)
{
    struct { PVOID vtable, unknown; PCWSTR string; } name = { 0 }; wchar_t path[7] = L"\\??\\X:"; ULONG status = 3; HMODULE m;
    BOOL (WINAPI *f)(const void *, PVOID, BOOLEAN, PVOID, ULONG *); HANDLE v = openvol(letter); if (v == INVALID_HANDLE_VALUE) return 3;
    CloseHandle(v); path[4] = letter[0]; name.string = path;
    m = ufatx(); if (!m || !(f = (PVOID)GetProcAddress(m, "ChkdskEx"))) return 3;
    f(&name, NULL, fix, NULL, &status); return status;
}

/* ---------- alerte ---------- */

/* Windows ne regarde pas un disque abime deja branche a l'ouverture de session. Il le fait si le driver le demande, quand
   l'Explorateur est la : 15 s apres son demarrage. Un explorateur d'une autre session, plus ancienne, ne compte que si aucun
   autre n'arrive en deux minutes. */
static int explorer(ULONGLONG start)
{
    ULONGLONG last = 0, t; FILETIME c, x, k, u; HANDLE s, p; PROCESSENTRY32W e; e.dwSize = sizeof e;
    s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0); if (s == INVALID_HANDLE_VALUE) return 0;
    if (Process32FirstW(s, &e)) do {
        if (_wcsicmp(e.szExeFile, L"explorer.exe") || !(p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, e.th32ProcessID))) continue;
        if (GetProcessTimes(p, &c, &x, &k, &u) && (t = (ULONGLONG)c.dwHighDateTime << 32 | c.dwLowDateTime) > last) last = t;
        CloseHandle(p);
    } while (Process32NextW(s, &e));
    CloseHandle(s); GetSystemTimeAsFileTime(&c); t = (ULONGLONG)c.dwHighDateTime << 32 | c.dwLowDateTime;
    return last && t >= last + 150000000ULL && (last + 600000000ULL >= start || t >= start + 1200000000ULL);
}
static int alert(const wchar_t *when)
{
    FILETIME f; ULONGLONG start, disks = 0; DWORD k, drives, got; ULONG sent; HANDLE h; int i;
    if (when) {
        if (wcscmp(when, L"session") && wcscmp(when, L"logon")) { fwprintf(stderr, T(L"usage : fatxctl alerte [session]\n", L"usage: fatxctl alert [logon]\n")); return 2; }
        GetSystemTimeAsFileTime(&f); start = (ULONGLONG)f.dwHighDateTime << 32 | f.dwLowDateTime;
        for (i = 0; !explorer(start); i++) { if (i == 180) return 0; Sleep(1000); }
    }
    SetErrorMode(SEM_FAILCRITICALERRORS); drives = GetLogicalDrives();
    for (k = 0; k < 26; k++) {
        wchar_t l[3] = { (wchar_t)(L'A' + k), L':', 0 }, name[64] = L""; VOLUME_DISK_EXTENTS e; UINT type;
        swprintf(root, 8, L"%ls\\", l); if (!(drives >> k & 1) || ((type = GetDriveTypeW(root)) != DRIVE_FIXED && type != DRIVE_REMOVABLE) || !fatx() || (h = rawopen()) == INVALID_HANDLE_VALUE) continue;
        /* la demande vaut pour tous les volumes de fatxvol.sys d'un meme disque : une seule suffit */
        QueryDosDeviceW(l, name, 64); if (wcsncmp(name, L"\\Device\\FatxVolume", 18) || !DeviceIoControl(h, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, NULL, 0, &e, sizeof e, &got, NULL) || e.Extents[0].DiskNumber > 63) e.Extents[0].DiskNumber = 64;
        sent = 0;
        if ((e.Extents[0].DiskNumber == 64 || !(disks >> e.Extents[0].DiskNumber & 1)) && DeviceIoControl(h, FSCTL_FATX_ALERT, NULL, 0, &sent, sizeof sent, &got, NULL) && sent) {
            if (e.Extents[0].DiskNumber < 64) disks |= 1ULL << e.Extents[0].DiskNumber;
            wprintf(T(L"%ls : volume abime, reparation demandee a Windows\n", L"%ls damaged volume, Windows was asked to repair it\n"), l);
        }
        CloseHandle(h);
    }
    return 0;
}

/* ---------- lettre ---------- */

/* pour les disques de console, que la Gestion des disques de Windows ne sait pas modifier */
static int letter(const wchar_t *from, const wchar_t *to)
{
    wchar_t a[4] = L"X:\\", b[4] = L"Y:\\", name[64]; int none = !wcscmp(to, L"aucune") || !wcscmp(to, L"none"); DWORD e; HANDLE v = openvol(from);
    if (v == INVALID_HANDLE_VALUE) return 1;
    CloseHandle(v); a[0] = from[0]; b[0] = to[0];
    if (!none && (!((to[0] | 32) >= L'a' && (to[0] | 32) <= L'z') || to[1] != L':' || to[2])) { fwprintf(stderr, T(L"il faut une lettre, par exemple Y:, ou aucune\n", L"a drive letter is needed, for example Y:, or none\n")); return 2; }
    if (!none && GetLogicalDrives() >> ((to[0] | 32) - L'a') & 1) { fwprintf(stderr, T(L"%c: est deja prise\n", L"%c: is already in use\n"), to[0]); return 1; }
    if (!GetVolumeNameForVolumeMountPointW(a, name, 64) || !DeleteVolumeMountPointW(a)) { fwprintf(stderr, T(L"echec, erreur %lu\n", L"failed, error %lu\n"), GetLastError()); return 1; }
    if (!none && !SetVolumeMountPointW(b, name)) { e = GetLastError(); SetVolumeMountPointW(a, name); fwprintf(stderr, T(L"echec, erreur %lu ; ancienne lettre remise\n", L"failed, error %lu; the old letter was restored\n"), e); return 1; }
    if (none) wprintf(T(L"%c: retiree ; pour la remettre : mountvol %c: %ls\n", L"%c: removed; to restore it: mountvol %c: %ls\n"), a[0], a[0], name); else wprintf(T(L"%c: devient %c:\n", L"%c: is now %c:\n"), a[0], b[0]);
    return 0;
}

/* ---------- BitLocker ---------- */

/* Windows refuse d'activer BitLocker sur FATX. Le premier secteur imite donc NTFS pendant que manage-bde demarre le chiffrement,
   puis l'original revient. Si l'ordinateur s'arrete entre les deux, le driver remet l'original au montage. */
static int mread(void *h, uint64_t o, void *b, size_t n) { DWORD r; LARGE_INTEGER p; p.QuadPart = (LONGLONG)o; return SetFilePointerEx(h, p, NULL, FILE_BEGIN) && ReadFile(h, b, (DWORD)n, &r, NULL) && r == n ? 0 : -1; }
static int mwrite(void *h, uint64_t o, const void *b, size_t n) { DWORD r; LARGE_INTEGER p; p.QuadPart = (LONGLONG)o; return SetFilePointerEx(h, p, NULL, FILE_BEGIN) && WriteFile(h, b, (DWORD)n, &r, NULL) && r == n ? 0 : -1; }
static int mflush(void *h) { return FlushFileBuffers(h) ? 0 : -1; }
static void *malloc4k(void *h, size_t n) { (void)h; return VirtualAlloc(NULL, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); }
static void mfree(void *h, void *b) { (void)h; VirtualFree(b, 0, MEM_RELEASE); }
static int mask(int on, ULONGLONG size, DWORD sector)
{
    fatx_io io = { 0 }; HANDLE h = rawopen(); int e;
    if (h == INVALID_HANDLE_VALUE) return FATX_EIO;
    io.ctx = h; io.read = mread; io.write = mwrite; io.flush = mflush; io.alloc = malloc4k; io.release = mfree;
    e = on ? fatx_mask(&io, size, sector) : fatx_unmask(&io, sector); CloseHandle(h); return e;
}
static BOOL WINAPI keepgoing(DWORD what) { return what == CTRL_C_EVENT || what == CTRL_BREAK_EVENT; }        /* manage-bde s'arrete, pas nous */
static int bitlocker(const wchar_t *letter, int n, wchar_t **options)
{
    static wchar_t line[4096], exe[MAX_PATH + 20]; wchar_t dev[3] = L"X:", name[64] = L""; HANDLE h = openvol(letter), lock; DISK_GEOMETRY g; GET_LENGTH_INFORMATION size; DWORD got, flags = 0, code; int e, i;
    STARTUPINFOW si = { 0 }; PROCESS_INFORMATION pi;
    if (h == INVALID_HANDLE_VALUE) return 1;
    swprintf(root, 8, L"%c:\\", letter[0]); dev[0] = letter[0];
    /* une question sans reponse n'est pas un non : rien n'est ecrit */
    if (!QueryDosDeviceW(dev, name, 64) || !GetVolumeInformationW(root, NULL, 0, NULL, NULL, &flags, NULL, 0)) { e = (int)GetLastError(); CloseHandle(h); fwprintf(stderr, T(L"volume inaccessible, erreur %d, rien n'est change\n", L"cannot open the volume, error %d, nothing was changed\n"), e); return 1; }
    if (!wcsncmp(name, L"\\Device\\FatxVolume", 18)) { CloseHandle(h); fwprintf(stderr, T(L"%c: est un disque de console ou une image : BitLocker demande une partition ordinaire\n", L"%c: is a console disk or an image: BitLocker needs an ordinary partition\n"), letter[0]); return 1; }
    if (flags & FILE_READ_ONLY_VOLUME) { CloseHandle(h); fwprintf(stderr, T(L"%c: est en lecture seule\n", L"%c: is read-only\n"), letter[0]); return 1; }
    if (!DeviceIoControl(h, IOCTL_DISK_GET_DRIVE_GEOMETRY, NULL, 0, &g, sizeof g, &got, NULL) || !DeviceIoControl(h, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &size, sizeof size, &got, NULL) || (g.BytesPerSector != 512 && g.BytesPerSector != 4096)) { CloseHandle(h); fwprintf(stderr, T(L"volume inaccessible, erreur %lu\n", L"cannot open the volume, error %lu\n"), GetLastError()); return 1; }
    lock = claim(h, 0); CloseHandle(h); if (!lock) { fwprintf(stderr, T(L"une optimisation est en cours sur ce disque\n", L"an optimization is running on this disk\n")); return 4; }
    code = verify(letter, FALSE); if (code && code != 2) { unclaim(lock); fwprintf(stderr, T(L"volume abime, BitLocker n'est pas active ; d'abord : fatxctl reparer %c:\n", L"damaged volume, BitLocker is not turned on; first run: fatxctl repair %c:\n"), letter[0]); return 1; }
    GetSystemDirectoryW(exe, MAX_PATH); wcscat(exe, L"\\manage-bde.exe");
    if (GetFileAttributesW(exe) == INVALID_FILE_ATTRIBUTES) { unclaim(lock); fwprintf(stderr, T(L"BitLocker n'est pas installe\n", L"BitLocker is not installed\n")); return 1; }
    swprintf(line, 4096, L"manage-bde -on %c:", letter[0]); if (!n) wcscat(line, L" -pw -rp");
    for (i = 0; i < n; i++) { if (wcslen(line) + wcslen(options[i]) > 4000) { unclaim(lock); return 2; } wcscat(line, wcschr(options[i], L' ') ? L" \"" : L" "); wcscat(line, options[i]); if (wcschr(options[i], L' ')) wcscat(line, L"\""); }
    fflush(stdout); SetConsoleCtrlHandler(keepgoing, TRUE);
    e = mask(1, (ULONGLONG)size.Length.QuadPart, g.BytesPerSector);
    if (e) {
        for (i = 0; (code = (DWORD)mask(0, 0, g.BytesPerSector)) > 1 && i < 20; i++) Sleep(250);
        unclaim(lock); if (code > 1) fwprintf(stderr, T(L"volume pas relu : s'il le faut, le driver remettra le premier secteur au prochain branchement\n", L"the volume could not be read again: if needed, the driver will restore the first sector at the next mount\n"));
        fwprintf(stderr, e == FATX_EINVAL ? T(L"la fin de l'en-tete du volume sert deja : rien n'est change\n", L"the end of the volume header is already used: nothing was changed\n") : T(L"premier secteur non remplace, BitLocker n'est pas active\n", L"the first sector was not replaced, BitLocker is not turned on\n")); return 1;
    }
    si.cb = sizeof si; code = 1;
    if (CreateProcessW(exe, line, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) { WaitForSingleObject(pi.hProcess, INFINITE); GetExitCodeProcess(pi.hProcess, &code); CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
    else fwprintf(stderr, T(L"echec, erreur %lu\n", L"failed, error %lu\n"), GetLastError());
    for (i = 0; (e = mask(0, 0, g.BytesPerSector)) < 0 && i < 20; i++) Sleep(250);
    unclaim(lock);
    if (e < 0) { fwprintf(stderr, T(L"premier secteur pas encore remis : le driver le fera au prochain branchement\n", L"first sector not restored yet: the driver will do it at the next mount\n")); return 1; }
    if (code) { fwprintf(stderr, T(L"BitLocker n'est pas active, le volume est comme avant\n", L"BitLocker is not turned on, the volume is as before\n")); return 1; }
    wprintf(T(L"\nchiffrement en cours : manage-bde -status %c:\n", L"\nencryption in progress: manage-bde -status %c:\n"), letter[0]); return 0;
}

/* ---------- images ---------- */

/* le driver n'accepte de deplacer des fichiers ou de lire sa carte que si ce privilege est actif a l'ouverture du volume ; un administrateur
   et le compte systeme l'ont, mais Windows ne l'active pas toujours */
static void privilege(void)
{
    HANDLE t; TOKEN_PRIVILEGES p; if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &t)) return;
    p.PrivilegeCount = 1; p.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED; if (LookupPrivilegeValueW(NULL, L"SeManageVolumePrivilege", &p.Privileges[0].Luid)) AdjustTokenPrivileges(t, FALSE, &p, 0, NULL, NULL);
    CloseHandle(t);
}
int wmain(int argc, wchar_t **argv)
{
    /* chaque commande a un nom anglais et un nom francais, acceptes dans toutes les langues */
    static const wchar_t *const names[][2] = { { L"attach", L"attacher" }, { L"detach", L"detacher" }, { L"rescan", L"chercher" }, { L"optimize", L"optimiser" }, { L"defrag", L"defragmenter" }, { L"analyze", L"analyser" },
        { L"check", L"verifier" }, { L"repair", L"reparer" }, { L"letter", L"lettre" }, { L"maintain", L"entretien" }, { L"alert", L"alerte" }, { L"resize", L"redimensionner" }, { L"bitlocker", L"bitlocker" } }; size_t i;
    wchar_t path[4096] = L"\\??\\"; DWORD code, len = 0, got = 0; ULONG n = 0; HANDLE h; BOOL ok;
    privilege();
    for (i = 0; argc > 1 && i < sizeof names / sizeof *names; i++) if (!wcscmp(argv[1], names[i][0])) argv[1] = (wchar_t *)names[i][1];
    if (argc == 3 && (!wcscmp(argv[1], L"optimiser") || !wcscmp(argv[1], L"trim") || !wcscmp(argv[1], L"defragmenter"))) return optimise(argv[1], argv[2]);
    if (argc == 3 && !wcscmp(argv[1], L"analyser")) return analyse(argv[2]);
    if (argc == 3 && (!wcscmp(argv[1], L"verifier") || !wcscmp(argv[1], L"reparer"))) return (int)verify(argv[2], !wcscmp(argv[1], L"reparer"));
    if ((argc == 2 || argc == 3) && !wcscmp(argv[1], L"entretien")) return upkeep(argc == 3 ? argv[2] : NULL);
    if ((argc == 2 || argc == 3) && !wcscmp(argv[1], L"alerte")) return alert(argc == 3 ? argv[2] : NULL);
    if ((argc == 3 || argc == 4) && !wcscmp(argv[1], L"redimensionner")) return resize(argv[2], argc == 4 ? argv[3] : NULL);
    if (argc >= 3 && !wcscmp(argv[1], L"bitlocker")) return bitlocker(argv[2], argc - 3, argv + 3);
    if (argc == 4 && !wcscmp(argv[1], L"lettre")) return letter(argv[2], argv[3]);
    if (argc == 2 && !wcscmp(argv[1], L"chercher")) code = IOCTL_FATXVOL_RESCAN;
    else if (argc == 3 && !wcscmp(argv[1], L"attacher")) code = IOCTL_FATXVOL_ATTACH;
    else if (argc == 3 && !wcscmp(argv[1], L"detacher")) code = IOCTL_FATXVOL_DETACH;
    else { fwprintf(stderr, T(L"usage : fatxctl attacher image | detacher image | chercher | analyser X: | optimiser X: | trim X: | defragmenter X: | verifier X: | reparer X: | redimensionner X: [taille | min | max] | lettre X: Y: | entretien [oui | non] | alerte | bitlocker X: [options]\n", L"usage: fatxctl attach image | detach image | rescan | analyze X: | optimize X: | trim X: | defrag X: | check X: | repair X: | resize X: [size | min | max] | letter X: Y: | maintain [yes | no] | alert | bitlocker X: [options]\n")); return 2; }
    if (argc == 3) {
        len = GetFullPathNameW(argv[2], 4000, path + 4, NULL);
        if (!len || len >= 4000 || path[4] == L'\\') { fwprintf(stderr, T(L"chemin non pris en charge (il faut un disque avec une lettre)\n", L"unsupported path (it must be on a disk with a drive letter)\n")); return 2; }
        len = (len + 4) * sizeof(wchar_t);
    }
    h = CreateFileW(FATXVOL_DOS_NAME, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) { fwprintf(stderr, T(L"fatxvol inaccessible, erreur %lu\n", L"cannot open fatxvol, error %lu\n"), GetLastError()); return 1; }
    ok = DeviceIoControl(h, code, len ? path : NULL, len, code == IOCTL_FATXVOL_ATTACH ? &n : NULL, code == IOCTL_FATXVOL_ATTACH ? sizeof n : 0, &got, NULL);
    if (!ok) { fwprintf(stderr, T(L"echec, erreur %lu\n", L"failed, error %lu\n"), GetLastError()); CloseHandle(h); return 1; }
    if (code == IOCTL_FATXVOL_ATTACH) wprintf(L"%lu volume(s)\n", n); else wprintf(T(L"fait\n", L"done\n"));
    CloseHandle(h); return 0;
}
