#include <string.h>
#include "dsp/mix.h"
#include "core/state.h"

enum { CONTROL_STEREO_OFF = 0x0040, CONTROL_THROUGH = 0x0080, CONTROL_RUN = 0x0100 };
enum { REG_CONTROL = 0x00, REG_DATA = 0x03, REG_SELECT = 0x20 };

static int64_t clamp64(int64_t v, int64_t lo, int64_t hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

void mix_init(mix_t *mix)
{
	memset(mix, 0, sizeof(*mix));
	mix_reset(mix);
}

void mix_reset(mix_t *mix)
{
	memset(mix->regs, 0, sizeof(mix->regs));
	for (int v = 0; v < MIX_VOICES; v++)
		mix->voice[v] = 0x0001;
	mix->select = 0;
}

void mix_set_serial_callback(mix_t *mix, mix_serial_fn fn, void *user)
{
	mix->serial = fn;
	mix->serial_user = user;
}

uint16_t mix_read(const mix_t *mix, uint32_t offset)
{
	return mix->regs[offset & (MIX_REGS - 1)];
}

void mix_write(mix_t *mix, uint32_t offset, uint16_t data)
{
	offset &= MIX_REGS - 1;
	mix->regs[offset] = data;
	if (offset >= REG_SELECT)
		mix->select = (uint8_t)(offset - REG_SELECT);
	else if (offset == REG_DATA)
		mix->voice[mix->select] = data;
}

void mix_set_input(mix_t *mix, int voice, int32_t word)
{
	mix->input[voice] = word;
}

void mix_set_serial_input(mix_t *mix, int32_t left, int32_t right)
{
	mix->serial_input[0] = left;
	mix->serial_input[1] = right;
}

void mix_run_sample(mix_t *mix)
{
	const uint16_t control = mix->regs[REG_CONTROL];
	if (!(control & CONTROL_RUN))
	{
		memset(mix->output, 0, sizeof(mix->output));
		mix->serial_output[0] = mix->serial_output[1] = 0;
		return;
	}
	const bool stereo = !(control & CONTROL_STEREO_OFF);

	int64_t out[MIX_OUTPUTS] = { 0 };
	for (int v = 0; v < MIX_VOICES; v++)
	{
		const uint16_t word = mix->voice[v];
		const int32_t in = mix->input[v];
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
		mix->output[o] = (int32_t)clamp64(out[o] >> 6, -MIX_FULL_SCALE - 1, MIX_FULL_SCALE);
	for (int c = 0; c < 2; c++)
	{
		const int32_t serial = (control & CONTROL_THROUGH)
				? (int32_t)clamp64(mix->serial_input[c], -0x800000, 0x7fffff)
				: (int32_t)((uint32_t)mix->output[MIX_OUTPUT_LEFT + c] << 4);
		mix->serial_output[c] = serial;
	}
	if (mix->serial)
	{
		mix->serial(mix->serial_user, 0, (uint32_t)mix->serial_output[1] & 0xffffff);
		mix->serial(mix->serial_user, 1, (uint32_t)mix->serial_output[0] & 0xffffff);
	}
}

void mix_state(mix_t *mix, state_registry_t *reg)
{
	state_array(reg, 1, mix->regs);
	state_array(reg, 2, mix->voice);
	state_var(reg, 3, mix->select);
}
