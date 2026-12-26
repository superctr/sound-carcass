/* Finding a machine's ROM images, for every model the same way: by their contents (the CRC32 and the size of the dump),
 * so that neither file nor zip entry names matter.  The places looked at, in order: the directory given, the roms
 * folder beside scgui's settings, then ~/.mame/roms (on Windows also under the user's folder and Wine's home); in
 * each, every zip and every loose file of
 * a size some image has, one level of subdirectories deep.  Each place is scanned once and remembered until a file or
 * folder in it changes (its size or time), a file's CRC is read once however many places hold it, and a set
 * loaded before can be taken from where it was without the scan (roms_found_take).
 *
 * A file can stand in for one of a set's roles whatever its CRC, only its size checked: "cpu" (the CPU's own ROM),
 * "program", "wave1" and on (the set's own wave chips, in board order), "wave" (the whole wave set in one file: a
 * Sound Canvas's, an XV's, a Fantom's or an SD's descrambled and joined, a JV's chips end to end) and "tone" (the
 * SC-8850's tone flash); the role
 * "version" asks for a program ROM's version ("1.03") among those found, the newest otherwise.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef SCEMU_ROMS_H
#define SCEMU_ROMS_H

#include <stdbool.h>
#include <stddef.h>
#include "scemu/scemu.h"
#include "host/files.h"

namespace scemu::host
{

/* a set as found: the images as the library takes them, which the set owns */
typedef struct roms_found
{
	scemu_roms_t roms;
	void *owned[5 + SCEMU_WAVE_CHIPS];
	int owned_count;
	char version[16];        /* the program ROM's version, "" for one of the set's own */
} roms_found_t;

/* the model's set from `dir` and the usual places, `paths` standing in for roles (count of them); false with why */
bool roms_load(roms_found_t *out, const char *model, const char *dir, const scemu_rom_path_t *paths, int count,
               char *err, size_t err_size);
void roms_free(roms_found_t *r);
/* whether the set is all there; otherwise text says what is missing or the wrong size */
bool roms_status(const char *model, const char *dir, const scemu_rom_path_t *paths, int count, char *text, size_t size);
/* the program ROM alone, malloc'd, or NULL */
void *roms_program(const char *model, const char *dir, const scemu_rom_path_t *paths, int count, size_t *size);
/* the versions of the model's program ROM found, newest first, each once; returns how many fit */
int roms_versions(const char *model, const char *dir, char (*out)[16], int max);
/* the set's roles with the name each image has in MAME's set and its size */
int roms_roles(const char *model, scemu_rom_role_t *out, int max);
/* the roles whose image is in `dir` under its name in MAME's set, or the whole wave set's file name ("wave"), each as a
 * file standing in for the role; `store` holds the paths; returns how many fit */
int roms_in_dir(const char *model, const char *dir, scemu_rom_path_t *out, char (*store)[SCEMU_ROM_PATH_LEN], int max);
/* an image by its name in MAME's set, found by content in `dir` and the usual places, malloc'd, or NULL */
void *roms_named(const char *dir, const char *name, size_t *size);
/* whether the finder knows the model's set */
bool roms_model_known(const char *model);
/* forget what the places held and the sets remembered, so that the next call looks again */
void roms_rescan(void);
/* the files the places of `dir` hold read ahead, without holding the places: a later call for them finds every CRC
 * read, and keeps the places from another thread for no longer than their folders take to walk */
void roms_warm(const char *dir);

/* A set remembered, to start from without looking through the places.  Each load remembers the files it took the set
 * from; roms_found_text gives that for the model's set from `dir` as text to keep (lines; "" and 0 where there is none
 * or it does not fit), and roms_found_take takes such text back in a later run.  A set remembered is the one found, for
 * the status, the program ROM and the load, as long as its places have not been looked through (any call for another
 * set or directory does that), every file has the size and the time it had, and it is still the set asked for; else
 * the places are looked through as before.  The versions and roms_named always look through them. */
size_t roms_found_text(const char *model, const char *dir, char *text, size_t size);
void roms_found_take(const char *text);

}

#endif
