/* What a host adds to a machine's audio from beside it: the drive's sounds, a sample heard from the library.  One
 * voice plays 16-bit frames at their own rate into a pair's 24-bit words, and a player hands the audio thread a clip
 * from another thread without either waiting for the other.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef HOST_AUXMIX_H
#define HOST_AUXMIX_H

#include "host/atomic.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

namespace scemu::host
{

enum { AUXMIX_ONCE, AUXMIX_FORWARD, AUXMIX_ALTERNATE };

#define AUXMIX_WHOLE (1 << 30)                     /* a voice's level as it comes */
#define AUXMIX_GAIN(x) ((int32_t)((x) * 65536.0))  /* a 16-bit sample to a 24-bit word: 256 the same level */

/* 16-bit frames, one channel or two side by side, and the place played in them */
typedef struct auxmix_voice
{
	const int16_t *pcm;
	uint32_t frames, rate;
	uint8_t channels;
	uint8_t loop;                   /* AUXMIX_ONCE, or the loop gone round forward or back and forth */
	bool summed;                    /* a back and forth loop that goes back upside down about its turn */
	uint32_t loop_start, loop_end;  /* the loop's first frame and the one past its last */
	int64_t at;                     /* the place, 32.32 frames */
	int way;                        /* 1 forward, -1 back */
	int32_t level;                  /* AUXMIX_WHOLE as it comes */
	int32_t fall;                   /* off the level each frame made while it fades; zero held */
} auxmix_voice_t;

/* a voice at the start of `frames` frames */
void auxmix_voice_start(auxmix_voice_t *v, const int16_t *pcm, uint32_t frames, int channels, uint32_t rate);
/* the whole of it gone round */
void auxmix_voice_loop_all(auxmix_voice_t *v);
/* faded to nothing over `ms` from here */
void auxmix_voice_fade(auxmix_voice_t *v, double ms, uint32_t out_rate);
/* The voice added to `frames` stereo frames of 24-bit words at `out_rate`, through `gain` (AUXMIX_GAIN), linearly
 * interpolated and clipped at the word's full scale.  The frames made: fewer than asked once it has ended or faded
 * out, zero from then on. */
size_t auxmix_voice_add(auxmix_voice_t *v, int32_t *out, size_t frames, uint32_t out_rate, int32_t gain);

/* a clip for a player: its frames (malloc'd, the player's to free once offered) and how they are played */
typedef struct auxmix_clip
{
	int16_t *pcm;
	uint32_t frames, rate;
	int channels;
	int loop;
	bool summed;
	uint32_t loop_start, loop_end;
	struct auxmix_clip *next;
} auxmix_clip_t;

/* One clip at a time, offered by a control thread and played by the audio thread, which takes it, lets it go and
 * hands it back for freeing through atomics alone. */
typedef struct auxmix_player
{
	SCEMU_ATOMIC(uintptr_t) offered;       /* a clip the audio thread has not taken yet */
	SCEMU_ATOMIC(uintptr_t) spent;         /* the clips it is done with, a list */
	SCEMU_ATOMIC(bool) let_go;
	SCEMU_ATOMIC(bool) sounding;
	auxmix_clip_t *clip;            /* the audio thread's */
	auxmix_voice_t voice;
} auxmix_player_t;

/* the control thread's: a clip played from its start in place of the one playing (the player frees it); what plays
 * faded out, an offer not yet taken withdrawn; the clips done with freed (offer does it too); everything freed, with
 * the audio thread stopped */
void auxmix_player_offer(auxmix_player_t *p, auxmix_clip_t *clip);
void auxmix_player_let_go(auxmix_player_t *p);
void auxmix_player_reap(auxmix_player_t *p);
void auxmix_player_free(auxmix_player_t *p);
static inline bool auxmix_player_sounding(auxmix_player_t *p) { return atomic_load(&p->sounding); }
/* the audio thread's: what plays added to a pair's frames */
void auxmix_player_add(auxmix_player_t *p, int32_t *out, size_t frames, uint32_t out_rate, int32_t gain);

}

#endif
