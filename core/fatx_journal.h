/* FATX for Windows - journal des operations en cours, commun au driver et aux tests.
 *
 * Le fichier fatxfsd.jnl, a la racine du volume, est un fichier ordinaire pour la console. Avant qu'une
 * operation puisse laisser une trace incomplete, le driver y note ce qu'elle touche :
 *   - les zones de la table ou des clusters vont etre pris ou liberes ;
 *   - les fichiers dont la chaine peut depasser la taille (premier cluster) ;
 *   - le deplacement en cours (les deux entrees de dossier).
 * Au montage suivant, si quelque chose y figure, la reprise termine ou annule ces operations.
 *
 * Le journal ne contient jamais d'ancien contenu a recopier : il dit seulement ou regarder. Chaque
 * decision est prise d'apres l'etat reel du volume. Un journal perime (le disque a servi sur une console
 * entre-temps) ne peut donc rien abimer : un cluster n'est libere que si aucune entree de dossier et
 * aucune chaine du volume ne le designent. */
#ifndef FATX_JOURNAL_H
#define FATX_JOURNAL_H
#include "fatx.h"

#define FXJ_NAME     "fatxfsd.jnl"
#define FXJ_OLD_NAME "openfatx.jnl"            /* premieres versions : renomme par fxj_open */
#define FXJ_BLOCK    4096u
#define FXJ_SIZE     (2 * FXJ_BLOCK)           /* deux copies, ecrites a tour de role */
#define FXJ_FILES    256u
#define FXJ_REGIONS  (2048u * 8)
#define FXJ_DAMAGED  1u                        /* un vrai defaut a ete vu : reparation a demander. Une coupure n'en est pas un */

typedef struct fxj_block {                      /* petit-boutiste, sur le disque */
    char     magic[8];
    uint32_t version, crc;
    uint64_t seq;
    uint32_t serial, clusters, self, shift;     /* self : premier cluster de ce fichier */
    uint32_t move, move_first;                  /* deplacement en cours : 1 si present */
    uint64_t move_src, move_dst;                /* positions des entrees sur le volume */
    uint32_t move_srchash, move_dsthash;        /* des 44 premiers octets : longueur, attributs, nom */
    uint32_t flags;                             /* FXJ_DAMAGED */
    uint32_t mark;                              /* nombre au hasard, autre a chaque montage : une copie du disque ne l'a pas */
    uint8_t  pad0[320 - 80];
    uint32_t files[FXJ_FILES];
    uint8_t  regions[FXJ_REGIONS / 8];          /* 1 bit pour 2^shift clusters */
    uint8_t  pad1[FXJ_BLOCK - 320 - FXJ_FILES * 4 - FXJ_REGIONS / 8];
} fxj_block;

typedef struct fxj {
    fatx_io   io;
    fatx_geom g;
    uint32_t  root, serial;
    int       big_endian;
    uint64_t  dirent, data;                     /* positions de l'entree et du contenu */
    int       copy;                             /* derniere copie ecrite */
    uint64_t  last_seq;                         /* ce qu'elle contient : numero et controle */
    uint32_t  last_crc;
    fxj_block b;
} fxj;

typedef struct fxj_report { int ran, damaged, root; uint32_t freed, trimmed, moves; } fxj_report;

/* Ouvre le journal, fait la reprise s'il le faut, et le cree s'il n'existe pas. Le volume ne doit pas
 * etre en service. FATX_OK : *j est utilisable. FATX_ENOENT : pas de place pour un journal. Autre erreur :
 * reprise impossible, rien n'a ete libere et le journal reste en l'etat. r->root : la chaine de la racine est coupee, rien n'est lu ni ecrit. */
int fxj_open(fxj *j, const fatx_io *io, uint64_t size, uint32_t sector, fxj_report *r);
/* Avec io->write NULL, fxj_open n'ecrit rien : FATX_OK si le journal peut servir tel quel (rendre alors j->io.write),
 * FATX_EROFS s'il faudrait le creer, le renommer ou faire une reprise. */
/* Ecrit j->b sur le disque, puis vide le cache du disque. En cas d'echec, l'ancienne copie reste valable. */
int fxj_commit(fxj *j);
/* 1 si le disque a toujours la derniere copie ecrite, 0 sinon, ou une erreur. Ne lit que. */
int fxj_same(fxj *j);
/* Apres une reparation reussie : efface FXJ_DAMAGED s'il y est. Ne cree pas de journal et ne fait pas de reprise. */
int fxj_repaired(const fatx_io *io, uint64_t size, uint32_t sector);
/* 1 si le volume a un journal intact, ecrit pour cette taille et trouve a sa place : rien n'a bouge depuis. Ne lit que. */
int fxj_proves(const fatx_io *io, uint64_t size, uint32_t sector);
/* Marque une suite de clusters. Retourne 1 si j->b a change. */
int fxj_mark(fxj *j, uint32_t cluster, uint32_t count);
uint32_t fxj_hash(const uint8_t *dirent);
#endif
