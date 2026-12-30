#include "core/state.h"
#include "periph/korg_ws_ksp_hle.h"

namespace scemu::periph
{

namespace
{

constexpr uint64_t NEVER = UINT64_MAX;
/* from the CPU, by the upper four bits */
constexpr uint8_t SELECT = 0x40;
constexpr uint8_t PORT = 0x60;

}

void KorgWsKspHle::init(uint32_t clock, int channels)
{
	*this = KorgWsKspHle{};
	start_ = clock / 100;
	gap_ = clock / 2000;
	channels_ = channels;
	power_on();
}

void KorgWsKspHle::power_on()
{
	request = false;
	rxd = true;
	port = {};
	port_sent = false;
	due = NEVER;
	running_ = false;
	srdy_ = false;
	tx_ = rx_ = bits_ = select_ = 0;
	clear();
	switches_seen_ = {};
	analog_seen_ = {};
}

void KorgWsKspHle::run(bool on, uint64_t now)
{
	if (on == running_)
		return;
	running_ = on;
	clear();
	srdy_ = false;
	select_ = 0;
	request = false;
	if (on)
		scan(true, false, channels_);
	due = on ? now + start_ : NEVER;
}

void KorgWsKspHle::ready(uint64_t now)
{
	if (now < due)
		return;
	if (!queued())
		scan(false, false, channels_);
	tx_ = queued() ? take() : 0;
	rx_ = 0;
	bits_ = 0;
	srdy_ = true;
	rxd = tx_ & 1;
	request = true;
	due = NEVER;
}

void KorgWsKspHle::bit(bool level, uint64_t now)
{
	if (!srdy_)
		return;
	if (bits_ == 0)
		request = false;
	rx_ = (uint8_t)(rx_ >> 1 | (level ? 0x80 : 0));
	if (++bits_ < 8)
	{
		rxd = (tx_ >> bits_) & 1;
		return;
	}
	srdy_ = false;
	rxd = true;
	if ((rx_ & 0xf0) == SELECT)
		select_ = rx_ & 1;
	else if ((rx_ & 0xf0) == PORT)
	{
		port[select_] = rx_ & 0x0f;
		port_sent = true;
	}
	due = now + gap_;
}

/* the bits a byte has, and the port they select */
bool KorgWsKspHle::state_restored(void *user)
{
	const KorgWsKspHle *k = static_cast<const KorgWsKspHle *>(user);
	return k->bits_ <= 8 && k->select_ < KORG_WS_KSP_PORTS;
}

void KorgWsKspHle::state(core::StateRegistry *reg)
{
	reg->after_load(state_restored, this);
	reg->array(1, switches);
	reg->array(2, analog);
	reg->flag(3, request);
	reg->flag(4, rxd);
	reg->array(5, port);
	reg->var(6, due);
	reg->flag(7, running_);
	reg->flag(8, srdy_);
	reg->var(9, tx_);
	reg->var(10, rx_);
	reg->var(11, bits_);
	reg->var(12, select_);
	reg->array(13, switches_seen_);
	reg->array(14, analog_seen_);
	reg->array(15, queue_);
	reg->var(16, head_);
	reg->var(17, tail_);
	reg->flag(18, port_sent);
}

}
