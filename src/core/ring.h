/* A ring of N words kept as a window, for code that addresses it without wrapping.
 *
 * Word w is at cells[w] when w >= pos and at cells[w + N] below it, so the N words from cells[pos] up are the ring
 * from word pos on, around its end.  Compiled code takes &cells[pos] once and adds a constant.  Moving pos down by
 * one, as a delay line's head does every sample, moves one word; from zero it moves all but one.
 */
#ifndef CORE_RING_H
#define CORE_RING_H

#include <array>
#include <cstdint>
#include <cstring>

namespace scemu::core
{

template <class T, unsigned N> struct WindowRing
{
	std::array<T, 2 * N> cells;
	uint32_t pos;

	T &at(unsigned w) { return cells[w >= pos ? w : w + N]; }
	const T &at(unsigned w) const { return cells[w >= pos ? w : w + N]; }

	void clear()
	{
		cells = {};
		pos = 0;
	}

	void step_down()
	{
		if (pos)
			cells[pos - 1] = cells[pos - 1 + N];
		else
			memcpy(&cells[N], &cells[0], (N - 1) * sizeof(T));
		pos = (pos - 1) & (N - 1);
	}

	void seek(unsigned to)
	{
		if (to == pos)
			return;
		if (to == ((pos - 1) & (N - 1)))
		{
			step_down();
			return;
		}
		memcpy(&cells[0], &cells[N], pos * sizeof(T));
		memcpy(&cells[N], &cells[0], to * sizeof(T));
		pos = to;
	}
};

}

#endif
