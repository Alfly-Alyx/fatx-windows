/*
 * Journal d'evenements commun a fatxfsd.sys et fatxvol.sys.
 *
 * Chaque ligne va d'abord dans une memoire circulaire, puis un thread l'ecrit dans un fichier, sans passer par
 * le cache de Windows. Apres un gel, le fichier contient les dernieres lignes ecrites ; apres un ecran bleu,
 * la memoire circulaire est aussi dans le fichier de vidage (voir README.md).
 *
 * Reglages, dans HKLM\SYSTEM\CurrentControlSet\Services\fatxfsd\Parameters, lus au chargement :
 *   Journal (DWORD)     0 : rien, 1 : evenements (defaut), 2 : aussi chaque demande recue, avec les noms de fichiers
 *   JournalFile (SZ)    chemin noyau du fichier, par defaut \SystemRoot\Logs\FATX\fatxfsd.log
 *   VolumeJournal (DWORD) 0 : pas de fichier fatxfsd.jnl sur les volumes, donc pas de reprise ; 1 par defaut
 *
 * Le journal ne contient jamais le contenu des fichiers, et leurs noms seulement au niveau 2.
 */
#ifndef FATXLOG_H
#define FATXLOG_H

#ifndef FATXLOG_NAME
#define FATXLOG_NAME "fatxfsd"
#endif

extern int __cdecl _snprintf(char *, size_t, const char *, ...);
extern ULONG FatxLogLevel;
extern ULONG FatxLogVolumeJournal;
/* 0 si TRIM est interdit dans nos parametres (Trim) ou dans tout Windows (fsutil behavior set DisableDeleteNotify 1) */
BOOLEAN FatxLogTrimEnabled(VOID);

/* a PASSIVE_LEVEL, une fois par driver ; le journal ne fait jamais echouer le chargement */
VOID FatxLogStart(VOID);
VOID FatxLogStop(VOID);

/* a tout niveau jusqu'a DISPATCH_LEVEL ; les formats Unicode (%S, %wZ) sont interdits, voir FatxLogName */
VOID __cdecl FatxLogWrite(PCSTR Driver, PCSTR Format, ...);
#define FatxLog(...)      do { if (FatxLogLevel >= 1) FatxLogWrite(FATXLOG_NAME, __VA_ARGS__); } while (0)
#define FatxLogDetail(...) do { if (FatxLogLevel >= 2) FatxLogWrite(FATXLOG_NAME, __VA_ARGS__); } while (0)

/* attend que tout soit dans le fichier, une seconde au plus : avant une etape qui peut planter. PASSIVE_LEVEL. */
VOID FatxLogWait(VOID);

/* etape d'une operation qui plante la machine d'essai : compile avec FATX_PAS, note l'etape et laisse le temps de l'envoyer */
#ifdef FATX_PAS
#define FatxStep(...) do { LARGE_INTEGER d_; d_.QuadPart = -15000000LL; FatxLog(__VA_ARGS__); FatxLogWait(); KeDelayExecutionThread(KernelMode, FALSE, &d_); } while (0)
/* la meme chose, a partir du deuxieme attachement seulement */
extern ULONG FatxStepAgain;
#define FatxStepLater(...) do { if (FatxStepAgain > 1 && KeGetCurrentIrql() == PASSIVE_LEVEL) FatxStep(__VA_ARGS__); } while (0)
#else
#define FatxStepLater(...) ((void)0)
#define FatxStep(...) ((void)0)
#endif

/* nom en UTF-8, raccourci par le debut s'il est trop long ; Name peut etre NULL. IRQL <= APC_LEVEL. */
typedef struct { CHAR Text[120]; } FATXLOG_NAME_BUFFER;
PCSTR FatxLogName(PCUNICODE_STRING Name, FATXLOG_NAME_BUFFER *Buffer);

/* erreur rendue par une demande : ignore les reponses normales, et limite le nombre de lignes par seconde */
VOID FatxLogError(PCSTR Driver, PCSTR What, NTSTATUS Status);

/* remplace les entrees du driver pour noter le debut et la fin de chaque demande (niveau 2) */
VOID FatxLogTrace(PDRIVER_OBJECT DriverObject);

#endif
