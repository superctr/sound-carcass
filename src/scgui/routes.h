/* scgui's audio routing: each of the machine's output pairs to a channel pair of a host device, several to one
 * device either summed on the same channels (a stereo mix) or a pair of channels each, and each input pair from a
 * channel pair of a host input device.  The plan is made once from the profile's wishes and the devices' channel
 * counts; mixing and splitting are plain loops over the blocks the machine thread renders.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef SCGUI_ROUTES_H
#define SCGUI_ROUTES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "scemu/scemu.h"
#include "scgui/audio.h"

#define ROUTE_OFF (-2)             /* a pair not played, or not heard */
#define ROUTE_DEFAULT (-1)         /* the host's default device */
#define ROUTES_MAX_CHANNELS 64

namespace scemu::scgui
{

/* what a pair asks for: a device by its index (or ROUTE_DEFAULT, ROUTE_OFF) and the first of its two channels, from 0 */
typedef struct route_want
{
	int device;
	int channel;
} route_want_t;

/* where a pair went: its stream (-1 none) and first channel there; `moved` when the device has too few channels for
 * the one asked, so channels 1-2 were taken instead (an input from a one-channel device takes it on both sides) */
typedef struct route_pair
{
	int stream;
	int channel;
	bool mono;
	bool moved;
} route_pair_t;

typedef struct routes
{
	int out_streams;                              /* the first is the machine's clock */
	int out_device[SCEMU_MAX_OUTPUTS];
	int out_channels[SCEMU_MAX_OUTPUTS];
	route_pair_t out[SCEMU_MAX_OUTPUTS];
	int out_count;
	int in_streams;
	int in_device[SCEMU_MAX_INPUTS];
	int in_channels[SCEMU_MAX_INPUTS];
	route_pair_t in[SCEMU_MAX_INPUTS];
	int in_count;
} routes_t;

/* The plan: the outputs' devices in the order the pairs first name them, each opened with as many channels as its
 * highest pair needs, but `clock_device` (the settings' sound card) first where a pair plays on it: the first stream
 * is the machine's clock.  With every output off, one stream of two channels on `clock_device` all the same.
 * `devices` gives the channel counts (audio_list_all's), the default ones by their flags. */
void routes_plan(routes_t *r, const route_want_t *out, int out_count, const route_want_t *in, int in_count, int clock_device,
                 const audio_device_info_t *devices, int device_count);

/* The output pairs' 24-bit words (NULL a silent pair) summed onto their streams' channels, through `gain` (65536 the
 * whole), as 16-bit samples, `frames` of each stream's channels interleaved. */
void routes_mix(const routes_t *r, int32_t *const pairs[SCEMU_MAX_OUTPUTS], size_t frames, int64_t gain,
                int16_t *const streams[SCEMU_MAX_OUTPUTS]);

/* The input streams' 24-bit words (interleaved, as many channels as each was opened with) to the input pairs; a pair
 * with no stream gets NULL in `in`. */
void routes_split(const routes_t *r, const int32_t *const streams[SCEMU_MAX_INPUTS], size_t frames,
                  int32_t *const pairs[SCEMU_MAX_INPUTS], const int32_t *in[SCEMU_MAX_INPUTS]);

}

#endif
