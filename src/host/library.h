/* The media library: the board, card, disk, disc and floppy images under the user's folders, found, known by their
 * contents and listed for a machine's media pages.
 *
 * One index for the process.  A thread of its own walks the roots (each folder six levels deep at most, hidden names
 * left out, each file once) and tells each new or changed file's kind cheaply, then opens those it could not count
 * and counts what they hold; it runs at the lowest priority the platform has, one file at a time, and pauses after
 * each file for three times as long as the file took.  What it learns is kept in a cache file
 * ($XDG_CACHE_HOME/scemu/library.json, else ~/.cache/scemu/library.json), read at the start so that the list is
 * whole before any scan; a file whose size and modification time are the cache's is never opened again.  Every
 * profile's file is read too: the files they name are entries wherever they are, each with the profiles naming it.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef HOST_LIBRARY_H
#define HOST_LIBRARY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "host/conf.h"
#include "host/machine.h"

/* the folders the index walks: the sample and sysex folders, the board, ROM, card and disk folders, a profile's two */
#define SCLIB_ROOTS (SCGUI_SAMPLE_DIRS + SCGUI_SYSEX_DIRS + 6)

struct syfs_image;

namespace scemu::host
{

/* what an entry is, and the page that lists it */
typedef enum sclib_kind
{
	SCLIB_NONE,
	SCLIB_BOARD,        /* an SR-JV80 or SRX board, or a PCM card: Expansions */
	SCLIB_DISK,         /* a hard disk's image: Hard disks */
	SCLIB_CD,           /* a CD-ROM's: Sample CDs */
	SCLIB_FLOPPY,       /* a floppy's: Floppies */
	SCLIB_SMARTMEDIA,   /* an XV's MEMORY card, its raw image or one kept thin in a VHD: Memory cards */
	SCLIB_RAM_CARD,     /* a JV's RAM card: Memory cards */
	SCLIB_SYSEX         /* a file of system exclusive messages a model's map reads: Sysex */
} sclib_kind_t;

typedef struct sclib sclib_t;

/* the index, its cache read (path NULL: the usual place; "" none kept), its thread started idle */
sclib_t *sclib_create(const char *cache_path);
void sclib_destroy(sclib_t *lib);

/* the folders the index walks: a pass starts when they change */
void sclib_set_roots(sclib_t *lib, const char *const *roots, int count);
/* the ROM sets' folder, whose files of a RAM card's size are the sets' ROMs, not cards */
void sclib_set_sets(sclib_t *lib, const char *dir);
/* the settings' sample and board folders, the ROM sets', the player's own cards and disks folders, the profile's
 * board folder and its own (p NULL: none) */
int sclib_roots_of(const scgui_settings_t *s, const scgui_profile_t *p, char roots[][1024], int max);
/* a pass, or one more after the one running */
void sclib_scan(sclib_t *lib);
/* until no pass runs or is asked for */
void sclib_wait(sclib_t *lib);

typedef struct sclib_state
{
	uint32_t generation;   /* moved on when the entries change, at most once a second while scanning */
	bool scanning;
	uint32_t done, total;  /* entries read of those found */
	int64_t read_at;       /* when the last pass ended, seconds since the epoch; 0 none yet */
	uint32_t opened;       /* files opened since the index was made */
} sclib_state_t;
void sclib_state(sclib_t *lib, sclib_state_t *out);

/* "library-state" (with the folders walked, "roots", and "formats" where images can be made formatted) and "library PAGE" (expansions, disks, cds, floppies, cards, sysex, profiles, software) for a model as JSON; `playing` the
 * profile whose own naming of a file is left out of its profiles.  An item's "size" is what its medium holds, which
 * is more than its file's bytes for a disk in a VHD or a card kept thin */
void sclib_put_state(sclib_t *lib, sctext_t *t);
void sclib_put_items(sclib_t *lib, sctext_t *t, const char *model, const char *page, const char *playing);
/* the Software page's items carry what each is: an S-700 series system disk its "system" (the system line's words
 * before its version), "version" and "for" (the models whose boot ROMs take it) */

/* An S-700 series system disk by its first sector: the boot ROMs' template ("S770 MR25A" after four zero bytes) and
 * a system's type byte at 0FH ('P' the S-760's, '0' or '1' the S-770's and S-750's), the system line at 20H read as its
 * name and the version after "Ver."; false for another disk */
typedef struct sclib_system
{
	char type;
	char name[40];
	char version[8];
} sclib_system_t;
bool sclib_system_disk(const uint8_t *sector, size_t n, sclib_system_t *out);
/* whether a model's boot ROM starts a system disk of that type */
bool sclib_system_takes(const char *model, char type);


/* a copy of an image made beside the original on a thread of its own, its progress in the state ("copying", then
 * "copy_error" where it failed); false with why where it cannot start */
bool sclib_copy(sclib_t *lib, const char *from, const char *to, char *err, size_t err_size);
/* a new image made on the same thread and taken into the index at once: format "disk" or "floppy" (blank, of bytes),
 * "card" (the model's blank card, or with bytes a blank SmartMedia card of that many megabytes), "cardfat" (a SmartMedia
 * card of bytes' megabytes formatted as an XV formats one, with the label), and formatted by synthfs "s760", "s770", "fat" (hard disks), "dos", "s760fd"
 * and "s770fd" (floppies) formatted, a hard disk or a DOS floppy with the volume's name in `label` (NULL or "" none:
 * 12 characters on a sampler's disk, a DOS name's 11 on a FAT volume); "making" in the state while it is made, then "made" (its path) or "copy_error";
 * false with why where it cannot start */
bool sclib_make(sclib_t *lib, const char *path, const char *format, uint64_t bytes, const char *model, const char *label, char *err,
                size_t err_size);

/* On the same thread, with the copy's progress and error: entry `index` of an image, as the contents pane numbers
 * them, written out as a file, "wav" (its wave as a WAV file) or "raw" (its own bytes).  Never over a file already
 * there; false with why where it cannot start */
bool sclib_export(sclib_t *lib, const char *image, long index, const char *as, const char *to, char *err, size_t err_size);

/* Entry `index` of an image, as the contents pane numbers them, as system exclusive messages: { "hex": "F041..." },
 * read at once (a megabyte of messages at most); index -1 a system exclusive file's own bytes, an .svd's or a memory's
 * every entry's; false with why where it has none */
bool sclib_put_syx(const char *image, long index, sctext_t *t, char *err, size_t err_size);

/* The running machine's battery memory as it is now (the CPU's order; taken over, NULL none), for the image
 * "memory:MODEL:FILE" of the file it is saved in: such an image is a profile's memory, read from that file unless it
 * is the one given here.  The Profiles page ("library profiles") lists the profiles whose memories are read */
void sclib_live_memory(const char *file, uint8_t *bytes, size_t size);

/* an image opened through synthfs (which reads a SmartMedia card's through its logical sectors); NULL with why */
typedef struct sclib_image sclib_image_t;
/* whether a model takes an audio disc's sound: the samplers with a digital input and the SD-90 */
bool sclib_takes_cdda(const char *model);
sclib_image_t *sclib_image_open(const char *path, char *err, size_t err_size);
::syfs_image *sclib_image_fs(sclib_image_t *im);
void sclib_image_close(sclib_image_t *im);

}

#endif
