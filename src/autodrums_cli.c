/* autodrums_cli.c - command line front end.
 *
 *   autodrums --emit-conf [--plugin PATH] [--target NAME] [--input NAME|system]
 *   autodrums --defaults
 *   autodrums --print-config [--config FILE] [--set KEY=VALUE ...]
 *   autodrums --live [--set KEY=VALUE ...]
 *   autodrums --push-pad N | --push-kick [VEL] | --push-saw [HZ] | --push-all-off
 *   autodrums --render --secs S [--rate HZ] [--seed N] [--config FILE]
 *                  [--set KEY=VALUE ...] [--lane N --path FILE]... (--wav FILE | --raw)
 *   autodrums --version | --help
 *
 * The KEY=VALUE format printed by --defaults/--print-config/--live is the
 * same one --config reads back: one `KEY = VALUE` line each, '#' comments
 * allowed.  Grid values keep their spaces (a grid line is `grid0 = ` plus
 * exactly the 16 pattern characters, leading/trailing spaces included).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "autodrums_dsp.h"
#include "autodrums_shared.h"

#define AD_RENDER_FS 48000
#define AD_MAX_SETS 128
#define AD_VERSION "2.0.0"

static int g_playing_set;

static void usage(FILE *out)
{
    fprintf(out,
        "Usage: autodrums [options]\n"
        "  --emit-conf [--plugin PATH] [--target NAME] [--input NAME|system]\n"
        "                                PipeWire filter-chain block (input taps a source)\n"
        "  --defaults                    print the factory parameters\n"
        "  --print-config [--config FILE] [--set KEY=VALUE ...]\n"
        "                                print the effective parameters (canonical KEY = VALUE)\n"
        "  --live [--set KEY=VALUE ...]  read/write the shared live params\n"
        "  --push-pad N | --push-kick [VEL] | --push-saw [HZ] | --push-all-off\n"
        "                                queue a pad/kick/saw/all-off event\n"
        "  --render --secs S [--rate HZ] [--seed N] [--config FILE]\n"
        "             [--set KEY=VALUE ...] [--lane N --path FILE]...\n"
        "             (--wav FILE | --raw) render the pattern to a file/stdout\n"
        "  --version\n");
}

/* ---- strict scalar parsing (argv boundary; config clamp stays tolerant) ---- */

static int parse_double_strict(const char *s, double *out)
{
    if (!s || !*s) return -1;
    char *end = NULL;
    const double v = strtod(s, &end);
    if (end == s || !end) return -1;
    while (end && (*end == ' ' || *end == '\t')) end++;
    if (!end || *end) return -1;
    if (!isfinite(v)) return -1;
    *out = v;
    return 0;
}

static int parse_long_strict(const char *s, long *out)
{
    if (!s || !*s) return -1;
    char *end = NULL;
    const long v = strtol(s, &end, 10);
    if (end == s || !end) return -1;
    while (end && (*end == ' ' || *end == '\t')) end++;
    if (!end || *end) return -1;
    *out = v;
    return 0;
}

static int parse_ull_strict(const char *s, unsigned long long *out)
{
    if (!s || !*s) return -1;
    const char *p = s;
    while (*p == ' ' || *p == '\t') p++;
    if (*p < '0' || *p > '9') return -1;
    char *end = NULL;
    const unsigned long long v = strtoull(s, &end, 10);
    if (end == s || !end) return -1;
    while (end && (*end == ' ' || *end == '\t')) end++;
    if (!end || *end) return -1;
    *out = v;
    return 0;
}

/* Trimmed copy of a non-grid value (leading/trailing blanks dropped). */
static void trim_value(const char *s, char *buf, size_t n)
{
    while (*s == ' ' || *s == '\t') s++;
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t')) len--;
    if (len >= n) len = n - 1;
    memcpy(buf, s, len);
    buf[len] = '\0';
}

static int apply_kv(AdParams *p, const char *key, const char *value)
{
    char tv[1200];
    trim_value(value, tv, sizeof(tv));

    if (!strcmp(key, "bpm") || !strcmp(key, "swing") ||
        !strcmp(key, "skip_amount") || !strcmp(key, "silence_amount") ||
        !strcmp(key, "samples_amount") || !strcmp(key, "master") ||
        !strcmp(key, "ceiling")) {
        double v;
        if (parse_double_strict(tv, &v) != 0) {
            fprintf(stderr, "autodrums: bad value for '%s': '%s'\n", key, value);
            return -1;
        }
        if (!strcmp(key, "bpm")) p->bpm = v;
        else if (!strcmp(key, "swing")) p->swing = v;
        else if (!strcmp(key, "skip_amount")) p->skip_amount = (float)v;
        else if (!strcmp(key, "silence_amount")) p->silence_amount = (float)v;
        else if (!strcmp(key, "samples_amount")) p->samples_amount = (float)v;
        else if (!strcmp(key, "master")) p->master = (float)v;
        else p->ceiling = (float)v;
        return 0;
    }
    if (!strcmp(key, "playing")) {
        long v;
        if (parse_long_strict(tv, &v) != 0 || (v != 0 && v != 1)) {
            fprintf(stderr, "autodrums: bad value for 'playing': '%s' (expected 0 or 1)\n", value);
            return -1;
        }
        p->playing = (int)v;
        g_playing_set = 1;
        return 0;
    }
    if (!strcmp(key, "seed")) {
        unsigned long long v;
        if (parse_ull_strict(tv, &v) != 0 || v > 0xFFFFFFFFull) {
            fprintf(stderr, "autodrums: bad value for 'seed': '%s'\n", value);
            return -1;
        }
        p->seed = (uint32_t)v;
        return 0;
    }
    if (!strncmp(key, "grid", 4) && key[4] >= '0' && key[4] <= '6' && key[5] == '\0') {
        const int lane = key[4] - '0';
        /* Grid values keep their spaces verbatim (the caller already
         * consumed the one separator space of the "key = value" shape). */
        memset(p->grid[lane], ' ', AD_STEPS);
        size_t len = strlen(value);
        if (len > (size_t)AD_STEPS) len = AD_STEPS;
        memcpy(p->grid[lane], value, len);
        return 0;
    }
    if (!strncmp(key, "lane", 4) && key[4] >= '0' && key[4] <= '6' && key[5] == '.') {
        const int lane = key[4] - '0';
        const char *field = key + 6;
        if (!strcmp(field, "volume")) {
            double v;
            if (parse_double_strict(tv, &v) != 0) {
                fprintf(stderr, "autodrums: bad value for '%s': '%s'\n", key, value);
                return -1;
            }
            p->lane_vol[lane] = (float)v;
            return 0;
        }
        if (!strcmp(field, "path")) {
            /* Path values are trimmed (a config line's trailing blanks are
             * not part of the file name). */
            snprintf(p->sample_path[lane], sizeof(p->sample_path[lane]), "%.*s", (int)sizeof(p->sample_path[lane]) - 1, tv);
            return 0;
        }
    }
    fprintf(stderr, "autodrums: no such parameter '%s'\n", key);
    return -1;
}

/* Apply one --set KEY=VALUE (value verbatim after the first '='). */
static int parse_key(AdParams *p, const char *kv)
{
    const char *eq = strchr(kv, '=');
    if (!eq) { fprintf(stderr, "autodrums: --set needs KEY=VALUE\n"); return -1; }
    char key[256];
    size_t kl = (size_t)(eq - kv);
    while (kl > 0 && (kv[kl - 1] == ' ' || kv[kl - 1] == '\t')) kl--;
    size_t k0 = 0;
    while (k0 < kl && (kv[k0] == ' ' || kv[k0] == '\t')) k0++;
    if (kl - k0 >= sizeof(key) || kl <= k0) {
        fprintf(stderr, "autodrums: --set needs KEY=VALUE\n");
        return -1;
    }
    memcpy(key, kv + k0, kl - k0);
    key[kl - k0] = '\0';
    return apply_kv(p, key, eq + 1);
}

static int apply_sets(AdParams *p, const char *const *sets, int n)
{
    for (int i = 0; i < n; ++i)
        if (parse_key(p, sets[i]) != 0) return -1;
    return 0;
}

/* Load a KEY = VALUE config file.  Returns 0 ok, 1 cannot open, 2 bad line. */
static int load_config(const char *path, AdParams *p)
{
    FILE *f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "autodrums: cannot open config '%s'\n", path);
        return 1;
    }
    char line[2048];
    int rc = 0;
    while (fgets(line, sizeof(line), f)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = '\0';
        const char *s = line;
        while (*s == ' ' || *s == '\t') s++;
        if (!*s || *s == '#') continue;
        char *eq = strchr(s, '=');
        if (!eq) {
            fprintf(stderr, "autodrums: bad config line in '%s': '%s'\n", path, line);
            rc = 2;
            break;
        }
        char keybuf[256];
        size_t kl = (size_t)(eq - s);
        while (kl > 0 && (s[kl - 1] == ' ' || s[kl - 1] == '\t')) kl--;
        if (kl == 0 || kl >= sizeof(keybuf)) {
            fprintf(stderr, "autodrums: bad config line in '%s': '%s'\n", path, line);
            rc = 2;
            break;
        }
        memcpy(keybuf, s, kl);
        keybuf[kl] = '\0';
        const char *value = eq + 1;
        if (*value == ' ') value++; /* the one separator space of "key = value" */
        if (apply_kv(p, keybuf, value) != 0) { rc = 2; break; }
    }
    fclose(f);
    return rc;
}

static void print_params(FILE *out, const AdParams *p)
{
    fprintf(out, "bpm = %g\n", p->bpm);
    fprintf(out, "swing = %g\n", p->swing);
    fprintf(out, "skip_amount = %g\n", (double)p->skip_amount);
    fprintf(out, "silence_amount = %g\n", (double)p->silence_amount);
    fprintf(out, "samples_amount = %g\n", (double)p->samples_amount);
    fprintf(out, "master = %g\n", (double)p->master);
    fprintf(out, "ceiling = %g\n", (double)p->ceiling);
    fprintf(out, "playing = %d\n", p->playing);
    fprintf(out, "seed = %u\n", (unsigned)p->seed);
    for (int i = 0; i < AD_LANES; ++i) {
        fprintf(out, "grid%d = ", i);
        fwrite(p->grid[i], 1, AD_STEPS, out);
        fputc('\n', out);
    }
    for (int i = 0; i < AD_LANES; ++i)
        fprintf(out, "lane%d.volume = %g\n", i, (double)p->lane_vol[i]);
    for (int i = 0; i < AD_LANES; ++i)
        fprintf(out, "lane%d.path = %s\n", i, p->sample_path[i]);
}

/* Requested node latency in frames: $AUTODRUMS_LATENCY, default 256 (~5.3 ms
 * at 48 kHz instead of PipeWire's 1024-frame default quantum); 0 disables
 * the request (no node.latency emitted). */
static int latency_frames(const char *envname)
{
    const char *e = getenv(envname);
    if (e && *e) {
        char *end = NULL;
        long v = strtol(e, &end, 10);
        if (end && !*end) {
            if (v == 0) return 0;
            if (v >= 32 && v <= 8192) return (int)v;
        }
    }
    return 256;
}

/* Reads exactly n bytes of s (a suffix such as ".monitor" may be dropped
 * without unescaping what is left). */
static void fprint_conf_string_n(FILE *out, const char *s, size_t n)
{
    fputc('"', out);
    for (const unsigned char *p = (const unsigned char *)(s ? s : ""); n-- > 0 && *p; ++p) {
        if (*p == '"' || *p == '\\') { fputc('\\', out); fputc(*p, out); }
        else if (*p < 0x20 || *p == 0x7f) fputc(' ', out);
        else fputc(*p, out);
    }
    fputc('"', out);
}

static void fprint_conf_string(FILE *out, const char *s)
{
    fprint_conf_string_n(out, s, s ? strlen(s) : 0);
}

/* A Pulse sink-monitor source name ("<sink>.monitor"). */
static int ends_with_monitor(const char *s)
{
    const size_t n = s ? strlen(s) : 0;
    return n > 8 && strcmp(s + n - 8, ".monitor") == 0;
}

static void emit_conf(FILE *out, const char *plugin, const char *target, const char *input)
{
    const char *pl = plugin && *plugin ? plugin : "";
    const int lat = latency_frames("AUTODRUMS_LATENCY");
    const int source_mode = input && *input && strcmp(input, "system") != 0;
    /* A sink monitor is a Pulse-layer name: the native graph has no
     * "<sink>.monitor" node (pipewire-pulse synthesizes the source).
     * WirePlumber links a capture node to a sink's monitor ports only when
     * the stream asks for the sink (stream.capture.sink) with the sink
     * itself as target, so the suffix comes off and the flag goes on — the
     * same config then works with or without the Pulse layer. */
    const int monitor_tap = source_mode && ends_with_monitor(input);
    fprintf(out, "# autodrums - PipeWire filter chain (drum machine, standalone sink)\n");
    if (lat > 0) fprintf(out, "# node latency request: %d/48000 frames (~%.1f ms; $AUTODRUMS_LATENCY)\n", lat, lat * 1000.0 / 48000);
    if (source_mode) { fprintf(out, "# input: source "); fprint_conf_string(out, input); fprintf(out, " (capture target; no virtual sink)\n"); }
    fprintf(out, "# generated by autodrums --emit-conf\n\n");
    fprintf(out, "context.modules = [\n");
    fprintf(out, "    {   name = libpipewire-module-filter-chain\n");
    fprintf(out, "        flags = [ nofail ]\n");
    fprintf(out, "        args = {\n");
    fprintf(out, "            node.description = \"autodrums drum machine\"\n");
    fprintf(out, "            media.name       = \"autodrums drum machine\"\n");
    fprintf(out, "            filter.graph = {\n");
    fprintf(out, "                nodes = [\n");
    fprintf(out, "                    {\n");
    fprintf(out, "                        type   = ladspa\n");
    fprintf(out, "                        name   = drums\n");
    fprintf(out, "                        plugin = \"%s\"\n", pl);
    fprintf(out, "                        label  = autodrums\n");
    fprintf(out, "                        control = {\n");
    fprintf(out, "                            0 = 0\n");
    fprintf(out, "                        }\n");
    fprintf(out, "                    }\n");
    fprintf(out, "                ]\n");
    fprintf(out, "                inputs  = [ \"drums:Input L\" \"drums:Input R\" ]\n");
    fprintf(out, "                outputs = [ \"drums:Output L\" \"drums:Output R\" ]\n");
    fprintf(out, "            }\n");
    /* Not passive: pad events and live edits arrive through the shared file,
     * so the chain must keep running while nothing else plays into the sink. */
    fprintf(out, "            capture.props = {\n");
    if (source_mode) {
        fprintf(out, "                node.name        = \"autodrums.capture\"\n");
        fprintf(out, "                node.description = \"autodrums drum machine\"\n");
        fprintf(out, "                audio.channels   = 2\n");
        fprintf(out, "                audio.position   = [ FL FR ]\n");
        if (lat > 0) fprintf(out, "                node.latency     = \"%d/48000\"\n", lat);
        if (monitor_tap) fprintf(out, "                stream.capture.sink = true\n");
        fprintf(out, "                target.object    = ");
        fprint_conf_string_n(out, input, strlen(input) - (monitor_tap ? 8 : 0));
        fprintf(out, "\n");
    } else {
        fprintf(out, "                node.name        = \"autodrums.sink\"\n");
        fprintf(out, "                node.description = \"autodrums drum machine\"\n");
        fprintf(out, "                media.class      = \"Audio/Sink\"\n");
        fprintf(out, "                audio.channels   = 2\n");
        fprintf(out, "                audio.position   = [ FL FR ]\n");
        if (lat > 0) fprintf(out, "                node.latency     = \"%d/48000\"\n", lat);
    }
    fprintf(out, "            }\n");
    fprintf(out, "            playback.props = {\n");
    fprintf(out, "                node.name    = \"autodrums.playback\"\n");
    if (lat > 0) fprintf(out, "                node.latency = \"%d/48000\"\n", lat);
    if (target && *target) fprintf(out, "                node.target  = \"%s\"\n", target);
    fprintf(out, "            }\n");
    fprintf(out, "        }\n");
    fprintf(out, "    }\n");
    fprintf(out, "]\n");
}

static void put16(unsigned char *p, unsigned v)
{
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
}

static void put32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16);
    p[3] = (unsigned char)(v >> 24);
}

static int write_wav16(const char *path, const float *buf, int frames, int fs)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    const unsigned channels = 2;
    const unsigned block_align = channels * 2;
    const uint32_t data_bytes = (uint32_t)frames * block_align;
    unsigned char hdr[44];
    memcpy(hdr, "RIFF", 4);
    put32(hdr + 4, 36u + data_bytes);
    memcpy(hdr + 8, "WAVE", 4);
    memcpy(hdr + 12, "fmt ", 4);
    put32(hdr + 16, 16u);                          /* fmt chunk size */
    put16(hdr + 20, 1u);                           /* WAVE_FORMAT_PCM */
    put16(hdr + 22, channels);
    put32(hdr + 24, (uint32_t)fs);
    put32(hdr + 28, (uint32_t)fs * block_align);   /* byte rate */
    put16(hdr + 32, block_align);
    put16(hdr + 34, 16u);                          /* bits per sample */
    memcpy(hdr + 36, "data", 4);
    put32(hdr + 40, data_bytes);
    if (fwrite(hdr, 1, sizeof(hdr), f) != sizeof(hdr)) { fclose(f); return -1; }
    for (int i = 0; i < frames; ++i) {
        float l = buf[2 * i], r = buf[2 * i + 1];
        if (!isfinite(l)) l = 0.0f;
        if (!isfinite(r)) r = 0.0f;
        if (l > 1.0f) l = 1.0f; else if (l < -1.0f) l = -1.0f;
        if (r > 1.0f) r = 1.0f; else if (r < -1.0f) r = -1.0f;
        int16_t li = (int16_t)lround((double)l * 32767.0);
        int16_t ri = (int16_t)lround((double)r * 32767.0);
        unsigned char b[4];
        b[0] = (unsigned char)li; b[1] = (unsigned char)(li >> 8);
        b[2] = (unsigned char)ri; b[3] = (unsigned char)(ri >> 8);
        if (fwrite(b, 1, 4, f) != 4) { fclose(f); return -1; }
    }
    fclose(f);
    return 0;
}

int main(int argc, char **argv)
{
    const char *emit_plugin = NULL, *emit_target = NULL, *emit_input = NULL;
    const char *config_path = NULL, *wav_path = NULL;
    int do_conf = 0, do_defaults = 0, do_live = 0, do_version = 0, do_print = 0;
    int do_render = 0, do_raw = 0;
    int do_push_pad = 0, do_push_kick = 0, do_push_saw = 0, do_push_all_off = 0;
    long push_pad = 0, push_kick_vel = 0;
    double push_saw_hz = 0.0;
    int rate = AD_RENDER_FS;
    double secs = 1.0;
    int have_seed = 0;
    unsigned long long seed_opt = 0;
    const char *sets[AD_MAX_SETS];
    int n_sets = 0;
    int lane_opts[32];
    const char *lane_paths[32];
    int n_lane_opts = 0;
    int pending_lane = -1;

    for (int i = 1; i < argc; ++i) {
        const char *a = argv[i];
        const char *v = (i + 1 < argc) ? argv[i + 1] : NULL;
        const int have_v = v && v[0] != '-';
        if (!strcmp(a, "-h") || !strcmp(a, "--help")) { usage(stdout); return 0; }
        else if (!strcmp(a, "--version")) do_version = 1;
        else if (!strcmp(a, "--emit-conf")) do_conf = 1;
        else if (!strcmp(a, "--plugin") && v) emit_plugin = argv[++i];
        else if (!strcmp(a, "--target") && v) emit_target = argv[++i];
        else if (!strcmp(a, "--input") && v) emit_input = argv[++i];
        else if (!strcmp(a, "--defaults")) do_defaults = 1;
        else if (!strcmp(a, "--print-config")) do_print = 1;
        else if (!strcmp(a, "--config") && v) config_path = argv[++i];
        else if (!strcmp(a, "--live")) do_live = 1;
        else if (!strcmp(a, "--render")) do_render = 1;
        else if (!strcmp(a, "--raw")) do_raw = 1;
        else if (!strcmp(a, "--wav") && v) wav_path = argv[++i];
        else if (!strcmp(a, "--secs") && v) {
            if (parse_double_strict(argv[++i], &secs) != 0 || !(secs > 0.0) || secs > 3600.0) {
                fprintf(stderr, "autodrums: bad --secs '%s'\n", argv[i]); return 2;
            }
        } else if (!strcmp(a, "--rate") && v) {
            long r;
            if (parse_long_strict(argv[++i], &r) != 0 || r < 8000 || r > 768000) {
                fprintf(stderr, "autodrums: bad --rate '%s'\n", argv[i]); return 2;
            }
            rate = (int)r;
        } else if (!strcmp(a, "--seed") && v) {
            if (parse_ull_strict(argv[++i], &seed_opt) != 0 || seed_opt > 0xFFFFFFFFull) {
                fprintf(stderr, "autodrums: bad --seed '%s'\n", argv[i]); return 2;
            }
            have_seed = 1;
        } else if (!strcmp(a, "--lane") && v) {
            long ln;
            if (parse_long_strict(argv[++i], &ln) != 0 || ln < 0 || ln >= AD_LANES) {
                fprintf(stderr, "autodrums: bad --lane '%s' (expected 0..6)\n", argv[i]); return 2;
            }
            pending_lane = (int)ln;
        } else if (!strcmp(a, "--path") && v) {
            if (pending_lane < 0 || n_lane_opts >= 32) {
                fprintf(stderr, "autodrums: --path needs a preceding --lane N\n"); return 2;
            }
            lane_opts[n_lane_opts] = pending_lane;
            lane_paths[n_lane_opts] = argv[++i];
            n_lane_opts++;
            pending_lane = -1;
        } else if (!strcmp(a, "--push-pad")) {
            do_push_pad = 1;
            if (!v || parse_long_strict(argv[++i], &push_pad) != 0 || push_pad < 0 || push_pad > 7) {
                fprintf(stderr, "autodrums: --push-pad needs N in 0..7\n"); return 2;
            }
        } else if (!strcmp(a, "--push-kick")) {
            do_push_kick = 1;
            push_kick_vel = 0;
            if (have_v) {
                if (parse_long_strict(argv[++i], &push_kick_vel) != 0 ||
                    push_kick_vel < 0 || push_kick_vel > 127) {
                    fprintf(stderr, "autodrums: bad --push-kick velocity '%s' (expected 0..127)\n", argv[i]);
                    return 2;
                }
            }
        } else if (!strcmp(a, "--push-saw")) {
            do_push_saw = 1;
            push_saw_hz = 0.0;
            if (have_v) {
                if (parse_double_strict(argv[++i], &push_saw_hz) != 0 || push_saw_hz < 0.0) {
                    fprintf(stderr, "autodrums: bad --push-saw frequency '%s'\n", argv[i]);
                    return 2;
                }
            }
        } else if (!strcmp(a, "--push-all-off")) do_push_all_off = 1;
        else if (!strcmp(a, "--set") && v) {
            if (n_sets >= AD_MAX_SETS) {
                fprintf(stderr, "autodrums: too many --set options\n");
                return 2;
            }
            sets[n_sets++] = argv[++i];
        } else { fprintf(stderr, "autodrums: unknown argument %s\n", a); return 2; }
    }
    if (pending_lane >= 0) {
        fprintf(stderr, "autodrums: --lane %d needs a following --path FILE\n", pending_lane);
        return 2;
    }

    if (do_version) { printf("autodrums %s\n", AD_VERSION); return 0; }
    if (do_conf) { emit_conf(stdout, emit_plugin, emit_target, emit_input); return 0; }
    if (do_defaults) {
        AdParams p;
        ad_params_default(&p);
        print_params(stdout, &p);
        return 0;
    }

    /* --print-config (also the bare --config/--set form), --live --set and
     * --render all build from defaults + config + sets, in that order. */
    if (do_print || (!do_live && !do_render && !do_push_pad && !do_push_kick &&
                     !do_push_saw && !do_push_all_off && (config_path || n_sets > 0))) {
        AdParams p;
        ad_params_default(&p);
        g_playing_set = 0;
        if (config_path) {
            const int rc = load_config(config_path, &p);
            if (rc != 0) return rc == 1 ? 1 : 2;
        }
        if (have_seed) p.seed = (uint32_t)seed_opt;
        if (apply_sets(&p, sets, n_sets) != 0) return 2;
        ad_params_clamp(&p);
        print_params(stdout, &p);
        return 0;
    }

    if (do_live) {
        char path[512];
        if (ad_shared_default_path(path, sizeof(path)) != 0) {
            fprintf(stderr, "autodrums: no XDG_RUNTIME_DIR (or AUTODRUMS_SHARED) for the shared file\n");
            return 1;
        }
        AdShared *sh = ad_shared_open(path, 1);
        if (!sh) { fprintf(stderr, "autodrums: could not open %s\n", path); return 1; }
        if (n_sets > 0 || have_seed) {
            AdParams cur;
            ad_params_default(&cur);
            g_playing_set = 0;
            if (ad_shared_initialised(sh) && ad_shared_read_params(sh, &cur)) {
                /* keep every field the --set options do not touch */
            }
            if (have_seed) cur.seed = (uint32_t)seed_opt;
            if (apply_sets(&cur, sets, n_sets) != 0) {
                ad_shared_close(sh);
                return 2;
            }
            ad_shared_write_params(sh, &cur);
            printf("live: wrote parameters to %s\n", path);
        } else {
            AdParams cur;
            ad_params_default(&cur);
            if (ad_shared_initialised(sh) && ad_shared_read_params(sh, &cur))
                print_params(stdout, &cur);
            else
                print_params(stdout, &cur);
        }
        ad_shared_close(sh);
        return 0;
    }

    if (do_push_pad || do_push_kick || do_push_saw || do_push_all_off) {
        char path[512];
        if (ad_shared_default_path(path, sizeof(path)) != 0) {
            fprintf(stderr, "autodrums: no XDG_RUNTIME_DIR (or AUTODRUMS_SHARED) for the shared file\n");
            return 1;
        }
        AdShared *sh = ad_shared_open(path, 1);
        if (!sh) { fprintf(stderr, "autodrums: could not open %s\n", path); return 1; }
        AdEvent e;
        const char *what = "";
        memset(&e, 0, sizeof(e));
        if (do_push_all_off) {
            e.type = AD_EV_ALL_OFF;
            what = "all-off";
        } else if (do_push_pad) {
            e.type = AD_EV_PAD;
            e.a = (uint32_t)push_pad;
            what = "pad";
        } else if (do_push_kick) {
            e.type = AD_EV_KICK;
            e.a = (uint32_t)push_kick_vel;
            what = "kick";
        } else {
            e.type = AD_EV_SAW;
            e.a = push_saw_hz > 0.0 ? (uint32_t)lround(push_saw_hz) : 0u;
            what = "saw";
        }
        if (ad_shared_push_event(sh, &e) == 0) {
            fprintf(stderr, "autodrums: event ring full or busy (%s)\n", path);
            ad_shared_close(sh);
            return 1;
        }
        printf("queued %s to %s\n", what, path);
        ad_shared_close(sh);
        return 0;
    }

    if (do_render) {
        if (!do_raw && !wav_path) {
            fprintf(stderr, "autodrums: --render needs --wav FILE or --raw\n");
            return 2;
        }
        AdParams p;
        ad_params_default(&p);
        g_playing_set = 0;
        if (config_path) {
            const int rc = load_config(config_path, &p);
            if (rc != 0) return rc == 1 ? 1 : 2;
        }
        if (apply_sets(&p, sets, n_sets) != 0) return 2;
        if (have_seed) p.seed = (uint32_t)seed_opt;
        for (int i = 0; i < n_lane_opts; ++i) {
            const int lane = lane_opts[i];
            snprintf(p.sample_path[lane], sizeof(p.sample_path[lane]), "%s", lane_paths[i]);
            p.reload_epoch[lane]++;
        }
        if (!g_playing_set) p.playing = 1;
        ad_params_clamp(&p);

        AdState *st = (AdState *)malloc(sizeof(AdState));
        if (!st) { fprintf(stderr, "autodrums: out of memory\n"); return 1; }
        if (ad_dsp_init(st, rate, 2) != 0) {
            fprintf(stderr, "autodrums: cannot init DSP at %d Hz\n", rate);
            free(st);
            return 1;
        }
        ad_dsp_set_params(st, &p);

        const long total = (long)lround(secs * (double)rate);
        float *buf = (float *)calloc((size_t)(total > 0 ? total : 1) * 2, sizeof(float));
        if (!buf) {
            fprintf(stderr, "autodrums: out of memory\n");
            ad_dsp_free(st);
            free(st);
            return 1;
        }
        long done = 0;
        while (done < total) {
            long n = total - done;
            if (n > 512) n = 512;
            ad_dsp_process(st, buf + (size_t)done * 2, (int)n);
            done += n;
        }
        int rc = 0;
        if (do_raw) {
            if (total > 0 && fwrite(buf, sizeof(float), (size_t)total * 2, stdout) != (size_t)total * 2)
                rc = 1;
            if (fflush(stdout) != 0) rc = 1;
        } else {
            if (write_wav16(wav_path, buf, (int)total, rate) != 0) {
                fprintf(stderr, "autodrums: cannot write '%s'\n", wav_path);
                rc = 1;
            }
        }
        free(buf);
        ad_dsp_free(st);
        free(st);
        return rc;
    }

    usage(stderr);
    return 2;
}
