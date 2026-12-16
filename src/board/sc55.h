#ifndef SCEMU_SC55_H
#define SCEMU_SC55_H

#include <array>
#include <cstdint>
#include <cstddef>
#include <memory>
#include "board/board.h"
#include "board/board_shared.h"
#include "board/sc_shared.h"
#include "board/matrix.h"
#include "cpu/h8500.h"
#include "dsp/gp.h"
#include "core/bus.h"
#include "periph/lcd.h"
#include "periph/i8251.h"
#include "core/midi_queue.h"
#include "core/jit.h"
#include "analog/sc55_out.h"

namespace scemu::board
{

/* The SC-55 board.  One DAC word pair is the unit of time, as on the SC-55mkII: the GP-2's
 * own frame is 625 of its 20 MHz clocks and leaves two pairs behind, so a frame here is half
 * of one — the H8 runs its share of cycles and every second frame the chip runs and both
 * pairs are ready. */

constexpr uint32_t SC55_GP_CLOCK = 20000000u;
constexpr uint32_t SC55_SAMPLE_RATE = 64000u;
/* phi is 10 MHz and a chip frame is 625 clocks of 20 MHz, so a frame here is 156.25 phi
 * cycles: 625 quarters of one */
constexpr uint32_t SC55_H8_QUARTER_CYCLES_PER_FRAME = 625u;

constexpr int SC55_INTERNAL_ROM_SIZE = 0x8000;
constexpr int SC55_PROGRAM_ROM_SIZE = 0x40000;
constexpr int SC55_WAVE_ROM_SIZE = 0x100000;
constexpr int SC55_SRAM_SIZE = 0x8000;
constexpr int SC55_MIDI_PORTS = 2;

/* the display and the audio powered and no GP-2 register write for 0.4 s: the boot pauses
   264 ms between setting up the voices and the effect network */
constexpr uint32_t SC55_IDLE_FRAMES = 25600u;

/* the gate array reports an LCD bus cycle done this many frames after it starts, 47 us */
constexpr uint32_t SC55_LCD_DONE_FRAMES = 3u;

class Sc55 final : public Board
{
public:
	static const BoardType type;
	static const char *validate_roms(const scemu_roms_t *roms);
	static std::unique_ptr<Board> create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error);
	Sc55(const Sc55 &) = delete;
	Sc55 &operator=(const Sc55 &) = delete;

	void reset() override;
	void run_frame() override;
	bool idle() const override;
	uint64_t frame() const override;
	uint64_t rom_id() const override;
	uint32_t sample_rate() const override;
	int output_count() const override;
	int32_t output(int pair, int channel) const override;
	analog::Stage *analog() override;
	core::MidiQueue *midi() override;
	void set_midi_out(scemu_midi_out_fn fn, void *user) override;
	void button(scemu_button_t button, bool down) override;
	uint32_t leds() const override;
	const scemu_lcd_t *lcd() override;
	void lcd_ack() override;
	scemu_display_kind_t display_kind() const override;
	size_t nvram_size() const override;
	size_t nvram_get(void *buffer, size_t size) const override;
	bool nvram_set(const void *buffer, size_t size) override;
	void state_register(core::StateRegistry *reg) override;

	std::unique_ptr<uint8_t[]> internal_rom;
	std::unique_ptr<uint8_t[]> program_rom;
	WaveImage wave;
	std::array<uint8_t, SC55_SRAM_SIZE> sram{};
	cpu::H8500 cpu{};
	core::Space wave_space{};              /* the wave ROMs' bus as the board answers it */
	dsp::Gp gp{};
	periph::Lcd hd44780{};
	periph::I8251 usart{};
	analog::Stage analog_out{};

private:
	Sc55() = default;
	bool init(const scemu_roms_t *roms, const scemu_config_t *config);
	void update_irq1();
	void ga_int(int source);
	uint8_t ga_source();
	void usart_changed();
	bool powered() const;
	int32_t dac_word(int channel) const;
	void update_display();
	uint8_t scan(uint8_t address);
	uint8_t ga_r(uint32_t offset);
	void ga_w(uint32_t offset, uint8_t data);
	static void gp_irq(void *user, bool state);
	static uint8_t bus_read8(void *user, uint32_t address);
	static void bus_write8(void *user, uint32_t address, uint8_t data);
	static uint16_t bus_read16(void *user, uint32_t address);
	static void bus_write16(void *user, uint32_t address, uint16_t data);
	static uint8_t bus_read_port(void *user, int port);
	static uint16_t bus_read_adc(void *user, int channel);
	static void bus_sci_tx(void *user, int channel, uint8_t byte);
	static bool midi_take(void *user, int port, uint8_t byte);
	static bool state_restored(void *user);

	core::JitAlloc jit_{};
	uint64_t rom_id_{};
	uint32_t cpu_quarter_cycles_{};
	int gp_pair_{};
	analog::Linear analog_model_{};
	bool lcd_powered_{};     /* the controller's own display-on bit, before the unit's rail */
	bool rxrdy_{};

	/* the I/O gate array */
	uint8_t scan_{};         /* SC7-SC0, the low byte of the last access to 0F000-0F0FF */
	uint8_t int_mask_{};     /* 0F107: bit n masks source n+1 */
	uint8_t int_pending_{};  /* bit n: source n+1 latched, waiting for 0F106 */
	uint8_t lcd_done_{};     /* frames until the LCD cycle's source 1, 0 when none is due */
	uint8_t keys_[3]{};      /* the matrix returns of each row, active low */

	uint64_t gp_written_{};  /* the frame of the last write to 0E000-0E03F */

	uint64_t frame_{};
	core::MidiQueue midi_{};
	scemu_midi_out_fn midi_out_{};
	void *midi_out_user_{};
};

extern const MatrixKey SC55_PANEL[];
extern const size_t SC55_PANEL_KEYS;

}

#endif
