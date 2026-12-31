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
/* TLUT objects have no room for a tag (12 bytes, all read by a game's own GX code: Pokemon XD loads its palettes
   with BP registers from them): they keep the SDK's layout and are found by address, checked against the words
   written there */
#define TAG_TLUT 0

typedef struct { uint32_t guest; void* host; uint32_t w0, w1; } Twin;
typedef struct { Twin* v; uint32_t* htab; uint32_t n, cap, hmask; size_t size; uint32_t tag; } TwinPool;
static TwinPool tex_pool = {0, 0, 0, 0, 0, sizeof(GXTexObj), TAG_TEX};
static TwinPool tlut_pool = {0, 0, 0, 0, 0, sizeof(GXTlutObj), TAG_TLUT};

static void twin_rehash(TwinPool* p, uint32_t hcap) {
    free(p->htab);
    p->htab = malloc(hcap * sizeof *p->htab);
    memset(p->htab, 0xFF, hcap * sizeof *p->htab);
    p->hmask = hcap - 1;
    for (uint32_t i = 0; i < p->n; i++) {
        uint32_t s = (p->v[i].guest * 2654435761u >> 16) & p->hmask;
        while (p->htab[s] != UINT32_MAX) s = (s + 1) & p->hmask;
        p->htab[s] = i;
    }
}

/* Init: one twin per guest address (reused when the game re-inits the same object). */
static void* twin_init(TwinPool* p, uint32_t guest) {
    uint32_t i = p->tag && ld32(guest) == p->tag ? ld32(guest + 4) : UINT32_MAX;
    if (i >= p->n || p->v[i].guest != guest) {
        i = UINT32_MAX;
        if (p->htab) {
            for (uint32_t s = (guest * 2654435761u >> 16) & p->hmask;; s = (s + 1) & p->hmask) {
                uint32_t k = p->htab[s];
                if (k == UINT32_MAX) break;
                if (p->v[k].guest == guest) { i = k; break; }
            }
        }
    }
    if (i == UINT32_MAX) {
        if (p->n == p->cap) {
            p->cap = p->cap ? p->cap * 2 : 1024;
            p->v = realloc(p->v, p->cap * sizeof *p->v);
        }
        if (!p->htab || p->n * 2 >= p->hmask + 1) twin_rehash(p, p->htab ? (p->hmask + 1) * 2 : 2048);
        i = p->n++;
        p->v[i].guest = guest;
        p->v[i].host = calloc(1, p->size);
        uint32_t s = (guest * 2654435761u >> 16) & p->hmask;
        while (p->htab[s] != UINT32_MAX) s = (s + 1) & p->hmask;
        p->htab[s] = i;
    }
    if (p->tag) {
        st32(guest, p->tag);
        st32(guest + 4, i);
    }
    return p->v[i].host;
}
static Twin* twin_find(TwinPool* p, uint32_t guest) {
    if (p->htab)
        for (uint32_t s = (guest * 2654435761u >> 16) & p->hmask;; s = (s + 1) & p->hmask) {
            uint32_t k = p->htab[s];
            if (k == UINT32_MAX) break;
            if (p->v[k].guest == guest) return &p->v[k];
        }
    return NULL;
}
void gx_canon_tex(GXTexObj* obj, uint32_t image, uint32_t w, uint32_t h, uint32_t fmt, uint32_t mip);
/* A GXTexObj in the SDK's own layout (Harvest Moon keeps them ready-made in its files, copied word by word):
   mode0 wrap, filter and bias, mode1 first and last level, image0 width-1/height-1/format, image3 address >> 5, fmt at 0x14, tlut name at 0x18, mipmap flag 0x1F */
static void* tex_from_sdk(uint32_t guest) {
    uint32_t ours = ld32(guest) == TAG_TEX, mode0 = ours ? 0 : ld32(guest), mode1 = ours ? 0 : ld32(guest + 4); /* our tag left there: clamp */
    uint32_t image0 = ld32(guest + 8), addr = 0x80000000u | (ld32(guest + 12) & 0x1FFFFFu) << 5;
    uint32_t w = (image0 & 0x3FF) + 1, h = (image0 >> 10 & 0x3FF) + 1, fmt = ld32(guest + 0x14), tlut = ld32(guest + 0x18);
    uint32_t mip = ld8(guest + 0x1F) & 1;
    GXTexObj* t = twin_init(&tex_pool, guest);
    if (fmt >= GX_TF_C4 && fmt <= GX_TF_C14X2)
        GXInitTexObjCI(t, ppc_host(addr), w, h, (GXCITexFmt)fmt, (GXTexWrapMode)(mode0 & 3), (GXTexWrapMode)(mode0 >> 2 & 3), mip, tlut);
    else GXInitTexObj(t, ppc_host(addr), w, h, (GXTexFmt)fmt, (GXTexWrapMode)(mode0 & 3), (GXTexWrapMode)(mode0 >> 2 & 3), mip);
    /* the filter and the levels it says: past the last one, Soulcalibur II's floor showed the next texture's bytes */
    if (mode0 | mode1) ((uint32_t*)t)[0] = mode0 & 0xFFFFFF, ((uint32_t*)t)[1] = mode1 & 0xFFFFFF;
    gx_canon_tex(t, addr, w, h, fmt, mip);
    Twin* tw = twin_find(&tex_pool, guest);
    tw->w0 = ld32(guest + 8), tw->w1 = ld32(guest + 12);
    return t;
}
/* the SDK's words of a GXTexObj made by the game's own code (from its files) */
static int sdk_tex(uint32_t guest) {
    return ld32(guest + 12) && ld32(guest + 0x14) <= GX_TF_CMPR && 0x477Fu >> ld32(guest + 0x14) & 1
        && (ld32(guest + 8) >> 20 & 0xF) == (ld32(guest + 0x14) & 0xF);
}
/* Use: the tag travels with copies of the object, so a struct copy still finds its twin. */
static void* tlut_from_sdk(uint32_t guest);
static void* twin_get(TwinPool* p, uint32_t guest) {
    if (!p->tag) { /* a TLUT: the one made for these words at this address, else one made from them */
        Twin* t = twin_find(p, guest);
        return t && t->w0 == ld32(guest) && t->w1 == ld32(guest + 4) ? t->host : tlut_from_sdk(guest);
    }
    uint32_t i = ld32(guest + 4);
    if (ld32(guest) != p->tag || i >= p->n) { /* never initialized: the console's GPU takes the zeroes; here a blank object */
        if (p == &tex_pool && sdk_tex(guest)) return tex_from_sdk(guest); /* built in the game's files */
        static int said;
        if (said++ < 8) fprintf(stderr, "dolnative: GX object 0x%08X used before init (lr 0x%08X)\n", guest, ppc_current->lr);
        return twin_init(p, guest);
    }
    /* the tag of an object inited here, but the SDK's words written over it by the game since (Harvest Moon copies
       its font's object from its files where an older texture was inited: its text came out as bars) */
    const Twin* w = &p->v[i];
    if (p == &tex_pool && (w->w0 | w->w1) && (ld32(guest + 8) != w->w0 || ld32(guest + 12) != w->w1) && sdk_tex(guest))
        return tex_from_sdk(guest);
    return p->v[i].host;
}

static void* host_or_null(uint32_t a) { return a ? ppc_host(a) : NULL; }

/* ---- one texture per content, not per init
   Aurora gives every GXInitTexObj a new id and caches the GPU texture by id, but the console's games
   init their (often stack) texture objects before every draw: left alone, each draw makes a texture that
   is never freed. So an init whose image (address, size, format and bytes) is already known takes the
   id of the first one, and Aurora finds its texture; when the bytes at an address change (a movie frame),
   the old texture is destroyed.
   Field offsets of Aurora's GXTexObj_/GXTlutObj_ (lib/gfx/texture.hpp), for this Aurora version. */
#define TEXOBJ_ID 48
#define TEXOBJ_VERSION 52

static uint64_t hash_bytes(const uint8_t* p, size_t n) {
    uint64_t h0 = 0x9E3779B97F4A7C15ull ^ n;
    uint64_t h1 = 0xBF58476D1CE4E5B9ull, h2 = 0x94D049BB133111EBull, h3 = 0xFF51AFD7ED558CCDull;
    size_t i = 0;
    for (; i + 32 <= n; i += 32) {
        uint64_t v0, v1, v2, v3;
        memcpy(&v0, p + i, 8);
        memcpy(&v1, p + i + 8, 8);
        memcpy(&v2, p + i + 16, 8);
        memcpy(&v3, p + i + 24, 8);
        h0 = (h0 ^ v0) * 0xFF51AFD7ED558CCDull;
        h1 = (h1 ^ v1) * 0xC4CEB9FE1A85EC53ull;
        h2 = (h2 ^ v2) * 0x9E3779B97F4A7C15ull;
        h3 = (h3 ^ v3) * 0xBF58476D1CE4E5B9ull;
    }
    uint64_t h = h0 ^ (h1 << 1 | h1 >> 63) ^ (h2 << 7 | h2 >> 57) ^ (h3 << 13 | h3 >> 51);
    for (; i + 8 <= n; i += 8) {
        uint64_t v;
        memcpy(&v, p + i, 8);
        h = (h ^ v) * 0xFF51AFD7ED558CCDull;
        h ^= h >> 32;
    }
    for (; i < n; i++) h = (h ^ p[i]) * 0x100000001B3ull;
    h ^= h >> 33;
    h *= 0xFF51AFD7ED558CCDull;
    h ^= h >> 33;
    return h;
}

typedef struct { uint64_t key, hash; uint32_t id, version, frame; } Canon;
static Canon canon[1 << 16];

static uint32_t* field(void* obj, int off) { return (uint32_t*)((uint8_t*)obj + off); }

/* key: what identifies an image apart from its bytes */
static void canonicalize(void* obj, uint64_t key, const uint8_t* bytes, size_t size, int id_off, int ver_off,
                         void (*destroy)(void*), size_t obj_size) {
    extern uint32_t vi_retrace_count(void);
    static int off = -1;
    if (off < 0) off = getenv("DOLN_NO_CANON") != NULL;
    if (!bytes || off) return;
    uint32_t cur_frame = vi_retrace_count() + 1;
    uint32_t slot = (uint32_t)(key * 0x9E3779B97F4A7C15ull >> 48);
    int empty_slot = -1;
    for (int probe = 0; probe < 64; probe++, slot = (slot + 1) & 0xFFFF) {
        Canon* e = &canon[slot];
        if (!e->key) { empty_slot = (int)slot; break; }
        if (e->key != key) continue;
        if (e->frame == cur_frame && size > 512) {
            *field(obj, id_off) = e->id;      /* already verified this frame: skip hashing */
            *field(obj, ver_off) = e->version;
            return;
        }
        uint64_t hash = hash_bytes(bytes, size);
        e->frame = cur_frame;
        if (e->hash == hash) {
            *field(obj, id_off) = e->id;      /* same image: Aurora's cached texture */
            *field(obj, ver_off) = e->version;
            return;
        }
        uint8_t old[128];                     /* same place, new bytes: free the old texture */
        memcpy(old, obj, obj_size);
        *field(old, id_off) = e->id;
        destroy(old);
        e->hash = hash;
        e->id = *field(obj, id_off);
        e->version = *field(obj, ver_off);
        return;
    }
    if (empty_slot >= 0) {
        Canon* e = &canon[empty_slot];
        e->key = key;
        e->hash = hash_bytes(bytes, size);
        e->id = *field(obj, id_off);
        e->version = *field(obj, ver_off);
        e->frame = cur_frame;
    }
}

static void destroy_tex(void* o) { GXDestroyTexObj((GXTexObj*)o); }

/* The console copies a palette when it is loaded; the game may then reuse its memory at once (Billy Hatcher reads all of
   its palettes into one buffer: every texture took the last one's colours). So one copy is kept for each content at an
   address, and Aurora is given that: 256 colours at least, as it reads for GX_TF_C8 whatever the count (Space Raiders). */
typedef struct Palette {
    struct Palette* next;
    uint64_t hash;
    uint32_t lut, fmt, n, used;
    size_t size;
    GXTlutObj obj;
    uint8_t bytes[];
} Palette;
static Palette* palettes[4096];
static Palette* palette_at[1024]; /* by the name it was last loaded under */
static size_t palette_bytes, palette_limit = 1 << 20;

GXTlutObj* gx_palette(uint32_t lut, uint32_t fmt, uint32_t n, uint32_t name) {
    extern uint32_t vi_retrace_count(void);
    uint32_t left = 0x01800000 - (lut & 0x01FFFFFF);
    if (!n || left > 0x01800000 || 2 * n > left || name >= 1024) return NULL;
    const uint8_t* bytes = ppc_host(lut);
    uint64_t hash = (hash_bytes(bytes, 2 * n) ^ lut) * 0x9E3779B97F4A7C15ull;
    uint32_t now = vi_retrace_count();
    Palette* p = palettes[hash >> 52];
    while (p && (p->hash != hash || p->lut != lut || p->n != n || p->fmt != fmt)) p = p->next;
    if (!p) {
        const int full = palette_bytes > palette_limit;
        for (int i = 0; full && i < 4096; i++) /* animated palettes: those of 5 s ago go */
            for (Palette** at = &palettes[i]; *at;) {
                Palette* old = *at;
                int loaded = now - old->used < 250;
                for (int k = 0; !loaded && k < 1024; k++) loaded = palette_at[k] == old;
                if (loaded) { at = &old->next; continue; }
                *at = old->next;
                palette_bytes -= old->size;
                GXDestroyTlutObj(&old->obj);
                free(old);
            }
        if (full) palette_limit = palette_bytes + (1 << 18) > 1 << 20 ? palette_bytes + (1 << 18) : 1 << 20; /* the next sweep, a small one: 25000 at once took 37 ms */
        size_t colours = 2 * (n < 256 ? 256 : n), size = sizeof *p + colours;
        p = calloc(1, size);
        if (!p) return NULL;
        palette_bytes += p->size = size;
        p->hash = hash, p->lut = lut, p->fmt = fmt, p->n = n;
        memcpy(p->bytes, bytes, colours < left ? colours : left);
        GXInitTlutObj(&p->obj, p->bytes, (GXTlutFmt)fmt, (u16)n);
        p->next = palettes[hash >> 52], palettes[hash >> 52] = p;
    }
    p->used = now;
    return &(palette_at[name] = p)->obj;
}

/* Destinations of GXCopyTex: their pixels exist only on the GPU (Aurora finds the copy by its address), so the
   guest bytes there say nothing about the texture and must not pick a cached one. */
#define COPIES 512 /* Paper Mario's arena keeps a copy of each spectator */
static uint32_t copy_dst[COPIES];
static void note_copy_dst(uint32_t a) {
    a &= 0x01FFFFFF;
    for (int i = 0; i < COPIES; i++) {
        if (copy_dst[i] == a) return;
        if (!copy_dst[i]) { copy_dst[i] = a; return; }
    }
    memmove(copy_dst, copy_dst + 1, sizeof copy_dst - sizeof copy_dst[0]); /* forget the oldest */
    copy_dst[COPIES - 1] = a;
}
static int is_copy_dst(uint32_t a) {
    a &= 0x01FFFFFF;
    for (int i = 0; i < COPIES && copy_dst[i]; i++)
        if (copy_dst[i] == a) return 1;
    return 0;
}
/* A copy written back to the game's memory (Aurora's copy to RAM) that the game then changed is drawn from those
   bytes, as on the console, and no longer from the GPU copy */
extern int aurora_copy_ram_modified(const void* dest);
extern void aurora_forget_ram_copy(const void* dest);
extern void GXDestroyCopyTex(void* dest);
/* What the memory of each destination held at its copy: once it holds something else and a texture of another size is
   made there, the game freed it and loaded that texture (Resident Evil's inventory drew a capture of the screen). */
static struct { uint32_t a, w, h; uint64_t sum; } copy_mem[64];
static uint32_t copy_w, copy_h;
void note_copy_size(uint32_t w, uint32_t h) { copy_w = w, copy_h = h; }
static uint64_t copy_sum(uint32_t a, uint32_t w, uint32_t h) { /* 4 bits a pixel at least */
    uint32_t n = w * h / 2;
    if (n < 64 || a + n > 0x01800000) return 0;
    uint64_t sum = 1, v;
    for (uint32_t i = 0; i < 64; i++) {
        memcpy(&v, ppc_host(0x80000000u | a) + ((uint64_t)(n - 8) * i / 63 & ~7u), 8);
        sum = (sum ^ v) * 0x9E3779B97F4A7C15ull;
        sum ^= sum >> 29;
    }
    return sum;
}
static void note_copy_mem(uint32_t a) {
    static int next;
    a &= 0x01FFFFFF;
    int s = -1;
    for (int i = 0; i < 64; i++) if (copy_mem[i].a == a) s = i;
    if (s < 0) s = next++ & 63;
    copy_mem[s].a = a, copy_mem[s].w = copy_w, copy_mem[s].h = copy_h, copy_mem[s].sum = copy_sum(a, copy_w, copy_h);
}
static int copy_overwritten(uint32_t a, uint32_t w, uint32_t h) {
    a &= 0x01FFFFFF;
    for (int i = 0; i < 64; i++)
        if (copy_mem[i].a == a && copy_mem[i].sum && (copy_mem[i].w != w || copy_mem[i].h != h)
            && copy_sum(a, copy_mem[i].w, copy_mem[i].h) != copy_mem[i].sum) {
            copy_mem[i].a = 0;
            return 1;
        }
    return 0;
}
static int copy_changed_by_game(uint32_t image, uint32_t w, uint32_t h) {
    if (!aurora_copy_ram_modified(ppc_host(image)) && !copy_overwritten(image, w, h)) return 0;
    GXDestroyCopyTex(ppc_host(image));
    aurora_forget_ram_copy(ppc_host(image));
    uint32_t a = image & 0x01FFFFFF;
    for (int i = 0; i < COPIES; i++)
        if (copy_dst[i] == a) {
            memmove(copy_dst + i, copy_dst + i + 1, (COPIES - 1 - i) * sizeof copy_dst[0]);
            copy_dst[COPIES - 1] = 0;
            break;
        }
    return 1;
}

/* a new game module: the copies of the previous one are gone, their memory may now hold its textures (Pushy
   Penguins' copies then drew over the next minigames' digits) */
extern void GXDestroyPartCopies(void);
extern int GXHasCopyTex(const void* dest);
void gx_forget_part_copies(void) {
    GXDestroyPartCopies();
    int n = 0;
    for (int i = 0; i < COPIES && copy_dst[i]; i++)
        if (GXHasCopyTex(ppc_host(copy_dst[i] | 0x80000000u))) copy_dst[n++] = copy_dst[i];
    memset(copy_dst + n, 0, (COPIES - n) * sizeof copy_dst[0]);
}

void gx_canon_tex(GXTexObj* obj, uint32_t image, uint32_t w, uint32_t h, uint32_t fmt, uint32_t mip) {
    /* not only the 64 last destinations: Pushy Penguins bakes ~190 copies before drawing any */
    if (!image || !copy_changed_by_game(image, w, h) && is_copy_dst(image)) return;
    static int trace = -1;
    if (trace < 0) trace = getenv("DOLN_TRACE_TEX") != NULL;
    if (trace && w * h >= 64 * 64) {
        uint32_t nz = 0, n = w * h < 0x40000 ? w * h : 0x40000;
        for (uint32_t i = 0; i < n; i++) nz += ld8(image + i) != 0;
        fprintf(stderr, "tex: %08X %ux%u fmt %u mip %u nonzero %u/%u\n", image, w, h, fmt, mip, nz, n);
    }
    uint32_t lods = 1;
    if (mip) for (uint32_t m = w > h ? w : h; m > 1; m >>= 1) lods++;
    size_t size = GXGetTexBufferSize((u16)w, (u16)h, fmt, (GXBool)mip, (u8)lods);
    uint32_t phys = image & 0x01FFFFFF;
    if (phys >= 0x01800000) return;
    if (size > 0x01800000 - phys) size = 0x01800000 - phys;
    uint64_t key = (uint64_t)image << 32 ^ (uint64_t)w << 20 ^ (uint64_t)h << 8 ^ fmt << 1 ^ mip;
    canonicalize(obj, key, ppc_host(image), size, TEXOBJ_ID, TEXOBJ_VERSION, destroy_tex, sizeof(GXTexObj));
}

/* The words of the SDK's layout the tag leaves free (image0, image3, fmt, mipmap flag), for a game whose own GX code
   reads them to set the registers itself (Pokemon XD: its text and logos came out blank) */
static void sdk_words(uint32_t guest, const GXTexObj* t, uint32_t image, uint32_t fmt, uint32_t mip) {
    st32(guest + 8, ((const uint32_t*)t)[2] & 0xFFFFFF);
    st32(guest + 12, (image & 0x1FFFFFFF) >> 5);
    st32(guest + 0x14, fmt);
    st8(guest + 0x1F, (uint8_t)(mip != 0));
    /* loadCnt (32-byte tiles, every level) and loadFmt, as the SDK's GXInitTexObj: what a game's own
       GXPreLoadEntireTexture copies to TMEM (Harvest Moon's font) */
    static const uint8_t shift[16][2] = {{3, 3}, {3, 2}, {3, 2}, {2, 2}, {2, 2}, {2, 2}, {2, 2}, {0, 0},
                                         {3, 3}, {3, 2}, {2, 2}, {0, 0}, {0, 0}, {0, 0}, {3, 3}, {0, 0}};
    static const uint8_t load_fmt[16] = {1, 2, 2, 2, 2, 2, 3, 0, 1, 2, 2, 0, 0, 0, 0, 0};
    uint32_t tw = (((const uint32_t*)t)[2] & 0x3FF) + 1, th = (((const uint32_t*)t)[2] >> 10 & 0x3FF) + 1, n = 0;
    for (;;) {
        n += ((tw + (1u << shift[fmt & 15][0]) - 1) >> shift[fmt & 15][0]) * ((th + (1u << shift[fmt & 15][1]) - 1) >> shift[fmt & 15][1]);
        if (!mip || (tw == 1 && th == 1)) break;
        tw = tw > 1 ? tw / 2 : 1, th = th > 1 ? th / 2 : 1;
    }
    st16(guest + 0x1C, (uint16_t)(n & 0x7FFF));
    st8(guest + 0x1E, load_fmt[fmt & 15]);
    Twin* w = twin_find(&tex_pool, guest);
    w->w0 = ld32(guest + 8), w->w1 = ld32(guest + 12);
}
/* GXInitTexObj(obj, image, w, h, fmt, wrap_s, wrap_t, mipmap) */
PPC_NATIVE(GXInitTexObj) {
    GXTexObj* t = twin_init(&tex_pool, c->r[3]);
    GXInitTexObj(t, host_or_null(c->r[4]), (u16)c->r[5], (u16)c->r[6],
                 (GXTexFmt)c->r[7], (GXTexWrapMode)c->r[8], (GXTexWrapMode)c->r[9], (GXBool)c->r[10]);
    gx_canon_tex(t, c->r[4], c->r[5] & 0xFFFF, c->r[6] & 0xFFFF, c->r[7], c->r[10] & 0xFF);
    sdk_words(c->r[3], t, c->r[4], c->r[7], c->r[10] & 0xFF);
}
/* GXInitTexObjCI(obj, image, w, h, fmt, wrap_s, wrap_t, mipmap, tlut_name): the 9th argument is on the stack */
PPC_NATIVE(GXInitTexObjCI) {
    GXTexObj* t = twin_init(&tex_pool, c->r[3]);
    GXInitTexObjCI(t, host_or_null(c->r[4]), (u16)c->r[5], (u16)c->r[6],
                   (GXCITexFmt)c->r[7], (GXTexWrapMode)c->r[8], (GXTexWrapMode)c->r[9], (GXBool)c->r[10],
                   ld32(c->r[1] + 8));
    gx_canon_tex(t, c->r[4], c->r[5] & 0xFFFF, c->r[6] & 0xFFFF, c->r[7], c->r[10] & 0xFF);
    sdk_words(c->r[3], t, c->r[4], c->r[7], c->r[10] & 0xFF);
    st32(c->r[3] + 0x18, ld32(c->r[1] + 8));
}
/* GXInitTexObjLOD(obj, min, mag, min_lod, max_lod, lod_bias, bias_clamp, edge_lod, aniso) */
PPC_NATIVE(GXInitTexObjLOD) {
    GXInitTexObjLOD(twin_get(&tex_pool, c->r[3]), (GXTexFilter)c->r[4], (GXTexFilter)c->r[5], (f32)c->f[1].d,
                    (f32)c->f[2].d, (f32)c->f[3].d, (GXBool)c->r[6], (GXBool)c->r[7], (GXAnisotropy)c->r[8]);
}
PPC_NATIVE(GXInitTexObjFilter) {
    GXInitTexObjFilter(twin_get(&tex_pool, c->r[3]), (GXTexFilter)c->r[4], (GXTexFilter)c->r[5]);
}
PPC_NATIVE(GXInitTexObjWrapMode) {
    GXInitTexObjWrapMode(twin_get(&tex_pool, c->r[3]), (GXTexWrapMode)c->r[4], (GXTexWrapMode)c->r[5]);
}
PPC_NATIVE(GXInitTexObjTlut) {
    GXInitTexObjTlut(twin_get(&tex_pool, c->r[3]), c->r[4]);
    st32(c->r[3] + 0x18, c->r[4]);
}
PPC_NATIVE(GXInitTexObjData) {
    GXInitTexObjData(twin_get(&tex_pool, c->r[3]), host_or_null(c->r[4]));
    st32(c->r[3] + 12, (c->r[4] & 0x1FFFFFFF) >> 5);
    if (ld32(c->r[3]) == tex_pool.tag && ld32(c->r[3] + 4) < tex_pool.n) tex_pool.v[ld32(c->r[3] + 4)].w1 = ld32(c->r[3] + 12);
}

PPC_NATIVE(GXGetTexObjFmt) {
    if (ld32(c->r[3]) != tex_pool.tag) { c->r[3] = ld32(c->r[3] + 0x14); return; } /* inited by the game's own GX code (MPT): the SDK's layout */
    c->r[3] = GXGetTexObjFmt(twin_get(&tex_pool, c->r[3]));
}
/* Textures rewritten in place: Aurora converts a texture object once, but a game may write new texels and flush
   them with DCFlushRange, then draw the same object again (MP5 Bus Buffer's dirt, redrawn every frame). The
   flushes are kept, and a texture loaded over a newer one than it has seen is evicted, keeping its id, so it is
   converted again from the bytes now there. */
extern const void* GXGetTexObjDataRange(const GXTexObj* obj, u32* size);
#include "texture_flush.h"
static Flush flushes[FLUSHES];
static uint32_t flush_gen;
static struct { uint32_t id, gen; } tex_seen[4096];

void note_flush(uint32_t a, uint32_t n) { /* or a DMA into memory (natives_ar.c, natives_dvd.c) */
    if (!n || (a & 0x01FFFFFF) >= 0x01800000) return;
    Flush* f = &flushes[flush_gen % FLUSHES];
    f->p = ppc_host(a);
    f->n = n;
    f->gen = ++flush_gen;
    extern void aurora_memory_written(const void* p, uint32_t n);
    aurora_memory_written(f->p, n);
}
PPC_NATIVE(DCFlushRange) { note_flush(c->r[3], c->r[4]); }
PPC_NATIVE(DCFlushRangeNoSync) { note_flush(c->r[3], c->r[4]); }
PPC_NATIVE(DCStoreRange) { note_flush(c->r[3], c->r[4]); }
PPC_NATIVE(DCStoreRangeNoSync) { note_flush(c->r[3], c->r[4]); }
PPC_NATIVE_LATE(DCInvalidateRange) { (void)c; } /* no cache here; what a DMA wrote is noted by the DMA */

/* A picture written without a flush this sees (Sonic Adventure's videos, dcbf in a loop of their own): 8 bytes
   in 32 of a large texture (one per tile of 8 bits), once per retrace */
static int big_changed(uint32_t id, const uint8_t* d, uint32_t size) {
    extern uint32_t vi_retrace_count(void);
    static struct { uint32_t id, at; uint64_t sum; } seen[64];
    if (size < 0x20000) return 0;
    int s = id & 63, first = seen[s].id != id;
    if (!first && seen[s].at == vi_retrace_count()) return 0;
    uint64_t sum = 0, v;
    for (uint32_t i = 0; i + 8 <= size; i += 32) {
        memcpy(&v, d + i, 8);
        sum = (sum ^ v) * 0x9E3779B97F4A7C15ull;
        sum ^= sum >> 29;
    }
    int changed = !first && seen[s].sum != sum;
    seen[s].id = id, seen[s].at = vi_retrace_count(), seen[s].sum = sum;
    return changed;
}
static GXTexObj* tex_fresh(GXTexObj* t) {
    uint32_t id = *field(t, TEXOBJ_ID), size;
    if (!id) return t;
    const uint8_t* d = GXGetTexObjDataRange(t, &size);
    if (!d) return t;
    uint32_t slot = id & 4095, seen = tex_seen[slot].id == id ? tex_seen[slot].gen : 0;
#ifdef DOLN_FAST_FLUSH
    int changed = big_changed(id, d, size) || texture_flushed(flushes, flush_gen, seen, d, size);
#else
    uint32_t hit = 0;
    if (big_changed(id, d, size)) hit = seen = 1;
    /* f->gen is 1 for flushes[0]: from the oldest kept that this texture has not seen */
    for (uint32_t g = flush_gen - seen > FLUSHES ? flush_gen - FLUSHES : seen; g < flush_gen; g++) {
        const Flush* f = &flushes[g % FLUSHES];
        if (f->gen > seen && f->gen > hit && f->p < d + size && d < f->p + f->n) hit = f->gen;
    }
    int changed = hit && seen;
#endif
    tex_seen[slot].id = id;
    tex_seen[slot].gen = flush_gen;
    if (changed) {
        GXDestroyTexObj(t);
        *field(t, TEXOBJ_ID) = id;
        ++*field(t, TEXOBJ_ID + 4); /* and its version: the last one bound may be this very texture */
    }
    return t;
}
static void load_tex(uint32_t obj, uint32_t map) {
    GXTexObj* t = twin_get(&tex_pool, obj);
    /* the palette the game's own object names: GXInitTexObjTlut, one store, is easily taken for another function */
    if (GXGetTexObjFmt(t) >= GX_TF_C4 && GXGetTexObjFmt(t) <= GX_TF_C14X2 && ld32(obj + 0x18) != GXGetTexObjTlut(t))
        GXInitTexObjTlut(t, ld32(obj + 0x18));
    if (*field(t, TEXOBJ_ID)) GXLoadTexObj(tex_fresh(t), (GXTexMapID)map); /* no id: a blank one, nothing to load */
}
PPC_NATIVE(GXLoadTexObj) {
    load_tex(c->r[3], c->r[4]);
}
/* GXLoadTexObjPreLoaded(obj, region, id): regions are a TMEM detail Aurora does not have */
/* ---- TMEM preloads (a game's own GXPreLoadEntireTexture: BP 0x60 address, 0x61 TMEM, 0x63 count and type): the
   console keeps what was copied while the game reuses the memory (Harvest Moon's font), so a copy is kept here,
   by TMEM address, and a texture loaded with a preloaded region (GXLoadTexObjPreLoaded) is made from it. */
typedef struct { uint8_t* data; uint32_t tmem, size, gen, key; int copy; GXTexObj obj; } Preload;
static Preload preloads[256]; /* TMEM is 1 MB: overlapping copies are dropped, so few stay */
static uint32_t preload_gen, pl_addr, pl_even;
void GXMoveCopyTex(void* dest, const void* src);
static void preload_drop_copy(Preload* p) {
    if (p->copy) GXDestroyCopyTex(p->data);
    p->copy = 0;
}
static void tmem_load(uint32_t mode) {
    uint32_t count = mode & 0x7FFF, size = count * ((mode >> 15 & 3) == 3 ? 64 : 32);
    uint32_t phys = (pl_addr & 0x1FFFFF) << 5, tmem = (pl_even & 0x7FFF) << 5;
    if (!count || phys >= 0x01800000) return;
    if (size > 0x01800000 - phys) size = 0x01800000 - phys;
    Preload* p = NULL;
    Preload* old = &preloads[0];
    for (int i = 0; i < 256; i++) {
        Preload* q = &preloads[i];
        if (!q->data) { if (!p) p = q; continue; }
        if (q->gen < old->gen) old = q;
        if (q->tmem == tmem) p = q;
        else if (q->tmem < tmem + size && tmem < q->tmem + q->size) { preload_drop_copy(q); free(q->data); q->data = NULL; if (q->key) GXDestroyTexObj(&q->obj); q->key = 0; }
    }
    if (!p) p = old;
    preload_drop_copy(p);
    p->data = realloc(p->data, size);
    memcpy(p->data, ppc_host(0x80000000u | phys), size);
    p->tmem = tmem, p->size = size, p->gen = ++preload_gen;
    if (is_copy_dst(phys)) { /* a copy, whose pixels are only on the GPU (the crowd of Paper Mario's arena) */
        GXMoveCopyTex(p->data, ppc_host(0x80000000u | phys));
        p->copy = 1;
    }
}
PPC_NATIVE(GXLoadTexObjPreLoaded) {
    uint32_t image1 = ld32(c->r[4]), tmem = (image1 & 0x7FFF) << 5;
    for (int i = 0; image1 >> 21 & 1 && i < 256; i++) {
        Preload* p = &preloads[i];
        if (!p->data || p->tmem != tmem) continue;
        GXTexObj* t = twin_get(&tex_pool, c->r[3]);
        uint32_t w = GXGetTexObjWidth(t), h = GXGetTexObjHeight(t), fmt = GXGetTexObjFmt(t), mip = GXGetTexObjMipMap(t);
        if (fmt >= GX_TF_C4 && fmt <= GX_TF_C14X2) break; /* shortcut: palette textures still read memory */
        if (GXGetTexBufferSize((u16)w, (u16)h, fmt, (GXBool)mip, mip ? 10 : 0) > p->size) break;
        uint32_t key = p->gen * 2654435761u ^ w << 20 ^ h << 8 ^ fmt << 1 ^ mip | 1;
        if (p->key != key) {
            if (p->key) GXDestroyTexObj(&p->obj);
            GXInitTexObj(&p->obj, p->data, (u16)w, (u16)h, (GXTexFmt)fmt, GX_CLAMP, GX_CLAMP, (GXBool)mip);
            p->key = key;
        }
        memcpy(&p->obj, t, 8); /* the game's wrap, filters and LOD (Aurora's mode0, mode1) */
        GXLoadTexObj(&p->obj, (GXTexMapID)c->r[5]);
        return;
    }
    load_tex(c->r[3], c->r[5]);
}

/* GXInitTlutObj(obj, lut, fmt, n_entries) */
/* the SDK's GXTlutObj: format << 10, 0x64 << 24 | physical address >> 5, number of entries */
static GXTlutObj* tlut_init(uint32_t guest, uint32_t lut, uint32_t fmt, uint32_t n) {
    GXTlutObj* t = twin_init(&tlut_pool, guest);
    GXInitTlutObj(t, host_or_null(lut), (GXTlutFmt)fmt, (u16)n);
    st32(guest, (fmt & 3) << 10);
    st32(guest + 4, 0x64000000u | (lut & 0x3FFFFFFF) >> 5);
    st16(guest + 8, (uint16_t)n);
    Twin* w = twin_find(&tlut_pool, guest);
    w->w0 = ld32(guest), w->w1 = ld32(guest + 4);
    return t;
}
static void* tlut_from_sdk(uint32_t guest) {
    return tlut_init(guest, 0x80000000u | (ld32(guest + 4) & 0x1FFFFF) << 5, ld32(guest) >> 10 & 3, ld16(guest + 8));
}
PPC_NATIVE(GXInitTlutObj) { tlut_init(c->r[3], c->r[4], c->r[5], c->r[6] & 0xFFFF); }
PPC_NATIVE(GXLoadTlut) {
    uint32_t o = c->r[3];
    GXTlutObj* p = gx_palette(0x80000000u | (ld32(o + 4) & 0x1FFFFF) << 5, ld32(o) >> 10 & 3, ld16(o + 8), c->r[4]);
    GXLoadTlut(p ? p : twin_get(&tlut_pool, o), c->r[4]);
}

/* Texture-cache and TLUT regions: TMEM management, which Aurora does not need. */
static uint32_t tex_region_cb, tlut_region_cb;
PPC_NATIVE(GXInitTexCacheRegion) { (void)c; }
PPC_NATIVE(GXInitTlutRegion) { (void)c; }
PPC_NATIVE(GXSetTexRegionCallback) { uint32_t o = tex_region_cb; tex_region_cb = c->r[3]; c->r[3] = o; }
PPC_NATIVE(GXSetTlutRegionCallback) { uint32_t o = tlut_region_cb; tlut_region_cb = c->r[3]; c->r[3] = o; }

/* ---- lights: the light object in guest memory as the console lays it out, because the game may fill it with
   its own code (an inline or unnamed GXInitLightPos): 3 reserved words, colour, cosine attenuation a0-a2,
   distance attenuation k0-k2, position, direction (big-endian). Aurora's object (colour, then the same 12
   floats, the direction stored negated as on the console) is made from it for each call. */
typedef struct { GXColor color; f32 v[12]; } AuroraLight; /* Aurora's GXLightObj_ (lib/gx/gx.hpp) */
_Static_assert(sizeof(AuroraLight) <= sizeof(GXLightObj), "light object");
static AuroraLight light_in(uint32_t o) {
    AuroraLight l;
    memcpy(&l.color, ppc_host(o + 12), 4);
    for (int i = 0; i < 12; i++) l.v[i] = u2f(ld32(o + 16 + 4 * i));
    return l;
}
static void light_out(uint32_t o, const AuroraLight* l) {
    memcpy(ppc_host(o + 12), &l->color, 4);
    for (int i = 0; i < 12; i++) st32(o + 16 + 4 * i, f2u(l->v[i]));
}
#define LIGHT_CALL(call)                                                                                               \
    do {                                                                                                               \
        AuroraLight l = light_in(c->r[3]);                                                                             \
        GXLightObj* obj = (GXLightObj*)&l;                                                                             \
        call;                                                                                                          \
        light_out(c->r[3], &l);                                                                                        \
    } while (0)
PPC_NATIVE(GXInitLightAttn) {
    LIGHT_CALL(GXInitLightAttn(obj, (f32)c->f[1].d, (f32)c->f[2].d, (f32)c->f[3].d, (f32)c->f[4].d, (f32)c->f[5].d,
                               (f32)c->f[6].d));
}
PPC_NATIVE(GXInitLightAttnA) { LIGHT_CALL(GXInitLightAttnA(obj, (f32)c->f[1].d, (f32)c->f[2].d, (f32)c->f[3].d)); }
PPC_NATIVE(GXInitLightAttnK) { LIGHT_CALL(GXInitLightAttnK(obj, (f32)c->f[1].d, (f32)c->f[2].d, (f32)c->f[3].d)); }
PPC_NATIVE(GXInitLightSpot) { LIGHT_CALL(GXInitLightSpot(obj, (f32)c->f[1].d, (GXSpotFn)c->r[4])); }
PPC_NATIVE(GXInitLightDistAttn) {
    LIGHT_CALL(GXInitLightDistAttn(obj, (f32)c->f[1].d, (f32)c->f[2].d, (GXDistAttnFn)c->r[4]));
}
PPC_NATIVE(GXInitLightPos) { LIGHT_CALL(GXInitLightPos(obj, (f32)c->f[1].d, (f32)c->f[2].d, (f32)c->f[3].d)); }
PPC_NATIVE(GXInitLightDir) { LIGHT_CALL(GXInitLightDir(obj, (f32)c->f[1].d, (f32)c->f[2].d, (f32)c->f[3].d)); }
PPC_NATIVE(GXInitSpecularDir) { LIGHT_CALL(GXInitSpecularDir(obj, (f32)c->f[1].d, (f32)c->f[2].d, (f32)c->f[3].d)); }
PPC_NATIVE(GXInitLightColor) {
    GXColor col;
    memcpy(&col, ppc_host(c->r[4]), 4);
    LIGHT_CALL(GXInitLightColor(obj, col));
}
PPC_NATIVE(GXLoadLightObjImm) {
    AuroraLight l = light_in(c->r[3]);
    GXLoadLightObjImm((GXLightObj*)&l, (GXLightID)c->r[4]);
}

/* ---- matrices */
/* TWW's menu cloth (dMCloth_c::draw): a 3D cloth sized to cover the 4:3 picture behind the pause menus, whose sides
   showed the scene in 16:9. From the matrix that function loads to the next projection, the 3D is enlarged at its
   shape to the screen's width (Aurora's cover). Paper Mario's battle curtain (disp_maku) too, when its own camera
   (the function after it) shows it centred: a hole that follows Mario stays where he is */
extern void aurora_set_widescreen_cover_3d(int on);
static int cover_on;
static void cover_from(uint32_t lr) {
    static uint32_t lo = 1, hi;
    if (lo == 1) {
        lo = ppc_func_addr("draw__9dMCloth_cFf8_GXColor8_GXColorUc");
        for (unsigned f = 0; lo && f + 1 < ppc_func_count; f++)
            if (ppc_funcs[f].addr == lo) { hi = ppc_funcs[f + 1].addr; break; }
        const uint32_t maku = lo ? 0 : ppc_func_addr("disp_maku");
        for (unsigned f = 0; maku && f + 2 < ppc_func_count; f++)
            if (ppc_funcs[f].addr == maku) { lo = maku; hi = ppc_funcs[f + 2].addr; break; }
    }
    if (lr >= lo && lr < hi && !cover_on) aurora_set_widescreen_cover_3d(cover_on = 1);
}
static void cover_off(void) { if (cover_on) aurora_set_widescreen_cover_3d(cover_on = 0); }
/* ---- universal 3D GX matrix interpolation for high-FPS mode (MKDD, MP4, MP5, etc.) ---- */
#include <math.h>
typedef struct {
    uint32_t addr, id;
    float prev[12], curr[12];
    int valid;
} GxMtxHist;

#define GX_MTX_HIST_MAX 4096
static GxMtxHist* gx_pos_hist;
static GxMtxHist* gx_nrm_hist;
static uint32_t gx_pos_seq, gx_nrm_seq;
static int gx_interp_mode; /* 0 = off, 1 = sim frame (record), 2 = visual frame (interpolate) */
static float gx_interp_alpha = 1.0f;
static int gx_interp_persp = 1;

static void gx_interp_ensure_alloc(void) {
    if (!gx_pos_hist) gx_pos_hist = (GxMtxHist*)calloc(GX_MTX_HIST_MAX, sizeof(GxMtxHist));
    if (!gx_nrm_hist) gx_nrm_hist = (GxMtxHist*)calloc(GX_MTX_HIST_MAX, sizeof(GxMtxHist));
}
void gx_interp_begin_sim(void) { gx_interp_ensure_alloc(); gx_interp_mode = 1; gx_pos_seq = 0; gx_nrm_seq = 0; }
void gx_interp_begin_visual(float alpha) { gx_interp_ensure_alloc(); gx_interp_mode = 2; gx_interp_alpha = alpha; gx_pos_seq = 0; gx_nrm_seq = 0; }
void gx_interp_end(void) { gx_interp_mode = 0; }
void gx_interp_reset(void) {
    gx_interp_mode = 0;
    gx_pos_seq = 0;
    gx_nrm_seq = 0;
    if (gx_pos_hist) memset(gx_pos_hist, 0, GX_MTX_HIST_MAX * sizeof(GxMtxHist));
    if (gx_nrm_hist) memset(gx_nrm_hist, 0, GX_MTX_HIST_MAX * sizeof(GxMtxHist));
}

/* Decompose 3x3 orthonormal rotation into unit quaternion (w, x, y, z). */
static inline void gx_mat3_to_quat(const float r[9], float q[4]) {
    float tr = r[0] + r[4] + r[8];
    if (tr > 0.0f) {
        float s = sqrtf(tr + 1.0f) * 2.0f;
        q[0] = 0.25f * s;
        q[1] = (r[7] - r[5]) / s;
        q[2] = (r[2] - r[6]) / s;
        q[3] = (r[3] - r[1]) / s;
    } else if (r[0] > r[4] && r[0] > r[8]) {
        float s = sqrtf(1.0f + r[0] - r[4] - r[8]) * 2.0f;
        q[0] = (r[7] - r[5]) / s;
        q[1] = 0.25f * s;
        q[2] = (r[1] + r[3]) / s;
        q[3] = (r[2] + r[6]) / s;
    } else if (r[4] > r[8]) {
        float s = sqrtf(1.0f + r[4] - r[0] - r[8]) * 2.0f;
        q[0] = (r[2] - r[6]) / s;
        q[1] = (r[1] + r[3]) / s;
        q[2] = 0.25f * s;
        q[3] = (r[5] + r[7]) / s;
    } else {
        float s = sqrtf(1.0f + r[8] - r[0] - r[4]) * 2.0f;
        q[0] = (r[3] - r[1]) / s;
        q[1] = (r[2] + r[6]) / s;
        q[2] = (r[5] + r[7]) / s;
        q[3] = 0.25f * s;
    }
    float len = sqrtf(q[0]*q[0] + q[1]*q[1] + q[2]*q[2] + q[3]*q[3]);
    if (len > 1e-8f) { float inv = 1.0f / len; q[0]*=inv; q[1]*=inv; q[2]*=inv; q[3]*=inv; }
}

/* Quaternion SLERP + linear scale & translation for distortion-free 3D rotations at 144/240 FPS. */
void gx_slerp_mtx34(const float pf[12], const float cf[12], float alpha, float out[12]) {
    if (memcmp(pf, cf, 48) == 0) {
        memcpy(out, cf, 48);
        return;
    }
    float rp[9], rc[9], sp[3], sc[3];
    int ok = 1;
    for (int i = 0; i < 3; i++) {
        float lp = sqrtf(pf[i*4]*pf[i*4] + pf[i*4+1]*pf[i*4+1] + pf[i*4+2]*pf[i*4+2]);
        float lc = sqrtf(cf[i*4]*cf[i*4] + cf[i*4+1]*cf[i*4+1] + cf[i*4+2]*cf[i*4+2]);
        if (lp < 1e-6f || lc < 1e-6f) { ok = 0; break; }
        sp[i] = lp; sc[i] = lc;
        float ip = 1.0f / lp, ic = 1.0f / lc;
        rp[i*3+0] = pf[i*4+0]*ip; rp[i*3+1] = pf[i*4+1]*ip; rp[i*3+2] = pf[i*4+2]*ip;
        rc[i*3+0] = cf[i*4+0]*ic; rc[i*3+1] = cf[i*4+1]*ic; rc[i*3+2] = cf[i*4+2]*ic;
    }
    /* Check positive determinant (non-mirrored) before quaternion SLERP; fallback to LERP for mirrors. */
    if (ok) {
        float detp = rp[0]*(rp[4]*rp[8]-rp[5]*rp[7]) - rp[1]*(rp[3]*rp[8]-rp[5]*rp[6]) + rp[2]*(rp[3]*rp[7]-rp[4]*rp[6]);
        float detc = rc[0]*(rc[4]*rc[8]-rc[5]*rc[7]) - rc[1]*(rc[3]*rc[8]-rc[5]*rc[6]) + rc[2]*(rc[3]*rc[7]-rc[4]*rc[6]);
        if (detp < 0.5f || detc < 0.5f) ok = 0;
    }
    if (!ok) {
        for (int k = 0; k < 12; k++) out[k] = pf[k] + (cf[k] - pf[k]) * alpha;
        return;
    }
    float qp[4], qc[4], q[4];
    gx_mat3_to_quat(rp, qp);
    gx_mat3_to_quat(rc, qc);
    float dot = qp[0]*qc[0] + qp[1]*qc[1] + qp[2]*qc[2] + qp[3]*qc[3];
    if (dot < 0.0f) { dot = -dot; qc[0]=-qc[0]; qc[1]=-qc[1]; qc[2]=-qc[2]; qc[3]=-qc[3]; }
    if (dot > 0.9995f) {
        for (int i = 0; i < 4; i++) q[i] = qp[i] + (qc[i] - qp[i]) * alpha;
        float inv = 1.0f / sqrtf(q[0]*q[0] + q[1]*q[1] + q[2]*q[2] + q[3]*q[3]);
        for (int i = 0; i < 4; i++) q[i] *= inv;
    } else {
        if (dot > 1.0f) dot = 1.0f;
        float theta = acosf(dot);
        float inv_sin = 1.0f / sinf(theta);
        float w0 = sinf((1.0f - alpha) * theta) * inv_sin;
        float w1 = sinf(alpha * theta) * inv_sin;
        for (int i = 0; i < 4; i++) q[i] = w0 * qp[i] + w1 * qc[i];
    }
    float w = q[0], x = q[1], y = q[2], z = q[3];
    float r[9] = {
        1.0f - 2.0f*(y*y + z*z), 2.0f*(x*y - w*z),        2.0f*(x*z + w*y),
        2.0f*(x*y + w*z),        1.0f - 2.0f*(x*x + z*z), 2.0f*(y*z - w*x),
        2.0f*(x*z - w*y),        2.0f*(y*z + w*x),        1.0f - 2.0f*(x*x + y*y),
    };
    for (int i = 0; i < 3; i++) {
        float s = sp[i] + (sc[i] - sp[i]) * alpha;
        out[i*4+0] = r[i*3+0] * s;
        out[i*4+1] = r[i*3+1] * s;
        out[i*4+2] = r[i*3+2] * s;
        out[i*4+3] = pf[i*4+3] + (cf[i*4+3] - pf[i*4+3]) * alpha;
    }
}

static inline void gx_interp_step(GxMtxHist* table, uint32_t* seq, float m[12], uint32_t addr, uint32_t id, int is_nrm) {
    if (!gx_interp_mode || !gx_interp_persp || !table) return;
    uint32_t idx = (*seq)++;
    if (idx >= GX_MTX_HIST_MAX) return;
    GxMtxHist* h = &table[idx];
    if (gx_interp_mode == 1) {
        if (h->valid && h->id == id) memcpy(h->prev, h->curr, sizeof h->prev);
        else memcpy(h->prev, m, sizeof h->prev);
        memcpy(h->curr, m, sizeof h->curr);
        h->addr = addr;
        h->id = id;
        h->valid = 1;
    } else if (h->valid && h->id == id) {
        if (is_nrm) {
            for (int k = 0; k < 12; k++) {
                float d = h->curr[k] - h->prev[k];
                m[k] = fabsf(d) > 1.5f ? h->curr[k] : (h->prev[k] + d * gx_interp_alpha);
            }
        } else {
            float dx = h->curr[3] - h->prev[3];
            float dy = h->curr[7] - h->prev[7];
            float dz = h->curr[11] - h->prev[11];
            if (fabsf(dx) <= 400.0f && fabsf(dy) <= 400.0f && fabsf(dz) <= 400.0f) {
                float out[12];
                gx_slerp_mtx34(h->prev, h->curr, gx_interp_alpha, out);
                memcpy(m, out, sizeof out);
            }
        }
    }
}

PPC_NATIVE(GXLoadPosMtxImm) {
    float m[12];
    get_f32s(m, c->r[3], 12);
    cover_from(c->lr);
    gx_interp_step(gx_pos_hist, &gx_pos_seq, m, c->r[3], c->r[4], 0);
    GXLoadPosMtxImm((const f32(*)[4])m, c->r[4]);
}
PPC_NATIVE(GXLoadNrmMtxImm) {
    float m[12];
    get_f32s(m, c->r[3], 12);
    gx_interp_step(gx_nrm_hist, &gx_nrm_seq, m, c->r[3], c->r[4], 1);
    GXLoadNrmMtxImm((const f32(*)[4])m, c->r[4]);
}
PPC_NATIVE(GXLoadTexMtxImm) {
    float m[12];
    get_f32s(m, c->r[3], c->r[5] == GX_MTX2x4 ? 8 : 12);
    GXLoadTexMtxImm((const f32(*)[4])m, c->r[4], (GXTexMtxType)c->r[5]);
}
int gx_page_projections, gx_scene_projections; /* since the last image: the one Pikmin 2 draws its 2D pages with (30 degrees), and others */
PPC_NATIVE(GXSetProjection) {
    float m[16];
    get_f32s(m, c->r[3], 16);
    if (c->r[4] == GX_PERSPECTIVE) fabsf(m[5] - 3.7320508f) < 1e-3f ? gx_page_projections++ : gx_scene_projections++;
    cover_off();
    gx_interp_persp = (c->r[4] == GX_PERSPECTIVE);
    GXSetProjection((const f32(*)[4])m, (GXProjectionType)c->r[4]);
}
PPC_NATIVE(GXSetIndTexMtx) {
    float m[6];
    get_f32s(m, c->r[4], 6);
    GXSetIndTexMtx((GXIndTexMtxID)c->r[3], (const f32(*)[3])m, (s8)c->r[5]);
}
PPC_NATIVE(GXGetProjectionv) { float p[7]; GXGetProjectionv(p); put_f32s(c->r[3], p, 7); }
PPC_NATIVE_LATE(GXSetZScaleOffset) { GXSetZScaleOffset((f32)c->f[1].d, (f32)c->f[2].d); }
PPC_NATIVE(GXGetViewportv) { float v[6]; GXGetViewportv(v); put_f32s(c->r[3], v, 6); }

/* ---- geometry from guest memory, in the console's format */
/* GXSetArray(attr, base, stride): the game never says how big the array is. Size 0 asks Aurora (patched
   for this, lib/gx/command_processor.cpp) to size it from the highest index the draws read. */
PPC_NATIVE(GXSetArray) {
    /* bit 31: size unknown, but no more than the bytes left in main memory from there */
    uint32_t off = c->r[4] & 0x01FFFFFF;
    uint32_t size = off < 0x01800000 ? 0x80000000u | (0x01800000 - off) : 0;
    GXSetArray((GXAttr)c->r[3], host_or_null(c->r[4]), size, (u8)c->r[5], false);
}
extern size_t gx_pipe_bytes;
extern void vi_check_frame_capacity(void);
PPC_NATIVE(GXCallDisplayList) {
    gx_pipe_bytes += c->r[4];
    if (c->r[4] > 256 * 1024)
        fprintf(stderr, "gx: display list of %u KB at 0x%08X (lr 0x%08X)\n", c->r[4] / 1024, c->r[3], c->lr);
    /* debugging: DOLN_DL_SIZE=n names the callers of the lists of n bytes */
    static int want = -1;
    if (want < 0) want = getenv("DOLN_DL_SIZE") ? atoi(getenv("DOLN_DL_SIZE")) : 0;
    if (want && c->r[4] == (uint32_t)want) {
        static uint32_t said[16];
        int k = 0;
        while (k < 16 && said[k] && said[k] != c->lr) k++;
        if (k < 16 && !said[k]) {
            said[k] = c->lr;
            fprintf(stderr, "gx: list 0x%08X of %u bytes from 0x%08X in %s\n", c->r[3], c->r[4], c->lr, ppc_func_name_at(c->lr));
        }
    }
    GXCallDisplayList(ppc_host(c->r[3]), c->r[4]);
    vi_check_frame_capacity();
}
/* A list built while a FIFO is recorded: its commands go to the list, not the FIFO (Pokemon XD, after the name) */
static void rec_close(void);
static void rec_open(uint32_t f);
static uint32_t rec_fifo, dl_paused;
PPC_NATIVE(GXBeginDisplayList) {
    dl_paused = rec_fifo;
    rec_close();
    GXBeginDisplayList(ppc_host(c->r[3]), c->r[4]);
}
PPC_NATIVE(GXEndDisplayList) {
    c->r[3] = (uint32_t)GXEndDisplayList();
    if (dl_paused) rec_open(dl_paused);
    dl_paused = 0;
}

/* ---- frame buffer copies */
/* GXSetDispCopyYScale's answer: the lines the copy will have (Crash Nitro Kart sizes its clipping on it) */
uint32_t gx_disp_src_h;
uint32_t gx_xfb_lines(float yscale) {
    uint32_t scale = (uint32_t)(256.0f / yscale) & 0x1FF, h = gx_disp_src_h;
    if (!scale || !h) return h;
    uint32_t lines = (h - 1) * 256 / scale + 1;
    if (scale > 0x80 && scale < 0x100) {
        while (!(scale & 1)) scale >>= 1;
        if (h % scale == 0) lines++;
    }
    return lines > 1024 ? 1024 : lines;
}
extern void vi_copied_disp_clear(int clear);
extern void vi_copy_to(uint32_t fb);
uint32_t gx_disp_dst_w = 640;
extern void aurora_clear_efb(void);
int vi_shown_ahead;    /* the image was copied and shown by redraw.c's caller: the game's own copy only clears */
extern int vi_own_show, ppc_redrawing;
extern void redraw_forget(void);
uint32_t vi_last_copy; /* where the last one went */
static int trace_vi(void) { /* DOLN_TRACE_VI: read once */
    static int on = -1;
    if (on < 0) on = getenv("DOLN_TRACE_VI") != NULL;
    return on;
}
PPC_NATIVE(GXCopyDisp) {
    if (trace_vi()) {
        extern int gx_color_update;
        extern bool aurora_drawn_since_copy(void);
        fprintf(stderr, "vi: GXCopyDisp to %08X, %u lines, clear %u, colours %d, drawn %d (lr %08X)\n", c->r[3], gx_disp_src_h, c->r[4], gx_color_update, aurora_drawn_since_copy(), c->lr);
    }
    vi_last_copy = c->r[3];
    if (!gx_disp_dst_w || vi_shown_ahead) {
        vi_shown_ahead = 0;
        if (c->r[4]) aurora_clear_efb();
        return;
    }
    if (!vi_own_show && !ppc_redrawing) redraw_forget(); /* an image nothing is added to: what was kept is older than it */
    vi_copy_to(c->r[3]); GXCopyDisp(ppc_host(c->r[3]), (GXBool)c->r[4]); vi_copied_disp_clear((int)c->r[4]); }
/* Copies issued through inline BP commands (Power Tennis) must have the same lifetime
   as SDK calls when the game later reuses the address for another texture. */
static void copy_tex_to(uint32_t addr, GXBool clear) {
    note_copy_dst(addr);
    note_copy_mem(addr);
    GXCopyTex(ppc_host(addr), clear);
    vi_check_frame_capacity();
}
PPC_NATIVE(GXCopyTex) { copy_tex_to(c->r[3], (GXBool)c->r[4]); }
/* GXCopyTex as the GPU gets it: BP 0x49 (source), 0x4A (size - 1), 0x52 (the command). Sets the copy up, returns whether
   it clears. The format: bit 3 its high bit, bits 4-6 the rest; bit 15 intensity (I4-IA8), else a copy format or, from a
   depth buffer, a Z one */
extern void GXSetTexCopyStride(u32 bytes); /* Aurora: for the next copy only */
static GXBool raw_copy_setup(uint32_t src, uint32_t size, uint32_t pix_fmt, uint32_t val) {
    uint32_t pe = (val >> 4 & 7) | (val >> 3 & 1) << 3, fmt;
    if (val & 0x8000 && pe < 4) fmt = pe;
    else if (pe >= 4 && pe <= 6 && pix_fmt != GX_PF_Z24) fmt = pe;
    else if (pix_fmt == GX_PF_Z24) fmt = pe == 1 || pe == 3 || pe == 6 ? 0x10 | pe : 0x30 | pe;
    else fmt = pe == 1 ? 0x28 : 0x20 | pe; /* 1 without intensity is R8, as 8 */
    uint16_t w = (uint16_t)((size & 0x3FF) + 1), h = (uint16_t)((size >> 10 & 0x3FF) + 1);
    GXBool mip = (GXBool)(val >> 9 & 1);
    GXSetTexCopySrc((u16)(src & 0x3FF), (u16)(src >> 10 & 0x3FF), w, h);
    note_copy_size(mip ? w / 2 : w, mip ? h / 2 : h);
    GXSetTexCopyDst(mip ? w / 2 : w, mip ? h / 2 : h, (GXTexFmt)fmt, mip);
    return (GXBool)(val >> 11 & 1);
}
/* a copy in a list the game wrote itself (Star Fox Assault's portraits), when the command processor reaches it */
void gx_list_copy_tex(uint32_t src, uint32_t size, uint32_t dst, uint32_t pix_fmt, uint32_t val) {
    GXBool clear = raw_copy_setup(src, size, pix_fmt, val);
    copy_tex_to(dst | 0x80000000u, clear);
}
/* memcpy out of a copy destination (MP4 Stamp Out! copies its shadow map into its rug's texture each frame): the
   bytes there are not the copy, so the target becomes the copy too, as the decomp's PC port points it there */
void GXAliasCopyTex(void* dest, const void* src);
extern void g_memcpy_orig(PPCContext* c);
/* Paper Mario packs its texture memory: the copies in it (each character drawn once, then shown from its copy) go with
   their bytes, and what stood where others arrive is gone */
void GXMoveCopyTex(void* dest, const void* src);
extern void g_memmove_orig(PPCContext* c);
static void forget_copy(uint32_t a) {
    GXDestroyCopyTex(ppc_host(a | 0x80000000u));
    for (int i = 0; i < COPIES && copy_dst[i]; i++)
        if (copy_dst[i] == a) {
            memmove(copy_dst + i, copy_dst + i + 1, (COPIES - 1 - i) * sizeof copy_dst[0]);
            copy_dst[COPIES - 1] = 0;
            return;
        }
}
static void move_copies(uint32_t d, uint32_t s, uint32_t n) {
    uint32_t from[COPIES], gone[COPIES];
    int nf = 0, ng = 0;
    for (int i = 0; i < COPIES && copy_dst[i]; i++) {
        uint32_t a = copy_dst[i];
        if (a - s < n && GXHasCopyTex(ppc_host(a | 0x80000000u))) {
            int k = nf++; /* in the order that overwrites none still to move */
            for (; k > 0 && (d < s ? from[k - 1] > a : from[k - 1] < a); k--) from[k] = from[k - 1];
            from[k] = a;
        }
        if (a - d < n) gone[ng++] = a;
    }
    for (int i = 0; i < nf; i++) {
        uint32_t to = from[i] - s + d;
        GXMoveCopyTex(ppc_host(to | 0x80000000u), ppc_host(from[i] | 0x80000000u));
        note_copy_dst(to);
    }
    for (int i = 0; i < ng; i++) {
        int kept = 0;
        for (int k = 0; k < nf; k++) kept |= from[k] - s + d == gone[i];
        if (!kept) forget_copy(gone[i]);
    }
}
PPC_NATIVE_LATE(memmove) {
    if (c->r[5] >= 1024 && copy_dst[0] && c->r[3] != c->r[4]) move_copies(c->r[3] & 0x01FFFFFF, c->r[4] & 0x01FFFFFF, c->r[5]);
    g_memmove_orig(c);
}
PPC_NATIVE(memcpy) {
    if (c->r[5] >= 1024 && is_copy_dst(c->r[4])) {
        note_copy_dst(c->r[3]);
        GXAliasCopyTex(ppc_host(c->r[3]), ppc_host(c->r[4]));
    }
    g_memcpy_orig(c);
}
/* GXSetCopyFilter(aa, sample_pattern[12][2], vf, vfilter[7]) */
PPC_NATIVE(GXSetCopyFilter) {
    u8 sp[12][2], vf[7];
    if (c->r[4]) memcpy(sp, ppc_host(c->r[4]), sizeof sp); else memset(sp, 6, sizeof sp);
    if (c->r[6]) memcpy(vf, ppc_host(c->r[6]), sizeof vf); else memset(vf, 0, sizeof vf);
    GXSetCopyFilter((GXBool)c->r[3], sp, (GXBool)c->r[5], vf);
    /* the original console: each line of the picture mixed with those above and below as the game asked, against flicker */
    extern void aurora_set_copy_filter(float above, float line, float below);
    if (console_mode && c->r[5]) aurora_set_copy_filter((float)(vf[0] + vf[1]) / 64, (float)(vf[2] + vf[3] + vf[4]) / 64, (float)(vf[5] + vf[6]) / 64);
    else aurora_set_copy_filter(0, 1, 0);
}
/* GXSetFogRangeAdj(enable, center, table): table is u16 r[10] */
PPC_NATIVE(GXSetFogRangeAdj) {
    GXFogAdjTable t;
    if (c->r[5]) for (int i = 0; i < 10; i++) t.r[i] = ld16(c->r[5] + 2 * i);
    GXSetFogRangeAdj((GXBool)c->r[3], (u16)c->r[4], c->r[5] ? &t : NULL);
}

/* ---- FIFO objects: Aurora owns its command buffer; the game gets a placeholder it never looks into */
static uint32_t fifo_obj;
/* places in the FIFO given to GXInit: each token or draw done takes 32 bytes of it, so the addresses GXGetFifoPtrs gives
   say which of them the GPU passes before it stops at a breakpoint (gpu_event_sync, bp_release) */
static uint32_t ring_lo, ring_size;
static int64_t ring_pos; /* written since the start, never brought back to 0 */
/* The GX library's pointers to its registers (0xCC000000 CP, 0xCC001000 PE, 0xCC003000 PI, 0xCC004000 memory), set by the
   GXInit replaced here: left at 0, its functions still translated (metrics, GXPoke*) wrote over the first bytes of the
   memory, the disc's name among them (Mario Power Tennis, every image). To a page of their own, that nothing reads */
static uint32_t reg_page(uint32_t v) {
    static uint32_t page;
    if (!page) page = native_alloc(0x800);
    return (v & 0xF000) < 0x8000 ? page + ((v >> 4) & 0x700) : v;
}
static void reg_pointers(PPCContext* c, uint32_t at) { /* read from its code: lis, addi, stw to the small data area */
    uint32_t r[32] = {0};
    for (uint32_t w, i = 0; i < 0x1400 && (w = ld32(at + i)) != 0x4E800020u; i += 4) {
        const uint32_t op = w >> 26, rt = w >> 21 & 31, ra = w >> 16 & 31, im = (uint32_t)(int16_t)w;
        if (op == 14 || op == 15) r[rt] = (ra ? r[ra] : 0) + (op == 15 ? im << 16 : im);
        else if (op == 32 || op == 34 || op == 40) r[rt] = 0;
        else if (op == 36 && ra == 13 && r[rt] >> 16 == 0xCC00) st32(c->r[13] + im, reg_page(r[rt]));
    }
}
PPC_NATIVE(GXInit) {
    ring_lo = c->r[3];
    ring_size = c->r[4] & ~31u;
    if (!fifo_obj) fifo_obj = native_alloc(0x80);
    GXInit(NULL, 0);
    /* A game whose GX library is not recognised (Mario Power Tennis, SN: GXLoadTexObj unnamed, so translated) keeps
       that library's own state: its own GXInit runs too. It fills the copies of the registers that library starts
       from (their numbers in the top byte: without them its TEV writes all landed on genMode, a black court) and,
       last (__GXInitGX), its defaults, the texture region callback among them */
    extern uint32_t ppc_func_addr(const char* name);
    uint32_t gi = ppc_func_addr("GXInit");
    if (gi && ppc_func_addr("GXLoadTexObj")) reg_pointers(c, gi);
    if (gi && !ppc_func_addr("GXLoadTexObj")) {
        extern _Bool aurora_gx_game_owns_state;
        extern void g_GXInit_orig(PPCContext* c);
        aurora_gx_game_owns_state = 1;
        PPCContext saved = *c;
        /* its FIFO and interrupt set-up are Aurora's own: register accesses ignored, and the pointers to the
           registers it leaves in the small data areas moved to that page (its later functions use them) */
        static uint8_t before[2][0x10000];
        const uint32_t sda[2] = {c->r[13] - 0x8000, c->r[2] - 0x8000};
        for (int k = 0; k < 2; k++) memcpy(before[k], ppc_host(sda[k]), 0x10000);
        ppc_hw_ignore = 1;
        g_GXInit_orig(c);
        ppc_hw_ignore = 0;
        for (int k = 0; k < 2; k++)
            for (uint32_t o = 0; o < 0x10000; o += 4)
                if ((ld32(sda[k] + o) >> 16) == 0xCC00 && memcmp(before[k] + o, ppc_host(sda[k] + o), 4))
                    st32(sda[k] + o, reg_page(ld32(sda[k] + o)));
        *c = saved;
    }
    c->r[3] = fifo_obj;
}
/* the objects last set are given back: Pokemon XD's breakpoint callback acts only once the GPU left the default one */
static uint32_t cpu_fifo, gp_fifo;
PPC_NATIVE(GXGetCPUFifo) { c->r[3] = cpu_fifo ? cpu_fifo : fifo_obj; }
PPC_NATIVE(GXGetGPFifo) { c->r[3] = gp_fifo ? gp_fifo : fifo_obj; }
/* the FIFO is drawn as it is written: never over its high mark, read and commands idle (Skies of Arcadia's
   hang check loops forever on a high mark that does not move) */
PPC_NATIVE_LATE(GXGetGPStatus) { st8(c->r[3], 0); st8(c->r[4], 1); st8(c->r[5], 1); st8(c->r[6], 1); st8(c->r[7], 0); }
/* memory the CPU wrote through the pipe: already drawn as it was written */
static uint32_t cpuf_lo[16], cpuf_hi[16];
static int cpuf_n;
/* Pokemon XD writes each layer to its own FIFO and has the GPU read them later, in another order: fn_802B1824
   points it at [write pointer before, write pointer after] of each. Once the game points the GPU at a FIFO object
   other than the CPU's (decoupled), what is sent to a CPU FIFO is recorded (Aurora: dolnative_fifo_begin), its
   32-byte tag written where the commands would be and the write pointer moved past it (the game reads it in the
   object); the GPU pointed at a range runs the tags in it. */
extern void dolnative_fifo_begin(void* tag);
extern void dolnative_fifo_end(void);
extern void dolnative_fifo_run(const void* tag);
static int decoupled;
static void rec_close(void) {
    if (!rec_fifo) return;
    dolnative_fifo_end();
    st32(rec_fifo + 24, ld32(rec_fifo + 24) + 32);
    rec_fifo = 0;
}
static void rec_open(uint32_t f) {
    uint32_t base = ld32(f), top = ld32(f + 4), wr = ld32(f + 24);
    if (!base || top < base + 64) return;
    if (wr < base || wr + 32 > top) st32(f + 24, wr = base); /* around the ring, as the console's FIFO */
    dolnative_fifo_begin(ppc_host(wr));
    rec_fifo = f;
}
PPC_NATIVE(GXSetCPUFifo) {
    rec_close();
    cpu_fifo = c->r[3];
    uint32_t lo = ld32(c->r[3]), hi = ld32(c->r[3] + 4);
    int known = 0;
    for (int k = 0; k < cpuf_n; k++) known |= cpuf_lo[k] == lo;
    if (!known && cpuf_n < 16) { cpuf_lo[cpuf_n] = lo; cpuf_hi[cpuf_n++] = hi; }
    if (decoupled && c->r[3] != fifo_obj && c->r[3] != gp_fifo) rec_open(c->r[3]);
}
static void gpu_run_memory(uint32_t rd, uint32_t wr);
/* draw done and draw sync written into a FIFO the GPU is not reading yet (decoupled, one FIFO per frame: Mario Power
   Tennis) come when GXSetGPFifo hands that FIFO to the GPU, as on the console; at once, the game counted a frame
   done before it had queued it, and its retrace callback found its queue empty (OSPanic "queue_top") */
static void gpu_event(uint32_t fn, uint32_t a0);
static struct { uint32_t fifo, fn, a0; } fifo_held[64];
static int fifo_nheld;
static int fifo_ahead(void) { return decoupled && cpu_fifo && cpu_fifo != gp_fifo; } /* the GPU reads another one */
static void fifo_event(uint32_t fn, uint32_t a0) {
    if (!fn) return;
    if (fifo_ahead() && fifo_nheld < 64) {
        fifo_held[fifo_nheld].fifo = cpu_fifo;
        fifo_held[fifo_nheld].fn = fn;
        fifo_held[fifo_nheld++].a0 = a0;
        return;
    }
    gpu_event(fn, a0);
}
static void fifo_release(uint32_t f) {
    int kept = 0;
    for (int k = 0; k < fifo_nheld; k++) {
        if (fifo_held[k].fifo == f) gpu_event(fifo_held[k].fn, fifo_held[k].a0);
        else fifo_held[kept++] = fifo_held[k];
    }
    fifo_nheld = kept;
}
/* the GPU reads what the FIFO holds between its pointers: Pokemon XD writes its copy-to-XFB and draw done into
   memory itself and points the GPU at them, and its layers, recorded */
PPC_NATIVE(GXSetGPFifo) {
    uint32_t f = c->r[3], rd = ld32(f + 20), wr = ld32(f + 24);
    gp_fifo = f;
    fifo_release(f); /* attached too: F-Zero GX hands over the FIFO it still writes, and takes a missing draw done for a hang */
    if (f == fifo_obj || f == cpu_fifo) { /* attached: the GPU reads the CPU's FIFO as it is written */
        if (f == rec_fifo) {
            uint32_t tag = ld32(f + 24);
            rec_close();
            dolnative_fifo_run(ppc_host(tag));
        }
        return;
    }
    decoupled = 1;
    if (wr == rd) return;
    uint32_t base = ld32(f), top = ld32(f + 4), resume = rec_fifo;
    int ran = 0;
    rec_close(); /* what the CPU wrote until now can be read */
    for (uint32_t a = rd, n = 0; a != wr && n < 0x10000; a += 32, n++) {
        if (a + 32 > top) a = base;
        if (a == wr) break;
        static const uint8_t magic[8] = {0, 0, 0, 0, 'D', 'N', 'D', 'L'};
        if (!memcmp(ppc_host(a), magic, 8)) { dolnative_fifo_run(ppc_host(a)); ran++; }
    }
    if (resume) rec_open(resume);
    if (ran || wr <= rd || wr - rd > 0x100000) return;
    for (int k = 0; k < cpuf_n; k++) if (rd >= cpuf_lo[k] && rd < cpuf_hi[k]) return;
    gpu_run_memory(rd, wr);
}
/* the write pointer is where the commands sent so far end: a recording ends there, the next begins */
PPC_NATIVE(GXSaveCPUFifo) { if (c->r[3] == rec_fifo) { rec_close(); rec_open(c->r[3]); } }
PPC_NATIVE(GXInitFifoBase) { (void)c; }
PPC_NATIVE(GXInitFifoLimits) { (void)c; }
PPC_NATIVE(GXInitFifoPtrs) {
    /* the write pointer moved (not only the read one, as the breakpoint callback does): what was recorded since
       the last tag is dropped with it */
    int moved = c->r[3] == rec_fifo && c->r[5] != ld32(c->r[3] + 24);
    if (moved) { dolnative_fifo_end(); rec_fifo = 0; }
    st32(c->r[3] + 20, c->r[4]); st32(c->r[3] + 24, c->r[5]); st32(c->r[3] + 28, c->r[5] - c->r[4]);
    if (moved) rec_open(c->r[3]);
}
PPC_NATIVE(GXResetWriteGatherPipe) { (void)c; }

/* ---- draw sync: the console raises an interrupt when the token passes the GPU; here, at the next wait */
static uint32_t draw_sync_cb;
PPC_NATIVE(GXSetDrawSyncCallback) { uint32_t o = draw_sync_cb; draw_sync_cb = c->r[3]; c->r[3] = o; }
/* a FIFO breakpoint (Metroid Prime's frame end): the GPU is already there */
static uint32_t break_pt_cb;
PPC_NATIVE(GXSetBreakPtCallback) { uint32_t old = break_pt_cb; break_pt_cb = c->r[3]; c->r[3] = old; }
/* the GPU stops at an enabled breakpoint: interrupts of what the game wrote after it (draw done, tokens) wait
   until the game moves or disables it (Tennis counts done frames against the frames its breakpoint handed on) */
static struct { uint32_t fn, a0; int sync; int64_t pos; } bp_held[64];
static int bp_holding, bp_nheld;
static uint32_t bp_at; /* the breakpoint's address */
static uint32_t draw_done_cb;
static uint16_t draw_sync; /* the last token the GPU passed */
static void gpu_passed(uint32_t fn, uint32_t a0, int sync) {
    if (sync) draw_sync = (uint16_t)a0;
    ppc_defer(fn, a0, 0);
}
/* all: the breakpoint is gone, the GPU runs to the end. Otherwise it was moved to the next frame's end: the GPU stops
   again there, before that frame's draw done (the second one waiting). With all of them let go, Tennis counted two
   frames done with one in its queue as soon as two were waiting. A token no callback receives ends a frame the same
   way: Star Fox Adventures' retrace callback shows a frame only when it reads the token after the last one shown.
   An address from GXGetFifoPtrs says it exactly: Spider-Man 2 moves the breakpoint twice a frame, and the next frame's
   token let go with this one's made it wait a second for a GPU it took for hung */
static void bp_release(int all) {
    int k = 0, dones = 0, known = ring_size && bp_at - ring_lo < ring_size;
    int64_t stop = known ? ring_pos - (ring_pos - (int64_t)(bp_at - ring_lo)) % ring_size : 0;
    for (; k < bp_nheld; k++) {
        if (!all && known && bp_held[k].pos >= stop) break;
        if (!all && !known && (!bp_held[k].fn || bp_held[k].fn == draw_done_cb) && dones++) break;
        gpu_passed(bp_held[k].fn, bp_held[k].a0, bp_held[k].sync);
    }
    memmove(bp_held, bp_held + k, (size_t)(bp_nheld - k) * sizeof *bp_held);
    bp_nheld -= k;
}
static void gpu_event_sync(uint32_t fn, uint32_t a0, int sync) {
    extern int ppc_redrawing;
    if ((!fn && !sync) || ppc_redrawing) return; /* an image being added: the game is not told */
    int64_t pos = ring_pos;
    ring_pos += 32;
    if (bp_holding && bp_nheld < 64) {
        bp_held[bp_nheld].pos = pos;
        bp_held[bp_nheld].fn = fn;
        bp_held[bp_nheld].sync = sync;
        bp_held[bp_nheld++].a0 = a0;
        return;
    }
    gpu_passed(fn, a0, sync);
}
static void gpu_event(uint32_t fn, uint32_t a0) { gpu_event_sync(fn, a0, 0); }
/* shortcut: in a FIFO the GPU is not reading yet the value is seen at once, only its callback waits; hold it too when a
   game polls such a token */
static void sync_event(uint16_t token) {
    extern int ppc_redrawing;
    if (ppc_redrawing) return;
    if (fifo_ahead()) { draw_sync = token; fifo_event(draw_sync_cb, token); }
    else gpu_event_sync(draw_sync_cb, token, 1);
}
/* GXGetFifoPtrs(fifo, &read, &write): the GPU stands at the breakpoint, or has read everything. No fifo: the SDK's own
   variable, from a GXGetCPUFifo that has another name (Sonic Heroes) */
PPC_NATIVE_LATE(GXGetFifoPtrs) {
    uint32_t f = c->r[3], rd = ld32(f + 20), wr = ld32(f + 24);
    if (ring_size && !decoupled && (!f || f == fifo_obj || (f == cpu_fifo && ld32(f) == ring_lo))) { /* not Pokemon XD's own */
        wr = ring_lo + (uint32_t)(ring_pos % ring_size);
        rd = bp_holding && bp_at - ring_lo < ring_size ? bp_at : wr;
    }
    st32(c->r[4], rd);
    st32(c->r[5], wr);
}
PPC_NATIVE(GXEnableBreakPt) { /* one breakpoint at a time: a new one replaces the old */
    bp_at = c->r[3];
    ppc_defer_cancel(break_pt_cb);
    bp_release(0);
    ppc_defer(break_pt_cb, 0, 0);
    bp_holding = 1;
}
PPC_NATIVE(GXDisableBreakPt) { (void)c; ppc_defer_cancel(break_pt_cb); bp_release(1); bp_holding = 0; }
/* the game's own read the EFB's addresses (0xC8000000), where there is nothing to read here */
PPC_NATIVE(GXPeekARGB) {
    extern uint64_t aurora_efb_state(void);
    extern u32 aurora_efb_pixel(u16 x, u16 y);
    extern int vi_read_efb(void);
    static uint64_t state;
    static uint32_t first, last, asked, many = ~0u; /* many: the pixel where a reading of the whole picture began */
    static int have;
    u32 v = 0, at = c->r[4] << 16 | (u16)c->r[3];
    if (state != aurora_efb_state()) state = aurora_efb_state(), have = 0, asked = 0, first = at;
    /* shortcut: the first time in a game, the first 8 pixels are the usual late answers */
    if (!have && (at == many || (at != last && ++asked > 8))) {
        many = first;
        have = vi_read_efb();
        state = aurora_efb_state();
    }
    last = at;
    if (have) v = aurora_efb_pixel((u16)c->r[3], (u16)c->r[4]);
    else GXPeekARGB((u16)c->r[3], (u16)c->r[4], &v);
    st32(c->r[5], v);
}
PPC_NATIVE(GXPeekZ) {
    u32 v = 0;
    GXPeekZ((u16)c->r[3], (u16)c->r[4], &v);
    st32(c->r[5], v);
}
PPC_NATIVE(GXSetDrawSync) { cover_off(); sync_event((uint16_t)c->r[3]); }
/* the GPU is behind only at a FIFO breakpoint; read in a loop (Sonic Heroes, for the token held by one: two retraces of
   three were lost there), it waits for the interrupt that lets the GPU go on */
PPC_NATIVE(GXReadDrawSync) {
    static long long seen[2];
    extern int vi_in_retrace(void);
    if (!vi_in_retrace() && (c->msr & 0x8000)) ppc_poll_wait(c, seen);
    c->r[3] = draw_sync;
}
/* the console waits with interrupts on: the draw-sync token's callback runs before the wait ends (Mario Power Tennis
   takes the finished frame from its queue right after) */
PPC_NATIVE(GXWaitDrawDone) { GXDrawDone(); ppc_run_deferred(c); }
PPC_NATIVE(GXAbortFrame) { (void)c; } /* resets the console's FIFO and GPU after a hang: nothing is pending here */
/* draw done: the same interrupt, with the callback of GXSetDrawDoneCallback (TP's JUTVideo waits for it
   before it shows the next frame) */
PPC_NATIVE(GXSetDrawDoneCallback) { uint32_t o = draw_done_cb; draw_done_cb = c->r[3]; c->r[3] = o; }
PPC_NATIVE(GXSetDrawDone) {
    (void)c;
    GXSetDrawDone();
    fifo_event(draw_done_cb, 0);
}
PPC_NATIVE(GXDrawDone) {
    extern int ppc_redrawing;
    GXDrawDone();
    if (draw_done_cb && !ppc_redrawing) ppc_defer(draw_done_cb, 0, 0);
    ppc_run_deferred(c);
}

/* a buffer of BP writes only (Pokemon XD's copy to the XFB) goes through the pipe, which knows the copies and
   tokens written inline; anything else runs as a display list */
static void gpu_run_memory(uint32_t rd, uint32_t wr) {
    static int said;
    if (said++ < 3) fprintf(stderr, "gx: GPU reads 0x%08X..0x%08X written to memory by the game\n", rd, wr);
    const uint8_t* b = (const uint8_t*)ppc_host(rd);
    uint32_t n = wr - rd, i = 0;
    while (i + 5 <= n && b[i] == 0x61) i += 5;
    for (uint32_t k = i; k < n; k++) if (b[k]) { GXCallDisplayList(ppc_host(rd), n); return; }
    for (i = 0; i + 5 <= n && b[i] == 0x61; i += 5) {
        ppc_gx_pipe(0xCC008000u, 0x61, 1);
        ppc_gx_pipe(0xCC008000u, (uint32_t)b[i + 1] << 24 | b[i + 2] << 16 | b[i + 3] << 8 | b[i + 4], 4);
    }
}

/* ---- performance counters and copy-mode details with no meaning on the host */
PPC_NATIVE(GXSetDispCopyFrame2Field) { (void)c; }
extern void GXClearBoundingBox(void);
extern void GXReadBoundingBox(uint16_t* left, uint16_t* top, uint16_t* right, uint16_t* bottom);
PPC_NATIVE(GXClearBoundingBox) { (void)c; GXClearBoundingBox(); }
PPC_NATIVE_LATE(GXReadBoundingBox) {
    uint16_t b[4];
    GXReadBoundingBox(&b[0], &b[1], &b[2], &b[3]);
    for (int i = 0; i < 4; i++) st16(c->r[3 + i], b[i]);
}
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
size_t gx_pipe_bytes; /* written to the pipe since the last present */
/* debugging: DOLN_PIPE_STATS=1 prints which recompiled functions write to the pipe (nearest function below the
   return address; a native writing through st32 shows as its neighbour) */
static void pipe_stat(void* ret, int size) {
    static int on = -1;
    if (on < 0) on = getenv("DOLN_PIPE_STATS") != NULL;
    if (!on) return;
    enum { N = 512 };
    static void* addr[N];
    static uint64_t bytes[N];
    static uint64_t total;
    unsigned h = (unsigned)(((uintptr_t)ret >> 2) * 2654435761u) % N;
    /* A full diagnostic table must never stall the graphics pipe. */
    unsigned first = h;
    while (addr[h] && addr[h] != ret) {
        h = (h + 1) % N;
        if (h == first) {
            static int warned;
            if (!warned) fputs("pipe: writer table full, ignoring new writers\n", stderr);
            warned = 1;
            return;
        }
    }
    addr[h] = ret;
    bytes[h] += size;
    if ((++total & 0xFFFFF) != 0) return;
    /* per function: the entry with the highest host address not above the return address */
    const char* names[N]; uint64_t sums[N]; int n = 0;
    for (int i = 0; i < N; i++) {
        if (!addr[i]) continue;
        const char* best = "?"; uintptr_t bestfn = 0;
        for (unsigned f = 0; f < ppc_func_count; f++) {
            uintptr_t fn = (uintptr_t)ppc_funcs[f].fn;
            if (fn <= (uintptr_t)addr[i] && fn > bestfn) { bestfn = fn; best = ppc_funcs[f].name; }
        }
        int k = 0;
        while (k < n && names[k] != best) k++;
        if (k == n) { names[n] = best; sums[n++] = 0; }
        sums[k] += bytes[i];
    }
    fprintf(stderr, "pipe: %llu writes\n", (unsigned long long)total);
    for (int k = 0; k < n; k++) fprintf(stderr, "pipe:   %10llu bytes %s\n", (unsigned long long)sums[k], names[k]);
}

/* GXRedirectWriteGatherPipe(ptr): what is written to the pipe goes to memory until GXRestoreWriteGatherPipe */
static uint32_t pipe_to;
PPC_NATIVE(GXRedirectWriteGatherPipe) { pipe_to = c->r[3]; c->r[3] = 0xCC008000u; }
PPC_NATIVE(GXRestoreWriteGatherPipe) { (void)c; pipe_to = 0; }

/* the last writers of the pipe, named when the game stops on an error */
static struct { void* ret; uint32_t bytes; } pipe_last[8];
static unsigned pipe_n;
void gx_pipe_writers(void) {
    for (unsigned remaining = pipe_n < 8 ? pipe_n : 8; remaining; remaining--) {
        unsigned k = pipe_n - remaining + 1;
        const char* best = "?"; uintptr_t bestfn = 0, ret = (uintptr_t)pipe_last[k % 8].ret;
        for (unsigned f = 0; f < ppc_func_count; f++) {
            uintptr_t fn = (uintptr_t)ppc_funcs[f].fn;
            if (fn <= ret && fn > bestfn) { bestfn = fn; best = ppc_funcs[f].name; }
        }
        fprintf(stderr, "gx: pipe written by %s (%u bytes)\n", best, pipe_last[k % 8].bytes);
    }
}

void ppc_gx_pipe(uint32_t a, uint64_t v, int size) {
    if (pipe_to) {
        uint32_t to = pipe_to;
        pipe_to += size;
        switch (size) {
        case 1: st8(to, (uint8_t)v); break;
        case 2: st16(to, (uint16_t)v); break;
        case 4: st32(to, (uint32_t)v); break;
        default: st64(to, v); break;
        }
        return;
    }
    if (pipe_last[pipe_n % 8].ret != __builtin_return_address(0)) {
        pipe_last[++pipe_n % 8].ret = __builtin_return_address(0);
        pipe_last[pipe_n % 8].bytes = 0;
    }
    pipe_last[pipe_n % 8].bytes += size;
    gx_pipe_bytes += size;
    pipe_stat(__builtin_return_address(0), size);
    if ((a & 0xFFFFF000u) != 0xCC008000u) {
        if (ppc_hw_ignore) return;
        ppc_hardware_access(a);
    }
    if (size == 1 && (v & 0xC0) == 0x80) { /* a draw begun inline (GXBegin inlined): name the writer once */
        static void* said[16];
        void* ret = __builtin_return_address(0);
        int k = 0;
        while (k < 16 && said[k] && said[k] != ret) k++;
        if (k < 16 && !said[k]) {
            said[k] = ret;
            const char* best = "?"; uintptr_t bestfn = 0;
            for (unsigned f = 0; f < ppc_func_count; f++) {
                uintptr_t fn = (uintptr_t)ppc_funcs[f].fn;
                if (fn <= (uintptr_t)ret && fn > bestfn) { bestfn = fn; best = ppc_funcs[f].name; }
            }
            fprintf(stderr, "gx: draw 0x%02X begun inline in %s (game lr 0x%08X)\n", (unsigned)v, best,
                    ppc_current ? ppc_current->lr : 0);
        }
    }
    /* GXSetDrawSync inlined (Mario Power Tennis): BP 0x48, the token whose interrupt calls the draw sync callback */
    static int bp_next;
    if (size == 4 && bp_next && (v >> 24) == 0x48) sync_event((uint16_t)v);
    /* GXSetDrawDone inlined (the same game): BP 0x45 with bit 1, whose interrupt calls the draw done callback */
    if (size == 4 && bp_next && (v >> 24) == 0x45 && (v & 2)) fifo_event(draw_done_cb, 0);
    /* GXCopyDisp inlined (Mario Power Tennis): the copy registers, then BP 0x52 with bit 14, to the picture shown */
    static uint32_t cp_src, cp_size, cp_dst, cp_stride, pix_fmt;
    int copy_tex = 0;
    if (size == 4 && bp_next) {
        uint32_t reg = (uint32_t)(v >> 24), val = (uint32_t)v & 0xFFFFFF;
        if (reg == 0x60) pl_addr = val;
        else if (reg == 0x61) pl_even = val;
        else if (reg == 0x63) tmem_load(val);
        if (reg == 0x43) pix_fmt = val & 7; /* PE control: the EFB's pixel format */
        if (reg == 0x49) cp_src = val;
        else if (reg == 0x4A) cp_size = val;
        else if (reg == 0x4B) cp_dst = val << 5;
        else if (reg == 0x4D) cp_stride = val & 0x3FF;
        else if (reg == 0x52 && val & 0x4000 && cp_dst) {
            uint16_t h = (uint16_t)((cp_size >> 10 & 0x3FF) + 1);
            extern uint32_t gx_disp_src_h;
            gx_disp_src_h = h;
            GXSetDispCopySrc((u16)(cp_src & 0x3FF), (u16)(cp_src >> 10 & 0x3FF), (u16)((cp_size & 0x3FF) + 1), h);
            GXSetDispCopyDst((u16)(cp_stride * 16), h);
            vi_copy_to(cp_dst);
            GXCopyDisp(ppc_host(cp_dst | 0x80000000u), (GXBool)(val >> 11 & 1));
            vi_copied_disp_clear((int)(val >> 11 & 1)); /* the bytes still go to the pipe after: Aurora leaves register 0x52 alone */
        } else if (reg == 0x52 && !(val & 0x4000) && cp_dst) { /* GXCopyTex inlined, the same way */
            GXSetTexCopyStride(cp_stride << 5);
            copy_tex = 1 + raw_copy_setup(cp_src, cp_size, pix_fmt, val); /* after the write reaches the pipe: the copy drains it */
        }
    }
    bp_next = size == 1 && v == 0x61;
    switch (size) {
    case 1: GXCmd1u8((u8)v); break;
    case 2: GXCmd1u16((u16)v); break;
    case 4: GXCmd1u32((u32)v); break;
    default: GXCmd1u64(v); break;
    }
    if (copy_tex) copy_tex_to(cp_dst | 0x80000000u, (GXBool)(copy_tex - 1));
}

/* A register write the game inlined, as the GX call that sets it; the others go to the pipe as they were.
   Matrix indices: CP 0x30 / XF 0x1018 hold the position and texture 0-3 matrices, CP 0x40 / XF 0x1019 texture 4-7
   (6 bits each). CP 0xA0-0xAB: an attribute's array, a physical address. */
static void pipe_mtx_indices(int b, uint32_t v) {
    uint8_t tex[8];
    memset(tex, 0xFF, sizeof tex);
    for (int i = 0; i < 4; i++) tex[b * 4 + i] = (v >> (6 * i + (b ? 0 : 6))) & 0x3F;
    GXSetCurrentMtxIndices(b ? 0xFF : v & 0x3F, tex);
}
void gx_pipe_cp(uint32_t reg, uint32_t v) {
    gx_pipe_bytes += 6;
    if (reg == 0x30 || reg == 0x40) {
        pipe_mtx_indices(reg == 0x40, v);
    } else if (reg == 0x50) { /* VCD low: matrix indices (1 bit each), position, normal, colours (2 bits each) */
        for (int i = 0; i < 9; i++) GXSetVtxDesc((GXAttr)(GX_VA_PNMTXIDX + i), (v >> i) & 1 ? GX_DIRECT : GX_NONE);
        for (int i = 0; i < 4; i++) GXSetVtxDesc((GXAttr)(GX_VA_POS + i), (GXAttrType)((v >> (9 + 2 * i)) & 3));
    } else if (reg == 0x60) { /* VCD high: texture coordinates 0-7 */
        for (int i = 0; i < 8; i++) GXSetVtxDesc((GXAttr)(GX_VA_TEX0 + i), (GXAttrType)((v >> (2 * i)) & 3));
    } else if (reg >= 0xA0 && reg <= 0xAB) {
        uint32_t off = v & 0x01FFFFFF;
        GXSetArrayBase((GXAttr)(GX_VA_POS + reg - 0xA0), host_or_null(v), off < 0x01800000 ? 0x80000000u | (0x01800000 - off) : 0, false);
    } else {
        static uint8_t said[256];
        if (!said[reg & 0xFF]) { /* named by the translated function it is written from */
            said[reg & 0xFF] = 1;
            const char* best = "?"; uintptr_t bestfn = 0, ret = (uintptr_t)__builtin_return_address(0);
            for (unsigned f = 0; f < ppc_func_count; f++) {
                uintptr_t fn = (uintptr_t)ppc_funcs[f].fn;
                if (fn <= ret && fn > bestfn) { bestfn = fn; best = ppc_funcs[f].name; }
            }
            fprintf(stderr, "gx: inlined CP register 0x%02X = 0x%08X (in %s, after %s) goes to the pipe\n", reg, v, best,
                    ppc_last_native);
        }
        GXCmd1u8(0x08); GXCmd1u8((u8)reg); GXCmd1u32(v);
    }
}
void gx_pipe_xf(uint32_t addr, uint32_t v) {
    gx_pipe_bytes += 9;
    if (addr == 0x1018 || addr == 0x1019) {
        pipe_mtx_indices(addr == 0x1019, v);
    } else {
        GXCmd1u8(0x10); GXCmd1u16(0); GXCmd1u16((u16)addr); GXCmd1u32(v);
    }
}

/* CALL_DL written by the game (Hudson's MP6): its list as GXCallDisplayList runs it (recorded calls, translated
   list, or the command processor); the console's physical address */
uint32_t gx_pipe_dl_addr;
void gx_pipe_call_dl(uint32_t addr, uint32_t size) {
    gx_pipe_bytes += 9;
    addr &= 0x01FFFFFF;
    if (!size || addr >= 0x01800000 || size > 0x01800000 - addr) return;
    GXCallDisplayList(ppc_host(addr), size);
    vi_check_frame_capacity();
}

/* ---- array forms (J3D): their translation would only fill the SDK's own state, which Aurora never reads */
/* GXSetVtxDescv(GXVtxDescList*): {attr, type} pairs up to GX_VA_NULL */
PPC_NATIVE(GXSetVtxDescv) {
    for (uint32_t p = c->r[3]; ld32(p) != GX_VA_NULL; p += 8) GXSetVtxDesc((GXAttr)ld32(p), (GXAttrType)ld32(p + 4));
}
/* GXSetVtxAttrFmtv(fmt, GXVtxAttrFmtList*): {attr, cnt, type, u8 frac} (16 bytes) up to GX_VA_NULL */
PPC_NATIVE(GXSetVtxAttrFmtv) {
    for (uint32_t p = c->r[4]; ld32(p) != GX_VA_NULL; p += 16)
        GXSetVtxAttrFmt((GXVtxFmt)c->r[3], (GXAttr)ld32(p), (GXCompCnt)ld32(p + 4), (GXCompType)ld32(p + 8), ld8(p + 12));
}
/* the getters read Aurora's state: the game's own copy of the GX registers is never written (Wind Waker's map
   saved format 0 with them and put back zeros, so its arrow's vertices spilled into the command stream) */
PPC_NATIVE(GXGetVtxAttrFmt) {
    GXCompCnt cnt; GXCompType type; u8 frac;
    GXGetVtxAttrFmt((GXVtxFmt)c->r[3], (GXAttr)c->r[4], &cnt, &type, &frac);
    st32(c->r[5], cnt); st32(c->r[6], type); st8(c->r[7], frac);
}
PPC_NATIVE(GXGetVtxAttrFmtv) {
    GXVtxAttrFmtList v[GX_VA_TEX7 - GX_VA_POS + 2];
    GXGetVtxAttrFmtv((GXVtxFmt)c->r[3], v);
    uint32_t p = c->r[4];
    for (int i = 0;; i++, p += 16) {
        st32(p, v[i].attr);
        if (v[i].attr == GX_VA_NULL) break;
        st32(p + 4, v[i].cnt); st32(p + 8, v[i].type); st8(p + 12, v[i].frac);
    }
}
PPC_NATIVE(GXGetVtxDesc) {
    GXAttrType t;
    GXGetVtxDesc((GXAttr)c->r[3], &t);
    st32(c->r[4], t);
}
PPC_NATIVE(GXGetVtxDescv) {
    GXVtxDescList v[GX_VA_TEX7 + 3];
    GXGetVtxDescv(v);
    uint32_t p = c->r[3];
    for (int i = 0;; i++, p += 8) {
        st32(p, v[i].attr);
        if (v[i].attr == GX_VA_NULL) break;
        st32(p + 4, v[i].type);
    }
}
/* GXSetProjectionv(f32 v[7]): type, then the six projection terms */
PPC_NATIVE(GXSetProjectionv) {
    cover_off();
    f32 v[7];
    for (int i = 0; i < 7; i++) { uint32_t u = ld32(c->r[3] + 4 * i); memcpy(&v[i], &u, 4); }
    GXSetProjectionv(v);
}
PPC_NATIVE(GXGetScissor) {
    u32 l, t, w, h;
    GXGetScissor(&l, &t, &w, &h);
    st32(c->r[3], l); st32(c->r[4], t); st32(c->r[5], w); st32(c->r[6], h);
}
/* texture object getters: the guest object only carries the tag of its native twin */
PPC_NATIVE(GXGetTexObjWidth) { c->r[3] = GXGetTexObjWidth(twin_get(&tex_pool, c->r[3])); }
PPC_NATIVE(GXGetTexObjHeight) { c->r[3] = GXGetTexObjHeight(twin_get(&tex_pool, c->r[3])); }
PPC_NATIVE(GXGetTexObjWrapS) { c->r[3] = GXGetTexObjWrapS(twin_get(&tex_pool, c->r[3])); }
PPC_NATIVE(GXGetTexObjWrapT) { c->r[3] = GXGetTexObjWrapT(twin_get(&tex_pool, c->r[3])); }
PPC_NATIVE(GXGetTexObjMipMap) { c->r[3] = GXGetTexObjMipMap(twin_get(&tex_pool, c->r[3])); }
PPC_NATIVE(GXGetTexObjTlut) { c->r[3] = GXGetTexObjTlut(twin_get(&tex_pool, c->r[3])); }
/* GXGetTexObjAll(obj, &image, &w, &h, &fmt, &wrap_s, &wrap_t, &mipmap): Sunshine's TEfbCtrlTex takes the address
   its screen copies go to from here (the sea, which refracts that copy, was black without it) */
PPC_NATIVE(GXGetTexObjAll) {
    GXTexObj* t = twin_get(&tex_pool, c->r[3]);
    const uint8_t* img = GXGetTexObjData(t);
    uint32_t guest = img && img >= ppc_mem && img < ppc_mem + 0x01800000 ? 0x80000000u | (uint32_t)(img - ppc_mem) : 0;
    if (c->r[4]) st32(c->r[4], guest);
    if (c->r[5]) st16(c->r[5], GXGetTexObjWidth(t));
    if (c->r[6]) st16(c->r[6], GXGetTexObjHeight(t));
    if (c->r[7]) st32(c->r[7], GXGetTexObjFmt(t));
    if (c->r[8]) st32(c->r[8], GXGetTexObjWrapS(t));
    if (c->r[9]) st32(c->r[9], GXGetTexObjWrapT(t));
    if (c->r[10]) st8(c->r[10], GXGetTexObjMipMap(t));
}
