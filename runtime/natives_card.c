/* Memory card: Aurora's CARD (kabufuda), a card image in Aurora's user folder (%APPDATA%\dolnative,
   MemoryCardA.<region>.raw, created and formatted on first use, same format as Dolphin). The game's structures are converted:
   CARDFileInfo gets a host twin kept in step with the game's copy, CARDStat is converted both ways.
   Async calls do the work at once; their callback runs at the next waiting point, like the EXI interrupt. */
#include <dolphin/card.h>
#include <stdlib.h>
#include "runtime.h"

static const char* guest_name(uint32_t a) { return a ? guest_str(a) : NULL; }

static int tracing(void) { static int t = -1; if (t < 0) t = getenv("DOLN_TRACE_CARD") != NULL; return t; }
#define TRACE_RESULT(name) do { if (tracing()) fprintf(stderr, "card: %s -> %d\n", name, (int)c->r[3]); } while (0)

/* CARDFileInfo on the console: s32 chan, fileNo, offset, length; u16 iBlock (0x14 bytes) */
typedef struct { uint32_t guest; CARDFileInfo host; } FileTwin;
static FileTwin files[64];
static CARDFileInfo* file_in(uint32_t g) {
    FileTwin* t = NULL;
    for (int i = 0; i < 64 && !t; i++) if (files[i].guest == g) t = &files[i];
    for (int i = 0; i < 64 && !t; i++) if (!files[i].guest) { t = &files[i]; t->guest = g; }
    if (!t) ppc_fatal(ppc_current, g, "too many open card files");
    t->host.chan = (s32)ld32(g);
    t->host.fileNo = (s32)ld32(g + 4);
    t->host.offset = (s32)ld32(g + 8);
    t->host.length = (s32)ld32(g + 0xC);
    t->host.iBlock = ld16(g + 0x10);
    return &t->host;
}
static void file_out(uint32_t g, const CARDFileInfo* f) {
    st32(g, (uint32_t)f->chan);
    st32(g + 4, (uint32_t)f->fileNo);
    st32(g + 8, (uint32_t)f->offset);
    st32(g + 0xC, (uint32_t)f->length);
    st16(g + 0x10, f->iBlock);
}

/* CARDStat: offsets in the console's layout (same as Aurora's struct, big-endian there) */
static void stat_offsets_out(uint32_t g, const CARDStat* s) {
    st32(g + 0x3C, s->offsetBanner);
    st32(g + 0x40, s->offsetBannerTlut);
    for (int i = 0; i < CARD_ICON_MAX; i++) st32(g + 0x44 + 4 * i, s->offsetIcon[i]);
    st32(g + 0x64, s->offsetIconTlut);
    st32(g + 0x68, s->offsetData);
}
static void stat_out(uint32_t g, const CARDStat* s) {
    memcpy(ppc_host(g), s->fileName, CARD_FILENAME_MAX);
    st32(g + 0x20, s->length);
    st32(g + 0x24, s->time);
    memcpy(ppc_host(g + 0x28), s->gameName, 4);
    memcpy(ppc_host(g + 0x2C), s->company, 2);
    st8(g + 0x2E, s->bannerFormat);
    st32(g + 0x30, s->iconAddr);
    st16(g + 0x34, s->iconFormat);
    st16(g + 0x36, s->iconSpeed);
    st32(g + 0x38, s->commentAddr);
    stat_offsets_out(g, s);
}
static void stat_in(uint32_t g, CARDStat* s) {
    memset(s, 0, sizeof *s);
    memcpy(s->fileName, ppc_host(g), CARD_FILENAME_MAX);
    s->length = ld32(g + 0x20);
    s->time = ld32(g + 0x24);
    memcpy(s->gameName, ppc_host(g + 0x28), 4);
    memcpy(s->company, ppc_host(g + 0x2C), 2);
    s->bannerFormat = ld8(g + 0x2E);
    s->iconAddr = ld32(g + 0x30);
    s->iconFormat = ld16(g + 0x34);
    s->iconSpeed = ld16(g + 0x36);
    s->commentAddr = ld32(g + 0x38);
    s->offsetBanner = ld32(g + 0x3C);
    s->offsetBannerTlut = ld32(g + 0x40);
    for (int i = 0; i < CARD_ICON_MAX; i++) s->offsetIcon[i] = ld32(g + 0x44 + 4 * i);
    s->offsetIconTlut = ld32(g + 0x64);
    s->offsetData = ld32(g + 0x68);
}

/* when the game last changed a card: the window waits a little before closing (natives_vi.c), a save is often several calls */
uint64_t card_written;

static void done(uint32_t cb, uint32_t chan, s32 result) { ppc_defer(cb, chan, (uint32_t)result); }

/* What CARDGetResultCode answers: the result of the last operation on the card, kept by every call below. Aurora's
   always says ready: Bomberman Generation, which looks only there after CARDOpen, took an empty card for one holding a
   corrupt save */
static s32 last_result[2] = {CARD_RESULT_NOCARD, CARD_RESULT_NOCARD};
static s32 keep(s32 chan, s32 r) { if (chan == 0 || chan == 1) last_result[chan] = r; return r; }
#define CARDMount(ch, ...) keep(ch, CARDMount(ch, __VA_ARGS__))
#define CARDCheck(ch) keep(ch, CARDCheck(ch))
#define CARDCheckEx(ch, x) keep(ch, CARDCheckEx(ch, x))
#define CARDFreeBlocks(ch, ...) keep(ch, CARDFreeBlocks(ch, __VA_ARGS__))
#define CARDGetSectorSize(ch, s) keep(ch, CARDGetSectorSize(ch, s))
#define CARDGetSerialNo(ch, n) keep(ch, CARDGetSerialNo(ch, n))
#define CARDFormat(ch) keep(ch, CARDFormat(ch))
#define CARDOpen(ch, ...) keep(ch, CARDOpen(ch, __VA_ARGS__))
#define CARDFastOpen(ch, ...) keep(ch, CARDFastOpen(ch, __VA_ARGS__))
#define CARDCreate(ch, ...) keep(ch, CARDCreate(ch, __VA_ARGS__))
#define CARDDelete(ch, name) keep(ch, CARDDelete(ch, name))
#define CARDFastDelete(ch, no) keep(ch, CARDFastDelete(ch, no))
#define CARDGetStatus(ch, ...) keep(ch, CARDGetStatus(ch, __VA_ARGS__))
#define CARDSetStatus(ch, ...) keep(ch, CARDSetStatus(ch, __VA_ARGS__))
#define CARDSetAttributes(ch, ...) keep(ch, CARDSetAttributes(ch, __VA_ARGS__))
#define CARDRename(ch, ...) keep(ch, CARDRename(ch, __VA_ARGS__))
#define CARDClose(f) keep((f)->chan, CARDClose(f))
#define CARDRead(f, ...) keep((f)->chan, CARDRead(f, __VA_ARGS__))
#define CARDWrite(f, ...) keep((f)->chan, CARDWrite(f, __VA_ARGS__))

__declspec(dllimport) unsigned long long __stdcall GetTickCount64(void); /* windows.h clashes with the card headers */
static void written(void) { card_written = GetTickCount64(); }

static void card_init(void) {
    static int done;
    if (done++) return;
    char game[5] = {0}, maker[3] = {0};
    memcpy(game, ppc_host(0x80000000), 4);  /* boot info: game code and maker */
    memcpy(maker, ppc_host(0x80000004), 2);
    /* a raw card image, the format Dolphin uses too (Aurora's GCI folder loses a file right after creating it) */
    CARDSetLoadType(CARD_RAWIMAGE);
    CARDInit(game, maker);
}
PPC_NATIVE(CARDInit) {
    card_init();
    TRACE_RESULT("CARDInit");
}
/* a probe before CARDInit crashed Aurora's card code (RE Code: Veronica X) */
PPC_NATIVE(CARDProbe) { card_init(); s32 m, s; c->r[3] = CARDProbeEx((s32)c->r[3], &m, &s) >= 0; TRACE_RESULT("CARDProbe"); }
PPC_NATIVE(CARDProbeEx) {
    card_init();
    s32 m = 0, s = 0;
    s32 r = CARDProbeEx((s32)c->r[3], &m, &s);
    if (c->r[4]) st32(c->r[4], (uint32_t)m);
    if (c->r[5]) st32(c->r[5], (uint32_t)s);
    c->r[3] = (uint32_t)r;
    if (tracing()) fprintf(stderr, "card: probe memSize %d sectorSize %d\n", m, s);
    TRACE_RESULT("CARDProbeEx");
}
PPC_NATIVE(CARDMount) { card_init(); c->r[3] = (uint32_t)CARDMount((s32)c->r[3], (c->r[4] ? ppc_host(c->r[4]) : NULL), NULL); TRACE_RESULT("CARDMount"); }
/* CARDMountAsync(chan, workArea, detachCallback, attachCallback) */
PPC_NATIVE(CARDMountAsync) {
    card_init();
    s32 r = CARDMount((s32)c->r[3], NULL, NULL);
    /* no card: said at once, without the callback; anything else comes with it */
    if (r != CARD_RESULT_NOCARD) done(c->r[6], c->r[3], r), r = CARD_RESULT_READY;
    c->r[3] = (uint32_t)r;
    TRACE_RESULT("CARDMountAsync");
}
PPC_NATIVE(CARDUnmount) { CARDUnmount((s32)c->r[3]); keep((s32)c->r[3], CARD_RESULT_NOCARD); c->r[3] = 0; /* Aurora: "no card"; Paper Mario checks it */ TRACE_RESULT("CARDUnmount"); }
PPC_NATIVE(CARDCheck) { c->r[3] = (uint32_t)CARDCheck((s32)c->r[3]); TRACE_RESULT("CARDCheck"); }
PPC_NATIVE(CARDCheckAsync) { s32 r = CARDCheck((s32)c->r[3]); done(c->r[4], c->r[3], r); c->r[3] = (uint32_t)r; TRACE_RESULT("CARDCheckAsync"); }
PPC_NATIVE(CARDCheckEx) {
    s32 x = 0, r = CARDCheckEx((s32)c->r[3], &x);
    if (c->r[4]) st32(c->r[4], (uint32_t)x);
    c->r[3] = (uint32_t)r;
    TRACE_RESULT("CARDCheckEx");
}
/* CARDCheckExAsync(chan, xferBytes, callback): Pikmin 2's card check; the game's own copy waits on the EXI hardware */
PPC_NATIVE(CARDCheckExAsync) {
    s32 x = 0, r = CARDCheckEx((s32)c->r[3], &x);
    if (c->r[4]) st32(c->r[4], (uint32_t)x);
    done(c->r[5], c->r[3], r);
    c->r[3] = (uint32_t)r;
    TRACE_RESULT("CARDCheckExAsync");
}
PPC_NATIVE(CARDFreeBlocks) {
    s32 b = 0, f = 0, r = CARDFreeBlocks((s32)c->r[3], &b, &f);
    if (c->r[4]) st32(c->r[4], (uint32_t)b);
    if (c->r[5]) st32(c->r[5], (uint32_t)f);
    c->r[3] = (uint32_t)r;
    if (tracing()) fprintf(stderr, "card: free %d bytes, %d files\n", b, f);
    TRACE_RESULT("CARDFreeBlocks");
}
PPC_NATIVE(CARDGetSectorSize) {
    u32 s = 0;
    s32 r = CARDGetSectorSize((s32)c->r[3], &s);
    if (c->r[4]) st32(c->r[4], s);
    c->r[3] = (uint32_t)r;
    TRACE_RESULT("CARDGetSectorSize");
}
PPC_NATIVE(CARDGetMemSize) { /* megabits; SSX takes a card without it for no card */
    s32 m = 0, s = 0, r = CARDProbeEx((s32)c->r[3], &m, &s);
    if (c->r[4]) st16(c->r[4], (uint16_t)m);
    c->r[3] = (uint32_t)r;
    TRACE_RESULT("CARDGetMemSize");
}
PPC_NATIVE(CARDGetEncoding) {
    u16 e = 0;
    s32 r = CARDGetEncoding((s32)c->r[3], &e);
    if (c->r[4]) st16(c->r[4], e);
    c->r[3] = (uint32_t)r;
    TRACE_RESULT("CARDGetEncoding");
}
PPC_NATIVE(CARDGetSerialNo) {
    u64 n = 0;
    s32 r = CARDGetSerialNo((s32)c->r[3], &n);
    if (c->r[4]) st64(c->r[4], n);
    c->r[3] = (uint32_t)r;
    TRACE_RESULT("CARDGetSerialNo");
}
PPC_NATIVE(CARDGetResultCode) { c->r[3] = (uint32_t)(c->r[3] < 2 ? last_result[c->r[3]] : CARD_RESULT_FATAL_ERROR); TRACE_RESULT("CARDGetResultCode"); }
PPC_NATIVE(CARDFormat) { c->r[3] = (uint32_t)CARDFormat((s32)c->r[3]); TRACE_RESULT("CARDFormat"); }
PPC_NATIVE(CARDFormatAsync) { s32 r = CARDFormat((s32)c->r[3]); done(c->r[4], c->r[3], r); c->r[3] = (uint32_t)r; TRACE_RESULT("CARDFormatAsync"); }

/* CARDOpen(chan, fileName, fileInfo) / CARDFastOpen(chan, fileNo, fileInfo) */
PPC_NATIVE(CARDOpen) {
    CARDFileInfo* f = file_in(c->r[5]);
    s32 r = CARDOpen((s32)c->r[3], guest_name(c->r[4]), f);
    file_out(c->r[5], f);
    c->r[3] = (uint32_t)r;
    TRACE_RESULT("CARDOpen");
}
PPC_NATIVE(CARDFastOpen) {
    CARDFileInfo* f = file_in(c->r[5]);
    s32 r = CARDFastOpen((s32)c->r[3], (s32)c->r[4], f);
    file_out(c->r[5], f);
    c->r[3] = (uint32_t)r;
    TRACE_RESULT("CARDFastOpen");
}
PPC_NATIVE(CARDClose) {
    CARDFileInfo* f = file_in(c->r[3]);
    s32 r = CARDClose(f);
    file_out(c->r[3], f);
    c->r[3] = (uint32_t)r;
    TRACE_RESULT("CARDClose");
}
/* CARDCreate(chan, fileName, size, fileInfo) [, callback] */
static s32 create(PPCContext* c) {
    CARDFileInfo* f = file_in(c->r[6]);
    s32 r = CARDCreate((s32)c->r[3], guest_name(c->r[4]), c->r[5], f);
    written();
    file_out(c->r[6], f);
    return r;
}
PPC_NATIVE(CARDCreate) { c->r[3] = (uint32_t)create(c); TRACE_RESULT("CARDCreate"); }
PPC_NATIVE(CARDCreateAsync) { uint32_t cb = c->r[7], ch = c->r[3]; s32 r = create(c); done(cb, ch, r); c->r[3] = (uint32_t)r; TRACE_RESULT("CARDCreateAsync"); }
/* CARDRead / CARDWrite(fileInfo, addr, length, offset) [, callback] */
static s32 rw(PPCContext* c, int write) {
    CARDFileInfo* f = file_in(c->r[3]);
    s32 r = write ? CARDWrite(f, ppc_host(c->r[4]), (s32)c->r[5], (s32)c->r[6])
                  : CARDRead(f, ppc_host(c->r[4]), (s32)c->r[5], (s32)c->r[6]);
    if (write) written();
    file_out(c->r[3], f);
    return r;
}
PPC_NATIVE(CARDRead) { c->r[3] = (uint32_t)rw(c, 0); TRACE_RESULT("CARDRead"); }
PPC_NATIVE(CARDWrite) { c->r[3] = (uint32_t)rw(c, 1); TRACE_RESULT("CARDWrite"); }
PPC_NATIVE(CARDReadAsync) { uint32_t cb = c->r[7], ch = ld32(c->r[3]); s32 r = rw(c, 0); done(cb, ch, r); c->r[3] = (uint32_t)r; TRACE_RESULT("CARDReadAsync"); }
PPC_NATIVE(CARDWriteAsync) { uint32_t cb = c->r[7], ch = ld32(c->r[3]); s32 r = rw(c, 1); done(cb, ch, r); c->r[3] = (uint32_t)r; TRACE_RESULT("CARDWriteAsync"); }
PPC_NATIVE(CARDDelete) { written(); c->r[3] = (uint32_t)CARDDelete((s32)c->r[3], guest_name(c->r[4])); TRACE_RESULT("CARDDelete"); }
PPC_NATIVE(CARDDeleteAsync) {
    s32 r = CARDDelete((s32)c->r[3], guest_name(c->r[4]));
    written();
    done(c->r[5], c->r[3], r);
    c->r[3] = (uint32_t)r;
    TRACE_RESULT("CARDDeleteAsync");
}
/* CARDFastDelete(chan, fileNo): Bomberman Land 2 replaces its old save by number */
PPC_NATIVE_LATE(CARDFastDelete) { written(); c->r[3] = (uint32_t)CARDFastDelete((s32)c->r[3], (s32)c->r[4]); TRACE_RESULT("CARDFastDelete"); }
/* CARDFastDeleteAsync(chan, fileNo, callback): Crazy Taxi replaces its old save by number */
PPC_NATIVE(CARDFastDeleteAsync) {
    s32 r = CARDFastDelete((s32)c->r[3], (s32)c->r[4]);
    written();
    done(c->r[5], c->r[3], r);
    c->r[3] = (uint32_t)r;
    TRACE_RESULT("CARDFastDeleteAsync");
}
/* CARDGetStatus / CARDSetStatus(chan, fileNo, stat) [, callback] */
PPC_NATIVE(CARDGetStatus) {
    CARDStat s;
    memset(&s, 0, sizeof s);
    s32 r = CARDGetStatus((s32)c->r[3], (s32)c->r[4], &s);
    if (r >= 0) stat_out(c->r[5], &s);
    c->r[3] = (uint32_t)r;
    TRACE_RESULT("CARDGetStatus");
}
/* The console then writes where the banner and icons lie in the game's own copy: Bomberman Jetters copies its icon by them */
static s32 set_status(PPCContext* c) {
    CARDStat s;
    stat_in(c->r[5], &s);
    s32 r = CARDSetStatus((s32)c->r[3], (s32)c->r[4], &s);
    written();
    memset(&s, 0, sizeof s);
    if (r >= 0 && CARDGetStatus((s32)c->r[3], (s32)c->r[4], &s) >= 0) stat_offsets_out(c->r[5], &s);
    return r;
}
PPC_NATIVE(CARDSetStatus) { c->r[3] = (uint32_t)set_status(c); TRACE_RESULT("CARDSetStatus"); }
PPC_NATIVE(CARDSetStatusAsync) {
    s32 r = set_status(c);
    done(c->r[6], c->r[3], r);
    c->r[3] = (uint32_t)r;
    TRACE_RESULT("CARDSetStatusAsync");
}
/* CARDSetAttributesAsync(chan, fileNo, attr, callback): the attributes are not kept (Aurora has none), but the
   game's own copy fails on a card it never mounted, and Budokai then calls the card damaged */
PPC_NATIVE(CARDSetAttributesAsync) {
    s32 r = CARDSetAttributes((s32)c->r[3], (s32)c->r[4], (u8)c->r[5]);
    done(c->r[6], c->r[3], r);
    c->r[3] = (uint32_t)r;
    TRACE_RESULT("CARDSetAttributesAsync");
}
/* CARDGetAttributes(chan, fileNo, attr*): Pokemon Colosseum adds "no copy, no move" to those of its new save.
   shortcut: always those CARDCreate gives (public); keep the ones set once Aurora stores them, if a game reads them back */
PPC_NATIVE_LATE(CARDGetAttributes) {
    CARDStat s;
    s32 r = CARDGetStatus((s32)c->r[3], (s32)c->r[4], &s);
    if (r >= 0) st8(c->r[5], CARD_ATTR_PUBLIC);
    c->r[3] = (uint32_t)r;
    TRACE_RESULT("CARDGetAttributes");
}
/* CARDRename(chan, oldName, newName) [, callback]: Metroid Prime saves to a temporary file and renames it */
PPC_NATIVE(CARDRename) { written(); c->r[3] = (uint32_t)CARDRename((s32)c->r[3], guest_name(c->r[4]), guest_name(c->r[5])); TRACE_RESULT("CARDRename"); }
PPC_NATIVE(CARDRenameAsync) {
    s32 r = CARDRename((s32)c->r[3], guest_name(c->r[4]), guest_name(c->r[5]));
    written();
    done(c->r[6], c->r[3], r);
    c->r[3] = (uint32_t)r;
    TRACE_RESULT("CARDRenameAsync");
}
PPC_NATIVE(EXIProbe) { c->r[3] = 0; }
PPC_NATIVE(EXIProbeEx) { c->r[3] = (uint32_t)-1; }
/* EXIGetID(chan, dev, u32* id): nothing on the EXI ports (the memory card is native, see above) */
PPC_NATIVE(EXIGetID) { st32(c->r[5], 0); c->r[3] = 0; }
