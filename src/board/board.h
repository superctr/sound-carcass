#ifndef SCEMU_BOARD_BOARD_H
#define SCEMU_BOARD_BOARD_H

#include "core/geometry.h"
#include <optional>
#include <memory>
#include <cstddef>
#include <cstdint>
#include "scemu/scemu.h"
#include "core/media.h"
#include "core/midi_queue.h"

namespace scemu
{
namespace core { class StateRegistry; }
namespace periph { class ScsiTarget; class ScsiHost; class UsbHost; }
namespace analog { struct Stage; }

namespace board
{

//! The expansion sockets: SR-JV80 and SRX boards, PCM cards.
class Slots
{
public:
	virtual const char *set_board(scemu_slot_kind_t kind, int slot, const void *image, size_t size)
	{
		(void)kind, (void)slot, (void)image, (void)size;
		return "the machine has no sockets";
	}
	virtual bool has_board(scemu_slot_kind_t kind, int slot) const { (void)kind, (void)slot; return false; }

protected:
	~Slots() = default;
};

//! A DATA or MEMORY card the library keeps.
class DataCard
{
public:
	virtual const char *set_data_card(const void *image, size_t size, bool write_protected)
	{
		(void)image, (void)size, (void)write_protected;
		return "the machine has no card slot";
	}
	virtual void set_data_card_protect(bool write_protected) { (void)write_protected; }
	virtual bool has_data_card() const { return false; }
	virtual bool data_card_protected() const { return false; }
	virtual size_t data_card_get(void *buffer, size_t size) const { (void)buffer, (void)size; return 0; }
	virtual size_t data_card_read(size_t offset, void *buffer, size_t count) const { (void)offset, (void)buffer, (void)count; return 0; }
	virtual uint32_t data_card_writes() const { return 0; }

protected:
	~DataCard() = default;
};

//! SIMM slots for sample memory.
class Simms
{
public:
	virtual const char *set_simm(int slot, unsigned mb) { (void)slot, (void)mb; return "the machine has no SIMM slots"; }
	virtual unsigned simm(int slot) const { (void)slot; return 0; }

protected:
	~Simms() = default;
};

//! SCSI units, floppy drives, card drives and a system disk.
class Drives
{
public:
	virtual const char *set_medium(int drive, scemu_medium_kind_t kind, const core::Media *media)
	{
		(void)drive, (void)kind, (void)media;
		return "the machine has no drives";
	}
	virtual scemu_medium_kind_t medium(int drive) const { (void)drive; return SCEMU_MEDIUM_NONE; }
	virtual void set_cd_speed(int drive, unsigned speed) { (void)drive, (void)speed; }
	virtual periph::ScsiTarget *cd_drive(int drive) { (void)drive; return nullptr; }
	virtual void set_drive_events(void (*fn)(void *user, int drive, scemu_drive_event_t event, bool disk, uint64_t frame),
	                              void *user)
	{
		(void)fn, (void)user;
	}
	virtual const char *set_system_disk(const void *image, size_t size)
	{
		(void)image, (void)size;
		return "the machine boots from no system disk";
	}

protected:
	~Drives() = default;
};

//! Audio inputs.
class Inputs
{
public:
	virtual void input(int pair, int32_t left, int32_t right) = 0;
	//! A board that gives several samples a frame (Board::output_phases) is given the host's pair at each, phase 0 ahead
	//! of the frame, the others after it; one that takes its inputs once a frame keeps phase 0's.
	virtual void input_at(int pair, int32_t left, int32_t right, int phase)
	{
		if (!phase)
			input(pair, left, right);
	}
	//! Whether set_digital_input is the machine's own, not the default refusal.
	virtual bool has_digital_input() const { return false; }
	virtual const char *set_digital_input(int pair, uint32_t rate, bool emphasis)
	{
		(void)pair, (void)rate, (void)emphasis;
		return "the machine has no digital input";
	}

protected:
	~Inputs() = default;
};

//! Video outputs, RGBA8888.
class Video
{
public:
	virtual const scemu_video_output_t *video_outputs(int *count) const { *count = 0; return nullptr; }
	virtual core::Size video_size(int output) const = 0;
	virtual void video(int output, uint8_t *rgba) = 0;
	virtual uint32_t video_generation(int output) const = 0;

protected:
	~Video() = default;
};

//! The port for a mouse or a remote.
//! Where the pointer is: its output and the position on it.
struct PointerAt
{
	int output;
	int x;
	int y;
};

class ExtPort
{
public:
	virtual const char *set_ext_port(scemu_ext_port_t device)
	{
		(void)device;
		return "the machine has no port for a mouse or a remote";
	}
	virtual scemu_ext_port_t ext_port_device() const { return SCEMU_EXT_PORT_EMPTY; }
	virtual void mouse(int dx, int dy, unsigned buttons) { (void)dx, (void)dy, (void)buttons; }
	virtual bool pointer_set(int output, int x, int y) { (void)output, (void)x, (void)y; return false; }
	virtual std::optional<PointerAt> pointer_get() { return std::nullopt; }
	virtual void remote_key(scemu_remote_key_t key, bool down) { (void)key, (void)down; }
	virtual void remote_dial(int steps) { (void)steps; }
	virtual uint32_t remote_leds() const { return 0; }

protected:
	~ExtPort() = default;
};

class Board;

//! What the library needs of a model's board before there is one: its ROM check, the mends its program takes, and
//! the board made and started (nullptr with *error set).
struct BoardType
{
	const char *(*validate_roms)(const scemu_roms_t *roms);
	uint32_t (*fixes_known)(const void *program_rom, size_t size);
	std::unique_ptr<Board> (*create)(const scemu_roms_t *roms, const scemu_config_t *config, const char **error);
};

//! One machine: what scemu's API asks of every board, with what a machine may lack defaulted.
class Board
{
public:
	virtual ~Board() = default;

	virtual void reset() = 0;
	virtual void run_frame() = 0;
	virtual bool idle() const = 0;
	virtual uint64_t frame() const = 0;
	virtual uint64_t rom_id() const = 0;
	virtual uint32_t sample_rate() const = 0;
	virtual int output_count() const = 0;
	virtual int32_t output(int pair, int channel) const = 0;
	/* the output's samples a frame, evenly spaced, where an analog stage gives more than the frame's one (the hold's
	 * images above half the frame rate); the output's rate is sample_rate times this */
	virtual int output_phases() const { return 1; }
	virtual int32_t output_at(int pair, int channel, int phase) const { (void)phase; return output(pair, channel); }
	virtual core::MidiQueue *midi() = 0;
	virtual void set_midi_out(scemu_midi_out_fn fn, void *user) = 0;
	virtual void button(scemu_button_t button, bool down) = 0;
	virtual uint32_t leds() const = 0;
	virtual size_t nvram_size() const = 0;
	virtual size_t nvram_get(void *buffer, size_t size) const = 0;
	virtual bool nvram_set(const void *buffer, size_t size) = 0;
	virtual bool nvram_fits(size_t size) const { return size == nvram_size(); }
	virtual void state_register(core::StateRegistry *reg) = 0;

	//! Which firmware mends are on, as SCEMU_FIX_* bits.
	virtual uint32_t fixes() const { return 0; }
	//! The board resets its own battery memory to the factory's; without, the API power-cycles the machine itself.
	virtual bool has_factory_reset() const { return false; }
	virtual bool factory_reset() { return false; }
	virtual bool memory_damaged() const { return false; }
	//! The save memory as a blank part holds it; false where the API is to zero it.
	virtual bool clear_memory() { return false; }
	virtual bool has_clear_memory() const { return false; }
	virtual void power_cycled() {}
	virtual bool save_start_up(bool usb) { (void)usb; return false; }
	virtual void read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width)
	{
		(void)space, (void)address, (void)buffer, (void)count, (void)width;
	}

	virtual const scemu_lcd_t *lcd() { return nullptr; }
	virtual void lcd_ack() {}
	virtual scemu_display_kind_t display_kind() const { return SCEMU_DISPLAY_NONE; }
	virtual bool bitmap(uint8_t *frame) { (void)frame; return false; }
	virtual uint32_t bitmap_generation() const { return 0; }
	virtual core::Size bitmap_size() const { return {}; }
	virtual int segments(uint8_t *digits, int max) const { (void)digits, (void)max; return 0; }
	virtual bool backlight() const { return true; }
	//! Each lamp's level, 0-15, lamp n being bit n of leds(); a lit lamp is 15 here.
	virtual void led_levels(uint8_t *levels, int count) const
	{
		const uint32_t low = leds();
		for (int n = 0; n < count; n++)
			levels[n] = n < 32 && (low >> n) & 1 ? 15 : 0;
	}

	virtual void dial(int steps) { (void)steps; }
	virtual void knob(int knob, int steps) { (void)knob, (void)steps; }
	virtual void control_set(int number, int value) { (void)number, (void)value; }
	virtual int control_get(int number) const { (void)number; return -1; }
	virtual int knob_count() const { return 0; }

	virtual void set_computer_switch(scemu_computer_switch_t sw) { (void)sw; }
	virtual void set_active_sensing(bool on) { (void)on; }
	virtual const char *set_option_board(bool fitted) { (void)fitted; return "the machine takes no option board"; }
	virtual bool option_board() const { return false; }
	//! The Controller its battery memory keeps; -1 where it keeps none.
	virtual int controller() const { return -1; }
	virtual bool has_controller() const { return false; }
	virtual void set_controller(int controller) { (void)controller; }
	//! A setting its battery memory keeps by key (scemu_unit_setting); -1 where it keeps none of that key.
	virtual int unit_setting(const char *key) const { (void)key; return -1; }
	//! Writes one; nullptr, or why it cannot.
	virtual const char *set_unit_setting(const char *key, int value) { (void)key, (void)value; return "the machine keeps no such setting"; }

	virtual analog::Stage *analog() { return nullptr; }

	//! The parts a machine may have, or nullptr.
	virtual Slots *slots() { return nullptr; }
	virtual DataCard *data_card() { return nullptr; }
	virtual Simms *simms() { return nullptr; }
	virtual Drives *drives() { return nullptr; }
	virtual Inputs *inputs() { return nullptr; }
	virtual Video *video() { return nullptr; }
	virtual periph::UsbHost *usb_port() { return nullptr; }
	//! A second initiator on the machine's SCSI bus, which its controller answers as a target: none by default.
	virtual periph::ScsiHost *scsi_host() { return nullptr; }
	virtual ExtPort *ext_port() { return nullptr; }
	const Slots *slots() const { return const_cast<Board *>(this)->slots(); }
	const DataCard *data_card() const { return const_cast<Board *>(this)->data_card(); }
	const Simms *simms() const { return const_cast<Board *>(this)->simms(); }
	const Drives *drives() const { return const_cast<Board *>(this)->drives(); }
	const Video *video() const { return const_cast<Board *>(this)->video(); }
	const ExtPort *ext_port() const { return const_cast<Board *>(this)->ext_port(); }
};

}

}

#endif
