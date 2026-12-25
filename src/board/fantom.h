#ifndef SCEMU_FANTOM_H
#define SCEMU_FANTOM_H

#include <cstdint>
#include <cstddef>
#include "scemu/scemu.h"
#include "board/board.h"
#include "board/board_shared.h"
#include "cpu/sh2.h"
#include "dsp/xv.h"
#include "core/bus.h"
#include "periph/m66273.h"
#include "periph/flash.h"
#include "periph/i2c_eeprom.h"
#include "periph/fdc37c78.h"
#include "core/midi_queue.h"
#include "core/jit.h"
#include "analog/xv_out.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::board
{

/* The Fantom (FA-76) board: an SH7709A with one XV, the 320 x 240 glass on an M66273, the key scan chip, the
 * analogue controls and the floppy drive on an FDC37C78.  One frame of the XV's 44.1 kHz is the unit of time: the CPU
 * runs its share of 132 MHz, the M66273 its share of 12 MHz in step with it, the key scan counts 100 us units and the
 * encoder plays a phase every 2 ms. */

#define FANTOM_CPU_CLOCK 132000000u
#define FANTOM_LCD_CLOCK 12000000u
#define FANTOM_XV_CLOCK 16934400u
#define FANTOM_RATE 44100u
#define FANTOM_KEYSCAN_HZ 10000u
#define FANTOM_ENCODER_HZ 500u

#define FANTOM_FLASH_SIZE 0x400000u
#define FANTOM_USER_BASE 0x200000u
#define FANTOM_SETTINGS_BASE 0xC000u
#define FANTOM_SETTINGS_SIZE 0x4000u
#define FANTOM_SDRAM_BASE 0x0c000000u
#define FANTOM_SDRAM_SIZE 0x1000000u
#define FANTOM_WAVE_ROM_SIZE 0x2000000u
#define FANTOM_EEPROM_SIZE I2C_EEPROM_24C08_SIZE
#define FANTOM_OUTPUTS 2
#define FANTOM_MIDI_PORTS 2
#define FANTOM_SETTLE_SECONDS 2u

#define FANTOM_SRJV80_SLOTS 1
#define FANTOM_SRX_SLOTS 2

#define FANTOM_KEYS 88
#define FANTOM_KEY_FIFO 64
#define FANTOM_PENDING 256
#define FANTOM_ANALOG 11

class Fantom final : public Board, public Slots, public Drives
{
public:
	static const BoardType type;
	static const char *validate_roms(const scemu_roms_t *roms);
	static std::unique_ptr<Board> create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error);
	Fantom(const Fantom &) = delete;
	Fantom &operator=(const Fantom &) = delete;

	const char *set_board(scemu_slot_kind_t kind, int slot, const void *image, size_t size) override;
	bool has_board(scemu_slot_kind_t kind, int slot) const override;
	/* a key of the keyboard (0 E1 to 75 G7) down or up, its contacts `travel` units of 100 us apart */
	void move_key(int key, bool down, uint32_t travel);
	/* a byte of the KEYBOARD port's MIDI */
	void keyboard_midi(uint8_t byte);
	/* a disk in the floppy drive, or none with nullptr; an error where it is not a floppy's size */
	const char *set_floppy(const core::Media *media);
	void reset() override;
	void run_frame() override;
	bool idle() const override;
	void button(scemu_button_t button, bool down) override;
	void dial(int steps) override;
	uint32_t leds() const override;
	void led_levels(uint8_t *levels, int count) const override;
	bool has_factory_reset() const override { return true; }
	bool factory_reset() override;
	/* the save memory blank, as a new unit's: the EEPROM and the flash's top half all FF */
	bool has_clear_memory() const override { return true; }
	bool clear_memory() override;
	void state_register(core::StateRegistry *reg) override;
	uint64_t frame() const override;
	uint64_t rom_id() const override;
	uint32_t sample_rate() const override;
	int output_count() const override;
	int32_t output(int pair, int channel) const override;
	analog::Stage *analog() override;
	const char *set_medium(int drive, scemu_medium_kind_t kind, const core::Media *media) override;
	scemu_medium_kind_t medium(int drive) const override;
	core::MidiQueue *midi() override;
	void set_midi_out(scemu_midi_out_fn fn, void *user) override;
	const scemu_lcd_t *lcd() override;
	scemu_display_kind_t display_kind() const override;
	bool bitmap(uint8_t *frame) override;
	uint32_t bitmap_generation() const override;
	core::Size bitmap_size() const override;
	bool backlight() const override;
	size_t nvram_size() const override;
	bool nvram_fits(size_t size) const override;
	size_t nvram_get(void *buffer, size_t size) const override;
	bool nvram_set(const void *buffer, size_t size) override;
	int unit_setting(const char *key) const override;
	const char *set_unit_setting(const char *key, int value) override;
	void read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width) override;
	Slots *slots() override { return this; }
	Drives *drives() override { return this; }

	/* for the tests: an analogue input (MAME's AN0-AN10), the key scan FIFO's events and contacts still to change, the
	 * switch lines */
	uint16_t analog_input(int n) const { return analog_[n]; }
	int key_fifo_count() const { return fifo_count_; }
	int pending_contacts() const { return pending_count_; }
	uint64_t switches() const { return switches_; }

	std::unique_ptr<uint8_t[]> flash;
	std::unique_ptr<uint16_t[]> wave_cells;
	std::unique_ptr<uint8_t[]> sdram;
	core::Space wave{};
	cpu::Sh2 cpu{};
	dsp::Xv chip{};
	periph::Flash fl{};
	periph::I2cEeprom eeprom{};
	periph::M66273 lcdc{};
	periph::Fdc37c78 fdc{};
	analog::Stage analog_out{};

private:
	/* a wave expansion board's socket: its image descrambled, and the first cell of its window */
	struct Slot
	{
		std::unique_ptr<uint8_t[]> image;
		uint32_t size = 0;
		uint32_t first = 0;
	};

	/* an event of the key scan chip's FIFO: status, key and 14-bit stamp */
	struct KeyEvent
	{
		uint8_t status;
		uint8_t key;
		uint16_t time;
	};

	/* a contact due to change at a tick of the key scan's count */
	struct Contact
	{
		uint64_t when;
		uint8_t key;
		uint8_t contact;
		uint8_t state;
	};

	Fantom() = default;
	bool init(const scemu_roms_t *roms, const scemu_config_t *config);
	void update_rom_id();
	void eeprom_default();
	void keyscan_int();
	void keyscan_push(uint8_t status, uint8_t key);
	void contact_w(int key, int contact, int state);
	void keyscan_queue(uint32_t when, int key, int contact, int state);
	void keyscan_travel();
	void keyscan_frame();
	uint16_t keyscan_read(uint32_t offset);
	bool held(int key) const;
	void set_held(int key, bool on);
	void keyboard_note(uint8_t note, uint8_t velocity);
	void keyboard_control(uint8_t control, uint8_t value);
	void lcd_sync();
	uint8_t lcdc_read(uint32_t offset);
	void lcdc_write(uint32_t offset, uint8_t data);
	void flash_bypass();
	void flash_bus_write(uint32_t offset, uint16_t data);
	void keyscan_reset();
	void keyboard_frame();
	void step_encoder();
	void watch_display();
	static uint32_t bus_read_port32(void *user, int port);
	static void bus_write_port32(void *user, int port, uint32_t data, uint32_t ctrl);
	static uint16_t bus_read_adc(void *user, int channel);
	static void bus_sci_txd(void *user, int channel, bool level);
	static void bus_sci_tx(void *user, int channel, uint8_t byte);
	static void lcd_cse(void *user, bool state);
	static void fdc_intrq(void *user, bool state);
	static void fdc_drq(void *user, bool state);
	static uint32_t bus_dma_device_read(void *user, int channel, int width);
	static void bus_dma_device_write(void *user, int channel, int width, uint32_t data);
	static uint8_t bus_read8(void *user, uint32_t address);
	static uint16_t bus_read16(void *user, uint32_t address);
	static void bus_write8(void *user, uint32_t address, uint8_t data);
	static void bus_write16(void *user, uint32_t address, uint16_t data);
	static void xv_irq(void *user, bool state);
	static uint64_t xv_switches(void *user);
	static void xv_led(void *user, unsigned number, uint8_t level);
	static bool midi_take(void *user, int port, uint8_t byte);
	static bool state_restored(void *user);

	core::JitAlloc jit_{};
	uint64_t base_id_{};
	uint64_t rom_id_{};

	Slot srjv80_[FANTOM_SRJV80_SLOTS];
	Slot srx_[FANTOM_SRX_SLOTS];
	uint64_t board_id_[FANTOM_SRJV80_SLOTS + FANTOM_SRX_SLOTS]{};
	bool board_present_[FANTOM_SRJV80_SLOTS + FANTOM_SRX_SLOTS]{};

	uint32_t cpu_overshoot_{};
	uint64_t cycle_acc_{};
	bool code_flush_{};
	uint64_t flash_ns_{};
	uint64_t lcd_mark_{};
	uint64_t lcd_acc_{};

	/* the key scan: its FIFO, the latch the last read took, each key's two contacts, the contacts due to change,
	 * its count of 100 us units and the frame accumulator behind it */
	KeyEvent fifo_[FANTOM_KEY_FIFO]{};
	uint8_t fifo_head_{}, fifo_count_{};
	KeyEvent latch_{};
	uint8_t contacts_[FANTOM_KEYS]{};
	Contact pending_[FANTOM_PENDING]{};
	uint16_t pending_count_{};
	uint64_t ticks_{};
	uint32_t tick_acc_{};

	/* the KEYBOARD port: its message being parsed, the keys it holds down, the analogue inputs (MAME's AN0-AN10) */
	uint8_t kbd_status_{};
	uint8_t kbd_data_[2]{};
	uint8_t kbd_count_{};
	uint8_t kbd_held_[FANTOM_KEYS / 8 + 1]{};
	uint16_t analog_[FANTOM_ANALOG]{};
	bool adsel_{};
	bool backlight_{};                  /* PTD0, not in the state: the port's registers are */

	uint64_t switches_{};
	uint32_t leds_{};
	uint8_t led_level_[SCEMU_FANTOM_LED_COUNT]{};
	bool lamps_set_{};
	uint32_t encoder_acc_{};
	int32_t dial_pending_{};
	uint8_t encoder_phase_{};

	uint64_t frame_{};
	analog::Linear stage_model_{};
	uint64_t stable_since_{};
	uint32_t lcd_generation_{};
	uint8_t vram_seen_[periph::M66273_VRAM_SIZE]{};
	scemu_lcd_t lcd_view_{};
	Sh2Midi midi_{};
};

}

#endif
