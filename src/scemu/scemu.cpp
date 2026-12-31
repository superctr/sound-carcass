#include <cassert>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include "scemu/scemu_internal.h"
#include "periph/lcd.h"
#include "analog/analog.h"
#include "periph/usb_host.h"
#include "periph/scsi.h"
#include "periph/smartmedia.h"
#include "cpu/sh2.h"
#include "board/model.h"

namespace scemu::board
{
typedef struct { const char *name; const unsigned char *data; size_t size; } editor_file_t;
extern const editor_file_t card_bundle[];
extern const size_t card_bundle_count;
}

using namespace scemu;
using namespace scemu::analog;
using namespace scemu::board;
using namespace scemu::core;
using namespace scemu::cpu;
using namespace scemu::periph;

#define SCEMU_STATE_MODEL_BASE 0x100u
/* how long a boot may run before scemu_boot gives up waiting for the firmware to settle: the SP-700 takes 57 s */
#define BOOT_SECONDS 120

static const char *g_create_error;

/* every board file's models merged in series order (their `order`): a model's index is its place here */
namespace
{
struct ModelTable
{
	std::unique_ptr<scemu_model_info_t[]> info;
	std::unique_ptr<const board::Model *[]> row;
	int count = 0;
};

const ModelTable &models()
{
	static const ModelTable table = [] {
		ModelTable t;
		size_t total = 0;
		for (size_t f = 0; f < board::all_models_count; f++)
			total += board::all_models[f]->count;
		t.info.reset(new scemu_model_info_t[total]);
		t.row.reset(new const board::Model *[total]);
		for (size_t f = 0; f < board::all_models_count; f++)
			for (size_t n = 0; n < board::all_models[f]->count; n++)
			{
				const board::Model *r = &board::all_models[f]->list[n];
				int at = t.count++;
				for (; at > 0 && t.row[at - 1]->order > r->order; at--)
					t.row[at] = t.row[at - 1];
				t.row[at] = r;
			}
		for (int n = 0; n < t.count; n++)
			t.info[n] = t.row[n]->info;
		return t;
	}();
	return table;
}

const scemu_model_info_t &info_of(int model)
{
	return models().info[model];
}

const board::Model &row_of(int model)
{
	return *models().row[model];
}
}

const scemu_model_info_t *scemu_models(size_t *count)
{
	if (count)
		*count = (size_t)models().count;
	return models().info.get();
}

static int model_index(const char *name)
{
	for (int n = 0; name && n < models().count; n++)
		if (!strcmp(name, info_of(n).name))
			return n;
	return -1;
}

const scemu_model_info_t *scemu_model_info(const char *name)
{
	const int n = model_index(name);
	return n < 0 ? nullptr : &info_of(n);
}

static std::unique_ptr<StateRegistry> registry(const scemu_t *m);

/* a part the machine may lack, or one that has none of it */
namespace
{
struct NoSlots final : board::Slots {} NO_SLOTS;
struct NoCard final : board::DataCard {} NO_CARD;
struct NoSimms final : board::Simms {} NO_SIMMS;
struct NoDrives final : board::Drives {} NO_DRIVES;
struct NoExt final : board::ExtPort {} NO_EXT;
}

static board::Slots &slots_of(const scemu_t *m) { board::Slots *p = m->board->slots(); return p ? *p : NO_SLOTS; }
static board::DataCard &card_of(const scemu_t *m) { board::DataCard *p = m->board->data_card(); return p ? *p : NO_CARD; }
static board::Simms &simms_of(const scemu_t *m) { board::Simms *p = m->board->simms(); return p ? *p : NO_SIMMS; }
static board::Drives &drives_of(const scemu_t *m) { board::Drives *p = m->board->drives(); return p ? *p : NO_DRIVES; }
static board::ExtPort &ext_of(const scemu_t *m) { board::ExtPort *p = m->board->ext_port(); return p ? *p : NO_EXT; }

static void forget_fresh(scemu_t *m)
{
	m->fresh.reset();
	m->fresh_size = 0;
}

/* A board without a factory reset of its own: while its battery memory is blank, the machine as reset is kept, so
 * that switching it off and on is that machine with only the battery memory that its first power-on wrote. */
static void board_reset(scemu_t *m)
{
	m->board->reset();
	m->phase = 0;
	if (!m->blank || m->fresh)
		return;
	std::unique_ptr<StateRegistry> reg = registry(m);
	const size_t size = reg ? reg->size() : 0;
	if (size)
		m->fresh.reset(new (std::nothrow) uint8_t[size]);
	if (m->fresh && reg->save(m->fresh.get(), size) == size)
		m->fresh_size = size;
	else
		forget_fresh(m);
}

static void analog_rest(scemu_t *m)
{
	m->phase = 0;
	analog::Stage *stage = m->board->analog();
	if (stage)
		stage->reset();
}

/* a frame of a boot, and the host's hook every tenth of a second */
static void boot_frame(scemu_t *m)
{
	m->board->run_frame();
	if (m->boot_hook && m->board->frame() % (m->board->sample_rate() / 10) == 0)
		m->boot_hook(m->boot_user);
}

static bool power_cycle(scemu_t *m)
{
	board::Board &b = *m->board;
	const size_t nvram_size = b.nvram_size();
	std::unique_ptr<uint8_t[]> nvram(m->fresh && nvram_size ? new (std::nothrow) uint8_t[nvram_size] : nullptr);
	std::unique_ptr<StateRegistry> reg = nvram ? registry(m) : nullptr;
	if (reg && b.nvram_get(nvram.get(), nvram_size) == nvram_size && reg->load(m->fresh.get(), m->fresh_size))
		b.nvram_set(nvram.get(), nvram_size);
	else
		b.reset();
	if (m->computer_switch >= 0)
		b.set_computer_switch((scemu_computer_switch_t)m->computer_switch);
	analog_rest(m);
	forget_fresh(m);
	b.power_cycled();
	const uint64_t limit = (uint64_t)b.sample_rate() * BOOT_SECONDS;
	while (!b.idle() && b.frame() < limit)
		boot_frame(m);
	m->blank = false;
	return b.idle();
}

scemu_t *scemu_create(const char *name, const scemu_roms_t *roms, const scemu_config_t *config)
{
	const int model = model_index(name);
	const board::BoardType *type = model < 0 ? nullptr : row_of(model).type;
	if (!type)
	{
		g_create_error = model >= 0 ? "the model is not emulated" : "unknown model";
		return nullptr;
	}
	g_create_error = type->validate_roms(roms);
	if (g_create_error)
		return nullptr;

	scemu_t *m = new (std::nothrow) scemu_machine();
	if (!m)
	{
		g_create_error = "out of memory";
		return nullptr;
	}
	m->model = model;
	m->program_id = scemu_program_hash(roms->program_rom, roms->program_rom_size);
	if (config)
		m->config = *config;

	m->board = type->create(roms, &m->config, &g_create_error);
	if (!m->board)
	{
		delete m;
		return nullptr;
	}
	m->blank = !m->board->has_factory_reset() && m->board->nvram_size() > 0;
	board_reset(m);
	return m;
}

uint32_t scemu_fixes_known(const char *name, const void *program_rom, size_t size)
{
	const int model = model_index(name);
	const board::BoardType *type = model < 0 ? nullptr : row_of(model).type;
	return type && type->fixes_known && program_rom ? type->fixes_known(program_rom, size) : 0;
}

uint32_t scemu_fixes(const scemu_t *m)
{
	return m->board->fixes();
}

void scemu_destroy(scemu_t *m)
{
	if (!m)
		return;
	forget_fresh(m);
	delete m;
}

const char *scemu_error(const scemu_t *m)
{
	return m ? m->error : g_create_error;
}

const char *scemu_model(const scemu_t *m)
{
	return info_of(m->model).name;
}

uint32_t scemu_sample_rate(const scemu_t *m)
{
	return m->board->sample_rate() * (uint32_t)m->board->output_phases();
}

int scemu_output_count(const scemu_t *m)
{
	return m->board->output_count();
}

int scemu_input_count(const scemu_t *m)
{
	return m->board->inputs() ? info_of(m->model).input_count : 0;
}

const scemu_pair_t *scemu_outputs(const scemu_t *m, int *count)
{
	if (count)
		*count = info_of(m->model).output_count;
	return info_of(m->model).outputs;
}

const scemu_pair_t *scemu_inputs(const scemu_t *m, int *count)
{
	if (count)
		*count = scemu_input_count(m);
	return info_of(m->model).inputs;
}

bool scemu_set_board(scemu_t *m, scemu_slot_kind_t kind, int slot, const void *image, size_t size)
{
	m->error = slots_of(m).set_board(kind, slot, image, size);
	return m->error == nullptr;
}

bool scemu_has_board(const scemu_t *m, scemu_slot_kind_t kind, int slot)
{
	return slots_of(m).has_board(kind, slot);
}

bool scemu_set_data_card(scemu_t *m, const void *image, size_t size, bool write_protected)
{
	m->error = card_of(m).set_data_card(image, size, write_protected);
	return m->error == nullptr;
}

void scemu_set_data_card_protect(scemu_t *m, bool write_protected)
{
	card_of(m).set_data_card_protect(write_protected);
}

bool scemu_has_data_card(const scemu_t *m)
{
	return card_of(m).has_data_card();
}

bool scemu_data_card_protected(const scemu_t *m)
{
	return card_of(m).data_card_protected();
}

uint32_t scemu_data_card_writes(const scemu_t *m)
{
	return card_of(m).data_card_writes();
}

size_t scemu_data_card_get(const scemu_t *m, void *buffer, size_t size)
{
	return buffer ? card_of(m).data_card_get(buffer, size) : 0;
}

size_t scemu_data_card_read(const scemu_t *m, size_t offset, void *buffer, size_t count)
{
	return buffer ? card_of(m).data_card_read(offset, buffer, count) : 0;
}

size_t scemu_data_card_size(const scemu_t *m)
{
	return card_of(m).data_card_get(nullptr, 0);
}

bool scemu_set_simm(scemu_t *m, int slot, unsigned mb)
{
	m->error = simms_of(m).set_simm(slot, mb);
	return m->error == nullptr;
}

unsigned scemu_simm(const scemu_t *m, int slot)
{
	return simms_of(m).simm(slot);
}

bool scemu_set_digital_input(scemu_t *m, int pair, uint32_t rate, bool emphasis)
{
	const scemu_model_info_t *info = &info_of(m->model);
	if (!m->board->inputs() || !m->board->inputs()->has_digital_input())
		m->error = "the machine has no digital input";
	else if (pair < 0 || pair >= info->input_count || !info->inputs[pair].digital)
		m->error = "that input is not a digital input";
	else
		m->error = m->board->inputs()->set_digital_input(pair, rate, emphasis);
	return !m->error;
}

const scemu_jack_t *scemu_input_jacks(const scemu_t *m, int *count)
{
	const scemu_model_info_t &info = info_of(m->model);
	const int n = m->board->inputs() ? info.input_jack_count : 0;
	if (count)
		*count = n;
	return n ? info.input_jacks : nullptr;
}

int scemu_input_jack(const scemu_t *m, const char *key)
{
	int count;
	const scemu_jack_t *jacks = scemu_input_jacks(m, &count);
	for (int n = 0; key && n < count; n++)
		if (!strcmp(jacks[n].key, key))
			return n;
	return -1;
}

bool scemu_set_input_plugs(scemu_t *m, uint32_t plugged)
{
	int count;
	const scemu_jack_t *jacks = scemu_input_jacks(m, &count);
	if (!count)
	{
		m->error = "the machine has no analog input jacks";
		return false;
	}
	const uint32_t all = count >= 32 ? ~0u : (1u << count) - 1;
	m->plugs = plugged | ~all;
	bool routed = false;
	for (int pair = 0; pair < SCEMU_MAX_INPUTS; pair++)
		for (int c = 0; c < 2; c++)
			m->route[pair][c] = (int8_t)c;
	for (int n = 0; n < count; n++)
	{
		const scemu_jack_t &j = jacks[n];
		const int k = j.normal;
		int8_t from = -1;
		if (m->plugs >> n & 1)
			from = (int8_t)j.channel;
		else if (k >= 0 && k < count && (m->plugs >> k & 1))
			from = (int8_t)jacks[k].channel;
		m->route[j.pair][j.channel] = from;
		routed |= from != j.channel;
	}
	m->routed = routed;
	return true;
}

uint32_t scemu_input_plugs(const scemu_t *m)
{
	int count;
	scemu_input_jacks(m, &count);
	return count >= 32 ? m->plugs : m->plugs & ((1u << count) - 1);
}

const scemu_jack_t *scemu_output_jacks(const scemu_t *m, int *count)
{
	const scemu_model_info_t &info = info_of(m->model);
	const int n = info.output_jack_count;
	if (count)
		*count = n;
	return n ? info.output_jacks : nullptr;
}

int scemu_output_jack(const scemu_t *m, const char *key)
{
	int count;
	const scemu_jack_t *jacks = scemu_output_jacks(m, &count);
	for (int n = 0; key && n < count; n++)
		if (!strcmp(jacks[n].key, key))
			return n;
	return -1;
}

bool scemu_set_output_plugs(scemu_t *m, uint32_t plugged)
{
	int count;
	const scemu_jack_t *jacks = scemu_output_jacks(m, &count);
	if (!count)
	{
		m->error = "the machine has no analog output jacks";
		return false;
	}
	const uint32_t all = count >= 32 ? ~0u : (1u << count) - 1;
	m->out_plugs = plugged | ~all;
	bool mixed = false;
	for (int pair = 0; pair < SCEMU_MAX_OUTPUTS; pair++)
	{
		auto &mix = m->out_mix[pair];
		bool jacked = false;
		for (int c = 0; c < 2; c++)
		{
			double row[2] = { 0, 0 };
			const scemu_jack_t *carrier = nullptr;
			for (int n = 0; n < count; n++)
			{
				const scemu_jack_t &j = jacks[n];
				if (j.pair != pair || (j.channel != c && j.channel >= 0))
					continue;
				jacked = true;
				if (!carrier && (m->out_plugs >> n & 1))
					carrier = &j;
			}
			if (carrier)
			{
				const int k = carrier->normal;
				if (k >= 0 && k < count && jacks[k].pair == pair && jacks[k].channel >= 0 && !(m->out_plugs >> k & 1))
				{
					row[c] += carrier->level;
					row[jacks[k].channel] += carrier->level;
				}
				else
					row[c] = 1;
			}
			mix.gain[c][0] = row[0];
			mix.gain[c][1] = row[1];
		}
		mix.on = jacked && !(mix.gain[0][0] == 1 && mix.gain[0][1] == 0 && mix.gain[1][0] == 0 && mix.gain[1][1] == 1);
		mixed |= mix.on;
	}
	m->out_mixed = mixed;
	return true;
}

uint32_t scemu_output_plugs(const scemu_t *m)
{
	int count;
	scemu_output_jacks(m, &count);
	return count >= 32 ? m->out_plugs : m->out_plugs & ((1u << count) - 1);
}

bool scemu_set_option_board(scemu_t *m, bool fitted)
{
	m->error = m->board->set_option_board(fitted);
	return m->error == nullptr;
}

bool scemu_option_board(const scemu_t *m)
{
	return m->board->option_board();
}

int scemu_controller(const scemu_t *m)
{
	return m->board->controller();
}

bool scemu_set_controller(scemu_t *m, int controller)
{
	if (!m->board->has_controller())
		m->error = "the machine keeps no controller setting";
	else if (controller < 0 || controller > 2)
		m->error = "a controller is 0, 1 or 2";
	else
	{
		m->board->set_controller(controller);
		m->error = nullptr;
	}
	return m->error == nullptr;
}

int scemu_unit_setting(const scemu_t *m, const char *key)
{
	return key ? m->board->unit_setting(key) : -1;
}

bool scemu_set_unit_setting(scemu_t *m, const char *key, int value)
{
	m->error = key ? m->board->set_unit_setting(key, value) : "no setting named";
	return m->error == nullptr;
}

static const char *drive_fits(const scemu_t *m, int drive, scemu_medium_kind_t kind)
{
	const scemu_model_sockets_t k = info_of(m->model).sockets;
	if (drive >= 0 && drive < SCEMU_SCSI_IDS)
	{
		if (drive >= k.scsi_ids)
			return k.scsi_ids ? "the machine has no such SCSI ID" : "the machine has no SCSI";
		return kind == SCEMU_MEDIUM_FLOPPY ? "a SCSI unit is a disk or a CD-ROM drive" : nullptr;
	}
	if (drive >= SCEMU_DRIVE_FLOPPY(0) && drive < SCEMU_DRIVE_FLOPPY(SCEMU_FLOPPY_DRIVES))
	{
		if (drive - SCEMU_DRIVE_FLOPPY(0) >= k.floppy_drives)
			return k.floppy_drives ? "the machine has no such floppy drive" : "the machine has no floppy drive";
		return kind == SCEMU_MEDIUM_FLOPPY || kind == SCEMU_MEDIUM_NONE ? nullptr : "a floppy drive takes a floppy";
	}
	if (drive == SCEMU_DRIVE_CARD)
	{
		if (!k.data_card || !k.data_card_kind || strcmp(k.data_card_kind, "SmartMedia"))
			return "the machine has no SmartMedia slot";
		return kind == SCEMU_MEDIUM_SMARTMEDIA || kind == SCEMU_MEDIUM_NONE ? nullptr : "the card slot takes a SmartMedia";
	}
	return "no such drive";
}

bool scemu_set_medium(scemu_t *m, int drive, scemu_medium_kind_t kind, const scemu_disk_t *disk)
{
	m->error = drive_fits(m, drive, kind);
	if (m->error)
		return false;
	if (kind == SCEMU_MEDIUM_NONE)
		disk = nullptr;
	Media media;
	if (disk)
		media = (Media){ disk->block_size, disk->blocks, disk->read_only, disk->read, disk->write, disk->user,
		                   reinterpret_cast<const Media::Track *>(disk->tracks), disk->track_count, disk->lead_out, disk->read_audio };
	m->error = drives_of(m).set_medium(drive, kind, disk ? &media : nullptr);
	return m->error == nullptr;
}

scemu_medium_kind_t scemu_medium(const scemu_t *m, int drive)
{
	return !drive_fits(m, drive, SCEMU_MEDIUM_NONE) ? drives_of(m).medium(drive) : SCEMU_MEDIUM_NONE;
}

static_assert(sizeof(scemu_track_t) == sizeof(Media::Track) && SCEMU_TRACK_DATA == MEDIA_TRACK_DATA
               && SCEMU_TRACK_EMPHASIS == MEDIA_TRACK_EMPHASIS, "a track is the same to the host and the drive");

static ScsiTarget *cd_drive(scemu_t *m, int drive)
{
	return drive >= 0 && drive < SCEMU_SCSI_IDS ? drives_of(m).cd_drive(drive) : nullptr;
}

size_t scemu_cd_audio(scemu_t *m, int drive, int16_t *out, size_t max_frames)
{
	ScsiTarget *t = cd_drive(m, drive);
	return t ? t->audio_frames(out, max_frames) : 0;
}

bool scemu_cd_status(scemu_t *m, int drive, scemu_cd_status_t *status)
{
	ScsiTarget *t = cd_drive(m, drive);
	if (!t || !t->present || !t->media.track_count || !t->media.read_audio)
		return false;
	status->state = (scemu_cd_state_t)t->cd_state(&status->sector);
	status->tracks = reinterpret_cast<const scemu_track_t *>(t->media.tracks);
	status->track_count = t->media.track_count;
	status->lead_out = t->media.lead_out;
	return true;
}

bool scemu_cd_play(scemu_t *m, int drive, uint32_t sector)
{
	ScsiTarget *t = cd_drive(m, drive);
	return t && t->cd_play(sector);
}

void scemu_cd_pause(scemu_t *m, int drive, bool paused)
{
	ScsiTarget *t = cd_drive(m, drive);
	if (t)
		t->cd_pause(paused);
}

void scemu_cd_stop(scemu_t *m, int drive)
{
	ScsiTarget *t = cd_drive(m, drive);
	if (t)
		t->cd_stop();
}

bool scemu_set_system_disk(scemu_t *m, const void *image, size_t size)
{
	m->error = drives_of(m).set_system_disk(image, size);
	return m->error == nullptr;
}

void scemu_set_cd_speed(scemu_t *m, int drive, unsigned speed)
{
	drives_of(m).set_cd_speed(drive, speed);
}

void *scemu_data_card_blank(const char *name, size_t *size)
{
	const int model = model_index(name);
	if (model < 0)
		return nullptr;
	if (row_of(model).smartmedia_mb)
		return smartmedia_blank(row_of(model).smartmedia_mb, size);
	if (!row_of(model).card_size)
		return nullptr;
	*size = row_of(model).card_size;
	void *card = calloc(1, *size);
	/* a model whose cards are formatted as they are made: its own format's image */
	const char *id = row_of(model).info.name;
	for (size_t i = 0; card && i < board::card_bundle_count; i++)
		if (!strcmp(board::card_bundle[i].name, id) && board::card_bundle[i].size == *size)
			memcpy(card, board::card_bundle[i].data, *size);
	return card;
}

void scemu_reset(scemu_t *m)
{
	board_reset(m);
}

uint64_t scemu_boot(scemu_t *m)
{
	const uint64_t start = m->board->frame();
	const uint64_t limit = start + BOOT_SECONDS * (uint64_t)m->board->sample_rate();
	do
		boot_frame(m);
	while (!m->board->idle() && m->board->frame() < limit);
	return (m->board->frame() - start) * (uint64_t)m->board->output_phases();
}

bool scemu_idle(const scemu_t *m)
{
	return m->board->idle();
}

/* a board that gives several samples a frame: a frame run where its first is due, the inputs given at each (input_at) */
static void process_phased(scemu_t *m, const int32_t *const in[SCEMU_MAX_INPUTS], int32_t *const out[SCEMU_MAX_OUTPUTS], size_t frames,
                           const int phases)
{
	board::Board &b = *m->board;
	board::Inputs *takes = b.inputs();
	const int pairs = b.output_count();
	const int inputs = scemu_input_count(m);
	m->process_from = b.frame();
	for (size_t n = 0; n < frames; n++)
	{
		if (m->phase >= phases)
			m->phase = 0;
		for (int pair = 0; pair < inputs; pair++)
		{
			const int32_t *s = in && in[pair] ? in[pair] + 2 * n : nullptr;
			const int8_t l = m->routed ? m->route[pair][0] : 0, r = m->routed ? m->route[pair][1] : 1;
			takes->input_at(pair, s && l >= 0 ? s[l] : 0, s && r >= 0 ? s[r] : 0, m->phase);
		}
		if (!m->phase)
			b.run_frame();
		for (int pair = 0; pair < pairs; pair++)
		{
			if (!out[pair])
				continue;
			const int32_t l = b.output_at(pair, 0, m->phase), r = b.output_at(pair, 1, m->phase);
			if (m->out_mixed && m->out_mix[pair].on)
			{
				const auto &g = m->out_mix[pair].gain;
				out[pair][2 * n] = (int32_t)lrint(g[0][0] * l + g[0][1] * r);
				out[pair][2 * n + 1] = (int32_t)lrint(g[1][0] * l + g[1][1] * r);
			}
			else
			{
				out[pair][2 * n] = l;
				out[pair][2 * n + 1] = r;
			}
		}
		m->phase++;
	}
	if (m->phase >= phases)
		m->phase = 0;
}

/* the board's frame that the output's frame `offset` from the next falls in */
static uint64_t board_frame_at(const scemu_t *m, uint32_t offset)
{
	const uint64_t frame = m->board->frame();
	const int phases = m->board->output_phases();
	if (phases == 1)
		return frame + offset;
	const uint64_t at = m->phase ? (frame - 1) * phases + m->phase : frame * phases;
	return (at + offset) / phases;
}

void scemu_process(scemu_t *m, const int32_t *const in[SCEMU_MAX_INPUTS], int32_t *const out[SCEMU_MAX_OUTPUTS], size_t frames)
{
	board::Board &b = *m->board;
	const int phases = b.output_phases();
	if (phases > 1)
	{
		process_phased(m, in, out, frames, phases);
		return;
	}
	m->phase = 0;
	board::Inputs *takes = b.inputs();
	const int pairs = b.output_count();
	const int inputs = scemu_input_count(m);
	m->process_from = b.frame();
	for (size_t n = 0; n < frames; n++)
	{
		for (int pair = 0; pair < inputs; pair++)
		{
			const int32_t *s = in && in[pair] ? in[pair] + 2 * n : nullptr;
			if (s && m->routed)
			{
				const int8_t l = m->route[pair][0], r = m->route[pair][1];
				takes->input(pair, l < 0 ? 0 : s[l], r < 0 ? 0 : s[r]);
			}
			else
				takes->input(pair, s ? s[0] : 0, s ? s[1] : 0);
		}
		b.run_frame();
		for (int pair = 0; pair < pairs; pair++)
		{
			if (!out[pair])
				continue;
			const int32_t l = b.output(pair, 0), r = b.output(pair, 1);
			if (m->out_mixed && m->out_mix[pair].on)
			{
				const auto &g = m->out_mix[pair].gain;
				out[pair][2 * n] = (int32_t)lrint(g[0][0] * l + g[0][1] * r);
				out[pair][2 * n + 1] = (int32_t)lrint(g[1][0] * l + g[1][1] * r);
			}
			else
			{
				out[pair][2 * n] = l;
				out[pair][2 * n + 1] = r;
			}
		}
	}
}

void scemu_render(scemu_t *m, int32_t *const out[SCEMU_MAX_OUTPUTS], size_t frames)
{
	scemu_process(m, nullptr, out, frames);
}

bool scemu_midi_write(scemu_t *m, int port, const uint8_t *bytes, size_t count, uint32_t frame_offset)
{
	MidiQueue *q = m->board->midi();
	static_assert(SCEMU_MIDI_WRITE_MAX == core::MIDI_QUEUE_SIZE - MIDI_MAP_MAX_OUT);
	/* a mapped byte may become several */
	const size_t room = q->room(port), slack = m->map.map ? MIDI_MAP_MAX_OUT : 0;
	if (room < slack || room - slack < count)
		return false;
	const uint32_t frame = (uint32_t)board_frame_at(m, frame_offset);
	if (!m->map.map)
	{
		for (size_t n = 0; n < count; n++)
			q->push(port, bytes[n], frame);
		return true;
	}
	uint8_t out[MIDI_MAP_MAX_OUT];
	for (size_t n = 0; n < count; n++)
	{
		const size_t len = m->map.filter(port, bytes[n], out);
		for (size_t i = 0; i < len; i++)
			q->push(port, out[i], frame);
	}
	return true;
}

void scemu_set_map(scemu_t *m, scemu_map_t map)
{
	if (!row_of(m->model).maps)
		return;
	m->map.reset(map);
	if (map == SCEMU_MAP_NATIVE)
		return;
	MidiQueue *q = m->board->midi();
	const uint32_t frame = m->board->frame();
	uint8_t out[MIDI_MAP_MAX_OUT];
	for (int port = 0; port < MIDI_MAP_PORTS; port++)
	{
		const size_t len = m->map.preset(port, out);
		for (size_t i = 0; i < len; i++)
			q->push(port, out[i], frame);
	}
}

scemu_map_t scemu_map(const scemu_t *m)
{
	return (scemu_map_t)m->map.map;
}

size_t scemu_map_selection(scemu_map_t map, uint8_t *out, size_t size)
{
	uint8_t bytes[MIDI_MAP_MAX_OUT];
	MidiMap f;
	if (map == SCEMU_MAP_NATIVE)
		return 0;
	f.reset(map);
	const size_t n = f.preset(0, bytes);
	if (n > size)
		return 0;
	memcpy(out, bytes, n);
	return n;
}

void scemu_set_computer_switch(scemu_t *m, scemu_computer_switch_t sw)
{
	m->computer_switch = sw;
	m->board->set_computer_switch(sw);
}

void scemu_set_midi_rate(scemu_t *m, uint32_t baud)
{
	m->board->midi()->baud = baud;
}

bool scemu_midi_due(const scemu_t *m, int port, uint32_t frame_offset)
{
	const MidiQueue *q = m->board->midi();
	return q->backlog(port) <= (uint64_t)frame_offset / m->board->output_phases() + q->byte_units / 100;
}

uint32_t scemu_midi_rate(const scemu_t *m)
{
	return m->board->midi()->baud;
}

const scemu_midi_port_t *scemu_midi_inputs(const scemu_t *m, int *count)
{
	if (count)
		*count = info_of(m->model).midi_input_count;
	return info_of(m->model).midi_inputs;
}

const scemu_midi_port_t *scemu_midi_outputs(const scemu_t *m, int *count)
{
	if (count)
		*count = info_of(m->model).midi_output_count;
	return info_of(m->model).midi_outputs;
}

static void midi_out_filter(int port, const uint8_t *bytes, size_t count, void *user)
{
	scemu_t *m = static_cast<scemu_t *>(user);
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
	m->board->set_midi_out(fn ? midi_out_filter : nullptr, m);
}

void scemu_set_active_sensing(scemu_t *m, bool on)
{
	m->active_sensing = on;
	m->board->set_active_sensing(on);
}

bool scemu_active_sensing(const scemu_t *m)
{
	return m->active_sensing;
}

bool scemu_set_analog(scemu_t *m, bool on, int variant)
{
	analog::Stage *stage = m->board->analog();
	if (!stage || !stage->circuit)
	{
		m->error = "the model has no analog output stage";
		return false;
	}
	if (!stage->set(on, variant))
	{
		m->error = "no such variant of the analog output stage";
		return false;
	}
	return true;
}

bool scemu_analog(const scemu_t *m, int *variant)
{
	const analog::Stage *stage = m->board->analog();
	const bool has = stage && stage->circuit;
	if (variant)
		*variant = has ? stage->variant : 0;
	return has && stage->on;
}

void scemu_button(scemu_t *m, scemu_button_t button, bool down)
{
	m->board->button(button, down);
}

uint32_t scemu_leds(const scemu_t *m)
{
	return m->board->leds();
}

void scemu_led_levels(const scemu_t *m, uint8_t *levels, int count)
{
	m->board->led_levels(levels, count > 64 ? 64 : count);
}

const scemu_lcd_t *scemu_lcd(scemu_t *m)
{
	static const scemu_lcd_t none = {};
	const scemu_lcd_t *lcd = m->board->lcd();
	return lcd ? lcd : &none;
}

void scemu_lcd_ack(scemu_t *m)
{
	m->board->lcd_ack();
}

void scemu_lcd_text(scemu_t *m, char line1[41], char line2[41])
{
	lcd_text(scemu_lcd(m), line1, line2);
}

scemu_display_kind_t scemu_display_kind(const scemu_t *m)
{
	return m->board->display_kind();
}

bool scemu_bitmap(scemu_t *m, uint8_t frame[SCEMU_BITMAP_PIXELS])
{
	return m->board->bitmap(frame);
}

uint32_t scemu_bitmap_generation(const scemu_t *m)
{
	return m->board->bitmap_generation();
}

bool scemu_backlight(const scemu_t *m)
{
	return m->board->backlight();
}

int scemu_segments(const scemu_t *m, uint8_t *digits, int max)
{
	return m->board->segments(digits, max);
}

void scemu_bitmap_size(const scemu_t *m, int *width, int *height)
{
	const core::Size s = m->board->bitmap_size();
	*width = s.width;
	*height = s.height;
}

const scemu_video_output_t *scemu_video_outputs(const scemu_t *m, int *count)
{
	int n = 0;
	const board::Video *video = m->board->video();
	const scemu_video_output_t *outputs = video ? video->video_outputs(&n) : nullptr;
	if (count)
		*count = outputs ? n : 0;
	return n ? outputs : nullptr;
}

int scemu_video_count(const scemu_t *m)
{
	int n;
	scemu_video_outputs(m, &n);
	return n;
}

bool scemu_set_ext_port(scemu_t *m, scemu_ext_port_t device)
{
	m->error = ext_of(m).set_ext_port(device);
	return m->error == nullptr;
}

scemu_ext_port_t scemu_ext_port(const scemu_t *m)
{
	return ext_of(m).ext_port_device();
}

void scemu_mouse(scemu_t *m, int dx, int dy, unsigned buttons)
{
	ext_of(m).mouse(dx, dy, buttons);
}

bool scemu_pointer(scemu_t *m, int output, int x, int y)
{
	return ext_of(m).pointer_set(output, x, y);
}

bool scemu_pointer_position(scemu_t *m, int *output, int *x, int *y)
{
	const std::optional<board::PointerAt> p = ext_of(m).pointer_get();
	if (!p)
		return false;
	*output = p->output;
	*x = p->x;
	*y = p->y;
	return true;
}

void scemu_remote_key(scemu_t *m, scemu_remote_key_t key, bool down)
{
	ext_of(m).remote_key(key, down);
}

void scemu_remote_dial(scemu_t *m, int steps)
{
	ext_of(m).remote_dial(steps);
}

uint32_t scemu_remote_leds(const scemu_t *m)
{
	return ext_of(m).remote_leds();
}

static void drive_event(void *user, int drive, scemu_drive_event_t event, bool disk, uint64_t frame)
{
	scemu_t *m = static_cast<scemu_t *>(user);
	if (m->drive_fn)
		m->drive_fn(m->drive_user, drive, event, disk, frame > m->process_from ? (uint32_t)(frame - m->process_from) : 0);
}

void scemu_set_drive_events(scemu_t *m, scemu_drive_event_fn fn, void *user)
{
	m->drive_fn = fn;
	m->drive_user = user;
	drives_of(m).set_drive_events(fn ? drive_event : nullptr, m);
}

void scemu_set_boot_hook(scemu_t *m, void (*hook)(void *user), void *user)
{
	m->boot_hook = hook;
	m->boot_user = user;
}

/* ---------------------------------------------------------------- USB */

bool scemu_usb_port(const scemu_t *m)
{
	return m->board->usb_port() != nullptr;
}

bool scemu_usb_plug(scemu_t *m, bool in)
{
	UsbHost *h = m->board->usb_port();
	m->error = h ? nullptr : "the machine has no USB port the library models";
	if (h)
		h->plug(in);
	return h != nullptr;
}

bool scemu_usb_plugged(const scemu_t *m)
{
	const UsbHost *h = m->board->usb_port();
	return h && h->plugged();
}

bool scemu_usb_function(const scemu_t *m, scemu_usb_function_t *out)
{
	const UsbHost *h = m->board->usb_port();
	if (!h || h->function().kind == SCEMU_USB_NONE)
		return false;
	if (out)
		*out = h->function();
	return true;
}

bool scemu_usb_storage_read(scemu_t *m, uint64_t block, uint32_t count, void *data)
{
	UsbHost *h = m->board->usb_port();
	return h && h->storage_read(block, count, data);
}

bool scemu_usb_storage_write(scemu_t *m, uint64_t block, uint32_t count, const void *data)
{
	UsbHost *h = m->board->usb_port();
	return h && h->storage_write(block, count, data);
}

bool scemu_usb_storage_eject(scemu_t *m)
{
	UsbHost *h = m->board->usb_port();
	return h && h->storage_eject();
}

scemu_usb_job_t scemu_usb_job(const scemu_t *m, uint32_t *blocks_done)
{
	const UsbHost *h = m->board->usb_port();
	if (!h)
	{
		if (blocks_done)
			*blocks_done = 0;
		return SCEMU_USB_IDLE;
	}
	return h->job(blocks_done);
}

void scemu_usb_cancel(scemu_t *m)
{
	if (UsbHost *h = m->board->usb_port())
		h->cancel();
}

/* ---------------------------------------------------------------- the SCSI host */

bool scemu_scsi_host(const scemu_t *m)
{
	return m->board->scsi_host() != nullptr;
}

bool scemu_scsi_host_attach(scemu_t *m, int id)
{
	ScsiHost *h = m->board->scsi_host();
	if (!h)
		m->error = "the machine has no SCSI bus the library's host reaches";
	else if (id < -1 || id >= SCEMU_SCSI_IDS)
		m->error = "a SCSI ID is 0 to 7";
	else if (h->busy())
		m->error = "a command is under way";
	else if (id >= 0 && drives_of(m).medium(id) != SCEMU_MEDIUM_NONE)
		m->error = "a unit of the machine's is at that ID";
	else
	{
		h->set_id(id);
		m->error = nullptr;
		return true;
	}
	return false;
}

int scemu_scsi_host_id(const scemu_t *m)
{
	const ScsiHost *h = m->board->scsi_host();
	return h ? h->id : -1;
}

bool scemu_scsi_host_submit(scemu_t *m, int target, const uint8_t *cdb, size_t cdb_len, const void *out, size_t out_len,
                            void *in, size_t in_cap, unsigned flags)
{
	ScsiHost *h = m->board->scsi_host();
	return h && h->submit(target, cdb, cdb_len, (const uint8_t *)out, out_len, (uint8_t *)in, in_cap, flags);
}

bool scemu_scsi_host_poll(const scemu_t *m, scemu_scsi_result_t *r)
{
	const ScsiHost *h = m->board->scsi_host();
	scemu_scsi_result_t got = {};
	got.status = -1;
	if (h && h->state != ScsiHost::IDLE)
	{
		got.done = h->state == ScsiHost::DONE;
		got.status = h->status;
		got.message = h->message;
		memcpy(got.sense, h->sense, sizeof(got.sense));
		got.sense_len = h->sense_len;
		got.in_len = h->in_len;
		got.error = (scemu_scsi_error_t)h->error;
	}
	if (r)
		*r = got;
	return got.done;
}

bool scemu_scsi_host_run(scemu_t *m, double seconds, scemu_scsi_result_t *r)
{
	const uint32_t rate = scemu_sample_rate(m);
	uint64_t left = (uint64_t)(seconds * (rate ? rate : 44100));
	int32_t *const none[SCEMU_MAX_OUTPUTS] = { nullptr };
	ScsiHost *h = m->board->scsi_host();
	while (h && h->busy() && left)
	{
		const size_t n = left < 64 ? (size_t)left : 64;
		scemu_render(m, none, n);
		left -= n;
	}
	return scemu_scsi_host_poll(m, r);
}

static bool video_output(const scemu_t *m, int output)
{
	return output >= 0 && output < scemu_video_count(m);
}

void scemu_video_size(const scemu_t *m, int output, int *width, int *height)
{
	const core::Size s = video_output(m, output) ? m->board->video()->video_size(output) : core::Size{};
	*width = s.width;
	*height = s.height;
}

bool scemu_video(scemu_t *m, int output, uint8_t *rgba, size_t size)
{
	int width, height;
	scemu_video_size(m, output, &width, &height);
	if (!width || !height || size < (size_t)width * (size_t)height * 4)
		return false;
	m->board->video()->video(output, rgba);
	return true;
}

uint32_t scemu_video_generation(const scemu_t *m, int output)
{
	return video_output(m, output) ? m->board->video()->video_generation(output) : 0;
}

void scemu_dial(scemu_t *m, int steps)
{
	m->board->dial(steps);
}

void scemu_knob(scemu_t *m, int knob, int steps)
{
	m->board->knob(knob, steps);
}

int scemu_knob_count(const scemu_t *m)
{
	return m->board->knob_count();
}

void scemu_panel_control(scemu_t *m, int number, int value)
{
	m->board->control_set(number, value < 0 ? 0 : value > 1023 ? 1023 : value);
}

int scemu_panel_control_value(const scemu_t *m, int number)
{
	return m->board->control_get(number);
}

bool scemu_memory_damaged(const scemu_t *m)
{
	if (!m->board->has_factory_reset())
		return m->blank;
	return m->board->memory_damaged();
}

bool scemu_factory_reset(scemu_t *m)
{
	return m->board->has_factory_reset() ? m->board->factory_reset() : power_cycle(m);
}

bool scemu_clear_memory(scemu_t *m)
{
	if (m->board->has_clear_memory())
		return m->board->clear_memory();
	const size_t size = m->board->nvram_size();
	std::unique_ptr<uint8_t[]> blank(size ? new (std::nothrow) uint8_t[size]() : nullptr);
	return blank && scemu_nvram_set(m, blank.get(), size);
}

bool scemu_save_start_up(scemu_t *m, bool usb)
{
	return m->board->save_start_up(usb);
}

static std::unique_ptr<StateRegistry> registry(const scemu_t *m)
{
	std::unique_ptr<StateRegistry> reg(new (std::nothrow) StateRegistry);
	if (!reg)
		return nullptr;
	reg->begin(SCEMU_STATE_MODEL_BASE + row_of(m->model).state, m->board->rom_id(), m->board->frame());
	m->board->state_register(reg.get());
	return reg;
}

/* a state holds no part of the SCSI host: none is taken while it has a command under way */
static bool host_quiet(const scemu_t *m)
{
	const ScsiHost *h = m->board->scsi_host();
	return !h || !h->busy();
}

size_t scemu_state_size(const scemu_t *m)
{
	if (!host_quiet(m))
		return 0;
	std::unique_ptr<StateRegistry> reg = registry(m);
	return reg ? reg->size() : 0;
}

size_t scemu_state_save(const scemu_t *m, void *buffer, size_t size)
{
	if (!host_quiet(m))
		return 0;
	std::unique_ptr<StateRegistry> reg = registry(m);
	return reg ? reg->save(buffer, size) : 0;
}

bool scemu_state_load(scemu_t *m, const void *buffer, size_t size)
{
	std::unique_ptr<StateRegistry> reg = registry(m);
	if (!reg)
		return false;
	const bool ok = reg->load(buffer, size);
	if (ok)
		if (ScsiHost *h = m->board->scsi_host())
			h->abort();
	analog_rest(m);
	if (ok && m->map.map)
		scemu_set_map(m, (scemu_map_t)m->map.map);
	return ok;
}

bool scemu_state_info(const void *buffer, size_t size, const char **model, uint64_t *rom_id, uint64_t *frame)
{
	uint32_t m;
	if (!StateRegistry::peek(buffer, size, &m, rom_id, frame) || m < SCEMU_STATE_MODEL_BASE)
		return false;
	for (int n = 0; n < models().count; n++)
		if (row_of(n).state == m - SCEMU_STATE_MODEL_BASE && row_of(n).type)
		{
			if (model)
				*model = info_of(n).name;
			return true;
		}
	return false;
}

uint64_t scemu_rom_id(const scemu_t *m)
{
	return m->board->rom_id();
}

size_t scemu_nvram_size(const scemu_t *m)
{
	return m->board->nvram_size();
}

bool scemu_nvram_fits(const scemu_t *m, size_t size)
{
	return m->board->nvram_fits(size);
}

size_t scemu_nvram_get(const scemu_t *m, void *buffer, size_t size)
{
	return m->board->nvram_get(buffer, size);
}

bool scemu_nvram_set(scemu_t *m, const void *buffer, size_t size)
{
	if (!m->board->nvram_set(buffer, size))
		return false;
	if (m->board->has_factory_reset())
		return true;
	const uint8_t *bytes = static_cast<const uint8_t *>(buffer);
	m->blank = true;
	for (size_t n = 0; n < size && m->blank; n++)
		m->blank = bytes[n] == 0;
	if (!m->blank)
		forget_fresh(m);
	return true;
}

void scemu_nvram_mame_order(const scemu_t *m, void *buffer, size_t size)
{
	uint8_t *d = static_cast<uint8_t *>(buffer);
	if (row_of(m->model).nvram_bytes)
		return;
	if (row_of(m->model).nvram_words)
	{
		for (size_t n = 0; n + 2 <= size; n += 2)
		{
			const uint8_t t = d[n];
			d[n] = d[n + 1];
			d[n + 1] = t;
		}
		return;
	}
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
	m->board->read(space, address, static_cast<uint8_t *>(buffer), count, width);
}

void scemu::scemu_peek_cpu(const Sh2 *cpu, uint32_t address, uint8_t *buffer, size_t count)
{
	for (size_t n = 0; n < count; n++)
	{
		const uint32_t a = address + (uint32_t)n;
		for (int r = 0; r < cpu->region_count; r++)
		{
			const Sh2::Region *g = &cpu->regions[r];
			if (a - g->base < g->size)
			{
				buffer[n] = g->data[a - g->base];
				break;
			}
		}
	}
}
