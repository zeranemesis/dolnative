/* Native DVD library: files are read straight from the disc image through its FST. */
#include <ctype.h>
#include <stdlib.h>
#include "runtime.h"

static uint8_t* fst;        /* host copy, big-endian as on disc */
static uint32_t fst_count;  /* entries */
static const char* fst_names;

static uint32_t rd32(const uint8_t* p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static int is_dir(uint32_t i) { return fst[12 * i] != 0; }
static const char* entry_name(uint32_t i) { return fst_names + (rd32(fst + 12 * i) & 0xFFFFFF); }
static uint32_t entry_offset(uint32_t i) { return rd32(fst + 12 * i + 4); } /* file: disc offset; dir: parent */
static uint32_t entry_length(uint32_t i) { return rd32(fst + 12 * i + 8); } /* file: size; dir: next entry */

static void load_fst(void) {
    uint8_t hdr[0x430];
    if (fst || !disc_read(hdr, 0, sizeof hdr)) return;
    uint32_t off = rd32(hdr + 0x424), size = rd32(hdr + 0x428);
    fst = malloc(size);
    if (!disc_read(fst, off, size)) ppc_fatal(ppc_current, off, "cannot read the FST");
    fst_count = entry_length(0);
    fst_names = (const char*)fst + 12 * fst_count;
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
    if (*path == '/') { dir = 0; path++; }
    while (*path) {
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
    memset(ppc_host(info), 0, 0x3C);
    st32(info + 0x30, entry_offset(entry));
    st32(info + 0x34, entry_length(entry));
    return 1;
}

/* Copy [offset, offset+length) of the file into guest memory. Returns bytes read or -1. */
static int32_t read_file(uint32_t info, uint32_t addr, int32_t length, int32_t offset) {
    uint32_t start = ld32(info + 0x30), size = ld32(info + 0x34);
    if (offset < 0 || (uint32_t)offset > size) return -1;
    /* the SDK reads whole 32-byte blocks past the end of a file: allowed, it stays on the disc */
    if (length < 0 || !disc_read(ppc_host(addr), (uint64_t)start + (uint32_t)offset, (uint32_t)length)) return -1;
    return length;
}

static void finish_block(uint32_t block, int32_t result) {
    st32(block + 0x0C, 0);              /* DVD_STATE_END */
    st32(block + 0x20, (uint32_t)result); /* transferredSize */
}

PPC_NATIVE(DVDInit) { (void)c; load_fst(); }
static int trace = -1;
static int tracing(void) { if (trace < 0) trace = getenv("DOLN_TRACE_DVD") != NULL; return trace; }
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
PPC_NATIVE(DVDClose) { c->r[3] = 1; }
PPC_NATIVE(DVDChangeDir) {
    int32_t e = path_to_entry(guest_str(c->r[3]));
    c->r[3] = e >= 0 && is_dir((uint32_t)e);
    if (c->r[3]) current_dir = (uint32_t)e;
}

/* DVDReadPrio(fileInfo, addr, length, offset, prio) */
PPC_NATIVE(DVDReadPrio) {
    int32_t n = read_file(c->r[3], c->r[4], (int32_t)c->r[5], (int32_t)c->r[6]);
    finish_block(c->r[3], n);
    c->r[3] = (uint32_t)n;
}

/* DVDReadAsyncPrio(fileInfo, addr, length, offset, callback, prio): the data is there at once, the
   callback runs at the next waiting point, like the interrupt would. */
PPC_NATIVE(DVDReadAsyncPrio) {
    uint32_t info = c->r[3];
    int32_t n = read_file(info, c->r[4], (int32_t)c->r[5], (int32_t)c->r[6]);
    st32(info + 0x38, c->r[7]);
    finish_block(info, n);
    ppc_defer(c->r[7], (uint32_t)n, info);
    c->r[3] = n >= 0;
}

PPC_NATIVE(DVDGetCommandBlockStatus) { ppc_run_deferred(c); c->r[3] = ld32(c->r[3] + 0x0C); }
PPC_NATIVE(DVDGetDriveStatus) { ppc_run_deferred(c); c->r[3] = 0; }
PPC_NATIVE(DVDCancel) { c->r[3] = 0; }
PPC_NATIVE(DVDCheckDisk) { c->r[3] = 1; }
