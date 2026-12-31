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
