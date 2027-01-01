/* ad_wav.h - read WAV files without external libraries.
 *
 * Supports RIFF/WAVE with PCM (8/16/24/32-bit) and IEEE float (32/64-bit),
 * mono or stereo.  The DSP owns decoded float buffers; the window only needs
 * metadata and a peak envelope, which wav_waveform() computes by streaming
 * the data chunk (so a long file does not have to fit in memory twice).
 */
#ifndef AUTODRUMS_WAV_H
#define AUTODRUMS_WAV_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int channels;   /* 1 or 2 */
    int rate;       /* Hz */
    int bits;       /* bits per sample */
    int format;     /* 1 = PCM, 3 = IEEE float */
    long frames;    /* per-channel frames */
} AdWavInfo;

/* Decode a whole file into separate L/R float buffers.  Mono returns right
 * NULL; the caller passes NULL to free() safely.  On failure *left / *right are
 * untouched (NULL) and err is filled. */
int ad_wav_load(const char *path, float **left, float **right,
                        AdWavInfo *info, char *err, size_t errsz);

/* Metadata only (header + data chunk size). */
int ad_wav_info(const char *path, AdWavInfo *info, char *err, size_t errsz);

/* Peak envelope: mins[i]/maxs[i] for i in [0, points), computed over the
 * whole file.  Stereo files use both channels.  Returns 0 on success. */
int ad_wav_waveform(const char *path, int points, float *mins, float *maxs,
                            char *err, size_t errsz);

void ad_wav_free(float *left, float *right);

#ifdef __cplusplus
}
#endif

#endif