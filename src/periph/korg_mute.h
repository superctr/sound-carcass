#ifndef SCEMU_KORG_MUTE_H
#define SCEMU_KORG_MUTE_H

#include <array>
#include <cstdint>

namespace scemu::periph
{

/* The output mute of Korg's M1 and 01/W families: after the last filter a series JFET an output, all their gates on one
 * RC node that a transistor switches between two supplies, and the capacitors before and behind it. */

constexpr int KORG_MUTE_CHANNELS = 4;

class KorgMute
{
public:
	struct Circuit
	{
		double gate;                         /* the gates' time constant, seconds */
		double low, high;                    /* the supplies, volts: muted and not */
		double scale;                        /* volts at the switch for a full-scale word */
		double before, behind;               /* the coupling capacitors' time constants, seconds */
	};

	void init(const Circuit &parts, double rate);
	/* power-on: muted, the capacitors empty */
	void reset();
	void set(bool on) { muted = on; }
	/* at rest as the switch is set: where a state is loaded */
	void settle();
	/* a frame of words into out, 24 bits both */
	void run(const std::array<int32_t, KORG_MUTE_CHANNELS> &words);

	std::array<int32_t, KORG_MUTE_CHANNELS> out;
	bool muted;

private:
	Circuit circuit_;
	double decay_, in_, behind_;
	double gate_;
	double charge_[2][KORG_MUTE_CHANNELS];
};

}

#endif
