/* The console's hardware audio stream (Metroid Prime's music): the drive reads an ADPCM track by itself and the audio
   interface mixes it in, 48 kHz stereo, at the AI's stream volumes, round and round until the game prepares another
   one (played next), stops it at its end or cancels it. Here: decoded on ai_poll's clock into an SDL stream. */
#include <SDL3/SDL.h>
#include "runtime.h"

typedef struct { uint64_t start; uint32_t len; } Track;
static Track cur, next;
static uint32_t pos;
static int playing, stop_at_end;
static uint8_t vol[2];
static int hist[2][2];
static uint32_t stream_cb, trigger;
static uint32_t count_base;
static uint64_t count_since; /* SDL ns, while playing */

static uint32_t sample_count(void) {
    return count_base + (playing ? (uint32_t)((SDL_GetTicksNS() - count_since) * 48 / 1000000) : 0);
}

static void decode(const uint8_t* b, int16_t* out) {
    static const int k1[4] = {0, 0x3C, 0x73, 0x62}, k2[4] = {0, 0, 0x34, 0x37};
    for (int i = 0; i < 28; i++)
        for (int ch = 0; ch < 2; ch++) {
            int q = b[ch], f = q >> 4 & 3, *h = hist[ch];
            int nib = ch ? b[4 + i] >> 4 : b[4 + i] & 15;
            int p = (h[0] * k1[f] - h[1] * k2[f] + 0x20) >> 6;
            p = p < -0x200000 ? -0x200000 : p > 0x1FFFFF ? 0x1FFFFF : p;
            int s = ((((int16_t)(nib << 12)) >> (q & 15)) * 64) + p;
            h[1] = h[0];
            h[0] = s;
            s = s >= 0 ? (s + 0x20) >> 6 : -((-s + 0x20) >> 6);
            s = s < -32768 ? -32768 : s > 32767 ? 32767 : s;
            out[2 * i + ch] = (int16_t)(s * vol[ch] / 255);
        }
}

/* called from ai_poll */
void dtk_poll(void) {
    static SDL_AudioStream* out;
    static int paused;
    if (!playing || !cur.len) {
        if (out && !paused) SDL_ClearAudioStream(out);
        paused = 1;
    } else {
        paused = 0;
        if (!out && SDL_InitSubSystem(SDL_INIT_AUDIO)) {
            SDL_AudioSpec spec = {SDL_AUDIO_S16, 2, 48000};
            out = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
            if (out) SDL_ResumeAudioStreamDevice(out);
        }
        extern void host_volume_on(SDL_AudioStream* s); /* natives_ai_dsp.c */
        if (out) host_volume_on(out);
        while (out && cur.len && SDL_GetAudioStreamQueued(out) < 48000 * 4 / 10) {
            uint8_t raw[32 * 16];
            int16_t pcm[16 * 56];
            uint32_t n = cur.len - pos < sizeof raw ? (cur.len - pos) & ~31u : sizeof raw;
            if (n && disc_read(raw, cur.start + pos, n)) {
                for (uint32_t i = 0; i < n / 32; i++) decode(raw + 32 * i, pcm + 56 * i);
                SDL_PutAudioStreamData(out, pcm, (int)(n / 32 * 56 * sizeof *pcm));
            }
            pos += sizeof raw;
            if (pos >= cur.len) {
                pos = 0;
                memset(hist, 0, sizeof hist);
                if (next.len) cur = next, next.len = 0;
                else if (stop_at_end) cur.len = 0, stop_at_end = 0;
            }
        }
    }
    if (trigger && stream_cb && playing && sample_count() >= trigger) {
        ppc_defer(stream_cb, trigger, 0);
        trigger = 0;
    }
}

static void prepare(uint64_t start, uint32_t len) {
    Track t = {start, len};
    if (cur.len) { next = t; stop_at_end = 0; return; }
    cur = t;
    pos = 0;
    memset(hist, 0, sizeof hist);
}
/* DVDPrepareStreamAsync(fileInfo, length, offset, callback): a file's track; DVDPrepareStreamAbsAsync: the disc's */
PPC_NATIVE(DVDPrepareStreamAsync) {
    uint32_t info = c->r[3], len = c->r[4], off = c->r[5];
    if (!len) len = ld32(info + 0x34) - off;
    prepare((uint64_t)ld32(info + 0x30) + off, len);
    st32(info + 0x0C, 0);
    ppc_defer(c->r[6], 0, info);
    c->r[3] = 1;
}
/* (block, length, disc offset, callback) */
PPC_NATIVE_LATE(DVDPrepareStreamAbsAsync) {
    prepare(c->r[5], c->r[4]);
    st32(c->r[3] + 0x0C, 0);
    ppc_defer(c->r[6], 0, c->r[3]);
    c->r[3] = 1;
}
PPC_NATIVE(DVDCancelStreamAsync) {
    cur.len = next.len = 0;
    stop_at_end = 0;
    st32(c->r[3] + 0x0C, 0);
    ppc_defer(c->r[4], 0, c->r[3]);
    c->r[3] = 1;
}
PPC_NATIVE(DVDCancelStream) { cur.len = next.len = 0; stop_at_end = 0; c->r[3] = 0; }
PPC_NATIVE(DVDStopStreamAtEndAsync) {
    stop_at_end = 1;
    st32(c->r[3] + 0x0C, 0);
    ppc_defer(c->r[4], 0, c->r[3]);
    c->r[3] = 1;
}
PPC_NATIVE(DVDGetStreamPlayAddrAsync) {
    st32(c->r[3] + 0x0C, 0);
    ppc_defer(c->r[4], cur.len ? (uint32_t)(cur.start + pos) : 0, c->r[3]);
    c->r[3] = 1;
}
PPC_NATIVE(DVDGetStreamErrorStatusAsync) {
    st32(c->r[3] + 0x0C, 0);
    ppc_defer(c->r[4], cur.len != 0, c->r[3]);
    c->r[3] = 1;
}
/* the forms that wait (Street Hoops) */
PPC_NATIVE_LATE(DVDStopStreamAtEnd) { stop_at_end = 1; c->r[3] = 0; }
PPC_NATIVE_LATE(DVDGetStreamPlayAddr) { c->r[3] = cur.len ? (uint32_t)(cur.start + pos) : 0; }
PPC_NATIVE_LATE(DVDGetStreamErrorStatus) { c->r[3] = cur.len != 0; }

PPC_NATIVE(AISetStreamPlayState) {
    int on = c->r[3] != 0;
    if (on == playing) return;
    count_base = sample_count();
    count_since = SDL_GetTicksNS();
    playing = on;
}
PPC_NATIVE(AIGetStreamPlayState) { c->r[3] = (uint32_t)playing; }
PPC_NATIVE(AISetStreamVolLeft) { vol[0] = (uint8_t)c->r[3]; }
PPC_NATIVE(AISetStreamVolRight) { vol[1] = (uint8_t)c->r[3]; }
PPC_NATIVE(AIGetStreamVolLeft) { c->r[3] = vol[0]; }
PPC_NATIVE(AIGetStreamVolRight) { c->r[3] = vol[1]; }
PPC_NATIVE(AISetStreamSampleRate) { (void)c; }
PPC_NATIVE(AIGetStreamSampleRate) { c->r[3] = 1; }
PPC_NATIVE(AIGetStreamSampleCount) { c->r[3] = sample_count(); }
PPC_NATIVE(AIResetStreamSampleCount) { (void)c; count_base = 0; count_since = SDL_GetTicksNS(); }
PPC_NATIVE(AISetStreamTrigger) { trigger = c->r[3]; }
PPC_NATIVE(AIRegisterStreamCallback) { uint32_t old = stream_cb; stream_cb = c->r[3]; c->r[3] = old; }
