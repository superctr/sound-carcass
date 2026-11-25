#ifndef SCEMU_FLASH_H
#define SCEMU_FLASH_H

#include <stdint.h>
#include <stdbool.h>

/* A word-wide flash over a byte array the board owns, big-endian words at
 * byte offsets, 64 KB blocks (8 KB parameter blocks at the bottom of a
 * bottom-boot part), in one of two command families chosen when it is made:
 * the Sharp LH28F series' Intel-style set, or the AMD/JEDEC set of the
 * Toshiba TC58FVB321 -- unlock cycles at word addresses 555 and 2AA,
 * autoselect, sector and chip erase with DQ7/DQ6 status while the erase
 * runs, word programs and the unlock bypass.  An AMD erase takes time,
 * which the board feeds it with flash_advance; programs are at once.  The
 * AMD part's sectors can be protected: with its RESET# held at the high
 * voltage (flash_set_vid) the protect cycle (60, 60 and 40 at the sector's
 * word 2, read back 1) marks a sector and every protected sector is
 * writable for the while; without it a protected sector's program or erase
 * is refused.  The marks are the part's own, kept across a reset.
 *
 * A third family is byte-wide: the Intel 28F010's first-generation set at
 * consecutive byte addresses, read with flash_read8 and written with
 * flash_write8 -- 00 read, 90 identifier (89, B4 at offsets 0 and 1), 20 20
 * erase of the whole chip, A0 erase verify at an address, 40 program, C0
 * program verify, FF reset; a verify reads back the latched address, and a
 * read in the middle of a command reads zero.  Its program and erase
 * complete at once, and a reset leaves its command state alone. */

#define FLASH_BLOCK_SIZE 0x10000u
#define FLASH_PARAMETER_BLOCK_SIZE 0x2000u
#define FLASH_MANUFACTURER 0x00b0

#define FLASH_TOSHIBA 0x0098
#define FLASH_TC58FVB321 0x0057

enum { FLASH_READ_ARRAY, FLASH_READ_ID, FLASH_READ_STATUS, FLASH_READ_PROTECT };
enum { FLASH_SHARP, FLASH_AMD, FLASH_I28F010 };

#define FLASH_INTEL 0x0089
#define FLASH_28F010 0x00b4

typedef struct flash
{
	uint8_t *data;
	uint32_t size;
	uint16_t device;
	uint8_t mode;
	uint8_t pending;
	uint32_t latch;
	uint8_t status;
	bool erased;
	uint32_t parameter_end;

	uint8_t family;
	uint16_t manufacturer;
	bool bypass;
	uint32_t busy_start, busy_end;
	uint64_t busy_ns;
	bool vid, protecting;
	uint64_t protect[2];
} flash_t;

/* a Sharp part */
void flash_init(flash_t *f, uint8_t *data, uint32_t size, uint16_t device);
/* an AMD/JEDEC part: the TC58FVB321 is FLASH_TOSHIBA, FLASH_TC58FVB321, with
 * flash_set_parameter_blocks(f, 0x10000) */
void flash_init_amd(flash_t *f, uint8_t *data, uint32_t size, uint16_t manufacturer, uint16_t device);
/* an Intel 28F010 (128 KB), byte-wide */
void flash_init_28f010(flash_t *f, uint8_t *data, uint32_t size);
void flash_reset(flash_t *f);
/* a bottom-boot part: the blocks below `end` are 8 KB parameter blocks */
void flash_set_parameter_blocks(flash_t *f, uint32_t end);
/* an AMD part's status read toggles DQ6, so a read is not const */
uint16_t flash_read(flash_t *f, uint32_t offset);
void flash_write(flash_t *f, uint32_t offset, uint16_t data);
/* the byte-wide family's port */
uint8_t flash_read8(const flash_t *f, uint32_t offset);
void flash_write8(flash_t *f, uint32_t offset, uint8_t data);
/* time for an AMD part's erase; true when one ends, and the array reads again */
bool flash_advance(flash_t *f, uint64_t ns);
static inline bool flash_busy(const flash_t *f) { return f->busy_ns != 0; }
/* an AMD part's RESET# at the high voltage: the protected sectors writable, the protect cycle taken */
void flash_set_vid(flash_t *f, bool vid);
/* whether an AMD part's sector holding the offset is protected */
bool flash_protected(const flash_t *f, uint32_t offset);

static inline bool flash_in_array(const flash_t *f) { return f->mode == FLASH_READ_ARRAY; }

struct state_registry;
void flash_state(flash_t *f, struct state_registry *reg);

#endif
