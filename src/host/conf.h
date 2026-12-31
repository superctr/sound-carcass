/* scgui's settings and profiles.
 *
 * Both are text: one `key = value` per line, `#` to the end of a line a comment, a value
 * double-quoted (the escapes \" \\ \n \t \r) or a bare word.  A path starting `~/` is in the home directory, a
 * relative one in the file's directory.  An unknown key or a bad value is reported with its line and the rest of the
 * file still read.
 *
 * The settings, $XDG_CONFIG_HOME/scemu/settings.conf (else ~/.config/scemu/settings.conf), are scgui's own:
 *
 *     profile = studio                  # the profile started when the command line names none
 *     audio_device = 3                  # PortAudio's index; -1 the default
 *     audio_buffer = 8                  # the sound card's buffer in milliseconds (2 to 32); the machine keeps two ahead
 *     size = 1600x1000                  # the window
 *     panel = full                      # the panel shown: full, sb55 (the full panel with the Sound Brush above
 *                                       #   it, a half-rack Sound Canvas's), compact or none
 *     editor = yes                      # the editor shown below it, or put away (no)
 *     midi_in_a = "Keystation"          # the host's MIDI devices tied to the machine's MIDI IN A and B and its MIDI OUT,
 *     midi_in_b = ""                    #   by name; "" none (other programs reach the machine through scgui's own
 *     midi_out = "USB MIDI"             #   ports either way); midi_in_c and midi_in_d the SC-8850's port groups C
 *                                       #   and D on USB
 *     roms = "~/dumps"                  # the directory holding the ROM sets by MAME's names (else the roms folder
 *                                       #   beside these settings, made when first asked for),
 *     rom_xv5080 = "~/dumps/xv5080"     #   or one model's own set,
 *     boards = "~/expansion"            #   and where board images are looked for (else roms)
 *     file_sc88_program = "~/v1.03.bin" # one file of a model's set from a path of its own, file_MODEL_ROLE: the roles
 *                                       #   cpu, program, wave1 and on, and tone (scemu_rom_roles)
 *     samples = "~/samples/roland"      # a sample library's folder, one line each: floppy, CD and disk images and WAV
 *                                       #   files, found there for the samplers and the XV-5080 (up to 16)
 *     sysex = "~/sysex"                 # a folder of system exclusive files, one line each: the sound library's files,
 *                                       #   the first where new ones are made (up to 16; none: scemu/sysex)
 *     mame_samples = "~/mame/samples"   # MAME's samples folder: its floppy/35_*.wav are the drives' sounds
 *     song_out_a = "SC-55"              # the host's devices the playlist's song goes to as well, port groups A and B
 *     song_out_b = ""                   #   (song_out_c and song_out_d C and D, the SC-8850's)
 *     sb55_interval = 0                 # the Sound Brush's system functions: seconds between songs (0 to 99), auto play
 *     sb55_auto_play = no               #   on a disk going in, back to the start on STOP
 *     sb55_auto_rewind = no
 *     song_loops = 2                    # the playlist's songs: the times a loop is played (1 to 99), the one between
 *                                       #   a file's loopStart and loopEnd markers, or one a Recomposer song repeats
 *                                       #   for ever
 *     rom_found = "set xv5080 ~/roms"   # scgui's own: where the profile's ROM set was found last, a line each, so
 *                                       #   that the next start need not look through the ROM folders (host/roms.h)
 *
 * The computer's keys that press the panel's are the editor's to read, from keys.conf beside the settings
 * (docs/keybindings.md); scgui only hands over its text, and writes the text the editor's MACHINE page makes.
 *
 * The ROM sets are the settings' for every profile; a profile's own roms, rom and boards stand in for them.
 *
 * A profile is one machine kept between runs, a file in the profiles' directory (scemu/profiles/NAME.conf beside
 * the settings) or anywhere else:
 *
 *     model = xv5080                    # xv3080, xv5080, jv1080, jv880 ... (scemu_models)
 *     roms = "~/.mame/roms"             # the settings' ROM sets stood in for: a directory holding them,
 *     rom = "~/dumps/xv5080"            #   or the model's own set,
 *     boards = "~/expansion"            #   and where board images are looked for: found by their contents
 *     file_program = "v1.03.bin"        # one file of the set from a path of its own, file_ROLE, over the settings'
 *     program_version = 1.03            # a Sound Canvas's program ROM of that version, where it is found; else the
 *                                       #   newest
 *     board = "srx:E=~/srx/srx-02.bin"  # srjv80:A..D, srx:E..H; one line each, any file
 *     pcm_card = "so-pcm1.bin"          # the JV-1080's PCM card, the JV-880's or the JD-990's
 *     data_card = "card.bin"            # the JV-1080's DATA card (a blank M-512E when there is no such file yet; the
 *                                       #   JV-880's and the JD-990's an M-256E),
 *     data_card_protect = no            #   written back when the machine stops unless protected
 *     simm_a = 64                       # the sample memory: each SIMM slot's MB, or 0 (the XV-5080's A and B 16, 32
 *     simm_b = 64                       #   or 64; the SP-700's A to C 8; the S-760's A and B 8 or 16; the S-770's
 *                                       #   A 2 to 14, the S-750's 2 to 16, in steps of 2; scemu_set_simm)
 *     option_board = no                 # the S-760's OP-760-1 taken out (fitted unless the profile says)
 *     drive_sounds = yes                # the floppy drive heard, from the settings' mame_samples
 *     output_a_gain = 100               # a pair's gain (input_KEY_gain too): 0 silent, 100 as it comes, to 127 (+12 dB)
 *     cd_player = "disc.cue"            # a machine without a SCSI bus: the audio disc in the host's CD player
 *     cd_gain = 100                     # a CD-ROM drive's sound in the main output, and the CD player's, the same way
 *     player_to = in                    # where the CD player, LIBRARY's previews and the keys' tones go: an input
 *                                       #   pair's key or card (the sound card); a SCSI sampler's drive's disc too;
 *                                       #   without the key the model's own: a machine's without a SCSI bus its
 *                                       #   DIGITAL IN, else its first analog input; a SCSI sampler's the sound card
 *     rec_level = 14                    # the sampler's REC LEVEL knob, 0-127, its place along its travel: the
 *                                       #   S-760's rec_level, the S-770's and S-750's rec_level_l, rec_level_r and
 *                                       #   sens: each by its circuit's law with a full-scale host sine at +4 dBu at
 *                                       #   the jack; without the key the input as it comes, the knob shown where
 *                                       #   that is nearest (SENS at its least); kept as the panel turns it
 *     ext_port = "rc100+mouse"          # what the EXT CTRL port holds: none, mouse, rc100 or rc100+mouse; without
 *                                       #   the key the model's own (the mouse)
 *     scsi4 = "cd:disc.iso"             # the XV-5080's SCSI units by ID (0-6): a CD-ROM drive with a .iso of 2048-byte
 *     scsi0 = "hd:disk.img"             #   blocks, or "cd" for an empty drive; a disk's raw image of 512-byte blocks, which
 *     cd_speed = 8                      #   the machine writes in place; the CD-ROM drives' speed, 1 to 64 (without the
 *                                       #   key the model's own: 48 on the XV-5080, 4 on the S-760 and SP-700, else 2)
 *     floppy = "disk.img"               # the floppy drive's disk, 720 KB or 1.44 MB, which the machine writes in place
 *     system_disk = "S760224.OUT"       # the S-760's system disk, booted from at once (scemu_set_system_disk), the
 *                                       #   floppy drive left free
 *     nvram = "studio.nvram"            # the battery SRAM: read at the start (when there), written when the machine stops
 *     nvram_format = mame               # MAME's byte order in that file; else the SH-2's (native)
 *     reset = gs                        # the playlist's message before each song: none, gm, gs, gm2, xg, sc88-single,
 *                                       #   sc88-double, sd-native, as the model takes them; without it a GS reset on a Sound Canvas, none on another
 *     map = native                      # a Sound Canvas's instrument map forced on every part: sc55, sc88, sc88pro,
 *                                       #   sc8850; native (the default) leaves the parts' own
 *     active_sensing = no               # the MIDI OUT's active sensing (FE) left out; yes, the default, sends it
 *     analog = no                       # the outputs as the D/A's words; yes, the default, puts the model of the
 *                                       #   machine's analog output stage after them (scemu_set_analog), where the
 *                                       #   library has one
 *     analog_variant = NAME             # which hardware revision of that stage, by the name the model lists; without the key,
 *                                       #   or with a name the model has not, its first
  *     usb = no                          # the SD-80's and SD-90's USB with no computer on it.  yes, the default,
 *                                       #   puts the player there, parts A and B reached on its cables 0 and 1, at
 *                                       #   once: the SD-80 then in USB mode, the SD-90 heard in the USB mode its
 *                                       #   SYSTEM MIDI Start Up keeps (a new memory's); in MIDI mode the SD-80 and
 *                                       #   an SD-90 started so play MIDI IN 1 and 2
 *     volume = 64                       # the VOLUME knob, 0 to 127, 64 the machine's own level (host/volume.h);
 *                                       #   without the key its middle, 64, kept here when turned
 *     fix_timer_relink = yes            # the XV-3080 1.11's hang after quick program changes fixed (scemu.h's
 *                                       #   SCEMU_FIX_TIMER_RELINK): no without the key, yes in a new XV-3080
 *                                       #   profile; no matter on other firmware
 *     fix_xfer_masked = yes             # the XV-5080's hang when a note comes while the panel reads the sample
 *                                       #   memory fixed (SCEMU_FIX_XFER_MASKED): no without the key, yes in a new
 *                                       #   XV-5080 profile
 *     fix_dt1_dp = yes                  # the JD-990 1.05's envelopes and tone delay slowed after a Data Set taken on
 *                                       #   an edit page fixed (SCEMU_FIX_DT1_DP): no without the key, yes in a new
 *                                       #   JD-990 profile
 *     output_b = 3-4                    # an output pair by its key (scemu_pair_t's: a, b, out2, direct1, rec ...) on
 *     output_b_device = "Scarlett (ALSA)" #  those channels of the host's device of that name ("" or none the settings'
 *                                       #   audio_device), or off; pairs on one device and channels are mixed.
 *                                       #   Without the keys a pair is on channels 1-2 of the settings' device, but
 *                                       #   for one a mix leaves out (scemu_pair_t's mixed), which is off
 *     input_analog = 1-2                # an input pair from those channels of input_analog_device ("" the host's
 *     input_analog_device = "USB Audio (ALSA)"  # default input); off without the key.  A one-channel device gives
 *                                       #   its channel to both sides
 *
 * The battery SRAM is the profile's own: without nvram it is NAME.nvram beside the profile, and a machine whose file
 * is not there yet starts from a factory reset.  scgui writes a profile back when its MACHINE page changes it.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef HOST_CONF_H
#define HOST_CONF_H

#include <stdbool.h>
#include <stddef.h>
#include "scemu/scemu.h"
#include "host/files.h"
#include "host/volume.h"

namespace scemu::host
{

#define SCGUI_BOARDS (SCEMU_SRJV80_SLOTS + SCEMU_SRX_SLOTS)
#define SCGUI_SCSI_IDS SCEMU_SCSI_IDS
#define SCGUI_MEDIA (SCGUI_SCSI_IDS + 1)   /* the SCSI units and the floppy drive */

#define SCGUI_MODELS 64                 /* room for scemu_models' list */
#define SCGUI_FILES 48                  /* the settings' files of sets from paths of their own */
#define SCGUI_LEVELS 4                  /* the input's knobs: REC LEVEL, its L and R, and SENS */
#define SCGUI_SAMPLE_DIRS 16            /* the settings' sample libraries */
#define SCGUI_SYSEX_DIRS 16             /* the settings' folders of system exclusive files */
#define SCGUI_BUFFER_MIN 2              /* the sound card's buffer, ms */
#define SCGUI_BUFFER_MAX 32
#define SCGUI_BUFFER_DEFAULT 8
#define SCGUI_ROLES 12                  /* a set's files */
#define SCGUI_ROUTES (SCEMU_MAX_OUTPUTS + SCEMU_MAX_INPUTS)
/* one file of a model's set from a path of its own (scemu_rom_roles' role) */
typedef struct scgui_rom_file
{
	char model[16], role[12], path[1024];
} scgui_rom_file_t;

typedef struct scgui_settings
{
	char profile[1024];              /* a name or a path; "" = none */
	int audio_device;                /* -1 = the default */
	int audio_buffer;                /* the sound card's buffer, ms */
	int width, height;
	char panel[8];                   /* "full", "sb55", "compact" or "none" */
	bool editor;                     /* shown, else put away */
	char midi_in_a[80], midi_in_b[80], midi_out[80];  /* the host's devices tied to the machine's ports; "" none */
	char midi_in_c[80], midi_in_d[80];
	char roms[1024], boards[1024];   /* the ROM sets' directory, the board images'; "" the defaults */
	char rom[SCGUI_MODELS][1024];    /* a model's own set by its place in scemu_models' list; "" in roms */
	scgui_rom_file_t file[SCGUI_FILES];  /* files of the sets from paths of their own */
	int file_count;
	char samples[SCGUI_SAMPLE_DIRS][1024];  /* the sample libraries' folders, in order */
	int sample_count;
	char sysex[SCGUI_SYSEX_DIRS][1024];  /* the sound library's folders of system exclusive files, in order */
	int sysex_count;
	char mame_samples[1024];         /* MAME's samples folder, for the drives' sounds; "" none */
	char rom_found[8192];            /* where the profile's ROM set was found last (host/roms.h's roms_found_text) */
	char song_out_a[80], song_out_b[80], song_out_c[80], song_out_d[80];
	int sb55_interval;
	bool sb55_auto_play, sb55_auto_rewind;
	int song_loops;
} scgui_settings_t;

#define SCGUI_SONG_LOOPS_DEFAULT 2
#define SCGUI_SONG_LOOPS_MAX 99

/* An audio pair's route as the profile's keys give it: the pair by its key, its first channel (from 0) or off, and
 * the device by name ("" the settings' sound card, or for an input the host's default).  A key the file does not
 * have keeps the default (has_channel, has_device false). */
typedef struct scgui_route
{
	bool input;
	char key[16];
	bool has_channel, off;
	int channel;
	bool has_device;
	char device[128];
	bool has_gain;
	int gain;                        /* SCGUI_GAIN_UNITY as it comes, 0 silent, to 127 */
} scgui_route_t;

#define SCGUI_GAIN_UNITY 100

/* a profile as written: its paths as the file has them (scgui_profile_place makes them whole) */
typedef struct scgui_profile
{
	char path[1024];                 /* the file */
	char name[128];                  /* its name: the file's, without .conf */
	bool has_model;
	bool foreign;                    /* its model is not offered (product_offers): scgui_profile_load_any alone gives it */
	char model[16];                  /* scemu_create's name */
	char rom[1024], roms[1024], boards[1024];
	char board[SCGUI_BOARDS][1024];  /* by socket: srjv80 A..D, then srx E..H; "" = empty */
	char pcm_card[1024];
	char data_card[1024];
	bool data_card_protect;
	unsigned simm[3];                /* MB, 0 = an empty slot */
	char scsi[SCGUI_SCSI_IDS][1024]; /* by ID: "cd:PATH", "hd:PATH", "cd" (an empty drive); "" = none */
	char floppy[1024];               /* the floppy drive's disk; "" = none */
	char system_disk[1024];          /* the system disk an instant boot takes; "" = none */
	bool option_board;               /* the model's option board fitted (the S-760's OP-760-1) */
	char ext_port[16];               /* what the port for a mouse or a remote holds (host/keys.c); "" = the model's own */
	unsigned cd_speed;               /* 0 = the drive's own */
	char nvram[1024];                /* "" = NAME.nvram */
	bool nvram_mame;
	bool fix_timer_relink;
	bool fix_xfer_masked;
	bool fix_dt1_dp;
	int volume;                      /* the VOLUME knob; -1 its middle (SCEMU_VOLUME_UNITY) */
	int levels[SCGUI_LEVELS];        /* the input's knobs, 0-127 (rec_level, rec_level_l, rec_level_r, sens); -1 the
	                                  * place where the input is taken as it comes */
	char reset[16];                  /* the playlist's reset before each song; "" the model's own */
	char map[16];                    /* the instrument map; "" the model's own: native, the 03R/W's bank G ("gm") */
	bool no_sensing;                 /* the MIDI OUT's active sensing left out */
	bool no_analog;                  /* the analog output stage's model left out */
	char analog_variant[24];         /* the stage's variant by name; "" the model's first */
	bool drive_sounds;               /* the floppy drive heard (the settings' mame_samples) */
	char cd_player[1024];            /* the disc in the host's CD player, on a machine with inputs and no SCSI bus */
	char player_to[16];              /* where the player, the previews and the keys' tones go: a pair's key or "card";
	                                  * "" the model's own */
	int cd_gain;                     /* a CD-ROM drive's sound in the main output, as a pair's gain; -1 as it comes */
	bool usb;                        /* a computer on the SD-80's and SD-90's USB; without the key, yes on them */
	bool has_usb;
	bool has_option_board;
	char program_version[16];        /* the program ROM's version wanted; "" the newest found */
	scgui_rom_file_t file[SCGUI_ROLES];  /* the set's files from paths of their own, over the settings' (model unused) */
	int file_count;
	scgui_route_t route[SCGUI_ROUTES];   /* the audio pairs' keys the file has */
	int route_count;
} scgui_profile_t;

/* the settings file, the key bindings' (keys.conf beside it), the profiles' directory, a profile's file ("" none; a
 * name, without '/' or ".conf", in the profiles' directory; else the path itself); false without a home */
bool scgui_settings_path(char *out, size_t size);
bool scgui_keys_path(char *out, size_t size);
/* keys.conf written whole with the text the editor hands over (the line after "keys-write") */
bool scgui_keys_save(const char *text);
bool scgui_profiles_dir(char *out, size_t size);
/* where the memory cards and the disk and floppy images the player makes are kept, beside the profiles' directory
 * (scemu/cards, scemu/disks): made when asked for; false without a home or where it cannot be made */
bool scgui_cards_dir(char *out, size_t size);
bool scgui_disks_dir(char *out, size_t size);
/* the sound library's folders of system exclusive files, made whole: the settings' (sysex), else scemu/sysex beside the
 * profiles' directory, made when asked for; how many */
int scgui_sysex_dirs(const scgui_settings_t *s, char out[][1024], int max);
bool scgui_profile_file(const char *profile, char *out, size_t size);

/* The defaults, then the file's.  A missing settings file is no error; complaints go to err, one per line. */
/* the input's knobs' keys in a profile, in the order of its levels */
extern const char *const SCGUI_LEVEL_KEYS[SCGUI_LEVELS];

bool scgui_settings_load(scgui_settings_t *s, char *err, size_t err_size);
bool scgui_settings_save(const scgui_settings_t *s);
/* the keys of a text as the file holds them, taken into s over what it has; complaints to err */
void scgui_settings_take(scgui_settings_t *s, const char *text, char *err, size_t err_size);
/* the settings' text, as the file holds it */
void scgui_settings_text(const scgui_settings_t *s, char *out, size_t size);
/* a path of the settings' made whole ("~/" in the home directory, a relative one beside the settings) */
void scgui_settings_place(const char *value, char *out, size_t size);
/* a path with no doubled slash and none at its end, in place; on Windows with slashes for its backslashes */
void scgui_path_tidy(char *path);
/* the roms folder beside the settings, made where `make`; false where there is no place for it */
bool scgui_roms_dir(char *out, size_t size, bool make);
/* the ROM sets' directory (roms, else the roms folder beside the settings), a model's set (its rom_MODEL, else roms/<set>), and where board
 * images are looked for (boards, else roms) */
void scgui_settings_roms(const scgui_settings_t *s, char *out, size_t size);
void scgui_settings_romdir(const scgui_settings_t *s, const char *model, char *out, size_t size);
void scgui_settings_board_dir(const scgui_settings_t *s, char *out, size_t size);
/* A model's files from paths of their own, the settings' with the profile's (p, or NULL) over them, made whole, into
 * paths (roles and paths of out's strings, which must outlive them); returns how many. */
int scgui_rom_paths(const scgui_settings_t *s, const scgui_profile_t *p, const char *model, scemu_rom_path_t *paths,
                    scgui_rom_file_t *out, int max);

/* A profile from its file, or from text as a file would hold it (`path` its file, for its name and its relative
 * paths).  False when the file cannot be read or names no model. */
bool scgui_profile_load(scgui_profile_t *p, const char *path, char *err, size_t err_size);
/* the same, and a profile of a model the front ends do not offer (product_offers) loads too, marked foreign: for a
 * list of what the profiles hold, never for a machine.  scgui_profile_load refuses one, foreign set. */
bool scgui_profile_load_any(scgui_profile_t *p, const char *path, char *err, size_t err_size);
bool scgui_profile_parse(scgui_profile_t *p, const char *path, const char *text, char *err, size_t err_size);
/* written whole through a temp file, the directory made */
bool scgui_profile_save(const scgui_profile_t *p);
/* the text the file holds */
void scgui_profile_text(const scgui_profile_t *p, char *out, size_t size);
/* the keys a profile edited as the editor's MACHINE › Hardware page edits it does not carry, taken from the one played
 * (`running`): the playlist's reset and map, active sensing, the USB, the analog stage, the audio pairs' routes and
 * gains, where the player goes, the host's CD player and its disc's gain, the volume and the input's knobs */
void scgui_profile_keep_played(scgui_profile_t *p, const scgui_profile_t *running);

/* a path of the profile's made whole: "~/" in the home directory, a relative one in the profile's; "" stays "" */
void scgui_profile_place(const scgui_profile_t *p, const char *value, char *out, size_t size);
/* the drives' media the profile gives, SCSI units by ID then the floppy, their paths as the profile has them (pointing
 * into it; scgui_profile_place makes them whole); the count, at most SCGUI_MEDIA */
int scgui_profile_media(const scgui_profile_t *p, scemu_medium_file_t *out);
/* the ROM set's directory: rom, else roms/<set>, else the settings' (s; "" without them) */
void scgui_profile_romdir(const scgui_profile_t *p, const scgui_settings_t *s, char *out, size_t size);
/* where board images are looked for: boards, else roms, else the settings' (s), else the ROM set's parent */
void scgui_profile_board_dir(const scgui_profile_t *p, const scgui_settings_t *s, char *out, size_t size);
/* the battery SRAM's file, made whole */
void scgui_profile_nvram(const scgui_profile_t *p, char *out, size_t size);

/* The model's output pairs' routes (or its input pairs'), every one in its order, the file's keys over the defaults;
 * the count.  Set one: the route of the pair `key` written into the profile's keys (both of them). */
int scgui_profile_routes(const scgui_profile_t *p, bool input, scgui_route_t *out, int max);
bool scgui_profile_set_route(scgui_profile_t *p, const scgui_route_t *route);
/* a pair's gain written into the profile's keys, its route kept */
bool scgui_profile_set_gain(scgui_profile_t *p, bool input, const char *key, int gain);

/* the profiles in the profiles' directory, their names one per line, sorted; the count */
int scgui_profile_list(char *out, size_t size);
/* whether a name may be a profile's: letters, digits, '-', '_', '.', not first a '.' */
bool scgui_profile_name_ok(const char *name);

/* a whole file written through a temp file beside it */
bool scgui_write_file(const char *path, const void *data, size_t size);

}

#endif
