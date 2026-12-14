#include <type_traits>
#include <cstring>
#include "dsp/mix.h"
#include "core/state.h"

namespace scemu::dsp
{

static_assert(std::is_standard_layout_v<Mix> && std::is_trivially_copyable_v<Mix>, "the chip is plain data");
using namespace scemu::core;


enum { CONTROL_STEREO_OFF = 0x0040, CONTROL_THROUGH = 0x0080, CONTROL_RUN = 0x0100 };
enum { REG_CONTROL = 0x00, REG_DATA = 0x03, REG_SELECT = 0x20 };

static int64_t clamp64(int64_t v, int64_t lo, int64_t hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

void Mix::init()
{
	*this = Mix{};
	reset();
}

void Mix::reset()
{
	regs = {};
	voice.fill(0x0001);
	select = 0;
}

void Mix::set_serial_callback(SerialFn fn, void *user)
{
	serial = fn;
	serial_user = user;
}

uint16_t Mix::read(uint32_t offset) const
{
	return regs[offset & (MIX_REGS - 1)];
}

void Mix::write(uint32_t offset, uint16_t data)
{
	offset &= MIX_REGS - 1;
	regs[offset] = data;
	if (offset >= REG_SELECT)
		select = offset - REG_SELECT;
	else if (offset == REG_DATA)
		voice[select] = data;
}

void Mix::set_input(int which, int32_t word)
{
	input[which] = word;
}

void Mix::set_serial_input(int32_t left, int32_t right)
{
	serial_input[0] = left;
	serial_input[1] = right;
}

void Mix::run_sample()
{
	const uint16_t control = regs[REG_CONTROL];
	if (!(control & CONTROL_RUN))
	{
		output = {};
		serial_output[0] = serial_output[1] = 0;
		return;
	}
	const bool stereo = !(control & CONTROL_STEREO_OFF);

	int64_t out[MIX_OUTPUTS] = { 0 };
	for (int v = 0; v < MIX_VOICES; v++)
	{
		const uint16_t word = voice[v];
		const int32_t in = input[v];
		if (!in)
			continue;
		if (stereo)
		{
			out[MIX_OUTPUT_LEFT] += (int64_t)in * ((word >> 4) & 0x3f);
			out[MIX_OUTPUT_RIGHT] += (int64_t)in * ((word >> 10) & 0x3f);
		}
		const int assign = (word >> 1) & 7;
		if (!(word & 1) && (assign >= MIX_OUTPUT_INDIVIDUAL || !stereo))
			out[assign] += (int64_t)in << 6;
	}
	for (int o = 0; o < MIX_OUTPUTS; o++)
		output[o] = (int32_t)clamp64(out[o] >> 6, -MIX_FULL_SCALE - 1, MIX_FULL_SCALE);
	for (int c = 0; c < 2; c++)
	{
		const int32_t word = (control & CONTROL_THROUGH)
				? (int32_t)clamp64(serial_input[c], -0x800000, 0x7fffff)
				: (int32_t)((uint32_t)output[MIX_OUTPUT_LEFT + c] << 4);
		serial_output[c] = word;
	}
	if (serial)
	{
		serial(serial_user, 0, (uint32_t)serial_output[1] & 0xffffff);
		serial(serial_user, 1, (uint32_t)serial_output[0] & 0xffffff);
	}
}

void Mix::state(StateRegistry *reg)
{
	reg->array(1, regs);
	reg->array(2, voice);
	reg->var(3, select);
}
}
