/* host_check.c - loads autodrums.so the way a LADSPA host does and proves
 * the wrapper, not just the DSP:
 *
 *   1. descriptor: one class, id 27001, label autodrums, 5 ports
 *      (2 audio in, 2 out, Bypass)
 *   2. bit-identical output to `autodrums --render --raw` for the same
 *      params/seed/duration (config file -> CLI, shared file -> plugin)
 *   3. live shared-file edits take effect with no restart: playing 0->1,
 *      a lane-volume change, a grid edit
 *   4. pad events pushed through the shared ring trigger sound
 *   5. Bypass is sample-transparent and publishes the bypassed flag
 *   6. meters/state published: running, frames, levels, spectrum,
 *      current_step/step_serial/hit_mask; deactivate clears running
 *   7. a second activate() keeps live params/grid and does not lose last_seq
 */
#include "ladspa_min.h"
#include "autodrums_shared.h"
#include "glue_clock.h"

#include <dlfcn.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef const LADSPA_Descriptor *(*LADSPA_Descriptor_Function)(unsigned long Index);

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define BLOCK 512
#define FS 48000

static int failures = 0;
static int checks = 0;
#define CHECK(cond, ...) do { ++checks; if (!(cond)) { ++failures; \
    fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
    fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } \
    else { printf("ok  "); printf(__VA_ARGS__); printf("\n"); } } while (0)

typedef struct {
    void *lib;
    const LADSPA_Descriptor *desc;
    LADSPA_Handle h;
    LADSPA_Data inL[BLOCK], inR[BLOCK], outL[BLOCK], outR[BLOCK];
    LADSPA_Data bypass;
    unsigned long long fed;
} Host;

static int host_open(Host *h, const char *so)
{
    memset(h, 0, sizeof(*h));
    h->lib = dlopen(so, RTLD_NOW);
    if (!h->lib) { fprintf(stderr, "dlopen: %s\n", dlerror()); return -1; }
    LADSPA_Descriptor_Function fn =
        (LADSPA_Descriptor_Function)dlsym(h->lib, "ladspa_descriptor");
    if (!fn) return -1;
    for (unsigned long i = 0;; ++i) {
        const LADSPA_Descriptor *d = fn(i);
        if (!d) break;
        if (d->UniqueID == 27001u) { h->desc = d; break; }
    }
    if (!h->desc) { fprintf(stderr, "descriptor 27001 not found\n"); return -1; }
    h->h = h->desc->instantiate(h->desc, FS);
    if (!h->h) return -1;
    h->desc->connect_port(h->h, 0, h->inL);
    h->desc->connect_port(h->h, 1, h->inR);
    h->desc->connect_port(h->h, 2, h->outL);
    h->desc->connect_port(h->h, 3, h->outR);
    h->desc->connect_port(h->h, 4, &h->bypass);
    h->bypass = 0;
    if (h->desc->activate) h->desc->activate(h->h);
    return 0;
}

static void host_close(Host *h)
{
    if (h->desc && h->h) {
        if (h->desc->deactivate) h->desc->deactivate(h->h);
        if (h->desc->cleanup) h->desc->cleanup(h->h);
    }
    if (h->lib) dlclose(h->lib);
    memset(h, 0, sizeof(*h));
}

/* Run one block of interleaved stereo through the host. */
static void host_block(Host *h, const float *in, float *out, int frames)
{
    for (int i = 0; i < frames; ++i) {
        h->inL[i] = in[2 * i];
        h->inR[i] = in[2 * i + 1];
    }
    h->desc->run(h->h, (unsigned long)frames);
    h->fed += (unsigned long long)frames;
    for (int i = 0; i < frames; ++i) {
        out[2 * i] = h->outL[i];
        out[2 * i + 1] = h->outR[i];
    }
}

static void host_silence_block(Host *h, float *out, int frames)
{
    static const float zeros[BLOCK * 2] = { 0 };
    host_block(h, zeros, out, frames);
}

static double peak_frames(const float *buf, int frames)
{
    double pk = 0.0;
    for (int i = 0; i < frames * 2; ++i)
        if (fabs((double)buf[i]) > pk) pk = fabs((double)buf[i]);
    return pk;
}

static void save_config(const char *path, const AdParams *p)
{
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "bpm = %g\n", p->bpm);
    fprintf(f, "swing = %g\n", p->swing);
    fprintf(f, "skip_amount = %g\n", (double)p->skip_amount);
    fprintf(f, "silence_amount = %g\n", (double)p->silence_amount);
    fprintf(f, "samples_amount = %g\n", (double)p->samples_amount);
    fprintf(f, "master = %g\n", (double)p->master);
    fprintf(f, "ceiling = %g\n", (double)p->ceiling);
    fprintf(f, "playing = %d\n", p->playing);
    fprintf(f, "seed = %u\n", (unsigned)p->seed);
    for (int i = 0; i < AD_LANES; ++i) {
        fprintf(f, "grid%d = ", i);
        fwrite(p->grid[i], 1, AD_STEPS, f);
        fputc('\n', f);
    }
    for (int i = 0; i < AD_LANES; ++i)
        fprintf(f, "lane%d.volume = %g\n", i, (double)p->lane_vol[i]);
    for (int i = 0; i < AD_LANES; ++i)
        fprintf(f, "lane%d.path = %s\n", i, p->sample_path[i]);
    fclose(f);
}

int main(int argc, char **argv)
{
    const char *so = argc > 1 ? argv[1] : "./autodrums.so";
    char dir[] = "/tmp/adhostXXXXXX";
    if (!mkdtemp(dir)) { perror("mkdtemp"); return 1; }
    char path[512];
    snprintf(path, sizeof(path), "%s/shared", dir);
    setenv("AUTODRUMS_SHARED", path, 1);
    char clock_path[512];
    snprintf(clock_path, sizeof(clock_path), "%s/clock.shared", dir);
    setenv("HURURACK_CLOCK", clock_path, 1); /* isolate from any live session clock */

    /* ---- params A: deterministic 1 s pattern for the bit-identity test ---- */
    AdParams a;
    ad_params_default(&a);
    a.bpm = 500.0;
    a.swing = 0.1;
    a.skip_amount = 0.3f;
    a.silence_amount = 0.01f;
    a.master = 0.9f;
    a.ceiling = -1.0f;
    a.playing = 1;
    a.seed = 42;

    AdShared *sh = ad_shared_open(path, 1);
    if (!sh) { fprintf(stderr, "cannot open shared file %s\n", path); return 1; }
    ad_shared_write_params(sh, &a);

    Host h;
    if (host_open(&h, so) != 0) { fprintf(stderr, "host_open failed\n"); return 1; }

    /* ---- 1. descriptor ---- */
    CHECK(h.desc->UniqueID == 27001u, "unique id 27001");
    CHECK(!strcmp(h.desc->Label, "autodrums"), "label autodrums");
    CHECK(!strcmp(h.desc->Name, "autodrums drum machine"), "name 'autodrums drum machine'");
    CHECK(h.desc->PortCount == 5, "5 ports");
    CHECK(!strcmp(h.desc->PortNames[0], "Input L") &&
          !strcmp(h.desc->PortNames[1], "Input R") &&
          !strcmp(h.desc->PortNames[2], "Output L") &&
          !strcmp(h.desc->PortNames[3], "Output R") &&
          !strcmp(h.desc->PortNames[4], "Bypass"), "port names in order");
    CHECK((h.desc->PortDescriptors[0] & LADSPA_PORT_INPUT) &&
          (h.desc->PortDescriptors[0] & LADSPA_PORT_AUDIO) &&
          (h.desc->PortDescriptors[2] & LADSPA_PORT_OUTPUT) &&
          (h.desc->PortDescriptors[2] & LADSPA_PORT_AUDIO) &&
          (h.desc->PortDescriptors[4] & LADSPA_PORT_CONTROL) &&
          (h.desc->PortDescriptors[4] & LADSPA_PORT_INPUT),
          "port descriptors (audio in/out, control bypass)");

    /* ---- 2. bit-identical to the CLI render ---- */
    const int N = FS; /* 1 s */
    float *out = (float *)malloc(sizeof(float) * 2 * (size_t)N);
    float *cli = (float *)malloc(sizeof(float) * 2 * (size_t)N);
    if (!out || !cli) { fprintf(stderr, "out of memory\n"); return 1; }

    char cfgfile[640], outraw[640], cmd[2048];
    snprintf(cfgfile, sizeof(cfgfile), "%s/a.conf", dir);
    snprintf(outraw, sizeof(outraw), "%s/out.raw", dir);
    save_config(cfgfile, &a);
    snprintf(cmd, sizeof(cmd), "./autodrums --render --config '%s' --secs 1 --raw > '%s'",
             cfgfile, outraw);
    CHECK(system(cmd) == 0, "standalone CLI --render --raw (config file)");

    int done = 0;
    while (done < N) {
        int n = N - done;
        if (n > BLOCK) n = BLOCK;
        host_silence_block(&h, out + (size_t)done * 2, n);
        done += n;
    }
    FILE *f = fopen(outraw, "rb");
    size_t got = f ? fread(cli, sizeof(float), (size_t)2 * N, f) : 0;
    if (f) fclose(f);
    CHECK(got == (size_t)2 * N, "CLI render has %d frames (%zu floats)", N, got);
    int diff = 0;
    float maxd = 0.0f;
    for (int i = 0; i < 2 * N; ++i) {
        if (out[i] != cli[i]) {
            ++diff;
            if (fabsf(out[i] - cli[i]) > maxd) maxd = fabsf(out[i] - cli[i]);
        }
    }
    CHECK(diff == 0, "plugin output bit-identical to CLI --render (%d differing samples, max %.3g)",
          diff, (double)maxd);
    CHECK(peak_frames(out, N) > 0.05, "rendered pattern is audible (peak %.3f)", peak_frames(out, N));

    /* ---- 6a. published state after real audio (tone in + drums out) ---- */
    {
        float *tone = (float *)malloc(sizeof(float) * 2 * BLOCK * 4);
        float *tout = (float *)malloc(sizeof(float) * 2 * BLOCK * 4);
        if (!tone || !tout) { fprintf(stderr, "out of memory\n"); return 1; }
        int saw_mask = 0;
        /* ~1 s of 220 Hz tone in, drums still playing */
        const int blocks = FS / BLOCK; /* 93 (plus a remainder block) */
        int fed_tone = 0;
        for (int b = 0; b <= blocks; ++b) {
            const int n = (fed_tone + BLOCK <= FS) ? BLOCK : (FS - fed_tone);
            if (n <= 0) break;
            for (int i = 0; i < n; ++i) {
                const double t = (double)(fed_tone + i) / (double)FS;
                tone[2 * i] = tone[2 * i + 1] = (float)(0.25 * sin(2.0 * M_PI * 220.0 * t));
            }
            host_block(&h, tone, tout, n);
            fed_tone += n;
            if (sh->hit_mask) saw_mask = 1;
        }
        free(tone); free(tout);
        CHECK(sh->running == 1, "running flag set while processing");
        CHECK(sh->frames == h.fed, "frame counter %llu == fed %llu", sh->frames, h.fed);
        CHECK(sh->in_level_db > -30.0f && sh->in_level_db < 0.0f,
              "in level %.2f dB in range", sh->in_level_db);
        CHECK(sh->out_level_db > -30.0f && sh->out_level_db < 0.0f,
              "out level %.2f dB in range", sh->out_level_db);
        CHECK(sh->step_serial > 0, "step_serial published (%u)", sh->step_serial);
        CHECK(sh->current_step < 16u, "current_step published (%u)", sh->current_step);
        CHECK(saw_mask || sh->hit_mask != 0, "hit_mask published (nonzero seen: %d, now %u)",
              saw_mask, sh->hit_mask);
        int nonzero_bins = 0, moved = 0;
        for (int b = 0; b < AD_BINS; ++b) {
            if (sh->out_bins_db[b] > -119.0f) ++nonzero_bins;
            if (fabsf(sh->out_bins_db[b] - sh->in_bins_db[b]) > 1.0f) ++moved;
        }
        CHECK(nonzero_bins > 20 && moved > 10,
              "spectrum published (%d bins above floor, %d changed in/out)", nonzero_bins, moved);
    }

    /* ---- 5. bypass is transparent ---- */
    {
        static float blk_in[BLOCK * 2], blk_out[BLOCK * 2];
        for (int i = 0; i < BLOCK; ++i) {
            blk_in[2 * i] = (float)(0.3 * sin(2.0 * M_PI * 440.0 * i / (double)FS));
            blk_in[2 * i + 1] = (float)(0.2 * sin(2.0 * M_PI * 660.0 * i / (double)FS));
        }
        h.bypass = 1.0f;
        host_block(&h, blk_in, blk_out, BLOCK);
        int bdiff = 0;
        for (int i = 0; i < BLOCK * 2; ++i)
            if (blk_out[i] != blk_in[i]) ++bdiff;
        CHECK(bdiff == 0, "bypass transparent (%d differing samples)", bdiff);
        CHECK(sh->bypassed == 1, "bypassed flag published (%d)", sh->bypassed);
        h.bypass = 0.0f;
        host_block(&h, blk_in, blk_out, BLOCK);
        CHECK(sh->bypassed == 0, "bypassed flag cleared (%d)", sh->bypassed);
    }

    /* ---- 6b. deactivate clears running ---- */
    host_close(&h);
    CHECK(sh->running == 0, "deactivate clears the running flag");

    /* ---- 3a. live playing 0->1 through the shared file ---- */
    {
        AdParams b = a;
        b.playing = 0;
        b.seed = 7;
        ad_shared_write_params(sh, &b);
        if (host_open(&h, so) != 0) { fprintf(stderr, "re-open failed\n"); return 1; }
        float *buf = (float *)malloc(sizeof(float) * 2 * BLOCK);
        if (!buf) return 1;
        double pk0 = 0.0;
        for (int blk = 0; blk < 24; ++blk) {
            host_silence_block(&h, buf, BLOCK);
            const double pk = peak_frames(buf, BLOCK);
            if (pk > pk0) pk0 = pk;
        }
        CHECK(pk0 < 1e-4, "playing=0 instance is silent before the live edit (peak %.3g)", pk0);
        const unsigned serial0 = sh->step_serial;
        b.playing = 1;
        ad_shared_write_params(sh, &b);
        double pk1 = 0.0;
        for (int blk = 0; blk < 48; ++blk) {
            host_silence_block(&h, buf, BLOCK);
            if (blk >= 2) {
                const double pk = peak_frames(buf, BLOCK);
                if (pk > pk1) pk1 = pk;
            }
        }
        CHECK(pk1 > 0.05, "live playing 0->1 starts the drums (peak %.3f)", pk1);
        CHECK(sh->step_serial > serial0, "step_serial advances after live start (%u -> %u)",
              serial0, sh->step_serial);
        free(buf);
        host_close(&h);
    }

    /* ---- 3b/4/7. pad through the ring, lane-volume live edit, grid edit,
     *              second activate() ---- */
    {
        AdParams c;
        ad_params_default(&c);
        c.playing = 0;
        c.ceiling = 0.0f;
        c.master = 1.0f;
        c.seed = 5;
        for (int i = 0; i < AD_LANES; ++i) c.lane_vol[i] = 1.0f;
        memset(c.grid, ' ', sizeof(c.grid));
        ad_shared_write_params(sh, &c);
        if (host_open(&h, so) != 0) { fprintf(stderr, "re-open failed\n"); return 1; }

        float *buf = (float *)malloc(sizeof(float) * 2 * BLOCK);
        if (!buf) return 1;

        /* pad 0 through the shared ring (kick synth, lane_vol 1) */
        AdEvent pad0 = { AD_EV_PAD, 0, 0 };
        CHECK(ad_shared_push_event(sh, &pad0) == 1, "pad event queued through shared ring");
        double pk_full = 0.0;
        for (int blk = 0; blk < 24; ++blk) {
            host_silence_block(&h, buf, BLOCK);
            const double pk = peak_frames(buf, BLOCK);
            if (pk > pk_full) pk_full = pk;
        }
        CHECK(pk_full > 0.1, "pad 0 via ring triggers sound (peak %.3f)", pk_full);
        for (int blk = 0; blk < 24; ++blk) host_silence_block(&h, buf, BLOCK); /* let it ring out */

        /* live lane0.volume 1 -> 0.5: next pad is ~-6 dB */
        c.lane_vol[0] = 0.5f;
        ad_shared_write_params(sh, &c);
        CHECK(ad_shared_push_event(sh, &pad0) == 1, "second pad queued");
        double pk_half = 0.0;
        for (int blk = 0; blk < 24; ++blk) {
            host_silence_block(&h, buf, BLOCK);
            const double pk = peak_frames(buf, BLOCK);
            if (pk > pk_half) pk_half = pk;
        }
        const double ratio = pk_full > 0.0 ? pk_half / pk_full : 0.0;
        CHECK(pk_half > 0.02 && fabs(ratio - 0.5) < 0.05,
              "live lane0.volume 1->0.5 halves the pad (%.3f -> %.3f, ratio %.3f)",
              pk_full, pk_half, ratio);
        for (int blk = 0; blk < 24; ++blk) host_silence_block(&h, buf, BLOCK);

        /* grid edit live: only lane2 (hat) on step 0, then playing=1 */
        AdParams g = c;
        g.lane_vol[0] = 1.0f;
        g.playing = 1;
        g.skip_amount = 0.0f;
        g.silence_amount = 0.0f;
        memset(g.grid, ' ', sizeof(g.grid));
        g.grid[2][0] = 'h';
        ad_shared_write_params(sh, &g);
        int saw_hat_step0 = 0;
        for (int blk = 0; blk < 200 && !saw_hat_step0; ++blk) {
            host_silence_block(&h, buf, BLOCK);
            if (sh->current_step == 0u && sh->hit_mask == (1u << 2)) saw_hat_step0 = 1;
        }
        CHECK(saw_hat_step0, "live grid edit: step0 publishes hit_mask lane2 only (hat)");

        /* stop, then a pending volume edit + second activate() must keep it */
        g.playing = 0;
        ad_shared_write_params(sh, &g);
        for (int blk = 0; blk < 48; ++blk) host_silence_block(&h, buf, BLOCK);
        AdParams d = g;
        d.lane_vol[0] = 0.25f;
        ad_shared_write_params(sh, &d); /* pending: not yet run */
        if (h.desc->activate) h.desc->activate(h.h);
        CHECK(ad_shared_push_event(sh, &pad0) == 1, "pad queued for activate() test");
        double pk_quarter = 0.0;
        for (int blk = 0; blk < 24; ++blk) {
            host_silence_block(&h, buf, BLOCK);
            const double pk = peak_frames(buf, BLOCK);
            if (pk > pk_quarter) pk_quarter = pk;
        }
        const double ratio2 = pk_full > 0.0 ? pk_quarter / pk_full : 0.0;
        CHECK(pk_quarter > 0.02 && fabs(ratio2 - 0.25) < 0.05,
              "second activate() keeps pending live edit (pad %.3f vs full %.3f, ratio %.3f)",
              pk_quarter, pk_full, ratio2);
        free(buf);
        host_close(&h);
        CHECK(sh->running == 0, "final deactivate clears running");
    }

    /* ---- 8. master clock follower through the shared clock file ---- */
    {
        GlueClock c;
        AdParams cpar;
        ad_params_default(&cpar);
        cpar.playing = 0; /* local transport off; the clock drives it */
        cpar.bpm = 500.0;
        cpar.seed = 9;
        cpar.skip_amount = 0.0f;
        cpar.silence_amount = 0.0f;
        ad_shared_write_params(sh, &cpar);
        CHECK(glue_clock_apply(clock_path, GLUE_CLOCK_SET_BPM | GLUE_CLOCK_SET_PLAYING,
                               120.0, 0.0, 1, glue_clock_mono_ns(), &c) == 0,
              "create shared clock file for the plugin");
        if (host_open(&h, so) != 0) { fprintf(stderr, "re-open (clock) failed\n"); return 1; }
        float *buf = (float *)malloc(sizeof(float) * 2 * BLOCK);
        if (!buf) return 1;
        const unsigned serial0 = sh->step_serial;
        for (int blk = 0; blk < 24; ++blk) host_silence_block(&h, buf, BLOCK);
        CHECK(sh->clock_linked == 1, "plugin links to the shared clock (%d)", sh->clock_linked);
        CHECK(sh->clock_playing == 1 && fabs(sh->clock_bpm - 120.0) < 1e-9,
              "plugin publishes clock playing/bpm (playing %d bpm %.1f)",
              sh->clock_playing, sh->clock_bpm);
        CHECK(sh->step_serial > serial0,
              "clock playing drives steps despite local playing=0 (%u -> %u)",
              serial0, sh->step_serial);

        /* clock stop freezes the transport */
        unsigned serial_stop;
        CHECK(glue_clock_apply(clock_path, GLUE_CLOCK_SET_PLAYING, 0, 0, 0,
                               glue_clock_mono_ns(), &c) == 0, "pause shared clock");
        for (int blk = 0; blk < 4; ++blk) host_silence_block(&h, buf, BLOCK);
        serial_stop = sh->step_serial;
        for (int blk = 0; blk < 24; ++blk) host_silence_block(&h, buf, BLOCK);
        CHECK(sh->clock_playing == 0, "plugin publishes stopped clock (%d)", sh->clock_playing);
        CHECK(sh->step_serial == serial_stop, "stopped clock emits no new steps (%u == %u)",
              sh->step_serial, serial_stop);

        /* disabling/removing the clock reverts the plugin to its local lab params */
        glue_clock_disable(clock_path);
        for (int blk = 0; blk < 8; ++blk) host_silence_block(&h, buf, BLOCK);
        CHECK(sh->clock_linked == 0, "plugin unlinks after clock disable (%d)", sh->clock_linked);
        CHECK(sh->clock_bpm == 0.0, "plugin clears published clock bpm when unlinked (%.1f)",
              sh->clock_bpm);
        free(buf);
        host_close(&h);
    }

    ad_shared_close(sh);
    free(out); free(cli);
    {
        char rm[600];
        snprintf(rm, sizeof(rm), "rm -rf '%s'", dir);
        if (system(rm) != 0) { /* best effort */ }
    }

    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
