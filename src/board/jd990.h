#ifndef SCEMU_JD990_H
#define SCEMU_JD990_H

#include <cstdint>
#include <cstddef>
#include <memory>
#include "scemu/scemu.h"
#include "board/board.h"
#include "board/board_shared.h"
#include "cpu/h8500.h"
#include "dsp/ep.h"
#include "dsp/tvf.h"
#include "dsp/csp.h"
#include "core/bus.h"
#include "periph/sed1335.h"
#include "periph/jd990_hle.h"
#include "core/midi_queue.h"
#include "core/jit.h"
#include "analog/jd990_out.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::board
{

/* The JD-990 board.  A frame is one 44.1 kHz sample: the EP, the TVF and the two CSPs run it, the ISP's program
 * its share of it, and the H8/570 its 100000/441 cycles. */

#define JD990_SAMPLE_RATE 44100u
#define JD990_H8_CLOCK 10000000u

#define JD990_PROGRAM_ROM_SIZE 0x80000
#define JD990_RAM_SIZE 0x10000
#define JD990_WAVE_ROM_SIZE 0x600000
#define JD990_WAVE_SPACE_SIZE 0x1000000
#define JD990_PCM_BASE 0x600000u
#define JD990_PCM_SIZE 0x200000u
#define JD990_EXP_BASE 0x800000u
#define JD990_EXP_SIZE 0x800000u
#define JD990_SOCKET_EXP 0
#define JD990_SOCKET_PCM 1
#define JD990_SOCKETS 2
#define JD990_DATA_CARD_SIZE 0x8000u
#define JD990_LCD_RAM 0x2000u
#define JD990_SCREEN_WIDTH 320
#define JD990_SCREEN_HEIGHT 80
#define JD990_SCREEN_COLUMNS 54
#define JD990_SCREEN_ROWS 10
#define JD990_OUTPUTS 4
#define JD990_CSP_SLOTS 768
#define JD990_CSP2_ERAM_BITS 18
#define JD990_MIDI_PORTS 1
#define JD990_SETTLE_SECONDS 2u
#define JD990_SCREEN_TEXT_SIZE (JD990_SCREEN_ROWS * (JD990_SCREEN_COLUMNS + 1) + 1)

class Jd990 final : public Board, public Slots
{
public:
	static const BoardType type;
	static constexpr uint32_t CARD_SIZES[1] = { JD990_DATA_CARD_SIZE };
	static const char *validate_roms(const scemu_roms_t *roms);
	static uint32_t fixes_known(const void *rom, size_t size);
	static std::unique_ptr<Board> create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error);
	Jd990(const Jd990 &) = delete;
	Jd990 &operator=(const Jd990 &) = delete;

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
	uint32_t fixes() const override;
	uint64_t frame() const override;
	uint64_t rom_id() const override;
	uint32_t sample_rate() const override;
	int output_count() const override;
	int32_t output(int pair, int channel) const override;
	analog::Stage *analog() override;
	core::MidiQueue *midi() override;
	void set_midi_out(scemu_midi_out_fn fn, void *user) override;
	const scemu_lcd_t *lcd() override;
	scemu_display_kind_t display_kind() const override;
	bool bitmap(uint8_t *frame) override;
	uint32_t bitmap_generation() const override;
	core::Size bitmap_size() const override;
	bool memory_damaged() const override;
	size_t nvram_size() const override;
	size_t nvram_get(void *buffer, size_t size) const override;
	bool nvram_set(const void *buffer, size_t size) override;
	void read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width) override;
	Slots *slots() override { return this; }
	DataCard *data_card() override { return &card; }

	/* the output stage: the TVF's 24 channels into CSP1, CSP1 into CSP2, and CSP2's eight output words, four pairs */
	static void ifcs_run(dsp::Csp *csp1, dsp::Csp *csp2, const int32_t *tvf_out, int32_t *out);
	/* the screen's characters, JD990_SCREEN_ROWS lines of JD990_SCREEN_COLUMNS each ending in a newline, and a NUL; a
	 * code that is no printable character reads as a space */
	void screen_text(char *text) const;
	/* the H8/570's share of a frame, run_frame's last step but the frame count's */
	void run_cpu();
	/* CTRL5, port 6's bit 0: the card in the CSPs' window */
	bool ctrl5() const { return ctrl5_; }

	std::unique_ptr<uint8_t[]> program_rom;
	std::unique_ptr<uint8_t[]> wave;
	std::unique_ptr<uint8_t[]> ram;
	cpu::H8500 cpu{};
	core::Space wave_space{};
	dsp::Ep ep{};
	dsp::Tvf tvf{};
	dsp::Csp csp[2]{};
	int32_t out[2 * JD990_OUTPUTS]{};
	analog::Stage analog_out{};
	periph::Sed1335 sed{};
	periph::Jd990Hle isp{};
	MemoryCard<JD990_DATA_CARD_SIZE> card{CARD_SIZES, 1, "the JD-990 takes an M-256E memory card, 32 KB"};

private:
	Jd990() = default;
	bool init(const scemu_roms_t *roms, const scemu_config_t *config);
	bool ram_blank() const;
	int decode(uint32_t address, uint32_t *offset) const;
	uint8_t card_status() const;
	void update_rom_id();
	void apply_fixes(uint32_t wanted);
	bool screen_shows(const char *what) const;
	static uint16_t bus_read16(void *user, uint32_t address);
	static uint8_t bus_read8(void *user, uint32_t address);
	static void bus_write8(void *user, uint32_t address, uint8_t data);
	static void bus_write16(void *user, uint32_t address, uint16_t data);
	static uint8_t bus_read_port(void *user, int port);
	static void bus_write_port(void *user, int port, uint8_t data, uint8_t ddr);
	static uint16_t bus_read_adc(void *user, int channel);
	static void bus_sci_tx(void *user, int channel, uint8_t byte);
	static void isp_dr_write(void *user, int offset, uint8_t data);
	static void isp_held(void *user, bool held);
	static void ep_irq(void *user, bool state);
	static bool midi_take(void *user, int port, uint8_t byte);
	static bool panel_shows(void *user, const char *text);
	static bool state_restored(void *user);

	core::JitAlloc jit_{};
	uint64_t base_id_{};
	uint64_t rom_id_{};
	uint64_t socket_id_[JD990_SOCKETS]{};
	bool socket_present_[JD990_SOCKETS]{};
	uint32_t fixes_{};              /* SCEMU_FIX_* made to the program */
	bool blank_ram_{};

	uint32_t cpu_fraction_{};
	int32_t cpu_overshoot_{};
	analog::Linear analog_model_{};
	bool ctrl5_{};

	uint64_t frame_{};
	uint64_t stable_since_{};
	uint32_t lcd_seen_{};
	scemu_lcd_t lcd_view_{};
	core::MidiQueue midi_{};
	scemu_midi_out_fn midi_out_{};
	void *midi_out_user_{};
};

}

#endif
