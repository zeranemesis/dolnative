/* Memory card: for now, no card in either slot, which games handle (MP4 offers to play without saving).
   shortcut: no saves; the next step is Aurora's CARD (aurora_card), with CARDStat/CARDFileInfo converted. */
#include "runtime.h"

#define CARD_RESULT_NOCARD (-3)

PPC_NATIVE(CARDInit) { (void)c; }
PPC_NATIVE(CARDProbe) { c->r[3] = 0; }
PPC_NATIVE(CARDProbeEx) {
    if (c->r[4]) st32(c->r[4], 0);
    if (c->r[5]) st32(c->r[5], 0);
    c->r[3] = (uint32_t)CARD_RESULT_NOCARD;
}
/* tools/recomp.py finds natives by their PPC_NATIVE(name) text, so no macro around it */
PPC_NATIVE(CARDMount) { c->r[3] = (uint32_t)CARD_RESULT_NOCARD; }
PPC_NATIVE(CARDMountAsync) { c->r[3] = (uint32_t)CARD_RESULT_NOCARD; }
PPC_NATIVE(CARDUnmount) { c->r[3] = (uint32_t)CARD_RESULT_NOCARD; }
PPC_NATIVE(CARDCheck) { c->r[3] = (uint32_t)CARD_RESULT_NOCARD; }
PPC_NATIVE(CARDCheckAsync) { c->r[3] = (uint32_t)CARD_RESULT_NOCARD; }
PPC_NATIVE(CARDCheckEx) { c->r[3] = (uint32_t)CARD_RESULT_NOCARD; }
PPC_NATIVE(CARDFreeBlocks) { c->r[3] = (uint32_t)CARD_RESULT_NOCARD; }
PPC_NATIVE(CARDOpen) { c->r[3] = (uint32_t)CARD_RESULT_NOCARD; }
PPC_NATIVE(CARDFastOpen) { c->r[3] = (uint32_t)CARD_RESULT_NOCARD; }
PPC_NATIVE(CARDCreate) { c->r[3] = (uint32_t)CARD_RESULT_NOCARD; }
PPC_NATIVE(CARDCreateAsync) { c->r[3] = (uint32_t)CARD_RESULT_NOCARD; }
PPC_NATIVE(CARDRead) { c->r[3] = (uint32_t)CARD_RESULT_NOCARD; }
PPC_NATIVE(CARDReadAsync) { c->r[3] = (uint32_t)CARD_RESULT_NOCARD; }
PPC_NATIVE(CARDWrite) { c->r[3] = (uint32_t)CARD_RESULT_NOCARD; }
PPC_NATIVE(CARDWriteAsync) { c->r[3] = (uint32_t)CARD_RESULT_NOCARD; }
PPC_NATIVE(CARDDelete) { c->r[3] = (uint32_t)CARD_RESULT_NOCARD; }
PPC_NATIVE(CARDDeleteAsync) { c->r[3] = (uint32_t)CARD_RESULT_NOCARD; }
PPC_NATIVE(CARDFormat) { c->r[3] = (uint32_t)CARD_RESULT_NOCARD; }
PPC_NATIVE(CARDFormatAsync) { c->r[3] = (uint32_t)CARD_RESULT_NOCARD; }
PPC_NATIVE(CARDGetStatus) { c->r[3] = (uint32_t)CARD_RESULT_NOCARD; }
PPC_NATIVE(CARDSetStatus) { c->r[3] = (uint32_t)CARD_RESULT_NOCARD; }
PPC_NATIVE(CARDSetStatusAsync) { c->r[3] = (uint32_t)CARD_RESULT_NOCARD; }
PPC_NATIVE(CARDGetSectorSize) { c->r[3] = (uint32_t)CARD_RESULT_NOCARD; }
PPC_NATIVE(CARDGetSerialNo) { c->r[3] = (uint32_t)CARD_RESULT_NOCARD; }
PPC_NATIVE(CARDClose) { c->r[3] = (uint32_t)CARD_RESULT_NOCARD; }
PPC_NATIVE(CARDGetResultCode) { c->r[3] = (uint32_t)CARD_RESULT_NOCARD; }
PPC_NATIVE(EXIProbe) { c->r[3] = 0; }
PPC_NATIVE(EXIProbeEx) { c->r[3] = (uint32_t)-1; }
