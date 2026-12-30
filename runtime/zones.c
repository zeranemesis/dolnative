/* A tour of a game's zones (levels, rooms, tracks, menus), for tests: the game loads each one with its own code. Inactive
   unless DOLN_ZONES=<file>. tests/zones/<ID>.zones holds a game's list; tests/zones/tour.py plays it and takes the pictures.

   One statement a line, "#" starts a comment. What comes before the first "zone" gets the game ready (menus to pass).
     zone <name>                 the next zone; it stays DOLN_ZONES_SECS seconds (14) once its statements are done, or until
                                 the file DOLN_ZONES_NEXT appears (tour.py has its pictures)
     wait <retraces>
     press <step>                as a DOLN_INPUT line: "a", "start 10", "sup 60", "a+b"
     set8|set16|set32|setf <where> <value>
     hold8|hold16|hold32|holdf <where> <value>    written again at every retrace, until the next zone or "free"; before
                                 the first zone: during the whole tour (hearts, so that nobody dies in the visit)
     free
     play <step>/<step>...       these steps over and over once the zone is ready, until the next one: a car that drives, a
                                 character that walks
     call <function> <arg>...    from the game's own thread, at its next pad read; args: numbers, f:1.5, "text"; several
                                 in a row, the game doing nothing in between: call <f> <arg>... ; <g> <arg>...
     callirq <function> <arg>... from the retrace interrupt
     until8|until16|until32 <where> <value> [<retraces>]    waits for it (1800 by default, then goes on and says so)
     unless8|unless16|unless32 <where> <value>    the same, waits for anything else
     untils <where> "text"       waits for that text in memory: the proof that the level asked for is the one loaded
     party <overlay>             Mario Party 4 to 7: that minigame, board or room (hudson_warp.c), its players made ready
     mash8|mash16|mash32|mashs <where> <value> <period> <step>/<step>...   the steps one after the other, one every <period>
                                 retraces, until the value is there (6000 at most): menus, whatever time they take
   <where>: 80001234, r13-76D0, "*" reads the pointer there: r13-76D0*+444, @symbol+10; an address of a REL as in the
   translated code (9xxxxxxx) is moved to where the game loaded it. <function>: a name of symbols.txt, or an address.
   DOLN_ZONES_FROM=<n> starts at the n-th zone. The log says "zone <n> <name>" when its statements are done. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "runtime.h"

extern void pad_script(const char* step); /* natives_pad.c */
extern int pad_script_idle(void);
extern void pad_script_drop(void);
extern uint32_t ppc_watch_eval(PPCContext* c, const char** s);

static char* text;
static char** lines;
static int nlines, at, zone_no = -1, from;
static uint32_t wait_until, stay, until_limit;
static int until_on, leaving;
static struct { char where[96]; char size; uint32_t value; } holds[32];
static int nholds, kept; /* kept: those of the preparation */
static char pending_call[384];
static const char *play, *play_at; /* the steps, and the next one */

static void load(void) {
    static int done;
    if (done) return;
    done = 1;
    const char* path = getenv("DOLN_ZONES");
    FILE* f = path && *path ? fopen(path, "rb") : NULL;
    if (path && *path && !f) fprintf(stderr, "zones: cannot read %s\n", path);
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    text = calloc(1, (size_t)n + 1);
    if (text) n = (long)fread(text, 1, (size_t)n, f);
    fclose(f);
    if (!text) return;
    int cap = 0;
    for (char* s = strtok(text, "\r\n"); s; s = strtok(NULL, "\r\n")) {
        while (*s == ' ' || *s == '\t') s++;
        if (!*s || *s == '#') continue;
        if (nlines == cap) {
            char** grown = realloc(lines, (size_t)(cap = cap ? 2 * cap : 256) * sizeof *lines);
            if (!grown) { nlines = 0; return; }
            lines = grown;
        }
        lines[nlines++] = s;
    }
    from = getenv("DOLN_ZONES_FROM") ? atoi(getenv("DOLN_ZONES_FROM")) : 0;
    stay = (uint32_t)(getenv("DOLN_ZONES_SECS") ? atoi(getenv("DOLN_ZONES_SECS")) : 14) * 60u;
    fprintf(stderr, "zones: %d statements from %s\n", nlines, path);
}

/* an address of a REL as the translated code gives it -> where the game loaded that section; 0: not loaded */
static uint32_t placed(uint32_t a) {
    if (a < 0x90000000u) return a;
    for (unsigned i = 0; i < ppc_rel_section_count; i++) {
        const PPCRelSection* s = &ppc_rel_sections[i];
        if (a - s->vbase < s->size) return RB(s->module, s->section) ? RB(s->module, s->section) + (a - s->vbase) : 0;
    }
    return 0;
}
static int readable(uint32_t a) { return a >= 0x80000000u && a < 0x81800000u; }

/* "@symbol+10*+4", or what ppc_watch_eval reads, its first address moved if it is a REL's */
static uint32_t where_is(PPCContext* c, const char* w) {
    char buf[160], name[96];
    int n = 0;
    if (*w == '@' && sscanf(w + 1, "%95[^+*-]%n", name, &n) == 1) {
        uint32_t a = ppc_var(name);
        if (!a) a = ppc_func_addr(name);
        if (!a) {
            static char said[96];
            if (strcmp(said, name)) fprintf(stderr, "zones: no variable %s\n", name), snprintf(said, sizeof said, "%s", name);
            return 0;
        }
        snprintf(buf, sizeof buf, "%08X%s", a, w + 1 + n);
    } else if (*w == '9') {
        uint32_t a = placed((uint32_t)strtoul(w, (char**)&w, 16));
        if (!a) return 0;
        snprintf(buf, sizeof buf, "%08X%s", a, w);
    } else snprintf(buf, sizeof buf, "%s", w);
    /* a null pointer on the way: nothing there yet (ppc_watch_eval would read low memory) */
    for (char* star = strchr(buf, '*'); star; star = strchr(star + 1, '*')) {
        char part[160];
        size_t len = (size_t)(star - buf);
        memcpy(part, buf, len);
        part[len] = 0;
        const char* p = part;
        uint32_t a = ppc_watch_eval(c, &p);
        if (!readable(a) || !readable(ld32(a))) return 0;
    }
    const char* p = buf;
    uint32_t a = ppc_watch_eval(c, &p);
    return readable(a) ? a : 0;
}
static uint32_t number(const char* s, int is_float) {
    if (is_float || !strncmp(s, "f:", 2)) {
        float f = (float)atof(s + (s[0] == 'f' ? 2 : 0));
        uint32_t u;
        memcpy(&u, &f, 4);
        return u;
    }
    return (uint32_t)strtoll(s, NULL, 0);
}
static void put(uint32_t a, char size, uint32_t v) {
    if (!a) return;
    if (size == '8') st8(a, (uint8_t)v);
    else if (size == '1') st16(a, (uint16_t)v);
    else st32(a, v);
}
/* is the value (or the "text") at that address? */
static uint32_t get(uint32_t a, char size);
static int there(uint32_t a, char size, const char* v) {
    if (!a) return 0;
    if (size != 's') return get(a, size) == number(v, 0);
    if (*v == '"') v++;
    size_t n = strcspn(v, "\"");
    for (size_t i = 0; i < n; i++) if (ld8(a + (uint32_t)i) != (uint8_t)v[i]) return 0;
    return ld8(a + (uint32_t)n) == 0;
}
static uint32_t get(uint32_t a, char size) { return size == '8' ? ld8(a) : size == '1' ? ld16(a) : ld32(a); }

static void call_now(PPCContext* c, const char* s) {
    char fn[128];
    int n = 0;
    if (sscanf(s, "%127s%n", fn, &n) != 1) return;
    s += n;
    uint32_t a = ppc_func_addr(fn);
    if (!a) a = placed((uint32_t)strtoul(fn, NULL, 16));
    if (!a) { fprintf(stderr, "zones: no function %s\n", fn); return; }
    PPCContext saved = *c;
    uint32_t sp = c->r[1], mem = sp - 0x120, used = 0;
    st32(mem - 0x40, sp);
    c->r[1] = mem - 0x40; /* a frame of its own, the texts in it */
    int r = 3, f = 1;
    for (;;) {
        while (*s == ' ' || *s == '\t') s++;
        if (!*s || *s == '#') break;
        if (*s == '"') {
            const char* e = strchr(s + 1, '"');
            if (!e || used + (uint32_t)(e - s) > 0x100) break;
            for (const char* p = s + 1; p <= e; p++) st8(mem + used + (uint32_t)(p - s - 1), p == e ? 0 : (uint8_t)*p);
            if (r <= 10) c->r[r++] = mem + used;
            used += ((uint32_t)(e - s) + 4) & ~3u;
            s = e + 1;
            continue;
        }
        char arg[96];
        if (sscanf(s, "%95s%n", arg, &n) != 1) break;
        s += n;
        if (!strncmp(arg, "f:", 2)) { if (f <= 8) { c->f[f].d = c->ps1[f] = (double)(float)atof(arg + 2); f++; } }
        else if (r <= 10) c->r[r++] = arg[0] == '@' || arg[0] == 'r' || strchr(arg, '*') ? where_is(saved.r[1] ? &saved : c, arg) : number(arg, 0);
    }
    ppc_call_indirect(c, a);
    *c = saved;
}

/* natives_pad.c, at the game's pad read: the calls that belong to its own thread */
void zones_pad_tick(PPCContext* c) {
    if (!pending_call[0]) return;
    char s[sizeof pending_call];
    memcpy(s, pending_call, sizeof s);
    pending_call[0] = 0;
    for (char *one = s, *end; one; one = end) {
        if ((end = strstr(one, " ; "))) *end = 0, end += 3;
        call_now(c, one);
    }
}

static int is(const char* s, const char* word) {
    size_t n = strlen(word);
    return !strncmp(s, word, n) && (!s[n] || s[n] == ' ' || s[n] == '\t');
}

void zones_tick(PPCContext* c, uint32_t retrace) {
    load();
    if (!nlines) return;
    for (int i = 0; i < nholds; i++) put(where_is(c, holds[i].where), holds[i].size, holds[i].value);
    static const char* next;
    if (!next && !(next = getenv("DOLN_ZONES_NEXT"))) next = "";
    if (leaving && *next && retrace < wait_until && !remove(next)) wait_until = retrace;
    if (play && leaving && pad_script_idle()) {
        char one[64];
        size_t len = strcspn(play_at, "/");
        snprintf(one, sizeof one, "%.*s", (int)len, play_at);
        play_at = play_at[len] ? play_at + len + 1 : play;
        pad_script(one);
    }
    if (retrace < wait_until || pending_call[0]) return;
    for (int guard = 0; at < nlines && guard < 64; guard++) {
        const char* s = lines[at];
        char w[96], v[64];
        unsigned n = 0;
        if (is(s, "zone")) {
            if (zone_no >= from && !leaving) { /* the zone just made ready: it stays */
                static int said = -1;
                if (said != zone_no) said = zone_no;
                leaving = 1;
                fprintf(stderr, "zone %d ready (retrace %u)\n", zone_no, retrace);
                wait_until = retrace + stay;
                return;
            }
            leaving = 0;
            if (play) pad_script_drop(), play = NULL;
            if (zone_no < 0) kept = nholds;
            nholds = kept;
            zone_no++;
            at++;
            if (zone_no < from) { while (at < nlines && !is(lines[at], "zone")) at++; continue; }
            fprintf(stderr, "zone %d %s\n", zone_no, s + 5);
            continue;
        }
        if (is(s, "wait")) { at++; wait_until = retrace + (uint32_t)strtoul(s + 4, NULL, 0); return; }
        if (is(s, "press")) { pad_script(s + 6); at++; continue; }
        if (is(s, "play")) { play = play_at = s + 4 + strspn(s + 4, " \t"); at++; continue; }
        if (is(s, "free")) { nholds = zone_no < 0 ? 0 : kept; at++; continue; }
        if (is(s, "call")) { snprintf(pending_call, sizeof pending_call, "%s", s + 5); at++; return; }
        if (is(s, "callirq")) { at++; call_now(c, s + 8); return; }
        if (!strncmp(s, "set", 3) && sscanf(s, "%*s %95s %63s", w, v) == 2) {
            uint32_t a = where_is(c, w);
            if (!a) fprintf(stderr, "zones: nothing at %s yet\n", w);
            put(a, s[3], number(v, s[3] == 'f'));
            at++;
            continue;
        }
        if (!strncmp(s, "hold", 4) && sscanf(s, "%*s %95s %63s", w, v) == 2) {
            if (nholds < 32) {
                snprintf(holds[nholds].where, sizeof holds[0].where, "%s", w);
                holds[nholds].size = s[4];
                holds[nholds++].value = number(v, s[4] == 'f');
            }
            at++;
            continue;
        }
        if (is(s, "party")) {
            extern int hudson_warp_to(int id);
            static uint32_t pressed;
            if (!until_on) until_on = 1, until_limit = retrace + 9000;
            int there_now = hudson_warp_to(atoi(s + 5));
            if (there_now != 1 && retrace < until_limit) {
                if (there_now < 0 && retrace - pressed >= 90) pad_script((pressed = retrace) / 90 & 1 ? "start 6" : "a 6");
                return;
            }
            if (there_now != 1) fprintf(stderr, "zones: gave up on \"%s\"\n", s);
            until_on = 0;
            at++;
            continue;
        }
        int used = 0;
        if (!strncmp(s, "mash", 4) && sscanf(s, "%*s %95s %63s %u %n", w, v, &n, &used) >= 3 && used) {
            static uint32_t next_step;
            static int turn;
            if (!until_on) until_on = 1, until_limit = retrace + 6000, next_step = retrace, turn = 0;
            if (there(where_is(c, w), s[4], v) || retrace >= until_limit) {
                if (retrace >= until_limit) fprintf(stderr, "zones: gave up on \"%s\"\n", s);
                until_on = 0;
                at++;
                continue;
            }
            if (retrace >= next_step) {
                const char* step = s + used;
                int steps = 1;
                for (const char* p = step; *p; p++) steps += *p == '/';
                for (int i = turn++ % steps; i; i--) step = strchr(step, '/') + 1;
                char one[64];
                snprintf(one, sizeof one, "%.*s", (int)strcspn(step, "/"), step);
                pad_script(one);
                next_step = retrace + n;
            }
            return;
        }
        if ((!strncmp(s, "until", 5) || !strncmp(s, "unless", 6)) && sscanf(s, "%*s %95s %63s %u", w, v, &n) >= 2) {
            int until = s[2] == 't';
            char size = s[until ? 5 : 6];
            uint32_t a = where_is(c, w);
            if (!until_on) until_on = 1, until_limit = retrace + (n ? n : 1800);
            int equal = there(a, size, v);
            if (equal != until && retrace < until_limit) return;
            if (retrace >= until_limit) fprintf(stderr, "zones: gave up on \"%s\"\n", s);
            until_on = 0;
            at++;
            continue;
        }
        fprintf(stderr, "zones: \"%s\" not understood\n", s);
        at++;
    }
    if (at >= nlines && !leaving) {
        leaving = 1;
        fprintf(stderr, "zone %d ready (retrace %u)\nzones: last one\n", zone_no, retrace);
    }
}
