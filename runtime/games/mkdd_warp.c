/* Optional MKDD course override for testing all 16 GP courses (and battle arenas).
   Inactive unless DOLN_MKDD_COURSE=<id> is set:
     33=Baby Park, 34=Peach Beach, 35=Daisy Cruiser, 36=Luigi Circuit, 37=Mario Circuit,
     38=Yoshi Circuit, 40=Mushroom Bridge, 41=Mushroom City, 42=Waluigi Stadium,
     43=Wario Colosseum, 44=Dino Dino Jungle, 45=DK Mountain, 47=Bowser's Castle,
     49=Rainbow Road, 50=Dry Dry Desert, 51=Sherbet Land. */
#include <stdio.h>
#include <stdlib.h>
#include "../runtime.h"

extern void g_loadCourseData__6ResMgrF9ECourseIDQ26ResMgr11CourseOrder_orig(PPCContext* c);
extern void g_setRaceCourse__Q29GameAudio10ParametersF9ECourseID_orig(PPCContext* c);

static int wanted_course(void) {
    static int val = -2;
    if (val == -2) {
        const char* s = getenv("DOLN_MKDD_COURSE");
        val = (s && *s) ? atoi(s) : -1;
    }
    return val;
}

PPC_NATIVE(loadCourseData__6ResMgrF9ECourseIDQ26ResMgr11CourseOrder) {
    int w = wanted_course();
    if (w >= 0) {
        uint32_t orig = c->r[3];
        c->r[3] = (uint32_t)w;
        uint32_t name_fn = ppc_func_addr("getCrsArcName__6ResMgrF9ECourseID");
        const char* cname = "?";
        if (name_fn) {
            PPCContext saved = *c;
            ppc_call_indirect(c, name_fn);
            if (c->r[3]) cname = (const char*)ppc_host(c->r[3]);
            *c = saved;
        }
        fprintf(stderr, "dolnative: MKDD course warp %u -> %d (%s)\n", orig, w, cname);
    }
    g_loadCourseData__6ResMgrF9ECourseIDQ26ResMgr11CourseOrder_orig(c);
}

PPC_NATIVE(setRaceCourse__Q29GameAudio10ParametersF9ECourseID) {
    int w = wanted_course();
    if (w >= 0) c->r[3] = (uint32_t)w;
    g_setRaceCourse__Q29GameAudio10ParametersF9ECourseID_orig(c);
}
