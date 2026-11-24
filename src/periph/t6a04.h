#ifndef SCEMU_T6A04_H
#define SCEMU_T6A04_H

#include <stdint.h>
#include <stdbool.h>
#include "core/state.h"

/* An LCD controller with the Toshiba T6A04's commands, in the wider part the SC-880 carries: its memory 64 lines of
 * 32 byte columns, a byte eight dots with the most significant on the left. */

#define T6A04_LINES 64
#define T6A04_COLUMNS 32

typedef struct t6a04
{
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
} t6a04_t;

void t6a04_reset(t6a04_t *c);
void t6a04_command(t6a04_t *c, uint8_t byte);
void t6a04_data(t6a04_t *c, uint8_t byte);
/* the byte at display line `line` and byte column `column`, the start line counted in */
uint8_t t6a04_shown(const t6a04_t *c, int line, int column);
void t6a04_state(t6a04_t *c, state_registry_t *reg);

#endif
