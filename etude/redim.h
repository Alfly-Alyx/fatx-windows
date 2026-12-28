/* Etude : changement de taille d'un volume FATX non monte, avec reprise apres une coupure. Prototype, hors du driver.
 *
 * Les numeros de clusters ne changent pas : la table grandit ou rapetisse, donc toutes les donnees glissent de la difference.
 *  1. redim_prepare : verifie, libere les clusters qui n'auront plus de place (copie, bascule d'un pointeur, liberation : le volume
 *     reste un volume FATX valide), puis remplace l'en-tete par une marque. A partir de la, aucun driver ne monte le volume.
 *  2. agrandir la partition, s'il s'agit d'agrandir.
 *  3. redim_glisser : copie de l'ancienne table et deux tampons dans la partie du volume qui n'est qu'a l'une des deux tailles. Chaque
 *     lot de donnees passe par un tampon, note par un enregistrement d'un secteur, avant d'etre ecrit a sa place.
 *  4. reduire la partition, s'il s'agit de reduire.
 *  5. redim_finir : remet l'en-tete.
 * Chaque etape peut etre relancee apres une coupure. */
#ifndef REDIM_H
#define REDIM_H
#include "../core/fatx.h"
enum { REDIM_RIEN, REDIM_MARQUE, REDIM_GLISSE, REDIM_FINI };   /* etat lu sur le disque ; RIEN : pas de marque */
int redim_etat(const fatx_io *io, uint32_t sector, uint64_t *s1, uint64_t *s2);
int redim_prepare(const fatx_io *io, uint32_t sector, uint64_t s1, uint64_t s2);
int redim_annuler(const fatx_io *io, uint32_t sector, uint64_t taille);
int redim_glisser(const fatx_io *io, uint32_t sector, uint64_t taille);
int redim_finir(const fatx_io *io, uint32_t sector, uint64_t taille);
extern uint32_t redim_tampon;           /* octets par lot */
extern uint32_t redim_evacues, redim_glisses;
#endif
