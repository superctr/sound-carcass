#ifndef SCEMU_T6A04_H
#define SCEMU_T6A04_H

#include <cstdint>
#include "core/state.h"

namespace scemu::periph
{

/* An LCD controller with the Toshiba T6A04's commands, in the wider part the SC-880 carries: its memory 64 lines of
 * 32 byte columns, a byte eight dots with the most significant on the left. */

constexpr int T6A04_LINES = 64;
constexpr int T6A04_COLUMNS = 32;

class T6a04
{
public:
	void reset();
	void command(uint8_t byte);
	void data(uint8_t byte);
	/* the byte at display line `line` and byte column `column`, the start line counted in */
	uint8_t shown(int line, int column) const;
	void state(core::StateRegistry *reg);

	uint8_t memory[T6A04_LINES][T6A04_COLUMNS];
	uint8_t x;                /* the line written next */
	uint8_t y;                /* the byte column written next */
	uint8_t z;                /* the line the display starts at */
	uint8_t counter;          /* which counter a data byte steps, and which way: the command's low two bits */
	uint8_t contrast;
	uint8_t opa1, opa2;
	bool word8;
	bool display_on;
	bool changed;
};

}

#endif
