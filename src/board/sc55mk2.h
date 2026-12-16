#ifndef SCEMU_SC55MK2_H
#define SCEMU_SC55MK2_H

#include <array>
#include <cstdint>
#include <cstddef>
#include <memory>
#include "board/board.h"
#include "board/board_shared.h"
#include "board/sc_shared.h"
#include "cpu/h8500.h"
#include "dsp/gp.h"
#include "core/bus.h"
#include "periph/lcd.h"
#include "periph/sc55_hle.h"
#include "core/midi_queue.h"
#include "core/jit.h"
#include "analog/sc55_out.h"

namespace scemu::board
{

/* The SC-55mkII board.  One DAC word pair is the unit of time: the GP-4's own
 * frame is 725 of its clocks and leaves two pairs behind, so a frame here is
 * half of one — the H8 runs its share of cycles, the sub-CPU HLE ticks, and
 * every second frame the chip runs and both pairs are ready. */

constexpr uint32_t SC55MK2_GP_CLOCK = 24000000u;
constexpr uint32_t SC55MK2_SAMPLE_RATE = 66206u;
/* phi is 12 MHz and a chip frame is 725 clocks of 24 MHz, so a frame here is
 * 181.25 phi cycles: 725 quarters of one */
constexpr uint32_t SC55MK2_H8_QUARTER_CYCLES_PER_FRAME = 725u;

constexpr int SC55MK2_INTERNAL_ROM_SIZE = 0x8000;
constexpr int SC55MK2_PROGRAM_ROM_SIZE = 0x80000;
constexpr int SC55MK2_WAVE_ROM_SIZE = 0x400000;
constexpr int SC55MK2_SRAM_SIZE = 0x8000;
constexpr int SC55MK2_MIDI_PORTS = 2;

/* the analog mute released and no GP-4 register write for 0.2 s */
constexpr uint32_t SC55MK2_IDLE_FRAMES = 13200u;

/* how long a key the machine presses itself is held, 0.1 s */
constexpr uint32_t SC55MK2_KEY_FRAMES = 6620u;

class Sc55mk2 final : public Board
{
public:
	/* what the factory setup is waiting for, from the reset that started it */
	enum class Factory
	{
		NONE,
		PROMPT,   /* holding INSTRUMENT < and >, waiting for `Init All,  Sure?` */
		CONFIRM,  /* ALL held */
		REBUILD,  /* waiting for the rebuild to take the machine off idle */
		SETTLE    /* and for it to come back */
	};

	static const BoardType type;
	static const char *validate_roms(const scemu_roms_t *roms);
	static std::unique_ptr<Board> create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error);
	Sc55mk2(const Sc55mk2 &) = delete;
	Sc55mk2 &operator=(const Sc55mk2 &) = delete;

	void reset() override;
	void run_frame() override;
	bool idle() const override;
	uint64_t frame() const override;
	uint64_t rom_id() const override;
	uint32_t sample_rate() const override;
	int output_count() const override;
	int32_t output(int pair, int channel) const override;
	analog::Stage *analog() override;
	core::MidiQueue *midi() override;
	void set_midi_out(scemu_midi_out_fn fn, void *user) override;
	void set_active_sensing(bool on) override;
	void set_computer_switch(scemu_computer_switch_t sw) override;
	void button(scemu_button_t button, bool down) override;
	uint32_t leds() const override;
	const scemu_lcd_t *lcd() override;
	void lcd_ack() override;
	scemu_display_kind_t display_kind() const override;
	void power_cycled() override;
	size_t nvram_size() const override;
	size_t nvram_get(void *buffer, size_t size) const override;
	bool nvram_set(const void *buffer, size_t size) override;
	void state_register(core::StateRegistry *reg) override;

	/* the panel's factory setup, from a reset just made: INSTRUMENT < and > held, then ALL at the prompt; the machine
	 * is idle again once the setup is over */
	void factory_start();

	std::unique_ptr<uint8_t[]> internal_rom;
	std::unique_ptr<uint8_t[]> program_rom;
	WaveImage wave;
	std::array<uint8_t, SC55MK2_SRAM_SIZE> sram{};
	cpu::H8500 cpu{};
	core::Space wave_space{};              /* the wave ROMs' bus as the board answers it */
	dsp::Gp gp{};
	periph::Lcd hd44780{};
	periph::Sc55Hle sub{};
	analog::Stage analog_out{};

private:
	Sc55mk2() = default;
	bool init(const scemu_roms_t *roms, const scemu_config_t *config);
	void panel_key(scemu_button_t button, bool down);
	uint8_t sysreg_r(uint32_t offset);
	void sysreg_w(uint32_t offset, uint8_t data);
	const uint8_t *rom_of(uint32_t address, uint32_t offset) const;
	bool settled() const;
	void factory_cancel();
	void factory_step();
	int32_t dac_word(int channel) const;
	static void gp_irq(void *user, bool state);
	static void sub_attention(void *user);
	static void sub_midi_out(void *user, uint8_t byte);
	static uint8_t bus_read8(void *user, uint32_t address);
	static void bus_write8(void *user, uint32_t address, uint8_t data);
	static uint16_t bus_read16(void *user, uint32_t address);
	static void bus_write16(void *user, uint32_t address, uint16_t data);
	static uint8_t bus_read_port(void *user, int port);
	static uint16_t bus_read_adc(void *user, int channel);
	static bool midi_take(void *user, int port, uint8_t byte);
	static bool state_restored(void *user);

	core::JitAlloc jit_{};
	uint64_t rom_id_{};
	uint32_t cpu_quarter_cycles_{};
	int gp_pair_{};
	analog::Linear analog_model_{};
	bool lcd_powered_{};      /* the controller's own display-on bit, before the unit's rail */

	/* the GP-4's second register file at 0E400-0E407 */
	uint8_t sys_control_{};   /* 0E401: bit 0 the LCD rail, 1 the analog mute, 4-2 the mux */
	uint8_t int_enable_{};    /* 0E402 written: bit n enables source n+1 */
	uint8_t int_trigger_{};   /* 0E402 read: the source waiting, cleared by the read */

	uint64_t gp_written_{};   /* the frame of the last write to 0E000-0E03F */
	Factory factory_{};
	uint32_t factory_frames_{};
	scemu_computer_switch_t computer_switch_{};

	uint64_t frame_{};
	core::MidiQueue midi_{};
	scemu_midi_out_fn midi_out_{};
	void *midi_out_user_{};
};
}

#endif
