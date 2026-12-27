/* Journal d'evenements : voir fatxlog.h. */
#include <ntifs.h>
#include <stdarg.h>
#include "fatxlog.h"

extern int __cdecl _vsnprintf(char *, size_t, const char *, va_list);

#define TAG 'gLxF'
#define RING_SIZE 65536                 /* puissance de 2 */
#define MAX_LINE  400
#define MAX_FILE  (2 * 1024 * 1024)     /* au-dela, le fichier devient fatxfsd.log.1 */
#define RETRY     (-5 * 10000000LL)     /* fichier inaccessible : nouvel essai dans 5 s */

static const WCHAR DefaultFolder[] = L"\\SystemRoot\\Logs\\FATX";
static const WCHAR DefaultFile[] = L"\\SystemRoot\\Logs\\FATX\\fatxfsd.log";
/* {5C9E1B70-3F0B-4C57-9E0A-0FA7C0DE0001} : identifie nos donnees dans un fichier de vidage */
static const GUID DumpGuid = { 0x5c9e1b70, 0x3f0b, 0x4c57, { 0x9e, 0x0a, 0x0f, 0xa7, 0xc0, 0xde, 0x00, 0x01 } };

ULONG FatxLogLevel;
ULONG FatxLogVolumeJournal = 1;

/* Head : octets ajoutes depuis le debut, Tail : octets deja dans le fichier. Position dans Ring : modulo RING_SIZE. */
static struct { CHAR Magic[16]; ULONGLONG Head, Tail; CHAR Ring[RING_SIZE]; } Log = { "FATXDRV-LOG-1" };
static KSPIN_LOCK Lock;
static KEVENT Work, Written;
static PETHREAD Thread;
static volatile BOOLEAN Started, Stop;
static WCHAR FileName[260], OldName[264];
static CHAR Pending[RING_SIZE];           /* au thread seulement */
static KBUGCHECK_REASON_CALLBACK_RECORD CrashRecord;
static LONG Sequence;

VOID __cdecl FatxLogWrite(PCSTR Driver, PCSTR Format, ...)
{
    CHAR Line[MAX_LINE]; LARGE_INTEGER Time; TIME_FIELDS t; va_list Args; int n, m; KIRQL Irql; ULONG i;
    if (!Started) return;
    KeQuerySystemTime(&Time); ExSystemTimeToLocalTime(&Time, &Time); RtlTimeToTimeFields(&Time, &t);
    n = _snprintf(Line, sizeof(Line) - 2, "%04d-%02d-%02d %02d:%02d:%02d.%03d %s [%x] ", t.Year, t.Month, t.Day, t.Hour, t.Minute, t.Second,
                  t.Milliseconds, Driver, (ULONG)(ULONG_PTR)PsGetCurrentThreadId());
    if (n < 0) return;
    va_start(Args, Format); m = _vsnprintf(Line + n, sizeof(Line) - 2 - n, Format, Args); va_end(Args);
    n = m < 0 || m > (int)sizeof(Line) - 2 - n ? (int)sizeof(Line) - 2 : n + m;
    Line[n++] = '\r'; Line[n++] = '\n';
    KeAcquireSpinLock(&Lock, &Irql);
    for (i = 0; i < (ULONG)n; i++) Log.Ring[(Log.Head + i) & (RING_SIZE - 1)] = Line[i];
    Log.Head += n;
    KeReleaseSpinLock(&Lock, Irql);
    KeSetEvent(&Work, IO_NO_INCREMENT, FALSE);
}

PCSTR FatxLogName(PCUNICODE_STRING Name, FATXLOG_NAME_BUFFER *Buffer)
{
    ULONG i = 0, n = 0, Count; PCHAR o = Buffer->Text;
    if (Name == NULL || Name->Buffer == NULL) { o[0] = 0; return o; }
    Count = Name->Length / sizeof(WCHAR);
    if (Count > sizeof(Buffer->Text) - 8) { i = Count - (sizeof(Buffer->Text) - 8); o[n++] = '.'; o[n++] = '.'; o[n++] = '.'; }
    for (; i < Count && n < sizeof(Buffer->Text) - 4; i++) {
        ULONG c = Name->Buffer[i];
        if (c < 0x20) c = '?';
        if (c < 0x80) o[n++] = (CHAR)c;
        else if (c < 0x800) { o[n++] = (CHAR)(0xC0 | c >> 6); o[n++] = (CHAR)(0x80 | (c & 63)); }
        else { if (c >= 0xD800 && c < 0xE000) c = 0xFFFD; o[n++] = (CHAR)(0xE0 | c >> 12); o[n++] = (CHAR)(0x80 | (c >> 6 & 63)); o[n++] = (CHAR)(0x80 | (c & 63)); }
    }
    o[n] = 0;
    return o;
}

VOID FatxLogError(PCSTR Driver, PCSTR What, NTSTATUS Status)
{
    static LONGLONG Second; static LONG Lines, Skipped; LARGE_INTEGER Now; LONG Lost;
    if (FatxLogLevel < 1) return;
    switch (Status) {
    /* reponses normales a une demande */
    case STATUS_OBJECT_NAME_NOT_FOUND: case STATUS_OBJECT_PATH_NOT_FOUND: case STATUS_OBJECT_NAME_INVALID: case STATUS_OBJECT_NAME_COLLISION:
    case STATUS_NO_SUCH_FILE: case STATUS_NO_MORE_FILES: case STATUS_END_OF_FILE: case STATUS_ACCESS_DENIED: case STATUS_SHARING_VIOLATION:
    case STATUS_FILE_IS_A_DIRECTORY: case STATUS_NOT_A_DIRECTORY: case STATUS_DIRECTORY_NOT_EMPTY: case STATUS_CANNOT_DELETE: case STATUS_DELETE_PENDING:
    case STATUS_FILE_LOCK_CONFLICT: case STATUS_INVALID_PARAMETER: case STATUS_INVALID_DEVICE_REQUEST: case STATUS_CANT_WAIT: case STATUS_PENDING:
    case STATUS_MEDIA_WRITE_PROTECTED: case STATUS_UNRECOGNIZED_VOLUME: case STATUS_BUFFER_OVERFLOW: case STATUS_BUFFER_TOO_SMALL: case STATUS_CANCELLED:
        return;
    }
    if (NT_SUCCESS(Status)) return;
    /* un disque arrache peut rendre des milliers d'erreurs ; le compte n'a pas besoin d'etre exact */
    KeQuerySystemTime(&Now);
    if (Now.QuadPart / 10000000 != Second) { Second = Now.QuadPart / 10000000; Lines = 0; }
    if (InterlockedIncrement(&Lines) > 20) { InterlockedIncrement(&Skipped); return; }
    Lost = InterlockedExchange(&Skipped, 0);
    if (Lost) FatxLogWrite(Driver, "%d erreurs de plus, non notees", Lost);
    FatxLogWrite(Driver, "erreur %08x : %s", Status, What);
}

/* ---------- fichier ---------- */

static NTSTATUS OpenLog(PHANDLE Handle)
{
    UNICODE_STRING Name; OBJECT_ATTRIBUTES Attributes; IO_STATUS_BLOCK Iosb; HANDLE Folder; NTSTATUS Status; int Tries;
    for (Tries = 0; ; Tries++) {
        RtlInitUnicodeString(&Name, FileName);
        InitializeObjectAttributes(&Attributes, &Name, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
        /* sans FILE_WRITE_DATA, chaque ecriture va a la fin : les deux drivers partagent le fichier */
        Status = ZwCreateFile(Handle, FILE_APPEND_DATA | FILE_READ_ATTRIBUTES | DELETE | SYNCHRONIZE, &Attributes, &Iosb, NULL, FILE_ATTRIBUTE_NORMAL,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN_IF,
                              FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE | FILE_WRITE_THROUGH, NULL, 0);
        if (Status != STATUS_OBJECT_PATH_NOT_FOUND || Tries) return Status;
        RtlInitUnicodeString(&Name, DefaultFolder);
        InitializeObjectAttributes(&Attributes, &Name, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
        if (NT_SUCCESS(ZwCreateFile(&Folder, FILE_LIST_DIRECTORY | SYNCHRONIZE, &Attributes, &Iosb, NULL, FILE_ATTRIBUTE_NORMAL,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN_IF, FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0))) ZwClose(Folder);
    }
}

static VOID Rotate(HANDLE Handle)
{
    IO_STATUS_BLOCK Iosb; FILE_STANDARD_INFORMATION Info; PFILE_RENAME_INFORMATION Rename; ULONG Length;
    if (!NT_SUCCESS(ZwQueryInformationFile(Handle, &Iosb, &Info, sizeof(Info), FileStandardInformation)) || Info.EndOfFile.QuadPart < MAX_FILE) return;
    for (Length = 0; OldName[Length]; Length++) ;
    Length *= sizeof(WCHAR);
    Rename = ExAllocatePoolWithTag(PagedPool, sizeof(*Rename) + Length, TAG);
    if (Rename == NULL) return;
    RtlZeroMemory(Rename, sizeof(*Rename));
    Rename->ReplaceIfExists = TRUE; Rename->FileNameLength = Length; RtlCopyMemory(Rename->FileName, OldName, Length);
    ZwSetInformationFile(Handle, &Iosb, Rename, sizeof(*Rename) + Length, FileRenameInformation);
    ExFreePoolWithTag(Rename, TAG);
}

/* rend FALSE si des lignes attendent encore */
static BOOLEAN WriteOut(VOID)
{
    HANDLE Handle; IO_STATUS_BLOCK Iosb; NTSTATUS Status; KIRQL Irql; ULONGLONG Head, Tail; ULONG i, n;
    KeAcquireSpinLock(&Lock, &Irql); Head = Log.Head; Tail = Log.Tail; KeReleaseSpinLock(&Lock, Irql);
    if (Head == Tail) return TRUE;
    Status = OpenLog(&Handle);
    if (!NT_SUCCESS(Status)) return FALSE;
    KeAcquireSpinLock(&Lock, &Irql);
    Head = Log.Head; Tail = Log.Tail;
    if (Head - Tail > RING_SIZE) {      /* lignes ecrasees : reprendre au debut d'une ligne */
        Tail = Head - RING_SIZE;
        while (Tail < Head && Log.Ring[Tail & (RING_SIZE - 1)] != '\n') Tail++;
        if (Tail < Head) Tail++;
    }
    n = (ULONG)(Head - Tail);
    for (i = 0; i < n; i++) Pending[i] = Log.Ring[(Tail + i) & (RING_SIZE - 1)];
    i = (ULONG)(Tail - Log.Tail);
    KeReleaseSpinLock(&Lock, Irql);
    if (i) { static const CHAR Lost[] = "... lignes perdues ...\r\n"; ZwWriteFile(Handle, NULL, NULL, NULL, &Iosb, (PVOID)Lost, sizeof(Lost) - 1, NULL, NULL); }
    Status = ZwWriteFile(Handle, NULL, NULL, NULL, &Iosb, Pending, n, NULL, NULL);
    if (NT_SUCCESS(Status)) {
        KeAcquireSpinLock(&Lock, &Irql); Log.Tail = Head; KeReleaseSpinLock(&Lock, Irql);
        KeSetEvent(&Written, IO_NO_INCREMENT, FALSE);
        Rotate(Handle);
    }
    ZwClose(Handle);
    return NT_SUCCESS(Status);
}

static VOID UseFile(PCWSTR Name)
{
    ULONG i;
    for (i = 0; Name[i] && i < RTL_NUMBER_OF(FileName) - 1; i++) FileName[i] = OldName[i] = Name[i];
    FileName[i] = 0; OldName[i] = '.'; OldName[i + 1] = '1'; OldName[i + 2] = 0;
}

static VOID NTAPI LogThread(PVOID Context)
{
    LARGE_INTEGER Delay; BOOLEAN Done = TRUE; ULONG Failures = 0;
    UNREFERENCED_PARAMETER(Context);
    while (!Stop) {
        Delay.QuadPart = RETRY;
        KeWaitForSingleObject(&Work, Executive, KernelMode, FALSE, Done ? NULL : &Delay);
        Done = WriteOut();
        /* fichier choisi dans le registre et inaccessible : revenir au fichier habituel */
        if (!Done && ++Failures == 3) UseFile(DefaultFile);
        /* fichier inaccessible : ne pas recommencer a chaque ligne */
        if (!Done && !Stop) { Delay.QuadPart = RETRY / 10; KeDelayExecutionThread(KernelMode, FALSE, &Delay); }
    }
    WriteOut();
    PsTerminateSystemThread(STATUS_SUCCESS);
}

#ifdef FATX_PAS
ULONG FatxStepAgain;
#endif

VOID FatxLogWait(VOID)
{
    LARGE_INTEGER Delay; ULONGLONG Target; KIRQL Irql; BOOLEAN Done; int i;
    if (!Started) return;
    KeAcquireSpinLock(&Lock, &Irql); Target = Log.Head; KeReleaseSpinLock(&Lock, Irql);
    for (i = 0; i < 10; i++) {
        KeAcquireSpinLock(&Lock, &Irql); Done = Log.Tail >= Target; KeReleaseSpinLock(&Lock, Irql);
        if (Done) return;
        Delay.QuadPart = -100 * 10000LL;
        KeWaitForSingleObject(&Written, Executive, KernelMode, FALSE, &Delay);
    }
}

/* ---------- ecran bleu ---------- */

static KBUGCHECK_REASON_CALLBACK_ROUTINE CrashCallback;
static VOID NTAPI CrashCallback(KBUGCHECK_CALLBACK_REASON Reason, PKBUGCHECK_REASON_CALLBACK_RECORD Record, PVOID Data, ULONG Length)
{
    PKBUGCHECK_SECONDARY_DUMP_DATA d = Data;
    UNREFERENCED_PARAMETER(Record);
    if (Reason != KbCallbackSecondaryDumpData || Length < sizeof(*d)) return;
    d->Guid = DumpGuid; d->OutBuffer = &Log; d->OutBufferLength = min((ULONG)sizeof(Log), d->MaximumAllowed);
}

/* ---------- trace des demandes ---------- */

static PDRIVER_DISPATCH Original[IRP_MJ_MAXIMUM_FUNCTION + 1];
static DRIVER_DISPATCH TraceDispatch;
static NTSTATUS NTAPI TraceDispatch(PDEVICE_OBJECT Device, PIRP Irp)
{
    static const PCSTR Names[] = { "ouvrir", "tube", "fermer", "lire", "ecrire", "infos", "changer infos", "ea", "changer ea", "vider", "infos volume", "changer infos volume",
                                   "dossier", "systeme de fichiers", "ioctl", "ioctl interne", "arret", "verrou", "fin d'utilisation" };
    PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(Irp); UCHAR Major = s->MajorFunction; LONG n = InterlockedIncrement(&Sequence); NTSTATUS Status;
    FATXLOG_NAME_BUFFER Name; PCSTR What = Major < RTL_NUMBER_OF(Names) ? Names[Major] : "pnp ou autre"; PFILE_OBJECT File = s->FileObject;
    if (Major == IRP_MJ_CREATE) FatxLogWrite(FATXLOG_NAME, "%d debut %s %p acces %x options %x %s", n, What, File, s->Parameters.Create.SecurityContext ? s->Parameters.Create.SecurityContext->DesiredAccess : 0, s->Parameters.Create.Options, FatxLogName(File ? &File->FileName : NULL, &Name));
    else if (Major == IRP_MJ_READ || Major == IRP_MJ_WRITE) FatxLogWrite(FATXLOG_NAME, "%d debut %s %p position %I64x taille %x indicateurs %x", n, What, File, s->Parameters.Read.ByteOffset.QuadPart, s->Parameters.Read.Length, Irp->Flags);
    else FatxLogWrite(FATXLOG_NAME, "%d debut %s %p fonction %x.%x code %x", n, What, File, Major, s->MinorFunction,
                      Major == IRP_MJ_SET_INFORMATION || Major == IRP_MJ_QUERY_INFORMATION ? (ULONG)s->Parameters.SetFile.FileInformationClass : Major == IRP_MJ_DEVICE_CONTROL || Major == IRP_MJ_FILE_SYSTEM_CONTROL ? s->Parameters.DeviceIoControl.IoControlCode : 0);
    Status = Original[Major](Device, Irp);          /* Irp n'est plus a nous */
    FatxLogWrite(FATXLOG_NAME, "%d fin %s : %08x", n, What, Status);
    return Status;
}

VOID FatxLogTrace(PDRIVER_OBJECT DriverObject)
{
    ULONG i;
    if (FatxLogLevel < 2) return;
    for (i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++) { Original[i] = DriverObject->MajorFunction[i]; DriverObject->MajorFunction[i] = TraceDispatch; }
}

/* ---------- demarrage ---------- */

static ULONG ReadDword(PCWSTR Key, PCWSTR Name, ULONG Default)
{
    RTL_QUERY_REGISTRY_TABLE Table[2]; ULONG Value = Default;
    RtlZeroMemory(Table, sizeof(Table));
    Table[0].Flags = RTL_QUERY_REGISTRY_DIRECT | RTL_QUERY_REGISTRY_TYPECHECK; Table[0].Name = (PWSTR)Name; Table[0].EntryContext = &Value;
    Table[0].DefaultType = (REG_DWORD << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT) | REG_DWORD; Table[0].DefaultData = &Default; Table[0].DefaultLength = sizeof(Default);
    return NT_SUCCESS(RtlQueryRegistryValues(RTL_REGISTRY_ABSOLUTE, Key, Table, NULL, NULL)) ? Value : Default;
}

BOOLEAN FatxLogTrimEnabled(VOID)
{
    return ReadDword(L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\fatxfsd\\Parameters", L"Trim", 1) != 0 &&
           ReadDword(L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\FileSystem", L"DisableDeleteNotification", 0) == 0;
}

VOID FatxLogStart(VOID)
{
    static const WCHAR Key[] = L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\fatxfsd\\Parameters";
    RTL_QUERY_REGISTRY_TABLE Table[4]; UNICODE_STRING File; ULONG Level = 1, One = 1; static WCHAR Custom[RTL_NUMBER_OF(FileName)]; HANDLE Handle; NTSTATUS Status;
    if (Started) return;
    File.Buffer = Custom; File.Length = 0; File.MaximumLength = sizeof(Custom) - sizeof(WCHAR);
    RtlZeroMemory(Table, sizeof(Table));
    Table[0].Flags = RTL_QUERY_REGISTRY_DIRECT | RTL_QUERY_REGISTRY_TYPECHECK; Table[0].Name = L"Journal"; Table[0].EntryContext = &Level;
    Table[0].DefaultType = (REG_DWORD << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT) | REG_DWORD; Table[0].DefaultData = &One; Table[0].DefaultLength = sizeof(One);
    Table[1].Flags = RTL_QUERY_REGISTRY_DIRECT | RTL_QUERY_REGISTRY_TYPECHECK; Table[1].Name = L"JournalFile"; Table[1].EntryContext = &File;
    Table[1].DefaultType = (REG_SZ << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT) | REG_NONE;
    Table[2].Flags = RTL_QUERY_REGISTRY_DIRECT | RTL_QUERY_REGISTRY_TYPECHECK; Table[2].Name = L"VolumeJournal"; Table[2].EntryContext = &FatxLogVolumeJournal;
    Table[2].DefaultType = (REG_DWORD << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT) | REG_DWORD; Table[2].DefaultData = &One; Table[2].DefaultLength = sizeof(One);
    if (!NT_SUCCESS(RtlQueryRegistryValues(RTL_REGISTRY_ABSOLUTE, Key, Table, NULL, NULL))) { Level = 1; File.Length = 0; FatxLogVolumeJournal = 1; }
    if (Level == 0) return;
    Custom[File.Length / sizeof(WCHAR)] = 0;
    UseFile(File.Length ? Custom : DefaultFile);

    KeInitializeSpinLock(&Lock); KeInitializeEvent(&Work, SynchronizationEvent, FALSE); KeInitializeEvent(&Written, SynchronizationEvent, FALSE);
    Stop = FALSE;
    Status = PsCreateSystemThread(&Handle, THREAD_ALL_ACCESS, NULL, NULL, NULL, LogThread, NULL);
    if (NT_SUCCESS(Status)) {
        if (!NT_SUCCESS(ObReferenceObjectByHandle(Handle, THREAD_ALL_ACCESS, NULL, KernelMode, (PVOID *)&Thread, NULL))) Thread = NULL;
        ZwClose(Handle);
    }
    /* meme sans thread, la memoire circulaire sert encore apres un ecran bleu */
    KeInitializeCallbackRecord(&CrashRecord);
    KeRegisterBugCheckReasonCallback(&CrashRecord, CrashCallback, KbCallbackSecondaryDumpData, (PUCHAR)"FATX for Windows");
    Started = TRUE; FatxLogLevel = Level;
}

VOID FatxLogStop(VOID)
{
    if (!Started) return;
    FatxLogWait();
    Started = FALSE; FatxLogLevel = 0; Stop = TRUE;
    KeSetEvent(&Work, IO_NO_INCREMENT, FALSE);
    if (Thread != NULL) { KeWaitForSingleObject(Thread, Executive, KernelMode, FALSE, NULL); ObDereferenceObject(Thread); Thread = NULL; }
    KeDeregisterBugCheckReasonCallback(&CrashRecord);
}
