/* Manque de memoire sous un vrai Windows, pour les essais seulement. Ce fichier est lie au driver a la place de quelques entrees de
   ntoskrnl.lib : le code du driver ne change pas. Le verificateur de Windows sait refuser de la memoire, mais en reglage volatil il n'en a
   compte aucune sur Server 2022.
   Reglages, dans HKLM\SOFTWARE\FATXRefus, lus cinq fois par seconde : Taux (sur 10000, au hasard), Rafale (millisecondes de refus complet
   au debut de chaque periode de 5 secondes ; le driver attend une seconde, ou dix quand il ne peut plus defaire). Refuses : le compte.
   Rien de ceci n'est installe chez un utilisateur. */
#include <ntifs.h>
#define REMPLACER(nom) void *const imp_##nom __asm__("__imp_" #nom) = (void *)refus_##nom;
DRIVER_INITIALIZE DriverEntry;
static volatile LONG taux, rafale, refuses, graine = 0x1234567;
static PVOID (*vPool)(POOL_TYPE, SIZE_T, ULONG), (*vQuota)(POOL_TYPE, SIZE_T, ULONG);
static PMDL (*vMdl)(PVOID, ULONG, BOOLEAN, BOOLEAN, PIRP);
static BOOLEAN (*vMap)(PFILE_OBJECT, PLARGE_INTEGER, ULONG, ULONG, PVOID *, PVOID *), (*vPin)(PFILE_OBJECT, PLARGE_INTEGER, ULONG, ULONG, PVOID *, PVOID *);
static VOID (*vCache)(PFILE_OBJECT, PCC_FILE_SIZES, BOOLEAN, PCACHE_MANAGER_CALLBACKS, PVOID);
static PIRP (*vFsd)(ULONG, PDEVICE_OBJECT, PVOID, ULONG, PLARGE_INTEGER, PKEVENT, PIO_STATUS_BLOCK), (*vIoctl)(ULONG, PDEVICE_OBJECT, PVOID, ULONG, PVOID, ULONG, BOOLEAN, PKEVENT, PIO_STATUS_BLOCK);
static BOOLEAN (*vAdd)(PLARGE_MCB, LONGLONG, LONGLONG, LONGLONG);

static BOOLEAN refuse(void)
{
    LARGE_INTEGER t; LONG v;
    if (!taux && !rafale) return FALSE;
    KeQuerySystemTime(&t);
    if (!(rafale && (t.QuadPart / 10000) % 5000 < rafale)) {
        v = InterlockedExchangeAdd(&graine, 0x61C88647); v ^= v >> 15; v *= 0x2C1B3C6D; v ^= v >> 12; v *= 0x297A2D39; v ^= v >> 15;
        if ((ULONG)v % 10000 >= (ULONG)taux) return FALSE;
    }
    InterlockedIncrement(&refuses); return TRUE;
}
static PVOID refus_ExAllocatePoolWithTag(POOL_TYPE p, SIZE_T n, ULONG t) { return refuse() ? NULL : vPool(p, n, t); }
static PVOID refus_ExAllocatePoolWithQuotaTag(POOL_TYPE p, SIZE_T n, ULONG t) { if (refuse()) { if (p & POOL_QUOTA_FAIL_INSTEAD_OF_RAISE) return NULL; ExRaiseStatus(STATUS_INSUFFICIENT_RESOURCES); } return vQuota(p, n, t); }
static PMDL refus_IoAllocateMdl(PVOID a, ULONG n, BOOLEAN s, BOOLEAN q, PIRP i) { return refuse() ? NULL : vMdl(a, n, s, q, i); }
static BOOLEAN refus_CcMapData(PFILE_OBJECT f, PLARGE_INTEGER o, ULONG n, ULONG w, PVOID *b, PVOID *d) { if (refuse()) ExRaiseStatus(STATUS_INSUFFICIENT_RESOURCES); return vMap(f, o, n, w, b, d); }
static BOOLEAN refus_CcPinRead(PFILE_OBJECT f, PLARGE_INTEGER o, ULONG n, ULONG w, PVOID *b, PVOID *d) { if (refuse()) ExRaiseStatus(STATUS_INSUFFICIENT_RESOURCES); return vPin(f, o, n, w, b, d); }
static VOID refus_CcInitializeCacheMap(PFILE_OBJECT f, PCC_FILE_SIZES s, BOOLEAN p, PCACHE_MANAGER_CALLBACKS c, PVOID x) { if (refuse()) ExRaiseStatus(STATUS_INSUFFICIENT_RESOURCES); vCache(f, s, p, c, x); }
static PIRP refus_IoBuildSynchronousFsdRequest(ULONG m, PDEVICE_OBJECT d, PVOID b, ULONG n, PLARGE_INTEGER o, PKEVENT e, PIO_STATUS_BLOCK s) { return refuse() ? NULL : vFsd(m, d, b, n, o, e, s); }
static PIRP refus_IoBuildDeviceIoControlRequest(ULONG c, PDEVICE_OBJECT d, PVOID i, ULONG in, PVOID o, ULONG on, BOOLEAN x, PKEVENT e, PIO_STATUS_BLOCK s) { return refuse() ? NULL : vIoctl(c, d, i, in, o, on, x, e, s); }
/* Windows ne demande de la memoire que pour agrandir la table ; les premiers morceaux y ont leur place d'avance, et le driver compte dessus quand il defait */
static BOOLEAN refus_FsRtlAddLargeMcbEntry(PLARGE_MCB m, LONGLONG v, LONGLONG l, LONGLONG n) { if (m->BaseMcb.PairCount + 2 > m->BaseMcb.MaximumPairCount && refuse()) ExRaiseStatus(STATUS_INSUFFICIENT_RESOURCES); return vAdd(m, v, l, n); }
REMPLACER(ExAllocatePoolWithTag) REMPLACER(ExAllocatePoolWithQuotaTag) REMPLACER(IoAllocateMdl) REMPLACER(CcMapData) REMPLACER(CcPinRead)
REMPLACER(CcInitializeCacheMap) REMPLACER(IoBuildSynchronousFsdRequest) REMPLACER(IoBuildDeviceIoControlRequest) REMPLACER(FsRtlAddLargeMcbEntry)

static LONG lire(HANDLE k, PCWSTR nom)
{
    UNICODE_STRING n; union { KEY_VALUE_PARTIAL_INFORMATION i; UCHAR b[32]; } u; ULONG r; RtlInitUnicodeString(&n, nom);
    return NT_SUCCESS(ZwQueryValueKey(k, &n, KeyValuePartialInformation, &u, sizeof(u), &r)) && u.i.Type == REG_DWORD ? *(LONG *)u.i.Data : 0;
}
static VOID suivre(PVOID x)
{
    UNICODE_STRING n, c; OBJECT_ATTRIBUTES a; HANDLE k; LARGE_INTEGER d; LONG v; RtlInitUnicodeString(&n, L"\\Registry\\Machine\\SOFTWARE\\FATXRefus"); RtlInitUnicodeString(&c, L"Refuses"); d.QuadPart = -2000000;
    for (;;) {
        InitializeObjectAttributes(&a, &n, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
        if (NT_SUCCESS(ZwOpenKey(&k, KEY_READ | KEY_WRITE, &a))) { taux = lire(k, L"Taux"); rafale = lire(k, L"Rafale"); v = refuses; ZwSetValueKey(k, &c, 0, REG_DWORD, &v, 4); ZwClose(k); } else taux = rafale = 0;
        KeDelayExecutionThread(KernelMode, FALSE, &d);
    }
}
static PVOID vrai(PCWSTR nom) { UNICODE_STRING n; RtlInitUnicodeString(&n, nom); return MmGetSystemRoutineAddress(&n); }
NTSTATUS EntreeRefus(PDRIVER_OBJECT o, PUNICODE_STRING r)
{
    HANDLE h;
    if (!(vPool = vrai(L"ExAllocatePoolWithTag")) || !(vQuota = vrai(L"ExAllocatePoolWithQuotaTag")) || !(vMdl = vrai(L"IoAllocateMdl")) || !(vMap = vrai(L"CcMapData")) || !(vPin = vrai(L"CcPinRead")) || !(vCache = vrai(L"CcInitializeCacheMap"))
        || !(vFsd = vrai(L"IoBuildSynchronousFsdRequest")) || !(vIoctl = vrai(L"IoBuildDeviceIoControlRequest")) || !(vAdd = vrai(L"FsRtlAddLargeMcbEntry"))) return STATUS_PROCEDURE_NOT_FOUND;
    if (NT_SUCCESS(PsCreateSystemThread(&h, THREAD_ALL_ACCESS, NULL, NULL, NULL, suivre, NULL))) ZwClose(h);
    return DriverEntry(o, r);
}
