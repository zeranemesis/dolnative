/* Spider-Man 2 (Treyarch): vertex formats are converted by routines the game writes in memory at run time, six per
   pair of formats (fn_803003D8 lays them out, its twin 80300630 too). Its three writers are replaced here: each routine
   becomes two words, a mark and a blr, that only name what it does; ppc_call_indirect hands the calls to ppc_made_call.
     move     read a vertex at r3, write it at r4, attribute by attribute; returns the vertex size
     quant    set the quantization registers of both formats, from the format table of the object in r3
     restore  put back the quantization registers of the fast casts
     size     the format's number */
#include <string.h>
#include "../runtime.h"

#define MARK 0x00D10000u /* opcode 0: never an instruction */
enum { MOVE = 1, QUANT, RESTORE, SIZE };

typedef struct {
    uint8_t kind, n, size;
    struct { uint16_t from, to; uint8_t one_from, one_to, q_from, q_to; } step[16]; /* MOVE: pairs of floats */
    uint8_t nfrom, nto, from, to;                                                  /* QUANT: attributes, formats */
    struct { uint8_t from, to, bytes_from, bytes_to; } attr[8];
} Made;
static Made made[1024];
static unsigned made_count;

static uint32_t put(PPCContext* c, uint32_t out, const Made* m) {
    unsigned i = 0;
    while (i < made_count && memcmp(&made[i], m, sizeof *m)) i++;
    if (i == sizeof made / sizeof *made) ppc_fatal(c, out, "too many vertex conversions");
    if (i == made_count) made[made_count++] = *m;
    st32(out, MARK | i);
    st32(out + 4, 0x4E800020u);
    return 2;
}

/* (translated originals, absent from the other games) */
extern void g_fn_802FFED4_orig(PPCContext* c);
extern void g_fn_803001B4_orig(PPCContext* c);
extern void g_fn_802FF894_orig(PPCContext* c);
extern void g_fn_802FF874_orig(PPCContext* c);
static int spiderman2(void) { return !memcmp(ppc_host(0x80000000), "GK2", 3); }

/* (formats, from, to, quant from, quant to, out) -> words written */
PPC_NATIVE_LATE(fn_802FFED4) {
    if (!spiderman2()) { g_fn_802FFED4_orig(c); return; }
    const uint32_t fmts = c->r[3], from = c->r[4], to = c->r[5], qf = c->r[6], qt = c->r[7], out = c->r[8], sp = c->r[1];
    Made m;
    memset(&m, 0, sizeof m);
    m.kind = MOVE;
    /* the game's own list of attributes: type and count of each side, offsets */
    c->r[1] = sp - 0x40;
    const uint32_t list = c->r[1] + 0x10;
    c->r[3] = from, c->r[4] = to, c->r[5] = fmts, c->r[6] = list;
    ppc_call_indirect(c, 0x802FFDB4u);
    c->r[1] = sp;
    const int count = (int)c->r[3];
    for (int i = 0; i < count && i < 8; i++) {
        const uint32_t e = ld32(list + 4 * i), sh = 21 - 3 * i;
        const uint32_t size_from = e & 3 ? (e >> 1 & 1) + 1 : 4, size_to = e & 0x30 ? (e >> 5 & 1) + 1 : 4;
        uint32_t at_from = e >> 8 & 0xFFF, at_to = e >> 20;
        int nf = (e >> 2 & 3) + 1, nt = (e >> 6 & 3) + 1;
        for (; nf > 0 && nt > 0; nf -= 2, nt -= 2, m.n++) {
            m.step[m.n].from = (uint16_t)at_from, m.step[m.n].to = (uint16_t)at_to;
            m.step[m.n].one_from = nf == 1, m.step[m.n].one_to = nt == 1;
            m.step[m.n].q_from = qf >> sh & 7, m.step[m.n].q_to = qt >> sh & 7;
            at_from += nf == 1 ? size_from : 2 * size_from;
            at_to += nt == 1 ? size_to : 2 * size_to;
        }
    }
    m.size = ld8(ld32(fmts + 4) + ((from ? from : to) >> 28) * 32 + 6);
    c->r[3] = put(c, out, &m);
}

/* (formats, attributes, from, to, out) -> words written */
PPC_NATIVE_LATE(fn_803001B4) {
    if (!spiderman2()) { g_fn_803001B4_orig(c); return; }
    const uint32_t table = ld32(c->r[3] + 4), n = c->r[4], from = c->r[5], to = c->r[6];
    Made m;
    memset(&m, 0, sizeof m);
    m.kind = QUANT, m.n = (uint8_t)(n > 8 ? 8 : n);
    m.nfrom = from >> 24 & 15, m.nto = to >> 24 & 15, m.from = from >> 28, m.to = to >> 28;
    for (int i = 0; i < m.n; i++) {
        m.attr[i].from = from >> (21 - 3 * i) & 7, m.attr[i].to = to >> (21 - 3 * i) & 7;
        const uint32_t f = ld16(table + m.from * 32 + 8 + 2 * m.attr[i].from), t = ld16(table + m.to * 32 + 8 + 2 * m.attr[i].to);
        m.attr[i].bytes_from = (f & 7) == 2 && ((f >> 8 & 0x3F) == 3 || (f >> 8 & 0x3F) == 6);
        m.attr[i].bytes_to = (t & 7) == 2 && ((t >> 8 & 0x3F) == 3 || (t >> 8 & 0x3F) == 6);
    }
    c->r[3] = put(c, c->r[7], &m);
}

/* (attributes, out), (format, out) -> words written */
PPC_NATIVE_LATE(fn_802FF894) {
    if (!spiderman2()) { g_fn_802FF894_orig(c); return; }
    if (c->r[3] > 8) { c->r[3] = 0; return; }
    Made m;
    memset(&m, 0, sizeof m);
    m.kind = RESTORE, m.n = (uint8_t)(c->r[3] > 6 ? 6 : c->r[3]);
    c->r[3] = put(c, c->r[4], &m);
}
PPC_NATIVE_LATE(fn_802FF874) {
    if (!spiderman2()) { g_fn_802FF874_orig(c); return; }
    Made m;
    memset(&m, 0, sizeof m);
    m.kind = SIZE, m.size = c->r[3] >> 28;
    c->r[3] = put(c, c->r[4], &m);
}

/* An indirect call that found no function: 1 if it was one of these routines */
int ppc_made_call(PPCContext* c, uint32_t addr) {
    const uint32_t w = ld32(addr);
    if ((w & 0xFFFF0000u) != MARK || (w & 0xFFFF) >= made_count) return 0;
    const Made* m = &made[w & 0xFFFF];
    if (m->kind == MOVE) {
        const uint32_t from = c->r[3], to = c->r[4];
        for (int i = 0; i < m->n; i++) {
            psq_l(c, 5, from + m->step[i].from, m->step[i].one_from, m->step[i].q_from);
            psq_st(c, 5, to + m->step[i].to, m->step[i].one_to, m->step[i].q_to);
        }
        c->r[3] = m->size;
    } else if (m->kind == QUANT) {
        const uint32_t table = ld32(c->r[3] + 4), mask = (m->nto ? 0x3F07u : 0) | (m->nfrom ? 0x3F070000u : 0);
        uint32_t q = 0;
        for (int i = 0; i < m->n; i++) {
            if (i < m->nto)
                q = m->attr[i].bytes_to ? 0x0804u : ld16(table + m->to * 32 + 8 + 2 * m->attr[i].to);
            if (i < m->nfrom)
                q = (q & 0xFFFF) | (m->attr[i].bytes_from ? 0x0804u : ld16(table + m->from * 32 + 8 + 2 * m->attr[i].from)) << 16;
            q &= mask;
            c->gqr[7 - i] = q;
        }
    } else if (m->kind == RESTORE) { /* in the game's order: 7-7 lands in the last register it touched */
        for (int i = 0, k = 7 - (m->n - 3); i < m->n - 2; i++) c->gqr[5 - i] = (uint32_t)(k + i) * 0x10001u;
    } else c->r[3] = (uint32_t)((int32_t)(m->size << 28) >> 28);
    return 1;
}

/* Far buildings (fn_802AF99C): the matrix and corner colours of 64 of them are made in the locked cache and stored to
   main memory once their 64 draws are written; the console's GPU, always behind the CPU, reads them after. Here a draw
   is read as it is written (random sizes and colours): each building is stored before its own draw. */
extern void g_fn_802AF3B4_orig(PPCContext* c);
PPC_NATIVE_LATE(fn_802AF3B4) {
    if (spiderman2() && c->lr == 0x802AFF70u) {
        memcpy(ppc_host(c->r[21] + (c->r[29] - c->r[19])), ppc_host(c->r[29]), 64);
        memcpy(ppc_host(c->r[22] + (c->r[28] - ld32(c->r[1] + 32))), ppc_host(c->r[28]), 16);
    }
    g_fn_802AF3B4_orig(c);
}
