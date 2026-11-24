#ifndef SCEMU_EE93C46_H
#define SCEMU_EE93C46_H

#include <stdint.h>
#include <stdbool.h>

/* A 93C46 Microwire serial EEPROM, 64 words of 16 bits (ORG tied for x16): CS, SK and DI in, DO out.  The part keeps
 * no clock: the board calls ee93c46_write_pins() with the three levels whenever its port latch changes and reads DO
 * with ee93c46_do(), both with `now` in its own time unit, `clock` in Hz given to init converting the programming
 * times.  Inputs are sampled on SK's rising edge while CS is high; CS low ends the command, and a write, erase,
 * write-all or erase-all starts then, if enabled.  When CS goes high again DO reads 0 while busy and 1 when ready,
 * until the next start bit.  A released DO reads 1. */

#define EE93C46_WORDS 64u

#define EE93C46_WRITE_US 1750u
#define EE93C46_ERASE_US 1000u
#define EE93C46_WRAL_US  8000u
#define EE93C46_ERAL_US  8000u

typedef struct ee93c46
{
	uint16_t data[EE93C46_WORDS];

	uint32_t clock;
	uint64_t write_ticks, erase_ticks, wral_ticks, eral_ticks;
	uint64_t busy_until;

	uint8_t cs, sk, di;
	uint8_t phase;
	uint8_t bits;
	uint8_t command;
	uint8_t addr;
	uint8_t op;
	uint16_t shift;
	uint8_t rdpos;
	uint8_t dummy;
	uint8_t dout;
	bool enabled;
	bool armed;
	bool status;
	bool written;
} ee93c46_t;

/* blank, every word FFFF; `clock` the board's time unit per second */
void ee93c46_init(ee93c46_t *e, uint32_t clock);
/* the programming times in microseconds */
void ee93c46_set_times(ee93c46_t *e, unsigned write_us, unsigned erase_us, unsigned wral_us, unsigned eral_us);
/* power-on state: command idle, writes disabled, not busy; the memory kept */
void ee93c46_reset(ee93c46_t *e);

void ee93c46_write_pins(ee93c46_t *e, bool cs, bool sk, bool di, uint64_t now);
/* DO as the board reads it, a released line 1 */
bool ee93c46_do(const ee93c46_t *e, uint64_t now);

/* set when the memory changes, for the board to save it; the board clears it */
static inline bool ee93c46_written(const ee93c46_t *e) { return e->written; }

struct state_registry;
void ee93c46_state(ee93c46_t *e, struct state_registry *reg);

#endif
