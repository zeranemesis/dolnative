/* J3D (JSystem's 3D engine, Twilight Princess and later) made native: the lists J3D builds for its
   materials (J3DDisplayListObj::beginDL ... endDL) are recorded as GX calls, like the game's own
   GXBeginDisplayList lists (extern/aurora/lib/gx/direct.hpp), and J3DDisplayListObj::callDL runs them.
   The functions that write a list (J3DGD*, the material blocks) are replaced here one by one by GX calls;
   bytes still written by translated code join the recording in order (gd_flush) and are counted
   (DOLN_J3D_STATS) until none is left. Layouts: libs/JSystem in the TP decomp. */
#include <stdlib.h>
#include <string.h>
#include "../gx_bridge.h"

void dolnative_gd_bytes(const void* data, uint32_t length);
static uint32_t j3d_sys(void); /* the J3DSys object (j3dSys) */
void dolnative_gd_begin(void* list, uint32_t size);
uint32_t dolnative_gd_end(void);
extern void g_GDInitGDLObj_orig(PPCContext* c);
extern void g_beginDL__17J3DDisplayListObjFv_orig(PPCContext* c);
extern void g_endPatch__17J3DDisplayListObjFv_orig(PPCContext* c);
extern void g_endDL__17J3DDisplayListObjFv_orig(PPCContext* c);
extern void g_makeDisplayList_private__11J3DMaterialFP17J3DDisplayListObj_orig(PPCContext* c);

/* GDLObj { u8* start; u32 length; u8* ptr; u8* top; } (the SDK's GD library) */
static uint32_t gd_current;

/* Sunshine's J3D (2002) is older than TP's: other layouts, its lists made by J3DDrawPacket */
static int j3d_sms(void) { static int s = -1; if (s < 0) s = !memcmp(ppc_host(0x80000000), "GMS", 3); return s; }
/* The Wind Waker's J3D (2002) sits between: TP's material blocks, but 4-byte J3DTexCoords, a J3DFog pointer in
   J3DPEBlockFull, no J3DDrawPacket::mpTexMtxObj, and J3DSys / J3DVertexData fields elsewhere (the TWW decomp) */
static int j3d_tww(void) { static int t = -1; if (t < 0) t = !memcmp(ppc_host(0x80000000), "GZL", 3); return t; }

/* A translated function of the game, by name (0 when this game does not have it). */
static uint32_t func(const char* name) {
    for (unsigned i = 0; i < ppc_func_count; i++)
        if (!strcmp(ppc_funcs[i].name, name)) return ppc_funcs[i].addr;
    return 0;
}

static uint64_t raw_bytes, raw_bp[256], raw_xf[0x1100 / 16 + 1], raw_cp[256];
static int stats_on(void) { static int s = -1; if (s < 0) s = getenv("DOLN_J3D_STATS") != NULL; return s; }

static void count_raw(const uint8_t* p, uint32_t n) {
    raw_bytes += n;
    for (uint32_t i = 0; i < n;) {
        uint8_t op = p[i];
        if (op == 0x61 && i + 5 <= n) { raw_bp[p[i + 1]]++; i += 5; }
        else if (op == 0x10 && i + 5 <= n) {
            uint32_t len = (p[i + 1] << 8 | p[i + 2]) + 1, addr = p[i + 3] << 8 | p[i + 4];
            raw_xf[(addr < 0x1100 ? addr : 0x1100) / 16]++;
            i += 5 + 4 * len;
        } else if (op == 0x08 && i + 6 <= n) { raw_cp[p[i + 1]]++; i += 6; }
        else i++;
    }
}

static void print_stats(void) {
    fprintf(stderr, "j3d: %llu raw bytes left;", (unsigned long long)raw_bytes);
    for (int r = 0; r < 256; r++) if (raw_bp[r]) fprintf(stderr, " bp%02X:%llu", r, (unsigned long long)raw_bp[r]);
    for (int r = 0; r <= 0x1100 / 16; r++) if (raw_xf[r]) fprintf(stderr, " xf%04X:%llu", r * 16, (unsigned long long)raw_xf[r]);
    for (int r = 0; r < 256; r++) if (raw_cp[r]) fprintf(stderr, " cp%02X:%llu", r, (unsigned long long)raw_cp[r]);
    fprintf(stderr, "\n");
}

/* The material each list was made from (J3DMaterial::makeDisplayList_private), to make it again when the
   game patches it. Open addressing on the list's address. */
typedef struct { uint32_t list, material, dlobj; } Made;
static Made* made;
static uint32_t made_cap, made_n;

static Made* made_find(uint32_t list, int add) {
    if (add && made_n * 2 >= made_cap) {
        Made* old = made;
        uint32_t old_cap = made_cap;
        made_cap = made_cap ? made_cap * 2 : 4096;
        made = calloc(made_cap, sizeof *made);
        made_n = 0;
        for (uint32_t i = 0; i < old_cap; i++)
            if (old[i].list) *made_find(old[i].list, 1) = old[i];
        free(old);
    }
    if (!made_cap) return NULL;
    for (uint32_t i = (list >> 5) * 2654435761u & (made_cap - 1);; i = (i + 1) & (made_cap - 1)) {
        if (made[i].list == list) return &made[i];
        if (!made[i].list) {
            if (!add) return NULL;
            made[i].list = list;
            made_n++;
            return &made[i];
        }
    }
}

/* The J3D list being written: recorded (j3d_gd_session 1), or patched (2: its bytes are dropped and the list is
   made again from its material). GDSetCurrent is inline: lists are found through J3DDisplayListObj, the
   GD object through GDInitGDLObj. */
int j3d_gd_session;
static uint32_t gd_last_init, session_list, making_material, making_dlobj;

static int env_flag(const char* name) { return getenv(name) != NULL; }
static int j3d_skip(const char* name);
static int j3d_off(void) { static int o = -1; if (o < 0) o = env_flag("DOLN_J3D_OFF"); return o; }

static int drop_num_tex_gens; /* J3DMaterial::diff's J3DGDSetNumTexGens (9 bytes) after J3DGDSetGenMode_3Param */

/* Bytes the translated code wrote into the current GD list since the last call: into the recording */
static void gd_flush(void) {
    if (!gd_current) return;
    uint32_t start = ld32(gd_current), ptr = ld32(gd_current + 8);
    int drop = drop_num_tex_gens;
    drop_num_tex_gens = 0;
    if (ptr <= start) return;
    if (drop && ptr - start == 9) { st32(gd_current + 8, start); return; }
    if (j3d_gd_session == 1) {
        if (stats_on()) {
            static const char* said[32];
            int k = 0;
            while (k < 32 && said[k] && said[k] != ppc_last_native) k++;
            if (k < 32 && !said[k]) {
                said[k] = ppc_last_native;
                fprintf(stderr, "j3d: %u raw bytes (0x%02X...) in a list after %s\n", ptr - start, ld8(start), ppc_last_native);
            }
            count_raw(ppc_host(start), ptr - start);
        }
        dolnative_gd_bytes(ppc_host(start), ptr - start);
    }
    st32(gd_current + 8, start);
}

static void remake(PPCContext* c, uint32_t list);

PPC_NATIVE(GDInitGDLObj) {
    gd_last_init = c->r[3];
    g_GDInitGDLObj_orig(c);
}

/* J3DDisplayListObj { void* mpDisplayList[2]; u32 mSize; u32 mMaxSize; }: a recorded list is its tag */
PPC_NATIVE(beginDL__17J3DDisplayListObjFv) {
    uint32_t obj = c->r[3];
    g_beginDL__17J3DDisplayListObjFv_orig(c); /* swaps the halves, GD writes go to the new one */
    if (j3d_off()) return;
    gd_current = gd_last_init;
    session_list = ld32(obj);
    j3d_gd_session = 1;
    dolnative_gd_begin(ppc_host(session_list), ld32(obj + 12));
}

PPC_NATIVE(endDL__17J3DDisplayListObjFv) {
    uint32_t obj = c->r[3];
    if (j3d_gd_session != 1) { g_endDL__17J3DDisplayListObjFv_orig(c); return; }
    if (making_material && gd_current && ld32(gd_current + 8) - ld32(gd_current) == 18 && !j3d_skip("drop")) {
        /* J3DGDSetNumChans + J3DGDSetNumTexGens (two one-word XF writes) after the colour block: they repeat
           the counts J3DGDSetGenMode set */
        st32(gd_current + 8, ld32(gd_current));
    }
    gd_flush();
    g_endDL__17J3DDisplayListObjFv_orig(c); /* pads, restores interrupts, ends GD */
    dolnative_gd_end();                     /* the list now holds the tag of its recording */
    j3d_gd_session = 0;
    gd_current = 0;
    if (making_material) {
        Made* m = made_find(session_list, 1);
        m->material = making_material;
        m->dlobj = making_dlobj;
    }
    st32(obj + 8, 32);
    c->r[3] = 32;
    static uint32_t lists;
    if (stats_on() && (++lists & 0x3FFF) == 0) print_stats();
}

/* Sunshine: J3DDrawPacket { ...; GDLObj mGDList @0x20; J3DDisplayListObj* mpDisplayListObj @0x30 } writes the
   material lists (J3DMaterial::makeDisplayList); beginPatch is beginDL, endPatch keeps the size */
extern void g_beginDL__13J3DDrawPacketFv_orig(PPCContext* c);
extern void g_endDL__13J3DDrawPacketFv_orig(PPCContext* c);
extern void g_endPatch__13J3DDrawPacketFv_orig(PPCContext* c);
static uint32_t draw_packet_obj;
PPC_NATIVE(beginDL__13J3DDrawPacketFv) {
    uint32_t packet = c->r[3];
    g_beginDL__13J3DDrawPacketFv_orig(c); /* swaps the halves, GD writes go to the new one */
    if (!j3d_sms() || j3d_off() || j3d_gd_session) return; /* other J3D versions: their own natives above */
    draw_packet_obj = ld32(packet + 0x30);
    gd_current = packet + 0x20;
    session_list = ld32(draw_packet_obj);
    j3d_gd_session = 1;
    dolnative_gd_begin(ppc_host(session_list), ld32(draw_packet_obj + 12));
}
static void draw_packet_end(PPCContext* c, void (*orig)(PPCContext*)) {
    if (j3d_gd_session != 1 || !draw_packet_obj) { orig(c); return; }
    gd_flush();
    orig(c);
    dolnative_gd_end(); /* the list now holds the tag of its recording */
    j3d_gd_session = 0;
    gd_current = 0;
    st32(draw_packet_obj + 8, 32);
    c->r[3] = 32;
    draw_packet_obj = 0;
}
PPC_NATIVE(endDL__13J3DDrawPacketFv) { draw_packet_end(c, g_endDL__13J3DDrawPacketFv_orig); }
PPC_NATIVE(endPatch__13J3DDrawPacketFv) { draw_packet_end(c, g_endPatch__13J3DDrawPacketFv_orig); }

/* J3DMatPacket::beginDiff / endDiff: the list of what changes between the shapes of a material, in the first
   shape packet's J3DDisplayListObj. TP calls beginDL/endDL there (recorded above); older J3D (MKDD) has them
   inline, so the list is recorded here when nothing did yet. */
static uint32_t diff_dlobj;
extern void g_beginDiff__12J3DMatPacketFv_orig(PPCContext* c);
extern void g_endDiff__12J3DMatPacketFv_orig(PPCContext* c);
PPC_NATIVE(beginDiff__12J3DMatPacketFv) {
    uint32_t packet = c->r[3];
    g_beginDiff__12J3DMatPacketFv_orig(c);
    diff_dlobj = 0;
    if (j3d_off() || j3d_gd_session) return;
    uint32_t obj = ld32(ld32(packet + (j3d_tww() ? 0x24 : 0x28)) + 0x20); /* mpInitShapePacket->mpDisplayListObj */
    if (!obj) return;
    diff_dlobj = obj;
    gd_current = gd_last_init;
    session_list = ld32(obj);
    j3d_gd_session = 1;
    dolnative_gd_begin(ppc_host(session_list), ld32(obj + 12));
}
PPC_NATIVE(endDiff__12J3DMatPacketFv) {
    if (!diff_dlobj || j3d_gd_session != 1) {
        g_endDiff__12J3DMatPacketFv_orig(c);
        return;
    }
    uint32_t obj = diff_dlobj;
    diff_dlobj = 0;
    gd_flush();
    g_endDiff__12J3DMatPacketFv_orig(c);
    dolnative_gd_end();
    j3d_gd_session = 0;
    gd_current = 0;
    st32(obj + 8, 32);
}

PPC_NATIVE(beginPatch__17J3DDisplayListObjFv) {
    uint32_t obj = c->r[3];
    g_beginDL__17J3DDisplayListObjFv_orig(c);
    if (j3d_off()) return;
    /* The Wind Waker's lists from model files (below): patched in place by the game's own writes, as on the console */
    if (j3d_tww() && !made_find(ld32(obj), 0)) return;
    gd_current = gd_last_init;
    session_list = ld32(obj);
    j3d_gd_session = 2;
}

/* The Wind Waker's BDL models keep their materials' lists from the file (MDL3), which J3D patches in place
   (texture numbers, colours) and no native makes: the command processor reads them when they are called.
   shortcut: read at every draw; making them from the material's blocks (J3DTevBlockPatched...) would need
   what those blocks do not keep (swap tables, konstant alpha selections, ambient colours). */
void aurora_read_lists(_Bool on);
#define FILE_LIST_LOAD(name)                    \
    extern void g_##name##_orig(PPCContext* c); \
    PPC_NATIVE(name) {                          \
        int t = j3d_tww();                      \
        if (t) aurora_read_lists(1);            \
        g_##name##_orig(c);                     \
        if (t) aurora_read_lists(0);            \
    }
/* PPC_NATIVE(load__18J3DPatchedMaterialFv) PPC_NATIVE(loadSharedDL__18J3DPatchedMaterialFv)
   PPC_NATIVE(load__17J3DLockedMaterialFv) PPC_NATIVE(loadSharedDL__17J3DLockedMaterialFv) */
FILE_LIST_LOAD(load__18J3DPatchedMaterialFv)
FILE_LIST_LOAD(loadSharedDL__18J3DPatchedMaterialFv)
FILE_LIST_LOAD(load__17J3DLockedMaterialFv)
FILE_LIST_LOAD(loadSharedDL__17J3DLockedMaterialFv)

/* The end of a patch (after beginPatch, or beginDL as some game code does): the list made again */
PPC_NATIVE(endPatch__17J3DDisplayListObjFv) {
    int was = j3d_gd_session;
    if (was) {
        if (gd_current) st32(gd_current + 8, ld32(gd_current)); /* the patch's bytes: dropped */
        if (was == 1) dolnative_gd_end();
        j3d_gd_session = 0;
        gd_current = 0;
    }
    g_endPatch__17J3DDisplayListObjFv_orig(c);
    if (was) {
        uint32_t r3 = c->r[3];
        remake(c, session_list);
        c->r[3] = r3;
    }
}

/* J3DMaterial::makeDisplayList (into j3dSys.mMatPacket's list) and makeSharedDisplayList (into its own): what
   the list is made from, for J3D versions without makeDisplayList_private (MKDD) */
#define MAKING(name, dlobj_expr)                                             extern void g_##name##_orig(PPCContext* c);                              PPC_NATIVE(name) {                                                           uint32_t saved_m = making_material, saved_d = making_dlobj;              making_material = c->r[3];                                               making_dlobj = dlobj_expr;                                               g_##name##_orig(c);                                                      making_material = saved_m;                                               making_dlobj = saved_d;                                              }
/* PPC_NATIVE(makeDisplayList__11J3DMaterialFv) PPC_NATIVE(makeSharedDisplayList__11J3DMaterialFv) */
MAKING(makeDisplayList__11J3DMaterialFv, j3d_sys() ? ld32(ld32(j3d_sys() + 0x3C) + 0x20) : 0) /* J3DDrawPacket::mpDisplayListObj */
MAKING(makeSharedDisplayList__11J3DMaterialFv, ld32(c->r[3] + 0x48))                       /* J3DMaterial::mSharedDLObj */

PPC_NATIVE(makeDisplayList_private__11J3DMaterialFP17J3DDisplayListObj) {
    uint32_t saved_m = making_material, saved_d = making_dlobj;
    making_material = c->r[3];
    making_dlobj = c->r[4];
    g_makeDisplayList_private__11J3DMaterialFP17J3DDisplayListObj_orig(c);
    making_material = saved_m;
    making_dlobj = saved_d;
}

/* TP patches the texture numbers of a model's shared lists itself (GD at the list's start, no J3D call):
   mDoExt_modelTexturePatch, and mDoExt_setupShareTexture / mDoExt_setupStageTexture when a model takes its
   textures from another model or from the stage. Their lists are made again. */
static uint32_t j3dsys;
static void remake_shared(PPCContext* c, uint32_t data) {
    /* J3DModelData::mMaterialTable { vtbl; u16 mMaterialNum; ...; J3DMaterial** @8; ...; J3DTexture* @0x14 } */
    uint32_t n = ld16(data + 0x58 + 4), table = ld32(data + 0x58 + 8), texture = ld32(data + 0x58 + (j3d_tww() ? 0x18 : 0x14));
    if (!j3d_sys()) return;
    uint32_t was = ld32(j3dsys + 0x58);
    st32(j3dsys + 0x58, texture); /* the lists load this model's textures (j3dSys.mTexture) */
    for (uint32_t i = 0; i < n; i++) {
        uint32_t dlobj = ld32(ld32(table + 4 * i) + 0x48); /* J3DMaterial::mSharedDLObj */
        if (dlobj) remake(c, ld32(dlobj));
    }
    st32(j3dsys + 0x58, was);
}
#define SHARED_PATCH(name)                      \
    extern void g_##name##_orig(PPCContext* c); \
    PPC_NATIVE(name) {                          \
        uint32_t data = c->r[3];                \
        g_##name##_orig(c);                     \
        if (!j3d_off()) remake_shared(c, data); \
    }
/* PPC_NATIVE(mDoExt_modelTexturePatch__FP12J3DModelData) PPC_NATIVE(mDoExt_setupStageTexture__FP12J3DModelData)
   PPC_NATIVE(mDoExt_setupShareTexture__FP12J3DModelDataP12J3DModelData) */
SHARED_PATCH(mDoExt_modelTexturePatch__FP12J3DModelData)
SHARED_PATCH(mDoExt_setupStageTexture__FP12J3DModelData)
SHARED_PATCH(mDoExt_setupShareTexture__FP12J3DModelDataP12J3DModelData)

/* shortcut: a patch (new texture numbers, colours...) makes the whole list again from the material, which
   also brings in anything else changed in it since; a patch of only some parts is needed if a game relies
   on the rest staying as it was. */
static void remake(PPCContext* c, uint32_t list) {
    Made* found = made_find(list, 0);
    if (!found || !found->material) {
        static int n;
        if (n++ < 5) fprintf(stderr, "j3d: patch of list 0x%08X, made from no known material\n", list);
        return;
    }
    Made m = *found;
    static uint32_t make, make_shared;
    if (!make) make = func("makeDisplayList_private__11J3DMaterialFP17J3DDisplayListObj");
    if (!make_shared) make_shared = func("makeSharedDisplayList__11J3DMaterialFv");
    if (!make) { /* J3D without makeDisplayList_private (MKDD): only a material's own list can be made again */
        if (!make_shared || ld32(m.material + 0x48) != m.dlobj) {
            static int n;
            if (n++ < 5) fprintf(stderr, "j3d: patch of list 0x%08X: no way to make it again here\n", list);
            return;
        }
        uint32_t b0s = ld32(m.dlobj), b1s = ld32(m.dlobj + 4), sizes = ld32(m.dlobj + 8);
        st32(m.dlobj, list);
        st32(m.dlobj + 4, list);
        uint32_t lr = c->lr, r3 = c->r[3];
        c->r[3] = m.material;
        ppc_call_indirect(c, make_shared);
        c->lr = lr;
        c->r[3] = r3;
        st32(m.dlobj, b0s);
        st32(m.dlobj + 4, b1s);
        st32(m.dlobj + 8, sizes);
        return;
    }
    uint32_t b0 = ld32(m.dlobj), b1 = ld32(m.dlobj + 4), size = ld32(m.dlobj + 8);
    st32(m.dlobj, list); /* beginDL swaps: both halves name the patched list */
    st32(m.dlobj + 4, list);
    uint32_t lr = c->lr, r3 = c->r[3], r4 = c->r[4];
    c->r[3] = m.material;
    c->r[4] = m.dlobj;
    ppc_call_indirect(c, make);
    c->lr = lr;
    c->r[3] = r3;
    c->r[4] = r4;
    st32(m.dlobj, b0);
    st32(m.dlobj + 4, b1);
    st32(m.dlobj + 8, size);
}

/* ---- The material blocks, as GX calls. Each reads its J3D object (layouts from J3DMatBlock.h) and sets
   what its translated code would have written into the list. Outside a recording (the game writing a
   list by itself) the translated code runs; inside a patch, nothing (the list is made again). */
/* j3dsys: the J3DSys object (j3dSys), declared above */

extern void g___ct__6J3DSysFv_orig(PPCContext* c);
PPC_NATIVE(__ct__6J3DSysFv) {
    j3dsys = c->r[3];
    g___ct__6J3DSysFv_orig(c);
}

/* DOLN_J3D_SKIP=prefix: natives whose name starts with it run the translated code (to find a faulty one) */
static int j3d_skip(const char* name) {
    static const char* skip;
    static int checked;
    if (!checked) { skip = getenv("DOLN_J3D_SKIP"); checked = 1; }
    for (const char* p = skip; p && *p;) { /* comma-separated prefixes */
        size_t n = strcspn(p, ",");
        if (n && strncmp(name, p, n) == 0) return 1;
        p += n + (p[n] == ',');
    }
    return 0;
}

#define J3D_BLOCK(name)                                                         \
    extern void g_##name##_orig(PPCContext* c);                                 \
    static void name##_gx(PPCContext* c, uint32_t self);                        \
    PPC_NATIVE(name) {                                                          \
        if (j3d_gd_session != 1 || j3d_off() || j3d_skip(#name)) {              \
            if (j3d_gd_session != 2) g_##name##_orig(c);                        \
            return;                                                             \
        }                                                                       \
        gd_flush();                                                             \
        name##_gx(c, c->r[3]);                                                  \
    }                                                                           \
    static void name##_gx(PPCContext* c, uint32_t self)


/* tools/recomp.py finds natives by their PPC_NATIVE(name) text:
   PPC_NATIVE(load__21J3DColorBlockLightOffFv) PPC_NATIVE(load__22J3DColorBlockAmbientOnFv)
   PPC_NATIVE(load__20J3DColorBlockLightOnFv) PPC_NATIVE(load__15J3DTexGenBlock4Fv)
   PPC_NATIVE(load__19J3DTexGenBlockBasicFv) PPC_NATIVE(load__12J3DTevBlock1Fv) PPC_NATIVE(load__12J3DTevBlock2Fv)
   PPC_NATIVE(load__12J3DTevBlock4Fv) PPC_NATIVE(load__13J3DTevBlock16Fv) PPC_NATIVE(load__15J3DIndBlockFullFv)
   PPC_NATIVE(load__13J3DPEBlockOpaFv) PPC_NATIVE(load__17J3DPEBlockTexEdgeFv) PPC_NATIVE(load__13J3DPEBlockXluFv)
   PPC_NATIVE(load__16J3DPEBlockFogOffFv) PPC_NATIVE(load__14J3DPEBlockFullFv)
   PPC_NATIVE(diffMatColor__21J3DColorBlockLightOffFv) PPC_NATIVE(diffColorChan__21J3DColorBlockLightOffFv)
   PPC_NATIVE(diffMatColor__20J3DColorBlockLightOnFv) PPC_NATIVE(diffAmbColor__20J3DColorBlockLightOnFv)
   PPC_NATIVE(diffColorChan__20J3DColorBlockLightOnFv) PPC_NATIVE(diffLightObj__20J3DColorBlockLightOnFUl)
   PPC_NATIVE(diff__21J3DColorBlockLightOffFUl) PPC_NATIVE(diff__20J3DColorBlockLightOnFUl)
   PPC_NATIVE(diffTexMtx__21J3DTexGenBlockPatchedFv) PPC_NATIVE(diffTexGen__21J3DTexGenBlockPatchedFv)
   PPC_NATIVE(diff__15J3DIndBlockFullFUl) PPC_NATIVE(diffFog__14J3DPEBlockFullFv)
   PPC_NATIVE(diffBlend__14J3DPEBlockFullFv) PPC_NATIVE(diffBlend__16J3DPEBlockFogOffFv)
   PPC_NATIVE(diffTexNo__18J3DTevBlockPatchedFv) PPC_NATIVE(diffTevStage__18J3DTevBlockPatchedFv)
   PPC_NATIVE(diffTevStageIndirect__18J3DTevBlockPatchedFv) PPC_NATIVE(diffTevReg__18J3DTevBlockPatchedFv)
   PPC_NATIVE(diffTexCoordScale__18J3DTevBlockPatchedFv) PPC_NATIVE(diffTexNo__12J3DTevBlock1Fv)
   PPC_NATIVE(diffTevStage__12J3DTevBlock1Fv) PPC_NATIVE(diffTevStageIndirect__12J3DTevBlock1Fv)
   PPC_NATIVE(diffTevReg__12J3DTevBlock1Fv) PPC_NATIVE(diffTexCoordScale__12J3DTevBlock1Fv)
   PPC_NATIVE(diffTexNo__12J3DTevBlock2Fv) PPC_NATIVE(diffTevStage__12J3DTevBlock2Fv)
   PPC_NATIVE(diffTevStageIndirect__12J3DTevBlock2Fv) PPC_NATIVE(diffTevReg__12J3DTevBlock2Fv)
   PPC_NATIVE(diffTexCoordScale__12J3DTevBlock2Fv) PPC_NATIVE(diffTexNo__12J3DTevBlock4Fv)
   PPC_NATIVE(diffTevStage__12J3DTevBlock4Fv) PPC_NATIVE(diffTevStageIndirect__12J3DTevBlock4Fv)
   PPC_NATIVE(diffTevReg__12J3DTevBlock4Fv) PPC_NATIVE(diffTexCoordScale__12J3DTevBlock4Fv)
   PPC_NATIVE(diffTexNo__13J3DTevBlock16Fv) PPC_NATIVE(diffTevStage__13J3DTevBlock16Fv)
   PPC_NATIVE(diffTevStageIndirect__13J3DTevBlock16Fv) PPC_NATIVE(diffTevReg__13J3DTevBlock16Fv)
   PPC_NATIVE(diffTexCoordScale__13J3DTevBlock16Fv)
   Sunshine's: PPC_NATIVE(load__15J3DIndBlockFullFP11J3DTevBlock) PPC_NATIVE(GDSetGenMode2) */

static GXColor color_at(uint32_t a) { GXColor k = {ld8(a), ld8(a + 1), ld8(a + 2), ld8(a + 3)}; return k; }
static GXColorS10 color_s10_at(uint32_t a) {
    GXColorS10 k = {(int16_t)ld16(a), (int16_t)ld16(a + 2), (int16_t)ld16(a + 4), (int16_t)ld16(a + 6)};
    return k;
}
static float f32_at(uint32_t a) { return u2f(ld32(a)); }
/* j3dSys: from J3DSys's constructor, or by name when the constructor has none (MKDD) */
static uint32_t j3d_sys(void) {
    if (!j3dsys) j3dsys = ppc_var("j3dSys");
    return j3dsys;
}
static int post_tex_mtx(void) { return !j3d_tww() && j3d_sys() && (ld32(j3dsys + 0x34) & 0x40000000u); }

/* J3DColorChan: the XF channel register's fields (calcColorChanID) */
static void color_chan(GXChannelID id, uint16_t v) {
    static const uint8_t attn[4] = {GX_AF_NONE, GX_AF_SPEC, GX_AF_NONE, GX_AF_SPOT};
    GXSetChanCtrl(id, (v >> 1) & 1, (GXColorSrc)((v >> 6) & 1), (GXColorSrc)(v & 1),
                  ((v >> 2) & 0xF) | ((v >> 11) & 0xF) << 4, (GXDiffuseFn)((v >> 7) & 3), (GXAttnFn)attn[(v >> 9) & 3]);
}
/* mColorChan[0..3] are written in the order 0, 2, 1, 3 to COLOR0, COLOR1, ALPHA0, ALPHA1 */
static void color_chans(uint32_t a) {
    color_chan(GX_COLOR0, ld16(a));
    color_chan(GX_COLOR1, ld16(a + 4));
    color_chan(GX_ALPHA0, ld16(a + 2));
    color_chan(GX_ALPHA1, ld16(a + 6));
}
/* J3DLightObj::load: J3DLightInfo { pos, dir, color, cosAtten, distAtten } */
static void light_load(uint32_t l, uint32_t i) {
    GXLightObj o;
    memset(&o, 0, sizeof o);
    GXInitLightPos(&o, f32_at(l), f32_at(l + 4), f32_at(l + 8));
    GXInitLightDir(&o, -f32_at(l + 0xC), -f32_at(l + 0x10), -f32_at(l + 0x14)); /* J3D writes it as given */
    GXInitLightColor(&o, color_at(l + 0x18));
    GXInitLightAttn(&o, f32_at(l + 0x1C), f32_at(l + 0x20), f32_at(l + 0x24), f32_at(l + 0x28), f32_at(l + 0x2C),
                    f32_at(l + 0x30));
    GXLoadLightObjImm(&o, (GXLightID)(1u << i));
}

J3D_BLOCK(load__21J3DColorBlockLightOffFv) {
    (void)c;
    GXSetChanMatColor(GX_COLOR0A0, color_at(self + 4));
    GXSetChanMatColor(GX_COLOR1A1, color_at(self + 8));
    color_chans(self + 0xE);
}
J3D_BLOCK(load__22J3DColorBlockAmbientOnFv) {
    (void)c;
    GXSetChanMatColor(GX_COLOR0A0, color_at(self + 4));
    GXSetChanMatColor(GX_COLOR1A1, color_at(self + 8));
    GXSetChanAmbColor(GX_COLOR0A0, color_at(self + 0x20));
    GXSetChanAmbColor(GX_COLOR1A1, color_at(self + 0x24));
    color_chans(self + 0xE);
}
J3D_BLOCK(load__20J3DColorBlockLightOnFv) {
    (void)c;
    GXSetChanMatColor(GX_COLOR0A0, color_at(self + 4));
    GXSetChanMatColor(GX_COLOR1A1, color_at(self + 8));
    GXSetChanAmbColor(GX_COLOR0A0, color_at(self + 0xC));
    GXSetChanAmbColor(GX_COLOR1A1, color_at(self + 0x10));
    color_chans(self + 0x16);
    for (uint32_t i = 0; i < 8; i++) {
        uint32_t l = ld32(self + 0x20 + 4 * i);
        if (l) light_load(l, i);
    }
}

/* J3DTexGenBlockPatched { u32 mTexGenNum @4; J3DTexCoord mTexCoord[8] @8 (6 bytes); J3DTexMtx* mTexMtx[8] @0x38 } */
static void tex_mtx_load(uint32_t m, uint32_t i) {
    float mtx[3][4];
    for (int k = 0; k < 12; k++) mtx[k / 4][k % 4] = f32_at(m + 0x64 + 4 * k);
    if (post_tex_mtx()) GXLoadTexMtxImm(mtx, GX_PTTEXMTX0 + i * 3, GX_MTX3x4);
    else GXLoadTexMtxImm(mtx, GX_TEXMTX0 + i * 3, (GXTexMtxType)ld8(m)); /* mTexMtxInfo.mProjection */
}
static uint32_t tex_coord_size(void) { return j3d_tww() ? 4 : 6; }
static uint32_t tex_mtx_at(void) { return j3d_tww() ? 0x28 : 0x38; } /* J3DTexGenBlock*::mTexMtx[8] */
static void tex_gen_block(uint32_t self, uint32_t count) {
    for (uint32_t i = 0; i < count; i++) {
        uint32_t m = ld32(self + tex_mtx_at() + 4 * i);
        if (m && ld8(self + 8 + tex_coord_size() * i + 2) != GX_IDENTITY) tex_mtx_load(m, i);
    }
    uint32_t n = ld32(self + 4);
    for (uint32_t i = 0; i < n; i++) {
        uint32_t tc = self + 8 + tex_coord_size() * i;
        uint32_t post = post_tex_mtx() && ld8(tc + 2) != GX_IDENTITY ? GX_PTTEXMTX0 + i * 3 : GX_PTIDENTITY;
        GXSetTexCoordGenReg((GXTexCoordID)i, (GXTexGenType)ld8(tc), (GXTexGenSrc)ld8(tc + 1), GX_FALSE, post);
    }
}
J3D_BLOCK(load__15J3DTexGenBlock4Fv) { (void)c; tex_gen_block(self, 4); }
/* Sunshine: J3DTexGenBlockBasic { u32 mTexGenNum @4; J3DTexCoord mTexCoord[8] @8 (4 bytes); J3DTexMtx* mTexMtx[8]
   @0x28 }: every matrix it has goes to TEXMTXi (the shapes' current matrix names it), no post-transform */
static void tex_gen_block_sms(uint32_t self) {
    uint32_t n = ld32(self + 4);
    for (uint32_t i = 0; i < n; i++)
        GXSetTexCoordGenReg((GXTexCoordID)i, (GXTexGenType)ld8(self + 8 + 4 * i), (GXTexGenSrc)ld8(self + 9 + 4 * i),
                            GX_FALSE, GX_PTIDENTITY);
    for (uint32_t i = 0; i < 8; i++) {
        uint32_t m = ld32(self + 0x28 + 4 * i);
        float mtx[3][4];
        if (!m) continue;
        for (int k = 0; k < 12; k++) mtx[k / 4][k % 4] = f32_at(m + 0x64 + 4 * k);
        GXLoadTexMtxImm(mtx, GX_TEXMTX0 + i * 3, (GXTexMtxType)ld8(m));
    }
}
J3D_BLOCK(load__19J3DTexGenBlockBasicFv) {
    (void)c;
    if (j3d_sms()) tex_gen_block_sms(self);
    else tex_gen_block(self, 8);
}

/* the sizes of the textures loadTexNo put on each map: J3D sets the scale of the coordinates a stage reads a map
   with from them (patchTexNoAndTexCoordScale), and indirect texturing works in texels of that scale */
static uint16_t map_w[8], map_h[8];
static void coord_scale(uint32_t coord, uint32_t map) { 
    if (coord < 8 && map < 8 && map_w[map]) GXSetTexCoordScale((GXTexCoordID)coord, map_w[map], map_h[map]);
}
/* loadTexNo: texture texNo of the J3DTexture J3D draws with (j3dSys.mTexture) on map `map` */
static void tex_no_load(uint32_t map, uint16_t no) {
    uint32_t tex = j3d_sys() ? ld32(j3dsys + (j3d_sms() ? 0x54 : 0x58)) : 0;
    if (!tex || no >= ld16(tex)) return;
    uint32_t timg = ld32(tex + 4) + 0x20u * no; /* J3DTexture { u16 mNum; ResTIMG* mpRes } */
    if (map < 8) { map_w[map] = ld16(timg + 2); map_h[map] = ld16(timg + 4); } /* as J3D, even with no image yet */
    if (ld32(timg + 0x1C) == 0) return; /* a texture the stage or another model gives later (mDoExt_setup*Texture) */
    uint8_t fmt = ld8(timg) & 0x0F, wrap_s = ld8(timg + 6), wrap_t = ld8(timg + 7), mip = ld8(timg + 0x10);
    uint16_t w = ld16(timg + 2), h = ld16(timg + 4);
    uint32_t guest_image = timg + ld32(timg + 0x1C);
    void* image = ppc_host(guest_image);
    GXTexObj obj;
    memset(&obj, 0, sizeof obj);
    if (ld8(timg + 8)) { /* colour-indexed: its palette goes to the TLUT named after the map */
        GXTlutObj tlut;
        memset(&tlut, 0, sizeof tlut);
        GXInitTexObjCI(&obj, image, w, h, (GXCITexFmt)fmt, (GXTexWrapMode)wrap_s, (GXTexWrapMode)wrap_t, mip, map);
        GXInitTlutObj(&tlut, ppc_host(timg + ld32(timg + 0xC)), (GXTlutFmt)ld8(timg + 9), ld16(timg + 0xA));
        gx_canon_tlut(&tlut, timg + ld32(timg + 0xC), ld8(timg + 9), ld16(timg + 0xA));
        GXLoadTlut(&tlut, map);
    } else {
        GXInitTexObj(&obj, image, w, h, (GXTexFmt)fmt, (GXTexWrapMode)wrap_s, (GXTexWrapMode)wrap_t, mip);
    }
    gx_canon_tex(&obj, guest_image, w, h, fmt, mip); /* else a new GPU texture at every draw */
    GXInitTexObjLOD(&obj, (GXTexFilter)ld8(timg + 0x14), (GXTexFilter)ld8(timg + 0x15), (int8_t)ld8(timg + 0x16) * 0.125f,
                    (int8_t)ld8(timg + 0x17) * 0.125f, (int16_t)ld16(timg + 0x1A) * 0.01f, ld8(timg + 0x12),
                    ld8(timg + 0x11), (GXAnisotropy)ld8(timg + 0x13));
    GXLoadTexObj(&obj, (GXTexMapID)map);
}
/* J3DTevOrderInfo { coord, map, chan } */
static void tev_order(uint32_t s, uint32_t o) {
    GXSetTevOrder((GXTevStageID)s, (GXTexCoordID)ld8(o), (GXTexMapID)ld8(o + 1), (GXChannelID)ld8(o + 2));
    coord_scale(ld8(o), ld8(o + 1));
}
/* J3DTevStage: the colour and alpha combiner registers' fields (J3DTevStage::setTevStageInfo) */
static void tev_op(uint8_t v, GXTevOp* op, GXTevBias* bias, GXTevScale* scale, GXBool* clamp, GXTevRegID* dest) {
    uint32_t b = v & 3, sub = (v >> 2) & 1, sc = (v >> 4) & 3;
    *op = b == 3 ? (GXTevOp)(8 + sc * 2 + sub) : (GXTevOp)sub; /* bias 3: a comparison, named by scale and sub */
    *bias = b == 3 ? GX_TB_ZERO : (GXTevBias)b;
    *scale = b == 3 ? GX_CS_SCALE_1 : (GXTevScale)sc;
    *clamp = (v >> 3) & 1;
    *dest = (GXTevRegID)((v >> 6) & 3);
}
static void tev_stage(uint32_t i, uint32_t a) {
    uint8_t cop = ld8(a + 1), cab = ld8(a + 2), ccd = ld8(a + 3), aop = ld8(a + 5), aab = ld8(a + 6), sw = ld8(a + 7);
    GXTevOp op; GXTevBias bias; GXTevScale scale; GXBool clamp; GXTevRegID dest;
    GXSetTevColorIn((GXTevStageID)i, (GXTevColorArg)(cab >> 4), (GXTevColorArg)(cab & 15), (GXTevColorArg)(ccd >> 4),
                    (GXTevColorArg)(ccd & 15));
    tev_op(cop, &op, &bias, &scale, &clamp, &dest);
    GXSetTevColorOp((GXTevStageID)i, op, bias, scale, clamp, dest);
    GXSetTevAlphaIn((GXTevStageID)i, (GXTevAlphaArg)((aab >> 5) & 7), (GXTevAlphaArg)((aab >> 2) & 7),
                    (GXTevAlphaArg)(((aab & 3) << 1) | (sw >> 7)), (GXTevAlphaArg)((sw >> 4) & 7));
    tev_op(aop, &op, &bias, &scale, &clamp, &dest);
    GXSetTevAlphaOp((GXTevStageID)i, op, bias, scale, clamp, dest);
    GXSetTevSwapMode((GXTevStageID)i, (GXTevSwapSel)(sw & 3), (GXTevSwapSel)((sw >> 2) & 3));
}
/* J3DIndTevStage: the indirect stage register's fields */
static void ind_tev_stage(uint32_t i, uint32_t v) {
    GXSetTevIndirect((GXTevStageID)i, (GXIndTexStageID)(v & 3), (GXIndTexFormat)((v >> 2) & 3),
                     (GXIndTexBiasSel)((v >> 4) & 7), (GXIndTexMtxID)((v >> 9) & 15), (GXIndTexWrap)((v >> 13) & 7),
                     (GXIndTexWrap)((v >> 16) & 7), (v >> 20) & 1, (v >> 19) & 1, (GXIndTexAlphaSel)((v >> 7) & 3));
}
/* J3DGDSetTevKonstantSel_SwapModeTable: the konstant selections of stages s and s+1 */
static void ksel(uint32_t s, uint8_t c1, uint8_t a1, uint8_t c2, uint8_t a2) {
    GXSetTevKColorSel((GXTevStageID)s, (GXTevKColorSel)c1);
    GXSetTevKAlphaSel((GXTevStageID)s, (GXTevKAlphaSel)a1);
    GXSetTevKColorSel((GXTevStageID)(s + 1), (GXTevKColorSel)c2);
    GXSetTevKAlphaSel((GXTevStageID)(s + 1), (GXTevKAlphaSel)a2);
}
static void swap_table(uint32_t t, uint8_t idx) { /* J3DTevSwapModeTable: calcTevSwapTableID */
    GXSetTevSwapModeTable((GXTevSwapSel)t, (GXTevColorChan)(idx >> 6), (GXTevColorChan)((idx >> 4) & 3),
                          (GXTevColorChan)((idx >> 2) & 3), (GXTevColorChan)(idx & 3));
}
/* What J3DTevBlock2/4/16::load share: texture numbers, orders, colours, stages, konstant and swap tables */
typedef struct {
    uint32_t tex_no, ntex, order, nstage_at, stage, color, kcolor, kcsel, kasel, swap, ind, kmode, ind_bytes;
} TevLayout;
/* Sunshine's J3DIndTevStage: one byte per field, 12 bytes (stage, format, bias, matrix, wrap s/t, prev, lod, alpha) */
static void ind_tev_stage_sms(uint32_t i, uint32_t a) {
    GXSetTevIndirect((GXTevStageID)i, (GXIndTexStageID)ld8(a), (GXIndTexFormat)ld8(a + 1), (GXIndTexBiasSel)ld8(a + 2),
                     (GXIndTexMtxID)ld8(a + 3), (GXIndTexWrap)ld8(a + 4), (GXIndTexWrap)ld8(a + 5), ld8(a + 6),
                     ld8(a + 7), (GXIndTexAlphaSel)ld8(a + 8));
}
static void tev_block(uint32_t self, const TevLayout* L) {
    uint32_t n = ld8(self + L->nstage_at);
    for (uint32_t i = 0; i < L->ntex; i++) {
        uint16_t no = ld16(self + L->tex_no + 2 * i);
        if (no != 0xFFFF) tex_no_load(i, no);
    }
    if (L->kmode == 2) { /* J3DTevBlock2: stages 0 and 1 */
        tev_order(0, self + L->order);
        tev_order(1, self + L->order + 4);
    } else {
        for (uint32_t i = 0; i < n; i += 2) {
            tev_order(i, self + L->order + 4 * i);
            tev_order(i + 1, self + L->order + 4 * (i + 1));
        }
    }
    for (uint32_t i = 0; i < 3; i++) GXSetTevColorS10((GXTevRegID)(GX_TEVREG0 + i), color_s10_at(self + L->color + 8 * i));
    for (uint32_t i = 0; i < 4; i++) GXSetTevKColor((GXTevKColorID)i, color_at(self + L->kcolor + 4 * i));
    for (uint32_t i = 0; i < n; i++) {
        tev_stage(i, self + L->stage + 8 * i);
        if (L->ind_bytes) ind_tev_stage_sms(i, self + L->ind + 12 * i);
        else ind_tev_stage(i, ld32(self + L->ind + 4 * i));
    }
    uint32_t kc = self + L->kcsel, ka = self + L->kasel;
    for (uint32_t i = 0; i < 16; i += 4) {
        /* J3DTevBlock2 uses its first two selections everywhere, J3DTevBlock4 its four, J3DTevBlock16 its own */
        uint32_t lo = L->kmode == 16 ? i : 0, hi = L->kmode == 16 ? i + 2 : L->kmode == 4 ? 2 : 0;
        ksel(i, ld8(kc + lo), ld8(ka + lo), ld8(kc + lo + 1), ld8(ka + lo + 1));
        ksel(i + 2, ld8(kc + hi), ld8(ka + hi), ld8(kc + hi + 1), ld8(ka + hi + 1));
        swap_table(i / 4, ld8(self + L->swap + i / 4));
    }
}
/* Sunshine's blocks start 4 bytes earlier and keep the indirect stages as bytes (J3DTevBlocks.hpp) */
J3D_BLOCK(load__12J3DTevBlock1Fv) {
    (void)c;
    uint32_t b = j3d_sms() ? self - 4 : self;
    uint16_t no = ld16(b + 8);
    if (no != 0xFFFF) tex_no_load(0, no);
    tev_order(0, b + 0xA);
    GXSetTevOrder(GX_TEVSTAGE1, GX_TEXCOORD_NULL, GX_TEXMAP_NULL, GX_COLOR_NULL);
    tev_stage(0, b + 0xE);
    if (j3d_sms()) ind_tev_stage_sms(0, self + 0x12);
    else ind_tev_stage(0, ld32(self + 0x18));
}
J3D_BLOCK(load__12J3DTevBlock2Fv) {
    static const TevLayout L = {0x08, 2, 0x0C, 0x34, 0x35, 0x14, 0x45, 0x55, 0x57, 0x59, 0x60, 2, 0};
    static const TevLayout S = {0x04, 2, 0x08, 0x30, 0x31, 0x10, 0x41, 0x51, 0x53, 0x55, 0x59, 2, 1};
    (void)c;
    tev_block(self, j3d_sms() ? &S : &L);
}
J3D_BLOCK(load__12J3DTevBlock4Fv) {
    static const TevLayout L = {0x08, 4, 0x10, 0x20, 0x21, 0x42, 0x62, 0x72, 0x76, 0x7A, 0x80, 4, 0};
    /* Sunshine's J3DTevBlock4 reads its konstant selections like J3DTevBlock16, past its 4 (as the console does) */
    static const TevLayout S = {0x04, 4, 0x0C, 0x1C, 0x1D, 0x3E, 0x5E, 0x6E, 0x72, 0x76, 0x7A, 16, 1};
    (void)c;
    tev_block(self, j3d_sms() ? &S : &L);
}
J3D_BLOCK(load__13J3DTevBlock16Fv) {
    static const TevLayout L = {0x08, 8, 0x18, 0x58, 0x59, 0xDA, 0xFA, 0x10A, 0x11A, 0x12A, 0x130, 16, 0};
    static const TevLayout S = {0x04, 8, 0x14, 0x54, 0x55, 0xD6, 0xF6, 0x106, 0x116, 0x126, 0x12A, 16, 1};
    (void)c;
    tev_block(self, j3d_sms() ? &S : &L);
}

/* J3DIndBlockFull { u8 mIndTexStageNum @4; J3DIndTexOrder[4] @5; J3DIndTexMtx[3] @0x18 (0x1C each); scales[4] @0x6C } */
static void ind_block_full(uint32_t self);
J3D_BLOCK(load__15J3DIndBlockFullFv) { (void)c; ind_block_full(self); }
J3D_BLOCK(load__15J3DIndBlockFullFP11J3DTevBlock) { (void)c; ind_block_full(self); } /* Sunshine: same layout */
static void ind_block_full(uint32_t self) {
    uint32_t n = ld8(self + 4);
    for (uint32_t i = 0; i < n; i++) {
        uint32_t m = self + 0x18 + 0x1C * i;
        float off[2][3];
        for (int k = 0; k < 6; k++) off[k / 3][k % 3] = f32_at(m + 4 * k);
        GXSetIndTexMtx((GXIndTexMtxID)(GX_ITM_0 + i), off, (int8_t)ld8(m + 0x18));
    }
    for (uint32_t i = 0; i < n; i += 2) {
        GXSetIndTexCoordScale((GXIndTexStageID)i, (GXIndTexScale)ld8(self + 0x6C + 4 * i),
                              (GXIndTexScale)ld8(self + 0x6D + 4 * i));
        GXSetIndTexCoordScale((GXIndTexStageID)(i + 1), (GXIndTexScale)ld8(self + 0x70 + 4 * i),
                              (GXIndTexScale)ld8(self + 0x71 + 4 * i));
    }
    for (uint32_t k = 0; k < 4; k++) {
        GXSetIndTexOrder((GXIndTexStageID)k, (GXTexCoordID)(ld8(self + 5 + 4 * k) & 7),
                         (GXTexMapID)(ld8(self + 6 + 4 * k) & 7));
        coord_scale(ld8(self + 5 + 4 * k) & 7, ld8(self + 6 + 4 * k) & 7);
    }
}

/* PE: J3DAlphaComp { u16 id; ref0; ref1 }, J3DBlend { type, src, dst, op }, J3DZMode { u16 id } */
static void alpha_comp(uint32_t a) {
    uint16_t id = ld16(a);
    GXSetAlphaCompare((GXCompare)((id >> 5) & 7), ld8(a + 2), (GXAlphaOp)((id >> 3) & 3), (GXCompare)(id & 7), ld8(a + 3));
}
static void blend(uint32_t b, uint8_t dither) {
    GXSetBlendMode((GXBlendMode)ld8(b), (GXBlendFactor)ld8(b + 1), (GXBlendFactor)ld8(b + 2), (GXLogicOp)ld8(b + 3));
    GXSetDither(dither);
}
static void z_mode(uint32_t z) {
    uint16_t id = ld16(z);
    GXSetZMode((id >> 4) & 1, (GXCompare)((id >> 1) & 7), id & 1);
}
static void pe_const(GXCompare c0, uint8_t r0, GXCompare c1, uint8_t r1, GXBlendMode m, GXBlendFactor s, GXBlendFactor d,
                     GXBool zupdate, GXBool zloc) {
    GXSetAlphaCompare(c0, r0, GX_AOP_AND, c1, r1);
    GXSetBlendMode(m, s, d, GX_LO_COPY);
    GXSetZMode(GX_TRUE, GX_LEQUAL, zupdate);
    GXSetZCompLoc(zloc);
}
J3D_BLOCK(load__13J3DPEBlockOpaFv) {
    (void)c; (void)self;
    pe_const(GX_ALWAYS, 0, GX_ALWAYS, 0, GX_BM_NONE, GX_BL_ONE, GX_BL_ZERO, 1, 1);
}
J3D_BLOCK(load__17J3DPEBlockTexEdgeFv) {
    (void)c; (void)self;
    pe_const(GX_GEQUAL, 0x80, GX_LEQUAL, 0xFF, GX_BM_NONE, GX_BL_ONE, GX_BL_ZERO, 1, 0);
}
J3D_BLOCK(load__13J3DPEBlockXluFv) {
    (void)c; (void)self;
    pe_const(GX_ALWAYS, 0, GX_ALWAYS, 0, GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA, 0, 1);
}
J3D_BLOCK(load__16J3DPEBlockFogOffFv) {
    (void)c;
    alpha_comp(self + 4);
    blend(self + 8, ld8(self + 0xF));
    z_mode(self + 0xC);
    GXSetZCompLoc(ld8(self + 0xE));
}
/* J3DFogInfo { type, adjEnable, u16 center, startZ, endZ, nearZ, farZ, color, u16 adj[10] } */
static void fog(uint32_t f) {
    GXSetFog((GXFogType)ld8(f), f32_at(f + 4), f32_at(f + 8), f32_at(f + 0xC), f32_at(f + 0x10), color_at(f + 0x14));
    GXFogAdjTable t;
    for (int k = 0; k < 10; k++) t.r[k] = ld16(f + 0x18 + 2 * k);
    GXSetFogRangeAdj(ld8(f + 1), ld16(f + 2), &t);
}
/* Sunshine: J3DPEBlockFull { J3DFog* @4; alpha @8; blend @0xC; zmode @0x10; zloc @0x12; dither @0x13 (unused) },
   0xFFFF/0xFF leave a setting as it is */
static void pe_full_sms(uint32_t self) {
    if (ld32(self + 4)) fog(ld32(self + 4));
    if (ld16(self + 8) != 0xFFFF) alpha_comp(self + 8);
    GXSetBlendMode((GXBlendMode)ld8(self + 0xC), (GXBlendFactor)ld8(self + 0xD), (GXBlendFactor)ld8(self + 0xE),
                   (GXLogicOp)ld8(self + 0xF));
    if (ld16(self + 0x10) != 0xFFFF) z_mode(self + 0x10);
    if (ld8(self + 0x12) != 0xFF) GXSetZCompLoc(ld8(self + 0x12));
}
/* The Wind Waker: { J3DFog* @4; alpha @8; blend @0xC; zmode @0x10; zloc @0x14; dither @0x15 } */
static void pe_full_tww(uint32_t self) {
    if (ld32(self + 4)) fog(ld32(self + 4));
    alpha_comp(self + 8);
    blend(self + 0xC, ld8(self + 0x15));
    z_mode(self + 0x10);
    GXSetZCompLoc(ld8(self + 0x14));
}
J3D_BLOCK(load__14J3DPEBlockFullFv) {
    (void)c;
    if (j3d_sms()) { pe_full_sms(self); return; }
    if (j3d_tww()) { pe_full_tww(self); return; }
    fog(self + 4);
    alpha_comp(self + 0x30);
    blend(self + 0x34, ld8(self + 0x3B));
    z_mode(self + 0x38);
    GXSetZCompLoc(ld8(self + 0x3A));
}

/* J3DMaterial::makeDisplayList_private's own writes: the generation counts (the two XF counts it writes
   last repeat them and are dropped in endDL) */
extern void g_J3DGDSetGenMode__FUcUcUcUc11_GXCullMode_orig(PPCContext* c);
PPC_NATIVE(J3DGDSetGenMode__FUcUcUcUc11_GXCullMode) {
    if (j3d_gd_session != 1 || j3d_off() || j3d_skip("J3DGDSetGenMode__")) {
        if (j3d_gd_session != 2) g_J3DGDSetGenMode__FUcUcUcUc11_GXCullMode_orig(c);
        return;
    }
    gd_flush();
    GXSetNumTexGens((uint8_t)c->r[3]);
    GXSetNumChans((uint8_t)c->r[4]);
    GXSetNumTevStages((uint8_t)c->r[5]);
    GXSetNumIndStages((uint8_t)c->r[6]);
    GXSetCullMode((GXCullMode)c->r[7]);
}

/* Sunshine's J3DMaterial::makeDisplayList: the SDK's GDSetGenMode2 */
extern void g_GDSetGenMode2_orig(PPCContext* c);
PPC_NATIVE(GDSetGenMode2) {
    if (j3d_gd_session != 1 || j3d_off() || j3d_skip("GDSetGenMode2")) {
        if (j3d_gd_session != 2) g_GDSetGenMode2_orig(c);
        return;
    }
    gd_flush();
    GXSetNumTexGens((uint8_t)c->r[3]);
    GXSetNumChans((uint8_t)c->r[4]);
    GXSetNumTevStages((uint8_t)c->r[5]);
    GXSetNumIndStages((uint8_t)c->r[6]);
    GXSetCullMode((GXCullMode)c->r[7]);
}

/* ---- J3DMaterial::diff: what changes between the shapes of one material (J3DShapePacket lists) */
J3D_BLOCK(diffMatColor__21J3DColorBlockLightOffFv) {
    (void)c;
    GXSetChanMatColor(GX_COLOR0A0, color_at(self + 4));
    GXSetChanMatColor(GX_COLOR1A1, color_at(self + 8));
}
J3D_BLOCK(diffColorChan__21J3DColorBlockLightOffFv) { (void)c; color_chans(self + 0xE); }
J3D_BLOCK(diffMatColor__20J3DColorBlockLightOnFv) {
    (void)c;
    GXSetChanMatColor(GX_COLOR0A0, color_at(self + 4));
    GXSetChanMatColor(GX_COLOR1A1, color_at(self + 8));
}
J3D_BLOCK(diffAmbColor__20J3DColorBlockLightOnFv) {
    (void)c;
    GXSetChanAmbColor(GX_COLOR0A0, color_at(self + 0xC));
    GXSetChanAmbColor(GX_COLOR1A1, color_at(self + 0x10));
}
J3D_BLOCK(diffColorChan__20J3DColorBlockLightOnFv) { (void)c; color_chans(self + 0x16); }
J3D_BLOCK(diffLightObj__20J3DColorBlockLightOnFUl) {
    for (uint32_t i = 0; i < c->r[4]; i++) {
        uint32_t l = ld32(self + 0x20 + 4 * i);
        if (l) light_load(l, i);
    }
}
/* diff(flags): the blocks above by J3DDiffFlag (MatColor 1, ColorChan 2, AmbColor 4, light count bits 4-7);
   MKDD's J3D has diffColorChan inlined there, so without these its channels went out as raw GD bytes */
J3D_BLOCK(diff__21J3DColorBlockLightOffFUl) {
    uint32_t flags = c->r[4];
    if (flags & 1) diffMatColor__21J3DColorBlockLightOffFv_gx(c, self);
    if (flags & 2) diffColorChan__21J3DColorBlockLightOffFv_gx(c, self);
}
J3D_BLOCK(diff__20J3DColorBlockLightOnFUl) {
    uint32_t flags = c->r[4], lights = (flags & 0xF0) >> 4;
    if (flags & 4) diffAmbColor__20J3DColorBlockLightOnFv_gx(c, self);
    if (flags & 1) diffMatColor__20J3DColorBlockLightOnFv_gx(c, self);
    if (flags & 2) diffColorChan__20J3DColorBlockLightOnFv_gx(c, self);
    if (lights) {
        c->r[4] = lights;
        diffLightObj__20J3DColorBlockLightOnFUl_gx(c, self);
    }
}

J3D_BLOCK(diffTexMtx__21J3DTexGenBlockPatchedFv) {
    (void)c;
    for (uint32_t i = 0; i < 8; i++) {
        uint32_t m = ld32(self + tex_mtx_at() + 4 * i);
        if (m) tex_mtx_load(m, i);
    }
}
J3D_BLOCK(diffTexGen__21J3DTexGenBlockPatchedFv) { (void)c; tex_gen_block(self, 0); }

/* The J3DTevBlock kinds: where each keeps its texture numbers, stages and colours */
typedef struct { uint32_t tex_no, ntex, nstage_at, stage, ind, color, kcolor; } TevDiff;
static const TevDiff tev_patched = {0x08, 8, 0xD0, 0x38, 0x78, 0x98, 0xB8};
static const TevDiff tev_1 = {0x08, 1, 0, 0x0E, 0x18, 0, 0};
static const TevDiff tev_2 = {0x08, 2, 0x34, 0x35, 0x60, 0x14, 0x45};
static const TevDiff tev_4 = {0x08, 4, 0x20, 0x21, 0x80, 0x42, 0x62};
static const TevDiff tev_16 = {0x08, 8, 0x58, 0x59, 0x130, 0xDA, 0xFA};
static uint32_t tev_stage_num(uint32_t self, const TevDiff* d) { return d->nstage_at ? ld8(self + d->nstage_at) : 1; }
static void diff_tex_no(uint32_t self, const TevDiff* d) {
    for (uint32_t i = 0; i < d->ntex; i++) {
        uint16_t no = ld16(self + d->tex_no + 2 * i);
        if (no != 0xFFFF) tex_no_load(i, no);
    }
}
static void diff_tev_stage(uint32_t self, const TevDiff* d) {
    for (uint32_t i = 0, n = tev_stage_num(self, d); i < n; i++) tev_stage(i, self + d->stage + 8 * i);
}
static void diff_tev_ind(uint32_t self, const TevDiff* d) {
    for (uint32_t i = 0, n = tev_stage_num(self, d); i < n; i++) ind_tev_stage(i, ld32(self + d->ind + 4 * i));
}
static void diff_tev_reg(uint32_t self, const TevDiff* d) {
    if (!d->color) return; /* J3DTevBlock1 has none */
    for (uint32_t i = 0; i < 3; i++) GXSetTevColorS10((GXTevRegID)(GX_TEVREG0 + i), color_s10_at(self + d->color + 8 * i));
    for (uint32_t i = 0; i < 4; i++) GXSetTevKColor((GXTevKColorID)i, color_at(self + d->kcolor + 4 * i));
}
#define TEV_DIFFS(kind, table)                                                                    \
    J3D_BLOCK(diffTexNo__##kind##Fv) { (void)c; diff_tex_no(self, &table); }                      \
    J3D_BLOCK(diffTevStage__##kind##Fv) { (void)c; diff_tev_stage(self, &table); }                 \
    J3D_BLOCK(diffTevStageIndirect__##kind##Fv) { (void)c; diff_tev_ind(self, &table); }           \
    J3D_BLOCK(diffTevReg__##kind##Fv) { (void)c; diff_tev_reg(self, &table); }                     \
    J3D_BLOCK(diffTexCoordScale__##kind##Fv) { (void)c; (void)self; }
/* shortcut: a diff keeps the scales the last full load set (it has no stage orders here), until a material
   changes its textures' sizes between loads */
TEV_DIFFS(18J3DTevBlockPatched, tev_patched)
TEV_DIFFS(12J3DTevBlock1, tev_1)
TEV_DIFFS(12J3DTevBlock2, tev_2)
TEV_DIFFS(12J3DTevBlock4, tev_4)
TEV_DIFFS(13J3DTevBlock16, tev_16)

J3D_BLOCK(diff__15J3DIndBlockFullFUl) {
    if (!(c->r[4] & 0x8000000u)) return; /* J3DDiffFlag_TevStageIndirect */
    uint32_t m = self + 0x18;
    float off[2][3];
    for (int k = 0; k < 6; k++) off[k / 3][k % 3] = f32_at(m + 4 * k);
    GXSetIndTexMtx(GX_ITM_0, off, (int8_t)ld8(m + 0x18));
    GXSetIndTexCoordScale(GX_INDTEXSTAGE0, (GXIndTexScale)ld8(self + 0x6C), (GXIndTexScale)ld8(self + 0x6D));
    GXSetIndTexCoordScale(GX_INDTEXSTAGE1, (GXIndTexScale)ld8(self + 0x70), (GXIndTexScale)ld8(self + 0x71));
    for (uint32_t k = 0; k < 4; k++)
        GXSetIndTexOrder((GXIndTexStageID)k, (GXTexCoordID)(ld8(self + 5 + 4 * k) & 7),
                         (GXTexMapID)(ld8(self + 6 + 4 * k) & 7));
}
J3D_BLOCK(diffFog__14J3DPEBlockFullFv) {
    (void)c;
    if (!j3d_tww() && !j3d_sms()) fog(self + 4);
    else if (ld32(self + 4)) fog(ld32(self + 4));
}
J3D_BLOCK(diffBlend__14J3DPEBlockFullFv) {
    (void)c;
    if (j3d_sms()) {
        blend(self + 0xC, ld8(self + 0x13));
        z_mode(self + 0x10);
        return;
    }
    int t = j3d_tww();
    blend(self + (t ? 0xC : 0x34), ld8(self + (t ? 0x15 : 0x3B)));
    z_mode(self + (t ? 0x10 : 0x38));
}
J3D_BLOCK(diffBlend__16J3DPEBlockFogOffFv) {
    (void)c;
    blend(self + 8, ld8(self + 0xF));
    z_mode(self + 0xC);
}

/* J3DMaterial::diff's own: the counts (its J3DGDSetNumTexGens right after repeats the texgen count) */
extern void g_J3DGDSetGenMode_3Param__FUcUcUc_orig(PPCContext* c);
PPC_NATIVE(J3DGDSetGenMode_3Param__FUcUcUc) {
    if (j3d_gd_session != 1 || j3d_off() || j3d_skip("J3DGDSetGenMode_3")) {
        if (j3d_gd_session != 2) g_J3DGDSetGenMode_3Param__FUcUcUc_orig(c);
        return;
    }
    gd_flush();
    GXSetNumTexGens((uint8_t)c->r[3]);
    GXSetNumTevStages((uint8_t)c->r[4]);
    GXSetNumIndStages((uint8_t)c->r[5]);
    drop_num_tex_gens = 1;
}

/* DOLN_J3D_SKIP for natives that replace a function outright: the translated code runs instead */
#define J3D_SKIPPABLE(name)                                   do {                                                          if (j3d_skip(#name)) {                                        extern void g_##name##_orig(PPCContext* c);               g_##name##_orig(c);                                       return;                                               }                                                     } while (0)

/* ---- Drawing a J3D shape: matrices, matrix indices, vertex arrays and formats, as GX calls (they were the
   game's own writes to the GPU pipe, J3DFifo.h and J3DShape.cpp) */
static void mtx34_at(uint32_t a, float m[3][4]) { for (int k = 0; k < 12; k++) m[k / 4][k % 4] = f32_at(a + 4 * k); }
static void mtx33_at(uint32_t a, float m[3][3]) { for (int k = 0; k < 9; k++) m[k / 3][k % 3] = f32_at(a + 4 * k); }

PPC_NATIVE(J3DFifoLoadPosMtxImm__FPA4_fUl) {
    J3D_SKIPPABLE(J3DFifoLoadPosMtxImm__FPA4_fUl);
    float m[3][4];
    mtx34_at(c->r[3], m);
    GXLoadPosMtxImm(m, c->r[4]);
}
PPC_NATIVE(J3DFifoLoadNrmMtxImm__FPA4_fUl) {
    J3D_SKIPPABLE(J3DFifoLoadNrmMtxImm__FPA4_fUl);
    float m[3][4];
    mtx34_at(c->r[3], m);
    GXLoadNrmMtxImm(m, c->r[4]);
}
PPC_NATIVE(J3DFifoLoadNrmMtxImm3x3__FPA3_fUl) {
    J3D_SKIPPABLE(J3DFifoLoadNrmMtxImm3x3__FPA3_fUl);
    float m[3][3];
    mtx33_at(c->r[3], m);
    GXLoadNrmMtxImm3x3(m, c->r[4]);
}
/* a normal matrix into a texture matrix, without translation */
PPC_NATIVE(J3DFifoLoadNrmMtxToTexMtx__FPA4_fUl) {
    J3D_SKIPPABLE(J3DFifoLoadNrmMtxToTexMtx__FPA4_fUl);
    float m[3][4];
    mtx34_at(c->r[3], m);
    m[0][3] = m[1][3] = m[2][3] = 0.0f;
    GXLoadTexMtxImm(m, c->r[4], GX_MTX3x4);
}
PPC_NATIVE(J3DFifoLoadNrmMtxToTexMtx3x3__FPA3_fUl) {
    J3D_SKIPPABLE(J3DFifoLoadNrmMtxToTexMtx3x3__FPA3_fUl);
    float n[3][3], m[3][4];
    mtx33_at(c->r[3], n);
    for (int r = 0; r < 3; r++) { m[r][0] = n[r][0]; m[r][1] = n[r][1]; m[r][2] = n[r][2]; m[r][3] = 0.0f; }
    GXLoadTexMtxImm(m, c->r[4], GX_MTX3x4);
}
/* texture cache regions: the PC has no texture memory to divide */
PPC_NATIVE(J3DFifoLoadTexCached__F11_GXTexMapIDUl15_GXTexCacheSizeUl15_GXTexCacheSize) { (void)c; }
/* Sunshine's name for it: TMEM regions, which the renderer has no use for */
PPC_NATIVE(JRNLoadTexCached__F11_GXTexMapIDUl15_GXTexCacheSizeUl15_GXTexCacheSize) { (void)c; }

/* matrices the arrays set by J3DSys::setModelDrawMtx / setModelNrmMtx hold (r4 slot, r5 index) */
PPC_NATIVE(loadPosMtxIndx__6J3DSysCFiUs) {
    J3D_SKIPPABLE(loadPosMtxIndx__6J3DSysCFiUs); GXLoadPosMtxIndx((uint16_t)c->r[5], c->r[4] * 3); }
PPC_NATIVE(loadNrmMtxIndx__6J3DSysCFiUs) {
    J3D_SKIPPABLE(loadNrmMtxIndx__6J3DSysCFiUs); GXLoadNrmMtxIndx3x3((uint16_t)c->r[5], c->r[4] * 3); }
/* Luigi's Mansion has the same function over an older J3DSys, which loads the matrices from memory (GXLoadPosMtxImm) and
   never sets the arrays: is that the first thing the function's first call does? */
static int mtx_from_memory(uint32_t a) {
    uint32_t imm = ppc_func_addr("GXLoadPosMtxImm");
    int callee = 0;
    for (int n = 0; n < 32; n++, a += 4) {
        uint32_t w = ld32(a), to = a + ((w & 0x03FFFFFC) ^ 0x02000000) - 0x02000000;
        if (w == 0x4E800020) return 0;                /* blr */
        if ((w & 0xFC000003) != 0x48000001) continue; /* bl */
        if (to == imm) return 1;
        if (callee++) return 0;
        a = to - 4;
    }
    return 0;
}
PPC_NATIVE(loadMtxIndx_PNGP__11J3DShapeMtxCFiUs) {
    J3D_SKIPPABLE(loadMtxIndx_PNGP__11J3DShapeMtxCFiUs);
    static int from_memory = -1;
    if (from_memory < 0) from_memory = mtx_from_memory(ppc_func_addr("loadMtxIndx_PNGP__11J3DShapeMtxCFiUs"));
    if (from_memory) {
        extern void g_loadMtxIndx_PNGP__11J3DShapeMtxCFiUs_orig(PPCContext* c);
        g_loadMtxIndx_PNGP__11J3DShapeMtxCFiUs_orig(c);
        return;
    }
    GXLoadPosMtxIndx((uint16_t)c->r[5], c->r[4] * 3);
    GXLoadNrmMtxIndx3x3((uint16_t)c->r[5], c->r[4] * 3);
}

/* J3DCurrentMtx::load: J3DCurrentMtxInfo { mMtxIdxRegA, mMtxIdxRegB }, 6-bit matrix numbers (setCurrentTexMtx) */
static void current_mtx_load(uint32_t a) {
    uint32_t ra = ld32(a), rb = ld32(a + 4);
    uint8_t tex[8];
    for (int i = 0; i < 4; i++) {
        tex[i] = (ra >> (6 + 6 * i)) & 0x3F;
        tex[i + 4] = (rb >> (6 * i)) & 0x3F;
    }
    GXSetCurrentMtxIndices(ra & 0x3F, tex);
}

/* J3DShape { ...; u8* mVcdVatCmd @0x2C; GXVtxDescList* mVtxDesc @0x30; bool mHasNBT @0x34; ...;
   J3DCurrentMtx mCurrentMtx @0x40; bool mHasPNMTXIdx @0x48; J3DVertexData* mVertexData @0x4C } */
#define VCD_VAT_SIZE 0xC0 /* J3DShape::kVcdVatDLSize */
PPC_NATIVE(loadPreDrawSetting__8J3DShapeCFv) {
    uint32_t self = c->r[3], old = ppc_var("sOldVcdVatCmd__8J3DShape"), cmd = ld32(self + 0x2C);
    if (!old || j3d_skip("loadPreDrawSetting")) { extern void g_loadPreDrawSetting__8J3DShapeCFv_orig(PPCContext*); g_loadPreDrawSetting__8J3DShapeCFv_orig(c); return; }
    if (ld32(old) != cmd) {
        GXCallDisplayList(ppc_host(cmd), VCD_VAT_SIZE);
        st32(old, cmd);
    }
    current_mtx_load(self + 0x40);
}
/* drawFast / simpleDrawCache load the current matrices first when the shape before had matrix indices per
   vertex (sEnvelopeFlag): done here, the translated code then sees the flag cleared and does the rest */
#define ENVELOPE_WRAP(name)                                                                     \
    extern void g_##name##_orig(PPCContext* c);                                                 \
    PPC_NATIVE(name) {                                                                          \
        uint32_t self = c->r[3], env = ppc_var("sEnvelopeFlag__8J3DShape");                     \
        if (!j3d_skip(#name) && env && ld8(env) && !ld8(self + 0x48)) {                                             \
            uint32_t old = ppc_var("sOldVcdVatCmd__8J3DShape"), cmd = ld32(self + 0x2C);        \
            if (old && ld32(old) != cmd) { /* the vertex format first, as there */              \
                GXCallDisplayList(ppc_host(cmd), VCD_VAT_SIZE);                                 \
                st32(old, cmd);                                                                 \
            }                                                                                   \
            current_mtx_load(self + 0x40);                                                      \
            st8(env, 0);                                                                        \
        }                                                                                       \
        g_##name##_orig(c);                                                                     \
    }
/* PPC_NATIVE(drawFast__8J3DShapeCFv) PPC_NATIVE(simpleDrawCache__8J3DShapeCFv) */
ENVELOPE_WRAP(drawFast__8J3DShapeCFv)
ENVELOPE_WRAP(simpleDrawCache__8J3DShapeCFv)

/* J3DShape and J3DVertexData fields: TP / MKDD, TWW, or Sunshine's older J3D (libs/JSystem in the sms decomp) */
static const struct ShapeLayout {
    uint8_t vcd_vat, vtx_desc, has_nbt, vtx_data;           /* J3DShape */
    uint8_t fmt_list, pos, nrm, nbt, col, tex;              /* J3DVertexData */
} shape_tp = {0x2C, 0x30, 0x34, 0x4C, 0x14, 0x18, 0x1C, 0x20, 0x24, 0x2C},
  shape_tww = {0x2C, 0x30, 0x34, 0x4C, 0x10, 0x14, 0x18, 0x1C, 0x20, 0x28},
  shape_sms = {0x28, 0x2C, 0x30, 0x44, 0x0C, 0x10, 0x14, 0x18, 0x1C, 0x24};
static const struct ShapeLayout* shape_layout(void) {
    static const struct ShapeLayout* l;
    if (!l) l = j3d_sms() ? &shape_sms : j3d_tww() ? &shape_tww : &shape_tp;
    return l;
}

/* An array's guest address: the size is not known, the draws grow it (as gx_bridge's GXSetArray) */
static uint32_t array_size(uint32_t a) {
    uint32_t off = a & 0x01FFFFFF;
    return off < 0x01800000 ? 0x80000000u | (0x01800000 - off) : 0;
}
/* J3DShape::loadVtxArray: the arrays of the model being drawn (j3dSys.mVtxPos/Nrm/Col, deformed or not) */
PPC_NATIVE(loadVtxArray__8J3DShapeCFv) {
    J3D_SKIPPABLE(loadVtxArray__8J3DShapeCFv);
    uint32_t v = j3d_tww() ? 0x110 : 0x10C; /* j3dSys.mVtxPos, mVtxNrm, mVtxCol */
    uint32_t self = c->r[3], pos = (j3d_sys(), ld32(j3dsys + v)), nrm = ld32(j3dsys + v + 4), col = ld32(j3dsys + v + 8);
    GXSetArrayBase(GX_VA_POS, pos ? ppc_host(pos) : NULL, array_size(pos), false);
    if (!ld8(self + shape_layout()->has_nbt)) GXSetArrayBase(GX_VA_NRM, nrm ? ppc_host(nrm) : NULL, array_size(nrm), false);
    GXSetArrayBase(GX_VA_CLR0, col ? ppc_host(col) : NULL, array_size(col), false);
}
/* Sunshine's loadVtxArray (inlined in J3DShape::draw) sets each array through this one: a CP write */
PPC_NATIVE(J3DLoadArrayBasePtr__F7_GXAttrPv) {
    J3D_SKIPPABLE(J3DLoadArrayBasePtr__F7_GXAttrPv);
    /* a null base is physical address 0 on the console (the start of main memory), read without harm */
    uint32_t a = c->r[4] ? c->r[4] : 0x80000000u;
    GXSetArrayBase((GXAttr)c->r[3], ppc_host(a), array_size(a), false);
}

/* J3DShape::makeVcdVatCmd: the shape's vertex descriptor, arrays and format, kept as a list of GX calls
   (the translated code runs first for what it sets in the shape and vertex data; its bytes are replaced) */
extern void g_makeVcdVatCmd__8J3DShapeFv_orig(PPCContext* c);
PPC_NATIVE(makeVcdVatCmd__8J3DShapeFv) {
    uint32_t self = c->r[3];
    g_makeVcdVatCmd__8J3DShapeFv_orig(c);
    if (j3d_off() || j3d_gd_session || j3d_skip("makeVcdVatCmd")) return;
    const struct ShapeLayout* L = shape_layout();
    uint32_t cmd = ld32(self + L->vcd_vat), desc = ld32(self + L->vtx_desc), vd = ld32(self + L->vtx_data);
    uint32_t fmts = ld32(vd + L->fmt_list); /* J3DVertexData::mVtxAttrFmtList { attr, cnt, type, u8 frac } (16 bytes) */
    dolnative_gd_begin(ppc_host(cmd), VCD_VAT_SIZE);
    /* GDSetVtxDescv: the whole descriptor */
    GXClearVtxDesc();
    int nbt = 0;
    for (uint32_t d = desc; ld32(d) != GX_VA_NULL; d += 8) {
        GXSetVtxDesc((GXAttr)ld32(d), (GXAttrType)ld32(d + 4));
        if (ld32(d) == GX_VA_NBT && ld32(d + 4) != GX_NONE) nbt = 1;
    }
    /* makeVtxArrayCmd: each attribute's array and stride */
    uint32_t array[12] = {0};
    uint8_t stride[12] = {0};
    for (uint32_t f = fmts; ld32(f) != GX_VA_NULL; f += 16) {
        uint32_t attr = ld32(f), type = ld32(f + 8);
        if (attr < GX_VA_POS || attr > GX_VA_TEX7) continue;
        uint32_t i = attr - GX_VA_POS;
        if (attr == GX_VA_POS || attr == GX_VA_NRM) {
            stride[i] = type == GX_F32 ? 12 : 6;
            array[i] = ld32(vd + (attr == GX_VA_POS ? L->pos : L->nrm));
        } else if (attr == GX_VA_CLR0 || attr == GX_VA_CLR1) {
            stride[i] = 4;
            array[i] = ld32(vd + L->col + 4 * (attr - GX_VA_CLR0));
        } else {
            stride[i] = type == GX_F32 ? 8 : 4;
            array[i] = ld32(vd + L->tex + 4 * (attr - GX_VA_TEX0));
        }
    }
    if (nbt) {
        stride[GX_VA_NRM - GX_VA_POS] *= 3;
        array[GX_VA_NRM - GX_VA_POS] = ld32(vd + L->nbt);
    }
    for (uint32_t i = 0; i < 12; i++)
        GXSetArray((GXAttr)(GX_VA_POS + i), array[i] ? ppc_host(array[i]) : NULL, array[i] ? array_size(array[i]) : 0,
                   stride[i], false);
    /* J3DGDSetVtxAttrFmtv: format 0, normals as NBT when the shape has them */
    for (uint32_t f = fmts; ld32(f) != GX_VA_NULL; f += 16) {
        uint32_t attr = ld32(f), cnt = ld32(f + 4), type = ld32(f + 8);
        uint8_t frac = ld8(f + 12);
        if (attr == GX_VA_NRM || attr == GX_VA_NBT) {
            if (cnt == GX_NRM_NBT3) GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_NBT, GX_NRM_NBT3, (GXCompType)type, frac);
            else GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_NRM, ld8(self + L->has_nbt) ? GX_NRM_NBT : (GXCompCnt)cnt, (GXCompType)type, frac);
        } else {
            GXSetVtxAttrFmt(GX_VTXFMT0, (GXAttr)attr, (GXCompCnt)cnt, (GXCompType)type, frac);
        }
    }
    dolnative_gd_end();
}
