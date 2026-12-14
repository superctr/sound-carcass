#ifndef BOARD_MATRIX_H
#define BOARD_MATRIX_H

#include <algorithm>
#include <cstdint>
#include <cstddef>
#include "scemu/scemu.h"

namespace scemu::board
{

/* A panel key's place in its switch matrix: a code of its line times eight and its bit, or the board's own number. */
struct MatrixKey
{
	scemu_button_t button;
	uint8_t code;
};

constexpr uint8_t matrix_key(int line, int bit) { return line << 3 | bit; }
#define MATRIX_KEYS(table) (table), sizeof(table) / sizeof((table)[0])

/* the button's code, or -1 for a key the panel does not have */
static inline int matrix_find(const MatrixKey *keys, size_t count, scemu_button_t button)
{
	const MatrixKey *key = std::find_if(keys, keys + count, [button](const MatrixKey &k) { return k.button == button; });
	return key != keys + count ? key->code : -1;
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

}

#endif
