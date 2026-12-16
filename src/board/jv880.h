#ifndef SCEMU_JV880_H
#define SCEMU_JV880_H

#include <cstdint>
#include <cstddef>
#include <memory>
#include "scemu/scemu.h"
#include "board/board.h"
#include "board/board_shared.h"
#include "cpu/h8500.h"
#include "dsp/gp.h"
#include "core/bus.h"
#include "periph/lcd.h"
#include "core/midi_queue.h"
#include "core/jit.h"
#include "analog/jv880_out.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::board
{

/* The JV-880 board.  One output pair of the GP-4 as the firmware sets it up (28 voices at double rate,
 * 64 kHz) is the unit of time: the H8/532 runs its 156.25 cycles, and the chip runs the frames its
 * 362.5 clocks complete, whatever its voice count, so the time before the firmware sets it is right too. */

#define JV880_SAMPLE_RATE 64000u
/* phi is 10 MHz, the chip's clock 23.2 MHz */
#define JV880_H8_QUARTERS_PER_FRAME 625u
#define JV880_GP_HALF_CLOCKS_PER_FRAME 725u

#define JV880_INTERNAL_ROM_SIZE 0x8000
#define JV880_PROGRAM_ROM_SIZE 0x40000
#define JV880_WAVE_ROM_SIZE 0x400000
#define JV880_WAVE_SPACE_SIZE 0x1000000
/* 2 MB chip selects: the internal ROMs on 0 and 1, the PCM card on 2, the expansion board's four on 3 to 6 */
#define JV880_PCM_BASE 0x400000u
#define JV880_PCM_SIZE 0x200000u
#define JV880_EXP_BASE 0x600000u
#define JV880_EXP_SIZE 0x800000u
#define JV880_SOCKET_EXP 0
#define JV880_SOCKET_PCM 1
#define JV880_SOCKETS 2
#define JV880_RAM_SIZE 0x6000
#define JV880_EXT_RAM_SIZE 0x20000
#define JV880_SRAM_SIZE 0x8000
#define JV880_DATA_CARD_SIZE 0x8000u
#define JV880_MIDI_PORTS 1
#define JV880_SETTLE_SECONDS 4u

/* the DATA dial is polled every 2 ms */
#define JV880_DIAL_FRAMES 128u

class Jv880 final : public Board, public Slots
{
public:
	static const BoardType type;
	static constexpr uint32_t CARD_SIZES[1] = { JV880_DATA_CARD_SIZE };
	static const char *validate_roms(const scemu_roms_t *roms);
	static std::unique_ptr<Board> create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error);
	Jv880(const Jv880 &) = delete;
	Jv880 &operator=(const Jv880 &) = delete;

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
	void read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width) override;
	Slots *slots() override { return this; }
	DataCard *data_card() override { return &card; }

	std::unique_ptr<uint8_t[]> internal_rom;
	std::unique_ptr<uint8_t[]> program_rom;
	std::unique_ptr<uint8_t[]> wave;
	std::unique_ptr<uint8_t[]> ram;
	std::unique_ptr<uint8_t[]> ext_ram;
	std::unique_ptr<uint8_t[]> sram;
	cpu::H8500 cpu{};
	core::Space wave_space{};              /* the wave ROMs' bus as the board answers it */
	dsp::Gp gp{};
	periph::Lcd hd44780{};
	MemoryCard<JV880_DATA_CARD_SIZE> card{CARD_SIZES, 1, "the JV-880 takes an M-256E memory card, 32 KB"};
	analog::Stage analog_out{};

private:
	Jv880() = default;
	bool init(const scemu_roms_t *roms, const scemu_config_t *config);
	bool sram_blank() const;
	void ga_int(int source);
	uint8_t ga_read(uint32_t offset);
	void lamp_scan(uint8_t was_select);
	void ga_write(uint32_t offset, uint8_t data);
	bool card_status_selected() const;
	uint8_t card_read(uint32_t offset) const;
	void update_rom_id();
	void dial_poll();
	static void gp_irq(void *user, bool state);
	static uint8_t bus_read8(void *user, uint32_t address);
	static void bus_write8(void *user, uint32_t address, uint8_t data);
	static uint16_t bus_read16(void *user, uint32_t address);
	static void bus_write16(void *user, uint32_t address, uint16_t data);
	static uint8_t bus_read_port(void *user, int port);
	static void bus_write_port(void *user, int port, uint8_t data, uint8_t ddr);
	static uint16_t bus_read_adc(void *user, int channel);
	static void bus_sci_tx(void *user, int channel, uint8_t byte);
	static bool midi_take(void *user, int port, uint8_t byte);
	static bool state_restored(void *user);

	core::JitAlloc jit_{};
	uint64_t base_id_{};
	uint64_t rom_id_{};
	uint64_t socket_id_[JV880_SOCKETS]{};
	bool socket_present_[JV880_SOCKETS]{};
	uint64_t pcm_out_until_{};          /* the frame up to which the PCM slot reads empty, after one card replaces another */
	bool blank_sram_{};

	uint32_t cpu_quarters_{};
	uint32_t gp_half_clocks_{};
	int32_t cpu_overshoot_{};
	int gp_pair_{};
	analog::Jv880Out analog_model_{};
	scemu_lcd_t lcd_view_{};

	uint8_t ga_enable_{};
	uint8_t ga_trigger_{};
	uint8_t panel_select_{};
	bool gp_irq_{};
	uint8_t keys_[3]{};
	uint8_t port7_out_{};
	uint8_t port7_ddr_{};
	uint8_t lamp_lines_[2]{};
	uint8_t lamps_[2]{};
	int32_t dial_pending_{};
	uint32_t dial_frames_{};

	uint64_t frame_{};
	uint64_t stable_since_{};
	uint8_t lcd_seen_[80]{};
	core::MidiQueue midi_{};
	scemu_midi_out_fn midi_out_{};
	void *midi_out_user_{};
};
}

#endif
