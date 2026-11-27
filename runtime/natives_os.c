/* Native replacements for the Dolphin OS library (same SDK in every GameCube game). */
#include <stdarg.h>
#include <stdlib.h>
#include "runtime.h"

/* printf with the guest's arguments: integers from r4.., doubles from f1.., then the caller's stack.
   shortcut: arguments past the registers are read from the EABI overflow area; untested so far. */
typedef struct { PPCContext* c; int gpr, fpr, stack; } GuestArgs;

static uint32_t arg_u32(GuestArgs* a) {
    if (a->gpr <= 10) return a->c->r[a->gpr++];
    return ld32(a->c->r[1] + 8 + 4 * a->stack++);
}
static double arg_f64(GuestArgs* a) {
    if (a->fpr <= 8) return a->c->f[a->fpr++].d;
    a->stack = (a->stack + 1) & ~1;
    double d = u2d(ld64(a->c->r[1] + 8 + 4 * a->stack));
    a->stack += 2;
    return d;
}

int guest_format(char* out, size_t size, uint32_t fmt_addr, GuestArgs* a) {
    size_t n = 0;
    const char* f = guest_str(fmt_addr);
    while (*f && n + 1 < size) {
        if (*f != '%') { out[n++] = *f++; continue; }
        char spec[32] = "%";
        int k = 1;
        f++;
        while (*f && strchr("-+ #0123456789.*hlLzjt", *f) && k < 28) {
            if (*f == '*') { k += snprintf(spec + k, sizeof spec - k, "%d", (int)arg_u32(a)); f++; continue; }
            spec[k++] = *f++;
        }
        char conv = *f ? *f++ : 0;
        int is_ll = strstr(spec, "ll") != NULL;
        /* drop length modifiers: the guest's are 32-bit, we pass host types explicitly */
        int j = 1;
        for (int i = 1; i < k; i++) if (!strchr("hlLzjt", spec[i])) spec[j++] = spec[i];
        spec[j++] = conv;
        spec[j] = 0;
        int w = 0;
        switch (conv) {
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': case 'c':
            if (is_ll) {
                uint64_t hi = arg_u32(a), lo;
                lo = arg_u32(a);
                spec[j - 1] = 0;
                char s2[40];
                snprintf(s2, sizeof s2, "%sll%c", spec, conv);
                w = snprintf(out + n, size - n, s2, (long long)(hi << 32 | lo));
            } else {
                uint32_t v = arg_u32(a);
                w = (conv == 'd' || conv == 'i') ? snprintf(out + n, size - n, spec, (int)v)
                                                 : snprintf(out + n, size - n, spec, v);
            }
            break;
        case 'p': w = snprintf(out + n, size - n, "0x%08X", arg_u32(a)); break;
        case 's': { uint32_t s = arg_u32(a); w = snprintf(out + n, size - n, spec, s ? guest_str(s) : "(null)"); break; }
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': w = snprintf(out + n, size - n, spec, arg_f64(a)); break;
        case '%': out[n] = '%'; w = 1; break;
        default: w = 0; break;
        }
        if (w > 0) n += (size_t)w < size - n ? (size_t)w : size - n - 1;
    }
    out[n] = 0;
    return (int)n;
}

PPC_NATIVE(OSReport) {
    char buf[2048];
    GuestArgs a = {c, 4, 1, 0};
    guest_format(buf, sizeof buf, c->r[3], &a);
    fputs(buf, stdout);
    fflush(stdout);
}

PPC_NATIVE(OSPanic) {
    char buf[2048];
    GuestArgs a = {c, 6, 1, 0};
    guest_format(buf, sizeof buf, c->r[5], &a);
    fprintf(stderr, "OSPanic %s:%d: %s\n", guest_str(c->r[3]), (int)c->r[4], buf);
    ppc_fatal(c, c->lr, "OSPanic");
}

extern uint32_t dol_end;

/* OSInit without the hardware: the same steps as the SDK's, minus exception vectors, interrupt
   controller, EXI/SI, SRAM, DSP, memory protection and the debugger, which have no meaning natively. */
PPC_NATIVE(OSInit) {
    static int done;
    if (done++) return;
    ppc_call_name(c, "OSDisableInterrupts");
    ppc_call1(c, "OSSetArenaLo", (dol_end + 31) & ~31u);
    ppc_call1(c, "OSSetArenaHi", NATIVE_AREA_LO);
    ppc_call_name(c, "OSInitAlarm");
    ppc_call_name(c, "__OSModuleInit");
    ppc_call_name(c, "__OSThreadInit");
    extern void threads_init(PPCContext* main_ctx);
    threads_init(c);
    ppc_call_name(c, "OSEnableInterrupts");
    ppc_call_name(c, "OSGetArenaLo");
    uint32_t lo = c->r[3];
    ppc_call_name(c, "OSGetArenaHi");
    fprintf(stderr, "dolnative: arena 0x%08X - 0x%08X\n", lo, c->r[3]);
}

PPC_NATIVE(DBInit) { (void)c; }
PPC_NATIVE(OSGetConsoleType) { c->r[3] = 3; } /* retail */

/* Reset button and SRAM settings: what a console fresh out of the box answers. Writes to SRAM go
   through EXI on the console, so the setters keep the value here instead. */
static uint32_t progressive_mode, sound_mode = 1; /* stereo */
PPC_NATIVE(OSGetResetButtonState) { c->r[3] = 0; }
PPC_NATIVE(OSGetResetSwitchState) { c->r[3] = 0; }
PPC_NATIVE(OSGetResetCode) { c->r[3] = 0; }
PPC_NATIVE(OSResetSystem) { (void)c; fprintf(stderr, "dolnative: OSResetSystem\n"); exit(0); }
PPC_NATIVE(OSGetProgressiveMode) { c->r[3] = progressive_mode; }
PPC_NATIVE(OSSetProgressiveMode) { progressive_mode = c->r[3]; }
PPC_NATIVE(OSGetSoundMode) { c->r[3] = sound_mode; }
PPC_NATIVE(OSSetSoundMode) { sound_mode = c->r[3]; }
PPC_NATIVE(OSGetLanguage) { c->r[3] = 0; } /* English */

/* Interrupt masks: on the console they also program the interrupt controller and each device; here only
   the mask itself is kept (OSGetInterruptMask, low memory 0xC8/0xC4 as the SDK keeps them). */
PPC_NATIVE(__OSMaskInterrupts) {
    uint32_t old = ld32(0x800000C8);
    st32(0x800000C8, old | c->r[3]);
    c->r[3] = old;
}
PPC_NATIVE(__OSUnmaskInterrupts) {
    uint32_t old = ld32(0x800000C8);
    st32(0x800000C8, old & ~c->r[3]);
    c->r[3] = old;
}
