/* MusyX in native code. The game's own sound library (msm for Hudson, others elsewhere) stays translated
   and calls MusyX's API; these natives hand those calls to MusyX's PC build, which mixes in software on
   its own audio thread instead of the console's DSP. Data stays where the game put it:
   - sndPushGroup: the PC build byte-swaps project, sample directory and pool in place and copies the
     samples. The game reads each group fresh from the disc before pushing it, so that is safe.
   - songs: the PC build reads them native-endian, so a copy is swapped (as PartyBoard's msm does).
   - effect settings, emitters and listeners: host twins of the game's objects.
   - streams: the game's fill callback runs from MusyX's audio thread under the guest lock. */
#include <stdlib.h>
#include <musyx/musyx.h>
#include <musyx/seq.h>
#include <musyx/synthdata.h>
#include "runtime.h"

static void* host(uint32_t a) { return a ? ppc_host(a) : NULL; }

/* Every call into MusyX lets go of the guest lock: MusyX may be waiting in its audio thread, holding its
   own lock, to run a guest stream callback (see ppc_park). */
static volatile int mx_masked; /* a call made with the console's interrupts off: no stream callback until it ends */
static void mx_enter(void) { mx_masked = !(ppc_current->msr & 0x8000); ppc_park(); }
static uint32_t mx_leave(uint32_t r) { ppc_unpark(); mx_masked = 0; return r; }
extern int ppc_redrawing; /* an image added: its memory is a temporary one, the audio thread must not see it, and its sounds are played */
#define MX(expr) (ppc_redrawing ? 0u : (mx_enter(), mx_leave((uint32_t)(expr))))
extern uint32_t ai_callback;
#define MXV(stmt) do { if (ppc_redrawing) break; mx_enter(); stmt; mx_leave(0); } while (0)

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
    extern int musyx_active;
    extern uint32_t ai_callback;
    musyx_active = 1;
    ai_callback = PPC_NOP_FUNC; /* MusyX takes the AI callback back, as salInitAi does: Pac-Man World 2 restarts MusyX, then
                                   hooks its movie player again; it got its own hook as the previous one and called itself for ever */
    /* sndInit(voices, music, sfx, studios, flags, aram size). The oldest MusyX (Super Monkey Ball) has no studios argument
       and always makes 8: its code never takes the byte out of r6 */
    uint32_t code = ppc_func_addr("sndInit"), studios = 8, *arg = &c->r[6];
    for (int i = 0; i < 32; i++)
        if (ld32(code + 4 * i) == 0x54C0063E) { studios = (u8)*arg++; break; } /* clrlwi r0,r6,24 */
    c->r[3] = MX(sndInit((u8)c->r[3], (u8)c->r[4], (u8)c->r[5], (u8)studios, arg[0], arg[1]));
    TRACE("init -> %d\n", (int)c->r[3]);
}
PPC_NATIVE(sndQuit) {
    extern uint32_t ai_callback;
    (void)c;
    ai_callback = PPC_NOP_FUNC; /* salExitAi: AIRegisterDMACallback(NULL) */
    MXV(sndQuit());
}
PPC_NATIVE_LATE(sndSilence) { (void)c; MXV(sndSilence()); } /* Doshin: stops everything when a scene changes */
PPC_NATIVE_LATE(sndIsIdle) { c->r[3] = MX(sndIsIdle()); } /* Dr. Mario (Puzzle Collection) */
PPC_NATIVE_LATE(sndSetMaxVoices) { MXV(sndSetMaxVoices((u8)c->r[3], (u8)c->r[4])); }
PPC_NATIVE_LATE(sndFXAssignVolGroup2FXId) { c->r[3] = MX(sndFXAssignVolGroup2FXId((SND_FXID)c->r[3], (u8)c->r[4])); }
PPC_NATIVE(sndIsInstalled) { c->r[3] = MX(sndIsInstalled()); }
PPC_NATIVE(sndOutputMode) { MXV(sndOutputMode((SND_OUTPUTMODE)c->r[3])); }
PPC_NATIVE(sndVolume) {
    TRACE("volume %u time %u group %u\n", (u8)c->r[3], (u16)c->r[4], (u8)c->r[5]);
    MXV(sndVolume((u8)c->r[3], (u16)c->r[4], (u8)c->r[5]));
}
PPC_NATIVE(sndMasterVolume) {
    TRACE("master volume %u time %u music %u fx %u\n", (u8)c->r[3], (u16)c->r[4], (u8)c->r[5], (u8)c->r[6]);
    MXV(sndMasterVolume((u8)c->r[3], (u16)c->r[4], (u8)c->r[5], (u8)c->r[6]));
}

/* Samples the game reads itself, piece by piece: void* callback(offset, length) */
static uint32_t upload_cb, upload_chunk;
PPC_NATIVE(aramSetUploadCallback) { upload_cb = c->r[3]; upload_chunk = (c->r[4] + 31) & ~31u; }
void* PartyBoard_SampleFetch(u32 size) {
    if (!upload_cb || !upload_chunk) return NULL;
    uint8_t* out = malloc(size);
    if (!out) return NULL;
    ppc_unpark(); /* called inside MX() by the game's own thread */
    PPCContext* c = ppc_current;
    for (u32 at = 0; at < size;) {
        u32 n = size - at < upload_chunk ? size - at : upload_chunk;
        c->r[3] = at;
        c->r[4] = (n + 31) & ~31u;
        ppc_call_indirect(c, upload_cb);
        if (!c->r[3]) { free(out); out = NULL; break; }
        memcpy(out + at, ppc_host(c->r[3]), n);
        at += n;
    }
    ppc_park();
    return out;
}

/* sndPushGroup(prj, gid, samples, sdir, pool) */
PPC_NATIVE(sndPushGroup) {
    uint32_t gid = c->r[4];
    TRACE("push group %u: project %08X (%08X %08X) samples %08X dir %08X pool %08X\n", gid, c->r[3], ld32(c->r[3]),
          ld32(c->r[3] + 8), c->r[5], c->r[6], c->r[7]);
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

/* sndFXStartEx(fid, vol, pan, studio) */
PPC_NATIVE(sndFXStartEx) {
    const SND_FXID fid = (SND_FXID)c->r[3];
    c->r[3] = MX(sndFXStartEx(fid, (u8)c->r[4], (u8)c->r[5], (u8)c->r[6]));
    if (tracing()) {
        extern FX_TAB* dataGetFX(u16 fid);
        const FX_TAB* fx = dataGetFX(fid);
        TRACE("fx %u vol %u pan %u studio %u from %08X macro %u group %u -> %08X\n",
              fid, (u8)c->r[4], (u8)c->r[5], (u8)c->r[6], c->lr,
              fx ? fx->macro : 0xffffu, fx ? fx->vGroup : 0xffu, c->r[3]);
    }
}
/* sndFXStartParaInfo(fid, vol, pan, studio, paraInfo) */
PPC_NATIVE(sndFXStartParaInfo) {
    SND_PARAMETER_INFO info;
    SND_PARAMETER arr[32];
    uint32_t fid = c->r[3];
    SND_PARAMETER_INFO* pi = para_info(c->r[7], &info, arr, 32); /* guest memory: read under the lock */
    if (!pi) { info.numPara = 0; info.paraArray = arr; pi = &info; } /* NULL: read at address 0 on the console */
    c->r[3] = MX(sndFXStartParaInfo((SND_FXID)c->r[3], (u8)c->r[4], (u8)c->r[5], (u8)c->r[6], pi));
    if (tracing()) {
        char ps[256] = "";
        for (int i = 0, n = 0; pi && i < pi->numPara && n < 200; i++)
            n += snprintf(ps + n, sizeof ps - n, " %02X:%u", arr[i].ctrl,
                          arr[i].ctrl < 0x40 || arr[i].ctrl == 0x80 || arr[i].ctrl == 0x84 ? arr[i].paraData.value14
                                                                                             : arr[i].paraData.value7);
        TRACE("fx %u vol %u pan %u studio %u para%s -> %08X\n", fid, (u8)c->r[4], (u8)c->r[5], (u8)c->r[6], ps, c->r[3]);
        extern FX_TAB* dataGetFX(u16 fid);
        FX_TAB* fx = dataGetFX((u16)fid); /* its table entry: voice limit, default volume */
        if (fx) TRACE("  fx tab macro %u prio %u maxVoices %u vol %u pan %u key %u vGroup %u\n", fx->macro, fx->priority,
                      fx->maxVoices, fx->volume, fx->panning, fx->key, fx->vGroup);
    }
}
PPC_NATIVE(sndFXKeyOff) { c->r[3] = MX(sndFXKeyOff(c->r[3])); }
PPC_NATIVE(sndFXCtrl) {
    TRACE("fx ctrl %08X %02X %u\n", c->r[3], (u8)c->r[4], (u8)c->r[5]);
    c->r[3] = MX(sndFXCtrl(c->r[3], (u8)c->r[4], (u8)c->r[5]));
}
PPC_NATIVE(sndFXCtrl14) {
    TRACE("fx ctrl14 %08X %02X %u\n", c->r[3], (u8)c->r[4], (u16)c->r[5]);
    c->r[3] = MX(sndFXCtrl14(c->r[3], (u8)c->r[4], (u16)c->r[5]));
}
PPC_NATIVE(sndFXCheck) { c->r[3] = MX(sndFXCheck(c->r[3])); }
PPC_NATIVE(sndSendMessage) { c->r[3] = MX(sndSendMessage(c->r[3], (s32)c->r[4])); }

/* ---- songs: a native-endian copy per song image */
static uint32_t sw32(uint32_t v) { return __builtin_bswap32(v); }
static uint16_t sw16(uint16_t v) { return __builtin_bswap16(v); }
#define SWAP32(x) ((x) = sw32(x))
#define SWAP16(x) ((x) = sw16(x))

static int fits(uint32_t off, uint32_t size, uint32_t need) { return off <= size && need <= size - off; }

/* End offset of a MusyX controller stream (pitchBend / modulation), matching GetStreamValue in seq.c. */
static uint32_t stream_end(const uint8_t* base, uint32_t off, uint32_t size) {
    uint32_t p = off;
    while (p + 2 <= size) {
        if (base[p] == 0x80 && base[p + 1] == 0x00) return p + 2;
        p += (base[p] & 0x80) ? 2 : 1;
        if (p + 1 > size) break;
        p += (base[p] & 0x80) ? 2 : 1;
    }
    return p < size ? p : size;
}

/* msmMusSwapSongData (PartyBoard, src/msm/msmmus.c), returning how far it read: the copy is cut there. */
static uint32_t swap_song(uint8_t* base, uint32_t size) {
    ARR* arr = (ARR*)base;
    uint32_t end = sizeof *arr;
    SWAP32(arr->tTab); SWAP32(arr->pTab); SWAP32(arr->tmTab); SWAP32(arr->mTrack); SWAP32(arr->info);
    if (arr->info & 0x80000000u) {
        for (int t = 0; t < 16; t++) SWAP32(arr->loopPoint[t]);
        SWAP32(arr->tsTab);
        if (arr->tsTab && fits(arr->tsTab, size, 64) && arr->tsTab + 64 > end) end = arr->tsTab + 64;
    } else {
        SWAP32(arr->loopPoint[0]);
    }
    if (arr->tmTab && fits(arr->tmTab, size, 64) && arr->tmTab + 64 > end) end = arr->tmTab + 64;
    if (!fits(arr->tTab, size, 64 * 4) || !fits(arr->pTab, size, 4)) return size;
    uint32_t* tracks = (uint32_t*)(base + arr->tTab);
    uint32_t maxPattern = 0;
    for (int t = 0; t < 64; t++) SWAP32(tracks[t]);
    if (arr->tTab + 256 > end) end = arr->tTab + 256;
    for (int t = 0; t < 64; t++) {
        uint32_t off = tracks[t];
        if (!off || !fits(off, size, sizeof(TENTRY))) continue;
        int dup = 0;
        for (int k = 0; k < t; k++) if (tracks[k] == off) { dup = 1; break; }
        if (dup) continue;
        uint32_t stop = size;
        if (arr->pTab > off && arr->pTab < stop) stop = arr->pTab;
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
        int dup = 0;
        for (uint32_t k = 0; k < p; k++) if (patterns[k] == off) { dup = 1; break; }
        if (dup) continue;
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
        if (pat->pitchBend && pat->pitchBend < size) {
            uint32_t se = stream_end(base, pat->pitchBend, size);
            if (se > reached) reached = se;
        }
        if (pat->modulation && pat->modulation < size) {
            uint32_t se = stream_end(base, pat->modulation, size);
            if (se > reached) reached = se;
        }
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
    TRACE("seq group %u song %u para %s flags %X speed %u vol %u/%u numdef %u faded %u -> %08X\n", sg, sid,
          g ? "yes" : "no", g ? para.flags : 0, g ? para.speed : 0, g ? para.volume.target : 0, g ? para.volume.time : 0,
          g ? para.numSeqVolDef : 0, g ? para.numFaded : 0, c->r[3]);
}
PPC_NATIVE(sndSeqStop) { MXV(sndSeqStop(c->r[3])); }
PPC_NATIVE(sndSeqPause) { MXV(sndSeqPause(c->r[3])); }
PPC_NATIVE(sndSeqContinue) { MXV(sndSeqContinue(c->r[3])); }
PPC_NATIVE(sndSeqVolume) {
    TRACE("seq volume %u time %u seq %08X mode %u\n", (u8)c->r[3], (u16)c->r[4], c->r[5], (u8)c->r[6]);
    MXV(sndSeqVolume((u8)c->r[3], (u16)c->r[4], c->r[5], (u8)c->r[6]));
}
PPC_NATIVE(sndSeqSpeed) { MXV(sndSeqSpeed(c->r[3], (u16)c->r[4])); }
PPC_NATIVE(sndSeqMute) { MXV(sndSeqMute(c->r[3], c->r[4], c->r[5])); }
PPC_NATIVE(sndSeqLoop) { c->r[3] = MX(sndSeqLoop(c->r[3], c->r[4] != 0)); }
PPC_NATIVE(sndSeqLoopEx) { c->r[3] = MX(sndSeqLoopEx(c->r[3], (u8)c->r[4], c->r[5] != 0)); }
PPC_NATIVE(sndSeqGetLoopCnt) { c->r[3] = MX(sndSeqGetLoopCnt(c->r[3])); }
PPC_NATIVE(sndSeqGetLoopCntEx) { c->r[3] = MX(sndSeqGetLoopCntEx(c->r[3], (u8)c->r[4])); }
PPC_NATIVE(sndSeqGetValid) { c->r[3] = MX(sndSeqGetValid(c->r[3])); }
PPC_NATIVE(sndSeqGetMidiCtrl) { c->r[3] = MX(sndSeqGetMidiCtrl(c->r[3], (u8)c->r[4], (u8)c->r[5])); }
PPC_NATIVE(sndSeqGetMidiCtrl14) { c->r[3] = MX(sndSeqGetMidiCtrl14(c->r[3], (u8)c->r[4], (u8)c->r[5])); }
PPC_NATIVE(sndSeqSetMidiCtrl) { c->r[3] = MX(sndSeqSetMidiCtrl(c->r[3], (u8)c->r[4], (u8)c->r[5], (u8)c->r[6])); }
PPC_NATIVE(sndSeqSetMidiCtrl14) { c->r[3] = MX(sndSeqSetMidiCtrl14(c->r[3], (u8)c->r[4], (u8)c->r[5], (u16)c->r[6])); }
PPC_NATIVE(sndSeqGetVolGroup) { c->r[3] = MX(sndSeqGetVolGroup(c->r[3])); }
PPC_NATIVE(sndSeqAssignVolGroup2Track) { c->r[3] = MX(sndSeqAssignVolGroup2Track(c->r[3], (u8)c->r[4], (u8)c->r[5])); }

/* ---- objects the game hands to MusyX (effect settings, emitters, listeners): MusyX keeps host pointers
   in them, so each guest object gets a host twin, found by its guest address. */
typedef struct { uint32_t guest; void* host; } Twin;
static Twin twins[512];
static void* twin(uint32_t g, size_t size) {
    if (!g) return NULL;
    for (int i = 0; i < 512; i++) if (twins[i].guest == g) return twins[i].host;
    for (int i = 0; i < 512; i++)
        if (!twins[i].guest) { twins[i].guest = g; return twins[i].host = calloc(1, size); }
    ppc_fatal(ppc_current, g, "too many MusyX objects");
    return NULL;
}
static float ldf(uint32_t a) { return u2f(ld32(a)); }

/* Effect settings sit after the effect's work area, whose size on the console (32-bit pointers) is:
   ReverbSTD 0x13C, ReverbHI 0x1C4, Chorus 0x90, Delay 0x3C. */
static SND_AUX_REVERBSTD* rev_std(uint32_t g) {
    SND_AUX_REVERBSTD* r = twin(g, sizeof *r);
    r->tempDisableFX = ld8(g + 0x13C);
    r->coloration = ldf(g + 0x140); r->mix = ldf(g + 0x144); r->time = ldf(g + 0x148);
    r->damping = ldf(g + 0x14C); r->preDelay = ldf(g + 0x150);
    return r;
}
static SND_AUX_REVERBHI* rev_hi(uint32_t g) {
    SND_AUX_REVERBHI* r = twin(g, sizeof *r);
    r->tempDisableFX = ld8(g + 0x1C4);
    r->coloration = ldf(g + 0x1C8); r->mix = ldf(g + 0x1CC); r->time = ldf(g + 0x1D0);
    r->damping = ldf(g + 0x1D4); r->preDelay = ldf(g + 0x1D8); r->crosstalk = ldf(g + 0x1DC);
    return r;
}
static SND_AUX_CHORUS* chorus(uint32_t g) {
    SND_AUX_CHORUS* r = twin(g, sizeof *r);
    r->baseDelay = ld32(g + 0x90); r->variation = ld32(g + 0x94); r->period = ld32(g + 0x98);
    return r;
}
static SND_AUX_DELAY* delay(uint32_t g) {
    SND_AUX_DELAY* r = twin(g, sizeof *r);
    for (int i = 0; i < 3; i++) {
        r->delay[i] = ld32(g + 0x3C + 4 * i);
        r->feedback[i] = ld32(g + 0x48 + 4 * i);
        r->output[i] = ld32(g + 0x54 + 4 * i);
    }
    return r;
}
PPC_NATIVE(sndAuxCallbackPrepareReverbSTD) { SND_AUX_REVERBSTD* r = rev_std(c->r[3]); TRACE("reverbSTD col %g mix %g time %g damp %g pre %g\n", r->coloration, r->mix, r->time, r->damping, r->preDelay); c->r[3] = MX(sndAuxCallbackPrepareReverbSTD(r)); }
PPC_NATIVE(sndAuxCallbackPrepareReverbHI) { SND_AUX_REVERBHI* r = rev_hi(c->r[3]); TRACE("reverbHI col %g mix %g time %g damp %g pre %g cross %g\n", r->coloration, r->mix, r->time, r->damping, r->preDelay, r->crosstalk); c->r[3] = MX(sndAuxCallbackPrepareReverbHI(r)); }
PPC_NATIVE(sndAuxCallbackPrepareChorus) { SND_AUX_CHORUS* r = chorus(c->r[3]); c->r[3] = MX(sndAuxCallbackPrepareChorus(r)); }
PPC_NATIVE(sndAuxCallbackPrepareDelay) { SND_AUX_DELAY* r = delay(c->r[3]); c->r[3] = MX(sndAuxCallbackPrepareDelay(r)); }
PPC_NATIVE(sndAuxCallbackShutdownReverbSTD) { SND_AUX_REVERBSTD* r = rev_std(c->r[3]); c->r[3] = MX(sndAuxCallbackShutdownReverbSTD(r)); }
PPC_NATIVE(sndAuxCallbackShutdownReverbHI) { SND_AUX_REVERBHI* r = rev_hi(c->r[3]); c->r[3] = MX(sndAuxCallbackShutdownReverbHI(r)); }
PPC_NATIVE(sndAuxCallbackShutdownChorus) { SND_AUX_CHORUS* r = chorus(c->r[3]); c->r[3] = MX(sndAuxCallbackShutdownChorus(r)); }
PPC_NATIVE(sndAuxCallbackShutdownDelay) { SND_AUX_DELAY* r = delay(c->r[3]); c->r[3] = MX(sndAuxCallbackShutdownDelay(r)); }
PPC_NATIVE(sndAuxCallbackUpdateSettingsDelay) { SND_AUX_DELAY* r = delay(c->r[3]); c->r[3] = MX(sndAuxCallbackUpdateSettingsDelay(r)); }
/* translated, these free through the game's sal hooks, which sndSetHooks keeps native (Skies of Arcadia: a null call) */
PPC_NATIVE_LATE(sndAuxCallbackUpdateSettingsReverbSTD) { SND_AUX_REVERBSTD* r = rev_std(c->r[3]); c->r[3] = MX(sndAuxCallbackUpdateSettingsReverbSTD(r)); }
PPC_NATIVE_LATE(sndAuxCallbackUpdateSettingsReverbHI) { SND_AUX_REVERBHI* r = rev_hi(c->r[3]); c->r[3] = MX(sndAuxCallbackUpdateSettingsReverbHI(r)); }
PPC_NATIVE_LATE(sndAuxCallbackUpdateSettingsChorus) { SND_AUX_CHORUS* r = chorus(c->r[3]); c->r[3] = MX(sndAuxCallbackUpdateSettingsChorus(r)); }

/* The game passes MusyX's own effect callbacks (guest addresses): use the native ones, on the twins. */
static SND_AUX_CALLBACK aux_callback(uint32_t g, uint32_t user, void** host_user) {
    static const struct { const char* name; SND_AUX_CALLBACK fn; } known[] = {
        {"sndAuxCallbackReverbSTD", sndAuxCallbackReverbSTD}, {"sndAuxCallbackReverbHI", sndAuxCallbackReverbHI},
        {"sndAuxCallbackChorus", sndAuxCallbackChorus}, {"sndAuxCallbackDelay", sndAuxCallbackDelay}};
    *host_user = NULL;
    if (!g) return NULL;
    for (int i = 0; i < 4; i++)
        if (ppc_func_addr(known[i].name) == g) {
            *host_user = twin(user, 0); /* made by the Prepare call before */
            return known[i].fn;
        }
    fprintf(stderr, "dolnative: game aux callback 0x%08X is not one of MusyX's: effect left out\n", g);
    return NULL;
}
/* synthActivateStudio(studio, master, type) is not always named, what it calls is (Metroid Prime 2: the game's own
   copy ran, on studios never allocated, and cleared low memory) */
extern void synthActivateStudio(u8 studio, u32 isMaster, SND_STUDIO_TYPE type);
PPC_NATIVE(hwActivateStudio) { MXV(synthActivateStudio((u8)c->r[3], (u8)c->r[4], (SND_STUDIO_TYPE)c->r[5])); }

/* sndSetAuxProcessingCallbacks(studio, auxA, userA, midiA, seqIDA, auxB, userB, midiB, seqIDB) */
PPC_NATIVE(sndSetAuxProcessingCallbacks) {
    void *ua, *ub;
    SND_AUX_CALLBACK a = aux_callback(c->r[4], c->r[5], &ua), b = aux_callback(c->r[8], c->r[9], &ub);
    TRACE("aux studio %u A %s B %s\n", (u8)c->r[3], a == sndAuxCallbackReverbHI ? "reverbHI" : a == sndAuxCallbackReverbSTD ? "reverbSTD" : a == sndAuxCallbackChorus ? "chorus" : a == sndAuxCallbackDelay ? "delay" : a ? "?" : "none",
          b == sndAuxCallbackReverbHI ? "reverbHI" : b == sndAuxCallbackReverbSTD ? "reverbSTD" : b == sndAuxCallbackChorus ? "chorus" : b == sndAuxCallbackDelay ? "delay" : b ? "?" : "none");
    MXV(sndSetAuxProcessingCallbacks((u8)c->r[3], a, ua, (u8)c->r[6], c->r[7], b, ub, (u8)c->r[10],
                                     ld32(c->r[1] + 8)));
}

/* ---- 3D: emitters and listeners, with their parameter list kept next to the twin */
typedef struct { SND_EMITTER em; SND_PARAMETER_INFO info; SND_PARAMETER arr[32]; } Emitter;
static SND_FVECTOR* vec(uint32_t g, SND_FVECTOR* v) {
    if (!g) return NULL;
    v->x = ldf(g); v->y = ldf(g + 4); v->z = ldf(g + 8);
    return v;
}
/* A null emitter plays once. The ninth integer argument is the studio. */
PPC_NATIVE(sndAddEmitter2StudioEx) {
    Emitter* e = c->r[3] ? twin(c->r[3], sizeof(Emitter)) : NULL;
    if (c->r[3] && !e) { c->r[3] = SND_ID_ERROR; return; }
    SND_FVECTOR p, d;
    SND_FVECTOR *pp = vec(c->r[4], &p), *dp = vec(c->r[5], &d);
    u8 studio = (u8)ld32(c->r[1] + 8);
    c->r[3] = MX(sndAddEmitter2StudioEx(e ? &e->em : NULL, pp, dp, (f32)c->f[1].d, (f32)c->f[2].d,
                                        c->r[6], (SND_FXID)c->r[7], (u16)c->r[8], (u8)c->r[9], (u8)c->r[10], studio));
    TRACE("emitter fx %u studio %u vol %u id %08X lr %08X\n", (u16)c->r[7], studio, (u8)c->r[9], c->r[3], c->lr);
}
/* sndAddEmitterParaEx(em, pos, dir, maxDis, comp, flags, fxid, groupid, maxVol, minVol | stack: room, para) */
PPC_NATIVE(sndAddEmitterParaEx) {
    /* NULL requests one-shot playback. Only retained emitters need persistent parameters. */
    Emitter* e = twin(c->r[3], sizeof(Emitter));
    if (c->r[3] && !e) { c->r[3] = SND_ID_ERROR; return; }
    SND_FVECTOR p, d;
    SND_PARAMETER_INFO info;
    SND_PARAMETER arr[32];
    SND_PARAMETER_INFO* pi = para_info(ld32(c->r[1] + 12), e ? &e->info : &info, e ? e->arr : arr, 32);
    SND_FVECTOR *pp = vec(c->r[4], &p), *dp = vec(c->r[5], &d);
    c->r[3] = MX(sndAddEmitterParaEx(e ? &e->em : NULL, pp, dp, (f32)c->f[1].d, (f32)c->f[2].d, c->r[6], (SND_FXID)c->r[7],
                                     (u16)c->r[8], (u8)c->r[9], (u8)c->r[10], NULL, pi));
}
/* sndUpdateEmitter(em, pos, dir, maxVol, room) */
PPC_NATIVE(sndUpdateEmitter) {
    Emitter* e = twin(c->r[3], sizeof(Emitter));
    if (!e) { c->r[3] = 0; return; }
    SND_FVECTOR p, d;
    SND_FVECTOR *pp = vec(c->r[4], &p), *dp = vec(c->r[5], &d);
    c->r[3] = MX(sndUpdateEmitter(&e->em, pp, dp, (u8)c->r[6], NULL));
}
PPC_NATIVE(sndRemoveEmitter) { Emitter* e = twin(c->r[3], sizeof(Emitter)); c->r[3] = e ? MX(sndRemoveEmitter(&e->em)) : 0; }
PPC_NATIVE(sndCheckEmitter) { Emitter* e = twin(c->r[3], sizeof(Emitter)); c->r[3] = e ? MX(sndCheckEmitter(&e->em)) : 0; }
PPC_NATIVE(sndEmitterVoiceID) { Emitter* e = twin(c->r[3], sizeof(Emitter)); c->r[3] = e ? MX(sndEmitterVoiceID(&e->em)) : SND_ID_ERROR; }

PPC_NATIVE(sndAddListener) {
    SND_LISTENER* li = twin(c->r[3], sizeof(SND_LISTENER));
    if (!li) { c->r[3] = 0; return; }
    SND_FVECTOR p, d, h, u;
    SND_FVECTOR *pp = vec(c->r[4], &p), *dp = vec(c->r[5], &d), *hp = vec(c->r[6], &h), *up = vec(c->r[7], &u);
    c->r[3] = MX(sndAddListener(li, pp, dp, hp, up, (f32)c->f[1].d, (f32)c->f[2].d, (f32)c->f[3].d,
                                c->r[8], (u8)c->r[9], NULL));
    TRACE("listener vol %u result %u\n", (u8)c->r[9], c->r[3]);
}
/* sndAddListenerEx(li, pos, dir, heading, up, front_sur, back_sur, soundSpeed, volPosOffset, flags, vol, room) */
PPC_NATIVE(sndAddListenerEx) {
    SND_LISTENER* li = twin(c->r[3], sizeof(SND_LISTENER));
    if (!li) { c->r[3] = 0; return; }
    SND_FVECTOR p, d, h, u;
    SND_FVECTOR *pp = vec(c->r[4], &p), *dp = vec(c->r[5], &d), *hp = vec(c->r[6], &h), *up = vec(c->r[7], &u);
    c->r[3] = MX(sndAddListenerEx(li, pp, dp, hp, up, (f32)c->f[1].d, (f32)c->f[2].d, (f32)c->f[3].d,
                                  (f32)c->f[4].d, c->r[8], (u8)c->r[9], NULL));
}
/* sndUpdateListener(li, pos, dir, heading, up, vol, room) */
PPC_NATIVE(sndUpdateListener) {
    SND_LISTENER* li = twin(c->r[3], sizeof(SND_LISTENER));
    if (!li) { c->r[3] = 0; return; }
    SND_FVECTOR p, d, h, u;
    SND_FVECTOR *pp = vec(c->r[4], &p), *dp = vec(c->r[5], &d), *hp = vec(c->r[6], &h), *up = vec(c->r[7], &u);
    c->r[3] = MX(sndUpdateListener(li, pp, dp, hp, up, (u8)c->r[8], NULL));
}
PPC_NATIVE(sndRemoveListener) { SND_LISTENER* li = twin(c->r[3], sizeof(SND_LISTENER)); c->r[3] = li ? MX(sndRemoveListener(li)) : 0; }
/* ---- streams. MusyX asks for more data from its audio thread; the game's callback runs there, on an
   interrupt context of its own (a separate guest stack), holding the guest lock: as on the console, where
   it runs from the audio interrupt between two instructions of the game. */
typedef struct { SND_STREAMID id; uint32_t guest_buf, func, user; uint8_t* host_buf; } Stream;
static Stream streams[64];
static PPCContext irq_ctx;
static uint32_t irq_stack;

/* Run a guest function as the audio interrupt would, from MusyX's audio thread; the guest lock must be
   held. Returns r3. */
static uint32_t run_irq(uint32_t func, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4) {
    if (!irq_stack) irq_stack = native_alloc(0x8000) + 0x8000 - 0x40;
    PPCContext* saved = ppc_current;
    irq_ctx.r[1] = irq_stack;
    irq_ctx.r[2] = saved->r[2]; /* small-data bases */
    irq_ctx.r[13] = saved->r[13];
    memcpy(irq_ctx.gqr, saved->gqr, sizeof irq_ctx.gqr);
    irq_ctx.r[3] = a0; irq_ctx.r[4] = a1; irq_ctx.r[5] = a2; irq_ctx.r[6] = a3; irq_ctx.r[7] = a4;
    ppc_current = &irq_ctx;
    ppc_call_indirect(&irq_ctx, func);
    ppc_current = saved;
    return irq_ctx.r[3];
}

static u32 stream_update(void* b1, u32 len1, void* b2, u32 len2, u32 idx) {
    Stream* s = &streams[idx];
    ppc_guest_enter();
    /* as on the console: not in the middle of what the game does with interrupts off; MusyX asks again 5 ms later
       (b1 NULL: the stream's end, told once, always passed on) */
    if (b1 && mx_masked) { ppc_guest_leave(); return 0; }
    u32 r = run_irq(s->func, b1 ? s->guest_buf + (uint32_t)((uint8_t*)b1 - s->host_buf) : 0, len1,
                    b2 ? s->guest_buf + (uint32_t)((uint8_t*)b2 - s->host_buf) : 0, len2, s->user);
    ppc_guest_leave();
    return r;
}

/* Called by MusyX's PC mixer after each 5 ms frame (hw_pc.c): the AI interrupt of the console. If the game
   took the AI callback (MP4's THP player), it runs, fills its next AI buffer (big-endian 16-bit stereo,
   handed over by AIInitDMA) and that buffer is added to MusyX's output. */
extern uint32_t ai_callback, ai_dma_addr, ai_dma_len, ai_running;
extern int ai_dma_fresh;
/* DOLN_AUDIO_DUMP=<file.raw>: MusyX's mix, as natives_ai_dsp.c does for the other libraries (debugging) */
static void dump_mix(const s16* pcm, u32 frames) {
    static FILE* dump;
    static int checked;
    if (!checked) {
        const char* path = getenv("DOLN_AUDIO_DUMP");
        checked = 1;
        if (path) dump = fopen(path, "wb");
    }
    if (dump) fwrite(pcm, 4, frames, dump);
}
static void mix_ai(s16* dest, u32 frames);
void HuTHPPCM16Mix(s16* dest, u32 frames) {
    mix_ai(dest, frames);
    dump_mix(dest, frames);
}
static void mix_ai(s16* dest, u32 frames) {
    /* MusyX keeps the AI DMA running, as its DSP did: a game mixing on top (THP) never starts it itself */
    if (!ai_callback || ai_callback == PPC_NOP_FUNC) return; /* 0: Bomberman Generation takes its film's back */
    ppc_guest_enter();
    ai_dma_fresh = 0;
    run_irq(ai_callback, 0, 0, 0, 0, 0);
    uint32_t n = (!ai_dma_fresh || !ai_dma_addr) ? 0 : ai_dma_len / 4 < frames ? ai_dma_len / 4 : frames;
    for (uint32_t i = 0; i < 2 * n; i++) {
        int v = dest[i] + (s16)ld16(ai_dma_addr + 2 * i);
        dest[i] = (s16)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
    ppc_guest_leave();
}

/* SND_ADPCMSTREAM_INFO: s16 coefTab[8][2], big-endian in the game */
static void adpcm_info(uint32_t g, SND_ADPCMSTREAM_INFO* out) {
    for (int i = 0; i < 16; i++) ((s16*)out->coefTab)[i] = (s16)ld16(g + 2 * i);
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
    TRACE("stream alloc prio %u samples %u frq %u vol %u pan %u span %u auxa %u auxb %u studio %u flags %X adpcm %08X\n",
          (u8)c->r[3], c->r[5], c->r[6], (u8)c->r[7], (u8)c->r[8], (u8)c->r[9], (u8)c->r[10], (u8)auxb, (u8)studio, flags, adpcm);
    if (idx < 0) { TRACE("no stream left\n"); c->r[3] = SND_ID_ERROR; return; }
    /* the coefficients may come here instead of by sndStreamADPCMParameter: refused, such a game had no music. Only read
       for an ADPCM stream: otherwise nobody looks at that argument */
    SND_ADPCMSTREAM_INFO info;
    int coefs = (flags & SND_STREAM_ADPCM) && adpcm >= 0x80000000u && adpcm < 0x81800000u;
    if (coefs) adpcm_info(adpcm, &info);
    streams[idx] = (Stream){SND_ID_ERROR, c->r[4], func, user, host(c->r[4])};
    c->r[3] = MX(sndStreamAllocEx((u8)c->r[3], streams[idx].host_buf, c->r[5], c->r[6], (u8)c->r[7], (u8)c->r[8],
                                  (u8)c->r[9], (u8)c->r[10], (u8)auxb, (u8)studio, flags, stream_update, (u32)idx, coefs ? &info : NULL));
    if (c->r[3] == SND_ID_ERROR) streams[idx].func = 0;
    else streams[idx].id = c->r[3];
    TRACE("stream alloc -> %08X\n", c->r[3]);
}
PPC_NATIVE(sndStreamFree) {
    SND_STREAMID id = c->r[3];
    MXV(sndStreamFree(id));
    for (int i = 0; i < 64; i++)
        if (streams[i].func && streams[i].id == id) { streams[i].func = 0; streams[i].id = SND_ID_ERROR; break; }
}
PPC_NATIVE(sndStreamActivate) { c->r[3] = MX(sndStreamActivate(c->r[3])); }
PPC_NATIVE(sndStreamDeactivate) { MXV(sndStreamDeactivate(c->r[3])); }
PPC_NATIVE(sndStreamFrq) { MXV(sndStreamFrq(c->r[3], c->r[4])); }
/* the older call: one effect bus. Ex keeps the new values for a stream not started yet instead of writing to a voice
   it does not own */
PPC_NATIVE_LATE(sndStreamMixParameter) { MXV(sndStreamMixParameterEx(c->r[3], (u8)c->r[4], (u8)c->r[5], (u8)c->r[6], (u8)c->r[7], 0)); }
PPC_NATIVE(sndStreamMixParameterEx) {
    TRACE("stream mix %08X vol %u pan %u span %u auxa %u auxb %u\n", c->r[3], (u8)c->r[4], (u8)c->r[5], (u8)c->r[6], (u8)c->r[7], (u8)c->r[8]);
    MXV(sndStreamMixParameterEx(c->r[3], (u8)c->r[4], (u8)c->r[5], (u8)c->r[6], (u8)c->r[7], (u8)c->r[8]));
}
PPC_NATIVE(sndStreamADPCMParameter) {
    SND_ADPCMSTREAM_INFO info;
    adpcm_info(c->r[4], &info);
    MXV(sndStreamADPCMParameter(c->r[3], &info));
}
PPC_NATIVE(sndStreamARAMUpdate) { MXV(sndStreamARAMUpdate(c->r[3], c->r[4], c->r[5], c->r[6], c->r[7])); }
