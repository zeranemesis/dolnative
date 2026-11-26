/* Entry point: load the game's DOL from the disc image into guest memory, set up what the IPL and
   apploader leave in low memory, then run the translated __start. */
#include <stdlib.h>
#include "runtime.h"

#ifdef _WIN32
#include <windows.h>
#endif

static FILE* disc;

int disc_read(void* dst, uint64_t offset, uint32_t size) {
    if (_fseeki64(disc, (long long)offset, SEEK_SET)) return 0;
    return fread(dst, 1, size, disc) == size;
}

static uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

static uint32_t native_top = NATIVE_AREA_LO;
uint32_t native_alloc(uint32_t size) {
    uint32_t a = native_top;
    native_top += (size + 31) & ~31u;
    if (native_top > NATIVE_AREA_HI) ppc_fatal(ppc_current, a, "native area full");
    memset(ppc_host(a), 0, size);
    return a;
}

uint32_t dol_end; /* end of the highest DOL section, bss included: where the arena starts */

static uint32_t load_dol(void) {
    uint8_t hdr[0x440], dh[0x100];
    if (!disc_read(hdr, 0, sizeof hdr)) return 0;
    uint32_t dol = be32(hdr + 0x420);
    if (!disc_read(dh, dol, sizeof dh)) return 0;
    for (int i = 0; i < 18; i++) {
        uint32_t off = be32(dh + 4 * i), addr = be32(dh + 0x48 + 4 * i), size = be32(dh + 0x90 + 4 * i);
        if (!size) continue;
        if (!disc_read(ppc_host(addr), dol + off, size)) return 0;
        if (addr + size > dol_end) dol_end = addr + size;
    }
    uint32_t bss = be32(dh + 0xD8), bss_size = be32(dh + 0xDC);
    if (bss + bss_size > dol_end) dol_end = bss + bss_size;
    return be32(dh + 0xE0);
}

/* What the IPL and the apploader leave in low memory (the "boot info" block). */
static void setup_low_memory(void) {
    disc_read(ppc_host(0x80000000), 0, 0x20);   /* game id, maker, disc number, version */
    st32(0x80000020, 0x0D15EA5E);                /* booted normally */
    st32(0x80000024, 1);
    st32(0x80000028, 0x01800000);                /* physical memory size */
    st32(0x8000002C, 3);                         /* retail console */
    st32(0x80000034, NATIVE_AREA_LO);            /* arena high */
    st32(0x800000CC, 0);                         /* video mode: NTSC */
    st32(0x800000F0, 0x01800000);                /* simulated memory size */
    st32(0x800000F8, 162000000);                 /* bus clock: OS_BUS_CLOCK, read inline by OSTicksTo* */
    st32(0x800000FC, 486000000);                 /* CPU clock */
}

int main(int argc, char** argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s game.iso\n", argv[0]);
        return 2;
    }
    disc = fopen(argv[1], "rb");
    if (!disc) {
        fprintf(stderr, "cannot open %s\n", argv[1]);
        return 1;
    }
    ppc_mem = VirtualAlloc(NULL, 0x01804000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    uint32_t entry = load_dol();
    if (!entry) {
        fprintf(stderr, "no DOL in %s\n", argv[1]);
        return 1;
    }
    setup_low_memory();
    extern void vi_start(void);
    vi_start();

    static PPCContext main_ctx;
    ppc_current = &main_ctx;
    fprintf(stderr, "dolnative: entry 0x%08X, DOL ends at 0x%08X\n", entry, dol_end);
    ppc_call_indirect(&main_ctx, entry);
    fprintf(stderr, "dolnative: __start returned\n");
    return 0;
}
