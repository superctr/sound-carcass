/* The floppy drive's sounds (host/drive_sound.h).
 *
 * The motor: a start (with a disk, its first turn as the hub catches; without, the empty spin), then the spin
 * looped, then the end as it stops; a motor on for less than SPIN_DELAY_MS sounds nothing.  The head: a step on its
 * own plays the step sound; steps closer together than SEEK_MS play the seek sound nearest their pace, looped while
 * they keep coming and faded out when they stop.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "host/drive_sound.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SPIN_DELAY_MS 10
#define SEEK_MS 25.0
#define FADE_MS 4.0
#define LEVEL 0.5

namespace scemu::host
{

static const char *const FILES[DRIVE_SOUND_COUNT] = {
	"35_spin_start_loaded.wav", "35_spin_start_empty.wav", "35_spin_loaded.wav", "35_spin_empty.wav", "35_spin_end.wav",
	"35_step_1_1.wav", "35_seek_2ms.wav", "35_seek_6ms.wav", "35_seek_12ms.wav", "35_seek_20ms.wav",
};
static const double SEEK_PACE[4] = { 2, 6, 12, 20 };

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

/* a mono or stereo 16-bit PCM WAV, mixed down to mono */
static bool read_wav(const char *path, int16_t **pcm, uint32_t *len, uint32_t *rate)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return false;
	fseek(f, 0, SEEK_END);
	const long size = ftell(f);
	fseek(f, 0, SEEK_SET);
	uint8_t *d = size > 12 ? (uint8_t *)malloc((size_t)size) : NULL;
	const bool got = d && fread(d, 1, (size_t)size, f) == (size_t)size;
	fclose(f);
	if (!got || memcmp(d, "RIFF", 4) || memcmp(d + 8, "WAVE", 4))
	{
		free(d);
		return false;
	}
	int channels = 0, bits = 0;
	*rate = 0;
	for (size_t at = 12; at + 8 <= (size_t)size;)
	{
		const uint32_t n = le32(d + at + 4);
		const uint8_t *c = d + at + 8;
		if (at + 8 + n > (size_t)size)
			break;
		if (!memcmp(d + at, "fmt ", 4) && n >= 16)
		{
			channels = le16(c + 2);
			*rate = le32(c + 4);
			bits = le16(c + 14);
		}
		else if (!memcmp(d + at, "data", 4) && le16(d + 20) == 1 && bits == 16 && (channels == 1 || channels == 2))
		{
			*len = n / (2u * (uint32_t)channels);
			*pcm = (int16_t *)malloc((size_t)*len * sizeof(int16_t) + 1);
			for (uint32_t k = 0; *pcm && k < *len; k++)
			{
				int v = (int16_t)le16(c + 2 * (size_t)k * channels);
				if (channels == 2)
					v = (v + (int16_t)le16(c + 2 * (size_t)k * 2 + 2)) / 2;
				(*pcm)[k] = (int16_t)v;
			}
			free(d);
			return *pcm && *len && *rate;
		}
		at += 8 + n + (n & 1);
	}
	free(d);
	return false;
}

bool drive_sound_load(drive_sound_t *ds, const char *dir, char *why, size_t size)
{
	memset(ds, 0, sizeof(*ds));
	ds->spin = ds->head = -1;
	for (int k = 0; k < DRIVE_SOUND_COUNT; k++)
	{
		char path[2048], here[2048];
		snprintf(path, sizeof(path), "%s/floppy/%s", dir, FILES[k]);
		snprintf(here, sizeof(here), "%s/%s", dir, FILES[k]);
		if (!read_wav(path, &ds->pcm[k], &ds->len[k], &ds->rate[k]) && !read_wav(here, &ds->pcm[k], &ds->len[k], &ds->rate[k]))
		{
			snprintf(why, size, "no %s in %s or its floppy folder", FILES[k], dir);
			drive_sound_free(ds);
			return false;
		}
	}
	return true;
}

void drive_sound_free(drive_sound_t *ds)
{
	for (int k = 0; k < DRIVE_SOUND_COUNT; k++)
		free(ds->pcm[k]);
	memset(ds, 0, sizeof(*ds));
	ds->spin = ds->head = -1;
}

static double ms(uint64_t frames, uint32_t rate) { return (double)frames * 1000.0 / rate; }

static int seek_for(double pace)
{
	int best = 0;
	for (int k = 1; k < 4; k++)
		if ((pace - SEEK_PACE[k]) * (pace - SEEK_PACE[k]) < (pace - SEEK_PACE[best]) * (pace - SEEK_PACE[best]))
			best = k;
	return DRIVE_SOUND_SEEK_2 + best;
}

void drive_sound_event(drive_sound_t *ds, scemu_drive_event_t event, bool disk, uint32_t frame)
{
	if (ds->event_count < DRIVE_SOUND_EVENTS)
	{
		struct drive_sound_event lit = { event, disk, frame };
		ds->events[ds->event_count++] = lit;
	}
}

/* sound k from its start, the spins and the seeks gone round */
static void play(drive_sound_t *ds, auxmix_voice_t *v, int k)
{
	auxmix_voice_start(v, ds->pcm[k], ds->len[k], 1, ds->rate[k]);
	if (k == DRIVE_SOUND_SPIN_LOADED || k == DRIVE_SOUND_SPIN_EMPTY || k >= DRIVE_SOUND_SEEK_2)
		auxmix_voice_loop_all(v);
}

static void take(drive_sound_t *ds, const struct drive_sound_event *e, uint32_t rate)
{
	ds->disk = e->disk;
	if (e->event == SCEMU_DRIVE_MOTOR_ON && !ds->motor)
	{
		ds->motor = true;
		ds->motor_at = ds->pos;
	}
	else if (e->event == SCEMU_DRIVE_MOTOR_OFF && ds->motor)
	{
		ds->motor = false;
		if (ds->spin >= 0 && ds->spin != DRIVE_SOUND_END)
			play(ds, &ds->spin_voice, ds->spin = DRIVE_SOUND_END);
	}
	else if (e->event == SCEMU_DRIVE_STEP)
	{
		const double since = ds->stepped ? ms(ds->pos - ds->step_at, rate) : 1e9;
		ds->stepped = true;
		ds->step_at = ds->pos;
		ds->step_ms = since;
		const int k = since < SEEK_MS ? seek_for(since) : DRIVE_SOUND_STEP;
		if (k != ds->head || k == DRIVE_SOUND_STEP)
			play(ds, &ds->head_voice, ds->head = k);
		ds->head_voice.level = AUXMIX_WHOLE;
		ds->head_voice.fall = 0;
	}
}

/* the motor's sound is due: on, and nothing but its end sounding */
static bool spin_waits(const drive_sound_t *ds)
{
	return ds->motor && (ds->spin < 0 || ds->spin == DRIVE_SOUND_END);
}

/* a seek's sound still held: the steps may have stopped */
static bool seek_holds(const drive_sound_t *ds)
{
	return ds->head >= DRIVE_SOUND_SEEK_2 && !ds->head_voice.fall;
}

void drive_sound_mix(drive_sound_t *ds, int32_t *out, size_t frames, uint32_t rate)
{
	if (!ds->pcm[0] || !rate)
	{
		ds->event_count = 0;
		return;
	}
	const uint64_t spin_delay = ((uint64_t)SPIN_DELAY_MS * rate + 999) / 1000;
	const int32_t gain = AUXMIX_GAIN(LEVEL * 256);
	int next = 0;
	for (size_t n = 0; n < frames;)
	{
		while (next < ds->event_count && ds->events[next].frame <= n)
			take(ds, &ds->events[next++], rate);
		/* the frames until an event, the motor's sound or a seek's end */
		size_t run = frames - n;
		if (next < ds->event_count && ds->events[next].frame - n < run)
			run = ds->events[next].frame - n;
		if (spin_waits(ds))
		{
			const uint64_t due = ds->motor_at + spin_delay;
			if (due <= ds->pos)
				play(ds, &ds->spin_voice, ds->spin = ds->disk ? DRIVE_SOUND_START_LOADED : DRIVE_SOUND_START_EMPTY);
			else if (due - ds->pos < run)
				run = (size_t)(due - ds->pos);
		}
		if (seek_holds(ds))
		{
			const uint64_t due = ds->step_at + (uint64_t)(2 * ds->step_ms * rate / 1000.0) + 1;
			if (due <= ds->pos)
				auxmix_voice_fade(&ds->head_voice, FADE_MS, rate);
			else if (due - ds->pos < run)
				run = (size_t)(due - ds->pos);
		}
		for (size_t done = 0; ds->spin >= 0 && done < run;)
		{
			const size_t made = auxmix_voice_add(&ds->spin_voice, out + 2 * (n + done), run - done, rate, gain);
			if (made == run - done)
				break;
			done += made;
			/* a start goes on as the spin, the end as nothing */
			if (ds->spin == DRIVE_SOUND_END)
				ds->spin = -1;
			else
				play(ds, &ds->spin_voice, ds->spin = ds->spin == DRIVE_SOUND_START_LOADED || ds->disk ? DRIVE_SOUND_SPIN_LOADED
				                                                                                       : DRIVE_SOUND_SPIN_EMPTY);
		}
		if (ds->head >= 0 && auxmix_voice_add(&ds->head_voice, out + 2 * n, run, rate, gain) < run)
			ds->head = -1;
		n += run;
		ds->pos += run;
	}
	while (next < ds->event_count)
		take(ds, &ds->events[next++], rate);
	ds->event_count = 0;
}
}
