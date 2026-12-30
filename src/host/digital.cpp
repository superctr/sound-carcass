/* A machine's digital input as a receiver takes it.
 *
 * The queue holds the signal as written, at its own rate.  Passed as it comes, a read copies out of it; converted, the
 * queue's frames go to libsamplerate's converter in its push form, which takes what it is given and makes what it can
 * of it, and its frames wait in a buffer for the reads.  The converter keeps source frame k at frame k times the ratio,
 * so the signal's delay is the silence the queue was primed with alone; where that silence can make a whole number of
 * the machine's frames at little cost it does.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <math.h>
#include <samplerate.h>
#include <stdlib.h>
#include <string.h>
#include "host/digital.h"

#define CONVERTER SRC_SINC_MEDIUM_QUALITY

namespace scemu::host
{

/* the queue: a second of the fastest signal, and the most silence it is primed with */
#define QUEUE_FRAMES (96000 + 4096)
/* the machine's frames a writer may be behind a read by within its span, which the lead covers */
#define PULL 128
/* the converter's reach past a frame it makes, in source frames at a ratio of 1 or more: the medium sinc's half
 * length and two to spare */
#define REACH 50
/* the most the lead is made larger to be a whole number of the machine's frames */
#define WHOLE_SPARE 128
/* the converter's float frames: those it is handed at a time, and those it has made and not yet handed out */
#define STAGE_FRAMES 1024
#define MADE_FRAMES (SCEMU_DIGITAL_IN_READ_MAX + 1024)
/* the least lead_max, whatever the rates: above the least lead at any ratio up to 3 */
#define LEAD_FLOOR 256

struct scemu_digital_in
{
	scemu_t *m;
	int pair;
	SRC_STATE *src;
	int32_t *queue;
	size_t head, count;
	int32_t *out;
	float *stage, *made;
	size_t stage_at, stage_count, made_at, made_count;
	uint32_t signal;              /* the rate declared and taken, 0 for none */
	uint32_t rate;                /* the machine's rate the way was decided at */
	int way;
	/* since the queue last started over: what it held then and the frames written since, at the signal's rate, and
	 * the machine's frames handed out of them */
	uint64_t primed, written, handed;
	size_t lead_primed, lead_max;
	bool waiting;                 /* an underrun: reads are silence until the lead is back */
	uint64_t underruns, overruns;
};

static uint64_t gcd(uint64_t a, uint64_t b)
{
	while (b)
	{
		const uint64_t t = a % b;
		a = b;
		b = t;
	}
	return a;
}

/* the silence a signal at `signal` is primed with for a machine at `rate`, at the signal's rate */
static uint64_t prime_of(uint32_t signal, uint32_t rate)
{
	if (signal == rate)
		return PULL;
	const uint64_t s = signal, r = rate;
	const uint64_t reach = r >= s ? REACH : (REACH * s + r - 1) / r;
	const uint64_t least = reach + (PULL * s + r - 1) / r;
	const uint64_t step = s / gcd(s, r);
	const uint64_t whole = (least + step - 1) / step * step;
	return whole * r / s <= least * r / s + 1 + WHOLE_SPARE ? whole : least;
}

/* the machine's frames a priming makes */
static size_t lead_of(uint64_t primed, uint32_t signal, uint32_t rate)
{
	return signal == rate ? (size_t)primed : (size_t)(primed * rate / signal);
}

size_t scemu_digital_in_lead(const scemu_digital_in_t *d)
{
	if (!d || d->way == SCEMU_DIGITAL_NONE)
		return 0;
	const uint64_t held = (d->primed + d->written) * d->rate / d->signal;
	return held > d->handed ? (size_t)(held - d->handed) : 0;
}

/* The queue started over at the machine's rate now, holding its lead past the `frames` of a read under way: a new
 * signal's primed with silence, the signal's frames not yet heard kept where the machine's rate has stepped, as many
 * of the oldest dropped or as much silence put ahead of them as makes the lead. */
static void start_over(scemu_digital_in_t *d, size_t frames, bool keep)
{
	if (!keep)
		d->head = d->count = 0;
	d->stage_at = d->stage_count = d->made_at = d->made_count = 0;
	d->written = d->handed = 0;
	d->primed = 0;
	d->waiting = false;
	d->rate = scemu_sample_rate(d->m);
	if (!d->signal || !d->rate)
	{
		d->head = d->count = 0;
		d->way = SCEMU_DIGITAL_NONE;
		return;
	}
	d->way = d->rate == d->signal ? SCEMU_DIGITAL_AS_IT_COMES : SCEMU_DIGITAL_CONVERTED;
	const uint64_t s = d->signal, r = d->rate;
	uint64_t primed = prime_of(d->signal, d->rate);
	if (lead_of(primed, d->signal, d->rate) > d->lead_max)
		primed = (r >= s ? REACH : (REACH * s + r - 1) / r) + (PULL * s + r - 1) / r;
	d->lead_primed = lead_of(primed, d->signal, d->rate);
	const size_t want = (size_t)(primed + (frames * s + r - 1) / r);
	if (d->count > want)
	{
		d->head = (d->head + d->count - want) % QUEUE_FRAMES;
		d->count = want;
	}
	for (; d->count < want; d->count++)
	{
		d->head = (d->head + QUEUE_FRAMES - 1) % QUEUE_FRAMES;
		d->queue[2 * d->head] = d->queue[2 * d->head + 1] = 0;
	}
	d->primed = want;
	if (d->way == SCEMU_DIGITAL_CONVERTED)
	{
		src_reset(d->src);
		src_set_ratio(d->src, (double)d->rate / d->signal);
	}
}

scemu_digital_in_t *scemu_digital_in_open(scemu_t *m, int pair)
{
	int inputs = 0;
	const scemu_pair_t *in = m ? scemu_inputs(m, &inputs) : NULL;
	if (!in || pair < 0 || pair >= inputs || !in[pair].digital)
		return NULL;
	scemu_digital_in_t *d = (scemu_digital_in_t *)calloc(1, sizeof(*d));
	if (!d)
		return NULL;
	d->m = m;
	d->pair = pair;
	int error = 0;
	d->src = src_new(CONVERTER, 2, &error);
	d->queue = (int32_t *)malloc(QUEUE_FRAMES * 2 * sizeof(int32_t));
	d->out = (int32_t *)malloc(SCEMU_DIGITAL_IN_READ_MAX * 2 * sizeof(int32_t));
	d->stage = (float *)malloc(STAGE_FRAMES * 2 * sizeof(float));
	d->made = (float *)malloc(MADE_FRAMES * 2 * sizeof(float));
	if (!d->src || !d->queue || !d->out || !d->stage || !d->made)
	{
		scemu_digital_in_close(d);
		return NULL;
	}
	/* the largest lead of the rates a receiver may take, the machine at its own rate now or following the signal */
	static const uint32_t RATES[] = { 32000, 44100, 48000, 88200, 96000 };
	const uint32_t own = scemu_sample_rate(m);
	d->lead_max = LEAD_FLOOR;
	for (uint32_t s : RATES)
	{
		const uint32_t machine[] = { own, s, 44100, 48000 };
		for (uint32_t r : machine)
			if (r)
			{
				const size_t lead = lead_of(prime_of(s, r), s, r);
				if (lead > d->lead_max)
					d->lead_max = lead;
			}
	}
	d->way = SCEMU_DIGITAL_NONE;
	return d;
}

void scemu_digital_in_close(scemu_digital_in_t *d)
{
	if (!d)
		return;
	if (d->src)
		src_delete(d->src);
	free(d->queue);
	free(d->out);
	free(d->stage);
	free(d->made);
	free(d);
}

bool scemu_digital_in_signal(scemu_digital_in_t *d, uint32_t rate, bool emphasis)
{
	bool taken = scemu_set_digital_input(d->m, d->pair, rate, emphasis);
	if (!taken)
		scemu_set_digital_input(d->m, d->pair, 0, false);
	d->signal = taken ? rate : 0;
	start_over(d, 0, false);
	return taken;
}

size_t scemu_digital_in_write(scemu_digital_in_t *d, const int32_t *frames, size_t count)
{
	if (d->way == SCEMU_DIGITAL_NONE)
		return count;
	const size_t room = QUEUE_FRAMES - d->count, take = count < room ? count : room;
	if (take < count)
		d->overruns++;
	size_t at = (d->head + d->count) % QUEUE_FRAMES;
	for (size_t done = 0; done < take;)
	{
		const size_t n = take - done < QUEUE_FRAMES - at ? take - done : QUEUE_FRAMES - at;
		memcpy(d->queue + at * 2, frames + done * 2, n * 2 * sizeof(int32_t));
		done += n;
		at = 0;
	}
	d->count += take;
	d->written += take;
	return take;
}

/* the queue's next frames out, at most `n`, into `to`: how many */
static size_t queue_take(scemu_digital_in_t *d, int32_t *to, size_t n)
{
	const size_t take = n < d->count ? n : d->count;
	for (size_t done = 0; done < take;)
	{
		const size_t part = take - done < QUEUE_FRAMES - d->head ? take - done : QUEUE_FRAMES - d->head;
		memcpy(to + done * 2, d->queue + d->head * 2, part * 2 * sizeof(int32_t));
		d->head = (d->head + part) % QUEUE_FRAMES;
		done += part;
	}
	d->count -= take;
	return take;
}

/* the converter run until it holds `want` frames made or the queue is spent; its frames made then */
static size_t convert(scemu_digital_in_t *d, size_t want)
{
	if (d->made_at && d->made_count)
		memmove(d->made, d->made + d->made_at * 2, d->made_count * 2 * sizeof(float));
	d->made_at = 0;
	while (d->made_count < want)
	{
		if (d->stage_at == d->stage_count)
		{
			int32_t words[2 * 256];
			d->stage_at = d->stage_count = 0;
			while (d->stage_count < STAGE_FRAMES && d->count)
			{
				const size_t room = STAGE_FRAMES - d->stage_count;
				const size_t n = queue_take(d, words, room < 256 ? room : 256);
				for (size_t k = 0; k < 2 * n; k++)
					d->stage[2 * d->stage_count + k] = (float)words[k] * (1.0f / 8388608);
				d->stage_count += n;
			}
			if (!d->stage_count)
				break;
		}
		SRC_DATA data;
		memset(&data, 0, sizeof(data));
		data.data_in = d->stage + d->stage_at * 2;
		data.input_frames = (long)(d->stage_count - d->stage_at);
		data.data_out = d->made + d->made_count * 2;
		data.output_frames = (long)(MADE_FRAMES - d->made_count);
		data.src_ratio = (double)d->rate / d->signal;
		if (src_process(d->src, &data) != 0)
			break;
		d->stage_at += (size_t)data.input_frames_used;
		d->made_count += (size_t)data.output_frames_gen;
		if (!data.input_frames_used && !data.output_frames_gen)
			break;
	}
	return d->made_count;
}

const int32_t *scemu_digital_in_read(scemu_digital_in_t *d, size_t frames)
{
	if (d->signal && scemu_sample_rate(d->m) != d->rate)
		start_over(d, frames, true);
	if (d->way == SCEMU_DIGITAL_NONE || frames > SCEMU_DIGITAL_IN_READ_MAX)
		return NULL;
	if (d->waiting)
	{
		if (scemu_digital_in_lead(d) < d->lead_primed + frames)
			return NULL;
		d->waiting = false;
	}
	size_t got;
	if (d->way == SCEMU_DIGITAL_AS_IT_COMES)
		got = queue_take(d, d->out, frames);
	else
	{
		const size_t have = d->made_count >= frames ? d->made_count : convert(d, frames);
		got = have < frames ? have : frames;
		const float *f = d->made + d->made_at * 2;
		for (size_t k = 0; k < 2 * got; k++)
		{
			const float v = f[k] * 8388608.0f;
			d->out[k] = v >= 8388607.0f ? 8388607 : v <= -8388608.0f ? -8388608 : (int32_t)lrintf(v);
		}
		d->made_at += got;
		d->made_count -= got;
	}
	d->handed += got;
	if (got < frames)
	{
		memset(d->out + got * 2, 0, (frames - got) * 2 * sizeof(int32_t));
		d->underruns++;
		d->waiting = true;
	}
	return d->out;
}

bool scemu_digital_in_locked(const scemu_digital_in_t *d)
{
	return d && d->way != SCEMU_DIGITAL_NONE && !d->waiting;
}

int scemu_digital_in_way(const scemu_digital_in_t *d)
{
	return d ? d->way : SCEMU_DIGITAL_NONE;
}

size_t scemu_digital_in_lead_max(const scemu_digital_in_t *d)
{
	return d ? d->lead_max : 0;
}

uint64_t scemu_digital_in_underruns(const scemu_digital_in_t *d)
{
	return d ? d->underruns : 0;
}

bool scemu_digital_out(const scemu_t *m, int pair, uint32_t *rate, bool *emphasis)
{
	int outputs = 0;
	const scemu_pair_t *out = m ? scemu_outputs(m, &outputs) : NULL;
	if (!out || pair < 0 || pair >= outputs || !out[pair].digital)
		return false;
	if (rate)
		*rate = scemu_sample_rate(m);
	if (emphasis)
		*emphasis = false;
	return true;
}

}
