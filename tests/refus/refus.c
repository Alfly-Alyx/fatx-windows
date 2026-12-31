/* Disque qui refuse des ecritures, pour les essais seulement : filtre pose sur les disques branches apres son installation.
   Il laisse tout passer jusqu'a IOCTL_REFUS, envoye au disque (\\.\PhysicalDriveN) avec un ULONG :
   0 : rien, 1 : refuse toute ecriture dont un secteur commence par « REFUSER! », 2 : refuse tout,
   3 : tout le disque est en lecture seule.
   Il rend le nombre d'ecritures refusees depuis l'appel precedent. Rien de ceci n'est installe chez un utilisateur. */
#include <ntddk.h>
#include <ntdddisk.h>
#define IOCTL_REFUS CTL_CODE(0x8001, 0x800, METHOD_BUFFERED, FILE_ANY_ACCESS)
typedef struct { PDEVICE_OBJECT Lower; volatile LONG Mode, Refused; } EXT;
DRIVER_INITIALIZE DriverEntry;

static BOOLEAN Marked(PIRP Irp, ULONG Length)
{
    PUCHAR p; ULONG o;
    if (!Irp->MdlAddress || !(p = MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority | MdlMappingNoExecute))) return FALSE;
    for (o = 0; o + 8 <= Length; o += 512) if (RtlEqualMemory(p + o, "REFUSER!", 8)) return TRUE;
    return FALSE;
}
static NTSTATUS Finish(PIRP Irp, NTSTATUS Status, ULONG_PTR Information)
{ Irp->IoStatus.Status = Status; Irp->IoStatus.Information = Information; IoCompleteRequest(Irp, IO_NO_INCREMENT); return Status; }

static NTSTATUS Dispatch(PDEVICE_OBJECT Device, PIRP Irp)
{
    EXT *x = Device->DeviceExtension; PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(Irp); NTSTATUS Status; PDEVICE_OBJECT Lower = x->Lower;
    if (s->MajorFunction == IRP_MJ_WRITE && (x->Mode == 2 || (x->Mode == 1 && Marked(Irp, s->Parameters.Write.Length)))) {
        InterlockedIncrement(&x->Refused); return Finish(Irp, STATUS_IO_DEVICE_ERROR, 0);
    }
    if (x->Mode == 3 && (s->MajorFunction == IRP_MJ_WRITE || (s->MajorFunction == IRP_MJ_DEVICE_CONTROL && s->Parameters.DeviceIoControl.IoControlCode == IOCTL_DISK_IS_WRITABLE))) {
        if (s->MajorFunction == IRP_MJ_WRITE) InterlockedIncrement(&x->Refused);
        return Finish(Irp, STATUS_MEDIA_WRITE_PROTECTED, 0);
    }
    if (s->MajorFunction == IRP_MJ_DEVICE_CONTROL && s->Parameters.DeviceIoControl.IoControlCode == IOCTL_REFUS) {
        if (s->Parameters.DeviceIoControl.InputBufferLength < 4 || s->Parameters.DeviceIoControl.OutputBufferLength < 4) return Finish(Irp, STATUS_BUFFER_TOO_SMALL, 0);
        x->Mode = *(LONG *)Irp->AssociatedIrp.SystemBuffer; *(LONG *)Irp->AssociatedIrp.SystemBuffer = InterlockedExchange(&x->Refused, 0); return Finish(Irp, STATUS_SUCCESS, 4);
    }
    IoSkipCurrentIrpStackLocation(Irp);
    if (s->MajorFunction == IRP_MJ_PNP && s->MinorFunction == IRP_MN_REMOVE_DEVICE) { Status = IoCallDriver(Lower, Irp); IoDetachDevice(Lower); IoDeleteDevice(Device); return Status; }
    return IoCallDriver(Lower, Irp);
}
static NTSTATUS AddDevice(PDRIVER_OBJECT Driver, PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT Device; EXT *x; NTSTATUS Status = IoCreateDevice(Driver, sizeof(EXT), NULL, FILE_DEVICE_DISK, FILE_DEVICE_SECURE_OPEN, FALSE, &Device);
    if (!NT_SUCCESS(Status)) return Status;
    x = Device->DeviceExtension; x->Mode = x->Refused = 0; x->Lower = IoAttachDeviceToDeviceStack(Device, Pdo);
    if (!x->Lower) { IoDeleteDevice(Device); return STATUS_NO_SUCH_DEVICE; }
    Device->DeviceType = x->Lower->DeviceType; Device->Characteristics |= x->Lower->Characteristics;
    Device->Flags |= x->Lower->Flags & (DO_DIRECT_IO | DO_BUFFERED_IO | DO_POWER_PAGABLE | DO_POWER_INRUSH); Device->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}
static VOID Unload(PDRIVER_OBJECT Driver) { UNREFERENCED_PARAMETER(Driver); }
NTSTATUS DriverEntry(PDRIVER_OBJECT Driver, PUNICODE_STRING Path)
{
    int k; UNREFERENCED_PARAMETER(Path);
    for (k = 0; k <= IRP_MJ_MAXIMUM_FUNCTION; k++) Driver->MajorFunction[k] = Dispatch;
    Driver->DriverExtension->AddDevice = AddDevice; Driver->DriverUnload = Unload; return STATUS_SUCCESS;
}
