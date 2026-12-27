# Journal d'événements

Fichier : `C:\Windows\Logs\OpenFATX\openfatx.log`, commun à `openfatx.sys` et `fatxvol.sys`. À 2 Mo, il devient `openfatx.log.1`, qui remplace le précédent.

Réglages dans `HKLM\SYSTEM\CurrentControlSet\Services\openfatx\Parameters`, lus au chargement des drivers :

| Valeur | Type | Effet |
|---|---|---|
| `Journal` | DWORD | 0 : rien. 1 : événements (par défaut). 2 : aussi chaque demande reçue, avec les noms de fichiers. |
| `JournalFile` | SZ | Autre fichier, en chemin noyau, par exemple `\??\D:\driver.log`. S'il est inaccessible, retour au fichier habituel. |

Au niveau 1 : chargement, disque et partitions trouvés, lettre donnée, montage, retrait demandé ou arrachage, libération du volume, erreurs du disque et arrêts volontaires. Le contenu des fichiers n'est jamais noté.

## Après un gel

La dernière ligne du fichier donne la dernière étape. Les lignes sont écrites sans passer par le cache de Windows, mais par un thread séparé : les toutes dernières peuvent manquer. Avant le chargement, le montage, la recherche des partitions et le retrait, le driver attend que la ligne soit écrite (une seconde au plus).

Au niveau 2, chaque demande a une ligne « début » et une ligne « fin » avec le même numéro. Un « début » sans « fin » est une demande qui n'a pas abouti. Les lectures et écritures servies directement par le cache de Windows (Fast I/O) ne sont pas notées.

## Après un écran bleu

Les 64 derniers Ko du journal sont aussi ajoutés au fichier de vidage, même s'ils n'étaient pas encore sur le disque. Dans WinDbg : `.enumtag`, données `{5C9E1B70-3F0B-4C57-9E0A-0FA7C0DE0001}`. À défaut, chercher `OPENFATX-LOG-1` dans le fichier. La mémoire est circulaire : les dates indiquent où se trouve la fin.
