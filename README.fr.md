# FATX for Windows

[English](README.md) | **Français**

Driver Windows 10 et 11 (x64) pour les disques Xbox (FATX) et Xbox 360 (XTAF) : lecture, écriture, montage automatique, réparation et formatage.

**En cours d'essai.** Signature de test seulement : Windows doit être en mode test. Voir [ETAT.md](ETAT.md) pour ce qui est vérifié ou non. N'utilisez pas encore ce driver sur un disque dont vous n'avez pas de copie.

- `driver/fsd/` : `fatxfsd.sys`, le système de fichiers, dérivé de l'exemple fastfat de Microsoft (licence MS-PL)
- `driver/vol/` : `fatxvol.sys`, qui trouve les partitions de la console et crée les volumes
- `driver/fmt/` : `ufatx.dll`, formatage pour VolFormat et vérification
- `driver/journal/` : journal du volume et journal d'événements ([explications](driver/journal/README.md))
- `core/` : cœur FATX en C99, sans dépendance au système
- `setup/` : programme d'installation
- `tools/fatxtool.c` : outil pour les images disque ; `make` le construit, `make check` lance les tests du cœur
- `tests/` : faux noyau, coupures simulées, essai dans un vrai Windows

## Commandes
`fatxctl`, dans une invite de commandes d'administrateur :

| Commande | Effet |
|---|---|
| `fatxctl optimiser X:` | TRIM sur un SSD, défragmentation sur un disque dur |
| `fatxctl trim X:` ou `defragmenter X:` | l'un ou l'autre, sans tenir compte du type de disque |
| `fatxctl entretien` | ce que fait la tâche planifiée : optimise les volumes qui en ont besoin ; `entretien non` la désactive |
| `fatxctl verifier X:` ou `reparer X:` | contrôle du volume |
| `fatxctl lettre X: Y:` | change la lettre d'un disque de console |
| `fatxctl attacher image` ou `detacher image` | image de disque vue comme un disque |

`chkdsk` et `defrag` de Windows ne sont ni remplacés ni interceptés.

Les messages suivent la langue de Windows : français sur un Windows en français, anglais sinon. Chaque commande a un nom anglais et un nom français, acceptés dans les deux cas.

## Liens
Liens symboliques, jonctions et raccourcis fonctionnent sous Windows avec ce driver. La commande `mklink /J` n'accepte que NTFS : le driver répond donc « NTFS » à `cmd.exe` seulement, et « FATX » à tous les autres programmes. FATX ne prévoit rien pour les liens : la console voit à leur place un petit fichier système ou un dossier. Les liens physiques sont refusés, comme sur FAT32 et exFAT : si deux noms partageaient les mêmes clusters, la console détruirait le contenu en supprimant l'un des deux.

## Codes de retour de fatxctl

`fatxctl` ne pose aucune question. `optimiser`, `trim` et `defragmenter` rendent : 0 fait, 1 échec, 2 commande mal écrite, 3 type de disque inconnu, 4 une optimisation est déjà en cours sur ce disque. `entretien` laisse un disque occupé pour plus tard et rend 0. `verifier` et `reparer` rendent : 0 sain, 1 corrigé, 2 problèmes sans gravité, 3 problèmes graves ou contrôle impossible.
