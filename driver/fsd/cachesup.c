/*++

Copyright (c) 1990-2000 Microsoft Corporation

Module Name:

    cache.c

Abstract:

    This module implements the cache management routines for the Fat
    FSD and FSP, by calling the Common Cache Manager.


--*/

#include "fatprocs.h"

//
//  The Bug check file id for this module
//

#define BugCheckFileId                   (FAT_BUG_CHECK_CACHESUP)

//
//  Local debug trace level
//

#define Dbg                              (DEBUG_TRACE_CACHESUP)

#if DBG

BOOLEAN
FatIsCurrentOperationSynchedForDcbTeardown (
    IN PIRP_CONTEXT IrpContext,
    IN PDCB Dcb
    );

#endif

//
//  Local support routines of FatCompleteMdl and FatxZeroTail.
//

static
NTSTATUS
MdlStillGood (
    IN PIRP_CONTEXT IrpContext,
    IN PFCB Fcb
    );

static
VOID
ZeroSector (
    IN PIRP_CONTEXT IrpContext,
    IN PFCB Fcb,
    IN ULONG From
    );

static
NTSTATUS
MdlWritten (
    IN PIRP_CONTEXT IrpContext,
    IN PIRP Irp,
    IN PFILE_OBJECT FileObject,
    IN PFCB Fcb,
    IN PLARGE_INTEGER FileOffset
    );

#ifdef ALLOC_PRAGMA
#pragma alloc_text(PAGE, FatCompleteMdl)
#pragma alloc_text(PAGE, MdlStillGood)
#pragma alloc_text(PAGE, MdlWritten)
#pragma alloc_text(PAGE, FatOpenDirectoryFile)
#pragma alloc_text(PAGE, FatPinMappedData)
#pragma alloc_text(PAGE, FatPrepareWriteDirectoryFile)
#pragma alloc_text(PAGE, FatPrepareWriteVolumeFile)
#pragma alloc_text(PAGE, FatReadDirectoryFile)
#pragma alloc_text(PAGE, FatReadVolumeFile)
#pragma alloc_text(PAGE, FatRepinBcb)
#pragma alloc_text(PAGE, FatSyncUninitializeCacheMap)
#pragma alloc_text(PAGE, FatUnpinRepinnedBcbs)
#pragma alloc_text(PAGE, FatxPurge)
#pragma alloc_text(PAGE, FatxPurgeTail)
#pragma alloc_text(PAGE, FatZeroData)
#pragma alloc_text(PAGE, FatxZeroTail)
#pragma alloc_text(PAGE, ZeroSector)
#pragma alloc_text(PAGE, FatxCheckDevice)
#pragma alloc_text(PAGE, FatPrefetchPages)
#if DBG
#pragma alloc_text(PAGE, FatIsCurrentOperationSynchedForDcbTeardown)
#endif
#endif

VOID
FatInitializeCacheMap (
    _In_ PFILE_OBJECT FileObject,
    _In_ PCC_FILE_SIZES FileSizes,
    _In_ BOOLEAN PinAccess,
    _In_ PCACHE_MANAGER_CALLBACKS Callbacks,
    _In_ PVOID LazyWriteContext
    )
/*++

Routine Description:

    Wrapper over CcInitializeCacheMap and CcSetAdditionalCacheAttributesEx to initialize
    caching and enable IO accounting on a file.

--*/

{
    //
    //  Initialize caching
    //

    CcInitializeCacheMap( FileObject,
                          FileSizes,
                          PinAccess,
                          Callbacks,
                          LazyWriteContext );

    //
    //  The metadata is written by FatxMeta.c, in its order.
    //

    if (PinAccess) { CcSetAdditionalCacheAttributes( FileObject, FALSE, TRUE ); }

#if (NTDDI_VERSION >= NTDDI_WIN8)
    //
    //  Enable Disk IO Accounting for this file
    //

    if (FatDiskAccountingEnabled) {

        CcSetAdditionalCacheAttributesEx( FileObject, CC_ENABLE_DISK_IO_ACCOUNTING );
    }
#endif
}

static
ULONG
FatxPinFlags (
    IN PIRP_CONTEXT IrpContext
    )

/*++

Routine Description:

    This routine returns the flags to pin metadata with.

    The write barriers write Bcbs to the disk while the caller still has them
    pinned.  CcUnpinRepinnedBcb takes the Bcb exclusive for this: a thread that
    has it shared, as CcPinRead does by default, waits for itself forever.  Taken
    exclusive from the start, it is only one more recursion.  The cache manager
    only allows this for callers that can wait.

--*/

{
    PAGED_CODE();

    if (!FlagOn( IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT )) {

        FatRaiseStatus( IrpContext, STATUS_CANT_WAIT );
    }

    return PIN_WAIT | PIN_EXCLUSIVE;
}


VOID
FatReadVolumeFile (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb,
    IN VBO StartingVbo,
    IN ULONG ByteCount,
    OUT PBCB *Bcb,
    OUT PVOID *Buffer
    )

/*++

Routine Description:

    This routine is called when the specified range of sectors is to be
    read into the cache.  In fat, the volume file only contains the boot
    sector, reserved sectors, and the "fat(s)."  Thus the volume file is
    of fixed size and only extends up to (but not not including) the root
    directory entry, and will never move or change size.

    The fat volume file is also peculiar in that, since it starts at the
    logical beginning of the disk, Vbo == Lbo.

Arguments:

    Vcb - Pointer to the VCB for the volume

    StartingVbo - The virtual offset of the first desired byte

    ByteCount - Number of bytes desired

    Bcb - Returns a pointer to the BCB which is valid until unpinned

    Buffer - Returns a pointer to the sectors, which is valid until unpinned

--*/

{
    LARGE_INTEGER Vbo;

    PAGED_CODE();

    //
    //  Check to see that all references are within the Bios Parameter Block
    //  or the fat(s).  A special case is made when StartingVbo == 0 at
    //  mounting time since we do not know how big the fat is.
    //

    NT_ASSERT( ((StartingVbo == 0) || ((StartingVbo + ByteCount) <= (ULONG)
            (FatRootDirectoryLbo( &Vcb->Bpb ) + PAGE_SIZE))));

    DebugTrace(+1, Dbg, "FatReadVolumeFile\n", 0);
    DebugTrace( 0, Dbg, "Vcb         = %p\n", Vcb);
    DebugTrace( 0, Dbg, "StartingVbo = %08lx\n", StartingVbo);
    DebugTrace( 0, Dbg, "ByteCount   = %08lx\n", ByteCount);

    //
    //  Call the Cache manager to attempt the transfer.
    //

    Vbo.QuadPart = StartingVbo;

    if (!CcMapData( Vcb->VirtualVolumeFile,
                    &Vbo,
                    ByteCount,
                    BooleanFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT),
                    Bcb,
                    Buffer )) {

        NT_ASSERT( !FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT) );

        //
        // Could not read the data without waiting (cache miss).
        //

        FatRaiseStatus( IrpContext, STATUS_CANT_WAIT );
    }

    DbgDoit( IrpContext->PinCount += 1 )

    DebugTrace(-1, Dbg, "FatReadVolumeFile -> VOID, *BCB = %p\n", *Bcb);

    return;
}


_Requires_lock_held_(_Global_critical_region_)
VOID
FatPrepareWriteVolumeFile (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb,
    IN VBO StartingVbo,
    IN ULONG ByteCount,
    OUT PBCB *Bcb,
    OUT PVOID *Buffer,
    IN BOOLEAN Reversible,
    IN BOOLEAN Zero
    )

/*++

Routine Description:

    This routine first looks to see if the specified range of sectors,
    is already in the cache.  If so, it increments the BCB PinCount,
    sets the BCB dirty, and returns with the location of the sectors.

    If the sectors are not in the cache and Wait is TRUE, it finds a
    free BCB (potentially causing a flush), and clears out the entire
    buffer.  Once this is done, it increments the BCB PinCount, sets the
    BCB dirty, and returns with the location of the sectors.

    If the sectors are not in the cache and Wait is FALSE, this routine
    raises STATUS_CANT_WAIT.

Arguments:

    Vcb - Pointer to the VCB for the volume

    StartingVbo - The virtual offset of the first byte to be written

    ByteCount - Number of bytes to be written

    Bcb - Returns a pointer to the BCB which is valid until unpinned

    Buffer - Returns a pointer to the sectors, which is valid until unpinned

    Reversible - Supplies TRUE if the specified range of modification should
        be repinned so that the operation can be reversed in a controlled
        fashion if errors are encountered.

    Zero - Supplies TRUE if the specified range of bytes should be zeroed

--*/

{
    LARGE_INTEGER Vbo;

    PAGED_CODE();

    //
    //  Check to see that all references are within the Bios Parameter Block
    //  or the fat(s).
    //

    NT_ASSERT( ((StartingVbo + ByteCount) <= (ULONG)
            (FatRootDirectoryLbo( &Vcb->Bpb ))));

    DebugTrace(+1, Dbg, "FatPrepareWriteVolumeFile\n", 0);
    DebugTrace( 0, Dbg, "Vcb         = %p\n", Vcb);
    DebugTrace( 0, Dbg, "StartingVbo = %08lx\n", (ULONG)StartingVbo);
    DebugTrace( 0, Dbg, "ByteCount   = %08lx\n", ByteCount);
    DebugTrace( 0, Dbg, "Zero        = %08lx\n", Zero);

    //
    //  Call the Cache manager to attempt the transfer.
    //

    Vbo.QuadPart = StartingVbo;

    if (!CcPinRead( Vcb->VirtualVolumeFile,
                    &Vbo,
                    ByteCount,
                    FatxPinFlags( IrpContext ),
                    Bcb,
                    Buffer )) {

        NT_ASSERT( !FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT) );

        //
        // Could not read the data without waiting (cache miss).
        //

        FatRaiseStatus( IrpContext, STATUS_CANT_WAIT );
    }

    //
    //  This keeps the data pinned until we complete the request
    //  and writes the dirty bit through to the disk.
    //

    DbgDoit( IrpContext->PinCount += 1 )

    try {

        if (Zero) {

            RtlZeroMemory( *Buffer, ByteCount );
        }

        FatSetDirtyBcb( IrpContext, *Bcb, Vcb, Reversible );

    } finally {

        if (AbnormalTermination()) {

            FatUnpinBcb(IrpContext, *Bcb);
        }
    }

    DebugTrace(-1, Dbg, "FatPrepareWriteVolumeFile -> VOID, *Bcb = %p\n", *Bcb);

    return;
}


_Requires_lock_held_(_Global_critical_region_)
VOID
FatReadDirectoryFile (
    IN PIRP_CONTEXT IrpContext,
    IN PDCB Dcb,
    IN VBO StartingVbo,
    IN ULONG ByteCount,
    IN BOOLEAN Pin,
    OUT PBCB *Bcb,
    OUT PVOID *Buffer,
    OUT PNTSTATUS Status
    )

/*++

Routine Description:

    This routine is called when the specified range of sectors is to be
    read into the cache.  If the desired range falls beyond the current
    cache mapping, the fat will be searched, and if the desired range can
    be satisfied, the cache mapping will be extended and the MCB updated
    accordingly.

Arguments:

    Dcb - Pointer to the DCB for the directory

    StartingVbo - The virtual offset of the first desired byte

    ByteCount - Number of bytes desired

    Pin - Tells us if we should pin instead of just mapping.

    Bcb - Returns a pointer to the BCB which is valid until unpinned

    Buffer - Returns a pointer to the sectors, which is valid until unpinned

    Status - Returns the status of the operation.

--*/

{
    LARGE_INTEGER Vbo;

    PAGED_CODE();

    DebugTrace(+1, Dbg, "FatReadDirectoryFile\n", 0);
    DebugTrace( 0, Dbg, "Dcb         = %p\n", Dcb);
    DebugTrace( 0, Dbg, "StartingVbo = %08lx\n", StartingVbo);
    DebugTrace( 0, Dbg, "ByteCount   = %08lx\n", ByteCount);

    //
    //  Check for the zero case
    //

    if (ByteCount == 0) {

        DebugTrace(0, Dbg, "Nothing to read\n", 0);

        *Bcb = NULL;
        *Buffer = NULL;
        *Status = STATUS_SUCCESS;

        DebugTrace(-1, Dbg, "FatReadDirectoryFile -> VOID\n", 0);
        return;
    }

    //
    //  If we need to create a directory file and initialize the
    //  cachemap, do so.
    //

    FatOpenDirectoryFile( IrpContext, Dcb );

    //
    //  Now if the transfer is beyond the allocation size return EOF.
    //

    if (StartingVbo >= Dcb->Header.AllocationSize.LowPart) {

        DebugTrace(0, Dbg, "End of file read for directory\n", 0);

        *Bcb = NULL;
        *Buffer = NULL;
        *Status = STATUS_END_OF_FILE;

        DebugTrace(-1, Dbg, "FatReadDirectoryFile -> VOID\n", 0);
        return;
    }

    //
    // If the caller is trying to read past the EOF, truncate the
    // read.
    //

    ByteCount = (Dcb->Header.AllocationSize.LowPart - StartingVbo < ByteCount) ?
                 Dcb->Header.AllocationSize.LowPart - StartingVbo : ByteCount;

    NT_ASSERT( ByteCount != 0 );

    //
    //  Call the Cache manager to attempt the transfer.
    //

    Vbo.QuadPart = StartingVbo;

    if (Pin ?

        !CcPinRead( Dcb->Specific.Dcb.DirectoryFile,
                    &Vbo,
                    ByteCount,
                    FatxPinFlags( IrpContext ),
                    Bcb,
                    Buffer )
        :

        !CcMapData( Dcb->Specific.Dcb.DirectoryFile,
                    &Vbo,
                    ByteCount,
                    BooleanFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT),
                    Bcb,
                    Buffer ) ) {

        //
        // Could not read the data without waiting (cache miss).
        //

        *Bcb = NULL;
        *Buffer = NULL;
        FatRaiseStatus( IrpContext, STATUS_CANT_WAIT );
    }

    DbgDoit( IrpContext->PinCount += 1 )

    *Status = STATUS_SUCCESS;

    DebugTrace(-1, Dbg, "FatReadDirectoryFile -> VOID, *BCB = %p\n", *Bcb);

    return;
}


_Requires_lock_held_(_Global_critical_region_)
VOID
FatPrepareWriteDirectoryFile (
    IN PIRP_CONTEXT IrpContext,
    IN PDCB Dcb,
    IN VBO StartingVbo,
    IN ULONG ByteCount,
    OUT PBCB *Bcb,
    OUT PVOID *Buffer,
    IN BOOLEAN Zero,
    IN BOOLEAN Reversible,
    OUT PNTSTATUS Status
    )

/*++

Routine Description:

    This routine first looks to see if the specified range of sectors
    is already in the cache.  If so, it increments the BCB PinCount,
    sets the BCB dirty, and returns TRUE with the location of the sectors.

    The IrpContext->Flags .. Wait == TRUE/FALSE actions of this routine are identical to
    FatPrepareWriteVolumeFile() above.

Arguments:

    Dcb - Pointer to the DCB for the directory

    StartingVbo - The virtual offset of the first byte to be written

    ByteCount - Number of bytes to be written

    Bcb - Returns a pointer to the BCB which is valid until unpinned

    Buffer - Returns a pointer to the sectors, which is valid until unpinned

    Zero - Supplies TRUE if the specified range of bytes should be zeroed

    Reversible - Supplies TRUE if the specified range of modification should
        be repinned so that the operation can be reversed in a controlled
        fashion if errors are encountered.

    Status - Returns the status of the operation.

--*/

{
    LARGE_INTEGER Vbo;
    ULONG InitialAllocation = 0;
    BOOLEAN UnwindWeAllocatedDiskSpace = FALSE;
    PBCB    LocalBcb = NULL;
    PVOID   LocalBuffer = NULL;
    ULONG   InitialRequest = ByteCount;
    ULONG   MappingGranularity = PAGE_SIZE;

    PAGED_CODE();

    DebugTrace(+1, Dbg, "FatPrepareWriteDirectoryFile\n", 0);
    DebugTrace( 0, Dbg, "Dcb         = %p\n", Dcb);
    DebugTrace( 0, Dbg, "StartingVbo = %08lx\n", (ULONG)StartingVbo);
    DebugTrace( 0, Dbg, "ByteCount   = %08lx\n", ByteCount);
    DebugTrace( 0, Dbg, "Zero        = %08lx\n", Zero);

    *Bcb = NULL;
    *Buffer = NULL;

    //
    //  If we need to create a directory file and initialize the
    //  cachemap, do so.
    //

    FatOpenDirectoryFile( IrpContext, Dcb );

    //
    //  If the transfer is beyond the allocation size we need to
    //  extend the directory's allocation.  The call to
    //  AddFileAllocation will raise a condition if
    //  it runs out of disk space.  Note that the root directory
    //  cannot be extended.
    //

    Vbo.QuadPart = StartingVbo;

    try {

        if (StartingVbo + ByteCount > Dcb->Header.AllocationSize.LowPart) {

            DebugTrace(0, Dbg, "Try extending normal directory\n", 0);

            InitialAllocation = Dcb->Header.AllocationSize.LowPart;

            FatAddFileAllocation( IrpContext,
                                  Dcb,
                                  Dcb->Specific.Dcb.DirectoryFile,
                                  StartingVbo + ByteCount );

            UnwindWeAllocatedDiskSpace = TRUE;

            //
            //  Inform the cache manager of the new allocation
            //

            Dcb->Header.FileSize.LowPart =
                Dcb->Header.AllocationSize.LowPart;

            CcSetFileSizes( Dcb->Specific.Dcb.DirectoryFile,
                            (PCC_FILE_SIZES)&Dcb->Header.AllocationSize );

            //
            //  Set up the Bitmap buffer if it is not big enough already
            //

            FatCheckFreeDirentBitmap( IrpContext, Dcb );

            //
            //  The new clusters are already filled on the disk, this was done
            //  before they became part of the directory.
            //
        }

        while (ByteCount > 0) {

            ULONG BytesToPin;

            LocalBcb = NULL;

            //
            //  We must pin in terms of pages below the boundary of the initial request.
            //  Once we pass the end of the request, we are free to expand the pin size to
            //  VACB_MAPPING_GRANULARITY. This will prevent Cc from returning OBCBs
            //  and hence will prevent bugchecks when we then attempt to repin one, yet
            //  allow us to be more efficient by pinning in 256KB chunks instead of 4KB pages.
            //

            if (Vbo.QuadPart > StartingVbo + InitialRequest) {

                MappingGranularity = VACB_MAPPING_GRANULARITY;
            }

            //
            //  If the first and final byte are both described by the same page, pin
            //  the entire range. Note we pin in pages to prevent cache manager from
            //  returning OBCBs, which would result in a bugcheck on CcRepinBcb.
            //

            if ((Vbo.QuadPart / MappingGranularity) ==
                ((Vbo.QuadPart + ByteCount - 1) / MappingGranularity)) {

                BytesToPin = ByteCount;

            } else {

                BytesToPin = MappingGranularity -
                             ((ULONG)Vbo.QuadPart & (MappingGranularity - 1));
            }

            if (!CcPinRead( Dcb->Specific.Dcb.DirectoryFile,
                            &Vbo,
                            BytesToPin,
                            FatxPinFlags( IrpContext ),
                            &LocalBcb,
                            &LocalBuffer )) {

                //
                // Could not read the data without waiting (cache miss).
                //

                FatRaiseStatus( IrpContext, STATUS_CANT_WAIT );
            }

            //
            //  Update our caller with the beginning of their request.
            //

            if (*Buffer == NULL) {

                *Buffer = LocalBuffer;
                *Bcb = LocalBcb;
            }

            DbgDoit( IrpContext->PinCount += 1 )

            if (Zero) {

                //
                //  We set this guy dirty right now so that we can raise CANT_WAIT when
                //  it needs to be done.  It'd be beautiful if we could noop the read IO
                //  since we know we don't care about it.
                //

                RtlZeroMemory( LocalBuffer, BytesToPin );
                CcSetDirtyPinnedData( LocalBcb, NULL );
            }

            ByteCount -= BytesToPin;
            Vbo.QuadPart += BytesToPin;

            if (*Bcb != LocalBcb) {

                FatRepinBcb( IrpContext, LocalBcb );
                FatUnpinBcb( IrpContext, LocalBcb );
            }
        }

        //
        //  This lets us get the data pinned until we complete the request
        //  and writes the dirty bit through to the disk.
        //

        FatSetDirtyBcb( IrpContext, *Bcb, Dcb->Vcb, Reversible );

        *Status = STATUS_SUCCESS;

    } finally {

        DebugUnwind( FatPrepareWriteDirectoryFile );

        if (AbnormalTermination()) {

            //
            //  Make sure we unpin the buffers.
            //

            if (*Bcb != LocalBcb) {

                FatUnpinBcb( IrpContext, LocalBcb );
            }

            FatUnpinBcb(IrpContext, *Bcb);

            //
            //  These steps are carefully arranged - FatTruncateFileAllocation can raise.
            //  Make sure we unpin the buffer.  If FTFA raises, the effect should be benign.
            //

            if (UnwindWeAllocatedDiskSpace == TRUE) {

                //
                //  Inform the cache manager of the change.
                //

                FatTruncateFileAllocation( IrpContext, Dcb, InitialAllocation );

                Dcb->Header.FileSize.LowPart =
                    Dcb->Header.AllocationSize.LowPart;

                CcSetFileSizes( Dcb->Specific.Dcb.DirectoryFile,
                                (PCC_FILE_SIZES)&Dcb->Header.AllocationSize );
            }
        }

        DebugTrace(-1, Dbg, "FatPrepareWriteDirectoryFile -> (VOID), *Bcb = %p\n", *Bcb);
    }

    return;
}


#if DBG
BOOLEAN FatDisableParentCheck = 0;

BOOLEAN
FatIsCurrentOperationSynchedForDcbTeardown (
    IN PIRP_CONTEXT IrpContext,
    IN PDCB Dcb
    )
{
    PIRP Irp = IrpContext->OriginatingIrp;
    PIO_STACK_LOCATION Stack;
    PVCB Vcb;
    PFCB Fcb;
    PCCB Ccb;

    PFILE_OBJECT ToCheck[3];
    ULONG Index = 0;

    PAGED_CODE();

    //
    //  With the Vcb held, the close path is blocked out.  The timer of FatxMeta.c has it, and
    //  no Irp.
    //

    if (ExIsResourceAcquiredSharedLite( &Dcb->Vcb->Resource ) ||
        ExIsResourceAcquiredExclusiveLite( &Dcb->Vcb->Resource )) {

        return TRUE;
    }

    Stack = IoGetCurrentIrpStackLocation( Irp );

    //
    //  While mounting, we're OK without having to own anything.
    //

    if (Stack->MajorFunction == IRP_MJ_FILE_SYSTEM_CONTROL &&
        Stack->MinorFunction == IRP_MN_MOUNT_VOLUME) {

        return TRUE;
    }

    //
    //  Accept this assertion at face value.  It comes from GetDirentForFcbOrDcb,
    //  and is reliable.
    //

    if (FlagOn( IrpContext->Flags, IRP_CONTEXT_FLAG_PARENT_BY_CHILD )) {

        return TRUE;
    }

    //
    //  Determine which fileobjects are around on this operation.
    //

    if (Stack->MajorFunction == IRP_MJ_SET_INFORMATION &&
        Stack->Parameters.SetFile.FileObject) {

        ToCheck[Index++] = Stack->Parameters.SetFile.FileObject;
    }

    if (Stack->FileObject) {

        ToCheck[Index++] = Stack->FileObject;
    }

    ToCheck[Index] = NULL;

    //
    //  If the fileobjects we have are for this dcb or a child of it, we are
    //  also guaranteed that this dcb isn't going anywhere (even without
    //  the Vcb).
    //

    for (Index = 0; ToCheck[Index] != NULL; Index++) {

        (VOID) FatDecodeFileObject( ToCheck[Index], &Vcb, &Fcb, &Ccb );

        while ( Fcb ) {

            if (Fcb == Dcb) {

                return TRUE;
            }

            Fcb = Fcb->ParentDcb;
        }
    }

    return FatDisableParentCheck;
}
#endif // DBG

_Requires_lock_held_(_Global_critical_region_)
VOID
FatOpenDirectoryFile (
    IN PIRP_CONTEXT IrpContext,
    IN PDCB Dcb
    )

/*++

Routine Description:

    This routine opens a new directory file if one is not already open.

Arguments:

    Dcb - Pointer to the DCB for the directory

Return Value:

    None.

--*/

{
    PAGED_CODE();

    DebugTrace(+1, Dbg, "FatOpenDirectoryFile\n", 0);
    DebugTrace( 0, Dbg, "Dcb = %p\n", Dcb);

    //
    //  If we don't have some hold on this Dcb (there are several ways), there is nothing
    //  to prevent child files from closing and tearing this branch of the tree down in the
    //  midst of our slapping this reference onto it.
    //
    //  I really wish we had a proper Fcb synchronization model (like CDFS/UDFS/NTFS).
    //

    NT_ASSERT( FatIsCurrentOperationSynchedForDcbTeardown( IrpContext, Dcb ));

    //
    //  If we haven't yet set the correct AllocationSize, do so.
    //

    if (Dcb->Header.AllocationSize.QuadPart == FCB_LOOKUP_ALLOCATIONSIZE_HINT) {

        FatLookupFileAllocationSize( IrpContext, Dcb );

        Dcb->Header.FileSize.LowPart =
        Dcb->Header.AllocationSize.LowPart;
    }

    //
    //  Setup the Bitmap buffer if it is not big enough already
    //

    FatCheckFreeDirentBitmap( IrpContext, Dcb );

    //
    //  Check if we need to create a directory file.
    //
    //  We first do a spot check and then synchronize and check again.
    //

    if (Dcb->Specific.Dcb.DirectoryFile == NULL) {

        PFILE_OBJECT DirectoryFileObject = NULL;

        if (FatxMetaStale( IrpContext, Dcb )) { FatNormalizeAndRaiseStatus( IrpContext, STATUS_IO_DEVICE_ERROR ); }

        FatAcquireDirectoryFileMutex( Dcb->Vcb );

        try {

            if (Dcb->Specific.Dcb.DirectoryFile == NULL) {

                PDEVICE_OBJECT RealDevice;

                //
                //  Create the special file object for the directory file, and set
                //  up its pointers back to the Dcb and the section object pointer.
                //  Note that setting the DirectoryFile pointer in the Dcb has
                //  to be the last thing done.
                //
                //  Preallocate a close context since we have no Ccb for this object.
                //

                RealDevice = Dcb->Vcb->CurrentDevice;

                DirectoryFileObject = IoCreateStreamFileObject( NULL, RealDevice );
                FatPreallocateCloseContext( Dcb->Vcb);

                FatSetFileObject( DirectoryFileObject,
                                  DirectoryFile,
                                  Dcb,
                                  NULL );

                //
                //  Remember this internal open.
                //

                InterlockedIncrement( (LONG*)&(Dcb->Vcb->InternalOpenCount) );

                //
                //  If this is the root directory, it is also a residual open.
                //

                if (NodeType( Dcb ) == FAT_NTC_ROOT_DCB) {

                    InterlockedIncrement( (LONG*)&(Dcb->Vcb->ResidualOpenCount) );
                }

                DirectoryFileObject->SectionObjectPointer = &Dcb->NonPaged->SectionObjectPointers;

                DirectoryFileObject->ReadAccess = TRUE;
                DirectoryFileObject->WriteAccess = TRUE;
                DirectoryFileObject->DeleteAccess = TRUE;

                InterlockedIncrement( (LONG*)&Dcb->Specific.Dcb.DirectoryFileOpenCount );

                Dcb->Specific.Dcb.DirectoryFile = DirectoryFileObject;

                //
                //  Indicate we're happy with the fileobject now.
                //

                DirectoryFileObject = NULL;
            }

        } finally {

            FatReleaseDirectoryFileMutex( Dcb->Vcb );

            //
            //  Rip the object up if we couldn't get the close context.
            //

            if (DirectoryFileObject) {

                ObDereferenceObject( DirectoryFileObject );
            }
        }
    }

    //
    //  Finally check if we need to initialize the Cache Map for the
    //  directory file.  The size of the section we are going to map
    //  the current allocation size for the directory.  Note that the
    //  cache manager will provide syncronization for us.
    //

    if ( Dcb->Specific.Dcb.DirectoryFile->PrivateCacheMap == NULL ) {

        Dcb->Header.ValidDataLength = FatMaxLarge;
        Dcb->ValidDataToDisk = MAXULONG;

        FatInitializeCacheMap( Dcb->Specific.Dcb.DirectoryFile,
                               (PCC_FILE_SIZES)&Dcb->Header.AllocationSize,
                               TRUE,
                               &FatData.CacheManagerNoOpCallbacks,
                               Dcb );
    }

    DebugTrace(-1, Dbg, "FatOpenDirectoryFile -> VOID\n", 0);

    return;
}








_Requires_lock_held_(_Global_critical_region_)
VOID
FatSetDirtyBcb (
    IN PIRP_CONTEXT IrpContext,
    IN PBCB Bcb,
    IN PVCB Vcb OPTIONAL,
    IN BOOLEAN Reversible
    )

/*++

Routine Description:

    This routine saves a reference to the bcb in the irp context and
    sets the bcb dirty.  This will have the affect of keeping the page in
    memory until we complete the request

    In addition, a DPC is set to fire in 5 seconds (or if one is pending,
    pushed back 5 seconds) to mark the volume clean.

Arguments:

    Bcb - Supplies the Bcb being set dirty

    Vcb - Supplies the volume being marked dirty

    Reversible - Supplies TRUE if the specified range of bcb should be repinned
        so that the changes can be reversed in a controlled fashion if errors
        are encountered.

Return Value:

    None.

--*/

{
    DebugTrace(+1, Dbg, "FatSetDirtyBcb\n", 0 );
    DebugTrace( 0, Dbg, "IrpContext = %p\n", IrpContext );
    DebugTrace( 0, Dbg, "Bcb        = %p\n", Bcb );
    DebugTrace( 0, Dbg, "Vcb        = %p\n", Vcb );

    if (FATX_READ_ONLY) { FatRaiseStatus( IrpContext, STATUS_MEDIA_WRITE_PROTECTED ); }

    //
    //  Repin the bcb as required
    //

    if (Reversible) {

        FatRepinBcb( IrpContext, Bcb );
    }

    //
    //  Set the bcb dirty
    //

    CcSetDirtyPinnedData( Bcb, NULL );

    FatxMetaDirectory( IrpContext, Bcb );

    //
    //  If volume dirtying isn't disabled for this operation (for
    //  instance, when we're changing the dirty state), set the
    //  volume dirty if we were given a Vcb that we want to perform
    //  clean volume processing on, and return.
    //
    //  The dirty state only exists in memory on FATX.
    //

    if ( !FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_DISABLE_DIRTY) &&
         ARGUMENT_PRESENT(Vcb)) {

        KIRQL SavedIrql;

        BOOLEAN SetTimer;

        LARGE_INTEGER TimeSincePreviousCall;
        LARGE_INTEGER CurrentTime;

        //
        //  "Borrow" the irp context spinlock.
        //

        KeQuerySystemTime( &CurrentTime );

        KeAcquireSpinLock( &FatData.GeneralSpinLock, &SavedIrql );

        TimeSincePreviousCall.QuadPart =
                CurrentTime.QuadPart - Vcb->LastFatMarkVolumeDirtyCall.QuadPart;

        //
        //  If more than one second has elapsed since the prior call
        //  to here, bump the timer up again and see if we need to
        //  physically mark the volume dirty.
        //

        if ( (TimeSincePreviousCall.HighPart != 0) ||
             (TimeSincePreviousCall.LowPart > (1000 * 1000 * 10)) ) {

            SetTimer = TRUE;

        } else {

            SetTimer = FALSE;
        }

        KeReleaseSpinLock( &FatData.GeneralSpinLock, SavedIrql );

        if ( SetTimer ) {

            LARGE_INTEGER CleanVolumeTimer;

            //
            //  We use a shorter volume clean timer for hot plug volumes.
            //

            CleanVolumeTimer.QuadPart = FlagOn( Vcb->VcbState, VCB_STATE_FLAG_DEFERRED_FLUSH)
                                           ? (LONG)-1500*1000*10
                                           : (LONG)-8*1000*1000*10;

            (VOID)KeCancelTimer( &Vcb->CleanVolumeTimer );
            (VOID)KeRemoveQueueDpc( &Vcb->CleanVolumeDpc );

            //
            //  We have now synchronized with anybody clearing the dirty
            //  flag, so we can now see if we really have to actually write
            //  out the physical bit.
            //

            if ( !FlagOn(Vcb->VcbState, VCB_STATE_FLAG_VOLUME_DIRTY) ) {

                //
                //  We want to really mark the volume dirty now.
                //

                if (!FlagOn(Vcb->VcbState, VCB_STATE_FLAG_MOUNTED_DIRTY)) {

                    FatMarkVolume( IrpContext, Vcb, VolumeDirty );
                }

                SetFlag( Vcb->VcbState, VCB_STATE_FLAG_VOLUME_DIRTY );

                //
                //  Lock the volume if it is removable.
                //

                if (FlagOn( Vcb->VcbState, VCB_STATE_FLAG_REMOVABLE_MEDIA)) {

                    FatToggleMediaEjectDisable( IrpContext, Vcb, TRUE );
                }
            }

            KeAcquireSpinLock( &FatData.GeneralSpinLock, &SavedIrql );

            KeQuerySystemTime( &Vcb->LastFatMarkVolumeDirtyCall );

            KeReleaseSpinLock( &FatData.GeneralSpinLock, SavedIrql );

            KeSetTimer( &Vcb->CleanVolumeTimer,
                        CleanVolumeTimer,
                        &Vcb->CleanVolumeDpc );
        }
    }

    DebugTrace(-1, Dbg, "FatSetDirtyBcb -> VOID\n", 0 );
}


VOID
FatRepinBcb (
    IN PIRP_CONTEXT IrpContext,
    IN PBCB Bcb
    )

/*++

Routine Description:

    This routine saves a reference to the bcb in the irp context. This will
    have the affect of keeping the page in memory until we complete the
    request

Arguments:

    Bcb - Supplies the Bcb being referenced

Return Value:

    None.

--*/

{
    PREPINNED_BCBS Repinned;
    ULONG i;

    PAGED_CODE();

    DebugTrace(+1, Dbg, "FatRepinBcb\n", 0 );
    DebugTrace( 0, Dbg, "IrpContext = %p\n", IrpContext );
    DebugTrace( 0, Dbg, "Bcb        = %p\n", Bcb );

    //
    //  The algorithm is to search the list of repinned records until
    //  we either find a match for the bcb or we find a null slot.
    //

    Repinned = &IrpContext->Repinned;

    while (TRUE) {

        //
        //  For every entry in the repinned record check if the bcb's
        //  match or if the entry is null.  If the bcb's match then
        //  we've done because we've already repinned this bcb, if
        //  the entry is null then we know, because it's densely packed,
        //  that the bcb is not in the list so add it to the repinned
        //  record and repin it.
        //

        for (i = 0; i < REPINNED_BCBS_ARRAY_SIZE; i += 1) {

            if (Repinned->Bcb[i] == Bcb) {

                DebugTrace(-1, Dbg, "FatRepinBcb -> VOID\n", 0 );
                return;
            }

            if (Repinned->Bcb[i] == NULL) {

                Repinned->Bcb[i] = Bcb;
                CcRepinBcb( Bcb );

                DebugTrace(-1, Dbg, "FatRepinBcb -> VOID\n", 0 );
                return;
            }
        }

        //
        //  We finished checking one repinned record so now locate the next
        //  repinned record,  If there isn't one then allocate and zero out
        //  a new one.
        //

        if (Repinned->Next == NULL) {

            Repinned->Next = FsRtlAllocatePoolWithTag( PagedPool,
                                                       sizeof(REPINNED_BCBS),
                                                       TAG_REPINNED_BCB );

            RtlZeroMemory( Repinned->Next, sizeof(REPINNED_BCBS) );
        }

        Repinned = Repinned->Next;
    }
}


//
//  Internal support routine: one synchronous request to the disk.
//

NTSTATUS
FatxReadWrite (
    IN PVCB Vcb,
    IN UCHAR Major,
    IN LBO Lbo,
    IN PVOID Buffer OPTIONAL,
    IN ULONG Length
    )
{
    PIRP Irp;
    KEVENT Event;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    LARGE_INTEGER Offset;

    Offset.QuadPart = Lbo;
    KeInitializeEvent( &Event, NotificationEvent, FALSE );

    Irp = IoBuildSynchronousFsdRequest( Major,
                                        Vcb->TargetDeviceObject,
                                        Length ? Buffer : NULL,
                                        Length,
                                        Length ? &Offset : NULL,
                                        &Event,
                                        &Iosb );

    if (Irp == NULL) { return STATUS_INSUFFICIENT_RESOURCES; }

    //
    //  As for every other request, the disk refuses when the volume has to be
    //  verified, except for the verification itself.
    //

    if (Vcb->VerifyThread == KeGetCurrentThread()) { SetFlag( IoGetNextIrpStackLocation( Irp )->Flags, SL_OVERRIDE_VERIFY_VOLUME ); }

    Status = IoCallDriver( Vcb->TargetDeviceObject, Irp );

    if (Status == STATUS_PENDING) {

        (VOID)KeWaitForSingleObject( &Event, Executive, KernelMode, FALSE, NULL );
        Status = Iosb.Status;
    }

    //
    //  Not all devices have a cache to flush.
    //

    if ((Major == IRP_MJ_FLUSH_BUFFERS) && ((Status == STATUS_INVALID_DEVICE_REQUEST) || (Status == STATUS_NOT_SUPPORTED))) { Status = STATUS_SUCCESS; }

    //
    //  Without memory nothing was sent, so the disk has lost nothing.
    //

    if ((Major != IRP_MJ_READ) && !NT_SUCCESS( Status ) && (Status != STATUS_VERIFY_REQUIRED) && (Status != STATUS_INSUFFICIENT_RESOURCES)) { FatxRefused( Vcb ); }

    return Status;
}


//
//  A write, or with a Length of zero a flush of the write cache of the disk.
//

NTSTATUS
FatxDiskRequest (
    IN PVCB Vcb,
    IN PVOID Buffer OPTIONAL,
    IN ULONG Length,
    IN LBO Lbo
    )
{
    return FatxReadWrite( Vcb, Length ? IRP_MJ_WRITE : IRP_MJ_FLUSH_BUFFERS, Lbo, Buffer, Length );
}


VOID
FatxNoteWriteError (
    IN PVCB Vcb,
    IN PNON_PAGED_FCB NonPaged OPTIONAL,
    IN PIRP Irp,
    IN NTSTATUS Status
    )

/*++

Routine Description:

    This routine remembers a write that has failed.  When it was the lazy
    writer's, the cache manager may give up the data, and nothing is left to
    flush: FlushFileBuffers would then return a success for data that is not on
    the disk.  When Windows writes the same bytes again, they are forgotten here:
    see FatxNotMissing.

    Called at any IRQL up to dispatch, NonPaged is given for the paging writes of
    a file only.

--*/

{
    BOOLEAN Refused = TRUE;

    switch (Status) {

    case STATUS_NO_SUCH_DEVICE:
    case STATUS_DEVICE_NOT_CONNECTED:
    case STATUS_DEVICE_REMOVED:

        Vcb->FatxDeviceGone = TRUE;
        break;

    //
    //  The cache manager tries these again.
    //

    case STATUS_VERIFY_REQUIRED:
    case STATUS_CANT_WAIT:
    case STATUS_FILE_LOCK_CONFLICT:
    case STATUS_INSUFFICIENT_RESOURCES:

        return;

    //
    //  These don't come from the disk.
    //

    case STATUS_DISK_FULL:
    case STATUS_ACCESS_DENIED:
    case STATUS_INVALID_PARAMETER:
    case STATUS_END_OF_FILE:
    case STATUS_FILE_CLOSED:
    case STATUS_FILE_INVALID:
    case STATUS_FILE_TOO_LARGE:
    case STATUS_INVALID_USER_BUFFER:
    case STATUS_VOLUME_DISMOUNTED:
    case STATUS_CANCELLED:

        Refused = FALSE;
        break;
    }

    if (Refused) { FatxRefused( Vcb ); }

    if (NonPaged != NULL) { FatxNoteMissing( NonPaged, Irp, Status ); }
}


VOID
FatxNoteMissing (
    IN PNON_PAGED_FCB NonPaged,
    IN PIRP Irp,
    IN NTSTATUS Status
    )

/*++

Routine Description:

    This routine remembers which bytes of a file a paging write has not put on
    the disk.  Called at any IRQL up to dispatch.

    An error of the disk is kept rather than a lack of memory.

--*/

{
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation( Irp );
    ULONG First = IrpSp->Parameters.Write.ByteOffset.LowPart;
    ULONG Last = First + IrpSp->Parameters.Write.Length - 1;
    ULONG Index;
    KIRQL Irql;

    if (Last < First) { Last = MAXULONG; }

    KeAcquireSpinLock( &NonPaged->FatxMissingLock, &Irql );

    for (Index = 0; Index < min( NonPaged->FatxMissingCount, FATX_MISSING ); Index += 1) {

        //
        //  One piece with what it touches.  Two pieces can then overlap: nothing
        //  is wrong with that.
        //

        if ((First <= NonPaged->FatxMissing[Index].Last || First - 1 == NonPaged->FatxMissing[Index].Last) &&
            (Last >= NonPaged->FatxMissing[Index].First || Last + 1 == NonPaged->FatxMissing[Index].First)) {

            NonPaged->FatxMissing[Index].First = min( First, NonPaged->FatxMissing[Index].First );
            NonPaged->FatxMissing[Index].Last = max( Last, NonPaged->FatxMissing[Index].Last );
            break;
        }
    }

    if (Index == NonPaged->FatxMissingCount) {

        if (Index < FATX_MISSING) {

            NonPaged->FatxMissing[Index].First = First;
            NonPaged->FatxMissing[Index].Last = Last;
        }

        NonPaged->FatxMissingCount += 1;

    } else if (Index == FATX_MISSING) {

        NonPaged->FatxMissingCount = FATX_MISSING + 1;
    }

    if ((Status != STATUS_INSUFFICIENT_RESOURCES) || (NonPaged->FatxWriteError == STATUS_SUCCESS)) {

        NonPaged->FatxWriteError = Status;
    }

    KeReleaseSpinLock( &NonPaged->FatxMissingLock, Irql );
}


VOID
FatxNotMissing (
    IN PNON_PAGED_FCB NonPaged,
    IN ULONG First,
    IN ULONG Last
    )

/*++

Routine Description:

    This routine is called when these bytes of a file are on the disk, or are no
    longer in the file.  Called at any IRQL up to dispatch.

--*/

{
    ULONG Index;
    KIRQL Irql;

    if ((NonPaged->FatxWriteError == STATUS_SUCCESS) || (Last < First)) { return; }

    KeAcquireSpinLock( &NonPaged->FatxMissingLock, &Irql );

    for (Index = 0; (NonPaged->FatxMissingCount <= FATX_MISSING) && (Index < NonPaged->FatxMissingCount); ) {

        ULONG From = NonPaged->FatxMissing[Index].First;
        ULONG To = NonPaged->FatxMissing[Index].Last;

        if ((First <= From) && (Last >= To)) {

            NonPaged->FatxMissingCount -= 1;
            NonPaged->FatxMissing[Index] = NonPaged->FatxMissing[NonPaged->FatxMissingCount];
            continue;
        }

        if ((First <= From) && (Last >= From)) {

            NonPaged->FatxMissing[Index].First = Last + 1;

        } else if ((First <= To) && (Last >= To)) {

            NonPaged->FatxMissing[Index].Last = First - 1;

        } else if ((First > From) && (Last < To)) {

            //
            //  The middle: two pieces are left.  The second one holds nothing of
            //  these bytes, so it can be looked at again.
            //

            NonPaged->FatxMissing[Index].Last = First - 1;

            if (NonPaged->FatxMissingCount < FATX_MISSING) {

                NonPaged->FatxMissing[NonPaged->FatxMissingCount].First = Last + 1;
                NonPaged->FatxMissing[NonPaged->FatxMissingCount].Last = To;
            }

            NonPaged->FatxMissingCount += 1;
        }

        Index += 1;
    }

    if (NonPaged->FatxMissingCount == 0) { NonPaged->FatxWriteError = STATUS_SUCCESS; }

    KeReleaseSpinLock( &NonPaged->FatxMissingLock, Irql );
}


NTSTATUS
FatxTakeMissing (
    IN PNON_PAGED_FCB NonPaged
    )

/*++

Routine Description:

    This routine returns the error to tell for the bytes of a file that are not
    on the disk, and forgets it: it is told once.

--*/

{
    NTSTATUS Status;
    KIRQL Irql;

    KeAcquireSpinLock( &NonPaged->FatxMissingLock, &Irql );

    Status = NonPaged->FatxWriteError;
    NonPaged->FatxWriteError = STATUS_SUCCESS;
    NonPaged->FatxMissingCount = 0;

    KeReleaseSpinLock( &NonPaged->FatxMissingLock, Irql );

    return (Status == STATUS_INSUFFICIENT_RESOURCES) ? STATUS_IO_DEVICE_ERROR : Status;
}


NTSTATUS
FatxMissingIn (
    IN PNON_PAGED_FCB NonPaged,
    IN ULONG First,
    IN ULONG Last
    )

/*++

Routine Description:

    This routine returns an error if the disk has refused some of these bytes of
    a file and has not received them since: CcFlushCache then returns a success
    when the lazy writer has given the page up, and the disk still has the old
    content.  Nothing is forgotten here: the next FlushFileBuffers tells it too.

--*/

{
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Index;
    KIRQL Irql;

    if ((NonPaged->FatxWriteError == STATUS_SUCCESS) || (Last < First)) { return STATUS_SUCCESS; }

    KeAcquireSpinLock( &NonPaged->FatxMissingLock, &Irql );

    if (NonPaged->FatxMissingCount > FATX_MISSING) { Status = NonPaged->FatxWriteError; }

    for (Index = 0; Index < min( NonPaged->FatxMissingCount, FATX_MISSING ); Index += 1) {

        if ((First <= NonPaged->FatxMissing[Index].Last) && (Last >= NonPaged->FatxMissing[Index].First)) {

            Status = NonPaged->FatxWriteError;
        }
    }

    KeReleaseSpinLock( &NonPaged->FatxMissingLock, Irql );

    return (Status == STATUS_INSUFFICIENT_RESOURCES) ? STATUS_IO_DEVICE_ERROR : Status;
}


VOID
FatxTellMissing (
    IN PFCB Fcb
    )

/*++

Routine Description:

    This routine is called when nothing is left to flush in a file, or when it
    leaves memory.  If pages were refused for lack of memory and have not come
    back, Windows has dropped them: this tells it, once.  For an error of the
    disk, Windows does.

    The next FlushFileBuffers still returns the error.

--*/

{
    if (InterlockedCompareExchange( &Fcb->NonPaged->FatxWriteError, STATUS_IO_DEVICE_ERROR, STATUS_INSUFFICIENT_RESOURCES ) == STATUS_INSUFFICIENT_RESOURCES) {

        FatxReportLost( Fcb->Vcb, Fcb, STATUS_IO_DEVICE_ERROR );
    }
}


NTSTATUS
FatxCheckDevice (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine returns an error if a write has failed because the device was
    gone, and it still is.  A program then learns at once that its data can't
    reach the disk.

--*/

{
    PVOID Buffer;
    NTSTATUS Status;

    PAGED_CODE();

    if (!Vcb->FatxDeviceGone) { return STATUS_SUCCESS; }

    Buffer = FsRtlAllocatePoolWithTag( NonPagedPoolNxCacheAligned, PAGE_SIZE, TAG_IO_BUFFER );
    Status = FatxReadWrite( Vcb, IRP_MJ_READ, 0, Buffer, PAGE_SIZE );
    ExFreePool( Buffer );

    if (NT_SUCCESS( Status )) { Vcb->FatxDeviceGone = FALSE; }

    return Status;
}


//
//  Internal support routine: releases a Bcb that FatSetDirtyBcb has repinned.  A
//  checkpoint can have written its page between FatSetDirtyBcb and the
//  modification, so it is noted again.
//

static
NTSTATUS
Unpin (
    IN PIRP_CONTEXT IrpContext,
    IN PBCB Bcb,
    IN NTSTATUS Status
    )
{
    IO_STATUS_BLOCK Iosb;

    try {

        FatxMetaDirectory( IrpContext, Bcb );

    } except( FsRtlIsNtstatusExpected( GetExceptionCode() ) ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH ) {

        if (NT_SUCCESS( Status )) { Status = GetExceptionCode(); }
        FatResetExceptionState( IrpContext );
    }

    CcUnpinRepinnedBcb( Bcb, FALSE, &Iosb );
    return Status;
}


VOID
FatxWriteBarrier (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine returns when all the metadata that was modified, and everything
    that was written before, is on the disk and not only in its write cache.  It
    raises if this is not possible.  The caller must be at a point where what it
    has done so far is valid.

    FatxMeta.c keeps the volume valid by itself.  This is for what it can't
    know: a new dirent of a moved file must be on the disk before the old one
    is deleted.

--*/

{
    PREPINNED_BCBS Repinned;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG i;

    PAGED_CODE();

    Repinned = &IrpContext->Repinned;

    while (Repinned != NULL) {

        PREPINNED_BCBS Next = Repinned->Next;

        for (i = 0; i < REPINNED_BCBS_ARRAY_SIZE; i += 1) {

            if (Repinned->Bcb[i] != NULL) {

                Status = Unpin( IrpContext, Repinned->Bcb[i], Status );
                Repinned->Bcb[i] = NULL;
            }
        }

        if (Repinned != &IrpContext->Repinned) { ExFreePool( Repinned ); }

        Repinned = Next;
    }

    IrpContext->Repinned.Next = NULL;

    if (NT_SUCCESS( Status )) { Status = FatxMetaCheckpoint( IrpContext, Vcb ); }
    if (NT_SUCCESS( Status )) { Status = FatxMetaFlushDisk( IrpContext, Vcb ); }

    if (!NT_SUCCESS( Status )) { FatNormalizeAndRaiseStatus( IrpContext, FatxNotAgain( Status )); }
}


VOID
FatxInitializeDirectoryClusters (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb,
    IN PLARGE_MCB Mcb
    )

/*++

Routine Description:

    This routine fills clusters with 0xff, the value of a dirent that was never
    used.  They must not be part of a directory yet, nothing of them is in the
    cache.

--*/

{
    PVOID Buffer;
    NTSTATUS Status = STATUS_SUCCESS;
    VBO Vbo;
    LBO Lbo;
    ULONG ByteCount;
    ULONG Length;
    ULONG Index;
    BOOLEAN Remembered = TRUE;

    PAGED_CODE();

    Buffer = FsRtlAllocatePoolWithTag( NonPagedPoolNx, PAGE_SIZE, TAG_DIRENT );
    RtlFillMemory( Buffer, PAGE_SIZE, 0xff );

    for (Index = 0;
         NT_SUCCESS( Status ) && FatGetNextMcbEntry( Vcb, Mcb, Index, &Vbo, &Lbo, &ByteCount );
         Index += 1) {

        for (; (ByteCount != 0) && NT_SUCCESS( Status ); ByteCount -= Length, Lbo += Length) {

            Length = min( ByteCount, PAGE_SIZE );

            //
            //  With the lock, no flush comes between the two.
            //

            FatxMetaLock( Vcb );
            Remembered &= FatxMetaRemember( Vcb, Lbo, Buffer, Length );
            Status = FatxMediumChanged( Vcb ) ? STATUS_VERIFY_REQUIRED : FatxDiskRequest( Vcb, Buffer, Length, Lbo );
            if (NT_SUCCESS( Status )) { FatxMetaAccepted( Vcb, Lbo, Length ); }
            FatxMetaUnlock( Vcb );
        }
    }

    ExFreePool( Buffer );

    FatxMetaUnflushed( Vcb );

    if (NT_SUCCESS( Status ) && !Remembered) { Status = FatxMetaFlushDisk( IrpContext, Vcb ); }

    if (!NT_SUCCESS( Status )) { FatNormalizeAndRaiseStatus( IrpContext, FatxNotAgain( Status )); }
}


VOID
FatUnpinRepinnedBcbs (
    IN PIRP_CONTEXT IrpContext
    )

/*++

Routine Description:

    This routine frees all of the repinned bcbs, stored in an IRP context.

Arguments:

Return Value:

    None.

--*/

{
    PREPINNED_BCBS Repinned;
    PVCB Vcb = IrpContext->Vcb;
    NTSTATUS Status = STATUS_SUCCESS;
    BOOLEAN Modified = FALSE;
    ULONG i;

    PAGED_CODE();

    DebugTrace(+1, Dbg, "FatUnpinRepinnedBcbs\n", 0 );
    DebugTrace( 0, Dbg, "IrpContext = %p\n", IrpContext );

    Repinned = &IrpContext->Repinned;

    while (Repinned != NULL) {

        PREPINNED_BCBS Next = Repinned->Next;

        for (i = 0; i < REPINNED_BCBS_ARRAY_SIZE; i += 1) {

            if (Repinned->Bcb[i] != NULL) {

                Modified = TRUE;
                Status = Unpin( IrpContext, Repinned->Bcb[i], Status );
                Repinned->Bcb[i] = NULL;
            }
        }

        if (Repinned != &IrpContext->Repinned) { ExFreePool( Repinned ); }

        Repinned = Next;
    }

    IrpContext->Repinned.Next = NULL;

    //
    //  With the policy "quick removal", or for a file that is write-through, the
    //  metadata goes to the disk before the request completes.  Otherwise the
    //  timer of FatxMeta.c writes it.
    //

    if (Modified && (Vcb != NULL) && !FlagOn( IrpContext->Flags, IRP_CONTEXT_FLAG_DISABLE_WRITE_THROUGH ) &&
        (FlagOn( Vcb->VcbState, VCB_STATE_FLAG_DEFERRED_FLUSH | VCB_STATE_FLAG_SHUTDOWN ) || FlagOn( IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_THROUGH ) || FatxMetaFull( Vcb ))) {

        NTSTATUS Written = FatxMetaCheckpoint( IrpContext, Vcb );

        //
        //  A program that wants its writes on the disk also wants the size and the
        //  clusters there, and the disk can have them in its own cache only.
        //

        if (NT_SUCCESS( Written ) && (IrpContext->MajorFunction == IRP_MJ_WRITE) && FlagOn( IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_THROUGH )) {

            Written = FatxMetaFlushDisk( IrpContext, Vcb );
        }

        //
        //  When the medium may have been changed, the timer has it verified, and
        //  then writes this or tells the user that it is lost.  Without memory it
        //  writes it later too.
        //

        if (((Written == STATUS_VERIFY_REQUIRED) || (Written == STATUS_INSUFFICIENT_RESOURCES)) && !FlagOn( IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_THROUGH )) { Written = STATUS_SUCCESS; }

        if (NT_SUCCESS( Status )) { Status = FatxNotAgain( Written ); }
    }

    //
    //  What could not be written stays noted, and the next checkpoint tries it
    //  again, but the caller must know it.
    //

    if (!NT_SUCCESS( Status ) && !FlagOn( IrpContext->Flags, IRP_CONTEXT_FLAG_DISABLE_RAISE )) {

        if (IrpContext->OriginatingIrp) {

            IrpContext->OriginatingIrp->IoStatus.Status = Status;
            IrpContext->OriginatingIrp->IoStatus.Information = 0;
        }

        FatNormalizeAndRaiseStatus( IrpContext, Status );
    }

    DebugTrace(-1, Dbg, "FatUnpinRepinnedBcbs -> VOID\n", 0 );
}


FINISHED
FatZeroData (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb,
    IN PFILE_OBJECT FileObject,
    IN ULONG StartingZero,
    IN ULONG ByteCount
    )

/*++

    **** Temporary function - Remove when CcZeroData is capable of handling
    non sector aligned requests.

--*/
{
    LARGE_INTEGER ZeroStart = {0,0};
    LARGE_INTEGER BeyondZeroEnd = {0,0};

    ULONG SectorSize;

    BOOLEAN Finished;

    PAGED_CODE();

    SectorSize = (ULONG)Vcb->Bpb.BytesPerSector;

    ZeroStart.LowPart = (StartingZero + (SectorSize - 1)) & ~(SectorSize - 1);

    //
    //  Detect overflow if we were asked to zero in the last sector of the file,
    //  which must be "zeroed" already (or we're in trouble).
    //

    if (StartingZero != 0 && ZeroStart.LowPart == 0) {

        return TRUE;
    }

    //
    //  Note that BeyondZeroEnd can take the value 4gb.
    //

    BeyondZeroEnd.QuadPart = ((ULONGLONG) StartingZero + ByteCount + (SectorSize - 1))
                             & (~((LONGLONG) SectorSize - 1));

    //
    //  If we were called to just zero part of a sector we are in trouble.
    //

    if ( ZeroStart.QuadPart == BeyondZeroEnd.QuadPart ) {

        return TRUE;
    }

    Finished = CcZeroData( FileObject,
                           &ZeroStart,
                           &BeyondZeroEnd,
                           BooleanFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT) );

    return Finished;
}

BOOLEAN
FatxPurge (
    IN PSECTION_OBJECT_POINTERS Section,
    IN PVCB Vcb OPTIONAL,
    IN OUT PULONG Left
    )

/*++

Routine Description:

    This routine removes a whole file from the memory.  CcPurgeCacheSection without
    an offset was seen to wait without end, with our locks, for a page that Windows
    still had after the disk was unplugged.  With an offset it returns at once.

Arguments:

    Vcb - Supplied when the Fcb can go away with its last page: see
        VCB_STATE_FLAG_DELETED_FCB, that the caller has cleared.

    Left - The milliseconds that the caller still can wait, for all its files.

Return Value:

    BOOLEAN - FALSE if something is still in memory, for example because a program
        has mapped the file.

--*/

{
    LARGE_INTEGER Offset;
    LARGE_INTEGER Time;

    PAGED_CODE();

    for (Offset.QuadPart = 0; Offset.HighPart == 0; Offset.QuadPart += 0x40000000) {

        if (Section->DataSectionObject == NULL) { break; }

        while (!CcPurgeCacheSection( Section, &Offset, 0x40000000, FALSE )) {

            if ((ARGUMENT_PRESENT( Vcb ) && FlagOn( Vcb->VcbState, VCB_STATE_FLAG_DELETED_FCB ))) { return TRUE; }

            if ((*Left == 0) || !MmCanFileBeTruncated( Section, &FatLargeZero )) { return FALSE; }

            Time.QuadPart = -10 * 1000 * 10;
            (VOID)KeDelayExecutionThread( KernelMode, FALSE, &Time );
            *Left -= min( *Left, 10 );
        }

        if ((ARGUMENT_PRESENT( Vcb ) && FlagOn( Vcb->VcbState, VCB_STATE_FLAG_DELETED_FCB ))) { break; }
    }

    return TRUE;
}


VOID
FatxPurgeTail (
    IN PFCB Fcb,
    IN ULONG From,
    IN ULONG End,
    IN ULONG Wait
    )

/*++

Routine Description:

    This routine removes from the memory what a file had after From, once it was
    cut there.  Windows refuses while it still holds one of these pages, for a
    write or a read that has just ended, and then the old content would come back
    when the file grows again.  So this tries again for a while.  If it isn't
    enough, FatxStale remembers it: the file can't grow before the pages are gone.

    The page of From is written first.  If a program has mapped it, it has to
    stay: FatxZeroTail does its end.

Arguments:

    End - Supplies the end of what the file had

    Wait - Supplies for how many milliseconds this tries again, at most

--*/

{
    PSECTION_OBJECT_POINTERS Section = &Fcb->NonPaged->SectionObjectPointers;
    LARGE_INTEGER Offset;
    LARGE_INTEGER Time;
    IO_STATUS_BLOCK Iosb;
    BOOLEAN Good;

    PAGED_CODE();

    End = max( End, Fcb->FatxStale );
    Fcb->FatxCutTime = KeQueryInterruptTime();
    Time.QuadPart = -10 * 1000 * 10;

    for (;;) {

        Good = TRUE;

        if (Section->DataSectionObject == NULL) { break; }

        Offset.QuadPart = From & ~(PAGE_SIZE - 1);

        if (Offset.LowPart != From) {

            CcCoherencyFlushAndPurgeCache( Section, &Offset, PAGE_SIZE, &Iosb, 0 );
            Good = (BOOLEAN)((Iosb.Status == STATUS_SUCCESS) || !MmCanFileBeTruncated( Section, &Offset ));
            Offset.QuadPart += PAGE_SIZE;
        }

        for (; Good && (Offset.QuadPart < End); Offset.QuadPart += 0x40000000) {

            Good = CcPurgeCacheSection( Section, &Offset, (ULONG)min( End - Offset.QuadPart, 0x40000000 ), FALSE );
        }

        if (Good || (Wait == 0)) { break; }

        (VOID)KeDelayExecutionThread( KernelMode, FALSE, &Time );
        Wait -= min( Wait, 10 );
    }

    Fcb->FatxStale = Good ? 0 : End;
}


//
//  Local support routine: zeros on the disk from From to the end of its sector.
//  Nobody else can write this sector, since the caller has the file exclusive.
//

static
VOID
ZeroSector (
    IN PIRP_CONTEXT IrpContext,
    IN PFCB Fcb,
    IN ULONG From
    )
{
    PVCB Vcb = Fcb->Vcb;
    ULONG SectorSize = (ULONG)Vcb->Bpb.BytesPerSector;
    ULONG Inside = From & (SectorSize - 1);
    LBO Lbo;
    ULONG ByteCount;
    BOOLEAN Allocated;
    BOOLEAN EndOnMax;
    PUCHAR Buffer;
    NTSTATUS Status;

    PAGED_CODE();

    if (Inside == 0) { return; }

    FatLookupFileAllocation( IrpContext, Fcb, From - Inside, &Lbo, &ByteCount, &Allocated, &EndOnMax, NULL );

    if (!Allocated) { FatRaiseStatus( IrpContext, STATUS_FILE_CORRUPT_ERROR ); }

    Buffer = FsRtlAllocatePoolWithTag( NonPagedPoolNxCacheAligned, PAGE_SIZE, TAG_IO_BUFFER );

    Status = FatxReadWrite( Vcb, IRP_MJ_READ, Lbo, Buffer, SectorSize );

    if (NT_SUCCESS( Status )) {

        RtlZeroMemory( Buffer + Inside, SectorSize - Inside );
        Status = FatxReadWrite( Vcb, IRP_MJ_WRITE, Lbo, Buffer, SectorSize );
    }

    ExFreePool( Buffer );

    if (!NT_SUCCESS( Status )) { FatNormalizeAndRaiseStatus( IrpContext, Status ); }
}


_Requires_lock_held_(_Global_critical_region_)
BOOLEAN
FatxZeroTail (
    IN PIRP_CONTEXT IrpContext,
    IN PFCB Fcb,
    IN PFILE_OBJECT FileObject,
    IN ULONG From,
    IN ULONG End,
    IN BOOLEAN ForSection
    )

/*++

Routine Description:

    A file that was cut, or that a console has written, has something else than
    zeros on the disk after its last byte, and its page can still have it in the
    cache.  FatZeroData begins at the next sector, and CcZeroData was seen without
    effect on a page that CcSetFileSizes had just cut.

    This routine is called before the file is valid farther than From.  It writes
    zeros up to End or to the end of the page.  The caller has the file exclusive,
    and its new size is set.

    With ForSection, Windows is creating a section for the file, and the cache could
    wait for this section forever: only the last sector is done, on the disk.  The
    rest of the page is read as zeros, since it is beyond the valid data, and
    FatSetEndOfFileInfo has removed the page when the file was cut.

Return Value:

    TRUE if the whole page is done, so that the caller can move the valid data.

--*/

{
    LARGE_INTEGER Offset;
    LARGE_INTEGER Page;
    IO_STATUS_BLOCK Iosb;
    ULONG Length;
    BOOLEAN Mine = FALSE;

    PAGED_CODE();

    if ((From >= End) || ((From & (PAGE_SIZE - 1)) == 0)) { return FALSE; }

    if (ForSection) { ZeroSector( IrpContext, Fcb, From ); return FALSE; }

    Length = min( End - From, PAGE_SIZE - (From & (PAGE_SIZE - 1)) );
    Offset.QuadPart = From;
    Page.QuadPart = From & ~(PAGE_SIZE - 1);
    Iosb.Status = STATUS_SUCCESS;

    if (FileObject->PrivateCacheMap == NULL) {

        FatInitializeCacheMap( FileObject,
                               (PCC_FILE_SIZES)&Fcb->Header.AllocationSize,
                               FALSE,
                               &FatData.CacheManagerCallbacks,
                               Fcb );
        Mine = TRUE;
    }

    try {

        (VOID)CcCopyWrite( FileObject, &Offset, Length, TRUE, FatData.ZeroPage );

        //
        //  Without the cache: the disk must have it, and nobody may find the old
        //  page afterwards.
        //

        if (Mine) {

            CcFlushCache( FileObject->SectionObjectPointer, &Page, PAGE_SIZE, &Iosb );
            (VOID)CcPurgeCacheSection( FileObject->SectionObjectPointer, &Page, PAGE_SIZE, FALSE );
        }

    } finally {

        if (Mine) { (VOID)CcUninitializeCacheMap( FileObject, NULL, NULL ); }
    }

    if (!NT_SUCCESS( Iosb.Status )) { FatNormalizeAndRaiseStatus( IrpContext, Iosb.Status ); }

    return TRUE;
}


//
//  Local support routines: the two parts of the end of an Mdl write.
//

static
NTSTATUS
MdlStillGood (
    IN PIRP_CONTEXT IrpContext,
    IN PFCB Fcb
    )
{
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    try {

        FatVerifyFcb( IrpContext, Fcb );

    } except( FsRtlIsNtstatusExpected( GetExceptionCode() ) ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH ) {

        FatResetExceptionState( IrpContext );

        //
        //  This request can't wait for the volume to be verified.
        //

        Status = STATUS_FILE_INVALID;
    }

    return Status;
}


static
NTSTATUS
MdlWritten (
    IN PIRP_CONTEXT IrpContext,
    IN PIRP Irp,
    IN PFILE_OBJECT FileObject,
    IN PFCB Fcb,
    IN PLARGE_INTEGER FileOffset
    )
{
    NTSTATUS Status = STATUS_SUCCESS;
    PCCB Ccb = FileObject->FsContext2;
    PMDL Mdl;
    ULONG Length = 0;

    PAGED_CODE();

    for (Mdl = Irp->MdlAddress; Mdl != NULL; Mdl = Mdl->Next) { Length += MmGetMdlByteCount( Mdl ); }

    try {

        //
        //  For a file that is write-through this also writes the data.
        //

        CcMdlWriteComplete( FileObject, FileOffset, Irp->MdlAddress );
        Irp->MdlAddress = NULL;

        //
        //  The lazy writer may have given up a page before: see FatxMissingIn.
        //

        if (FlagOn( FileObject->Flags, FO_WRITE_THROUGH ) && !FlagOn( Ccb->Flags, CCB_FLAG_WRITE_THROUGH_BY_US ) && (Length != 0)) {

            Status = FatxMissingIn( Fcb->NonPaged, FileOffset->LowPart, FileOffset->LowPart + Length - 1 );

            if (!NT_SUCCESS( Status )) { try_leave( NOTHING ); }
        }

        //
        //  FatCommonWrite left the size for now, since the data was not there.
        //  If the driver itself made the file write-through, the timer writes it.
        //

        if (FlagOn( FileObject->Flags, FO_WRITE_THROUGH ) && !FlagOn( Ccb->Flags, CCB_FLAG_WRITE_THROUGH_BY_US ) && !IsFileDeleted( IrpContext, Fcb )) {

            FatxGrowFileSize( IrpContext, Fcb );
            FatUnpinRepinnedBcbs( IrpContext );
            Status = FatxMetaCheckpoint( IrpContext, Fcb->Vcb );
        }

    } except( FsRtlIsNtstatusExpected( GetExceptionCode() ) ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH ) {

        Status = GetExceptionCode();
        FatResetExceptionState( IrpContext );
    }

    return (Status == STATUS_VERIFY_REQUIRED) ? STATUS_FILE_INVALID : Status;
}



NTSTATUS
FatCompleteMdl (
    IN PIRP_CONTEXT IrpContext,
    IN PIRP Irp
    )

/*++

Routine Description:

    This routine performs the function of completing Mdl read and write
    requests.  It should be called only from FatFsdRead and FatFsdWrite.

Arguments:

    Irp - Supplies the originating Irp.

Return Value:

    NTSTATUS - STATUS_SUCCESS, or an error if the data of a write is lost.

--*/

{
    PFILE_OBJECT FileObject;
    PIO_STACK_LOCATION IrpSp;
    PFCB Fcb;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    DebugTrace(+1, Dbg, "FatCompleteMdl\n", 0 );
    DebugTrace( 0, Dbg, "IrpContext = %p\n", IrpContext );
    DebugTrace( 0, Dbg, "Irp        = %p\n", Irp );

    //
    // Do completion processing.
    //

    FileObject = IoGetCurrentIrpStackLocation( Irp )->FileObject;

    switch( IrpContext->MajorFunction ) {

    case IRP_MJ_READ:

        CcMdlReadComplete( FileObject, Irp->MdlAddress );
        Irp->MdlAddress = NULL;
        break;

    case IRP_MJ_WRITE:

        IrpSp = IoGetCurrentIrpStackLocation( Irp );

        //
        //  FATX: nothing is posted from here, and no error raised.
        //

        SetFlag( IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT );

        Fcb = FileObject->FsContext;

        if (NodeType( Fcb ) != FAT_NTC_FCB) {

            CcMdlWriteComplete( FileObject, &IrpSp->Parameters.Write.ByteOffset, Irp->MdlAddress );
            Irp->MdlAddress = NULL;
            break;
        }

        //
        //  The volume may have been dismounted, removed or changed since the pages
        //  were given: the same test as for any other write, with the file held, see
        //  FatxFastMdlWriteComplete.
        //

        (VOID)FatAcquireExclusiveFcb( IrpContext, Fcb );

        Status = MdlStillGood( IrpContext, Fcb );

        if (NT_SUCCESS( Status )) {

            Status = MdlWritten( IrpContext, Irp, FileObject, Fcb, &IrpSp->Parameters.Write.ByteOffset );
        }

        //
        //  The cache manager leaves the pages to the request when it raises, see
        //  FatProcessException.
        //

        if (Irp->MdlAddress != NULL) {

            CcMdlWriteAbort( FileObject, Irp->MdlAddress );
            Irp->MdlAddress = NULL;
        }

        FatReleaseFcb( IrpContext, Fcb );

        break;

    default:

        DebugTrace( DEBUG_TRACE_ERROR, 0, "Illegal Mdl Complete.\n", 0);
#pragma prefast( suppress: 28159, "we're very broken if we get here" )
        FatBugCheck( IrpContext->MajorFunction, 0, 0 );
    }

    //
    // Complete the request and exit right away.
    //

    FatCompleteRequest( IrpContext, Irp, Status );

    DebugTrace(-1, Dbg, "FatCompleteMdl -> %08lx\n", Status );

    return Status;
}

VOID
FatSyncUninitializeCacheMap (
    IN PIRP_CONTEXT IrpContext,
    IN PFILE_OBJECT FileObject
    )

/*++

Routine Description:

    The routine performs a CcUnitializeCacheMap to LargeZero synchronously.  That
    is it waits on the Cc event.  This call is useful when we want to be certain
    when a close will actually some in.

Return Value:

    None.

--*/

{
    CACHE_UNINITIALIZE_EVENT UninitializeCompleteEvent;
    NTSTATUS WaitStatus;

    UNREFERENCED_PARAMETER( IrpContext );

    PAGED_CODE();

    KeInitializeEvent( &UninitializeCompleteEvent.Event,
                       SynchronizationEvent,
                       FALSE);

    CcUninitializeCacheMap( FileObject,
                            &FatLargeZero,
                            &UninitializeCompleteEvent );

    //
    //  Now wait for the cache manager to finish purging the file.
    //  This will garentee that Mm gets the purge before we
    //  delete the Vcb.
    //

#pragma prefast( suppress: 28931, "we use WaitStatus in the debug assert, in fre builds prefast complains it's unused" )
    WaitStatus = KeWaitForSingleObject( &UninitializeCompleteEvent.Event,
                                        Executive,
                                        KernelMode,
                                        FALSE,
                                        NULL);

    NT_ASSERT(WaitStatus == STATUS_SUCCESS);
}

VOID
FatPinMappedData (
    IN PIRP_CONTEXT IrpContext,
    IN PDCB Dcb,
    IN VBO StartingVbo,
    IN ULONG ByteCount,
    OUT PBCB *Bcb
    )

/*++

Routine Description:

    This routine pins data that was previously mapped before setting it dirty.

Arguments:

    Dcb - Pointer to the DCB for the directory

    StartingVbo - The virtual offset of the first desired byte

    ByteCount - Number of bytes desired

    Bcb - Returns a pointer to the BCB which is valid until unpinned

--*/

{
    LARGE_INTEGER Vbo;

    PAGED_CODE();

    DebugTrace(+1, Dbg, "FatPinMappedData\n", 0);
    DebugTrace( 0, Dbg, "Dcb         = %p\n", Dcb);
    DebugTrace( 0, Dbg, "StartingVbo = %08lx\n", StartingVbo);
    DebugTrace( 0, Dbg, "ByteCount   = %08lx\n", ByteCount);

    //
    //  Call the Cache manager to perform the operation.
    //

    Vbo.QuadPart = StartingVbo;

    if (!CcPinMappedData( Dcb->Specific.Dcb.DirectoryFile,
                          &Vbo,
                          ByteCount,
                          FatxPinFlags( IrpContext ),
                          Bcb )) {

        //
        // Could not pin the data without waiting (cache miss).
        //

        FatRaiseStatus( IrpContext, STATUS_CANT_WAIT );
    }

    DebugTrace(-1, Dbg, "FatReadDirectoryFile -> VOID, *BCB = %p\n", *Bcb);

    return;
}

#if (NTDDI_VERSION >= NTDDI_WIN8)

NTSTATUS
FatPrefetchPages (
    IN PIRP_CONTEXT IrpContext,
    IN PFILE_OBJECT FileObject,
    IN ULONG StartingPage,
    IN ULONG PageCount
    )
{
    IO_PRIORITY_INFO PriorityInformation = {0};
    MM_PREFETCH_FLAGS PrefetchFlags;
    ULONG PageNo;
    NTSTATUS Status;

    PREAD_LIST ReadList = NULL;

    UNREFERENCED_PARAMETER( IrpContext );

    PAGED_CODE();

    //
    //  Succeed zero page prefetch requests.
    //

    if (PageCount == 0) {

        return STATUS_SUCCESS;
    }

    //
    //  Mm's prefetch API's "only" support fetching a ULONG worth of pages.
    //  Make sure we don't overflow.
    //

    ASSERT( PageCount < (PFN_NUMBER)MAXULONG );

    IoInitializePriorityInfo( &PriorityInformation );

    Status = IoRetrievePriorityInfo( IrpContext->OriginatingIrp,
                                     FileObject,
                                     IrpContext->OriginatingIrp->Tail.Overlay.Thread,
                                     &PriorityInformation );

    if (!NT_SUCCESS( Status)) {

        goto Cleanup;
    }

    ReadList = ExAllocatePoolZero( PagedPool,
                                   FIELD_OFFSET( READ_LIST, List ) + PageCount * sizeof( FILE_SEGMENT_ELEMENT ),
                                   ' taF' );

    if (ReadList == NULL) {

        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Cleanup;
    }

    RtlZeroMemory( ReadList, FIELD_OFFSET( READ_LIST, List ) + PageCount * sizeof( FILE_SEGMENT_ELEMENT ) );

    //
    //  Call Mm to prefetch data.
    //

    ReadList->FileObject = FileObject;
    ReadList->IsImage = FALSE;
    ReadList->NumberOfEntries = PageCount;

    PrefetchFlags.AllFlags = 0;
    PrefetchFlags.Flags.Priority = PriorityInformation.PagePriority;
    PrefetchFlags.Flags.RepurposePriority = SYSTEM_PAGE_PRIORITY_LEVELS - 1;
    PrefetchFlags.Flags.PriorityProtection = 1;
    ReadList->List[0].Alignment = StartingPage * PAGE_SIZE;
    ReadList->List[0].Alignment |= PrefetchFlags.AllFlags;

    for (PageNo = 1; PageNo < PageCount; PageNo++) {

        ReadList->List[PageNo].Alignment = ReadList->List[PageNo-1].Alignment + PAGE_SIZE;
    }

    Status = MmPrefetchPages( 1, &ReadList );

Cleanup:

    if (ReadList != NULL) {

        ExFreePoolWithTag( ReadList, ' taF' );
    }

    return Status;
}
#endif

