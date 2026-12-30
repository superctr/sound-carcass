#ifndef SCEMU_BOARD_MODEL_H
#define SCEMU_BOARD_MODEL_H

#include <cstddef>
#include <cstdint>
#include "scemu/scemu.h"
#include "analog/analog.h"
#include "board/board.h"

namespace scemu::board
{

//! A model as its board's file lists it: what scemu_models gives of it, and what the library alone knows.
struct Model
{
	int order;                   //!< its place in scemu_models' list, the series order; the lists are merged by it
	scemu_model_info_t info;
	const BoardType *type;       //!< nullptr where it is not emulated
	uint32_t state;              //!< the number a state names it by, as the states were first saved
	unsigned smartmedia_mb;      //!< its blank card a SmartMedia of so many megabytes
	size_t card_size;            //!< else its blank card's size, zero for none
	//! its NVRAM's order as MAME saves it: bytes (nvram_bytes), long words in the host's order (nvram_words), else 16-bit words in it
	bool nvram_bytes;
	bool nvram_words;
	bool maps;                   //!< whether it takes the instrument maps
};

//! A board file's models, in its own order (`<file>_models`).
struct Models
{
	const Model *list;
	size_t count;
};

extern const Models fantom_models;
extern const Models jd990_models;
extern const Models jv1080_models;
extern const Models jv2080_models;
extern const Models jv880_models;
extern const Models m1r_models;
extern const Models s760_models;
extern const Models s770_models;
extern const Models sc55_models;
extern const Models sc55mk2_models;
extern const Models sc8820_models;
extern const Models sc8850_models;
extern const Models sc88_models;
extern const Models sd80_models;
extern const Models sd90_models;
extern const Models sp700_models;
extern const Models w01r_models;
extern const Models xv3080_models;
extern const Models xv5080_models;

//! Every board file's models, listed in models.cpp.
extern const Models *const all_models[];
extern const size_t all_models_count;

/* the pairs and ports several boards share, as the rear panels name them */
inline const scemu_pair_t OUT_ONE[] = { { "OUTPUT", "out", true, false } };
inline const scemu_pair_t OUT_TWO[] = { { "OUTPUT 1", "out1", true, false }, { "OUTPUT 2", "out2", true, false } };
inline const scemu_midi_port_t MIDI_IN_ONE[] = { { "MIDI IN", "in" } };
inline const scemu_midi_port_t MIDI_IN_AB[] = { { "MIDI IN A", "a" }, { "MIDI IN B", "b" } };
inline const scemu_midi_port_t MIDI_OUT_ONE[] = { { "MIDI OUT", "out" } };

}

#define SCEMU_PAIRS(list, n) .outputs = list, .output_count = n
#define SCEMU_JACKS(list) .input_jacks = list, .input_jack_count = (int)(sizeof(list) / sizeof(list[0]))
#define SCEMU_MIDI(in, out) .midi_inputs = in, .midi_input_count = sizeof(in) / sizeof(in[0]), .midi_outputs = out, \
	.midi_output_count = (int)(sizeof(out) / sizeof(out[0]))
#define SCEMU_ANALOG(list) .analog_variants = list, .analog_variant_count = (int)(sizeof(list) / sizeof(list[0]))
#define SCEMU_MODEL(n, t, s) .name = n, .title = t, .series = s

#endif
