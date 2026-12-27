/* Essai de ufatx.dll sur des fichiers : volume.h est remplace par un acces a un fichier ordinaire.
 * essai format FATX|XTAF image secteur bloc options [annuler_a] ; essai chkdsk image secteur 0|1
 * Chaque ecriture est notee dans image.log (offset, taille, F = vidage) pour controler l'ordre. */
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "../../driver/fmt/volread.h"
#include "../../driver/fmt/volchk.h"
static ULONG sec; static FILE *lg; static ULONG stop = 1000, last;
DWORD VolumeOpenRead(PCWSTR n, PVOLUME v)
{ LARGE_INTEGER z; memset(v, 0, sizeof *v); v->Name = n; v->Handle = CreateFileW(n + 4, GENERIC_READ | GENERIC_WRITE, 3, NULL, OPEN_EXISTING, 0, NULL);
  if (v->Handle == INVALID_HANDLE_VALUE) return GetLastError(); GetFileSizeEx(v->Handle, &z); v->Size = z.QuadPart; v->SectorSize = sec; return 0; }
void VolumeCloseRead(PVOLUME v) { CloseHandle(v->Handle); }
DWORD VolumeAcquire(const VOLFMT_REQUEST *r, PVOLUME v) { if (lg) fprintf(lg, "A\n"); return VolumeOpenRead(r->Volume, v); }
void VolumeRelease(const VOLFMT_REQUEST *r, PVOLUME v) { (void)r; CloseHandle(v->Handle); }
DWORD VolumeWrite(PVOLUME v, ULONGLONG o, const void *b, ULONG n)
{ LARGE_INTEGER p; DWORD g; p.QuadPart = o; if (o % sec || n % sec || o + n > v->Size) { printf("ACCES MAL ALIGNE %llu %lu\n", o, n); ExitProcess(9); }
  if (lg) fprintf(lg, "%llu %lu\n", o, n); SetFilePointerEx(v->Handle, p, NULL, 0); return WriteFile(v->Handle, b, n, &g, NULL) && g == n ? 0 : ERROR_WRITE_FAULT; }
DWORD VolumeFlush(PVOLUME v) { (void)v; if (lg) fprintf(lg, "F\n"); return 0; }
static BOOL CALLBACK prog(PVOID c, ULONG p) { (void)c; if (p < last || p > 100) { printf("PROGRESSION %lu\n", p); ExitProcess(9); } last = p; return p < stop; }
typedef struct { PVOID a, b; PCWSTR s; } DS; typedef struct { USHORT a, b; ULONG f; DS *l; } FO;
BOOL WINAPI ChkdskEx(PVOLCHK_STRING, PVOID, BOOLEAN, PVOLCHK_OPTIONS, PULONG); BOOL WINAPI FormatEx(const DS *, PVOID, const FO *, ULONG);
int wmain(int c, wchar_t **a)
{
    WCHAR n[300]; ULONG st = 99; DS d; char l[300];
    if (c < 5) return 2;
    if (!wcscmp(a[1], L"format") || !wcscmp(a[1], L"formatex")) {
        VOLFMT_REQUEST r; FO o; DWORD e; swprintf(n, 300, L"\\??\\%ls", a[3]); sec = _wtoi(a[4]); sprintf(l, "%ls.log", a[3]); lg = fopen(l, "w");
        if (a[1][6]) { memset(&d, 0, sizeof d); d.s = n; memset(&o, 0, sizeof o); o.f = 1; return !FormatEx(&d, NULL, &o, 0); }
        memset(&r, 0, sizeof r); r.Size = sizeof r; r.Volume = n; r.FileSystem = a[2]; r.Label = L""; r.BlockSize = _wtoi(a[5]); r.Flags = _wtoi(a[6]); r.Progress = prog; if (c > 7) stop = _wtoi(a[7]);
        e = FormatVolume(&r); printf("%lu %lu\n", e, last); return e != 0;
    }
    swprintf(n, 300, L"\\??\\%ls\\", a[2]); sec = _wtoi(a[3]); memset(&d, 0, sizeof d); d.s = n; sprintf(l, "%ls.log", a[2]); lg = fopen(l, "w");
    { VOLCHK_OPTIONS o = { 0 }; BOOL ok; SetLastError(0); ok = ChkdskEx((PVOLCHK_STRING)&d, NULL, (BOOLEAN)_wtoi(a[4]), &o, &st); printf("statut %lu rendu %d erreur %lu\n", st, ok, ok ? 0 : GetLastError()); return st; }
}
