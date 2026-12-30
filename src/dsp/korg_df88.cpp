#include <algorithm>
#include <type_traits>
#include "dsp/korg_df88.h"
#include "core/state.h"

namespace scemu::dsp
{

static_assert(std::is_standard_layout_v<KorgDf88> && std::is_trivially_copyable_v<KorgDf88>, "the chip is plain data");
using namespace scemu::core;

enum
{
	AMPLITUDE_RATE = 0,
	AMPLITUDE_TARGET = 1,
	AMPLITUDE_LEVEL = 2,
	EMPHASIS_SEND = 3,
	POLE_RATE = 4,
	POLE_TARGET = 5,
	POLE_LEVEL = 6,
	PAN = 7
};

constexpr unsigned READ_PORT = 0x180;
constexpr int LATE_VOICES[KORG_BUSES] = { 8, 0, 24, 16 };

void KorgDf88::init()
{
	const uint8_t pins = shift;
	*this = KorgDf88{};
	shift = pins;
}

void KorgDf88::reset()
{
	for (Voice &v : voices)
	{
		std::fill(std::begin(v.input), std::end(v.input), 0);
		std::fill(std::begin(v.state), std::end(v.state), 0);
	}
}

/* ---------------------------------------------------------------- the registers */

uint16_t KorgDf88::read(unsigned offset) const
{
	if (offset != READ_PORT && offset != 0)
		return 0;
	const unsigned bank = (address >> 5) & 7, voice = address & 0x1f;
	if (bank == AMPLITUDE_LEVEL)
		return (uint16_t)voices[voice].amplitude.level;
	if (bank == POLE_LEVEL)
		return (uint16_t)voices[voice].pole.level;
	return registers[bank][voice];
}

void KorgDf88::write(unsigned offset, uint16_t data, uint16_t mask)
{
	auto combine = [data, mask] (uint16_t &reg) { reg = (reg & ~mask) | (data & mask); };
	if (offset == READ_PORT)
		combine(address);
	if (offset >= 0x100)
		return;

	const unsigned bank = offset >> 5, voice = offset & 0x1f;
	combine(registers[bank][voice]);
	if (!(mask & 0xff))
		return;
	if (bank == AMPLITUDE_RATE)
		voices[voice].amplitude.target = registers[AMPLITUDE_TARGET][voice];
	else if (bank == POLE_RATE)
		voices[voice].pole.target = registers[POLE_TARGET][voice];
}

/* ---------------------------------------------------------------- the voices */

static int32_t limit_of(const KorgDf88::Ramp &r) { return r.target & 0x7fff; }

static bool at_rest(const KorgDf88::Ramp &r, int32_t rate) { return !rate || r.level == limit_of(r); }

/* the ramp's level after some frames */
static int32_t level_after(const KorgDf88::Ramp &r, int32_t rate, int frames)
{
	const int32_t level = r.level + rate * frames;
	return rate > 0 ? std::min(level, limit_of(r)) : rate < 0 ? std::max(level, limit_of(r)) : level;
}

/* a symmetric filter of three words, the last of them the newest; every word in the chip is a multiple of 16 here */
static void emphasise(KorgDf88::Voice &v, const int32_t *in, bool steady, int32_t depth, int32_t *word, int frames)
{
	int32_t x[KORG_FRAMES + 2];
	x[0] = v.input[1] >> 4;
	x[1] = v.input[0] >> 4;
	if (steady)
		std::fill(x + 2, x + 2 + frames, in[0]);
	else
		std::copy(in, in + frames, x + 2);
	if (depth)
		for (int f = 0; f < frames; f++)
			word[f] = x[f + 1] * 16 - (((2 * x[f + 1] - x[f + 2] - x[f]) * depth) >> 4);
	else
		for (int f = 0; f < frames; f++)
			word[f] = x[f + 1] * 16;
	v.input[0] = x[frames + 1] * 16;
	v.input[1] = x[frames] * 16;
}

/* the four poles over the frames, the coefficient of frame f being 0x8000 - pole(f) */
template <class Pole>
static void filter(KorgDf88::Voice &v, int32_t *word, int frames, Pole pole)
{
	int64_t s0 = v.state[0], s1 = v.state[1], s2 = v.state[2], s3 = v.state[3];
	for (int f = 0; f < frames; f++)
	{
		const int64_t gain = 0x8000 - pole(f);
		s0 += (gain * (word[f] - s0)) >> 15;
		s1 += (gain * (s0 - s1)) >> 15;
		s2 += (gain * (s1 - s2)) >> 15;
		s3 += (gain * (s2 - s3)) >> 15;
		word[f] = (int32_t)s3;
	}
	v.state[0] = (int32_t)s0;
	v.state[1] = (int32_t)s1;
	v.state[2] = (int32_t)s2;
	v.state[3] = (int32_t)s3;
}

/* whether a word that stays leaves the poles where they are: none of them has a step to take */
static bool settled(const KorgDf88::Voice &v, int32_t input, int64_t gain)
{
	const uint64_t steps = (uint64_t)(gain * (input - v.state[0])) | (uint64_t)(gain * (v.state[0] - v.state[1]))
		| (uint64_t)(gain * (v.state[1] - v.state[2])) | (uint64_t)(gain * (v.state[2] - v.state[3]));
	return v.input[0] == input && v.input[1] == input && !(steps >> 15);
}

/* the filtered words; true where nothing moves any more and the first stands for all */
static bool filter_voice(KorgDf88::Voice &v, const int32_t *in, bool steady, int32_t depth, int32_t rate, int32_t *word, int frames)
{
	const bool resting = at_rest(v.pole, rate);
	if (steady && settled(v, in[0] * 16, resting ? 0x8000 - v.pole.level : 0x8000))
	{
		if (!resting)
			v.pole.level = level_after(v.pole, rate, frames);
		word[0] = v.state[3];
		return true;
	}
	emphasise(v, in, steady, depth, word, frames);
	if (!resting)
	{
		filter(v, word, frames, [&v, rate] (int f) { return level_after(v.pole, rate, f + 1); });
		v.pole.level = level_after(v.pole, rate, frames);
	}
	else if (v.pole.level)
		filter(v, word, frames, [pole = v.pole.level] (int) { return pole; });
	else
		std::fill(std::begin(v.state), std::end(v.state), word[frames - 1]);
	return false;
}

static int32_t amplify(int32_t word, int32_t level) { return (int32_t)(((int64_t)word * level) >> 18); }

/* the voice's words at its level; false where they are all zero, and then not written */
static bool amplify_voice(KorgDf88::Ramp &level, int32_t rate, bool steady, int32_t *word, int frames)
{
	const bool resting = at_rest(level, rate);
	const bool sounds = !(steady && !word[0]) && !(resting && !level.level);
	if (sounds && steady)
		std::fill(word + 1, word + frames, word[0]);
	if (sounds && resting)
		for (int f = 0; f < frames; f++)
			word[f] = amplify(word[f], level.level);
	else if (sounds)
		for (int f = 0; f < frames; f++)
			word[f] = amplify(word[f], level_after(level, rate, f + 1));
	if (!resting)
		level.level = level_after(level, rate, frames);
	return sounds;
}

static void add_panned(int32_t *bus, const int32_t *word, int gain, int frames)
{
	if (gain)
		for (int f = 0; f < frames; f++)
			bus[f] += (word[f] * gain) >> 8;
}

static void add(int32_t *bus, const int32_t *word, int frames)
{
	for (int f = 0; f < frames; f++)
		bus[f] += word[f];
}

void KorgDf88::run(const Korg01wVoices &in, int frames)
{
	int32_t bus[KORG_BUSES][KORG_FRAMES + 1];
	for (int b = 0; b < KORG_BUSES; b++)
	{
		std::fill(bus[b], bus[b] + frames + 1, 0);
		bus[b][0] = late[b];
	}
	for (int n = 0; n < KORG_01W_VOICES; n++)
	{
		Voice &v = voices[n];
		int32_t word[KORG_FRAMES];
		const uint16_t pan = registers[PAN][n], send = registers[EMPHASIS_SEND][n];
		const bool steady = filter_voice(v, in.word[n].data(), (in.steady >> n) & 1, send >> 8, (int16_t)registers[POLE_RATE][n], word, frames);
		if (!amplify_voice(v.amplitude, (int16_t)registers[AMPLITUDE_RATE][n], steady, word, frames))
			continue;
		auto onto = [&bus, n] (int b) { return &bus[b][n < LATE_VOICES[b]]; };
		add_panned(onto(0), word, pan & 0xff, frames);
		add_panned(onto(1), word, pan >> 8, frames);
		if (send & 0x02)
			add(onto(2), word, frames);
		if (send & 0x80)
			add(onto(3), word, frames);
	}
	for (int b = 0; b < KORG_BUSES; b++)
	{
		late[b] = bus[b][frames];
		for (int f = 0; f < frames; f++)
			buses.word[b][f] = std::clamp(bus[b][f] >> (8 - shift), -0x80000, 0x7ffff);
	}
}

/* ---------------------------------------------------------------- the state */

static void ramp_state(StateRegistry *reg, unsigned id, std::array<KorgDf88::Voice, KORG_01W_VOICES> &voices, KorgDf88::Ramp *first)
{
	reg->field(id, voices.data(), KORG_01W_VOICES, &first->target);
	reg->field(id + 1, voices.data(), KORG_01W_VOICES, &first->level);
}

void KorgDf88::state(StateRegistry *reg)
{
	for (int bank = 0; bank < KORG_DF88_BANKS; bank++)
		reg->array(1 + bank, registers[bank]);
	ramp_state(reg, 9, voices, &voices[0].amplitude);
	ramp_state(reg, 11, voices, &voices[0].pole);
	reg->field(13, voices.data(), KORG_01W_VOICES, &voices[0].input[0]);
	reg->field(14, voices.data(), KORG_01W_VOICES, &voices[0].input[1]);
	for (int pole = 0; pole < KORG_DF88_POLES; pole++)
		reg->field(15 + pole, voices.data(), KORG_01W_VOICES, &voices[0].state[pole]);
	reg->var(19, address);
	reg->array(20, late);
}

}
