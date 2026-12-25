#ifndef SCEMU_S770_H
#define SCEMU_S770_H

#include <cstdint>
#include <cstddef>
#include "scemu/scemu.h"
#include "cpu/i80c196kb.h"
#include "dsp/sp.h"
#include "dsp/tvf.h"
#include "dsp/mix.h"
#include "periph/mb89352.h"
#include "periph/scsi.h"
#include "periph/upd765.h"
#include "periph/t6963c.h"
#include "periph/rf5c16.h"
#include "periph/ee93c46.h"
#include "core/midi_queue.h"
#include "periph/s7_ga.h"
#include "periph/s7_ext.h"
#include "analog/s770_out.h"
#include "analog/s7_in.h"
#include "board/board.h"
#include "board/s7_shared.h"

namespace scemu::board
{

/* The S-770 board, and the S-750's, its clone without the digital section.  One frame of the sampler chips' clock is
 * the unit of time (44.1 kHz, or 48 kHz when the system selects it on the panel port): the 80C196KB runs the states of
 * its 6 MHz state clock (8 MHz with the Turbo Kit, whose boot ROM says it is fitted) up to the frame's end, the floppy
 * and SCSI controllers their events between, and then the sampler pair, the TVF and the MIX produce the frame.  The
 * CRT is the video chip's picture, its dark colours black (M-LEVEL grounded); the EXT CTRL port takes the mouse or the
 * RC-100. */

#define S770_STATE_CLOCK 6000000u
#define S770_TURBO_STATE_CLOCK 8000000u
#define S770_DEFAULT_RATE 44100u
#define S770_BOOT_ROM_MAX 0x8000u
#define S770_OUTPUTS 5
#define S750_OUTPUTS 4
#define S770_INPUTS 2
#define S750_INPUTS 1
#define S770_MIDI_PORTS 1
#define S770_SCSI_UNITS 7
#define S770_CD_SPEED 2
#define S770_FLOPPY_DRIVES 1
#define S770_SCREEN_WIDTH 240
#define S770_SCREEN_HEIGHT 64
#define S770_LCD_RAM 0x2000u
#define S770_EEPROM_BYTES 128u
#define S770_SETTLE_SECONDS 4u
#define S770_CRT_MIDDLE 0

/* wave memory: 2 MB on the board, at the sampler's block 70, and the expansion boards above it, one socket in 2 MB
 * steps: up to 14 MB on the S-770, 16 MB on the S-750 */
#define S770_WAVE_SOCKETS 1
#define S770_INTERNAL_MB 2u
#define S770_EXPANSION_MAX 14u
#define S750_EXPANSION_MAX 16u
#define S770_WAVE_FIRST_BLOCK 0x70u
#define S770_BLOCKS_PER_MB 8u

/* the system disk an instant boot copies: the boot sector and cylinders 1-55 of a 2DD disk */
#define S770_SYSTEM_BYTES 0x7e000u

//! The S-770; the S-750, without its digital section, is S750 below.
class S770 : public Board, public Simms, public Drives, public Inputs, public Video, public ExtPort
{
public:
	static const BoardType type;
	static const char *validate_roms(const scemu_roms_t *roms);
	static std::unique_ptr<Board> create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error);
	//! The EEPROM as the system's initialise leaves it, with the controller the mouse; `digital` false for the S-750's model byte.
	static void eeprom_default(uint16_t words[64], bool digital);
	~S770() override = default;
	S770(const S770 &) = delete;
	S770 &operator=(const S770 &) = delete;

	void reset() override;
	void run_frame() override;
	//! The sound chips' part of a frame alone: the sampler pair, the TVF and the MIX.
	void run_sound();
	bool idle() const override;
	uint64_t frame() const override { return frame_; }
	uint64_t rom_id() const override { return rom_id_; }
	uint32_t sample_rate() const override { return rate_; }
	int output_count() const override { return digital_ ? S770_OUTPUTS : S750_OUTPUTS; }
	int32_t output(int pair, int channel) const override;
	core::MidiQueue *midi() override { return &midi_; }
	void set_midi_out(scemu_midi_out_fn fn, void *user) override;
	void button(scemu_button_t button, bool down) override;
	uint32_t leds() const override;
	size_t nvram_size() const override { return S770_EEPROM_BYTES; }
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
	void dial(int steps) override { dial_.pending += steps; }
	int controller() const override;
	bool has_controller() const override { return true; }
	void set_controller(int controller) override;
	analog::Stage *analog() override { return &analog_out; }

	Simms *simms() override { return this; }
	Drives *drives() override { return this; }
	Inputs *inputs() override { return this; }
	Video *video() override { return this; }
	ExtPort *ext_port() override { return this; }

	//! The wave memory's expansion (socket 0) in MB, 0 to 14 (16 on the S-750) in steps of 2; the system sizes the
	//! memory at power-on.
	const char *set_simm(int slot, unsigned mb) override;
	unsigned simm(int slot) const override;
	const char *set_medium(int drive, scemu_medium_kind_t kind, const core::Media *media) override;
	scemu_medium_kind_t medium(int drive) const override;
	void set_cd_speed(int drive, unsigned speed) override;
	periph::ScsiTarget *cd_drive(int drive) override;
	void set_drive_events(void (*fn)(void *user, int drive, scemu_drive_event_t event, bool disk, uint64_t frame),
	                      void *user) override;
	//! The system disk the boot ROM's floppy loader takes at once, a copy kept (2DD, or 2HD); nullptr for none.
	const char *set_system_disk(const void *image, size_t size) override;
	void input(int pair, int32_t left, int32_t right) override;
	bool has_digital_input() const override { return true; }
	const char *set_digital_input(int pair, uint32_t rate, bool emphasis) override;
	const scemu_video_output_t *video_outputs(int *count) const override;
	core::Size video_size(int output) const override;
	void video(int output, uint8_t *rgba) override;
	uint32_t video_generation(int output) const override;
	const char *set_ext_port(scemu_ext_port_t device) override;
	scemu_ext_port_t ext_port_device() const override { return ext.device; }
	void mouse(int dx, int dy, unsigned buttons) override;
	bool pointer_set(int output, int x, int y) override;
	std::optional<PointerAt> pointer_get() override;
	void remote_key(scemu_remote_key_t key, bool down) override;
	void remote_dial(int steps) override;
	uint32_t remote_leds() const override;

	//! The CPU's state clock: 6 MHz, or 8 MHz with the Turbo Kit.
	uint32_t state_clock() const { return clock_; }
	//! The instant boot waiting for the boot ROM's loader.
	bool instant_boot_armed() const { return trap_armed_; }

	cpu::I80c196kb cpu{};
	periph::S7Ga ga{};
	dsp::Sp sp{};
	dsp::Tvf tvf{};
	dsp::Mix mix{};
	periph::Upd765 fdc{};
	periph::Mb89352 spc{};
	S7Scsi scsi{};
	periph::T6963c t6963c{};
	periph::Rf5c16 vdp{};
	periph::Ee93c46 eeprom{};
	periph::S7Ext ext{};
	std::unique_ptr<uint8_t[]> dram;
	std::unique_ptr<uint16_t[]> wave;
	//! The outputs, which carry the switch, and the analog input beside them; not in the state.
	analog::Stage analog_out{}, analog_in{};

protected:
	S770() = default;
	template <class B> static std::unique_ptr<Board> make(const scemu_roms_t *roms, const scemu_config_t *config,
	                                                      bool digital, const char **error);

private:
	bool init(const scemu_roms_t *roms, const scemu_config_t *config, bool digital);

	void set_rate(uint32_t rate);
	uint32_t clock_rate() const;
	void wave_map();
	const char *fit_wave(unsigned expansion);
	uint8_t panel_read(unsigned offset);
	void panel_write(unsigned offset, uint8_t data);
	bool system_disk_fits() const;
	void instant_boot();
	void empty_drive_at_power_on();
	bool at_loader() const;
	void run_cpu(uint64_t target);
	uint32_t lcd_hash(bool *page) const;

	static void spc_dreq(void *user, bool state);
	static void fdc_intrq(void *user, bool state);
	static void fdc_drq(void *user, bool state);
	static void fdc_motor(void *user, unsigned drive, bool on);
	static void fdc_step(void *user, unsigned drive);
	static const uint8_t *boot_page(void *user, uint32_t address);
	static uint8_t boot_read(void *user, uint32_t address);
	static uint8_t dma_read(void *user, int device);
	static void dma_write(void *user, int device, uint8_t data);
	static uint16_t wave_read(void *user);
	static void wave_write(void *user, uint16_t data);
	static void fdc_tc(void *user, bool state);
	static void midi_tx(void *user, uint8_t data);
	static void sp_irq(void *user, bool state);
	static void mix_serial(void *user, int channel, uint32_t word);
	static uint16_t io_read(void *user, uint16_t address, uint16_t mask);
	static void io_write(void *user, uint16_t address, uint16_t data, uint16_t mask);
	static uint8_t read_port(void *user, int port);
	static void write_port(void *user, int port, uint8_t latch);
	static bool midi_take(void *user, int port, uint8_t byte);
	static void wave_put(core::StateWriter *w, void *user);
	static void wave_get(core::StateReader *r, void *user);
	static bool state_restored(void *user);

	uint64_t rom_id_ = 0;
	bool digital_ = false;
	uint32_t digital_rate_ = 0;
	bool digital_emphasis_ = false;
	uint32_t clock_ = 0;

	std::unique_ptr<uint8_t[]> boot_;
	std::unique_ptr<uint8_t[]> cg_rom_;
	uint32_t boot_size_ = 0;
	uint8_t expansion_mb_ = 0;
	uint8_t expansion_max_ = 0;
	std::unique_ptr<uint8_t[]> system_;
	size_t system_size_ = 0;
	int loader_ = -1;
	periph::S7Pointer pointer_{};
	bool io_touched_ = false;

	uint32_t rate_ = 0;
	uint32_t state_rest_ = 0;
	uint64_t frame_end_ = 0;
	uint8_t panel_[16] = {};
	uint16_t aes_[16] = {};
	uint8_t key_row_ = 0;
	uint8_t keys_[3] = {};
	S7Dial dial_{};
	bool trap_armed_ = false;
	int32_t in_[S770_INPUTS][2] = {};
	int32_t out_[S770_OUTPUTS][2] = {};

	uint64_t frame_ = 0;
	analog::Linear analog_model_{}, analog_in_model_{};
	uint64_t stable_since_ = 0;
	uint64_t system_since_ = 0;
	S7DiskWait disk_wait_{};
	uint64_t swap_until_ = 0;
	uint32_t lcd_hash_ = 0;
	bool lcd_page_ = false;
	core::MidiQueue midi_{};
	scemu_midi_out_fn midi_out_ = nullptr;
	void *midi_out_user_ = nullptr;
	void (*drive_event_)(void *user, int drive, scemu_drive_event_t event, bool disk, uint64_t frame) = nullptr;
	void *drive_user_ = nullptr;
};

//! The S-750: the S-770 without the digital section (its I/O, the second input and the digital output).
class S750 final : public S770
{
public:
	static const BoardType type;
	static std::unique_ptr<Board> create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error);

	const char *set_digital_input(int pair, uint32_t rate, bool emphasis) override;

private:
	friend class S770;
	S750() = default;
};

}

#endif
