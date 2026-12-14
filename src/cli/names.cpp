/* scemu-names: what a Sound Canvas calls its sounds, asked of the unit itself, for the editor's name files
 * (docs/editor/web/make_names.py and make_efx.py write them).
 *
 *     scemu-names MODEL ROMDIR list        the unit's own Instrument List and Drum Set List (0C 00 01, 0C 00 02), each
 *                                          map it has; the SC-8820's and SC-8850's
 *     scemu-names MODEL ROMDIR notes       the drum sets named on standard input ("D MAP PC") asked for their notes'
 *                                          names (0C 00 03, a set at a time); the SC-88Pro's
 *     scemu-names MODEL ROMDIR efx         the insertion effects the unit lists (0C 00 04), each chosen and its parameters'
 *                                          values then (40 03 03-16: its defaults) read back; the SC-88Pro's and later
 *     scemu-names MODEL ROMDIR display     each sound named on standard input ("T MAP CC00 PC", "D MAP PC": a tone, a
 *                                          drum set) selected on part 1 and its name read off the display; the units
 *                                          with a character display
 *
 * Out, a line a sound the unit has: "T MAP CC00 PC<tab>NAME", "D MAP PC<tab>NAME" or (a drum set's note)
 * "N MAP PC KEY<tab>NAME", programs from 0; an insertion effect's "E MSB LSB<tab>NAME" and its defaults "V MSB LSB HH ..."
 * (20 values, from 40 03 03).
 *
 * A sound the unit lacks shows "No INSTRUMENT", or (the SC-55) the nearest one below it that it has (has): the input
 * comes in order, by map, program and bank.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "scemu/scemu.h"
#include "host/files.h"

namespace scemu::cli
{
using namespace scemu::host;


static scemu_t *m;

static void run(double seconds)
{
	static int32_t buf[SCEMU_MAX_OUTPUTS][256];
	int32_t *out[SCEMU_MAX_OUTPUTS];
	for (int i = 0; i < SCEMU_MAX_OUTPUTS; i++)
		out[i] = buf[i];
	size_t total = (size_t)(seconds * scemu_sample_rate(m));
	while (total)
	{
		const size_t n = total > 256 ? 256 : total;
		scemu_render(m, out, n);
		total -= n;
	}
}

static void send(const uint8_t *bytes, size_t count)
{
	scemu_midi_write(m, 0, bytes, count, 0);
}

/* a GS Data Set of one byte, or a request, its checksum made */
static void exclusive(uint8_t command, const uint8_t *body, size_t count)
{
	uint8_t msg[32] = { 0xf0, 0x41, 0x10, 0x42, command };
	int sum = 0;
	for (size_t i = 0; i < count; i++)
	{
		msg[5 + i] = body[i];
		sum += body[i];
	}
	msg[5 + count] = (uint8_t)((128 - sum % 128) % 128);
	msg[6 + count] = 0xf7;
	send(msg, 7 + count);
}

/* ---------------------------------------------------------------- the lists */

static uint8_t got[1 << 18];
static size_t got_len;
static uint8_t want_addr[3];

static void machine_out(int port, const uint8_t *bytes, size_t count, void *user)
{
	(void)port;
	(void)user;
	static uint8_t msg[512];
	static size_t len;
	for (size_t i = 0; i < count; i++)
	{
		const uint8_t b = bytes[i];
		if (b == 0xf0)
			len = 0;
		if (len < sizeof(msg))
			msg[len++] = b;
		/* a DT1 at the list's address: its data kept */
		if (b == 0xf7 && len > 11 && msg[0] == 0xf0 && msg[1] == 0x41 && msg[3] == 0x42 && msg[4] == 0x12
		    && !memcmp(msg + 5, want_addr, 3) && got_len + len - 10 <= sizeof(got))
		{
			memcpy(got + got_len, msg + 8, len - 10);
			got_len += len - 10;
		}
	}
}

/* one list (0C 00 lo) of one map (or of one of its drum sets, `set` from 0; -1 the whole map): its 16-byte entries
 * into got */
static void list(uint8_t lo, int map, int set)
{
	const uint8_t body[] = { 0x0c, 0x00, lo, 0x00, (uint8_t)(set < 0 ? 0 : map), (uint8_t)(set < 0 ? map : set) };
	memcpy(want_addr, body, 3);
	got_len = 0;
	exclusive(0x11, body, sizeof(body));
	/* until it has been quiet a while after it started */
	size_t was = 0;
	for (int quiet = 0, t = 0; t < 1200 && quiet < 10; t++)
	{
		run(0.05);
		quiet = got_len && got_len == was ? quiet + 1 : 0;
		was = got_len;
	}
}

static void name_of(const uint8_t *p, char out[13])
{
	memcpy(out, p, 12);
	out[12] = 0;
	for (int i = 11; i >= 0 && out[i] == ' '; i--)
		out[i] = 0;
}

/* a drum instrument list's entries (00 MAP PC KEY, the name), the notes without one ("--------") left out */
static void notes_out(int map)
{
	char name[13];
	for (size_t i = 0; i + 16 <= got_len; i += 16)
		if (got[i + 1] == map)
		{
			name_of(got + i + 4, name);
			if (!name[0] || !strncmp(name, "---", 3))
				continue;
			printf("N %d %d %d\t%s\n", map, got[i + 2], got[i + 3], name);
		}
	fflush(stdout);
}

static int lists(void)
{
	for (int map = 1; map <= 4; map++)
	{
		char name[13];
		list(0x01, map, -1);
		for (size_t i = 0; i + 16 <= got_len; i += 16)
			if (got[i + 1] == map)
			{
				name_of(got + i + 4, name);
				printf("T %d %d %d\t%s\n", map, got[i], got[i + 2], name);
			}
		list(0x02, map, -1);
		for (size_t i = 0; i + 16 <= got_len; i += 16)
			if (got[i + 1] == map)
			{
				name_of(got + i + 4, name);
				printf("D %d %d\t%s\n", map, got[i + 2], name);
			}
		list(0x03, map, -1);
		notes_out(map);
	}
	return 0;
}

/* the drum sets on standard input, each asked for its notes' names */
static int notes(void)
{
	char line[64];
	while (fgets(line, sizeof(line), stdin))
	{
		int map, pc;
		if (sscanf(line, "D %d %d", &map, &pc) != 2)
			continue;
		list(0x03, map, pc);
		notes_out(map);
	}
	return 0;
}

/* the insertion effects: the list's 20-byte entries (MSB, LSB, two zeros, "NN Name" in 16), each type chosen and its
 * parameters read back */
static int efx(void)
{
	char name[17];
	list(0x04, 0, -1);
	const size_t n = got_len / 20;
	static uint8_t types[128][2];
	size_t count = 0;
	for (size_t i = 0; i < n && count < 128; i++)
	{
		const uint8_t *e = got + i * 20;
		memcpy(name, e + 4, 16);
		name[16] = 0;
		for (int k = 15; k >= 0 && name[k] == ' '; k--)
			name[k] = 0;
		/* the number before the name left out */
		const char *t = name[0] >= '0' && name[0] <= '9' && name[1] >= '0' && name[1] <= '9' && name[2] == ' ' ? name + 3 : name;
		printf("E %d %d\t%s\n", e[0], e[1], t);
		types[count][0] = e[0];
		types[count][1] = e[1];
		count++;
	}
	for (size_t i = 0; i < count; i++)
	{
		const uint8_t set[] = { 0x40, 0x03, 0x00, types[i][0], types[i][1] };
		exclusive(0x12, set, sizeof(set));
		run(0.3);
		const uint8_t rq[] = { 0x40, 0x03, 0x03, 0x00, 0x00, 0x14 };
		memcpy(want_addr, rq, 3);
		got_len = 0;
		exclusive(0x11, rq, sizeof(rq));
		for (int t = 0; t < 40 && got_len < 20; t++)
			run(0.05);
		printf("V %d %d", types[i][0], types[i][1]);
		for (size_t k = 0; k < got_len && k < 20; k++)
			printf(" %02X", got[k]);
		printf("\n");
	}
	fflush(stdout);
	return 0;
}

/* ---------------------------------------------------------------- the display */

static int drums_on = 0;

/* the name the display shows for part 1, "" for none ("No INSTRUMENT"), waited out until the message has gone */
static void shown(char name[13])
{
	char l1[41], l2[41];
	scemu_lcd_text(m, l1, l2);
	if (strstr(l1, "No "))
	{
		name[0] = 0;
		for (int k = 0; k < 40 && strstr(l1, "No "); k++)
		{
			run(0.1);
			scemu_lcd_text(m, l1, l2);
		}
		return;
	}
	/* the part, the five digits of its number, the mark (a variation's '+', a drum set's '*'), the name, a map's mark
	 * before it on the SC-88s (" the SC-55 map, ' the SC-88 map) */
	const char *q = l1;
	while (q[0] && !(q[0] >= '0' && q[0] <= '9' && q[1] >= '0' && q[2] >= '0' && q[3] >= '0' && q[4] >= '0'))
		q++;
	if (!q[0])
	{
		name[0] = 0;
		return;
	}
	q += 6;
	if (*q == '"' || *q == '\'')
		q++;
	name_of((const uint8_t *)q, name);
}

/* a sound selected on part 1 (made a drum part for a drum set) and what the display then names */
static void choose(int drum, int map, int cc0, int pc, char name[13])
{
	if (drum != drums_on)
	{
		const uint8_t body[] = { 0x40, 0x11, 0x15, (uint8_t)drum };
		exclusive(0x12, body, sizeof(body));
		run(0.3);
		drums_on = drum;
	}
	const uint8_t msg[] = { 0xb0, 0, (uint8_t)cc0, 0xb0, 32, (uint8_t)map, 0xc0, (uint8_t)pc };
	send(msg, sizeof(msg));
	run(0.2);
	shown(name);
}

/* the names found so far, by map and program (a tone's by bank, a drum set's at 0): what a fallback repeats */
static char found[5][128][128][13];

/* whether the unit has a sound, and its name.  A sound it lacks shows "No INSTRUMENT", or (the SC-55) the nearest
 * one below it that it has: a variation the program's lower one, a drum set the first of its group of eight.  So a
 * name already found lower on the same program, or earlier in the same group of sets, is a fallback; banks 126 and
 * 127 (the CM-64's sounds) repeat the capital tones' names of their own.  The sounds come in order, by program, then
 * bank. */
static int has(int drum, int map, int cc0, int pc, char name[13])
{
	if (map < 0 || map > 4 || cc0 < 0 || cc0 > 127 || pc < 0 || pc > 127)
		return 0;
	choose(drum, map, cc0, pc, name);
	if (!name[0])
		return 0;
	if (drum)
	{
		for (int p = pc & ~7; p < pc; p++)
			if (!strcmp(found[map][p][0], name))
				return 0;
		memcpy(found[map][pc][0], name, 13);
		return 1;
	}
	if (cc0 && cc0 < 126)
		for (int b = 0; b < cc0; b++)
			if (!strcmp(found[map][pc][b], name))
				return 0;
	memcpy(found[map][pc][cc0], name, 13);
	return 1;
}

static int display(void)
{
	char line[64];
	while (fgets(line, sizeof(line), stdin))
	{
		int map, cc0 = 0, pc;
		char name[13];
		if (sscanf(line, "T %d %d %d", &map, &cc0, &pc) == 3)
		{
			if (has(0, map, cc0, pc, name))
				printf("T %d %d %d\t%s\n", map, cc0, pc, name);
		}
		else if (sscanf(line, "D %d %d", &map, &pc) == 2)
		{
			if (has(1, map, 0, pc, name))
				printf("D %d %d\t%s\n", map, pc, name);
		}
		fflush(stdout);
	}
	return 0;
}

int main(int argc, char **argv)
{
	if (argc != 4 || (strcmp(argv[3], "list") && strcmp(argv[3], "display") && strcmp(argv[3], "notes") && strcmp(argv[3], "efx")))
	{
		fprintf(stderr, "usage: %s MODEL ROMDIR list|notes|efx|display\n", argv[0]);
		return 2;
	}
	char err[512], status[1024];
	scemu_config_t config = { 0 };
	scemu_files_status(argv[1], argv[2], NULL, 0, status, sizeof(status));
	m = scemu_open_files(argv[1], argv[2], NULL, 0, &config, err, sizeof(err));
	if (!m)
	{
		fprintf(stderr, "%s: %s\n", argv[1], err);
		return 1;
	}
	/* on USB, where the SC-8820 and SC-8850 send fastest */
	scemu_set_computer_switch(m, SCEMU_COMPUTER_MAC);
	scemu_set_midi_out(m, machine_out, NULL);
	scemu_boot(m);
	run(3);
	const int rc = !strcmp(argv[3], "list") ? lists() : !strcmp(argv[3], "notes") ? notes() : !strcmp(argv[3], "efx") ? efx() : display();
	scemu_destroy(m);
	return rc;
}
}

int main(int argc, char **argv)
{
	return scemu::cli::main(argc, argv);
}
