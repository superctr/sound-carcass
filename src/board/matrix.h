#ifndef BOARD_MATRIX_H
#define BOARD_MATRIX_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "scemu/scemu.h"

/* A panel key's place in its switch matrix: a code of its line times eight and its bit, or the board's own number. */
typedef struct matrix_key
{
	scemu_button_t button;
	uint8_t code;
} matrix_key_t;

#define MATRIX_KEY(line, bit) ((uint8_t)((line) << 3 | (bit)))
#define MATRIX_KEYS(table) (table), sizeof(table) / sizeof((table)[0])

/* the button's code, or -1 for a key the panel does not have */
int matrix_find(const matrix_key_t *keys, size_t count, scemu_button_t button);
/* the code's bit in lines of eight, set or cleared */
void matrix_set(uint8_t *lines, int code, bool on);
/* the code's bit of one 64-bit word */
void matrix_set_bits(uint64_t *bits, int code, bool on);

#endif
