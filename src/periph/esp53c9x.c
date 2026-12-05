#include <string.h>
#include "periph/esp53c9x.h"
#include "core/state.h"

enum
{
	STATUS_GROSS_ERROR = 0x40,
	STATUS_PARITY = 0x20,
	STATUS_COUNT_ZERO = 0x10,
	STATUS_COUNT_TERMINATED = 0x08,
	STATUS_INTERRUPT = 0x80,

	INT_SCSI_RESET = 0x80,
	INT_ILLEGAL = 0x40,
	INT_DISCONNECT = 0x20,
	INT_BUS_SERVICE = 0x10,
	INT_FUNCTION = 0x08
};

enum
{
	CMD_NOP = 0x00,
	CMD_FLUSH_FIFO = 0x01,
	CMD_RESET = 0x02,
	CMD_RESET_BUS = 0x03,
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
	CMD_SELECT_ATN3 = 0x46
};

enum
{
	CONFIG1_RESET_INTERRUPT_DISABLE = 0x40,
	CONFIG2_FEATURES = 0x40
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
	PHASE_REQ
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

#define FAMILY_ID 4u
#define REVISION 2u

void esp53c9x_init(esp53c9x_t *e, uint32_t clock, esp53c9x_irq_fn irq_fn, void *user)
{
	memset(e, 0, sizeof(*e));
	e->clock = clock;
	e->irq_fn = irq_fn;
	e->user = user;
	e->connected = -1;
	esp53c9x_reset(e);
}

void esp53c9x_set_drq(esp53c9x_t *e, esp53c9x_drq_fn drq_fn)
{
	e->drq_fn = drq_fn;
}

void esp53c9x_attach(esp53c9x_t *e, unsigned id, scsi_target_t *target)
{
	if (id >= ESP53C9X_TARGETS || e->target[id] == target)
		return;
	if (e->connected == (int8_t)id)
		e->connected = -1;
	e->target[id] = target;
}

static void check_irq(esp53c9x_t *e)
{
	const bool irq = e->interrupt != 0;
	if (irq != e->irq)
	{
		e->irq = irq;
		if (e->irq_fn)
			e->irq_fn(e->user, irq);
	}
}

static void update_drq(esp53c9x_t *e);

static void chip_reset(esp53c9x_t *e)
{
	e->config4 = 0;
	e->config3 = 0;
	e->config2 = 0;
	e->counter_high_written = false;
	memset(e->fifo, 0, sizeof(e->fifo));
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

void esp53c9x_reset(esp53c9x_t *e)
{
	e->config1 = 0;
	e->bus_id = 0;
	e->select_timeout = 0;
	e->fifo_align = 0;
	e->connected = -1;
	e->req = false;
	chip_reset(e);
}

static uint64_t delay(const esp53c9x_t *e, unsigned units)
{
	return (uint64_t)units * (e->clock_factor ? e->clock_factor : 8);
}

static void set_timer(esp53c9x_t *e, uint8_t phase, uint64_t clocks)
{
	e->phase = phase;
	e->timer = clocks ? clocks : 1;
}

static void pop_and_chain(esp53c9x_t *e);

static void start_command(esp53c9x_t *e);

static uint8_t fifo_pop(esp53c9x_t *e)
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

static void fifo_push(esp53c9x_t *e, uint8_t data)
{
	if (e->fifo_count != ESP53C9X_FIFO_SIZE)
		e->fifo[e->fifo_count++] = data;
}

static scsi_target_t *current(const esp53c9x_t *e)
{
	return e->connected >= 0 ? e->target[e->connected] : NULL;
}

static bool phase_in(uint8_t phase)
{
	return (phase & 1) != 0;
}

static void update_drq(esp53c9x_t *e)
{
	bool want = false;
	if (e->operation == OP_TRANSFER && e->dma_command && e->dma_moved < e->dma_length)
		want = phase_in(e->transfer_phase) ? e->fifo_count > 0 : e->fifo_count < ESP53C9X_FIFO_SIZE;
	if (want != e->drq)
	{
		e->drq = want;
		if (e->drq_fn)
			e->drq_fn(e->user, want);
	}
}

static void show_phase(esp53c9x_t *e)
{
	const scsi_target_t *t = current(e);
	if (t && scsi_target_phase(t) != SCSI_BUS_FREE)
		e->status = (uint8_t)((e->status & ~7) | (scsi_target_phase(t) & 7));
}

static uint64_t clocks_ns(const esp53c9x_t *e, uint32_t ns)
{
	return (uint64_t)ns * e->clock / 1000000000u;
}

static void await_req(esp53c9x_t *e, uint64_t least)
{
	const scsi_target_t *t = current(e);
	uint64_t c = t ? clocks_ns(e, scsi_target_wait_ns(t)) : 0;
	if (c < least)
		c = least;
	e->req = false;
	e->phase = PHASE_REQ;
	e->timer = c ? c : 1;
}

static void finish(esp53c9x_t *e, uint8_t interrupt)
{
	e->operation = OP_NONE;
	e->phase = PHASE_IDLE;
	update_drq(e);
	e->interrupt |= interrupt;
	check_irq(e);
}

static void transfer_step(esp53c9x_t *e)
{
	scsi_target_t *t = current(e);
	if (!t || !e->req || e->operation != OP_TRANSFER)
		return;
	const uint8_t phase = (uint8_t)scsi_target_phase(t);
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
		fifo_push(e, scsi_target_get(t));
	}
	else
	{
		if (e->dma_command && !e->fifo_count)
			return;
		scsi_target_put(t, fifo_pop(e));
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

static void connect(esp53c9x_t *e)
{
	scsi_target_t *t = e->target[e->bus_id];
	const uint8_t command = e->command[0] & 0x7f;
	e->connected = (int8_t)e->bus_id;
	scsi_target_select(t);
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
	while (scsi_target_phase(t) == SCSI_COMMAND && e->fifo_count)
		scsi_target_put(t, fifo_pop(e));
	e->sequence = scsi_target_phase(t) == SCSI_COMMAND ? 3 : 4;
	e->operation = OP_SELECT;
	await_req(e, delay(e, 2));
}

static void on_req(esp53c9x_t *e)
{
	scsi_target_t *t = current(e);
	e->req = true;
	e->phase = PHASE_IDLE;
	if (e->operation == OP_COMPLETE)
	{
		finish(e, INT_FUNCTION);
		return;
	}
	if (!t || scsi_target_phase(t) == SCSI_BUS_FREE)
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

static void initiator_command(esp53c9x_t *e, uint8_t command)
{
	scsi_target_t *t = current(e);
	switch (command)
	{
	case CMD_TRANSFER:
	case CMD_TRANSFER_PAD:
		e->operation = OP_TRANSFER;
		e->transfer_phase = (uint8_t)scsi_target_phase(t);
		e->dma_length = e->dma_command ? e->counter : 1;
		e->dma_moved = 0;
		e->status &= (uint8_t)~STATUS_COUNT_ZERO;
		update_drq(e);
		transfer_step(e);
		break;
	case CMD_COMPLETE:
		e->operation = OP_COMPLETE;
		if (scsi_target_phase(t) == SCSI_STATUS)
			fifo_push(e, scsi_target_get(t));
		if (scsi_target_phase(t) == SCSI_MESSAGE_IN)
		{
			e->status = (uint8_t)((e->status & ~7) | SCSI_MESSAGE_IN);
			fifo_push(e, scsi_target_get(t));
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

static void load_counter(esp53c9x_t *e)
{
	e->counter = e->transfer_count & e->counter_mask;
	e->status &= (uint8_t)~STATUS_COUNT_ZERO;
	if (!e->counter_high_written && (e->config2 & CONFIG2_FEATURES) && (e->command[0] & 0x7f) == CMD_NOP)
		e->counter = (1u << 23) | (FAMILY_ID << 19) | (REVISION << 16) | (e->counter & 0xffff);
}

static void pop_and_chain(esp53c9x_t *e)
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

static bool valid_command(const esp53c9x_t *e, uint8_t command)
{
	const unsigned sub = command & 15;
	switch ((command >> 4) & 7)
	{
	case 0: return sub <= 3;
	case 1: return e->connected >= 0 && (sub <= 2 || sub == 8 || sub == 0xa || sub == 0xb);
	case 4: return e->connected < 0 && sub <= 6;
	default: return false;
	}
}

static void begin_selection(esp53c9x_t *e)
{
	e->sequence = 0;
	set_timer(e, PHASE_ARBITRATE, delay(e, 11));
}

static void start_command(esp53c9x_t *e)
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
	case CMD_ENABLE_SELECTION:
		pop_and_chain(e);
		break;
	case CMD_DISABLE_SELECTION:
		e->interrupt |= INT_FUNCTION;
		check_irq(e);
		pop_and_chain(e);
		break;
	default:
		if ((command >> 4) == 1)
			initiator_command(e, command);
		break;
	}
}

static void phase_done(esp53c9x_t *e)
{
	switch (e->phase)
	{
	case PHASE_BUS_RESET:
		e->phase = PHASE_IDLE;
		for (unsigned id = 0; id < ESP53C9X_TARGETS; id++)
			if (e->target[id])
				scsi_target_reset(e->target[id]);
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

static void pass(esp53c9x_t *e, uint64_t clocks)
{
	const uint64_t scaled = clocks * 1000000000u + e->ns_rest;
	const uint64_t ns = scaled / e->clock;
	e->ns_rest = scaled % e->clock;
	for (int id = 0; id < ESP53C9X_TARGETS; id++)
		if (e->target[id])
			scsi_target_advance(e->target[id], ns);
}

void esp53c9x_advance(esp53c9x_t *e, uint64_t clocks)
{
	while (e->phase != PHASE_IDLE && clocks)
	{
		if (clocks < e->timer)
		{
			e->timer -= clocks;
			pass(e, clocks);
			return;
		}
		clocks -= e->timer;
		pass(e, e->timer);
		e->timer = 0;
		phase_done(e);
	}
	pass(e, clocks);
}

uint64_t esp53c9x_next_event(const esp53c9x_t *e)
{
	return e->phase != PHASE_IDLE ? e->timer : UINT64_MAX;
}

void esp53c9x_set_fast_selection_timeout(esp53c9x_t *e, bool fast)
{
	e->fast_selection_timeout = fast;
}


static uint8_t read_register(const esp53c9x_t *e, unsigned reg)
{
	switch (reg)
	{
	case 0: return (uint8_t)e->counter;
	case 1: return (uint8_t)(e->counter >> 8);
	case 3: return e->command[0];
	case 4: return (uint8_t)((e->irq ? STATUS_INTERRUPT : 0) | e->status);
	case 5: return e->interrupt;
	case 6: return e->sequence;
	case 7: return e->fifo_count;
	case 8: return e->config1;
	case 0xb: return e->config2;
	case 0xc: return e->config3;
	case 0xd: return e->config4;
	case 0xe: return (uint8_t)(e->counter >> 16);
	default: return 0;
	}
}

uint8_t esp53c9x_peek(const esp53c9x_t *e, unsigned reg)
{
	reg &= 15;
	return reg == 2 ? (e->fifo_count ? e->fifo[0] : 0) : read_register(e, reg);
}

uint8_t esp53c9x_read(esp53c9x_t *e, unsigned reg)
{
	reg &= 15;
	switch (reg)
	{
	case 2:
	{
		const uint8_t data = fifo_pop(e);
		update_drq(e);
		return data;
	}
	case 4:
	{
		const uint8_t data = read_register(e, reg);
		if (e->irq)
			e->status &= (uint8_t)~(STATUS_GROSS_ERROR | STATUS_PARITY | STATUS_COUNT_TERMINATED);
		return data;
	}
	case 5:
	{
		const uint8_t data = e->interrupt;
		if (e->irq)
		{
			e->status &= (uint8_t)~(STATUS_GROSS_ERROR | STATUS_PARITY | STATUS_COUNT_TERMINATED);
			e->interrupt = 0;
			e->sequence = 0;
		}
		check_irq(e);
		if (data)
			pop_and_chain(e);
		return data;
	}
	default:
		return read_register(e, reg);
	}
}

void esp53c9x_write(esp53c9x_t *e, unsigned reg, uint8_t data)
{
	switch (reg & 15)
	{
	case 0: e->transfer_count = (e->transfer_count & ~0xffu) | data; break;
	case 1: e->transfer_count = (e->transfer_count & ~0xff00u) | ((uint32_t)data << 8); break;
	case 2:
		fifo_push(e, data);
		update_drq(e);
		break;
	case 3:
		if (e->command_count == 2)
		{
			e->status |= STATUS_GROSS_ERROR;
			check_irq(e);
			break;
		}
		if ((data & 0x7f) == CMD_RESET || (data & 0x7f) == CMD_RESET_BUS)
			e->command_count = 0;
		e->command[e->command_count++] = data;
		if (e->command_count == 1)
			start_command(e);
		break;
	case 4: e->bus_id = data & 7; break;
	case 5: e->select_timeout = data; break;
	case 6: e->sync_period = data & 0x1f; break;
	case 7: e->sync_offset = data & 0x0f; break;
	case 8:
		e->config1 = data;
		if (data & 8)
			e->test_mode = true;
		break;
	case 9: e->clock_factor = data & 7; break;
	case 0xa: break;
	case 0xb:
		e->config2 = data;
		e->counter_mask = (data & CONFIG2_FEATURES) ? 0xffffffu : 0xffffu;
		break;
	case 0xc: e->config3 = data; break;
	case 0xd: e->config4 = data; break;
	case 0xe:
		e->transfer_count = (e->transfer_count & ~0xff0000u) | ((uint32_t)data << 16);
		e->counter_high_written = true;
		break;
	case 0xf: e->fifo_align = data; break;
	}
}

static void dma_moved(esp53c9x_t *e)
{
	if (e->operation == OP_TRANSFER && e->dma_command)
	{
		e->dma_moved++;
		if (e->phase == PHASE_IDLE)
			transfer_step(e);
	}
	update_drq(e);
}

uint8_t esp53c9x_dma_read(esp53c9x_t *e)
{
	const uint8_t data = fifo_pop(e);
	dma_moved(e);
	return data;
}

void esp53c9x_dma_write(esp53c9x_t *e, uint8_t data)
{
	fifo_push(e, data);
	dma_moved(e);
}

void esp53c9x_state(esp53c9x_t *e, state_registry_t *reg)
{
	state_array(reg, 1, e->command);
	state_var(reg, 2, e->command_count);
	state_var(reg, 3, e->config1);
	state_var(reg, 4, e->config2);
	state_var(reg, 5, e->config3);
	state_var(reg, 6, e->config4);
	state_var(reg, 7, e->status);
	state_var(reg, 8, e->interrupt);
	state_var(reg, 9, e->sequence);
	state_var(reg, 10, e->clock_factor);
	state_var(reg, 11, e->sync_period);
	state_var(reg, 12, e->sync_offset);
	state_var(reg, 13, e->bus_id);
	state_var(reg, 14, e->select_timeout);
	state_var(reg, 15, e->fifo_align);
	state_array(reg, 16, e->fifo);
	state_var(reg, 17, e->fifo_count);
	state_var(reg, 18, e->transfer_count);
	state_var(reg, 19, e->counter);
	state_var(reg, 20, e->counter_mask);
	state_bool(reg, 21, e->counter_high_written);
	state_bool(reg, 22, e->irq);
	state_bool(reg, 23, e->test_mode);
	state_bool(reg, 24, e->dma_command);
	state_var(reg, 25, e->phase);
	state_var(reg, 26, e->timer);
	state_var(reg, 27, e->connected);
	state_var(reg, 28, e->operation);
	state_var(reg, 29, e->transfer_phase);
	state_bool(reg, 30, e->req);
	state_bool(reg, 31, e->drq);
	state_var(reg, 32, e->dma_length);
	state_var(reg, 33, e->dma_moved);
	state_var(reg, 34, e->ns_rest);
}
