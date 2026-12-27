/* FATX for Windows - verification et reparation. */
#include "fatx_int.h"

typedef struct { uint32_t *stack; uint32_t top, cap, dups; uint8_t *seen; } walk;

static int bit(const uint8_t *m, uint32_t c) { return m[c >> 3] >> (c & 7) & 1; }
static void setbit(uint8_t *m, uint32_t c) { m[c >> 3] |= (uint8_t)(1u << (c & 7)); }

static void say(fatx_report *r, int code, uint32_t c, const char *name)
{
    if (code >= 100) r->benign++; else r->severe++;
    if (r->on_problem) r->on_problem(r->ctx, code, c, name);
}
static int push(fatx_vol *v, walk *w, uint32_t c)
{
    if (w->top == w->cap) {
        uint32_t nc = w->cap * 2; uint32_t *n = v->io.alloc(v->io.ctx, nc * sizeof *n);
        if (!n) return FATX_ENOMEM;
        memcpy(n, w->stack, w->top * sizeof *n);
        v->io.release(v->io.ctx, w->stack);
        w->stack = n; w->cap = nc;
    }
    w->stack[w->top++] = c;
    return FATX_OK;
}
static int save(fatx_vol *v, fatx_report *r) { r->fixed++; return fx_barrier(v); }

static int locate_in(fatx_vol *v, walk *w, uint32_t start, uint32_t first, uint64_t self, fatx_node *out)
{
    uint8_t e[64]; fatx_node n;
    setbit(w->seen, start);
    TRY(push(v, w, start));
    while (w->top) {
        uint32_t dir = w->stack[--w->top], c = dir, steps = 0, i;
        for (;;) {
            for (i = 0; i < v->g.cluster_size / 64; i++) {
                uint64_t at = fx_off(v, c) + i * 64u;
                TRY(fx_rw(v, at, e, 64, 0));
                if (e[0] == 0xFF || e[0] == 0) { c = 0; break; }
                if (e[0] == DELETED || !fx_name_ok(e + 2, e[0])) continue;
                fx_parse(v, e, at, dir, &n);
                if (first ? n.first == first && at != self : at == self) { *out = n; return 1; }
                if (n.attr & FATX_ATTR_DIR && fx_valid(v, n.first) && !bit(w->seen, n.first)) {
                    setbit(w->seen, n.first); TRY(push(v, w, n.first));
                }
            }
            if (!c) break;
            TRY(fx_fat_get(v, c, &c));
            if (!fx_valid(v, c) || ++steps >= v->g.clusters) break;
        }
    }
    return 0;
}
/* cherche sous `start` une autre entree de premier cluster `first`, ou (first = 0) l'entree `self` */
static int locate(fatx_vol *v, uint32_t start, uint32_t first, uint64_t self, fatx_node *out)
{
    walk w; uint32_t bytes = v->g.clusters / 8 + 1; int e = FATX_ENOMEM;
    memset(&w, 0, sizeof w);
    w.cap = 64;
    w.stack = v->io.alloc(v->io.ctx, w.cap * sizeof *w.stack);
    w.seen = v->io.alloc(v->io.ctx, bytes);
    if (w.stack && w.seen) { memset(w.seen, 0, bytes); e = locate_in(v, &w, start, first, self, out); }
    if (w.stack) v->io.release(v->io.ctx, w.stack);
    if (w.seen) v->io.release(v->io.ctx, w.seen);
    return e;
}
static int save(fatx_vol *v, fatx_report *r);
/* deux entrees pour le meme premier cluster : deplacement interrompu. fatx_rename donne a la
 * nouvelle entree une date d'acces strictement plus grande : c'est elle que l'on garde.
 * Retourne 1 si traite, 0 si aucune autre entree n'existe (clusters partages). */
static int duplicate(fatx_vol *v, walk *w, int repair, fatx_report *r, fatx_node *n)
{
    fatx_node o, tmp; int e = locate(v, v->root, n->first, n->dirent, &o), kill_other;
    if (e <= 0) return e;
    say(r, FATX_P_DUPLICATE, n->first, n->name);
    if (o.size == n->size && o.attr == n->attr) w->dups++;
    if (!repair) return 1;
    kill_other = n->atime > o.atime;
    if (kill_other && n->attr & FATX_ATTR_DIR) {     /* boucle : ne jamais couper l'ancetre */
        TRY(e = locate(v, n->first, 0, n->dirent, &tmp));
        if (e) kill_other = 0;
    }
    TRY(fx_dirent_kill(v, kill_other ? o.dirent : n->dirent));
    TRY(save(v, r));
    return 1;
}

enum { END_OK, END_BROKEN, END_CROSS };
/* parcourt une chaine en marquant ses clusters ; s'arrete au premier defaut */
static int trace(fatx_vol *v, walk *w, uint32_t first, uint32_t limit, uint32_t *count, uint32_t *last,
                 uint32_t *next, int *end)
{
    uint32_t c = first;
    *count = 0; *last = 0; *next = 0; *end = END_OK;
    while (*count < limit) {
        uint32_t nx;
        if (!fx_valid(v, c)) { *end = END_BROKEN; return FATX_OK; }
        if (bit(w->seen, c)) { *end = END_CROSS; *next = c; return FATX_OK; }
        TRY(fx_fat_get(v, c, &nx));
        if (nx == 0 || (nx != EOC && !fx_valid(v, nx))) {       /* cluster lisible mais non termine */
            if (nx == 0) { *end = END_BROKEN; return FATX_OK; }
            setbit(w->seen, c); ++*count; *last = c; *end = END_BROKEN; return FATX_OK;
        }
        setbit(w->seen, c); ++*count; *last = c;
        if (nx == EOC) return FATX_OK;
        c = nx; *next = nx;
    }
    return FATX_OK;
}
/* recopie la suite partagee d'un fichier croise dans des clusters neufs */
static int uncross(fatx_vol *v, walk *w, fatx_node *n, uint32_t have, uint32_t need, uint32_t last, uint32_t from, uint32_t *got)
{
    uint32_t c = from, nx, first = 0, prev = 0, k = 0, t = v->hint, i;
    while (have + k < need && fx_valid(v, c)) {
        TRY(fx_fat_get(v, c, &nx));
        if (nx == 0) break;
        for (i = 0; i < v->g.clusters; i++) {
            t = t >= v->g.clusters ? 1 : t + 1;
            if (!fx_used(v, t) && !bit(w->seen, t)) break;
        }
        if (i == v->g.clusters) break;
        TRY(fx_rw(v, fx_off(v, c), v->bounce, v->g.cluster_size, 0));
        TRY(fx_rw(v, fx_off(v, t), v->bounce, v->g.cluster_size, 1));
        if (prev) TRY(fx_fat_set(v, prev, t)); else first = t;
        TRY(fx_fat_set(v, t, EOC));
        setbit(w->seen, t);
        prev = t; k++;
        if (nx == EOC) break;
        c = nx;
    }
    v->hint = t;
    *got = have + k;
    TRY(fx_barrier(v));
    if (have) {
        TRY(fx_fat_set(v, last, first ? first : EOC));
        TRY(fx_barrier(v));
    } else n->first = first;
    return FATX_OK;
}
static uint32_t clusters_for(const fatx_vol *v, uint32_t size) { return size ? (size - 1) / v->g.cluster_size + 1 : 0; }

static int check_file(fatx_vol *v, walk *w, int repair, fatx_report *r, fatx_node *n)
{
    uint32_t need = clusters_for(v, n->size), count, last, next, cap; int end;
    if (!n->first) {
        if (!n->size) return FATX_OK;
        say(r, FATX_P_SHORT_CHAIN, 0, n->name);
        if (repair) { TRY(fx_dirent_link(v, n->dirent, 0, 0)); return save(v, r); }
        return FATX_OK;
    }
    if (fx_valid(v, n->first) && bit(w->seen, n->first)) {
        int d = duplicate(v, w, repair, r, n);
        if (d) return d < 0 ? d : FATX_OK;           /* sinon : traite plus bas comme croisement */
    }
    cap = need ? need : 1;                       /* fichier vide avec un cluster : tolere */
    TRY(trace(v, w, n->first, cap, &count, &last, &next, &end));
    if (end == END_OK && count == cap) {
        uint32_t nx;
        TRY(fx_fat_get(v, last, &nx));
        if (nx == EOC) return FATX_OK;
        say(r, FATX_P_LONG_CHAIN, nx, n->name);  /* l'exces devient perdu, puis libere */
        if (repair) { TRY(fx_fat_set(v, last, EOC)); return save(v, r); }
        return FATX_OK;
    }
    if (end == END_CROSS) {
        say(r, FATX_P_CROSSLINK, next, n->name);
        if (!repair) return FATX_OK;
        TRY(uncross(v, w, n, count, need, last, next, &count));
    } else {
        say(r, end == END_BROKEN ? FATX_P_BROKEN_CHAIN : FATX_P_SHORT_CHAIN, last ? last : n->first, n->name);
        if (!repair) return FATX_OK;
    }
    {
        uint32_t size = count < need ? count * v->g.cluster_size : n->size;
        TRY(fx_dirent_link(v, n->dirent, count ? n->first : 0, size));
        TRY(fx_barrier(v));
        if (end == END_BROKEN && count) TRY(fx_fat_set(v, last, EOC));
    }
    return save(v, r);
}

static int check_dir(fatx_vol *v, walk *w, int repair, fatx_report *r, uint32_t first)
{
    uint32_t c = first, i, steps = 0; uint8_t e[64]; fatx_node n;
    /* la chaine du dossier est deja tracee et saine jusqu'a son dernier cluster marque */
    for (;;) {
        for (i = 0; i < v->g.cluster_size / 64; i++) {
            uint64_t at = fx_off(v, c) + i * 64u;
            TRY(fx_rw(v, at, e, 64, 0));
            if (e[0] == 0xFF || e[0] == 0) return FATX_OK;
            if (e[0] == DELETED) continue;
            fx_parse(v, e, at, first, &n);
            if (!fx_name_ok(e + 2, e[0]) || (n.first && !fx_valid(v, n.first)) || (n.attr & FATX_ATTR_DIR && !n.first)) {
                say(r, FATX_P_BAD_ENTRY, c, "");
                if (repair) { TRY(fx_dirent_kill(v, at)); TRY(save(v, r)); }
                continue;
            }
            if (!(n.attr & FATX_ATTR_DIR)) { r->files++; TRY(check_file(v, w, repair, r, &n)); continue; }
            r->dirs++;
            {
                uint32_t count, last, next; int end;
                if (bit(w->seen, n.first)) {
                    int d;
                    TRY(d = duplicate(v, w, repair, r, &n));
                    if (d) continue;
                    say(r, FATX_P_CROSSLINK, n.first, n.name);
                    if (repair) { TRY(fx_dirent_kill(v, at)); TRY(save(v, r)); }
                    continue;
                }
                TRY(trace(v, w, n.first, v->g.clusters, &count, &last, &next, &end));
                if (end != END_OK) {
                    say(r, end == END_CROSS ? FATX_P_CROSSLINK : FATX_P_BROKEN_CHAIN, last ? last : n.first, n.name);
                    if (repair) {
                        if (count) TRY(fx_fat_set(v, last, EOC)); else TRY(fx_dirent_kill(v, at));
                        TRY(save(v, r));
                    }
                }
                if (count) { TRY(push(v, w, n.first)); }
            }
        }
        {
            uint32_t nx;
            TRY(fx_fat_get(v, c, &nx));
            if (!fx_valid(v, nx) || ++steps >= v->g.clusters) return FATX_OK;
            c = nx;
        }
    }
}
static int check_inner(fatx_vol *v, walk *w, int repair, fatx_report *r)
{
    uint32_t count, last, next, c, x, lost = 0; int end;
    TRY(trace(v, w, v->root, v->g.clusters, &count, &last, &next, &end));
    if (end != END_OK || !count) {
        say(r, FATX_P_ROOT, v->root, "/");
        if (repair) { TRY(fx_fat_set(v, count ? last : v->root, EOC)); TRY(save(v, r)); }
        if (!count) setbit(w->seen, v->root);
    }
    TRY(push(v, w, v->root));
    while (w->top) TRY(check_dir(v, w, repair, r, w->stack[--w->top]));
    for (c = 1; c <= v->g.clusters; c++) {
        TRY(fx_fat_get(v, c, &x));
        if (!x || bit(w->seen, c)) continue;
        if (x == 0xFFFFFFF7u) continue;                          /* cluster defectueux */
        if (x != EOC && !fx_valid(v, x)) {
            say(r, FATX_P_BAD_FAT_VALUE, c, "");
            if (repair) { TRY(fx_fat_set(v, c, EOC)); r->fixed++; }  /* reste attribue ; vide a la fin */
        }
        lost++;
    }
    r->lost_clusters = lost;
    if (lost) say(r, FATX_P_LOST, lost, "");
    if (lost && repair && r->severe == w->dups) {
        for (c = 1; c <= v->g.clusters; c++) {
            TRY(fx_fat_get(v, c, &x));
            if (x && x != 0xFFFFFFF7u && !bit(w->seen, c)) TRY(fx_fat_set(v, c, 0));
        }
        r->fixed++;
    }
    return repair ? fx_barrier(v) : FATX_OK;
}
int fatx_check(fatx_vol *v, int repair, fatx_report *r)
{
    walk w; uint32_t bytes = v->g.clusters / 8 + 1; int e = FATX_ENOMEM;
    r->files = r->dirs = r->severe = r->benign = r->lost_clusters = r->fixed = 0;
    if (repair && (v->readonly || v->failed)) return FATX_EROFS;
    memset(&w, 0, sizeof w);
    w.cap = 64;
    w.stack = v->io.alloc(v->io.ctx, w.cap * sizeof *w.stack);
    w.seen = v->io.alloc(v->io.ctx, bytes);
    if (w.stack && w.seen) {
        memset(w.seen, 0, bytes);
        e = check_inner(v, &w, repair, r);
    }
    if (w.stack) v->io.release(v->io.ctx, w.stack);
    if (w.seen) v->io.release(v->io.ctx, w.seen);
    return e;
}
