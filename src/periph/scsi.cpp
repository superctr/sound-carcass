#include <algorithm>
#include <type_traits>
#include <cstring>
#include "periph/scsi.h"
#include "core/state.h"

namespace scemu::periph
{

static_assert(std::is_standard_layout_v<ScsiTarget> && std::is_trivially_copyable_v<ScsiTarget>, "the chip is plain data");
using namespace scemu::core;


enum
{
	STATUS_GOOD = 0x00,
	STATUS_CHECK = 0x02
};

enum
{
	KEY_NONE = 0x0,
	KEY_NOT_READY = 0x2,
	KEY_MEDIUM_ERROR = 0x3,
	KEY_ILLEGAL = 0x5,
	KEY_UNIT_ATTENTION = 0x6,
	KEY_PROTECT = 0x7
};

constexpr uint32_t CD_BYTES_PER_SPEED = 153600u;
constexpr uint32_t CD_READ_DELAY_NS = 100000u;
constexpr uint32_t CD_BUS_NS = 100u;
constexpr uint32_t CD_SEEK_NS = 100000000u;
constexpr uint32_t CD_BUFFER_BYTES = 256u << 10;
constexpr uint32_t FORMAT_NS = 2000000000u;

static const char VENDOR[8] = { 'X', 'V', 'E', 'M', 'U', ' ', ' ', ' ' };
static const char PRODUCT_DISK[16] = { 'H', 'A', 'R', 'D', ' ', 'D', 'I', 'S', 'K', ' ', ' ', ' ', ' ', ' ', ' ', ' ' };
static const char PRODUCT_CD[16] = { 'C', 'D', '-', 'R', 'O', 'M', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ' };
static const char REVISION[4] = { '1', '.', '0', ' ' };

void ScsiTarget::set_identity(const char *text)
{
	std::ranges::fill(identity, 0);
	for (size_t k = 0; text && text[k] && k < sizeof(identity); k++)
		identity[k] = text[k];
}

static void mode_defaults(ScsiTarget *t)
{
	t->logical = 0;
	t->mode.fill(0);
	if (t->drive && t->drive->pages)
		memcpy(t->mode.data(), t->drive->pages, std::min(t->drive->pages_size, t->mode.size()));
}

void ScsiTarget::set_drive(const ScsiDrive *answers)
{
	if (answers == drive)
		return;
	drive = answers;
	mode_defaults(this);
}

void ScsiTarget::restored()
{
	const uint32_t size = media.block_size;
	if (!present || !logical || logical > size || size % logical)
		logical = 0;
	if (!drive || !drive->pages)
	{
		mode.fill(0);
		return;
	}
	const size_t n = std::min(drive->pages_size, mode.size());
	for (size_t k = 0; k < mode.size(); k++)
	{
		const uint8_t fixed = k < n ? (uint8_t)~drive->changeable[k] : 0xff;
		const uint8_t want = k < n ? drive->pages[k] : 0;
		if ((mode[k] & fixed) != (want & fixed))
		{
			const uint32_t keep = logical;
			mode_defaults(this);
			logical = keep;
			return;
		}
	}
}

void ScsiTarget::init(ScsiTarget::Kind unit_kind)
{
	*this = ScsiTarget{};
	kind = unit_kind;
	audio = SCSI_AUDIO_NONE;
	if (unit_kind == ScsiTarget::Kind::CDROM)
	{
		set_speed(2);
		read_delay_ns = CD_READ_DELAY_NS;
		bus_ns = CD_BUS_NS;
		seek_ns = CD_SEEK_NS;
		buffer_bytes = CD_BUFFER_BYTES;
	}
	reset();
}

void ScsiTarget::set_speed(unsigned speed)
{
	if (kind == ScsiTarget::Kind::CDROM && speed)
		byte_ns = 1000000000u / ((uint64_t)CD_BYTES_PER_SPEED * speed);
}

const char *ScsiTarget::insert(const Media *medium, bool changed)
{
	audio = SCSI_AUDIO_NONE;
	play_frame = play_end = heard = 0;
	if (!medium)
	{
		memset(&media, 0, sizeof(media));
		present = false;
		return nullptr;
	}
	const uint32_t want = kind == ScsiTarget::Kind::CDROM ? 2048u : 512u;
	if (medium->block_size != want)
		return kind == ScsiTarget::Kind::CDROM ? "a CD-ROM's blocks are 2048 bytes" : "a disk's blocks are 512 bytes";
	if (!medium->read || !medium->blocks)
		return "the disk has no blocks to read";
	media = *medium;
	if (kind == ScsiTarget::Kind::CDROM || !media.write)
		media.read_only = true;
	present = true;
	if (changed && kind == ScsiTarget::Kind::CDROM)
	{
		opened = 2;
		head = next = kept = 0;
		head_ns = now_ns + seek_ns;
	}
	return nullptr;
}

void ScsiTarget::reset()
{
	if (audio == SCSI_AUDIO_PLAYING || audio == SCSI_AUDIO_PAUSED)
		audio = SCSI_AUDIO_NONE;
	phase = ScsiTarget::Phase::BUS_FREE;
	cdb_count = 0;
	status = STATUS_GOOD;
	sense_key = KEY_NONE;
	asc = ascq = 0;
	length = position = 0;
	blocks_left = 0;
	writing = false;
	first_byte = false;
	format_end_ns = 0;
	mode_defaults(this);
}

static bool formatting(const ScsiTarget *t)
{
	return t->format_end_ns > t->now_ns;
}

static unsigned cdb_length(const ScsiTarget *t, uint8_t op)
{
	if (t->drive && t->drive->group6_length && (op >> 5) == 6)
		return t->drive->group6_length;
	switch (op >> 5)
	{
	case 0: return 6;
	case 1:
	case 2: return 10;
	case 5: return 12;
	default: return 6;
	}
}

static void finish(ScsiTarget *t, uint8_t status)
{
	t->status = status;
	t->phase = ScsiTarget::Phase::STATUS;
}

static void good(ScsiTarget *t)
{
	t->sense_key = KEY_NONE;
	t->asc = t->ascq = 0;
	finish(t, STATUS_GOOD);
}

static void check(ScsiTarget *t, uint8_t key, uint8_t asc, uint8_t ascq)
{
	t->sense_key = key;
	t->asc = asc;
	t->ascq = ascq;
	finish(t, STATUS_CHECK);
}

static void format_start(ScsiTarget *t, bool immediate)
{
	t->format_start_ns = t->now_ns;
	t->format_end_ns = t->now_ns + FORMAT_NS;
	t->format_immediate = immediate;
	good(t);
}

static void reply(ScsiTarget *t, uint32_t length, uint32_t allocation)
{
	t->length = length < allocation ? length : allocation;
	t->position = 0;
	t->blocks_left = 0;
	t->sense_key = KEY_NONE;
	t->asc = t->ascq = 0;
	if (t->length)
	{
		t->phase = ScsiTarget::Phase::DATA_IN;
		t->first_byte = true;
	}
	else
		finish(t, STATUS_GOOD);
}

static void receive(ScsiTarget *t, uint32_t length)
{
	t->length = length;
	t->position = 0;
	if (length)
	{
		t->phase = ScsiTarget::Phase::DATA_OUT;
		t->first_byte = true;
	}
	else
		good(t);
}

static uint32_t block_length(const ScsiTarget *t)
{
	return t->logical ? t->logical : t->media.block_size;
}

static uint64_t block_count(const ScsiTarget *t)
{
	return t->logical ? t->media.blocks * (t->media.block_size / t->logical) : t->media.blocks;
}

static bool load_block(ScsiTarget *t)
{
	const uint32_t per = t->present ? t->media.block_size / block_length(t) : 0;
	if (!per || !t->media.read(t->media.user, t->block / per, 1, t->buffer.data()))
	{
		check(t, KEY_MEDIUM_ERROR, 0x11, 0x00);
		return false;
	}
	if (per > 1)
		memmove(t->buffer.data(), t->buffer.data() + (t->block % per) * t->logical, t->logical);
	t->length = block_length(t);
	t->position = 0;
	return true;
}

static void put_be(uint8_t *p, uint64_t v, unsigned n)
{
	for (unsigned i = 0; i < n; i++)
		p[i] = v >> (8 * (n - 1 - i));
}

static uint32_t get_be(const uint8_t *p, unsigned n)
{
	uint32_t v = 0;
	for (unsigned i = 0; i < n; i++)
		v = (v << 8) | p[i];
	return v;
}

static uint64_t drive_head(const ScsiTarget *t)
{
	if (t->now_ns <= t->head_ns)
		return t->head;
	const uint64_t read = t->head + (t->now_ns - t->head_ns) / t->byte_ns;
	const uint64_t full = t->next + t->buffer_bytes;
	return read < full ? read : full;
}

static void transfer(ScsiTarget *t, uint64_t block, uint32_t count, bool write)
{
	if (!t->present)
	{
		check(t, KEY_NOT_READY, 0x3a, 0x00);
		return;
	}
	if (block > block_count(t) || count > block_count(t) - block)
	{
		check(t, KEY_ILLEGAL, 0x21, 0x00);
		return;
	}
	if (write && t->media.read_only)
	{
		check(t, KEY_PROTECT, 0x27, 0x00);
		return;
	}
	if (!count)
	{
		good(t);
		return;
	}
	t->block = block;
	t->blocks_left = count;
	t->writing = write;
	if (write)
	{
		receive(t, block_length(t));
		return;
	}
	if (load_block(t))
	{
		t->phase = ScsiTarget::Phase::DATA_IN;
		t->first_byte = true;
		if (t->kind == ScsiTarget::Kind::CDROM && t->byte_ns)
		{
			const uint64_t from = block * block_length(t);
			const uint64_t at = drive_head(t);
			const uint64_t kept = t->next > t->buffer_bytes && t->next - t->buffer_bytes > t->kept ? t->next - t->buffer_bytes : t->kept;
			if (from < kept || from > at)
			{
				t->head = from;
				t->head_ns = t->now_ns + t->seek_ns;
				t->kept = from;
			}
			else
				t->kept = kept;
			t->next = from;
		}
	}
}

static void inquiry(ScsiTarget *t)
{
	uint8_t *r = t->buffer.data();
	memset(r, 0, 36);
	if (t->cdb[1] >> 5)
		r[0] = 0x7f;
	else
		r[0] = t->kind == ScsiTarget::Kind::CDROM ? 0x05 : 0x00;
	r[1] = t->kind == ScsiTarget::Kind::CDROM ? 0x80 : 0x00;
	r[2] = 0x02;
	r[3] = 0x02;
	r[4] = 31;
	memcpy(r + 8, VENDOR, 8);
	memcpy(r + 16, t->kind == ScsiTarget::Kind::CDROM ? PRODUCT_CD : PRODUCT_DISK, 16);
	if (t->identity[0])
		memcpy(r + 8, t->identity, sizeof(t->identity));
	memcpy(r + 32, REVISION, 4);
	if (t->drive)
	{
		r[2] = r[3] = t->drive->version;
		memcpy(r + 8, t->drive->identity, sizeof(t->drive->identity));
		memcpy(r + 32, t->drive->revision, sizeof(t->drive->revision));
	}
	reply(t, 36, t->cdb[4]);
}

static void request_sense(ScsiTarget *t)
{
	uint8_t *r = t->buffer.data();
	const uint8_t key = t->sense_key, asc = t->asc, ascq = t->ascq;
	memset(r, 0, 18);
	r[0] = 0x70;
	r[2] = key;
	r[7] = 10;
	r[12] = asc;
	r[13] = ascq;
	if (formatting(t))
	{
		r[2] = KEY_NOT_READY;
		r[12] = r[13] = 0x04;
		r[15] = 0x80;
		put_be(r + 16, (t->now_ns - t->format_start_ns) * 0x10000u / FORMAT_NS, 2);
	}
	reply(t, 18, t->cdb[4]);
}

static void drive_mode_sense(ScsiTarget *t)
{
	const ScsiDrive *d = t->drive;
	const uint8_t code = t->cdb[2] & 0x3f;
	const uint8_t control = t->cdb[2] >> 6;
	const uint8_t *source = control == 1 ? d->changeable : control == 2 ? d->pages : t->mode.data();
	uint8_t *r = t->buffer.data();
	memset(r, 0, 12);
	r[3] = 8;
	put_be(r + 9, t->present ? block_length(t) : SCSI_BLOCK_MAX, 3);
	uint32_t n = 12;
	bool found = false;
	for (size_t p = 0; p + 2 <= d->pages_size; p += 2u + d->pages[p + 1])
	{
		if (code != 0x3f && code != d->pages[p])
			continue;
		const uint32_t size = 2u + d->pages[p + 1];
		r[n] = d->pages[p];
		r[n + 1] = d->pages[p + 1];
		memcpy(r + n + 2, source + p + 2, size - 2);
		n += size;
		found = true;
	}
	if (!found)
	{
		check(t, KEY_ILLEGAL, 0x24, 0x00);
		return;
	}
	r[0] = (uint8_t)(n - 1);
	reply(t, n, t->cdb[4]);
}

static void mode_sense(ScsiTarget *t)
{
	if (t->drive && t->drive->pages)
	{
		drive_mode_sense(t);
		return;
	}
	uint8_t *r = t->buffer.data();
	memset(r, 0, 12);
	r[0] = 11;
	r[2] = t->media.read_only ? 0x80 : 0x00;
	r[3] = 8;
	const uint64_t blocks = t->media.blocks > 0xffffff ? 0xffffff : t->media.blocks;
	put_be(r + 5, blocks, 3);
	put_be(r + 9, t->present ? t->media.block_size : 0, 3);
	reply(t, 12, t->cdb[4]);
}

static void read_capacity(ScsiTarget *t)
{
	if (!t->present)
	{
		check(t, KEY_NOT_READY, 0x3a, 0x00);
		return;
	}
	const uint64_t last = block_count(t) - 1;
	put_be(t->buffer.data(), last > 0xffffffffu ? 0xffffffffu : last, 4);
	put_be(t->buffer.data() + 4, block_length(t), 4);
	reply(t, 8, 8);
}

static void put_address(uint8_t *p, uint64_t lba, bool msf)
{
	if (!msf)
	{
		put_be(p, lba, 4);
		return;
	}
	const uint64_t frames = lba + 150;
	p[0] = 0;
	p[1] = frames / (75 * 60);
	p[2] = frames / 75 % 60;
	p[3] = frames % 75;
}

static void read_toc(ScsiTarget *t)
{
	if (!t->present)
	{
		check(t, KEY_NOT_READY, 0x3a, 0x00);
		return;
	}
	const bool msf = (t->cdb[1] & 0x02) != 0;
	const uint8_t track = t->cdb[6];
	if (t->media.track_count)
	{
		const Media::Track *tr = t->media.tracks;
		const unsigned count = t->media.track_count < 99 ? t->media.track_count : 99;
		if (track > tr[count - 1].number && track != 0xaa)
		{
			check(t, KEY_ILLEGAL, 0x24, 0x00);
			return;
		}
		uint8_t *r = t->buffer.data();
		uint32_t n = 4;
		memset(r, 0, 4 + 8 * 100);
		r[2] = tr[0].number;
		r[3] = tr[count - 1].number;
		for (unsigned k = 0; k < count; k++)
			if (tr[k].number >= track && track != 0xaa)
			{
				r[n + 1] = 0x10 | tr[k].control;
				r[n + 2] = tr[k].number;
				put_address(r + n + 4, tr[k].start, msf);
				n += 8;
			}
		r[n + 1] = 0x10 | tr[count - 1].control;
		r[n + 2] = 0xaa;
		put_address(r + n + 4, t->media.lead_out, msf);
		n += 8;
		put_be(r, n - 2, 2);
		reply(t, n, get_be(t->cdb + 7, 2));
		return;
	}
	if (track > 1 && track != 0xaa)
	{
		check(t, KEY_ILLEGAL, 0x24, 0x00);
		return;
	}
	uint8_t *r = t->buffer.data();
	uint32_t n = 4;
	memset(r, 0, 20);
	r[2] = 1;
	r[3] = 1;
	if (track <= 1)
	{
		r[n + 1] = 0x14;
		r[n + 2] = 1;
		put_address(r + n + 4, 0, msf);
		n += 8;
	}
	r[n + 1] = 0x14;
	r[n + 2] = 0xaa;
	put_address(r + n + 4, t->media.blocks, msf);
	n += 8;
	put_be(r, n - 2, 2);
	reply(t, n, get_be(t->cdb + 7, 2));
}

static uint64_t play_now(ScsiTarget *t)
{
	if (t->audio != SCSI_AUDIO_PLAYING)
		return t->play_frame;
	const uint64_t at = t->play_frame + (t->now_ns - t->play_ns) * 441 / 10000000;
	if (at < t->play_end)
		return at;
	t->audio = SCSI_AUDIO_DONE;
	t->play_frame = t->play_end;
	return t->play_end;
}

static const Media::Track *track_at(const ScsiTarget *t, uint32_t sector)
{
	const Media::Track *found = nullptr;
	for (unsigned k = 0; k < t->media.track_count && t->media.tracks[k].start <= sector; k++)
		found = &t->media.tracks[k];
	return found ? found : t->media.track_count ? &t->media.tracks[0] : nullptr;
}

static void read_subchannel(ScsiTarget *t)
{
	if (!t->present)
	{
		check(t, KEY_NOT_READY, 0x3a, 0x00);
		return;
	}
	if (t->cdb[3] > 1)
	{
		check(t, KEY_ILLEGAL, 0x24, 0x00);
		return;
	}
	const bool msf = (t->cdb[1] & 0x02) != 0;
	const uint32_t sector = play_now(t) / MEDIA_SECTOR_FRAMES;
	const Media::Track *tr = track_at(t, sector);
	uint8_t *r = t->buffer.data();
	memset(r, 0, 16);
	r[1] = t->audio;
	if (t->audio == SCSI_AUDIO_DONE)
		t->audio = SCSI_AUDIO_NONE;
	if (!(t->cdb[2] & 0x40))
	{
		reply(t, 4, get_be(t->cdb + 7, 2));
		return;
	}
	r[3] = 12;
	r[4] = 0x01;
	r[5] = 0x10 | (tr ? tr->control : MEDIA_TRACK_DATA);
	r[6] = tr ? tr->number : 1;
	r[7] = 1;
	put_address(r + 8, sector, msf);
	const uint32_t within = tr && sector > tr->start ? sector - tr->start : 0;
	if (msf)
	{
		r[13] = within / (75 * 60);
		r[14] = within / 75 % 60;
		r[15] = within % 75;
	}
	else
		put_be(r + 12, within, 4);
	reply(t, 16, get_be(t->cdb + 7, 2));
}

static uint8_t play_from(ScsiTarget *t, uint32_t from, uint32_t to)
{
	const Media::Track *tr = track_at(t, from);
	if (from >= t->media.lead_out)
		return 0x21;
	if (!tr || (tr->control & MEDIA_TRACK_DATA) || !t->media.read_audio)
		return 0x64;
	if (to > t->media.lead_out)
		to = t->media.lead_out;
	if (to > from)
	{
		t->play_frame = t->heard = (uint64_t)from * MEDIA_SECTOR_FRAMES;
		t->play_end = (uint64_t)to * MEDIA_SECTOR_FRAMES;
		t->play_ns = t->now_ns;
		t->audio = SCSI_AUDIO_PLAYING;
	}
	return 0;
}

static void play(ScsiTarget *t, uint32_t from, uint32_t to)
{
	const uint8_t asc = t->present ? play_from(t, from, to) : 0x3a;
	if (asc)
		check(t, t->present ? KEY_ILLEGAL : KEY_NOT_READY, asc, 0x00);
	else
		good(t);
}

static void play_tracks(ScsiTarget *t, uint8_t first, uint8_t last)
{
	const Media::Track *tr = t->media.tracks;
	const unsigned count = t->media.track_count;
	unsigned at = 0;
	while (at < count && tr[at].number < first)
		at++;
	if (!t->present || at >= count)
	{
		check(t, t->present ? KEY_ILLEGAL : KEY_NOT_READY, t->present ? 0x21 : 0x3a, 0x00);
		return;
	}
	unsigned end = at;
	while (end < count && tr[end].number <= last)
		end++;
	play(t, tr[at].start, end < count && end > at ? tr[end].start : t->media.lead_out);
}

static void pause(ScsiTarget *t, bool resume)
{
	t->cd_pause(!resume);
	good(t);
}

void ScsiTarget::cd_pause(bool paused)
{
	const bool resume = !paused;
	if (resume && audio == SCSI_AUDIO_PAUSED)
	{
		play_ns = now_ns;
		audio = SCSI_AUDIO_PLAYING;
	}
	else if (!resume && audio == SCSI_AUDIO_PLAYING)
	{
		play_frame = play_now(this);
		if (audio == SCSI_AUDIO_PLAYING)
			audio = SCSI_AUDIO_PAUSED;
	}
}

bool ScsiTarget::cd_play(uint32_t sector)
{
	return kind == ScsiTarget::Kind::CDROM && present && !play_from(this, sector, media.lead_out);
}

void ScsiTarget::cd_stop()
{
	if (audio == SCSI_AUDIO_PLAYING || audio == SCSI_AUDIO_PAUSED)
	{
		play_frame = play_now(this);
		audio = SCSI_AUDIO_NONE;
	}
}

int ScsiTarget::cd_state(uint32_t *sector)
{
	const uint64_t now = play_now(this);
	if (sector)
		*sector = now / MEDIA_SECTOR_FRAMES;
	return audio == SCSI_AUDIO_PLAYING ? 1 : audio == SCSI_AUDIO_PAUSED ? 2 : 0;
}

void ScsiTarget::reply_data(uint32_t length, uint32_t allocation)
{
	reply(this, length, allocation);
}

void ScsiTarget::reply_good()
{
	good(this);
}

void ScsiTarget::reply_check(uint8_t key, uint8_t code, uint8_t qualifier)
{
	check(this, key, code, qualifier);
}

uint8_t ScsiTarget::play_sectors(uint32_t from, uint32_t to)
{
	return present ? play_from(this, from, to) : 0x3a;
}

static uint32_t msf_sector(const uint8_t *p)
{
	const uint32_t frames = ((uint32_t)p[0] * 60 + p[1]) * 75 + p[2];
	return frames > 150 ? frames - 150 : 0;
}

static void stop_audio(ScsiTarget *t)
{
	t->cd_stop();
}

static void execute(ScsiTarget *t)
{
	const uint8_t *c = t->cdb;
	t->blocks_left = 0;
	t->writing = false;
	if ((c[1] >> 5) && c[0] != 0x12 && c[0] != 0x03)
	{
		check(t, KEY_ILLEGAL, 0x25, 0x00);
		return;
	}
	if (formatting(t) && c[0] != 0x12 && c[0] != 0x03)
	{
		check(t, KEY_NOT_READY, 0x04, 0x04);
		return;
	}
	if (t->opened && t->present && c[0] != 0x12 && c[0] != 0x03)
	{
		if (t->opened-- == 2)
			check(t, KEY_NOT_READY, 0x3a, 0x00);
		else
			check(t, KEY_UNIT_ATTENTION, 0x28, 0x00);
		return;
	}
	if (t->stopped && c[0] != 0x12 && c[0] != 0x03 && c[0] != 0x1b && c[0] != 0x1e)
	{
		check(t, KEY_NOT_READY, 0x04, 0x02);
		return;
	}
	if (t->drive && t->drive->command && t->drive->command(t))
		return;
	switch (c[0])
	{
	case 0x00:
	case 0x01:
	case 0x1b:
	case 0x1e:
		if (c[0] == 0x1b && !(c[4] & 1))
			stop_audio(t);
		if (c[0] == 0x1b && t->present && t->kind != ScsiTarget::Kind::CDROM)
			t->stopped = !(c[4] & 1);
		if (t->present || c[0] == 0x1e)
			good(t);
		else
			check(t, KEY_NOT_READY, 0x3a, 0x00);
		break;
	case 0x03: request_sense(t); break;
	case 0x04:
		if (t->kind == ScsiTarget::Kind::CDROM)
			check(t, KEY_ILLEGAL, 0x20, 0x00);
		else if (t->media.read_only)
			check(t, KEY_PROTECT, 0x27, 0x00);
		else if (c[1] & 0x10)
			receive(t, 4);
		else
			format_start(t, false);
		break;
	case 0x08:
	{
		const uint32_t count = c[4] ? c[4] : 256;
		stop_audio(t);
		transfer(t, get_be(c + 1, 3) & 0x1fffff, count, false);
		break;
	}
	case 0x0a:
	{
		const uint32_t count = c[4] ? c[4] : 256;
		transfer(t, get_be(c + 1, 3) & 0x1fffff, count, true);
		break;
	}
	case 0x0b:
	case 0x2b:
	case 0x2f:
	case 0x1d:
		good(t);
		break;
	case 0x12: inquiry(t); break;
	case 0x15: receive(t, c[4]); break;
	case 0x1a: mode_sense(t); break;
	case 0x25: read_capacity(t); break;
	case 0x28:
		stop_audio(t);
		transfer(t, get_be(c + 2, 4), get_be(c + 7, 2), false);
		break;
	case 0x2a: transfer(t, get_be(c + 2, 4), get_be(c + 7, 2), true); break;
	case 0x42:
	case 0x43:
	case 0x45:
	case 0x47:
	case 0x48:
	case 0x4b:
		if (t->kind != ScsiTarget::Kind::CDROM)
			check(t, KEY_ILLEGAL, 0x20, 0x00);
		else if (c[0] == 0x42)
			read_subchannel(t);
		else if (c[0] == 0x43)
			read_toc(t);
		else if (c[0] == 0x45)
			play(t, get_be(c + 2, 4), get_be(c + 2, 4) + get_be(c + 7, 2));
		else if (c[0] == 0x47)
			play(t, msf_sector(c + 3), msf_sector(c + 6));
		else if (c[0] == 0x48)
			play_tracks(t, c[4], c[7]);
		else
			pause(t, (c[8] & 1) != 0);
		break;
	default:
		check(t, KEY_ILLEGAL, 0x20, 0x00);
		break;
	}
}

void ScsiTarget::select()
{
	phase = ScsiTarget::Phase::COMMAND;
	cdb_count = 0;
	length = position = 0;
	blocks_left = 0;
	first_byte = false;
}

static void select_pages(ScsiTarget *t)
{
	const ScsiDrive *d = t->drive;
	const size_t size = std::min(d->pages_size, t->mode.size());
	for (uint32_t n = 4u + t->buffer[3]; n + 2 <= t->length; n += 2u + t->buffer[n + 1])
		for (size_t p = 0; p + 2 <= size; p += 2u + d->pages[p + 1])
			if (d->pages[p] == (t->buffer[n] & 0x3f))
				for (size_t k = 2; k < 2u + d->pages[p + 1] && p + k < size && k < 2u + t->buffer[n + 1] && n + k < t->length; k++)
					t->mode[p + k] = (uint8_t)((t->mode[p + k] & ~d->changeable[p + k]) | (t->buffer[n + k] & d->changeable[p + k]));
}

static void data_out_done(ScsiTarget *t)
{
	if (t->blocks_left)
	{
		if (!t->present || !t->media.write(t->media.user, t->block, 1, t->buffer.data()))
		{
			check(t, KEY_MEDIUM_ERROR, 0x0c, 0x00);
			return;
		}
		t->block++;
		if (--t->blocks_left)
		{
			t->position = 0;
			return;
		}
		good(t);
		return;
	}
	if (t->cdb[0] == 0x04 && t->length == 4)
	{
		const uint32_t defects = get_be(t->buffer.data() + 2, 2);
		if (defects)
		{
			t->length = 4 + (defects < sizeof(t->buffer) - 4 ? defects : (uint32_t)sizeof(t->buffer) - 4);
			return;
		}
	}
	if (t->cdb[0] == 0x04)
	{
		format_start(t, (t->buffer[1] & 0x02) != 0);
		return;
	}
	if (t->cdb[0] == 0x15 && t->drive && t->drive->pages && t->length >= 4)
	{
		if (t->length >= 12 && t->buffer[3] >= 8)
		{
			const uint32_t size = get_be(t->buffer.data() + 9, 3);
			if (!t->present || !size || size > t->media.block_size || t->media.block_size % size)
			{
				check(t, KEY_ILLEGAL, 0x26, 0x00);
				return;
			}
			t->logical = size == t->media.block_size ? 0 : size;
		}
		select_pages(t);
	}
	good(t);
}

void ScsiTarget::put(uint8_t data)
{
	switch (phase)
	{
	case ScsiTarget::Phase::COMMAND:
		if (cdb_count < sizeof(cdb))
			cdb[cdb_count] = data;
		cdb_count++;
		if (cdb_count >= cdb_length(this, cdb[0]))
			execute(this);
		break;
	case ScsiTarget::Phase::DATA_OUT:
		first_byte = false;
		if (position < sizeof(buffer))
			buffer[position] = data;
		if (++position >= length)
			data_out_done(this);
		break;
	case ScsiTarget::Phase::MESSAGE_OUT:
		phase = ScsiTarget::Phase::COMMAND;
		break;
	default:
		break;
	}
}

uint8_t ScsiTarget::get()
{
	switch (phase)
	{
	case ScsiTarget::Phase::DATA_IN:
	{
		first_byte = false;
		if (kind == ScsiTarget::Kind::CDROM && byte_ns && (cdb[0] == 0x08 || cdb[0] == 0x28))
		{
			const uint64_t first = drive_head(this);
			if (now_ns > head_ns && first == next + buffer_bytes)
			{
				head = first;
				head_ns = now_ns;
			}
			next++;
		}
		const uint8_t data = position < length ? buffer[position] : 0;
		if (++position < length)
			return data;
		if (blocks_left && --blocks_left)
		{
			block++;
			load_block(this);
		}
		else
			good(this);
		return data;
	}
	case ScsiTarget::Phase::STATUS:
		phase = ScsiTarget::Phase::MESSAGE_IN;
		return status;
	case ScsiTarget::Phase::MESSAGE_IN:
		phase = ScsiTarget::Phase::BUS_FREE;
		return 0x00;
	default:
		return 0xff;
	}
}

uint32_t ScsiTarget::wait_ns() const
{
	if (phase == ScsiTarget::Phase::STATUS && !format_immediate && formatting(this))
		return format_end_ns - now_ns;
	if (phase != ScsiTarget::Phase::DATA_IN && phase != ScsiTarget::Phase::DATA_OUT)
		return 0;
	if (kind != ScsiTarget::Kind::CDROM || !byte_ns)
		return byte_ns;
	if (phase == ScsiTarget::Phase::DATA_IN && (cdb[0] == 0x08 || cdb[0] == 0x28))
	{
		const uint64_t bs = media.block_size;
		const uint64_t sector_end = (next / bs + 1) * bs;
		const uint64_t ready = sector_end > head ? head_ns + (sector_end - head) * byte_ns : 0;
		const uint64_t wait = ready > now_ns ? ready - now_ns : 0;
		return wait > bus_ns ? wait : bus_ns;
	}
	if (first_byte && cdb[0] == 0x43)
		return read_delay_ns + bus_ns;
	return bus_ns;
}

void ScsiTarget::advance(uint64_t ns)
{
	now_ns += ns;
}

size_t ScsiTarget::audio_frames(int16_t *out, size_t max)
{
	if (kind != ScsiTarget::Kind::CDROM || !present || !media.read_audio || !max)
		return 0;
	const uint64_t now = play_now(this);
	if (heard > now || now - heard > max)
		heard = now > max ? now - max : 0;
	uint8_t sector[MEDIA_SECTOR_BYTES];
	size_t made = 0;
	while (heard < now)
	{
		const uint32_t at = heard % MEDIA_SECTOR_FRAMES;
		const size_t run = now - heard < MEDIA_SECTOR_FRAMES - at ? (size_t)(now - heard) : MEDIA_SECTOR_FRAMES - at;
		if (!media.read_audio(media.user, heard / MEDIA_SECTOR_FRAMES, 1, sector))
			std::ranges::fill(sector, 0);
		for (size_t k = 0; k < 2 * run; k++)
			out[2 * made + k] = sector[4 * at + 2 * k] | sector[4 * at + 2 * k + 1] << 8;
		made += run;
		heard += run;
	}
	return made;
}

static void opened_put(StateWriter *w, void *user)
{
	(void)w;
	(void)user;
}

static void opened_get(StateReader *r, void *user)
{
	(void)r;
	ScsiTarget *t = static_cast<ScsiTarget *>(user);
	t->opened = t->kind == ScsiTarget::Kind::CDROM ? 2 : 0;
}

void ScsiTarget::state(StateRegistry *reg)
{
	reg->var(1, phase);
	reg->array(2, cdb);
	reg->var(3, cdb_count);
	reg->var(4, status);
	reg->var(5, sense_key);
	reg->var(6, asc);
	reg->var(7, ascq);
	reg->flag(8, first_byte);
	reg->array(9, buffer);
	reg->var(10, length);
	reg->var(11, position);
	reg->var(12, block);
	reg->var(13, blocks_left);
	reg->flag(14, writing);
	reg->var(15, now_ns);
	reg->var(16, head);
	reg->var(17, head_ns);
	reg->var(18, next);
	reg->var(19, audio);
	reg->var(20, play_frame);
	reg->var(21, play_end);
	reg->var(22, play_ns);
	reg->custom(23, opened_put, opened_get, this);
	reg->var(24, format_start_ns);
	reg->var(25, format_end_ns);
	reg->flag(26, format_immediate);
	reg->var(core::state_hint(27), kept);
	reg->var(core::state_hint(28), logical);
	reg->array(core::state_hint(29), mode);
	reg->flag(core::state_hint(30), stopped);
}

/* ---------------------------------------------------------------- a second initiator */

static_assert(std::is_standard_layout_v<ScsiHost> && std::is_trivially_copyable_v<ScsiHost>, "the host is plain data");

constexpr uint8_t MSG_IDENTIFY = 0x80;
constexpr uint8_t MSG_NOP = 0x08;
constexpr unsigned SELECTION_MS = 250;
constexpr unsigned BUS_FREE_US = 100;

void ScsiHost::init(uint32_t clock_hz, const Port *chip_port)
{
	*this = ScsiHost{};
	clock = clock_hz;
	id = -1;
	if (chip_port)
		port = *chip_port;
}

static void host_start(ScsiHost *h)
{
	h->cdb_pos = 0;
	h->out_pos = h->in_len = h->in_dropped = 0;
	h->status = -1;
	h->message = 0;
	h->identified = false;
	h->state = ScsiHost::WAITING;
	h->since = UINT64_MAX;
}

bool ScsiHost::submit(int target_id, const uint8_t *command, size_t command_len, const uint8_t *data_out, size_t data_out_len,
                      uint8_t *data_in, size_t data_in_cap, unsigned how)
{
	if (busy() || id < 0 || target_id < 0 || target_id > 7 || target_id == id || !command || !command_len || command_len > 16)
		return false;
	target = (uint8_t)target_id;
	cdb = command;
	cdb_len = (uint8_t)command_len;
	out = data_out;
	out_len = data_out ? data_out_len : 0;
	in = data_in;
	in_cap = data_in ? data_in_cap : 0;
	flags = (uint8_t)how;
	sensing = false;
	sense_len = 0;
	memset(sense, 0, sizeof(sense));
	error = NONE;
	host_start(this);
	return true;
}

static void host_end(ScsiHost *h, uint8_t error)
{
	h->lines = ScsiLines{};
	h->error = error;
	h->state = ScsiHost::DONE;
}

void ScsiHost::service(uint64_t now)
{
	if (state != WAITING || !port.select)
		return;
	if (since == UINT64_MAX)
		since = now;
	if (now < freed + (uint64_t)clock * BUS_FREE_US / 1000000)
		return;
	if (!port.free || port.free(port.chip))
	{
		lines.data = (uint8_t)(1u << id | 1u << target);
		lines.sel = true;
		lines.atn = (flags & WITH_ATN) != 0;
		port.select(port.chip, now);
		lines.sel = false;
		if (lines.bsy)
		{
			state = CONNECTED;
			return;
		}
		lines = ScsiLines{};
	}
	if (now - since >= (uint64_t)clock * SELECTION_MS / 1000)
		host_end(this, NO_TARGET);
}

/* the bus free after the status: the command done, or REQUEST SENSE after a CHECK CONDITION where it is asked for */
static void host_free(ScsiHost *h)
{
	if (h->status < 0)
	{
		host_end(h, ScsiHost::BUS_FREE);
		return;
	}
	if (h->sensing)
	{
		h->sense_len = h->in_len;
		h->in_len = h->data_len;
		h->status = 2;
		host_end(h, ScsiHost::NONE);
		return;
	}
	if (h->status == 2 && (h->flags & ScsiHost::AUTO_SENSE))
	{
		const uint8_t c[6] = { 0x03, 0x00, 0x00, 0x00, (uint8_t)sizeof(h->sense), 0x00 };
		memcpy(h->sense_cdb, c, sizeof(c));
		h->sensing = true;
		h->cdb = h->sense_cdb;
		h->cdb_len = sizeof(c);
		h->out = nullptr;
		h->out_len = 0;
		h->in = h->sense;
		h->in_cap = sizeof(h->sense);
		h->data_len = h->in_len;
		h->lines = ScsiLines{};
		host_start(h);
		return;
	}
	host_end(h, ScsiHost::NONE);
}

void ScsiHost::target_changed(uint64_t now)
{
	if (state != CONNECTED)
		return;
	if (!lines.bsy)
	{
		freed = now;
		host_free(this);
		return;
	}
	if (!lines.req)
	{
		lines.ack = false;
		return;
	}
	if (lines.ack)
		return;
	switch (lines.phase)
	{
	case ScsiTarget::Phase::DATA_OUT:
		lines.data = out_pos < out_len ? out[out_pos] : 0;
		out_pos++;
		break;
	case ScsiTarget::Phase::COMMAND:
		lines.data = cdb_pos < cdb_len ? cdb[cdb_pos] : 0;
		cdb_pos++;
		break;
	case ScsiTarget::Phase::MESSAGE_OUT:
		lines.data = (flags & WITH_ATN) && !identified ? MSG_IDENTIFY : MSG_NOP;
		identified = true;
		lines.atn = false;
		break;
	case ScsiTarget::Phase::DATA_IN:
		if (in_len < in_cap)
			in[in_len++] = lines.target_data;
		else
			in_dropped++;
		break;
	case ScsiTarget::Phase::STATUS:
		status = lines.target_data;
		break;
	case ScsiTarget::Phase::MESSAGE_IN:
		message = lines.target_data;
		break;
	default:
		break;
	}
	lines.ack = true;
}

void ScsiHost::bus_reset()
{
	if (busy())
		host_end(this, RESET);
}

void ScsiHost::abort()
{
	freed = 0;
	if (busy())
		host_end(this, ABORTED);
}
}
