/* Widescreen: Aurora widens the 3D when it draws, but the games leave out what their own 4:3 frustum does not see, so
   things were missing at the sides. Their culling sees as wide as the picture; in 4:3 nothing changes. */
#include <string.h>
#include "../runtime.h"

extern float vi_wide_k(void); /* natives_vi.c: the 4:3 picture's share of the widened one's width, 1 in 4:3 */

/* Hudson (Mario Party 4-7): ObjCullCheck(hsf, object, matrix) compares |x| of the object's centre with the frustum's half
   width: x scaled by k, in a copy of the matrix on the guest stack, is that frustum 1/k wider */
extern void g_ObjCullCheck_orig(PPCContext* c);
PPC_NATIVE(ObjCullCheck) {
    float k = vi_wide_k();
    if (k >= 1.f) { g_ObjCullCheck_orig(c); return; }
    uint32_t sp = c->r[1], from = c->r[5], to = sp - 0x40 + 8;
    st32(sp - 0x40, sp);
    c->r[1] = sp - 0x40;
    for (int i = 0; i < 12; i++) {
        uint32_t u = ld32(from + 4 * i);
        if (i < 4) {
            float f;
            memcpy(&f, &u, 4);
            f *= k;
            memcpy(&u, &f, 4);
        }
        st32(to + 4 * i, u);
    }
    c->r[5] = to;
    g_ObjCullCheck_orig(c);
    c->r[1] = sp;
}

/* J3DUClipper (Wind Waker, Twilight Princess): mDoLib_clipper::setup(fovy, aspect, near, far) */
extern void g_setup__14mDoLib_clipperFffff_orig(PPCContext* c);
PPC_NATIVE(setup__14mDoLib_clipperFffff) {
    c->ps1[2] = c->f[2].d /= vi_wide_k();
    g_setup__14mDoLib_clipperFffff_orig(c);
}

/* Super Mario Sunshine: SetViewFrustumClipCheckPerspective(fovy, aspect, near, far) */
extern void g_SetViewFrustumClipCheckPerspective__Fffff_orig(PPCContext* c);
PPC_NATIVE(SetViewFrustumClipCheckPerspective__Fffff) {
    c->ps1[2] = c->f[2].d /= vi_wide_k();
    g_SetViewFrustumClipCheckPerspective__Fffff_orig(c);
}

/* Wario World (PAL): the camera's update sets its projection (+84), then the frustum's planes, from the same aspect (+68) */
extern void g_fn_80042660_orig(PPCContext* c);
PPC_NATIVE_LATE(fn_80042660) {
    float k = vi_wide_k();
    uint32_t cam = c->r[3], u = ld32(cam + 68);
    if (k >= 1.f || memcmp(ppc_host(0x80000000), "GWWP01", 6)) { g_fn_80042660_orig(c); return; }
    float a = u2f(u) / k;
    st32(cam + 68, f2u(a));
    g_fn_80042660_orig(c);
    st32(cam + 68, u);
    float xx = u2f(ld32(cam + 84)) / k; /* the planes only: Aurora widens the projection itself */
    st32(cam + 84, f2u(xx));
}

/* Metroid Prime 1 and 2 (PAL): CFrustumPlanes(transform, fovy in radians, aspect, near, far), its side planes turned by
   fovy / 2 * aspect: short of the quarter turn, past which they would face the other way */
static void wide_planes(PPCContext* c, const char* id) {
    float k = vi_wide_k();
    if (k >= 1.f || memcmp(ppc_host(0x80000000), id, 6)) return;
    double half = c->f[1].d * 0.5, most = 1.5 / half, wide = c->f[2].d / k;
    if (wide > most) wide = most;
    if (wide > c->f[2].d) c->ps1[2] = c->f[2].d = (float)wide;
}
extern void g_fn_8032DA28_orig(PPCContext* c);
PPC_NATIVE_LATE(fn_8032DA28) { wide_planes(c, "GM8P01"); g_fn_8032DA28_orig(c); }
extern void g_fn_8030298C_orig(PPCContext* c);
PPC_NATIVE_LATE(fn_8030298C) { wide_planes(c, "G2MP01"); g_fn_8030298C_orig(c); }
