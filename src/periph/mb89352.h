#ifndef SCEMU_MB89352_H
#define SCEMU_MB89352_H

#include <cstdint>
#include "periph/scsi.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::periph
{

/* Fujitsu MB89352 SCSI protocol controller (the MB89351's single-ended twin) as the initiator of a bus of up to eight
 * targets: its sixteen registers, the eight-byte FIFO behind DREG, the 24-bit transfer counter, the Select and
 * Transfer commands and manual transfers through TEMP, INTR and DREQ.  As a target it answers a second initiator's
 * selection (ScsiHost) and moves every byte by manual transfer.  Time is the board's clock, given at init, as `now` on
 * every call; the chip's own clock (CLK) times its selection; the targets keep their own pace. */

constexpr int MB89352_TARGETS = 8;
constexpr int MB89352_FIFO = 8;

class Mb89352
{
public:
	struct Link
	{
		void (*intr)(void *user, bool state);
		/* DREQ: held while the FIFO has bytes for the host (input) or room for them (output) in a DMA transfer */
		void (*dreq)(void *user, bool state);
		void *user;
	};

	/* `clock` is the board's time unit in Hz, `spc_clock` the chip's CLK in Hz */
	void init(uint32_t clock_hz, uint32_t spc_hz, const Link *wiring);
	/* the RST pin: the chip held in reset and disabled (SCTL bit 7), as at power-on */
	void reset(uint64_t now);
	/* a target at an ID, or none; the chip does not own it */
	void attach(unsigned id, ScsiTarget *target);
	/* a second initiator on the bus, or none; the chip does not own it */
	void attach_host(ScsiHost *initiator);
	/* the chip as the host reaches it */
	ScsiHost::Port host_port();
	uint8_t read(unsigned reg, uint64_t now);
	void write(unsigned reg, uint8_t data, uint64_t now);
	/* DACK: a byte of a DMA transfer */
	uint8_t dma_read(uint64_t now);
	void dma_write(uint8_t data, uint64_t now);
	/* the chip's and the bus's events up to now, and when the next falls due (UINT64_MAX for none) */
	void advance(uint64_t now);
	uint64_t next_event() const;
	/* the chip and its connection; the targets' commands are theirs (scsi_target_state) */
	void state(core::StateRegistry *reg);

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
	 * held on the last byte of a transfer (a MESSAGE IN's keeping the command complete), and when the target asks for
	 * its next byte */
	int8_t connected;
	uint8_t held_phase;
	bool ack;
	bool hold;
	bool message_ack;
	uint64_t req_at;
	/* a Transfer command running: its phase, program transfer or DMA, padding */
	bool transfer;
	uint8_t transfer_phase;
	bool program;
	bool padding;

	/* selected as a target: BSY held, and REQ asserted by Set ACK/REQ until Reset ACK/REQ */
	bool targ;
	bool req_out;

	bool intr;
	bool dreq;
	uint64_t last;
	uint64_t ns_rest;

	uint32_t clock;
	uint32_t spc_clock;
	Link link;
	ScsiTarget *target[MB89352_TARGETS];
	ScsiHost *host;
};

}

#endif
