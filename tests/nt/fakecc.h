/* Faux gestionnaire de cache. Inclus par fakent.c. */
/* size en deuxieme : CcGetFileSizePointer y ecrit directement */
typedef struct cmap { struct cmap *n; ULONGLONG size; PFILE_OBJECT fo; PSECTION_OBJECT_POINTERS so; UCHAR *va; ULONGLONG res, vdl, alloc, but, dit; UCHAR *st; ULONG opens; BOOLEAN pin, behind; CACHE_MANAGER_CALLBACKS cb; PVOID ctx; } cmap;   /* st : 1 = presente, 2 = modifiee ; behind : jamais ecrit par l'ecriture differee */
typedef struct bcb { PUBLIC_BCB pub; ULONG magic, refs; cmap *m; ULONGLONG off; ULONG len; BOOLEAN pinned, held, excl; struct bcb *next; } bcb;   /* held : pas encore rendu par CcUnpinData */
static bcb *pins;
static cmap *maps; ULONG fk_lost; BOOLEAN fk_forget, fk_devance, fk_modwriter, fk_garde; BOOLEAN fk_keep;      /* fk_keep : comme Windows, un fichier ferme reste en memoire, et son objet avec lui, jusqu'a la purge */
static cmap *mapof(PSECTION_OBJECT_POINTERS s) { cmap *m; for (m = maps; m; m = m->n) if (m->so == s) return m; return 0; }
void fk_dirty(void) { cmap *m; ULONGLONG k; for (m = maps; m; m = m->n) if (!m->pin) for (k = 0; k < m->res / 4096; k++) if (m->st[k]) m->st[k] = 3; }   /* comme un programme qui ecrit par une vue */
/* Windows peut retirer a tout moment une page intacte que personne ne tient : la table, un dossier ou l'en-tete sont alors relus, et le disque n'est plus la */
static void oublie(void) { cmap *m; bcb *y; ULONGLONG k; for (m = maps; m; m = m->n) for (k = 0; k < m->res / 4096; k++) if (m->st[k] == 1) { for (y = pins; y; y = y->next) if (y->m == m && k >= y->off / 4096 && k <= (y->off + y->len - 1) / 4096) break; if (!y) m->st[k] = 0; } }
ULONG fk_maps(void) { cmap *m; ULONG n = 0; for (m = maps; m; m = m->n) n++; return n; }
static NTSTATUS pageio(PFILE_OBJECT fo, UCHAR mj, ULONGLONG off, void *buf, ULONG len)
{
    BOOLEAN sans = fk_oom; IO_STATUS_BLOCK io; PIRP i = newirp(fsof(fo)->StackSize); PIO_STACK_LOCATION s = IoGetNextIrpStackLocation(i); KEVENT e; PMDL mdl; NTSTATUS st;
    fk_oom = FALSE; mdl = IoAllocateMdl(buf, len, FALSE, FALSE, 0); fk_oom = sans; i->MdlAddress = mdl; i->UserBuffer = buf;
    s->MajorFunction = mj; s->FileObject = fo; s->Parameters.Read.Length = len; s->Parameters.Read.ByteOffset.QuadPart = off;
    i->Flags = IRP_PAGING_IO | IRP_NOCACHE | IRP_SYNCHRONOUS_PAGING_IO; i->Tail.Overlay.OriginalFileObject = fo;
    KeInitializeEvent(&e, NotificationEvent, FALSE); i->UserIosb = &io; i->UserEvent = &e; io.Status = 0xC0000001;
    fk_paging += mj == IRP_MJ_WRITE; st = IofCallDriver(fsof(fo), i); fk_paging -= mj == IRP_MJ_WRITE; if (!e.Header.SignalState) fk_pump(); if (!e.Header.SignalState) die("entree-sortie de page non terminee %08x", st);
    pfree(mdl); return io.Status;
}
ULONG fk_reserve;
static void reserve(cmap *m, ULONGLONG size)
{
    ULONGLONG np = (size + 4095) / 4096 + 17; UCHAR *va, *st;
    if (np * 4096 <= m->res) return;
    if (m->va) np *= 2; np = max(np, fk_reserve / 4096);   /* fk_reserve : les pages deja donnees a une demande ne changent pas de place */
    va = VirtualAlloc(0, np * 4096, 0x3000, 4); st = fk_alloc(np); if (!va) die("memoire du cache");
    if (m->va) { ULONGLONG k, o = m->res / 4096; for (k = 0; k < o; k++) if (m->st[k]) memcpy(va + k * 4096, m->va + k * 4096, 4096); memcpy(st, m->st, o); fk_free(m->st); }   /* l'ancienne vue reste : un Bcb peut la designer */
    m->va = va; m->st = st; m->res = np * 4096;
}
static NTSTATUS fault(cmap *m, ULONGLONG off, ULONGLONG len)
{
    ULONGLONG p = off / 4096, e = (off + len + 4095) / 4096; NTSTATUS st;
    if (e * 4096 > m->res) die("cache : acces apres la fin (%llx + %llx, reserve %llx)", off, len, m->res);
    for (; p < e; p++) if (!m->st[p]) {
        ULONG n = 1; while (n < 16 && p + n < e && !m->st[p + n]) n++;
        st = pageio(m->fo, IRP_MJ_READ, p * 4096, m->va + p * 4096, n * 4096);
        if (st == STATUS_END_OF_FILE) memset(m->va + p * 4096, 0, n * 4096ull); else if (!NT_SUCCESS(st)) return st;
        memset(m->st + p, 1, n); p += n - 1;
    }
    return 0;
}
static NTSTATUS flushrange(cmap *m, ULONGLONG off, ULONGLONG len)
{
    ULONGLONG p = off / 4096, e = len ? (off + len + 4095) / 4096 : m->res / 4096; NTSTATUS st, r = 0;
    if (e > m->res / 4096) e = m->res / 4096;
    for (; p < e; p++) if (m->st[p] & 2) { m->st[p] = 1; st = pageio(m->fo, IRP_MJ_WRITE, p * 4096, m->va + p * 4096, 4096); if (!NT_SUCCESS(st)) { m->st[p] = fk_forget && (fk_forget == 2 || st == STATUS_INSUFFICIENT_RESOURCES) ? 1 : 3; r = st; } }
    return r;
}
static BOOLEAN isdirty(cmap *m, ULONGLONG off, ULONGLONG len)
{ ULONGLONG p = off / 4096, e = len ? (off + len + 4095) / 4096 : m->res / 4096; for (; p < e && p < m->res / 4096; p++) if (m->st[p] & 2) return TRUE; return FALSE; }
static void mapfree(cmap *m)
{ cmap **p = &maps; PFILE_OBJECT f = m->fo; while (*p != m) p = &(*p)->n; *p = m->n; m->so->SharedCacheMap = 0; m->so->DataSectionObject = 0; VirtualFree(m->va, 0, 0x8000); fk_free(m->st); fk_free(m); ObfDereferenceObject(f); }
/* Windows annonce jusqu'ou le fichier est ecrit (AdvanceOnly), sans aucun verrou du driver : parfois apres un raccourcissement (fk_tard la garde, fk_annonce la rend) */
BOOLEAN fk_tard; ULONG fk_annonces; static PFILE_OBJECT tard_fo; static ULONGLONG tard_fin;
static void annoncer(PFILE_OBJECT fo, ULONGLONG fin)
{
    FILE_END_OF_FILE_INFORMATION b; IO_STATUS_BLOCK io; KEVENT e; PIRP t = top_irp, i = newirp(fsof(fo)->StackSize); PIO_STACK_LOCATION s = IoGetNextIrpStackLocation(i); NTSTATUS st; BOOLEAN sans = fk_oom;
    b.EndOfFile.QuadPart = fin; s->MajorFunction = IRP_MJ_SET_INFORMATION; s->FileObject = fo; s->Parameters.SetFile.Length = sizeof b; s->Parameters.SetFile.FileInformationClass = FileEndOfFileInformation; s->Parameters.SetFile.FileObject = 0; s->Parameters.SetFile.AdvanceOnly = TRUE; i->AssociatedIrp.SystemBuffer = &b; i->Flags = IRP_PAGING_IO | IRP_SYNCHRONOUS_PAGING_IO; i->Tail.Overlay.OriginalFileObject = fo;
    KeInitializeEvent(&e, NotificationEvent, FALSE); i->UserIosb = &io; i->UserEvent = &e; top_irp = 0; KeEnterCriticalRegion(); st = IofCallDriver(fsof(fo), i); if (!e.Header.SignalState) fk_pump(); if (!e.Header.SignalState) die("AdvanceOnly non termine %08x", st); KeLeaveCriticalRegion(); top_irp = t; fk_oom = sans; fk_annonces++;
}
void fk_annonce(void) { PFILE_OBJECT f = tard_fo; tard_fo = 0; fk_tard = FALSE; if (f) { annoncer(f, tard_fin); ObfDereferenceObject(f); } }
void fk_annoncer(PFILE_OBJECT f, ULONGLONG fin) { annoncer(f, fin); }   /* la meme, sans ecriture differee avant : en suppression rapide, l'ecriture est deja partie */
static NTSTATUS lazy(cmap *m, ULONGLONG off, ULONGLONG len)
{
    NTSTATUS st; PIRP t = top_irp; top_irp = 0; KeEnterCriticalRegion(); if (fk_modwriter) { PERESOURCE q = ((PFSRTL_ADVANCED_FCB_HEADER)m->fo->FsContext)->PagingIoResource; ULONGLONG p; ExAcquireResourceSharedLite(q, TRUE); top_irp = (PIRP)FSRTL_MOD_WRITE_TOP_LEVEL_IRP; st = flushrange(m, off, len); if (!NT_SUCCESS(st)) { fk_lost++; for (p = off / 4096; p < m->res / 4096 && (!len || p * 4096 < off + len); p++) if (m->st[p] == 3 && !fk_garde) m->st[p] = 1; } ExReleaseResourceLite(q); KeLeaveCriticalRegion(); top_irp = t; return st; }
    if (!m->cb.AcquireForLazyWrite(m->ctx, TRUE)) die("AcquireForLazyWrite");
    if (!top_irp) top_irp = (PIRP)FSRTL_CACHE_TOP_LEVEL_IRP; st = flushrange(m, off, len); if (!NT_SUCCESS(st)) { ULONGLONG p; fk_lost++; for (p = off / 4096; p < m->res / 4096 && (!len || p * 4096 < off + len); p++) if (m->st[p] == 3 && !fk_garde) m->st[p] = 1; }   /* ecriture differee perdue, comme Windows */ m->cb.ReleaseFromLazyWrite(m->ctx); KeLeaveCriticalRegion(); top_irp = t;
    if (NT_SUCCESS(st) && !m->pin && m->but > m->dit && !isdirty(m, 0, 0)) { m->dit = m->but; if (!fk_tard) annoncer(m->fo, m->but); else if (!tard_fo) { tard_fo = m->fo; ObfReferenceObject(tard_fo); tard_fin = m->but; } } return st;
}
PVOID fk_section;      /* fichier dont Windows cree la section : un nouveau cache attendrait cette section */
VOID NTAPI CcInitializeCacheMap(PFILE_OBJECT f, PCC_FILE_SIZES z, BOOLEAN pin, PCACHE_MANAGER_CALLBACKS cb, PVOID ctx)
{
    cmap *m = mapof(f->SectionObjectPointer); fk_noroom(1);
    if (fk_section == f->SectionObjectPointer && !m) die("CcInitializeCacheMap pendant la creation de la section : programme fige");
    if (!m) { m = fk_alloc(sizeof *m); m->so = f->SectionObjectPointer; m->fo = f; ObfReferenceObject(f); m->pin = pin; m->cb = *cb; m->ctx = ctx; m->n = maps; maps = m; m->so->SharedCacheMap = m; m->so->DataSectionObject = m; }
    m->size = z->FileSize.QuadPart; m->alloc = z->AllocationSize.QuadPart; m->vdl = z->ValidDataLength.QuadPart; reserve(m, max(m->size, m->alloc));
    if (!f->PrivateCacheMap) { f->PrivateCacheMap = m; m->opens++; }
}
BOOLEAN NTAPI CcUninitializeCacheMap(PFILE_OBJECT f, PLARGE_INTEGER t, PCACHE_UNINITIALIZE_EVENT e)
{
    cmap *m = f->SectionObjectPointer ? mapof(f->SectionObjectPointer) : 0; BOOLEAN r = FALSE;
    if (m && f->PrivateCacheMap) {
        f->PrivateCacheMap = 0; m->opens--;
        if (t && !m->opens && !t->QuadPart) memset(m->st, 0, m->res / 4096);
        if (!m->opens && (!fk_keep || e) && (e || !isdirty(m, 0, 0))) { if (isdirty(m, 0, 0)) lazy(m, 0, 0); mapfree(m); r = TRUE; }
    }
    if (e) KeSetEvent(&e->Event, 0, 0);
    return r;
}
BOOLEAN fk_lazy_write(ULONG seed)
{
    cmap *m; ULONG n = 0, k; ULONGLONG p; BOOLEAN any = FALSE;
    for (m = maps; m; m = m->n) if (!m->behind && isdirty(m, 0, 0)) n++;
    if (n) {
        k = seed % n; for (m = maps; m; m = m->n) if (!m->behind && isdirty(m, 0, 0) && !k--) break;
        for (p = 0; p < m->res / 4096; p++) if (m->st[p] & 2) { seed = seed * 1103515245 + 12345; if ((seed >> 16) & 1) { lazy(m, p * 4096, 4096); any = TRUE; break; } }
        if (!any) lazy(m, 0, 0);
    }
again: for (m = maps; m; m = m->n) if (!m->opens && !isdirty(m, 0, 0)) { mapfree(m); goto again; }
    return n != 0;
}
BOOLEAN fk_tail, fk_vieilles;
VOID NTAPI CcSetFileSizes(PFILE_OBJECT f, PCC_FILE_SIZES z)
{
    cmap *m = mapof(f->SectionObjectPointer); ULONGLONG p, sz = z->FileSize.QuadPart; if (!m) return;
    if (sz < m->size) { m->but = min(m->but, sz); m->dit = min(m->dit, sz); for (p = (sz + 4095) / 4096; p < m->res / 4096; p++) m->st[p] = fk_vieilles && m->st[p] ? 1 : 0; if (!fk_tail && sz % 4096 && m->st[sz / 4096]) memset(m->va + sz, 0, 4096 - sz % 4096); }
    m->size = sz; m->alloc = z->AllocationSize.QuadPart; m->vdl = z->ValidDataLength.QuadPart; reserve(m, max(m->size, m->alloc));
}
VOID NTAPI CcFlushCache(PSECTION_OBJECT_POINTERS s, PLARGE_INTEGER off, ULONG len, PIO_STATUS_BLOCK io)
{
    cmap *m = mapof(s); NTSTATUS st = 0; PFAST_IO_DISPATCH fi = fk_driver->FastIoDispatch; ULONGLONG o = off ? off->QuadPart : 0; if (!off) len = 0;
    if (m && isdirty(m, o, len)) { PIRP t = top_irp; fi->AcquireForCcFlush(m->fo, fsof(m->fo)); st = flushrange(m, o, len); fi->ReleaseForCcFlush(m->fo, fsof(m->fo)); top_irp = t; }
    if (io) { io->Status = st; io->Information = 0; }
}
ULONG fk_retient, fk_retenues, fk_dodo; BOOLEAN fk_toutes;
BOOLEAN NTAPI CcPurgeCacheSection(PSECTION_OBJECT_POINTERS s, PLARGE_INTEGER off, ULONG len, ULONG fl)
{
    cmap *m = mapof(s); ULONGLONG p, e; if (!off || !len) die("purge sans decalage : Windows peut ne jamais rendre la main (vu par un autre driver au retrait du disque)"); if (!m) return TRUE;
    if (fk_retient && (fk_toutes || !m->pin)) { if (fk_retient != ~0u) fk_retient--; fk_retenues++; return FALSE; }      /* Windows tient encore une page */
    e = off && len ? (off->QuadPart + len + 4095) / 4096 : m->res / 4096; for (p = off ? off->QuadPart / 4096 : 0; p < e && p < m->res / 4096; p++) m->st[p] = 0;
    if (!m->opens && !(off && len && isdirty(m, 0, 0))) mapfree(m); return TRUE;   /* une partie retiree ne perd pas le reste */
}
VOID NTAPI CcCoherencyFlushAndPurgeCache(PSECTION_OBJECT_POINTERS s, PLARGE_INTEGER off, ULONG len, PIO_STATUS_BLOCK io, ULONG fl) { CcFlushCache(s, off, len, io); if (NT_SUCCESS(io->Status) && !CcPurgeCacheSection(s, off, len, FALSE)) io->Status = 0x115; }
static bcb *newbcb(cmap *m, ULONGLONG off, ULONG len, BOOLEAN pin) { bcb *b = palloc(sizeof *b, 'bcB '); b->magic = 0x42434221; b->refs = 1; b->m = m; b->off = off; b->len = len; b->pub.NodeTypeCode = 0x2FD; b->pub.NodeByteSize = sizeof(PUBLIC_BCB); b->pub.MappedLength = len; b->pub.MappedFileOffset.QuadPart = off; b->pinned = pin; b->held = TRUE; b->next = pins; pins = b; return b; }
static cmap *cm(PFILE_OBJECT f, ULONGLONG off, ULONG len)
{ cmap *m = mapof(f->SectionObjectPointer); NTSTATUS st; fk_noroom(1); if (!m) die("fichier sans cache"); if (off + len > ((m->size + 4095) & ~4095ull)) die("cache : lecture apres la fin (%llx + %x, taille %llx)", off, len, m->size); st = fault(m, off, len); if (!NT_SUCCESS(st)) ExRaiseStatus(st); return m; }
BOOLEAN NTAPI CcMapData(PFILE_OBJECT f, PLARGE_INTEGER o, ULONG n, ULONG fl, PVOID *b, PVOID *buf) { cmap *m; if (!(fl & MAP_WAIT)) { m = mapof(f->SectionObjectPointer); if (!m || !m->st[o->QuadPart / 4096] || !m->st[(o->QuadPart + n - 1) / 4096]) return FALSE; } m = cm(f, o->QuadPart, n); *b = newbcb(m, o->QuadPart, n, FALSE); *buf = m->va + o->QuadPart; return TRUE; }
BOOLEAN NTAPI CcPinRead(PFILE_OBJECT f, PLARGE_INTEGER o, ULONG n, ULONG fl, PVOID *b, PVOID *buf)
{ cmap *m; if (fl & PIN_IF_BCB) { m = mapof(f->SectionObjectPointer); if (!m || !isdirty(m, o->QuadPart, n)) return FALSE; } m = cm(f, o->QuadPart, n); if (!m->pin) die("CcPinRead sur un flux sans PinAccess"); *b = newbcb(m, o->QuadPart, n, TRUE); ((bcb *)*b)->excl = !!(fl & PIN_EXCLUSIVE); *buf = m->va + o->QuadPart; return TRUE; }
BOOLEAN NTAPI CcPinMappedData(PFILE_OBJECT f, PLARGE_INTEGER o, ULONG n, ULONG fl, PVOID *b) { ((bcb *)*b)->pinned = TRUE; ((bcb *)*b)->excl = !!(fl & PIN_EXCLUSIVE); return TRUE; }
#define BC(b) bcb *x = b; if (x->magic != 0x42434221) die("Bcb invalide")
static void unref(bcb *x) { bcb **p; if (--x->refs) return; for (p = &pins; *p != x; p = &(*p)->next) ; *p = x->next; x->magic = 0; pfree(x); }
VOID NTAPI CcUnpinData(PVOID b) { BC(b); x->held = FALSE; unref(x); }
VOID NTAPI CcSetDirtyPinnedData(PVOID b, PLARGE_INTEGER lsn) { ULONGLONG p; BC(b); if (!x->pinned) die("CcSetDirtyPinnedData sans CcPinRead"); for (p = x->off / 4096; p <= (x->off + x->len - 1) / 4096; p++) x->m->st[p] = 3; }
VOID NTAPI CcRepinBcb(PVOID b) { BC(b); x->refs++; }
/* CcPinRead prend le Bcb en partage sauf avec PIN_EXCLUSIVE, l'ecriture immediate le veut pour elle seule : Windows se bloque si le meme fil le tient encore */
static void alone(bcb *x) { bcb *y; for (y = pins; y; y = y->next) if (y->held && y->pinned && !y->excl && y->m == x->m && y->off / 4096 <= (x->off + x->len - 1) / 4096 && x->off / 4096 <= (y->off + y->len - 1) / 4096) die("CcUnpinRepinnedBcb : Bcb encore tenu (%llx + %x)", y->off, y->len); }
VOID NTAPI CcUnpinRepinnedBcb(PVOID b, BOOLEAN wt, PIO_STATUS_BLOCK io) { BC(b); io->Status = 0; io->Information = 0; if (wt) alone(x); if (wt && isdirty(x->m, x->off, x->len)) io->Status = flushrange(x->m, x->off, x->len); unref(x); }
PFILE_OBJECT NTAPI CcGetFileObjectFromBcb(PVOID b) { BC(b); return x->m->fo; }
BOOLEAN NTAPI CcCopyReadEx(PFILE_OBJECT f, PLARGE_INTEGER o, ULONG n, BOOLEAN w, PVOID buf, PIO_STATUS_BLOCK io, PETHREAD t)
{ cmap *m = mapof(f->SectionObjectPointer); NTSTATUS st; if (!m) die("CcCopyRead sans cache"); if (o->QuadPart + n > (LONGLONG)m->size) die("CcCopyRead apres la fin"); st = fault(m, o->QuadPart, n); if (!NT_SUCCESS(st)) ExRaiseStatus(st); memcpy(buf, m->va + o->QuadPart, n); io->Status = 0; io->Information = n; return TRUE; }
BOOLEAN NTAPI CcCopyWriteEx(PFILE_OBJECT f, PLARGE_INTEGER o, ULONG n, BOOLEAN w, PVOID buf, PETHREAD t)
{
    cmap *m = mapof(f->SectionObjectPointer); NTSTATUS st; ULONGLONG p; if (!m) die("CcCopyWrite sans cache"); fk_noroom(1); if (o->QuadPart + n > (LONGLONG)m->size) die("CcCopyWrite apres la fin");
    st = fault(m, o->QuadPart, n); if (!NT_SUCCESS(st)) ExRaiseStatus(st); memcpy(m->va + o->QuadPart, buf, n); m->but = max(m->but, o->QuadPart + n); for (p = o->QuadPart / 4096; p <= (o->QuadPart + n - 1) / 4096; p++) m->st[p] = 3;
    if (f->Flags & FO_WRITE_THROUGH) { if (fk_devance) { fk_forget = 2; flushrange(m, o->QuadPart, n); fk_forget = 0; } st = flushrange(m, o->QuadPart, n); if (!NT_SUCCESS(st)) ExRaiseStatus(st); } return TRUE;
}
BOOLEAN NTAPI CcCopyWrite(PFILE_OBJECT f, PLARGE_INTEGER o, ULONG n, BOOLEAN w, PVOID buf) { return CcCopyWriteEx(f, o, n, w, buf, 0); }
BOOLEAN NTAPI CcZeroData(PFILE_OBJECT f, PLARGE_INTEGER a, PLARGE_INTEGER b, BOOLEAN w)
{
    cmap *m = f->SectionObjectPointer ? mapof(f->SectionObjectPointer) : 0; ULONGLONG o = a->QuadPart, e = b->QuadPart; NTSTATUS st = 0;
    if (!m || !f->PrivateCacheMap) { UCHAR *z = fk_alloc(65536); while (o < e && NT_SUCCESS(st)) { ULONG n = (ULONG)min(65536, e - o); st = pageio(f, IRP_MJ_WRITE, o, z, n); o += n; } fk_free(z); if (!NT_SUCCESS(st)) ExRaiseStatus(st); return TRUE; }
    while (o < e) { ULONG n = (ULONG)min(4096 - o % 4096, e - o); if (n < 4096) { st = fault(m, o, n); if (!NT_SUCCESS(st)) ExRaiseStatus(st); } memset(m->va + o, 0, n); m->st[o / 4096] = 3; o += n; } return TRUE;
}
BOOLEAN NTAPI CcIsThereDirtyData(PVPB v) { cmap *m; for (m = maps; m; m = m->n) if (isdirty(m, 0, 0)) return TRUE; return FALSE; }
void (*fk_pause)(void);      /* appele entre deux morceaux d'un deplacement, sans verrou */
BOOLEAN NTAPI CcCanIWrite(PFILE_OBJECT f, ULONG n, BOOLEAN w, UCHAR r) { if (w && fk_pause) fk_pause(); return TRUE; }
VOID NTAPI CcDeferWrite(PFILE_OBJECT f, PCC_POST_DEFERRED_WRITE p, PVOID a, PVOID b, ULONG n, BOOLEAN r) { p(a, b); }
VOID NTAPI CcSetReadAheadGranularity(PFILE_OBJECT f, ULONG g) { }
VOID NTAPI CcSetAdditionalCacheAttributesEx(PFILE_OBJECT f, ULONG fl) { }
VOID NTAPI CcSetAdditionalCacheAttributes(PFILE_OBJECT f, BOOLEAN a, BOOLEAN b) { cmap *m = f->SectionObjectPointer ? mapof(f->SectionObjectPointer) : 0; if (!m) die("CcSetAdditionalCacheAttributes sans cache"); m->behind = b; }
/* un autre programme continue pendant cette attente */
void (*fk_attente)(void);
NTSTATUS NTAPI CcWaitForCurrentLazyWriterActivity(VOID) { if (fk_attente) fk_attente(); return 0; }
VOID NTAPI CcMdlRead(PFILE_OBJECT f, PLARGE_INTEGER o, ULONG n, PMDL *m, PIO_STATUS_BLOCK i) { die("CcMdlRead"); }
VOID NTAPI CcMdlReadComplete(PFILE_OBJECT f, PMDL m) { }
VOID NTAPI CcPrepareMdlWrite(PFILE_OBJECT f, PLARGE_INTEGER o, ULONG n, PMDL *m, PIO_STATUS_BLOCK i) { cmap *c = mapof(f->SectionObjectPointer); NTSTATUS st; if (!c) die("CcPrepareMdlWrite sans cache"); if (o->QuadPart + n > (LONGLONG)c->size) die("CcPrepareMdlWrite apres la fin"); st = fault(c, o->QuadPart, n); if (!NT_SUCCESS(st)) ExRaiseStatus(st); *m = IoAllocateMdl(c->va + o->QuadPart, n, FALSE, FALSE, 0); i->Status = 0; i->Information = n; }
VOID NTAPI CcMdlWriteComplete(PFILE_OBJECT f, PLARGE_INTEGER o, PMDL m) { cmap *c = mapof(f->SectionObjectPointer); ULONGLONG p; ULONG n = m->ByteCount; NTSTATUS st; if (c) for (p = o->QuadPart / 4096; p <= (o->QuadPart + n - 1) / 4096; p++) c->st[p] = 3; if (c && f->Flags & FO_WRITE_THROUGH) { if (fk_devance) { fk_forget = 2; flushrange(c, o->QuadPart, n); fk_forget = 0; } st = flushrange(c, o->QuadPart, n); if (!NT_SUCCESS(st)) ExRaiseStatus(st); } /* le MDL reste alors a la demande */ IoFreeMdl(m); }
VOID NTAPI CcMdlWriteAbort(PFILE_OBJECT f, PMDL m) { IoFreeMdl(m); }
BOOLEAN NTAPI FsRtlMdlReadDev(PFILE_OBJECT f, PLARGE_INTEGER o, ULONG n, ULONG k, PMDL *m, PIO_STATUS_BLOCK i, PDEVICE_OBJECT d) { return FALSE; }
BOOLEAN NTAPI FsRtlMdlReadCompleteDev(PFILE_OBJECT f, PMDL m, PDEVICE_OBJECT d) { return FALSE; }
/* les pages du cache sont donnees au serveur de fichiers, qui les remplit plus tard, sans aucun verrou */
BOOLEAN NTAPI FsRtlPrepareMdlWriteDev(PFILE_OBJECT f, PLARGE_INTEGER o, ULONG n, ULONG k, PMDL *m, PIO_STATUS_BLOCK i, PDEVICE_OBJECT d)
{ PFSRTL_ADVANCED_FCB_HEADER h = (PFSRTL_ADVANCED_FCB_HEADER)f->FsContext; cmap *c = mapof(f->SectionObjectPointer); if (!c || h->IsFastIoPossible != FastIoIsPossible || o->QuadPart + n > h->ValidDataLength.QuadPart || !NT_SUCCESS(fault(c, o->QuadPart, n))) return FALSE; *m = IoAllocateMdl(c->va + o->QuadPart, n, FALSE, FALSE, 0); i->Status = 0; i->Information = n; return TRUE; }
BOOLEAN NTAPI FsRtlMdlWriteCompleteDev(PFILE_OBJECT f, PLARGE_INTEGER o, PMDL m, PDEVICE_OBJECT d) { if (f->Flags & FO_WRITE_THROUGH) return FALSE; CcMdlWriteComplete(f, o, m); return TRUE; }
#define HDR(f) ((PFSRTL_ADVANCED_FCB_HEADER)(f)->FsContext)
BOOLEAN NTAPI FsRtlCopyRead(PFILE_OBJECT f, PLARGE_INTEGER o, ULONG n, BOOLEAN w, ULONG k, PVOID b, PIO_STATUS_BLOCK io, PDEVICE_OBJECT d)
{
    PFSRTL_ADVANCED_FCB_HEADER h = HDR(f); BOOLEAN r = FALSE; PFAST_IO_DISPATCH fi = fk_driver->FastIoDispatch;
    if (h->IsFastIoPossible == FastIoIsNotPossible) return FALSE;
    if (h->IsFastIoPossible == FastIoIsQuestionable && !fi->FastIoCheckIfPossible(f, o, n, w, k, TRUE, io, d)) return FALSE;
    if (o->QuadPart >= h->FileSize.QuadPart) { io->Status = STATUS_END_OF_FILE; io->Information = 0; return TRUE; }
    n = (ULONG)min((ULONGLONG)n, (ULONGLONG)(h->FileSize.QuadPart - o->QuadPart)); KeEnterCriticalRegion(); ExAcquireResourceSharedLite(h->Resource, TRUE); top_irp = (PIRP)FSRTL_FAST_IO_TOP_LEVEL_IRP;
    __try { r = CcCopyReadEx(f, o, n, w, b, io, 0); f->Flags |= FO_FILE_FAST_IO_READ; } __except (EXCEPTION_EXECUTE_HANDLER) { r = FALSE; }
    top_irp = 0; ExReleaseResourceLite(h->Resource); KeLeaveCriticalRegion(); return r;
}
BOOLEAN NTAPI FsRtlCopyWrite(PFILE_OBJECT f, PLARGE_INTEGER o, ULONG n, BOOLEAN w, ULONG k, PVOID b, PIO_STATUS_BLOCK io, PDEVICE_OBJECT d)
{
    PFSRTL_ADVANCED_FCB_HEADER h = HDR(f); BOOLEAN r = FALSE; PFAST_IO_DISPATCH fi = fk_driver->FastIoDispatch;
    if (h->IsFastIoPossible == FastIoIsNotPossible || (f->Flags & FO_WRITE_THROUGH)) return FALSE;
    if (h->IsFastIoPossible == FastIoIsQuestionable && !fi->FastIoCheckIfPossible(f, o, n, w, k, FALSE, io, d)) return FALSE;
    if (o->QuadPart < 0 || o->QuadPart + n > h->ValidDataLength.QuadPart) return FALSE;      /* seul le cas simple passe par ici */
    KeEnterCriticalRegion(); ExAcquireResourceSharedLite(h->Resource, TRUE); top_irp = (PIRP)FSRTL_FAST_IO_TOP_LEVEL_IRP;
    __try { r = CcCopyWriteEx(f, o, n, w, b, 0); f->Flags |= FO_FILE_MODIFIED; io->Status = 0; io->Information = n; } __except (EXCEPTION_EXECUTE_HANDLER) { r = FALSE; }
    top_irp = 0; ExReleaseResourceLite(h->Resource); KeLeaveCriticalRegion(); return r;
}
NTSTATUS NTAPI MmPrefetchPages(ULONG n, PREAD_LIST *l) { return 0; }
BOOLEAN NTAPI MmFlushImageSection(PSECTION_OBJECT_POINTERS s, MMFLUSH_TYPE t) { return TRUE; }
BOOLEAN NTAPI MmCanFileBeTruncated(PSECTION_OBJECT_POINTERS s, PLARGE_INTEGER n) { return TRUE; }
ULONG NTAPI MmDoesFileHaveUserWritableReferences(PSECTION_OBJECT_POINTERS s) { return 0; }
