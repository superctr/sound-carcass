/* The line outputs of Korg's M1 and 01/W families and the Wavestation A/D, word to jack with the volume fully up: one
 * converter (a PCM54 or PCM55) taking turns between four sample-and-holds, two second-order low-passes at 23 kHz an
 * output and the amplifier.  A hold follows its word for 6 us of a 32 us frame, with a time constant of 3.6 us on the
 * M1, 1.7 on the 01R/W and the 03R/W and 1.6 on the A/D, so a fifth, a thirtieth or a fortieth of the last word stays
 * in it: with the hold itself that is most of what the stage does, 5.6, 3.1 and 3.0 dB down at 12 kHz.
 *
 * Two samples a word (KORG_OUT_PHASES), at the frame's start and half a frame on: the signal at the jack to 31.25 kHz,
 * the hold's images above 15.6 kHz in it.  The four outputs take their turns of the converter 8 us apart, output 4
 * first: jacks 3, 2 and 1 are a quarter, a half and three quarters of a frame later than the latency.
 *
 * Not in the model, being the output mute's (periph/korg_mute): the coupling capacitors before and behind the muting
 * FET.  A board runs it between its words and the mute, at the stage's rate.  Linear.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef SCEMU_KORG_OUT_H
#define SCEMU_KORG_OUT_H

#include "analog/analog.h"

namespace scemu::analog
{

enum KorgOutMachine
{
	KORG_OUT_M1,
	KORG_OUT_01RW,
	KORG_OUT_WSAD,
	KORG_OUT_03RW,
	KORG_OUT_MACHINES
};

constexpr int KORG_OUT_CHANNELS = 4;
/* samples a word, the frame's start and half a frame on */
constexpr int KORG_OUT_PHASES = 2;

/* the model: a bank a jack whose outputs are the two phases, the states shared */
struct KorgOut
{
	Bank bank;

	void init(const Circuit *circuit, int variant);
	void reset() { bank.reset(); }
	/* four words in; out[phase * 4 + jack] */
	void run(const int32_t *words, int32_t *out);
};

/* the circuits, a family each, the words and jacks 1 to 4 */
extern const Circuit korg_out_circuits[KORG_OUT_MACHINES];

}

#endif
