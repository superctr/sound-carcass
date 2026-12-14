/* The analog inputs of the S-7xx samplers, INPUT jack to the A/D's words, at every rate their boards run at:
 *   S-770, S-750, DJ-70  the jack board's phone stage (SENS at its least gain), REC LEVEL at its top, a x2 stage with
 *                        a slight treble lift, the 4502-066A/066B LC low-pass pair (one ladder in two cans, the same
 *                        at every rate) and an inverting x2.6 stage into the AK9201, which samples it
 *   S-760                a follower, REC LEVEL at its top and a x19 stage into the CS5339, whose own filter is flat
 *                        in band
 * Each is unity at 1 kHz with the circuit's sign (the S-770's inverts, the A/D's coding taken as positive); the real
 * gain is the volts constant, the jack's volts peak for a full-scale A/D word.  Linear: where a stage before the A/D
 * clips, the model does not; the A/D's own clip is the board's.  The SP-700 has no analog input.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef SCEMU_S7_IN_H
#define SCEMU_S7_IN_H

#include "analog/analog.h"

namespace scemu::analog
{

//! The S-770's (and S-750's) input pair to the A/D's pair: 44.1 kHz first, then 48 and 32 kHz; the model a Linear.
extern const Circuit s7_in_s770_circuit;
//! The DJ-70's input pair to the A/D's pair at 44.1 kHz: the S-770's circuit; the model a Linear.
extern const Circuit s7_in_dj70_circuit;
//! The S-760's input pair to the A/D's pair: 44.1 kHz first, then 48 and 32 kHz; the model a Linear.
extern const Circuit s7_in_s760_circuit;

}

#endif
