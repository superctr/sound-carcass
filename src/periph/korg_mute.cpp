#include <algorithm>
#include <cmath>
#include "periph/korg_mute.h"

namespace scemu::periph
{

namespace
{

constexpr double THRESHOLD = 1.6;            /* the diode's drop and the pinch-off */
constexpr double PINCH_OFF = 1.0;
constexpr double BETA = 30.0;                /* the JFET's, times its 10K load */
constexpr double WORD_ONE = 8388608.0;

/* the JFET by its square law into its load: volts in, `limit` the gate above the pinch-off */
double pass(double input, double limit)
{
	if (limit >= std::max(input, 0.0) + PINCH_OFF)
		return input;
	const double over = limit - input;
	if (limit <= 0.0)
	{
		if (over <= 0.0)
			return 0.0;
		const double saturated = -BETA * over * over;
		if (saturated >= limit)
			return saturated;
	}
	const double b = 2.0 * BETA * limit + 1.0;
	const double channel = std::max(over, 0.0);
	const double root = b * b - 4.0 * BETA * BETA * (limit * limit - channel * channel);
	const double output = (b - std::sqrt(std::max(root, 0.0))) / (2.0 * BETA);
	return input < 0.0 ? std::clamp(output, input, 0.0) : std::clamp(output, 0.0, input);
}

}

void KorgMute::init(const Circuit &parts, double rate)
{
	circuit_ = parts;
	rate_ = rate;
	step(rate);
	reset();
}

void KorgMute::step(double rate)
{
	stepped_ = rate;
	decay_ = std::exp(-1.0 / (circuit_.gate * rate));
	in_ = 1.0 - std::exp(-1.0 / (circuit_.before * rate));
	behind_ = 1.0 - std::exp(-1.0 / (circuit_.behind * rate));
}

void KorgMute::reset()
{
	muted = true;
	out = {};
	phased = {};
	settle();
}

void KorgMute::settle()
{
	gate_ = muted ? circuit_.low : circuit_.high;
	for (auto &stage : charge_)
		std::ranges::fill(stage, 0.0);
}

void KorgMute::run(const std::array<int32_t, KORG_MUTE_CHANNELS> &words)
{
	if (stepped_ != rate_)
		step(rate_);
	sample(words);
}

void KorgMute::run_phases(const int32_t *samples, int phases)
{
	if (stepped_ != rate_ * phases)
		step(rate_ * phases);
	for (int p = 0; p < phases; p++)
	{
		std::array<int32_t, KORG_MUTE_CHANNELS> words;
		std::copy_n(samples + p * KORG_MUTE_CHANNELS, KORG_MUTE_CHANNELS, words.begin());
		sample(words);
		phased[p] = out;
	}
}

void KorgMute::sample(const std::array<int32_t, KORG_MUTE_CHANNELS> &words)
{
	const double target = muted ? circuit_.low : circuit_.high;
	gate_ = target + (gate_ - target) * decay_;
	for (int n = 0; n < KORG_MUTE_CHANNELS; n++)
	{
		const double input = words[n] * (circuit_.scale / WORD_ONE) - charge_[0][n];
		charge_[0][n] += input * in_;
		const double output = pass(input, gate_ + THRESHOLD) - charge_[1][n];
		charge_[1][n] += output * behind_;
		out[n] = (int32_t)std::lrint(output * (WORD_ONE / circuit_.scale));
	}
}

}
