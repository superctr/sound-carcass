/* The JV-880's output stage (service notes p.15): the PCM69A's I/V (the sub pair: the uPD6376 and its input
 * stage), the RC ladder with its two complementary followers, the volume board's shelf with the volume fully
 * up, and the tail to the jack.  The second follower (2SC1740 over 2SJ103) is not linear, and how far depends on
 * the 2SJ103's IDSS within its GR rank: the model is the rank's middle.  On the main
 * pair the phones amplifier, when it clips, unloads the node the jacks hang from, no headphones in.
 * The words are the D/A's own: the main pair's at 64 kHz, the sub pair's at 32 kHz.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef SCEMU_JV880_OUT_H
#define SCEMU_JV880_OUT_H

#include "analog/analog.h"

namespace scemu::analog
{

constexpr int JV880_OUT_CHANNELS = 2;

struct Jv880Out
{
	Bank u, e, j, m;
	Halfband decimator[JV880_OUT_CHANNELS];
	Table e_tab[3], j_tab;
	bool phones;
	double phones_gain, phones_swing, phones_a, phones_b;

	void init(const Circuit *circuit, int variant);
	void reset();
	void run(const int32_t *words, int32_t *out);

private:
	double residual(double i, double vo) const;
	void step(const double *x, double *y);
};

/* the main pair and the sub pair, a word pair a call, 24-bit: the model is a Jv880Out */
extern const Circuit jv880_out_main_circuit, jv880_out_sub_circuit;

}

#endif
