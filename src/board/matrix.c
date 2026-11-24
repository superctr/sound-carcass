#include "board/matrix.h"

int matrix_find(const matrix_key_t *keys, size_t count, scemu_button_t button)
{
	for (size_t n = 0; n < count; n++)
		if (keys[n].button == button)
			return keys[n].code;
	return -1;
}

void matrix_set(uint8_t *lines, int code, bool on)
{
	const uint8_t mask = (uint8_t)(1u << (code & 7));
	if (on)
		lines[code >> 3] |= mask;
	else
		lines[code >> 3] &= (uint8_t)~mask;
}

void matrix_set_bits(uint64_t *bits, int code, bool on)
{
	const uint64_t bit = (uint64_t)1 << code;
	*bits = on ? *bits | bit : *bits & ~bit;
}
