#include <type_traits>
#include "dsp/tvf.h"
#include "core/state.h"

#include <cstring>

namespace scemu::dsp
{

static_assert(std::is_standard_layout_v<Tvf> && std::is_trivially_copyable_v<Tvf>, "the chip is plain data");
using namespace scemu::core;


void Tvf::init(uint32_t hz)
{
	*this = Tvf{};
	rate = hz;
}

void Tvf::set_rate(uint32_t hz)
{
	rate = hz;
}

void Tvf::reset()
{
	regs = {};
	voices = {};
	result = 0;
	bus = 0;
	readback = 0;
}

/* ---------------------------------------------------------------- the window */

uint16_t Tvf::read(unsigned offset) const
{
	return offset & 1 ? (uint16_t)((readback >> 16) & 0xff) : (uint16_t)readback;
}

static uint32_t ramp_word(const Tvf::Ramp *r, bool target)
{
	return (uint32_t)(target ? r->target : r->value) >> (TVF_COEFFICIENT_FRACTION_BITS - 18);
}

static void select_w(Tvf *tvf, unsigned word, uint16_t data)
{
	const Tvf::Voice *v = &tvf->voices[data & (TVF_VOICES - 1)];
	if (word < TVF_SELECT_CURRENT)
	{
		if (((word >> 1) & 3) == ((TVF_READBACK_SELECT >> 1) & 3))
			tvf->readback = ((v->regs[TVF_DAMPING] & 0xff) << 8) | ((v->regs[TVF_FLAGS] >> 8) & 0x06) | ((uint32_t)((v->regs[TVF_DAMPING] >> 8) & 0x1f) << 16);
		return;
	}
	switch ((word >> 1) & 7)
	{
	case 0: tvf->readback = ramp_word(&v->cutoff, false); break;
	case 1: tvf->readback = ramp_word(&v->amplitude, false); break;
	case 4: tvf->readback = ramp_word(&v->cutoff, true); break;
	case 5: tvf->readback = ramp_word(&v->amplitude, true); break;
	case 6:
	case 7: tvf->readback = 0x0fffff; break;
	default: break;
	}
}

static void ramp_jump(Tvf::Ramp *r, uint16_t data)
{
	r->target = r->value = (int32_t)data << (TVF_COEFFICIENT_FRACTION_BITS - 14);
	r->rate = 0;
}

static void ramp_set(Tvf::Ramp *r, uint16_t data, uint16_t command)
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

static inline void ramp_advance(Tvf::Ramp *r)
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
			r->value = r->start + (int64_t)(r->target - r->start) * progress / ((int64_t)1 << r->shift);
	}
}

static void voice_w(Tvf *tvf, int n, unsigned word, uint16_t data)
{
	Tvf::Voice *v = &tvf->voices[n];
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

void Tvf::write(unsigned offset, uint16_t data)
{
	const unsigned word = offset & (TVF_WORDS - 1);
	switch (word)
	{
	case TVF_KEY_HIGH:
	case TVF_KEY_LOW:
	case TVF_VOICES_IN_USE:
	case TVF_SUMMING:
	case TVF_COMMAND:
		regs[word] = data;
		return;

	default:
		if (word >= TVF_SELECT)
		{
			regs[word] = data;
			select_w(this, word, data);
			return;
		}
		voice_w(this, regs[TVF_SELECT] & (TVF_VOICES - 1), word, data);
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
	if (value < -(int64_t)TVF_FULL_SCALE)
		return -(int32_t)TVF_FULL_SCALE;
	if (value > TVF_FULL_SCALE)
		return TVF_FULL_SCALE;
	return value;
}

static inline int32_t amplify(const Tvf::Voice *v, int64_t sample)
{
	return saturate(rounded_shift(sample * v->amplitude.value, TVF_COEFFICIENT_FRACTION_BITS));
}

static inline int32_t filter(Tvf::Voice *v, int64_t sample)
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

static bool keeps_sum(const Tvf *tvf, int n)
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

static bool emits(const Tvf *tvf, int n)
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

static void pair(Tvf *tvf, int n, int32_t first, int32_t second)
{
	Tvf::Voice *a = &tvf->voices[n];
	Tvf::Voice *b = &tvf->voices[n + 1];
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
	if (in < -TVF_INPUT_ONE)
		return -TVF_INPUT_ONE * (TVF_SAMPLE_ONE / TVF_INPUT_ONE);
	if (in > TVF_INPUT_ONE)
		return TVF_INPUT_ONE * (TVF_SAMPLE_ONE / TVF_INPUT_ONE);
	return in * (TVF_SAMPLE_ONE / TVF_INPUT_ONE);
}

void Tvf::run(const int32_t *in)
{
	const int last = regs[TVF_VOICES_IN_USE] & (TVF_VOICES - 1);
	for (int n = 0; n < TVF_VOICES; n += 2)
	{
		if (n <= last)
			pair(this, n, input(in[n]), input(in[n + 1]));
		else
			out[n] = out[n + 1] = 0;
	}
}

/* ---------------------------------------------------------------- the state */

static void voice_regs_put(StateWriter *w, void *user)
{
	const Tvf *tvf = static_cast<const Tvf *>(user);
	for (int n = 0; n != TVF_VOICES; n++)
		for (int i = 0; i != TVF_WORDS; i++)
			w->put16(tvf->voices[n].regs[i]);
}

static void voice_regs_get(StateReader *r, void *user)
{
	Tvf *tvf = static_cast<Tvf *>(user);
	for (int n = 0; n != TVF_VOICES; n++)
		for (int i = 0; i != TVF_WORDS; i++)
			tvf->voices[n].regs[i] = r->get16();
}

void Tvf::state(StateRegistry *reg)
{
	reg->array(1, regs);
	reg->custom(2, voice_regs_put, voice_regs_get, this);
	reg->field(3, voices.data(), TVF_VOICES, &voices[0].cutoff.value);
	reg->field(4, voices.data(), TVF_VOICES, &voices[0].cutoff.start);
	reg->field(5, voices.data(), TVF_VOICES, &voices[0].cutoff.target);
	reg->field(8, voices.data(), TVF_VOICES, &voices[0].amplitude.value);
	reg->field(9, voices.data(), TVF_VOICES, &voices[0].amplitude.start);
	reg->field(10, voices.data(), TVF_VOICES, &voices[0].amplitude.target);
	reg->field(13, voices.data(), TVF_VOICES, &voices[0].low);
	reg->field(14, voices.data(), TVF_VOICES, &voices[0].band);
	reg->var(15, rate);
	reg->field(16, voices.data(), TVF_VOICES, &voices[0].cutoff.elapsed);
	reg->field(17, voices.data(), TVF_VOICES, &voices[0].cutoff.rate);
	reg->field(18, voices.data(), TVF_VOICES, &voices[0].cutoff.shift);
	reg->field(19, voices.data(), TVF_VOICES, &voices[0].amplitude.elapsed);
	reg->field(20, voices.data(), TVF_VOICES, &voices[0].amplitude.rate);
	reg->field(21, voices.data(), TVF_VOICES, &voices[0].amplitude.shift);
	reg->var(22, result);
	reg->var(23, bus);
	reg->var(state_hint(24), readback);
}
}
