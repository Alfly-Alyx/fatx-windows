/* fatxctl : outils du driver FATX. Administrateur seulement.
   fatxctl attacher image | detacher image | chercher      image FATX/XTAF vue comme un disque
   fatxctl optimiser X:                                    TRIM sur un SSD, defragmentation sur un disque dur
   fatxctl trim X: | defragmenter X:                       l'un ou l'autre, sans tenir compte du type de disque
   fatxctl verifier X: | reparer X:                        controle du volume ; chkdsk ne reconnait pas FATX
   fatxctl lettre X: Y: | lettre X: aucune                 change ou retire la lettre ; Windows la retient
   Rien n'est intercepte : chkdsk et defrag de Windows restent tels quels. */
#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <wchar.h>
#include "../driver/vol/fatxctl.h"

/* ---------- volumes FATX ---------- */

static HANDLE openvol(const wchar_t *a)
{
    wchar_t root[4] = L"X:\\", dev[7] = L"\\\\.\\X:", fs[16]; HANDLE h;
    if (!a[0] || a[1] != L':' || (a[2] && (a[2] != L'\\' || a[3]))) { fwprintf(stderr, L"il faut une lettre, par exemple X:\n"); return INVALID_HANDLE_VALUE; }
    root[0] = dev[4] = a[0];
    if (!GetVolumeInformationW(root, NULL, 0, NULL, NULL, NULL, fs, 16) || (wcscmp(fs, L"FATX") && wcscmp(fs, L"XTAF"))) { fwprintf(stderr, L"%c: n'est pas un volume FATX\n", a[0]); return INVALID_HANDLE_VALUE; }
    h = CreateFileW(dev, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) fwprintf(stderr, L"volume inaccessible, erreur %lu\n", GetLastError());
    return h;
}

/* 1 oui, 0 non, -1 le disque ne repond pas (cas courant en USB) */
static int property(HANDLE v, STORAGE_PROPERTY_ID id)
{
    STORAGE_PROPERTY_QUERY q = { 0 }; DWORD got = 0; union { DEVICE_TRIM_DESCRIPTOR t; DEVICE_SEEK_PENALTY_DESCRIPTOR s; } o; q.PropertyId = id; q.QueryType = PropertyStandardQuery;
    if (!DeviceIoControl(v, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof q, &o, sizeof o, &got, NULL) || got < (id == StorageDeviceTrimProperty ? sizeof o.t : sizeof o.s)) return -1;
    return id == StorageDeviceTrimProperty ? !!o.t.TrimEnabled : !!o.s.IncursSeekPenalty;
}

static int trim(HANDLE v)
{
    FATX_TRIM_REQUEST q = { 0 }; FATX_TRIM_RESULT r = { 0 }; DWORD got; int tries = 0;
    for (;;) {
        if (!DeviceIoControl(v, FSCTL_FATX_TRIM, &q, sizeof q, &r, sizeof r, &got, NULL)) {
            DWORD e = GetLastError();
            if (e == ERROR_NOT_SUPPORTED) wprintf(L"TRIM : ce disque ne le connait pas, ou il est desactive dans Windows\n"); else fwprintf(stderr, L"TRIM : erreur %lu\n", e);
            return 1;
        }
        if (r.LastStatus < 0) { fwprintf(stderr, L"TRIM refuse par le disque, statut %08lx\n", r.LastStatus); return 1; }
        if (r.Next) { q.FirstCluster = r.Next; continue; }
        if (!r.Pending || ++tries > 20) break;
        q.FirstCluster = r.Clusters; Sleep(500);    /* des fichiers sont en cours d'ecriture : ne plus chercher, seulement envoyer */
    }
    wprintf(L"TRIM : %llu Mo rendus au disque depuis le montage%ls\n", r.BytesSent >> 20, r.Pending ? L", le reste sera envoye quand le volume sera au repos" : L"");
    return 0;
}

/* ---------- defragmentation ---------- */

static HANDLE vol; static UCHAR *map; static ULONG clusters; static wchar_t root[8];
static ULONG files, broken, fixed, noroom, failed, progress; static ULONGLONG movedclusters;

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
static void defragfile(const wchar_t *path, int dir)
{
    HANDLE f = CreateFileW(path, FILE_READ_ATTRIBUTES | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    RETRIEVAL_POINTERS_BUFFER *x; MOVE_FILE_DATA m = { 0 }; ULONG i, n, from = dir ? 1 : 0, to; DWORD got; int tries;
    if (f == INVALID_HANDLE_VALUE) { failed++; return; }
    files++; x = extents(f);
    /* le premier cluster d'un dossier ne bouge pas : deux morceaux y sont le mieux possible */
    if (!x || x->ExtentCount <= (dir ? 2u : 1u)) { free(x); CloseHandle(f); return; }
    broken++; n = (ULONG)x->Extents[x->ExtentCount - 1].NextVcn.QuadPart - from;
    for (tries = 0; tries < 2; tries++) {
        to = place(n); if (to == (ULONG)-1) { noroom++; break; }
        m.FileHandle = f; m.StartingVcn.QuadPart = from; m.StartingLcn.QuadPart = to; m.ClusterCount = n;
        if (DeviceIoControl(vol, FSCTL_MOVE_FILE, &m, sizeof m, NULL, 0, &got, NULL)) {
            LONGLONG v = x->StartingVcn.QuadPart;
            for (i = 0; i < x->ExtentCount; i++) { LONGLONG e = x->Extents[i].NextVcn.QuadPart, skip = v < from ? from - v : 0; if (e - v > skip) mark((ULONG)(x->Extents[i].Lcn.QuadPart + skip), (ULONG)(e - v - skip), 0); v = e; }
            mark(to, n, 1); fixed++; progress++; movedclusters += n; break;
        }
        /* la place a ete prise entre-temps : relire la carte et recommencer une fois */
        if (tries || !loadmap()) { failed++; fwprintf(stderr, L"  erreur %lu : %ls\n", GetLastError(), path); break; }
    }
    free(x); CloseHandle(f);
}
/* ne suit jamais un lien : il est traite comme le fichier qu'il est */
static void walk(wchar_t *path, size_t n)
{
    WIN32_FIND_DATAW d; HANDLE h; size_t l;
    if (n + 260 > 32000) return;
    wcscpy(path + n, L"*"); h = FindFirstFileExW(path, FindExInfoBasic, &d, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        int dir = d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY, link = d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT;
        if (!wcscmp(d.cFileName, L".") || !wcscmp(d.cFileName, L"..")) continue;
        l = wcslen(d.cFileName); wcscpy(path + n, d.cFileName); defragfile(path, dir && !link);
        if (dir && !link) { path[n + l] = L'\\'; walk(path, n + l + 1); }
    } while (FindNextFileW(h, &d));
    FindClose(h);
}
static int defrag(void)
{
    static wchar_t path[32768]; int pass; ULONG total = 0;
    if (!loadmap()) { fwprintf(stderr, L"carte du volume illisible, erreur %lu\n", GetLastError()); return 1; }
    /* un fichier range libere de la place pour un autre : recommencer tant que cela avance */
    for (pass = 0; pass < 5; pass++) {
        files = broken = noroom = failed = progress = 0; swprintf(path, 16, L"\\\\?\\%c:\\", root[0]); walk(path, wcslen(path)); total += progress;
        wprintf(L"passe %d : %lu fichiers et dossiers, %lu en morceaux, %lu regroupes, %lu sans place d'un seul tenant, %lu impossibles\n", pass + 1, files, broken, progress, noroom, failed);
        if (!progress || !noroom) break;
    }
    wprintf(L"defragmentation : %lu fichiers regroupes, %llu clusters deplaces\n", total, movedclusters);
    return failed != 0;
}

static int optimise(const wchar_t *what, const wchar_t *letter)
{
    int seek, trims, rc = 0; HANDLE v = openvol(letter); if (v == INVALID_HANDLE_VALUE) return 1;
    vol = v; root[0] = letter[0]; seek = property(v, StorageDeviceSeekPenaltyProperty); trims = property(v, StorageDeviceTrimProperty);
    if (!wcscmp(what, L"trim")) rc = trim(v);
    else if (!wcscmp(what, L"defragmenter")) rc = defrag();
    else if (trims == 1 || seek == 0) { wprintf(L"SSD : TRIM, pas de defragmentation\n"); rc = trim(v); }
    else if (seek == 1) { wprintf(L"disque dur : defragmentation\n"); rc = defrag(); }
    else { wprintf(L"le disque ne dit pas s'il est un SSD ou un disque dur : utiliser fatxctl trim ou fatxctl defragmenter\n"); rc = 3; }
    CloseHandle(v); return rc;
}

/* ---------- verification ---------- */

/* par la fonction ChkdskEx de ufatx.dll, celle qu'un module commun pour chkdsk pourrait aussi appeler */
static int verify(const wchar_t *letter, BOOLEAN fix)
{
    struct { PVOID vtable, unknown; PCWSTR string; } name = { 0 }; wchar_t path[7] = L"\\??\\X:"; ULONG status = 3; HMODULE m;
    BOOL (WINAPI *f)(const void *, PVOID, BOOLEAN, PVOID, ULONG *); HANDLE v = openvol(letter); if (v == INVALID_HANDLE_VALUE) return 3;
    CloseHandle(v); path[4] = letter[0]; name.string = path;
    m = LoadLibraryExW(L"ufatx.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_APPLICATION_DIR);
    if (!m || !(f = (PVOID)GetProcAddress(m, "ChkdskEx"))) { fwprintf(stderr, L"ufatx.dll introuvable, erreur %lu\n", GetLastError()); return 3; }
    f(&name, NULL, fix, NULL, &status); return (int)status;
}

/* ---------- lettre ---------- */

/* pour les disques de console, que la Gestion des disques de Windows ne sait pas modifier */
static int letter(const wchar_t *from, const wchar_t *to)
{
    wchar_t a[4] = L"X:\\", b[4] = L"Y:\\", name[64]; int none = !wcscmp(to, L"aucune"); DWORD e; HANDLE v = openvol(from);
    if (v == INVALID_HANDLE_VALUE) return 1;
    CloseHandle(v); a[0] = from[0]; b[0] = to[0];
    if (!none && (!((to[0] | 32) >= L'a' && (to[0] | 32) <= L'z') || to[1] != L':' || to[2])) { fwprintf(stderr, L"il faut une lettre, par exemple Y:, ou aucune\n"); return 2; }
    if (!none && GetLogicalDrives() >> ((to[0] | 32) - L'a') & 1) { fwprintf(stderr, L"%c: est deja prise\n", to[0]); return 1; }
    if (!GetVolumeNameForVolumeMountPointW(a, name, 64) || !DeleteVolumeMountPointW(a)) { fwprintf(stderr, L"echec, erreur %lu\n", GetLastError()); return 1; }
    if (!none && !SetVolumeMountPointW(b, name)) { e = GetLastError(); SetVolumeMountPointW(a, name); fwprintf(stderr, L"echec, erreur %lu ; ancienne lettre remise\n", e); return 1; }
    if (none) wprintf(L"%c: retiree ; pour la remettre : mountvol %c: %ls\n", a[0], a[0], name); else wprintf(L"%c: devient %c:\n", a[0], b[0]);
    return 0;
}

/* ---------- images ---------- */

int wmain(int argc, wchar_t **argv)
{
    wchar_t path[4096] = L"\\??\\"; DWORD code, len = 0, got = 0; ULONG n = 0; HANDLE h; BOOL ok;
    if (argc == 3 && (!wcscmp(argv[1], L"optimiser") || !wcscmp(argv[1], L"trim") || !wcscmp(argv[1], L"defragmenter"))) return optimise(argv[1], argv[2]);
    if (argc == 3 && (!wcscmp(argv[1], L"verifier") || !wcscmp(argv[1], L"reparer"))) return verify(argv[2], !wcscmp(argv[1], L"reparer"));
    if (argc == 4 && !wcscmp(argv[1], L"lettre")) return letter(argv[2], argv[3]);
    if (argc == 2 && !wcscmp(argv[1], L"chercher")) code = IOCTL_FATXVOL_RESCAN;
    else if (argc == 3 && !wcscmp(argv[1], L"attacher")) code = IOCTL_FATXVOL_ATTACH;
    else if (argc == 3 && !wcscmp(argv[1], L"detacher")) code = IOCTL_FATXVOL_DETACH;
    else { fwprintf(stderr, L"usage : fatxctl attacher image | detacher image | chercher | optimiser X: | trim X: | defragmenter X: | verifier X: | reparer X: | lettre X: Y:\n"); return 2; }
    if (argc == 3) {
        len = GetFullPathNameW(argv[2], 4000, path + 4, NULL);
        if (!len || len >= 4000 || path[4] == L'\\') { fwprintf(stderr, L"chemin non pris en charge (il faut un disque avec une lettre)\n"); return 2; }
        len = (len + 4) * sizeof(wchar_t);
    }
    h = CreateFileW(FATXVOL_DOS_NAME, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) { fwprintf(stderr, L"fatxvol inaccessible, erreur %lu\n", GetLastError()); return 1; }
    ok = DeviceIoControl(h, code, len ? path : NULL, len, code == IOCTL_FATXVOL_ATTACH ? &n : NULL, code == IOCTL_FATXVOL_ATTACH ? sizeof n : 0, &got, NULL);
    if (!ok) { fwprintf(stderr, L"echec, erreur %lu\n", GetLastError()); CloseHandle(h); return 1; }
    if (code == IOCTL_FATXVOL_ATTACH) wprintf(L"%lu volume(s)\n", n); else wprintf(L"fait\n");
    CloseHandle(h); return 0;
}
