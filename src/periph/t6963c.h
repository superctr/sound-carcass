#ifndef SCEMU_T6963C_H
#define SCEMU_T6963C_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* Toshiba T6963C LCD controller with its external display RAM.  The RAM is a fixed 8 kB array: the
 * address is masked by ram_size - 1, so a larger address space mirrors it (the SP-700 and S-770 give
 * the chip 8 kB).  ram_size must be a power of two no larger than T6963C_MEMORY_SIZE.
 *
 * The chip is always ready: STA0 and STA1 read one in every state, STA2 reads one in auto read and
 * STA3 in auto write, STA5 reads one, STA6 is the screen peek/copy error flag, and STA7 reads one while
 * any display is on.
 *
 * The internal CG ROM is the board's to give (t6963c_set_cg_rom), the 1 kB of the chip's mask ROM: without it its
 * characters (codes 00 to 7F in internal CG mode) are blank.  Codes 80 to FF in internal mode, and every code in external mode, come from the RAM at
 * (offset register << 11) + code * 8.  The cursor and blink are not rendered; blinking attribute
 * characters show their steady state.  Text and graphic cells are scanned font_width dots wide, the
 * low font_width bits of each byte, most significant first; a layer shows only the columns its area
 * register covers. */

#define T6963C_MEMORY_SIZE 0x2000u

typedef struct t6963c
{
	uint8_t memory[T6963C_MEMORY_SIZE];

	uint16_t ram_mask;
	uint8_t font_width;
	uint8_t columns;
	uint8_t rows;

	uint8_t data[2];
	uint8_t auto_mode;
	bool error;

	uint16_t ap;
	uint16_t text_home, graphic_home;
	uint8_t text_area, graphic_area;
	uint8_t offset;
	uint8_t cursor_x, cursor_y, cursor_lines;
	uint8_t mode;
	uint8_t display;

	uint32_t generation;
	const uint8_t *cg_rom;
} t6963c_t;

/* ram_size in bytes; font_width 6 or 8 (the FS pin); columns and rows the number of text columns and
 * text rows the panel scans (the MD pins), which screen peek and screen copy check against. */
void t6963c_init(t6963c_t *c, unsigned ram_size, unsigned font_width, unsigned columns, unsigned rows);
void t6963c_reset(t6963c_t *c);
/* the internal CG ROM, T6963C_CG_ROM_SIZE bytes (eight rows a character, codes 00 to 7F), kept by the caller; NULL
 * for none */
#define T6963C_CG_ROM_SIZE 0x400u
void t6963c_set_cg_rom(t6963c_t *c, const uint8_t *rom);

/* The two ports of the chip: C/D low is the data port, C/D high the command and status port. */
void t6963c_command(t6963c_t *c, uint8_t data);
void t6963c_data_write(t6963c_t *c, uint8_t data);
uint8_t t6963c_data_read(t6963c_t *c);
uint8_t t6963c_status(const t6963c_t *c);

/* What the glass shows: width x height dots, one byte a dot, 255 a dark dot and 0 a clear one, rows width
 * bytes apart.  Anything the chip does not scan reads zero. */
void t6963c_render(const t6963c_t *c, uint8_t *dots, unsigned width, unsigned height);

struct state_registry;
void t6963c_state(t6963c_t *c, struct state_registry *reg);

#endif
