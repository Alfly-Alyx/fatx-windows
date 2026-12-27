#include <windows.h>
#include <winioctl.h>
#include <winternl.h>
#include <string.h>
#include "volread.h"

DWORD VolumeOpenRead(PCWSTR Name, PVOLUME Volume)
{
    UNICODE_STRING Path; OBJECT_ATTRIBUTES Oa; IO_STATUS_BLOCK Iosb; NTSTATUS Status; GET_LENGTH_INFORMATION Length; DISK_GEOMETRY Geometry; DWORD Got, rc;
    memset(Volume, 0, sizeof *Volume); Volume->Name = Name;
    RtlInitUnicodeString(&Path, Name); InitializeObjectAttributes(&Oa, &Path, OBJ_CASE_INSENSITIVE, NULL, NULL);
    /* FILE_OPEN, FILE_NO_INTERMEDIATE_BUFFERING | FILE_SYNCHRONOUS_IO_NONALERT */
    Status = NtCreateFile(&Volume->Handle, GENERIC_READ | SYNCHRONIZE, &Oa, &Iosb, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE, 1, 0x28, NULL, 0);
    if (!NT_SUCCESS(Status)) return RtlNtStatusToDosError(Status);
    if (!DeviceIoControl(Volume->Handle, IOCTL_DISK_GET_DRIVE_GEOMETRY, NULL, 0, &Geometry, sizeof Geometry, &Got, NULL) ||
        !DeviceIoControl(Volume->Handle, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &Length, sizeof Length, &Got, NULL)) { rc = GetLastError(); CloseHandle(Volume->Handle); return rc; }
    Volume->Size = (ULONGLONG)Length.Length.QuadPart; Volume->SectorSize = Geometry.BytesPerSector;
    return ERROR_SUCCESS;
}
void VolumeCloseRead(PVOLUME Volume) { CloseHandle(Volume->Handle); }
