/* Faux Plug and Play, gestionnaire de montage, verrous de retrait et threads. Inclus par fakent.c. */
#include <wdmguid.h>
#include <mountdev.h>
#include <ioevent.h>
static BOOLEAN ueq(PCUNICODE_STRING a, const WCHAR *b) { UNICODE_STRING u; RtlInitUnicodeString(&u, b); return RtlEqualUnicodeString(a, &u, TRUE); }

/* noms de peripheriques */
static struct { WCHAR n[64]; PDEVICE_OBJECT d; } names[256];
static PDEVICE_OBJECT byname(PCUNICODE_STRING u) { int k; for (k = 0; k < 256; k++) if (names[k].d && ueq(u, names[k].n)) return names[k].d; return 0; }
static void setname(const WCHAR *w, ULONG bytes, PDEVICE_OBJECT d) { int k; for (k = 0; names[k].d; k++) ; if (bytes > 126) die("nom trop long"); memset(names[k].n, 0, 128); memcpy(names[k].n, w, bytes); names[k].d = d; }
PDEVICE_OBJECT fk_device(const WCHAR *n) { UNICODE_STRING u; RtlInitUnicodeString(&u, n); return byname(&u); }
static void unname(PDEVICE_OBJECT d) { int k; for (k = 0; k < 256; k++) if (names[k].d == d) names[k].d = 0; }
NTSTATUS NTAPI IoCreateSymbolicLink(PUNICODE_STRING a, PUNICODE_STRING b) { return 0; }
NTSTATUS NTAPI IoDeleteSymbolicLink(PUNICODE_STRING a) { return 0; }
#undef IoCreateDeviceSecure
NTSTATUS NTAPI WdmlibIoCreateDeviceSecure(PDRIVER_OBJECT dr, ULONG ext, PUNICODE_STRING n, DEVICE_TYPE t, ULONG ch, BOOLEAN x, PCUNICODE_STRING sddl, LPCGUID g, PDEVICE_OBJECT *o) { return IoCreateDevice(dr, ext, n, t, ch, x, o); }
UNICODE_STRING SDDL_DEVOBJ_SYS_ALL_ADM_ALL;
PDEVICE_OBJECT NTAPI IoGetAttachedDeviceReference(PDEVICE_OBJECT d) { ObfReferenceObject(d); return d; }
static NTSTATUS sendmm(PDEVICE_OBJECT d, ULONG code, void *ob, ULONG ol)
{ IO_STATUS_BLOCK io; KEVENT e; PIRP i; KeInitializeEvent(&e, NotificationEvent, FALSE); i = IoBuildDeviceIoControlRequest(code, d, 0, 0, ob, ol, FALSE, &e, &io); IofCallDriver(d, i); if (!e.Header.SignalState) die("ioctl de montage non termine"); return io.Status; }

/* gestionnaire de montage : pose les memes questions que le vrai */
fk_letter fk_letters[26]; static PDEVICE_OBJECT mmdev; static DRIVER_OBJECT mmdrv;
BOOLEAN fk_mm_auto, fk_mm_disabled; ULONG fk_mm_next; UCHAR fk_mm_id[2][512];
static void giveletter(PCUNICODE_STRING u) { ULONG k; for (k = 3; fk_letters[k].name[0]; k++) ; memcpy(fk_letters[k].name, u->Buffer, u->Length); fk_letters[k].name[u->Length / 2] = 0; }
static NTSTATUS NTAPI mm_dispatch(PDEVICE_OBJECT dev, PIRP i)
{
    PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(i); PMOUNTMGR_TARGET_NAME n = i->AssociatedIrp.SystemBuffer; NTSTATUS st = 0; ULONG k; UNICODE_STRING u; ULONG_PTR info = 0;
    if (s->MajorFunction == IRP_MJ_DEVICE_CONTROL) {
        if (s->Parameters.DeviceIoControl.IoControlCode == IOCTL_MOUNTMGR_QUERY_AUTO_MOUNT) { ((PMOUNTMGR_QUERY_AUTO_MOUNT)n)->CurrentState = fk_mm_disabled ? Disabled : Enabled; i->IoStatus.Status = 0; i->IoStatus.Information = sizeof(MOUNTMGR_QUERY_AUTO_MOUNT); IofCompleteRequest(i, 0); return 0; }
        if (s->Parameters.DeviceIoControl.IoControlCode == IOCTL_MOUNTMGR_QUERY_POINTS) {
            PMOUNTMGR_MOUNT_POINT p = (PVOID)n; PMOUNTMGR_MOUNT_POINTS o = (PVOID)n; if (p->SymbolicLinkNameLength || p->UniqueIdLength) die("QUERY_POINTS"); u.Length = u.MaximumLength = p->DeviceNameLength; u.Buffer = (PWCH)((PUCHAR)p + p->DeviceNameOffset);
            for (k = 0; k < 26 && !(fk_letters[k].name[0] && ueq(&u, fk_letters[k].name)); k++) ;
            memset(o, 0, sizeof *o); o->Size = sizeof *o; if (k < 26) { static WCHAR l[] = L"\\DosDevices\\A:"; l[12] = (WCHAR)('A' + k); o->NumberOfMountPoints = 1; o->MountPoints[0].SymbolicLinkNameOffset = sizeof *o; o->MountPoints[0].SymbolicLinkNameLength = 28; memcpy(o + 1, l, 28); o->Size += 28; }
            i->IoStatus.Status = 0; i->IoStatus.Information = o->Size; IofCompleteRequest(i, 0); return 0; }
        u.Length = u.MaximumLength = n->DeviceNameLength; u.Buffer = n->DeviceName;
        if (s->Parameters.DeviceIoControl.InputBufferLength < FIELD_OFFSET(MOUNTMGR_TARGET_NAME, DeviceName) + n->DeviceNameLength) die("nom tronque");
        for (k = 0; k < 26 && !(fk_letters[k].name[0] && ueq(&u, fk_letters[k].name)); k++) ;
        switch (s->Parameters.DeviceIoControl.IoControlCode) {
        case IOCTL_MOUNTMGR_VOLUME_ARRIVAL_NOTIFICATION: {
            PDEVICE_OBJECT d = byname(&u); union { MOUNTDEV_NAME n; UCHAR b[512]; } a; union { MOUNTDEV_UNIQUE_ID n; UCHAR b[512]; } q; UNICODE_STRING r; ULONG l;
            if (!d) { st = STATUS_OBJECT_NAME_NOT_FOUND; break; }
            if (sendmm(d, IOCTL_MOUNTDEV_QUERY_DEVICE_NAME, &a, sizeof(MOUNTDEV_NAME)) != STATUS_BUFFER_OVERFLOW) die("QUERY_DEVICE_NAME court");
            l = FIELD_OFFSET(MOUNTDEV_NAME, Name) + a.n.NameLength; if (sendmm(d, IOCTL_MOUNTDEV_QUERY_DEVICE_NAME, &a, l)) die("QUERY_DEVICE_NAME");
            r.Buffer = a.n.Name; r.Length = r.MaximumLength = a.n.NameLength; if (!RtlEqualUnicodeString(&r, &u, TRUE)) die("nom de volume different");
            if (sendmm(d, IOCTL_MOUNTDEV_QUERY_UNIQUE_ID, &q, sizeof(MOUNTDEV_UNIQUE_ID)) != STATUS_BUFFER_OVERFLOW) die("QUERY_UNIQUE_ID court");
            l = FIELD_OFFSET(MOUNTDEV_UNIQUE_ID, UniqueId) + q.n.UniqueIdLength; if (sendmm(d, IOCTL_MOUNTDEV_QUERY_UNIQUE_ID, &q, l)) die("QUERY_UNIQUE_ID"); memcpy(fk_mm_id[0], fk_mm_id[1], 512); memset(fk_mm_id[1], 0, 512); memcpy(fk_mm_id[1], q.n.UniqueId, q.n.UniqueIdLength); if (fk_mm_auto && !fk_mm_disabled) giveletter(&u);
            break; }
        case IOCTL_MOUNTMGR_NEXT_DRIVE_LETTER: {
            PMOUNTMGR_DRIVE_LETTER_INFORMATION o = (PVOID)n; fk_mm_next++;
            if (k == 26) { giveletter(&u); for (k = 0; !ueq(&u, fk_letters[k].name); k++) ; }
            o->DriveLetterWasAssigned = TRUE; o->CurrentDriveLetter = (UCHAR)('A' + k); info = sizeof *o; break; }
        case IOCTL_MOUNTMGR_VOLUME_REMOVAL_NOTIFICATION: if (k < 26) fk_letters[k].name[0] = 0; else st = STATUS_OBJECT_NAME_NOT_FOUND; break;
        default: st = STATUS_INVALID_DEVICE_REQUEST;
        }
    }
    i->IoStatus.Status = st; i->IoStatus.Information = info; IofCompleteRequest(i, 0); return st;
}

/* disques, et notifications */
static struct { PVOID cb, ctx; PFILE_OBJECT f; } notes[64]; static PDRIVER_NOTIFICATION_CALLBACK_ROUTINE arrcb; static PVOID arrctx; static WCHAR disknames[16][64]; static fk_disk *disks[16];
fk_disk *fk_raw; BOOLEAN fk_fve;
/* sous fk_fve, le filtre de BitLocker est sous chaque peripherique */
PDEVICE_OBJECT NTAPI IoGetLowerDeviceObject(PDEVICE_OBJECT d)
{
    static DRIVER_OBJECT dr; static PDEVICE_OBJECT f; if (!fk_fve || d == f) return 0;
    if (!f) { RtlInitUnicodeString(&dr.DriverName, L"\\Driver\\fvevol"); IoCreateDevice(&dr, 0, 0, FILE_DEVICE_DISK, 0, 0, &f); } ObfReferenceObject(f); return f;
}
NTSTATUS NTAPI IoGetDeviceObjectPointer(PUNICODE_STRING n, ACCESS_MASK a, PFILE_OBJECT *f, PDEVICE_OBJECT *d)
{
    PDEVICE_OBJECT o = 0; int k;
    if (!mmdev) { for (k = 0; k <= IRP_MJ_MAXIMUM_FUNCTION; k++) mmdrv.MajorFunction[k] = mm_dispatch; IoCreateDevice(&mmdrv, 0, 0, FILE_DEVICE_NETWORK, 0, 0, &mmdev); }
    if (ueq(n, L"\\Device\\MountPointManager")) o = mmdev;
    for (k = 0; k < 16; k++) if (disks[k] && ueq(n, disknames[k]) && !disks[k]->removed) o = disks[k]->dev;
    if (fk_raw && n->Length > 32 && !memcmp(n->Buffer, L"\\Device\\Harddisk", 32)) { if (!ueq(n, L"\\Device\\Harddisk7\\Partition0")) die("nom du disque"); o = fk_raw->dev; }
    if (!o) return STATUS_OBJECT_NAME_NOT_FOUND;
    *f = newobj(sizeof **f, 1, 'eliF'); (*f)->Type = 5; (*f)->DeviceObject = o; *d = o; return 0;
}
NTSTATUS NTAPI IoRegisterPlugPlayNotification(IO_NOTIFICATION_EVENT_CATEGORY c, ULONG fl, PVOID data, PDRIVER_OBJECT dr, PDRIVER_NOTIFICATION_CALLBACK_ROUTINE cb, PVOID ctx, PVOID *e)
{
    int k; if (c == EventCategoryDeviceInterfaceChange) { arrcb = cb; arrctx = ctx; for (k = 0; k < 16; k++) if (disks[k]) fk_arrival(disks[k], 0); *e = &arrcb; return 0; }
    for (k = 0; notes[k].cb; k++) ; notes[k].cb = cb; notes[k].ctx = ctx; notes[k].f = data; ObfReferenceObject(data); *e = &notes[k]; return 0;
}
NTSTATUS NTAPI IoUnregisterPlugPlayNotificationEx(PVOID e) { struct { PVOID cb, ctx; PFILE_OBJECT f; } *n = e; if (!n->cb) die("notification deja retiree"); n->cb = 0; ObfDereferenceObject(n->f); return 0; }
void fk_arrival(fk_disk *d, const WCHAR *name)
{
    DEVICE_INTERFACE_CHANGE_NOTIFICATION n; UNICODE_STRING u; int k;
    for (k = 0; k < 16 && disks[k] != d; k++) ; if (k == 16) { for (k = 0; disks[k]; k++) ; disks[k] = d; memset(disknames[k], 0, 128); for (int j = 0; name[j]; j++) disknames[k][j] = name[j]; }
    if (!arrcb) return; n.Version = 1; n.Size = sizeof n; n.Event = GUID_DEVICE_INTERFACE_ARRIVAL; n.InterfaceClassGuid = GUID_DEVINTERFACE_DISK; RtlInitUnicodeString(&u, disknames[k]); n.SymbolicLinkName = &u; arrcb(&n, arrctx);
}
ULONG fk_events;                                /* demandes de reparation */
ULONG fk_logged;  /* evenements 55 du journal Systeme */
NTSTATUS NTAPI ObQueryNameString(PVOID o, POBJECT_NAME_INFORMATION n, ULONG l, PULONG got)
{ ULONG k, b; for (k = 0; k < 256 && names[k].d != (PDEVICE_OBJECT)o; k++) ; memset(n, 0, sizeof *n); if (k == 256) { *got = sizeof *n; return 0; }
  for (b = 0; names[k].n[b]; b++) ; b *= 2; *got = sizeof *n + b + 2; if (l < *got) return STATUS_INFO_LENGTH_MISMATCH;
  n->Name.Buffer = (PWCH)(n + 1); n->Name.Length = (USHORT)b; n->Name.MaximumLength = (USHORT)(b + 2); memcpy(n + 1, names[k].n, b + 2); return 0; }
static UCHAR fk_entry[512]; static UCHAR fk_entrysize;
PVOID NTAPI IoAllocateErrorLogEntry(PVOID o, UCHAR size) { if (!o || size > ERROR_LOG_MAXIMUM_SIZE) die("evenement trop long"); memset(fk_entry, 0xA5, sizeof fk_entry); fk_entrysize = size; return fk_entry; }
/* 55, volume abime : le nom du volume ; 50, ecriture perdue : le nom du volume et un chemin */
ULONG fk_sized, fk_lost50, fk_lostfiles; WCHAR fk_lostname[128];
VOID NTAPI IoWriteErrorLogEntry(PVOID e)
{ PIO_ERROR_LOG_PACKET p = e; ULONG k, n; const WCHAR *s = (const WCHAR *)((PUCHAR)e + p->StringOffset); BOOLEAN lost = (ULONG)p->ErrorCode == 0x80040032; UNICODE_STRING u;
  if (((ULONG)p->ErrorCode & ~1u) == 0x60040064) { fk_sized++; return; }     /* 100 et 101 : changement de taille */
  if ((!lost && (ULONG)p->ErrorCode != 0xC0040037) || p->NumberOfStrings != 1 || p->DumpDataSize) die("evenement %x", p->ErrorCode);
  RtlInitUnicodeString(&u, s); if ((PUCHAR)s + u.Length + 2 != fk_entry + fk_entrysize) die("nom de l'evenement mal termine");
  for (k = 0; k < 26; k++) if (fk_letters[k].name[0]) { for (n = 0; fk_letters[k].name[n] && fk_letters[k].name[n] == s[n]; n++) ; if (!fk_letters[k].name[n] && (lost ? s[n] == '\\' : !s[n])) break; }
  if (k == 26) die("evenement : volume inconnu, %.*S", u.Length / 2, s); if (lost) { fk_lost50++; if (s[u.Length / 2 - 1] != '\\') fk_lostfiles++; memcpy(fk_lostname, s, u.Length + 2); } else fk_logged++; }
NTSTATUS NTAPI IoReportTargetDeviceChangeAsynchronous(PDEVICE_OBJECT p, PVOID n, PDEVICE_CHANGE_COMPLETE_CALLBACK cb, PVOID ctx)
{ PTARGET_DEVICE_CUSTOM_NOTIFICATION c = n; int k; for (k = 0; k < 16 && !(disks[k] && disks[k]->dev == p); k++) ; if (k == 16) return STATUS_INVALID_DEVICE_REQUEST;
  /* toujours GUID_IO_MEDIA_REMOVAL puis GUID_IO_MEDIA_ARRIVAL, jamais avec un verrou */
  if (c->Event.Data1 != (fk_events & 1 ? 0xd07433c0 : 0xd07433c1) || c->FileObject || c->NameBufferOffset != -1 || c->Version != 1 || c->Size != sizeof *c) die("evenement inattendu"); fk_events++; return STATUS_PENDING; }
/* 0 : demande de retrait, 1 : annulation, 2 : retrait fait */
NTSTATUS fk_removal(fk_disk *d, int what)
{
    TARGET_DEVICE_REMOVAL_NOTIFICATION n; int k; NTSTATUS st = 0; memset(&n, 0, sizeof n); n.Version = 1; n.Size = sizeof n; n.Event = what == 0 ? GUID_TARGET_DEVICE_QUERY_REMOVE : what == 1 ? GUID_TARGET_DEVICE_REMOVE_CANCELLED : what == 3 ? GUID_IO_DISK_LAYOUT_CHANGE : what == 4 ? GUID_IO_MEDIA_ARRIVAL : GUID_TARGET_DEVICE_REMOVE_COMPLETE;
    for (k = 0; k < 64; k++) if (notes[k].cb && notes[k].f->DeviceObject == d->dev) { NTSTATUS r = ((PDRIVER_NOTIFICATION_CALLBACK_ROUTINE)notes[k].cb)(&n, notes[k].ctx); if (!NT_SUCCESS(r)) st = r; }
    if (what == 2) for (k = 0; k < 16; k++) if (disks[k] == d) disks[k] = 0;
    return st;
}
NTSTATUS NTAPI IoGetDeviceInterfaces(const GUID *g, PDEVICE_OBJECT p, ULONG fl, PZZWSTR *l)
{ PWCH w = palloc(16 * 128 + 4, 'tsiL'); int k, n = 0, j; for (k = 0; k < 16; k++) if (disks[k]) { for (j = 0; disknames[k][j]; j++) w[n++] = disknames[k][j]; w[n++] = 0; } w[n] = 0; *l = w; return 0; }

/* verrous de retrait : Common.RemoveEvent inutilise, on compte dans Common.IoCount */
/* EX_RUNDOWN_REF : deux par demande en cours, 1 quand la fin est attendue, comme dans Windows */
VOID FASTCALL ExInitializeRundownProtection(PEX_RUNDOWN_REF r) { r->Count = 0; }
VOID FASTCALL ExReInitializeRundownProtection(PEX_RUNDOWN_REF r) { if (r->Count != 1) die("protection reprise sans avoir ete terminee"); r->Count = 0; }
BOOLEAN FASTCALL ExAcquireRundownProtection(PEX_RUNDOWN_REF r) { if (r->Count & 1) return FALSE; r->Count += 2; return TRUE; }
VOID FASTCALL ExReleaseRundownProtection(PEX_RUNDOWN_REF r) { if (r->Count < 2) die("protection rendue en trop"); r->Count -= 2; }
VOID FASTCALL ExWaitForRundownProtectionRelease(PEX_RUNDOWN_REF r) { if (r->Count & 1) die("protection deja terminee"); if (r->Count) fk_pump(); if (r->Count) die("entrees-sorties en cours pendant le retrait"); r->Count = 1; }

/* threads : fibres */
__declspec(dllimport) PVOID __stdcall ConvertThreadToFiber(PVOID); __declspec(dllimport) PVOID __stdcall CreateFiber(SIZE_T, void (__stdcall *)(PVOID), PVOID); __declspec(dllimport) void __stdcall SwitchToFiber(PVOID); __declspec(dllimport) void __stdcall DeleteFiber(PVOID);
typedef struct { DISPATCHER_HEADER h; PVOID fib; PKSTART_ROUTINE r; PVOID c; } fth;
static fth *th[16], *cur; static PVOID mainfib, deadfib;
static void __stdcall fibmain(PVOID p) { fth *t = p; t->r(t->c); die("thread termine sans PsTerminateSystemThread"); }
static BOOLEAN inthread(void) { return cur != 0; }
static void leave(void) { PIRP t = top_irp; int a = APC_COUNT; cur = 0; SwitchToFiber(mainfib); top_irp = t; APC_COUNT = a; }
static void runthreads(void) { int k; if (cur) return; for (k = 0; k < 16; k++) if (th[k] && !th[k]->h.SignalState) { PIRP t = top_irp; int a = APC_COUNT; cur = th[k]; top_irp = 0; APC_COUNT = 0; SwitchToFiber(cur->fib); if (deadfib) { DeleteFiber(deadfib); deadfib = 0; } top_irp = t; APC_COUNT = a; } }
/* f dans un autre thread, qui fait aussi le travail differe ; fk_leave, dans ce thread : les autres continuent */
static void NTAPI aside(PVOID f) { ((void (*)(void))f)(); PsTerminateSystemThread(0); }
void fk_aside(void (*f)(void)) { HANDLE h; pumpin = TRUE; PsCreateSystemThread(&h, 0, 0, 0, 0, aside, (PVOID)f); ObfDereferenceObject((PVOID)h); runthreads(); }
void fk_leave(void) { leave(); }
NTSTATUS NTAPI PsCreateSystemThread(PHANDLE h, ULONG a, POBJECT_ATTRIBUTES o, HANDLE p, PCLIENT_ID c, PKSTART_ROUTINE r, PVOID x)
{ int k; fth *t = newobj(sizeof *t, 4, 'erhT'); if (!mainfib) mainfib = ConvertThreadToFiber(0); for (k = 0; th[k]; k++) ; th[k] = t; ObfReferenceObject(t); t->r = r; t->c = x; t->fib = CreateFiber(1 << 20, fibmain, t); *h = (HANDLE)t; return 0; }
NTSTATUS NTAPI PsTerminateSystemThread(NTSTATUS s) { int k; for (k = 0; k < 16; k++) if (th[k] == cur) th[k] = 0; cur->h.SignalState = 1; deadfib = cur->fib; ObfDereferenceObject(cur); leave(); return 0; }
#undef KeInitializeSemaphore
VOID NTAPI KeInitializeSemaphore(PRKSEMAPHORE s, LONG c, LONG l) { memset(s, 0, sizeof *s); s->Header.Type = 5; s->Header.SignalState = c; s->Limit = l; }
LONG NTAPI KeReleaseSemaphore(PRKSEMAPHORE s, KPRIORITY i, LONG a, BOOLEAN w) { LONG o = s->Header.SignalState; s->Header.SignalState += a; return o; }
PLIST_ENTRY NTAPI ExInterlockedInsertTailList(PLIST_ENTRY h, PLIST_ENTRY e, PKSPIN_LOCK l) { PLIST_ENTRY o = IsListEmpty(h) ? 0 : h->Blink; InsertTailList(h, e); return o; }
PLIST_ENTRY NTAPI ExInterlockedRemoveHeadList(PLIST_ENTRY h, PKSPIN_LOCK l) { return IsListEmpty(h) ? 0 : RemoveHeadList(h); }

/* registre et fichier du journal ; un seul journal pour les deux drivers dans ces essais */
ULONG fk_journal_level = 1, fk_journal_size, fk_journal_writes, fk_journal_renames; CHAR *fk_journal; BOOLEAN fk_journal_fail; static UCHAR logtoken; static BOOLEAN logdir; static PKBUGCHECK_REASON_CALLBACK_RECORD crashrec;
#define LT ((HANDLE)&logtoken)
#undef RtlQueryRegistryValues
NTSTATUS NTAPI RtlQueryRegistryValues(ULONG r, PCWSTR p, PRTL_QUERY_REGISTRY_TABLE q, PVOID c, PVOID e) { if (q[0].Name[0] == L'J' && !q[0].Name[7]) *(ULONG *)q[0].EntryContext = fk_journal_level; return 0; }
BOOLEAN NTAPI KeRegisterBugCheckReasonCallback(PKBUGCHECK_REASON_CALLBACK_RECORD r, PKBUGCHECK_REASON_CALLBACK_ROUTINE f, KBUGCHECK_CALLBACK_REASON w, PUCHAR n) { r->CallbackRoutine = f; crashrec = r; return TRUE; }
BOOLEAN NTAPI KeDeregisterBugCheckReasonCallback(PKBUGCHECK_REASON_CALLBACK_RECORD r) { crashrec = 0; return TRUE; }
ULONG fk_crash_data(PVOID *p) { KBUGCHECK_SECONDARY_DUMP_DATA d; memset(&d, 0, sizeof d); d.MaximumAllowed = 1 << 20; if (!crashrec) return 0; crashrec->CallbackRoutine(KbCallbackSecondaryDumpData, crashrec, &d, sizeof d); *p = d.OutBuffer; return d.OutBufferLength; }
NTSTATUS NTAPI ZwSetInformationFile(HANDLE h, PIO_STATUS_BLOCK io, PVOID b, ULONG n, FILE_INFORMATION_CLASS c) { if (h != LT || c != FileRenameInformation) die("ZwSetInformationFile"); fk_journal_size = 0; fk_journal_renames++; return 0; }

/* un seul fichier : l'image */
UCHAR *fk_file_data; ULONGLONG fk_file_size; ULONG fk_file_flushes; int fk_file_open; static UCHAR filetoken;
#define FT ((HANDLE)&filetoken)
/* fichiers d'un volume, ouverts par le driver lui-meme */
fk_disk *fk_disk_by_path; void (*fk_between)(void); static struct { fk_file f; } zw[8];
static fk_file *zwf(HANDLE h) { int k; for (k = 0; k < 8; k++) if (h && zw[k].f.fo == h) return &zw[k].f; return 0; }
NTSTATUS NTAPI ZwFsControlFile(HANDLE h, HANDLE e, PIO_APC_ROUTINE r, PVOID c, PIO_STATUS_BLOCK io, ULONG code, PVOID in, ULONG il, PVOID ob, ULONG ol)
{ ULONG got = 0; BOOLEAN u = fk_user; if (!zwf(h)) die("ZwFsControlFile"); fk_user = FALSE; if (fk_locked_resources()) die("ZwFsControlFile avec des verrous"); if (code == FSCTL_MOVE_FILE && fk_between) fk_between(); io->Status = nt_fsctl(zwf(h), code, in, il, ob, ol, &got); io->Information = got; fk_user = u; return io->Status; }
NTSTATUS NTAPI ZwQueryDirectoryFile(HANDLE h, HANDLE e, PIO_APC_ROUTINE r, PVOID c, PIO_STATUS_BLOCK io, PVOID b, ULONG n, FILE_INFORMATION_CLASS k, BOOLEAN one, PUNICODE_STRING pat, BOOLEAN first)
{ PIO_STACK_LOCATION s; PIRP i; fk_file *f = zwf(h); if (!f || pat) die("ZwQueryDirectoryFile"); i = reqirp(f, IRP_MJ_DIRECTORY_CONTROL, IRP_MN_QUERY_DIRECTORY, &s); s->Parameters.QueryDirectory.Length = n; s->Parameters.QueryDirectory.FileInformationClass = k; if (first) s->Flags = SL_RESTART_SCAN; i->UserBuffer = b; return run_irp(fsof(f->fo), i, io); }
NTSTATUS NTAPI ZwCreateFile(PHANDLE h, ACCESS_MASK a, POBJECT_ATTRIBUTES o, PIO_STATUS_BLOCK io, PLARGE_INTEGER al, ULONG at, ULONG sh, ULONG d, ULONG op, PVOID ea, ULONG el)
{
    if (fk_disk_by_path && (!o->ObjectName->Length || (o->ObjectName->Buffer[0] == '\\' && !ueq(o->ObjectName, L"\\SystemRoot\\Logs\\FATX") && !ueq(o->ObjectName, L"\\SystemRoot\\Logs\\FATX\\fatxfsd.log")))) { char t[1200]; ULONG k, n = o->ObjectName->Length / 2; NTSTATUS st; if (!(o->Attributes & OBJ_KERNEL_HANDLE)) die("descripteur visible du programme"); for (k = 0; k < n; k++) t[k] = (char)o->ObjectName->Buffer[k]; t[n] = 0; for (k = 0; k < 8 && zw[k].f.fo; k++) ; if (k == 8) die("trop de fichiers"); st = nt_open(fk_disk_by_path, t, a, d, op, 0, &zw[k].f); *h = zw[k].f.fo; io->Status = st; return st; }
    if (ueq(o->ObjectName, L"\\SystemRoot\\Logs\\FATX")) { logdir = TRUE; *h = LT; return 0; }
    if (ueq(o->ObjectName, L"\\SystemRoot\\Logs\\FATX\\fatxfsd.log")) { if (fk_journal_fail) return STATUS_DEVICE_NOT_READY; if (!logdir) return STATUS_OBJECT_PATH_NOT_FOUND; if (a & FILE_WRITE_DATA || !(op & FILE_WRITE_THROUGH)) die("ouverture du journal"); if (!fk_journal) fk_journal = fk_alloc(4 << 20); *h = LT; return 0; }
    if (!fk_file_data || !ueq(o->ObjectName, L"\\??\\C:\\xbox.img")) return STATUS_OBJECT_NAME_NOT_FOUND; *h = FT; fk_file_open++; return 0; }
NTSTATUS NTAPI ZwClose(HANDLE h) { if (h == LT) return 0; if (zwf(h)) { nt_close(zwf(h)); return 0; } if (h == FT) fk_file_open--; else ObfDereferenceObject(h); return 0; }
static NTSTATUS frw(PLARGE_INTEGER o, PVOID b, ULONG n, PIO_STATUS_BLOCK io, int w)
{ if ((o->QuadPart | n) & 511) die("acces non aligne au fichier image"); if (o->QuadPart + n > (LONGLONG)fk_file_size) return STATUS_END_OF_FILE; if (w) memcpy(fk_file_data + o->QuadPart, b, n); else memcpy(b, fk_file_data + o->QuadPart, n); io->Status = 0; io->Information = n; return 0; }
NTSTATUS NTAPI ZwReadFile(HANDLE h, HANDLE e, PIO_APC_ROUTINE r, PVOID c, PIO_STATUS_BLOCK io, PVOID b, ULONG n, PLARGE_INTEGER o, PULONG k) { return frw(o, b, n, io, 0); }
NTSTATUS NTAPI ZwWriteFile(HANDLE h, HANDLE e, PIO_APC_ROUTINE r, PVOID c, PIO_STATUS_BLOCK io, PVOID b, ULONG n, PLARGE_INTEGER o, PULONG k)
{ if (h == LT) { if (fk_journal_size + n > 4 << 20) die("journal trop grand"); memcpy(fk_journal + fk_journal_size, b, n); fk_journal_size += n; fk_journal_writes++; io->Status = 0; io->Information = n; return 0; } return frw(o, b, n, io, 1); }
NTSTATUS NTAPI ZwFlushBuffersFile(HANDLE h, PIO_STATUS_BLOCK io) { fk_file_flushes++; io->Status = 0; io->Information = 0; return 0; }
NTSTATUS NTAPI ZwQueryInformationFile(HANDLE h, PIO_STATUS_BLOCK io, PVOID b, ULONG n, FILE_INFORMATION_CLASS c) { PFILE_STANDARD_INFORMATION s = b; if (c != FileStandardInformation) die("ZwQueryInformationFile"); memset(s, 0, sizeof *s); if (h == LT) { s->EndOfFile.QuadPart = fk_journal_size; return 0; } s->EndOfFile.QuadPart = fk_file_size; return 0; }
PVOID NTAPI MmGetSystemRoutineAddress(PUNICODE_STRING n) { return 0; }
HANDLE NTAPI PsGetCurrentThreadId(VOID) { return (HANDLE)(ULONG_PTR)(cur ? 0x200 : 0x100); }
/* un volume de Windows a un nom : sans lui, le driver n'ecrit pas d'evenement */
void fk_named(fk_disk *d, BOOLEAN on) { static const WCHAR w[] = L"\\Device\\HarddiskVolume77"; if (on) { setname(w, sizeof w - 2, d->dev); memcpy(fk_letters[25].name, w, sizeof w); } else { unname(d->dev); fk_letters[25].name[0] = 0; } }
