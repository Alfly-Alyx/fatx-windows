/* FATX for Windows - coeur FATX portable (Xbox / Xbox 360).
 * Aucune dependance au systeme : toutes les E/S passent par fatx_io.
 * Non reentrant : l'appelant serialise les acces a un meme volume. */
#ifndef FATX_CORE_H
#define FATX_CORE_H
#include <stddef.h>
#include <stdint.h>

#define FATX_NAME_MAX      42u
#define FATX_DIR_MAX       4096u          /* elements par dossier */
#define FATX_FILE_MAX      0xFFFFFFFFu
#define FATX_ATTR_READONLY 0x01u
#define FATX_ATTR_HIDDEN   0x02u
#define FATX_ATTR_SYSTEM   0x04u
#define FATX_ATTR_DIR      0x10u
#define FATX_ATTR_ARCHIVE  0x20u

enum { FATX_OK = 0, FATX_EIO = -1, FATX_ENOMEM = -2, FATX_EFORMAT = -3, FATX_ENOENT = -4,
       FATX_EEXIST = -5, FATX_ENOSPC = -6, FATX_EINVAL = -7, FATX_ENOTDIR = -8, FATX_EISDIR = -9,
       FATX_ENOTEMPTY = -10, FATX_ECORRUPT = -11, FATX_EROFS = -12, FATX_EFBIG = -13 };

typedef struct fatx_io {
    void *ctx;
    /* offsets relatifs au debut de la partition, alignes sur le secteur ; 0 = succes */
    int (*read)(void *ctx, uint64_t off, void *buf, size_t len);
    int (*write)(void *ctx, uint64_t off, const void *buf, size_t len);
    /* doit garantir la persistance de toutes les ecritures precedentes */
    int (*flush)(void *ctx);
    void *(*alloc)(void *ctx, size_t len);
    void (*release)(void *ctx, void *p);
    /* date locale : {annee, mois, jour, heure, minute, seconde} ; peut etre NULL */
    void (*now)(void *ctx, uint16_t out[6]);
} fatx_io;

typedef struct fatx_geom {
    uint32_t sector, spc, cluster_size, clusters; /* clusters valides : 1..clusters */
    uint32_t entry_size;                          /* 2 ou 4 octets par entree de table */
    uint64_t fat_len, data_off;
} fatx_geom;

#define FATX_PAGE   4096u
#define FATX_NPAGES 16u
typedef struct fatx_page { uint64_t off; uint32_t used, dirty; uint8_t *data; } fatx_page;

typedef struct fatx_zone { uint64_t off, len; } fatx_zone;

typedef struct fatx_vol {
    fatx_io io;
    fatx_geom g;
    uint64_t size;
    uint32_t serial, root, free_count, hint, tick;
    int big_endian, readonly, failed;
    int moved;                          /* voir fatx_moved : le volume est alors en lecture seule */
    uint8_t *used;                      /* 1 bit par cluster */
    uint8_t *bounce;                    /* 1 cluster (au moins une page) */
    uint8_t *pages_mem;
    fatx_page page[FATX_NPAGES];
    const fatx_zone *zones; int zone_count;     /* parties du volume que le disque garde (fatx_reserve) */
} fatx_vol;

typedef struct fatx_node {
    uint64_t dirent;                    /* 0 = racine */
    uint32_t first, size, parent;       /* parent : premier cluster du dossier parent */
    uint32_t ctime, mtime, atime;
    uint8_t attr;
    char name[FATX_NAME_MAX + 1];
    uint32_t pos_idx, pos_clu;          /* dernier cluster parcouru (acceleration) */
} fatx_node;

typedef struct fatx_dir { uint32_t cluster, index, count, steps; int end; uint32_t first; } fatx_dir;

int  fatx_geometry(uint64_t part_size, uint32_t sector, uint32_t spc, fatx_geom *out);
/* lecture seule, off et len alignes sur le secteur ; 0 = succes */
typedef int (*fatx_reader)(void *ctx, uint64_t off, void *buf, uint32_t len);
typedef struct fatx_ident { uint32_t serial, live; int big_endian; } fatx_ident;       /* live : entrees lues dans la racine */
/* 1 si la signature d'un autre systeme (LUKS, RAID, ext, Btrfs, ZFS...) est a sa place. b : FATX_PAGE octets */
int  fatx_foreign(fatx_reader rd, void *ctx, uint64_t off, uint64_t size, uint8_t *b);
/* 1 si c'est un volume FATX, meme abime. 0 au moindre doute : autre systeme, ou en-tete que ni la table ni la racine
 * ne confirment. b : FATX_PAGE octets */
int  fatx_recognize(fatx_reader rd, void *ctx, uint64_t off, uint64_t size, uint32_t sector, uint8_t *b, fatx_ident *id);
/* La taille de la partition est-elle encore celle du formatage ? Un autre outil peut l'avoir changee sans toucher au volume.
 * FATX_MOVED : non, et g recoit la disposition d'origine, qui permet de lire. FATX_CUT : la table n'a pas bouge, mais des
 * fichiers continuent apres la fin. Dans les deux cas, ne rien ecrire et ne rien reparer : tout revient avec la taille d'origine.
 * 0 : rien de tel. b : FATX_MOVED_BUF octets */
/* Avant de changer la taille de la partition, Windows le demande au driver, qui le note dans l'en-tete avec la taille pour
 * laquelle le volume est encore dispose. fatx_noted : 1 si p, le premier secteur, a cette note. fatx_note : from = 0 l'efface */
int  fatx_noted(const uint8_t *p, uint64_t *from);
void fatx_note(uint8_t *p, uint64_t from);
#define FATX_MOVED     1
#define FATX_CUT       2
#define FATX_MOVED_BUF (65536u + FATX_PAGE)
int  fatx_moved(fatx_reader rd, void *ctx, uint64_t size, uint32_t sector, uint8_t *b, fatx_geom *g);
int  fatx_format(const fatx_io *io, uint64_t part_size, uint32_t sector, uint32_t spc,
                 int big_endian, uint32_t serial);
/* Parties du volume que le disque garde pour lui. Leurs clusters sont marques defectueux : rien n'y est jamais ecrit.
 * FATX_EINVAL si la table ou la racine tombe dessus (fatx_zones_fit) : essayer une autre taille de cluster. */
int  fatx_format_around(const fatx_io *io, uint64_t part_size, uint32_t sector, uint32_t spc,
                        int big_endian, uint32_t serial, const fatx_zone *zones, int count);
/* 1 si aucune zone ne touche l'en-tete, la table ou la racine */
int  fatx_zones_fit(const fatx_geom *g, const fatx_zone *zones, int count);
/* 1 si tous leurs clusters sont marques defectueux dans la table. b : FATX_PAGE octets */
int  fatx_zones_reserved(fatx_reader rd, void *ctx, const fatx_geom *g, int big_endian, const fatx_zone *zones, int count, uint8_t *b);
#define FATX_ZONES 4
/* Zones de BitLocker dans un volume deverrouille : trois de 64 Kio, et le debut deplace du volume, de 8 Kio, ou
 * de plusieurs Mio avec BitLocker To Go. rd lit le volume encore chiffre, b : 4096 octets, sector : du volume. Rend leur nombre, 0 si ce n'est pas BitLocker, -1 si elles sont illisibles. */
int  fatx_bitlocker_zones(fatx_reader rd, void *ctx, uint64_t part_size, uint32_t sector, uint8_t *b, fatx_zone *zones);
/* Taille du volume que BitLocker connait, 0 si inconnue. Plus petite que la partition : un outil l'a agrandie, et ce qui serait
 * ecrit dans la place ajoutee resterait en clair, ou deviendrait illisible. zones : rendues par fatx_bitlocker_zones, b : 4096 octets */
uint64_t fatx_bitlocker_size(fatx_reader rd, void *ctx, const fatx_zone *zones, uint8_t *b);
int  fatx_mount(fatx_vol *v, const fatx_io *io, uint64_t part_size, uint32_t sector, int readonly);
void fatx_unmount(fatx_vol *v);

int  fatx_lookup(fatx_vol *v, const char *path, fatx_node *out);
int  fatx_opendir(fatx_vol *v, const fatx_node *dir, fatx_dir *it);
int  fatx_readdir(fatx_vol *v, fatx_dir *it, fatx_node *out);      /* 1 = element, 0 = fin */

int  fatx_read(fatx_vol *v, fatx_node *n, uint32_t off, void *buf, uint32_t len, uint32_t *done);
#define FATX_W_ATOMIC 1u  /* la partie qui remplace des donnees existantes est ecrite par copie */
int  fatx_write(fatx_vol *v, fatx_node *n, uint32_t off, const void *buf, uint32_t len, unsigned flags);
int  fatx_truncate(fatx_vol *v, fatx_node *n, uint32_t size);
/* attributs et dates (format FATX brut) ; ignore pour la racine */
int  fatx_set_info(fatx_vol *v, fatx_node *n, uint8_t attr, uint32_t ctime, uint32_t mtime, uint32_t atime);
int  fatx_create(fatx_vol *v, const char *path, uint8_t attr, fatx_node *out);
int  fatx_mkdir(fatx_vol *v, const char *path);
int  fatx_unlink(fatx_vol *v, const char *path);
int  fatx_rename(fatx_vol *v, const char *from, const char *to, int replace);

enum { /* graves */
       FATX_P_BAD_ENTRY = 1, FATX_P_BROKEN_CHAIN, FATX_P_SHORT_CHAIN, FATX_P_CROSSLINK,
       FATX_P_DUPLICATE, FATX_P_BAD_FAT_VALUE, FATX_P_ROOT,
       FATX_P_RESERVED,          /* le fichier passe par une partie que le disque garde : ces donnees-la peuvent etre perdues */
       /* benins : espace perdu seulement */
       FATX_P_LONG_CHAIN = 100, FATX_P_LOST };
typedef struct fatx_report {
    uint32_t files, dirs, severe, benign, lost_clusters, fixed;
    uint32_t saved_files, saved_dirs, unsaved_clusters;     /* clusters perdus : recuperes dans FOUND.nnn, ou laisses faute de place */
    void (*on_problem)(void *ctx, int code, uint32_t cluster, const char *name);
    void *ctx;
} fatx_report;
/* repair = 0 : lecture seule. Sinon, comme chkdsk pour FAT, les chaines perdues deviennent des fichiers
 * FILEnnnn.CHK, ou des dossiers DIRnnnn.CHK avec leurs vrais noms, dans un dossier FOUND.nnn de la racine.
 * Un cluster perdu n'est jamais libere : sans place pour le noter, il reste en l'etat.
 * FATX_EROFS sans rien ecrire si v->moved : la partition n'a plus la taille du formatage. */
int  fatx_check(fatx_vol *v, int repair, fatx_report *r);
/* Volume cree sans tenir compte de ces zones : nombre de leurs clusters deja attribues, FATX_EINVAL si la table ou la
 * racine est dessus. S'il n'y en a aucun et que write vaut 1, les marque defectueux. Ensuite, fatx_check nomme les
 * fichiers concernes ; zones doit rester valable jusqu'a fatx_unmount. */
int  fatx_reserve(fatx_vol *v, const fatx_zone *zones, int count, int write);
#endif
