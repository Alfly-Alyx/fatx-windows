# FATX for Windows

[English](README.md) | **Français**

Driver Windows 10 et 11 (x64) pour les disques Xbox (FATX) et Xbox 360 (XTAF) : lecture, écriture, montage automatique, réparation et formatage.

**En cours d'essai.** Signature de test seulement : Windows doit être en mode test. Voir [ETAT.md](ETAT.md) pour ce qui est vérifié ou non. N'utilisez pas encore ce driver sur un disque dont vous n'avez pas de copie.

- `driver/fsd/` : `fatxfsd.sys`, le système de fichiers, dérivé de l'exemple fastfat de Microsoft (licence MS-PL)
- `driver/vol/` : `fatxvol.sys`, qui trouve les partitions de la console et crée les volumes
- `driver/fmt/` : `ufatx.dll`, formatage pour VolFormat et vérification
- `driver/journal/` : journal du volume et journal d'événements ([explications](driver/journal/README.fr.md))
- `core/` : cœur FATX en C99, sans dépendance au système
- `driver/tasks/` : les trois tâches planifiées
- `tools/fatxtool.c` : outil pour les images disque ; `make` le construit, `make check` lance les tests du cœur
- `tests/` : faux noyau, coupures simulées, essai dans un vrai Windows

## Installation
À la main. Aucune version compilée n'est encore publiée : `driver/files.sh` crée les fichiers sous Linux, dans `build/files` (le début du script dit ce qu'il demande).

1. Windows 10 ou 11, x64. Le driver n'a qu'une signature de test : couper le démarrage sécurisé, lancer `bcdedit /set testsigning on` en administrateur, puis redémarrer.
2. Dans une invite de commandes administrateur, dans le dossier qui contient les fichiers :

```bat
copy /y fatxfsd.sys %SystemRoot%\System32\drivers\
copy /y fatxvol.sys %SystemRoot%\System32\drivers\
copy /y ufatx.dll %SystemRoot%\System32\
mkdir "%ProgramFiles%\FATX for Windows"
copy /y fatxctl.exe "%ProgramFiles%\FATX for Windows\"
sc create fatxfsd type= filesys start= system group= "File System" binPath= \SystemRoot\System32\drivers\fatxfsd.sys DisplayName= "FATX for Windows"
sc create fatxvol type= kernel start= system depend= fatxfsd binPath= \SystemRoot\System32\drivers\fatxvol.sys DisplayName= "FATX for Windows (volumes)"
reg import fatx.reg
schtasks /Create /F /TN "FATX for Windows\Optimize" /XML optimisation.xml
schtasks /Create /F /TN "FATX for Windows\Alert" /XML alerte.xml
schtasks /Create /F /TN "FATX for Windows\Resume" /XML reprise.xml
sc start fatxvol
```

3. Pour formater, et pour le `chkdsk` de Windows, installer [VolFormat](https://github.com/Alfly-Alyx/VolFormat/releases) 1.1 ou plus récent, puis :

```bat
reg import volformat.reg
```

   Sans VolFormat, le driver lit, écrit et répare quand même (`fatxctl reparer X:`).

**Mise à jour.** Windows ne sait pas décharger un driver de système de fichiers. Dans le dossier des nouveaux fichiers, lancer ces commandes, redémarrer, puis supprimer les deux fichiers `.old` :

```bat
ren %SystemRoot%\System32\drivers\fatxfsd.sys fatxfsd.old
ren %SystemRoot%\System32\drivers\fatxvol.sys fatxvol.old
copy /y fatxfsd.sys %SystemRoot%\System32\drivers\
copy /y fatxvol.sys %SystemRoot%\System32\drivers\
copy /y ufatx.dll %SystemRoot%\System32\
copy /y fatxctl.exe "%ProgramFiles%\FATX for Windows\"
```

**Désinstallation.** Lancer ces commandes :

```bat
schtasks /Delete /F /TN "FATX for Windows\Optimize"
schtasks /Delete /F /TN "FATX for Windows\Alert"
schtasks /Delete /F /TN "FATX for Windows\Resume"
sc delete fatxvol
sc delete fatxfsd
reg delete "HKLM\SYSTEM\CurrentControlSet\Services\EventLog\System\fatxfsd" /f
reg delete "HKLM\SYSTEM\CurrentControlSet\Services\EventLog\Application\FATX for Windows" /f
```

Si les entrées de VolFormat avaient été ajoutées :

```bat
reg delete HKLM\SOFTWARE\VolFormat\FileSystems\FATX /f
reg delete HKLM\SOFTWARE\VolFormat\FileSystems\XTAF /f
reg delete HKLM\SOFTWARE\VolFormat\Checkers\FATX /f
```

Redémarrer, puis supprimer les fichiers. **Ne pas réinstaller avant ce redémarrage** : Windows supprimerait alors les nouveaux services.

```bat
del %SystemRoot%\System32\drivers\fatxfsd.*
del %SystemRoot%\System32\drivers\fatxvol.*
del %SystemRoot%\System32\ufatx.dll
rmdir /s /q "%ProgramFiles%\FATX for Windows"
rmdir /s /q %SystemRoot%\Logs\FATX
```

## Commandes
`fatxctl`, dans une invite de commandes d'administrateur :

| Commande | Effet |
|---|---|
| `fatxctl optimiser X:` | TRIM sur un SSD, défragmentation sur un disque dur |
| `fatxctl analyser X:` | dit si le volume est fragmenté ; ne change rien |
| `fatxctl trim X:` ou `defragmenter X:` | l'un ou l'autre, sans tenir compte du type de disque |
| `fatxctl entretien` | ce que fait la tâche planifiée : optimise les volumes qui en ont besoin, sauf les supports amovibles ; `entretien non` la désactive |
| `fatxctl verifier X:` ou `reparer X:` | contrôle du volume |
| `fatxctl redimensionner X: 500G` | agrandit ou réduit le volume et sa partition ; `min` ou `max` à la place d'une taille ; sans taille, donne les tailles possibles. Voir *Changer la taille d'un volume* |
| `fatxctl alerte` | si un volume est abîmé, Windows propose de nouveau de le réparer |
| `fatxctl lettre X: Y:` | change la lettre d'un disque de console |
| `fatxctl bitlocker X:` | active BitLocker sur un volume qui a déjà des fichiers, voir *BitLocker* |
| `fatxctl attacher image` ou `detacher image` | image de disque vue comme un disque |

La commande `chkdsk X:` de Windows fonctionne aussi, avec `/F` pour réparer et `/X` pour fermer d'abord les fichiers ouverts, grâce à VolFormat 1.1 ou plus récent. Elle dit d'abord que le système de fichiers est RAW, c'est normal. Le driver ne remplace ni n'intercepte `chkdsk` et `defrag` de Windows.

`defrag X:` marchera avec les disques FATX une fois installée la prochaine version de VolFormat : elle installera d'office une commande `defrag` commune, qui lance `fatxctl` pour FATX. **Cette version n'est pas encore publiée**, et VolFormat 1.1 ne contient pas cette commande. D'ici là, utiliser `fatxctl optimiser X:`.

Les messages suivent la langue de Windows : français sur un Windows en français, anglais sinon. Chaque commande a un nom anglais et un nom français, acceptés dans les deux cas.

## Liens
Liens symboliques, jonctions et raccourcis fonctionnent sous Windows avec ce driver. La commande `mklink /J` n'accepte que NTFS : le driver répond donc « NTFS » à `cmd.exe` seulement, et « FATX » à tous les autres programmes. FATX ne prévoit rien pour les liens : la console voit à leur place un petit fichier système ou un dossier. Les liens physiques sont refusés, comme sur FAT32 et exFAT : si deux noms partageaient les mêmes clusters, la console détruirait le contenu en supprimant l'un des deux.

## Vitesse et sécurité
Le driver suit la règle de retrait que Windows garde pour chaque disque, comme pour NTFS et FAT32 :

- **Suppression rapide** (réglage habituel des disques USB) : les écritures partent sans attendre. Les noms et la table suivent au plus une seconde environ après la dernière opération. Pendant l'écriture d'un fichier, sa taille part sur le disque une fois par seconde et à la fermeture du fichier, toujours après les données : une coupure pendant une copie peut perdre environ la dernière seconde du fichier en cours de copie, et le volume reste valide. De petites écritures qui ne sont pas des blocs entiers de 4 Kio peuvent attendre plus longtemps en mémoire : jusqu'à 3 secondes ont été perdues dans les essais. Mesurés de la même façon, en lisant tout le disque pendant qu'un fichier ouvert grandit de 4 à 8 secondes, NTFS, FAT32 et exFAT ont perdu tout ce qui avait été écrit depuis l'ouverture du fichier. Quand le disque virtuel a été détaché à la place, aucun des quatre n'a rien perdu. Un programme qui demande l'écriture directe (write-through) ou un vidage (`FlushFileBuffers`) obtient tout de suite la taille sur le disque.
- **Meilleures performances** (disques internes) : Windows garde d'abord les écritures en mémoire. Une coupure peut faire perdre les dernières secondes, comme sur NTFS. Comme sur FAT32, un fichier écrit juste avant la coupure peut alors avoir sa taille complète mais un ancien contenu du disque à la place de ses données ; NTFS y montre des zéros.

Dans les deux cas, l'ordre des écritures et le journal gardent le volume valide : au branchement suivant, le driver termine ou annule ce qui était en cours. Ce qui n'était pas encore écrit est perdu. Éjecter le disque avant de le débrancher évite cette perte.

Si le disque refuse une écriture que plus aucun programme n'attend, Windows affiche son message d'échec d'écriture différée, et l'événement 50 du journal Système donne le nom du fichier, ou celui du volume pour les noms et la table. Pour les données d'un fichier sur un disque interne, Windows garde d'abord les données en mémoire et recommence sans message, comme sur NTFS, FAT32 et exFAT : seul un programme qui demande de vider ses données reçoit l'erreur tout de suite. Sur un disque USB, le programme qui écrit reçoit l'erreur. Si le disque refuse encore au démontage du volume ou à l'arrêt de Windows, l'événement 50 nomme chaque fichier dont les données sont perdues.

Un disque qui refuse une demande peut aussi perdre ce que son propre cache avait déjà accepté. Le driver garde donc une copie des noms et de la table jusqu'à ce qu'ils soient vraiment sur le disque, et les écrit de nouveau après un refus : le volume reste utilisable, sans remontage. Le contenu d'un fichier que Windows n'a plus en mémoire ne peut pas être écrit de nouveau : le prochain vidage de ce fichier (`FlushFileBuffers`) rend une erreur, une fois. Un programme qui ne demande pas ce vidage n'est pas prévenu. Essayé en simulation seulement.

Quand Windows n'a plus de mémoire, une demande attend une seconde au plus, puis rend une erreur qui veut dire que rien n'a été fait : elle peut être renvoyée. Une demande déjà commencée, la fermeture d'un fichier, un démontage et l'arrêt de Windows attendent dix secondes au plus. Les noms et la table restent en mémoire et sont écrits plus tard. Les données que Windows écrit de lui-même sont réessayées pendant cinq secondes. Si le manque dure plus longtemps, la taille d'un fichier qui se ferme, ou des données, peuvent être perdues : l'évènement 50 nomme le fichier, et le vidage suivant (`FlushFileBuffers`) rend une erreur, une fois. Essayé en simulation seulement.

La protection contre l'arrachage coûte un peu de vitesse. Mesures sur le même disque virtuel que NTFS, FAT32 et exFAT, sur Windows Server 2022 et 2025. Les copies de gros fichiers et les lectures sont au même niveau.

- **Petits ajouts vidés un par un** (journaux, bases de données) : 23 à 37 % plus lents. Les données doivent être sur le disque avant la taille qui les annonce, donc le cache du disque est vidé deux fois au lieu d'une.

## Disque abîmé
Windows prévient que le disque doit être réparé et propose de le faire : au branchement, pendant l'usage quand le driver trouve un défaut, et à l'ouverture de session si le disque était déjà là. La réparation passe par `ufatx.dll`. L'événement 55 du journal Système donne le nom du volume.

- Un défaut n'est connu que lorsque le driver le rencontre : le montage ne lit pas tout le volume. `fatxctl verifier X:` le lit en entier.
- La demande vaut pour tout le disque. Un dossier de ce disque ouvert dans l'Explorateur se ferme, et un autre volume abîmé du même disque de console est annoncé de nouveau.
- Pas de message pour une image attachée par `fatxctl`, ni pour un volume que le driver ne peut pas monter, ou qui ne doit pas être écrit.
- Windows Server n'affiche rien.

## Réparation
La réparation suit le `chkdsk` de Windows sur FAT : les données qu'aucun dossier ne cite plus ne sont jamais effacées. Elles deviennent des fichiers (`FILE0000.CHK`), ou des dossiers qui gardent leurs noms (`DIR0000.CHK`), dans un dossier `FOUND.000` à la racine. S'il n'y a pas assez de place, elles restent en l'état et la réparation le dit. Ces noms sont valides sur la console.

## Disques repris par un autre système
Un en-tête FATX peut survivre à un reformatage. Le driver ignore le volume, et n'écrit rien, si la signature d'un autre système est présente (LUKS, BitLocker, RAID Linux, LVM, ZFS, Btrfs, ext et d'autres), ou si ni la table ni le dossier racine ne confirment l'en-tête.

**Disque chiffré en entier.** VeraCrypt ne laisse aucune signature, et son option rapide laisse à sa place une ancienne partition FATX d'un disque de console. Le driver reconnaît le début chiffré du disque, qui ressemble à du hasard, et ignore alors ces places habituelles.

## Changer la taille d'un volume
Dans une invite de commandes d'administrateur. Copier d'abord les fichiers importants, comme avant tout changement de partition.

```bat
fatxctl redimensionner X:
fatxctl redimensionner X: 500G
```

La première commande donne les tailles possibles, la seconde change la taille : `M`, `G` ou `T` (1 Go = 1024 Mo), des mégaoctets sans lettre, ou `min` et `max`. `fatxctl` change le volume et sa partition ensemble.

- **Le volume est inutilisable pendant l'opération** : fermer d'abord ses fichiers. La place des données dépend de la taille du volume : elles sont donc toutes déplacées, même pour un petit changement. La durée dépend de la quantité de données.
- **Agrandir** utilise la place libre juste après la partition. Une autre partition qui suit doit d'abord être déplacée ou supprimée avec un autre outil.
- **Réduire** déplace les fichiers qui gênent. S'ils ne tiennent pas, ou si une zone réservée par BitLocker se trouve dans la partie à retirer, la commande refuse et n'écrit rien.
- **En cas d'interruption** (programme arrêté, disque débranché, coupure de courant), aucun fichier n'est perdu, mais Windows voit un disque sans système de fichiers et peut proposer de le formater. **Refuser.** La tâche planifiée `FATX for Windows\Resume` finit l'opération au retour du disque ; la commande `fatxctl redimensionner X:` fait de même. Ne pas brancher le disque sur une console avant.
- **La Gestion des disques et `diskpart`** (*Étendre le volume*, *Réduire le volume*, `extend`, `shrink`) fonctionnent aussi, pour un volume seul dans sa partition. Windows change la partition, puis la tâche planifiée `FATX for Windows\Resume` y adapte le volume, dès que tous ses fichiers sont fermés ; le volume disparaît un moment pendant le déplacement des données. D'ici là, il garde son ancienne taille et ses fichiers restent utilisables ; si le disque est débranché avant, il revient en lecture seule jusqu'au passage de la tâche. Réduire déplace d'abord des fichiers, et peut durer. Windows ne le propose que pour NTFS et ReFS : le driver donne donc le nom NTFS aux deux services de Windows qui font ce travail, jamais aux autres programmes et jamais sous BitLocker.
- **VeraCrypt** : agrandir le volume avec VeraCrypt Expander, puis lancer `fatxctl redimensionner X:`. Il ne peut pas être réduit : VeraCrypt Expander refuse.
- **BitLocker** : un volume déverrouillé par BitLocker peut être réduit, pas agrandi. BitLocker doit chiffrer la place ajoutée, et peut suspendre sa protection pendant ce temps. L'effet d'une coupure de courant à ce moment n'est pas encore entièrement essayé : agrandir est donc désactivé. La commande refuse, aussi quand un autre outil a agrandi la partition, ou tant que BitLocker n'a pas fini de chiffrer. Pour un volume plus grand : copier les fichiers ailleurs, créer et chiffrer une partition plus grande, la formater en FATX, puis recopier les fichiers.
- **Impossible** : les volumes d'un disque de console, dont la taille est fixée par la console, et les disques dynamiques.

**Partition redimensionnée par un autre outil.** Rien dans le volume ne note sa taille. Si un outil de partitionnement la change sans adapter le volume, le driver retrouve le vrai dossier racine et monte le volume en lecture seule : les fichiers restent lisibles, sauf ce qui se trouve après la fin d'une partition réduite. Rien n'est écrit, `chkdsk` et `fatxctl reparer` refusent de réparer et donnent la raison, et le volume n'est pas annoncé comme abîmé. Si la partition a été agrandie, `fatxctl redimensionner X:` adapte le volume, sauf sous BitLocker. Si elle a été réduite, lui rendre d'abord sa taille d'origine, ou copier les fichiers puis formater de nouveau.

## Volumes chiffrés
FATX fonctionne dans un volume déverrouillé par BitLocker ou par un autre programme de chiffrement. Le driver ne déchiffre rien et n'écrit jamais sur un disque encore verrouillé. Essayé avec VeraCrypt 1.26.31, conteneur dans un fichier et partition entière : formatage, lecture, écriture, vérification, fenêtre de réparation de Windows, défragmentation, TRIM, démontage, démontage forcé avec des fichiers ouverts. Essayé avec BitLocker : formatage, volume rempli, verrouillé, déverrouillé et relu, vérification, réparation, optimisation.

- **Optimisation** : `fatxctl optimiser`, `defragmenter` et `trim` fonctionnent à la demande. Un volume contenu dans un fichier ne dit pas son type de disque : utiliser `fatxctl defragmenter`. La tâche planifiée laisse un tel volume de côté, sauf si VeraCrypt l'autorise (*Autoriser l'outil de défragmentation de disque de Windows à défragmenter les disques non système*), comme Windows pour NTFS.
- **Volume caché** : une écriture, une défragmentation ou un TRIM sur le volume extérieur peut le détruire, quel que soit le système de fichiers.
- **TRIM** : VeraCrypt ne le transmet que pour une partition ou un disque chiffré, avec son option *Autoriser la commande TRIM sur les disques SSD non système*. Sans cette option, il accepte la commande et ne fait rien, et `fatxctl` le dit.
- **Débranchement** : le volume reste valide. Une écriture que Windows garde en mémoire est perdue si le disque est retiré avant qu'elle soit faite, comme sur NTFS. Windows affiche alors son message « échec d'écriture différée », et le driver rend une erreur au prochain programme qui vide un fichier de ce volume, puis à chaque écriture tant que le disque manque. Avec ses réglages par défaut, VeraCrypt ne transmet pas l'ordre de vider le cache du disque lui-même : une coupure de courant peut donc perdre aussi ce que le disque lui-même n'avait pas encore écrit. Depuis la version 1.26.30, le bit 0x2000 de la valeur `VeraCryptConfig` (`HKLM\SYSTEM\CurrentControlSet\Services\veracrypt`) le lui fait transmettre. Le débranchement est essayé avec ce réglage, une coupure de courant ne l'est pas. Démonter le volume avant de débrancher le disque.
- **Volume caché de VeraCrypt** : écrire dans le volume externe peut détruire le volume caché, quel que soit le système de fichiers, et aucun driver ne peut le voir. Monter le volume externe avec l'option de VeraCrypt *Empêcher les dommages causés en écrivant dans le volume externe* (*Options de montage*). Pas essayé avec FATX.
- **BitLocker** : deux façons, voir *BitLocker* plus bas.

## BitLocker
**Volume qui a déjà des fichiers.** Sauvegarder d'abord les fichiers : c'est nouveau, et voir les limites plus bas. Dans une invite de commandes administrateur :

```bat
fatxctl bitlocker X:
manage-bde -status X:
```

La commande demande un mot de passe et affiche une clé de récupération : **la noter**. Les options de `manage-bde -on` peuvent suivre, et remplacent alors ce choix, par exemple `fatxctl bitlocker X: -pw -rp -used` pour ne chiffrer que l'espace utilisé, plus rapide mais les données supprimées restent lisibles sur le disque. Le volume reste utilisable pendant que BitLocker le chiffre. Windows ne chiffre que ses propres systèmes de fichiers : pendant quelques secondes, `fatxctl` met donc au premier secteur du volume un secteur qui ressemble à NTFS, puis remet le vrai. Si l'ordinateur s'arrête entre les deux, le driver le remet au montage suivant.

**Désactiver BitLocker** : `manage-bde -off X:`, ou la fenêtre BitLocker de Windows. Laisser au moins 12 Mo libres.

**Volume neuf.** On peut aussi chiffrer une partition ordinaire vide, puis formater en FATX le volume déverrouillé.

**Limites**
- Une console ne lit pas un disque chiffré. Un disque de console sans table de partitions et une image ne peuvent pas être chiffrés : `fatxctl` refuse.
- L'Explorateur et `manage-bde -on` seul refusent toujours d'activer BitLocker : utiliser `fatxctl`.
- Windows refuse de désactiver BitLocker sur un volume plein : il lui faut de la place pour ses fichiers. Refusé avec 1 Mo libre, accepté avec 2 Mo. Les fichiers sont intacts et le volume reste chiffré : libérer de la place, puis recommencer.
- Une fois déchiffré, un volume FATX n'est plus dans la liste BitLocker de Windows. C'est normal.
- Ne pas ouvrir le volume avec une version plus ancienne de ce driver : elle le monterait en lecture seule.
- Si l'ordinateur s'arrête pendant que le premier secteur est remplacé, et que le disque est ensuite branché sur un ordinateur sans ce driver, Windows peut proposer de le formater. **Refuser**, et le brancher sur un ordinateur qui a le driver.
- Pendant le chiffrement, un programme qui écrit directement dans le premier secteur du volume peut arrêter BitLocker.
- BitLocker garde des zones dans le volume (environ 200 Ko, ou plus de 5 Mo avec BitLocker To Go, utilisé pour les clés USB) et jette ce qui y est écrit. Elles sont dans ses propres fichiers, `FVE2.{...}` dans `System Volume Information`, ou marquées comme clusters défectueux par le formatage. Un volume qui ne les évite pas, par exemple recopié depuis une image de disque, est monté en lecture seule. La réparation marque ces zones si elles sont libres. Si des fichiers s'en servent déjà, ces données sont perdues : elle nomme les fichiers, n'écrit rien, et demande de les copier puis de formater de nouveau.
- Si le driver ne peut pas lire le disque sous un volume où BitLocker est possible, il monte ce volume en lecture seule.

**Essayé** sur Windows Server 2022 et 2025 (machines de GitHub), avec des disques virtuels de 256 Mo à 3 Go, FATX et XTAF, clusters de 4 à 64 Ko, secteurs de 512 octets (aussi 4096 sous Server 2022), chiffrement complet ou de l'espace utilisé seulement :
- BitLocker activé, volume verrouillé, déverrouillé, puis BitLocker désactivé, plus de 60 fois de suite sur chaque système, avec des fichiers écrits et supprimés pendant ce temps : aucun fichier modifié.
- Disque virtuel détaché pendant le chiffrement et le déchiffrement : les deux reprennent quand il revient. Ce n'est pas une coupure de courant : détacher vide d'abord le cache du disque.
- Coupure de courant, dans une machine virtuelle sous Windows Server 2022 : plus de 400 coupures à tout moment du chiffrement et du déchiffrement, la moitié des essais perdant aussi une partie de ce que le disque n'avait pas encore écrit. Après le redémarrage, tous les fichiers ont été relus : aucun n'avait changé. Jusqu'à 1 Mo peut rester marqué occupé après une coupure : `chkdsk` ou `fatxctl reparer X:` le rend. Un fichier en cours d'écriture au moment de la coupure peut être incomplet, comme sur tout volume.

**Pas essayé** : Windows 10 et 11, l'activation de BitLocker To Go sur un volume qui contient déjà des fichiers, la coupure de courant sous Windows Server 2025, les gros volumes et un vrai disque.

## Codes de retour de fatxctl

`fatxctl` ne pose aucune question. `optimiser`, `trim` et `defragmenter` rendent : 0 fait, 1 échec, 2 commande mal écrite, 3 type de disque inconnu, 4 une optimisation est déjà en cours sur ce disque. Les volumes dont Windows ne donne pas le disque (images, volumes chiffrés) sont optimisés un à la fois. `entretien` laisse un disque occupé pour plus tard et rend 0. `redimensionner` rend : 0 fait, 1 échec ou volume utilisé, 2 commande mal écrite, 3 taille ou volume impossible, 4 une optimisation ou un changement de taille est déjà en cours sur ce disque. `verifier` et `reparer` rendent : 0 sain, 1 corrigé, 2 problèmes sans gravité, 3 problèmes graves ou contrôle impossible.

## Bugs connus et limites
Liste tenue à jour. Un bug absent de cette liste peut être signalé par une issue.

**Pas encore essayé** : Windows 10 et 11, une vraie console, un vrai disque de console, une vraie clé USB, un vrai débranchement ou une vraie coupure de courant pendant un changement de taille (essayé : programme arrêté, disque virtuel détaché, coupures simulées). Tous les essais ont été faits sur des machines virtuelles Windows Server 2022 et 2025, et avec un faux noyau. Il n'est donc pas prouvé qu'une console tolère le fichier `fatxfsd.jnl` que le driver garde à la racine.

**Bugs connus**
- Coupure de courant pendant la toute première création de `fatxfsd.jnl`, puis écriture par une console avant le retour sous Windows : jusqu'à 16 clusters peuvent rester perdus. Aucun fichier n'est touché, et `fatxctl reparer` les range dans `FOUND.000`.
- Une carte insérée dans un lecteur de cartes déjà branché n'est vue qu'après `fatxctl chercher`.
- Carte remplacée par une copie d'elle-même : le driver compare son journal, la table d'allocation et les dossiers qu'il a en mémoire avant d'écrire de nouveau, donc une copie utilisée ailleurs est reconnue. Une copie qui ne diffère que dans une page de dossier modifiée pendant la dernière seconde peut encore passer pour la même carte. Seulement simulé, jamais essayé sur un vrai lecteur de cartes.
- Partition réduite par un autre outil : si tous les fichiers sont dans la partie retirée de la table, le volume paraît vide ; si le seul fichier touché est tout entier après la fin, le volume est monté en écriture. La réparation refuse dans le second cas.
- Écritures au hasard sans cache, 32 à la fois : 7 à 36 % plus lentes que sur NTFS, FAT32 et exFAT, surtout sur un disque rapide. Cause non trouvée.
- Suppression rapide, beaucoup de petits fichiers : création (23 à 36 %) et effacement (22 à 43 %) plus lents que sur NTFS et exFAT, de 6 % plus lents à 18 % plus rapides que sur FAT32.
- Disque interne, beaucoup de petits fichiers : plus rapide que sur NTFS, mais création plus lente que sur FAT32 (16 à 28 %) et effacement plus lent que sur FAT32 et exFAT (20 à 33 %).
- Beaucoup de petits fichiers lus pour la première fois, Windows Server 2025 : même niveau dans une mesure, jusqu'à 82 % plus lents que sur NTFS et exFAT dans une autre (FAT32 y était lent aussi). Cause pas encore cherchée.

**Limites du format FATX** : elles viennent de la console, aucun driver ne peut les lever.
- Fichiers de 4 Go au plus, 4096 entrées par dossier, noms de 42 caractères au plus, lettres sans accent, chiffres et ponctuation courante seulement.
- Dates à deux secondes près, de 2000 à 2127 (Xbox) ou de 1980 à 2107 (Xbox 360).
- Pas de nom de volume, de droits d'accès, de compression, de chiffrement par fichier, de flux secondaires ni de liens physiques.
- Les volumes d'un disque de console ne changent pas de taille : c'est la console qui la fixe.

**Limites sous Windows**
- Windows 10 et 11 x64 seulement. Pas de fichier d'échange ni d'hibernation sur FATX, et rien en mode sans échec.
- Un disque de console n'a pas de table de partitions : la Gestion des disques peut proposer de l'initialiser. **Refuser**, sinon elle écrit sur le disque.
- Les programmes qui n'acceptent que NTFS refusent FATX. `defrag` de Windows aussi, jusqu'à la prochaine version de VolFormat (voir *Commandes*) : utiliser `fatxctl`.
- La Gestion des disques et `diskpart` ne peuvent pas changer la taille d'un volume FATX sous BitLocker, d'un volume VeraCrypt ou d'un disque de console. Un volume VeraCrypt peut être agrandi avec son propre outil, pas réduit ; un volume BitLocker peut être réduit avec `fatxctl redimensionner`, pas agrandi. Voir *Changer la taille d'un volume*.
- BitLocker : à activer avec `fatxctl bitlocker`, pas depuis l'Explorateur ; pas pour les disques de console ; un volume plein ne peut pas être déchiffré. Voir *BitLocker*.
- VeraCrypt : volume caché et coupure de courant pas essayés. Voir *Volumes chiffrés*.
- L'installation, la mise à jour et la désinstallation se font à la main. Après une désinstallation, il faut redémarrer avant de réinstaller.

## Contribuer
Ce projet est open source. Vous pouvez le reprendre, le modifier et le partager. Si possible, proposez vos changements ici, par une issue ou une pull request, pour que tout le monde en profite.

## Remerciements
Ce driver existe grâce au travail d'autres personnes :

- **Microsoft** : l'[exemple fastfat](https://learn.microsoft.com/en-us/samples/microsoft/windows-driver-samples/fastfat-file-system-driver/), sur lequel `fatxfsd.sys` est construit ([licence MS-PL](driver/fsd/LICENSE-MS-PL.txt), mentions de copyright conservées).
- **[Free60](https://free60.org/System-Software/Systems/FATX/)** et **[XboxDevWiki](https://xboxdevwiki.net/FATX)**, et toutes les personnes qui y ont écrit : la description du format et l'emplacement des partitions.
- **Matt Borgerson et les contributeurs de [libfatx](https://github.com/XboxDev/fatx)** (GPL-2.0), et les contributeurs de **[FATX Bridge](https://github.com/Lomzlomz/fatx-bridge)** (MIT) : lus pour comprendre le format. Aucun code n'a été copié.
- **[Eaton Works](https://fatxplorer.eaton-works.com/fatx-file-system-limitations-reference/)**, auteur de FATXplorer : la référence des limites de FATX.
- **[VolFormat](https://github.com/Alfly-Alyx/VolFormat)** : son SDK, pour le formatage et pour `chkdsk`.

## Licence
Deux licences, aucune ne demande d'autorisation pour reprendre le code :

| Fichiers | Licence |
|---|---|
| Tout ce qui n'est pas cité plus bas : `core/`, `driver/vol/`, `driver/journal/`, `driver/tasks/`, `driver/*.sh`, `driver/fatx.reg`, `driver/fmt/volformat.reg`, `tools/`, `tests/`, les scripts, et dans `driver/fsd/` les fichiers `fatxjrnl.c`, `fatxlink.c`, `fatxmem.c`, `fatxmeta.c`, `fatxsup.c`, `fatxsup.h` et `fatxtrim.c` | [MIT](LICENSE) |
| `driver/fsd/`, tous les autres fichiers : l'exemple fastfat de Microsoft et ses modifications pour FATX | [MS-PL](driver/fsd/LICENSE-MS-PL.txt) |
| `driver/fmt/volume.c`, `volume.h`, `volfmt.h` et `volchk.h` : repris de VolFormat | [MIT, VolFormat](driver/fmt/LICENSE-VolFormat-sdk.txt) |

`fatxfsd.sys` contient du code sous MS-PL et sous MIT.
