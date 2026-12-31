/*
 * Vitesses et reglages d'un volume, les memes appels pour tous les systemes de fichiers.
 * vitesse info R: N | retrait N 0|1 | politique R: N | passage R: N [Mio]      N : numero du disque. Resultats : « nom;valeur ».
 */
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#define MIO (1024u * 1024u)
static HANDLE disk; static wchar_t root[8], volume[16]; static BYTE *buf; static LARGE_INTEGER hz; static DWORD spc, bps;
static double now(void) { LARGE_INTEGER t; QueryPerformanceCounter(&t); return (double)t.QuadPart / hz.QuadPart; }
static void die(const char *w) { printf("ERREUR;%s, erreur %lu\n", w, GetLastError()); fflush(stdout); exit(1); }
static void out(const char *n, double v) { printf("%s;%.2f\n", n, v); fflush(stdout); }
static unsigned long long rs = 88172645463325252ull;
static unsigned long long rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return rs; }
static DISK_PERFORMANCE perf(void) { DISK_PERFORMANCE p = { 0 }; DWORD n; if (!DeviceIoControl(disk, IOCTL_DISK_PERFORMANCE, NULL, 0, &p, sizeof p, &n, NULL)) die("IOCTL_DISK_PERFORMANCE"); return p; }
static void path(wchar_t *p, const wchar_t *n) { swprintf(p, MAX_PATH, L"%ls%ls", root, n); }
static HANDLE file(const wchar_t *n, DWORD disp, DWORD flags) {
    wchar_t p[MAX_PATH]; HANDLE h; path(p, n); h = CreateFileW(p, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, disp, flags, NULL);
    if (h == INVALID_HANDLE_VALUE) { printf("INFO;%ls\n", p); die("ouvrir"); } return h; }
static HANDLE vol(void) { HANDLE h = CreateFileW(volume, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL); if (h == INVALID_HANDLE_VALUE) die("ouvrir le volume"); return h; }
static void flushvol(void) { HANDLE h = vol(); if (!FlushFileBuffers(h)) die("vider le volume"); CloseHandle(h); }
/* demonte, donc cache vide ; l'ouverture suivante remonte le volume */
static void cold(void) {
    HANDLE h = vol(); DWORD n, k; wchar_t s[32];
    for (k = 0; k < 100 && !DeviceIoControl(h, FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0, &n, NULL); k++) Sleep(100);
    if (k == 100) die("verrouiller"); if (!DeviceIoControl(h, FSCTL_DISMOUNT_VOLUME, NULL, 0, NULL, 0, &n, NULL)) die("demonter"); CloseHandle(h);
    for (k = 0; k < 100 && !GetVolumeInformationW(root, NULL, 0, NULL, NULL, NULL, s, 32); k++) Sleep(100);
    Sleep(300); }
static double seq(HANDLE h, int wr, ULONGLONG total, DWORD block) {
    LARGE_INTEGER z = { 0 }; double t; ULONGLONG k; DWORD n; SetFilePointerEx(h, z, NULL, FILE_BEGIN); t = now();
    for (k = 0; k < total; k += block) if (!(wr ? WriteFile(h, buf + k % (16 * MIO), block, &n, NULL) : ReadFile(h, buf, block, &n, NULL)) || n != block) die(wr ? "ecrire" : "lire");
    return now() - t; }
#define DEPTH 32
/* 4 Kio au hasard pendant « secs » ; depth 1 : appels synchrones */
static double randio(const wchar_t *n, int wr, ULONGLONG total, int depth, DWORD flags, double secs, int flush) {
    HANDLE h = file(n, OPEN_EXISTING, flags | (depth > 1 ? FILE_FLAG_OVERLAPPED : 0)); double t = now(), e; ULONGLONG ops = 0; DWORD got, i;
    if (depth == 1) {
        do { LARGE_INTEGER p; p.QuadPart = rnd() % (total / 4096) * 4096; SetFilePointerEx(h, p, NULL, FILE_BEGIN);
            if (!(wr ? WriteFile(h, buf + rnd() % 4096 * 4096, 4096, &got, NULL) : ReadFile(h, buf, 4096, &got, NULL)) || got != 4096) die("4 Kio au hasard"); ops++; e = now() - t; } while (e < secs);
        if (flush && !FlushFileBuffers(h)) die("vider"); e = now() - t;
    } else {
        OVERLAPPED o[DEPTH] = { 0 }; HANDLE ev[DEPTH]; int live = depth;
        for (i = 0; i < (DWORD)depth; i++) ev[i] = o[i].hEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
#define GO(i) { ULONGLONG p = rnd() % (total / 4096) * 4096; o[i].Offset = (DWORD)p; o[i].OffsetHigh = (DWORD)(p >> 32); \
        if (!(wr ? WriteFile(h, buf + rnd() % 4096 * 4096, 4096, NULL, &o[i]) : ReadFile(h, buf + i * 4096, 4096, NULL, &o[i])) && GetLastError() != ERROR_IO_PENDING) die("4 Kio au hasard, file"); }
        for (i = 0; i < (DWORD)depth; i++) GO(i)
        while (live) { i = WaitForMultipleObjects(depth, ev, FALSE, 30000); if (i >= (DWORD)depth) die("attendre"); if (!GetOverlappedResult(h, &o[i], &got, FALSE)) die("4 Kio, resultat"); ops++; if (now() - t < secs) GO(i) else live--; }
        e = now() - t; for (i = 0; i < (DWORD)depth; i++) CloseHandle(ev[i]);
    }
    CloseHandle(h); return ops / e; }
static void bytes(void) { DWORD i; for (i = 0; i < 17 * MIO; i += 8) *(ULONGLONG *)(buf + i) = rnd(); }

static void info(void) {
    DWORD n, a, b; STORAGE_HOTPLUG_INFO hp = { 0 }; STORAGE_PROPERTY_QUERY q = { 0 }; STORAGE_WRITE_CACHE_PROPERTY w = { 0 }; DISK_CACHE_INFORMATION c = { 0 }; wchar_t fs[32] = L"?"; HANDLE h = vol();
    GetVolumeInformationW(root, NULL, 0, NULL, NULL, NULL, fs, 32); GetDiskFreeSpaceW(root, &spc, &bps, &a, &b); printf("INFO;%ls, clusters de %lu octets, secteurs de %lu, %.2f Go\n", fs, spc * bps, bps, (double)spc * bps * b / 1e9);
    if (DeviceIoControl(h, IOCTL_STORAGE_GET_HOTPLUG_INFO, NULL, 0, &hp, sizeof hp, &n, NULL)) printf("INFO;volume : support amovible %d, support retirable %d, disque retirable %d, cache force %d\n", hp.MediaRemovable, hp.MediaHotplug, hp.DeviceHotplug, hp.WriteCacheEnableOverride); else printf("INFO;HOTPLUG refuse %lu\n", GetLastError());
    q.PropertyId = StorageDeviceWriteCacheProperty;
    if (DeviceIoControl(disk, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof q, &w, sizeof w, &n, NULL)) printf("INFO;cache d'ecriture du disque : type %d, actif %d, modifiable %d, ecriture directe %d, vidage %d, protege %d\n", w.WriteCacheType, w.WriteCacheEnabled, w.WriteCacheChangeable, w.WriteThroughSupported, w.FlushCacheSupported, w.UserDefinedPowerProtection); else printf("INFO;cache d'ecriture du disque : refuse %lu\n", GetLastError());
    if (DeviceIoControl(disk, IOCTL_DISK_GET_CACHE_INFORMATION, NULL, 0, &c, sizeof c, &n, NULL)) printf("INFO;DISK_CACHE_INFORMATION : ecriture %d, lecture %d\n", c.WriteCacheEnabled, c.ReadCacheEnabled); else printf("INFO;DISK_CACHE_INFORMATION refuse %lu\n", GetLastError());
    CloseHandle(h); }
static void hotplug(int on) {
    STORAGE_HOTPLUG_INFO hp = { 0 }; DWORD n; if (!DeviceIoControl(disk, IOCTL_STORAGE_GET_HOTPLUG_INFO, NULL, 0, &hp, sizeof hp, &n, NULL)) die("lire la regle de retrait");
    hp.DeviceHotplug = (BOOLEAN)on; if (!DeviceIoControl(disk, IOCTL_STORAGE_SET_HOTPLUG_INFO, &hp, sizeof hp, NULL, 0, &n, NULL)) die("changer la regle de retrait");
    DeviceIoControl(disk, IOCTL_STORAGE_GET_HOTPLUG_INFO, NULL, 0, &hp, sizeof hp, &n, NULL); printf("INFO;disque retirable %d, cache force %d\n", hp.DeviceHotplug, hp.WriteCacheEnableOverride); }
/* Ko arrives au disque depuis le debut, au retour de l'appel puis plus tard, sans vider ni fermer */
static void follow(const char *n, LONGLONG w0, double t0) {
    static const double at[] = { 0, 0.5, 1.5, 3, 6, 12 }; int i; printf("%s;", n);
    for (i = 0; i < 6; i++) { while (now() - t0 < at[i]) Sleep(10); printf("%s%.1f s : %.0f", i ? ", " : "", i ? at[i] : now() - t0, (perf().BytesWritten.QuadPart - w0) / 1024.0); } printf(" Kio\n"); fflush(stdout); }
static void policy(void) {
    HANDLE h; DWORD n; LONGLONG w; double t; int k; h = file(L"p0.bin", CREATE_ALWAYS, 0); CloseHandle(h); flushvol(); Sleep(9000);
    w = perf().BytesWritten.QuadPart; h = file(L"p1.bin", CREATE_ALWAYS, 0); t = now(); for (k = 0; k < 16; k++) WriteFile(h, buf, 65536, &n, NULL); follow("nouveau fichier, 1 Mio par 64 Kio", w, t); CloseHandle(h); flushvol(); Sleep(9000);
    h = file(L"p1.bin", OPEN_EXISTING, 0); w = perf().BytesWritten.QuadPart; t = now(); for (k = 0; k < 16; k++) WriteFile(h, buf + 4096, 65536, &n, NULL); follow("1 Mio par 64 Kio sur un fichier existant", w, t); CloseHandle(h); flushvol(); Sleep(9000);
    h = file(L"p1.bin", OPEN_EXISTING, 0); w = perf().BytesWritten.QuadPart; t = now(); WriteFile(h, buf + 9000, 1000, &n, NULL); follow("1000 octets sur un fichier existant", w, t); CloseHandle(h); flushvol(); Sleep(9000);
    w = perf().BytesWritten.QuadPart; t = now(); h = file(L"p2.bin", CREATE_ALWAYS, 0); CloseHandle(h); follow("creation d'un fichier vide", w, t); flushvol(); }

static void pass(ULONGLONG size) {
    HANDLE h; DWORD n; double t, e; int i, k; DISK_PERFORMANCE a, b; wchar_t p[64]; const DWORD nc = FILE_FLAG_NO_BUFFERING; LARGE_INTEGER z = { 0 };
    /* le disque virtuel lui-meme : lecture, puis 4 Kio et vidage dans l'espace libre avant la partition */
    z.QuadPart = 2048ll * MIO; SetFilePointerEx(disk, z, NULL, FILE_BEGIN); t = now(); for (k = 0; k < 128; k++) if (!ReadFile(disk, buf, MIO, &n, NULL)) die("lire le disque"); out("disque brut, lecture, Mo/s", 128 * 1.048576 / (now() - t));
    z.QuadPart = 512 * 1024; t = now(); for (k = 0; now() - t < 1; k++) { SetFilePointerEx(disk, z, NULL, FILE_BEGIN); if (!WriteFile(disk, buf, 4096, &n, NULL) || !FlushFileBuffers(disk)) die("ecrire et vider le disque"); } out("disque brut, 4 Kio puis vidage, /s", k / (now() - t));

    h = file(L"g.bin", CREATE_ALWAYS, 0); e = seq(h, 1, size, MIO); out("gros, ecriture avec cache, retour des appels, Mo/s", size / 1e6 / e); t = now(); if (!FlushFileBuffers(h)) die("vider"); out("gros, ecriture avec cache et vidage, Mo/s", size / 1e6 / (e + now() - t)); CloseHandle(h);
    h = file(L"d.bin", CREATE_ALWAYS, nc); e = seq(h, 1, size, MIO); out("gros, ecriture sans cache, Mo/s", size / 1e6 / e); CloseHandle(h);
    h = file(L"c.bin", CREATE_ALWAYS, 0); e = seq(h, 1, 64 * MIO, 65536); t = now(); if (!FlushFileBuffers(h)) die("vider"); out("64 Mio par 64 Kio avec cache et vidage, Mo/s", 64 * 1.048576 / (e + now() - t)); CloseHandle(h);
    cold();
    h = file(L"g.bin", OPEN_EXISTING, 0); out("gros, lecture, cache vide, Mo/s", size / 1e6 / seq(h, 0, size, MIO)); out("gros, lecture, deja en cache, Mo/s", size / 1e6 / seq(h, 0, size, MIO)); CloseHandle(h);
    h = file(L"d.bin", OPEN_EXISTING, nc); out("gros, lecture sans cache, Mo/s", size / 1e6 / seq(h, 0, size, MIO)); CloseHandle(h);
    h = file(L"c.bin", OPEN_EXISTING, 0); out("64 Mio par 64 Kio, lecture, cache vide, Mo/s", 64 * 1.048576 / seq(h, 0, 64 * MIO, 65536)); CloseHandle(h);
    out("hasard 4 Kio, lecture sans cache, 1 a la fois, /s", randio(L"d.bin", 0, size, 1, nc, 1.5, 0)); out("hasard 4 Kio, lecture sans cache, 32 a la fois, /s", randio(L"d.bin", 0, size, 32, nc, 1.5, 0));
    out("hasard 4 Kio, ecriture sans cache, 1 a la fois, /s", randio(L"d.bin", 1, size, 1, nc, 1.5, 0)); out("hasard 4 Kio, ecriture sans cache, 32 a la fois, /s", randio(L"d.bin", 1, size, 32, nc, 1.5, 0));
    /* la meme mesure sans rien a finir de la precedente : ni date a ecrire, ni cache du disque a vider */
    flushvol(); Sleep(4000); out("hasard 4 Kio, ecriture sans cache, 32 a la fois, apres un repos, /s", randio(L"d.bin", 1, size, 32, nc, 1.5, 0)); flushvol(); Sleep(4000); out("hasard 4 Kio, ecriture sans cache, 1 a la fois, apres un repos, /s", randio(L"d.bin", 1, size, 1, nc, 1.5, 0)); flushvol();
    out("hasard 4 Kio, lecture en cache, /s", randio(L"g.bin", 0, size, 1, 0, 1, 0)); out("hasard 4 Kio, ecriture avec cache et vidage, /s", randio(L"g.bin", 1, size, 1, 0, 1, 1));
    h = file(L"j.bin", CREATE_ALWAYS, 0); t = now(); for (k = 0; now() - t < 1.5; k++) if (!WriteFile(h, buf + k % 1000 * 4096, 4096, &n, NULL) || !FlushFileBuffers(h)) die("ajouter et vider"); out("ajout de 4 Kio puis vidage, /s", k / (now() - t)); CloseHandle(h);

    for (i = 0; i < 10; i++) { swprintf(p, 64, L"d%d", i); wchar_t f[MAX_PATH]; path(f, p); if (!CreateDirectoryW(f, NULL)) die("dossier"); }
    flushvol(); a = perf(); t = now();
    for (k = 0; k < 1000 && now() - t < 15; k++) { swprintf(p, 64, L"d%d\\f%d.bin", k % 10, k); h = file(p, CREATE_NEW, 0); if (!WriteFile(h, buf + k * 4096, 16384, &n, NULL)) die("petit fichier"); CloseHandle(h); }
    out("petits, creation, fichiers/s", k / (now() - t)); flushvol(); out("petits, creation et vidage, fichiers/s", k / (now() - t)); b = perf(); out("petits, creation, ecritures du disque par fichier", (double)(b.WriteCount - a.WriteCount) / k); out("petits, creation, Kio ecrits par fichier", (b.BytesWritten.QuadPart - a.BytesWritten.QuadPart) / 1024.0 / k);
    cold(); t = now(); for (i = 0; i < k; i++) { swprintf(p, 64, L"d%d\\f%d.bin", i % 10, i); h = file(p, OPEN_EXISTING, 0); if (!ReadFile(h, buf, 16384, &n, NULL) || n != 16384) die("lire un petit fichier"); CloseHandle(h); } out("petits, lecture, cache vide, fichiers/s", k / (now() - t));
    t = now(); for (i = 0; i < k; i++) { swprintf(p, 64, L"d%d\\f%d.bin", i % 10, i); h = file(p, OPEN_EXISTING, 0); if (!ReadFile(h, buf, 16384, &n, NULL)) die("lire un petit fichier"); CloseHandle(h); } out("petits, lecture, deja en cache, fichiers/s", k / (now() - t));
    a = perf(); t = now(); for (i = 0; i < k && now() - t < 15; i++) { wchar_t f[MAX_PATH]; swprintf(p, 64, L"d%d\\f%d.bin", i % 10, i); path(f, p); if (!DeleteFileW(f)) die("effacer"); } out("petits, effacement, fichiers/s", i / (now() - t)); flushvol(); out("petits, effacement et vidage, fichiers/s", i / (now() - t)); b = perf(); out("petits, effacement, ecritures du disque par fichier", (double)(b.WriteCount - a.WriteCount) / i); }

int main(int argc, char **argv) {
    char d[40]; const char *l = argc > 2 ? argv[2] : ""; int run = argc > 1 && !strcmp(argv[1], "retrait"); if (argc < 4) return 2;
    QueryPerformanceFrequency(&hz); sprintf(d, "\\\\.\\PhysicalDrive%s", run ? l : argv[3]); disk = CreateFileA(d, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_NO_BUFFERING, NULL); if (disk == INVALID_HANDLE_VALUE) die("ouvrir le disque");
    buf = VirtualAlloc(NULL, 17 * MIO, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); bytes();
    if (run) { hotplug(atoi(argv[3])); return 0; }
    swprintf(root, 8, L"%c:\\", l[0]); swprintf(volume, 16, L"\\\\.\\%c:", l[0]);
    if (!strcmp(argv[1], "info")) info(); else if (!strcmp(argv[1], "politique")) policy(); else pass((argc > 4 ? atoi(argv[4]) : 256) * (ULONGLONG)MIO);
    return 0; }
