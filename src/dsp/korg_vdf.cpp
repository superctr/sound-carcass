#include <algorithm>
#include <type_traits>
#include "dsp/korg_vdf.h"
#include "core/state.h"

namespace scemu::dsp
{

static_assert(std::is_standard_layout_v<KorgVdf> && std::is_trivially_copyable_v<KorgVdf>, "the chip is plain data");
using namespace scemu::core;

constexpr int FRACTION = 2;
constexpr int LATE_VOICES = 6;

void KorgVdf::init(const uint8_t *table_rom, bool osel)
{
	*this = KorgVdf{};
	to_buses = osel;
	for (int n = 0; n < KORG_VDF_TABLE; n++)
	{
		pole[n] = (int16_t)(table_rom[n] | table_rom[KORG_VDF_TABLE + n] << 8);
		gain[n] = (int16_t)(table_rom[2 * KORG_VDF_TABLE + n] | table_rom[3 * KORG_VDF_TABLE + n] << 8);
	}
}

void KorgVdf::reset()
{
	for (Voice &v : voices)
		for (int pass = 0; pass < KORG_VDF_PASSES; pass++)
			v.x1[pass] = v.y1[pass] = 0;
}

/* ---------------------------------------------------------------- the registers */

uint8_t KorgVdf::read(unsigned offset) const
{
	return 0;
}

void KorgVdf::write(unsigned offset, uint8_t data)
{
	if (!(offset & 1))
	{
		latch = data;
		return;
	}
	Voice &v = voices[(offset >> 1) & 0x0f];
	const uint16_t word = latch | data << 8;
	switch ((offset >> 5) & 7)
	{
	case 0:
		v.amplitude.next_rate = word;
		break;
	case 1:
		v.amplitude.target = word;
		v.amplitude.rate = v.amplitude.next_rate;
		break;
	case 2:
		v.cutoff.next_rate = word;
		break;
	case 3:
		v.cutoff.target = word;
		v.cutoff.rate = v.cutoff.next_rate;
		break;
	case 4:
		v.pan = word;
		break;
	}
}

/* ---------------------------------------------------------------- the voices */

static int32_t limit_of(const KorgVdf::Ramp &r) { return (r.target & 0x1fff) << FRACTION; }

static bool at_rest(const KorgVdf::Ramp &r) { return !r.rate || r.level == limit_of(r); }

static int32_t step(KorgVdf::Ramp &r)
{
	const int32_t delta = (int16_t)r.rate;
	const int32_t limit = limit_of(r);
	r.level += delta;
	if ((delta > 0 && r.level > limit) || (delta < 0 && r.level < limit))
		r.level = limit;
	return r.level;
}

static inline int32_t section(int32_t gain, int32_t pole, int32_t input, int32_t &x1, int32_t &y1)
{
	const int64_t sum = ((int64_t)gain * (input + x1) - (int64_t)pole * y1) >> 13;
	x1 = input;
	y1 = (uint64_t)(sum + 0x80000) < 0x100000 ? (int32_t)sum : sum < 0 ? -0x80000 : 0x7ffff;
	return y1;
}

/* the voice's two sections over the frames from `first`, the table's index for frame f being index(f) */
template <class Index>
static void filter(const KorgVdf *vdf, KorgVdf::Voice &v, const int32_t *in, int32_t *word, int first, int frames, Index index)
{
	int32_t x1[KORG_VDF_PASSES] = { v.x1[0], v.x1[1] }, y1[KORG_VDF_PASSES] = { v.y1[0], v.y1[1] };
	for (int f = first; f < frames; f++)
	{
		const int n = index(f);
		const int32_t gain = vdf->gain[n], pole = vdf->pole[n];
		word[f] = section(gain, pole, section(gain, pole, in[f] * 16, x1[0], y1[0]), x1[1], y1[1]);
	}
	for (int pass = 0; pass < KORG_VDF_PASSES; pass++)
	{
		v.x1[pass] = x1[pass];
		v.y1[pass] = y1[pass];
	}
}

static int32_t amplify(int32_t word, int32_t level) { return (int32_t)(((int64_t)word * level) >> (13 + FRACTION)); }

/* the filtered words; true where nothing moves any more and they are all the same */
static bool filter_voice(const KorgVdf *vdf, KorgVdf::Voice &v, const int32_t *in, bool steady, int32_t *word, int frames)
{
	if (!at_rest(v.cutoff))
	{
		filter(vdf, v, in, word, 0, frames, [&v] (int) { return step(v.cutoff) >> (1 + FRACTION); });
		return false;
	}
	const auto index = [n = v.cutoff.level >> (1 + FRACTION)] (int) { return n; };
	int first = 0;
	if (steady)
	{
		const int32_t x0 = v.x1[0], x1 = v.x1[1], y0 = v.y1[0], y1 = v.y1[1];
		filter(vdf, v, in, word, 0, 1, index);
		if (v.x1[0] == x0 && v.x1[1] == x1 && v.y1[0] == y0 && v.y1[1] == y1)
		{
			std::fill(word + 1, word + frames, word[0]);
			return true;
		}
		first = 1;
	}
	filter(vdf, v, in, word, first, frames, index);
	return false;
}

/* the voice's words at its level; false where they are all zero, and then not written.  `steady` is cleared where the level
   moves */
static bool amplify_voice(KorgVdf::Ramp &level, int32_t *word, bool &steady, int frames)
{
	if (!at_rest(level))
	{
		for (int f = 0; f < frames; f++)
			word[f] = amplify(word[f], step(level));
		steady = false;
		return true;
	}
	if (!level.level || (steady && !word[0]))
	{
		steady = true;
		return false;
	}
	if (steady)
		std::fill(word, word + frames, amplify(word[0], level.level));
	else
		for (int f = 0; f < frames; f++)
			word[f] = amplify(word[f], level.level);
	return true;
}

static void add_panned(int32_t *bus, const int32_t *word, int pan, int frames)
{
	if (pan)
		for (int f = 0; f < frames; f++)
			bus[f] += (word[f] * pan) >> 6;
}

static void add(int32_t *bus, const int32_t *word, int frames)
{
	for (int f = 0; f < frames; f++)
		bus[f] += word[f];
}

void KorgVdf::run(const KorgVoices &in, int frames)
{
	int32_t bus[KORG_BUSES][KORG_FRAMES + 1];
	if (to_buses)
	{
		for (auto &b : bus)
			std::fill(b, b + frames + 1, 0);
		bus[0][0] = late[0];
		bus[2][0] = late[1];
	}
	out.steady = 0;
	for (int n = 0; n < KORG_VOICES; n++)
	{
		Voice &v = voices[n];
		int32_t word[KORG_FRAMES];
		bool steady = filter_voice(this, v, in.word[n].data(), (in.steady >> n) & 1, word, frames);
		const bool sounds = amplify_voice(v.amplitude, word, steady, frames);
		if (!to_buses)
		{
			int32_t *const voice = out.word[n].data();
			if (sounds)
				for (int f = 0; f < frames; f++)
					voice[f] = word[f] >> 4;
			else
				std::fill(voice, voice + frames, 0);
			if (steady || frames == 1)
				out.steady |= 1u << n;
		}
		else if (sounds)
		{
			add_panned(&bus[0][n < LATE_VOICES], word, v.pan & 0x3f, frames);
			add_panned(bus[1], word, (v.pan >> 6) & 0x3f, frames);
			if (v.pan & 0x1000)
				add(&bus[2][1], word, frames);
			if (v.pan & 0x2000)
				add(bus[3], word, frames);
		}
	}
	if (!to_buses)
		return;
	late[0] = bus[0][frames];
	late[1] = bus[2][frames];
	for (int b = 0; b < KORG_BUSES; b++)
		for (int f = 0; f < frames; f++)
			buses.word[b][f] = std::clamp((bus[b][f] >> 4) * 4, -0x80000, 0x7ffff);
}

/* ---------------------------------------------------------------- the state */

/* the levels index the tables */
static bool state_restored(void *user)
{
	constexpr int32_t TOP = 0x1fff << FRACTION;
	const KorgVdf *vdf = static_cast<const KorgVdf *>(user);
	return std::ranges::all_of(vdf->voices, [] (const KorgVdf::Voice &v) {
		return v.cutoff.level >= 0 && v.cutoff.level <= TOP && v.amplitude.level >= 0 && v.amplitude.level <= TOP;
	});
}

static void ramp_state(StateRegistry *reg, unsigned id, std::array<KorgVdf::Voice, KORG_VOICES> &voices, KorgVdf::Ramp *first)
{
	reg->field(id, voices.data(), KORG_VOICES, &first->next_rate);
	reg->field(id + 1, voices.data(), KORG_VOICES, &first->rate);
	reg->field(id + 2, voices.data(), KORG_VOICES, &first->target);
	reg->field(id + 3, voices.data(), KORG_VOICES, &first->level);
}

void KorgVdf::state(StateRegistry *reg)
{
	ramp_state(reg, 1, voices, &voices[0].amplitude);
	ramp_state(reg, 5, voices, &voices[0].cutoff);
	reg->field(9, voices.data(), KORG_VOICES, &voices[0].pan);
	for (int pass = 0; pass < KORG_VDF_PASSES; pass++)
	{
		reg->field(10 + 2 * pass, voices.data(), KORG_VOICES, &voices[0].x1[pass]);
		reg->field(11 + 2 * pass, voices.data(), KORG_VOICES, &voices[0].y1[pass]);
	}
	reg->array(14, late);
	reg->var(15, latch);
	reg->after_load(state_restored, this);
}

}
