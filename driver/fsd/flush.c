/*++

Copyright (c) 1989-2000 Microsoft Corporation

Module Name:

    Flush.c

Abstract:

    This module implements the File Flush buffers routine for Fat called by the
    dispatch driver.


--*/

#include "fatprocs.h"

//
//  The Bug check file id for this module
//

#define BugCheckFileId                   (FAT_BUG_CHECK_FLUSH)

//
//  The local debug trace level
//

#define Dbg                              (DEBUG_TRACE_FLUSH)

#ifdef ALLOC_PRAGMA
#pragma alloc_text(PAGE, FatCommonFlushBuffers)
#pragma alloc_text(PAGE, FatFlushDirectory)
#pragma alloc_text(PAGE, FatFlushFat)
#pragma alloc_text(PAGE, FatFlushFile)
#pragma alloc_text(PAGE, FatFlushVolume)
#pragma alloc_text(PAGE, FatFsdFlushBuffers)
#pragma alloc_text(PAGE, FatHijackIrpAndFlushDevice)
#endif

//
//  Local procedure prototypes
//

IO_COMPLETION_ROUTINE FatFlushCompletionRoutine;

NTSTATUS
FatFlushCompletionRoutine (
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_reads_opt_(_Inexpressible_("varies")) PVOID Contxt
    );

IO_COMPLETION_ROUTINE FatHijackCompletionRoutine;

NTSTATUS
FatHijackCompletionRoutine (
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_reads_opt_(_Inexpressible_("varies")) PVOID Contxt
    );


_Function_class_(IRP_MJ_FLUSH_BUFFERS)
_Function_class_(DRIVER_DISPATCH)
NTSTATUS
FatFsdFlushBuffers (
    _In_ PVOLUME_DEVICE_OBJECT VolumeDeviceObject,
    _Inout_ PIRP Irp
    )

/*++

Routine Description:

    This routine implements the FSD part of Flush buffers.

Arguments:

    VolumeDeviceObject - Supplies the volume device object where the
        file being flushed exists

    Irp - Supplies the Irp being processed

Return Value:

    NTSTATUS - The FSD status for the IRP

--*/

{
    NTSTATUS Status;
    PIRP_CONTEXT IrpContext = NULL;

    BOOLEAN TopLevel;

    PAGED_CODE();

    DebugTrace(+1, Dbg, "FatFsdFlushBuffers\n", 0);

    //
    //  Call the common Cleanup routine, with blocking allowed if synchronous
    //

    FsRtlEnterFileSystem();

    TopLevel = FatIsIrpTopLevel( Irp );

    try {

        IrpContext = FatCreateIrpContext( Irp, CanFsdWait( Irp ) );

        Status = FatCommonFlushBuffers( IrpContext, Irp );

    } except(FatExceptionFilter( IrpContext, GetExceptionInformation() )) {

        //
        //  We had some trouble trying to perform the requested
        //  operation, so we'll abort the I/O request with
        //  the error status that we get back from the
        //  execption code
        //

        Status = FatProcessException( IrpContext, Irp, GetExceptionCode() );
    }

    if (TopLevel) { IoSetTopLevelIrp( NULL ); }

    FsRtlExitFileSystem();

    //
    //  And return to our caller
    //

    DebugTrace(-1, Dbg, "FatFsdFlushBuffers -> %08lx\n", Status);

    UNREFERENCED_PARAMETER( VolumeDeviceObject );

    return Status;
}


_Requires_lock_held_(_Global_critical_region_)    
NTSTATUS
FatCommonFlushBuffers (
    IN PIRP_CONTEXT IrpContext,
    IN PIRP Irp
    )

/*++

Routine Description:

    This is the common routine for flushing a buffer.

Arguments:

    Irp - Supplies the Irp to process

Return Value:

    NTSTATUS - The return status for the operation

--*/

{
    NTSTATUS Status;

    PIO_STACK_LOCATION IrpSp;

    PFILE_OBJECT FileObject;

    TYPE_OF_OPEN TypeOfOpen;
    PVCB Vcb;
    PFCB Fcb;
    PCCB Ccb;

    BOOLEAN VcbAcquired = FALSE;
    BOOLEAN FcbAcquired = FALSE;
    NTSTATUS Lost;

    PAGED_CODE();

    IrpSp = IoGetCurrentIrpStackLocation( Irp );

    DebugTrace(+1, Dbg, "FatCommonFlushBuffers\n", 0);
    DebugTrace( 0, Dbg, "Irp           = %p\n", Irp);
    DebugTrace( 0, Dbg, "->FileObject  = %p\n", IrpSp->FileObject);

    //
    //  Extract and decode the file object
    //

    FileObject = IrpSp->FileObject;
    TypeOfOpen = FatDecodeFileObject( FileObject, &Vcb, &Fcb, &Ccb );

    //
    //  CcFlushCache is always synchronous, so if we can't wait enqueue
    //  the irp to the Fsp.
    //

    if ( !FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT) ) {

        Status = FatFsdPostRequest( IrpContext, Irp );

        DebugTrace(-1, Dbg, "FatCommonFlushBuffers -> %08lx\n", Status );
        return Status;
    }

    Status = STATUS_SUCCESS;

    try {

#if (NTDDI_VERSION >= NTDDI_WIN8)

        if (FatDiskAccountingEnabled) {

            PETHREAD OriginatingThread = NULL;

            //
            //  Charge the flush to the originating thread.
            //  Try the Thread in Irp's tail first, if that is NULL, then charge
            //  the flush to current thread.
            //

            if ((Irp->Tail.Overlay.Thread != NULL) &&
                !IoIsSystemThread( Irp->Tail.Overlay.Thread )) {

                OriginatingThread = Irp->Tail.Overlay.Thread;

            } else {

                OriginatingThread = PsGetCurrentThread();
            }

            NT_ASSERT( OriginatingThread != NULL );

            PsUpdateDiskCounters( PsGetThreadProcess( OriginatingThread ),
                                  0,
                                  0,
                                  0,
                                  0,
                                  1 );
        }

#endif

        //
        //  Case on the type of open that we are trying to flush
        //

        switch (TypeOfOpen) {

        case VirtualVolumeFile:
        case EaFile:
        case DirectoryFile:
            DebugTrace(0, Dbg, "Flush that does nothing\n", 0);
            break;

        case UserFileOpen:

            DebugTrace(0, Dbg, "Flush User File Open\n", 0);

            (VOID)FatAcquireExclusiveFcb( IrpContext, Fcb );

            FcbAcquired = TRUE;

            FatVerifyFcb( IrpContext, Fcb );

            //
            //  If the file is cached then flush its cache
            //

            Status = FatFlushFile( IrpContext, Fcb, Flush );

            //
            //  Data that the lazy writer could not write, and that Windows has
            //  not written since, is lost: there is nothing left to flush.  It is
            //  told once.
            //

            Lost = FatxTakeMissing( Fcb->NonPaged );

            //
            //  The same for what the disk had accepted, if it has refused
            //  something before it was asked to empty its write cache.
            //

            if (NT_SUCCESS( Lost ) && FatxContentLost( Vcb, Fcb->NonPaged )) { Lost = STATUS_IO_DEVICE_ERROR; }

            InterlockedExchange( &Fcb->NonPaged->FatxSent, 0 );

            //
            //  Also flush the file's dirent in the parent directory if the file 
            //  flush worked.
            //

            if (NT_SUCCESS( Status )) {

                //
                //  Insure that we get the filesize to disk correctly.  This is
                //  benign if it was already good.
                //

                SetFlag(FileObject->Flags, FO_FILE_SIZE_CHANGED);


                FatUpdateDirentFromFcb( IrpContext, FileObject, Fcb, Ccb );

                ClearFlag(Fcb->FcbState, FCB_STATE_FLUSH_FAT);

                //
                //  Write the metadata, also what other requests have modified.
                //  The write cache of the disk is flushed below.
                //

                SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_THROUGH);
                FatUnpinRepinnedBcbs( IrpContext );

                Status = FatxMetaCheckpoint( IrpContext, Vcb );

                if (NT_SUCCESS( Status ) && FatxMetaLost( Vcb )) { Status = FatxMetaFlushDisk( IrpContext, Vcb ); }
            }

            //
            //  Without memory, pages can be lost after all: sending the same
            //  request again would not bring them back.
            //

            if (NT_SUCCESS( Status )) { Status = NT_SUCCESS( Lost ) ? FatxCheckDevice( Vcb ) : Lost; }
            else if ((Status == STATUS_INSUFFICIENT_RESOURCES) && !NT_SUCCESS( Lost )) { Status = Lost; }

            break;

        case UserDirectoryOpen:

            //
            //  If the user had opened the root directory then we'll
            //  oblige by flushing the volume.
            //

            if (NodeType(Fcb) != FAT_NTC_ROOT_DCB) {

                DebugTrace(0, Dbg, "Flush a directory does nothing\n", 0);
                break;
            }

        case UserVolumeOpen:

            DebugTrace(0, Dbg, "Flush User Volume Open, or root dcb\n", 0);

            //
            //  Acquire exclusive access to the Vcb.
            //

            {
                BOOLEAN Finished;
#pragma prefast( suppress:28931, "needed for debug build" )                
                Finished = FatAcquireExclusiveVcb( IrpContext, Vcb );
                NT_ASSERT( Finished );
            }

            VcbAcquired = TRUE;

            //
            //  After a dismount there is nothing cached.  The handle that has
            //  the lock writes directly to the disk, to format or to repair:
            //  only the disk has to be flushed, below.
            //

            if (FlagOn( Vcb->VcbState, VCB_STATE_FLAG_VOLUME_DISMOUNTED )) { break; }

            //
            //  A volume that was invalidated or removed, maybe while this request
            //  waited, was not flushed: what it had is lost.
            //

            if (Vcb->VcbCondition == VcbBad) { Status = STATUS_FILE_INVALID; break; }

            //
            //  Mark the volume clean and then flush the volume file,
            //  and then all directories
            //

            Status = FatFlushVolume( IrpContext, Vcb, Flush );

            if (NT_SUCCESS( Status )) { Status = FatxCheckDevice( Vcb ); }
            if (NT_SUCCESS( Status ) && FatxMetaLost( Vcb )) { Status = FatxMetaFlushDisk( IrpContext, Vcb ); }

            //
            //  If the volume was dirty, do the processing that the delayed
            //  callback would have done.
            //

            if (FlagOn(Vcb->VcbState, VCB_STATE_FLAG_VOLUME_DIRTY)) {

                //
                //  Cancel any pending clean volumes.
                //

                (VOID)KeCancelTimer( &Vcb->CleanVolumeTimer );
                (VOID)KeRemoveQueueDpc( &Vcb->CleanVolumeDpc );

                //
                //  The next modification must set the timer again, even if it
                //  comes within a second: see FatSetDirtyBcb.
                //

                Vcb->LastFatMarkVolumeDirtyCall.QuadPart = 0;

                //
                //  The volume is now clean, note it.
                //

                if (!FlagOn(Vcb->VcbState, VCB_STATE_FLAG_MOUNTED_DIRTY)) {

                    FatMarkVolume( IrpContext, Vcb, VolumeClean );
                    ClearFlag( Vcb->VcbState, VCB_STATE_FLAG_VOLUME_DIRTY );
                }

                //
                //  Unlock the volume if it is removable.
                //

                if (FlagOn(Vcb->VcbState, VCB_STATE_FLAG_REMOVABLE_MEDIA) &&
                    !FlagOn(Vcb->VcbState, VCB_STATE_FLAG_BOOT_OR_PAGING_FILE)) {

                    FatToggleMediaEjectDisable( IrpContext, Vcb, FALSE );
                }
            }

            break;

        default:
            
#pragma prefast( suppress:28159, "things are seriously wrong if we get here" )
            FatBugCheck( TypeOfOpen, 0, 0 );
        }

        FatUnpinRepinnedBcbs( IrpContext );

    } finally {

        DebugUnwind( FatCommonFlushBuffers );

        if (VcbAcquired) { FatReleaseVcb( IrpContext, Vcb ); }
        
        if (FcbAcquired) { FatReleaseFcb( IrpContext, Fcb ); }

        //
        //  If this is a normal termination then pass the request on
        //  to the target device object.
        //

        if (!AbnormalTermination()) {

#if (NTDDI_VERSION >= NTDDI_WIN8)
            if ((IrpSp->MinorFunction != IRP_MN_FLUSH_DATA_ONLY) &&
                (IrpSp->MinorFunction != IRP_MN_FLUSH_NO_SYNC)) {
#endif

                NTSTATUS DriverStatus;

                //
                //  Get the next stack location, and copy over the stack location
                //

                IoCopyCurrentIrpStackLocationToNext(Irp);

                //
                //  Set up the completion routine
                //

                IoSetCompletionRoutine( Irp,
                                        FatFlushCompletionRoutine,
                                        ULongToPtr( Status ),
                                        TRUE,
                                        TRUE,
                                        TRUE );

                //
                //  Send the request.
                //

                DriverStatus = IoCallDriver(Vcb->TargetDeviceObject, Irp);

                if ((DriverStatus == STATUS_PENDING) || 
                    (!NT_SUCCESS(DriverStatus) &&
                     (DriverStatus != STATUS_INVALID_DEVICE_REQUEST))) {

                    Status = DriverStatus;
                }

                Irp = NULL;

#if (NTDDI_VERSION >= NTDDI_WIN8)
            }
#endif

            //
            //  Complete the Irp if necessary and return to the caller.
            //

            FatCompleteRequest( IrpContext, Irp, Status );

        }

        DebugTrace(-1, Dbg, "FatCommonFlushBuffers -> %08lx\n", Status);
    }

    return Status;
}


_Requires_lock_held_(_Global_critical_region_)    
NTSTATUS
FatFlushDirectory (
    IN PIRP_CONTEXT IrpContext,
    IN PDCB Dcb,
    IN FAT_FLUSH_TYPE FlushType
    )

/*++

Routine Description:

    This routine non-recursively flushes a dcb tree.

Arguments:

    Dcb - Supplies the Dcb being flushed

    FlushType - Specifies the kind of flushing to perform
    
Return Value:

    VOID

--*/

{
    PFCB Fcb;
    PVCB Vcb;
    PFCB NextFcb;

    PDIRENT Dirent;
    PBCB DirentBcb = NULL;

    NTSTATUS Status;
    NTSTATUS ReturnStatus = STATUS_SUCCESS;

    BOOLEAN ClearWriteThroughOnExit = FALSE;
    BOOLEAN ClearWaitOnExit = FALSE;

    ULONG CorrectedFileSize = 0;
    ULONG DirentFileSize = 0;

    NTSTATUS FileStatus;

    PAGED_CODE();

    NT_ASSERT( FatVcbAcquiredExclusive(IrpContext, Dcb->Vcb) );

    DebugTrace(+1, Dbg, "FatFlushDirectory, Dcb = %p\n", Dcb);

    //
    //  First flush all the files, then the directories, to make sure all the
    //  file sizes and times get sets correctly on disk.
    //
    //  We also have to check here if the "Ea Data. Sf" fcb really
    //  corressponds to an existing file.
    //

    if (!FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_THROUGH)) {

        ClearWriteThroughOnExit = TRUE;
        SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_THROUGH);
    }

    if (!FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT)) {

        ClearWaitOnExit = TRUE;
        SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);
    }

    Vcb = Dcb->Vcb;
    Fcb = Dcb;

    while (Fcb != NULL) {

        NextFcb = FatGetNextFcbTopDown(IrpContext, Fcb, Dcb);

        if ( (NodeType( Fcb ) == FAT_NTC_FCB) &&
             !IsFileDeleted(IrpContext, Fcb)) {

            (VOID)FatAcquireExclusiveFcb( IrpContext, Fcb );

            ClearFlag( Vcb->VcbState, VCB_STATE_FLAG_DELETED_FCB );

            FileStatus = STATUS_SUCCESS;

            //
            //  Exception handler to catch and commute errors encountered
            //  doing the flush dance.  We may encounter corruption, and
            //  should continue flushing the volume as much as possible.
            //
            
            try {
                
                //
                //  Standard handler to release resources, etc.
                //
                
                try {
    
                    //
                    //  Make sure the Fcb is OK.
                    //
    
                    try {
    
                        FatVerifyFcb( IrpContext, Fcb );
    
                    } except( FsRtlIsNtstatusExpected(GetExceptionCode()) ?
                              EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH ) {
    
                        FatResetExceptionState( IrpContext );
                    }
    
                    //
                    //  If this Fcb is not good skip it.  Note that a 'continue'
                    //  here would be very expensive as we inside a try{} body.
                    //
    
                    if (Fcb->FcbCondition != FcbGood) {
    
                        try_leave( NOTHING);
                    }
    
                    //
                    //  In case a handle was never closed and the FS and AS are more
                    //  than a cluster different, do this truncate.
                    //
    
                    if ( FlagOn(Fcb->FcbState, FCB_STATE_TRUNCATE_ON_CLOSE) ) {


                        FatTruncateFileAllocation( IrpContext,
                                                   Fcb,
                                                   Fcb->Header.FileSize.LowPart );


                    }
    
                    //
                    //  Also compare the file's dirent in the parent directory
                    //  with the size information in the Fcb and update
                    //  it if neccessary.  As everywhere, the size only grows
                    //  over data that is on the disk: a file that is being
                    //  copied has its final size long before its content.  Only
                    //  a file with an open handle can be in this case, so
                    //  flushing it doesn't make the Fcb go away.
                    //

                    FatGetDirentFromFcbOrDcb( IrpContext,
                                              Fcb,
                                              FALSE,
                                              &Dirent,
                                              &DirentBcb );

                    DirentFileSize = FatxGetFileSize( Vcb, Dirent );
                    CorrectedFileSize = FatxFcbDiskSize( Fcb );

                    if (CorrectedFileSize > DirentFileSize) {

                        CorrectedFileSize = max( DirentFileSize, min( CorrectedFileSize, Fcb->Header.ValidDataLength.LowPart ));
                    }

                    if ((CorrectedFileSize > DirentFileSize) && (Fcb->UncleanCount != 0)) {

                        IO_STATUS_BLOCK Iosb;

                        FatUnpinBcb( IrpContext, DirentBcb );

                        Iosb.Status = FatFlushFile( IrpContext, Fcb, Flush );

                        if (!NT_SUCCESS( Iosb.Status )) { FatNormalizeAndRaiseStatus( IrpContext, Iosb.Status ); }

                        FatxMetaUnflushed( Vcb );

                        FatGetDirentFromFcbOrDcb( IrpContext,
                                                  Fcb,
                                                  FALSE,
                                                  &Dirent,
                                                  &DirentBcb );
                    }

                    if (CorrectedFileSize != DirentFileSize) {

                        FatSetDirtyBcb( IrpContext, DirentBcb, Vcb, TRUE );

                        FatxMetaLockDirent( IrpContext, Vcb, DirentBcb );
                        FatxSetFileSize( Vcb, Dirent, CorrectedFileSize );
                        FatxMetaUnlock( Vcb );
                    }

                    //
                    //  We must unpin the Bcb before the flush since we recursively tear up
                    //  the tree if Mm decides that the data section is no longer referenced
                    //  and the final close comes in for this file. If this parent has no
                    //  more children as a result, we will try to initiate teardown on it
                    //  and Cc will deadlock against the active count of this Bcb.
                    //
    
                    FatUnpinBcb( IrpContext, DirentBcb );
                    
                    //
                    //  Now flush the file.  Note that this may make the Fcb
                    //  go away if Mm dereferences its file object.
                    //
    
                    Status = FatFlushFile( IrpContext, Fcb, FlushType );
    
                    if (!NT_SUCCESS(Status)) {
    
                        ReturnStatus = FileStatus = Status;
                    }
    
                } finally {
    
                    FatUnpinBcb( IrpContext, DirentBcb );

                    //
                    //  FATX: a dismount throws away what could not be written,
                    //  and a shutdown leaves no time to try again.  Nobody looks
                    //  at the status in either case.  The other callers return
                    //  it, and the data stays in memory.
                    //

                    if (AbnormalTermination()) { FileStatus = NT_SUCCESS( IrpContext->ExceptionStatus ) ? STATUS_UNEXPECTED_IO_ERROR : IrpContext->ExceptionStatus; }

                    if (!NT_SUCCESS( FileStatus ) &&
                        ((FlushType == FlushAndInvalidate) || FatData.ShutdownStarted) &&
                        !FlagOn( Vcb->VcbState, VCB_STATE_FLAG_DELETED_FCB )) {

                        FatxReportLost( Vcb, Fcb, FileStatus );
                    }
    
                    //
                    //  Since we have the Vcb exclusive we know that if any closes
                    //  come in it is because the CcPurgeCacheSection caused the
                    //  Fcb to go away.
                    //
    
                    if ( !FlagOn(Vcb->VcbState, VCB_STATE_FLAG_DELETED_FCB) ) {
                        
                        FatReleaseFcb( (IRPCONTEXT), Fcb );
                    }
                }
            } except( (FsRtlIsNtstatusExpected( ReturnStatus = GetExceptionCode() ) != 0 ) ?
                       EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH ) {
                   FatResetExceptionState( IrpContext );
             }

        }

        Fcb = NextFcb;
    }

    //
    //  OK, now flush the directories, and with them the table: see FatxMeta.c.
    //

    try {

        FatUnpinRepinnedBcbs( IrpContext );

    } except(FatExceptionFilter( IrpContext, GetExceptionInformation() )) {

        ReturnStatus = IrpContext->ExceptionStatus;
        FatResetExceptionState( IrpContext );
    }

    Status = FatxMetaSync( IrpContext, Vcb, FALSE );

    if (!NT_SUCCESS( Status )) { ReturnStatus = Status; }

    Fcb = (FlushType == Flush) ? NULL : Dcb;

    while (Fcb != NULL) {

        NextFcb = FatGetNextFcbTopDown(IrpContext, Fcb, Dcb);

        if ( (NodeType( Fcb ) != FAT_NTC_FCB) &&
             !IsFileDeleted(IrpContext, Fcb) ) {

            //
            //  Make sure the Fcb is OK.
            //

            try {

                FatVerifyFcb( IrpContext, Fcb );

            } except( FsRtlIsNtstatusExpected(GetExceptionCode()) ?
                      EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH ) {

                FatResetExceptionState( IrpContext );
            }

            if (Fcb->FcbCondition == FcbGood) {

                Status = FatFlushFile( IrpContext, Fcb, FlushType );

                if (!NT_SUCCESS(Status)) {

                    ReturnStatus = Status;
                }
            }
        }

        Fcb = NextFcb;
    }

    if (ClearWriteThroughOnExit) {

        ClearFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_THROUGH);
    }
    if (ClearWaitOnExit) {

        ClearFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);
    }

    DebugTrace(-1, Dbg, "FatFlushDirectory -> 0x%08lx\n", ReturnStatus);

    return ReturnStatus;
}


NTSTATUS
FatFlushFat (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb
    )

/*++

Routine Description:

    This function writes the FAT and all that goes with it, and then lets the
    cache manager write the pages of the FAT that it still has as dirty.  The
    cache of the volume file can be purged after.

Arguments:

    Vcb - Supplies the Vcb whose FAT is being flushed
    
Return Value:

    VOID

--*/

{
    IO_STATUS_BLOCK Iosb;
    NTSTATUS ReturnStatus;

    PAGED_CODE();

    //
    //  If this volume is write protected, no need to flush.
    //

    if (FlagOn(Vcb->VcbState, VCB_STATE_FLAG_WRITE_PROTECTED)) {

        return STATUS_SUCCESS;
    }

    //
    //  Make sure the Vcb is OK.
    //

    try {

        FatVerifyVcb( IrpContext, Vcb );

    } except( FsRtlIsNtstatusExpected(GetExceptionCode()) ?
              EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH ) {

        FatResetExceptionState( IrpContext );
    }

    if (Vcb->VcbCondition != VcbGood) {

        return STATUS_FILE_INVALID;
    }

    ReturnStatus = FatxMetaSync( IrpContext, Vcb, FALSE );

    if (NT_SUCCESS( ReturnStatus )) {

        CcFlushCache( &Vcb->SectionObjectPointers, NULL, 0, &Iosb );
        ReturnStatus = Iosb.Status;
    }

    return ReturnStatus;
}


_Requires_lock_held_(_Global_critical_region_)
NTSTATUS
FatFlushVolume (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb,
    IN FAT_FLUSH_TYPE FlushType
    )

/*++

Routine Description:

    The following routine is used to flush a volume to disk, including the
    volume file, and ea file.

Arguments:

    Vcb - Supplies the volume being flushed

    FlushType - Specifies the kind of flushing to perform
    
Return Value:

    NTSTATUS - The Status from the flush.

--*/

{
    NTSTATUS Status;
    NTSTATUS ReturnStatus = STATUS_SUCCESS;

    PAGED_CODE();

    //
    //  If this volume is write protected, no need to flush.
    //

    if (FlagOn(Vcb->VcbState, VCB_STATE_FLAG_WRITE_PROTECTED)) {

        return STATUS_SUCCESS;
    }

    //
    //  Flush all the files and directories.
    //

    Status = FatFlushDirectory( IrpContext, Vcb->RootDcb, FlushType );

    if (!NT_SUCCESS(Status)) {

        ReturnStatus = Status;
    }

    //
    //  Now Flush the FAT
    //

    Status = (FlushType == Flush) ? FatxMetaSync( IrpContext, Vcb, FALSE ) : FatFlushFat( IrpContext, Vcb );

    if (!NT_SUCCESS(Status)) {

        ReturnStatus = Status;
    }

    //
    //  Unlock the volume if it is removable.
    //

    if (FlagOn(Vcb->VcbState, VCB_STATE_FLAG_REMOVABLE_MEDIA) &&
        !FlagOn(Vcb->VcbState, VCB_STATE_FLAG_BOOT_OR_PAGING_FILE)) {

        FatToggleMediaEjectDisable( IrpContext, Vcb, FALSE );
    }

    return ReturnStatus;
}


_Requires_lock_held_(_Global_critical_region_)    
NTSTATUS
FatFlushFile (
    IN PIRP_CONTEXT IrpContext,
    IN PFCB Fcb,
    IN FAT_FLUSH_TYPE FlushType
    )

/*++

Routine Description:

    This routine simply flushes the data section on a file.

Arguments:

    Fcb - Supplies the file being flushed

    FlushType - Specifies the kind of flushing to perform
    
Return Value:

    NTSTATUS - The Status from the flush.

--*/

{
    IO_STATUS_BLOCK Iosb;
    PVCB Vcb = Fcb->Vcb;
    LARGE_INTEGER Delay;
    ULONG Tries;
    BOOLEAN Mine = (BOOLEAN)!FlagOn( IrpContext->Flags, IRP_CONTEXT_FLAG_MUST_HAVE_MEMORY );
    LONG Was;

    PAGED_CODE();

    //
    //  The cache manager doesn't know the order that a directory needs.
    //

    if (NodeType( Fcb ) != FAT_NTC_FCB) {

        NTSTATUS Status = FatxMetaSync( IrpContext, Vcb, FALSE );

        if (!NT_SUCCESS( Status )) { return Status; }
    }

    //
    //  Without memory nothing was written, and the data is still there.  The
    //  caller can be a dismount or a shutdown, after which it is not: this tries
    //  again, for ten seconds at most.
    //
    //  The same when it is the system that has none: a page that the driver got is
    //  waited for in FatxPageWriteAgain, and given up there.
    //

    if (Mine) { FatxMustHaveMemory( IrpContext ); }

    Was = Fcb->NonPaged->FatxGivenUp;

    for (Tries = 0; ; Tries += 1) {

        CcFlushCache( &Fcb->NonPaged->SectionObjectPointers, NULL, 0, &Iosb );

        if ((Iosb.Status != STATUS_INSUFFICIENT_RESOURCES) || (Tries == 100) || FlagOn( Vcb->VcbState, VCB_STATE_FLAG_DELETED_FCB ) ||
            (Fcb->NonPaged->FatxGivenUp != Was)) { break; }

        Delay.QuadPart = -(LONGLONG)100 * 1000 * 10;
        (VOID)KeDelayExecutionThread( KernelMode, FALSE, &Delay );
    }

    if (Mine) { FatxCanFail( IrpContext ); }

    if ( !FlagOn( Vcb->VcbState, VCB_STATE_FLAG_DELETED_FCB )) {
    
        //
        //  Grab and release PagingIo to serialize ourselves with the lazy writer.
        //  This will work to ensure that all IO has completed on the cached
        //  data.
        //
        //  If we are to invalidate the file, now is the right time to do it.  Do
        //  it non-recursively so we don't thump children before their time.
        //
                
        ExAcquireResourceExclusiveLite( Fcb->Header.PagingIoResource, TRUE);
    
        if (FlushType == FlushAndInvalidate) {
    
            FatMarkFcbCondition( IrpContext, Fcb, FcbBad, FALSE );
        }
    
        ExReleaseResourceLite( Fcb->Header.PagingIoResource );
    }

    if (NT_SUCCESS( Iosb.Status )) { FatxTellMissing( Fcb ); }

    return Iosb.Status;
}


NTSTATUS
FatHijackIrpAndFlushDevice (
    IN PIRP_CONTEXT IrpContext,
    IN PIRP Irp,
    IN PDEVICE_OBJECT TargetDeviceObject
    )

/*++

Routine Description:

    This routine is called when we need to send a flush to a device but
    we don't have a flush Irp.  What this routine does is make a copy
    of its current Irp stack location, but changes the Irp Major code
    to a IRP_MJ_FLUSH_BUFFERS amd then send it down, but cut it off at
    the knees in the completion routine, fix it up and return to the
    user as if nothing had happened.

Arguments:

    Irp - The Irp to hijack

    TargetDeviceObject - The device to send the request to.

Return Value:

    NTSTATUS - The Status from the flush in case anybody cares.

--*/

{
    KEVENT Event;
    NTSTATUS Status;
    PIO_STACK_LOCATION NextIrpSp;

    PAGED_CODE();
    
    UNREFERENCED_PARAMETER( IrpContext );
    
    //
    //  Get the next stack location, and copy over the stack location
    //

    IoCopyCurrentIrpStackLocationToNext(Irp);

    NextIrpSp = IoGetNextIrpStackLocation( Irp );
    NextIrpSp->MajorFunction = IRP_MJ_FLUSH_BUFFERS;
    NextIrpSp->MinorFunction = 0;

    //
    //  Set up the completion routine
    //

    KeInitializeEvent( &Event, NotificationEvent, FALSE );

    IoSetCompletionRoutine( Irp,
                            FatHijackCompletionRoutine,
                            &Event,
                            TRUE,
                            TRUE,
                            TRUE );

    //
    //  Send the request.
    //

    Status = IoCallDriver( TargetDeviceObject, Irp );

    if (Status == STATUS_PENDING) {

        KeWaitForSingleObject( &Event, Executive, KernelMode, FALSE, NULL );

        Status = Irp->IoStatus.Status;
    }

    //
    //  If the driver doesn't support flushes, return SUCCESS.
    //

    if (Status == STATUS_INVALID_DEVICE_REQUEST) {
        Status = STATUS_SUCCESS;
    }

    if (!NT_SUCCESS( Status ) && (Status != STATUS_INSUFFICIENT_RESOURCES)) { FatxRefused( IrpContext->Vcb ); }

    Irp->IoStatus.Status = 0;
    Irp->IoStatus.Information = 0;

    return Status;
}


//
//  Local support routine
//

NTSTATUS
FatFlushCompletionRoutine (
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp,
    IN PVOID Contxt
    )

{
    NTSTATUS Status = (NTSTATUS) (ULONG_PTR) Contxt;
    
    if ( Irp->PendingReturned ) {

        IoMarkIrpPending( Irp );
    }

    //
    //  If the Irp got STATUS_INVALID_DEVICE_REQUEST, normalize it
    //  to STATUS_SUCCESS.
    //

    if (NT_SUCCESS(Irp->IoStatus.Status) ||
        (Irp->IoStatus.Status == STATUS_INVALID_DEVICE_REQUEST)) {

        Irp->IoStatus.Status = Status;

    } else if ((DeviceObject != NULL) && (Irp->IoStatus.Status != STATUS_INSUFFICIENT_RESOURCES)) {

        FatxRefused( &((PVOLUME_DEVICE_OBJECT)DeviceObject)->Vcb );
    }

    UNREFERENCED_PARAMETER( Contxt );

    return STATUS_SUCCESS;
}

//
//  Local support routine
//

NTSTATUS
FatHijackCompletionRoutine (
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_reads_opt_(_Inexpressible_("varies")) PVOID Contxt
    )

{
    //
    //  Set the event so that our call will wake up.
    //

    KeSetEvent( (PKEVENT)Contxt, 0, FALSE );

    UNREFERENCED_PARAMETER( DeviceObject );
    UNREFERENCED_PARAMETER( Irp );

    return STATUS_MORE_PROCESSING_REQUIRED;
}

