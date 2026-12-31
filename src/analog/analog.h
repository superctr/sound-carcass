/* Analog output stages: the blocks their models are made of.
 *
 * A model stands between a board's D/A words and its jacks.  It takes the words of a frame and returns one
 * sample an output at the machine's own rate:
 *
 *   - the sample is the signal at the jack limited to the band below half the rate.  The images a D/A's hold
 *     leaves above that are not in it, and a harmonic a nonlinear stage makes there is removed, not folded; a
 *     circuit with phases gives several samples a word, and its band is half of that rate, the images below it in;
 *   - in the band, to 20 kHz or 0.46 of the rate, the magnitude and phase of the hold and the filters are the
 *     circuit's within 0.1 dB of complex error (0.66 degrees), after a latency each model states;
 *   - the level is the words': a model has unity gain at 1 kHz, so a host's volume law holds with it on or
 *     off, and its real gain is kept as a constant (volts at the jack for a full-scale word; negative where
 *     the circuit inverts, as the model then does too).  Away from 1 kHz the gain is the circuit's, so a
 *     sample may pass the word's range: the outputs are 32-bit and a host clips where it must.
 *
 * The blocks:
 *
 *   Bank       sections of one or two poles side by side on one input (partial fractions), for up to CHANNELS
 *              alike channels at once and up to OUTPUTS sums of the same states.  Its coefficients are a generated
 *              table an entry (BankDef), one a channel; blend takes a point between two entries, for a control.
 *              peek gives an output without the present input's share and direct[] that share's gain, which is
 *              what a loop closed around the bank within a sample needs.
 *   Table      a function sampled uniformly, read with linear interpolation, and its slope.
 *   Junction   a nonlinear two-terminal element with a conductance and a capacitance across it, as an op-amp's
 *              feedback element is: a current in, its voltage out, the capacitance stepped by backward Euler.  The
 *              element's law is piecewise linear in its voltage, so the step is solved exactly by a search of fixed
 *              length.
 *   Pair       two alike junction devices in series opposition with a conductance and a capacitance across the
 *              pair, each device with its own charge, so the node between them is a state (a pair that rectifies
 *              biases itself there).  The devices' law is piecewise linear, and the step is solved exactly by two
 *              searches of fixed length.
 *   Halfband   a 2:1 decimator, for a stage run at a multiple of the rate.  No interpolator: a stage after a D/A
 *              takes the held word, as the circuit does.
 *
 * A circuit's file is its generated table and one Circuit an entry: the words in and jacks out, the D/A's word
 * rate, the latency, the variants, the jacks' volts, and either its own model or, for a linear circuit, only the
 * routes of a Linear: which table entry takes which word to which jack.  A board holds a Stage of its circuit and
 * the circuit's model: Stage::init where it is made, reset where it resets, run on a frame's words when the stage
 * is on, and the stage's out[] for its outputs then.  On, off and the variant are the stage's (Stage::set).
 *
 * Coefficients and states are doubles: a bank's terms cancel to a thousandth of their size.  A channel's
 * numbers lie beside the next channel's (structure of arrays) and every loop over channels is a plain one.
 * No model is part of a machine's state: its history is milliseconds of filter memory, and after a state is
 * loaded it starts from rest.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef SCEMU_ANALOG_H
#define SCEMU_ANALOG_H

#include <cmath>
#include <cstdint>
#include <cstddef>

namespace scemu::analog
{

constexpr int SECTIONS = 8;
constexpr int CHANNELS = 8;
constexpr int OUTPUTS = 4;
constexpr int MAX_PHASES = 2;          /* a circuit's samples a word at most (Circuit::phases) */
constexpr double WORD_ONE = 8388608.0;
constexpr double TINY = 1e-18;         /* added to a bank's input: its states never decay into denormals */

/* ---------------------------------------------------------------- the bank */

/* coef: a section's a1 and a2, then its two state weights an output; after the sections a direct gain an output */
struct BankDef
{
	int sections, outputs;
	const double *coef;
};

struct Bank
{
	int sections, outputs, channels;
	double a1[SECTIONS][CHANNELS], a2[SECTIONS][CHANNELS];
	double c1[OUTPUTS][SECTIONS][CHANNELS], c2[OUTPUTS][SECTIONS][CHANNELS];
	double direct[OUTPUTS][CHANNELS];
	double w1[SECTIONS][CHANNELS], w2[SECTIONS][CHANNELS];

	void init(int channels);
	/* false, and nothing set, for an entry the bank cannot hold */
	bool set(int channel, const BankDef *def);
	/* the point t of the way from one entry to another of the same shape, 0 to 1 */
	bool blend(int channel, const BankDef *from, const BankDef *to, double t);
	void reset();

	/* output 0 of every channel for an input a channel; count is the bank's channels, a constant where the caller
	 * knows it */
	void run_n(const double *__restrict x, double *__restrict y, const int count)
	{
		for (int c = 0; c < count; c++)
			y[c] = direct[0][c] * x[c];
		for (int s = 0; s < sections; s++)
		{
			double *__restrict p1 = w1[s], *__restrict p2 = w2[s];
			const double *__restrict b1 = a1[s], *__restrict b2 = a2[s];
			const double *__restrict d1 = c1[0][s], *__restrict d2 = c2[0][s];
			for (int c = 0; c < count; c++)
			{
				const double w = x[c] + TINY - b1[c] * p1[c] - b2[c] * p2[c];
				y[c] += d1[c] * p1[c] + d2[c] * p2[c];
				p2[c] = p1[c];
				p1[c] = w;
			}
		}
	}

	/* output 0 of every channel for an input a channel */
	void run(const double *__restrict x, double *__restrict y) { run_n(x, y, channels); }

	/* every output of every channel without the present input's share: y[output][channel]; count and outs the
	 * bank's channels and outputs or more (an output past the entry's is zero), constants where the caller knows
	 * them */
	void peek_n(double y[OUTPUTS][CHANNELS], const int count, const int outs) const
	{
		for (int o = 0; o < outs; o++)
			for (int c = 0; c < count; c++)
				y[o][c] = 0.0;
		for (int s = 0; s < sections; s++)
		{
			const double *__restrict p1 = w1[s], *__restrict p2 = w2[s];
			for (int o = 0; o < outs; o++)
			{
				const double *__restrict d1 = c1[o][s], *__restrict d2 = c2[o][s];
				double *__restrict acc = y[o];
				for (int c = 0; c < count; c++)
					acc[c] += d1[c] * p1[c] + d2[c] * p2[c];
			}
		}
	}

	/* every output of every channel without the present input's share: y[output][channel] */
	void peek(double y[OUTPUTS][CHANNELS]) const { peek_n(y, channels, outputs); }

	/* the input into the states, after a peek */
	void push_n(const double *__restrict x, const int count)
	{
		for (int s = 0; s < sections; s++)
		{
			double *__restrict p1 = w1[s], *__restrict p2 = w2[s];
			const double *__restrict b1 = a1[s], *__restrict b2 = a2[s];
			for (int c = 0; c < count; c++)
			{
				const double w = x[c] + TINY - b1[c] * p1[c] - b2[c] * p2[c];
				p2[c] = p1[c];
				p1[c] = w;
			}
		}
	}

	void push(const double *__restrict x) { push_n(x, channels); }
};

/* ---------------------------------------------------------------- the table */

struct Table
{
	double x0, per_x;                /* the first point, and points a unit of x */
	int n;
	const float *y;

	/* beyond its ends a table goes on as its last stretch does */
	double at(double x) const
	{
		const double p = (x - x0) * per_x;
		const int k = segment(p);
		const double y0 = y[k], dy = (double)y[k + 1] - y0;
		return y0 + (p - k) * dy;
	}

	double slope(double x) const
	{
		const int k = segment((x - x0) * per_x);
		return ((double)y[k + 1] - y[k]) * per_x;
	}

private:
	int segment(double p) const
	{
		const int k = (int)p;
		return k < 0 ? 0 : k > n - 2 ? n - 2 : k;
	}
};

/* ---------------------------------------------------------------- the junction */

/* the element's current, and its charge if it has one of its own, at Junction::POINTS voltages from v0 */
struct JunctionDef
{
	double v0, dv;
	const float *i;
	const float *q;
};

struct Junction
{
	static constexpr int POINTS = 1024;

	const JunctionDef *def;
	double g;
	double t[POINTS], r[POINTS];
	double m;

	/* g siemens and c farads across the element, stepped at rate hertz */
	void init(const JunctionDef *def, double g, double c, double rate);
	void reset();

	/* the voltage across the element a step after the current i is put into it */
	double step(double i)
	{
		const double rhs = i + m;
		int k = 0;
		for (int half = POINTS / 2; half; half >>= 1)
			k += t[k + half] <= rhs ? half : 0;
		k = k > POINTS - 2 ? POINTS - 2 : k;
		const double f = (rhs - t[k]) * r[k];
		const double v = def->v0 + (k + f) * def->dv;
		const double i0 = def->i[k];
		m = rhs - (i0 + f * ((double)def->i[k + 1] - i0)) - g * v;
		return v;
	}
};

/* ---------------------------------------------------------------- the pair */

/* a device's current and charge at Pair::POINTS reverse voltages from v0 */
struct PairDef
{
	double v0, dv;
	const float *i;
	const float *q;
};

struct Pair
{
	static constexpr int POINTS = 2048;

	const PairDef *def;
	double per_v, rate, c_rate, per_gc;
	double y[POINTS], dy[POINTS];
	double u, w, qu, qw;

	void init(const PairDef *def, double g, double c, double rate);
	void reset();

	double device(double x, double *slope) const
	{
		const double at = (x - def->v0) * per_v;
		int k = (int)at;
		k = k < 0 ? 0 : k > POINTS - 2 ? POINTS - 2 : k;
		*slope = dy[k] * per_v;
		return y[k] + (at - k) * dy[k];
	}

	double charge(double x) const
	{
		const double at = (x - def->v0) * per_v;
		int k = (int)at;
		k = k < 0 ? 0 : k > POINTS - 2 ? POINTS - 2 : k;
		const double q0 = def->q[k];
		return rate * (q0 + (at - k) * ((double)def->q[k + 1] - q0));
	}

	/* the voltage across the pair a step after the current i is put into it and what lies across it */
	double step(double i)
	{
		const double v0 = def->v0, dv = def->dv;
		const double k1 = qu + qw, k2 = i + c_rate * (u - w) + qu;
		double slope;
		int k = 0;
		for (int half = POINTS / 2; half; half >>= 1)
		{
			const int t = k + half;
			const double wt = v0 + t * dv + (y[t] - k2) * per_gc;
			k = y[t] + device(wt, &slope) - k1 <= 0.0 ? t : k;
		}
		k = k > POINTS - 2 ? POINTS - 2 : k;
		const double uk = v0 + k * dv, wk = uk + (y[k] - k2) * per_gc;
		const double dw = dv + dy[k] * per_gc, per_dw = 1.0 / dw;
		int j = 0;
		for (int half = POINTS / 2; half; half >>= 1)
		{
			const int t = j + half;
			j = y[k] + (v0 + t * dv - wk) * per_dw * dy[k] + y[t] - k1 <= 0.0 ? t : j;
		}
		j = j > POINTS - 2 ? POINTS - 2 : j;
		const double wj = v0 + j * dv;
		const double t = (k1 - y[k] - y[j] - (wk - wj) * per_v * dy[j]) / (dy[k] + dw * per_v * dy[j]);
		u = uk + t * dv;
		w = wk + t * dw;
		qu = charge(u);
		qw = charge(w);
		return u - w;
	}
};

/* ---------------------------------------------------------------- the decimator */

/* a symmetric half-band of `taps` taps (3 mod 4, under 4 * Halfband::RING): h holds the centre tap, then the taps
 * at odd distances from it going outward */
struct HalfbandDef
{
	int taps;
	const double *h;
};

struct Halfband
{
	static constexpr int RING = 64;

	const HalfbandDef *def;
	double odd[RING], even[2 * RING];
	uint32_t pos;

	void init(const HalfbandDef *def);
	void reset();

	/* two samples in, the earlier first; one out */
	double run(double first, double second)
	{
		const uint32_t at = pos = (pos + 1) & (RING - 1);
		odd[at] = first;
		even[at] = even[at + RING] = second;
		const double *__restrict e = even + at + RING;
		const double *__restrict t = def->h;
		const int m = def->taps / 2;
		double acc = t[0] * odd[(at - (uint32_t)(m - 1) / 2) & (RING - 1)];
		for (int n = 0; 2 * n + 1 <= m; n++)
			acc += t[1 + n] * (e[-((m - 2 * n - 1) / 2)] + e[-((m + 2 * n + 1) / 2)]);
		return acc;
	}
};

/* ---------------------------------------------------------------- a circuit */

struct Circuit;

/* a circuit's model: its size and its functions, model_ops<M> for a class M with init(const Circuit *, int variant),
 * reset() and run(const int32_t *words, int32_t *out) */
struct ModelOps
{
	size_t size;
	void (*init)(void *model, const Circuit *circuit, int variant);
	void (*reset)(void *model);
	void (*run)(void *model, const int32_t *words, int32_t *out);
};

template <class M> constexpr ModelOps model_ops = {
	sizeof(M),
	[](void *model, const Circuit *circuit, int variant) { static_cast<M *>(model)->init(circuit, variant); },
	[](void *model) { static_cast<M *>(model)->reset(); },
	[](void *model, const int32_t *words, int32_t *out) { static_cast<M *>(model)->run(words, out); },
};

/* a linear circuit's channel: the table entry between a word and a jack; several may add into one jack */
struct Route
{
	const BankDef *def;
	uint8_t in, out;
};

/* the one variant of a circuit that has no others */
extern const char *const standard_variants[1];

/* inputs words a call and outputs samples back, CHANNELS of either at most; rate calls a second, the D/A's own;
 * each sample latency calls late.  A machine with several rates has an entry a rate, each naming the next in other
 * (the last none), alike in all but rate, latency and tables; a board names the first.
 * volts[variant * outputs + output] is the jack's volts for a full-scale word at 1 kHz, negative where the circuit
 * inverts.  A linear circuit has routes, route_count a variant, and model_ops<Linear>; delays, where it has them,
 * the whole calls each route's word waits before its entry (a path kept aligned with another circuit's), under
 * Linear::DELAY.  phases: the samples an output a call, at even spacing in time, out[phase * outputs + output]: more
 * than one where the model gives a D/A's images above half its word rate, the signal at the jack limited to the band
 * below half of phases times rate */
struct Circuit
{
	const char *name;
	int inputs, outputs;
	double rate, latency;
	const char *const *variants = standard_variants;     /* the board's own first */
	int variant_count = 1;
	const double *volts;
	ModelOps model;
	const Route *routes;
	int route_count;
	const Circuit *other;
	const uint8_t *delays;
	int phases = 1;
};

struct Linear
{
	static constexpr int DELAY = 8;      /* a route's delay is under this many calls */

	Bank bank;
	const Route *routes;
	const uint8_t *delays;
	int route_count, outputs, inputs;
	uint32_t pos;
	int32_t ring[DELAY][CHANNELS];

	void init(const Circuit *circuit, int variant);
	void reset();
	void run(const int32_t *words, int32_t *out);

private:
	void run_delayed(const int32_t *words, int32_t *out);
};

/* a linear circuit at MAX_PHASES samples a word: a route a word and a jack, its own (in and out its index), a bank
 * whose outputs are the phases, the states shared */
struct Phased
{
	Bank bank;
	int channels, phases;

	void init(const Circuit *circuit, int variant);
	void reset() { bank.reset(); }
	/* words in; out[phase * channels + jack] */
	void run(const int32_t *words, int32_t *out);
};

/* ---------------------------------------------------------------- a board's stage */

/* model is the circuit's own (a Linear for a linear one), the board's to hold.  circuit is the entry at rate, the
 * board's at the last frame, or the last one that had an entry.  on and variant are the host's setting, which a
 * reset keeps and no state carries; out is the stage's last samples.  also: a second stage of the same board that
 * is switched, set and reset with this one (an input side beside its outputs), run by the board
 * where its words are */
struct Stage
{
	const Circuit *first, *circuit;
	void *model;
	uint32_t rate;
	bool on, aside;
	int variant;
	int32_t out[CHANNELS * MAX_PHASES];
	Stage *also;

	/* off, at the circuit's first variant */
	void init(const Circuit *circuit, void *model);
	void reset();
	/* false for a stage with no circuit or a variant it has not.  Turning it on, or changing the variant, starts it
	 * from rest */
	bool set(bool on, int variant);
	/* on, variant and resets from now on also other's; both circuits must have the same variants */
	void join(Stage *other) { also = other; }

	/* the stage at the board's rate: the circuit's entry at it, started from rest, or aside where the circuit has
	 * none */
	void set_rate(uint32_t rate);

	/* a frame's words through the stage into out.  rate is the board's at this frame: at one the circuit has no
	 * entry for the stage stands aside and out is the words (the first circuit->outputs of them) */
	void run(const int32_t *words, uint32_t at)
	{
		if (at != rate)
			set_rate(at);
		if (aside)
		{
			for (int n = 0; n < circuit->outputs; n++)
				out[n] = words[n];
			return;
		}
		circuit->model.run(model, words, out);
	}
};

/* ---------------------------------------------------------------- words */

/* a sample, 1.0 a full-scale word, as an output word */
inline int32_t word(double y)
{
	double v = y * WORD_ONE;
	v += copysign(0.5, v);
	v = v > 2147483647.0 ? 2147483647.0 : v;
	v = v < -2147483648.0 ? -2147483648.0 : v;
	return (int32_t)v;
}

}

#endif
