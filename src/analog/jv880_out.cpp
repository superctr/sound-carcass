#include "analog/jv880_out.h"
#include "analog/jv880_out_tab.h"

#include <cmath>

namespace scemu::analog
{

enum { OUT_JACK, OUT_CURRENT, OUT_VOLTAGE, OUT_NODE_M };

namespace
{
struct Entry
{
	const BankDef *u, *e, *j, *m;
	const float *e_tab, *j_tab;
};
}

#define ENTRY_MAIN(name, NAME) { &jv880_out_main_##name##_u, &jv880_out_main_##name##_e, &jv880_out_main_##name##_j, \
	&jv880_out_main_##name##_m, jv880_out_main_##name##_e_tab, jv880_out_main_##name##_j_tab }
#define ENTRY_SUB(name, NAME) { &jv880_out_sub_##name##_u, &jv880_out_sub_##name##_e, &jv880_out_sub_##name##_j, \
	nullptr, jv880_out_sub_##name##_e_tab, jv880_out_sub_##name##_j_tab }

static const Entry ENTRIES[2] = {
	ENTRY_MAIN(middle, MIDDLE),
	ENTRY_SUB(middle, MIDDLE),
};

void Jv880Out::init(const Circuit *circuit, int)
{
	const bool sub = circuit == &jv880_out_sub_circuit;
	const Entry *t = &ENTRIES[sub];
	u.init(JV880_OUT_CHANNELS);
	e.init(JV880_OUT_CHANNELS);
	j.init(JV880_OUT_CHANNELS);
	m.init(JV880_OUT_CHANNELS);
	for (int c = 0; c < JV880_OUT_CHANNELS; c++)
	{
		u.set(c, t->u);
		e.set(c, t->e);
		j.set(c, t->j);
		if (t->m)
			m.set(c, t->m);
		decimator[c].init(sub ? &jv880_out_sub_halfband : &jv880_out_main_halfband);
	}
	for (int r = 0; r < JV880_OUT_ROWS; r++)
		e_tab[r] = Table{ JV880_OUT_I0, JV880_OUT_PER_I, JV880_OUT_POINTS, t->e_tab + r * JV880_OUT_POINTS };
	j_tab = Table{ JV880_OUT_I0, JV880_OUT_PER_I, JV880_OUT_POINTS, t->j_tab };
	phones = t->m != nullptr;
	const double rin = JV880_OUT_MAIN_MIDDLE_PHONES_RIN, rf = JV880_OUT_MAIN_MIDDLE_PHONES_RF;
	phones_gain = rf / rin;
	phones_swing = JV880_OUT_MAIN_MIDDLE_PHONES_SWING;
	phones_a = rf / ((rin + rf) * rin);
	phones_b = phones_swing / (rin + rf);
}

void Jv880Out::reset()
{
	u.reset();
	e.reset();
	j.reset();
	m.reset();
	for (int c = 0; c < JV880_OUT_CHANNELS; c++)
		decimator[c].reset();
}

inline double Jv880Out::residual(double i, double vo) const
{
	const double p = (vo - JV880_OUT_VO0) * JV880_OUT_PER_VO;
	int r = p;
	r = r < 0 ? 0 : r > JV880_OUT_ROWS - 2 ? JV880_OUT_ROWS - 2 : r;
	const double a = e_tab[r].at(i), b = e_tab[r + 1].at(i);
	return a + (p - r) * (b - a);
}

void Jv880Out::step(const double *x, double *y)
{
	double pu[OUTPUTS][CHANNELS], pe[OUTPUTS][CHANNELS], pj[OUTPUTS][CHANNELS];
	double pm[OUTPUTS][CHANNELS];
	double ev[JV880_OUT_CHANNELS], jv[JV880_OUT_CHANNELS], mv[JV880_OUT_CHANNELS];
	u.peek_n(pu, JV880_OUT_CHANNELS, OUT_NODE_M + 1);
	e.peek_n(pe, JV880_OUT_CHANNELS, OUT_VOLTAGE + 1);
	j.peek_n(pj, JV880_OUT_CHANNELS, OUT_VOLTAGE + 1);
	for (int c = 0; c < JV880_OUT_CHANNELS; c++)
	{
		const double i0 = pu[OUT_CURRENT][c] + u.direct[OUT_CURRENT][c] * x[c] + pe[OUT_CURRENT][c] + pj[OUT_CURRENT][c];
		const double vo = pu[OUT_VOLTAGE][c] + u.direct[OUT_VOLTAGE][c] * x[c] + pe[OUT_VOLTAGE][c] + pj[OUT_VOLTAGE][c];
		const double de = e.direct[OUT_CURRENT][c];
		double i = i0 + de * residual(i0, vo);
		i = i0 + de * residual(i, vo);
		ev[c] = residual(i, vo);
		jv[c] = j_tab.at(i);
		y[c] = pu[OUT_JACK][c] + u.direct[OUT_JACK][c] * x[c] + pe[OUT_JACK][c]
		       + e.direct[OUT_JACK][c] * ev[c] + pj[OUT_JACK][c] + j.direct[OUT_JACK][c] * jv[c];
	}
	if (phones)
	{
		m.peek_n(pm, JV880_OUT_CHANNELS, OUT_JACK + 1);
		for (int c = 0; c < JV880_OUT_CHANNELS; c++)
		{
			const double node = pu[OUT_NODE_M][c] + u.direct[OUT_NODE_M][c] * x[c];
			const double v = -node * phones_gain;
			mv[c] = v > phones_swing ? node * phones_a + phones_b : v < -phones_swing ? node * phones_a - phones_b : 0.0;
			y[c] += pm[OUT_JACK][c] + m.direct[OUT_JACK][c] * mv[c];
		}
		m.push_n(mv, JV880_OUT_CHANNELS);
	}
	u.push_n(x, JV880_OUT_CHANNELS);
	e.push_n(ev, JV880_OUT_CHANNELS);
	j.push_n(jv, JV880_OUT_CHANNELS);
}

void Jv880Out::run(const int32_t *words, int32_t *out)
{
	double x[JV880_OUT_CHANNELS], first[JV880_OUT_CHANNELS], second[JV880_OUT_CHANNELS];
	for (int c = 0; c < JV880_OUT_CHANNELS; c++)
		x[c] = words[c] * (1.0 / WORD_ONE);
	step(x, first);
	step(x, second);
	for (int c = 0; c < JV880_OUT_CHANNELS; c++)
		out[c] = word(decimator[c].run(first[c], second[c]));
}

#define VOLTS(PATH, NAME) JV880_OUT_##PATH##_##NAME##_VOLTS, JV880_OUT_##PATH##_##NAME##_VOLTS
static const double main_volts[JV880_OUT_CHANNELS] = { VOLTS(MAIN, MIDDLE) };
static const double sub_volts[JV880_OUT_CHANNELS] = { VOLTS(SUB, MIDDLE) };

#define CIRCUIT(RATE, LATENCY, volts_of) \
	.inputs = JV880_OUT_CHANNELS, .outputs = JV880_OUT_CHANNELS, .rate = RATE, .latency = LATENCY, \
	.volts = volts_of, .model = model_ops<Jv880Out>

const Circuit jv880_out_main_circuit = { .name = "jv880 main", CIRCUIT(64000, JV880_OUT_MAIN_LATENCY, main_volts) };
const Circuit jv880_out_sub_circuit = { .name = "jv880 sub", CIRCUIT(32000, JV880_OUT_SUB_LATENCY, sub_volts) };
}
