/* FATX for Windows - recherche des partitions Xbox et Xbox 360 sur un disque entier.
 * Ces disques n'ont pas de table standard : les emplacements sont fixes dans la console. */
#ifndef FATX_PARTS_H
#define FATX_PARTS_H
#include "fatx.h"

#define FATX_PART_MAX     16
#define FATX_PART_SCRATCH 8192u     /* memoire de travail demandee a l'appelant */

typedef struct fatx_part {
    char name[17];
    uint64_t off, len;
    uint32_t serial;
    int big_endian, score;          /* score = 0 : racine vide, sinon nombre d'elements lus */
    int fixed;                      /* trouvee par sa seule place : rien au debut du disque ne la designe */
} fatx_part;

typedef fatx_reader fatx_part_read;

/* -1 : pas de volume FATX de cette taille ici ; sinon le score */
int fatx_part_check(fatx_part_read rd, void *ctx, uint64_t off, uint64_t len, uint32_t sector,
                    uint8_t *scratch, fatx_part *out);
/* Rend le nombre de partitions trouvees, ou FATX_EIO si le debut du disque est illisible. */
int fatx_part_find(fatx_part_read rd, void *ctx, uint64_t size, uint32_t sector,
                   uint8_t *scratch, fatx_part *out, int max);
#endif
