/*++

Copyright (c) 2026 FATX for Windows contributors
SPDX-License-Identifier: MIT

This file is not part of the fastfat sample: see LICENSE at the root.

Module Name:

    FatxSize.c

Abstract:

    This module lets Disk Management and diskpart change the size of a volume.

    The length of the FATX table depends on the size of the volume: all the data
    has to move when it changes, which can only be done while the volume is not
    mounted.  So this module only prepares the volume and notes in its header,
    with the size that it still has, that Windows has asked for a change.  A
    scheduled task, fatxctl, does the rest as soon as no file is open.  Until
    then the volume goes on with its old layout; if the disk is unplugged, it is
    read only at the next mount and the task goes on.

      - To extend, Windows makes the partition larger, then sends
        FSCTL_EXTEND_VOLUME.  Nothing has to be prepared.

      - To shrink, defragsvc sends FSCTL_SHRINK_VOLUME, then vds makes the
        partition smaller.  Before that, the files must be out of the end of the
        volume, and stay out: this is the cap.  Room is also kept for fatxctl,
        see FXR_ROOM.

    Windows does this for its own file systems only, that it knows by their name.
    So these two services, and nobody else, see NTFS.  To find how far a volume
    can shrink, defragsvc reads its bitmap.  It would then move the files itself,
    with what it knows of NTFS: it gets a bitmap where they are already packed at
    the start.  This bitmap is false, so these services are never allowed to move
    a file, or to tell the disk that something is unused.

    With BitLocker, Windows extends the partition before it asks us, and what it
    adds is not encrypted yet.  BitLocker then asks for the pointers and the
    bitmap of the volume, and encrypts what they show: until the next mount it is
    shown the whole partition, where what is added is free clusters.
    Nothing is written there: fatxctl waits until the disk and the volume no longer
    show the same thing in this room, and gives the partition its size back if this
    doesn't happen.  A volume with BitLocker is never made smaller this way.

--*/

#include "fatprocs.h"
#include <ntddvol.h>
#include "../../core/fatx_resize.h"

#define BugCheckFileId                   (0x00230000)
#define Dbg                              (DEBUG_TRACE_FSCTRL)

#define SIZE_UNIT           (0x100000ull)           // Windows works with megabytes
#define SIZE_MARGIN         (8 * SIZE_UNIT)         // what can be written between the question and the request
#define SIZE_ROOM(V)        (FXR_ROOM( FatGetLboFromIndex( (V), 2 ) - FATX_PAGE ) + SIZE_UNIT)
#define SEALED_ROOM         (16 * SIZE_UNIT)        // for the files of BitLocker
#define SIZE_SEEN           (600ll * 1000 * 1000 * 10)
#define CAP_SCAN            (0x10000)               // clusters
#define MOVE_PASSES         (4)
#define TAG_FATX_SIZE       'zXaF'

//
//  A question that got no answer, for lack of memory, is not a no.
//

#define REFUSAL(S)          ((MemoryRefused != FatxMemoryRefused) ? STATUS_INSUFFICIENT_RESOURCES : (S))

typedef struct _DIRECTORY {

    LIST_ENTRY Links;
    UNICODE_STRING Name;                            // the buffer follows

} DIRECTORY, *PDIRECTORY;

typedef struct _MOVER {

    PVCB Vcb;
    HANDLE Volume;
    UNICODE_STRING Root;
    LIST_ENTRY Directories;
    PULONG Bits;                                    // of the clusters under Limit
    RTL_BITMAP Free;
    ULONG Limit;                                    // counted from zero, as Windows does
    ULONG Hint;
    ULONG Moved;
    NTSTATUS Status;
    union {
        RETRIEVAL_POINTERS_BUFFER Pointers;
        UCHAR Bytes[4096];
    };
    UCHAR Entries[0x4000];

} MOVER, *PMOVER;

static KSTART_ROUTINE MoveFiles;

#ifdef ALLOC_PRAGMA
#pragma alloc_text(PAGE, FatxCallerIsWindows)
#pragma alloc_text(PAGE, FatxMayResize)
#pragma alloc_text(PAGE, FatxCanResize)
#pragma alloc_text(PAGE, FatxShowsNtfs)
#pragma alloc_text(PAGE, FatxCapVolume)
#pragma alloc_text(PAGE, FatxUncapVolume)
#pragma alloc_text(PAGE, FatxCapHeld)
#pragma alloc_text(PAGE, FatxCapForget)
#pragma alloc_text(PAGE, FatxPackedClusters)
#pragma alloc_text(PAGE, FatxNtfsVolumeData)
#pragma alloc_text(PAGE, FatxGetCompression)
#pragma alloc_text(PAGE, FatxExtendVolume)
#pragma alloc_text(PAGE, FatxShrinkVolume)
#pragma alloc_text(PAGE, MoveFiles)
#endif


BOOLEAN
FatxCallerIsWindows (
    IN PIRP Irp
    )

/*++

Routine Description:

    This routine tells if the request comes from vds.exe, the service behind Disk
    Management and diskpart, or from defragsvc.  The latter is in a svchost.exe,
    as many others: its token has the identity of the service.

--*/

{
    //
    //  NT SERVICE\defragsvc: S-1-5-80, then the SHA-1 of its name in capitals.
    //

    static const struct { UCHAR Revision, Count, Authority[6]; ULONG Sub[6]; } Defrag =
        { 1, 6, { 0, 0, 0, 0, 0, 5 }, { 80, 654447679, 1163530548, 981569129, 3608673666, 3128964045 } };
    static const UNICODE_STRING Vds = RTL_CONSTANT_STRING( L"\\System32\\vds.exe" );
    static const UNICODE_STRING Host = RTL_CONSTANT_STRING( L"\\System32\\svchost.exe" );

    PACCESS_TOKEN Token;
    PTOKEN_GROUPS Groups = NULL;
    NTSTATUS Status;
    BOOLEAN Result = FALSE;
    ULONG i;

    PAGED_CODE();

    if (Irp->RequestorMode == KernelMode) { return FALSE; }

    if (FatxCallerIs( Irp, &Vds )) { return TRUE; }

    if (!FatxCallerIs( Irp, &Host )) { return FALSE; }

    Token = PsReferencePrimaryToken( IoGetRequestorProcess( Irp ) );

    Status = SeQueryInformationToken( Token, TokenGroups, (PVOID *)&Groups );
    FatxNoteStatus( Status );

    if (NT_SUCCESS( Status )) {

        for (i = 0; i < Groups->GroupCount; i += 1) {

            if (RtlEqualSid( Groups->Groups[i].Sid, (PSID)&Defrag )) { Result = TRUE; }
        }

        ExFreePool( Groups );
    }

    PsDereferencePrimaryToken( Token );
    return Result;
}


BOOLEAN
FatxMayResize (
    IN PIRP Irp,
    IN PCCB Ccb OPTIONAL
    )

/*++

Routine Description:

    This routine tells if the caller is allowed to ask for what changes the size
    of a volume.  The rule of fastfat is a privilege, that must be enabled when
    the volume is opened.  vds.exe has it and doesn't enable it: these two
    services are also accepted with the token of an administrator.

--*/

{
    PACCESS_TOKEN Token;
    BOOLEAN Result;

    PAGED_CODE();

    if (Ccb == NULL) { return FALSE; }

    if (FlagOn( Ccb->Flags, CCB_FLAG_MANAGE_VOLUME_ACCESS )) { return TRUE; }

    if (!FatxCallerIsWindows( Irp )) { return FALSE; }

    Token = PsReferencePrimaryToken( IoGetRequestorProcess( Irp ) );
    Result = SeTokenIsAdmin( Token );
    PsDereferencePrimaryToken( Token );

    return Result;
}


BOOLEAN
FatxCanResize (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine tells if the tools of Windows can change the size of this
    volume.  They extend the partition before they ask the file system, and
    BitLocker then suspends its protection, whatever we answer: everything is
    checked before that, when they ask for the name of the file system.
    BitLocker is looked for again each time, it can be turned on while the volume
    is mounted.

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

    if (FATX_READ_ONLY || (Vcb->VcbCondition != VcbGood) ||
        FlagOn( Vcb->VcbState, VCB_STATE_FLAG_WRITE_PROTECTED ) ||
        Vcb->FatxMoved || Vcb->FatxNotReserved || Vcb->FatxRootBroken || Vcb->FatxDamaged) { return FALSE; }

    Status = ObQueryNameString( Vcb->Vpb->RealDevice, &Object.Name, sizeof( Object ), &Length );

    if (!NT_SUCCESS( Status ) || RtlPrefixUnicodeString( &Console, &Object.Name.Name, TRUE )) { return FALSE; }

    //
    //  To encrypt what is added, BitLocker creates files of its own.  If they don't
    //  fit it gives up, and its protection stays suspended.
    //

    return !FatxCoversBitLocker( IrpContext, Vcb, Vcb->FatxSize ) &&
           (Vcb->FatxPlain ||
            (FATX_GROW_BITLOCKER && Vcb->FatxSealed &&
             (((ULONGLONG)Vcb->AllocationSupport.NumberOfFreeClusters << Vcb->AllocationSupport.LogOfBytesPerCluster) >= SEALED_ROOM)));
}


BOOLEAN
FatxShowsNtfs (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine tells if this request must be answered as NTFS does.  The weekly
    optimization of Windows is also done by defragsvc: it only gets this answer
    if vds.exe has looked at the volume in the last ten minutes, and while it
    works.

--*/

{
    static const UNICODE_STRING Vds = RTL_CONSTANT_STRING( L"\\System32\\vds.exe" );
    PIRP Irp = IrpContext->OriginatingIrp;
    LARGE_INTEGER Now;

    PAGED_CODE();

    if (!FatxCallerIsWindows( Irp ) || !FatxCanResize( IrpContext, Vcb )) { return FALSE; }

    KeQuerySystemTime( &Now );

    if (!FatxCallerIs( Irp, &Vds ) &&
        ((Vcb->FatxSeen == 0) || (Now.QuadPart - Vcb->FatxSeen >= SIZE_SEEN))) { return FALSE; }

    InterlockedExchange64( &Vcb->FatxSeen, Now.QuadPart );
    return TRUE;
}


//
//  The cap: free clusters from Vcb->FatxCap on are given to nobody.  They are in
//  FatxHeld, from cluster number to itself.
//

#ifdef FATX_TEST_CAP_MEMORY

//
//  Tests only, never in a driver that is given to anybody: the memory for the cap
//  is refused three times out of four, each time at the next place.
//

ULONG FatxCapCalls = 0;

__declspec(noinline) VOID
CapMemory (
    IN ULONG Place
    )
{
    if (Place == 1) { FatxCapCalls += 1; }

    if ((FatxCapCalls & 3) == Place) {

        FatxLog( "essai : memoire refusee pour la borne, endroit %lu", Place );
        ExRaiseStatus( STATUS_INSUFFICIENT_RESOURCES );
    }
}
#define CAP_MEMORY(Place) CapMemory( Place )
#else
#define CAP_MEMORY(Place)
#endif

VOID
FatxCapVolume (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb,
    IN ULONG Cap
    )

/*++

Routine Description:

    This routine puts the cap.  The caller has ChangeBitMapResource exclusive:
    nobody is between the bitmap and the table.  It raises if there is not enough
    memory, and nothing is changed then.

--*/

{
    ULONG End = Vcb->AllocationSupport.NumberOfClusters + 2;
    PULONG Bits = NULL;
    PLARGE_MCB Held = NULL;
    LONGLONG Vbn, Lbn, Count;
    ULONG Cluster, Index;
    BOOLEAN Ready = FALSE;

    PAGED_CODE();
    NT_ASSERT( (Vcb->FatxCap == 0) && (Vcb->FatxHeld == NULL) );

    try {

        CAP_MEMORY( 1 );
        Held = FsRtlAllocatePoolWithTag( NonPagedPoolNx, sizeof( LARGE_MCB ), TAG_FATX_SIZE );
        CAP_MEMORY( 2 );
        FsRtlInitializeLargeMcb( Held, PagedPool );
        Ready = TRUE;
        CAP_MEMORY( 3 );

        if (Vcb->NumberOfWindows != 1) { Bits = FsRtlAllocatePoolWithTag( PagedPool, CAP_SCAN / 8, TAG_FATX_SIZE ); }

        for (Cluster = Cap; Cluster < End; ) {

            ULONG Size = min( End - Cluster, CAP_SCAN );
            RTL_BITMAP Map;
            ULONG Start = 0;
            ULONG Length;

            if (Bits != NULL) {

                FatExamineFatEntries( IrpContext, Vcb, Cluster, Cluster + Size - 1, FALSE, NULL, Bits );
                RtlInitializeBitMap( &Map, Bits, Size );

            } else {

                Map = Vcb->FreeClusterBitMap;
                Start = Cluster - 2;
                Size = End - Cluster;
            }

            while ((Length = RtlFindNextForwardRunClear( &Map, Start, &Start )) != 0) {

                ULONG First = (Bits != NULL) ? Cluster + Start : Start + 2;

                (VOID)FsRtlAddLargeMcbEntry( Held, First, First, Length );
                Start += Length;
                if (Start >= Map.SizeOfBitMap) { break; }
            }

            Cluster += Size;
        }

    } finally {

        if (Bits != NULL) { ExFreePool( Bits ); }

        if (AbnormalTermination() && (Held != NULL)) {

            if (Ready) { FsRtlUninitializeLargeMcb( Held ); }
            ExFreePool( Held );
        }
    }

    ExAcquireFastMutexUnsafe( &Vcb->FreeClusterBitMapMutex );

    Vcb->FatxHeldClusters = 0;

    for (Index = 0; FsRtlGetNextLargeMcbEntry( Held, Index, &Vbn, &Lbn, &Count ); Index += 1) {

        if (Lbn != -1) {

            (VOID)FatxTakeClusters( Vcb, (ULONG)Vbn, (ULONG)Count, FALSE );
            Vcb->FatxHeldClusters += (ULONG)Count;
        }
    }

    Vcb->FatxHeld = Held;
    Vcb->FatxCap = Cap;

    ExReleaseFastMutexUnsafe( &Vcb->FreeClusterBitMapMutex );
}


VOID
FatxCapForget (
    IN PVCB Vcb
    )

/*++

Routine Description:

    The bitmap goes away.  FatxCap stays: FatSetupAllocationSupport puts the cap
    again.

--*/

{
    PLARGE_MCB Held = Vcb->FatxHeld;

    PAGED_CODE();

    if (Held != NULL) {

        Vcb->FatxHeld = NULL;
        FsRtlUninitializeLargeMcb( Held );
        ExFreePool( Held );
    }
}


VOID
FatxUncapVolume (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine takes the cap away.  The caller has not ChangeBitMapResource.

--*/

{
    LONGLONG Vbn, Lbn, Count;
    ULONG Index;

    PAGED_CODE();

    ExAcquireResourceExclusiveLite( &Vcb->ChangeBitMapResource, TRUE );

    Vcb->FatxCap = 0;

    if (Vcb->FatxHeld != NULL) {

        if (Vcb->FreeClusterBitMap.Buffer != NULL) {

            for (Index = 0; FsRtlGetNextLargeMcbEntry( Vcb->FatxHeld, Index, &Vbn, &Lbn, &Count ); Index += 1) {

                if (Lbn != -1) { FatxReleaseClusters( IrpContext, Vcb, (ULONG)Vbn, (ULONG)Count, FALSE ); }
            }
        }

        FatxCapForget( Vcb );
    }

    ExReleaseResourceLite( &Vcb->ChangeBitMapResource );
}


ULONG
FatxCapHeld (
    IN PVCB Vcb,
    IN ULONG ClusterIndex,
    IN ULONG ClusterCount
    )

/*++

Routine Description:

    Clusters become free.  This routine keeps those that are over the cap, and
    returns the number of the others.  The caller has the bitmap.

--*/

{
    ULONG First;

    PAGED_CODE();

    if ((Vcb->FatxCap == 0) || (ClusterIndex + ClusterCount <= Vcb->FatxCap)) { return ClusterCount; }

    First = max( ClusterIndex, Vcb->FatxCap );

    if (Vcb->FatxHeld != NULL) {

        //
        //  Without memory they are lost until the next mount.
        //

        try {

            (VOID)FsRtlAddLargeMcbEntry( Vcb->FatxHeld, First, First, ClusterIndex + ClusterCount - First );
            Vcb->FatxHeldClusters += ClusterIndex + ClusterCount - First;

        } except( EXCEPTION_EXECUTE_HANDLER ) { NOTHING; }
    }

    return First - ClusterIndex;
}


//
//  Internal support routine
//

static
ULONGLONG
SmallestSize (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine returns the smallest size that FatxShrinkVolume accepts now.

--*/

{
    ULONG Shift = Vcb->AllocationSupport.LogOfBytesPerCluster;
    ULONG Free = Vcb->AllocationSupport.NumberOfFreeClusters + FatxMetaWaiting( Vcb ) + ((Vcb->FatxCap != 0) ? Vcb->FatxHeldClusters : 0);
    ULONGLONG Used = Vcb->AllocationSupport.NumberOfClusters - min( Free, Vcb->AllocationSupport.NumberOfClusters );
    ULONGLONG Size, Bad = 0;
    VBO Vbo;
    LBO Lbo;
    ULONG Bytes, Index;

    PAGED_CODE();

    //
    //  The clusters that BitLocker had reserved don't move.
    //

    for (Index = 0; FatGetNextMcbEntry( Vcb, &Vcb->BadBlockMcb, Index, &Vbo, &Lbo, &Bytes ); Index += 1) {

        if ((ULONGLONG)Lbo + Bytes > Bad) { Bad = (ULONGLONG)Lbo + Bytes; }
        Used += Bytes >> Shift;
    }

    Size = FatGetLboFromIndex( Vcb, 2 ) + (Used << Shift) + SIZE_MARGIN;
    if (Size < Bad) { Size = Bad; }
    Size = (Size + SIZE_ROOM( Vcb ) + 2 * SIZE_UNIT - 1) / SIZE_UNIT * SIZE_UNIT;

    return min( Size, Vcb->FatxSize );
}


VOID
FatxPackedClusters (
    IN PVCB Vcb,
    OUT PULONG Total,
    OUT PULONG Used
    )

/*++

Routine Description:

    This routine describes the volume as it is shown to defragsvc: clusters that
    begin at the start of the volume, the first ones in use, all the others free.

--*/

{
    ULONG Shift = Vcb->AllocationSupport.LogOfBytesPerCluster;
    ULONGLONG Smallest = SmallestSize( Vcb );

    PAGED_CODE();

    *Total = (ULONG)(Vcb->FatxSize >> Shift);
    *Used = (ULONG)min( (Smallest + (1ull << Shift) - 1) >> Shift, *Total );
}


_Requires_lock_held_(_Global_critical_region_)
NTSTATUS
FatxNtfsVolumeData (
    IN PIRP_CONTEXT IrpContext,
    IN PIRP Irp
    )

/*++

Routine Description:

    This routine implements FSCTL_GET_NTFS_VOLUME_DATA, for these two services
    only.

--*/

{
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation( Irp );
    PNTFS_VOLUME_DATA_BUFFER Data = Irp->AssociatedIrp.SystemBuffer;
    NTSTATUS Status = STATUS_INVALID_DEVICE_REQUEST;
    ULONG Total, Used;
    PVCB Vcb;
    PFCB Fcb;
    PCCB Ccb;

    PAGED_CODE();

    SetFlag( IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT );

    (VOID)FatDecodeFileObject( IrpSp->FileObject, &Vcb, &Fcb, &Ccb );
    FatAcquireSharedVcb( IrpContext, Vcb );

    try {

        if (FatxShowsNtfs( IrpContext, Vcb )) {

            if (IrpSp->Parameters.FileSystemControl.OutputBufferLength < sizeof( *Data )) {

                Status = STATUS_BUFFER_TOO_SMALL;

            } else {

                FatxPackedClusters( Vcb, &Total, &Used );

                RtlZeroMemory( Data, sizeof( *Data ) );
                Data->VolumeSerialNumber.QuadPart = Vcb->Vpb->SerialNumber;
                Data->NumberSectors.QuadPart = Vcb->FatxSize / Vcb->Bpb.BytesPerSector;
                Data->TotalClusters.QuadPart = Total;
                Data->FreeClusters.QuadPart = Total - Used;
                Data->BytesPerSector = Vcb->Bpb.BytesPerSector;
                Data->BytesPerCluster = 1ul << Vcb->AllocationSupport.LogOfBytesPerCluster;
                Data->BytesPerFileRecordSegment = max( 1024ul, Vcb->Bpb.BytesPerSector );

                Irp->IoStatus.Information = sizeof( *Data );
                Status = STATUS_SUCCESS;
            }
        }

    } finally {

        FatReleaseVcb( IrpContext, Vcb );
    }

    FatCompleteRequest( IrpContext, Irp, Status );
    return Status;
}


NTSTATUS
FatxGetCompression (
    IN PIRP_CONTEXT IrpContext,
    IN PIRP Irp
    )

/*++

Routine Description:

    Not compressed.  For these two services only: who gets the name NTFS can
    expect an answer.

--*/

{
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation( Irp );
    NTSTATUS Status = STATUS_INVALID_DEVICE_REQUEST;

    PAGED_CODE();

    if (FatxCallerIsWindows( Irp )) {

        Status = STATUS_INVALID_PARAMETER;

        if (IrpSp->Parameters.FileSystemControl.OutputBufferLength >= sizeof( USHORT )) {

            *(PUSHORT)Irp->AssociatedIrp.SystemBuffer = COMPRESSION_FORMAT_NONE;
            Irp->IoStatus.Information = sizeof( USHORT );
            Status = STATUS_SUCCESS;
        }
    }

    FatCompleteRequest( IrpContext, Irp, Status );
    return Status;
}


//
//  Internal support routine
//

static
NTSTATUS
NoteSize (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb,
    IN BOOLEAN Ask
    )

/*++

Routine Description:

    This routine writes in the header that Windows has asked for another size, or
    that it doesn't any more.  This is one sector.

--*/

{
    ULONG Size = Vcb->Bpb.BytesPerSector;
    PUCHAR Buffer = FsRtlAllocatePoolWithTag( NonPagedPoolNx, PAGE_SIZE, TAG_FATX_SIZE );
    ULONG Signature;
    NTSTATUS Status;

    PAGED_CODE();

    Status = FatxReadWrite( Vcb, IRP_MJ_READ, 0, Buffer, Size );

    //
    //  Once it is written, the flush and the event are not given up for lack of
    //  memory.
    //

    if (NT_SUCCESS( Status )) { FatxMustHaveMemory( IrpContext ); }

    if (NT_SUCCESS( Status )) {

        Signature = *(PULONG)Buffer;
        fatx_note( Buffer, Ask ? Vcb->FatxSize : 0 );

        Status = ((Signature == FATX_SIGNATURE) || (Signature == XTAF_SIGNATURE)) ?
                 FatxReadWrite( Vcb, IRP_MJ_WRITE, 0, Buffer, Size ) : STATUS_WRONG_VOLUME;
    }

    if (NT_SUCCESS( Status )) { Status = FatxMetaFlushDisk( IrpContext, Vcb ); }

    ExFreePool( Buffer );
    return Status;
}


_Requires_lock_held_(_Global_critical_region_)
NTSTATUS
FatxExtendVolume (
    IN PIRP_CONTEXT IrpContext,
    IN PIRP Irp
    )

/*++

Routine Description:

    This routine implements FSCTL_EXTEND_VOLUME: the partition is already larger.

--*/

{
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation( Irp );
    NTSTATUS Status = STATUS_SUCCESS;
    ULONGLONG Size, Partition;
    LONGLONG Sectors;
    LONG MemoryRefused = FatxMemoryRefused;
    PVCB Vcb;
    PFCB Fcb;
    PCCB Ccb;

    PAGED_CODE();

    SetFlag( IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT );

    if ((FatDecodeFileObject( IrpSp->FileObject, &Vcb, &Fcb, &Ccb ) != UserVolumeOpen) ||
        !FatxMayResize( Irp, Ccb )) {

        Status = REFUSAL( STATUS_ACCESS_DENIED );
        FatCompleteRequest( IrpContext, Irp, Status );
        return Status;
    }

    if (IrpSp->Parameters.FileSystemControl.InputBufferLength < sizeof( LONGLONG )) {

        FatCompleteRequest( IrpContext, Irp, STATUS_INVALID_PARAMETER );
        return STATUS_INVALID_PARAMETER;
    }

    Sectors = *(PLONGLONG)Irp->AssociatedIrp.SystemBuffer;

    FatxWake( IrpContext, Vcb );
    FatAcquireExclusiveVcb( IrpContext, Vcb );

    try {

        FatVerifyVcb( IrpContext, Vcb );

        if (!FatxCanResize( IrpContext, Vcb )) { try_return( Status = REFUSAL( STATUS_NOT_SUPPORTED ) ); }

        if ((Sectors <= 0) || (Sectors > MAXLONGLONG / Vcb->Bpb.BytesPerSector)) { try_return( Status = STATUS_INVALID_PARAMETER ); }

        Size = (ULONGLONG)Sectors * Vcb->Bpb.BytesPerSector;

        Status = FatxQueryVolumeSize( IrpContext, Vcb->TargetDeviceObject, &Partition );

        if (!NT_SUCCESS( Status )) { try_return( NOTHING ); }

        if ((Size < Vcb->FatxSize) || (Size > Partition)) { try_return( Status = STATUS_INVALID_PARAMETER ); }

        if (Size > Vcb->FatxSize) {

            Status = NoteSize( IrpContext, Vcb, TRUE );

            if (NT_SUCCESS( Status ) && !Vcb->FatxPlain) { Vcb->FatxGrowTo = Partition; }
            if (NT_SUCCESS( Status )) { FatxNotifyResize( Vcb, FATX_EVENT_SIZE ); }

        } else if (Vcb->FatxShrinkTo != 0) {

            //
            //  It was shrunk just before, and gets its size back.
            //

            Status = NoteSize( IrpContext, Vcb, FALSE );

            if (NT_SUCCESS( Status )) {

                FatxUncapVolume( IrpContext, Vcb );
                Vcb->FatxShrinkTo = 0;
            }
        }

        FatxLog( "volume %p : Windows demande de passer de %I64u a %I64u octets, partition de %I64u, %08x", Vcb, Vcb->FatxSize, Size, Partition, Status );

    try_exit: NOTHING;
    } finally {

        FatReleaseVcb( IrpContext, Vcb );
    }

    FatCompleteRequest( IrpContext, Irp, Status );
    return Status;
}


//
//  Internal support routines: a system thread moves the files, by their path, with
//  the same requests as fatxctl.  No lock is held, so the volume can be used.
//

static
NTSTATUS
OpenPath (
    IN PMOVER M,
    IN PUNICODE_STRING Directory,
    IN PCWSTR Name,
    IN USHORT NameLength,
    IN ACCESS_MASK Access,
    IN ULONG Options,
    OUT PHANDLE Handle
    )
{
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Iosb;
    UNICODE_STRING Path;
    ULONG Length = M->Root.Length + Directory->Length + sizeof( WCHAR ) + NameLength;
    NTSTATUS Status;

    if (Length > MAXUSHORT - 1) { return STATUS_NAME_TOO_LONG; }

    Path.Length = 0;
    Path.MaximumLength = (USHORT)Length;
    Path.Buffer = ExAllocatePoolWithTag( PagedPool, Length, TAG_FATX_SIZE );

    if (Path.Buffer == NULL) { return STATUS_INSUFFICIENT_RESOURCES; }

    RtlAppendUnicodeStringToString( &Path, &M->Root );
    RtlAppendUnicodeStringToString( &Path, Directory );

    if (Name != NULL) {

        Path.Buffer[Path.Length / sizeof( WCHAR )] = L'\\';
        RtlCopyMemory( &Path.Buffer[Path.Length / sizeof( WCHAR ) + 1], Name, NameLength );
        Path.Length = (USHORT)Length;
    }

    InitializeObjectAttributes( &Attributes, &Path, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL );

    Status = ZwCreateFile( Handle,
                           Access | SYNCHRONIZE,
                           &Attributes,
                           &Iosb,
                           NULL,
                           0,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           FILE_OPEN,
                           Options | FILE_SYNCHRONOUS_IO_NONALERT,
                           NULL,
                           0 );

    ExFreePool( Path.Buffer );
    return Status;
}

static
NTSTATUS
MoveRun (
    IN PMOVER M,
    IN HANDLE File,
    IN LONGLONG Vcn,
    IN LONGLONG Count
    )
{
    MOVE_FILE_DATA Move;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    ULONG Start, Length;

    while (Count > 0) {

        Length = RtlFindNextForwardRunClear( &M->Free, M->Hint, &Start );

        if ((Length == 0) || (Start >= M->Limit)) {

            if (M->Hint == 0) { return STATUS_DISK_FULL; }
            M->Hint = 0;
            continue;
        }

        Length = (ULONG)min( (LONGLONG)Length, Count );

        Move.FileHandle = File;
        Move.StartingVcn.QuadPart = Vcn;
        Move.StartingLcn.QuadPart = Start;
        Move.ClusterCount = Length;

        Status = ZwFsControlFile( M->Volume, NULL, NULL, NULL, &Iosb, FSCTL_MOVE_FILE, &Move, sizeof( Move ), NULL, 0 );

        //
        //  Whatever happens these clusters are not looked at again: somebody else
        //  can have taken them.
        //

        RtlSetBits( &M->Free, Start, Length );
        M->Hint = (Start + Length < M->Limit) ? Start + Length : 0;

        if (NT_SUCCESS( Status )) {

            M->Moved += Length;
            Vcn += Length;
            Count -= Length;

        } else if ((Status != STATUS_INVALID_PARAMETER) && (Status != STATUS_DISK_FULL)) {

            return Status;
        }
    }

    return STATUS_SUCCESS;
}

static
NTSTATUS
MoveOne (
    IN PMOVER M,
    IN HANDLE File
    )
{
    STARTING_VCN_INPUT_BUFFER Input;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status, Moved;
    ULONG i;

    Input.StartingVcn.QuadPart = 0;

    do {

        LONGLONG From;

        Status = ZwFsControlFile( File, NULL, NULL, NULL, &Iosb, FSCTL_GET_RETRIEVAL_POINTERS, &Input, sizeof( Input ), M->Bytes, sizeof( M->Bytes ) );

        if (!NT_SUCCESS( Status ) && (Status != STATUS_BUFFER_OVERFLOW)) { return (Status == STATUS_END_OF_FILE) ? STATUS_SUCCESS : Status; }

        From = M->Pointers.StartingVcn.QuadPart;

        for (i = 0; i < M->Pointers.ExtentCount; i += 1) {

            LONGLONG Next = M->Pointers.Extents[i].NextVcn.QuadPart;
            LONGLONG Lcn = M->Pointers.Extents[i].Lcn.QuadPart;

            if ((Lcn != -1) && (Lcn + Next - From > M->Limit)) {

                LONGLONG Below = (Lcn < M->Limit) ? M->Limit - Lcn : 0;

                Moved = MoveRun( M, File, From + Below, Next - From - Below );
                if (!NT_SUCCESS( Moved )) { return Moved; }
            }

            From = Next;
        }

        if (M->Pointers.ExtentCount == 0) { break; }

        Input.StartingVcn.QuadPart = From;

    } while (Status == STATUS_BUFFER_OVERFLOW);

    return STATUS_SUCCESS;
}

static
NTSTATUS
AddDirectory (
    IN PMOVER M,
    IN PUNICODE_STRING Parent,
    IN PCWSTR Name,
    IN ULONG NameLength
    )
{
    ULONG Length = Parent->Length + ((NameLength != 0) ? sizeof( WCHAR ) + NameLength : 0);
    PDIRECTORY D;

    if (Length > MAXUSHORT - 1) { return STATUS_NAME_TOO_LONG; }

    D = ExAllocatePoolWithTag( PagedPool, sizeof( *D ) + Length, TAG_FATX_SIZE );

    if (D == NULL) { return STATUS_INSUFFICIENT_RESOURCES; }

    D->Name.Buffer = (PWCH)(D + 1);
    D->Name.Length = D->Name.MaximumLength = (USHORT)Length;
    RtlCopyMemory( D->Name.Buffer, Parent->Buffer, Parent->Length );

    if (NameLength != 0) {

        D->Name.Buffer[Parent->Length / sizeof( WCHAR )] = L'\\';
        RtlCopyMemory( &D->Name.Buffer[Parent->Length / sizeof( WCHAR ) + 1], Name, NameLength );
    }

    InsertTailList( &M->Directories, &D->Links );
    return STATUS_SUCCESS;
}

static
NTSTATUS
MoveDirectory (
    IN PMOVER M,
    IN PUNICODE_STRING Directory
    )

/*++

    The directory itself, its files, and its directories go to the list.  What
    can't be opened, such as a file that was deleted since, is left there: the
    caller looks at the table at the end.

--*/

{
    static const WCHAR Slash[] = L"\\";
    UNICODE_STRING Root;
    IO_STATUS_BLOCK Iosb;
    HANDLE Handle, File;
    NTSTATUS Status, Opened;
    BOOLEAN First = TRUE;

    RtlInitUnicodeString( &Root, Slash );

    Status = OpenPath( M, (Directory->Length != 0) ? Directory : &Root, NULL, 0, FILE_LIST_DIRECTORY,
                       FILE_DIRECTORY_FILE | FILE_OPEN_FOR_BACKUP_INTENT | FILE_OPEN_REPARSE_POINT, &Handle );

    if (!NT_SUCCESS( Status )) { return (Status == STATUS_INSUFFICIENT_RESOURCES) ? Status : STATUS_SUCCESS; }

    Status = MoveOne( M, Handle );

    while (NT_SUCCESS( Status )) {

        PFILE_DIRECTORY_INFORMATION Entry = (PFILE_DIRECTORY_INFORMATION)M->Entries;

        Opened = ZwQueryDirectoryFile( Handle, NULL, NULL, NULL, &Iosb, Entry, sizeof( M->Entries ), FileDirectoryInformation, FALSE, NULL, First );

        if (!NT_SUCCESS( Opened )) {

            if (Opened == STATUS_INSUFFICIENT_RESOURCES) { Status = Opened; }
            break;
        }

        First = FALSE;

        for (;;) {

            BOOLEAN Dots = (Entry->FileName[0] == L'.') && ((Entry->FileNameLength == 2) || ((Entry->FileNameLength == 4) && (Entry->FileName[1] == L'.')));

            if (Dots) {

                NOTHING;

            } else if (FlagOn( Entry->FileAttributes, FILE_ATTRIBUTE_DIRECTORY ) && !FlagOn( Entry->FileAttributes, FILE_ATTRIBUTE_REPARSE_POINT )) {

                Status = AddDirectory( M, Directory, Entry->FileName, Entry->FileNameLength );

            } else {

                Opened = OpenPath( M, Directory, Entry->FileName, (USHORT)Entry->FileNameLength, FILE_READ_ATTRIBUTES,
                                   FILE_OPEN_FOR_BACKUP_INTENT | FILE_OPEN_REPARSE_POINT, &File );

                if (NT_SUCCESS( Opened )) {

                    Status = MoveOne( M, File );
                    ZwClose( File );

                } else if (Opened == STATUS_INSUFFICIENT_RESOURCES) { Status = Opened; }
            }

            if (!NT_SUCCESS( Status ) || (Entry->NextEntryOffset == 0)) { break; }

            Entry = (PFILE_DIRECTORY_INFORMATION)((PUCHAR)Entry + Entry->NextEntryOffset);
        }
    }

    ZwClose( Handle );
    return Status;
}

static
VOID
MoveFiles (
    IN PVOID Context
    )
{
    PMOVER M = Context;
    STARTING_LCN_INPUT_BUFFER Input;
    PVOLUME_BITMAP_BUFFER Map = NULL;
    UNICODE_STRING Nothing = { 0 };
    ULONG Size = FIELD_OFFSET( VOLUME_BITMAP_BUFFER, Buffer ) + (M->Limit + 63) / 64 * 8;
    IO_STATUS_BLOCK Iosb;

    PAGED_CODE();

    InitializeListHead( &M->Directories );

    M->Status = OpenPath( M, &Nothing, NULL, 0, FILE_READ_DATA | FILE_WRITE_DATA, FILE_NON_DIRECTORY_FILE, &M->Volume );

    if (NT_SUCCESS( M->Status )) {

        //
        //  The bitmap under the cap.  It is longer than that, and the end is cut.
        //

        Map = ExAllocatePoolWithTag( PagedPool, Size, TAG_FATX_SIZE );
        Input.StartingLcn.QuadPart = 0;

        M->Status = (Map == NULL) ? STATUS_INSUFFICIENT_RESOURCES :
                    ZwFsControlFile( M->Volume, NULL, NULL, NULL, &Iosb, FSCTL_GET_VOLUME_BITMAP, &Input, sizeof( Input ), Map, Size );

        if (M->Status == STATUS_BUFFER_OVERFLOW) { M->Status = STATUS_SUCCESS; }

        if (NT_SUCCESS( M->Status )) {

            RtlInitializeBitMap( &M->Free, (PULONG)Map->Buffer, M->Limit );
            M->Status = AddDirectory( M, &Nothing, NULL, 0 );
        }

        while (!IsListEmpty( &M->Directories )) {

            PDIRECTORY D = CONTAINING_RECORD( RemoveHeadList( &M->Directories ), DIRECTORY, Links );

            if (NT_SUCCESS( M->Status )) { M->Status = MoveDirectory( M, &D->Name ); }
            ExFreePool( D );
        }

        if (Map != NULL) { ExFreePool( Map ); }
        ZwClose( M->Volume );
    }

    PsTerminateSystemThread( STATUS_SUCCESS );
}


//
//  Internal support routine
//

static
ULONG
ClustersOverCap (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine counts in the table the clusters in use over the cap.  They are
    also those that no path leads to.

--*/

{
    FAT_ENUMERATION_CONTEXT Context = { 0 };
    ULONG End = Vcb->AllocationSupport.NumberOfClusters + 2;
    ULONG Cluster, Entry, Count = 0;

    ExAcquireResourceExclusiveLite( &Vcb->ChangeBitMapResource, TRUE );

    try {

        for (Cluster = Vcb->FatxCap; Cluster < End; Cluster += 1) {

            FatLookupFatEntry( IrpContext, Vcb, Cluster, &Entry, &Context );
            if (Entry != FAT_CLUSTER_AVAILABLE) { Count += 1; }
        }

    } finally {

        FatUnpinBcb( IrpContext, Context.Bcb );
        ExReleaseResourceLite( &Vcb->ChangeBitMapResource );
    }

    return Count;
}


static
NTSTATUS
EmptyEnd (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine moves everything that is over the cap.  The caller has no lock;
    its handle keeps the volume.

--*/

{
    NTSTATUS Status = STATUS_SUCCESS;
    PMOVER M = NULL;
    HANDLE Handle;
    PVOID Thread;
    ULONG Length, Pass, Left = 0, Before;

    try {

        M = FsRtlAllocatePoolWithTag( NonPagedPoolNx, sizeof( *M ) + sizeof( OBJECT_NAME_INFORMATION ) + 512, TAG_FATX_SIZE );
        RtlZeroMemory( M, sizeof( *M ) );

        Status = ObQueryNameString( Vcb->Vpb->RealDevice, (POBJECT_NAME_INFORMATION)(M + 1), sizeof( OBJECT_NAME_INFORMATION ) + 512, &Length );
        if (!NT_SUCCESS( Status )) { try_return( NOTHING ); }

        M->Root = ((POBJECT_NAME_INFORMATION)(M + 1))->Name;
        M->Vcb = Vcb;

        for (Pass = 0; ; Pass += 1) {

            FatAcquireSharedVcb( IrpContext, Vcb );

            try {

                FatVerifyVcb( IrpContext, Vcb );

                //
                //  What was freed must be free on the disk too.
                //

                Status = FatxMetaSync( IrpContext, Vcb, FALSE );
                if (NT_SUCCESS( Status )) { Status = FatxMetaFlushDisk( IrpContext, Vcb ); }

                Before = Left;
                Left = (Vcb->FatxCap != 0) ? ClustersOverCap( IrpContext, Vcb ) : MAXULONG;

                if (Left > Vcb->AllocationSupport.NumberOfFreeClusters) { Status = STATUS_DISK_FULL; }

                M->Limit = Vcb->FatxCap - 2;

            } finally {

                FatReleaseVcb( IrpContext, Vcb );
            }

            if (!NT_SUCCESS( Status ) || (Left == 0)) { break; }

            if ((Pass == MOVE_PASSES) || ((Pass > 1) && (Left >= Before))) { Status = STATUS_DISK_FULL; break; }

            Status = PsCreateSystemThread( &Handle, THREAD_ALL_ACCESS, NULL, NULL, NULL, MoveFiles, M );
            if (!NT_SUCCESS( Status )) { break; }

            Status = ObReferenceObjectByHandle( Handle, SYNCHRONIZE, *PsThreadType, KernelMode, &Thread, NULL );
            NT_ASSERT( NT_SUCCESS( Status ) );
            ZwClose( Handle );

            (VOID)KeWaitForSingleObject( Thread, Executive, KernelMode, FALSE, NULL );
            ObDereferenceObject( Thread );

            FatxLog( "volume %p : %u clusters a la fin, %u deplaces, %08x", Vcb, Left, M->Moved, M->Status );

            if ((M->Status != STATUS_DISK_FULL) && !NT_SUCCESS( M->Status )) { Status = M->Status; break; }
        }

    try_exit: NOTHING;
    } finally {

        if (M != NULL) { ExFreePool( M ); }
    }

    return Status;
}


_Requires_lock_held_(_Global_critical_region_)
NTSTATUS
FatxShrinkVolume (
    IN PIRP_CONTEXT IrpContext,
    IN PIRP Irp
    )

/*++

Routine Description:

    This routine implements FSCTL_SHRINK_VOLUME.

    ShrinkPrepare: the end of the volume is emptied, and stays empty.  The files
    can be used in the meantime.  This is where it can fail.

    ShrinkCommit: the request is noted on the disk, and Windows then makes the
    partition smaller.  If it doesn't, the note says nothing, and the cap is gone
    at the next mount.

--*/

{
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation( Irp );
    PSHRINK_VOLUME_INFORMATION Request = Irp->AssociatedIrp.SystemBuffer;
    SHRINK_VOLUME_REQUEST_TYPES Type;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONGLONG Size = 0, Partition;
    BOOLEAN Acquired = FALSE, Capped = FALSE, Busy = FALSE, Stopped = FALSE;
    ULONG Cap;
    LONG MemoryRefused = FatxMemoryRefused;
    PVCB Vcb;
    PFCB Fcb;
    PCCB Ccb;

    PAGED_CODE();

    SetFlag( IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT );

    if ((FatDecodeFileObject( IrpSp->FileObject, &Vcb, &Fcb, &Ccb ) != UserVolumeOpen) ||
        !FatxMayResize( Irp, Ccb )) {

        Status = REFUSAL( STATUS_ACCESS_DENIED );
        FatCompleteRequest( IrpContext, Irp, Status );
        return Status;
    }

    if (IrpSp->Parameters.FileSystemControl.InputBufferLength < sizeof( *Request )) {

        FatCompleteRequest( IrpContext, Irp, STATUS_INVALID_PARAMETER );
        return STATUS_INVALID_PARAMETER;
    }

    Type = Request->ShrinkRequestType;

    FatxWake( IrpContext, Vcb );

    if (InterlockedExchange( &Vcb->FatxShrinking, 1 ) != 0) {

        FatCompleteRequest( IrpContext, Irp, STATUS_DEVICE_BUSY );
        return STATUS_DEVICE_BUSY;
    }

    Busy = TRUE;

    try {

        FatAcquireExclusiveVcb( IrpContext, Vcb );
        Acquired = TRUE;

        FatVerifyVcb( IrpContext, Vcb );

        if (!FatxCanResize( IrpContext, Vcb ) || !Vcb->FatxPlain) { try_return( Status = REFUSAL( STATUS_NOT_SUPPORTED ) ); }

        Status = FatxQueryVolumeSize( IrpContext, Vcb->TargetDeviceObject, &Partition );
        if (!NT_SUCCESS( Status )) { try_return( NOTHING ); }

        //
        //  The last change is not finished.
        //

        if (Partition / Vcb->Bpb.BytesPerSector != Vcb->FatxSize / Vcb->Bpb.BytesPerSector) { try_return( Status = STATUS_DEVICE_BUSY ); }

        if (Type == ShrinkCommit) {

            Size = Vcb->FatxShrinkTo;
            if (Size == 0) { try_return( Status = STATUS_INVALID_PARAMETER ); }

            Status = FatxMetaSync( IrpContext, Vcb, FALSE );
            if (NT_SUCCESS( Status ) && (ClustersOverCap( IrpContext, Vcb ) != 0)) { Status = STATUS_DISK_FULL; }
            if (NT_SUCCESS( Status )) { Status = NoteSize( IrpContext, Vcb, TRUE ); }
            if (NT_SUCCESS( Status )) { FatxNotifyResize( Vcb, FATX_EVENT_SIZE ); }

            try_return( NOTHING );
        }

        if ((Type != ShrinkPrepare) && (Type != ShrinkAbort)) { try_return( Status = STATUS_INVALID_PARAMETER ); }

        if (Vcb->FatxShrinkTo != 0) {

            Status = NoteSize( IrpContext, Vcb, FALSE );
            if (!NT_SUCCESS( Status )) { try_return( NOTHING ); }

            FatxUncapVolume( IrpContext, Vcb );
            Vcb->FatxShrinkTo = 0;
        }

        if (Type == ShrinkAbort) { try_return( NOTHING ); }

        if ((Request->NewNumberOfSectors <= 0) || (Request->NewNumberOfSectors >= (LONGLONG)(Vcb->FatxSize / Vcb->Bpb.BytesPerSector))) { try_return( Status = STATUS_INVALID_PARAMETER ); }

        Size = (ULONGLONG)Request->NewNumberOfSectors * Vcb->Bpb.BytesPerSector;

        //
        //  A little is allowed under what was said: what was used can have been
        //  deleted or written since.  The rest is a question of free clusters.
        //

        if (Size < FatGetLboFromIndex( Vcb, 3 ) + SIZE_ROOM( Vcb ) + SIZE_UNIT) { try_return( Status = STATUS_DISK_FULL ); }

        Cap = FatGetIndexFromLbo( Vcb, (LBO)(Size - SIZE_ROOM( Vcb )) );

        FatReleaseVcb( IrpContext, Vcb );
        Acquired = FALSE;

        //
        //  A TRIM has clusters out of the bitmap.  They come back in any case.
        //

        (VOID)FatxTrimStop( Vcb, 10, FALSE );
        Stopped = TRUE;

        FatAcquireSharedVcb( IrpContext, Vcb );
        Acquired = TRUE;

        ExAcquireResourceExclusiveLite( &Vcb->ChangeBitMapResource, TRUE );

        try { FatxCapVolume( IrpContext, Vcb, Cap ); } finally { ExReleaseResourceLite( &Vcb->ChangeBitMapResource ); }

        Capped = TRUE;

        FatReleaseVcb( IrpContext, Vcb );
        Acquired = FALSE;

        FatxTrimStart( Vcb );
        Stopped = FALSE;

        Status = EmptyEnd( IrpContext, Vcb );

        if (NT_SUCCESS( Status )) {

            Vcb->FatxShrinkTo = Size;
            Capped = FALSE;
        }

    try_exit: NOTHING;
    } finally {

        if (Stopped) { FatxTrimStart( Vcb ); }
        if (Capped) { FatxUncapVolume( IrpContext, Vcb ); }
        if (Acquired) { FatReleaseVcb( IrpContext, Vcb ); }
        if (Busy) { InterlockedExchange( &Vcb->FatxShrinking, 0 ); }

        FatxLog( "volume %p : Windows demande de reduire, etape %u, de %I64u a %I64u octets, %08x", Vcb, Type, Vcb->FatxSize, Size, AbnormalTermination() ? STATUS_UNSUCCESSFUL : Status );
    }

    FatCompleteRequest( IrpContext, Irp, Status );
    return Status;
}
