# État

Essais réels sur les machines de GitHub, 2026-12-27 : Windows Server 2022 (134 contrôles, 1 échec dû au script) et Windows Server 2025 (141 contrôles, 0 échec). Ils couvrent les écritures, les liens, les retraits pendant une copie, 40 images abîmées, la réparation, le formatage et l'optimisation automatique.  Pas encore essayé sous Windows 10 ou 11, ni avec un disque de console.

`/tsaware:no` est indispensable à l'édition de liens : avec l'option par défaut de lld, Windows refuse de charger le driver (erreur 487, c0000018).

## Reprise (2026-12-31)
- **État au 01/01, 06:20 UTC.** Envoi groupé sur `essais` : TRIM sur petit disque virtuel, support remplacé, manque de mémoire, minuterie sur un disque lent, essais `demontage` et fichier en lecture seule (`taille`). Simulation complète réussie (512 et 4 096 octets). Passage précédent 53066443097 (07bc04d) : 24 sur 27, échecs `chiffre` (TRIM) et `memoire` sur Server 2025 (critère), corrigés.
- **Prochaine étape** : passage complet neuf (16 essais par serveur). S'il réussit : texte de la PR, fusion dans `main`. Puis redimensionnement (avec 4c692f8) et BitLocker sur un volume rempli, paquet pour les VM.
- **Fini** : driver, formatage, réparation, optimisation automatique et volumes chiffrés. PR ouverte, non fusionnée.
- **Ajouté le 31 décembre**, voir les parties du même nom plus bas : écritures groupées, écritures refusées par le disque, alerte de Windows pour un volume abîmé.
- **Désactivation de BitLocker** sur un volume FATX plein (`tests/sandbox/dechiffrer.ps1`) : Windows refuse de commencer (0x8007007B), le volume reste chiffré et rien ne change (Server 2022 et 2025). Les noms raccourcis qui lèveraient la limite sont étudiés sur une autre branche.
- **Vitesses** : `FatUpdateDirentFromFcb` n'écrit l'entrée d'un fichier que si elle change (suppression rapide : une écriture et un vidage de moins par ajout vidé). Le vidage du cache du disque entre les données et la taille est voulu : le garder. En suppression rapide, `FO_WRITE_THROUGH` posé par le driver sur une écriture alignée ne fait plus partir la taille à chaque bloc : elle attend la minuterie d'une seconde ou la fermeture (`FatxSizeLater`, `WriteLateSizes`). Les données partent toujours sans attendre, et la taille après elles. Écriture directe demandée par le programme (`CCB_FLAG_WRITE_THROUGH_BY_US` absent) et `FlushFileBuffers` : taille tout de suite. Retour à l'ancien réglage : `FATX_LATE_SIZE` à `FALSE` dans `fatprocs.h`. Comparé à Windows par `croissance.ps1` (passage 53063149255, Server 2022 et 2025, 01/01/2027) : sur des photos du disque prises pendant l'écriture, NTFS, FAT32 et exFAT perdent tout depuis l'ouverture du fichier (4 à 8 s), FATX environ 1 s par blocs de 4 et 64 Kio, jusqu'à 3 s par blocs de 1 000 octets (données laissées au cache paresseux). Disque virtuel détaché : rien de perdu par aucun des quatre. Réglage gardé. Prouvé en simulation par `taille_tardive` dans `volumes.exe`, une coupure à chaque écriture.
- **Fichier changé pendant sa défragmentation** : `deplacement` dans `volumes.exe` et `Automatique` dans `essai.ps1`. Volume ni abîmé ni signalé abîmé.
- **Reste** : essais dans des machines virtuelles Windows 10 et 11, puis sur un vrai PC ; fusion de la PR ensuite ; `defrag` commun, attendu de VolFormat ; liste « Reste à faire » plus bas. Bugs connus et limites : README.

## Fait
- `core/`, `tools/fatxtool.c` : lecture, écriture, vérification, réparation et formatage sur images.
- `core/fatx_parts.c` : recherche des partitions Xbox et Xbox 360 sur un disque entier (`fatxtool image parts`). `tests/test_parts.sh` réussit.
- `driver/fsd/` (fatxfsd.sys, dérivé de fastfat, licence MS-PL) : lecture, essayée sous Wine. Compilé et chargé.
- `tests/nt/` : faux noyau pour exécuter le driver sous Wine.
  - `lire.exe` + `compare.py` : contenu identique sur 69 images aléatoires (FATX et XTAF, secteurs de 512 et 4096).
  - `abime.exe` : 15 000 essais d'images abîmées ou de disque arraché en lecture, sans plantage.
- `driver/vol/` (fatxvol.sys) : volumes, lettres automatiques, images attachées. Réussit `tests/nt/volumes.exe` (faux noyau) : lecture, retrait refusé avec un fichier ouvert, retrait annulé, 20 arrachages avec fichiers ouverts sans fuite, secteurs de 512 et 4096.
- `tools/fatxctl.c` : images, optimisation, contrôle, lettres. Messages de fatxctl et ufatx.dll en français sur un Windows en français, en anglais sinon (`T(fr, en)`) ; les commandes ont un nom anglais et un nom français.
- `driver/fmt/` (ufatx.dll) : `FormatVolume` pour VolFormat (FATX et XTAF), `ChkdskEx` et `FormatEx` pour Windows. `tests/fmt/essai.sh` réussit sous Wine sur des fichiers. L'interface de chkdsk n'est pas documentée : à valider dans Windows.
- Pas d'installateur : décision d'Alyx du 2026-12-31, aucun driver n'en a. `driver/files.sh` crée tous les fichiers dans `build/files`. L'installation, la mise à jour et la désinstallation se font avec les commandes du README, que les essais lancent telles quelles (`Poser` dans `tests/sandbox/fenetres.ps1`, `tests/sandbox/manuel.ps1`). `driver/fatx.reg` : textes des évènements. `driver/fmt/volformat.reg` : entrées de VolFormat (formatage, chkdsk, futur defrag). `driver/tasks/` : les deux tâches planifiées.
- Écriture dans `driver/fsd/` (`/DFATX_READ_ONLY=0` ; la valeur par défaut reste la lecture seule) : ordre strict des écritures, voir « Écritures groupées ».
  - Barrières : chaîne avant son rattachement, chaîne et données avant l'augmentation de la taille, entrée de dossier avant la libération des clusters, nouvelle entrée avant la suppression de l'ancienne lors d'un déplacement.
  - `close.c` : fermeture différée seulement sur un volume en bon état (corrige une fuite après arrachage).
  - `allocsup.c` : la recherche de la fenêtre suivante dépend de `NumberOfWindows > 1`, plus de FAT32 (corrige un arrêt sur un petit volume presque plein).
- `tests/nt/ecrire.c` (opérations au hasard comparées à un modèle) et `tests/crash/coupure.c` (coupures simulées), sous Wine avec le faux noyau : volumes de 2 Mo à 1,2 Go, FATX et XTAF, secteurs de 512 et 4096, 0 erreur sur les dernières séries. Une coupure peut laisser des clusters perdus, ou un fichier déplacé présent dans les deux dossiers.
  - `RtlFindLongestRunClear` est remplacée dans `fakent.c` : celle de Wine 9 rend parfois une position ou une longueur fausse. Le driver n'était pas en cause.
- `tests/nt/arrache.c` : disque arraché ou écritures refusées pendant des opérations, puis reformatage. 0 volume invalide, 0 fuite. Corrigé grâce à lui : un dossier chargé par une création échouée gardait le volume en mémoire (`FatCheckForDismount`).
- Dossier refusé par le disque à sa fermeture (`FatxMetaCloseStream`) : son flux reste ouvert, et la minuterie l'écrit plus tard, après sa chaîne. Avant, le gestionnaire de cache l'écrivait seul : dossier abîmé si le disque acceptait de nouveau puis était arraché (graine 429 de `arrache`). Verrouillage et démontage ferment ces flux (`FatxCloseIdleDirectories`).
- Vidage du cache du disque quelques secondes après la dernière écriture (`FatMarkVolume`, appelée par `FatDeferredCleanVolume`), même après une erreur.
- Journal du volume, `fatxfsd.jnl` : reprise au montage après une coupure (`core/fatx_journal.c`, `driver/fsd/fatxjrnl.c`, voir `driver/journal/README.md`). Essais `tests/crash/coupure.c` avec `REPRISE=1` (reprise), `2` (reprise coupée) et `3` (disque modifié par une console entre-temps), lancés par `tests/outils/jm.sh` : 8 volumes, plus de 19 000 coupures avec reprise, aucun fichier altéré. Aucun cluster perdu, sauf si la console sert après une coupure pendant la création du journal. 36 images coupées montées par le driver sous Wine : toutes saines ensuite.
- `driver/journal/` : journal d'événements des deux drivers. `tests/nt/journal.c` réussit. Voir `driver/journal/README.md`.
- TRIM : les clusters libérés sont envoyés au disque quand le volume est au repos. **Aucun verrou pendant l'envoi ni l'attente** (`FatxTrimSend`) : BitLocker peut retenir un TRIM jusqu'à avoir modifié ses propres fichiers sur ce volume. Les clusters envoyés sont retirés de l'espace libre jusqu'à la réponse (`FatxMetaTrimming`), un quart de l'espace libre au plus à la fois ; verrouillage, démontage et retrait attendent la réponse 30 s au plus, puis refusent. Essai : `rendre` dans `tests/nt/volumes.c`, et `ecrire.c` en mode T. Valeur `Trim` de la clé `Parameters`. Déplacement de clusters par `FSCTL_MOVE_FILE`, utilisé par `fatxctl defragmenter`.
- Liens symboliques et jonctions (`driver/fsd/fatxlink.c`). Un lien vers un fichier est un petit fichier avec l'attribut système : en-tête de 24 octets puis point d'analyse. Un lien vers un dossier est un dossier système qui contient `fatxfsd.link`, caché. Si un autre outil enlève l'attribut système, le lien redevient un petit fichier ordinaire. `tests/nt/liens.c` réussit, ainsi que 956 coupures simulées : aucun lien ni fichier abîmé.
- Liens physiques : refusés (`STATUS_NOT_SUPPORTED`), décision du 2026-12-27. Étude, si elle est reprise un jour : la seule voie sûre face à la console est une copie complète par nom, que le driver garde identiques (place multipliée par le nombre de noms ; comparer les copies avant la première écriture qui suit un montage ; marquer le groupe pendant l'écriture).
- `chkdsk` et `defrag` de Windows : rien n'est intercepté. `chkdsk` voit un système de fichiers tiers comme RAW et charge `uraw.dll`, jamais `ufatx.dll`. **Ne pas installer d'`uraw.dll`** : le module commun est fait par le projet VolFormat. `ufatx.dll` exporte `ChkdskEx` selon l'interface commune (`driver/fmt/volchk.h`, copié de VolFormat 1.1) et `driver/fmt/volformat.reg` écrit `HKLM\SOFTWARE\VolFormat\Checkers\FATX`. Essayé avec le vrai `chkdsk` et l'`uraw.dll` de VolFormat 1.1 (`tests/sandbox/chkdsk.ps1`, Server 2022 et 2025). `chkdsk` écrit d'abord « RAW » et peut ajouter une ligne sur les clichés instantanés : normal pour un système tiers.
- `ChkdskEx` sur un volume qui n'est pas FATX (NTFS, FAT16, FAT32, RAW, FATX à l'en-tête détruit) : erreur, sans verrou, démontage ni écriture, même avec la réparation. Couvert par `tests/fmt/essai.sh`.
- Disque interne, comme NTFS et FAT : drivers chargés au démarrage (`start= system`), nature fixe ou amovible reprise du disque, lettre rendue par le gestionnaire de montage, montage automatique désactivable (`mountvol /N`), mode hors connexion respecté, volume retiré si Windows crée une partition à sa place, identifiants différents pour deux disques copiés. Le formatage garde le numéro de série, donc la lettre. Essayé par `tests/nt/volumes.exe`. La politique de cache et l'éjection sont celles du disque.
  - Différence connue : un disque de console n'a pas de table de partitions, la Gestion des disques peut donc proposer de l'initialiser. **Il faut refuser.** La lettre se change avec `fatxctl lettre`.
  - Pas de fichier d'échange ni d'hibernation sur un volume FATX. Windows ne chiffre pas un volume déjà en FATX : chiffrer d'abord, formater ensuite.
  - Lecteur de cartes : une carte insérée dans un lecteur déjà branché n'est vue qu'après `fatxctl chercher`.
- Optimisation automatique (`fatxctl entretien`, `driver/tasks/optimisation.xml`), copiée sur `ScheduledDefrag`, la tâche de Windows pour NTFS : maintenance automatique, période d'une semaine, échéance d'un mois, PC inactif et sur secteur, arrêt au retour de l'utilisateur, priorité normale, sans reprise avant la maintenance suivante (relevé dans le XML de `ScheduledDefrag` sous Server 2022). Disque dur : défragmentation si 10 % des données ou plus sont dans des fichiers en morceaux de moins de 64 Mo en moyenne (seuils habituellement cités pour Windows, pas confirmés dans la documentation de Microsoft). SSD : TRIM complet, une fois par mois.
  - Gardes-fous : rien sur un volume abîmé ou en lecture seule ; volume refermé entre deux étapes pour qu'un retrait passe ; pause si un autre programme se sert du disque ; déplacements de 16 Mo au plus, chacun complet ou nul.
  - Différences voulues avec NTFS : pas de défragmentation mensuelle des SSD (elle sert aux clichés instantanés, absents de FATX) ; rien si le disque ne dit pas s'il est un SSD.
  - Réglage : `fatxctl entretien non`, ou la valeur `AutoOptimize` de la clé `Parameters`. Trace : journal Application de Windows, source FATX for Windows.
- Paquet d'essai, créé par `tests/sandbox/paquet.sh` : drivers avec écriture et journal détaillé. Lancé par `.github/workflows` sur Windows Server 2022, à la demande ou par un envoi sur la branche `essais`. Gratuit sur un dépôt public avec les machines standard de GitHub.

## Reste à faire
1. Vérifier sur une vraie console que le fichier `fatxfsd.jnl` est toléré.
2. Essais en machine virtuelle sous Windows 10 et 11 (ils remplacent le Bac à sable) : démarrage avec un disque interne, retrait à chaud, vidage mémoire en cas d'écran bleu.
   Ordre fixé : GitHub, puis machines virtuelles, puis vrai PC sous Windows 10. Liste dans `tests/vm/LISEZMOI.txt`.
3. Mesure de la mémoire sous Windows, `tests/sandbox/memoire.ps1` : lire les résultats (voir « Fuites de mémoire »).
4. Essayer ufatx.dll (VolFormat) dans Windows 10 et 11.
5. Nettoyage : `driver/fsd/lfn.h`, `fastfat.rc`.

## Taille de la partition
- La longueur de la table, donc la place de la racine, se déduit de la taille de la partition : rien dans l'en-tête ne la donne. `fatx_moved` (`core/fatx_geom.c`) cherche la vraie racine. Agrandie : parmi les pages de ce qui passe maintenant pour la table. Réduite : après la place attendue, seulement si rien ne s'y trouve alors que des clusters sont attribués (256 Mio au plus). Une page n'est retenue que si ses entrées ont leurs clusters attribués dans la table ; ses dossiers et le journal départagent les cas douteux.
- `FATX_MOVED` : la disposition d'origine est retrouvée, les fichiers se lisent. `FATX_CUT` : la table n'a pas bougé, mais des fichiers continuent après la fin. Dans les deux cas : `Vcb->FatxMoved`, lecture seule, pas de journal, pas de TRIM, pas d'événement 55. `fatx_check` refuse de réparer (`FATX_EROFS`), après un premier passage sans écriture.
- Au montage par le driver, un journal intact, écrit pour cette taille et à sa place (`fxj_proves`), évite de relire toute la table.
- Effet de bord voulu : une taille de cluster fausse dans l'en-tête est parfois reconnue de la même façon, et la réparation est refusée au lieu de tout détruire.
- Limites connues : volume réduit dont tous les fichiers sont dans la partie retirée de la table (vu comme vide) ; volume réduit dont un fichier est tout entier après la fin (monté en écriture : les clusters utilisés restent valides avec la taille d'origine, et la réparation refuse). `fatxvol` ne montre pas un volume de console dont la taille supposée est fausse : rien n'y est écrit.
- Essais : `run_moved` et `run_resized` (`tests/test_core.c`), `taille` (`tests/nt/volumes.c`), `tests/sandbox/taille.ps1`.

## Compiler et tester
- `driver/build.sh` : clang-cl-20, lld-link-20, paquets NuGet microsoft.windows.wdk.x64 et microsoft.windows.sdk.cpp 10.0.28000 extraits dans `/tmp/wdk`.
- `tests/nt/build.sh` puis `lire.exe image taille_de_secteur` sous wine64 9, avec un environnement réduit (`env -i PATH HOME WINEPREFIX`) : sinon Wine s'arrête avec « free(): invalid pointer ».
- `python3 tests/nt/compare.py fatxtool lire.exe lanceur dossier nombre graine`
- `tests/outils/` : scripts d'aide utilisés depuis `/tmp` (`bw.sh` compile la version avec écriture, `gw.sh` lance `ecrire`, `multi.sh` enchaîne opérations et coupures, `mkdisk.sh`, `sym.sh`). Leurs chemins sont à adapter.
- `gcc -O2 -Wall -Wno-unused-result -o build/coupure tests/crash/coupure.c core/fatx.c core/fatx_geom.c core/fatx_check.c`, puis `coupure image secteur prefixe essais graine`. `SANS_VIDAGE=1` ignore les vidages : des erreurs doivent alors apparaître.

## Blocage à la première écriture sur le vrai Windows (corrigé)

`CcPinRead` prend un Bcb en partage. `FatxWriteBarrier` écrit les Bcb par `CcUnpinRepinnedBcb(TRUE)`, qui les veut pour
lui seul : si l'appelant tient encore la page, le fil s'attend lui-même. Confirmé par les piles du noyau de Server 2022.
Les pages sont maintenant prises avec `PIN_EXCLUSIVE` (`FatxPinFlags`), et le faux noyau arrête l'essai si le cas revient.

`FatAllocateDiskSpace` ne rendait pas au compte d'espace libre les clusters demandés mais non trouvés à l'endroit exact
(`FSCTL_MOVE_FILE`). Défaut présent dans fastfat, corrigé, trouvé par l'optimisation simulée (`ecrire`, sortie en `O` ou `TO`).

Connu, bénin : coupure pendant la toute première création de `fatxfsd.jnl`, puis écriture par une console avant le
retour sous Windows : 16 clusters restent perdus, sans fichier touché. `fatxctl reparer` les range dans `FOUND.000`.

## Premier essai réel des écritures (Server 2022, ee0a020)

Réussis : écritures, contenu relu, volumes valides après détachement, liens symboliques dans les deux sens avec NTFS,
défragmentation. Corrigés ensuite, revérifiés sur Server 2022 (1f21868) : `mklink /J` (cmd.exe exige le nom NTFS, voir `FatxCallerIsCmd`) ;
vidage d'un volume démonté et verrouillé, refusé avec l'erreur 1006, ce qui empêchait la réparation et le formatage d'un
volume FATX déjà monté.

## Verrou tournant dans du code paginé (corrigé)

clang plaçait `FatAddToWorkque`, `FatRemoveOverflowEntry` et `FatUnlockVolumeInternal` dans des fonctions de la section PAGE. Ces petites fonctions prennent un verrou tournant : si Windows avait retiré la page de la mémoire, il s'arrêtait. Le compilateur de Microsoft ne le fait pas. `driver/build.sh` compile maintenant avec `/Ob1` et refuse un driver où le cas revient.

## Bloc try exécuté sans y être entré (corrigé)
Server 2025 s'arrêtait quand un disque chiffré par VeraCrypt était débranché pendant une écriture (`chiffre.ps1`, commits 4dc2bd8 et cf40374). La machine de GitHub ne revient pas après un écran bleu : l'essai paraissait seulement bloqué. Reproduit par `coffre` dans `volumes.exe`.
clang met le début et la fin d'un bloc `__try` à l'adresse de retour de l'appel qui les précède, et Windows prend cette adresse pour une place dans le bloc suivant. Si l'appel lève une erreur, le `__finally` d'un bloc jamais commencé s'exécute, avec des variables sans valeur : ici, `CcUnpinData` dans `ReadPage` (`fatxmeta.c`), quand la page n'est plus lisible. Ou bien un `__finally` s'exécute deux fois. 255 limites étaient dans ce cas.
`driver/build.sh` passe maintenant par l'assembleur et met un `nop` après ces appels (`separer`), comme le compilateur de Microsoft. `driver/portees.py` lit les tables du driver compilé et arrête la compilation s'il en reste une.

## TRIM sans effet sur un petit disque virtuel (corrigé)
- Essai `chiffre` (Server 2022 et 2025, 40f1d2b puis 07bc04d) : le TRIM partait, mais un disque VHDX ne rendait aucun bloc. Depuis aa56e8c, une commande ne prend qu'un quart des clusters libres, pour en laisser aux fichiers ; sur 127 Mio libres, aucune étendue ne couvrait un bloc entier de 32 Mio. Sans perte de données. Moitié des clusters libres en dessous de 512 Mio libres.
- Simulation : `blocs` dans `volumes.exe`, 3 blocs rendus sur 4, 1 avant.
- Reste : à chaque coupure entre deux commandes, un bloc de 32 Mio au plus n'est pas rendu.

## Volume plein (cherché, aucun défaut)
- Constat d'ExtFS : dossier créé sans bloc quand le volume est plein, ses noms écrits au début du volume ; blocs gardés après une écriture refusée. FATX pas touché : `FatCreateNewDirectory` laisse le nom marqué effacé jusqu'à ce que le dossier ait son premier cluster, et `FatAddFileAllocation` rend ce qu'il a pris avant de refuser.
- Constat d'AppleFS (suppression refusée, journal trop petit) : pas touché. Effacer ne demande aucun cluster, et le journal a une taille fixe ; sans place pour lui, le volume s'en passe (`absent`, 16 volumes pleins sans journal).
- Simulation : `plein` dans `volumes.exe`, 400 volumes par taille de secteur, FATX et XTAF, clusters de 16 384 octets et d'un secteur, 0 à 4 clusters libres, 70 opérations au hasard chacun ; clusters libres comparés à chaque pas, chaînes comparées aux tailles, tout relu après remontage.
- Place promise (constat d'XFS) : pas touché. Les clusters sont attribués dans la demande elle-même, avant que le cache accepte l'écriture ou que la taille change (`FatAllocateDiskSpace`, `NumberOfFreeClusters` baissé sous verrou) ; ceux qui attendent un TRIM ne sont pas comptés libres. Une écriture par fichier projeté tombe toujours dans une place attribuée : la taille du fichier est fixée avant. Simulation : `promis` dans `volumes.exe`, 32 cas par taille de secteur.
- Windows : `plein.ps1`, à lancer au prochain passage.

## Fuites de mémoire
- Simulation, `volumes.exe` : `memoire` (13 suites, 500 tours), `refusees` (3 000 ouvertures refusées de noms différents, sans verrouiller ni démonter), 120 refus d'écriture suivis d'un retrait. Compte des blocs par étiquette : aucun de plus. `arrache.exe`, modes 10 et 11 (volume réécrit sans verrouillage puis arraché) : la fuite vue une fois avec la graine 260 ne se reproduit plus en 3 200 essais.
- Windows : `memoire.ps1` compte la mémoire du noyau par étiquette avant et après trois séries de passages, sur NTFS, FAT32 puis FATX. Vu sur la branche `bitlocker-rempli` (passage 53048176795, Server 2022 et 2025) : rien de gardé à l'attache, au démontage forcé ni à l'arrachage ; après des fichiers créés et effacés, nos blocs montent (`Fatn` jusqu'à 1 432) puis reviennent seuls au niveau de départ (13) en une à deux minutes. Passage 53066443097, Server 2025 (07bc04d) : arrachage, arrachage sans vidage, attache, démontage forcé, ouvertures refusées et liens, rien de gardé, `IoFc` toujours à 0 ; seuls restent `FatN` et `FatE`, des blocs libérés que Windows garde dans ses listes de réserve (FAT32 de même), sans aucun fichier gardé (`FatF` revient à 15). L'essai remesure donc jusqu'à quatre minutes avant de parler de fuite, et recommence un passage quand une étiquette de Windows a grossi. Le vérificateur de drivers ne compte les fuites qu'au déchargement d'un driver, et `fatxvol` ne se décharge pas.

## Bloc unique réécrit sur place (cherché, aucun défaut)
Constat d'AppleFS : une coupure pendant la réécriture d'un bloc sans copie rend un volume illisible. L'en-tête FATX n'est écrit qu'au formatage, le journal a deux copies. La table et les dossiers n'ont pas de copie, le format n'en prévoit pas : l'ordre des écritures rend chaque secteur valide, ancien ou nouveau. `tests/crash/coupure.c` garde une partie des secteurs au hasard, aussi à l'intérieur d'une page, et `test_core` coupe la réparation. Reste supposé : le disque écrit un secteur entièrement ou pas du tout.

## Dossier déplacé dans lui-même (corrigé)

Constat venu d'ExtFS (31/12). `FatSetRenameInfo` ne refusait que les sous-dossiers ouverts : A vers `A\X` passait, le driver écrivait A dans A, effaçait l'entrée d'origine et tournait sans fin avec le volume pris. Il remonte maintenant de parent en parent depuis la destination comprise, et rend `STATUS_ACCESS_DENIED`. Essais : `dedans` dans `tests/nt/liens.c` (106 refus et deux déplacements croisés), et par appel direct dans `essai.ps1`, avec NTFS à côté.

## Listes parcourues sans verrou (cherchées, aucune)

Écran bleu trouvé dans ExtFS (31/12) : une vidange suivait un fichier passé dans une autre liste. Relu ici : l'arbre des fichiers (`ParentDcbQueue`, noms) n'est modifié et parcouru qu'avec le volume en exclusif, ce que des `NT_ASSERT` contrôlent maintenant à chaque accès en simulation, même volume verrouillé ; tailles tardives : liste sur la pile aussi, mais chaque lien n'est touché qu'avec le verrou de `fatxmeta.c`, et le volume partagé empêche un fichier de disparaître ; fermetures différées : `FatCloseQueueMutex` ; volumes : `FatData.Resource` ; `fatxvol` : `Lock`. Essai Windows : `Course` dans `essai.ps1`, vidages et verrouillages pendant des créations, déplacements et effacements.

## Périphérique supprimé pendant sa propre demande (corrigé)

`fatxvol` prévient le système de fichiers d'un retrait par une demande Plug and Play. Celui-ci y répond en supprimant son périphérique, que la fin de la demande utilise encore. `TellFileSystem` rendait trop tôt sa référence sur ce périphérique : la mémoire pouvait être libérée avant. Écran bleu sur Server 2022 avec le vérificateur de drivers (drapeau 0x10, entrées-sorties), jamais vu sans lui. Étape trouvée avec la compilation pas à pas (`FATX_PAS`, bouton « Run workflow »).

## Volume remonté pendant son retrait (corrigé)

Le système de fichiers accepte un retrait et se démonte ; `fatxvol` supprime le volume quelques millisecondes plus tard. Entre les deux, un autre programme (explorateur, antivirus) pouvait ouvrir le volume, et Windows le remontait : le volume était alors supprimé encore monté. Vu dans la trace pas à pas de Server 2022, où le remontage commence juste après « structures liberees ». `Dead` est maintenant posé avant le démontage, et `TellFileSystem` prend `DeviceLock` pour attendre un montage déjà commencé.

## Verrou de retrait de fatxvol (remplacé)

Après ces deux corrections, Server 2022 s'arrêtait encore à des moments variables autour d'un détachement, seulement avec les vérifications d'entrées-sorties du vérificateur (0x10) : rien avec 0x2B ni 0x80. `fatxvol` comptait ses demandes avec un `IO_REMOVE_LOCK`, que ce drapeau surveille, et le réinitialisait après un retrait annulé, ce que Windows interdit. Il est remplacé par `EX_RUNDOWN_REF`, prévu pour être réutilisé. Depuis : cinq essais complets avec 0x10 et un avec 0xBB, sans arrêt. Le code d'arrêt n'a jamais pu être lu (la machine de GitHub ne revient pas après un écran bleu) : la cause exacte est donc déduite des essais, pas lue dans un vidage. À surveiller dans les machines virtuelles, où un vidage est possible.

## Écritures groupées
`driver/fsd/fatxmeta.c`. Les autres modules ne modifient que le cache. Un point de reprise écrit ce qui a changé, dans cet ordre : journal, nouvelles chaînes, liens des anciennes chaînes vers les nouvelles, dossiers, fins des chaînes coupées, avec un vidage du cache du disque entre deux étapes. Les clusters libérés ne sont rendus qu'une fois que plus rien ne les cite sur le disque.
- Quand : une seconde après une modification, au vidage demandé par un programme, au démontage, quand il manque de la place. En suppression rapide, aussi à la fermeture d'un fichier écrit, comme fastfat.
- Une coupure perd au plus ce qui a suivi le dernier point de reprise. Le volume reste valide : 60 volumes et 46 000 coupures simulées, dans les deux règles de retrait, avec reprise interrompue.
- Clusters d'un dossier supprimé : ses pages sont écrites une dernière fois, puis oubliées, avant que quelqu'un d'autre les reçoive. Essai : `ecrire.exe`, nom de sortie commençant par D (dossier supprimé, disque rempli par un fichier, coupures) ; 20 volumes, 12 000 coupures, 0 erreur ; un défaut volontaire y est bien vu.
- Un disque qui refuse est réessayé après 1, 2, 4 s et ainsi de suite, jusqu'à 64 s. Une page déjà envoyée est renvoyée telle quelle après un refus : voir « Écritures refusées ».

## Support remplacé (corrigé)
Défaut : les écritures en attente (groupes, journal, taille différée) passaient avec `SL_OVERRIDE_VERIFY_VOLUME` ; une carte changée recevait celles de l'ancienne. Et `FatVerifyVolume` ne comparait que l'en-tête : une copie passait pour la même carte. En simulation, 72 cas sur 80.

- Seul le fil qui vérifie, ou le montage, passe outre la vérification. `FatxMediumChanged` demande au disque son compteur de changements (support retirable, au plus toutes les 0,5 s) avant chaque groupe ; la minuterie appelle `IoVerifyVolume` sans verrou.
- Compteur changé : `FatxMetaSame` compare le journal (numéro, marque au hasard par montage, somme), la table et les dossiers en mémoire. Différent : `STATUS_WRONG_VOLUME`, rien n'est écrit. Pareil : le volume et les fichiers ouverts continuent.
- `fatxvol` suit le compteur du lecteur, marque ses volumes à vérifier et retire ceux qui n'y sont plus.
- Une requête qui a déjà changé quelque chose ne rend pas `STATUS_VERIFY_REQUIRED` (elle serait refaite) mais une erreur.
- `remplace` (88 cas) et `lecteur` (16 cas) dans `volumes.exe`, en 512 et 4096. Jamais essayé sur un vrai lecteur.
- Démontage forcé et `FSCTL_INVALIDATE_VOLUMES` : verrou global exclusif, puis chaque fichier ; la minuterie garde le verrou global partagé, sauf pour écrire les tailles différées, où elle garde celui du volume. Essai Windows : `tests/sandbox/demontage.ps1`.

Une demande déjà dans la file de Windows quand le support change ne dépend plus du driver (constat d'ExtFS, 2 Kio de journal écrits sur le nouveau disque, cause pas prouvée) : limite possible, pas essayée. Le journal est contrôlé comme le reste juste avant chaque écriture (`remplace`).

## Manque de mémoire (corrigé)
Défauts trouvés en refusant la mémoire du noyau demande par demande (`volumes.exe image secteur memoire`), tous antérieurs au 01/01/2027 : une création refusée laissait dans le dossier une entrée jamais utilisée, qui cachait les fichiers suivants au montage d'après ; un fichier fermé, démonté ou présent à l'arrêt de Windows pouvait perdre sa taille ou son contenu ; un déplacement laissait le fichier dans deux dossiers, ou inutilisable ; un volume restait impossible à démonter ; un refus de mémoire passait pour un refus du disque ; au montage, une question sans réponse valait « non » (BitLocker, protection, taille, autre format).

- `fatxmem.c` attend une seconde au plus. `FatxMustHaveMemory` porte l'attente à dix secondes, du premier changement qu'on ne sait pas défaire jusqu'à la fin de la demande, et pour toute une fermeture.
- Écriture de page (constat d'XFS, 5 fichiers faux sous Server 2025) : Windows semble oublier une page refusée faute de mémoire, pas prouvé. Le driver rendait l'erreur tout de suite : 1 656 pertes sans erreur sur 2 304 cas simulés. `FatxPageWriteAgain` recommence toute la demande, sans verrou, cinq secondes pour l'écriture différée et le fil des pages modifiées, dix pour un vidage, une fermeture ou un démontage. Ensuite : `STATUS_FILE_LOCK_CONFLICT` comme fastfat, erreur au vidage suivant, évènement 50. Simulation (`pages`, 7 284 cas par taille de secteur, Windows oublie la page) : aucune perte sous cinq secondes, aucune sans signal au-delà. La table et les dossiers ne passent pas par là : `fatxmeta.c` les écrit lui-même.
- Fichier en lecture seule (`taille.ps1`, passage 53099000741, Server 2022) : intact et refusé comme sous NTFS, mais renommer un autre fichier par-dessus rend l'erreur 183 au lieu de 5. C'est le code de fastfat, gardé ; l'essai compare maintenant aussi à FAT32.
- Bloc de dossier pas lu, faute de mémoire ou refus du disque (constat d'ExtFS) : pas touché, la demande échoue (`absent`, 688 cas par taille de secteur). Lecture sans mémoire : jamais « réussi » sans le contenu.
- Un refus veut dire que rien n'a été fait. Écritures groupées et journal : rien n'est jeté ni compté comme refus du disque, la minuterie recommence ; au démontage et à l'arrêt, dix secondes au plus.
- `FatxMemoryRefused` compte les refus, ceux du disque compris (`FatxNoteStatus`). Un montage ou une vérification qui le voit changer échoue avec `STATUS_INSUFFICIENT_RESOURCES`, sans rien écrire. `fatxctl entretien` passe un volume dont une question reste sans réponse ; `ufatx.dll` ne formate pas.
- Essais, par taille de secteur : `sansmem` (18 opérations, avec ou sans refus du disque), `sansredite` (même demande renvoyée, et vidages : même réponse, même disque), `sansmonter` (8 sortes de disques), `sansfin` (démontage, verrouillage, arrêt). Jamais essayé sous Windows.
- Minuterie : les tailles différées sont écrites sans le verrou global, pendant une seconde environ, le reste au passage suivant (`lent`).
- Écriture par le cache acceptée puis perdue après un démontage forcé (vu chez ExtFS) : pas touché (`apres`, 30 demandes sur 48 volumes par taille de secteur, toutes refusées) ; `demontage.ps1` le contrôle aussi, avec une limite de 120 secondes par démontage.
- `FSCTL_INVALIDATE_VOLUMES` avec des fichiers qui restent ouverts (vu chez ReiserFS) : pas touché, l'accès suivant remonte le volume en lecture et écriture, par `fatxvol` aussi (`invalide`, simulation).
- Écriture en deux temps du serveur de fichiers de Windows (`IRP_MN_MDL`, puis `IRP_MN_COMPLETE`), coupée par un démontage forcé (vu chez XFS et ExtFS) : touché, « réussi » était rendu pour des données perdues, comme dans fastfat. Corrigé (`FatxFastMdlWriteComplete`, `FatCompleteMdl`) : le volume est contrôlé de nouveau sous le verrou du fichier et la fin rend une erreur. Simulation : scène `apres`, qui échoue sans la correction. Jamais essayé sous Windows par un vrai partage réseau. La simulation n'a qu'un fil : un démontage entre le contrôle et la copie d'une écriture ordinaire n'est contrôlé que par relecture du code (verrou du fichier gardé) et par `demontage.ps1`.
- Cherché, pas touché : volume libéré pendant la purge d'un démontage forcé (`purge`) ; purge du cache bloquée par une page épinglée ; page d'un dossier effacé écrite sur le fichier qui reprend ses clusters (`reattribue`).

## Écritures refusées par le disque
- L'écriture différée d'un fichier est signalée par Windows : message, événement 50 avec le nom du fichier.
- Ce que Windows ne signale pas, le driver le fait de la même façon (`FatxReportLost`, `fatxsup.c`) : vidage refusé à la fermeture ou une seconde après une petite écriture en suppression rapide, données jetées pendant un verrouillage ou un démontage, noms et table refusés. Pour les noms et la table, une fois, au nom du volume, jusqu'à ce que le disque accepte de nouveau.
- `FlushFileBuffers` rend l'erreur, même si l'écriture perdue était celle de Windows.
- Un refus peut aussi faire perdre au disque ce que son cache avait accepté : le vidage suivant réussit alors sans rien prouver. `FatxRefused` compte les refus, d'où qu'ils viennent. `fatxmeta.c` garde la dernière version de chaque page de table ou de dossier envoyée depuis le dernier vidage (`FatxMetaRemember`) ; après un refus, `FlushDisk` les renvoie toutes, vide, et recommence si un autre refus arrive entre-temps. L'ordre est libre : ce qui peut être ensemble dans le cache est valide dans n'importe quelle combinaison. Après un point de reprise en échec, `Copy` contient ce qui a été envoyé, et la suite repart de là dans l'ordre.
- Contenu d'un fichier : `FatxNoteWritten` et `FatxContentLost`. Le vidage du fichier rend une erreur, une fois, si le disque a refusé quelque chose après avoir accepté ce contenu et avant d'être vidé.
- Au montage, le cache du disque est vidé avant la première écriture (reprise du journal comprise).
- Essais en simulation : `arrache.exe`, modes 4 et 5 (le disque perd une partie quelconque de son cache), et `cache_perdu` dans `volumes.exe`.
- Essai : `tests/sandbox/refus.ps1`, avec un disque virtuel qui refuse les écritures (`tests/refus/`), comparé à NTFS, FAT32 et exFAT.

- Disque interne passé en lecture seule : une perte peut être annoncée deux fois pour un fichier, par Windows à l'écriture différée (évènement 141), puis par le driver au démontage (évènement 50). NTFS fait pareil quand son démontage réussit ; FAT32 et exFAT l'annoncent une fois. Gardé : ne plus rien dire au démontage risquerait une perte muette, Windows ne disant pas ce qu'il a annoncé.

## Volume à réparer

FATX n'a pas de marque « volume abîmé ». Le driver la tient dans le journal (`FXJ_DAMAGED`, champ `flags` de `fxj_block`, à zéro dans les journaux plus anciens) et la rend à Windows par `FSCTL_IS_VOLUME_DIRTY`.
- Posée : table ou dossier incohérent, erreur de lecture du support, reprise du journal impossible, `FSCTL_MARK_VOLUME_DIRTY` (dont le contrôle de l'optimisation automatique, s'il trouve un problème grave).
- Pas posée : arrachage ou coupure que la reprise du journal termine, disque retiré, disque plein, demande refusée. fastfat la posait pour presque toute erreur.
- Gardée d'un montage à l'autre. Sans journal (volume plein, lecture seule), seulement jusqu'au démontage.
- Effacée par `ChkdskEx` après une réparation sans problème grave restant, et par un formatage.
- Un défaut n'est connu que lorsque le driver le rencontre : le montage ne parcourt pas tout le volume.
- Chaîne du dossier racine coupée : le volume est monté en lecture seule et marqué (`FatxRootBroken`, `FatxShortenRoot`), parce que la fenêtre de Windows a besoin du nom du système de fichiers. La racine s'arrête là où sa chaîne s'arrête. Rien n'est écrit, pas même le journal : la table peut dire libres des clusters de la racine. Avant ce contrôle (`root_ok`), l'ouverture du journal pouvait en prendre un.
- Secteur de la racine illisible, au montage ou après : le volume est monté, le nom est donné, la lecture du dossier rend une erreur et le volume est marqué.
- En-tête non valide, ou table illisible sur le support : pas de montage, Windows voit le volume comme RAW. `ufatx.dll` ne pourrait pas le réparer non plus.
- Défaut trouvé pendant l'usage, une fois par montage : `FatxAlert` (`fatxsup.c`) annonce par une tâche de fond que le support est parti puis revenu (`GUID_IO_MEDIA_REMOVAL`, `GUID_IO_MEDIA_ARRIVAL`, sur le PDO rendu par `TargetDeviceRelation`). Le volume reste monté, et Windows regarde de nouveau s'il est abîmé. Rien au montage : Windows regarde de lui-même un disque qui arrive. Rien pour un volume qui ne doit pas être écrit. Règle commune : `docs/adding-a-filesystem.md` de VolFormat, partie 5.
- Disque abîmé déjà là à l'ouverture de session : tâche planifiée `FATX for Windows\Alert` (`driver/tasks/alerte.xml`), qui lance `fatxctl alerte session`. Le programme attend 15 s après le démarrage de l'Explorateur, puis envoie `FSCTL_FATX_ALERT` à chaque volume. Pour les volumes de `fatxvol`, une demande par disque.
- Windows Server n'affiche rien. Ce que Windows 10 et 11 affichent reste à voir dans les machines virtuelles.
- `fatxvol` transmet au disque la demande `TargetDeviceRelation`, sans quoi aucun événement n'arrive à un programme inscrit sur un volume. Le PDO est donc celui du disque : la demande vaut pour tous ses volumes FATX. Une image attachée par `fatxctl` n'a pas de disque PnP : pas d'événement, mais `FSCTL_IS_VOLUME_DIRTY` répond.
- Une fois par montage, y compris d'un volume déjà marqué, `FatxNotifyDamaged` écrit l'évènement 55 dans le journal Système (`IO_FILE_SYSTEM_CORRUPT_WITH_NAME`, 0xC0040037), y compris pour une image. Le nom écrit est celui de `Vpb->RealDevice`, `\Device\FatxVolumeN` et non `\Device\HarddiskVolumeN` : c'est aussi celui que `QueryDosDevice` rend pour la lettre. `IO_FILE_SYSTEM_CORRUPT`, sans `_WITH_NAME`, serait l'évènement 41. `driver/fatx.reg` inscrit `IoLogMsg.dll` pour le texte de l'évènement.
- La fenêtre de réparation est celle de Windows. Elle cherche dans System32 « U » + nom du système de fichiers + « .dll ». Le driver rend « FATX » pour FATX comme pour XTAF : `ufatx.dll` suffit pour les deux.

Réparation (`core/fatx_check.c`) : les chaînes perdues ne sont jamais libérées. Un dossier perdu, reconnu à ses entrées, est adopté avec ses noms (`DIRnnnn.CHK`), le reste devient des fichiers. Ordre d'écriture : fins de chaîne, dossier `FOUND.nnn`, puis chaque entrée ; une coupure ne laisse que des clusters perdus. Essais : `make check` (racine coupée, réparations de suite, disque plein, coupures pendant la réparation).

## Autre système sous un ancien en-tête
`fatx_recognize` (`core/fatx_geom.c`) sert à `fatxvol`, à `fatxfsd` avant tout montage, et `fatx_foreign` à `ufatx.dll` avant toute réparation. Au moindre doute : `STATUS_UNRECOGNIZED_VOLUME`, donc volume RAW. Pas `STATUS_DISK_CORRUPT_ERROR` : ce volume n'est peut-être pas à nous.

Volume trouvé par sa seule place (`IOCTL_FATXVOL_FIXED`, ni table `****PARTINFO****` ni volume au début du disque) : `Vcb->FatxUntouched`. Rien n'est écrit avant la première écriture demandée : pas de journal, de reprise, de date d'accès, ni de note « à réparer ». `FatxWake` (`fatxjrnl.c`) fait alors la reprise et le journal, et relit tout, comme `FatVerifyVolume` pour un support inchangé. `fatxctl entretien` interroge `FSCTL_FATX_UNTOUCHED`. Conséquences : un défaut trouvé dans un tel volume est signalé, mais oublié au débranchement s'il n'y a pas eu d'écriture ; un volume jamais modifié n'est pas optimisé.

## Volumes chiffrés

- Essai : `tests/sandbox/chiffre.ps1`, à la demande (`bureau` dans le workflow). VeraCrypt est téléchargé par l'essai, avec somme de contrôle et signature vérifiées.
- Un volume VeraCrypt est un périphérique `\Device\VeraCryptVolumeX`, monté par `fatxfsd` sans `fatxvol`. Dans un fichier, il refuse les demandes de type de disque et de place sur le disque. Dans une partition, il donne le type si le disque accepte TRIM, et la place (`IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS`) seulement avec « Allow Windows Disk Defragmenter ».
- `fatxctl entretien` ignore un volume qui ne donne pas sa place. Mesuré pour NTFS au même endroit, sur Server 2025 : `defrag /O` agit quand la place est donnée (4 cas sur 4) et ne fait rien sinon (5 cas sur 6). Sur Server 2022, `defrag /O` n'a rien affiché dans les 10 cas.
- `IRP_MJ_FLUSH_BUFFERS` : VeraCrypt répond succès sans rien transmettre (option « ordered flush barriers » coupée par défaut depuis la 1.26.30) ; il ouvre le disque en écriture directe.
- Disque retiré en cours d'usage, `tests/sandbox/arrachage.ps1` (Server 2022 et 2025). Sans chiffrement, NTFS et FATX rendent les mêmes codes : erreur 21 à chaque appel. Sous VeraCrypt, le volume reste présent sans son disque. NTFS ne signale une écriture différée perdue qu'une fois : le vidage suivant du même fichier rend un succès, ou même le premier (Server 2025) ; Windows ne le dit que par « Application Popup 26 » et « Ntfs 50 ». L'ancien `fatxfsd` faisait de même (premier vidage réussi après 8 s sur Server 2022). Maintenant : `NonPaged->FatxWriteError` garde une écriture différée refusée, rendue au vidage suivant de n'importe quel fichier du volume ; `Vcb->FatxDeviceGone` est posé par une erreur « périphérique absent », chaque vidage et chaque écriture relisent alors le secteur 0 (`FatxCheckDevice`). Démonter de force un volume NTFS dans cet état bloque VeraCrypt ; pas un volume FATX.
- Reformatage, `tests/sandbox/reformatage.ps1` (Server 2022 avec le vérificateur, et 2025) : 36 passages de FATX ou XTAF vers NTFS, FAT32 et exFAT par la commande `format`, juste après des écritures, avec des fichiers ouverts ou projetés en mémoire, fermés seulement une fois l'autre système monté. Les fichiers internes gardent le Vpb de notre volume, dont `DeviceObject` n'est effacé qu'après leur fermeture (`FatCheckForDismount`).
- Après une désinstallation, ne rien réinstaller avant le redémarrage : Windows supprime alors les services marqués (`DeleteFlag`) et les fichiers en attente. Mise à jour avec le driver chargé : un `.sys` chargé se renomme, il ne se remplace pas.
- Périphériques laissés dans le noyau, `tests/sandbox/objets.ps1` (Server 2022 et 2025, NTFS comme référence) : dix montages et démontages de FATX dans VeraCrypt, forcés, sur place, refusés, ou d'un disque de console n'en laissent aucun. `FatMountVolume` rend déjà la référence de Windows sur `TargetDeviceObject` : ne pas en rendre une de plus. Windows en laisse un par disque VHD NTFS attaché, même sans nos drivers.
- Disque chiffré en entier : `random_start` (`core/fatx_parts.c`) mesure la répartition des octets des 64 premiers Kio. Si elle est celle du hasard, les volumes aux places fixes sont ignorés.
- BitLocker (mesuré sur Server 2022 et 2025, de 100 Mo à 2 To) : le premier secteur chiffré, lu par `\\.\PhysicalDriveN`, porte « -FVE-FS- » et, après l'identifiant à 160, trois places de 64 Kio à 176, 184 et 192. Chaque copie commence par « -FVE-FS- » et donne à 56 la place du début déplacé du volume (8 Kio, nombre de secteurs à 28) : juste après la première zone jusqu'à 3 Go, vers 3 Go au-delà. Dans le volume, ces places se lisent à zéro, toute écriture non nulle est refusée avec l'erreur 19. BitLocker To Go (créé sur Server 2022 par `PrepareVolume` avec un lecteur de découverte FAT32 ; Server 2025 le refuse, erreur 803100ed) : premier secteur « MSWIN4.1 », identifiant à 424, places à 440, et début déplacé de 10544 secteurs (5,1 Mio) sur 256 Mo, 12480 (6,1 Mio) sur 4 Go. Le nombre de secteurs, à 28 dans chaque copie, donne donc la longueur à réserver. Vraie clé USB : pas essayée.
- Pourquoi les zones ne bougent pas sur FATX (journal du driver, niveau 2, Server 2025) : au montage, BitLocker crée `TEMP{identifiant}` (42 caractères, accepté), puis `FVE2.{identifiant}` et `FVE2.{identifiant}.n` (43 et 45 caractères, refusés avec c0000033). Il note 24615 et 24655 à chaque montage et garde ses zones. Un FAT32 ou un exFAT écrit dans un volume chiffré accepte ces noms : BitLocker y crée ses fichiers et déplace sa première zone dans l'un d'eux. Ne jamais accepter ces noms sur FATX sans revoir la réserve.
- `fatx_bitlocker_zones`, `fatx_format_around` et `fatx_reserve` (`core/`) ; `FatxCoversBitLocker` au montage (`fatxsup.c`) : `Vcb->FatxNotReserved`, donc lecture seule, sans reprise du journal ni événement 55. Places illisibles : lecture seule aussi. Disque physique impossible à ouvrir ou à lire : lecture seule si le filtre `\Driver\fvevol` est sous le volume, montage ordinaire sinon (VeraCrypt n'a pas ce filtre). Volume sans disque (`IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS` refusé comme inconnu) : montage ordinaire. Volume en plusieurs morceaux : ordinaire si un morceau montre le début du volume tel quel, lecture seule si l'un est sous BitLocker. `ufatx.dll` fait de même et refuse alors le formatage et la réparation. Essayé en simulation (`tests/nt/volumes.c`, 13 cas) ; sous Windows, `tests/sandbox/dechiffrer.ps1` essaie le volume sur deux disques. Essai : `tests/sandbox/bitlocker.ps1`.

## Noms
Premières versions : « OpenFATX », `openfatx.sys`, jamais publiées. Depuis le 2026-12-27 : « FATX for Windows », `fatxfsd.sys` et le service du même nom ; `fatxvol.sys` n'a pas changé.

Sur les volumes, `openfatx.jnl` est renommé en `fatxfsd.jnl` au montage (un seul secteur écrit, avant la reprise), et les liens créés sous l'ancien nom (`openfatx.link`) restent lus. Vérifié : 600 reprises après coupure sur 4 volumes écrits par l'ancien driver, aucun fichier perdu, un seul journal ensuite. Si l'ancien driver sert de nouveau sur un volume renommé, il y crée un deuxième journal, qui reste alors un fichier ordinaire.
