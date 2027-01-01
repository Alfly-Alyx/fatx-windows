/*++

Copyright (c) 2026 FATX for Windows contributors
SPDX-License-Identifier: MIT

This file is not part of the fastfat sample: see LICENSE at the root.

Module Name:

    FatxJrnl.c

Abstract:

    This module keeps the journal of the operations in progress of a volume, in
    the file fatxfsd.jnl of its root directory.  The format and the recovery
    are in core/fatx_journal.c.

    The rule: before something half done can be on the disk, what it touches is
    in the journal, on the disk.  The requests only note it in memory, and each
    checkpoint of FatxMeta.c begins with the journal.  An entry goes away when
    no request that wrote in the journal is still running and everything they
    wrote has left the write cache of the disk, a few seconds after the last
    modification.

    The journal never replaces the order of the writes, see FatxMeta.c: a volume
    whose journal is lost is still valid.

--*/

#include "fatprocs.h"
#include "../../core/fatx_journal.h"

#define BugCheckFileId                   (0x00200000)
#define Dbg                              (DEBUG_TRACE_VERFYSUP)

typedef struct _FATX_JOURNAL {

    //
    //  A synchronization event and not a mutex: the holder does disk I/O, that
    //  needs APCs.  The callers are all in a critical region.
    //

    KEVENT Lock;

    LONG References;                    // the Vcb and every request in Users
    ULONG Users;                        // requests that are not finished
    BOOLEAN Hold;                       // something was not written: keep all entries
    BOOLEAN FullLogged;
    PDEVICE_OBJECT Device;

    //
    //  For each entry of Journal.b.files: the file has the length of its chain
    //  in the cache, or also in a checkpoint that can still be in the write
    //  cache of the disk, and the entry as it is on the disk.
    //

    UCHAR Closed[FXJ_FILES];
    ULONG Written[FXJ_FILES];
    BOOLEAN Changed;                    // the regions are not on the disk yet
    BOOLEAN NoMemory;                   // the last request did not leave

    PVCB Vcb;                           // once it is mounted, see JWrite
    fxj Journal;

} FATX_JOURNAL, *PFATX_JOURNAL;

#ifdef ALLOC_PRAGMA
#pragma alloc_text(PAGE, FatxJournalProves)
#pragma alloc_text(PAGE, FatxJournalOpen)
#pragma alloc_text(PAGE, FatxWake)
#pragma alloc_text(PAGE, FatxTryWake)
#pragma alloc_text(PAGE, FatxJournalClusters)
#pragma alloc_text(PAGE, FatxJournalMcb)
#pragma alloc_text(PAGE, FatxJournalFile)
#pragma alloc_text(PAGE, FatxJournalFileDone)
#pragma alloc_text(PAGE, FatxJournalMove)
#pragma alloc_text(PAGE, FatxJournalIdle)
#pragma alloc_text(PAGE, FatxJournalBefore)
#pragma alloc_text(PAGE, FatxJournalAfter)
#pragma alloc_text(PAGE, FatxJournalFlushed)
#pragma alloc_text(PAGE, FatxJournalLocked)
#pragma alloc_text(PAGE, FatxJournalDamaged)
#pragma alloc_text(PAGE, FatxJournalHasFile)
#pragma alloc_text(PAGE, FatxJournalSame)
#pragma alloc_text(PAGE, FatxJournalEndRequest)
#pragma alloc_text(PAGE, FatxJournalDereference)
#pragma alloc_text(PAGE, FatxIsJournalDirent)
#endif

#define FILE_OPEN_STILL     (0)
#define FILE_DONE           (1)
#define FILE_WRITTEN        (2)

static VOID Acquire( PFATX_JOURNAL J ) { (VOID)KeWaitForSingleObject( &J->Lock, Executive, KernelMode, FALSE, NULL ); }
static VOID Release( PFATX_JOURNAL J ) { KeSetEvent( &J->Lock, 0, FALSE ); }

//
//  The I/O of core/fatx_journal.c
//

static
NTSTATUS
DiskIo (
    IN PDEVICE_OBJECT Device,
    IN UCHAR Major,
    IN PVOID Buffer,
    IN ULONG Length,
    IN ULONGLONG Where,
    IN BOOLEAN Override
    )
{
    PIRP Irp;
    KEVENT Event;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    LARGE_INTEGER Offset;

    Offset.QuadPart = Where;
    KeInitializeEvent( &Event, NotificationEvent, FALSE );

    Irp = IoBuildSynchronousFsdRequest( Major, Device, Length ? Buffer : NULL, Length, Length ? &Offset : NULL, &Event, &Iosb );

    if (Irp == NULL) { return STATUS_INSUFFICIENT_RESOURCES; }

    //
    //  The volume can be waiting for a verification while it is mounted.  Later
    //  nothing may be written before it: the medium can be another one.
    //

    if (Override) { SetFlag( IoGetNextIrpStackLocation( Irp )->Flags, SL_OVERRIDE_VERIFY_VOLUME ); }

    Status = IoCallDriver( Device, Irp );

    if (Status == STATUS_PENDING) {

        (VOID)KeWaitForSingleObject( &Event, Executive, KernelMode, FALSE, NULL );
        Status = Iosb.Status;
    }

    FatxNoteStatus( Status );
    return Status;
}

static BOOLEAN Override( PFATX_JOURNAL J ) { return (BOOLEAN)((J->Vcb == NULL) || (J->Vcb->VerifyThread == KeGetCurrentThread())); }

static int Transfer( PFATX_JOURNAL J, UCHAR Major, ULONGLONG Where, PUCHAR Buffer, size_t Length )
{
    while (Length != 0) {

        ULONG Now = (ULONG)min( Length, 0x10000 );

        NTSTATUS Status = DiskIo( J->Device, Major, Buffer, Now, Where, Override( J ) );

        J->NoMemory = (BOOLEAN)(Status == STATUS_INSUFFICIENT_RESOURCES);
        if (!NT_SUCCESS( Status )) { return 1; }

        Buffer += Now; Where += Now; Length -= Now;
    }

    return 0;
}

static int JRead( void *c, uint64_t o, void *b, size_t n ) { return Transfer( c, IRP_MJ_READ, o, b, n ); }
static int JWrite( void *c, uint64_t o, const void *b, size_t n ) { return Transfer( c, IRP_MJ_WRITE, o, (PUCHAR)b, n ); }

static int JFlush( void *c )
{
    NTSTATUS Status = DiskIo( ((PFATX_JOURNAL)c)->Device, IRP_MJ_FLUSH_BUFFERS, NULL, 0, 0, Override( c ) );

    ((PFATX_JOURNAL)c)->NoMemory = (BOOLEAN)(Status == STATUS_INSUFFICIENT_RESOURCES);

    //
    //  Not all devices have a cache to flush.
    //

    return !NT_SUCCESS( Status ) && (Status != STATUS_INVALID_DEVICE_REQUEST) && (Status != STATUS_NOT_SUPPORTED);
}

static void *JAlloc( void *c, size_t n ) { UNREFERENCED_PARAMETER( c ); return ExAllocatePoolWithTag( PagedPool, n, 'jtaF' ); }
static void JFree( void *c, void *p ) { UNREFERENCED_PARAMETER( c ); ExFreePool( p ); }


BOOLEAN
FatxJournalProves (
    IN PVCB Vcb,
    IN ULONGLONG VolumeSize,
    IN ULONG BytesPerSector
    )

/*++

Routine Description:

    This routine looks for a journal that was written for this size of the
    volume, and is where this size puts it.  Nothing is written.

--*/

{
    PFATX_JOURNAL J;
    fatx_io Io = { 0 };
    BOOLEAN Proves;

    PAGED_CODE();

    J = ExAllocatePoolWithTag( NonPagedPoolNx, sizeof(FATX_JOURNAL), 'jtaF' );

    if (J == NULL) { return FALSE; }

    RtlZeroMemory( J, sizeof(FATX_JOURNAL) );
    J->Device = Vcb->TargetDeviceObject;

    Io.ctx = J; Io.read = JRead; Io.flush = JFlush; Io.alloc = JAlloc; Io.release = JFree;

    Proves = (BOOLEAN)fxj_proves( &Io, VolumeSize, BytesPerSector );

    ExFreePool( J );

    return Proves;
}


BOOLEAN
FatxJournalOpen (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb,
    IN ULONGLONG VolumeSize,
    IN BOOLEAN WriteProtected
    )

/*++

Routine Description:

    This routine is called during the mount, before anything but the header is
    in the cache.  It finishes or undoes what was interrupted, and creates the
    journal if the volume has none.

    A volume without a journal is mounted all the same.

    With Vcb->FatxUntouched nothing is written.  If something should be, it is
    left for FatxWake.

Return Value:

    BOOLEAN - TRUE if the disk may have been modified.

--*/

{
    PFATX_JOURNAL J;
    fatx_io Io = { 0 };
    fxj_report Report;
    int Error;

    PAGED_CODE();

    if (FATX_READ_ONLY || !FatxLogVolumeJournal || WriteProtected) { return FALSE; }

    J = ExAllocatePoolWithTag( NonPagedPoolNx, sizeof(FATX_JOURNAL), 'jtaF' );

    if (J == NULL) { return FALSE; }

    RtlZeroMemory( J, sizeof(FATX_JOURNAL) );
    KeInitializeEvent( &J->Lock, SynchronizationEvent, TRUE );
    J->References = 1;
    J->Device = Vcb->TargetDeviceObject;
    ObReferenceObject( J->Device );

    Io.ctx = J; Io.read = JRead; Io.write = Vcb->FatxUntouched ? NULL : JWrite; Io.flush = JFlush; Io.alloc = JAlloc; Io.release = JFree;

    Error = fxj_open( &J->Journal, &Io, VolumeSize, Vcb->Bpb.BytesPerSector, &Report );

    J->Journal.io.write = JWrite;
    Vcb->FatxNoJournalYet = (BOOLEAN)(Vcb->FatxUntouched && (Error == FATX_EROFS));

    if (Report.ran) {

        FatxLog( "reprise du volume %p%s : %s (%d), %u clusters liberes, %u fichiers ajustes, %u deplacements termines",
                 Vcb, Report.damaged ? " (journal illisible, volume entier)" : "", Error ? "impossible, verification conseillee" : "terminee",
                 Error, Report.freed, Report.trimmed, Report.moves );
    }

    //
    //  An unplug is not a defect: it ends here.  What could not be finished
    //  is one, and so is what was noted during an earlier mount.
    //

    Vcb->FatxRootBroken = (BOOLEAN)(Report.root != 0);
    Vcb->FatxDamaged = Error ? (BOOLEAN)((Report.ran != 0) || (Report.root != 0)) : BooleanFlagOn( J->Journal.b.flags, FXJ_DAMAGED );

    if (Vcb->FatxNoJournalYet && FlagOn( J->Journal.b.flags, FXJ_DAMAGED )) { Vcb->FatxDamaged = TRUE; }

    if (Vcb->FatxDamaged) { FatxLog( "volume %p abime : reparation conseillee", Vcb ); }

    if (Error) {

        if (Vcb->FatxNoJournalYet) { FatxLog( "volume %p : rien n'est ecrit avant la premiere ecriture demandee", Vcb ); }
        else if (!Report.ran) { FatxLog( "volume %p sans journal (%d)", Vcb, Error ); }

        FatxJournalDereference( J );

    } else {

        LARGE_INTEGER Time;

        //
        //  A copy of the disk, made before this mount or used elsewhere, never has
        //  this: see FatxJournalSame.
        //

        KeQuerySystemTime( &Time );
        J->Journal.b.mark = (ULONG)(KeQueryPerformanceCounter( NULL ).QuadPart ^ (Time.QuadPart >> 10) ^ (ULONG_PTR)J);

        J->Vcb = Vcb;
        Vcb->FatxJournal = J;
    }

    //
    //  What the mount before this one has left in the write cache of the disk
    //  must not be lost after something newer is written.  If the disk refuses,
    //  the first checkpoint tries again: see FatxMetaOpen.
    //

    if (!Vcb->FatxUntouched && (Vcb->FatxJournal != NULL)) { (VOID)JFlush( J ); }

    return TRUE;
}


VOID
FatxWake (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine is called before the first request that can change the volume,
    without any resource.  Nothing was written on it since its mount if it was
    found by its place on the disk only: the disk can belong to a system that
    leaves no signature, like VeraCrypt.  This is where the volume becomes an
    ordinary one.

    What the mount has left is done now: the recovery, and the creation of the
    journal.  They change the disk without the cache, so everything is read
    again after, as when the medium of a drive was changed and is the same.

--*/

{
    BOOLEAN Damaged;
    BOOLEAN Later = FALSE;
    ULONGLONG VolumeSize = 0;

    PAGED_CODE();

    if (!Vcb->FatxUntouched) { return; }

    SetFlag( IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT );

    (VOID)FatAcquireExclusiveVcb( IrpContext, Vcb );

    if (!Vcb->FatxUntouched || (Vcb->VcbCondition != VcbGood) ||
        FlagOn( Vcb->VcbState, VCB_STATE_FLAG_WRITE_PROTECTED | VCB_STATE_FLAG_LOCKED )) {

        FatReleaseVcb( IrpContext, Vcb );
        return;
    }

    FatAcquireExclusiveVolume( IrpContext, Vcb );

    try {

        Damaged = Vcb->FatxDamaged;

        if (Vcb->FatxNoJournalYet) {

            NTSTATUS Status = FatxQueryVolumeSize( IrpContext, Vcb->TargetDeviceObject, &VolumeSize );

            if (!NT_SUCCESS( Status )) { FatNormalizeAndRaiseStatus( IrpContext, Status ); }

            FatMarkFcbCondition( IrpContext, Vcb->RootDcb, FcbNeedsToBeVerified, TRUE );
            FatPurgeReferencedFileObjects( IrpContext, Vcb->RootDcb, Flush );
            Status = FatFlushFat( IrpContext, Vcb ); if (!NT_SUCCESS( Status )) { FatNormalizeAndRaiseStatus( IrpContext, Status ); }
            { ULONG Left = FATX_PURGE_WAIT; if (!FatxPurge( &Vcb->SectionObjectPointers, NULL, &Left )) { FatRaiseStatus( IrpContext, STATUS_INSUFFICIENT_RESOURCES ); } }

            //
            //  Without memory the next request that modifies does all this again.
            //

            Later = TRUE;

            if (Vcb->FatxJournal == NULL) {

                LONG MemoryRefused = FatxMemoryRefused;

                Vcb->FatxUntouched = FALSE;
                (VOID)FatxJournalOpen( IrpContext, Vcb, VolumeSize, FALSE );

                if ((Vcb->FatxJournal == NULL) && (MemoryRefused != FatxMemoryRefused)) {

                    Vcb->FatxDamaged = Damaged;
                    FatRaiseStatus( IrpContext, STATUS_INSUFFICIENT_RESOURCES );
                }
            }

            FatTearDownAllocationSupport( IrpContext, Vcb );
            FatSetupAllocationSupport( IrpContext, Vcb );

            FatxTrimOpen( Vcb );
            Later = FALSE;
        }

        Vcb->FatxUntouched = FALSE;

        FatxLog( "volume %p : premiere ecriture demandee", Vcb );

        if (Damaged || Vcb->FatxDamaged) { FatxJournalDamaged( Vcb ); }

    } finally {

        if (Later) { Vcb->FatxUntouched = TRUE; Vcb->FatxNoJournalYet = TRUE; }

        FatReleaseVolume( IrpContext, Vcb );
        FatReleaseVcb( IrpContext, Vcb );
    }
}


VOID
FatxTryWake (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb
    )
{
    PAGED_CODE();

    try {

        FatxWake( IrpContext, Vcb );

    } except( FsRtlIsNtstatusExpected(GetExceptionCode()) ?
              EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH ) {

        FatResetExceptionState( IrpContext );
    }
}


VOID
FatxJournalDereference (
    IN struct _FATX_JOURNAL *J
    )
{
    PAGED_CODE();

    if ((J != NULL) && (InterlockedDecrement( &J->References ) == 0)) {

        ObDereferenceObject( J->Device );
        ExFreePool( J );
    }
}

//
//  With the lock: the request is a user of the journal until it ends.
//

static VOID Enter( PIRP_CONTEXT IrpContext, PFATX_JOURNAL J )
{
    if (IrpContext->FatxJournal == NULL) {

        IrpContext->FatxJournal = J;
        J->Users += 1;
        InterlockedIncrement( &J->References );
    }
}

//
//  With the lock: writes the journal, and empties the cache of the disk.
//

static NTSTATUS Write( PVCB Vcb, PFATX_JOURNAL J )
{
    int Error = FATX_EIO;
    ULONG Tries;

    //
    //  Nothing goes to another medium, nor after the volume was given up.
    //

    if ((Vcb->VcbCondition != VcbGood) || FatxMediumChanged( Vcb )) { return STATUS_IO_DEVICE_ERROR; }

    //
    //  A refusal while it is written can throw it away: see FatxMeta.c.  The
    //  same copy is then written again, the other one is the last that is
    //  certain.
    //

    for (Tries = 0; Tries < 4; Tries += 1) {

        LONG Refusals = Vcb->FatxRefusals;
        int Copy = J->Journal.copy;

        Error = fxj_commit( &J->Journal );

        //
        //  The last copy that is certain is still there, and the same one will be
        //  written the next time.
        //

        if (Error && J->NoMemory) { return STATUS_INSUFFICIENT_RESOURCES; }

        if (Error) { if (!FatxMediumChanged( Vcb )) { FatxRefused( Vcb ); } break; }
        if (Refusals == Vcb->FatxRefusals) { break; }

        J->Journal.copy = Copy;
        Error = FATX_EIO;
    }

    if (Error) {

        J->Hold = TRUE;

    } else {

        RtlCopyMemory( J->Written, J->Journal.b.files, sizeof(J->Written) );
        J->Changed = FALSE;
    }

    return Error ? STATUS_IO_DEVICE_ERROR : STATUS_SUCCESS;
}

//
//  The same, and drops the lock, or raises.
//

static VOID Commit( PIRP_CONTEXT IrpContext, PFATX_JOURNAL J )
{
    NTSTATUS Status = Write( IrpContext->Vcb, J );

    Release( J );

    if (!NT_SUCCESS( Status )) {

        FatxLogError( FATXLOG_NAME, "ecriture du journal refusee", Status );
        FatNormalizeAndRaiseStatus( IrpContext, Status );
    }
}


VOID
FatxJournalClusters (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb,
    IN ULONG Cluster,
    IN ULONG Count
    )

/*++

Routine Description:

    This routine must be called before the table entries of clusters change.

Arguments:

    Cluster - Supplies the first one, with the numbers of this driver (from 2).

--*/

{
    PFATX_JOURNAL J = Vcb->FatxJournal;

    PAGED_CODE();

    if (J == NULL) { return; }

    Acquire( J );
    Enter( IrpContext, J );

    if (fxj_mark( &J->Journal, Cluster - 1, Count )) { J->Changed = TRUE; }

    Release( J );
}


VOID
FatxJournalMcb (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb,
    IN PLARGE_MCB Mcb,
    IN ULONG StartingVbo
    )

/*++

Routine Description:

    This routine must be called before the clusters of a file, from StartingVbo,
    are cut from its chain or its dirent.

--*/

{
    PFATX_JOURNAL J = Vcb->FatxJournal;
    ULONG Shift = Vcb->AllocationSupport.LogOfBytesPerCluster;
    ULONG Index;
    ULONG ByteCount;
    VBO Vbo;
    LBO Lbo;
    PAGED_CODE();

    if (J == NULL) { return; }

    Acquire( J );
    Enter( IrpContext, J );

    for (Index = 0; FatGetNextMcbEntry( Vcb, Mcb, Index, &Vbo, &Lbo, &ByteCount ); Index += 1) {

        ULONG Skip = (Vbo < StartingVbo) ? min( StartingVbo - Vbo, ByteCount ) : 0;
        ULONG Count = (ULONG)(((ULONGLONG)(ByteCount - Skip) + (1 << Shift) - 1) >> Shift);

        if ((Lbo != 0) && (Skip < ByteCount)) {

            if (fxj_mark( &J->Journal, FatGetIndexFromLbo( Vcb, Lbo + Skip ) - 1, Count )) { J->Changed = TRUE; }
        }
    }

    Release( J );
}


VOID
FatxJournalFile (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb,
    IN ULONG FirstCluster
    )

/*++

Routine Description:

    This routine must be called before the chain of a file grows: it stays
    longer than the size in the dirent until the last cleanup.  The caller must
    not have the lock of FatxMeta.c, and what it has done so far must be valid.

--*/

{
    PFATX_JOURNAL J = Vcb->FatxJournal;
    PULONG Files;
    ULONG i;
    ULONG Free;
    BOOLEAN Closed;
    ULONG Tries;

    PAGED_CODE();

    if (J == NULL) { return; }

    FirstCluster -= 1;
    Files = J->Journal.b.files;

    for (Tries = 0; ; Tries += 1) {

        Acquire( J );
        Enter( IrpContext, J );

        Free = FXJ_FILES;
        Closed = FALSE;

        for (i = 0; i < FXJ_FILES; i += 1) {

            if (Files[i] == FirstCluster) {

                J->Closed[i] = FILE_OPEN_STILL;
                Release( J );
                return;
            }

            if (Files[i] == 0) { if (Free == FXJ_FILES) { Free = i; } }
            else if (J->Closed[i] != FILE_OPEN_STILL) { Closed = TRUE; }
        }

        if ((Free != FXJ_FILES) || !Closed || J->Hold || (Tries != 0)) { break; }

        //
        //  The closed entries go away when what they are for is on the disk.
        //

        Release( J );

        {
            NTSTATUS Status = FatxMetaCheckpoint( IrpContext, Vcb );

            if (NT_SUCCESS( Status )) { Status = FatxMetaFlushDisk( IrpContext, Vcb ); }
            if (!NT_SUCCESS( Status )) { FatNormalizeAndRaiseStatus( IrpContext, FatxNotAgain( Status )); }
        }
    }

    if (Free == FXJ_FILES) {

        //
        //  Too many files grow at the same time.  An interruption can leave
        //  this one with more clusters than its size needs, as without journal.
        //

        if (!J->FullLogged) { J->FullLogged = TRUE; FatxLog( "journal du volume %p plein : fichier non note", Vcb ); }

    } else {

        Files[Free] = FirstCluster;
        J->Closed[Free] = FILE_OPEN_STILL;
    }

    Release( J );
}


VOID
FatxJournalFileDone (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb,
    IN ULONG FirstCluster
    )

/*++

Routine Description:

    This routine is called when the chain of a file has the length that its size
    needs, or when the file has no more clusters.  Only the cache has to know it.

--*/

{
    PFATX_JOURNAL J = Vcb->FatxJournal;
    ULONG i;

    PAGED_CODE();

    UNREFERENCED_PARAMETER( IrpContext );

    if ((J == NULL) || (FirstCluster == 0)) { return; }

    Acquire( J );

    for (i = 0; i < FXJ_FILES; i += 1) {

        if (J->Journal.b.files[i] == FirstCluster - 1) { J->Closed[i] = FILE_DONE; }
    }

    Release( J );
}


VOID
FatxJournalMove (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb,
    IN LBO Source,
    IN PDIRENT SourceDirent,
    IN LBO Destination,
    IN PDIRENT DestinationDirent
    )

/*++

Routine Description:

    This routine must be called before the new dirent of a moved file is written.
    The caller has the Vcb exclusive: there is one move at a time, and those
    before are finished.

    With DestinationDirent NULL the move is finished and on the disk.

--*/

{
    PFATX_JOURNAL J = Vcb->FatxJournal;
    fxj_block *b;

    PAGED_CODE();

    if (J == NULL) { return; }

    b = &J->Journal.b;

    //
    //  The end of the move before this one must be on the disk.
    //

    if (b->move && (DestinationDirent != NULL)) { FatxWriteBarrier( IrpContext, Vcb ); }

    Acquire( J );
    Enter( IrpContext, J );

    b->move = (DestinationDirent != NULL);

    if (DestinationDirent != NULL) {

        b->move_first = FatxGetFirstCluster( Vcb, SourceDirent );
        if (b->move_first != 0) { b->move_first -= 1; }
        b->move_src = Source;
        b->move_dst = Destination;
        b->move_srchash = fxj_hash( (PUCHAR)SourceDirent );
        b->move_dsthash = fxj_hash( (PUCHAR)DestinationDirent );
    }

    Commit( IrpContext, J );
}


VOID
FatxJournalIdle (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine is called when the volume has been idle for a few seconds, or is
    being locked or dismounted.  It writes what the cache has, empties the cache
    of the disk, and then the journal if no request is using it.

--*/

{
    PFATX_JOURNAL J = Vcb->FatxJournal;
    fxj_block *b;
    ULONG i;
    BOOLEAN Changed;
    BOOLEAN Quiet;
    BOOLEAN Written;

    PAGED_CODE();

    if (J == NULL) {

        (VOID)FatxMetaSync( IrpContext, Vcb, FALSE );
        (VOID)FatxMetaFlushDisk( IrpContext, Vcb );
        return;
    }

    //
    //  Give back the clusters that were freed first, so that the disk is told
    //  about them now.
    //

    if (FatxMetaWaiting( Vcb ) != 0) {

        if (NT_SUCCESS( FatxMetaSync( IrpContext, Vcb, FALSE ))) { (VOID)FatxMetaFlushDisk( IrpContext, Vcb ); }
    }

    b = &J->Journal.b;

    //
    //  With the lock nothing is modified until the journal is empty.
    //

    Written = (BOOLEAN)NT_SUCCESS( FatxMetaSync( IrpContext, Vcb, TRUE ));

    Acquire( J );

    //
    //  The owner of a locked volume can be formatting it.
    //

    Quiet = Written && (J->Users == 0) && !J->Hold && !(FlagOn( Vcb->VcbState, VCB_STATE_FLAG_LOCKED ) && (IrpContext->OriginatingIrp == NULL));

    if (Quiet) { FatxTrimSnapshot( Vcb ); }

    if (FatxMediumChanged( Vcb )) { Quiet = FALSE; } else if (JFlush( J ) != 0) { if (J->NoMemory) { Quiet = FALSE; } else { FatxRefused( Vcb ); } }

    if (FatxMetaLost( Vcb )) {

        if (Quiet) { FatxTrimForget( Vcb ); }

    } else if (Quiet) {

        Changed = J->Changed || (b->move != 0);
        b->move = 0;

        for (i = 0; i < sizeof(b->regions); i += 1) { if (b->regions[i]) { b->regions[i] = 0; Changed = TRUE; } }

        //
        //  A file that is still open can have more clusters than its size needs.
        //

        for (i = 0; i < FXJ_FILES; i += 1) {

            if (b->files[i] && J->Closed[i]) { b->files[i] = 0; }
            if (b->files[i] != J->Written[i]) { Changed = TRUE; }
        }

        //
        //  Without memory the disk keeps entries that do no harm, until the next
        //  time.
        //

        if (Changed && (Write( Vcb, J ) == STATUS_INSUFFICIENT_RESOURCES)) { J->Changed = TRUE; Quiet = FALSE; }

        //
        //  Nothing on the disk points to the clusters that were freed.  The
        //  caller sends them with FatxTrimSend, when it has no lock any more.
        //

        if (Quiet && !J->Hold) { FatxTrimSettled( Vcb ); }
    }

    Release( J );
    FatxMetaUnlock( Vcb );

    FatxMetaRelease( IrpContext, Vcb );
}


BOOLEAN
FatxJournalBefore (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine is called by a checkpoint, with its lock, before it writes the
    metadata.  It raises if the journal can't be written.

Return Value:

    BOOLEAN - TRUE if the write cache of the disk was emptied.

--*/

{
    PFATX_JOURNAL J = Vcb->FatxJournal;
    PULONG Files;
    BOOLEAN Needed;
    ULONG i;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    if (J == NULL) { return FALSE; }

    Files = J->Journal.b.files;

    Acquire( J );

    try {

        Needed = J->Changed;

        for (i = 0; i < FXJ_FILES; i += 1) {

            BOOLEAN New;
            BOOLEAN Freed;

            if ((Files[i] == 0) || (Files[i] == J->Written[i])) { continue; }

            //
            //  A file that the disk doesn't know yet arrives with its size.  One
            //  that has no cluster any more has nothing too long.
            //

            if (J->Closed[i]) {

                FatxMetaState( Vcb, Files[i] + 1, &New, &Freed );
                if (New || Freed) { Files[i] = 0; continue; }
            }

            Needed = TRUE;
        }

        if (Needed) { Status = Write( Vcb, J ); }

    } finally {

        Release( J );
    }

    if (!NT_SUCCESS( Status )) { ExRaiseStatus( Status ); }

    return Needed;
}


VOID
FatxJournalAfter (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine is called by a checkpoint, with its lock, after it has written
    everything.  The closed entries are for nothing any more, once this has left
    the write cache of the disk.

--*/

{
    PFATX_JOURNAL J = Vcb->FatxJournal;
    ULONG i;

    PAGED_CODE();

    if ((J == NULL) || J->Hold) { return; }

    Acquire( J );

    for (i = 0; i < FXJ_FILES; i += 1) { if (J->Closed[i] == FILE_DONE) { J->Closed[i] = FILE_WRITTEN; } }

    Release( J );
}


VOID
FatxJournalFlushed (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine is called, with the lock of FatxMeta.c, after the write cache
    of the disk was emptied.  The entries only go away in memory: on the disk
    they do no harm.

--*/

{
    PFATX_JOURNAL J = Vcb->FatxJournal;
    ULONG i;

    PAGED_CODE();

    if ((J == NULL) || J->Hold) { return; }

    Acquire( J );

    for (i = 0; i < FXJ_FILES; i += 1) {

        if (J->Closed[i] == FILE_WRITTEN) { J->Journal.b.files[i] = 0; J->Closed[i] = FILE_OPEN_STILL; }
    }

    Release( J );
}


VOID
FatxJournalDamaged (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine is called when the volume needs a repair.  It stays noted in
    the journal until ufatx.dll has repaired the volume, or until it is
    formatted.  Without journal it is only kept until the volume goes away.

--*/

{
    PFATX_JOURNAL J = Vcb->FatxJournal;
    BOOLEAN Found = FALSE;

    PAGED_CODE();

    //
    //  What can't be read then is not a defect of the volume.
    //

    if (Vcb->FatxMoved) { return; }

    if (!Vcb->FatxDamaged) {

        FatxLog( "volume %p abime : reparation conseillee", Vcb );
        Vcb->FatxDamaged = TRUE;
        FatxNotifyDamaged( Vcb );
        Found = TRUE;
    }

    if ((J != NULL) && !Vcb->FatxUntouched && !FlagOn( Vcb->VcbState, VCB_STATE_FLAG_WRITE_PROTECTED | VCB_STATE_FLAG_LOCKED )) {

        Acquire( J );

        if (!FlagOn( J->Journal.b.flags, FXJ_DAMAGED )) {

            SetFlag( J->Journal.b.flags, FXJ_DAMAGED );
            (VOID)Write( Vcb, J );
        }

        Release( J );
    }

    //
    //  Found while the volume is in use, once for each mount: Windows doesn't
    //  look again by itself.
    //

    if (Found && (InterlockedExchange( &Vcb->FatxAlerted, 1 ) == 0)) { (VOID)FatxAlert( Vcb ); }
}


VOID
FatxJournalLocked (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine is called when the volume has just been locked: its owner can
    write on it.  No TRIM is running, see FatLockVolumeInternal, and none will
    start.

--*/

{
    PFATX_JOURNAL J = Vcb->FatxJournal;

    PAGED_CODE();

    if (J == NULL) { return; }

    Acquire( J );
    FatxTrimForget( Vcb );
    Release( J );
}


int
FatxJournalSame (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine tells if the disk has what was last written in the journal.  Two
    media with the same header can be copies of each other.

Return Value:

    int - 1 if it has, also without journal, 0 if it has not, or an error.

--*/

{
    PFATX_JOURNAL J = Vcb->FatxJournal;
    int Same;

    PAGED_CODE();

    if (J == NULL) { return 1; }

    Acquire( J );
    Same = fxj_same( &J->Journal );
    Release( J );

    return Same;
}


BOOLEAN
FatxJournalHasFile (
    IN PVCB Vcb,
    IN ULONG FirstCluster
    )

/*++

Routine Description:

    This routine tells if FatxJournalFile was called for a file that is still
    open.  The caller has the file exclusive.

--*/

{
    PFATX_JOURNAL J = Vcb->FatxJournal;
    ULONG i;
    BOOLEAN Found = FALSE;

    PAGED_CODE();

    if (J == NULL) { return FALSE; }

    Acquire( J );

    for (i = 0; i < FXJ_FILES; i += 1) {

        if ((J->Journal.b.files[i] == FirstCluster - 1) && !J->Closed[i]) { Found = TRUE; }
    }

    Release( J );
    return Found;
}


VOID
FatxJournalHold (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine is called when metadata was not written to the disk.  The
    entries stay until the volume is mounted again.

--*/

{
    if (Vcb->FatxJournal != NULL) { Vcb->FatxJournal->Hold = TRUE; }
}


BOOLEAN
FatxJournalHeld (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine tells if the journal keeps all its entries, or is not there.

--*/

{
    return (Vcb->FatxJournal == NULL) || Vcb->FatxJournal->Hold;
}


VOID
FatxJournalEndRequest (
    IN PIRP_CONTEXT IrpContext
    )
{
    PFATX_JOURNAL J = IrpContext->FatxJournal;

    PAGED_CODE();

    if (J == NULL) { return; }

    IrpContext->FatxJournal = NULL;

    Acquire( J );

    J->Users -= 1;
    Release( J );

    FatxJournalDereference( J );
}


BOOLEAN
FatxIsJournalDirent (
    IN PVCB Vcb,
    IN PDCB Dcb,
    IN PDIRENT Dirent
    )

/*++

Routine Description:

    This routine tells if a dirent is the journal, or the content of a link, that
    nobody can open or see while the volume is mounted.

--*/

{
    ULONG i;

    PAGED_CODE();

    if (FatxLinkIsChild( Dcb, Dirent )) { return TRUE; }

    if ((Vcb->FatxJournal == NULL) || (NodeType( Dcb ) != FAT_NTC_ROOT_DCB) || (Dirent->NameLength != sizeof(FXJ_NAME) - 1)) { return FALSE; }

    for (i = 0; i < sizeof(FXJ_NAME) - 1; i += 1) {

        if ((Dirent->Name[i] | 0x20) != (FXJ_NAME[i] | 0x20)) { return FALSE; }
    }

    return TRUE;
}
