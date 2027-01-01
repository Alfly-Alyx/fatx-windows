/*++

Copyright (c) 2026 FATX for Windows contributors
SPDX-License-Identifier: MIT

This file is not part of the fastfat sample: see LICENSE at the root.

Module Name:

    FatxMem.c

Abstract:

    This module waits when there is no memory left.

    Most requests can just fail.  But a request that fails has to undo what it
    did, a handle that is closed has to leave the size of the file in its
    directory, and the metadata that waits has to be written: all of that needs
    memory too, and gives clusters back instead of losing them.  So everything
    here asks again for one second at most, which is long for a system that has
    memory to find, and only fails then.

    A refusal must mean that nothing was done: the same request can be sent
    again.  So what can't be undone without memory, once it has begun, and the
    close of a handle, which nobody does twice, wait for ten seconds: see
    FatxMustHaveMemory.

    The names of the system are replaced by these in FatProcs.h.

--*/

#define FATX_MEMORY_MODULE

#include "fatprocs.h"

#define MEMORY_TRIES        (100)
#define MEMORY_MUST_TRIES   (1000)
#define MEMORY_PAGE_TRIES   (500)
#define MEMORY_DELAY        (-(LONGLONG)10 * 1000 * 10)     // 10 ms
#define MEMORY_GIVEN_UP     ((LONGLONG)1000 * 1000 * 10)    // 1 s

static LONGLONG volatile GivenUp;
static LONGLONG volatile MustGivenUp;

static PKTHREAD volatile MustThreads[64];

//
//  How many times something was refused for lack of memory, by the system or by
//  the disk.  A mount that asks a question, and gets no answer, must not take it
//  for a no: it compares this before and after.
//

LONG volatile FatxMemoryRefused;


static BOOLEAN GiveUp( VOID ) { InterlockedIncrement( &FatxMemoryRefused ); return FALSE; }


VOID
FatxMustHaveMemory (
    IN PIRP_CONTEXT IrpContext
    )

/*++

Routine Description:

    From this call to FatxCanFail, or to the end of the request, what this thread
    asks is waited for much longer.  If too many threads do this at the same
    time, the last ones only wait as usual.

--*/

{
    PKTHREAD Thread = KeGetCurrentThread();
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF( MustThreads ); i += 1) { if (MustThreads[i] == Thread) { return; } }

    for (i = 0; i < RTL_NUMBER_OF( MustThreads ); i += 1) {

        if ((MustThreads[i] == NULL) &&
            (InterlockedCompareExchangePointer( (PVOID volatile *)&MustThreads[i], Thread, NULL ) == NULL)) {

            SetFlag( IrpContext->Flags, IRP_CONTEXT_FLAG_MUST_HAVE_MEMORY );
            return;
        }
    }
}


VOID
FatxCanFail (
    IN PIRP_CONTEXT IrpContext
    )
{
    PKTHREAD Thread = KeGetCurrentThread();
    ULONG i;

    if (!FlagOn( IrpContext->Flags, IRP_CONTEXT_FLAG_MUST_HAVE_MEMORY )) { return; }

    ClearFlag( IrpContext->Flags, IRP_CONTEXT_FLAG_MUST_HAVE_MEMORY );

    for (i = 0; i < RTL_NUMBER_OF( MustThreads ); i += 1) {

        if (MustThreads[i] == Thread) { (VOID)InterlockedExchangePointer( (PVOID volatile *)&MustThreads[i], NULL ); }
    }
}


static
BOOLEAN
Must (
    VOID
    )
{
    PKTHREAD Thread = KeGetCurrentThread();
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF( MustThreads ); i += 1) { if (MustThreads[i] == Thread) { return TRUE; } }

    return FALSE;
}


BOOLEAN
FatxWaitForMemory (
    IN OUT PULONG Tries
    )

/*++

Routine Description:

    This routine is called when memory was refused.

Arguments:

    Tries - Supplies how many times it was, zero at first

Return Value:

    BOOLEAN - TRUE if the caller can ask again, FALSE if it must fail.

--*/

{
    PIRP Top = IoGetTopLevelIrp();
    LARGE_INTEGER Delay;
    LARGE_INTEGER Now;
    LONGLONG volatile *Last;
    ULONG Most;

    if (KeGetCurrentIrql() > APC_LEVEL) { return GiveUp(); }

    //
    //  The system writes its pages to find memory.  The whole request begins
    //  again, without the locks: see FatxPageWriteAgain.
    //

    if (Top == (PIRP)FSRTL_MOD_WRITE_TOP_LEVEL_IRP) { return GiveUp(); }
    if (((ULONG_PTR)Top > FSRTL_MAX_TOP_LEVEL_IRP_FLAG) && FlagOn( Top->Flags, IRP_PAGING_IO )) { return GiveUp(); }

    KeQuerySystemTime( &Now );

    if (Must()) { Last = &MustGivenUp; Most = MEMORY_MUST_TRIES; } else { Last = &GivenUp; Most = MEMORY_TRIES; }

    //
    //  One request can ask many times: when one second was not enough, the next
    //  ones don't wait another.
    //

    if ((*Tries == 0) && ((ULONGLONG)(Now.QuadPart - *Last) < MEMORY_GIVEN_UP)) { return GiveUp(); }

    if (*Tries >= Most) {

        *Last = Now.QuadPart;
        return GiveUp();
    }

    *Tries += 1;

    Delay.QuadPart = MEMORY_DELAY;
    (VOID)KeDelayExecutionThread( KernelMode, FALSE, &Delay );

    return TRUE;
}


BOOLEAN
FatxPageWriteAgain (
    IN PIRP_CONTEXT IrpContext OPTIONAL,
    IN PIRP Irp,
    IN OUT PNTSTATUS Status,
    IN BOOLEAN Nobody,
    IN OUT PULONG Tries
    )

/*++

Routine Description:

    This routine is called when a write has raised, before the request is
    completed.  If it was for the pages of a file, and there was no memory, the
    system may count them as written, or drop them, whatever the error is: the
    program was told long ago that they were, and nobody would know.  So the same
    request begins again, for some seconds.  The locks were released in between.

    When that is not enough, the bytes are remembered.  Windows keeps such a page
    and writes it again later, and then nothing has happened.  If it does not,
    FatxTellMissing says that a delayed write has failed, and the next
    FlushFileBuffers returns an error.

    The lazy writer and the modified page writer get the error that fastfat gives
    when it can't write a page now.  Windows would hide that error from a program
    that flushes a view of the file, so everybody else gets the real one.

Arguments:

    Status - Supplies why it has raised, and returns the error to give

    Nobody - Supplies whether the system writes these pages by itself.  If not,
        they are flushed by a request, which waits like any other.

    Tries - Supplies how many times this was called for this request, zero at
        first

Return Value:

    BOOLEAN - TRUE if the request must begin again.

--*/

{
    PFCB Fcb = IoGetCurrentIrpStackLocation( Irp )->FileObject->FsContext;
    LONGLONG volatile *Last = Must() ? &MustGivenUp : &GivenUp;
    ULONG Most = Nobody ? MEMORY_PAGE_TRIES : Must() ? MEMORY_MUST_TRIES : MEMORY_TRIES;
    LARGE_INTEGER Delay;
    LARGE_INTEGER Now;

    if (IrpContext != NULL) { *Status = IrpContext->ExceptionStatus; }

    if ((*Status != STATUS_INSUFFICIENT_RESOURCES) || !FlagOn( Irp->Flags, IRP_PAGING_IO ) ||
        (Fcb == NULL) || (NodeType( Fcb ) != FAT_NTC_FCB)) { return FALSE; }

    KeQuerySystemTime( &Now );

    if ((KeGetCurrentIrql() > APC_LEVEL) || (*Tries >= Most) ||
        (!Nobody && (*Tries == 0) && ((ULONGLONG)(Now.QuadPart - *Last) < MEMORY_GIVEN_UP))) {

        if (!Nobody && (*Tries != 0)) { *Last = Now.QuadPart; }

        FatxNoteMissing( Fcb->NonPaged, Irp, STATUS_INSUFFICIENT_RESOURCES );
        InterlockedIncrement( &Fcb->NonPaged->FatxGivenUp );

        //
        //  In the Fsp, it isn't known who waits for the request.
        //

        if (Nobody && ((IrpContext == NULL) || !FlagOn( IrpContext->Flags, IRP_CONTEXT_FLAG_IN_FSP ))) {

            *Status = STATUS_FILE_LOCK_CONFLICT;
            if (IrpContext != NULL) { IrpContext->ExceptionStatus = STATUS_FILE_LOCK_CONFLICT; }
        }

        return FALSE;
    }

    *Tries += 1;

    if (IrpContext != NULL) {

        FatResetExceptionState( IrpContext );

        //
        //  It was in the stack of FatCommonWrite, or it is used again.
        //

        if (FlagOn( IrpContext->Flags, IRP_CONTEXT_STACK_IO_CONTEXT )) {

            ClearFlag( IrpContext->Flags, IRP_CONTEXT_STACK_IO_CONTEXT );
            IrpContext->FatIoContext = NULL;

        } else if ((IrpContext->FatIoContext != NULL) && (IrpContext->FatIoContext->ZeroMdl != NULL)) {

            IoFreeMdl( IrpContext->FatIoContext->ZeroMdl );
            IrpContext->FatIoContext->ZeroMdl = NULL;
        }
    }

    Delay.QuadPart = MEMORY_DELAY;
    (VOID)KeDelayExecutionThread( KernelMode, FALSE, &Delay );

    return TRUE;
}


PVOID
FatxAllocatePool (
    IN POOL_TYPE PoolType,
    IN SIZE_T Size,
    IN ULONG Tag
    )

/*++

    Raises if there is no memory.

--*/

{
    ULONG Tries = 0;
    PVOID Buffer;

#pragma warning( suppress:4996 )
    while ((Buffer = ExAllocatePoolWithTag( PoolType, Size, Tag )) == NULL) {

        if (!FatxWaitForMemory( &Tries )) { ExRaiseStatus( STATUS_INSUFFICIENT_RESOURCES ); }
    }

    return Buffer;
}


PVOID
FatxTryAllocatePool (
    IN POOL_TYPE PoolType,
    IN SIZE_T Size,
    IN ULONG Tag
    )

/*++

    Gives NULL if there is no memory.

--*/

{
    ULONG Tries = 0;
    PVOID Buffer;

#pragma warning( suppress:4996 )
    while (((Buffer = ExAllocatePoolWithTag( PoolType, Size, Tag )) == NULL) && FatxWaitForMemory( &Tries )) { NOTHING; }

    return Buffer;
}


PVOID
FatxAllocateLookaside (
    IN PNPAGED_LOOKASIDE_LIST List,
    IN BOOLEAN Must
    )

/*++

Arguments:

    Must - Supplies whether the caller can't fail: it waits as long as it takes.
        Without it, raises if there is no memory.

--*/

{
    ULONG Tries = 0;
    PVOID Buffer;

    while ((Buffer = ExAllocateFromNPagedLookasideList( List )) == NULL) {

        if (Must) {

            LARGE_INTEGER Delay;

            Delay.QuadPart = MEMORY_DELAY;
            (VOID)KeDelayExecutionThread( KernelMode, FALSE, &Delay );

        } else if (!FatxWaitForMemory( &Tries )) {

            ExRaiseStatus( STATUS_INSUFFICIENT_RESOURCES );
        }
    }

    return Buffer;
}


//
//  What raises in the system.  Nothing was changed when it raises for lack of
//  memory.
//

#define AGAIN(WHAT) {                                                          \
    ULONG Tries = 0;                                                           \
    for (;;) {                                                                 \
        BOOLEAN Refused = FALSE;                                               \
        try { WHAT; }                                                          \
        except( (GetExceptionCode() == STATUS_INSUFFICIENT_RESOURCES) ?        \
                EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH ) {      \
            Refused = TRUE;                                                    \
        }                                                                      \
        if (!Refused) { break; }                                               \
        if (!FatxWaitForMemory( &Tries )) { ExRaiseStatus( STATUS_INSUFFICIENT_RESOURCES ); } \
    }                                                                          \
}

BOOLEAN
FatxMapData (
    IN PFILE_OBJECT File,
    IN PLARGE_INTEGER Offset,
    IN ULONG Length,
    IN ULONG Flags,
    OUT PVOID *Bcb,
    OUT PVOID *Buffer
    )
{
    BOOLEAN Result = FALSE;

    AGAIN( Result = CcMapData( File, Offset, Length, Flags, Bcb, Buffer ) );
    return Result;
}

BOOLEAN
FatxPinRead (
    IN PFILE_OBJECT File,
    IN PLARGE_INTEGER Offset,
    IN ULONG Length,
    IN ULONG Flags,
    OUT PVOID *Bcb,
    OUT PVOID *Buffer
    )
{
    BOOLEAN Result = FALSE;

    AGAIN( Result = CcPinRead( File, Offset, Length, Flags, Bcb, Buffer ) );
    return Result;
}

VOID
FatxInitializeCacheMap (
    IN PFILE_OBJECT File,
    IN PCC_FILE_SIZES Sizes,
    IN BOOLEAN PinAccess,
    IN PCACHE_MANAGER_CALLBACKS Callbacks,
    IN PVOID Context
    )
{
    AGAIN( CcInitializeCacheMap( File, Sizes, PinAccess, Callbacks, Context ) );
}

PFILE_OBJECT
FatxCreateStreamFileObject (
    IN PFILE_OBJECT File OPTIONAL,
    IN PDEVICE_OBJECT Device OPTIONAL
    )
{
    PFILE_OBJECT Stream = NULL;

    AGAIN( Stream = IoCreateStreamFileObject( File, Device ) );
    return Stream;
}

VOID
FatxInitializeLargeMcb (
    IN PLARGE_MCB Mcb,
    IN POOL_TYPE PoolType
    )
{
    AGAIN( FsRtlInitializeLargeMcb( Mcb, PoolType ) );
}

VOID
FatxInitializeTwoLargeMcbs (
    IN PLARGE_MCB First,
    IN PLARGE_MCB Second
    )

//
//  Both, or none: then it raises.
//

{
    FatxInitializeLargeMcb( First, PagedPool );

    try {

        FatxInitializeLargeMcb( Second, PagedPool );

    } finally {

        if (AbnormalTermination()) { FsRtlUninitializeLargeMcb( First ); }
    }
}

BOOLEAN
FatxAddLargeMcbEntry (
    IN PLARGE_MCB Mcb,
    IN LONGLONG Vbn,
    IN LONGLONG Lbn,
    IN LONGLONG Count
    )
{
    BOOLEAN Result = FALSE;

    AGAIN( Result = FsRtlAddLargeMcbEntry( Mcb, Vbn, Lbn, Count ) );
    return Result;
}

VOID
FatxRemoveLargeMcbEntry (
    IN PLARGE_MCB Mcb,
    IN LONGLONG Vbn,
    IN LONGLONG Count
    )
{
    AGAIN( FsRtlRemoveLargeMcbEntry( Mcb, Vbn, Count ) );
}


//
//  What returns NULL.
//

PMDL
FatxAllocateMdl (
    IN PVOID Address OPTIONAL,
    IN ULONG Length,
    IN BOOLEAN Secondary,
    IN BOOLEAN Quota,
    IN OUT PIRP Irp OPTIONAL
    )
{
    ULONG Tries = 0;
    PMDL Mdl;

    while (((Mdl = IoAllocateMdl( Address, Length, Secondary, Quota, Irp )) == NULL) && FatxWaitForMemory( &Tries )) { NOTHING; }
    return Mdl;
}

PIRP
FatxMakeAssociatedIrp (
    IN PIRP Irp,
    IN CCHAR StackSize
    )
{
    ULONG Tries = 0;
    PIRP Associated;

    while (((Associated = IoMakeAssociatedIrp( Irp, StackSize )) == NULL) && FatxWaitForMemory( &Tries )) { NOTHING; }
    return Associated;
}

PIRP
FatxBuildFsdRequest (
    IN ULONG MajorFunction,
    IN PDEVICE_OBJECT Device,
    IN OUT PVOID Buffer OPTIONAL,
    IN ULONG Length,
    IN PLARGE_INTEGER Offset OPTIONAL,
    IN PKEVENT Event,
    OUT PIO_STATUS_BLOCK Iosb
    )
{
    ULONG Tries = 0;
    PIRP Irp;

    while (((Irp = IoBuildSynchronousFsdRequest( MajorFunction, Device, Buffer, Length, Offset, Event, Iosb )) == NULL) && FatxWaitForMemory( &Tries )) { NOTHING; }
    return Irp;
}

PIRP
FatxBuildDeviceIoControlRequest (
    IN ULONG Code,
    IN PDEVICE_OBJECT Device,
    IN PVOID Input OPTIONAL,
    IN ULONG InputLength,
    OUT PVOID Output OPTIONAL,
    IN ULONG OutputLength,
    IN BOOLEAN Internal,
    IN PKEVENT Event,
    OUT PIO_STATUS_BLOCK Iosb
    )
{
    ULONG Tries = 0;
    PIRP Irp;

    while (((Irp = IoBuildDeviceIoControlRequest( Code, Device, Input, InputLength, Output, OutputLength, Internal, Event, Iosb )) == NULL) && FatxWaitForMemory( &Tries )) { NOTHING; }
    return Irp;
}
