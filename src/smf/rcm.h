/* Recomposer songs (RCP, R36, G36 and MCP) made Standard MIDI Files, by shingo45endo's rcm2smf
 * (thirdparty/rcm2smf) run in QuickJS-ng.
 *
 * A song names its control files (GSD, CM6, MTD) as DOS did; they are looked for beside it, by
 * name in any case, a Shift JIS name decoded.  A loop the song repeats for ever plays `loops`
 * times.  Each conversion runs in a JavaScript runtime of its own, so two threads may convert at
 * once.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef SMF_RCM_H
#define SMF_RCM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

namespace scemu::smf
{

/* whether the path is a Recomposer song's, by its extension */
bool rcm_is_song(const char *path);

/* The song at a path as a Standard MIDI File's bytes, the caller's to free, with their count in
 * *size; NULL, and why in `why`, where it is no Recomposer song or a control file it names is
 * missing.  `loops` is 1 to 255. */
uint8_t *rcm_convert(const char *path, int loops, size_t *size, char *why, size_t why_size);

}

#endif
