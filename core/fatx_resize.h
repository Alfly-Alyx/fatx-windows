/* FATX for Windows - changement de taille d'un volume non monte, avec reprise apres une interruption. Outils seulement.
 *
 * La longueur de la table depend de la taille : en changer deplace toutes les donnees de la meme distance. Les numeros de
 * clusters, eux, ne changent pas.
 *  1. fxr_prepare : verifie, libere les clusters qui n'auront plus de place (copie, bascule d'un pointeur, liberation : le
 *     volume reste valide), puis remplace l'en-tete par une marque. Plus aucun systeme ne reconnait alors le volume.
 *  2. l'appelant agrandit la partition, s'il s'agit d'agrandir.
 *  3. fxr_slide : note une copie de l'ancienne table dans la partie du volume qui n'est qu'a l'une des deux tailles, puis deplace
 *     les donnees par lots. Chaque lot est d'abord copie dans cette partie, avec un enregistrement d'un secteur.
 *  4. l'appelant reduit la partition, s'il s'agit de reduire.
 *  5. fxr_finish : remet l'en-tete.
 * Apres une interruption, reprendre selon fxr_state : chaque etape peut etre relancee. */
#ifndef FATX_RESIZE_H
#define FATX_RESIZE_H
#include "fatx.h"
#define FXR_MAGIC "RESIZEFX"                    /* 8 octets, au debut du volume */
enum { FXR_NONE, FXR_MARKED, FXR_SLIDING, FXR_DONE };
/* Etat lu sur le disque, ou une erreur. FXR_NONE : pas de marque. from, to : tailles de l'operation */
int fxr_state(const fatx_io *io, uint32_t sector, uint64_t *from, uint64_t *to);
/* Taille d'origine d'un volume dont la partition a deja change : agrandie par un autre outil, ou changee par Windows et notee. FATX_EINVAL : ce n'est pas le cas */
int fxr_origin(const fatx_io *io, uint32_t sector, uint64_t size, uint64_t *from);
/* Rien n'est ecrit avant que tout soit verifie. FATX_ENOSPC : les fichiers ne tiennent pas. FATX_EINVAL : changement trop
 * petit, ou partie reservee (BitLocker) apres la nouvelle fin. FATX_ECORRUPT : reparer d'abord */
int fxr_prepare(const fatx_io *io, uint32_t sector, uint64_t from, uint64_t to);
/* La plus petite taille possible, multiple de unit ; from si le volume ne peut pas etre reduit. Et la plus petite taille possible au-dessus de from, 0 si aucune */
int fxr_limits(const fatx_io *io, uint32_t sector, uint64_t from, uint64_t unit, uint64_t *smallest, uint64_t *larger);
/* Reduire, quand Windows a deja reduit la partition apres avoir demande au driver d'en liberer la fin (fatx_noted) : tout se
 * passe dans la place qui reste. from : taille d'avant, donnee par fxr_origin. FATX_EROFS : un fichier est apres la fin */
int fxr_prepare_cut(const fatx_io *io, uint32_t sector, uint64_t from, uint64_t to);
/* Place a laisser libre a la fin du volume reduit pour que fxr_prepare_cut reussisse toujours */
#define FXR_ROOM(fat_len) (2 * 4096ull + (fat_len) + (2ull << 20))         /* un cluster a 1 Mio au plus */
int fxr_cancel(const fatx_io *io, uint32_t sector, uint64_t size);              /* FXR_MARKED seulement */
int fxr_slide(const fatx_io *io, uint32_t sector, uint64_t size);
int fxr_finish(const fatx_io *io, uint32_t sector, uint64_t size);
/* BitLocker : ses zones (fatx_bitlocker_zones), a fixer avant fxr_limits et fxr_prepare, 0 sinon. Elles ne bougent pas sur le disque, et les
 * clusters qui les recouvrent changent : ses fichiers FVE2 sont effaces et leurs zones marquees defectueuses, comme au formatage ; BitLocker
 * refait ces fichiers au montage suivant. Une coupure entre les deux laisse les zones sur des clusters perdus : volume
 * en lecture seule, fichiers lisibles, et fxr_prepare finit le travail */
extern const fatx_zone *fxr_zones; extern int fxr_zone_count;
/* BitLocker peut deplacer ses zones pendant l'operation : relit fxr_zones avant chaque lot ; -1, lecture impossible ; peut etre NULL. Une zone
 * sur des donnees, a leur ancienne ou a leur nouvelle place : FATX_EMOVED, rien n'est ecrit de plus et fxr_slide peut etre relance */
extern int (*fxr_reread)(void);
extern uint32_t fxr_batch;                      /* octets par lot */
extern uint32_t fxr_evacuated, fxr_moved;       /* clusters, pour les essais */
extern void (*fxr_progress)(uint64_t done, uint64_t total);     /* clusters ; peut etre NULL */
#endif
