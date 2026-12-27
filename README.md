# OpenFATX

Driver Windows 10 et 11 (x64) pour les disques Xbox (FATX) et Xbox 360 (XTAF) : lecture, écriture, montage automatique, réparation et formatage.

**En cours d'essai.** Signature de test seulement : Windows doit être en mode test. Voir [ETAT.md](ETAT.md) pour ce qui est vérifié ou non. N'utilisez pas encore ce driver sur un disque dont vous n'avez pas de copie.

- `driver/fsd/` : `openfatx.sys`, le système de fichiers, dérivé de l'exemple fastfat de Microsoft (licence MS-PL)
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

## Liens
Liens symboliques, jonctions et raccourcis fonctionnent sous Windows avec ce driver. FATX ne prévoit rien pour les liens : la console voit à leur place un petit fichier système ou un dossier. Les liens physiques sont refusés, comme sur FAT32 et exFAT : si deux noms partageaient les mêmes clusters, la console détruirait le contenu en supprimant l'un des deux.
