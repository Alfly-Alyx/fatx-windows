/* fatxctl : attache une image FATX/XTAF a fatxvol.sys. Administrateur seulement.
   fatxctl attacher image | detacher image | chercher */
#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <wchar.h>
#include "../driver/vol/fatxctl.h"

int wmain(int argc, wchar_t **argv)
{
    wchar_t path[4096] = L"\\??\\"; DWORD code, len = 0, got = 0; ULONG n = 0; HANDLE h; BOOL ok;
    if (argc == 2 && !wcscmp(argv[1], L"chercher")) code = IOCTL_FATXVOL_RESCAN;
    else if (argc == 3 && !wcscmp(argv[1], L"attacher")) code = IOCTL_FATXVOL_ATTACH;
    else if (argc == 3 && !wcscmp(argv[1], L"detacher")) code = IOCTL_FATXVOL_DETACH;
    else { fwprintf(stderr, L"usage : fatxctl attacher image | detacher image | chercher\n"); return 2; }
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
