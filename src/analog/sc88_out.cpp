#include <cassert>
#include "analog/sc88_out.h"
#include "analog/sc88_out_tab.h"

namespace scemu::analog
{

#define ENTRY(id, key, KEY) \
	static const Route key##_routes[SC88_OUT_CHANNELS] = { { &sc88_out_##key, 0, 0 }, { &sc88_out_##key, 1, 1 } }; \
	static const double key##_volts[SC88_OUT_CHANNELS] = { SC88_OUT_##KEY##_VOLTS, SC88_OUT_##KEY##_VOLTS };

ENTRY(SC88_OUT_SC88, sc88, SC88)
ENTRY(SC88_OUT_SC88PRO, sc88pro, SC88PRO)
ENTRY(SC88_OUT_SC88PRO2, sc88pro2, SC88PRO2)
ENTRY(SC88_OUT_JV2080, jv2080, JV2080)
ENTRY(SC88_OUT_JV2080DIR, jv2080dir, JV2080DIR)

#define CIRCUIT(id, key, KEY) \
	{ .name = #key, .inputs = SC88_OUT_CHANNELS, .outputs = SC88_OUT_CHANNELS, .rate = SC88_OUT_##KEY##_RATE, \
	         .latency = SC88_OUT_##KEY##_LATENCY, .volts = key##_volts, .model = model_ops<Linear>, .routes = key##_routes, \
	         .route_count = SC88_OUT_CHANNELS }

const Circuit sc88_out_circuits[SC88_OUT_MACHINES] = {
	CIRCUIT(SC88_OUT_SC88, sc88, SC88),
	CIRCUIT(SC88_OUT_SC88PRO, sc88pro, SC88PRO),
	CIRCUIT(SC88_OUT_SC88PRO2, sc88pro2, SC88PRO2),
	CIRCUIT(SC88_OUT_JV2080, jv2080, JV2080),
	CIRCUIT(SC88_OUT_JV2080DIR, jv2080dir, JV2080DIR),
};

static const Route sc88pro_both_routes[2 * SC88_OUT_CHANNELS] = {
	{ &sc88_out_sc88pro, 0, 0 }, { &sc88_out_sc88pro, 1, 1 }, { &sc88_out_sc88pro2, 2, 2 }, { &sc88_out_sc88pro2, 3, 3 },
};
static const double sc88pro_both_volts[2 * SC88_OUT_CHANNELS] = {
	SC88_OUT_SC88PRO_VOLTS, SC88_OUT_SC88PRO_VOLTS, SC88_OUT_SC88PRO2_VOLTS, SC88_OUT_SC88PRO2_VOLTS,
};
static_assert(SC88_OUT_SC88PRO_LATENCY == SC88_OUT_SC88PRO2_LATENCY, "the SC-88Pro's two pairs are one circuit at one latency");

const Circuit sc88_out_sc88pro_circuit = {
	.name = "sc88pro both", .inputs = 2 * SC88_OUT_CHANNELS, .outputs = 2 * SC88_OUT_CHANNELS, .rate = SC88_OUT_SC88PRO_RATE,
	.latency = SC88_OUT_SC88PRO_LATENCY, .volts = sc88pro_both_volts, .model = model_ops<Linear>, .routes = sc88pro_both_routes,
	.route_count = 2 * SC88_OUT_CHANNELS,
};

static const Route jv2080_all_routes[3 * SC88_OUT_CHANNELS] = {
	{ &sc88_out_jv2080, 0, 0 }, { &sc88_out_jv2080, 1, 1 }, { &sc88_out_jv2080dir, 2, 2 }, { &sc88_out_jv2080dir, 3, 3 },
	{ &sc88_out_jv2080dir, 4, 4 }, { &sc88_out_jv2080dir, 5, 5 },
};
static const double jv2080_all_volts[3 * SC88_OUT_CHANNELS] = {
	SC88_OUT_JV2080_VOLTS, SC88_OUT_JV2080_VOLTS, SC88_OUT_JV2080DIR_VOLTS, SC88_OUT_JV2080DIR_VOLTS,
	SC88_OUT_JV2080DIR_VOLTS, SC88_OUT_JV2080DIR_VOLTS,
};
static_assert(SC88_OUT_JV2080_LATENCY == SC88_OUT_JV2080DIR_LATENCY, "the JV-2080's three pairs are one circuit at one latency");

const Circuit sc88_out_jv2080_circuit = {
	.name = "jv2080 all", .inputs = 3 * SC88_OUT_CHANNELS, .outputs = 3 * SC88_OUT_CHANNELS, .rate = SC88_OUT_JV2080_RATE,
	.latency = SC88_OUT_JV2080_LATENCY, .volts = jv2080_all_volts, .model = model_ops<Linear>, .routes = jv2080_all_routes,
	.route_count = 3 * SC88_OUT_CHANNELS,
};
}
