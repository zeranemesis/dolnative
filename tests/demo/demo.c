/* A small free program for the console, for the tests: a cube with a drawn texture turns before a striped ground, the
   pads move it, and a note plays. Nothing of a game is in it. Two threads: one counts the images, the other draws. */
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned u32; typedef short s16; typedef float Mtx[3][4], Mtx44[4][4];
#define NULL 0
typedef struct { u32 tv; u16 fb_width, efb_height, xfb_height, x, y, vi_width, vi_height; u32 mode; u8 field, aa, pattern[12][2], filter[7]; } Mode;
typedef struct { u16 button; signed char x, y, sub_x, sub_y; u8 left, right, a, b; signed char err; } Pad;
typedef struct { u32 word[8]; } TexObj;
typedef struct { void *head, *tail; } Queue;
void OSInit(void), OSReport(const char*, ...), OSResumeThread(void*), OSSleepThread(Queue*), OSWakeupThread(Queue*);
int OSCreateThread(void* t, void* (*f)(void*), void* arg, void* top, u32 size, int prio, u16 attr);
void VIInit(void), VIConfigure(const Mode*), VISetNextFrameBuffer(void*), VISetBlack(int), VIFlush(void), VIWaitForRetrace(void);
void PADInit(void), AIInit(void*), AIInitDMA(u32, u32), AIStartDMA(void), DCFlushRange(void*, u32); u32 PADRead(Pad*);
void* AIRegisterDMACallback(void (*)(void));
void *GXInit(void*, u32), GXSetViewport(float, float, float, float, float, float), GXSetScissor(u32, u32, u32, u32), GXSetCopyClear(const u8*, u32);
void GXSetDispCopySrc(u16, u16, u16, u16), GXSetDispCopyDst(u16, u16), GXCopyDisp(void*, u8), GXDrawDone(void), GXClearVtxDesc(void);
u32 GXSetDispCopyYScale(float);
void GXSetVtxDesc(int, int), GXSetVtxAttrFmt(int, int, int, int, u8), GXSetNumChans(u8), GXSetChanCtrl(int, u8, int, int, u32, int, int);
void GXSetNumTexGens(u8), GXSetTexCoordGen2(int, int, int, u32, u8, u32), GXSetNumTevStages(u8), GXSetTevOrder(int, int, int, int), GXSetTevOp(int, int);
void GXSetProjection(Mtx44, int), GXLoadPosMtxImm(Mtx, u32), GXSetCurrentMtx(u32), GXSetZMode(u8, int, u8), GXSetBlendMode(int, int, int, int);
void GXSetColorUpdate(u8), GXSetAlphaUpdate(u8), GXSetCullMode(int), GXInitTexObj(TexObj*, void*, u16, u16, int, int, int, u8);
void GXInitTexObjLOD(TexObj*, int, int, float, float, float, u8, u8, int), GXLoadTexObj(TexObj*, int), GXInvalidateTexAll(void);
void GXBegin(int, int, u16), GXPosition3f32(float, float, float), GXColor4u8(u8, u8, u8, u8), GXTexCoord2f32(float, float);

void* memset(void* to, int v, u32 n) { for (u32 i = 0; i < n; i++) ((volatile u8*)to)[i] = (u8)v; return to; }
/* what OSInit still asks the game for */
static u32 arena_lo, arena_hi;
__attribute__((noinline)) int OSDisableInterrupts(void) { return 1; }
__attribute__((noinline)) int OSEnableInterrupts(void) { return 1; }
__attribute__((noinline)) int OSRestoreInterrupts(int on) { return on; }
__attribute__((noinline)) void OSSetArenaLo(u32 a) { arena_lo = a; }
__attribute__((noinline)) void OSSetArenaHi(u32 a) { arena_hi = a; }
__attribute__((noinline)) u32 OSGetArenaLo(void) { return arena_lo; }
__attribute__((noinline)) u32 OSGetArenaHi(void) { return arena_hi; }
static u32 first_thread[0x318 / 4];
__attribute__((noinline)) void __OSThreadInit(void) {
    first_thread[0x2D0 / 4] = first_thread[0x2D4 / 4] = 16; /* its priority */
    *(void* volatile*)0x800000E4 = first_thread;
}

static const Mode mode = {0, 640, 480, 480, 40, 0, 640, 480, 0, 0, 0, {{0}}, {0, 0, 21, 22, 21, 0, 0}};
static u8 fifo[256 * 1024] __attribute__((aligned(32))), xfb[2][640 * 480 * 2] __attribute__((aligned(32)));
static u8 texels[64 * 64 * 2] __attribute__((aligned(32)));
static s16 sound[2][640][2] __attribute__((aligned(32)));
static u32 other[0x318 / 4], stack[2048] __attribute__((aligned(32)));
static Queue queue;
static volatile u32 images;

static float sine(float a) { /* |a| <= pi, enough for a cube */
    float b = 1.27323954f * a - 0.405284735f * a * (a < 0 ? -a : a);
    return 0.225f * (b * (b < 0 ? -b : b) - b) + b;
}
static float turn(float a) { while (a > 3.14159265f) a -= 6.2831853f; return a; }
static void corner(float x, float y, float z, u32 c, float s, float t) {
    GXPosition3f32(x, y, z), GXColor4u8((u8)(c >> 24), (u8)(c >> 16), (u8)(c >> 8), 255), GXTexCoord2f32(s, t);
}
static void* count(void* arg) { for (;;) { OSSleepThread(&queue); images++; } return arg; }
static void play(void) { /* a triangle wave, softly */
    static u32 which, at;
    s16(*to)[2] = sound[which ^= 1];
    for (int i = 0; i < 640; i++, at++) {
        int k = (int)(at % 73) * 110;
        to[i][0] = to[i][1] = (s16)(k < 4015 ? k - 2000 : 6030 - k);
    }
    DCFlushRange(to, sizeof sound[0]);
    AIInitDMA((u32)to, sizeof sound[0]);
}

int main(void) {
    OSInit(), VIInit(), PADInit(), VIConfigure(&mode);
    AIInit(NULL), AIRegisterDMACallback(play), play(), AIStartDMA();
    GXInit(fifo, sizeof fifo);
    OSReport("demo: ready, %d x %d\n", mode.fb_width, mode.efb_height);
    OSCreateThread(other, count, NULL, stack + 2048, sizeof stack, 10, 1), OSResumeThread(other);
    for (int y = 0; y < 64; y++) for (int x = 0; x < 64; x++) { /* RGB565 in blocks of 4 x 4: a frame, a disc, a checkerboard */
        int dx = 2 * x - 63, dy = 2 * y - 63;
        u16 c = x < 4 || y < 4 || x > 59 || y > 59 ? 0x2104 : dx * dx + dy * dy < 1400 ? 0xFE60 : (x / 8 + y / 8) % 2 ? 0xFFFF : 0xBDF7;
        ((u16*)texels)[(y / 4 * 16 + x / 4) * 16 + y % 4 * 4 + x % 4] = c;
    }
    DCFlushRange(texels, sizeof texels);
    TexObj tex;
    GXInitTexObj(&tex, texels, 64, 64, 4, 0, 0, 0), GXInitTexObjLOD(&tex, 1, 1, 0, 0, 0, 0, 0, 0);
    static const u8 sky[4] = {24, 40, 90, 255};
    float px = 0, py = 0;
    for (u32 n = 0;; n++) {
        Pad pads[4];
        PADRead(pads);
        if (!pads[0].err) px += pads[0].x * .0004f, py += pads[0].y * .0004f;
        GXSetViewport(0, 0, 640, 480, 0, 1), GXSetScissor(0, 0, 640, 480), GXSetCopyClear(sky, 0xFFFFFF);
        GXSetDispCopySrc(0, 0, 640, 480), GXSetDispCopyDst(640, 480), GXSetDispCopyYScale(1);
        GXClearVtxDesc(), GXSetVtxDesc(9, 1), GXSetVtxDesc(11, 1), GXSetVtxDesc(13, 1);
        GXSetVtxAttrFmt(0, 9, 1, 4, 0), GXSetVtxAttrFmt(0, 11, 1, 5, 0), GXSetVtxAttrFmt(0, 13, 1, 4, 0);
        GXSetNumChans(1), GXSetChanCtrl(4, 0, 0, 1, 0, 0, 2), GXSetNumTexGens(1), GXSetTexCoordGen2(0, 1, 4, 60, 0, 125);
        GXSetNumTevStages(1), GXSetTevOrder(0, 0, 0, 4), GXSetTevOp(0, 0), GXInvalidateTexAll(), GXLoadTexObj(&tex, 0);
        GXSetZMode(1, 3, 1), GXSetBlendMode(0, 1, 0, 0), GXSetColorUpdate(1), GXSetAlphaUpdate(1), GXSetCullMode(0);
        Mtx44 view = {{1.8f, 0, 0, 0}, {0, 2.4f, 0, 0}, {0, 0, -.0101f, -1.01f}, {0, 0, -1, 0}};
        GXSetProjection(view, 0);
        float a = turn((float)(images % 360) * .0174532925f), s = sine(a), c = sine(turn(a + 1.5707963f));
        Mtx still = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}, cube = {{c, 0, s, px}, {.5f * s, .866f, -.5f * c, py}, {-.866f * s, .5f, .866f * c, -6}};
        GXLoadPosMtxImm(still, 0), GXSetCurrentMtx(0), GXBegin(0x80, 0, 4 * 16);
        for (int i = 0; i < 16; i++) {
            float x = (float)(i - 8) * 1.5f;
            u32 k = i & 1 ? 0x30A050FF : 0x207038FF;
            corner(x, -1.8f, -3, k, 0, 0), corner(x + 1.5f, -1.8f, -3, k, .02f, 0), corner(x + 1.5f, -1.8f, -20, k, .02f, .02f), corner(x, -1.8f, -20, k, 0, .02f);
        }
        GXLoadPosMtxImm(cube, 0), GXBegin(0x80, 0, 24);
        static const u32 colour[6] = {0xFF6050FF, 0x50C0FFFF, 0x70E060FF, 0xFFD040FF, 0xC070FFFF, 0xFFFFFFFF};
        for (int f = 0; f < 6; f++) for (int k = 0; k < 4; k++) {
            float u = k == 1 || k == 2 ? 1.f : -1.f, v = k > 1 ? 1.f : -1.f, w = f & 1 ? 1.f : -1.f;
            corner(f < 2 ? w : u, f < 2 ? u : f < 4 ? w : v, f < 4 ? v : w, colour[f], (u + 1) / 2, (v + 1) / 2);
        }
        GXDrawDone(), GXCopyDisp(xfb[n & 1], 1);
        VISetNextFrameBuffer(xfb[n & 1]), VISetBlack(0), VIFlush(), VIWaitForRetrace();
        OSWakeupThread(&queue);
        if (n % 300 == 0) OSReport("demo: image %u, counted %u\n", n, images);
    }
}
