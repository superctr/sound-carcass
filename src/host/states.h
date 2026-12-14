/* scgui's state files: the machine's state stream as scemu writes it, then what the stream does not hold, the
 * profile it was saved from and the drives' media it was saved with, so that a state is not loaded over media
 * other than its own.  The states are kept in a folder of their own beside the profiles'.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef HOST_STATES_H
#define HOST_STATES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "scemu/scemu.h"
#include "host/conf.h"

namespace scemu::host
{

/* a drive's medium: a CD-ROM drive's disc (none: an empty drive), a disk or a floppy, its size and hash and where it
 * was; drive as scemu.h numbers them */
typedef struct scstate_medium
{
	int drive;
	scemu_medium_kind_t kind;
	bool present;
	uint64_t size, hash;
	char path[1024];
} scstate_medium_t;

/* a state file's head and tail: the model, ROM set and frame of the stream, and the profile and media after it */
typedef struct scstate_info
{
	char model[16];
	uint64_t rom_id, frame;
	bool has_media;                  /* scgui wrote it: the profile and the media are known */
	char profile[128];
	int media_count;
	scstate_medium_t media[SCGUI_MEDIA];
} scstate_info_t;

/* where the states are kept: the profiles' directory's sibling "states" */
bool scstate_dir(char *out, size_t size);

/* A file's size and hash, read whole; a CD-ROM image's kept by its path, size and time, since the machine never
 * writes one.  False where it cannot be read. */
bool scstate_hash(const char *path, bool cached, uint64_t *size, uint64_t *hash);

/* the media a profile's machine runs with, each made whole and hashed (a hard disk's only with `disks`); the count.
 * `in`, each drive's image as the running machine has it now ("" none), takes the place of the profile's; NULL for
 * the profile's own */
int scstate_media(const scgui_profile_t *p, const char (*in)[1024], bool disks, scstate_medium_t *out);

/* the state stream written to path with the profile's name and media after it */
bool scstate_write(const char *path, const void *state, size_t size, const char *profile,
                   const scstate_medium_t *media, int count);
/* a state file's head and tail, without reading the stream between */
bool scstate_read_info(const char *path, scstate_info_t *info);

/* The state's media against the machine's now, drive by drive.  A CD-ROM's disc the state was saved with and the
 * machine does not have refuses it (the firmware holds the disc's directory); a hard disk or a floppy not there, or
 * changed since, is warned of (`disks`: the machine's hard disks hashed; a floppy always is).  refuse and warn each a sentence a problem, "" for none. */
void scstate_check(const scstate_info_t *saved, const scstate_medium_t *now, int count, bool disks,
                   char *refuse, size_t refuse_size, char *warn, size_t warn_size);

}

#endif
