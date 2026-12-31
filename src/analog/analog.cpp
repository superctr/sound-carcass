#include "analog/analog.h"

#include <algorithm>
#include <cstring>

namespace scemu::analog
{

/* ---------------------------------------------------------------- the bank */

void Bank::init(int count)
{
	*this = Bank{};
	channels = count < 1 ? 1 : count > CHANNELS ? CHANNELS : count;
}

static bool def_fits(const Bank *b, int channel, const BankDef *def)
{
	return def && channel >= 0 && channel < b->channels && def->sections >= 0 && def->sections <= SECTIONS
	       && def->outputs >= 1 && def->outputs <= OUTPUTS;
}

bool Bank::blend(int channel, const BankDef *from, const BankDef *to, double t)
{
	if (!def_fits(this, channel, from) || !def_fits(this, channel, to) || from->sections != to->sections || from->outputs != to->outputs)
		return false;
	const int count = from->outputs, stride = 2 + 2 * count;
	const double *p = from->coef, *q = to->coef;
	for (int s = 0; s < SECTIONS; s++)
	{
		const bool has = s < from->sections;
		const double *x = p + s * stride, *y = q + s * stride;
		a1[s][channel] = has ? x[0] + t * (y[0] - x[0]) : 0.0;
		a2[s][channel] = has ? x[1] + t * (y[1] - x[1]) : 0.0;
		for (int o = 0; o < OUTPUTS; o++)
		{
			const bool on = has && o < count;
			c1[o][s][channel] = on ? x[2 + 2 * o] + t * (y[2 + 2 * o] - x[2 + 2 * o]) : 0.0;
			c2[o][s][channel] = on ? x[3 + 2 * o] + t * (y[3 + 2 * o] - x[3 + 2 * o]) : 0.0;
		}
	}
	p += from->sections * stride;
	q += from->sections * stride;
	for (int o = 0; o < OUTPUTS; o++)
		direct[o][channel] = o < count ? p[o] + t * (q[o] - p[o]) : 0.0;
	if (from->sections > sections)
		sections = from->sections;
	if (count > outputs)
		outputs = count;
	return true;
}

bool Bank::set(int channel, const BankDef *def)
{
	return blend(channel, def, def, 0.0);
}

void Bank::reset()
{
	memset(w1, 0, sizeof(w1));
	memset(w2, 0, sizeof(w2));
}

/* ---------------------------------------------------------------- the junction */

void Junction::init(const JunctionDef *element, double conductance, double c, double rate)
{
	def = element;
	g = conductance;
	m = 0.0;
	for (int k = 0; k < POINTS; k++)
	{
		const double v = def->v0 + k * def->dv;
		t[k] = def->i[k] + (g + c * rate) * v + (def->q ? rate * def->q[k] : 0.0);
	}
	for (int k = 0; k < POINTS - 1; k++)
		r[k] = 1.0 / (t[k + 1] - t[k]);
	r[POINTS - 1] = 0.0;
	reset();
}

void Junction::reset()
{
	int k = (int)(-def->v0 / def->dv);
	k = k < 0 ? 0 : k > POINTS - 2 ? POINTS - 2 : k;
	const double f = -def->v0 / def->dv - k;
	m = t[k] + f * (t[k + 1] - t[k]) - (def->i[k] + f * ((double)def->i[k + 1] - def->i[k]));
}

/* ---------------------------------------------------------------- the pair */

void Pair::init(const PairDef *device, double g, double c, double at)
{
	def = device;
	per_v = 1.0 / def->dv;
	rate = at;
	c_rate = c * at;
	per_gc = 1.0 / (g + c * at);
	for (int k = 0; k < POINTS; k++)
		y[k] = def->i[k] + at * def->q[k];
	for (int k = 0; k < POINTS - 1; k++)
		dy[k] = y[k + 1] - y[k];
	dy[POINTS - 1] = 0.0;
	reset();
}

void Pair::reset()
{
	u = w = 0.0;
	qu = qw = charge(0.0);
}

/* ---------------------------------------------------------------- the decimator */

void Halfband::init(const HalfbandDef *taps)
{
	def = taps;
	reset();
}

void Halfband::reset()
{
	std::ranges::fill(odd, 0);
	std::ranges::fill(even, 0);
	pos = 0;
}

/* ---------------------------------------------------------------- a linear circuit */

const char *const standard_variants[1] = { "standard" };

void Linear::init(const Circuit *circuit, int variant)
{
	bank.init(circuit->route_count);
	routes = circuit->routes + variant * circuit->route_count;
	route_count = circuit->route_count;
	outputs = circuit->outputs;
	inputs = circuit->inputs;
	delays = circuit->delays ? circuit->delays + variant * circuit->route_count : nullptr;
	for (int n = 0; n < route_count; n++)
		bank.set(n, routes[n].def);
	reset();
}

void Linear::reset()
{
	bank.reset();
	memset(ring, 0, sizeof(ring));
	pos = 0;
}

static inline void linear_run(Linear *l, const int32_t *words, int32_t *out, const int count, const int outputs)
{
	const Route *routes = l->routes;
	double x[CHANNELS], y[CHANNELS], jack[CHANNELS] = { 0.0 };
	for (int n = 0; n < count; n++)
		x[n] = words[routes[n].in] * (1.0 / WORD_ONE);
	l->bank.run_n(x, y, count);
	for (int n = 0; n < count; n++)
		jack[routes[n].out] += y[n];
	for (int n = 0; n < outputs; n++)
		out[n] = word(jack[n]);
}

/* routes that wait: the words go round a ring, and each route takes its word from delay calls back */
void Linear::run_delayed(const int32_t *words, int32_t *out)
{
	const uint32_t at = pos = (pos + 1) & (DELAY - 1);
	for (int n = 0; n < inputs; n++)
		ring[at][n] = words[n];
	int32_t late[CHANNELS];
	for (int n = 0; n < route_count; n++)
		late[n] = ring[(at - delays[n]) & (DELAY - 1)][routes[n].in];
	double x[CHANNELS], y[CHANNELS], jack[CHANNELS] = { 0.0 };
	for (int n = 0; n < route_count; n++)
		x[n] = late[n] * (1.0 / WORD_ONE);
	bank.run_n(x, y, route_count);
	for (int n = 0; n < route_count; n++)
		jack[routes[n].out] += y[n];
	for (int n = 0; n < outputs; n++)
		out[n] = word(jack[n]);
}

/* the circuits' shapes with their sizes constant: with a count known only at run time the loops' small arrays
 * go through memory, which costs two to three times the bank itself */
void Linear::run(const int32_t *words, int32_t *out)
{
	if (delays)
	{
		run_delayed(words, out);
		return;
	}
	switch (route_count * (CHANNELS + 1) + outputs)
	{
	case 2 * (CHANNELS + 1) + 2: linear_run(this, words, out, 2, 2); break;
	case 4 * (CHANNELS + 1) + 4: linear_run(this, words, out, 4, 4); break;
	case 6 * (CHANNELS + 1) + 6: linear_run(this, words, out, 6, 6); break;
	case 8 * (CHANNELS + 1) + 8: linear_run(this, words, out, 8, 8); break;
	default: linear_run(this, words, out, route_count, outputs); break;
	}
}

/* ---------------------------------------------------------------- a board's stage */

void Phased::init(const Circuit *circuit, int variant)
{
	const Route *routes = circuit->routes + variant * circuit->route_count;
	channels = circuit->route_count;
	phases = circuit->phases;
	bank.init(channels);
	for (int n = 0; n < channels; n++)
		bank.set(n, routes[n].def);
}

template <int COUNT> static inline void phased_run(Phased *m, const int32_t *words, int32_t *out)
{
	double x[COUNT], y[OUTPUTS][CHANNELS];
	for (int n = 0; n < COUNT; n++)
		x[n] = words[n] * (1.0 / WORD_ONE);
	m->bank.peek_n(y, COUNT, MAX_PHASES);
	for (int p = 0; p < MAX_PHASES; p++)
		for (int n = 0; n < COUNT; n++)
			out[p * COUNT + n] = word(y[p][n] + m->bank.direct[p][n] * x[n]);
	m->bank.push_n(x, COUNT);
}

void Phased::run(const int32_t *words, int32_t *out)
{
	switch (channels)
	{
	case 2: phased_run<2>(this, words, out); break;
	case 4: phased_run<4>(this, words, out); break;
	case 6: phased_run<6>(this, words, out); break;
	default: phased_run<CHANNELS>(this, words, out); break;
	}
}

void Stage::init(const Circuit *entry, void *storage)
{
	*this = Stage{};
	first = circuit = entry;
	model = storage;
	rate = entry->rate;
	entry->model.init(storage, entry, 0);
}

void Stage::reset()
{
	if (also)
		also->reset();
	if (!circuit)
		return;
	circuit->model.reset(model);
	aside = false;
	std::ranges::fill(out, 0);
}

void Stage::set_rate(uint32_t at)
{
	if (!circuit)
		return;
	const Circuit *c = first;
	while (c && (uint32_t)c->rate != at)
		c = c->other;
	rate = at;
	if (!c)
	{
		aside = true;
		return;
	}
	if (c != circuit)
	{
		circuit = c;
		c->model.init(model, c, variant);
	}
	else if (aside)
		c->model.reset(model);
	aside = false;
}

bool Stage::set(bool to, int which)
{
	if (!circuit || which < 0 || which >= circuit->variant_count)
		return false;
	if (also && !also->set(to, which))
		return false;
	const bool changed = which != variant;
	if (changed)
		circuit->model.init(model, circuit, which);
	else if (to && !on)
		circuit->model.reset(model);
	if (changed || !on)
		std::ranges::fill(out, 0);
	variant = which;
	on = to;
	return true;
}
}
