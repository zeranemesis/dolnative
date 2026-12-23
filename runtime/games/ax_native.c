/* AX, the SDK's sound library (Melee): the game's own code runs its voices, auxiliary effects (reverb, delay) and
   callbacks; what the DSP did with them, one 5 ms frame at a time, is done here from the same structures.
   On the console __AXNextFrame writes a command list that the DSP plays at the next audio interrupt; here it only keeps
   the frame's buffers, and __AXGetCommandListAddress (called when that list would be sent) mixes the frame.
   Parameter blocks: the layout of the SDK of 2001-2002 (ax.h in the Melee decomp, 0xC0 bytes); later SDKs only add
   fields after it (pb_size).
   shortcut: every resampling is linear (the console has a 4-tap filter too), no interaural delay (ITD) and no surround
   output; to add if a game sounds dull or flat. */
#include "../runtime.h"

extern uint32_t dsp_task; /* natives_ai_dsp.c: the task AX gave DSPAddTask */
enum { FRAME = 160, MS = 32, VOICES = 64, ARAM_BYTES = 0x01000000,
       PB_MIXER = 0x0C, PB_STATE = 0x0E, PB_TYPE = 0x10, PB_MIX = 0x12, PB_UPD = 0x44, PB_DPOP = 0x52, PB_VE = 0x64,
       PB_LOOP = 0x6E, PB_FORMAT = 0x70, PB_LOOP_ADDR = 0x72, PB_END = 0x76, PB_CUR = 0x7A, PB_COEF = 0x7E,
       PB_PRED = 0xA0, PB_YN1 = 0xA2, PB_YN2 = 0xA4, PB_RATIO = 0xA6, PB_FRAC = 0xAA, PB_LAST = 0xAC, PB_LOOP_PRED = 0xB4 };
/* the 9 buses, in the order of the depop fields: left, right, surround of main, aux A, aux B */
enum { L, AL, BL, R, AR, BR, S, AS, BS, BUSES };
static const uint8_t mix_at[BUSES] = {0, 8, 16, 4, 12, 20, 28, 32, 24};  /* volume (then its step) in the PB's mix */
static const uint8_t studio_at[BUSES] = {0, 18, 36, 6, 24, 42, 12, 30, 48}; /* depop in the studio */
static int32_t bus[BUSES][FRAME];

static int16_t clamp16(int32_t v) { return (int16_t)(v < -32768 ? -32768 : v > 32767 ? 32767 : v); }

/* the voice's next sample at its own rate; *ended once a one-shot has played its last */
static int16_t next_sample(uint32_t pb, int* ended) {
    uint32_t cur = ld32(pb + PB_CUR), end = ld32(pb + PB_END), fmt = ld16(pb + PB_FORMAT);
    int32_t s = 0;
    if (fmt == 0) { /* ADPCM: addresses in half bytes, a header byte each 16 */
        if ((cur & 15) == 0) {
            st16(pb + PB_PRED, aram[(cur >> 1) & (ARAM_BYTES - 1)]);
            cur += 2;
        }
        uint32_t ps = ld16(pb + PB_PRED), k = pb + PB_COEF + (ps >> 4 & 7) * 4;
        int32_t n = aram[(cur >> 1) & (ARAM_BYTES - 1)];
        n = cur & 1 ? n & 15 : n >> 4;
        if (n >= 8) n -= 16;
        int32_t y1 = (int16_t)ld16(pb + PB_YN1), y2 = (int16_t)ld16(pb + PB_YN2);
        int64_t v = ((int64_t)(n * (1 << (ps & 15))) << 11) + 1024 + (int64_t)(int16_t)ld16(k) * y1 +
                    (int64_t)(int16_t)ld16(k + 2) * y2;
        v >>= 11;
        s = (int32_t)(v < -32768 ? -32768 : v > 32767 ? 32767 : v);
        st16(pb + PB_YN2, (uint16_t)y1);
        st16(pb + PB_YN1, (uint16_t)s);
    } else if (fmt == 0x0A) { /* PCM16 */
        uint32_t a = (cur * 2) & (ARAM_BYTES - 1);
        s = (int16_t)(aram[a] << 8 | aram[a + 1]);
    } else if (fmt == 0x19) { /* PCM8 */
        s = (int8_t)aram[cur & (ARAM_BYTES - 1)] * 256;
    }
    int last = cur == end || (fmt == 0 && (cur & 15) == 15 && (end & ~15u) == cur + 1 && (end & 15) < 2);
    cur++;
    if (last) {
        if (ld16(pb + PB_LOOP)) {
            cur = ld32(pb + PB_LOOP_ADDR);
            if (fmt == 0) {
                st16(pb + PB_PRED, ld16(pb + PB_LOOP_PRED));
                if (!ld16(pb + PB_TYPE)) { /* not a stream: its blocks follow on */
                    st16(pb + PB_YN1, ld16(pb + PB_LOOP_PRED + 2));
                    st16(pb + PB_YN2, ld16(pb + PB_LOOP_PRED + 4));
                }
            }
        } else {
            *ended = 1;
        }
    }
    st32(pb + PB_CUR, cur);
    return (int16_t)s;
}

static void mix_voice(uint32_t pb, uint32_t size) {
    uint32_t upd = ld32(pb + PB_UPD + 10);
    for (int ms = 0; ms < FRAME / MS; ms++) {
        for (uint32_t n = ld16(pb + PB_UPD + 2 * ms); n; n--, upd += 4) { /* (half-word index, value) */
            uint32_t at = 2u * ld16(upd);
            if (at < size) { st16(pb + at, ld16(upd + 2)); continue; }
            /* past the block: on the console that spoils the DSP's memory, here it would be the game's (SX Superstar) */
            static unsigned said;
            if (said++ < 4)
                fprintf(stderr, "ax: voice block %08X (state %u): update %u of %u at %08X writes at %X, ignored\n", pb,
                        ld16(pb + PB_STATE), ms, ld16(pb + PB_UPD + 2 * ms), upd, at);
            break;
        }
        if (ld16(pb + PB_STATE) != 1) continue;
        uint32_t ratio = ld32(pb + PB_RATIO), frac = ld16(pb + PB_FRAC), mixer = ld16(pb + PB_MIXER);
        int32_t prev = (int16_t)ld16(pb + PB_LAST + 4), cur = (int16_t)ld16(pb + PB_LAST + 6);
        uint32_t ve = ld16(pb + PB_VE), vol[BUSES];
        int32_t ve_step = (int16_t)ld16(pb + PB_VE + 2), step[BUSES], out[BUSES] = {0};
        int ended = 0;
        for (int b = 0; b < BUSES; b++) {
            vol[b] = ld16(pb + PB_MIX + mix_at[b]);
            step[b] = mixer & 8 ? (int16_t)ld16(pb + PB_MIX + mix_at[b] + 2) : 0;
        }
        for (int i = 0; i < MS; i++) {
            for (frac += ratio; frac >= 0x10000; frac -= 0x10000) {
                prev = cur;
                cur = ended ? 0 : next_sample(pb, &ended);
            }
            int32_t s = prev + (int32_t)((int64_t)(cur - prev) * frac >> 16);
            s = (int32_t)((int64_t)s * ve >> 15);
            ve = (uint16_t)(ve + ve_step);
            for (int b = 0; b < BUSES; b++) {
                out[b] = (int32_t)((int64_t)s * vol[b] >> 15);
                bus[b][ms * MS + i] += out[b];
                vol[b] = (uint16_t)(vol[b] + step[b]);
            }
        }
        st16(pb + PB_FRAC, (uint16_t)frac);
        st16(pb + PB_LAST + 4, (uint16_t)prev);
        st16(pb + PB_LAST + 6, (uint16_t)cur);
        st16(pb + PB_VE, (uint16_t)ve);
        for (int b = 0; b < BUSES; b++) {
            st16(pb + PB_MIX + mix_at[b], (uint16_t)vol[b]);
            st16(pb + PB_DPOP + 2 * b, (uint16_t)clamp16(out[b])); /* its last level, faded out if it is cut */
        }
        if (ended) st16(pb + PB_STATE, 0);
    }
}

/* __AXVPBInit first clears the 64 blocks, 32 bytes a turn: `li r0, turns` */
static uint32_t pb_size(void) {
    static uint32_t size;
    for (unsigned i = 0; !size && i < ppc_func_count; i++)
        if (!strcmp(ppc_funcs[i].name, "__AXVPBInit"))
            for (uint32_t a = ppc_funcs[i].addr; !size && a < ppc_funcs[i].addr + 0x60; a += 4) {
                uint32_t w = ld32(a), turns = w & 0xFFFF;
                if (w >> 16 == 0x3800 && turns >= 0xC0 * 2 && turns < 0x200 * 2 && !(turns & 7)) size = turns / 2;
            }
    /* __AXVPBInit unnamed (Crash Nitro Kart: 236 bytes): AX indexes its blocks with `mulli rD, rA, size`; the most
       frequent such size around __AXGetPBs (the library's code) */
    uint32_t pbs = size ? 0 : ppc_func_addr("__AXGetPBs");
    if (pbs) {
        uint32_t best = 0, best_n = 0;
        for (uint32_t cand = 0xC0; cand < 0x200; cand += 4) {
            uint32_t n = 0;
            for (uint32_t a = pbs - 0x3000; a < pbs + 0x1000; a += 4) {
                uint32_t w = ld32(a);
                if (w >> 26 == 7 && (w & 0xFFFF) == cand) n++;
            }
            if (n > best_n) best = cand, best_n = n;
        }
        size = best;
    }
    return size ? size : (size = 0xC0);
}

static uint32_t frame_out, aux_in[2], aux_out[2];

/* (sbuffer, buffer): the next frame's output, and where its auxiliary effects read and write */
PPC_NATIVE(__AXNextFrame) {
    static uint32_t word;
    if (!word) word = native_alloc(4);
    frame_out = c->r[4];
    static const char* const names[4] = {"__AXGetAuxAInput", "__AXGetAuxAOutput", "__AXGetAuxBInput", "__AXGetAuxBOutput"};
    for (int i = 0; i < 4; i++) {
        ppc_call1(c, names[i], word);
        (i & 1 ? aux_out : aux_in)[i / 2] = ld32(word);
    }
}

PPC_NATIVE(__AXGetCommandListAddress) {
    ppc_call_name(c, "__AXGetPBs");
    uint32_t pbs = c->r[3];
    ppc_call_name(c, "__AXGetStudio");
    uint32_t studio = c->r[3];
    for (int b = 0; b < BUSES; b++) { /* what was left of voices cut short, brought down to silence */
        int32_t v = (int32_t)ld32(studio + studio_at[b]), d = (int16_t)ld16(studio + studio_at[b] + 4);
        for (int i = 0; i < FRAME; i++, v += d) bus[b][i] = v;
    }
    uint32_t size = pb_size();
    for (uint32_t i = 0; i < VOICES; i++) mix_voice(pbs + i * size, size);
    static const uint8_t wet[2][3] = {{AL, AR, AS}, {BL, BR, BS}}, dry[3] = {L, R, S};
    for (int a = 0; a < 2; a++) {
        if (!aux_in[a]) continue;
        for (int k = 0; k < 3; k++) {
            for (int i = 0; i < FRAME; i++) {
                st32(aux_in[a] + (k * FRAME + i) * 4, (uint32_t)bus[wet[a][k]][i]);
                bus[dry[k]][i] += (int32_t)ld32(aux_out[a] + (k * FRAME + i) * 4);
            }
        }
    }
    if (frame_out) {
        for (int i = 0; i < FRAME; i++) {
            st16(frame_out + 4 * i, (uint16_t)clamp16(bus[L][i]));
            st16(frame_out + 4 * i + 2, (uint16_t)clamp16(bus[R][i]));
        }
    }
    /* the DSP is done with the frame: the task's resume callback (DSPTaskInfo +0x2C) */
    if (dsp_task && ld32(dsp_task + 0x2C)) {
        c->r[3] = dsp_task;
        ppc_call_indirect(c, ld32(dsp_task + 0x2C));
    }
    c->r[3] = 0;
}
