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
static inline int matrix_find(const matrix_key_t *keys, size_t count, scemu_button_t button)
{
	for (size_t n = 0; n < count; n++)
		if (keys[n].button == button)
			return keys[n].code;
	return -1;
}

/* the code's bit in lines of eight, set or cleared */
static inline void matrix_set(uint8_t *lines, int code, bool on)
{
	const uint8_t mask = (uint8_t)(1u << (code & 7));
	if (on)
		lines[code >> 3] |= mask;
	else
		lines[code >> 3] &= (uint8_t)~mask;
}

/* the code's bit of one 64-bit word */
static inline void matrix_set_bits(uint64_t *bits, int code, bool on)
{
	const uint64_t bit = (uint64_t)1 << code;
	*bits = on ? *bits | bit : *bits & ~bit;
}

#endif
