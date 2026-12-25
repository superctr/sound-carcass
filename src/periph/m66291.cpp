#include <algorithm>
#include <cstring>
#include <type_traits>
#include "periph/m66291.h"
#include "core/state.h"

namespace scemu::periph
{

static_assert(std::is_standard_layout_v<M66291> && std::is_trivially_copyable_v<M66291>, "the chip is plain data");
using namespace scemu::core;

static constexpr bool bit(unsigned v, unsigned n) { return (v >> n) & 1u; }

void M66291::init(void (*int_pin)(void *user, int pin, bool level), void (*dreq_pin)(void *user, int pin, bool level),
                  void *user)
{
	memset(this, 0, sizeof(*this));
	int_pin_ = int_pin;
	dreq_pin_ = dreq_pin;
	user_ = user;
	reset();
}

void M66291::clear(Ep &e)
{
	e.cpu_len = e.sie_len = e.acc_len = 0;
	e.rd = 0;
	e.sie_pos = 0;
	e.trn = 0;
	e.ival = false;
	e.sie_full = false;
	e.zlp_pending = false;
	e.seq = false;
}

void M66291::reset()
{
	resets++;
	enable = isoc = sof_cnt = pol = 0;
	std::fill(std::begin(en), std::end(en), 0);
	frame = 0;
	vbus_int = resm = sofr = dvst = ctrt = false;
	dvsq = 0;
	suspended = valid = false;
	ctsq = 0;
	rdy = nrdy = emp = 0;
	usb_addr = 0;
	memset(setup_packet, 0, sizeof(setup_packet));
	ctrl = 0;
	ep0_mxps = 8;
	auto_resp_on = 0;
	ep0_sdln = 0;
	std::fill(std::begin(sel), std::end(sel), 0);
	ep0_pid = 0;
	ccpl = data_acked = auto_resp = req_in = false;
	trn_cmp[0] = trn_cmp[1] = 0;
	tren[0] = tren[1] = false;
	port_cntl = port_data = iadj = 0;
	for (unsigned n = 0; n < M66291_ENDPOINTS; n++)
	{
		ep[n].idx = (uint8_t)n;
		cfg0[n] = 0;
		cfg1[n] = 0x0040;
		config_ep(n);
	}
	config_ep0();
	reset_buffers();
	for (int p = 0; p < 2; p++)
	{
		pin_pulsing[p] = pin_active[p] = dreq_active[p] = false;
		if (int_pin_)
			int_pin_(user_, p, true);
		if (dreq_pin_)
			dreq_pin_(user_, p, true);
	}
}

bool M66291::sie_active() const
{
	return bit(enable, 0) && (enable & 0x0300);
}

uint8_t M66291::pid(const Ep &e) const
{
	return e.idx == 0 ? ep0_pid : (uint8_t)(cfg1[e.idx] >> 14);
}

void M66291::reset_buffers()
{
	for (Ep &e : ep)
		clear(e);
	clear(e0o);
	clear(e0i);
}

void M66291::reset_soft()
{
	pol = 0;
	std::fill(std::begin(en), std::end(en), 0);
	isoc = sof_cnt = 0;
	vbus_int = resm = sofr = dvst = ctrt = false;
	dvsq = 0;
	suspended = valid = false;
	ctsq = 0;
	rdy = nrdy = emp = 0;
	usb_addr = 0;
	memset(setup_packet, 0, sizeof(setup_packet));
	reset_buffers();
	update_irq(true);
}

void M66291::config_ep(int n)
{
	Ep &e = ep[n];
	const uint16_t c0 = cfg0[n], c1 = cfg1[n];
	e.idx = (uint8_t)n;
	e.valid = (c0 >> 14) != 0;
	e.in = bit(c0, 13);
	e.dbl = bit(c0, 7);
	e.cont = bit(c0, 6);
	e.mxps = c1 & 0x3ff;
	e.nulmd = bit(c1, 12);
	e.octl = bit(c1, 10);
	e.cap = e.cont ? (uint16_t)((((c0 >> 8) & 15) + 1) * 64) : e.mxps;
}

void M66291::config_ep0()
{
	e0o.idx = e0i.idx = 0;
	e0o.valid = e0i.valid = true;
	e0o.in = false;
	e0i.in = true;
	e0o.dbl = e0i.dbl = false;
	e0o.mxps = e0i.mxps = ep0_mxps;
	e0o.cont = bit(ctrl, 7);
	e0o.cap = e0o.cont ? 256 : ep0_mxps;
	e0i.cont = bit(ctrl, 15);
	e0i.cap = e0i.cont ? std::max<uint16_t>(ep0_sdln, 1) : ep0_mxps;
	e0i.nulmd = e0i.cont && ep0_sdln < 256;
}

M66291::Ep *M66291::port_ep(int port)
{
	if (port == 0)
		return bit(sel[0], 0) ? &e0i : &e0o;
	const int n = sel[port] & 0xf;
	return n >= 1 && n <= 6 && ep[n].valid ? &ep[n] : nullptr;
}

/* ---------------------------------------------------------------- interrupts and requests */

uint16_t M66291::status0() const
{
	uint16_t v = 0;
	v |= vbus_int << 15;
	v |= resm << 14;
	v |= sofr << 13;
	v |= dvst << 12;
	v |= ctrt << 11;
	v |= ((emp & en[3]) != 0) << 10;
	v |= ((nrdy & en[2]) != 0) << 9;
	v |= ((rdy & en[1]) != 0) << 8;
	v |= vbus << 7;
	v |= (dvsq | (suspended ? 4 : 0)) << 4;
	v |= valid << 3;
	v |= ctsq;
	return v;
}

bool M66291::pin_pending(int pin) const
{
	const uint16_t act = status0() & en[0] & 0xff00;
	return (pin ? (act & pol) : (act & ~pol)) != 0;
}

void M66291::drive_int(int pin, bool active)
{
	if (int_pin_)
		int_pin_(user_, pin, active ? bit(pol, 0) : !bit(pol, 0));
}

void M66291::update_irq(bool cleared)
{
	for (int p = 0; p < 2; p++)
	{
		if (pin_pulsing[p])
			continue;
		const bool a = pin_pending(p);
		if (!bit(pol, 1) && cleared && pin_active[p] && a)
		{
			pin_pulsing[p] = true;
			drive_int(p, false);
		}
		else if (a != pin_active[p])
		{
			pin_active[p] = a;
			drive_int(p, a);
		}
	}
}

void M66291::pulse_end()
{
	for (int p = 0; p < 2; p++)
		if (pin_pulsing[p])
		{
			pin_pulsing[p] = false;
			pin_active[p] = pin_pending(p);
			drive_int(p, pin_active[p]);
		}
}

void M66291::update_dreq()
{
	for (int d = 0; d < 2; d++)
	{
		const uint16_t s = sel[2 + d];
		const Ep *e = port_ep(2 + d);
		const bool active = bit(s, 8) && e && (e->in ? !e->ival : (e->ival && e->rd < e->cpu_len));
		if (active != dreq_active[d])
		{
			dreq_active[d] = active;
			if (dreq_pin_)
				dreq_pin_(user_, d, active ? bit(s, 10) : !bit(s, 10));
		}
	}
}

void M66291::set_rdy(int idx, bool state)
{
	if (state)
		rdy |= 1 << idx;
	else
		rdy &= ~(1 << idx);
	update_irq(!state);
}

void M66291::set_nrdy(int idx)
{
	nrdy |= 1 << idx;
	update_irq();
}

void M66291::set_emp(int idx)
{
	emp |= 1 << idx;
	update_irq();
}

void M66291::set_dvst(uint16_t cause)
{
	if (en[0] & cause)
		dvst = true;
	update_irq();
}

void M66291::set_ctrt(uint16_t cause)
{
	if (!cause || (en[0] & cause))
		ctrt = true;
	update_irq();
}

/* ---------------------------------------------------------------- the buffers */

void M66291::ival_set(Ep &e, bool state)
{
	if (e.ival == state)
		return;
	e.ival = state;
	const bool rdyset = e.in ? !state : state;
	if (e.idx == 0 && e.in)
	{
		if (!state)
			set_emp(0);
	}
	else if (rdyset)
		set_rdy(e.idx, true);
	else if (!bit(pol, 2))
		set_rdy(e.idx, false);
}

void M66291::complete_write(Ep &e)
{
	if (e.ival)
		return;
	if (!e.sie_full)
	{
		memcpy(e.sie, e.cpu, e.cpu_len);
		e.sie_len = e.cpu_len;
		e.cpu_len = 0;
		e.sie_full = true;
		e.sie_pos = 0;
		e.zlp_pending = false;
		if (e.dbl)
		{
			ival_set(e, true);
			ival_set(e, false);
		}
		else
			ival_set(e, true);
	}
	else
		ival_set(e, true);
}

void M66291::tx_complete(Ep &e)
{
	e.sie_full = false;
	e.sie_len = 0;
	e.sie_pos = 0;
	e.zlp_pending = false;
	if (e.dbl && e.ival)
	{
		memcpy(e.sie, e.cpu, e.cpu_len);
		e.sie_len = e.cpu_len;
		e.cpu_len = 0;
		e.sie_full = true;
		ival_set(e, false);
	}
	else
	{
		if (!e.dbl)
			ival_set(e, false);
		if (e.idx != 0)
			set_emp(e.idx);
	}
}

void M66291::rx_store(Ep &e, const uint8_t *data, unsigned len)
{
	len = std::min(len, M66291_BUFFER);
	if (!e.ival)
	{
		memmove(e.cpu, data, len);
		e.cpu_len = (uint16_t)len;
		e.rd = 0;
		ival_set(e, true);
	}
	else
	{
		memmove(e.sie, data, len);
		e.sie_len = (uint16_t)len;
		e.sie_full = true;
	}
}

void M66291::read_done(Ep &e)
{
	e.cpu_len = 0;
	e.rd = 0;
	ival_set(e, false);
	if (e.sie_full)
	{
		memcpy(e.cpu, e.sie, e.sie_len);
		e.cpu_len = e.sie_len;
		e.sie_len = 0;
		e.sie_full = false;
		ival_set(e, true);
	}
}

void M66291::bclr(Ep &e)
{
	if (!e.in)
	{
		if (e.ival)
			read_done(e);
	}
	else if (!e.ival)
		e.cpu_len = 0;
	else if (e.idx == 0)
	{
		e.sie_len = 0;
		e.sie_full = false;
		e.cpu_len = 0;
		ival_set(e, false);
	}
}

void M66291::write_byte(Ep &e, uint8_t data)
{
	if (e.ival || !e.in)
		return;
	const unsigned cap = e.cap ? e.cap : M66291_BUFFER;
	if (e.cpu_len >= cap || e.cpu_len >= M66291_BUFFER)
		return;
	e.cpu[e.cpu_len++] = data;
	if (e.cap && e.cpu_len >= e.cap)
		complete_write(e);
}

uint8_t M66291::read_byte(Ep &e)
{
	if (e.in || !e.ival || e.rd >= e.cpu_len)
		return 0;
	const uint8_t b = e.cpu[e.rd++];
	if (e.rd >= e.cpu_len)
		read_done(e);
	return b;
}

uint16_t M66291::fifo_read(int port, uint16_t mask)
{
	Ep *e = port_ep(port);
	if (!e || e->in)
		return 0;
	const bool octl = bit(sel[port], port == 0 ? 10 : 6) || e->octl;
	const bool bswp = bit(sel[port], 7);
	if (octl || mask != 0xffff)
	{
		const uint8_t b = read_byte(*e);
		return octl ? b : (uint16_t)(b | b << 8);
	}
	const bool two = e->ival && e->cpu_len - e->rd >= 2;
	const uint8_t first = read_byte(*e);
	const uint8_t second = two ? read_byte(*e) : 0;
	return bswp ? (uint16_t)(first << 8 | second) : (uint16_t)(second << 8 | first);
}

void M66291::fifo_write(int port, uint16_t data, uint16_t mask)
{
	Ep *e = port_ep(port);
	if (!e || !e->in)
		return;
	const bool octl = bit(sel[port], port == 0 ? 10 : 6) || e->octl;
	const bool bswp = bit(sel[port], 7);
	if (octl)
	{
		write_byte(*e, (uint8_t)(mask & 0x00ff ? data : data >> 8));
		return;
	}
	if (mask == 0xffff)
	{
		write_byte(*e, (uint8_t)(bswp ? data >> 8 : data));
		write_byte(*e, (uint8_t)(bswp ? data : data >> 8));
	}
	else
		write_byte(*e, (uint8_t)(mask & 0x00ff ? data : data >> 8));
}

uint16_t M66291::data_length(const Ep *e, bool countdown) const
{
	if (!e || e->in || !e->ival)
		return 0;
	return (uint16_t)(countdown ? e->cpu_len - e->rd : e->cpu_len);
}

uint16_t M66291::fifo_control_r(int port)
{
	const Ep *e = port_ep(port);
	if (port == 0)
	{
		uint16_t v = ep0_pid << 14;
		v |= e->ival << 13;
		v |= !sie_active() << 11;
		v |= ccpl << 10;
		v |= data_length(e, bit(sel[0], 15)) & 0x1ff;
		return v;
	}
	uint16_t v = 0;
	if (port > 1)
		v |= tren[port - 2] << 14;
	if (e)
		v |= e->ival << 13;
	v |= (!e || (!e->in && !e->ival)) << 11;
	v |= data_length(e, bit(sel[port], 15)) & 0x7ff;
	return v;
}

void M66291::fifo_control_w(int port, uint16_t data)
{
	Ep *e = port_ep(port);
	if (port == 0)
	{
		if (!valid)
		{
			ep0_pid = (uint8_t)(data >> 14);
			ccpl = bit(data, 10);
		}
	}
	else if (port > 1)
	{
		tren[port - 2] = bit(data, 14);
		if (bit(data, 15) && e)
			e->trn = 0;
	}
	if (!e)
		return;
	if (bit(data, 12))
		bclr(*e);
	if (bit(data, 13) && e->in && !e->ival)
		complete_write(*e);
}

/* ---------------------------------------------------------------- the USB side */

bool M66291::addressed(uint8_t addr, uint8_t e) const
{
	return sie_active() && dvsq >= 1 && !suspended && addr == usb_addr && e <= 6;
}

void M66291::vbus_level(bool high)
{
	vbus = high;
	if (!vbus)
	{
		dvsq = 0;
		suspended = false;
	}
}

M66291::Answer M66291::bus(BusOp op)
{
	Answer a = ACK;
	switch (op)
	{
	case VBUS_OFF:
	case VBUS_ON:
		if (vbus != (op == VBUS_ON))
		{
			vbus = op == VBUS_ON;
			vbus_int = true;
			if (!vbus)
			{
				dvsq = 0;
				suspended = false;
			}
			update_irq();
		}
		break;

	case RESET:
		if (!sie_active() || !vbus)
		{
			a = NONE;
			break;
		}
		dvsq = 1;
		suspended = false;
		usb_addr = 0;
		ctsq = 0;
		valid = false;
		auto_resp = false;
		reset_buffers();
		set_dvst(0x80);
		break;

	case SUSPEND:
		if (!sie_active() || dvsq < 1)
		{
			a = NONE;
			break;
		}
		suspended = true;
		set_dvst(0x10);
		break;

	case RESUME:
		if (suspended)
		{
			suspended = false;
			resm = true;
			update_irq();
		}
		break;
	}
	update_dreq();
	return a;
}

M66291::Answer M66291::sof(uint16_t frame_number)
{
	if (!sie_active() || dvsq < 1)
		return NONE;
	frame = frame_number & 0x7ff;
	sofr = true;
	update_irq();
	update_dreq();
	return ACK;
}

bool M66291::is_request(uint8_t type, uint8_t request) const
{
	return setup_packet[0] == type && setup_packet[1] == request;
}

M66291::Answer M66291::setup(uint8_t addr, uint8_t e, const uint8_t p[8])
{
	if (!addressed(addr, e) || e != 0)
		return NONE;
	memcpy(setup_packet, p, 8);
	valid = true;
	ep0_pid = 0;
	ccpl = data_acked = auto_resp = false;
	for (Ep *x : { &e0o, &e0i })
	{
		x->cpu_len = x->sie_len = x->acc_len = 0;
		x->rd = x->sie_pos = 0;
		x->ival = x->sie_full = x->zlp_pending = false;
	}
	rdy &= ~1;
	e0i.seq = true;
	req_in = bit(p[0], 7);
	const uint16_t value = p[2] | p[3] << 8;
	const uint16_t length = p[6] | p[7] << 8;
	ctsq = length == 0 ? 5 : (req_in ? 1 : 3);

	if (is_request(0x00, 5) && bit(auto_resp_on, 0) && dvsq == 1)
		auto_resp = true;
	else if (is_request(0x00, 9) && bit(auto_resp_on, 1) && ((dvsq == 2 && value) || (dvsq == 3 && !value)))
		auto_resp = true;

	if (auto_resp)
	{
		valid = false;
		ep0_pid = 1;
		ccpl = true;
		ctsq = 5;
		update_irq();
	}
	else
		set_ctrt(0);
	update_dreq();
	return ACK;
}

void M66291::seq_error()
{
	ctsq = 6;
	ep0_pid = 2;
	set_ctrt(1);
}

void M66291::status_complete()
{
	const uint16_t value = setup_packet[2] | setup_packet[3] << 8;
	ctsq = 0;
	if (is_request(0x00, 5) && dvsq == 1)
	{
		usb_addr = value & 0x7f;
		if (value)
		{
			dvsq = 2;
			set_dvst(0x40);
		}
	}
	else if (is_request(0x00, 9))
	{
		if (dvsq == 2 && value)
		{
			dvsq = 3;
			set_dvst(0x20);
		}
		else if (dvsq == 3 && !value)
		{
			dvsq = 2;
			set_dvst(0x20);
		}
	}
	if (!auto_resp)
		set_ctrt(2);
	auto_resp = false;
}

M66291::Answer M66291::in(uint8_t addr, uint8_t e, uint8_t *data, unsigned max, unsigned *len)
{
	*len = 0;
	if (!addressed(addr, e))
		return NONE;
	bool data1 = false;
	Answer a;
	if (e == 0)
		a = ep0_in(data, max, len, &data1);
	else if (!ep[e].valid || !ep[e].in)
		a = NONE;
	else
		a = generic_in(ep[e], data, max, len, &data1);
	update_dreq();
	return a == DATA0 && data1 ? DATA1 : a;
}

M66291::Answer M66291::out(uint8_t addr, uint8_t e, bool data1, const uint8_t *data, unsigned len)
{
	if (!addressed(addr, e))
		return NONE;
	Answer a;
	if (e == 0)
		a = ep0_out(data, len);
	else if (!ep[e].valid || ep[e].in)
		a = NONE;
	else
		a = generic_out(ep[e], data, len, data1);
	update_dreq();
	return a;
}

M66291::Answer M66291::generic_in(Ep &e, uint8_t *data, unsigned max, unsigned *len, bool *data1)
{
	const uint8_t p = pid(e);
	if (p == 0)
		return NAK;
	if (p & 2)
	{
		set_nrdy(e.idx);
		return STALL;
	}
	if (!e.sie_full)
	{
		set_nrdy(e.idx);
		return NAK;
	}
	unsigned n = 0;
	if (!e.zlp_pending)
		n = std::min<unsigned>(e.mxps, e.sie_len - e.sie_pos);
	n = std::min(n, max);
	memcpy(data, e.sie + e.sie_pos, n);
	*len = n;
	*data1 = e.seq;
	e.seq = !e.seq;
	e.sie_pos += n;
	bool done;
	if (e.zlp_pending)
		done = true;
	else if (e.sie_pos >= e.sie_len)
	{
		if (n == e.mxps && n > 0 && e.nulmd)
		{
			e.zlp_pending = true;
			done = false;
		}
		else
			done = true;
	}
	else
		done = false;
	if (done)
		tx_complete(e);
	return DATA0;
}

M66291::Answer M66291::generic_out(Ep &e, const uint8_t *data, unsigned len, bool pid1)
{
	const uint8_t p = pid(e);
	if (p == 0)
		return NAK;
	if (p & 2)
	{
		set_nrdy(e.idx);
		return STALL;
	}
	if (len > e.mxps)
	{
		set_emp(e.idx);
		if (e.idx == 0)
			seq_error();
		else
			cfg1[e.idx] |= 0x8000;
		return STALL;
	}
	const bool ready = e.dbl ? !e.sie_full : !e.ival;
	if (!ready)
	{
		set_nrdy(e.idx);
		return NAK;
	}
	if (e.idx != 0)
	{
		if (pid1 != e.seq)
			return ACK;
		e.seq = !e.seq;
	}
	if (bit(cfg1[e.idx], 11) && e.idx != 0)
		return ACK;
	if (e.cont)
	{
		const unsigned room = M66291_BUFFER - e.acc_len;
		const unsigned n = std::min(len, room);
		memcpy(e.acc + e.acc_len, data, n);
		e.acc_len = (uint16_t)(e.acc_len + n);
		e.trn++;
		bool complete = len < e.mxps || e.acc_len >= e.cap;
		for (int d = 0; d < 2; d++)
			if (tren[d] && (sel[2 + d] & 0xf) == e.idx && e.trn == trn_cmp[d])
				complete = true;
		if (complete)
		{
			const unsigned n2 = e.acc_len;
			e.acc_len = 0;
			rx_store(e, e.acc, n2);
		}
	}
	else
		rx_store(e, data, len);
	return ACK;
}

M66291::Answer M66291::ep0_in(uint8_t *data, unsigned max, unsigned *len, bool *data1)
{
	switch (ctsq)
	{
	case 1:
	{
		const Answer a = generic_in(e0i, data, max, len, data1);
		if (a == DATA0)
			data_acked = true;
		return a;
	}

	case 3:
		if (!data_acked)
		{
			seq_error();
			return STALL;
		}
		ctsq = 4;
		set_ctrt(8);
		[[fallthrough]];
	case 4:
	case 5:
		if (ep0_pid & 2)
			return STALL;
		if (ep0_pid == 0 || !ccpl)
			return NAK;
		*len = 0;
		*data1 = true;
		status_complete();
		return DATA0;

	case 2:
		seq_error();
		return STALL;

	case 6:
		return STALL;

	default:
		return NAK;
	}
}

M66291::Answer M66291::ep0_out(const uint8_t *data, unsigned len)
{
	switch (ctsq)
	{
	case 3:
	{
		const Answer a = generic_out(e0o, data, len, false);
		if (a == ACK)
			data_acked = true;
		return a;
	}

	case 1:
		if (!data_acked)
		{
			seq_error();
			return STALL;
		}
		ctsq = 2;
		set_ctrt(4);
		[[fallthrough]];
	case 2:
		if (len != 0)
		{
			seq_error();
			return STALL;
		}
		if (ep0_pid & 2)
			return STALL;
		if (ep0_pid == 0 || !ccpl)
			return NAK;
		status_complete();
		return ACK;

	case 4:
	case 5:
		seq_error();
		return STALL;

	case 6:
		return STALL;

	default:
		return NAK;
	}
}

/* ---------------------------------------------------------------- the CPU side */

uint16_t M66291::peek(unsigned reg)
{
	switch (reg)
	{
	case 0x00: return enable;
	case 0x08: return usb_addr;
	case 0x0a: return (isoc & 0x800) | (frame & 0x7ff);
	case 0x0c: return sof_cnt;
	case 0x0e: return pol;
	case 0x10: case 0x12: case 0x14: case 0x16: return en[(reg - 0x10) >> 1];
	case 0x18: return status0();
	case 0x1a: return rdy;
	case 0x1c: return nrdy;
	case 0x1e: return emp;
	case 0x20: case 0x22: case 0x24: case 0x26:
		return setup_packet[reg - 0x20] | setup_packet[reg - 0x20 + 1] << 8;
	case 0x28: return ctrl;
	case 0x2a: return ep0_mxps;
	case 0x2c: return auto_resp_on;
	case 0x30: return sel[0];
	case 0x32: return fifo_control_r(0);
	case 0x36: return ep0_sdln;
	case 0x40: return sel[1];
	case 0x42: return fifo_control_r(1);
	case 0x46:
	{
		const Ep *e = port_ep(1);
		return e && !e->in ? (uint16_t)((e->acc_len + (e->sie_full ? e->sie_len : 0)) & 0x7ff) : 0;
	}
	case 0x48: return sel[2];
	case 0x4a: return fifo_control_r(2);
	case 0x4e: { const Ep *e = port_ep(2); return tren[0] && e ? e->trn : trn_cmp[0]; }
	case 0x50: return sel[3];
	case 0x52: return fifo_control_r(3);
	case 0x56: { const Ep *e = port_ep(3); return tren[1] && e ? e->trn : trn_cmp[1]; }
	case 0x58:
	{
		uint16_t v = bit(sel[0], 0) ? e0i.ival : e0o.ival;
		for (unsigned n = 1; n < M66291_ENDPOINTS; n++)
		{
			const Ep &e = ep[n];
			if (e.valid && (e.in ? !e.ival : e.ival))
				v |= 1 << n;
		}
		return v;
	}
	case 0x5a: return port_cntl;
	case 0x5c: return port_data;
	case 0x5e: return iadj;
	default:
		if (reg >= 0x60 && reg < 0x78)
		{
			const int n = ((reg - 0x60) >> 2) + 1;
			return reg & 2 ? cfg1[n] : cfg0[n];
		}
		return 0;
	}
}

static int fifo_port(unsigned reg)
{
	switch (reg)
	{
	case 0x34: return 0;
	case 0x44: return 1;
	case 0x4c: return 2;
	case 0x54: return 3;
	default: return -1;
	}
}

uint16_t M66291::read(unsigned offset, uint16_t mask)
{
	const unsigned reg = offset & (M66291_REGISTERS - 2);
	const int port = fifo_port(reg);
	const uint16_t data = port >= 0 ? fifo_read(port, mask) : peek(reg);
	update_dreq();
	return data;
}

void M66291::write(unsigned offset, uint16_t data, uint16_t mask)
{
	const unsigned reg = offset & (M66291_REGISTERS - 2);
	const int port = fifo_port(reg);
	if (port >= 0)
	{
		fifo_write(port, data, mask);
		update_dreq();
		return;
	}

	const uint16_t old = peek(reg);
	data = (uint16_t)((old & ~mask) | (data & mask));

	switch (reg)
	{
	case 0x00:
		enable = data & 0xf301;
		if (bit(old, 0) && !bit(data, 0))
			reset_soft();
		break;

	case 0x04:
		for (unsigned n = 1; n < M66291_ENDPOINTS; n++)
			if (bit(data, n))
				ep[n].seq = false;
		break;

	case 0x0a:
		isoc = data & 0x800;
		break;

	case 0x0c:
		sof_cnt = data & 0xc000;
		break;

	case 0x0e:
		pol = data & 0xff07;
		update_irq();
		break;

	case 0x10:
		en[0] = data;
		update_irq();
		break;

	case 0x12: case 0x14: case 0x16:
		en[(reg - 0x10) >> 1] = data & 0x7f;
		update_irq();
		break;

	case 0x18:
		if (!bit(data, 15)) vbus_int = false;
		if (!bit(data, 14)) resm = false;
		if (!bit(data, 13)) sofr = false;
		if (!bit(data, 12)) dvst = false;
		if (!bit(data, 11)) ctrt = false;
		if (!bit(data, 3)) valid = false;
		update_irq(true);
		break;

	case 0x1a:
		if (bit(pol, 2))
		{
			rdy &= data;
			update_irq(true);
		}
		break;

	case 0x1c:
		nrdy &= data;
		update_irq(true);
		break;

	case 0x1e:
		emp &= data;
		update_irq(true);
		break;

	case 0x28:
		ctrl = data & 0xbfbf;
		config_ep0();
		break;

	case 0x2a:
		ep0_mxps = data & 0x7f;
		config_ep0();
		break;

	case 0x2c:
		auto_resp_on = data & 3;
		break;

	case 0x30:
		sel[0] = data & 0x8481;
		break;

	case 0x32:
		fifo_control_w(0, data);
		break;

	case 0x36:
		ep0_sdln = data & 0x1ff;
		config_ep0();
		break;

	case 0x40:
	{
		sel[1] = data & 0x80cf;
		Ep *e = port_ep(1);
		if (bit(data, 12) && e)
		{
			if (!e->in && e->ival)
				e->rd = 0;
			else if (e->in && !e->ival)
				e->cpu_len = 0;
		}
		break;
	}

	case 0x42:
		fifo_control_w(1, data);
		break;

	case 0x46:
	{
		Ep *e = port_ep(1);
		if (e && bit(data, 13) && !e->in && e->acc_len)
		{
			const unsigned n = e->acc_len;
			e->acc_len = 0;
			rx_store(*e, e->acc, n);
		}
		if (e && bit(data, 12) && e->in)
		{
			e->sie_len = 0;
			e->sie_full = false;
			e->sie_pos = 0;
			e->zlp_pending = false;
			if (!e->dbl)
				e->ival = false;
		}
		break;
	}

	case 0x48:
	case 0x50:
	{
		const int p = reg == 0x48 ? 2 : 3;
		sel[p] = data & 0xefcf;
		Ep *e = port_ep(p);
		if (bit(data, 12) && e)
		{
			if (!e->in && e->ival)
				e->rd = 0;
			else if (e->in && !e->ival)
				e->cpu_len = 0;
		}
		break;
	}

	case 0x4a:
		fifo_control_w(2, data);
		break;

	case 0x52:
		fifo_control_w(3, data);
		break;

	case 0x4e:
		trn_cmp[0] = data;
		break;

	case 0x56:
		trn_cmp[1] = data;
		break;

	case 0x5a:
		port_cntl = data & 0x7f7f;
		break;

	case 0x5c:
		port_data = data & 0x7f;
		break;

	case 0x5e:
		iadj = data & 1;
		break;

	default:
		if (reg >= 0x60 && reg < 0x78)
		{
			const int n = ((reg - 0x60) >> 2) + 1;
			Ep &e = ep[n];
			if (reg & 2)
			{
				const bool aclr = bit(data, 11), was = bit(cfg1[n], 11);
				cfg1[n] = data & 0xdfff;
				config_ep(n);
				if (aclr && !was)
				{
					const bool seq = e.seq;
					const uint16_t trn = e.trn;
					clear(e);
					e.seq = seq;
					e.trn = trn;
				}
			}
			else if (cfg0[n] != data)
			{
				cfg0[n] = data;
				config_ep(n);
				const uint16_t trn = e.trn;
				clear(e);
				e.trn = trn;
				rdy &= ~(1 << n);
			}
		}
		break;
	}

	update_dreq();
}

/* ---------------------------------------------------------------- the state */

void M66291::state(StateRegistry *reg)
{
	reg->var(1, enable);
	reg->var(2, isoc);
	reg->var(3, sof_cnt);
	reg->var(4, pol);
	reg->array(5, en);
	reg->var(6, frame);
	reg->flag(7, vbus);
	reg->flag(8, vbus_int);
	reg->flag(9, resm);
	reg->flag(10, sofr);
	reg->flag(11, dvst);
	reg->flag(12, ctrt);
	reg->var(13, dvsq);
	reg->flag(14, suspended);
	reg->flag(15, valid);
	reg->var(16, ctsq);
	reg->var(17, rdy);
	reg->var(18, nrdy);
	reg->var(19, emp);
	reg->var(20, usb_addr);
	reg->array(21, setup_packet);
	reg->var(22, ctrl);
	reg->var(23, ep0_mxps);
	reg->var(24, auto_resp_on);
	reg->var(25, ep0_sdln);
	reg->array(26, sel);
	reg->var(27, ep0_pid);
	reg->flag(28, ccpl);
	reg->flag(29, data_acked);
	reg->flag(30, req_in);
	reg->array(31, trn_cmp);
	reg->flag_array(32, tren);
	reg->var(33, port_cntl);
	reg->var(34, port_data);
	reg->var(35, iadj);
	reg->array(36, cfg0);
	reg->array(37, cfg1);
	reg->flag_array(38, pin_active);
	reg->flag_array(39, pin_pulsing);
	reg->flag_array(40, dreq_active);
	reg->flag(41, auto_resp);
	Ep *all[M66291_ENDPOINTS + 2];
	for (unsigned n = 0; n < M66291_ENDPOINTS; n++)
		all[n] = &ep[n];
	all[M66291_ENDPOINTS] = &e0o;
	all[M66291_ENDPOINTS + 1] = &e0i;
	for (unsigned n = 0; n < M66291_ENDPOINTS + 2; n++)
	{
		Ep &e = *all[n];
		const unsigned id = 100 + 30 * n;
		reg->var(id + 0, e.idx);
		reg->flag(id + 1, e.in);
		reg->flag(id + 2, e.valid);
		reg->flag(id + 3, e.dbl);
		reg->flag(id + 4, e.cont);
		reg->flag(id + 5, e.nulmd);
		reg->flag(id + 6, e.octl);
		reg->var(id + 7, e.mxps);
		reg->var(id + 8, e.cap);
		reg->flag(id + 9, e.seq);
		reg->flag(id + 10, e.ival);
		reg->flag(id + 11, e.sie_full);
		reg->flag(id + 12, e.zlp_pending);
		reg->var(id + 13, e.rd);
		reg->var(id + 14, e.sie_pos);
		reg->var(id + 15, e.trn);
		reg->var(id + 16, e.cpu_len);
		reg->var(id + 17, e.sie_len);
		reg->var(id + 18, e.acc_len);
		reg->array(id + 19, e.cpu);
		reg->array(id + 20, e.sie);
		reg->array(id + 21, e.acc);
	}
}
}
