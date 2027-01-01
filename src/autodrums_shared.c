/* autodrums_shared.c - autodrums' shared state file on top of glue_shared.
 * Mirrors hurusampler_shared.c / huruecho_shared.c: the glue owns the lock,
 * mapping, seqlock and backup/reset bookkeeping; this keeps the autodrums
 * schema (no legacy layout: legacy_magic=0, legacy_size=0, migrate=NULL),
 * the defaults and the clamp. */
#include "autodrums_shared.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "glue_shared.h"

static const char ad_lane_chars[AD_LANES] = { 'k', 's', 'h', 'c', 't', 'r', 'o' };

static void ad_shared_reset(GlueShared *g, void *user)
{
    (void)g;
    AdShared *sh = (AdShared *)user;
    memset(sh, 0, sizeof(*sh));
    sh->magic = AD_SHARED_MAGIC;
    sh->schema = AD_SCHEMA;
    sh->seq = 0;
    sh->pseq = 0;
    ad_params_default(&sh->params);
    for (int b = 0; b < AD_BINS; ++b) {
        sh->in_bins_db[b] = -120.0f;
        sh->out_bins_db[b] = -120.0f;
    }
}

static GlueShared ad_desc(const AdShared *sh)
{
    GlueShared g;
    glue_shared_desc(&g, (void *)sh, AD_SHARED_SIZE, AD_SHARED_MAGIC, AD_SCHEMA,
                     offsetof(AdShared, params), sizeof(AdParams),
                     offsetof(AdShared, magic), offsetof(AdShared, schema),
                     offsetof(AdShared, seq), offsetof(AdShared, pseq));
    return g;
}

AdShared *ad_shared_open(const char *path, int create)
{
    if (!path || !*path) return NULL;
    GlueShared g;
    void *mem = glue_shared_open(&g, path, create, AD_SHARED_MAGIC, AD_SCHEMA,
                                 AD_SHARED_SIZE,
                                 offsetof(AdShared, params), sizeof(AdParams),
                                 offsetof(AdShared, magic), offsetof(AdShared, schema),
                                 offsetof(AdShared, seq), offsetof(AdShared, pseq),
                                 0, 0,
                                 ad_shared_reset, NULL, NULL, NULL);
    return mem ? (AdShared *)mem : NULL;
}

void ad_shared_close(AdShared *sh)
{
    if (!sh) return;
    GlueShared g = ad_desc(sh);
    glue_shared_close(&g);
}

int ad_shared_initialised(const AdShared *sh)
{
    if (!sh) return 0;
    GlueShared g = ad_desc(sh);
    return glue_shared_initialised(&g);
}

int ad_shared_read_params(const AdShared *sh, AdParams *out)
{
    if (!sh || !out) return 0;
    GlueShared g = ad_desc(sh);
    if (!glue_shared_read_params(&g, out)) return 0;
    ad_params_clamp(out);
    return 1;
}

void ad_shared_write_params(AdShared *sh, const AdParams *in)
{
    if (!sh || !in) return;
    AdParams p = *in;
    ad_params_clamp(&p);
    GlueShared g = ad_desc(sh);
    glue_shared_write_params(&g, &p);
}

int ad_shared_push_event(AdShared *sh, const AdEvent *e)
{
    if (!sh || !e) return 0;
    int locked = 0;
    for (int i = 0; i < 2000; ++i) {
        unsigned int expect = 0;
        if (__atomic_compare_exchange_n(&sh->ev_lock, &expect, 1u, 0,
                                        __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
            locked = 1;
            break;
        }
    }
    if (!locked) return 0;
    unsigned int head = __atomic_load_n(&sh->ev_head, __ATOMIC_RELAXED);
    unsigned int tail = __atomic_load_n(&sh->ev_tail, __ATOMIC_ACQUIRE);
    int ok = 0;
    if (head - tail < AD_EVENT_RING) {
        sh->ev[head % AD_EVENT_RING] = *e;
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        __atomic_store_n(&sh->ev_head, head + 1u, __ATOMIC_RELEASE);
        ok = 1;
    }
    __atomic_store_n(&sh->ev_lock, 0u, __ATOMIC_RELEASE);
    return ok;
}

int ad_shared_pop_event(AdShared *sh, AdEvent *out)
{
    if (!sh || !out) return 0;
    unsigned int tail = __atomic_load_n(&sh->ev_tail, __ATOMIC_RELAXED);
    unsigned int head = __atomic_load_n(&sh->ev_head, __ATOMIC_ACQUIRE);
    if (tail == head) return 0;
    *out = sh->ev[tail % AD_EVENT_RING];
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    __atomic_store_n(&sh->ev_tail, tail + 1u, __ATOMIC_RELEASE);
    return 1;
}

int ad_shared_default_path(char *buf, size_t n)
{
    const char *explicit_path = getenv("AUTODRUMS_SHARED");
    if (explicit_path && *explicit_path)
        return snprintf(buf, n, "%s", explicit_path) < (int)n ? 0 : -1;
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    if (!runtime || !*runtime) return -1;
    return snprintf(buf, n, "%s/autodrums-%ld.shared", runtime, (long)getuid()) < (int)n
           ? 0 : -1;
}

void ad_params_default(AdParams *p)
{
    if (!p) return;
    static const char *const def_grid[AD_LANES] = {
        "k   k   Kk  k   ",
        "  s           s ",
        " h h hhh  hh h h",
        "        c       ",
        "t               ",
        "  r             ",
        "    o           ",
    };
    static const float def_vol[AD_LANES] = { 1.0f, 1.0f, 0.8f, 0.8f, 0.8f, 0.7f, 0.6f };
    memset(p, 0, sizeof(*p));
    p->bpm = 500.0;
    p->swing = 0.0;
    p->skip_amount = 0.6f;
    p->silence_amount = 0.005f;
    p->samples_amount = 0.01f;
    for (int i = 0; i < AD_LANES; ++i) {
        p->lane_vol[i] = def_vol[i];
        memcpy(p->grid[i], def_grid[i], AD_STEPS);
        p->sample_path[i][0] = '\0';
        p->reload_epoch[i] = 0;
    }
    p->master = 1.0f;
    p->ceiling = -1.0f;
    p->playing = 0;
    p->seed = 1;
}

static double clamp_double_nan(double v, double lo, double hi, double dflt)
{
    if (!isfinite(v)) return dflt;
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static float clamp_float_nan(float v, float lo, float hi, float dflt)
{
    if (!isfinite(v)) return dflt;
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

void ad_params_clamp(AdParams *p)
{
    if (!p) return;
    static const float def_vol[AD_LANES] = { 1.0f, 1.0f, 0.8f, 0.8f, 0.8f, 0.7f, 0.6f };
    p->bpm = clamp_double_nan(p->bpm, 20.0, 1000.0, 500.0);
    p->swing = clamp_double_nan(p->swing, 0.0, 0.5, 0.0);
    p->skip_amount = clamp_float_nan(p->skip_amount, 0.0f, 1.0f, 0.6f);
    p->silence_amount = clamp_float_nan(p->silence_amount, 0.0f, 1.0f, 0.005f);
    p->samples_amount = clamp_float_nan(p->samples_amount, 0.0f, 1.0f, 0.01f);
    p->master = clamp_float_nan(p->master, 0.0f, 1.0f, 1.0f);
    p->ceiling = clamp_float_nan(p->ceiling, -12.0f, 0.0f, -1.0f);
    p->playing = p->playing ? 1 : 0;
    for (int i = 0; i < AD_LANES; ++i) {
        p->lane_vol[i] = clamp_float_nan(p->lane_vol[i], 0.0f, 1.0f, def_vol[i]);
        /* Sanitise like the v1 app's sanitizePattern: keep only this lane's
         * own char (lower = hit, upper = accent) and spaces. */
        const char lower = ad_lane_chars[i];
        const char upper = (char)(lower - 'a' + 'A');
        for (int j = 0; j < AD_STEPS; ++j) {
            const char ch = p->grid[i][j];
            if (ch != ' ' && ch != lower && ch != upper)
                p->grid[i][j] = ' ';
        }
        /* Paths must be NUL-terminated within the slot. */
        if (memchr(p->sample_path[i], '\0', AD_PATH_MAX) == NULL)
            p->sample_path[i][AD_PATH_MAX - 1] = '\0';
    }
}
