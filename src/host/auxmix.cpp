/* A host's own sounds beside the machine's (host/auxmix.h).
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "host/auxmix.h"

#include <stdlib.h>
#include <string.h>

#define FADE_MS 8.0

namespace scemu::host
{

void auxmix_voice_start(auxmix_voice_t *v, const int16_t *pcm, uint32_t frames, int channels, uint32_t rate)
{
	memset(v, 0, sizeof(*v));
	v->pcm = pcm;
	v->frames = frames;
	v->channels = (uint8_t)(channels > 1 ? 2 : 1);
	v->rate = rate;
	v->way = 1;
	v->level = AUXMIX_WHOLE;
}

void auxmix_voice_loop_all(auxmix_voice_t *v)
{
	v->loop = AUXMIX_FORWARD;
	v->loop_start = 0;
	v->loop_end = v->frames;
}

void auxmix_voice_fade(auxmix_voice_t *v, double ms, uint32_t out_rate)
{
	const double frames = ms * out_rate / 1000.0;
	v->fall = frames > 1 ? (int32_t)(AUXMIX_WHOLE / frames) + 1 : AUXMIX_WHOLE;
}

size_t auxmix_voice_add(auxmix_voice_t *v, int32_t *out, size_t frames, uint32_t out_rate, int32_t gain)
{
	if (!v->pcm || !v->frames || !out_rate || v->level <= 0)
		return 0;
	const int64_t step = (int64_t)(((uint64_t)v->rate << 32) / out_rate);
	const int64_t first = (int64_t)v->loop_start << 32, turn = (int64_t)(v->loop_end - 1) << 32;
	const int64_t past = (int64_t)v->loop_end << 32;
	const unsigned wide = v->channels;
	const int16_t *const pcm = v->pcm;
	const int16_t *const about = v->summed ? pcm + (size_t)(v->loop_end - 1) * wide : NULL;
	int64_t g = ((int64_t)v->level * gain) >> 30;
	size_t n = 0;
	for (; n < frames; n++)
	{
		if (v->fall)
		{
			if ((v->level -= v->fall) <= 0)
				break;
			g = ((int64_t)v->level * gain) >> 30;
		}
		const uint32_t i = (uint32_t)(v->at >> 32);
		if (i >= v->frames)
		{
			v->level = 0;
			break;
		}
		/* the frame after, the loop's first where the loop turns back to it */
		const uint32_t j = v->loop == AUXMIX_FORWARD && i + 1 >= v->loop_end ? v->loop_start : i + 1 < v->frames ? i + 1 : i;
		const int64_t t = (int64_t)(((uint64_t)v->at & 0xffffffffu) >> 17);
		for (unsigned ch = 0; ch < 2; ch++)
		{
			const unsigned from = ch < wide ? ch : 0;
			const int64_t a = pcm[(size_t)i * wide + from], b = pcm[(size_t)j * wide + from];
			int64_t s = a * 32768 + (b - a) * t;
			if (about && v->way < 0)
				s = 2 * (int64_t)about[from] * 32768 - s;
			const int64_t w = out[2 * n + ch] + ((s * g) >> 31);
			out[2 * n + ch] = (int32_t)(w > 0x7fffff ? 0x7fffff : w < -0x800000 ? -0x800000 : w);
		}
		v->at += v->way > 0 ? step : -step;
		if (v->loop == AUXMIX_FORWARD && v->at >= past)
			v->at -= past - first;
		else if (v->loop == AUXMIX_ALTERNATE && v->way > 0 && v->at >= turn)
		{
			v->at = 2 * turn - v->at;
			v->way = -1;
		}
		else if (v->loop == AUXMIX_ALTERNATE && v->way < 0 && v->at <= first)
		{
			v->at = 2 * first - v->at;
			v->way = 1;
		}
		if (v->at < 0)
			v->at = 0;
	}
	return n;
}

static void clip_free(auxmix_clip_t *c)
{
	while (c)
	{
		auxmix_clip_t *next = c->next;
		free(c->pcm);
		free(c);
		c = next;
	}
}

void auxmix_player_reap(auxmix_player_t *p)
{
	clip_free((auxmix_clip_t *)atomic_exchange(&p->spent, (uintptr_t)0));
}

void auxmix_player_offer(auxmix_player_t *p, auxmix_clip_t *clip)
{
	auxmix_player_reap(p);
	clip->next = NULL;
	atomic_store(&p->let_go, false);
	clip_free((auxmix_clip_t *)atomic_exchange(&p->offered, (uintptr_t)clip));
	atomic_store(&p->sounding, true);
}

void auxmix_player_let_go(auxmix_player_t *p)
{
	clip_free((auxmix_clip_t *)atomic_exchange(&p->offered, (uintptr_t)0));
	atomic_store(&p->let_go, true);
}

void auxmix_player_free(auxmix_player_t *p)
{
	clip_free((auxmix_clip_t *)atomic_exchange(&p->offered, (uintptr_t)0));
	auxmix_player_reap(p);
	clip_free(p->clip);
	p->clip = NULL;
	memset(&p->voice, 0, sizeof(p->voice));
	atomic_store(&p->sounding, false);
}

/* the clip done with onto the list the control thread frees */
static void spend(auxmix_player_t *p)
{
	auxmix_clip_t *c = p->clip;
	p->clip = NULL;
	p->voice.pcm = NULL;
	if (!c)
		return;
	uintptr_t head = atomic_load(&p->spent);
	do
		c->next = (auxmix_clip_t *)head;
	while (!atomic_compare_exchange_weak(&p->spent, &head, (uintptr_t)c));
}

void auxmix_player_add(auxmix_player_t *p, int32_t *out, size_t frames, uint32_t out_rate, int32_t gain)
{
	if (!atomic_load(&p->sounding))
		return;
	auxmix_clip_t *c = (auxmix_clip_t *)atomic_exchange(&p->offered, (uintptr_t)0);
	if (c)
	{
		spend(p);
		p->clip = c;
		auxmix_voice_start(&p->voice, c->pcm, c->frames, c->channels, c->rate);
		p->voice.loop = (uint8_t)c->loop;
		p->voice.summed = c->summed;
		p->voice.loop_start = c->loop_start;
		p->voice.loop_end = c->loop_end;
	}
	if (p->clip && atomic_load(&p->let_go) && !p->voice.fall)
		auxmix_voice_fade(&p->voice, FADE_MS, out_rate);
	if (p->clip && auxmix_voice_add(&p->voice, out, frames, out_rate, gain) == frames)
		return;
	spend(p);
	atomic_store(&p->sounding, false);
	if (atomic_load(&p->offered))
		atomic_store(&p->sounding, true);
}
}
