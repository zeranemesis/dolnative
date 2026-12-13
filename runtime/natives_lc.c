/* Locked cache DMA: the console moves 32-byte blocks between the 16 KiB locked cache (0xE0000000) and
   main memory through DMA registers; here it is a copy, finished when the call returns. */
#include "runtime.h"

/* LCLoadBlocks(destTag, srcAddr, numBlocks): main memory -> locked cache; 0 blocks means 128 */
PPC_NATIVE(LCLoadBlocks) {
    uint32_t n = c->r[5] ? c->r[5] : 128;
    memmove(ppc_host(c->r[3]), ppc_host(c->r[4]), n * 32);
}
/* LCStoreBlocks(destAddr, srcTag, numBlocks): locked cache -> main memory */
PPC_NATIVE(LCStoreBlocks) {
    uint32_t n = c->r[5] ? c->r[5] : 128;
    memmove(ppc_host(c->r[3]), ppc_host(c->r[4]), n * 32);
}
/* LCLoad/LCStore(dest, src, bytes): the same in chunks of up to 128 blocks */
PPC_NATIVE(LCLoadData) { memmove(ppc_host(c->r[3]), ppc_host(c->r[4]), (c->r[5] + 31) & ~31u); c->r[3] = 0; }
PPC_NATIVE(LCStoreData) { memmove(ppc_host(c->r[3]), ppc_host(c->r[4]), (c->r[5] + 31) & ~31u); c->r[3] = 0; }
PPC_NATIVE(LCQueueLength) { c->r[3] = 0; }
PPC_NATIVE(LCQueueWait) { (void)c; }
PPC_NATIVE(LCFlushQueue) { (void)c; }

/* mtspr DMAL outside the SDK's functions: DMAU holds the memory address and the length's high bits */
void ppc_lc_dma(void) {
    uint32_t up = ppc_sprs[922], low = ppc_sprs[923];
    if (!(low & 2)) return;
    uint32_t n = (up & 31) << 2 | (low >> 2 & 3);
    void *mem = ppc_host((up & ~31u) | 0x80000000u), *lc = ppc_host(low & ~31u);
    memmove(low & 0x10 ? lc : mem, low & 0x10 ? mem : lc, (n ? n : 128) * 32);
}
