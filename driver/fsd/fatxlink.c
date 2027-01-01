/*++

Copyright (c) 2026 FATX for Windows contributors
SPDX-License-Identifier: MIT

This file is not part of the fastfat sample: see LICENSE at the root.

Module Name:

    FatxLink.c

Abstract:

    This module implements the reparse points: symbolic links and junctions.

    FATX has nothing for them.  What is on the disk is ordinary, so that the
    console, or any other program that knows FATX, can rename, move, copy and
    delete a link, and so that a check of the volume finds nothing wrong:

      - a link to a file is a small file with the system attribute.  Its content
        is a header and the reparse data.

      - a link to a directory is a directory with the system attribute, that has
        this small file in it, under the name of FATX_LINK_NAME.

    The system attribute makes the search cheap: only what has it is read.  It
    is never shown for a link.

    The content is written, with its chain, before anything points to it, and
    one sector makes the link appear or disappear.  The content is never in the
    cache of the file: an open link has a size of zero, as on NTFS.

--*/

#include "fatprocs.h"

#define BugCheckFileId                   (0x00220000)
#define Dbg                              (DEBUG_TRACE_FSCTRL)

#define FATX_LINK_NAME       "fatxfsd.link"
#define FATX_LINK_NAME_W     L"fatxfsd.link"
#define FATX_LINK_OLD_NAME   "openfatx.link"
#define TAG_LINK             ('LtaF')

typedef struct _FATX_LINK_HEADER {

    UCHAR Signature[16];
    ULONG Length;
    ULONG Checksum;

} FATX_LINK_HEADER;

static const UCHAR LinkSignature[16] = "FATXFSD link 1";

//
//  The links made by the first versions stay readable.
//

static const UCHAR LinkOldSignature[16] = "OpenFATX link 1";

#define LINK_MINIMUM_SIZE    (sizeof(FATX_LINK_HEADER) + REPARSE_DATA_BUFFER_HEADER_SIZE)
#define LINK_MAXIMUM_SIZE    (sizeof(FATX_LINK_HEADER) + MAXIMUM_REPARSE_DATA_BUFFER_SIZE)

//
//  The link of a directory is searched in this many bytes of its first cluster.
//

#define LINK_SEARCH_SIZE     (0x1000)

static ULONG LinkChecksum( PUCHAR, ULONG );
static BOOLEAN IsLinkName( PDIRENT );
static NTSTATUS ReadLinkFile( PIRP_CONTEXT, PVCB, ULONG, ULONG, PREPARSE_DATA_BUFFER *, PULONG );
static VOID WriteLinkFile( PIRP_CONTEXT, PVCB, PREPARSE_DATA_BUFFER, ULONG, PLARGE_MCB );
static ULONG FirstClusterOfMcb( PVCB, PLARGE_MCB );
static BOOLEAN MayCreateSymbolicLink( PIRP );
static VOID LoadChain( PIRP_CONTEXT, PVCB, ULONG, PLARGE_MCB );
static PDIRENT PinChild( PIRP_CONTEXT, PDCB, PBCB *, PULONG );
static VOID SetLink( PIRP_CONTEXT, PFCB, PREPARSE_DATA_BUFFER, ULONG );

#ifdef ALLOC_PRAGMA
#pragma alloc_text(PAGE, LinkChecksum)
#pragma alloc_text(PAGE, IsLinkName)
#pragma alloc_text(PAGE, ReadLinkFile)
#pragma alloc_text(PAGE, WriteLinkFile)
#pragma alloc_text(PAGE, FirstClusterOfMcb)
#pragma alloc_text(PAGE, MayCreateSymbolicLink)
#pragma alloc_text(PAGE, LoadChain)
#pragma alloc_text(PAGE, PinChild)
#pragma alloc_text(PAGE, SetLink)
#pragma alloc_text(PAGE, FatxLinkRead)
#pragma alloc_text(PAGE, FatxLinkAttach)
#pragma alloc_text(PAGE, FatxLinkReparse)
#pragma alloc_text(PAGE, FatxLinkIsChild)
#pragma alloc_text(PAGE, FatxLinkRemove)
#pragma alloc_text(PAGE, FatxReparsePoint)
#endif


static
ULONG
LinkChecksum (
    IN PUCHAR Data,
    IN ULONG Length
    )
{
    ULONG Sum = 0x811C9DC5;

    PAGED_CODE();

    while (Length--) { Sum = (Sum ^ *Data++) * 0x01000193; }

    return Sum;
}


static
BOOLEAN
IsLinkName (
    IN PDIRENT Dirent
    )
{
    ULONG i;
    PCSTR Name = FATX_LINK_NAME;

    PAGED_CODE();

    if (Dirent->NameLength == sizeof(FATX_LINK_OLD_NAME) - 1) { Name = FATX_LINK_OLD_NAME; }
    else if (Dirent->NameLength != sizeof(FATX_LINK_NAME) - 1) { return FALSE; }

    for (i = 0; i < Dirent->NameLength; i += 1) {

        if ((Dirent->Name[i] | 0x20) != (Name[i] | 0x20)) { return FALSE; }
    }

    return !FlagOn( FatxGetAttributes( Dirent ), FAT_DIRENT_ATTR_DIRECTORY );
}


static
NTSTATUS
ReadLinkFile (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb,
    IN ULONG Cluster,
    IN ULONG FileSize,
    OUT PREPARSE_DATA_BUFFER *Reparse,
    OUT PULONG Length
    )

/*++

Routine Description:

    This routine reads the content of a link from the disk, and checks it.

Return Value:

    STATUS_NOT_A_REPARSE_POINT if this file is something else, or an error of
    the disk.  The caller frees the buffer.

--*/

{
    ULONG ClusterSize = 1ul << Vcb->AllocationSupport.LogOfBytesPerCluster;
    ULONG SectorMask = Vcb->Bpb.BytesPerSector - 1;
    ULONG Offset;
    ULONG Next;
    NTSTATUS Status = STATUS_NOT_A_REPARSE_POINT;
    PUCHAR Buffer;
    FATX_LINK_HEADER *Header;
    FAT_ENUMERATION_CONTEXT Context = {0};

    PAGED_CODE();

    *Reparse = NULL;

    if ((FileSize < LINK_MINIMUM_SIZE) || (FileSize > LINK_MAXIMUM_SIZE)) { return STATUS_NOT_A_REPARSE_POINT; }

    Buffer = FsRtlAllocatePoolWithTag( NonPagedPoolNx, (FileSize + SectorMask) & ~SectorMask, TAG_LINK );
    Header = (FATX_LINK_HEADER *)Buffer;

    try {

        for (Offset = 0; Offset < FileSize; Offset += ClusterSize) {

            ULONG Bytes = min( ClusterSize, ((FileSize - Offset) + SectorMask) & ~SectorMask );

            if ((Cluster < 2) || (Cluster >= Vcb->AllocationSupport.NumberOfClusters + 2)) { try_return( Status = STATUS_NOT_A_REPARSE_POINT ); }

            Status = FatxReadWrite( Vcb, IRP_MJ_READ, FatGetLboFromIndex( Vcb, Cluster ), Buffer + Offset, Bytes );
            if (!NT_SUCCESS( Status )) { try_return( NOTHING ); }

            if (Offset == 0) {

                if ((!RtlEqualMemory( Header->Signature, LinkSignature, sizeof(LinkSignature) ) &&
                     !RtlEqualMemory( Header->Signature, LinkOldSignature, sizeof(LinkOldSignature) )) ||
                    (Header->Length != FileSize - sizeof(FATX_LINK_HEADER))) {

                    try_return( Status = STATUS_NOT_A_REPARSE_POINT );
                }
            }

            if (FileSize - Offset > ClusterSize) {

                FatLookupFatEntry( IrpContext, Vcb, Cluster, &Next, &Context );
                Cluster = Next;
            }
        }

        *Length = Header->Length;

        if ((LinkChecksum( Buffer + sizeof(FATX_LINK_HEADER), *Length ) != Header->Checksum) ||
            !NT_SUCCESS( FsRtlValidateReparsePointBuffer( *Length, (PREPARSE_DATA_BUFFER)(Buffer + sizeof(FATX_LINK_HEADER)) ))) {

            try_return( Status = STATUS_NOT_A_REPARSE_POINT );
        }

        *Reparse = FsRtlAllocatePoolWithTag( PagedPool, *Length, TAG_LINK );
        RtlCopyMemory( *Reparse, Buffer + sizeof(FATX_LINK_HEADER), *Length );
        Status = STATUS_SUCCESS;

    try_exit: NOTHING;
    } finally {

        FatUnpinBcb( IrpContext, Context.Bcb );
        ExFreePool( Buffer );
    }

    return Status;
}


_Requires_lock_held_(_Global_critical_region_)
NTSTATUS
FatxLinkRead (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb,
    IN BOOLEAN Directory,
    IN ULONG FirstCluster,
    IN ULONG FileSize,
    OUT PREPARSE_DATA_BUFFER *Reparse,
    OUT PULONG Length
    )

/*++

Routine Description:

    This routine reads the reparse data of a file or directory.

Arguments:

    FirstCluster, FileSize - From the dirent.  FileSize is not used for a
        directory.

    Reparse - Receives the data, in paged pool, that the caller frees.

Return Value:

    STATUS_NOT_A_REPARSE_POINT if this is not a link.

--*/

{
    ULONG Bytes;
    ULONG i;
    PDIRENT Dirents;
    NTSTATUS Status;

    PAGED_CODE();

    *Reparse = NULL;

    if (FirstCluster == 0) { return STATUS_NOT_A_REPARSE_POINT; }

    if (!Directory) { return ReadLinkFile( IrpContext, Vcb, FirstCluster, FileSize, Reparse, Length ); }

    if (FirstCluster >= Vcb->AllocationSupport.NumberOfClusters + 2) { return STATUS_NOT_A_REPARSE_POINT; }

    Bytes = min( LINK_SEARCH_SIZE, 1ul << Vcb->AllocationSupport.LogOfBytesPerCluster );
    Dirents = FsRtlAllocatePoolWithTag( NonPagedPoolNx, Bytes, TAG_LINK );

    try {

        Status = FatxReadWrite( Vcb, IRP_MJ_READ, FatGetLboFromIndex( Vcb, FirstCluster ), Dirents, Bytes );

        if (NT_SUCCESS( Status )) {

            Status = STATUS_NOT_A_REPARSE_POINT;

            for (i = 0; (i < Bytes / sizeof(DIRENT)) && !FatxIsDirentEnd( &Dirents[i] ); i += 1) {

                if (!FatxIsDirentDeleted( &Dirents[i] ) && IsLinkName( &Dirents[i] )) {

                    Status = ReadLinkFile( IrpContext,
                                           Vcb,
                                           FatxGetFirstCluster( Vcb, &Dirents[i] ),
                                           FatxGetFileSize( Vcb, &Dirents[i] ),
                                           Reparse,
                                           Length );
                    break;
                }
            }
        }

    } finally {

        ExFreePool( Dirents );
    }

    return Status;
}


_Requires_lock_held_(_Global_critical_region_)
ULONG
FatxLinkTagOfDirent (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb,
    IN PDIRENT Dirent
    )

/*++

Routine Description:

    This routine returns the tag of a link, or zero for anything else.  A link
    that cannot be read is an ordinary file here, so that a bad sector doesn't
    prevent from listing its directory.

--*/

{
    PREPARSE_DATA_BUFFER Reparse;
    ULONG Length;
    ULONG Tag = 0;

    if (!FlagOn( FatxGetAttributes( Dirent ), FAT_DIRENT_ATTR_SYSTEM )) { return 0; }

    if (NT_SUCCESS( FatxLinkRead( IrpContext,
                                  Vcb,
                                  BooleanFlagOn( FatxGetAttributes( Dirent ), FAT_DIRENT_ATTR_DIRECTORY ),
                                  FatxGetFirstCluster( Vcb, Dirent ),
                                  FatxGetFileSize( Vcb, Dirent ),
                                  &Reparse,
                                  &Length ))) {

        Tag = Reparse->ReparseTag;
        ExFreePool( Reparse );
    }

    return Tag;
}


_Requires_lock_held_(_Global_critical_region_)
VOID
FatxLinkAttach (
    IN PIRP_CONTEXT IrpContext,
    IN PFCB Fcb,
    IN PDIRENT Dirent
    )

/*++

Routine Description:

    This routine is called when an Fcb or a Dcb is created.  If this is a link,
    it says so in it.  The size of a link is zero for everybody, its size on the
    disk is kept apart.

--*/

{
    PAGED_CODE();

    Fcb->LinkTag = FatxLinkTagOfDirent( IrpContext, Fcb->Vcb, Dirent );

    if (Fcb->LinkTag == 0) { return; }

    SetFlag( Fcb->FcbState, FCB_STATE_LINK );

    if (NodeType( Fcb ) == FAT_NTC_FCB) {

        Fcb->LinkSize = FatxGetFileSize( Fcb->Vcb, Dirent );
        Fcb->Header.FileSize.LowPart = 0;
        Fcb->Header.ValidDataLength.LowPart = 0;
        Fcb->ValidDataToDisk = 0;
    }
}


_Requires_lock_held_(_Global_critical_region_)
NTSTATUS
FatxLinkReparse (
    IN PIRP_CONTEXT IrpContext,
    IN PIRP Irp,
    IN PVCB Vcb,
    IN BOOLEAN Directory,
    IN ULONG FirstCluster,
    IN ULONG FileSize,
    IN PUNICODE_STRING LinkName
    )

/*++

Routine Description:

    This routine gives the target of a link that is in the path of a create to
    the I/O manager, that starts again with the new name.

Arguments:

    LinkName - The name of the link.  This is a part of the name in the file
        object: what follows it has not been parsed.

Return Value:

    STATUS_REPARSE, or an error.

--*/

{
    PUNICODE_STRING FullName = &IoGetCurrentIrpStackLocation( Irp )->FileObject->FileName;
    PREPARSE_DATA_BUFFER Reparse;
    ULONG Length;
    NTSTATUS Status;

    PAGED_CODE();

    Status = FatxLinkRead( IrpContext, Vcb, Directory, FirstCluster, FileSize, &Reparse, &Length );

    if (!NT_SUCCESS( Status )) { return (Status == STATUS_NOT_A_REPARSE_POINT) ? STATUS_IO_REPARSE_DATA_INVALID : Status; }

    Reparse->Reserved = (USHORT)(((PUCHAR)FullName->Buffer + FullName->Length) - ((PUCHAR)LinkName->Buffer + LinkName->Length));

    NT_ASSERT( Reparse->Reserved <= FullName->Length );

    //
    //  The I/O manager frees the buffer.
    //

    Irp->Tail.Overlay.AuxiliaryBuffer = (PCHAR)Reparse;
    Irp->IoStatus.Information = Reparse->ReparseTag;

    return STATUS_REPARSE;
}


BOOLEAN
FatxLinkIsChild (
    IN PDCB Dcb,
    IN PDIRENT Dirent
    )

/*++

Routine Description:

    This routine tells if a dirent is the content of the link that its directory
    is.  Nobody sees it.

--*/

{
    PAGED_CODE();

    return FlagOn( Dcb->FcbState, FCB_STATE_LINK ) && IsLinkName( Dirent );
}


static
BOOLEAN
MayCreateSymbolicLink (
    IN PIRP Irp
    )

/*++

Routine Description:

    The rule of Windows: the privilege, or the developer mode.

--*/

{
    LUID Privilege = { SE_CREATE_SYMBOLIC_LINK_PRIVILEGE, 0 };
    ULONG Developer = 0;
    ULONG Default = 0;
    RTL_QUERY_REGISTRY_TABLE Query[2];

    PAGED_CODE();

    if (SeSinglePrivilegeCheck( Privilege, Irp->RequestorMode )) { return TRUE; }

    RtlZeroMemory( Query, sizeof(Query) );
    Query[0].Flags = RTL_QUERY_REGISTRY_DIRECT | RTL_QUERY_REGISTRY_TYPECHECK;
    Query[0].Name = L"AllowDevelopmentWithoutDevLicense";
    Query[0].EntryContext = &Developer;
    Query[0].DefaultType = (REG_DWORD << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT) | REG_DWORD;
    Query[0].DefaultData = &Default;
    Query[0].DefaultLength = sizeof(Default);

    return NT_SUCCESS( RtlQueryRegistryValues( RTL_REGISTRY_ABSOLUTE,
                                               L"\\Registry\\Machine\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AppModelUnlock",
                                               Query,
                                               NULL,
                                               NULL )) && (Developer == 1);
}


static
ULONG
FirstClusterOfMcb (
    IN PVCB Vcb,
    IN PLARGE_MCB Mcb
    )
{
    VBO Vbo;
    LBO Lbo;
    ULONG ByteCount;

    PAGED_CODE();

    return FatGetNextMcbEntry( Vcb, Mcb, 0, &Vbo, &Lbo, &ByteCount ) ? FatGetIndexFromLbo( Vcb, Lbo ) : 0;
}


static
VOID
LoadChain (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb,
    IN ULONG Cluster,
    IN OUT PLARGE_MCB Mcb
    )

/*++

Routine Description:

    This routine finds the clusters of a link that has no Fcb.

--*/

{
    ULONG ClusterSize = 1ul << Vcb->AllocationSupport.LogOfBytesPerCluster;
    ULONG Vbo = 0;
    ULONG Next;
    FAT_ENUMERATION_CONTEXT Context = {0};

    PAGED_CODE();

    try {

        while ((Cluster >= 2) && (Cluster < Vcb->AllocationSupport.NumberOfClusters + 2)) {

            //
            //  A longer chain is not the one of a link.
            //

            if (Vbo >= LINK_MAXIMUM_SIZE + ClusterSize) { FatRaiseStatus( IrpContext, STATUS_FILE_CORRUPT_ERROR ); }

            FatAddMcbEntry( Vcb, Mcb, Vbo, FatGetLboFromIndex( Vcb, Cluster ), ClusterSize );
            Vbo += ClusterSize;

            FatLookupFatEntry( IrpContext, Vcb, Cluster, &Next, &Context );
            Cluster = Next;
        }

    } finally {

        FatUnpinBcb( IrpContext, Context.Bcb );
    }
}


static
VOID
WriteLinkFile (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb,
    IN PREPARSE_DATA_BUFFER Reparse,
    IN ULONG Length,
    IN OUT PLARGE_MCB Mcb
    )

/*++

Routine Description:

    This routine allocates clusters and writes the content of a link in them.
    When it returns, the content and the chain are on the disk, and nothing
    points to them.  If it raises, nothing is allocated.

--*/

{
    ULONG SectorMask = Vcb->Bpb.BytesPerSector - 1;
    ULONG FileSize = sizeof(FATX_LINK_HEADER) + Length;
    ULONG Bytes = (FileSize + SectorMask) & ~SectorMask;
    ULONG Allocated = FileSize;
    ULONG Offset;
    PUCHAR Buffer;
    FATX_LINK_HEADER *Header;
    NTSTATUS Status;

    PAGED_CODE();

    Buffer = FsRtlAllocatePoolWithTag( NonPagedPoolNx, Bytes, TAG_LINK );
    Header = (FATX_LINK_HEADER *)Buffer;

    try {

        RtlZeroMemory( Buffer, Bytes );
        RtlCopyMemory( Header->Signature, LinkSignature, sizeof(LinkSignature) );
        RtlCopyMemory( Buffer + sizeof(FATX_LINK_HEADER), Reparse, Length );
        ((PREPARSE_DATA_BUFFER)(Buffer + sizeof(FATX_LINK_HEADER)))->Reserved = 0;
        Header->Length = Length;
        Header->Checksum = LinkChecksum( Buffer + sizeof(FATX_LINK_HEADER), Length );

        FatAllocateDiskSpace( IrpContext, Vcb, 0, &Allocated, FALSE, Mcb );

        try {

            for (Offset = 0; Offset < Bytes; ) {

                LBO Lbo;
                ULONG ByteCount;

                if (!FatLookupMcbEntry( Vcb, Mcb, Offset, &Lbo, &ByteCount, NULL )) { FatRaiseStatus( IrpContext, STATUS_FILE_CORRUPT_ERROR ); }

                ByteCount = min( ByteCount, Bytes - Offset );

                Status = FatxReadWrite( Vcb, IRP_MJ_WRITE, Lbo, Buffer + Offset, ByteCount );
                if (!NT_SUCCESS( Status )) { FatNormalizeAndRaiseStatus( IrpContext, Status ); }

                Offset += ByteCount;
            }

            FatxWriteBarrier( IrpContext, Vcb );

        } finally {

            if (AbnormalTermination()) { FatDeallocateDiskSpace( IrpContext, Vcb, Mcb, FALSE ); }
        }

    } finally {

        ExFreePool( Buffer );
    }
}


static
PDIRENT
PinChild (
    IN PIRP_CONTEXT IrpContext,
    IN PDCB Dcb,
    OUT PBCB *Bcb,
    OUT PULONG ByteOffset
    )

/*++

Routine Description:

    This routine finds, in the cache, the dirent of the content of the link that
    a directory is.  It returns NULL if there is none.

--*/

{
    PDIRENT Dirent = NULL;
    NTSTATUS Status;

    PAGED_CODE();

    for (*ByteOffset = 0; *ByteOffset < LINK_SEARCH_SIZE; *ByteOffset += sizeof(DIRENT)) {

        FatUnpinBcb( IrpContext, *Bcb );
        FatReadDirectoryFile( IrpContext, Dcb, *ByteOffset, sizeof(DIRENT), TRUE, Bcb, (PVOID *)&Dirent, &Status );

        if ((Status == STATUS_END_OF_FILE) || FatxIsDirentEnd( Dirent )) { break; }

        if (!FatxIsDirentDeleted( Dirent ) && IsLinkName( Dirent )) { return Dirent; }
    }

    FatUnpinBcb( IrpContext, *Bcb );

    return NULL;
}


_Requires_lock_held_(_Global_critical_region_)
VOID
FatxLinkRemove (
    IN PIRP_CONTEXT IrpContext,
    IN PFCB Fcb
    )

/*++

Routine Description:

    This routine makes a link an ordinary empty file or directory again.  The
    caller has the volume and the Fcb exclusive.

--*/

{
    PVCB Vcb = Fcb->Vcb;
    PDIRENT Dirent;
    PDIRENT Child;
    PBCB Bcb = NULL;
    PBCB ChildBcb = NULL;
    ULONG ChildOffset;
    LARGE_MCB Mcb;
    BOOLEAN Linked = FALSE;

    PAGED_CODE();

    FsRtlInitializeLargeMcb( &Mcb, PagedPool );

    try {

        FatGetDirentFromFcbOrDcb( IrpContext, Fcb, FALSE, &Dirent, &Bcb );

        if (NodeType( Fcb ) == FAT_NTC_FCB) {

            LoadChain( IrpContext, Vcb, Fcb->FirstClusterOfFile, &Mcb );
            FatxJournalMcb( IrpContext, Vcb, &Mcb, 0 );

            FatSetDirtyBcb( IrpContext, Bcb, Vcb, TRUE );
            Linked = TRUE;

            FatxMetaLockDirent( IrpContext, Vcb, Bcb );
            FatxSetFirstCluster( Vcb, Dirent, 0 );
            FatxSetFileSize( Vcb, Dirent, 0 );
            FatxSetAttributes( Dirent, FatxGetAttributes( Dirent ) & ~FAT_DIRENT_ATTR_SYSTEM );
            FatxMetaUnlock( Vcb );

            Fcb->FirstClusterOfFile = 0;
            Fcb->Header.AllocationSize.QuadPart = 0;
            Fcb->LinkSize = 0;
            FatRemoveMcbEntry( Vcb, &Fcb->Mcb, 0, 0xFFFFFFFF );

        } else {

            Child = PinChild( IrpContext, Fcb, &ChildBcb, &ChildOffset );

            if (Child != NULL) {

                LoadChain( IrpContext, Vcb, FatxGetFirstCluster( Vcb, Child ), &Mcb );
                FatxJournalMcb( IrpContext, Vcb, &Mcb, 0 );
            }

            //
            //  First this is not a link any more, then its content goes.
            //

            FatSetDirtyBcb( IrpContext, Bcb, Vcb, TRUE );
            FatxSetAttributes( Dirent, FatxGetAttributes( Dirent ) & ~FAT_DIRENT_ATTR_SYSTEM );

            if (Child != NULL) {

                FatxWriteBarrier( IrpContext, Vcb );

                FatSetDirtyBcb( IrpContext, ChildBcb, Vcb, TRUE );
                Linked = TRUE;
                Child->NameLength = FAT_DIRENT_DELETED;

                RtlClearBits( &Fcb->Specific.Dcb.FreeDirentBitmap, ChildOffset / sizeof(DIRENT), 1 );
            }
        }

        Fcb->DirentFatFlags = FatxGetAttributes( Dirent );
        Fcb->LinkTag = 0;
        ClearFlag( Fcb->FcbState, FCB_STATE_LINK );

        FatUnpinBcb( IrpContext, ChildBcb );
        FatUnpinBcb( IrpContext, Bcb );

        if (Linked) {

            FatxWriteBarrier( IrpContext, Vcb );
            FatDeallocateDiskSpace( IrpContext, Vcb, &Mcb, FALSE );
            FatUnpinRepinnedBcbs( IrpContext );
            Linked = FALSE;
        }

    } finally {

        FatUnpinBcb( IrpContext, ChildBcb );
        FatUnpinBcb( IrpContext, Bcb );

        //
        //  The clusters are lost until the journal frees them.
        //

        if (Linked) { FatxJournalHold( Vcb ); }

        FsRtlUninitializeLargeMcb( &Mcb );
    }
}


static
VOID
SetLink (
    IN PIRP_CONTEXT IrpContext,
    IN PFCB Fcb,
    IN PREPARSE_DATA_BUFFER Reparse,
    IN ULONG Length
    )

/*++

Routine Description:

    This routine makes an empty file or directory a link, or changes the target
    of a link.  The caller has checked everything, and has the volume and the
    Fcb exclusive.

--*/

{
    PVCB Vcb = Fcb->Vcb;
    BOOLEAN IsFile = (NodeType( Fcb ) == FAT_NTC_FCB);
    BOOLEAN WasLink = BooleanFlagOn( Fcb->FcbState, FCB_STATE_LINK );
    PDIRENT Dirent;
    PDIRENT Child;
    PBCB Bcb = NULL;
    PBCB ChildBcb = NULL;
    ULONG ChildOffset;
    ULONG FirstCluster;
    LARGE_MCB Mcb;
    LARGE_MCB OldMcb;
    BOOLEAN Allocated = FALSE;
    BOOLEAN Linked = FALSE;
    BOOLEAN NewChild = FALSE;

    PAGED_CODE();

    FatxInitializeTwoLargeMcbs( &Mcb, &OldMcb );

    try {

        //
        //  An empty file can have clusters, that its creation has asked for.
        //

        if (IsFile && !WasLink) { FatTruncateFileAllocation( IrpContext, Fcb, 0 ); }

        WriteLinkFile( IrpContext, Vcb, Reparse, Length, &Mcb );
        Allocated = TRUE;
        FirstCluster = FirstClusterOfMcb( Vcb, &Mcb );

        FatGetDirentFromFcbOrDcb( IrpContext, Fcb, FALSE, &Dirent, &Bcb );

        if (IsFile) {

            if (WasLink) {

                LoadChain( IrpContext, Vcb, Fcb->FirstClusterOfFile, &OldMcb );
                FatxJournalMcb( IrpContext, Vcb, &OldMcb, 0 );
            }

            FatSetDirtyBcb( IrpContext, Bcb, Vcb, TRUE );
            Allocated = FALSE;
            Linked = TRUE;

            FatxMetaLockDirent( IrpContext, Vcb, Bcb );
            FatxSetFirstCluster( Vcb, Dirent, FirstCluster );
            FatxSetFileSize( Vcb, Dirent, sizeof(FATX_LINK_HEADER) + Length );
            FatxSetAttributes( Dirent, FatxGetAttributes( Dirent ) | FAT_DIRENT_ATTR_SYSTEM );
            FatxMetaUnlock( Vcb );

            FatRemoveMcbEntry( Vcb, &Fcb->Mcb, 0, 0xFFFFFFFF );
            Fcb->FirstClusterOfFile = FirstCluster;
            Fcb->Header.AllocationSize.QuadPart = FCB_LOOKUP_ALLOCATIONSIZE_HINT;
            Fcb->LinkSize = sizeof(FATX_LINK_HEADER) + Length;
            ClearFlag( Fcb->FcbState, FCB_STATE_TRUNCATE_ON_CLOSE );

        } else {

            Child = WasLink ? PinChild( IrpContext, Fcb, &ChildBcb, &ChildOffset ) : NULL;

            if (Child != NULL) {

                LoadChain( IrpContext, Vcb, FatxGetFirstCluster( Vcb, Child ), &OldMcb );
                FatxJournalMcb( IrpContext, Vcb, &OldMcb, 0 );
                FatxMustHaveMemory( IrpContext );

                FatSetDirtyBcb( IrpContext, ChildBcb, Vcb, TRUE );
                Allocated = FALSE;
                Linked = TRUE;

                FatxMetaLockDirent( IrpContext, Vcb, ChildBcb );
                FatxSetFirstCluster( Vcb, Child, FirstCluster );
                FatxSetFileSize( Vcb, Child, sizeof(FATX_LINK_HEADER) + Length );
                FatxMetaUnlock( Vcb );

            } else {

                UNICODE_STRING Name = RTL_CONSTANT_STRING( FATX_LINK_NAME_W );
                DIRENT NewDirent = {0};
                NTSTATUS Status;

                FatxMustHaveMemory( IrpContext );
                ChildOffset = FatCreateNewDirent( IrpContext, Fcb, 1, FALSE );
                NewChild = TRUE;

                if (ChildOffset >= min( LINK_SEARCH_SIZE, 1ul << Vcb->AllocationSupport.LogOfBytesPerCluster )) { FatRaiseStatus( IrpContext, STATUS_DIRECTORY_NOT_EMPTY ); }

                FatPrepareWriteDirectoryFile( IrpContext, Fcb, ChildOffset, sizeof(DIRENT), &ChildBcb, &Child, FALSE, TRUE, &Status );

                FatConstructDirent( IrpContext, Vcb, &NewDirent, &Name, FILE_ATTRIBUTE_ARCHIVE, TRUE, NULL );
                FatxSetFirstCluster( Vcb, &NewDirent, FirstCluster );
                FatxSetFileSize( Vcb, &NewDirent, sizeof(FATX_LINK_HEADER) + Length );

                FatSetDirtyBcb( IrpContext, ChildBcb, Vcb, TRUE );
                Allocated = FALSE;
                Linked = TRUE;
                NewChild = FALSE;

                FatxMetaLockDirent( IrpContext, Vcb, ChildBcb );
                *Child = NewDirent;
                FatxMetaUnlock( Vcb );
            }

            //
            //  The content of a link is read from the disk, so it must be there
            //  before this is a link.
            //

            FatUnpinBcb( IrpContext, ChildBcb );
            FatxWriteBarrier( IrpContext, Vcb );

            if (!WasLink) {

                FatSetDirtyBcb( IrpContext, Bcb, Vcb, TRUE );
                FatxSetAttributes( Dirent, FatxGetAttributes( Dirent ) | FAT_DIRENT_ATTR_SYSTEM );
            }
        }

        Fcb->DirentFatFlags = FatxGetAttributes( Dirent );
        Fcb->LinkTag = Reparse->ReparseTag;
        SetFlag( Fcb->FcbState, FCB_STATE_LINK );

        FatUnpinBcb( IrpContext, Bcb );
        FatxWriteBarrier( IrpContext, Vcb );

        if (WasLink) {

            FatDeallocateDiskSpace( IrpContext, Vcb, &OldMcb, FALSE );
            FatUnpinRepinnedBcbs( IrpContext );
        }

        Linked = FALSE;

    } finally {

        FatUnpinBcb( IrpContext, ChildBcb );
        FatUnpinBcb( IrpContext, Bcb );

        if (Linked) { FatxJournalHold( Vcb ); }

        if (NewChild) { RtlClearBits( &Fcb->Specific.Dcb.FreeDirentBitmap, ChildOffset / sizeof(DIRENT), 1 ); FatxDirentNotUsed( Fcb ); }

        try {

            if (Allocated) { FatDeallocateDiskSpace( IrpContext, Vcb, &Mcb, FALSE ); }

        } finally {

            FsRtlUninitializeLargeMcb( &Mcb );
            FsRtlUninitializeLargeMcb( &OldMcb );
        }
    }
}


_Requires_lock_held_(_Global_critical_region_)
NTSTATUS
FatxReparsePoint (
    IN PIRP_CONTEXT IrpContext,
    IN PIRP Irp
    )

/*++

Routine Description:

    This routine implements FSCTL_GET_REPARSE_POINT, FSCTL_SET_REPARSE_POINT and
    FSCTL_DELETE_REPARSE_POINT.

--*/

{
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation( Irp );
    ULONG Code = IrpSp->Parameters.FileSystemControl.FsControlCode;
    ULONG InputLength = IrpSp->Parameters.FileSystemControl.InputBufferLength;
    ULONG OutputLength = IrpSp->Parameters.FileSystemControl.OutputBufferLength;
    PREPARSE_DATA_BUFFER Buffer = Irp->AssociatedIrp.SystemBuffer;
    PREPARSE_DATA_BUFFER Reparse = NULL;
    ULONG Length;
    TYPE_OF_OPEN TypeOfOpen;
    PVCB Vcb;
    PFCB Fcb;
    PCCB Ccb;
    NTSTATUS Status = STATUS_SUCCESS;
    BOOLEAN VcbAcquired = FALSE;
    BOOLEAN FcbAcquired = FALSE;

    PAGED_CODE();

    //
    //  The privileges are those of the thread, so this is done here.
    //

    SetFlag( IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT );

    TypeOfOpen = FatDecodeFileObject( IrpSp->FileObject, &Vcb, &Fcb, &Ccb );
    Irp->IoStatus.Information = 0;

    if (((TypeOfOpen != UserFileOpen) && (TypeOfOpen != UserDirectoryOpen)) || (NodeType( Fcb ) == FAT_NTC_ROOT_DCB)) {

        Status = (Code == FSCTL_GET_REPARSE_POINT) ? STATUS_NOT_A_REPARSE_POINT : STATUS_INVALID_PARAMETER;

    } else if (Code == FSCTL_SET_REPARSE_POINT) {

        if ((Buffer == NULL) || !NT_SUCCESS( FsRtlValidateReparsePointBuffer( InputLength, Buffer ))) {

            Status = STATUS_IO_REPARSE_DATA_INVALID;

        } else if ((Buffer->ReparseTag == IO_REPARSE_TAG_SYMLINK) && !MayCreateSymbolicLink( Irp )) {

            Status = STATUS_PRIVILEGE_NOT_HELD;

        } else if ((Buffer->ReparseTag == IO_REPARSE_TAG_MOUNT_POINT) && (TypeOfOpen != UserDirectoryOpen)) {

            Status = STATUS_NOT_A_DIRECTORY;
        }

    } else if (Code == FSCTL_DELETE_REPARSE_POINT) {

        if ((Buffer == NULL) || (InputLength < REPARSE_DATA_BUFFER_HEADER_SIZE) || (Buffer->ReparseDataLength != 0)) {

            Status = STATUS_IO_REPARSE_DATA_INVALID;
        }

    } else if ((Buffer == NULL) || (OutputLength < REPARSE_DATA_BUFFER_HEADER_SIZE)) {

        Status = STATUS_BUFFER_TOO_SMALL;
    }

    if (NT_SUCCESS( Status ) && (Code != FSCTL_GET_REPARSE_POINT)) {

        FatxWake( IrpContext, Vcb );

        if (FATX_READ_ONLY || FlagOn( Vcb->VcbState, VCB_STATE_FLAG_WRITE_PROTECTED )) {

            Status = STATUS_MEDIA_WRITE_PROTECTED;

        } else if (!FlagOn( Ccb->Flags, CCB_FLAG_MAY_CHANGE )) {

            Status = STATUS_ACCESS_DENIED;
        }
    }

    if (!NT_SUCCESS( Status )) {

        FatCompleteRequest( IrpContext, Irp, Status );
        return Status;
    }

    //
    //  The parents of this Fcb don't go away, we have the volume.
    //

    SetFlag( IrpContext->Flags, IRP_CONTEXT_FLAG_PARENT_BY_CHILD );

    try {

        (VOID)FatAcquireExclusiveVcb( IrpContext, Vcb );
        VcbAcquired = TRUE;

        (VOID)FatAcquireExclusiveFcb( IrpContext, Fcb );
        FcbAcquired = TRUE;

        FatVerifyFcb( IrpContext, Fcb );

        if (Code == FSCTL_GET_REPARSE_POINT) {

            if (!FlagOn( Fcb->FcbState, FCB_STATE_LINK )) { try_return( Status = STATUS_NOT_A_REPARSE_POINT ); }

            Status = FatxLinkRead( IrpContext, Vcb, TypeOfOpen == UserDirectoryOpen, Fcb->FirstClusterOfFile, Fcb->LinkSize, &Reparse, &Length );

            if (NT_SUCCESS( Status )) {

                RtlCopyMemory( Buffer, Reparse, min( Length, OutputLength ));
                Irp->IoStatus.Information = min( Length, OutputLength );
                if (Length > OutputLength) { Status = STATUS_BUFFER_OVERFLOW; }
                ExFreePool( Reparse );
            }

            try_return( NOTHING );
        }

        if (FlagOn( Fcb->FcbState, FCB_STATE_DELETE_ON_CLOSE )) { try_return( Status = STATUS_DELETE_PENDING ); }

        if (FlagOn( Fcb->FcbState, FCB_STATE_LINK ) ? (Fcb->LinkTag != Buffer->ReparseTag) : (Code == FSCTL_DELETE_REPARSE_POINT)) {

            try_return( Status = FlagOn( Fcb->FcbState, FCB_STATE_LINK ) ? STATUS_IO_REPARSE_TAG_MISMATCH : STATUS_NOT_A_REPARSE_POINT );
        }

        if (Code == FSCTL_DELETE_REPARSE_POINT) {

            FatxLinkRemove( IrpContext, Fcb );

        } else {

            if (!FlagOn( Fcb->FcbState, FCB_STATE_LINK )) {

                //
                //  A link has no data here, so there must be none.
                //

                if ((TypeOfOpen == UserDirectoryOpen) && !FatIsDirectoryEmpty( IrpContext, Fcb )) { try_return( Status = STATUS_DIRECTORY_NOT_EMPTY ); }

                if ((TypeOfOpen == UserFileOpen) &&
                    ((Fcb->Header.FileSize.LowPart != 0) ||
                     FlagOn( Fcb->FcbState, FCB_STATE_PAGING_FILE ))) {

                    try_return( Status = STATUS_NOT_SUPPORTED );
                }
            }

            SetLink( IrpContext, Fcb, Buffer, InputLength );
        }

        if (TypeOfOpen == UserFileOpen) { Fcb->Header.IsFastIoPossible = FatIsFastIoPossible( Fcb ); }

        FatNotifyReportChange( IrpContext, Vcb, Fcb, FILE_NOTIFY_CHANGE_ATTRIBUTES | FILE_NOTIFY_CHANGE_LAST_WRITE, FILE_ACTION_MODIFIED );

    try_exit: NOTHING;
    } finally {

        ClearFlag( IrpContext->Flags, IRP_CONTEXT_FLAG_PARENT_BY_CHILD );

        if (FcbAcquired) { FatReleaseFcb( IrpContext, Fcb ); }
        if (VcbAcquired) { FatReleaseVcb( IrpContext, Vcb ); }
    }

    FatCompleteRequest( IrpContext, Irp, Status );
    return Status;
}
