/* scgui: PortAudio output and input through short ring buffers.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef SCGUI_AUDIO_H
#define SCGUI_AUDIO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct audio audio_t;

typedef struct audio_device_info
{
	int index;                /* what audio_open wants */
	char name[128];           /* "device (host API)" */
	bool is_default;          /* the default output */
	bool is_default_input;
	int outputs, inputs;      /* its channels each way */
} audio_device_info_t;

/* The host's output devices (two channels or more); returns how many fit.
 * Indices are stable as long as the same devices are attached.  audio_list_all
 * lists the inputs too: every device with two output channels or one input. */
int audio_list(audio_device_info_t *out, int max);
int audio_list_all(audio_device_info_t *out, int max);
/* The host's devices are counted afresh whenever no stream is open (JACK's
 * come and go, and the indices with them); between audio_hold and
 * audio_release the listing stands, so that an index found by name in it
 * opens that device. */
bool audio_hold(void);
void audio_release(void);

/* `rate` is the machine's and `want_rate` is what the device is asked for, 0
 * for the machine's own; a device that refuses it takes the machine's own rate
 * or one of its own instead.  Whatever it opens at, the output is converted to
 * it.  `device` is an index from audio_list or -1 for the host's default.
 * `block` is the device's buffer in frames; the producer keeps two blocks ahead
 * of it. */
audio_t *audio_open(uint32_t rate, uint32_t want_rate, int device, size_t block, char *err, size_t err_size);
/* The same with `channels` interleaved.  A `follow` stream is not the
 * producer's clock: it is pushed what the clock's stream is, and its rate is
 * bent by a fraction of a percent to keep its ring near its mark. */
audio_t *audio_open_channels(uint32_t rate, uint32_t want_rate, int device, size_t block, int channels, bool follow,
                                    char *err, size_t err_size);
/* An input of `channels` from `device` (-1 the host's default input), read
 * with audio_pull at the machine's `rate` and held at its mark as a follower. */
audio_t *audio_open_input(uint32_t rate, int device, size_t block, int channels, char *err, size_t err_size);
void audio_close(audio_t *a);

/* Frames the producer may write without blocking, keeping the queue near its
 * target depth. */
size_t audio_space(const audio_t *a);
void audio_push(audio_t *a, const int16_t *frames_in, size_t frames);
/* An input's next `frames` at the machine's rate, silence where it has
 * none yet (or ran dry); returns how many were the device's. */
size_t audio_pull(audio_t *a, int16_t *out, size_t frames);
void audio_pause(audio_t *a, bool paused);

uint32_t audio_underruns(const audio_t *a);
/* Seconds from the producer's push to the jack: the queue kept and the device's own. */
double audio_latency(const audio_t *a);
const char *audio_device_name(const audio_t *a);

#endif
