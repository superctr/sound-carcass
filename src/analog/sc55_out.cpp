#include "analog/sc55_out.h"
#include "analog/sc55_out_tab.h"

namespace scemu::analog
{

#define ENTRY(id, key, KEY) \
	static const Route key##_routes[SC55_OUT_CHANNELS] = { { &sc55_out_##key, 0, 0 }, { &sc55_out_##key, 1, 1 } }; \
	static const double key##_volts[SC55_OUT_CHANNELS] = { SC55_OUT_##KEY##_VOLTS, SC55_OUT_##KEY##_VOLTS };

ENTRY(SC55_OUT_SC55, sc55, SC55)
ENTRY(SC55_OUT_JV30, jv30, JV30)
ENTRY(SC55_OUT_SCC1, scc1, SCC1)
ENTRY(SC55_OUT_SC55MK2, sc55mk2, SC55MK2)
ENTRY(SC55_OUT_SC88VL, sc88vl, SC88VL)
ENTRY(SC55_OUT_JV50, jv50, JV50)

#define CIRCUIT(id, key, KEY) \
	{ .name = #key, .inputs = SC55_OUT_CHANNELS, .outputs = SC55_OUT_CHANNELS, .rate = SC55_OUT_##KEY##_RATE, \
	         .latency = SC55_OUT_##KEY##_LATENCY, .volts = key##_volts, .model = model_ops<Linear>, .routes = key##_routes, \
	         .route_count = SC55_OUT_CHANNELS }

const Circuit sc55_out_circuits[SC55_OUT_MACHINES] = {
	CIRCUIT(SC55_OUT_SC55, sc55, SC55),
	CIRCUIT(SC55_OUT_JV30, jv30, JV30),
	CIRCUIT(SC55_OUT_SCC1, scc1, SCC1),
	CIRCUIT(SC55_OUT_SC55MK2, sc55mk2, SC55MK2),
	CIRCUIT(SC55_OUT_SC88VL, sc88vl, SC88VL),
	CIRCUIT(SC55_OUT_JV50, jv50, JV50),
};

static_assert(SC55_OUT_PHASES == SC55_OUT_TAB_PHASES && SC55_OUT_PHASES == MAX_PHASES);

static const Route sc88vl_phased_routes[SC55_OUT_CHANNELS] = { { &sc55_out_sc88vl_ph, 0, 0 }, { &sc55_out_sc88vl_ph, 1, 1 } };

const Circuit sc55_out_sc88vl_phased_circuit = {
	.name = "sc88vl phased", .inputs = SC55_OUT_CHANNELS, .outputs = SC55_OUT_CHANNELS, .rate = SC55_OUT_SC88VL_RATE,
	.latency = SC55_OUT_SC88VL_PH_LATENCY, .volts = sc88vl_volts, .model = model_ops<Phased>, .routes = sc88vl_phased_routes,
	.route_count = SC55_OUT_CHANNELS, .phases = SC55_OUT_PHASES,
};
}
