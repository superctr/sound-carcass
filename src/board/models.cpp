#include "board/model.h"

namespace scemu::board
{

extern const Models *const all_models[] = {
	&fantom_models,
	&jd990_models,
	&jv1080_models,
	&jv2080_models,
	&jv880_models,
	&m1r_models,
	&w01r_models,
	&w03r_models,
	&wsad_models,
	&wssr_models,
	&s760_models,
	&s770_models,
	&sc55_models,
	&sc55mk2_models,
	&sc8820_models,
	&sc8850_models,
	&sc88_models,
	&sd80_models,
	&sd90_models,
	&sp700_models,
	&xv3080_models,
	&xv5080_models,};
extern const size_t all_models_count = sizeof(all_models) / sizeof(all_models[0]);

}
