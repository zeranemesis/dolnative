/* The DSP does not exist here: tasks are accepted and never run (sound is MusyX in native code, see
   musyx.c). The audio interface (AI) is kept as state only: MusyX's mixer pulls the game's own AI DMA
   buffers (THP movie sound) through ai_mix_into (musyx.c), 5 ms at a time like the AI interrupt. */
#include "runtime.h"

PPC_NATIVE(DSPInit) { (void)c; }
PPC_NATIVE(DSPCheckInit) { c->r[3] = 1; }
PPC_NATIVE(DSPReset) { (void)c; }
PPC_NATIVE(DSPHalt) { (void)c; }
PPC_NATIVE(DSPUnhalt) { (void)c; }
PPC_NATIVE(DSPAddTask) { (void)c; }
PPC_NATIVE(DSPCancelTask) { (void)c; }
PPC_NATIVE(DSPAssertTask) { (void)c; }
PPC_NATIVE(DSPCheckMailToDSP) { c->r[3] = 0; }
PPC_NATIVE(DSPCheckMailFromDSP) { c->r[3] = 0; }
PPC_NATIVE(DSPReadMailFromDSP) { c->r[3] = 0; }
PPC_NATIVE(DSPSendMailToDSP) { (void)c; }
PPC_NATIVE(DSPGetDMAStatus) { c->r[3] = 0; }

/* AI state read by musyx.c. The game's code checks that a sound system took the AI callback before it
   (MP4's THP player); that sound system is native here, so the first caller gets PPC_NOP_FUNC, a guest
   "function" that ppc_call_indirect returns from at once. */
uint32_t ai_callback = PPC_NOP_FUNC, ai_dma_addr, ai_dma_len, ai_running;
static uint32_t silence; /* what the previous AI buffer held: MusyX mixes elsewhere */

PPC_NATIVE(AIInit) { (void)c; }
PPC_NATIVE(AIInitDMA) { ai_dma_addr = c->r[3]; ai_dma_len = c->r[4]; }
PPC_NATIVE(AIStartDMA) { (void)c; ai_running = 1; }
PPC_NATIVE(AIStopDMA) { (void)c; ai_running = 0; }
PPC_NATIVE(AIRegisterDMACallback) { uint32_t old = ai_callback; ai_callback = c->r[3]; c->r[3] = old; }
PPC_NATIVE(AIGetDMAStartAddr) {
    if (!silence) silence = native_alloc(0x400); /* zeroed */
    c->r[3] = silence & 0x01FFFFFF;           /* a physical address, like the register */
}
PPC_NATIVE(AISetStreamPlayState) { (void)c; }
PPC_NATIVE(AISetStreamVolLeft) { (void)c; }
PPC_NATIVE(AISetStreamVolRight) { (void)c; }
PPC_NATIVE(AISetDSPSampleRate) { (void)c; }
PPC_NATIVE(AIGetDSPSampleRate) { c->r[3] = 1; }
