/* An S-760's samples through its Remote Mode, the library's SCSI host the initiator: a sample's record and its wave
 * segments RECEIVEd from the unit at its number, or SENT to it there, whole and as they are.  The unit must be in
 * Remote Mode already (the DT1 that puts it there is the caller's); the machine runs through `run` meanwhile, a step
 * at a time.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef HOST_REMOTE_MODE_H
#define HOST_REMOTE_MODE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "scemu/scemu.h"

namespace scemu::host
{

#define SCREMOTE_SAMPLES 512u
#define SCREMOTE_RECORD 48u
#define SCREMOTE_SEGMENT 9216u
/* the record's Segment Length, little-endian: the segments that follow it */
#define SCREMOTE_LENGTH_AT 0x2a

/* a sample as the unit gives it: its record (Segment Top zero, its points from its first word) and its segments, words
 * low byte first */
typedef struct scremote_sample
{
	uint8_t record[SCREMOTE_RECORD];
	uint32_t segments;
	uint8_t *wave;
} scremote_sample_t;

/* `run` runs the machine on a little and returns false to give up; `progress` (may be NULL) hears the segments done of
 * the total.  `target` is the unit's SCSI ID, -1 for its factory 7.  The host is put at the highest free ID where it
 * has none. */
typedef struct scremote_job
{
	scemu_t *m;
	int target;
	bool (*run)(void *user);
	void (*progress)(void *user, uint32_t done, uint32_t total);
	void *user;
	uint32_t max_runs;
} scremote_job_t;

/* the sample at `number` (0-511) read: out->wave malloc'd, scremote_free's; false with why */
bool scremote_receive(const scremote_job_t *job, unsigned number, scremote_sample_t *out, char *err, size_t err_size);
/* a sample written at `number`: its record and record[+2A] segments; the unit deletes the old one first */
bool scremote_send(const scremote_job_t *job, unsigned number, const scremote_sample_t *in, char *err, size_t err_size);
uint32_t scremote_record_segments(const uint8_t record[SCREMOTE_RECORD]);
void scremote_free(scremote_sample_t *s);

}

#endif
