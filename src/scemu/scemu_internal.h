#ifndef SCEMU_INTERNAL_H
#define SCEMU_INTERNAL_H

#include "scemu/scemu.h"
#include "core/state.h"
#include "core/media.h"
#include "core/midi_queue.h"
#include "board/xv3080.h"
#include "board/jv1080.h"
#include "board/xv5080.h"
#include "board/jv880.h"
#include "board/sc88.h"
#include "board/sc8850.h"
#include "board/sc8820.h"
#include "board/sc55mk2.h"
#include "board/sc55.h"
#include "board/sd.h"
#include "board/fantom.h"
#include "board/sp700.h"
#include "board/s760.h"
#include "board/s770.h"
#include "scemu/midi_map.h"

/* What a board owes the API, as scemu's board_ops: one machine family's glue, the API
 * dispatching to whichever the model names. */
typedef struct scemu_board_ops
{
	const char *(*validate_roms)(const scemu_roms_t *roms);
	bool (*init)(void *board, const scemu_roms_t *roms, const scemu_config_t *config);
	void (*release)(void *board);
	void (*reset)(void *board);
	void (*run_frame)(void *board);
	bool (*idle)(const void *board);
	uint64_t (*frame)(const void *board);
	uint64_t (*rom_id)(const void *board);
	uint32_t (*sample_rate)(const void *board);
	int (*output_count)(const void *board);
	int32_t (*output)(const void *board, int pair, int channel);
	const char *(*set_board)(void *board, scemu_slot_kind_t kind, int slot, const void *image, size_t size);
	bool (*has_board)(const void *board, scemu_slot_kind_t kind, int slot);
	const char *(*set_data_card)(void *board, const void *image, size_t size, bool write_protected);
	void (*set_data_card_protect)(void *board, bool write_protected);
	bool (*has_data_card)(const void *board);
	bool (*data_card_protected)(const void *board);
	size_t (*data_card_get)(const void *board, void *buffer, size_t size);
	midi_queue_t *(*midi)(void *board);
	void (*set_midi_out)(void *board, scemu_midi_out_fn fn, void *user);
	void (*button)(void *board, scemu_button_t button, bool down);
	uint32_t (*leds)(const void *board);
	const scemu_lcd_t *(*lcd)(void *board);
	void (*lcd_ack)(void *board);
	bool (*bitmap)(void *board, uint8_t *frame);
	uint32_t (*bitmap_generation)(const void *board);
	scemu_display_kind_t (*display_kind)(const void *board);
	void (*dial)(void *board, int steps);
	bool (*memory_damaged)(const void *board);
	bool (*factory_reset)(void *board);
	size_t (*nvram_size)(const void *board);
	size_t (*nvram_get)(const void *board, void *buffer, size_t size);
	bool (*nvram_set)(void *board, const void *buffer, size_t size);
	void (*state_register)(void *board, state_registry_t *reg);
	void (*read)(void *board, scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width);
	const char *(*set_simm)(void *board, int slot, unsigned mb);
	unsigned (*simm)(const void *board, int slot);
	/* a drive's medium as scemu_set_medium puts it (drive and kind checked against the model's drives), and what the
	 * drive is; NULL on a machine without drives */
	const char *(*set_medium)(void *board, int drive, scemu_medium_kind_t kind, const media_t *media);
	scemu_medium_kind_t (*medium)(const void *board, int drive);
	void (*set_cd_speed)(void *board, int drive, unsigned speed);
	uint32_t (*fixes_known)(const void *program_rom, size_t size);
	uint32_t (*fixes)(const void *board);
	/* the Sound Canvases': NULL on the XVs and JVs */
	void (*set_computer_switch)(void *board, scemu_computer_switch_t sw);
	void (*set_active_sensing)(void *board, bool on);
	void (*bitmap_size)(const void *board, int *width, int *height);
	int (*segments)(const void *board, uint8_t *digits, int max);
	/* an input pair's sample for the frame run next; NULL on a machine without inputs */
	void (*input)(void *board, int pair, int32_t left, int32_t right);
	/* the CD-ROM drive at a SCSI ID, or NULL; NULL on a machine with no SCSI bus */
	struct scsi_target *(*cd_drive)(void *board, int drive);
	/* the signal at the digital input (scemu_set_digital_input); NULL on a machine without one */
	const char *(*set_digital_input)(void *board, uint32_t rate, bool emphasis);
	/* the numbered encoders beside the value dial (the SD-90's V1-V3); NULL without them */
	void (*knob)(void *board, int knob, int steps);
	int (*knob_count)(const void *board);
	/* the save memory as a blank part holds it; NULL where it is the battery SRAM, which the API zeroes */
	bool (*clear_memory)(void *board);
	bool (*save_start_up)(void *board, bool usb);
	/* without factory_reset, the API switches the machine off and on itself (scemu.c): what the board does as it
	 * comes up again; NULL for nothing */
	void (*power_cycled)(void *board);
	/* whether the display's backlight is lit; NULL where it always is */
	bool (*backlight)(const void *board);
	/* the system disk an instant boot takes, a copy; NULL on a machine that boots from no disk */
	const char *(*set_system_disk)(void *board, const void *image, size_t size);
	/* the option board of the model's sockets; NULL without one */
	const char *(*set_option_board)(void *board, bool fitted);
	bool (*option_board)(const void *board);
	/* the Controller its battery memory keeps (scemu_controller); NULL where it keeps none */
	int (*controller)(const void *board);
	void (*set_controller)(void *board, int controller);
	/* the video outputs, as scemu_video_outputs lists them, an output each by its number (checked against the count);
	 * NULL without any.  video writes the frame as scemu_video_size gives it, RGBA8888 */
	const scemu_video_output_t *(*video_outputs)(const void *board, int *count);
	void (*video_size)(const void *board, int output, int *width, int *height);
	void (*video)(void *board, int output, uint8_t *rgba);
	uint32_t (*video_generation)(const void *board, int output);
	/* the port for a mouse or a remote, and what reaches it; NULL without one.  pointer_set and pointer_get take a
	 * video output's dots; pointer_set is false where the firmware's pointer is not known */
	const char *(*set_ext_port)(void *board, scemu_ext_port_t device);
	scemu_ext_port_t (*ext_port)(const void *board);
	void (*mouse)(void *board, int dx, int dy, unsigned buttons);
	bool (*pointer_set)(void *board, int output, int x, int y);
	bool (*pointer_get)(void *board, int *output, int *x, int *y);
	void (*remote_key)(void *board, scemu_remote_key_t key, bool down);
	void (*remote_dial)(void *board, int steps);
	uint32_t (*remote_leds)(const void *board);
	/* the floppy drives' events, each at the board's frame */
	void (*set_drive_events)(void *board, void (*fn)(void *user, int drive, scemu_drive_event_t event, bool disk, uint64_t frame),
	                         void *user);
	/* a count that moves on whenever the machine writes to its card; NULL where it takes none */
	uint32_t (*data_card_writes)(const void *board);
	/* the board's analog output stage; NULL, or a stage with no circuit, without a model of it */
	struct analog_stage *(*analog)(void *board);
	/* whether a memory of that size loads (a shorter one saved before the memory grew); NULL: nvram_size's alone */
	bool (*nvram_fits)(const void *board, size_t size);
} scemu_board_ops_t;

/* scemu_read's part the boards share: the CPU's mapped memory a byte an address */
void scemu_peek_cpu(const sh2_t *cpu, uint32_t address, uint8_t *buffer, size_t count);
/* a malloc'd copy of an image, NULL when the memory is short */
uint8_t *scemu_copy(const void *data, size_t size);

/* an FNV-1a hash of a program ROM image, as modes.c's tables name the firmware by */
uint64_t scemu_program_hash(const void *data, size_t size);

extern const scemu_board_ops_t xv3080_board_ops;
extern const scemu_board_ops_t jv1080_board_ops;
extern const scemu_board_ops_t xv5080_board_ops;
extern const scemu_board_ops_t jv880_board_ops;
extern const scemu_board_ops_t sd80_board_ops, sd90_board_ops;
extern const scemu_board_ops_t fantom_board_ops;
extern const scemu_board_ops_t sp700_board_ops;
extern const scemu_board_ops_t s760_board_ops;
extern const scemu_board_ops_t s770_board_ops, s750_board_ops;
extern const scemu_board_ops_t sc55_board_ops, sc55mk2_board_ops, sc88_board_ops, sc88vl_board_ops, sc88pro_board_ops,
	vegspro_board_ops, sc880_board_ops, sc8820_board_ops, sc8850_board_ops;

struct scemu
{
	int model;                        /* its place in scemu_models' list */
	uint64_t program_id;              /* the program ROM's hash, as given (modes.c's tables are keyed by it) */
	scemu_config_t config;
	const char *error;
	const scemu_board_ops_t *ops;
	union
	{
		xv3080_t xv3080;
		jv1080_t jv1080;
		xv5080_t xv5080;
		jv880_t jv880;
		sc88_t sc88;
		sc8850_t sc8850;
		sc8820_t sc8820;
		sc55mk2_t sc55mk2;
		sc55_t sc55;
		sd_t sd;
		fantom_t fantom;
		sp700_t sp700;
		s760_t s760;
		s770_t s770;
	} board;
	midi_map_t map;
	bool active_sensing;
	scemu_midi_out_fn out_fn;
	void *out_user;
	scemu_drive_event_fn drive_fn;
	void *drive_user;
	uint64_t process_from;            /* the board's frame as scemu_process started */
	bool blank;                       /* without the board's own factory reset: the battery memory blank */
	void *fresh;                      /* while it is, the machine as reset, a state */
	size_t fresh_size;
};

#endif
