/* A machine made of its parts (host/build.h).
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "host/build.h"
#include "host/keys.h"

namespace scemu::host
{

static void say(const scemu_build_t *b, const char *format, ...)
{
	if (!b->progress)
		return;
	char text[600];
	va_list ap;
	va_start(ap, format);
	vsnprintf(text, sizeof(text), format, ap);
	va_end(ap);
	b->progress(b->user, text);
}

static bool exists(const char *path)
{
	struct stat st;
	return path && path[0] && stat(path, &st) == 0;
}

/* a file with something in it: an empty one is as none */
static bool filled(const char *path)
{
	struct stat st;
	return path && path[0] && stat(path, &st) == 0 && st.st_size > 0;
}

/* an image from a file into a socket, the PCM card's or a board's */
static bool set_board_file(scemu_t *m, scemu_slot_kind_t kind, int slot, const char *path, char *err, size_t err_size)
{
	size_t size;
	void *image = scemu_file_load(path, &size);
	const bool ok = image && scemu_set_board(m, kind, slot, image, size);
	free(image);
	if (!ok)
		snprintf(err, err_size, "%s: %s", path, image ? scemu_error(m) : "cannot read");
	return ok;
}

void scemu_build_close_disks(scemu_built_t *built)
{
	for (int drive = 0; drive < SCEMU_DRIVES; drive++)
	{
		scemu_disk_close(built->disks[drive]);
		built->disks[drive] = NULL;
	}
}

static scemu_t *fail(scemu_t *m, scemu_built_t *built)
{
	scemu_destroy(m);
	scemu_build_close_disks(built);
	return NULL;
}

static bool plug(scemu_t *m, const scemu_build_t *b)
{
	if (!b->ext_port || !b->ext_port[0])
		return true;
	const int device = scemu_ext_port_named(b->ext_port);
	return device >= 0 && scemu_set_ext_port(m, (scemu_ext_port_t)device);
}

scemu_t *scemu_build_open(const scemu_build_t *b, scemu_built_t *built, char *err, size_t err_size)
{
	memset(built, 0, sizeof(*built));
	say(b, "Loading the %s's ROMs…", scemu_model_title(b->model));
	scemu_t *m = scemu_open_files(b->model, b->romdir, b->rom_paths, b->rom_path_count, &b->config, err, err_size);
	if (!m)
		return NULL;
	for (int n = 0; n < b->board_count; n++)
	{
		const scemu_board_file_t *f = &b->boards[n];
		scemu_board_info_t info;
		const char *base = strrchr(f->path, '/');
		const char *socket = f->kind == SCEMU_SLOT_SRJV80 ? "ABCD" : "EFGH";
		say(b, "Loading %s in slot %c (%d of %d)…", scemu_board_identify_file(f->path, &info) && info.label[0] ? info.label
		    : base ? base + 1 : f->path, socket[f->slot], n + 1, b->board_count);
		if (!set_board_file(m, f->kind, f->slot, f->path, err, err_size))
			return fail(m, built);
	}
	if (b->pcm_card && b->pcm_card[0] && !set_board_file(m, SCEMU_SLOT_PCM, 0, b->pcm_card, err, err_size))
		return fail(m, built);
	if (b->card)
	{
		if (!scemu_set_data_card(m, b->card, b->card_size, b->card_protect))
		{
			snprintf(err, err_size, "the DATA card: %s", scemu_error(m));
			return fail(m, built);
		}
	}
	else if (b->card_file && b->card_file[0] && scemu_card_drive_kind(b->model) != SCEMU_MEDIUM_NONE)
	{
		/* a SmartMedia is a drive, read and written in its file as a disk is */
		say(b, "Opening the card: %s…", b->card_file);
		char why[1100];
		scemu_disk_t *disk = scemu_card_open(b->model, b->card_file, b->disks_writable || b->card_writable, why, sizeof(why));
		if (!disk || !scemu_set_medium(m, SCEMU_DRIVE_CARD, scemu_card_drive_kind(b->model), disk))
		{
			snprintf(err, err_size, "the DATA card: %s", disk ? scemu_error(m) : why);
			scemu_disk_close(disk);
			return fail(m, built);
		}
		built->disks[SCEMU_DRIVE_CARD] = disk;
		scemu_set_data_card_protect(m, b->card_protect);
	}
	else if ((b->card_file && b->card_file[0]) || b->card_wanted)
	{
		/* a card file not there yet is a blank card of the model's own kind */
		size_t size = 0;
		void *image = exists(b->card_file) ? scemu_card_load(b->card_file, &size) : scemu_data_card_blank(b->model, &size);
		const bool ok = image && scemu_set_data_card(m, image, size, b->card_protect);
		free(image);
		if (!ok)
		{
			snprintf(err, err_size, "%s: %s", b->card_file && b->card_file[0] ? b->card_file : "the DATA card",
			         image ? scemu_error(m) : "cannot read");
			return fail(m, built);
		}
	}
	if (b->option_board && !scemu_set_option_board(m, true))
	{
		const scemu_model_info_t *info = scemu_model_info(b->model);
		built->option_without = info && info->sockets.option_board_out ? scemu_error(m) : NULL;
	}
	if (b->option_board && !scemu_option_board(m) && !built->option_without)
	{
		snprintf(err, err_size, "the option board: %s", scemu_error(m));
		return fail(m, built);
	}
	if (!plug(m, b))
	{
		snprintf(err, err_size, "the port %s: %s", b->ext_port,
		         scemu_ext_port_named(b->ext_port) < 0 ? "takes none, mouse, rc100 or rc100+mouse" : scemu_error(m));
		return fail(m, built);
	}
	for (int slot = 0; slot < SCEMU_BUILD_SIMM_SLOTS; slot++)
		if (b->simm[slot] && !scemu_set_simm(m, slot, b->simm[slot]))
		{
			snprintf(err, err_size, "SIMM %c: %s", 'A' + slot, scemu_error(m));
			return fail(m, built);
		}
	for (int n = 0; n < b->media_count; n++)
	{
		const scemu_medium_file_t *u = &b->media[n];
		if (u->drive < 0 || u->drive >= SCEMU_DRIVES)
			continue;
		char name[16];
		if (u->kind == SCEMU_MEDIUM_FLOPPY)
			snprintf(name, sizeof(name), "Floppy %d", u->drive - SCEMU_DRIVE_FLOPPY(0) + 1);
		else
			snprintf(name, sizeof(name), "SCSI %d", u->drive);
		if (u->path)
		{
			say(b, "Opening %s: %s…", name, u->path);
			scemu_disk_close(built->disks[u->drive]);
			const bool writable = b->disks_writable && u->kind != SCEMU_MEDIUM_CDROM;
			if (!(built->disks[u->drive] = scemu_disk_open(u->path, u->kind, writable, err, err_size)))
				return fail(m, built);
		}
		if (!scemu_set_medium(m, u->drive, u->kind, built->disks[u->drive]))
		{
			snprintf(err, err_size, "%s: %s", name, scemu_error(m));
			return fail(m, built);
		}
		if (b->cd_speed && u->kind == SCEMU_MEDIUM_CDROM)
			scemu_set_cd_speed(m, u->drive, b->cd_speed);
	}
	if (b->system_disk && b->system_disk[0])
	{
		say(b, "Reading the system disk: %s…", b->system_disk);
		size_t size = 0;
		void *image = scemu_file_load(b->system_disk, &size);
		const bool ok = image && scemu_set_system_disk(m, image, size);
		free(image);
		if (!ok)
		{
			snprintf(err, err_size, "%s: %s", b->system_disk, image ? scemu_error(m) : "cannot read");
			return fail(m, built);
		}
	}
	if (b->nvram && !b->reset)
	{
		if (!scemu_nvram_fits(m, b->nvram_size) || !scemu_nvram_set(m, b->nvram, b->nvram_size))
		{
			snprintf(err, err_size, "the battery SRAM image must be %zu bytes", scemu_nvram_size(m));
			return fail(m, built);
		}
		built->memory_given = true;
	}
	else if (filled(b->nvram_file) && !b->reset)
	{
		size_t size;
		uint8_t *nvram = (uint8_t *)scemu_file_load(b->nvram_file, &size);
		if (!nvram || !scemu_nvram_fits(m, size))
		{
			snprintf(err, err_size, "%s: the battery SRAM image must be %zu bytes", b->nvram_file, scemu_nvram_size(m));
			free(nvram);
			return fail(m, built);
		}
		if (b->nvram_mame)
			scemu_nvram_mame_order(m, nvram, size);
		scemu_nvram_set(m, nvram, size);
		free(nvram);
		built->memory_given = true;
	}
	if (b->reset)
		scemu_clear_memory(m);
	if (b->computer >= 0)
		scemu_set_computer_switch(m, (scemu_computer_switch_t)b->computer);
	else if (scemu_model_info(b->model) && scemu_model_info(b->model)->usb)
		scemu_set_computer_switch(m, b->usb ? SCEMU_COMPUTER_MAC : SCEMU_COMPUTER_MIDI);
	return m;
}

bool scemu_build_start(scemu_t *m, const scemu_build_t *b, scemu_built_t *built)
{
	built->from_state = false;
	built->factory = false;
	built->boot_frames = 0;
	if (b->state && !b->reset)
	{
		say(b, "Restoring the %s…", scemu_model_title(b->model));
		built->from_state = scemu_state_load(m, b->state, b->state_size);
		if (built->from_state)
			return plug(m, b);
	}
	say(b, "Booting the %s…", scemu_model_title(b->model));
	built->boot_frames = scemu_boot(m);
	const bool blank = scemu_memory_damaged(m) && !built->memory_given;
	if (b->reset || b->factory == SCEMU_FACTORY_ALWAYS || (b->factory == SCEMU_FACTORY_BLANK && blank))
	{
		built->factory = true;
		return scemu_factory_reset(m);
	}
	return true;
}
}
