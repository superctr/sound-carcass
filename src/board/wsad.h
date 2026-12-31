#ifndef SCEMU_WSAD_H
#define SCEMU_WSAD_H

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
#include "periph/korg_mute.h"
#include "periph/korg_ws_ksp_hle.h"
#include "periph/t6963c.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::board
{

/* The Korg Wavestation A/D (1991):
 *   CPU      Hitachi HD641016 (H16), 20 MHz crystal, 10 MHz clock
 *   memory   128 KB of battery-backed RAM at 000000 (the program ROM there until the CPU first reaches its own place);
 *            256 KB of EPROM at C00000; the PROG card, 32 KB, at 040000 on the high byte lane, its detect on DCD0
 *   sound    TG88 at 080000, DF88 at 0C0000 (its output shift strapped to 7), MDE at 140000: 32 voices, four outputs at
 *            31250 Hz; 2 MB of base wave ROM and the 2 MB of the EX ROMs, each two 8-bit chips on the high byte and a
 *            16-bit pair; the PCM card at wave words A00000 (the OS's 200000), its detect on DCD1
 *   panel    T6963C LCD of 240 x 64 at 100000 (data) and 104000 (command); 27 keys, the joystick, the pedals and the
 *            two lamps through a panel processor on ASCI1; the VALUE encoder on CTS0 and CTS1
 *   MIDI     ASCI0, 31250 baud
 *   inputs   INPUT 1 and 2 through an AK5339 at 31250 Hz, latched onto the wave bus by 74HC595s: every word of
 *            180000-1BFFFF input 1's last sample, of 1C0000-1FFFFF input 2's, 15 bits as a 16-bit wave ROM's top 15
 *   outputs  PCM54HP into four sample-and-holds, two low-passes and a muting JFET an output; the analog stage an option
 * A frame is one sample: the H16 runs its 320 clocks, then the chips one frame. */

constexpr uint32_t WSAD_SAMPLE_RATE = WS_SAMPLE_RATE;
constexpr uint32_t WSAD_CPU_CLOCK = WS_CPU_CLOCK;
constexpr uint32_t WSAD_FRAME_CLOCKS = WS_FRAME_CLOCKS;
constexpr uint32_t WSAD_ROM_SIZE = 0x40000u;
constexpr uint32_t WSAD_RAM_SIZE = WS_RAM_SIZE;
constexpr size_t WSAD_WAVE_CHIP_SIZE = 0x80000u;
constexpr int WSAD_WAVE_CHIPS = 8;
constexpr uint32_t WSAD_BANK_WORDS = WS_BANK_WORDS;
constexpr int WSAD_SCREEN_WIDTH = 240;
constexpr int WSAD_SCREEN_HEIGHT = 64;
/* control_set's numbers: the panel processor's channels */
constexpr int WSAD_CONTROL_JOYSTICK_X = 2;
constexpr int WSAD_CONTROL_JOYSTICK_Y = 3;
constexpr int WSAD_CONTROL_PEDAL_2 = 4;
constexpr int WSAD_CONTROL_PEDAL_1 = 5;

class Wsad final : public Board, public Slots, public Inputs
{
public:
	static const BoardType type;
	static const char *validate_roms(const scemu_roms_t *roms);
	static std::unique_ptr<Board> create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error);
	Wsad(const Wsad &) = delete;
	Wsad &operator=(const Wsad &) = delete;

	void reset() override;
	void run_frame() override;
	bool idle() const override;
	void button(scemu_button_t button, bool down) override;
	void dial(int steps) override;
	void control_set(int number, int value) override;
	int control_get(int number) const override;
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
	Slots *slots() override { return this; }
	Inputs *inputs() override { return this; }
	void input(int pair, int32_t left, int32_t right) override;
	void input_at(int pair, int32_t left, int32_t right, int phase) override;
	DataCard *data_card() override { return &card; }

	/* the dial's detents still to turn */
	int32_t dial_pending() const { return dial_pending_; }

	std::unique_ptr<uint8_t[]> program_rom;
	std::unique_ptr<uint8_t[]> ram;
	cpu::H16 cpu{};
	dsp::KorgTg88 tg{};
	dsp::KorgDf88 df{};
	dsp::KorgMde mde{};
	periph::KorgWsKspHle ksp{};
	periph::T6963c t6963c{};
	WsProgCard card;
	analog::Stage analog_out{};
	periph::KorgMute mute{};
	/* the outputs as the jacks have them, the MDE's words through the mute */
	std::array<int32_t, 4> out{};
	/* the inputs' last samples as the latches put them on the wave bus */
	std::array<uint16_t, 2> latches{};

private:
	Wsad();
	bool init(const scemu_roms_t *roms, const scemu_config_t *config);
	void power_chips();
	void map_memory();
	void boot(uint32_t address);
	void ksp_lines();
	void encoder_step();
	void card_lines();
	uint16_t chip_read(uint32_t address);
	void chip_write(uint32_t address, uint16_t data, uint16_t mask);
	static uint8_t bus_read8(void *user, uint32_t address);
	static void bus_write8(void *user, uint32_t address, uint8_t data);
	static uint16_t bus_read16(void *user, uint32_t address);
	static void bus_write16(void *user, uint32_t address, uint16_t data);
	static void bus_txd(void *user, int channel, bool level);
	static void bus_rts(void *user, int channel, bool level);
	static bool midi_take(void *user, int port, uint8_t byte);
	static bool state_restored(void *user);

	core::JitAlloc jit_{};
	analog::Linear analog_model_{};
	/* the mute's circuit in use, with the analog stage: off, the mute is a switch */
	bool mute_circuit_{};
	WsWaves waves_{};
	std::unique_ptr<uint8_t[]> cg_rom_;
	bool blank_ram_{};
	/* a blank memory's MIDI defaults, set once its first boot is done */
	bool defaults_pending_{};
	const WsMidiDefaults *midi_defaults_{};
	uint64_t rom_id_{};

	bool booted_{};
	int32_t dial_pending_{};
	uint8_t encoder_phase_{};
	uint64_t encoder_due_{};
	std::array<uint16_t, 4> controls_{};
	WsMidi midi_line_{};
	std::array<int32_t, 2> in_{};
	/* at two samples a frame, the host's later one and the converter's decimation to the word rate */
	std::array<int32_t, 2> in_late_{};
	analog::Halfband in_decimator_[2]{};

	uint64_t frame_{};
	uint64_t stable_since_{};
	uint32_t screen_seen_{};
	core::MidiQueue midi_{};
	scemu_midi_out_fn midi_out_{};
	void *midi_out_user_{};
};

}

#endif
