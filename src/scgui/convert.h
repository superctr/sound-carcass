/* scgui: Recomposer songs made Standard MIDI Files on a thread of their own, and the last few kept.
 *
 * The playlist asks for a song when it is about to play it, or when it will play it next (the row after the one
 * started, the Sound Brush's song during its countdown); the thread converts the songs asked for, the most pressing
 * first, and keeps what it made, for the song's file as it was, at the loop count asked for.  Nothing is written to
 * disk.  Everything here is the main thread's but the thread itself.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef SCGUI_CONVERT_H
#define SCGUI_CONVERT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

namespace scemu::scgui
{

typedef struct convert convert_t;

typedef enum convert_state { CONVERT_WAITING, CONVERT_DONE, CONVERT_FAILED } convert_state_t;

convert_t *convert_open(void);
void convert_close(convert_t *c);

/* A song asked for at a loop count: done (its file's bytes copied to *bytes, the caller's to free, their count in
 * *size), failed (why in `why`), or waiting, asked for now; `urgent` puts it before every other waiting. */
convert_state_t convert_get(convert_t *c, const char *path, int loops, bool urgent, uint8_t **bytes, size_t *size,
                            char *why, size_t why_size);

}

#endif
