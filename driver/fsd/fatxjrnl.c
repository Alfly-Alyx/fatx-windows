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

    The rule: before a request can leave something half done on the disk, what
    it touches is in the journal, on the disk.  An entry goes away when no
    request that wrote in the journal is still running and everything they
    wrote has left the write cache of the disk, a few seconds after the last
    modification.

    The journal never replaces the order of the writes, see FatxWriteBarrier:
    a volume whose journal is lost is still valid.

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
    //  For each entry of Journal.b.files, the request that has finished with
    //  it, or FILE_OPEN_ENTRY or FILE_CLOSED_ENTRY.
    //

    PVOID Closer[FXJ_FILES];

    fxj Journal;

} FATX_JOURNAL, *PFATX_JOURNAL;

#define FILE_OPEN_ENTRY         ((PVOID)0)
#define FILE_CLOSED_ENTRY       ((PVOID)1)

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
#pragma alloc_text(PAGE, FatxJournalLocked)
#pragma alloc_text(PAGE, FatxJournalDamaged)
#pragma alloc_text(PAGE, FatxJournalHasFile)
#pragma alloc_text(PAGE, FatxJournalEndRequest)
#pragma alloc_text(PAGE, FatxJournalDereference)
#pragma alloc_text(PAGE, FatxIsJournalDirent)
#endif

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
    IN ULONGLONG Where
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
    //  The volume can be waiting for a verification while it is mounted.
    //

    SetFlag( IoGetNextIrpStackLocation( Irp )->Flags, SL_OVERRIDE_VERIFY_VOLUME );

    Status = IoCallDriver( Device, Irp );

    if (Status == STATUS_PENDING) {

        (VOID)KeWaitForSingleObject( &Event, Executive, KernelMode, FALSE, NULL );
        Status = Iosb.Status;
    }

    return Status;
}

static int Transfer( PFATX_JOURNAL J, UCHAR Major, ULONGLONG Where, PUCHAR Buffer, size_t Length )
{
    while (Length != 0) {

        ULONG Now = (ULONG)min( Length, 0x10000 );

        if (!NT_SUCCESS( DiskIo( J->Device, Major, Buffer, Now, Where ))) { return 1; }

        Buffer += Now; Where += Now; Length -= Now;
    }

    return 0;
}

static int JRead( void *c, uint64_t o, void *b, size_t n ) { return Transfer( c, IRP_MJ_READ, o, b, n ); }
static int JWrite( void *c, uint64_t o, const void *b, size_t n ) { return Transfer( c, IRP_MJ_WRITE, o, (PUCHAR)b, n ); }

static int JFlush( void *c )
{
    NTSTATUS Status = DiskIo( ((PFATX_JOURNAL)c)->Device, IRP_MJ_FLUSH_BUFFERS, NULL, 0, 0 );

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

        Vcb->FatxJournal = J;
    }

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
            (VOID)FatFlushFat( IrpContext, Vcb );
            CcPurgeCacheSection( &Vcb->SectionObjectPointers, NULL, 0, FALSE );

            Vcb->FatxUntouched = FALSE;
            (VOID)FatxJournalOpen( IrpContext, Vcb, VolumeSize, FALSE );

            FatTearDownAllocationSupport( IrpContext, Vcb );
            FatSetupAllocationSupport( IrpContext, Vcb );

            FatxTrimOpen( Vcb );
        }

        Vcb->FatxUntouched = FALSE;

        FatxLog( "volume %p : premiere ecriture demandee", Vcb );

        if (Damaged || Vcb->FatxDamaged) { FatxJournalDamaged( Vcb ); }

    } finally {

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
//  With the lock, which this drops: writes the journal, or raises.
//

static VOID Commit( PIRP_CONTEXT IrpContext, PFATX_JOURNAL J )
{
    int Error = fxj_commit( &J->Journal );

    if (Error) { J->Hold = TRUE; }

    Release( J );

    if (Error) {

        FatxLogError( FATXLOG_NAME, "ecriture du journal refusee", STATUS_IO_DEVICE_ERROR );
        FatNormalizeAndRaiseStatus( IrpContext, STATUS_IO_DEVICE_ERROR );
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

    if (fxj_mark( &J->Journal, Cluster - 1, Count )) { Commit( IrpContext, J ); } else { Release( J ); }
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
    int Changed = 0;

    PAGED_CODE();

    if (J == NULL) { return; }

    Acquire( J );
    Enter( IrpContext, J );

    for (Index = 0; FatGetNextMcbEntry( Vcb, Mcb, Index, &Vbo, &Lbo, &ByteCount ); Index += 1) {

        ULONG Skip = (Vbo < StartingVbo) ? min( StartingVbo - Vbo, ByteCount ) : 0;
        ULONG Count = (ULONG)(((ULONGLONG)(ByteCount - Skip) + (1 << Shift) - 1) >> Shift);

        if ((Lbo != 0) && (Skip < ByteCount)) {

            Changed |= fxj_mark( &J->Journal, FatGetIndexFromLbo( Vcb, Lbo + Skip ) - 1, Count );
        }
    }

    if (Changed) { Commit( IrpContext, J ); } else { Release( J ); }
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
    longer than the size in the dirent until the last cleanup.

--*/

{
    PFATX_JOURNAL J = Vcb->FatxJournal;
    PULONG Files;
    ULONG i;
    ULONG Free = FXJ_FILES;
    BOOLEAN Closed = FALSE;

    PAGED_CODE();

    if (J == NULL) { return; }

    FirstCluster -= 1;
    Files = J->Journal.b.files;

    Acquire( J );
    Enter( IrpContext, J );

    for (i = 0; i < FXJ_FILES; i += 1) {

        if (Files[i] == FirstCluster) {

            J->Closer[i] = FILE_OPEN_ENTRY;
            Release( J );
            return;
        }

        if (Files[i] == 0) { if (Free == FXJ_FILES) { Free = i; } }
        else if (J->Closer[i] == FILE_CLOSED_ENTRY) { Closed = TRUE; }
    }

    //
    //  The requests of the closed entries have ended.  What they wrote must
    //  leave the cache of the disk before the entries go away.
    //

    if ((Free == FXJ_FILES) && Closed && !J->Hold && (JFlush( J ) == 0)) {

        for (i = 0; i < FXJ_FILES; i += 1) {

            if (J->Closer[i] == FILE_CLOSED_ENTRY) { Files[i] = 0; J->Closer[i] = FILE_OPEN_ENTRY; Free = i; }
        }
    }

    if (Free == FXJ_FILES) {

        //
        //  Too many files grow at the same time.  An interruption can leave
        //  this one with more clusters than its size needs, as without journal.
        //

        if (!J->FullLogged) { J->FullLogged = TRUE; FatxLog( "journal du volume %p plein : fichier non note", Vcb ); }
        Release( J );
        return;
    }

    Files[Free] = FirstCluster;
    J->Closer[Free] = FILE_OPEN_ENTRY;
    Commit( IrpContext, J );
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
    needs, or when the file has no more clusters.

--*/

{
    PFATX_JOURNAL J = Vcb->FatxJournal;
    ULONG i;

    PAGED_CODE();

    if ((J == NULL) || (FirstCluster == 0)) { return; }

    Acquire( J );

    for (i = 0; i < FXJ_FILES; i += 1) {

        if ((J->Journal.b.files[i] == FirstCluster - 1) && (J->Closer[i] == FILE_OPEN_ENTRY)) {

            Enter( IrpContext, J );
            J->Closer[i] = IrpContext;
        }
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

    Acquire( J );
    Enter( IrpContext, J );

    //
    //  The end of the move before this one must not be in the cache of the disk.
    //

    if (b->move && (DestinationDirent != NULL)) { (VOID)JFlush( J ); }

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
    being locked or dismounted.  It empties the cache of the disk, and then the
    journal if no request is using it.

--*/

{
    PFATX_JOURNAL J = Vcb->FatxJournal;
    fxj_block *b;
    ULONG i;
    BOOLEAN Changed;
    BOOLEAN Quiet;

    PAGED_CODE();

    if (J == NULL) {

        (VOID)FatxDiskRequest( Vcb, NULL, 0, 0 );
        return;
    }

    b = &J->Journal.b;

    Acquire( J );

    //
    //  The owner of a locked volume can be formatting it.
    //

    Quiet = (J->Users == 0) && !J->Hold && !(FlagOn( Vcb->VcbState, VCB_STATE_FLAG_LOCKED ) && (IrpContext->OriginatingIrp == NULL));

    if (Quiet) { FatxTrimSnapshot( Vcb ); }

    if (JFlush( J ) != 0) {

        if (Quiet) { FatxTrimForget( Vcb ); }

    } else if (Quiet) {

        Changed = (b->move != 0);
        b->move = 0;

        for (i = 0; i < sizeof(b->regions); i += 1) { if (b->regions[i]) { b->regions[i] = 0; Changed = TRUE; } }

        //
        //  A file that is still open can have more clusters than its size needs.
        //

        for (i = 0; i < FXJ_FILES; i += 1) {

            if (b->files[i] && (J->Closer[i] == FILE_CLOSED_ENTRY)) { b->files[i] = 0; J->Closer[i] = FILE_OPEN_ENTRY; Changed = TRUE; }
        }

        if (Changed && fxj_commit( &J->Journal )) { J->Hold = TRUE; }

        //
        //  Nothing on the disk points to the clusters that were freed.  Other
        //  requests can go on between two commands.
        //

        while (!J->Hold && !(FlagOn( Vcb->VcbState, VCB_STATE_FLAG_LOCKED ) && (IrpContext->OriginatingIrp == NULL)) && FatxTrimSend( Vcb )) {

            Release( J );
            Acquire( J );
        }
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

    PAGED_CODE();

    //
    //  What can't be read then is not a defect of the volume.
    //

    if (Vcb->FatxMoved) { return; }

    if (!Vcb->FatxDamaged) {

        FatxLog( "volume %p abime : reparation conseillee", Vcb );
        Vcb->FatxDamaged = TRUE;
        FatxNotifyDamaged( Vcb );
    }

    if ((J == NULL) || Vcb->FatxUntouched || FlagOn( Vcb->VcbState, VCB_STATE_FLAG_WRITE_PROTECTED | VCB_STATE_FLAG_LOCKED )) { return; }

    Acquire( J );

    if (!FlagOn( J->Journal.b.flags, FXJ_DAMAGED )) {

        SetFlag( J->Journal.b.flags, FXJ_DAMAGED );
        if (fxj_commit( &J->Journal )) { J->Hold = TRUE; }
    }

    Release( J );
}


VOID
FatxJournalLocked (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine is called when the volume has just been locked: its owner can
    write on it.  When it returns no TRIM is running, and none will start.

--*/

{
    PFATX_JOURNAL J = Vcb->FatxJournal;

    PAGED_CODE();

    if (J == NULL) { return; }

    Acquire( J );
    FatxTrimForget( Vcb );
    Release( J );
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

        if ((J->Journal.b.files[i] == FirstCluster - 1) && (J->Closer[i] == FILE_OPEN_ENTRY)) { Found = TRUE; }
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


VOID
FatxJournalEndRequest (
    IN PIRP_CONTEXT IrpContext
    )
{
    PFATX_JOURNAL J = IrpContext->FatxJournal;
    ULONG i;

    PAGED_CODE();

    if (J == NULL) { return; }

    IrpContext->FatxJournal = NULL;

    Acquire( J );

    for (i = 0; i < FXJ_FILES; i += 1) {

        if (J->Closer[i] == IrpContext) { J->Closer[i] = FILE_CLOSED_ENTRY; }
    }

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
