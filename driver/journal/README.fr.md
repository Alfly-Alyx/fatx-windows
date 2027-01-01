[English](README.md) | **Français**

# Journal d'événements

Fichier : `C:\Windows\Logs\FATX\fatxfsd.log`, commun à `fatxfsd.sys` et `fatxvol.sys`. À 2 Mo, il devient `fatxfsd.log.1`, qui remplace le précédent.

Réglages dans `HKLM\SYSTEM\CurrentControlSet\Services\fatxfsd\Parameters`, lus au chargement des drivers :

| Valeur | Type | Effet |
|---|---|---|
| `Journal` | DWORD | 0 : rien. 1 : événements (par défaut). 2 : aussi chaque demande reçue, avec les noms de fichiers. |
| `JournalFile` | SZ | Autre fichier, en chemin noyau, par exemple `\??\D:\driver.log`. S'il est inaccessible, retour au fichier habituel. |

Au niveau 1 : chargement, disque et partitions trouvés, lettre donnée, montage, retrait demandé ou arrachage, libération du volume, erreurs du disque et arrêts volontaires. Le contenu des fichiers n'est jamais noté.

## Après un gel

La dernière ligne du fichier donne la dernière étape. Les lignes sont écrites sans passer par le cache de Windows, mais par un thread séparé : les toutes dernières peuvent manquer. Avant le chargement, le montage, la recherche des partitions et le retrait, le driver attend que la ligne soit écrite (une seconde au plus).

Au niveau 2, chaque demande a une ligne « début » et une ligne « fin » avec le même numéro. Un « début » sans « fin » est une demande qui n'a pas abouti. Les lectures et écritures servies directement par le cache de Windows (Fast I/O) ne sont pas notées.

## Après un écran bleu

Les 64 derniers Ko du journal sont aussi ajoutés au fichier de vidage, même s'ils n'étaient pas encore sur le disque. Dans WinDbg : `.enumtag`, données `{5C9E1B70-3F0B-4C57-9E0A-0FA7C0DE0001}`. À défaut, chercher `FATXDRV-LOG-1` dans le fichier. La mémoire est circulaire : les dates indiquent où se trouve la fin.

# Journal du volume (`fatxfsd.jnl`)

Distinct du journal d'événements : c'est lui qui remet le volume en ordre après un arrachage, comme `$LogFile` sur NTFS. exFAT n'en a pas. Code : `core/fatx_journal.c` (format et reprise), `driver/fsd/fatxjrnl.c` (driver).

- Fichier ordinaire et caché de 8 Ko à la racine, créé au premier montage en écriture, ou à la première écriture si le volume a seulement été trouvé par sa place sur le disque. La console le voit comme n'importe quel fichier. Windows ne le montre pas et refuse de l'ouvrir tant que le volume est monté.
- Avant une opération, le driver y note les zones de la table concernées, les fichiers en cours d'agrandissement ou de raccourcissement, et le déplacement en cours. La note est vidée sur le disque avant la suite.
- Au montage, s'il reste des notes, la reprise libère les clusters perdus, ajuste les chaînes à la taille des fichiers et termine le déplacement. Une reprise interrompue recommence au montage suivant.
- Différence avec NTFS : il n'enregistre pas de contenu à recopier, il indique où regarder. Les décisions viennent de l'état réel du disque. Si le disque a servi sur une console entre-temps, un journal périmé ne peut donc pas écraser ce qu'elle a écrit.

Limites :
- Seules les métadonnées sont protégées. Un fichier en cours de copie garde sa dernière taille enregistrée, souvent 0.
- La reprise parcourt tous les dossiers et la table : sa durée dépend du volume. Elle n'a lieu qu'après une interruption.
- Au-delà de 256 fichiers en cours d'écriture à la fois, les suivants ne sont pas notés : une coupure peut leur laisser des clusters en trop.
- Une coupure pendant la création du journal, suivie d'une utilisation sur console, peut laisser quelques clusters perdus.
- Un volume démonté sans être propre n'est plus repris avec ses fichiers encore ouverts : il faut les rouvrir.
- Jamais essayé sur une vraie console.

Pour s'en passer : `VolumeJournal` (DWORD) à 0, dans la même clé que ci-dessus. Le driver garde alors seulement l'ordre strict des écritures.
