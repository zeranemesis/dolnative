/* The DSP is not emulated, so nothing runs on it: tasks are accepted and never executed.
   shortcut: goes with the silenced sound library (games/hudson_msm_silent.c); a game that waits for DSP
   mail will stop at the deadlock check, and its sound must then be replaced at the library level. */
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
PPC_NATIVE(AIInit) { (void)c; }
PPC_NATIVE(AIInitDMA) { (void)c; }
PPC_NATIVE(AIStartDMA) { (void)c; }
PPC_NATIVE(AIStopDMA) { (void)c; }
/* Callers check that a sound system already took the AI callback (MP4's THP player does): with sound off
   none did, so the first caller gets a sentinel back, which nothing calls while sound is off. */
static uint32_t ai_cb = 1;
PPC_NATIVE(AIRegisterDMACallback) { uint32_t old = ai_cb; ai_cb = c->r[3]; c->r[3] = old; }
PPC_NATIVE(AIGetDMAStartAddr) { c->r[3] = 0; }
PPC_NATIVE(AISetStreamPlayState) { (void)c; }
PPC_NATIVE(AISetStreamVolLeft) { (void)c; }
PPC_NATIVE(AISetStreamVolRight) { (void)c; }
PPC_NATIVE(AISetDSPSampleRate) { (void)c; }
PPC_NATIVE(AIGetDSPSampleRate) { c->r[3] = 1; }
