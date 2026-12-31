/* Fonctions de fatxctl communes a ses deux fichiers. */
#ifndef FATXCTL_INT_H
#define FATXCTL_INT_H
#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <wchar.h>
/* messages dans la langue de Windows : francais, sinon anglais */
int french(void);
#define T(fr, en) (french() ? fr : en)
#define BUSY 4
/* Verrou commun a tout ce qui deplace des donnees sur un disque. wait : attendre qu'il soit rendu. NULL : pris */
HANDLE claim(HANDLE volume, int wait);
void unclaim(HANDLE lock);
void report(WORD type, const wchar_t *format, ...);       /* journal Application */
/* fatxctl redimensionner X: [taille | min | max] ; fatxctl redimensionner reprise */
int resize(const wchar_t *what, const wchar_t *size);
int resizing(const wchar_t *device);                /* 1 si un changement de taille n'est pas fini sur ce volume */
#endif
