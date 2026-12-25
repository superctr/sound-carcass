#ifndef SCEMU_S760_H
#define SCEMU_S760_H

#include <cstdint>
#include <cstddef>
#include "scemu/scemu.h"
#include "cpu/i80c196kb.h"
#include "dsp/sp.h"
#include "dsp/tvf.h"
#include "dsp/meq.h"
#include "periph/mb89352.h"
#include "periph/scsi.h"
#include "periph/upd765.h"
#include "periph/sed1335.h"
#include "periph/rf5c16.h"
#include "periph/ee93c46.h"
#include "core/midi_queue.h"
#include "core/jit.h"
#include "periph/s7_ga.h"
#include "periph/s7_ext.h"
#include "analog/xv_out.h"
#include "analog/s7_in.h"
#include "board/board.h"
#include "board/s7_shared.h"

namespace scemu::board
{

/* The S-760 board.  One frame of the sampler chips' clock is the unit of time (44.1 kHz until the firmware selects
 * another on P1): the 80C196KB runs the states of its 8 MHz state clock up to the frame's end, the floppy and SCSI
 * controllers their events between, and then the sampler pair, the TVF and the MEQ produce the frame.  The OP-760-1
 * option board, when fitted, brings the video chip and its CRT (its dark colours black, M-LEVEL grounded) and the EXT
 * CTRL port for the mouse or the RC-100, and its digital input, the MEQ's second serial input. */

#define S760_STATE_CLOCK 8000000u
#define S760_DEFAULT_RATE 44100u
#define S760_BOOT_ROM_SIZE 0x8000u
#define S760_OUTPUTS 4
#define S760_INPUTS 2
#define S760_MIDI_PORTS 1
#define S760_SCSI_UNITS 7
#define S760_CD_SPEED 4
#define S760_FLOPPY_DRIVES 1
#define S760_SCREEN_WIDTH 160
#define S760_SCREEN_HEIGHT 64
#define S760_LCD_RAM 0x2000u
#define S760_EEPROM_BYTES 128u
#define S760_SETTLE_SECONDS 1u
#define S760_CRT_MIDDLE 0

/* wave memory: 2 MB on the board and two 72-pin SIMM sockets of 8 or 16 MB, socket A (IC88) and socket B (IC87), which
 * the bank F000 selects places */
#define S760_SIMM_SOCKETS 2
#define S760_INTERNAL_BLOCKS 16u
#define S760_BLOCKS_PER_MB 8u

/* the system disk an instant boot copies: the boot sector and cylinders 1-56 */
#define S760_SYSTEM_BYTES 0x100800u
#define S760_SYSTEM_FIRST 0x4800u

//! The S-760 and its OP-760-1.
class S760 final : public Board, public Simms, public Drives, public Inputs, public Video, public ExtPort
{
public:
	static const BoardType type;
	static const char *validate_roms(const scemu_roms_t *roms);
	static std::unique_ptr<Board> create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error);
	//! The EEPROM as the system's initialise leaves it, with the Controller Mouse+CRT with the OP-760-1, else Panel+LCD.
	static void eeprom_default(uint16_t words[64], bool option);
	~S760() override;
	S760(const S760 &) = delete;
	S760 &operator=(const S760 &) = delete;

	void reset() override;
	void run_frame() override;
	//! The sound chips' part of a frame alone: the sampler pair, the TVF and the MEQ.
	void run_sound();
	bool idle() const override;
	uint64_t frame() const override { return frame_; }
	uint64_t rom_id() const override { return rom_id_; }
	uint32_t sample_rate() const override { return rate_; }
	int output_count() const override { return S760_OUTPUTS; }
	int32_t output(int pair, int channel) const override;
	core::MidiQueue *midi() override { return &midi_; }
	void set_midi_out(scemu_midi_out_fn fn, void *user) override;
	void button(scemu_button_t button, bool down) override;
	uint32_t leds() const override;
	size_t nvram_size() const override { return S760_EEPROM_BYTES; }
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
	uint32_t bitmap_generation() const override { return sed.generation; }
	core::Size bitmap_size() const override;
	void dial(int steps) override { dial_.pending += steps; }
	//! The OP-760-1 fitted or taken out, for the next power-on; the EEPROM's Controller follows it.
	const char *set_option_board(bool fitted) override;
	bool option_board() const override { return option_; }
	int controller() const override;
	bool has_controller() const override { return true; }
	void set_controller(int controller) override;
	analog::Stage *analog() override { return &analog_out; }

	Simms *simms() override { return this; }
	Drives *drives() override { return this; }
	Inputs *inputs() override { return this; }
	Video *video() override { return this; }
	ExtPort *ext_port() override { return this; }
	periph::ScsiHost *scsi_host() override { return &initiator; }

	//! A SIMM socket (0 socket A, IC88; 1 socket B, IC87): 8 or 16 MB, or none with 0; sized at power-on.
	const char *set_simm(int slot, unsigned mb) override;
	unsigned simm(int slot) const override;
	const char *set_medium(int drive, scemu_medium_kind_t kind, const core::Media *media) override;
	scemu_medium_kind_t medium(int drive) const override;
	void set_cd_speed(int drive, unsigned speed) override;
	periph::ScsiTarget *cd_drive(int drive) override;
	void set_drive_events(void (*fn)(void *user, int drive, scemu_drive_event_t event, bool disk, uint64_t frame),
	                      void *user) override;
	//! The system disk the boot ROM's floppy loader takes at once, a copy kept; nullptr for none.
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

	//! The instant boot waiting for the boot ROM's loader.
	bool instant_boot_armed() const { return trap_armed_; }
	void set_instant_boot_armed(bool armed) { trap_armed_ = armed; }
	uint8_t wave_bank() const { return wave_bank_; }

	cpu::I80c196kb cpu{};
	periph::S7Ga ga{};
	dsp::Sp sp{};
	dsp::Tvf tvf{};
	dsp::Meq meq{};
	periph::Upd765 fdc{};
	periph::Mb89352 spc{};
	S7Scsi scsi{};
	periph::ScsiHost initiator{};
	periph::Sed1335 sed{};
	periph::Rf5c16 vdp{};
	periph::Ee93c46 eeprom{};
	periph::S7Ext ext{};
	std::unique_ptr<uint8_t[]> dram;
	std::unique_ptr<uint16_t[]> internal;
	analog::Stage analog_out{}, analog_in{};

private:
	S760() = default;
	bool init(const scemu_roms_t *roms, const scemu_config_t *config);

	void set_rate(uint32_t rate);
	uint32_t clock_rate() const;
	void map_blocks(unsigned at, uint16_t *words, unsigned count);
	void wave_map();
	const char *fit_simm(int s, unsigned mb);
	uint8_t panel_read(unsigned offset);
	void panel_write(unsigned offset, uint8_t data);
	bool system_disk_fits() const;
	void instant_boot();
	bool at_loader() const;
	void run_cpu(uint64_t target);
	uint32_t lcd_hash(bool *page) const;
	bool crt_page() const;
	uint16_t wave_word(uint32_t a) const;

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
	static void meq_port3(void *user, int latch, uint32_t word);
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
	std::unique_ptr<uint16_t[]> simm_[S760_SIMM_SOCKETS];
	uint8_t simm_mb_[S760_SIMM_SOCKETS] = {};
	std::unique_ptr<uint8_t[]> system_;
	void eeprom_fresh();
	int loader_ = -1;
	bool meq_ok_ = false;
	bool option_ = false;
	periph::S7Pointer pointer_{};
	bool io_touched_ = false;

	uint32_t rate_ = 0;
	uint32_t state_rest_ = 0;
	uint64_t frame_end_ = 0;
	uint8_t p1_ = 0;
	uint32_t digital_rate_ = 0;
	bool digital_emphasis_ = false;
	uint8_t panel_[16] = {};
	uint8_t key_row_ = 0;
	uint8_t keys_[4] = {};
	uint8_t wave_bank_ = 0;
	S7Dial dial_{};
	bool trap_armed_ = false;
	int32_t in_[S760_INPUTS][2] = {};
	int32_t out_[S760_OUTPUTS][2] = {};

	uint64_t frame_ = 0;
	analog::Linear analog_model_{}, analog_in_model_{};
	uint64_t stable_since_ = 0;
	uint64_t system_since_ = 0;
	S7DiskWait disk_wait_{};
	uint64_t swap_until_ = 0;
	uint32_t lcd_hash_ = 0;
	bool lcd_content_ = false;
	uint32_t crt_generation_ = 0;
	uint64_t crt_since_ = 0;
	core::MidiQueue midi_{};
	scemu_midi_out_fn midi_out_ = nullptr;
	void *midi_out_user_ = nullptr;
	void (*drive_event_)(void *user, int drive, scemu_drive_event_t event, bool disk, uint64_t frame) = nullptr;
	void *drive_user_ = nullptr;
};

}

#endif
