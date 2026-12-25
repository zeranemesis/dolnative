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

/* Screens laid out as one (the pause's lines from the controller to its labels, the tables of results and records, a cup's
   panel and its OK): in widescreen they stay together in the middle, not each label carried to an edge. 2: against the left
   side, for the list of the records, whose bars run off it */
extern void aurora_set_widescreen_page(int on);
/* the games translated before these natives have no "not in this game" stub for them (sms_native.c) */
#define ORIG(f) \
    __pragma(comment(linker, "/alternatename:g_" #f "_orig=sms_no_cardload")) \
    extern void g_##f##_orig(PPCContext* c);
static void page(PPCContext* c, void (*draw)(PPCContext*)) {
    aurora_set_widescreen_page(1);
    draw(c);
    aurora_set_widescreen_page(0);
}
/* (each PPC_NATIVE written out: tools/recomp.py finds the natives by that text) */
ORIG(draw__7Pause2DFv)
PPC_NATIVE(draw__7Pause2DFv) { page(c, g_draw__7Pause2DFv_orig); }
ORIG(draw__7Award2DFv)
PPC_NATIVE(draw__7Award2DFv) { page(c, g_draw__7Award2DFv_orig); }
ORIG(draw__8Result2DFv)
PPC_NATIVE(draw__8Result2DFv) { page(c, g_draw__8Result2DFv_orig); }
ORIG(draw__6Demo2DFv)
PPC_NATIVE(draw__6Demo2DFv) { page(c, g_draw__6Demo2DFv_orig); }
ORIG(draw__17SceneCourseSelectFv)
PPC_NATIVE(draw__17SceneCourseSelectFv) { page(c, g_draw__17SceneCourseSelectFv_orig); }
ORIG(draw__14SceneMapSelectFv)
PPC_NATIVE(draw__14SceneMapSelectFv) { page(c, g_draw__14SceneMapSelectFv_orig); }
/* the characters and karts of SceneMenu, in the frames of their page */
ORIG(draw__17CharacterSelect3DFif)
PPC_NATIVE(draw__17CharacterSelect3DFif) {
    aurora_set_widescreen_page(3);
    g_draw__17CharacterSelect3DFif_orig(c);
    aurora_set_widescreen_page(0);
}

static int records;
ORIG(draw__11SceneRecordFv)
PPC_NATIVE(draw__11SceneRecordFv) {
    records = 1;
    g_draw__11SceneRecordFv_orig(c);
    records = 0;
}
extern void jsystem_screen(PPCContext* c); /* jsystem_redraw.c */
ORIG(draw__9J2DScreenFffPC14J2DGrafContext)
PPC_NATIVE(draw__9J2DScreenFffPC14J2DGrafContext) {
    jsystem_screen(c);
    /* the characters' screens of SceneMenu, one for each number of players, and the OK over them (GM4P01's addresses) */
    static const uint32_t characters[] = {0x801584FCu, 0x80158514u, 0x8015852Cu, 0x80158544u, 0x8015884Cu};
    int page = records ? c->lr == 0x80132E2Cu ? 2 : 1 : 0; /* 2: the list of the records */
    static int faces; /* the grid of faces comes after them, in the screen that holds the other menus' small title too */
    for (int i = 0; i < 5; i++) if (c->lr == characters[i]) page = faces = 1;
    if (c->lr == 0x80158558u) page = faces, faces = 0;
    if (!page) { g_draw__9J2DScreenFffPC14J2DGrafContext_orig(c); return; }
    aurora_set_widescreen_page(page);
    g_draw__9J2DScreenFffPC14J2DGrafContext_orig(c);
    aurora_set_widescreen_page(0);
}
