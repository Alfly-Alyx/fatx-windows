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
#endif
