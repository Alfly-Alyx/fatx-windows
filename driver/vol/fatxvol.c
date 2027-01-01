/*
 * fatxvol - volumes des disques Xbox et Xbox 360.
 *
 * Ces disques n'ont pas de table de partitions standard : Windows n'y voit aucun volume. Ce driver
 * surveille l'arrivee des disques, cherche les partitions FATX aux emplacements de la console, cree un
 * peripherique de volume pour chacune et l'annonce au gestionnaire de montage, qui lui donne une lettre.
 * Le systeme de fichiers est dans fatxfsd.sys. Une image de disque dans un fichier peut aussi etre
 * attachee (voir fatxctl.h).
 *
 * Regles : toute entree-sortie sur un volume tient son verrou de retrait (IO_REMOVE_LOCK) ; les listes
 * sont protegees par Lock ; Lock n'est jamais pris dans les routines de dispatch des volumes.
 */
#include <ntifs.h>
#include <initguid.h>
#include <ntdddisk.h>
#include <ntddvol.h>
#include <mountmgr.h>
#include <mountdev.h>
#include <wdmguid.h>
#include <ioevent.h>
#include <wdmsec.h>
#include "../../core/fatx_parts.h"
#include "fatxctl.h"
#define FATXLOG_NAME "fatxvol"
#include "../journal/fatxlog.h"

#define TAG 'VxtF'
#define MAX_PATH_BYTES 1024
DEFINE_GUID(FATXVOL_CLASS, 0x6d0f3a52, 0x8c1b, 0x4e0e, 0x9a, 0x37, 0x51, 0x2e, 0xc4, 0x70, 0xd9, 0x18);

typedef struct _SOURCE SOURCE, *PSOURCE;

/* extension d'un volume ; celle du peripherique de controle a Source = NULL et Control = TRUE */
typedef struct _VOLUME {
    BOOLEAN Control;
    BOOLEAN Dead;                       /* plus d'entree-sortie : disque parti */
    BOOLEAN Drained;                    /* fin des demandes attendue : plus rien n'utilise Source */
    PDEVICE_OBJECT Self;
    PSOURCE Source;
    LIST_ENTRY Link;
    EX_RUNDOWN_REF InUse;               /* demandes en cours. Pas un IO_REMOVE_LOCK : il ne peut plus servir apres un retrait annule */
    ULONGLONG Offset, Length;
    ULONG Index, SectorSize;
    BOOLEAN Told;                       /* le systeme de fichiers sait que le disque veut une verification */
    BOOLEAN Fixed;                      /* trouve par sa seule place sur un disque, voir IOCTL_FATXVOL_FIXED */
    struct { CHAR Magic[8]; ULONG Serial, Copy; ULONGLONG Offset, Length, DiskSize; } Id;
    UNICODE_STRING Name;
    WCHAR NameBuffer[40];
} VOLUME, *PVOLUME;

/* un disque, ou un fichier image */
struct _SOURCE {
    LIST_ENTRY Link;
    LIST_ENTRY Volumes;
    UNICODE_STRING Name;                /* interface du disque, ou chemin du fichier */
    PFILE_OBJECT File;
    PDEVICE_OBJECT Device;              /* NULL pour un fichier */
    PVOID Notification;
    ULONGLONG Size;
    ULONG SectorSize, Alignment, DiskNumber;
    MEDIA_TYPE MediaType;
    ULONG Characteristics;              /* support amovible, lecture seule : comme le disque */
    BOOLEAN Offline;                    /* disque mis hors connexion dans Windows : aucun volume */
    BOOLEAN Gone;
    BOOLEAN Left;                       /* retrait demande et accepte : le systeme de fichiers est deja verrouille */
    BOOLEAN Pending;                    /* notification a enregistrer, voir RegisterPending */
    ULONG Changes;                      /* supports vus dans le lecteur, compte par le disque */
    KEVENT Registered;
    /* fichier image : un thread fait les entrees-sorties */
    HANDLE Handle;
    PETHREAD Thread;
    KSEMAPHORE Work;
    KSPIN_LOCK QueueLock;
    LIST_ENTRY Queue;
    BOOLEAN Stop;
};

typedef struct _JOB { WORK_QUEUE_ITEM Item; PSOURCE Source; UNICODE_STRING Name; } JOB, *PJOB;

static PDRIVER_OBJECT Driver;
static PDEVICE_OBJECT ControlDevice;
static PVOID DiskNotification;
static LIST_ENTRY Sources;
static KEVENT Lock;                     /* evenement de synchronisation : ne bloque pas les APC */
static ULONG NextIndex;

DRIVER_INITIALIZE DriverEntry;

static VOID Acquire(VOID) { KeWaitForSingleObject(&Lock, Executive, KernelMode, FALSE, NULL); }
static VOID Release(VOID) { KeSetEvent(&Lock, IO_NO_INCREMENT, FALSE); }

static NTSTATUS Complete(PIRP Irp, NTSTATUS Status, ULONG_PTR Information)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, NT_SUCCESS(Status) ? IO_DISK_INCREMENT : IO_NO_INCREMENT);
    return Status;
}

/* ---------- demandes synchrones ---------- */

static NTSTATUS SendIoctl(PDEVICE_OBJECT Device, PFILE_OBJECT File, ULONG Code, PVOID In, ULONG InSize, PVOID Out, ULONG OutSize)
{
    KEVENT Event; IO_STATUS_BLOCK Iosb; PIRP Irp; NTSTATUS Status;
    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildDeviceIoControlRequest(Code, Device, In, InSize, Out, OutSize, FALSE, &Event, &Iosb);
    if (Irp == NULL) return STATUS_INSUFFICIENT_RESOURCES;
    IoGetNextIrpStackLocation(Irp)->FileObject = File;
    IoGetNextIrpStackLocation(Irp)->Flags |= SL_OVERRIDE_VERIFY_VOLUME;     /* on regarde, on n'ecrit pas */
    Status = IoCallDriver(Device, Irp);
    if (Status == STATUS_PENDING) { KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL); Status = Iosb.Status; }
    return Status;
}

/* fatx_part_read : Buffer est en memoire non paginee, aligne sur une page */
static int ReadSource(void *Context, uint64_t Offset, void *Buffer, uint32_t Length)
{
    PSOURCE Source = Context; LARGE_INTEGER Where; IO_STATUS_BLOCK Iosb; NTSTATUS Status;
    Where.QuadPart = (LONGLONG)Offset;
    if (Source->Device == NULL) {
        Status = ZwReadFile(Source->Handle, NULL, NULL, NULL, &Iosb, Buffer, Length, &Where, NULL);
    } else {
        KEVENT Event; PIRP Irp;
        KeInitializeEvent(&Event, NotificationEvent, FALSE);
        Irp = IoBuildSynchronousFsdRequest(IRP_MJ_READ, Source->Device, Buffer, Length, &Where, &Event, &Iosb);
        if (Irp == NULL) return 1;
        IoGetNextIrpStackLocation(Irp)->FileObject = Source->File;
        IoGetNextIrpStackLocation(Irp)->Flags |= SL_OVERRIDE_VERIFY_VOLUME;
        Status = IoCallDriver(Source->Device, Irp);
        if (Status == STATUS_PENDING) { KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL); Status = Iosb.Status; }
    }
    return !NT_SUCCESS(Status) || Iosb.Information != Length;
}

/* ---------- gestionnaire de montage ---------- */

static NTSTATUS MountManager(ULONG Code, PVOID In, ULONG InSize, PVOID Out, ULONG OutSize)
{
    UNICODE_STRING Name; PFILE_OBJECT File; PDEVICE_OBJECT Device; NTSTATUS Status;
    RtlInitUnicodeString(&Name, MOUNTMGR_DEVICE_NAME);
    Status = IoGetDeviceObjectPointer(&Name, FILE_READ_ATTRIBUTES, &File, &Device);
    if (!NT_SUCCESS(Status)) return Status;
    Status = SendIoctl(Device, File, Code, In, InSize, Out, OutSize);
    ObDereferenceObject(File);
    return Status;
}

/* lettre deja donnee au volume, ou 0 */
static CHAR CurrentLetter(PVOLUME Volume)
{
    static const WCHAR Prefix[] = L"\\DosDevices\\"; const ULONG n = RTL_NUMBER_OF(Prefix) - 1;
    struct { MOUNTMGR_MOUNT_POINT Point; WCHAR Name[RTL_NUMBER_OF(Volume->NameBuffer)]; } In;
    PMOUNTMGR_MOUNT_POINTS Out = ExAllocatePoolWithTag(PagedPool, 4096, TAG); CHAR Letter = 0; ULONG i;
    if (Out == NULL) return 0;
    RtlZeroMemory(&In, sizeof(In));
    In.Point.DeviceNameOffset = sizeof(MOUNTMGR_MOUNT_POINT);
    In.Point.DeviceNameLength = Volume->Name.Length;
    RtlCopyMemory((PUCHAR)&In + sizeof(MOUNTMGR_MOUNT_POINT), Volume->Name.Buffer, Volume->Name.Length);
    if (NT_SUCCESS(MountManager(IOCTL_MOUNTMGR_QUERY_POINTS, &In, sizeof(MOUNTMGR_MOUNT_POINT) + Volume->Name.Length, Out, 4096))) {
        for (i = 0; i < Out->NumberOfMountPoints; i++) {
            PWCHAR Link = (PWCHAR)((PUCHAR)Out + Out->MountPoints[i].SymbolicLinkNameOffset);
            if (Out->MountPoints[i].SymbolicLinkNameLength == (n + 2) * sizeof(WCHAR) && RtlCompareMemory(Link, Prefix, n * sizeof(WCHAR)) == n * sizeof(WCHAR) && Link[n + 1] == L':') Letter = (CHAR)Link[n];
        }
    }
    ExFreePoolWithTag(Out, TAG);
    return Letter;
}

/* faux seulement si l'utilisateur a desactive le montage automatique (mountvol /N, ou diskpart) */
static BOOLEAN AutoMount(VOID)
{
    MOUNTMGR_QUERY_AUTO_MOUNT Auto;
    return !NT_SUCCESS(MountManager(IOCTL_MOUNTMGR_QUERY_AUTO_MOUNT, NULL, 0, &Auto, sizeof(Auto))) || Auto.CurrentState != Disabled;
}

/*
 * L'arrivee d'un volume suffit normalement : le gestionnaire de montage rend au volume la lettre qu'il avait
 * (choisie par l'utilisateur ou non), ou lui en donne une. S'il ne l'a pas fait, on la lui demande ; il
 * refuse de lui-meme pour un volume dont l'utilisateur a retire la lettre.
 */
static VOID Announce(PVOLUME Volume, BOOLEAN Arrival)
{
    /* MOUNTMGR_TARGET_NAME et MOUNTMGR_DRIVE_LETTER_TARGET ont la meme forme : longueur, puis nom */
    union { MOUNTMGR_TARGET_NAME Name; UCHAR Space[sizeof(MOUNTMGR_TARGET_NAME) + sizeof(Volume->NameBuffer)]; } In;
    MOUNTMGR_DRIVE_LETTER_INFORMATION Letter; CHAR Current;
    ULONG Size = FIELD_OFFSET(MOUNTMGR_TARGET_NAME, DeviceName) + Volume->Name.Length;
    NTSTATUS Status;
    In.Name.DeviceNameLength = Volume->Name.Length;
    RtlCopyMemory(In.Name.DeviceName, Volume->Name.Buffer, Volume->Name.Length);
    if (Arrival) {
        Status = MountManager(IOCTL_MOUNTMGR_VOLUME_ARRIVAL_NOTIFICATION, &In, Size, NULL, 0);
        FatxLog("volume %u annonce : %08x", Volume->Index, Status);
        FatxStepLater("etape : arrivee annoncee");
        if (!NT_SUCCESS(Status)) return;
        Current = CurrentLetter(Volume);
        if (Current != 0) FatxLog("volume %u, lettre %c donnee par Windows a l'arrivee", Volume->Index, Current);
        else if (!AutoMount()) FatxLog("volume %u : montage automatique desactive, pas de lettre", Volume->Index);
        else {
            Status = MountManager(IOCTL_MOUNTMGR_NEXT_DRIVE_LETTER, &In, Size, &Letter, sizeof(Letter));
            FatxLog("volume %u, lettre %c : %08x", Volume->Index, NT_SUCCESS(Status) && Letter.CurrentDriveLetter ? Letter.CurrentDriveLetter : '-', Status);
        }
        return;
    }
    Status = MountManager(IOCTL_MOUNTMGR_VOLUME_REMOVAL_NOTIFICATION, &In, Size, NULL, 0);
    if (!NT_SUCCESS(Status)) {
        /* Windows sans cette demande : supprimer les liens, sinon la lettre reste affichee */
        struct { MOUNTMGR_MOUNT_POINT Point; WCHAR Name[RTL_NUMBER_OF(Volume->NameBuffer)]; } Delete;
        PVOID Out = ExAllocatePoolWithTag(PagedPool, 4096, TAG);
        if (Out == NULL) return;
        RtlZeroMemory(&Delete, sizeof(Delete));
        Delete.Point.DeviceNameOffset = sizeof(MOUNTMGR_MOUNT_POINT);
        Delete.Point.DeviceNameLength = Volume->Name.Length;
        RtlCopyMemory((PUCHAR)&Delete + sizeof(MOUNTMGR_MOUNT_POINT), Volume->Name.Buffer, Volume->Name.Length);
        MountManager(IOCTL_MOUNTMGR_DELETE_POINTS, &Delete, sizeof(MOUNTMGR_MOUNT_POINT) + Volume->Name.Length, Out, 4096);
        ExFreePoolWithTag(Out, TAG);
    }
}

/* ---------- volumes ---------- */

/*
 * Un volume cree ici ne recoit pas de demandes Plug and Play. On les envoie donc nous-memes au systeme de
 * fichiers monte dessus : il vide son cache et verrouille le volume avant un retrait demande, et libere
 * tout apres un arrachage.
 *
 * Des que le systeme de fichiers a accepte, il se demonte. Un autre programme peut alors ouvrir le volume, et Windows
 * le remonterait juste avant sa suppression : Dead fait echouer les lectures de ce montage. Il est pose par Pnp quand
 * un systeme de fichiers est monte, sinon ici. DeviceLock est tenu par Windows pendant un montage : le prendre attend
 * la fin d'un montage deja commence.
 */
static NTSTATUS TellFileSystem(PVOLUME Volume, UCHAR Minor)
{
    KEVENT Event; IO_STATUS_BLOCK Iosb; PIRP Irp; NTSTATUS Status; KIRQL Irql; PDEVICE_OBJECT Fs = NULL, Top; PVPB Vpb;
    if (Minor == IRP_MN_CANCEL_REMOVE_DEVICE) Volume->Dead = FALSE;
    KeWaitForSingleObject(&Volume->Self->DeviceLock, Executive, KernelMode, FALSE, NULL);
    IoAcquireVpbSpinLock(&Irql);
    Vpb = Volume->Self->Vpb;
    if (Vpb != NULL && (Vpb->Flags & VPB_MOUNTED) && Vpb->DeviceObject != NULL) { Fs = Vpb->DeviceObject; ObReferenceObject(Fs); }
    IoReleaseVpbSpinLock(Irql);
    if (Fs == NULL && Minor == IRP_MN_QUERY_REMOVE_DEVICE) Volume->Dead = TRUE;
    KeSetEvent(&Volume->Self->DeviceLock, IO_NO_INCREMENT, FALSE);
    if (Fs == NULL) return STATUS_SUCCESS;
    /* garder les deux references jusqu'au bout : le systeme de fichiers supprime son peripherique pendant la demande,
       et la fin de la demande passe encore par lui */
    Top = IoGetAttachedDeviceReference(Fs);
    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildSynchronousFsdRequest(IRP_MJ_PNP, Top, NULL, 0, NULL, &Event, &Iosb);
    if (Irp == NULL) { ObDereferenceObject(Top); ObDereferenceObject(Fs); return STATUS_INSUFFICIENT_RESOURCES; }
    Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    IoGetNextIrpStackLocation(Irp)->MinorFunction = Minor;
    Status = IoCallDriver(Top, Irp);
    if (Status == STATUS_PENDING) { KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL); Status = Iosb.Status; }
    ObDereferenceObject(Top);
    ObDereferenceObject(Fs);
    return Status == STATUS_NOT_SUPPORTED ? STATUS_SUCCESS : Status;
}

/*
 * Demande si le volume peut partir. L'optimisation automatique garde des fichiers ouverts, mais les referme entre
 * deux etapes : insister trois secondes avant de refuser le retrait.
 */
static NTSTATUS AskFileSystem(PVOLUME Volume)
{
    LARGE_INTEGER Wait; NTSTATUS Status; ULONG Tries;
    Wait.QuadPart = -50 * 10000LL;
    for (Tries = 0; ; Tries++) {
        Status = TellFileSystem(Volume, IRP_MN_QUERY_REMOVE_DEVICE);
        if (NT_SUCCESS(Status) || Tries == 60) return Status;
        KeDelayExecutionThread(KernelMode, FALSE, &Wait);
    }
}

/* attend la fin des entrees-sorties en cours : apres, plus rien n'utilise Source */
static VOID Drain(PVOLUME Volume)
{
    Volume->Dead = TRUE;
    if (Volume->Drained) return;
    ExWaitForRundownProtectionRelease(&Volume->InUse);
    Volume->Drained = TRUE;
}

/*
 * Deux disques copies l'un sur l'autre ont les memes numeros de serie. L'identifiant d'un volume doit etre
 * unique, sinon le gestionnaire de montage les confond : le deuxieme recoit un numero de copie.
 */
static ULONG CopyNumber(const fatx_part *Part, ULONGLONG DiskSize)
{
    ULONG Copy = 0; PLIST_ENTRY s, v; BOOLEAN Used;
    do {
        Used = FALSE;
        for (s = Sources.Flink; s != &Sources; s = s->Flink) {
            PSOURCE Source = CONTAINING_RECORD(s, SOURCE, Link);
            for (v = Source->Volumes.Flink; v != &Source->Volumes; v = v->Flink) {
                PVOLUME Volume = CONTAINING_RECORD(v, VOLUME, Link);
                if (Volume->Id.Serial == Part->serial && Volume->Id.Offset == Part->off && Volume->Id.Length == Part->len && Volume->Id.DiskSize == DiskSize && Volume->Id.Copy == Copy) Used = TRUE;
            }
        }
        if (Used) Copy++;
    } while (Used);
    return Copy;
}

static VOID CreateVolume(PSOURCE Source, const fatx_part *Part)
{
    PDEVICE_OBJECT Device; PVOLUME Volume; NTSTATUS Status; UNICODE_STRING Name; WCHAR Buffer[40]; ULONG Tries;
    for (Tries = 0; ; Tries++) {
        ULONG Index = ++NextIndex, n = 0, d; static const WCHAR Prefix[] = L"\\Device\\FatxVolume";
        for (; Prefix[n]; n++) Buffer[n] = Prefix[n];
        for (d = 1; Index / d >= 10; d *= 10) ;
        for (; d; d /= 10) Buffer[n++] = (WCHAR)(L'0' + Index / d % 10);
        Buffer[n] = 0;
        RtlInitUnicodeString(&Name, Buffer);
        Status = IoCreateDevice(Driver, sizeof(VOLUME), &Name, FILE_DEVICE_DISK, FILE_DEVICE_SECURE_OPEN | Source->Characteristics, FALSE, &Device);
        if (Status != STATUS_OBJECT_NAME_COLLISION || Tries > 1000) break;
    }
    if (!NT_SUCCESS(Status)) { FatxLog("creation de volume refusee : %08x", Status); return; }
    Volume = Device->DeviceExtension;
    RtlZeroMemory(Volume, sizeof(*Volume));
    FatxStepLater("etape : peripherique cree");
    Volume->Self = Device; Volume->Source = Source; Volume->Index = NextIndex;
    Volume->Offset = Part->off; Volume->Length = Part->len; Volume->SectorSize = Source->SectorSize;
    Volume->Fixed = Source->Device != NULL && Part->fixed;
    RtlCopyMemory(Volume->NameBuffer, Buffer, sizeof(Buffer));
    RtlInitUnicodeString(&Volume->Name, Volume->NameBuffer);
    RtlCopyMemory(Volume->Id.Magic, "FATXVOL", 8);
    Volume->Id.Copy = CopyNumber(Part, Source->Size);
    Volume->Id.Serial = Part->serial; Volume->Id.Offset = Part->off; Volume->Id.Length = Part->len; Volume->Id.DiskSize = Source->Size;
    ExInitializeRundownProtection(&Volume->InUse);
    Device->Flags |= DO_DIRECT_IO;
    Device->AlignmentRequirement = Source->Alignment;
    Device->SectorSize = (USHORT)Source->SectorSize;
    Device->StackSize = Source->Device ? Source->Device->StackSize + 1 : 1;
    InsertTailList(&Source->Volumes, &Volume->Link);
    Device->Flags &= ~DO_DEVICE_INITIALIZING;
    FatxLog("volume %u : partition %s, position %I64x, taille %I64x", Volume->Index, Part->name, Part->off, Part->len);
    FatxLogWait();
    Announce(Volume, TRUE);
    FatxStep("etape : volume annonce");
}

static VOID DeleteVolume(PVOLUME Volume, BOOLEAN Surprise)
{
    FatxLog("volume %u : %s", Volume->Index, Surprise ? "disque arrache" : "retrait");
    FatxLogWait();
    Volume->Dead = TRUE;
    TellFileSystem(Volume, Surprise ? IRP_MN_SURPRISE_REMOVAL : IRP_MN_REMOVE_DEVICE);
    FatxStep("etape : systeme de fichiers prevenu");
    Announce(Volume, FALSE);
    FatxStep("etape : gestionnaire de montage prevenu");
    Drain(Volume);
    FatxStep("etape : plus d'entree-sortie");
    if (Volume->Self->Vpb != NULL && (Volume->Self->Vpb->Flags & VPB_MOUNTED)) FatxLog("volume %u : encore monte, fermetures attendues", Volume->Index);
    RemoveEntryList(&Volume->Link);
    Volume->Source = NULL;
    FatxLog("volume %u supprime", Volume->Index);
    IoDeleteDevice(Volume->Self);
    FatxStep("etape : volume rendu a Windows");
}

/* ---------- sources ---------- */

static VOID FreeSource(PSOURCE Source)
{
    if (Source->Thread != NULL) {
        Source->Stop = TRUE;
        KeReleaseSemaphore(&Source->Work, IO_NO_INCREMENT, 1, FALSE);
        KeWaitForSingleObject(Source->Thread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(Source->Thread);
        FatxStep("etape : thread de l'image fini");
    }
    if (Source->Handle != NULL) ZwClose(Source->Handle);
    if (Source->File != NULL) ObDereferenceObject(Source->File);
    if (Source->Name.Buffer != NULL) ExFreePoolWithTag(Source->Name.Buffer, TAG);
    ExFreePoolWithTag(Source, TAG);
}

static PSOURCE NewSource(PCUNICODE_STRING Name)
{
    PSOURCE Source = ExAllocatePoolWithTag(NonPagedPoolNx, sizeof(*Source), TAG);
    if (Source == NULL) return NULL;
    RtlZeroMemory(Source, sizeof(*Source));
    InitializeListHead(&Source->Volumes); InitializeListHead(&Source->Queue);
    KeInitializeEvent(&Source->Registered, NotificationEvent, FALSE);
    KeInitializeSemaphore(&Source->Work, 0, MAXLONG); KeInitializeSpinLock(&Source->QueueLock);
    Source->Name.Buffer = ExAllocatePoolWithTag(NonPagedPoolNx, Name->Length, TAG);
    if (Source->Name.Buffer == NULL) { ExFreePoolWithTag(Source, TAG); return NULL; }
    RtlCopyMemory(Source->Name.Buffer, Name->Buffer, Name->Length);
    Source->Name.Length = Source->Name.MaximumLength = Name->Length;
    return Source;
}

static PSOURCE FindSource(PCUNICODE_STRING Name)
{
    PLIST_ENTRY e;
    for (e = Sources.Flink; e != &Sources; e = e->Flink) {
        PSOURCE s = CONTAINING_RECORD(e, SOURCE, Link);
        if (RtlEqualUnicodeString(&s->Name, Name, TRUE)) return s;
    }
    return NULL;
}

/*
 * Vrai si Windows gere deja cette zone du disque : une partition commence exactement ici (Windows cree
 * alors lui-meme le volume), ou une vraie partition la recouvre (la signature n'est qu'un reste, ou le
 * contenu d'un fichier). Une partition unique qui commence a 0 est un disque sans table : on l'ignore.
 */
static BOOLEAN Covered(PDRIVE_LAYOUT_INFORMATION_EX Layout, const fatx_part *Part)
{
    ULONG i;
    if (Layout == NULL) return FALSE;
    for (i = 0; i < Layout->PartitionCount; i++) {
        PPARTITION_INFORMATION_EX p = &Layout->PartitionEntry[i];
        ULONGLONG a = p->StartingOffset.QuadPart, l = p->PartitionLength.QuadPart;
        if (l == 0 || (Layout->PartitionStyle == PARTITION_STYLE_MBR && p->Mbr.PartitionType == PARTITION_ENTRY_UNUSED && a != 0)) continue;
        if (a == Part->off) return TRUE;
        if (a != 0 && a < Part->off + Part->len && Part->off < a + l) return TRUE;
    }
    return FALSE;
}

static PDRIVE_LAYOUT_INFORMATION_EX ReadLayout(PSOURCE Source)
{
    ULONG Size; NTSTATUS Status; PDRIVE_LAYOUT_INFORMATION_EX Layout;
    for (Size = 8192; Size <= 131072; Size *= 4) {
        Layout = ExAllocatePoolWithTag(NonPagedPoolNx, Size, TAG);
        if (Layout == NULL) return NULL;
        Status = SendIoctl(Source->Device, Source->File, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, NULL, 0, Layout, Size);
        if (NT_SUCCESS(Status) && Layout->PartitionStyle <= PARTITION_STYLE_GPT) return Layout;
        ExFreePoolWithTag(Layout, TAG);
        if (Status != STATUS_BUFFER_TOO_SMALL && Status != STATUS_BUFFER_OVERFLOW) return NULL;
    }
    return NULL;
}

/* cree les volumes qui n'existent pas encore ; rend le nombre de volumes de la source */
static ULONG FindVolumes(PSOURCE Source)
{
    PUCHAR Scratch = ExAllocatePoolWithTag(NonPagedPoolNx, FATX_PART_SCRATCH, TAG);
    fatx_part *Parts = ExAllocatePoolWithTag(NonPagedPoolNx, FATX_PART_MAX * sizeof(fatx_part), TAG);
    PDRIVE_LAYOUT_INFORMATION_EX Layout = NULL; int n = 0, i; ULONG Count = 0; PLIST_ENTRY e;
    if (Scratch != NULL && Parts != NULL) n = fatx_part_find(ReadSource, Source, Source->Size, Source->SectorSize, Scratch, Parts, FATX_PART_MAX);
    if (n > 0 && Source->Device != NULL) Layout = ReadLayout(Source);
    for (i = 0; i < n; i++) {
        if (Covered(Layout, &Parts[i])) continue;
        for (e = Source->Volumes.Flink; e != &Source->Volumes; e = e->Flink) {
            PVOLUME v = CONTAINING_RECORD(e, VOLUME, Link);
            if (v->Offset < Parts[i].off + Parts[i].len && Parts[i].off < v->Offset + v->Length) break;
        }
        if (e == &Source->Volumes) CreateVolume(Source, &Parts[i]);
    }
    for (e = Source->Volumes.Flink; e != &Source->Volumes; e = e->Flink) Count++;
    if (Layout != NULL) ExFreePoolWithTag(Layout, TAG);
    if (Parts != NULL) ExFreePoolWithTag(Parts, TAG);
    if (Scratch != NULL) ExFreePoolWithTag(Scratch, TAG);
    return Count;
}

/*
 * Le disque a ete mis hors connexion ou en ligne, ou sa table de partitions a change. Comme Windows pour ses
 * volumes : hors connexion, plus de volume ; et un volume disparait si Windows a cree une partition a sa place.
 * Rend FALSE si le disque n'a pas a etre suivi. Appele avec Lock.
 */
static BOOLEAN Recheck(PSOURCE Source)
{
    GET_DISK_ATTRIBUTES Attributes; PDRIVE_LAYOUT_INFORMATION_EX Layout = NULL; PLIST_ENTRY e, Next; BOOLEAN Before = Source->Offline;
    RtlZeroMemory(&Attributes, sizeof(Attributes));
    Source->Offline = NT_SUCCESS(SendIoctl(Source->Device, Source->File, IOCTL_DISK_GET_DISK_ATTRIBUTES, NULL, 0, &Attributes, sizeof(Attributes))) &&
                      (Attributes.Attributes & DISK_ATTRIBUTE_OFFLINE) != 0;
    if (Source->Offline != Before) FatxLog("disque %d : %s", Source->DiskNumber, Source->Offline ? "hors connexion" : "en ligne");
    if (!Source->Offline && !IsListEmpty(&Source->Volumes)) Layout = ReadLayout(Source);
    for (e = Source->Volumes.Flink; e != &Source->Volumes; e = Next) {
        PVOLUME Volume = CONTAINING_RECORD(e, VOLUME, Link); fatx_part Part;
        Next = e->Flink;
        RtlZeroMemory(&Part, sizeof(Part)); Part.off = Volume->Offset; Part.len = Volume->Length;
        if (!Source->Offline && !Covered(Layout, &Part)) continue;
        /* cache ecrit si aucun fichier n'est ouvert ; sinon, fin immediate, comme un retrait */
        DeleteVolume(Volume, !NT_SUCCESS(TellFileSystem(Volume, IRP_MN_QUERY_REMOVE_DEVICE)));
    }
    if (Layout != NULL) ExFreePoolWithTag(Layout, TAG);
    return Source->Offline || FindVolumes(Source) != 0;
}

/* le systeme de fichiers doit regarder si c'est toujours son volume, avant toute autre ecriture */
static VOID AskVerify(PDEVICE_OBJECT Device)
{
    KIRQL Irql;
    IoAcquireVpbSpinLock(&Irql);
    if (Device->Vpb != NULL && (Device->Vpb->Flags & VPB_MOUNTED)) Device->Flags |= DO_VERIFY_VOLUME;
    IoReleaseVpbSpinLock(Irql);
}

static NTSTATUS CountMedia(PSOURCE Source, PULONG Changes)
{
    *Changes = 0;
    return SendIoctl(Source->Device, Source->File, IOCTL_STORAGE_CHECK_VERIFY, NULL, 0, Changes, sizeof(*Changes));
}

/*
 * Lecteur a support amovible : une carte a ete retiree ou inseree. Un volume absent du nouveau support disparait.
 * S'il y est encore, avec le meme numero de serie, c'est au systeme de fichiers de voir si c'est une copie. Carte
 * seulement retiree : le volume reste, avec ce qu'il n'a pas pu ecrire, jusqu'a la carte suivante. Appele avec Lock.
 */
static VOID MediaChange(PSOURCE Source)
{
    PUCHAR Scratch; fatx_part *Parts; PLIST_ENTRY e, Next; ULONG Changes; NTSTATUS Status; DISK_GEOMETRY Geometry; GET_LENGTH_INFORMATION Length; int n = 0, i;
    if (!(Source->Characteristics & FILE_REMOVABLE_MEDIA)) return;
    Status = CountMedia(Source, &Changes);
    if (NT_SUCCESS(Status) && Changes == Source->Changes) return;
    for (e = Source->Volumes.Flink; e != &Source->Volumes; e = e->Flink) AskVerify(CONTAINING_RECORD(e, VOLUME, Link)->Self);
    if (!NT_SUCCESS(Status)) { FatxLog("disque %d : support retire, %08x", Source->DiskNumber, Status); return; }
    if (!NT_SUCCESS(SendIoctl(Source->Device, Source->File, IOCTL_DISK_GET_DRIVE_GEOMETRY, NULL, 0, &Geometry, sizeof(Geometry))) ||
        !NT_SUCCESS(SendIoctl(Source->Device, Source->File, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &Length, sizeof(Length)))) return;
    Source->Changes = Changes;
    FatxLog("disque %d : support remplace, %I64u octets", Source->DiskNumber, Length.Length.QuadPart);
    Scratch = ExAllocatePoolWithTag(NonPagedPoolNx, FATX_PART_SCRATCH, TAG);
    Parts = ExAllocatePoolWithTag(NonPagedPoolNx, FATX_PART_MAX * sizeof(fatx_part), TAG);
    if (Scratch != NULL && Parts != NULL && (ULONGLONG)Length.Length.QuadPart == Source->Size && Geometry.BytesPerSector == Source->SectorSize)
        n = fatx_part_find(ReadSource, Source, Source->Size, Source->SectorSize, Scratch, Parts, FATX_PART_MAX);
    for (e = Source->Volumes.Flink; e != &Source->Volumes; e = Next) {
        PVOLUME Volume = CONTAINING_RECORD(e, VOLUME, Link);
        Next = e->Flink;
        for (i = 0; i < n; i++) if (Parts[i].off == Volume->Offset && Parts[i].len == Volume->Length && Parts[i].serial == Volume->Id.Serial) break;
        if (i >= n) DeleteVolume(Volume, TRUE);
    }
    if (Parts != NULL) ExFreePoolWithTag(Parts, TAG);
    if (Scratch != NULL) ExFreePoolWithTag(Scratch, TAG);
    if (Geometry.BytesPerSector != 512 && Geometry.BytesPerSector != 4096) return;
    Source->SectorSize = Geometry.BytesPerSector; Source->Size = Length.Length.QuadPart;
    Recheck(Source);
}

/* appele avec Lock */
static VOID RemoveSource(PSOURCE Source, BOOLEAN Surprise)
{
    while (!IsListEmpty(&Source->Volumes)) DeleteVolume(CONTAINING_RECORD(Source->Volumes.Flink, VOLUME, Link), Surprise);
    RemoveEntryList(&Source->Link);
}

/* ---------- disques ---------- */

static VOID NTAPI RemoveDiskWorker(PVOID Context)
{
    PJOB Job = Context; PSOURCE Source = Job->Source;
    ExFreePoolWithTag(Job, TAG);
    /* interdit dans la routine de notification elle-meme : elle attendrait sa propre fin */
    KeWaitForSingleObject(&Source->Registered, Executive, KernelMode, FALSE, NULL);
    IoUnregisterPlugPlayNotificationEx(Source->Notification);
    Acquire(); RemoveSource(Source, !Source->Left); Release();
    FreeSource(Source);
}

static VOID QueueDisk(PCUNICODE_STRING Name);
static VOID QueueName(PCUNICODE_STRING Name, PWORKER_THREAD_ROUTINE Routine);
static VOID NTAPI MediaWorker(PVOID Context);

static NTSTATUS OpenDisk(PSOURCE Source)
{
    NTSTATUS Status = IoGetDeviceObjectPointer(&Source->Name, FILE_READ_ATTRIBUTES, &Source->File, &Source->Device);
    if (!NT_SUCCESS(Status)) { Source->File = NULL; Source->Device = NULL; }
    return Status;
}

static NTSTATUS NTAPI DiskChange(PVOID Structure, PVOID Context)
{
    PTARGET_DEVICE_REMOVAL_NOTIFICATION Note = Structure; PSOURCE Source = Context; PLIST_ENTRY e; NTSTATUS Status = STATUS_SUCCESS;
    if (IsEqualGUID(&Note->Event, &GUID_TARGET_DEVICE_QUERY_REMOVE)) {
        Acquire();
        for (e = Source->Volumes.Flink; e != &Source->Volumes; e = e->Flink) {
            Status = AskFileSystem(CONTAINING_RECORD(e, VOLUME, Link));
            if (!NT_SUCCESS(Status)) break;
        }
        if (!NT_SUCCESS(Status)) {
            /* un fichier est ouvert : refuser le retrait, et rendre les volumes deja verrouilles */
            for (; e != &Source->Volumes; e = e->Blink) TellFileSystem(CONTAINING_RECORD(e, VOLUME, Link), IRP_MN_CANCEL_REMOVE_DEVICE);
            Release();
            return STATUS_UNSUCCESSFUL;
        }
        /* Windows attend que plus personne n'ait le disque ouvert */
        for (e = Source->Volumes.Flink; e != &Source->Volumes; e = e->Flink) {
            Drain(CONTAINING_RECORD(e, VOLUME, Link));
        }
        Source->Left = TRUE;
        ObDereferenceObject(Source->File); Source->File = NULL; Source->Device = NULL;
        Release();
    } else if (IsEqualGUID(&Note->Event, &GUID_TARGET_DEVICE_REMOVE_CANCELLED)) {
        Acquire();
        if (Source->File == NULL && NT_SUCCESS(OpenDisk(Source))) {
            for (e = Source->Volumes.Flink; e != &Source->Volumes; e = e->Flink) {
                PVOLUME v = CONTAINING_RECORD(e, VOLUME, Link);
                if (v->Drained) ExReInitializeRundownProtection(&v->InUse);
                v->Drained = FALSE; v->Dead = FALSE;
                TellFileSystem(v, IRP_MN_CANCEL_REMOVE_DEVICE);
            }
            Source->Left = FALSE;
        }
        Release();
    } else if (IsEqualGUID(&Note->Event, &GUID_TARGET_DEVICE_REMOVE_COMPLETE)) {
        PJOB Job;
        if (Source->Gone) return STATUS_SUCCESS;
        Source->Gone = TRUE;
        Job = ExAllocatePoolWithTag(NonPagedPoolNx, sizeof(*Job), TAG);
        if (Job == NULL) return STATUS_SUCCESS;         /* le volume reste, ses entrees-sorties echouent */
        Job->Source = Source;
        ExInitializeWorkItem(&Job->Item, RemoveDiskWorker, Job);
        ExQueueWorkItem(&Job->Item, DelayedWorkQueue);
    } else if (IsEqualGUID(&Note->Event, &GUID_IO_DISK_LAYOUT_CHANGE)) {
        QueueDisk(&Source->Name);
    } else if (IsEqualGUID(&Note->Event, &GUID_IO_MEDIA_REMOVAL) || IsEqualGUID(&Note->Event, &GUID_IO_MEDIA_ARRIVAL)) {
        /* aussi envoyes par FatxAlert sans que rien ne change : seul l'etat du lecteur compte */
        QueueName(&Source->Name, MediaWorker);
    } else FatxLog("disque %d : evenement %08x", Source->DiskNumber, Note->Event.Data1);
    return STATUS_SUCCESS;
}

static VOID AddDisk(PCUNICODE_STRING Name)
{
    PSOURCE Source; DISK_GEOMETRY Geometry; GET_LENGTH_INFORMATION Length; STORAGE_DEVICE_NUMBER Number; STORAGE_HOTPLUG_INFO Hotplug; NTSTATUS Status;
    Source = FindSource(Name);
    if (Source != NULL) { if (!Source->Gone && !Source->Left && Source->Device != NULL) Recheck(Source); return; }
    Source = NewSource(Name);
    if (Source == NULL) return;
    Status = OpenDisk(Source);
    if (NT_SUCCESS(Status)) Status = SendIoctl(Source->Device, Source->File, IOCTL_DISK_GET_DRIVE_GEOMETRY, NULL, 0, &Geometry, sizeof(Geometry));
    if (NT_SUCCESS(Status)) Status = SendIoctl(Source->Device, Source->File, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &Length, sizeof(Length));
    if (!NT_SUCCESS(Status) || (Geometry.BytesPerSector != 512 && Geometry.BytesPerSector != 4096)) { FreeSource(Source); return; }
    Source->SectorSize = Geometry.BytesPerSector; Source->Size = Length.Length.QuadPart; Source->Alignment = Source->Device->AlignmentRequirement;
    /* meme nature que le disque : Windows montre un disque interne comme fixe, une carte comme amovible */
    Source->MediaType = Geometry.MediaType;
    Source->Characteristics = Source->Device->Characteristics & (FILE_REMOVABLE_MEDIA | FILE_READ_ONLY_DEVICE);
    if (NT_SUCCESS(SendIoctl(Source->Device, Source->File, IOCTL_STORAGE_GET_HOTPLUG_INFO, NULL, 0, &Hotplug, sizeof(Hotplug))) && Hotplug.MediaRemovable) Source->Characteristics |= FILE_REMOVABLE_MEDIA;
    if ((Source->Characteristics & FILE_REMOVABLE_MEDIA) && !NT_SUCCESS(CountMedia(Source, &Source->Changes))) Source->Changes = 0;
    Source->DiskNumber = MAXULONG;
    if (NT_SUCCESS(SendIoctl(Source->Device, Source->File, IOCTL_STORAGE_GET_DEVICE_NUMBER, NULL, 0, &Number, sizeof(Number)))) Source->DiskNumber = Number.DeviceNumber;
    FatxLog("disque %d : %I64u octets, secteurs de %u octets, recherche des partitions", Source->DiskNumber, Source->Size, Source->SectorSize);
    FatxLogWait();
    InsertTailList(&Sources, &Source->Link);
    if (!Recheck(Source)) { RemoveEntryList(&Source->Link); FreeSource(Source); return; }      /* disque ordinaire */
    Source->Pending = TRUE;
}

/*
 * S'abonne au retrait des disques ajoutes par AddDisk. A appeler sans Lock : Windows peut faire attendre
 * l'abonnement pendant une notification, et DiskChange prend Lock.
 */
static VOID RegisterPending(VOID)
{
    PLIST_ENTRY e; PSOURCE Source; NTSTATUS Status;
    for (;;) {
        Source = NULL;
        Acquire();
        for (e = Sources.Flink; e != &Sources && Source == NULL; e = e->Flink) {
            PSOURCE s = CONTAINING_RECORD(e, SOURCE, Link);
            if (s->Pending) { s->Pending = FALSE; Source = s; }
        }
        Release();
        if (Source == NULL) return;
        Status = IoRegisterPlugPlayNotification(EventCategoryTargetDeviceChange, 0, Source->File, Driver, DiskChange, Source, &Source->Notification);
        if (NT_SUCCESS(Status)) { KeSetEvent(&Source->Registered, IO_NO_INCREMENT, FALSE); continue; }
        /* disque deja parti ; et sans notification, son retrait serait bloque : ne pas garder les volumes */
        FatxLog("notification de retrait refusee : %08x", Status);
        Acquire(); RemoveSource(Source, TRUE); Release();
        FreeSource(Source);
    }
}

static VOID NTAPI AddDiskWorker(PVOID Context)
{
    PJOB Job = Context;
    Acquire(); AddDisk(&Job->Name); Release();
    RegisterPending();
    ExFreePoolWithTag(Job, TAG);
}

static VOID NTAPI MediaWorker(PVOID Context)
{
    PJOB Job = Context; PSOURCE Source;
    Acquire();
    Source = FindSource(&Job->Name);
    if (Source != NULL && !Source->Gone && !Source->Left && Source->Device != NULL) MediaChange(Source);
    Release();
    ExFreePoolWithTag(Job, TAG);
}

static VOID QueueName(PCUNICODE_STRING Name, PWORKER_THREAD_ROUTINE Routine)
{
    PJOB Job = ExAllocatePoolWithTag(NonPagedPoolNx, sizeof(*Job) + Name->Length, TAG);
    if (Job == NULL) return;
    Job->Name.Buffer = (PWCH)(Job + 1); Job->Name.Length = Job->Name.MaximumLength = Name->Length;
    RtlCopyMemory(Job->Name.Buffer, Name->Buffer, Name->Length);
    ExInitializeWorkItem(&Job->Item, Routine, Job);
    ExQueueWorkItem(&Job->Item, DelayedWorkQueue);
}

static VOID QueueDisk(PCUNICODE_STRING Name) { QueueName(Name, AddDiskWorker); }

static NTSTATUS NTAPI DiskArrival(PVOID Structure, PVOID Context)
{
    PDEVICE_INTERFACE_CHANGE_NOTIFICATION Note = Structure;
    UNREFERENCED_PARAMETER(Context);
    if (IsEqualGUID(&Note->Event, &GUID_DEVICE_INTERFACE_ARRIVAL)) QueueDisk(Note->SymbolicLinkName);
    return STATUS_SUCCESS;
}

static NTSTATUS Rescan(VOID)
{
    PWSTR List, p; UNICODE_STRING Name; PLIST_ENTRY e;
    NTSTATUS Status = IoGetDeviceInterfaces(&GUID_DEVINTERFACE_DISK, NULL, 0, &List);
    if (NT_SUCCESS(Status)) {
        for (p = List; *p; p += Name.Length / sizeof(WCHAR) + 1) { RtlInitUnicodeString(&Name, p); AddDisk(&Name); }
        ExFreePool(List);
    }
    for (e = Sources.Flink; e != &Sources; e = e->Flink) {
        PSOURCE s = CONTAINING_RECORD(e, SOURCE, Link);
        if (s->Handle != NULL) FindVolumes(s);
    }
    return Status;
}

/* ---------- fichiers image ---------- */

static VOID NTAPI ImageThread(PVOID Context)
{
    PSOURCE Source = Context; PLIST_ENTRY e;
    for (;;) {
        KeWaitForSingleObject(&Source->Work, Executive, KernelMode, FALSE, NULL);
        e = ExInterlockedRemoveHeadList(&Source->Queue, &Source->QueueLock);
        if (e != NULL) {
            PIRP Irp = CONTAINING_RECORD(e, IRP, Tail.Overlay.ListEntry);
            PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(Irp);
            PVOLUME Volume = s->DeviceObject->DeviceExtension; IO_STATUS_BLOCK Iosb; LARGE_INTEGER Where; PVOID Buffer; NTSTATUS Status;
            Iosb.Information = 0;
            if (s->MajorFunction == IRP_MJ_FLUSH_BUFFERS) {
                Status = ZwFlushBuffersFile(Source->Handle, &Iosb); Iosb.Information = 0;
            } else {
                Where.QuadPart = Volume->Offset + s->Parameters.Read.ByteOffset.QuadPart;
                Buffer = MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority | MdlMappingNoExecute);
                if (Buffer == NULL) Status = STATUS_INSUFFICIENT_RESOURCES;
                else if (s->MajorFunction == IRP_MJ_READ) Status = ZwReadFile(Source->Handle, NULL, NULL, NULL, &Iosb, Buffer, s->Parameters.Read.Length, &Where, NULL);
                else Status = ZwWriteFile(Source->Handle, NULL, NULL, NULL, &Iosb, Buffer, s->Parameters.Write.Length, &Where, NULL);
            }
            Complete(Irp, Status, NT_SUCCESS(Status) ? Iosb.Information : 0);
            ExReleaseRundownProtection(&Volume->InUse);
        } else if (Source->Stop) break;
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static NTSTATUS AttachImage(PCUNICODE_STRING Name, PULONG Count)
{
    PSOURCE Source; OBJECT_ATTRIBUTES Oa; IO_STATUS_BLOCK Iosb; FILE_STANDARD_INFORMATION Info; NTSTATUS Status; HANDLE Thread;
    if (FindSource(Name) != NULL) return STATUS_OBJECT_NAME_COLLISION;
#ifdef FATX_PAS
    FatxStepAgain++;
#endif
    FatxStepLater("etape : attacher");
    Source = NewSource(Name);
    if (Source == NULL) return STATUS_INSUFFICIENT_RESOURCES;
    InitializeObjectAttributes(&Oa, &Source->Name, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    /* sans cache : FLUSH doit suffire a rendre les ecritures durables, et le cache ferait double emploi */
    Status = ZwCreateFile(&Source->Handle, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, &Oa, &Iosb, NULL, FILE_ATTRIBUTE_NORMAL, 0, FILE_OPEN,
                          FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_NO_INTERMEDIATE_BUFFERING, NULL, 0);
    if (!NT_SUCCESS(Status)) { Source->Handle = NULL; FreeSource(Source); return Status; }
    Status = ZwQueryInformationFile(Source->Handle, &Iosb, &Info, sizeof(Info), FileStandardInformation);
    Source->MediaType = FixedMedia; Source->SectorSize = 512; Source->Alignment = FILE_512_BYTE_ALIGNMENT; Source->DiskNumber = MAXULONG;
    if (NT_SUCCESS(Status)) Source->Size = Info.EndOfFile.QuadPart & ~511ull;
    if (NT_SUCCESS(Status)) Status = PsCreateSystemThread(&Thread, THREAD_ALL_ACCESS, NULL, NULL, NULL, ImageThread, Source);
    if (NT_SUCCESS(Status)) {
        ObReferenceObjectByHandle(Thread, THREAD_ALL_ACCESS, NULL, KernelMode, (PVOID *)&Source->Thread, NULL);
        ZwClose(Thread);
        InsertTailList(&Sources, &Source->Link);
        FatxStepLater("etape : image ouverte");
        *Count = FindVolumes(Source);
        if (*Count != 0) return STATUS_SUCCESS;
        RemoveEntryList(&Source->Link);
        Status = STATUS_UNRECOGNIZED_VOLUME;
    }
    FreeSource(Source);
    return Status;
}

static NTSTATUS DetachImage(PCUNICODE_STRING Name)
{
    PSOURCE Source = FindSource(Name); PLIST_ENTRY e; NTSTATUS Status;
    if (Source == NULL || Source->Handle == NULL) return STATUS_OBJECT_NAME_NOT_FOUND;
    for (e = Source->Volumes.Flink; e != &Source->Volumes; e = e->Flink) {
        Status = AskFileSystem(CONTAINING_RECORD(e, VOLUME, Link));
        if (!NT_SUCCESS(Status)) {
            for (; e != &Source->Volumes; e = e->Blink) TellFileSystem(CONTAINING_RECORD(e, VOLUME, Link), IRP_MN_CANCEL_REMOVE_DEVICE);
            return Status;
        }
    }
    FatxStep("etape : retrait accepte");
    RemoveSource(Source, FALSE);
    FreeSource(Source);
    FatxStep("etape : image detachee");
    return STATUS_SUCCESS;
}

/* ---------- dispatch ---------- */

static NTSTATUS NTAPI CreateClose(PDEVICE_OBJECT Device, PIRP Irp)
{
    PVOLUME Volume = Device->DeviceExtension;
    BOOLEAN Create = IoGetCurrentIrpStackLocation(Irp)->MajorFunction == IRP_MJ_CREATE;
    if (!Volume->Control) FatxStepLater("etape : volume %u, ouvrir ou fermer %u", Volume->Index, IoGetCurrentIrpStackLocation(Irp)->MajorFunction);
    return Complete(Irp, Create && Volume->Dead ? STATUS_NO_SUCH_DEVICE : STATUS_SUCCESS, Create ? FILE_OPENED : 0);
}

static NTSTATUS NTAPI Forwarded(PDEVICE_OBJECT Device, PIRP Irp, PVOID Context)
{
    PVOLUME Volume = Context;
    /* le disque parle du sien : c'est notre volume qui est a verifier */
    if (Irp->IoStatus.Status == STATUS_VERIFY_REQUIRED) { AskVerify(Device); if (Irp->Tail.Overlay.Thread != NULL) IoSetHardErrorOrVerifyDevice(Irp, Device); }
    if (Irp->PendingReturned) IoMarkIrpPending(Irp);
    ExReleaseRundownProtection(&Volume->InUse);
    return STATUS_CONTINUE_COMPLETION;
}

/* envoie au disque ; le verrou de retrait est tenu, Forwarded le rend */
static NTSTATUS Forward(PVOLUME Volume, PIRP Irp, ULONGLONG Shift)
{
    PIO_STACK_LOCATION Next; PSOURCE Source = Volume->Source;
    IoCopyCurrentIrpStackLocationToNext(Irp);
    Next = IoGetNextIrpStackLocation(Irp);
    Next->FileObject = Source->File;
    if (Shift != 0) Next->Parameters.Read.ByteOffset.QuadPart += Shift;
    IoSetCompletionRoutine(Irp, Forwarded, Volume, TRUE, TRUE, TRUE);
    return IoCallDriver(Source->Device, Irp);
}

static NTSTATUS Hold(PVOLUME Volume, PIRP Irp)
{
    if (Volume->Control) return STATUS_INVALID_DEVICE_REQUEST;
    if (!ExAcquireRundownProtection(&Volume->InUse)) return STATUS_NO_SUCH_DEVICE;
    if (!Volume->Dead) return STATUS_SUCCESS;
    ExReleaseRundownProtection(&Volume->InUse);
    return STATUS_NO_SUCH_DEVICE;
}

static NTSTATUS NTAPI ReadWriteFlush(PDEVICE_OBJECT Device, PIRP Irp)
{
    PVOLUME Volume = Device->DeviceExtension; PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(Irp); PSOURCE Source;
    BOOLEAN Flush = s->MajorFunction == IRP_MJ_FLUSH_BUFFERS; NTSTATUS Status = Hold(Volume, Irp);
    if (!NT_SUCCESS(Status)) return Complete(Irp, Status, 0);
    if (!Flush) {
        ULONGLONG o = s->Parameters.Read.ByteOffset.QuadPart; ULONG l = s->Parameters.Read.Length;
        if (o > Volume->Length || l > Volume->Length - o || (o | l) & (Volume->SectorSize - 1)) Status = STATUS_INVALID_PARAMETER;
        else if (l == 0) Status = STATUS_ALERTED;
        if (Status != STATUS_SUCCESS) {
            Status = Complete(Irp, Status == STATUS_ALERTED ? STATUS_SUCCESS : Status, 0);
            ExReleaseRundownProtection(&Volume->InUse);
            return Status;
        }
    }
    Source = Volume->Source;
    if (Source->Characteristics & FILE_REMOVABLE_MEDIA) {
        /* personne ne verifie le volume du disque lui-meme : sa demande vaut pour le notre, une fois */
        if (!(Source->Device->Flags & DO_VERIFY_VOLUME)) Volume->Told = FALSE;
        else if (!Volume->Told) { Volume->Told = TRUE; AskVerify(Device); }
        if (s->MajorFunction == IRP_MJ_WRITE && (Device->Flags & DO_VERIFY_VOLUME) && !(s->Flags & SL_OVERRIDE_VERIFY_VOLUME)) {
            if (Irp->Tail.Overlay.Thread != NULL) IoSetHardErrorOrVerifyDevice(Irp, Device);
            Status = Complete(Irp, STATUS_VERIFY_REQUIRED, 0);
            ExReleaseRundownProtection(&Volume->InUse);
            return Status;
        }
        if (Volume->Told) s->Flags |= SL_OVERRIDE_VERIFY_VOLUME;
    }
    if (Source->Device != NULL) return Forward(Volume, Irp, Flush ? 0 : Volume->Offset);
    IoMarkIrpPending(Irp);
    ExInterlockedInsertTailList(&Source->Queue, &Irp->Tail.Overlay.ListEntry, &Source->QueueLock);
    KeReleaseSemaphore(&Source->Work, IO_DISK_INCREMENT, 1, FALSE);
    return STATUS_PENDING;
}

static NTSTATUS Control(PIRP Irp, PIO_STACK_LOCATION s, PULONG_PTR Info)
{
    UNICODE_STRING Name; NTSTATUS Status; ULONG Code = s->Parameters.DeviceIoControl.IoControlCode, Count = 0, l = s->Parameters.DeviceIoControl.InputBufferLength;
    Name.Buffer = Irp->AssociatedIrp.SystemBuffer; Name.Length = Name.MaximumLength = (USHORT)l;
    if (Code != IOCTL_FATXVOL_RESCAN && (l == 0 || l > MAX_PATH_BYTES || l % sizeof(WCHAR))) return STATUS_INVALID_PARAMETER;
    if (Code == IOCTL_FATXVOL_ATTACH && s->Parameters.DeviceIoControl.OutputBufferLength < sizeof(ULONG)) return STATUS_BUFFER_TOO_SMALL;
    Acquire();
    switch (Code) {
    case IOCTL_FATXVOL_ATTACH:
        Status = AttachImage(&Name, &Count);
        if (NT_SUCCESS(Status)) { *(PULONG)Irp->AssociatedIrp.SystemBuffer = Count; *Info = sizeof(ULONG); }
        break;
    case IOCTL_FATXVOL_DETACH: Status = DetachImage(&Name); break;
    case IOCTL_FATXVOL_RESCAN: Status = Rescan(); break;
    default: Status = STATUS_INVALID_DEVICE_REQUEST;
    }
    Release();
    FatxLog("commande %08x : %08x", Code, Status);
    if (Code == IOCTL_FATXVOL_RESCAN) RegisterPending();
    return Status;
}

/* reponses qui decrivent le volume ; STATUS_MORE_PROCESSING_REQUIRED : a demander au disque */
static NTSTATUS VolumeControl(PVOLUME Volume, PIRP Irp, PIO_STACK_LOCATION s, PULONG_PTR Info)
{
    PVOID Out = Irp->AssociatedIrp.SystemBuffer; ULONG Size = s->Parameters.DeviceIoControl.OutputBufferLength; PSOURCE Source = Volume->Source;
#define NEED(T) if (Size < sizeof(T)) return STATUS_BUFFER_TOO_SMALL; RtlZeroMemory(Out, sizeof(T)); *Info = sizeof(T)
    switch (s->Parameters.DeviceIoControl.IoControlCode) {
    case IOCTL_DISK_GET_LENGTH_INFO: {
        PGET_LENGTH_INFORMATION o = Out; NEED(GET_LENGTH_INFORMATION); o->Length.QuadPart = Volume->Length; return STATUS_SUCCESS; }
    case IOCTL_DISK_GET_DRIVE_GEOMETRY:
    case IOCTL_DISK_GET_MEDIA_TYPES:
    case IOCTL_STORAGE_GET_MEDIA_TYPES: {
        PDISK_GEOMETRY o = Out; NEED(DISK_GEOMETRY); o->MediaType = Source->MediaType; o->BytesPerSector = Volume->SectorSize; o->SectorsPerTrack = 63; o->TracksPerCylinder = 255;
        o->Cylinders.QuadPart = Volume->Length / Volume->SectorSize / (63 * 255); return STATUS_SUCCESS; }
    case IOCTL_DISK_GET_PARTITION_INFO: {
        PPARTITION_INFORMATION o = Out; NEED(PARTITION_INFORMATION); o->StartingOffset.QuadPart = Volume->Offset; o->PartitionLength.QuadPart = Volume->Length;
        o->PartitionNumber = Volume->Index; o->PartitionType = PARTITION_IFS; o->RecognizedPartition = TRUE; return STATUS_SUCCESS; }
    case IOCTL_DISK_GET_PARTITION_INFO_EX: {
        PPARTITION_INFORMATION_EX o = Out; NEED(PARTITION_INFORMATION_EX); o->PartitionStyle = PARTITION_STYLE_MBR; o->StartingOffset.QuadPart = Volume->Offset; o->PartitionLength.QuadPart = Volume->Length;
        o->PartitionNumber = Volume->Index; o->Mbr.PartitionType = PARTITION_IFS; o->Mbr.RecognizedPartition = TRUE; return STATUS_SUCCESS; }
    case IOCTL_STORAGE_GET_DEVICE_NUMBER: {
        PSTORAGE_DEVICE_NUMBER o = Out; if (Source->DiskNumber == MAXULONG) return STATUS_INVALID_DEVICE_REQUEST;
        NEED(STORAGE_DEVICE_NUMBER); o->DeviceType = FILE_DEVICE_DISK; o->DeviceNumber = Source->DiskNumber; o->PartitionNumber = Volume->Index; return STATUS_SUCCESS; }
    case IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS: {
        PVOLUME_DISK_EXTENTS o = Out; if (Source->DiskNumber == MAXULONG) return STATUS_INVALID_DEVICE_REQUEST;
        NEED(VOLUME_DISK_EXTENTS); o->NumberOfDiskExtents = 1; o->Extents[0].DiskNumber = Source->DiskNumber; o->Extents[0].StartingOffset.QuadPart = Volume->Offset; o->Extents[0].ExtentLength.QuadPart = Volume->Length; return STATUS_SUCCESS; }
    case IOCTL_VOLUME_GET_GPT_ATTRIBUTES: { NEED(VOLUME_GET_GPT_ATTRIBUTES_INFORMATION); return STATUS_SUCCESS; }
    case IOCTL_VOLUME_ONLINE: case IOCTL_VOLUME_OFFLINE: case IOCTL_MOUNTDEV_LINK_CREATED: case IOCTL_MOUNTDEV_LINK_DELETED: return STATUS_SUCCESS;
    case IOCTL_MOUNTDEV_QUERY_DEVICE_NAME: {
        PMOUNTDEV_NAME o = Out; if (Size < sizeof(MOUNTDEV_NAME)) return STATUS_INVALID_PARAMETER;
        RtlZeroMemory(o, sizeof(*o)); o->NameLength = Volume->Name.Length; *Info = sizeof(MOUNTDEV_NAME);
        if (Size < FIELD_OFFSET(MOUNTDEV_NAME, Name) + (ULONG)Volume->Name.Length) return STATUS_BUFFER_OVERFLOW;
        RtlCopyMemory(o->Name, Volume->Name.Buffer, Volume->Name.Length); *Info = FIELD_OFFSET(MOUNTDEV_NAME, Name) + Volume->Name.Length; return STATUS_SUCCESS; }
    case IOCTL_MOUNTDEV_QUERY_UNIQUE_ID: {
        PMOUNTDEV_UNIQUE_ID o = Out; if (Size < sizeof(MOUNTDEV_UNIQUE_ID)) return STATUS_INVALID_PARAMETER;
        RtlZeroMemory(o, sizeof(*o)); o->UniqueIdLength = sizeof(Volume->Id); *Info = sizeof(MOUNTDEV_UNIQUE_ID);
        if (Size < FIELD_OFFSET(MOUNTDEV_UNIQUE_ID, UniqueId) + sizeof(Volume->Id)) return STATUS_BUFFER_OVERFLOW;
        RtlCopyMemory(o->UniqueId, &Volume->Id, sizeof(Volume->Id)); *Info = FIELD_OFFSET(MOUNTDEV_UNIQUE_ID, UniqueId) + sizeof(Volume->Id); return STATUS_SUCCESS; }
    /* sans rapport avec la position du volume : le disque sait repondre */
    case IOCTL_FATXVOL_FIXED: return Volume->Fixed ? STATUS_SUCCESS : STATUS_INVALID_DEVICE_REQUEST;
    case IOCTL_DISK_IS_WRITABLE: case IOCTL_DISK_CHECK_VERIFY: case IOCTL_STORAGE_CHECK_VERIFY: case IOCTL_STORAGE_CHECK_VERIFY2:
        if (Source->Device == NULL) return STATUS_SUCCESS;
        return STATUS_MORE_PROCESSING_REQUIRED;
    case IOCTL_STORAGE_QUERY_PROPERTY: case IOCTL_STORAGE_GET_HOTPLUG_INFO: case IOCTL_DISK_MEDIA_REMOVAL: case IOCTL_STORAGE_MEDIA_REMOVAL:
        if (Source->Device != NULL) return STATUS_MORE_PROCESSING_REQUIRED;
    case IOCTL_STORAGE_MANAGE_DATA_SET_ATTRIBUTES: {
        /* TRIM, seulement envoye par le systeme de fichiers : les positions deviennent relatives au disque */
        PDEVICE_MANAGE_DATA_SET_ATTRIBUTES a = Out; PDEVICE_DATA_SET_RANGE r; ULONG l = s->Parameters.DeviceIoControl.InputBufferLength, i, n;
        if (Source->Device == NULL || Irp->RequestorMode != KernelMode) return STATUS_INVALID_DEVICE_REQUEST;
        if (l < sizeof(*a) || a->Size < sizeof(*a) || a->Action != DeviceDsmAction_Trim || a->ParameterBlockLength != 0 || a->DataSetRangesOffset < sizeof(*a) ||
            a->DataSetRangesOffset % sizeof(ULONGLONG) || a->DataSetRangesOffset > l || a->DataSetRangesLength > l - a->DataSetRangesOffset) return STATUS_INVALID_PARAMETER;
        r = (PDEVICE_DATA_SET_RANGE)((PUCHAR)a + a->DataSetRangesOffset); n = a->DataSetRangesLength / sizeof(*r);
        if (n == 0) return STATUS_INVALID_PARAMETER;   /* sans plage, la demande peut porter sur tout le disque */
        for (i = 0; i < n; i++) if (r[i].StartingOffset < 0 || (ULONGLONG)r[i].StartingOffset > Volume->Length || r[i].LengthInBytes > Volume->Length - r[i].StartingOffset ||
                                    r[i].LengthInBytes == 0 || (r[i].StartingOffset | r[i].LengthInBytes) & (Volume->SectorSize - 1)) return STATUS_INVALID_PARAMETER;
        for (i = 0; i < n; i++) r[i].StartingOffset += Volume->Offset;
        return STATUS_MORE_PROCESSING_REQUIRED; }
    }
    /* tout le reste est refuse, en particulier SCSI : ses positions sont relatives au disque */
    return STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS NTAPI DeviceControl(PDEVICE_OBJECT Device, PIRP Irp)
{
    PVOLUME Volume = Device->DeviceExtension; PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(Irp); ULONG_PTR Info = 0; NTSTATUS Status;
    if (Volume->Control) { Status = Control(Irp, s, &Info); return Complete(Irp, Status, Info); }
    Status = Hold(Volume, Irp);
    if (!NT_SUCCESS(Status)) return Complete(Irp, Status, 0);
    FatxStepLater("etape : volume %u, controle %08x", Volume->Index, s->Parameters.DeviceIoControl.IoControlCode);
    Status = VolumeControl(Volume, Irp, s, &Info);
    if (Status == STATUS_MORE_PROCESSING_REQUIRED) return Forward(Volume, Irp, 0);
    Status = Complete(Irp, Status, Info);
    ExReleaseRundownProtection(&Volume->InUse);
    return Status;
}

/*
 * Fin du trajet des demandes de TellFileSystem. Et reponse a « quel peripherique Windows connait-il pour ce volume ? » :
 * celui du disque. Les programmes inscrits sur le volume recoivent ainsi ses evenements (demande de reparation,
 * demontage), et sont prevenus du retrait du disque. Un fichier image n'en a pas.
 */
static NTSTATUS NTAPI Pnp(PDEVICE_OBJECT Device, PIRP Irp)
{
    PVOLUME Volume = Device->DeviceExtension; NTSTATUS Status = Irp->IoStatus.Status;
    if (!Volume->Control) {
        PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(Irp);
        if (s->MinorFunction == IRP_MN_QUERY_DEVICE_RELATIONS && s->Parameters.QueryDeviceRelations.Type == TargetDeviceRelation && NT_SUCCESS(Hold(Volume, Irp))) {
            if (Volume->Source->Device != NULL) return Forward(Volume, Irp, 0);
            ExReleaseRundownProtection(&Volume->InUse);
        }
        switch (s->MinorFunction) {
        /* le cache est ecrit et le volume verrouille ; le demontage suit */
        case IRP_MN_QUERY_REMOVE_DEVICE: Volume->Dead = TRUE; Status = STATUS_SUCCESS; break;
        case IRP_MN_CANCEL_REMOVE_DEVICE: case IRP_MN_REMOVE_DEVICE: case IRP_MN_SURPRISE_REMOVAL: Status = STATUS_SUCCESS;
        }
    }
    return Complete(Irp, Status, Irp->IoStatus.Information);
}

static NTSTATUS NTAPI Unsupported(PDEVICE_OBJECT Device, PIRP Irp)
{
    UNREFERENCED_PARAMETER(Device);
    return Complete(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING Name, Link; NTSTATUS Status; ULONG i; PVOLUME Volume;
    UNREFERENCED_PARAMETER(RegistryPath);
    Driver = DriverObject;
    FatxLogStart();
    FatxLog("chargement du driver de volumes, compile le " __DATE__ " " __TIME__);
    FatxLogWait();
    InitializeListHead(&Sources);
    KeInitializeEvent(&Lock, SynchronizationEvent, TRUE);
    for (i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++) DriverObject->MajorFunction[i] = Unsupported;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = DriverObject->MajorFunction[IRP_MJ_CLOSE] = DriverObject->MajorFunction[IRP_MJ_CLEANUP] = CreateClose;
    DriverObject->MajorFunction[IRP_MJ_READ] = DriverObject->MajorFunction[IRP_MJ_WRITE] = DriverObject->MajorFunction[IRP_MJ_FLUSH_BUFFERS] = ReadWriteFlush;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = DeviceControl;
    DriverObject->MajorFunction[IRP_MJ_PNP] = Pnp;
    /* pas de DriverUnload : un volume peut rester monte */

    RtlInitUnicodeString(&Name, L"\\Device\\FatxVol");
    RtlInitUnicodeString(&Link, L"\\DosDevices\\FatxVol");
    Status = IoCreateDeviceSecure(DriverObject, sizeof(VOLUME), &Name, FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN, FALSE, &SDDL_DEVOBJ_SYS_ALL_ADM_ALL, &FATXVOL_CLASS, &ControlDevice);
    if (!NT_SUCCESS(Status)) { FatxLogStop(); return Status; }
    Volume = ControlDevice->DeviceExtension; RtlZeroMemory(Volume, sizeof(*Volume)); Volume->Control = TRUE; Volume->Self = ControlDevice;
    Status = IoCreateSymbolicLink(&Link, &Name);
    if (NT_SUCCESS(Status)) {
        ControlDevice->Flags &= ~DO_DEVICE_INITIALIZING;
        Status = IoRegisterPlugPlayNotification(EventCategoryDeviceInterfaceChange, PNPNOTIFY_DEVICE_INTERFACE_INCLUDE_EXISTING_INTERFACES,
                                                (PVOID)&GUID_DEVINTERFACE_DISK, DriverObject, DiskArrival, NULL, &DiskNotification);
        if (!NT_SUCCESS(Status)) IoDeleteSymbolicLink(&Link);
    }
    if (!NT_SUCCESS(Status)) { FatxLog("chargement refuse : %08x", Status); IoDeleteDevice(ControlDevice); FatxLogStop(); }
    return Status;
}
