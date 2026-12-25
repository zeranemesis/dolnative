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

/* crt0's main stack: Sunshine's sits right after its bss, and the SDK's arena starts above it; one at the top of memory
   (Mario Golf) is not followed */
static uint32_t stack_top;
extern void g___init_registers_orig(PPCContext* c);
PPC_NATIVE(__init_registers) { g___init_registers_orig(c); stack_top = c->r[1]; }

/* OSInit without the hardware: the same steps as the SDK's, minus exception vectors, interrupt
   controller, EXI/SI, SRAM, DSP, memory protection and the debugger, which have no meaning natively. */
PPC_NATIVE(OSInit) {
    static int done;
    if (done++) return;
    ppc_call_name(c, "OSDisableInterrupts");
    if (!stack_top) /* no __init_registers symbol (Crazy Taxi): crt0's first frame, chained to -1, sits 8 below the top */
        for (uint32_t f = c->r[1], n = 0; f >= 0x80000000u && f < 0x81800000u && n < 64; f = ld32(f), n++)
            if (ld32(f) == 0xFFFFFFFFu) { stack_top = f + 8; break; }
    ppc_call1(c, "OSSetArenaLo", ((stack_top > dol_end && stack_top - dol_end < 0x100000u ? stack_top : dol_end) + 31) & ~31u);
    /* shortcut: the size of a stack at the top is not known, 64 KB assumed below its top; read __ArenaHi if one overflows */
    uint32_t hi = ld32(0x80000034); /* OSBootInfo arenaHi */
    ppc_call1(c, "OSSetArenaHi", stack_top > dol_end && stack_top - dol_end >= 0x100000u && stack_top < hi ? (stack_top - 0x10000u) & ~31u : hi);
    ppc_call_name(c, "OSInitAlarm");
    if (ppc_func_addr("__OSModuleInit")) ppc_call_name(c, "__OSModuleInit");
    else st32(0x800030C8, 0), st32(0x800030CC, 0), st32(0x800030D0, 0); /* what it does: no module, no string table */
    ppc_call_name(c, "__OSThreadInit");
    extern void threads_init(PPCContext* main_ctx);
    threads_init(c);
    ppc_call_name(c, "OSEnableInterrupts");
    /* the SDK prints its version here, through the game's C library: newlib (os_names.py, sbrk) takes stdout's buffer from
       the arena then, before the game makes a heap of the rest. Taken at the first message of the game instead, it lay
       over the heap's own start (Pac-Man World 2: no memory left at the title, its 3D gone). vprintf(""): OSReport's call */
    uint32_t report = ppc_func_addr("sbrk") ? ppc_func_addr("OSReport") : 0;
    for (uint32_t a = report; a && a < report + 0x80; a += 4) {
        uint32_t w = ld32(a);
        if ((w & 0xFC000003u) != 0x48000001u) continue;
        c->r[3] = native_alloc(4), c->r[4] = native_alloc(16);
        ppc_call_indirect(c, a + ((w & 0x03FFFFFCu) ^ 0x02000000u) - 0x02000000u);
        break;
    }
    ppc_call_name(c, "OSGetArenaLo");
    uint32_t lo = c->r[3];
    ppc_call_name(c, "OSGetArenaHi");
    fprintf(stderr, "dolnative: arena 0x%08X - 0x%08X\n", lo, c->r[3]);
}

/* VM library (Crash Nitro Kart...): on the console, 0x7E000000+ is paged in from ARAM through the MMU.
   Here that range is plain memory (ppc_host), so there is nothing to page; the page table is still made, empty,
   as VMStoreAllToARAM walks it (Crash Nitro Kart's race loading read low memory as one, then halted). */
PPC_NATIVE(VMInit) {
    extern uint32_t ppc_func_addr(const char* name);
    if (ppc_func_addr("__VMBASEInitPageTable")) ppc_call_name(c, "__VMBASEInitPageTable");
}
PPC_NATIVE(VMAlloc) { c->r[3] = (c->r[3] >> 25) == (0x7E000000u >> 25) && c->r[4] <= 0x80000000u - c->r[3]; }

/* The IPL ROM holds the system fonts (Shift-JIS at 0x1AFF00, Windows-1252 at 0x1FCF00, Yay0 sheets).
   Nintendo's ROM is not shipped: Dolphin's Apache-licensed Droid Sans fonts in the same format stand in
   (data/font-licenses.txt). Anything else in the ROM reads as zeros. */
static uint8_t* ipl_rom(void) {
    static uint8_t* rom;
    if (rom) return rom;
    rom = calloc(1, 0x200000);
    extern FILE* host_open_data(const char* name);
    static const struct { const char* name; uint32_t at, max; } fonts[] = {
        {"font_japanese.bin", 0x1AFF00, 0x4D000}, {"font_western.bin", 0x1FCF00, 0x3100}};
    for (int i = 0; i < 2; i++) {
        FILE* f = host_open_data(fonts[i].name);
        if (!f) { fprintf(stderr, "dolnative: %s missing next to the executable: no system font\n", fonts[i].name); continue; }
        fread(rom + fonts[i].at, 1, fonts[i].max, f);
        fclose(f);
    }
    return rom;
}
PPC_NATIVE(__OSReadROM) { /* (buffer, length, offset) -> TRUE */
    uint32_t buf = c->r[3], len = c->r[4], off = c->r[5];
    if (off > 0x200000 || len > 0x200000 - off) { c->r[3] = 0; return; }
    memcpy(ppc_host(buf), ipl_rom() + off, len);  // shortcut: assumes buf..buf+len stays in one memory range, as MEM1 buffers do
    c->r[3] = 1;
}

PPC_NATIVE(OSProtectRange) { (void)c; } /* memory protection channels: a debugging aid of the hardware */

PPC_NATIVE(DBInit) { (void)c; }
PPC_NATIVE(OSGetConsoleType) { c->r[3] = 3; } /* retail */

/* Reset button and SRAM settings: what a console fresh out of the box answers. Writes to SRAM go
   through EXI on the console, so the setters keep the value here instead. */
static uint32_t progressive_mode, sound_mode = 1; /* stereo */
PPC_NATIVE(OSGetResetButtonState) { c->r[3] = 0; }
PPC_NATIVE(OSSetResetCallback) { c->r[3] = 0; }
PPC_NATIVE(OSGetResetSwitchState) { c->r[3] = 0; }
PPC_NATIVE(OSGetResetCode) { c->r[3] = boot_params.reset_code; }
/* (reset, code, menu): the game again from its start, unless it asks for the console's menu or turns it off */
PPC_NATIVE(OSResetSystem) {
    fprintf(stderr, "dolnative: OSResetSystem(%u, 0x%X, %u)\n", c->r[3], c->r[4], c->r[5]);
    ppc_print_callers(c);
    if (getenv("DOLN_STOP_ON_RESET")) ppc_fatal(c, 0, "OSResetSystem"); /* who asked: the host's frames */
    /* a game's own error handler ends here (Metroid Prime 2's "Alloc failed"): the message it wrote on its stack */
    for (uint32_t a = c->r[1], n = 0, said = 0; a < c->r[1] + 6000 && a < 0x81800000u && said < 6; a++) {
        const uint8_t ch = ld8(a);
        if (ch >= 32 && ch < 127) { n++; continue; }
        if (ch == 0 && n >= 16) {
            fprintf(stderr, "  on its stack: \"");
            for (uint32_t k = a - n; k < a; k++) fputc(ld8(k), stderr);
            fprintf(stderr, "\"\n"), said++;
        }
        n = 0;
    }
    if (c->r[3] == 2 || c->r[5]) exit(0);
    boot_next(c, 0, c->r[3] ? c->r[4] : 0x80000000u | c->r[4], 0, 0, 0, 0);
}
/* OSExec: another program of the disc, with arguments and the memory it asked to keep */
static uint32_t save_lo, save_hi;
PPC_NATIVE_LATE(OSSetSaveRegion) { save_lo = c->r[3], save_hi = c->r[4]; }
PPC_NATIVE_LATE(OSGetSaveRegion) { st32(c->r[3], boot_params.save_lo); st32(c->r[4], boot_params.save_hi); }
PPC_NATIVE_LATE(__OSShutdownDevices) { (void)c; } /* sound, pads and drive stopped before: the program ends right after */
static uint32_t arg_count(uint32_t argv) {
    uint32_t n = 0;
    while (argv && ld32(argv + 4 * n)) n++;
    return n;
}
PPC_NATIVE_LATE(__OSBootDol) { /* (place on the disc, reset code, argv) */
    boot_next(c, c->r[3], 0x80000000u | c->r[4], arg_count(c->r[5]) + 1, c->r[5], save_lo, save_hi);
}
/* Nintendo's compilations: a TGC, a whole disc in a file (DVDFileInfo, argv) (our name) */
PPC_NATIVE_LATE(TGCBoot) { boot_next(c, ld32(c->r[3] + 0x30), 0x80000000u, arg_count(c->r[4]) + 1, c->r[4], 0, 0); }
PPC_NATIVE(OSGetProgressiveMode) { c->r[3] = progressive_mode; }
PPC_NATIVE(OSSetProgressiveMode) { progressive_mode = c->r[3]; }
/* EuRGB60: the SRAM flag of a PAL console whose television takes 60 Hz. DOLN_PAL60=1 sets it: PAL games with a
   60 Hz mode take it (Sunshine: 30 images a second instead of 25, its speed in real seconds unchanged) */
static int eurgb60 = -1;
PPC_NATIVE(OSGetEuRgb60Mode) {
    if (eurgb60 < 0) eurgb60 = getenv("DOLN_PAL60") && atoi(getenv("DOLN_PAL60")) != 0;
    c->r[3] = (uint32_t)eurgb60;
}
PPC_NATIVE(OSSetEuRgb60Mode) { eurgb60 = c->r[3] != 0; }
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
