#ifndef SCEMU_SED1335_H
#define SCEMU_SED1335_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* Epson SED1335 LCD controller with the 32 kB of display memory the XV-5080 gives it. */

#define SED1335_MEMORY_SIZE 0x8000u

typedef struct sed1335
{
	uint8_t memory[SED1335_MEMORY_SIZE];

	uint8_t command;
	uint8_t index;
	uint8_t staged;

	bool display_on;
	bool sleeping;

	uint8_t m0, m1, m2, ws, iv, wf;
	uint8_t fx, fy;
	uint8_t cr, tcr, lf;
	uint16_t ap;
	uint16_t sad[4];
	uint8_t sl[2];
	uint16_t sag;
	uint8_t hdot;
	uint16_t cursor;
	uint8_t direction;
	uint8_t crx, cry, cm;
	uint8_t fc;
	uint8_t fp;
	uint8_t mx, dm, ov;

	uint32_t generation;
	uint16_t mask;
} sed1335_t;

void sed1335_init(sed1335_t *s);
void sed1335_reset(sed1335_t *s);
/* a smaller display memory than the 32 kB, a power of two the addresses wrap at */
void sed1335_set_memory_size(sed1335_t *s, unsigned size);

/* The two ports of the chip: A0 low is the data port, A0 high the command and status port. */
void sed1335_command(sed1335_t *s, uint8_t data);
void sed1335_data_write(sed1335_t *s, uint8_t data);
uint8_t sed1335_data_read(sed1335_t *s);
uint8_t sed1335_status(const sed1335_t *s);

/* What the glass shows: width x height dots, one byte a dot, 255 a dark dot and 0 a clear one, rows width bytes
 * apart.  Anything the chip does not scan reads zero. */
void sed1335_render(const sed1335_t *s, uint8_t *dots, unsigned width, unsigned height);

struct state_registry;
void sed1335_state(sed1335_t *s, struct state_registry *reg);

#endif
