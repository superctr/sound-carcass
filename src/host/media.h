/* LIBRARY's requests as a front end answers them for the editor: the media library's index (library.h), an image's
 * contents (contents.h), the machine's sample transfers (storage.h), the Software page's system disks, and the media
 * put into the running machine's slots and drives from the list.  What differs between the front ends (where a medium
 * taken is kept, how a start with another medium is made) is theirs, through the hooks.
 *
 * Requests: "library-state", "library PAGE", "library-memory [save]", "library-scan", "library-copy PATH\nTO",
 * "library-new FORMAT BYTES\nPATH[\nNAME]", "library-export wav|raw INDEX\nIMAGE\nTO", "library-syx INDEX\nIMAGE",
 * "library-view [PATH]", "library-reread", "library-tree", "library-play INDEX", "library-stop", "library-show PATH"
 * (library.h, contents.h); "folder-show ..." (scmachine_folder_request); storage.h's; "software-file\nPATH", "run
 * card|floppy [TAB]\nPATH"; "card [PATH]", "card-in", "pcm [PATH]", "pcm-in"; "cd ID [PATH]" (the machine's, the disc
 * then kept).
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef HOST_MEDIA_H
#define HOST_MEDIA_H

#include <stdbool.h>
#include <stddef.h>
#include "host/conf.h"
#include "host/contents.h"
#include "host/library.h"
#include "host/machine.h"
#include "host/storage.h"

namespace scemu::host
{

typedef struct scmedia_ops
{
	void *user;
	/* the profile playing, NULL for none */
	const scgui_profile_t *(*profile)(void *user);
	/* a medium the running machine took from a request, already the running profile's, kept where the front end keeps
	 * the profile: the key "cd" (SCSI `id`'s, "cd:PATH" or "cd" an empty drive), "card" or "pcm" (the path, "" none) */
	void (*kept)(void *user, const char *slot, int id, const char *path);
	/* "run": the machine started again with that card in the slot or that disk in the floppy drive, for that start
	 * alone, the editor on TAB; NULL, or why not */
	const char *(*run)(void *user, const char *slot, const char *path, const char *tab);
} scmedia_ops_t;

typedef struct scmedia scmedia_t;

/* the requests' state for a machine: an image's contents and the machine's sample transfers, each on a thread of its
 * own; no index yet */
scmedia_t *scmedia_create(scmachine_t *mc, const scgui_settings_t *settings, const scmedia_ops_t *ops);
void scmedia_destroy(scmedia_t *m);
/* the index the requests read (NULL none: "library..." answered so, and the editor shows no MEDIA pages) */
void scmedia_set_library(scmedia_t *m, sclib_t *lib);
sclib_t *scmedia_library(scmedia_t *m);
sccont_t *scmedia_contents(scmedia_t *m);
scsamples_t *scmedia_samples(scmedia_t *m);

/* the index's folders: the settings', the profile playing's (and so at every "library-scan") */
void scmedia_roots(scmedia_t *m);
/* "get"'s keys for LIBRARY: "samples", "sysex" and "sysex_own" (the folders walked), "cards" and "disks" (where NEW…
 * starts), each after a comma */
void scmedia_put_folders(sctext_t *t, const scgui_settings_t *s);
/* whether the index walks, an image's contents are read or a transfer runs, and which */
bool scmedia_busy(scmedia_t *m, char *why, size_t why_size);

/* a request above answered (malloc'd JSON); NULL for another */
char *scmedia_request(scmedia_t *m, const char *request);

}

#endif
