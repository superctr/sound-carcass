/* Analog output stages: the blocks their models are made of.
 *
 * A model stands between a board's D/A words and its jacks.  It takes the words of a frame and returns one
 * sample an output at the machine's own rate:
 *
 *   - the sample is the signal at the jack limited to the band below half the rate.  The images a D/A's hold
 *     leaves above that are not in it, and a harmonic a nonlinear stage makes there is removed, not folded;
 *   - in the band, to 20 kHz or 0.46 of the rate, the magnitude and phase of the hold and the filters are the
 *     circuit's within 0.1 dB of complex error (0.66 degrees), after a latency each model states;
 *   - the level is the words': a model has unity gain at 1 kHz, so a host's volume law holds with it on or
 *     off, and its real gain is kept as a constant (volts at the jack for a full-scale word; negative where
 *     the circuit inverts, as the model then does too).  Away from 1 kHz the gain is the circuit's, so a
 *     sample may pass the word's range: the outputs are 32-bit and a host clips where it must.
 *
 * The blocks:
 *
 *   analog_bank_t       sections of one or two poles side by side on one input (partial fractions), for up
 *                       to ANALOG_CHANNELS alike channels at once and up to ANALOG_OUTPUTS sums of the same
 *                       states.  Its coefficients are a generated table an entry (analog_bank_def_t), one a
 *                       channel; analog_bank_blend takes a point between two entries, for a control.
 *                       analog_bank_peek gives an output without the present input's share and
 *                       analog_bank_direct that share's gain, which is what a loop closed around the bank
 *                       within a sample needs.
 *   analog_table_t      a function sampled uniformly, read with linear interpolation, and its slope.
 *   analog_junction_t   a nonlinear two-terminal element with a conductance and a capacitance across it,
 *                       as an op-amp's feedback element is: a current in, its voltage out, the capacitance
 *                       stepped by backward Euler.  The element's law is piecewise linear in its voltage, so
 *                       the step is solved exactly by a search of fixed length.
 *   analog_pair_t       two alike junction devices in series opposition with a conductance and a capacitance
 *                       across the pair, each device with its own charge, so the node between them is a state
 *                       (a pair that rectifies biases itself there).  The devices' law is piecewise linear, and
 *                       the step is solved exactly by two searches of fixed length.
 *   analog_halfband_t   a 2:1 decimator, for a stage run at a multiple of the rate.  No interpolator: a
 *                       stage after a D/A takes the held word, as the circuit does.
 *
 * A circuit's file is its generated table and one analog_circuit_t an entry: the words in and jacks out, the
 * D/A's word rate, the latency, the variants, the jacks' volts, and either its own model or, for a linear
 * circuit, only the routes of analog_linear_t: which table entry takes which word to which jack.  A board holds
 * an analog_stage_t of its circuit: analog_stage_init where it is made, analog_stage_reset where it resets,
 * analog_stage_run on a frame's words when the stage is on, and the stage's out[] for its outputs then.  On,
 * off and the variant are the stage's (analog_stage_set).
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

#include <math.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
#define ANALOG_RESTRICT __restrict
#else
#define ANALOG_RESTRICT restrict
#endif

#define ANALOG_SECTIONS 8
#define ANALOG_CHANNELS 8
#define ANALOG_OUTPUTS 4
#define ANALOG_WORD_ONE 8388608.0
#define ANALOG_TINY 1e-18              /* added to a bank's input: its states never decay into denormals */


/* ---------------------------------------------------------------- the bank */

/* coef: a section's a1 and a2, then its two state weights an output; after the sections a direct gain an output */
typedef struct analog_bank_def
{
	int sections, outputs;
	const double *coef;
} analog_bank_def_t;

typedef struct analog_bank
{
	int sections, outputs, channels;
	double a1[ANALOG_SECTIONS][ANALOG_CHANNELS], a2[ANALOG_SECTIONS][ANALOG_CHANNELS];
	double c1[ANALOG_OUTPUTS][ANALOG_SECTIONS][ANALOG_CHANNELS], c2[ANALOG_OUTPUTS][ANALOG_SECTIONS][ANALOG_CHANNELS];
	double direct[ANALOG_OUTPUTS][ANALOG_CHANNELS];
	double w1[ANALOG_SECTIONS][ANALOG_CHANNELS], w2[ANALOG_SECTIONS][ANALOG_CHANNELS];
} analog_bank_t;

void analog_bank_init(analog_bank_t *b, int channels);
/* false, and nothing set, for an entry the bank cannot hold */
bool analog_bank_set(analog_bank_t *b, int channel, const analog_bank_def_t *def);
/* the point t of the way from one entry to another of the same shape, 0 to 1 */
bool analog_bank_blend(analog_bank_t *b, int channel, const analog_bank_def_t *from, const analog_bank_def_t *to, double t);
void analog_bank_reset(analog_bank_t *b);
/* two items, id and id + 1 */

/* output 0 of every channel for an input a channel; channels is the bank's own, a constant where the caller
 * knows it */
static inline void analog_bank_run_n(analog_bank_t *b, const double *ANALOG_RESTRICT x, double *ANALOG_RESTRICT y,
                                     const int channels)
{
	for (int c = 0; c < channels; c++)
		y[c] = b->direct[0][c] * x[c];
	for (int s = 0; s < b->sections; s++)
	{
		double *ANALOG_RESTRICT w1 = b->w1[s], *ANALOG_RESTRICT w2 = b->w2[s];
		const double *ANALOG_RESTRICT a1 = b->a1[s], *ANALOG_RESTRICT a2 = b->a2[s];
		const double *ANALOG_RESTRICT c1 = b->c1[0][s], *ANALOG_RESTRICT c2 = b->c2[0][s];
		for (int c = 0; c < channels; c++)
		{
			const double w = x[c] + ANALOG_TINY - a1[c] * w1[c] - a2[c] * w2[c];
			y[c] += c1[c] * w1[c] + c2[c] * w2[c];
			w2[c] = w1[c];
			w1[c] = w;
		}
	}
}

/* output 0 of every channel for an input a channel */
static inline void analog_bank_run(analog_bank_t *b, const double *ANALOG_RESTRICT x, double *ANALOG_RESTRICT y)
{
	analog_bank_run_n(b, x, y, b->channels);
}

/* every output of every channel without the present input's share: y[output][channel]; channels and outputs the
 * bank's own or more (an output past the entry's is zero), constants where the caller knows them */
static inline void analog_bank_peek_n(const analog_bank_t *b, double y[ANALOG_OUTPUTS][ANALOG_CHANNELS], const int channels,
                                      const int outputs)
{
	for (int o = 0; o < outputs; o++)
		for (int c = 0; c < channels; c++)
			y[o][c] = 0.0;
	for (int s = 0; s < b->sections; s++)
	{
		const double *ANALOG_RESTRICT w1 = b->w1[s], *ANALOG_RESTRICT w2 = b->w2[s];
		for (int o = 0; o < outputs; o++)
		{
			const double *ANALOG_RESTRICT c1 = b->c1[o][s], *ANALOG_RESTRICT c2 = b->c2[o][s];
			double *ANALOG_RESTRICT acc = y[o];
			for (int c = 0; c < channels; c++)
				acc[c] += c1[c] * w1[c] + c2[c] * w2[c];
		}
	}
}

/* every output of every channel without the present input's share: y[output][channel] */
static inline void analog_bank_peek(const analog_bank_t *b, double y[ANALOG_OUTPUTS][ANALOG_CHANNELS])
{
	analog_bank_peek_n(b, y, b->channels, b->outputs);
}

static inline void analog_bank_push_n(analog_bank_t *b, const double *ANALOG_RESTRICT x, const int channels)
{
	for (int s = 0; s < b->sections; s++)
	{
		double *ANALOG_RESTRICT w1 = b->w1[s], *ANALOG_RESTRICT w2 = b->w2[s];
		const double *ANALOG_RESTRICT a1 = b->a1[s], *ANALOG_RESTRICT a2 = b->a2[s];
		for (int c = 0; c < channels; c++)
		{
			const double w = x[c] + ANALOG_TINY - a1[c] * w1[c] - a2[c] * w2[c];
			w2[c] = w1[c];
			w1[c] = w;
		}
	}
}

static inline void analog_bank_push(analog_bank_t *b, const double *ANALOG_RESTRICT x)
{
	analog_bank_push_n(b, x, b->channels);
}

static inline double analog_bank_direct(const analog_bank_t *b, int output, int channel)
{
	return b->direct[output][channel];
}

/* ---------------------------------------------------------------- the table */

typedef struct analog_table
{
	double x0, per_x;                /* the first point, and points a unit of x */
	int n;
	const float *y;
} analog_table_t;

/* beyond its ends a table goes on as its last stretch does */
static inline double analog_table_at(const analog_table_t *t, double x, double *slope)
{
	const double p = (x - t->x0) * t->per_x;
	int k = (int)p;
	k = k < 0 ? 0 : k > t->n - 2 ? t->n - 2 : k;
	const double y0 = t->y[k], dy = (double)t->y[k + 1] - y0;
	if (slope)
		*slope = dy * t->per_x;
	return y0 + (p - k) * dy;
}

/* ---------------------------------------------------------------- the junction */

#define ANALOG_JUNCTION_POINTS 1024

/* the element's current, and its charge if it has one of its own, at ANALOG_JUNCTION_POINTS voltages from v0 */
typedef struct analog_junction_def
{
	double v0, dv;
	const float *i;
	const float *q;
} analog_junction_def_t;

typedef struct analog_junction
{
	const analog_junction_def_t *def;
	double g;
	double t[ANALOG_JUNCTION_POINTS], r[ANALOG_JUNCTION_POINTS];
	double m;
} analog_junction_t;

/* g siemens and c farads across the element, stepped at rate hertz */
void analog_junction_init(analog_junction_t *j, const analog_junction_def_t *def, double g, double c, double rate);
void analog_junction_reset(analog_junction_t *j);

/* the voltage across the element a step after the current i is put into it */
static inline double analog_junction_step(analog_junction_t *j, double i)
{
	const double rhs = i + j->m;
	int k = 0;
	for (int step = ANALOG_JUNCTION_POINTS / 2; step; step >>= 1)
		k += j->t[k + step] <= rhs ? step : 0;
	k = k > ANALOG_JUNCTION_POINTS - 2 ? ANALOG_JUNCTION_POINTS - 2 : k;
	const double f = (rhs - j->t[k]) * j->r[k];
	const double v = j->def->v0 + (k + f) * j->def->dv;
	const double i0 = j->def->i[k];
	j->m = rhs - (i0 + f * ((double)j->def->i[k + 1] - i0)) - j->g * v;
	return v;
}

/* ---------------------------------------------------------------- the pair */

#define ANALOG_PAIR_POINTS 2048

/* a device's current and charge at ANALOG_PAIR_POINTS reverse voltages from v0 */
typedef struct analog_pair_def
{
	double v0, dv;
	const float *i;
	const float *q;
} analog_pair_def_t;

typedef struct analog_pair
{
	const analog_pair_def_t *def;
	double per_v, rate, c_rate, per_gc;
	double y[ANALOG_PAIR_POINTS], dy[ANALOG_PAIR_POINTS];
	double u, w, qu, qw;
} analog_pair_t;

void analog_pair_init(analog_pair_t *p, const analog_pair_def_t *def, double g, double c, double rate);
void analog_pair_reset(analog_pair_t *p);
/* four items from id */

static inline double analog_pair_y(const analog_pair_t *p, double x, double *slope)
{
	const double at = (x - p->def->v0) * p->per_v;
	int k = (int)at;
	k = k < 0 ? 0 : k > ANALOG_PAIR_POINTS - 2 ? ANALOG_PAIR_POINTS - 2 : k;
	*slope = p->dy[k] * p->per_v;
	return p->y[k] + (at - k) * p->dy[k];
}

static inline double analog_pair_q(const analog_pair_t *p, double x)
{
	const double at = (x - p->def->v0) * p->per_v;
	int k = (int)at;
	k = k < 0 ? 0 : k > ANALOG_PAIR_POINTS - 2 ? ANALOG_PAIR_POINTS - 2 : k;
	const double q0 = p->def->q[k];
	return p->rate * (q0 + (at - k) * ((double)p->def->q[k + 1] - q0));
}

/* the voltage across the pair a step after the current i is put into it and what lies across it */
static inline double analog_pair_step(analog_pair_t *p, double i)
{
	const double v0 = p->def->v0, dv = p->def->dv;
	const double k1 = p->qu + p->qw, k2 = i + p->c_rate * (p->u - p->w) + p->qu;
	double slope;
	int k = 0;
	for (int step = ANALOG_PAIR_POINTS / 2; step; step >>= 1)
	{
		const int t = k + step;
		const double w = v0 + t * dv + (p->y[t] - k2) * p->per_gc;
		k = p->y[t] + analog_pair_y(p, w, &slope) - k1 <= 0.0 ? t : k;
	}
	k = k > ANALOG_PAIR_POINTS - 2 ? ANALOG_PAIR_POINTS - 2 : k;
	const double uk = v0 + k * dv, wk = uk + (p->y[k] - k2) * p->per_gc;
	const double dw = dv + p->dy[k] * p->per_gc, per_dw = 1.0 / dw;
	int j = 0;
	for (int step = ANALOG_PAIR_POINTS / 2; step; step >>= 1)
	{
		const int t = j + step;
		j = p->y[k] + (v0 + t * dv - wk) * per_dw * p->dy[k] + p->y[t] - k1 <= 0.0 ? t : j;
	}
	j = j > ANALOG_PAIR_POINTS - 2 ? ANALOG_PAIR_POINTS - 2 : j;
	const double wj = v0 + j * dv;
	const double t = (k1 - p->y[k] - p->y[j] - (wk - wj) * p->per_v * p->dy[j]) / (p->dy[k] + dw * p->per_v * p->dy[j]);
	p->u = uk + t * dv;
	p->w = wk + t * dw;
	p->qu = analog_pair_q(p, p->u);
	p->qw = analog_pair_q(p, p->w);
	return p->u - p->w;
}

/* ---------------------------------------------------------------- the decimator */

#define ANALOG_HALFBAND_RING 64

/* a symmetric half-band of `taps` taps (3 mod 4, under 4 * ANALOG_HALFBAND_RING): h holds the centre tap, then
 * the taps at odd distances from it going outward */
typedef struct analog_halfband_def
{
	int taps;
	const double *h;
} analog_halfband_def_t;

typedef struct analog_halfband
{
	const analog_halfband_def_t *def;
	double odd[ANALOG_HALFBAND_RING], even[2 * ANALOG_HALFBAND_RING];
	uint32_t pos;
} analog_halfband_t;

void analog_halfband_init(analog_halfband_t *h, const analog_halfband_def_t *def);
void analog_halfband_reset(analog_halfband_t *h);
/* three items from id */

/* two samples in, the earlier first; one out */
static inline double analog_halfband_run(analog_halfband_t *h, double first, double second)
{
	const uint32_t pos = h->pos = (h->pos + 1) & (ANALOG_HALFBAND_RING - 1);
	h->odd[pos] = first;
	h->even[pos] = h->even[pos + ANALOG_HALFBAND_RING] = second;
	const double *ANALOG_RESTRICT e = h->even + pos + ANALOG_HALFBAND_RING;
	const double *ANALOG_RESTRICT t = h->def->h;
	const int m = h->def->taps / 2;
	double acc = t[0] * h->odd[(pos - (uint32_t)(m - 1) / 2) & (ANALOG_HALFBAND_RING - 1)];
	for (int n = 0; 2 * n + 1 <= m; n++)
		acc += t[1 + n] * (e[-((m - 2 * n - 1) / 2)] + e[-((m + 2 * n + 1) / 2)]);
	return acc;
}

/* ---------------------------------------------------------------- a circuit */

typedef struct analog_circuit analog_circuit_t;

/* a linear circuit's channel: the table entry between a word and a jack; several may add into one jack */
typedef struct analog_route
{
	const analog_bank_def_t *def;
	uint8_t in, out;
} analog_route_t;

/* inputs words a call and outputs samples back, ANALOG_CHANNELS of either at most; rate calls a second, the
 * D/A's own; each sample latency calls late.  A machine with several rates has an entry a rate, each naming the
 * next in other (the last none), alike in all but rate, latency and tables; a board names the first.
 * volts[variant * outputs + output] is the jack's volts for a full-scale word at 1 kHz, negative where the
 * circuit inverts.  The model is size bytes.  A linear circuit has routes, route_count a variant, and analog_linear_t's functions */
struct analog_circuit
{
	const char *name;
	int inputs, outputs;
	double rate, latency;
	const char *const *variants;     /* the board's own first */
	int variant_count;
	const double *volts;
	size_t size;
	void (*init)(void *model, const analog_circuit_t *circuit, int variant);
	void (*reset)(void *model);
	void (*run)(void *model, const int32_t *words, int32_t *out);
	const analog_route_t *routes;
	int route_count;
	const analog_circuit_t *other;
};

/* the one variant of a circuit that has no others */
extern const char *const analog_standard[1];

typedef struct analog_linear
{
	analog_bank_t bank;
	const analog_route_t *routes;
	int route_count, outputs;
} analog_linear_t;

void analog_linear_init(void *model, const analog_circuit_t *circuit, int variant);
void analog_linear_reset(void *model);
void analog_linear_run(void *model, const int32_t *words, int32_t *out);

#define ANALOG_LINEAR(list) .size = sizeof(analog_linear_t), \
	.init = analog_linear_init, .reset = analog_linear_reset, .run = analog_linear_run, \
	.routes = list
#define ANALOG_ONE_VARIANT .variants = analog_standard, .variant_count = 1

/* ---------------------------------------------------------------- a board's stage */

/* model is the circuit's own (analog_linear_t for a linear one), the board's to hold.  circuit is the entry at
 * rate, the board's at the last frame, or the last one that had an entry.  on and variant are the host's
 * setting, which a reset keeps and no state carries; out is the stage's last samples */
typedef struct analog_stage
{
	const analog_circuit_t *first, *circuit;
	void *model;
	uint32_t rate;
	bool on, aside;
	int variant;
	int32_t out[ANALOG_CHANNELS];
} analog_stage_t;

/* off, at the circuit's first variant */
void analog_stage_init(analog_stage_t *s, const analog_circuit_t *circuit, void *model);
void analog_stage_reset(analog_stage_t *s);
/* false for a stage with no circuit or a variant it has not.  Turning it on, or changing the variant, starts it
 * from rest */
bool analog_stage_set(analog_stage_t *s, bool on, int variant);

/* the stage at the board's rate: the circuit's entry at it, started from rest, or aside where the circuit has
 * none */
void analog_stage_rate(analog_stage_t *s, uint32_t rate);

/* a frame's words through the stage into out.  rate is the board's at this frame: at one the circuit has no entry
 * for the stage stands aside and out is the words (the first circuit->outputs of them) */
static inline void analog_stage_run(analog_stage_t *s, const int32_t *words, uint32_t rate)
{
	if (rate != s->rate)
		analog_stage_rate(s, rate);
	if (s->aside)
	{
		for (int n = 0; n < s->circuit->outputs; n++)
			s->out[n] = words[n];
		return;
	}
	s->circuit->run(s->model, words, s->out);
}

/* ---------------------------------------------------------------- words */

/* a sample, 1.0 a full-scale word, as an output word */
static inline int32_t analog_word(double y)
{
	double v = y * ANALOG_WORD_ONE;
	v += copysign(0.5, v);
	v = v > 2147483647.0 ? 2147483647.0 : v;
	v = v < -2147483648.0 ? -2147483648.0 : v;
	return (int32_t)v;
}

#endif
