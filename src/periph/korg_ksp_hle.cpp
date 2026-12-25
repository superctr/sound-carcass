#include "core/state.h"
#include "periph/korg_ksp_hle.h"

namespace scemu::periph
{

namespace
{

constexpr uint64_t NEVER = UINT64_MAX;
constexpr uint8_t ANALOG = 0x20;
constexpr uint8_t RELEASED = 0x40;
constexpr uint8_t PRESSED = 0x60;
/* from the CPU, by the upper four bits */
constexpr uint8_t COLUMN = 0x40;
constexpr uint8_t LAMPS = 0x60;
constexpr uint8_t CONTRAST = 0xb0;

}

void KorgKspHle::init(uint32_t clock)
{
	*this = KorgKspHle{};
	start_ = clock / 100;
	gap_ = clock / 2000;
	power_on();
}

void KorgKspHle::power_on()
{
	request = false;
	lamps = 0;
	due = NEVER;
	running_ = false;
	input = 0;
	column_ = 0;
	head_ = tail_ = 0;
	switches_seen_ = {};
	analog_seen_ = {};
}

void KorgKspHle::queue(uint8_t data)
{
	queue_[head_++] = data;
}

void KorgKspHle::scan(bool all)
{
	for (int line = 0; line < KORG_KSP_LINES; line++)
	{
		const uint8_t now = switches[line];
		const uint8_t changed = all ? 0xff : now ^ switches_seen_[line];
		switches_seen_[line] = now;
		for (int bit = 0; bit < 8; bit++)
			if ((changed >> bit) & 1)
			{
				queue((now >> bit) & 1 ? PRESSED : RELEASED);
				queue((uint8_t)(line * 8 + bit));
			}
	}
	for (int channel = 0; channel < KORG_KSP_CHANNELS; channel++)
		if (all || analog[channel] != analog_seen_[channel])
		{
			analog_seen_[channel] = analog[channel];
			queue((uint8_t)(ANALOG | channel));
			queue(analog[channel]);
		}
}

void KorgKspHle::run(bool on, uint64_t now)
{
	if (on == running_)
		return;
	running_ = on;
	head_ = tail_ = 0;
	request = false;
	if (on)
		scan(true);
	due = on ? now + start_ : NEVER;
}

void KorgKspHle::poll(uint64_t now)
{
	if (now < due)
		return;
	if (head_ == tail_)
		scan(false);
	due = NEVER;
	request = true;
}

uint8_t KorgKspHle::read(uint64_t now)
{
	const uint8_t kind = input & 0xf0;
	if (kind == COLUMN)
		column_ = input & (KORG_KSP_LAMP_COLUMNS - 1);
	else if (kind == LAMPS)
		lamps = (uint16_t)((lamps & ~(0xf << (4 * column_))) | (~input & 0xf) << (4 * column_));
	else if (kind == CONTRAST)
		contrast = input & 0xf;
	input = 0;
	request = false;
	if (running_)
		due = now + gap_;
	return head_ != tail_ ? queue_[tail_++] : 0;
}

/* the column the lamps are shifted by */
bool KorgKspHle::state_restored(void *user)
{
	return static_cast<const KorgKspHle *>(user)->column_ < KORG_KSP_LAMP_COLUMNS;
}

void KorgKspHle::state(core::StateRegistry *reg)
{
	reg->after_load(state_restored, this);
	reg->array(1, switches);
	reg->array(2, analog);
	reg->flag(3, request);
	reg->var(4, lamps);
	reg->var(5, contrast);
	reg->var(6, due);
	reg->flag(7, running_);
	reg->var(8, input);
	reg->var(9, column_);
	reg->array(10, switches_seen_);
	reg->array(11, analog_seen_);
	reg->array(12, queue_);
	reg->var(13, head_);
	reg->var(14, tail_);
}

}
