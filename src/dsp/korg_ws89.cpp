#include <algorithm>
#include <type_traits>
#include "dsp/korg_ws89.h"
#include "core/state.h"

namespace scemu::dsp
{

static_assert(std::is_standard_layout_v<KorgWs89> && std::is_trivially_copyable_v<KorgWs89>, "the chip is plain data");
using namespace scemu::core;

constexpr uint8_t BYPASS = 0x80;

void KorgWs89::init(const uint16_t *curves)
{
	*this = KorgWs89{};
	table = curves;
	for (Voice &v : voices)
		v.shape = BYPASS;
}

void KorgWs89::write(unsigned offset, uint8_t data)
{
	if (offset < KORG_01W_VOICES)
		voices[offset].shape = data;
}

static int32_t look_up(const uint16_t *curve, int32_t input)
{
	const int32_t position = std::clamp(input, -0x80000, 0x7ffff) + 0x80000;
	const int index = position >> 10;
	const int32_t first = (int16_t)curve[index];
	const int32_t second = (int16_t)curve[std::min(index + 1, KORG_WS89_CURVE - 1)];
	return -((first * 1024 + (second - first) * (position & 0x3ff)) >> 3);
}

/* true where nothing moves and the first word stands for all */
static bool shape_voice(KorgWs89::Voice &v, const uint16_t *curve, bool steady, int32_t *word, int frames)
{
	int32_t last = v.last, state = v.state;
	if (steady && !(state >> 9) && look_up(curve, word[0]) == last)
	{
		word[0] = (state >> 4) * 2;
		return true;
	}
	if (steady)
		std::fill(word + 1, word + frames, word[0]);
	for (int f = 0; f < frames; f++)
	{
		const int32_t value = look_up(curve, word[f]);
		state += value - last - (state >> 9);
		last = value;
		word[f] = (state >> 4) * 2;
	}
	v.last = last;
	v.state = state;
	return frames == 1;
}

void KorgWs89::run(Korg01wVoices &words, int frames)
{
	for (int n = 0; n < KORG_01W_VOICES; n++)
	{
		Voice &v = voices[n];
		const uint32_t bit = 1u << n;
		int32_t *const word = words.word[n].data();
		if (v.shape & BYPASS)
		{
			for (int f = 0; f < ((words.steady & bit) ? 1 : frames); f++)
				word[f] *= 2;
		}
		else if (!shape_voice(v, &table[(v.shape & (KORG_WS89_CURVES - 1)) * KORG_WS89_CURVE], words.steady & bit, word, frames))
			words.steady &= ~bit;
	}
}

/* ---------------------------------------------------------------- the state */

void KorgWs89::state(StateRegistry *reg)
{
	reg->field(1, voices.data(), KORG_01W_VOICES, &voices[0].shape);
	reg->field(2, voices.data(), KORG_01W_VOICES, &voices[0].last);
	reg->field(3, voices.data(), KORG_01W_VOICES, &voices[0].state);
}

}
