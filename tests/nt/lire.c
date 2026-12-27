/* Monte une image, parcourt tout et affiche : chemin, taille, attributs, date, somme du contenu. */
#include "fakent.h"
__declspec(dllimport) HANDLE __stdcall CreateFileA(const char *, ULONG, ULONG, void *, ULONG, ULONG, HANDLE);
__declspec(dllimport) int __stdcall ReadFile(HANDLE, void *, ULONG, ULONG *, void *);
__declspec(dllimport) int __stdcall GetFileSizeEx(HANDLE, PLARGE_INTEGER);
__declspec(dllimport) char *__stdcall GetCommandLineA(void);
__declspec(dllimport) void __stdcall ExitProcess(unsigned);
__declspec(dllimport) void *__stdcall VirtualAlloc(void *, SIZE_T, ULONG, ULONG);
extern unsigned long strtoul(const char *, char **, int);
#define CHK(e) do { NTSTATUS s_ = (e); if (!NT_SUCCESS(s_)) die("%s : %08x", #e, s_); } while (0)
static UCHAR b1[70000], b2[70000]; static ULONG nf, nd;
static ULONG crc(ULONG c, const UCHAR *p, ULONG n) { while (n--) { int k; c ^= *p++; for (k = 0; k < 8; k++) c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0); } return c; }
static void walk(fk_disk *d, const char *path)
{
    fk_file f; NTSTATUS st; ULONG got; UCHAR *buf = fk_alloc(1000); BOOLEAN first = TRUE; char *sub = fk_alloc(4096);
    CHK(nt_open(d, *path ? path : "\\", FILE_LIST_DIRECTORY, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &f));
    while ((st = nt_dir(&f, first ? "*" : 0, FALSE, buf, 1000, &got)) == 0) {
        PFILE_ID_BOTH_DIR_INFORMATION e = (PVOID)buf; first = FALSE;
        for (;;) {
            ULONG n = (ULONG)strlen(path), k; TIME_FIELDS t; LARGE_INTEGER l;
            memcpy(sub, path, n); sub[n++] = '\\'; for (k = 0; k < e->FileNameLength / 2; k++) sub[n++] = (char)e->FileName[k]; sub[n] = 0;
            if (e->ShortNameLength) die("nom court rendu pour %s", sub);
            ExSystemTimeToLocalTime(&e->LastWriteTime, &l); RtlTimeToTimeFields(&l, &t);
            if (e->FileAttributes & FILE_ATTRIBUTE_DIRECTORY) { nd++; out("%s\\ 0 %02x %04d-%02d-%02d %02d:%02d:%02d\n", sub, e->FileAttributes, t.Year, t.Month, t.Day, t.Hour, t.Minute, t.Second); walk(d, sub); }
            else {
                fk_file g; ULONGLONG o = 0; ULONG c = ~0u, c2 = ~0u; FILE_STANDARD_INFORMATION si; nf++;
                CHK(nt_open(d, sub, FILE_READ_DATA, FILE_OPEN, FILE_NON_DIRECTORY_FILE, 0, &g)); CHK(nt_qinfo(&g, FileStandardInformation, &si, sizeof si, 0));
                if (si.EndOfFile.QuadPart != e->EndOfFile.QuadPart) die("tailles differentes pour %s", sub);
                for (;;) { ULONG want = 1 + (ULONG)(o * 7919 % 60000); st = nt_read(&g, o, b1, want, FALSE, &got); if (st == STATUS_END_OF_FILE || !got) break; CHK(st); c = crc(c, b1, got); o += got; }
                if (o != (ULONGLONG)si.EndOfFile.QuadPart) die("lu %llu octets sur %llu pour %s", o, si.EndOfFile.QuadPart, sub);
                nt_close(&g);
                CHK(nt_open(d, sub, FILE_READ_DATA, FILE_OPEN, FILE_NON_DIRECTORY_FILE | FILE_NO_INTERMEDIATE_BUFFERING, 0, &g));
                for (o = 0;; ) { st = nt_read(&g, o, b2, 16 * 4096, TRUE, &got); if (st == STATUS_END_OF_FILE || !got) break; CHK(st); c2 = crc(c2, b2, got); o += got; }
                nt_close(&g); if (c != c2) die("lecture directe differente pour %s", sub);
                out("%s %u %02x %04d-%02d-%02d %02d:%02d:%02d %08x\n", sub, (ULONG)si.EndOfFile.QuadPart, e->FileAttributes, t.Year, t.Month, t.Day, t.Hour, t.Minute, t.Second, ~c);
            }
            if (!e->NextEntryOffset) break; e = (PVOID)((PUCHAR)e + e->NextEntryOffset);
        }
    }
    if (st != STATUS_NO_MORE_FILES && st != STATUS_NO_SUCH_FILE) die("parcours de %s : %08x", path, st);
    nt_close(&f); fk_free(buf); fk_free(sub);
}
void start(void)
{
    char *a = GetCommandLineA(), *p; HANDLE h; LARGE_INTEGER sz; ULONG got, sec = 512; UCHAR *img; ULONGLONG o; static fk_disk d; NTSTATUS st; fk_file f;
    if (*a == '"') { a++; while (*a && *a != '"') a++; if (*a) a++; } while (*a && *a != ' ') a++; while (*a == ' ') a++; for (p = a; *p && *p != ' '; p++) ; if (*p) { *p++ = 0; sec = strtoul(p, 0, 10); }
    h = CreateFileA(a, 0x80000000u, 1, 0, 3, 0, 0); if (h == (HANDLE)-1) { out("image illisible : %s\n", a); ExitProcess(2); }
    GetFileSizeEx(h, &sz); img = VirtualAlloc(0, sz.QuadPart, 0x3000, 4); for (o = 0; o < (ULONGLONG)sz.QuadPart; o += got) if (!ReadFile(h, img + o, 1 << 20, &got, 0) || !got) break;
    fk_init(); fk_new_disk(&d, img, sz.QuadPart, sec); st = fk_mount(&d); if (st) { out("montage refuse : %08x\n", st); ExitProcess(1); }
    { struct { FILE_FS_ATTRIBUTE_INFORMATION i; WCHAR x[32]; } fa; FILE_FS_SIZE_INFORMATION fs; ULONG vb[64]; PFILE_FS_VOLUME_INFORMATION fv = (PVOID)vb;
      CHK(nt_open(&d, "\\", FILE_READ_ATTRIBUTES, FILE_OPEN, 0, 0, &f)); CHK(nt_qvol(&f, FileFsAttributeInformation, &fa, sizeof fa, 0)); CHK(nt_qvol(&f, FileFsSizeInformation, &fs, sizeof fs, 0)); CHK(nt_qvol(&f, FileFsVolumeInformation, fv, sizeof vb, 0));
      out("volume %.*S serie %08X clusters %u libres %u de %u octets, noms %u, options %x\n", fa.i.FileSystemNameLength / 2, fa.i.FileSystemName, fv->VolumeSerialNumber, (ULONG)fs.TotalAllocationUnits.QuadPart, (ULONG)fs.AvailableAllocationUnits.QuadPart, fs.SectorsPerAllocationUnit * fs.BytesPerSector, fa.i.MaximumComponentNameLength, fa.i.FileSystemAttributes); nt_close(&f); }
    walk(&d, "");
    /* tout doit etre refuse en ecriture */
    out("ressources prises : %u\n", fk_locked_resources());
    fk_trace = TRUE;
    st = nt_open(&d, "\\nouveau.txt", FILE_WRITE_DATA, FILE_CREATE, 0, 0, &f); out("creation : %08x\n", st); if (NT_SUCCESS(st)) die("creation acceptee");
    st = nt_open(&d, "\\absent.txt", FILE_READ_DATA, FILE_OPEN, 0, 0, &f); if (st != STATUS_OBJECT_NAME_NOT_FOUND) die("fichier absent : %08x", st);
    fk_timers(); fk_pump(); while (fk_lazy_write(1)) ;
    if (d.writes) die("%u ecritures sur le disque", d.writes);
    out("dossiers %u fichiers %u lectures %u ecritures %u ressources prises %u\n", nd, nf, d.reads, d.writes, fk_locked_resources()); ExitProcess(0);
}
