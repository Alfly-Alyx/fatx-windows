/* Disque arrache, ou qui refuse des ecritures, pendant des operations au hasard : le driver ne doit ni planter,
   ni garder de memoire, et le volume doit rester valide.
   Une graine sur deux a le reglage « Suppression rapide ».
   Usage : arrache image secteur graine nombre [mode, + 10 pour reecrire un volume sans le verrouiller]   (image d'un disque entier, table PARTINFO, version du driver avec ecriture) */
#include "fakent.h"
#include "../../core/fatx.h"
__declspec(dllimport) HANDLE __stdcall CreateFileA(const char *, ULONG, ULONG, void *, ULONG, ULONG, HANDLE);
__declspec(dllimport) int __stdcall ReadFile(HANDLE, void *, ULONG, ULONG *, void *);
__declspec(dllimport) int __stdcall GetFileSizeEx(HANDLE, PLARGE_INTEGER);
__declspec(dllimport) char *__stdcall GetCommandLineA(void);
__declspec(dllimport) void __stdcall ExitProcess(unsigned);
__declspec(dllimport) void *__stdcall VirtualAlloc(void *, SIZE_T, ULONG, ULONG);
extern unsigned long strtoul(const char *, char **, int);
NTSTATUS NTAPI VolDriverEntry(PDRIVER_OBJECT, PUNICODE_STRING);
#define CHK(e) do { NTSTATUS s_ = (e); if (!NT_SUCCESS(s_)) die("graine %u, %s : %08x", seed, #e, s_); } while (0)
#define NP 64
static ULONG rs, seed, crossed, refused, ops, lost; static UCHAR b[70000]; static fk_disk d, vol[26]; static ULONG nvol;
static ULONG only; static BOOLEAN sauvage; static ULONG sautes;     /* mode + 10 : volume reecrit sans verrouillage */ static char P[26][NP][400]; static fk_file H[4]; static int dbg;
static ULONG rnd(ULONG n) { rs = rs * 1664525 + 1013904223; return (rs >> 8) % n; }
static ULONG letters(void) { ULONG k, n = 0; for (k = 0; k < 26; k++) if (fk_letters[k].name[0]) n++; return n; }
static void settle(void) { int k; for (k = 0; k < 6; k++) { int n = 0; fk_timers(); while (fk_lazy_write(k)) if (++n > 5000) die("graine %u : cache jamais vide", seed); fk_pump(); } }
static void mountall(void)
{ ULONG k; nvol = 0; for (k = 0; k < 26; k++) if (fk_letters[k].name[0]) { fk_disk *v = &vol[nvol++]; PDEVICE_OBJECT o = fk_device(fk_letters[k].name); if (!o) die("volume absent"); fk_attach(v, o); CHK(fk_mount(v)); } }
static int rd(void *c, uint64_t o, void *p, size_t n) { memcpy(p, d.data + (ULONG_PTR)c + o, n); return 0; }
static int wrt(void *c, uint64_t o, const void *p, size_t n) { return 1; }
static int fl(void *c) { return 0; }
static void *al(void *c, size_t n) { return fk_alloc(n); }
static void re(void *c, void *p) { fk_free(p); }
static void prob(void *c, int code, uint32_t cl, const char *n) { if (code == FATX_P_DUPLICATE) crossed++; else if (code < 100) out("  probleme %d cluster %u %s\n", code, cl, n ? n : ""); }
static ULONG verify(ULONG mode)
{
    ULONG k, bad = 0;
    for (k = 0; k < 14; k++) {
        ULONG *e = (ULONG *)(d.data + 48 + 32 * k); fatx_io io = { 0, rd, wrt, fl, al, re, 0 }; static fatx_vol v; fatx_report r; ULONG c0 = crossed; int x;
        if (!e[4]) continue; io.ctx = (void *)((ULONG_PTR)e[5] * 512); memset(&r, 0, sizeof r); r.on_problem = prob;
        if ((x = fatx_mount(&v, &io, (uint64_t)e[6] * 512, d.sector, 1))) { out("  graine %u, partition %u illisible (%d)\n", seed, k, x); bad++; continue; }
        x = fatx_check(&v, 0, &r); lost += r.lost_clusters; if (x || r.severe > crossed - c0) { out("  graine %u, mode %u, partition %u : %u problemes graves\n", seed, mode, k, r.severe); bad++; } fatx_unmount(&v);
    }
    return bad;
}
/* comme FormatVolume : verrouiller, demonter, reecrire le debut du volume, deverrouiller */
static ULONG formats, dirty;
static void reformat(ULONG j, const UCHAR *ref, BOOLEAN lock)
{
    fk_disk *v = &vol[j]; fk_file f, g; NTSTATUS st; ULONG o, got; ULONG *e = (ULONG *)(ref + 48 + 32 * j); const UCHAR *src = ref + (ULONG_PTR)e[5] * 512;
    st = nt_open(v, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, FILE_NO_INTERMEDIATE_BUFFERING, 0, &f); if (st) return;
    if (lock) {
        st = nt_fsctl(&f, FSCTL_LOCK_VOLUME, 0, 0, 0, 0, &got); if (st) { dirty++; nt_close(&f); return; }
        CHK(nt_fsctl(&f, FSCTL_DISMOUNT_VOLUME, 0, 0, 0, 0, &got));
    }
    for (o = 0; o < 262144 && !d.removed; o += 65536) { memcpy(b, src + o, 65536); st = nt_write(&f, o, b, 65536, TRUE); if (sauvage && st == STATUS_ACCESS_DENIED) { if (seed & 4) memset(b, 0xA5 + seed, 65536); /* une fois sur deux, volume illisible */ memcpy(d.data + (ULONG_PTR)e[5] * 512 + o, b, 65536); sautes++; continue; }     if (st && !d.cut) die("graine %u, ecriture sur le volume : %08x", seed, st); }
    st = nt_flush(&f); if (st && !d.cut) die("graine %u, vidage du volume : %08x", seed, st);
    if (lock) nt_fsctl(&f, FSCTL_UNLOCK_VOLUME, 0, 0, 0, 0, &got); nt_close(&f);
    if (lock && !d.cut) { formats++; CHK(nt_open(v, "\\neuf", FILE_WRITE_DATA, FILE_CREATE, 0, 0, &g)); CHK(nt_write(&g, 0, b, 30000, FALSE)); nt_close(&g); memset(P[j], 0, sizeof P[j]); }
}
static void op(void)
{
    ULONG j = rnd(nvol), k = rnd(16), i = rnd(NP), n, h = rnd(4); fk_disk *v = &vol[j]; char *p = P[j][i], np[400]; fk_file f; NTSTATUS st = 0; FILE_DISPOSITION_INFORMATION di; FILE_END_OF_FILE_INFORMATION ei; static ULONG c; ops++;
    if (k >= 7 && k < 15 && !*p) return;       /* chemin vide : ce serait le volume lui-meme */
    if (k < 7) {
        char *q = rnd(3) ? P[j][rnd(NP)] : ""; ULONG l = (ULONG)strlen(q), m = ++c; if (l > 200) l = 0; memcpy(np, q, l); np[l++] = '\\'; np[l++] = k < 2 ? 'd' : 'f'; for (; m; m /= 10) np[l++] = (char)('0' + m % 10); np[l] = 0;
        st = nt_open(v, np, FILE_READ_DATA | FILE_WRITE_DATA | DELETE, FILE_CREATE, (k < 2 ? FILE_DIRECTORY_FILE : FILE_NON_DIRECTORY_FILE) | (rnd(8) ? 0 : FILE_WRITE_THROUGH), 0, &f);
        if (!st) { strcpy(p, np); if (k >= 2) { ei.EndOfFile.QuadPart = rnd(200000); if (rnd(2)) st = nt_sinfo(&f, FileEndOfFileInformation, &ei, sizeof ei, 0, FALSE); for (n = rnd(4); n && !st; n--) st = nt_write(&f, rnd(3) ? n * 30000 : 0, b, 1 + rnd(60000), FALSE); } if (rnd(6) == 0) st = nt_flush(&f); if (rnd(6) == 0 && !H[h].fo) H[h] = f; else nt_close(&f); }
    } else if (k < 10) { st = nt_open(v, p, FILE_READ_DATA | FILE_WRITE_DATA, rnd(3) ? FILE_OPEN : FILE_OVERWRITE, FILE_NON_DIRECTORY_FILE, 0, &f); if (!st) { BOOLEAN nc = rnd(3) == 0; st = nt_write(&f, rnd(40) * 4096, b, nc ? 4096 * (1 + rnd(15)) : 1 + rnd(65000), nc); nt_close(&f); }
    } else if (k < 11) { st = nt_open(v, p, FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, FILE_NON_DIRECTORY_FILE, 0, &f); if (!st) { ei.EndOfFile.QuadPart = rnd(60000); st = nt_sinfo(&f, FileEndOfFileInformation, &ei, sizeof ei, 0, FALSE); nt_close(&f); }
    } else if (k < 13) { st = nt_open(v, p, DELETE, FILE_OPEN, 0, 0, &f); if (!st) { di.DeleteFile = TRUE; st = nt_sinfo(&f, FileDispositionInformation, &di, sizeof di, 0, FALSE); nt_close(&f); if (!st) *p = 0; }
    } else if (k < 15) { char *q = P[j][rnd(NP)]; ULONG l = (ULONG)strlen(q), m = ++c, z = (ULONG)strlen(p); if (l > 200 || !z || (l >= z && !memcmp(p, q, z))) l = 0; memcpy(np, q, l); np[l++] = '\\'; np[l++] = 'r'; for (; m; m /= 10) np[l++] = (char)('0' + m % 10); np[l] = 0;
        st = nt_open(v, p, DELETE | FILE_READ_ATTRIBUTES, FILE_OPEN, 0, 0, &f); if (!st) { st = nt_rename(v, &f, np, FALSE); nt_close(&f); if (!st) strcpy(p, np); }
    } else if (H[h].fo) { nt_write(&H[h], rnd(100000), b, 1 + rnd(20000), FALSE); if (rnd(2)) nt_close(&H[h]); }
    if (dbg) out("# op %u k %u vol %u %s | %s -> %08x ecritures %u\n", ops, k, j, k < 7 || (k >= 13 && k < 15) ? np : "", p, st, d.writes);
    if (!NT_SUCCESS(st)) refused++;
    if (rnd(6) == 0) fk_lazy_write(rnd(1000)); if (rnd(20) == 0) { fk_timers(); fk_pump(); }
}
/* tout est ecrit et le disque a accepte d'etre vide : apres une coupure et un nouveau montage, chaque fichier doit etre la, avec sa taille.
   Les noms sont releves dans le driver avant la coupure. */
static ULONG kept, gone_files;
static LONGLONG seen(fk_disk *v, const char *p) { fk_file f; FILE_STANDARD_INFORMATION si; if (!*p || nt_open(v, p, FILE_READ_ATTRIBUTES, FILE_OPEN, 0, 0, &f)) return -1; CHK(nt_qinfo(&f, FileStandardInformation, &si, sizeof si, 0)); nt_close(&f); return si.Directory ? -2 : si.EndOfFile.QuadPart; }
static ULONG durable(ULONG mode)
{
    static LONGLONG z[26][NP]; ULONG j, i, k, bad = 0; fk_file f;
    for (i = 0; i < 4; i++) if (H[i].fo) nt_close(&H[i]); d.cut = d.cut_mode = 0; settle(); 
    for (j = 0; j < nvol; j++) for (i = 0; i < NP; i++) z[j][i] = seen(&vol[j], P[j][i]);
    for (j = 0; j < nvol; j++) { CHK(nt_open(&vol[j], seed & 4 ? "" : "\\temoin", FILE_READ_DATA | FILE_WRITE_DATA, seed & 4 ? FILE_OPEN : FILE_OPEN_IF, 0, 0, &f)); if (!(seed & 4)) CHK(nt_write(&f, 0, b, 100, FALSE)); CHK(nt_flush(&f)); nt_close(&f); }
    fk_cache_lose(&d, seed); bad = verify(mode); d.removed = TRUE; fk_removal(&d, 2); fk_pump(); d.removed = FALSE; fk_arrival(&d, L"\\??\\disque0"); fk_pump(); mountall();
    for (j = 0; j < nvol; j++) for (i = k = 0; i < NP; i++) if (z[j][i] != -1) { LONGLONG n = seen(&vol[j], P[j][i]); kept++; if (n != z[j][i]) { gone_files++; if (!k++) out("  graine %u, mode %u, volume %u : %s perdu apres un vidage reussi (%d, avant %d)\n", seed, mode, j, P[j][i], (int)n, (int)z[j][i]); } }
    return bad;
}
void start(void)
{
    char *a = GetCommandLineA(), *p; HANDLE h; LARGE_INTEGER sz; ULONG got, sec, n, k, i, base = 0, bad = 0, cnt[6] = { 0 }; UCHAR *img, *ref; ULONGLONG o; static UNICODE_STRING reg; PDRIVER_OBJECT vd;
    if (*a == '"') { a++; while (*a && *a != '"') a++; if (*a) a++; } while (*a && *a != ' ') a++; while (*a == ' ') a++; for (p = a; *p && *p != ' '; p++) ; *p++ = 0; sec = strtoul(p, &p, 10); seed = strtoul(p, &p, 10); n = strtoul(p, &p, 10); only = strtoul(p, &p, 10); if (only >= 10) { sauvage = TRUE; only -= 10; }
    h = CreateFileA(a, 0x80000000u, 1, 0, 3, 0, 0); if (h == (HANDLE)-1) { out("image illisible\n"); ExitProcess(2); }
    GetFileSizeEx(h, &sz); ref = VirtualAlloc(0, sz.QuadPart, 0x3000, 4); img = VirtualAlloc(0, sz.QuadPart, 0x3000, 4); for (o = 0; o < (ULONGLONG)sz.QuadPart; o += got) if (!ReadFile(h, ref + o, 1 << 20, &got, 0) || !got) break;
    fk_init(); memcpy(img, ref, sz.QuadPart); fk_new_disk(&d, img, sz.QuadPart, sec); vd = fk_alloc(sizeof *vd); fk_arrival(&d, L"\\??\\disque0"); CHK(VolDriverEntry(vd, &reg)); fk_pump();
    for (k = 0; k < n; k++, seed++) {
        ULONG mode, was;
        fk_fixed = seed & 1; d.hotplug = seed >> 1 & 1; dbg = n < 10 && k == n - 1; rs = seed; if (k) { d.removed = FALSE; memcpy(img, ref, sz.QuadPart); fk_arrival(&d, L"\\??\\disque0"); fk_pump(); }
        fk_cache_empty(&d); d.volatile_cache = TRUE; if (!letters()) die("graine %u : aucun volume", seed); memset(P, 0, sizeof P); d.cut = 0; mountall();
        for (i = rnd(60); i; i--) op();
        if (k % 4 == 3) { reformat(rnd(nvol), ref, !sauvage); for (i = rnd(20); i; i--) op(); }
        mode = 1 + rnd(only ? 3 : 5); if (only) mode = only; cnt[mode]++; d.cut_mode = mode; d.cut = d.writes + 1 + rnd(60);
        for (i = 0, was = d.losses; i < 120 && !d.removed; i++) { op(); if (mode > 3 && d.losses != was && i < 100 && rnd(3)) i = 100 + rnd(20); if (mode == 3 && d.writes > d.cut + 40) d.cut_mode = 0; }
        for (i = mode > 3 ? 0 : rnd(10); i; i--) op();
        if (mode != 1 && rnd(2)) { for (i = 0; i < 4; i++) if (H[i].fo) nt_close(&H[i]); settle(); bad += verify(mode); }
        if (dbg) for (i = 0; i < 4; i++) if (H[i].fo) out("# ouvert %S\n", H[i].fo->FileName.Buffer);
        if (mode > 3 && rnd(2)) bad += durable(mode);
        if (mode > 3) fk_cache_lose(&d, seed);        /* coupure de courant : le cache du disque se perd aussi */
        d.removed = TRUE; fk_removal(&d, 2); fk_pump(); if (letters()) die("graine %u : lettre restante", seed);
        for (i = 0; i < 4; i++) if (H[i].fo) { nt_write(&H[i], 0, b, 5000, FALSE); nt_close(&H[i]); } settle(); if (fk_locked_resources()) die("graine %u : ressources prises", seed);
        bad += verify(mode);
        if (k == 3) base = fk_leaks(); if (k > 3 && fk_leaks() > base) fk_dump(), die("graine %u, mode %u : memoire perdue, %u blocs, %u avant", seed, mode, fk_leaks(), base);
    }
    out("%u essais (arrache %u, une ecriture refusee %u, plusieurs refusees %u, ecriture refusee et cache perdu %u, vidage refuse et cache perdu %u ; cache perdu %u fois), %u operations, %u erreurs rendues, %u ecritures differees perdues, %u clusters perdus, %u deplacements interrompus, %u volumes invalides, %u reformatages, %u refuses (fichier ouvert)\n", n, cnt[1], cnt[2], cnt[3], cnt[4], cnt[5], d.losses, ops, refused, fk_lost, lost, crossed, bad, formats, dirty); out("%u fichiers et dossiers retrouves apres un vidage reussi et une coupure, %u perdus\n", kept - gone_files, gone_files); if (sauvage) out("%u ecritures refusees sans verrouillage, faites sous le driver\n", sautes); ExitProcess(!sauvage && bad + gone_files != 0);
}
