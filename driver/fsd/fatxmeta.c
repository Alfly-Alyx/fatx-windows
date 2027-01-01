/*++

Copyright (c) 2026 FATX for Windows contributors
SPDX-License-Identifier: MIT

This file is not part of the fastfat sample: see LICENSE at the root.

Module Name:

    FatxMeta.c

Abstract:

    This module writes the metadata, the table and the directories, to the disk.

    The other modules only modify the cache.  What they have modified is written
    by a checkpoint, in an order such that the disk has a valid volume after
    every single write:

      1. the journal, if it does not cover what follows
      2. the new chains, which nothing refers to yet
      3. the links from old chains to new ones
      4. the directories
      5. the ends of the chains that were cut

    with a flush of the write cache of the disk between two steps that have
    something to write.  The entries of the clusters that were freed are only
    written by the next checkpoint, and nobody gets these clusters before what
    referred to them is gone, also from the write cache.

    A page of the table can have modifications of several steps.  When a page is
    modified for the first time, a copy of it is kept: it is what the disk may
    have.  Every step writes the page with the entries of the later steps as
    they are in the copy.

    A checkpoint is made:

      - at the end of each request that modifies the metadata, if the disk has
        the policy "quick removal", or if the file was opened write-through.  As
        with FAT32, what a write that makes a file longer modifies waits for the
        close of the file

      - one second after the first modification, on all the disks.  This is the
        only one for a disk with the policy "better performance"

      - when somebody asks for a flush, by FatxWriteBarrier, and when there is
        too much to write or not enough free space

    Whatever the policy, an interruption loses only what was not written yet.

    When the disk refuses a write or a flush, it can also have lost what was in
    its write cache, which it had accepted: a reset does both.  The next flush
    then works and proves nothing.  So everything that was written since the last
    flush is remembered.  After a refusal, wherever it comes from, it is written
    again and flushed before anything else.  What can be in the write cache at
    the same time is valid in any combination, so the order doesn't matter.

    The cache manager does not write these streams by itself: it doesn't know
    the order.  FatxMetaClean lets it do it from time to time, when everything
    is already on the disk, so that it can reuse the memory.

    Lock order: Vcb, Fcbs, ChangeBitMapResource, the lock of this module, the
    lock of the journal, the free cluster bitmap.  A caller can have Bcbs
    pinned: under the lock of this module, no Bcb of a directory is waited for.

--*/

#include "fatprocs.h"

#define BugCheckFileId                   (0x00230000)
#define Dbg                              (DEBUG_TRACE_CACHESUP)

#define META_BUCKETS        (256)
#define META_BUFFER         (0x10000)
#define META_MAX_PAGES      (2048)          // 8 MB: then a checkpoint is made at once
#define META_MAX_UNCLEAN    (8192)          // pages that the cache manager still has as dirty

//
//  What there is to write in a page of the table
//

#define PAGE_ALLOCATED      (0x01)
#define PAGE_LINKED         (0x02)
#define PAGE_CUT            (0x04)
#define PAGE_FREED          (0x08)

typedef struct _META_PAGE {

    LIST_ENTRY Links;

    LBO Lbo;                            // on the volume, this is the key
    ULONG Length;
    PFILE_OBJECT File;                  // a directory, or NULL for the table
    ULONG Vbo;

    BOOLEAN Behind;                     // the disk has not the content of Copy yet
    BOOLEAN Unsure;                     // it was sent, and the disk has not accepted it
    ULONG Has;
    UCHAR Copy[1];                      // of a page of the table only

} META_PAGE, *PMETA_PAGE;

//
//  What was sent to the disk since its write cache was last emptied, as it was
//  sent: only the last version of each place
//

typedef struct _META_SENT {

    LIST_ENTRY Links;

    LBO Lbo;
    ULONG Length;
    BOOLEAN Unsure;                     // the disk has not accepted it yet
    UCHAR Data[1];

} META_SENT, *PMETA_SENT;

typedef enum _META_STEP { StepAllocated, StepLinked, StepDirectories, StepCut } META_STEP;

typedef struct _FATX_META {

    ERESOURCE Lock;

    LIST_ENTRY Buckets[META_BUCKETS];
    ULONG Pages;
    ULONG Directories;                  // how many of them are for a directory

    BOOLEAN Unflushed;                  // something can still be in the write cache of the disk
    BOOLEAN NotSent;                    // without memory a request did not leave: see SendAgain

    LIST_ENTRY Sent[META_BUCKETS];
    ULONG SentPages;
    LONG Refusals;                      // the refusals after which everything was sent again

    ULONG Unclean;

    LIST_ENTRY Late;                    // the files whose size in their directory is late

    //
    //  From cluster number to itself.  Freed waits for the next checkpoint,
    //  Written for the next flush of the write cache of the disk, and Free for
    //  FatxMetaRelease.  Trim has free clusters that the disk is being told
    //  about, see FatxTrim.c.  All of them are taken in the bitmap.
    //

    LARGE_MCB Mcbs[4];
    ULONG WaitingClusters;              // of the four
    ULONG TrimClusters;                 // of Trim

    KTIMER Timer;
    KDPC Dpc;
    LONG TimerSet;
    ULONG Failures;                     // since the last checkpoint that has worked
    BOOLEAN Reported;                   // the user knows about them

    PUCHAR Buffer;

} FATX_META, *PFATX_META;

#define MCB_FREED           (0)
#define MCB_WRITTEN         (1)
#define MCB_FREE            (2)
#define MCB_TRIM            (3)

static BOOLEAN StillThere( PVCB Vcb );
static VOID Work( PIRP_CONTEXT IrpContext, PVCB Vcb );
static VOID MetaWork( PVOID Parameter );
static KDEFERRED_ROUTINE MetaDpc;

#ifdef ALLOC_PRAGMA
#pragma alloc_text(PAGE, FatxMetaOpen)
#pragma alloc_text(PAGE, FatxMetaClose)
#pragma alloc_text(PAGE, FatxMetaForget)
#pragma alloc_text(PAGE, FatxMetaForgetSent)
#pragma alloc_text(PAGE, FatxMetaRemember)
#pragma alloc_text(PAGE, FatxMetaStale)
#pragma alloc_text(PAGE, FatxMetaCloseStream)
#pragma alloc_text(PAGE, FatxMetaLock)
#pragma alloc_text(PAGE, FatxMetaUnlock)
#pragma alloc_text(PAGE, FatxMetaTable)
#pragma alloc_text(PAGE, FatxMetaDirectory)
#pragma alloc_text(PAGE, FatxMetaFreed)
#pragma alloc_text(PAGE, FatxMetaLockDirent)
#pragma alloc_text(PAGE, FatxMetaLockDirentAnyway)
#pragma alloc_text(PAGE, FatxMetaWasCut)
#pragma alloc_text(PAGE, FatxMetaReclaim)
#pragma alloc_text(PAGE, FatxMetaTrimming)
#pragma alloc_text(PAGE, FatxMetaTrimmed)
#pragma alloc_text(PAGE, FatxMetaRetake)
#pragma alloc_text(PAGE, FatxMetaFull)
#pragma alloc_text(PAGE, FatxMetaRelease)
#pragma alloc_text(PAGE, FatxMetaWaiting)
#pragma alloc_text(PAGE, FatxMetaTakeBits)
#pragma alloc_text(PAGE, FatxMetaState)
#pragma alloc_text(PAGE, FatxMetaCheckpoint)
#pragma alloc_text(PAGE, FatxMetaSync)
#pragma alloc_text(PAGE, FatxMetaFlushDisk)
#pragma alloc_text(PAGE, FatxMetaUnflushed)
#pragma alloc_text(PAGE, FatxSizeLater)
#pragma alloc_text(PAGE, FatxSizeDone)
#pragma alloc_text(PAGE, FatxWriteLateSizes)
#pragma alloc_text(PAGE, FatxMediumChanged)
#pragma alloc_text(PAGE, FatxMetaSame)
#pragma alloc_text(PAGE, FatxMetaAccepted)
#pragma alloc_text(PAGE, FatxMetaClean)
#pragma alloc_text(PAGE, StillThere)
#pragma alloc_text(PAGE, Work)
#pragma alloc_text(PAGE, MetaWork)
#endif


VOID
FatxMetaOpen (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine is called when a Vcb is created, before its cache is used.  It
    raises if there is not enough memory.

--*/

{
    PFATX_META M;
    ULONG Mcbs = 0;
    ULONG i;

    PAGED_CODE();

    M = FsRtlAllocatePoolWithTag( NonPagedPoolNx, sizeof(FATX_META), 'mtaF' );
    RtlZeroMemory( M, sizeof(FATX_META) );

    for (i = 0; i < META_BUCKETS; i += 1) {

        InitializeListHead( &M->Buckets[i] );
        InitializeListHead( &M->Sent[i] );
    }

    //
    //  The mount before this one can have left something.
    //

    InitializeListHead( &M->Late );
    M->Unflushed = TRUE;
    M->Refusals = Vcb->FatxRefusals;

    try {

        M->Buffer = FsRtlAllocatePoolWithTag( NonPagedPoolNx, META_BUFFER, 'mtaF' );

        for (Mcbs = 0; Mcbs < RTL_NUMBER_OF( M->Mcbs ); Mcbs += 1) { FsRtlInitializeLargeMcb( &M->Mcbs[Mcbs], PagedPool ); }

    } finally {

        if (AbnormalTermination()) {

            while (Mcbs != 0) { Mcbs -= 1; FsRtlUninitializeLargeMcb( &M->Mcbs[Mcbs] ); }

            if (M->Buffer != NULL) { ExFreePool( M->Buffer ); }
            ExFreePool( M );
        }
    }

    ExInitializeResourceLite( &M->Lock );
    KeInitializeTimer( &M->Timer );
    KeInitializeDpc( &M->Dpc, MetaDpc, Vcb );

    Vcb->FatxMeta = M;
}


VOID
FatxMetaLock (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine is called before a dirent gets a first cluster or a size, and
    before the table is modified.  Between this and FatxMetaUnlock there is no
    checkpoint: the disk gets all the modifications or none.

--*/

{
    PAGED_CODE();

    (VOID)ExAcquireResourceExclusiveLite( &Vcb->FatxMeta->Lock, TRUE );
}


VOID
FatxMetaUnlock (
    IN PVCB Vcb
    )
{
    PAGED_CODE();

    ExReleaseResourceLite( &Vcb->FatxMeta->Lock );
}

//
//  All that follows, up to the exported routines, needs the lock
//

static PLIST_ENTRY Bucket( PFATX_META M, LBO Lbo ) { return &M->Buckets[(ULONG)(Lbo >> 9 ^ Lbo >> 12 ^ Lbo >> 20) % META_BUCKETS]; }

static PMETA_PAGE Find( PFATX_META M, LBO Lbo )
{
    PLIST_ENTRY Head = Bucket( M, Lbo );
    PLIST_ENTRY Links;

    for (Links = Head->Flink; Links != Head; Links = Links->Flink) {

        PMETA_PAGE Page = CONTAINING_RECORD( Links, META_PAGE, Links );

        if (Page->Lbo == Lbo) { return Page; }
    }

    return NULL;
}

//
//  The program that has made the change is often gone: tell the user, once until
//  the disk accepts again.  It is still tried again and again.
//

static VOID Report( PVCB Vcb, NTSTATUS Status )
{
    PFATX_META M = Vcb->FatxMeta;

    if (!M->Reported) {

        M->Reported = TRUE;
        FatxReportLost( Vcb, NULL, Status );
    }
}

static VOID Drop( PFATX_META M, PMETA_PAGE Page )
{
    RemoveEntryList( &Page->Links );
    M->Pages -= 1;
    if (Page->File != NULL) { M->Directories -= 1; }
    ExFreePool( Page );
}

//
//  Whether names or chains are not written.  Clusters that were only freed don't
//  count: the journal finishes that.
//

static BOOLEAN IsPending( PFATX_META M )
{
    ULONG i;
    PLIST_ENTRY Links;

    for (i = 0; i < META_BUCKETS; i += 1) {

        for (Links = M->Buckets[i].Flink; Links != &M->Buckets[i]; Links = Links->Flink) {

            PMETA_PAGE Page = CONTAINING_RECORD( Links, META_PAGE, Links );

            if ((Page->File != NULL) || !Page->Behind || FlagOn( Page->Has, ~PAGE_FREED )) { return TRUE; }
        }
    }

    return FALSE;
}

static VOID SetMetaTimer( PFATX_META M )
{
    if (InterlockedExchange( &M->TimerSet, 1 ) == 0) {

        LARGE_INTEGER Soon;

        //
        //  A disk that refuses is asked less and less often.
        //

        Soon.QuadPart = -(LONGLONG)1000 * 1000 * 10 << min( M->Failures, 6 );
        (VOID)KeSetTimer( &M->Timer, Soon, &M->Dpc );
    }
}

BOOLEAN FatxMetaLost( PVCB Vcb ) { return (BOOLEAN)(Vcb->FatxMeta->NotSent || (Vcb->FatxRefusals != Vcb->FatxMeta->Refusals)); }

VOID
FatxRefused (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine is called at any IRQL up to dispatch when the disk has refused a
    write or a flush: what is in its write cache may be lost.

--*/

{
    PFATX_META M = Vcb->FatxMeta;
    LONG Number = InterlockedIncrement( &Vcb->FatxRefusals );

    Vcb->FatxRefusedAt[(Number - 1) & (FATX_REFUSALS - 1)] = Vcb->FatxFlushes;

    if ((M != NULL) && (M->SentPages != 0)) { SetMetaTimer( M ); }
}


BOOLEAN
FatxContentLost (
    IN PVCB Vcb,
    IN PNON_PAGED_FCB NonPaged
    )

/*++

Routine Description:

    This routine tells if the disk has refused something while the content of the
    file could be in its write cache.

--*/

{
    LONG Number;

    if (NonPaged->FatxSent == 0) { return FALSE; }

    Number = Vcb->FatxRefusals;

    if (Number - (NonPaged->FatxSent - 1) > FATX_REFUSALS) { return TRUE; }

    for (; Number > NonPaged->FatxSent - 1; Number -= 1) {

        if (Vcb->FatxRefusedAt[(Number - 1) & (FATX_REFUSALS - 1)] == NonPaged->FatxSentAt) { return TRUE; }
    }

    return FALSE;
}


VOID
FatxNoteWritten (
    IN PVCB Vcb,
    IN PNON_PAGED_FCB NonPaged,
    IN PIRP Irp
    )

/*++

Routine Description:

    This routine is called at any IRQL up to dispatch when the disk has accepted
    the content of a file.  Nobody has it in memory any more: if the disk loses
    it, the next FlushFileBuffers on the file tells it.

--*/

{
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation( Irp );

    if ((IrpSp->Parameters.Write.ByteOffset.HighPart == 0) && (IrpSp->Parameters.Write.Length != 0)) {

        ULONG First = IrpSp->Parameters.Write.ByteOffset.LowPart;
        ULONG Last = First + IrpSp->Parameters.Write.Length - 1;

        FatxNotMissing( NonPaged, First, (Last < First) ? MAXULONG : Last );
    }

    if (FatxContentLost( Vcb, NonPaged )) { return; }

    NonPaged->FatxSentAt = Vcb->FatxFlushes;
    InterlockedExchange( &NonPaged->FatxSent, Vcb->FatxRefusals + 1 );
}

static VOID Insert( PFATX_META M, PMETA_PAGE Page )
{
    InsertTailList( Bucket( M, Page->Lbo ), &Page->Links );
    M->Pages += 1;
    if (Page->File != NULL) { M->Directories += 1; }

    SetMetaTimer( M );
}

static BOOLEAN IsNext( FAT_ENTRY Entry ) { return (Entry != FAT_CLUSTER_AVAILABLE) && (Entry < FAT_CLUSTER_RESERVED); }

static BOOLEAN IsZero( PVCB Vcb, PUCHAR p ) { return (Vcb->Fatx.EntrySize == 2) ? (*(USHORT UNALIGNED *)p == 0) : (*(ULONG UNALIGNED *)p == 0); }

static VOID Classify( PVCB Vcb, PMETA_PAGE Page, PUCHAR Now )

/*++

    Finds what there is to write in a page of the table.

--*/

{
    ULONG i;
    ULONG Size = Vcb->Fatx.EntrySize;

    Page->Has = 0;

    for (i = 0; i < PAGE_SIZE; i += sizeof(ULONG)) {

        ULONG k;

        if (*(PULONG)(Now + i) == *(PULONG)(Page->Copy + i)) { continue; }

        for (k = i; k < i + sizeof(ULONG); k += Size) {

            if (RtlCompareMemory( Now + k, Page->Copy + k, Size ) == Size) { continue; }

            if (IsZero( Vcb, Page->Copy + k )) { SetFlag( Page->Has, PAGE_ALLOCATED ); }
            else if (IsZero( Vcb, Now + k )) { SetFlag( Page->Has, PAGE_FREED ); }
            else if (IsNext( FatxGetTableEntry( Vcb, Now + k ))) { SetFlag( Page->Has, PAGE_LINKED ); }
            else { SetFlag( Page->Has, PAGE_CUT ); }
        }
    }
}

static VOID Compose( PVCB Vcb, PMETA_PAGE Page, PUCHAR Image, META_STEP Step )

/*++

    Image has a page of the table as it is in the cache.  This puts back the
    entries that must not be on the disk at this step.

--*/

{
    ULONG i;
    ULONG Size = Vcb->Fatx.EntrySize;

    if ((Page->Has & ~PAGE_ALLOCATED) == 0) { return; }

    for (i = 0; i < PAGE_SIZE; i += Size) {

        BOOLEAN Back;

        if ((RtlCompareMemory( Image + i, Page->Copy + i, Size ) == Size) || IsZero( Vcb, Page->Copy + i )) { continue; }

        if (Step == StepAllocated) { Back = TRUE; }
        else if (IsZero( Vcb, Image + i )) { Back = TRUE; }
        else { Back = (BOOLEAN)((Step == StepLinked) && !IsNext( FatxGetTableEntry( Vcb, Image + i ))); }

        if (Back) { RtlCopyMemory( Image + i, Page->Copy + i, Size ); }
    }
}

static VOID ReadPage( PVCB Vcb, PMETA_PAGE Page, PUCHAR Buffer )
{
    LARGE_INTEGER Offset;
    PVOID Bcb;
    PVOID Data;

    Offset.QuadPart = Page->Vbo;

    //
    //  Mapping, unlike pinning, doesn't wait for a thread that has the page
    //  pinned and waits for our lock.
    //

    (VOID)CcMapData( (Page->File != NULL) ? Page->File : Vcb->VirtualVolumeFile, &Offset, Page->Length, MAP_WAIT, &Bcb, &Data );

    try {

        RtlCopyMemory( Buffer, Data, Page->Length );

    } finally {

        CcUnpinData( Bcb );
    }
}

static BOOLEAN IsWritten( PMETA_PAGE Page, META_STEP Step, BOOLEAN Full )
{
    if (Page == NULL) { return FALSE; }

    if (Page->File != NULL) { return Step == StepDirectories; }

    switch (Step) {

    case StepAllocated: return (BOOLEAN)(FlagOn( Page->Has, PAGE_ALLOCATED ) || (Full && Page->Behind));
    case StepLinked:    return BooleanFlagOn( Page->Has, PAGE_LINKED );
    case StepCut:       return BooleanFlagOn( Page->Has, PAGE_CUT );
    default:            return FALSE;
    }
}

static VOID MoveClusters( PFATX_META M, ULONG From, ULONG To )

/*++

    Without memory they stay where they are, until the next time.

--*/

{
    LONGLONG Vbn;
    LONGLONG Lbn;
    LONGLONG Count;
    ULONG Index;

    try {

        while (((Index = FsRtlNumberOfRunsInLargeMcb( &M->Mcbs[From] )) != 0) &&
               FsRtlGetNextLargeMcbEntry( &M->Mcbs[From], Index - 1, &Vbn, &Lbn, &Count )) {

            if (Lbn != -1) { (VOID)FsRtlAddLargeMcbEntry( &M->Mcbs[To], Vbn, Vbn, Count ); }
            FsRtlTruncateLargeMcb( &M->Mcbs[From], Vbn );
        }

    } except (EXCEPTION_EXECUTE_HANDLER) {

        NOTHING;
    }
}

static VOID ForgetSent( PFATX_META M )
{
    ULONG i;

    for (i = 0; (i < META_BUCKETS) && (M->SentPages != 0); i += 1) {

        while (!IsListEmpty( &M->Sent[i] )) {

            ExFreePool( CONTAINING_RECORD( RemoveHeadList( &M->Sent[i] ), META_SENT, Links ));
            M->SentPages -= 1;
        }
    }
}

static VOID Flushed( PVCB Vcb )
{
    PFATX_META M = Vcb->FatxMeta;

    M->Unflushed = FALSE;
    ForgetSent( M );
    InterlockedIncrement( &Vcb->FatxFlushes );
    MoveClusters( M, MCB_WRITTEN, MCB_FREE );
    FatxJournalFlushed( Vcb );
}

static NTSTATUS SendAgain( PVCB Vcb )
{
    PFATX_META M = Vcb->FatxMeta;
    NTSTATUS Status = STATUS_SUCCESS;
    PLIST_ENTRY Links;
    ULONG i;

    if (M->SentPages == 0) { return STATUS_SUCCESS; }

    if ((Vcb->VcbCondition != VcbGood) || FlagOn( Vcb->VcbState, VCB_STATE_FLAG_WRITE_PROTECTED )) { return STATUS_FILE_INVALID; }

    for (i = 0; (i < META_BUCKETS) && NT_SUCCESS( Status ); i += 1) {

        for (Links = M->Sent[i].Flink; (Links != &M->Sent[i]) && NT_SUCCESS( Status ); Links = Links->Flink) {

            PMETA_SENT Sent = CONTAINING_RECORD( Links, META_SENT, Links );

            RtlCopyMemory( M->Buffer, Sent->Data, Sent->Length );
            Status = FatxDiskRequest( Vcb, M->Buffer, Sent->Length, Sent->Lbo );
        }
    }

    return Status;
}

static NTSTATUS FlushDisk( PVCB Vcb )

/*++

    With a success, everything that was sent before is on the disk.

--*/

{
    PFATX_META M = Vcb->FatxMeta;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Tries;

    if (FatxMediumChanged( Vcb )) { SetMetaTimer( M ); return STATUS_VERIFY_REQUIRED; }

    for (Tries = 0; Tries < 4; Tries += 1) {

        LONG Refusals = Vcb->FatxRefusals;

        if (FatxMetaLost( Vcb )) {

            Status = SendAgain( Vcb );
            if (!NT_SUCCESS( Status )) { return Status; }
        }

        Status = FatxDiskRequest( Vcb, NULL, 0, 0 );
        if (!NT_SUCCESS( Status )) { return Status; }

        //
        //  A refusal in the meantime, for example of the content of a file, can
        //  have thrown away what was just sent.
        //

        if (Refusals == Vcb->FatxRefusals) {

            if (Refusals != M->Refusals) {

                FatxLog( "volume %p : %u ecritures renvoyees apres un refus du disque", Vcb, M->SentPages );
                M->Refusals = Refusals;
            }

            M->NotSent = FALSE;
            Flushed( Vcb );
            return STATUS_SUCCESS;
        }
    }

    return STATUS_IO_DEVICE_ERROR;
}

static NTSTATUS WriteStep( PVCB Vcb, META_STEP Step, BOOLEAN Full, BOOLEAN Behind )

/*++

    Writes the pages of one step, neighbours together.

    A new chain only depends on something if its clusters, or others of the same
    page, were freed: the directories must have forgotten them.  Behind tells it.

    Without memory it stops with STATUS_INSUFFICIENT_RESOURCES.  The disk has
    refused nothing then, and the rest stays noted for the next time.

--*/

{
    PFATX_META M = Vcb->FatxMeta;
    NTSTATUS Status = STATUS_SUCCESS;
    BOOLEAN First = TRUE;
    BOOLEAN Enough = TRUE;
    ULONG Done;
    ULONG i;

    for (i = 0; i < META_BUCKETS; i += 1) {

        PLIST_ENTRY Links;

        for (Links = M->Buckets[i].Flink; Links != &M->Buckets[i]; Links = Links->Flink) {

            PMETA_PAGE Page = CONTAINING_RECORD( Links, META_PAGE, Links );
            PMETA_PAGE Before;

            if (!IsWritten( Page, Step, Full )) { continue; }

            //
            //  Only the first one of several neighbours writes them.  A directory
            //  can have clusters that are smaller than a page.
            //

            Before = (Page->Lbo >= PAGE_SIZE) ? Find( M, Page->Lbo - PAGE_SIZE ) : NULL;

            if (IsWritten( Before, Step, Full ) && (Before->Length == PAGE_SIZE)) { continue; }

            //
            //  The steps before this one must have left the write cache.
            //

            if (First) {

                First = FALSE;

                if (M->Unflushed && ((Step != StepAllocated) || Behind)) {

                    Status = FlushDisk( Vcb );
                    if (!NT_SUCCESS( Status )) { return Status; }
                }
            }

            while (Page != NULL) {

                LBO Lbo = Page->Lbo;
                ULONG Length = 0;

                do {

                    ReadPage( Vcb, Page, M->Buffer + Length );
                    if (Page->File == NULL) { Compose( Vcb, Page, M->Buffer + Length, Step ); }

                    Length += Page->Length;

                    Page = (Page->Length == PAGE_SIZE) ? Find( M, Page->Lbo + PAGE_SIZE ) : NULL;
                    if (!IsWritten( Page, Step, Full )) { Page = NULL; }

                } while ((Page != NULL) && (Length + PAGE_SIZE <= META_BUFFER));

                //
                //  From now on the disk can have it, and will have it before
                //  anything else is written: the next steps start from there.
                //

                for (Done = 0; Done < Length; Done += PAGE_SIZE) {

                    PMETA_PAGE Sent = Find( M, Lbo + Done );

                    //
                    //  What can't be remembered is not sent.
                    //

                    if (!FatxMetaRemember( Vcb, Lbo + Done, M->Buffer + Done, Sent->Length )) { Enough = FALSE; break; }

                    if (Sent->File == NULL) {

                        RtlCopyMemory( Sent->Copy, M->Buffer + Done, PAGE_SIZE );
                        Sent->Behind = FALSE;
                        Sent->Unsure = TRUE;
                    }
                }

                if (!Enough) {

                    if (Done == 0) { return STATUS_INSUFFICIENT_RESOURCES; }
                    Length = Done;
                }

                M->Unflushed = TRUE;
                Status = FatxDiskRequest( Vcb, M->Buffer, Length, Lbo );

                if (!NT_SUCCESS( Status )) {

                    if (Status == STATUS_INSUFFICIENT_RESOURCES) { M->NotSent = TRUE; }
                    return Status;
                }

                FatxMetaAccepted( Vcb, Lbo, Length );
                if (!Enough) { return STATUS_INSUFFICIENT_RESOURCES; }
            }
        }
    }

    return STATUS_SUCCESS;
}

static NTSTATUS CheckpointOnce( PVCB Vcb, BOOLEAN Full )
{
    PFATX_META M = Vcb->FatxMeta;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG i;
    ULONG Step;
    BOOLEAN Behind = FALSE;

    if (M->Pages == 0) {

        MoveClusters( M, MCB_FREED, MCB_WRITTEN );
        return STATUS_SUCCESS;
    }

    if ((Vcb->VcbCondition != VcbGood) || FlagOn( Vcb->VcbState, VCB_STATE_FLAG_WRITE_PROTECTED )) { return STATUS_FILE_INVALID; }

    //
    //  The disk may be another one: everything waits for the verification.
    //

    if (FatxMediumChanged( Vcb )) { SetMetaTimer( M ); return STATUS_VERIFY_REQUIRED; }

    try {

        //
        //  What was written before must be there again first.
        //

        if (FatxMetaLost( Vcb )) { Status = FlushDisk( Vcb ); }

        for (i = 0; (i < META_BUCKETS) && NT_SUCCESS( Status ); i += 1) {

            PLIST_ENTRY Links;

            for (Links = M->Buckets[i].Flink; Links != &M->Buckets[i]; Links = Links->Flink) {

                PMETA_PAGE Page = CONTAINING_RECORD( Links, META_PAGE, Links );

                if (Page->File == NULL) {

                    ReadPage( Vcb, Page, M->Buffer );
                    Classify( Vcb, Page, M->Buffer );

                    if (Page->Behind && IsWritten( Page, StepAllocated, Full )) { Behind = TRUE; }
                }
            }
        }

        if (NT_SUCCESS( Status ) && FatxJournalBefore( Vcb )) {

            if (FatxMetaLost( Vcb )) { Status = FlushDisk( Vcb ); } else { Flushed( Vcb ); }
        }

        for (Step = StepAllocated; (Step <= StepCut) && NT_SUCCESS( Status ); Step += 1) { Status = WriteStep( Vcb, Step, Full, Behind ); }

    } except (FsRtlIsNtstatusExpected( Status = GetExceptionCode() ) ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {

        NOTHING;
    }

    //
    //  From now on the disk has what the cache has.  After an error the pages
    //  stay: Copy has what was sent, and the rest is still to be written.
    //

    for (i = 0; (i < META_BUCKETS) && NT_SUCCESS( Status ); i += 1) {

        PLIST_ENTRY Links;
        PLIST_ENTRY Next;

        for (Links = M->Buckets[i].Flink; Links != &M->Buckets[i]; Links = Next) {

            PMETA_PAGE Page = CONTAINING_RECORD( Links, META_PAGE, Links );

            Next = Links->Flink;

            M->Unclean += 1;

            if ((Page->File != NULL) || (!FlagOn( Page->Has, PAGE_FREED ) && !Page->Behind)) { Drop( M, Page ); continue; }

            Page->Behind = TRUE;

            try {

                ReadPage( Vcb, Page, M->Buffer );
                RtlCopyMemory( Page->Copy, M->Buffer, PAGE_SIZE );

            } except (FsRtlIsNtstatusExpected( GetExceptionCode() ) ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {

                NOTHING;
            }
        }
    }

    if (NT_SUCCESS( Status )) {

        M->Failures = 0;
        M->Reported = FALSE;
        FatxJournalAfter( Vcb );
        MoveClusters( M, MCB_FREED, MCB_WRITTEN );

        if (M->SentPages > META_MAX_PAGES) { (VOID)FlushDisk( Vcb ); }

    } else if ((Status != STATUS_VERIFY_REQUIRED) && (Status != STATUS_INSUFFICIENT_RESOURCES)) {

        M->Failures += 1;
        FatxJournalHold( Vcb );
        FatxLogError( FATXLOG_NAME, "ecriture ou vidage du disque refuse", Status );
        Report( Vcb, Status );
    }

    if (M->Pages != 0) { SetMetaTimer( M ); }

    return Status;
}

static NTSTATUS Checkpoint( PVCB Vcb, BOOLEAN Full, BOOLEAN Last )

/*++

    Without memory everything stays noted, and the timer tries again.  With Last
    there may be no other time, for example before a dismount: this tries again
    here, for ten seconds at most.

--*/

{
    LARGE_INTEGER Delay;
    NTSTATUS Status;
    ULONG Tries;

    Delay.QuadPart = -(LONGLONG)100 * 1000 * 10;

    for (Tries = 0; ; Tries += 1) {

        Status = CheckpointOnce( Vcb, Full );

        //
        //  Not verified, and no verification is due: see FatxMediumChanged.
        //

        if ((Status == STATUS_VERIFY_REQUIRED) && !FlagOn( Vcb->Vpb->RealDevice->Flags, DO_VERIFY_VOLUME )) { Status = STATUS_INSUFFICIENT_RESOURCES; }

        if ((Status != STATUS_INSUFFICIENT_RESOURCES) || !Last || (Tries == 100)) { return Status; }

        (VOID)KeDelayExecutionThread( KernelMode, FALSE, &Delay );
    }
}


VOID
FatxMetaTable (
    IN PVCB Vcb,
    IN ULONG Offset,
    IN PVOID Data
    )

/*++

Routine Description:

    This routine must be called with the lock, before a page of the table is
    modified.  It raises if there is not enough memory.

Arguments:

    Offset - Supplies the place of the page on the volume

    Data - Supplies the page

--*/

{
    PFATX_META M = Vcb->FatxMeta;
    PMETA_PAGE Page;

    PAGED_CODE();

    if (Find( M, Offset ) != NULL) { return; }

    Page = FsRtlAllocatePoolWithTag( PagedPool, FIELD_OFFSET( META_PAGE, Copy ) + PAGE_SIZE, 'mtaF' );

    RtlZeroMemory( Page, FIELD_OFFSET( META_PAGE, Copy ));
    Page->Lbo = Offset;
    Page->Vbo = Offset;
    Page->Length = PAGE_SIZE;
    RtlCopyMemory( Page->Copy, Data, PAGE_SIZE );

    Insert( M, Page );
}


VOID
FatxMetaDirectory (
    IN PIRP_CONTEXT IrpContext,
    IN PBCB Bcb
    )

/*++

Routine Description:

    This routine notes that pages of a directory are, or will be, modified.  It
    is called again at the end of the request, for the case where a checkpoint
    has written them before the modification: see FatUnpinRepinnedBcbs.  It
    raises if there is not enough memory.

--*/

{
    PFILE_OBJECT File = CcGetFileObjectFromBcb( Bcb );
    PPUBLIC_BCB Public = (PPUBLIC_BCB)Bcb;
    PVCB Vcb;
    PDCB Dcb;
    PCCB Ccb;
    ULONG Vbo;
    ULONG End;

    PAGED_CODE();

    if (FatDecodeFileObject( File, &Vcb, &Dcb, &Ccb ) != DirectoryFile) { return; }

    //
    //  The file object of the bcb is the one that has made the cache map.  When
    //  the directory was closed and opened again since, it is not that of its
    //  stream any more.  Without a stream, FatxMetaCloseStream has written all.
    //

    File = Dcb->Specific.Dcb.DirectoryFile;
    if (File == NULL) { return; }

    Vbo = Public->MappedFileOffset.LowPart & ~(PAGE_SIZE - 1);
    End = min( Public->MappedFileOffset.LowPart + Public->MappedLength, Dcb->Header.AllocationSize.LowPart );

    while (Vbo < End) {

        LBO Lbo;
        ULONG Length;
        BOOLEAN Allocated = FALSE;
        BOOLEAN EndOnMax;
        PMETA_PAGE Page = NULL;

        //
        //  A directory that is being deleted gives up its size first, and its
        //  dirent under the lock before its clusters.  So a page that is noted
        //  here is written, and forgotten, before anybody else gets its place.
        //

        FatxMetaLock( Vcb );

        try {

            if (Vbo < Dcb->Header.AllocationSize.LowPart) {

                FatLookupFileAllocation( IrpContext, Dcb, Vbo, &Lbo, &Length, &Allocated, &EndOnMax, NULL );
            }

            if (Allocated) {

                PMETA_PAGE Old = Find( Vcb->FatxMeta, Lbo );

                Length = min( Length, PAGE_SIZE - Vbo % PAGE_SIZE );

                //
                //  The place can be that of a directory that was deleted.
                //

                if ((Old != NULL) && ((Old->File != File) || (Old->Vbo != Vbo))) { Drop( Vcb->FatxMeta, Old ); Old = NULL; }

                if (Old == NULL) {

                    Page = FsRtlAllocatePoolWithTag( PagedPool, FIELD_OFFSET( META_PAGE, Copy ), 'mtaF' );

                    RtlZeroMemory( Page, FIELD_OFFSET( META_PAGE, Copy ));
                    Page->Lbo = Lbo;
                    Page->Length = Length;
                    Page->File = File;
                    Page->Vbo = Vbo;

                    Insert( Vcb->FatxMeta, Page );
                }
            }

        } finally {

            FatxMetaUnlock( Vcb );
        }

        if (!Allocated) { break; }

        Vbo += Length;
    }
}


VOID
FatxMetaLockDirent (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb,
    IN PBCB Bcb
    )

/*++

Routine Description:

    This routine is called before a dirent is modified, until FatxMetaUnlock.  It
    raises, without the lock, if there is not enough memory.

    FatSetDirtyBcb has noted its page already, but a checkpoint can have written
    it since.

--*/

{
    PAGED_CODE();

    FatxMetaLock( Vcb );

    try {

        FatxMetaDirectory( IrpContext, Bcb );

    } finally {

        if (AbnormalTermination()) { FatxMetaUnlock( Vcb ); }
    }
}


VOID
FatxMetaLockDirentAnyway (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb,
    IN PBCB Bcb
    )

/*++

Routine Description:

    The same for a request that already fails: this doesn't raise.

--*/

{
    PAGED_CODE();

    FatxMetaLock( Vcb );

    try {

        FatxMetaDirectory( IrpContext, Bcb );

    } except( EXCEPTION_EXECUTE_HANDLER ) {

        FatResetExceptionState( IrpContext );
    }
}


BOOLEAN
FatxMetaWasCut (
    IN PVCB Vcb,
    IN ULONG Offset,
    IN FAT_ENTRY New
    )

/*++

Routine Description:

    This routine tells, with the lock, if the entry of the table at Offset has the
    end of a chain that goes on on the disk, and New links it to another chain.
    A checkpoint must come first: it writes the links before the ends.

--*/

{
    PMETA_PAGE Page = Find( Vcb->FatxMeta, Offset & ~(PAGE_SIZE - 1) );
    LARGE_INTEGER Where;
    PVOID Bcb;
    PVOID Data;
    FAT_ENTRY Now;

    PAGED_CODE();

    if ((Page == NULL) || !IsNext( New ) || !IsNext( FatxGetTableEntry( Vcb, Page->Copy + Offset % PAGE_SIZE ))) { return FALSE; }

    Where.QuadPart = Offset;
    (VOID)CcMapData( Vcb->VirtualVolumeFile, &Where, Vcb->Fatx.EntrySize, MAP_WAIT, &Bcb, &Data );
    Now = FatxGetTableEntry( Vcb, Data );
    CcUnpinData( Bcb );

    return (BOOLEAN)!IsNext( Now );
}


VOID
FatxMetaFreed (
    IN PVCB Vcb,
    IN ULONG Cluster,
    IN ULONG Count
    )

/*++

Routine Description:

    This routine is called when clusters were freed in the table.  They stay
    taken in the bitmap until FatxMetaRelease, after a checkpoint.

--*/

{
    PFATX_META M = Vcb->FatxMeta;

    PAGED_CODE();

    FatxMetaLock( Vcb );

    try {

        (VOID)FsRtlAddLargeMcbEntry( &M->Mcbs[MCB_FREED], Cluster, Cluster, Count );
        M->WaitingClusters += Count;
        SetMetaTimer( M );

    } except (EXCEPTION_EXECUTE_HANDLER) {

        //
        //  Not enough memory: they are free again after the next mount.
        //

        FatxLog( "volume %p : %u clusters libres au prochain montage seulement", Vcb, Count );
    }

    FatxMetaUnlock( Vcb );
}


VOID
FatxMetaRelease (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine gives back to the bitmap the clusters that nothing on the disk
    refers to any more.  The caller has neither the lock of this module nor the
    bitmap.

--*/

{
    PFATX_META M = Vcb->FatxMeta;

    PAGED_CODE();

    if ((M == NULL) || (FsRtlNumberOfRunsInLargeMcb( &M->Mcbs[MCB_FREE] ) == 0)) { return; }

    (VOID)ExAcquireResourceSharedLite( &Vcb->ChangeBitMapResource, TRUE );
    FatxMetaLock( Vcb );

    //
    //  The checkpoint has forgotten the pages of deleted directories.  One that
    //  would still be here would be written over the file that gets its place.
    //

    if (M->Directories != 0) {

        ULONG i;

        for (i = 0; i < META_BUCKETS; i += 1) {

            PLIST_ENTRY Links;
            PLIST_ENTRY Next;

            for (Links = M->Buckets[i].Flink; Links != &M->Buckets[i]; Links = Next) {

                PMETA_PAGE Page = CONTAINING_RECORD( Links, META_PAGE, Links );
                LONGLONG Lbn;

                Next = Links->Flink;

                if ((Page->File != NULL) &&
                    FsRtlLookupLargeMcbEntry( &M->Mcbs[MCB_FREE], FatGetIndexFromLbo( Vcb, Page->Lbo ), &Lbn, NULL, NULL, NULL, NULL ) &&
                    (Lbn != -1)) {

                    FatxLogError( FATXLOG_NAME, "page d'un dossier supprime encore notee", STATUS_SUCCESS );
                    Drop( M, Page );
                }
            }
        }
    }

    for (;;) {

        LONGLONG Vbn;
        LONGLONG Lbn;
        LONGLONG Count;
        ULONG Index = FsRtlNumberOfRunsInLargeMcb( &M->Mcbs[MCB_FREE] );

        if ((Index == 0) || !FsRtlGetNextLargeMcbEntry( &M->Mcbs[MCB_FREE], Index - 1, &Vbn, &Lbn, &Count )) { break; }

        FsRtlTruncateLargeMcb( &M->Mcbs[MCB_FREE], Vbn );

        if (Lbn != -1) {

            FatxReleaseClusters( IrpContext, Vcb, (ULONG)Vbn, (ULONG)Count, TRUE );
            M->WaitingClusters -= (ULONG)Count;
        }
    }

    FatxMetaUnlock( Vcb );
    ExReleaseResourceLite( &Vcb->ChangeBitMapResource );
}


ULONG
FatxMetaWaiting (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine returns the number of clusters that are free in the table, but
    not in the bitmap yet.

--*/

{
    PAGED_CODE();

    return (Vcb->FatxMeta != NULL) ? Vcb->FatxMeta->WaitingClusters : 0;
}


VOID
FatxMetaTakeBits (
    IN PVCB Vcb,
    IN PRTL_BITMAP BitMap,
    IN ULONG FirstCluster
    )

/*++

Routine Description:

    This routine is called when the bitmap of a window was made from the table,
    with ChangeBitMapResource exclusive.

--*/

{
    PFATX_META M = Vcb->FatxMeta;
    ULONG i;

    PAGED_CODE();

    if (M == NULL) { return; }

    FatxMetaLock( Vcb );

    for (i = 0; i < RTL_NUMBER_OF( M->Mcbs ); i += 1) {

        LONGLONG Vbn;
        LONGLONG Lbn;
        LONGLONG Count;
        ULONG Index;

        for (Index = 0; FsRtlGetNextLargeMcbEntry( &M->Mcbs[i], Index, &Vbn, &Lbn, &Count ); Index += 1) {

            LONGLONG From = max( Vbn, (LONGLONG)FirstCluster );
            LONGLONG To = min( Vbn + Count, (LONGLONG)FirstCluster + BitMap->SizeOfBitMap );

            if ((Lbn != -1) && (From < To)) { RtlSetBits( BitMap, (ULONG)(From - FirstCluster), (ULONG)(To - From) ); }
        }
    }

    FatxMetaUnlock( Vcb );
}


VOID
FatxMetaTrimming (
    IN PVCB Vcb,
    IN OUT PULONG Cluster,
    IN OUT PULONG Count
    )

/*++

Routine Description:

    This routine takes free clusters out of the bitmap, before a TRIM: nobody
    gets them until FatxMetaTrimmed.  The caller has ChangeBitMapResource, the
    lock of this module and the bitmap, in this order.  It raises if there is not
    enough memory.

Arguments:

    Cluster, Count - Supplies clusters that were free, and receives the last run
        of them that still is.  Count is zero if there is none, and what lies
        after the run is not free.

--*/

{
    PFATX_META M = Vcb->FatxMeta;
    LONGLONG From = *Cluster;
    LONGLONG To = From + *Count;
    BOOLEAN Again;
    ULONG i;

    PAGED_CODE();

    //
    //  Leave out those that wait here: they come back with FatxTrimFreed.
    //

    do {

        Again = FALSE;

        for (i = 0; i < RTL_NUMBER_OF( M->Mcbs ); i += 1) {

            LONGLONG Vbn;
            LONGLONG Lbn;
            LONGLONG Length;
            ULONG Index;

            for (Index = 0; FsRtlGetNextLargeMcbEntry( &M->Mcbs[i], Index, &Vbn, &Lbn, &Length ); Index += 1) {

                if ((Lbn == -1) || (Vbn >= To) || (Vbn + Length <= From)) { continue; }

                if (Vbn + Length >= To) { To = max( Vbn, From ); Again = TRUE; } else { From = Vbn + Length; }
            }
        }

    } while (Again && (From < To));

    *Cluster = (ULONG)From;
    *Count = (ULONG)(To - From);

    if ((*Count != 0) && !FatxTakeClusters( Vcb, *Cluster, *Count, TRUE )) { *Count = 0; }

    if (*Count != 0) {

        (VOID)FsRtlAddLargeMcbEntry( &M->Mcbs[MCB_TRIM], From, From, To - From );
        (VOID)FatxTakeClusters( Vcb, *Cluster, *Count, FALSE );

        M->TrimClusters += *Count;
        M->WaitingClusters += *Count;
    }
}


VOID
FatxMetaTrimmed (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine gives back the clusters of FatxMetaTrimming: the disk has
    answered.  The caller has no lock.

--*/

{
    PFATX_META M = Vcb->FatxMeta;
    LONGLONG Vbn;
    LONGLONG Lbn;
    LONGLONG Count;
    ULONG Index;

    PAGED_CODE();

    (VOID)ExAcquireResourceSharedLite( &Vcb->ChangeBitMapResource, TRUE );
    FatxMetaLock( Vcb );

    while (((Index = FsRtlNumberOfRunsInLargeMcb( &M->Mcbs[MCB_TRIM] )) != 0) &&
           FsRtlGetNextLargeMcbEntry( &M->Mcbs[MCB_TRIM], Index - 1, &Vbn, &Lbn, &Count )) {

        FsRtlTruncateLargeMcb( &M->Mcbs[MCB_TRIM], Vbn );

        //
        //  The volume can have gone away since.
        //

        if ((Lbn != -1) && (Vcb->FreeClusterBitMap.Buffer != NULL)) { FatxReleaseClusters( IrpContext, Vcb, (ULONG)Vbn, (ULONG)Count, FALSE ); }
    }

    M->WaitingClusters -= M->TrimClusters;
    M->TrimClusters = 0;

    FatxMetaUnlock( Vcb );
    ExReleaseResourceLite( &Vcb->ChangeBitMapResource );
}


VOID
FatxMetaRetake (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine is called when the free clusters were counted again from the
    table, with ChangeBitMapResource exclusive.

--*/

{
    PFATX_META M = Vcb->FatxMeta;
    LONGLONG Vbn;
    LONGLONG Lbn;
    LONGLONG Count;
    ULONG Index;

    PAGED_CODE();

    if (M == NULL) { return; }

    FatxMetaLock( Vcb );
    ExAcquireFastMutexUnsafe( &Vcb->FreeClusterBitMapMutex );

    for (Index = 0; FsRtlGetNextLargeMcbEntry( &M->Mcbs[MCB_TRIM], Index, &Vbn, &Lbn, &Count ); Index += 1) {

        if (Lbn != -1) { (VOID)FatxTakeClusters( Vcb, (ULONG)Vbn, (ULONG)Count, FALSE ); }
    }

    ExReleaseFastMutexUnsafe( &Vcb->FreeClusterBitMapMutex );
    FatxMetaUnlock( Vcb );
}


VOID
FatxMetaState (
    IN PVCB Vcb,
    IN ULONG Cluster,
    OUT PBOOLEAN New,
    OUT PBOOLEAN Freed
    )

/*++

Routine Description:

    This routine tells, with the lock, if the disk has not the entry of a cluster
    yet, and if it was freed since the last checkpoint.

--*/

{
    ULONG Offset = FatxTableEntryOffset( Vcb, Cluster );
    PMETA_PAGE Page = Find( Vcb->FatxMeta, Offset & ~(PAGE_SIZE - 1) );

    PAGED_CODE();

    *New = FALSE;
    *Freed = FALSE;

    if (Page != NULL) {

        LARGE_INTEGER Where;
        PVOID Bcb;
        PVOID Data;

        Where.QuadPart = Offset;
        *New = IsZero( Vcb, Page->Copy + Offset % PAGE_SIZE );

        (VOID)CcMapData( Vcb->VirtualVolumeFile, &Where, Vcb->Fatx.EntrySize, MAP_WAIT, &Bcb, &Data );
        *Freed = IsZero( Vcb, Data );
        CcUnpinData( Bcb );
    }
}


NTSTATUS
FatxMetaCheckpoint (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine writes what was modified.  It can still be in the write cache of
    the disk.  The caller must be at a point where what it has done so far is
    valid, and must not have the lock.

--*/

{
    NTSTATUS Status;

    PAGED_CODE();

    if (Vcb->FatxMeta->Pages == 0) { return STATUS_SUCCESS; }

    FatxMetaLock( Vcb );
    Status = Checkpoint( Vcb, FALSE, FALSE );
    FatxMetaUnlock( Vcb );

    FatxMetaRelease( IrpContext, Vcb );
    return Status;
}


NTSTATUS
FatxMetaSync (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb,
    IN BOOLEAN KeepLock
    )

/*++

Routine Description:

    This routine writes everything, also the entries of the clusters that were
    freed.

    With KeepLock the caller gets the lock, whatever the result, and must call
    FatxMetaRelease after FatxMetaUnlock.

--*/

{
    NTSTATUS Status;
    ULONG i;

    PAGED_CODE();

    FatxMetaLock( Vcb );

    Status = Checkpoint( Vcb, TRUE, TRUE );

    for (i = 0; (i < 2) && NT_SUCCESS( Status ) && (Vcb->FatxMeta->Pages != 0); i += 1) { Status = Checkpoint( Vcb, TRUE, TRUE ); }

    if (!KeepLock) {

        FatxMetaUnlock( Vcb );
        FatxMetaRelease( IrpContext, Vcb );
    }

    return Status;
}


NTSTATUS
FatxMetaFlushDisk (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb
    )
{
    NTSTATUS Status;

    PAGED_CODE();

    FatxMetaLock( Vcb );
    Status = FlushDisk( Vcb );
    FatxMetaUnlock( Vcb );

    FatxMetaRelease( IrpContext, Vcb );
    return Status;
}


VOID
FatxMetaReclaim (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine is called when there are not enough free clusters.  It gives
    back at once those that wait.

--*/

{
    PAGED_CODE();

    if (Vcb->FatxMeta->WaitingClusters == 0) { return; }

    if (NT_SUCCESS( FatxMetaSync( IrpContext, Vcb, FALSE ))) { (VOID)FatxMetaFlushDisk( IrpContext, Vcb ); }
}


BOOLEAN
FatxMetaFull (
    IN PVCB Vcb
    )
{
    PAGED_CODE();

    return (BOOLEAN)(Vcb->FatxMeta->Pages > META_MAX_PAGES);
}


VOID
FatxMetaUnflushed (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine is called when something was written, that must be on the disk
    before the next modification of a directory or link.

--*/

{
    PAGED_CODE();

    FatxMetaLock( Vcb );
    Vcb->FatxMeta->Unflushed = TRUE;
    FatxMetaUnlock( Vcb );
}


BOOLEAN
FatxMetaRemember (
    IN PVCB Vcb,
    IN LBO Lbo,
    IN PVOID Data,
    IN ULONG Length
    )

/*++

Routine Description:

    This routine is called, with the lock, before metadata is written, and until
    it is.  The disk can lose it as long as it is in its write cache.

Return Value:

    BOOLEAN - FALSE without memory: the write cache has to be flushed after, or
        the write not sent.

--*/

{
    PFATX_META M = Vcb->FatxMeta;
    PLIST_ENTRY Head = &M->Sent[Bucket( M, Lbo ) - M->Buckets];
    PLIST_ENTRY Links;
    PMETA_SENT Sent = NULL;

    PAGED_CODE();

    for (Links = Head->Flink; Links != Head; Links = Links->Flink) {

        Sent = CONTAINING_RECORD( Links, META_SENT, Links );

        if (Sent->Lbo == Lbo) { break; }
    }

    if ((Links != Head) && (Sent->Length != Length)) {

        RemoveEntryList( Links );
        ExFreePool( Sent );
        M->SentPages -= 1;
        Links = Head;
    }

    if (Links == Head) {

        Sent = ExAllocatePoolWithTag( PagedPool, FIELD_OFFSET( META_SENT, Data ) + Length, 'mtaF' );

        if (Sent == NULL) { return FALSE; }

        Sent->Lbo = Lbo;
        Sent->Length = Length;
        InsertTailList( Head, &Sent->Links );
        M->SentPages += 1;
    }

    Sent->Unsure = TRUE;
    RtlCopyMemory( Sent->Data, Data, Length );

    return TRUE;
}


VOID
FatxMetaAccepted (
    IN PVCB Vcb,
    IN LBO Lbo,
    IN ULONG Length
    )

/*++

Routine Description:

    This routine is called, with the lock, when the disk has accepted what was
    given to FatxMetaRemember.

--*/

{
    PFATX_META M = Vcb->FatxMeta;
    LBO Where;

    PAGED_CODE();

    for (Where = Lbo; Where < Lbo + Length; Where += PAGE_SIZE) {

        PLIST_ENTRY Head = &M->Sent[Bucket( M, Where ) - M->Buckets];
        PLIST_ENTRY Links;
        PMETA_PAGE Page = Find( M, Where );

        if (Page != NULL) { Page->Unsure = FALSE; }

        for (Links = Head->Flink; Links != Head; Links = Links->Flink) {

            PMETA_SENT Sent = CONTAINING_RECORD( Links, META_SENT, Links );

            if (Sent->Lbo == Where) { Sent->Unsure = FALSE; break; }
        }
    }
}


NTSTATUS
FatxNotAgain (
    IN NTSTATUS Status
    )

/*++

Routine Description:

    A request that raises STATUS_VERIFY_REQUIRED is done again from the start.
    This is for one that has already modified something.

--*/

{
    return (Status == STATUS_VERIFY_REQUIRED) ? STATUS_IO_DEVICE_ERROR : Status;
}


BOOLEAN
FatxMediumChanged (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine is called before metadata is written.  What waits in memory must
    not go to another medium: the first request after a change would not always be
    refused, as the disk only knows it then, and often just tries again.  So the
    disk is asked first, when its medium can be removed.  Nobody changes one
    within half a second.

Return Value:

    BOOLEAN - TRUE if the volume must be verified before anything is written.

--*/

{
    PDEVICE_OBJECT Device = Vcb->Vpb->RealDevice;
    LARGE_INTEGER Now;
    IO_STATUS_BLOCK Iosb = { 0 };
    ULONG ChangeCount = 0;
    NTSTATUS Status;

    PAGED_CODE();

    if (Vcb->VerifyThread == KeGetCurrentThread()) { return FALSE; }

    if (FlagOn( Device->Flags, DO_VERIFY_VOLUME )) { return TRUE; }

    if (!FlagOn( Vcb->TargetDeviceObject->Characteristics, FILE_REMOVABLE_MEDIA ) || (Vcb->VcbCondition != VcbGood)) { return FALSE; }

    KeQuerySystemTime( &Now );

    if ((ULONGLONG)(Now.QuadPart - Vcb->FatxMediumSeen.QuadPart) < 5000000) { return FALSE; }

    Status = FatPerformDevIoCtrl( NULL,
                                  IOCTL_DISK_CHECK_VERIFY,
                                  Vcb->TargetDeviceObject,
                                  NULL,
                                  0,
                                  &ChangeCount,
                                  sizeof(ULONG),
                                  FALSE,
                                  TRUE,
                                  &Iosb );

    if (NT_SUCCESS( Status )) {

        if (Iosb.Information != sizeof(ULONG)) { ChangeCount = 0; }

        if (ChangeCount == Vcb->ChangeCount) {

            Vcb->FatxMediumSeen = Now;
            return FALSE;
        }

    } else if ((Status != STATUS_VERIFY_REQUIRED) && (Status != STATUS_NO_MEDIA_IN_DEVICE) && (Status != STATUS_MEDIA_CHANGED)) {

        //
        //  Without memory nothing is known: this is asked again later.
        //

        if (Status == STATUS_INSUFFICIENT_RESOURCES) { return TRUE; }

        //
        //  The write itself will tell what is wrong.
        //

        return FALSE;
    }

    FatxLog( "volume %p : support retire ou remplace (%08x), a verifier avant toute ecriture", Vcb, Status );

    //
    //  When another volume is mounted there now, it is not asked to be verified,
    //  but this one still writes nothing.
    //

    (VOID)FatMarkDevForVerifyIfVcbMounted( Vcb );

    return TRUE;
}


static BOOLEAN SameEntries( PVCB Vcb, PUCHAR Disk, PUCHAR Now, ULONG Length )

/*++

    Compares a page of a directory that has modifications that the disk has not
    yet.  Entries come and go, and change their size or first cluster, but when
    both have one it is of the same file.

--*/

{
    ULONG i;

    for (i = 0; i < Length; i += sizeof(DIRENT)) {

        PDIRENT Old = (PDIRENT)(Disk + i);
        PDIRENT New = (PDIRENT)(Now + i);
        ULONG OldCluster;
        ULONG NewCluster;

        if (!FatxIsDirentValid( Old ) || !FatxIsDirentValid( New )) { continue; }

        if ((Old->NameLength != New->NameLength) || !RtlEqualMemory( Old->Name, New->Name, min( Old->NameLength, FATX_NAME_LENGTH ))) { return FALSE; }

        OldCluster = FatxGetFirstCluster( Vcb, Old );
        NewCluster = FatxGetFirstCluster( Vcb, New );

        if ((OldCluster != 0) && (NewCluster != 0) && (OldCluster != NewCluster)) { return FALSE; }
    }

    return TRUE;
}


BOOLEAN
FatxMetaSame (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine is called during a verification, with the whole volume, when the
    header is the same.  A copy of the volume has the same one, and the same
    medium can have been modified elsewhere, by a console for example.  If we
    would write what waits here on it, its files would be destroyed.  So the disk
    must have what we know of it: the journal, and the pages of the table and of
    the directories that are in memory.

    It raises if the disk can't be read.

--*/

{
    PFATX_META M = Vcb->FatxMeta;
    PUCHAR Disk = NULL;
    BOOLEAN Same = TRUE;
    PFCB Fcb;
    ULONG i;
    int Journal;

    PAGED_CODE();

    Journal = FatxJournalSame( Vcb );

    if (Journal == 0) { return FALSE; }
    if (Journal != 1) { FatNormalizeAndRaiseStatus( IrpContext, STATUS_IO_DEVICE_ERROR ); }

    //
    //  After a refusal the disk can have lost what it had accepted.
    //

    if ((M == NULL) || FatxMetaLost( Vcb )) { return TRUE; }

    FatxMetaLock( Vcb );

    try {

        ULONG End = Vcb->VirtualVolumeFile->SectionObjectPointer->SharedCacheMap ? (ULONG)Vcb->AllocationSupport.FileAreaLbo : 0;
        ULONG Offset;
        ULONG First = MAXULONG;

        Disk = FsRtlAllocatePoolWithTag( NonPagedPoolNx, META_BUFFER, 'mtaF' );

        for (i = 0; (i < META_BUCKETS) && Same; i += 1) {

            PLIST_ENTRY Links;

            for (Links = M->Sent[i].Flink; (Links != &M->Sent[i]) && Same; Links = Links->Flink) {

                PMETA_SENT Sent = CONTAINING_RECORD( Links, META_SENT, Links );

                if (Sent->Unsure) { continue; }

                (VOID)FatPerformVerifyDiskRead( IrpContext, Vcb, Disk, Sent->Lbo, Sent->Length, FALSE );
                Same = (BOOLEAN)RtlEqualMemory( Disk, Sent->Data, Sent->Length );
            }

            for (Links = M->Buckets[i].Flink; (Links != &M->Buckets[i]) && Same; Links = Links->Flink) {

                PMETA_PAGE Page = CONTAINING_RECORD( Links, META_PAGE, Links );

                if (Page->Unsure || Page->Behind) { continue; }

                (VOID)FatPerformVerifyDiskRead( IrpContext, Vcb, Disk, Page->Lbo, Page->Length, FALSE );

                if (Page->File == NULL) {

                    Same = (BOOLEAN)RtlEqualMemory( Disk, Page->Copy, Page->Length );

                } else {

                    ReadPage( Vcb, Page, M->Buffer );
                    Same = SameEntries( Vcb, Disk, M->Buffer, Page->Length );
                }
            }
        }

        //
        //  The pages that have nothing to write are on the disk as they are here.
        //

        for (Offset = PAGE_SIZE; (Offset < End) && Same; Offset += PAGE_SIZE) {

            LARGE_INTEGER Where;
            PVOID Bcb;
            PVOID Data;
            ULONG Start = Offset & ~(META_BUFFER - 1);

            if (Find( M, Offset ) != NULL) { continue; }

            Where.QuadPart = Offset;

            if (!CcMapData( Vcb->VirtualVolumeFile, &Where, PAGE_SIZE, 0, &Bcb, &Data )) { continue; }

            try {

                if (First != Start) {

                    (VOID)FatPerformVerifyDiskRead( IrpContext, Vcb, Disk, Start, min( META_BUFFER, End - Start ), FALSE );
                    First = Start;
                }

                Same = (BOOLEAN)RtlEqualMemory( Disk + (Offset - Start), Data, PAGE_SIZE );

            } finally {

                CcUnpinData( Bcb );
            }
        }

        for (Fcb = Vcb->RootDcb; (Fcb != NULL) && Same; Fcb = FatGetNextFcbTopDown( IrpContext, Fcb, Vcb->RootDcb )) {

            ULONG Length;

            if ((NodeType( Fcb ) == FAT_NTC_FCB) || (Fcb->Specific.Dcb.DirectoryFile == NULL) ||
                (Fcb->NonPaged->SectionObjectPointers.SharedCacheMap == NULL)) { continue; }

            for (Offset = 0; (Offset < Fcb->Header.AllocationSize.LowPart) && Same; Offset += Length) {

                LARGE_INTEGER Where;
                PVOID Bcb;
                PVOID Data;
                LBO Lbo;

                if (!FatLookupMcbEntry( Vcb, &Fcb->Mcb, Offset, &Lbo, &Length, NULL ) || (Lbo == 0) || (Length == 0)) { break; }

                Length = min( Length, PAGE_SIZE - Offset % PAGE_SIZE );

                if (Find( M, Lbo ) != NULL) { continue; }

                Where.QuadPart = Offset;

                if (!CcMapData( Fcb->Specific.Dcb.DirectoryFile, &Where, Length, 0, &Bcb, &Data )) { continue; }

                try {

                    (VOID)FatPerformVerifyDiskRead( IrpContext, Vcb, Disk, Lbo, Length, FALSE );
                    Same = (BOOLEAN)RtlEqualMemory( Disk, Data, Length );

                } finally {

                    CcUnpinData( Bcb );
                }
            }
        }

    } finally {

        FatxMetaUnlock( Vcb );
        if (Disk != NULL) { ExFreePool( Disk ); }
    }

    return Same;
}


VOID
FatxMetaForgetSent (
    IN PVCB Vcb
    )

/*++

Routine Description:

    This routine is called when the volume was locked: its owner can write on it,
    so nothing older may be written again.

--*/

{
    PAGED_CODE();

    FatxMetaLock( Vcb );
    ForgetSent( Vcb->FatxMeta );
    FatxMetaUnlock( Vcb );
}


BOOLEAN
FatxMetaStale (
    IN PIRP_CONTEXT IrpContext,
    IN PDCB Dcb
    )

/*++

Routine Description:

    This routine is called before the stream of a directory is made.  If the disk
    may have lost what was written before, it is written again now: the stream
    would read the old content.

Return Value:

    BOOLEAN - TRUE if this is not possible and a part of the directory is
        concerned.

--*/

{
    PVCB Vcb = Dcb->Vcb;
    PFATX_META M = Vcb->FatxMeta;
    BOOLEAN Stale = FALSE;
    VBO Vbo = 0;

    PAGED_CODE();

    if ((M == NULL) || (M->SentPages == 0) || !FatxMetaLost( Vcb )) { return FALSE; }

    FatxMetaLock( Vcb );

    try {

        if (!NT_SUCCESS( FlushDisk( Vcb ))) {

            while (!Stale && (Vbo < Dcb->Header.AllocationSize.LowPart)) {

                LBO Lbo;
                ULONG Length;
                BOOLEAN Allocated;
                BOOLEAN EndOnMax;
                ULONG i;

                FatLookupFileAllocation( IrpContext, Dcb, Vbo, &Lbo, &Length, &Allocated, &EndOnMax, NULL );

                if (!Allocated || (Length == 0)) { break; }

                for (i = 0; (i < META_BUCKETS) && !Stale; i += 1) {

                    PLIST_ENTRY Links;

                    for (Links = M->Sent[i].Flink; Links != &M->Sent[i]; Links = Links->Flink) {

                        PMETA_SENT Sent = CONTAINING_RECORD( Links, META_SENT, Links );

                        if ((Sent->Lbo >= Lbo) && (Sent->Lbo < Lbo + Length)) { Stale = TRUE; break; }
                    }
                }

                Vbo += Length;
            }
        }

    } finally {

        FatxMetaUnlock( Vcb );
    }

    return Stale;
}


VOID
FatxMetaForget (
    IN PVCB Vcb,
    IN PFILE_OBJECT File OPTIONAL
    )

/*++

Routine Description:

    This routine drops what was not written: for the stream of a directory that
    goes away, or for all the volume when its cache is thrown away.

--*/

{
    PFATX_META M = Vcb->FatxMeta;
    ULONG i;

    PAGED_CODE();

    if (M == NULL) { return; }

    FatxMetaLock( Vcb );

    if ((File == NULL) && !FlagOn( Vcb->VcbState, VCB_STATE_FLAG_WRITE_PROTECTED ) && (IsPending( M ) || (FatxMetaLost( Vcb ) && (M->SentPages != 0)))) { Report( Vcb, STATUS_DEVICE_NOT_CONNECTED ); }

    for (i = 0; i < META_BUCKETS; i += 1) {

        PLIST_ENTRY Links;
        PLIST_ENTRY Next;

        for (Links = M->Buckets[i].Flink; Links != &M->Buckets[i]; Links = Next) {

            PMETA_PAGE Page = CONTAINING_RECORD( Links, META_PAGE, Links );

            Next = Links->Flink;

            if ((File == NULL) || (Page->File == File)) { Drop( M, Page ); }
        }
    }

    if (File == NULL) {

        //
        //  What the disk is being told about must stay taken: FatxMetaTrimmed.
        //

        for (i = 0; i < MCB_TRIM; i += 1) { FsRtlTruncateLargeMcb( &M->Mcbs[i], 0 ); }
        ForgetSent( M );
        M->WaitingClusters = M->TrimClusters;
    }

    FatxMetaUnlock( Vcb );
}


BOOLEAN
FatxMetaCloseStream (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb,
    IN PFILE_OBJECT File,
    IN BOOLEAN Force
    )

/*++

Routine Description:

    This routine is called before the stream of a directory goes away.  A
    checkpoint can't read its pages any more after.

Arguments:

    Force - Supplies whether the stream goes away in any case.

Return Value:

    BOOLEAN - FALSE if the disk refuses the pages: the caller keeps the stream,
        and the timer writes them later, in their order.  Without it they would
        be written alone, before the chains they need.

--*/

{
    PFATX_META M = Vcb->FatxMeta;
    BOOLEAN Found = FALSE;
    BOOLEAN Keep = FALSE;
    NTSTATUS Status;
    ULONG i;

    PAGED_CODE();

    if (M == NULL) { return TRUE; }

    FatxMetaLock( Vcb );

    for (i = 0; (M->Directories != 0) && (i < META_BUCKETS) && !Found; i += 1) {

        PLIST_ENTRY Links;

        for (Links = M->Buckets[i].Flink; Links != &M->Buckets[i]; Links = Links->Flink) {

            if (CONTAINING_RECORD( Links, META_PAGE, Links )->File == File) { Found = TRUE; break; }
        }
    }

    if (Found) {

        if (!NT_SUCCESS( Status = Checkpoint( Vcb, FALSE, Force ))) {

            if (Force || (Status != STATUS_INSUFFICIENT_RESOURCES)) { FatxJournalHold( Vcb ); }

            Keep = !Force && (Vcb->VcbCondition == VcbGood) &&
                   !FlagOn( Vcb->VcbState, VCB_STATE_FLAG_LOCKED | VCB_STATE_FLAG_SHUTDOWN | VCB_STATE_FLAG_VOLUME_DISMOUNTED | VCB_STATE_FLAG_WRITE_PROTECTED );
        }

        if (!Keep) { FatxMetaForget( Vcb, File ); }
    }

    FatxMetaUnlock( Vcb );

    if (Found) { FatxMetaRelease( IrpContext, Vcb ); }

    if (Keep) { return FALSE; }

    //
    //  Nobody modifies it any more, so the cache manager can write its pages,
    //  that the disk has already, and drop the stream.
    //

    if (File->PrivateCacheMap != NULL) { CcSetAdditionalCacheAttributes( File, FALSE, FALSE ); }

    return TRUE;
}


VOID
FatxMetaClose (
    IN PVCB Vcb
    )
{
    PFATX_META M = Vcb->FatxMeta;
    ULONG i;

    PAGED_CODE();

    if (M == NULL) { return; }

    (VOID)KeCancelTimer( &M->Timer );
    KeFlushQueuedDpcs();
    (VOID)KeCancelTimer( &M->Timer );

    FatxMetaForget( Vcb, NULL );
    Vcb->FatxMeta = NULL;

    for (i = 0; i < RTL_NUMBER_OF( M->Mcbs ); i += 1) { FsRtlUninitializeLargeMcb( &M->Mcbs[i] ); }

    ExDeleteResourceLite( &M->Lock );
    ExFreePool( M->Buffer );
    ExFreePool( M );
}


VOID
FatxMetaClean (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb,
    IN BOOLEAN Always
    )

/*++

Routine Description:

    The cache manager still has as dirty what the checkpoints have written.  This
    routine lets it write it once more, when nobody can modify it.  The caller
    has nothing of the volume.

--*/

{
    PFATX_META M = Vcb->FatxMeta;
    IO_STATUS_BLOCK Iosb;
    PFCB Fcb;

    PAGED_CODE();

    if ((M == NULL) || (M->Unclean <= (Always ? 0 : META_MAX_UNCLEAN))) { return; }

    (VOID)FatAcquireExclusiveVcb( IrpContext, Vcb );

    if ((Vcb->VcbCondition != VcbGood) || FlagOn( Vcb->VcbState, VCB_STATE_FLAG_WRITE_PROTECTED | VCB_STATE_FLAG_LOCKED | VCB_STATE_FLAG_SHUTDOWN )) {

        FatReleaseVcb( IrpContext, Vcb );
        return;
    }

    FatAcquireExclusiveVolume( IrpContext, Vcb );

    try {

        if (NT_SUCCESS( FatxMetaSync( IrpContext, Vcb, FALSE )) && (M->Pages == 0)) {

            M->Unclean = 0;

            CcFlushCache( &Vcb->SectionObjectPointers, NULL, 0, &Iosb );

            for (Fcb = Vcb->RootDcb; Fcb != NULL; Fcb = FatGetNextFcbTopDown( IrpContext, Fcb, Vcb->RootDcb )) {

                if ((NodeType( Fcb ) != FAT_NTC_FCB) && (Fcb->Specific.Dcb.DirectoryFile != NULL)) {

                    CcFlushCache( &Fcb->NonPaged->SectionObjectPointers, NULL, 0, &Iosb );
                }
            }
        }

    } finally {

        FatReleaseVolume( IrpContext, Vcb );
        FatReleaseVcb( IrpContext, Vcb );
    }
}


static
VOID
MetaDpc (
    _In_ PKDPC Dpc,
    _In_opt_ PVOID Context,
    _In_opt_ PVOID Argument1,
    _In_opt_ PVOID Argument2
    )
{
    PCLEAN_AND_DIRTY_VOLUME_PACKET Packet;
    PVCB Vcb = (PVCB)Context;

    UNREFERENCED_PARAMETER( Dpc );
    UNREFERENCED_PARAMETER( Argument1 );
    UNREFERENCED_PARAMETER( Argument2 );

    Packet = ExAllocatePoolZero( NonPagedPoolNx, sizeof(CLEAN_AND_DIRTY_VOLUME_PACKET), ' taF' );

    if (Packet == NULL) {

        LARGE_INTEGER Soon;

        Soon.QuadPart = -(LONGLONG)1000 * 1000 * 10;
        (VOID)KeSetTimer( &Vcb->FatxMeta->Timer, Soon, &Vcb->FatxMeta->Dpc );
        return;
    }

    RtlZeroMemory( Packet, sizeof(CLEAN_AND_DIRTY_VOLUME_PACKET) );
    Packet->Vcb = Vcb;

#pragma warning( suppress:4996 )
    ExInitializeWorkItem( &Packet->Item, &MetaWork, Packet );

#pragma warning( suppress:4996 )
    ExQueueWorkItem( &Packet->Item, CriticalWorkQueue );
}


VOID
FatxSizeLater (
    IN PFCB Fcb
    )

/*++

Routine Description:

    This routine is called, with the file exclusive, when it has grown and its
    directory doesn't have the new size.  The timer writes it.

--*/

{
    PFATX_META M = Fcb->Vcb->FatxMeta;

    PAGED_CODE();

    //
    //  If it is in the list, the timer still has to take the file, and then
    //  waits for us.
    //

    if (Fcb->FatxLate.Flink != NULL) { return; }

    FatxMetaLock( Fcb->Vcb );

    if (Fcb->FatxLate.Flink == NULL) { InsertTailList( &M->Late, &Fcb->FatxLate ); }
    SetMetaTimer( M );

    FatxMetaUnlock( Fcb->Vcb );
}


VOID
FatxSizeDone (
    IN PFCB Fcb
    )

/*++

Routine Description:

    This routine is called when the directory has the size, or when the Fcb goes
    away.

--*/

{
    PAGED_CODE();

    if (Fcb->FatxLate.Flink == NULL) { return; }

    FatxMetaLock( Fcb->Vcb );

    if (Fcb->FatxLate.Flink != NULL) { (VOID)RemoveEntryList( &Fcb->FatxLate ); Fcb->FatxLate.Flink = NULL; }

    FatxMetaUnlock( Fcb->Vcb );
}


VOID
FatxWriteLateSizes (
    IN PVCB Vcb,
    IN BOOLEAN Timer
    )

/*++

    Puts in the directories the sizes that are late, once the data is written.
    The caller has the global resource and nothing of the volume.  The next
    checkpoint sends them, after a flush of the write cache of the disk: a size
    never tells of data that the disk doesn't have.

    With the volume shared no Fcb goes away, nor the volume.  A slow disk can
    take long to write a file, and the other volumes must be mounted and
    dismounted in the meantime: with Timer, this returns without the global
    resource.  And so that this volume can be too, what remains after a second
    waits for the next time.

--*/

{
    PFATX_META M = Vcb->FatxMeta;
    IRP_CONTEXT IrpContext;
    LIST_ENTRY Late;
    ULONGLONG Start = KeQueryInterruptTime();

    RtlZeroMemory( &IrpContext, sizeof(IRP_CONTEXT) );
    SetFlag( IrpContext.Flags, IRP_CONTEXT_FLAG_WAIT | IRP_CONTEXT_FLAG_DISABLE_WRITE_THROUGH | IRP_CONTEXT_FLAG_DISABLE_RAISE );
    IrpContext.Vcb = Vcb;

    (VOID)FatAcquireSharedVcb( &IrpContext, Vcb );
    if (Timer) { FatReleaseGlobal( &IrpContext ); }

    //
    //  A file that grows again in the meantime waits for the next time.  An Fcb
    //  can leave this list while a file is written: every access to a link is
    //  made with the lock of this module, whatever the list.
    //

    InitializeListHead( &Late );
    FatxMetaLock( Vcb );

    while (!IsListEmpty( &M->Late )) { InsertTailList( &Late, RemoveHeadList( &M->Late )); }

    while (!IsListEmpty( &Late )) {

        PFCB Fcb = CONTAINING_RECORD( RemoveHeadList( &Late ), FCB, FatxLate );
        NTSTATUS Status = STATUS_SUCCESS;

        Fcb->FatxLate.Flink = NULL;
        FatxMetaUnlock( Vcb );

        (VOID)FatAcquireExclusiveFcb( &IrpContext, Fcb );

        try {

            if ((Vcb->VcbCondition == VcbGood) && (Fcb->FcbCondition == FcbGood) && (Fcb->UncleanCount != 0) &&
                !FlagOn( Fcb->FcbState, FCB_STATE_DELETE_ON_CLOSE | FCB_STATE_PAGING_FILE | FCB_STATE_LINK ) &&
                !FlagOn( Vcb->VcbState, VCB_STATE_FLAG_WRITE_PROTECTED | VCB_STATE_FLAG_SHUTDOWN )) {

                Status = FatFlushFile( &IrpContext, Fcb, Flush );

                if (NT_SUCCESS( Status )) { FatxGrowFileSize( &IrpContext, Fcb ); } else { FatxReportLost( Vcb, Fcb, Status ); }
            }

        } except( FsRtlIsNtstatusExpected( GetExceptionCode() ) ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH ) {

            //
            //  The close of the file tries again.
            //

            FatResetExceptionState( &IrpContext );
        }

        FatUnpinRepinnedBcbs( &IrpContext );
        FatReleaseFcb( &IrpContext, Fcb );

        FatxMetaLock( Vcb );

        if (Timer && (KeQueryInterruptTime() - Start > 10 * 1000 * 1000)) { break; }
    }

    while (!IsListEmpty( &Late )) { InsertHeadList( &M->Late, RemoveTailList( &Late )); }

    FatxMetaUnlock( Vcb );
    FatReleaseVcb( &IrpContext, Vcb );
}


static
BOOLEAN
StillThere (
    PVCB Vcb
    )

/*++

Routine Description:

    This routine tells if the volume still is there.  The caller has the global
    resource.

--*/

{
    PLIST_ENTRY Links;

    PAGED_CODE();

    for (Links = FatData.VcbQueue.Flink; Links != &FatData.VcbQueue; Links = Links->Flink) {

        if (CONTAINING_RECORD( Links, VCB, VcbLinks ) == Vcb) { return TRUE; }
    }

    return FALSE;
}


static
VOID
Work (
    PIRP_CONTEXT IrpContext,
    PVCB Vcb
    )

/*++

Routine Description:

    This routine makes the checkpoint of the timer.  The caller has the global
    resource.

--*/

{
    PFATX_META M = Vcb->FatxMeta;

    PAGED_CODE();

    try {

        //
        //  What is freed waits one more second, and is then written with the
        //  rest.  Once nothing more comes, the write cache of the disk is
        //  flushed, one time.
        //

        FatxMetaLock( Vcb );

        if (M->Pages == 0) {

            M->Failures = NT_SUCCESS( FlushDisk( Vcb )) ? 0 : M->Failures + 1;

        } else {

            (VOID)Checkpoint( Vcb, TRUE, FALSE );
        }

        if (M->Unflushed || !IsListEmpty( &M->Late )) { SetMetaTimer( M ); }

        FatxMetaUnlock( Vcb );

        FatxMetaRelease( IrpContext, Vcb );
        FatxMetaClean( IrpContext, Vcb, FALSE );

    } except( FsRtlIsNtstatusExpected(GetExceptionCode()) ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH ) {

        NOTHING;
    }
}


static
VOID
MetaWork (
    PVOID Parameter
    )

/*++

Routine Description:

    This routine does the work of the timer.  The volume can have gone away
    since, see also FatDeferredCleanVolume.

--*/

{
    PCLEAN_AND_DIRTY_VOLUME_PACKET Packet = Parameter;
    PVCB Vcb = Packet->Vcb;
    IRP_CONTEXT IrpContext;
    PFATX_META M;
    PDEVICE_OBJECT Device = NULL;

    PAGED_CODE();

    ExFreePool( Packet );

    FsRtlEnterFileSystem();
    IoSetTopLevelIrp( (PIRP)FSRTL_FSP_TOP_LEVEL_IRP );

    RtlZeroMemory( &IrpContext, sizeof(IRP_CONTEXT) );
    SetFlag( IrpContext.Flags, IRP_CONTEXT_FLAG_WAIT );

    FatAcquireSharedGlobal( &IrpContext );

    if (StillThere( Vcb ) && ((M = Vcb->FatxMeta) != NULL)) {

        InterlockedExchange( &M->TimerSet, 0 );

        if (Vcb->VcbCondition != VcbGood) {

            NOTHING;

        //
        //  Nobody may come for a long time: have the volume verified now.  If
        //  it still is the same, the verification has everything written.
        //

        } else if (FatxMediumChanged( Vcb )) {

            if (!FlagOn( Vcb->VcbState, VCB_STATE_VPB_NOT_ON_DEVICE )) {

                Device = Vcb->Vpb->RealDevice;
                ObReferenceObject( Device );
            }

            FatxMetaLock( Vcb );
            M->Failures += 1;
            SetMetaTimer( M );
            FatxMetaUnlock( Vcb );

        } else {

            if (!IsListEmpty( &M->Late )) {

                FatxWriteLateSizes( Vcb, TRUE );
                FatAcquireSharedGlobal( &IrpContext );
            }

            //
            //  The volume can have gone away in the meantime.
            //

            if (StillThere( Vcb ) && ((M = Vcb->FatxMeta) != NULL) && (Vcb->VcbCondition == VcbGood)) { Work( &IrpContext, Vcb ); }
        }
    }

    FatReleaseGlobal( &IrpContext );

    IoSetTopLevelIrp( NULL );

    if (Device != NULL) {

        (VOID)IoVerifyVolume( Device, FALSE );
        ObDereferenceObject( Device );
    }

    FsRtlExitFileSystem();
}
