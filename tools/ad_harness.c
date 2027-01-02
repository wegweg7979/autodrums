/* ad_harness.c - numeric checks for the autodrums DSP core (48 kHz unless
 * noted): defaults/clamp, sequencer timing + swing + skip/silence, grid /
 * accent / echo behaviour, the synth kit, WAV sample loading and deferred
 * reloads, pad/kick/saw events, volumes, transport, limiter/ceiling,
 * passthrough latency and determinism/stability.
 *
 * Output is PASS/FAIL lines plus a final "N checks, M failures" tally. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "autodrums_dsp.h"
#include "autodrums_shared.h"
#include "autodrums_wav.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define FS 48000

static int checks, failures;
#define CHECK(cond, ...) do { ++checks; if (!(cond)) { ++failures; \
    fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
    fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } \
    else { printf("PASS "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static char g_tmpdir[256];

static AdParams base_params(void)
{
    AdParams p;
    ad_params_default(&p);
    return p;
}

static void clear_grid(AdParams *p)
{
    memset(p->grid, ' ', sizeof(p->grid));
}

static AdState *make_state(int fs, const AdParams *p)
{
    AdState *st = (AdState *)malloc(sizeof(AdState));
    if (!st) return NULL;
    if (ad_dsp_init(st, fs, 2) != 0) { free(st); return NULL; }
    ad_dsp_set_params(st, p);
    return st;
}

static void free_state(AdState *st)
{
    if (!st) return;
    ad_dsp_free(st);
    free(st);
}

/* Render `frames` of silence through the state (in-place chunks). */
static float *render_silence(AdState *st, long frames, int block)
{
    float *buf = (float *)calloc((size_t)frames * 2, sizeof(float));
    if (!buf) return NULL;
    long done = 0;
    while (done < frames) {
        long n = frames - done;
        if (n > block) n = block;
        ad_dsp_process(st, buf + (size_t)done * 2, (int)n);
        done += n;
    }
    return buf;
}

static double peak_range(const float *buf, long from, long to)
{
    double pk = 0.0;
    for (long i = from; i < to; ++i) {
        double a = fabs((double)buf[2 * i]);
        double b = fabs((double)buf[2 * i + 1]);
        if (a > pk) pk = a;
        if (b > pk) pk = b;
    }
    return pk;
}

static double rms_range(const float *buf, long from, long to)
{
    double s = 0.0;
    long n = 0;
    for (long i = from; i < to; ++i) {
        s += (double)buf[2 * i] * buf[2 * i] + (double)buf[2 * i + 1] * buf[2 * i + 1];
        n += 2;
    }
    return n > 0 ? sqrt(s / (double)n) : 0.0;
}

static int all_finite(const float *buf, long frames)
{
    for (long i = 0; i < frames * 2; ++i)
        if (!isfinite(buf[i])) return 0;
    return 1;
}

/* ---- step tick recording (one sample at a time) ---- */

typedef struct { long frame; unsigned int step; unsigned int mask; } Tick;

static int record_ticks(AdState *st, long frames, Tick *ticks, int max_ticks)
{
    unsigned int prev = st->step_serial;
    int n = 0;
    float buf[2];
    for (long f = 0; f < frames; ++f) {
        buf[0] = buf[1] = 0.0f;
        ad_dsp_process(st, buf, 1);
        if (st->step_serial != prev) {
            prev = st->step_serial;
            if (n < max_ticks) {
                ticks[n].frame = f;
                ticks[n].step = st->current_step;
                ticks[n].mask = st->hit_mask;
                ++n;
            }
        }
    }
    return n;
}

/* ---- WAV fixtures (written locally; decoded by ad_wav_load in the DSP) ---- */

static void wr16(unsigned char *p, unsigned v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); }
static void wr32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16); p[3] = (unsigned char)(v >> 24);
}

static int write_wav16_mono(const char *path, int rate, long frames, double freq, double amp)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    unsigned char hdr[44];
    const uint32_t data = (uint32_t)frames * 2u;
    memcpy(hdr, "RIFF", 4); wr32(hdr + 4, 36 + data); memcpy(hdr + 8, "WAVE", 4);
    memcpy(hdr + 12, "fmt ", 4); wr32(hdr + 16, 16); wr16(hdr + 20, 1); wr16(hdr + 22, 1);
    wr32(hdr + 24, (uint32_t)rate); wr32(hdr + 28, (uint32_t)rate * 2); wr16(hdr + 32, 2); wr16(hdr + 34, 16);
    memcpy(hdr + 36, "data", 4); wr32(hdr + 40, data);
    fwrite(hdr, 1, sizeof(hdr), f);
    for (long i = 0; i < frames; ++i) {
        const int16_t s = (int16_t)lround(amp * 32767.0 * sin(2.0 * M_PI * freq * (double)i / (double)rate));
        unsigned char b[2] = { (unsigned char)s, (unsigned char)((unsigned)s >> 8) };
        fwrite(b, 1, 2, f);
    }
    fclose(f);
    return 0;
}

static int write_wav24_stereo(const char *path, int rate, long frames,
                              double f_l, double a_l, double f_r, double a_r)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    unsigned char hdr[44];
    const uint32_t data = (uint32_t)frames * 6u;
    memcpy(hdr, "RIFF", 4); wr32(hdr + 4, 36 + data); memcpy(hdr + 8, "WAVE", 4);
    memcpy(hdr + 12, "fmt ", 4); wr32(hdr + 16, 16); wr16(hdr + 20, 1); wr16(hdr + 22, 2);
    wr32(hdr + 24, (uint32_t)rate); wr32(hdr + 28, (uint32_t)rate * 6); wr16(hdr + 32, 6); wr16(hdr + 34, 24);
    memcpy(hdr + 36, "data", 4); wr32(hdr + 40, data);
    fwrite(hdr, 1, sizeof(hdr), f);
    for (long i = 0; i < frames; ++i) {
        const double sig[2] = { a_l * sin(2.0 * M_PI * f_l * (double)i / (double)rate),
                                a_r * sin(2.0 * M_PI * f_r * (double)i / (double)rate) };
        for (int ch = 0; ch < 2; ++ch) {
            int32_t v = (int32_t)lround(sig[ch] * 8388607.0);
            unsigned char b[3] = { (unsigned char)v, (unsigned char)((uint32_t)v >> 8),
                                   (unsigned char)((uint32_t)v >> 16) };
            fwrite(b, 1, 3, f);
        }
    }
    fclose(f);
    return 0;
}

static int write_wavfloat_stereo(const char *path, int rate, long frames,
                                 double f_l, double a_l, double f_r, double a_r)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    unsigned char hdr[44];
    const uint32_t data = (uint32_t)frames * 8u;
    memcpy(hdr, "RIFF", 4); wr32(hdr + 4, 36 + data); memcpy(hdr + 8, "WAVE", 4);
    memcpy(hdr + 12, "fmt ", 4); wr32(hdr + 16, 16); wr16(hdr + 20, 3); wr16(hdr + 22, 2);
    wr32(hdr + 24, (uint32_t)rate); wr32(hdr + 28, (uint32_t)rate * 8); wr16(hdr + 32, 8); wr16(hdr + 34, 32);
    memcpy(hdr + 36, "data", 4); wr32(hdr + 40, data);
    fwrite(hdr, 1, sizeof(hdr), f);
    for (long i = 0; i < frames; ++i) {
        float sig[2] = { (float)(a_l * sin(2.0 * M_PI * f_l * (double)i / (double)rate)),
                         (float)(a_r * sin(2.0 * M_PI * f_r * (double)i / (double)rate)) };
        fwrite(sig, sizeof(float), 2, f);
    }
    fclose(f);
    return 0;
}

/* Goertzel-ish band energy over a mono mix at a few probe frequencies. */
static double band_energy(const float *l, const float *r, long frames,
                          const double *freqs, int nfreq, double fs)
{
    double total = 0.0;
    for (int k = 0; k < nfreq; ++k) {
        const double w = 2.0 * M_PI * freqs[k] / fs;
        const double cw = cos(w), sw = sin(w);
        (void)cw; (void)sw;
        /* direct DFT (frames are at most ~58k, probe count is small) */
        double sr = 0.0, si = 0.0;
        for (long i = 0; i < frames; ++i) {
            const double x = 0.5 * ((double)l[i] + (double)r[i]);
            const double ph = w * (double)i;
            sr += x * cos(ph);
            si -= x * sin(ph);
        }
        total += sr * sr + si * si;
    }
    return total;
}

int main(void)
{
    char tmpl[] = "/tmp/adharnessXXXXXX";
    if (!mkdtemp(tmpl)) { perror("mkdtemp"); return 1; }
    snprintf(g_tmpdir, sizeof(g_tmpdir), "%s", tmpl);
    char short_wav[512], mono44_wav[512], stereo24_wav[512], float_wav[512];
    snprintf(short_wav, sizeof(short_wav), "%s/short.wav", g_tmpdir);
    snprintf(mono44_wav, sizeof(mono44_wav), "%s/mono44.wav", g_tmpdir);
    snprintf(stereo24_wav, sizeof(stereo24_wav), "%s/stereo24.wav", g_tmpdir);
    snprintf(float_wav, sizeof(float_wav), "%s/float.wav", g_tmpdir);
    /* 10 ms constant-amplitude click-ish sine for ratio tests, 48 kHz. */
    if (write_wav16_mono(short_wav, FS, FS / 100, 440.0, 0.5) != 0 ||
        write_wav16_mono(mono44_wav, 44100, 44100, 440.0, 0.5) != 0 ||
        write_wav24_stereo(stereo24_wav, FS, FS / 2, 440.0, 0.5, 880.0, 0.25) != 0 ||
        write_wavfloat_stereo(float_wav, FS, FS / 2, 330.0, 0.4, 990.0, 0.2) != 0) {
        fprintf(stderr, "cannot write WAV fixtures in %s\n", g_tmpdir);
        return 1;
    }

    /* ================= 1. defaults / clamp / shared round-trip ================= */
    {
        AdParams p = base_params();
        CHECK(p.bpm == 500.0, "default bpm 500 (musical 125)");
        CHECK(p.swing == 0.0, "default swing 0");
        CHECK(p.skip_amount == 0.6f, "default skip_amount 0.6");
        CHECK(p.silence_amount == 0.005f, "default silence_amount 0.005");
        CHECK(p.samples_amount == 0.01f, "default samples_amount 0.01");
        static const float dv[7] = { 1.0f, 1.0f, 0.8f, 0.8f, 0.8f, 0.7f, 0.6f };
        int vok = 1;
        for (int i = 0; i < AD_LANES; ++i) vok = vok && p.lane_vol[i] == dv[i];
        CHECK(vok, "default lane_vol {1,1,.8,.8,.8,.7,.6}");
        CHECK(p.master == 1.0f && p.ceiling == -1.0f && p.playing == 0 && p.seed == 1u,
              "default master 1 ceiling -1 stopped seed 1");
        CHECK(memcmp(p.grid[0], "k   k   Kk  k   ", 16) == 0, "default grid lane0");
        CHECK(memcmp(p.grid[1], "  s           s ", 16) == 0, "default grid lane1");
        CHECK(memcmp(p.grid[2], " h h hhh  hh h h", 16) == 0, "default grid lane2");
        CHECK(memcmp(p.grid[3], "        c       ", 16) == 0, "default grid lane3");
        CHECK(memcmp(p.grid[4], "t               ", 16) == 0, "default grid lane4");
        CHECK(memcmp(p.grid[5], "  r             ", 16) == 0, "default grid lane5");
        CHECK(memcmp(p.grid[6], "    o           ", 16) == 0, "default grid lane6");

        AdParams c = p;
        c.bpm = 1e9; c.swing = 9.0; c.skip_amount = -2.0f; c.silence_amount = 99.0f;
        c.samples_amount = NAN; c.master = 5.0f; c.ceiling = 30.0f; c.playing = 7;
        c.lane_vol[0] = -1.0f; c.lane_vol[1] = NAN; c.lane_vol[2] = 2.0f;
        c.bpm = NAN;
        memset(c.grid[0], 'x', 16);
        memcpy(c.grid[1], "XsSsXxKk hHcCoOo", 16);
        memset(c.sample_path[0], 'a', AD_PATH_MAX);
        ad_params_clamp(&c);
        CHECK(c.bpm == 500.0, "clamp NaN bpm -> default 500 (got %g)", c.bpm);
        CHECK(c.swing == 0.5, "clamp swing high -> 0.5");
        CHECK(c.skip_amount == 0.0f, "clamp skip low -> 0");
        CHECK(c.silence_amount == 1.0f, "clamp silence high -> 1");
        CHECK(c.samples_amount == 0.01f, "clamp NaN samples_amount -> default 0.01");
        CHECK(c.master == 1.0f && c.ceiling == 0.0f && c.playing == 1, "clamp master/ceiling/playing");
        CHECK(c.lane_vol[0] == 0.0f && c.lane_vol[1] == 1.0f && c.lane_vol[2] == 1.0f,
              "clamp lane_vol (NaN lane1 -> its default 1.0)");
        int g0ok = 1;
        for (int j = 0; j < 16; ++j) g0ok = g0ok && c.grid[0][j] == ' ';
        CHECK(g0ok, "grid sanitised: foreign chars -> space (lane0)");
        CHECK(memcmp(c.grid[1], " sSs            ", 16) == 0,
              "grid sanitised: lane1 keeps only s/S/space (got '%.16s')", c.grid[1]);
        CHECK(c.sample_path[0][AD_PATH_MAX - 1] == '\0', "path NUL-terminated at slot end");

        /* shared round-trip + event ring */
        char spath[512];
        snprintf(spath, sizeof(spath), "%s/shared", g_tmpdir);
        AdShared *sh = ad_shared_open(spath, 1);
        CHECK(sh != NULL, "shared open create=1");
        if (sh) {
            AdParams w = base_params();
            w.bpm = 640.0; w.swing = 0.25; w.skip_amount = 0.3f; w.playing = 1; w.seed = 99;
            memcpy(w.grid[2], "H hH hH hH hH h ", 16);
            snprintf(w.sample_path[1], sizeof(w.sample_path[1]), "%s", short_wav);
            w.reload_epoch[1] = 5;
            w.lane_vol[3] = 0.33f;
            ad_shared_write_params(sh, &w);
            AdParams got;
            const int ok = ad_shared_read_params(sh, &got);
            CHECK(ok && got.bpm == 640.0 && got.swing == 0.25 && got.skip_amount == 0.3f &&
                  got.playing == 1 && got.seed == 99u && got.reload_epoch[1] == 5 &&
                  got.lane_vol[3] == 0.33f && !strcmp(got.sample_path[1], short_wav) &&
                  memcmp(got.grid[2], "H hH hH hH hH h ", 16) == 0,
                  "params round-trip through shared file");
            AdEvent e1 = { AD_EV_PAD, 3, 0 }, e2 = { AD_EV_KICK, 64, 0 }, e3 = { AD_EV_ALL_OFF, 0, 0 };
            CHECK(ad_shared_push_event(sh, &e1) && ad_shared_push_event(sh, &e2) &&
                  ad_shared_push_event(sh, &e3), "event ring push x3");
            AdEvent o;
            CHECK(ad_shared_pop_event(sh, &o) && o.type == AD_EV_PAD && o.a == 3, "ring FIFO 1 (pad)");
            CHECK(ad_shared_pop_event(sh, &o) && o.type == AD_EV_KICK && o.a == 64, "ring FIFO 2 (kick)");
            CHECK(ad_shared_pop_event(sh, &o) && o.type == AD_EV_ALL_OFF, "ring FIFO 3 (all-off)");
            CHECK(!ad_shared_pop_event(sh, &o), "ring empty after drain");
            ad_shared_close(sh);
        }
    }

    /* ================= 2. sequencer timing ================= */
    {
        AdParams p = base_params();
        p.skip_amount = 0.0f; p.silence_amount = 0.0f; p.playing = 1;
        AdState *st = make_state(FS, &p);
        CHECK(st != NULL, "init for timing");
        Tick tk[32];
        const int n = record_ticks(st, FS * 2, tk, 32);
        CHECK(n >= 10, ">=10 ticks in 2 s (got %d)", n);
        if (n >= 3) {
            CHECK(tk[0].frame == 0, "first step at frame 0 (immediate on playing 0->1)");
            int ivok = 1;
            for (int i = 1; i < n && i < 12; ++i) {
                const long iv = tk[i].frame - tk[i - 1].frame;
                if (iv < 5760 - 1 || iv > 5760 + 1) ivok = 0;
            }
            CHECK(ivok, "bpm 500 intervals 5760 +/-1 samples");
            int seqok = 1;
            for (int i = 0; i < n && i < 16; ++i)
                if ((int)tk[i].step != i % 16) seqok = 0;
            CHECK(seqok, "current_step sequence 0,1,2,...");
        }
        free_state(st);

        p.bpm = 1000.0;
        st = make_state(FS, &p);
        const int n2 = record_ticks(st, FS, tk, 32);
        int ivok2 = n2 >= 5;
        for (int i = 1; i < n2; ++i) {
            const long iv = tk[i].frame - tk[i - 1].frame;
            if (iv < 2880 - 1 || iv > 2880 + 1) ivok2 = 0;
        }
        CHECK(ivok2, "bpm 1000 intervals 2880 +/-1 samples (%d ticks)", n2);
        free_state(st);
    }

    /* ================= 3. swing ================= */
    {
        AdParams p = base_params();
        p.skip_amount = 0.0f; p.silence_amount = 0.0f; p.playing = 1; p.swing = 0.5;
        AdState *st = make_state(FS, &p);
        Tick tk[32];
        const int n = record_ticks(st, FS * 2, tk, 32);
        int ok = n >= 6;
        for (int i = 1; i < n && i < 8; ++i) {
            const long iv = tk[i].frame - tk[i - 1].frame;
            const long want = ((i - 1) % 2 == 0) ? 8640 : 2880; /* played even, odd, ... */
            if (labs(iv - want) > 2) ok = 0;
        }
        CHECK(ok, "swing 0.5 at bpm 500: alternating 8640/2880 +/-2 (%d ticks)", n);
        free_state(st);
    }

    /* ================= 4. grid / lanes / accent ================= */
    {
        AdParams p = base_params();
        p.skip_amount = 0.0f; p.silence_amount = 0.0f; p.playing = 1;
        clear_grid(&p);
        const char lc[7] = { 'k', 's', 'h', 'c', 't', 'r', 'o' };
        for (int lane = 0; lane < 7; ++lane) p.grid[lane][lane] = lc[lane];
        AdState *st = make_state(FS, &p);
        Tick tk[16];
        const int n = record_ticks(st, (long)(8.5 * 5760), tk, 16);
        int ok = n >= 7;
        for (int i = 0; i < 7 && i < n; ++i)
            if (tk[i].mask != (unsigned int)(1u << i)) ok = 0;
        CHECK(ok, "one lane per step: hit_mask follows the grid (%d ticks)", n);
        free_state(st);

        /* accent ratio + kick echo, isolated with the 10 ms sample on lane 0/1 */
        p = base_params();
        p.skip_amount = 0.0f; p.silence_amount = 0.0f; p.playing = 1;
        p.ceiling = 0.0f;
        for (int i = 0; i < AD_LANES; ++i) p.lane_vol[i] = 1.0f;
        clear_grid(&p);
        p.grid[0][0] = 'k'; p.grid[0][1] = 'K';
        p.grid[1][2] = 's'; p.grid[1][3] = 'S';
        snprintf(p.sample_path[0], sizeof(p.sample_path[0]), "%s", short_wav);
        p.reload_epoch[0] = 1;
        snprintf(p.sample_path[1], sizeof(p.sample_path[1]), "%s", short_wav);
        p.reload_epoch[1] = 1;
        st = make_state(FS, &p);
        float *buf = render_silence(st, FS, 512);
        const long stepf = 5760;
        const double pk0 = peak_range(buf, 0, 2400);                    /* step0 normal kick */
        const double pk1 = peak_range(buf, stepf, stepf + 2400);        /* step1 accent kick */
        const double pk1e = peak_range(buf, stepf + 4800 - 600, stepf + 4800 + 600); /* echo */
        const double pk2 = peak_range(buf, 2 * stepf, 2 * stepf + 2400);
        const double pk4 = peak_range(buf, 4 * stepf, 4 * stepf + 2400);
        CHECK(pk0 > 0.1 && pk1 > 0.1, "accent test peaks present (%.3f / %.3f)", pk0, pk1);
        CHECK(fabs(pk1 / pk0 - 1.17647) / 1.17647 < 0.05,
              "accent/normal peak ratio %.4f (want 1.176 +/-5%%)", pk1 / pk0);
        CHECK(fabs(pk1e / pk0 - 0.82353) / 0.82353 < 0.08,
              "accented-kick echo ratio %.4f at +100 ms (want 0.7/0.85=%.3f +/-8%%)",
              pk1e / pk0, 0.7 / 0.85);
        CHECK(pk2 > 0.1, "snare step present (%.3f)", pk2);
        CHECK(pk4 < 1e-3, "empty step is silence (peak %.2g)", pk4);
        free(buf);
        free_state(st);
    }

    /* ================= 5. skip / silence ================= */
    {
        AdParams p = base_params();
        p.playing = 1; p.skip_amount = 1.0f; p.silence_amount = 0.0f;
        AdState *st = make_state(FS, &p);
        Tick tk[16];
        const int n = record_ticks(st, (long)(6 * 5760), tk, 16);
        int ok = n >= 5;
        for (int i = 0; i < n && i < 5; ++i)
            if ((int)tk[i].step != (2 * i + 1) % 16) ok = 0;
        CHECK(ok, "skip=1: pattern read shifted +1, steps advance by 2");
        free_state(st);

        p.skip_amount = 0.0f; p.silence_amount = 1.0f;
        st = make_state(FS, &p);
        const int n2 = record_ticks(st, (long)(6 * 5760), tk, 16);
        int ok2 = n2 >= 5;
        for (int i = 0; i < n2 && i < 5; ++i)
            if ((int)tk[i].step != i % 16 || tk[i].mask != 0) ok2 = 0;
        CHECK(ok2, "silence=1: steps advance by 1, hit_mask stays 0");
        free_state(st);

        st = make_state(FS, &p); /* silence=1 still in p */
        float *buf = render_silence(st, FS / 2, 512);
        CHECK(peak_range(buf, 0, FS / 2) < 1e-4, "silence=1: no hits ever (peak %.2g)",
              peak_range(buf, 0, FS / 2));
        free(buf);
        free_state(st);

        p = base_params();
        p.playing = 1; p.skip_amount = 0.5f; p.silence_amount = 0.5f; p.seed = 42;
        AdState *a = make_state(FS, &p);
        AdState *b = make_state(FS, &p);
        float *ba = render_silence(a, FS * 2, 512);
        float *bb = render_silence(b, FS * 2, 512);
        CHECK(ba && bb && memcmp(ba, bb, sizeof(float) * 2 * FS * 2) == 0,
              "skip/silence=0.5 seed 42: two runs bit-identical");
        free(ba); free(bb);
        free_state(a); free_state(b);
    }

    /* ================= 6. synth kit ================= */
    {
        static const double secs[7] = { 0.28, 0.22, 0.06, 1.2, 0.35, 0.9, 0.4 };
        static const double lowf[5] = { 30, 50, 80, 120, 180 };
        static const double highf[4] = { 3000, 5000, 8000, 12000 };
        for (int lane = 0; lane < 7; ++lane) {
            float *L = NULL, *R = NULL;
            long frames = 0;
            const int rc = ad_synth_fill(lane, FS, &L, &R, &frames);
            const long want = (long)((double)FS * secs[lane]);
            CHECK(rc == 0 && L && R && labs(frames - want) <= 1,
                  "lane %s synth: %ld frames (want %ld)", ad_lane_name(lane), frames, want);
            if (!L || !R) continue;
            int fin = 1;
            double ss = 0.0;
            for (long i = 0; i < frames; ++i) {
                if (!isfinite(L[i]) || !isfinite(R[i])) fin = 0;
                ss += (double)L[i] * L[i] + (double)R[i] * R[i];
            }
            const double rms = sqrt(ss / (double)(2 * frames));
            CHECK(fin, "lane %s synth finite", ad_lane_name(lane));
            CHECK(rms > 0.01, "lane %s synth RMS %.4f > 0.01", ad_lane_name(lane), rms);
            const long first_n = FS / 20;                 /* first 50 ms */
            const long last_from = frames - FS / 100;     /* last 10 ms */
            double s1 = 0.0, s2 = 0.0;
            for (long i = 0; i < first_n && i < frames; ++i) s1 += (double)L[i] * L[i];
            for (long i = last_from; i < frames; ++i) s2 += (double)L[i] * L[i];
            const double first_rms = sqrt(s1 / (double)(first_n < frames ? first_n : frames));
            const double last_rms = sqrt(s2 / (double)(frames - last_from > 0 ? frames - last_from : 1));
            CHECK(last_rms < first_rms, "lane %s decays (first %.4f > last %.4f)",
                  ad_lane_name(lane), first_rms, last_rms);
            if (lane == 0 || lane == 4) {
                const double elo = band_energy(L, R, frames, lowf, 5, FS);
                const double ehi = band_energy(L, R, frames, highf, 4, FS);
                CHECK(elo > ehi, "lane %s energy <200 Hz > >2 kHz (%.3g vs %.3g)",
                      ad_lane_name(lane), elo, ehi);
            }
            if (lane == 2 || lane == 3 || lane == 6) {
                const double elo = band_energy(L, R, frames, lowf, 3, FS);
                const double ehi = band_energy(L, R, frames, highf, 4, FS);
                CHECK(ehi > elo, "lane %s energy >2 kHz > <300 Hz (%.3g vs %.3g)",
                      ad_lane_name(lane), ehi, elo);
            }
            if (lane == 2) {
                double sd = 0.0;
                for (long i = 0; i < frames; ++i) { const double d = (double)L[i] - (double)R[i]; sd += d * d; }
                CHECK(sqrt(sd / (double)frames) > 0.01, "closed hat stereo decorrelated (diff RMS %.4f)",
                      sqrt(sd / (double)frames));
            }
            free(L); free(R);
        }
        CHECK(ad_lane_count() == 7 && ad_step_count() == 16, "lane/step counts 7/16");
        CHECK(!strcmp(ad_lane_name(0), "kick") && !strcmp(ad_lane_name(6), "ophat") &&
              !strcmp(ad_lane_name(99), ""), "lane names");
    }

    /* ================= 7. WAV samples ================= */
    {
        /* 44.1 kHz 1 s mono sine on lane 1 at 48 kHz: resampled by the
         * rate ratio (44100/48000), so it lasts ~1.0 s of output. */
        AdParams p = base_params();
        p.playing = 0; p.ceiling = 0.0f;
        for (int i = 0; i < AD_LANES; ++i) p.lane_vol[i] = 1.0f;
        snprintf(p.sample_path[1], sizeof(p.sample_path[1]), "%s", mono44_wav);
        p.reload_epoch[1] = 1;
        AdState *st = make_state(FS, &p);
        AdEvent pad = { AD_EV_PAD, 1, 0 };
        ad_dsp_event(st, &pad);
        float *buf = render_silence(st, FS + FS / 4, 512);
        long last = -1;
        for (long i = 0; i < FS + FS / 4; ++i)
            if (fabs((double)buf[2 * i]) > 0.05) last = i;
        CHECK(last > 0, "44.1 kHz sample sounds on lane1");
        const long want_last = 44100L * FS / 44100 + 240; /* 48000 + limiter delay */
        CHECK(labs(last - want_last) < 2400,
              "44.1 kHz 1 s lasts ~1.0 s at 48 kHz (last loud frame %ld, want ~%ld)",
              last, want_last);
        CHECK(peak_range(buf, 1000, 20000) > 0.3, "44.1 kHz sample peak %.3f",
              peak_range(buf, 1000, 20000));
        free(buf);
        free_state(st);

        /* 24-bit stereo: L amp .5 @440, R amp .25 @880 on lane 2. */
        p = base_params();
        p.playing = 0; p.ceiling = 0.0f;
        for (int i = 0; i < AD_LANES; ++i) p.lane_vol[i] = 1.0f;
        snprintf(p.sample_path[2], sizeof(p.sample_path[2]), "%s", stereo24_wav);
        p.reload_epoch[2] = 1;
        st = make_state(FS, &p);
        AdEvent pad2 = { AD_EV_PAD, 2, 0 };
        ad_dsp_event(st, &pad2);
        buf = render_silence(st, FS / 2, 512);
        double pl = 0.0, pr = 0.0;
        for (long i = 1000; i < 20000; ++i) {
            if (fabs((double)buf[2 * i]) > pl) pl = fabs((double)buf[2 * i]);
            if (fabs((double)buf[2 * i + 1]) > pr) pr = fabs((double)buf[2 * i + 1]);
        }
        CHECK(pl > 0.3 && pr > 0.15 && fabs(pl / pr - 2.0) < 0.2,
              "24-bit stereo peaks L %.3f R %.3f (ratio %.2f, channels differ)", pl, pr, pl / pr);
        free(buf);
        free_state(st);

        /* float32 stereo on lane 3. */
        p = base_params();
        p.playing = 0; p.ceiling = 0.0f;
        for (int i = 0; i < AD_LANES; ++i) p.lane_vol[i] = 1.0f;
        snprintf(p.sample_path[3], sizeof(p.sample_path[3]), "%s", float_wav);
        p.reload_epoch[3] = 1;
        st = make_state(FS, &p);
        AdEvent pad3 = { AD_EV_PAD, 3, 0 };
        ad_dsp_event(st, &pad3);
        buf = render_silence(st, FS / 2, 512);
        pl = peak_range(buf, 1000, 20000);
        CHECK(pl > 0.2 && pl < 0.6 && all_finite(buf, FS / 2),
              "float32 stereo sample plays (peak %.3f)", pl);
        free(buf);
        free_state(st);

        /* missing file -> synth fallback (non-silent) */
        p = base_params();
        p.playing = 0; p.ceiling = 0.0f;
        for (int i = 0; i < AD_LANES; ++i) p.lane_vol[i] = 1.0f;
        snprintf(p.sample_path[1], sizeof(p.sample_path[1]), "%s/does-not-exist.wav", g_tmpdir);
        p.reload_epoch[1] = 3;
        st = make_state(FS, &p);
        ad_dsp_event(st, &pad);
        buf = render_silence(st, FS / 4, 512);
        CHECK(peak_range(buf, 0, FS / 4) > 0.1 && all_finite(buf, FS / 4),
              "missing sample falls back to synth (peak %.3f)", peak_range(buf, 0, FS / 4));
        free(buf);
        free_state(st);

        /* deferred reload while a voice sounds */
        p = base_params();
        p.playing = 0; p.ceiling = 0.0f;
        for (int i = 0; i < AD_LANES; ++i) p.lane_vol[i] = 1.0f;
        st = make_state(FS, &p);
        AdEvent pad0 = { AD_EV_PAD, 0, 0 };
        ad_dsp_event(st, &pad0);                              /* synth kick, 280 ms */
        float *b1 = render_silence(st, FS / 100, 512);        /* 10 ms in */
        AdParams q = p;
        snprintf(q.sample_path[0], sizeof(q.sample_path[0]), "%s", short_wav);
        q.reload_epoch[0] = 1;
        ad_dsp_set_params(st, &q);                            /* must defer */
        float *b2 = render_silence(st, FS / 2, 512);
        CHECK(all_finite(b1, FS / 100) && all_finite(b2, FS / 2),
              "reload while sounding: no crash/NaN");
        CHECK(peak_range(b2, 0, FS / 5) > 0.05,
              "reload while sounding: first voice rings out (peak %.3f)", peak_range(b2, 0, FS / 5));
        ad_dsp_event(st, &pad0);                              /* now the short WAV */
        float *b3 = render_silence(st, FS / 4, 512);
        CHECK(peak_range(b3, 0, FS / 4) > 0.3 && peak_range(b3, FS / 5, FS / 4) < 0.05,
              "deferred reload lands after voice ends (short sample peak %.3f, tail %.3g)",
              peak_range(b3, 0, FS / 4), peak_range(b3, FS / 5, FS / 4));
        free(b1); free(b2); free(b3);
        free_state(st);
    }

    /* ================= 8. events ================= */
    {
        for (int lane = 0; lane < 7; ++lane) {
            AdParams p = base_params();
            p.playing = 0; p.ceiling = 0.0f;
            for (int i = 0; i < AD_LANES; ++i) p.lane_vol[i] = 1.0f;
            AdState *st = make_state(FS, &p);
            AdEvent e = { AD_EV_PAD, (uint32_t)lane, 0 };
            ad_dsp_event(st, &e);
            float *buf = render_silence(st, FS / 10, 512);
            const double pk = peak_range(buf, 0, FS / 10);
            CHECK(pk > 0.05, "pad %d (%s) triggers (peak %.3f)", lane, ad_lane_name(lane), pk);
            free(buf);
            free_state(st);
        }

        /* pad 7: four snare taps with the short sample isolating them */
        {
            AdParams p = base_params();
            p.playing = 0; p.ceiling = 0.0f;
            for (int i = 0; i < AD_LANES; ++i) p.lane_vol[i] = 1.0f;
            snprintf(p.sample_path[1], sizeof(p.sample_path[1]), "%s", short_wav);
            p.reload_epoch[1] = 1;
            AdState *st = make_state(FS, &p);
            AdEvent e = { AD_EV_PAD, 7, 0 };
            ad_dsp_event(st, &e);
            float *buf = render_silence(st, FS * 3 / 5, 512);
            double peaks[4];
            for (int tap = 0; tap < 4; ++tap) {
                const long c = (long)(tap * 0.090 * FS);
                peaks[tap] = peak_range(buf, c > 600 ? c - 600 : 0, c + 1200);
            }
            int ok = peaks[0] > 0.1;
            for (int tap = 1; tap < 4; ++tap) {
                const double ratio = peaks[tap] / peaks[tap - 1];
                if (fabs(ratio - 0.5) / 0.5 > 0.10) ok = 0;
            }
            CHECK(ok, "pad 7 taps at 0/90/180/270 ms halve each time (%.3f %.3f %.3f %.3f)",
                  peaks[0], peaks[1], peaks[2], peaks[3]);
            free(buf);
            free_state(st);
        }

        /* AD_EV_KICK uses the synth kick even with a WAV on lane 0 */
        {
            AdParams p = base_params();
            p.playing = 0; p.ceiling = 0.0f;
            for (int i = 0; i < AD_LANES; ++i) p.lane_vol[i] = 1.0f;
            AdEvent kick = { AD_EV_KICK, 127, 0 };
            AdState *ref = make_state(FS, &p);
            ad_dsp_event(ref, &kick);
            float *bref = render_silence(ref, FS / 5, 512);

            snprintf(p.sample_path[0], sizeof(p.sample_path[0]), "%s", short_wav);
            p.reload_epoch[0] = 1;
            AdState *st = make_state(FS, &p);
            ad_dsp_event(st, &kick);
            float *b = render_silence(st, FS / 5, 512);
            CHECK(b && bref && memcmp(b, bref, sizeof(float) * 2 * (FS / 5)) == 0,
                  "AD_EV_KICK bit-identical to synth-kick reference despite lane0 WAV");
            AdEvent pad0 = { AD_EV_PAD, 0, 0 };
            AdState *st2 = make_state(FS, &p);
            ad_dsp_event(st2, &pad0);
            float *bpad = render_silence(st2, FS / 5, 512);
            CHECK(bpad && memcmp(bpad, bref, sizeof(float) * 2 * (FS / 5)) != 0,
                  "pad 0 with lane0 WAV differs from the kick synth");
            free(bref); free(b); free(bpad);
            free_state(ref); free_state(st); free_state(st2);
        }

        /* saw: explicit freq, decay, silence after; a=0 picks from the list */
        {
            AdParams p = base_params();
            p.playing = 0; p.ceiling = 0.0f;
            for (int i = 0; i < AD_LANES; ++i) p.lane_vol[i] = 1.0f;
            AdState *st = make_state(FS, &p);
            AdEvent saw = { AD_EV_SAW, 110, 0 };
            ad_dsp_event(st, &saw);
            float *buf = render_silence(st, FS / 2, 512);
            const double r_early = rms_range(buf, 1000, 1000 + FS / 20);
            const double r_late = rms_range(buf, (long)(0.13 * FS), (long)(0.18 * FS));
            CHECK(all_finite(buf, FS / 2) && peak_range(buf, 0, FS / 20) > 0.05,
                  "saw 110 Hz sounds, finite (peak %.3f)", peak_range(buf, 0, FS / 20));
            CHECK(r_late < r_early, "saw decays (early RMS %.4f > late %.4f)", r_early, r_late);
            CHECK(peak_range(buf, (long)(0.25 * FS), FS / 2) < 1e-3,
                  "saw ends by ~180 ms (tail peak %.2g)", peak_range(buf, (long)(0.25 * FS), FS / 2));
            free(buf);
            free_state(st);

            static const double bass[12] = { 16.35, 17.32, 18.35, 19.45, 20.60, 21.83,
                                             23.12, 24.50, 25.96, 27.50, 29.14, 30.87 };
            st = make_state(FS, &p);
            AdEvent saw0 = { AD_EV_SAW, 0, 0 };
            ad_dsp_event(st, &saw0);
            double got_freq = -1.0;
            for (int vi = 0; vi < AD_MAX_VOICES; ++vi)
                if (st->voices[vi].active && st->voices[vi].kind == AD_VOICE_SAW)
                    got_freq = (double)st->fs / st->voices[vi].saw_period;
            int in_list = 0;
            for (int k = 0; k < 12; ++k)
                if (got_freq > 0 && fabs(got_freq - bass[k] * 4.0) < 0.01) in_list = 1;
            CHECK(in_list, "saw a=0 picks a bass-list freq x4 (got %.2f Hz)", got_freq);
            free_state(st);
        }

        /* ALL_OFF */
        {
            AdParams p = base_params();
            p.playing = 0; p.ceiling = 0.0f;
            for (int i = 0; i < AD_LANES; ++i) p.lane_vol[i] = 1.0f;
            AdState *st = make_state(FS, &p);
            AdEvent pad3 = { AD_EV_PAD, 3, 0 };
            ad_dsp_event(st, &pad3);
            float *b1 = render_silence(st, FS / 100, 512);
            AdEvent off = { AD_EV_ALL_OFF, 0, 0 };
            ad_dsp_event(st, &off);
            float *b2 = render_silence(st, FS / 4, 512);
            CHECK(ad_dsp_active_voices(st) == 0, "ALL_OFF stops all voices");
            CHECK(peak_range(b2, FS / 50, FS / 4) < 1e-3,
                  "ALL_OFF silences output after limiter flush (peak %.2g)",
                  peak_range(b2, FS / 50, FS / 4));
            free(b1); free(b2);
            free_state(st);
        }
    }

    /* ================= 9. volume / master ================= */
    {
        AdParams p = base_params();
        p.playing = 0; p.ceiling = 0.0f;
        for (int i = 0; i < AD_LANES; ++i) p.lane_vol[i] = 1.0f;
        snprintf(p.sample_path[0], sizeof(p.sample_path[0]), "%s", short_wav);
        p.reload_epoch[0] = 1;
        AdEvent pad0 = { AD_EV_PAD, 0, 0 };

        AdState *st = make_state(FS, &p);
        ad_dsp_event(st, &pad0);
        float *b = render_silence(st, FS / 20, 512);
        const double full = peak_range(b, 0, FS / 20);
        free(b); free_state(st);

        AdParams q = p; q.lane_vol[0] = 0.5f;
        st = make_state(FS, &q);
        ad_dsp_event(st, &pad0);
        b = render_silence(st, FS / 20, 512);
        const double half_lane = peak_range(b, 0, FS / 20);
        free(b); free_state(st);
        CHECK(full > 0.1 && fabs(20.0 * log10(half_lane / full) + 6.0206) < 0.5,
              "lane_vol 1->0.5 is -6 dB (%.3f -> %.3f)", full, half_lane);

        q = p; q.master = 0.5f;
        st = make_state(FS, &q);
        ad_dsp_event(st, &pad0);
        b = render_silence(st, FS / 20, 512);
        const double half_master = peak_range(b, 0, FS / 20);
        free(b); free_state(st);
        CHECK(fabs(20.0 * log10(half_master / full) + 6.0206) < 0.5,
              "master 1->0.5 is -6 dB (%.3f)", half_master);

        /* lane volume is captured at trigger time */
        st = make_state(FS, &p);
        ad_dsp_event(st, &pad0);
        b = render_silence(st, FS / 200, 512);   /* ~5 ms into the sample */
        q = p; q.lane_vol[0] = 0.0f;
        ad_dsp_set_params(st, &q);               /* mute lane0 mid-voice */
        float *b2 = render_silence(st, FS / 20, 512);
        CHECK(peak_range(b2, 0, FS / 50) > 0.1,
              "lane volume applied at trigger: sounding voice unaffected by later mute (peak %.3f)",
              peak_range(b2, 0, FS / 50));
        ad_dsp_event(st, &pad0);                 /* retrigger at vol 0 */
        float *b3 = render_silence(st, FS / 20, 512);
        CHECK(peak_range(b3, 0, FS / 20) < 1e-3,
              "retrigger at lane_vol 0 is silent (peak %.2g)", peak_range(b3, 0, FS / 20));
        free(b); free(b2); free(b3);
        free_state(st);
    }

    /* ================= 10. transport ================= */
    {
        AdParams p = base_params();
        p.skip_amount = 0.0f; p.silence_amount = 0.0f; p.playing = 0;
        AdState *st = make_state(FS, &p);
        float *buf = render_silence(st, FS / 2, 512);
        CHECK(peak_range(buf, 0, FS / 2) < 1e-4 && st->step_serial == 0,
              "playing 0: no steps, silence");
        free(buf);

        p.playing = 1;
        ad_dsp_set_params(st, &p);
        buf = render_silence(st, FS / 2, 512);
        CHECK(st->step_serial > 0 && peak_range(buf, 0, FS / 2) > 0.05,
              "playing 1: steps run, sound present (serial %u)", st->step_serial);
        free(buf);

        /* ring-out after stop: crash fired at step3 (360 ms), stop, keep hearing it */
        buf = render_silence(st, (long)(0.37 * FS), 512);
        free(buf);
        const int step_before_stop = st->step;
        p.playing = 0;
        ad_dsp_set_params(st, &p);
        buf = render_silence(st, FS / 10, 512);
        CHECK(peak_range(buf, FS / 50, FS / 10) > 0.005,
              "voices ring out after stop (peak %.3f)", peak_range(buf, FS / 50, FS / 10));
        free(buf);
        buf = render_silence(st, FS * 2, 512);
        CHECK(peak_range(buf, FS * 19 / 10, FS * 2) < 1e-3,
              "output decays to silence after stop (peak %.2g)",
              peak_range(buf, FS * 19 / 10, FS * 2));
        free(buf);

        /* restart continues from the persisted step */
        p.playing = 1;
        ad_dsp_set_params(st, &p);
        Tick tk[4];
        const int n = record_ticks(st, 6000, tk, 4);
        CHECK(n >= 1 && (int)tk[0].step == step_before_stop % 16,
              "stop/start continues from current step (want %d, got %d)",
              step_before_stop % 16, n ? (int)tk[0].step : -1);
        free_state(st);
    }

    /* ================= 11. limiter / ceiling ================= */
    {
        AdParams p = base_params();
        p.skip_amount = 0.0f; p.silence_amount = 0.0f; p.playing = 1;
        p.master = 1.0f; p.ceiling = -6.0f;
        for (int i = 0; i < AD_LANES; ++i) { p.lane_vol[i] = 1.0f; memset(p.grid[i], "kshctro"[i], 16); }
        AdState *st = make_state(FS, &p);
        float *buf = (float *)calloc((size_t)FS * 2, sizeof(float));
        float worst_gr = 0.0f;
        long done = 0;
        while (done < FS / 2) {
            ad_dsp_process(st, buf + (size_t)done * 2, 512);
            if (st->lim_gr_db < worst_gr) worst_gr = st->lim_gr_db;
            done += 512;
        }
        const double ceil_lin = pow(10.0, -6.0 / 20.0);
        const double pk = peak_range(buf, 0, FS / 2);
        CHECK(pk <= ceil_lin + 1e-3, "ceiling -6: peak %.4f <= ceiling %.4f (+eps)", pk, ceil_lin);
        CHECK(worst_gr < 0.0f, "limiter engaged at ceiling -6 (worst GR %.2f dB)", (double)worst_gr);
        free(buf);
        free_state(st);

        p = base_params();
        p.skip_amount = 0.0f; p.silence_amount = 0.0f; p.playing = 1; /* ceiling -1 default */
        st = make_state(FS, &p);
        buf = render_silence(st, FS * 2, 512);
        const double ceil1 = pow(10.0, -1.0 / 20.0);
        const double pk1 = peak_range(buf, 0, FS * 2);
        CHECK(pk1 <= ceil1 + 1e-3, "default pattern at ceiling -1: peak %.4f <= %.4f (+eps)", pk1, ceil1);
        free(buf);
        free_state(st);
    }

    /* ================= 12. passthrough latency ================= */
    {
        AdParams p = base_params();
        p.playing = 0; p.master = 1.0f; p.ceiling = 0.0f;
        AdState *st = make_state(FS, &p);
        const long N = FS;
        float *buf = (float *)malloc(sizeof(float) * 2 * (size_t)N);
        unsigned rng = 0x1234567u;
        for (long i = 0; i < N; ++i) {
            rng = rng * 1664525u + 1013904223u;
            const double nz = ((rng >> 8) * (1.0 / 16777216.0)) * 2.0 - 1.0;
            const double t = (double)i / (double)FS;
            buf[2 * i] = (float)(0.18 * sin(2.0 * M_PI * 220.0 * t) + 0.05 * nz);
            buf[2 * i + 1] = (float)(0.18 * sin(2.0 * M_PI * 330.0 * t + 0.4) - 0.05 * nz);
        }
        float *in = (float *)malloc(sizeof(float) * 2 * (size_t)N);
        memcpy(in, buf, sizeof(float) * 2 * (size_t)N);
        long done = 0;
        while (done < N) {
            long n = N - done;
            if (n > 512) n = 512;
            ad_dsp_process(st, buf + (size_t)done * 2, (int)n);
            done += n;
        }
        const long la = (long)lround(0.005 * FS); /* 240 at 48 kHz */
        int exact = 1;
        double maxd = 0.0;
        for (long i = la; i < N; ++i) {
            for (int ch = 0; ch < 2; ++ch) {
                const double d = fabs((double)buf[2 * i + ch] - (double)in[2 * (i - la) + ch]);
                if (d > maxd) maxd = d;
                if (buf[2 * i + ch] != in[2 * (i - la) + ch]) exact = 0;
            }
        }
        CHECK(exact, "passthrough sample-aligned at %ld-frame latency, unity gain (max diff %.3g)", la, maxd);
        int head_zero = 1;
        for (long i = 0; i < la; ++i)
            if (buf[2 * i] != 0.0f || buf[2 * i + 1] != 0.0f) head_zero = 0;
        CHECK(head_zero, "first %ld passthrough frames are the (empty) delay line", la);
        free(buf); free(in);
        free_state(st);
    }

    /* ================= 13. determinism + stability ================= */
    {
        AdParams p = base_params();
        p.playing = 1; p.skip_amount = 0.5f; p.silence_amount = 0.1f; p.seed = 7;
        AdState *a = make_state(FS, &p);
        AdState *b = make_state(FS, &p);
        float *ba = render_silence(a, FS * 2, 512);
        float *bb = render_silence(b, FS * 2, 37);   /* different block size */
        CHECK(ba && bb && memcmp(ba, bb, sizeof(float) * 2 * FS * 2) == 0,
              "same params/seed render twice bit-identical (and block-size invariant 512 vs 37)");
        free(ba); free(bb);
        free_state(a); free_state(b);

        /* extremes: bpm 1000, swing .5, all lanes, master 1, ceiling 0, pad spam */
        p = base_params();
        p.playing = 1; p.bpm = 1000.0; p.swing = 0.5; p.master = 1.0f; p.ceiling = 0.0f;
        p.skip_amount = 0.6f; p.silence_amount = 0.005f; p.seed = 3;
        for (int i = 0; i < AD_LANES; ++i) { p.lane_vol[i] = 1.0f; memset(p.grid[i], "kshctro"[i], 16); }
        AdState *st = make_state(FS, &p);
        float chunk[512 * 2];
        double pk = 0.0;
        int fin = 1;
        const long total = (long)FS * 10;
        long done = 0;
        while (done < total) {
            AdEvent e;
            if ((done / 512) % 3 == 0) { e.type = AD_EV_PAD; e.a = (uint32_t)((done / 512) % 8); e.b = 0; ad_dsp_event(st, &e); }
            if ((done / 512) % 17 == 0) { e.type = AD_EV_KICK; e.a = 127; e.b = 0; ad_dsp_event(st, &e); }
            if ((done / 512) % 23 == 0) { e.type = AD_EV_SAW; e.a = 0; e.b = 0; ad_dsp_event(st, &e); }
            memset(chunk, 0, sizeof(chunk));
            ad_dsp_process(st, chunk, 512);
            for (int i = 0; i < 512 * 2; ++i) {
                if (!isfinite(chunk[i])) fin = 0;
                if (fabs((double)chunk[i]) > pk) pk = fabs((double)chunk[i]);
            }
            done += 512;
        }
        CHECK(fin, "extremes 10 s: finite throughout");
        CHECK(pk <= 1.0 + 1e-3, "extremes 10 s: peak %.4f <= ceiling 0 dBFS + eps", pk);
        free_state(st);

        /* sample-rate smoke at the other supported rates */
        static const int rates[3] = { 44100, 96000, 192000 };
        for (int r = 0; r < 3; ++r) {
            AdParams q = base_params();
            q.skip_amount = 0.0f; q.silence_amount = 0.0f; q.playing = 1;
            AdState *s2 = make_state(rates[r], &q);
            float *buf = s2 ? render_silence(s2, rates[r] / 3, 512) : NULL;
            CHECK(s2 && buf && all_finite(buf, rates[r] / 3) && peak_range(buf, 0, rates[r] / 3) > 0.05,
                  "fs %d smoke render finite and sounding", rates[r]);
            free(buf);
            free_state(s2);
        }
    }

    /* ================= 14. master clock follower ================= */
    {
        GlueClock clk;
        memset(&clk, 0, sizeof(clk));
        clk.active = 1;
        clk.bpm = 120.0;
        clk.swing = 0.0;
        clk.playing = 1;
        clk.epoch = 1;
        clk.anchor_beat = 0.0;
        clk.anchor_mono_ns = 0;

        /* clock stopped overrides a locally-playing instrument: silent */
        {
            AdParams p = base_params();
            p.playing = 1; p.bpm = 500.0; p.skip_amount = 0.0f; p.silence_amount = 0.0f;
            AdState *st = make_state(FS, &p);
            GlueClock stopped = clk;
            stopped.playing = 0;
            ad_dsp_set_clock(st, &stopped, 0);
            float *buf = render_silence(st, FS / 2, 512);
            CHECK(st->clock_linked == 1, "clock link flag set");
            CHECK(st->step_serial == 0 && peak_range(buf, 0, FS / 2) < 1e-4,
                  "linked clock stopped overrides local playing (serial %u)", st->step_serial);
            free(buf);
            free_state(st);
        }

        /* playing clock at 120 BPM: 16th step = 6000 samples @48k, step 0 at t=0 */
        {
            AdParams p = base_params();
            p.playing = 0; p.bpm = 500.0; p.skip_amount = 0.0f; p.silence_amount = 0.0f;
            AdState *st = make_state(FS, &p);
            ad_dsp_set_clock(st, &clk, 0);
            Tick tk[8];
            int n = record_ticks(st, FS / 2, tk, 8);
            CHECK(n == 4, "clock 120 BPM gives 4 ticks in 0.5 s (got %d)", n);
            CHECK(n >= 4 && tk[0].frame == 0 && tk[0].step == 0 &&
                  tk[1].frame == 6000 && tk[1].step == 1 &&
                  tk[2].frame == 12000 && tk[2].step == 2 &&
                  tk[3].frame == 18000 && tk[3].step == 3,
                  "ticks land on the 6000-sample 16th grid (frames %ld %ld %ld %ld)",
                  (long)tk[0].frame, (long)tk[1].frame, (long)tk[2].frame, (long)tk[3].frame);
            CHECK(st->step == 4, "next step index tracks the grid (%d)", st->step);
            free_state(st);
        }

        /* mid-bar join: anchor beat 0.8 -> step 3.2 -> next boundary step 4 in 4800 frames */
        {
            AdParams p = base_params();
            p.playing = 1; p.bpm = 300.0; /* ignored locally */
            AdState *st = make_state(FS, &p);
            GlueClock mid = clk;
            mid.anchor_beat = 0.8;
            mid.epoch = 2;
            ad_dsp_set_clock(st, &mid, 0);
            Tick tk[4];
            int n = record_ticks(st, 12000, tk, 4);
            CHECK(n == 2 && tk[0].frame == 4800 && tk[0].step == 4 &&
                  tk[1].frame == 10800 && tk[1].step == 5,
                  "mid-bar join at beat 0.8 lands on step 4 at 4800 (got n=%d f0=%ld s0=%u f1=%ld)",
                  n, (long)tk[0].frame, tk[0].step, (long)(n > 1 ? tk[1].frame : -1));
            /* step index must be 4 and local bpm/swing ignored */
            CHECK(st->step == 6, "local 300 steps/min ignored under clock (%d)", st->step);
            free_state(st);
        }

        /* epoch change re-anchors without drift; identical epoch keeps local count */
        {
            AdParams p = base_params();
            p.skip_amount = 0.0f; p.silence_amount = 0.0f;
            AdState *st = make_state(FS, &p);
            ad_dsp_set_clock(st, &clk, 0);
            float buf[512 * 2];
            for (int b = 0; b < 10; ++b) { memset(buf, 0, sizeof(buf)); ad_dsp_process(st, buf, 512); }
            GlueClock stop = clk;
            stop.playing = 0; stop.epoch = 2; stop.anchor_beat = 2.5; /* beat 2.5 frozen */
            ad_dsp_set_clock(st, &stop, 1000000000LL);
            unsigned serial = st->step_serial;
            for (int b = 0; b < 10; ++b) { memset(buf, 0, sizeof(buf)); ad_dsp_process(st, buf, 512); }
            CHECK(st->step_serial == serial, "stopped clock emits no new ticks (serial %u)", serial);
            GlueClock resume = stop;
            resume.playing = 1; resume.epoch = 3; resume.anchor_mono_ns = 2000000000LL;
            ad_dsp_set_clock(st, &resume, 2000000000LL);
            /* beat 2.5 -> 16th pos 10.0 exact boundary -> step 10 immediate */
            memset(buf, 0, sizeof(buf));
            ad_dsp_process(st, buf, 1);
            CHECK(st->step_serial == serial + 1 && st->current_step == 10u,
                  "resume at beat 2.5 triggers global step 10 immediately (%u, serial %u)",
                  st->current_step, st->step_serial);
            free_state(st);
        }

        /* clock removed: revert to local transport/tempo */
        {
            AdParams p = base_params();
            p.playing = 1; p.bpm = 500.0; p.skip_amount = 0.0f; p.silence_amount = 0.0f;
            AdState *st = make_state(FS, &p);
            GlueClock stopped = clk;
            stopped.playing = 0;
            ad_dsp_set_clock(st, &stopped, 0);
            for (int b = 0; b < 4; ++b) { float buf[512 * 2] = {0}; ad_dsp_process(st, buf, 512); }
            CHECK(st->step_serial == 0, "linked stopped clock holds local playing back");
            ad_dsp_set_clock(st, NULL, 0);
            CHECK(st->clock_linked == 0, "clock unlink clears linked flag");
            Tick tk[4];
            int n = record_ticks(st, 12000, tk, 4);
            /* local 500 steps/min @48k = 5760 samples per 16th step */
            CHECK(n >= 2 && tk[0].frame == 0 && tk[1].frame == 5760,
                  "standalone local transport resumes after unlink (n=%d f0=%ld f1=%ld)",
                  n, (long)tk[0].frame, (long)(n > 1 ? tk[1].frame : -1));
            free_state(st);
        }

        /* clock swing overrides local swing (applied to the 16th interval) */
        {
            AdParams p = base_params();
            p.playing = 0; p.bpm = 500.0; p.swing = 0.0;
            p.skip_amount = 0.0f; p.silence_amount = 0.0f;
            AdState *st = make_state(FS, &p);
            GlueClock sw = clk;
            sw.swing = 0.2;
            ad_dsp_set_clock(st, &sw, 0);
            Tick tk[4];
            int n = record_ticks(st, 20000, tk, 4);
            /* intervals alternate: even step 6000*1.2=7200, odd 6000*0.8=4800 */
            CHECK(n >= 4 && tk[1].frame == 7200 && tk[2].frame == 12000 && tk[3].frame == 19200,
                  "clock swing 0.2 alternates 7200/4800-sample intervals (f1=%ld f2=%ld f3=%ld)",
                  (long)(n > 1 ? tk[1].frame : -1), (long)(n > 2 ? tk[2].frame : -1),
                  (long)(n > 3 ? tk[3].frame : -1));
            free_state(st);
        }

        /* Fractional 16th: 124 BPM at 48 kHz is 5806.4516 frames, which is
         * where a per-step rounding walks the pattern off the master grid
         * (~5.7 ms a minute, half a step after ten).  Every case above uses
         * 120 BPM, where the 16th is exactly 6000 frames and rounding is
         * invisible. */
        {
            AdParams p = base_params();
            p.playing = 0; p.bpm = 500.0; p.swing = 0.0;
            p.skip_amount = 0.0f; p.silence_amount = 0.0f;
            AdState *st = make_state(FS, &p);
            GlueClock frac = clk;
            frac.bpm = 124.0; frac.swing = 0.0; frac.epoch = 7;
            ad_dsp_set_clock(st, &frac, 0);
            const double ideal = (double)FS * 60.0 / (124.0 * 4.0); /* 5806.4516 */
            Tick tk[40];
            int n = record_ticks(st, 4 * FS, tk, 40);
            CHECK(n >= 30, "124 BPM clock gives 30+ ticks in 4 s (got %d)", n);
            if (n >= 30) {
                double mean = 0.0;
                for (int k = 1; k < n; ++k) mean += (double)(tk[k].frame - tk[k - 1].frame);
                mean /= (double)(n - 1);
                CHECK(fabs(mean - ideal) < 0.05,
                      "fractional 16th averages the clock's (%.3f vs %.3f frames)", mean, ideal);
                const double want = (double)(n - 1) * ideal;
                CHECK(fabs((double)tk[n - 1].frame - want) < 2.0,
                      "tick %d still on the 124 BPM grid (%ld vs %.0f frames)",
                      n - 1, (long)tk[n - 1].frame, want);
            }
            free_state(st);
        }

        /* Swing at a fractional tempo: the gaps alternate base*(1±sw) and a
         * pair must still measure two straight 16ths, or a swung pattern
         * drifts against everything else on the clock. */
        {
            AdParams p = base_params();
            p.playing = 0; p.bpm = 500.0; p.swing = 0.0;
            p.skip_amount = 0.0f; p.silence_amount = 0.0f;
            AdState *st = make_state(FS, &p);
            GlueClock sw = clk;
            sw.bpm = 124.0; sw.swing = 0.25; sw.epoch = 8;
            ad_dsp_set_clock(st, &sw, 0);
            const double base = (double)FS * 60.0 / (124.0 * 4.0); /* 5806.4516 */
            Tick tk[40];
            int n = record_ticks(st, 4 * FS, tk, 40);
            CHECK(n >= 30, "swung 124 BPM clock gives 30+ ticks in 4 s (got %d)", n);
            if (n >= 30) {
                const double odd_gap = (double)(tk[2].frame - tk[1].frame);
                const double even_gap = (double)(tk[3].frame - tk[2].frame);
                CHECK(fabs(even_gap - base * 1.25) <= 1.0 && fabs(odd_gap - base * 0.75) <= 1.0,
                      "swung gaps alternate base*(1+sw)/base*(1-sw) (%.0f/%.0f vs %.1f/%.1f)",
                      even_gap, odd_gap, base * 1.25, base * 0.75);
                double pair_mean = 0.0;
                int pairs = 0;
                for (int k = 0; k + 2 < n; ++k) {
                    pair_mean += (double)(tk[k + 2].frame - tk[k].frame);
                    ++pairs;
                }
                pair_mean /= (double)pairs;
                CHECK(fabs(pair_mean - 2.0 * base) < 0.05,
                      "a swung pair measures two straight 16ths (%.3f vs %.3f frames)",
                      pair_mean, 2.0 * base);
            }
            free_state(st);
        }
    }

    {
        char cmd[600];
        snprintf(cmd, sizeof(cmd), "rm -rf '%s'", g_tmpdir);
        if (system(cmd) != 0) { /* best effort */ }
    }

    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
