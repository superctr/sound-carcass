#ifndef SCEMU_WSSR_H
#define SCEMU_WSSR_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include "scemu/scemu.h"
#include "analog/korg_out.h"
#include "board/board.h"
#include "board/ws_shared.h"
#include "core/bus.h"
#include "core/jit.h"
#include "core/midi_queue.h"
#include "cpu/h16.h"
#include "dsp/korg_df88.h"
#include "dsp/korg_mde.h"
#include "dsp/korg_tg88.h"
#include "periph/i8255.h"
#include "periph/lcd.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::board
{

/* The Korg Wavestation SR (1992):
 *   CPU      Hitachi HD641016 (H16), 20 MHz crystal, 10 MHz clock
 *   memory   128 KB of battery-backed RAM at 000000 (the program ROM there until the CPU first reaches its own place);
 *            512 KB of EPROM at C00000; the PROG card, 32 KB, at 080000 on the high byte lane, its detect on DCD0
 *   sound    TG88 at 100000, DF88 at 180000 (its output shift strapped to 6), MDE at 280000: 32 voices, four outputs at
 *            31250 Hz; four 1 MB wave ROMs, two 8 bits wide on the high byte and two 16; the PCM card at wave words
 *            000000 (the OS's 800000), its detect on DCD1, low with a card
 *   panel    an 8255-type port at 200000 on the high byte lane: A the HD44780 16 x 2 display's data, B its RS, R/W
 *            and E, four lamps (MULTI lit while PERF's bit is low) and the mute, C a 4 x 4 key matrix; CTS0 and CTS1
 *            the batteries' checks, held good
 *   MIDI     ASCI0, 31250 baud
 * A frame is one sample: the H16 runs its 320 clocks, then the chips one frame. */

constexpr uint32_t WSSR_ROM_SIZE = 0x80000u;
constexpr size_t WSSR_WAVE_CHIP_SIZE = 0x100000u;
constexpr int WSSR_WAVE_CHIPS = 4;
constexpr int WSSR_COLUMNS = 16;

class Wssr final : public Board, public Slots
{
public:
	static const BoardType type;
	static const char *validate_roms(const scemu_roms_t *roms);
	static std::unique_ptr<Board> create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error);
	Wssr(const Wssr &) = delete;
	Wssr &operator=(const Wssr &) = delete;

	void reset() override;
	void run_frame() override;
	bool idle() const override;
	void button(scemu_button_t button, bool down) override;
	uint32_t leds() const override;
	bool memory_damaged() const override { return blank_ram_; }
	void state_register(core::StateRegistry *reg) override;
	uint64_t frame() const override;
	uint64_t rom_id() const override;
	uint32_t sample_rate() const override;
	int output_count() const override;
	int32_t output(int pair, int channel) const override;
	int output_phases() const override;
	int32_t output_at(int pair, int channel, int phase) const override;
	core::MidiQueue *midi() override;
	void set_midi_out(scemu_midi_out_fn fn, void *user) override;
	const scemu_lcd_t *lcd() override;
	void lcd_ack() override;
	scemu_display_kind_t display_kind() const override;
	size_t nvram_size() const override;
	size_t nvram_get(void *buffer, size_t size) const override;
	bool nvram_set(const void *buffer, size_t size) override;
	void read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width) override;
	const char *set_board(scemu_slot_kind_t kind, int slot, const void *image, size_t size) override;
	bool has_board(scemu_slot_kind_t kind, int slot) const override;
	Slots *slots() override { return this; }
	DataCard *data_card() override { return &card; }
	analog::Stage *analog() override;

	/* port B as the lamps and the display read it */
	uint8_t panel() const { return panel_; }
	bool muted() const { return (panel_ & 0x80) != 0; }

	std::unique_ptr<uint8_t[]> program_rom;
	std::unique_ptr<uint8_t[]> ram;
	cpu::H16 cpu{};
	dsp::KorgTg88 tg{};
	dsp::KorgDf88 df{};
	dsp::KorgMde mde{};
	periph::I8255 ppi{};
	periph::Lcd hd44780{};
	WsProgCard card;
	/* the outputs as the jacks have them, the MDE's words through the mute */
	std::array<int32_t, 4> out{};
	/* with the analog stage, the frame's samples a phase each; out is the last */
	std::array<std::array<int32_t, 4>, analog::KORG_OUT_PHASES> phased{};
	/* the A/D's output stage, the SR's own not being drawn; the mute a switch after it */
	analog::Stage analog_out{};

private:
	Wssr();
	bool init(const scemu_roms_t *roms, const scemu_config_t *config);
	void power_chips();
	void map_memory();
	void boot(uint32_t address);
	void card_lines();
	void lcd_catch_up();
	void panel_write(uint8_t data);
	uint8_t keys_read() const;
	uint16_t chip_read(uint32_t address);
	void chip_write(uint32_t address, uint16_t data, uint16_t mask);
	static uint8_t ppi_in(void *user, int port);
	static void ppi_out(void *user, int port, uint8_t data);
	static uint8_t bus_read8(void *user, uint32_t address);
	static void bus_write8(void *user, uint32_t address, uint8_t data);
	static uint16_t bus_read16(void *user, uint32_t address);
	static void bus_write16(void *user, uint32_t address, uint16_t data);
	static void bus_txd(void *user, int channel, bool level);
	static bool midi_take(void *user, int port, uint8_t byte);
	static bool state_restored(void *user);

	core::JitAlloc jit_{};
	analog::Linear analog_model_{};
	WsWaves waves_{};
	bool blank_ram_{};
	/* a blank memory's MIDI defaults, set once its first boot is done */
	bool defaults_pending_{};
	const WsMidiDefaults *midi_defaults_{};
	uint64_t rom_id_{};

	bool booted_{};
	/* the keys down, a bit each by row * 4 + column */
	uint16_t keys_{};
	/* the port's lines: B to the display and the lamps, C's upper half the rows; the display's data pins */
	uint8_t panel_{};
	uint8_t rows_{};
	uint8_t db_{};
	/* the CPU's clock the display was last brought up to */
	uint64_t lcd_clock_{};
	WsMidi midi_line_{};

	uint64_t frame_{};
	uint64_t stable_since_{};
	std::array<uint8_t, 80> lcd_seen_{};
	scemu_lcd_t lcd_view_{};
	core::MidiQueue midi_{};
	scemu_midi_out_fn midi_out_{};
	void *midi_out_user_{};
};

}

#endif
