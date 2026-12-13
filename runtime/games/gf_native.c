/* Nintendo's GF library (dolphin/gf, Wind Waker & Twilight Princess): GX state written straight to the GPU pipe
   without the SDK. Each is the GX call that sets the same state. */
#include "../gx_bridge.h"

extern void g_GXSetArray(PPCContext* c);
extern void g_GXLoadPosMtxImm(PPCContext* c);
extern void g_GXLoadNrmMtxImm(PPCContext* c);
void GXSetCurrentMtxIndices(u32 pn, const u8 tex[8]);

static GXColor color_at(uint32_t a) { GXColor k = {ld8(a), ld8(a + 1), ld8(a + 2), ld8(a + 3)}; return k; }

PPC_NATIVE(GFSetGenMode2__FUcUcUcUc11_GXCullMode) {
    GXSetNumTexGens((u8)c->r[3]);
    GXSetNumChans((u8)c->r[4]);
    GXSetNumTevStages((u8)c->r[5]);
    GXSetNumIndStages((u8)c->r[6]);
    GXSetCullMode((GXCullMode)c->r[7]);
}
PPC_NATIVE(GFSetVtxDescv__FP14_GXVtxDescList) {
    GXClearVtxDesc();
    for (uint32_t p = c->r[3]; ld32(p) != GX_VA_NULL; p += 8)
        GXSetVtxDesc((GXAttr)ld32(p), (GXAttrType)ld32(p + 4));
}
PPC_NATIVE(GFSetVtxAttrFmtv__F9_GXVtxFmtP17_GXVtxAttrFmtList) {
    GXVtxFmt fmt = (GXVtxFmt)c->r[3];
    GXSetVtxAttrFmt(fmt, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
    GXSetVtxAttrFmt(fmt, GX_VA_NRM, GX_NRM_XYZ, GX_F32, 0);
    GXSetVtxAttrFmt(fmt, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);
    GXSetVtxAttrFmt(fmt, GX_VA_CLR1, GX_CLR_RGBA, GX_RGBA8, 0);
    for (int t = GX_VA_TEX0; t <= GX_VA_TEX7; t++)
        GXSetVtxAttrFmt(fmt, (GXAttr)t, GX_TEX_ST, GX_F32, 0);
    for (uint32_t p = c->r[4]; ld32(p) != GX_VA_NULL; p += 16)
        GXSetVtxAttrFmt(fmt, (GXAttr)ld32(p), (GXCompCnt)ld32(p + 4), (GXCompType)ld32(p + 8), ld8(p + 12));
}
PPC_NATIVE(GFSetArray__F7_GXAttrPvUc) { g_GXSetArray(c); }
PPC_NATIVE(GFSetCullMode__F11_GXCullMode) { GXSetCullMode((GXCullMode)c->r[3]); }
PPC_NATIVE(GFSetChanAmbColor__F12_GXChannelID8_GXColor) {
    GXSetChanAmbColor(c->r[3] & 1 ? GX_COLOR1A1 : GX_COLOR0A0, color_at(c->r[4]));
}
PPC_NATIVE(GFSetChanMatColor__F12_GXChannelID8_GXColor) {
    GXSetChanMatColor(c->r[3] & 1 ? GX_COLOR1A1 : GX_COLOR0A0, color_at(c->r[4]));
}
PPC_NATIVE(GFSetFog__F10_GXFogTypeffff8_GXColor) {
    GXSetFog((GXFogType)c->r[3], (f32)c->f[1].d, (f32)c->f[2].d, (f32)c->f[3].d, (f32)c->f[4].d, color_at(c->r[4]));
}
/* the pixel engine's blend register written whole, as GF does: the SDK's own copy of it untouched, so the next
   GXSetBlendMode or GXSetColorUpdate puts back what the SDK last set (TWW draws Link's eyes and brows through his hair
   between two of these, color off then alpha off) */
PPC_NATIVE(GFSetBlendModeEtc__F12_GXBlendMode14_GXBlendFactor14_GXBlendFactor10_GXLogicOpUcUcUc) {
    const uint32_t type = c->r[3];
    const uint32_t cmode0 = (type == GX_BM_BLEND || type == GX_BM_SUBTRACT) | (type == GX_BM_LOGIC) << 1 |
                            (c->r[9] & 0xFF ? 1u : 0u) << 2 | (c->r[7] & 0xFF ? 1u : 0u) << 3 |
                            (c->r[8] & 0xFF ? 1u : 0u) << 4 | (c->r[5] & 7) << 5 | (c->r[4] & 7) << 8 |
                            (type == GX_BM_SUBTRACT) << 11 | (c->r[6] & 15) << 12;
    GXCmd1u8(GX_LOAD_BP_REG);
    GXCmd1u32(0x41000000u | cmode0);
}
PPC_NATIVE(GFSetZMode__FUc10_GXCompareUc) { GXSetZMode((u8)c->r[3], (GXCompare)c->r[4], (u8)c->r[5]); }
PPC_NATIVE(GFSetTevColor__F11_GXTevRegID8_GXColor) {
    GXSetTevColor((GXTevRegID)c->r[3], color_at(c->r[4]));
}
PPC_NATIVE(GFSetTevColorS10__F11_GXTevRegID11_GXColorS10) {
    uint32_t a = c->r[4];
    GXColorS10 k = {(s16)ld16(a), (s16)ld16(a + 2), (s16)ld16(a + 4), (s16)ld16(a + 6)};
    GXSetTevColorS10((GXTevRegID)c->r[3], k);
}
PPC_NATIVE(GFSetAlphaCompare__F10_GXCompareUc10_GXAlphaOp10_GXCompareUc) {
    GXSetAlphaCompare((GXCompare)c->r[3], (u8)c->r[4], (GXAlphaOp)c->r[5], (GXCompare)c->r[6], (u8)c->r[7]);
}
PPC_NATIVE(GFLoadPosMtxImm__FPA4_fUl) { g_GXLoadPosMtxImm(c); }
PPC_NATIVE(GFLoadNrmMtxImm__FPA4_fUl) { g_GXLoadNrmMtxImm(c); }
PPC_NATIVE(GFSetCurrentMtx__FUlUlUlUlUlUlUlUlUl) {
    u8 tex[8] = {
        (u8)c->r[4], (u8)c->r[5], (u8)c->r[6], (u8)c->r[7],
        (u8)c->r[8], (u8)c->r[9], (u8)c->r[10], (u8)ld32(c->r[1] + 8),
    };
    GXSetCurrentMtxIndices(c->r[3], tex);
}
