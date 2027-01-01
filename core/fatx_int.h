#ifndef FATX_INT_H
#define FATX_INT_H
#include "fatx.h"
#include <string.h>
#define EOC 0xFFFFFFFFu
#define DELETED 0xE5u
#define TRY(x) do { int e_ = (x); if (e_ < 0) return e_; } while (0)
uint32_t fx_rd32(const fatx_vol *v, const uint8_t *p);
void fx_wr32(const fatx_vol *v, uint8_t *p, uint32_t x);
int  fx_fat_get(fatx_vol *v, uint32_t c, uint32_t *next);
int  fx_fat_set(fatx_vol *v, uint32_t c, uint32_t next);
int  fx_barrier(fatx_vol *v);
int  fx_rw(fatx_vol *v, uint64_t off, void *buf, uint32_t len, int write);
int  fx_name_ok(const uint8_t *s, uint32_t n);
uint32_t fx_stamp(fatx_vol *v);
int  fx_dirent_put(fatx_vol *v, const fatx_node *n);
int  fx_dirent_kill(fatx_vol *v, uint64_t at);
int  fx_dirent_link(fatx_vol *v, uint64_t at, uint32_t first, uint32_t size);
void fx_parse(const fatx_vol *v, const uint8_t *e, uint64_t at, uint32_t parent, fatx_node *n);
static inline uint64_t fx_off(const fatx_vol *v, uint32_t c)
{ return v->g.data_off + (uint64_t)(c - 1) * v->g.cluster_size; }
static inline int fx_valid(const fatx_vol *v, uint32_t c) { return c >= 1 && c <= v->g.clusters; }
static inline int fx_used(const fatx_vol *v, uint32_t c) { return v->used[c >> 3] >> (c & 7) & 1; }
static inline void fx_mark(fatx_vol *v, uint32_t c, int u)
{
    uint8_t m = (uint8_t)(1u << (c & 7));
    if (u && !(v->used[c >> 3] & m)) { v->used[c >> 3] |= m; v->free_count--; }
    if (!u && (v->used[c >> 3] & m)) { v->used[c >> 3] &= (uint8_t)~m; v->free_count++; }
}
#endif
