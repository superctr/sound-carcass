#include <stdlib.h>
#include <string.h>
#include "scemu/scemu_internal.h"
#include "periph/lcd.h"
#include "analog/analog.h"

#define SCEMU_STATE_MODEL_BASE 0x100u
/* how long a boot may run before scemu_boot gives up waiting for the firmware to settle: the SP-700 takes 57 s */
#define BOOT_SECONDS 120

static const char *g_create_error;

/* the models in series order: the SC-55, the SC-88, the SC-88Pro, the SC-8850, the SD, the JV, the JD, the XV, the Fantom,
 * the S-7xx samplers */
enum
{
	SC55, SC55MK2, SCC1,
	SC88, SC88VL, XPGS,
	SC88PRO, VEGSPRO, SC880,
	SC8820, SC8850,
	SD80, SD90,
	JV880, JV1080, JV1010, JV2080,
	JD990,
	XV3080, XV5050, XV5080,
	FANTOM,
	SP700, S750, S760, S770,
	MODEL_COUNT
};

/* the audio pairs, as the rear panels name them */
static const scemu_pair_t OUT_ONE[] = { { "OUTPUT", "out", true } };
static const scemu_pair_t OUT_TWO[] = { { "OUTPUT 1", "out1", true }, { "OUTPUT 2", "out2", true } };
static const scemu_pair_t OUT_JV880[] = { { "MIX OUT", "mix", true } };
static const scemu_pair_t OUT_JV1080[] = { { "MIX OUT", "mix", true }, { "DIRECT OUT 1", "direct1", true }, { "DIRECT OUT 2", "direct2", true } };
static const scemu_pair_t OUT_XV[] = { { "OUTPUT A (MIX)", "a", true }, { "OUTPUT B", "b", true }, { "OUTPUT C", "c", true }, { "OUTPUT D", "d", true } };
static const scemu_pair_t OUT_SD90[] = { { "OUTPUT 1", "out1", true }, { "OUTPUT 2", "out2", false }, { "DIGITAL OUT", "digital", false },
                                         { "REC OUT", "rec", false } };
static const scemu_pair_t OUT_FANTOM[] = { { "OUTPUT A", "a", true }, { "OUTPUT B", "b", true } };
static const scemu_pair_t OUT_SP700[] = { { "STEREO OUT A", "a", true }, { "STEREO OUT B", "b", true }, { "STEREO OUT C", "c", true },
                                          { "STEREO OUT D", "d", true } };
static const scemu_pair_t OUT_S760[] = { { "STEREO OUT 1", "out1", true }, { "STEREO OUT 2", "out2", true },
                                         { "DIGITAL OUT 1", "digital1", false }, { "DIGITAL OUT 2", "digital2", false } };
static const scemu_pair_t IN_S760[] = { { "INPUT", "in", true }, { "DIGITAL IN", "digital", false } };
static const scemu_pair_t OUT_S770[] = { { "STEREO OUT", "stereo", true }, { "INDIVIDUAL OUT 1/2", "indiv12", true },
                                         { "INDIVIDUAL OUT 3/4", "indiv34", true }, { "INDIVIDUAL OUT 5/6", "indiv56", true },
                                         { "DIGITAL OUT", "digital", false } };
static const scemu_pair_t IN_S770[] = { { "INPUT", "in", true }, { "DIGITAL IN", "digital", false } };
static const scemu_pair_t IN_SD90[] = { { "ANALOG IN", "analog", true }, { "DIGITAL IN", "digital", true }, { "WAVE", "wave", true } };

/* the MIDI ports */
static const scemu_midi_port_t MIDI_IN_ONE[] = { { "MIDI IN", "in" } };
static const scemu_midi_port_t MIDI_IN_AB[] = { { "MIDI IN A", "a" }, { "MIDI IN B", "b" } };
static const scemu_midi_port_t MIDI_IN_AD[] = { { "MIDI IN A", "a" }, { "MIDI IN B", "b" }, { "MIDI IN C", "c" }, { "MIDI IN D", "d" } };
static const scemu_midi_port_t MIDI_OUT_ONE[] = { { "MIDI OUT", "out" } };
static const scemu_midi_port_t MIDI_IN_SD[] = { { "PART A", "a" }, { "PART B", "b" } };
static const scemu_midi_port_t MIDI_IN_FANTOM[] = { { "MIDI IN", "in" }, { "KEYBOARD", "keys" } };

#define PAIRS(list, n) .outputs = list, .output_count = n
#define MIDI(in, out) .midi_inputs = in, .midi_input_count = (int)(sizeof(in) / sizeof(in[0])), .midi_outputs = out, \
	.midi_output_count = (int)(sizeof(out) / sizeof(out[0]))
#define ANALOG(list) .analog_variants = list, .analog_variant_count = (int)(sizeof(list) / sizeof(list[0]))
#define SC_ONE PAIRS(OUT_ONE, 1), MIDI(MIDI_IN_AB, MIDI_OUT_ONE)
#define SC_TWO PAIRS(OUT_TWO, 2), MIDI(MIDI_IN_AB, MIDI_OUT_ONE)

static const scemu_model_info_t INFO[MODEL_COUNT] = {
	[SC55] = { "sc55", "SC-55", "SC-55", true, SC_ONE, ANALOG(analog_standard) },
	[SC55MK2] = { "sc55mk2", "SC-55mkII", "SC-55", true, SC_ONE, ANALOG(analog_standard) },
	[SCC1] = { "scc1", "SCC-1", "SC-55", false, true },
	[SC88] = { "sc88", "SC-88", "SC-88", true, SC_ONE, ANALOG(analog_standard) },
	[SC88VL] = { "sc88vl", "SC-88VL", "SC-88", true, SC_ONE, ANALOG(analog_standard) },
	[XPGS] = { "xpgs", "XP-GS", "SC-88", false, true },
	[SC88PRO] = { "sc88pro", "SC-88Pro", "SC-88Pro", true, SC_TWO, ANALOG(analog_standard) },
	[VEGSPRO] = { "vegspro", "VE-GS Pro", "SC-88Pro", true, true, SC_TWO },
	[SC880] = { "sc880", "SC-880", "SC-88Pro", true, SC_TWO, ANALOG(analog_standard) },
	[SC8820] = { "sc8820", "SC-8820", "SC-8850", true, SC_ONE, ANALOG(analog_standard) },
	[SC8850] = { "sc8850", "SC-8850", "SC-8850", true, PAIRS(OUT_TWO, 2), MIDI(MIDI_IN_AD, MIDI_OUT_ONE), ANALOG(analog_standard) },
	[SD80] = { "sd80", "SD-80", "SD", true, PAIRS(OUT_TWO, 2), MIDI(MIDI_IN_SD, MIDI_OUT_ONE), ANALOG(analog_standard) },
	[SD90] = { "sd90", "SD-90", "SD", true, PAIRS(OUT_SD90, 4), .inputs = IN_SD90, .input_count = 3, MIDI(MIDI_IN_SD, MIDI_OUT_ONE) },
	[JV880] = { "jv880", "JV-880", "JV", true, false, { 1, 0, true, true, "M-256E" }, PAIRS(OUT_JV880, 1), MIDI(MIDI_IN_ONE, MIDI_OUT_ONE),
		ANALOG(analog_standard) },
	[JV1080] = { "jv1080", "JV-1080", "JV", true, false, { SCEMU_SRJV80_SLOTS, 0, true, true, "M-512E" }, PAIRS(OUT_JV1080, 3),
	             MIDI(MIDI_IN_ONE, MIDI_OUT_ONE), ANALOG(analog_standard) },
	[JV1010] = { "jv1010", "JV-1010", "JV" },
	[JV2080] = { "jv2080", "JV-2080", "JV" },
	[JD990] = { "jd990", "JD-990", "JD" },
	[XV3080] = { "xv3080", "XV-3080", "XV", true, false, { SCEMU_SRJV80_SLOTS, XV3080_SRX_SLOTS, false, true, "SmartMedia" }, PAIRS(OUT_XV, 3),
	             MIDI(MIDI_IN_ONE, MIDI_OUT_ONE), ANALOG(analog_standard) },
	[XV5050] = { "xv5050", "XV-5050", "XV" },
	[XV5080] = { "xv5080", "XV-5080", "XV", true, false,
	             { XV5080_SRJV80_SLOTS, XV5080_SRX_SLOTS, false, true, "SmartMedia", XV5080_SIMM_SLOTS, XV5080_SCSI_UNITS, XV5080_CD_SPEED }, PAIRS(OUT_XV, 4),
	             MIDI(MIDI_IN_AB, MIDI_OUT_ONE), ANALOG(analog_standard) },
	[FANTOM] = { "fantom", "Fantom", "Fantom", true, false, { FANTOM_SRJV80_SLOTS, FANTOM_SRX_SLOTS, .floppy_drives = 1 }, PAIRS(OUT_FANTOM, 2),
	             MIDI(MIDI_IN_FANTOM, MIDI_OUT_ONE), ANALOG(analog_standard) },
	[S770] = { "s770", "S-770", "S-7xx", true, false, { .simm_slots = S770_WAVE_SOCKETS, .scsi_ids = S770_SCSI_UNITS, .cd_speed = S770_CD_SPEED,
	           .floppy_drives = S770_FLOPPY_DRIVES, .ext_port = "EXT CTRL" }, PAIRS(OUT_S770, S770_OUTPUTS), .inputs = IN_S770, .input_count = S770_INPUTS,
	           MIDI(MIDI_IN_ONE, MIDI_OUT_ONE), ANALOG(analog_standard) },
	[S750] = { "s750", "S-750", "S-7xx", true, false, { .simm_slots = S770_WAVE_SOCKETS, .scsi_ids = S770_SCSI_UNITS, .cd_speed = S770_CD_SPEED,
	           .floppy_drives = S770_FLOPPY_DRIVES, .ext_port = "EXT CTRL" }, PAIRS(OUT_S770, S750_OUTPUTS), .inputs = IN_S770, .input_count = S750_INPUTS,
	           MIDI(MIDI_IN_ONE, MIDI_OUT_ONE), ANALOG(analog_standard) },
	[S760] = { "s760", "S-760", "S-7xx", true, false, { .simm_slots = S760_SIMM_SOCKETS, .scsi_ids = S760_SCSI_UNITS, .cd_speed = S760_CD_SPEED,
	           .floppy_drives = S760_FLOPPY_DRIVES, .option_board = "OP-760-1", .ext_port = "EXT CTRL" }, PAIRS(OUT_S760, 4), .inputs = IN_S760,
	           .input_count = S760_INPUTS,
	           MIDI(MIDI_IN_ONE, MIDI_OUT_ONE), ANALOG(analog_standard) },
	[SP700] = { "sp700", "SP-700", "S-7xx", true, false, { .simm_slots = SP700_WAVE_SOCKETS, .scsi_ids = SP700_SCSI_UNITS, .cd_speed = SP700_CD_SPEED },
	            PAIRS(OUT_SP700, 4), MIDI(MIDI_IN_ONE, MIDI_OUT_ONE), ANALOG(analog_standard) },
};

/* what the library alone knows of a model: its board, the number a state names it by (as the states were first
 * saved, not the list's order), its card, its NVRAM's order as MAME saves it, and whether it takes the instrument maps */
typedef struct model
{
	const scemu_board_ops_t *ops;
	uint32_t state;
	unsigned smartmedia_mb;
	size_t card_size;
	bool nvram_bytes;
	bool maps;
} model_t;

static const model_t MODELS[MODEL_COUNT] = {
	[XV3080] = { &xv3080_board_ops, 0, 32 },
	[JV1080] = { &jv1080_board_ops, 1, 0, JV1080_DATA_CARD_MAX },
	[XV5080] = { &xv5080_board_ops, 2, 32 },
	[JV880] = { &jv880_board_ops, 3, 0, JV880_DATA_CARD_SIZE, true },
	[JD990] = { NULL, 4 }, [JV1010] = { NULL, 5 }, [JV2080] = { NULL, 6 }, [XV5050] = { NULL, 7 },
	[SC55] = { &sc55_board_ops, 8, 0, 0, true, true },
	[SC55MK2] = { &sc55mk2_board_ops, 9, 0, 0, true, true },
	[SC88] = { &sc88_board_ops, 10, 0, 0, true, true },
	[SC88VL] = { &sc88vl_board_ops, 11, 0, 0, true, true },
	[SC88PRO] = { &sc88pro_board_ops, 12, 0, 0, true, true },
	[VEGSPRO] = { &vegspro_board_ops, 13, 0, 0, true, true },
	[SC8820] = { &sc8820_board_ops, 14, 0, 0, true, true },
	[SC8850] = { &sc8850_board_ops, 15, 0, 0, true, true },
	[SCC1] = { NULL, 16 }, [XPGS] = { NULL, 17 }, [SC880] = { &sc880_board_ops, 18, 0, 0, true, true }, [SD80] = { &sd80_board_ops, 19, 0, 0, true }, [SD90] = { &sd90_board_ops, 20, 0, 0, true },
	[FANTOM] = { &fantom_board_ops, 21, 0, 0, true },
	[SP700] = { &sp700_board_ops, 22, 0, 0, true },
	[S770] = { &s770_board_ops, 23, 0, 0, true }, [S750] = { &s750_board_ops, 24, 0, 0, true }, [S760] = { &s760_board_ops, 25, 0, 0, true },
};

const scemu_model_info_t *scemu_models(size_t *count)
{
	if (count)
		*count = MODEL_COUNT;
	return INFO;
}

static int model_index(const char *name)
{
	for (int n = 0; name && n < MODEL_COUNT; n++)
		if (!strcmp(name, INFO[n].name))
			return n;
	return -1;
}

const scemu_model_info_t *scemu_model_info(const char *name)
{
	const int n = model_index(name);
	return n < 0 ? NULL : &INFO[n];
}

static state_registry_t *registry(const scemu_t *m);

static void forget_fresh(scemu_t *m)
{
	free(m->fresh);
	m->fresh = NULL;
	m->fresh_size = 0;
}

/* A board without a factory reset of its own: while its battery memory is blank, the machine as reset is kept, so
 * that switching it off and on is that machine with only the battery memory that its first power-on wrote. */
static void board_reset(scemu_t *m)
{
	m->ops->reset(&m->board);
	if (!m->blank || m->fresh)
		return;
	state_registry_t *reg = registry(m);
	const size_t size = reg ? state_size(reg) : 0;
	m->fresh = size ? malloc(size) : NULL;
	if (m->fresh && state_save(reg, m->fresh, size) == size)
		m->fresh_size = size;
	else
		forget_fresh(m);
	free(reg);
}

static void analog_rest(scemu_t *m)
{
	analog_stage_t *stage = m->ops->analog ? m->ops->analog(&m->board) : NULL;
	if (stage)
		analog_stage_reset(stage);
}

static bool power_cycle(scemu_t *m)
{
	const scemu_board_ops_t *ops = m->ops;
	const size_t nvram_size = ops->nvram_size(&m->board);
	uint8_t *nvram = m->fresh && nvram_size ? malloc(nvram_size) : NULL;
	state_registry_t *reg = nvram ? registry(m) : NULL;
	if (reg && ops->nvram_get(&m->board, nvram, nvram_size) == nvram_size && state_load(reg, m->fresh, m->fresh_size))
		ops->nvram_set(&m->board, nvram, nvram_size);
	else
		ops->reset(&m->board);
	analog_rest(m);
	free(reg);
	free(nvram);
	forget_fresh(m);
	if (ops->power_cycled)
		ops->power_cycled(&m->board);
	const uint64_t limit = (uint64_t)ops->sample_rate(&m->board) * BOOT_SECONDS;
	while (!ops->idle(&m->board) && ops->frame(&m->board) < limit)
		ops->run_frame(&m->board);
	m->blank = false;
	return ops->idle(&m->board);
}

scemu_t *scemu_create(const char *name, const scemu_roms_t *roms, const scemu_config_t *config)
{
	const int model = model_index(name);
	const scemu_board_ops_t *ops = model < 0 ? NULL : MODELS[model].ops;
	if (!ops)
	{
		g_create_error = model >= 0 ? "the model is not emulated" : "unknown model";
		return NULL;
	}
	g_create_error = ops->validate_roms(roms);
	if (g_create_error)
		return NULL;

	scemu_t *m = calloc(1, sizeof(*m));
	if (!m)
	{
		g_create_error = "out of memory";
		return NULL;
	}
	m->model = model;
	m->ops = ops;
	m->program_id = scemu_program_hash(roms->program_rom, roms->program_rom_size);
	if (config)
		m->config = *config;

	if (!ops->init(&m->board, roms, &m->config))
	{
		ops->release(&m->board);
		free(m);
		g_create_error = "machine initialisation failed";
		return NULL;
	}
	m->blank = !ops->factory_reset && ops->nvram_size(&m->board) > 0;
	board_reset(m);
	return m;
}

uint32_t scemu_fixes_known(const char *name, const void *program_rom, size_t size)
{
	const int model = model_index(name);
	const scemu_board_ops_t *ops = model < 0 ? NULL : MODELS[model].ops;
	return ops && ops->fixes_known && program_rom ? ops->fixes_known(program_rom, size) : 0;
}

uint32_t scemu_fixes(const scemu_t *m)
{
	return m->ops->fixes ? m->ops->fixes(&m->board) : 0;
}

void scemu_destroy(scemu_t *m)
{
	if (!m)
		return;
	m->ops->release(&m->board);
	forget_fresh(m);
	free(m);
}

const char *scemu_error(const scemu_t *m)
{
	return m ? m->error : g_create_error;
}

const char *scemu_model(const scemu_t *m)
{
	return INFO[m->model].name;
}

uint32_t scemu_sample_rate(const scemu_t *m)
{
	return m->ops->sample_rate(&m->board);
}

int scemu_output_count(const scemu_t *m)
{
	return m->ops->output_count(&m->board);
}

int scemu_input_count(const scemu_t *m)
{
	return m->ops->input ? INFO[m->model].input_count : 0;
}

const scemu_pair_t *scemu_outputs(const scemu_t *m, int *count)
{
	if (count)
		*count = INFO[m->model].output_count;
	return INFO[m->model].outputs;
}

const scemu_pair_t *scemu_inputs(const scemu_t *m, int *count)
{
	if (count)
		*count = scemu_input_count(m);
	return INFO[m->model].inputs;
}

bool scemu_set_board(scemu_t *m, scemu_slot_kind_t kind, int slot, const void *image, size_t size)
{
	m->error = m->ops->set_board ? m->ops->set_board(&m->board, kind, slot, image, size) : "the machine has no sockets";
	return m->error == NULL;
}

bool scemu_has_board(const scemu_t *m, scemu_slot_kind_t kind, int slot)
{
	return m->ops->has_board && m->ops->has_board(&m->board, kind, slot);
}

bool scemu_set_data_card(scemu_t *m, const void *image, size_t size, bool write_protected)
{
	m->error = m->ops->set_data_card ? m->ops->set_data_card(&m->board, image, size, write_protected) : "the machine has no card slot";
	return m->error == NULL;
}

void scemu_set_data_card_protect(scemu_t *m, bool write_protected)
{
	if (m->ops->set_data_card_protect)
		m->ops->set_data_card_protect(&m->board, write_protected);
}

bool scemu_has_data_card(const scemu_t *m)
{
	return m->ops->has_data_card && m->ops->has_data_card(&m->board);
}

bool scemu_data_card_protected(const scemu_t *m)
{
	return m->ops->data_card_protected && m->ops->data_card_protected(&m->board);
}

uint32_t scemu_data_card_writes(const scemu_t *m)
{
	return m->ops->data_card_writes ? m->ops->data_card_writes(&m->board) : 0;
}

size_t scemu_data_card_get(const scemu_t *m, void *buffer, size_t size)
{
	return buffer && m->ops->data_card_get ? m->ops->data_card_get(&m->board, buffer, size) : 0;
}

size_t scemu_data_card_size(const scemu_t *m)
{
	return m->ops->data_card_get ? m->ops->data_card_get(&m->board, NULL, 0) : 0;
}

bool scemu_set_simm(scemu_t *m, int slot, unsigned mb)
{
	m->error = m->ops->set_simm ? m->ops->set_simm(&m->board, slot, mb) : "the machine has no SIMM slots";
	return m->error == NULL;
}

unsigned scemu_simm(const scemu_t *m, int slot)
{
	return m->ops->simm ? m->ops->simm(&m->board, slot) : 0;
}

bool scemu_set_digital_input(scemu_t *m, uint32_t rate, bool emphasis)
{
	m->error = m->ops->set_digital_input ? m->ops->set_digital_input(&m->board, rate, emphasis)
	                                     : "the machine has no digital input";
	return !m->error;
}

bool scemu_set_option_board(scemu_t *m, bool fitted)
{
	m->error = m->ops->set_option_board ? m->ops->set_option_board(&m->board, fitted)
	                                    : "the machine takes no option board";
	return m->error == NULL;
}

bool scemu_option_board(const scemu_t *m)
{
	return m->ops->option_board && m->ops->option_board(&m->board);
}

int scemu_controller(const scemu_t *m)
{
	return m->ops->controller ? m->ops->controller(&m->board) : -1;
}

bool scemu_set_controller(scemu_t *m, int controller)
{
	if (!m->ops->set_controller)
		m->error = "the machine keeps no controller setting";
	else if (controller < 0 || controller > 2)
		m->error = "a controller is 0, 1 or 2";
	else
	{
		m->ops->set_controller(&m->board, controller);
		m->error = NULL;
	}
	return m->error == NULL;
}

static const char *drive_fits(const scemu_t *m, int drive, scemu_medium_kind_t kind)
{
	const scemu_model_sockets_t k = INFO[m->model].sockets;
	if (drive >= 0 && drive < SCEMU_SCSI_IDS)
	{
		if (drive >= k.scsi_ids)
			return k.scsi_ids ? "the machine has no such SCSI ID" : "the machine has no SCSI";
		return kind == SCEMU_MEDIUM_FLOPPY ? "a SCSI unit is a disk or a CD-ROM drive" : NULL;
	}
	if (drive >= SCEMU_DRIVE_FLOPPY(0) && drive < SCEMU_DRIVE_FLOPPY(SCEMU_FLOPPY_DRIVES))
	{
		if (drive - SCEMU_DRIVE_FLOPPY(0) >= k.floppy_drives)
			return k.floppy_drives ? "the machine has no such floppy drive" : "the machine has no floppy drive";
		return kind == SCEMU_MEDIUM_FLOPPY || kind == SCEMU_MEDIUM_NONE ? NULL : "a floppy drive takes a floppy";
	}
	if (drive == SCEMU_DRIVE_CARD)
	{
		if (!k.data_card || !k.data_card_kind || strcmp(k.data_card_kind, "SmartMedia"))
			return "the machine has no SmartMedia slot";
		return kind == SCEMU_MEDIUM_SMARTMEDIA || kind == SCEMU_MEDIUM_NONE ? NULL : "the card slot takes a SmartMedia";
	}
	return "no such drive";
}

bool scemu_set_medium(scemu_t *m, int drive, scemu_medium_kind_t kind, const scemu_disk_t *disk)
{
	m->error = drive_fits(m, drive, kind);
	if (!m->error && !m->ops->set_medium)
		m->error = "the machine has no drives";
	if (m->error)
		return false;
	if (kind == SCEMU_MEDIUM_NONE)
		disk = NULL;
	media_t media;
	if (disk)
		media = (media_t){ disk->block_size, disk->blocks, disk->read_only, disk->read, disk->write, disk->user,
		                   (const media_track_t *)disk->tracks, disk->track_count, disk->lead_out, disk->read_audio };
	m->error = m->ops->set_medium(&m->board, drive, kind, disk ? &media : NULL);
	return m->error == NULL;
}

scemu_medium_kind_t scemu_medium(const scemu_t *m, int drive)
{
	return m->ops->medium && !drive_fits(m, drive, SCEMU_MEDIUM_NONE) ? m->ops->medium(&m->board, drive) : SCEMU_MEDIUM_NONE;
}

_Static_assert(sizeof(scemu_track_t) == sizeof(media_track_t) && SCEMU_TRACK_DATA == MEDIA_TRACK_DATA
               && SCEMU_TRACK_EMPHASIS == MEDIA_TRACK_EMPHASIS, "a track is the same to the host and the drive");

static scsi_target_t *cd_drive(scemu_t *m, int drive)
{
	return m->ops->cd_drive && drive >= 0 && drive < SCEMU_SCSI_IDS ? m->ops->cd_drive(&m->board, drive) : NULL;
}

size_t scemu_cd_audio(scemu_t *m, int drive, int16_t *out, size_t max_frames)
{
	scsi_target_t *t = cd_drive(m, drive);
	return t ? scsi_target_audio(t, out, max_frames) : 0;
}

bool scemu_cd_status(scemu_t *m, int drive, scemu_cd_status_t *status)
{
	scsi_target_t *t = cd_drive(m, drive);
	if (!t || !t->present || !t->media.track_count || !t->media.read_audio)
		return false;
	status->state = (scemu_cd_state_t)scsi_target_cd_state(t, &status->sector);
	status->tracks = (const scemu_track_t *)t->media.tracks;
	status->track_count = t->media.track_count;
	status->lead_out = t->media.lead_out;
	return true;
}

bool scemu_cd_play(scemu_t *m, int drive, uint32_t sector)
{
	scsi_target_t *t = cd_drive(m, drive);
	return t && scsi_target_cd_play(t, sector);
}

void scemu_cd_pause(scemu_t *m, int drive, bool paused)
{
	scsi_target_t *t = cd_drive(m, drive);
	if (t)
		scsi_target_cd_pause(t, paused);
}

void scemu_cd_stop(scemu_t *m, int drive)
{
	scsi_target_t *t = cd_drive(m, drive);
	if (t)
		scsi_target_cd_stop(t);
}

bool scemu_set_system_disk(scemu_t *m, const void *image, size_t size)
{
	m->error = m->ops->set_system_disk ? m->ops->set_system_disk(&m->board, image, size) : "the machine boots from no system disk";
	return m->error == NULL;
}

void scemu_set_cd_speed(scemu_t *m, int drive, unsigned speed)
{
	if (m->ops->set_cd_speed)
		m->ops->set_cd_speed(&m->board, drive, speed);
}

void *scemu_data_card_blank(const char *name, size_t *size)
{
	const int model = model_index(name);
	if (model < 0)
		return NULL;
	if (MODELS[model].smartmedia_mb)
		return smartmedia_blank(MODELS[model].smartmedia_mb, size);
	if (!MODELS[model].card_size)
		return NULL;
	*size = MODELS[model].card_size;
	return calloc(1, *size);
}

void scemu_reset(scemu_t *m)
{
	board_reset(m);
}

uint64_t scemu_boot(scemu_t *m)
{
	const uint64_t start = m->ops->frame(&m->board);
	const uint64_t limit = start + BOOT_SECONDS * (uint64_t)m->ops->sample_rate(&m->board);
	do
		m->ops->run_frame(&m->board);
	while (!m->ops->idle(&m->board) && m->ops->frame(&m->board) < limit);
	return m->ops->frame(&m->board) - start;
}

bool scemu_idle(const scemu_t *m)
{
	return m->ops->idle(&m->board);
}

void scemu_process(scemu_t *m, const int32_t *const in[SCEMU_MAX_INPUTS], int32_t *const out[SCEMU_MAX_OUTPUTS], size_t frames)
{
	const scemu_board_ops_t *ops = m->ops;
	void *b = &m->board;
	const int pairs = ops->output_count(b);
	const int inputs = scemu_input_count(m);
	m->process_from = ops->frame(b);
	for (size_t n = 0; n < frames; n++)
	{
		for (int pair = 0; pair < inputs; pair++)
		{
			const int32_t *s = in && in[pair] ? in[pair] + 2 * n : NULL;
			ops->input(b, pair, s ? s[0] : 0, s ? s[1] : 0);
		}
		ops->run_frame(b);
		for (int pair = 0; pair < pairs; pair++)
		{
			if (!out[pair])
				continue;
			out[pair][2 * n] = ops->output(b, pair, 0);
			out[pair][2 * n + 1] = ops->output(b, pair, 1);
		}
	}
}

void scemu_render(scemu_t *m, int32_t *const out[SCEMU_MAX_OUTPUTS], size_t frames)
{
	scemu_process(m, NULL, out, frames);
}

bool scemu_midi_write(scemu_t *m, int port, const uint8_t *bytes, size_t count, uint32_t frame_offset)
{
	midi_queue_t *q = m->ops->midi(&m->board);
	if (!midi_queue_empty(q, port))
	{
		/* a mapped byte may become several */
		const size_t room = midi_queue_room(q, port), slack = m->map.map ? MIDI_MAP_MAX_OUT : 0;
		if (room < slack || room - slack < count)
			return false;
	}
	const uint32_t frame = (uint32_t)m->ops->frame(&m->board) + frame_offset;
	if (!m->map.map)
	{
		for (size_t n = 0; n < count; n++)
			midi_queue_push(q, port, bytes[n], frame);
		return true;
	}
	uint8_t out[MIDI_MAP_MAX_OUT];
	for (size_t n = 0; n < count; n++)
	{
		const size_t len = midi_map_filter(&m->map, port, bytes[n], out);
		for (size_t i = 0; i < len; i++)
			midi_queue_push(q, port, out[i], frame);
	}
	return true;
}

void scemu_set_map(scemu_t *m, scemu_map_t map)
{
	if (!MODELS[m->model].maps)
		return;
	midi_map_reset(&m->map, (uint8_t)map);
	if (map == SCEMU_MAP_NATIVE)
		return;
	midi_queue_t *q = m->ops->midi(&m->board);
	const uint32_t frame = (uint32_t)m->ops->frame(&m->board);
	uint8_t out[MIDI_MAP_MAX_OUT];
	for (int port = 0; port < MIDI_MAP_PORTS; port++)
	{
		const size_t len = midi_map_preset(&m->map, port, out);
		for (size_t i = 0; i < len; i++)
			midi_queue_push(q, port, out[i], frame);
	}
}

scemu_map_t scemu_map(const scemu_t *m)
{
	return (scemu_map_t)m->map.map;
}

size_t scemu_map_selection(scemu_map_t map, uint8_t *out, size_t size)
{
	uint8_t bytes[MIDI_MAP_MAX_OUT];
	midi_map_t f;
	if (map == SCEMU_MAP_NATIVE)
		return 0;
	midi_map_reset(&f, (uint8_t)map);
	const size_t n = midi_map_preset(&f, 0, bytes);
	if (n > size)
		return 0;
	memcpy(out, bytes, n);
	return n;
}

void scemu_set_computer_switch(scemu_t *m, scemu_computer_switch_t sw)
{
	if (m->ops->set_computer_switch)
		m->ops->set_computer_switch(&m->board, sw);
}

void scemu_set_midi_rate(scemu_t *m, uint32_t baud)
{
	m->ops->midi(&m->board)->baud = baud;
}

uint32_t scemu_midi_rate(const scemu_t *m)
{
	return m->ops->midi((void *)&m->board)->baud;
}

const scemu_midi_port_t *scemu_midi_inputs(const scemu_t *m, int *count)
{
	if (count)
		*count = INFO[m->model].midi_input_count;
	return INFO[m->model].midi_inputs;
}

const scemu_midi_port_t *scemu_midi_outputs(const scemu_t *m, int *count)
{
	if (count)
		*count = INFO[m->model].midi_output_count;
	return INFO[m->model].midi_outputs;
}

static void midi_out_filter(int port, const uint8_t *bytes, size_t count, void *user)
{
	scemu_t *m = user;
	if (!m->out_fn)
		return;
	if (m->active_sensing)
	{
		m->out_fn(port, bytes, count, m->out_user);
		return;
	}
	size_t start = 0;
	for (size_t i = 0; i <= count; i++)
	{
		if (i == count || bytes[i] == 0xfe)
		{
			if (i > start)
				m->out_fn(port, bytes + start, i - start, m->out_user);
			start = i + 1;
		}
	}
}

void scemu_set_midi_out(scemu_t *m, scemu_midi_out_fn fn, void *user)
{
	m->out_fn = fn;
	m->out_user = user;
	m->ops->set_midi_out(&m->board, fn ? midi_out_filter : NULL, m);
}

void scemu_set_active_sensing(scemu_t *m, bool on)
{
	m->active_sensing = on;
	if (m->ops->set_active_sensing)
		m->ops->set_active_sensing(&m->board, on);
}

bool scemu_active_sensing(const scemu_t *m)
{
	return m->active_sensing;
}

bool scemu_set_analog(scemu_t *m, bool on, int variant)
{
	analog_stage_t *stage = m->ops->analog ? m->ops->analog(&m->board) : NULL;
	if (!stage || !stage->circuit)
	{
		m->error = "the model has no analog output stage";
		return false;
	}
	if (!analog_stage_set(stage, on, variant))
	{
		m->error = "no such variant of the analog output stage";
		return false;
	}
	return true;
}

bool scemu_analog(const scemu_t *m, int *variant)
{
	const analog_stage_t *stage = m->ops->analog ? m->ops->analog((void *)&m->board) : NULL;
	const bool has = stage && stage->circuit;
	if (variant)
		*variant = has ? stage->variant : 0;
	return has && stage->on;
}

void scemu_button(scemu_t *m, scemu_button_t button, bool down)
{
	m->ops->button(&m->board, button, down);
}

uint32_t scemu_leds(const scemu_t *m)
{
	return m->ops->leds(&m->board);
}

const scemu_lcd_t *scemu_lcd(scemu_t *m)
{
	static const scemu_lcd_t none;
	return m->ops->lcd ? m->ops->lcd(&m->board) : &none;
}

void scemu_lcd_ack(scemu_t *m)
{
	if (m->ops->lcd_ack)
		m->ops->lcd_ack(&m->board);
}

void scemu_lcd_text(scemu_t *m, char line1[41], char line2[41])
{
	lcd_text(scemu_lcd(m), line1, line2);
}

scemu_display_kind_t scemu_display_kind(const scemu_t *m)
{
	return m->ops->display_kind ? m->ops->display_kind(&m->board) : SCEMU_DISPLAY_NONE;
}

bool scemu_bitmap(scemu_t *m, uint8_t frame[SCEMU_BITMAP_PIXELS])
{
	return m->ops->bitmap && m->ops->bitmap(&m->board, frame);
}

uint32_t scemu_bitmap_generation(const scemu_t *m)
{
	return m->ops->bitmap_generation ? m->ops->bitmap_generation(&m->board) : 0;
}

bool scemu_backlight(const scemu_t *m)
{
	return m->ops->backlight ? m->ops->backlight(&m->board) : true;
}

int scemu_segments(const scemu_t *m, uint8_t *digits, int max)
{
	return m->ops->segments ? m->ops->segments(&m->board, digits, max) : 0;
}

void scemu_bitmap_size(const scemu_t *m, int *width, int *height)
{
	*width = *height = 0;
	if (m->ops->bitmap_size)
		m->ops->bitmap_size(&m->board, width, height);
}

const scemu_video_output_t *scemu_video_outputs(const scemu_t *m, int *count)
{
	int n = 0;
	const scemu_video_output_t *outputs = m->ops->video_outputs ? m->ops->video_outputs(&m->board, &n) : NULL;
	if (count)
		*count = outputs ? n : 0;
	return n ? outputs : NULL;
}

int scemu_video_count(const scemu_t *m)
{
	int n;
	scemu_video_outputs(m, &n);
	return n;
}

bool scemu_set_ext_port(scemu_t *m, scemu_ext_port_t device)
{
	m->error = m->ops->set_ext_port ? m->ops->set_ext_port(&m->board, device) : "the machine has no port for a mouse or a remote";
	return m->error == NULL;
}

scemu_ext_port_t scemu_ext_port(const scemu_t *m)
{
	return m->ops->ext_port ? m->ops->ext_port(&m->board) : SCEMU_EXT_PORT_EMPTY;
}

void scemu_mouse(scemu_t *m, int dx, int dy, unsigned buttons)
{
	if (m->ops->mouse)
		m->ops->mouse(&m->board, dx, dy, buttons);
}

bool scemu_pointer(scemu_t *m, int output, int x, int y)
{
	return m->ops->pointer_set && m->ops->pointer_set(&m->board, output, x, y);
}

bool scemu_pointer_position(scemu_t *m, int *output, int *x, int *y)
{
	return m->ops->pointer_get && m->ops->pointer_get(&m->board, output, x, y);
}

void scemu_remote_key(scemu_t *m, scemu_remote_key_t key, bool down)
{
	if (m->ops->remote_key)
		m->ops->remote_key(&m->board, key, down);
}

void scemu_remote_dial(scemu_t *m, int steps)
{
	if (m->ops->remote_dial)
		m->ops->remote_dial(&m->board, steps);
}

uint32_t scemu_remote_leds(const scemu_t *m)
{
	return m->ops->remote_leds ? m->ops->remote_leds(&m->board) : 0;
}

static void drive_event(void *user, int drive, scemu_drive_event_t event, bool disk, uint64_t frame)
{
	scemu_t *m = user;
	if (m->drive_fn)
		m->drive_fn(m->drive_user, drive, event, disk, frame > m->process_from ? (uint32_t)(frame - m->process_from) : 0);
}

void scemu_set_drive_events(scemu_t *m, scemu_drive_event_fn fn, void *user)
{
	m->drive_fn = fn;
	m->drive_user = user;
	if (m->ops->set_drive_events)
		m->ops->set_drive_events(&m->board, fn ? drive_event : NULL, m);
}

static bool video_output(const scemu_t *m, int output)
{
	return output >= 0 && output < scemu_video_count(m);
}

void scemu_video_size(const scemu_t *m, int output, int *width, int *height)
{
	*width = *height = 0;
	if (video_output(m, output))
		m->ops->video_size(&m->board, output, width, height);
}

bool scemu_video(scemu_t *m, int output, uint8_t *rgba, size_t size)
{
	int width, height;
	scemu_video_size(m, output, &width, &height);
	if (!width || !height || size < (size_t)width * (size_t)height * 4)
		return false;
	m->ops->video(&m->board, output, rgba);
	return true;
}

uint32_t scemu_video_generation(const scemu_t *m, int output)
{
	return video_output(m, output) ? m->ops->video_generation(&m->board, output) : 0;
}

void scemu_dial(scemu_t *m, int steps)
{
	if (m->ops->dial)
		m->ops->dial(&m->board, steps);
}

void scemu_knob(scemu_t *m, int knob, int steps)
{
	if (m->ops->knob)
		m->ops->knob(&m->board, knob, steps);
}

int scemu_knob_count(const scemu_t *m)
{
	return m->ops->knob_count ? m->ops->knob_count(&m->board) : 0;
}

bool scemu_memory_damaged(const scemu_t *m)
{
	if (!m->ops->factory_reset)
		return m->blank;
	return m->ops->memory_damaged && m->ops->memory_damaged(&m->board);
}

bool scemu_factory_reset(scemu_t *m)
{
	return m->ops->factory_reset ? m->ops->factory_reset(&m->board) : power_cycle(m);
}

bool scemu_clear_memory(scemu_t *m)
{
	if (m->ops->clear_memory)
		return m->ops->clear_memory(&m->board);
	const size_t size = m->ops->nvram_size(&m->board);
	uint8_t *blank = size ? calloc(1, size) : NULL;
	const bool ok = blank && scemu_nvram_set(m, blank, size);
	free(blank);
	return ok;
}

bool scemu_save_start_up(scemu_t *m, bool usb)
{
	return m->ops->save_start_up && m->ops->save_start_up(&m->board, usb);
}

static state_registry_t *registry(const scemu_t *m)
{
	state_registry_t *reg = malloc(sizeof(*reg));
	if (!reg)
		return NULL;
	state_begin(reg, SCEMU_STATE_MODEL_BASE + MODELS[m->model].state, m->ops->rom_id(&m->board), m->ops->frame(&m->board));
	m->ops->state_register((void *)&m->board, reg);
	return reg;
}

size_t scemu_state_size(const scemu_t *m)
{
	state_registry_t *reg = registry(m);
	if (!reg)
		return 0;
	const size_t size = state_size(reg);
	free(reg);
	return size;
}

size_t scemu_state_save(const scemu_t *m, void *buffer, size_t size)
{
	state_registry_t *reg = registry(m);
	if (!reg)
		return 0;
	const size_t written = state_save(reg, buffer, size);
	free(reg);
	return written;
}

bool scemu_state_load(scemu_t *m, const void *buffer, size_t size)
{
	state_registry_t *reg = registry(m);
	if (!reg)
		return false;
	const bool ok = state_load(reg, buffer, size);
	free(reg);
	analog_rest(m);
	if (ok && m->map.map)
		scemu_set_map(m, (scemu_map_t)m->map.map);
	return ok;
}

bool scemu_state_info(const void *buffer, size_t size, const char **model, uint64_t *rom_id, uint64_t *frame)
{
	uint32_t m;
	if (!state_peek(buffer, size, &m, rom_id, frame) || m < SCEMU_STATE_MODEL_BASE)
		return false;
	for (int n = 0; n < MODEL_COUNT; n++)
		if (MODELS[n].state == m - SCEMU_STATE_MODEL_BASE && MODELS[n].ops)
		{
			if (model)
				*model = INFO[n].name;
			return true;
		}
	return false;
}

uint64_t scemu_rom_id(const scemu_t *m)
{
	return m->ops->rom_id(&m->board);
}

size_t scemu_nvram_size(const scemu_t *m)
{
	return m->ops->nvram_size(&m->board);
}

bool scemu_nvram_fits(const scemu_t *m, size_t size)
{
	return m->ops->nvram_fits ? m->ops->nvram_fits(&m->board, size) : size == m->ops->nvram_size(&m->board);
}

size_t scemu_nvram_get(const scemu_t *m, void *buffer, size_t size)
{
	return m->ops->nvram_get(&m->board, buffer, size);
}

bool scemu_nvram_set(scemu_t *m, const void *buffer, size_t size)
{
	if (!m->ops->nvram_set(&m->board, buffer, size))
		return false;
	if (m->ops->factory_reset)
		return true;
	const uint8_t *bytes = buffer;
	m->blank = true;
	for (size_t n = 0; n < size && m->blank; n++)
		m->blank = bytes[n] == 0;
	if (!m->blank)
		forget_fresh(m);
	return true;
}

void scemu_nvram_mame_order(const scemu_t *m, void *buffer, size_t size)
{
	uint8_t *d = buffer;
	if (MODELS[m->model].nvram_bytes)
		return;
	for (size_t n = 0; n + 4 <= size; n += 4)
	{
		uint8_t t = d[n];
		d[n] = d[n + 3];
		d[n + 3] = t;
		t = d[n + 1];
		d[n + 1] = d[n + 2];
		d[n + 2] = t;
	}
}

void scemu_read(scemu_t *m, scemu_space_t space, uint32_t address, void *buffer, size_t count, int width)
{
	memset(buffer, 0, count * (width == 16 ? 2 : 1));
	if (m->ops->read)
		m->ops->read(&m->board, space, address, buffer, count, width);
}

void scemu_peek_cpu(const sh2_t *cpu, uint32_t address, uint8_t *buffer, size_t count)
{
	for (size_t n = 0; n < count; n++)
	{
		const uint32_t a = address + (uint32_t)n;
		for (int r = 0; r < cpu->region_count; r++)
		{
			const sh2_region_t *g = &cpu->regions[r];
			if (a - g->base < g->size)
			{
				buffer[n] = g->data[a - g->base];
				break;
			}
		}
	}
}

uint8_t *scemu_copy(const void *data, size_t size)
{
	uint8_t *copy = malloc(size);
	if (copy)
		memcpy(copy, data, size);
	return copy;
}
