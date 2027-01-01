#include <stdarg.h>
#include "fakent.h"
__declspec(dllimport) HANDLE __stdcall GetStdHandle(ULONG);
__declspec(dllimport) int __stdcall WriteFile(HANDLE, const void *, ULONG, ULONG *, void *);
__declspec(dllimport) void __stdcall ExitProcess(unsigned);
__declspec(dllimport) void *__stdcall VirtualAlloc(void *, SIZE_T, ULONG, ULONG);
__declspec(dllimport) int __stdcall VirtualFree(void *, SIZE_T, ULONG);
__declspec(dllimport) void *__stdcall AddVectoredExceptionHandler(ULONG, LONG (__stdcall *)(PEXCEPTION_POINTERS));
__declspec(dllimport) void __stdcall GetSystemTimeAsFileTime(PLARGE_INTEGER);
extern int _vsnprintf(char *, size_t, const char *, va_list);
extern PVOID NTAPI RtlAllocateHeap(PVOID, ULONG, SIZE_T);
extern PSLIST_ENTRY __stdcall RtlInterlockedPushEntrySList(PSLIST_HEADER, PSLIST_ENTRY);
extern PSLIST_ENTRY __stdcall RtlInterlockedPopEntrySList(PSLIST_HEADER);
extern void __stdcall RtlInitializeSListHead(PSLIST_HEADER);
extern __declspec(noreturn) void NTAPI RtlRaiseStatus(NTSTATUS);

static __forceinline void gsq(ULONG o, ULONG64 v) { __asm__ __volatile__("movq %0, %%gs:(%1)" :: "r"(v), "r"((ULONG64)o) : "memory"); }
PDRIVER_OBJECT fk_driver; BOOLEAN fk_trace;
static UCHAR thread_obj[4096], process_obj[4096];
#define APC_COUNT (*(int *)(thread_obj + 0x800))
static PIRP top_irp;

/* ---------- sortie, memoire ---------- */
void out(const char *fmt, ...)
{
    static char b[4096]; va_list a; ULONG w; int n;
    va_start(a, fmt); n = _vsnprintf(b, sizeof b - 1, fmt, a); va_end(a);
    if (n < 0) n = (int)strlen(b);
    WriteFile(GetStdHandle((ULONG)-11), b, (ULONG)n, &w, 0);
}
void (*fk_ondie)(void);
void die(const char *fmt, ...)
{
    static char b[2048]; va_list a;
    va_start(a, fmt); _vsnprintf(b, sizeof b - 1, fmt, a); va_end(a);
    out("ARRET : %s\n", b); if (fk_ondie) fk_ondie(); __debugbreak(); ExitProcess(3);
    for (;;) ;
}
typedef struct blk { struct blk *n, *p; SIZE_T size; ULONG tag, magic; } blk;
static blk pool = { &pool, &pool, 0, 0, 0 };
#define HEAP (*(PVOID *)(__readgsqword(0x60) + 0x30))
/* GARDE : comme le « special pool » du verificateur de Windows, chaque bloc finit contre une page interdite, et ses
 * pages sont retirees a la liberation. Dans tous les cas, un bloc libere ne doit plus contenir de ressource, de
 * minuteur arme ni de travail en attente (arrets C4/D2, C4/C7 et C4/90 du verificateur). */
static void still_used(UCHAR *p, SIZE_T n);
static void *palloc(SIZE_T n, ULONG tag)
{
    SIZE_T r = (n + 15) & ~(SIZE_T)15; blk *b; ULONG i;
#ifdef GARDE
    SIZE_T t = (r + sizeof *b + 4095) & ~(SIZE_T)4095; UCHAR *m = VirtualAlloc(0, t + 4096, 0x2000, 1);
    if (!m || !VirtualAlloc(m, t, 0x1000, 4)) die("memoire");
    b = (blk *)(m + t - r) - 1;
#else
    b = RtlAllocateHeap(HEAP, 0, r + sizeof *b + 16);
    if (!b) die("memoire");
    r += 16;
#endif
    b->size = n; b->tag = tag; b->magic = 0x4b4f4f4b;
    memset(b + 1, 0xCD, n); for (i = (ULONG)n; i < r; i++) ((UCHAR *)(b + 1))[i] = 0xAB;
    b->n = pool.n; b->p = &pool; pool.n->p = b; pool.n = b;
    return b + 1;
}
static void pfree(void *p)
{
    blk *b = (blk *)p - 1; SIZE_T i, r;
    if (b->magic != 0x4b4f4f4b) die("liberation d'un bloc invalide %p", p);
    r = (b->size + 15) & ~(SIZE_T)15;
#ifndef GARDE
    r += 16;
#endif
    for (i = b->size; i < r; i++) if (((UCHAR *)p)[i] != 0xAB) die("debordement d'un bloc de %u octets, etiquette %.4s", (ULONG)b->size, (char *)&b->tag);
    still_used(p, b->size);
    b->n->p = b->p; b->p->n = b->n; b->magic = 0xDEADDEAD;
    memset(p, 0xDD, b->size);
#ifdef GARDE
    { UCHAR *m = (UCHAR *)((ULONG_PTR)b & ~(ULONG_PTR)4095); VirtualFree(m, (SIZE_T)((UCHAR *)p + r - m), 0x4000); }
#else
    RtlFreeHeap(HEAP, 0, b);
#endif
}
void *fk_alloc(SIZE_T n) { void *p = palloc(n, 'tseT'); memset(p, 0, n); return p; }
void fk_free(void *p) { pfree(p); }
ULONG fk_leaks(void)
{
    ULONG n = 0; blk *b;
    for (b = pool.n; b != &pool; b = b->n) if (b->tag != 'tseT') { if (n < 20) out("  bloc restant : %u octets, etiquette %.4s\n", (ULONG)b->size, (char *)&b->tag); n++; }
    return n;
}
/* compte par etiquette, sans rien afficher ; avec show, ce qui a change depuis l'appel sans show */
ULONG fk_blocks(ULONG *bytes, BOOLEAN show)
{
    static struct { ULONG tag, n, z; } t[400]; static ULONG nt; ULONG n = 0, i; blk *b; static struct { ULONG tag, n, z; } u[400]; ULONG nu = 0; *bytes = 0;
    for (b = pool.n; b != &pool; b = b->n) if (b->tag != 'tseT') { n++; *bytes += (ULONG)b->size; for (i = 0; i < nu && u[i].tag != b->tag; i++) ; if (i == nu) { if (nu == 400) die("trop d'etiquettes"); nu++; u[i].tag = b->tag; u[i].n = u[i].z = 0; } u[i].n++; u[i].z += (ULONG)b->size; }
    if (show) for (i = 0; i < nu; i++) { ULONG k, a = 0; for (k = 0; k < nt; k++) if (t[k].tag == u[i].tag) a = t[k].n; if (a != u[i].n) out("    %.4s : %u blocs puis %u\n", (char *)&u[i].tag, a, u[i].n); }
    else { memcpy(t, u, sizeof t); nt = nu; }
    return n;
}
extern char __ImageBase; USHORT NTAPI RtlCaptureStackBackTrace(ULONG, ULONG, PVOID *, PULONG); static ULONG pile(ULONG *to, ULONG max) { PVOID f[62]; ULONG i, k = 0, n = RtlCaptureStackBackTrace(1, 62, f, 0); for (i = 0; i < n && k < max; i++) { ULONG64 d = (ULONG64)f[i] - (ULONG64)&__ImageBase; if (d < 0x1000000) to[k++] = (ULONG)d; } return k; }
static ULONG oompile[40], oomn; BOOLEAN fk_oom; ULONG fk_oom_back; ULONG fk_oom_at, fk_oom_len, fk_oom_n, fk_oom_denied;
int fk_noroom(int raise)
{
    ULONG n; if (!fk_oom) return 0; n = fk_oom_n++; if (n < fk_oom_at || n - fk_oom_at >= fk_oom_len) return 0;
    fk_oom_denied++; if (fk_oom_denied == 1) oomn = pile(oompile, 40); if (raise) ExRaiseStatus(STATUS_INSUFFICIENT_RESOURCES); return 1;
}
void fk_oom_pile(void) { ULONG k; out("PILE"); for (k = 0; k < oomn; k++) out(" %x", oompile[k]); out("\n"); }   /* d'ou venait la premiere demande refusee */
PVOID NTAPI ExAllocatePoolWithTag(POOL_TYPE t, SIZE_T n, ULONG tag) { return fk_noroom(t & POOL_RAISE_IF_ALLOCATION_FAILURE) ? 0 : palloc(n, tag); }
PVOID NTAPI ExAllocatePoolWithQuotaTag(POOL_TYPE t, SIZE_T n, ULONG tag) { return fk_noroom(!(t & POOL_QUOTA_FAIL_INSTEAD_OF_RAISE)) ? 0 : palloc(n, tag); }
VOID NTAPI ExFreePoolWithTag(PVOID p, ULONG tag) { pfree(p); }
#undef ExFreePool
VOID NTAPI ExFreePool(PVOID p) { pfree(p); }

/* Celui de Wine 9 ne rend pas le code de l'exception au bloc __except (GetExceptionCode). */
#undef RtlUnwindEx
__declspec(dllimport) void __stdcall RtlUnwindEx(PVOID, PVOID, PEXCEPTION_RECORD, PVOID, PCONTEXT, PVOID);
typedef struct { ULONG n; struct { ULONG begin, end, handler, target; } r[1]; } scopes;
typedef struct { ULONG64 pc, base; PVOID fe; ULONG64 frame, target; PCONTEXT ctx; PVOID lh; scopes *t; PVOID hist; ULONG i, fill; } dctx;
EXCEPTION_DISPOSITION __C_specific_handler(PEXCEPTION_RECORD rec, void *frame, PCONTEXT c, struct _DISPATCHER_CONTEXT *dd)
{
    dctx *d = (dctx *)dd; ULONG pc = (ULONG)(d->pc - d->base), tg = (ULONG)(d->target - d->base), i; EXCEPTION_POINTERS ep = { rec, c };
    for (i = d->i; i < d->t->n; i++) {
        ULONG h = d->t->r[i].handler, t = d->t->r[i].target; LONG v;
        if (pc < d->t->r[i].begin || pc >= d->t->r[i].end) continue;
        if (!(rec->ExceptionFlags & 0x66)) {
            if (!t) continue;
            v = h == 1 ? 1 : ((LONG (*)(PEXCEPTION_POINTERS, void *))(d->base + h))(&ep, frame);
            if (v < 0) return 0;
            if (v > 0) RtlUnwindEx(frame, (PVOID)(d->base + t), rec, (PVOID)(ULONG_PTR)rec->ExceptionCode, d->ctx, d->hist);
        } else {
            if ((rec->ExceptionFlags & 0x20) && tg >= d->t->r[i].begin && tg < d->t->r[i].end && !t) return 1;
            if (t) { if ((rec->ExceptionFlags & 0x20) && tg == t) return 1; continue; }
            d->i = i + 1; ((void (*)(BOOLEAN, void *))(d->base + h))(TRUE, frame);
        }
    }
    return 1;
}

/* ---------- divers ---------- */
VOID NTAPI KeBugCheckEx(ULONG c, ULONG_PTR a, ULONG_PTR b, ULONG_PTR d, ULONG_PTR e) { die("KeBugCheckEx %08x %p %p %p %p", c, a, b, d, e); }
VOID NTAPI RtlAssert(PVOID a, PVOID f, ULONG l, PSTR m) { die("ASSERT %s, %s:%u", a, f, l); }
ULONG __cdecl DbgPrint(PCSTR f, ...) { static char b[1024]; va_list a; if (!fk_trace && f[0] != '#') return 0; va_start(a, f); _vsnprintf(b, sizeof b - 1, f, a); va_end(a); out("%s", b); return 0; }   /* # : mise au point */
ULONG __cdecl DbgPrintEx(ULONG a, ULONG b, PCSTR f, ...) { return 0; }
#undef ExRaiseStatus
extern char __ImageBase;
static void stack(ULONG64 *sp, int max)
{ int k, n = 0; for (k = 0; k < 6000 && n < max && (ULONG64)(sp + k) < __readgsqword(8); k++) { ULONG64 d = sp[k] - (ULONG64)&__ImageBase; if (d > 0x1000 && d < 0xa0000) { out(" %x", (ULONG)d); n++; } } out("\n"); }
VOID NTAPI ExRaiseStatus(NTSTATUS s) { if (fk_trace) { out("  [exception %08x] ", s); { ULONG f[40], k, n = pile(f, 40); for (k = 0; k < n; k++) out(" %x", f[k]); out("\n"); } } RtlRaiseStatus(s); }
VOID NTAPI KeEnterCriticalRegion(VOID) { APC_COUNT++; }
VOID NTAPI KeLeaveCriticalRegion(VOID) { if (--APC_COUNT < 0) die("KeLeaveCriticalRegion en trop"); }
BOOLEAN NTAPI KeAreAllApcsDisabled(VOID) { return FALSE; }   /* seulement dans une region gardee */
BOOLEAN NTAPI KeAreApcsDisabled(VOID) { return APC_COUNT > 0; }
#undef KeGetCurrentIrql
KIRQL NTAPI KeGetCurrentIrql(VOID) { return 0; }
LARGE_INTEGER NTAPI KeQueryPerformanceCounter(PLARGE_INTEGER f) { LARGE_INTEGER l; l.QuadPart = __rdtsc(); if (f) f->QuadPart = 1000000; return l; }
#undef KeInitializeSpinLock
VOID NTAPI KeInitializeSpinLock(PKSPIN_LOCK l) { *l = 0; }
KIRQL NTAPI KeAcquireSpinLockRaiseToDpc(PKSPIN_LOCK l) { if (*l) die("verrou deja pris"); *l = 1; return 0; }
#undef KeReleaseSpinLock
VOID NTAPI KeReleaseSpinLock(PKSPIN_LOCK l, KIRQL k) { if (!*l) die("verrou non pris"); *l = 0; }
VOID FASTCALL ExAcquireFastMutexUnsafe(PFAST_MUTEX m) { if (m->Count != 1) die("fast mutex deja pris"); m->Count = 0; }
VOID FASTCALL ExReleaseFastMutexUnsafe(PFAST_MUTEX m) { if (m->Count != 0) die("fast mutex non pris"); m->Count = 1; }
ULONG NTAPI ExInterlockedAddUlong(PULONG a, ULONG i, PKSPIN_LOCK l) { ULONG o = *a; *a += i; return o; }
USHORT NTAPI ExQueryDepthSList(PSLIST_HEADER h) { return 0xffff; }
#undef InitializeSListHead
VOID NTAPI InitializeSListHead(PSLIST_HEADER h) { RtlInitializeSListHead(h); }
PSLIST_ENTRY NTAPI ExpInterlockedPushEntrySList(PSLIST_HEADER h, PSLIST_ENTRY e) { return RtlInterlockedPushEntrySList(h, e); }
PSLIST_ENTRY NTAPI ExpInterlockedPopEntrySList(PSLIST_HEADER h) { return RtlInterlockedPopEntrySList(h); }
static PVOID NTAPI la_alloc(POOL_TYPE t, SIZE_T n, ULONG tag) { return fk_noroom(t & POOL_RAISE_IF_ALLOCATION_FAILURE) ? 0 : palloc(n, tag); }
static VOID NTAPI la_free(PVOID p) { pfree(p); }
VOID NTAPI ExInitializeNPagedLookasideList(PNPAGED_LOOKASIDE_LIST l, PALLOCATE_FUNCTION a, PFREE_FUNCTION f, ULONG fl, SIZE_T n, ULONG tag, USHORT d)
{ memset(l, 0, sizeof *l); l->L.Size = (ULONG)n; l->L.Tag = tag; l->L.Type = NonPagedPoolNx | fl; l->L.Allocate = la_alloc; l->L.Free = la_free; l->L.Depth = 4; RtlInitializeSListHead(&l->L.ListHead); }
VOID NTAPI ExDeleteNPagedLookasideList(PNPAGED_LOOKASIDE_LIST l) { }
VOID NTAPI ExSystemTimeToLocalTime(PLARGE_INTEGER a, PLARGE_INTEGER b) { b->QuadPart = a->QuadPart + 36000000000LL; }   /* UTC+1 */
VOID NTAPI ExLocalTimeToSystemTime(PLARGE_INTEGER a, PLARGE_INTEGER b) { b->QuadPart = a->QuadPart - 36000000000LL; }
ULONG NTAPI KeQueryActiveProcessorCount(PKAFFINITY a) { return 1; }
MM_SYSTEMSIZE NTAPI MmQuerySystemSize(VOID) { return MmLargeSystem; }
BOOLEAN NTAPI PsIsDiskCountersEnabled(VOID) { return FALSE; }
VOID NTAPI PsUpdateDiskCounters(PEPROCESS p, ULONG64 a, ULONG64 b, ULONG c, ULONG d, ULONG e) { }
VOID NTAPI FsRtlUpdateDiskCounters(ULONG64 a, ULONG64 b) { }
PEPROCESS NTAPI PsGetThreadProcess(PETHREAD t) { return (PEPROCESS)process_obj; }
#undef PsGetCurrentProcess
PEPROCESS NTAPI IoGetCurrentProcess(VOID) { return (PEPROCESS)process_obj; }
PEPROCESS NTAPI IoGetRequestorProcess(PIRP i) { return (PEPROCESS)process_obj; }
BOOLEAN fk_user, fk_defragsvc; static POBJECT_TYPE thtype; POBJECT_TYPE *PsThreadType = &thtype;
PACCESS_TOKEN NTAPI PsReferencePrimaryToken(PEPROCESS p) { return (PACCESS_TOKEN)p; }
VOID NTAPI PsDereferencePrimaryToken(PACCESS_TOKEN t) { }
NTSTATUS NTAPI SeQueryInformationToken(PACCESS_TOKEN t, TOKEN_INFORMATION_CLASS c, PVOID *o)
{
    static const struct { UCHAR r, n, a[6]; ULONG s[6]; } sid = { 1, 6, { 0, 0, 0, 0, 0, 5 }, { 80, 654447679, 1163530548, 981569129, 3608673666, 3128964045 } };
    PTOKEN_GROUPS g = palloc(sizeof *g + sizeof sid, 'nkoT'); if (c != TokenGroups) die("jeton"); g->GroupCount = 1; g->Groups[0].Sid = g + 1; memcpy(g + 1, &sid, sizeof sid); if (!fk_defragsvc) ((ULONG *)(g + 1))[3]++; *o = g; return 0; }
const WCHAR *fk_program = L"\\Device\\HarddiskVolume3\\Windows\\explorer.exe";
NTSTATUS NTAPI SeLocateProcessImageName(PEPROCESS p, PUNICODE_STRING *n)
{ ULONG l = 0; while (fk_program[l]) l++; *n = palloc(sizeof **n + l * 2, 'nmI '); (*n)->Length = (*n)->MaximumLength = (USHORT)(l * 2); (*n)->Buffer = (PWSTR)(*n + 1); memcpy((*n)->Buffer, fk_program, l * 2); return 0; }
BOOLEAN NTAPI IoIsSystemThread(PETHREAD t) { return TRUE; }
VOID NTAPI IoGetStackLimits(PULONG_PTR a, PULONG_PTR b) { *a = __readgsqword(0x10); *b = __readgsqword(8); }
NTSTATUS NTAPI KeExpandKernelStackAndCalloutEx(PEXPAND_STACK_CALLOUT f, PVOID p, SIZE_T n, BOOLEAN w, PVOID c) { f(p); return 0; }
VOID NTAPI ProbeForRead(const volatile VOID *p, SIZE_T n, ULONG a) { }
VOID NTAPI ProbeForWrite(volatile VOID *p, SIZE_T n, ULONG a) { }
VOID NTAPI KeFlushIoBuffers(PMDL m, BOOLEAN r, BOOLEAN d) { }

/* ---------- travail differe, minuteries, attentes ---------- */
typedef struct work { struct work *n; PWORK_QUEUE_ITEM q; PIO_WORKITEM_ROUTINE r; PVOID c; PDEVICE_OBJECT d; } work;
static work *wq; static PKTIMER timers[4096]; static ULONG ntimers;
static void addwork(PWORK_QUEUE_ITEM q, PIO_WORKITEM_ROUTINE r, PVOID c, PDEVICE_OBJECT d) { work *n = fk_alloc(sizeof *n), **p = &wq; n->q = q; n->r = r; n->c = c; n->d = d; while (*p) p = &(*p)->n; *p = n; }
VOID NTAPI ExQueueWorkItem(PWORK_QUEUE_ITEM i, WORK_QUEUE_TYPE t) { addwork(i, 0, 0, 0); }
PIO_WORKITEM NTAPI IoAllocateWorkItem(PDEVICE_OBJECT d) { PDEVICE_OBJECT *p = palloc(64, 'krWI'); *p = d; return (PIO_WORKITEM)p; }
VOID NTAPI IoFreeWorkItem(PIO_WORKITEM w) { pfree(w); }
VOID NTAPI IoQueueWorkItem(PIO_WORKITEM i, PIO_WORKITEM_ROUTINE r, WORK_QUEUE_TYPE t, PVOID c) { addwork(0, r, c, *(PDEVICE_OBJECT *)i); }
static void runthreads(void); static BOOLEAN inthread(void); static void leave(void);
static BOOLEAN pumpin;   /* un thread de l'essai fait lui-meme le travail differe */
void fk_pump(void)
{
    if (inthread() && !pumpin) return;
    runthreads();
    while (wq) {
        work w = *wq; PIRP t = top_irp; void *f = wq; wq = w.n; fk_free(f); top_irp = 0;
        if (w.q) w.q->WorkerRoutine(w.q->Parameter); else w.r(w.d, w.c);
        if (top_irp) die("Irp de premier niveau non remis a zero"); top_irp = t; runthreads();
    }
}
VOID NTAPI KeInitializeDpc(PRKDPC d, PKDEFERRED_ROUTINE r, PVOID c) { memset(d, 0, sizeof *d); d->DeferredRoutine = r; d->DeferredContext = c; }
BOOLEAN NTAPI KeRemoveQueueDpc(PRKDPC d) { return FALSE; }
VOID NTAPI KeInitializeTimer(PKTIMER t) { memset(t, 0, sizeof *t); }
BOOLEAN NTAPI KeCancelTimer(PKTIMER t) { ULONG i; for (i = 0; i < ntimers; i++) if (timers[i] == t) { timers[i] = timers[--ntimers]; return TRUE; } return FALSE; }
VOID NTAPI KeFlushQueuedDpcs(VOID) { }
BOOLEAN NTAPI KeSetTimer(PKTIMER t, LARGE_INTEGER d, PKDPC k) { BOOLEAN r = KeCancelTimer(t); t->Dpc = k; if (ntimers == 4096) die("trop de minuteries"); timers[ntimers++] = t; return r; }
static ULONG64 clock_frozen; static ULONG64 clock_skew; ULONG fk_slow;      /* millisecondes que prend chaque ecriture du disque */ void fk_freeze(ULONG64 t) { clock_frozen = t; clock_skew = 0; }   /* l'heure ne bouge plus seule ; clock_skew : le temps passe avant que les minuteries sonnent */
void fk_timers(void) { clock_skew += 100000000; ULONG n = ntimers; while (n-- && ntimers) { PKTIMER t = timers[0]; KeCancelTimer(t); if (t->Dpc) t->Dpc->DeferredRoutine(t->Dpc, t->Dpc->DeferredContext, 0, 0); } fk_pump(); }
#undef KeInitializeEvent
VOID NTAPI KeInitializeEvent(PRKEVENT e, EVENT_TYPE t, BOOLEAN s) { memset(e, 0, sizeof *e); e->Header.Type = (UCHAR)t; e->Header.SignalState = s; }
#undef KeClearEvent
VOID NTAPI KeClearEvent(PRKEVENT e) { e->Header.SignalState = 0; }
LONG NTAPI KeReadStateEvent(PRKEVENT e) { return e->Header.SignalState; }
LONG NTAPI KeSetEvent(PRKEVENT e, KPRIORITY i, BOOLEAN w) { LONG o = e->Header.SignalState; e->Header.SignalState = 1; return o; }
NTSTATUS NTAPI KeWaitForSingleObject(PVOID o, KWAIT_REASON r, KPROCESSOR_MODE m, BOOLEAN a, PLARGE_INTEGER t)
{
    PRKEVENT e = o;
    while (!e->Header.SignalState && inthread()) leave();
    if (e->Header.Type == 5) { e->Header.SignalState--; return 0; }
    if (!e->Header.SignalState) fk_pump();
    if (!e->Header.SignalState) { if (t) return STATUS_TIMEOUT; die("attente sans fin (interblocage)"); }
    if (e->Header.Type == SynchronizationEvent) e->Header.SignalState = 0;
    return 0;
}
NTSTATUS NTAPI KeDelayExecutionThread(KPROCESSOR_MODE m, BOOLEAN a, PLARGE_INTEGER t) { if (fk_retient) { fk_dodo++; clock_skew -= t->QuadPart; return 0; } if (!fk_oom) { fk_pump(); return 0; } clock_skew -= t->QuadPart; if (fk_oom_back && !--fk_oom_back) fk_oom = FALSE; return 0; }

/* ---------- ressources : un seul thread, on verifie l'equilibre ---------- */
/* ActiveEntries = nombre de prises, Flag & 1 = exclusif */
static PERESOURCE res[4096]; static ULONG nres;
NTSTATUS NTAPI ExInitializeResourceLite(PERESOURCE r) { memset(r, 0, sizeof *r); if (nres < 4096) res[nres++] = r; return 0; }
NTSTATUS NTAPI ExDeleteResourceLite(PERESOURCE r) { ULONG i; /* fastfat detruit des ressources qu'il tient en exclusif (FatVerifyVolume) : Windows l'accepte */ if (r->ActiveEntries && !(r->Flag & 1)) die("ressource %p detruite alors qu'elle est partagee", r); for (i = 0; i < nres; i++) if (res[i] == r) { res[i] = res[--nres]; break; } return 0; }
static void still_used(UCHAR *p, SIZE_T n)
{
    ULONG i;
    for (i = 0; i < nres; i++) if ((UCHAR *)res[i] >= p && (UCHAR *)res[i] < p + n) die("bloc %p de %u octets libere avec une ressource, position %x", p, (ULONG)n, (ULONG)((UCHAR *)res[i] - p));
    for (i = 0; i < ntimers; i++) if ((UCHAR *)timers[i] >= p && (UCHAR *)timers[i] < p + n) die("bloc %p de %u octets libere avec un minuteur arme, position %x", p, (ULONG)n, (ULONG)((UCHAR *)timers[i] - p));
}
ULONG fk_locked_resources(void) { ULONG i, n = 0; for (i = 0; i < nres; i++) if (res[i]->ActiveEntries) n++; return n; }
#undef ExAcquireResourceExclusiveLite
BOOLEAN NTAPI ExAcquireResourceExclusiveLite(PERESOURCE r, BOOLEAN w)
{ if (r->ActiveEntries && !(r->Flag & 1)) { if (w) die("interblocage : exclusif demande avec un acces partage, ressource %p", r); return FALSE; } r->Flag |= 1; r->ActiveEntries++; return TRUE; }
#undef ExAcquireResourceSharedLite
BOOLEAN NTAPI ExAcquireResourceSharedLite(PERESOURCE r, BOOLEAN w) { r->ActiveEntries++; return TRUE; }
BOOLEAN NTAPI ExAcquireSharedWaitForExclusive(PERESOURCE r, BOOLEAN w) { r->ActiveEntries++; return TRUE; }
BOOLEAN NTAPI ExAcquireSharedStarveExclusive(PERESOURCE r, BOOLEAN w) { r->ActiveEntries++; return TRUE; }
VOID FASTCALL ExReleaseResourceLite(PERESOURCE r) { if (!r->ActiveEntries) die("ressource liberee sans etre prise"); if (!--r->ActiveEntries) r->Flag &= ~1; }
VOID NTAPI ExReleaseResourceForThreadLite(PERESOURCE r, ERESOURCE_THREAD t) { ExReleaseResourceLite(r); }
VOID NTAPI ExSetResourceOwnerPointer(PERESOURCE r, PVOID o) { }
VOID NTAPI ExConvertExclusiveToSharedLite(PERESOURCE r) { r->Flag &= ~1; }
BOOLEAN NTAPI ExIsResourceAcquiredExclusiveLite(PERESOURCE r) { return r->ActiveEntries && (r->Flag & 1); }
ULONG NTAPI ExIsResourceAcquiredSharedLite(PERESOURCE r) { return r->ActiveEntries; }
ULONG NTAPI ExGetExclusiveWaiterCount(PERESOURCE r) { return 0; }
ULONG NTAPI ExGetSharedWaiterCount(PERESOURCE r) { return 0; }

/* ---------- arbres : sans reequilibrage ---------- */
static PRTL_SPLAY_LINKS root_of(PRTL_SPLAY_LINKS l) { while (l->Parent != l) l = l->Parent; return l; }
PRTL_SPLAY_LINKS NTAPI RtlSplay(PRTL_SPLAY_LINKS l) { return root_of(l); }
static void relink(PRTL_SPLAY_LINKS o, PRTL_SPLAY_LINKS n)
{
    if (o->Parent == o) { if (n) n->Parent = n; }
    else { if (o->Parent->LeftChild == o) o->Parent->LeftChild = n; else o->Parent->RightChild = n; if (n) n->Parent = o->Parent; }
}
PRTL_SPLAY_LINKS NTAPI RtlDelete(PRTL_SPLAY_LINKS l)
{
    PRTL_SPLAY_LINKS s, up = l->Parent == l ? 0 : l->Parent;
    if (!l->LeftChild || !l->RightChild) {
        s = l->LeftChild ? l->LeftChild : l->RightChild; relink(l, s);
        return up ? root_of(up) : s;
    }
    for (s = l->RightChild; s->LeftChild; s = s->LeftChild) ;
    if (s != l->RightChild) { relink(s, s->RightChild); s->RightChild = l->RightChild; s->RightChild->Parent = s; }
    s->LeftChild = l->LeftChild; s->LeftChild->Parent = s; relink(l, s);
    return root_of(s);
}

/* ---------- Mcb ---------- */
typedef struct { LONGLONG v, l, n; } run;            /* l = -1 : trou */
typedef struct { run *r; ULONG n, cap; } mcb;
static mcb *M(PLARGE_MCB m) { return *(mcb **)m; }
static void mins(mcb *m, ULONG i, run x)
{
    if (m->n == m->cap) { run *q = palloc((m->cap = m->cap * 2 + 8) * sizeof *q, 'bcM '); memcpy(q, m->r, m->n * sizeof *q); if (m->r) pfree(m->r); m->r = q; }
    memmove(m->r + i + 1, m->r + i, (m->n - i) * sizeof x); m->r[i] = x; m->n++;
}
static void mdel(mcb *m, ULONG i) { memmove(m->r + i, m->r + i + 1, (m->n - i - 1) * sizeof *m->r); m->n--; }
VOID NTAPI FsRtlInitializeLargeMcb(PLARGE_MCB p, POOL_TYPE t) { mcb *m; fk_noroom(1); m = palloc(sizeof *m, 'bcM '); memset(m, 0, sizeof *m); *(mcb **)p = m; }
VOID NTAPI FsRtlUninitializeLargeMcb(PLARGE_MCB p) { mcb *m = M(p); if (m->r) pfree(m->r); pfree(m); *(mcb **)p = 0; }
/* comme Windows : ne demande de la memoire que pour couper un morceau en deux */
static void mrem(PLARGE_MCB p, LONGLONG v, LONGLONG n)
{
    mcb *m = M(p); ULONG i; LONGLONG e = v + n;
    for (i = 0; i < m->n; ) {
        run x = m->r[i]; LONGLONG xe = x.v + x.n;
        if (xe <= v || x.v >= e) { i++; continue; }
        mdel(m, i);
        if (x.v < v) { run a = x; a.n = v - x.v; mins(m, i++, a); }
        if (xe > e) { run a = x; a.v = e; a.l = x.l + (e - x.v); a.n = xe - e; mins(m, i++, a); }
    }
}
VOID NTAPI FsRtlRemoveLargeMcbEntry(PLARGE_MCB p, LONGLONG v, LONGLONG n) { mcb *m = M(p); ULONG i; for (i = 0; i < m->n; i++) if (m->r[i].v < v && m->r[i].v + m->r[i].n > v + n) fk_noroom(1); mrem(p, v, n); }
VOID NTAPI FsRtlTruncateLargeMcb(PLARGE_MCB p, LONGLONG v) { mrem(p, v, 0x7fffffffffffffffLL - v); }
BOOLEAN NTAPI FsRtlAddLargeMcbEntry(PLARGE_MCB p, LONGLONG v, LONGLONG l, LONGLONG n)
{
    mcb *m = M(p); ULONG i; run x; LONGLONG e = v + n;
    for (i = 0; i < m->n; i++) { run y = m->r[i]; if (y.v < e && y.v + y.n > v && y.l - y.v != l - v) return FALSE; }
    /* un nouveau morceau peut demander de la place ; jamais les premiers, que Windows reserve d'avance */
    for (i = 0; i < m->n; i++) { run y = m->r[i]; if (y.v <= e && y.v + y.n >= v && y.l - y.v == l - v) break; } if (i == m->n && m->n > 1) fk_noroom(1);
    x.v = v; x.l = l; x.n = n;
    for (i = 0; i < m->n; i++) { run y = m->r[i]; if (y.v < e && y.v + y.n > v) { if (y.v < x.v) { x.l -= x.v - y.v; x.n += x.v - y.v; x.v = y.v; } if (y.v + y.n > x.v + x.n) x.n = y.v + y.n - x.v; } }
    mrem(p, x.v, x.n);
    for (i = 0; i < m->n && m->r[i].v < x.v; i++) ;
    mins(m, i, x);
    if (i + 1 < m->n && m->r[i + 1].v == x.v + x.n && m->r[i + 1].l == x.l + x.n) { m->r[i].n += m->r[i + 1].n; mdel(m, i + 1); }
    if (i && m->r[i - 1].v + m->r[i - 1].n == x.v && m->r[i - 1].l + m->r[i - 1].n == x.l) { m->r[i - 1].n += m->r[i].n; mdel(m, i); }
    return TRUE;
}
/* suite de segments, trous compris */
static BOOLEAN mseg(mcb *m, ULONG want, LONGLONG at, run *o, ULONG *idx)
{
    ULONG i, k = 0; LONGLONG v = 0;
    for (i = 0; i < m->n; i++) {
        if (m->r[i].v > v) { run h; h.v = v; h.l = -1; h.n = m->r[i].v - v; if (k == want || (at >= h.v && at < h.v + h.n)) { *o = h; *idx = k; return TRUE; } k++; }
        if (k == want || (at >= m->r[i].v && at < m->r[i].v + m->r[i].n)) { *o = m->r[i]; *idx = k; return TRUE; }
        k++; v = m->r[i].v + m->r[i].n;
    }
    *idx = k; return FALSE;
}
BOOLEAN NTAPI FsRtlLookupLargeMcbEntry(PLARGE_MCB p, LONGLONG v, PLONGLONG l, PLONGLONG n, PLONGLONG sl, PLONGLONG sn, PULONG idx)
{ run o; ULONG k; if (!mseg(M(p), (ULONG)-1, v, &o, &k)) return FALSE; if (l) *l = o.l == -1 ? -1 : o.l + (v - o.v); if (n) *n = o.n - (v - o.v); if (sl) *sl = o.l; if (sn) *sn = o.n; if (idx) *idx = k; return TRUE; }
BOOLEAN NTAPI FsRtlGetNextLargeMcbEntry(PLARGE_MCB p, ULONG i, PLONGLONG v, PLONGLONG l, PLONGLONG n)
{ run o; ULONG k; if (!mseg(M(p), i, -1, &o, &k)) return FALSE; *v = o.v; *l = o.l; *n = o.n; return TRUE; }
ULONG NTAPI FsRtlNumberOfRunsInLargeMcb(PLARGE_MCB p) { run o; ULONG k; mseg(M(p), (ULONG)-1, -1, &o, &k); return k; }
BOOLEAN NTAPI FsRtlLookupLastLargeMcbEntryAndIndex(PLARGE_MCB p, PLONGLONG v, PLONGLONG l, PULONG idx)
{ mcb *m = M(p); run o; if (!m->n) return FALSE; o = m->r[m->n - 1]; *v = o.v + o.n - 1; *l = o.l + o.n - 1; if (idx) *idx = FsRtlNumberOfRunsInLargeMcb(p) - 1; return TRUE; }

/* ---------- FsRtl : verrous d'opportunite, verrous de plages, notifications ---------- */
NTSTATUS NTAPI FsRtlCheckOplock(POPLOCK o, PIRP i, PVOID c, POPLOCK_WAIT_COMPLETE_ROUTINE w, POPLOCK_FS_PREPOST_IRP p) { return 0; }
NTSTATUS NTAPI FsRtlCheckOplockEx(POPLOCK o, PIRP i, ULONG f, PVOID c, POPLOCK_WAIT_COMPLETE_ROUTINE w, POPLOCK_FS_PREPOST_IRP p) { return 0; }
BOOLEAN NTAPI FsRtlCurrentBatchOplock(POPLOCK o) { return FALSE; }
BOOLEAN NTAPI FsRtlCurrentOplockH(POPLOCK o) { return FALSE; }
VOID NTAPI FsRtlInitializeOplock(POPLOCK o) { }
VOID NTAPI FsRtlUninitializeOplock(POPLOCK o) { }
NTSTATUS NTAPI FsRtlOplockBreakH(POPLOCK o, PIRP i, ULONG f, PVOID c, POPLOCK_WAIT_COMPLETE_ROUTINE w, POPLOCK_FS_PREPOST_IRP p) { return 0; }
NTSTATUS NTAPI FsRtlOplockFsctrl(POPLOCK o, PIRP i, ULONG n) { return STATUS_OPLOCK_NOT_GRANTED; }
BOOLEAN NTAPI FsRtlOplockIsFastIoPossible(POPLOCK o) { return TRUE; }
BOOLEAN NTAPI FsRtlOplockIsSharedRequest(PIRP i) { return FALSE; }
BOOLEAN NTAPI FsRtlCheckLockForOplockRequest(PFILE_LOCK l, PLARGE_INTEGER a) { return TRUE; }
VOID NTAPI FsRtlInitializeFileLock(PFILE_LOCK l, PCOMPLETE_LOCK_IRP_ROUTINE c, PUNLOCK_ROUTINE u) { memset(l, 0, sizeof *l); }
VOID NTAPI FsRtlUninitializeFileLock(PFILE_LOCK l) { }
BOOLEAN NTAPI FsRtlAreThereWaitingFileLocks(PFILE_LOCK l) { return FALSE; }
BOOLEAN NTAPI FsRtlCheckLockForReadAccess(PFILE_LOCK l, PIRP i) { return TRUE; }
BOOLEAN NTAPI FsRtlCheckLockForWriteAccess(PFILE_LOCK l, PIRP i) { return TRUE; }
BOOLEAN NTAPI FsRtlFastCheckLockForRead(PFILE_LOCK l, PLARGE_INTEGER a, PLARGE_INTEGER b, ULONG k, PFILE_OBJECT f, PVOID p) { return TRUE; }
BOOLEAN NTAPI FsRtlFastCheckLockForWrite(PFILE_LOCK l, PLARGE_INTEGER a, PLARGE_INTEGER b, ULONG k, PVOID f, PVOID p) { return TRUE; }
NTSTATUS NTAPI FsRtlFastUnlockAll(PFILE_LOCK l, PFILE_OBJECT f, PEPROCESS p, PVOID c) { return 0; }
NTSTATUS NTAPI FsRtlFastUnlockAllByKey(PFILE_LOCK l, PFILE_OBJECT f, PEPROCESS p, ULONG k, PVOID c) { return 0; }
NTSTATUS NTAPI FsRtlFastUnlockSingle(PFILE_LOCK l, PFILE_OBJECT f, LARGE_INTEGER UNALIGNED *a, PLARGE_INTEGER b, PEPROCESS p, ULONG k, PVOID c, BOOLEAN x) { return 0; }
BOOLEAN NTAPI FsRtlPrivateLock(PFILE_LOCK l, PFILE_OBJECT f, PLARGE_INTEGER a, PLARGE_INTEGER b, PEPROCESS p, ULONG k, BOOLEAN x, BOOLEAN y, PIO_STATUS_BLOCK i, PIRP r, PVOID c, BOOLEAN z) { return FALSE; }
NTSTATUS NTAPI FsRtlProcessFileLock(PFILE_LOCK l, PIRP i, PVOID c) { i->IoStatus.Status = 0; IofCompleteRequest(i, 0); return 0; }
VOID NTAPI FsRtlNotifyInitializeSync(PNOTIFY_SYNC *s) { *s = 0; }
VOID NTAPI FsRtlNotifyUninitializeSync(PNOTIFY_SYNC *s) { }
VOID NTAPI FsRtlNotifyCleanup(PNOTIFY_SYNC s, PLIST_ENTRY l, PVOID c) { }
VOID NTAPI FsRtlNotifyFullChangeDirectory(PNOTIFY_SYNC s, PLIST_ENTRY l, PVOID c, PSTRING n, BOOLEAN w, BOOLEAN i, ULONG f, PIRP r, PCHECK_FOR_TRAVERSE_ACCESS t, PSECURITY_SUBJECT_CONTEXT x) { if (r) die("notification non geree"); }
VOID NTAPI FsRtlNotifyFullReportChange(PNOTIFY_SYNC s, PLIST_ENTRY l, PSTRING n, USHORT o, PSTRING a, PSTRING b, ULONG f, ULONG act, PVOID c)
{ if (fk_trace) out("  [notification %u %.*S]\n", act, n->Length / 2, (WCHAR *)n->Buffer); }
NTSTATUS NTAPI FsRtlNotifyVolumeEvent(PFILE_OBJECT f, ULONG e) { return 0; }
VOID NTAPI FsRtlInitializeTunnelCache(PTUNNEL t) { }
VOID NTAPI FsRtlDeleteTunnelCache(PTUNNEL t) { }
VOID NTAPI FsRtlDeleteKeyFromTunnelCache(PTUNNEL t, ULONGLONG k) { }
VOID NTAPI FsRtlAddToTunnelCache(PTUNNEL t, ULONGLONG k, PUNICODE_STRING a, PUNICODE_STRING b, BOOLEAN s, ULONG n, PVOID d) { }
BOOLEAN NTAPI FsRtlFindInTunnelCache(PTUNNEL t, ULONGLONG k, PUNICODE_STRING n, PUNICODE_STRING a, PUNICODE_STRING b, PULONG len, PVOID d) { return FALSE; }
NTSTATUS NTAPI FsRtlRegisterFileSystemFilterCallbacks(PDRIVER_OBJECT d, PFS_FILTER_CALLBACKS c) { return 0; }
VOID NTAPI FsRtlTeardownPerStreamContexts(PFSRTL_ADVANCED_FCB_HEADER h) { }
VOID NTAPI FsRtlDismountComplete(PDEVICE_OBJECT d, NTSTATUS s) { }
BOOLEAN NTAPI FsRtlAreVolumeStartupApplicationsComplete(VOID) { return TRUE; }
NTSTATUS NTAPI FsRtlBalanceReads(PDEVICE_OBJECT d) { return STATUS_INVALID_DEVICE_REQUEST; }
BOOLEAN NTAPI FsRtlIsNtstatusExpected(NTSTATUS s) { return s != STATUS_ACCESS_VIOLATION && s != STATUS_DATATYPE_MISALIGNMENT && s != STATUS_ILLEGAL_INSTRUCTION && s != STATUS_INSTRUCTION_MISALIGNMENT; }
NTSTATUS NTAPI FsRtlNormalizeNtstatus(NTSTATUS s, NTSTATUS g) { return FsRtlIsNtstatusExpected(s) ? s : g; }
BOOLEAN NTAPI FsRtlIsTotalDeviceFailure(NTSTATUS s) { return s == STATUS_NO_SUCH_DEVICE || s == STATUS_DEVICE_NOT_CONNECTED || s == STATUS_DEVICE_OFF_LINE; }
VOID NTAPI FsRtlPostStackOverflow(PVOID c, PKEVENT e, PFSRTL_STACK_OVERFLOW_ROUTINE r) { r(c, e); }
VOID NTAPI FsRtlPostPagingFileStackOverflow(PVOID c, PKEVENT e, PFSRTL_STACK_OVERFLOW_ROUTINE r) { r(c, e); }
NTSTATUS NTAPI FsRtlGetSectorSizeInformation(PDEVICE_OBJECT d, PFILE_FS_SECTOR_SIZE_INFORMATION i)
{ memset(i, 0, sizeof *i); i->LogicalBytesPerSector = i->PhysicalBytesPerSectorForAtomicity = i->PhysicalBytesPerSectorForPerformance = i->FileSystemEffectivePhysicalBytesPerSectorForAtomicity = d->SectorSize; return 0; }

/* noms */
static UCHAR legal[128]; static const UCHAR *legal_ptr = legal;
#pragma comment(linker, "/alternatename:FsRtlLegalAnsiCharacterArray=fk_legal")
const UCHAR **fk_legal = &legal_ptr;   /* comme dans un pilote : adresse de la variable du noyau */
static const char *findc(const char *s, int c) { for (; *s; s++) if (*s == (char)c) return s; return 0; }
VOID NTAPI FsRtlDissectName(UNICODE_STRING p, PUNICODE_STRING f, PUNICODE_STRING r)
{
    ULONG n = p.Length / 2, i = 0, s;
    memset(f, 0, sizeof *f); memset(r, 0, sizeof *r); if (!n) return;
    if (p.Buffer[0] == '\\') i = 1;
    for (s = i; i < n && p.Buffer[i] != '\\'; i++) ;
    f->Buffer = p.Buffer + s; f->Length = f->MaximumLength = (USHORT)((i - s) * 2);
    if (i < n) { r->Buffer = p.Buffer + i + 1; r->Length = r->MaximumLength = (USHORT)((n - i - 1) * 2); }
}
BOOLEAN NTAPI FsRtlDoesNameContainWildCards(PUNICODE_STRING n) { ULONG i; for (i = 0; i < n->Length / 2u; i++) if (n->Buffer[i] < 128 && findc("*?<>\"", n->Buffer[i])) return TRUE; return FALSE; }
static BOOLEAN wmatch(const WCHAR *e, ULONG en, const WCHAR *n, ULONG nn)
{
    if (!en) return !nn;
    if (*e == '*' || *e == '<') { ULONG i; for (i = 0; i <= nn; i++) if (wmatch(e + 1, en - 1, n + i, nn - i)) return TRUE; return FALSE; }
    if (*e == '"') return nn ? (*n == '.' && wmatch(e + 1, en - 1, n + 1, nn - 1)) : wmatch(e + 1, en - 1, n, 0);
    if (*e == '>' && !nn) return wmatch(e + 1, en - 1, n, 0);
    return nn && (*e == '?' || *e == '>' || *e == *n) && wmatch(e + 1, en - 1, n + 1, nn - 1);
}
BOOLEAN NTAPI FsRtlIsNameInExpression(PUNICODE_STRING e, PUNICODE_STRING n, BOOLEAN i, PWCH t)
{
    WCHAR b[260]; ULONG k; if (!i) return wmatch(e->Buffer, e->Length / 2, n->Buffer, n->Length / 2);
    for (k = 0; k < n->Length / 2u; k++) b[k] = RtlUpcaseUnicodeChar(n->Buffer[k]);
    return wmatch(e->Buffer, e->Length / 2, b, n->Length / 2);
}
NTSTATUS NTAPI RtlAppendUnicodeStringToString(PUNICODE_STRING d, PCUNICODE_STRING s) { if (d->Length + s->Length > d->MaximumLength) return STATUS_BUFFER_TOO_SMALL; memcpy((PUCHAR)d->Buffer + d->Length, s->Buffer, s->Length); d->Length += s->Length; return 0; }
NTSTATUS NTAPI RtlAppendUnicodeToString(PUNICODE_STRING d, PCWSTR s) { UNICODE_STRING u; RtlInitUnicodeString(&u, s); return RtlAppendUnicodeStringToString(d, &u); }
NTSTATUS NTAPI RtlIntegerToUnicodeString(ULONG v, ULONG base, PUNICODE_STRING d) { WCHAR t[12]; ULONG n = 12; do { t[--n] = (WCHAR)('0' + v % base); v /= base; } while (v); if ((12 - n) * 2 > d->MaximumLength) return STATUS_BUFFER_OVERFLOW; d->Length = (USHORT)((12 - n) * 2); memcpy(d->Buffer, t + n, d->Length); return 0; }
BOOLEAN NTAPI FsRtlAreNamesEqual(PCUNICODE_STRING a, PCUNICODE_STRING b, BOOLEAN i, PCWCH t) { return RtlEqualUnicodeString(a, b, i); }

/* ---------- securite, partage ---------- */
PSE_EXPORTS SeExports; static SE_EXPORTS se_exports;
BOOLEAN NTAPI SeAccessCheck(PSECURITY_DESCRIPTOR s, PSECURITY_SUBJECT_CONTEXT c, BOOLEAN l, ACCESS_MASK d, ACCESS_MASK p, PPRIVILEGE_SET *ps, PGENERIC_MAPPING g, KPROCESSOR_MODE m, PACCESS_MASK ga, PNTSTATUS st) { *ga = d | p; *st = 0; if (ps) *ps = 0; return TRUE; }
NTSTATUS NTAPI SeFilterToken(PACCESS_TOKEN t, ULONG f, PTOKEN_GROUPS a, PTOKEN_PRIVILEGES b, PTOKEN_GROUPS c, PACCESS_TOKEN *o) { return STATUS_NOT_SUPPORTED; }
VOID NTAPI SeLockSubjectContext(PSECURITY_SUBJECT_CONTEXT c) { }
VOID NTAPI SeUnlockSubjectContext(PSECURITY_SUBJECT_CONTEXT c) { }
VOID NTAPI SeReleaseSubjectContext(PSECURITY_SUBJECT_CONTEXT c) { }
BOOLEAN fk_noprivilege, fk_noadmin;
BOOLEAN NTAPI SePrivilegeCheck(PPRIVILEGE_SET p, PSECURITY_SUBJECT_CONTEXT c, KPROCESSOR_MODE m) { return !fk_noprivilege; }
BOOLEAN NTAPI SeTokenIsAdmin(PACCESS_TOKEN t) { return !fk_noadmin; }
NTSTATUS NTAPI FsRtlValidateReparsePointBuffer(ULONG n, PREPARSE_DATA_BUFFER r)
{ if (n < REPARSE_DATA_BUFFER_HEADER_SIZE || n > MAXIMUM_REPARSE_DATA_BUFFER_SIZE || n != (ULONG)r->ReparseDataLength + REPARSE_DATA_BUFFER_HEADER_SIZE) return STATUS_IO_REPARSE_DATA_INVALID; return r->ReparseTag > 1 ? 0 : STATUS_IO_REPARSE_TAG_INVALID; }
BOOLEAN NTAPI SeSinglePrivilegeCheck(LUID l, KPROCESSOR_MODE m) { return TRUE; }
static GENERIC_MAPPING gm = { FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS };
PGENERIC_MAPPING NTAPI IoGetFileObjectGenericMapping(VOID) { return &gm; }
static POBJECT_TYPE fot = (POBJECT_TYPE)1; POBJECT_TYPE *IoFileObjectType = &fot;
#define RD (FILE_EXECUTE | FILE_READ_DATA)
#define WR (FILE_WRITE_DATA | FILE_APPEND_DATA)
static void share(PFILE_OBJECT f, PSHARE_ACCESS s, int k)
{ if (!f->ReadAccess && !f->WriteAccess && !f->DeleteAccess) return; s->OpenCount += k; if (f->ReadAccess) s->Readers += k; if (f->WriteAccess) s->Writers += k; if (f->DeleteAccess) s->Deleters += k; if (f->SharedRead) s->SharedRead += k; if (f->SharedWrite) s->SharedWrite += k; if (f->SharedDelete) s->SharedDelete += k; }
static void setacc(ACCESS_MASK a, ULONG sh, PFILE_OBJECT f)
{ f->ReadAccess = !!(a & RD); f->WriteAccess = !!(a & WR); f->DeleteAccess = !!(a & DELETE); if (f->ReadAccess || f->WriteAccess || f->DeleteAccess) { f->SharedRead = !!(sh & FILE_SHARE_READ); f->SharedWrite = !!(sh & FILE_SHARE_WRITE); f->SharedDelete = !!(sh & FILE_SHARE_DELETE); } }
#undef IoSetShareAccess
VOID NTAPI IoSetShareAccess(ACCESS_MASK a, ULONG sh, PFILE_OBJECT f, PSHARE_ACCESS s) { memset(s, 0, sizeof *s); setacc(a, sh, f); share(f, s, 1); }
NTSTATUS NTAPI IoCheckShareAccess(ACCESS_MASK a, ULONG sh, PFILE_OBJECT f, PSHARE_ACCESS s, BOOLEAN u)
{
    setacc(a, sh, f); if (!f->ReadAccess && !f->WriteAccess && !f->DeleteAccess) return 0;
    if ((f->ReadAccess && s->SharedRead < s->OpenCount) || (f->WriteAccess && s->SharedWrite < s->OpenCount) || (f->DeleteAccess && s->SharedDelete < s->OpenCount) ||
        (s->Readers && !f->SharedRead) || (s->Writers && !f->SharedWrite) || (s->Deleters && !f->SharedDelete)) return STATUS_SHARING_VIOLATION;
    if (u) share(f, s, 1); return 0;
}
VOID NTAPI IoUpdateShareAccess(PFILE_OBJECT f, PSHARE_ACCESS s) { share(f, s, 1); }
VOID NTAPI IoRemoveShareAccess(PFILE_OBJECT f, PSHARE_ACCESS s) { share(f, s, -1); }

#include "fakeio.h"
#include "fakecc.h"
#include "fakepnp.h"

/* ---------- demarrage ---------- */
extern char __ImageBase;
static LONG __stdcall veh(PEXCEPTION_POINTERS p)
{
    ULONG c = p->ExceptionRecord->ExceptionCode; UCHAR *ip = (UCHAR *)p->ContextRecord->Rip; ULONG64 *sp = (ULONG64 *)p->ContextRecord->Rsp; int k, n = 0;
    /* KeQuerySystemTime lit la page partagee du noyau : mov rax, [0xFFFFF78000000014], ou par un registre */
    if (c == STATUS_ACCESS_VIOLATION && p->ExceptionRecord->ExceptionInformation[1] >> 12 == 0xFFFFF78000000ull) {
        static ULONG64 page[512]; ULONG64 *r = &p->ContextRecord->Rax; GetSystemTimeAsFileTime((PLARGE_INTEGER)((UCHAR *)page + 0x14)); if (clock_frozen) *(ULONG64 *)((UCHAR *)page + 0x14) = clock_frozen; *(ULONG64 *)((UCHAR *)page + 0x14) += clock_skew; *(ULONG64 *)((UCHAR *)page + 8) = *(ULONG64 *)((UCHAR *)page + 0x14);
        if (ip[0] == 0x48 && ip[1] == 0xA1) { p->ContextRecord->Rax = *(ULONG64 *)((UCHAR *)page + 0x14); p->ContextRecord->Rip += 10; return -1; }
        for (k = 0; k < 16; k++) if (r[k] >> 12 == 0xFFFFF78000000ull) { r[k] = (ULONG64)page + (r[k] & 0xfff); return -1; }
    }
    if (c != STATUS_ACCESS_VIOLATION && c != STATUS_ASSERTION_FAILURE && c != STATUS_BREAKPOINT && c != STATUS_PRIVILEGED_INSTRUCTION && c != STATUS_INTEGER_DIVIDE_BY_ZERO && c != STATUS_STACK_OVERFLOW && c != STATUS_ILLEGAL_INSTRUCTION) return 0;
    if (fk_ondie) fk_ondie();
    out("EXCEPTION %08x ip %x acces %p\nPILE", c, (ULONG)(ip - (UCHAR *)&__ImageBase), c == STATUS_ACCESS_VIOLATION ? p->ExceptionRecord->ExceptionInformation[1] : 0);
    for (k = 0; k < 600 && n < 30 && (ULONG64)(sp + k) < __readgsqword(8); k++) { ULONG64 d = sp[k] - (ULONG64)&__ImageBase; if (d > 0x1000 && d < 0xa0000) { out(" %x", (ULONG)d); n++; } }
    { PCONTEXT x = p->ContextRecord; out("\nrax %p rbx %p rcx %p rdx %p rsi %p rdi %p r8 %p r14 %p\n", x->Rax, x->Rbx, x->Rcx, x->Rdx, x->Rsi, x->Rdi, x->R8, x->R14);
      if (c == STATUS_ACCESS_VIOLATION && x->Rbx > 0x10000 && x->Rbx < 0x7fffffff0000) for (k = -8; k < 8; k++) out("%p ", ((PVOID *)x->Rbx)[k]); }
    out("\n"); ExitProcess(4); return 0;
}
NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT, PUNICODE_STRING);
void fk_init(void)
{
    static UNICODE_STRING reg; NTSTATUS st; int i;
    gsq(0x180, 0); gsq(0x188, (ULONG64)thread_obj); AddVectoredExceptionHandler(1, veh);
    for (i = 32; i < 128; i++) legal[i] = findc("\"<>*?", i) ? FSRTL_WILD_CHARACTER : findc("/\\|:", i) ? 0 : findc("+,;=[]", i) ? FSRTL_HPFS_LEGAL | FSRTL_NTFS_LEGAL : FSRTL_FAT_LEGAL | FSRTL_HPFS_LEGAL | FSRTL_NTFS_LEGAL;
    SeExports = &se_exports; fk_driver = newobj(sizeof(DRIVER_OBJECT), 3, 'virD'); st = DriverEntry(fk_driver, &reg); if (st) die("DriverEntry : %08x", st); fk_pump();
}
/* celle de Wine 9 rend parfois une position ou une longueur fausse (verifie sur 200 000 cartes au hasard) */
/* celle de wine se trompe */
ULONG NTAPI RtlFindNextForwardRunClear(PRTL_BITMAP b, ULONG from, PULONG at)
{ ULONG i = from, n; while (i < b->SizeOfBitMap && b->Buffer[i / 32] >> (i & 31) & 1) i++; for (n = 0; i + n < b->SizeOfBitMap && !(b->Buffer[(i + n) / 32] >> ((i + n) & 31) & 1); n++) ; *at = i; return n; }
ULONG NTAPI RtlFindLongestRunClear(PRTL_BITMAP b, PULONG at)
{ ULONG i, n = 0, best = 0; *at = 0; for (i = 0; i <= b->SizeOfBitMap; i++) if (i < b->SizeOfBitMap && !(b->Buffer[i / 32] >> i % 32 & 1)) n++; else { if (n > best) { best = n; *at = i - n; } n = 0; } return best; }
/* fichiers et caches encore presents, pour trouver ce qui retient un volume */
void fk_dump(void)
{
    blk *b; cmap *m;
    for (b = pool.n; b != &pool; b = b->n) if (b->tag == 'eliF' && ((ohdr *)(b + 1))->kind == 1) { PFILE_OBJECT f = (PFILE_OBJECT)((ohdr *)(b + 1) + 1); out("  fichier %p refs %d options %x ctx %p %p cache %p nom %S\n", f, (int)OH(f)->refs, f->Flags, f->FsContext, f->FsContext2, f->PrivateCacheMap, f->FileName.Buffer ? f->FileName.Buffer : L""); }
    for (b = pool.n; b != &pool; b = b->n) if (b->tag == 'ntaF') { ULONG k; out("  nom "); for (k = 0; k < b->size; k++) if (((UCHAR *)(b + 1))[k]) out("%c", ((UCHAR *)(b + 1))[k]); out("\n"); }
    for (m = maps; m; m = m->n) out("  cache %p fichier %p taille %llx ouvertures %u modifie %u\n", m, m->fo, m->size, m->opens, isdirty(m, 0, 0));
}
