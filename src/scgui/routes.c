/* scgui's audio routing (routes.h).
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <string.h>
#include "scgui/routes.h"

/* a device's channels one way, from the listing; the defaults by their flags, and a device not listed as two */
static int channels_of(int device, bool input, const audio_device_info_t *devices, int count)
{
	for (int i = 0; i < count; i++)
	{
		const audio_device_info_t *d = &devices[i];
		if (device == ROUTE_DEFAULT ? (input ? d->is_default_input : d->is_default) : d->index == device)
			return input ? d->inputs : d->outputs;
	}
	return 2;
}

/* the stream for `device`, opened for `need` channels at least; a new one at the end */
static int stream_for(int *streams, int *dev, int *channels, int device, int need)
{
	int s = 0;
	while (s < *streams && dev[s] != device)
		s++;
	if (s == *streams)
	{
		dev[s] = device;
		channels[s] = 0;
		(*streams)++;
	}
	if (channels[s] < need)
		channels[s] = need;
	return s;
}

void routes_plan(routes_t *r, const route_want_t *out, int out_count, const route_want_t *in, int in_count, int clock_device,
                 const audio_device_info_t *devices, int device_count)
{
	memset(r, 0, sizeof(*r));
	r->out_count = out_count > SCEMU_MAX_OUTPUTS ? SCEMU_MAX_OUTPUTS : out_count;
	r->in_count = in_count > SCEMU_MAX_INPUTS ? SCEMU_MAX_INPUTS : in_count;
	for (int p = 0; p < r->out_count; p++)
	{
		route_pair_t *rp = &r->out[p];
		rp->stream = -1;
		if (out[p].device == ROUTE_OFF)
			continue;
		const int have = channels_of(out[p].device, false, devices, device_count);
		int ch = out[p].channel < 0 ? 0 : out[p].channel;
		if (ch + 2 > have || ch + 2 > ROUTES_MAX_CHANNELS)
		{
			rp->moved = ch != 0;
			ch = 0;
		}
		rp->channel = ch;
		rp->stream = stream_for(&r->out_streams, r->out_device, r->out_channels, out[p].device, ch + 2);
	}
	if (!r->out_streams)
		stream_for(&r->out_streams, r->out_device, r->out_channels, clock_device, 2);
	/* the clock's device first, where a pair plays on it */
	for (int s = 1; s < r->out_streams; s++)
		if (r->out_device[s] == clock_device)
		{
			const int dev = r->out_device[s], ch = r->out_channels[s];
			r->out_device[s] = r->out_device[0];
			r->out_channels[s] = r->out_channels[0];
			r->out_device[0] = dev;
			r->out_channels[0] = ch;
			for (int p = 0; p < r->out_count; p++)
				if (r->out[p].stream == s || r->out[p].stream == 0)
					r->out[p].stream = r->out[p].stream == s ? 0 : s;
		}
	for (int p = 0; p < r->in_count; p++)
	{
		route_pair_t *rp = &r->in[p];
		rp->stream = -1;
		if (in[p].device == ROUTE_OFF)
			continue;
		const int have = channels_of(in[p].device, true, devices, device_count);
		if (have < 1)
			continue;
		int ch = in[p].channel < 0 ? 0 : in[p].channel;
		if (ch >= have || ch + 1 > ROUTES_MAX_CHANNELS)
		{
			rp->moved = ch != 0;
			ch = 0;
		}
		rp->channel = ch;
		rp->mono = ch + 2 > have || ch + 2 > ROUTES_MAX_CHANNELS;
		rp->stream = stream_for(&r->in_streams, r->in_device, r->in_channels, in[p].device, ch + (rp->mono ? 1 : 2));
	}
}

static int16_t clip16(int64_t v)
{
	return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
}

void routes_mix(const routes_t *r, int32_t *const pairs[SCEMU_MAX_OUTPUTS], size_t frames, int64_t gain,
                int16_t *const streams[SCEMU_MAX_OUTPUTS])
{
	for (int s = 0; s < r->out_streams; s++)
	{
		const int ch = r->out_channels[s];
		int16_t *to = streams[s];
		int on[SCEMU_MAX_OUTPUTS], count = 0;
		for (int p = 0; p < r->out_count; p++)
			if (r->out[p].stream == s && pairs[p])
				on[count++] = p;
		memset(to, 0, frames * (size_t)ch * sizeof(int16_t));
		if (count == 1)
		{
			/* one pair alone: its words scaled as they are */
			const int32_t *from = pairs[on[0]];
			int16_t *at = to + r->out[on[0]].channel;
			for (size_t n = 0; n < frames; n++, at += ch)
			{
				at[0] = clip16(((int64_t)from[2 * n] * gain) >> 24);
				at[1] = clip16(((int64_t)from[2 * n + 1] * gain) >> 24);
			}
			continue;
		}
		if (!count)
			continue;
		int64_t sum[ROUTES_MAX_CHANNELS];
		bool used[ROUTES_MAX_CHANNELS] = { false };
		for (int i = 0; i < count; i++)
			used[r->out[on[i]].channel] = used[r->out[on[i]].channel + 1] = true;
		for (size_t n = 0; n < frames; n++)
		{
			memset(sum, 0, (size_t)ch * sizeof(sum[0]));
			for (int i = 0; i < count; i++)
			{
				const int c = r->out[on[i]].channel;
				sum[c] += pairs[on[i]][2 * n];
				sum[c + 1] += pairs[on[i]][2 * n + 1];
			}
			for (int c = 0; c < ch; c++)
				if (used[c])
					to[n * (size_t)ch + (size_t)c] = clip16((sum[c] * gain) >> 24);
		}
	}
}

void routes_split(const routes_t *r, const int16_t *const streams[SCEMU_MAX_INPUTS], size_t frames,
                  int32_t *const pairs[SCEMU_MAX_INPUTS], const int32_t *in[SCEMU_MAX_INPUTS])
{
	for (int p = 0; p < SCEMU_MAX_INPUTS; p++)
		in[p] = NULL;
	for (int p = 0; p < r->in_count; p++)
	{
		const route_pair_t *rp = &r->in[p];
		if (rp->stream < 0 || !streams[rp->stream])
			continue;
		const int ch = r->in_channels[rp->stream];
		const int16_t *from = streams[rp->stream] + rp->channel;
		const int right = rp->mono ? 0 : 1;
		for (size_t n = 0; n < frames; n++, from += ch)
		{
			pairs[p][2 * n] = (int32_t)from[0] * 256;
			pairs[p][2 * n + 1] = (int32_t)from[right] * 256;
		}
		in[p] = pairs[p];
	}
}
