/* scgui: PortAudio output and input.  The emulation runs on its
 * own thread and fills a single-producer ring two device blocks deep; PortAudio's
 * callback drains it, through libsamplerate when the device is not running
 * at the machine's rate.  A second output device, and an input, keep clocks of
 * their own: their rates are bent a little to hold their rings' fill.  Outputs
 * are 16-bit; an input is taken in the best format the device gives (32-bit
 * float before 32-, 24- and 16-bit integers), held as float and handed on as
 * 24-bit words.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#define _POSIX_C_SOURCE 200809L
#include <portaudio.h>
#include <samplerate.h>
#include "host/atomic.h"
#include "host/resample.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "scgui/audio.h"

#define RING_FRAMES 32768u          /* power of two */
#define RING_MASK (RING_FRAMES - 1u)
#define MAX_CHANNELS 64

/* The callback converts in the host's real-time thread, so the medium sinc
 * rather than the best one; its stopband (some 120 dB) is already under the 16
 * bits an output takes and an input converter's own noise, at a fraction of the
 * cost. */
#define CONVERTER SRC_SINC_MEDIUM_QUALITY
#define CONVERT_MAX_OUT (RING_FRAMES / 2)   /* device frames one callback may ask for */
#define CONVERT_SPARE 16                    /* frames beyond the ratio's share, for the filter */
/* A stream on a clock of its own (a second sound card, an input) is held at its fill by bending its rate: at most
 * FOLLOW_BEND of it either way, the fill followed over some tens of callbacks. */
#define FOLLOW_BEND 0.002
#define FOLLOW_SMOOTH 0.05

namespace scemu::scgui
{
using namespace scemu::host;

bool audio_debug = false;


typedef struct resampler
{
	SRC_STATE *src;
	int channels;
	double ratio;                   /* frames out per frame in */
	float *in, *out;                /* interleaved, staged for src_process */
	size_t in_cap, out_cap;
	/* ring frames taken and frames made since it started, and where the ratio last stepped on both: the place a ring
	 * frame comes out at */
	uint64_t fed, produced;
	double seg_in, seg_out;
	uint64_t skip;                  /* frames made from the priming, not heard */
	bool filling;                   /* taken up mid-stream: its first blocks take more of the ring */
} resampler_t;

struct audio
{
	PaStream *stream;
	int16_t *ring;                  /* the machine's frames to an output */
	float *capture;                 /* the device's frames from an input, full scale 1 */
	PaSampleFormat format;          /* an input's, as the device gives it */
	int channels;
	bool input;
	bool follow;                    /* an output not the machine's clock: its rate bent to keep its fill */
	SCEMU_ATOMIC(size_t) target;          /* two callbacks' worth: what was asked for, or what the host actually takes */
	size_t block;
	uint32_t rate, device_rate;
	SCEMU_ATOMIC(size_t) head;            /* frames written */
	SCEMU_ATOMIC(size_t) tail;            /* frames read */
	SCEMU_ATOMIC(uint32_t) underruns;
	bool running;
	SCEMU_ATOMIC(bool) stopping;          /* the stream stopped or aborted by us, not by its host */
	char driver[64], device[128];
	double stream_latency;
	resampler_t *rs;
	double fill;                    /* a follower's fill, smoothed */
	bool primed;                    /* an input: filled to its mark since it last ran dry */
	/* the machine's rate changed: the frames pushed from ring position rate_at on are at rate_next, taken by the
	 * callback when its tail reaches that place (an output's); block_next the producer's block at it.  The producer
	 * makes rate_seq odd while it writes them and even again after; the callback takes the change whose number it
	 * has not seen, so the latest one always lands whole */
	SCEMU_ATOMIC(uint32_t) rate_seq;
	SCEMU_ATOMIC(size_t) rate_at;
	SCEMU_ATOMIC(uint32_t) rate_next;
	SCEMU_ATOMIC(size_t) block_next;
	uint32_t rate_seen;             /* the callback's */
	uint32_t rate_last;             /* the producer's */
	/* the machine's clock, neither following nor asked to convert: it passes the ring through while the rates are
	 * equal and converts while they are not.  rs_made is its converter (the producer's to make, once), rs the
	 * callback's: rs_made or none */
	bool plain;
	resampler_t *rs_made;
	/* on its way back to passing through: the converter's frames still to make, and the ring frames past the tail
	 * it has taken meanwhile */
	bool draining;
	uint64_t drain_left;
	size_t drain_fed;
};

/* ---------------------------------------------------------------- the resampler */

static void resampler_free(resampler_t *rs)
{
	if (!rs)
		return;
	if (rs->src)
		src_delete(rs->src);
	free(rs->in);
	free(rs->out);
	free(rs);
}

static resampler_t *resampler_new(uint32_t in_rate, uint32_t out_rate, int channels)
{
	resampler_t *rs = (resampler_t *)calloc(1, sizeof(*rs));
	if (!rs)
		return NULL;
	int error = 0;
	rs->channels = channels;
	rs->src = src_new(CONVERTER, channels, &error);
	rs->ratio = (double)out_rate / in_rate;
	rs->seg_in = rs->seg_out = 0;
	rs->out_cap = CONVERT_MAX_OUT;
	rs->in_cap = (size_t)((double)rs->out_cap / (rs->ratio * (1.0 - 2 * FOLLOW_BEND))) + CONVERT_SPARE;
	rs->in = (float *)malloc(rs->in_cap * (size_t)channels * sizeof(float));
	rs->out = (float *)malloc(rs->out_cap * (size_t)channels * sizeof(float));
	if (!rs->src || !rs->in || !rs->out || src_set_ratio(rs->src, rs->ratio) != 0)
	{
		resampler_free(rs);
		return NULL;
	}
	return rs;
}

static int32_t word24(float v)
{
	const float x = v * 8388608.0f;
	return x >= 8388607.0f ? 8388607 : x <= -8388608.0f ? -8388608 : (int32_t)(x < 0 ? x - 0.5f : x + 0.5f);
}

/* Takes ring frames from `tail` (not past `head`), makes at most `want` frames
 * at `ratio` (an output's as 16-bit samples, an input's as 24-bit words);
 * returns how many ring frames it took and how many it made. */
static size_t resample(audio_t *a, size_t tail, size_t head, void *out, size_t want, double ratio, size_t *made)
{
	SRC_DATA data;
	resampler_t *rs = a->rs;
	const int ch = rs->channels;
	size_t have = head - tail;
	if (want > rs->out_cap)
		want = rs->out_cap;
	size_t take = (size_t)((double)want / ratio) + CONVERT_SPARE;
	if (take > rs->in_cap)
		take = rs->in_cap;
	if (take > have)
		take = have;
	for (size_t n = 0; n < take; n++)
	{
		const size_t at = ((tail + n) & RING_MASK) * (size_t)ch;
		if (a->capture)
			memcpy(rs->in + n * (size_t)ch, a->capture + at, (size_t)ch * sizeof(float));
		else
			for (int c = 0; c < ch; c++)
				rs->in[n * (size_t)ch + (size_t)c] = a->ring[at + (size_t)c] * (1.0f / 32768);
	}
	memset(&data, 0, sizeof(data));
	data.data_in = rs->in;
	data.input_frames = (long)take;
	data.data_out = rs->out;
	data.output_frames = (long)want;
	data.src_ratio = ratio;
	if (src_process(rs->src, &data) != 0)
	{
		*made = 0;
		return 0;
	}
	rs->fed += (uint64_t)data.input_frames_used;
	rs->produced += (uint64_t)data.output_frames_gen;
	const long drop = rs->skip < (uint64_t)data.output_frames_gen ? (long)rs->skip : data.output_frames_gen;
	rs->skip -= (uint64_t)drop;
	const long gen = data.output_frames_gen - drop;
	const float *from = rs->out + drop * ch;
	if (a->capture)
		for (long n = 0; n < gen * ch; n++)
			((int32_t *)out)[n] = word24(from[n]);
	else
		src_float_to_short_array(from, (short *)out, (int)gen * ch);
	*made = (size_t)gen;
	return (size_t)data.input_frames_used;
}

/* the ratio stepped from the next ring frame taken on: the converter steps it at the next frame it makes, the ring
 * frames it holds beyond that place taken at the new one */
static void ratio_step(resampler_t *rs, double ratio)
{
	rs->seg_in += ((double)rs->produced - rs->seg_out) / rs->ratio;
	rs->seg_out = (double)rs->produced;
	rs->ratio = ratio;
	src_set_ratio(rs->src, ratio);
}

/* a plain output's converter taken up at ring place `at`: started afresh on the frames passed last before it, what it
 * makes of them not heard */
static void prime(audio_t *a, size_t at)
{
	resampler_t *rs = a->rs;
	const int ch = rs->channels;
	const size_t count = resample_prime_frames(rs->ratio);
	src_reset(rs->src);
	rs->fed = rs->produced = 0;
	rs->seg_in = rs->seg_out = 0;
	for (size_t n = 0; n < count; n++)
		for (int c = 0; c < ch; c++)
			rs->in[n * (size_t)ch + (size_t)c] = a->ring[((at - count + n) & RING_MASK) * (size_t)ch + (size_t)c] * (1.0f / 32768);
	SRC_DATA data;
	memset(&data, 0, sizeof(data));
	data.data_in = rs->in;
	data.input_frames = (long)count;
	data.data_out = rs->out;
	data.output_frames = (long)rs->out_cap;
	data.src_ratio = rs->ratio;
	src_set_ratio(rs->src, rs->ratio);
	const uint64_t due = (uint64_t)ceil((double)count * rs->ratio - 1e-9);
	if (src_process(rs->src, &data) == 0)
	{
		rs->fed = (uint64_t)data.input_frames_used;
		rs->produced = (uint64_t)data.output_frames_gen;
	}
	rs->skip = due > rs->produced ? due - rs->produced : 0;
	rs->filling = true;
}

/* a follower's rate: the nominal ratio bent against the fill's distance from its mark, which more than the mark
 * means frames to be taken faster */
static double follow_ratio(audio_t *a, size_t fill, double mark)
{
	a->fill += ((double)fill - a->fill) * FOLLOW_SMOOTH;
	double err = (a->fill - mark) / mark;
	if (err > 1)
		err = 1;
	if (err < -1)
		err = -1;
	return a->rs->ratio * (1.0 - FOLLOW_BEND * err);
}

/* ---------------------------------------------------------------- the callbacks */

/* the machine's new rate taken at the place in the ring it starts: the ratio stepped there (a plain output's
 * converter taken up there, or drained to give the ring back to passing through), the depth kept in time */
static void rate_take(audio_t *a, size_t at, uint32_t rate, size_t block)
{
	const uint32_t was = a->rate;
	a->rate = rate;
	a->block = block;
	const double ratio = (double)a->device_rate / rate;
	if (a->plain && !a->rs)
	{
		if (rate != a->device_rate && a->rs_made)
		{
			a->rs = a->rs_made;
			a->rs->ratio = ratio;
			prime(a, at);
		}
	}
	else if (a->plain && rate == a->device_rate)
	{
		resampler_t *rs = a->rs;
		const uint64_t due = (uint64_t)ceil(rs->seg_out + ((double)rs->fed - rs->seg_in) * rs->ratio - 1e-9);
		a->drain_left = due > rs->produced ? due - rs->produced : 0;
		a->drain_fed = 0;
		a->draining = true;
	}
	else
		ratio_step(a->rs, ratio);
	size_t target = (size_t)((double)atomic_load_explicit(&a->target, memory_order_relaxed) * a->rate / was + 0.5);
	if (target > RING_FRAMES / 2)
		target = RING_FRAMES / 2;
	atomic_store_explicit(&a->target, target, memory_order_relaxed);
}

/* the producer's latest change, whole, where the callback has not taken it: false while there is none, or while it is
 * being written (the frames to its place are not in the ring yet) */
static bool rate_change(audio_t *a, uint32_t *seq, size_t *at, uint32_t *rate, size_t *block)
{
	const uint32_t s = atomic_load_explicit(&a->rate_seq, memory_order_acquire);
	if (s == a->rate_seen || (s & 1))
		return false;
	*at = atomic_load_explicit(&a->rate_at, memory_order_relaxed);
	*rate = atomic_load_explicit(&a->rate_next, memory_order_relaxed);
	*block = atomic_load_explicit(&a->block_next, memory_order_relaxed);
	std::atomic_thread_fence(std::memory_order_acquire);
	if (atomic_load_explicit(&a->rate_seq, memory_order_relaxed) != s)
		return false;
	*seq = s;
	return true;
}

/* a plain output's converter on its way back: its frames up to where the rates met, taken from the ring past the tail
 * without moving it, which then passes through from there; false while the ring has not yet the frames it needs */
static bool drain(audio_t *a, size_t tail, size_t head, int16_t *out, size_t want, size_t *made)
{
	const size_t ch = (size_t)a->channels;
	*made = 0;
	while (a->drain_left && *made < want)
	{
		size_t ask = want - *made, part;
		if (ask > a->drain_left)
			ask = (size_t)a->drain_left;
		const size_t used = resample(a, tail + a->drain_fed, head, out + *made * ch, ask, a->rs->ratio, &part);
		a->drain_fed += used;
		a->drain_left -= part;
		*made += part;
		if (!used && !part)
			break;
	}
	if (a->drain_left)
		return false;
	a->draining = false;
	a->rs = NULL;
	return true;
}

static int audio_callback(const void *input, void *output, unsigned long frames, const PaStreamCallbackTimeInfo *time,
                          PaStreamCallbackFlags flags, void *user)
{
	audio_t *a = (audio_t *)user;
	size_t want = frames;
	size_t head = atomic_load_explicit(&a->head, memory_order_acquire);
	size_t tail = atomic_load_explicit(&a->tail, memory_order_relaxed);
	int16_t *out = (int16_t *)output;
	const size_t ch = (size_t)a->channels;
	size_t made, taken;

	/* a plain output giving the ring back to passing through: nothing else until its converter has drained */
	if (a->draining)
	{
		const bool done = drain(a, tail, head, out, want, &made);
		out += made * ch;
		want -= made;
		if (!done)
		{
			if (want)
			{
				memset(out, 0, want * ch * sizeof(int16_t));
				atomic_fetch_add_explicit(&a->underruns, 1, memory_order_relaxed);
			}
			return paContinue;
		}
		if (!want)
			return paContinue;
	}

	/* the rate changes inside what the ring holds: up to its place at the old ratio (or as it is), the rest at the new */
	uint32_t seq, next_rate;
	size_t at, next_block;
	if (rate_change(a, &seq, &at, &next_rate, &next_block))
	{
		made = 0;
		if (at - tail <= head - tail)
		{
			if (!a->rs)
				for (; made < want && tail != at; made++, tail++)
					memcpy(out + made * ch, a->ring + (tail & RING_MASK) * ch, ch * sizeof(int16_t));
			while (made < want && tail != at)
			{
				size_t part;
				const size_t used = resample(a, tail, at, out + made * ch, want - made, a->rs->ratio, &part);
				tail += used;
				made += part;
				if (!used && !part)
					break;
			}
			if (tail == at)
			{
				a->rate_seen = seq;
				rate_take(a, at, next_rate, next_block);
			}
		}
		if (made)
		{
			atomic_store_explicit(&a->tail, tail, memory_order_release);
			out += made * ch;
			want -= made;
			if (!want)
				return paContinue;
		}
		if (a->draining)
		{
			size_t more;
			const bool done = drain(a, tail, head, out, want, &more);
			out += more * ch;
			want -= more;
			if (!done)
			{
				if (want)
				{
					memset(out, 0, want * ch * sizeof(int16_t));
					atomic_fetch_add_explicit(&a->underruns, 1, memory_order_relaxed);
				}
				return paContinue;
			}
			if (!want)
				return paContinue;
		}
	}

	size_t need = a->rs ? (size_t)((double)want * a->rate / a->device_rate) + CONVERT_SPARE : want;
	if (need * 2 > atomic_load_explicit(&a->target, memory_order_relaxed))
	{
		size_t target = need * 2 > RING_FRAMES / 2 ? RING_FRAMES / 2 : need * 2;
		atomic_store_explicit(&a->target, target, memory_order_relaxed);
	}
	if (a->rs)
	{
		const double ratio = a->follow
			? follow_ratio(a, head - tail, (double)atomic_load_explicit(&a->target, memory_order_relaxed) + (double)a->block)
			: a->rs->ratio;
		taken = resample(a, tail, head, out, want, ratio, &made);
		/* a converter taken up mid-stream is still filling: it takes more of the ring for its first frames */
		while (a->rs->filling && made < want)
		{
			size_t part;
			const size_t used = resample(a, tail + taken, head, out + made * ch, want - made, ratio, &part);
			taken += used;
			made += part;
			if (!used && !part)
				break;
		}
		if (made == want)
			a->rs->filling = false;
	}
	else
	{
		size_t have = head - tail;
		made = taken = have < want ? have : want;
		for (size_t n = 0; n < taken; n++)
			memcpy(out + n * ch, a->ring + ((tail + n) & RING_MASK) * ch, ch * sizeof(int16_t));
	}
	if (made < want)
	{
		memset(out + ch * made, 0, (want - made) * ch * sizeof(int16_t));
		atomic_fetch_add_explicit(&a->underruns, 1, memory_order_relaxed);
	}
	atomic_store_explicit(&a->tail, tail + taken, memory_order_release);
	return paContinue;
}

static int input_callback(const void *input, void *output, unsigned long frames, const PaStreamCallbackTimeInfo *time,
                          PaStreamCallbackFlags flags, void *user)
{
	audio_t *a = (audio_t *)user;
	const size_t head = atomic_load_explicit(&a->head, memory_order_relaxed);
	const size_t tail = atomic_load_explicit(&a->tail, memory_order_acquire);
	const size_t ch = (size_t)a->channels;
	size_t n = frames;
	if (2 * frames > atomic_load_explicit(&a->target, memory_order_relaxed))
		atomic_store_explicit(&a->target, 2 * frames > RING_FRAMES / 2 ? RING_FRAMES / 2 : 2 * frames, memory_order_relaxed);
	if (n > RING_FRAMES - (head - tail))
	{
		n = RING_FRAMES - (head - tail);
		atomic_fetch_add_explicit(&a->underruns, 1, memory_order_relaxed);
	}
	for (size_t i = 0; i < n; i++)
	{
		float *to = a->capture + ((head + i) & RING_MASK) * ch;
		if (!input)
			memset(to, 0, ch * sizeof(float));
		else if (a->format == paFloat32)
			memcpy(to, (const float *)input + i * ch, ch * sizeof(float));
		else if (a->format == paInt32)
			for (size_t c = 0; c < ch; c++)
				to[c] = (float)((const int32_t *)input)[i * ch + c] * (1.0f / 2147483648.0f);
		else if (a->format == paInt24)
			for (size_t c = 0; c < ch; c++)
			{
				const uint8_t *b = (const uint8_t *)input + 3 * (i * ch + c);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
				const uint32_t u = (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8;
#else
				const uint32_t u = (uint32_t)b[2] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[0] << 8;
#endif
				to[c] = (float)(int32_t)u * (1.0f / 2147483648.0f);
			}
		else
			for (size_t c = 0; c < ch; c++)
				to[c] = (float)((const int16_t *)input)[i * ch + c] * (1.0f / 32768.0f);
	}
	atomic_store_explicit(&a->head, head + n, memory_order_release);
	return paContinue;
}

/* ---------------------------------------------------------------- devices */

/* PortAudio's text for an error, with the host API's own where it gives one (ALSA's, for one) */
static const char *pa_error_text(PaError e, char *out, size_t size)
{
	const PaHostErrorInfo *h = e == paUnanticipatedHostError ? Pa_GetLastHostErrorInfo() : NULL;
	if (h && h->errorText && h->errorText[0])
		snprintf(out, size, "%s: %s (%ld)", Pa_GetErrorText(e), h->errorText, h->errorCode);
	else
		snprintf(out, size, "%s", Pa_GetErrorText(e));
	return out;
}

/* the stream ended: told where it was not us that stopped it (its host's, as a device taken away) */
static void stream_finished(void *user)
{
	audio_t *a = (audio_t *)user;
	if (audio_debug && !atomic_load(&a->stopping))
		fprintf(stderr, "sound: %s (%s) ended its %s stream\n", a->device, a->driver, a->input ? "input" : "output");
}

/* PortAudio's JACK host opens a client whenever it starts up, and PipeWire's JACK locks the graph's quantum to
 * whatever it is while that client is in it, often another program's long one, which a stream opened for a
 * short latency cannot keep up with.  The lock is lifted unless the user's environment says otherwise. */
static PaError pa_start(void)
{
#ifndef _WIN32
	setenv("PIPEWIRE_PROPS", "{ node.lock-quantum = false }", 0);
#endif
	return Pa_Initialize();
}

static void describe(int index, char *out, size_t size)
{
	const PaDeviceInfo *d = Pa_GetDeviceInfo(index);
	const PaHostApiInfo *h = d ? Pa_GetHostApiInfo(d->hostApi) : NULL;
	snprintf(out, size, "%s (%s)", d ? d->name : "?", h ? h->name : "?");
}

static int list(audio_device_info_t *out, int max, bool all)
{
	if (pa_start() != paNoError)
		return 0;
	int count = 0;
	int def = Pa_GetDefaultOutputDevice(), def_in = Pa_GetDefaultInputDevice();
	int n_dev = Pa_GetDeviceCount();
	for (int n = 0; n < n_dev && count < max; n++)
	{
		const PaDeviceInfo *d = Pa_GetDeviceInfo(n);
		if (!d || (all ? d->maxOutputChannels < 2 && d->maxInputChannels < 1 : d->maxOutputChannels < 2))
			continue;
		out[count].index = n;
		out[count].is_default = n == def;
		out[count].is_default_input = n == def_in;
		out[count].outputs = d->maxOutputChannels;
		out[count].inputs = d->maxInputChannels;
		describe(n, out[count].name, sizeof(out[count].name));
		count++;
	}
	Pa_Terminate();
	return count;
}

bool audio_hold(void)
{
	return pa_start() == paNoError;
}

void audio_release(void)
{
	Pa_Terminate();
}

int audio_list(audio_device_info_t *out, int max)
{
	return list(out, max, false);
}

int audio_list_all(audio_device_info_t *out, int max)
{
	return list(out, max, true);
}

/* ---------------------------------------------------------------- open, close */

static bool try_rate(const PaStreamParameters *p, bool input, double rate)
{
	return Pa_IsFormatSupported(input ? p : NULL, input ? NULL : p, rate) == paFormatIsSupported;
}

/* `want` if the device takes it; if not, the machine's own `rate`, so that nothing is converted when the device
 * happens to take it, then the device's default and the usual ones; 0 if none */
static double pick_rate(const PaStreamParameters *p, bool input, double want, double rate, const PaDeviceInfo *info)
{
	static const double candidates[] = { 0, 48000, 44100, 96000, 88200, 32000, 22050 };
	if (try_rate(p, input, want))
		return want;
	if (try_rate(p, input, rate))
		return rate;
	for (size_t n = 0; n < sizeof(candidates) / sizeof(candidates[0]); n++)
	{
		const double r = n == 0 ? info->defaultSampleRate : candidates[n];
		if (r > 0 && try_rate(p, input, r))
			return r;
	}
	return 0;
}

/* the stream's converter as it opens, its device's rate known: a follower converts whatever the rates, so that its rate
 * can bend; an input from the device's rate to the machine's; a stream asked to, whose machine changes its rate as it
 * plays; and a plain output while the rates differ, which takes one up or gives it back as they move */
static bool converter_setup(audio_t *a, uint32_t rate, bool convert)
{
	a->rate_last = rate;
	a->plain = !a->input && !a->follow && !convert;
	if (a->device_rate == rate && a->plain)
		return true;
	a->rs = a->input ? resampler_new(a->device_rate, rate, a->channels) : resampler_new(rate, a->device_rate, a->channels);
	if (a->plain)
		a->rs_made = a->rs;
	return a->rs != NULL;
}

static audio_t *open_stream(uint32_t rate, uint32_t want_rate, int device, size_t block, int channels, bool input,
                                   bool follow, bool convert, char *err, size_t err_size)
{
	PaError e = pa_start();
	if (e != paNoError)
	{
		snprintf(err, err_size, "Pa_Initialize: %s", Pa_GetErrorText(e));
		return NULL;
	}
	if (channels < 1)
		channels = 1;
	if (channels > MAX_CHANNELS)
		channels = MAX_CHANNELS;

	audio_t *a = (audio_t *)calloc(1, sizeof(*a));
	if (!a)
	{
		snprintf(err, err_size, "out of memory");
		Pa_Terminate();
		return NULL;
	}
	if (input)
		a->capture = (float *)calloc((size_t)RING_FRAMES * (size_t)channels, sizeof(float));
	else
		a->ring = (int16_t *)calloc((size_t)RING_FRAMES * (size_t)channels, sizeof(int16_t));
	if (!a->ring && !a->capture)
	{
		free(a);
		snprintf(err, err_size, "out of memory");
		Pa_Terminate();
		return NULL;
	}
	if (block < 32)
		block = 32;
	if (block > RING_FRAMES / 8)
		block = RING_FRAMES / 8;
	a->rate = rate;
	a->block = block;
	a->target = 2 * block;
	a->channels = channels;
	a->input = input;
	a->follow = follow || input;

	if (device < 0)
		device = input ? Pa_GetDefaultInputDevice() : Pa_GetDefaultOutputDevice();
	const PaDeviceInfo *info = device >= 0 ? Pa_GetDeviceInfo(device) : NULL;
	if (!info)
	{
		snprintf(err, err_size, input ? "no input device" : "no output device");
		goto fail;
	}
	if ((input ? info->maxInputChannels : info->maxOutputChannels) < channels)
	{
		snprintf(err, err_size, "%s: %d channels, %d wanted", info->name, input ? info->maxInputChannels : info->maxOutputChannels,
		         channels);
		goto fail;
	}
	{
	PaStreamParameters p;
	memset(&p, 0, sizeof(p));
	p.device = device;
	p.channelCount = channels;
	p.suggestedLatency = 2.0 * block / rate;
	const double low = input ? info->defaultLowInputLatency : info->defaultLowOutputLatency;
	if (p.suggestedLatency < low)
		p.suggestedLatency = low;

	/* an output takes 16 bits; an input the deepest format it gives, at any of the rates */
	static const PaSampleFormat formats[] = { paFloat32, paInt32, paInt24, paInt16 };
	double device_rate = 0;
	for (size_t f = input ? 0 : 3; f < sizeof(formats) / sizeof(formats[0]) && device_rate == 0; f++)
	{
		p.sampleFormat = formats[f];
		device_rate = pick_rate(&p, input, want_rate ? want_rate : rate, rate, info);
	}
	if (device_rate == 0)
	{
		snprintf(err, err_size, "%s: no usable sample rate", info->name);
		goto fail;
	}
	a->format = p.sampleFormat;
	a->device_rate = (uint32_t)device_rate;
	if (!converter_setup(a, rate, convert))
	{
		snprintf(err, err_size, "out of memory");
		goto fail;
	}

	/* The host sizes the callback from the latency asked for: its own period,
	 * not pieces of one, so a callback's take is what the ring must hold. */
	e = Pa_OpenStream(&a->stream, input ? &p : NULL, input ? NULL : &p, device_rate, paFramesPerBufferUnspecified,
	                  paClipOff | paDitherOff, input ? input_callback : audio_callback, a);
	if (e != paNoError)
	{
		char text[256];
		snprintf(err, err_size, "%s: %s", info->name, pa_error_text(e, text, sizeof(text)));
		goto fail;
	}
	if ((e = Pa_SetStreamFinishedCallback(a->stream, stream_finished)) != paNoError && audio_debug)
	{
		char text[256];
		fprintf(stderr, "sound: %s: its stream's end will not be told: %s\n", info->name, pa_error_text(e, text, sizeof(text)));
	}
	const PaStreamInfo *si = Pa_GetStreamInfo(a->stream);
	a->stream_latency = si ? input ? si->inputLatency : si->outputLatency : 0;
	const PaHostApiInfo *h = Pa_GetHostApiInfo(info->hostApi);
	snprintf(a->driver, sizeof(a->driver), "%s", h ? h->name : "?");
	snprintf(a->device, sizeof(a->device), "%s", info->name);
	return a;   /* left stopped; the caller starts it once the queue has filled */
	}

fail:
	resampler_free(a->plain ? a->rs_made : a->rs);
	free(a->ring);
	free(a->capture);
	free(a);
	Pa_Terminate();
	return NULL;
}

audio_t *audio_open(uint32_t rate, uint32_t want_rate, int device, size_t block, char *err, size_t err_size)
{
	return open_stream(rate, want_rate, device, block, 2, false, false, false, err, err_size);
}

audio_t *audio_open_channels(uint32_t rate, uint32_t want_rate, int device, size_t block, int channels, bool follow,
                                    bool convert, char *err, size_t err_size)
{
	return open_stream(rate, want_rate, device, block, channels, false, follow, convert, err, err_size);
}

audio_t *audio_open_input(uint32_t rate, uint32_t want_rate, int device, size_t block, int channels, char *err, size_t err_size)
{
	return open_stream(rate, want_rate, device, block, channels, true, true, true, err, err_size);
}

void audio_close(audio_t *a)
{
	if (!a)
		return;
	char text[256];
	PaError e;
	if (a->running)
	{
		atomic_store(&a->stopping, true);
		if ((e = Pa_AbortStream(a->stream)) != paNoError && audio_debug)
			fprintf(stderr, "sound: %s (%s) did not stop: %s\n", a->device, a->driver, pa_error_text(e, text, sizeof(text)));
	}
	if ((e = Pa_CloseStream(a->stream)) != paNoError && audio_debug)
		fprintf(stderr, "sound: %s (%s) did not close: %s\n", a->device, a->driver, pa_error_text(e, text, sizeof(text)));
	Pa_Terminate();
	resampler_free(a->plain ? a->rs_made : a->rs);
	free(a->ring);
	free(a->capture);
	free(a);
}

/* ---------------------------------------------------------------- the producer's side */

size_t audio_space(const audio_t *a)
{
	size_t head = atomic_load_explicit(&a->head, memory_order_relaxed);
	size_t tail = atomic_load_explicit(&a->tail, memory_order_acquire);
	size_t fill = head - tail;
	size_t target = atomic_load_explicit(&a->target, memory_order_relaxed);
	return fill >= target ? 0 : target - fill;
}

void audio_push(audio_t *a, const int16_t *frames_in, size_t frames)
{
	const size_t ch = (size_t)a->channels;
	size_t head = atomic_load_explicit(&a->head, memory_order_relaxed);
	const size_t tail = atomic_load_explicit(&a->tail, memory_order_acquire);
	/* a follower that has fallen behind drops what will not fit */
	if (frames > RING_FRAMES - (head - tail))
	{
		frames = RING_FRAMES - (head - tail);
		atomic_fetch_add_explicit(&a->underruns, 1, memory_order_relaxed);
	}
	for (size_t n = 0; n < frames; n++)
		memcpy(a->ring + ((head + n) & RING_MASK) * ch, frames_in + n * ch, ch * sizeof(int16_t));
	atomic_store_explicit(&a->head, head + frames, memory_order_release);
}

size_t audio_pull(audio_t *a, int32_t *out, size_t frames)
{
	const size_t ch = (size_t)a->channels;
	const size_t head = atomic_load_explicit(&a->head, memory_order_acquire);
	const size_t tail = atomic_load_explicit(&a->tail, memory_order_relaxed);
	const double mark = (double)atomic_load_explicit(&a->target, memory_order_relaxed)
	                  + (double)a->block * a->device_rate / a->rate;
	size_t made = 0;
	if (!a->primed && (double)(head - tail) >= mark)
	{
		a->primed = true;
		a->fill = mark;
	}
	if (a->primed && a->rs)
	{
		const size_t taken = resample(a, tail, head, out, frames, follow_ratio(a, head - tail, mark), &made);
		atomic_store_explicit(&a->tail, tail + taken, memory_order_release);
		if (made < frames)
		{
			a->primed = false;
			atomic_fetch_add_explicit(&a->underruns, 1, memory_order_relaxed);
		}
	}
	memset(out + made * ch, 0, (frames - made) * ch * sizeof(int32_t));
	return made;
}

bool audio_pause(audio_t *a, bool paused)
{
	char text[256];
	PaError e = paNoError;
	if (paused && a->running)
	{
		atomic_store(&a->stopping, true);
		if ((e = Pa_StopStream(a->stream)) != paNoError && audio_debug)
			fprintf(stderr, "sound: %s (%s) did not stop: %s\n", a->device, a->driver, pa_error_text(e, text, sizeof(text)));
		a->running = false;
	}
	else if (!paused && !a->running)
	{
		atomic_store(&a->stopping, false);
		if ((e = Pa_StartStream(a->stream)) == paNoError)
			a->running = true;
		else if (audio_debug)
			fprintf(stderr, "sound: %s (%s) did not start its %s stream, so %s: %s\n", a->device, a->driver,
			        a->input ? "input" : "output", a->input ? "the machine hears nothing from it"
			        : a->follow ? "it plays nothing" : "the machine stops once its queue is full",
			        pa_error_text(e, text, sizeof(text)));
	}
	return e == paNoError;
}

void audio_set_rate(audio_t *a, uint32_t rate, size_t block)
{
	if (!a || rate == 0 || rate == a->rate_last)
		return;
	a->rate_last = rate;
	if (a->plain && !a->rs_made && !(a->rs_made = resampler_new(rate, a->device_rate, a->channels)))
	{
		fprintf(stderr, "no converter for %u Hz to %u Hz: the machine plays at the wrong pitch\n", rate, a->device_rate);
		return;
	}
	if (a->input)
	{
		/* the producer pulls: the ratio follows at once */
		a->rate = rate;
		a->block = block;
		a->rs->ratio = (double)rate / a->device_rate;
		src_set_ratio(a->rs->src, a->rs->ratio);
		return;
	}
	/* a change the callback has not reached yet is overtaken by this one, from its own place: two changes within
	 * the ring's few milliseconds leave the frames between them at the first's ratio */
	const uint32_t s = atomic_load_explicit(&a->rate_seq, memory_order_relaxed);
	atomic_store_explicit(&a->rate_seq, s + 1, memory_order_relaxed);
	std::atomic_thread_fence(std::memory_order_release);
	atomic_store_explicit(&a->rate_next, rate, memory_order_relaxed);
	atomic_store_explicit(&a->block_next, block, memory_order_relaxed);
	atomic_store_explicit(&a->rate_at, atomic_load_explicit(&a->head, memory_order_relaxed), memory_order_relaxed);
	atomic_store_explicit(&a->rate_seq, s + 2, memory_order_release);
}

void audio_state_text(const audio_t *a, char *out, size_t size)
{
	const size_t head = atomic_load_explicit(&a->head, memory_order_acquire), tail = atomic_load_explicit(&a->tail, memory_order_acquire);
	snprintf(out, size, "%s (%s) %s, its queue %zu frames of %zu, %zu taken, %u underruns", a->device, a->driver,
	         a->running ? "started" : "not started", head - tail, (size_t)atomic_load_explicit(&a->target, memory_order_relaxed),
	         tail, (unsigned)atomic_load_explicit(&a->underruns, memory_order_relaxed));
}

uint32_t audio_underruns(const audio_t *a)
{
	return atomic_load_explicit(&a->underruns, memory_order_relaxed);
}

double audio_latency(const audio_t *a)
{
	return (double)atomic_load_explicit(&a->target, memory_order_relaxed) / a->rate + a->stream_latency;
}

const char *audio_device_name(const audio_t *a)
{
	return a->device;
}
}
