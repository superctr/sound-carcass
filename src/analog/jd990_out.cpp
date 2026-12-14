#include "analog/jd990_out.h"
#include "analog/jd990_out_tab.h"

namespace scemu::analog
{

static const Route routes[JD990_OUT_CHANNELS] = {
	{ &jd990_out_mix, 0, 0 }, { &jd990_out_mix, 1, 1 }, { &jd990_out_direct, 2, 2 }, { &jd990_out_direct, 3, 3 },
	{ &jd990_out_direct, 4, 4 }, { &jd990_out_direct, 5, 5 }, { &jd990_out_direct, 6, 6 }, { &jd990_out_direct, 7, 7 },
};

static const double volts[JD990_OUT_CHANNELS] = {
	JD990_OUT_VOLTS_MIX, JD990_OUT_VOLTS_MIX, JD990_OUT_VOLTS_DIRECT, JD990_OUT_VOLTS_DIRECT,
	JD990_OUT_VOLTS_DIRECT, JD990_OUT_VOLTS_DIRECT, JD990_OUT_VOLTS_DIRECT, JD990_OUT_VOLTS_DIRECT,
};

const Circuit jd990_out_circuit = {
	.name = "jd990", .inputs = JD990_OUT_CHANNELS, .outputs = JD990_OUT_CHANNELS, .rate = JD990_OUT_RATE,
	.latency = JD990_OUT_LATENCY, .volts = volts, .model = model_ops<Linear>, .routes = routes, .route_count = JD990_OUT_CHANNELS,
};
}
