#include <algorithm>
#include <type_traits>
#include <cstring>
#include "periph/jd990_hle.h"
#include "core/state.h"

namespace scemu::periph
{

constexpr uint32_t TICKS_PER_SECOND = 1000u;
constexpr uint32_t FXM_PER_SECOND = 10000u;
constexpr int LFO_TICKS = 10;
constexpr int SONG_TICKS = 5;
constexpr int SENSE_TICKS = 300;
constexpr int RESUME_TICKS = 2;

static_assert(std::is_standard_layout_v<Jd990Hle> && std::is_trivially_copyable_v<Jd990Hle>, "the chip is plain data");
using namespace scemu::core;
using namespace scemu::cpu;
using namespace scemu::dsp;


enum
{
	DR4H = 0x08, DR5H = 0x0a, DR6H = 0x0c, DR6L = 0x0d, DR7H = 0x0e, DR10H = 0x14, DR12H = 0x18, DR24H = 0x30, DR25H = 0x32,
	DR26H = 0x34, DR27H = 0x36, DR31H = 0x3e
};

enum { ISF_MAILBOX = 0, ISF_PANEL = 3, ISF_SONG = 4, ISF_SENSE = 8, ISF_TICK = 9, ISF_ENCODER = 10, ISF_CARD_IN = 11, ISF_CARD_OUT = 15 };

constexpr int ICF_SYNC = 14;

constexpr int CONTROL_DISPLAY = 0x01;
constexpr int CONTROL_SENSE = 0x10;

constexpr int RAM_MAILBOX = 0x7e85;
constexpr int RAM_FXM_CODE = 0xfb78;
constexpr int RAM_SYNC = 0xfba8;
constexpr int RAM_LFO1 = 0xfbc0;
constexpr int RAM_LFO2 = 0xfbf0;
constexpr int RAM_LFO_RATE = 0x01e0;
constexpr int RAM_LAMPS = 0xff80;
constexpr int RAM_SCAN = 0xff90;
constexpr int RAM_SCAN_BEFORE = 0xff98;
constexpr int RAM_FXM_HIGH = 0xffa0;
constexpr int RAM_FXM_LOW = 0xffd0;

constexpr int SED_MWRITE = 0x42;
constexpr int SYNC_SLOTS = 4;

static uint16_t ram16(const Jd990Hle *h, uint32_t address)
{
	return (h->ram[address & 0xffff] << 8) | h->ram[(address + 1) & 0xffff];
}

static void ram16_write(Jd990Hle *h, uint32_t address, uint16_t data)
{
	h->ram[address & 0xffff] = data >> 8;
	h->ram[(address + 1) & 0xffff] = data;
}

static uint16_t dr16(const Jd990Hle *h, int offset)
{
	return (h->cpu->isp_dr(offset) << 8) | h->cpu->isp_dr(offset + 1);
}

void Jd990Hle::init(H8500 *h8, uint8_t *work_ram, Sed1335 *sed, Ep *pcm)
{
	*this = Jd990Hle{};
	cpu = h8;
	ram = work_ram;
	lcd = sed;
	ep = pcm;
}

void Jd990Hle::reset()
{
	running = false;
	tick_phase = 0;
	fxm_phase = 0;
	control = 0;
	scan_column = 0;
	scan_held = false;
	resume_ticks = 0;
	std::ranges::fill(scan_state, 0);
	sense_ticks = 0;
	sense_counting = false;
	std::ranges::fill(fxm_count, 0);
	std::ranges::fill(fxm_side, 0);
	lfo_tick = 0;
	song_tick = 0;
	encoder = 0;
	lamps = 0;
}

void Jd990Hle::dr_write(int offset, uint8_t data)
{
	if (offset != DR6H)
		return;
	const bool start = (control & CONTROL_DISPLAY) && !(data & CONTROL_DISPLAY);
	control = data;
	sense_counting = !(data & CONTROL_SENSE);
	sense_ticks = 0;
	if (!start)
		return;
	const uint16_t source = dr16(this, DR7H);
	const uint16_t count = dr16(this, DR10H);
	lcd->write_command(SED_MWRITE);
	for (uint16_t n = 0; n < count; n++)
		lcd->data_write(ram[(uint16_t)(source + n)]);
}

void Jd990Hle::held(bool hold)
{
	running = !hold;
	tick_phase = 0;
	fxm_phase = 0;
}

void Jd990Hle::card(bool in)
{
	cpu->isp_raise(in ? ISF_CARD_IN : ISF_CARD_OUT);
}

void Jd990Hle::ctrl5(bool high)
{
	if (scan_held && !high)
	{
		cpu->isp_dr_write(DR12H, 0x01);
		resume_ticks = RESUME_TICKS;
	}
	scan_held = high;
}

static void sync(Jd990Hle *h)
{
	if (!((h->cpu->isp_icf() >> ICF_SYNC) & 1))
		return;
	h->cpu->isp_set_icf(ICF_SYNC, false);
	const uint32_t slaves = ((uint32_t)dr16(h, DR25H) << 16) | dr16(h, DR24H);
	const unsigned count = h->cpu->isp_dr(DR6L);
	for (unsigned n = 0; n < count && n < SYNC_SLOTS; n++)
	{
		const uint32_t at = RAM_SYNC + 6 * n;
		const uint16_t voice = ram16(h, at);
		if (voice < JD990_HLE_VOICES && ((slaves >> voice) & 1))
			h->ep->voice_restart(voice, ram16(h, at + 2), ram16(h, at + 4));
	}
}

static void fxm(Jd990Hle *h)
{
	if (h->cpu->isp_icf() & 1)
		return;
	const uint32_t keyed = ((uint32_t)dr16(h, DR27H) << 16) | dr16(h, DR26H);
	for (int v = 0; v < JD990_HLE_VOICES; v++)
	{
		const uint8_t code = h->ram[RAM_FXM_CODE + 2 * v];
		if (!code || !((keyed >> v) & 1))
			continue;
		if (++h->fxm_count[v] < code)
			continue;
		h->fxm_count[v] = 0;
		h->fxm_side[v] ^= 1;
		h->ep->voice_pitch_w(v, ram16(h, (h->fxm_side[v] ? RAM_FXM_HIGH : RAM_FXM_LOW) + 2 * (uint32_t)v));
	}
}

static void lfo_walk(Jd990Hle *h)
{
	static const uint32_t TABLES[2] = { RAM_LFO1, RAM_LFO2 };
	for (int v = 0; v < JD990_HLE_VOICES; v++)
		for (int n = 0; n < 2; n++)
		{
			const uint32_t at = TABLES[n] + 2 * (uint32_t)v;
			const uint16_t phase = ram16(h, at);
			const uint32_t sum = (uint32_t)(phase & 0x7fff) + ram16(h, at + RAM_LFO_RATE);
			ram16_write(h, at, (sum & 0x7fff) | (phase & 0x8000) | (sum >= 0x8000 ? 0x8000 : 0));
		}
}

static void tick(Jd990Hle *h)
{
	h->cpu->isp_raise(ISF_TICK);
	if (++h->song_tick == SONG_TICKS)
	{
		h->song_tick = 0;
		if (h->cpu->isp_ief() & (1u << ISF_SONG))
			h->cpu->isp_raise(ISF_SONG);
	}
	if (h->ram[RAM_MAILBOX])
		h->cpu->isp_raise(ISF_MAILBOX);

	if (++h->lfo_tick == LFO_TICKS)
	{
		h->lfo_tick = 0;
		lfo_walk(h);
	}

	if (h->resume_ticks && !--h->resume_ticks)
		h->cpu->isp_dr_write(DR12H, 0x00);

	uint32_t lamps = 0;
	for (int column = 0; column < JD990_HLE_LAMP_COLUMNS; column++)
		lamps |= (uint32_t)(h->ram[RAM_LAMPS + column] & 0x0f) << (4 * column);
	h->lamps = lamps;

	const uint8_t column = h->scan_column;
	h->scan_column = (h->scan_column + 1) & (JD990_HLE_COLUMNS - 1);
	const uint8_t keys = h->keys[column];
	if (!h->scan_held && keys != h->scan_state[column])
	{
		h->ram[RAM_SCAN_BEFORE + column] = h->scan_state[column];
		h->scan_state[column] = keys;
		h->ram[RAM_SCAN + column] = keys;
		h->cpu->isp_dr_write(DR5H, column);
		h->cpu->isp_raise(ISF_PANEL);
	}

	if (h->sense_counting)
	{
		h->sense_ticks++;
		h->cpu->isp_dr_write(DR4H, h->sense_ticks >> 1);
		if (h->sense_ticks == SENSE_TICKS)
		{
			h->sense_counting = false;
			h->cpu->isp_raise(ISF_SENSE);
		}
	}

	if (h->encoder)
	{
		const int32_t steps = h->encoder > 127 ? 127 : h->encoder < -128 ? -128 : h->encoder;
		h->encoder -= steps;
		h->cpu->isp_dr_write(DR31H, h->cpu->isp_dr(DR31H) + steps);
		h->cpu->isp_raise(ISF_ENCODER);
	}
}

void Jd990Hle::frame()
{
	if (!running)
		return;
	sync(this);
	fxm_phase += FXM_PER_SECOND;
	while (fxm_phase >= JD990_HLE_FRAME_RATE)
	{
		fxm_phase -= JD990_HLE_FRAME_RATE;
		fxm(this);
	}
	tick_phase += TICKS_PER_SECOND;
	while (tick_phase >= JD990_HLE_FRAME_RATE)
	{
		tick_phase -= JD990_HLE_FRAME_RATE;
		tick(this);
	}
}

void Jd990Hle::state(StateRegistry *reg)
{
	reg->flag(1, running);
	reg->var(2, tick_phase);
	reg->var(3, fxm_phase);
	reg->var(4, control);
	reg->var(5, scan_column);
	reg->flag(6, scan_held);
	reg->var(7, resume_ticks);
	reg->array(8, scan_state);
	reg->var(9, sense_ticks);
	reg->flag(10, sense_counting);
	reg->array(11, fxm_count);
	reg->array(12, fxm_side);
	reg->var(13, lfo_tick);
	reg->array(14, keys);
	reg->var(15, encoder);
	reg->var(16, lamps);
	reg->var(17, song_tick);
}
}
