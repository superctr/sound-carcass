/* scgui: PortAudio output and input.  The emulation runs on its
 * own thread and fills a single-producer ring two device blocks deep; PortAudio's
 * callback drains it, through libsamplerate when the device is not running
 * at the machine's rate.  A second output device, and an input, keep clocks of
 * their own: their rates are bent a little to hold their rings' fill.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#define _POSIX_C_SOURCE 200809L
#include <portaudio.h>
#include <samplerate.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "scgui/audio.h"

#define RING_FRAMES 32768u          /* power of two */
#define RING_MASK (RING_FRAMES - 1u)
#define MAX_CHANNELS 64

/* The callback converts in the host's real-time thread, so the medium sinc
 * rather than the best one; its stopband is already under the 16 bits the
 * device takes, at a fraction of the cost. */
#define CONVERTER SRC_SINC_MEDIUM_QUALITY
#define CONVERT_MAX_OUT (RING_FRAMES / 2)   /* device frames one callback may ask for */
#define CONVERT_SPARE 16                    /* frames beyond the ratio's share, for the filter */
/* A stream on a clock of its own (a second sound card, an input) is held at its fill by bending its rate: at most
 * FOLLOW_BEND of it either way, the fill followed over some tens of callbacks. */
#define FOLLOW_BEND 0.002
#define FOLLOW_SMOOTH 0.05

typedef struct resampler
{
	SRC_STATE *src;
	int channels;
	double ratio;                   /* frames out per frame in */
	float *in, *out;                /* interleaved, staged for src_process */
	size_t in_cap, out_cap;
} resampler_t;

struct audio
{
	PaStream *stream;
	int16_t *ring;                  /* the machine's frames to an output, the device's from an input */
	int channels;
	bool input;
	bool follow;                    /* an output not the machine's clock: its rate bent to keep its fill */
	_Atomic size_t target;          /* two callbacks' worth: what was asked for, or what the host actually takes */
	size_t block;
	uint32_t rate, device_rate;
	_Atomic size_t head;            /* frames written */
	_Atomic size_t tail;            /* frames read */
	_Atomic uint32_t underruns;
	bool running;
	char driver[64], device[128];
	double stream_latency;
	resampler_t *rs;
	double fill;                    /* a follower's fill, smoothed */
	bool primed;                    /* an input: filled to its mark since it last ran dry */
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
	resampler_t *rs = calloc(1, sizeof(*rs));
	if (!rs)
		return NULL;
	int error = 0;
	rs->channels = channels;
	rs->src = src_new(CONVERTER, channels, &error);
	rs->ratio = (double)out_rate / in_rate;
	rs->out_cap = CONVERT_MAX_OUT;
	rs->in_cap = (size_t)((double)rs->out_cap / (rs->ratio * (1.0 - 2 * FOLLOW_BEND))) + CONVERT_SPARE;
	rs->in = malloc(rs->in_cap * (size_t)channels * sizeof(float));
	rs->out = malloc(rs->out_cap * (size_t)channels * sizeof(float));
	if (!rs->src || !rs->in || !rs->out || src_set_ratio(rs->src, rs->ratio) != 0)
	{
		resampler_free(rs);
		return NULL;
	}
	return rs;
}

/* Takes ring frames from `tail` (not past `head`), makes at most `want` frames
 * at `ratio`; returns how many ring frames it took and how many it made. */
static size_t resample(resampler_t *rs, const int16_t *ring, size_t tail, size_t head, int16_t *out, size_t want,
                       double ratio, size_t *made)
{
	SRC_DATA data;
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
		const int16_t *from = ring + ((tail + n) & RING_MASK) * (size_t)ch;
		for (int c = 0; c < ch; c++)
			rs->in[n * (size_t)ch + (size_t)c] = from[c] * (1.0f / 32768);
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
	src_float_to_short_array(rs->out, out, (int)data.output_frames_gen * ch);
	*made = (size_t)data.output_frames_gen;
	return (size_t)data.input_frames_used;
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

static int audio_callback(const void *input, void *output, unsigned long frames, const PaStreamCallbackTimeInfo *time,
                          PaStreamCallbackFlags flags, void *user)
{
	audio_t *a = user;
	size_t want = frames;
	size_t head = atomic_load_explicit(&a->head, memory_order_acquire);
	size_t tail = atomic_load_explicit(&a->tail, memory_order_relaxed);
	int16_t *out = output;
	const size_t ch = (size_t)a->channels;
	size_t made, taken;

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
		taken = resample(a->rs, a->ring, tail, head, out, want, ratio, &made);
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
	audio_t *a = user;
	const size_t head = atomic_load_explicit(&a->head, memory_order_relaxed);
	const size_t tail = atomic_load_explicit(&a->tail, memory_order_acquire);
	const size_t ch = (size_t)a->channels;
	const int16_t *in = input;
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
		int16_t *to = a->ring + ((head + i) & RING_MASK) * ch;
		if (in)
			memcpy(to, in + i * ch, ch * sizeof(int16_t));
		else
			memset(to, 0, ch * sizeof(int16_t));
	}
	atomic_store_explicit(&a->head, head + n, memory_order_release);
	return paContinue;
}

/* ---------------------------------------------------------------- devices */

/* PortAudio's JACK host opens a client whenever it starts up, and PipeWire's JACK locks the graph's quantum to
 * whatever it is while that client is in it, often another program's long one, which a stream opened for a
 * short latency cannot keep up with.  The lock is lifted unless the user's environment says otherwise. */
static PaError pa_start(void)
{
	setenv("PIPEWIRE_PROPS", "{ node.lock-quantum = false }", 0);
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

static audio_t *open_stream(uint32_t rate, uint32_t want_rate, int device, size_t block, int channels, bool input,
                                   bool follow, char *err, size_t err_size)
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

	audio_t *a = calloc(1, sizeof(*a));
	if (!a)
	{
		snprintf(err, err_size, "out of memory");
		Pa_Terminate();
		return NULL;
	}
	a->ring = calloc((size_t)RING_FRAMES * (size_t)channels, sizeof(int16_t));
	if (!a->ring)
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
	PaStreamParameters p;
	memset(&p, 0, sizeof(p));
	p.device = device;
	p.channelCount = channels;
	p.sampleFormat = paInt16;
	p.suggestedLatency = 2.0 * block / rate;
	const double low = input ? info->defaultLowInputLatency : info->defaultLowOutputLatency;
	if (p.suggestedLatency < low)
		p.suggestedLatency = low;

	double device_rate = want_rate ? want_rate : rate;
	if (!try_rate(&p, input, device_rate))
	{
		/* not that rate, then: the machine's own next, so that nothing is
		 * converted when the device happens to take it, then the usual ones */
		static const double candidates[] = { 0, 48000, 44100, 96000, 88200, 32000, 22050 };
		device_rate = try_rate(&p, input, rate) ? rate : 0;
		for (size_t n = 0; n < sizeof(candidates) / sizeof(candidates[0]) && device_rate == 0; n++)
		{
			double r = n == 0 ? info->defaultSampleRate : candidates[n];
			if (r > 0 && try_rate(&p, input, r))
				device_rate = r;
		}
		if (device_rate == 0)
		{
			snprintf(err, err_size, "%s: no usable sample rate", info->name);
			goto fail;
		}
	}
	a->device_rate = (uint32_t)device_rate;
	/* a follower converts whatever the rates, so that its rate can bend; an input from the device's rate to the machine's */
	if (a->device_rate != rate || a->follow)
	{
		a->rs = input ? resampler_new(a->device_rate, rate, channels) : resampler_new(rate, a->device_rate, channels);
		if (!a->rs)
		{
			snprintf(err, err_size, "out of memory");
			goto fail;
		}
	}

	/* The host sizes the callback from the latency asked for: its own period,
	 * not pieces of one, so a callback's take is what the ring must hold. */
	e = Pa_OpenStream(&a->stream, input ? &p : NULL, input ? NULL : &p, device_rate, paFramesPerBufferUnspecified,
	                  paClipOff | paDitherOff, input ? input_callback : audio_callback, a);
	if (e != paNoError)
	{
		snprintf(err, err_size, "%s: %s", info->name, Pa_GetErrorText(e));
		goto fail;
	}
	const PaStreamInfo *si = Pa_GetStreamInfo(a->stream);
	a->stream_latency = si ? input ? si->inputLatency : si->outputLatency : 0;
	const PaHostApiInfo *h = Pa_GetHostApiInfo(info->hostApi);
	snprintf(a->driver, sizeof(a->driver), "%s", h ? h->name : "?");
	snprintf(a->device, sizeof(a->device), "%s", info->name);
	return a;   /* left stopped; the caller starts it once the queue has filled */

fail:
	resampler_free(a->rs);
	free(a->ring);
	free(a);
	Pa_Terminate();
	return NULL;
}

audio_t *audio_open(uint32_t rate, uint32_t want_rate, int device, size_t block, char *err, size_t err_size)
{
	return open_stream(rate, want_rate, device, block, 2, false, false, err, err_size);
}

audio_t *audio_open_channels(uint32_t rate, uint32_t want_rate, int device, size_t block, int channels, bool follow,
                                    char *err, size_t err_size)
{
	return open_stream(rate, want_rate, device, block, channels, false, follow, err, err_size);
}

audio_t *audio_open_input(uint32_t rate, int device, size_t block, int channels, char *err, size_t err_size)
{
	return open_stream(rate, 0, device, block, channels, true, true, err, err_size);
}

void audio_close(audio_t *a)
{
	if (!a)
		return;
	if (a->running)
		Pa_AbortStream(a->stream);
	Pa_CloseStream(a->stream);
	Pa_Terminate();
	resampler_free(a->rs);
	free(a->ring);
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

size_t audio_pull(audio_t *a, int16_t *out, size_t frames)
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
		const size_t taken = resample(a->rs, a->ring, tail, head, out, frames, follow_ratio(a, head - tail, mark), &made);
		atomic_store_explicit(&a->tail, tail + taken, memory_order_release);
		if (made < frames)
		{
			a->primed = false;
			atomic_fetch_add_explicit(&a->underruns, 1, memory_order_relaxed);
		}
	}
	memset(out + made * ch, 0, (frames - made) * ch * sizeof(int16_t));
	return made;
}

void audio_pause(audio_t *a, bool paused)
{
	if (paused && a->running)
	{
		Pa_StopStream(a->stream);
		a->running = false;
	}
	else if (!paused && !a->running)
	{
		if (Pa_StartStream(a->stream) == paNoError)
			a->running = true;
	}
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
