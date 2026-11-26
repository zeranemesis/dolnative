/* Hand-written GX bridges: everything that passes guest memory to GX.
   Vertex arrays, display lists and texture data are in the console's own big-endian format, which is
   what Aurora reads, so they are passed as host pointers into guest memory. Matrices and tables read by
   the CPU are converted. */
#include <stdlib.h>
#include "gx_bridge.h"

int gx_frame_copied;

static void get_f32s(float* out, uint32_t a, int n) { for (int i = 0; i < n; i++) out[i] = u2f(ld32(a + 4 * i)); }
static void put_f32s(uint32_t a, const float* v, int n) { for (int i = 0; i < n; i++) st32(a + 4 * i, f2u(v[i])); }

/* ---- objects bigger on PC than on the console: a host twin, found through a tag in the guest object */
#define TAG_TEX 0x444E5458u  /* "DNTX" */
#define TAG_TLUT 0x444E544Cu /* "DNTL" */

typedef struct { uint32_t guest; void* host; } Twin;
typedef struct { Twin* v; uint32_t n, cap; size_t size; uint32_t tag; } TwinPool;
static TwinPool tex_pool = {0, 0, 0, sizeof(GXTexObj), TAG_TEX};
static TwinPool tlut_pool = {0, 0, 0, sizeof(GXTlutObj), TAG_TLUT};

/* Init: one twin per guest address (reused when the game re-inits the same object). */
static void* twin_init(TwinPool* p, uint32_t guest) {
    uint32_t i = ld32(guest) == p->tag ? ld32(guest + 4) : UINT32_MAX;
    if (i >= p->n || p->v[i].guest != guest) {
        i = UINT32_MAX;
        for (uint32_t k = 0; k < p->n; k++) if (p->v[k].guest == guest) { i = k; break; }
    }
    if (i == UINT32_MAX) {
        if (p->n == p->cap) {
            p->cap = p->cap ? p->cap * 2 : 1024;
            p->v = realloc(p->v, p->cap * sizeof *p->v);
        }
        i = p->n++;
        p->v[i].guest = guest;
        p->v[i].host = calloc(1, p->size);
    }
    st32(guest, p->tag);
    st32(guest + 4, i);
    return p->v[i].host;
}
/* Use: the tag travels with copies of the object, so a struct copy still finds its twin. */
static void* twin_get(TwinPool* p, uint32_t guest) {
    uint32_t i = ld32(guest + 4);
    if (ld32(guest) != p->tag || i >= p->n) ppc_fatal(ppc_current, guest, "GX object used before init");
    return p->v[i].host;
}

static void* host_or_null(uint32_t a) { return a ? ppc_host(a) : NULL; }

/* GXInitTexObj(obj, image, w, h, fmt, wrap_s, wrap_t, mipmap) */
PPC_NATIVE(GXInitTexObj) {
    GXInitTexObj(twin_init(&tex_pool, c->r[3]), host_or_null(c->r[4]), (u16)c->r[5], (u16)c->r[6],
                 (GXTexFmt)c->r[7], (GXTexWrapMode)c->r[8], (GXTexWrapMode)c->r[9], (GXBool)c->r[10]);
}
/* GXInitTexObjCI(obj, image, w, h, fmt, wrap_s, wrap_t, mipmap, tlut_name): the 9th argument is on the stack */
PPC_NATIVE(GXInitTexObjCI) {
    GXInitTexObjCI(twin_init(&tex_pool, c->r[3]), host_or_null(c->r[4]), (u16)c->r[5], (u16)c->r[6],
                   (GXCITexFmt)c->r[7], (GXTexWrapMode)c->r[8], (GXTexWrapMode)c->r[9], (GXBool)c->r[10],
                   ld32(c->r[1] + 8));
}
/* GXInitTexObjLOD(obj, min, mag, min_lod, max_lod, lod_bias, bias_clamp, edge_lod, aniso) */
PPC_NATIVE(GXInitTexObjLOD) {
    GXInitTexObjLOD(twin_get(&tex_pool, c->r[3]), (GXTexFilter)c->r[4], (GXTexFilter)c->r[5], (f32)c->f[1].d,
                    (f32)c->f[2].d, (f32)c->f[3].d, (GXBool)c->r[6], (GXBool)c->r[7], (GXAnisotropy)c->r[8]);
}
PPC_NATIVE(GXInitTexObjWrapMode) {
    GXInitTexObjWrapMode(twin_get(&tex_pool, c->r[3]), (GXTexWrapMode)c->r[4], (GXTexWrapMode)c->r[5]);
}
PPC_NATIVE(GXInitTexObjTlut) { GXInitTexObjTlut(twin_get(&tex_pool, c->r[3]), c->r[4]); }
PPC_NATIVE(GXInitTexObjData) { GXInitTexObjData(twin_get(&tex_pool, c->r[3]), host_or_null(c->r[4])); }

PPC_NATIVE(GXGetTexObjFmt) { c->r[3] = GXGetTexObjFmt(twin_get(&tex_pool, c->r[3])); }
PPC_NATIVE(GXLoadTexObj) { GXLoadTexObj(twin_get(&tex_pool, c->r[3]), (GXTexMapID)c->r[4]); }
/* GXLoadTexObjPreLoaded(obj, region, id): regions are a TMEM detail Aurora does not have */
PPC_NATIVE(GXLoadTexObjPreLoaded) { GXLoadTexObj(twin_get(&tex_pool, c->r[3]), (GXTexMapID)c->r[5]); }

/* GXInitTlutObj(obj, lut, fmt, n_entries) */
PPC_NATIVE(GXInitTlutObj) {
    GXInitTlutObj(twin_init(&tlut_pool, c->r[3]), host_or_null(c->r[4]), (GXTlutFmt)c->r[5], (u16)c->r[6]);
}
PPC_NATIVE(GXLoadTlut) { GXLoadTlut(twin_get(&tlut_pool, c->r[3]), c->r[4]); }

/* Texture-cache and TLUT regions: TMEM management, which Aurora does not need. */
static uint32_t tex_region_cb, tlut_region_cb;
PPC_NATIVE(GXInitTexCacheRegion) { (void)c; }
PPC_NATIVE(GXInitTlutRegion) { (void)c; }
PPC_NATIVE(GXSetTexRegionCallback) { uint32_t o = tex_region_cb; tex_region_cb = c->r[3]; c->r[3] = o; }
PPC_NATIVE(GXSetTlutRegionCallback) { uint32_t o = tlut_region_cb; tlut_region_cb = c->r[3]; c->r[3] = o; }

/* ---- lights: Aurora's light object fits in the console's, so it lives in guest memory (opaque to the game) */
static GXLightObj* light(uint32_t a) { return (GXLightObj*)ppc_host(a); }
PPC_NATIVE(GXInitLightAttn) {
    GXInitLightAttn(light(c->r[3]), (f32)c->f[1].d, (f32)c->f[2].d, (f32)c->f[3].d, (f32)c->f[4].d,
                    (f32)c->f[5].d, (f32)c->f[6].d);
}
PPC_NATIVE(GXInitLightAttnA) { GXInitLightAttnA(light(c->r[3]), (f32)c->f[1].d, (f32)c->f[2].d, (f32)c->f[3].d); }
PPC_NATIVE(GXInitLightAttnK) { GXInitLightAttnK(light(c->r[3]), (f32)c->f[1].d, (f32)c->f[2].d, (f32)c->f[3].d); }
PPC_NATIVE(GXInitLightSpot) { GXInitLightSpot(light(c->r[3]), (f32)c->f[1].d, (GXSpotFn)c->r[4]); }
PPC_NATIVE(GXInitLightDistAttn) {
    GXInitLightDistAttn(light(c->r[3]), (f32)c->f[1].d, (f32)c->f[2].d, (GXDistAttnFn)c->r[4]);
}
PPC_NATIVE(GXInitLightPos) { GXInitLightPos(light(c->r[3]), (f32)c->f[1].d, (f32)c->f[2].d, (f32)c->f[3].d); }
PPC_NATIVE(GXInitLightDir) { GXInitLightDir(light(c->r[3]), (f32)c->f[1].d, (f32)c->f[2].d, (f32)c->f[3].d); }
PPC_NATIVE(GXInitSpecularDir) { GXInitSpecularDir(light(c->r[3]), (f32)c->f[1].d, (f32)c->f[2].d, (f32)c->f[3].d); }
PPC_NATIVE(GXInitLightColor) {
    GXColor col;
    memcpy(&col, ppc_host(c->r[4]), 4);
    GXInitLightColor(light(c->r[3]), col);
}
PPC_NATIVE(GXLoadLightObjImm) { GXLoadLightObjImm(light(c->r[3]), (GXLightID)c->r[4]); }

/* ---- matrices */
PPC_NATIVE(GXLoadPosMtxImm) { float m[12]; get_f32s(m, c->r[3], 12); GXLoadPosMtxImm((const f32(*)[4])m, c->r[4]); }
PPC_NATIVE(GXLoadNrmMtxImm) { float m[12]; get_f32s(m, c->r[3], 12); GXLoadNrmMtxImm((const f32(*)[4])m, c->r[4]); }
PPC_NATIVE(GXLoadTexMtxImm) {
    float m[12];
    get_f32s(m, c->r[3], c->r[5] == GX_MTX2x4 ? 8 : 12);
    GXLoadTexMtxImm((const f32(*)[4])m, c->r[4], (GXTexMtxType)c->r[5]);
}
PPC_NATIVE(GXSetProjection) { float m[16]; get_f32s(m, c->r[3], 16); GXSetProjection((const f32(*)[4])m, (GXProjectionType)c->r[4]); }
PPC_NATIVE(GXSetIndTexMtx) {
    float m[6];
    get_f32s(m, c->r[4], 6);
    GXSetIndTexMtx((GXIndTexMtxID)c->r[3], (const f32(*)[3])m, (s8)c->r[5]);
}
PPC_NATIVE(GXGetProjectionv) { float p[7]; GXGetProjectionv(p); put_f32s(c->r[3], p, 7); }
PPC_NATIVE(GXGetViewportv) { float v[6]; GXGetViewportv(v); put_f32s(c->r[3], v, 6); }

/* ---- geometry from guest memory, in the console's format */
/* GXSetArray(attr, base, stride): Aurora uploads [base, base+size) when an indexed draw uses it, and the
   game never says how big the array is.
   shortcut: size = what a 16-bit index can reach (65536 * stride), clipped to the end of RAM; exact but
   uploads more than needed. Measure the cost in game, then size from the draws if it matters. */
PPC_NATIVE(GXSetArray) {
    uint32_t base = c->r[4], stride = c->r[5] & 0xFF;
    uint32_t phys = base & 0x01FFFFFF, room = phys < 0x01800000 ? 0x01800000 - phys : 0;
    uint32_t size = stride * 65536u < room ? stride * 65536u : room;
    GXSetArray((GXAttr)c->r[3], host_or_null(base), size, (u8)stride, false);
}
PPC_NATIVE(GXCallDisplayList) { GXCallDisplayList(ppc_host(c->r[3]), c->r[4]); }
PPC_NATIVE(GXBeginDisplayList) { GXBeginDisplayList(ppc_host(c->r[3]), c->r[4]); }

/* ---- frame buffer copies */
PPC_NATIVE(GXCopyDisp) { GXCopyDisp(ppc_host(c->r[3]), (GXBool)c->r[4]); gx_frame_copied = 1; }
PPC_NATIVE(GXCopyTex) { GXCopyTex(ppc_host(c->r[3]), (GXBool)c->r[4]); }
/* GXSetCopyFilter(aa, sample_pattern[12][2], vf, vfilter[7]) */
PPC_NATIVE(GXSetCopyFilter) {
    u8 sp[12][2], vf[7];
    if (c->r[4]) memcpy(sp, ppc_host(c->r[4]), sizeof sp); else memset(sp, 6, sizeof sp);
    if (c->r[6]) memcpy(vf, ppc_host(c->r[6]), sizeof vf); else memset(vf, 0, sizeof vf);
    GXSetCopyFilter((GXBool)c->r[3], sp, (GXBool)c->r[5], vf);
}
/* GXSetFogRangeAdj(enable, center, table): table is u16 r[10] */
PPC_NATIVE(GXSetFogRangeAdj) {
    GXFogAdjTable t;
    if (c->r[5]) for (int i = 0; i < 10; i++) t.r[i] = ld16(c->r[5] + 2 * i);
    GXSetFogRangeAdj((GXBool)c->r[3], (u16)c->r[4], c->r[5] ? &t : NULL);
}

/* ---- FIFO objects: Aurora owns its command buffer; the game gets a placeholder it never looks into */
static uint32_t fifo_obj;
PPC_NATIVE(GXInit) {
    if (!fifo_obj) fifo_obj = native_alloc(0x80);
    GXInit(NULL, 0);
    c->r[3] = fifo_obj;
}
PPC_NATIVE(GXGetCPUFifo) { c->r[3] = fifo_obj; }
PPC_NATIVE(GXGetGPFifo) { c->r[3] = fifo_obj; }
PPC_NATIVE(GXSetCPUFifo) { (void)c; }
PPC_NATIVE(GXSetGPFifo) { (void)c; }
PPC_NATIVE(GXSaveCPUFifo) { (void)c; }
PPC_NATIVE(GXInitFifoBase) { (void)c; }
PPC_NATIVE(GXInitFifoLimits) { (void)c; }
PPC_NATIVE(GXInitFifoPtrs) { (void)c; }
PPC_NATIVE(GXResetWriteGatherPipe) { (void)c; }

/* ---- draw sync: the console raises an interrupt when the token passes the GPU; here, at the next wait */
static uint32_t draw_sync_cb;
PPC_NATIVE(GXSetDrawSyncCallback) { uint32_t o = draw_sync_cb; draw_sync_cb = c->r[3]; c->r[3] = o; }
PPC_NATIVE(GXSetDrawSync) { ppc_defer(draw_sync_cb, c->r[3] & 0xFFFF, 0); }
PPC_NATIVE(GXWaitDrawDone) { (void)c; GXDrawDone(); }

/* ---- performance counters and copy-mode details with no meaning on the host */
PPC_NATIVE(GXSetDispCopyFrame2Field) { (void)c; }
PPC_NATIVE(GXClearBoundingBox) { (void)c; }
PPC_NATIVE(GXSetGPMetric) { (void)c; }
PPC_NATIVE(GXClearGPMetric) { (void)c; }
PPC_NATIVE(GXSetVCacheMetric) { (void)c; }
PPC_NATIVE(GXClearVCacheMetric) { (void)c; }
PPC_NATIVE(GXClearMemMetric) { (void)c; }
PPC_NATIVE(GXClearPixMetric) { (void)c; }
PPC_NATIVE(GXReadGP0Metric) { c->r[3] = 0; }
PPC_NATIVE(GXReadGP1Metric) { c->r[3] = 0; }
PPC_NATIVE(GXReadGPMetric) { st32(c->r[3], 0); st32(c->r[4], 0); }
PPC_NATIVE(GXReadVCacheMetric) { st32(c->r[3], 0); st32(c->r[4], 0); st32(c->r[5], 0); }
PPC_NATIVE(GXReadMemMetric) {
    for (int i = 3; i <= 10; i++) st32(c->r[i], 0);
    st32(ld32(c->r[1] + 8), 0);
    st32(ld32(c->r[1] + 12), 0);
}
PPC_NATIVE(GXReadPixMetric) { for (int i = 3; i <= 8; i++) st32(c->r[i], 0); }

/* ---- the write-gather pipe: only 0xCC008000 is a GX entry point; any other register is a bug here */
void ppc_gx_pipe(uint32_t a, uint64_t v, int size) {
    if ((a & 0xFFFFF000u) != 0xCC008000u) ppc_hardware_access(a);
    switch (size) {
    case 1: GXCmd1u8((u8)v); break;
    case 2: GXCmd1u16((u16)v); break;
    case 4: GXCmd1u32((u32)v); break;
    default: GXCmd1u64(v); break;
    }
}
