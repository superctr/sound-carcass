#ifndef SCEMU_ESP53C9X_H
#define SCEMU_ESP53C9X_H

#include <cstdint>
#include "periph/scsi.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::periph
{

/* The NCR 53C9x family's SCSI controller in the form of the SYM53CF92: sixteen byte registers, a 16-byte FIFO,
 * a 24-bit transfer counter, the interrupt line and the DMA request, as the initiator of a bus of targets, and as a
 * target a second initiator (ScsiHost) selects once Enable Selection is given.  Time is the chip's own clock, which
 * the board feeds it with advance; the targets' pace is theirs. */

#define ESP53C9X_FIFO_SIZE 16
constexpr int ESP53C9X_TARGETS = 8;

class Esp53c9x
{
public:
	using IrqFn = void (*)(void *user, bool state);
	using DrqFn = void (*)(void *user, bool state);

	void init(uint32_t clock_hz, IrqFn on_irq, void *owner);
	void reset();
	/* the DMA request, to the same user as the interrupt */
	void set_drq(DrqFn on_drq);
	/* a target at an ID, or none; the chip does not own it */
	void attach(unsigned id, ScsiTarget *unit);
	/* a second initiator on the bus, or none; the chip does not own it.  Its time is the chip's clocks (`elapsed`) */
	void attach_host(ScsiHost *initiator);
	/* the chip as the host reaches it */
	ScsiHost::Port host_port();
	uint8_t read(unsigned reg);
	uint8_t peek(unsigned reg) const;
	void write(unsigned reg, uint8_t data);
	uint8_t dma_read();
	void dma_write(uint8_t data);
	/* a whole number of the chip's clocks */
	void advance(uint64_t clocks);
	/* the clocks to the chip's next event, or UINT64_MAX with none due */
	uint64_t next_event() const;
	/* MAME's chip answers a selection nobody takes in about 200 us, not in the time the register sets */
	void set_fast_selection_timeout(bool fast);
	void state(core::StateRegistry *reg);

	uint32_t clock;
	IrqFn irq_fn;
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

	DrqFn drq_fn;
	ScsiTarget *target[ESP53C9X_TARGETS];
	int8_t connected;
	uint8_t operation;
	uint8_t transfer_phase;
	bool req;
	bool drq;
	uint32_t dma_length;
	uint32_t dma_moved;
	uint64_t ns_rest;

	/* the target: selection enabled; selected, BSY held; register writes ignored from a selection until the interrupt
	 * register is read; the target command under way, its step and the bytes it has left; the lines it drives */
	bool selectable;
	bool targ;
	bool locked;
	uint8_t target_op;
	uint8_t target_step;
	uint8_t target_left;
	uint8_t target_phase;
	uint8_t target_data;
	bool target_req;
	bool target_atn;
	/* the clocks run since the chip was made: the host's time */
	uint64_t elapsed;
	ScsiHost *host;
};

}

#endif
