#ifndef SCEMU_SD_H
#define SCEMU_SD_H

#include <cstdint>
#include <cstddef>
#include "scemu/scemu.h"
#include "board/board.h"
#include "board/kit.h"
#include "scemu/scemu.h"
#include "cpu/sh2.h"
#include "dsp/xv.h"
#include "core/bus.h"
#include "dsp/mr.h"
#include "periph/lcd.h"
#include "periph/st7565.h"
#include "periph/cs8427.h"
#include "periph/flash.h"
#include "periph/usb_midi.h"
#include "core/midi_queue.h"
#include "core/jit.h"
#include "analog/xv_out.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::board
{

/* The SD-80 and SD-90 boards: an SH7709 with two linked XV chips over one wave ROM set, the panel and the display on
 * chip #0's pins.  One frame of the chips' 44.1 kHz is the unit of time: the CPU runs its share of 96 MHz (the SD-80)
 * or 100 MHz (the SD-90), the encoders' 1 kHz step, and chip #0 produces its sample and then #1's.  On the SD-90 the
 * MR3 then runs its sample: it mixes the tone generator, the inputs and the AFX into the four output pairs. */

#define SD80_CPU_CLOCK 96000000u
#define SD90_CPU_CLOCK 100000000u
#define SD_XV_CLOCK 16934400u
#define SD_RATE 44100u
#define SD_STEP_HZ 1000u

#define SD80_FLASH_SIZE 0x200000u
#define SD90_FLASH_SIZE 0x400000u
#define SD90_FLASH_IMAGE_SIZE 0x300000u
#define SD80_FLASH_DEVICE 0x00e9
#define SD90_FLASH_DEVICE 0x00b5
#define SD90_PARAMETER_BASE 0x8000u
#define SD90_PARAMETER_SIZE 0x8000u
#define SD90_SETTINGS 0xa000u
#define SD90_SETTINGS_SIZE 0x2000u
#define SD90_RECORD_SIZE 0x28u
#define SD_SDRAM_BASE 0x08000000u
#define SD_SDRAM_SIZE 0x400000u
#define SD_WAVE_ROM_SIZE 0x2000000u
#define SD80_OUTPUTS 2
#define SD90_OUTPUTS 4
#define SD90_INPUTS 5
#define SD90_PAIR_LINE 0
#define SD90_PAIR_MIC 1
#define SD90_PAIR_OPTICAL 2
#define SD90_PAIR_COAXIAL 3
#define SD90_PAIR_USB 4
/* the digital pairs' places in digital_in and digital_rate */
constexpr int sd90_digital(int pair) { return pair - SD90_PAIR_OPTICAL; }
/* parts A and B: MIDI IN 1 and 2 in MIDI mode, the USB's cables 0 and 1 in USB mode */
#define SD_MIDI_PORTS 2
#define SD_USB_CABLES 4
#define SD_USB_PACKETS 256
#define SD_KNOBS 3
#define SD_SETTLE_SECONDS 2u

#define SD_USB_REGS 16
#define SD_USB_BUFFER 32

class Sd80 : public Board
{
public:
	static const BoardType type;
	static const char *validate_roms(const scemu_roms_t *roms);
	static std::unique_ptr<Board> create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error);
	Sd80(const Sd80 &) = delete;
	Sd80 &operator=(const Sd80 &) = delete;

	void reset() override;
	void run_frame() override;
	bool idle() const override;
	void button(scemu_button_t button, bool down) override;
	/* the VALUE encoder */
	void dial(int steps) override;
	/* a computer on the USB, at any time: the SD-80 in USB mode, the SD-90's USB configured in USB mode */
	void set_usb_host(bool on);
	void set_computer_switch(scemu_computer_switch_t sw) override;
	/* the save memory cleared: the SD-80 keeps its settings in ROM and has none */
	bool has_clear_memory() const override { return true; }
	bool clear_memory() override;
	bool has_factory_reset() const override { return true; }
	bool factory_reset() override;
	uint32_t leds() const override;
	void state_register(core::StateRegistry *reg) override;
	uint64_t frame() const override;
	uint64_t rom_id() const override;
	uint32_t sample_rate() const override;
	int output_count() const override;
	int32_t output(int pair, int channel) const override;
	analog::Stage *analog() override;
	core::MidiQueue *midi() override;
	void set_midi_out(scemu_midi_out_fn fn, void *user) override;
	const scemu_lcd_t *lcd() override;
	void lcd_ack() override;
	scemu_display_kind_t display_kind() const override;
	core::Size bitmap_size() const override;
	size_t nvram_size() const override;
	size_t nvram_get(void *buffer, size_t size) const override;
	bool nvram_set(const void *buffer, size_t size) override;
	int unit_setting(const char *key) const override;
	const char *set_unit_setting(const char *key, int value) override;
	void read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width) override;

	/* for the tests */
	bool sd90() const { return sd90_; }
	uint32_t cpu_clock() const { return cpu_clock_; }
	bool usb_host() const { return usb_host_; }
	bool usb_start() const { return usb_start_; }
	uint64_t switches() const { return switches_; }
	int32_t dial_pending() const { return dial_pending_; }
	int32_t knob_pending(int which) const { return knob_pending_[which]; }
	int32_t mr3_in(int lane) const { return mr3_in_[lane]; }

	std::unique_ptr<uint8_t[]> flash;
	std::unique_ptr<uint16_t[]> wave_cells;
	std::unique_ptr<uint8_t[]> sdram;
	core::Space wave{};
	cpu::Sh2 cpu{};
	dsp::Xv chip[2]{};
	periph::Lcd hd44780{};
	periph::St7565 glcd{};
	periph::Flash fl{};
	dsp::Mr mr{};
	periph::Cs8427 dix{};
	analog::Stage analog_out{};

protected:
	explicit Sd80(bool sd90) : sd90_(sd90) {}
	template <class B> static std::unique_ptr<B> make(const scemu_roms_t *roms, const scemu_config_t *config,
	                                                  const char **error);
	void state_board(core::StateRegistry *reg);
	void state_end(core::StateRegistry *reg);
	bool init(const scemu_roms_t *roms, const scemu_config_t *config);
	void tg_reset_w(bool state);
	bool enca() const;
	uint8_t knob_a() const;
	uint8_t knob_b() const;
	void update_knobs();
	void step_encoder();
	void step_knobs();
	uint8_t ipc_read(uint32_t address);
	bool usb_mode() const;
	bool usb_link() const;
	void usb_deliver(const uint8_t *packet);
	void ipc_write(uint32_t address, uint8_t data);
	void irq_pulse(int line);
	uint32_t usb_peek() const;
	void usb_pop();
	void usb_flush();
	void ipc_frame();
	bool usb_running() const;
	uint8_t usb_read(uint32_t offset) const;
	void usb_take_message();
	void usb_write(uint32_t offset, uint8_t data);
	void usb_frame();
	int decode(uint32_t address, uint32_t *offset) const;
	void flash_bus_write(uint32_t offset, uint16_t data);
	const uint8_t *newest_record() const;
	uint8_t *own_record() const;
	bool usb_start_mode() const;
	bool usb_take(int cable, uint8_t byte);
	bool display_changed();
	static uint32_t bus_read_port32(void *user, int port);
	static void bus_write_port32(void *user, int port, uint32_t data, uint32_t ctrl);
	static uint8_t bus_read8(void *user, uint32_t address);
	static uint16_t bus_read16(void *user, uint32_t address);
	static void bus_write8(void *user, uint32_t address, uint8_t data);
	static void bus_write16(void *user, uint32_t address, uint16_t data);
	static void bus_sci_tx(void *user, int channel, uint8_t byte);
	static void chip0_irq(void *user, bool state);
	static void chip1_irq(void *user, bool state);
	static uint64_t chip0_switches(void *user);
	static void chip0_led(void *user, unsigned number, uint8_t level);
	static void chip0_lcd(void *user, unsigned rs, uint8_t data);
	static bool midi_take(void *user, int port, uint8_t byte);
	static bool state_restored(void *user);

	core::JitAlloc jit_{};
	uint64_t rom_id_{};
	bool sd90_{};
	uint32_t cpu_clock_{};
	uint32_t flash_size_{};

	uint32_t cpu_overshoot_{};
	uint64_t cycle_acc_{};
	bool code_flush_{};

	bool tg_reset_{};
	bool dac_reset_{};
	bool amute_{};

	uint8_t uipc_step_{};

	uint8_t usb_state_{};
	uint8_t usb_reg_[SD_USB_REGS]{};

	/* the computer's side of the USB: a computer on it, on the SD-80 USB mode, on the SD-90 also USB as the MIDI Start
	 * Up a fresh memory is given; the packets it sends, oldest first */
	bool usb_host_{};
	/* the SD-90 in USB mode, as its newest settings record had it when the machine started */
	bool usb_start_{};
	periph::UsbMidi usb_in_[SD_USB_CABLES]{};
	uint32_t usb_packets_[SD_USB_PACKETS]{};
	uint16_t usb_head_{};
	uint16_t usb_count_{};

	/* the SD-80's mailboxes once the handshake is over: whether the firmware has been told of a computer, the frames
	 * before it is, the byte waiting in UIPC(1) with its status, the packet going out through UIPC(0) */
	bool ipc_online_{};
	uint32_t ipc_announce_{};
	int16_t ipc_control_{};
	bool ipc_waiting_{};
	uint8_t ipc_status_{};
	uint8_t ipc_byte_{};
	uint8_t ipc_index_{};
	uint8_t ipc_tx_[4]{};
	uint8_t ipc_tx_count_{};
	bool ipc_tx_event_{};

	/* the SD-90's window once the link runs: the controller's reason and message, the host's message, the host's
	 * ring nearly full, a reason 3 owed */
	uint8_t usb_reason_{};
	uint8_t usb_out_count_{};
	uint8_t usb_out_[SD_USB_BUFFER]{};
	uint8_t usb_host_count_{};
	uint8_t usb_host_buffer_[SD_USB_BUFFER]{};
	bool usb_ring_full_{};
	bool usb_reply_{};
	/* the SD-90's controller has told the firmware its USB is configured: a computer on it in USB mode */
	bool usb_configured_{};

	/* the MR3's eight input lanes for the frame being run: 0/1 the tone generator (chip #0's first pair, as it leaves
	 * the chip, which reaches the MR3 at half its value), 2/3 the analog input, 4/5 the digital input, 6/7 the
	 * computer's audio; set before each frame, so not part of a state */
	int32_t mr3_in_[8]{};
	/* the SD-90's digital transceiver on port D, the digital input pairs' signals (optical, coaxial, USB): the rates
	 * declared (0 for none) and the frames of the pair being run, and the jack SCPDR bit 5 picks (0 optical, 1
	 * coaxial, as an index of those) */
	uint8_t dix_jack_{};
	bool line_in_{};              /* PDDR bit 7: LINE IN, else MIC/GUITAR, on MR3 lanes 2/3 */
	int32_t analog_in_[2][2]{};   /* LINE IN and MIC/GUITAR as the host gives them */
	uint32_t digital_rate_[3]{};
	int32_t digital_in_[3][2]{};

	uint64_t switches_{};
	uint16_t leds_{};
	uint32_t step_acc_{};
	int32_t dial_pending_{};
	uint8_t encoder_phase_{};
	int32_t knob_pending_[3]{};
	bool knob_latched_[3]{};
	bool knob_up_[3]{};

	uint64_t frame_{};
	analog::Linear analog_model_{};
	uint64_t stable_since_{};
	uint32_t display_seen_{};
	uint8_t lcd_seen_[80]{};
	scemu_lcd_t lcd_view_{};
	Sh2Midi midi_{};

private:
	Sd80() : Sd80(false) {}
};

/* The SD-90: the MR3 with its inputs and AFX, a graphic glass, three knobs, the USB controller with audio, the
 * settings in flash. */
class Sd90 final : public Sd80, public Inputs
{
public:
	static const BoardType type;
	static const char *validate_roms(const scemu_roms_t *roms);
	static std::unique_ptr<Board> create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error);

	void reset() override;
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
	void state_register(core::StateRegistry *reg) override;
	int output_count() const override;
	int32_t output(int pair, int channel) const override;
	const scemu_lcd_t *lcd() override;
	scemu_display_kind_t display_kind() const override;
	bool bitmap(uint8_t *frame) override;
	uint32_t bitmap_generation() const override;
	core::Size bitmap_size() const override;
	Inputs *inputs() override { return this; }

private:
	friend class Sd80;
	Sd90() : Sd80(true) {}
};

}

#endif
