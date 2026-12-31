/* FATX for Windows - verification et reparation. */
#include "fatx_int.h"

typedef struct { uint32_t *stack; uint32_t top, cap; uint8_t *seen; int hit, past; } walk;
/* hit : la chaine suivie passe par une zone gardee ; past : des donnees continuent apres la fin de la partition */

static int bit(const uint8_t *m, uint32_t c) { return m[c >> 3] >> (c & 7) & 1; }
static void setbit(uint8_t *m, uint32_t c) { m[c >> 3] |= (uint8_t)(1u << (c & 7)); }

static void say(fatx_report *r, int code, uint32_t c, const char *name)
{
    if (code >= 100) r->benign++; else r->severe++;
    if (r->on_problem) r->on_problem(r->ctx, code, c, name);
}
static int in_zone(const fatx_vol *v, uint32_t c)
{
    int i; uint64_t o = fx_off(v, c);
    for (i = 0; i < v->zone_count; i++) if (o < v->zones[i].off + (v->zones[i].real ? v->zones[i].real : v->zones[i].len) && o + v->g.cluster_size > v->zones[i].off) return 1;
    return 0;
}
static int vol_read(void *c, uint64_t off, void *b, uint32_t n) { return fx_rw(c, off, b, n, 0); }
int fatx_reserve(fatx_vol *v, const fatx_zone *z, int count, int write)
{
    int i, pass, used = 0; uint64_t c, last, end; uint32_t x; uint8_t *b; fatx_fve *f;
    if (!fatx_zones_fit(&v->g, z, count)) return FATX_EINVAL;
    v->zones = z; v->zone_count = count;
    if (!(b = v->io.alloc(v->io.ctx, FATX_PAGE + sizeof *f))) return FATX_ENOMEM;
    f = (fatx_fve *)(b + FATX_PAGE); fatx_fve_open(f, vol_read, v, &v->g, v->big_endian, v->root, b);
    for (pass = 0; pass < 2; pass++) {
        for (i = 0; i < count; i++) {
            c = (z[i].off - v->g.data_off) / v->g.cluster_size + 1; last = (z[i].off + z[i].len - 1 - v->g.data_off) / v->g.cluster_size + 1;
            /* au-dela de la partie vraiment gardee, la marge est reservee seulement si elle est libre */
            end = (z[i].off + (z[i].real ? z[i].real : z[i].len) - 1 - v->g.data_off) / v->g.cluster_size + 1;
            for (; c <= last && c <= v->g.clusters; c++) {
                int e = fx_fat_get(v, (uint32_t)c, &x);
                if (!e && !pass) used += x && x != 0xFFFFFFF7u && c <= end && !fatx_fve_holds(f, (uint32_t)c);
                else if (!e && !x) e = fx_fat_set(v, (uint32_t)c, 0xFFFFFFF7u);
                if (e) { v->io.release(v->io.ctx, b); return e; }
            }
        }
        if (used || !write) break;
    }
    v->io.release(v->io.ctx, b);
    if (used || !write) return used;
    return fx_barrier(v);
}
/* c est apres le dernier cluster : la suite de la chaine y est-elle pourtant entiere dans la table ? Alors la partition
 * etait plus grande au formatage. need : clusters attendus a partir de c, 0 si on ne le sait pas */
static int beyond(fatx_vol *v, uint32_t c, uint32_t need)
{
    uint8_t e[4]; uint32_t es = v->g.entry_size, map = (uint32_t)(v->g.fat_len / es), n, x;
    if (c <= v->g.clusters) return 0;
    for (n = 1; c && c < map && n < map; n++, c = x) {
        TRY(fx_rw(v, FATX_PAGE + (uint64_t)c * es, e, es, 0));
        x = es == 4 ? fx_rd32(v, e) : v->big_endian ? (uint32_t)(e[0] << 8 | e[1]) : (uint32_t)(e[1] << 8 | e[0]);
        if (x == (es == 4 ? EOC : 0xFFFFu)) return !need || n == need;
    }
    return 0;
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
static int duplicate(fatx_vol *v, int repair, fatx_report *r, fatx_node *n)
{
    fatx_node o, tmp; int e = locate(v, v->root, n->first, n->dirent, &o), kill_other;
    if (e <= 0) return e;
    say(r, FATX_P_DUPLICATE, n->first, n->name);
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
/* parcourt une chaine en marquant ses clusters ; s'arrete au premier defaut. need : longueur attendue, ou 0 */
static int trace(fatx_vol *v, walk *w, uint32_t first, uint32_t limit, uint32_t need, uint32_t *count, uint32_t *last,
                 uint32_t *next, int *end)
{
    uint32_t c = first;
    *count = 0; *last = 0; *next = 0; *end = END_OK; w->hit = 0;
    while (*count < limit) {
        uint32_t nx;
        if (!fx_valid(v, c)) { *end = END_BROKEN; return FATX_OK; }
        if (bit(w->seen, c)) { *end = END_CROSS; *next = c; return FATX_OK; }
        TRY(fx_fat_get(v, c, &nx));
        if (v->zone_count && in_zone(v, c)) { if (nx == 0xFFFFFFF7u) { *end = END_BROKEN; return FATX_OK; } w->hit = 1; }
        if (nx == 0 || (nx != EOC && !fx_valid(v, nx))) {       /* cluster lisible mais non termine */
            int far;
            if (nx == 0) { *end = END_BROKEN; return FATX_OK; }
            far = need && need <= *count + 1 ? 0 : beyond(v, nx, need ? need - *count - 1 : 0);
            TRY(far); w->past |= far;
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
    uint32_t need = clusters_for(v, n->size), count, last, next, cap; int end, fve = v->zone_count && fatx_fve_name((const uint8_t *)n->name, (uint32_t)strlen(n->name));
    if (!n->first) {
        if (!n->size) return FATX_OK;
        say(r, FATX_P_SHORT_CHAIN, 0, n->name);
        if (repair) { TRY(fx_dirent_link(v, n->dirent, 0, 0)); return save(v, r); }
        return FATX_OK;
    }
    if (fx_valid(v, n->first) && bit(w->seen, n->first)) {
        int d = duplicate(v, repair, r, n);
        if (d) return d < 0 ? d : FATX_OK;           /* sinon : traite plus bas comme croisement */
    }
    cap = need ? need : 1;                       /* fichier vide avec un cluster : tolere */
    TRY(trace(v, w, n->first, cap, need, &count, &last, &next, &end));
    if (w->hit && !fve) say(r, FATX_P_RESERVED, n->first, n->name);        /* ses zones peuvent etre dans ses propres fichiers */
    if (end == END_OK && count == cap) {
        uint32_t nx;
        TRY(fx_fat_get(v, last, &nx));
        if (nx == EOC) return FATX_OK;
        say(r, FATX_P_LONG_CHAIN, nx, n->name);  /* l'exces devient perdu, puis recupere */
        if (repair) { TRY(fx_fat_set(v, last, EOC)); return save(v, r); }
        return FATX_OK;
    }
    if (end == END_CROSS) {
        say(r, FATX_P_CROSSLINK, next, n->name);
        if (!repair || fve) return FATX_OK;        /* BitLocker sait seul ou sont ses zones : ne jamais les recopier ailleurs */
        TRY(uncross(v, w, n, count, need, last, next, &count));
    } else {
        say(r, end == END_BROKEN ? FATX_P_BROKEN_CHAIN : FATX_P_SHORT_CHAIN, last ? last : n->first, n->name);
        if (!repair || fve) return FATX_OK;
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
                int far;
                if (fx_name_ok(e + 2, e[0])) { TRY(far = beyond(v, n.first, n.attr & FATX_ATTR_DIR ? 0 : clusters_for(v, n.size))); w->past |= far; }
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
                    TRY(d = duplicate(v, repair, r, &n));
                    if (d) continue;
                    say(r, FATX_P_CROSSLINK, n.first, n.name);
                    if (repair) { TRY(fx_dirent_kill(v, at)); TRY(save(v, r)); }
                    continue;
                }
                TRY(trace(v, w, n.first, v->g.clusters, 0, &count, &last, &next, &end));
                if (w->hit) say(r, FATX_P_RESERVED, n.first, n.name);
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
/* ---------- clusters perdus ---------- */
/* tail : clusters qui ont un predecesseur ; child : dossiers cites par un dossier perdu.
 * last, slot : dernier cluster du dossier FOUND.nnn en cours et nombre d'entrees ecrites (0 : pas de dossier). */
typedef struct { uint8_t *tail, *child; uint32_t last, slot, stamp; } found;

/* 1 si le cluster est perdu, *x = sa valeur dans la table */
static int is_lost(fatx_vol *v, const walk *w, uint32_t c, uint32_t *x)
{ TRY(fx_fat_get(v, c, x)); return *x && *x != 0xFFFFFFF7u && !bit(w->seen, c); }

static void number(char *p, uint32_t n, int digits) { while (digits--) { p[digits] = (char)('0' + n % 10); n /= 10; } }

/* cree le premier dossier FOUND.nnn libre ; FATX_ENOSPC s'il n'y a pas la place */
static int found_open(fatx_vol *v, walk *w, found *f)
{
    char path[] = "/FOUND.000"; fatx_node n; uint32_t i, c; int e = FATX_OK;
    for (i = 0; i < 1000; i++) { number(path + 7, i, 3); if ((e = fatx_lookup(v, path, &n)) != FATX_OK) break; }
    if (i == 1000) return FATX_ENOSPC;
    if (e != FATX_ENOENT) return e;
    e = fatx_mkdir(v, path);
    /* la racine a pu recevoir un cluster, meme en cas d'echec : il n'est pas perdu */
    for (c = v->root, i = 0; fx_valid(v, c) && i < v->g.clusters; i++) { setbit(w->seen, c); TRY(fx_fat_get(v, c, &c)); }
    if (e) return e;
    TRY(fatx_lookup(v, path, &n));
    setbit(w->seen, n.first);
    f->last = n.first; f->slot = 0; f->stamp = n.mtime;
    return FATX_OK;
}
/* garantit la place d'une entree, avant de toucher a la chaine ; FATX_ENOSPC sinon */
static int found_room(fatx_vol *v, walk *w, found *f)
{
    uint32_t c = v->hint, i;
    if (!f->last || f->slot == FATX_DIR_MAX) return found_open(v, w, f);
    if (!f->slot || f->slot % (v->g.cluster_size / 64)) return FATX_OK;
    for (i = 0; i < v->g.clusters; i++) { c = c >= v->g.clusters ? 1 : c + 1; if (!fx_used(v, c)) break; }
    if (i == v->g.clusters) return FATX_ENOSPC;
    memset(v->bounce, 0xFF, v->g.cluster_size);
    TRY(fx_rw(v, fx_off(v, c), v->bounce, v->g.cluster_size, 1));
    TRY(fx_fat_set(v, c, EOC));
    TRY(fx_barrier(v));
    TRY(fx_fat_set(v, f->last, c));
    TRY(fx_barrier(v));
    setbit(w->seen, c); v->hint = f->last = c;
    return FATX_OK;
}
/* note une chaine terminee, dans la place garantie par found_room */
static int found_add(fatx_vol *v, found *f, fatx_report *r, uint32_t first, uint32_t size, int dir)
{
    fatx_node n;
    memset(&n, 0, sizeof n);
    if (dir) { memcpy(n.name, "DIR0000.CHK", 12); number(n.name + 3, r->saved_dirs++ % 10000, 4); n.attr = FATX_ATTR_DIR; r->dirs++; }
    else { memcpy(n.name, "FILE0000.CHK", 13); number(n.name + 4, r->saved_files++ % 10000, 4); r->files++; }
    n.dirent = fx_off(v, f->last) + f->slot++ % (v->g.cluster_size / 64) * 64u;
    n.first = first; n.size = size; n.ctime = n.mtime = n.atime = f->stamp;
    TRY(fx_dirent_put(v, &n));
    return save(v, r);
}
/* chaque chaine perdue s'arrete avant un cluster libre, utilise, ou deja suivi par une autre */
static int link_up(fatx_vol *v, walk *w, found *f)
{
    uint32_t c, x, y; int l;
    memset(f->tail, 0, v->g.clusters / 8 + 1);
    for (c = 1; c <= v->g.clusters; c++) {
        TRY(l = is_lost(v, w, c, &x));
        if (!l || x == EOC) continue;
        l = 0;
        if (fx_valid(v, x) && x != c && !bit(f->tail, x)) TRY(l = is_lost(v, w, x, &y));
        if (l) setbit(f->tail, x); else TRY(fx_fat_set(v, c, EOC));
    }
    return fx_barrier(v);
}
/* 1 si la chaine se lit entierement comme un dossier, avec au moins une entree, et que tout ce qu'il cite
 * est perdu aussi. mark_dirs : note ses sous-dossiers */
static int looks_dir(fatx_vol *v, const walk *w, found *f, uint32_t c, int mark_dirs)
{
    uint8_t e[64]; fatx_node n; uint32_t i, x, seen = 0, steps = 0;
    for (;;) {
        for (i = 0; i < v->g.cluster_size / 64; i++) {
            uint64_t at = fx_off(v, c) + i * 64u; int l = 0;
            TRY(fx_rw(v, at, e, 64, 0));
            if (e[0] == 0xFF || e[0] == 0) return seen != 0;
            if (e[0] == DELETED) continue;
            if (!fx_name_ok(e + 2, e[0]) || e[1] & 0xC8) return 0;
            fx_parse(v, e, at, c, &n);
            if (fx_valid(v, n.first)) TRY(l = is_lost(v, w, n.first, &x));
            if (n.first ? !l || bit(f->tail, n.first) : n.size || n.attr & FATX_ATTR_DIR) return 0;
            if (mark_dirs && n.attr & FATX_ATTR_DIR) setbit(f->child, n.first);
            seen++;
        }
        TRY(fx_fat_get(v, c, &x));
        if (!fx_valid(v, x) || ++steps > FATX_DIR_MAX) return seen != 0;
        c = x;
    }
}
/* un dossier perdu garde ses noms : il est verifie et repare avec tout ce qu'il contient */
static int save_dir(fatx_vol *v, walk *w, found *f, fatx_report *r, uint32_t c)
{
    uint32_t count, last, next; int end;
    TRY(found_room(v, w, f));
    TRY(trace(v, w, c, v->g.clusters, 0, &count, &last, &next, &end));
    TRY(found_add(v, f, r, c, 0, 1));
    TRY(push(v, w, c));
    while (w->top) TRY(check_dir(v, w, 1, r, w->stack[--w->top]));
    return FATX_OK;
}
/* une chaine devient un fichier, ou plusieurs au-dela de 4 Gio ; une boucle est coupee */
static int save_chain(fatx_vol *v, walk *w, found *f, fatx_report *r, uint32_t c)
{
    uint32_t cap = 0xFFFFFFFFu / v->g.cluster_size;
    while (fx_valid(v, c) && !bit(w->seen, c)) {
        uint32_t first = c, count = 0, last = c, x = EOC;
        TRY(found_room(v, w, f));
        while (count < cap && fx_valid(v, c) && !bit(w->seen, c)) {
            setbit(w->seen, c); last = c; count++;
            TRY(fx_fat_get(v, c, &x)); c = x;
        }
        if (x != EOC) { TRY(fx_fat_set(v, last, EOC)); TRY(fx_barrier(v)); }
        TRY(found_add(v, f, r, first, count * v->g.cluster_size, 0));
    }
    return FATX_OK;
}
/* 0 : reperer les dossiers ; 1 : garder ceux qu'aucun autre ne cite ; 2 : les autres ; 3 : le reste, en fichiers ; 4 : boucles */
static int recover_inner(fatx_vol *v, walk *w, found *f, fatx_report *r)
{
    uint32_t c, x; int pass, l;
    TRY(found_room(v, w, f));                    /* sans place, ne rien toucher */
    for (pass = 0; pass < 5; pass++) {
        if (pass == 0 || pass == 3) TRY(link_up(v, w, f));       /* 3 : exces retires des fichiers des dossiers gardes */
        for (c = 1; c <= v->g.clusters; c++) {
            TRY(l = is_lost(v, w, c, &x));
            if (!l || (pass < 4 && bit(f->tail, c)) || (pass == 1 && bit(f->child, c))) continue;
            if (pass >= 3) { TRY(save_chain(v, w, f, r, c)); continue; }
            TRY(l = looks_dir(v, w, f, c, 0));
            if (l && !pass) TRY(looks_dir(v, w, f, c, 1)); else if (l) TRY(save_dir(v, w, f, r, c));
        }
    }
    return FATX_OK;
}
static int recover(fatx_vol *v, walk *w, fatx_report *r)
{
    found f; uint32_t c, x, bytes = v->g.clusters / 8 + 1; int e = FATX_ENOMEM, l;
    memset(&f, 0, sizeof f);
    f.tail = v->io.alloc(v->io.ctx, bytes);
    f.child = v->io.alloc(v->io.ctx, bytes);
    if (f.tail && f.child) { memset(f.child, 0, bytes); e = recover_inner(v, w, &f, r); }
    if (f.tail) v->io.release(v->io.ctx, f.tail);
    if (f.child) v->io.release(v->io.ctx, f.child);
    if (e != FATX_OK && e != FATX_ENOSPC) return e;
    r->unsaved_clusters = 0;
    for (c = 1; c <= v->g.clusters; c++) { TRY(l = is_lost(v, w, c, &x)); r->unsaved_clusters += (uint32_t)l; }
    return FATX_OK;
}
static int check_inner(fatx_vol *v, walk *w, int repair, fatx_report *r)
{
    uint32_t count, last, next, c, x, lost = 0; int end;
    TRY(trace(v, w, v->root, v->g.clusters, 0, &count, &last, &next, &end));
    if (w->hit) say(r, FATX_P_RESERVED, v->root, "/");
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
            if (repair) { TRY(fx_fat_set(v, c, EOC)); r->fixed++; }  /* reste attribue ; recupere ensuite */
        }
        lost++;
    }
    r->lost_clusters = lost;
    if (lost) say(r, FATX_P_LOST, lost, "");
    r->unsaved_clusters = lost;
    if (lost && repair) TRY(recover(v, w, r));
    return repair ? fx_barrier(v) : FATX_OK;
}
static int check_once(fatx_vol *v, int repair, fatx_report *r)
{
    walk w; uint32_t bytes = v->g.clusters / 8 + 1; int e = FATX_ENOMEM;
    r->files = r->dirs = r->severe = r->benign = r->lost_clusters = r->fixed = 0;
    r->saved_files = r->saved_dirs = r->unsaved_clusters = 0;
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
    if (w.past && !v->moved) { v->moved = FATX_CUT; v->readonly = 1; }
    return e;
}
int fatx_check(fatx_vol *v, int repair, fatx_report *r)
{
    if (repair) {                               /* d'abord sans rien ecrire : la partition a-t-elle ete reduite ? */
        fatx_report t;
        memset(&t, 0, sizeof t);
        if (!v->readonly && !v->failed) TRY(check_once(v, 0, &t));
        if (v->readonly || v->failed) return FATX_EROFS;
    }
    return check_once(v, repair, r);
}
