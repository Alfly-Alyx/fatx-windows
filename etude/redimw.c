/* Etude : redim.c sur un vrai volume Windows. Usage : redimw \\.\R: etat | prepare octets | glisser | finir | annuler [arret=N] [lent=ms]
 * arret=N : le programme est tue apres N ecritures. lent : attente apres chaque ecriture, pour debrancher le disque au milieu. */
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <stdlib.h>
#include "redim.h"
static HANDLE h; static long arret, lent, faites; static DWORD derr;
static int aller(uint64_t o) { LARGE_INTEGER p; p.QuadPart = (LONGLONG)o; return SetFilePointerEx(h, p, NULL, FILE_BEGIN); }
static int rd(void *c, uint64_t o, void *b, size_t n) { DWORD k; (void)c; if (aller(o) && ReadFile(h, b, (DWORD)n, &k, NULL) && k == n) return 0; derr = GetLastError(); return 1; }
static int wr(void *c, uint64_t o, const void *b, size_t n)
{
    DWORD k; (void)c; if (!aller(o) || !WriteFile(h, b, (DWORD)n, &k, NULL) || k != n) { derr = GetLastError(); return 1; }
    faites++; if (arret && faites >= arret) { printf("tue apres %ld ecritures\n", faites); fflush(stdout); TerminateProcess(GetCurrentProcess(), 77); }
    if (lent) Sleep((DWORD)lent);
    return 0;
}
static int fl(void *c) { (void)c; if (FlushFileBuffers(h)) return 0; derr = GetLastError(); return 1; }
static void *al(void *c, size_t n) { (void)c; return malloc(n); }
static void li(void *c, void *p) { (void)c; free(p); }
int main(int ac, char **av)
{
    fatx_io io = { 0, rd, wr, fl, al, li, 0 }; GET_LENGTH_INFORMATION l; DISK_GEOMETRY g; DWORD k; uint64_t s1 = 0, s2 = 0; int e, i, essais; DWORD t = GetTickCount();
    if (ac < 3) return 2;
    for (i = 3; i < ac; i++) { if (!strncmp(av[i], "arret=", 6)) arret = atol(av[i] + 6); if (!strncmp(av[i], "lent=", 5)) lent = atol(av[i] + 5); }
    for (essais = 0; ; essais++) {
        h = CreateFileA(av[1], GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (h != INVALID_HANDLE_VALUE && DeviceIoControl(h, FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0, &k, NULL)) break;
        derr = GetLastError(); if (essais > 40) { printf("ouverture ou verrou : erreur %lu\n", derr); return 3; }
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        Sleep(250);
    }
    if (!DeviceIoControl(h, FSCTL_DISMOUNT_VOLUME, NULL, 0, NULL, 0, &k, NULL)) { printf("demontage : erreur %lu\n", GetLastError()); return 3; }
    DeviceIoControl(h, FSCTL_ALLOW_EXTENDED_DASD_IO, NULL, 0, NULL, 0, &k, NULL);
    if (!DeviceIoControl(h, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &l, sizeof l, &k, NULL) || !DeviceIoControl(h, IOCTL_DISK_GET_DRIVE_GEOMETRY, NULL, 0, &g, sizeof g, &k, NULL)) { printf("taille : erreur %lu\n", GetLastError()); return 3; }
    e = redim_etat(&io, g.BytesPerSector, &s1, &s2);
    if (!strcmp(av[2], "etat")) { printf("etat %d, de %llu a %llu, volume %llu, secteur %lu\n", e, (unsigned long long)s1, (unsigned long long)s2, (unsigned long long)l.Length.QuadPart, g.BytesPerSector); return e < 0 ? 1 : 0; }
    if (!strcmp(av[2], "prepare")) e = e > 0 ? 0 : redim_prepare(&io, g.BytesPerSector, (uint64_t)l.Length.QuadPart, strtoull(av[3], 0, 0));
    else if (!strcmp(av[2], "glisser")) e = redim_glisser(&io, g.BytesPerSector, (uint64_t)l.Length.QuadPart);
    else if (!strcmp(av[2], "finir")) e = redim_finir(&io, g.BytesPerSector, (uint64_t)l.Length.QuadPart);
    else if (!strcmp(av[2], "annuler")) e = redim_annuler(&io, g.BytesPerSector, (uint64_t)l.Length.QuadPart);
    printf("%s : resultat %d, erreur Windows %lu, volume %llu, %ld ecritures, %u clusters evacues, %u glisses, %lu ms\n", av[2], e, e ? derr : 0, (unsigned long long)l.Length.QuadPart, faites, redim_evacues, redim_glisses, GetTickCount() - t);
    DeviceIoControl(h, FSCTL_DISMOUNT_VOLUME, NULL, 0, NULL, 0, &k, NULL); DeviceIoControl(h, FSCTL_UNLOCK_VOLUME, NULL, 0, NULL, 0, &k, NULL); CloseHandle(h);
    return e ? 1 : 0;
}
