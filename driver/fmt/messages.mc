; // Texte de l'evenement 100 de fatxfsd.sys, dans ufatx.dll. %1 : driver, %2 : volume
MessageIdTypedef=DWORD
SeverityNames=(Informational=0x1:SEV_INFORMATIONAL)
FacilityNames=(Fatx=0x4:FACILITY_FATX)
LanguageNames=(English=0x409:MSG00409)
LanguageNames=(French=0x40C:MSG0040C)

MessageId=100
Severity=Informational
Facility=Fatx
SymbolicName=FATX_RESIZE_NOT_FINISHED
Language=English
The size of the FATX volume %2 is being changed, or this was interrupted. It is not mounted until this is finished. The scheduled task "FATX for Windows\Resume" finishes it; if not, run: fatxctl resize X:
.
Language=French
La taille du volume FATX %2 est en cours de changement, ou ce changement a ete interrompu. Il n'est pas monte tant que ce n'est pas fini. La tache planifiee "FATX for Windows\Resume" le termine ; sinon, lancer : fatxctl redimensionner X:
.

MessageId=101
Severity=Informational
Facility=Fatx
SymbolicName=FATX_PARTITION_SIZE
Language=English
The size of the partition of the FATX volume %2 has changed, or is about to. If Disk Management or diskpart asked for it, the scheduled task "FATX for Windows\Resume" now adapts the volume, as soon as no file is open. If another tool did it, the volume stays read-only until you run: fatxctl resize X:
.
Language=French
La taille de la partition du volume FATX %2 a change, ou va changer. Si la Gestion des disques ou diskpart l'a demande, la tache planifiee "FATX for Windows\Resume" adapte maintenant le volume, des qu'aucun fichier n'est ouvert. Si c'est un autre outil, le volume reste en lecture seule jusqu'a la commande : fatxctl redimensionner X:
.
