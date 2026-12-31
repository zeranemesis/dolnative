/* Spider-Man 2 (Treyarch): vertex formats are converted by routines the game writes in memory at run time, six per
   pair of formats (fn_803003D8 lays them out, its twin 80300630 too). Its three writers are replaced here: each routine
   becomes two words, a mark and a blr, that only name what it does; ppc_call_indirect hands the calls to ppc_made_call.
     move     read a vertex at r3, write it at r4, attribute by attribute; returns the vertex size
     quant    set the quantization registers of both formats, from the format table of the object in r3
     restore  put back the quantization registers of the fast casts
     size     the format's number
   Call of Duty 2: Big Red One (one program per mission, the writers elsewhere in each) has the same routines, written by
   the same source: there the game writes them as they are, and the first call of each reads what it does (read_made),
   then puts the mark over its first instruction. */
#include <string.h>
#include "../runtime.h"

#define MARK 0x00D10000u /* opcode 0: never an instruction */
enum { MOVE = 1, QUANT, RESTORE, SIZE, SET };

typedef struct {
    uint8_t kind, n, size;
    struct { uint16_t from, to; uint8_t one_from, one_to, q_from, q_to; } step[16]; /* MOVE: pairs of floats */
    uint8_t nfrom, nto, from, to;                                                  /* QUANT: attributes, formats */
    struct { uint8_t from, to, bytes_from, bytes_to; } attr[8];
    /* SET: quantization registers, each half a constant and maybe a halfword of the format table (its place + 1) */
    struct { uint32_t constant, mask; uint16_t low, high; uint8_t reg; } set[8];
} Made;
static Made made[1024];
static unsigned made_count;

static void mark(PPCContext* c, uint32_t out, const Made* m) {
    unsigned i = 0;
    while (i < made_count && memcmp(&made[i], m, sizeof *m)) i++;
    if (i == sizeof made / sizeof *made) ppc_fatal(c, out, "too many vertex conversions");
    if (i == made_count) made[made_count++] = *m;
    st32(out, MARK | i);
}
static uint32_t put(PPCContext* c, uint32_t out, const Made* m) {
    mark(c, out, m);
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

/* What a routine left as the game wrote it does, 1 if it is one of these: only pairs of floats from r3 to r4, or only
   quantization registers from constants and the format table; nothing else is let through. */
static int read_made(uint32_t addr, Made* m) {
    enum { UNKNOWN, OBJECT, TABLE, VALUE };
    struct { int kind; uint32_t at, constant, mask; uint16_t low, high; } r[32], *t, *a; /* what a register holds */
    memset(m, 0, sizeof *m);
    memset(r, 0, sizeof r);
    r[3].kind = OBJECT;
    for (int i = 0; i < 80 && addr - 0x80000000u < 0x017FFFFCu; i++, addr += 4) {
        const uint32_t w = ld32(addr), d = w & 0xFFFF;
        t = &r[w >> 21 & 31], a = &r[w >> 16 & 31];
        if (w == 0x4E800020u) { if (!m->kind) m->kind = SET; return 1; } /* blr; a format without attributes sets nothing */
        if (w >> 16 == 0xE0A3 && m->kind != SET) { /* psq_l f5,(r3), then psq_st f5,(r4) */
            const uint32_t to = ld32(addr += 4);
            if (m->n == 16 || to >> 16 != 0xF0A4 || (w | to) & 0x800) return 0;
            m->kind = MOVE;
            m->step[m->n].from = w & 0x7FF, m->step[m->n].one_from = w >> 15 & 1, m->step[m->n].q_from = w >> 12 & 7;
            m->step[m->n].to = to & 0x7FF, m->step[m->n].one_to = to >> 15 & 1, m->step[m->n].q_to = to >> 12 & 7;
            m->n++;
        } else if (w >> 8 == 0x386000 && m->kind != SET && ld32(addr + 4) == 0x4E800020u) { /* li r3,size / blr */
            m->kind = MOVE, m->size = (uint8_t)w;
        } else if (m->kind == MOVE) {
            return 0;
        } else if (w == 0x80630004u && a->kind == OBJECT) { /* lwz r3,4(r3) */
            t->kind = TABLE, t->at = 0;
        } else if (w >> 26 == 14 && !(d & 0x8000)) { /* li, addi */
            if (w >> 16 & 31) {
                if (a->kind != TABLE) return 0;
                const uint32_t at = a->at + d;
                t->kind = TABLE, t->at = at;
            } else t->kind = VALUE, t->constant = d, t->mask = ~0u, t->low = t->high = 0;
        } else if (w >> 26 == 15 && !(w >> 16 & 31)) { /* lis */
            t->kind = VALUE, t->constant = d << 16, t->mask = ~0u, t->low = t->high = 0;
        } else if (w >> 26 == 25 && t == a && a->kind == VALUE && !a->high && a->mask == ~0u) { /* oris */
            a->constant |= d << 16;
        } else if (w >> 26 == 40 && a->kind == TABLE && a->at + d < 0xFFFE) { /* lhz */
            const uint32_t at = a->at + d;
            t->kind = VALUE, t->constant = 0, t->mask = ~0u, t->low = (uint16_t)(at + 1), t->high = 0;
        } else if ((w & 0xFC00FFFFu) == 0x5000801Eu && t->kind == VALUE && t->mask == ~0u && !t->high) { /* rlwimi a,t,16,0,15 */
            if (a->kind != VALUE) a->kind = VALUE, a->constant = 0, a->mask = 0, a->low = 0; /* that half is masked out next */
            a->constant = (a->constant & 0xFFFF) | t->constant << 16, a->high = t->low, a->mask |= 0xFFFF0000u;
        } else if (w == 0x7CE72838u && a->kind == VALUE && r[5].kind == VALUE && !r[5].low && !r[5].high) { /* and r7,r7,r5 */
            a->mask &= r[5].constant;
        } else if ((w & 0xFC0007FFu) == 0x7C0003A6u && t->kind == VALUE) { /* mtspr */
            const uint32_t reg = (w >> 16 & 31 | w >> 6 & 0x3E0) - 912;
            if (reg > 7 || m->n == 8) return 0;
            m->kind = SET;
            m->set[m->n].reg = (uint8_t)reg, m->set[m->n].constant = t->constant, m->set[m->n].mask = t->mask;
            m->set[m->n].low = t->low, m->set[m->n].high = t->high;
            m->n++;
        } else return 0;
    }
    return 0;
}

/* An indirect call that found no function: 1 if it was one of these routines */
int ppc_made_call(PPCContext* c, uint32_t addr) {
    uint32_t w = ld32(addr);
    if ((w & 0xFFFF0000u) != MARK) {
        Made m;
        if (w == 0x4E800020u) return 1; /* blr alone: no register to put back */
        if (!read_made(addr, &m)) return 0;
        mark(c, addr, &m); /* the game writes a routine whole before it calls it */
        w = ld32(addr);
    }
    if ((w & 0xFFFF) >= made_count) return 0;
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
    } else if (m->kind == SET) {
        const uint32_t object = c->r[3]; /* the constants' routines are given none */
        for (int i = 0; i < m->n; i++) {
            uint32_t q = m->set[i].constant;
            if (m->set[i].low) q |= ld16(ld32(object + 4) + m->set[i].low - 1);
            if (m->set[i].high) q |= (uint32_t)ld16(ld32(object + 4) + m->set[i].high - 1) << 16;
            c->gqr[m->set[i].reg] = q & m->set[i].mask;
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
