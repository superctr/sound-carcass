#ifndef SCEMU_KORG_MDE_H
#define SCEMU_KORG_MDE_H

#include <array>
#include <cstdint>
#include <memory>
#include "core/owned.h"
#include "core/jit.h"
#include "dsp/korg_frames.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::dsp
{

/* Korg MDE (Fujitsu MB87405), the M1's, M1R's, M3R's and 01/W family's effects processor: 128 program words a frame,
   64K words of delay memory, compiled. */

constexpr int KORG_MDE_WORDS = 128;
constexpr int KORG_MDE_RAM = 0x10000;
/* the words of one compiled part, and the parts of a frame */
constexpr int KORG_MDE_PART_WORDS = 16;
constexpr int KORG_MDE_PARTS = KORG_MDE_WORDS / KORG_MDE_PART_WORDS;

class KorgMde
{
public:
	using PartFn = void (*)(KorgMde *mde);

	/* what the compiled code reads of a word the host may change while the program runs: the coefficient with its sign,
	   what rounds its product, and the address field */
	struct Cell
	{
		int32_t coefficient;
		int32_t bias;
		int32_t address;
	};

	/* once, then powered on; false without memory */
	bool init(core::JitAlloc *alloc);
	/* power-on, the registers, the program and the delay memory zero: the compiled code is kept until the program's takes
	   its place.  A machine's reset line leaves the chip as it is */
	void power_on();
	/* the eight registers, write only; the board must run the frames due before a write to 6 or 7 */
	void write(unsigned offset, uint8_t data);
	/* up to KORG_FRAMES frames: in is buses A to D; out.word[n] is what output n, 0 the left, 1 the right, has at the
	   converter, 20 bits with the range's lower bits cleared */
	void run(const KorgBuses &in, int frames);
	void state(core::StateRegistry *reg);

	KorgBuses out;

	std::array<uint64_t, KORG_MDE_WORDS> program;
	uint8_t latch[6];
	uint8_t control;
	core::Owned<int32_t[]> ram;
	int32_t acc;
	int32_t t;
	int32_t t_previous;
	int32_t memory;
	int32_t cr;
	int32_t mod;
	int32_t base;
	int32_t pointer;
	int32_t phase[2];
	int32_t sum;
	int32_t sign;                        /* 0 or -1 */
	int32_t strobed[KORG_BUSES];
	int32_t converter[KORG_BUSES];
	int32_t bus[KORG_BUSES];

	Cell cell[KORG_MDE_WORDS];
	int32_t wave[4][224];

	/* shape is what the code is compiled from; a word whose coefficient came from or went to zero, or changed its sign,
	   while the program ran is marked in live and compiled without counting on either */
	std::array<uint64_t, KORG_MDE_WORDS> shape;
	std::array<uint8_t, KORG_MDE_WORDS> live;
	std::array<uint8_t, KORG_MDE_PARTS> stale;
	bool any_stale;
	bool whole_stale;
	uint32_t quiet;                      /* the frames since the last compiled change */
	uint32_t compiles;

	core::JitAlloc *jit;
	core::JitCode part[KORG_MDE_PARTS];
	core::JitCode whole;
};

}

#endif
