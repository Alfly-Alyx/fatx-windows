/* Disque qui refuse des ecritures, pour les essais seulement : filtre pose sur les disques branches apres son installation.
   Il laisse tout passer jusqu'a IOCTL_REFUS, envoye au disque (\\.\PhysicalDriveN) avec un ULONG :
   0 : rien, 1 : refuse toute ecriture dont un secteur commence par « REFUSER! », 2 : refuse tout,
   3 : tout le disque est en lecture seule.
   Il rend le nombre d'ecritures refusees depuis l'appel precedent.
   IOCTL_ECHANGE imite un lecteur de cartes, avec le nom du volume (\Device\HarddiskVolumeN) : le disque montre aussitot une autre partie de
   lui-meme (Shift, ajoute a chaque place lue ou ecrite). Comme d'un vrai lecteur, c'est la premiere demande qui l'apprend : elle recoit
   STATUS_VERIFY_REQUIRED et le volume monte est marque a verifier. Jusqu'a la fin de la verification, toute demande qui n'en fait pas partie
   recoit cette erreur aussi. Rien de ceci n'est installe chez un utilisateur. */
#include <ntddk.h>
#include <ntdddisk.h>
#include <ntddstor.h>
#define IOCTL_REFUS CTL_CODE(0x8001, 0x800, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_ECHANGE CTL_CODE(0x8001, 0x801, METHOD_BUFFERED, FILE_ANY_ACCESS)
/* Flags : 1 a verifier, 2 le volume est sur un support retirable, 4 il ne l'est plus, 8 aucun support jusqu'a l'appel suivant */
typedef struct { LONGLONG Shift; ULONG Flags, NameLength; WCHAR Name[1]; } ECHANGE;
typedef struct { PDEVICE_OBJECT Lower; volatile LONG Mode, Refused; PDEVICE_OBJECT Volume; LONGLONG Shift; LONG Changes, Returned, Absent, New; KSPIN_LOCK Lock; } EXT;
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

static NTSTATUS Exchange(EXT *x, ECHANGE *e, ULONG Length)
{
    UNICODE_STRING n; PFILE_OBJECT f; PDEVICE_OBJECT d, v; NTSTATUS Status; KIRQL q;
    if (Length < sizeof(ECHANGE) || e->NameLength > Length - FIELD_OFFSET(ECHANGE, Name) || (e->NameLength & 1)) return STATUS_INVALID_PARAMETER;
    n.Buffer = e->Name; n.Length = n.MaximumLength = (USHORT)e->NameLength; if (!NT_SUCCESS(Status = IoGetDeviceObjectPointer(&n, FILE_READ_ATTRIBUTES, &f, &d))) return Status;
    v = f->DeviceObject; if (!v->Vpb) { ObDereferenceObject(f); return STATUS_INVALID_DEVICE_REQUEST; }
    ObReferenceObject(v); ObDereferenceObject(f); for (d = v; d; d = d->AttachedDevice) { if (e->Flags & 2) d->Characteristics |= FILE_REMOVABLE_MEDIA; if (e->Flags & 4) d->Characteristics &= ~FILE_REMOVABLE_MEDIA; }
    KeAcquireSpinLock(&x->Lock, &q); d = x->Volume; x->Volume = v; if (e->Flags & 1) { x->New = 1; x->Changes++; } x->Shift = e->Shift; x->Absent = e->Flags & 8; KeReleaseSpinLock(&x->Lock, q);
    if (d) ObDereferenceObject(d); return STATUS_SUCCESS;
}
/* sous le verrou : 1 a verifier, 2 aucun support */
static LONG Medium(EXT *x, UCHAR Flags, LONGLONG *Shift)
{
    KIRQL q; LONG r; KeAcquireSpinLock(&x->Lock, &q);
    if ((x->New || x->Absent) && x->Volume->Vpb && (x->Volume->Vpb->Flags & VPB_MOUNTED)) x->Volume->Flags |= DO_VERIFY_VOLUME;
    r = x->Absent ? 2 : (x->New || (x->Volume->Flags & DO_VERIFY_VOLUME)) && !(Flags & SL_OVERRIDE_VERIFY_VOLUME); if (!x->Absent) x->New = 0; *Shift = x->Shift;
    KeReleaseSpinLock(&x->Lock, q); return r;
}
static NTSTATUS Dispatch(PDEVICE_OBJECT Device, PIRP Irp)
{
    EXT *x = Device->DeviceExtension; PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(Irp); NTSTATUS Status; PDEVICE_OBJECT Lower = x->Lower;
    if (x->Volume && s->MajorFunction == IRP_MJ_DEVICE_CONTROL) {
        ULONG c = s->Parameters.DeviceIoControl.IoControlCode; LONG v; LONGLONG h;
        if (c == IOCTL_STORAGE_MANAGE_DATA_SET_ATTRIBUTES) return Finish(Irp, STATUS_NOT_SUPPORTED, 0);      /* ses places ne sont pas decalees */
        if (c == IOCTL_STORAGE_CHECK_VERIFY || c == IOCTL_STORAGE_CHECK_VERIFY2 || c == IOCTL_DISK_CHECK_VERIFY) {
            v = Medium(x, s->Flags, &h); if (v == 2) { IoSetHardErrorOrVerifyDevice(Irp, x->Volume); return Finish(Irp, STATUS_NO_MEDIA_IN_DEVICE, 0); }
            if (v) { InterlockedIncrement(&x->Returned); IoSetHardErrorOrVerifyDevice(Irp, x->Volume); return Finish(Irp, STATUS_VERIFY_REQUIRED, 0); }
            if (s->Parameters.DeviceIoControl.OutputBufferLength >= 4) { *(LONG *)Irp->AssociatedIrp.SystemBuffer = x->Changes; return Finish(Irp, STATUS_SUCCESS, 4); } return Finish(Irp, STATUS_SUCCESS, 0);
        }
    }
    if (x->Volume && (s->MajorFunction == IRP_MJ_READ || s->MajorFunction == IRP_MJ_WRITE)) {
        LONGLONG h; LONG v = Medium(x, s->Flags, &h);
        if (v == 2) { IoSetHardErrorOrVerifyDevice(Irp, x->Volume); return Finish(Irp, STATUS_NO_MEDIA_IN_DEVICE, 0); }
        if (v) { InterlockedIncrement(&x->Returned); IoSetHardErrorOrVerifyDevice(Irp, x->Volume); return Finish(Irp, STATUS_VERIFY_REQUIRED, 0); }
        IoCopyCurrentIrpStackLocationToNext(Irp); IoGetNextIrpStackLocation(Irp)->Parameters.Write.ByteOffset.QuadPart += h; return IoCallDriver(Lower, Irp);      /* meme place pour une lecture */
    }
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
    if (s->MajorFunction == IRP_MJ_DEVICE_CONTROL && s->Parameters.DeviceIoControl.IoControlCode == IOCTL_ECHANGE) {
        if (s->Parameters.DeviceIoControl.OutputBufferLength < 4) return Finish(Irp, STATUS_BUFFER_TOO_SMALL, 0);
        Status = Exchange(x, Irp->AssociatedIrp.SystemBuffer, s->Parameters.DeviceIoControl.InputBufferLength); *(LONG *)Irp->AssociatedIrp.SystemBuffer = InterlockedExchange(&x->Returned, 0); return Finish(Irp, Status, NT_SUCCESS(Status) ? 4 : 0);
    }
    IoSkipCurrentIrpStackLocation(Irp);
    if (s->MajorFunction == IRP_MJ_PNP && s->MinorFunction == IRP_MN_REMOVE_DEVICE) { Status = IoCallDriver(Lower, Irp); IoDetachDevice(Lower); if (x->Volume) ObDereferenceObject(x->Volume); IoDeleteDevice(Device); return Status; }
    return IoCallDriver(Lower, Irp);
}
static NTSTATUS AddDevice(PDRIVER_OBJECT Driver, PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT Device; EXT *x; NTSTATUS Status = IoCreateDevice(Driver, sizeof(EXT), NULL, FILE_DEVICE_DISK, FILE_DEVICE_SECURE_OPEN, FALSE, &Device);
    if (!NT_SUCCESS(Status)) return Status;
    x = Device->DeviceExtension; RtlZeroMemory(x, sizeof(EXT)); KeInitializeSpinLock(&x->Lock); x->Lower = IoAttachDeviceToDeviceStack(Device, Pdo);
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
