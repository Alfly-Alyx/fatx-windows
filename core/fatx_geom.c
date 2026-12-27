/* FATX for Windows - geometrie d'un volume, commune aux outils et au driver. */
#include "fatx_int.h"

int fatx_geometry(uint64_t size, uint32_t sector, uint32_t spc, fatx_geom *g)
{
    uint64_t map, len;
    if ((sector != 512 && sector != 4096) || !spc || (spc & (spc - 1)) || spc > 1024 || size % sector)
        return FATX_EINVAL;
    memset(g, 0, sizeof *g);
    g->sector = sector; g->spc = spc; g->cluster_size = sector * spc;
    if (g->cluster_size > 1024u * 1024u) return FATX_EINVAL;
    map = size / g->cluster_size + 1;
    if (map >= 0xFFFFFFF0u) return FATX_EINVAL;
    g->entry_size = map < 0xFFF0u ? 2 : 4;
    len = (map * g->entry_size + FATX_PAGE - 1) / FATX_PAGE * FATX_PAGE;
    if (size < FATX_PAGE + len + g->cluster_size) return FATX_EINVAL;
    g->fat_len = len;
    g->data_off = FATX_PAGE + len;
    g->clusters = (uint32_t)((size - g->data_off) / g->cluster_size);
    if (g->clusters > map - 1) g->clusters = (uint32_t)(map - 1);
    return FATX_OK;
}
