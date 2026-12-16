#ifndef SCEMU_SC8820_H
#define SCEMU_SC8820_H

#include <cstdint>
#include <cstddef>
#include "board/sc_shared.h"
#include "board/board.h"
#include "board/board_shared.h"
#include "cpu/sh2.h"
#include "dsp/xp.h"
#include "core/bus.h"
#include "dsp/lsp.h"
#include "periph/flash.h"
#include "periph/uipc.h"
#include "core/midi_queue.h"
#include "core/jit.h"
#include "analog/xv_out.h"

namespace scemu::board
{

/* The SC-8820 board: the SC-8850's SH-2 and flash with one XP, which clocks
 * the LSP on its port B, no gate array and no display.  One frame of the
 * chip's sample clock is the unit of time: the SH-2 runs its 882 cycles, the
 * panel is sampled, the chip produces its sample.  The panel hangs off the
 * SH-2's own port pins and the USB controller's mailboxes raise IRQ1 and
 * IRQ2. */

constexpr uint32_t SC8820_SAMPLE_RATE = 32000u;
constexpr uint32_t SC8820_SH2_CYCLES_PER_FRAME = 882u;

constexpr int SC8820_BOOT_ROM_SIZE = 0x10000;
constexpr uint32_t SC8820_PROGRAM_ROM_BASE = 0x00d00000u;
constexpr int SC8820_PROGRAM_ROM_SIZE = 0x200000;
constexpr int SC8820_DRAM_SIZE = 0x80000;
constexpr int SC8820_MIDI_PORTS = 4;
constexpr int SC8820_FLASH_DEVICE = 0x00d0;
constexpr uint32_t SC8820_IDLE_FRAMES = 6400u;
constexpr int SC8820_PANEL_ROWS = 3;

class Sc8820 final : public Board
{
public:
	static const BoardType type;
	static const char *validate_roms(const scemu_roms_t *roms);
	static std::unique_ptr<Board> create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error);
	Sc8820(const Sc8820 &) = delete;
	Sc8820 &operator=(const Sc8820 &) = delete;

	void reset() override;
	void run_frame() override;
	bool idle() const override;
	void button(scemu_button_t button, bool down) override;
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
	size_t nvram_size() const override;
	size_t nvram_get(void *buffer, size_t size) const override;
	bool nvram_set(const void *buffer, size_t size) override;
	void state_register(core::StateRegistry *reg) override;

	std::unique_ptr<uint8_t[]> boot_rom;
	std::unique_ptr<uint8_t[]> program_rom;
	std::unique_ptr<uint8_t[]> dram;
	cpu::Sh2 cpu{};
	core::Space wave_space{};              /* the wave ROMs' bus as the board answers it */
	dsp::Xp xp{};
	dsp::Lsp lsp{};
	periph::Flash flash{};
	periph::Uipc uipc{};
	analog::Stage analog_out{};

	/* The panel: an LED matrix of three rows on PE15, PE14 and PA15 (a row is on
	 * while its pin is low) by four columns on PE1, PE0, PE3, PE2, the POWER lamp
	 * on PE4 (lit while low), the INST MAP key on PE6 and the volume knob's push
	 * on PE7 (low while pressed).  A row's columns are sampled at the end of a
	 * frame in which the ports were not written, so the picture is what the eye
	 * sees of the scan and not the moment between two rows. */
	struct Panel
	{
		uint16_t pe;
		uint16_t pa;
		bool written;
		uint8_t column[SC8820_PANEL_ROWS];
		bool map_key;
		bool preview_key;
		uint32_t leds;
	};

private:
	Sc8820() = default;
	bool init(const scemu_roms_t *roms, const scemu_config_t *config);
	void deliver_midi();
	void flash_bus_write(uint32_t offset, uint16_t data);
	static void uipc_rx_event(void *user);
	static void uipc_tx_event(void *user);
	static void uipc_midi_out(void *user, int port, const uint8_t *bytes, size_t count);
	static scemu_computer_switch_t uipc_computer_switch(void *user);
	static void xp_irq(void *user, bool state);
	static void xp_port_out(void *user, int port, int32_t word);
	static int32_t xp_port_a_in(void *user, int strobe);
	static uint8_t bus_read8(void *user, uint32_t address);
	static uint16_t bus_read16(void *user, uint32_t address);
	static void bus_write8(void *user, uint32_t address, uint8_t data);
	static void bus_write16(void *user, uint32_t address, uint16_t data);
	static uint16_t bus_read_port(void *user, int port);
	static void bus_write_port(void *user, int port, uint16_t data, uint16_t ior);
	static void bus_sci_tx(void *user, int channel, uint8_t byte);
	static bool midi_take(void *user, int port, uint8_t byte);
	static bool state_restored(void *user);

	core::JitAlloc jit_{};
	uint64_t rom_id_{};

	WaveImage wave_;

	uint32_t cpu_overshoot_{};
	Panel panel_{};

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
