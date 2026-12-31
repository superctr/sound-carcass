#ifndef SCEMU_W03R_H
#define SCEMU_W03R_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include "scemu/scemu.h"
#include "analog/korg_out.h"
#include "board/board.h"
#include "board/board_shared.h"
#include "core/bus.h"
#include "core/jit.h"
#include "core/midi_queue.h"
#include "cpu/v25.h"
#include "dsp/korg_df88.h"
#include "dsp/korg_mde.h"
#include "dsp/korg_tg88.h"
#include "periph/korg_mute.h"
#include "periph/lcd.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::board
{

/* The Korg 03R/W Music Synthesizer Module (1991):
 *   CPU      NEC uPD70325 V25+, 20 MHz crystal, 10 MHz
 *   memory   2 x 32 KB battery SRAM at 00000 and 10000; a memory card in 32 KB windows at 08000; 256 KB of EPROM at
 *            80000 and again at C0000
 *   sound    TG88, DF88 and MDE (the 01/W's without the WS89): 32 voices, four outputs at 31250 Hz; five 1 MB wave ROMs
 *            in three banks, one 16 bits wide and two 12; a PCM card
 *   panel    HD44780 16 x 2 display on ports 0 and 2; ten keys on port T; six lamps and a 16-dot MIDI module on an
 *            M66312 shift register
 *   MIDI     the V25+'s serial channel 0, 31250 baud; channel 1 the remote editor's port, unconnected
 * A frame is one sample: the CPU runs its 320 clocks, then the chips one frame. */

constexpr uint32_t W03R_SAMPLE_RATE = 31250u;
constexpr uint32_t W03R_CPU_CLOCK = 10000000u;
constexpr uint32_t W03R_FRAME_CLOCKS = W03R_CPU_CLOCK / W03R_SAMPLE_RATE;
constexpr uint32_t W03R_ROM_SIZE = 0x40000u;
constexpr uint32_t W03R_SRAM_SIZE = 0x8000u;
constexpr uint32_t W03R_NVRAM_SIZE = 2 * W03R_SRAM_SIZE;
constexpr uint32_t W03R_CARD_SIZE = 0x8000u;
constexpr uint32_t W03R_CARD_WINDOWS = 4;
constexpr size_t W03R_WAVE_CHIP_SIZE = 0x100000u;
constexpr int W03R_WAVE_CHIPS = 5;
constexpr uint32_t W03R_BANK_WORDS = 0x100000u;
constexpr int W03R_BANKS = 3;
constexpr int W03R_CARD_BANKS = 8;
constexpr uint32_t W03R_SETTLE_SECONDS = 1u;

class W03r final : public Board, public Slots
{
public:
	static const BoardType type;
	static const char *validate_roms(const scemu_roms_t *roms);
	static std::unique_ptr<Board> create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error);
	W03r(const W03r &) = delete;
	W03r &operator=(const W03r &) = delete;

	void reset() override;
	void run_frame() override;
	bool idle() const override;
	void button(scemu_button_t button, bool down) override;
	uint32_t leds() const override;
	bool has_factory_reset() const override { return true; }
	bool factory_reset() override;
	bool memory_damaged() const override { return blank_ram_; }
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

	/* the factory sounds' restore on a blank memory: the steps of the test mode the board takes, for tests */
	enum class Restore { none, tests, keys, done };
	Restore restore() const { return restore_; }

	std::unique_ptr<uint8_t[]> program_rom;
	std::unique_ptr<uint8_t[]> sram;
	cpu::V25 cpu{};
	dsp::KorgTg88 tg{};
	dsp::KorgDf88 df{};
	dsp::KorgMde mde{};
	analog::Stage analog_out{};
	periph::KorgMute mute{};
	periph::Lcd hd44780{};
	MemoryCard<W03R_CARD_SIZE * W03R_CARD_WINDOWS> card;

private:
	W03r();
	bool init(const scemu_roms_t *roms, const scemu_config_t *config);
	void power_chips();
	void port_written(int port, uint8_t pins);
	uint8_t pt_read(unsigned vref) const;
	uint8_t keys_read() const;
	void lcd_catch_up();
	uint32_t card_address(uint32_t address) const;
	void restore_step();
	bool blank() const;
	void enable_exclusive();
	static uint8_t bus_read8(void *user, uint32_t address);
	static void bus_write8(void *user, uint32_t address, uint8_t data);
	static uint8_t bus_read_port(void *user, int port);
	static void bus_write_port(void *user, int port, uint8_t latch, uint8_t outputs);
	static uint8_t bus_read_pt(void *user, unsigned vref);
	static void bus_uart_tx(void *user, int channel, uint8_t data);
	static bool midi_take(void *user, int port, uint8_t byte);
	static bool state_restored(void *user);

	analog::Linear analog_model_{};
	core::JitAlloc jit_{};
	core::Space wave_space_{};
	std::unique_ptr<uint16_t[]> banks_;
	std::unique_ptr<uint16_t[]> pcm_;
	uint64_t base_id_{}, rom_id_{}, pcm_id_{};
	bool blank_ram_{};
	/* a blank memory's MIDI defaults, set once the OS has filled it */
	bool defaults_pending_{};
	uint32_t midi_filter_{}, midi_filter_stored_{};

	/* the ports' pins as the CPU drives them */
	uint8_t p0_ = 0xff, p1_ = 0xff, p2_ = 0xff;
	/* the M66312's shift register and its latched outputs */
	uint32_t shift_{}, lamps_{};
	/* the keys down, a bit each in the order of scemu's buttons for the matrix: see KEYS */
	uint16_t keys_{};
	/* the keys the factory restore holds or presses, beside the user's */
	uint16_t held_{};
	/* keys let go before their least hold, still down; when each key last went down */
	uint16_t letting_go_{};
	std::array<uint64_t, 10> down_at_{};
	uint64_t lcd_clock_{};

	Restore restore_ = Restore::none;
	uint64_t restore_at_{};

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
