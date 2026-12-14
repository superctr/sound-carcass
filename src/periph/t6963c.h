#ifndef SCEMU_T6963C_H
#define SCEMU_T6963C_H

#include <array>
#include <cstdint>
#include <cstddef>

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::periph
{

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

constexpr uint32_t T6963C_MEMORY_SIZE = 0x2000u;

/* the internal CG ROM, T6963C_CG_ROM_SIZE bytes (eight rows a character, codes 00 to 7F), kept by the caller; nullptr
 * for none */
constexpr uint32_t T6963C_CG_ROM_SIZE = 0x400u;

class T6963c
{
public:
	/* ram_size in bytes; dot_width 6 or 8 (the FS pin); text_columns and text_rows the number of text columns and
	 * text rows the panel scans (the MD pins), which screen peek and screen copy check against. */
	void init(unsigned ram_size, unsigned dot_width, unsigned text_columns, unsigned text_rows);
	void reset();
	void set_cg_rom(const uint8_t *rom);
	/* The two ports of the chip: C/D low is the data port, C/D high the command and status port. */
	void command(uint8_t cmd);
	void data_write(uint8_t value);
	uint8_t data_read();
	uint8_t status() const;
	/* What the glass shows: width x height dots, one byte a dot, 255 a dark dot and 0 a clear one, rows width
	 * bytes apart.  Anything the chip does not scan reads zero. */
	void render(uint8_t *dots, unsigned width, unsigned height) const;
	void state(core::StateRegistry *reg);

	std::array<uint8_t, T6963C_MEMORY_SIZE> memory;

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
};

}

#endif
