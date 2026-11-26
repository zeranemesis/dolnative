/* MusyX in native code. The game's own sound library (msm for Hudson, others elsewhere) stays translated
   and calls MusyX's API; these natives hand those calls to MusyX's PC build, which mixes in software on
   its own audio thread instead of the console's DSP. Data stays where the game put it:
   - sndPushGroup: the PC build byte-swaps project, sample directory and pool in place and copies the
     samples. The game reads each group fresh from the disc before pushing it, so that is safe.
   - songs: the PC build reads them native-endian, so a copy is swapped (as PartyBoard's msm does).
   shortcut: no 3D emitters, no aux effects (reverb/chorus) and no streams yet: they need the game's
   structures or callbacks on the audio thread. The calls succeed and do nothing. */
#include <stdlib.h>
#include <musyx/musyx.h>
#include <musyx/seq.h>
#include "runtime.h"

static void* host(uint32_t a) { return a ? ppc_host(a) : NULL; }

/* Every call into MusyX lets go of the guest lock: MusyX may be waiting in its audio thread, holding its
   own lock, to run a guest stream callback (see ppc_park). */
#define MX(expr) (ppc_park(), _mx_tmp = (uint32_t)(expr), ppc_unpark(), _mx_tmp)
#define MXV(stmt) do { ppc_park(); stmt; ppc_unpark(); } while (0)
static uint32_t _mx_tmp;

static int tracing(void) { static int t = -1; if (t < 0) t = getenv("DOLN_TRACE_SND") != NULL; return t; }
#define TRACE(...) do { if (tracing()) fprintf(stderr, "snd: " __VA_ARGS__); } while (0)

static void* host_malloc(size_t n) { return malloc(n); }
static void host_free(void* p) { free(p); }

PPC_NATIVE(sndSetHooks) {
    (void)c;
    static SND_HOOKS hooks = {host_malloc, host_free}; /* the game's allocator stays the game's */
    MXV(sndSetHooks(&hooks));
}
PPC_NATIVE(sndInit) {
    c->r[3] = MX(sndInit((u8)c->r[3], (u8)c->r[4], (u8)c->r[5], (u8)c->r[6], c->r[7], c->r[8]));
    TRACE("init -> %d\n", (int)c->r[3]);
}
PPC_NATIVE(sndQuit) { (void)c; MXV(sndQuit()); }
PPC_NATIVE(sndIsInstalled) { c->r[3] = MX(sndIsInstalled()); }
PPC_NATIVE(sndOutputMode) { MXV(sndOutputMode((SND_OUTPUTMODE)c->r[3])); }
PPC_NATIVE(sndVolume) { MXV(sndVolume((u8)c->r[3], (u16)c->r[4], (u8)c->r[5])); }
PPC_NATIVE(sndMasterVolume) { MXV(sndMasterVolume((u8)c->r[3], (u16)c->r[4], (u8)c->r[5], (u8)c->r[6])); }

/* sndPushGroup(prj, gid, samples, sdir, pool) */
PPC_NATIVE(sndPushGroup) {
    uint32_t gid = c->r[4];
    c->r[3] = MX(sndPushGroup(host(c->r[3]), (SND_GROUPID)c->r[4], host(c->r[5]), host(c->r[6]), host(c->r[7])));
    TRACE("push group %u -> %u\n", gid, c->r[3]);
}
PPC_NATIVE(sndPopGroup) { c->r[3] = MX(sndPopGroup()); }

/* SND_PARAMETER_INFO on the console: u8 numPara; SND_PARAMETER* paraArray (at 4);
   SND_PARAMETER (MusyX 1.5): u8 ctrl; union { u8 value7; u16 value14 } (at 2): 4 bytes */
static SND_PARAMETER_INFO* para_info(uint32_t g, SND_PARAMETER_INFO* out, SND_PARAMETER* arr, int max) {
    if (!g) return NULL;
    uint32_t n = ld8(g), a = ld32(g + 4);
    if ((int)n > max) n = (uint32_t)max;
    for (uint32_t i = 0; i < n; i++) {
        arr[i].ctrl = ld8(a + 4 * i);
        /* MusyX reads 14-bit values for controllers < 0x40, 0x80 and 0x84 (snd_synthapi.c), 7-bit otherwise */
        if (arr[i].ctrl < 0x40 || arr[i].ctrl == 0x80 || arr[i].ctrl == 0x84) arr[i].paraData.value14 = ld16(a + 4 * i + 2);
        else arr[i].paraData.value7 = ld8(a + 4 * i + 2);
    }
    out->numPara = (u8)n;
    out->paraArray = arr;
    return out;
}

/* sndFXStartParaInfo(fid, vol, pan, studio, paraInfo) */
PPC_NATIVE(sndFXStartParaInfo) {
    SND_PARAMETER_INFO info;
    SND_PARAMETER arr[32];
    uint32_t fid = c->r[3];
    SND_PARAMETER_INFO* pi = para_info(c->r[7], &info, arr, 32); /* guest memory: read under the lock */
    c->r[3] = MX(sndFXStartParaInfo((SND_FXID)c->r[3], (u8)c->r[4], (u8)c->r[5], (u8)c->r[6], pi));
    TRACE("fx %u -> %08X\n", fid, c->r[3]);
}
PPC_NATIVE(sndFXKeyOff) { c->r[3] = MX(sndFXKeyOff(c->r[3])); }
PPC_NATIVE(sndFXCtrl) { c->r[3] = MX(sndFXCtrl(c->r[3], (u8)c->r[4], (u8)c->r[5])); }
PPC_NATIVE(sndFXCtrl14) { c->r[3] = MX(sndFXCtrl14(c->r[3], (u8)c->r[4], (u16)c->r[5])); }
PPC_NATIVE(sndFXCheck) { c->r[3] = MX(sndFXCheck(c->r[3])); }
PPC_NATIVE(sndSendMessage) { c->r[3] = MX(sndSendMessage(c->r[3], (s32)c->r[4])); }

/* ---- songs: a native-endian copy per song image */
static uint32_t sw32(uint32_t v) { return __builtin_bswap32(v); }
static uint16_t sw16(uint16_t v) { return __builtin_bswap16(v); }
#define SWAP32(x) ((x) = sw32(x))
#define SWAP16(x) ((x) = sw16(x))

static int fits(uint32_t off, uint32_t size, uint32_t need) { return off <= size && need <= size - off; }

/* msmMusSwapSongData (PartyBoard, src/msm/msmmus.c), returning how far it read: the copy is cut there. */
static uint32_t swap_song(uint8_t* base, uint32_t size) {
    ARR* arr = (ARR*)base;
    uint32_t end = sizeof *arr;
    SWAP32(arr->tTab); SWAP32(arr->pTab); SWAP32(arr->tmTab); SWAP32(arr->mTrack); SWAP32(arr->info);
    if (arr->info & 0x80000000u) {
        for (int t = 0; t < 16; t++) SWAP32(arr->loopPoint[t]);
        SWAP32(arr->tsTab);
    } else {
        SWAP32(arr->loopPoint[0]);
    }
    if (!fits(arr->tTab, size, 64 * 4) || !fits(arr->pTab, size, 4)) return size;
    uint32_t* tracks = (uint32_t*)(base + arr->tTab);
    uint32_t maxPattern = 0;
    for (int t = 0; t < 64; t++) SWAP32(tracks[t]);
    if (arr->tTab + 256 > end) end = arr->tTab + 256;
    for (int t = 0; t < 64; t++) {
        uint32_t off = tracks[t];
        if (!off || off >= arr->pTab || !fits(off, size, sizeof(TENTRY))) continue;
        uint32_t stop = arr->pTab;
        for (int k = 0; k < 64; k++) if (tracks[k] > off && tracks[k] < stop) stop = tracks[k];
        TENTRY* e = (TENTRY*)(base + off);
        while ((uint8_t*)e + sizeof *e <= base + stop) {
            SWAP32(e->time);
            SWAP16(e->pattern);
            if (e->pattern == 0xFFFE) { SWAP16(*(u16*)&e->transpose); e++; break; }
            if (e->pattern == 0xFFFF) { e++; break; }
            if (e->pattern > maxPattern) maxPattern = e->pattern;
            e++;
        }
        if ((uint32_t)((uint8_t*)e - base) > end) end = (uint32_t)((uint8_t*)e - base);
    }
    if (maxPattern > 2048 || !fits(arr->pTab, size, (maxPattern + 1) * 4)) return size;
    uint32_t* patterns = (uint32_t*)(base + arr->pTab);
    for (uint32_t p = 0; p <= maxPattern; p++) SWAP32(patterns[p]);
    if (arr->pTab + (maxPattern + 1) * 4 > end) end = arr->pTab + (maxPattern + 1) * 4;
    for (uint32_t p = 0; p <= maxPattern; p++) {
        uint32_t off = patterns[p];
        if (!off || !fits(off, size, sizeof(SEQ_PATTERN))) continue;
        uint32_t stop = size;
        for (uint32_t k = 0; k <= maxPattern; k++) if (patterns[k] > off && patterns[k] < stop) stop = patterns[k];
        SEQ_PATTERN* pat = (SEQ_PATTERN*)(base + off);
        SWAP32(pat->headerLen); SWAP32(pat->pitchBend); SWAP32(pat->modulation);
        if (pat->pitchBend > off && pat->pitchBend < stop) stop = pat->pitchBend;
        if (pat->modulation > off && pat->modulation < stop) stop = pat->modulation;
        NOTE_DATA* n = (NOTE_DATA*)&pat->noteData;
        while ((uint8_t*)n + 4 <= base + stop) {
            SWAP16(n->time);
            if (n->key == 0xFF && n->velocity == 0xFF) { n = (NOTE_DATA*)((uint8_t*)n + 4); break; }
            if ((n->key & 0x80) || (n->key | n->velocity) == 0) {
                n = (NOTE_DATA*)((uint8_t*)n + 4);
            } else {
                if ((uint8_t*)n + sizeof *n > base + stop) break;
                SWAP16(n->length);
                n++;
            }
        }
        uint32_t reached = (uint32_t)((uint8_t*)n - base);
        if (pat->pitchBend > reached) reached = pat->pitchBend + 0x1000; /* controller data after the notes */
        if (pat->modulation > reached) reached = pat->modulation + 0x1000;
        if (reached > end) end = reached;
    }
    if (arr->mTrack && fits(arr->mTrack, size, sizeof(MTRACK_DATA))) {
        MTRACK_DATA* tm = (MTRACK_DATA*)(base + arr->mTrack);
        while ((uint8_t*)tm + sizeof *tm <= base + size) {
            SWAP32(*(u32*)&tm->time);
            SWAP32(tm->bpm);
            tm++;
            if (tm[-1].time == -1) break;
        }
        if ((uint32_t)((uint8_t*)tm - base) > end) end = (uint32_t)((uint8_t*)tm - base);
    }
    return end < size ? end : size;
}

typedef struct { uint32_t guest; uint64_t hash; uint8_t* copy; } Song;
static Song songs[256];
static int nsongs;

static uint64_t hash_bytes(const uint8_t* p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

static void* song_copy(uint32_t g) {
    if (!g) return NULL;
    uint32_t phys = g & 0x01FFFFFF, window = 0x01800000 - phys;
    if (window > 0x100000) window = 0x100000; /* a song is far smaller than 1 MiB */
    uint64_t h = hash_bytes(ppc_host(g), 4096 < window ? 4096 : window);
    for (int i = 0; i < nsongs; i++)
        if (songs[i].guest == g && songs[i].hash == h) return songs[i].copy;
    uint8_t* copy = malloc(window);
    memcpy(copy, ppc_host(g), window);
    uint32_t used = swap_song(copy, window);
    copy = realloc(copy, used + 0x100);
    Song* s = &songs[nsongs < 256 ? nsongs++ : (int)(h % 256)];
    s->guest = g;
    s->hash = h;
    s->copy = copy; /* kept: a playing sequence still reads it */
    return copy;
}

/* SND_PLAYPARA on the console: u32 flags; u32 trackMute[2]; u16 speed (0xC); u16 volume.time (0xE);
   u8 volume.target (0x10); u8 numSeqVolDef (0x11); SND_SEQVOLDEF* seqVolDef (0x14); u8 numFaded (0x18);
   u8* faded (0x1C) */
PPC_NATIVE(sndSeqPlayEx) {
    uint32_t g = c->r[6];
    SND_PLAYPARA para, *pp = NULL;
    SND_SEQVOLDEF defs[64];
    if (g) {
        memset(&para, 0, sizeof para);
        para.flags = ld32(g);
        para.trackMute[0] = ld32(g + 4);
        para.trackMute[1] = ld32(g + 8);
        para.speed = ld16(g + 0xC);
        para.volume.time = ld16(g + 0xE);
        para.volume.target = ld8(g + 0x10);
        para.numSeqVolDef = ld8(g + 0x11);
        if (para.numSeqVolDef > 64) para.numSeqVolDef = 64;
        for (int i = 0; i < para.numSeqVolDef; i++) memcpy(&defs[i], ppc_host(ld32(g + 0x14) + 2 * i), 2);
        para.seqVolDef = defs;
        para.numFaded = ld8(g + 0x18);
        para.faded = para.numFaded ? host(ld32(g + 0x1C)) : NULL;
        pp = &para;
    }
    uint32_t sg = c->r[3], sid = c->r[4];
    void* song = song_copy(c->r[5]);
    c->r[3] = MX(sndSeqPlayEx((SND_GROUPID)c->r[3], (SND_SONGID)c->r[4], song, pp, (u8)c->r[7]));
    TRACE("seq group %u song %u -> %08X\n", sg, sid, c->r[3]);
}
PPC_NATIVE(sndSeqStop) { MXV(sndSeqStop(c->r[3])); }
PPC_NATIVE(sndSeqPause) { MXV(sndSeqPause(c->r[3])); }
PPC_NATIVE(sndSeqContinue) { MXV(sndSeqContinue(c->r[3])); }
PPC_NATIVE(sndSeqVolume) { MXV(sndSeqVolume((u8)c->r[3], (u16)c->r[4], c->r[5], (u8)c->r[6])); }
PPC_NATIVE(sndSeqSpeed) { MXV(sndSeqSpeed(c->r[3], (u16)c->r[4])); }
PPC_NATIVE(sndSeqMute) { MXV(sndSeqMute(c->r[3], c->r[4], c->r[5])); }
PPC_NATIVE(sndSeqGetValid) { c->r[3] = MX(sndSeqGetValid(c->r[3])); }
PPC_NATIVE(sndSeqGetMidiCtrl) { c->r[3] = MX(sndSeqGetMidiCtrl(c->r[3], (u8)c->r[4], (u8)c->r[5])); }

/* ---- not yet: aux effects, 3D, streams (see the shortcut above) */
PPC_NATIVE(sndSetAuxProcessingCallbacks) { (void)c; }
PPC_NATIVE(sndAuxCallbackPrepareReverbSTD) { c->r[3] = 1; }
PPC_NATIVE(sndAuxCallbackPrepareReverbHI) { c->r[3] = 1; }
PPC_NATIVE(sndAuxCallbackPrepareChorus) { c->r[3] = 1; }
PPC_NATIVE(sndAuxCallbackPrepareDelay) { c->r[3] = 1; }
PPC_NATIVE(sndAuxCallbackShutdownReverbSTD) { c->r[3] = 1; }
PPC_NATIVE(sndAuxCallbackShutdownReverbHI) { c->r[3] = 1; }
PPC_NATIVE(sndAuxCallbackShutdownChorus) { c->r[3] = 1; }
PPC_NATIVE(sndAuxCallbackShutdownDelay) { c->r[3] = 1; }
PPC_NATIVE(sndAuxCallbackUpdateSettingsDelay) { c->r[3] = 1; }
PPC_NATIVE(sndAddEmitterParaEx) { c->r[3] = SND_ID_ERROR; }
PPC_NATIVE(sndUpdateEmitter) { c->r[3] = 0; }
PPC_NATIVE(sndRemoveEmitter) { c->r[3] = 1; }
PPC_NATIVE(sndCheckEmitter) { c->r[3] = 0; }
PPC_NATIVE(sndEmitterVoiceID) { c->r[3] = SND_ID_ERROR; }
PPC_NATIVE(sndAddListenerEx) { c->r[3] = 1; }
PPC_NATIVE(sndUpdateListener) { c->r[3] = 1; }
PPC_NATIVE(sndRemoveListener) { c->r[3] = 1; }
/* ---- streams. MusyX asks for more data from its audio thread; the game's callback runs there, on an
   interrupt context of its own (a separate guest stack), holding the guest lock: as on the console, where
   it runs from the audio interrupt between two instructions of the game. */
typedef struct { uint32_t guest_buf, func, user; uint8_t* host_buf; } Stream;
static Stream streams[64];
static PPCContext irq_ctx;
static uint32_t irq_stack;

static u32 stream_update(void* b1, u32 len1, void* b2, u32 len2, u32 idx) {
    Stream* s = &streams[idx];
    ppc_guest_enter();
    PPCContext* saved = ppc_current;
    PPCContext* main = saved;
    irq_ctx.r[1] = irq_stack;
    irq_ctx.r[2] = main->r[2];   /* small-data bases */
    irq_ctx.r[13] = main->r[13];
    memcpy(irq_ctx.gqr, main->gqr, sizeof irq_ctx.gqr);
    irq_ctx.r[3] = b1 ? s->guest_buf + (uint32_t)((uint8_t*)b1 - s->host_buf) : 0;
    irq_ctx.r[4] = len1;
    irq_ctx.r[5] = b2 ? s->guest_buf + (uint32_t)((uint8_t*)b2 - s->host_buf) : 0;
    irq_ctx.r[6] = len2;
    irq_ctx.r[7] = s->user;
    ppc_current = &irq_ctx;
    ppc_call_indirect(&irq_ctx, s->func);
    ppc_current = saved;
    u32 r = irq_ctx.r[3];
    ppc_guest_leave();
    return r;
}

/* sndStreamAllocEx(prio, buffer, samples, frq, vol, pan, span, auxa | stack: auxb, studio, flags,
   updateFunction, user, adpcmInfo) */
PPC_NATIVE(sndStreamAllocEx) {
    uint32_t sp = c->r[1];
    uint32_t auxb = ld32(sp + 8), studio = ld32(sp + 12), flags = ld32(sp + 16), func = ld32(sp + 20),
             user = ld32(sp + 24), adpcm = ld32(sp + 28);
    if (!irq_stack) irq_stack = native_alloc(0x8000) + 0x8000 - 0x40;
    int idx = -1;
    for (int i = 0; i < 64; i++) if (!streams[i].func) { idx = i; break; }
    if (idx < 0 || adpcm) { c->r[3] = SND_ID_ERROR; return; } /* shortcut: adpcmInfo at alloc time: none in MP4 */
    streams[idx] = (Stream){c->r[4], func, user, host(c->r[4])};
    c->r[3] = MX(sndStreamAllocEx((u8)c->r[3], streams[idx].host_buf, c->r[5], c->r[6], (u8)c->r[7], (u8)c->r[8],
                                  (u8)c->r[9], (u8)c->r[10], (u8)auxb, (u8)studio, flags, stream_update, (u32)idx, NULL));
    if (c->r[3] == SND_ID_ERROR) streams[idx].func = 0;
    TRACE("stream alloc -> %08X\n", c->r[3]);
}
PPC_NATIVE(sndStreamFree) { MXV(sndStreamFree(c->r[3])); }
PPC_NATIVE(sndStreamActivate) { c->r[3] = MX(sndStreamActivate(c->r[3])); }
PPC_NATIVE(sndStreamDeactivate) { MXV(sndStreamDeactivate(c->r[3])); }
PPC_NATIVE(sndStreamFrq) { MXV(sndStreamFrq(c->r[3], c->r[4])); }
PPC_NATIVE(sndStreamMixParameterEx) {
    MXV(sndStreamMixParameterEx(c->r[3], (u8)c->r[4], (u8)c->r[5], (u8)c->r[6], (u8)c->r[7], (u8)c->r[8]));
}
/* SND_ADPCMSTREAM_INFO: s16 coefTab[8][2], big-endian in the game */
PPC_NATIVE(sndStreamADPCMParameter) {
    SND_ADPCMSTREAM_INFO info;
    for (int i = 0; i < 16; i++) ((s16*)info.coefTab)[i] = (s16)ld16(c->r[4] + 2 * i);
    MXV(sndStreamADPCMParameter(c->r[3], &info));
}
PPC_NATIVE(sndStreamARAMUpdate) { MXV(sndStreamARAMUpdate(c->r[3], c->r[4], c->r[5], c->r[6], c->r[7])); }
