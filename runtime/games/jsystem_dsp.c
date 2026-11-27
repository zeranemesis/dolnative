/* JAudio2's DSP (JSystem: Twilight Princess and later), replaced where the library hands work to it
   (dsptask.cpp / dspproc.cpp in the decomp). The game sends commands with DSPSendCommands2:
     0x81nnnnnn  table setup (channel count, channel buffer...): answered at once through DspFinishWork;
     0x82ssLLLL  mix `ss` subframes into two output buffers: the DSP mails F355FF00 after each one, and
                 the audio thread updates the channels (JASDriver::updateDSP) between them.
   shortcut: the subframes are not mixed yet (the output stays silent); the channels the game prepares
   (JASDsp::TChannel, table from the 0x81 command) are what a native mixer will read. */
#include "runtime.h"

extern void dsp_mail_push(uint32_t m);

static uint32_t request_cb;   /* DspBoot's argument: JASAudioThread::DSPCallback, the DSP interrupt */
static uint32_t channel_table, channel_count;

/* A translated function of the game, by name (these are static in the library: no native needs them). */
static uint32_t func(const char* name) {
    for (unsigned i = 0; i < ppc_func_count; i++)
        if (!strcmp(ppc_funcs[i].name, name)) return ppc_funcs[i].addr;
    return 0;
}

PPC_NATIVE(DspBoot__FPFPv_v) { request_cb = c->r[3]; }
PPC_NATIVE(Dsp_Running_Check__Fv) { c->r[3] = 1; }
PPC_NATIVE(Dsp_Running_Start__Fv) { (void)c; }

/* DSPSendCommands2(u32* commands, u32 count, void (*done)(u16)) -> work slot (or 0) */
PPC_NATIVE(DSPSendCommands2__FPUlUlPFUs_v) {
    static uint32_t start_work, finish_work;
    if (!start_work) {
        start_work = func("DspStartWork__FUlPFUs_v");
        finish_work = func("DspFinishWork__FUs");
    }
    uint32_t cmds = c->r[3], n = c->r[4], done = c->r[5], cmd = ld32(cmds), status = 0;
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
