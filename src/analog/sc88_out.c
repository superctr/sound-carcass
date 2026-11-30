#include "analog/sc88_out.h"
#include "analog/sc88_out_tab.h"

#define ENTRY(id, key, KEY) \
	static const analog_route_t key##_routes[SC88_OUT_CHANNELS] = { { &sc88_out_##key, 0, 0 }, { &sc88_out_##key, 1, 1 } }; \
	static const double key##_volts[SC88_OUT_CHANNELS] = { SC88_OUT_##KEY##_VOLTS, SC88_OUT_##KEY##_VOLTS };

ENTRY(SC88_OUT_SC88, sc88, SC88)
ENTRY(SC88_OUT_SC88PRO, sc88pro, SC88PRO)
ENTRY(SC88_OUT_SC88PRO2, sc88pro2, SC88PRO2)
ENTRY(SC88_OUT_JV2080, jv2080, JV2080)
ENTRY(SC88_OUT_JV2080DIR, jv2080dir, JV2080DIR)

#define CIRCUIT(id, key, KEY) \
	[id] = { .name = #key, .inputs = SC88_OUT_CHANNELS, .outputs = SC88_OUT_CHANNELS, .rate = SC88_OUT_##KEY##_RATE, \
	         .latency = SC88_OUT_##KEY##_LATENCY, ANALOG_ONE_VARIANT, .volts = key##_volts, ANALOG_LINEAR(key##_routes), \
	         .route_count = SC88_OUT_CHANNELS }

const analog_circuit_t sc88_out_circuits[SC88_OUT_MACHINES] = {
	CIRCUIT(SC88_OUT_SC88, sc88, SC88),
	CIRCUIT(SC88_OUT_SC88PRO, sc88pro, SC88PRO),
	CIRCUIT(SC88_OUT_SC88PRO2, sc88pro2, SC88PRO2),
	CIRCUIT(SC88_OUT_JV2080, jv2080, JV2080),
	CIRCUIT(SC88_OUT_JV2080DIR, jv2080dir, JV2080DIR),
};

static const analog_route_t sc88pro_both_routes[2 * SC88_OUT_CHANNELS] = {
	{ &sc88_out_sc88pro, 0, 0 }, { &sc88_out_sc88pro, 1, 1 }, { &sc88_out_sc88pro2, 2, 2 }, { &sc88_out_sc88pro2, 3, 3 },
};
static const double sc88pro_both_volts[2 * SC88_OUT_CHANNELS] = {
	SC88_OUT_SC88PRO_VOLTS, SC88_OUT_SC88PRO_VOLTS, SC88_OUT_SC88PRO2_VOLTS, SC88_OUT_SC88PRO2_VOLTS,
};
_Static_assert(SC88_OUT_SC88PRO_LATENCY == SC88_OUT_SC88PRO2_LATENCY, "the SC-88Pro's two pairs are one circuit at one latency");

const analog_circuit_t sc88_out_sc88pro_circuit = {
	.name = "sc88pro both", .inputs = 2 * SC88_OUT_CHANNELS, .outputs = 2 * SC88_OUT_CHANNELS, .rate = SC88_OUT_SC88PRO_RATE,
	.latency = SC88_OUT_SC88PRO_LATENCY, ANALOG_ONE_VARIANT, .volts = sc88pro_both_volts, ANALOG_LINEAR(sc88pro_both_routes),
	.route_count = 2 * SC88_OUT_CHANNELS,
};
