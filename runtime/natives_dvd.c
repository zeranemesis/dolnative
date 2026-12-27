/* Native DVD library: files are read straight from the disc image through its FST. */
#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "runtime.h"

static uint8_t* fst;        /* host copy, big-endian as on disc */
static uint32_t fst_count;  /* entries */
static uint32_t fst_size;   /* bytes */
static const char* fst_names;

static uint32_t rd32(const uint8_t* p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static int is_dir(uint32_t i) { return fst[12 * i] != 0; }
static const char* entry_name(uint32_t i) { return fst_names + (rd32(fst + 12 * i) & 0xFFFFFF); }
static uint32_t entry_offset(uint32_t i) { return rd32(fst + 12 * i + 4); } /* file: disc offset; dir: parent */
static uint32_t entry_length(uint32_t i) { return rd32(fst + 12 * i + 8); } /* file: size; dir: next entry */

static void load_mods(void);
static void load_fst(void) {
    uint8_t hdr[0x430];
    if (fst || !disc_read(hdr, boot_tgc, sizeof hdr)) return;
    uint32_t off = boot_tgc ? boot_tgc + rd32(hdr + 0x10) : rd32(hdr + 0x424), size = rd32(hdr + (boot_tgc ? 0x14 : 0x428));
    fst = malloc(size);
    fst_size = size;
    if (!disc_read(fst, off, size)) ppc_fatal(ppc_current, off, "cannot read the FST");
    fst_count = entry_length(0);
    fst_names = (const char*)fst + 12 * fst_count;
    if (boot_tgc) /* its files' places are those of the disc it was made from */
        for (uint32_t i = 1; i < fst_count; i++)
            if (!is_dir(i)) {
                uint32_t at = entry_offset(i) + boot_tgc + rd32(hdr + 0x24) - rd32(hdr + 0x34);
                fst[12 * i + 4] = (uint8_t)(at >> 24), fst[12 * i + 5] = (uint8_t)(at >> 16);
                fst[12 * i + 6] = (uint8_t)(at >> 8), fst[12 * i + 7] = (uint8_t)at;
            }
    load_mods();
}

/* Files a mod replaces (DOLN_MODS: a list of "path on the disc<TAB>file", written by tools/mods.py). Each one gets a
   place past the end of the disc, so that reading the disc there reads the file. */
#define MOD_STEP 0x8000u
static struct ModFile { uint32_t start, end; wchar_t* file; }* mods;
static uint32_t mod_count;

int mod_read(uint8_t* dst, uint64_t offset, uint32_t size) {
    for (uint32_t i = 0; i < mod_count; i++) {
        if (offset < mods[i].start || offset >= mods[i].end) continue;
        FILE* f = _wfopen(mods[i].file, L"rb");
        if (!f) return 0;
        host_about_to_write(dst, size);
        size_t n = fseek(f, (long)(offset - mods[i].start), SEEK_SET) ? 0 : fread(dst, 1, size, f);
        fclose(f);
        memset(dst + n, 0, size - n); /* the padding a read of whole blocks meets */
        return 1;
    }
    return 0;
}

static int32_t path_to_entry(const char* path);
static void load_mods(void) {
    const wchar_t* list = _wgetenv(L"DOLN_MODS");
    FILE* f = list ? _wfopen(list, L"rb") : NULL;
    if (!f) return;
    char line[2048];
    uint32_t place = MODS_BASE;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char* tab = strchr(line, '\t');
        if (!tab) continue;
        *tab = 0;
        int32_t e = path_to_entry(line);
        wchar_t file[1024];
        if (e < 0 || is_dir((uint32_t)e) || !MultiByteToWideChar(CP_UTF8, 0, tab + 1, -1, file, 1024)) continue;
        WIN32_FILE_ATTRIBUTE_DATA a;
        if (!GetFileAttributesExW(file, GetFileExInfoStandard, &a) || a.nFileSizeHigh
            || a.nFileSizeLow > 0xF0000000u - place) {
            fprintf(stderr, "dvd: mod file not used: %s\n", tab + 1);
            continue;
        }
        mods = realloc(mods, (mod_count + 1) * sizeof *mods);
        struct ModFile* m = &mods[mod_count++];
        m->start = place;
        m->file = _wcsdup(file);
        place = m->end = (place + a.nFileSizeLow + MOD_STEP + MOD_STEP - 1) & ~(MOD_STEP - 1);
        uint32_t v[2] = {m->start, a.nFileSizeLow};
        for (int k = 0; k < 8; k++) fst[12 * e + 4 + k] = (uint8_t)(v[k / 4] >> (24 - 8 * (k % 4)));
    }
    fclose(f);
    fprintf(stderr, "dvd: %u files from mods\n", mod_count);
}

static int name_eq(const char* a, const char* b, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return 0;
    return a[n] == 0;
}

static uint32_t current_dir; /* entry of the current directory (DVDChangeDir) */

/* Same rules as the SDK: '/' starts at the root, "." and ".." work, case does not matter. */
static int32_t path_to_entry(const char* path) {
    load_fst();
    uint32_t dir = current_dir;
    while (*path) {
        /* a '/' starting any name goes back to the root, as in the SDK: Pikmin 2 asks for
           "/user/Abe/Pellet/pal///user/Abe/Pellet/pal/pellet_texts.szs" */
        if (*path == '/') { dir = 0; path++; continue; }
        const char* end = strchr(path, '/');
        size_t n = end ? (size_t)(end - path) : strlen(path);
        if (n == 1 && path[0] == '.') {
        } else if (n == 2 && path[0] == '.' && path[1] == '.') {
            dir = dir ? entry_offset(dir) : 0;
        } else {
            uint32_t i = dir + 1, found = 0;
            while (i < entry_length(dir)) {
                if (name_eq(entry_name(i), path, n)) { found = i; break; }
                i = is_dir(i) ? entry_length(i) : i + 1;
            }
            if (!found) return -1;
            if (!end) return (int32_t)found;
            if (!is_dir(found)) return -1;
            dir = found;
        }
        if (!end) return (int32_t)dir;
        path = end + 1;
    }
    return (int32_t)dir;
}

static int fill_file_info(uint32_t entry, uint32_t info) {
    if (entry >= fst_count || is_dir(entry)) return 0;
    st32(info + 0x0C, 0); /* as the SDK: state, callback, start, length; userData (0x2C) set before the open stays (Harvest Moon) */
    st32(info + 0x38, 0);
    st32(info + 0x30, entry_offset(entry));
    st32(info + 0x34, entry_length(entry));
    return 1;
}

static int trace = -1;
static int tracing(void) { if (trace < 0) trace = getenv("DOLN_TRACE_DVD") != NULL; return trace; }
/* Copy [offset, offset+length) of the file into guest memory. Returns bytes read or -1. */
static int32_t read_file(uint32_t info, uint32_t addr, int32_t length, int32_t offset) {
    uint32_t start = ld32(info + 0x30), size = ld32(info + 0x34);
    if (tracing()) fprintf(stderr, "dvd: read disc %08X + %X, %X bytes -> %08X\n", start, (unsigned)offset, (unsigned)length, addr);
    if (offset < 0 || (uint32_t)offset > size) return -1;
    /* the command block as the SDK fills it: callbacks read it back (Metroid Prime invalidates addr..addr+length: with
       what the heap held there, 47 million cache lines a read, its movies at half speed) */
    st32(info + 0x10, start + (uint32_t)offset);
    st32(info + 0x14, (uint32_t)length);
    st32(info + 0x18, addr);
    /* the SDK reads whole 32-byte blocks past the end of a file: allowed, it stays on the disc */
    if (length < 0 || !disc_read(ppc_host(addr), (uint64_t)start + (uint32_t)offset, (uint32_t)length)) return -1;
    extern void note_flush(uint32_t a, uint32_t n);
    note_flush(addr, (uint32_t)length); /* a texture there is a new one */
    return length;
}

/* The original console's drive (console_mode): the host time a read asked now is over, 0 without that mode. From its
   published figures: 16 to 25 Mbit/s from the inside of the disc to its edge, 128 ms on average to reach a place. It reads
   on by itself past what was asked, a megabyte at most, and what it still holds comes at once. */
static long long drive(uint64_t at, uint32_t size) {
    enum { AHEAD = 1 << 20 };
    static double pos, first, wanted; /* read up to there at `then`, since `first`; the end of what was asked */
    static long long then;
    if (!console_mode) return 0;
    LARGE_INTEGER now, hz;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&hz);
    long long t = now.QuadPart > then ? now.QuadPart : then; /* one read after the other */
    double start = (double)at, end = start + size, disc = 1459978240.0, place = start < disc ? start / disc : 1;
    double rate = 2.0e6 * sqrt(1 + (1.5625 * 1.5625 - 1) * place), s = 0.0003;
    double got = pos + rate * (double)(t - then) / (double)hz.QuadPart;
    if (got > wanted + AHEAD) got = wanted + AHEAD;
    if (got < pos) got = pos;
    if (start < first || start < got - AHEAD || start > got + AHEAD) { /* the head moves, then the disc turns to the place */
        double from = got < disc ? got / disc : 1;
        s += 0.043 + 0.16 * sqrt(fabs(place - from));
        first = got = start;
    }
    if (end > got) s += (end - got) / rate, got = end;
    pos = got, wanted = end, then = t + (long long)(s * (double)hz.QuadPart);
    if (tracing()) fprintf(stderr, "dvd: %.1f ms for %X at %09llX\n", (double)(then - now.QuadPart) * 1000 / (double)hz.QuadPart, size, (unsigned long long)at);
    return then;
}

static void finish_block(uint32_t block, int32_t result) {
    st32(block + 0x0C, 0);              /* DVD_STATE_END */
    st32(block + 0x20, (uint32_t)result); /* transferredSize */
}
/* a read asked without waiting: its callback comes at the next waiting point, once the drive is done */
static void read_ends(uint32_t block, int32_t n, uint32_t cb, uint64_t at) {
    long long due = n >= 0 ? drive(at, (uint32_t)n) : 0;
    finish_block(block, n);
    if (due) st32(block + 0x0C, 1); /* DVD_STATE_BUSY */
    ppc_defer_disc(cb, (uint32_t)n, block, due);
}

/* Where the IPL leaves the FST for the game's own DVD code (DVDOpenDir, DVDReadDir... translated, reading the FST
   in memory through __DVDFSInit's pointers): the console puts it at the top of MEM1, here the arena already ends at
   the native area, so it goes at the top of the VM range instead.
   shortcut: the VM library (Crash Nitro Kart) pages from 0x7E000000; fine while a game's VM stays under 31 MiB. */
#define FST_GUEST 0x7FF00000u
PPC_NATIVE(DVDInit) {
    load_fst();
    static int placed;
    if (!placed++ && fst) {
        if (fst_size > 0x80000000u - FST_GUEST) ppc_fatal(c, fst_size, "FST too big for its place");
        memcpy(ppc_host(FST_GUEST), fst, fst_size); /* after load_mods: mod files at their new places */
        st32(0x80000038, FST_GUEST); /* OSBootInfo FSTLocation */
        st32(0x8000003C, fst_size);  /* FSTMaxLength */
    }
    /* Pikmin 2 mounted /AudioRes with DVDOpenDir/DVDReadDir: FstStart was 0, PSound.aaf not found, P2Assert */
    if (ppc_func_addr("__DVDFSInit")) ppc_call_name(c, "__DVDFSInit");
}
PPC_NATIVE(DVDConvertPathToEntrynum) {
    const char* path = guest_str(c->r[3]);
    c->r[3] = (uint32_t)path_to_entry(path);
    if (tracing()) fprintf(stderr, "dvd: %s -> %d\n", path, (int)c->r[3]);
}
PPC_NATIVE(DVDFastOpen) {
    load_fst();
    uint32_t e = c->r[3];
    c->r[3] = fill_file_info(e, c->r[4]);
    if (tracing() || !c->r[3]) fprintf(stderr, "dvd: open entry %u (%s) -> %u\n", e, e < fst_count ? entry_name(e) : "?", c->r[3]);
}
PPC_NATIVE(DVDOpen) {
    int32_t e = path_to_entry(guest_str(c->r[3]));
    if (tracing()) fprintf(stderr, "dvd: open %s -> %d\n", guest_str(c->r[3]), e);
    c->r[3] = e >= 0 && fill_file_info((uint32_t)e, c->r[4]);
}
PPC_NATIVE(DVDClose) { ppc_disc_now(c->r[3]); c->r[3] = 1; }
PPC_NATIVE(DVDChangeDir) {
    int32_t e = path_to_entry(guest_str(c->r[3]));
    c->r[3] = e >= 0 && is_dir((uint32_t)e);
    if (c->r[3]) current_dir = (uint32_t)e;
}
/* DVDGetCurrentDir(path, maxlen): "/" or "/dir/sub/"; cut at maxlen it answers 0, as the SDK */
PPC_NATIVE_LATE(DVDGetCurrentDir) {
    load_fst();
    char path[1024], *p = path + sizeof path - 1;
    *p = 0;
    *--p = '/';
    for (uint32_t d = current_dir; d; d = entry_offset(d)) {
        size_t n = strlen(entry_name(d));
        if ((size_t)(p - path) < n + 1) ppc_fatal(c, d, "directory path too long");
        p -= n;
        memcpy(p, entry_name(d), n);
        *--p = '/';
    }
    uint32_t len = (uint32_t)strlen(p), max = c->r[4], n = len < max ? len : max ? max - 1 : 0;
    char* out = (char*)ppc_host(c->r[3]);
    memcpy(out, p, n);
    if (max) out[n] = 0;
    c->r[3] = len < max;
}

/* DVDReadPrio(fileInfo, addr, length, offset, prio) */
PPC_NATIVE(DVDReadPrio) {
    uint32_t info = c->r[3];
    int32_t n = read_file(info, c->r[4], (int32_t)c->r[5], (int32_t)c->r[6]);
    long long due = n >= 0 ? drive(ld32(info + 0x10), (uint32_t)n) : 0;
    finish_block(info, n);
    if (due) st32(info + 0x0C, 1);
    extern void thread_disc_wait(PPCContext* c, LONGLONG due);
    thread_disc_wait(c, due);
    if (due) st32(info + 0x0C, 0);
    c->r[3] = (uint32_t)n;
}

/* DVDReadAsyncPrio(fileInfo, addr, length, offset, callback, prio): the data is there at once, the
   callback runs at the next waiting point, like the interrupt would. */
PPC_NATIVE(DVDReadAsyncPrio) {
    uint32_t info = c->r[3];
    int32_t n = read_file(info, c->r[4], (int32_t)c->r[5], (int32_t)c->r[6]);
    st32(info + 0x38, c->r[7]);
    read_ends(info, n, c->r[7], ld32(info + 0x10));
    c->r[3] = n >= 0;
}

/* DVDReadAbsAsyncPrio(block, addr, length, offset, callback, prio): Pokemon XD reads its archives by disc offset
   (translated, it went to the drive's registers and never finished: no file was ever read) */
static void read_abs(PPCContext* c) {
    uint32_t block = c->r[3], addr = c->r[4], len = c->r[5], off = c->r[6];
    if (tracing()) fprintf(stderr, "dvd: read abs %08X, %X bytes -> %08X\n", off, len, addr);
    int32_t n = disc_read(ppc_host(addr), off, len) ? (int32_t)len : -1;
    if (n > 0) { extern void note_flush(uint32_t a, uint32_t n); note_flush(addr, len); }
    st32(block + 0x10, off);
    st32(block + 0x14, len);
    st32(block + 0x18, addr);
    st32(block + 0x28, c->r[7]);
    read_ends(block, n, c->r[7], off);
    c->r[3] = 1;
}
PPC_NATIVE_LATE(DVDReadAbsAsyncPrio) { read_abs(c); }
PPC_NATIVE_LATE(DVDReadAbsAsyncForBS) { read_abs(c); }

/* DVDSeekAbsAsyncPrio(block, offset, callback, prio): the head is there at once, the callback gets 0 as on the console.
   Pac-Man World 3 seeks before each read and waits for it (translated, it stayed in the drive's queue for good) */
PPC_NATIVE_LATE(DVDSeekAbsAsyncPrio) {
    uint32_t block = c->r[3], cb = c->r[5];
    st32(block + 0x28, cb);
    if (console_mode) {
        read_ends(block, 0, cb, c->r[4]);
    } else {
        st32(block + 0x0C, 0); /* DVD_STATE_END */
        ppc_defer(cb, 0, block);
    }
    c->r[3] = 1;
}

/* DVDInquiryAsync(block, info, callback): the drive's 32-byte description (a retail drive's revision, device
   and date, as Dolphin answers); Super Monkey Ball asks for it at its title screen */
static void inquiry(uint32_t block, uint32_t info) {
    memset(ppc_host(info), 0, 0x20);
    st16(info, 2); st16(info + 2, 0x20); st32(info + 4, 0x20020402);
    st32(block + 0x0C, 0); st32(block + 0x20, 0x20);
}
PPC_NATIVE_LATE(DVDInquiryAsync) { inquiry(c->r[3], c->r[4]); ppc_defer(c->r[5], 0x20, c->r[3]); c->r[3] = 1; }
PPC_NATIVE_LATE(DVDInquiry) { inquiry(c->r[3], c->r[4]); c->r[3] = 0x20; }

PPC_NATIVE(DVDGetCommandBlockStatus) {
    static long long seen[2];
    extern int vi_in_retrace(void);
    uint32_t block = c->r[3];
    ppc_run_deferred(c);
    if (ld32(block + 0x0C) == 1 && !vi_in_retrace() && (c->msr & 0x8000)) ppc_poll_wait(c, seen); /* asked in a loop */
    c->r[3] = ld32(block + 0x0C);
}
/* also polled, through the game's own functions, by loops that wait for an interrupt (Melee's main loop until a pad
   sample comes: 100 ms each time, 20 img/s): after many calls with no wait between them, it waits for one */
PPC_NATIVE(DVDGetDriveStatus) {
    static long long seen[2];
    extern int vi_in_retrace(void);
    ppc_run_deferred(c);
    if (!vi_in_retrace() && (c->msr & 0x8000)) ppc_poll_wait(c, seen);
    c->r[3] = console_mode && ppc_disc_busy();
}
/* reads end at once, or here with the original console's drive: nothing is ever left to cancel */
PPC_NATIVE(DVDCancel) { ppc_disc_now(c->r[3]); c->r[3] = 0; }
PPC_NATIVE_LATE(DVDCancelAll) { ppc_disc_now(0); c->r[3] = 0; }
extern void g_DVDCancelAsync_orig(PPCContext* c), g_DVDCancelAllAsync_orig(PPCContext* c);
PPC_NATIVE_LATE(DVDCancelAsync) { ppc_disc_now(c->r[3]); g_DVDCancelAsync_orig(c); }
PPC_NATIVE_LATE(DVDCancelAllAsync) { ppc_disc_now(0); g_DVDCancelAllAsync_orig(c); }
PPC_NATIVE(DVDCheckDisk) { c->r[3] = 1; }
