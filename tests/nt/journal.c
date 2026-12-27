/* Journal d'evenements : contenu, fichier inaccessible, lignes perdues, rotation, donnees du fichier de vidage.
   Usage : journal image secteur niveau   (image d'un disque entier, comme pour arrache). Ecrit le journal sur la sortie. */
#include "fakent.h"
__declspec(dllimport) HANDLE __stdcall CreateFileA(const char *, ULONG, ULONG, void *, ULONG, ULONG, HANDLE);
__declspec(dllimport) int __stdcall ReadFile(HANDLE, void *, ULONG, ULONG *, void *);
__declspec(dllimport) int __stdcall GetFileSizeEx(HANDLE, PLARGE_INTEGER);
__declspec(dllimport) char *__stdcall GetCommandLineA(void);
__declspec(dllimport) void __stdcall ExitProcess(unsigned);
__declspec(dllimport) void *__stdcall VirtualAlloc(void *, SIZE_T, ULONG, ULONG);
extern unsigned long strtoul(const char *, char **, int);
NTSTATUS NTAPI VolDriverEntry(PDRIVER_OBJECT, PUNICODE_STRING);
VOID __cdecl FatxLogWrite(PCSTR, PCSTR, ...); VOID FatxLogWait(VOID); VOID FatxLogError(PCSTR, PCSTR, NTSTATUS);
#define CHK(e) do { NTSTATUS s_ = (e); if (!NT_SUCCESS(s_)) die("ligne %u : %s : %08x", __LINE__, #e, s_); } while (0)
static UCHAR b[70000];
static ULONG has(const char *w) { ULONG i, c = 0, l = (ULONG)strlen(w); for (i = 0; i + l <= fk_journal_size; i++) if (!memcmp(fk_journal + i, w, l)) c++; return c; }
static void lines(void)      /* chaque ligne est entiere et datee */
{ ULONG i, s = 0; for (i = 0; i < fk_journal_size; i++) if (fk_journal[i] == '\n') { if (i - s < 30 && memcmp(fk_journal + s, "...", 3)) die("ligne trop courte"); if (fk_journal[i - 1] != '\r' || (fk_journal[s] != '2' && fk_journal[s] != '.')) die("ligne coupee vers %u", s); s = i + 1; } if (s != fk_journal_size) die("derniere ligne incomplete"); }
void start(void)
{
    char *a = GetCommandLineA(), *p; HANDLE h; LARGE_INTEGER sz; ULONG got, sec, k, n, r; UCHAR *img; ULONGLONG o; static fk_disk d, vol; fk_file f; static UNICODE_STRING reg; PVOID crash; char x[300];
    if (*a == '"') { a++; while (*a && *a != '"') a++; if (*a) a++; } while (*a && *a != ' ') a++; while (*a == ' ') a++; for (p = a; *p && *p != ' '; p++) ; *p++ = 0; sec = strtoul(p, &p, 10); fk_journal_level = strtoul(p, 0, 10);
    h = CreateFileA(a, 0x80000000u, 1, 0, 3, 0, 0); if (h == (HANDLE)-1) { out("image illisible\n"); ExitProcess(2); }
    GetFileSizeEx(h, &sz); img = VirtualAlloc(0, sz.QuadPart, 0x3000, 4); for (o = 0; o < (ULONGLONG)sz.QuadPart; o += got) if (!ReadFile(h, img + o, 1 << 20, &got, 0) || !got) break;
    fk_init(); if (!fk_journal_level) { if (fk_journal_size || fk_crash_data(&crash)) die("journal ecrit au niveau 0"); out("niveau 0 : rien\n"); ExitProcess(0); }
    if (!has("chargement du systeme de fichiers")) die("chargement non note avant la fin de DriverEntry");
    fk_new_disk(&d, img, sz.QuadPart, sec); fk_arrival(&d, L"\\??\\disque0"); CHK(VolDriverEntry(fk_alloc(sizeof(DRIVER_OBJECT)), &reg)); fk_pump();
    for (k = 0; k < 26 && !fk_letters[k].name[0]; k++) ; fk_attach(&vol, fk_device(fk_letters[k].name)); CHK(fk_mount(&vol)); fk_pump();
    CHK(nt_open(&vol, "\\secret.txt", FILE_WRITE_DATA, FILE_OPEN_IF, 0, 0, &f)); memset(b, 'S', 5000); CHK(nt_write(&f, 0, b, 5000, FALSE));
    d.cut_mode = 3; d.cut = d.writes + 1; nt_flush(&f); for (k = 0; k < 100; k++) FatxLogError("essai", "rafale", STATUS_DEVICE_DATA_ERROR);
    fk_pump(); d.removed = TRUE; fk_removal(&d, 2); fk_pump(); nt_close(&f); fk_timers(); fk_pump(); FatxLogWait(); lines();
    if (!has("montage du volume") || !has("montage : 00000000") || !has("disque arrache") || !has("libere") || !has("lettre")) die("evenement absent");
    if (has("SSSS")) die("contenu de fichier dans le journal"); if (!!has("secret") != (fk_journal_level > 1)) die("nom de fichier au niveau %u", fk_journal_level);
    if (has("rafale") > 40) die("erreurs non limitees : %u", has("rafale")); out("%.*s", (int)min(fk_journal_size, 6000), fk_journal);
    /* ligne trop longue, puis fichier inaccessible : rien ne bloque, et les dernieres lignes arrivent ensuite */
    memset(x, 'L', 299); x[299] = 0; FatxLogWrite("essai", "%s%s%s", x, x, x); fk_pump(); lines();
    n = fk_journal_size; fk_journal_fail = TRUE; for (k = 0; k < 3000; k++) FatxLogWrite("essai", "ligne %u", k); FatxLogWait(); if (fk_journal_size != n) die("ecrit malgre l'echec");
    fk_journal_fail = FALSE; FatxLogWrite("essai", "retour"); fk_pump(); lines(); if (!has("lignes perdues") || !has("ligne 2999\r") || !has("retour")) die("reprise du journal");
    r = fk_journal_renames; for (k = 0; k < 60000 && fk_journal_renames == r; k++) { FatxLogWrite("essai", "remplissage %u", k); fk_pump(); } if (fk_journal_renames != r + 1) die("pas de rotation"); 
    FatxLogWrite("essai", "derniere ligne avant l'ecran bleu"); n = fk_crash_data(&crash); { ULONG i, ok = 0; UCHAR *c = crash; if (n < 60000 || memcmp(c, "OPENFATX-LOG-1", 14)) die("donnees de vidage"); for (i = 0; i + 14 < n; i++) if (!memcmp(c + i, "derniere ligne", 14)) ok++; if (!ok) die("derniere ligne absente du vidage"); }
    out("\n%u ecritures du journal, rotation, reprise et vidage corrects\n", fk_journal_writes); ExitProcess(0);
}
