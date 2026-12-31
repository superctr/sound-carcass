/* What a machine holds, by name: the parts of its memory, and the single numbers in it, that a program beside the
 * machine reads without knowing where a firmware keeps them.  A region is a run of bytes in one of the machine's
 * spaces; a number one byte of it.  Each is found for a model, for the firmware that runs (by its program ROM's hash,
 * where the firmware is a ROM) and checked against the running machine: where its memory is not as the entry expects
 * (a text the firmware keeps at an address is not there: another firmware, a machine not started), it has none.
 *
 * Names say what the data is, never where: lower case, words joined by hyphens, the same kind of thing the same name on
 * every machine.
 *   user-programs        a unit's user programs, one after the other in the unit's order, each in its own layout
 *   user-combinations    its combinations, the same way
 *   user-memory          the memory a unit keeps what the user stores in, raw, where a reader walks it itself
 *   card                 the image of the card in its slot, raw
 *   memory-performances, memory-patches, memory-partials, memory-samples
 *                        what a sampler's one memory holds of a kind, the loaded volume's, one record after the
 *                        other in the unit's order, each in its own layout
 *   sample-memory        the wave memory, raw, as the voices address it
 *   sample-index         the table a unit keeps of where the sample memory's things are
 *   system-title         the title of the system a machine loaded from a disk, or of its program
 * and the numbers
 *   performance-number   the performance its performance mode chose, as its system's number
 *   patch-group, patch-group-id, patch-in-group
 *                        the patch its patch mode chose, as its system's group, the group's ID and the number in it
 *   midi-listening       whether it takes MIDI now (1, or 0)
 *   sample-base          the first word of the wave memory, as the unit's own pointers count it
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef SCEMU_REGIONS_H
#define SCEMU_REGIONS_H

#include <stddef.h>
#include <stdint.h>
#include "scemu/scemu.h"

namespace scemu::host
{

/* a region as the running machine holds it */
typedef struct scemu_region
{
	size_t size;
	/* what the unit's own pointers call the region's first byte (or first word, where they count words), for a
	 * reader that follows pointers it finds in the machine's memory: a pointer less the base is a place in the
	 * region */
	uint32_t base;
	/* whether the size is a layout's (so many records of so many bytes), which a reader must take it for too; else
	 * the region is raw memory, read a stretch at a time */
	bool fixed;
	/* whether it is 16-bit words: given as bytes, the high one first, read in whole words from an even offset */
	bool words;
} scemu_region_t;

/* the model's regions' and numbers' names one by one (a name once, whatever firmwares it has entries for), NULL past
 * the last */
const char *scemu_region_name(const char *model, int n);
/* the size of the model's region of that name in bytes as its first entry has it, 0 where it has none */
size_t scemu_region_size(const char *model, const char *name);
/* the region of the running machine; false where the model has none of that name, or the machine's firmware or
 * memory is not what any entry expects */
bool scemu_region_held(scemu_t *m, const char *model, const char *name, scemu_region_t *out);
/* `count` bytes of the region from `offset` on, as the running machine holds them: how many were read, fewer where
 * the region ends first, 0 where the machine holds no such region (scemu_region_held) */
size_t scemu_region_read(scemu_t *m, const char *model, const char *name, size_t offset, void *buffer, size_t count);
/* a number the running machine holds; false where it holds none of that name */
bool scemu_unit_number(scemu_t *m, const char *model, const char *name, int *value);

}

#endif
