#ifndef SCEMU_SD_H
#define SCEMU_SD_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "scemu/scemu.h"
#include "scemu/scemu.h"
#include "cpu/sh2.h"
#include "dsp/xv.h"
#include "core/bus.h"
#include "dsp/mr.h"
#include "periph/lcd.h"
#include "periph/st7565.h"
#include "periph/flash.h"
#include "periph/usb_midi.h"
#include "core/midi_queue.h"
#include "core/jit.h"
#include "analog/xv_out.h"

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
#define SD90_INPUTS 3
/* parts A and B: MIDI IN 1 and 2 in MIDI mode, the USB's cables 0 and 1 in USB mode */
#define SD_MIDI_PORTS 2
#define SD_USB_CABLES 4
#define SD_USB_PACKETS 256
#define SD_KNOBS 3
#define SD_SETTLE_SECONDS 2u

#define SD_USB_REGS 16
#define SD_USB_BUFFER 32

typedef struct sd
{
	jit_alloc_t jit;
	uint64_t rom_id;
	bool sd90;
	uint32_t cpu_clock;

	uint8_t *flash;
	uint32_t flash_size;
	uint16_t *wave_cells;
	space_t wave;
	uint8_t *sdram;

	sh2_t cpu;
	uint32_t cpu_overshoot;
	uint64_t cycle_acc;
	xv_t chip[2];
	lcd_t lcd;
	st7565_t glcd;
	flash_t fl;
	bool code_flush;

	bool tg_reset;
	bool dac_reset;
	bool amute;

	uint8_t uipc_step;

	uint8_t usb_state;
	uint8_t usb_reg[SD_USB_REGS];

	/* the computer's side of the USB: a computer on it, on the SD-80 USB mode, on the SD-90 also USB as the MIDI Start
	 * Up a fresh memory is given; the packets it sends, oldest first */
	bool usb_host;
	/* the SD-90 in USB mode, as its newest settings record had it when the machine started */
	bool usb_start;
	usb_midi_in_t usb_in[SD_USB_CABLES];
	uint32_t usb_packets[SD_USB_PACKETS];
	uint16_t usb_head;
	uint16_t usb_count;

	/* the SD-80's mailboxes once the handshake is over: whether the firmware has been told of a computer, the frames
	 * before it is, the byte waiting in UIPC(1) with its status, the packet going out through UIPC(0) */
	bool ipc_online;
	uint32_t ipc_announce;
	int16_t ipc_control;
	bool ipc_waiting;
	uint8_t ipc_status;
	uint8_t ipc_byte;
	uint8_t ipc_index;
	uint8_t ipc_tx[4];
	uint8_t ipc_tx_count;
	bool ipc_tx_event;

	/* the SD-90's window once the link runs: the controller's reason and message, the host's message, the host's
	 * ring nearly full, a reason 3 owed */
	uint8_t usb_reason;
	uint8_t usb_out_count;
	uint8_t usb_out[SD_USB_BUFFER];
	uint8_t usb_host_count;
	uint8_t usb_host_buffer[SD_USB_BUFFER];
	bool usb_ring_full;
	bool usb_reply;
	/* the SD-90's controller has told the firmware its USB is configured: a computer on it in USB mode */
	bool usb_configured;

	mr_t mr;
	/* the MR3's eight input lanes for the frame being run: 0/1 the tone generator (chip #0's first pair, as it leaves
	 * the chip, which reaches the MR3 at half its value), 2/3 the analog input, 4/5 the digital input, 6/7 the
	 * computer's audio; set before each frame, so not part of a state */
	int32_t mr3_in[8];

	uint64_t switches;
	uint16_t leds;
	uint32_t step_acc;
	int32_t dial_pending;
	uint8_t encoder_phase;
	int32_t knob_pending[3];
	bool knob_latched[3];
	bool knob_up[3];

	uint64_t frame;
	analog_linear_t analog_model;
	analog_stage_t analog;
	uint64_t stable_since;
	uint32_t display_seen;
	uint8_t lcd_seen[80];
	scemu_lcd_t lcd_view;
	midi_queue_t midi;
	scemu_midi_out_fn midi_out;
	void *midi_out_user;
} sd_t;

const char *sd80_validate_roms(const scemu_roms_t *roms);
const char *sd90_validate_roms(const scemu_roms_t *roms);
bool sd_init(sd_t *b, bool sd90, const scemu_roms_t *roms, const scemu_config_t *config);
void sd_release(sd_t *b);
void sd_reset(sd_t *b);
void sd_run_frame(sd_t *b);
bool sd_idle(const sd_t *b);
void sd_button(sd_t *b, scemu_button_t button, bool down);
/* the SD-80's VALUE encoder, or on the SD-90 V1 */
void sd_dial(sd_t *b, int steps);
/* the SD-90's V1-V3 (0-2) */
void sd_knob(sd_t *b, int knob, int steps);
int sd_knob_count(const sd_t *b);
/* a computer on the USB, at any time: the SD-80 in USB mode, the SD-90's USB configured in USB mode */
void sd_set_usb_host(sd_t *b, bool on);
/* the save memory cleared: the SD-90's parameter blocks erased, so that it starts in USB mode; the SD-80 keeps its
 * settings in ROM and has none */
bool sd_clear_memory(sd_t *b);
/* the SD-90's MIDI Start Up saved as SYSTEM saves it, a settings record appended, for the next start; false on the
 * SD-80 */
bool sd_save_start_up(sd_t *b, bool usb);
uint32_t sd_leds(const sd_t *b);
/* the SD-90's input pairs (0 the analog input, 1 the digital, 2 the computer's audio) for the frame run next */
void sd_input(sd_t *b, int pair, int32_t left, int32_t right);

struct state_registry;
void sd_state_register(sd_t *b, struct state_registry *reg);

#endif
