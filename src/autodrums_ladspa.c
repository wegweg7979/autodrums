/* autodrums_ladspa.c - LADSPA wrapper around the drum-machine core.
 *
 * One class: autodrums (id 27001), 2 in / 2 out / 1 control (Bypass).
 * The input passes through and the drums are added on top, so the plugin
 * works as a rack slot over system audio and as a standalone chain.  All
 * parameters (tempo, grid, lane volumes/samples) and pad events live in the
 * shared file; only Bypass is a port.  Samples are reloaded when the GUI
 * bumps a lane's reload_epoch.
 */
#include "ladspa_min.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "autodrums_dsp.h"
#include "autodrums_shared.h"
#include "glue_ladspa.h"

#define AD_CHUNK 512
#define AD_UNIQUE_ID 27001u

typedef struct {
    AdState dsp;
    GlueSpec spec_in, spec_out;
    AdShared *shared;
    char *shared_path;
    unsigned long fs;
    int ch;
    int ready;
    int bypassed;
    LADSPA_Data *port[8];
    float *in_copy, *mono_in, *mono_out;
    double in_sq, out_sq;
    int meter_frames;
    float in_bins[AD_BINS], out_bins[AD_BINS];
    int bins_valid, has_level;
    float in_level_db, out_level_db;
    unsigned last_seq;
    unsigned long long frames;
    AdParams preset_block;
    float block_lim_db;
    GlueClockReader clock_reader;
} Plugin;

static char *shared_path_new(void)
{
    char buf[512];
    if (ad_shared_default_path(buf, sizeof(buf)) != 0) return NULL;
    return strdup(buf);
}

static void attach_shared(Plugin *p)
{
    if (!p->shared_path || p->shared) return;
    p->shared = ad_shared_open(p->shared_path, 1);
    if (p->shared) p->shared->fs = (int)p->fs;
    if (p->shared && ad_shared_initialised(p->shared)) {
        AdParams pr;
        if (ad_shared_read_params(p->shared, &pr)) {
            ad_dsp_set_params(&p->dsp, &pr);
            p->preset_block = pr;
        }
        unsigned s = __atomic_load_n(&p->shared->seq, __ATOMIC_ACQUIRE);
        p->last_seq = (s & 1u) ? s - 1u : s;
    } else {
        p->preset_block = p->dsp.prm;
        p->last_seq = p->shared ? __atomic_load_n(&p->shared->seq, __ATOMIC_ACQUIRE) : 0;
    }
}

static void publish(Plugin *p)
{
    AdShared *sh = p->shared;
    if (!sh) return;
    unsigned s = __atomic_load_n(&sh->pseq, __ATOMIC_RELAXED);
    __atomic_store_n(&sh->pseq, s + 1, __ATOMIC_RELEASE);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    sh->fs = (int)p->fs;
    sh->running = 1;
    sh->bypassed = p->bypassed;
    sh->frames = p->frames;
    sh->current_step = p->dsp.current_step;
    sh->step_serial = p->dsp.step_serial;
    sh->hit_mask = p->dsp.hit_mask;
    if (p->has_level) {
        sh->in_level_db = p->in_level_db;
        sh->out_level_db = p->out_level_db;
        p->has_level = 0;
    }
    sh->lim_gain_db = p->block_lim_db;
    sh->voices = ad_dsp_active_voices(&p->dsp);
    sh->clock_linked = p->dsp.clock_linked;
    sh->clock_playing = p->dsp.clock_linked ? (p->dsp.clock.playing ? 1 : 0) : 0;
    sh->clock_bpm = p->dsp.clock_linked ? p->dsp.clock.bpm : 0.0;
    sh->clock_swing = p->dsp.clock_linked ? p->dsp.clock.swing : 0.0;
    sh->clock_beat = p->dsp.clock_linked ? p->dsp.clock_beat : 0.0;
    sh->clock_epoch = p->dsp.clock_linked ? p->dsp.clock.epoch : 0;
    if (p->bins_valid) {
        memcpy(sh->in_bins_db, p->in_bins, sizeof(p->in_bins));
        memcpy(sh->out_bins_db, p->out_bins, sizeof(p->out_bins));
        p->bins_valid = 0;
    }
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    __atomic_store_n(&sh->pseq, s + 2, __ATOMIC_RELEASE);
    p->block_lim_db = 0.0f;
}

/* glue_ladspa passes its dsp pointer; Plugin starts with AdState dsp, so the
 * same pointer addresses the Plugin and lets us drain the pad event ring. */
static void ad_process_adapter(void *dsp, float *buf, int n)
{
    Plugin *p = (Plugin *)dsp;
    if (p->shared) {
        AdEvent ev;
        for (int i = 0; i < 256; ++i) {
            if (!ad_shared_pop_event(p->shared, &ev)) break;
            ad_dsp_event(&p->dsp, &ev);
        }
    }
    {
        const long long now_ns = glue_clock_mono_ns();
        GlueClock clk;
        const int linked = glue_clock_reader_read(&p->clock_reader, now_ns, &clk);
        ad_dsp_set_clock(&p->dsp, linked ? &clk : NULL, now_ns);
    }
    ad_dsp_process(&p->dsp, buf, n);
    if (p->dsp.lim_gr_db < p->block_lim_db) p->block_lim_db = p->dsp.lim_gr_db;
}

static void ad_apply_rt_adapter(void *dsp, const void *preset)
{
    AdState *st = (AdState *)dsp;
    ad_dsp_set_params(st, (const AdParams *)preset);
}

static void ad_publish_adapter(void *ctx)
{
    publish((Plugin *)ctx);
}

static LADSPA_Handle ad_instantiate(const LADSPA_Descriptor *d, unsigned long SampleRate)
{
    (void)d;
    Plugin *p = (Plugin *)calloc(1, sizeof(Plugin));
    if (!p) return NULL;
    p->fs = SampleRate ? SampleRate : 48000;
    p->ch = 2;
    if (ad_dsp_init(&p->dsp, (int)p->fs, 2) != 0) { free(p); return NULL; }
    glue_spec_init(&p->spec_in, (int)p->fs, GLUE_FFT_N, AD_BINS);
    glue_spec_init(&p->spec_out, (int)p->fs, GLUE_FFT_N, AD_BINS);
    for (int b = 0; b < AD_BINS; ++b) p->in_bins[b] = p->out_bins[b] = -120.0f;
    p->in_copy = (float *)calloc(AD_CHUNK * 2, sizeof(float));
    p->mono_in = (float *)calloc(AD_CHUNK, sizeof(float));
    p->mono_out = (float *)calloc(AD_CHUNK, sizeof(float));
    if (!p->in_copy || !p->mono_in || !p->mono_out) {
        ad_dsp_free(&p->dsp);
        free(p->in_copy); free(p->mono_in); free(p->mono_out); free(p);
        return NULL;
    }
    p->preset_block = p->dsp.prm;
    p->shared_path = shared_path_new();
    (void)glue_clock_reader_open(&p->clock_reader);
    attach_shared(p);
    return p;
}

static void ad_connect_port(LADSPA_Handle inst, unsigned long port, LADSPA_Data *data)
{
    Plugin *p = (Plugin *)inst;
    if (p && port < 8) p->port[port] = data;
}

static void ad_activate(LADSPA_Handle inst)
{
    Plugin *p = (Plugin *)inst;
    if (!p) return;
    /* PipeWire re-calls activate on suspend/resume (and a host may between
     * blocks mid-edit): keep the mapping, last_seq and live DSP state --
     * only attach (and seed) if instantiate could not. */
    if (!p->shared) attach_shared(p);
    p->ready = 1;
}

static void ad_run(LADSPA_Handle inst, unsigned long SampleCount)
{
    Plugin *p = (Plugin *)inst;
    if (!p || !SampleCount) return;
    LADSPA_Data *inL = p->port[0], *inR = p->port[1];
    LADSPA_Data *outL = p->port[2], *outR = p->port[3];
    LADSPA_Data *bypass = p->port[4];
    if (!inL || !inR || !outL || !outR) return;
    const int byp = bypass && *bypass > 0.5f;
    p->bypassed = byp;
    if (!p->shared) attach_shared(p);

    GlueShared g;
    glue_shared_desc(&g, p->shared, AD_SHARED_SIZE, AD_SHARED_MAGIC, AD_SCHEMA,
                     offsetof(AdShared, params), sizeof(AdParams),
                     offsetof(AdShared, magic), offsetof(AdShared, schema),
                     offsetof(AdShared, seq), offsetof(AdShared, pseq));

    GlueLadspa gl = {
        .dsp = &p->dsp,
        .spec_in = &p->spec_in,
        .spec_out = &p->spec_out,
        .shared = p->shared ? &g : NULL,
        .in_buf = p->in_copy,
        .mono_in = p->mono_in,
        .mono_out = p->mono_out,
        .in_bins = p->in_bins,
        .out_bins = p->out_bins,
        .preset_buf = &p->preset_block,
        .preset_size = sizeof(AdParams),
        .last_seq = &p->last_seq,
        .frames = &p->frames,
        .bins_valid = &p->bins_valid,
        .has_level = &p->has_level,
        .in_sq = &p->in_sq,
        .out_sq = &p->out_sq,
        .meter_frames = &p->meter_frames,
        .in_level_db = &p->in_level_db,
        .out_level_db = &p->out_level_db,
        .bypassed = &p->bypassed,
        .bypass_port = bypass ? (float *)bypass : NULL,
        .chunk = AD_CHUNK,
        .process = ad_process_adapter,
        .apply_rt = ad_apply_rt_adapter,
        .publish = ad_publish_adapter,
        .publish_ctx = p,
    };
    glue_ladspa_run(&gl, inL, inR, outL, outR, SampleCount);
}

static void ad_deactivate(LADSPA_Handle inst)
{
    Plugin *p = (Plugin *)inst;
    if (p && p->shared) {
        unsigned s = __atomic_load_n(&p->shared->pseq, __ATOMIC_RELAXED);
        __atomic_store_n(&p->shared->pseq, s + 1, __ATOMIC_RELEASE);
        p->shared->running = 0;
        __atomic_store_n(&p->shared->pseq, s + 2, __ATOMIC_RELEASE);
    }
}

static void ad_cleanup(LADSPA_Handle inst)
{
    Plugin *p = (Plugin *)inst;
    if (!p) return;
    if (p->shared) ad_shared_close(p->shared);
    glue_clock_reader_close(&p->clock_reader);
    ad_dsp_free(&p->dsp);
    free(p->shared_path);
    free(p->in_copy);
    free(p->mono_in);
    free(p->mono_out);
    free(p);
}

static const LADSPA_PortDescriptor kPortDesc[5] = {
    LADSPA_PORT_INPUT | LADSPA_PORT_AUDIO,
    LADSPA_PORT_INPUT | LADSPA_PORT_AUDIO,
    LADSPA_PORT_OUTPUT | LADSPA_PORT_AUDIO,
    LADSPA_PORT_OUTPUT | LADSPA_PORT_AUDIO,
    LADSPA_PORT_INPUT | LADSPA_PORT_CONTROL,
};

static const char *const kPortNames[5] = {
    "Input L", "Input R", "Output L", "Output R", "Bypass"
};

static const LADSPA_PortRangeHint kPortHints[5] = {
    { 0, 0.0f, 0.0f },
    { 0, 0.0f, 0.0f },
    { 0, 0.0f, 0.0f },
    { 0, 0.0f, 0.0f },
    { LADSPA_HINT_BOUNDED_BELOW | LADSPA_HINT_BOUNDED_ABOVE |
      LADSPA_HINT_INTEGER | LADSPA_HINT_DEFAULT_0, 0.0f, 1.0f },
};

static const LADSPA_Descriptor kDesc = {
    AD_UNIQUE_ID,
    "autodrums",
    LADSPA_PROPERTY_HARD_RT_CAPABLE,
    "autodrums drum machine",
    "Huru",
    "MIT",
    5,
    kPortDesc,
    (const char **)kPortNames,
    kPortHints,
    NULL,
    ad_instantiate,
    ad_connect_port,
    ad_activate,
    ad_run,
    NULL,
    NULL,
    ad_deactivate,
    ad_cleanup,
};

const LADSPA_Descriptor *ladspa_descriptor(unsigned long index)
{
    return index == 0 ? &kDesc : NULL;
}
