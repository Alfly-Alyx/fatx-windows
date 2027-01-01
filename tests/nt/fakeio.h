/* Faux gestionnaire d'entrees-sorties. Inclus par fakent.c. */
/* ---------- objets : compteur dans l'en-tete ---------- */
typedef struct { LONG_PTR refs; ULONG_PTR kind; PDEVICE_OBJECT target; LONG_PTR pad; } ohdr;   /* 1 : fichier, 2 : peripherique */
#define OH(o) ((ohdr *)(o) - 1)
static void close_fo(PFILE_OBJECT f);
LONG_PTR FASTCALL ObfReferenceObject(PVOID o) { return ++OH(o)->refs; }
LONG_PTR FASTCALL ObfDereferenceObject(PVOID o)
{ LONG_PTR r = --OH(o)->refs; if (r < 0) die("ObDereferenceObject en trop"); if (!r) { if (OH(o)->kind == 1) close_fo(o); else { if (OH(o)->kind == 2 && OH(o)->pad) pfree(((PDEVICE_OBJECT)o)->Vpb); pfree(OH(o)); } } return r; }
NTSTATUS NTAPI ObReferenceObjectByHandle(HANDLE h, ACCESS_MASK a, POBJECT_TYPE t, KPROCESSOR_MODE m, PVOID *o, POBJECT_HANDLE_INFORMATION i) { if (!h) return STATUS_INVALID_HANDLE; if (!t) { if (m != KernelMode) return STATUS_INVALID_HANDLE; ObfReferenceObject(h); *o = h; return 0; } if (OH(h)->kind != 1) die("objet qui n'est pas un fichier"); ObfReferenceObject(h); *o = h; return 0; }   /* un descripteur est ici le fichier lui-meme */
static void *newobj(SIZE_T n, ULONG kind, ULONG tag) { ohdr *h = palloc(sizeof *h + n, tag); memset(h, 0, sizeof *h + n); h->refs = 1; h->kind = kind; return h + 1; }

/* ---------- Mdl ---------- */
PMDL NTAPI IoAllocateMdl(PVOID va, ULONG len, BOOLEAN sec, BOOLEAN q, PIRP irp)
{
    PMDL m; if (fk_noroom(0)) return 0; m = palloc(sizeof *m, ' ldM'); memset(m, 0, sizeof *m);
    m->Size = sizeof *m; m->StartVa = (PVOID)((ULONG_PTR)va & ~4095ull); m->ByteOffset = (ULONG)((ULONG_PTR)va & 4095); m->ByteCount = len;
    m->MappedSystemVa = va; m->MdlFlags = MDL_MAPPED_TO_SYSTEM_VA;
    if (irp) { if (sec) { PMDL *p = &irp->MdlAddress; while (*p) p = &(*p)->Next; *p = m; } else irp->MdlAddress = m; }
    return m;
}
VOID NTAPI IoFreeMdl(PMDL m) { pfree(m); }
VOID NTAPI IoBuildPartialMdl(PMDL s, PMDL t, PVOID va, ULONG len)
{
    ULONG_PTR sv = (ULONG_PTR)s->StartVa + s->ByteOffset, v = (ULONG_PTR)va;
    if (!len) len = s->ByteCount - (ULONG)(v - sv);
    if (v < sv || v + len > sv + s->ByteCount) die("IoBuildPartialMdl hors limites");
    t->StartVa = (PVOID)(v & ~4095ull); t->ByteOffset = v & 4095; t->ByteCount = len; t->MappedSystemVa = (PUCHAR)s->MappedSystemVa + (v - sv); t->MdlFlags = MDL_MAPPED_TO_SYSTEM_VA;
}
VOID NTAPI MmBuildMdlForNonPagedPool(PMDL m) { }
VOID NTAPI MmProbeAndLockPages(PMDL m, KPROCESSOR_MODE a, LOCK_OPERATION o) { }
VOID NTAPI MmUnlockPages(PMDL m) { }
PVOID NTAPI MmMapLockedPagesSpecifyCache(PMDL m, KPROCESSOR_MODE a, MEMORY_CACHING_TYPE c, PVOID b, ULONG q, ULONG p) { return m->MappedSystemVa; }
VOID NTAPI MmUnmapLockedPages(PVOID a, PMDL m) { }

/* ---------- Irp ---------- */
static PIRP newirp(CCHAR stack)
{ PIRP i = palloc(IoSizeOfIrp(stack), ' prI'); memset(i, 0, IoSizeOfIrp(stack)); i->Type = 6; i->StackCount = stack; i->CurrentLocation = stack + 1; i->Tail.Overlay.CurrentStackLocation = (PIO_STACK_LOCATION)(i + 1) + stack; i->Tail.Overlay.Thread = (PETHREAD)thread_obj; return i; }
VOID NTAPI IoFreeIrp(PIRP i) { pfree(i); }
PIRP NTAPI IoMakeAssociatedIrp(PIRP m, CCHAR n) { PIRP i; if (fk_noroom(0)) return 0; i = newirp(n); i->Flags = IRP_ASSOCIATED_IRP; i->AssociatedIrp.MasterIrp = m; return i; }
PIRP NTAPI IoGetTopLevelIrp(VOID) { return top_irp; }
VOID NTAPI IoSetTopLevelIrp(PIRP i) { top_irp = i; }
BOOLEAN fk_fixed;   /* les volumes disent avoir ete trouves par leur seule place sur le disque (IOCTL_FATXVOL_FIXED) */
VOLUME_DISK_EXTENTS *fk_parts; NTSTATUS fk_parts_status;
NTSTATUS FASTCALL IofCallDriver(PDEVICE_OBJECT d, PIRP i)
{
    PIO_STACK_LOCATION s;
    if (--i->CurrentLocation <= 0) die("plus d'emplacement de pile dans l'Irp");
    s = --i->Tail.Overlay.CurrentStackLocation; s->DeviceObject = d;
    if (fk_fixed && s->MajorFunction == IRP_MJ_DEVICE_CONTROL && s->Parameters.DeviceIoControl.IoControlCode == 0x22200C) { i->IoStatus.Status = 0; i->IoStatus.Information = 0; IofCompleteRequest(i, 0); return 0; }
    if ((fk_parts || fk_parts_status) && s->MajorFunction == IRP_MJ_DEVICE_CONTROL && s->Parameters.DeviceIoControl.IoControlCode == IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS) {
        ULONG n = fk_parts ? FIELD_OFFSET(VOLUME_DISK_EXTENTS, Extents) + fk_parts->NumberOfDiskExtents * sizeof(DISK_EXTENT) : 0; NTSTATUS r = fk_parts_status; if (n > s->Parameters.DeviceIoControl.OutputBufferLength) die("morceaux du volume : tampon court");
        memcpy(i->AssociatedIrp.SystemBuffer, fk_parts, n); i->IoStatus.Status = r; i->IoStatus.Information = n; IofCompleteRequest(i, 0); return r; }
    return d->DriverObject->MajorFunction[s->MajorFunction](d, i);
}
static PVOID i_aux;
VOID FASTCALL IofCompleteRequest(PIRP i, CCHAR boost)
{
    PIO_STACK_LOCATION s; PMDL m, n;
    if (i->IoStatus.Status == STATUS_PENDING) die("Irp termine avec STATUS_PENDING");
    if (i->CurrentLocation > i->StackCount + 1) die("Irp termine deux fois");
    while (i->CurrentLocation <= i->StackCount) {
        UCHAR c; PIO_COMPLETION_ROUTINE r; PVOID x;
        s = i->Tail.Overlay.CurrentStackLocation; c = s->Control; r = s->CompletionRoutine; x = s->Context; s->Control = 0; s->CompletionRoutine = 0;
        i->PendingReturned = !!(c & SL_PENDING_RETURNED);
        i->CurrentLocation++; i->Tail.Overlay.CurrentStackLocation++;
        if (r && (NT_SUCCESS(i->IoStatus.Status) ? (c & SL_INVOKE_ON_SUCCESS) : (c & SL_INVOKE_ON_ERROR))) {
            if (r(i->CurrentLocation == i->StackCount + 1 ? 0 : i->Tail.Overlay.CurrentStackLocation->DeviceObject, i, x) == STATUS_MORE_PROCESSING_REQUIRED) return;
        } else if (i->PendingReturned && i->CurrentLocation <= i->StackCount) i->Tail.Overlay.CurrentStackLocation->Control |= SL_PENDING_RETURNED;
    }
    i->CurrentLocation++;
    if (i->Flags & IRP_ASSOCIATED_IRP) {
        PIRP ma = i->AssociatedIrp.MasterIrp; LONG left = --ma->AssociatedIrp.IrpCount;
        for (m = i->MdlAddress; m; m = n) { n = m->Next; IoFreeMdl(m); }
        IoFreeIrp(i); if (!left) IofCompleteRequest(ma, 0); return;
    }
    i_aux = i->Tail.Overlay.AuxiliaryBuffer;
    if (i->Flags & IRP_CLOSE_OPERATION) { *i->UserIosb = i->IoStatus; KeSetEvent(i->UserEvent, 0, 0); return; }
    if (i->Flags & IRP_BUFFERED_IO) {
        if ((i->Flags & IRP_INPUT_OPERATION) && i->IoStatus.Status != STATUS_VERIFY_REQUIRED && !NT_ERROR(i->IoStatus.Status)) memcpy(i->UserBuffer, i->AssociatedIrp.SystemBuffer, i->IoStatus.Information);
        if (i->Flags & IRP_DEALLOCATE_BUFFER) pfree(i->AssociatedIrp.SystemBuffer);
    }
    if (!(i->Flags & IRP_PAGING_IO)) for (m = i->MdlAddress; m; m = n) { n = m->Next; IoFreeMdl(m); }
    if (i->UserIosb) *i->UserIosb = i->IoStatus;
    if (i->UserEvent) KeSetEvent(i->UserEvent, 0, 0);
    IoFreeIrp(i);
}
/* ces demandes finissent par un APC : une ecriture de page ne doit pas en attendre */
ULONG fk_paging;
static void noapc(void) { if (fk_paging) die("demande terminee par un APC pendant une ecriture de page"); }
PIRP NTAPI IoBuildDeviceIoControlRequest(ULONG code, PDEVICE_OBJECT d, PVOID in, ULONG inl, PVOID ob, ULONG ol, BOOLEAN intern, PKEVENT e, PIO_STATUS_BLOCK io)
{
    PIRP i; PIO_STACK_LOCATION s; ULONG n = max(inl, ol); noapc(); if (fk_noroom(0)) return 0; i = newirp(d->StackSize); s = IoGetNextIrpStackLocation(i);
    s->MajorFunction = intern ? IRP_MJ_INTERNAL_DEVICE_CONTROL : IRP_MJ_DEVICE_CONTROL; s->Parameters.DeviceIoControl.IoControlCode = code; s->Parameters.DeviceIoControl.InputBufferLength = inl; s->Parameters.DeviceIoControl.OutputBufferLength = ol;
    if ((code & 3) != METHOD_BUFFERED) die("ioctl %08x : methode non geree", code);
    if (n) { i->AssociatedIrp.SystemBuffer = palloc(n, 'fuBI'); memset(i->AssociatedIrp.SystemBuffer, 0, n); if (in) memcpy(i->AssociatedIrp.SystemBuffer, in, inl); i->Flags = IRP_BUFFERED_IO | IRP_DEALLOCATE_BUFFER | (ob ? IRP_INPUT_OPERATION : 0); }
    i->UserBuffer = ob; i->UserIosb = io; i->UserEvent = e; return i;
}
PIRP NTAPI IoBuildSynchronousFsdRequest(ULONG mj, PDEVICE_OBJECT d, PVOID b, ULONG len, PLARGE_INTEGER off, PKEVENT e, PIO_STATUS_BLOCK io)
{
    PIRP i; PIO_STACK_LOCATION s; noapc(); if (fk_noroom(0)) return 0; i = newirp(d->StackSize); s = IoGetNextIrpStackLocation(i);
    s->MajorFunction = (UCHAR)mj; s->Parameters.Read.Length = len; if (off) s->Parameters.Read.ByteOffset = *off;
    if (b) { BOOLEAN sans = fk_oom; fk_oom = FALSE; IoAllocateMdl(b, len, FALSE, FALSE, i); fk_oom = sans; }
    i->UserIosb = io; i->UserEvent = e; return i;
}
BOOLEAN NTAPI IoIsOperationSynchronous(PIRP i) { return !fk_async || i->Flags & (IRP_SYNCHRONOUS_API | IRP_SYNCHRONOUS_PAGING_IO); }
BOOLEAN NTAPI IoIs32bitProcess(PIRP i) { return FALSE; }
NTSTATUS NTAPI IoRetrievePriorityInfo(PIRP i, PFILE_OBJECT f, PETHREAD t, PIO_PRIORITY_INFO p) { memset(p, 0, sizeof *p); p->Size = sizeof *p; return 0; }
VOID NTAPI IoRaiseHardError(PIRP i, PVPB v, PDEVICE_OBJECT d) { if (fk_trace) out("  [IoRaiseHardError %08x]\n", i->IoStatus.Status); i->IoStatus.Information = 0; IofCompleteRequest(i, 0); }
BOOLEAN NTAPI IoRaiseInformationalHardError(NTSTATUS s, PUNICODE_STRING n, PKTHREAD t) { out("  [message : erreur %08x %.*S]\n", s, n ? n->Length / 2 : 0, n ? n->Buffer : L""); return TRUE; }
static PDEVICE_OBJECT toverify;
PDEVICE_OBJECT NTAPI IoGetDeviceToVerify(PETHREAD t) { return toverify; }
VOID NTAPI IoSetDeviceToVerify(PETHREAD t, PDEVICE_OBJECT d) { toverify = d; }
VOID NTAPI IoSetHardErrorOrVerifyDevice(PIRP i, PDEVICE_OBJECT d) { toverify = d; }
NTSTATUS NTAPI IoVerifyVolume(PDEVICE_OBJECT d, BOOLEAN r);
NTSTATUS NTAPI IoVolumeDeviceToGuid(PVOID d, GUID *g) { return STATUS_NOT_SUPPORTED; }
NTSTATUS NTAPI IoVolumeDeviceToGuidPath(PVOID d, PUNICODE_STRING s) { return STATUS_NOT_SUPPORTED; }

/* ---------- peripheriques ---------- */
static PDEVICE_OBJECT fsdev; BOOLEAN fk_again;   /* un arret simule, suivi d'un autre : le driver reste inscrit */ static PDEVICE_OBJECT byname(PCUNICODE_STRING); static void setname(const WCHAR *, ULONG, PDEVICE_OBJECT); static void unname(PDEVICE_OBJECT);
VOID NTAPI IoAcquireVpbSpinLock(PKIRQL i) { *i = 0; }
VOID NTAPI IoReleaseVpbSpinLock(KIRQL i) { }
NTSTATUS NTAPI IoCreateDevice(PDRIVER_OBJECT dr, ULONG ext, PUNICODE_STRING n, DEVICE_TYPE t, ULONG ch, BOOLEAN x, PDEVICE_OBJECT *o)
{ PDEVICE_OBJECT d = newobj(sizeof *d + ext, 2, 'iveD'); d->DriverObject = dr; d->DeviceType = t; d->Characteristics = ch; d->StackSize = 1; d->Flags = DO_DEVICE_INITIALIZING; d->Size = (USHORT)(sizeof *d + ext); d->DeviceExtension = ext ? d + 1 : 0; d->SectorSize = 512; KeInitializeEvent(&d->DeviceLock, SynchronizationEvent, TRUE); *o = d;
  if (n) { if (byname(n)) { ObfDereferenceObject(d); return STATUS_OBJECT_NAME_COLLISION; } setname(n->Buffer, n->Length, d); }
  if (n && t == FILE_DEVICE_DISK) { d->Vpb = palloc(sizeof(VPB), ' bpV'); memset(d->Vpb, 0, sizeof(VPB)); d->Vpb->Type = 10; d->Vpb->Size = sizeof(VPB); d->Vpb->RealDevice = d; OH(d)->pad = 1; }
  return 0; }
VOID NTAPI IoDeleteDevice(PDEVICE_OBJECT d) { if (fk_again && d == fsdev) return; unname(d); ObfDereferenceObject(d); }
VOID NTAPI IoRegisterFileSystem(PDEVICE_OBJECT d) { fsdev = d; ObfReferenceObject(d); }
VOID NTAPI IoUnregisterFileSystem(PDEVICE_OBJECT d) { if (fk_again) return; if (fsdev == d) fsdev = 0; ObfDereferenceObject(d); }

static void logw(fk_disk *d, ULONGLONG off, const void *b, ULONG len)
{
    fk_write *w;
    if (!d->log) return;
    if (d->nw == d->capw) { fk_write *q; d->capw = d->capw * 2 + 64; q = fk_alloc(d->capw * sizeof *q); if (d->w) { memcpy(q, d->w, d->nw * sizeof *q); fk_free(d->w); } d->w = q; }
    w = d->w + d->nw++; w->off = off; w->len = len; w->data = 0; if (len && b) { w->data = fk_alloc(len); memcpy(w->data, b, len); }
}
/* cache du disque : ce qui a ete ecrit depuis le dernier vidage peut disparaitre, dans n'importe quelle combinaison */
static void cache_note(fk_disk *d, ULONGLONG off, const void *b, ULONG len)
{
    if (!d->volatile_cache) return;
    if (d->nv == d->capv) { ULONG c = d->capv * 2 + 64; fk_write *q = fk_alloc(c * sizeof *q), *r = fk_alloc(c * sizeof *r); if (d->nv) { memcpy(q, d->v, d->nv * sizeof *q); memcpy(r, d->v0, d->nv * sizeof *r); } if (d->v) { fk_free(d->v); fk_free(d->v0); } d->v = q; d->v0 = r; d->capv = c; }
    d->v[d->nv].off = off; d->v[d->nv].len = len; memcpy(d->v[d->nv].data = fk_alloc(len), b, len); memcpy(d->v0[d->nv].data = fk_alloc(len), d->data + off, len); d->nv++;
}
void fk_cache_put(fk_disk *d, ULONGLONG off, ULONG len) { cache_note(d, off, d->data + off, len); }
void fk_cache_empty(fk_disk *d) { ULONG k; for (k = 0; k < d->nv; k++) { fk_free(d->v[k].data); fk_free(d->v0[k].data); } d->nv = 0; if (d->v) { fk_free(d->v); fk_free(d->v0); d->v = d->v0 = 0; d->capv = 0; } }
void fk_cache_lose(fk_disk *d, ULONG seed)
{
    ULONG k; for (k = d->nv; k--; ) memcpy(d->data + d->v[k].off, d->v0[k].data, d->v[k].len);
    for (k = 0; k < d->nv; k++) { seed = seed * 1664525 + 1013904223; if (seed >> 20 & 1) memcpy(d->data + d->v[k].off, d->v[k].data, d->v[k].len); }
    if (d->nv) d->losses++; fk_cache_empty(d);
}
/* comme le driver de classe de Windows : le remplacement est dit une fois, a la premiere demande. Sans volume monte sur le
   disque lui-meme, ou avec SL_OVERRIDE_VERIFY_VOLUME, la demande est refaite sans rien dire, sur le nouveau support. */
static BOOLEAN replaced(fk_disk *d, PDEVICE_OBJECT dev, PIRP i, PIO_STACK_LOCATION s)
{
    BOOLEAN over = !!(s->Flags & SL_OVERRIDE_VERIFY_VOLUME), io = s->MajorFunction <= IRP_MJ_WRITE;
    if (!(dev->Characteristics & FILE_REMOVABLE_MEDIA)) return FALSE;
    if (io && dev->Flags & DO_VERIFY_VOLUME && !over) { IoSetHardErrorOrVerifyDevice(i, dev); return TRUE; }
    if (!d->unit) return FALSE;
    d->unit = FALSE; d->changes++; if (!dev->Vpb || !(dev->Vpb->Flags & VPB_MOUNTED)) return FALSE;
    dev->Flags |= DO_VERIFY_VOLUME; if (over) return FALSE;
    IoSetHardErrorOrVerifyDevice(i, dev); return TRUE;
}
/* demandes que le disque garde (fk_tenir) : il les finit toutes ensemble, quand plus rien n'avance sans elles */
typedef struct tenu { struct tenu *n; PDEVICE_OBJECT d; PIRP i; } tenu; static tenu *garde; static BOOLEAN finit;
static NTSTATUS NTAPI disk_dispatch(PDEVICE_OBJECT dev, PIRP i);
BOOLEAN fk_lacher(void)
{
    tenu *l = garde, *p = 0, *x; BOOLEAN was = finit; PIRP t = top_irp; if (!l) return FALSE; garde = 0; fk_tenus = 0;
    while (l) { x = l->n; l->n = p; p = l; l = x; }
    top_irp = 0; while (p) { x = p; p = p->n; finit = TRUE; disk_dispatch(x->d, x->i); finit = was; fk_free(x); } top_irp = t; return TRUE;
}
BOOLEAN fk_oublie = TRUE; static void oublie(void);
static NTSTATUS NTAPI disk_dispatch(PDEVICE_OBJECT dev, PIRP i)
{
    fk_disk *d = *(fk_disk **)dev->DeviceExtension; PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(i); NTSTATUS st = 0; ULONG_PTR info = 0;
    ULONGLONG off = s->Parameters.Read.ByteOffset.QuadPart; ULONG len = s->Parameters.Read.Length;
    if (fk_tenir && !finit && s->MajorFunction <= IRP_MJ_WRITE) { tenu *x = fk_alloc(sizeof *x); IoMarkIrpPending(i); x->n = garde; x->d = dev; x->i = i; garde = x; fk_tenus++; fk_tenus_max = max(fk_tenus_max, fk_tenus); return STATUS_PENDING; }
    if (d->removed || (d->gone && s->MajorFunction <= IRP_MJ_WRITE)) { st = STATUS_NO_SUCH_DEVICE; if (fk_oublie) oublie(); }
    else if ((s->MajorFunction <= IRP_MJ_WRITE || (s->MajorFunction == IRP_MJ_DEVICE_CONTROL && (s->Parameters.DeviceIoControl.IoControlCode == IOCTL_DISK_CHECK_VERIFY || s->Parameters.DeviceIoControl.IoControlCode == IOCTL_STORAGE_CHECK_VERIFY))) && replaced(d, dev, i, s)) { st = STATUS_VERIFY_REQUIRED; if (fk_oublie) oublie(); }
    else switch (s->MajorFunction) {
    case IRP_MJ_READ: case IRP_MJ_WRITE: {
        PUCHAR b = i->MdlAddress->MappedSystemVa;
        if (off % d->sector || len % d->sector || !len) die("acces disque non aligne : %llx + %x", off, len);
        if (i->MdlAddress->ByteCount < len) die("Mdl trop court");
        if (off + len > d->size) { st = STATUS_INVALID_PARAMETER; out("  [acces hors du disque %llx + %x]\n", off, len); break; }
        if (s->MajorFunction == IRP_MJ_READ) { d->reads++; if (d->fail_reads) { st = STATUS_DEVICE_DATA_ERROR; break; } memcpy(b, d->data + off, len); }
        else if (clock_skew += fk_slow * 10000ull, ++d->writes == d->cut || (d->cut_mode == 3 && d->cut && d->writes > d->cut)) {
            if (d->cut_mode == 1) { memcpy(d->data + off, b, len / d->sector / 2 * d->sector); d->removed = TRUE; st = STATUS_NO_SUCH_DEVICE; break; }   /* coupee au milieu */
            if (d->cut_mode == 6) { d->gone = TRUE; st = STATUS_NO_SUCH_DEVICE; break; }
            if (d->cut_mode == 4) { fk_cache_lose(d, d->writes); st = STATUS_DEVICE_DATA_ERROR; break; }
            if (d->cut_mode && d->cut_mode != 5) { st = STATUS_DEVICE_DATA_ERROR; break; } cache_note(d, off, b, len); memcpy(d->data + off, b, len); logw(d, off, b, len); }
        else { cache_note(d, off, b, len); memcpy(d->data + off, b, len); logw(d, off, b, len); }
        info = len; break; }
    case IRP_MJ_PNP: st = i->IoStatus.Status; info = i->IoStatus.Information;
        if (s->MinorFunction == IRP_MN_QUERY_DEVICE_RELATIONS && s->Parameters.QueryDeviceRelations.Type == TargetDeviceRelation) {
            PDEVICE_RELATIONS r = palloc(sizeof *r, 'lerD'); r->Count = 1; r->Objects[0] = dev; ObfReferenceObject(dev); info = (ULONG_PTR)r; st = 0; }
        break;
    case IRP_MJ_FLUSH_BUFFERS: d->flushes++; if (d->cut_mode == 5 && d->cut && d->writes >= d->cut) { d->cut = d->cut_mode = 0; fk_cache_lose(d, d->writes); st = STATUS_DEVICE_DATA_ERROR; break; } fk_cache_empty(d); logw(d, 0, 0, 0); break;
    case IRP_MJ_DEVICE_CONTROL: d->devctl++; {
        PVOID b = i->AssociatedIrp.SystemBuffer; ULONG ol = s->Parameters.DeviceIoControl.OutputBufferLength;
        switch (s->Parameters.DeviceIoControl.IoControlCode) {
        case IOCTL_DISK_GET_DISK_ATTRIBUTES: { PGET_DISK_ATTRIBUTES g = b; if (ol < sizeof *g) { st = STATUS_BUFFER_TOO_SMALL; break; } memset(g, 0, sizeof *g); g->Version = sizeof *g; g->Attributes = d->offline ? DISK_ATTRIBUTE_OFFLINE : 0; info = sizeof *g; break; }
        case IOCTL_DISK_GET_DRIVE_LAYOUT_EX: { ULONG n; if (!d->layout) { st = STATUS_INVALID_DEVICE_REQUEST; break; } n = FIELD_OFFSET(DRIVE_LAYOUT_INFORMATION_EX, PartitionEntry[d->layout->PartitionCount]); if (ol < n) { st = STATUS_BUFFER_TOO_SMALL; break; } memcpy(b, d->layout, n); info = n; break; }
        case IOCTL_STORAGE_GET_HOTPLUG_INFO: { PSTORAGE_HOTPLUG_INFO g = b; if (ol < sizeof *g) { st = STATUS_BUFFER_TOO_SMALL; break; } memset(g, 0, sizeof *g); g->Size = sizeof *g; g->MediaRemovable = d->removable; g->DeviceHotplug = d->hotplug; info = sizeof *g; break; }
        case IOCTL_DISK_GET_DRIVE_GEOMETRY: { PDISK_GEOMETRY g = b; if (ol < sizeof *g) { st = STATUS_BUFFER_TOO_SMALL; break; } g->BytesPerSector = d->sector; g->SectorsPerTrack = 63; g->TracksPerCylinder = 255; g->MediaType = d->removable ? RemovableMedia : FixedMedia; g->Cylinders.QuadPart = d->size / d->sector / 63 / 255; info = sizeof *g; break; }
        case IOCTL_DISK_GET_LENGTH_INFO: { PGET_LENGTH_INFORMATION g = b; if (ol < sizeof *g) { st = STATUS_BUFFER_TOO_SMALL; break; } g->Length.QuadPart = d->size; info = sizeof *g; break; }
        case IOCTL_STORAGE_GET_DEVICE_NUMBER: { PSTORAGE_DEVICE_NUMBER g = b; if (ol < sizeof *g) { st = STATUS_BUFFER_TOO_SMALL; break; } g->DeviceType = FILE_DEVICE_DISK; g->DeviceNumber = 7; g->PartitionNumber = 0; info = sizeof *g; break; }
        case IOCTL_STORAGE_QUERY_PROPERTY: { STORAGE_PROPERTY_QUERY *q = b; if (d->ssd && q->PropertyId == StorageDeviceTrimProperty) { PDEVICE_TRIM_DESCRIPTOR t = b; t->Version = t->Size = sizeof *t; t->TrimEnabled = TRUE; info = sizeof *t; } else st = STATUS_INVALID_DEVICE_REQUEST; break; }
        case IOCTL_STORAGE_MANAGE_DATA_SET_ATTRIBUTES: {   /* le pire disque : il ecrase tout de suite ce qu'on lui rend */
            PDEVICE_MANAGE_DATA_SET_ATTRIBUTES a = b; PDEVICE_DATA_SET_RANGE r = (PVOID)((PUCHAR)b + a->DataSetRangesOffset); ULONG k, n = a->DataSetRangesLength / sizeof *r;
            if (!d->ssd || a->Action != DeviceDsmAction_Trim || !n || a->Size < sizeof *a) { st = STATUS_INVALID_DEVICE_REQUEST; break; }
            for (k = 0; k < n; k++) { ULONGLONG o = r[k].StartingOffset, l = r[k].LengthInBytes; if (o % d->sector || l % d->sector || !l || o + l > d->size) die("TRIM hors limites : %llx + %llx", o, l);
                d->range = k; if (d->on_trim) d->on_trim(d, o, l); d->trimmed += l; for (; l; l -= min(l, 1u << 30), o += 1u << 30) { ULONG m = (ULONG)min(l, 1u << 30); memset(d->data + o, 0xA5, m); logw(d, o, 0, m | 0x80000000u); } }
            break; }
        case IOCTL_DISK_CHECK_VERIFY: case IOCTL_STORAGE_CHECK_VERIFY: if (ol >= 4) { *(ULONG *)b = 1 + d->changes; info = 4; } break;
        case IOCTL_DISK_IS_WRITABLE: if (d->readonly) st = STATUS_MEDIA_WRITE_PROTECTED; break;
        case CTL_CODE(0x22, 0x803, METHOD_BUFFERED, FILE_ANY_ACCESS): if (!d->fixed) { if (fk_trace) out("  [pas a une place fixe]\n"); st = STATUS_INVALID_DEVICE_REQUEST; } break;   /* IOCTL_FATXVOL_FIXED */
        case IOCTL_DISK_MEDIA_REMOVAL: case IOCTL_STORAGE_MEDIA_REMOVAL: break;
        default: if (fk_trace) out("  [ioctl inconnu %08x]\n", s->Parameters.DeviceIoControl.IoControlCode); st = STATUS_INVALID_DEVICE_REQUEST;
        } break; }
    default: st = STATUS_INVALID_DEVICE_REQUEST;
    }
    i->IoStatus.Status = st; i->IoStatus.Information = info; IofCompleteRequest(i, 0); return st;
}
void fk_new_disk(fk_disk *d, UCHAR *data, ULONGLONG size, ULONG sector)
{
    static DRIVER_OBJECT dd; int k; for (k = 0; k <= IRP_MJ_MAXIMUM_FUNCTION; k++) dd.MajorFunction[k] = disk_dispatch;
    memset(d, 0, sizeof *d); d->data = data; d->size = size; d->sector = sector;
    IoCreateDevice(&dd, sizeof d, 0, FILE_DEVICE_DISK, 0, FALSE, &d->dev); *(fk_disk **)d->dev->DeviceExtension = d;
    d->dev->Flags = DO_DIRECT_IO; d->dev->SectorSize = (USHORT)sector; d->dev->AlignmentRequirement = 0;
    d->dev->Vpb = fk_alloc(sizeof(VPB)); d->dev->Vpb->Type = 10; d->dev->Vpb->Size = sizeof(VPB); d->dev->Vpb->RealDevice = d->dev;
}
static NTSTATUS run_irp(PDEVICE_OBJECT dev, PIRP i, PIO_STATUS_BLOCK io)
{
    KEVENT e; NTSTATUS st; int cr = APC_COUNT; PIRP t = top_irp; ULONG lk = fk_locked_resources();
    KeInitializeEvent(&e, NotificationEvent, FALSE); io->Status = STATUS_PENDING; io->Information = 0; i->UserIosb = io; i->UserEvent = &e;
    st = IofCallDriver(dev, i);
    if (!e.Header.SignalState) fk_pump();
    if (!e.Header.SignalState) die("Irp jamais termine (%08x)", st);
    if (st != STATUS_PENDING && st != io->Status) out("  [statut rendu %08x different de l'Irp %08x]\n", st, io->Status);
    if (cr != APC_COUNT) die("region critique non equilibree");
    if (top_irp != t) die("Irp de premier niveau non restaure");
    if (fk_locked_resources() > lk) die("%u ressource(s) restee(s) prise(s)", fk_locked_resources() - lk);
    return io->Status;
}
NTSTATUS fk_mount(fk_disk *d)
{
    IO_STATUS_BLOCK io; PIRP i = newirp(fsdev->StackSize); PIO_STACK_LOCATION s = IoGetNextIrpStackLocation(i); NTSTATUS st;
    s->MajorFunction = IRP_MJ_FILE_SYSTEM_CONTROL; s->MinorFunction = IRP_MN_MOUNT_VOLUME; s->Parameters.MountVolume.Vpb = d->dev->Vpb; s->Parameters.MountVolume.DeviceObject = d->dev; i->Flags = IRP_MOUNT_COMPLETION | IRP_SYNCHRONOUS_PAGING_IO;
    ObfReferenceObject(d->dev);     /* rendue par le systeme de fichiers si le montage reussit */
    KeEnterCriticalRegion(); st = run_irp(fsdev, i, &io); KeLeaveCriticalRegion();
    if (!NT_SUCCESS(st)) ObfDereferenceObject(d->dev);
    if (NT_SUCCESS(st)) { d->dev->Vpb->Flags |= VPB_MOUNTED; d->dev->Vpb->DeviceObject->StackSize = d->dev->StackSize + 1; }
    return st;
}

/* comme Windows : le systeme de fichiers verifie, et un nouveau montage suit s'il ne reconnait pas le volume */
NTSTATUS NTAPI IoVerifyVolume(PDEVICE_OBJECT d, BOOLEAN raw)
{ extern PVOID fk_section; if (fk_section) die("volume verifie pendant la creation de la section, avec le verrou du fichier : programme fige");
    IO_STATUS_BLOCK io; PIRP i, t = top_irp; PIO_STACK_LOCATION s; NTSTATUS st = STATUS_UNSUCCESSFUL; PDEVICE_OBJECT v = d->Vpb->DeviceObject;
    top_irp = 0;
    if (v) {
        i = newirp(v->StackSize); s = IoGetNextIrpStackLocation(i); s->MajorFunction = IRP_MJ_FILE_SYSTEM_CONTROL; s->MinorFunction = IRP_MN_VERIFY_VOLUME;
        s->Parameters.VerifyVolume.Vpb = d->Vpb; s->Parameters.VerifyVolume.DeviceObject = v; i->Flags = IRP_MOUNT_COMPLETION | IRP_SYNCHRONOUS_PAGING_IO;
        st = run_irp(v, i, &io); if (fk_trace) out("  [verification du volume : %08x]\n", st);
    }
    if (st == STATUS_WRONG_VOLUME) { { static fk_disk w; w.dev = d; st = fk_mount(&w); } if (st) st = STATUS_WRONG_VOLUME; }
    if (NT_SUCCESS(st)) d->Flags &= ~DO_VERIFY_VOLUME;
    top_irp = t; return st;
}

void fk_attach(fk_disk *v, PDEVICE_OBJECT dev) { memset(v, 0, sizeof *v); v->dev = dev; }
NTSTATUS fk_ioctl(PDEVICE_OBJECT d, ULONG code, void *in, ULONG il, void *ob, ULONG ol)
{ IO_STATUS_BLOCK io; PIRP i = IoBuildDeviceIoControlRequest(code, d, in, il, ob, ol, FALSE, 0, &io); return run_irp(d, i, &io); }

/* ---------- fichiers ---------- */
static PFILE_OBJECT newfo(PDEVICE_OBJECT dev) { PFILE_OBJECT f = newobj(sizeof *f, 1, 'eliF'); f->Type = 5; f->Size = sizeof *f; f->DeviceObject = dev; ObfReferenceObject(dev); OH(f)->pad = (LONG_PTR)dev->Vpb; if (dev->Vpb) dev->Vpb->ReferenceCount++; return f; }
static PDEVICE_OBJECT fsof(PFILE_OBJECT f)
{
    PDEVICE_OBJECT d = 0;
    if (f->Vpb && f->Vpb->DeviceObject) d = f->Vpb->DeviceObject; else if (f->DeviceObject->Vpb && f->DeviceObject->Vpb->DeviceObject) d = f->DeviceObject->Vpb->DeviceObject;
    if (!d) return fsdev; return d;
}
static void simple(PFILE_OBJECT f, UCHAR mj)
{
    IO_STATUS_BLOCK io; PIRP i = newirp(fsof(f)->StackSize); PIO_STACK_LOCATION s = IoGetNextIrpStackLocation(i); KEVENT e;
    s->MajorFunction = mj; s->FileObject = f; i->Flags = IRP_CLOSE_OPERATION | IRP_SYNCHRONOUS_API;
    KeInitializeEvent(&e, NotificationEvent, FALSE); i->UserIosb = &io; i->UserEvent = &e;
    IofCallDriver(fsof(f), i); if (!e.Header.SignalState) die("cleanup ou close non termine"); IoFreeIrp(i);
}
static void close_fo(PFILE_OBJECT f)
{
    PVPB v = (PVPB)OH(f)->pad; PDEVICE_OBJECT dev = v ? f->DeviceObject : 0; OH(f)->refs = 1 << 20;
    if (v) v->ReferenceCount--;     /* avant IRP_MJ_CLOSE, comme Windows : FatCheckForDismount en depend */
    if (f->Flags & FO_FILE_OPEN) simple(f, IRP_MJ_CLOSE);
    if (OH(f)->refs != 1 << 20) die("fichier reference pendant sa fermeture");
    if (f->FileName.Buffer) pfree(f->FileName.Buffer);
    pfree(OH(f)); if (dev) ObfDereferenceObject(dev);
}
PFILE_OBJECT NTAPI IoCreateStreamFileObject(PFILE_OBJECT f, PDEVICE_OBJECT d)
{ PFILE_OBJECT n; fk_noroom(1); n = newfo(f ? f->DeviceObject : d); n->Flags = FO_STREAM_FILE | FO_FILE_OPEN; simple(n, IRP_MJ_CLEANUP); n->Flags |= FO_CLEANUP_COMPLETE * 0; return n; }
static void ustr(PUNICODE_STRING u, const char *s) { ULONG n = (ULONG)strlen(s), k; u->Length = (USHORT)(n * 2); u->MaximumLength = u->Length + 2; u->Buffer = palloc(n * 2 + 2, 'emaN'); for (k = 0; k <= n; k++) u->Buffer[k] = (UCHAR)s[k]; }
ULONG fk_reparses; PFILE_OBJECT fk_related;
USHORT fk_share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;      /* partage demande par nt_open */
NTSTATUS nt_open(fk_disk *d, const char *path, ACCESS_MASK access, ULONG disposition, ULONG options, ULONG attr, fk_file *f)
{
    IO_STATUS_BLOCK io; IO_SECURITY_CONTEXT sc; ACCESS_STATE as; PFILE_OBJECT fo; PIRP i; PIO_STACK_LOCATION s; NTSTATUS st; PDEVICE_OBJECT vol = d->dev->Vpb->DeviceObject; UCHAR fl = (UCHAR)(options >> 24);
    if (!vol) { st = fk_mount(d); f->fo = 0; if (!NT_SUCCESS(st)) return st; vol = d->dev->Vpb->DeviceObject; }   /* comme Windows : montage a la premiere ouverture */ options &= 0xffffff;
    fo = newfo(d->dev); if (*path) ustr(&fo->FileName, path); if (fk_related) { fo->RelatedFileObject = fk_related; ObfReferenceObject(fk_related); } fo->Flags |= FO_SYNCHRONOUS_IO; if (options & FILE_WRITE_THROUGH) fo->Flags |= FO_WRITE_THROUGH; if (options & FILE_NO_INTERMEDIATE_BUFFERING) fo->Flags |= FO_NO_INTERMEDIATE_BUFFERING;
    KeInitializeEvent(&fo->Event, NotificationEvent, FALSE);
    memset(&as, 0, sizeof as); memset(&sc, 0, sizeof sc); as.OriginalDesiredAccess = as.RemainingDesiredAccess = access; sc.AccessState = &as; sc.DesiredAccess = access; sc.FullCreateOptions = options;
    i = newirp(vol->StackSize); s = IoGetNextIrpStackLocation(i); s->MajorFunction = IRP_MJ_CREATE; s->FileObject = fo; s->Flags = fl;
    s->Parameters.Create.SecurityContext = &sc; s->Parameters.Create.Options = (disposition << 24) | options; s->Parameters.Create.FileAttributes = (USHORT)attr; s->Parameters.Create.ShareAccess = fk_share;
    i->Flags = IRP_CREATE_OPERATION | IRP_SYNCHRONOUS_API; i->Tail.Overlay.OriginalFileObject = fo;
    st = run_irp(vol, i, &io);
    if (st == STATUS_REPARSE && i_aux) {   /* comme le gestionnaire d'E/S : cible + partie du nom non lue */
        PREPARSE_DATA_BUFFER r = i_aux; char t[1200]; ULONG n = 0, k, tail = r->Reserved / 2, full = fo->FileName.Length / 2, end = full - tail; PWCHAR s2; ULONG sl; static int depth;
        if (io.Information != r->ReparseTag) die("etiquette de lien differente"); if (tail > full || (tail && fo->FileName.Buffer[end] != '\\')) die("reste du chemin faux : %u de %u", tail, full); fk_reparses++;
        if (r->ReparseTag == IO_REPARSE_TAG_SYMLINK) { s2 = r->SymbolicLinkReparseBuffer.PathBuffer + r->SymbolicLinkReparseBuffer.SubstituteNameOffset / 2; sl = r->SymbolicLinkReparseBuffer.SubstituteNameLength / 2; }
        else if (r->ReparseTag == IO_REPARSE_TAG_MOUNT_POINT) { s2 = r->MountPointReparseBuffer.PathBuffer + r->MountPointReparseBuffer.SubstituteNameOffset / 2; sl = r->MountPointReparseBuffer.SubstituteNameLength / 2; }
        else { pfree(r); ObfDereferenceObject(fo); f->fo = 0; return STATUS_IO_REPARSE_TAG_NOT_HANDLED; }
        if (r->ReparseTag == IO_REPARSE_TAG_SYMLINK && (r->SymbolicLinkReparseBuffer.Flags & 1)) { while (end && fo->FileName.Buffer[end - 1] != '\\') end--; for (k = 0; k < end; k++) t[n++] = (char)fo->FileName.Buffer[k];
            while (sl >= 3 && s2[0] == '.' && s2[1] == '.' && s2[2] == '\\') { s2 += 3; sl -= 3; if (n) n--; while (n && t[n - 1] != '\\') n--; } }
        else { if (sl < 6 || memcmp(s2, L"\\??\\F:", 12)) die("cible absolue inattendue"); s2 += 6; sl -= 6; }
        for (k = 0; k < sl; k++) t[n++] = (char)s2[k]; for (k = full - tail; k < full; k++) t[n++] = (char)fo->FileName.Buffer[k]; t[n] = 0;
        pfree(r); ObfDereferenceObject(fo); f->fo = 0; if (depth > 30) return STATUS_REPARSE_POINT_NOT_RESOLVED; depth++; st = nt_open(d, t, access, disposition, options | (ULONG)fl << 24, attr, f); depth--; return st; }
    if (st == STATUS_REPARSE) { ObfDereferenceObject(fo); f->fo = 0; if (io.Information != IO_REMOUNT) die("reanalyse inattendue"); return nt_open(d, path, access, disposition, options | (ULONG)fl << 24, attr, f); }
    if (fk_related) { fo->RelatedFileObject = 0; ObfDereferenceObject(fk_related); }
    if (!NT_SUCCESS(st)) { ObfDereferenceObject(fo); f->fo = 0; return st; }
    fo->Flags |= FO_FILE_OPEN | FO_HANDLE_CREATED; f->fo = fo; f->info = io.Information; return st;
}
void nt_close(fk_file *f)
{
    PFILE_OBJECT o = f->fo; ULONG lk = fk_locked_resources(); if (!o) return; f->fo = 0; simple(o, IRP_MJ_CLEANUP); ObfDereferenceObject(o);
    if (fk_locked_resources() > lk) die("ressource prise apres fermeture"); if (top_irp) die("Irp de premier niveau apres fermeture");
}
static PIRP reqirp(fk_file *f, UCHAR mj, UCHAR mn, PIO_STACK_LOCATION *s)
{ PIRP i = newirp(fsof(f->fo)->StackSize); *s = IoGetNextIrpStackLocation(i); (*s)->MajorFunction = mj; (*s)->MinorFunction = mn; (*s)->FileObject = f->fo; i->Flags = IRP_SYNCHRONOUS_API; i->Tail.Overlay.OriginalFileObject = f->fo; return i; }
static NTSTATUS rw(fk_file *f, UCHAR mj, ULONGLONG off, void *buf, ULONG len, BOOLEAN nc, ULONG *got)
{
    IO_STATUS_BLOCK io; PIO_STACK_LOCATION s; PFAST_IO_DISPATCH fi = fk_driver->FastIoDispatch; LARGE_INTEGER o; NTSTATUS st; PIRP i; o.QuadPart = off;
    if (!nc && f->fo->PrivateCacheMap && len) {
        BOOLEAN ok = mj == IRP_MJ_READ ? fi->FastIoRead(f->fo, &o, len, TRUE, 0, buf, &io, fsof(f->fo)) : fi->FastIoWrite(f->fo, &o, len, TRUE, 0, buf, &io, fsof(f->fo));
        if (ok && (io.Status == 0 || io.Status == STATUS_BUFFER_OVERFLOW || io.Status == STATUS_END_OF_FILE)) { if (got) *got = (ULONG)io.Information; return io.Status; } }
    i = reqirp(f, mj, 0, &s); s->Parameters.Read.Length = len; s->Parameters.Read.ByteOffset.QuadPart = off; i->UserBuffer = buf; i->Flags |= (mj == IRP_MJ_READ ? IRP_READ_OPERATION : IRP_WRITE_OPERATION) | (nc ? IRP_NOCACHE : 0);
    st = run_irp(fsof(f->fo), i, &io); if (got) *got = (ULONG)io.Information; return st;
}
/* demande sans attendre : io et e disent la fin */
NTSTATUS nt_envoi(fk_file *f, UCHAR mj, ULONGLONG off, void *buf, ULONG len, PIO_STATUS_BLOCK io, PKEVENT e)
{
    PIO_STACK_LOCATION s; PIRP i = reqirp(f, mj, 0, &s), t = top_irp; int cr = APC_COUNT; NTSTATUS st; i->Flags = IRP_NOCACHE | (mj == IRP_MJ_READ ? IRP_READ_OPERATION : IRP_WRITE_OPERATION); s->Parameters.Read.Length = len; s->Parameters.Read.ByteOffset.QuadPart = off; i->UserBuffer = buf;
    KeInitializeEvent(e, NotificationEvent, FALSE); io->Status = STATUS_PENDING; io->Information = 0; i->UserIosb = io; i->UserEvent = e; st = IofCallDriver(fsof(f->fo), i);
    if (cr != APC_COUNT || top_irp != t) die("demande sans attente : region critique ou premier niveau"); if (st != STATUS_PENDING && !e->Header.SignalState) die("demande sans attente : %08x sans fin", st); return st;
}
NTSTATUS nt_read(fk_file *f, ULONGLONG off, void *b, ULONG n, BOOLEAN nc, ULONG *got) { return rw(f, IRP_MJ_READ, off, b, n, nc, got); }
NTSTATUS nt_write(fk_file *f, ULONGLONG off, const void *b, ULONG n, BOOLEAN nc) { return rw(f, IRP_MJ_WRITE, off, (void *)b, n, nc, 0); }
/* ecriture du serveur de fichiers, en deux temps : les pages, puis la fin, par les deux chemins de Windows */
static NTSTATUS NTAPI garder(PDEVICE_OBJECT d, PIRP i, PVOID x) { *(PMDL *)x = i->MdlAddress; i->MdlAddress = 0; return 0; }
PMDL nt_mdl(fk_file *f, ULONGLONG off, ULONG n) { PMDL m = 0; IO_STATUS_BLOCK io; LARGE_INTEGER o; o.QuadPart = off; if (fk_driver->FastIoDispatch->PrepareMdlWrite(f->fo, &o, n, 0, &m, &io, fsof(f->fo))) return m;
  { PIO_STACK_LOCATION s; PIRP i = reqirp(f, IRP_MJ_WRITE, IRP_MN_MDL, &s); s->Parameters.Write.Length = n; s->Parameters.Write.ByteOffset = o; s->CompletionRoutine = garder; s->Context = &m; s->Control = SL_INVOKE_ON_SUCCESS; return run_irp(fsof(f->fo), i, &io) ? 0 : m; } }
NTSTATUS nt_mdl_end(fk_file *f, ULONGLONG off, PMDL m) { PIRP i; PIO_STACK_LOCATION s; IO_STATUS_BLOCK io; LARGE_INTEGER o; o.QuadPart = off; if (fk_driver->FastIoDispatch->MdlWriteComplete(f->fo, &o, m, fsof(f->fo))) return 0;
  i = reqirp(f, IRP_MJ_WRITE, IRP_MN_COMPLETE_MDL, &s); s->Parameters.Write.Length = m->ByteCount; s->Parameters.Write.ByteOffset = o; i->MdlAddress = m; return run_irp(fsof(f->fo), i, &io); }
NTSTATUS nt_dir(fk_file *f, const char *pat, BOOLEAN restart, void *b, ULONG n, ULONG *got)
{
    IO_STATUS_BLOCK io; PIO_STACK_LOCATION s; PIRP i = reqirp(f, IRP_MJ_DIRECTORY_CONTROL, IRP_MN_QUERY_DIRECTORY, &s); UNICODE_STRING u; NTSTATUS st;
    if (pat) ustr(&u, pat);
    s->Parameters.QueryDirectory.Length = n; s->Parameters.QueryDirectory.FileName = pat ? (PVOID)&u : 0; s->Parameters.QueryDirectory.FileInformationClass = FileIdBothDirectoryInformation; if (restart) s->Flags = SL_RESTART_SCAN; i->UserBuffer = b;
    st = run_irp(fsof(f->fo), i, &io); if (pat) pfree(u.Buffer); if (got) *got = (ULONG)io.Information; return st;
}
static NTSTATUS info(fk_file *f, UCHAR mj, ULONG c, void *b, ULONG n, ULONG *got, PFILE_OBJECT tgt, BOOLEAN rep)
{
    IO_STATUS_BLOCK io; PIO_STACK_LOCATION s; PIRP i = reqirp(f, mj, 0, &s); NTSTATUS st;
    i->AssociatedIrp.SystemBuffer = b; s->Parameters.SetFile.Length = n; s->Parameters.SetFile.FileInformationClass = c;
    if (mj == IRP_MJ_SET_INFORMATION) { s->Parameters.SetFile.FileObject = tgt; s->Parameters.SetFile.ReplaceIfExists = rep; }
    st = run_irp(fsof(f->fo), i, &io); if (got) *got = (ULONG)io.Information; return st;
}
/* CreateFileMapping plus grand que le fichier : Windows le rallonge pendant qu'il cree la section */
NTSTATUS nt_mapping(fk_file *f, ULONGLONG size)
{ extern PVOID fk_section; FILE_END_OF_FILE_INFORMATION e; IO_STATUS_BLOCK io; PIO_STACK_LOCATION s; NTSTATUS st; PIRP i = reqirp(f, IRP_MJ_SET_INFORMATION, 0, &s); e.EndOfFile.QuadPart = size; i->Flags |= IRP_PAGING_IO | IRP_SYNCHRONOUS_PAGING_IO; i->AssociatedIrp.SystemBuffer = &e;
  s->Parameters.SetFile.Length = sizeof e; s->Parameters.SetFile.FileInformationClass = FileEndOfFileInformation; fk_section = f->fo->SectionObjectPointer; st = run_irp(fsof(f->fo), i, &io); fk_section = 0; return st; }
/* FlushViewOfFile, et la premiere lecture d'un programme qu'on lance : Windows garde le verrou du fichier */
NTSTATUS nt_flushview(fk_file *f) { IO_STATUS_BLOCK io; PIRP t = top_irp; top_irp = 0; KeEnterCriticalRegion(); CcFlushCache(f->fo->SectionObjectPointer, 0, 0, &io); KeLeaveCriticalRegion(); if (top_irp) die("FlushViewOfFile : requete du dessus laissee"); top_irp = t; return io.Status; }
NTSTATUS nt_image(fk_file *f, void *b)
{ extern PVOID fk_section; IO_STATUS_BLOCK io; PIO_STACK_LOCATION s; NTSTATUS st; PERESOURCE q = ((PFSRTL_ADVANCED_FCB_HEADER)f->fo->FsContext)->Resource; PIRP i = reqirp(f, IRP_MJ_READ, 0, &s); s->Parameters.Read.Length = 4096; s->Parameters.Read.ByteOffset.QuadPart = 0; i->UserBuffer = b; i->Flags |= IRP_READ_OPERATION | IRP_NOCACHE | IRP_PAGING_IO | IRP_SYNCHRONOUS_PAGING_IO;
  KeEnterCriticalRegion(); ExAcquireResourceExclusiveLite(q, TRUE); fk_section = f->fo->SectionObjectPointer; st = run_irp(fsof(f->fo), i, &io); fk_section = 0; ExReleaseResourceLite(q); KeLeaveCriticalRegion(); return st; }
NTSTATUS nt_qinfo(fk_file *f, FILE_INFORMATION_CLASS c, void *b, ULONG n, ULONG *got) { return info(f, IRP_MJ_QUERY_INFORMATION, c, b, n, got, 0, 0); }
NTSTATUS nt_sinfo(fk_file *f, FILE_INFORMATION_CLASS c, void *b, ULONG n, PFILE_OBJECT t, BOOLEAN r) { return info(f, IRP_MJ_SET_INFORMATION, c, b, n, 0, t, r); }
NTSTATUS nt_qvol(fk_file *f, FS_INFORMATION_CLASS c, void *b, ULONG n, ULONG *got) { return info(f, IRP_MJ_QUERY_VOLUME_INFORMATION, c, b, n, got, 0, 0); }
NTSTATUS nt_pnp(fk_disk *d, UCHAR minor)
{ IO_STATUS_BLOCK io; PDEVICE_OBJECT v = d->dev->Vpb->DeviceObject; PIRP i; PIO_STACK_LOCATION s; if (!v) return 0; i = newirp(v->StackSize); s = IoGetNextIrpStackLocation(i); s->MajorFunction = IRP_MJ_PNP; s->MinorFunction = minor; i->IoStatus.Status = 0; return run_irp(v, i, &io); }
NTSTATUS nt_shutdown(void) { IO_STATUS_BLOCK io; PIRP i; BOOLEAN oom = fk_oom; fk_oom = FALSE; i = IoBuildSynchronousFsdRequest(IRP_MJ_SHUTDOWN, fsdev, 0, 0, 0, 0, &io); fk_oom = oom; return run_irp(fsdev, i, &io); }
NTSTATUS nt_flush(fk_file *f) { IO_STATUS_BLOCK io; PIO_STACK_LOCATION s; PIRP i = reqirp(f, IRP_MJ_FLUSH_BUFFERS, 0, &s); return run_irp(fsof(f->fo), i, &io); }
NTSTATUS fk_invalidate(fk_file *f)
{
    IO_STATUS_BLOCK io; HANDLE h = (HANDLE)f->fo; PIRP i = newirp(fsdev->StackSize); PIO_STACK_LOCATION s = IoGetNextIrpStackLocation(i); NTSTATUS st;
    s->MajorFunction = IRP_MJ_FILE_SYSTEM_CONTROL; s->MinorFunction = IRP_MN_USER_FS_REQUEST; s->Parameters.FileSystemControl.FsControlCode = FSCTL_INVALIDATE_VOLUMES; s->Parameters.FileSystemControl.InputBufferLength = sizeof h;
    i->AssociatedIrp.SystemBuffer = &h; KeEnterCriticalRegion(); st = run_irp(fsdev, i, &io); KeLeaveCriticalRegion(); return st;
}
NTSTATUS nt_fsctl(fk_file *f, ULONG code, void *in, ULONG il, void *ob, ULONG ol, ULONG *got)
{
    IO_STATUS_BLOCK io; PIO_STACK_LOCATION s; PIRP i = reqirp(f, IRP_MJ_FILE_SYSTEM_CONTROL, IRP_MN_USER_FS_REQUEST, &s); NTSTATUS st; void *sb = 0;
    s->Parameters.FileSystemControl.FsControlCode = code; s->Parameters.FileSystemControl.InputBufferLength = il; s->Parameters.FileSystemControl.OutputBufferLength = ol;
    if ((code & 3) == METHOD_NEITHER) { s->Parameters.FileSystemControl.Type3InputBuffer = in; i->UserBuffer = ob; } else { sb = fk_alloc(max(il, ol) + 8); if (in) memcpy(sb, in, il); i->AssociatedIrp.SystemBuffer = sb; }
    st = run_irp(fsof(f->fo), i, &io); if (sb) { if (ob && !NT_ERROR(st)) memcpy(ob, sb, io.Information); fk_free(sb); } if (got) *got = (ULONG)io.Information; return st;
}
/* renommage complet : dossier de destination ouvert avec SL_OPEN_TARGET_DIRECTORY, comme le gestionnaire d'E/S */
NTSTATUS nt_rename(fk_disk *d, fk_file *f, const char *np, BOOLEAN rep)
{
    fk_file t; NTSTATUS st; ULONG n = (ULONG)strlen(np), k; PFILE_RENAME_INFORMATION r;
    st = nt_open(d, np, FILE_WRITE_DATA | SYNCHRONIZE, FILE_OPEN, (ULONG)SL_OPEN_TARGET_DIRECTORY << 24, 0, &t); if (!NT_SUCCESS(st)) return st;
    r = fk_alloc(sizeof *r + n * 2); r->ReplaceIfExists = rep; r->FileNameLength = n * 2; for (k = 0; k < n; k++) r->FileName[k] = (UCHAR)np[k];
    st = nt_sinfo(f, FileRenameInformation, r, sizeof *r + n * 2, t.fo, rep); fk_free(r); nt_close(&t); return st;
}
