/*++

Copyright (c) 2026 FATX for Windows contributors
SPDX-License-Identifier: MIT

This file is not part of the fastfat sample: see LICENSE at the root.

Module Name:

    FatxTrim.c

Abstract:

    This module tells a disk which clusters are no longer in use (TRIM), so that
    an SSD stays fast.

    A disk may destroy what it has been told is unused, and it does so at once.
    The rule is then: a cluster is given to the disk only if nothing on the disk
    points to it any more, and nobody takes it before the disk has answered.

      - Pending has the clusters that were freed.  FatAllocateDiskSpace takes
        them out when it gives them to a file again.

      - A few seconds after the last modification, FatxJournalIdle finds that no
        request that modifies the volume is running.  Pending then becomes
        Ready, the write cache of the disk is flushed, and the journal is
        emptied: no dirent, table entry or journal entry on the disk has the
        clusters of Ready.

      - The clusters of a command are taken out of Ready and out of the bitmap
        before the command is sent, see FatxMetaTrimming.  They only come back
        when the disk has answered.

    No lock is held while a command is sent and until its answer.  What is under
    us can need to create or modify a file of this volume before it answers:
    BitLocker does.  So nobody waits for a command with a lock either, except an
    allocation that has no other cluster left, for a few seconds.

    Without the journal of the volume there is no TRIM.

--*/

#include "fatprocs.h"
#include "../vol/fatxctl.h"

#define BugCheckFileId                   (0x00220000)
#define Dbg                              (DEBUG_TRACE_FSCTRL)

#define TRIM_RANGES         (256)           // in one command
#define TRIM_MAX_RUNS       (0x20000)       // what doesn't fit is only told by FatxTrimVolume
#define TRIM_SMALL          (0x20000000)    // 512 MB free
#define TRIM_SCAN           (0x10000)       // clusters that one FSCTL_FATX_TRIM looks at

typedef struct _FATX_TRIM {

    //
    //  From cluster number to itself, so that neighbours are merged.
    //

    LARGE_MCB Mcb[2];
    ULONG Pending;                          // index of Pending, the other one is Ready
    BOOLEAN Settled;                        // the disk was flushed since they were exchanged

    //
    //  With the lock of the bitmap.  Idle is signaled when no command is sent,
    //  Gone when nobody has the reference of FatxTrimHold.
    //

    BOOLEAN Sending;
    ULONG Stopped;                          // callers of FatxTrimStop
    KEVENT Idle;
    KEVENT Gone;

    ULONGLONG BytesSent;
    ULONG CommandsSent;
    NTSTATUS LastStatus;

    struct {
        DEVICE_MANAGE_DATA_SET_ATTRIBUTES Attributes;
        DEVICE_DATA_SET_RANGE Range[TRIM_RANGES];
    } Command;

} FATX_TRIM, *PFATX_TRIM;

#ifdef ALLOC_PRAGMA
#pragma alloc_text(PAGE, FatxTrimOpen)
#pragma alloc_text(PAGE, FatxTrimClose)
#pragma alloc_text(PAGE, FatxTrimSnapshot)
#pragma alloc_text(PAGE, FatxTrimForget)
#pragma alloc_text(PAGE, FatxTrimSettled)
#pragma alloc_text(PAGE, FatxTrimReady)
#pragma alloc_text(PAGE, FatxTrimHold)
#pragma alloc_text(PAGE, FatxTrimLetGo)
#pragma alloc_text(PAGE, FatxTrimStop)
#pragma alloc_text(PAGE, FatxTrimStart)
#pragma alloc_text(PAGE, FatxTrimSend)
#pragma alloc_text(PAGE, FatxTrimVolume)
#endif

static VOID LockTrim( PVCB Vcb ) { ExAcquireFastMutexUnsafe( &Vcb->FreeClusterBitMapMutex ); }
static VOID UnlockTrim( PVCB Vcb ) { ExReleaseFastMutexUnsafe( &Vcb->FreeClusterBitMapMutex ); }


static
NTSTATUS
Control (
    IN PDEVICE_OBJECT Device,
    IN ULONG Code,
    IN PVOID Input,
    IN ULONG InputLength,
    OUT PVOID Output OPTIONAL,
    IN ULONG OutputLength,
    OUT PULONG_PTR Information,
    IN BOOLEAN Override
    )
{
    PIRP Irp;
    KEVENT Event;
    IO_STATUS_BLOCK Iosb = { 0 };
    NTSTATUS Status;

    KeInitializeEvent( &Event, NotificationEvent, FALSE );

    Irp = IoBuildDeviceIoControlRequest( Code, Device, Input, InputLength, Output, OutputLength, FALSE, &Event, &Iosb );

    if (Irp == NULL) { return STATUS_INSUFFICIENT_RESOURCES; }

    if (Override) { SetFlag( IoGetNextIrpStackLocation( Irp )->Flags, SL_OVERRIDE_VERIFY_VOLUME ); }

    Status = IoCallDriver( Device, Irp );

    if (Status == STATUS_PENDING) {

        (VOID)KeWaitForSingleObject( &Event, Executive, KernelMode, FALSE, NULL );
        Status = Iosb.Status;
    }

    FatxNoteStatus( Status );
    *Information = Iosb.Information;
    return Status;
}


VOID
FatxTrimOpen (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine is called during the mount, after FatxJournalOpen.  Nothing is
    done on a disk that doesn't know TRIM.

--*/

{
    STORAGE_PROPERTY_QUERY Query = { 0 };
    DEVICE_TRIM_DESCRIPTOR Descriptor = { 0 };
    ULONG_PTR Information;
    PFATX_TRIM T;

    PAGED_CODE();

    if ((Vcb->FatxJournal == NULL) || (Vcb->FatxTrim != NULL)) { return; }

    Query.PropertyId = StorageDeviceTrimProperty;
    Query.QueryType = PropertyStandardQuery;

    if (!NT_SUCCESS( Control( Vcb->TargetDeviceObject, IOCTL_STORAGE_QUERY_PROPERTY, &Query, sizeof(Query), &Descriptor, sizeof(Descriptor), &Information, TRUE )) ||
        (Information < sizeof(Descriptor)) || !Descriptor.TrimEnabled) {

        return;
    }

    T = ExAllocatePoolWithTag( NonPagedPoolNx, sizeof(FATX_TRIM), 'ttaF' );

    if (T == NULL) { return; }

    RtlZeroMemory( T, sizeof(FATX_TRIM) );
    KeInitializeEvent( &T->Idle, NotificationEvent, TRUE );
    KeInitializeEvent( &T->Gone, NotificationEvent, TRUE );

    try {

        FsRtlInitializeLargeMcb( &T->Mcb[0], PagedPool );

        try {

            FsRtlInitializeLargeMcb( &T->Mcb[1], PagedPool );
            Vcb->FatxTrim = T;

        } finally {

            if (AbnormalTermination()) { FsRtlUninitializeLargeMcb( &T->Mcb[0] ); }
        }

    } except (EXCEPTION_EXECUTE_HANDLER) {

        ExFreePool( T );
        return;
    }

    FatxLog( "volume %p : TRIM actif", Vcb );
}


VOID
FatxTrimClose (
    IN PVCB Vcb
    )
{
    PFATX_TRIM T = Vcb->FatxTrim;

    PAGED_CODE();

    if (T != NULL) {

        if (T->CommandsSent != 0) { FatxLog( "volume %p : %I64u octets rendus au disque par TRIM", Vcb, T->BytesSent ); }

        Vcb->FatxTrim = NULL;
        FsRtlUninitializeLargeMcb( &T->Mcb[0] );
        FsRtlUninitializeLargeMcb( &T->Mcb[1] );
        ExFreePool( T );
    }
}


VOID
FatxTrimFreed (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb,
    IN ULONG Cluster,
    IN ULONG Count
    )

/*++

Routine Description:

    This routine must be called with the free cluster bitmap locked, for
    clusters that nothing on the disk refers to any more.  Without a journal
    the disk is not told.

--*/

{
    PFATX_TRIM T = Vcb->FatxTrim;

    UNREFERENCED_PARAMETER( IrpContext );

    if ((T == NULL) || (Vcb->FatxJournal == NULL)) { return; }

    if (FsRtlNumberOfRunsInLargeMcb( &T->Mcb[T->Pending] ) >= TRIM_MAX_RUNS) { return; }

    try {

        (VOID)FsRtlAddLargeMcbEntry( &T->Mcb[T->Pending], Cluster, Cluster, Count );

    } except (EXCEPTION_EXECUTE_HANDLER) {

        //
        //  Not enough memory: the disk is not told.
        //

        NOTHING;
    }
}


static VOID Forget( PFATX_TRIM T )
{
    FsRtlTruncateLargeMcb( &T->Mcb[0], 0 );
    FsRtlTruncateLargeMcb( &T->Mcb[1], 0 );
}


VOID
FatxTrimTaken (
    IN PVCB Vcb,
    IN ULONG Cluster,
    IN ULONG Count
    )

/*++

Routine Description:

    This routine must be called with the free cluster bitmap locked, when
    clusters are reserved.

--*/

{
    PFATX_TRIM T = Vcb->FatxTrim;

    if (T == NULL) { return; }

    try {

        FsRtlRemoveLargeMcbEntry( &T->Mcb[0], Cluster, Count );
        FsRtlRemoveLargeMcbEntry( &T->Mcb[1], Cluster, Count );

    } except (EXCEPTION_EXECUTE_HANDLER) {

        //
        //  Splitting a run needs memory.  Emptying the maps doesn't.
        //

        Forget( T );
    }
}


VOID
FatxTrimSnapshot (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine is called with the lock of the journal and no user of the
    journal, before the cache of the disk is flushed.

--*/

{
    PFATX_TRIM T = Vcb->FatxTrim;

    PAGED_CODE();

    if (T == NULL) { return; }

    LockTrim( Vcb );

    T->Settled = FALSE;

    //
    //  Something can be left of a Ready that was interrupted.  It is still
    //  right, and Pending waits for the next time.
    //

    if (FsRtlNumberOfRunsInLargeMcb( &T->Mcb[T->Pending ^ 1] ) == 0) { T->Pending ^= 1; }

    UnlockTrim( Vcb );
}


VOID
FatxTrimForget (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine is called with the lock of the journal, when somebody else will
    write on the volume or when a flush has failed.

--*/

{
    PAGED_CODE();

    if (Vcb->FatxTrim == NULL) { return; }

    LockTrim( Vcb );
    Forget( Vcb->FatxTrim );
    UnlockTrim( Vcb );
}


VOID
FatxTrimSettled (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine is called with the lock of the journal, once the flush that
    followed FatxTrimSnapshot has worked and the journal is empty.

--*/

{
    PFATX_TRIM T = Vcb->FatxTrim;

    PAGED_CODE();

    if (T == NULL) { return; }

    LockTrim( Vcb );
    T->Settled = TRUE;
    UnlockTrim( Vcb );
}


static BOOLEAN MaySend( PVCB Vcb )

/*++

    With the lock of the bitmap.

--*/

{
    PFATX_TRIM T = Vcb->FatxTrim;

    return T->Settled && !T->Sending && (T->Stopped == 0) &&
           (Vcb->VcbCondition == VcbGood) &&
           !FlagOn( Vcb->Vpb->RealDevice->Flags, DO_VERIFY_VOLUME ) &&
           !FlagOn( Vcb->VcbState, VCB_STATE_FLAG_LOCKED | VCB_STATE_FLAG_SHUTDOWN | VCB_STATE_FLAG_VOLUME_DISMOUNTED ) &&
           !FatxJournalHeld( Vcb ) &&
           (FsRtlNumberOfRunsInLargeMcb( &T->Mcb[T->Pending ^ 1] ) != 0);
}


BOOLEAN
FatxTrimReady (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine tells if FatxTrimSend has something to do.

--*/

{
    BOOLEAN Ready;

    PAGED_CODE();

    if (Vcb->FatxTrim == NULL) { return FALSE; }

    LockTrim( Vcb );
    Ready = MaySend( Vcb );
    UnlockTrim( Vcb );

    return Ready;
}


BOOLEAN
FatxTrimHold (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine takes a reference of the Vpb, so that the structures stay while
    FatxTrimSend works without any lock.  The caller has the global lock.

Return Value:

    BOOLEAN - FALSE if there is nothing to send, or if somebody else does.

--*/

{
    BOOLEAN Held = FALSE;

    PAGED_CODE();

    if (Vcb->FatxTrim == NULL) { return FALSE; }

    LockTrim( Vcb );

    if (MaySend( Vcb ) && (KeReadStateEvent( &Vcb->FatxTrim->Gone ) != 0)) {

        KeClearEvent( &Vcb->FatxTrim->Gone );
        FatPnpAdjustVpbRefCount( Vcb, 1 );
        Held = TRUE;
    }

    UnlockTrim( Vcb );

    return Held;
}


VOID
FatxTrimLetGo (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine gives back the reference of FatxTrimHold.  The caller has the
    global lock exclusive: nobody can delete the Vcb meanwhile.

--*/

{
    PAGED_CODE();

    FatPnpAdjustVpbRefCount( Vcb, (ULONG)-1 );
    KeSetEvent( &Vcb->FatxTrim->Gone, 0, FALSE );
}


BOOLEAN
FatxTrimStop (
    IN PVCB Vcb,
    IN ULONG Seconds,
    IN BOOLEAN Reference
    )

/*++

Routine Description:

    This routine is called before something that a TRIM would destroy: somebody
    else will write on the volume.  No command starts until FatxTrimStart, that
    must always be called after.  The caller must not have a lock that is needed
    to create or modify a file, unless it only waits a few seconds.

Arguments:

    Reference - Supplies whether the reference of FatxTrimHold must be gone too.
        The caller has not the global lock then.

Return Value:

    BOOLEAN - FALSE if a command is still running after this time.

--*/

{
    PFATX_TRIM T = Vcb->FatxTrim;
    LARGE_INTEGER Time;

    PAGED_CODE();

    if (T == NULL) { return TRUE; }

    LockTrim( Vcb );
    T->Stopped += 1;
    UnlockTrim( Vcb );

    Time.QuadPart = -(LONGLONG)Seconds * 1000 * 1000 * 10;

    if ((KeWaitForSingleObject( &T->Idle, Executive, KernelMode, FALSE, &Time ) == STATUS_SUCCESS) &&
        (!Reference || (KeWaitForSingleObject( &T->Gone, Executive, KernelMode, FALSE, &Time ) == STATUS_SUCCESS))) { return TRUE; }

    FatxLog( "volume %p : le disque n'a pas repondu au TRIM en %u s", Vcb, Seconds );
    return FALSE;
}


VOID
FatxTrimStart (
    IN PVCB Vcb
    )
{
    PAGED_CODE();

    if (Vcb->FatxTrim == NULL) { return; }

    LockTrim( Vcb );
    NT_ASSERT( Vcb->FatxTrim->Stopped != 0 );
    Vcb->FatxTrim->Stopped -= 1;
    UnlockTrim( Vcb );
}


static ULONG Collect( PVCB Vcb, PULONGLONG Bytes )

/*++

    Prepares a command with clusters of Ready, that nobody can get any more.

--*/

{
    PFATX_TRIM T = Vcb->FatxTrim;
    PLARGE_MCB Ready;
    ULONG Shift = Vcb->AllocationSupport.LogOfBytesPerCluster;
    ULONG Ranges = 0;
    ULONG Index;
    ULONG Left;
    LONGLONG Vbn;
    LONGLONG Lbn;
    LONGLONG Count;

    *Bytes = 0;

    (VOID)ExAcquireResourceSharedLite( &Vcb->ChangeBitMapResource, TRUE );
    FatxMetaLock( Vcb );
    LockTrim( Vcb );

    if (MaySend( Vcb )) {

        Ready = &T->Mcb[T->Pending ^ 1];

        //
        //  Leave most of the free clusters to the files.  On a small volume, half
        //  of them: a virtual disk only gives back whole blocks, often of 32 MB,
        //  that a single range must cover.
        //

        Left = Vcb->AllocationSupport.NumberOfFreeClusters;
        Left = Left / ((Left < (TRIM_SMALL >> Shift)) ? 2 : 4) + 1;

        try {

            //
            //  From the end: cutting the last run needs no memory.
            //

            while ((Left != 0) && (Ranges < TRIM_RANGES) && ((Index = FsRtlNumberOfRunsInLargeMcb( Ready )) != 0) &&
                   FsRtlGetNextLargeMcbEntry( Ready, Index - 1, &Vbn, &Lbn, &Count )) {

                ULONG Cluster = (ULONG)Vbn;
                ULONG Length = (ULONG)Count;

                if (Lbn != -1) {

                    if (Length > Left) { Cluster += Length - Left; Length = Left; }

                    Vbn = Cluster;
                    FatxMetaTrimming( Vcb, &Cluster, &Length );

                    if (Length != 0) {

                        T->Command.Range[Ranges].StartingOffset = FatGetLboFromIndex( Vcb, Cluster );
                        T->Command.Range[Ranges].LengthInBytes = (ULONGLONG)Length << Shift;
                        *Bytes += (ULONGLONG)Length << Shift;
                        Ranges += 1;
                        Left -= Length;
                        Vbn = Cluster;
                    }
                }

                FsRtlTruncateLargeMcb( Ready, Vbn );
            }

        } except (EXCEPTION_EXECUTE_HANDLER) {

            //
            //  Not enough memory: the disk is not told now.
            //

            NOTHING;
        }

        if (Ranges != 0) {

            T->Sending = TRUE;
            KeClearEvent( &T->Idle );
        }
    }

    UnlockTrim( Vcb );
    FatxMetaUnlock( Vcb );
    ExReleaseResourceLite( &Vcb->ChangeBitMapResource );

    return Ranges;
}


BOOLEAN
FatxTrimSend (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine sends the clusters of Ready.  The caller has no lock at all, and
    something else keeps the volume: a handle, or a reference of its Vpb.

    The user can disable it at any time for Windows (fsutil behavior set
    DisableDeleteNotify 1) or for this driver.

    Programs can free clusters as fast as the disk takes them: this stops after a
    second, or later for a program that asked for it.

Return Value:

    BOOLEAN - TRUE if this time was over and something can be left.

--*/

{
    PFATX_TRIM T = Vcb->FatxTrim;
    ULONG Ranges;
    ULONGLONG Bytes;
    ULONG_PTR Information;
    NTSTATUS Status;
    ULONGLONG Start = KeQueryInterruptTime();
    ULONGLONG Limit = ((IrpContext->OriginatingIrp != NULL) ? 30ULL : 1ULL) * 1000 * 1000 * 10;

    PAGED_CODE();

    if (T == NULL) { return FALSE; }

    if (!FatxLogTrimEnabled()) { FatxTrimForget( Vcb ); return FALSE; }

    //
    //  Nothing is given back of another medium.
    //

    while (!FatxMediumChanged( Vcb ) && ((Ranges = Collect( Vcb, &Bytes )) != 0)) {

        NT_ASSERT( !ExIsResourceAcquiredLite( &Vcb->Resource ) && !ExIsResourceAcquiredLite( &FatData.Resource ) );

        RtlZeroMemory( &T->Command.Attributes, sizeof(T->Command.Attributes) );
        T->Command.Attributes.Size = sizeof(T->Command.Attributes);
        T->Command.Attributes.Action = DeviceDsmAction_Trim;
        T->Command.Attributes.Flags = DEVICE_DSM_FLAG_TRIM_NOT_FS_ALLOCATED;
        T->Command.Attributes.DataSetRangesOffset = FIELD_OFFSET( FATX_TRIM, Command.Range ) - FIELD_OFFSET( FATX_TRIM, Command );
        T->Command.Attributes.DataSetRangesLength = Ranges * sizeof(DEVICE_DATA_SET_RANGE);

        Status = Control( Vcb->TargetDeviceObject,
                          IOCTL_STORAGE_MANAGE_DATA_SET_ATTRIBUTES,
                          &T->Command,
                          T->Command.Attributes.DataSetRangesOffset + T->Command.Attributes.DataSetRangesLength,
                          NULL,
                          0,
                          &Information,
                          FALSE );

        T->CommandsSent += 1;
        T->LastStatus = Status;
        if (NT_SUCCESS( Status )) { T->BytesSent += Bytes; }

        FatxMetaTrimmed( IrpContext, Vcb );

        LockTrim( Vcb );
        T->Sending = FALSE;
        KeSetEvent( &T->Idle, 0, FALSE );
        UnlockTrim( Vcb );

        if (!NT_SUCCESS( Status )) {

            //
            //  The clusters are free all the same, the disk just doesn't know.
            //

            FatxLog( "volume %p : TRIM refuse par le disque, %08x", Vcb, Status );
            FatxTrimForget( Vcb );
            break;
        }

        if (KeQueryInterruptTime() - Start > Limit) { return TRUE; }
    }

    return FALSE;
}


_Requires_lock_held_(_Global_critical_region_)
NTSTATUS
FatxTrimVolume (
    IN PIRP_CONTEXT IrpContext,
    IN PIRP Irp
    )

/*++

Routine Description:

    This routine implements FSCTL_FATX_TRIM: tell the disk about all the free
    clusters of a part of the volume, also those that were free before it was
    mounted.  The caller asks again from Next until it is zero.

    The clusters follow the same way as those that are freed: if a request is
    running, they are sent when the volume is idle.

--*/

{
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation( Irp );
    PFATX_TRIM_REQUEST Request = Irp->AssociatedIrp.SystemBuffer;
    PFATX_TRIM_RESULT Result = Irp->AssociatedIrp.SystemBuffer;
    PVCB Vcb;
    PFCB Fcb;
    PCCB Ccb;
    PFATX_TRIM T;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Cluster;
    ULONG End;
    BOOLEAN Locked = FALSE;
    BOOLEAN WindowAcquired = FALSE;
    BOOLEAN VcbAcquired = FALSE;

    PAGED_CODE();

    SetFlag( IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT );

    if ((FatDecodeFileObject( IrpSp->FileObject, &Vcb, &Fcb, &Ccb ) != UserVolumeOpen) ||
        (Ccb == NULL) || !FlagOn( Ccb->Flags, CCB_FLAG_MANAGE_VOLUME_ACCESS )) {

        FatCompleteRequest( IrpContext, Irp, STATUS_ACCESS_DENIED );
        return STATUS_ACCESS_DENIED;
    }

    if ((IrpSp->Parameters.FileSystemControl.InputBufferLength < sizeof(*Request)) ||
        (IrpSp->Parameters.FileSystemControl.OutputBufferLength < sizeof(*Result))) {

        FatCompleteRequest( IrpContext, Irp, STATUS_BUFFER_TOO_SMALL );
        return STATUS_BUFFER_TOO_SMALL;
    }

    Cluster = Request->FirstCluster;

    FatxWake( IrpContext, Vcb );

    FatAcquireSharedVcb( IrpContext, Vcb );
    VcbAcquired = TRUE;

    try {

        FatVerifyVcb( IrpContext, Vcb );

        T = Vcb->FatxTrim;

        if (T == NULL) { try_return( Status = STATUS_NOT_SUPPORTED ); }
        if (FlagOn( Vcb->VcbState, VCB_STATE_FLAG_LOCKED )) { try_return( Status = STATUS_ACCESS_DENIED ); }

        End = Vcb->AllocationSupport.NumberOfClusters + 2;
        Cluster = (Cluster >= End - 2) ? End : Cluster + 2;
        End = (End - Cluster > TRIM_SCAN) ? Cluster + TRIM_SCAN : End;

        //
        //  With this resource exclusive no allocation is between the bitmap and
        //  the table: a zero in the table is a cluster that nobody has.
        //

        if (Cluster < End) {

            FAT_ENUMERATION_CONTEXT Context = { 0 };
            ULONG First = 0;

            ExAcquireResourceExclusiveLite( &Vcb->ChangeBitMapResource, TRUE );
            WindowAcquired = TRUE;

            try {

                for (; Cluster <= End; Cluster += 1) {

                    ULONG Entry = 1;

                    if (Cluster < End) { FatLookupFatEntry( IrpContext, Vcb, Cluster, &Entry, &Context ); }

                    if ((Entry == FAT_CLUSTER_AVAILABLE) && (First == 0)) { First = Cluster; }

                    if ((Entry != FAT_CLUSTER_AVAILABLE) && (First != 0)) {

                        LockTrim( Vcb );
                        Locked = TRUE;
                        (VOID)FsRtlAddLargeMcbEntry( &T->Mcb[T->Pending], First, First, Cluster - First );
                        UnlockTrim( Vcb );
                        Locked = FALSE;
                        First = 0;
                    }
                }

            } finally {

                if (Locked) { UnlockTrim( Vcb ); }
                FatUnpinBcb( IrpContext, Context.Bcb );
            }

            ExReleaseResourceLite( &Vcb->ChangeBitMapResource );
            WindowAcquired = FALSE;
        }

        FatxJournalIdle( IrpContext, Vcb );

        //
        //  Without any lock.  Our handle keeps the volume.
        //

        FatReleaseVcb( IrpContext, Vcb );
        VcbAcquired = FALSE;

        (VOID)FatxTrimSend( IrpContext, Vcb );

        LockTrim( Vcb );
        Result->Pending = (FsRtlNumberOfRunsInLargeMcb( &T->Mcb[0] ) != 0) || (FsRtlNumberOfRunsInLargeMcb( &T->Mcb[1] ) != 0);
        UnlockTrim( Vcb );

        Result->Next = (End >= Vcb->AllocationSupport.NumberOfClusters + 2) ? 0 : End - 2;
        Result->Clusters = Vcb->AllocationSupport.NumberOfClusters;
        Result->LastStatus = T->LastStatus;
        Result->BytesSent = T->BytesSent;
        Irp->IoStatus.Information = sizeof(*Result);

        if (Result->Pending) {

            LARGE_INTEGER Soon;

            Soon.QuadPart = -5 * 1000 * 1000 * 10;
            KeSetTimer( &Vcb->CleanVolumeTimer, Soon, &Vcb->CleanVolumeDpc );
        }

    try_exit: NOTHING;
    } finally {

        if (WindowAcquired) { ExReleaseResourceLite( &Vcb->ChangeBitMapResource ); }

        if (VcbAcquired) { FatReleaseVcb( IrpContext, Vcb ); }
    }

    FatCompleteRequest( IrpContext, Irp, Status );
    return Status;
}
