/* autodrums_dsp.h - drum-machine core.
 *
 * Pure C, no Qt/SDL: a sample-accurate 7x16 step sequencer (steps/min tempo,
 * swing, random skip/silence), 32 voices playing per-lane samples (WAV,
 * resampled by rate ratio with linear interpolation) or the built-in synth
 * kit, live-generated saw voices, delayed pad taps, and a look-ahead
 * brickwall limiter.  Takes interleaved stereo in/out: the input passes
 * through and the drums are added on top, so the plugin works as a sink
 * chain over system audio or as a rack slot (like hurusampler/hurukey).
 * No allocation in process() except a deferred sample reload (see .c).
 */
#ifndef AUTODRUMS_DSP_H
#define AUTODRUMS_DSP_H

#include <stddef.h>
#include <stdint.h>

#include "autodrums_shared.h"
#include "glue_clock.h"

#define AD_MAX_VOICES 32
#define AD_MAX_PENDING 32
#define AD_LOOKAHEAD_MS 5.0f
#define AD_LIMIT_RELEASE_MS 60.0f

enum { AD_VOICE_SAMPLE = 0, AD_VOICE_SAW = 1 };

typedef struct {
    int active;
    int kind;               /* AD_VOICE_SAMPLE / AD_VOICE_SAW */
    int lane;               /* sample lane, -1 for saw */
    unsigned long long age;
    /* sample playback (snapshot of the lane buffer at trigger time) */
    const float *left, *right;
    int mono;
    int rate;
    long frames;
    double pos;             /* source frame position */
    double inc;             /* source frames per output frame */
    float gain;             /* velocity * lane_vol at trigger (saw: 0.8) */
    /* live saw generation */
    long saw_i;             /* sample index within the 180 ms note */
    long saw_frames;
    double saw_period;
    double saw_prev;
    double saw_alpha;
    double saw_env_c;       /* exp(-t*4) coefficient, per sample */
} AdVoice;

typedef struct {
    int active;
    long frames_left;
    int kind;               /* 0 = lane sample, 1 = kick synth, 2 = saw (a = freq) */
    int lane;
    float velocity;
    uint32_t a;
} AdPending;

typedef struct {
    int valid;
    int mono;
    int rate;
    long frames;
    float *left, *right;
    char path[AD_PATH_MAX];
    unsigned long long epoch;   /* last reload_epoch applied */
} AdSample;

typedef struct {
    int fs, ch;
    int inited;
    int prm_valid;
    AdParams prm;

    float master_s;             /* smoothed master (snapped on first set_params) */
    float ceiling_lin;

    /* sequencer state */
    int step;                   /* next step index to play */
    double frames_to_next_step; /* samples until the next tick, <= 0 = due now;
                                 * carries its fractional part across steps */
    uint32_t rng;               /* xorshift32 state (skip/silence/saw picks) */
    unsigned int current_step;  /* 0..15: the step just played */
    unsigned int step_serial;   /* ++ on every step tick */
    unsigned int hit_mask;      /* bitmask of lanes on the last tick */
    int playing_prev;           /* transport edge detection */

    /* Optional master clock follower: when clock_linked is set, the
     * transport/tempo/swing come from the shared hururack clock and the
     * 16th-step grid is phase-locked to its monotonic anchor. */
    int clock_linked;
    GlueClock clock;
    long long clock_now_ns;
    unsigned long long clock_epoch;
    double clock_beat;

    /* look-ahead limiter (same shape as hurusampler/hurukey) */
    int la_w, la_size;
    float *dl_l, *dl_r;
    unsigned long long lim_t;
    float *dq_val;
    long long *dq_idx;
    int dq_head, dq_len, dq_cap;
    float lim_gain;
    float lim_att, lim_rel;
    float lim_gr_db;            /* worst limiter reduction last process call, <= 0 */

    AdVoice voices[AD_MAX_VOICES];
    AdPending pending[AD_MAX_PENDING];
    AdSample lanes[AD_LANES];   /* selected sample (or synth) per lane */
    AdSample synth[AD_LANES];   /* built-in synth kit, always retained */
    unsigned long long voice_counter;

    /* deferred lane reloads: path/epoch changed while a voice of that lane
     * was still sounding, so freeing the old buffer had to wait. */
    int reload_pending[AD_LANES];
    char reload_path[AD_LANES][AD_PATH_MAX];
    unsigned long long reload_epoch[AD_LANES];
} AdState;

int  ad_dsp_init(AdState *s, int fs, int ch);
void ad_dsp_free(AdState *s);
void ad_dsp_set_params(AdState *s, const AdParams *p);
void ad_dsp_event(AdState *s, const AdEvent *e);
void ad_dsp_process(AdState *s, float *buf, int frames);
/* Feed the shared master clock snapshot (NULL/inactive = standalone).  The
 * plugin calls this once per audio chunk with CLOCK_MONOTONIC now_ns; tests
 * can call it with a synthetic time origin.  On epoch changes it re-anchors
 * `step`/`frames_to_next_step` to the clock's absolute 16th-note grid. */
void ad_dsp_set_clock(AdState *s, const GlueClock *clock, long long now_ns);

/* helpers for CLI/harness/tools */
const char *ad_lane_name(int lane);   /* "kick","snare","hat","crash","tom","ride","ophat" */
int  ad_lane_count(void);             /* 7 */
int  ad_step_count(void);             /* 16 */
int  ad_dsp_active_voices(const AdState *s);
/* generated synth kit: fill left/right with malloc'd stereo float buffers (caller frees),
 * returns 0 ok. lane 0..6 as above; also used for the CLI --render / tests. */
int  ad_synth_fill(int lane, int fs, float **left, float **right, long *frames);

#endif
