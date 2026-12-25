#include <algorithm>
#include <type_traits>
#include "dsp/korg_tg.h"
#include "core/state.h"

namespace scemu::dsp
{

static_assert(std::is_standard_layout_v<KorgTg> && std::is_trivially_copyable_v<KorgTg>, "the chip is plain data");
using namespace scemu::core;

constexpr uint32_t PAGE_WORDS = 0xfffff;
constexpr uint32_t BANK = 0xf00000;

void KorgTg::init(const Bus *wave_bus, const uint8_t *kernel_rom)
{
	static constexpr uint8_t TAP_SHIFT[KORG_TG_TAPS] = { 0, 0, 1, 3, 3, 1, 0, 0 };

	*this = KorgTg{};
	wave = wave_bus;
	for (int phase = 0; phase < KORG_TG_PHASES; phase++)
		for (int tap = 0; tap < KORG_TG_TAPS; tap++)
			kernel[phase][KORG_TG_TAPS - 1 - tap] = (int8_t)kernel_rom[phase * KORG_TG_TAPS + tap] * (1 << TAP_SHIFT[tap]);
}

void KorgTg::reset()
{
	for (Voice &v : voices)
		v.active = false;
}

/* ---------------------------------------------------------------- the registers */

static uint32_t &voice_register(KorgTg::Voice &v, unsigned which)
{
	switch (which)
	{
	case 0: return v.pitch;
	case 1: return v.address;
	case 2: return v.loop;
	default: return v.end;
	}
}

static uint32_t with_byte(uint32_t word, unsigned byte, uint8_t data)
{
	return (word & ~(0xffu << (8 * byte))) | (uint32_t)data << (8 * byte);
}

uint8_t KorgTg::read(unsigned offset) const
{
	if (offset >= 0x100 && offset < 0x110)
		return voices[offset & 0x0f].active;
	switch (offset)
	{
	case 0x11c: return (uint8_t)host_data;
	case 0x11d: return host_data >> 8;
	default: return 0;
	}
}

void KorgTg::write(unsigned offset, uint8_t data)
{
	if (offset < 0x100)
	{
		uint32_t &reg = voice_register(voices[(offset >> 2) & 0x0f], offset >> 6);
		reg = with_byte(reg, offset & 3, data);
	}
	else if (offset < 0x110)
	{
		Voice &v = voices[offset & 0x0f];
		if ((data & 1) && !v.active)
		{
			v.start = v.address >> 12;
			v.looped = false;
		}
		v.active = data & 1;
	}
	else if (offset >= 0x118 && offset < 0x11b)
		host_address = with_byte(host_address, offset - 0x118, data);
	else if (offset == 0x131 && (data & 1))
		host_data = wave->load16(host_address);
}

/* ---------------------------------------------------------------- the voices */

/* the words round a place where they are not simply the last eight: before the start, or before the loop */
static void gather(const KorgTg *tg, const KorgTg::Voice &v, int32_t newest, int16_t *words)
{
	const int32_t loop = v.loop & PAGE_WORDS;
	const int32_t length = (int32_t)(v.end & PAGE_WORDS) - loop;
	for (int tap = 0; tap < KORG_TG_TAPS; tap++)
	{
		int32_t address = newest - tap;
		int16_t &word = words[KORG_TG_TAPS - 1 - tap];
		if (!v.looped && address < (int32_t)v.start)
		{
			word = 0;
			continue;
		}
		if (v.looped && length > 0 && address < loop)
			address = loop + (length - 1 - (loop - 1 - address) % length);
		word = (int16_t)tg->wave->load16((address & PAGE_WORDS) | (v.end & BANK));
	}
}

static int32_t weigh(const int16_t *words, const int16_t *weights)
{
	int32_t sum = 0;
/* unrolled, the compilers leave it scalar */
#pragma GCC unroll 1
	for (int n = 0; n < KORG_TG_TAPS; n++)
		sum += words[n] * weights[n];
	return sum >> 11;
}

/* returns the frames the voice sounded */
static int run_voice(KorgTg *tg, KorgTg::Voice &v, int32_t *out, int frames)
{
	const int32_t loop = v.loop & PAGE_WORDS;
	const int32_t end = v.end & PAGE_WORDS;
	const uint32_t step = v.pitch >> 16;
	const uint16_t *const page = tg->wave->page16[(v.end & BANK) >> BUS_PAGE_BITS];
	int16_t words[KORG_TG_TAPS];
	int32_t floor = !v.looped ? (int32_t)v.start : end > loop ? loop : 0;

	for (int f = 0; f < frames; f++)
	{
		const int32_t newest = v.address >> 12;
		const int16_t *const weights = tg->kernel[v.address & 0xfff];
		const int32_t oldest = newest - (KORG_TG_TAPS - 1);
		const int16_t *from = reinterpret_cast<const int16_t *>(page) + oldest;
		if (!page || oldest < floor)
		{
			gather(tg, v, newest, words);
			from = words;
		}
		out[f] = weigh(from, weights);

		v.address += step;
		if ((int32_t)(v.address >> 12) >= end)
		{
			v.looped = true;
			floor = end > loop ? loop : 0;
			if (!((v.loop >> 26) & 1))
			{
				v.active = false;
				return f + 1;
			}
			if (end > loop)
				v.address = ((uint32_t)loop << 12) + (v.address - ((uint32_t)loop << 12)) % ((uint32_t)(end - loop) << 12);
		}
	}
	return frames;
}

void KorgTg::run(int frames)
{
	out.steady = 0;
	for (int n = 0; n < KORG_VOICES; n++)
	{
		int32_t *const word = out.word[n].data();
		const int sounded = voices[n].active ? run_voice(this, voices[n], word, frames) : 0;
		std::fill(word + sounded, word + frames, 0);
		if (!sounded || frames == 1)
			out.steady |= 1u << n;
	}
}

/* ---------------------------------------------------------------- the state */

/* the places the voices and the host read the wave space from */
static bool state_restored(void *user)
{
	const KorgTg *tg = static_cast<const KorgTg *>(user);
	return tg->host_address <= (BANK | PAGE_WORDS)
		&& std::ranges::all_of(tg->voices, [] (const KorgTg::Voice &v) { return v.start <= PAGE_WORDS; });
}

void KorgTg::state(StateRegistry *reg)
{
	reg->field(1, voices.data(), KORG_VOICES, &voices[0].pitch);
	reg->field(2, voices.data(), KORG_VOICES, &voices[0].address);
	reg->field(3, voices.data(), KORG_VOICES, &voices[0].loop);
	reg->field(4, voices.data(), KORG_VOICES, &voices[0].end);
	reg->field(5, voices.data(), KORG_VOICES, &voices[0].start);
	reg->flag_field(6, voices.data(), KORG_VOICES, &voices[0].looped);
	reg->flag_field(7, voices.data(), KORG_VOICES, &voices[0].active);
	reg->var(8, host_address);
	reg->var(9, host_data);
	reg->after_load(state_restored, this);
}

}
