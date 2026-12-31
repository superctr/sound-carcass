#ifndef SCEMU_JV1080_H
#define SCEMU_JV1080_H

#include <cstdint>
#include <cstddef>
#include "scemu/scemu.h"
#include "board/board.h"
#include "board/board_shared.h"
#include "scemu/scemu.h"
#include "cpu/sh2.h"
#include "dsp/xp.h"
#include "core/bus.h"
#include "periph/lcd.h"
#include "core/midi_queue.h"
#include "core/jit.h"
#include "analog/jv1080_out.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::board
{

/* The JV-1080 board.  One frame of the XP's sample clock is the unit of time: the SH7034
 * runs its 625 cycles, the gate array ticks, and the XP produces its sample. */

#define JV1080_SAMPLE_RATE 32000u
#define JV1080_SH1_CLOCK 20000000u
#define JV1080_CYCLE_QUARTERS_PER_FRAME 2500u

#define JV1080_BOOT_ROM_SIZE 0x10000
#define JV1080_PROGRAM_ROM_SIZE 0x100000
#define JV1080_WAVE_ROM_SIZE 0x800000
#define JV1080_WAVE_SPACE_SIZE 0x8000000
#define JV1080_RAM_SIZE 0x20000
#define JV1080_SRAM_SIZE 0x10000
#define JV1080_OUTPUTS 3
#define JV1080_MIDI_PORTS 1
#define JV1080_SETTLE_SECONDS 4u

#define JV1080_PCM_BASE 0x1000000u
#define JV1080_PCM_SIZE 0x800000u
#define JV1080_SRJV80_BASE 0x2000000u
#define JV1080_SRJV80_STRIDE 0x1000000u
#define JV1080_SRJV80_SIZE 0x800000u
#define JV1080_BOARDS (SCEMU_SRJV80_SLOTS + SCEMU_PCM_SLOTS)

#define JV1080_DISPLAY_REQUEST_CYCLES 800u
#define JV1080_TICK_A_FRAMES 32u
#define JV1080_TICK_B_FRAMES 8000u
#define JV1080_TICK_C_FRAMES 320u
#define JV1080_KEY_FIFO 16
#define JV1080_DATA_CARD_MAX 0x10000u

class Jv1080 final : public Board, public Slots
{
public:
	static const BoardType type;
	static constexpr uint32_t CARD_SIZES[2] = { 0x8000, JV1080_DATA_CARD_MAX };
	static const char *validate_roms(const scemu_roms_t *roms);
	static std::unique_ptr<Board> create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error);
	Jv1080(const Jv1080 &) = delete;
	Jv1080 &operator=(const Jv1080 &) = delete;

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
	//! The CPU cycles between the display's DMA requests (a test shortens them).
	void set_display_period(uint32_t cycles) { display_period_ = cycles; }
	analog::Stage *analog() override;
	core::MidiQueue *midi() override;
	void set_midi_out(scemu_midi_out_fn fn, void *user) override;
	const scemu_lcd_t *lcd() override;
	void lcd_ack() override;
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
	periph::Lcd hd44780{};
	MemoryCard<JV1080_DATA_CARD_MAX> card{CARD_SIZES, 2, "memory cards are 32 KB (M-256E) or 64 KB (M-512E)"};
	analog::Stage analog_out{};

	struct Ga
	{
		uint8_t config[16];
		uint8_t leds[8];
		uint16_t pending;
		uint8_t scan_state[4];
		uint8_t port_out;
		uint8_t encoder_state;
		int16_t encoder_delta;
		uint8_t fifo[JV1080_KEY_FIFO];
		uint8_t head;
		uint8_t tail;
		uint8_t keys[4];
		uint8_t direct[2];
		uint8_t dial;
		int32_t dial_pending;
		uint32_t tick_a;
		uint32_t tick_b;
		uint32_t tick_c;
	};

private:
	Jv1080() = default;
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
	static void xp_irq(void *user, bool state);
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

	uint64_t board_id_[JV1080_BOARDS]{};
	bool board_present_[JV1080_BOARDS]{};
	uint64_t pcm_out_until_{};          /* the frame up to which the PCM slot reads empty, after one card replaces another */
	bool blank_sram_{};


	uint32_t cpu_overshoot_{};
	uint32_t cycle_quarters_{};
	uint32_t display_cycles_{};
	uint32_t display_period_{};
	scemu_lcd_t lcd_view_{};
	Ga ga_{};

	uint64_t frame_{};
	analog::Phased analog_model_{};
	uint64_t stable_since_{};
	uint8_t lcd_seen_[80]{};
	Sh2Midi midi_{};
};



}

#endif
