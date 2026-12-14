/* The floppy drive's sounds for scgui: MAME's 3.5-inch samples (a folder's floppy/35_*.wav) played as the machine's
 * drive runs its motor and steps its head, mixed into the main output.  MAME's samples folder or its floppy folder.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef HOST_DRIVE_SOUND_H
#define HOST_DRIVE_SOUND_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "host/auxmix.h"
#include "scemu/scemu.h"

namespace scemu::host
{

enum
{
	DRIVE_SOUND_START_LOADED,
	DRIVE_SOUND_START_EMPTY,
	DRIVE_SOUND_SPIN_LOADED,
	DRIVE_SOUND_SPIN_EMPTY,
	DRIVE_SOUND_END,
	DRIVE_SOUND_STEP,
	DRIVE_SOUND_SEEK_2,
	DRIVE_SOUND_SEEK_6,
	DRIVE_SOUND_SEEK_12,
	DRIVE_SOUND_SEEK_20,
	DRIVE_SOUND_COUNT
};

#define DRIVE_SOUND_EVENTS 256

struct drive_sound_event { scemu_drive_event_t event; bool disk; uint32_t frame; };

typedef struct drive_sound
{
	int16_t *pcm[DRIVE_SOUND_COUNT];
	uint32_t len[DRIVE_SOUND_COUNT];
	uint32_t rate[DRIVE_SOUND_COUNT];

	/* the drive's events in the part being rendered, in order */
	struct drive_sound_event events[DRIVE_SOUND_EVENTS];
	int event_count;

	uint64_t pos;                /* frames mixed */
	bool motor;
	uint64_t motor_at;           /* when the motor came on */
	bool disk;
	int spin;                    /* the spin sound playing, or -1 */
	auxmix_voice_t spin_voice;

	bool stepped;                /* a step has been heard */
	uint64_t step_at;            /* the last step */
	double step_ms;              /* the time between the last two steps */
	int head;                    /* the step or seek sound playing, or -1 */
	auxmix_voice_t head_voice;
} drive_sound_t;

/* the samples from DIR/floppy, or DIR itself; false, with what is missing in `why`, where one cannot be read */
bool drive_sound_load(drive_sound_t *ds, const char *dir, char *why, size_t size);
void drive_sound_free(drive_sound_t *ds);
/* an event of the drive's (scemu_set_drive_events), `frame` into the part next mixed */
void drive_sound_event(drive_sound_t *ds, scemu_drive_event_t event, bool disk, uint32_t frame);
/* add the drive's sound for `frames` stereo frames at `rate` to out (24-bit words), its events taken at their frames */
void drive_sound_mix(drive_sound_t *ds, int32_t *out, size_t frames, uint32_t rate);

}

#endif
