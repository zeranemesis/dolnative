/* Native controller library. Port 1 is connected; the others report no controller.
   shortcut: no host input yet (nothing pressed); keyboard/gamepad come with the window. */
#include "runtime.h"

#define PAD_ERR_NONE 0
#define PAD_ERR_NO_CONTROLLER (-1)

static uint16_t buttons; /* set by the host input layer */

/* PADStatus: u16 button; s8 stickX, stickY, substickX, substickY; u8 triggerL, triggerR, analogA, analogB; s8 err */
PPC_NATIVE(PADRead) {
    uint32_t s = c->r[3];
    for (int i = 0; i < 4; i++, s += 12) {
        memset(ppc_host(s), 0, 12);
        if (i == 0) st16(s, buttons);
        st8(s + 10, (uint8_t)(i == 0 ? PAD_ERR_NONE : PAD_ERR_NO_CONTROLLER));
    }
    c->r[3] = 0; /* motor bits */
}

PPC_NATIVE(PADInit) { c->r[3] = 1; }
PPC_NATIVE(PADReset) { c->r[3] = 1; }
PPC_NATIVE(PADRecalibrate) { c->r[3] = 1; }
PPC_NATIVE(PADSetSpec) { (void)c; }
PPC_NATIVE(PADControlMotor) { (void)c; }
PPC_NATIVE(PADSetSamplingCallback) { c->r[3] = 0; }
PPC_NATIVE(SISetSamplingRate) { (void)c; }
