#ifndef SCEMU_ESP53C9X_H
#define SCEMU_ESP53C9X_H

#include <stdint.h>
#include <stdbool.h>
#include "periph/scsi.h"

/* The NCR 53C9x family's SCSI controller in the form of the SYM53CF92: sixteen byte registers, a 16-byte FIFO,
 * a 24-bit transfer counter, the interrupt line and the DMA request, as the initiator of a bus of targets.  Time is
 * the chip's own clock, which the board feeds it with esp53c9x_advance; the targets' pace is theirs. */

#define ESP53C9X_FIFO_SIZE 16
#define ESP53C9X_TARGETS 8

typedef void (*esp53c9x_irq_fn)(void *user, bool state);
typedef void (*esp53c9x_drq_fn)(void *user, bool state);

typedef struct esp53c9x
{
	uint32_t clock;
	esp53c9x_irq_fn irq_fn;
	void *user;

	uint8_t command[2];
	uint8_t command_count;
	uint8_t config1, config2, config3, config4;
	uint8_t status, interrupt, sequence;
	uint8_t clock_factor, sync_period, sync_offset;
	uint8_t bus_id, select_timeout;
	uint8_t fifo_align;
	uint8_t fifo[ESP53C9X_FIFO_SIZE];
	uint8_t fifo_count;
	uint32_t transfer_count, counter, counter_mask;
	bool counter_high_written;
	bool irq;
	bool test_mode;
	bool dma_command;

	uint8_t phase;
	uint64_t timer;
	bool fast_selection_timeout;

	esp53c9x_drq_fn drq_fn;
	scsi_target_t *target[ESP53C9X_TARGETS];
	int8_t connected;
	uint8_t operation;
	uint8_t transfer_phase;
	bool req;
	bool drq;
	uint32_t dma_length;
	uint32_t dma_moved;
	uint64_t ns_rest;
} esp53c9x_t;

void esp53c9x_init(esp53c9x_t *e, uint32_t clock, esp53c9x_irq_fn irq_fn, void *user);
void esp53c9x_reset(esp53c9x_t *e);
/* the DMA request, to the same user as the interrupt */
void esp53c9x_set_drq(esp53c9x_t *e, esp53c9x_drq_fn drq_fn);
/* a target at an ID, or none; the chip does not own it */
void esp53c9x_attach(esp53c9x_t *e, unsigned id, scsi_target_t *target);

uint8_t esp53c9x_read(esp53c9x_t *e, unsigned reg);
uint8_t esp53c9x_peek(const esp53c9x_t *e, unsigned reg);
void esp53c9x_write(esp53c9x_t *e, unsigned reg, uint8_t data);

uint8_t esp53c9x_dma_read(esp53c9x_t *e);
void esp53c9x_dma_write(esp53c9x_t *e, uint8_t data);

/* a whole number of the chip's clocks */
void esp53c9x_advance(esp53c9x_t *e, uint64_t clocks);
/* the clocks to the chip's next event, or UINT64_MAX with none due */
uint64_t esp53c9x_next_event(const esp53c9x_t *e);

/* MAME's chip answers a selection nobody takes in about 200 us, not in the time the register sets */
void esp53c9x_set_fast_selection_timeout(esp53c9x_t *e, bool fast);

struct state_registry;
void esp53c9x_state(esp53c9x_t *e, struct state_registry *reg);

#endif
