/* Operations d'ecriture au hasard, comparees a un modele, avec le journal de tout ce qui atteint le disque.
   Usage : ecrire image secteur graine nombre sortie [usb]
   usb : disque branche a chaud, regle sur « Suppression rapide » ; sinon « Meilleures performances »
   nombre = 0 : monter et demonter une image existante, avec la reprise de son journal
   sortie.img : image finale ; sortie.log : ecritures (off, taille, donnees ; taille 0 = vidage) ;
   si le nom de sortie commence par T, le disque connait TRIM et des clusters sont deplaces ;
   s'il commence par O ou TO, le volume est ensuite optimise comme par fatxctl entretien, pendant que d'autres operations continuent ;
   s'il commence par R ou TR, Windows reduit de temps en temps le volume, et d'autres operations passent pendant ce temps ;
   s'il commence par D, chaque tour supprime un gros dossier puis remplit le disque avec un fichier, qui reprend ses clusters ;
   sortie.txt : pour chaque operation, le nombre d'ecritures avant et les chemins touches avec leur nouvel etat ;
   sans usb, S : tout ce qui precede a ete vide sur le disque, Y : un fichier l'a ete seul. */
#include "fakent.h"
#include <stdarg.h>
#include "../../core/fatx.h"
#include "../../driver/vol/fatxctl.h"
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
static ULONG quiet, during; static void op(void);   /* quiet : aucune operation en cours, d'autres peuvent passer pendant un TRIM */
static void movepart(fk_file *, int); static void retrim(void); static void sync(void);
static NTSTATUS put(fk_file *f, ULONG seed, ULONG from, ULONG to, BOOLEAN nc)
{ ULONG o, n; NTSTATUS st; for (o = from; o < to; o += n) { n = nc ? 65536 : 1 + rnd(65000); if (n > to - o) n = nc ? (to - o + 4095) & ~4095u : to - o; fill(b1, seed, o, n); st = nt_write(f, o, b1, n, nc); if (!NT_SUCCESS(st)) return st; if (d.ssd && rnd(9) == 0) movepart(f, 0); if (rnd(6) == 0) fk_lazy_write(rnd(1000)); } return 0; }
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
static ULONG capped, shrunk, aborted, toofull, between;       /* capped : le driver garde la fin du volume libre */
/* pendant que le driver libere la fin du volume, il tient un dossier ou un fichier ouvert un instant */
static int inside; static ULONG held;
static void op(void)
{
    ULONG k = rnd(d.ssd ? 30 : 24), z; node *n, *m, *t; char np[600]; fk_file f; NTSTATUS st; FILE_DISPOSITION_INFORMATION di; FILE_END_OF_FILE_INFORMATION ei; ULONG i; BOOLEAN nc;
    pf("O %u %u\n", opn, d.nw);
    if (k < 7) {            /* nouveau fichier, parfois avec la taille annoncee avant les donnees comme l'Explorateur */
        cnt[0]++; newname(np); n = fresh(); strcpy(n->path, np); n->seed = rs; n->size = size(); nc = rnd(5) == 0; note(n, np);
        st = nt_open(&d, np, FILE_WRITE_DATA | FILE_READ_DATA, FILE_CREATE, FILE_NON_DIRECTORY_FILE | (nc ? FILE_NO_INTERMEDIATE_BUFFERING : 0) | (rnd(9) == 0 ? FILE_WRITE_THROUGH : 0), 0, &f);
        if (st == STATUS_DISK_FULL || st == STATUS_CANNOT_MAKE) { full++; note(0, np); return; } CHK(st); n->used = 1;
        ei.EndOfFile.QuadPart = n->size; st = 0; if (rnd(2)) st = nt_sinfo(&f, FileEndOfFileInformation, &ei, sizeof ei, 0, FALSE);
        if (!st) st = put(&f, n->seed, 0, n->size, nc); if (!st && nc) st = nt_sinfo(&f, FileEndOfFileInformation, &ei, sizeof ei, 0, FALSE);
        if (st) { if (st != STATUS_DISK_FULL) die("operation %u, ecriture : %08x", opn, st); full++; di.DeleteFile = TRUE; CHK(nt_sinfo(&f, FileDispositionInformation, &di, sizeof di, 0, FALSE)); nt_close(&f); n->used = 0; note(0, np); return; }
        if (rnd(6) == 0) { CHK(nt_flush(&f)); if (d.nw && d.w[d.nw - 1].len) die("operation %u : fichier vide sans vider le cache du disque", opn); pf("Y %u %u %u %s\n", d.nw, n->seed, n->size, np); } nt_close(&f);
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
          pf("M %s\t%s\n", old, np); st = nt_rename(&d, &f, np, FALSE); if (inside && st == STATUS_ACCESS_DENIED) held++; if ((inside && st == STATUS_ACCESS_DENIED) || st == STATUS_DISK_FULL || st == STATUS_CANNOT_MAKE) { full++; pf("M %s\t%s\n", np, old); nt_close(&f); return; } CHK(st); nt_close(&f);
          for (i = 0; i < MAXN; i++) if (N[i].used && (&N[i] == n || under(N[i].path, old))) { char q[600]; cat(q, np, N[i].path + l); strcpy(N[i].path, q); } }
    } else if (k < 23) {    /* remplacer un autre fichier par renommage */
        cnt[7]++; n = pick(0); m = pick(0); if (!n || !m || n == m) return; pf("R %s\t%s\n", n->path, m->path); CHK(nt_open(&d, n->path, DELETE | FILE_READ_ATTRIBUTES, FILE_OPEN, 0, 0, &f)); st = nt_rename(&d, &f, m->path, TRUE); if (inside && st == STATUS_ACCESS_DENIED) { held++; pf("M %s\t%s\n", m->path, m->path); nt_close(&f); return; } CHK(st); nt_close(&f); strcpy(np, m->path); m->used = 0; strcpy(n->path, np);
    } else if (k >= 24) {   /* deplacer des clusters, tout rendre au disque */
        if (k == 29) { if (rnd(8) == 0) { quiet = 1; retrim(); quiet = 0; } return; } n = pick(rnd(5) == 0); if (!n) return; CHK(nt_open(&d, n->path, FILE_READ_ATTRIBUTES | SYNCHRONIZE, FILE_OPEN, 0, 0, &f)); movepart(&f, n->dir); nt_close(&f); if (!n->dir) check(n);
    } else { cnt[8]++; quiet = 1; fk_timers(); fk_pump(); quiet = 0; fk_lazy_write(rnd(1000)); }
    if (rnd(10) == 0) { quiet = 1; fk_timers(); fk_pump(); quiet = 0; } if (rnd(4) == 0) fk_lazy_write(rnd(1000)); if (rnd(20) == 0 && (t = pick(0))) check(t); if (rnd(15) == 0) sync();
}
/* TRIM et deplacement de clusters */
static fatx_geom G; static int BE; static ULONG moved, refused, trims;
static void geom(void) { ULONG spc = *(ULONG *)(d.data + 8); BE = d.data[0] == 'X'; if (BE) spc = _byteswap_ulong(spc); if (fatx_geometry(d.size, d.sector, spc, &G)) die("geometrie"); }
static ULONG tab(ULONG c) { UCHAR *t = d.data + 4096; return G.entry_size == 2 ? BE ? _byteswap_ushort(((USHORT *)t)[c]) : ((USHORT *)t)[c] : BE ? _byteswap_ulong(((ULONG *)t)[c]) : ((ULONG *)t)[c]; }
/* rien de ce qui est rendu au disque ne doit etre pris dans la table qui est sur le disque, vidage compris */
/* la liberation du cluster doit deja avoir ete videe : derniere copie de son entree avant le dernier vidage */
static void durable(fk_disk *k, ULONG c)
{ static ULONG nw; ULONGLONG at = 4096 + (ULONGLONG)c * G.entry_size, s = at / k->sector; ULONG i; static ULONGLONG lasts; static UCHAR *data; if (nw != k->nw || lasts != s) { nw = k->nw; lasts = s; data = 0; for (i = k->nw; i && k->w[i - 1].len; i--) ;
  while (i && !data) { fk_write *x = &k->w[--i]; if (x->data && x->off <= s * k->sector && x->off + x->len > s * k->sector) data = x->data + (s * k->sector - x->off); } }
  if (data) for (i = 0; i < G.entry_size; i++) if (data[at % k->sector + i]) die("operation %u : TRIM du cluster %u avant que sa liberation soit videe", opn, c); }
static void on_trim(fk_disk *k, ULONGLONG o, ULONGLONG l)
{ ULONGLONG b = G.data_off, cs = G.cluster_size; ULONG c; if (o < b || (o - b) % cs || l % cs) die("TRIM mal place : %llx + %llx", o, l);
  if (fk_locked_resources()) die("operation %u : TRIM avec %u verrous", opn, fk_locked_resources());
  /* le disque n'a pas encore repondu : creer, allonger, supprimer et vider doivent passer, sans recevoir ces clusters */
  if (quiet && rnd(3) == 0) { PIRP t = IoGetTopLevelIrp(); IoSetTopLevelIrp(0); quiet = 0; for (c = 1 + rnd(4); c; c--) { opn++; op(); during++; } if (rnd(2)) sync(); if (fk_locked_resources()) die("ressources prises"); quiet = 1; IoSetTopLevelIrp(t); }
  trims++; for (c = (ULONG)((o - b) / cs) + 1; l; l -= cs, c++) if (tab(c)) die("operation %u : TRIM du cluster %u, qui sert", opn, c); else durable(k, c); }
static void retrim(void)
{ fk_file v; FATX_TRIM_REQUEST q = { 0 }; FATX_TRIM_RESULT r; ULONG got; CHK(nt_open(&d, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &v)); do { CHK(nt_fsctl(&v, FSCTL_FATX_TRIM, &q, sizeof q, &r, sizeof r, &got)); q.FirstCluster = r.Next; } while (r.Next); if (r.LastStatus) die("TRIM refuse"); nt_close(&v); }
/* deplace une partie au hasard d'un fichier ouvert vers une place libre au hasard ; meme appel que l'outil de defragmentation de Windows */
static void movepart(fk_file *f, int dir)
{
    static struct { RETRIEVAL_POINTERS_BUFFER b; LONGLONG more[8000]; } rp; static struct { VOLUME_BITMAP_BUFFER b; UCHAR more[200000]; } bm; STARTING_VCN_INPUT_BUFFER vi; STARTING_LCN_INPUT_BUFFER li; MOVE_FILE_DATA m; ULONG got, n, from, cnt, i, run, tries; NTSTATUS st; fk_file v;
    CHK(nt_open(&d, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &v));   /* d'abord : cette ouverture vide le cache et rend l'espace reserve en trop */
    vi.StartingVcn.QuadPart = 0; st = nt_fsctl(f, FSCTL_GET_RETRIEVAL_POINTERS, &vi, sizeof vi, &rp, sizeof rp, &got); if (st == STATUS_END_OF_FILE) { nt_close(&v); return; } CHK(st);
    n = (ULONG)rp.b.Extents[rp.b.ExtentCount - 1].NextVcn.QuadPart; li.StartingLcn.QuadPart = 0; CHK(nt_fsctl(&v, FSCTL_GET_VOLUME_BITMAP, &li, sizeof li, &bm, sizeof bm, &got));
    from = rnd(3) ? 0 : rnd(n); cnt = rnd(2) ? n - from : 1 + rnd(n - from);
    for (tries = 0; tries < 20; tries++, cnt = (cnt + 1) / 2) { ULONG t = rnd((ULONG)bm.b.BitmapSize.QuadPart); for (run = 0, i = t; i < bm.b.BitmapSize.QuadPart && run < cnt; i++) run = bm.b.Buffer[i / 8] >> (i & 7) & 1 ? 0 : run + 1; if (run == cnt) { i -= cnt; break; } }
    if (tries == 20) { nt_close(&v); return; }
    memset(&m, 0, sizeof m); m.FileHandle = f->fo; m.StartingVcn.QuadPart = from; m.StartingLcn.QuadPart = i; m.ClusterCount = cnt; st = nt_fsctl(&v, FSCTL_MOVE_FILE, &m, sizeof m, 0, 0, &got); nt_close(&v);
    if (dir && !from && !(capped && !st)) { if (st != STATUS_INVALID_PARAMETER) die("dossier deplace : %08x", st); refused++; return; } if (st) die("operation %u, deplacer %u clusters de %u vers %u : %08x", opn, cnt, from, i, st);
    CHK(nt_fsctl(f, FSCTL_GET_RETRIEVAL_POINTERS, &vi, sizeof vi, &rp, sizeof rp, &got)); if (rp.b.Extents[rp.b.ExtentCount - 1].NextVcn.QuadPart != n) die("longueur apres deplacement : %u extents, %llu au lieu de %u (de %u, %u clusters)", rp.b.ExtentCount, rp.b.Extents[rp.b.ExtentCount - 1].NextVcn.QuadPart, n, from, cnt);
    { ULONG k; LONGLONG a = 0; for (k = 0; k < rp.b.ExtentCount; k++) { LONGLONG e = rp.b.Extents[k].NextVcn.QuadPart; if (from >= a && from < e && (rp.b.Extents[k].Lcn.QuadPart + from - a != i || from + cnt > e)) die("operation %u : fichier pas a la place demandee", opn); a = e; } }
    moved++;
}
/* sans usb, rien n'est promis avant un vidage demande */
static void sync(void) { fk_file v; if (d.hotplug) return; CHK(nt_open(&d, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &v)); CHK(nt_flush(&v)); if (d.nw && d.w[d.nw - 1].len) die("operation %u : volume vide sans vider le cache du disque", opn); pf("S %u\n", d.nw); nt_close(&v); }
/* espace libre annonce par le driver, compare a la table sur le disque */
static void space(void)
{
    static fatx_geom g; static ULONG spc; FILE_FS_SIZE_INFORMATION fs; fk_file f; ULONG i, n = 0; UCHAR *t = d.data + 4096;
    if (capped || rnd(8)) return; fk_timers();   /* la table est ecrite une seconde apres, au plus tard */
    if (!spc) { spc = *(ULONG *)(d.data + 8); if (d.data[0] == 'X') spc = _byteswap_ulong(spc); if (fatx_geometry(d.size, d.sector, spc, &g)) die("geometrie"); }
    for (i = 1; i <= g.clusters; i++) if (g.entry_size == 2 ? !((USHORT *)t)[i] : !((ULONG *)t)[i]) n++;
    CHK(nt_open(&d, "\\", FILE_READ_ATTRIBUTES, FILE_OPEN, 0, 0, &f)); CHK(nt_qvol(&f, FileFsSizeInformation, &fs, sizeof fs, 0)); nt_close(&f);
    if (fs.AvailableAllocationUnits.QuadPart != n) die("operation %u : %u clusters libres annonces, %u sur le disque", opn, (ULONG)fs.AvailableAllocationUnits.QuadPart, n);
}
/* Suite des demandes de vds.exe et de defragsvc pour reduire un volume */
static void meanwhile(void) { PIRP t = IoGetTopLevelIrp(); const WCHAR *p = fk_program; if (rnd(6)) return; fk_program = L"\\x\\essai.exe"; IoSetTopLevelIrp(0); opn++; inside = 1; op(); inside = 0; between++; IoSetTopLevelIrp(t); fk_program = p; }
static NTSTATUS ask(ULONG type, LONGLONG sectors) { fk_file v; NTSTATUS st; SHRINK_VOLUME_INFORMATION q = { 0 }; ULONG got; q.ShrinkRequestType = type; q.NewNumberOfSectors = sectors; CHK(nt_open(&d, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &v)); fk_user = TRUE; st = nt_fsctl(&v, FSCTL_SHRINK_VOLUME, &q, sizeof q, 0, 0, &got); fk_user = FALSE; nt_close(&v); return st; }
static BOOLEAN ntfs(void) { static struct { FILE_FS_ATTRIBUTE_INFORMATION i; WCHAR more[20]; } fa; fk_file f; CHK(nt_open(&d, "\\", FILE_READ_ATTRIBUTES, FILE_OPEN, 0, 0, &f)); fk_user = TRUE; CHK(nt_qvol(&f, FileFsAttributeInformation, &fa, sizeof fa, 0)); fk_user = FALSE; nt_close(&f); return !memcmp(fa.i.FileSystemName, L"NTFS", 8); }
static void shrink(BOOLEAN keep)
{
    static struct { VOLUME_BITMAP_BUFFER b; UCHAR more[200000]; } bm; STARTING_LCN_INPUT_BUFFER li; NTFS_VOLUME_DATA_BUFFER nv; MOVE_FILE_DATA m = { 0 }; const WCHAR *was = fk_program; fk_file v; ULONG got, i, used; ULONGLONG low, to; NTSTATUS st; USHORT comp = 9;
    for (i = 0; i < MAXN; i++) if (N[i].used && !N[i].dir && rnd(2)) { fk_file f; CHK(nt_open(&d, N[i].path, FILE_READ_ATTRIBUTES | SYNCHRONIZE, FILE_OPEN, 0, 0, &f)); movepart(&f, 0); nt_close(&f); }     /* des fichiers jusqu'au bout du volume */
    fk_program = L"\\x\\Windows\\System32\\svchost.exe"; fk_defragsvc = FALSE; if (ntfs()) die("nom NTFS donne a un autre service");
    fk_program = L"\\x\\Windows\\System32\\vds.exe"; if (!ntfs()) die("nom de vds.exe"); fk_program = L"\\x\\Windows\\System32\\svchost.exe"; fk_defragsvc = TRUE; if (!ntfs()) die("nom de defragsvc");
    CHK(nt_open(&d, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &v)); fk_user = TRUE; li.StartingLcn.QuadPart = 0; CHK(nt_fsctl(&v, FSCTL_GET_VOLUME_BITMAP, &li, sizeof li, &bm, sizeof bm, &got)); CHK(nt_fsctl(&v, FSCTL_GET_NTFS_VOLUME_DATA, 0, 0, &nv, sizeof nv, &got)); CHK(nt_fsctl(&v, FSCTL_GET_COMPRESSION, 0, 0, &comp, 2, &got)); if (comp) die("compression");
    if (nt_fsctl(&v, FSCTL_MOVE_FILE, &m, sizeof m, 0, 0, &got) != STATUS_ACCESS_DENIED) die("defragsvc deplace des fichiers"); fk_user = FALSE;
    if (nv.TotalClusters.QuadPart != bm.b.BitmapSize.QuadPart || nv.NumberSectors.QuadPart * nv.BytesPerSector != d.size) die("taille annoncee");
    for (used = 0; used < bm.b.BitmapSize.QuadPart && bm.b.Buffer[used / 8] >> (used & 7) & 1; used++) ; for (i = used; i < bm.b.BitmapSize.QuadPart; i++) if (bm.b.Buffer[i / 8] >> (i & 7) & 1) die("carte non tassee"); if (nv.FreeClusters.QuadPart != nv.TotalClusters.QuadPart - used) die("place libre annoncee");
    fk_user = TRUE; if ((st = nt_fsctl(&v, FSCTL_GET_VOLUME_BITMAP, &li, sizeof li, &bm, sizeof bm.b + 8, &got)) != STATUS_BUFFER_OVERFLOW) die("debut de carte : %08x", st); fk_user = FALSE; nt_close(&v);
    low = (ULONGLONG)used * nv.BytesPerCluster; if (low >= d.size || d.size - low < 1 << 20) { fk_program = was; return; }
    to = rnd(3) ? low + (ULONGLONG)rnd((ULONG)((d.size - low) >> 12)) * 4096 : low; if (to >= d.size) to = low; fk_between = meanwhile; capped = 1; pf("O %u %u\n", opn, d.nw); st = ask(ShrinkPrepare, to / d.sector); fk_between = 0; opn++; pf("O %u %u\n", opn, d.nw);
    if (fk_locked_resources()) die("reduction : ressources prises"); if (st == STATUS_DISK_FULL && between) { toofull++; capped = 0; fk_program = was; verify(); return; } if (st) die("operation %u, reduire de %llu a %llu (au moins %llu) : %08x", opn, d.size, to, low, st);
    shrunk++; fk_program = was;
    if (rnd(2)) { for (i = rnd(40); i; i--) { opn++; op(); } verify(); }
    fk_program = L"\\x\\Windows\\System32\\svchost.exe"; CHK(ask(ShrinkCommit, 0)); fk_program = was;
    for (i = rnd(40); i; i--) { opn++; op(); } verify(); sync(); { ULONG lim = (ULONG)((to - 2 * 4096 - G.fat_len - (2 << 20) - G.data_off) / G.cluster_size); fk_timers(); for (i = lim + 1; i <= G.clusters; i++) if (tab(i)) die("cluster %u occupe apres la nouvelle fin (%u)", i, lim); }
    if (keep) { pf("Z %llu\n", to); out("reduit a %llu\n", to); return; }
    fk_program = L"\\x\\Windows\\System32\\svchost.exe"; CHK(ask(ShrinkAbort, 0)); fk_program = was; capped = 0; aborted++; opn++; pf("O %u %u\n", opn, d.nw); { ULONG k; for (k = 0; k < 20; k++) space(); }
}
/* Meme suite de demandes que fatxctl entretien : la plus petite place libre qui suffit, de petits deplacements, tout est
   referme entre deux. D'autres programmes peuvent ecrire pendant ces pauses. */
static ULONG steps, grouped, dropped;
static void step(void) { opn++; pf("O %u %u\n", opn, d.nw); if (rnd(4) == 0) { opn++; op(); space(); } if (fk_locked_resources()) die("optimisation : ressources prises"); }
static int extents(fk_file *f, ULONG *n, ULONG *first)
{
    static struct { RETRIEVAL_POINTERS_BUFFER b; LONGLONG more[8000]; } rp; STARTING_VCN_INPUT_BUFFER vi; NTSTATUS st; ULONG got; vi.StartingVcn.QuadPart = 0; st = nt_fsctl(f, FSCTL_GET_RETRIEVAL_POINTERS, &vi, sizeof vi, &rp, sizeof rp, &got);
    if (st == STATUS_END_OF_FILE) return 0; CHK(st); *n = (ULONG)rp.b.Extents[rp.b.ExtentCount - 1].NextVcn.QuadPart; *first = (ULONG)rp.b.Extents[0].Lcn.QuadPart; return rp.b.ExtentCount;
}
static void optimise(void)
{
    static struct { VOLUME_BITMAP_BUFFER b; UCHAR more[200000]; } bm; STARTING_LCN_INPUT_BUFFER li; MOVE_FILE_DATA m; ULONG k, n, from, i, run, start, best, len, done, got, x, total; int e; NTSTATUS st; fk_file f, v; char path[600]; node *q;
    for (k = 0; k < MAXN; k++) {
        if (!N[k].used) continue; strcpy(path, N[k].path); from = N[k].dir ? 1 : 0; CHK(nt_open(&d, path, FILE_READ_ATTRIBUTES | SYNCHRONIZE, FILE_OPEN, 0, 0, &f)); e = extents(&f, &n, &x); nt_close(&f); if (e <= (from ? 2 : 1)) continue;
        CHK(nt_open(&d, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &v)); li.StartingLcn.QuadPart = 0; CHK(nt_fsctl(&v, FSCTL_GET_VOLUME_BITMAP, &li, sizeof li, &bm, sizeof bm, &got)); nt_close(&v); total = (ULONG)bm.b.BitmapSize.QuadPart; n -= from;
        for (best = len = ~0u, run = start = i = 0; i <= total; i++) { if (i < total && !(bm.b.Buffer[i / 8] >> (i & 7) & 1)) { if (!run++) start = i; continue; } if (run >= n && run < len) { best = start; len = run; } run = 0; }
        if (best == ~0u) { dropped++; continue; }
        for (done = 0; done < n; done += m.ClusterCount) {
            step(); if (!(q = find(path)) || q->dir != (int)from) break;    /* disparu entre-temps */
            CHK(nt_open(&d, path, FILE_READ_ATTRIBUTES | SYNCHRONIZE, FILE_OPEN, 0, 0, &f)); CHK(nt_open(&d, "", FILE_READ_DATA | FILE_WRITE_DATA, FILE_OPEN, 0, 0, &v));
            memset(&m, 0, sizeof m); m.FileHandle = f.fo; m.StartingVcn.QuadPart = from + done; m.StartingLcn.QuadPart = best + done; m.ClusterCount = min(n - done, 3);
            st = nt_fsctl(&v, FSCTL_MOVE_FILE, &m, sizeof m, 0, 0, &got); nt_close(&v); nt_close(&f); if (st) { if (st != STATUS_INVALID_PARAMETER) die("optimisation, %s : %08x", path, st); dropped++; break; }
            steps++; if (!q->dir) check(q);
        }
        if (done >= n) grouped++;
    }
    if (d.ssd) retrim(); step(); verify(); out("optimisation : %u deplacements, %u fichiers regroupes, %u laisses\n", steps, grouped, dropped);
}
/* Un cluster rendu par un dossier ne doit plus jamais etre ecrit pour lui. Le dossier a plusieurs clusters, et ses dernieres
   modifications ne sont pas forcement ecrites quand un fichier prend sa place. */
static ULONG reused, taken; static UCHAR olddir[1 << 22];
static void clusters(const char *path, int dir, int look)
{
    static struct { RETRIEVAL_POINTERS_BUFFER b; LONGLONG more[8000]; } rp; STARTING_VCN_INPUT_BUFFER vi; NTSTATUS st; ULONG got, k; LONGLONG a, l; fk_file f;
    CHK(nt_open(&d, path, FILE_READ_ATTRIBUTES | SYNCHRONIZE, FILE_OPEN, dir ? FILE_DIRECTORY_FILE : 0, 0, &f)); vi.StartingVcn.QuadPart = 0; st = nt_fsctl(&f, FSCTL_GET_RETRIEVAL_POINTERS, &vi, sizeof vi, &rp, sizeof rp, &got); nt_close(&f); if (st == STATUS_END_OF_FILE) return; CHK(st);
    for (a = 0, k = 0; k < rp.b.ExtentCount; a = rp.b.Extents[k++].NextVcn.QuadPart) for (l = 0; l < rp.b.Extents[k].NextVcn.QuadPart - a; l++) { ULONG c = (ULONG)(rp.b.Extents[k].Lcn.QuadPart + l); if (c >= sizeof olddir) continue; if (!look) { olddir[c] = 1; taken++; } else if (olddir[c]) { olddir[c] = 0; reused++; } }
}
static void turn(void) { opn++; pf("O %u %u\n", opn, d.nw); if (rnd(12) == 0) fk_lazy_write(rnd(1000)); if (rnd(40) == 0) { fk_timers(); fk_pump(); } }
static void erase(node *n) { fk_file f; FILE_DISPOSITION_INFORMATION di; turn(); note(0, n->path); CHK(nt_open(&d, n->path, DELETE, FILE_OPEN, n->dir ? FILE_DIRECTORY_FILE : 0, 0, &f)); di.DeleteFile = TRUE; CHK(nt_sinfo(&f, FileDispositionInformation, &di, sizeof di, 0, FALSE)); nt_close(&f); n->used = 0; }
static void recycle(void)
{
    node *dir, *n; fk_file f; NTSTATUS st; ULONG i, z, cnt2 = 40 + rnd(700); FILE_FS_SIZE_INFORMATION fs; ULONGLONG left; PFILE_OBJECT held = 0;
    turn(); dir = fresh(); newname(dir->path); while (strlen(dir->path) > 60) newname(dir->path); dir->dir = 1; note(dir, dir->path); CHK(nt_open(&d, dir->path, FILE_LIST_DIRECTORY, FILE_CREATE, FILE_DIRECTORY_FILE, 0, &f)); dir->used = 1; nt_close(&f);
    for (i = 0; i < cnt2; i++) { char s[20]; ULONG k = 0, x; turn(); s[k++] = '\\'; for (x = i + 1; x; x /= 10) s[k++] = (char)('0' + x % 10); s[k++] = 'f'; s[k] = 0; n = fresh(); cat(n->path, dir->path, s); n->seed = rs; n->size = 0; note(n, n->path);
        st = nt_open(&d, n->path, FILE_WRITE_DATA, FILE_CREATE, FILE_NON_DIRECTORY_FILE, 0, &f); if (st == STATUS_DISK_FULL || st == STATUS_CANNOT_MAKE) { full++; note(0, n->path); break; } CHK(st); n->used = 1; nt_close(&f); }
    if (rnd(2)) { fk_timers(); fk_pump(); } clusters(dir->path, 1, 0);
    for (i = 0; i < MAXN; i++) if (N[i].used && under(N[i].path, dir->path)) erase(&N[i]);
    /* une fois sur deux, quelqu'un garde l'objet du dossier : ses pages restent en memoire pendant que le fichier est ecrit */
    if (rnd(2)) { CHK(nt_open(&d, dir->path, FILE_LIST_DIRECTORY, FILE_OPEN, FILE_DIRECTORY_FILE, 0, &f)); held = f.fo; ObfReferenceObject(held); nt_close(&f); }
    erase(dir);
    for (i = 0; i < 3; i++) {       /* tout l'espace, en plusieurs fichiers */
        turn(); CHK(nt_open(&d, "\\", FILE_READ_ATTRIBUTES, FILE_OPEN, 0, 0, &f)); CHK(nt_qvol(&f, FileFsSizeInformation, &fs, sizeof fs, 0)); nt_close(&f); left = fs.AvailableAllocationUnits.QuadPart * G.cluster_size; if (!left) break; z = (ULONG)min(left, 3000000); if (i == 0 && rnd(2)) z = min(z, 40 * G.cluster_size);
        n = fresh(); newname(n->path); n->seed = rs; n->size = z; note(n, n->path); st = nt_open(&d, n->path, FILE_WRITE_DATA | FILE_READ_DATA, FILE_CREATE, FILE_NON_DIRECTORY_FILE, 0, &f); if (st == STATUS_DISK_FULL || st == STATUS_CANNOT_MAKE) { full++; note(0, n->path); break; } CHK(st); n->used = 1;
        st = put(&f, n->seed, 0, z, rnd(3) == 0); if (!st) { FILE_END_OF_FILE_INFORMATION ei; ei.EndOfFile.QuadPart = z; CHK(nt_sinfo(&f, FileEndOfFileInformation, &ei, sizeof ei, 0, FALSE)); } nt_close(&f); if (st) { if (st != STATUS_DISK_FULL) die("remplissage : %08x", st); full++; erase(n); break; } clusters(n->path, 0, 1);
    }
    if (rnd(2)) sync(); if (rnd(2)) { fk_timers(); fk_pump(); for (i = 0; i < 20; i++) fk_lazy_write(i); } if (held) { ObfDereferenceObject(held); if (rnd(2)) { fk_timers(); fk_pump(); for (i = 0; i < 20; i++) fk_lazy_write(i); } } verify(); space();
    for (i = 0; i < MAXN; i++) if (N[i].used && !N[i].dir && N[i].size > 100000 && rnd(4)) erase(&N[i]);
}
static HANDLE create(const char *o, const char *x) { char s[600]; HANDLE h; cat(s, o, x); h = CreateFileA(s, 0x40000000u, 1, 0, 2, 0, 0); if (h == (HANDLE)-1) die("creation de %s", s); return h; }
void start(void)
{
    char *a = GetCommandLineA(), *v[7], *p; int c = 0; HANDLE h; LARGE_INTEGER sz; ULONG got, i, tot; UCHAR *img; ULONGLONG o; NTSTATUS st; int red;
    if (*a == '"') { a++; while (*a && *a != '"') a++; if (*a) a++; } while (*a && *a != ' ') a++;
    while (c < 6) { while (*a == ' ') a++; v[c++] = a; while (*a && *a != ' ') a++; if (*a) *a++ = 0; }
    h = CreateFileA(v[0], 0x80000000u, 1, 0, 3, 0, 0); if (h == (HANDLE)-1) die("image illisible"); GetFileSizeEx(h, &sz); img = VirtualAlloc(0, sz.QuadPart, 0x3000, 4); for (o = 0; o < (ULONGLONG)sz.QuadPart; o += got) if (!ReadFile(h, img + o, 1 << 20, &got, 0) || !got) break;
    rs = strtoul(v[2], 0, 10); tot = strtoul(v[3], 0, 10); txt = create(v[4], ".txt");
    fk_init(); fk_new_disk(&d, img, sz.QuadPart, strtoul(v[1], 0, 10)); d.log = TRUE; geom(); d.ssd = *v[4] == 'T'; d.on_trim = on_trim; d.hotplug = *v[5] == 'u'; if (!d.hotplug) pf("S 0\n"); CHK(fk_mount(&d));
    red = *v[4] == 'R' || (*v[4] == 'T' && v[4][1] == 'R'); fk_disk_by_path = &d; if (red) { static VOLUME_DISK_EXTENTS x; x.NumberOfDiskExtents = 1; x.Extents[0].DiskNumber = 7; x.Extents[0].ExtentLength.QuadPart = d.size; fk_parts = &x; fk_raw = &d; }
    if (*v[4] == 'D') { ULONG k; for (k = 0; k < tot; k++) recycle(); out("%u clusters de dossiers supprimes, %u repris par un fichier\n", taken, reused); }
    else for (opn = 0; opn < tot; opn++) { op(); space(); if (red && rnd(60) == 0) shrink(FALSE); if (opn % 100 == 99) verify(); if (fk_locked_resources()) die("operation %u : ressources prises", opn); }
    if (*v[4] == 'O' || (*v[4] == 'T' && v[4][1] == 'O')) optimise();
    if (red) { shrink(TRUE); out("%u reductions, %u annulees, %u sans place, %u operations pendant, %u refusees par un fichier tenu\n", shrunk, aborted, toofull, between, held); }
    if (tot) verify(); fk_timers(); fk_pump(); for (i = 0; i < 200 && fk_lazy_write(i); i++) ; fk_timers(); fk_timers(); fk_timers(); fk_pump(); sync(); /* seules des pages identiques peuvent rester dans le cache du disque */
    { ULONG k, q;   /* chaque secteur ecrit depuis le dernier vidage avait deja ce contenu */
      for (i = d.nw; i && d.w[i - 1].len; i--) ; for (k = i; k < d.nw; k++) { fk_write *w = &d.w[k]; if (w->len >> 31) continue; for (q = 0; q < w->len; q += d.sector) { ULONGLONG at = w->off + q; ULONG b = i; UCHAR *was = 0;
        while (b && !was) { fk_write *x = &d.w[--b]; if (x->data && x->off <= at && x->off + x->len > at) was = x->data + (at - x->off); }
        if (!was || memcmp(was, w->data + q, d.sector)) die("cache du disque non vide apres un repos : %llx + %x", at, d.sector); } } }
    pf("O %u %u\n", opn, d.nw);
    h = create(v[4], ".img"); for (o = 0; o < d.size; o += got) if (!WriteFile(h, d.data + o, (ULONG)min(1 << 20, d.size - o), &got, 0)) die("sortie");
    h = create(v[4], ".log"); for (i = 0; i < d.nw; i++) { WriteFile(h, &d.w[i].off, 8, &got, 0); WriteFile(h, &d.w[i].len, 4, &got, 0); if (d.w[i].data) WriteFile(h, d.w[i].data, d.w[i].len, &got, 0); }
    out("%u operations (creer %u ajouter %u raccourcir %u remplacer %u supprimer %u dossier %u deplacer %u echanger %u), disque plein %u, %u ecritures, %u vidages\n", tot, cnt[0], cnt[1], cnt[2], cnt[3], cnt[4], cnt[5], cnt[6], cnt[7], full, d.writes, d.flushes); out("%u deplacements de clusters, %u refus, %u plages rendues par TRIM, %llu octets, %u operations pendant un TRIM\n", moved, refused, trims, d.trimmed, during); ExitProcess(0);
}
