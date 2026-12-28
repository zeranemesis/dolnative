/* Images added between two steps of the game (DOLN_TARGET_FPS), drawn by the game itself.

   The game computes and draws its step as on the console; that image is kept aside (vi_hold_image). Then, for each image
   to add, its memory goes back to what it was when it began to draw, what moves is placed between the last step and this
   one (the engine's own file, games/), its draw function runs again, and all it wrote is undone. No other thread of the
   game runs in between, so the game never knows: its steps, its time and its images are those of the console. The images
   added come before the real one, in the time the console waits: nothing is shown later than on it, unless a heavy scene
   leaves too little of it; all are then shown one of their intervals later (lag), which gives the added ones that time. */
#include <math.h>
#include <windows.h>
#include "gx_bridge.h"
#include "redraw.h"

extern LONGLONG qpc(void);
extern LONGLONG vi_field_time(uint32_t retrace);
extern double vi_target_fps(void), vi_field_hz(void);
extern void vi_hold_image(void), vi_show_added(LONGLONG when), vi_show_own(int held, LONGLONG when);
extern void aurora_show_stats(unsigned* timed, unsigned* late);
extern void aurora_hold_ram_copies(int on);

#define PAGE 4096u
#define MEM1 0x01800000u
#define SPAN (MEM1 + 0x4000u) /* MEM1, then the locked cache */
#define PAGES (SPAN / PAGE)

int ppc_redrawing;

static uint8_t *shadow, *post;       /* the memory when the game began to draw; its pages changed since, as they are now */
static uint8_t stale[PAGES];         /* the pages where the memory and shadow differ */
static uint32_t list[PAGES], listed; /* those put back for the image being added */
static int marked;
static uint32_t kept_step, used, now_count; /* what moves (redraw_keep) */
static uint32_t draws = 1; /* images drawn, for redraw_nth */

/* Where page p of these is in the game's memory (ppc.h) */
static uint8_t* page(uint32_t p) { return ppc_mem + p * PAGE + (p < MEM1 / PAGE ? 0 : PPC_LOCKED_OFF - MEM1); }

/* The pages written since the last call */
static void written(void) {
    static void* at[PAGES];
    for (uint32_t first = 0; first < PAGES; first += MEM1 / PAGE) {
        uint8_t* from = page(first);
        ULONG_PTR n = PAGES;
        DWORD size;
        if (GetWriteWatch(WRITE_WATCH_FLAG_RESET, from, first ? SPAN - MEM1 : MEM1, at, &n, &size)) ppc_fatal(ppc_current, 0, "GetWriteWatch");
        for (ULONG_PTR i = 0; i < n; i++) stale[first + ((uint8_t*)at[i] - from) / PAGE] = 1;
    }
}

/* A rate near the console's own (60) only helps the games that draw one image every two retraces or more: which ones is
   seen on their steps, and seen again every two seconds (Mario Kart: 60 alone, 30 with four players). */
static int full, alone; /* full: as many images as asked already; alone: steps in a row with nothing to add */
static unsigned rests, unmarked;
static int faster(void) { return vi_target_fps() > vi_field_hz() * 1.5; }
int redraw_wanted(void) { return faster() || (vi_target_fps() > 0 && !full); }
void redraw_tick(void) { /* natives_vi.c, at each image shown: no step is under way */
    if (unmarked < 1000) unmarked++;
    if (full && ++rests >= 120) full = 0, rests = 0, alone = 7;
}
/* 1: images are asked for and this game never makes any (nothing in games/ for it, or a scene left as it is) */
int redraw_absent(void) { return vi_target_fps() > 0 && !full && unmarked >= 240; }

void redraw_mark(void) {
    if (!shadow) {
        shadow = VirtualAlloc(NULL, SPAN, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        post = VirtualAlloc(NULL, SPAN, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (!shadow || !post) ppc_fatal(ppc_current, 0, "no memory left for the images added");
        memset(stale, 1, sizeof stale);
    }
    written();
    for (uint32_t p = 0; p < PAGES; p++)
        if (stale[p]) memcpy(shadow + p * PAGE, page(p), PAGE), stale[p] = 0;
    kept_step++, used = 0, now_count = 0, draws++;
    marked = 1, unmarked = 0;
}

static void go_back(void) {
    written();
    listed = 0;
    for (uint32_t p = 0; p < PAGES; p++)
        if (stale[p]) {
            list[listed++] = p;
            memcpy(post + p * PAGE, page(p), PAGE);
            memcpy(page(p), shadow + p * PAGE, PAGE);
        }
}

static void undo(void) {
    memset(stale, 0, sizeof stale);
    written();
    for (uint32_t i = 0; i < listed; i++) memcpy(page(list[i]), post + list[i] * PAGE, PAGE), stale[list[i]] = 0;
    for (uint32_t p = 0; p < PAGES; p++)
        if (stale[p]) memcpy(page(p), shadow + p * PAGE, PAGE), stale[p] = 0;
    written();
    memset(stale, 0, sizeof stale);
    for (uint32_t i = 0; i < listed; i++) stale[list[i]] = 1;
}

/* DOLN_REDRAW_CHECK: the whole memory compared before and after each image added */
static void check(int after) {
    static int on = -1;
    static uint8_t* whole;
    static unsigned images, wrong;
    if (on < 0 && (on = getenv("DOLN_REDRAW_CHECK") != NULL)) whole = malloc(SPAN);
    if (!on) return;
    uint32_t p = 0;
    if (!after) { for (; p < PAGES; p++) memcpy(whole + p * PAGE, page(p), PAGE); return; }
    while (p < PAGES && !memcmp(whole + p * PAGE, page(p), PAGE)) p++;
    if (p < PAGES && wrong++ < 10) fprintf(stderr, "redraw: memory changed by an added image, first in the page at +%08X\n", p * PAGE);
    if (++images % 1000 == 0) fprintf(stderr, "redraw: %u images added checked, %u left a trace\n", images, wrong);
}

/* How many intervals later the images are shown: the least with which 98 % of the last steps had theirs drawn in time.
   need: how late the worst one of this step was, in intervals, against the console's times */
static int lag_for(double need, int n) {
    static int lag, count, over[8], calm;
    for (int i = 0; i < 8; i++) over[i] += need > i;
    if (over[lag] > 6 && lag < n - 1) calm = 0, lag++;
    else if (++count < 200) return lag < n ? lag : n - 1;
    else if (lag && over[lag - 1] <= 4) { if (++calm == 5) calm = 0, lag--; } /* a change shows: not back at once */
    else calm = 0;
    count = 0;
    memset(over, 0, sizeof over);
    return lag < n ? lag : n - 1;
}

void redraw_step(PPCContext* c, uint32_t shown, int fields, double rest, void (*draw)(PPCContext* c, float at)) {
    redraw_step_at(c, vi_field_time(shown), vi_field_time(shown + fields), rest, draw);
}
void redraw_step_at(PPCContext* c, long long t0, long long t1, double rest, void (*draw)(PPCContext* c, float at)) {
    static double cost, ready; /* of one image, in ticks; when the game's own is drawn, after the last one was shown */
    static unsigned steps, added, late;
    static int lag, all = -1; /* DOLN_REDRAW_ALL: none left out, however late (to check them on a busy PC) */
    if (all < 0) all = getenv("DOLN_REDRAW_ALL") != NULL;
    static LARGE_INTEGER freq;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    int n = (int)floor(vi_target_fps() * (double)(t1 - t0) / (double)freq.QuadPart + 0.05);
    if (!marked) return;
    marked = 0;
    if (n < 2) {
        if (!faster() && ++alone >= 8) full = 1, rests = 0;
        vi_show_own(0, t1);
        return;
    }
    alone = 0;
    double gap = (double)(t1 - t0) / n, end = (double)t1 - rest, need = 0;
    if (lag > n - 1) lag = n - 1;
    LONGLONG later = (LONGLONG)(gap * lag);
    int held = 0;
    ready += ((double)(qpc() - t0) - ready) * 0.05;
    for (int i = 1; i < n; i++) {
        LONGLONG due = t0 + (LONGLONG)(gap * i), when = due + later, begun = qpc();
        if ((begun + cost - due) / gap > need && begun + cost < end) need = (begun + cost - due) / gap;
        if (!all && begun + cost >= when + gap && i < n - 1) { late++; continue; } /* the next one is due by then */
        if (!all && begun + cost > when) when = begun + (LONGLONG)cost; /* late: placed where things are at that time */
        if (!all && (when > t1 + later - gap / 3 || begun + cost > end)) { late++, cost *= 0.98; continue; } /* the game comes first */
        if (!held) vi_hold_image(), held = 1;
        PPCContext saved = *c;
        c->msr &= ~0x8000u; /* no interrupt in it */
        aurora_hold_ram_copies(1);
        check(0);
        go_back();
        ppc_redrawing = 1, draws++;
        draw(c, (float)((double)(when - later - t0) / (double)(t1 - t0)));
        extern bool aurora_drawn_since_copy(void);
        aurora_drawn_since_copy(); /* what is still in the command buffer reads this memory */
        ppc_redrawing = 0;
        undo();
        check(1);
        aurora_hold_ram_copies(0);
        *c = saved;
        double took = (double)(qpc() - begun), most = 2 * cost + gap / 8; /* one that loads something is no measure */
        cost += ((took < most ? took : most) - cost) * 0.2;
        vi_show_added(when);
        added++;
    }
    vi_show_own(held, t1 + later);
    lag = lag_for(need, n);
    static int stat = -1;
    if (stat < 0) stat = getenv("DOLN_REDRAW_STAT") != NULL;
    if (stat && ++steps % 250 == 0) {
        double ms = 1000 / (double)freq.QuadPart;
        unsigned timed, after;
        aurora_show_stats(&timed, &after);
        fprintf(stderr, "redraw: %u steps, %u images added, %u left out (late), %.1f ms each, the game's own ready after %.1f, %u pages put back; "
                "shown %d intervals later, %u of %u not on time\n", steps, added, late, cost * ms, ready * ms, listed, lag, after, timed);
    }
}

/* ---- Placing between two steps: z two steps ago, a the last one, b this one (big-endian floats of the game) ---- */

float redraw_f(const uint8_t* p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return u2f(__builtin_bswap32(v));
}

/* n floats: 1 when b is where a was going, 0 for a jump (a cut, a cursor, a slot used again, two poses in turn): further
   than lim, and not the way of the step before. turn: they are angles, a full turn of which is turn */
int redraw_goes(const uint8_t* z, const uint8_t* a, const uint8_t* b, int n, float lim, float turn) {
    double d2 = 0, v2 = 0, e2 = 0;
    for (int i = 0; i < n; i++) {
        double d = redraw_f(b + 4 * i) - redraw_f(a + 4 * i), v = redraw_f(a + 4 * i) - redraw_f(z + 4 * i);
        if (turn) {
            d -= turn * rint(d / turn), v -= turn * rint(v / turn);
            if (fabs(d) > 0.4 * turn) return 0; /* which way is not known */
        }
        d2 += d * d, v2 += v * v, e2 += (d - v) * (d - v);
    }
    return d2 <= (double)lim * lim || sqrt(e2) <= lim + 0.7 * sqrt(v2); /* (not a number: 0) */
}

static void put_f(uint8_t* p, float f) {
    uint32_t v = __builtin_bswap32(f2u(f));
    memcpy(p, &v, 4);
}
static void place(uint8_t* to, const uint8_t* a, const uint8_t* b, int n, float turn, float at) {
    for (int i = 0; i < n; i++) {
        float e = redraw_f(b + 4 * i), d = e - redraw_f(a + 4 * i);
        if (turn) d -= turn * rintf(d / turn);
        if (d != 0) put_f(to + 4 * i, e - d * (1 - at));
    }
}
void redraw_place(uint32_t to, const uint8_t* a, const uint8_t* b, int n, float turn, float at) { place(ppc_host(to), a, b, n, turn, at); }

void redraw_move(uint32_t to, const uint8_t* z, const uint8_t* a, const uint8_t* b, int n, float lim, float turn, float at) {
    if (redraw_goes(z, a, b, n, lim, turn)) redraw_place(to, a, b, n, turn, at);
}

void redraw_color(uint32_t to, const uint8_t* a, const uint8_t* b, int n, float at) {
    for (int i = 0; i < n; i++)
        if (a[i] != b[i]) st8(to + i, (uint8_t)lrintf(b[i] - (b[i] - a[i]) * (1 - at)));
}

/* A 3x4 matrix: its turn from a to b about one axis, its columns' lengths and its place in a straight line */
static int place_mtx(uint8_t* to, const uint8_t* a, const uint8_t* b, float at) { /* 0: left as it is */
    if (!memcmp(a, b, 48)) return 1;
    double m[2][3][3], len[2][3], d[3][3], r[3][3];
    for (int k = 0; k < 2; k++)
        for (int j = 0; j < 3; j++) {
            len[k][j] = 0;
            for (int i = 0; i < 3; i++) m[k][i][j] = redraw_f((k ? b : a) + 16 * i + 4 * j), len[k][j] += m[k][i][j] * m[k][i][j];
            len[k][j] = sqrt(len[k][j]);
            if (!(len[k][j] > 1e-6)) return 0; /* flat, or not a number: as it is now */
            for (int i = 0; i < 3; i++) m[k][i][j] /= len[k][j];
        }
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) d[i][j] = m[1][i][0] * m[0][j][0] + m[1][i][1] * m[0][j][1] + m[1][i][2] * m[0][j][2];
    double x[3] = {d[2][1] - d[1][2], d[0][2] - d[2][0], d[1][0] - d[0][1]};
    double s = sqrt(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]), w = atan2(s, d[0][0] + d[1][1] + d[2][2] - 1);
    if (w > 2.6) return 0; /* nearly half a turn: which way is not known */
    double g = w * at, cs = cos(g), sn = sin(g);
    if (s < 1e-9) x[0] = 1, x[1] = x[2] = 0, cs = 1, sn = 0, s = 1;
    for (int i = 0; i < 3; i++) x[i] /= s;
    double q[3][3] = {{0, -x[2], x[1]}, {x[2], 0, -x[0]}, {-x[1], x[0], 0}};
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) r[i][j] = (i == j) * cs + q[i][j] * sn + x[i] * x[j] * (1 - cs);
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++)
            put_f(to + 16 * i + 4 * j, (float)((r[i][0] * m[0][0][j] + r[i][1] * m[0][1][j] + r[i][2] * m[0][2][j]) *
                                               (len[0][j] + (len[1][j] - len[0][j]) * at)));
        place(to + 16 * i + 12, a + 16 * i + 12, b + 16 * i + 12, 1, 0, at);
    }
    return 1;
}
void redraw_mtx(uint32_t to, const uint8_t* a, const uint8_t* b, float at) { place_mtx(ppc_host(to), a, b, at); }

/* ---- What moves, kept by its address or by the call that draws it (redraw_keep, redraw_note) ---- */

static const int unit[] = {4, 48, 48, 2, 1, 4, 4, 1};
typedef struct { uint64_t key; uint32_t tag, step, run, n, kind, was[3]; float lim; } Kept; /* was: where in each step's store */
static Kept* kept;
static uint32_t kept_size, kept_count; /* a power of two; open addressing, half full at most */
static uint32_t *now_kept, now_size;
static uint8_t* store[3];
static uint32_t room[3];
static float kept_at;

static Kept* kept_find(uint64_t key) {
    for (uint32_t i = (uint32_t)(key * 0x9E3779B97F4A7C15u >> 32);; i++) {
        Kept* k = &kept[i & (kept_size - 1)];
        if (!k->key || k->key == key) return k;
    }
}
static void kept_list(uint32_t i) { /* placed all at once: those with an address */
    if (kept[i].key >> 63) return;
    if (now_count == now_size && !(now_kept = realloc(now_kept, (now_size = now_size * 2 + 256) * sizeof *now_kept)))
        ppc_fatal(ppc_current, 0, "no memory left for the images added");
    now_kept[now_count++] = i;
}
static void kept_grow(void) { /* only those of the last steps are taken along */
    Kept* old = kept;
    uint32_t n = kept_size;
    kept_count = 0;
    for (uint32_t i = 0; i < n; i++) kept_count += old[i].key && old[i].step + 1 >= kept_step;
    kept_size = 1024;
    while (kept_size < kept_count * 4) kept_size *= 2;
    kept = calloc(kept_size, sizeof *kept);
    if (!kept) ppc_fatal(ppc_current, 0, "no memory left for the images added");
    now_count = 0;
    for (uint32_t i = 0; i < n; i++)
        if (old[i].key && old[i].step + 1 >= kept_step) {
            Kept* k = kept_find(old[i].key);
            *k = old[i];
            if (k->step == kept_step) kept_list((uint32_t)(k - kept));
        }
    free(old);
}

void redraw_forget(void) { kept_step += 2; }

void redraw_note(uint64_t key, uint32_t tag, int kind, const void* at, int n, float lim) {
    uint32_t bytes = (uint32_t)n * unit[kind], s = kept_step % 3;
    if (kept_count * 2 >= kept_size) kept_grow();
    if (used + bytes > room[s]) {
        store[s] = realloc(store[s], room[s] = (used + bytes) * 2);
        if (!store[s]) ppc_fatal(ppc_current, 0, "no memory left for the images added");
    }
    Kept* k = kept_find(key);
    if (k->key && k->step == kept_step) return; /* named twice */
    if (!k->key) kept_count++, k->run = 0;
    k->run = k->run && k->step + 1 == kept_step && k->tag == tag && k->n == (uint32_t)n && k->kind == (uint32_t)kind ? k->run + 1 : 1;
    k->key = key, k->kind = kind, k->tag = tag, k->n = n, k->lim = lim, k->step = kept_step, k->was[s] = used;
    memcpy(store[s] + used, at, bytes);
    used += (bytes + 3) & ~3u;
    kept_list((uint32_t)(k - kept));
}
void redraw_keep(uint32_t at, uint32_t tag, int kind, int n, float lim) {
    if (n <= 0 || n > 0x4000 || at < 0x80000000u || at + (uint64_t)n * unit[kind] > 0x81800000u) return;
    redraw_note((uint64_t)kind << 32 | at, tag, kind, ppc_host(at), n, lim);
}

static int s16_at(const uint8_t* p) { return (int16_t)(p[0] << 8 | p[1]); }

static int put(const Kept* k, uint8_t* to, float at) {
    if (k->step != kept_step || k->run < 2) return 0; /* new */
    uint32_t s = kept_step % 3, bytes = k->n * unit[k->kind];
    const uint8_t *b = store[s] + k->was[s], *a = store[(s + 2) % 3] + k->was[(s + 2) % 3];
    const uint8_t* z = k->run > 2 ? store[(s + 1) % 3] + k->was[(s + 1) % 3] : a;
    if (!memcmp(a, b, bytes)) return 0;
    float turn = k->kind == REDRAW_DEG ? 360 : k->kind == REDRAW_RAD ? 6.28318531f : 0;
    switch (k->kind) {
    case REDRAW_F32:
    case REDRAW_DEG:
    case REDRAW_RAD:
        if (!redraw_goes(z, a, b, k->n, k->lim, turn)) return 0;
        place(to, a, b, k->n, turn, at);
        break;
    case REDRAW_MTX:
    case REDRAW_BLEND:
        for (uint32_t j = 0; j < k->n; j++, to += 48, z += 48, a += 48, b += 48) {
            uint8_t p[3][12];
            for (int r = 0; r < 3; r++)
                memcpy(p[0] + 4 * r, z + 16 * r + 12, 4), memcpy(p[1] + 4 * r, a + 16 * r + 12, 4), memcpy(p[2] + 4 * r, b + 16 * r + 12, 4);
            /* the first one is the whole thing's place: gone elsewhere, all of it is */
            if (!redraw_goes(p[0], p[1], p[2], 3, k->lim, 0)) { if (!j) return 0; continue; }
            if (k->kind == REDRAW_BLEND) place(to, a, b, 12, 0, at);
            else if (!place_mtx(to, a, b, at)) /* turned too far to know which way: its place at least */
                for (int r = 0; r < 3; r++) place(to + 16 * r + 12, a + 16 * r + 12, b + 16 * r + 12, 1, 0, at);
        }
        break;
    case REDRAW_ANGLE:
        for (uint32_t j = 0; j < k->n; j++) {
            int e = s16_at(b + 2 * j), d = (int16_t)(e - s16_at(a + 2 * j)), v = (int16_t)(s16_at(a + 2 * j) - s16_at(z + 2 * j));
            if (abs(d) > 0x6666 || (abs(d) > k->lim && abs(d - v) > k->lim)) continue;
            e -= (int)lrintf(d * (1 - at));
            to[2 * j] = (uint8_t)(e >> 8), to[2 * j + 1] = (uint8_t)e;
        }
        break;
    case REDRAW_U8:
        for (uint32_t j = 0; j < k->n; j++) {
            int d = b[j] - a[j];
            if (d && (abs(d) <= k->lim || abs(d - (a[j] - z[j])) <= k->lim)) to[j] = (uint8_t)(b[j] - lrintf(d * (1 - at)));
        }
        break;
    case REDRAW_BOTH:
        for (uint32_t j = 0; j < k->n; j++) to[j] = a[j] & b[j];
        break;
    }
    return 1;
}

int redraw_put(uint64_t key, void* to) {
    return kept_size ? put(kept_find(key), to, kept_at) : 0;
}
uint32_t redraw_nth(uint32_t a, uint32_t b) {
    static struct { uint32_t a, b, draw, n; } calls[4096];
    for (uint32_t i = (a * 2654435761u ^ b * 2246822519u) >> 13;; i++) {
        i &= 4095;
        if (calls[i].draw != draws) { calls[i].a = a, calls[i].b = b, calls[i].draw = draws, calls[i].n = 0; return 0; }
        if (calls[i].a == a && calls[i].b == b) return ++calls[i].n;
    }
}
uint64_t redraw_key(uint32_t a, uint32_t from, uint32_t nth, uint32_t what) {
    return (uint64_t)a << 32 | (((from >> 2) * 2654435761u) & 0xFFFF0000u) | (nth & 0xFFF) << 4 | what;
}
int redraw_either(uint64_t key, uint32_t tag, int kind, void* at, int n, float lim) {
    if (ppc_redrawing) return redraw_put(key, at);
    redraw_note(key, tag, kind, at, n, lim);
    return 0;
}
int redraw_field(uint32_t a, uint32_t call, uint32_t what, uint32_t tag, int kind, uint32_t at, int n, float lim) {
    return redraw_either(redraw_key(a, 0, call, what), tag, kind, ppc_host(at), n, lim);
}
void redraw_arguments(PPCContext* c, uint64_t key, uint32_t tag, int first, int n, float lim) {
    uint8_t b[16];
    for (int i = 0; i < n; i++) put_f(b + 4 * i, (float)c->f[first + i].d);
    if (redraw_either(key, tag, REDRAW_F32, b, n, lim))
        for (int i = 0; i < n; i++) c->f[first + i].d = redraw_f(b + 4 * i);
}
void redraw_place_kept(float at) {
    kept_at = at;
    for (uint32_t i = 0; i < now_count; i++) put(&kept[now_kept[i]], ppc_host((uint32_t)kept[now_kept[i]].key), at);
}
