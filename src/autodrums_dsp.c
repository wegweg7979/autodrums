/* autodrums_dsp.c - drum-machine core.  See autodrums_dsp.h.
 *
 * Ported from the v1 Qt/SDL app's engine (core.cpp): the same 7x16 grid and
 * default pattern, steps/min tempo with swing on the played step, random
 * skip (shift the pattern read by one step) and random silence (rest the
 * step), accented hits louder with the 100 ms accented-kick echo, the
 * synthesized kit, and the generated saw/kick keys.  The one behaviour that
 * deliberately stays out of this core is samples_amount: the GUI owns the
 * sample library and does the swapping on step ticks.
 */
#include "autodrums_dsp.h"
#include "autodrums_wav.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static const char *const ad_lane_names[AD_LANES] = {
    "kick", "snare", "hat", "crash", "tom", "ride", "ophat"
};

/* The v1 bass list for the generated saw (x4 in playSaw). */
static const double ad_bass_freqs[12] = {
    16.35, 17.32, 18.35, 19.45, 20.60, 21.83,
    23.12, 24.50, 25.96, 27.50, 29.14, 30.87
};

/* ---- deterministic RNG (xorshift32; the synth kit uses its own) ---- */

static void ad_seed_rng(AdState *s, uint32_t seed)
{
    s->rng = seed ? seed : 0x2545F491u;
}

static uint32_t ad_rng_next(AdState *s)
{
    uint32_t x = s->rng;
    if (!x) x = 0x2545F491u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    s->rng = x;
    return x;
}

static double ad_roll(AdState *s)
{
    /* [0,1): a roll against an amount of 1.0 always wins. */
    return (double)(ad_rng_next(s) >> 8) * (1.0 / 16777216.0);
}

/* ---- synth kit (float port of synthBufferForLane/kickBuffer) ---- */

typedef struct {
    uint32_t rng;
    double lp;
} AdNoise;

static double ad_noise_white(AdNoise *n)
{
    uint32_t x = n->rng;
    if (!x) x = 0x2545F491u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    n->rng = x;
    return (double)(x >> 8) * (1.0 / 8388608.0) - 1.0; /* [-1,1) */
}

static double ad_noise_high(AdNoise *n, double alpha)
{
    const double x = ad_noise_white(n);
    n->lp += alpha * (x - n->lp);
    return x - n->lp;
}

/* v1 clampSample scaled int16 by 30000, played back /32768. */
static float ad_scale(double v)
{
    if (v > 1.0) v = 1.0;
    else if (v < -1.0) v = -1.0;
    return (float)(v * (30000.0 / 32768.0));
}

static void ad_apply_fades(float *l, float *r, long frames, long fade)
{
    long n = fade < frames / 2 ? fade : frames / 2;
    for (long i = 0; i < n; ++i) {
        const double g = n > 0 ? (double)i / (double)n : 1.0;
        l[i] = (float)(l[i] * g);
        r[i] = (float)(r[i] * g);
        const long j = frames - 1 - i;
        l[j] = (float)(l[j] * g);
        r[j] = (float)(r[j] * g);
    }
}

int ad_synth_fill(int lane, int fs, float **left, float **right, long *frames)
{
    if (left) *left = NULL;
    if (right) *right = NULL;
    if (frames) *frames = 0;
    if (!left || !right || !frames) return -1;
    if (lane < 0 || lane >= AD_LANES) return -1;
    if (fs < 8000) fs = 48000;

    double seconds = 0.28;
    switch (lane) {
    case 0: seconds = 0.28; break;
    case 1: seconds = 0.22; break;
    case 2: seconds = 0.06; break;
    case 3: seconds = 1.2; break;
    case 4: seconds = 0.35; break;
    case 5: seconds = 0.9; break;
    case 6: seconds = 0.4; break;
    }
    const long n = (long)((double)fs * seconds);
    if (n <= 0) return -1;
    float *L = (float *)calloc((size_t)n, sizeof(float));
    float *R = (float *)calloc((size_t)n, sizeof(float));
    if (!L || !R) { free(L); free(R); return -1; }

    const uint32_t seed_l = 1000u + (uint32_t)lane * 7919u;
    if (lane == 0) { /* kick */
        AdNoise noise = { 12345u, 0.0 };
        double phase = 0.0;
        for (long i = 0; i < n; ++i) {
            const double t = (double)i / (double)fs;
            const double freq = 42.0 + 100.0 * exp(-t * 9.0);
            phase += 2.0 * M_PI * freq / (double)fs;
            const double env = exp(-t * 10.0);
            const double click = 0.25 * exp(-t * 70.0) * ad_noise_white(&noise);
            const float s = ad_scale(sin(phase) * env + click);
            L[i] = s;
            R[i] = s;
        }
    } else if (lane == 1) { /* snare */
        AdNoise nl = { seed_l, 0.0 };
        AdNoise nr = { 4242u, 0.0 };
        double phase = 0.0;
        for (long i = 0; i < n; ++i) {
            const double t = (double)i / (double)fs;
            phase += 2.0 * M_PI * 185.0 / (double)fs;
            const double body = sin(phase) * exp(-t * 22.0) * 0.5;
            const double burst = exp(-t * 14.0);
            L[i] = ad_scale(body + ad_noise_high(&nl, 0.35) * burst * 0.85);
            R[i] = ad_scale(body + ad_noise_high(&nr, 0.35) * burst * 0.85);
        }
    } else if (lane == 2 || lane == 6) { /* closed / open hat */
        const double decay = lane == 2 ? 80.0 : 10.0;
        AdNoise nl = { seed_l, 0.0 };
        AdNoise nr = { 777u, 0.0 };
        for (long i = 0; i < n; ++i) {
            const double t = (double)i / (double)fs;
            const double env = exp(-t * decay) * 0.8;
            L[i] = ad_scale(ad_noise_high(&nl, 0.4) * env);
            R[i] = ad_scale(ad_noise_high(&nr, 0.4) * env);
        }
    } else if (lane == 3) { /* crash */
        AdNoise nl = { seed_l, 0.0 };
        AdNoise nr = { 31337u, 0.0 };
        for (long i = 0; i < n; ++i) {
            const double t = (double)i / (double)fs;
            const double env = exp(-t * 3.0);
            L[i] = ad_scale(ad_noise_high(&nl, 0.25) * env * 0.85);
            R[i] = ad_scale(ad_noise_high(&nr, 0.25) * env * 0.85);
        }
    } else if (lane == 4) { /* tom */
        double phase = 0.0;
        for (long i = 0; i < n; ++i) {
            const double t = (double)i / (double)fs;
            const double freq = 55.0 + 65.0 * exp(-t * 3.0);
            phase += 2.0 * M_PI * freq / (double)fs;
            const float s = ad_scale(sin(phase) * exp(-t * 7.0));
            L[i] = s;
            R[i] = s;
        }
    } else { /* ride */
        static const double partials[4] = { 420.0, 563.0, 845.0, 1180.0 };
        AdNoise nl = { seed_l, 0.0 };
        for (long i = 0; i < n; ++i) {
            const double t = (double)i / (double)fs;
            double s = ad_noise_high(&nl, 0.3) * exp(-t * 6.0) * 0.35;
            for (int k = 0; k < 4; ++k)
                s += sin(2.0 * M_PI * partials[k] * t) * exp(-t * 3.5) * 0.16;
            const float v = ad_scale(s);
            L[i] = v;
            R[i] = v;
        }
    }

    ad_apply_fades(L, R, n, (long)(fs / 200));
    *left = L;
    *right = R;
    *frames = n;
    return 0;
}

/* ---- lane samples ---- */

static void ad_sample_clear(AdSample *sm)
{
    if (!sm) return;
    free(sm->left);
    free(sm->right);
    memset(sm, 0, sizeof(*sm));
}

static int ad_lane_fill_synth(AdState *s, AdSample *sm, int lane)
{
    float *L = NULL, *R = NULL;
    long frames = 0;
    if (ad_synth_fill(lane, s->fs, &L, &R, &frames) != 0) return -1;
    sm->left = L;
    sm->right = R;
    sm->mono = 0;
    sm->rate = s->fs;
    sm->frames = frames;
    sm->valid = (L && frames > 0);
    return sm->valid ? 0 : -1;
}

/* (Re)load one lane from path/epoch.  Caller guarantees no sounding voice
 * uses the lane's current buffer (see the deferred-reload logic).  A file
 * that fails to load falls back to the lane's synth buffer, but the lane
 * still records the attempted path/epoch so the retry is not repeated on
 * every parameter update. */
static void ad_lane_load(AdState *s, int lane, const char *path,
                         unsigned long long epoch)
{
    AdSample *sm = &s->lanes[lane];
    ad_sample_clear(sm);
    snprintf(sm->path, sizeof(sm->path), "%s", path ? path : "");
    sm->epoch = epoch;
    if (path && *path) {
        float *L = NULL, *R = NULL;
        AdWavInfo info;
        char err[256];
        if (ad_wav_load(path, &L, &R, &info, err, sizeof(err)) == 0 && L && info.frames > 0) {
            sm->left = L;
            sm->right = R;
            sm->mono = info.channels == 1;
            sm->rate = info.rate > 0 ? info.rate : s->fs;
            sm->frames = info.frames;
            sm->valid = 1;
            return;
        }
        free(L);
        free(R);
    }
    (void)ad_lane_fill_synth(s, sm, lane);
}

static int ad_lane_has_voice(const AdState *s, int lane)
{
    for (int i = 0; i < AD_MAX_VOICES; ++i)
        if (s->voices[i].active && s->voices[i].kind == AD_VOICE_SAMPLE
            && s->voices[i].lane == lane)
            return 1;
    return 0;
}

static void ad_do_pending_reloads(AdState *s)
{
    for (int lane = 0; lane < AD_LANES; ++lane) {
        if (!s->reload_pending[lane]) continue;
        if (ad_lane_has_voice(s, lane)) continue;
        s->reload_pending[lane] = 0;
        ad_lane_load(s, lane, s->reload_path[lane], s->reload_epoch[lane]);
    }
}

/* ---- init / free / params ---- */

int ad_dsp_init(AdState *s, int fs, int ch)
{
    if (!s) return -1;
    memset(s, 0, sizeof(*s));
    if (fs < 8000) fs = 48000;
    s->fs = fs;
    s->ch = ch ? ch : 2;
    ad_params_default(&s->prm);
    ad_seed_rng(s, s->prm.seed);
    s->master_s = s->prm.master;
    s->ceiling_lin = (float)pow(10.0, s->prm.ceiling / 20.0);
    s->lim_gain = 1.0f;
    s->step = 0;
    s->frames_to_next_step = 0;
    s->playing_prev = 0;

    int w = (int)lround((double)AD_LOOKAHEAD_MS * 0.001 * (double)s->fs);
    if (w < 8) w = 8;
    s->la_w = w;
    s->la_size = w;
    s->dq_cap = w + 4;
    s->dl_l = (float *)calloc((size_t)s->la_size, sizeof(float));
    s->dl_r = (float *)calloc((size_t)s->la_size, sizeof(float));
    s->dq_val = (float *)calloc((size_t)s->dq_cap, sizeof(float));
    s->dq_idx = (long long *)calloc((size_t)s->dq_cap, sizeof(long long));
    s->lim_att = (float)(1.0 - exp(-1.0 / ((double)w * 0.5)));
    s->lim_rel = (float)(1.0 - exp(-1.0 / ((double)AD_LIMIT_RELEASE_MS * 0.001 * (double)s->fs)));
    if (!s->dl_l || !s->dl_r || !s->dq_val || !s->dq_idx) {
        ad_dsp_free(s);
        return -1;
    }

    for (int lane = 0; lane < AD_LANES; ++lane) {
        float *L = NULL, *R = NULL;
        long frames = 0;
        AdSample *sm = &s->synth[lane];
        if (ad_synth_fill(lane, s->fs, &L, &R, &frames) != 0) {
            ad_dsp_free(s);
            return -1;
        }
        sm->left = L;
        sm->right = R;
        sm->mono = 0;
        sm->rate = s->fs;
        sm->frames = frames;
        sm->valid = 1;
    }
    for (int lane = 0; lane < AD_LANES; ++lane)
        ad_lane_load(s, lane, "", 0);

    s->inited = 1;
    return 0;
}

void ad_dsp_free(AdState *s)
{
    if (!s) return;
    for (int i = 0; i < AD_LANES; ++i) {
        ad_sample_clear(&s->lanes[i]);
        ad_sample_clear(&s->synth[i]);
    }
    free(s->dl_l); free(s->dl_r);
    free(s->dq_val); free(s->dq_idx);
    s->dl_l = s->dl_r = NULL;
    s->dq_val = NULL;
    s->dq_idx = NULL;
    s->inited = 0;
}

void ad_dsp_set_params(AdState *s, const AdParams *p)
{
    if (!s || !p || !s->inited) return;
    AdParams np = *p;
    ad_params_clamp(&np);

    const int first = !s->prm_valid;
    const int prev_playing = s->prm_valid ? s->prm.playing : 0;
    if (first) {
        s->master_s = np.master;            /* snap: first set_params applies instantly */
        ad_seed_rng(s, np.seed);
    } else if (np.seed != s->prm.seed) {
        ad_seed_rng(s, np.seed);
    }

    s->prm = np;
    s->prm_valid = 1;
    s->ceiling_lin = (float)pow(10.0, s->prm.ceiling / 20.0);

    /* Transport edge 0->1: the next processed sample runs a step with the
     * current step (which persists across stop/start, like the v1 app).
     * While following the master clock the clock owns transport/phase. */
    if (!s->clock_linked && np.playing && !prev_playing)
        s->frames_to_next_step = 0;
    s->playing_prev = np.playing;

    for (int lane = 0; lane < AD_LANES; ++lane) {
        const char *path = np.sample_path[lane];
        const unsigned long long epoch = np.reload_epoch[lane];
        int want = 0;
        if (s->reload_pending[lane]) {
            if (strcmp(path, s->reload_path[lane]) != 0 || epoch != s->reload_epoch[lane]) {
                snprintf(s->reload_path[lane], sizeof(s->reload_path[lane]), "%s", path);
                s->reload_epoch[lane] = epoch;
            }
            want = 1;
        } else if (strcmp(path, s->lanes[lane].path) != 0 || epoch != s->lanes[lane].epoch) {
            want = 1;
        }
        if (!want) continue;
        if (ad_lane_has_voice(s, lane)) {
            /* Defer: a sounding voice still points at this lane's buffer. */
            s->reload_pending[lane] = 1;
            snprintf(s->reload_path[lane], sizeof(s->reload_path[lane]), "%s", path);
            s->reload_epoch[lane] = epoch;
        } else {
            s->reload_pending[lane] = 0;
            ad_lane_load(s, lane, path, epoch);
        }
    }
}

/* ---- voices ---- */

static int ad_voice_pick(AdState *s)
{
    for (int i = 0; i < AD_MAX_VOICES; ++i)
        if (!s->voices[i].active) return i;
    unsigned long long best = ~0ull;
    int pick = 0;
    for (int i = 0; i < AD_MAX_VOICES; ++i) {
        if (s->voices[i].age < best) { best = s->voices[i].age; pick = i; }
    }
    return pick;
}

static void ad_trigger_sample(AdState *s, const AdSample *sm, int lane, float velocity)
{
    if (!sm || !sm->valid || !sm->left || sm->frames <= 0) return;
    if (!isfinite(velocity) || velocity < 0.0f) velocity = 0.0f;
    const int pick = ad_voice_pick(s);
    AdVoice *v = &s->voices[pick];
    memset(v, 0, sizeof(*v));
    v->active = 1;
    v->kind = AD_VOICE_SAMPLE;
    v->lane = lane;
    v->age = ++s->voice_counter;
    v->left = sm->left;
    v->right = sm->right;
    v->mono = sm->mono;
    v->rate = sm->rate;
    v->frames = sm->frames;
    v->pos = 0.0;
    v->inc = s->fs > 0 ? (double)sm->rate / (double)s->fs : 1.0;
    {
        float lv = (lane >= 0 && lane < AD_LANES) ? s->prm.lane_vol[lane] : 1.0f;
        if (!isfinite(lv)) lv = 1.0f;
        v->gain = velocity * lv;
    }
}

static void ad_trigger_lane(AdState *s, int lane, float velocity)
{
    if (lane < 0 || lane >= AD_LANES) return;
    ad_trigger_sample(s, &s->lanes[lane], lane, velocity);
}

static void ad_trigger_kick_synth(AdState *s, float velocity)
{
    /* Lane 0's synth buffer, not the selected sample (mirrors playKick()). */
    ad_trigger_sample(s, &s->synth[0], 0, velocity);
}

static void ad_trigger_saw(AdState *s, uint32_t a)
{
    double freq = (double)a;
    if (!(freq > 0.0) || !isfinite(freq)) {
        const int idx = (int)(ad_rng_next(s) % 12u);
        freq = ad_bass_freqs[idx] * 4.0;
    }
    const int pick = ad_voice_pick(s);
    AdVoice *v = &s->voices[pick];
    memset(v, 0, sizeof(*v));
    v->active = 1;
    v->kind = AD_VOICE_SAW;
    v->lane = -1;
    v->age = ++s->voice_counter;
    v->gain = 0.8f;
    v->saw_i = 0;
    v->saw_frames = (long)((double)s->fs * 0.180);
    if (v->saw_frames < 1) v->saw_frames = 1;
    v->saw_period = (double)s->fs / freq;
    if (!(v->saw_period > 0.0) || !isfinite(v->saw_period)) v->saw_period = 1.0;
    {
        const double rc = 1.0 / (500.0 * 2.0 * M_PI);
        const double dt = 1.0 / (double)s->fs;
        v->saw_alpha = dt / (rc + dt);
    }
    v->saw_prev = 0.0;
    v->saw_env_c = exp(-4.0 / (double)s->fs);
}

/* ---- delayed triggers ---- */

static void ad_pending_fire(AdState *s, const AdPending *pd)
{
    if (pd->kind == 1) ad_trigger_kick_synth(s, pd->velocity);
    else if (pd->kind == 2) ad_trigger_saw(s, pd->a);
    else ad_trigger_lane(s, pd->lane, pd->velocity);
}

static void ad_schedule(AdState *s, int kind, int lane, float velocity,
                        long delay_frames, uint32_t a)
{
    if (delay_frames <= 0) {
        AdPending pd;
        memset(&pd, 0, sizeof(pd));
        pd.kind = kind;
        pd.lane = lane;
        pd.velocity = velocity;
        pd.a = a;
        ad_pending_fire(s, &pd);
        return;
    }
    for (int i = 0; i < AD_MAX_PENDING; ++i) {
        if (s->pending[i].active) continue;
        AdPending *pd = &s->pending[i];
        memset(pd, 0, sizeof(*pd));
        pd->active = 1;
        pd->frames_left = delay_frames;
        pd->kind = kind;
        pd->lane = lane;
        pd->velocity = velocity;
        pd->a = a;
        return;
    }
    /* queue full: drop (pad spam at extremes stays bounded and finite) */
}

static void ad_pending_step(AdState *s)
{
    for (int i = 0; i < AD_MAX_PENDING; ++i) {
        AdPending *pd = &s->pending[i];
        if (!pd->active) continue;
        if (--pd->frames_left <= 0) {
            pd->active = 0;
            ad_pending_fire(s, pd);
        }
    }
}

static long ad_ms_to_frames(const AdState *s, double ms)
{
    long n = lround(ms * 0.001 * (double)s->fs);
    return n < 0 ? 0 : n;
}

/* ---- master clock follower helpers ---- */

static int ad_eff_playing(const AdState *s)
{
    if (s->clock_linked) return s->clock.playing ? 1 : 0;
    return s->prm.playing ? 1 : 0;
}

static double ad_eff_bpm(const AdState *s)
{
    double b = s->clock_linked ? s->clock.bpm * 4.0 : s->prm.bpm;
    if (!(b > 0.0) || !isfinite(b)) b = 500.0;
    if (b < 20.0) b = 20.0;
    if (b > 1000.0) b = 1000.0;
    return b;
}

static double ad_eff_swing(const AdState *s)
{
    double sw = s->clock_linked ? s->clock.swing : s->prm.swing;
    if (!isfinite(sw) || sw < 0.0) sw = 0.0;
    if (sw > 0.5) sw = 0.5;
    return sw;
}

/* ---- sequencer ---- */

/* Frames for the step just played `played`: the straight 16th (scaled by the
 * swing factor on off-beats) as a FRACTION. Rounding it to whole frames every
 * step — which is what this used to do — slides the pattern off the master
 * grid: 124 BPM at 48 kHz is 5806.45 frames per 16th, ~5.7 ms a minute. */
static double ad_step_tick(AdState *s)
{
    const int step = s->step;
    int played;
    unsigned int mask = 0;

    if (s->prm.silence_amount > 0.0f && ad_roll(s) < (double)s->prm.silence_amount) {
        /* Random silence rests the step; the pattern still advances. */
        s->step = (step + 1) % AD_STEPS;
        s->current_step = (unsigned int)step;
        s->hit_mask = 0;
        s->step_serial++;
        played = step;
    } else {
        int pi = step;
        if (s->prm.skip_amount > 0.0f && ad_roll(s) < (double)s->prm.skip_amount)
            pi = (step + 1) % AD_STEPS;

        for (int lane = 0; lane < AD_LANES; ++lane) {
            const char ch = s->prm.grid[lane][pi];
            if (ch == ' ') continue;
            const int accent = isupper((unsigned char)ch) != 0;
            ad_trigger_lane(s, lane, accent ? 1.0f : 0.85f);
            mask |= (unsigned int)(1u << lane);
            if (lane == 0 && accent)
                ad_schedule(s, 0, 0, 0.7f, ad_ms_to_frames(s, 100.0), 0);
        }
        s->step = (pi + 1) % AD_STEPS;
        s->current_step = (unsigned int)pi;
        s->hit_mask = mask;
        s->step_serial++;
        played = pi;
    }

    {
        const double base = (double)s->fs * 60.0 / ad_eff_bpm(s);
        const double sw = ad_eff_swing(s);
        const double factor = (played % 2 == 0) ? (1.0 + sw) : (1.0 - sw);
        double interval = base * factor;
        if (interval < 1.0) interval = 1.0;
        return interval;
    }
}

/* ---- events ---- */

void ad_dsp_event(AdState *s, const AdEvent *e)
{
    if (!s || !e || !s->inited) return;
    switch (e->type) {
    case AD_EV_PAD:
        if (e->a <= 6u) {
            ad_trigger_lane(s, (int)e->a, 1.0f);
        } else if (e->a == 7u) {
            /* Delayed snare: 0/90/180/270 ms at 1/.5/.25/.125. */
            ad_trigger_lane(s, 1, 1.0f);
            ad_schedule(s, 0, 1, 0.5f, ad_ms_to_frames(s, 90.0), 0);
            ad_schedule(s, 0, 1, 0.25f, ad_ms_to_frames(s, 180.0), 0);
            ad_schedule(s, 0, 1, 0.125f, ad_ms_to_frames(s, 270.0), 0);
        }
        break;
    case AD_EV_KICK: {
        double vel = e->a == 0u ? 1.0 : (double)e->a / 127.0;
        if (vel > 1.0) vel = 1.0;
        if (vel < 0.0) vel = 0.0;
        ad_trigger_kick_synth(s, (float)vel);
        break;
    }
    case AD_EV_SAW:
        ad_trigger_saw(s, e->a);
        break;
    case AD_EV_ALL_OFF:
        for (int i = 0; i < AD_MAX_VOICES; ++i) s->voices[i].active = 0;
        for (int i = 0; i < AD_MAX_PENDING; ++i) s->pending[i].active = 0;
        break;
    default:
        break;
    }
}

void ad_dsp_set_clock(AdState *s, const GlueClock *clock, long long now_ns)
{
    if (!s || !s->inited) return;
    if (!clock || !clock->active) {
        if (s->clock_linked) {
            s->clock_linked = 0;
            s->playing_prev = s->prm.playing;
        }
        return;
    }
    const int was_linked = s->clock_linked;
    const unsigned long long prev_epoch = s->clock_epoch;
    s->clock = *clock;
    s->clock_now_ns = now_ns;
    s->clock_linked = 1;
    double beat = glue_clock_beat_at(clock, now_ns);
    if (!(beat >= 0.0) || !isfinite(beat)) beat = 0.0;
    s->clock_beat = beat;

    if (!was_linked || clock->epoch != prev_epoch) {
        s->clock_epoch = clock->epoch;
        if (clock->playing) {
            const double steps_per_min = ad_eff_bpm(s); /* 16th steps/min */
            double sps = (double)s->fs * 60.0 / steps_per_min; /* samples/16th */
            if (!(sps > 0.0) || !isfinite(sps)) sps = 1.0;
            const double step_pos = beat * 4.0;
            const double fl = floor(step_pos);
            const double target = (step_pos - fl < 1e-9) ? fl : fl + 1.0;
            long long idx = (long long)llround(target);
            int mod = (int)(idx % AD_STEPS);
            if (mod < 0) mod += AD_STEPS;
            s->step = mod;
            double frames_left = (target - step_pos) * sps;
            if (!(frames_left > 0.0)) frames_left = 0.0;
            if (frames_left > 2.0e9) frames_left = 2.0e9;
            /* Kept as a fraction: the countdown below carries the remainder
             * into the next interval, and the deferred fire at <= 0 costs no
             * frame here (it fires on the next sample). */
            s->frames_to_next_step = frames_left;
        } else {
            s->frames_to_next_step = 0;
        }
        s->playing_prev = clock->playing ? 1 : 0;
    }
}

/* ---- process: passthrough + drums + look-ahead limiter ---- */

void ad_dsp_process(AdState *s, float *buf, int frames)
{
    if (!s || !buf || frames <= 0) {
        if (s) s->lim_gr_db = 0.0f;
        return;
    }
    if (!s->inited) return;

    ad_do_pending_reloads(s);

    const AdParams *p = &s->prm;
    const int eff_playing = ad_eff_playing(s);
    const float ceil_lin = s->ceiling_lin;
    const float lim_att = s->lim_att;
    const float lim_rel = s->lim_rel;
    const int la_w = s->la_w;
    const int la_size = s->la_size;
    const int dq_cap = s->dq_cap;
    const double master_c = 1.0 - exp(-1.0 / (0.010 * (double)s->fs));
    float worst_gain = 1.0f;

    for (int i = 0; i < frames; ++i) {
        ad_pending_step(s);

        if (eff_playing && s->frames_to_next_step <= 0)
            s->frames_to_next_step += ad_step_tick(s);

        /* Master smoothing ~10 ms, per sample (block-size invariant). */
        s->master_s += (float)(((double)p->master - (double)s->master_s) * master_c);
        if (!isfinite(s->master_s)) s->master_s = p->master;

        float syn_l = 0.0f, syn_r = 0.0f;
        for (int vi = 0; vi < AD_MAX_VOICES; ++vi) {
            AdVoice *v = &s->voices[vi];
            if (!v->active) continue;
            if (v->kind == AD_VOICE_SAW) {
                if (v->saw_i >= v->saw_frames) { v->active = 0; continue; }
                double raw = 2.0 * (fmod((double)v->saw_i, v->saw_period) / v->saw_period - 0.5);
                raw = v->saw_alpha * raw + (1.0 - v->saw_alpha) * v->saw_prev;
                v->saw_prev = raw;
                const double t = (double)v->saw_i / (double)s->fs;
                raw *= exp(-t * 4.0);
                const long fade = s->fs / 200;
                if (fade > 0) {
                    if (v->saw_i < fade)
                        raw *= (double)v->saw_i / (double)fade;
                    const long remain = v->saw_frames - 1 - v->saw_i;
                    if (remain < fade)
                        raw *= (double)remain / (double)fade;
                }
                const float g = (float)(raw * (double)v->gain);
                syn_l += g;
                syn_r += g;
                if (++v->saw_i >= v->saw_frames) v->active = 0;
                continue;
            }
            /* sample voice */
            if (!v->left || v->pos >= (double)v->frames) { v->active = 0; continue; }
            long i0 = (long)v->pos;
            double frac = v->pos - (double)i0;
            if (i0 < 0) { i0 = 0; frac = 0.0; }
            if (i0 >= v->frames) { i0 = v->frames - 1; frac = 0.0; }
            long i1 = i0 + 1;
            if (i1 >= v->frames) i1 = i0;
            float l = v->left[i0] + (v->left[i1] - v->left[i0]) * (float)frac;
            float r = l;
            if (!v->mono && v->right)
                r = v->right[i0] + (v->right[i1] - v->right[i0]) * (float)frac;
            if (!isfinite(l)) l = 0.0f;
            if (!isfinite(r)) r = 0.0f;
            syn_l += l * v->gain;
            syn_r += r * v->gain;
            v->pos += v->inc;
            if (v->pos >= (double)v->frames) v->active = 0;
        }

        float xl = buf[2 * i] + syn_l * s->master_s;
        float xr = buf[2 * i + 1] + syn_r * s->master_s;
        if (!isfinite(xl)) xl = 0.0f;
        if (!isfinite(xr)) xr = 0.0f;

        /* look-ahead limiter (same family design as hurusampler/hurukey) */
        const unsigned long long t = s->lim_t;
        const int slot = (int)(t % (unsigned long long)la_size);
        const float dl = s->dl_l[slot];
        const float dr = s->dl_r[slot];
        s->dl_l[slot] = xl;
        s->dl_r[slot] = xr;

        const float axl = fabsf(xl), axr = fabsf(xr);
        const float pk = axl > axr ? axl : axr;
        while (s->dq_len > 0) {
            const int back = (s->dq_head + s->dq_len - 1) % dq_cap;
            if (s->dq_val[back] <= pk) s->dq_len--;
            else break;
        }
        const int ins = (s->dq_head + s->dq_len) % dq_cap;
        s->dq_val[ins] = pk;
        s->dq_idx[ins] = (long long)t;
        s->dq_len++;
        while (s->dq_len > 0 && s->dq_idx[s->dq_head] < (long long)t - (long long)la_w) {
            s->dq_head = (s->dq_head + 1) % dq_cap;
            s->dq_len--;
        }
        const float wmax = s->dq_len > 0 ? s->dq_val[s->dq_head] : 0.0f;
        const float want = (wmax > ceil_lin) ? (ceil_lin / wmax) : 1.0f;
        if (want < s->lim_gain) s->lim_gain += (want - s->lim_gain) * lim_att;
        else s->lim_gain += (want - s->lim_gain) * lim_rel;
        if (s->lim_gain > 1.0f) s->lim_gain = 1.0f;
        const float g = s->lim_gain;
        if (g < worst_gain) worst_gain = g;

        float ol = dl * g, orr = dr * g;
        if (ol > ceil_lin) ol = ceil_lin; else if (ol < -ceil_lin) ol = -ceil_lin;
        if (orr > ceil_lin) orr = ceil_lin; else if (orr < -ceil_lin) orr = -ceil_lin;
        buf[2 * i] = ol;
        buf[2 * i + 1] = orr;
        s->lim_t = t + 1;

        if (eff_playing && s->frames_to_next_step > 0)
            s->frames_to_next_step--;
    }

    s->lim_gr_db = 20.0f * log10f(worst_gain > 1e-6f ? worst_gain : 1e-6f);
    if (s->lim_gr_db > 0.0f || !isfinite(s->lim_gr_db)) s->lim_gr_db = 0.0f;
}

const char *ad_lane_name(int lane)
{
    if (lane < 0 || lane >= AD_LANES) return "";
    return ad_lane_names[lane];
}

int ad_lane_count(void) { return AD_LANES; }
int ad_step_count(void) { return AD_STEPS; }

int ad_dsp_active_voices(const AdState *s)
{
    if (!s) return 0;
    int n = 0;
    for (int i = 0; i < AD_MAX_VOICES; ++i)
        if (s->voices[i].active) n++;
    return n;
}
