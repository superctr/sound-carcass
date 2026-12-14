/* The plugin: the machine's rate to a host's, pulled.
 *
 * libsamplerate's callback converter: the host asks for output frames and
 * the converter asks the source for input frames as it needs them, so the
 * same code sits under a plugin's process call and a player's device
 * callback.  The medium sinc, as the players' device path: its stopband is
 * under the 16 bits a device takes at a fraction of the best one's cost.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <math.h>
#include <samplerate.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include "host/resample.h"

#define CONVERTER SRC_SINC_MEDIUM_QUALITY

namespace scemu::host
{

/* the frames a pass-through keeps of what it passed, which prime a converter taken up mid-stream */
#define HISTORY 1024
/* what the source may hand over while a converter drains on its way back to a pass-through */
#define REPLAY 8192

struct resample
{
	SRC_STATE *src;               /* the converter in use, NULL while the rates are equal */
	SRC_STATE *made;              /* resample_open's, made up front: in use or kept for when the rates part */
	double ratio;                 /* output frames per input frame */
	int channels;
	resample_source_fn source;
	void *user;
	const float *held;            /* the source's block a pass-through read is inside */
	size_t held_frames, held_used;
	/* the frames a pass-through passed last, a ring; handed to the converter first when it takes over */
	float *history, *prime;
	size_t history_at, history_count, prime_left, prime_used;
	/* the source's frames handed to the converter and its frames made since it started, and where the ratio last
	 * stepped on both: the place a source frame comes out at */
	uint64_t given, produced;
	double seg_in, seg_out;
	uint64_t skip;                /* frames made from the priming, not heard */
	/* draining back to a pass-through: frames still to make, and the source's frames handed over meanwhile (those
	 * past the replay's room left where the source put them, passed after it) */
	uint64_t drain_left;
	bool draining;
	float *replay;
	size_t replayed;
	const float *rest;
	size_t rest_frames;
};

static long pull(void *user, float **data)
{
	resample_t *r = (resample_t *)user;
	const size_t ch = (size_t)r->channels;
	size_t frames;
	if (r->prime_left)
	{
		*data = r->prime + r->prime_used * ch;
		frames = r->prime_left;
		r->prime_used += frames;
		r->prime_left = 0;
	}
	else if (r->held_used < r->held_frames)
	{
		*data = (float *)(r->held + r->held_used * ch);
		frames = r->held_frames - r->held_used;
		r->held_used = r->held_frames;
	}
	else
	{
		/* (a block past the replay's room is still the source's: no more is asked of it until that is passed) */
		if (r->rest)
			return 0;
		const float *block;
		frames = r->source(r->user, &block, 0);
		*data = (float *)block;
	}
	if (r->draining)
	{
		const size_t keep = frames < REPLAY - r->replayed ? frames : REPLAY - r->replayed;
		memcpy(r->replay + r->replayed * ch, *data, keep * ch * sizeof(float));
		r->replayed += keep;
		if (keep < frames)
		{
			r->rest = *data + keep * ch;
			r->rest_frames = frames - keep;
		}
	}
	r->given += frames;
	return (long)frames;
}

static void history_put(resample_t *r, const float *frames, size_t n)
{
	const size_t ch = (size_t)r->channels;
	if (n > HISTORY)
	{
		frames += (n - HISTORY) * ch;
		n = HISTORY;
	}
	for (size_t k = 0; k < n; k++)
	{
		memcpy(r->history + r->history_at * ch, frames + k * ch, ch * sizeof(float));
		r->history_at = (r->history_at + 1) % HISTORY;
	}
	r->history_count = r->history_count + n > HISTORY ? HISTORY : r->history_count + n;
}

resample_t *resample_open(uint32_t in_rate, uint32_t out_rate, int channels, resample_source_fn source, void *user)
{
	resample_t *r = (resample_t *)calloc(1, sizeof(*r));
	if (!r)
		return NULL;
	r->channels = channels;
	r->source = source;
	r->user = user;
	r->ratio = (double)out_rate / in_rate;
	int error = 0;
	SRC_STATE *src = src_callback_new(pull, CONVERTER, channels, &error, r);
	const size_t ch = (size_t)channels;
	r->history = (float *)calloc(HISTORY * ch, sizeof(float));
	r->prime = (float *)calloc(HISTORY * ch, sizeof(float));
	r->replay = (float *)calloc(REPLAY * ch, sizeof(float));
	if (!r->history || !r->prime || !r->replay)
	{
		if (src)
			src_delete(src);
		src = NULL;
	}
	r->made = src;
	if (in_rate == out_rate)
		return r;
	r->src = src;
	if (!r->src)
	{
		resample_close(r);
		return NULL;
	}
	return r;
}

bool resample_set_rates(resample_t *r, uint32_t in_rate, uint32_t out_rate)
{
	if (!r || !in_rate || !out_rate)
		return true;
	const double ratio = (double)out_rate / in_rate;
	/* the rates parted again before the converter drained: it converts on, what it was handed already its own */
	r->draining = false;
	r->rest = NULL;
	if (!r->src)
	{
		if (ratio == 1.0)
			return true;
		if (!r->made)
			return false;
		/* taken up mid-stream: primed with what was passed last, its frames from those not heard */
		const size_t ch = (size_t)r->channels;
		src_reset(r->made);
		r->src = r->made;
		r->ratio = ratio;
		src_set_ratio(r->src, ratio);
		for (size_t k = 0; k < r->history_count; k++)
			memcpy(r->prime + k * ch, r->history + ((r->history_at + HISTORY - r->history_count + k) % HISTORY) * ch,
			       ch * sizeof(float));
		const size_t count = resample_prime_frames(ratio) < r->history_count ? resample_prime_frames(ratio) : r->history_count;
		r->prime_left = count;
		r->prime_used = r->history_count - count;
		r->given = r->produced = 0;
		r->seg_in = r->seg_out = 0;
		r->skip = (uint64_t)ceil((double)count * ratio - 1e-9);
		return true;
	}
	if (ratio == 1.0 && r->made)
	{
		/* back to a pass-through once every frame the source gave before here is made */
		const double due = r->seg_out + ((double)r->given - r->seg_in) * r->ratio;
		const uint64_t need = (uint64_t)ceil(due - 1e-9);
		r->drain_left = need > r->produced ? need - r->produced : 0;
		r->draining = true;
		r->replayed = 0;
		return true;
	}
	/* (the converter steps the ratio at the next frame it makes, the source's frames it holds beyond that place taken
	 * at the new one) */
	r->seg_in += ((double)r->produced - r->seg_out) / r->ratio;
	r->seg_out = (double)r->produced;
	r->ratio = ratio;
	src_set_ratio(r->src, r->ratio);
	return true;
}

size_t resample_prime_frames(double ratio)
{
	size_t best = 64;
	double least = 1;
	for (size_t n = 64; n <= HISTORY; n++)
	{
		const double off = fabs(n * ratio - floor(n * ratio + 0.5));
		if (off < least - 1e-12)
		{
			least = off;
			best = n;
		}
		if (off < 1e-9)
			break;
	}
	return best;
}

bool resample_converts(const resample_t *r)
{
	return r && r->src;
}

void resample_close(resample_t *r)
{
	if (!r)
		return;
	if (r->src && r->src != r->made)
		src_delete(r->src);
	if (r->made)
		src_delete(r->made);
	free(r->history);
	free(r->prime);
	free(r->replay);
	free(r);
}

/* the converter's frames, those made from the priming dropped */
static size_t converted(resample_t *r, float *out, size_t frames)
{
	const size_t ch = (size_t)r->channels;
	size_t done = 0;
	while (done < frames)
	{
		long made = src_callback_read(r->src, r->ratio, (long)(frames - done), out + done * ch);
		if (made <= 0)
			break;
		r->produced += (uint64_t)made;
		size_t drop = r->skip < (uint64_t)made ? (size_t)r->skip : (size_t)made;
		r->skip -= drop;
		if (drop)
			memmove(out + done * ch, out + (done + drop) * ch, ((size_t)made - drop) * ch * sizeof(float));
		done += (size_t)made - drop;
		if (!drop)
			break;
	}
	return done;
}

size_t resample_read(resample_t *r, float *out, size_t frames)
{
	const size_t ch = (size_t)r->channels;
	size_t done = 0;
	if (r->draining)
	{
		const size_t n = r->drain_left < frames ? (size_t)r->drain_left : frames;
		done = converted(r, out, n);
		r->drain_left -= done;
		if (r->drain_left)
			return done;
		/* drained: what the source handed over meanwhile passes through first */
		r->draining = false;
		r->src = NULL;
		r->ratio = 1.0;
		r->held = r->replay;
		r->held_frames = r->replayed;
		r->held_used = 0;
		r->history_count = 0;
	}
	if (r->src)
		return done + converted(r, out + done * ch, frames - done);
	while (done < frames)
	{
		if (r->held_used == r->held_frames && r->rest)
		{
			r->held = r->rest;
			r->held_frames = r->rest_frames;
			r->held_used = 0;
			r->rest = NULL;
		}
		if (r->held_used == r->held_frames)
		{
			r->held_frames = r->source(r->user, &r->held, frames - done);
			r->held_used = 0;
			if (!r->held_frames)
				break;
		}
		size_t take = r->held_frames - r->held_used;
		if (take > frames - done)
			take = frames - done;
		memcpy(out + done * ch, r->held + r->held_used * ch, take * ch * sizeof(float));
		if (r->made)
			history_put(r, r->held + r->held_used * ch, take);
		r->held_used += take;
		done += take;
	}
	return done;
}

void resample_reset(resample_t *r)
{
	if (r->src)
		src_reset(r->src);
	r->held_frames = r->held_used = 0;
	r->prime_left = 0;
	r->skip = 0;
	r->given = r->produced = 0;
	r->seg_in = r->seg_out = 0;
	if (r->draining)
	{
		r->draining = false;
		r->src = NULL;
		r->ratio = 1.0;
	}
	r->rest = NULL;
	r->history_count = 0;
}

int32_t *resample_words(const int32_t *in, size_t frames, int channels, uint32_t in_rate, uint32_t out_rate, size_t out_frames)
{
	const size_t ch = (size_t)channels;
	int32_t *out = (int32_t *)calloc(out_frames ? out_frames * ch : 1, sizeof(int32_t));
	if (!out)
		return NULL;
	if (in_rate == out_rate || !frames)
	{
		memcpy(out, in, (frames < out_frames ? frames : out_frames) * ch * sizeof(int32_t));
		return out;
	}
	/* room for the converter's own rounding past out_frames */
	const size_t made_cap = out_frames + 64;
	float *a = (float *)malloc(frames * ch * sizeof(float)), *b = (float *)malloc(made_cap * ch * sizeof(float));
	if (!a || !b)
	{
		free(a);
		free(b);
		free(out);
		return NULL;
	}
	for (size_t n = 0; n < frames * ch; n++)
		a[n] = (float)in[n] * (1.0f / 8388608);
	SRC_DATA d;
	memset(&d, 0, sizeof(d));
	d.data_in = a;
	d.input_frames = (long)frames;
	d.data_out = b;
	d.output_frames = (long)made_cap;
	d.src_ratio = (double)out_rate / in_rate;
	if (src_simple(&d, SRC_SINC_BEST_QUALITY, channels) != 0)
		d.output_frames_gen = 0;
	const size_t made = (size_t)d.output_frames_gen < out_frames ? (size_t)d.output_frames_gen : out_frames;
	for (size_t n = 0; n < made * ch; n++)
	{
		const float f = b[n] * 8388608.0f;
		out[n] = f > 8388607.0f ? 8388607 : f < -8388608.0f ? -8388608 : (int32_t)lrintf(f);
	}
	free(a);
	free(b);
	return out;
}
}
