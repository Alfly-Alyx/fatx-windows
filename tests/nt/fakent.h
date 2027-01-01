/* Faux noyau minimal pour executer fatxfsd.sys dans un processus (Windows ou Wine).
   Un seul thread ; le travail differe est execute par fk_pump. */
#ifndef FAKENT_H
#define FAKENT_H
#include <ntifs.h>
#include <initguid.h>
#include <ntdddisk.h>
#include <mountmgr.h>
#include <ntddvol.h>

typedef struct { ULONGLONG off; ULONG len; UCHAR *data; } fk_write;   /* len = 0 : vidage du cache du disque ; bit 31 : TRIM, sans donnees */
typedef struct fk_disk {
    UCHAR *data; ULONGLONG size; ULONG sector; BOOLEAN ssd; ULONGLONG trimmed; ULONG range; void (*on_trim)(struct fk_disk *, ULONGLONG, ULONGLONG);
    PDEVICE_OBJECT dev;
    BOOLEAN removed, fail_reads, log, offline, removable, hotplug; const DRIVE_LAYOUT_INFORMATION_EX *layout;
    BOOLEAN gone;                    /* plus la, mais accepte encore d'etre vide : volume chiffre dont le disque est debranche */
    ULONG cut, cut_mode;             /* a l'ecriture numero cut : 1 = disque arrache, 2 = cette ecriture echoue, 3 = toutes echouent jusqu'a cut_mode = 0,
                                        4 et 5 = cette ecriture, ou le premier vidage qui la suit, echoue, et le disque perd une partie de son cache ; 6 = gone */
    fk_write *v, *v0; ULONG nv, capv, losses; BOOLEAN volatile_cache;     /* ecrit depuis le dernier vidage reussi, et ce qu'il y avait avant */
    fk_write *w; ULONG nw, capw;
    ULONG reads, writes, flushes, devctl;
    BOOLEAN readonly, fixed;         /* protege en ecriture ; volume reconnu a sa place seulement */
    BOOLEAN unit; ULONG changes;     /* support amovible remplace, que le disque n'a pas encore dit ; nombre de remplacements dits */
} fk_disk;

/* driver de volumes */
typedef struct { WCHAR name[64]; } fk_letter;
extern fk_letter fk_letters[26];                 /* lettres donnees par le faux gestionnaire de montage */
void fk_arrival(fk_disk *d, const WCHAR *name);  /* branche un disque */
NTSTATUS fk_removal(fk_disk *d, int what);       /* 0 : demande de retrait, 1 : annulation, 2 : retrait fait, 3 : table de partitions ou etat du disque change, 4 : support insere */
extern BOOLEAN fk_mm_auto, fk_mm_disabled; extern ULONG fk_mm_next; extern UCHAR fk_mm_id[2][512];   /* lettres donnees des l'arrivee ; montage automatique coupe ; demandes de lettre ; deux derniers identifiants */
PDEVICE_OBJECT fk_device(const WCHAR *name);
extern BOOLEAN fk_fve;                           /* le filtre de BitLocker est sous les volumes */
extern VOLUME_DISK_EXTENTS *fk_parts; extern NTSTATUS fk_parts_status;      /* reponse imposee : morceaux du volume, ou refus */
extern fk_disk *fk_raw;                          /* ce que montre le disque physique, sous un volume chiffre ; 0 : illisible */
extern UCHAR *fk_file_data; extern ULONGLONG fk_file_size; extern ULONG fk_file_flushes; extern int fk_file_open;
void fk_attach(fk_disk *v, PDEVICE_OBJECT dev);  /* pour ouvrir des fichiers sur un volume de fatxvol */
NTSTATUS fk_ioctl(PDEVICE_OBJECT d, ULONG code, void *in, ULONG il, void *ob, ULONG ol);

void out(const char *fmt, ...);
extern const WCHAR *fk_program;      /* nom du programme qui appelle */
__declspec(noreturn) void die(const char *fmt, ...);
void *fk_alloc(SIZE_T n);
void fk_free(void *p);
void fk_init(void);
void fk_new_disk(fk_disk *d, UCHAR *data, ULONGLONG size, ULONG sector);
void fk_cache_lose(fk_disk *d, ULONG seed); void fk_cache_empty(fk_disk *d); void fk_cache_put(fk_disk *d, ULONGLONG off, ULONG len);
NTSTATUS fk_mount(fk_disk *d);
extern BOOLEAN fk_fixed;
void fk_pump(void);                 /* files de travail */
void fk_timers(void);               /* declenche les minuteries armees */
BOOLEAN fk_lazy_write(ULONG seed);  /* ecrit une partie des pages modifiees, dans un ordre quelconque */
void fk_named(fk_disk *d, BOOLEAN on);
extern BOOLEAN fk_vieilles;       /* et aussi les pages entieres qui suivent, tant qu'une purge ne les retire pas */
extern BOOLEAN fk_tail;           /* le cache garde l'ancien contenu apres la nouvelle fin d'un fichier raccourci (vu sous Server 2022 et 2025 par un autre driver) */
extern void (*fk_attente)(void);
extern ULONG fk_retient, fk_retenues, fk_dodo; extern BOOLEAN fk_toutes;   /* purges refusees parce que Windows tient une page : nombre, ou ~0 pour toujours, des fichiers ou aussi des dossiers et de la table ; fk_dodo : attentes */
extern BOOLEAN fk_oublie;   /* les pages intactes partent avec le disque */
extern BOOLEAN fk_tard; extern ULONG fk_annonces; void fk_annonce(void); void fk_annoncer(PFILE_OBJECT f, ULONGLONG fin);
extern BOOLEAN fk_async, fk_tenir; extern ULONG fk_tenus, fk_tenus_max, fk_serre, fk_leves, fk_travaux; BOOLEAN fk_lacher(void);
extern ULONG fk_reserve; extern BOOLEAN fk_garde;          /* une page refusee a l'ecriture differee reste a ecrire, comme mesure sous Windows */
extern BOOLEAN fk_devance;        /* le cache ecrit de lui-meme, et oublie en cas de refus, juste avant le vidage d'une ecriture immediate */
extern BOOLEAN fk_forget;         /* une page refusee faute de memoire est oubliee par Windows, meme pendant un vidage demande ; 2 : une page refusee par le disque aussi */
extern BOOLEAN fk_modwriter;      /* fk_lazy_write joue le fil de Windows qui ecrit les pages modifiees */
extern ULONG fk_lost;               /* ecritures differees perdues */
extern void (*fk_ondie)(void); void fk_oom_pile(void); extern BOOLEAN fk_oom; extern ULONG fk_oom_back, fk_oom_at, fk_oom_len, fk_oom_n, fk_oom_denied; int fk_noroom(int raise); extern ULONG fk_slow; void fk_freeze(ULONG64 t);   /* memoire refusee : fk_oom, puis les demandes at a at + len - 1 */
extern BOOLEAN fk_keep; ULONG fk_maps(void); void fk_dirty(void); ULONG fk_leaks(void); ULONG fk_blocks(ULONG *bytes, BOOLEAN show);
extern CHAR *fk_journal; extern ULONG fk_journal_level, fk_journal_size, fk_journal_writes, fk_journal_renames; extern BOOLEAN fk_journal_fail;
ULONG fk_crash_data(PVOID *p);     /* ce que le driver ajoute au fichier de vidage */
void fk_dump(void);                 /* fichiers et caches encore presents */
ULONG fk_locked_resources(void);
extern PDRIVER_OBJECT fk_driver;
extern BOOLEAN fk_trace;

/* appels vus par les programmes */
typedef struct { PFILE_OBJECT fo; ULONG_PTR info; } fk_file;
extern USHORT fk_share;
NTSTATUS nt_open(fk_disk *d, const char *path, ACCESS_MASK access, ULONG disposition, ULONG options, ULONG attr, fk_file *f);
NTSTATUS nt_envoi(fk_file *f, UCHAR mj, ULONGLONG off, void *buf, ULONG len, PIO_STATUS_BLOCK io, PKEVENT e);
NTSTATUS nt_read(fk_file *f, ULONGLONG off, void *buf, ULONG len, BOOLEAN nocache, ULONG *got);
NTSTATUS nt_mapping(fk_file *f, ULONGLONG size); PMDL nt_mdl(fk_file *f, ULONGLONG off, ULONG n); NTSTATUS nt_mdl_end(fk_file *f, ULONGLONG off, PMDL m);
NTSTATUS nt_write(fk_file *f, ULONGLONG off, const void *buf, ULONG len, BOOLEAN nocache);
NTSTATUS nt_dir(fk_file *f, const char *pattern, BOOLEAN restart, void *buf, ULONG len, ULONG *got);
NTSTATUS nt_qinfo(fk_file *f, FILE_INFORMATION_CLASS c, void *buf, ULONG len, ULONG *got);
NTSTATUS nt_sinfo(fk_file *f, FILE_INFORMATION_CLASS c, void *buf, ULONG len, PFILE_OBJECT target, BOOLEAN replace);
NTSTATUS nt_qvol(fk_file *f, FS_INFORMATION_CLASS c, void *buf, ULONG len, ULONG *got);
NTSTATUS nt_fsctl(fk_file *f, ULONG code, void *in, ULONG inlen, void *outb, ULONG outlen, ULONG *got);
NTSTATUS nt_flush(fk_file *f);
NTSTATUS nt_flushview(fk_file *f); NTSTATUS nt_image(fk_file *f, void *b); NTSTATUS nt_shutdown(void); extern BOOLEAN fk_again; NTSTATUS fk_invalidate(fk_file *f);     /* FSCTL_INVALIDATE_VOLUMES pour le disque de f */
NTSTATUS nt_pnp(fk_disk *d, UCHAR minor);        /* demande PnP au systeme de fichiers */
void fk_aside(void (*f)(void)); void fk_leave(void);
extern void (*fk_pause)(void); void nt_close(fk_file *f); extern ULONG fk_reparses; extern PFILE_OBJECT fk_related;   /* dossier de depart de nt_open */
NTSTATUS nt_rename(fk_disk *d, fk_file *f, const char *newpath, BOOLEAN replace);
#endif
