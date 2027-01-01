/*++

Copyright (c) 1989-2000 Microsoft Corporation
SPDX-License-Identifier: MS-PL

Module Name:

    FatxMove.c

Abstract:

    This module implements FSCTL_MOVE_FILE: the clusters of an open file go to
    another place of the volume.  This is what defragmentation is made of.

    It comes from FatMoveFile of the fastfat sample.  What is different is the
    order of the writes.  At any moment the disk has one complete chain for the
    file, the old one or the new one:

      1. the new clusters get their chain, linked to the rest of the file, and
         a copy of the data.  Nothing points to them.
      2. barrier.
      3. one table entry, or the dirent, points to the new clusters.  This is
         one sector, so it is written or it is not.
      4. barrier.
      5. nobody reads the old clusters any more, they are freed.

    An unplug leaves at most clusters that nothing points to, that the journal
    has noted: they are freed at the next mount.

--*/

#include "fatprocs.h"

#define BugCheckFileId                   (0x00210000)
#define Dbg                              (DEBUG_TRACE_FSCTRL)

//
//  Each step costs two or three flushes of the disk.  A big step makes this
//  negligible, but a write to the file waits until the step is finished.
//

#define MOVE_CHUNK      (0x200000)

static VOID ComputeParameter( PIRP_CONTEXT, PFCB, ULONG, ULONG, PULONG, PULONG, PULONG, PLARGE_INTEGER );
static VOID ComputeSplicePoints( PIRP_CONTEXT, PFCB, ULONG, ULONG, ULONG, PULONG, PULONG, PULONG, PULONG, PLARGE_MCB );

#ifdef ALLOC_PRAGMA
#pragma alloc_text(PAGE, FatMoveFile)
#pragma alloc_text(PAGE, ComputeParameter)
#pragma alloc_text(PAGE, ComputeSplicePoints)
#endif



_Requires_lock_held_(_Global_critical_region_)
NTSTATUS
FatMoveFile (
    IN PIRP_CONTEXT IrpContext,
    IN PIRP Irp
    )

/*++

Routine Description:

    Routine moves a file to the requested Starting Lcn from Starting Vcn for the length
    of cluster count. These values are passed in through the the input buffer as a
    MOVE_DATA structure.

    The call must be made with a DASD handle.  The file to move is passed in as a
    parameter.

Arguments:

    Irp - Supplies the Irp being processed.

Return Value:

    NTSTATUS - The return status for the operation.

--*/

{
    NTSTATUS Status = STATUS_SUCCESS;
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation( Irp );

    PFILE_OBJECT FileObject;
    TYPE_OF_OPEN TypeOfOpen;
    PVCB Vcb;
    PFCB FcbOrDcb;
    PCCB Ccb;

    MOVE_FILE_DATA Input;
    PVOID InputBuffer = Irp->AssociatedIrp.SystemBuffer;
    ULONG InputBufferLength = IrpSp->Parameters.FileSystemControl.InputBufferLength;

    ULONG ClusterShift;
    ULONG MaxClusters;
    ULONG FileOffset;
    ULONG TargetCluster;
    LARGE_INTEGER SourceLbo;
    ULONG ByteCount;
    ULONG BytesToWrite;
    ULONG BytesToReallocate;
    ULONG BufferSize;

    ULONG FirstSpliceSourceCluster;
    ULONG FirstSpliceTargetCluster;
    ULONG SecondSpliceSourceCluster;
    ULONG SecondSpliceTargetCluster;

    LARGE_MCB SourceMcb;
    LARGE_MCB TargetMcb;

    KEVENT StackEvent;
    PVOID Buffer = NULL;
    PDIRENT Dirent;
    PBCB DirentBcb = NULL;

    BOOLEAN VcbAcquired = FALSE;
    BOOLEAN VolumeAcquired = FALSE;
    BOOLEAN FcbAcquired = FALSE;
    BOOLEAN EventArmed = FALSE;
    BOOLEAN DiskSpaceAllocated = FALSE;
    BOOLEAN Linked = FALSE;

    PAGED_CODE();

    //
    //  Force WAIT to true.  We have a handle in the input buffer which can only
    //  be referenced within the originating process.
    //

    SetFlag( IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT );

    if ((FatDecodeFileObject( IrpSp->FileObject, &Vcb, &FcbOrDcb, &Ccb ) != UserVolumeOpen) ||
        (Ccb == NULL) || !FlagOn( Ccb->Flags, CCB_FLAG_MANAGE_VOLUME_ACCESS )) {

        FatCompleteRequest( IrpContext, Irp, STATUS_INVALID_PARAMETER );
        return STATUS_INVALID_PARAMETER;
    }

    //
    //  These services move files with a bitmap that is not ours.
    //

    if (FatxCallerIsWindows( Irp )) {

        FatCompleteRequest( IrpContext, Irp, STATUS_ACCESS_DENIED );
        return STATUS_ACCESS_DENIED;
    }

    if (FATX_READ_ONLY || FlagOn( Vcb->VcbState, VCB_STATE_FLAG_WRITE_PROTECTED )) {

        FatCompleteRequest( IrpContext, Irp, STATUS_MEDIA_WRITE_PROTECTED );
        return STATUS_MEDIA_WRITE_PROTECTED;
    }

    FatxWake( IrpContext, Vcb );

#if defined(_WIN64)
    if (IoIs32bitProcess( Irp )) {

        PMOVE_FILE_DATA32 Input32 = InputBuffer;

        if ((Input32 == NULL) || (InputBufferLength < sizeof(MOVE_FILE_DATA32))) {

            FatCompleteRequest( IrpContext, Irp, STATUS_BUFFER_TOO_SMALL );
            return STATUS_BUFFER_TOO_SMALL;
        }

        Input.FileHandle = (HANDLE)LongToHandle( Input32->FileHandle );
        Input.StartingVcn = Input32->StartingVcn;
        Input.StartingLcn = Input32->StartingLcn;
        Input.ClusterCount = Input32->ClusterCount;

    } else
#endif
    {
        if ((InputBuffer == NULL) || (InputBufferLength < sizeof(MOVE_FILE_DATA))) {

            FatCompleteRequest( IrpContext, Irp, STATUS_BUFFER_TOO_SMALL );
            return STATUS_BUFFER_TOO_SMALL;
        }

        Input = *(PMOVE_FILE_DATA)InputBuffer;
    }

    ClusterShift = Vcb->AllocationSupport.LogOfBytesPerCluster;
    MaxClusters = Vcb->AllocationSupport.NumberOfClusters;

    //
    //  A file has less than 4 GB, so has its offset in bytes 32 bits.
    //

    if ((Input.StartingVcn.QuadPart < 0) || (Input.StartingVcn.QuadPart >= MaxClusters) ||
        (Input.StartingVcn.QuadPart > (MAXULONG >> ClusterShift)) ||
        (Input.StartingLcn.QuadPart < 0) || (Input.StartingLcn.QuadPart >= MaxClusters) ||
        (Input.ClusterCount == 0) || (Input.ClusterCount > MaxClusters - Input.StartingLcn.LowPart)) {

        FatCompleteRequest( IrpContext, Irp, STATUS_INVALID_PARAMETER );
        return STATUS_INVALID_PARAMETER;
    }

    TargetCluster = Input.StartingLcn.LowPart + 2;
    FileOffset = Input.StartingVcn.LowPart << ClusterShift;
    ByteCount = (ULONG)min( (ULONGLONG)Input.ClusterCount << ClusterShift, (0x100000000ull - FileOffset) & ~((1ull << ClusterShift) - 1) );
    if (ByteCount == 0) { ByteCount = 0 - (1 << ClusterShift); }

    //
    //  Try to get a pointer to the file object from the handle passed in.
    //

    Status = ObReferenceObjectByHandle( Input.FileHandle,
                                        0,
                                        *IoFileObjectType,
                                        Irp->RequestorMode,
                                        &FileObject,
                                        NULL );

    if (!NT_SUCCESS(Status)) {

        FatCompleteRequest( IrpContext, Irp, Status );
        return Status;
    }

    //
    //  The file must be on the same volume, and be a file or a directory.  The
    //  first cluster of a directory is where the Dcb of its children say that
    //  their dirents are, so it only moves when Windows shrinks the volume, see
    //  FatxSize.c: the file IDs change.  The root directory always starts at the
    //  first cluster of the volume.
    //

    if ((FileObject->Vpb != Vcb->Vpb) ||
        (((TypeOfOpen = FatDecodeFileObject( FileObject, &Vcb, &FcbOrDcb, &Ccb )) != UserFileOpen) && (TypeOfOpen != UserDirectoryOpen)) ||
        ((TypeOfOpen == UserDirectoryOpen) && (FileOffset == 0) &&
         ((Irp->RequestorMode != KernelMode) || (Vcb->FatxCap == 0) || (NodeType( FcbOrDcb ) == FAT_NTC_ROOT_DCB)))) {

        ObDereferenceObject( FileObject );
        FatCompleteRequest( IrpContext, Irp, STATUS_INVALID_PARAMETER );
        return STATUS_INVALID_PARAMETER;
    }

    //
    //  Indicate we're getting to parents of this fcb by their child, and that
    //  this is a sufficient assertion of our ability to by synchronized
    //  with respect to the parent directory going away.
    //

    SetFlag( IrpContext->Flags, IRP_CONTEXT_FLAG_PARENT_BY_CHILD );

    KeInitializeEvent( &StackEvent, NotificationEvent, FALSE );

    try {

        FatxInitializeTwoLargeMcbs( &SourceMcb, &TargetMcb );

    } finally {

        if (AbnormalTermination()) { ObDereferenceObject( FileObject ); }
    }

    try {

        //
        //  Ok, now if this is a directory open we need to switch to the internal
        //  stream fileobject since it is set up for caching.  The top-level
        //  fileobject has no section object pointers in order prevent folks from
        //  mapping it.
        //

        if (TypeOfOpen == UserDirectoryOpen) {

            PFILE_OBJECT DirStreamFileObject;

            (VOID)FatAcquireExclusiveFcb( IrpContext, FcbOrDcb );
            FcbAcquired = TRUE;

            FatVerifyFcb( IrpContext, FcbOrDcb );
            FatOpenDirectoryFile( IrpContext, FcbOrDcb );
            DirStreamFileObject = FcbOrDcb->Specific.Dcb.DirectoryFile;

            //
            //  Transfer our reference to the internal stream and proceed.  Note that
            //  if we dereferenced first, the user could sneak a teardown through since
            //  we'd have no references.
            //

            ObReferenceObject( DirStreamFileObject );
            ObDereferenceObject( FileObject );
            FileObject = DirStreamFileObject;

            FatReleaseFcb( IrpContext, FcbOrDcb );
            FcbAcquired = FALSE;
        }

        BufferSize = max( MOVE_CHUNK, 1ul << ClusterShift );

        while (ByteCount) {

            VBO TempVbo;
            LBO TempLbo;
            ULONG TempByteCount;

            //
            //  We must throttle our writes.
            //

            CcCanIWrite( FileObject, FAT_DEFAULT_DEFRAG_CHUNK_IN_BYTES, TRUE, FALSE );

            //
            //  The Vcb keeps renames, locks and dismounts away for this step.
            //  The Fcb freezes the size and blocks user non-cached I/O.
            //

            //  A directory is modified by the requests on its files too, and nothing
            //  may modify it between the copy and the new links: the whole volume.
            //

            if (TypeOfOpen == UserDirectoryOpen) {

                FatAcquireExclusiveVolume( IrpContext, Vcb );
                VolumeAcquired = TRUE;

            } else {

                (VOID)FatAcquireSharedVcb( IrpContext, Vcb );
                VcbAcquired = TRUE;
            }

            (VOID)FatAcquireExclusiveFcb( IrpContext, FcbOrDcb );
            FcbAcquired = TRUE;

            FatVerifyFcb( IrpContext, FcbOrDcb );

            //
            //  FCB_STATE_DENY_DEFRAG indicates that someone blocked move file on this FCB.
            //  CCB_FLAG_DENY_DEFRAG indicates that this handle was the one that blocked move file, and hence
            //  it still gets to move the file around.
            //

            if ((Irp->RequestorMode != KernelMode) && (FcbOrDcb->ExactCaseLongName.Buffer != NULL) &&
                FatxIsFveName( &FcbOrDcb->ExactCaseLongName )) {

                //
                //  The areas of BitLocker can be in this file.
                //

                try_return( Status = STATUS_ACCESS_DENIED );
            }

            if (FlagOn( FcbOrDcb->FcbState, FCB_STATE_DENY_DEFRAG ) && !FlagOn( Ccb->Flags, CCB_FLAG_DENY_DEFRAG )) {

                try_return( Status = STATUS_ACCESS_DENIED );
            }

            if (Buffer == NULL) {

                Buffer = FsRtlAllocatePoolWithTag( NonPagedPoolNx, BufferSize, TAG_DEFRAG_BUFFER );
            }

            //
            //  Find what to move in this step.  This also guarantees that the
            //  Mcb of the file is loaded.
            //

            ComputeParameter( IrpContext, FcbOrDcb, BufferSize, FileOffset, &ByteCount, &BytesToReallocate, &BytesToWrite, &SourceLbo );

            if (ByteCount == 0) { break; }

            ComputeSplicePoints( IrpContext,
                                 FcbOrDcb,
                                 FileOffset,
                                 TargetCluster,
                                 BytesToReallocate,
                                 &FirstSpliceSourceCluster,
                                 &FirstSpliceTargetCluster,
                                 &SecondSpliceSourceCluster,
                                 &SecondSpliceTargetCluster,
                                 &SourceMcb );

            //
            //  The clusters that will be freed are in the journal before
            //  anything changes.
            //

            FatxJournalMcb( IrpContext, Vcb, &SourceMcb, 0 );

            //
            //  Now attempt to allocate the new disk storage using the
            //  Target Lcn as a hint.
            //

            FatxMustHaveMemory( IrpContext );

            TempByteCount = BytesToReallocate;
            FatAllocateDiskSpace( IrpContext, Vcb, TargetCluster, &TempByteCount, TRUE, &TargetMcb );
            DiskSpaceAllocated = TRUE;

            //
            //  If we didn't get EXACTLY what we wanted, return immediately.
            //

            if ((FsRtlNumberOfRunsInLargeMcb( &TargetMcb ) != 1) ||
                !FatGetNextMcbEntry( Vcb, &TargetMcb, 0, &TempVbo, &TempLbo, &TempByteCount ) ||
                (FatGetIndexFromLbo( Vcb, TempLbo ) != TargetCluster ) ||
                (TempByteCount != BytesToReallocate)) {

                try_return( Status = STATUS_INVALID_PARAMETER );
            }

            //
            //  Any paging write will block on this event after acquiring the
            //  PagingIo resource.  This keeps all writes out of this path without
            //  holding the resource for an extended time.
            //

            KeClearEvent( &StackEvent );
            ExAcquireResourceExclusiveLite( FcbOrDcb->Header.PagingIoResource, TRUE );
            FcbOrDcb->MoveFileEvent = &StackEvent;
            EventArmed = TRUE;
            ExReleaseResourceLite( FcbOrDcb->Header.PagingIoResource );

            //
            //  Copy the data that is on the disk.  What is only in the cache is
            //  written later, to the new clusters.
            //

            if (VolumeAcquired) { FatxWriteBarrier( IrpContext, Vcb ); }

            if (BytesToWrite) {

                Status = FatxReadWrite( Vcb, IRP_MJ_READ, SourceLbo.QuadPart, Buffer, BytesToWrite );

                if (NT_SUCCESS( Status )) {

                    Status = FatxReadWrite( Vcb, IRP_MJ_WRITE, TempLbo, Buffer, BytesToWrite );
                }

                if (!NT_SUCCESS( Status )) { FatNormalizeAndRaiseStatus( IrpContext, Status ); }
            }

            //
            //  The new clusters continue with the rest of the file.  The barrier
            //  also covers the data.
            //

            FatSetFatEntry( IrpContext, Vcb, SecondSpliceSourceCluster, (FAT_ENTRY)SecondSpliceTargetCluster );
            FatxWriteBarrier( IrpContext, Vcb );

            //
            //  Now the file takes the new clusters.  Whatever happens from here,
            //  they can be in use on the disk and must not be freed.
            //

            if (FirstSpliceSourceCluster == 0) {

                //
                //  A file that is growing is in the journal by its first cluster.
                //

                if (FatxJournalHasFile( Vcb, FcbOrDcb->FirstClusterOfFile )) {

                    FatxJournalFile( IrpContext, Vcb, FirstSpliceTargetCluster );
                }

                FatGetDirentFromFcbOrDcb( IrpContext, FcbOrDcb, FALSE, &Dirent, &DirentBcb );

                DiskSpaceAllocated = FALSE;
                Linked = TRUE;

                FatSetDirtyBcb( IrpContext, DirentBcb, Vcb, TRUE );

                FatxMetaLockDirent( IrpContext, Vcb, DirentBcb );
                FatxSetFirstCluster( Vcb, Dirent, FirstSpliceTargetCluster );
                FatxMetaUnlock( Vcb );
                FatUnpinBcb( IrpContext, DirentBcb );

                FatxJournalFileDone( IrpContext, Vcb, FcbOrDcb->FirstClusterOfFile );
                FcbOrDcb->FirstClusterOfFile = FirstSpliceTargetCluster;

            } else {

                DiskSpaceAllocated = FALSE;
                Linked = TRUE;

                FatSetFatEntry( IrpContext, Vcb, FirstSpliceSourceCluster, (FAT_ENTRY)FirstSpliceTargetCluster );
            }

            FatxWriteBarrier( IrpContext, Vcb );

            //
            //  Replace the old extent information with the new.  If this fails
            //  from pool allocation, the finally clause resets the Mcb.
            //

            FatRemoveMcbEntry( Vcb, &FcbOrDcb->Mcb, FileOffset, BytesToReallocate );
            FatAddMcbEntry( Vcb, &FcbOrDcb->Mcb, FileOffset, TempLbo, BytesToReallocate );

            //
            //  Let the waiting writes go, to the new clusters, and wait for the
            //  reads that have started on the old ones.
            //

            KeSetEvent( &StackEvent, 0, FALSE );
            ExAcquireResourceExclusiveLite( FcbOrDcb->Header.PagingIoResource, TRUE );
            FcbOrDcb->MoveFileEvent = NULL;
            EventArmed = FALSE;
            ExReleaseResourceLite( FcbOrDcb->Header.PagingIoResource );

            //
            //  Now nobody uses the old clusters, on the disk or here.
            //

            FatDeallocateDiskSpace( IrpContext, Vcb, &SourceMcb, FALSE );
            FatUnpinRepinnedBcbs( IrpContext );
            Linked = FALSE;

            //
            //  Release the resources and let anyone else access the file before
            //  looping back.
            //

            FatReleaseFcb( IrpContext, FcbOrDcb );
            FcbAcquired = FALSE;

            if (VolumeAcquired) { FatReleaseVolume( IrpContext, Vcb ); } else { FatReleaseVcb( IrpContext, Vcb ); }

            VolumeAcquired = FALSE;
            VcbAcquired = FALSE;

            TargetCluster += BytesToReallocate >> ClusterShift;
            FileOffset += BytesToReallocate;
            ByteCount -= BytesToReallocate;

            FatRemoveMcbEntry( Vcb, &SourceMcb, 0, 0xFFFFFFFF );
            FatRemoveMcbEntry( Vcb, &TargetMcb, 0, 0xFFFFFFFF );
        }

        Status = STATUS_SUCCESS;

    try_exit: NOTHING;
    } finally {

        BOOLEAN Failed = AbnormalTermination();

        DebugUnwind( FatMoveFile );

        ClearFlag( IrpContext->Flags, IRP_CONTEXT_FLAG_PARENT_BY_CHILD );

        FatUnpinBcb( IrpContext, DirentBcb );

        //
        //  The old clusters, or the new ones, are lost.  Keep them in the journal.
        //

        if (Linked) { FatxJournalHold( Vcb ); }

        try {

            if (DiskSpaceAllocated) {

                FatDeallocateDiskSpace( IrpContext, Vcb, &TargetMcb, FALSE );
                FatUnpinRepinnedBcbs( IrpContext );
            }

        } finally {

            Failed |= AbnormalTermination();

            //
            //  If this is an abnormal termination then presumably something
            //  bad happened.  Set the Allocation size to unknown and clear
            //  the Mcb, but only if we still own the Fcb.
            //
            //  It is important to make sure we use a 64bit form of -1.  This is
            //  what will convince the fastIO path that it cannot extend the file
            //  in the cache until we have picked up the mapping pairs again.
            //
            //  Also, we have to do this before the writes that wait for us look
            //  for their extents.
            //

            if (Failed && FcbAcquired) {

                if (FcbOrDcb->FirstClusterOfFile == 0) {

                    FcbOrDcb->Header.AllocationSize.QuadPart = 0;

                } else {

                    FcbOrDcb->Header.AllocationSize.QuadPart = FCB_LOOKUP_ALLOCATIONSIZE_HINT;
                }

                FatRemoveMcbEntry( Vcb, &FcbOrDcb->Mcb, 0, 0xFFFFFFFF );
            }

            if (EventArmed) {

                KeSetEvent( &StackEvent, 0, FALSE );
                ExAcquireResourceExclusiveLite( FcbOrDcb->Header.PagingIoResource, TRUE );
                FcbOrDcb->MoveFileEvent = NULL;
                ExReleaseResourceLite( FcbOrDcb->Header.PagingIoResource );
            }

            FsRtlUninitializeLargeMcb( &SourceMcb );
            FsRtlUninitializeLargeMcb( &TargetMcb );

            if (Buffer != NULL) { ExFreePool( Buffer ); }
            if (FcbAcquired) { FatReleaseFcb( IrpContext, FcbOrDcb ); }
            if (VcbAcquired) { FatReleaseVcb( IrpContext, Vcb ); }
            if (VolumeAcquired) { FatReleaseVolume( IrpContext, Vcb ); }

            //
            //  The caller can have closed the handle since.
            //

            ObDereferenceObject( FileObject );
        }
    }

    FatCompleteRequest( IrpContext, Irp, Status );
    return Status;
}


static
VOID
ComputeParameter (
    IN PIRP_CONTEXT IrpContext,
    IN PFCB FcbOrDcb,
    IN ULONG BufferSize,
    IN ULONG FileOffset,
    IN OUT PULONG ByteCount,
    OUT PULONG BytesToReallocate,
    OUT PULONG BytesToWrite,
    OUT PLARGE_INTEGER SourceLbo
)

/*++

Routine Description:

    This is a helper routine for FatMoveFile that analyses the range of
    file allocation we are moving and determines the actual amount
    of allocation to be moved and how much needs to be written.

Arguments:

    FcbOrDcb - Supplies the file and its various sizes.

    BufferSize - Supplies the size of the buffer we are using to store the data
                 being moved.

    FileOffset - Supplies the beginning Vbo of the reallocation zone.

    ByteCount - Supplies the request length to reallocate.  This will
        be bounded by allocation size on return.

    BytesToReallocate - Receives ByteCount bounded by the file allocation size
        and buffer size.

    BytesToWrite - Receives BytesToReallocate bounded by ValidDataLength.

    SourceLbo - Receives the logical byte offset of the source data on the volume.

Return Value:

    VOID

--*/

{
    ULONG ClusterSize;

    ULONG AllocationSize;
    ULONG ValidDataLength;
    ULONG ClusterAlignedVDL;
    LBO RunLbo;
    ULONG RunByteCount;
    ULONG RunIndex;
    BOOLEAN RunAllocated;
    BOOLEAN RunEndOnMax;

    PAGED_CODE();

    //
    //  If we haven't yet set the correct AllocationSize, do so.
    //

    if (FcbOrDcb->Header.AllocationSize.QuadPart == FCB_LOOKUP_ALLOCATIONSIZE_HINT) {

        FatLookupFileAllocationSize( IrpContext, FcbOrDcb );

        //
        //  If this is a non-root directory, we have a bit more to
        //  do since it has not gone through FatOpenDirectoryFile().
        //

        if (NodeType(FcbOrDcb) == FAT_NTC_DCB ||
            (NodeType(FcbOrDcb) == FAT_NTC_ROOT_DCB && FatIsFat32(FcbOrDcb->Vcb))) {

            FcbOrDcb->Header.FileSize.LowPart =
                FcbOrDcb->Header.AllocationSize.LowPart;
        }
    }

    //
    //  Get the number of bytes left to write and ensure that it does
    //  not extend beyond allocation size.  We return here if FileOffset
    //  is beyond AllocationSize which can happn on a truncation.
    //

    AllocationSize = FcbOrDcb->Header.AllocationSize.LowPart;
    ValidDataLength = FcbOrDcb->Header.ValidDataLength.LowPart;

    if (FileOffset + *ByteCount > AllocationSize) {

        if (FileOffset >= AllocationSize) {
            *ByteCount = 0;
            *BytesToReallocate = 0;
            *BytesToWrite = 0;

            return;
        }

        *ByteCount = AllocationSize - FileOffset;
    }

    //
    //  If there is more than our max, then reduce the byte count for this
    //  pass to our maximum. We must also align the file offset to a
    //  buffer size byte boundary.
    //

    if ((FileOffset & (BufferSize - 1)) + *ByteCount > BufferSize) {

        *BytesToReallocate = BufferSize - (FileOffset & (BufferSize - 1));

    } else {

        *BytesToReallocate = *ByteCount;
    }

    //
    //  Find where this data exists on the volume.
    //

    FatLookupFileAllocation( IrpContext,
                             FcbOrDcb,
                             FileOffset,
                             &RunLbo,
                             &RunByteCount,
                             &RunAllocated,
                             &RunEndOnMax,
                             &RunIndex );

    NT_ASSERT( RunAllocated );

    //
    //  Limit this run to the contiguous length.
    //

    if (RunByteCount < *BytesToReallocate) {

        *BytesToReallocate = RunByteCount;
    }

    //
    //  Set the starting offset of the source.
    //

    SourceLbo->QuadPart = RunLbo;

    //
    //  We may be able to skip some (or all) of the write
    //  if allocation size is significantly greater than valid data length.
    //

    ClusterSize = 1 << FcbOrDcb->Vcb->AllocationSupport.LogOfBytesPerCluster;

    NT_ASSERT( ClusterSize <= BufferSize );

    ClusterAlignedVDL = (ValidDataLength + (ClusterSize - 1)) & ~(ClusterSize - 1);

    if ((NodeType(FcbOrDcb) == FAT_NTC_FCB) &&
        (FileOffset + *BytesToReallocate > ClusterAlignedVDL)) {

        if (FileOffset > ClusterAlignedVDL) {

            *BytesToWrite = 0;

        } else {

            *BytesToWrite = ClusterAlignedVDL - FileOffset;
        }

    } else {

        *BytesToWrite = *BytesToReallocate;
    }
}


static
VOID
ComputeSplicePoints (
    IN PIRP_CONTEXT IrpContext,
    IN PFCB FcbOrDcb,
    IN ULONG FileOffset,
    IN ULONG TargetCluster,
    IN ULONG BytesToReallocate,
    OUT PULONG FirstSpliceSourceCluster,
    OUT PULONG FirstSpliceTargetCluster,
    OUT PULONG SecondSpliceSourceCluster,
    OUT PULONG SecondSpliceTargetCluster,
    IN OUT PLARGE_MCB SourceMcb
)

/*++

Routine Description:

    This is a helper routine for FatMoveFile that analyzes the range of
    file allocation we are moving and generates the splice points in the
    FAT table.

Arguments:

    FcbOrDcb - Supplies the file and thus Mcb.

    FileOffset - Supplies the beginning Vbo of the reallocation zone.

    TargetCluster - Supplies the beginning cluster of the reallocation target.

    BytesToReallocate - Suppies the length of the reallocation zone.

    FirstSpliceSourceCluster - Receives the last cluster in previous allocation
        or zero if we are reallocating from VBO 0.

    FirstSpliceTargetCluster - Receives the target cluster (i.e. new allocation)

    SecondSpliceSourceCluster - Receives the final target cluster.

    SecondSpliceTargetCluster - Receives the first cluster of the remaining
        source allocation or FAT_CLUSTER_LAST if the reallocation zone
        extends to the end of the file.

    SourceMcb - This supplies an MCB that will be filled in with run
        information describing the file allocation being replaced.  The Mcb
        must be initialized by the caller.

Return Value:

    VOID

--*/

{
    VBO SourceVbo;
    LBO SourceLbo;
    ULONG SourceIndex;
    ULONG SourceBytesInRun;
    ULONG SourceBytesRemaining;

    ULONG SourceMcbVbo = 0;
    ULONG SourceMcbBytesInRun = 0;

    PVCB Vcb;
    BOOLEAN Result;

    PAGED_CODE();

    Vcb = FcbOrDcb->Vcb;

    //
    //  Get information on the final cluster in the previous allocation and
    //  prepare to enumerate it in the follow loop.
    //

    if (FileOffset == 0) {

        SourceIndex = 0;
        *FirstSpliceSourceCluster = 0;
        Result = FatGetNextMcbEntry( Vcb, &FcbOrDcb->Mcb,
                                     0,
                                     &SourceVbo,
                                     &SourceLbo,
                                     &SourceBytesInRun );

    } else {

        Result = FatLookupMcbEntry( Vcb, &FcbOrDcb->Mcb,
                                    FileOffset-1,
                                    &SourceLbo,
                                    &SourceBytesInRun,
                                    &SourceIndex);

        *FirstSpliceSourceCluster = FatGetIndexFromLbo( Vcb, SourceLbo );

        if ((Result) && (SourceBytesInRun == 1)) {

            SourceIndex += 1;
            Result = FatGetNextMcbEntry( Vcb, &FcbOrDcb->Mcb,
                                         SourceIndex,
                                         &SourceVbo,
                                         &SourceLbo,
                                         &SourceBytesInRun);

        } else {

            SourceVbo = FileOffset;
            SourceLbo += 1;
            SourceBytesInRun -= 1;
        }
    }

    //
    //  Run should always be present, but don't bugcheck in the case where it's not.
    //

    if (!Result) {

        NT_ASSERT( FALSE);
        FatRaiseStatus( IrpContext, STATUS_FILE_CORRUPT_ERROR);
    }

    //
    //  At this point the variables:
    //
    //  - SourceIndex - SourceLbo - SourceBytesInRun -
    //
    //  all correctly decribe the allocation to be removed.  In the loop
    //  below we will start here and continue enumerating the Mcb runs
    //  until we are finished with the allocation to be relocated.
    //

    *FirstSpliceTargetCluster = TargetCluster;

    *SecondSpliceSourceCluster =
         *FirstSpliceTargetCluster +
         (BytesToReallocate >> Vcb->AllocationSupport.LogOfBytesPerCluster) - 1;

    for (SourceBytesRemaining = BytesToReallocate, SourceMcbVbo = 0;

         SourceBytesRemaining > 0;

         SourceIndex += 1,
         SourceBytesRemaining -= SourceMcbBytesInRun,
         SourceMcbVbo += SourceMcbBytesInRun) {

        if (SourceMcbVbo != 0) {
#pragma prefast( suppress:28931, "needed for debug build" )
            Result = FatGetNextMcbEntry( Vcb, &FcbOrDcb->Mcb,
                                         SourceIndex,
                                         &SourceVbo,
                                         &SourceLbo,
                                         &SourceBytesInRun );
            NT_ASSERT( Result);
        }

        NT_ASSERT( SourceVbo == SourceMcbVbo + FileOffset );

        SourceMcbBytesInRun =
            SourceBytesInRun < SourceBytesRemaining ?
            SourceBytesInRun : SourceBytesRemaining;

        FatAddMcbEntry( Vcb, SourceMcb,
                        SourceMcbVbo,
                        SourceLbo,
                        SourceMcbBytesInRun );
    }

    //
    //  Now compute the cluster of the target of the second
    //  splice.  If the final run in the above loop was
    //  more than we needed, then we can just do arithmetic,
    //  otherwise we have to look up the next run.
    //

    if (SourceMcbBytesInRun < SourceBytesInRun) {

        *SecondSpliceTargetCluster =
            FatGetIndexFromLbo( Vcb, SourceLbo + SourceMcbBytesInRun );

    } else {

        if (FatGetNextMcbEntry( Vcb, &FcbOrDcb->Mcb,
                                SourceIndex,
                                &SourceVbo,
                                &SourceLbo,
                                &SourceBytesInRun )) {

            *SecondSpliceTargetCluster = FatGetIndexFromLbo( Vcb, SourceLbo );

        } else {

            *SecondSpliceTargetCluster = FAT_CLUSTER_LAST;
        }
    }
}
