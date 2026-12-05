/* SPDX-License-Identifier: ISC
 * Lightweight procedural Switch 2 tactile UI SFX engine (non-blocking audout).
 */
#include <math.h>
#include <malloc.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifdef __SWITCH__
#include <switch.h>
#endif

#include "switch2_sfx.h"

#define SFX_SAMPLE_RATE 48000
#define SFX_CHANNELS    2
#define SFX_SLOTS       6
#define SFX_MAX_FRAMES  720000 /* 15s cap (theme pack wavs) */


#ifdef __SWITCH__
static bool s_sfx_ready = false;
static bool s_sfx_enabled = true;


static int16_t *s_samples[S2Sfx_Count];
static uint32_t s_frame_counts[S2Sfx_Count];

static void synthMicroTick(int16_t *out, uint32_t frames, float f0, float f1,
                           float decay_ms, float amp);
static void synthSoftDoubleTick(int16_t *out, uint32_t frames, float f0, float f1,
                                uint32_t gap, float amp);

/* (Re)generate the built-in tactile synth sounds, freeing any loaded
 * theme-pack samples. Used at init and when the pack is toggled off. */
static void synthDefaults(void) {
    for (int i = 0; i < S2Sfx_Count; i++) {
        free(s_samples[i]);
        s_samples[i] = NULL;
        s_frame_counts[i] = 0;
    }
    s_frame_counts[S2Sfx_Move]    = 768;  /* 16ms soft tactile tick */
    s_frame_counts[S2Sfx_Confirm] = 1536; /* 32ms gentle double pop */
    s_frame_counts[S2Sfx_Back]    = 960;  /* 20ms soft hollow tock */
    s_frame_counts[S2Sfx_Star]    = 1728; /* 36ms delicate sparkle tap */
    s_frame_counts[S2Sfx_Notification] = 1536;
    s_frame_counts[S2Sfx_Launch] = 1728;

    for (int i = 0; i < S2Sfx_Count; i++) {
        s_samples[i] = malloc(s_frame_counts[i] * SFX_CHANNELS * sizeof(int16_t));
    }
    /* S2Sfx_Pill is intentionally unassigned: no synth fallback, silent
     * unless a theme pack provides a cue for it. */
    free(s_samples[S2Sfx_Pill]);
    s_samples[S2Sfx_Pill] = NULL;
    s_frame_counts[S2Sfx_Pill] = 0;

    if (s_samples[S2Sfx_Move])
        synthMicroTick(s_samples[S2Sfx_Move], s_frame_counts[S2Sfx_Move], 420.0f, 640.0f, 4.2f, 0.085f);
    if (s_samples[S2Sfx_Confirm])
        synthSoftDoubleTick(s_samples[S2Sfx_Confirm], s_frame_counts[S2Sfx_Confirm], 540.0f, 760.0f, 680, 0.095f);
    if (s_samples[S2Sfx_Back])
        synthMicroTick(s_samples[S2Sfx_Back], s_frame_counts[S2Sfx_Back], 460.0f, 290.0f, 5.5f, 0.085f);
    if (s_samples[S2Sfx_Star])
        synthSoftDoubleTick(s_samples[S2Sfx_Star], s_frame_counts[S2Sfx_Star], 740.0f, 1080.0f, 760, 0.090f);
    if (s_samples[S2Sfx_Notification])
        synthSoftDoubleTick(s_samples[S2Sfx_Notification], s_frame_counts[S2Sfx_Notification],
                            620.0f, 930.0f, 820, 0.10f);
    if (s_samples[S2Sfx_Launch])
        synthSoftDoubleTick(s_samples[S2Sfx_Launch], s_frame_counts[S2Sfx_Launch],
                            520.0f, 1240.0f, 900, 0.10f);
}


static AudioOutBuffer s_slots[SFX_SLOTS];
static bool s_slot_busy[SFX_SLOTS];
static S2SfxId s_slot_ids[SFX_SLOTS]; /* event occupying each slot */
/* Playback buffers are allocated per play (theme sounds can be seconds long)
 * and freed when audout releases the slot. */

/* Ultra-short, soft Switch 2-style percussive micro-tick (low volume, warm woody/bubble feel) */
static void synthMicroTick(int16_t *out, uint32_t frames, float f0, float f1,
                           float decay_ms, float amp) {
    const float sr = (float)SFX_SAMPLE_RATE;
    const float att = 0.0008f * sr; /* 0.8ms soft transient */
    const float dec = decay_ms * 0.001f * sr;
    float phase = 0.0f;
    float phase_sub = 0.0f;

    for (uint32_t i = 0; i < frames; i++) {
        float t = (float)i / (float)(frames > 1 ? frames - 1 : 1);
        /* Fast pitch drop/rise curve for tactile "pop/tock" instead of electronic beep */
        float ease = 1.0f - (1.0f - t) * (1.0f - t);
        float freq = f0 + (f1 - f0) * ease;
        phase += 6.2831853f * freq / sr;
        phase_sub += 6.2831853f * (freq * 0.5f) / sr;

        float env = ((float)i < att) ? ((float)i / att) : expf(-((float)i - att) / (dec > 1.0f ? dec : 1.0f));
        if (i + 48 > frames)
            env *= (float)(frames - i) / 48.0f;

        float s = (0.78f * sinf(phase) + 0.22f * sinf(phase_sub)) * env * amp;
        if (s > 0.9f) s = 0.9f;
        if (s < -0.9f) s = -0.9f;
        int16_t v = (int16_t)(s * 32767.0f);
        out[i * 2 + 0] = v;
        out[i * 2 + 1] = v;
    }
}

static void synthSoftDoubleTick(int16_t *out, uint32_t frames, float f_a, float f_b,
                                uint32_t split_frame, float amp) {
    if (split_frame > frames) split_frame = frames / 2;
    synthMicroTick(out, split_frame, f_a, f_a * 1.06f, 5.5f, amp * 0.8f);
    synthMicroTick(out + split_frame * 2, frames - split_frame, f_b, f_b * 1.04f, 8.5f, amp);
}

/* --- Software mixer -------------------------------------------------------- */
/* audout pre-ingests several appended buffers into the DSP lookahead, so
 * queueing whole cue files builds a backlog that keeps ticking after the
 * D-pad is released. Instead, a small mixer thread streams 10ms chunks:
 * voices are cursors into s_samples, so releasing input stops the sound
 * within one chunk, and retriggering resets the cursor in place. */

#define MIX_FRAMES 960 /* 20ms at 48kHz stereo: mixer headroom */
#define MIX_REGION 0x1000 /* audout wants 0x1000-aligned buffer sizes */

typedef struct {
    S2SfxId id;
    uint32_t pos; /* frame index into s_samples[id] */
    float gain;   /* 1.0 normal, lower when tails overlap */
    bool active;
} SfxVoice;

static SfxVoice s_voices[SFX_SLOTS];
static Mutex s_voice_lock;

/* --- Software mixer buffers / thread --------------------------------------- */
static Thread s_mix_thread;
static volatile bool s_mix_running = false;
static AudioOutBuffer s_mix_bufs[2];
static int16_t *s_mix_mem[2];

/* --- Looping BGM: streamed from SD through a small ring buffer ------------
 * The whole track is never loaded into RAM: a 1 MiB ring (~5.5s at 48kHz
 * stereo) holds what is about to play. A low-priority refill thread reads
 * the SD card; the real-time mixer never does, since SD stalls stutter it.
 *
 * Locks, always taken in this order:
 *   s_bgm_io_lock  the file, its read position, and the ring's lifetime.
 *                  Held by the refill thread while it reads, and by SetBgm
 *                  and Exit while they replace or free them.
 *   s_voice_lock   the ring window (base, count), play position and the
 *                  playback parameters, shared with the mixer. Never held
 *                  across SD I/O, so neither the mixer nor switch2SfxPlay
 *                  waits on the card.
 * The refill thread only writes ring frames past base + count, which the
 * mixer does not read; it publishes them by raising count under the lock. */
#define BGM_RING_FRAMES 262144u /* frames; 262144 * 2ch * 2B = 1 MiB */
#define BGM_READ_FRAMES 4096u   /* frames per SD read (~85ms at 48kHz) */
#define BGM_REFILL_SLEEP_NS 50000000ULL /* 50ms between refill passes */

static Mutex s_bgm_io_lock;
static Thread s_bgm_thread;
static volatile bool s_bgm_thread_running = false;

/* Under s_bgm_io_lock. */
static FILE *s_bgm_file;
static uint64_t s_bgm_data_offset;   /* byte offset of PCM data in file */
static uint64_t s_bgm_file_cur;      /* next file frame to read (loops) */

/* Under s_voice_lock (changed only with s_bgm_io_lock held too). */
static uint64_t s_bgm_file_frames;   /* total frames in file */
static uint32_t s_bgm_rate = SFX_SAMPLE_RATE;
static uint32_t s_bgm_ch = 2;
static int16_t *s_bgm_ring;          /* [BGM_RING_FRAMES * s_bgm_ch] */
static uint64_t s_bgm_rb_base;       /* monotonic frame index of first valid frame */
static uint32_t s_bgm_rb_count;      /* valid frames ahead of base */
static uint64_t s_bgm_play_fp;       /* 16.16 fixed-point monotonic play position */
static float s_bgm_volume = 0.5f;
static bool s_bgm_enabled = false;

typedef struct {
    FILE *file;
    uint64_t data_offset;
    uint64_t frames;
    uint32_t rate;
    uint32_t ch;
    int16_t *ring;
} BgmSource;

/* Opens a PCM16 WAV and allocates its ring. Touches no shared state. */
static bool bgmOpen(const char *path, BgmSource *out) {
    FILE *f = fopen(path, "rb");
    if (!f)
        return false;
    unsigned char hdr[12];
    bool ok = false;
    uint32_t rate = 0;
    unsigned ch = 0;
    uint64_t data_offset = 0;
    uint64_t frames = 0;
    if (fread(hdr, 1, 12, f) == 12 && memcmp(hdr, "RIFF", 4) == 0 &&
        memcmp(hdr + 8, "WAVE", 4) == 0)
        ok = true;
    while (ok) {
        unsigned char chunk[8];
        if (fread(chunk, 1, 8, f) != 8)
            break;
        uint32_t size = chunk[4] | (chunk[5] << 8) | (chunk[6] << 16) | ((uint32_t)chunk[7] << 24);
        if (memcmp(chunk, "fmt ", 4) == 0) {
            unsigned char fmt[16];
            const uint32_t want = size < 16 ? size : 16;
            if (fread(fmt, 1, want, f) != want) { ok = false; break; }
            if (size > want) fseek(f, (long)(size - want), SEEK_CUR);
            const unsigned format = fmt[0] | (fmt[1] << 8);
            ch = fmt[2] | (fmt[3] << 8);
            rate = fmt[4] | (fmt[5] << 8) | (fmt[6] << 16) | ((uint32_t)fmt[7] << 24);
            if (format != 1 || (ch != 1 && ch != 2) || rate < 22050 ||
                rate > SFX_SAMPLE_RATE) { ok = false; break; }
        } else if (memcmp(chunk, "data", 4) == 0) {
            data_offset = (uint64_t)ftell(f);
            frames = (ch > 0) ? (size / (2 * ch)) : 0;
            break;
        } else {
            fseek(f, (long)size, SEEK_CUR);
        }
        if (size & 1)
            fseek(f, 1, SEEK_CUR);
    }
    if (!ok || frames == 0 || data_offset == 0) {
        fclose(f);
        return false;
    }
    int16_t *ring = malloc((size_t)BGM_RING_FRAMES * ch * sizeof(int16_t));
    if (!ring) {
        fclose(f);
        return false; /* out of memory: BGM simply stays off */
    }
    *out = (BgmSource){f, data_offset, frames, rate, ch, ring};
    return true;
}

/* Replaces the current track with @p src (or none when NULL), and closes
 * and frees the old one. Caller holds s_bgm_io_lock. */
static void bgmInstall(const BgmSource *src, float volume) {
    mutexLock(&s_voice_lock);
    int16_t *old_ring = s_bgm_ring;
    s_bgm_enabled = src != NULL;
    s_bgm_ring = src ? src->ring : NULL;
    s_bgm_file_frames = src ? src->frames : 0;
    s_bgm_rate = src ? src->rate : SFX_SAMPLE_RATE;
    s_bgm_ch = src ? src->ch : 2;
    s_bgm_rb_base = 0;
    s_bgm_rb_count = 0;
    s_bgm_play_fp = 0;
    if (src)
        s_bgm_volume = (volume > 0.0f && volume <= 1.0f) ? volume : 0.5f;
    mutexUnlock(&s_voice_lock);

    /* The mixer no longer sees the old ring, and the refill thread is kept
     * out by s_bgm_io_lock, so both can go. */
    free(old_ring);
    if (s_bgm_file)
        fclose(s_bgm_file);
    s_bgm_file = src ? src->file : NULL;
    s_bgm_data_offset = src ? src->data_offset : 0;
    s_bgm_file_cur = 0;
}

/* Reads @p frames file frames at the read position into ring slot @p pos,
 * wrapping at the ring's end. Caller holds s_bgm_io_lock only. */
static bool bgmReadInto(uint32_t pos, uint32_t frames, uint32_t ch) {
    const uint32_t first = frames < BGM_RING_FRAMES - pos ? frames : BGM_RING_FRAMES - pos;
    const uint32_t parts[2][2] = {{pos, first}, {0, frames - first}};
    uint64_t file_frame = s_bgm_file_cur;
    for (int i = 0; i < 2; i++) {
        if (!parts[i][1])
            continue;
        const size_t bytes = (size_t)parts[i][1] * ch * 2;
        if (fseek(s_bgm_file, (long)(s_bgm_data_offset + file_frame * ch * 2), SEEK_SET) != 0 ||
            fread(s_bgm_ring + (size_t)parts[i][0] * ch, 1, bytes, s_bgm_file) != bytes)
            return false;
        file_frame += parts[i][1];
    }
    return true;
}

/* Tops up the ring. Caller holds s_bgm_io_lock; s_voice_lock is taken only
 * to read the window and to publish what was read. */
static void bgmRefill(void) {
    for (;;) {
        mutexLock(&s_voice_lock);
        const bool active = s_bgm_file && s_bgm_ring && s_bgm_enabled && s_bgm_file_frames;
        /* base + count only moves here: the mixer's drops move base up and
         * count down together, so the write position is stable, and the
         * free space can only grow while the read runs unlocked. */
        const uint64_t end = s_bgm_rb_base + s_bgm_rb_count;
        const uint32_t space = BGM_RING_FRAMES - s_bgm_rb_count;
        const uint64_t file_frames = s_bgm_file_frames;
        const uint32_t ch = s_bgm_ch;
        mutexUnlock(&s_voice_lock);
        if (!active || space < BGM_READ_FRAMES)
            return;

        uint32_t want = BGM_READ_FRAMES;
        const uint64_t file_left = file_frames - s_bgm_file_cur;
        if (want > file_left)
            want = (uint32_t)file_left; /* stop at the loop point */

        const bool ok = bgmReadInto((uint32_t)(end % BGM_RING_FRAMES), want, ch);
        mutexLock(&s_voice_lock);
        if (ok)
            s_bgm_rb_count += want;
        else
            s_bgm_enabled = false; /* I/O error: stop BGM rather than spinning */
        mutexUnlock(&s_voice_lock);
        if (!ok)
            return;
        s_bgm_file_cur += want;
        if (s_bgm_file_cur >= file_frames)
            s_bgm_file_cur = 0; /* loop */
    }
}

static void bgmRefillThread(void *arg) {
    (void)arg;
    while (s_bgm_thread_running) {
        mutexLock(&s_bgm_io_lock);
        bgmRefill();
        mutexUnlock(&s_bgm_io_lock);
        svcSleepThread(BGM_REFILL_SLEEP_NS);
    }
}

static void sfxMixChunk(int16_t *out) {
    memset(out, 0, MIX_FRAMES * SFX_CHANNELS * sizeof(int16_t));
    mutexLock(&s_voice_lock);

    /* Looping BGM first, underneath every SFX voice. Fixed-point phase
     * accumulation handles any file rate; the ring is an infinite looped
     * stream so no seam wrap is needed here. */
    if (s_bgm_enabled && s_bgm_ring && s_bgm_file_frames) {
        const uint32_t step = (uint32_t)((uint64_t)s_bgm_rate << 16) / SFX_SAMPLE_RATE;
        for (uint32_t f = 0; f < MIX_FRAMES; f++) {
            const uint64_t i0 = s_bgm_play_fp >> 16;
            const uint64_t i1 = i0 + 1;
            if (i0 < s_bgm_rb_base || i1 >= (s_bgm_rb_base + s_bgm_rb_count))
                break; /* underrun: leave rest silent */
            const float frac = (float)(s_bgm_play_fp & 0xffff) / 65536.0f;
            const int16_t *a = &s_bgm_ring[(size_t)(i0 % BGM_RING_FRAMES) * s_bgm_ch];
            const int16_t *b = &s_bgm_ring[(size_t)(i1 % BGM_RING_FRAMES) * s_bgm_ch];
            int32_t l = (int32_t)(a[0] + (b[0] - a[0]) * frac);
            int32_t r = s_bgm_ch == 2
                ? (int32_t)(a[1] + (b[1] - a[1]) * frac)
                : l; /* mono: duplicate to both channels */
            out[f * 2 + 0] += (int16_t)(l * s_bgm_volume);
            out[f * 2 + 1] += (int16_t)(r * s_bgm_volume);
            s_bgm_play_fp += step;
        }
        /* Drop consumed frames from ring window. */
        const uint64_t played = s_bgm_play_fp >> 16;
        if (played > s_bgm_rb_base) {
            uint32_t drop = (uint32_t)(played - s_bgm_rb_base);
            if (drop > s_bgm_rb_count) drop = s_bgm_rb_count;
            s_bgm_rb_base += drop;
            s_bgm_rb_count -= drop;
        }
    }
    for (int v = 0; v < SFX_SLOTS; v++) {
        if (!s_voices[v].active)
            continue;
        const S2SfxId id = s_voices[v].id;
        const int16_t *src = s_samples[id];
        const uint32_t frames = s_frame_counts[id];
        if (!src || !frames) {
            s_voices[v].active = false;
            continue;
        }
        const uint32_t p = s_voices[v].pos;
        for (uint32_t f = 0; f < MIX_FRAMES && p + f < frames; f++) {
            /* 3ms (144-frame) fade-in guards against click transients */
            float g = s_voices[v].gain;
            if (p + f < 144)
                g *= (float)(p + f + 1) / 144.0f;
            int32_t l = out[f * 2 + 0] + (int32_t)(src[(p + f) * 2 + 0] * g);
            int32_t r = out[f * 2 + 1] + (int32_t)(src[(p + f) * 2 + 1] * g);
            if (l > 32767) l = 32767; else if (l < -32768) l = -32768;
            if (r > 32767) r = 32767; else if (r < -32768) r = -32768;
            out[f * 2 + 0] = (int16_t)l;
            out[f * 2 + 1] = (int16_t)r;
        }
        s_voices[v].pos += MIX_FRAMES;
        if (s_voices[v].pos >= frames)
            s_voices[v].active = false;
    }
    mutexUnlock(&s_voice_lock);
}

static void sfxMixThread(void *arg) {
    (void)arg;
    for (int i = 0; i < 2; i++) {
        sfxMixChunk(s_mix_mem[i]);
        s_mix_bufs[i].next = NULL;
        s_mix_bufs[i].buffer = s_mix_mem[i];
        s_mix_bufs[i].buffer_size = MIX_REGION;
        s_mix_bufs[i].data_size = MIX_FRAMES * SFX_CHANNELS * sizeof(int16_t);
        s_mix_bufs[i].data_offset = 0;
        audoutAppendAudioOutBuffer(&s_mix_bufs[i]);
    }
    while (s_mix_running) {
        AudioOutBuffer *released = NULL;
        u32 released_count = 0;
        if (R_FAILED(audoutWaitPlayFinish(&released, &released_count, UINT64_MAX)))
            break;
        if (!s_mix_running)
            break;
        /* Refill the buffer audout actually released -- assuming a fixed
         * alternation desyncs the queue and stutters the stream. count can
         * be 2 when both buffers finished while we were blocked: refill
         * both, released one first to preserve FIFO order. */
        int first = -1;
        for (int i = 0; i < 2; i++) {
            if (released == &s_mix_bufs[i]) {
                first = i;
                break;
            }
        }
        if (first < 0)
            continue;
        sfxMixChunk(s_mix_mem[first]);
        s_mix_bufs[first].data_size = MIX_FRAMES * SFX_CHANNELS * sizeof(int16_t);
        audoutAppendAudioOutBuffer(&s_mix_bufs[first]);
        if (released_count == 2) {
            const int second = first ^ 1;
            sfxMixChunk(s_mix_mem[second]);
            s_mix_bufs[second].data_size = MIX_FRAMES * SFX_CHANNELS * sizeof(int16_t);
            audoutAppendAudioOutBuffer(&s_mix_bufs[second]);
        }
    }
}

void switch2SfxInit(void) {
    if (s_sfx_ready)
        return;

    if (R_FAILED(audoutInitialize()))
        return;
    if (R_FAILED(audoutStartAudioOut())) {
        audoutExit();
        return;
    }

    mutexInit(&s_voice_lock);
    for (int i = 0; i < SFX_SLOTS; i++) {
        s_voices[i].id = S2Sfx_Count;
        s_voices[i].pos = 0;
        s_voices[i].gain = 1.0f;
        s_voices[i].active = false;
    }
    for (int i = 0; i < 2; i++) {
        s_mix_mem[i] = memalign(0x1000, MIX_REGION);
        if (!s_mix_mem[i]) {
            audoutExit();
            return;
        }
        memset(s_mix_mem[i], 0, MIX_REGION);
    }

    synthDefaults();
    s_sfx_ready = true;
    s_mix_running = true;
    if (R_FAILED(threadCreate(&s_mix_thread, sfxMixThread, NULL, NULL, 0x4000, 0x2C, -2))) {
        s_mix_running = false;
        s_sfx_ready = false;
        audoutExit();
        return;
    }
    if (R_FAILED(threadStart(&s_mix_thread))) {
        s_mix_running = false;
        s_sfx_ready = false;
        threadClose(&s_mix_thread);
        audoutExit();
        return;
    }

    /* BGM refill: below the mixer's priority (0x2C), so SD reads never
     * delay a mix. Without it BGM stays off; SFX still work. */
    mutexInit(&s_bgm_io_lock);
    s_bgm_thread_running = true;
    if (R_FAILED(threadCreate(&s_bgm_thread, bgmRefillThread, NULL, NULL, 0x4000, 0x3B, -2))) {
        s_bgm_thread_running = false;
    } else if (R_FAILED(threadStart(&s_bgm_thread))) {
        s_bgm_thread_running = false;
        threadClose(&s_bgm_thread);
    }
}

void switch2SfxExit(void) {
    if (!s_sfx_ready)
        return;

    if (s_bgm_thread_running) {
        s_bgm_thread_running = false;
        threadWaitForExit(&s_bgm_thread);
        threadClose(&s_bgm_thread);
    }
    s_mix_running = false;
    audoutFlushAudioOutBuffers(NULL); /* unblock the mixer's wait */
    threadWaitForExit(&s_mix_thread);
    threadClose(&s_mix_thread);
    mutexLock(&s_bgm_io_lock);
    bgmInstall(NULL, 0.0f);
    mutexUnlock(&s_bgm_io_lock);
    for (int i = 0; i < 2; i++) {
        free(s_mix_mem[i]);
        s_mix_mem[i] = NULL;
    }
    for (int i = 0; i < S2Sfx_Count; i++) {
        free(s_samples[i]);
        s_samples[i] = NULL;
    }
    audoutExit();
    s_sfx_ready = false;
}

void switch2SfxSetEnabled(bool enabled) {
    s_sfx_enabled = enabled;
}

void switch2SfxResetSynth(void) {
    if (!s_sfx_ready)
        return;
    mutexLock(&s_voice_lock);
    for (int i = 0; i < SFX_SLOTS; i++)
        s_voices[i].active = false;
    synthDefaults();
    mutexUnlock(&s_voice_lock);
}

void switch2SfxSetSample(S2SfxId id, int16_t *samples, uint32_t frames) {
    if (!s_sfx_ready || (int)id < 0 || id >= S2Sfx_Count || !samples ||
        frames == 0 || frames > SFX_MAX_FRAMES)
        return;
    mutexLock(&s_voice_lock);
    for (int i = 0; i < SFX_SLOTS; i++) {
        if (s_voices[i].active && s_voices[i].id == id)
            s_voices[i].active = false;
    }
    free(s_samples[id]);
    s_samples[id] = samples;
    s_frame_counts[id] = frames;
    mutexUnlock(&s_voice_lock);
}

void switch2SfxSetBgm(const char *wav_path, float volume) {
    if (!s_sfx_ready)
        return;
    /* The old track stops at once; the new one is opened and prefilled
     * without holding s_voice_lock, so SFX keep mixing meanwhile. */
    mutexLock(&s_bgm_io_lock);
    bgmInstall(NULL, 0.0f);
    BgmSource src;
    if (s_bgm_thread_running && wav_path && bgmOpen(wav_path, &src)) {
        bgmInstall(&src, volume);
        bgmRefill(); /* prefill so playback starts without an underrun */
    }
    mutexUnlock(&s_bgm_io_lock);
}

void switch2SfxSetBgmEnabled(bool enabled) {
    if (!s_sfx_ready)
        return;
    mutexLock(&s_voice_lock);
    if (!s_bgm_ring)
        enabled = false;
    s_bgm_enabled = enabled;
    mutexUnlock(&s_voice_lock);
}

int switch2SfxBgmActive(void) {
    return (s_bgm_ring && s_bgm_enabled && s_bgm_file_frames) ? 1 : 0;
}

void switch2SfxPlay(S2SfxId id) {
    if (!s_sfx_ready || !s_sfx_enabled || id < 0 || id >= S2Sfx_Count ||
        !s_samples[id])
        return;

    if (id == S2Sfx_Move || id == S2Sfx_Pill) {
        /* 70ms debounce, under the 83ms input repeat rate */
        static u64 s_last_nav_tick = 0;
        const u64 now = armGetSystemTick();
        if (now - s_last_nav_tick < armNsToTicks(70000000ULL))
            return;
        s_last_nav_tick = now;
    }

    mutexLock(&s_voice_lock);
    if (id == S2Sfx_Move || id == S2Sfx_Pill) {
        /* Polyphonic nav overlap (PS4 ripple): let the previous tick's decay
         * ring out underneath the new one, up to 3 concurrent nav voices.
         * Overlapped voices duck to 0.85 gain; past the cap, steal the
         * oldest (largest pos). */
        int nav_count = 0, free_slot = -1, oldest = -1;
        uint32_t oldest_pos = 0;
        for (int v = 0; v < SFX_SLOTS; v++) {
            if (!s_voices[v].active) {
                if (free_slot < 0)
                    free_slot = v;
                continue;
            }
            if (s_voices[v].id == S2Sfx_Move || s_voices[v].id == S2Sfx_Pill) {
                nav_count++;
                if (s_voices[v].pos >= oldest_pos) {
                    oldest_pos = s_voices[v].pos;
                    oldest = v;
                }
            }
        }
        const bool overlapped = nav_count > 0;
        int slot = free_slot;
        if (nav_count >= 3 || slot < 0)
            slot = oldest; /* steal the furthest-progressed nav voice */
        if (slot >= 0) {
            s_voices[slot].id = id;
            s_voices[slot].pos = 0;
            s_voices[slot].gain = overlapped ? 0.85f : 1.0f;
            s_voices[slot].active = true;
        }
    } else {
        for (int v = 0; v < SFX_SLOTS; v++) {
            if (!s_voices[v].active) {
                s_voices[v].id = id;
                s_voices[v].pos = 0;
                s_voices[v].gain = 1.0f;
                s_voices[v].active = true;
                break;
            }
        }
    }
    mutexUnlock(&s_voice_lock);
}


#else
/* Non-Switch builds: stubs (the engine is Switch audout-only). */
void switch2SfxInit(void) {}
void switch2SfxExit(void) {}
void switch2SfxSetEnabled(bool enabled) { (void)enabled; }
void switch2SfxResetSynth(void) {}
void switch2SfxSetSample(S2SfxId id, int16_t *samples, uint32_t frames) { (void)id; (void)samples; (void)frames; }
void switch2SfxSetBgm(const char *wav_path, float volume) { (void)wav_path; (void)volume; }
void switch2SfxSetBgmEnabled(bool enabled) { (void)enabled; }
void switch2SfxPlay(S2SfxId id) { (void)id; }
#endif
