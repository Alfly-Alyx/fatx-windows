# État

Aucun des deux drivers n'a encore été vérifié dans un vrai Windows.

## Fait
- `core/`, `tools/fatxtool.c` : lecture, écriture, vérification, réparation et formatage sur images.
- `core/fatx_parts.c` : recherche des partitions Xbox et Xbox 360 sur un disque entier (`fatxtool image parts`). `tests/test_parts.sh` réussit.
- `driver/fsd/` (openfatx.sys, dérivé de fastfat, licence MS-PL) : lecture, essayée sous Wine. Compilé, jamais chargé dans un vrai Windows.
- `tests/nt/` : faux noyau pour exécuter le driver sous Wine.
  - `lire.exe` + `compare.py` : contenu identique sur 69 images aléatoires (FATX et XTAF, secteurs de 512 et 4096).
  - `abime.exe` : 15 000 essais d'images abîmées ou de disque arraché en lecture, sans plantage.
- `driver/vol/` (fatxvol.sys) : volumes, lettres automatiques, images attachées. Réussit `tests/nt/volumes.exe` (faux noyau) : lecture, retrait refusé avec un fichier ouvert, retrait annulé, 20 arrachages avec fichiers ouverts sans fuite, secteurs de 512 et 4096.
- `tools/fatxctl.c` : attacher ou détacher une image.
- `driver/fmt/` (ufatx.dll) : `FormatVolume` pour VolFormat (FATX et XTAF), `ChkdskEx` et `FormatEx` pour Windows. `tests/fmt/essai.sh` réussit sous Wine sur des fichiers. L'interface de chkdsk n'est pas documentée : à valider dans Windows.
- `setup/` : `setup/build.sh` crée `openfatx-setup.exe` (NSIS). VolFormat v1.0 téléchargé et contrôlé par SHA-256 s'il est absent ; sans VolFormat, pas d'entrée. Essayé sous Wine (installation, réinstallation, désinstallation), sauf l'installation réelle de VolFormat. Refuse de s'installer sans le mode test. Changer de version de VolFormat : `VF_VERSION` et `VF_SHA256` dans `setup/volformat.c`.
- `essais/essai-driver-fatx.zip` : premier essai, en lecture seule et sans journal. Remplacé par le paquet ci-dessous.
- Écriture dans `driver/fsd/` (`/DFATX_READ_ONLY=0` ; la valeur par défaut reste la lecture seule) : ordre strict des écritures. `FatxWriteBarrier` (`cachesup.c`) écrit et vide le cache du disque avant toute modification qui dépend des précédentes.
  - Barrières : chaîne avant son rattachement, chaîne et données avant l'augmentation de la taille, entrée de dossier avant la libération des clusters, nouvelle entrée avant la suppression de l'ancienne lors d'un déplacement.
  - `close.c` : fermeture différée seulement sur un volume en bon état (corrige une fuite après arrachage).
  - `allocsup.c` : la recherche de la fenêtre suivante dépend de `NumberOfWindows > 1`, plus de FAT32 (corrige un arrêt sur un petit volume presque plein).
- `tests/nt/ecrire.c` (opérations au hasard comparées à un modèle) et `tests/crash/coupure.c` (coupures simulées), sous Wine avec le faux noyau : volumes de 2 Mo à 1,2 Go, FATX et XTAF, secteurs de 512 et 4096, 0 erreur sur les dernières séries. Une coupure peut laisser des clusters perdus, ou un fichier déplacé présent dans les deux dossiers.
  - `RtlFindLongestRunClear` est remplacée dans `fakent.c` : celle de Wine 9 rend parfois une position ou une longueur fausse. Le driver n'était pas en cause.
- `tests/nt/arrache.c` : disque arraché ou écritures refusées pendant des opérations, puis reformatage. 0 volume invalide, 0 fuite. Corrigé grâce à lui : un dossier chargé par une création échouée gardait le volume en mémoire (`FatCheckForDismount`).
- Vidage du cache du disque quelques secondes après la dernière écriture (`FatMarkVolume`, appelée par `FatDeferredCleanVolume`), même après une erreur.
- Journal du volume, `openfatx.jnl` : reprise au montage après une coupure (`core/fatx_journal.c`, `driver/fsd/fatxjrnl.c`, voir `driver/journal/README.md`). Essais `tests/crash/coupure.c` avec `REPRISE=1` (reprise), `2` (reprise coupée) et `3` (disque modifié par une console entre-temps), lancés par `tests/outils/jm.sh` : 8 volumes, plus de 19 000 coupures avec reprise, aucun fichier altéré. Aucun cluster perdu, sauf si la console sert après une coupure pendant la création du journal. 36 images coupées montées par le driver sous Wine : toutes saines ensuite.
- `driver/journal/` : journal d'événements des deux drivers. `tests/nt/journal.c` réussit. Voir `driver/journal/README.md`.
- `essais/essai-driver-fatx-ecriture.zip`, créé par `tests/sandbox/paquet.sh` : drivers avec écriture et journal détaillé. **Pas lancé.** Seule la syntaxe de `essai.ps1` est vérifiée.

## Reste à faire
1. Vérifier sur une vraie console que le fichier `openfatx.jnl` est toléré.
2. Essai du Bac à sable, avec le paquet `essai-driver-fatx-ecriture.zip`. Vérifier que `C:\sortie\driver.log` est écrit par le driver (dossier partagé avec le PC).
3. Fuite possible, vue une fois : volume réécrit directement sans verrouillage, devenu illisible, puis disque arraché (graine 260 de `arrache`, avec écriture sur le volume lui-même).
4. Essayer ufatx.dll (VolFormat, chkdsk) et openfatx-setup.exe dans Windows. L'installateur contient encore la version en lecture seule.
5. Nettoyage : `driver/fsd/lfn.h`, `fastfat.rc`, README, `kernel/COMPILER.md` (périmé) ; `winfsp/` et `tools/parts.h` de cette copie sont abandonnés.

## Compiler et tester
- `driver/build.sh` : clang-cl-20, lld-link-20, paquets NuGet microsoft.windows.wdk.x64 et microsoft.windows.sdk.cpp 10.0.28000 extraits dans `/tmp/wdk`.
- `tests/nt/build.sh` puis `lire.exe image taille_de_secteur` sous wine64 9, avec un environnement réduit (`env -i PATH HOME WINEPREFIX`) : sinon Wine s'arrête avec « free(): invalid pointer ».
- `python3 tests/nt/compare.py fatxtool lire.exe lanceur dossier nombre graine`
- `tests/outils/` : scripts d'aide utilisés depuis `/tmp` (`bw.sh` compile la version avec écriture, `gw.sh` lance `ecrire`, `multi.sh` enchaîne opérations et coupures, `mkdisk.sh`, `sym.sh`). Leurs chemins sont à adapter.
- `gcc -O2 -Wall -Wno-unused-result -o build/coupure tests/crash/coupure.c core/fatx.c core/fatx_geom.c core/fatx_check.c`, puis `coupure image secteur prefixe essais graine`. `SANS_VIDAGE=1` ignore les vidages : des erreurs doivent alors apparaître.
