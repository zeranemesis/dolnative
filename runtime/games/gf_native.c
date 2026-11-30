/* Nintendo's GF library (dolphin/gf, Twilight Princess): GX state written straight to the GPU pipe without
   the SDK. Each is the GX call that sets the same state. */
#include "../gx_bridge.h"

static GXColor color_at(uint32_t a) { GXColor k = {ld8(a), ld8(a + 1), ld8(a + 2), ld8(a + 3)}; return k; }

PPC_NATIVE(GFSetGenMode2__FUcUcUcUc11_GXCullMode) {
    GXSetNumTexGens((u8)c->r[3]);
    GXSetNumChans((u8)c->r[4]);
    GXSetNumTevStages((u8)c->r[5]);
    GXSetNumIndStages((u8)c->r[6]);
    GXSetCullMode((GXCullMode)c->r[7]);
}
PPC_NATIVE(GFSetChanAmbColor__F12_GXChannelID8_GXColor) {
    GXSetChanAmbColor(c->r[3] & 1 ? GX_COLOR1A1 : GX_COLOR0A0, color_at(c->r[4]));
}
PPC_NATIVE(GFSetFog__F10_GXFogTypeffff8_GXColor) {
    GXSetFog((GXFogType)c->r[3], (f32)c->f[1].d, (f32)c->f[2].d, (f32)c->f[3].d, (f32)c->f[4].d, color_at(c->r[4]));
}
PPC_NATIVE(GFSetBlendModeEtc__F12_GXBlendMode14_GXBlendFactor14_GXBlendFactor10_GXLogicOpUcUcUc) {
    GXSetBlendMode((GXBlendMode)c->r[3], (GXBlendFactor)c->r[4], (GXBlendFactor)c->r[5], (GXLogicOp)c->r[6]);
    GXSetColorUpdate((u8)c->r[7]);
    GXSetAlphaUpdate((u8)c->r[8]);
    GXSetDither((u8)c->r[9]);
}
PPC_NATIVE(GFSetZMode__FUc10_GXCompareUc) { GXSetZMode((u8)c->r[3], (GXCompare)c->r[4], (u8)c->r[5]); }
PPC_NATIVE(GFSetTevColorS10__F11_GXTevRegID11_GXColorS10) {
    uint32_t a = c->r[4];
    GXColorS10 k = {(s16)ld16(a), (s16)ld16(a + 2), (s16)ld16(a + 4), (s16)ld16(a + 6)};
    GXSetTevColorS10((GXTevRegID)c->r[3], k);
}
