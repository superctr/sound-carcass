#include "dsp/tvf.h"
#include "core/state.h"

#include <string.h>

void tvf_init(tvf_t *tvf, uint32_t rate)
{
	memset(tvf, 0, sizeof(*tvf));
	tvf->rate = rate;
}

void tvf_set_rate(tvf_t *tvf, uint32_t rate)
{
	tvf->rate = rate;
}

void tvf_reset(tvf_t *tvf)
{
	memset(tvf->regs, 0, sizeof(tvf->regs));
	memset(tvf->voices, 0, sizeof(tvf->voices));
	tvf->result = 0;
	tvf->bus = 0;
}

/* ---------------------------------------------------------------- the window */

uint16_t tvf_read(const tvf_t *tvf, unsigned offset)
{
	const unsigned word = offset & (TVF_WORDS - 1);
	const tvf_voice_t *v = &tvf->voices[tvf->regs[TVF_READBACK_SELECT] & (TVF_VOICES - 1)];
	switch (word)
	{
	case TVF_READBACK_LOW: return (uint16_t)(((v->regs[TVF_DAMPING] & 0xff) << 8) | ((v->regs[TVF_FLAGS] >> 8) & 0x06));
	case TVF_READBACK_HIGH: return (v->regs[TVF_DAMPING] >> 8) & 0x1f;
	default: return 0;
	}
}

static void ramp_jump(tvf_ramp_t *r, uint16_t data)
{
	r->target = r->value = (int32_t)data << (TVF_COEFFICIENT_FRACTION_BITS - 14);
	r->rate = 0;
}

static void ramp_set(tvf_ramp_t *r, uint16_t data, uint16_t command)
{
	static const int32_t MANTISSA[4] = { 16, 13, 11, 9 };
	r->target = (int32_t)data << (TVF_COEFFICIENT_FRACTION_BITS - 14);
	r->start = r->value;
	r->elapsed = 0;
	switch (command & 0x1f)
	{
	case 0x00: r->rate = 128; r->shift = 7; break;
	case 0x1f: r->rate = 1; r->shift = 11; break;
	default: r->rate = MANTISSA[command & 3]; r->shift = 7 + ((command >> 2) & 7); break;
	}
	if (r->value == r->target)
		r->rate = 0;
}

static inline void ramp_advance(tvf_ramp_t *r)
{
	if (r->rate)
	{
		const int64_t progress = (int64_t)++r->elapsed * r->rate;
		if (progress >= ((int64_t)1 << r->shift))
		{
			r->value = r->target;
			r->rate = 0;
		}
		else
			r->value = (int32_t)(r->start + (int64_t)(r->target - r->start) * progress / ((int64_t)1 << r->shift));
	}
}

static void voice_w(tvf_t *tvf, int n, unsigned word, uint16_t data)
{
	tvf_voice_t *v = &tvf->voices[n];
	v->regs[word] = data;
	switch (word)
	{
	case TVF_READBACK_LOW:
	case TVF_READBACK_HIGH:
	case TVF_STATE_A:
	case TVF_STATE_B:
	case TVF_STATE_C:
	case TVF_STATE_D:
	case TVF_STATE_F:
		v->low = 0;
		v->band = 0;
		break;

	case TVF_STATE_E:
		v->low = 0;
		v->band = 0;
		ramp_jump(&v->amplitude, data);
		break;

	case TVF_CUTOFF_INITIAL:
		ramp_jump(&v->cutoff, data);
		break;

	case TVF_CUTOFF:
		if (data & 0x8000)
			ramp_jump(&v->cutoff, data & 0x7fff);
		else
			ramp_set(&v->cutoff, data, tvf->regs[TVF_COMMAND]);
		break;

	case TVF_AMPLITUDE:
		if (data & 0x8000)
			ramp_jump(&v->amplitude, data & 0x7fff);
		else
			ramp_set(&v->amplitude, data, tvf->regs[TVF_COMMAND]);
		break;
	}
}

void tvf_write(tvf_t *tvf, unsigned offset, uint16_t data)
{
	const unsigned word = offset & (TVF_WORDS - 1);
	switch (word)
	{
	case TVF_KEY_HIGH:
	case TVF_KEY_LOW:
	case TVF_VOICES_IN_USE:
	case TVF_SUMMING:
	case TVF_COMMAND:
	case TVF_SELECT:
	case TVF_READBACK_SELECT:
		tvf->regs[word] = data;
		return;

	default:
		voice_w(tvf, tvf->regs[TVF_SELECT] & (TVF_VOICES - 1), word, data);
		return;
	}
}

/* ---------------------------------------------------------------- the channels */

static inline int64_t rounded_shift(int64_t value, int bits)
{
	const int64_t half = (int64_t)1 << (bits - 1);
	return (value + half - (value < 0)) >> bits;
}

static inline int32_t saturate(int64_t value)
{
	return (int32_t)(value < -(int64_t)TVF_FULL_SCALE ? -(int64_t)TVF_FULL_SCALE : value > TVF_FULL_SCALE ? TVF_FULL_SCALE : value);
}

static inline int32_t amplify(const tvf_voice_t *v, int64_t sample)
{
	return saturate(rounded_shift(sample * v->amplitude.value, TVF_COEFFICIENT_FRACTION_BITS));
}

static inline int32_t filter(tvf_voice_t *v, int64_t sample)
{
	const int32_t f = v->cutoff.value;
	const int32_t low = saturate(v->low + rounded_shift((int64_t)f * v->band, TVF_COEFFICIENT_FRACTION_BITS));
	const int32_t high = saturate(sample - low - rounded_shift((int64_t)v->regs[TVF_DAMPING] * v->band, 12));
	v->low = low;
	v->band = saturate(v->band + rounded_shift((int64_t)f * high, TVF_COEFFICIENT_FRACTION_BITS));
	switch ((v->regs[TVF_FLAGS] >> 9) & 3)
	{
	case TVF_MODE_HPF: return high;
	case TVF_MODE_BPF: return v->band;
	default: return low;
	}
}

static bool keeps_sum(const tvf_t *tvf, int n)
{
	switch (tvf->regs[TVF_SUMMING] & 7)
	{
	case 0: return false;
	case 1: return n & 1;
	case 2: return n & 3;
	case 3: return n & 7;
	case 4: return n != 0;
	default: return true;
	}
}

static bool emits(const tvf_t *tvf, int n)
{
	switch (tvf->regs[TVF_SUMMING] & 7)
	{
	case 0: return true;
	case 1: return n & 1;
	case 2: return (n & 3) == 3;
	case 3: return (n & 7) == 7;
	case 4: return n == TVF_VOICES - 1;
	default: return false;
	}
}

static void pair(tvf_t *tvf, int n, int32_t first, int32_t second)
{
	tvf_voice_t *a = &tvf->voices[n];
	tvf_voice_t *b = &tvf->voices[n + 1];
	ramp_advance(&a->cutoff);
	ramp_advance(&a->amplitude);
	ramp_advance(&b->cutoff);
	ramp_advance(&b->amplitude);

	const int32_t previous = tvf->result;
	const bool mixes_second = (a->regs[TVF_FLAGS] >> 8) & 1;
	const int structure = (a->regs[TVF_FLAGS] >> 11) & 3;
	int32_t result_a = 0;
	int32_t result_b;
	switch (structure)
	{
	case TVF_PAIR_SUM_THEN_FILTERS:
		result_b = amplify(b, filter(b, filter(a, (int64_t)first + second)));
		break;

	case TVF_PAIR_RING_THEN_FILTERS:
	{
		const int64_t ring = rounded_shift(8 * (int64_t)amplify(a, first) * second, TVF_SAMPLE_FRACTION_BITS) + (mixes_second ? second : 0);
		result_b = amplify(b, filter(b, filter(a, ring)));
		break;
	}

	case TVF_PAIR_FILTERS_THEN_RING:
	{
		const int32_t filtered = filter(b, second);
		const int64_t ring = rounded_shift(8 * (int64_t)amplify(a, filter(a, first)) * filtered, TVF_SAMPLE_FRACTION_BITS) + (mixes_second ? filtered : 0);
		result_b = amplify(b, ring);
		break;
	}

	default:
		result_a = amplify(a, filter(a, first));
		if (keeps_sum(tvf, n))
			result_a = saturate((int64_t)result_a + previous);
		result_b = amplify(b, filter(b, second));
		break;
	}

	int32_t carry;
	if (structure == TVF_PAIR_INDEPENDENT)
		carry = keeps_sum(tvf, n + 1) ? result_a : 0;
	else
		carry = ((tvf->regs[TVF_SUMMING] & 7) == 0 ? n == 0 : keeps_sum(tvf, n)) ? previous : 0;
	result_b = saturate((int64_t)result_b + carry);
	tvf->result = result_b;

	if (structure == TVF_PAIR_INDEPENDENT && emits(tvf, n))
		tvf->bus = result_a;
	tvf->out[n] = tvf->bus;
	if (emits(tvf, n + 1))
		tvf->bus = result_b;
	tvf->out[n + 1] = tvf->bus;
}

static inline int32_t input(int32_t in)
{
	const int32_t c = in < -TVF_INPUT_ONE ? -TVF_INPUT_ONE : in > TVF_INPUT_ONE ? TVF_INPUT_ONE : in;
	return c * (TVF_SAMPLE_ONE / TVF_INPUT_ONE);
}

void tvf_run(tvf_t *tvf, const int32_t *in)
{
	const int last = tvf->regs[TVF_VOICES_IN_USE] & (TVF_VOICES - 1);
	for (int n = 0; n < TVF_VOICES; n += 2)
	{
		if (n <= last)
			pair(tvf, n, input(in[n]), input(in[n + 1]));
		else
			tvf->out[n] = tvf->out[n + 1] = 0;
	}
}

/* ---------------------------------------------------------------- the state */

static void voice_regs_put(state_writer_t *w, void *user)
{
	const tvf_t *tvf = user;
	for (int n = 0; n != TVF_VOICES; n++)
		for (int i = 0; i != TVF_WORDS; i++)
			put16(w, tvf->voices[n].regs[i]);
}

static void voice_regs_get(state_reader_t *r, void *user)
{
	tvf_t *tvf = user;
	for (int n = 0; n != TVF_VOICES; n++)
		for (int i = 0; i != TVF_WORDS; i++)
			tvf->voices[n].regs[i] = get16(r);
}

void tvf_state(tvf_t *tvf, state_registry_t *reg)
{
	state_array(reg, 1, tvf->regs);
	state_custom(reg, 2, voice_regs_put, voice_regs_get, tvf);
	state_field(reg, 3, tvf->voices, TVF_VOICES, cutoff.value);
	state_field(reg, 4, tvf->voices, TVF_VOICES, cutoff.start);
	state_field(reg, 5, tvf->voices, TVF_VOICES, cutoff.target);
	state_field(reg, 8, tvf->voices, TVF_VOICES, amplitude.value);
	state_field(reg, 9, tvf->voices, TVF_VOICES, amplitude.start);
	state_field(reg, 10, tvf->voices, TVF_VOICES, amplitude.target);
	state_field(reg, 13, tvf->voices, TVF_VOICES, low);
	state_field(reg, 14, tvf->voices, TVF_VOICES, band);
	state_var(reg, 15, tvf->rate);
	state_field(reg, 16, tvf->voices, TVF_VOICES, cutoff.elapsed);
	state_field(reg, 17, tvf->voices, TVF_VOICES, cutoff.rate);
	state_field(reg, 18, tvf->voices, TVF_VOICES, cutoff.shift);
	state_field(reg, 19, tvf->voices, TVF_VOICES, amplitude.elapsed);
	state_field(reg, 20, tvf->voices, TVF_VOICES, amplitude.rate);
	state_field(reg, 21, tvf->voices, TVF_VOICES, amplitude.shift);
	state_var(reg, 22, tvf->result);
	state_var(reg, 23, tvf->bus);
}
