/* scemu's front ends' files: a machine's ROM set from a directory, a board's image, the editor's configuration.
 * Not the library's: the library takes images, never paths. */
#ifndef SCEMU_FILES_H
#define SCEMU_FILES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/stat.h>
#include "scemu/scemu.h"

namespace scemu::host
{

/* a whole file, malloc'd (one byte more, zero), or NULL */
void *scemu_file_load(const char *path, size_t *size);

/* which file or folder a path names, the same by any spelling or link; `st` is the path's stat */
typedef struct scemu_file_id
{
	uint64_t dev, ino;
} scemu_file_id_t;
scemu_file_id_t scemu_file_id(const char *path, const struct stat *st);
/* whether two paths name one file or folder that is there */
bool scemu_same_file(const char *a, const char *b);

/* a model's own name ("XV-3080") by its set's (xv3080), the set's name where the library knows no such model */
const char *scemu_model_title(const char *model);

/* A set's files by their roles: "cpu" (the CPU's internal ROM), "program", "even" and "odd" (a program ROM's two
 * EPROMs, interleaved in the host: the M1R's and the 01R/W's), "wave1" and on, "tone" (the SC-8850's tone flash), each
 * with its name in MAME's set and its size.  The roles' strings are the library's. */
typedef struct scemu_rom_role
{
	const char *role, *name;
	size_t size;
} scemu_rom_role_t;
int scemu_rom_roles(const char *model, scemu_rom_role_t *out, int max);
/* a file standing in for a role's whatever its CRC (host/roms.h: "cpu", "program", "even" and "odd", "wave1" and on,
 * "wave" the whole wave set, "tone"); the role "version" the program ROM's version wanted ("1.03") among those found, its path
 * the version */
typedef struct scemu_rom_path
{
	const char *role, *path;
} scemu_rom_path_t;
/* the files in `dir` named as the model's images are in MAME's set, or as its whole wave set's file, each standing
 * in for its role; `store` holds the paths; returns how many fit */
#define SCEMU_ROM_PATH_LEN 1024
int scemu_rom_paths_in(const char *model, const char *dir, scemu_rom_path_t *out, char (*store)[SCEMU_ROM_PATH_LEN],
                       int max);
/* the versions of the model's program ROM found, newest first, each once */
int scemu_program_versions(const char *model, const char *dir, char (*out)[16], int max);
/* the status, the fixes and the machine of a set found by content in a directory and the usual places
 * (host/roms.h), any of its files from a path of its own instead (count of them) */
bool scemu_files_status(const char *model, const char *dir, const scemu_rom_path_t *paths, int count, char *text,
                        size_t size);
uint32_t scemu_files_fixes_known(const char *model, const char *dir, const scemu_rom_path_t *paths, int count);
scemu_t *scemu_open_files(const char *model, const char *dir, const scemu_rom_path_t *paths, int count,
                          const scemu_config_t *config, char *err, size_t err_size);

/* the machine of a model from its ROM set, found by content in a directory and the usual places, or NULL with why */
scemu_t *scemu_open_dir(const char *model, const char *dir, const scemu_config_t *config, char *err, size_t err_size);

/* a board in a socket: "srjv80:A=path", "srx:E=path" */
typedef struct scemu_board_file
{
	scemu_slot_kind_t kind;
	int slot;
	const char *path;
} scemu_board_file_t;
bool scemu_board_parse(const char *spec, scemu_board_file_t *board);

/* A board image known by its contents, as synthfs tells them.  A PCM card is known as one by its size or its name; a
 * machine's internal wave ROMs are not boards.  name is the one the header gives, number an SRX board's own; Roland's
 * boards as sold (not their later reissues) also have their label ("SR-JV80-08") and mostly their title ("Keyboards
 * of the 60s and 70s"), else "".  card is the board's set as MAME names it, from its label ("srjv8008"), or for
 * another board one made from its number: an SR-JV80's that its name starts with ("srjv8042"), an SO-PCM1 card's
 * likewise ("sopcm108"), an SRX's own ("srx42"); else "".  An SO-JD80 card, the JD-800's, is a PCM card labelled
 * "SO-JD80-04" where its name is its number and "SO-JD80" where it is not. */
typedef struct scemu_board_info
{
	scemu_slot_kind_t kind;
	char name[17];
	char card[16];
	unsigned number;                 /* an SRX board's number: 1-12 the boards, from 0x1f Roland's plugin sets */
	bool reissue;                    /* one of Roland's plugin sets of a board, without its patches: not to be listed */
	char label[16], title[48];
} scemu_board_info_t;
bool scemu_board_identify_file(const char *path, scemu_board_info_t *info);
/* whether a file may be a board by its name and size, without opening it: Roland's come in a few sizes, Korg's PCM cards
 * in any, in .bin, .rom and .m1 files */
bool scemu_board_candidate(const char *path, uint64_t size);
/* a candidate opened: whether it is one, a Roland's of Roland's sizes alone */
bool scemu_board_of_candidate(const char *path, uint64_t size, scemu_board_info_t *info);
/* whether the model's slot is for the board by its label: Korg's cards are each series' own (the M1's the Wavestation
 * A/D's too, the 01/W's the SR's), a JD-800's the JD-990's */
bool scemu_board_fits(const char *model, const char *label);

/* the editor's run configuration (run/config.json, as run.py writes it): the model, its one MIDI port each way, and
 * each socket's board by its set's name (scemu_board_identify's card), else by its directory's, and its own name */
void scemu_editor_config(const char *model, const scemu_board_file_t *boards, int count, char *out, size_t size);

/* A memory card's image from its file: a raw image as it lies, or a card kept in a VHD (synthfs's, which leaves out
 * the pages still erased) made whole; malloc'd, or NULL */
void *scemu_card_load(const char *path, size_t *size);
/* a SmartMedia card of mb megabytes made, malloc'd: blank, every page erased (2 to 128 MB), or formatted as an XV
 * formats one, a FAT volume with the label (NULL or "" none) and the directory ROLAND (8 to 128 MB); NULL with why */
void *scemu_smartmedia_make(unsigned mb, bool formatted, const char *label, size_t *size, char *err, size_t err_size);
/* a card's image kept in a file, written whole: a SmartMedia card's in a VHD, any other (a JV's RAM card) raw; false
 * where it cannot be written */
bool scemu_card_save(const char *path, const void *image, size_t size);
/* the kind of medium the model's card slot takes as drive SCEMU_DRIVE_CARD, a card read and written in its file (a
 * SmartMedia a SMARTMEDIA); NONE where the card is kept in memory (a JV's RAM card) or there is no slot */
scemu_medium_kind_t scemu_card_drive_kind(const char *model);
/* the card in a file as the medium for the model's slot, as scemu_disk_open opens a disk; a blank card of the model's
 * kind is written there first where there is no file.  NULL with why in err. */
scemu_disk_t *scemu_card_open(const char *model, const char *path, bool writable, char *err, size_t err_size);

/* A drive's medium from an image file, read and written where it lies: a CD-ROM's .iso of 2048-byte blocks or its
 * .cue sheet (the disc's tracks out of the files the sheet names, its audio tracks for the drive to play), a
 * disk's raw image of 512-byte ones or a VHD, a SmartMedia's bytes (MAME's card image) raw or in a VHD, a floppy's of 512-byte sectors in one of the sizes a floppy drive takes; written
 * back only when writable (never a CD-ROM, nor a floppy's .out, the system disks' images, which stay as dumped).  NULL with why in err. */
scemu_disk_t *scemu_disk_open(const char *path, scemu_medium_kind_t kind, bool writable, char *err, size_t err_size);
/* A WAV file's frames as a pair of 24-bit words: 8-, 16-, 24- or 32-bit PCM or 32-bit float, its first two channels
 * (a mono file's one on both), and its rate; malloc'd, NULL with why.  As a CD-ROM's medium (scemu_disk_open) a WAV
 * file is a disc of one audio track, its sound at 44.1 kHz in 16 bits. */
int32_t *scemu_wav_load(const char *path, uint32_t *rate, size_t *frames, char *why, size_t why_size);
void scemu_disk_close(scemu_disk_t *disk);
/* a new blank disk image of mb megabytes, all zeros, for the machine to format; never over a file already there */
bool scemu_disk_create(const char *path, unsigned mb, char *err, size_t err_size);
/* a blank floppy image, all zeros, 720 KB (a 2DD disk) or 1440 KB (2HD), for a machine to format; false with why in
 * err, and nothing written over a file already there */
bool scemu_floppy_create(const char *path, unsigned kb, char *err, size_t err_size);

/* A drive's medium by its spec: a SCSI unit "4=PATH" (a CD-ROM for a .iso, .cdr or .cue, a disk otherwise), "4=cd:PATH",
 * "4=hd:PATH", a removable disk drive "4=mo:PATH" (magneto-optical) or "4=syquest:PATH", "4=cd", "4=mo" or "4=syquest"
 * for an empty drive; a floppy "fd=PATH" (the first drive) or "fd1=PATH".  drive as scemu.h
 * numbers them. */
typedef struct scemu_medium_file
{
	int drive;
	scemu_medium_kind_t kind;
	const char *path;
} scemu_medium_file_t;
bool scemu_medium_parse(const char *spec, scemu_medium_file_t *unit);

/* The desktop's file manager opened on a folder (xdg-open, the Finder's open, the Explorer), or on the folder a file is
 * in; false where it cannot be started.  The environment's SCEMU_OPEN_FOLDER names a program run with the folder in
 * its place (tests: one that writes down what it is given). */
bool scemu_open_folder(const char *dir);
void scemu_show_folder(const char *path);

/* A name taken from a file, an image, a performance, a sample or typed, made one entry of a folder before it becomes
 * part of a path: '/', '\\', control characters and what a file name cannot hold (: * ? " < > |) replaced by '_', a
 * leading '.' too, blanks at its end dropped, at most SCEMU_NAME_MAX bytes (a character not cut); `none` where nothing
 * is left. */
#define SCEMU_NAME_MAX 200
void scemu_safe_name(const char *name, const char *none, char *out, size_t size);

}

#endif
