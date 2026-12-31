#include "analog/korg_out.h"
#include "analog/korg_out_tab.h"

namespace scemu::analog
{

static_assert(KORG_OUT_PHASES == KORG_OUT_TAB_PHASES && KORG_OUT_CHANNELS * KORG_OUT_PHASES <= CHANNELS && KORG_OUT_PHASES <= OUTPUTS);

void KorgOut::init(const Circuit *circuit, int variant)
{
	bank.init(KORG_OUT_CHANNELS);
	const Route *routes = circuit->routes + variant * circuit->route_count;
	for (int n = 0; n < KORG_OUT_CHANNELS; n++)
		bank.set(n, routes[n].def);
}

void KorgOut::run(const int32_t *words, int32_t *out)
{
	double x[KORG_OUT_CHANNELS], y[OUTPUTS][CHANNELS];
	for (int n = 0; n < KORG_OUT_CHANNELS; n++)
		x[n] = words[n] * (1.0 / WORD_ONE);
	bank.peek_n(y, KORG_OUT_CHANNELS, KORG_OUT_PHASES);
	for (int p = 0; p < KORG_OUT_PHASES; p++)
		for (int n = 0; n < KORG_OUT_CHANNELS; n++)
			out[p * KORG_OUT_CHANNELS + n] = word(y[p][n] + bank.direct[p][n] * x[n]);
	bank.push_n(x, KORG_OUT_CHANNELS);
}

static const Route m1_routes[KORG_OUT_CHANNELS] = {
	{ &korg_out_m1_1, 0, 0 }, { &korg_out_m1_2, 1, 1 }, { &korg_out_m1_3, 2, 2 }, { &korg_out_m1_4, 3, 3 },
};

/* outputs 1 and 2 have the volume behind them, whose load takes the difference */
static const double m1_volts[KORG_OUT_CHANNELS] = { KORG_OUT_M1_VOLTS, KORG_OUT_M1_VOLTS, KORG_OUT_M1_VOLTS34, KORG_OUT_M1_VOLTS34 };

static const Route w01r_routes[KORG_OUT_CHANNELS] = {
	{ &korg_out_01rw_1, 0, 0 }, { &korg_out_01rw_2, 1, 1 }, { &korg_out_01rw_3, 2, 2 }, { &korg_out_01rw_4, 3, 3 },
};

static const double w01r_volts[KORG_OUT_CHANNELS] = {
	KORG_OUT_01RW_VOLTS, KORG_OUT_01RW_VOLTS, KORG_OUT_01RW_VOLTS34, KORG_OUT_01RW_VOLTS34,
};

static const Route wsad_routes[KORG_OUT_CHANNELS] = {
	{ &korg_out_wsad_1, 0, 0 }, { &korg_out_wsad_2, 1, 1 }, { &korg_out_wsad_3, 2, 2 }, { &korg_out_wsad_4, 3, 3 },
};

static const double wsad_volts[KORG_OUT_CHANNELS] = {
	KORG_OUT_WSAD_VOLTS, KORG_OUT_WSAD_VOLTS, KORG_OUT_WSAD_VOLTS34, KORG_OUT_WSAD_VOLTS34,
};

static const Route w03r_routes[KORG_OUT_CHANNELS] = {
	{ &korg_out_03rw_1, 0, 0 }, { &korg_out_03rw_2, 1, 1 }, { &korg_out_03rw_3, 2, 2 }, { &korg_out_03rw_4, 3, 3 },
};

static const double w03r_volts[KORG_OUT_CHANNELS] = {
	KORG_OUT_03RW_VOLTS, KORG_OUT_03RW_VOLTS, KORG_OUT_03RW_VOLTS34, KORG_OUT_03RW_VOLTS34,
};

const Circuit korg_out_circuits[KORG_OUT_MACHINES] = {
	{ .name = "korg m1", .inputs = KORG_OUT_CHANNELS, .outputs = KORG_OUT_CHANNELS, .rate = KORG_OUT_RATE,
	  .latency = KORG_OUT_M1_LATENCY, .volts = m1_volts, .model = model_ops<KorgOut>, .routes = m1_routes, .route_count = KORG_OUT_CHANNELS,
	  .phases = KORG_OUT_PHASES },
	{ .name = "korg 01rw", .inputs = KORG_OUT_CHANNELS, .outputs = KORG_OUT_CHANNELS, .rate = KORG_OUT_RATE,
	  .latency = KORG_OUT_01RW_LATENCY, .volts = w01r_volts, .model = model_ops<KorgOut>, .routes = w01r_routes, .route_count = KORG_OUT_CHANNELS,
	  .phases = KORG_OUT_PHASES },
	{ .name = "korg wsad", .inputs = KORG_OUT_CHANNELS, .outputs = KORG_OUT_CHANNELS, .rate = KORG_OUT_RATE,
	  .latency = KORG_OUT_WSAD_LATENCY, .volts = wsad_volts, .model = model_ops<KorgOut>, .routes = wsad_routes, .route_count = KORG_OUT_CHANNELS,
	  .phases = KORG_OUT_PHASES },
	{ .name = "korg 03rw", .inputs = KORG_OUT_CHANNELS, .outputs = KORG_OUT_CHANNELS, .rate = KORG_OUT_RATE,
	  .latency = KORG_OUT_03RW_LATENCY, .volts = w03r_volts, .model = model_ops<KorgOut>, .routes = w03r_routes, .route_count = KORG_OUT_CHANNELS,
	  .phases = KORG_OUT_PHASES },
};
}
