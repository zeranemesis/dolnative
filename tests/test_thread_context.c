/* Two guest threads can resume the same coroutine, whose C stack keeps
   the original register pointer. Verify handoff and preemption. */
#include <assert.h>
#include <stdio.h>
#include "thread_context.h"

int main(void) {
    PPCContext main_regs = {0}, worker_regs = {0};
    PPCContext* ctx = &worker_regs;
    main_regs.r[1] = 0x8032AD08u;
    main_regs.r[29] = 0x807E51B8u;
    worker_regs.r[1] = 0x807F5178u;
    worker_regs.r[29] = 0x807E4E98u;
    bind_registers(&ctx, &worker_regs, &main_regs);
    assert(ctx == &main_regs);
    assert(ctx->r[1] == 0x807F5178u);
    ctx->r[29] = 0x62Bu;
    bind_registers(&ctx, &worker_regs, &main_regs);
    assert(ctx->r[29] == 0x62Bu);
    PPCContext* resume = ctx;
    bind_registers(&ctx, &worker_regs, &worker_regs);
    assert(main_regs.r[1] == 0x8032AD08u && main_regs.r[29] == 0x807E51B8u);
    main_regs.r[29] = 42;
    bind_registers(&ctx, &worker_regs, resume);
    assert(ctx->r[29] == 0x62Bu);
    bind_registers(&ctx, &worker_regs, &worker_regs);
    assert(main_regs.r[29] == 42 && worker_regs.r[29] == 0x62Bu);
    assert(ctx == &worker_regs);
    puts("thread context: cross-thread jump and preemption OK");
    return 0;
}
