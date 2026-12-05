#ifndef SCEMU_WAVE_ROM_H
#define SCEMU_WAVE_ROM_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "scemu/scemu.h"
#include "core/bus.h"

/* How a wave ROM's address lines are wired, the eight data lines the same on all: nineteen lines within each 512 kB
 * block of a byte-wide SR-JV80 board or PCM card, as on the SC-55s and the JV-880; eighteen within each 256 kB block
 * of a word-wide SRX board, as on the SC-88s, the JV-1080, the XVs, the Fantom and the SDs; the SC-8850's and the
 * SC-8820's the SRX lines the other way round. */
typedef enum wave_wiring
{
	WAVE_WIRING_SRJV80,
	WAVE_WIRING_SRX,
	WAVE_WIRING_SC8850
} wave_wiring_t;

void wave_descramble(uint8_t *out, const uint8_t *in, size_t size, wave_wiring_t wiring);

#define WAVE_DUMP_CHIPS 6

/* One way a wave set comes as chips: their sizes in board order (0 ends the list) and their wiring. */
typedef struct wave_dump
{
	wave_wiring_t wiring;
	uint32_t chip[WAVE_DUMP_CHIPS];
} wave_dump_t;

#define WAVE_SET_DUMPS 4

/* A machine's wave space as its sound chip addresses it: its size, each chip's select (a chip smaller than its select
 * repeated to fill it; 0 for the chips end to end) and the dumps that fill it, the machine's own first.  A later
 * machine's dump that holds more than the space fills it from its start. */
typedef struct wave_set
{
	size_t size;
	uint32_t select;
	const wave_dump_t *dumps[WAVE_SET_DUMPS];
} wave_set_t;

extern const wave_set_t WAVE_SET_SC55, WAVE_SET_SC55MK2, WAVE_SET_SC88, WAVE_SET_SC88PRO, WAVE_SET_VEGSPRO,
	WAVE_SET_SC8820, WAVE_SET_SC8850, WAVE_SET_JV880, WAVE_SET_JV1080, WAVE_SET_XV, WAVE_SET_SD;

/* scemu_roms_t's wave set for the space: one of its dumps in wave_chip as the chips were read, or wave_rom the set
 * descrambled, its chips end to end (without the repeats a select makes).  NULL when the images make the set, or what
 * is wrong with them. */
const char *wave_set_check(const wave_set_t *set, const scemu_roms_t *roms);
/* the space of set->size bytes: the image itself where it is the space already, or a malloc'd copy left in *owned for
 * the caller to free; NULL when the images do not make the set or the memory is short */
const uint8_t *wave_set_take(const wave_set_t *set, const scemu_roms_t *roms, uint8_t **owned);

/* an image of byte-wide ROMs mapped a piece of `piece` bytes (the last perhaps shorter) to each 16 MiB chip select,
 * each repeating through its select */
void wave_map_selects(space_t *space, const uint8_t *image, size_t size, uint32_t piece);
/* an expansion board in an XV's 16-bit space, `cells` from `first`, its image descrambled in `image` and kept there:
 * an SR-JV80 board a byte-wide part, an SRX board's words made cells in place; either repeats through the socket's
 * window */
bool wave_map_board(space_t *space, uint32_t first, uint32_t cells, uint8_t *image, size_t size, bool srx);

#define WAVE_ID_SEED 0xcbf29ce484222325ull
uint64_t wave_hash_add(uint64_t h, const void *data, size_t size);

#endif
