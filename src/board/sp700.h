#ifndef SCEMU_SP700_H
#define SCEMU_SP700_H

#include <cstdint>
#include <cstddef>
#include "scemu/scemu.h"
#include "cpu/i80c196kb.h"
#include "dsp/sp.h"
#include "dsp/tvf.h"
#include "dsp/meq.h"
#include "periph/mb89352.h"
#include "periph/scsi.h"
#include "periph/flash.h"
#include "periph/t6963c.h"
#include "core/midi_queue.h"
#include "core/jit.h"
#include "periph/s7_ga.h"
#include "analog/jd800_out.h"
#include "board/board.h"
#include "board/s7_shared.h"

namespace scemu::board
{

/* The SP-700 board.  One frame of the sampler chips' clock is the unit of time (44.1 kHz until the firmware selects
 * 48 kHz): the 80C196KB runs the states of its 8 MHz state clock up to the frame's end, the SCSI controller its
 * events between, and then the sampler pair, the TVF and the MEQ produce the frame. */

#define SP700_STATE_CLOCK 8000000u
#define SP700_DEFAULT_RATE 44100u
#define SP700_BOOT_SPACE 0x100000u
#define SP700_IC55_SIZE 0x20000u
#define SP700_IC54_SIZE 0x40000u
#define SP700_IC55_BASE 0xa0000u
#define SP700_IC54_BASE 0xc0000u
#define SP700_FLASH_BASE 0x40000u
#define SP700_FLASH_SIZE 0x20000u
#define SP700_OUTPUTS 4
#define SP700_MIDI_PORTS 1
#define SP700_SCSI_UNITS 7
#define SP700_CD_SPEED 4
#define SP700_SCREEN_WIDTH 240
#define SP700_SCREEN_HEIGHT 64
#define SP700_LCD_RAM 0x2000u
#define SP700_SETTLE_SECONDS 1u

/* wave memory: 8 MB on the board, then three SIM-8 sockets of 8 MB at fixed places after it */
#define SP700_WAVE_SOCKETS 3
#define SP700_WAVE_MB 8u
#define SP700_WAVE_BLOCKS_PER_MB 8u

/* the encoder's detents reach Timer2 this far apart */
#define SP700_DIAL_STATES 160000u
/* MAME's stand-in for the PWM into HSI.0: a level change every 128 states from reset */
#define SP700_MAME_HSI_STATES 128u

//! The SP-700.
class Sp700 final : public Board, public Simms, public Drives
{
public:
	static const BoardType type;
	static const char *validate_roms(const scemu_roms_t *roms);
	static std::unique_ptr<Board> create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error);
	~Sp700() override;
	Sp700(const Sp700 &) = delete;
	Sp700 &operator=(const Sp700 &) = delete;

	void reset() override;
	void run_frame() override;
	bool idle() const override;
	uint64_t frame() const override { return frame_; }
	uint64_t rom_id() const override { return rom_id_; }
	uint32_t sample_rate() const override { return rate_; }
	int output_count() const override { return SP700_OUTPUTS; }
	int32_t output(int pair, int channel) const override;
	core::MidiQueue *midi() override { return &midi_; }
	void set_midi_out(scemu_midi_out_fn fn, void *user) override;
	void button(scemu_button_t button, bool down) override;
	uint32_t leds() const override;
	size_t nvram_size() const override { return SP700_FLASH_SIZE; }
	size_t nvram_get(void *buffer, size_t size) const override;
	bool nvram_set(const void *buffer, size_t size) override;
	void state_register(core::StateRegistry *reg) override;
	bool has_factory_reset() const override { return true; }
	bool factory_reset() override;
	bool has_clear_memory() const override { return true; }
	bool clear_memory() override;
	void read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width) override;
	scemu_display_kind_t display_kind() const override { return SCEMU_DISPLAY_GRAPHIC; }
	bool bitmap(uint8_t *frame) override;
	uint32_t bitmap_generation() const override { return t6963c.generation; }
	core::Size bitmap_size() const override;
	void dial(int steps) override;
	analog::Stage *analog() override { return &analog_out; }

	Simms *simms() override { return this; }
	Drives *drives() override { return this; }

	//! A SIM-8 socket (0-2): 8 MB, or none with 0; the firmware sizes the memory at power-on.
	const char *set_simm(int slot, unsigned mb) override;
	unsigned simm(int slot) const override;
	const char *set_medium(int drive, scemu_medium_kind_t kind, const core::Media *media) override;
	scemu_medium_kind_t medium(int drive) const override;
	void set_cd_speed(int drive, unsigned speed) override;
	periph::ScsiTarget *cd_drive(int drive) override;

	//! MAME's stand-in for the panel scan's clock: HSI.0 from a timer that starts at reset rather than the PWM
	//! output; MAME's traces are compared with it on.
	void set_mame_compat(bool on);
	//! An output pair's word as the MEQ leaves it, before the analog stage.
	int32_t output_word(int pair, int channel) const { return out_[pair][channel & 1]; }

	cpu::I80c196kb cpu{};
	periph::S7Ga ga{};
	dsp::Sp sp{};
	dsp::Tvf tvf{};
	dsp::Meq meq{};
	periph::Flash flash{};
	periph::T6963c t6963c{};
	periph::Mb89352 spc{};
	S7Scsi scsi{};
	std::unique_ptr<uint8_t[]> dram;
	std::unique_ptr<uint8_t[]> flash_data;
	analog::Stage analog_out{};

private:
	Sp700() = default;
	bool init(const scemu_roms_t *roms, const scemu_config_t *config);

	void set_rate(uint32_t rate);
	void wave_map();
	const char *fit_wave(int s, unsigned mb);
	void dial_step();
	void run_cpu(uint64_t target);
	uint32_t lcd_hash(bool *content) const;
	void watch_exclusive();

	static void spc_dreq(void *user, bool state);
	static const uint8_t *boot_page(void *user, uint32_t address);
	static uint8_t boot_read(void *user, uint32_t address);
	static void boot_write(void *user, uint32_t address, uint8_t data);
	static uint8_t dma_read(void *user, int device);
	static void dma_write(void *user, int device, uint8_t data);
	static uint16_t wave_read(void *user);
	static void wave_write(void *user, uint16_t data);
	static void midi_tx(void *user, uint8_t data);
	static void sp_irq(void *user, bool state);
	static uint16_t io_read(void *user, uint16_t address, uint16_t mask);
	static void io_write(void *user, uint16_t address, uint16_t data, uint16_t mask);
	static uint8_t read_port(void *user, int port);
	static void write_port(void *user, int port, uint8_t latch);
	static bool midi_take(void *user, int port, uint8_t byte);
	static void wave_put(core::StateWriter *w, void *user);
	static void wave_get(core::StateReader *r, void *user);
	static bool state_restored(void *user);

	core::JitAlloc jit_{};
	uint64_t rom_id_ = 0;
	std::unique_ptr<uint8_t[]> boot_;
	std::unique_ptr<uint16_t[]> wave_[1 + SP700_WAVE_SOCKETS];
	uint8_t wave_mb_[1 + SP700_WAVE_SOCKETS] = {};
	bool meq_ok_ = false;
	bool io_touched_ = false;
	bool exclusive_pending_ = false;

	uint32_t rate_ = 0;
	uint32_t state_rest_ = 0;
	uint64_t frame_end_ = 0;
	uint8_t p1_ = 0;
	uint8_t lamps_[4] = {};
	uint8_t keys_[4] = {};
	int32_t dial_pending_ = 0;
	uint64_t dial_next_ = 0;
	bool mame_compat_ = false;
	bool hsi_level_ = false;
	uint64_t hsi_next_ = 0;
	uint16_t aes_[16] = {};
	int32_t out_[SP700_OUTPUTS][2] = {};
	analog::Linear analog_model_{};

	uint64_t frame_ = 0;
	uint64_t stable_since_ = 0;
	uint32_t lcd_hash_ = 0;
	bool lcd_content_ = false;
	core::MidiQueue midi_{};
	scemu_midi_out_fn midi_out_ = nullptr;
	void *midi_out_user_ = nullptr;
};

}

#endif
