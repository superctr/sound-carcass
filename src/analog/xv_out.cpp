#include "analog/xv_out.h"
#include "analog/xv_out_tab.h"

namespace scemu::analog
{

#define R(key, n) { &xv_out_##key, n, n }
#define V(KEY) XV_OUT_##KEY##_VOLTS
#define ENTRY(key, KEY) \
	static const Route key##_routes[CHANNELS] = { \
		R(key, 0), R(key, 1), R(key, 2), R(key, 3), R(key, 4), R(key, 5), R(key, 6), R(key, 7) }; \
	static const double key##_volts[CHANNELS] = { V(KEY), V(KEY), V(KEY), V(KEY), V(KEY), V(KEY), V(KEY), V(KEY) };

ENTRY(xv5080, XV5080)
ENTRY(xv5080_48k, XV5080_48K)
ENTRY(xv3080, XV3080)
ENTRY(sc8850, SC8850)
ENTRY(sc8820, SC8820)
ENTRY(sd80, SD80)
ENTRY(xv5050, XV5050)
ENTRY(xv2020, XV2020)
ENTRY(fantom, FANTOM)
ENTRY(s760, S760)
ENTRY(s760_48k, S760_48K)
ENTRY(s760_32k, S760_32K)

#define CIRCUIT(id, key, KEY, pairs, next) \
	{ .name = #key, .inputs = 2 * pairs, .outputs = 2 * pairs, .rate = XV_OUT_##KEY##_RATE, \
	         .latency = XV_OUT_##KEY##_LATENCY, .volts = key##_volts, .model = model_ops<Linear>, .routes = key##_routes, \
	         .route_count = 2 * pairs, .other = next }

const Circuit xv_out_circuits[XV_OUT_MACHINES] = {
	CIRCUIT(XV_OUT_XV5080, xv5080, XV5080, 4, &xv_out_circuits[XV_OUT_XV5080_48K]),
	CIRCUIT(XV_OUT_XV5080_48K, xv5080_48k, XV5080_48K, 4, nullptr),
	CIRCUIT(XV_OUT_XV3080, xv3080, XV3080, 3, nullptr),
	CIRCUIT(XV_OUT_SC8850, sc8850, SC8850, 2, nullptr),
	CIRCUIT(XV_OUT_SC8820, sc8820, SC8820, 1, nullptr),
	CIRCUIT(XV_OUT_SD80, sd80, SD80, 2, nullptr),
	CIRCUIT(XV_OUT_XV5050, xv5050, XV5050, 1, nullptr),
	CIRCUIT(XV_OUT_XV2020, xv2020, XV2020, 1, nullptr),
	CIRCUIT(XV_OUT_FANTOM, fantom, FANTOM, 2, nullptr),
	CIRCUIT(XV_OUT_S760, s760, S760, 2, &xv_out_circuits[XV_OUT_S760_48K]),
	CIRCUIT(XV_OUT_S760_48K, s760_48k, S760_48K, 2, &xv_out_circuits[XV_OUT_S760_32K]),
	CIRCUIT(XV_OUT_S760_32K, s760_32k, S760_32K, 2, nullptr),
};
}
