#include <string.h>
#include "periph/mb89352.h"
#include "core/state.h"

enum { REG_BDID, REG_SCTL, REG_SCMD, REG_TMOD, REG_INTS, REG_PSNS, REG_SSTS, REG_SERR, REG_PCTL, REG_MBC, REG_DREG,
	REG_TEMP, REG_TCH, REG_TCM, REG_TCL, REG_EXBF };

enum
{
	SCTL_RESET = 0x80, SCTL_CONTROL_RESET = 0x40, SCTL_DIAGNOSTIC = 0x20, SCTL_ARBITRATION = 0x10, SCTL_INT = 0x01
};

enum
{
	CMD_BUS_RELEASE = 0, CMD_SELECT = 1, CMD_RESET_ATN = 2, CMD_SET_ATN = 3, CMD_TRANSFER = 4, CMD_TRANSFER_PAUSE = 5,
	CMD_RESET_ACK = 6, CMD_SET_ACK = 7
};

enum { SCMD_RST = 0x10, SCMD_PROGRAM = 0x04, SCMD_PADDING = 0x01 };

enum
{
	INT_DISCONNECTED = 0x20, INT_COMPLETE = 0x10, INT_SERVICE = 0x08, INT_TIME_OUT = 0x04, INT_HARDWARE = 0x02
};

enum
{
	SSTS_INIT = 0x80, SSTS_BUSY = 0x20, SSTS_TRANSFER = 0x10, SSTS_RESET = 0x08, SSTS_TC_ZERO = 0x04, SSTS_FULL = 0x02,
	SSTS_EMPTY = 0x01
};

enum { PSNS_REQ = 0x80, PSNS_ACK = 0x40, PSNS_ATN = 0x20, PSNS_SEL = 0x10, PSNS_BSY = 0x08 };

/* a Select: waiting out the bus-free delay and the arbitration, then the selection waiting for an answer, then its
 * time-out raised and held until the program resets it */
enum { SEL_NONE, SEL_ARBITRATE, SEL_WAIT, SEL_TIMED_OUT };

#define BYTE_CLOCKS 3u

static uint64_t spc_clocks(const mb89352_t *m, uint64_t clocks)
{
	return clocks * m->clock / m->spc_clock;
}

/* ---------------------------------------------------------------- the bus */

static scsi_target_t *target(const mb89352_t *m)
{
	return m->connected >= 0 ? m->target[m->connected] : NULL;
}

static uint8_t bus_phase(const mb89352_t *m)
{
	const scsi_target_t *t = target(m);
	return t ? (uint8_t)scsi_target_phase(t) : SCSI_BUS_FREE;
}

static bool requesting(const mb89352_t *m, uint64_t now)
{
	return target(m) && !m->ack && !m->hold && bus_phase(m) != SCSI_BUS_FREE && now >= m->req_at;
}

/* the targets' time follows the board's */
static void pass(mb89352_t *m, uint64_t now)
{
	if (now <= m->last)
		return;
	const uint64_t scaled = (now - m->last) * 1000000000u + m->ns_rest;
	const uint64_t ns = scaled / m->clock;
	m->ns_rest = scaled % m->clock;
	m->last = now;
	for (unsigned id = 0; id < MB89352_TARGETS; id++)
		if (m->target[id])
			scsi_target_advance(m->target[id], ns);
}

static void await_req(mb89352_t *m, uint64_t now)
{
	const scsi_target_t *t = target(m);
	const uint64_t wait = t ? (uint64_t)scsi_target_wait_ns(t) * m->clock / 1000000000u : 0;
	const uint64_t least = spc_clocks(m, BYTE_CLOCKS);
	m->req_at = now + (wait > least ? wait : least);
}

/* ---------------------------------------------------------------- the lines */

static void lines(mb89352_t *m)
{
	const bool intr = m->ints && (m->sctl & SCTL_INT) && !(m->sctl & SCTL_RESET);
	if (intr != m->intr)
	{
		m->intr = intr;
		if (m->link.intr)
			m->link.intr(m->link.user, intr);
	}
	bool dreq = false;
	if (!m->program && (m->transfer || m->hold))
	{
		if (m->transfer_phase & 1)
			dreq = m->fifo_count > 0;
		else
			dreq = m->transfer && m->fifo_count < MB89352_FIFO && m->tc > m->fifo_count;
	}
	if (dreq != m->dreq)
	{
		m->dreq = dreq;
		if (m->link.dreq)
			m->link.dreq(m->link.user, dreq);
	}
}

/* ---------------------------------------------------------------- the FIFO */

static void fifo_push(mb89352_t *m, uint8_t data)
{
	if (m->fifo_count == MB89352_FIFO)
		return;
	m->fifo[(m->fifo_head + m->fifo_count) % MB89352_FIFO] = data;
	m->fifo_count++;
}

static uint8_t fifo_pop(mb89352_t *m)
{
	if (!m->fifo_count)
		return 0;
	const uint8_t data = m->fifo[m->fifo_head];
	m->fifo_head = (uint8_t)((m->fifo_head + 1) % MB89352_FIFO);
	m->fifo_count--;
	return data;
}

/* ---------------------------------------------------------------- reset */

static void disconnect(mb89352_t *m)
{
	m->connected = -1;
	m->ack = false;
	m->hold = false;
	m->transfer = false;
}

static void chip_reset(mb89352_t *m)
{
	m->ints = 0;
	m->serr = 0;
	m->fifo_head = m->fifo_count = 0;
	m->select = SEL_NONE;
	m->atn = false;
	disconnect(m);
}

void mb89352_init(mb89352_t *m, uint32_t clock, uint32_t spc_clock, const mb89352_link_t *link)
{
	memset(m, 0, sizeof(*m));
	m->clock = clock;
	m->spc_clock = spc_clock ? spc_clock : 8000000u;
	if (link)
		m->link = *link;
	m->connected = -1;
	m->sctl = SCTL_RESET;
	chip_reset(m);
}

void mb89352_reset(mb89352_t *m, uint64_t now)
{
	pass(m, now);
	m->sctl = SCTL_RESET;
	m->scmd = 0;
	chip_reset(m);
	lines(m);
}

void mb89352_attach(mb89352_t *m, unsigned id, scsi_target_t *t)
{
	if (id >= MB89352_TARGETS || m->target[id] == t)
		return;
	if (m->connected == (int8_t)id)
		disconnect(m);
	m->target[id] = t;
}

/* ---------------------------------------------------------------- selection */

/* the time-out: (N × 256 + 15) × 2 clocks for TCH:TCM = N, none for N = 0; a restart after a time-out, N × 2 */
static uint64_t selection_time(const mb89352_t *m, bool restart)
{
	if (restart)
		return spc_clocks(m, (uint64_t)m->tc * 2);
	const uint64_t n = m->tc >> 8;
	return n ? spc_clocks(m, (n * 256 + 15) * 2) : UINT64_MAX;
}

static int selected_id(const mb89352_t *m)
{
	const uint8_t ids = (uint8_t)(m->temp_out & ~(1u << m->bdid));
	for (int id = 0; id < MB89352_TARGETS; id++)
		if ((ids >> id) & 1)
			return id;
	return -1;
}

static void select_step(mb89352_t *m, uint64_t now)
{
	if (m->select == SEL_ARBITRATE)
	{
		const int id = selected_id(m);
		if (id >= 0 && m->target[id])
		{
			scsi_target_t *t = m->target[id];
			m->select = SEL_NONE;
			m->connected = (int8_t)id;
			scsi_target_select(t);
			if (m->atn)
				t->phase = SCSI_MESSAGE_OUT;
			m->ints |= INT_COMPLETE;
			await_req(m, now);
			return;
		}
		m->select = SEL_WAIT;
		const uint64_t wait = selection_time(m, false);
		m->select_at = wait == UINT64_MAX ? UINT64_MAX : now + wait;
		return;
	}
	if (m->select == SEL_WAIT)
	{
		m->select = SEL_TIMED_OUT;
		m->select_at = UINT64_MAX;
		m->tc = 0;
		m->ints |= INT_TIME_OUT;
	}
}

static void start_select(mb89352_t *m, uint64_t now)
{
	if (m->connected >= 0 || m->select != SEL_NONE)
		return;
	const uint64_t delay = m->sctl & SCTL_ARBITRATION ? 55u + (m->tc & 0xff) : 22u;
	m->select = SEL_ARBITRATE;
	m->select_at = now + spc_clocks(m, delay);
}

/* ---------------------------------------------------------------- transfers */

static void transfer_end(mb89352_t *m, uint8_t interrupt)
{
	m->transfer = false;
	m->ints |= interrupt;
}

/* the last byte of an input transfer is acknowledged once the FIFO is read empty: the target keeps its phase until
 * then */
static void release_hold(mb89352_t *m, uint64_t now)
{
	if (!m->hold || m->fifo_count)
		return;
	m->hold = false;
	transfer_end(m, INT_COMPLETE);
	if (bus_phase(m) == SCSI_BUS_FREE)
	{
		disconnect(m);
		m->ints |= INT_DISCONNECTED;
		return;
	}
	await_req(m, now);
}

/* one REQ answered by the Transfer command, if it can be */
static bool transfer_step(mb89352_t *m, uint64_t now)
{
	scsi_target_t *t = target(m);
	if (!m->transfer || !t || !requesting(m, now))
		return false;
	const uint8_t phase = bus_phase(m);
	if (phase != m->transfer_phase)
	{
		transfer_end(m, m->padding ? INT_COMPLETE | INT_SERVICE : INT_SERVICE);
		return true;
	}
	if (phase & 1)
	{
		if (!m->tc)
		{
			if (!m->padding)
				return false;
			(void)scsi_target_get(t);
		}
		else
		{
			if (m->fifo_count == MB89352_FIFO)
				return false;
			m->held_phase = phase;
			fifo_push(m, scsi_target_get(t));
			m->tc--;
			if (!m->tc && !m->padding)
			{
				if (phase == SCSI_MESSAGE_IN)
				{
					m->ack = true;
					transfer_end(m, INT_COMPLETE);
				}
				else
					m->hold = true;
				return true;
			}
		}
	}
	else
	{
		if (!m->tc)
		{
			if (!m->padding)
				return false;
			scsi_target_put(t, 0);
		}
		else
		{
			if (!m->fifo_count)
				return false;
			scsi_target_put(t, fifo_pop(m));
			m->tc--;
			if (!m->tc && !m->padding)
				transfer_end(m, INT_COMPLETE);
		}
	}
	if (bus_phase(m) == SCSI_BUS_FREE)
	{
		disconnect(m);
		m->ints |= INT_DISCONNECTED;
		return true;
	}
	await_req(m, now);
	return true;
}

static void set_ack(mb89352_t *m, uint64_t now)
{
	scsi_target_t *t = target(m);
	if (!t || m->ack)
		return;
	if (requesting(m, now))
	{
		const uint8_t phase = bus_phase(m);
		m->held_phase = phase;
		if (phase & 1)
			m->temp_in = scsi_target_get(t);
		else
			scsi_target_put(t, m->temp_out);
	}
	else
		m->held_phase = bus_phase(m);
	m->ack = true;
}

static void reset_ack(mb89352_t *m, uint64_t now)
{
	if (!m->ack)
		return;
	m->ack = false;
	if (target(m) && bus_phase(m) == SCSI_BUS_FREE)
	{
		disconnect(m);
		m->ints |= INT_DISCONNECTED;
		return;
	}
	await_req(m, now);
}

static void bus_reset(mb89352_t *m)
{
	for (unsigned id = 0; id < MB89352_TARGETS; id++)
		if (m->target[id])
			scsi_target_reset(m->target[id]);
	m->select = SEL_NONE;
	disconnect(m);
}

static void command(mb89352_t *m, uint8_t data, uint64_t now)
{
	const uint8_t old = m->scmd;
	m->scmd = data;
	if (m->sctl & SCTL_RESET)
		return;
	if (data & SCMD_RST)
	{
		if (!(old & SCMD_RST))
			bus_reset(m);
		return;
	}
	switch (data >> 5)
	{
	case CMD_BUS_RELEASE:
		if (m->select == SEL_ARBITRATE)
			m->select = SEL_NONE;
		break;
	case CMD_SELECT:
		start_select(m, now);
		break;
	case CMD_RESET_ATN:
		m->atn = false;
		break;
	case CMD_SET_ATN:
		m->atn = true;
		break;
	case CMD_TRANSFER:
		if (m->connected < 0)
			break;
		m->ints &= (uint8_t)~INT_SERVICE;
		m->transfer = true;
		m->transfer_phase = m->pctl & 7;
		m->program = (data & SCMD_PROGRAM) != 0;
		m->padding = (data & SCMD_PADDING) != 0;
		break;
	case CMD_TRANSFER_PAUSE:
		break;
	case CMD_RESET_ACK:
		reset_ack(m, now);
		break;
	case CMD_SET_ACK:
		set_ack(m, now);
		break;
	}
}

/* ---------------------------------------------------------------- time */

static uint64_t due(const mb89352_t *m)
{
	uint64_t at = m->select == SEL_ARBITRATE || m->select == SEL_WAIT ? m->select_at : UINT64_MAX;
	if (m->transfer && target(m) && !m->ack && !m->hold && bus_phase(m) != SCSI_BUS_FREE)
	{
		const bool in = m->transfer_phase & 1;
		const bool can = bus_phase(m) != m->transfer_phase || m->padding ||
		                 (m->tc && (in ? m->fifo_count < MB89352_FIFO : m->fifo_count > 0));
		if (can && m->req_at < at)
			at = m->req_at;
	}
	return at;
}

void mb89352_advance(mb89352_t *m, uint64_t now)
{
	for (;;)
	{
		const uint64_t at = due(m);
		if (at > now)
			break;
		pass(m, at);
		if ((m->select == SEL_ARBITRATE || m->select == SEL_WAIT) && m->select_at <= at)
			select_step(m, at);
		else if (!transfer_step(m, at))
			break;
	}
	pass(m, now);
	lines(m);
}

uint64_t mb89352_next_event(const mb89352_t *m)
{
	const uint64_t at = due(m);
	if (target(m) && !m->ack && !m->hold && bus_phase(m) != SCSI_BUS_FREE && m->req_at > m->last && m->req_at < at)
		return m->req_at;
	return at;
}

/* ---------------------------------------------------------------- the registers */

static uint8_t ssts(const mb89352_t *m, uint64_t now)
{
	uint8_t s = 0;
	if (m->connected >= 0 || m->select == SEL_WAIT || m->select == SEL_TIMED_OUT)
		s |= SSTS_INIT;
	if (m->select != SEL_NONE || m->transfer || m->hold)
		s |= SSTS_BUSY;
	if (m->transfer || m->hold || requesting(m, now))
		s |= SSTS_TRANSFER;
	if (m->scmd & SCMD_RST)
		s |= SSTS_RESET;
	if (!m->tc)
		s |= SSTS_TC_ZERO;
	if (m->fifo_count == MB89352_FIFO)
		s |= SSTS_FULL;
	if (!m->fifo_count)
		s |= SSTS_EMPTY;
	return s;
}

static uint8_t psns(const mb89352_t *m, uint64_t now)
{
	if (m->sctl & SCTL_DIAGNOSTIC)
		return (uint8_t)((m->sdgc & 0xc0) | (m->sdgc & 0x0f));
	uint8_t p = m->atn ? PSNS_ATN : 0;
	if (m->select == SEL_WAIT || m->select == SEL_TIMED_OUT)
		return (uint8_t)(p | PSNS_SEL);
	if (!target(m))
		return 0;
	if (m->ack || m->hold)
		return (uint8_t)(p | PSNS_ACK | PSNS_BSY | (m->held_phase & 7));
	if (bus_phase(m) == SCSI_BUS_FREE)
		return 0;
	p |= (uint8_t)(PSNS_BSY | (bus_phase(m) & 7));
	if (requesting(m, now))
		p |= PSNS_REQ;
	return p;
}

static uint8_t host_read(mb89352_t *m, uint64_t now)
{
	if (!m->fifo_count)
		return 0;
	const uint8_t data = fifo_pop(m);
	m->mbc = (uint8_t)((m->mbc - 1) & 0x0f);
	release_hold(m, now);
	return data;
}

static void host_write(mb89352_t *m, uint8_t data)
{
	if (!m->transfer || (m->transfer_phase & 1) || m->fifo_count == MB89352_FIFO || m->tc <= m->fifo_count)
		return;
	fifo_push(m, data);
	m->mbc = (uint8_t)((m->mbc - 1) & 0x0f);
}

uint8_t mb89352_read(mb89352_t *m, unsigned reg, uint64_t now)
{
	mb89352_advance(m, now);
	uint8_t data;
	switch (reg & 15)
	{
	case REG_BDID: data = (uint8_t)(1u << m->bdid); break;
	case REG_SCTL: data = m->sctl; break;
	case REG_SCMD: data = m->scmd; break;
	case REG_INTS: data = m->ints; break;
	case REG_PSNS: data = psns(m, now); break;
	case REG_SSTS: data = ssts(m, now); break;
	case REG_SERR: data = m->serr; break;
	case REG_PCTL: data = m->pctl & 0x87; break;
	case REG_MBC: data = m->mbc & 0x0f; break;
	case REG_DREG: data = host_read(m, now); break;
	case REG_TEMP: data = m->temp_in; break;
	case REG_TCH: data = (uint8_t)(m->tc >> 16); break;
	case REG_TCM: data = (uint8_t)(m->tc >> 8); break;
	case REG_TCL: data = (uint8_t)m->tc; break;
	default: data = 0xff; break;
	}
	mb89352_advance(m, now);
	return data;
}

void mb89352_write(mb89352_t *m, unsigned reg, uint8_t data, uint64_t now)
{
	mb89352_advance(m, now);
	switch (reg & 15)
	{
	case REG_BDID:
		m->bdid = data & 7;
		break;
	case REG_SCTL:
		m->sctl = data;
		if (data & SCTL_RESET)
			chip_reset(m);
		else if (data & SCTL_CONTROL_RESET)
		{
			m->transfer = false;
			m->hold = false;
			m->fifo_head = m->fifo_count = 0;
			m->serr = 0;
			m->ints &= (uint8_t)~INT_HARDWARE;
		}
		break;
	case REG_SCMD:
		command(m, data, now);
		break;
	case REG_INTS:
		m->ints &= (uint8_t)~data;
		if ((data & INT_TIME_OUT) && m->select == SEL_TIMED_OUT)
		{
			if (m->tc)
			{
				m->select = SEL_WAIT;
				m->select_at = now + selection_time(m, true);
			}
			else
				m->select = SEL_NONE;
		}
		break;
	case REG_PSNS:
		m->sdgc = data;
		break;
	case REG_PCTL:
		m->pctl = data;
		break;
	case REG_DREG:
		host_write(m, data);
		break;
	case REG_TEMP:
		m->temp_out = data;
		break;
	case REG_TCH:
		m->tc = (m->tc & 0x00ffffu) | (uint32_t)data << 16;
		break;
	case REG_TCM:
		m->tc = (m->tc & 0xff00ffu) | (uint32_t)data << 8;
		break;
	case REG_TCL:
		m->tc = (m->tc & 0xffff00u) | data;
		m->mbc = data & 0x0f;
		break;
	default:
		break;
	}
	mb89352_advance(m, now);
}

uint8_t mb89352_dma_read(mb89352_t *m, uint64_t now)
{
	mb89352_advance(m, now);
	const uint8_t data = host_read(m, now);
	mb89352_advance(m, now);
	return data;
}

void mb89352_dma_write(mb89352_t *m, uint8_t data, uint64_t now)
{
	mb89352_advance(m, now);
	host_write(m, data);
	mb89352_advance(m, now);
}

void mb89352_state(mb89352_t *m, state_registry_t *reg)
{
	state_var(reg, 1, m->bdid);
	state_var(reg, 2, m->sctl);
	state_var(reg, 3, m->scmd);
	state_var(reg, 4, m->ints);
	state_var(reg, 5, m->sdgc);
	state_var(reg, 6, m->serr);
	state_var(reg, 7, m->pctl);
	state_var(reg, 8, m->mbc);
	state_var(reg, 9, m->temp_in);
	state_var(reg, 10, m->temp_out);
	state_var(reg, 11, m->tc);
	state_array(reg, 12, m->fifo);
	state_var(reg, 13, m->fifo_head);
	state_var(reg, 14, m->fifo_count);
	state_bool(reg, 15, m->atn);
	state_var(reg, 16, m->select);
	state_var(reg, 17, m->select_at);
	state_var(reg, 18, m->connected);
	state_var(reg, 19, m->held_phase);
	state_bool(reg, 20, m->ack);
	state_bool(reg, 21, m->hold);
	state_var(reg, 22, m->req_at);
	state_bool(reg, 23, m->transfer);
	state_var(reg, 24, m->transfer_phase);
	state_bool(reg, 25, m->program);
	state_bool(reg, 26, m->padding);
	state_bool(reg, 27, m->intr);
	state_bool(reg, 28, m->dreq);
	state_var(reg, 29, m->last);
	state_var(reg, 30, m->ns_rest);
}
