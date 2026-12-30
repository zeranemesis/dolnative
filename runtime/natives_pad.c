/* Native controller library: Aurora's PAD (SDL gamepads and the keyboard), converted to the game's
   big-endian PADStatus. With no saved keyboard layout, port 1 gets a default one (see below).
   DOLN_PRESS="start@1500,a@1800" also presses a button for 10 retraces from a given retrace count:
   a test can walk through menus with no one at the keyboard.
   DOLN_INPUT=<file> drives port 1 live: lines appended to the file are played in order, one per line,
   "a", "start", "a+b 30", "sleft 20" (stick: sleft/sright/sup/sdown, C stick: cleft/cright/cup/cdown), "wait 60" (retraces; default 8),
   each followed by 8 retraces released.
   DOLN_PADS=<n> (tests): controllers in ports 1 to n, which all do what the script does on port 1. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <SDL3/SDL_scancode.h>
#include <dolphin/pad.h>
#include <stdlib.h>
#include "runtime.h"

extern uint32_t vi_retrace_count(void);

typedef struct { uint32_t at; uint16_t button; } Press;
static Press presses[64];
static int npresses = -1;

static void load_presses(void) {
    static const struct { const char* name; uint16_t bit; } names[] = {
        {"left", PAD_BUTTON_LEFT}, {"right", PAD_BUTTON_RIGHT}, {"down", PAD_BUTTON_DOWN}, {"up", PAD_BUTTON_UP},
        {"z", PAD_TRIGGER_Z}, {"r", PAD_TRIGGER_R}, {"l", PAD_TRIGGER_L}, {"a", PAD_BUTTON_A},
        {"b", PAD_BUTTON_B}, {"x", PAD_BUTTON_X}, {"y", PAD_BUTTON_Y}, {"start", PAD_BUTTON_START}};
    npresses = 0;
    const char* s = getenv("DOLN_PRESS");
    while (s && *s && npresses < 64) {
        char name[16] = {0};
        unsigned at = 0;
        if (sscanf(s, "%15[a-z]@%u", name, &at) == 2)
            for (int i = 0; i < 12; i++)
                if (!strcmp(name, names[i].name)) presses[npresses++] = (Press){at, names[i].bit};
        s = strchr(s, ',');
        if (s) s++;
    }
}

static uint16_t scripted_buttons(void) {
    if (npresses < 0) load_presses();
    uint32_t now = vi_retrace_count();
    uint16_t b = 0;
    for (int i = 0; i < npresses; i++)
        if (now >= presses[i].at && now < presses[i].at + 10) b |= presses[i].button;
    return b;
}

typedef struct { uint16_t buttons; int8_t sx, sy; uint32_t frames; int8_t cx, cy; } Step;
static Step queue[256];
static int q_head, q_tail;
static uint32_t step_left, gap_left;
static long input_pos;

static void add_step(char* line);
void pad_script(const char* step) { /* zones.c */
    char line[128];
    snprintf(line, sizeof line, "%s", step);
    if ((q_tail + 1) % 256 != q_head) add_step(line);
}
int pad_script_idle(void) { return q_head == q_tail; } /* zones.c, "play" */
void pad_script_drop(void) { /* what is pressed is let go, what was to come forgotten */
    q_head = q_tail;
    step_left = 0;
    gap_left = 8;
}
static void read_input_file(void) {
    static const char* path;
    static int checked;
    if (!checked) {
        path = getenv("DOLN_INPUT");
        checked = 1;
        if (path) fprintf(stderr, "dolnative: live input from %s\n", path);
    }
    if (!path) return;
    FILE* f = fopen(path, "rb");
    if (!f) return;
    fseek(f, input_pos, SEEK_SET);
    char line[128];
    /* Leave unread commands on disk when the ring is full. Advancing
       input_pos past them silently skipped the rest of long test routes. */
    while ((q_tail + 1) % 256 != q_head && fgets(line, sizeof line, f)) {
        if (!strchr(line, '\n')) break; /* the line is still being written */
        input_pos = ftell(f);
        add_step(line);
    }
    fclose(f);
}
static void add_step(char* line) {
        Step st = {0, 0, 0, 8};
        char what[64] = {0};
        unsigned n = 0;
        int got = sscanf(line, "%63s %u", what, &n);
        if (got < 1 || (got == 2 && !n)) return;
        if (got == 2) st.frames = n;
        for (char* tok = strtok(what, "+"); tok; tok = strtok(NULL, "+")) {
            static const struct { const char* name; uint16_t bit; } names[] = {
                {"left", PAD_BUTTON_LEFT}, {"right", PAD_BUTTON_RIGHT}, {"down", PAD_BUTTON_DOWN}, {"up", PAD_BUTTON_UP},
                {"z", PAD_TRIGGER_Z}, {"r", PAD_TRIGGER_R}, {"l", PAD_TRIGGER_L}, {"a", PAD_BUTTON_A},
                {"b", PAD_BUTTON_B}, {"x", PAD_BUTTON_X}, {"y", PAD_BUTTON_Y}, {"start", PAD_BUTTON_START}};
            for (int i = 0; i < 12; i++)
                if (!strcmp(tok, names[i].name)) st.buttons |= names[i].bit;
            if (!strcmp(tok, "sleft")) st.sx = -100;
            if (!strcmp(tok, "sright")) st.sx = 100;
            if (!strcmp(tok, "sup")) st.sy = 100;
            if (!strcmp(tok, "sdown")) st.sy = -100;
            if (!strcmp(tok, "cleft")) st.cx = -100;
            if (!strcmp(tok, "cright")) st.cx = 100;
            if (!strcmp(tok, "cup")) st.cy = 100;
            if (!strcmp(tok, "cdown")) st.cy = -100;
        }
        queue[q_tail] = st;
        q_tail = (q_tail + 1) % 256;
}

/* The live input for this read: the current step, then a release gap, then the next step. */
static Step live_input(void) {
    static uint32_t last;
    uint32_t now = vi_retrace_count();
    Step none = {0};
    if (now == last && step_left) return queue[q_head]; /* several reads in one field */
    int advanced = now != last;
    last = now;
    if (!advanced) return step_left ? queue[q_head] : none;
    if (step_left && --step_left == 0) {
        q_head = (q_head + 1) % 256;
        gap_left = 8;
        return none;
    }
    if (step_left) return queue[q_head];
    if (gap_left && --gap_left) return none;
    if (q_head == q_tail) read_input_file();
    if (q_head == q_tail) return none;
    step_left = queue[q_head].frames;
    fprintf(stderr, "dolnative: input %04X stick %d,%d for %u retraces (retrace %u)\n", queue[q_head].buttons,
            queue[q_head].sx, queue[q_head].sy, step_left, now);
    return queue[q_head];
}

/* Default keyboard for port 1 when nothing was saved: X = A, C = B, V = X, F = Y, Enter = Start,
   Z = Z, Q = L, E = R, arrows = stick, I/J/K/L = D-pad. */
static void default_keyboard(void) {
    u32 n = 0;
    PADKeyButtonBinding* cur = PADGetKeyButtonBindings(0, &n);
    for (u32 i = 0; i < n; i++)
        if (cur[i].scancode > PAD_KEY_INVALID) return; /* the user has a layout */
    PADKeyButtonBinding keys[PAD_BUTTON_COUNT] = {
        {SDL_SCANCODE_X, PAD_BUTTON_A},      {SDL_SCANCODE_C, PAD_BUTTON_B},     {SDL_SCANCODE_V, PAD_BUTTON_X},
        {SDL_SCANCODE_F, PAD_BUTTON_Y},      {SDL_SCANCODE_RETURN, PAD_BUTTON_START},
        {SDL_SCANCODE_Z, PAD_TRIGGER_Z},     {SDL_SCANCODE_Q, PAD_TRIGGER_L},    {SDL_SCANCODE_E, PAD_TRIGGER_R},
        {SDL_SCANCODE_I, PAD_BUTTON_UP},     {SDL_SCANCODE_K, PAD_BUTTON_DOWN},
        {SDL_SCANCODE_J, PAD_BUTTON_LEFT},   {SDL_SCANCODE_L, PAD_BUTTON_RIGHT}};
    PADSetKeyButtonBindings(0, keys);
    PADKeyAxisBinding axes[PAD_AXIS_COUNT > PAD_BUTTON_COUNT ? PAD_AXIS_COUNT : PAD_BUTTON_COUNT];
    for (int i = 0; i < (int)(sizeof axes / sizeof axes[0]); i++) axes[i] = (PADKeyAxisBinding){PAD_KEY_INVALID, (PADAxis)i, 0};
    axes[PAD_AXIS_LEFT_X_POS].scancode = SDL_SCANCODE_RIGHT;
    axes[PAD_AXIS_LEFT_X_NEG].scancode = SDL_SCANCODE_LEFT;
    axes[PAD_AXIS_LEFT_Y_POS].scancode = SDL_SCANCODE_UP;
    axes[PAD_AXIS_LEFT_Y_NEG].scancode = SDL_SCANCODE_DOWN;
    PADSetKeyAxisBindings(0, axes);
}

PPC_NATIVE(PADInit) {
    PADInit();
    default_keyboard();
    c->r[3] = 1;
}

static uint8_t plugged[PAD_MAX_CONTROLLERS]; /* at the last read */
static int test_pads(void) {
    static int n = -1;
    if (n < 0) n = getenv("DOLN_PADS") ? atoi(getenv("DOLN_PADS")) : 0;
    return n;
}

static PADStatus cached_st[PAD_MAX_CONTROLLERS];
static long long cached_at;
void pads_poll(void) { /* also at each retrace for the original console, whose serial bus reads them then */
    extern long long vi_perf_pad, vi_last_pad, qpc(void); /* DOLN_PERF (natives_vi.c) */
    long long t0 = qpc();
    memset(cached_st, 0, sizeof cached_st);
    PADRead(cached_st);
    vi_last_pad = qpc();
    vi_perf_pad += vi_last_pad - t0;
    cached_at = vi_last_pad;
    /* what closed the in-game menu (B, or Select + Start) is not for the game: not seen until it is let go. Nor is a
       Start pressed with Select held, which opens it */
    extern int overlay_turns(void), overlay_select_held(void); /* overlay.cpp */
    static uint16_t kept[PAD_MAX_CONTROLLERS];
    static int turns;
    int turned = turns != overlay_turns();
    turns = overlay_turns();
    for (int i = 0; i < PAD_MAX_CONTROLLERS; i++) {
        kept[i] = turned ? cached_st[i].button : kept[i] & cached_st[i].button;
        if (overlay_select_held()) kept[i] |= cached_st[i].button & PAD_BUTTON_START;
        cached_st[i].button &= (uint16_t)~kept[i];
    }
    for (int i = 0; i < PAD_MAX_CONTROLLERS; i++) plugged[i] = cached_st[i].err != PAD_ERR_NO_CONTROLLER;
}

/* PADStatus on the console: u16 button; s8 stickX, stickY, substickX, substickY;
   u8 triggerL, triggerR, analogA, analogB; s8 err (12 bytes) */
PPC_NATIVE(PADRead) {
    extern void zones_pad_tick(PPCContext* c); /* zones.c: a tour's calls, from the thread that reads the pad */
    extern int vi_in_retrace(void);
    if (!vi_in_retrace()) zones_pad_tick(c);
    static long long qpc_1ms;
    static int has_input_env = -1;
    if (has_input_env < 0) has_input_env = getenv("DOLN_INPUT") != NULL || getenv("DOLN_ZONES") != NULL;
    extern long long qpc(void);
    if (!qpc_1ms) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        qpc_1ms = f.QuadPart / 1000;
        if (qpc_1ms < 1) qpc_1ms = 1;
    }
    if (!cached_at || (!console_mode && qpc() - cached_at >= qpc_1ms)) pads_poll();
    PADStatus st[PAD_MAX_CONTROLLERS];
    memcpy(st, cached_st, sizeof st);
    st[0].button |= scripted_buttons();
    Step live = live_input();
    st[0].button |= live.buttons;
    if (live.sx) st[0].stickX = live.sx;
    if (live.sy) st[0].stickY = live.sy;
    if (live.cx) st[0].substickX = live.cx;
    if (live.cy) st[0].substickY = live.cy;
    if (st[0].err != PAD_ERR_NONE && (has_input_env || st[0].button)) st[0].err = PAD_ERR_NONE; /* script without a pad */
    for (int i = 1; i < test_pads() && i < PAD_MAX_CONTROLLERS; i++) st[i] = st[0];
    uint32_t s = c->r[3];
    for (int i = 0; i < 4; i++, s += 12) {
        /* the console's trigger clicks at the end of its travel: a key or a script gives the click alone, and Super Mario
           Sunshine's water reads the travel */
        if (st[i].button & PAD_TRIGGER_L && st[i].triggerLeft < 220) st[i].triggerLeft = 220;
        if (st[i].button & PAD_TRIGGER_R && st[i].triggerRight < 220) st[i].triggerRight = 220;
        st16(s, st[i].button);
        st8(s + 2, (uint8_t)st[i].stickX);
        st8(s + 3, (uint8_t)st[i].stickY);
        st8(s + 4, (uint8_t)st[i].substickX);
        st8(s + 5, (uint8_t)st[i].substickY);
        st8(s + 6, st[i].triggerLeft);
        st8(s + 7, st[i].triggerRight);
        st8(s + 8, st[i].analogA);
        st8(s + 9, st[i].analogB);
        st8(s + 10, (uint8_t)st[i].err);
    }
    c->r[3] = 0; /* motor bits */
}

PPC_NATIVE(PADReset) { c->r[3] = 1; }
PPC_NATIVE(PADRecalibrate) { c->r[3] = 1; }
PPC_NATIVE(PADSetSpec) { (void)c; }
PPC_NATIVE(PADControlMotor) { PADControlMotor((s32)c->r[3], c->r[4]); }
/* called at each retrace (natives_vi.c), where the pads would have just been polled */
uint32_t pad_sampling_cb;
PPC_NATIVE(PADSetSamplingCallback) { uint32_t old = pad_sampling_cb; pad_sampling_cb = c->r[3]; c->r[3] = old; }
PPC_NATIVE(SISetSamplingRate) { (void)c; }
/* SI polling handlers (the PAD library's hook on the serial bus): the native PAD reads Aurora directly */
PPC_NATIVE(SIRegisterPollingHandler) { c->r[3] = 1; }
PPC_NATIVE(SIUnregisterPollingHandler) { c->r[3] = 1; }

/* What is plugged into a port (games that also take a wheel, like MKDD's JUTGamePad, read only ports whose
   type is a controller). Port 1 always has one: the keyboard plays there. */
static uint32_t si_type(uint32_t chan) {
    int there = chan < PAD_MAX_CONTROLLERS && (chan == 0 || plugged[chan] || (int)chan < test_pads());
    return there ? 0x09000000u /* SI_GC_CONTROLLER */ : 0x08u /* SI_ERROR_NO_RESPONSE */;
}
PPC_NATIVE(SIGetType) { c->r[3] = si_type(c->r[3]); }
PPC_NATIVE(SIProbe) { c->r[3] = si_type(c->r[3]); }
/* SIGetTypeAsync(chan, callback(chan, type)): the answer is there at once */
PPC_NATIVE(SIGetTypeAsync) {
    uint32_t chan = c->r[3], type = si_type(chan);
    ppc_defer(c->r[4], chan, type);
    c->r[3] = type;
}
PPC_NATIVE(SIGetStatus) { c->r[3] = 0; }
