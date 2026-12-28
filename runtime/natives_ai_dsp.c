/* The DSP does not exist here: tasks are accepted and never run. Each game's sound library that talks to
   the DSP is replaced at its own level (MusyX: musyx.c; JAudio: games/jsystem_dsp.c; AX: games/ax_native.c), and those
   replacements post the DSP's mails through dsp_mail_push.

   The audio interface (AI): with MusyX, its mixer pulls the game's own AI DMA buffers (THP movie sound)
   through ai_mix_into (musyx.c), 5 ms at a time like the AI interrupt. Without MusyX, ai_poll is the AI
   itself: on the host clock it plays the buffer the game gave with AIInitDMA (big-endian stereo 16-bit)
   through SDL and calls the game's DMA callback, as the interrupt does when a block starts playing. */
#include <SDL3/SDL.h>
#include <windows.h>
#include "runtime.h"

/* ---- DSP mail, written by the native sound libraries */
static uint32_t mails[32];
static unsigned mail_r, mail_w;
void dsp_mail_push(uint32_t m) {
    if (mail_w - mail_r < 32) mails[mail_w++ % 32] = m;
}

PPC_NATIVE(DSPInit) { (void)c; }
PPC_NATIVE(DSPCheckInit) { c->r[3] = 1; }
PPC_NATIVE(DSPReset) { (void)c; }
PPC_NATIVE(DSPHalt) { (void)c; }
PPC_NATIVE(DSPUnhalt) { (void)c; }
/* The task never runs, but its init callback (DSPTaskInfo +0x28) is what the console calls once the
   microcode booted: AX (Melee) spins until it has run. It comes after the call, as the interrupt would:
   Super Monkey Ball's MusyX clears its "booted" flag after DSPAddTask, then waits for the callback to set it. */
uint32_t dsp_task; /* the last one added (games/ax_native.c) */
PPC_NATIVE(DSPAddTask) {
    uint32_t task = dsp_task = c->r[3], init_cb = ld32(task + 0x28);
    if (init_cb) ppc_defer(init_cb, task, 0);
    c->r[3] = task;
}
/* JAudio's urgent task (Mario Kart Double Dash): booted at once on the console, the same as an added one here */
PPC_NATIVE_LATE(DSPAddPriorTask) { g_DSPAddTask(c); }
/* The microcode told to stop answers "done": the task's callback (+0x30). AXQuit sleeps until it comes (F-Zero GX
   restarts its audio before the first menu). */
PPC_NATIVE(DSPCancelTask) {
    uint32_t task = c->r[3], done_cb = task ? ld32(task + 0x30) : 0;
    if (done_cb) ppc_defer(done_cb, task, 0);
}
PPC_NATIVE(DSPAssertTask) { (void)c; }
PPC_NATIVE(DSPCheckMailToDSP) { c->r[3] = 0; }
PPC_NATIVE(DSPCheckMailFromDSP) { c->r[3] = mail_w != mail_r ? 0x80000000u : 0; }
PPC_NATIVE(DSPReadMailFromDSP) { c->r[3] = mail_w != mail_r ? mails[mail_r++ % 32] : 0; }
PPC_NATIVE(DSPSendMailToDSP) { (void)c; }
PPC_NATIVE(DSPGetDMAStatus) { c->r[3] = 0; }

/* AI state, also read by musyx.c. The game's code checks that a sound system took the AI callback before
   it (MP4's THP player); with MusyX native, the first caller gets PPC_NOP_FUNC, a guest "function" that
   ppc_call_indirect returns from at once. */
uint32_t ai_callback = PPC_NOP_FUNC, ai_dma_addr, ai_dma_len, ai_running;
int ai_dma_fresh; /* set by AIInitDMA, consumed by HuTHPPCM16Mix so stale buffers are never replayed */
int musyx_active; /* set by musyx.c's sndInit: MusyX then drives the AI */
static uint32_t silence; /* what the previous AI buffer held: MusyX mixes elsewhere */
/* AIInit selects 32 kHz, and so does MusyX's sndInit (native here, it never calls AIInit): Mario Baseball refuses to play
   its films at another rate, AX and Budokai 2 count on it without setting it. */
static int dsp_rate_48k;

PPC_NATIVE(AIInit) { (void)c; dsp_rate_48k = 0; }
static int unanswered; /* a DMA interrupt went out, the game has not given the next buffer yet */
PPC_NATIVE(AIInitDMA) { ai_dma_addr = c->r[3]; ai_dma_len = c->r[4]; ai_dma_fresh = 1; unanswered = 0; }
PPC_NATIVE(AIStartDMA) { (void)c; ai_running = 1; }
PPC_NATIVE(AIStopDMA) { (void)c; ai_running = 0; }
PPC_NATIVE(AIRegisterDMACallback) { uint32_t old = ai_callback; ai_callback = c->r[3]; c->r[3] = old; }
PPC_NATIVE(AIGetDMAStartAddr) {
    if (musyx_active || !ai_dma_addr) {
        if (!silence) silence = native_alloc(0x400); /* zeroed */
        c->r[3] = silence & 0x01FFFFFF;           /* a physical address, like the register */
    } else {
        c->r[3] = ai_dma_addr & 0x01FFFFFF;
    }
}
PPC_NATIVE(AIGetDMALength) { c->r[3] = ai_dma_len; }
PPC_NATIVE(AISetDSPSampleRate) { dsp_rate_48k = c->r[3] != 0; }
PPC_NATIVE(AIGetDSPSampleRate) { c->r[3] = (uint32_t)dsp_rate_48k; }

/* ---- the AI clock (games without MusyX) */
static SDL_AudioStream* out;
static int out_rate;
static LONGLONG next_block;
volatile LONGLONG ai_due; /* when the next block's interrupt is due, 0: none (natives_thread.c, late_watch) */

/* the volume asked in the menus (overlay.cpp), over what the game does with its own: 0 to 1, on each output as it is fed */
static volatile float host_gain = 1;
void host_volume(float gain) {
    extern void salSetOutputGain(float gain); /* third_party/musyx, hw_pc.c */
    if (gain == host_gain) return;
    host_gain = gain;
    salSetOutputGain(gain);
}
void host_volume_on(SDL_AudioStream* s) {
    if (SDL_GetAudioStreamGain(s) != host_gain) SDL_SetAudioStreamGain(s, host_gain);
}

/* An output of the PC, or NULL. One that does not open (no device yet, Windows still starting) is asked for again a
   second later: tried once, the game stayed silent until it was closed */
SDL_AudioStream* host_audio_open(int rate, uint64_t* again) {
    if (SDL_GetTicks() < *again) return NULL;
    static int said;
    SDL_AudioSpec spec = {SDL_AUDIO_S16LE, 2, rate};
    SDL_AudioStream* s = SDL_InitSubSystem(SDL_INIT_AUDIO)
        ? SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL) : NULL;
    if (s) {
        SDL_ResumeAudioStreamDevice(s);
        if (said) fprintf(stderr, "dolnative: audio output found\n"), said = 0;
    } else {
        if (!said++) fprintf(stderr, "dolnative: no audio output (%s), asked for again every second\n", SDL_GetError());
        SDL_QuitSubSystem(SDL_INIT_AUDIO); /* counted: once for each time it was started */
        *again = SDL_GetTicks() + 1000;
    }
    return s;
}

static void play(uint32_t addr, uint32_t len, int rate) {
    static uint64_t again;
    if (out_rate != rate) {
        if (out) SDL_DestroyAudioStream(out);
        out = NULL;
        out_rate = rate;
        if (getenv("DOLN_AUDIO_DUMP"))
            fprintf(stderr, "ai: output rate=%d Hz, block=%u bytes\n", rate, len);
        again = 0;
    }
    if (!out && !host_skips_idle()) out = host_audio_open(rate, &again);
    if ((!out && !host_skips_idle()) || !addr || !len) return;
    extern LONGLONG vi_perf_audio, qpc(void); /* DOLN_PERF (natives_vi.c) */
    LONGLONG t0 = qpc();
    /* keep at most ~150 ms queued: a slow frame must not turn into growing latency */
    if (out && SDL_GetAudioStreamQueued(out) > rate * 4 * 150 / 1000) { vi_perf_audio += qpc() - t0; return; }
    static int16_t buf[8192];
    uint32_t n = len / 2 > 8192 ? 8192 : len / 2;
    for (uint32_t i = 0; i < n; i++) buf[i] = (int16_t)ld16(addr + 2 * i);
    if (out) host_volume_on(out), SDL_PutAudioStreamData(out, buf, (int)(n * 2));
    vi_perf_audio += qpc() - t0;
    static FILE* dump; /* DOLN_AUDIO_DUMP=<file.raw>: what is played, 16-bit stereo at the AI rate (debugging) */
    static int dump_checked;
    if (!dump_checked) {
        dump_checked = 1;
        const char* path = getenv("DOLN_AUDIO_DUMP");
        if (path) dump = fopen(path, "wb");
    }
    if (dump) fwrite(buf, 2, n, dump);
}

/* Plays the blocks that are due and calls the DMA callback for each, as interrupts on the current thread;
   returns when the next block starts (0: the AI is not playing). Called from retraces and idle waits. */
LONGLONG ai_poll(PPCContext* c) {
    extern void dtk_poll(void);
    dtk_poll();
    if (musyx_active || !ai_running || !ai_callback || ai_callback == PPC_NOP_FUNC || !ai_dma_len) { ai_due = unanswered = 0; return 0; }
    static LARGE_INTEGER freq;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    int rate = dsp_rate_48k ? 48000 : 32000;
    if (!next_block || now.QuadPart - next_block > freq.QuadPart / 4) next_block = now.QuadPart; /* (re)start */
    while (now.QuadPart >= next_block) {
        uint32_t addr = ai_dma_addr, len = ai_dma_len;
        LONGLONG block = (LONGLONG)len / 4 * freq.QuadPart / rate;
        /* one interrupt at a time: AX's callback gives the next buffer itself, and late blocks follow at once; JAudio's only
           leaves a message to its audio thread, which runs before the next interrupt on the console. All the late ones at
           once after a stall filled its queue of 16, which the DSP's mails share: one was dropped, and the sound never came
           back (Wind Waker, Twilight Princess; Luigi's Mansion waited for it for good). A game that does not answer gets
           them at the console's pace */
        static LONGLONG asked;
        if (unanswered && now.QuadPart - asked < block) { ai_due = next_block; return asked + block; }
        unanswered = 1;
        asked = now.QuadPart;
        play(addr, len, rate);
        next_block += block;
        PPCContext saved = *c;
        ppc_call_indirect(c, ai_callback); /* the game queues the next block with AIInitDMA */
        *c = saved;
    }
    return ai_due = next_block;
}
