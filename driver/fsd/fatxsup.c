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

    BOOLEAN - TRUE if nothing must be written on this volume.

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
    prepares what FatxNotifyDamaged needs: the name of the volume, and the
    device that Windows knows for it.  The programs that have registered a
    handle on the volume are told about its events there.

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
    //  Found damaged by the mount, or since.
    //

    if (Vcb->FatxDamaged) { FatxNotifyDamaged( Vcb ); }
}


VOID
FatxNotifyDamaged (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine tells Windows that the volume needs a repair, as
    FSRTL_VOLUME_NEEDS_CHKDSK does, and writes event 55 to the system log, once
    for each mount.  It doesn't wait, and can be called with any resource.

--*/

{
    static const GUID NeedChkdsk = { 0x799a0960, 0x0a0b, 0x4e03, { 0xad, 0x88, 0x2f, 0xa7, 0xc6, 0xce, 0x74, 0x8a } };
    TARGET_DEVICE_CUSTOM_NOTIFICATION Notification = { 0 };
    PDEVICE_OBJECT Pdo = Vcb->FatxPdo;
    NTSTATUS Status;
    PIO_ERROR_LOG_PACKET Entry;
    USHORT Length = (USHORT)Vcb->FatxNameLength;

    if ((Length != 0) && (InterlockedExchange( &Vcb->FatxDamageLogged, 1 ) == 0)) {

        //
        //  The zero at the end of the name is counted.
        //

        C_ASSERT( sizeof( IO_ERROR_LOG_PACKET ) + sizeof( Vcb->FatxName ) + sizeof( WCHAR ) <= ERROR_LOG_MAXIMUM_SIZE );

        Entry = IoAllocateErrorLogEntry( FatData.DriverObject, (UCHAR)(sizeof( IO_ERROR_LOG_PACKET ) + Length + sizeof( WCHAR )) );

        if (Entry != NULL) {

            RtlZeroMemory( Entry, sizeof( IO_ERROR_LOG_PACKET ) + Length + sizeof( WCHAR ) );
            Entry->ErrorCode = IO_FILE_SYSTEM_CORRUPT_WITH_NAME;
            Entry->FinalStatus = STATUS_DISK_CORRUPT_ERROR;
            Entry->NumberOfStrings = 1;
            Entry->StringOffset = sizeof( IO_ERROR_LOG_PACKET );
            RtlCopyMemory( (PUCHAR)Entry + sizeof( IO_ERROR_LOG_PACKET ), Vcb->FatxName, Length );
            IoWriteErrorLogEntry( Entry );
        }

        FatxLog( "volume %p : evenement 55 %s", Vcb, (Entry != NULL) ? "ecrit" : "impossible" );
    }

    if (Pdo == NULL) { return; }

    Notification.Version = 1;
    Notification.Size = (USHORT)FIELD_OFFSET( TARGET_DEVICE_CUSTOM_NOTIFICATION, CustomDataBuffer );
    Notification.Event = NeedChkdsk;
    Notification.NameBufferOffset = -1;

    Status = IoReportTargetDeviceChangeAsynchronous( Pdo, &Notification, NULL, NULL );
    FatxLog( "volume %p : reparation demandee a Windows : %08x", Vcb, Status );
}
