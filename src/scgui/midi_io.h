/* scgui: MIDI ports on the host, through PortMidi.
 *
 * The program has ports of its own that other programs can connect to:
 * an input per port group of the machine (MIDI IN A and B; C and D as well
 * on an SC-8850 whose switch is on USB), one output (its MIDI OUT) and an
 * output per group that carries the song being played, for a real unit
 * beside the emulated one.  Besides those, each of them can be tied to one
 * of the host's devices, so a keyboard feeds an input or a synth hangs off
 * an output without any routing on the host.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef SCGUI_MIDI_IO_H
#define SCGUI_MIDI_IO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

namespace scemu::scgui
{

typedef struct midi_io midi_io_t;

enum { MIDI_IO_IN_A, MIDI_IO_IN_B, MIDI_IO_IN_C, MIDI_IO_IN_D, MIDI_IO_INPUT_COUNT };
enum { MIDI_IO_OUT, MIDI_IO_SONG_A, MIDI_IO_SONG_B, MIDI_IO_SONG_C, MIDI_IO_SONG_D, MIDI_IO_OUTPUT_COUNT };

typedef struct midi_port_info
{
	int in_id, out_id;          /* what the connect calls want, as a source and as a
	                               destination; -1 for a side it lacks; void after a rescan */
	char name[80];
	bool readable, writable;    /* can feed us / can be fed */
} midi_port_info_t;

/* groups: how many port groups the machine has, 2 or 4; that many inputs
 * and song outputs are created. */
midi_io_t *midi_io_open(const char *client_name, int groups);
void midi_io_close(midi_io_t *io);
/* Another number of groups: the ports are made again (as a rescan does),
 * ties kept by name. */
void midi_io_set_groups(midi_io_t *io, int groups);

/* The host's devices, ours left out; returns how many fit. */
int midi_io_list(midi_io_t *io, midi_port_info_t *out, int max);

/* Tie one of our inputs to a device that feeds it, or one of our outputs
 * to a device it feeds; id < 0 unties. */
bool midi_io_connect_input(midi_io_t *io, int which, int id);
bool midi_io_connect_output(midi_io_t *io, int which, int id);

/* Pending bytes on one input, or 0; `which` says on which.  A stretch of the
 * input's byte stream, which may end inside a message. */
size_t midi_io_read(midi_io_t *io, int *which, uint8_t *buf, size_t max);
/* The same, left in place, from the first input not in the `skip` mask (bit n
 * for input n); midi_io_take then lets go of the first `count` of them. */
size_t midi_io_peek(midi_io_t *io, unsigned skip, int *which, uint8_t *buf, size_t max);
void midi_io_take(midi_io_t *io, int which, size_t count);
void midi_io_write(midi_io_t *io, int which, const uint8_t *bytes, size_t count);

}

#endif
