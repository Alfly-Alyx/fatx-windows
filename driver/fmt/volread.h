/* Ouverture d'un volume en lecture seule, sans verrou ni demontage. Rendent un code d'erreur Win32. */
#ifndef VOLREAD_H
#define VOLREAD_H
#include "volume.h"
DWORD VolumeOpenRead(PCWSTR Name, PVOLUME Volume);
void VolumeCloseRead(PVOLUME Volume);
#endif
