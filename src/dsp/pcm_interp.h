#ifndef SCEMU_PCM_INTERP_H
#define SCEMU_PCM_INTERP_H

#include <cmath>
#include <cstdint>

/* The interpolation tables of Roland's sample players: one windowed sinc at 128 phases,
     h(x) = sinc(x / 2) * (0.4668 + 0.4832 * cos(pi * x / 2) + 0.05 * cos(pi * x)), |x| < 2,
   its four taps a0-a3 = h(1 + t), h(t), h(1 - t), h(2 - t).

   LP, GP, XP, EP, XV (one table, from the MB87420's mask ROM on): three weights on the
   differences between successive samples, t = p / 128,
     weight[j][p] = floor(4096 * (a[j + 1] + ... + a3) / (h(0) + 2 * h(1))).

   SP-IP (MB87423A: S-770, S-750, S-760, SP-700, DJ-70): three weights on each sample's
   difference from the first, t = (p + 1) / 128, measured on an S-760,
     weight[j][p] = floor(8191 * a[j + 1] / (a0 + a1 + a2 + a3)). */

#define PCM_INTERP_PI 3.14159265358979323846

namespace scemu::dsp
{

static inline double pcm_interp_h(double x)
{
	x = fabs(x);
	if (x >= 2.0)
		return 0.0;
	const double u = PCM_INTERP_PI * x / 2.0;
	const double sinc = (x == 0.0) ? 1.0 : sin(u) / u;
	return sinc * (0.4668 + 0.4832 * cos(u) + 0.05 * cos(PCM_INTERP_PI * x));
}

static inline void pcm_interp_taps(double t, double a[4])
{
	a[0] = pcm_interp_h(1.0 + t);
	a[1] = pcm_interp_h(t);
	a[2] = pcm_interp_h(1.0 - t);
	a[3] = pcm_interp_h(2.0 - t);
}

static inline void pcm_interp_gp_weights(int16_t weight[3][128])
{
	const double unity = pcm_interp_h(0.0) + 2.0 * pcm_interp_h(1.0);
	for (int p = 0; p < 128; p++)
	{
		double a[4];
		pcm_interp_taps(p / 128.0, a);
		for (int j = 0; j < 3; j++)
		{
			double sum = 0.0;
			for (int k = j + 1; k < 4; k++)
				sum += a[k];
			weight[j][p] = (int16_t)floor(4096.0 * sum / unity);
		}
	}
}

static inline void pcm_interp_sp_weights(int16_t weight[3][128])
{
	for (int p = 0; p < 128; p++)
	{
		double a[4];
		pcm_interp_taps((p + 1) / 128.0, a);
		const double total = a[0] + a[1] + a[2] + a[3];
		for (int j = 0; j < 3; j++)
			weight[j][p] = (int16_t)floor(8191.0 * a[j + 1] / total);
	}
}

}

#endif
