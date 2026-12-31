#ifndef SCEMU_M1R_H
#define SCEMU_M1R_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include "scemu/scemu.h"
#include "analog/korg_out.h"
#include "board/board.h"
#include "board/board_shared.h"
#include "core/bus.h"
#include "core/idle.h"
#include "core/jit.h"
#include "core/midi_queue.h"
#include "cpu/v50.h"
#include "dsp/korg_mde.h"
#include "dsp/korg_tg.h"
#include "dsp/korg_vdf.h"
#include "periph/korg_mute.h"
#include "periph/lcd.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::board
{

/* The Korg M1R Music Workstation module (1988):
 *   CPU      NEC uPD70216 V50, 32 MHz crystal, CLKOUT 8 MHz
 *   memory   64 KB battery SRAM at 00000, 128 KB of EPROM at E0000, a 32 KB memory card on the even bytes from 50000
 *   sound    TG I and TG II with 4 MB of 16-bit wave ROM and a PCM card, two VDFs, the MDE: four outputs at 31250 Hz
 *   panel    CXD1095 PIO: HD44780 LCD of 2 x 40, 37 keys, 15 lamps; the VALUE knob on an M58990 A/D
 *   MIDI     the V50's serial unit, 31250 baud
 * A frame is one sample: the V50 runs its 256 clocks, then the chips one frame. */

constexpr uint32_t M1R_SAMPLE_RATE = 31250u;
constexpr uint32_t M1R_CPU_CLOCK = 8000000u;
constexpr uint32_t M1R_FRAME_CLOCKS = M1R_CPU_CLOCK / M1R_SAMPLE_RATE;
constexpr uint32_t M1R_ROM_SIZE = 0x20000u;
constexpr uint32_t M1R_RAM_SIZE = 0x10000u;
constexpr uint32_t M1R_TABLE_SIZE = 0x10000u;
constexpr uint32_t M1R_WAVE_WORDS = 0x200000u;
constexpr uint32_t M1R_PCM_CARD_WORDS = 0x80000u;
constexpr uint32_t M1R_CARD_SIZE = 0x8000u;
constexpr uint32_t M1R_SETTLE_SECONDS = 1u;
constexpr int M1R_KEY_LINES = 7;

class M1r final : public Board, public Slots
{
public:
	static const BoardType type;
	static const char *validate_roms(const scemu_roms_t *roms);
	static std::unique_ptr<Board> create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error);
	M1r(const M1r &) = delete;
	M1r &operator=(const M1r &) = delete;

	void reset() override;
	void run_frame() override;
	bool idle() const override;
	void button(scemu_button_t button, bool down) override;
	void control_set(int number, int value) override;
	int control_get(int number) const override;
	uint32_t leds() const override;
	bool has_factory_reset() const override { return factory_ != nullptr; }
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

	//! The board's I/O space, as the CPU reaches it.
	uint8_t io_read(uint16_t port);
	void io_write(uint16_t port, uint8_t data);

	std::unique_ptr<uint8_t[]> program_rom;
	std::unique_ptr<uint8_t[]> ram;
	std::unique_ptr<uint8_t[]> tables;
	std::unique_ptr<uint16_t[]> wave;
	/* the page of the wave space whose upper half is the PCM card */
	std::unique_ptr<uint16_t[]> card_page;
	cpu::V50 cpu{};
	dsp::KorgTg tg{};
	dsp::KorgVdf vdf[2]{};
	dsp::KorgMde mde{};
	analog::Stage analog_out{};
	periph::KorgMute mute{};
	periph::Lcd hd44780{};
	MemoryCard<M1R_CARD_SIZE> card;

private:
	M1r();
	bool init(const scemu_roms_t *roms, const scemu_config_t *config);
	bool blank() const;
	void enable_exclusive();
	void power_chips();
	uint8_t keys_selected() const;
	uint8_t converter(int channel) const;
	uint8_t pio_read(int port);
	void pio_write(int port, uint8_t data);
	void pio_out(int port);
	void update_rom_id();
	static uint8_t bus_read8(void *user, uint32_t address);
	static void bus_write8(void *user, uint32_t address, uint8_t data);
	static uint8_t bus_in8(void *user, uint16_t port);
	static void bus_out8(void *user, uint16_t port, uint8_t data);
	static void bus_tout(void *user, int counter, bool level);
	static void bus_uart_tx(void *user, uint8_t data);
	static bool midi_take(void *user, int port, uint8_t byte);
	static bool state_restored(void *user);

	analog::Linear analog_model_{};
	core::JitAlloc jit_{};
	core::IdleProbe idle_;
	core::Space wave_space_{};
	uint64_t base_id_{}, rom_id_{}, pcm_id_{};
	bool pcm_present_{};
	std::unique_ptr<uint8_t[]> factory_;  /* the battery memory with the factory sounds, where the host has it */
	const uint16_t *filter_at_{};         /* where the program keeps its MIDI filter, for an editor */
	bool blank_ram_{};
	bool defaults_pending_{};             /* EXCL to set once a blank memory's first boot is done */

	uint8_t pio_latch_[5]{};
	uint8_t pio_input_[5]{};              /* a bit a line set for input */
	uint8_t keys_[M1R_KEY_LINES]{};       /* pressed, a bit a switch of the line */
	uint16_t lamps_{};
	uint16_t midi_lamp_{};                /* the frames the MIDI lamp stays lit */
	uint16_t value_ = 512;                /* the VALUE knob, 0 to 1023, in the middle at first, kept through a reset */
	uint8_t adc_{};
	bool adc_start_{};
	bool lcd_enable_{};
	uint8_t lcd_bus_{};                   /* what the LCD drives while it is read */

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
