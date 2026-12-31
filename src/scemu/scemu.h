/*
 * scemu — Roland XV synthesizer emulator library
 *
 * The XV machines as scemu is the Sound Canvases' emulator: one instance is
 * one machine, nothing here is thread-safe, a host drives an instance from
 * one thread and feeds it MIDI before each render call.  Time is counted in
 * frames of the machine's own sample clock, and all offsets are relative to
 * the start of the next render call.
 */
#ifndef SCEMU_H
#define SCEMU_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct scemu_machine scemu_t;


#define SCEMU_WAVE_CHIPS 8

/* ROM images as the machines' dumps.  A wave set comes either as its chips as dumped in wave_chip, in board order, the
 * library undoing their wiring, or descrambled in wave_rom, the chips end to end in the sound chip's address order.
 * The XV-3080: the SH7042's 256 kB mask ROM, the 2 MB program flash, and its two 16 MB wave ROMs IC26 and IC29.  The
 * XV-5080 likewise, with the SH7042A's mask ROM; the Fantom its 4 MB program flash and the same wave set (its IC48 and
 * IC51); the SD-80 and SD-90 their program flash and their own 32 MB wave set (IC28 and IC29).  The JV-1080: the
 * SH7034's 64 kB mask ROM, the 1 MB program ROM, and the four 2 MB wave ROMs IC29, IC28, IC27 and IC26.  The JV-880:
 * the H8/532's 32 kB mask ROM, the 256 kB program ROM, and the two 2 MB wave ROMs IC27 and IC25.  The JD-990: its
 * 512 kB program ROM IC31, each word's high byte first as the CPU reads it (a dump of the 16-bit part in the host's
 * order has each pair of bytes swapped first), and the three 2 MB wave ROMs IC15, IC14 and IC13.  The SP-700: its two
 * EPROMs, IC54 (256 kB, with the boot block) as boot_rom and IC55 (128 kB) as program_rom, and no wave ROM.  The S-760:
 * its 32 kB boot ROM IC15 as program_rom (boot_rom is taken too), and no wave ROM; its system comes from a disk.  The
 * S-770 and S-750 likewise: the boot ROM (the S-770's 1.12 or 1.00, 16 kB; the S-750's 1.02, 32 kB, or its Turbo Kit's
 * 1.50, 16 kB, which brings the kit's 16 MHz clock with it).  The M1R: its two EPROMs interleaved in 128 kB, IC32's bytes
 * the even ones, the 64 kB table ROM (IC20, IC26 and IC30 alike) as tone_rom, and its eight 512 kB wave ROMs IC36 to IC43.
 * The 01R/W: its two EPROMs interleaved in 512 kB, IC31's bytes the even ones, and its wave ROMs as the 01/W Pro's five of
 * 2 MB, IC5 to IC9, from which the library makes the rack's own (or the rack's six of 1 MB, IC47 to IC52, made from the
 * Pro's); optionally the waveshaper's 128 kB table IC43 as tone_rom, in place of the library's own, and the T6963C's
 * character ROM as lcd_rom.
 * The Wavestation A/D: its two EPROMs interleaved in 256 kB, IC41's bytes (the high ones) the even ones; its eight 512 kB
 * wave ROMs, the base's IC8 and IC7 (8 bits), IC6 and IC5 (the low and high byte), then the EX's IC3 and IC2, IC4 and IC1;
 * and the T6963C's character ROM as lcd_rom.
 * The Wavestation SR: its two EPROMs interleaved in 512 kB, IC22's bytes (the high ones) the even ones; its four 1 MB wave
 * ROMs 814 (IC1), 815 (IC2), 816 (IC3) and 817 (IC4).
 * The 03R/W: its 256 kB EPROM; its five 1 MB wave ROMs 2B9 (IC1), 2B8 (IC2), 3B0 (IC3), 3B1 (IC6) and 3B2 (IC7). */
typedef struct scemu_roms
{
	const void *boot_rom;
	size_t boot_rom_size;
	const void *program_rom;
	size_t program_rom_size;
	const void *wave_rom;
	size_t wave_rom_size;
	/* The Sound Canvases: the program ROM (the SC-8850's 1 MB program flash, the SC-8820's 2 MB flash), the CPU's
	 * internal ROM as boot_rom where it has one, the wave chips (the SC-88's IC14, IC8, IC7, IC6; the SC-55's GSS A, B
	 * and C, IC28, IC27, IC26; the SC-8850's IC53 and IC54; the SC-8820's IC7 and IC8), and the SC-8850's 2 MB tone
	 * parameter flash.  The SC-88Pro and the VE-GS Pro also take the SC-8850's or the SC-8820's wave set, whose first
	 * 20 MB is theirs; a descrambled SC-55 or SC-55mkII set leaves out the repeats of its smaller chips. */
	const void *wave_chip[SCEMU_WAVE_CHIPS];
	size_t wave_chip_size[SCEMU_WAVE_CHIPS];
	int wave_chip_count;
	const void *tone_rom;
	size_t tone_rom_size;
	/* The S-770's and S-750's LCD controller's character ROM, the T6963C's 1 kB CG ROM 0101 (MAME's t6963c_0101.bin);
	 * optional: without it the characters it holds are blank. */
	const void *lcd_rom;
	size_t lcd_rom_size;
	/* The M1R's (64 kB) or 01R/W's (96 kB) battery memory with its factory sounds, as scemu_nvram_set takes it, of the program ROM's version;
	 * optional: with it a blank memory counts as damaged and scemu_factory_reset fills it. */
	const void *factory_ram;
	size_t factory_ram_size;
} scemu_roms_t;

/* Executable memory for the code generators; both hooks NULL selects the
 * library's own allocator.  The returned block must be writable and executable. */
typedef struct scemu_config
{
	void *(*exec_alloc)(size_t size, void *user);
	void (*exec_free)(void *block, void *user);
	void *user;
	/* run the SH-2 firmware through the interpreter rather than the dynamic
	 * translator (also SCEMU_SH2_JIT=0 in the environment); the JV-880's H8/532 likewise */
	bool sh2_interpreter;
	/* the mistakes in Roland's firmware to mend (SCEMU_FIX_*), none by default */
	uint32_t fixes;
} scemu_config_t;

/* Mistakes in Roland's firmware the library can mend, as bits of scemu_config_t's fixes.  A fix is a patch of the
 * program as the machine runs it, made only where the program holds the bytes of the version it was written for; on
 * any other the bit is ignored.  A mended machine is no longer the firmware as dumped, so none is on by default.
 *
 * SCEMU_FIX_TIMER_RELINK, the XV-3080's version 1.11: a patch or performance selected while the one selected before
 * is still being set up on that part (a program change in a quick run of them, the more likely while the unit is
 * answering a data request) can put the part's software timer on the firmware's list of them a second time.  The
 * list then turns on itself and the timers behind it never run: the unit answers no data request again (and may
 * take no MIDI at all) until it is switched off.  Mended, a timer started while it is on the list stays where it is,
 * and one started while it is being run runs again one tick later. */
#define SCEMU_FIX_TIMER_RELINK (1u << 0)
/* SCEMU_FIX_XFER_MASKED, the XV-5080's on-chip ROM: a note played on a Multi-Partial Patch while the panel reads the
 * sample memory (its PATCH PLAY page draws the partial of each key played) can leave the panel's lookup a sample's
 * name in place of a block header, which it follows into the wave memory (the field drawn wrong, or the panel stopped
 * where the walk loops), and a write the same way can damage the sample memory.  Mended, the word transfers take no
 * interrupt between the request and the words. */
#define SCEMU_FIX_XFER_MASKED (1u << 1)
/* SCEMU_FIX_DT1_DP, the JD-990's version 1.05: a Data Set of three data bytes or more, taken while the panel is on
 * an edit page (a tone's WG, TVF or TVA, a performance part, the rhythm effects, UTILITY), puts the receive message
 * into the timer of the task that walks the voices.  Its period goes from 10 ms to 21 ms, and the envelopes, the
 * tone delay and whatever else the walk times run about twice as slow until the unit is switched off.  Mended, the
 * message goes to the display as the firmware means it to. */
#define SCEMU_FIX_DT1_DP (1u << 2)

/* Wave expansion boards.  An SR-JV80 board is a 2 to 8 MB mask ROM, a multiple of
 * 512 kB, in one of four sockets (EXP A to EXP D); an SRX board is 32 MB, in
 * one of two (EXP E and EXP F); an SO-PCM1 PCM card, in the JV-1080's one card slot,
 * is 1 or 2 MB.  The JV-880 has one SR-JV80 socket (slot 0, its EXP board) and one PCM card slot, and the JD-990 the same
 * (its PCM card an SO-PCM1 or an SO-JD80).
 * Boards and cards are given as the ROM was dumped, with its address and data lines in the board's
 * order: the library undoes them. */
typedef enum scemu_slot_kind
{
	SCEMU_SLOT_SRJV80,
	SCEMU_SLOT_SRX,
	SCEMU_SLOT_PCM
} scemu_slot_kind_t;

#define SCEMU_SRJV80_SLOTS 4
#define SCEMU_SRX_SLOTS 4
#define SCEMU_PCM_SLOTS 1

/* What a model takes: its SR-JV80 sockets (A on), its SRX sockets (E on), a PCM card (SO-PCM1), a DATA or
 * MEMORY card that scemu keeps, with the card's kind ("M-512E", "M-256E", "SmartMedia"), its SIMM slots for
 * sample memory, the SCSI IDs a unit may take (0 to scsi_ids - 1), its CD-ROM drives' speed, its floppy drives
 * and an option board.  All zero for a model not emulated. */
typedef struct scemu_model_sockets
{
	int srjv80;
	int srx;
	bool pcm_card;
	bool data_card;
	const char *data_card_kind;
	int simm_slots;
	int scsi_ids;
	int cd_speed;                    /* its CD-ROM drives' speed when attached, a multiple of 150 kB/s */
	int floppy_drives;
	const char *option_board;        /* the option board it takes, by its name ("OP-760-1"); NULL for none */
	bool option_board_out;           /* it comes without it: a host fits it only when asked */
	const char *ext_port;            /* its port for a mouse or a remote, as the panel names it ("EXT CTRL"); NULL for
	                                  * none (scemu_set_ext_port) */
} scemu_model_sockets_t;

/* A stereo pair of a machine's audio, an output or an input, as its rear panel names it.  A host may wire each pair
 * to channels of its own (a plugin's buses, a sound card's channels), or mix the outputs into one stereo pair: `mixed`
 * says whether such a mix takes this one.  It is false for a pair that by default carries what another already
 * does (the SD-90's OUTPUT 2, digital output and record output repeat OUTPUT 1's mix or part of it), so that a mix of
 * every pair does not sound the same thing twice. */
typedef struct scemu_pair
{
	const char *name;                /* as the panel prints it: "OUTPUT A (MIX)", "DIGITAL IN" */
	const char *key;                 /* a short word for a host's settings and bus ids, unique among the model's
	                                  * outputs or inputs: "a", "out2", "digital" */
	bool mixed;
	bool digital;                    /* a digital connection (S/PDIF, optical); an input of these is declared with
	                                  * scemu_set_digital_input */
} scemu_pair_t;

/* A jack of an analog pair, as the panel names it, with what its switch contact does while no plug is in it.  A pair
 * may have one jack a channel, one jack for both (a single INPUT, its pair's left channel; the right is not heard),
 * or none (a digital input).  A jack that is empty gives its channel nothing: its contact grounds the line,
 * or the line hangs on the stage's own resistor to ground, or, on the S-770, takes the rear XLR's, which the library
 * does not model.  Where `normal` names another jack, the contact instead joins this jack's line to that jack's tip
 * while this one is empty, so that a lone plug in that one feeds both channels (INPUT R normalled to INPUT L (MONO)).
 * The library takes the source as stiff: the second stage on it does not change its voltage.
 *
 * An output jack's `normal` is the jack whose channel its plug also carries while that jack is empty: the empty
 * jack's contact joins the two channels' tails at this jack's tip, so that a lone plug in OUTPUT L (MONO) carries the
 * pair's mono sum, each channel at `level` of what it gives with both plugged (about a half; a little more for the
 * load the tails then share).  Where both jacks of a pair name each other, a lone plug in either carries the sum.  An
 * output pair may have a jack a channel, two jacks on one channel in parallel, or one jack for both channels,
 * `channel` -1. */
typedef struct scemu_jack
{
	const char *name;                /* as the panel prints it: "INPUT L (MONO)" */
	const char *key;                 /* as the panel maps name the socket, unique among the model's jacks of one
	                                  * direction: "in-l" on a rear panel, "input-l" and "mic" on a front one */
	int pair;                        /* the pair of scemu_process it belongs to */
	int channel;                     /* 0 left, 1 right; -1, an output's, both */
	int normal;                      /* the jack, by its index in the model's list, whose signal this one's channel
	                                  * carries while it is empty (an output's: while that one is empty); -1 for none */
	double level;                    /* an output's with a normal: each channel's factor in the sum; 0 for an input */
} scemu_jack_t;

/* A MIDI port of a machine's, an input or an output, as scemu_midi_write's and the MIDI out callback's port numbers
 * count them, named as the panel names its jacks or, on the SD-80 and SD-90, as the parts they play. */
typedef struct scemu_midi_port
{
	const char *name;                /* "MIDI IN A", "PART A" */
	const char *key;                 /* a short word for a host's settings, unique among the model's inputs or
	                                  * outputs: "in", "a" */
} scemu_midi_port_t;

/* A model is named by a string: its name on the unit in lower case, without punctuation ("xv5080", "jv880").  The
 * library lists the models it knows in series, a family each, and a series' members oldest first; a new model takes
 * its place in its series and nothing else moves.  Not every one is emulated: the others are there so that a list
 * of the family has its place for them. */
typedef struct scemu_model_info
{
	const char *name;                /* what scemu_create takes */
	const char *title;               /* as the unit prints it: "XV-5080" */
	const char *series;              /* its family's: "XV" */
	bool emulated;
	bool headless;                   /* no front panel: a card, a module without keys */
	scemu_model_sockets_t sockets;
	/* the audio pairs of an emulated model, in scemu_process's order: what scemu_output_count and scemu_input_count
	 * give once it is made, known before (a plugin declares its buses from them) */
	const scemu_pair_t *outputs;
	int output_count;
	const scemu_pair_t *inputs;
	int input_count;
	/* the jacks of its analog input pairs, in the order scemu_set_input_plugs numbers them */
	const scemu_jack_t *input_jacks;
	int input_jack_count;
	/* the jacks of its analog output pairs, in the order scemu_set_output_plugs numbers them */
	const scemu_jack_t *output_jacks;
	int output_jack_count;
	/* its MIDI ports, in port order */
	const scemu_midi_port_t *midi_inputs;
	int midi_input_count;
	const scemu_midi_port_t *midi_outputs;
	int midi_output_count;
	/* the variants of its analog output stage (scemu_set_analog), the board's own first; none where the library
	 * has no model of the stage */
	const char *const *analog_variants;
	int analog_variant_count;
	/* what kind of machine it is, for a list of models to group by beside its series: NULL for an instrument, the
	 * default, and "Samplers" for a sampler */
	const char *category;
	/* whose name the unit carries: NULL for Roland's, the default, "Korg" for the M1R and the 01R/W */
	const char *maker;
	/* the mends of its firmware the library knows (SCEMU_FIX_*), which a host may offer; zero for none */
	uint32_t fixes;
	/* a computer on its USB connector, as its computer switch is set by default (SCEMU_COMPUTER_MAC), and how many of
	 * its MIDI inputs, the last in port order, it has only over USB (the SC-8850's C and D) */
	bool usb;
	int usb_midi_inputs;
	/* the host's CD player may play into its inputs: a sampler's, or a machine whose programs hear them */
	bool cd_input;
} scemu_model_info_t;

/* every model, in series order, and how many in *count */
const scemu_model_info_t *scemu_models(size_t *count);
/* a model by its name, or NULL */
const scemu_model_info_t *scemu_model_info(const char *name);

/* Output pairs, the first the MIX which the phones follow; the SD-90 and the S-7xx samplers have input pairs.  scemu_outputs and
 * scemu_inputs name each model's. */
enum
{
	SCEMU_OUTPUT_MIX = 0, SCEMU_OUTPUT_DIRECT1 = 1, SCEMU_OUTPUT_DIRECT2 = 2,
	SCEMU_OUTPUT_B = 1, SCEMU_OUTPUT_C = 2, SCEMU_OUTPUT_D = 3
};
#define SCEMU_MAX_OUTPUTS 5
#define SCEMU_MAX_INPUTS 5

/* Front panel switches of the XV machines; a machine ignores the ones it does not have.  The XV-5080 has the one
 * SYSTEM/UTILITY key, and VALUE is the encoder's push.  The JV-1080 maps the keys of the same names and adds the ones
 * after VALUE.  The XV-3080's function keys are TVA to COMMON, also reached as F1 (COMMON) to F8 (TVA).  The JV-880
 * maps PERFORM to its PERFORM/PATCH key, PART_1 to PART_4 to TONE 1 to TONE 4, ENTER to TONE 4 as well, VALUE (the DATA
 * dial's push) and PREVIEW (the VOLUME knob's push). */
typedef enum scemu_button
{
	SCEMU_BUTTON_EXP,
	SCEMU_BUTTON_PRESET,
	SCEMU_BUTTON_CARD,
	SCEMU_BUTTON_USER,
	SCEMU_BUTTON_GM,
	SCEMU_BUTTON_RHYTHM,
	SCEMU_BUTTON_PATCH,
	SCEMU_BUTTON_PERFORM,
	SCEMU_BUTTON_PART_1,          /* the eight part keys, 1/9 to 8/16; the tone switches and selects in the tone editor; the
	                               * JD-990's TONE SWITCH 1 to 4 and, PART_5 on, its TONE SELECT 1 to 4 */
	SCEMU_BUTTON_PART_2,
	SCEMU_BUTTON_PART_3,
	SCEMU_BUTTON_PART_4,
	SCEMU_BUTTON_PART_5,
	SCEMU_BUTTON_PART_6,
	SCEMU_BUTTON_PART_7,
	SCEMU_BUTTON_PART_8,
	SCEMU_BUTTON_EXIT,
	SCEMU_BUTTON_PALETTE,
	SCEMU_BUTTON_SYSTEM,
	SCEMU_BUTTON_UTILITY,
	SCEMU_BUTTON_PART_SELECT,
	SCEMU_BUTTON_MIDI_MESSAGE,
	SCEMU_BUTTON_DEC,
	SCEMU_BUTTON_CURSOR_UP,
	SCEMU_BUTTON_CURSOR_RIGHT,
	SCEMU_BUTTON_INC,
	SCEMU_BUTTON_PATCH_FINDER,
	SCEMU_BUTTON_CURSOR_LEFT,
	SCEMU_BUTTON_CURSOR_DOWN,
	SCEMU_BUTTON_EFFECTS_ON_OFF,
	SCEMU_BUTTON_UNDO,
	SCEMU_BUTTON_ENTER,
	SCEMU_BUTTON_SHIFT,
	SCEMU_BUTTON_TVA,             /* the tone editor's row: TVA (INFO in the performance), TVF, PITCH, LFO, WAVE, CONTROL, EFFECTS, COMMON */
	SCEMU_BUTTON_TVF,
	SCEMU_BUTTON_PITCH,
	SCEMU_BUTTON_LFO,
	SCEMU_BUTTON_WAVE,
	SCEMU_BUTTON_CONTROL,
	SCEMU_BUTTON_EFFECTS,
	SCEMU_BUTTON_COMMON,
	SCEMU_BUTTON_PREVIEW,         /* the volume knob's push switch: PHRASE PREVIEW */
	SCEMU_BUTTON_VALUE,           /* the value dial's push switch: SOUND LIST */
	SCEMU_BUTTON_F1,              /* the JV-1080's function keys F1 to F8 */
	SCEMU_BUTTON_F2,
	SCEMU_BUTTON_F3,
	SCEMU_BUTTON_F4,
	SCEMU_BUTTON_F5,
	SCEMU_BUTTON_F6,
	SCEMU_BUTTON_F7,
	SCEMU_BUTTON_F8,
	SCEMU_BUTTON_PARAMETER,
	SCEMU_BUTTON_SOUND_A,         /* the JD-990's PRESET A and, SOUND_B, PRESET B; its USER INT is USER */
	SCEMU_BUTTON_SOUND_B,
	SCEMU_BUTTON_SOUND_C,
	SCEMU_BUTTON_SOUND_D,
	SCEMU_BUTTON_PAGE,            /* 1-8 / 9-16 */
	SCEMU_BUTTON_USER_CARD,
	SCEMU_BUTTON_PART_9,          /* the XV-5080's second row of pads, 9/25 to 16/32; its first row is PART_1 to PART_8, 1/17 to 8/24 */
	SCEMU_BUTTON_PART_10,
	SCEMU_BUTTON_PART_11,
	SCEMU_BUTTON_PART_12,
	SCEMU_BUTTON_PART_13,
	SCEMU_BUTTON_PART_14,
	SCEMU_BUTTON_PART_15,
	SCEMU_BUTTON_PART_16,
	SCEMU_BUTTON_DISK,
	SCEMU_BUTTON_TONE_SELECT,     /* the JV-880's TONE SELECT and EDIT; EDIT the SC-8850's Edit / Util too */
	SCEMU_BUTTON_EDIT,
	/* The Sound Canvases' from here, with the keys above they share.  The names follow the SC-88Pro's panel, the
	 * SC-88's reading of a shared position in the comment. */
	SCEMU_BUTTON_ALL,
	SCEMU_BUTTON_MUTE,
	SCEMU_BUTTON_SC55_MAP,
	SCEMU_BUTTON_SC88_MAP,        /* EQ on the SC-88 */
	SCEMU_BUTTON_PART_LEFT,
	SCEMU_BUTTON_PART_RIGHT,
	SCEMU_BUTTON_INSTRUMENT_LEFT,
	SCEMU_BUTTON_INSTRUMENT_RIGHT,
	SCEMU_BUTTON_LEVEL_LEFT,
	SCEMU_BUTTON_LEVEL_RIGHT,
	SCEMU_BUTTON_PAN_LEFT,
	SCEMU_BUTTON_PAN_RIGHT,
	SCEMU_BUTTON_REVERB_LEFT,
	SCEMU_BUTTON_REVERB_RIGHT,
	SCEMU_BUTTON_CHORUS_LEFT,
	SCEMU_BUTTON_CHORUS_RIGHT,
	SCEMU_BUTTON_KEY_SHIFT_LEFT,  /* Key Shift / Delay */
	SCEMU_BUTTON_KEY_SHIFT_RIGHT,
	SCEMU_BUTTON_MIDI_CH_LEFT,
	SCEMU_BUTTON_MIDI_CH_RIGHT,
	SCEMU_BUTTON_USER_INST,       /* User Inst / EFX */
	SCEMU_BUTTON_SELECT,          /* Select / EFX On/Off */
	SCEMU_BUTTON_EDIT1_LEFT,      /* Vib Rate / Attack / EFX Type */
	SCEMU_BUTTON_EDIT1_RIGHT,
	SCEMU_BUTTON_EDIT2_LEFT,      /* Vib Depth / Cutoff / Decay / EFX Param */
	SCEMU_BUTTON_EDIT2_RIGHT,
	SCEMU_BUTTON_EDIT3_LEFT,      /* Vib Delay / Resonance / Release / EFX Value */
	SCEMU_BUTTON_EDIT3_RIGHT,
	SCEMU_BUTTON_MAP,             /* SC-8850: Inst Map, the fifth key under the display; the SC-8820's one key */
	SCEMU_BUTTON_DRUM,
	SCEMU_BUTTON_SOLO,
	SCEMU_BUTTON_POWER,           /* SC-55, SC-55mkII and SC-88VL: the standby key, a position in the matrix */
	/* The SC-880's own, beside the keys above it shares: EFFECTS is M-FX, INC and DEC the VALUE dial's two directions,
	 * VALUE its push and PREVIEW the VOLUME knob's push */
	SCEMU_BUTTON_WRITE,
	SCEMU_BUTTON_INFO,
	SCEMU_BUTTON_TONE,
	/* The SD-80's and SD-90's own, beside the keys above they share: DRUM is INST/DRUM SET, PART_LEFT and PART_RIGHT
	 * are PART < and >, CURSOR_LEFT and CURSOR_RIGHT are the SD-80's, and the SD-90's are EXIT, EDIT, SELECT (the audio
	 * effect's) and ALL (both PART keys at once) */
	SCEMU_BUTTON_PAGE_UP,
	SCEMU_BUTTON_PAGE_DOWN,
	SCEMU_BUTTON_BYPASS,
	SCEMU_BUTTON_TRACK_DOWN,
	SCEMU_BUTTON_DIGITAL_IN,
	SCEMU_BUTTON_LINE_IN,
	SCEMU_BUTTON_MIC_GUITAR,
	/* The Fantom's own, beside the keys above it shares: RHYTHM, DEC, INC, the cursor keys, SHIFT and EXIT */
	SCEMU_BUTTON_MODE,
	SCEMU_BUTTON_MENU,
	SCEMU_BUTTON_LIST,
	SCEMU_BUTTON_JUMP,
	SCEMU_BUTTON_STOP_PLAY,
	SCEMU_BUTTON_REC,
	SCEMU_BUTTON_FWD,
	SCEMU_BUTTON_BWD,
	SCEMU_BUTTON_RESET,           /* the sequencer's: back to the song's top */
	SCEMU_BUTTON_ARPEGGIO,
	SCEMU_BUTTON_D_BEAM,
	SCEMU_BUTTON_REALTIME_1,      /* the four REALTIME CONTROL keys */
	SCEMU_BUTTON_REALTIME_2,
	SCEMU_BUTTON_REALTIME_3,
	SCEMU_BUTTON_REALTIME_4,
	SCEMU_BUTTON_FAVORITE_1,
	SCEMU_BUTTON_FAVORITE_2,
	SCEMU_BUTTON_FAVORITE_3,
	SCEMU_BUTTON_FAVORITE_4,
	SCEMU_BUTTON_FAVORITE_5,
	SCEMU_BUTTON_FAVORITE_6,
	SCEMU_BUTTON_FAVORITE_7,
	SCEMU_BUTTON_FAVORITE_8,
	/* The SP-700's own, beside the keys above it shares: PERFORM, PATCH, DISK, SYSTEM, JUMP, F1 to F5, LIST, INC (S2),
	 * DEC (S1), the cursor keys, SHIFT and EXIT; scemu_dial turns its VALUE encoder */
	SCEMU_BUTTON_PARTIAL,
	SCEMU_BUTTON_NAME,
	SCEMU_BUTTON_COMMAND,
	SCEMU_BUTTON_NEXT,
	SCEMU_BUTTON_PREVIOUS,
	SCEMU_BUTTON_HOME,
	SCEMU_BUTTON_MARK,
	/* The S-770's and S-750's own, beside PERFORM, SYSTEM, JUMP, COMMAND, MARK, F1 to F5, INC (S2), DEC (S1), the cursor
	 * keys and EXIT; scemu_dial turns the value dial */
	SCEMU_BUTTON_INDEX,
	SCEMU_BUTTON_GRAPHIC,
	SCEMU_BUTTON_SOUND,
	SCEMU_BUTTON_SOUND_PLAY,
	/* the JV-2080's own; the numbers between them are free */
	SCEMU_BUTTON_REVERB = 148,
	SCEMU_BUTTON_CHORUS = 200,
	SCEMU_BUTTON_RX,              /* the JV-2080's RX; its A to H are PART_1 to PART_8, CATEGORY is PATCH_FINDER, EFX is EFFECTS */
	/* a ten-key's digits */
	SCEMU_BUTTON_0,
	SCEMU_BUTTON_1,
	SCEMU_BUTTON_2,
	SCEMU_BUTTON_3,
	SCEMU_BUTTON_4,
	SCEMU_BUTTON_5,
	SCEMU_BUTTON_6,
	SCEMU_BUTTON_7,
	SCEMU_BUTTON_8,
	SCEMU_BUTTON_9,
	/* the M1R's, beside CARD, REC, 0 to 9, UP (INC), DOWN (DEC), PAGE + (PAGE_UP), PAGE - (PAGE_DOWN) and A to H (PART_1 to
	 * PART_8) */
	SCEMU_BUTTON_INT,
	SCEMU_BUTTON_COMBI,
	SCEMU_BUTTON_PROG,
	SCEMU_BUTTON_SEQ,
	SCEMU_BUTTON_EDIT_COMBI,
	SCEMU_BUTTON_EDIT_PROG,
	SCEMU_BUTTON_GLOBAL,
	SCEMU_BUTTON_BANK_HOLD,
	SCEMU_BUTTON_COMPARE,
	SCEMU_BUTTON_START_STOP,
	SCEMU_BUTTON_BANK,            /* the 01R/W's, beside these: its INT/CARD is CARD, 10's HOLD BANK_HOLD, + and - INC and DEC */
	/* the Wavestation A/D's, beside the number keys, ENTER, EXIT, COMPARE, INC, DEC and the cursor keys: its soft keys
	 * are F1 to F6, JUMP/MARK JUMP */
	SCEMU_BUTTON_MINUS,           /* the number keys' - */
	SCEMU_BUTTON_MIDI,            /* the Wavestation SR's MIDI */
	/* the Wavestation SR's, beside PERF (PERFORM), EDIT, PAGE+ (PAGE_UP), PAGE- (PAGE_DOWN), +1/YES (INC), -1/NO (DEC),
	 * BANK, WRITE/COMPARE (WRITE), MIDI/GLOBAL (MIDI) and the cursor keys */
	SCEMU_BUTTON_MULTI,
	/* the 03R/W's, beside COMBI, EDIT, PROG, GLOBAL, PAGE+ (PAGE_UP), PAGE- (PAGE_DOWN), +1 (INC) and -1 (DEC) */
	SCEMU_BUTTON_INC_10,
	SCEMU_BUTTON_DEC_10,
	SCEMU_BUTTON_COUNT
} scemu_button_t;

/* The character LCD's memory: 40 columns by 2 lines, the first line at ddram[0], the second at ddram[40] (80 to a
 * line in one-line mode).  The glass column c of a line shows the cell (c + display_shift) modulo the line; cursor is
 * the cell the cursor stands on, 0xff where it is not on one; cursor_on is the underline and blink_on the alternation
 * of the cell with a full block, a cycle of 409.6 ms at the controller's 250 kHz. */
typedef struct scemu_lcd
{
	uint8_t ddram[80];
	uint8_t cgram[64];
	bool display_on;
	bool changed;
	bool cursor_on;
	bool blink_on;
	bool two_line;
	bool font10;
	uint8_t cursor;
	uint8_t display_shift;
} scemu_lcd_t;

/* A message the machine sends, on port 0: the MIDI OUT jack's, and on the SD-80 and SD-90 the sound generator's own,
 * MIDI OUT 1 in MIDI mode and the USB's cable 0 in USB mode. */
typedef void (*scemu_midi_out_fn)(int port, const uint8_t *bytes, size_t count, void *user);

/* Lifetime.  scemu_create validates the ROM set and returns NULL if it does not
 * fit; scemu_error(NULL) then says why.  The machine starts with empty sockets,
 * reset and not run. */
scemu_t *scemu_create(const char *model, const scemu_roms_t *roms, const scemu_config_t *config);
/* the fixes a model's program image can take (SCEMU_FIX_*), and those a machine was made with */
uint32_t scemu_fixes_known(const char *model, const void *program_rom, size_t size);
uint32_t scemu_fixes(const scemu_t *m);
void scemu_destroy(scemu_t *m);
const char *scemu_error(const scemu_t *m);
const char *scemu_model(const scemu_t *m);

/* The machine's sample rate in Hz: 32000 (24.576 MHz / 768) until the firmware changes the
 * XP's voice count; the XV-5080's is 44100, or 48000 when the firmware selects the other clock (the SP-700 likewise,
 * which plays at 48000 once its system has started and at 44100 in its test mode); the JV-880's 64000,
 * the GP-4's two output pairs a frame of its 28 voices at 23.2 MHz; a Korg's 31250, or 62500 with its analog
 * output stage on (scemu_set_analog), and the SC-88's, SC-88VL's, SC-88Pro's, JV-1080's and JV-2080's 64000 with
 * theirs.  One frame is one sample of it. */
uint32_t scemu_sample_rate(const scemu_t *m);
int scemu_output_count(const scemu_t *m);
int scemu_input_count(const scemu_t *m);
/* the machine's output and input pairs by name, as its model's scemu_model_info has them; the count in *count */
const scemu_pair_t *scemu_outputs(const scemu_t *m, int *count);
const scemu_pair_t *scemu_inputs(const scemu_t *m, int *count);

/* Put a board in a socket, or take it out with a NULL image.  The firmware looks for expansion boards at
 * power-on only, so those belong before the first run or before scemu_reset.  The JVs' firmware watches the PCM
 * card's sense line, so a PCM card may change while the machine runs; one put in where another is has the slot
 * read empty for half a second first, for the firmware to see the change.  The JD-990 looks for both at power-on
 * alone: a change of its board or its PCM card resets the machine, if it has run.  A board that
 * is not valid for its socket is refused and scemu_error says why.  The boards are part of
 * the ROM set as far as a state is concerned: scemu_rom_id changes with them.  The library keeps the board as its own
 * copy: the caller's image is not needed once this returns. */
bool scemu_set_board(scemu_t *m, scemu_slot_kind_t kind, int slot, const void *image, size_t size);
bool scemu_has_board(const scemu_t *m, scemu_slot_kind_t kind, int slot);

/* The card slot: the JV-1080's DATA card, an M-256E (32 KB) or M-512E (64 KB) RAM card, and the JV-880's,
 * an M-256E, as the JD-990's is, given as its memory; the XVs' MEMORY CARD, a SmartMedia of 2 to 128 MB, given as MAME's card
 * image (a 1024-byte header with the maker and device codes, then every page with its spare area).  In or out
 * (a NULL image); write_protected is the card's switch or sticker.  The firmware watches the card's sense
 * lines, so a card may be changed while the machine runs.  A state holds a JV's RAM card as it is then, and loading
 * one replaces the card in the slot.  It holds no SmartMedia: the card in the slot stays, and the slot reads empty
 * for a second after the load, as after a swap, so the firmware mounts it afresh.  The library keeps a copy of
 * the card given here; scemu_set_medium's card slot takes one the caller keeps.  False, with scemu_error, where the
 * machine has no such slot or the image is not a card it takes. */
bool scemu_set_data_card(scemu_t *m, const void *image, size_t size, bool write_protected);
void scemu_set_data_card_protect(scemu_t *m, bool write_protected);
bool scemu_has_data_card(const scemu_t *m);
bool scemu_data_card_protected(const scemu_t *m);
/* The card's memory as the machine has left it; its size, or 0 with no card or too small a buffer. */
size_t scemu_data_card_get(const scemu_t *m, void *buffer, size_t size);
/* `count` bytes of the card's memory from `offset` on, where the library keeps the card as its memory (a DATA card, a
 * RAM card): how many were read, fewer where the card ends first.  Nothing is allocated.  0 with no card, past its end,
 * and for a card that is a drive (a SmartMedia, a PC card), which scemu_data_card_get reads whole. */
size_t scemu_data_card_read(const scemu_t *m, size_t offset, void *buffer, size_t count);
/* a count that moves on whenever the machine writes to its card: a host keeping the card in a file saves it when the
 * count has moved.  0 on a machine without a slot */
uint32_t scemu_data_card_writes(const scemu_t *m);
/* The size of the card in the slot, 0 with none. */
size_t scemu_data_card_size(const scemu_t *m);
/* A blank card of the model's kind, made with malloc (a SmartMedia of 32 MB on the XVs), for the machine to format;
 * NULL where the model has no card slot. */
void *scemu_data_card_blank(const char *model, size_t *size);

/* The XV-5080's sample memory: two 72-pin SIMM slots (A is 0, B is 1), each 16, 32 or 64 MB, or 0 for none.  The
 * SP-700's wave memory: 8 MB on the board and three SIM-8 sockets (0 to 2) of 8 MB each, which follow it in that order,
 * so a socket left empty ends the memory there.  The S-760's: 2 MB on the board and two SIMM sockets (0 and 1) of 8 or
 * 16 MB, which the firmware's memory test puts in order (with both fitted, the board's 2 MB goes unused).  The S-770's
 * and the S-750's: 2 MB on the board and the expansion above it as one socket (0), 0 to 14 MB (16 on the S-750) in
 * steps of 2.  The
 * firmware sizes them at power-on, so a change belongs before the first run or before scemu_reset; a slot whose size
 * changes starts cleared.  A state holds the modules and what they hold, and loading one fits them. */
bool scemu_set_simm(scemu_t *m, int slot, unsigned mb);
unsigned scemu_simm(const scemu_t *m, int slot);

/* The signal at one of a machine's digital inputs, `pair` an input pair of scemu_process whose scemu_pair_t has
 * `digital` set (the S-770's DIGITAL IN, the S-760's with its OP-760-1): its
 * sampling rate and whether it is marked as recorded with pre-emphasis; rate 0 is nothing plugged in, as at first.
 * The receiver reports a signal as locked, with its rate and emphasis.  The host gives the pair's frames at the
 * machine's own rate (scemu_sample_rate), converted from the signal's where they differ; on a machine that takes its
 * clock from the input while it samples (the S-7xx), that rate is the signal's, and the host follows it.  A host either
 * declares the signal here and converts its frames itself, or leaves both to the receiver in the host library's
 * host/digital.h, which takes the signal at its own rate.  A signal declared and a NULL pair is digital silence.  No
 * state holds it; it stays as it was set through a load.  False with scemu_error for a pair that is not a digital
 * input or a rate its receiver does not take (the S-7xx take 32000, 44100 and 48000). */
bool scemu_set_digital_input(scemu_t *m, int pair, uint32_t rate, bool emphasis);

/* Which jacks of the analog input pairs have a plug in: bit n for the model's jack n (scemu_input_jacks, the model
 * info's input_jacks).  Every jack has one as a machine starts, and the pairs are heard as scemu_process gives them.
 * The host gives each plugged jack's signal on its channel of the pair as before; an empty jack's channel of the
 * frames is not heard, and the pair carries what the jacks' contacts make of it: an empty jack's channel silent, or,
 * where the jack is normalled, the signal of the jack it is normalled to while that one has a plug.  A plug in INPUT
 * L (MONO) alone thus feeds both channels at its own level.  The contacts sit at the jacks, ahead of every stage of
 * the circuit, the analog input stage's model included.  Bits past the model's jacks are ignored.  From the next
 * frame on; no allocation and no lock, for the thread that runs scemu_process.  It is the host's fact, like the
 * levels: no state holds it, and it stays as it was set through a reset and a load.  False with scemu_error on a
 * machine without analog input jacks. */
const scemu_jack_t *scemu_input_jacks(const scemu_t *m, int *count);
/* a jack's index by its key, or -1 */
int scemu_input_jack(const scemu_t *m, const char *key);
bool scemu_set_input_plugs(scemu_t *m, uint32_t plugged);
uint32_t scemu_input_plugs(const scemu_t *m);

/* Which jacks of the analog output pairs have a plug in: bit n for the model's jack n (scemu_output_jacks, the model
 * info's output_jacks).  Every jack has one as a machine starts, and the pairs are as the machine gives them.  With
 * some empty, each pair's channels are what its jacks carry: an empty jack's channel silent, both channels with both
 * of a pair's jacks empty; a plugged jack its own channel, or, where it is normalled and the jack it names is empty,
 * the sum of the two channels at the jack's level (a lone plug in OUTPUT L (MONO): the mono sum on the left, silence
 * on the right).  The sum is at the jacks, after every stage of the circuit: with the analog output stage on, of
 * its outputs; off, of the D/A's words, at the same factor.  A pair without jacks (a digital output) is not touched.
 * Bits past the model's jacks are ignored.  From the next frame on; no allocation and no lock, for the thread that
 * runs scemu_process.  It is the host's fact, like the input plugs: no state holds it, and it stays as it was set
 * through a reset and a load.  False with scemu_error on a machine without analog output jacks. */
const scemu_jack_t *scemu_output_jacks(const scemu_t *m, int *count);
/* a jack's index by its key, or -1 */
int scemu_output_jack(const scemu_t *m, const char *key);
bool scemu_set_output_plugs(scemu_t *m, uint32_t plugged);
uint32_t scemu_output_plugs(const scemu_t *m);

/* The option board of a model's sockets (option_board): the S-760's OP-760-1, its CRT (a video output), its mouse and
 * remote port (scemu_set_ext_port) and its digital input (scemu_set_digital_input), all emulated.  None is fitted at first.  The firmware looks for
 * it at power-on, so a change belongs before the first run or before scemu_reset.  On the S-760 the EEPROM's
 * Controller follows the board as a fresh unit's would: fitting it sets Mouse+CRT, taking it out Panel+LCD (fitting
 * it again changes nothing), and scemu_clear_memory and scemu_factory_reset give that default; a saved EEPROM given
 * after the fit keeps its own.  Without the board the system uses the LCD whatever the Controller; with it, Mouse+CRT
 * and RC100+CRT put its pages on the CRT alone, Panel+LCD on the LCD.  A state holds whether it is fitted, and loading
 * one fits it.  False with scemu_error on a machine without one. */
bool scemu_set_option_board(scemu_t *m, bool fitted);
bool scemu_option_board(const scemu_t *m);

/* A sampler's Controller, as its battery memory keeps it (the S-760's setup menu, the S-770's and S-750's F1-F3 at
 * power-on): 0 the panel (Panel+LCD), 1 the mouse (Mouse+CRT), 2 the RC-100 (the S-760's RC100+CRT, the S-770's and
 * S-750's mouse and RC-100).  The system reads it as it starts, so a change takes effect at scemu_reset.  -1 from
 * scemu_controller, and false with scemu_error from scemu_set_controller, on a model that keeps none. */
int scemu_controller(const scemu_t *m);
bool scemu_set_controller(scemu_t *m, int controller);

/* A setting the unit's battery memory keeps that no message reaches, by key: "tx_edit" (0 or 1), the switch that has the
 * unit send its panel's edits as data sets: the XV-5080's and XV-3080's in their battery SRAM, the JV-1080's and
 * JV-2080's likewise, the SD-80's and SD-90's Control Output in their flash's newest settings record (the SD-90's factory
 * record written where it has none yet, the SD-80's refused), the Fantom's in its system record (the factory record
 * written where it has none yet; read as the factory's until then); the SD-80's and SD-90's "inst_startup" (0 GM2,
 * 1 native, 2 GS), the sound mode they start in, in the same record; the SD-90's "sample_rate" (0 44.1 kHz, 1 48 kHz),
 * the rate its audio clock runs at and scemu_sample_rate gives once the machine has started, in the same record.
 * The firmware reads them as it starts, so a change takes effect at scemu_reset.  -1 from scemu_unit_setting, and
 * false with scemu_error from scemu_set_unit_setting, where the model keeps no such setting or the value is out of its
 * range. */
int scemu_unit_setting(const scemu_t *m, const char *key);
bool scemu_set_unit_setting(scemu_t *m, const char *key, int value);

/* What is plugged into the model's port for a mouse or a remote (its sockets' ext_port: the S-770's and S-750's EXT
 * CTRL, the S-760's on its OP-760-1, which reads as nothing without the board): nothing, a mouse (the MU-1), the
 * RC-100 remote, or the RC-100 with the mouse in its own jack.  The machine starts with the mouse, as MAME's do.  The
 * firmware polls the port as its controller setting says (the S-760's EEPROM Controller, the S-770's F1, F2 or F3 at
 * power-on), and either takes a device plugged in while it runs: the RC-100 identifies itself after its power-on, as
 * when it is plugged into a unit that is on.  A state holds it, and loading one plugs it.  False with scemu_error on a
 * machine without the port. */
typedef enum scemu_ext_port
{
	SCEMU_EXT_PORT_EMPTY,
	SCEMU_EXT_PORT_MOUSE,
	SCEMU_EXT_PORT_REMOTE,
	SCEMU_EXT_PORT_REMOTE_MOUSE
} scemu_ext_port_t;
bool scemu_set_ext_port(scemu_t *m, scemu_ext_port_t device);
scemu_ext_port_t scemu_ext_port(const scemu_t *m);

/* The mouse, wherever it is plugged: motion in its counts (right and down positive) added to what it has not sent yet,
 * which it sends as the firmware polls it, at most 127 counts each way a poll, and its buttons as now held.  The
 * firmware moves its pointer by the counts with its own acceleration.  Ignored while no mouse is plugged in. */
#define SCEMU_MOUSE_LEFT 1u
#define SCEMU_MOUSE_RIGHT 2u
void scemu_mouse(scemu_t *m, int dx, int dy, unsigned buttons);

/* The firmware's pointer, placed rather than moved: a dot of a video output's frame (scemu_video_size's coordinates)
 * written into the firmware's own pointer variables, clamped to the limits it keeps for them, so the pointer lands
 * there with no acceleration; the firmware draws it, or parks it and highlights an item, as it does for a mouse.  The
 * buttons stay scemu_mouse's (or the remote's).  The variables are found in the system the machine has loaded, after
 * each load: false, with nothing written, until they are (before the system runs, or a system whose pointer routine is
 * not known), when a host may capture its own mouse and send scemu_mouse's motion instead.  scemu_pointer_position
 * gives where the pointer is, in the same coordinates, and is false likewise. */
bool scemu_pointer(scemu_t *m, int output, int x, int y);
bool scemu_pointer_position(scemu_t *m, int *output, int *x, int *y);

/* The remote's keys (the RC-100's, as its own codes number them: the S-760's key-entry SysEx takes other codes), held
 * or let go, its alpha dial (detents, positive an increment) and its LEDs, while it is plugged in.  It sends one key
 * change a frame of 20 ms, so a press and its release reach the host in two; the mouse's buttons are the mouse's. */
typedef enum scemu_remote_key
{
	SCEMU_REMOTE_0, SCEMU_REMOTE_1, SCEMU_REMOTE_2, SCEMU_REMOTE_3, SCEMU_REMOTE_4,
	SCEMU_REMOTE_5, SCEMU_REMOTE_6, SCEMU_REMOTE_7, SCEMU_REMOTE_8, SCEMU_REMOTE_9,
	SCEMU_REMOTE_ENTER,
	SCEMU_REMOTE_INC,             /* INC/YES */
	SCEMU_REMOTE_DEC,             /* DEC/NO */
	SCEMU_REMOTE_RIGHT,
	SCEMU_REMOTE_LEFT,
	SCEMU_REMOTE_UP,
	SCEMU_REMOTE_DOWN,
	SCEMU_REMOTE_DEL,
	SCEMU_REMOTE_INS,
	SCEMU_REMOTE_PLAY,
	SCEMU_REMOTE_EDIT,
	SCEMU_REMOTE_DISK,
	SCEMU_REMOTE_MIDI,
	SCEMU_REMOTE_FUNC,
	SCEMU_REMOTE_UTILITY,
	SCEMU_REMOTE_MENU,
	SCEMU_REMOTE_SUB_MENU,
	SCEMU_REMOTE_COMMAND,
	SCEMU_REMOTE_EXECUTE,
	SCEMU_REMOTE_F1,
	SCEMU_REMOTE_F2,
	SCEMU_REMOTE_F3,
	SCEMU_REMOTE_START_STOP,      /* the panel switch or its foot switch */
	SCEMU_REMOTE_REC,
	SCEMU_REMOTE_KEY_COUNT
} scemu_remote_key_t;
void scemu_remote_key(scemu_t *m, scemu_remote_key_t key, bool down);
void scemu_remote_dial(scemu_t *m, int steps);

/* The remote's LEDs as the host last set them: the lamps in bits 0-13 (scemu_remote_led_t), and in bits 16-29 the
 * second word the hosts send over the same bits, kept as it is: what it does on the remote is not known. */
typedef enum scemu_remote_led
{
	SCEMU_REMOTE_LED_PLAY,
	SCEMU_REMOTE_LED_EDIT,
	SCEMU_REMOTE_LED_DISK,
	SCEMU_REMOTE_LED_MIDI,
	SCEMU_REMOTE_LED_FUNC,
	SCEMU_REMOTE_LED_UTILITY,
	SCEMU_REMOTE_LED_MENU,
	SCEMU_REMOTE_LED_SUB_MENU,
	SCEMU_REMOTE_LED_COMMAND,
	SCEMU_REMOTE_LED_EXECUTE,
	SCEMU_REMOTE_LED_F1,
	SCEMU_REMOTE_LED_F2,
	SCEMU_REMOTE_LED_F3,
	SCEMU_REMOTE_LED_REC,
	SCEMU_REMOTE_LED_COUNT
} scemu_remote_led_t;
#define SCEMU_REMOTE_LED_SECOND 16
uint32_t scemu_remote_leds(const scemu_t *m);

/* A floppy drive's motor turning on or off and its head's steps, as they happen, for a host that plays the drive's
 * sounds: `frame` the frames into the scemu_process call under way (0 outside one), `disk` whether a disk is in the
 * drive.  NULL takes the function off. */
typedef enum scemu_drive_event
{
	SCEMU_DRIVE_MOTOR_ON,
	SCEMU_DRIVE_MOTOR_OFF,
	SCEMU_DRIVE_STEP
} scemu_drive_event_t;
typedef void (*scemu_drive_event_fn)(void *user, int drive, scemu_drive_event_t event, bool disk, uint32_t frame);
void scemu_set_drive_events(scemu_t *m, scemu_drive_event_fn fn, void *user);

/* A machine's drives and the media in them.  The drives are numbered across the machine: a unit at SCSI ID n is drive
 * n (0 to scsi_ids - 1 of the model's sockets), its floppy drives drives SCEMU_DRIVE_FLOPPY(0) on, and the XVs'
 * MEMORY CARD slot SCEMU_DRIVE_CARD.  A medium is a store of whole blocks the caller
 * keeps, reads and (where it is not read-only) writes a number of blocks at a time, and it must outlive the machine or
 * its replacement: a SCSI fixed disk of 512-byte blocks, a CD-ROM of 2048-byte ones, a floppy of 512-byte sectors,
 * 720 KB (1440 blocks) or 1.44 MB (2880), 80 cylinders or 81; a SmartMedia as MAME's card image (scemu_set_data_card's),
 * a block a byte.  The card slot's medium is the other way to give it a card, kept by the
 * caller where scemu_set_data_card's is the library's.
 *
 * scemu_set_medium puts a medium in a drive, swaps it or takes it out: on a SCSI ID the kind attaches a unit of that
 * kind (a CD-ROM drive with a NULL disk is an empty one) and SCEMU_MEDIUM_NONE takes the unit away.  A removable disk
 * drive takes 512-byte blocks, a NULL disk leaving it empty: SCEMU_MEDIUM_MO a magneto-optical drive and
 * SCEMU_MEDIUM_SYQUEST a SyQuest cartridge drive, each answering as a drive of its kind (on the samplers the MO is the
 * Sony SMO-C501 of Roland's MO-7), and as a fixed disk on a machine whose board knows no such drive; a floppy drive
 * takes SCEMU_MEDIUM_FLOPPY and the XVs' card slot SCEMU_MEDIUM_SMARTMEDIA, NULL taking the disk or card out.  The firmware looks for SCSI units at power-on and polls the ones it found, and watches a floppy drive's change line and
 * the card's sense line, so a disc, a disk or a card may change while the machine runs.  A disc changed in a CD-ROM
 * drive that was there before, or a cartridge in a removable disk drive, is reported as one changed by hand: the next
 * command finds the drive open (not ready), the one after it a unit attention; a firmware may still keep the old disc's directory where it does not poll.  A state
 * holds the controllers and the units' commands, never their media, and its load reports each CD-ROM drive's disc, and
 * each removable disk drive's cartridge, as changed.  False with scemu_error where the
 * machine has no such drive or the medium is not one the drive takes. */
#define SCEMU_SCSI_IDS 8
#define SCEMU_FLOPPY_DRIVES 2
#define SCEMU_DRIVE_FLOPPY(n) (SCEMU_SCSI_IDS + (n))
#define SCEMU_DRIVE_CARD (SCEMU_SCSI_IDS + SCEMU_FLOPPY_DRIVES)
#define SCEMU_DRIVES (SCEMU_DRIVE_CARD + 1)

typedef enum scemu_medium_kind
{
	SCEMU_MEDIUM_NONE,
	SCEMU_MEDIUM_DISK,
	SCEMU_MEDIUM_CDROM,
	SCEMU_MEDIUM_FLOPPY,
	SCEMU_MEDIUM_SMARTMEDIA,
	SCEMU_MEDIUM_MO,
	SCEMU_MEDIUM_SYQUEST
} scemu_medium_kind_t;

/* A compact disc's track: its number, its control bits (SCEMU_TRACK_DATA a data track, SCEMU_TRACK_EMPHASIS audio
 * recorded with pre-emphasis) and the sector it starts at, sector 0 two seconds into the disc's time. */
#define SCEMU_TRACK_DATA 0x04
#define SCEMU_TRACK_EMPHASIS 0x01
typedef struct scemu_track
{
	uint8_t number;
	uint8_t control;
	uint32_t start;
} scemu_track_t;

/* A medium's blocks.  A CD-ROM with audio also names its tracks in order (the array stays the host's, valid while
 * the disc is in the drive), the sector its lead-out starts at, and read_audio, which gives whole sectors of
 * 2352 bytes, 588 frames of 16-bit little-endian stereo; its blocks are then the data track's from sector 0, and a
 * disc of audio alone has `blocks` its lead-out and a `read` that fails.  Left zero, a CD-ROM is one data track. */
typedef struct scemu_disk
{
	uint32_t block_size;
	uint64_t blocks;
	bool read_only;
	bool (*read)(void *user, uint64_t block, uint32_t count, void *data);
	bool (*write)(void *user, uint64_t block, uint32_t count, const void *data);
	void *user;
	const scemu_track_t *tracks;
	unsigned track_count;
	uint32_t lead_out;
	bool (*read_audio)(void *user, uint32_t sector, uint32_t count, void *data);
} scemu_disk_t;

bool scemu_set_medium(scemu_t *m, int drive, scemu_medium_kind_t kind, const scemu_disk_t *disk);
/* what a drive is: on a SCSI ID the unit's kind (NONE with none); a floppy drive FLOPPY with a disk in it, the card
 * slot SMARTMEDIA with a card, else NONE */
scemu_medium_kind_t scemu_medium(const scemu_t *m, int drive);
/* The S-7xx samplers' instant boot: a system disk image (the S-760's 1.44 MB, cylinders 1-56; the S-770's and S-750's
 * 720 KB, cylinders 1-55; the library keeps a copy of its boot sector and those cylinders) that the boot ROM's floppy loader takes at once, without the drive.  The boot ROM runs as it does (its set-up,
 * the EEPROM, the power-on keys, the setup menu, the boot drive's choice) up to its floppy loader, which then finds the
 * system in DRAM as a load from this disk leaves it, and the system starts at once, some 35 s of machine time sooner.
 * The floppy drive stays free for sound disks, and may hold one from the start.  A disk whose boot sector is not a
 * system disk's, or a boot ROM whose loader is not known (the S-760's 1.01 and 1.11, the S-770's 1.12
 * and 1.00, the S-750's 1.02 and Turbo 1.50 are), boots from the drive as the hardware does; so does a machine given
 * none.  It takes effect at the next reset (or the first run) and is not part of a state; NULL removes it.  False with
 * scemu_error on a machine that boots from no disk, or an image too short to be one. */
bool scemu_set_system_disk(scemu_t *m, const void *image, size_t size);
/* The sound of a CD-ROM drive playing an audio track, as its line output gives it: up to `max_frames` frames of
 * 16-bit stereo at 44.1 kHz into `out`, those the drive has played since the last call (the latest, where there were
 * more); the count, zero while it plays nothing.  The drive plays in the machine's time, so a host calls this after
 * each scemu_process and gets about as many frames as that call ran of the disc's time, give or take one.  Where
 * the sound goes is the host's: to its own output, as a drive's jack to a mixer, or into one of the machine's input
 * pairs.  Zero where the ID has no CD-ROM drive. */
size_t scemu_cd_audio(scemu_t *m, int drive, int16_t *out, size_t max_frames);
/* The drive's transport, as a hand on its own keys: of the machines only the S-760 plays a disc itself (its CD
 * Player page), and what that page and these calls do is the one drive's.  scemu_cd_status tells what the drive
 * does, the sector it is at and the disc's tracks (false with no audio disc in the drive); scemu_cd_play plays
 * from a sector to the disc's end (false on a data track); a pause holds the place, a stop lets it go. */
typedef enum scemu_cd_state
{
	SCEMU_CD_STOPPED,
	SCEMU_CD_PLAYING,
	SCEMU_CD_PAUSED
} scemu_cd_state_t;
typedef struct scemu_cd_status
{
	scemu_cd_state_t state;
	uint32_t sector;
	const scemu_track_t *tracks;
	unsigned track_count;
	uint32_t lead_out;
} scemu_cd_status_t;
bool scemu_cd_status(scemu_t *m, int drive, scemu_cd_status_t *status);
bool scemu_cd_play(scemu_t *m, int drive, uint32_t sector);
void scemu_cd_pause(scemu_t *m, int drive, bool paused);
void scemu_cd_stop(scemu_t *m, int drive);
/* a SCSI CD-ROM drive's speed, a multiple of 150 kB/s: 2 when it is attached */
void scemu_set_cd_speed(scemu_t *m, int drive, unsigned speed);

//! The class of the function on a machine's USB port.
typedef enum scemu_usb_class
{
	SCEMU_USB_NONE,        //!< nothing enumerated
	SCEMU_USB_STORAGE,     //!< mass storage over the bulk-only transport
	SCEMU_USB_MIDI,        //!< USB MIDI, the class's or Roland's own
	SCEMU_USB_OTHER
} scemu_usb_class_t;

//! The function on a machine's USB port, as the library's host found it.
typedef struct scemu_usb_function
{
	scemu_usb_class_t kind;   //!< SCEMU_USB_NONE until it is enumerated.
	uint16_t vendor;          //!< The device descriptor's idVendor.
	uint16_t product;         //!< Its idProduct.
	uint16_t release;         //!< Its bcdDevice.
	char manufacturer[64];    //!< The string descriptors in ASCII, '?' for other characters; "" where there is none.
	char name[64];            //!< The product string.
	char serial[64];          //!< The serial number string.
	bool ready;               //!< Storage: a medium there, as TEST UNIT READY (asked each second) and READ CAPACITY say.
	bool removable;           //!< Storage: INQUIRY's RMB.
	char inquiry[29];         //!< Storage: INQUIRY's vendor, product and revision as sent, 28 characters.
	uint32_t block_size;      //!< Storage: READ CAPACITY's block length.
	uint64_t blocks;          //!< Storage: READ CAPACITY's last block plus one.
	uint32_t sense;           //!< Storage: the last REQUEST SENSE, its key << 16 | ASC << 8 | ASCQ.
} scemu_usb_function_t;

//! A storage job's state.
typedef enum scemu_usb_job
{
	SCEMU_USB_IDLE,        //!< none asked since the function was enumerated
	SCEMU_USB_BUSY,
	SCEMU_USB_DONE,
	SCEMU_USB_FAILED       //!< refused by the function, cancelled, or the function gone
} scemu_usb_job_t;

//! Whether the library models the machine's USB port, so that scemu_usb_plug takes the cable.
bool scemu_usb_port(const scemu_t *m);
//! Puts the cable between the machine's USB port and the library's host in (true) or takes it out, at any time.
/*!
 * Out as every machine starts.  In, the host powers the bus, and once the machine's program connects its function it
 * resets and enumerates it and starts a storage function (INQUIRY, TEST UNIT READY until it is ready, READ CAPACITY),
 * all in the machine's time as scemu_process runs it: a full-speed bus, about 1.2 MB/s of bulk data at most.  A MIDI
 * function's event packets go out on its bulk OUT as the machine's USB MIDI port gives them, sixteen at most a
 * transaction, and its bulk IN is asked again at once after data and each millisecond after a NAK.  Put in
 * or taken out while the machine runs, the machine sees Vbus change; put in before its first frame after
 * scemu_create or scemu_reset, the cable was in at power-on, and the machine sees Vbus present with no change.  The
 * cable stays in across scemu_reset (in at power-on again) and a state loaded, after which the link starts anew; a
 * state holds no part of the host.
 *
 * \return false, with scemu_error, on a machine whose USB port the library does not model (scemu_usb_port).
 */
bool scemu_usb_plug(scemu_t *m, bool in);
//! Whether the cable is in.
bool scemu_usb_plugged(const scemu_t *m);
//! The function on the port.
/*!
 * \return false while none is enumerated: the cable out, the machine's program not connected, or enumeration under way.
 */
bool scemu_usb_function(const scemu_t *m, scemu_usb_function_t *out);
//! Starts reading `count` blocks from `block` of a ready storage function into `data`.
/*!
 * The job runs as the machine runs, one at a time; `data` must stay until it ends (scemu_usb_job).  A host that wants
 * the transfer quick runs the machine unheard meanwhile.
 *
 * \return false where no storage function is ready or a job is under way.
 */
bool scemu_usb_storage_read(scemu_t *m, uint64_t block, uint32_t count, void *data);
//! Starts writing `count` blocks from `data` at `block`, as scemu_usb_storage_read.
bool scemu_usb_storage_write(scemu_t *m, uint64_t block, uint32_t count, const void *data);
//! Starts an eject, as a computer's: PREVENT ALLOW MEDIUM REMOVAL allowing it, then START STOP UNIT with LoEj.
bool scemu_usb_storage_eject(scemu_t *m);
//! The job's state, and the blocks it has moved in *blocks_done (NULL for none).
scemu_usb_job_t scemu_usb_job(const scemu_t *m, uint32_t *blocks_done);
//! Ends the job once the command under way is done; it then reads SCEMU_USB_FAILED.
void scemu_usb_cancel(scemu_t *m);

//! How a command on the SCSI host ended.
typedef enum scemu_scsi_error
{
	SCEMU_SCSI_OK,           //!< the target gave its status and let the bus go
	SCEMU_SCSI_NO_TARGET,    //!< nothing answered the selection within 250 ms
	SCEMU_SCSI_RESET,        //!< the bus, or the controller holding it, reset under the command
	SCEMU_SCSI_ABORTED,      //!< given up: the machine reset, a state loaded, the host's ID taken away
	SCEMU_SCSI_BUS_FREE      //!< the target let the bus go before its status
} scemu_scsi_error_t;

//! A command's result on the SCSI host.
typedef struct scemu_scsi_result
{
	bool done;                //!< ended, the bus free
	int status;               //!< the status byte, -1 where none came
	uint8_t message;          //!< the last MESSAGE IN byte
	uint8_t sense[18];        //!< REQUEST SENSE's bytes after a CHECK CONDITION, with SCEMU_SCSI_SENSE
	size_t sense_len;
	size_t in_len;            //!< the data-in bytes kept; past `in_cap` they are taken and dropped
	scemu_scsi_error_t error;
} scemu_scsi_result_t;

#define SCEMU_SCSI_ATN 1u     //!< select with ATN and send IDENTIFY (LUN 0) in MESSAGE OUT
#define SCEMU_SCSI_SENSE 2u   //!< REQUEST SENSE after a CHECK CONDITION, into the result's sense

//! Whether the library puts a second initiator, the host's, on the machine's SCSI bus (the S-760's, the XV-5080's).
/*!
 * The host is a computer on the cable: it selects a target by its ID (with no arbitration against the machine, which
 * it waits for to leave the bus free), sends the command, gives the data out or takes the data in that the target
 * asks for, and keeps the status and the message.  The machine's own controller answers it where the machine's
 * program has selection enabled and its ID is selected; the machine's SCSI units are the controller's, not the
 * host's.  The host runs in the machine's time as scemu_process runs it: the selection is tried at each of the
 * board's slices until it is answered or 250 ms have passed, and the bytes go at the target's pace.  A state holds no
 * part of the host: scemu_state_size and scemu_state_save refuse (0) while a command is under way, and a state loaded
 * or a reset ends one with SCEMU_SCSI_ABORTED.
 */
bool scemu_scsi_host(const scemu_t *m);
//! Puts the host at an ID (0-7), or takes it off the bus with -1; its ID stays across resets and states.
/*!
 * \return false, with scemu_error, where the machine has no host, the ID is out of range or a unit of the machine's
 * is at it, or a command is under way.
 */
bool scemu_scsi_host_attach(scemu_t *m, int id);
//! The host's ID, -1 for none.
int scemu_scsi_host_id(const scemu_t *m);
//! Starts a command for the target at `target`: its CDB, the data out (NULL for none) and room for the data in.
/*!
 * The buffers must stay until the command ends (scemu_scsi_host_poll).  Data out past `out_len` goes as zeros; data
 * in past `in_cap` is taken and dropped.  `flags` SCEMU_SCSI_ATN, SCEMU_SCSI_SENSE.
 *
 * \return false where the host has no ID, a command is under way, or the target is the host's own ID.
 */
bool scemu_scsi_host_submit(scemu_t *m, int target, const uint8_t *cdb, size_t cdb_len, const void *out, size_t out_len,
                            void *in, size_t in_cap, unsigned flags);
//! The command's result so far; true once it has ended.
bool scemu_scsi_host_poll(const scemu_t *m, scemu_scsi_result_t *r);
//! Runs the machine unheard until the command ends or `seconds` of its time have passed: true where it ended.
bool scemu_scsi_host_run(scemu_t *m, double seconds, scemu_scsi_result_t *r);

/* Power-on reset, then optionally run the firmware until it has settled on a page
 * of the display.  scemu_boot runs as fast as the host allows and returns the
 * number of frames it took. */
void scemu_reset(scemu_t *m);
uint64_t scemu_boot(scemu_t *m);
/* called from scemu_boot, and from a factory reset's boot, every tenth of a second of the machine's time: a host that
 * runs the boot on a thread of its own can let another look at the machine there, its display for one */
void scemu_set_boot_hook(scemu_t *m, void (*hook)(void *user), void *user);
/* whether the firmware has settled, as scemu_boot waits for: until then a Sound Canvas holds its analog mute */
bool scemu_idle(const scemu_t *m);

/* Render `frames` frames.  out[pair] points at interleaved stereo, one 32-bit
 * word per channel holding the DAC's 24-bit sample, sign extended, for each of the
 * scemu_output_count pairs the machine has (3 on the XV-3080 and the JV-1080, 4 on the
 * XV-5080, the JD-990, the SP-700, the S-760 and the S-750, 5 on the S-770, 1 on the JV-880); the array need be no longer than that.  An out pointer may be NULL.  MIDI queued with an offset inside the range is delivered on its frame.
 * scemu_process takes the input pairs as well, in[pair] for each of the scemu_input_count the machine has, in the
 * same form (24-bit words, interleaved stereo), frame n heard on the machine's frame n; a NULL array or pointer is
 * silence.  scemu_render is scemu_process with no inputs. */
void scemu_render(scemu_t *m, int32_t *const out[SCEMU_MAX_OUTPUTS], size_t frames);
void scemu_process(scemu_t *m, const int32_t *const in[SCEMU_MAX_INPUTS], int32_t *const out[SCEMU_MAX_OUTPUTS], size_t frames);

/* MIDI.  Bytes are raw wire bytes, running status is fine, a message may be split across
 * calls.  The machine has one output, port 0, and one input, port 0; the XV-5080 has a second input, port 1, a Sound
 * Canvas a port each for its port groups.  The SD-80 and SD-90 have PART A and PART B at ports 0 and 1, which play
 * parts A01-A16 and B01-B16: MIDI IN 1 and 2 in MIDI mode, the USB's cables 0 and 1 in USB mode.  The SD-80 is in USB
 * mode while a computer is on its USB (scemu_set_computer_switch); the SD-90 by the MIDI Start Up its memory holds as
 * it starts (USB with none saved), and in USB mode its MIDI is lost while no computer is on its USB and until the firmware has started the
 * link.  The Fantom has MIDI IN at port 0 and its own keyboard and controllers at port 1 (KEYBOARD), whose
 * messages, on any channel and taken as they arrive (running status too), become the unit's key scan and analogue
 * inputs, never MIDI IN: note on and off for E1-G7 (notes 28-103; the rest dropped), the velocity as the time between
 * the key's two contacts that the firmware at its default keyboard sensitivity plays at that velocity, a release at a
 * fixed time; pitch bend the bender (BEND), CC1 the modulation lever (MOD), CC20 the D-Beam's reading, channel
 * pressure AFTER, CC64 the hold pedal (down from 64), CC4 and CC11 the CTL1 and CTL2 pedals, CC16-CC19 the four
 * REALTIME CONTROL knobs, and CC123 lets every key go.  Until told otherwise the bender and the knobs are centred,
 * the pedals up and the pedal jacks empty, the rest zero.  scemu_midi_inputs and scemu_midi_outputs name the ports. */
/* All of the bytes held for the wire, or none and false: a port holds only so much the wire has not yet taken, so a
 * sender with more than the wire takes in time writes again later.  A port that holds nothing takes any write of up to
 * SCEMU_MIDI_WRITE_MAX bytes; a longer message goes in pieces of that at most, each as the wire has made room. */
#define SCEMU_MIDI_WRITE_MAX 65440
bool scemu_midi_write(scemu_t *m, int port, const uint8_t *bytes, size_t count, uint32_t frame_offset);
/* For a player that can hold its song's clock: false while the port's wire is more than a tenth of a second behind an
 * event due frame_offset frames from now, so that the song waits out a long exclusive instead of running ahead and
 * sending the notes after it at once.  Always true where the board takes the bytes as fast as it can (the USB). */
bool scemu_midi_due(const scemu_t *m, int port, uint32_t frame_offset);
void scemu_set_midi_out(scemu_t *m, scemu_midi_out_fn fn, void *user);
void scemu_set_midi_rate(scemu_t *m, uint32_t baud);
/* the machine's MIDI ports by name, as its model's scemu_model_info has them; the count in *count */
const scemu_midi_port_t *scemu_midi_inputs(const scemu_t *m, int *count);
const scemu_midi_port_t *scemu_midi_outputs(const scemu_t *m, int *count);
uint32_t scemu_midi_rate(const scemu_t *m);

/* The analog output stage: what stands between the D/A and the jacks, where the library has a model of it (the
 * model's scemu_model_info names its variants; none, and these fail, on a machine without one).  Off, as every
 * machine starts, the outputs are the D/A's words.  On, they are the band-limited signal at each jack, at the same
 * rate and in the same words (on the Korgs, the SC-88, SC-88VL, SC-88Pro, JV-1080 and JV-2080 at twice the rate,
 * the converter's images above half its own in them, and the inputs taken at it:
 * scemu_sample_rate gives it and counts frames in it from the next scemu_process on): the stage's own response, its distortion where it has any, a latency of a few
 * frames, and unity gain at 1 kHz, so that a level set for the words holds.  A sample may then pass the 24 bits of
 * a word.  A variant is a hardware revision of the stage, with other parts or values, numbered as the model
 * lists them; a unit-to-unit spread of the same parts is not one.  Turning it on, or changing the variant, starts the stage from rest.  It is the host's setting and
 * no part of a state: a state loaded, the stage starts from rest. */
bool scemu_set_analog(scemu_t *m, bool on, int variant);
bool scemu_analog(const scemu_t *m, int *variant);

/* Whether the machine's active sensing (FE) reaches the MIDI out callback: off by default. */
void scemu_set_active_sensing(scemu_t *m, bool on);
bool scemu_active_sensing(const scemu_t *m);

/* The sound mode the machine is in, as its firmware keeps it in RAM: read, not asked (no message reaches the
 * machine).  Known for the firmware a table in modes.c names (the JV-880, JV-1080, JD-990, XV-3080, XV-5080, Fantom, SD-80,
 * SD-90 and SC-880 as dumped); SCEMU_MODE_UNKNOWN for any other, or a value the table does not name.  The Fantom's GM
 * modes are its multitimbre's; a Studio Canvas's native mode is SCEMU_MODE_MULTITIMBRE, its GM1, GM2, GS and XG
 * alike SCEMU_MODE_GM.  The JV-880 is in a performance or a patch and never SCEMU_MODE_RHYTHM: its RHYTHM key opens the
 * rhythm set's pages over the performance, as its EDIT key does a patch's. */
typedef enum scemu_mode
{
	SCEMU_MODE_UNKNOWN,
	SCEMU_MODE_PATCH,
	SCEMU_MODE_PERFORMANCE,
	SCEMU_MODE_RHYTHM,
	SCEMU_MODE_GM,
	SCEMU_MODE_MULTITIMBRE,
} scemu_mode_t;
scemu_mode_t scemu_mode(scemu_t *m);
/* The patch mode's patch (SCEMU_MODE_PATCH), the performance mode's performance (SCEMU_MODE_PERFORMANCE) or the rhythm
 * mode's set (SCEMU_MODE_RHYTHM), as the firmware keeps it in RAM, where its unit reports none over MIDI: the JV-880's
 * and the JD-990's, 0-255 (64 each the internal memory, the card, preset A and preset B; a performance among the
 * first 16 of its 64, a rhythm set the first); -1 for any other firmware or mode. */
int scemu_slot(scemu_t *m, scemu_mode_t mode);
/* The program ROM's hash, as modes.c's table names the firmware by (tools/find_mode_byte.py prints it). */
uint64_t scemu_program_id(const scemu_t *m);

/* Panel. */
void scemu_button(scemu_t *m, scemu_button_t button, bool down);
/* The 32 lamp drives as the gate array's four registers hold them, register 0x10 in bits 0-7.  The JV-1080
 * drives three; its bit 24 is the MIDI MESSAGE lamp.  The JV-880 scans ten lamps on two commons, each lit through its
 * last scan: bits 0-4 UTILITY, RHYTHM, SYSTEM, EDIT and MIDI MESSAGE, bits 5-9 TONE 4 to TONE 1 and PATCH/PERFORM
 * (lit in Patch mode).  The JD-990's are the lamp latch's four lines on each of the panel's five columns, bit
 * 4 * column + line, each lamp at its key's place in the switch matrix: bits 0-2 PERFORM, PATCH and RHYTHM, 5 and 6
 * SYSTEM SETUP and EFFECTS ON/OFF, 7 the MIDI MESSAGE bar, 8-11 USER INT, USER CARD, PRESET A and PRESET B, 12-15
 * TONE SWITCH 1 to 4, 16-19 TONE SELECT 1 to 4. */
uint32_t scemu_leds(const scemu_t *m);
/* Each lamp's brightness, 0-15, for lamp n (bit n of scemu_leds) in levels[n], n below count (at most 32): zero where the
 * lamp's bit is clear, 15 where a machine's lamp is lit or only on and off, the firmware's own level where it drives
 * one, the Fantom's REC 7 while it is dim. */
void scemu_led_levels(const scemu_t *m, uint8_t *levels, int count);

/* The Sound Canvases' lamps, as bits of scemu_leds. */
typedef enum scemu_sc_led
{
	SCEMU_SC_LED_ALL,
	SCEMU_SC_LED_MUTE,
	SCEMU_SC_LED_SC55_MAP,
	SCEMU_SC_LED_SC88_MAP,        /* EQ on the SC-88 */
	SCEMU_SC_LED_EDIT1,           /* the three triangles beside the edit rows */
	SCEMU_SC_LED_EDIT2,
	SCEMU_SC_LED_EDIT3,
	SCEMU_SC_LED_USER_INST,       /* the lens; green */
	SCEMU_SC_LED_USER_INST_RED,   /* the Pro's second lens die; both lit is EFX mode */
	SCEMU_SC_LED_SOLO,            /* the SC-8850 from here; its Mute lamp is SCEMU_SC_LED_MUTE */
	SCEMU_SC_LED_EDIT,
	SCEMU_SC_LED_DRUM,
	SCEMU_SC_LED_EFFECTS,
	SCEMU_SC_LED_STANDBY,         /* SC-55, SC-55mkII and SC-88VL: lit while the machine is in standby */
	SCEMU_SC_LED_POWER,           /* the SC-8820 from here: the POWER lamp, lit by the firmware */
	SCEMU_SC_LED_USB,             /* a host is on the USB */
	SCEMU_SC_LED_MAP,             /* the red lamp inside the INST MAP key */
	SCEMU_SC_LED_PART_A1,         /* the PART A level strip, three green and an orange */
	SCEMU_SC_LED_PART_A2,
	SCEMU_SC_LED_PART_A3,
	SCEMU_SC_LED_PART_A4,
	SCEMU_SC_LED_PART_B1,         /* the PART B strip, which also shows the map after the key */
	SCEMU_SC_LED_PART_B2,
	SCEMU_SC_LED_PART_B3,
	SCEMU_SC_LED_PART_B4,
	SCEMU_SC_LED_COUNT
} scemu_sc_led_t;

/* The SD-80's and SD-90's lamps, as bits of scemu_leds: the SD-80 has the first nine, the SD-90 PREVIEW, EFFECTS,
 * INST_DRUM, SYSTEM and the rest from BYPASS on. */
typedef enum scemu_sd_led
{
	SCEMU_SD_LED_GS,
	SCEMU_SD_LED_MIDI,
	SCEMU_SD_LED_SYSTEM,
	SCEMU_SD_LED_NATIVE,
	SCEMU_SD_LED_USB,
	SCEMU_SD_LED_EFFECTS,
	SCEMU_SD_LED_GM2,
	SCEMU_SD_LED_PREVIEW,
	SCEMU_SD_LED_INST_DRUM,
	SCEMU_SD_LED_BYPASS,
	SCEMU_SD_LED_EDIT,
	SCEMU_SD_LED_SELECT,
	SCEMU_SD_LED_TRACK_DOWN,
	SCEMU_SD_LED_DIGITAL_IN,
	SCEMU_SD_LED_LINE_IN,
	SCEMU_SD_LED_MIC_GUITAR,
	SCEMU_SD_LED_COUNT
} scemu_sd_led_t;

/* The Fantom's lamps, as bits of scemu_leds, in the order of MAME's led_0 to led_10.  A lamp counts as lit at any
 * brightness the firmware drives it at (ARPEGGIO and RHYTHM light at half brightness, D BEAM at full). */
typedef enum scemu_fantom_led
{
	SCEMU_FANTOM_LED_BEAT_A,
	SCEMU_FANTOM_LED_BEAT_B,
	SCEMU_FANTOM_LED_REC,
	SCEMU_FANTOM_LED_RTC1,
	SCEMU_FANTOM_LED_RTC2,
	SCEMU_FANTOM_LED_RTC3,
	SCEMU_FANTOM_LED_RTC4,
	SCEMU_FANTOM_LED_ARPEGGIO,
	SCEMU_FANTOM_LED_RHYTHM,
	SCEMU_FANTOM_LED_PLAY,
	SCEMU_FANTOM_LED_D_BEAM,
	SCEMU_FANTOM_LED_COUNT
} scemu_fantom_led_t;

/* The M1R's lamps, as bits of scemu_leds: the PIO's three columns of five.  START/STOP has two, red on a bar's first
 * beat and green on the others. */
typedef enum scemu_m1r_led
{
	SCEMU_M1R_LED_EDIT_PROG,
	SCEMU_M1R_LED_COMBI,
	SCEMU_M1R_LED_PROG,
	SCEMU_M1R_LED_REC,
	SCEMU_M1R_LED_START_STOP_GREEN,
	SCEMU_M1R_LED_GLOBAL,
	SCEMU_M1R_LED_INT,
	SCEMU_M1R_LED_SEQ,
	SCEMU_M1R_LED_BANK_HOLD,
	SCEMU_M1R_LED_EDIT_COMBI = 10,
	SCEMU_M1R_LED_CARD,
	SCEMU_M1R_LED_COMPARE = 13,
	SCEMU_M1R_LED_START_STOP_RED,
	SCEMU_M1R_LED_MIDI,           /* lit while MIDI comes in; no port drives it */
	SCEMU_M1R_LED_COUNT
} scemu_m1r_led_t;

/* The 01R/W's lamps, as bits of scemu_leds: the panel processor's four columns of four.  START/STOP has two, red on a
 * bar's first beat and green on the others. */
typedef enum scemu_01rw_led
{
	SCEMU_01RW_LED_START_STOP_GREEN = 1,
	SCEMU_01RW_LED_START_STOP_RED,
	SCEMU_01RW_LED_MIDI,
	SCEMU_01RW_LED_TENS_HOLD,
	SCEMU_01RW_LED_COMPARE,
	SCEMU_01RW_LED_REC,
	SCEMU_01RW_LED_BANK = 8,
	SCEMU_01RW_LED_GLOBAL,
	SCEMU_01RW_LED_EDIT_PROG,
	SCEMU_01RW_LED_EDIT_COMBI,
	SCEMU_01RW_LED_INT_CARD,
	SCEMU_01RW_LED_SEQ,
	SCEMU_01RW_LED_PROG,
	SCEMU_01RW_LED_COMBI,
	SCEMU_01RW_LED_COUNT
} scemu_01rw_led_t;

/* The S-7xx samplers' lamps, as bits of scemu_leds, in the order of MAME's led0 to led22; each model has some of them.
 * The SP-700 scans its lamps with its keys, and each reads as its last scan left it.  A two-colour lamp is two bits;
 * both lit is orange. */
typedef enum scemu_s7_led
{
	SCEMU_S7_LED_PERFORM,         /* SP-700 PERFORMANCE; S-770 and S-750 PERFORM */
	SCEMU_S7_LED_PATCH,           /* SP-700 */
	SCEMU_S7_LED_PARTIAL,
	SCEMU_S7_LED_DISK,
	SCEMU_S7_LED_SYSTEM,          /* SP-700, S-770, S-750 */
	SCEMU_S7_LED_SHIFT,           /* SP-700, S-760 */
	SCEMU_S7_LED_HOME,            /* SP-700 */
	SCEMU_S7_LED_MARK,
	SCEMU_S7_LED_LIST,            /* SP-700: green */
	SCEMU_S7_LED_LIST_RED,
	SCEMU_S7_LED_NAME,            /* green */
	SCEMU_S7_LED_NAME_RED,
	SCEMU_S7_LED_COMMAND,         /* SP-700 and S-760: green */
	SCEMU_S7_LED_COMMAND_RED,
	SCEMU_S7_LED_MIDI,            /* every model: green (on the S-760 one die of the MIDI/SCSI lamp) */
	SCEMU_S7_LED_SCSI,            /* SCSI, HARD DISK on the S-770: orange (red on the S-760, the lamp's other die) */
	SCEMU_S7_LED_MODE,            /* S-760 */
	SCEMU_S7_LED_F1,              /* green */
	SCEMU_S7_LED_F2,
	SCEMU_S7_LED_F3,
	SCEMU_S7_LED_JUMP,            /* S-770 and S-750 */
	SCEMU_S7_LED_GRAPHIC,
	SCEMU_S7_LED_SOUND,
	SCEMU_S7_LED_DRIVE,           /* S-760, S-770, S-750: the floppy drive's access lamp, lit while its motor runs (none of MAME's) */
	SCEMU_S7_LED_COUNT
} scemu_s7_led_t;
/* The Wavestation A/D's lamps, as bits of scemu_leds: the panel processor's P20 and P23. */
typedef enum scemu_wsad_led
{
	SCEMU_WSAD_LED_COMPARE = 0,
	SCEMU_WSAD_LED_MIDI = 3,
} scemu_wsad_led_t;

/* The Wavestation SR's lamps, as bits of scemu_leds: its port B's bits 0 to 3, and MULTI, lit while PERF is not. */
typedef enum scemu_wssr_led
{
	SCEMU_WSSR_LED_WRITE_COMPARE = 0,
	SCEMU_WSSR_LED_PERF = 1,
	SCEMU_WSSR_LED_EDIT = 2,
	SCEMU_WSSR_LED_MIDI = 3,
	SCEMU_WSSR_LED_MULTI = 4,
} scemu_wssr_led_t;

/* The 03R/W's lamps, as bits of scemu_leds: its M66312's 24 outputs, the six lamps and the MIDI dots for channels 1 to
 * 16. */
typedef enum scemu_03rw_led
{
	SCEMU_03RW_LED_COMBI = 0,
	SCEMU_03RW_LED_EDIT = 1,
	SCEMU_03RW_LED_PROG = 2,
	SCEMU_03RW_LED_GLOBAL = 3,
	SCEMU_03RW_LED_INT = 4,
	SCEMU_03RW_LED_PAGE_MINUS = 5,
	SCEMU_03RW_LED_MIDI_1 = 8,
	SCEMU_03RW_LED_MIDI_16 = 23,
} scemu_03rw_led_t;

/* The Sound Canvases' rear-panel computer switch, read by the firmware once as it comes up (the SC-8820 asks its USB
 * controller).  MAC is the SC-8850's USB position; on the SC-8820 PC2 is its Mac position and MAC its USB one.  On the
 * SD-80 MAC puts a computer on its USB, and the firmware goes to USB mode as it does when one is plugged in (at any
 * time; any other position takes it away, MIDI mode, the default): PART A and B then reach the USB's cables 0 and 1,
 * and its MIDI IN jacks go to the computer, which is not emulated.  On the SD-90 MAC puts a computer on its USB, at any
 * time, which the machine sees in USB mode alone (it marks it beside the screen's USB as it draws its play screen);
 * its mode is its own MIDI Start Up (scemu_save_start_up).  Both start with no computer on their USB.  The XVs and
 * JVs have none and ignore it. */
typedef enum scemu_computer_switch
{
	SCEMU_COMPUTER_MIDI,
	SCEMU_COMPUTER_PC1,
	SCEMU_COMPUTER_PC2,
	SCEMU_COMPUTER_MAC
} scemu_computer_switch_t;
void scemu_set_computer_switch(scemu_t *m, scemu_computer_switch_t sw);

/* The Sound Canvases' instrument maps, as the parts select them with bank select LSB.  A map forced on every part
 * rewrites the MIDI input (bank select LSB replaced, a selection put before the first program change of a part and
 * after every reset) and sends the selection to all parts when it is set; NATIVE stops rewriting and leaves the parts
 * as they are.  The XVs and JVs keep NATIVE. */
typedef enum scemu_map
{
	SCEMU_MAP_NATIVE = 0,
	SCEMU_MAP_SC55 = 1,
	SCEMU_MAP_SC88 = 2,
	SCEMU_MAP_SC88PRO = 3,        /* the SC-88 has no such map and plays its own */
	SCEMU_MAP_SC8850 = 4          /* the SC-8850's; the others play their own for it */
} scemu_map_t;
void scemu_set_map(scemu_t *m, scemu_map_t map);
scemu_map_t scemu_map(const scemu_t *m);
/* the MIDI that selects one map on all sixteen parts of a port once, for a host sending it itself: its byte count, 0
 * where the buffer is too small or the map NATIVE */
size_t scemu_map_selection(scemu_map_t map, uint8_t *out, size_t size);

const scemu_lcd_t *scemu_lcd(scemu_t *m);
void scemu_lcd_ack(scemu_t *m);
/* The display's two lines as text, 40 characters each and a terminator; characters the
 * font keeps outside ASCII are shown as '?'. */
void scemu_lcd_text(scemu_t *m, char line1[41], char line2[41]);
/* Which kind of display a machine has: the XV-3080, the JV-1080 and the JV-880 (24 of the 40 columns) a character LCD, read with scemu_lcd and
 * scemu_lcd_text; the XV-5080 and the SC-8850 a graphic one, read as a bitmap (their scemu_lcd is blank, but for the
 * SC-8850's display_on). */
typedef enum scemu_display_kind
{
	SCEMU_DISPLAY_CHARACTER,
	SCEMU_DISPLAY_GRAPHIC,
	SCEMU_DISPLAY_CANVAS,         /* the 88 family's and the SC-55s' glass: an HD44780's cells laid out as part bars,
	                               * marks and fields, read with scemu_lcd */
	SCEMU_DISPLAY_NONE            /* the SC-8820's lamps alone */
} scemu_display_kind_t;

scemu_display_kind_t scemu_display_kind(const scemu_t *m);

#define SCEMU_BITMAP_MAX_WIDTH 320
#define SCEMU_BITMAP_MAX_HEIGHT 240
#define SCEMU_BITMAP_PIXELS (SCEMU_BITMAP_MAX_WIDTH * SCEMU_BITMAP_MAX_HEIGHT)

/* The graphic display as the glass shows it: one byte a dot, how hard it is driven, 0 not at all and 255 fully (a
 * dark dot on a positive glass); a glass of one bit a dot gives 0 and 255 alone.  The rows follow each other from the
 * top, each `width` dots of scemu_bitmap_size, the leftmost first.  False, with the frame untouched, on a machine
 * without a graphic display.  The generation changes whenever what the frame holds may have. */
bool scemu_bitmap(scemu_t *m, uint8_t frame[SCEMU_BITMAP_PIXELS]);
uint32_t scemu_bitmap_generation(const scemu_t *m);
/* Whether the display's backlight is lit: false only while the Fantom's firmware has it off (its Backlight Saver),
 * when the glass is dark whatever the frame holds; the bitmap's generation changes with it. */
bool scemu_backlight(const scemu_t *m);
/* the graphic display's size in dots, at most SCEMU_BITMAP_MAX_WIDTH x SCEMU_BITMAP_MAX_HEIGHT; the Fantom's is in its
 * four greys; 0 x 0 without one */
void scemu_bitmap_size(const scemu_t *m, int *width, int *height);

/* A glass's row of segment digits beside its dots (the SC-880's 25, under the printed labels PART, PERF, PATCH,
 * TONE, RHY, M-FX, SYS and UTIL), left to right: each digit's segments a to g in bits 0 to 6, and its eighth in
 * bit 7.  The count it has, at most `max` written; 0 without one.  The bitmap's generation covers them. */
int scemu_segments(const scemu_t *m, uint8_t *digits, int max);

/* Video outputs: the pictures a machine sends to a screen of its own beside its glass, such as the CRT of the S-770 and
 * S-750 and of the S-760 with its OP-760-1.  A machine has scemu_video_count of them, numbered from 0 in the order
 * scemu_video_outputs lists them; a model's count may change with its options (the S-760's is 0 until the OP-760-1 is
 * fitted).  They are read as the glass is, and beside it: the LCD stays scemu_bitmap's (or scemu_lcd's), and both
 * may be read at any time.  An output names itself, says the shape its whole frame is shown in (aspect_x by
 * aspect_y: a 640 x 200 CRT picture is 4 by 3, its dots 2.4 times as tall as they are wide), and keeps a frame
 * the size scemu_video_size gives now, which the machine may change with its display mode. */
typedef struct scemu_video_output
{
	const char *name;                /* as the rear panel or the manual names it: "CRT" */
	const char *key;                 /* a short word for a host's settings, unique among the machine's outputs: "crt" */
	int aspect_x;
	int aspect_y;
} scemu_video_output_t;

int scemu_video_count(const scemu_t *m);
/* the machine's video outputs and their count in *count; NULL and 0 without any */
const scemu_video_output_t *scemu_video_outputs(const scemu_t *m, int *count);
/* an output's frame in dots now; 0 x 0 for an output the machine does not have */
void scemu_video_size(const scemu_t *m, int output, int *width, int *height);
/* The output's frame as the screen shows it, RGBA8888: four bytes a dot in the order red, green, blue and alpha (255,
 * opaque), whatever the host's byte order; the rows follow each other from the top, each `width` dots of
 * scemu_video_size, the leftmost first, width * height * 4 bytes in all.  False, with the frame untouched, for an
 * output the machine does not have or a `size` in bytes too small for the frame.  The generation changes whenever
 * what the frame holds may have, its size included. */
bool scemu_video(scemu_t *m, int output, uint8_t *rgba, size_t size);
uint32_t scemu_video_generation(const scemu_t *m, int output);

/* Detents of the value dial, positive clockwise. */
void scemu_dial(scemu_t *m, int steps);
/* Detents of a machine's numbered encoders, positive clockwise: the SD-90's V1, V2 and V3 (knob 0 to 2; scemu_dial
 * turns V1 too).  A machine without them, or a knob it does not have, ignores it; scemu_knob_count says how many. */
void scemu_knob(scemu_t *m, int knob, int steps);
int scemu_knob_count(const scemu_t *m);
/* A panel control that stands where it is put, by its number, 0 to 1023: the M1R's and 01R/W's VALUE (0).
 * scemu_panel_control_value gives where one stands, or -1 for a number the machine does not have. */
void scemu_panel_control(scemu_t *m, int number, int value);
int scemu_panel_control_value(const scemu_t *m, int number);

/* Whether the firmware has reported its battery memory damaged since the last reset: the
 * state of a blank SRAM on the XV-3080, in which no part takes a note.  The JV-1080's firmware reports
 * nothing; it counts as damaged when its SRAM was all zero at the last reset or scemu_nvram_set, until
 * scemu_factory_reset fills it: from a blank SRAM it settles on the empty USER:001 and takes no note.  The JV-880 the same,
 * on the empty performance I-01; the JD-990 the same, which stops at its Factory Preset page.  On the XV-5080
 * (a blank SRAM too: `User Memory Damaged`, from its text layer) the parts take no note either. */
bool scemu_memory_damaged(const scemu_t *m);
/* Initialize the user memory the way a user does, from the panel: on the XV-3080 UTILITY, UTIL 2,
 * FACTORY RESET, write protect off, and three ENTERs; on the JV-1080 UTILITY, F7 (PROTECT) with the
 * internal memory switched off, then menu 2's F7 (FACTORY PRESET) and ENTER; on the JV-880 UTILITY, the DATA dial to
 * Memory protect and its value to OFF, the dial on to Factory preset and ENTER twice; on the XV-5080 SYSTEM/UTILITY
 * twice, F6 twice, F1 (Factory), F6 for the write protect warning, DEC, and F6 three times, each key but the
 * last shown to move the display; on the JD-990, at the Factory Preset page a blank memory boots to, F6 (Execute)
 * and F5 (YES).  All run until the machine is back on a play page.  It runs the machine (about
 * 11 seconds of its time on the JV-1080, 25 on the XV-5080), after scemu_boot;
 * false if the firmware's pages are not the ones the sequence expects. */
bool scemu_factory_reset(scemu_t *m);
/* The save memory as a blank part holds it, for the next boot: a battery SRAM zeroed (scemu_nvram_set's), the SD-90's
 * flash with its parameter blocks erased, which with no settings saved starts in USB mode as a factory unit does;
 * the SD-80 keeps its settings in ROM and has nothing to clear.  On the SD-90 scemu_factory_reset is this and a boot
 * from it (7 s of machine time); on the SD-80 it erases the settings and user records and runs the SYSTEM page's
 * Factory Reset from the panel (about 36 s).  False where the machine has no save memory. */
bool scemu_clear_memory(scemu_t *m);
/* The SD-90's SYSTEM MIDI Start Up saved into its memory as the machine saves it: a settings record appended, its
 * other settings the newest record's (the factory's with none), read as the machine next starts.  With no record
 * the machine starts in USB mode; MIDI mode plays PART A and B from MIDI IN 1 and 2 and sees no computer.  False on
 * every other machine. */
bool scemu_save_start_up(scemu_t *m, bool usb);

/* State.  A state is the whole machine at a frame boundary, including the battery
 * SRAM and the MIDI not yet delivered, as a byte stream that does not depend on the
 * host.  It is valid for the same model and ROM set (the boards included) and a
 * library that keeps the same state: a release loads the states of the releases
 * before it, a development build may refuse another's.  scemu_state_load checks
 * all of that and leaves the machine unchanged on refusal.  The same stream serves as a save state and as the boot snapshot. */
size_t scemu_state_size(const scemu_t *m);
size_t scemu_state_save(const scemu_t *m, void *buffer, size_t size);
bool scemu_state_load(scemu_t *m, const void *buffer, size_t size);
bool scemu_state_info(const void *buffer, size_t size, const char **model, uint64_t *rom_id, uint64_t *frame);
uint64_t scemu_rom_id(const scemu_t *m);

/* The battery-backed SRAM on its own, as the CPU sees it (big-endian); the SP-700's 128 kB system backup flash, as the
 * system writes it (blank all FF; its first boot initialises it). */
size_t scemu_nvram_size(const scemu_t *m);
/* Whether a memory image of that size loads: scemu_nvram_size's, or a shorter one a machine's memory had before it
 * grew (the Fantom's without its settings sectors, which then load blank). */
bool scemu_nvram_fits(const scemu_t *m, size_t size);
size_t scemu_nvram_get(const scemu_t *m, void *buffer, size_t size);
bool scemu_nvram_set(scemu_t *m, const void *buffer, size_t size);
/* An SRAM image between the CPU's order and MAME's nvram file's, either way: MAME keeps an SH machine's SRAM as
 * long words in the host's byte order, each four bytes reversed; the JV-880's, on an 8-bit bus, as its bytes; the
 * JD-990's as 16-bit words in the host's order, each pair reversed. */
void scemu_nvram_mame_order(const scemu_t *m, void *buffer, size_t size);

/* Reads of the machine's memory that change nothing, for a host reading the firmware's tables (the editor): the
 * CPU's space, a byte an address, where it is memory (the ROMs, RAM, DRAM, SRAM; anything else reads as zero), or
 * the tone generators' wave space, `count` reads of `width` bits from `address` on, each as MAME's Lua
 * read_range gives it, so a reader takes the same bytes from either. */
typedef enum scemu_space
{
	SCEMU_SPACE_PROGRAM,
	SCEMU_SPACE_WAVE,
} scemu_space_t;

void scemu_read(scemu_t *m, scemu_space_t space, uint32_t address, void *buffer, size_t count, int width);

#ifdef __cplusplus
}
#endif

#endif
