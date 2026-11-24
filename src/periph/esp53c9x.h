#ifndef SCEMU_ESP53C9X_H
#define SCEMU_ESP53C9X_H

#include <stdint.h>
#include <stdbool.h>
#include "periph/scsi.h"

/* The NCR 53C9x family's SCSI controller in the form of the SYM53CF92: sixteen byte registers, a 16-byte FIFO,
 * a 24-bit transfer counter, the interrupt line and the DMA request, as the initiator of a bus of targets.  Time is
 * the chip's own clock, which the board feeds it with esp_advance; the targets' pace is theirs. */

#define ESP_FIFO_SIZE 16
#define ESP_TARGETS 8

typedef void (*esp_irq_fn)(void *user, bool state);
typedef void (*esp_drq_fn)(void *user, bool state);

typedef struct esp
{
	uint32_t clock;
	esp_irq_fn irq_fn;
	void *user;

	uint8_t command[2];
	uint8_t command_count;
	uint8_t config1, config2, config3, config4;
	uint8_t status, interrupt, sequence;
	uint8_t clock_factor, sync_period, sync_offset;
	uint8_t bus_id, select_timeout;
	uint8_t fifo_align;
	uint8_t fifo[ESP_FIFO_SIZE];
	uint8_t fifo_count;
	uint32_t transfer_count, counter, counter_mask;
	bool counter_high_written;
	bool irq;
	bool test_mode;
	bool dma_command;

	uint8_t phase;
	uint64_t timer;
	bool fast_selection_timeout;

	esp_drq_fn drq_fn;
	scsi_target_t *target[ESP_TARGETS];
	int8_t connected;
	uint8_t operation;
	uint8_t transfer_phase;
	bool req;
	bool drq;
	uint32_t dma_length;
	uint32_t dma_moved;
	uint64_t ns_rest;
} esp_t;

void esp_init(esp_t *e, uint32_t clock, esp_irq_fn irq_fn, void *user);
void esp_reset(esp_t *e);
/* the DMA request, to the same user as the interrupt */
void esp_set_drq(esp_t *e, esp_drq_fn drq_fn);
/* a target at an ID, or none; the chip does not own it */
void esp_attach(esp_t *e, unsigned id, scsi_target_t *target);

uint8_t esp_read(esp_t *e, unsigned reg);
uint8_t esp_peek(const esp_t *e, unsigned reg);
void esp_write(esp_t *e, unsigned reg, uint8_t data);

uint8_t esp_dma_read(esp_t *e);
void esp_dma_write(esp_t *e, uint8_t data);

/* a whole number of the chip's clocks */
void esp_advance(esp_t *e, uint64_t clocks);
/* the clocks to the chip's next event, or UINT64_MAX with none due */
uint64_t esp_next_event(const esp_t *e);

/* MAME's chip answers a selection nobody takes in about 200 us, not in the time the register sets */
void esp_set_fast_selection_timeout(esp_t *e, bool fast);

struct state_registry;
void esp_state(esp_t *e, struct state_registry *reg);

#endif
