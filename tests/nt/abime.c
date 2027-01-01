/* Images abimees et disque arrache pendant la lecture : le driver doit rendre une erreur, jamais planter.
   Un essai sur huit coupe la chaine de la racine : le volume est alors monte, et rien n'est ecrit.
   Usage : abime image secteur graine nombre [1 : driver avec ecriture] */
#include "fakent.h"
__declspec(dllimport) HANDLE __stdcall CreateFileA(const char *, ULONG, ULONG, void *, ULONG, ULONG, HANDLE);
__declspec(dllimport) int __stdcall ReadFile(HANDLE, void *, ULONG, ULONG *, void *);
__declspec(dllimport) int __stdcall GetFileSizeEx(HANDLE, PLARGE_INTEGER);
__declspec(dllimport) char *__stdcall GetCommandLineA(void);
__declspec(dllimport) void __stdcall ExitProcess(unsigned);
__declspec(dllimport) void *__stdcall VirtualAlloc(void *, SIZE_T, ULONG, ULONG);
extern unsigned long strtoul(const char *, char **, int);
static ULONG rs; static ULONG rnd(ULONG n) { rs = rs * 1664525 + 1013904223; return (rs >> 8) % n; }
static UCHAR b1[70000]; static ULONG nf, nd, ne, left, cut; static fk_disk *D;
static void tick(void) { if (cut && !--cut) { if (rnd(2)) D->removed = TRUE; else D->fail_reads = TRUE; } if (!rnd(40)) { fk_timers(); fk_lazy_write(rnd(1000)); } }
static void walk(const char *path, int depth)
{
    fk_file f; NTSTATUS st; ULONG got; UCHAR *buf = fk_alloc(1000); BOOLEAN first = TRUE; char *sub = fk_alloc(4096); ULONG err = 0;
    tick(); st = nt_open(D, *path ? path : "\\", FILE_LIST_DIRECTORY, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &f); if (!NT_SUCCESS(st)) { ne++; goto end; }
    while (left && err < 3) {
        PFILE_ID_BOTH_DIR_INFORMATION e = (PVOID)buf; left--; tick(); st = nt_dir(&f, first ? "*" : 0, FALSE, buf, 1000, &got); first = FALSE;
        if (st == STATUS_NO_MORE_FILES || st == STATUS_NO_SUCH_FILE) break; if (st) { ne++; err++; continue; }
        for (; left; left--) {
            ULONG n = (ULONG)strlen(path), k; memcpy(sub, path, n); sub[n++] = '\\'; for (k = 0; k < e->FileNameLength / 2; k++) sub[n++] = (char)e->FileName[k]; sub[n] = 0;
            if (e->FileAttributes & FILE_ATTRIBUTE_DIRECTORY) { nd++; if (depth < 6) walk(sub, depth + 1); }
            else { fk_file g; ULONG i; nf++; tick(); st = nt_open(D, sub, FILE_READ_DATA, FILE_OPEN, FILE_NON_DIRECTORY_FILE, 0, &g);
                if (!NT_SUCCESS(st)) ne++; else { for (i = 0; i < 4; i++) { tick(); st = nt_read(&g, i == 3 ? (ULONGLONG)rnd(1 << 30) & ~4095u : i * 65536ull, b1, 65536, (BOOLEAN)(rnd(3) == 0), &got); if (st && st != STATUS_END_OF_FILE) ne++; } nt_close(&g); } }
            if (!e->NextEntryOffset) break; e = (PVOID)((PUCHAR)e + e->NextEntryOffset);
        }
    }
    nt_close(&f);
end: fk_free(buf); fk_free(sub);
}
void start(void)
{
    char *a = GetCommandLineA(), *p; HANDLE h; LARGE_INTEGER sz; ULONG got, sec, seed, n, k, rw, root, wide, mounted = 0, roots = 0; UCHAR *img, *ref; ULONGLONG o, meta;
    if (*a == '"') { a++; while (*a && *a != '"') a++; if (*a) a++; } while (*a && *a != ' ') a++; while (*a == ' ') a++; for (p = a; *p && *p != ' '; p++) ; *p++ = 0; sec = strtoul(p, &p, 10); seed = strtoul(p, &p, 10); n = strtoul(p, &p, 10); rw = strtoul(p, &p, 10);
    h = CreateFileA(a, 0x80000000u, 1, 0, 3, 0, 0); if (h == (HANDLE)-1) { out("image illisible\n"); ExitProcess(2); }
    GetFileSizeEx(h, &sz); ref = VirtualAlloc(0, sz.QuadPart, 0x3000, 4); img = VirtualAlloc(0, sz.QuadPart, 0x3000, 4); for (o = 0; o < (ULONGLONG)sz.QuadPart; o += got) if (!ReadFile(h, ref + o, 1 << 20, &got, 0) || !got) break;
    for (meta = sz.QuadPart; meta && !ref[meta - 1]; meta--) ; if (meta > 200000) meta = 200000;
    wide = sz.QuadPart / (*(ULONG *)(ref + 8) == 0x20 || *ref == 'X' ? 16384 : *(ULONG *)(ref + 8) * 512) < 0xFFF0 ? 2 : 4; fk_init();
    for (k = 0; k < n; k++) {
        static fk_disk disks[2000]; NTSTATUS st; ULONG m;
#define d disks[k % 2000]   /* l'ancien volume existe encore, sans son disque */
        rs = seed + k; D = &d; memcpy(img, ref, sz.QuadPart); left = 400; cut = rnd(3) ? 0 : 1 + rnd(150);
        m = rnd(5) ? 1 + rnd(40) : 0;
        while (m--) { ULONG at = rnd(60) ? 0x1000 + rnd((ULONG)meta - 0x1000) : rnd(16), w = 1 + rnd(4), v = rnd(4), x; for (x = 0; x < w; x++) img[at + x] = v == 0 ? 0xFF : v == 1 ? 0 : (UCHAR)rnd(256); }
        root = !rnd(8); if (root) { memcpy(img, ref, sz.QuadPart); memset(img + 0x1000 + wide, rnd(2) ? 0 : 0x7A, wide); m = 0; }
        fk_new_disk(&d, img, sz.QuadPart, sec); st = fk_mount(&d); if (fk_trace) out("%u : montage %08x\n", seed + k, st);
        if (!st) { mounted++; walk("", 0); } for (m = 0; m < 4; m++) { fk_timers(); while (fk_lazy_write(k)) ; }
        if (root) { roots++; if (st) die("graine %u : racine coupee, montage %08x", seed + k, st); } if (d.writes && (root || !rw)) die("graine %u : ecriture sur le disque", seed + k); if (fk_locked_resources()) die("graine %u : %u ressources prises", seed + k, fk_locked_resources()); d.removed = TRUE;
#undef d
    }
    out("%u essais, %u montes, %u fichiers, %u dossiers, %u erreurs rendues, %u racines coupees\n", n, mounted, nf, nd, ne, roots); ExitProcess(0);
}
