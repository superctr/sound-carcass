#ifndef SCEMU_W01R_H
#define SCEMU_W01R_H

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
#include "cpu/v50.h"
#include "dsp/korg_df88.h"
#include "dsp/korg_mde.h"
#include "dsp/korg_tg88.h"
#include "dsp/korg_ws89.h"
#include "periph/korg_ksp_hle.h"
#include "periph/korg_mute.h"
#include "periph/t6963c.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::board
{

/* The Korg 01R/W Music Workstation module (1991):
 *   CPU      NEC uPD70216 V50, 20 MHz crystal, CLKOUT 10 MHz
 *   memory   128 KB DRAM at 00000; battery SRAM, 64 KB at 50000 and the sequencer's 32 KB on the even bytes from 40000; a
 *            memory card on the odd ones, 32 KB banks; 512 KB of EPROM at 80000
 *   sound    TG88, WS89, DF88 and MDE on the memory bus: 32 voices, four outputs at 31250 Hz; 6 MB of wave ROM, two of its
 *            four banks 8 bits wide, and a PCM card
 *   panel    T6963C LCD of 240 x 64; keys, lamps, the VALUE slider and the contrast through a processor on a serial line
 *   MIDI     the V50's serial unit, 31250 baud
 * A frame is one sample: the V50 runs its 320 clocks, then the chips one frame.  The wave ROMs may be the 01/W Pro's
 * instead (the option board): all banks 16 bits wide, and a fifth. */

constexpr uint32_t W01R_SAMPLE_RATE = 31250u;
constexpr uint32_t W01R_CPU_CLOCK = 10000000u;
constexpr uint32_t W01R_FRAME_CLOCKS = W01R_CPU_CLOCK / W01R_SAMPLE_RATE;
constexpr uint32_t W01R_ROM_SIZE = 0x80000u;
constexpr uint32_t W01R_DRAM_SIZE = 0x20000u;
constexpr uint32_t W01R_SRAM_SIZE = 0x10000u;
constexpr uint32_t W01R_SEQUENCER_SIZE = 0x8000u;
constexpr uint32_t W01R_NVRAM_SIZE = W01R_SRAM_SIZE + W01R_SEQUENCER_SIZE;
constexpr uint32_t W01R_SHAPES_SIZE = 0x20000u;
constexpr uint32_t W01R_CARD_SIZE = 0x10000u;
constexpr uint32_t W01R_BANK_WORDS = 0x100000u;
constexpr int W01R_BANKS = 5;
constexpr int W01R_CARD_BANKS = 8;
constexpr int W01R_SCREEN_WIDTH = 240;
constexpr int W01R_SCREEN_HEIGHT = 64;
constexpr uint32_t W01R_SETTLE_SECONDS = 1u;

class W01r final : public Board, public Slots
{
public:
	static const BoardType type;
	static const char *validate_roms(const scemu_roms_t *roms);
	static std::unique_ptr<Board> create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error);
	W01r(const W01r &) = delete;
	W01r &operator=(const W01r &) = delete;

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
	scemu_display_kind_t display_kind() const override;
	bool bitmap(uint8_t *frame) override;
	uint32_t bitmap_generation() const override;
	core::Size bitmap_size() const override;
	size_t nvram_size() const override;
	size_t nvram_get(void *buffer, size_t size) const override;
	bool nvram_set(const void *buffer, size_t size) override;
	void read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width) override;
	const char *set_board(scemu_slot_kind_t kind, int slot, const void *image, size_t size) override;
	bool has_board(scemu_slot_kind_t kind, int slot) const override;
	const char *set_option_board(bool fitted) override;
	bool option_board() const override { return pro_waves_; }
	Slots *slots() override { return this; }
	DataCard *data_card() override { return &card; }

	std::unique_ptr<uint8_t[]> program_rom;
	std::unique_ptr<uint8_t[]> dram;
	std::unique_ptr<uint8_t[]> sram;
	std::unique_ptr<uint8_t[]> sequencer;
	cpu::V50 cpu{};
	dsp::KorgTg88 tg{};
	dsp::KorgWs89 ws{};
	dsp::KorgDf88 df{};
	dsp::KorgMde mde{};
	analog::Stage analog_out{};
	periph::KorgMute mute{};
	periph::KorgKspHle ksp{};
	periph::T6963c t6963c{};
	MemoryCard<W01R_CARD_SIZE> card;

private:
	W01r();
	bool init(const scemu_roms_t *roms, const scemu_config_t *config);
	void power_chips();
	void map_waves();
	void update_rom_id();
	bool blank() const;
	void enable_exclusive();
	void ppi_out();
	uint8_t io_read(uint16_t port);
	void io_write(uint16_t port, uint8_t data);
	uint16_t chip_read(uint32_t address);
	void chip_write(uint32_t address, uint16_t data, uint16_t mask);
	uint32_t card_address(uint32_t address) const;
	static uint8_t bus_read8(void *user, uint32_t address);
	static void bus_write8(void *user, uint32_t address, uint8_t data);
	static uint16_t bus_read16(void *user, uint32_t address);
	static void bus_write16(void *user, uint32_t address, uint16_t data);
	static uint8_t bus_in8(void *user, uint16_t port);
	static void bus_out8(void *user, uint16_t port, uint8_t data);
	static void bus_tout(void *user, int counter, bool level);
	static void bus_uart_tx(void *user, uint8_t data);
	static bool midi_take(void *user, int port, uint8_t byte);
	static bool state_restored(void *user);

	analog::Linear analog_model_{};
	core::JitAlloc jit_{};
	core::Space wave_space_{};
	/* the banks at their full width, where the Pro's chips gave them, and as the rack's sockets hold them */
	std::unique_ptr<uint16_t[]> pro_, rack_;
	std::unique_ptr<uint16_t[]> pcm_;
	uint32_t pcm_words_{};
	std::unique_ptr<uint8_t[]> cg_rom_;
	std::unique_ptr<uint16_t[]> shapes_;
	std::unique_ptr<uint8_t[]> factory_;
	bool blank_ram_{};
	bool defaults_pending_{};               /* EXCL to set once a blank memory's first boot is done */
	bool has_pro_{}, pro_waves_{};
	uint64_t base_id_{}, rom_id_{}, pcm_id_{};

	uint8_t ppi_b_{}, ppi_c_{};
	uint16_t value_ = 512;                /* the VALUE slider, 0 to 1023, in the middle at first, kept through a reset */

	uint64_t frame_{};
	uint64_t stable_since_{};
	uint32_t screen_seen_{};
	core::MidiQueue midi_{};
	scemu_midi_out_fn midi_out_{};
	void *midi_out_user_{};
};

}

#endif
