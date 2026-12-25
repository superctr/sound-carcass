#include <type_traits>
#include <cstring>
#include "periph/mb89352.h"
#include "core/state.h"

namespace scemu::periph
{

static_assert(std::is_standard_layout_v<Mb89352> && std::is_trivially_copyable_v<Mb89352>, "the chip is plain data");
using namespace scemu::core;


enum { REG_BDID, REG_SCTL, REG_SCMD, REG_TMOD, REG_INTS, REG_PSNS, REG_SSTS, REG_SERR, REG_PCTL, REG_MBC, REG_DREG,
	REG_TEMP, REG_TCH, REG_TCM, REG_TCL, REG_EXBF };

enum
{
	SCTL_RESET = 0x80, SCTL_CONTROL_RESET = 0x40, SCTL_DIAGNOSTIC = 0x20, SCTL_ARBITRATION = 0x10, SCTL_SELECT = 0x04,
	SCTL_INT = 0x01
};

enum
{
	CMD_BUS_RELEASE = 0, CMD_SELECT = 1, CMD_RESET_ATN = 2, CMD_SET_ATN = 3, CMD_TRANSFER = 4, CMD_TRANSFER_PAUSE = 5,
	CMD_RESET_ACK = 6, CMD_SET_ACK = 7
};

enum { SCMD_RST = 0x10, SCMD_PROGRAM = 0x04, SCMD_PADDING = 0x01 };

enum
{
	INT_SELECTED = 0x80, INT_DISCONNECTED = 0x20, INT_COMPLETE = 0x10, INT_SERVICE = 0x08, INT_TIME_OUT = 0x04, INT_HARDWARE = 0x02
};

enum
{
	SSTS_INIT = 0x80, SSTS_TARG = 0x40, SSTS_BUSY = 0x20, SSTS_TRANSFER = 0x10, SSTS_RESET = 0x08, SSTS_TC_ZERO = 0x04, SSTS_FULL = 0x02,
	SSTS_EMPTY = 0x01
};

enum { PSNS_REQ = 0x80, PSNS_ACK = 0x40, PSNS_ATN = 0x20, PSNS_SEL = 0x10, PSNS_BSY = 0x08 };

/* a Select: waiting out the bus-free delay and the arbitration, then the selection waiting for an answer, then its
 * time-out raised and held until the program resets it */
enum { SEL_NONE, SEL_ARBITRATE, SEL_WAIT, SEL_TIMED_OUT };

constexpr uint32_t BYTE_CLOCKS = 3u;

static uint64_t spc_clocks(const Mb89352 *m, uint64_t clocks)
{
	return clocks * m->clock / m->spc_clock;
}

/* ---------------------------------------------------------------- the bus */

static ScsiTarget *selected_target(const Mb89352 *m)
{
	return m->connected >= 0 ? m->target[m->connected] : nullptr;
}

static uint8_t bus_phase(const Mb89352 *m)
{
	const ScsiTarget *t = selected_target(m);
	return t ? (uint8_t)t->bus_phase() : (uint8_t)ScsiTarget::Phase::BUS_FREE;
}

static bool requesting(const Mb89352 *m, uint64_t now)
{
	return selected_target(m) && !m->ack && !m->hold && bus_phase(m) != ScsiTarget::Phase::BUS_FREE && now >= m->req_at;
}

/* the targets' time follows the board's */
static void pass(Mb89352 *m, uint64_t now)
{
	if (now <= m->last)
		return;
	const uint64_t scaled = (now - m->last) * 1000000000u + m->ns_rest;
	const uint64_t ns = scaled / m->clock;
	m->ns_rest = scaled % m->clock;
	m->last = now;
	for (unsigned id = 0; id < MB89352_TARGETS; id++)
		if (m->target[id])
			m->target[id]->advance(ns);
}

static void await_req(Mb89352 *m, uint64_t now)
{
	const ScsiTarget *t = selected_target(m);
	const uint64_t wait = t ? (uint64_t)t->wait_ns() * m->clock / 1000000000u : 0;
	const uint64_t least = spc_clocks(m, BYTE_CLOCKS);
	m->req_at = now + (wait > least ? wait : least);
}

/* ---------------------------------------------------------------- the lines */

static void lines(Mb89352 *m)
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

static void fifo_push(Mb89352 *m, uint8_t data)
{
	if (m->fifo_count == MB89352_FIFO)
		return;
	m->fifo[(m->fifo_head + m->fifo_count) % MB89352_FIFO] = data;
	m->fifo_count++;
}

static uint8_t fifo_pop(Mb89352 *m)
{
	if (!m->fifo_count)
		return 0;
	const uint8_t data = m->fifo[m->fifo_head];
	m->fifo_head = (m->fifo_head + 1) % MB89352_FIFO;
	m->fifo_count--;
	return data;
}

/* ---------------------------------------------------------------- the target */

/* the target's side of the lines as the registers set them: BSY while selected, REQ, the phase from PCTL, TEMP */
static void target_lines(Mb89352 *m)
{
	if (!m->host)
		return;
	ScsiLines *l = &m->host->lines;
	l->bsy = m->targ;
	l->req = m->targ && m->req_out;
	l->phase = m->pctl & 7;
	l->target_data = m->temp_out;
}

static void target_tell(Mb89352 *m, uint64_t now)
{
	target_lines(m);
	if (m->host)
		m->host->target_changed(now);
}

static void target_release(Mb89352 *m, uint64_t now)
{
	if (!m->targ)
		return;
	m->targ = m->req_out = false;
	target_tell(m, now);
}

/* Set ACK/REQ and Reset ACK/REQ as the target: REQ, and TEMP taking the initiator's byte when it answers with ACK in
 * an output phase */
static void target_req(Mb89352 *m, bool on, uint64_t now)
{
	m->req_out = on;
	target_tell(m, now);
	if (on && m->host && m->host->lines.ack && !(m->pctl & 1))
		m->temp_in = m->host->lines.data;
}

static bool port_free(void *chip)
{
	const Mb89352 *m = static_cast<const Mb89352 *>(chip);
	return m->connected < 0 && !m->targ && (m->select == SEL_NONE || m->select == SEL_TIMED_OUT);
}

static int bits_set(uint8_t v)
{
	int n = 0;
	for (; v; v &= v - 1)
		n++;
	return n;
}

/* a selection on the lines: answered with BSY where selection is enabled, the chip is free and its own ID is among
 * no more than two set */
static void port_select(void *chip, uint64_t now)
{
	Mb89352 *m = static_cast<Mb89352 *>(chip);
	m->advance(now);
	const ScsiLines *l = m->host ? &m->host->lines : nullptr;
	if (!l || !l->sel || (m->sctl & (SCTL_RESET | SCTL_DIAGNOSTIC)) || !(m->sctl & SCTL_SELECT) || !port_free(m))
		return;
	if (!(l->data >> m->bdid & 1) || bits_set(l->data) > 2)
		return;
	m->targ = true;
	m->req_out = false;
	m->temp_in = l->data;
	m->ints |= INT_SELECTED;
	target_lines(m);
	lines(m);
}

/* ---------------------------------------------------------------- reset */

static void disconnect(Mb89352 *m)
{
	m->connected = -1;
	m->ack = m->message_ack = false;
	m->hold = false;
	m->transfer = false;
}

static void chip_reset(Mb89352 *m)
{
	if (m->targ)
	{
		m->targ = m->req_out = false;
		target_lines(m);
		if (m->host)
			m->host->bus_reset();
	}
	m->ints = 0;
	m->serr = 0;
	m->fifo_head = m->fifo_count = 0;
	m->select = SEL_NONE;
	m->atn = false;
	disconnect(m);
}

void Mb89352::init(uint32_t clock_hz, uint32_t spc_hz, const Mb89352::Link *wiring)
{
	*this = Mb89352{};
	clock = clock_hz;
	spc_clock = spc_hz ? spc_hz : 8000000u;
	if (wiring)
		link = *wiring;
	connected = -1;
	sctl = SCTL_RESET;
	chip_reset(this);
}

void Mb89352::reset(uint64_t now)
{
	pass(this, now);
	last = now;
	ns_rest = 0;
	sctl = SCTL_RESET;
	scmd = 0;
	chip_reset(this);
	lines(this);
}

void Mb89352::attach_host(ScsiHost *initiator)
{
	if (host && host != initiator)
		host->bus_reset();
	host = initiator;
	target_lines(this);
}

ScsiHost::Port Mb89352::host_port()
{
	return ScsiHost::Port{ port_free, port_select, this };
}

void Mb89352::attach(unsigned id, ScsiTarget *t)
{
	if (id >= MB89352_TARGETS || target[id] == t)
		return;
	if (connected == (int8_t)id)
		disconnect(this);
	target[id] = t;
}

/* ---------------------------------------------------------------- selection */

/* the time-out: (N × 256 + 15) × 2 clocks for TCH:TCM = N, none for N = 0; a restart after a time-out, N × 2 */
static uint64_t selection_time(const Mb89352 *m, bool restart)
{
	if (restart)
		return spc_clocks(m, (uint64_t)m->tc * 2);
	const uint64_t n = m->tc >> 8;
	return n ? spc_clocks(m, (n * 256 + 15) * 2) : UINT64_MAX;
}

static int selected_id(const Mb89352 *m)
{
	const uint8_t ids = m->temp_out & ~(1u << m->bdid);
	for (int id = 0; id < MB89352_TARGETS; id++)
		if ((ids >> id) & 1)
			return id;
	return -1;
}

static void select_step(Mb89352 *m, uint64_t now)
{
	if (m->select == SEL_ARBITRATE)
	{
		const int id = selected_id(m);
		if (id >= 0 && m->target[id])
		{
			ScsiTarget *t = m->target[id];
			m->select = SEL_NONE;
			m->connected = id;
			t->select();
			if (m->atn)
				t->phase = ScsiTarget::Phase::MESSAGE_OUT;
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

static void start_select(Mb89352 *m, uint64_t now)
{
	if (m->connected >= 0 || m->targ || m->select != SEL_NONE)
		return;
	const uint64_t delay = m->sctl & SCTL_ARBITRATION ? 55u + (m->tc & 0xff) : 22u;
	m->select = SEL_ARBITRATE;
	m->select_at = now + spc_clocks(m, delay);
}

/* ---------------------------------------------------------------- transfers */

static void transfer_end(Mb89352 *m, uint8_t interrupt)
{
	m->transfer = false;
	m->ints |= interrupt;
}

/* the last byte of an input transfer is acknowledged once the FIFO is read empty: the target keeps its phase until
 * then */
static void release_hold(Mb89352 *m, uint64_t now)
{
	if (!m->hold || m->fifo_count)
		return;
	m->hold = false;
	transfer_end(m, INT_COMPLETE);
	if (m->held_phase == ScsiTarget::Phase::MESSAGE_IN)
	{
		m->ack = m->message_ack = true;
		return;
	}
	if (bus_phase(m) == ScsiTarget::Phase::BUS_FREE)
	{
		disconnect(m);
		m->ints |= INT_DISCONNECTED;
		return;
	}
	await_req(m, now);
}

/* one REQ answered by the Transfer command, if it can be */
static bool transfer_step(Mb89352 *m, uint64_t now)
{
	ScsiTarget *t = selected_target(m);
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
			(void)t->get();
		}
		else
		{
			if (m->fifo_count == MB89352_FIFO)
				return false;
			m->held_phase = phase;
			fifo_push(m, t->get());
			m->tc--;
			if (!m->tc && !m->padding)
			{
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
			t->put(0);
		}
		else
		{
			if (!m->fifo_count)
				return false;
			t->put(fifo_pop(m));
			m->tc--;
			if (!m->tc && !m->padding)
				transfer_end(m, INT_COMPLETE);
		}
	}
	if (bus_phase(m) == ScsiTarget::Phase::BUS_FREE)
	{
		disconnect(m);
		m->ints |= INT_DISCONNECTED;
		return true;
	}
	await_req(m, now);
	return true;
}

static void set_ack(Mb89352 *m, uint64_t now)
{
	ScsiTarget *t = selected_target(m);
	if (!t || m->ack)
		return;
	if (requesting(m, now))
	{
		const uint8_t phase = bus_phase(m);
		m->held_phase = phase;
		if (phase & 1)
			m->temp_in = t->get();
		else
			t->put(m->temp_out);
	}
	else
		m->held_phase = bus_phase(m);
	m->ack = true;
}

static void reset_ack(Mb89352 *m, uint64_t now)
{
	if (!m->ack)
		return;
	m->ack = m->message_ack = false;
	if (selected_target(m) && bus_phase(m) == ScsiTarget::Phase::BUS_FREE)
	{
		disconnect(m);
		m->ints |= INT_DISCONNECTED;
		return;
	}
	await_req(m, now);
}

static void bus_reset(Mb89352 *m)
{
	if (m->targ)
	{
		m->targ = m->req_out = false;
		target_lines(m);
	}
	if (m->host)
		m->host->bus_reset();
	for (unsigned id = 0; id < MB89352_TARGETS; id++)
		if (m->target[id])
			m->target[id]->reset();
	m->select = SEL_NONE;
	disconnect(m);
}

static void command(Mb89352 *m, uint8_t data, uint64_t now)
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
		target_release(m, now);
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
		m->ints &= ~INT_SERVICE;
		m->transfer = true;
		m->transfer_phase = m->pctl & 7;
		m->program = (data & SCMD_PROGRAM) != 0;
		m->padding = (data & SCMD_PADDING) != 0;
		break;
	case CMD_TRANSFER_PAUSE:
		break;
	case CMD_RESET_ACK:
		if (m->targ)
			target_req(m, false, now);
		else
			reset_ack(m, now);
		break;
	case CMD_SET_ACK:
		if (m->targ)
			target_req(m, true, now);
		else
			set_ack(m, now);
		break;
	}
}

/* ---------------------------------------------------------------- time */

static uint64_t due(const Mb89352 *m)
{
	uint64_t at = m->select == SEL_ARBITRATE || m->select == SEL_WAIT ? m->select_at : UINT64_MAX;
	if (m->transfer && selected_target(m) && !m->ack && !m->hold && bus_phase(m) != ScsiTarget::Phase::BUS_FREE)
	{
		const bool in = m->transfer_phase & 1;
		const bool can = bus_phase(m) != m->transfer_phase || m->padding ||
		                 (m->tc && (in ? m->fifo_count < MB89352_FIFO : m->fifo_count > 0));
		if (can && m->req_at < at)
			at = m->req_at;
	}
	return at;
}

void Mb89352::advance(uint64_t now)
{
	for (;;)
	{
		const uint64_t at = due(this);
		if (at > now)
			break;
		pass(this, at);
		if ((select == SEL_ARBITRATE || select == SEL_WAIT) && select_at <= at)
			select_step(this, at);
		else if (!transfer_step(this, at))
			break;
	}
	pass(this, now);
	lines(this);
}

uint64_t Mb89352::next_event() const
{
	const uint64_t at = due(this);
	if (selected_target(this) && !ack && !hold && bus_phase(this) != ScsiTarget::Phase::BUS_FREE && req_at > last && req_at < at)
		return req_at;
	return at;
}

/* ---------------------------------------------------------------- the registers */

static uint8_t ssts(const Mb89352 *m, uint64_t now)
{
	uint8_t s = 0;
	if (m->connected >= 0 || m->select == SEL_WAIT || m->select == SEL_TIMED_OUT)
		s |= SSTS_INIT;
	if (m->targ)
		s |= SSTS_TARG;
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

static uint8_t psns(const Mb89352 *m, uint64_t now)
{
	if (m->sctl & SCTL_DIAGNOSTIC)
		return (m->sdgc & 0xc0) | (m->sdgc & 0x0f);
	if (m->targ)
	{
		const ScsiLines *l = m->host ? &m->host->lines : nullptr;
		uint8_t t = PSNS_BSY | (m->pctl & 7);
		if (m->req_out)
			t |= PSNS_REQ;
		if (l && l->ack)
			t |= PSNS_ACK;
		if (l && l->atn)
			t |= PSNS_ATN;
		return t;
	}
	uint8_t p = m->atn ? PSNS_ATN : 0;
	if (m->select == SEL_WAIT || m->select == SEL_TIMED_OUT)
		return p | PSNS_SEL;
	if (!selected_target(m))
		return 0;
	if (m->ack || m->hold)
		return p | PSNS_ACK | PSNS_BSY | (m->held_phase & 7);
	if (bus_phase(m) == ScsiTarget::Phase::BUS_FREE)
		return 0;
	p |= PSNS_BSY | (bus_phase(m) & 7);
	if (requesting(m, now))
		p |= PSNS_REQ;
	return p;
}

static uint8_t host_read(Mb89352 *m, uint64_t now)
{
	if (!m->fifo_count)
		return 0;
	const uint8_t data = fifo_pop(m);
	m->mbc = (m->mbc - 1) & 0x0f;
	release_hold(m, now);
	return data;
}

static void host_write(Mb89352 *m, uint8_t data)
{
	if (!m->transfer || (m->transfer_phase & 1) || m->fifo_count == MB89352_FIFO || m->tc <= m->fifo_count)
		return;
	fifo_push(m, data);
	m->mbc = (m->mbc - 1) & 0x0f;
}

uint8_t Mb89352::read(unsigned reg, uint64_t now)
{
	advance(now);
	uint8_t data;
	switch (reg & 15)
	{
	case REG_BDID: data = 1u << bdid; break;
	case REG_SCTL: data = sctl; break;
	case REG_SCMD: data = scmd; break;
	case REG_INTS: data = ints; break;
	case REG_PSNS: data = psns(this, now); break;
	case REG_SSTS: data = ssts(this, now); break;
	case REG_SERR: data = serr; break;
	case REG_PCTL: data = pctl & 0x87; break;
	case REG_MBC: data = mbc & 0x0f; break;
	case REG_DREG: data = host_read(this, now); break;
	case REG_TEMP: data = temp_in; break;
	case REG_TCH: data = tc >> 16; break;
	case REG_TCM: data = tc >> 8; break;
	case REG_TCL: data = tc; break;
	default: data = 0xff; break;
	}
	advance(now);
	return data;
}

void Mb89352::write(unsigned reg, uint8_t data, uint64_t now)
{
	advance(now);
	switch (reg & 15)
	{
	case REG_BDID:
		bdid = data & 7;
		break;
	case REG_SCTL:
		sctl = data;
		if (data & SCTL_RESET)
			chip_reset(this);
		else if (data & SCTL_CONTROL_RESET)
		{
			transfer = false;
			hold = false;
			fifo_head = fifo_count = 0;
			serr = 0;
			ints &= ~INT_HARDWARE;
		}
		break;
	case REG_SCMD:
		command(this, data, now);
		break;
	case REG_INTS:
		ints &= ~data;
		if (message_ack)
			ints |= INT_COMPLETE;
		if ((data & INT_TIME_OUT) && select == SEL_TIMED_OUT)
		{
			if (tc)
			{
				select = SEL_WAIT;
				select_at = now + selection_time(this, true);
			}
			else
				select = SEL_NONE;
		}
		break;
	case REG_PSNS:
		sdgc = data;
		break;
	case REG_PCTL:
		pctl = data;
		target_lines(this);
		break;
	case REG_DREG:
		host_write(this, data);
		break;
	case REG_TEMP:
		temp_out = data;
		target_lines(this);
		break;
	case REG_TCH:
		tc = (tc & 0x00ffffu) | (uint32_t)data << 16;
		break;
	case REG_TCM:
		tc = (tc & 0xff00ffu) | (uint32_t)data << 8;
		break;
	case REG_TCL:
		tc = (tc & 0xffff00u) | data;
		mbc = data & 0x0f;
		break;
	default:
		break;
	}
	advance(now);
}

uint8_t Mb89352::dma_read(uint64_t now)
{
	advance(now);
	const uint8_t data = host_read(this, now);
	advance(now);
	return data;
}

void Mb89352::dma_write(uint8_t data, uint64_t now)
{
	advance(now);
	host_write(this, data);
	advance(now);
}

void Mb89352::state(StateRegistry *reg)
{
	reg->var(1, bdid);
	reg->var(2, sctl);
	reg->var(3, scmd);
	reg->var(4, ints);
	reg->var(5, sdgc);
	reg->var(6, serr);
	reg->var(7, pctl);
	reg->var(8, mbc);
	reg->var(9, temp_in);
	reg->var(10, temp_out);
	reg->var(11, tc);
	reg->array(12, fifo);
	reg->var(13, fifo_head);
	reg->var(14, fifo_count);
	reg->flag(15, atn);
	reg->var(16, select);
	reg->var(17, select_at);
	reg->var(18, connected);
	reg->var(19, held_phase);
	reg->flag(20, ack);
	reg->flag(21, hold);
	reg->var(22, req_at);
	reg->flag(23, transfer);
	reg->var(24, transfer_phase);
	reg->flag(25, program);
	reg->flag(26, padding);
	reg->flag(27, intr);
	reg->flag(28, dreq);
	reg->var(29, last);
	reg->var(30, ns_rest);
	reg->flag(31, message_ack);
	reg->flag(state_hint(32), targ);
	reg->flag(state_hint(33), req_out);
}
}
