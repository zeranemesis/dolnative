/* JAudio2's DSP (JSystem: Twilight Princess, Mario Kart: Double Dash!! and later), replaced where the library
   hands work to it (dsptask.cpp / dspproc.cpp in the decomp). The game sends commands with DSPSendCommands2:
     0x81nnnnnn  table setup (channel count, channel buffer...): answered at once through DspFinishWork;
     0x82ssLLLL  mix ss subframes of 80 samples into two output buffers (left, then right, big-endian 16-bit),
                 at mixer level LLLL (4096 x 4 x the DSP level); the DSP mails F355FF00 after each subframe and
                 the audio thread updates the channels (JASDriver::updateDSP) between them.
   The mixing is native (mix_frame): each active JASDsp::TChannel (0x180 bytes, JASDSPInterface.h) is read
   from its ARAM samples (ADPCM 4 or 2 bits in 16-sample blocks, PCM 8 or 16), resampled by its pitch
   (4096 = 1), and added to the buses its outputs connect to with their volume ramps; the fields the game
   reads back are written as the DSP would: finished, remaining samples (0x74, streams) and the ARAM address
   being read (0x70, streams).
   shortcut: the whole frame is mixed when the command comes, so channel updates apply per frame, not per
   subframe; effect buses (reverb sends), filters and oscillator channels are left out. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "runtime.h"

extern void dsp_mail_push(uint32_t m);

static uint32_t request_cb;   /* DspBoot's argument: JASAudioThread::DSPCallback, the DSP interrupt */
static uint32_t channel_table, channel_count;

/* ---- the native mixer */
extern uint8_t aram[];
#define ARAM_BYTES 0x01000000u
enum { SUBFRAME = 80, CH_SIZE = 0x180, BUS_LEFT = 0x0D00, BUS_RIGHT = 0x0D60 };
/* TChannel fields (byte offsets) */
enum { C_ACTIVE = 0x000, C_FINISHED = 0x002, C_PITCH = 0x004, C_START = 0x008, C_PAUSE = 0x00C, C_OUT = 0x010,
       C_BLOCK_SAMPLES = 0x064, C_POSITION = 0x068, C_STREAM_ADDR = 0x070, C_REMAINING = 0x074,
       C_BLOCK_BYTES = 0x100, C_LOOP = 0x102, C_LAST = 0x104, C_PENULT = 0x106, C_FORCED_STOP = 0x10A,
       C_LOOP_START = 0x110, C_END = 0x114, C_BASE = 0x118, C_AUTO_PAN_DOLBY = 0x050, C_AUTO_INIT_VOLUME = 0x054,
       C_AUTO_VOLUME = 0x056, C_AUTO_SET = 0x058 };

/* JASDsp::DSPADPCM_FILTER: the coefficient pairs of the 4- and 2-bit ADPCM (index in each block's header) */
static const int16_t afc_coef[16][2] = {
    {0x0000, 0x0000}, {0x0800, 0x0000}, {0x0000, 0x0800}, {0x0400, 0x0400}, {0x1000, (int16_t)0xF800},
    {0x0E00, (int16_t)0xFA00}, {0x0C00, (int16_t)0xFC00}, {0x1200, (int16_t)0xF600}, {0x1068, (int16_t)0xF738},
    {0x12C0, (int16_t)0xF704}, {0x1400, (int16_t)0xF400}, {0x0800, (int16_t)0xF800}, {0x0400, (int16_t)0xFC00},
    {(int16_t)0xFC00, 0x0400}, {(int16_t)0xFC00, 0x0000}, {(int16_t)0xF800, 0x0000}};

typedef struct {
    uint32_t frac;      /* position between samples, 16.16 */
    int32_t block;      /* decoded block in dec (-1: none) */
    int16_t dec[16], hist1, hist2, prev, cur;
} Voice;
static Voice voices[64];

static int16_t clamp16(int32_t v) { return (int16_t)(v < -32768 ? -32768 : v > 32767 ? 32767 : v); }

static void decode_block(Voice* v, uint32_t base, uint32_t bytes, uint32_t block) {
    uint32_t a = base + block * bytes;
    v->block = (int32_t)block;
    if (a + bytes > ARAM_BYTES) { memset(v->dec, 0, sizeof v->dec); return; }
    const uint8_t* b = aram + a;
    int32_t delta = 1 << (b[0] >> 4), idx = b[0] & 15;
    for (int i = 0; i < 16; i++) {
        int32_t n;
        if (bytes == 9) { n = (b[1 + i / 2] >> (i & 1 ? 0 : 4)) & 15; n = n >= 8 ? n - 16 : n; n *= 1 << 11; }
        else { n = (b[1 + i / 4] >> (6 - 2 * (i & 3))) & 3; n = n >= 2 ? n - 4 : n; n *= 1 << 13; }
        int32_t smp = (n * delta + afc_coef[idx][0] * v->hist1 + afc_coef[idx][1] * v->hist2) >> 11;
        v->hist2 = v->hist1;
        v->hist1 = v->dec[i] = clamp16(smp);
    }
}

/* sample pos of the channel's wave, decoding ADPCM blocks in order */
static int16_t fetch(Voice* v, uint32_t base, uint32_t bytes, uint32_t pos) {
    if (bytes == 9 || bytes == 5) {
        uint32_t block = pos / 16;
        if ((int32_t)block != v->block) decode_block(v, base, bytes, block);
        return v->dec[pos & 15];
    }
    if (bytes == 16) {
        uint32_t a = base + pos * 2;
        return a + 2 <= ARAM_BYTES ? (int16_t)(aram[a] << 8 | aram[a + 1]) : 0;
    }
    if (bytes == 8) {
        uint32_t a = base + pos;
        return a < ARAM_BYTES ? (int16_t)((int8_t)aram[a] * 256) : 0;
    }
    return 0;
}

static void mix_channel(uint32_t ch, Voice* v, int32_t* left, int32_t* right, uint32_t count) {
    if (!ld16(ch + C_ACTIVE) || ld16(ch + C_FINISHED)) return;
    if (ld16(ch + C_FORCED_STOP)) { st16(ch + C_FINISHED, 1); return; }
    uint32_t bytes = ld16(ch + C_BLOCK_BYTES), base = ld32(ch + C_BASE), end = ld32(ch + C_END);
    int adpcm = bytes == 9 || bytes == 5;
    if (ld16(ch + C_START)) { /* playStart */
        st16(ch + C_START, 0);
        memset(v, 0, sizeof *v);
        v->block = -1;
        uint32_t pos = ld32(ch + C_POSITION);
        if (adpcm) pos &= 15; /* setWaveInfo moved the base address by the skipped blocks */
        st32(ch + C_REMAINING, end > pos ? end - pos : 0);
        v->cur = fetch(v, base, bytes, pos);
    }
    if (ld16(ch + C_PAUSE)) return;
    if (!base && bytes < 4) return; /* an oscillator, not a wave */
    uint32_t remaining = ld32(ch + C_REMAINING), pos = end - remaining, step = (uint32_t)ld16(ch + C_PITCH) << 4;
    int32_t* bus[6];
    int32_t vol[6] = {0}, dvol[6] = {0};
    if (ld16(ch + C_AUTO_SET)) {
        /* auto mixer (JAudio2's "Dolby" mode, setAutoMixer): one volume and a pan 0-127, split here into left
           and right with a constant-power law; the outputs per bus are not used then.
           shortcut: the dolby (surround) and effect parts of the auto mixer are left out */
        int32_t target = ld16(ch + C_AUTO_VOLUME), current = ld16(ch + C_AUTO_INIT_VOLUME);
        int pan = ld16(ch + C_AUTO_PAN_DOLBY) >> 8;
        if (pan > 127) pan = 127;
        double angle = pan / 127.0 * 1.5707963267948966;
        double gain[2] = {cos(angle), sin(angle)};
        for (int o = 0; o < 6; o++) bus[o] = NULL;
        for (int o = 0; o < 2; o++) {
            bus[o] = o ? right : left;
            vol[o] = (int32_t)(current * gain[o] * 256);
            dvol[o] = ((int32_t)(target * gain[o] * 256) - vol[o]) / (int32_t)count;
        }
        st16(ch + C_AUTO_INIT_VOLUME, (uint16_t)target); /* the ramp ends with the frame */
    } else {
        for (int o = 0; o < 6; o++) {
            uint32_t oc = ch + C_OUT + 8 * o, b = ld16(oc);
            bus[o] = b == BUS_LEFT ? left : b == BUS_RIGHT ? right : NULL;
            int32_t target = (int16_t)ld16(oc + 2), current = (int16_t)ld16(oc + 4);
            vol[o] = current * 256;
            dvol[o] = (target - current) * 256 / (int32_t)count;
            st16(oc + 4, (uint16_t)target); /* the ramp ends with the frame */
        }
    }
    int finished = 0;
    for (uint32_t i = 0; i < count && !finished; i++) {
        int32_t s = v->prev + (int32_t)(((int64_t)(v->cur - v->prev) * v->frac) >> 16);
        for (int o = 0; o < 6; o++) {
            if (bus[o]) bus[o][i] += (s * (vol[o] >> 8)) >> 15;
            vol[o] += dvol[o];
        }
        for (v->frac += step; v->frac >= 0x10000; v->frac -= 0x10000) {
            if (++pos >= end) {
                if (!ld16(ch + C_LOOP)) { finished = 1; break; }
                pos = ld32(ch + C_LOOP_START);
                if (adpcm) { /* the history at the loop start, which the wave gives */
                    v->hist1 = (int16_t)ld16(ch + C_LAST);
                    v->hist2 = (int16_t)ld16(ch + C_PENULT);
                    decode_block(v, base, bytes, pos / 16);
                }
            }
            v->prev = v->cur;
            v->cur = fetch(v, base, bytes, pos);
        }
    }
    if (finished) {
        st16(ch + C_FINISHED, 1);
        pos = end;
    }
    st32(ch + C_REMAINING, end - pos);
    uint32_t block_samples = ld16(ch + C_BLOCK_SAMPLES);
    st32(ch + C_STREAM_ADDR, adpcm ? base + pos / (block_samples ? block_samples : 16) * bytes : base + pos * bytes / 8);
}

/* one frame: every channel into the left and right buffers (guest, big-endian), at the mixer level */
static void mix_frame(uint32_t subframes, uint32_t out_left, uint32_t out_right, uint32_t level) {
    static int32_t left[10 * SUBFRAME], right[10 * SUBFRAME];
    uint32_t n = subframes * SUBFRAME;
    if (n > 10 * SUBFRAME || !out_left || !out_right) return;
    memset(left, 0, n * sizeof *left);
    memset(right, 0, n * sizeof *right);
    for (uint32_t k = 0; channel_table && k < channel_count && k < 64; k++)
        mix_channel(channel_table + k * CH_SIZE, &voices[k], left, right, n);
    static int trace = -1; /* DOLN_TRACE_SND: a line every 60 frames (debugging) */
    if (trace < 0) trace = getenv("DOLN_TRACE_SND") != NULL;
    static unsigned frames;
    if (trace && ++frames % 60 == 0) {
        unsigned active = 0, paused = 0, finished = 0;
        for (uint32_t k = 0; channel_table && k < channel_count && k < 64; k++) {
            uint32_t ch = channel_table + k * CH_SIZE;
            active += ld16(ch + C_ACTIVE) != 0;
            paused += ld16(ch + C_ACTIVE) && ld16(ch + C_PAUSE);
            finished += ld16(ch + C_FINISHED) != 0;
        }
        int64_t sum = 0;
        for (uint32_t i = 0; i < n; i++) sum += left[i] < 0 ? -left[i] : left[i];
        fprintf(stderr, "jaudio: frame %u, %u channels (table %08X), active %u paused %u finished %u, level %u, mean |left| %d\n",
                frames, channel_count, channel_table, active, paused, finished, level, (int)(sum / n));
        static unsigned from = 0; /* DOLN_TRACE_SND_FROM=<frame>: from there, the channels at every line */
        if (!from) from = getenv("DOLN_TRACE_SND_FROM") ? (unsigned)atoi(getenv("DOLN_TRACE_SND_FROM")) : ~0u;
        if (getenv("DOLN_TRACE_SND")[0] == '2' && (frames % 600 == 0 || (frames >= from && frames < from + 600)))
            for (uint32_t k = 0; channel_table && k < channel_count && k < 64; k++) {
                uint32_t ch = channel_table + k * CH_SIZE;
                if (!ld16(ch + C_ACTIVE)) continue;
                fprintf(stderr, "jaudio:   ch %2u bytes %u base %06X pitch %04X loop %u end %u left %u out", k,
                        ld16(ch + C_BLOCK_BYTES), ld32(ch + C_BASE), ld16(ch + C_PITCH), ld16(ch + C_LOOP),
                        ld32(ch + C_END), ld32(ch + C_REMAINING));
                for (int o = 0; o < 6; o++)
                    fprintf(stderr, " %04X:%04X", ld16(ch + C_OUT + 8 * o), ld16(ch + C_OUT + 8 * o + 2));
                fprintf(stderr, "\n");
            }
    }
    for (uint32_t i = 0; i < n; i++) { /* level 0x4000 = 1 (DSP level 1, times 4) */
        st16(out_left + 2 * i, (uint16_t)clamp16((int32_t)(((int64_t)left[i] * level) >> 14)));
        st16(out_right + 2 * i, (uint16_t)clamp16((int32_t)(((int64_t)right[i] * level) >> 14)));
    }
}

/* A translated function of the game, by name (these are static in the library: no native needs them). */
static uint32_t func(const char* name) {
    for (unsigned i = 0; i < ppc_func_count; i++)
        if (!strcmp(ppc_funcs[i].name, name)) return ppc_funcs[i].addr;
    return 0;
}

/* The DSP is "running" at once: the game's own Dsp_Running_Start (translated) sets the flag its
   handshake would set, which MKDD's DsyncFrame2 reads before sending a frame (else it waits for the DSP) */
PPC_NATIVE(DspBoot__FPFPv_v) {
    request_cb = c->r[3];
    uint32_t start = func("Dsp_Running_Start__Fv"), flag = ppc_var("DSP_prior_yield");
    if (flag) st8(flag, 1); /* where the function has no name (MKDD) */
    if (start) {
        uint32_t lr = c->lr;
        ppc_call_indirect(c, start);
        c->lr = lr;
    }
}
PPC_NATIVE(Dsp_Running_Check__Fv) { c->r[3] = 1; }

/* DSPSendCommands2(u32* commands, u32 count, void (*done)(u16)) -> work slot (or 0) */
PPC_NATIVE(DSPSendCommands2__FPUlUlPFUs_v) {
    static uint32_t start_work, finish_work;
    if (!start_work) {
        start_work = func("DspStartWork__FUlPFUs_v");
        finish_work = func("DspFinishWork__FUs");
    }
    uint32_t cmds = c->r[3], n = c->r[4], done = c->r[5], cmd = ld32(cmds), status = 0;
    static int trace = -1, shown;
    if (trace < 0) trace = getenv("DOLN_TRACE_SND") != NULL;
    if (trace && shown++ < 12) fprintf(stderr, "jaudio: command %08X (%u words), request callback %08X\n", cmd, n, request_cb);
    uint32_t lr = c->lr, r31 = c->r[31];
    if (done && start_work) { /* the library's own queue of commands waiting for completion */
        c->r[3] = cmd;
        c->r[4] = done;
        ppc_call_indirect(c, start_work);
        status = c->r[3];
    }
    switch (cmd >> 24) {
    case 0x81: /* table setup: done at once (DsetupTable spins on its callback) */
        channel_count = cmd & 0xFFFF;
        channel_table = n > 1 ? ld32(cmds + 4) : 0;
        if (finish_work) {
            c->r[3] = cmd >> 16;
            ppc_call_indirect(c, finish_work);
        }
        break;
    case 0x82: { /* one frame of `ss` subframes: one mail, one interrupt each */
        uint32_t subframes = (cmd >> 16) & 0xFF;
        mix_frame(subframes, n > 1 ? ld32(cmds + 4) : 0, n > 2 ? ld32(cmds + 8) : 0, cmd & 0xFFFF);
        for (uint32_t i = 0; i < subframes; i++) {
            dsp_mail_push(0xF355FF00);
            if (request_cb) ppc_defer(request_cb, 0, 0);
        }
        break;
    }
    default: /* halt release and others: nothing to do without a DSP */
        break;
    }
    c->lr = lr;
    c->r[31] = r31;
    c->r[3] = status;
}

/* JAudio1 (Luigi's Mansion, Super Mario Sunshine): the same DSP commands, sent one at a time with the
   (commands, count) function that tools/os_names.py names; each then waits for a mail other than 0x88881357. The boot
   task waits for one mail first. Names are ours: these games come without symbols. */
PPC_NATIVE(JAudio1_DspBootTask) { (void)c; dsp_mail_push(0); }
PPC_NATIVE(JAudio1_DSPSendCommands) {
    uint32_t cmds = c->r[3], n = c->r[4], cmd = n ? ld32(cmds) : 0;
    static int trace = -1, shown;
    if (trace < 0) trace = getenv("DOLN_TRACE_SND") != NULL;
    if (trace && shown++ < 12) fprintf(stderr, "jaudio1: command %08X (%u words)\n", cmd, n);
    if (cmd >> 24 == 0x81) {
        channel_count = cmd & 0xFFFF;
        channel_table = n > 1 ? ld32(cmds + 4) : 0;
    } else if (cmd >> 24 == 0x82) {
        mix_frame((cmd >> 16) & 0xFF, n > 1 ? ld32(cmds + 4) : 0, n > 2 ? ld32(cmds + 8) : 0, cmd & 0xFFFF);
    }
    dsp_mail_push(0); /* the caller reads mails until one is not 0x88881357 (the DSP's "busy") */
    c->r[3] = 0;
}
