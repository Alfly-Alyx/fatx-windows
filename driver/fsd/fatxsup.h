/*++

Copyright (c) 2026 FATX for Windows contributors
SPDX-License-Identifier: MIT

This file is not part of the fastfat sample: see LICENSE at the root.

Module Name:

    FatxSup.h

Abstract:

    FATX (Xbox) and XTAF (Xbox 360) specific definitions.

    The rest of the file system keeps the FAT32 view of a volume:

      - The FATX header is translated into a FAT32 style BPB when the volume is
        mounted: 4096 reserved bytes, one table, no fixed root directory.

      - In memory, the first cluster of the file area has number 2, as on FAT.
        On the disk, FATX gives it number 1.  The translation is made only in
        FatxGetTableEntry, FatxPutTableEntry, FatxGetFirstCluster and
        FatxSetFirstCluster.

      - A table entry is 2 or 4 bytes on the disk and always 32 bits in memory.

      - Multi-byte fields are little endian on the Xbox and big endian on the
        Xbox 360.  They are only read and written with the routines below.

--*/

#ifndef _FATXSUP_
#define _FATXSUP_

#ifndef INLINE
#define INLINE __inline
#endif

//
//  Set to 1 to build a driver that never writes to a volume.  Every volume is
//  then mounted as write protected, and the lowest level refuses any write.
//

#ifndef FATX_READ_ONLY
#define FATX_READ_ONLY          1
#endif

#define FATX_HEADER_SIZE        (0x1000)
#define FATX_SIGNATURE          (0x58544146)    // "FATX"
#define XTAF_SIGNATURE          (0x46415458)    // "XTAF"

//
//  Largest directory, in dirents.
//

#define FATX_MAX_DIRENTS        (4096)

typedef struct _FATX_HEADER {

    ULONG32 Signature;              // offset = 0
    ULONG32 SerialNumber;           // offset = 4
    ULONG32 SectorsPerCluster;      // offset = 8
    ULONG32 RootDirFirstCluster;    // offset = 12

} FATX_HEADER, *PFATX_HEADER;

//
//  State of a directory entry, from its first byte.
//

#define FatxIsDirentEnd(D)      (((D)->NameLength == 0x00) || ((D)->NameLength == 0xff))
#define FatxIsDirentDeleted(D)  ((D)->NameLength == FAT_DIRENT_DELETED)
#define FatxIsDirentValid(D)    (((D)->NameLength != 0) && ((D)->NameLength <= FATX_NAME_LENGTH))

INLINE
ULONG
FatxSwap (
    IN PVCB Vcb,
    IN ULONG Value
    )
{
    return Vcb->Fatx.BigEndian ? RtlUlongByteSwap( Value ) : Value;
}

//
//  Offset in the volume of the table entry for an in memory cluster number.
//

#define FatxTableEntryOffset(VCB,INDEX) \
    (FATX_HEADER_SIZE + ((INDEX) - 1) * (VCB)->Fatx.EntrySize)

//
//  Read a table entry and give it the FAT32 meaning.  The reserved values of
//  a 2 byte table are the low half of those of a 4 byte table.
//

INLINE
FAT_ENTRY
FatxGetTableEntry (
    IN PVCB Vcb,
    IN PVOID Entry
    )
{
    ULONG Value;

    if (Vcb->Fatx.EntrySize == sizeof(USHORT)) {

        USHORT Short = *(PUSHORT)Entry;

        Value = Vcb->Fatx.BigEndian ? RtlUshortByteSwap( Short ) : Short;

        if (Value >= 0xfff0) { Value |= 0xffff0000; }

    } else {

        Value = FatxSwap( Vcb, *(PULONG)Entry );
    }

    if (Value == 0) { return FAT_CLUSTER_AVAILABLE; }

    if (Value >= 0xfffffff8) { return FAT_CLUSTER_LAST; }

    if (Value == 0xfffffff7) { return FAT_CLUSTER_BAD; }

    if (Value > Vcb->AllocationSupport.NumberOfClusters) { return FAT_CLUSTER_RESERVED; }

    return Value + 1;
}

INLINE
VOID
FatxPutTableEntry (
    IN PVCB Vcb,
    IN PVOID Entry,
    IN FAT_ENTRY FatEntry
    )
{
    ULONG Value;

    if (FatEntry == FAT_CLUSTER_AVAILABLE) {

        Value = 0;

    } else if (FatEntry >= FAT_CLUSTER_RESERVED) {

        Value = 0xf0000000 | FatEntry;

    } else {

        Value = FatEntry - 1;
    }

    if (Vcb->Fatx.EntrySize == sizeof(USHORT)) {

        USHORT Short = (USHORT)Value;

        *(PUSHORT)Entry = Vcb->Fatx.BigEndian ? RtlUshortByteSwap( Short ) : Short;

    } else {

        *(PULONG)Entry = FatxSwap( Vcb, Value );
    }
}

//
//  Time stamps.  The first year depends on the console.
//

#define FatxFirstYear(VCB)      ((VCB)->Fatx.BigEndian ? 1980 : 2000)

#define FatxPackTime(Y,MO,D,H,MI,S)                     \
    (((ULONG)(Y) << 25) | ((ULONG)(MO) << 21) |         \
     ((ULONG)(D) << 16) | ((ULONG)(H) << 11) |          \
     ((ULONG)(MI) << 5) | ((ULONG)(S) / 2))

#define FATX_FIRST_TIME         FatxPackTime( 0, 1, 1, 0, 0, 0 )

//
//  Dirent fields.  The attribute bits that FATX does not define are hidden.
//

#define FATX_ATTRIBUTE_MASK     (FAT_DIRENT_ATTR_READ_ONLY | \
                                 FAT_DIRENT_ATTR_HIDDEN |    \
                                 FAT_DIRENT_ATTR_SYSTEM |    \
                                 FAT_DIRENT_ATTR_DIRECTORY | \
                                 FAT_DIRENT_ATTR_ARCHIVE)

#define FatxGetAttributes(D)          ((UCHAR)((D)->RawAttributes & FATX_ATTRIBUTE_MASK))
#define FatxSetAttributes(D,V)        ((D)->RawAttributes = (UCHAR)(V))

#define FatxGetFileSize(VCB,D)        FatxSwap( (VCB), (D)->RawFileSize )
#define FatxSetFileSize(VCB,D,V)      ((D)->RawFileSize = FatxSwap( (VCB), (V) ))
#define FatxGetCreationTime(VCB,D)    FatxSwap( (VCB), (D)->RawCreationTime )
#define FatxSetCreationTime(VCB,D,V)  ((D)->RawCreationTime = FatxSwap( (VCB), (V) ))
#define FatxGetLastWriteTime(VCB,D)   FatxSwap( (VCB), (D)->RawLastWriteTime )
#define FatxSetLastWriteTime(VCB,D,V) ((D)->RawLastWriteTime = FatxSwap( (VCB), (V) ))
#define FatxGetLastAccessTime(VCB,D)  FatxSwap( (VCB), (D)->RawLastAccessTime )
#define FatxSetLastAccessTime(VCB,D,V) ((D)->RawLastAccessTime = FatxSwap( (VCB), (V) ))

INLINE
ULONG
FatxGetFirstCluster (
    IN PVCB Vcb,
    IN PDIRENT Dirent
    )
{
    ULONG Value = FatxSwap( Vcb, Dirent->RawFirstCluster );

    //
    //  Zero means no allocation.  An empty file may also have an end of chain
    //  value here.  Any other value out of range is given a cluster number that
    //  FatVerifyIndexIsValid rejects.
    //

    if ((Value == 0) || (Value >= 0xfffffff8)) { return 0; }

    if (Value > Vcb->AllocationSupport.NumberOfClusters) { return 0x0fffffff; }

    return Value + 1;
}

#define FatxSetFirstCluster(VCB,D,C) \
    ((D)->RawFirstCluster = FatxSwap( (VCB), (C) ? (C) - 1 : 0 ))

//
//  Routines implemented in FatxSup.c
//

BOOLEAN
FatxInterpretHeader (
    IN PFATX_HEADER Header,
    IN ULONGLONG VolumeSize,
    IN ULONG BytesPerSector,
    IN fatx_geom *Layout OPTIONAL,
    OUT PBIOS_PARAMETER_BLOCK Bpb,
    OUT PFATX_VOLUME Fatx,
    OUT PULONG NumberOfClusters
    );

BOOLEAN
FatxCheckSize (
    IN PVCB Vcb,
    IN ULONGLONG VolumeSize,
    IN ULONG BytesPerSector
    );

//
//  At the start of a volume whose size is being changed: core/fatx_resize.h.
//  The event is described in driver/fmt/messages.mc.
//

#define FATX_RESIZE_MARK                "RESIZEFX"
#define FATX_EVENT_RESIZE               ((NTSTATUS)0x60040064L)
#define FATX_EVENT_SIZE                 ((NTSTATUS)0x60040065L)

VOID
FatxNotifyResize (
    IN PVCB Vcb,
    IN NTSTATUS Event
    );

//
//  FatxSize.c: Disk Management and diskpart change the size of a volume.
//  FATX_GROW_BITLOCKER: also extend with BitLocker.  Off until it is proven.
//

BOOLEAN
FatxCallerIs (
    IN PIRP Irp,
    IN PCUNICODE_STRING Program
    );

BOOLEAN
FatxCallerIsWindows (
    IN PIRP Irp
    );

BOOLEAN
FatxMayResize (
    IN PIRP Irp,
    IN PCCB Ccb OPTIONAL
    );

BOOLEAN
FatxCanResize (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb
    );

BOOLEAN
FatxShowsNtfs (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb
    );

VOID
FatxCapVolume (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb,
    IN ULONG Cap
    );

VOID
FatxCapForget (
    IN PVCB Vcb
    );

VOID
FatxUncapVolume (
    IN PIRP_CONTEXT IrpContext,
    IN PVCB Vcb
    );

ULONG
FatxCapHeld (
    IN PVCB Vcb,
    IN ULONG ClusterIndex,
    IN ULONG ClusterCount
    );

VOID
FatxPackedClusters (
    IN PVCB Vcb,
    OUT PULONG Total,
    OUT PULONG Used
    );

NTSTATUS
FatxNtfsVolumeData (
    IN PIRP_CONTEXT IrpContext,
    IN PIRP Irp
    );

NTSTATUS
FatxGetCompression (
    IN PIRP_CONTEXT IrpContext,
    IN PIRP Irp
    );

NTSTATUS
FatxExtendVolume (
    IN PIRP_CONTEXT IrpContext,
    IN PIRP Irp
    );

NTSTATUS
FatxShrinkVolume (
    IN PIRP_CONTEXT IrpContext,
    IN PIRP Irp
    );

NTSTATUS
FatxQueryVolumeSize (
    IN PIRP_CONTEXT IrpContext,
    IN PDEVICE_OBJECT TargetDeviceObject,
    OUT PULONGLONG VolumeSize
    );

VOID
FatxDirentNameToUnicode (
    IN PDIRENT Dirent,
    IN OUT PUNICODE_STRING Name
    );

BOOLEAN
FatxIsFveName (
    IN PUNICODE_STRING Name
    );

BOOLEAN
FatxIsSystemDirectory (
    IN PUNICODE_STRING Name
    );

ULONG
FatxStoreName (
    IN PUNICODE_STRING Name,
    OUT PUCHAR Bytes
    );

BOOLEAN
FatxUnmask (
    IN PVCB Vcb
    );

BOOLEAN
FatxHeaderIsBack (
    IN PVCB Vcb
    );

VOID
FatxSettleFveFile (
    IN PIRP_CONTEXT IrpContext,
    IN PFCB Fcb
    );

BOOLEAN
FatxIsUserRequest (
    IN PIRP Irp
    );

VOID
FatxVerifyNewName (
    IN PIRP_CONTEXT IrpContext,
    IN PUNICODE_STRING Name
    );

VOID
FatxNameToKeys (
    IN PIRP_CONTEXT IrpContext,
    IN PUNICODE_STRING Name,
    IN OUT PUNICODE_STRING UpcasedName,
    IN OUT POEM_STRING OemName
    );

#endif // _FATXSUP_
