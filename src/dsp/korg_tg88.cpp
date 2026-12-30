#include <algorithm>
#include <cmath>
#include <iterator>
#include <numbers>
#include <type_traits>
#include "dsp/korg_tg88.h"
#include "core/state.h"

namespace scemu::dsp
{

static_assert(std::is_standard_layout_v<KorgTg88> && std::is_trivially_copyable_v<KorgTg88>, "the chip is plain data");
using namespace scemu::core;

constexpr uint32_t PAGE_WORDS = 0xfffff;
constexpr int FRACTION_BITS = 13;
constexpr unsigned KEY = 0x0d;
constexpr uint16_t SYNC = 0x40;

/* a window of cosines, its centre a little late, every phase's weights summing to the same */
static void make_kernel(int16_t (*kernel)[KORG_TG88_TAPS])
{
	static constexpr double SERIES[] = { 1.0, 2.0177, 1.8596, 1.5115, 0.8269, 0.1604 };
	static constexpr int UNITY = 2048;
	static constexpr double LAG = 0.045;

	for (int phase = 0; phase < KORG_TG88_PHASES; phase++)
	{
		int row[KORG_TG88_TAPS];
		int rest = UNITY;
		for (int tap = 0; tap < KORG_TG88_TAPS; tap++)
		{
			const double position = (double)phase / KORG_TG88_PHASES + tap - KORG_TG88_TAPS / 2.0 - LAG;
			double sum = 0.0;
			for (size_t n = 0; n < std::size(SERIES); n++)
				sum += SERIES[n] * std::cos((double)n * std::numbers::pi * position * 2.0 / KORG_TG88_TAPS);
			row[tap] = (int)std::lround(sum * UNITY / KORG_TG88_TAPS);
			rest -= row[tap];
		}
		*std::max_element(row, row + KORG_TG88_TAPS) += rest;
		for (int tap = 0; tap < KORG_TG88_TAPS; tap++)
			kernel[phase][KORG_TG88_TAPS - 1 - tap] = (int16_t)row[tap];
	}
}

void KorgTg88::init(const Bus *wave_bus)
{
	*this = KorgTg88{};
	wave = wave_bus;
	make_kernel(kernel);
}

void KorgTg88::reset()
{
	for (Voice &v : voices)
		v.active = false;
}

/* ---------------------------------------------------------------- the registers */

static const uint16_t *registers_of(const KorgTg88 *tg, int voice) { return &tg->registers[voice * KORG_TG88_VOICE_REGISTERS]; }

static uint32_t bank_of(const uint16_t *reg) { return ((reg[1] & 0x0fu) ^ 0x08) << BUS_PAGE_BITS; }
static uint32_t start_of(const uint16_t *reg) { return reg[2] | (reg[3] & 0x0fu) << 16; }
static uint32_t loop_of(const uint16_t *reg) { return reg[4] | (reg[5] & 0x0fu) << 16; }
static uint32_t end_of(const uint16_t *reg) { return (0u - (reg[6] | (uint32_t)reg[7] << 16)) & PAGE_WORDS; }
static unsigned source_of(const uint16_t *reg) { return (reg[3] >> 4 & 0x0fu) | (reg[5] >> 7 & 1u) << 4; }

uint16_t KorgTg88::read(unsigned offset) const
{
	switch (offset)
	{
	case 1:
	case 2:
	{
		uint16_t active = 0;
		for (int n = 0; n < 16; n++)
			active |= voices[(offset - 1) * 16 + n].active << n;
		return active;
	}
	case 3:
	{
		const uint16_t data = wave->load16(bank_of(registers.data()) | start_of(registers.data()));
		return (uint16_t)(data >> 1 | data << 15);
	}
	default: return 0;
	}
}

void KorgTg88::write(unsigned offset, uint16_t data, uint16_t mask)
{
	offset &= KORG_01W_VOICES * KORG_TG88_VOICE_REGISTERS - 1;
	if (offset % KORG_TG88_VOICE_REGISTERS == KEY)
	{
		const int number = data & 0x1f;
		Voice &v = voices[number];
		v.active = (data >> 7) & 1;
		v.start = start_of(registers_of(this, number));
		v.address = v.start + KORG_TG88_TAPS / 2;
		v.fraction = 0;
		v.looped = false;
		v.restart = false;
		return;
	}

	uint16_t &reg = registers[offset];
	reg = (reg & ~mask) | (data & mask);
	if (!(mask & 0xff))
		return;
	Voice &v = voices[offset / KORG_TG88_VOICE_REGISTERS];
	switch (offset % KORG_TG88_VOICE_REGISTERS)
	{
	case 8:
		v.pending = 2;
		break;
	case 9:
		if (v.pending == 2)
		{
			v.level = reg & 0x7fff;
			v.rate = 0;
			v.pending = 1;
		}
		else
		{
			v.target = registers[offset - 1];
			v.rate = (int16_t)reg;
			v.pending = 0;
		}
		break;
	}
}

/* ---------------------------------------------------------------- the voices */

static bool at_rest(const KorgTg88::Voice &v) { return !v.rate || v.level == v.target; }

/* the level after some frames */
static int32_t level_after(const KorgTg88::Voice &v, int frames)
{
	const int32_t level = v.level + v.rate * frames;
	return v.rate > 0 ? std::min<int32_t>(level, v.target) : v.rate < 0 ? std::max<int32_t>(level, v.target) : level;
}

/* where a voice plays, as its registers have it */
struct Course
{
	uint32_t bank;
	int32_t loop;
	int32_t end;
	uint32_t pitch;
	bool stops;
};

/* the words round a place where they are not simply the last eight: before the start, before the loop or past the bank's end */
static void gather(const Bus *wave, const KorgTg88::Voice &v, const Course &c, int16_t *words)
{
	const int32_t length = c.end - c.loop;
	for (int tap = 0; tap < KORG_TG88_TAPS; tap++)
	{
		int32_t address = (int32_t)(v.address - tap);
		int16_t &word = words[KORG_TG88_TAPS - 1 - tap];
		if (!v.looped && address < (int32_t)v.start)
		{
			word = 0;
			continue;
		}
		if (v.looped && length > 0 && address < c.loop)
			address = c.loop + (length - 1 - (int32_t)(((uint32_t)c.loop - 1 - (uint32_t)address) % (uint32_t)length));
		word = (int16_t)wave->load16(c.bank | (address & PAGE_WORDS));
	}
}

static int32_t weigh(const int16_t *words, const int16_t *weights)
{
	int32_t sum = 0;
/* unrolled, the compilers leave it scalar */
#pragma GCC unroll 1
	for (int n = 0; n < KORG_TG88_TAPS; n++)
		sum += words[n] * weights[n];
	return std::clamp(sum >> 7, -0x80000, 0x7ffff);
}

/* how many places of the oldest word from `floor` on have all eight words in order in the bank's page */
static uint32_t plain_places(int32_t floor) { return std::max((int32_t)PAGE_WORDS + 1 - (KORG_TG88_TAPS - 1) - floor, 0); }

/* the voice's words before its level, or only its way through the wave where it has none; whether it wrapped to its loop */
template <bool SOUNDS>
static bool run_voice(const KorgTg88 *tg, KorgTg88::Voice &v, const Course &c, int32_t *out, int frames)
{
	if (!SOUNDS)
	{
		const uint32_t position = v.fraction + c.pitch * frames;
		const uint32_t address = v.address + (position >> FRACTION_BITS);
		if (address < (uint32_t)c.end)
		{
			v.address = address;
			v.fraction = position & ((1 << FRACTION_BITS) - 1);
			return false;
		}
	}
	const uint16_t *const page = tg->wave->page16[c.bank >> BUS_PAGE_BITS];
	const int32_t length = c.end - c.loop;
	const int32_t looped_floor = length > 0 ? c.loop : 0;
	uint32_t floor = v.looped ? looped_floor : v.start;
	uint32_t places = page ? plain_places(floor) : 0;
	uint32_t address = v.address, fraction = v.fraction;
	bool wrapped = false;

	for (int f = 0; f < frames; f++)
	{
		if (SOUNDS)
		{
			const int16_t *const weights = tg->kernel[fraction >> 1];
			const uint32_t oldest = address - (KORG_TG88_TAPS - 1);
			if (oldest - floor < places)
				out[f] = weigh(reinterpret_cast<const int16_t *>(page) + oldest, weights);
			else
			{
				int16_t words[KORG_TG88_TAPS];
				v.address = address;
				gather(tg->wave, v, c, words);
				out[f] = weigh(words, weights);
			}
		}

		const uint32_t position = fraction + c.pitch;
		address += position >> FRACTION_BITS;
		fraction = position & ((1 << FRACTION_BITS) - 1);
		if ((int32_t)address >= c.end)
		{
			if (c.stops)
			{
				v.active = false;
				if (SOUNDS)
					std::fill(out + f + 1, out + frames, 0);
				break;
			}
			if (length > 0)
				address = c.loop + (address - c.loop) % length;
			v.looped = true;
			wrapped = true;
			floor = looped_floor;
			places = page ? plain_places(floor) : 0;
		}
	}
	v.address = address;
	v.fraction = (uint16_t)fraction;
	return wrapped;
}

static int32_t amplify(int32_t word, int32_t level) { return (int32_t)(((int64_t)word * level) >> 15); }

/* a voice that has wrapped restarts the voices synced to it */
static void sync(KorgTg88 *tg, unsigned source)
{
	for (int n = 0; n < KORG_01W_VOICES; n++)
	{
		const uint16_t *const reg = registers_of(tg, n);
		if ((reg[1] & SYNC) && source_of(reg) == source)
			tg->voices[n].restart = true;
	}
}

void KorgTg88::run_voices(int first, int frames)
{
	for (int n = 0; n < KORG_01W_VOICES; n++)
	{
		Voice &v = voices[n];
		int32_t *const word = out.word[n].data() + first;
		const bool resting = at_rest(v);
		const bool sounds = v.active && !(resting && !v.level);
		if (v.active)
		{
			const uint16_t *const reg = registers_of(this, n);
			const Course course{ bank_of(reg), (int32_t)loop_of(reg), (int32_t)end_of(reg), reg[0], (reg[1] & 0x80) != 0 };
			const bool restart = v.restart;
			const bool wrapped = sounds ? run_voice<true>(this, v, course, word, frames) : run_voice<false>(this, v, course, nullptr, frames);
			if (restart)
			{
				v.active = true;
				v.start = start_of(reg);
				v.address = v.start + KORG_TG88_TAPS / 2;
				v.fraction = 0;
				v.looped = false;
				v.restart = false;
			}
			else if (wrapped)
				sync(this, n);
		}
		if (!sounds)
			word[0] = 0;
		else if (resting)
			for (int f = 0; f < frames; f++)
				word[f] = amplify(word[f], v.level);
		else
			for (int f = 0; f < frames; f++)
				word[f] = amplify(word[f], level_after(v, f + 1));
		if (!resting)
			v.level = level_after(v, frames);
		if (!sounds || frames == 1)
			out.steady |= 1u << n;
	}
}

/* with a voice synced to another playing, a frame at a time */
void KorgTg88::run(int frames)
{
	out.steady = 0;
	const bool synced = std::ranges::any_of(voices, [this] (const Voice &v) {
		return v.active && (v.restart || (registers[(&v - voices.data()) * KORG_TG88_VOICE_REGISTERS + 1] & SYNC));
	});
	if (!synced || frames == 1)
	{
		run_voices(0, frames);
		return;
	}
	for (int f = 0; f < frames; f++)
		run_voices(f, 1);
	out.steady = 0;
}

/* ---------------------------------------------------------------- the state */

/* the places the voices read the wave space and the kernel from, and the levels, which a ramp keeps within its words */
static bool state_restored(void *user)
{
	const KorgTg88 *tg = static_cast<const KorgTg88 *>(user);
	return std::ranges::all_of(tg->voices, [] (const KorgTg88::Voice &v) {
		return v.start <= PAGE_WORDS && v.fraction < 1 << FRACTION_BITS && v.level >= 0 && v.level <= 0xffff;
	});
}

void KorgTg88::state(StateRegistry *reg)
{
	reg->array(1, registers);
	reg->field(2, voices.data(), KORG_01W_VOICES, &voices[0].start);
	reg->field(3, voices.data(), KORG_01W_VOICES, &voices[0].address);
	reg->field(4, voices.data(), KORG_01W_VOICES, &voices[0].fraction);
	reg->field(5, voices.data(), KORG_01W_VOICES, &voices[0].level);
	reg->field(6, voices.data(), KORG_01W_VOICES, &voices[0].target);
	reg->field(7, voices.data(), KORG_01W_VOICES, &voices[0].rate);
	reg->field(8, voices.data(), KORG_01W_VOICES, &voices[0].pending);
	reg->flag_field(9, voices.data(), KORG_01W_VOICES, &voices[0].looped);
	reg->flag_field(10, voices.data(), KORG_01W_VOICES, &voices[0].active);
	reg->flag_field(state_hint(11), voices.data(), KORG_01W_VOICES, &voices[0].restart);
	reg->after_load(state_restored, this);
}

}
