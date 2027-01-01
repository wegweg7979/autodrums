/* ad_wav.c - a small RIFF/WAVE reader (PCM and float, mono/stereo).
 *
 * Deliberately dependency-free: the plugin and the GUI both link this.  It
 * accepts the common cases (fmt before data, odd-length chunks, WAVE_FORMAT_EXTENSIBLE
 * with a PCM/float subformat) and rejects everything else with a readable
 * message rather than guessing. */
#include "autodrums_wav.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    FILE *f;
    int channels, rate, bits, format;
    long data_off, data_len;
} WavFile;

static uint16_t rd16(const unsigned char *p)
{
    return (uint16_t)((unsigned)p[0] | ((unsigned)p[1] << 8));
}

static uint32_t rd32(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static int parse_fmt(const unsigned char *fmt, uint32_t sz, WavFile *w,
                     char *err, size_t errsz)
{
    if (sz < 16) {
        snprintf(err, errsz, "WAV fmt chunk is too small (%u bytes)", sz);
        return -1;
    }
    uint16_t tag = rd16(fmt);
    if (tag == 0xFFFE) { /* WAVE_FORMAT_EXTENSIBLE: the real tag is the subformat GUID */
        if (sz < 40) {
            snprintf(err, errsz, "WAVE_FORMAT_EXTENSIBLE fmt chunk is too small");
            return -1;
        }
        tag = rd16(fmt + 24);
    }
    if (tag != 1 && tag != 3) {
        snprintf(err, errsz, "WAV format tag 0x%04X is not PCM or float", tag);
        return -1;
    }
    int channels = (int)rd16(fmt + 2);
    uint32_t rate = rd32(fmt + 4);
    uint16_t bits = rd16(fmt + 14);
    if (channels != 1 && channels != 2) {
        snprintf(err, errsz, "WAV has %d channels (only mono/stereo)", channels);
        return -1;
    }
    if (rate == 0) {
        snprintf(err, errsz, "WAV has a zero sample rate");
        return -1;
    }
    int ok = 0;
    if (tag == 1) ok = bits == 8 || bits == 16 || bits == 24 || bits == 32;
    else ok = bits == 32 || bits == 64;
    if (!ok) {
        snprintf(err, errsz, "WAV bits/format combination (%d-bit %s) is not supported",
                 bits, tag == 3 ? "float" : "PCM");
        return -1;
    }
    w->channels = channels;
    w->rate = (int)rate;
    w->bits = bits;
    w->format = tag;
    return 0;
}

static int wav_open(const char *path, WavFile *w, char *err, size_t errsz)
{
    memset(w, 0, sizeof(*w));
    FILE *f = fopen(path, "rb");
    if (!f) {
        snprintf(err, errsz, "cannot open '%s'", path);
        return -1;
    }
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); snprintf(err, errsz, "cannot seek '%s'", path); return -1; }
    long fsize = ftell(f);
    if (fsize < 12 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f); snprintf(err, errsz, "'%s' is not a RIFF/WAVE file", path);
        return -1;
    }
    unsigned char hdr[12];
    if (fread(hdr, 1, sizeof(hdr), f) != sizeof(hdr)
        || memcmp(hdr, "RIFF", 4) != 0 || memcmp(hdr + 8, "WAVE", 4) != 0) {
        fclose(f); snprintf(err, errsz, "'%s' is not a RIFF/WAVE file", path);
        return -1;
    }

    int have_fmt = 0, have_data = 0;
    while (!have_fmt || !have_data) {
        unsigned char id[4];
        uint32_t sz = 0;
        if (fread(id, 1, 4, f) != 4 || fread(&sz, 1, 4, f) != 4) break;
        long chunk_pos = ftell(f);
        if (memcmp(id, "fmt ", 4) == 0) {
            if (sz > 256) {
                snprintf(err, errsz, "WAV fmt chunk is implausibly large (%u bytes)", sz);
                fclose(f); return -1;
            }
            unsigned char fmt[256];
            uint32_t want = sz < sizeof(fmt) ? sz : (uint32_t)sizeof(fmt);
            if (fread(fmt, 1, want, f) != want) {
                snprintf(err, errsz, "truncated WAV fmt chunk");
                fclose(f); return -1;
            }
            if (parse_fmt(fmt, sz, w, err, errsz) != 0) { fclose(f); return -1; }
            if (fseek(f, chunk_pos + (long)sz + (long)(sz & 1u), SEEK_SET) != 0) {
                snprintf(err, errsz, "cannot skip WAV fmt chunk");
                fclose(f); return -1;
            }
            have_fmt = 1;
        } else if (memcmp(id, "data", 4) == 0) {
            w->data_off = chunk_pos;
            w->data_len = sz ? (long)sz : fsize - chunk_pos;
            if (w->data_len > fsize - chunk_pos) w->data_len = fsize - chunk_pos;
            have_data = 1;
            if (have_fmt) break; /* fmt came first; no need to scan further */
            /* data before fmt: keep looking after the data chunk */
            if (fseek(f, chunk_pos + (long)sz + (long)(sz & 1u), SEEK_SET) != 0) {
                snprintf(err, errsz, "cannot skip WAV data chunk");
                fclose(f); return -1;
            }
        } else {
            if (fseek(f, chunk_pos + (long)sz + (long)(sz & 1u), SEEK_SET) != 0) {
                snprintf(err, errsz, "cannot skip WAV chunk '%.4s'", id);
                fclose(f); return -1;
            }
        }
    }
    if (!have_fmt || !have_data) {
        fclose(f);
        snprintf(err, errsz, "'%s' has no fmt/data pair", path);
        return -1;
    }
    w->f = f;
    return 0;
}

static void wav_close(WavFile *w)
{
    if (w->f) fclose(w->f);
    w->f = NULL;
}

static int decode_block(const unsigned char *raw, size_t bytes, int channels, int bits,
                        int format, long frames, float *left, float *right)
{
    (void)bytes;
    const size_t bps = (size_t)bits / 8u;
    const size_t frame_bytes = (size_t)channels * bps;
    for (long i = 0; i < frames; ++i) {
        const unsigned char *p = raw + (size_t)i * frame_bytes;
        for (int ch = 0; ch < channels; ++ch) {
            const unsigned char *q = p + (size_t)ch * bps;
            float s = 0.0f;
            if (format == 1) {
                switch (bits) {
                case 8:
                    s = ((float)q[0] - 128.0f) / 128.0f;
                    break;
                case 16: {
                    int16_t v = (int16_t)((uint16_t)q[0] | ((uint16_t)q[1] << 8));
                    s = (float)v / 32768.0f;
                    break;
                }
                case 24: {
                    uint32_t u = (uint32_t)q[0] | ((uint32_t)q[1] << 8) | ((uint32_t)q[2] << 16);
                    int32_t v = (int32_t)u;
                    if (v & 0x800000) v |= (int32_t)0xFF000000;
                    s = (float)v / 8388608.0f;
                    break;
                }
                default: {
                    uint32_t u = (uint32_t)q[0] | ((uint32_t)q[1] << 8)
                               | ((uint32_t)q[2] << 16) | ((uint32_t)q[3] << 24);
                    int32_t v = (int32_t)u;
                    s = (float)v / 2147483648.0f;
                    break;
                }
                }
            } else {
                if (bits == 32) {
                    float v;
                    memcpy(&v, q, sizeof(v));
                    s = v;
                } else {
                    double v;
                    memcpy(&v, q, sizeof(v));
                    s = (float)v;
                }
            }
            if (!isfinite(s)) s = 0.0f;
            if (ch == 0) left[i] = s;
            else if (right) right[i] = s;
        }
    }
    return 0;
}

int ad_wav_info(const char *path, AdWavInfo *info, char *err, size_t errsz)
{
    if (!info) return -1;
    memset(info, 0, sizeof(*info));
    WavFile w;
    if (wav_open(path, &w, err, errsz) != 0) return -1;
    long bytes_per_frame = (long)w.channels * (w.bits / 8);
    if (bytes_per_frame <= 0) {
        wav_close(&w);
        snprintf(err, errsz, "WAV has a corrupt block align");
        return -1;
    }
    if (w.data_len < 0 || w.data_len % bytes_per_frame != 0) {
        wav_close(&w);
        snprintf(err, errsz, "WAV data chunk is not a whole number of frames");
        return -1;
    }
    info->channels = w.channels;
    info->rate = w.rate;
    info->bits = w.bits;
    info->format = w.format;
    info->frames = w.data_len / bytes_per_frame;
    wav_close(&w);
    return 0;
}

int ad_wav_load(const char *path, float **left, float **right,
                        AdWavInfo *info, char *err, size_t errsz)
{
    if (left) *left = NULL;
    if (right) *right = NULL;
    if (info) memset(info, 0, sizeof(*info));
    WavFile w;
    if (wav_open(path, &w, err, errsz) != 0) return -1;

    long bytes_per_frame = (long)w.channels * (w.bits / 8);
    if (bytes_per_frame <= 0 || w.data_len < 0 || w.data_len % bytes_per_frame != 0) {
        wav_close(&w);
        snprintf(err, errsz, "WAV data chunk is not a whole number of frames");
        return -1;
    }
    long frames = w.data_len / bytes_per_frame;
    if (frames <= 0) {
        wav_close(&w);
        snprintf(err, errsz, "WAV has no audio frames");
        return -1;
    }
    size_t bytes = (size_t)w.data_len;
    unsigned char *raw = (unsigned char *)malloc(bytes);
    if (!raw) {
        wav_close(&w);
        snprintf(err, errsz, "not enough memory for '%s' (%zu bytes)", path, bytes);
        return -1;
    }
    if (fseek(w.f, w.data_off, SEEK_SET) != 0 || fread(raw, 1, bytes, w.f) != bytes) {
        free(raw);
        wav_close(&w);
        snprintf(err, errsz, "short read on '%s'", path);
        return -1;
    }

    float *L = (float *)calloc((size_t)frames, sizeof(float));
    float *R = w.channels == 2 ? (float *)calloc((size_t)frames, sizeof(float)) : NULL;
    if (!L || (w.channels == 2 && !R)) {
        free(raw);
        free(L);
        free(R);
        wav_close(&w);
        snprintf(err, errsz, "not enough memory for '%s'", path);
        return -1;
    }
    decode_block(raw, bytes, w.channels, w.bits, w.format, frames, L, R);
    free(raw);
    wav_close(&w);

    if (info) {
        info->channels = w.channels;
        info->rate = w.rate;
        info->bits = w.bits;
        info->format = w.format;
        info->frames = frames;
    }
    *left = L;
    *right = R;
    return 0;
}

int ad_wav_waveform(const char *path, int points, float *mins, float *maxs,
                            char *err, size_t errsz)
{
    if (points < 1) points = 1;
    if (!mins || !maxs) {
        snprintf(err, errsz, "waveform buffers are NULL");
        return -1;
    }
    for (int i = 0; i < points; ++i) {
        mins[i] = 0.0f;
        maxs[i] = 0.0f;
    }
    WavFile w;
    if (wav_open(path, &w, err, errsz) != 0) return -1;
    long bytes_per_frame = (long)w.channels * (w.bits / 8);
    if (bytes_per_frame <= 0 || w.data_len < 0 || w.data_len % bytes_per_frame != 0) {
        wav_close(&w);
        snprintf(err, errsz, "WAV data chunk is not a whole number of frames");
        return -1;
    }
    long frames = w.data_len / bytes_per_frame;
    if (frames <= 0) {
        wav_close(&w);
        snprintf(err, errsz, "WAV has no audio frames");
        return -1;
    }

    const size_t bps = (size_t)w.bits / 8u;
    const size_t frame_bytes = (size_t)w.channels * bps;
    const long block_frames = 4096;
    unsigned char *raw = (unsigned char *)malloc((size_t)block_frames * frame_bytes);
    float *L = (float *)malloc((size_t)block_frames * sizeof(float));
    float *R = w.channels == 2 ? (float *)malloc((size_t)block_frames * sizeof(float)) : NULL;
    if (!raw || !L || (w.channels == 2 && !R)) {
        free(raw); free(L); free(R);
        wav_close(&w);
        snprintf(err, errsz, "not enough memory for the waveform scan");
        return -1;
    }
    for (long done = 0; done < frames; ) {
        long n = frames - done;
        if (n > block_frames) n = block_frames;
        size_t want = (size_t)n * frame_bytes;
        if (fseek(w.f, w.data_off + (long)done * frame_bytes, SEEK_SET) != 0
            || fread(raw, 1, want, w.f) != want) {
            snprintf(err, errsz, "short read on '%s' while scanning the waveform", path);
            free(raw); free(L); free(R);
            wav_close(&w);
            return -1;
        }
        decode_block(raw, want, w.channels, w.bits, w.format, n, L, R);
        for (long i = 0; i < n; ++i) {
            long global = done + i;
            int col = (int)((double)global * (double)points / (double)frames);
            if (col < 0) col = 0;
            if (col >= points) col = points - 1;
            if (L[i] < mins[col]) mins[col] = L[i];
            if (L[i] > maxs[col]) maxs[col] = L[i];
            if (R && R[i] < mins[col]) mins[col] = R[i];
            if (R && R[i] > maxs[col]) maxs[col] = R[i];
        }
        done += n;
    }
    free(raw); free(L); free(R);
    wav_close(&w);
    return 0;
}

void ad_wav_free(float *left, float *right)
{
    free(left);
    free(right);
}