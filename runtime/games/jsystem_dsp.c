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
   subframe; effect buses (reverb sends), filters and oscillator channels are left out (JAudio1 has them,
   below: the same voice fields, another ucode). */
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
    int16_t dec[16], hist1, hist2, prev, cur, h[4]; /* h: the last 4 samples, oldest first */
} Voice;
static Voice voices[64];
/* JAudio1's 4-tap resampler: 64 phases x 4 coefficients (Q1.15) at the start of its render tables; 0: linear */
static uint32_t resample_taps;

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

/* JAudio1's DirectPCM (the streams of TWW and Sunshine, block bytes 33): PCM16 in main RAM played as it is, no
   resampling (the ucode's source 0x20). A ring of C_END>>16 samples from C_LOOP_START, the position in C_POSITION's top
   half, the samples left to play in C_REMAINING (all ~0: endless); the game reads the ring's remain in 0x06C's top half
   and frees the stream buffer once the channel is finished (TWW waits for it before the stage after the legend) */
static int render_mram_pcm16(uint32_t ch, int16_t* out, uint32_t count) {
    st16(ch + C_START, 0);
    if (ld16(ch + C_PAUSE)) return 0;
    uint32_t base = ld32(ch + C_BASE), ring = ld32(ch + C_END) >> 16, pos = ld16(ch + C_POSITION);
    uint32_t rem = ld32(ch + C_REMAINING), n = count;
    int done = rem != 0xFFFFFFFFu && rem < count;
    if (done) n = rem;
    else {
        if (rem != 0xFFFFFFFFu) rem -= count;
        st16(ch + 0x06C, (uint16_t)(ring > pos ? ring - pos : 0));
    }
    uint32_t i;
    for (i = 0; i < n; i++) {
        if (pos >= ring) { pos = 0; base = ld32(ch + C_LOOP_START); }
        out[i] = (int16_t)ld16(base + 2 * pos++);
    }
    for (; i < count; i++) out[i] = n ? out[n - 1] : 0; /* the ucode repeats the last sample */
    st16(ch + C_POSITION, (uint16_t)pos);
    st32(ch + C_BASE, base);
    if (done) { rem = 0; st16(ch + C_FINISHED, 1); }
    st32(ch + C_REMAINING, rem);
    return 1;
}

/* count samples of the channel's wave at the output rate into out; 0 when it plays nothing (paused, an
   oscillator). Writes the fields the game reads back (finished, remaining, stream address). */
static int render_source(uint32_t ch, Voice* v, int16_t* out, uint32_t count) {
    uint32_t bytes = ld16(ch + C_BLOCK_BYTES), base = ld32(ch + C_BASE), end = ld32(ch + C_END);
    if (bytes == 33) return render_mram_pcm16(ch, out, count);
    int adpcm = bytes == 9 || bytes == 5;
    if (ld16(ch + C_START)) { /* playStart */
        st16(ch + C_START, 0);
        memset(v, 0, sizeof *v);
        v->block = -1;
        uint32_t pos = ld32(ch + C_POSITION);
        if (adpcm) pos &= 15; /* setWaveInfo moved the base address by the skipped blocks */
        st32(ch + C_REMAINING, end > pos ? end - pos : 0);
        v->cur = v->h[3] = fetch(v, base, bytes, pos);
    }
    if (ld16(ch + C_PAUSE)) return 0;
    if (!base && bytes < 4) return 0; /* an oscillator, not a wave */
    uint32_t remaining = ld32(ch + C_REMAINING), pos = end - remaining, step = (uint32_t)ld16(ch + C_PITCH) << 4;
    int finished = 0;
    uint32_t i;
    for (i = 0; i < count && !finished; i++) {
        if (resample_taps) {
            uint32_t c = resample_taps + (v->frac >> 10) * 8;
            int32_t acc = 0;
            for (int k = 0; k < 4; k++) acc += v->h[k] * (int16_t)ld16(c + 2 * k);
            out[i] = clamp16(acc >> 15);
        } else out[i] = clamp16(v->prev + (int32_t)(((int64_t)(v->cur - v->prev) * v->frac) >> 16));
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
            memmove(v->h, v->h + 1, 3 * sizeof *v->h);
            v->h[3] = v->cur;
        }
    }
    for (; i < count; i++) out[i] = 0;
    if (finished) {
        st16(ch + C_FINISHED, 1);
        pos = end;
    }
    st32(ch + C_REMAINING, end - pos);
    uint32_t block_samples = ld16(ch + C_BLOCK_SAMPLES);
    st32(ch + C_STREAM_ADDR, adpcm ? base + pos / (block_samples ? block_samples : 16) * bytes : base + pos * bytes / 8);
    return 1;
}

static void mix_channel(uint32_t ch, Voice* v, int32_t* left, int32_t* right, uint32_t count) {
    if (!ld16(ch + C_ACTIVE) || ld16(ch + C_FINISHED)) return;
    if (ld16(ch + C_FORCED_STOP)) { st16(ch + C_FINISHED, 1); return; }
    static int16_t smp[10 * SUBFRAME];
    if (!render_source(ch, v, smp, count)) return;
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
    for (uint32_t i = 0; i < count; i++) {
        int32_t s = smp[i];
        for (int o = 0; o < 6; o++) {
            if (bus[o]) bus[o][i] += (s * (vol[o] >> 8)) >> 15;
            vol[o] += dvol[o];
        }
    }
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
                fprintf(stderr, " auto %u pan/dolby %04X vol %04X\n", ld16(ch + C_AUTO_SET), ld16(ch + C_AUTO_PAN_DOLBY),
                        ld16(ch + C_AUTO_VOLUME));
            }
    }
    for (uint32_t i = 0; i < n; i++) { /* level 0x4000 = 1 (DSP level 1, times 4) */
        st16(out_left + 2 * i, (uint16_t)clamp16((int32_t)(((int64_t)left[i] * level) >> 14)));
        st16(out_right + 2 * i, (uint16_t)clamp16((int32_t)(((int64_t)right[i] * level) >> 14)));
    }
}

/* ---- JAudio1 (Super Mario Sunshine, through DSPSendCommands2): the SMS ucode's mixing, after its disassembly in the decomp
   (libs/JSystem/src/sms_jdsp.ds), 80-sample block by block. The buses are the DSP's data memory (the
   game names them by address): front L/R, rear L/R folded into the fronts (rear right 40 samples later),
   aux center into both, aux right subtracted from R, and four effects lines, delay rings in main memory
   with an 8-tap filter whose output is both sent and written back (echo, reverb). Each voice: wave,
   distance filter, FIR, recursive filter, then six sends (gain moving 1/32 of the way to its target per
   block, delays of a few samples) or the auto mixer (pan, surround, effects part).
   shortcut: the 4-tap resampler even at pitch >= 4 (the ucode picks samples there), no oscillators, the modulated delay left out
   (no send reaches its bus); the CPU's updates apply per frame, not per block. */
static uint32_t j1_tables, j1_fx;  /* setup: render tables (resampler, auto mixer sine), effects lines */
static int32_t dram[0x1000];       /* DSP data memory, the buses (word addresses), samples saturated */
enum { J1_FL = 0x0D00, J1_FR = 0x0D60, J1_FX0 = 0x0DC0, J1_FX2 = 0x0E80, J1_FX3 = 0x0EE0, J1_RL = 0x0F40,
       J1_RR = 0x0CA0, J1_RLFX = 0x0C00, J1_RRFX = 0x0C50, J1_AUXC = 0x09A0, J1_AUXSUB = 0x0FA0 };
enum { J1_A = 0x7FFF, J1_B = -18400 }; /* surround fold: a·rear same side, b·rear other side (0xB820) */
typedef struct { int16_t fir[24], iir[4], dx, dy, hist[16]; } J1Voice;
static J1Voice j1v[64];
static unsigned ring_idx[4];

static int bus_ok(uint32_t a, uint32_t n) { return a && a + n <= 0x1000; }
static void bus_clear(uint32_t a) { memset(dram + a, 0, SUBFRAME * sizeof *dram); }
static void bus_add(uint32_t dst, uint32_t src, uint32_t n, int16_t gain) { /* add_scaled_buffer, Q15 */
    if (!bus_ok(dst, n)) return;
    for (uint32_t i = 0; i < n; i++) dram[dst + i] = clamp16(dram[dst + i] + (dram[src + i] * gain >> 15));
}
static void bus_copy(uint32_t dst, uint32_t src, uint32_t n, int16_t gain) {
    for (uint32_t i = 0; i < n; i++) dram[dst + i] = clamp16(dram[src + i] * gain >> 15);
}
static void fir8(uint32_t w, const int16_t* c) { /* in place: out[i] from in[i..i+7] */
    for (int i = 0; i < SUBFRAME; i++) {
        int32_t s = 0;
        for (int k = 0; k < 8; k++) s += c[k] * dram[w + i + k];
        dram[w + i] = clamp16(s >> 15);
    }
}
/* one send: gain for 64 samples, then a step of 1/32 of diff (the ucode's ramp); the gain it ends with */
static int32_t mix_ramp(uint32_t dst, const int16_t* x, int32_t gain, int32_t diff) {
    int32_t next = (int32_t)(((int64_t)gain * 65536 + (int64_t)diff * 2048) >> 16);
    if (!(gain || diff) || !bus_ok(dst, SUBFRAME)) return next;
    for (int i = 0; i < SUBFRAME; i++)
        dram[dst + i] = clamp16(dram[dst + i] + (x[i] * (i < 64 ? gain : next) >> 16));
    return next;
}

static void j1_voice(unsigned k, uint32_t ch) {
    if (!ld16(ch + C_ACTIVE) || ld16(ch + C_FINISHED)) return;
    J1Voice* s = &j1v[k];
    if (ld16(ch + C_START)) memset(s, 0, sizeof *s);
    int16_t buf[24 + SUBFRAME], *x = buf + 24;
    if (!render_source(ch, &voices[k], x, SUBFRAME)) memset(x, 0, SUBFRAME * sizeof *x);
    int16_t kd = (int16_t)ld16(ch + 0x150); /* distance filter: y[n] = y[n-1] + k (x[n] - x[n-1]) / 128 */
    for (int i = 0; kd && i < SUBFRAME; i++) {
        int32_t d = x[i] - s->dx;
        s->dx = x[i];
        x[i] = s->dy = clamp16(s->dy + (d * kd >> 7));
    }
    unsigned mode = ld16(ch + 0x108), taps = mode & 0x1F;
    if (taps > 24) taps = 24;
    if (taps) { /* FIR over the last taps samples, the history ahead of the block */
        int16_t c[24], next[24], *e = x - taps;
        for (unsigned t = 0; t < taps; t++) c[t] = (int16_t)ld16(ch + 0x120 + 2 * t);
        memcpy(e, s->fir, taps * sizeof *e);
        memcpy(next, x + SUBFRAME - taps, taps * sizeof *next);
        for (int i = 0; i < SUBFRAME; i++) {
            int32_t sum = 0;
            for (unsigned t = 0; t < taps; t++) sum += c[t] * e[i + t];
            e[i] = clamp16(sum >> 15);
        }
        memcpy(s->fir, next, taps * sizeof *next);
        x = e;
    }
    int16_t c0 = (int16_t)ld16(ch + 0x148), c1 = (int16_t)ld16(ch + 0x14A), c2 = (int16_t)ld16(ch + 0x14C),
            c3 = (int16_t)ld16(ch + 0x14E);
    if ((mode & 0x20) && !(c0 == 0x7FFF && !c1 && !c2 && !c3)) /* recursive (a pass-through when 7FFF,0,0,0) */
        for (int i = 0; i < SUBFRAME; i++) { /* y[n] = c0 x[n-1] + c1 x[n-2] + c2 y[n-1] + c3 y[n-2] */
            int16_t y = clamp16((c0 * s->iir[0] + c1 * s->iir[1] + c2 * s->iir[2] + c3 * s->iir[3]) >> 15);
            s->iir[1] = s->iir[0], s->iir[0] = x[i], s->iir[3] = s->iir[2], s->iir[2] = y;
            x[i] = y;
        }
    int stop = ld16(ch + C_FORCED_STOP) != 0;
    if (ld16(ch + C_AUTO_SET)) { /* auto mixer: front/rear by pan and surround, an effects part of each */
        int32_t cur = (int16_t)ld16(ch + C_AUTO_INIT_VOLUME), tgt = (int16_t)ld16(ch + C_AUTO_VOLUME);
        if (stop) { /* fade out: half the volume each block */
            tgt = (uint16_t)cur >> 1;
            st16(ch + C_AUTO_VOLUME, (uint16_t)tgt);
            if (!tgt) st16(ch + C_FINISHED, 1);
        }
        unsigned pos = ld16(ch + C_AUTO_PAN_DOLBY), pan = pos >> 8 & 0x7F, sur = pos & 0x7F;
        int32_t sn[4]; /* sine table of the render tables: sin(i/127 · 90°) */
        unsigned idx[4] = {pan, 127 - pan, sur, 127 - sur};
        for (int j = 0; j < 4; j++)
            sn[j] = j1_tables ? (int16_t)ld16(j1_tables + 0x400 + 2 * idx[j]) : (int32_t)(32767 * sin(idx[j] / 127.0 * 1.5707963));
        int32_t dir[4] = {sn[1] * sn[3] >> 16, sn[0] * sn[3] >> 16, sn[1] * sn[2] >> 16, sn[0] * sn[2] >> 16};
        int32_t fx = (int16_t)ld16(ch + 0x052), wet = (int16_t)((fx * cur) >> 15), g[8], dg[8];
        for (int j = 0; j < 4; j++) {
            g[j] = dir[j] * cur >> 16;
            g[4 + j] = g[j] * wet >> 16;
            dg[j] = dir[j] * (tgt - cur) >> 16;
            dg[4 + j] = dg[j] * fx >> 16;
        }
        st16(ch + C_AUTO_INIT_VOLUME, (uint16_t)tgt);
        static const uint16_t dst[8] = {J1_FL, J1_FR, J1_RL, J1_RR, J1_FX2, J1_FX3, J1_RLFX, J1_RRFX};
        for (int j = 0; j < 8; j++) mix_ramp(dst[j], x, g[j], dg[j]);
        return;
    }
    if (stop) { /* fade out: each send's target half its gain; done when they are all 0 */
        int32_t sum = 0;
        for (int o = 0; o < 6; o++) {
            int32_t h = (int16_t)ld16(ch + C_OUT + 8 * o + 4) >> 1;
            st16(ch + C_OUT + 8 * o + 2, (uint16_t)h);
            sum |= h;
        }
        if (!sum) st16(ch + C_FINISHED, 1);
    }
    int16_t dl[16 + SUBFRAME]; /* the block after the last 16 samples of the previous one (send delays) */
    memcpy(dl, s->hist, sizeof s->hist);
    memcpy(dl + 16, x, SUBFRAME * sizeof *x);
    for (int o = 0; o < 6; o++) {
        uint32_t oc = ch + C_OUT + 8 * o, dst = ld16(oc), dw = ld16(oc + 6), d = dw & 0xFF, want = dw >> 8;
        int32_t tgt = (int16_t)ld16(oc + 2), cur = (int16_t)ld16(oc + 4);
        if (want != d) st16(oc + 6, (uint16_t)(want > d ? dw + 1 : dw - 1)); /* the delay moves 1 a block */
        if (d > 16) d = 16; /* shortcut: the ucode keeps at most 16 samples */
        st16(oc + 4, (uint16_t)mix_ramp(dst, dl + 16 - d, cur, tgt - cur));
    }
    memcpy(s->hist, x + SUBFRAME - 16, sizeof s->hist);
}

static void j1_block(uint32_t out_left, uint32_t out_right, int16_t level) {
    /* the rear buses of the previous block into the fronts, the transient buses cleared */
    bus_copy(J1_FL, J1_RL, SUBFRAME, J1_A);
    bus_copy(J1_FR, J1_RL, SUBFRAME, J1_B);
    bus_add(J1_FL, J1_RR + 40, 40, J1_B);
    bus_add(J1_FR, J1_RR + 40, 40, J1_A);
    bus_clear(J1_RR), bus_clear(J1_RL), bus_clear(J1_AUXSUB), bus_clear(J1_AUXC);
    /* effects lines: the delayed block read (after 8 samples of history), filtered, sent */
    int16_t fir[4][8];
    for (unsigned k = 0; k < 4; k++) {
        uint32_t p = j1_fx + 32 * k, w = J1_FX0 + 0x60 * k;
        unsigned flags = j1_fx ? ld16(p) : 0, len = j1_fx ? ld16(p + 2) : 0;
        uint32_t ring = j1_fx ? ld32(p + 4) : 0;
        if (!flags || !len || !ring) continue;
        for (int i = 0; i < 8; i++) fir[k][i] = (int16_t)ld16(p + 16 + 2 * i);
        memmove(dram + w, dram + w + SUBFRAME, 8 * sizeof *dram);
        if (ring_idx[k] >= len) ring_idx[k] = 0;
        for (int i = 0; i < SUBFRAME; i++) dram[w + 8 + i] = (int16_t)ld16(ring + ring_idx[k] * 160 + 2 * i);
        if (flags & 1) fir8(w, fir[k]);
        bus_add(ld16(p + 8), w, SUBFRAME, (int16_t)ld16(p + 10));
        bus_add(ld16(p + 12), w, SUBFRAME, (int16_t)ld16(p + 14));
        if (flags & 2) fir8(w, fir[k]);
    }
    bus_add(J1_FX2, J1_RLFX, SUBFRAME, J1_A);
    bus_add(J1_FX3, J1_RLFX, SUBFRAME, J1_B);
    bus_add(J1_FX2, J1_RRFX + 40, 40, J1_B);
    bus_add(J1_FX3, J1_RRFX + 40, 40, J1_A);
    bus_clear(J1_RLFX), bus_clear(J1_RRFX);
    for (uint32_t k = 0; channel_table && k < channel_count && k < 64; k++) j1_voice(k, channel_table + k * CH_SIZE);
    bus_add(J1_FL, J1_AUXC, SUBFRAME, 0x5A82);
    bus_add(J1_FR, J1_AUXC, SUBFRAME, 0x5A82);
    bus_add(J1_FL + 40, J1_RR, 40, J1_B);
    bus_add(J1_FR + 40, J1_RR, 40, J1_A);
    bus_add(J1_FR, J1_AUXSUB, SUBFRAME, -32768);
    for (int i = 0; i < SUBFRAME; i++) { /* master gain, Q4.12 */
        st16(out_left + 2 * i, (uint16_t)clamp16(dram[J1_FL + i] * level >> 12));
        st16(out_right + 2 * i, (uint16_t)clamp16(dram[J1_FR + i] * level >> 12));
    }
    /* the rest of the rear effects fold, then each line's block (delayed part + what came in) to its ring */
    bus_add(J1_FX2 + 40, J1_RRFX, 40, J1_B);
    bus_add(J1_FX3 + 40, J1_RRFX, 40, J1_A);
    for (unsigned k = 0; k < 4; k++) {
        uint32_t p = j1_fx + 32 * k, w = J1_FX0 + 0x60 * k;
        unsigned flags = j1_fx ? ld16(p) : 0, len = j1_fx ? ld16(p + 2) : 0;
        uint32_t ring = j1_fx ? ld32(p + 4) : 0;
        if (!flags || !len || !ring) continue;
        if (ring_idx[k] >= len) ring_idx[k] = 0;
        for (int i = 0; i < SUBFRAME; i++) st16(ring + ring_idx[k] * 160 + 2 * i, (uint16_t)dram[w + i]);
        if (++ring_idx[k] >= len) ring_idx[k] = 0;
    }
}

static void j1_frame(uint32_t subframes, uint32_t out_left, uint32_t out_right, int16_t level) {
    if (!out_left || !out_right) return;
    resample_taps = j1_tables;
    for (uint32_t b = 0; b < subframes; b++) j1_block(out_left + 160 * b, out_right + 160 * b, level);
    static int trace = -1; /* DOLN_TRACE_SND: the effects lines and what the voices use, every 600 frames */
    if (trace < 0) trace = getenv("DOLN_TRACE_SND") != NULL;
    static unsigned frames;
    if (!trace || ++frames % 600) return;
    unsigned automix = 0, wet = 0, filt = 0, dist = 0, rear = 0, active = 0;
    for (uint32_t k = 0; channel_table && k < channel_count && k < 64; k++) {
        uint32_t ch = channel_table + k * CH_SIZE;
        if (!ld16(ch + C_ACTIVE)) continue;
        active++;
        automix += ld16(ch + C_AUTO_SET) != 0;
        wet += ld16(ch + C_AUTO_SET) && ld16(ch + 0x052);
        filt += (ld16(ch + 0x108) & 0x1F) != 0 || ((ld16(ch + 0x108) & 0x20) && ld16(ch + 0x148) != 0x7FFF);
        dist += ld16(ch + 0x150) != 0;
        for (int o = 0; o < 6; o++) rear += ld16(ch + C_OUT + 8 * o) == J1_RL || ld16(ch + C_OUT + 8 * o) == J1_RR;
    }
    int32_t front = 0;
    for (int i = 0; i < SUBFRAME; i++) front += abs(dram[J1_FL + i]);
    fprintf(stderr, "jaudio1: frame %u level %04X, %u active: %u auto mixer (%u with effects), %u filtered, %u distance, "
            "%u rear sends; mean |front L| %d; fx", frames, (uint16_t)level, active, automix, wet, filt, dist, rear,
            (int)(front / SUBFRAME));
    for (unsigned k = 0; j1_fx && k < 4; k++) {
        int32_t e = 0; /* the line's block: what it read plus what came in */
        for (int i = 0; i < SUBFRAME; i++) e += abs(dram[J1_FX0 + 0x60 * k + i]);
        fprintf(stderr, " [%04X len %u -> %04X:%04X %04X:%04X |%d|]", ld16(j1_fx + 32 * k), ld16(j1_fx + 32 * k + 2),
                ld16(j1_fx + 32 * k + 8), ld16(j1_fx + 32 * k + 10), ld16(j1_fx + 32 * k + 12), ld16(j1_fx + 32 * k + 14),
                (int)(e / SUBFRAME));
    }
    fprintf(stderr, "\n");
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
    if (!flag && !start) { /* neither name (Pikmin): the byte DsyncFrame2 tests first, its lbz rX, d(r13) */
        uint32_t sync2 = func("DsyncFrame2__FUlUlUl");
        for (uint32_t a = sync2; a && a < sync2 + 0x40 && !flag; a += 4) {
            uint32_t ins = ld32(a);
            if (ins >> 26 == 34 && (ins >> 16 & 31) == 13) flag = c->r[13] + (uint32_t)(int16_t)ins;
        }
    }
    if (flag) st8(flag, 1); /* where the function has no name (MKDD) */
    if (start) {
        uint32_t lr = c->lr;
        ppc_call_indirect(c, start);
        c->lr = lr;
    }
}
PPC_NATIVE(Dsp_Running_Check__Fv) { c->r[3] = 1; }

/* JASDriver::updateDSP (TP's JAudio2) times the DSP's subframe interrupts and, when one comes as late after the
   last as the frame's first did, takes the DSP for overloaded and kills the lowest active channel. Ours come back
   to back (a frame is mixed at once and finishDSPFrame chains the next): the intervals are alike, the DSP always
   "overloaded", every voice killed as it starts (TP silent; MKDD shares this JAudio2).
   There is no DSP to overload: nothing is killed (returns 0, no channel found). */
PPC_NATIVE(killActiveChannel__13JASDSPChannelFv) { c->r[3] = 0; }

/* DSPSendCommands2(u32* commands, u32 count, void (*done)(u16)) -> work slot (or 0) */
PPC_NATIVE(DSPSendCommands2__FPUlUlPFUs_v) {
    static uint32_t start_work, finish_work;
    if (!start_work) {
        start_work = func("DspStartWork__FUlPFUs_v");
        finish_work = func("DspFinishWork__FUs");
    }
    /* no words: DSPReleaseHalt, whose buffer holds the active voice mask (DSP_CreateMap), not a command:
       read as one, a mask starting 81 or 82 reset the channel table or sent interrupts for a frame never
       asked for, and JAudio's audio thread ends on an interrupt too many (audioproc, intcount 0) */
    uint32_t cmds = c->r[3], n = c->r[4], done = c->r[5], cmd = n ? ld32(cmds) : 0, status = 0;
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
        j1_tables = n > 2 ? ld32(cmds + 8) : 0;
        j1_fx = n > 4 ? ld32(cmds + 16) : 0;
        if (finish_work) {
            c->r[3] = cmd >> 16;
            ppc_call_indirect(c, finish_work);
        }
        break;
    case 0x82: { /* one frame of `ss` subframes: one mail, one interrupt each */
        uint32_t subframes = (cmd >> 16) & 0xFF;
        /* Sunshine, The Wind Waker and Pikmin send JAudio1's commands this way: its ucode's mixing (j1_frame) */
        static int sms = -1;
        if (sms < 0) sms = !memcmp(ppc_host(0x80000000), "GMS", 3) || !memcmp(ppc_host(0x80000000), "GZL", 3)
                           || !memcmp(ppc_host(0x80000000), "GPI", 3);
        if (sms) j1_frame(subframes, n > 1 ? ld32(cmds + 4) : 0, n > 2 ? ld32(cmds + 8) : 0, (int16_t)(cmd & 0xFFFF));
        else mix_frame(subframes, n > 1 ? ld32(cmds + 4) : 0, n > 2 ? ld32(cmds + 8) : 0, cmd & 0xFFFF);
        for (uint32_t i = 0; i < subframes; i++) {
            dsp_mail_push(0xF355FF00);
            if (request_cb) ppc_defer(request_cb, 0, 0);
        }
        break;
    }
    default: /* halt release and others (e.g. Wind Waker 0x8D DsetDolbyDelay): complete immediately */
        if (n && done && finish_work) {
            c->r[3] = cmd >> 16;
            ppc_call_indirect(c, finish_work);
        }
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
    if (cmd >> 24 == 0x81) { /* DsetupTable: channels, render tables, ADPCM filters, effects lines */
        channel_count = cmd & 0xFFFF;
        channel_table = n > 1 ? ld32(cmds + 4) : 0;
        j1_tables = n > 2 ? ld32(cmds + 8) : 0;
        j1_fx = n > 4 ? ld32(cmds + 16) : 0;
    } else if (cmd >> 24 == 0x82) {
        j1_frame((cmd >> 16) & 0xFF, n > 1 ? ld32(cmds + 4) : 0, n > 2 ? ld32(cmds + 8) : 0, (int16_t)(cmd & 0xFFFF));
        /* one DSP interrupt per subframe: what the library's handler calls (tools/os_names.py) */
        if (!request_cb) request_cb = func("JAudio1_DspIrq");
        for (uint32_t i = (cmd >> 16) & 0xFF; i; i--) ppc_defer(request_cb, 0, 0);
    }
    dsp_mail_push(0); /* the caller reads mails until one is not 0x88881357 (the DSP's "busy") */
    c->r[3] = 0;
}
