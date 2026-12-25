/* An image's contents, for the media library's contents pane: one image at a time opened on a thread of its own and
 * what it holds listed as JSON, each entry with the entry holding it; a sample's wave is told with it (rate, length,
 * key, loop).  The answers come from memory: a reading asked for is "reading" until the thread has it.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef HOST_CONTENTS_H
#define HOST_CONTENTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "host/machine.h"

namespace scemu::host
{

typedef struct sccont sccont_t;

sccont_t *sccont_create(void);
void sccont_destroy(sccont_t *c);

/* the image to list ("" or NULL: none, the one open closed); the same path again changes nothing unless `again`,
 * which reads it anew (NULL then: the one listed) */
void sccont_view(sccont_t *c, const char *path, bool again);
/* until the reading asked for is done */
void sccont_wait(sccont_t *c);
/* { path, state: "none" | "reading" | "ready" | "error", serial, error, format, label, count, heard }: serial moves on
 * with every reading done, heard with every wave played */
void sccont_put_state(sccont_t *c, sctext_t *t);
/* { serial, entries: [{ k: kind, p: parent's index or -1, n: name, t: tag, b: bytes, and for a wave r: rate,
 * f: frames, key, loop: 0 none, 1 forward, 2 alternate; for a disc's track, track: its number; x: what it can be written out as, synthfs's names with
 * blanks between ("raw wav s16"); u: the entries it uses, by index; at: the sample
 * a patch, a partial or a program sounds at middle C }] } */
void sccont_put_entries(sccont_t *c, sctext_t *t);

/* entry `index` of the image listed played from its start, its loop gone round while it is held, for a minute at
 * most: a sample, a tone or an audio file as it was recorded; a board's wave, a patch, a partial or a program as the
 * sample it sounds at middle C, at that pitch; -1 lets it go, faded out */
void sccont_play(sccont_t *c, long index);
/* a clip decoded elsewhere (a machine's sample) played as an entry would be, taken over; sccont_play(-1) lets it go */
struct auxmix_clip;
void sccont_play_clip(sccont_t *c, struct auxmix_clip *k);
/* what plays added to a pair's frames (the DAC's 24 bits, interleaved) at the machine's rate; from the audio thread,
 * which never waits for it */
void sccont_mix(sccont_t *c, int32_t *out, size_t frames, uint32_t rate);
bool sccont_sounding(sccont_t *c);

}

#endif
