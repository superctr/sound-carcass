/* The plugin: the machine's rate to a host's, pulled.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef HOST_RESAMPLE_H
#define HOST_RESAMPLE_H

#include <stddef.h>
#include <stdint.h>

namespace scemu::host
{

typedef struct resample resample_t;

/* Hands the next block of the source: interleaved float frames at the
 * source's rate, as many as it likes; 0 when it has none, which ends the
 * read short.  `want` is how many the read still needs -- a source that
 * renders on demand gives no more than that when the rates are equal, so
 * that it never runs ahead of the output; a converter pulls more.  The
 * block must stay put until the next call. */
typedef size_t (*resample_source_fn)(void *user, const float **frames, size_t want);

/* A converter from in_rate to out_rate over `source`, `channels` wide;
 * equal rates pass the source through untouched (the converter for when
 * they part made already).  NULL when it cannot be
 * made.  Input and output stay aligned in time -- source frame k comes out
 * at frame k * out/in, so there is no latency to report -- at the price of
 * the source being pulled ahead of the output by the filter's half length,
 * some 46 source frames. */
resample_t *resample_open(uint32_t in_rate, uint32_t out_rate, int channels, resample_source_fn source, void *user);
void resample_close(resample_t *r);

/* The rates from the next frame made on, the ratio stepped there.  A converter opened by resample_open, made up
 * front, follows the rates both ways: taken up where they part, primed with the frames passed last (those it makes
 * of them not given), and given back where they meet again once it has made every frame of what the source gave
 * before, the source's frames from there on passed through untouched.  No memory is taken here.  False when it
 * cannot follow: a pass-through whose converter could not be made. */
bool resample_set_rates(resample_t *r, uint32_t in_rate, uint32_t out_rate);
/* The frames a converter taken up mid-stream is primed with, at least 64: as many as come out at whole frames at
 * `ratio` where that is within reach, so that the first frame after them comes out at its own place. */
size_t resample_prime_frames(double ratio);
/* whether it converts, or passes its source through */
bool resample_converts(const resample_t *r);

/* `frames` frames at the output rate into `out`, pulling the source as
 * needed; returns how many it made, fewer only when the source ran dry. */
size_t resample_read(resample_t *r, float *out, size_t frames);

/* Forgets what is in the filter, for a source that starts over. */
void resample_reset(resample_t *r);

/* Offline: `frames` of 24-bit words, `channels` interleaved, at in_rate, as exactly out_frames at out_rate (the best
 * sinc, the end padded with silence or cut), malloc'd; a copy where the rates are equal.  NULL when it cannot be made. */
int32_t *resample_words(const int32_t *in, size_t frames, int channels, uint32_t in_rate, uint32_t out_rate, size_t out_frames);

}

#endif
