/* autodrums_shared.h - the GUI/CLI <-> plugin live state for autodrums.
 *
 * Same pattern as the rest of the suite (hurusampler_shared.h): one mmap'd
 * file in $XDG_RUNTIME_DIR/autodrums-<uid>.shared (or $AUTODRUMS_SHARED):
 *   - the full drum-machine parameters (tempo, swing, the random amounts,
 *     the 7x16 grid, per-lane volumes and sample paths), written under a
 *     seqlock (`seq`);
 *   - a small MPSC event ring for pad presses / generated keys from the
 *     window, the CLI (--push-pad/--push-kick/--push-saw) and tests;
 *   - what the plugin is doing (pseq): running/bypassed, frame count, the
 *     current sequencer step, levels, limiter gain reduction, voice count
 *     and the input/output spectrum bins.
 */
#ifndef AUTODRUMS_SHARED_H
#define AUTODRUMS_SHARED_H

#include <stddef.h>
#include <stdint.h>

#include "glue_spectrum.h"

#define AD_LANES        7
#define AD_STEPS        16
#define AD_PATH_MAX     512
#define AD_BINS         GLUE_BINS      /* 96 */
#define AD_FFT_N        GLUE_FFT_N     /* 4096 */
#define AD_SHARED_MAGIC 0x41444D31u    /* "ADM1" */
#define AD_SCHEMA       1u
#define AD_SHARED_SIZE  (1u * 1024u * 1024u)

typedef struct {
    double bpm;              /* 20..1000 steps/min (musical BPM = bpm/4; 500 = 125 BPM) */
    double swing;            /* 0..0.5 */
    float skip_amount;       /* 0..1 */
    float silence_amount;    /* 0..1 */
    float samples_amount;    /* 0..1 (GUI-driven sample swapping; plugin ignores it for audio) */
    float lane_vol[AD_LANES];/* 0..1 */
    float master;            /* 0..1 */
    float ceiling;           /* dBFS, -12..0 */
    int playing;             /* 0/1 transport */
    uint32_t seed;           /* RNG seed for skip/silence (params default 1; GUI randomises) */
    char grid[AD_LANES][AD_STEPS];            /* per lane: lane char lower=hit, upper=accent, ' '=empty */
    char sample_path[AD_LANES][AD_PATH_MAX];  /* "" = built-in synth kit for that lane */
    unsigned long long reload_epoch[AD_LANES];/* bump to force reloading sample_path[lane] */
} AdParams;

/* event ring: GUI/CLI -> plugin (pad presses, generated keys) */
#define AD_EVENT_RING 64
enum {
    AD_EV_PAD = 1,   /* a = pad 0..6 (lane hit, velocity 1.0) or 7 = delayed snare (0/90/180/270 ms, vel 1/.5/.25/.125) */
    AD_EV_KICK,      /* trigger the built-in kick synth (a = velocity 0..127, 0 => 1.0) */
    AD_EV_SAW,       /* generated saw bass: a = freq Hz (0 => pick from the bass list using the RNG) */
    AD_EV_ALL_OFF    /* stop all voices immediately */
};
typedef struct { uint32_t type, a, b; } AdEvent;

typedef struct {
    unsigned int magic;
    int fs;
    uint32_t schema;
    volatile unsigned int seq;      /* params written under seq */
    AdParams params;
    volatile unsigned int pseq;     /* published state written under pseq */
    int running;
    int bypassed;
    unsigned long long frames;
    unsigned int current_step;      /* 0..15: the step just advanced/played */
    unsigned int step_serial;       /* ++ on every step tick (GUI detects steps with it) */
    unsigned int hit_mask;          /* bitmask of lanes triggered on that step */
    float in_level_db, out_level_db;
    float lim_gain_db;              /* worst limiter reduction last block, <= 0 */
    int voices;
    float in_bins_db[AD_BINS];
    float out_bins_db[AD_BINS];
    volatile unsigned int ev_lock, ev_head, ev_tail;
    AdEvent ev[AD_EVENT_RING];
    /* Master clock follower state (appended so existing offsets/schema stay
     * valid; an older file simply reads zero here). Published under pseq. */
    int clock_linked;               /* 1 while following the hururack clock */
    int clock_playing;
    double clock_bpm;               /* musical BPM from the clock, 0 off */
    double clock_swing;
    double clock_beat;              /* clock position (quarter notes) */
    unsigned long long clock_epoch;
} AdShared;

#ifdef __cplusplus
extern "C" {
#endif

/* Default path: $AUTODRUMS_SHARED if set, else
 * $XDG_RUNTIME_DIR/autodrums-<uid>.shared. */
int ad_shared_default_path(char *buf, size_t n);
AdShared *ad_shared_open(const char *path, int create);
void ad_shared_close(AdShared *sh);
int ad_shared_initialised(const AdShared *sh);
int ad_shared_read_params(const AdShared *sh, AdParams *out);
void ad_shared_write_params(AdShared *sh, const AdParams *in);

/* Ring helpers: push is safe from several processes, pop only from the audio
 * thread.  push returns 1 if queued, 0 if the ring was full/busy (dropped). */
int ad_shared_push_event(AdShared *sh, const AdEvent *e);
int ad_shared_pop_event(AdShared *sh, AdEvent *out);

/* Factory defaults / clamp (shared by DSP, CLI and GUI). */
void ad_params_default(AdParams *p);
void ad_params_clamp(AdParams *p);

#ifdef __cplusplus
}
#endif
#endif
