/*++

Copyright (c) 2026 FATX for Windows contributors
SPDX-License-Identifier: MIT

This file is not part of the fastfat sample: see LICENSE at the root.

Module Name:

    FatxSup.c

Abstract:

    This module implements the FATX specific support routines: volume header,
    volume size, names, and the event that asks for a repair.

--*/

#include "fatprocs.h"
#include <ntddvol.h>

//
//  The debug trace level
//

#define Dbg                              (DEBUG_TRACE_VERFYSUP)

typedef struct _FATX_READER {

    PDEVICE_OBJECT Device;
    ULONGLONG Start;

} FATX_READER;

static
BOOLEAN
FatxHasBitLockerFilter (
    IN PDEVICE_OBJECT DeviceObject
    );

_Function_class_(IO_WORKITEM_ROUTINE)
static
VOID
FatxAlertWorker (
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_opt_ PVOID Context
    );

static
BOOLEAN
FatxWriteEvent (
    IN NTSTATUS ErrorCode,
    IN NTSTATUS FinalStatus,
    IN PCWCH Name,
    IN USHORT Length
    );

static
BOOLEAN
FatxOpenDisk (
    IN PDISK_EXTENT Extent,
    OUT PFILE_OBJECT *File,
    OUT FATX_READER *Disk
    );

#ifdef ALLOC_PRAGMA
#pragma alloc_text(PAGE, FatxInterpretHeader)
#pragma alloc_text(PAGE, FatxCheckSize)
#pragma alloc_text(PAGE, FatxQueryVolumeSize)
#pragma alloc_text(PAGE, FatxDirentNameToUnicode)
#pragma alloc_text(PAGE, FatxVerifyNewName)
#pragma alloc_text(PAGE, FatxNameToKeys)
#pragma alloc_text(PAGE, FatxNotifyOpen)
#pragma alloc_text(PAGE, FatxAlertWorker)
#pragma alloc_text(PAGE, FatxAlert)
#pragma alloc_text(PAGE, FatxWriteEvent)
#pragma alloc_text(PAGE, FatxReportLost)
#pragma alloc_text(PAGE, FatxHasBitLockerFilter)
#pragma alloc_text(PAGE, FatxOpenDisk)
#pragma alloc_text(PAGE, FatxCoversBitLocker)
#pragma alloc_text(PAGE, FatxShortenRoot)
#endif


BOOLEAN
FatxInterpretHeader (
    IN PFATX_HEADER Header,
    IN ULONGLONG VolumeSize,
    IN ULONG BytesPerSector,
    IN fatx_geom *Layout OPTIONAL,
    OUT PBIOS_PARAMETER_BLOCK Bpb,
    OUT PFATX_VOLUME Fatx,
    OUT PULONG NumberOfClusters
    )

/*++

Routine Description:

    This routine decides if a volume is FATX and builds the equivalent FAT32
    BPB.  The size of the table is not in the header: it is computed from the
    size of the volume, in the same way as the console.

Arguments:

    Header - Supplies the start of the volume.

    VolumeSize - Supplies the size of the volume in bytes.

    BytesPerSector - Supplies the sector size of the device.

    Layout - Supplies the layout of the volume if it is not the one that this
        size gives, see FatxCheckSize.

    Bpb - Receives the BPB.  Every byte is initialized, so that two BPBs can be
        compared with RtlEqualMemory.

    Fatx - Receives the FATX information.

    NumberOfClusters - Receives the number of clusters.

Return Value:

    BOOLEAN - TRUE if this is a FATX volume that we can mount.

--*/

{
    fatx_geom Geometry;
    ULONG SectorsPerCluster;
    ULONG RootCluster;
    BOOLEAN BigEndian;

    PAGED_CODE();

    RtlZeroMemory( Bpb, sizeof(BIOS_PARAMETER_BLOCK) );
    RtlZeroMemory( Fatx, sizeof(FATX_VOLUME) );
    *NumberOfClusters = 0;

    if (Header->Signature == FATX_SIGNATURE) {

        BigEndian = FALSE;

    } else if (Header->Signature == XTAF_SIGNATURE) {

        BigEndian = TRUE;

    } else {

        return FALSE;
    }

    SectorsPerCluster = Header->SectorsPerCluster;
    RootCluster = Header->RootDirFirstCluster;
    Fatx->SerialNumber = Header->SerialNumber;

    if (BigEndian) {

        SectorsPerCluster = RtlUlongByteSwap( SectorsPerCluster );
        RootCluster = RtlUlongByteSwap( RootCluster );
        Fatx->SerialNumber = RtlUlongByteSwap( Fatx->SerialNumber );
    }

    //
    //  The size of a disk is not always a multiple of its sector size when it
    //  comes from an image.  Ignore the partial sector.
    //

    if ((BytesPerSector != 512) && (BytesPerSector != 4096)) { return FALSE; }

    VolumeSize -= VolumeSize % BytesPerSector;

    if (fatx_geometry( VolumeSize, BytesPerSector, SectorsPerCluster, &Geometry ) != FATX_OK) {

        return FALSE;
    }

    if (Layout != NULL) { Geometry = *Layout; }

    //
    //  Volume offsets of the table and sector counts are 32 bits in this driver.
    //

    if ((VolumeSize / BytesPerSector > MAXULONG) ||
        (Geometry.clusters >= FAT_CLUSTER_RESERVED - 2) ||
        (Geometry.data_off > MAXLONG) ||
        (RootCluster == 0) ||
        (RootCluster > Geometry.clusters)) {

        return FALSE;
    }

    Bpb->BytesPerSector = (USHORT)BytesPerSector;
    Bpb->SectorsPerCluster = SectorsPerCluster;
    Bpb->ReservedSectors = (USHORT)(FATX_HEADER_SIZE / BytesPerSector);
    Bpb->Fats = 1;
    Bpb->Media = 0xf8;
    Bpb->LargeSectors = (ULONG)(VolumeSize / BytesPerSector);
    Bpb->LargeSectorsPerFat = (ULONG)(Geometry.fat_len / BytesPerSector);
    Bpb->RootDirFirstCluster = RootCluster + 1;

    Fatx->BigEndian = BigEndian;
    Fatx->EntrySize = Geometry.entry_size;

    *NumberOfClusters = Geometry.clusters;

    return TRUE;
}


NTSTATUS
FatxQueryVolumeSize (
    IN PIRP_CONTEXT IrpContext,
    IN PDEVICE_OBJECT TargetDeviceObject,
    OUT PULONGLONG VolumeSize
    )

/*++

Routine Description:

    This routine asks the device for the size of the volume.

--*/

{
    GET_LENGTH_INFORMATION Length = {0};
    NTSTATUS Status;

    PAGED_CODE();

    Status = FatPerformDevIoCtrl( IrpContext,
                                  IOCTL_DISK_GET_LENGTH_INFO,
                                  TargetDeviceObject,
                                  NULL,
                                  0,
                                  &Length,
                                  sizeof(GET_LENGTH_INFORMATION),
                                  FALSE,
                                  TRUE,
                                  NULL );

    *VolumeSize = NT_SUCCESS( Status ) ? (ULONGLONG)Length.Length.QuadPart : 0;

    return Status;
}


VOID
FatxDirentNameToUnicode (
    IN PDIRENT Dirent,
    IN OUT PUNICODE_STRING Name
    )

/*++

Routine Description:

    This routine gives the name stored in a valid dirent.  A byte becomes the
    Unicode character with the same value, whatever the code page of the system.

Arguments:

    Dirent - Supplies the dirent.  FatxIsDirentValid must be true.

    Name - Supplies a buffer for at least FATX_NAME_LENGTH characters and
        receives the name.

--*/

{
    ULONG i;
    ULONG Length = Dirent->NameLength;

    PAGED_CODE();

    //
    //  The dirent is in the cache.  Do not trust a second read of the length.
    //

    if (Length > FATX_NAME_LENGTH) { Length = FATX_NAME_LENGTH; }

    NT_ASSERT( Name->MaximumLength >= Length * sizeof(WCHAR) );

    for (i = 0; i < Length; i++) {

        Name->Buffer[i] = (WCHAR)Dirent->Name[i];
    }

    Name->Length = (USHORT)(Length * sizeof(WCHAR));
}


VOID
FatxVerifyNewName (
    IN PIRP_CONTEXT IrpContext,
    IN PUNICODE_STRING Name
    )

/*++

Routine Description:

    This routine raises STATUS_OBJECT_NAME_INVALID if a new file or directory
    cannot have this name on FATX.

--*/

{
    ULONG i;
    ULONG Length = Name->Length / sizeof(WCHAR);

    PAGED_CODE();

    if ((Length == 0) || (Length > FATX_NAME_LENGTH)) {

        FatRaiseStatus( IrpContext, STATUS_OBJECT_NAME_INVALID );
    }

    for (i = 0; i < Length; i++) {

        if ((Name->Buffer[i] < 0x20) || (Name->Buffer[i] > 0x7e) ||
            !FsRtlIsAnsiCharacterLegalHpfs( (UCHAR)Name->Buffer[i], FALSE )) {

            FatRaiseStatus( IrpContext, STATUS_OBJECT_NAME_INVALID );
        }
    }
}


VOID
FatxNameToKeys (
    IN PIRP_CONTEXT IrpContext,
    IN PUNICODE_STRING Name,
    IN OUT PUNICODE_STRING UpcasedName,
    IN OUT POEM_STRING OemName
    )

/*++

Routine Description:

    This routine builds the keys used to look for a name in the splay trees of
    a directory.  The names in a directory are compared without case.

Arguments:

    Name - Supplies one component of a path.

    UpcasedName - Receives the name in upper case: the key in RootUnicodeNode.

    OemName - Receives the same characters, one byte each, if they are all less
        than 0x80: the key in RootOemNode.  Otherwise its length is set to zero
        and the name can only be in RootUnicodeNode.

    The buffers are allocated from pool if they are not large enough, see
    FatEnsureStringBufferEnough.

--*/

{
    NTSTATUS Status;
    ULONG i;

    PAGED_CODE();

    OemName->Length = 0;

    FatEnsureStringBufferEnough( UpcasedName, Name->Length );
    FatEnsureStringBufferEnough( OemName, Name->Length / sizeof(WCHAR) );

    Status = RtlUpcaseUnicodeString( UpcasedName, Name, FALSE );

    if (!NT_SUCCESS( Status )) {

        FatNormalizeAndRaiseStatus( IrpContext, Status );
    }

    for (i = 0; i < UpcasedName->Length / sizeof(WCHAR); i++) {

        if (UpcasedName->Buffer[i] >= 0x80) { return; }

        OemName->Buffer[i] = (CHAR)UpcasedName->Buffer[i];
    }

    OemName->Length = UpcasedName->Length / sizeof(WCHAR);
}


VOID
FatxShortenRoot (
    IN PIRP_CONTEXT IrpContext,
    IN PDCB Dcb
    )

/*++

Routine Description:

    This routine is called during the mount, when the chain of the root
    directory is broken.  The root directory ends where its chain does.

    The volume can only be read: its table can say that clusters of the root
    directory are free.  For the same reason there is no journal and no TRIM.

--*/

{
    PVCB Vcb = Dcb->Vcb;
    ULONG BytesPerCluster = 1 << Vcb->AllocationSupport.LogOfBytesPerCluster;
    ULONG Cluster = Dcb->FirstClusterOfFile;
    ULONG Entry;
    VBO Vbo = 0;

    PAGED_CODE();

    Vcb->FatxDamaged = TRUE;

    FatxTrimClose( Vcb );
    FatxJournalDereference( Vcb->FatxJournal );
    Vcb->FatxJournal = NULL;

    FatRemoveMcbEntry( Vcb, &Dcb->Mcb, 0, 0xFFFFFFFF );

    do {

        FAT_ENUMERATION_CONTEXT Context = { 0 };

        FatAddMcbEntry( Vcb, &Dcb->Mcb, Vbo, FatGetLboFromIndex( Vcb, Cluster ), BytesPerCluster );
        Vbo += BytesPerCluster;

        try {

            FatLookupFatEntry( IrpContext, Vcb, Cluster, &Entry, &Context );

        } finally {

            FatUnpinBcb( IrpContext, Context.Bcb );
        }

        Cluster = Entry;

    } while ((FatInterpretClusterType( Vcb, Cluster ) == FatClusterNext) && (Vbo < FATX_MAX_DIRENTS * sizeof(DIRENT)));

    Dcb->Header.AllocationSize.QuadPart = Vbo;

    FatxLog( "volume %p : dossier racine coupe apres %u octets, lecture seule", Vcb, Vbo );
}


//
//  Internal support routine: fatx_reader on a device, from Start.
//

static
int
FatxReadRaw (
    void *Context,
    uint64_t Offset,
    void *Buffer,
    uint32_t Length
    )
{
    FATX_READER *Reader = Context;
    PIRP Irp;
    KEVENT Event;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    LARGE_INTEGER Byte;

    Byte.QuadPart = Reader->Start + Offset;
    KeInitializeEvent( &Event, NotificationEvent, FALSE );

    Irp = IoBuildSynchronousFsdRequest( IRP_MJ_READ, Reader->Device, Buffer, Length, &Byte, &Event, &Iosb );

    if (Irp == NULL) { return -1; }

    SetFlag( IoGetNextIrpStackLocation( Irp )->Flags, SL_OVERRIDE_VERIFY_VOLUME );

    Status = IoCallDriver( Reader->Device, Irp );

    if (Status == STATUS_PENDING) {

        (VOID)KeWaitForSingleObject( &Event, Executive, KernelMode, FALSE, NULL );
        Status = Iosb.Status;
    }

    return NT_SUCCESS( Status ) ? 0 : -1;
}


BOOLEAN
FatxCheckSize (
    IN PVCB Vcb,
    IN ULONGLONG VolumeSize,
    IN ULONG BytesPerSector
    )

/*++

Routine Description:

    This routine is called during the mount, before anything can be written.
    The place of the root directory depends on the size of the partition.  A
    tool that changes this size, and doesn't know FATX, leaves the volume as it
    was: we would look for the root directory in the wrong place, and take the
    clusters of files for free ones.

    Our journal proves that nothing has moved.  Without it, which is the case
    the first time that this driver mounts the volume, the table is read.

Return Value:

    BOOLEAN - TRUE if the size has changed.  Vcb->FatxMoved and Vcb->FatxLayout
        are then set, and nothing must be written.

--*/

{
    FATX_READER Volume;
    PUCHAR Buffer;

    PAGED_CODE();

    Vcb->FatxMoved = 0;

    if (FatxJournalProves( Vcb, VolumeSize, BytesPerSector )) { return FALSE; }

    Buffer = ExAllocatePoolWithTag( NonPagedPoolNxCacheAligned, FATX_MOVED_BUF, TAG_IO_BUFFER );

    if (Buffer == NULL) { ExRaiseStatus( STATUS_INSUFFICIENT_RESOURCES ); }

    Volume.Device = Vcb->TargetDeviceObject;
    Volume.Start = 0;

    if (!fatx_foreign( FatxReadRaw, &Volume, 0, VolumeSize, Buffer )) {

        Vcb->FatxMoved = (UCHAR)fatx_moved( FatxReadRaw, &Volume, VolumeSize, BytesPerSector, Buffer, &Vcb->FatxLayout );
    }

    ExFreePool( Buffer );

    if (Vcb->FatxMoved) {

        FatxLog( "volume %p : la partition n'a plus la taille du formatage (%s) ; lecture seule", Vcb,
                 (Vcb->FatxMoved == FATX_CUT) ? "des fichiers continuent apres sa fin" : "dossier racine retrouve" );
    }

    return Vcb->FatxMoved != 0;
}


static
BOOLEAN
FatxHasBitLockerFilter (
    IN PDEVICE_OBJECT DeviceObject
    )

/*++

Routine Description:

    BitLocker is a filter of Windows, on every volume of its volume manager.
    Volumes of other programs, such as VeraCrypt, don't have it.

Return Value:

    BOOLEAN - TRUE if BitLocker may be under this volume.

--*/

{
    PDEVICE_OBJECT Lower;
    UNICODE_STRING Name;
    BOOLEAN Found = FALSE;

    PAGED_CODE();

    RtlInitUnicodeString( &Name, L"\\Driver\\fvevol" );
    ObReferenceObject( DeviceObject );

    while (DeviceObject != NULL) {

        Found = Found || RtlEqualUnicodeString( &DeviceObject->DriverObject->DriverName, &Name, TRUE );

        Lower = Found ? NULL : IoGetLowerDeviceObject( DeviceObject );
        ObDereferenceObject( DeviceObject );
        DeviceObject = Lower;
    }

    return Found;
}


static
BOOLEAN
FatxOpenDisk (
    IN PDISK_EXTENT Extent,
    OUT PFILE_OBJECT *File,
    OUT FATX_READER *Disk
    )

/*++

Routine Description:

    This routine opens the disk that holds a part of a volume.  The first sector
    of that part is then the sector zero of the reader.

--*/

{
    WCHAR Buffer[48];
    WCHAR Digits[12];
    UNICODE_STRING Name;
    UNICODE_STRING Number;

    PAGED_CODE();

    RtlInitEmptyUnicodeString( &Name, Buffer, sizeof(Buffer) );
    RtlInitEmptyUnicodeString( &Number, Digits, sizeof(Digits) );

    Disk->Start = Extent->StartingOffset.QuadPart;

    return NT_SUCCESS( RtlIntegerToUnicodeString( Extent->DiskNumber, 10, &Number )) &&
           NT_SUCCESS( RtlAppendUnicodeToString( &Name, L"\\Device\\Harddisk" )) &&
           NT_SUCCESS( RtlAppendUnicodeStringToString( &Name, &Number )) &&
           NT_SUCCESS( RtlAppendUnicodeToString( &Name, L"\\Partition0" )) &&
           NT_SUCCESS( IoGetDeviceObjectPointer( &Name, FILE_READ_ATTRIBUTES, File, &Disk->Device ));
}


BOOLEAN
FatxCoversBitLocker (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb,
    IN ULONGLONG VolumeSize
    )

/*++

Routine Description:

    This routine is called during the mount.  BitLocker keeps a few areas in the
    middle of an unlocked volume.  They read as zeroes, and a write there fails,
    which the lazy writer finds out too late.  Our format marks their clusters
    as bad.  A volume that something else has formatted can use them.

    Their place is in the first sector of the partition, which only the disk
    itself shows: the volume shows what was decrypted.  When the disk can't be
    read, or when the volume is made of several parts and BitLocker is on one of
    them, nothing can be checked, and nothing must be written.  A volume without
    the filter of BitLocker is never concerned.

Return Value:

    BOOLEAN - TRUE if nothing must be written on this volume.  Vcb->FatxPlain is
        TRUE if the volume is one part of a disk, and not encrypted by BitLocker.

--*/

{
    PVOLUME_DISK_EXTENTS Extents;
    FATX_READER Disk, Volume;
    fatx_zone Zones[FATX_ZONES];
    fatx_geom Geometry;
    PFILE_OBJECT File;
    PUCHAR Pages;
    PUCHAR Page;
    NTSTATUS Status;
    ULONG Part;
    int Count = 0;
    BOOLEAN Known = FALSE;
    BOOLEAN Covers = FALSE;
    BOOLEAN OnePart = FALSE;

    PAGED_CODE();

    //
    //  The parts of the volume, its first page, and a page to work with.
    //

    Pages = ExAllocatePoolWithTag( NonPagedPoolNxCacheAligned, 3 * FATX_PAGE, TAG_IO_BUFFER );

    if (Pages != NULL) {

        RtlZeroMemory( Pages, 3 * FATX_PAGE );
        Extents = (PVOLUME_DISK_EXTENTS)Pages;
        Page = Pages + 2 * FATX_PAGE;

        Volume.Device = Vcb->TargetDeviceObject;
        Volume.Start = 0;

        Status = FatPerformDevIoCtrl( IrpContext,
                                      IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS,
                                      Vcb->TargetDeviceObject,
                                      NULL,
                                      0,
                                      Extents,
                                      FATX_PAGE,
                                      FALSE,
                                      TRUE,
                                      NULL );

        //
        //  An image of a disk, or a container of VeraCrypt, is on no disk.
        //

        if ((Status == STATUS_INVALID_DEVICE_REQUEST) || (Status == STATUS_NOT_SUPPORTED)) {

            Known = TRUE;

        } else if (NT_SUCCESS( Status ) &&
                   (Extents->NumberOfDiskExtents != 0) &&
                   (FatxReadRaw( &Volume, 0, Pages + FATX_PAGE, FATX_PAGE ) == 0)) {

            Known = TRUE;
            OnePart = (Extents->NumberOfDiskExtents == 1);

            for (Part = 0; Part < Extents->NumberOfDiskExtents; Part += 1) {

                if (!FatxOpenDisk( &Extents->Extents[Part], &File, &Disk )) { Known = FALSE; continue; }

                if (FatxReadRaw( &Disk, 0, Page, FATX_PAGE ) != 0) {

                    Known = FALSE;

                } else if (RtlEqualMemory( Page, Pages + FATX_PAGE, FATX_PAGE )) {

                    //
                    //  The disk shows the volume as it is: nothing is encrypted,
                    //  whatever an older volume has left in the other parts.
                    //

                    Known = TRUE;
                    Count = 0;
                    ObDereferenceObject( File );
                    break;

                } else if (Extents->NumberOfDiskExtents == 1) {

                    Count = fatx_bitlocker_zones( FatxReadRaw, &Disk, VolumeSize, Vcb->Bpb.BytesPerSector, Page, Zones );

                } else if (fatx_bitlocker_zones( FatxReadRaw, &Disk, VolumeSize, Vcb->Bpb.BytesPerSector, Page, Zones ) != 0) {

                    Count = -1;
                }

                ObDereferenceObject( File );
            }
        }

        if (Count != 0) {

            Covers = (Count < 0) ||
                     (fatx_geometry( VolumeSize, Vcb->Bpb.BytesPerSector, Vcb->Bpb.SectorsPerCluster, &Geometry ) != FATX_OK) ||
                     !fatx_zones_reserved( FatxReadRaw, &Volume, &Geometry, Vcb->Fatx.BigEndian, Zones, Count, Page );

            FatxLog( "volume %p sous BitLocker, %d zones reservees%s", Vcb, Count, Covers ? " non respectees : lecture seule" : "" );
        }

        ExFreePool( Pages );
    }

    Vcb->FatxPlain = OnePart && Known && (Count == 0);

    if (!Known && (Count == 0)) {

        Covers = FatxHasBitLockerFilter( Vcb->TargetDeviceObject );

        FatxLog( "volume %p : disque illisible sous le volume, %s", Vcb,
                 Covers ? "BitLocker possible : lecture seule" : "sans le filtre de BitLocker" );
    }

    return Covers;
}


VOID
FatxNotifyOpen (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine is called at the end of the mount, without any resource.  It
    prepares what FatxNotifyDamaged and FatxAlert need: the name of the volume,
    and the device that Windows knows for it.  The programs that have registered
    a handle on the volume are told about its events there.

    FsRtlNotifyVolumeEvent looks for it each time, with a request that comes
    back to this file system and takes the global resource.  That can't be done
    where a defect is found.

    An image file has no such device: there is only the event log.

--*/

{
    PIRP Irp;
    KEVENT Event;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    PIO_STACK_LOCATION IrpSp;
    PDEVICE_RELATIONS Relations;
    ULONG Length;
    union {
        OBJECT_NAME_INFORMATION Name;
        UCHAR Buffer[sizeof( OBJECT_NAME_INFORMATION ) + sizeof( Vcb->FatxName ) + sizeof( WCHAR )];
    } Object;

    PAGED_CODE();

    //
    //  The device of the drive letter.  The one that the mount receives can
    //  belong to a filter, and be without a name.
    //

    Status = ObQueryNameString( Vcb->Vpb->RealDevice, &Object.Name, sizeof( Object ), &Length );

    if (NT_SUCCESS( Status ) && (Object.Name.Name.Length != 0) && (Object.Name.Name.Length <= sizeof( Vcb->FatxName ))) {

        RtlCopyMemory( Vcb->FatxName, Object.Name.Name.Buffer, Object.Name.Name.Length );
        InterlockedExchange( &Vcb->FatxNameLength, Object.Name.Name.Length );

    } else {

        FatxLog( "volume %p : nom inconnu (%08x)", Vcb, Status );
    }

    KeInitializeEvent( &Event, NotificationEvent, FALSE );

    Irp = IoBuildSynchronousFsdRequest( IRP_MJ_PNP, Vcb->TargetDeviceObject, NULL, 0, NULL, &Event, &Iosb );

    if (Irp == NULL) { goto Done; }

    Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    Irp->IoStatus.Information = 0;

    IrpSp = IoGetNextIrpStackLocation( Irp );
    IrpSp->MinorFunction = IRP_MN_QUERY_DEVICE_RELATIONS;
    IrpSp->Parameters.QueryDeviceRelations.Type = TargetDeviceRelation;

    Status = IoCallDriver( Vcb->TargetDeviceObject, Irp );

    if (Status == STATUS_PENDING) {

        (VOID)KeWaitForSingleObject( &Event, Executive, KernelMode, FALSE, NULL );
        Status = Iosb.Status;
    }

    if (!NT_SUCCESS( Status ) || (Iosb.Information == 0)) {

        FatxLog( "volume %p : pas d'evenements (%08x)", Vcb, Status );
        goto Done;
    }

    Relations = (PDEVICE_RELATIONS)Iosb.Information;

    //
    //  The object is referenced for us.  FatDeleteVcb gives it back.
    //

    if (Relations->Count == 1) {

        InterlockedExchangePointer( (PVOID *)&Vcb->FatxPdo, Relations->Objects[0] );
    }

    ExFreePool( Relations );

Done:

    //
    //  Found damaged by the mount, or since.  Windows looks at a volume that has
    //  just been mounted by itself: only the event is written.
    //

    if (Vcb->FatxDamaged) { FatxNotifyDamaged( Vcb ); }
}


//
//  What the work item of FatxAlert needs.
//

typedef struct _FATX_ALERT {

    PIO_WORKITEM WorkItem;
    PDEVICE_OBJECT Pdo;

} FATX_ALERT, *PFATX_ALERT;


//
//  Internal support routine: the work item.
//

_Function_class_(IO_WORKITEM_ROUTINE)
static
VOID
FatxAlertWorker (
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_opt_ PVOID Context
    )
{
    //
    //  GUID_IO_MEDIA_REMOVAL, GUID_IO_MEDIA_ARRIVAL.
    //

    static const GUID Events[2] = {
        { 0xd07433c1, 0xa98e, 0x11d2, { 0x91, 0x7a, 0x00, 0xa0, 0xc9, 0x06, 0x8f, 0xf3 } },
        { 0xd07433c0, 0xa98e, 0x11d2, { 0x91, 0x7a, 0x00, 0xa0, 0xc9, 0x06, 0x8f, 0xf3 } }
    };
    PFATX_ALERT Alert = Context;
    TARGET_DEVICE_CUSTOM_NOTIFICATION Notification;
    NTSTATUS Status[2];
    ULONG i;

    PAGED_CODE();

    UNREFERENCED_PARAMETER( DeviceObject );

    for (i = 0; i < 2; i += 1) {

        RtlZeroMemory( &Notification, sizeof(Notification) );
        Notification.Version = 1;
        Notification.Size = sizeof(Notification);
        Notification.Event = Events[i];
        Notification.NameBufferOffset = -1;

        Status[i] = IoReportTargetDeviceChangeAsynchronous( Alert->Pdo, &Notification, NULL, NULL );
    }

    FatxLog( "reparation demandee a Windows, disque %p : %08x %08x", Alert->Pdo, Status[0], Status[1] );

    ObDereferenceObject( Alert->Pdo );
    IoFreeWorkItem( Alert->WorkItem );
    ExFreePool( Alert );
}


BOOLEAN
FatxAlert (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine makes Windows look at the volume again, as if the medium had
    been removed and had come back: it finds the volume damaged, and offers to
    repair it.  The volume stays mounted, its open files stay as they are.

    It doesn't wait, and can be called with any resource.  The work item keeps
    this driver loaded, and the reference keeps the device valid if the disk is
    removed before the end.

    Nothing is asked for a volume that must not be written: the repair would
    refuse it.

Return Value:

    BOOLEAN - TRUE if Windows is told.

--*/

{
    PFATX_ALERT Alert;

    PAGED_CODE();

    if ((Vcb->FatxPdo == NULL) || !Vcb->FatxDamaged || Vcb->FatxDeviceGone || (Vcb->VcbCondition != VcbGood) ||
        Vcb->FatxMoved || Vcb->FatxNotReserved ||
        FlagOn( Vcb->VcbState, VCB_STATE_FLAG_LOCKED ) ||
        (!Vcb->FatxRootBroken && FlagOn( Vcb->VcbState, VCB_STATE_FLAG_WRITE_PROTECTED ))) {

        return FALSE;
    }

    Alert = ExAllocatePoolWithTag( NonPagedPoolNx, sizeof(FATX_ALERT), TAG_FATX_ALERT );

    if (Alert == NULL) { return FALSE; }

    Alert->WorkItem = IoAllocateWorkItem( FatDiskFileSystemDeviceObject );

    if (Alert->WorkItem == NULL) {

        ExFreePool( Alert );
        return FALSE;
    }

    Alert->Pdo = Vcb->FatxPdo;
    ObReferenceObject( Alert->Pdo );
    IoQueueWorkItem( Alert->WorkItem, FatxAlertWorker, DelayedWorkQueue, Alert );

    return TRUE;
}


//
//  Internal support routine: an event of the system log, with a name.  Length
//  is in bytes.
//

static
BOOLEAN
FatxWriteEvent (
    IN NTSTATUS ErrorCode,
    IN NTSTATUS FinalStatus,
    IN PCWCH Name,
    IN USHORT Length
    )
{
    PIO_ERROR_LOG_PACKET Entry;

    PAGED_CODE();

    //
    //  The zero at the end of the name is counted.
    //

    Entry = IoAllocateErrorLogEntry( FatData.DriverObject, (UCHAR)(sizeof( IO_ERROR_LOG_PACKET ) + Length + sizeof( WCHAR )) );

    if (Entry == NULL) { return FALSE; }

    RtlZeroMemory( Entry, sizeof( IO_ERROR_LOG_PACKET ) + Length + sizeof( WCHAR ) );
    Entry->ErrorCode = ErrorCode;
    Entry->FinalStatus = FinalStatus;
    Entry->NumberOfStrings = 1;
    Entry->StringOffset = sizeof( IO_ERROR_LOG_PACKET );
    RtlCopyMemory( (PUCHAR)Entry + sizeof( IO_ERROR_LOG_PACKET ), Name, Length );
    IoWriteErrorLogEntry( Entry );

    return TRUE;
}


VOID
FatxReportLost (
    IN PVCB Vcb,
    IN PFCB Fcb OPTIONAL,
    IN NTSTATUS Status
    )

/*++

Routine Description:

    This routine tells the user that the disk has refused something that no
    program waits for: the data of a file that is closed, or names and the table
    when Fcb is NULL.  The cache manager does the same for the writes that it
    makes by itself: the message "delayed write failed" of Windows, and event 50
    in the system log.

    The caller keeps Fcb from going away.

--*/

{
    WCHAR Buffer[(ERROR_LOG_MAXIMUM_SIZE - sizeof( IO_ERROR_LOG_PACKET )) / sizeof( WCHAR ) - 1];
    UNICODE_STRING Name;
    ULONG Start = (ULONG)Vcb->FatxNameLength / sizeof( WCHAR );
    ULONG End = RTL_NUMBER_OF( Buffer );
    ULONG Count;
    BOOLEAN Named;
    BOOLEAN Written;

    PAGED_CODE();

    switch (Status) {

    //
    //  Nothing was refused: it is tried again, or the volume is no longer there.
    //

    case STATUS_VERIFY_REQUIRED:
    case STATUS_CANT_WAIT:
    case STATUS_FILE_LOCK_CONFLICT:
    case STATUS_INSUFFICIENT_RESOURCES:
    case STATUS_FILE_INVALID:
    case STATUS_FILE_CLOSED:

        return;
    }

    if (Start == 0) { return; }

    C_ASSERT( sizeof( Buffer ) > sizeof( Vcb->FatxName ) + 40 );

    RtlCopyMemory( Buffer, Vcb->FatxName, Start * sizeof( WCHAR ) );

    //
    //  The path, from its end.  The first folders are left out if it is too long.
    //  A name can't change while the Vcb is held; the caller can have a resource
    //  that comes after it, so there is no waiting.
    //

    Named = (BOOLEAN)((Fcb != NULL) && ExAcquireResourceSharedLite( &Vcb->Resource, FALSE ));

    for (; Named && (Fcb != Vcb->RootDcb); Fcb = Fcb->ParentDcb) {

        Count = Fcb->ExactCaseLongName.Length / sizeof( WCHAR );

        if (End - Start < Count + 1 + 4) {

            if (End == RTL_NUMBER_OF( Buffer )) { Count = min( Count, End - Start - 5 ); } else { Count = 0; }

            End -= Count;
            RtlCopyMemory( Buffer + End, Fcb->ExactCaseLongName.Buffer, Count * sizeof( WCHAR ) );

            if (Count != 0) { Buffer[--End] = L'\\'; }

            End -= 4;
            RtlCopyMemory( Buffer + End, L"\\...", 4 * sizeof( WCHAR ) );
            break;
        }

        End -= Count;
        RtlCopyMemory( Buffer + End, Fcb->ExactCaseLongName.Buffer, Count * sizeof( WCHAR ) );
        Buffer[--End] = L'\\';
    }

    if (Named) { ExReleaseResourceLite( &Vcb->Resource ); }

    Count = RTL_NUMBER_OF( Buffer ) - End;
    RtlMoveMemory( Buffer + Start, Buffer + End, Count * sizeof( WCHAR ) );

    if (Count == 0) { Buffer[Start] = L'\\'; Count = 1; }

    Name.Buffer = Buffer;
    Name.Length = Name.MaximumLength = (USHORT)((Start + Count) * sizeof( WCHAR ));

    Written = FatxWriteEvent( IO_LOST_DELAYED_WRITE, Status, Buffer, Name.Length );

    //
    //  The name is copied, and nobody waits for the user.  Nobody is there any
    //  more to read it when Windows shuts down.
    //

    if (!FatData.ShutdownStarted) (VOID)IoRaiseInformationalHardError( STATUS_LOST_WRITEBEHIND_DATA, &Name, NULL );

    FatxLog( "volume %p : ecriture perdue, %.*S, %08x, evenement 50 %s", Vcb, (int)(Name.Length / sizeof( WCHAR )), Buffer, Status, Written ? "ecrit" : "impossible" );
}


VOID
FatxNotifyResize (
    IN PVCB Vcb,
    IN NTSTATUS Event
    )

/*++

Routine Description:

    These events of the system log start the scheduled task that changes the
    place of the data, which can only be done while the volume is not mounted.
    Their text is in ufatx.dll.

    FATX_EVENT_RESIZE: a mark of fatxctl takes the place of the header, the
    volume is not mounted.  The disk was for example unplugged in the middle
    and is back.

    FATX_EVENT_EXTEND: the partition is larger than the volume.  The task does
    something only if Windows has asked for it, see FatxAskExtend.

--*/

{
    NTSTATUS Status;
    ULONG Length;
    union {
        OBJECT_NAME_INFORMATION Name;
        UCHAR Buffer[sizeof( OBJECT_NAME_INFORMATION ) + sizeof( Vcb->FatxName ) + sizeof( WCHAR )];
    } Object;

    PAGED_CODE();

    Status = ObQueryNameString( Vcb->Vpb->RealDevice, &Object.Name, sizeof( Object ), &Length );

    if (!NT_SUCCESS( Status ) || (Object.Name.Name.Length > sizeof( Vcb->FatxName )) || (Object.Name.Name.Length == 0)) {

        RtlInitUnicodeString( &Object.Name.Name, L"?" );
    }

    FatxLog( "volume %p : %s ; evenement %u %s", Vcb,
             (Event == FATX_EVENT_RESIZE) ? "changement de taille non termine, pas de montage" : "partition plus grande que le volume",
             (ULONG)(Event & 0xffff),
             FatxWriteEvent( Event, STATUS_SUCCESS, Object.Name.Name.Buffer, Object.Name.Name.Length ) ? "ecrit" : "impossible" );
}


BOOLEAN
FatxCanExtend (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine tells if the tools of Windows can extend this volume.  They
    make the partition larger before they ask the file system, and BitLocker
    then suspends its protection, whatever we answer: everything is checked
    before that, when they ask for the name of the file system.  BitLocker is
    looked for again each time, it can be turned on while the volume is mounted.

    The volumes of a console disk are in no partition.

--*/

{
    static const UNICODE_STRING Console = RTL_CONSTANT_STRING( L"\\Device\\FatxVolume" );
    NTSTATUS Status;
    ULONG Length;
    union {
        OBJECT_NAME_INFORMATION Name;
        UCHAR Buffer[sizeof( OBJECT_NAME_INFORMATION ) + sizeof( Vcb->FatxName ) + sizeof( WCHAR )];
    } Object;

    PAGED_CODE();

    if ((Vcb->VcbCondition != VcbGood) ||
        FlagOn( Vcb->VcbState, VCB_STATE_FLAG_WRITE_PROTECTED ) ||
        Vcb->FatxMoved || Vcb->FatxNotReserved || Vcb->FatxRootBroken || Vcb->FatxDamaged) { return FALSE; }

    Status = ObQueryNameString( Vcb->Vpb->RealDevice, &Object.Name, sizeof( Object ), &Length );

    if (!NT_SUCCESS( Status ) || RtlPrefixUnicodeString( &Console, &Object.Name.Name, TRUE )) { return FALSE; }

    return !FatxCoversBitLocker( IrpContext, Vcb, Vcb->FatxSize ) && Vcb->FatxPlain;
}


NTSTATUS
FatxAskExtend (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb,
    IN LONGLONG Sectors
    )

/*++

Routine Description:

    This routine implements FSCTL_EXTEND_VOLUME.  The length of the table
    depends on the size of the volume, so all the data has to move.  This is
    done by a scheduled task, fatxctl, with the volume dismounted, as soon as
    no file is open.  Until then the volume keeps its size.

    The request is kept in the registry: the volume can be dismounted before the
    task sees it, or Windows can stop.  The value is the size of the volume, then
    the one of the partition; its name is the serial number of the volume.

--*/

{
    ULONGLONG Size, Partition, Sizes[2];
    WCHAR Buffer[12];
    UNICODE_STRING Name;
    NTSTATUS Status;

    PAGED_CODE();

    if (!FatxCanExtend( IrpContext, Vcb )) { return STATUS_NOT_SUPPORTED; }

    if ((Sectors <= 0) || (Sectors > MAXLONGLONG / Vcb->Bpb.BytesPerSector)) { return STATUS_INVALID_PARAMETER; }

    Size = (ULONGLONG)Sectors * Vcb->Bpb.BytesPerSector;

    if (Size == Vcb->FatxSize) { return STATUS_SUCCESS; }

    Status = FatxQueryVolumeSize( IrpContext, Vcb->TargetDeviceObject, &Partition );

    if (!NT_SUCCESS( Status )) { return Status; }

    if ((Size < Vcb->FatxSize) || (Size > Partition)) { return STATUS_INVALID_PARAMETER; }

    Sizes[0] = Vcb->FatxSize;
    Sizes[1] = Partition;

    RtlInitEmptyUnicodeString( &Name, Buffer, sizeof( Buffer ) );

    Status = RtlIntegerToUnicodeString( Vcb->Vpb->SerialNumber, 16, &Name );

    if (NT_SUCCESS( Status )) { Status = RtlCreateRegistryKey( RTL_REGISTRY_SERVICES, L"fatxfsd\\Parameters" ); }
    if (NT_SUCCESS( Status )) { Status = RtlCreateRegistryKey( RTL_REGISTRY_SERVICES, L"fatxfsd\\Parameters\\Extend" ); }
    if (NT_SUCCESS( Status )) { Buffer[Name.Length / sizeof( WCHAR )] = L'\0'; Status = RtlWriteRegistryValue( RTL_REGISTRY_SERVICES, L"fatxfsd\\Parameters\\Extend", Buffer, REG_BINARY, Sizes, sizeof( Sizes ) ); }

    FatxLog( "volume %p : Windows demande de passer de %I64u a %I64u octets, partition de %I64u, %08x", Vcb, Vcb->FatxSize, Size, Partition, Status );

    if (NT_SUCCESS( Status )) { FatxNotifyResize( Vcb, FATX_EVENT_EXTEND ); }

    return Status;
}


VOID
FatxNotifyDamaged (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine writes event 55 to the system log, once for each mount.  It
    doesn't wait, and can be called with any resource.

--*/

{
    USHORT Length = (USHORT)Vcb->FatxNameLength;

    if ((Length != 0) && (InterlockedExchange( &Vcb->FatxDamageLogged, 1 ) == 0)) {

        //
        //  The zero at the end of the name is counted.
        //

        C_ASSERT( sizeof( IO_ERROR_LOG_PACKET ) + sizeof( Vcb->FatxName ) + sizeof( WCHAR ) <= ERROR_LOG_MAXIMUM_SIZE );

        FatxLog( "volume %p : evenement 55 %s", Vcb,
                 FatxWriteEvent( IO_FILE_SYSTEM_CORRUPT_WITH_NAME, STATUS_DISK_CORRUPT_ERROR, Vcb->FatxName, Length ) ? "ecrit" : "impossible" );
    }
}
