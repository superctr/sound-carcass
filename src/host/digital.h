/* A machine's digital input as a receiver takes it: the signal on the cable at its own rate, the receiver's frames for
 * scemu_process at the machine's.
 *
 * A digital link is not resampled on its way.  Where the machine runs at the signal's rate (its own clock's, or one it
 * takes from the input, as the S-7xx while they sample) the frames pass as they come; where the receiver accepts a
 * rate that is not its clock's, the unit has a rate converter, and the device converts, with libsamplerate standing
 * in for the unit's own.  A host using the device declares the signal through it, never with scemu_set_digital_input.
 *
 * The device holds the signal a little ahead of the machine, its lead, primed with that much silence when the signal
 * starts, so that a writer keeping pace never runs it short: a frame written is heard `lead` frames of the machine's
 * later.  A writer keeps pace by writing a span's frames before the reads that hear them.  A read the device cannot
 * fill hands out what it has and then silence, and counts an underrun; the reads after it are silence until the device
 * holds its lead again, so the signal comes back as late as before.  Nothing is spliced into the signal itself.
 *
 * Threads: scemu_digital_in_signal, _write, _read, _locked, _way, _lead and _underruns on the one thread that runs
 * scemu_process, which they neither allocate on nor lock; scemu_digital_in_open and _close, which allocate and free,
 * on any thread while that one is not in the device.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef SCEMU_DIGITAL_H
#define SCEMU_DIGITAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "scemu/scemu.h"

namespace scemu::host
{

//! How the device hands a signal on: none (no signal, or one the receiver does not take).
#define SCEMU_DIGITAL_NONE 0
//! The machine runs at the signal's rate: its frames as they come.
#define SCEMU_DIGITAL_AS_IT_COMES 1
//! The receiver took a rate that is not the machine's: converted to the machine's.
#define SCEMU_DIGITAL_CONVERTED 2

//! The most frames one scemu_digital_in_read hands out.
#define SCEMU_DIGITAL_IN_READ_MAX 8192

typedef struct scemu_digital_in scemu_digital_in_t;

//! A receiver for one of the machine's digital inputs, with no signal yet; NULL where the pair is no digital input.
/*! Everything the device uses is made here: its queue (a second of a 96 kHz signal), its read buffer and its converter.
 *  The machine outlives the device. */
scemu_digital_in_t *scemu_digital_in_open(scemu_t *m, int pair);
//! The device freed; NULL is ignored.
void scemu_digital_in_close(scemu_digital_in_t *d);

//! The signal on the cable: its rate (0 for none) and its pre-emphasis flag, declared to the machine; the queue starts afresh.
/*! False where the receiver takes no such rate: the machine is then told there is none, the device is not locked and
 *  its reads are silence.  True for rate 0.  The way is decided by the machine's rate once it has taken the signal. */
bool scemu_digital_in_signal(scemu_digital_in_t *d, uint32_t rate, bool emphasis);
//! `count` frames of the signal at its own rate, interleaved stereo 24-bit words as scemu_process's: how many it took.
/*! Fewer where the queue is full.  With no signal the frames are taken and dropped. */
size_t scemu_digital_in_write(scemu_digital_in_t *d, const int32_t *frames, size_t count);
//! The pair's frames for the next scemu_process of `frames` frames, for its in[pair]; NULL is silence.
/*! Valid until the next read.  NULL with no signal, one the receiver does not take, while the device waits for its lead
 *  after an underrun, and for more than SCEMU_DIGITAL_IN_READ_MAX frames.  Cheap for one frame at a time: the converter
 *  makes as many frames ahead as the queue allows and hands them out.  A machine whose rate has stepped since the last
 *  read changes the way here: the converter starts over on the signal's frames not yet heard, the oldest of them
 *  dropped or silence put ahead of them so that the lead is the device's own again. */
const int32_t *scemu_digital_in_read(scemu_digital_in_t *d, size_t frames);
//! A signal declared and taken by the receiver, and the last read handed out the whole of it.
bool scemu_digital_in_locked(const scemu_digital_in_t *d);
//! SCEMU_DIGITAL_NONE, SCEMU_DIGITAL_AS_IT_COMES or SCEMU_DIGITAL_CONVERTED.
int scemu_digital_in_way(const scemu_digital_in_t *d);
//! The frames of the machine's the device holds of the signal now, written and not yet read: its lead once primed.
size_t scemu_digital_in_lead(const scemu_digital_in_t *d);
//! The most the device primes its lead to for this pair, whatever the signal and the machine's rate.
/*! A writer keeping pace finds `lead` no more than this after each read; frames it writes further ahead add to it. */
size_t scemu_digital_in_lead_max(const scemu_digital_in_t *d);
//! The reads the device could not fill since it was opened.
uint64_t scemu_digital_in_underruns(const scemu_digital_in_t *d);

//! What a digital output pair sends: the rate of its frames and its pre-emphasis flag; false for a pair that is not one.
/*! Its frames are scemu_process's for that pair, at the machine's rate (scemu_sample_rate): outputs are not converted. */
bool scemu_digital_out(const scemu_t *m, int pair, uint32_t *rate, bool *emphasis);

}

#endif
