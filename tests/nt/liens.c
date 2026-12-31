/* Liens symboliques et jonctions sur un volume FATX, avec le faux noyau.
   Usage : liens image secteur sortie : essaie tout, puis ecrit sortie.img et sortie.log (ecritures du disque, dans l'ordre). */
#include "fakent.h"
#include <string.h>
__declspec(dllimport) unsigned long strtoul(const char *, char **, int);
__declspec(dllimport) char *__stdcall GetCommandLineA(void); __declspec(dllimport) HANDLE __stdcall CreateFileA(const char *, ULONG, ULONG, void *, ULONG, ULONG, HANDLE);
__declspec(dllimport) int __stdcall ReadFile(HANDLE, void *, ULONG, ULONG *, void *); __declspec(dllimport) int __stdcall WriteFile(HANDLE, const void *, ULONG, ULONG *, void *);
__declspec(dllimport) int __stdcall GetFileSizeEx(HANDLE, LARGE_INTEGER *); __declspec(dllimport) void *__stdcall VirtualAlloc(void *, SIZE_T, ULONG, ULONG); __declspec(dllimport) __declspec(noreturn) void __stdcall ExitProcess(ULONG);
#define CHK(x) do { NTSTATUS s_ = (x); if (s_) die("%s:%d : %s : %08x", "liens.c", __LINE__, #x, s_); } while (0)
#define VEUT(x, v) do { NTSTATUS s_ = (x); if (s_ != (NTSTATUS)(v)) die("liens.c:%d : %s : %08x au lieu de %08x", __LINE__, #x, s_, (NTSTATUS)(v)); } while (0)
#define OUI(x) do { if (!(x)) die("liens.c:%d : %s", __LINE__, #x); } while (0)
#define RD FILE_GENERIC_READ
#define RW (FILE_GENERIC_READ | FILE_GENERIC_WRITE | DELETE)
#define ATT (FILE_WRITE_ATTRIBUTES | FILE_READ_ATTRIBUTES | DELETE | SYNCHRONIZE)
static fk_disk d; static union { REPARSE_DATA_BUFFER r; UCHAR b[MAXIMUM_REPARSE_DATA_BUFFER_SIZE]; } R, Q;

static ULONG put(PWCHAR w, const char *s) { ULONG n = 0; while (s[n]) { w[n] = s[n]; n++; } return n * 2; }
static ULONG sym(const char *t, int rel) { ULONG n; memset(&R, 0, sizeof R); R.r.ReparseTag = IO_REPARSE_TAG_SYMLINK; n = put(R.r.SymbolicLinkReparseBuffer.PathBuffer, t); R.r.SymbolicLinkReparseBuffer.SubstituteNameLength = (USHORT)n; R.r.SymbolicLinkReparseBuffer.PrintNameOffset = (USHORT)n; R.r.SymbolicLinkReparseBuffer.Flags = rel; R.r.ReparseDataLength = (USHORT)(12 + n); return n + 20; }
static ULONG jon(const char *t) { ULONG n; memset(&R, 0, sizeof R); R.r.ReparseTag = IO_REPARSE_TAG_MOUNT_POINT; n = put(R.r.MountPointReparseBuffer.PathBuffer, t); R.r.MountPointReparseBuffer.SubstituteNameLength = (USHORT)n; R.r.MountPointReparseBuffer.PrintNameOffset = (USHORT)(n + 2); R.r.ReparseDataLength = (USHORT)(8 + n + 4); return n + 20; }
/* comme CreateSymbolicLink et mklink /J : creation, puis FSCTL_SET_REPARSE_POINT */
static NTSTATUS mk(const char *p, int dir, ULONG n)
{ fk_file f; NTSTATUS s = nt_open(&d, p, ATT, FILE_CREATE, (dir ? FILE_DIRECTORY_FILE : FILE_NON_DIRECTORY_FILE) | FILE_OPEN_REPARSE_POINT, 0, &f); if (s) return s; s = nt_fsctl(&f, FSCTL_SET_REPARSE_POINT, &R, n, 0, 0, 0); nt_close(&f); return s; }
static NTSTATUS put_file(const char *p, const char *t) { fk_file f; NTSTATUS s = nt_open(&d, p, RW, FILE_OVERWRITE_IF, FILE_NON_DIRECTORY_FILE, 0, &f); if (s) return s; s = nt_write(&f, 0, t, (ULONG)strlen(t), 0); nt_close(&f); return s; }
static int has(const char *p, const char *t) { fk_file f; char b[200]; ULONG g = 0; NTSTATUS s = nt_open(&d, p, RD, FILE_OPEN, 0, 0, &f); if (s) { out("  %s : %08x\n", p, s); return 0; } s = nt_read(&f, 0, b, sizeof b, 0, &g); nt_close(&f); return !s && g == strlen(t) && !memcmp(b, t, g); }
static NTSTATUS del(const char *p, ULONG o) { fk_file f; FILE_DISPOSITION_INFORMATION x; NTSTATUS s = nt_open(&d, p, DELETE | SYNCHRONIZE, FILE_OPEN, o | FILE_OPEN_REPARSE_POINT, 0, &f); if (s) return s; x.DeleteFile = 1; s = nt_sinfo(&f, FileDispositionInformation, &x, sizeof x, 0, 0); nt_close(&f); return s; }
/* cherche un nom ; rend le nombre d'elements du dossier */
static ULONG ls(const char *p, ULONG o, const char *name, FILE_ID_BOTH_DIR_INFORMATION *r)
{
    static __declspec(align(8)) UCHAR b[70000]; fk_file f; ULONG n = 0, g, k, first = 1; NTSTATUS s; if (r) memset(r, 0, sizeof *r); CHK(nt_open(&d, p, RD, FILE_OPEN, FILE_DIRECTORY_FILE | o, 0, &f));
    for (;; first = 0) { PFILE_ID_BOTH_DIR_INFORMATION e = (PVOID)b; s = nt_dir(&f, 0, !!first, b, 60000, &g); if (s == STATUS_NO_MORE_FILES || s == STATUS_NO_SUCH_FILE) break; CHK(s);
        for (;;) { n++; for (k = 0; name && k < e->FileNameLength / 2; k++) if (e->FileName[k] != (UCHAR)name[k]) break; if (name && r && k == e->FileNameLength / 2 && !name[k]) *r = *e; if (!e->NextEntryOffset) break; e = (PVOID)((PUCHAR)e + e->NextEntryOffset); } }
    nt_close(&f); return n;
}
/* un dossier vers lui-meme ou vers un de ses sous-dossiers : refus, rien ne change (demande du projet VolFormat, perte vue dans un autre driver) */
static NTSTATUS bouge(const char *a, const char *b, int rep) { fk_file f; NTSTATUS s; CHK(nt_open(&d, a, ATT, FILE_OPEN, FILE_OPEN_REPARSE_POINT, 0, &f)); s = nt_rename(&d, &f, b, (BOOLEAN)rep); nt_close(&f); return s; }
static void calme(void) { int i; fk_timers(); fk_pump(); for (i = 0; i < 200 && fk_lazy_write(i); i++) ; fk_timers(); fk_pump(); }
static void dedans(void)
{
    static const char *const vers[] = { "\\pa\\n", "\\pa\\pb\\n", "\\pa\\pb\\pc\\n", "\\PA\\n", "\\pa\\pa", "\\pa\\pb", "\\pa\\f", "\\pj\\n", "\\pjc\\n", "\\pj\\pb\\n", "\\cible\\pl\\n", "\\pa\\pb\\retour\\n", "\\pa\\un nom bien trop long pour la console, plus de 42 lettres", "\\pa\\accent\351", "\\pa\\pb\\plus+virgule," };
    static const char *const noms[] = { "\\pa", "\\pa\\pb", "\\pa\\pb\\pc" }; ULONG i, k, m, bad = 0, n = 0; fk_file f, g; NTSTATUS s;
    for (i = 0; i < 3; i++) { CHK(nt_open(&d, noms[i], RD, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f)); nt_close(&f); } CHK(put_file("\\pa\\f", "un")); CHK(put_file("\\pa\\pb\\f", "deux")); CHK(put_file("\\pa\\pb\\pc\\f", "trois"));
    CHK(mk("\\pj", 1, jon("\\??\\F:\\pa"))); CHK(mk("\\pjc", 1, jon("\\??\\F:\\pa\\pb\\pc"))); CHK(mk("\\cible\\pl", 1, sym("..\\pa\\pb", 1))); CHK(mk("\\pa\\pb\\retour", 1, sym("..\\..\\pa", 1)));
    for (m = 0; m < 5; m++) for (i = 0; i < sizeof vers / sizeof *vers; i++) for (k = 0; k < 2; k++) {
        /* m : 0 apres un nouveau montage, rien en memoire ; 1 sous-dossiers deja vus ; 2 source ouverte ailleurs ; 3 sous-dossier ouvert ailleurs ; 4 dossier du milieu */
        const char *src = m == 4 ? "\\pa\\pb" : "\\pa"; if (m == 4 && (i == 0 || i == 3 || i == 4 || i == 5 || i == 6 || i == 7 || i == 11 || i == 12 || i == 13)) continue;
        if (m == 0) { fk_file v; CHK(nt_open(&d, "", RD, FILE_OPEN, 0, 0, &v)); CHK(nt_fsctl(&v, FSCTL_LOCK_VOLUME, 0, 0, 0, 0, 0)); CHK(nt_fsctl(&v, FSCTL_DISMOUNT_VOLUME, 0, 0, 0, 0, 0)); nt_close(&v); calme(); CHK(fk_mount(&d)); }
        if (m == 1) OUI(has("\\pa\\pb\\pc\\f", "trois")); if (m == 2) CHK(nt_open(&d, "\\pa", RD, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &g)); if (m == 3) CHK(nt_open(&d, "\\pa\\pb", RD, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &g));
        s = bouge(src, vers[i], k); n++; if (m == 2 || m == 3) nt_close(&g);
        if (s != STATUS_ACCESS_DENIED) { out("  %s vers %s, cas %u : %08x\n", src, vers[i], m, s); bad++; }
        if (!has("\\pa\\f", "un") || !has("\\pa\\pb\\f", "deux") || !has("\\pa\\pb\\pc\\f", "trois")) die("dedans : %s vers %s, cas %u, remplacer %u : dossier perdu (%08x)", src, vers[i], m, k, s);
    }
    if (bad) die("dedans : %u reponses fausses sur %u", bad, n);
    /* deux deplacements croises, tout ouvert d'avance : le second est refuse, dans les deux ordres */
    for (i = 0; i < 2; i++) {
        static const char *const x[] = { "\\xa", "\\xb" }, *const y[] = { "\\xb\\xa", "\\xa\\xb" }, *const z[] = { "\\xb\\xa\\f", "\\xa\\xb\\f" }; fk_file src[2], to[2]; NTSTATUS r[2]; static union { FILE_RENAME_INFORMATION r; UCHAR b[64]; } ri; ULONG o;
        for (k = 0; k < 2; k++) { CHK(nt_open(&d, x[k], RD, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f)); nt_close(&f); } CHK(put_file("\\xa\\f", "a")); CHK(put_file("\\xb\\f", "b")); calme();
        for (k = 0; k < 2; k++) { CHK(nt_open(&d, x[k], ATT, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &src[k])); CHK(nt_open(&d, y[k], FILE_WRITE_DATA | SYNCHRONIZE, FILE_OPEN, (ULONG)SL_OPEN_TARGET_DIRECTORY << 24, 0, &to[k])); }
        for (k = 0; k < 2; k++) { o = k ^ i; memset(&ri, 0, sizeof ri); ri.r.FileNameLength = put(ri.r.FileName, y[o]); r[k] = nt_sinfo(&src[o], FileRenameInformation, &ri, sizeof ri, to[o].fo, 0); }
        if (r[0] || r[1] != STATUS_ACCESS_DENIED) die("deplacements croises : %08x puis %08x", r[0], r[1]);
        for (k = 0; k < 2; k++) { nt_close(&src[k]); nt_close(&to[k]); } calme(); OUI(has(z[i], i ? "b" : "a") && has(i ? "\\xa\\f" : "\\xb\\f", i ? "a" : "b")); CHK(bouge(y[i], x[i], 0)); CHK(del("\\xa\\f", 0)); CHK(del("\\xb\\f", 0)); CHK(del("\\xa", FILE_DIRECTORY_FILE)); CHK(del("\\xb", FILE_DIRECTORY_FILE));
    }
    /* ce qui reste permis : nom qui commence pareil, sortir, descendre a cote, un lien dans sa propre cible */
    CHK(nt_open(&d, "\\pab", RD, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f)); nt_close(&f); CHK(bouge("\\pa", "\\pab\\pa", 0)); OUI(has("\\pab\\pa\\pb\\pc\\f", "trois")); CHK(bouge("\\pab\\pa", "\\pa", 0)); CHK(del("\\pab", FILE_DIRECTORY_FILE));
    CHK(bouge("\\pa\\pb\\pc", "\\pa\\pc", 0)); OUI(has("\\pa\\pc\\f", "trois")); CHK(bouge("\\pa\\pc", "\\pa\\pb\\pc", 0)); CHK(bouge("\\pj", "\\pa\\pj", 0)); OUI(has("\\pa\\pj\\f", "un")); CHK(bouge("\\pa\\pj", "\\pj", 0)); CHK(bouge("\\pa", "\\pA", 0)); CHK(bouge("\\pA", "\\pa", 0)); OUI(has("\\pa\\pb\\pc\\f", "trois"));
    CHK(del("\\pj", FILE_DIRECTORY_FILE)); CHK(del("\\pjc", FILE_DIRECTORY_FILE)); CHK(del("\\cible\\pl", FILE_DIRECTORY_FILE)); CHK(del("\\pa\\pb\\retour", FILE_DIRECTORY_FILE)); CHK(del("\\pa\\f", 0)); CHK(del("\\pa\\pb\\f", 0)); CHK(del("\\pa\\pb\\pc\\f", 0)); for (i = 3; i--; ) CHK(del(noms[i], FILE_DIRECTORY_FILE));
    out("dossier vers lui-meme : %u refus, rien de perdu\n", n);
}
static void state(int again)
{
    FILE_ID_BOTH_DIR_INFORMATION e; fk_file f; ULONG g; FILE_ATTRIBUTE_TAG_INFORMATION t; FILE_STANDARD_INFORMATION si; char b[50];
    OUI(has("\\l1", "bonjour")); OUI(has("\\l2", "bonjour")); OUI(has("\\j\\a.txt", "bonjour")); OUI(has("\\j\\sous\\c.txt", "profond")); OUI(has("\\cible\\rel\\a.txt", "bonjour")); OUI(has("\\cible\\rel\\sous\\c.txt", "profond"));
    ls("\\", 0, "l1", &e); if (!e.EaSize) out("l1 %x %x %u\n", e.FileAttributes, e.EaSize, (ULONG)e.EndOfFile.QuadPart); OUI(e.FileAttributes == (FILE_ATTRIBUTE_REPARSE_POINT | (e.FileAttributes & FILE_ATTRIBUTE_ARCHIVE)) && e.EaSize == IO_REPARSE_TAG_SYMLINK && !e.EndOfFile.QuadPart);
    ls("\\", 0, "j", &e); OUI(e.FileAttributes == (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY) && e.EaSize == IO_REPARSE_TAG_MOUNT_POINT);
    OUI(ls("\\j", FILE_OPEN_REPARSE_POINT, 0, 0) == 0); OUI(ls("\\j", 0, 0, 0) == ls("\\rep", 0, 0, 0));
    CHK(nt_open(&d, "\\l1", RW, FILE_OPEN, FILE_OPEN_REPARSE_POINT, 0, &f)); CHK(nt_qinfo(&f, FileAttributeTagInformation, &t, sizeof t, 0)); OUI(t.ReparseTag == IO_REPARSE_TAG_SYMLINK && t.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
    CHK(nt_qinfo(&f, FileStandardInformation, &si, sizeof si, 0)); OUI(!si.EndOfFile.QuadPart && !si.Directory); VEUT(nt_read(&f, 0, b, 50, 0, &g), STATUS_END_OF_FILE); VEUT(nt_write(&f, 0, "x", 1, 0), STATUS_ACCESS_DENIED);
    { FILE_END_OF_FILE_INFORMATION x; x.EndOfFile.QuadPart = 10; VEUT(nt_sinfo(&f, FileEndOfFileInformation, &x, sizeof x, 0, 0), STATUS_ACCESS_DENIED); x.EndOfFile.QuadPart = 0; VEUT(nt_sinfo(&f, FileAllocationInformation, &x, sizeof x, 0, 0), STATUS_ACCESS_DENIED); }
    sym("rep\\a.txt", 1); CHK(nt_fsctl(&f, FSCTL_GET_REPARSE_POINT, 0, 0, &Q, sizeof Q, &g)); OUI(g == 20 + 18 && !memcmp(&Q, &R, g)); VEUT(nt_fsctl(&f, FSCTL_GET_REPARSE_POINT, 0, 0, &Q, 12, &g), STATUS_BUFFER_OVERFLOW); OUI(g == 12);
    nt_close(&f); VEUT(nt_open(&d, "\\l1", RW, FILE_OVERWRITE_IF, FILE_OPEN_REPARSE_POINT, 0, &f), STATUS_ACCESS_DENIED); VEUT(nt_open(&d, "\\l1", RW, FILE_CREATE, 0, 0, &f), STATUS_OBJECT_NAME_COLLISION); VEUT(nt_open(&d, "\\j", RD, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f), STATUS_OBJECT_NAME_COLLISION);
    CHK(nt_open(&d, "\\rep", RD, FILE_OPEN, FILE_OPEN_REPARSE_POINT, 0, &f)); VEUT(nt_fsctl(&f, FSCTL_GET_REPARSE_POINT, 0, 0, &Q, sizeof Q, &g), STATUS_NOT_A_REPARSE_POINT); nt_close(&f);
}
static HANDLE create(const char *o, const char *x) { char s[600]; HANDLE h; strcpy(s, o); strcpy(s + strlen(s), x); h = CreateFileA(s, 0x40000000u, 1, 0, 2, 0, 0); if (h == (HANDLE)-1) die("creation de %s", s); return h; }
void start(void)
{
    char *a = GetCommandLineA(), *v[4]; int c = 0; HANDLE h; LARGE_INTEGER sz; ULONG got, i, big; UCHAR *img, *copy; ULONGLONG o; fk_file f, g; FILE_BASIC_INFORMATION bi; FILE_ID_BOTH_DIR_INFORMATION e; struct { FILE_FS_ATTRIBUTE_INFORMATION i; WCHAR more[20]; } fa; struct { FILE_LINK_INFORMATION l; WCHAR more[20]; } hl;
    if (*a == '"') { a++; while (*a && *a != '"') a++; if (*a) a++; } while (*a && *a != ' ') a++;
    while (c < 3) { while (*a == ' ') a++; v[c++] = a; while (*a && *a != ' ') a++; if (*a) *a++ = 0; }
    h = CreateFileA(v[0], 0x80000000u, 1, 0, 3, 0, 0); if (h == (HANDLE)-1) die("image illisible"); GetFileSizeEx(h, &sz); img = VirtualAlloc(0, sz.QuadPart, 0x3000, 4); for (o = 0; o < (ULONGLONG)sz.QuadPart; o += got) if (!ReadFile(h, img + o, 1 << 20, &got, 0) || !got) break;
    fk_init(); fk_new_disk(&d, img, sz.QuadPart, strtoul(v[1], 0, 10)); d.log = TRUE; CHK(fk_mount(&d));

    CHK(nt_open(&d, "\\rep", RD, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f)); nt_close(&f); CHK(nt_open(&d, "\\rep\\sous", RD, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f)); nt_close(&f); CHK(nt_open(&d, "\\cible", RD, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f)); nt_close(&f);
    CHK(put_file("\\rep\\a.txt", "bonjour")); CHK(put_file("\\rep\\sous\\c.txt", "profond"));
    CHK(mk("\\l1", 0, sym("rep\\a.txt", 1))); CHK(mk("\\l2", 0, sym("\\??\\F:\\rep\\a.txt", 0))); CHK(mk("\\j", 1, jon("\\??\\F:\\rep"))); CHK(mk("\\cible\\rel", 1, sym("..\\rep", 1)));
    state(0);
    /* ecrire a travers les liens */
    CHK(put_file("\\j\\b.txt", "par la jonction")); OUI(has("\\rep\\b.txt", "par la jonction")); CHK(put_file("\\l1", "change")); OUI(has("\\rep\\a.txt", "change")); CHK(put_file("\\l1", "bonjour"));
    CHK(nt_open(&d, "\\j\\neuf", RD, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f)); nt_close(&f); CHK(del("\\rep\\neuf", FILE_DIRECTORY_FILE)); CHK(del("\\j\\b.txt", 0)); VEUT(nt_open(&d, "\\rep\\b.txt", RD, FILE_OPEN, 0, 0, &f), STATUS_OBJECT_NAME_NOT_FOUND);
    /* deplacer et renommer vers un dossier atteint par un lien : jonction, lien relatif, lien au milieu du chemin ; dossier d'arrivee deja ouvert ou non */
    for (i = 0; i < 2; i++) {
        static const char *to[][2] = { { "\\j\\d1.txt", "\\rep\\d1.txt" }, { "\\cible\\rel\\autre nom.txt", "\\rep\\autre nom.txt" }, { "\\j\\sous\\d3.txt", "\\rep\\sous\\d3.txt" }, { "\\cible\\rel\\sous\\d4.txt", "\\rep\\sous\\d4.txt" } }; ULONG k; fk_file h2;
        if (i) CHK(nt_open(&d, "\\rep\\sous", RD, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &h2));
        for (k = 0; k < 4; k++) {
            CHK(put_file("\\dep.txt", "a deplacer")); CHK(nt_open(&d, "\\dep.txt", ATT, FILE_OPEN, 0, 0, &f)); CHK(nt_rename(&d, &f, to[k][0], 0)); nt_close(&f); OUI(has(to[k][1], "a deplacer")); VEUT(nt_open(&d, "\\dep.txt", RD, FILE_OPEN, 0, 0, &f), STATUS_OBJECT_NAME_NOT_FOUND);
            CHK(put_file("\\dep.txt", "remplace")); CHK(nt_open(&d, "\\dep.txt", ATT, FILE_OPEN, 0, 0, &f)); VEUT(nt_rename(&d, &f, to[k][0], 0), STATUS_OBJECT_NAME_COLLISION); CHK(nt_rename(&d, &f, to[k][0], 1)); nt_close(&f); OUI(has(to[k][1], "remplace"));
            /* et du dossier atteint par le lien vers la racine */
            CHK(nt_open(&d, to[k][0], ATT, FILE_OPEN, 0, 0, &f)); CHK(nt_rename(&d, &f, "\\dep.txt", 0)); nt_close(&f); OUI(has("\\dep.txt", "remplace")); CHK(del("\\dep.txt", 0));
        }
        CHK(nt_open(&d, "\\dos", RD, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f)); nt_close(&f); CHK(put_file("\\dos\\x", "dedans")); CHK(nt_open(&d, "\\dos", ATT, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &f)); CHK(nt_rename(&d, &f, "\\j\\sous\\dos2", 0)); nt_close(&f); OUI(has("\\rep\\sous\\dos2\\x", "dedans")); CHK(del("\\j\\sous\\dos2\\x", 0)); CHK(del("\\rep\\sous\\dos2", FILE_DIRECTORY_FILE));
        if (i) nt_close(&h2); fk_timers(); fk_pump();
    }
    /* attributs : cache reste un lien */
    CHK(nt_open(&d, "\\l1", ATT, FILE_OPEN, FILE_OPEN_REPARSE_POINT, 0, &f)); memset(&bi, 0, sizeof bi); bi.FileAttributes = FILE_ATTRIBUTE_HIDDEN; CHK(nt_sinfo(&f, FileBasicInformation, &bi, sizeof bi, 0, 0)); CHK(nt_qinfo(&f, FileBasicInformation, &bi, sizeof bi, 0)); OUI(bi.FileAttributes == (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_REPARSE_POINT));
    memset(&bi, 0, sizeof bi); bi.FileAttributes = FILE_ATTRIBUTE_NORMAL; CHK(nt_sinfo(&f, FileBasicInformation, &bi, sizeof bi, 0, 0)); nt_close(&f); state(0);
    /* renommer et deplacer le lien, pas sa cible */
    CHK(nt_open(&d, "\\j", ATT, FILE_OPEN, FILE_OPEN_REPARSE_POINT | FILE_DIRECTORY_FILE, 0, &f)); CHK(nt_rename(&d, &f, "\\cible\\j2", 0)); nt_close(&f); OUI(has("\\cible\\j2\\a.txt", "bonjour")); CHK(nt_open(&d, "\\cible\\j2", ATT, FILE_OPEN, FILE_OPEN_REPARSE_POINT, 0, &f)); CHK(nt_rename(&d, &f, "\\j", 0)); nt_close(&f);
    CHK(nt_open(&d, "\\l2", ATT, FILE_OPEN, FILE_OPEN_REPARSE_POINT, 0, &f)); CHK(nt_rename(&d, &f, "\\cible\\l3", 0)); nt_close(&f); OUI(has("\\cible\\l3", "bonjour")); CHK(nt_open(&d, "\\cible\\l3", ATT, FILE_OPEN, FILE_OPEN_REPARSE_POINT, 0, &f)); CHK(nt_rename(&d, &f, "\\l2", 0)); nt_close(&f); state(0);
    /* un lien remplace un fichier, un fichier remplace un lien */
    CHK(mk("\\x1", 0, sym("rep\\a.txt", 1))); CHK(put_file("\\x2", "vieux")); CHK(nt_open(&d, "\\x1", ATT, FILE_OPEN, FILE_OPEN_REPARSE_POINT, 0, &f)); CHK(nt_rename(&d, &f, "\\x2", 1)); nt_close(&f); OUI(has("\\x2", "bonjour")); CHK(put_file("\\x3", "neuf")); CHK(nt_open(&d, "\\x3", ATT, FILE_OPEN, 0, 0, &f)); CHK(nt_rename(&d, &f, "\\x2", 1)); nt_close(&f); OUI(has("\\x2", "neuf") && has("\\rep\\a.txt", "bonjour")); CHK(del("\\x2", 0));
    /* changer la cible, etiquette differente, retirer le lien */
    CHK(put_file("\\autre", "autre")); CHK(mk("\\m", 0, sym("rep\\a.txt", 1))); CHK(nt_open(&d, "\\m", ATT, FILE_OPEN, FILE_OPEN_REPARSE_POINT, 0, &f)); i = sym("autre", 1); CHK(nt_fsctl(&f, FSCTL_SET_REPARSE_POINT, &R, i, 0, 0, 0)); OUI(has("\\m", "autre"));
    R.r.ReparseTag = 0x80000023; VEUT(nt_fsctl(&f, FSCTL_SET_REPARSE_POINT, &R, i, 0, 0, 0), STATUS_IO_REPARSE_TAG_MISMATCH); R.r.ReparseDataLength = 0; VEUT(nt_fsctl(&f, FSCTL_DELETE_REPARSE_POINT, &R, 8, 0, 0, 0), STATUS_IO_REPARSE_TAG_MISMATCH); R.r.ReparseTag = IO_REPARSE_TAG_SYMLINK; CHK(nt_fsctl(&f, FSCTL_DELETE_REPARSE_POINT, &R, 8, 0, 0, 0));
    VEUT(nt_fsctl(&f, FSCTL_DELETE_REPARSE_POINT, &R, 8, 0, 0, 0), STATUS_NOT_A_REPARSE_POINT); nt_close(&f); OUI(has("\\m", "autre") == 0); CHK(put_file("\\m", "ordinaire")); OUI(has("\\m", "ordinaire") && has("\\autre", "autre"));
    CHK(nt_open(&d, "\\m", RW, FILE_OPEN, 0, 0, &f)); i = sym("autre", 1); VEUT(nt_fsctl(&f, FSCTL_SET_REPARSE_POINT, &R, i, 0, 0, 0), STATUS_NOT_SUPPORTED); i = jon("\\??\\F:\\rep"); VEUT(nt_fsctl(&f, FSCTL_SET_REPARSE_POINT, &R, i, 0, 0, 0), STATUS_NOT_A_DIRECTORY); nt_close(&f);
    CHK(nt_open(&d, "\\m", RD, FILE_OPEN, 0, 0, &f)); i = sym("autre", 1); VEUT(nt_fsctl(&f, FSCTL_SET_REPARSE_POINT, &R, i, 0, 0, 0), STATUS_ACCESS_DENIED); nt_close(&f); CHK(nt_open(&d, "\\rep", RW, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &f)); i = jon("\\??\\F:\\cible"); VEUT(nt_fsctl(&f, FSCTL_SET_REPARSE_POINT, &R, i, 0, 0, 0), STATUS_DIRECTORY_NOT_EMPTY); nt_close(&f);
    /* dossier : changer la cible, puis retirer le lien */
    CHK(mk("\\dj", 1, jon("\\??\\F:\\rep"))); CHK(nt_open(&d, "\\dj", ATT, FILE_OPEN, FILE_OPEN_REPARSE_POINT, 0, &f)); i = jon("\\??\\F:\\cible"); CHK(nt_fsctl(&f, FSCTL_SET_REPARSE_POINT, &R, i, 0, 0, 0)); OUI(has("\\dj\\rel\\a.txt", "bonjour")); R.r.ReparseDataLength = 0; CHK(nt_fsctl(&f, FSCTL_DELETE_REPARSE_POINT, &R, 8, 0, 0, 0)); nt_close(&f); OUI(ls("\\dj", 0, 0, 0) == 0); ls("\\", 0, "dj", &e); OUI(e.FileAttributes == FILE_ATTRIBUTE_DIRECTORY && !e.EaSize); CHK(put_file("\\dj\\z", "z")); VEUT(del("\\dj", FILE_DIRECTORY_FILE), STATUS_DIRECTORY_NOT_EMPTY); CHK(del("\\dj\\z", 0)); CHK(del("\\dj", FILE_DIRECTORY_FILE));
    /* la console a mis un fichier dans le dossier du lien : il n'est ni montre par le lien ni efface avec lui */
    CHK(mk("\\dk", 1, jon("\\??\\F:\\rep"))); CHK(nt_open(&d, "\\dk", RW, FILE_OPEN, FILE_OPEN_REPARSE_POINT | FILE_DIRECTORY_FILE, 0, &f)); fk_related = f.fo; CHK(nt_open(&d, "sauvegarde", RW, FILE_CREATE, 0, 0, &g)); CHK(nt_write(&g, 0, "jeu", 3, 0)); nt_close(&g); VEUT(nt_open(&d, "fatxfsd.link", RD, FILE_OPEN, 0, 0, &g), STATUS_ACCESS_DENIED); fk_related = 0; nt_close(&f);
    OUI(ls("\\dk", FILE_OPEN_REPARSE_POINT, 0, 0) == 1); VEUT(del("\\dk", FILE_DIRECTORY_FILE), STATUS_DIRECTORY_NOT_EMPTY); OUI(has("\\dk\\a.txt", "bonjour")); CHK(nt_open(&d, "\\dk", ATT, FILE_OPEN, FILE_OPEN_REPARSE_POINT, 0, &f)); jon(""); R.r.ReparseDataLength = 0; CHK(nt_fsctl(&f, FSCTL_DELETE_REPARSE_POINT, &R, 8, 0, 0, 0)); nt_close(&f); OUI(has("\\dk\\sauvegarde", "jeu"));
    /* boucle, cible absente, plus grand lien possible */
    CHK(mk("\\boucle", 0, sym("boucle", 1))); VEUT(nt_open(&d, "\\boucle", RD, FILE_OPEN, 0, 0, &f), STATUS_REPARSE_POINT_NOT_RESOLVED); CHK(del("\\boucle", 0)); CHK(mk("\\mort", 0, sym("absent", 1))); VEUT(nt_open(&d, "\\mort", RD, FILE_OPEN, 0, 0, &f), STATUS_OBJECT_NAME_NOT_FOUND);
    big = MAXIMUM_REPARSE_DATA_BUFFER_SIZE; memset(&R, 0, sizeof R); R.r.ReparseTag = 0x80000023; R.r.ReparseDataLength = (USHORT)(big - 8); for (i = 8; i < big; i++) R.b[i] = (UCHAR)(i * 7); CHK(mk("\\grand", 0, big)); CHK(nt_open(&d, "\\grand", RD, FILE_OPEN, FILE_OPEN_REPARSE_POINT, 0, &f)); CHK(nt_fsctl(&f, FSCTL_GET_REPARSE_POINT, 0, 0, &Q, sizeof Q, &got)); OUI(got == big && !memcmp(&Q, &R, big)); nt_close(&f);
    /* suppression : la cible reste */
    CHK(mk("\\s1", 0, sym("rep\\a.txt", 1))); CHK(mk("\\s2", 1, jon("\\??\\F:\\rep"))); CHK(del("\\s1", 0)); CHK(del("\\s2", FILE_DIRECTORY_FILE)); VEUT(nt_open(&d, "\\s2", RD, FILE_OPEN, FILE_OPEN_REPARSE_POINT, 0, &f), STATUS_OBJECT_NAME_NOT_FOUND);
    dedans(); state(0);
    /* raccourci .lnk : un fichier comme un autre ; lien physique refuse ; ce que le volume annonce */
    CHK(put_file("\\rep.lnk", "L raccourci")); OUI(has("\\rep.lnk", "L raccourci")); CHK(nt_open(&d, "\\rep.lnk", RW, FILE_OPEN, 0, 0, &f)); memset(&hl, 0, sizeof hl); hl.l.FileNameLength = 6; hl.l.FileName[0] = 'a'; hl.l.FileName[1] = 'b'; hl.l.FileName[2] = 'c'; VEUT(nt_sinfo(&f, FileLinkInformation, &hl, sizeof hl, 0, 0), STATUS_NOT_SUPPORTED);
    CHK(nt_qvol(&f, FileFsAttributeInformation, &fa, sizeof fa, 0)); OUI(fa.i.FileSystemAttributes & FILE_SUPPORTS_REPARSE_POINTS && !(fa.i.FileSystemAttributes & FILE_SUPPORTS_HARD_LINKS)); OUI(!memcmp(fa.i.FileSystemName, L"FATX", 8));
    /* mklink /J de cmd.exe n'accepte que NTFS */
    { const WCHAR *p = fk_program; fk_program = L"\\Device\\HarddiskVolume3\\Windows\\System32\\CMD.EXE"; CHK(nt_qvol(&f, FileFsAttributeInformation, &fa, sizeof fa, 0)); OUI(!memcmp(fa.i.FileSystemName, L"NTFS", 8)); fk_program = L"\\x\\moncmd.exe"; CHK(nt_qvol(&f, FileFsAttributeInformation, &fa, sizeof fa, 0)); OUI(!memcmp(fa.i.FileSystemName, L"FATX", 8)); fk_program = p; } nt_close(&f); state(0);
    fk_timers(); fk_pump(); for (i = 0; i < 200 && fk_lazy_write(i); i++) ; fk_timers(); fk_pump(); if (fk_locked_resources()) die("ressources prises");
    /* un autre montage du meme disque */
    copy = VirtualAlloc(0, sz.QuadPart, 0x3000, 4); memcpy(copy, img, sz.QuadPart); { fk_disk first = d; fk_new_disk(&d, copy, sz.QuadPart, first.sector); CHK(fk_mount(&d)); state(1); OUI(has("\\dk\\sauvegarde", "jeu")); fk_timers(); fk_pump(); d = first; }
    h = create(v[2], ".img"); for (o = 0; o < d.size; o += got) if (!WriteFile(h, d.data + o, (ULONG)min(1 << 20, d.size - o), &got, 0)) die("sortie");
    h = create(v[2], ".log"); for (i = 0; i < d.nw; i++) { WriteFile(h, &d.w[i].off, 8, &got, 0); WriteFile(h, &d.w[i].len, 4, &got, 0); if (d.w[i].data) WriteFile(h, d.w[i].data, d.w[i].len, &got, 0); }
    out("liens : tout est bon, %u renvois, %u ecritures, %u vidages\n", fk_reparses, d.nw, d.flushes); ExitProcess(0);
}
