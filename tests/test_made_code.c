/* Routines a game writes in memory at run time (runtime/games/treyarch_vertex.c): each is read once, then does what its
   instructions say; anything else is refused. The instructions are made here, form by form. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "runtime.h"

uint8_t* ppc_mem;
const char* ppc_last_native;
void ppc_fatal(PPCContext* c, uint32_t a, const char* why) { printf("FAIL  %s\n", why); exit(1); }
void ppc_call_indirect(PPCContext* c, uint32_t a) { abort(); }
uint8_t* ppc_hardware_host(uint32_t a) { abort(); }
void ppc_hardware_access(uint32_t a) { abort(); }
void ppc_gx_pipe(uint32_t a, uint64_t v, int size) { abort(); }
void g_fn_802AF3B4_orig(PPCContext* c) {}
int ppc_made_call(PPCContext* c, uint32_t addr);

enum { BLR = 0x4E800020, CODE = 0x80100000, FROM = 0x80200000, TO = 0x80201000, OBJECT = 0x80202000, TABLE = 0x80203000 };
static uint32_t at;
static void w(uint32_t v) { st32(at, v), at += 4; }
static uint32_t d(uint32_t op, uint32_t t, uint32_t a, uint32_t v) { return op << 26 | t << 21 | a << 16 | v; }
static uint32_t mtspr(uint32_t reg, uint32_t s) { return 0x7C0003A6u | s << 21 | (reg & 31) << 16 | (reg >> 5) << 11; }
static uint32_t pair(uint32_t op, uint32_t a, uint32_t one, uint32_t q, uint32_t v) { return d(op, 5, a, one << 15 | q << 12 | v); }
static uint32_t bits(float f) { uint32_t v; memcpy(&v, &f, 4); return v; }
static int failed;
static void check(int ok, const char* what) { if (!ok) failed++, printf("FAIL  %s\n", what); }

int main(void) {
    static PPCContext c;
    ppc_mem = calloc(1, 0x01900000);
    /* a position in three floats and a normal in three bytes become halfwords and floats */
    at = CODE;
    w(pair(56, 3, 0, 7, 0)), w(pair(60, 4, 0, 5, 0)), w(pair(56, 3, 1, 7, 8)), w(pair(60, 4, 1, 5, 4));
    w(pair(56, 3, 0, 6, 12)), w(pair(60, 4, 0, 4, 6)), w(pair(56, 3, 1, 6, 14)), w(pair(60, 4, 1, 4, 14));
    w(d(14, 3, 0, 24)), w(BLR);
    c.gqr[7] = 0, c.gqr[5] = 0x0807, c.gqr[6] = 0x06060000, c.gqr[4] = 0;
    for (int pass = 0; pass < 2; pass++) {
        const float in[3] = {1.5f, -2.0f, 0.25f + (float)pass};
        for (int i = 0; i < 3; i++) st32(FROM + 4 * i, bits(in[i])), st8(FROM + 12 + i, (uint8_t)(64 * (i - 1)));
        c.r[3] = FROM, c.r[4] = TO;
        check(ppc_made_call(&c, CODE) && c.r[3] == 24, "a vertex: known, its size");
        for (int i = 0; i < 3; i++) {
            check((int16_t)ld16(TO + 2 * i) == (int)(in[i] * 256), "a vertex: the position");
            check(ld32(TO + 6 + 4 * i) == bits((float)(i - 1)), "a vertex: the normal");
        }
    }
    check(ld32(CODE) >> 16 == 0xD1, "read once");

    /* two attributes written, the second alone has a side that is read: one constant, the others from the table */
    st32(OBJECT + 4, TABLE);
    st16(TABLE + 0x28, 0xC904), st16(TABLE + 0x4A, 0xFFFF);
    at = CODE;
    w(d(32, 3, 3, 4)), w(d(14, 5, 0, 0x3F07)), w(d(25, 5, 5, 0x3F07)), w(d(14, 4, 3, 0x28)), w(d(14, 3, 3, 0x48));
    w(d(40, 7, 4, 0)), w(d(14, 6, 0, 0x0804)), w(d(20, 6, 7, 0x801E)), w(0x7CE72838), w(mtspr(919, 7));
    w(d(40, 6, 3, 2)), w(d(20, 6, 7, 0x801E)), w(0x7CE72838), w(mtspr(918, 7)), w(BLR);
    c.r[3] = OBJECT;
    check(ppc_made_call(&c, CODE) && c.gqr[7] == 0x08040904 && c.gqr[6] == 0x3F070904, "the quantization of a format");

    /* only a side that is read: the other half stays zero */
    at = CODE;
    w(d(32, 3, 3, 4)), w(d(15, 5, 0, 0x3F07)), w(d(14, 3, 3, 0x48)), w(d(40, 6, 3, 2)), w(d(20, 6, 7, 0x801E));
    w(0x7CE72838), w(mtspr(919, 7)), w(BLR);
    c.r[3] = OBJECT;
    check(ppc_made_call(&c, CODE) && c.gqr[7] == 0x3F070000, "the quantization of one side");

    at = CODE;
    w(d(14, 3, 0, 6)), w(d(25, 3, 3, 6)), w(d(14, 4, 0, 7)), w(d(25, 4, 4, 7)), w(mtspr(917, 3)), w(mtspr(916, 4)), w(BLR);
    c.r[3] = 0; /* no object */
    check(ppc_made_call(&c, CODE) && c.gqr[5] == 0x60006 && c.gqr[4] == 0x70007, "the registers of the casts");
    at = CODE, w(d(14, 3, 0, 5)), w(BLR);
    check(ppc_made_call(&c, CODE) && c.r[3] == 5, "a format's number");
    at = CODE, w(d(32, 3, 3, 4)), w(BLR);
    check(ppc_made_call(&c, CODE), "a format without attributes");
    at = CODE, w(BLR);
    check(ppc_made_call(&c, CODE) && ld32(CODE) == BLR, "nothing to put back");

    const uint32_t other[] = {d(36, 3, 4, 0), pair(56, 3, 0, 7, 0), d(14, 3, 1, 8), 0x48000100, 0, 0x7CE72838};
    for (int i = 0; i < 6; i++) {
        at = CODE, w(other[i]), w(d(14, 3, 0, 5)), w(BLR);
        check(!ppc_made_call(&c, CODE) && ld32(CODE) == other[i], "another code is refused and left as it is");
    }
    if (!failed) puts("made code: vertex routines written in memory OK");
    return failed != 0;
}
