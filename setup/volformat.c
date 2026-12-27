/* Installe VolFormat s'il est absent : telecharge une version precise, controle son SHA-256, puis l'installe en silence.
 * Usage : volformat.exe dossier   (dossier ou seul un administrateur peut ecrire)
 * Code 0 : VolFormat est present. Autre : absent, le programme d'installation n'ajoute alors pas les entrees FATX. */
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <stdio.h>
/* messages dans la langue de Windows : francais, sinon anglais */
#define T(fr, en) (PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_FRENCH ? fr : en)
#ifndef VF_VERSION
#define VF_VERSION L"1.0"
#define VF_SHA256  "69f4bf2d9d78a44d8373d0176cd59d85a88006e93077f7fef39a2a2bcd84d0ea"
#endif
#define VF_HOST L"github.com"
#define VF_PATH L"/Alfly-Alyx/VolFormat/releases/download/v" VF_VERSION L"/VolFormat-setup.exe"
#define VF_KEY  L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\VolFormat"
#define MAX_SETUP (64u << 20)

static int installed(void)
{ WCHAR v[64]; DWORD n = sizeof v; return RegGetValueW(HKEY_LOCAL_MACHINE, VF_KEY, L"DisplayVersion", RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, NULL, v, &n) == ERROR_SUCCESS; }

static DWORD download(const WCHAR *file)
{
    HINTERNET s = NULL, c = NULL, r = NULL; HANDLE f = INVALID_HANDLE_VALUE; DWORD st = 0, n = sizeof st, w, total = 0, e = 0; static BYTE b[65536];
    if (!(s = WinHttpOpen(L"fatx-for-windows-setup", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL, 0)) && !(s = WinHttpOpen(L"fatx-for-windows-setup", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, NULL, NULL, 0))) goto fail;
    WinHttpSetTimeouts(s, 15000, 15000, 30000, 30000);
    if (!(c = WinHttpConnect(s, VF_HOST, INTERNET_DEFAULT_HTTPS_PORT, 0)) || !(r = WinHttpOpenRequest(c, L"GET", VF_PATH, NULL, NULL, NULL, WINHTTP_FLAG_SECURE)) ||
        !WinHttpSendRequest(r, NULL, 0, NULL, 0, 0, 0) || !WinHttpReceiveResponse(r, NULL) ||
        !WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &st, &n, NULL)) goto fail;
    if (st != 200) { e = ERROR_FILE_NOT_FOUND; goto end; }
    if ((f = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL)) == INVALID_HANDLE_VALUE) goto fail;
    for (;;) {
        if (!WinHttpReadData(r, b, sizeof b, &n)) goto fail;
        if (!n) break;
        if ((total += n) > MAX_SETUP) { e = ERROR_FILE_TOO_LARGE; goto end; }
        if (!WriteFile(f, b, n, &w, NULL) || w != n) goto fail;
    }
    goto end;
fail: e = GetLastError(); if (!e) e = ERROR_GEN_FAILURE;
end:
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    if (s) WinHttpCloseHandle(s);
    return e;
}

static int hash_ok(HANDLE f)
{
    BCRYPT_ALG_HANDLE a = NULL; BCRYPT_HASH_HANDLE h = NULL; static BYTE b[65536]; BYTE d[32]; char x[65]; DWORD n = 0; int i, ok;
    ok = !BCryptOpenAlgorithmProvider(&a, BCRYPT_SHA256_ALGORITHM, NULL, 0) && !BCryptCreateHash(a, &h, NULL, 0, NULL, 0, 0);
    while (ok && (ok = ReadFile(f, b, sizeof b, &n, NULL)) && n) ok = !BCryptHashData(h, b, n, 0);
    ok = ok && !BCryptFinishHash(h, d, 32, 0);
    for (i = 0; ok && i < 32; i++) sprintf(x + 2 * i, "%02x", d[i]);
    if (h) BCryptDestroyHash(h);
    if (a) BCryptCloseAlgorithmProvider(a, 0);
    return ok && !strcmp(x, VF_SHA256);
}

int wmain(int argc, wchar_t **argv)
{
    WCHAR file[MAX_PATH], cmd[MAX_PATH + 8]; STARTUPINFOW si = { sizeof si }; PROCESS_INFORMATION pi; HANDLE f; DWORD e, code = 1;
    if (argc != 2 || wcslen(argv[1]) > 200) return 2;
    if (installed()) { printf(T("VolFormat est deja installe.\n", "VolFormat is already installed.\n")); return 0; }
    swprintf(file, MAX_PATH, L"%ls\\VolFormat-setup.exe", argv[1]);
    if ((e = download(file)) != 0) { printf(T("Telechargement de VolFormat impossible, erreur %lu.\n", "Cannot download VolFormat, error %lu.\n"), e); DeleteFileW(file); return 3; }
    /* garde ouvert, sans partage d'ecriture, du controle jusqu'a la fin de l'installation */
    f = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE || !hash_ok(f)) { printf(T("Le fichier telecharge n'est pas celui attendu : VolFormat n'est pas installe.\n", "The downloaded file is not the expected one: VolFormat is not installed.\n")); code = 4; }
    else {
        swprintf(cmd, MAX_PATH + 8, L"\"%ls\" /S", file);
        if (!CreateProcessW(file, cmd, NULL, NULL, FALSE, 0, NULL, argv[1], &si, &pi)) printf(T("Lancement impossible, erreur %lu.\n", "Cannot start it, error %lu.\n"), GetLastError());
        else {
            if (WaitForSingleObject(pi.hProcess, 180000) == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code); else code = 5;
            CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
            printf(T("Installation de VolFormat terminee, code %lu.\n", "VolFormat setup finished, code %lu.\n"), code);
        }
    }
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    DeleteFileW(file);
    if (!code && !installed()) code = 6;
    return (int)code;
}
