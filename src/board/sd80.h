#ifndef SCEMU_SD80_H
#define SCEMU_SD80_H

#include <cstdint>
#include <cstddef>
#include "scemu/scemu.h"
#include "board/board.h"
#include "board/sd_shared.h"
#include "periph/lcd.h"
#include "analog/xv_out.h"

namespace scemu::board
{

/* The SD-80 board: the CPU runs its share of 96 MHz, the VALUE encoder its 1 kHz step; a character LCD on chip #0's
 * pins, the USB's controller a mailbox in area 6, OUTPUT 1/2 from chip #0's first pair. */

#define SD80_CPU_CLOCK 96000000u
#define SD80_FLASH_SIZE 0x200000u
#define SD80_FLASH_DEVICE 0x00e9
#define SD80_SETTINGS_BEGIN 0x8000u
#define SD80_SETTINGS_END 0xc000u
#define SD80_USER_BEGIN 0x1c0000u
#define SD80_RECORD_SIZE 0x26u
#define SD80_OUTPUTS 2

class Sd80 final : public SdBoard<Sd80>
{
public:
	static const BoardType type;
	static const char *validate_roms(const scemu_roms_t *roms);

	bool idle() const override;
	void button(scemu_button_t button, bool down) override;
	/* the VALUE encoder */
	void dial(int steps) override;
	bool clear_memory() override { return true; }
	/* the settings and user records erased, the start, then the SYSTEM page's Factory Reset pressed from the panel */
	bool factory_reset() override;
	int output_count() const override { return SD80_OUTPUTS; }
	int32_t output(int pair, int channel) const override;
	const scemu_lcd_t *lcd() override;
	void lcd_ack() override;
	scemu_display_kind_t display_kind() const override { return SCEMU_DISPLAY_CHARACTER; }
	core::Size bitmap_size() const override { return { 0, 0 }; }

	/* for the tests */
	int32_t dial_pending() const { return dial_pending_; }

	periph::Lcd hd44780{};

private:
	friend class SdBoard<Sd80>;
	static constexpr uint32_t CPU_CLOCK = SD80_CPU_CLOCK;
	static constexpr uint32_t FLASH_SIZE = SD80_FLASH_SIZE;
	static constexpr uint16_t FLASH_DEVICE = SD80_FLASH_DEVICE;
	static constexpr int MIDI_SCI = cpu::SH7709_SCI;
	static constexpr uint32_t RECORD_SIZE = SD80_RECORD_SIZE;
	static constexpr bool RATE_SELECT = false;
	static const uint8_t *record_tag();
	static const uint8_t *factory_record() { return nullptr; }

	Sd80() = default;
	void load_flash(const uint8_t *image, size_t size);
	bool init_parts();
	void reset_parts();
	void frame_begin();
	void frame_link();
	void frame_step();
	void frame_mix() {}
	bool display_changed();
	bool lcd_shows(const char *text) const;
	void tap(scemu_button_t key);
	void run_seconds(double seconds);
	int decode_area6(uint32_t address, uint32_t *offset) const;
	uint8_t area6_read(int dev, uint32_t offset);
	void area6_write(int dev, uint32_t offset, uint8_t data);
	bool area6_write16(int dev, uint32_t offset, uint16_t data) { (void)dev, (void)offset, (void)data; return false; }
	uint32_t port_read(int port) const;
	void port_write(int port, uint32_t data, uint32_t ctrl);
	/* USB mode: a computer on the USB */
	bool usb_mode() const { return usb_host_; }
	/* the controller has said a computer is on */
	bool usb_link() const { return ipc_online_; }
	bool usb_open() const { return usb_mode(); }
	static int led(unsigned number);
	void lcd_write(unsigned rs, uint8_t data);
	void state_parts(core::StateRegistry *reg);
	void restored();

	bool enca() const;
	void step_encoder();
	uint8_t ipc_read(uint32_t address);
	void ipc_write(uint32_t address, uint8_t data);
	void ipc_frame();

	analog::Linear analog_model_{};
	uint8_t lcd_seen_[80]{};
	scemu_lcd_t lcd_view_{};
};

}

#endif
