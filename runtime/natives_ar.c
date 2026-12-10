/* Native ARAM (the 16 MiB audio memory) and its DMA queue: a host buffer and memcpy. The audio natives
   read their samples from it, as the DSP reads ARAM. Transfers end before the call returns, and their
   callbacks run right then. */
#include <stdlib.h>
#include "runtime.h"

#define ARAM_SIZE 0x01000000u
#define ARAM_USER_BASE 0x4000u /* the first 16 KiB are reserved by the SDK */

uint8_t aram[ARAM_SIZE];
static uint32_t stack_top = ARAM_USER_BASE, dma_cb;
static int inited;

static void copy(int to_aram, uint32_t main_addr, uint32_t aram_addr, uint32_t len) {
    if (aram_addr >= ARAM_SIZE || len > ARAM_SIZE - aram_addr) ppc_fatal(ppc_current, aram_addr, "ARAM DMA out of range");
    if (to_aram) memcpy(aram + aram_addr, ppc_host(main_addr), len);
    else memcpy(ppc_host(main_addr), aram + aram_addr, len);
}

PPC_NATIVE(ARInit) { inited = 1; c->r[3] = ARAM_USER_BASE; }
PPC_NATIVE(ARCheckInit) { c->r[3] = (uint32_t)inited; }
PPC_NATIVE(ARReset) { (void)c; inited = 0; stack_top = ARAM_USER_BASE; }
PPC_NATIVE(ARGetSize) { c->r[3] = ARAM_SIZE; }
PPC_NATIVE(ARSetSize) { (void)c; }
PPC_NATIVE(ARGetBaseAddress) { c->r[3] = ARAM_USER_BASE; }
PPC_NATIVE(ARGetDMAStatus) { c->r[3] = 0; }
PPC_NATIVE(ARRegisterDMACallback) { uint32_t o = dma_cb; dma_cb = c->r[3]; c->r[3] = o; }

/* ARAlloc(length): the SDK's allocator is a stack */
static uint32_t blocks[256];
static int nblocks;
PPC_NATIVE(ARAlloc) {
    uint32_t a = stack_top;
    if (nblocks == 256 || c->r[3] > ARAM_SIZE - stack_top) ppc_fatal(c, a, "ARAM full");
    blocks[nblocks++] = c->r[3];
    stack_top += c->r[3];
    c->r[3] = a;
}
/* ARFree(&length): pops the last block and writes its size back */
PPC_NATIVE(ARFree) {
    uint32_t len = nblocks ? blocks[--nblocks] : 0;
    stack_top -= len;
    if (c->r[3]) st32(c->r[3], len);
    c->r[3] = stack_top;
}

/* ARStartDMA(type, main_addr, aram_addr, length): type 0 = main memory to ARAM */
PPC_NATIVE(ARStartDMA) {
    copy(c->r[3] == 0, c->r[4], c->r[5], c->r[6]);
    if (dma_cb) ppc_call_indirect(c, dma_cb);
}

/* ARQ: queued DMA with a callback per request. ARQRequest: next, owner, type, priority, source, dest, length, callback */
PPC_NATIVE(ARQInit) { (void)c; }
PPC_NATIVE(ARQReset) { (void)c; }
PPC_NATIVE(ARQPostRequest) {
    uint32_t req = c->r[3], type = c->r[5], src = c->r[7], dst = c->r[8], len = c->r[9], cb = c->r[10];
    st32(req + 0x04, c->r[4]);
    st32(req + 0x08, type);
    st32(req + 0x0C, c->r[6]);
    st32(req + 0x10, src);
    st32(req + 0x14, dst);
    st32(req + 0x18, len);
    st32(req + 0x1C, cb);
    /* The copy is over when this returns, so its completion callback runs now: games spin on the
       counter it updates (MP4: while (HuARDMACheck());) and no interrupt can break into that loop.
       A callback that posts the next request (Metroid Prime's streaming) gets it run after it returns,
       not inside it: a long chain would otherwise overflow the host stack. */
    /* sysdolphin (Melee) posts from its own interrupt callbacks and changes its state after the post: its callbacks
       come at the next wait point, as the interrupt would */
    static int later = -1;
    if (later < 0) later = ppc_func_addr("HSD_DevComRequest") != 0;
    if (later) {
        copy(type == 0, type == 0 ? src : dst, type == 0 ? dst : src, len);
        ppc_defer(cb, req, 0);
        return;
    }
    static uint32_t queue[256];
    static unsigned head, tail;
    static int busy;
    queue[tail++ % 256] = req;
    if (busy) return;
    busy = 1;
    uint32_t r3 = c->r[3];
    while (head != tail) {
        uint32_t q = queue[head++ % 256], qsrc = ld32(q + 0x10), qdst = ld32(q + 0x14), qlen = ld32(q + 0x18);
        if (ld32(q + 0x08) == 0) copy(1, qsrc, qdst, qlen);
        else copy(0, qdst, qsrc, qlen);
        uint32_t qcb = ld32(q + 0x1C);
        if (qcb) {
            c->r[3] = q;
            ppc_call_indirect(c, qcb);
        }
    }
    busy = 0;
    c->r[3] = r3;
}
PPC_NATIVE(ARQRemoveRequest) { (void)c; }
PPC_NATIVE(ARQRemoveOwnerRequest) { c->r[3] = 0; }
PPC_NATIVE(ARQFlushQueue) { (void)c; }
PPC_NATIVE(ARQSetChunkSize) { (void)c; }
PPC_NATIVE(ARQGetChunkSize) { c->r[3] = 4096; }
PPC_NATIVE(ARQCheckInit) { c->r[3] = 1; }
