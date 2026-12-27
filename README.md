# OpenFATX

Pilote noyau natif pour lire et écrire les volumes FATX (Xbox) et XTAF (Xbox 360) sous Windows 10 et 11.

**État : développement.** Les drivers compilent et réussissent les essais avec un noyau simulé sous Wine. Ils n'ont pas encore été vérifiés dans un vrai Windows, ni sur un disque de console. L'installation demande le mode test de Windows. Voir [ETAT.md](ETAT.md).

| Dossier | Contenu |
|---|---|
| `core/` | Cœur C portable : lecture, écriture, vérification, réparation, formatage |
| `driver/fsd/` | `openfatx.sys`, le système de fichiers, dérivé de fastfat de Microsoft |
| `driver/vol/` | `fatxvol.sys` : partitions, lettres automatiques, images disque |
| `driver/journal/` | Journal d'événements des deux drivers, et documentation du journal du volume |
| `driver/fmt/` | `ufatx.dll` : formatage pour VolFormat, et chkdsk |
| `setup/` | Programme d'installation |
| `tools/` | `fatxtool` et `fatxctl`, en ligne de commande |
| `tests/` | Noyau simulé, coupures simulées, essai pour le Bac à sable Windows |

`make` compile `fatxtool`, `make check` lance les essais du cœur. `driver/build.sh` compile les drivers depuis Linux.

## Licences

`driver/fsd/` est sous licence MS-PL (`driver/fsd/LICENSE-MS-PL.txt`). Les fichiers repris de VolFormat sont sous licence MIT (`driver/fmt/LICENSE-VolFormat-sdk.txt`). Aucune licence n'est encore choisie pour le reste.
