#ifndef SCEMU_GP_H
#define SCEMU_GP_H

#include <array>
#include <cstdint>
#include "core/bus.h"
#include <cstddef>

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::dsp
{

/* Roland GP PCM gate array: GP-2 (TC24SC201AF) and GP-4 (TC6116AF), 28 DPCM voices and a
   reverb and chorus network over an external 16K x 16 effect RAM, one frame per sample pair. */

constexpr int GP_SLOTS = 32;
constexpr int GP_ERAM_SIZE = 0x4000;

class Gp
{
public:
	struct Link
	{
		void (*irq)(void *user, bool state);
		void *user;
	};

	/* one slot: the register file the host reads and writes, and the working state its registers
	   only mirror */
	struct Slot
	{
		uint32_t wide[6];
		uint16_t narrow[12];
		int32_t filter_low;
		int32_t filter_band;
		uint8_t prefetch;
		bool crossed;
	};

	void init(const Link *wiring, bool is_gp4, const core::Bus *wave_bus);
	void reset();
	/* the board must run the frames the elapsed clocks are worth before a bus access */
	uint8_t read(uint8_t offset);
	void write(uint8_t offset, uint8_t data);
	/* a frame is frame_clocks() long and leaves pairs() sample pairs, two in double rate */
	void run_frame();
	uint32_t frame_clocks() const;
	int pairs() const;
	int32_t output(int pair, int channel) const;
	uint32_t output_rate(uint32_t clock) const;
	/* the register file by position, for the tests */
	uint32_t wide_at(int slot, int index) const;
	uint16_t narrow_at(int slot, int index) const;
	void state(core::StateRegistry *reg);

	Link link;
	const core::Bus *wave;              /* the wave ROMs' bus, 24 address lines */
	bool gp4;

	std::array<Slot, GP_SLOTS> slots;
	std::array<uint16_t, GP_ERAM_SIZE> eram;

	uint32_t key_mask;
	uint32_t key_mask_pending;
	bool key_mask_dirty;

	uint32_t write_latch;
	uint32_t read_latch;
	uint32_t rom_address;
	uint8_t rom_byte;

	uint8_t output_config;
	uint8_t slot_config;
	uint8_t selected_slot;

	uint8_t irq_slot;
	bool irq_pending;

	uint16_t frame_counter;
	bool first_frame;
	int32_t mix[2];
	int32_t send[2];
	int32_t returns[6];
	int32_t sample[2][2];
	int16_t interp_weights[3][128];
};

}

#endif
