/* Interface entre fatxvol.sys et les outils (administrateur seulement). */
#ifndef FATXCTL_H
#define FATXCTL_H
#define FATXVOL_DOS_NAME L"\\\\.\\OpenFatxVol"
/* entree : chemin NT du fichier image (\??\C:\...), sans zero final ; sortie : ULONG, nombre de volumes crees */
#define IOCTL_FATXVOL_ATTACH CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_READ_DATA | FILE_WRITE_DATA)
/* meme entree ; echoue si un fichier du volume est ouvert */
#define IOCTL_FATXVOL_DETACH CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_READ_DATA | FILE_WRITE_DATA)
/* cherche de nouveau les partitions de tous les disques, par exemple apres un formatage */
#define IOCTL_FATXVOL_RESCAN CTL_CODE(FILE_DEVICE_UNKNOWN, 0x802, METHOD_BUFFERED, FILE_READ_DATA | FILE_WRITE_DATA)
/* A openfatx.sys, sur un volume ouvert par \\\\.\\X: : rendre au disque, par TRIM, tout l'espace libre.
   Chaque demande traite une partie du volume, a partir de FirstCluster (0 pour commencer) ; recommencer avec Next jusqu'a 0. */
#define FSCTL_FATX_TRIM CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 0xF01, METHOD_BUFFERED, FILE_ANY_ACCESS)
typedef struct { ULONG FirstCluster; } FATX_TRIM_REQUEST, *PFATX_TRIM_REQUEST;
typedef struct {
    ULONG Next, Clusters;           /* 0 : fini ; nombre de clusters du volume */
    ULONG Pending;                  /* 1 : le volume sert, le reste sera envoye au repos */
    LONG LastStatus;                /* derniere reponse du disque (NTSTATUS) */
    ULONGLONG BytesSent;            /* depuis le montage */
} FATX_TRIM_RESULT, *PFATX_TRIM_RESULT;
#endif
