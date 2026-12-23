"""Disc callbacks stay queued when an ARAM interrupt runs the others, and keep their order (runtime.c, taken as it is)."""
import pathlib, re, subprocess, sys, tempfile
src = (pathlib.Path(__file__).parent.parent / "runtime/runtime.c").read_text(encoding="utf-8")
part = src[src.index("typedef struct { uint32_t fn, a0, a1, disc; } Deferred;"):src.index("void ppc_fatal(")]
main = r'''
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>
typedef struct { uint32_t r[32], lr; } PPCContext;
static char out[64]; static int n;
static void ppc_idle_signal(void) {}
void ppc_run_deferred(PPCContext* c); void ppc_defer(uint32_t, uint32_t, uint32_t);
static void ppc_call_indirect(PPCContext* c, uint32_t fn) { out[n++] = (char)fn; if (fn == 'n') ppc_defer('m', 0, 0), ppc_run_deferred(c); }
''' + part + r'''
#include <string.h>
static int is(const char* s) { out[n] = 0; int ok = !strcmp(out, s); if (!ok) printf("%s, not %s\n", out, s); n = 0; return ok; }
int main(void) {
    PPCContext c = {0};
    ppc_defer('a', 0, 0); ppc_defer_disc('D', 0, 0); ppc_defer('b', 0, 0); ppc_defer_disc('E', 0, 0);
    ppc_hold_disc = 1; ppc_run_deferred(&c); ppc_run_deferred(&c); /* the retrace, in the same interrupt */ if (!is("ab")) return 1; ppc_hold_disc = 0;
    ppc_run_deferred(&c); if (!is("DE")) return 1;
    ppc_defer('n', 0, 0); ppc_defer_disc('D', 0, 0); ppc_defer('b', 0, 0); /* a callback that empties the queue itself */
    ppc_hold_disc = 1; ppc_run_deferred(&c); if (!is("nbm") || ppc_deferred_pending() != 1) return 1; ppc_hold_disc = 0; ppc_run_deferred(&c); if (!is("D")) return 1;
    for (int i = 0; i < 300; i++) ppc_defer_disc('D', 0, 0);
    ppc_hold_disc = 1; ppc_run_deferred(&c); if (n || ppc_deferred_pending() != 300) return 1;
    return 0;
}
'''
with tempfile.TemporaryDirectory() as d:
    f = pathlib.Path(d, "t.c"); f.write_text(main, encoding="utf-8")
    subprocess.run(["clang", "-w", "-o", str(f.with_suffix(".exe")), str(f)], check=True)
    sys.exit(subprocess.run([str(f.with_suffix(".exe"))]).returncode)
