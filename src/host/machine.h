/* A profile's machine as a player holds it: made of the profile and loaded on a thread of its own while the window
 * stands (how far it is in its progress), its panel's keys on its clock, its power switch, its display for the
 * editor's glass and its memory for the editor's reads, and the editor's MIDI to and from it.  Who runs it gives the
 * clock: scgui from the sound card, a plugin from the host's process.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef HOST_MACHINE_H
#define HOST_MACHINE_H

#include <pthread.h>
#include "host/regions.h"
#include "host/atomic.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "scemu/scemu.h"
#include "host/files.h"
#include "host/conf.h"
#include "host/drive_sound.h"

/* a queue's bytes: more than the longest message an editor sends */
#define SCMACHINE_QUEUE (1 << 18)
#define SCMACHINE_PORTS 4               /* MIDI IN A to D, and the outputs the editor hears (editor/host.h's EDITOR_PORTS) */
#define SCMACHINE_TIMED 256
/* a card's time out of the slot when another goes in for it (scmachine_card_insert), the machine's: a second, as a hand
 * takes one card out and puts the next in, which every card detect sees (the JV-1080's polls at 30 Hz, the JV-880's every
 * 4 ms) */
#define SCMACHINE_CARD_OUT_MS 1000

namespace scemu::host
{

/* bytes from one thread to another, each side its own index */
typedef struct scmachine_queue
{
	uint8_t data[SCMACHINE_QUEUE];
	SCEMU_ATOMIC(size_t) head, tail;
} scmachine_queue_t;

/* all of the bytes, or where there is no room for them none and false */
bool scmachine_queue_put(scmachine_queue_t *q, const uint8_t *bytes, size_t n);
size_t scmachine_queue_take(scmachine_queue_t *q, uint8_t *out, size_t max);

/* whose message has gone into a MIDI IN of the machine's in part, the rest waiting for room there */
enum { SCMACHINE_FEED_NONE, SCMACHINE_FEED_EDITOR, SCMACHINE_FEED_LATE };

enum { SCMACHINE_NONE, SCMACHINE_LOADING, SCMACHINE_READY, SCMACHINE_FAILED };
enum { SCMACHINE_ON, SCMACHINE_OFF, SCMACHINE_BOOTING };

/* what the player adds: all optional */
typedef struct scmachine_hooks
{
	void *user;
	/* what the machine sends, on the thread that renders it (after the editor's queue has it) */
	void (*midi_out)(void *user, int port, const uint8_t *bytes, size_t count);
	/* before each stretch of `frames` rendered, the lock held: a song fed into the machine */
	void (*feed)(void *user, size_t frames);
	/* on the loading thread, the machine booted and set up, before it is ready */
	void (*loaded)(void *user);
	/* the power switch turned off, on the editor's thread */
	void (*power_off)(void *user);
	/* the load on its own thread ended, ready or failed (scmachine_start's), on that thread */
	void (*finished)(void *user);
	/* where the host's player goes into the machine (player.to an input pair), what the host auditions (LIBRARY's
	 * samples), heard at that pair: `frames` of it written to `pair` (24-bit words, interleaved) at `rate`, before
	 * each stretch, the lock held; false, and the pair untouched, while nothing sounds */
	bool (*audition)(void *user, int32_t *pair, size_t frames, uint32_t rate);
} scmachine_hooks_t;

/* What a player gives in place of the profile's files, each NULL for none, kept until the load ends: the whole machine
 * as a state, taken in place of the boot where it is the same model, ROM set and boards (the notes it held let go);
 * the battery SRAM in the CPU's order; the DATA card's image, or with card_wanted and none a blank card. */
typedef struct scmachine_given
{
	const uint8_t *state, *nvram, *card;
	size_t state_size, nvram_size, card_size;
	bool card_wanted;
} scmachine_given_t;

#define SCMACHINE_PART 1024          /* the most frames rendered at a time */

struct scmachine_player
{
	bool external, into_input, loop;
	int to;                      /* the input pair the player and the auditions go to; -1 the sound card */
	scemu_disk_t *disc;
	char path[1024];
	int state;
	uint64_t frame, rest;
};

struct scmachine_cd
{
	int16_t fifo[2 * 8192];
	size_t count;
	bool primed;
	uint64_t rest;               /* the place between two of the disc's frames a part ended at, 32 bits */
	int16_t part[2 * SCMACHINE_PART];
};

struct scmachine_glass_seen
{
	const scemu_t *m;
	bool ready, blink, clear;
	int pitch, width, height;
	uint32_t generation;
	scemu_lcd_t lcd;
};

struct scmachine_timed { uint64_t at; scemu_button_t button; bool down; };

struct scmachine_card_file { bool there; int64_t mtime, nsec; uint64_t size, ino; };

/* The settings a unit's battery memory keeps that its firmware reads as it starts (the samplers' Controller, the transmit
 * switch, the SDs' INST StartUp and the SD-90's Sample Rate): one changed is only wanted until the machine starts again,
 * by a restart or the power switch, which writes it into the memory; each the value wanted plus one, zero where none is */
#define SCMACHINE_WANTED 4
typedef struct scmachine_wanted
{
	int value[SCMACHINE_WANTED];
} scmachine_wanted_t;

typedef struct scmachine
{
	scemu_t *m;
	scmachine_given_t given;
	bool keeps_memory;               /* the player keeps the battery SRAM and the DATA card (a plugin's state): no files for them;
	                                  * a card the slot reads as a drive stays a file */
	bool from_state;                 /* the load took the given state */
	bool slow_boot;                  /* the firmware boots as it plays, heard and seen: no state taken, no fast boot
	                                  * and no factory reset after it */
	bool no_analog;                  /* the analog output stages left out whatever a profile says (scgui --no-analog) */
	SCEMU_ATOMIC(bool) settling;            /* a slow boot until the firmware settles (scemu_idle): the editor hears the
	                                  * machine is still loading, so it does not read what the boot has not laid yet */
	pthread_mutex_t lock;            /* the machine, between the thread rendering it and the editor's */
	scmachine_hooks_t hooks;
	const scgui_settings_t *settings;
	/* the profile the machine is, and what it is made of, placed */
	scgui_profile_t profile;
	char romdir[1024], nvram[1024], card[1024];
	char run[1024];                  /* the editor's run configuration */
	scgui_rom_file_t rom_files[SCGUI_ROLES];
	scemu_rom_path_t rom_paths[SCGUI_ROLES];
	int rom_path_count;
	scemu_disk_t *disks[SCEMU_DRIVES];
	char media_in[SCEMU_DRIVES][1024]; /* each drive's image as it is now, made whole; "" none */
	char board_paths[SCGUI_BOARDS][1024];
	scemu_board_file_t boards[SCGUI_BOARDS];
	int board_count;
	const char *option_without;      /* why the option the profile asks for is out (scemu_built_t), or NULL */
	uint32_t rate;                   /* the machine's, as its last render left it */
	/* the editor's messages to MIDI IN A to D, the machine's to the editor by its output (MIDI OUT, USB B to D), and
	 * what MIDI IN A to D got from elsewhere, for the editor to follow */
	scmachine_queue_t to_machine[SCMACHINE_PORTS];
	scmachine_queue_t from_machine[SCMACHINE_PORTS];
	scmachine_queue_t heard[SCMACHINE_PORTS];
	/* what else goes to MIDI IN A to D and found no room (scmachine_midi_hold), and whose message is under way */
	scmachine_queue_t late[SCMACHINE_PORTS];
	uint8_t feeding[SCMACHINE_PORTS];
	/* the load on its own thread, and how far it is */
	pthread_t loader;
	bool reset;
	SCEMU_ATOMIC(int) phase;                /* SCMACHINE_NONE ... */
	pthread_mutex_t progress_lock;
	char progress[1200];
	/* the power switch: off, the machine stands still and silent; on again, it is reset and boots on a thread of its
	 * own with the keys asked for held through the boot, and the keys timed after it follow on its clock */
	SCEMU_ATOMIC(int) power;                /* SCMACHINE_ON ... */
	/* a fast boot, on the loading thread or the power switch's: it holds the lock through the boot and gives it up to
	 * whoever waits to look at the display, every tenth of a second of the machine's time */
	SCEMU_ATOMIC(bool) booting;
	SCEMU_ATOMIC(int) lookers;
	/* the analog input's knobs by channel: a gain, the input stage's clip after it (0 none, else its level in the
	 * words the gain gives), and the last knob's gain; 1 << 16 as it comes; the words then held to in_hold (the A/D's
	 * 24 bits) */
	SCEMU_ATOMIC(int) in_gain[2], in_post[2];
	SCEMU_ATOMIC(int64_t) in_clip[2], in_hold[2];
	/* the pairs' gains as the profile has them, and a CD-ROM drive's sound in the main output; 1 << 16 as it comes */
	SCEMU_ATOMIC(int) out_gain[SCEMU_MAX_OUTPUTS], pair_gain[SCEMU_MAX_INPUTS], cd_gain;
	int32_t in_feed[SCEMU_MAX_INPUTS][2 * SCMACHINE_PART];   /* an input as its gain leaves it, a render's part at a time */
	/* The digital pair the player feeds (digital_pair, -1 none): player.to where that is a digital pair, and a SCSI
	 * sampler's DIGITAL IN where the player goes to the sound card.  A CD-ROM drive playing: its sound goes to the main
	 * output and to that pair (or the analog pair the player goes to), which is declared a signal at the disc's rate while a drive plays or is paused and at the
	 * machine's while the host feeds the pair or auditions into it (an audition with a disc in: the disc's rate, the
	 * audition summed with it).  What the drive played in one part is heard in the next, a few frames
	 * held back so that every part has its whole count: the drive gives a frame more or less than the machine ran. */
	int digital_pair;
	uint32_t digital_pairs;            /* the model's digital input pairs, a bit each */
	uint32_t digital_declared[SCEMU_MAX_INPUTS];   /* the signal each was last declared */
	bool digital_emphasis;
	/* the host's own CD player, on a machine with inputs and no SCSI bus (external): its disc (a cue sheet's, or a WAV
	 * file's one track), what it does (a scemu_cd_state_t) and the frame of the disc it is at, and whether it goes
	 * round its track; its sound goes where the profile's player_to says (player.to): a digital pair as the disc's
	 * words, an analog one (into_input) summed with what the host's input gives it at the CD player's gain, or the
	 * main output at that gain */
	struct scmachine_player player;
	struct scmachine_cd cd;
	/* the host's audition (hooks.audition) for a part: into the pair the player goes to, summed with what else it has */
	int32_t audition_part[2 * SCMACHINE_PART];
	pthread_t booter;
	bool booter_started;
	scemu_button_t boot_hold[16];
	int boot_hold_count;
	char boot_timeline[4096];
	scmachine_wanted_t wanted;      /* under the lock; dropped as the machine closes */
	/* keys on the machine's clock, at frames it has rendered (pos), in order */
	struct scmachine_timed timed[SCMACHINE_TIMED];
	int timed_count;
	uint64_t pos;
	/* every lamp lit at some point since the editor last asked, looked at every few milliseconds of the machine's, so
	 * that a flash shorter than the editor's poll (the Fantom's BEAT, 25 ms) is shown */
	uint32_t lamps_seen;
	/* the floppy drive's sounds, where the profile asks for them and the settings have MAME's samples */
	drive_sound_t drive_sound;
	/* what the glass's picture was drawn from, and its number, moved on whenever that changes */
	struct scmachine_glass_seen glass_seen;
	uint64_t glass_version;
	/* the card kept with its file while the machine runs, on a thread of its own: written when the machine has written
	 * to it and then let it be, and read again when another machine with the same file has written it */
	pthread_t card_keeper;
	bool card_keeper_on;
	SCEMU_ATOMIC(bool) card_stop;
	pthread_mutex_t card_lock;       /* held by the keeper at work and by the machine's closing */
	pthread_cond_t card_wake;        /* the keeper woken from its wait to stop */
	uint32_t card_saved, card_seen;  /* the card's count of writes when it was last saved or read, and at the last look */
	struct scmachine_card_file card_file;
	/* a card swapped for another while the machine plays: the slot left empty for SCMACHINE_CARD_OUT_MS of the machine's
	 * time, so that the firmware's card detect sees the first go, and the new one put in at frame card_back_at (a copy's
	 * image, or a drive's disk); under the lock */
	bool card_back;
	uint64_t card_back_at;
	void *card_back_image;
	size_t card_back_size;
	bool card_back_protect;
	scemu_disk_t *card_back_disk;
	/* what a test listens to ("listen"): the main pair summed to one channel as it is rendered, listen_want frames of it
	 * at listen_rate into listen_buf; listen_unheard where the machine ran meanwhile without the main pair rendered;
	 * once whole, what it found (listen_done: its peak and fundamental) in place of the buffer; under the lock */
	float *listen_buf;
	int listen_pair;                 /* the input pair listened to ("listen SECONDS input KEY"), -1 the main pair */
	size_t listen_want, listen_have;
	uint32_t listen_rate;
	bool listen_unheard, listen_done;
	float listen_peak;
	double listen_f0;
	/* a graphic display's frame as "display" last read it */
	uint8_t *display_frame;
} scmachine_t;

void scmachine_init(scmachine_t *mc, const scgui_settings_t *settings, const scmachine_hooks_t *hooks);
void scmachine_free(scmachine_t *mc);
void scmachine_progress(scmachine_t *mc, const char *format, ...);
bool scmachine_ready(scmachine_t *mc);

/* what mc->profile names, placed: the ROM set's directory, the boards' files, the memory's and the card's, and the
 * editor's run configuration; nothing loaded.  False with why. */
bool scmachine_plan(scmachine_t *mc, char *err, size_t err_size);
/* the machine made of the plan, its boards and memory loaded and booted (a factory reset first with `reset`, or when its
 * memory is blank), on this thread; open is the plan and the load, the machine ready */
bool scmachine_load(scmachine_t *mc, bool reset, char *err, size_t err_size);
bool scmachine_open(scmachine_t *mc, bool reset, char *err, size_t err_size);
/* the load on a thread of its own: SCMACHINE_READY, or SCMACHINE_FAILED with the reason as the progress; joined */
void scmachine_start(scmachine_t *mc, bool reset);
void scmachine_join(scmachine_t *mc);
/* its battery SRAM and its card kept where the profile keeps them; the machine closed, those kept first */
void scmachine_save(scmachine_t *mc);
/* its card alone kept, where it is not write protected and is a copy (a card that is a drive is written as it goes) */
void scmachine_save_card(scmachine_t *mc);
/* The card in the slot changed to the file at path ("" none): a SmartMedia a drive, read and written in its file;
 * another a copy kept in memory, the card it replaces saved first; a blank card where there is no file.  A card put in
 * where one is already, the machine playing, goes in SCMACHINE_CARD_OUT_MS of its time after the other comes out.
 * With the machine's lock held; NULL, or why not. */
const char *scmachine_card_insert(scmachine_t *mc, const char *path, bool write_protected);
/* the card and its file taken as alike from here: after the machine is given a card, the lock held */
void scmachine_card_kept(scmachine_t *mc);
void scmachine_close(scmachine_t *mc);
/* the running machine's whole state, its battery SRAM (the CPU's order) and its DATA card, malloc'd, the lock taken;
 * NULL where it has none or is not running (and no card where the card is a drive) */
uint8_t *scmachine_state(scmachine_t *mc, size_t *size);
uint8_t *scmachine_nvram(scmachine_t *mc, size_t *size);
uint8_t *scmachine_card(scmachine_t *mc, size_t *size);

/* the lock held: the editor's messages into the machine; then `frames` rendered, its output pairs into outs (NULL a
 * pair not wanted) and its input pairs from ins, the timed keys pressed and let go on the frame they are due */
void scmachine_take_editor(scmachine_t *mc);
/* The lock held: MIDI from elsewhere to a MIDI IN, `offset` frames from now.  scmachine_midi_write is scemu_midi_write
 * that keeps out of the middle of a long message of the editor's: false, nothing taken, for the sender to come again.
 * scmachine_midi_hold is for a sender that cannot: what finds no room goes in order as there is some. */
bool scmachine_midi_write(scmachine_t *mc, int port, const uint8_t *bytes, size_t count, uint32_t offset);
bool scmachine_midi_hold(scmachine_t *mc, int port, const uint8_t *bytes, size_t count, uint32_t offset);
/* The CD-ROM drive a transport acts on: the SCSI ID of one playing or paused, else -2 - ID of the first with an
 * audio disc in it, and -1 where there is none.  With the machine's lock held. */
int scmachine_cd_drive(scmachine_t *mc);
/* a word of the analog input pair's channel as its gain and the input's knobs leave it for the machine */
int32_t scmachine_input_word(scmachine_t *mc, int channel, int32_t word);
/* the pairs' gains taken from the profile again, after one was changed */
void scmachine_gains(scmachine_t *mc);
/* the key of the input pair a model's host player and auditions go to unless its profile says (player_to), or "card",
 * the sound card */
const char *scmachine_player_to_default(const char *model);
void scmachine_render(scmachine_t *mc, int32_t *const outs_at[SCEMU_MAX_OUTPUTS],
                      const int32_t *const ins_at[SCEMU_MAX_INPUTS], size_t frames);
/* switched off or booting: the editor's messages dropped */
void scmachine_drop_editor(scmachine_t *mc);

/* the editor's operations on the machine (editor/host.h's editor_host_ops_t) */
bool scmachine_midi_send(scmachine_t *mc, int port, const uint8_t *bytes, size_t count);
/* the machine's memory (scemu_read's: space 0 the CPU's, 1 the wave space), or SCMACHINE_SPACE_CARD the memory card's
 * bytes as its image holds them (zero past its end, or with none in the slot) */
#define SCMACHINE_SPACE_CARD 2
void scmachine_read(scmachine_t *mc, int space, uint32_t address, uint8_t *buffer, size_t count, int width);
/* the machine's memory by name (host/regions.h): `count` bytes of its region `name` from `offset` on; how many were
 * read, and in *held the region as the machine holds it: nothing read and a size of 0 where it has no such region, its
 * memory is not as the region expects, or it is not running */
size_t scmachine_region(scmachine_t *mc, const char *name, uint32_t offset, uint8_t *buffer, size_t count,
                        scemu::host::scemu_region_t *held);
/* a number the machine holds, by name (host/regions.h); false where it holds none or is not running */
bool scmachine_number(scmachine_t *mc, const char *name, int *value);
bool scmachine_glass(scmachine_t *mc, int pitch, bool clear, uint64_t *version, uint8_t *rgba, int *width, int *height);
bool scmachine_video(scmachine_t *mc, int output, uint32_t *generation, uint8_t *rgba, size_t size, int *width, int *height);
/* The MACHINE page's requests about the machine itself: "progress", "key NAME 1|0", "timeline", "dial N", "knob K N",
 * "lamps", "mode", "power [0|1]", "combos" and "player-to [KEY]" (where the host's player and the auditions go:
 * machine.c's player_to_request; "player-to-of MODEL" where a model's go unless its profile says), as
 * scgui.c's op_machine tells them, "video", "pointer OUTPUT X Y", "mouse DX DY BUTTONS", "remote NAME 1|0" and "remote-dial N" (a sampler's CRT, its pointer, its mouse and its RC-100: machine.c's
 * ext_request), "disk-new MB PATH" (a blank
 * disk image made, scemu_disk_create), "state-save PATH" and "state-load PATH" (the whole machine to a file with its
 * profile and media after it, host/states.h, and back from one of the same model; a state that will not load, or was
 * saved with a disc the machine does not have, leaves the machine as it was), "states" (the model's states in the
 * states' folder), "state-check PATH" (what a load would refuse or warn of, the disks hashed), "state-delete PATH" and
 * "state-rename PATH\nNAME"; "display" (the display as text: { kind: "character", lines: [two] }, or a graphic one's
 * { kind: "graphic", width, height, generation, hash }), "listen SECONDS" (the main pair from now on heard for so long,
 * at most 20 s; "listen SECONDS input KEY" an input pair, what it is given as its gains leave it) and "listen" ({ state: "listening" | "done" | "none", seconds, peak (dBFS, the louder channel's
 * sum's), f0 (Hz, the fundamental of the loudest stretch, 0 where none is found), rate (Hz, the frames' rate) }); NULL for
 * any other. */
char *scmachine_request(scmachine_t *mc, const char *request);
/* "folder-show PATH": the folder opened in the desktop's file browser (files.h's scemu_open_folder); without a path
 * { can: true }, where this host opens one.  NULL for another request */
char *scmachine_folder_request(const char *request);

/* the model's port groups as a song's port events name them; the SD-80 and SD-90; a Sound Canvas */
int scmachine_groups(const char *model);
bool scmachine_studio_canvas(const char *model);
bool scmachine_sound_canvas(const char *model);
/* The analog output stage (scemu_set_analog) as a profile has it: on unless its analog key says no, at the variant it
 * names, the model's first without a name or with one the model has not.  scmachine_analog gives that, false with
 * *variant 0 on a model with no stage or with the stage forced off; scmachine_take_analog gives it to the machine,
 * the machine's lock held or before it plays; scmachine_put_analog writes what the editor is told, { "analog": null }
 * without a stage, else { "analog": { "on", "variant", "variants": [names], "forced_off" } } with on the profile's */
bool scmachine_analog(const char *model, const scgui_profile_t *p, bool forced_off, int *variant);
void scmachine_take_analog(scmachine_t *mc);
/* the instrument map by its word ("native", "sc55" ...) */
scemu_map_t scmachine_map_named(const char *word);

/* answers built up: text, a JSON string, and { ok } or { error } */
typedef struct sctext
{
	char *s;
	size_t n, cap;
} sctext_t;

void sctext_put(sctext_t *t, const char *format, ...);
void sctext_str(sctext_t *t, const char *s);
char *sctext_answer(const char *ok_or_error);
/* a profile's keys as JSON, whole with its name and file and its boards' files made whole and known; the settings' ROM
 * sets (as written, made whole, and the sets they name: with `look` whether each is found, which looks through the
 * ROM folders, else looked false and each set's found null); the board and PCM card images under a folder, `depth` levels
 * deep, known by their contents (`first` whether none is written yet) */
void scmachine_put_profile(sctext_t *t, const scgui_profile_t *p, bool whole);
/* whether a profile as written (`now`) asks for another machine than the one `running` was made of: its keys as
 * scmachine_put_profile has them differ, the reset, the map, the port's device and where the player goes (taken at
 * once) aside */
bool scmachine_profile_changed(const scgui_profile_t *running, const scgui_profile_t *now);
/* the requests of the settings wanted for the next start (scmachine_wanted_t), on machine m: "controller [N]" the
 * sampler's Controller ({ controller, wanted }, the unit's and the one wanted, null where none), "unit-setting KEY [N]"
 * ({ value, wanted }, scemu_unit_setting's keys), "wanted" every one wanted ({ wanted: { KEY: N } }) and "wanted drop"
 * none; a value the unit holds already drops the one wanted.  NULL for another request.  The caller holds m. */
char *scmachine_wanted_request(scmachine_wanted_t *w, scemu_t *m, const char *request);
/* the settings wanted written into m's battery memory, none wanted after: whether any was */
bool scmachine_wanted_write(scmachine_wanted_t *w, scemu_t *m);
/* the settings wanted written into the running machine's memory, for the restart about to make it again */
void scmachine_apply_wanted(scmachine_t *mc);
void scmachine_put_analog(sctext_t *t, const char *model, const scgui_profile_t *p, bool forced_off);
void scmachine_put_romsets(sctext_t *t, const scgui_settings_t *s, bool look);
/* the board and PCM card images under a folder, `depth` levels deep (MAME's roland_srjv80/SET/FILE among them, at 3),
 * known by their contents, the reissues left out; then those under ~/.mame/roms */
void scmachine_find_boards(sctext_t *t, const char *dir, int depth, bool *first);
/* a board image of the same kind, header name and number as `want` under a folder, `depth` levels deep, else under
 * ~/.mame/roms: its path */
bool scmachine_find_board(const char *dir, int depth, const scemu_board_info_t *want, char *out, size_t size);
/* what the board in socket `socket` (0-3 the SR-JV80 sockets A-D, 4-7 the SRX sockets E-H) lists, as synthfs reads
 * it, JSON, malloc'd, or NULL where no board of `boards` is in it: { waves: [names], number, short, banks: [{ tag, name,
 * kind: "patch" | "rhythm", select (MSB * 128 + LSB, where the bank has one), names: [...], categories: [...] (where
 * its patches have them) }] }, the waves and each bank's sounds in their order on the board */
char *scmachine_board_contents(const scemu_board_file_t *boards, int count, int socket);

}

#endif
