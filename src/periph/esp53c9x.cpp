#include <algorithm>
#include <type_traits>
#include <cstring>
#include "periph/esp53c9x.h"
#include "core/state.h"

namespace scemu::periph
{

static_assert(std::is_standard_layout_v<Esp53c9x> && std::is_trivially_copyable_v<Esp53c9x>, "the chip is plain data");
using namespace scemu::core;


enum
{
	STATUS_GROSS_ERROR = 0x40,
	STATUS_PARITY = 0x20,
	STATUS_COUNT_ZERO = 0x10,
	STATUS_COUNT_TERMINATED = 0x08,
	STATUS_INTERRUPT = 0x80,
	STATUS_VALID_GROUP = 0x08,

	INT_SCSI_RESET = 0x80,
	INT_ILLEGAL = 0x40,
	INT_DISCONNECT = 0x20,
	INT_BUS_SERVICE = 0x10,
	INT_FUNCTION = 0x08,
	INT_SELECTED_ATN = 0x02,
	INT_SELECTED = 0x01
};

enum
{
	CMD_NOP = 0x00,
	CMD_FLUSH_FIFO = 0x01,
	CMD_RESET = 0x02,
	CMD_RESET_BUS = 0x03,
	CMD_TARGET_ABORT_DMA = 0x04,
	CMD_TRANSFER = 0x10,
	CMD_COMPLETE = 0x11,
	CMD_ACCEPTED = 0x12,
	CMD_TRANSFER_PAD = 0x18,
	CMD_SET_ATN = 0x1a,
	CMD_RESET_ATN = 0x1b,
	CMD_RESELECT = 0x40,
	CMD_SELECT = 0x41,
	CMD_SELECT_ATN = 0x42,
	CMD_SELECT_ATN_STOP = 0x43,
	CMD_ENABLE_SELECTION = 0x44,
	CMD_DISABLE_SELECTION = 0x45,
	CMD_SELECT_ATN3 = 0x46,
	CMD_SEND_MESSAGE = 0x20,
	CMD_SEND_STATUS = 0x21,
	CMD_SEND_DATA = 0x22,
	CMD_DISCONNECT_SEQUENCE = 0x23,
	CMD_TERMINATE_SEQUENCE = 0x24,
	CMD_COMPLETE_SEQUENCE = 0x25,
	CMD_DISCONNECT = 0x27,
	CMD_RECEIVE_MESSAGE = 0x28,
	CMD_RECEIVE_COMMAND = 0x29,
	CMD_RECEIVE_DATA = 0x2a,
	CMD_RECEIVE_COMMAND_SEQUENCE = 0x2b
};

enum
{
	CONFIG1_RESET_INTERRUPT_DISABLE = 0x40,
	CONFIG2_FEATURES = 0x40,
	CONFIG2_SCSI2 = 0x08,
	CONFIG3_GROUP2 = 0x20
};

enum
{
	PHASE_IDLE,
	PHASE_BUS_RESET,
	PHASE_ARBITRATE,
	PHASE_SELECT,
	PHASE_ADDRESS,
	PHASE_RELEASE,
	PHASE_WAIT,
	PHASE_ABORT,
	PHASE_REQ,
	PHASE_TARGET
};

enum
{
	OP_NONE,
	OP_SELECT,
	OP_SELECT_STOP,
	OP_TRANSFER,
	OP_COMPLETE,
	OP_ACCEPTED
};

enum
{
	TOP_NONE,
	TOP_SELECTION,
	TOP_SEND,
	TOP_RECEIVE,
	TOP_COMMAND,
	TOP_DISCONNECT,
	TOP_TERMINATE,
	TOP_COMPLETE
};

constexpr uint8_t CDB_FIRST = 0xff;

constexpr uint32_t FAMILY_ID = 4u;
constexpr uint32_t REVISION = 2u;

void Esp53c9x::init(uint32_t clock_hz, Esp53c9x::IrqFn on_irq, void *owner)
{
	*this = Esp53c9x{};
	clock = clock_hz;
	irq_fn = on_irq;
	user = owner;
	connected = -1;
	reset();
}

void Esp53c9x::set_drq(Esp53c9x::DrqFn on_drq)
{
	drq_fn = on_drq;
}

void Esp53c9x::attach(unsigned id, ScsiTarget *unit)
{
	if (id >= ESP53C9X_TARGETS || target[id] == unit)
		return;
	if (connected == (int8_t)id)
		connected = -1;
	target[id] = unit;
}

static void check_irq(Esp53c9x *e)
{
	const bool irq = e->interrupt != 0;
	if (irq != e->irq)
	{
		e->irq = irq;
		if (e->irq_fn)
			e->irq_fn(e->user, irq);
	}
}

static void update_drq(Esp53c9x *e);
static void target_lines(Esp53c9x *e);

/* the target's connection ended by a reset: the lines released, the host's command ended */
static void target_reset(Esp53c9x *e)
{
	e->target_op = 0;
	e->target_req = false;
	if (e->targ)
	{
		e->targ = false;
		target_lines(e);
	}
	if (e->host)
		e->host->bus_reset();
}

static void chip_reset(Esp53c9x *e)
{
	if (e->targ)
		target_reset(e);
	e->selectable = false;
	e->locked = false;
	e->config4 = 0;
	e->config3 = 0;
	e->config2 = 0;
	e->counter_high_written = false;
	std::ranges::fill(e->fifo, 0);
	e->fifo_count = 0;
	e->clock_factor = 2;
	e->sync_period = 5;
	e->sync_offset = 0;
	e->sequence = 0;
	e->config1 &= 7;
	e->status = 0;
	e->interrupt = 0;
	e->phase = PHASE_IDLE;
	e->timer = 0;
	e->test_mode = false;
	e->transfer_count = 0;
	e->counter = 0;
	e->counter_mask = 0xffff;
	e->command[0] = e->command[1] = 0;
	e->command_count = 0;
	e->dma_command = false;
	e->operation = OP_NONE;
	e->dma_length = e->dma_moved = 0;
	check_irq(e);
	update_drq(e);
}

void Esp53c9x::reset()
{
	config1 = 0;
	bus_id = 0;
	select_timeout = 0;
	fifo_align = 0;
	connected = -1;
	req = false;
	chip_reset(this);
}

static uint64_t delay(const Esp53c9x *e, unsigned units)
{
	return (uint64_t)units * (e->clock_factor ? e->clock_factor : 8);
}

static void set_timer(Esp53c9x *e, uint8_t phase, uint64_t clocks)
{
	e->phase = phase;
	e->timer = clocks ? clocks : 1;
}

static void pop_and_chain(Esp53c9x *e);

static void start_command(Esp53c9x *e);

static uint8_t fifo_pop(Esp53c9x *e)
{
	uint8_t data = 0;
	if (e->fifo_count)
	{
		data = e->fifo[0];
		e->fifo_count--;
		memmove(e->fifo, e->fifo + 1, e->fifo_count);
	}
	return data;
}

static void fifo_push(Esp53c9x *e, uint8_t data)
{
	if (e->fifo_count != ESP53C9X_FIFO_SIZE)
		e->fifo[e->fifo_count++] = data;
}

static ScsiTarget *current(const Esp53c9x *e)
{
	return e->connected >= 0 ? e->target[e->connected] : nullptr;
}

static bool phase_in(uint8_t phase)
{
	return (phase & 1) != 0;
}

static void update_drq(Esp53c9x *e)
{
	bool want = false;
	if (e->operation == OP_TRANSFER && e->dma_command && e->dma_moved < e->dma_length)
		want = phase_in(e->transfer_phase) ? e->fifo_count > 0 : e->fifo_count < ESP53C9X_FIFO_SIZE;
	else if (e->target_op == TOP_SEND && e->dma_command)
		want = e->counter > 0 && e->fifo_count < ESP53C9X_FIFO_SIZE;
	else if (e->target_op == TOP_RECEIVE && e->dma_command)
		want = e->fifo_count > 0;
	if (want != e->drq)
	{
		e->drq = want;
		if (e->drq_fn)
			e->drq_fn(e->user, want);
	}
}

static void show_phase(Esp53c9x *e)
{
	const ScsiTarget *t = current(e);
	if (t && t->bus_phase() != ScsiTarget::Phase::BUS_FREE)
		e->status = (e->status & ~7) | (t->bus_phase() & 7);
}

static uint64_t clocks_ns(const Esp53c9x *e, uint32_t ns)
{
	return (uint64_t)ns * e->clock / 1000000000u;
}

static void await_req(Esp53c9x *e, uint64_t least)
{
	const ScsiTarget *t = current(e);
	uint64_t c = t ? clocks_ns(e, t->wait_ns()) : 0;
	if (c < least)
		c = least;
	e->req = false;
	e->phase = PHASE_REQ;
	e->timer = c ? c : 1;
}

static void finish(Esp53c9x *e, uint8_t interrupt)
{
	e->operation = OP_NONE;
	e->phase = PHASE_IDLE;
	update_drq(e);
	e->interrupt |= interrupt;
	check_irq(e);
}

static void transfer_step(Esp53c9x *e)
{
	ScsiTarget *t = current(e);
	if (!t || !e->req || e->operation != OP_TRANSFER)
		return;
	const uint8_t phase = t->bus_phase();
	const bool in = phase_in(e->transfer_phase);
	const bool ended = phase != e->transfer_phase || (e->dma_command ? e->counter == 0 : e->dma_moved != 0);
	if (ended)
	{
		if (e->dma_command && in && e->fifo_count && e->dma_moved < e->dma_length)
			return;
		show_phase(e);
		finish(e, INT_BUS_SERVICE);
		return;
	}
	if (in)
	{
		if (e->fifo_count >= ESP53C9X_FIFO_SIZE)
			return;
		fifo_push(e, t->get());
	}
	else
	{
		if (e->dma_command && !e->fifo_count)
			return;
		t->put(fifo_pop(e));
	}
	if (e->dma_command)
	{
		e->counter--;
		if (!e->counter)
			e->status |= STATUS_COUNT_ZERO;
	}
	else
		e->dma_moved = 1;
	update_drq(e);
	await_req(e, 1);
}

static void connect(Esp53c9x *e)
{
	ScsiTarget *t = e->target[e->bus_id];
	const uint8_t command = e->command[0] & 0x7f;
	e->connected = e->bus_id;
	t->select();
	if (command == CMD_SELECT_ATN || command == CMD_SELECT_ATN_STOP || command == CMD_SELECT_ATN3)
	{
		const unsigned messages = command == CMD_SELECT_ATN3 ? 3 : 1;
		for (unsigned n = 0; n < messages; n++)
			(void)fifo_pop(e);
		e->sequence = 2;
	}
	if (command == CMD_SELECT_ATN_STOP)
	{
		e->operation = OP_SELECT_STOP;
		e->sequence = 1;
		show_phase(e);
		e->req = true;
		finish(e, INT_FUNCTION | INT_BUS_SERVICE);
		return;
	}
	while (t->bus_phase() == ScsiTarget::Phase::COMMAND && e->fifo_count)
		t->put(fifo_pop(e));
	e->sequence = t->bus_phase() == ScsiTarget::Phase::COMMAND ? 3 : 4;
	e->operation = OP_SELECT;
	await_req(e, delay(e, 2));
}

static void on_req(Esp53c9x *e)
{
	ScsiTarget *t = current(e);
	e->req = true;
	e->phase = PHASE_IDLE;
	if (e->operation == OP_COMPLETE)
	{
		finish(e, INT_FUNCTION);
		return;
	}
	if (!t || t->bus_phase() == ScsiTarget::Phase::BUS_FREE)
	{
		e->connected = -1;
		finish(e, INT_DISCONNECT);
		return;
	}
	show_phase(e);
	switch (e->operation)
	{
	case OP_SELECT:
		finish(e, INT_FUNCTION | INT_BUS_SERVICE);
		break;
	case OP_TRANSFER:
		transfer_step(e);
		break;
	case OP_ACCEPTED:
		finish(e, INT_BUS_SERVICE);
		break;
	default:
		break;
	}
}

/* ---------------------------------------------------------------- the target */

static void target_lines(Esp53c9x *e)
{
	if (!e->host)
		return;
	ScsiLines *l = &e->host->lines;
	l->bsy = e->targ;
	l->req = e->targ && e->target_req;
	l->phase = e->target_phase;
	l->target_data = e->target_data;
}

static void target_tell(Esp53c9x *e)
{
	target_lines(e);
	if (e->host)
		e->host->target_changed(e->elapsed);
}

static bool host_atn(const Esp53c9x *e)
{
	return e->targ && e->host && e->host->lines.atn;
}

static void drive_phase(Esp53c9x *e, uint8_t phase)
{
	e->target_phase = phase;
	e->status = (uint8_t)((e->status & ~7) | (phase & 7));
}

/* one REQ/ACK: the target's byte in an input phase of the initiator's, the initiator's into `data` in an output
 * phase; false where no ACK came, REQ then left asserted */
static bool handshake(Esp53c9x *e, uint8_t phase, uint8_t *data)
{
	drive_phase(e, phase);
	if (phase_in(phase))
		e->target_data = *data;
	e->target_req = true;
	target_tell(e);
	if (!e->host || !e->host->lines.ack)
		return false;
	if (!phase_in(phase))
		*data = e->host->lines.data;
	e->target_req = false;
	target_tell(e);
	return true;
}

static void target_release(Esp53c9x *e)
{
	e->target_op = TOP_NONE;
	e->target_req = false;
	if (!e->targ)
		return;
	e->targ = false;
	target_tell(e);
}

static unsigned cdb_length(const Esp53c9x *e, uint8_t first)
{
	switch (first >> 5)
	{
	case 1:
	case 7:
		return 10;
	case 2:
		return (e->config2 & CONFIG2_SCSI2) || (e->config3 & CONFIG3_GROUP2) ? 10 : 6;
	case 5:
		return 12;
	default:
		return 6;
	}
}

static bool valid_group(const Esp53c9x *e, uint8_t first)
{
	const unsigned group = first >> 5;
	return group == 0 || group == 1 || group == 5 || (group == 2 && cdb_length(e, first) == 10);
}

static void target_wait(Esp53c9x *e, unsigned bytes)
{
	set_timer(e, PHASE_TARGET, delay(e, bytes ? bytes : 1));
}

static void target_end(Esp53c9x *e, uint8_t interrupt)
{
	e->target_op = TOP_NONE;
	e->phase = PHASE_IDLE;
	update_drq(e);
	e->interrupt |= interrupt;
	check_irq(e);
}

static uint8_t atn_service(const Esp53c9x *e)
{
	return host_atn(e) ? INT_BUS_SERVICE : 0;
}

/* the command phase into the FIFO, its length from the first byte's group; false where it stalled */
static bool take_cdb(Esp53c9x *e)
{
	uint8_t b = 0;
	if (e->target_left == CDB_FIRST)
	{
		if (!handshake(e, ScsiTarget::Phase::COMMAND, &b))
			return false;
		fifo_push(e, b);
		e->target_left = (uint8_t)(cdb_length(e, b) - 1);
		if (valid_group(e, b))
			e->status |= STATUS_VALID_GROUP;
	}
	while (e->target_left)
	{
		if (!handshake(e, ScsiTarget::Phase::COMMAND, &b))
			return false;
		fifo_push(e, b);
		e->target_left--;
	}
	return true;
}

static void tick_selection(Esp53c9x *e)
{
	uint8_t b = 0;
	if (e->target_step == 0)
	{
		if (!handshake(e, ScsiTarget::Phase::MESSAGE_OUT, &b))
			return;
		fifo_push(e, b);
		e->target_step = 1;
		target_wait(e, 1);
		return;
	}
	if (e->target_step == 1)
	{
		if (host_atn(e) || !(e->fifo[1] & 0x80))
		{
			e->sequence = 0;
			target_end(e, INT_SELECTED_ATN | atn_service(e));
			return;
		}
		e->target_step = 2;
		e->target_left = CDB_FIRST;
	}
	if (!take_cdb(e))
		return;
	e->sequence = 2;
	target_end(e, (e->target_atn ? INT_SELECTED_ATN : INT_SELECTED) | atn_service(e));
}

static void tick_send(Esp53c9x *e)
{
	unsigned n = 0;
	while (e->fifo_count && n < ESP53C9X_FIFO_SIZE)
	{
		uint8_t b = e->fifo[0];
		if (!handshake(e, e->target_phase, &b))
			return;
		(void)fifo_pop(e);
		n++;
	}
	update_drq(e);
	if (n)
		target_wait(e, n);
	else if (!e->dma_command || !e->counter)
		target_end(e, INT_FUNCTION | atn_service(e));
}

static void tick_receive(Esp53c9x *e)
{
	unsigned n = 0;
	while ((e->dma_command ? e->counter : e->target_left) && e->fifo_count < ESP53C9X_FIFO_SIZE && n < ESP53C9X_FIFO_SIZE)
	{
		uint8_t b = 0;
		if (!handshake(e, e->target_phase, &b))
			return;
		fifo_push(e, b);
		n++;
		if (!e->dma_command)
			e->target_left--;
		else if (!--e->counter)
			e->status |= STATUS_COUNT_ZERO;
	}
	update_drq(e);
	if (n)
		target_wait(e, n);
	else if (!(e->dma_command ? e->counter : e->target_left) && !(e->dma_command && e->fifo_count))
		target_end(e, INT_FUNCTION | atn_service(e));
}

/* Disconnect, Terminate and Command Complete: a byte a step from the FIFO, stopping where ATN is raised */
static void tick_sequence(Esp53c9x *e)
{
	if (e->target_step < 2)
	{
		const bool status = e->target_op != TOP_DISCONNECT && e->target_step == 0;
		uint8_t b = e->fifo_count ? e->fifo[0] : 0;
		if (!handshake(e, status ? ScsiTarget::Phase::STATUS : ScsiTarget::Phase::MESSAGE_IN, &b))
			return;
		(void)fifo_pop(e);
		if (host_atn(e))
		{
			e->sequence = e->target_step;
			target_end(e, INT_BUS_SERVICE | INT_FUNCTION);
			return;
		}
		e->target_step++;
		target_wait(e, 1);
		return;
	}
	e->sequence = 2;
	if (e->target_op == TOP_COMPLETE)
	{
		target_end(e, INT_FUNCTION);
		return;
	}
	target_release(e);
	target_end(e, INT_DISCONNECT | INT_FUNCTION);
}

static void target_tick(Esp53c9x *e)
{
	e->phase = PHASE_IDLE;
	switch (e->target_op)
	{
	case TOP_SELECTION:
		tick_selection(e);
		break;
	case TOP_SEND:
		tick_send(e);
		break;
	case TOP_RECEIVE:
		tick_receive(e);
		break;
	case TOP_COMMAND:
		if (take_cdb(e))
		{
			e->sequence = 2;
			target_end(e, INT_FUNCTION | atn_service(e));
		}
		break;
	case TOP_DISCONNECT:
	case TOP_TERMINATE:
	case TOP_COMPLETE:
		tick_sequence(e);
		break;
	default:
		break;
	}
}

/* a DMA byte moved: a transfer waiting on the FIFO goes on */
static void target_kick(Esp53c9x *e)
{
	if ((e->target_op == TOP_SEND || e->target_op == TOP_RECEIVE) && e->phase == PHASE_IDLE)
		target_wait(e, 1);
}

static void target_start(Esp53c9x *e, uint8_t op, uint8_t phase)
{
	e->target_op = op;
	e->target_step = 0;
	e->target_left = op == TOP_COMMAND ? CDB_FIRST : 1;
	if (op == TOP_SEND || op == TOP_RECEIVE || op == TOP_COMMAND)
		drive_phase(e, phase);
	update_drq(e);
	target_wait(e, 1);
}

static void target_command(Esp53c9x *e, uint8_t command)
{
	switch (command)
	{
	case CMD_SEND_MESSAGE: target_start(e, TOP_SEND, ScsiTarget::Phase::MESSAGE_IN); break;
	case CMD_SEND_STATUS: target_start(e, TOP_SEND, ScsiTarget::Phase::STATUS); break;
	case CMD_SEND_DATA: target_start(e, TOP_SEND, ScsiTarget::Phase::DATA_IN); break;
	case CMD_DISCONNECT_SEQUENCE: target_start(e, TOP_DISCONNECT, 0); break;
	case CMD_TERMINATE_SEQUENCE: target_start(e, TOP_TERMINATE, 0); break;
	case CMD_COMPLETE_SEQUENCE: target_start(e, TOP_COMPLETE, 0); break;
	case CMD_RECEIVE_MESSAGE: target_start(e, TOP_RECEIVE, ScsiTarget::Phase::MESSAGE_OUT); break;
	case CMD_RECEIVE_COMMAND: target_start(e, TOP_RECEIVE, ScsiTarget::Phase::COMMAND); break;
	case CMD_RECEIVE_DATA: target_start(e, TOP_RECEIVE, ScsiTarget::Phase::DATA_OUT); break;
	case CMD_RECEIVE_COMMAND_SEQUENCE: target_start(e, TOP_COMMAND, ScsiTarget::Phase::COMMAND); break;
	case CMD_DISCONNECT:
	default:
		target_release(e);
		pop_and_chain(e);
		break;
	}
}

static bool port_free(void *chip)
{
	const Esp53c9x *e = static_cast<const Esp53c9x *>(chip);
	return e->connected < 0 && !e->targ && e->phase == PHASE_IDLE && e->command_count == 0;
}

static int bits_set(uint8_t v)
{
	int n = 0;
	for (; v; v &= v - 1)
		n++;
	return n;
}

/* a selection on the lines: answered with BSY where selection is enabled, the chip is free and its own ID is among
 * no more than two set; the FIFO then takes the IDs, the message (or a null byte without ATN) and the CDB */
static void port_select(void *chip, uint64_t)
{
	Esp53c9x *e = static_cast<Esp53c9x *>(chip);
	const ScsiLines *l = e->host ? &e->host->lines : nullptr;
	if (!l || !l->sel || !e->selectable || !port_free(e))
		return;
	if (!(l->data >> (e->config1 & 7) & 1) || bits_set(l->data) > 2)
		return;
	e->targ = true;
	e->selectable = false;
	e->locked = true;
	e->fifo_count = 0;
	fifo_push(e, l->data);
	e->target_atn = l->atn;
	e->target_op = TOP_SELECTION;
	e->target_req = false;
	if (l->atn)
		e->target_step = 0;
	else
	{
		fifo_push(e, 0x00);
		e->target_step = 2;
		e->target_left = CDB_FIRST;
	}
	drive_phase(e, l->atn ? ScsiTarget::Phase::MESSAGE_OUT : ScsiTarget::Phase::COMMAND);
	target_lines(e);
	update_drq(e);
	target_wait(e, 1);
}

static void initiator_command(Esp53c9x *e, uint8_t command)
{
	ScsiTarget *t = current(e);
	switch (command)
	{
	case CMD_TRANSFER:
	case CMD_TRANSFER_PAD:
		e->operation = OP_TRANSFER;
		e->transfer_phase = t->bus_phase();
		e->dma_length = e->dma_command ? e->counter : 1;
		e->dma_moved = 0;
		e->status &= ~STATUS_COUNT_ZERO;
		update_drq(e);
		transfer_step(e);
		break;
	case CMD_COMPLETE:
		e->operation = OP_COMPLETE;
		if (t->bus_phase() == ScsiTarget::Phase::STATUS)
			fifo_push(e, t->get());
		if (t->bus_phase() == ScsiTarget::Phase::MESSAGE_IN)
		{
			e->status = (e->status & ~7) | ScsiTarget::Phase::MESSAGE_IN;
			fifo_push(e, t->get());
		}
		e->phase = PHASE_REQ;
		e->timer = delay(e, 4);
		break;
	case CMD_ACCEPTED:
		e->operation = OP_ACCEPTED;
		e->phase = PHASE_REQ;
		e->timer = delay(e, 4);
		break;
	default:
		pop_and_chain(e);
		break;
	}
}

static void load_counter(Esp53c9x *e)
{
	e->counter = e->transfer_count & e->counter_mask;
	e->status &= ~STATUS_COUNT_ZERO;
	if (!e->counter_high_written && (e->config2 & CONFIG2_FEATURES) && (e->command[0] & 0x7f) == CMD_NOP)
		e->counter = (1u << 23) | (FAMILY_ID << 19) | (REVISION << 16) | (e->counter & 0xffff);
}

static void pop_and_chain(Esp53c9x *e)
{
	if (!e->command_count)
		return;
	e->command_count--;
	if (e->command_count)
	{
		e->command[0] = e->command[1];
		start_command(e);
	}
}

static bool valid_command(const Esp53c9x *e, uint8_t command)
{
	const unsigned sub = command & 15;
	switch ((command >> 4) & 7)
	{
	case 0: return sub <= 3 || (sub == 4 && e->targ);
	case 1: return e->connected >= 0 && !e->targ && (sub <= 2 || sub == 8 || sub == 0xa || sub == 0xb);
	case 2: return e->targ && sub <= 0xb && sub != 6;
	case 4: return e->connected < 0 && (e->targ ? sub == 5 : sub <= 6);
	default: return false;
	}
}

static void begin_selection(Esp53c9x *e)
{
	e->selectable = false;
	e->sequence = 0;
	set_timer(e, PHASE_ARBITRATE, delay(e, 11));
}

static void start_command(Esp53c9x *e)
{
	const uint8_t command = e->command[0] & 0x7f;
	if (!valid_command(e, command))
	{
		e->interrupt |= INT_ILLEGAL;
		check_irq(e);
		return;
	}
	e->dma_command = (e->command[0] & 0x80) != 0;
	if (e->dma_command)
		load_counter(e);
	else
		e->counter = 0;

	switch (command)
	{
	case CMD_NOP:
	case CMD_FLUSH_FIFO + 0:
		if (command == CMD_FLUSH_FIFO)
			e->fifo_count = 0;
		pop_and_chain(e);
		break;
	case CMD_RESET:
		chip_reset(e);
		break;
	case CMD_RESET_BUS:
		set_timer(e, PHASE_BUS_RESET, delay(e, 130));
		break;
	case CMD_RESELECT:
	case CMD_SELECT:
	case CMD_SELECT_ATN:
	case CMD_SELECT_ATN_STOP:
	case CMD_SELECT_ATN3:
		begin_selection(e);
		break;
	case CMD_TARGET_ABORT_DMA:
		pop_and_chain(e);
		break;
	case CMD_ENABLE_SELECTION:
		e->selectable = true;
		pop_and_chain(e);
		break;
	case CMD_DISABLE_SELECTION:
		if (!e->targ)
		{
			e->selectable = false;
			e->interrupt |= INT_FUNCTION;
			check_irq(e);
		}
		pop_and_chain(e);
		break;
	default:
		if ((command >> 4) == 1)
			initiator_command(e, command);
		else if ((command >> 4) == 2)
			target_command(e, command);
		break;
	}
}

static void phase_done(Esp53c9x *e)
{
	switch (e->phase)
	{
	case PHASE_BUS_RESET:
		e->phase = PHASE_IDLE;
		target_reset(e);
		for (unsigned id = 0; id < ESP53C9X_TARGETS; id++)
			if (e->target[id])
				e->target[id]->reset();
		e->connected = -1;
		e->operation = OP_NONE;
		update_drq(e);
		e->command[0] = e->command[1] = 0;
		e->command_count = 0;
		if (!(e->config1 & CONFIG1_RESET_INTERRUPT_DISABLE))
		{
			e->interrupt |= INT_SCSI_RESET;
			check_irq(e);
		}
		break;
	case PHASE_ARBITRATE:
		set_timer(e, PHASE_SELECT, delay(e, 6));
		break;
	case PHASE_SELECT:
		set_timer(e, PHASE_ADDRESS, 4);
		break;
	case PHASE_ADDRESS:
		if (e->target[e->bus_id] && e->bus_id != (e->config1 & 7))
			connect(e);
		else
			set_timer(e, PHASE_RELEASE, delay(e, 2));
		break;
	case PHASE_REQ:
		on_req(e);
		break;
	case PHASE_TARGET:
		target_tick(e);
		break;
	case PHASE_RELEASE:
		set_timer(e, PHASE_WAIT, e->fast_selection_timeout ? delay(e, 1) : delay(e, 8192u * e->select_timeout));
		break;
	case PHASE_WAIT:
		set_timer(e, PHASE_ABORT, delay(e, 1000));
		break;
	case PHASE_ABORT:
		e->phase = PHASE_IDLE;
		e->interrupt |= INT_DISCONNECT;
		e->command[0] = e->command[1] = 0;
		e->command_count = 0;
		check_irq(e);
		break;
	default:
		e->phase = PHASE_IDLE;
		break;
	}
}

static void pass(Esp53c9x *e, uint64_t clocks)
{
	const uint64_t scaled = clocks * 1000000000u + e->ns_rest;
	const uint64_t ns = scaled / e->clock;
	e->ns_rest = scaled % e->clock;
	e->elapsed += clocks;
	for (int id = 0; id < ESP53C9X_TARGETS; id++)
		if (e->target[id])
			e->target[id]->advance(ns);
}

void Esp53c9x::advance(uint64_t clocks)
{
	while (phase != PHASE_IDLE && clocks)
	{
		if (clocks < timer)
		{
			timer -= clocks;
			pass(this, clocks);
			return;
		}
		clocks -= timer;
		pass(this, timer);
		timer = 0;
		phase_done(this);
	}
	pass(this, clocks);
}

uint64_t Esp53c9x::next_event() const
{
	return phase != PHASE_IDLE ? timer : UINT64_MAX;
}

void Esp53c9x::set_fast_selection_timeout(bool fast)
{
	fast_selection_timeout = fast;
}


static uint8_t read_register(const Esp53c9x *e, unsigned reg)
{
	switch (reg)
	{
	case 0: return e->counter;
	case 1: return e->counter >> 8;
	case 3: return e->command[0];
	case 4: return (e->irq ? STATUS_INTERRUPT : 0) | e->status;
	case 5: return e->interrupt;
	case 6: return e->sequence;
	case 7: return e->fifo_count;
	case 8: return e->config1;
	case 0xb: return e->config2;
	case 0xc: return e->config3;
	case 0xd: return e->config4;
	case 0xe: return e->counter >> 16;
	default: return 0;
	}
}

uint8_t Esp53c9x::peek(unsigned reg) const
{
	reg &= 15;
	return reg == 2 ? (fifo_count ? fifo[0] : 0) : read_register(this, reg);
}

uint8_t Esp53c9x::read(unsigned reg)
{
	reg &= 15;
	switch (reg)
	{
	case 2:
	{
		const uint8_t data = fifo_pop(this);
		update_drq(this);
		return data;
	}
	case 4:
	{
		const uint8_t data = read_register(this, reg);
		if (irq)
			status &= (uint8_t)~(STATUS_GROSS_ERROR | STATUS_PARITY | STATUS_COUNT_TERMINATED);
		return data;
	}
	case 5:
	{
		const uint8_t data = interrupt;
		locked = false;
		if (irq)
		{
			status &= (uint8_t)~(STATUS_GROSS_ERROR | STATUS_PARITY | STATUS_COUNT_TERMINATED);
			interrupt = 0;
			sequence = 0;
		}
		check_irq(this);
		if (data)
			pop_and_chain(this);
		return data;
	}
	default:
		return read_register(this, reg);
	}
}

void Esp53c9x::write(unsigned reg, uint8_t data)
{
	if (locked)
		return;
	switch (reg & 15)
	{
	case 0: transfer_count = (transfer_count & ~0xffu) | data; break;
	case 1: transfer_count = (transfer_count & ~0xff00u) | ((uint32_t)data << 8); break;
	case 2:
		fifo_push(this, data);
		update_drq(this);
		break;
	case 3:
		if (command_count == 2)
		{
			status |= STATUS_GROSS_ERROR;
			check_irq(this);
			break;
		}
		if ((data & 0x7f) == CMD_RESET || (data & 0x7f) == CMD_RESET_BUS)
			command_count = 0;
		if (data == CMD_TARGET_ABORT_DMA && command_count && (target_op == TOP_SEND || target_op == TOP_RECEIVE)
		    && dma_command)
		{
			if (command_count == 2)
			{
				status |= STATUS_GROSS_ERROR;
				command_count = 1;
			}
			target_end(this, INT_FUNCTION);
			break;
		}
		command[command_count++] = data;
		if (command_count == 1)
			start_command(this);
		break;
	case 4: bus_id = data & 7; break;
	case 5: select_timeout = data; break;
	case 6: sync_period = data & 0x1f; break;
	case 7: sync_offset = data & 0x0f; break;
	case 8:
		config1 = data;
		if (data & 8)
			test_mode = true;
		break;
	case 9: clock_factor = data & 7; break;
	case 0xa: break;
	case 0xb:
		config2 = data;
		counter_mask = (data & CONFIG2_FEATURES) ? 0xffffffu : 0xffffu;
		break;
	case 0xc: config3 = data; break;
	case 0xd: config4 = data; break;
	case 0xe:
		transfer_count = (transfer_count & ~0xff0000u) | ((uint32_t)data << 16);
		counter_high_written = true;
		break;
	case 0xf: fifo_align = data; break;
	}
}

static void count_dma(Esp53c9x *e)
{
	if (e->operation == OP_TRANSFER && e->dma_command)
	{
		e->dma_moved++;
		if (e->phase == PHASE_IDLE)
			transfer_step(e);
	}
	update_drq(e);
}

uint8_t Esp53c9x::dma_read()
{
	const uint8_t data = fifo_pop(this);
	if (target_op == TOP_RECEIVE)
		target_kick(this);
	count_dma(this);
	return data;
}

void Esp53c9x::dma_write(uint8_t data)
{
	fifo_push(this, data);
	if (target_op == TOP_SEND && dma_command && counter)
	{
		if (!--counter)
			status |= STATUS_COUNT_ZERO;
		target_kick(this);
	}
	count_dma(this);
}

void Esp53c9x::attach_host(ScsiHost *initiator)
{
	if (host && host != initiator)
		host->bus_reset();
	host = initiator;
	target_lines(this);
}

ScsiHost::Port Esp53c9x::host_port()
{
	return ScsiHost::Port{ port_free, port_select, this };
}

void Esp53c9x::state(StateRegistry *reg)
{
	reg->array(1, command);
	reg->var(2, command_count);
	reg->var(3, config1);
	reg->var(4, config2);
	reg->var(5, config3);
	reg->var(6, config4);
	reg->var(7, status);
	reg->var(8, interrupt);
	reg->var(9, sequence);
	reg->var(10, clock_factor);
	reg->var(11, sync_period);
	reg->var(12, sync_offset);
	reg->var(13, bus_id);
	reg->var(14, select_timeout);
	reg->var(15, fifo_align);
	reg->array(16, fifo);
	reg->var(17, fifo_count);
	reg->var(18, transfer_count);
	reg->var(19, counter);
	reg->var(20, counter_mask);
	reg->flag(21, counter_high_written);
	reg->flag(22, irq);
	reg->flag(23, test_mode);
	reg->flag(24, dma_command);
	reg->var(25, phase);
	reg->var(26, timer);
	reg->var(27, connected);
	reg->var(28, operation);
	reg->var(29, transfer_phase);
	reg->flag(30, req);
	reg->flag(31, drq);
	reg->var(32, dma_length);
	reg->var(33, dma_moved);
	reg->var(34, ns_rest);
	reg->flag(state_hint(35), selectable);
	reg->flag(state_hint(36), targ);
	reg->flag(state_hint(37), locked);
	reg->var(state_hint(38), target_op);
	reg->var(state_hint(39), target_step);
	reg->var(state_hint(40), target_left);
	reg->var(state_hint(41), target_phase);
	reg->var(state_hint(42), target_data);
	reg->flag(state_hint(43), target_req);
	reg->flag(state_hint(44), target_atn);
}
}
