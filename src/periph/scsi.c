#include <string.h>
#include "periph/scsi.h"
#include "core/state.h"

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

#define CD_BYTES_PER_SPEED 153600u
#define CD_READ_DELAY_NS 100000u
#define CD_BUS_NS 100u
#define CD_SEEK_NS 100000000u
#define CD_BUFFER_BYTES (256u << 10)
#define FORMAT_NS 2000000000u

static const char VENDOR[8] = { 'X', 'V', 'E', 'M', 'U', ' ', ' ', ' ' };
static const char PRODUCT_DISK[16] = { 'H', 'A', 'R', 'D', ' ', 'D', 'I', 'S', 'K', ' ', ' ', ' ', ' ', ' ', ' ', ' ' };
static const char PRODUCT_CD[16] = { 'C', 'D', '-', 'R', 'O', 'M', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ' };
static const char REVISION[4] = { '1', '.', '0', ' ' };

#define AUDIO_PLAYING 0x11
#define AUDIO_PAUSED 0x12
#define AUDIO_DONE 0x13
#define AUDIO_NONE 0x15

void scsi_target_set_identity(scsi_target_t *t, const char *identity)
{
	memset(t->identity, 0, sizeof(t->identity));
	for (size_t k = 0; identity && identity[k] && k < sizeof(t->identity); k++)
		t->identity[k] = identity[k];
}

void scsi_target_init(scsi_target_t *t, scsi_kind_t kind)
{
	memset(t, 0, sizeof(*t));
	t->kind = kind;
	t->audio = AUDIO_NONE;
	if (kind == SCSI_CDROM)
	{
		scsi_target_set_speed(t, 2);
		t->read_delay_ns = CD_READ_DELAY_NS;
		t->bus_ns = CD_BUS_NS;
		t->seek_ns = CD_SEEK_NS;
		t->buffer_bytes = CD_BUFFER_BYTES;
	}
	scsi_target_reset(t);
}

void scsi_target_set_speed(scsi_target_t *t, unsigned speed)
{
	if (t->kind == SCSI_CDROM && speed)
		t->byte_ns = (uint32_t)(1000000000u / ((uint64_t)CD_BYTES_PER_SPEED * speed));
}

const char *scsi_target_insert(scsi_target_t *t, const media_t *media, bool changed)
{
	t->audio = AUDIO_NONE;
	t->play_frame = t->play_end = t->heard = 0;
	if (!media)
	{
		memset(&t->media, 0, sizeof(t->media));
		t->present = false;
		return NULL;
	}
	const uint32_t want = t->kind == SCSI_CDROM ? 2048u : 512u;
	if (media->block_size != want)
		return t->kind == SCSI_CDROM ? "a CD-ROM's blocks are 2048 bytes" : "a disk's blocks are 512 bytes";
	if (!media->read || !media->blocks)
		return "the disk has no blocks to read";
	t->media = *media;
	if (t->kind == SCSI_CDROM || !t->media.write)
		t->media.read_only = true;
	t->present = true;
	if (changed && t->kind == SCSI_CDROM)
	{
		t->opened = 2;
		t->head = t->next = t->kept = 0;
		t->head_ns = t->now_ns + t->seek_ns;
	}
	return NULL;
}

void scsi_target_reset(scsi_target_t *t)
{
	if (t->audio == AUDIO_PLAYING || t->audio == AUDIO_PAUSED)
		t->audio = AUDIO_NONE;
	t->phase = SCSI_BUS_FREE;
	t->cdb_count = 0;
	t->status = STATUS_GOOD;
	t->sense_key = KEY_NONE;
	t->asc = t->ascq = 0;
	t->length = t->position = 0;
	t->blocks_left = 0;
	t->writing = false;
	t->first_byte = false;
	t->format_end_ns = 0;
}

static bool formatting(const scsi_target_t *t)
{
	return t->format_end_ns > t->now_ns;
}

static unsigned cdb_length(uint8_t op)
{
	switch (op >> 5)
	{
	case 0: return 6;
	case 1:
	case 2: return 10;
	case 5: return 12;
	default: return 6;
	}
}

static void finish(scsi_target_t *t, uint8_t status)
{
	t->status = status;
	t->phase = SCSI_STATUS;
}

static void good(scsi_target_t *t)
{
	t->sense_key = KEY_NONE;
	t->asc = t->ascq = 0;
	finish(t, STATUS_GOOD);
}

static void check(scsi_target_t *t, uint8_t key, uint8_t asc, uint8_t ascq)
{
	t->sense_key = key;
	t->asc = asc;
	t->ascq = ascq;
	finish(t, STATUS_CHECK);
}

static void format_start(scsi_target_t *t, bool immediate)
{
	t->format_start_ns = t->now_ns;
	t->format_end_ns = t->now_ns + FORMAT_NS;
	t->format_immediate = immediate;
	good(t);
}

static void reply(scsi_target_t *t, uint32_t length, uint32_t allocation)
{
	t->length = length < allocation ? length : allocation;
	t->position = 0;
	t->blocks_left = 0;
	t->sense_key = KEY_NONE;
	t->asc = t->ascq = 0;
	if (t->length)
	{
		t->phase = SCSI_DATA_IN;
		t->first_byte = true;
	}
	else
		finish(t, STATUS_GOOD);
}

static void receive(scsi_target_t *t, uint32_t length)
{
	t->length = length;
	t->position = 0;
	if (length)
	{
		t->phase = SCSI_DATA_OUT;
		t->first_byte = true;
	}
	else
		good(t);
}

static bool load_block(scsi_target_t *t)
{
	if (!t->present || !t->media.read(t->media.user, t->block, 1, t->buffer))
	{
		check(t, KEY_MEDIUM_ERROR, 0x11, 0x00);
		return false;
	}
	t->length = t->media.block_size;
	t->position = 0;
	return true;
}

static void put_be(uint8_t *p, uint64_t v, unsigned n)
{
	for (unsigned i = 0; i < n; i++)
		p[i] = (uint8_t)(v >> (8 * (n - 1 - i)));
}

static uint32_t get_be(const uint8_t *p, unsigned n)
{
	uint32_t v = 0;
	for (unsigned i = 0; i < n; i++)
		v = (v << 8) | p[i];
	return v;
}

static uint64_t drive_head(const scsi_target_t *t)
{
	if (t->now_ns <= t->head_ns)
		return t->head;
	const uint64_t read = t->head + (t->now_ns - t->head_ns) / t->byte_ns;
	const uint64_t full = t->next + t->buffer_bytes;
	return read < full ? read : full;
}

static void transfer(scsi_target_t *t, uint64_t block, uint32_t count, bool write)
{
	if (!t->present)
	{
		check(t, KEY_NOT_READY, 0x3a, 0x00);
		return;
	}
	if (block > t->media.blocks || count > t->media.blocks - block)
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
		receive(t, t->media.block_size);
		return;
	}
	if (load_block(t))
	{
		t->phase = SCSI_DATA_IN;
		t->first_byte = true;
		if (t->kind == SCSI_CDROM && t->byte_ns)
		{
			const uint64_t from = block * t->media.block_size;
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

static void inquiry(scsi_target_t *t)
{
	uint8_t *r = t->buffer;
	memset(r, 0, 36);
	if (t->cdb[1] >> 5)
		r[0] = 0x7f;
	else
		r[0] = t->kind == SCSI_CDROM ? 0x05 : 0x00;
	r[1] = t->kind == SCSI_CDROM ? 0x80 : 0x00;
	r[2] = 0x02;
	r[3] = 0x02;
	r[4] = 31;
	memcpy(r + 8, VENDOR, 8);
	memcpy(r + 16, t->kind == SCSI_CDROM ? PRODUCT_CD : PRODUCT_DISK, 16);
	if (t->identity[0])
		memcpy(r + 8, t->identity, sizeof(t->identity));
	memcpy(r + 32, REVISION, 4);
	reply(t, 36, t->cdb[4]);
}

static void request_sense(scsi_target_t *t)
{
	uint8_t *r = t->buffer;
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

static void mode_sense(scsi_target_t *t)
{
	uint8_t *r = t->buffer;
	memset(r, 0, 12);
	r[0] = 11;
	r[2] = t->media.read_only ? 0x80 : 0x00;
	r[3] = 8;
	const uint64_t blocks = t->media.blocks > 0xffffff ? 0xffffff : t->media.blocks;
	put_be(r + 5, blocks, 3);
	put_be(r + 9, t->present ? t->media.block_size : 0, 3);
	reply(t, 12, t->cdb[4]);
}

static void read_capacity(scsi_target_t *t)
{
	if (!t->present)
	{
		check(t, KEY_NOT_READY, 0x3a, 0x00);
		return;
	}
	const uint64_t last = t->media.blocks - 1;
	put_be(t->buffer, last > 0xffffffffu ? 0xffffffffu : last, 4);
	put_be(t->buffer + 4, t->media.block_size, 4);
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
	p[1] = (uint8_t)(frames / (75 * 60));
	p[2] = (uint8_t)(frames / 75 % 60);
	p[3] = (uint8_t)(frames % 75);
}

static void read_toc(scsi_target_t *t)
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
		const media_track_t *tr = t->media.tracks;
		const unsigned count = t->media.track_count < 99 ? t->media.track_count : 99;
		if (track > tr[count - 1].number && track != 0xaa)
		{
			check(t, KEY_ILLEGAL, 0x24, 0x00);
			return;
		}
		uint8_t *r = t->buffer;
		uint32_t n = 4;
		memset(r, 0, 4 + 8 * 100);
		r[2] = tr[0].number;
		r[3] = tr[count - 1].number;
		for (unsigned k = 0; k < count; k++)
			if (tr[k].number >= track && track != 0xaa)
			{
				r[n + 1] = (uint8_t)(0x10 | tr[k].control);
				r[n + 2] = tr[k].number;
				put_address(r + n + 4, tr[k].start, msf);
				n += 8;
			}
		r[n + 1] = (uint8_t)(0x10 | tr[count - 1].control);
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
	uint8_t *r = t->buffer;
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

static uint64_t play_now(scsi_target_t *t)
{
	if (t->audio != AUDIO_PLAYING)
		return t->play_frame;
	const uint64_t at = t->play_frame + (t->now_ns - t->play_ns) * 441 / 10000000;
	if (at < t->play_end)
		return at;
	t->audio = AUDIO_DONE;
	t->play_frame = t->play_end;
	return t->play_end;
}

static const media_track_t *track_at(const scsi_target_t *t, uint32_t sector)
{
	const media_track_t *found = NULL;
	for (unsigned k = 0; k < t->media.track_count && t->media.tracks[k].start <= sector; k++)
		found = &t->media.tracks[k];
	return found ? found : t->media.track_count ? &t->media.tracks[0] : NULL;
}

static void read_subchannel(scsi_target_t *t)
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
	const uint32_t sector = (uint32_t)(play_now(t) / MEDIA_SECTOR_FRAMES);
	const media_track_t *tr = track_at(t, sector);
	uint8_t *r = t->buffer;
	memset(r, 0, 16);
	r[1] = t->audio;
	if (t->audio == AUDIO_DONE)
		t->audio = AUDIO_NONE;
	if (!(t->cdb[2] & 0x40))
	{
		reply(t, 4, get_be(t->cdb + 7, 2));
		return;
	}
	r[3] = 12;
	r[4] = 0x01;
	r[5] = (uint8_t)(0x10 | (tr ? tr->control : MEDIA_TRACK_DATA));
	r[6] = tr ? tr->number : 1;
	r[7] = 1;
	put_address(r + 8, sector, msf);
	const uint32_t within = tr && sector > tr->start ? sector - tr->start : 0;
	if (msf)
	{
		r[13] = (uint8_t)(within / (75 * 60));
		r[14] = (uint8_t)(within / 75 % 60);
		r[15] = (uint8_t)(within % 75);
	}
	else
		put_be(r + 12, within, 4);
	reply(t, 16, get_be(t->cdb + 7, 2));
}

static uint8_t play_from(scsi_target_t *t, uint32_t from, uint32_t to)
{
	const media_track_t *tr = track_at(t, from);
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
		t->audio = AUDIO_PLAYING;
	}
	return 0;
}

static void play(scsi_target_t *t, uint32_t from, uint32_t to)
{
	const uint8_t asc = t->present ? play_from(t, from, to) : 0x3a;
	if (asc)
		check(t, t->present ? KEY_ILLEGAL : KEY_NOT_READY, asc, 0x00);
	else
		good(t);
}

static void play_tracks(scsi_target_t *t, uint8_t first, uint8_t last)
{
	const media_track_t *tr = t->media.tracks;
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

static void pause(scsi_target_t *t, bool resume)
{
	scsi_target_cd_pause(t, !resume);
	good(t);
}

void scsi_target_cd_pause(scsi_target_t *t, bool paused)
{
	const bool resume = !paused;
	if (resume && t->audio == AUDIO_PAUSED)
	{
		t->play_ns = t->now_ns;
		t->audio = AUDIO_PLAYING;
	}
	else if (!resume && t->audio == AUDIO_PLAYING)
	{
		t->play_frame = play_now(t);
		if (t->audio == AUDIO_PLAYING)
			t->audio = AUDIO_PAUSED;
	}
}

bool scsi_target_cd_play(scsi_target_t *t, uint32_t sector)
{
	return t->kind == SCSI_CDROM && t->present && !play_from(t, sector, t->media.lead_out);
}

void scsi_target_cd_stop(scsi_target_t *t)
{
	if (t->audio == AUDIO_PLAYING || t->audio == AUDIO_PAUSED)
	{
		t->play_frame = play_now(t);
		t->audio = AUDIO_NONE;
	}
}

int scsi_target_cd_state(scsi_target_t *t, uint32_t *sector)
{
	const uint64_t now = play_now(t);
	if (sector)
		*sector = (uint32_t)(now / MEDIA_SECTOR_FRAMES);
	return t->audio == AUDIO_PLAYING ? 1 : t->audio == AUDIO_PAUSED ? 2 : 0;
}

static uint32_t msf_sector(const uint8_t *p)
{
	const uint32_t frames = ((uint32_t)p[0] * 60 + p[1]) * 75 + p[2];
	return frames > 150 ? frames - 150 : 0;
}

static void stop_audio(scsi_target_t *t)
{
	scsi_target_cd_stop(t);
}

static void execute(scsi_target_t *t)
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
	switch (c[0])
	{
	case 0x00:
	case 0x01:
	case 0x1b:
	case 0x1e:
		if (c[0] == 0x1b && !(c[4] & 1))
			stop_audio(t);
		if (t->present || c[0] == 0x1e)
			good(t);
		else
			check(t, KEY_NOT_READY, 0x3a, 0x00);
		break;
	case 0x03: request_sense(t); break;
	case 0x04:
		if (t->kind == SCSI_CDROM)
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
		if (t->kind != SCSI_CDROM)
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

void scsi_target_select(scsi_target_t *t)
{
	t->phase = SCSI_COMMAND;
	t->cdb_count = 0;
	t->length = t->position = 0;
	t->blocks_left = 0;
	t->first_byte = false;
}

static void data_out_done(scsi_target_t *t)
{
	if (t->blocks_left)
	{
		if (!t->present || !t->media.write(t->media.user, t->block, 1, t->buffer))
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
		const uint32_t defects = get_be(t->buffer + 2, 2);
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
	good(t);
}

void scsi_target_put(scsi_target_t *t, uint8_t data)
{
	switch (t->phase)
	{
	case SCSI_COMMAND:
		if (t->cdb_count < sizeof(t->cdb))
			t->cdb[t->cdb_count] = data;
		t->cdb_count++;
		if (t->cdb_count >= cdb_length(t->cdb[0]))
			execute(t);
		break;
	case SCSI_DATA_OUT:
		t->first_byte = false;
		if (t->position < sizeof(t->buffer))
			t->buffer[t->position] = data;
		if (++t->position >= t->length)
			data_out_done(t);
		break;
	case SCSI_MESSAGE_OUT:
		t->phase = SCSI_COMMAND;
		break;
	default:
		break;
	}
}

uint8_t scsi_target_get(scsi_target_t *t)
{
	switch (t->phase)
	{
	case SCSI_DATA_IN:
	{
		t->first_byte = false;
		if (t->kind == SCSI_CDROM && t->byte_ns && (t->cdb[0] == 0x08 || t->cdb[0] == 0x28))
		{
			const uint64_t head = drive_head(t);
			if (t->now_ns > t->head_ns && head == t->next + t->buffer_bytes)
			{
				t->head = head;
				t->head_ns = t->now_ns;
			}
			t->next++;
		}
		const uint8_t data = t->position < t->length ? t->buffer[t->position] : 0;
		if (++t->position < t->length)
			return data;
		if (t->blocks_left && --t->blocks_left)
		{
			t->block++;
			load_block(t);
		}
		else
			good(t);
		return data;
	}
	case SCSI_STATUS:
		t->phase = SCSI_MESSAGE_IN;
		return t->status;
	case SCSI_MESSAGE_IN:
		t->phase = SCSI_BUS_FREE;
		return 0x00;
	default:
		return 0xff;
	}
}

uint32_t scsi_target_wait_ns(const scsi_target_t *t)
{
	if (t->phase == SCSI_STATUS && !t->format_immediate && formatting(t))
		return (uint32_t)(t->format_end_ns - t->now_ns);
	if (t->phase != SCSI_DATA_IN && t->phase != SCSI_DATA_OUT)
		return 0;
	if (t->kind != SCSI_CDROM || !t->byte_ns)
		return t->byte_ns;
	if (t->phase == SCSI_DATA_IN && (t->cdb[0] == 0x08 || t->cdb[0] == 0x28))
	{
		const uint64_t bs = t->media.block_size;
		const uint64_t sector_end = (t->next / bs + 1) * bs;
		const uint64_t ready = sector_end > t->head ? t->head_ns + (sector_end - t->head) * t->byte_ns : 0;
		const uint64_t wait = ready > t->now_ns ? ready - t->now_ns : 0;
		return (uint32_t)(wait > t->bus_ns ? wait : t->bus_ns);
	}
	if (t->first_byte && t->cdb[0] == 0x43)
		return t->read_delay_ns + t->bus_ns;
	return t->bus_ns;
}

void scsi_target_advance(scsi_target_t *t, uint64_t ns)
{
	t->now_ns += ns;
}

size_t scsi_target_audio(scsi_target_t *t, int16_t *out, size_t max)
{
	if (t->kind != SCSI_CDROM || !t->present || !t->media.read_audio || !max)
		return 0;
	const uint64_t now = play_now(t);
	if (t->heard > now || now - t->heard > max)
		t->heard = now > max ? now - max : 0;
	uint8_t sector[MEDIA_SECTOR_BYTES];
	size_t made = 0;
	while (t->heard < now)
	{
		const uint32_t at = (uint32_t)(t->heard % MEDIA_SECTOR_FRAMES);
		const size_t run = now - t->heard < MEDIA_SECTOR_FRAMES - at ? (size_t)(now - t->heard) : MEDIA_SECTOR_FRAMES - at;
		if (!t->media.read_audio(t->media.user, (uint32_t)(t->heard / MEDIA_SECTOR_FRAMES), 1, sector))
			memset(sector, 0, sizeof(sector));
		for (size_t k = 0; k < 2 * run; k++)
			out[2 * made + k] = (int16_t)(sector[4 * at + 2 * k] | sector[4 * at + 2 * k + 1] << 8);
		made += run;
		t->heard += run;
	}
	return made;
}

static void opened_put(state_writer_t *w, void *user)
{
	(void)w;
	(void)user;
}

static void opened_get(state_reader_t *r, void *user)
{
	(void)r;
	scsi_target_t *t = user;
	t->opened = t->kind == SCSI_CDROM ? 2 : 0;
}

void scsi_target_state(scsi_target_t *t, struct state_registry *reg)
{
	state_var(reg, 1, t->phase);
	state_array(reg, 2, t->cdb);
	state_var(reg, 3, t->cdb_count);
	state_var(reg, 4, t->status);
	state_var(reg, 5, t->sense_key);
	state_var(reg, 6, t->asc);
	state_var(reg, 7, t->ascq);
	state_bool(reg, 8, t->first_byte);
	state_array(reg, 9, t->buffer);
	state_var(reg, 10, t->length);
	state_var(reg, 11, t->position);
	state_var(reg, 12, t->block);
	state_var(reg, 13, t->blocks_left);
	state_bool(reg, 14, t->writing);
	state_var(reg, 15, t->now_ns);
	state_var(reg, 16, t->head);
	state_var(reg, 17, t->head_ns);
	state_var(reg, 18, t->next);
	state_var(reg, 19, t->audio);
	state_var(reg, 20, t->play_frame);
	state_var(reg, 21, t->play_end);
	state_var(reg, 22, t->play_ns);
	state_custom(reg, 23, opened_put, opened_get, t);
	state_var(reg, 24, t->format_start_ns);
	state_var(reg, 25, t->format_end_ns);
	state_bool(reg, 26, t->format_immediate);
	state_var(reg, STATE_HINT(27), t->kept);
}
