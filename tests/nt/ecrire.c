/* Operations d'ecriture au hasard, comparees a un modele, avec le journal de tout ce qui atteint le disque.
   Usage : ecrire image secteur graine nombre sortie
   nombre = 0 : monter et demonter une image existante, avec la reprise de son journal
   sortie.img : image finale ; sortie.log : ecritures (off, taille, donnees ; taille 0 = vidage) ;
   sortie.txt : pour chaque operation, le nombre d'ecritures avant et les chemins touches avec leur nouvel etat. */
#include "fakent.h"
#include <stdarg.h>
#include "../../core/fatx.h"
__declspec(dllimport) HANDLE __stdcall CreateFileA(const char *, ULONG, ULONG, void *, ULONG, ULONG, HANDLE);
__declspec(dllimport) int __stdcall ReadFile(HANDLE, void *, ULONG, ULONG *, void *);
__declspec(dllimport) int __stdcall WriteFile(HANDLE, const void *, ULONG, ULONG *, void *);
__declspec(dllimport) int __stdcall GetFileSizeEx(HANDLE, PLARGE_INTEGER);
__declspec(dllimport) char *__stdcall GetCommandLineA(void);
__declspec(dllimport) void __stdcall ExitProcess(unsigned);
__declspec(dllimport) void *__stdcall VirtualAlloc(void *, SIZE_T, ULONG, ULONG);
extern unsigned long strtoul(const char *, char **, int);
extern int __cdecl _vsnprintf(char *, size_t, const char *, va_list);
#define CHK(e) do { NTSTATUS s_ = (e); if (!NT_SUCCESS(s_)) die("operation %u, %s : %08x", opn, #e, s_); } while (0)
#define MAXN 4000
typedef struct { char path[600]; int dir, used; ULONG seed, size; } node;     /* contenu : gen(seed, position) */
static node N[MAXN]; static ULONG rs, opn; static fk_disk d; static HANDLE txt; static UCHAR b1[70000], b2[70000]; static ULONG cnt[16], full;
static ULONG rnd(ULONG n) { rs = rs * 1664525 + 1013904223; return (rs >> 8) % n; }
static UCHAR gen(ULONG s, ULONG i) { ULONG x = (s + i / 4) * 2654435761u; x ^= x >> 15; return (UCHAR)(x >> 8 * (i & 3)); }
static void fill(UCHAR *b, ULONG s, ULONG o, ULONG n) { ULONG i; for (i = 0; i < n; i++) b[i] = gen(s, o + i); }
static void pf(const char *f, ...) { char s[900]; ULONG g; va_list a; int n; va_start(a, f); n = _vsnprintf(s, sizeof s - 1, f, a); va_end(a); WriteFile(txt, s, n, &g, 0); }
static void note(node *n, const char *path) { if (!n) pf("- %s\n", path); else if (n->dir) pf("D %s\n", path); else pf("F %u %u %s\n", n->seed, n->size, path); }
static node *pick(int dir) { ULONG i, k = 0; node *r = 0; for (i = 0; i < MAXN; i++) if (N[i].used && N[i].dir == dir && !rnd(++k)) r = &N[i]; return r; }
static node *find(const char *p) { ULONG i; for (i = 0; i < MAXN; i++) if (N[i].used && !strcmp(N[i].path, p)) return &N[i]; return 0; }
static node *fresh(void) { ULONG i; for (i = 0; i < MAXN; i++) if (!N[i].used) { memset(&N[i], 0, sizeof N[i]); return &N[i]; } die("modele plein"); }
static BOOLEAN under(const char *p, const char *dir) { size_t n = strlen(dir); return !strncmp(p, dir, n) && p[n] == '\\'; }
static int empty(node *n) { ULONG i; for (i = 0; i < MAXN; i++) if (N[i].used && under(N[i].path, n->path)) return 0; return 1; }
static void cat(char *o, const char *a, const char *b) { size_t n = strlen(a); memmove(o, a, n); strcpy(o + n, b); }
static void newname(char *o) { node *p = rnd(4) ? pick(1) : 0; char s[60]; static ULONG c; va_list v = 0; ULONG k, n; if (p && strlen(p->path) > 200) p = 0;
    s[0] = '\\'; s[1] = 'n'; for (n = ++c, k = 2; n; n /= 10) s[k++] = (char)('0' + n % 10); if (rnd(8) == 0) while (k < 43) s[k++] = 'z'; s[k] = 0; cat(o, p ? p->path : "", s); }
static NTSTATUS put(fk_file *f, ULONG seed, ULONG from, ULONG to, BOOLEAN nc)
{ ULONG o, n; NTSTATUS st; for (o = from; o < to; o += n) { n = nc ? 65536 : 1 + rnd(65000); if (n > to - o) n = nc ? (to - o + 4095) & ~4095u : to - o; fill(b1, seed, o, n); st = nt_write(f, o, b1, n, nc); if (!NT_SUCCESS(st)) return st; if (rnd(6) == 0) fk_lazy_write(rnd(1000)); } return 0; }
static ULONG size(void) { switch (rnd(8)) { case 0: return 0; case 1: return 1 + rnd(600); case 2: return 1 + rnd(400000); case 3: return 16384 * rnd(6); default: return 1 + rnd(50000); } }
static void check(node *n)
{
    fk_file f; FILE_STANDARD_INFORMATION si; ULONG o = 0, got; NTSTATUS st;
    CHK(nt_open(&d, n->path, FILE_READ_DATA, FILE_OPEN, FILE_NON_DIRECTORY_FILE, 0, &f)); CHK(nt_qinfo(&f, FileStandardInformation, &si, sizeof si, 0));
    if (si.EndOfFile.QuadPart != n->size) die("operation %u, taille de %s : %llu au lieu de %u", opn, n->path, si.EndOfFile.QuadPart, n->size);
    while (o < n->size) { st = nt_read(&f, o, b1, sizeof b1, FALSE, &got); CHK(st); fill(b2, n->seed, o, got); if (memcmp(b1, b2, got)) die("operation %u, contenu de %s vers %u", opn, n->path, o); o += got; if (!got) die("lecture courte"); }
    nt_close(&f);
}
static ULONG count(const char *path)
{
    fk_file f; NTSTATUS st; ULONG got, c = 0; UCHAR *buf = fk_alloc(1000); BOOLEAN first = TRUE; char *sub = fk_alloc(700);
    CHK(nt_open(&d, *path ? path : "\\", FILE_LIST_DIRECTORY, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &f));
    while ((st = nt_dir(&f, first ? "*" : 0, FALSE, buf, 1000, &got)) == 0) { PFILE_ID_BOTH_DIR_INFORMATION e = (PVOID)buf; first = FALSE;
        for (;;) { ULONG n = (ULONG)strlen(path), k; node *m; memcpy(sub, path, n); sub[n++] = '\\'; for (k = 0; k < e->FileNameLength / 2; k++) sub[n++] = (char)e->FileName[k]; sub[n] = 0;
            m = find(sub); if (!m) die("operation %u, en trop : %s", opn, sub); if (m->dir != !!(e->FileAttributes & 16)) die("type de %s", sub); if (!m->dir && e->EndOfFile.QuadPart != m->size) die("taille dans le dossier pour %s : %llu, %u", sub, e->EndOfFile.QuadPart, m->size);
            c++; if (m->dir) c += count(sub); if (!e->NextEntryOffset) break; e = (PVOID)((PUCHAR)e + e->NextEntryOffset); } }
    if (st != STATUS_NO_MORE_FILES && st != STATUS_NO_SUCH_FILE) die("parcours de %s : %08x", path, st); nt_close(&f); fk_free(buf); fk_free(sub); return c;
}
static void verify(void) { ULONG i, n = 0, c; for (i = 0; i < MAXN; i++) if (N[i].used) { n++; if (!N[i].dir) check(&N[i]); } c = count(""); if (c != n) die("operation %u : %u elements vus, %u attendus", opn, c, n); }
static void op(void)
{
    ULONG k = rnd(24), z; node *n, *m, *t; char np[600]; fk_file f; NTSTATUS st; FILE_DISPOSITION_INFORMATION di; FILE_END_OF_FILE_INFORMATION ei; ULONG i; BOOLEAN nc;
    pf("O %u %u\n", opn, d.nw);
    if (k < 7) {            /* nouveau fichier, parfois avec la taille annoncee avant les donnees comme l'Explorateur */
        cnt[0]++; newname(np); n = fresh(); strcpy(n->path, np); n->seed = rs; n->size = size(); nc = rnd(5) == 0; note(n, np);
        st = nt_open(&d, np, FILE_WRITE_DATA | FILE_READ_DATA, FILE_CREATE, FILE_NON_DIRECTORY_FILE | (nc ? FILE_NO_INTERMEDIATE_BUFFERING : 0) | (rnd(9) == 0 ? FILE_WRITE_THROUGH : 0), 0, &f);
        if (st == STATUS_DISK_FULL || st == STATUS_CANNOT_MAKE) { full++; note(0, np); return; } CHK(st); n->used = 1;
        ei.EndOfFile.QuadPart = n->size; st = 0; if (rnd(2)) st = nt_sinfo(&f, FileEndOfFileInformation, &ei, sizeof ei, 0, FALSE);
        if (!st) st = put(&f, n->seed, 0, n->size, nc); if (!st && nc) st = nt_sinfo(&f, FileEndOfFileInformation, &ei, sizeof ei, 0, FALSE);
        if (st) { if (st != STATUS_DISK_FULL) die("operation %u, ecriture : %08x", opn, st); full++; di.DeleteFile = TRUE; CHK(nt_sinfo(&f, FileDispositionInformation, &di, sizeof di, 0, FALSE)); nt_close(&f); n->used = 0; note(0, np); return; }
        if (rnd(6) == 0) CHK(nt_flush(&f)); nt_close(&f);
    } else if (k < 10) {    /* ajout a la fin */
        cnt[1]++; if (!(n = pick(0))) return; z = n->size; n->size += size(); note(n, n->path); CHK(nt_open(&d, n->path, FILE_WRITE_DATA | FILE_READ_DATA, FILE_OPEN, 0, 0, &f)); st = put(&f, n->seed, z, n->size, FALSE);
        if (st) { if (st != STATUS_DISK_FULL) die("operation %u, ajout : %08x", opn, st); full++; ei.EndOfFile.QuadPart = n->size = z; CHK(nt_sinfo(&f, FileEndOfFileInformation, &ei, sizeof ei, 0, FALSE)); note(n, n->path); }
        nt_close(&f);
    } else if (k < 11) {    /* raccourcir */
        cnt[2]++; if (!(n = pick(0))) return; n->size = n->size ? rnd(n->size) : 0; note(n, n->path); ei.EndOfFile.QuadPart = n->size; CHK(nt_open(&d, n->path, FILE_WRITE_DATA, FILE_OPEN, 0, 0, &f)); CHK(nt_sinfo(&f, FileEndOfFileInformation, &ei, sizeof ei, 0, FALSE)); nt_close(&f);
    } else if (k < 13) {    /* remplacer le contenu */
        cnt[3]++; if (!(n = pick(0))) return; n->seed = rs; z = size(); n->size = min(z, max(n->size, 1000)); note(n, n->path); st = nt_open(&d, n->path, FILE_WRITE_DATA | FILE_READ_DATA, rnd(2) ? FILE_OVERWRITE_IF : FILE_SUPERSEDE, 0, 0, &f); CHK(st);
        st = put(&f, n->seed, 0, n->size, FALSE); if (st == STATUS_DISK_FULL) { full++; ei.EndOfFile.QuadPart = n->size = 0; CHK(nt_sinfo(&f, FileEndOfFileInformation, &ei, sizeof ei, 0, FALSE)); note(n, n->path); } else CHK(st); nt_close(&f);
    } else if (k < 16) {    /* supprimer */
        cnt[4]++; n = pick(rnd(4) == 0); if (!n || (n->dir && !empty(n))) return; note(0, n->path); CHK(nt_open(&d, n->path, DELETE, FILE_OPEN, n->dir ? FILE_DIRECTORY_FILE : 0, 0, &f)); di.DeleteFile = TRUE; CHK(nt_sinfo(&f, FileDispositionInformation, &di, sizeof di, 0, FALSE)); nt_close(&f); n->used = 0;
    } else if (k < 18) {    /* nouveau dossier */
        cnt[5]++; newname(np); n = fresh(); strcpy(n->path, np); n->dir = 1; note(n, np); st = nt_open(&d, np, FILE_LIST_DIRECTORY, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f); if (st == STATUS_DISK_FULL || st == STATUS_CANNOT_MAKE) { full++; note(0, np); return; } CHK(st); n->used = 1; nt_close(&f);
    } else if (k < 21) {    /* renommer ou deplacer */
        cnt[6]++; n = pick(rnd(3) == 0); if (!n) return; newname(np); if (n->dir && (under(np, n->path))) return;
        CHK(nt_open(&d, n->path, DELETE | FILE_READ_ATTRIBUTES, FILE_OPEN, 0, 0, &f)); { ULONG l = (ULONG)strlen(n->path); char old[600]; strcpy(old, n->path);
          pf("M %s\t%s\n", old, np); st = nt_rename(&d, &f, np, FALSE); if (st == STATUS_DISK_FULL || st == STATUS_CANNOT_MAKE) { full++; pf("M %s\t%s\n", np, old); nt_close(&f); return; } CHK(st); nt_close(&f);
          for (i = 0; i < MAXN; i++) if (N[i].used && (&N[i] == n || under(N[i].path, old))) { char q[600]; cat(q, np, N[i].path + l); strcpy(N[i].path, q); } }
    } else if (k < 23) {    /* remplacer un autre fichier par renommage */
        cnt[7]++; n = pick(0); m = pick(0); if (!n || !m || n == m) return; pf("R %s\t%s\n", n->path, m->path); CHK(nt_open(&d, n->path, DELETE | FILE_READ_ATTRIBUTES, FILE_OPEN, 0, 0, &f)); st = nt_rename(&d, &f, m->path, TRUE); CHK(st); nt_close(&f); strcpy(np, m->path); m->used = 0; strcpy(n->path, np);
    } else { cnt[8]++; fk_timers(); fk_pump(); fk_lazy_write(rnd(1000)); }
    if (rnd(10) == 0) { fk_timers(); fk_pump(); } if (rnd(4) == 0) fk_lazy_write(rnd(1000)); if (rnd(20) == 0 && (t = pick(0))) check(t);
}
/* espace libre annonce par le driver, compare a la table sur le disque */
static void space(void)
{
    static fatx_geom g; static ULONG spc; FILE_FS_SIZE_INFORMATION fs; fk_file f; ULONG i, n = 0; UCHAR *t = d.data + 4096;
    if (!spc) { spc = *(ULONG *)(d.data + 8); if (d.data[0] == 'X') spc = _byteswap_ulong(spc); if (fatx_geometry(d.size, d.sector, spc, &g)) die("geometrie"); }
    for (i = 1; i <= g.clusters; i++) if (g.entry_size == 2 ? !((USHORT *)t)[i] : !((ULONG *)t)[i]) n++;
    CHK(nt_open(&d, "\\", FILE_READ_ATTRIBUTES, FILE_OPEN, 0, 0, &f)); CHK(nt_qvol(&f, FileFsSizeInformation, &fs, sizeof fs, 0)); nt_close(&f);
    if (fs.AvailableAllocationUnits.QuadPart != n) die("operation %u : %u clusters libres annonces, %u sur le disque", opn, (ULONG)fs.AvailableAllocationUnits.QuadPart, n);
}
static HANDLE create(const char *o, const char *x) { char s[600]; HANDLE h; cat(s, o, x); h = CreateFileA(s, 0x40000000u, 1, 0, 2, 0, 0); if (h == (HANDLE)-1) die("creation de %s", s); return h; }
void start(void)
{
    char *a = GetCommandLineA(), *v[6], *p; int c = 0; HANDLE h; LARGE_INTEGER sz; ULONG got, i, tot; UCHAR *img; ULONGLONG o; NTSTATUS st;
    if (*a == '"') { a++; while (*a && *a != '"') a++; if (*a) a++; } while (*a && *a != ' ') a++;
    while (c < 5) { while (*a == ' ') a++; v[c++] = a; while (*a && *a != ' ') a++; if (*a) *a++ = 0; }
    h = CreateFileA(v[0], 0x80000000u, 1, 0, 3, 0, 0); if (h == (HANDLE)-1) die("image illisible"); GetFileSizeEx(h, &sz); img = VirtualAlloc(0, sz.QuadPart, 0x3000, 4); for (o = 0; o < (ULONGLONG)sz.QuadPart; o += got) if (!ReadFile(h, img + o, 1 << 20, &got, 0) || !got) break;
    rs = strtoul(v[2], 0, 10); tot = strtoul(v[3], 0, 10); txt = create(v[4], ".txt");
    fk_init(); fk_new_disk(&d, img, sz.QuadPart, strtoul(v[1], 0, 10)); d.log = TRUE; CHK(fk_mount(&d));
    for (opn = 0; opn < tot; opn++) { op(); space(); if (opn % 100 == 99) verify(); if (fk_locked_resources()) die("operation %u : ressources prises", opn); }
    if (tot) verify(); fk_timers(); fk_pump(); for (i = 0; i < 200 && fk_lazy_write(i); i++) ; fk_timers(); fk_pump(); if (d.nw && d.w[d.nw - 1].len) die("cache du disque non vide apres un repos"); pf("O %u %u\n", opn, d.nw);
    h = create(v[4], ".img"); for (o = 0; o < d.size; o += got) if (!WriteFile(h, d.data + o, (ULONG)min(1 << 20, d.size - o), &got, 0)) die("sortie");
    h = create(v[4], ".log"); for (i = 0; i < d.nw; i++) { WriteFile(h, &d.w[i].off, 8, &got, 0); WriteFile(h, &d.w[i].len, 4, &got, 0); if (d.w[i].len) WriteFile(h, d.w[i].data, d.w[i].len, &got, 0); }
    out("%u operations (creer %u ajouter %u raccourcir %u remplacer %u supprimer %u dossier %u deplacer %u echanger %u), disque plein %u, %u ecritures, %u vidages\n", tot, cnt[0], cnt[1], cnt[2], cnt[3], cnt[4], cnt[5], cnt[6], cnt[7], full, d.writes, d.flushes); ExitProcess(0);
}
