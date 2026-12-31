#ifndef SCEMU_JV2080_H
#define SCEMU_JV2080_H

#include <cstdint>
#include <cstddef>
#include "scemu/scemu.h"
#include "board/board.h"
#include "board/board_shared.h"
#include "cpu/sh2.h"
#include "dsp/xp.h"
#include "core/bus.h"
#include "core/midi_queue.h"
#include "core/jit.h"
#include "dsp/csp.h"
#include "periph/sed1335.h"
#include "analog/sc88_out.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::board
{

/* The JV-2080 board.  One frame of the sample clock is the unit of time: the SH7034 runs its 625 cycles, the gate
 * array ticks, the XP produces its sample and the CSP-2, on the XP's port A, runs the three EFX. */

#define JV2080_SAMPLE_RATE 32000u
#define JV2080_SH1_CLOCK 20000000u
#define JV2080_CYCLE_QUARTERS_PER_FRAME 2500u
/* the flash is area 6, a state and three long waits a bus cycle (WCR3 = 9000) */
#define JV2080_FLASH_AREA 6
#define JV2080_FLASH_STATES 4
/* the DRAM is area 1 (BCR = 8000), 16 bits, long pitch, RAS up (DCR = 1500): a precharge, a row and two column
 * states a cycle, a long's second cycle on the open row its two column states alone */
#define JV2080_DRAM_AREA 1
#define JV2080_DRAM_CYCLE 4
#define JV2080_DRAM_PAGE 2
/* the SRAM is area 2, 8 bits, a state and one long wait a cycle (WCR3 = 9000) */
#define JV2080_SRAM_AREA 2
#define JV2080_SRAM_CYCLE 2

#define JV2080_BOOT_ROM_SIZE 0x10000
#define JV2080_PROGRAM_ROM_SIZE 0x200000
#define JV2080_WAVE_ROM_SIZE 0x800000
#define JV2080_WAVE_SPACE_SIZE 0x8000000
#define JV2080_RAM_SIZE 0x80000
#define JV2080_SRAM_SIZE 0x10000
#define JV2080_OUTPUTS 3
#define JV2080_MIDI_PORTS 1
#define JV2080_SETTLE_SECONDS 4u

#define JV2080_SLOTS 8
#define JV2080_SRJV80_SIZE 0x800000u
#define JV2080_SCREEN_WIDTH 320
#define JV2080_SCREEN_HEIGHT 80
#define JV2080_SED_MEMORY 0x2000u
#define JV2080_CSP_SLOTS 1024u
#define JV2080_CSP_ERAM_BITS 20u
#define JV2080_EFX_WORDS 6
#define JV2080_EFX_CHANNEL 18

#define JV2080_TICK_A_FRAMES 32u
#define JV2080_TICK_B_FRAMES 8000u
#define JV2080_TICK_C_FRAMES 320u
#define JV2080_KEY_FIFO 16
#define JV2080_DATA_CARD_MAX 0x10000u

class Jv2080 final : public Board, public Slots
{
public:
	static const BoardType type;
	static constexpr uint32_t CARD_SIZES[2] = { 0x8000, JV2080_DATA_CARD_MAX };
	static const char *validate_roms(const scemu_roms_t *roms);
	static std::unique_ptr<Board> create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error);
	Jv2080(const Jv2080 &) = delete;
	Jv2080 &operator=(const Jv2080 &) = delete;

	const char *set_board(scemu_slot_kind_t kind, int slot, const void *image, size_t size) override;
	bool has_board(scemu_slot_kind_t kind, int slot) const override;
	void reset() override;
	void run_frame() override;
	bool idle() const override;
	void button(scemu_button_t button, bool down) override;
	void dial(int steps) override;
	uint32_t leds() const override;
	bool has_factory_reset() const override { return true; }
	bool factory_reset() override;
	void state_register(core::StateRegistry *reg) override;
	uint64_t frame() const override;
	uint64_t rom_id() const override;
	uint32_t sample_rate() const override;
	int output_count() const override;
	int32_t output(int pair, int channel) const override;
	int output_phases() const override;
	int32_t output_at(int pair, int channel, int phase) const override;
	analog::Stage *analog() override;
	core::MidiQueue *midi() override;
	void set_midi_out(scemu_midi_out_fn fn, void *user) override;
	const scemu_lcd_t *lcd() override;
	bool bitmap(uint8_t *frame) override;
	core::Size bitmap_size() const override;
	uint32_t bitmap_generation() const override;
	scemu_display_kind_t display_kind() const override;
	bool memory_damaged() const override;
	size_t nvram_size() const override;
	size_t nvram_get(void *buffer, size_t size) const override;
	bool nvram_set(const void *buffer, size_t size) override;
	int unit_setting(const char *key) const override;
	const char *set_unit_setting(const char *key, int value) override;
	void read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width) override;
	Slots *slots() override { return this; }
	DataCard *data_card() override { return &card; }

	std::unique_ptr<uint8_t[]> boot_rom;
	std::unique_ptr<uint8_t[]> program_rom;
	std::unique_ptr<uint8_t[]> wave;
	std::unique_ptr<uint8_t[]> ram;
	std::unique_ptr<uint8_t[]> sram;
	cpu::Sh2 cpu{};
	core::Space wave_space{};              /* the wave ROMs' bus as the board answers it */
	dsp::Xp xp{};
	dsp::Csp csp{};
	periph::Sed1335 sed{};
	MemoryCard<JV2080_DATA_CARD_MAX> card{CARD_SIZES, 2, "memory cards are 32 KB (M-256E) or 64 KB (M-512E)"};
	analog::Stage analog_out{};

	struct Ga
	{
		uint8_t config[16];
		uint8_t leds[16];
		uint16_t pending;
		uint8_t scan_state[8];
		uint8_t port_out[2];
		uint8_t encoder_state;
		int16_t encoder_delta;
		uint8_t fifo[JV2080_KEY_FIFO];
		uint8_t head;
		uint8_t tail;
		uint8_t keys[8];
		uint8_t direct;
		uint8_t dial;
		int32_t dial_pending;
		uint32_t tick_a;
		uint32_t tick_b;
		uint32_t tick_c;
	};

private:
	Jv2080() = default;
	bool init(const scemu_roms_t *roms, const scemu_config_t *config);
	bool sram_blank() const;
	void ga_update();
	void ga_raise(int source);
	void key_queue(uint8_t code);
	void ga_reset();
	uint8_t ga_read(uint32_t reg);
	void ga_write(uint32_t reg, uint8_t data);
	void ga_scan();
	void ga_frame();
	uint8_t card_status() const;
	void update_rom_id();
	bool screen_shows(const char *text) const;
	static bool panel_shows(void *user, const char *text);
	static void xp_irq(void *user, bool state);
	static int32_t xp_port_a_in(void *user, int strobe);
	static uint8_t bus_read8(void *user, uint32_t address);
	static uint16_t bus_read16(void *user, uint32_t address);
	static void bus_write8(void *user, uint32_t address, uint8_t data);
	static void bus_write16(void *user, uint32_t address, uint16_t data);
	static uint16_t bus_read_port(void *user, int port);
	static uint16_t bus_read_adc(void *user, int channel);
	static void bus_sci_tx(void *user, int channel, uint8_t byte);
	static bool state_restored(void *user);

	core::JitAlloc jit_{};
	uint64_t base_id_{};
	uint64_t rom_id_{};

	uint64_t board_id_[JV2080_SLOTS]{};
	bool board_present_[JV2080_SLOTS]{};
	bool blank_sram_{};

	uint32_t cpu_overshoot_{};
	uint32_t cycle_quarters_{};
	scemu_lcd_t lcd_view_{};
	Ga ga_{};

	uint64_t frame_{};
	analog::Phased analog_model_{};
	uint64_t stable_since_{};
	uint32_t sed_seen_{};
	Sh2Midi midi_{};
};



}

#endif
