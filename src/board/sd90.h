#ifndef SCEMU_SD90_H
#define SCEMU_SD90_H

#include <cstdint>
#include <cstddef>
#include "scemu/scemu.h"
#include "board/board.h"
#include "board/sd_shared.h"
#include "dsp/mr.h"
#include "periph/st7565.h"
#include "periph/cs8427.h"

namespace scemu::board
{

/* The SD-90 board: the CPU runs its share of 100 MHz, the knobs V1-V3 their 1 kHz step; a graphic glass on chip #0's
 * pins, the USB controller with audio a window in area 6, the settings in flash.  After the chips' samples the MR3
 * runs its own: it mixes the tone generator, the inputs and the AFX into the four output pairs. */

#define SD90_CPU_CLOCK 100000000u
#define SD90_FLASH_SIZE 0x400000u
#define SD90_FLASH_IMAGE_SIZE 0x300000u
#define SD90_FLASH_DEVICE 0x00b5
#define SD90_PARAMETER_BASE 0x8000u
#define SD90_PARAMETER_SIZE 0x8000u
#define SD90_RECORD_SIZE 0x28u
#define SD90_OUTPUTS 4
#define SD90_INPUTS 5
#define SD90_PAIR_LINE 0
#define SD90_PAIR_MIC 1
#define SD90_PAIR_OPTICAL 2
#define SD90_PAIR_COAXIAL 3
#define SD90_PAIR_USB 4
/* the digital pairs' places in digital_in and digital_rate */
constexpr int sd90_digital(int pair) { return pair - SD90_PAIR_OPTICAL; }

class Sd90 final : public SdBoard<Sd90>, public Inputs
{
public:
	static const BoardType type;
	static const char *validate_roms(const scemu_roms_t *roms);

	bool idle() const override;
	void button(scemu_button_t button, bool down) override;
	/* V1 */
	void dial(int steps) override;
	/* V1-V3 (0-2) */
	void knob(int which, int steps) override;
	int knob_count() const override;
	/* the save memory cleared: the parameter blocks erased, so that it starts in USB mode */
	bool clear_memory() override;
	/* the MIDI Start Up saved as SYSTEM saves it, a settings record appended, for the next start */
	bool save_start_up(bool usb) override;
	/* the input pairs (0 the analog input, 1 the digital, 2 the computer's audio) for the frame run next */
	void input(int pair, int32_t left, int32_t right) override;
	bool has_digital_input() const override { return true; }
	const char *set_digital_input(int pair, uint32_t rate, bool emphasis) override;
	int output_count() const override;
	int32_t output(int pair, int channel) const override;
	const scemu_lcd_t *lcd() override;
	scemu_display_kind_t display_kind() const override;
	bool bitmap(uint8_t *frame) override;
	uint32_t bitmap_generation() const override;
	core::Size bitmap_size() const override;
	Inputs *inputs() override { return this; }

	/* for the tests */
	int32_t knob_pending(int which) const { return knob_pending_[which]; }
	int32_t mr3_in(int lane) const { return mr3_in_[lane]; }

	periph::St7565 glcd{};
	dsp::Mr mr{};
	periph::Cs8427 dix{};

private:
	friend class SdBoard<Sd90>;
	static constexpr uint32_t CPU_CLOCK = SD90_CPU_CLOCK;
	static constexpr uint32_t FLASH_SIZE = SD90_FLASH_SIZE;
	static constexpr uint16_t FLASH_DEVICE = SD90_FLASH_DEVICE;
	static constexpr int MIDI_SCI = cpu::SH7709_IRDA;
	static constexpr uint32_t RECORD_SIZE = SD90_RECORD_SIZE;
	static constexpr bool RATE_SELECT = true;
	static const uint8_t *record_tag();
	static const uint8_t *factory_record();

	Sd90() = default;
	void load_flash(const uint8_t *image, size_t size);
	bool init_parts();
	void reset_parts();
	void frame_begin();
	void frame_link();
	void frame_step();
	void frame_mix();
	bool display_changed();
	int decode_area6(uint32_t address, uint32_t *offset) const;
	uint8_t area6_read(int dev, uint32_t offset);
	void area6_write(int dev, uint32_t offset, uint8_t data);
	bool area6_write16(int dev, uint32_t offset, uint16_t data);
	uint32_t port_read(int port) const;
	void port_write(int port, uint32_t data, uint32_t ctrl);
	/* USB mode: as the machine started */
	bool usb_mode() const { return usb_start_; }
	/* the controller has said the USB is configured */
	bool usb_link() const { return usb_configured_; }
	bool usb_open() const { return usb_mode() && usb_link(); }
	static int led(unsigned number);
	void lcd_write(unsigned rs, uint8_t data) { glcd.write(rs, data); }
	void state_parts(core::StateRegistry *reg);
	void restored();

	uint8_t knob_a() const;
	uint8_t knob_b() const;
	void update_knobs();
	void step_knobs();
	bool usb_running() const;
	uint8_t usb_read(uint32_t offset) const;
	void usb_write(uint32_t offset, uint8_t data);
	void usb_take_message();
	void usb_frame();
	bool usb_start_mode() const;
	void set_rate(bool rate_48k);

	/* the MR3's eight input lanes for the frame being run: 0/1 the tone generator (chip #0's first pair, as it leaves
	 * the chip, which reaches the MR3 at half its value), 2/3 the analog input, 4/5 the digital input, 6/7 the
	 * computer's audio; set before each frame, so not part of a state */
	int32_t mr3_in_[8]{};
	/* the digital transceiver on port D, the digital input pairs' signals (optical, coaxial, USB): the rates declared
	 * (0 for none) and the frames of the pair being run, and the jack SCPDR bit 5 picks (0 optical, 1 coaxial, as an
	 * index of those) */
	uint8_t dix_jack_{};
	bool line_in_{};              /* PDDR bit 7: LINE IN, else MIC/GUITAR, on MR3 lanes 2/3 */
	int32_t analog_in_[2][2]{};   /* LINE IN and MIC/GUITAR as the host gives them */
	uint32_t digital_rate_[3]{};
	int32_t digital_in_[3][2]{};
	uint32_t display_seen_{};
	scemu_lcd_t lcd_view_{};
	/* the rate the host gives the USB controller at its start (+17, nonzero 48 kHz), and the audio clock's */
	bool usb_rate_48k_{};
	bool rate_48k_{};
};

}

#endif
