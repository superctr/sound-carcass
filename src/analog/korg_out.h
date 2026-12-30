/* The line outputs of Korg's M1 and 01/W families and the Wavestation A/D, word to jack with the volume fully up: one
 * converter (a PCM54 or PCM55) taking turns between four sample-and-holds, two second-order low-passes at 23 kHz an
 * output and the amplifier.  A hold follows its word for 6 us of a 32 us frame, with a time constant of 3.6 us on the
 * M1, 1.7 on the 01R/W and 1.6 on the A/D, so a fifth, a thirtieth or a fortieth of the last word stays in it: with
 * the hold itself that is most of what the stage does, 5.6, 3.1 and 3.0 dB down at 12 kHz.
 *
 * Not in the model, being the output mute's (periph/korg_mute): the coupling capacitors before and behind the muting
 * FET.  A board runs it between its words and the mute.  Nor the order of the four turns: the outputs are read
 * together, where a machine has each 8 us behind the one before it.  Linear.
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
	KORG_OUT_MACHINES
};

constexpr int KORG_OUT_CHANNELS = 4;

/* linear circuits, a family each, the words and jacks 1 to 4: the model is a Linear */
extern const Circuit korg_out_circuits[KORG_OUT_MACHINES];

}

#endif
