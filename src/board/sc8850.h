#ifndef SCEMU_SC8850_H
#define SCEMU_SC8850_H

#include <array>
#include <cstdint>
#include <cstddef>
#include "board/sc_shared.h"
#include "board/board.h"
#include "board/board_shared.h"
#include "cpu/sh2.h"
#include "dsp/xp.h"
#include "core/bus.h"
#include "dsp/lsp.h"
#include "periph/tc160g22af.h"
#include "periph/glcd.h"
#include "periph/flash.h"
#include "periph/uipc.h"
#include "core/midi_queue.h"
#include "core/jit.h"
#include "analog/xv_out.h"

namespace scemu::board
{

/* The SC-8850 board.  One frame of the XPs' sample clock is the unit of time:
 * the SH-2 runs its 882 cycles, the gate array ticks, the master XP produces
 * its sample and then the slave, which clocks the LSP once on its port C. */

constexpr uint32_t SC8850_SAMPLE_RATE = 32000u;
constexpr uint32_t SC8850_SH2_CLOCK = 28224000u;
constexpr uint32_t SC8850_SH2_CYCLES_PER_FRAME = 882u;

constexpr int SC8850_BOOT_ROM_SIZE = 0x10000;
constexpr int SC8850_PROGRAM_ROM_SIZE = 0x100000;
constexpr int SC8850_TONE_ROM_SIZE = 0x200000;
constexpr int SC8850_DRAM_SIZE = 0x80000;
constexpr int SC8850_MIDI_PORTS = 4;
constexpr uint32_t SC8850_NVRAM_BASE = 0xe0000u;
constexpr uint32_t SC8850_NVRAM_SIZE = 0x20000u;
constexpr int SC8850_PROGRAM_FLASH_DEVICE = 0x0050;
constexpr int SC8850_TONE_FLASH_DEVICE = 0x00d0;
constexpr uint32_t SC8850_IDLE_FRAMES = 6400u;

class Sc8850 final : public Board
{
public:
	static const BoardType type;
	static const char *validate_roms(const scemu_roms_t *roms);
	static std::unique_ptr<Board> create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error);
	Sc8850(const Sc8850 &) = delete;
	Sc8850 &operator=(const Sc8850 &) = delete;

	void reset() override;
	void run_frame() override;
	bool idle() const override;
	void button(scemu_button_t button, bool down) override;
	void dial(int steps) override;
	uint64_t frame() const override;
	uint64_t rom_id() const override;
	uint32_t sample_rate() const override;
	int output_count() const override;
	int32_t output(int pair, int channel) const override;
	analog::Stage *analog() override;
	core::MidiQueue *midi() override;
	void set_midi_out(scemu_midi_out_fn fn, void *user) override;
	void set_computer_switch(scemu_computer_switch_t sw) override;
	uint32_t leds() const override;
	const scemu_lcd_t *lcd() override;
	bool bitmap(uint8_t *frame) override;
	uint32_t bitmap_generation() const override;
	core::Size bitmap_size() const override;
	scemu_display_kind_t display_kind() const override;
	size_t nvram_size() const override;
	size_t nvram_get(void *buffer, size_t size) const override;
	bool nvram_set(const void *buffer, size_t size) override;
	void state_register(core::StateRegistry *reg) override;

	std::unique_ptr<uint8_t[]> boot_rom;
	std::unique_ptr<uint8_t[]> program_rom;
	std::unique_ptr<uint8_t[]> tone_rom;
	std::unique_ptr<uint8_t[]> dram;
	cpu::Sh2 cpu{};
	core::Space wave_space{};              /* the wave ROMs' bus as the board answers it */
	dsp::Xp master{};
	dsp::Xp slave{};
	dsp::Lsp lsp{};
	periph::Glcd glcd{};
	periph::Flash program_flash{};
	periph::Flash tone_flash{};
	periph::Uipc uipc{};
	analog::Stage analog_out{};

	periph::Tc160g22af ga{};

private:
	Sc8850() = default;
	bool init(const scemu_roms_t *roms, const scemu_config_t *config);
	void deliver_midi();
	void flash_bus_write(periph::Flash *f, uint32_t offset, uint16_t data);
	static void uipc_rx_event(void *user);
	static void uipc_tx_event(void *user);
	static void uipc_midi_out(void *user, int port, const uint8_t *bytes, size_t count);
	static scemu_computer_switch_t uipc_computer_switch(void *user);
	static void master_irq(void *user, bool state);
	static void slave_irq(void *user, bool state);
	static int32_t master_link_in(void *user, int strobe);
	static int32_t slave_link_in(void *user, int strobe);
	static void slave_port_out(void *user, int port, int32_t word);
	static int32_t slave_port_b_in(void *user, int group);
	static uint8_t bus_read8(void *user, uint32_t address);
	static uint16_t bus_read16(void *user, uint32_t address);
	static void bus_write8(void *user, uint32_t address, uint8_t data);
	static void bus_write16(void *user, uint32_t address, uint16_t data);
	static uint16_t bus_read_port(void *user, int port);
	static void bus_write_port(void *user, int port, uint16_t data, uint16_t ior);
	static uint16_t bus_read_adc(void *user, int channel);
	static void bus_sci_tx(void *user, int channel, uint8_t byte);
	static bool midi_take(void *user, int port, uint8_t byte);
	static bool state_restored(void *user);

	core::JitAlloc jit_{};
	uint64_t rom_id_{};

	WaveImage wave_;

	uint32_t cpu_overshoot_{};
	scemu_lcd_t graphic_{};            /* the API's display: blank, but for whether it is on */
	uint32_t generation_{};             /* moved on as the controller's memory changes */

	bool mute_{};
	scemu_computer_switch_t computer_switch_{};

	uint64_t frame_{};
	analog::Linear analog_model_{};
	uint64_t tg_written_{};
	bool code_flush_pending_{};
	Sh2Midi midi_{};
};



}

#endif
