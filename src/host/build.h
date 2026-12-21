/* A machine made of its parts, the same way for every front end: its ROM set, the boards in its sockets, its cards,
 * its SIMMs, its drives' media, its battery memory and its computer switch, then started from a state or booted.  The
 * caller places every path first; scgui fills this from a profile, scemu-cli from its options.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef SCEMU_BUILD_H
#define SCEMU_BUILD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "scemu/scemu.h"
#include "host/files.h"

namespace scemu::host
{

/* after a boot: a factory reset when the memory came up blank and none was given, always, or never */
typedef enum scemu_build_factory { SCEMU_FACTORY_BLANK, SCEMU_FACTORY_ALWAYS, SCEMU_FACTORY_NEVER } scemu_build_factory_t;

/* the SIMM slots a profile names: the XV-5080's A and B, the SP-700's SIM-8 sockets A to C */
#define SCEMU_BUILD_SIMM_SLOTS 3

typedef struct scemu_build
{
	const char *model;
	/* the ROM set, found in this directory and the usual places, files of one's own standing in for roles */
	const char *romdir;
	const scemu_rom_path_t *rom_paths;
	int rom_path_count;
	scemu_config_t config;
	const scemu_board_file_t *boards;
	int board_count;
	const char *pcm_card;             /* NULL or "" for none */
	/* the DATA card: an image given; else a file, a blank card where it is not there yet (a SmartMedia
	 * then a drive, read in its file and written there where disks are writable); else with card_wanted a blank card */
	const void *card;
	size_t card_size;
	const char *card_file;
	bool card_wanted, card_protect;
	bool card_writable;               /* a card that is a drive written back, as disks_writable has it for every drive */
	unsigned simm[SCEMU_BUILD_SIMM_SLOTS];  /* MB, 0 for none */
	const scemu_medium_file_t *media;  /* the drives' media: SCSI units and floppies */
	int media_count;
	unsigned cd_speed;                /* 0: the drive's own */
	bool disks_writable;              /* a hard disk's or a floppy's image written back */
	const char *system_disk;          /* the S-760's system disk for an instant boot; NULL or "" for none */
	bool option_board;                /* the model's option board fitted (the S-760's OP-760-1) */
	const char *ext_port;             /* what the port for a mouse or a remote holds, by name (host/keys.c: "none",
	                                   * "mouse", "rc100", "rc100+mouse"); NULL or "" for the model's own, the mouse */
	/* the battery memory: an image given (the CPU's order), else a file where it is there (MAME's order with
	 * nvram_mame) */
	const void *nvram;
	size_t nvram_size;
	const char *nvram_file;
	bool nvram_mame;
	/* the computer switch, SCEMU_COMPUTER_*; -1 for the model's own: USB on the SC-8850 and the SC-8820, on an SD's
	 * USB with usb, MIDI elsewhere */
	int computer;
	bool usb;                         /* a computer on the USB port: an SD's switch */
	bool reset;                       /* the memory cleared before the boot, and a factory reset after it */
	scemu_build_factory_t factory;
	const void *state;                /* the whole machine, taken in place of the boot where it fits */
	size_t state_size;
	/* how far it is, each step as it starts; NULL for none */
	void (*progress)(void *user, const char *text);
	void *user;
} scemu_build_t;

/* what was made, for the caller to keep */
typedef struct scemu_built
{
	scemu_disk_t *disks[SCEMU_DRIVES];          /* the drives' media by drive, the caller's to close */
	bool memory_given;                          /* the battery memory came from the image or the file */
	bool from_state;                            /* the start took the state */
	bool factory;                               /* the start ran a factory reset */
	const char *option_without;                 /* why the option asked for is out, where the machine goes without it as
	                                             * it comes (option_board_out), else NULL */
	uint64_t boot_frames;
} scemu_built_t;

/* the machine with its parts in, not started; NULL with why (the media opened so far are closed) */
scemu_t *scemu_build_open(const scemu_build_t *b, scemu_built_t *built, char *err, size_t err_size);
/* the machine from the state where one was given and fits, else booted and factory reset as asked; false where the
 * factory reset did not complete */
bool scemu_build_start(scemu_t *m, const scemu_build_t *b, scemu_built_t *built);
void scemu_build_close_disks(scemu_built_t *built);

}

#endif
