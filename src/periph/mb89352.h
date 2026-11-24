#ifndef SCEMU_MB89352_H
#define SCEMU_MB89352_H

#include <stdint.h>
#include <stdbool.h>
#include "periph/scsi.h"

/* Fujitsu MB89352 SCSI protocol controller (the MB89351's single-ended twin) as the initiator of a bus of up to eight
 * targets: its sixteen registers, the eight-byte FIFO behind DREG, the 24-bit transfer counter, the Select and
 * Transfer commands and manual transfers through TEMP, INTR and DREQ.  Time is the board's clock, given at init, as
 * `now` on every call; the chip's own clock (CLK) times its selection; the targets keep their own pace. */

#define MB89352_TARGETS 8
#define MB89352_FIFO 8

typedef struct mb89352_link
{
	void (*intr)(void *user, bool state);
	/* DREQ: held while the FIFO has bytes for the host (input) or room for them (output) in a DMA transfer */
	void (*dreq)(void *user, bool state);
	void *user;
} mb89352_link_t;

typedef struct mb89352
{
	uint8_t bdid;
	uint8_t sctl;
	uint8_t scmd;
	uint8_t ints;
	uint8_t sdgc;
	uint8_t serr;
	uint8_t pctl;
	uint8_t mbc;
	uint8_t temp_in;
	uint8_t temp_out;
	uint32_t tc;
	uint8_t fifo[MB89352_FIFO];
	uint8_t fifo_head;
	uint8_t fifo_count;
	bool atn;

	/* a Select under way: arbitration and selection, then the wait for an answer until a time-out */
	uint8_t select;
	uint64_t select_at;
	/* the target connected (or -1), the phase the bus shows while ACK is held, ACK asserted by a manual transfer or
	 * held on the last byte of a transfer, and when the target asks for its next byte */
	int8_t connected;
	uint8_t held_phase;
	bool ack;
	bool hold;
	uint64_t req_at;
	/* a Transfer command running: its phase, program transfer or DMA, padding */
	bool transfer;
	uint8_t transfer_phase;
	bool program;
	bool padding;

	bool intr;
	bool dreq;
	uint64_t last;
	uint64_t ns_rest;

	uint32_t clock;
	uint32_t spc_clock;
	mb89352_link_t link;
	scsi_target_t *target[MB89352_TARGETS];
} mb89352_t;

/* `clock` is the board's time unit in Hz, `spc_clock` the chip's CLK in Hz */
void mb89352_init(mb89352_t *m, uint32_t clock, uint32_t spc_clock, const mb89352_link_t *link);
/* the RST pin: the chip held in reset and disabled (SCTL bit 7), as at power-on */
void mb89352_reset(mb89352_t *m, uint64_t now);
/* a target at an ID, or none; the chip does not own it */
void mb89352_attach(mb89352_t *m, unsigned id, scsi_target_t *target);

uint8_t mb89352_read(mb89352_t *m, unsigned reg, uint64_t now);
void mb89352_write(mb89352_t *m, unsigned reg, uint8_t data, uint64_t now);
/* DACK: a byte of a DMA transfer */
uint8_t mb89352_dma_read(mb89352_t *m, uint64_t now);
void mb89352_dma_write(mb89352_t *m, uint8_t data, uint64_t now);

/* the chip's and the bus's events up to now, and when the next falls due (UINT64_MAX for none) */
void mb89352_advance(mb89352_t *m, uint64_t now);
uint64_t mb89352_next_event(const mb89352_t *m);

struct state_registry;
/* the chip and its connection; the targets' commands are theirs (scsi_target_state) */
void mb89352_state(mb89352_t *m, struct state_registry *reg);

#endif
