#ifndef SCEMU_KORG_FRAMES_H
#define SCEMU_KORG_FRAMES_H

#include <array>
#include <cstdint>

namespace scemu::dsp
{

/* What the Korg M1R's and 01R/W's sound chips hand each other: blocks of up to KORG_FRAMES frames at 31250 Hz. */

constexpr int KORG_VOICES = 16;
constexpr int KORG_01W_VOICES = 32;
constexpr int KORG_BUSES = 4;
constexpr int KORG_FRAMES = 64;

/* word[v][f] is voice v's sample word in frame f; a tone generator's may run past the full scale */
template <int VOICES, typename Mask>
struct KorgVoiceBlock
{
	std::array<std::array<int32_t, KORG_FRAMES>, VOICES> word;
	/* bit v: voice v's words are all the same in this block */
	Mask steady;
};

/* 32768 the full scale */
using KorgVoices = KorgVoiceBlock<KORG_VOICES, uint16_t>;
/* 0x80000 the full scale.  Of a steady voice only word[v][0] is written */
using Korg01wVoices = KorgVoiceBlock<KORG_01W_VOICES, uint32_t>;

/* word[b][f] is bus b's word in frame f, 20 bits, 0x80000 full scale */
struct KorgBuses
{
	std::array<std::array<int32_t, KORG_FRAMES>, KORG_BUSES> word;
};

}

#endif
