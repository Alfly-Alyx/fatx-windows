# FATX for Windows

[English](README.md) | **Français**

Driver Windows 10 et 11 (x64) pour les disques Xbox (FATX) et Xbox 360 (XTAF) : lecture, écriture, montage automatique, réparation et formatage.

**En cours d'essai.** Signature de test seulement : Windows doit être en mode test. Voir [ETAT.md](ETAT.md) pour ce qui est vérifié ou non. N'utilisez pas encore ce driver sur un disque dont vous n'avez pas de copie.

- `driver/fsd/` : `fatxfsd.sys`, le système de fichiers, dérivé de l'exemple fastfat de Microsoft (licence MS-PL)
- `driver/vol/` : `fatxvol.sys`, qui trouve les partitions de la console et crée les volumes
- `driver/fmt/` : `ufatx.dll`, formatage pour VolFormat et vérification
- `driver/journal/` : journal du volume et journal d'événements ([explications](driver/journal/README.fr.md))
- `core/` : cœur FATX en C99, sans dépendance au système
- `setup/` : programme d'installation
- `tools/fatxtool.c` : outil pour les images disque ; `make` le construit, `make check` lance les tests du cœur
- `tests/` : faux noyau, coupures simulées, essai dans un vrai Windows

## Commandes
`fatxctl`, dans une invite de commandes d'administrateur :

| Commande | Effet |
|---|---|
| `fatxctl optimiser X:` | TRIM sur un SSD, défragmentation sur un disque dur |
| `fatxctl analyser X:` | dit si le volume est fragmenté ; ne change rien |
| `fatxctl trim X:` ou `defragmenter X:` | l'un ou l'autre, sans tenir compte du type de disque |
| `fatxctl entretien` | ce que fait la tâche planifiée : optimise les volumes qui en ont besoin ; `entretien non` la désactive |
| `fatxctl verifier X:` ou `reparer X:` | contrôle du volume |
| `fatxctl lettre X: Y:` | change la lettre d'un disque de console |
| `fatxctl attacher image` ou `detacher image` | image de disque vue comme un disque |

`chkdsk` et `defrag` de Windows ne sont ni remplacés ni interceptés.

Les messages suivent la langue de Windows : français sur un Windows en français, anglais sinon. Chaque commande a un nom anglais et un nom français, acceptés dans les deux cas.

## Liens
Liens symboliques, jonctions et raccourcis fonctionnent sous Windows avec ce driver. La commande `mklink /J` n'accepte que NTFS : le driver répond donc « NTFS » à `cmd.exe` seulement, et « FATX » à tous les autres programmes. FATX ne prévoit rien pour les liens : la console voit à leur place un petit fichier système ou un dossier. Les liens physiques sont refusés, comme sur FAT32 et exFAT : si deux noms partageaient les mêmes clusters, la console détruirait le contenu en supprimant l'un des deux.

## Réparation
La réparation suit le `chkdsk` de Windows sur FAT : les données qu'aucun dossier ne cite plus ne sont jamais effacées. Elles deviennent des fichiers (`FILE0000.CHK`), ou des dossiers qui gardent leurs noms (`DIR0000.CHK`), dans un dossier `FOUND.000` à la racine. S'il n'y a pas assez de place, elles restent en l'état et la réparation le dit. Ces noms sont valides sur la console.

## Disques repris par un autre système
Un en-tête FATX peut survivre à un reformatage. Le driver ignore le volume, et n'écrit rien, si la signature d'un autre système est présente (LUKS, BitLocker, RAID Linux, LVM, ZFS, Btrfs, ext et d'autres), ou si ni la table ni le dossier racine ne confirment l'en-tête.

**Limite restante : VeraCrypt ne laisse aucune signature.** Si un disque de console a été chiffré en entier avec l'option rapide, sans être effacé, une ancienne partition FATX intacte peut encore être trouvée à sa place habituelle et montée. Tant qu'aucun programme ne demande d'écrire sur un tel volume, le driver n'y écrit rien, pas même son journal, et aucun TRIM ni défragmentation automatique n'a lieu. Si une fenêtre propose de réparer ce volume, refusez. La méthode sûre est d'effacer tout le disque avant de le chiffrer.

## Volumes chiffrés
FATX fonctionne dans un volume déverrouillé par un programme de chiffrement. Le driver ne déchiffre rien et n'écrit jamais sur un disque encore verrouillé. Essayé avec VeraCrypt 1.26.31, conteneur dans un fichier et partition entière : formatage, lecture, écriture, vérification, fenêtre de réparation de Windows, défragmentation, TRIM, démontage, démontage forcé avec des fichiers ouverts.

- **Optimisation** : `fatxctl optimiser`, `defragmenter` et `trim` fonctionnent à la demande. Un volume contenu dans un fichier ne dit pas son type de disque : utiliser `fatxctl defragmenter`. La tâche planifiée laisse un tel volume de côté, sauf si VeraCrypt l'autorise (*Autoriser l'outil de défragmentation de disque de Windows à défragmenter les disques non système*), comme Windows pour NTFS.
- **Volume caché** : une écriture, une défragmentation ou un TRIM sur le volume extérieur peut le détruire, quel que soit le système de fichiers.
- **TRIM** : VeraCrypt ne le transmet que pour une partition ou un disque chiffré, avec son option *Autoriser la commande TRIM sur les disques SSD non système*. Sans cette option, il accepte la commande et ne fait rien : le nombre de Mo donné par `fatxctl trim` n'est alors pas réel.
- **Débranchement** : avec ses réglages par défaut, VeraCrypt ne transmet pas l'ordre de vider le cache du disque. Le journal dépend alors d'un disque qui respecte chaque écriture. Quand le disque a été retiré en cours d'usage, le volume est resté valide et les fichiers précédents intacts, mais un programme pouvait encore apprendre que sa dernière écriture avait réussi : démonter le volume dans VeraCrypt avant de débrancher le disque.

BitLocker ne peut pas chiffrer un volume FATX : Windows ne le propose que pour ses propres systèmes de fichiers.

## Codes de retour de fatxctl

`fatxctl` ne pose aucune question. `optimiser`, `trim` et `defragmenter` rendent : 0 fait, 1 échec, 2 commande mal écrite, 3 type de disque inconnu, 4 une optimisation est déjà en cours sur ce disque. Les volumes dont Windows ne donne pas le disque (images, volumes chiffrés) sont optimisés un à la fois. `entretien` laisse un disque occupé pour plus tard et rend 0. `verifier` et `reparer` rendent : 0 sain, 1 corrigé, 2 problèmes sans gravité, 3 problèmes graves ou contrôle impossible.

## Contribuer
Ce projet est open source. Vous pouvez le reprendre, le modifier et le partager. Si possible, proposez vos changements ici, par une issue ou une pull request, pour que tout le monde en profite.

## Remerciements
Ce driver existe grâce au travail d'autres personnes :

- **Microsoft** : l'[exemple fastfat](https://learn.microsoft.com/en-us/samples/microsoft/windows-driver-samples/fastfat-file-system-driver/), sur lequel `fatxfsd.sys` est construit ([licence MS-PL](driver/fsd/LICENSE-MS-PL.txt), mentions de copyright conservées).
- **[Free60](https://free60.org/System-Software/Systems/FATX/)** et **[XboxDevWiki](https://xboxdevwiki.net/FATX)**, et toutes les personnes qui y ont écrit : la description du format et l'emplacement des partitions.
- **Matt Borgerson et les contributeurs de [libfatx](https://github.com/XboxDev/fatx)** (GPL-2.0), et les contributeurs de **[FATX Bridge](https://github.com/Lomzlomz/fatx-bridge)** (MIT) : lus pour comprendre le format. Aucun code n'a été copié.
- **[Eaton Works](https://fatxplorer.eaton-works.com/fatx-file-system-limitations-reference/)**, auteur de FATXplorer : la référence des limites de FATX.
- **[VolFormat](https://github.com/Alfly-Alyx/VolFormat)** : son SDK, pour le formatage et pour `chkdsk`.
- **[NSIS](https://nsis.sourceforge.io/)** : l'installateur.

## Licence
Deux licences, aucune ne demande d'autorisation pour reprendre le code :

| Fichiers | Licence |
|---|---|
| Tout ce qui n'est pas cité plus bas : `core/`, `driver/vol/`, `driver/journal/`, `setup/`, `tools/`, `tests/`, les scripts, et dans `driver/fsd/` les fichiers `fatxjrnl.c`, `fatxlink.c`, `fatxsup.c`, `fatxsup.h` et `fatxtrim.c` | [MIT](LICENSE) |
| `driver/fsd/`, tous les autres fichiers : l'exemple fastfat de Microsoft et ses modifications pour FATX | [MS-PL](driver/fsd/LICENSE-MS-PL.txt) |
| `driver/fmt/volume.c`, `volume.h`, `volfmt.h` et `volchk.h` : repris de VolFormat | [MIT, VolFormat](driver/fmt/LICENSE-VolFormat-sdk.txt) |

`fatxfsd.sys` contient du code sous MS-PL et sous MIT. L'installateur place les trois textes dans le dossier d'installation.
