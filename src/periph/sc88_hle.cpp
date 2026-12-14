#include <algorithm>
#include <type_traits>
#include <cstring>
#include "periph/sc88_hle.h"
#include "core/state.h"

constexpr auto bit(auto x, int n) { return (x >> n) & 1; }

namespace scemu::periph
{

static_assert(std::is_standard_layout_v<Sc88Hle> && std::is_trivially_copyable_v<Sc88Hle>, "the chip is plain data");
using namespace scemu::core;


static const uint8_t SOURCE_FLAGS[SC88_HLE_SOURCES] = { 0x00, 0x10, 0x20 };

constexpr int TX_RING_START = 0x24;
constexpr int TX_RING_END = 0xc0;
constexpr int TX_WRITE_PTR = 0xd5;
constexpr int TX_READ_PTR = 0xd4;
constexpr int TX_ROOM_CODE = 0xe1;
constexpr int TX_WAIT_BIT = 5;
constexpr int TX_PAUSE_CODE = 0xff;
constexpr int DEVICE_ID_BASE = 0xd0;
constexpr int LOST_CODE = 0xe0;
constexpr int LOST_MARK = 0xff;
constexpr int SENSING_CODE = 0xfe;
constexpr int RAW_45_CODE = 0xeb;

typedef struct exclusive_block { uint8_t model; uint8_t address; uint8_t code; bool paged; } exclusive_block_t;

static const exclusive_block_t BLOCKS[] =
{
	{ 0x42, 0x00, 0x20, true }, { 0x42, 0x08, 0x28, true },
	{ 0x42, 0x20, 0x40, true }, { 0x42, 0x28, 0x48, true },
	{ 0x42, 0x21, 0x50, true }, { 0x42, 0x29, 0x58, true },
	{ 0x42, 0x40, 0x60, true }, { 0x42, 0x48, 0x68, true },
	{ 0x42, 0x50, 0x70, true }, { 0x42, 0x58, 0x78, true },
	{ 0x42, 0x41, 0x80, true }, { 0x42, 0x49, 0x88, true },
	{ 0x42, 0x51, 0x90, true }, { 0x42, 0x59, 0x98, true },
	{ 0x42, 0x22, 0xa0, true }, { 0x42, 0x2a, 0xa8, true },
	{ 0x42, 0x23, 0xb0, false }, { 0x42, 0x24, 0xb1, false }, { 0x42, 0x25, 0xb2, false },
	{ 0x42, 0x26, 0xb3, false }, { 0x42, 0x27, 0xb4, false },
	{ 0x42, 0x2b, 0xb8, true },
	{ 0x42, 0x0c, 0x30, true },
	{ 0x42, 0x0f, 0x38, true },
	{ 0x45, 0x10, 0x10, true },
};

static void set_int(Sc88Hle *sub, bool state)
{
	sub->int_state = state;
	if (sub->irq)
		sub->irq(sub->user, state);
}

void Sc88Hle::init(void (*on_irq)(void *user, bool state), void (*on_midi_out)(void *user, uint8_t byte), void *owner)
{
	*this = Sc88Hle{};
	irq = on_irq;
	midi_out = on_midi_out;
	user = owner;
	memset(keys, 0xff, sizeof(keys));
}

static void tx_drain(Sc88Hle *sub);

void Sc88Hle::reset()
{
	dpram = {};
	std::ranges::fill(ipcm, 0);
	std::ranges::fill(ipcer, 0);
	std::ranges::fill(flags, 0);
	sem = 0x80;
	spcon = 0;
	pa = pa_dir = pb = pb_dir = 0;
	set_int(this, false);

	src = {};
	queue_head = queue_count = 0;
	busy = false;
	deliver_frames = 0;
	sem_wait_frames = 0;

	dpram[TX_READ_PTR] = dpram[TX_WRITE_PTR] = TX_RING_START;
	tx_rd = TX_RING_START;
	tx_left = 0;
	tx_end = TX_RING_START;
	tx_running = false;
	tx_frames = 0;
	pause_need = 0;
	pause_count = 0;

	sense_seen = 0;
	std::ranges::fill(sense_left, 0);
	sense_phase = sense_out_phase = 0;
	lost_pending = 0;
}

/* ---------------------------------------------------------------- */
/* system bus interface                                             */

static uint8_t port_r(const Sc88Hle *sub)
{
	switch ((sub->spcon >> 2) & 7)
	{
	case 0: return sub->pa;
	case 1: return sub->pa_dir;
	case 2: return sub->pb;
	case 3: return sub->pb_dir;
	case 4:
	{
		const uint8_t strobes = sub->strobes_low ? (uint8_t)~sub->pb : sub->pb;
		uint8_t keys = 0xff;
		for (int row = 0; row < 4; row++)
			if (bit(strobes, row))
				keys &= sub->keys[row];
		return keys;
	}
	default: return 0xff;
	}
}

static void port_w(Sc88Hle *sub, uint8_t data)
{
	switch ((sub->spcon >> 2) & 7)
	{
	case 0: sub->pa = data; break;
	case 1: sub->pa_dir = data; break;
	case 2: sub->pb = data; break;
	case 3: sub->pb_dir = data; break;
	default: break;
	}
}

void Sc88Hle::reset_w(bool state)
{
	if (in_reset == !state)
		return;
	in_reset = !state;
	if (in_reset)
		reset();
}

uint8_t Sc88Hle::read(uint32_t offset)
{
	offset &= 0xff;
	if (offset < 0xd8)
	{
		flags[offset >> 3] &= (uint8_t)~(1u << (offset & 7));
		return dpram[offset];
	}
	if (offset < 0xdc)
		return ipcm[offset & 3];
	if (offset < 0xe0)
	{
		const uint8_t data = ipcer[offset & 3];
		ipcer[offset & 3] = 0;
		if (offset == 0xdc && int_state)
		{
			set_int(this, false);
			deliver_frames = SC88_HLE_DELIVER_FRAMES;
		}
		return data;
	}
	if (offset < 0xfb)
		return flags[offset - 0xe0];
	if (offset == 0xfd)
		return sem;
	if (offset == 0xfe)
		return port_r(this);
	if (offset == 0xff)
		return spcon;
	return 0xff;
}

void Sc88Hle::write(uint32_t offset, uint8_t data)
{
	offset &= 0xff;
	if (offset < 0xd8)
	{
		dpram[offset] = data;
		flags[offset >> 3] |= 1u << (offset & 7);
		if (offset == TX_WRITE_PTR && unpaced)
			tx_drain(this);
		else if (offset == TX_WRITE_PTR && !tx_running)
		{
			tx_running = true;
			tx_frames = 1;
		}
		return;
	}

	if (offset < 0xdc)
	{
		ipcm[offset & 3] = data;
		if (offset == 0xd8)
			sem &= 0x7f;
	}
	else if (offset == 0xfd)
	{
		const uint8_t flag = 1u << (data & 7);
		if (bit(data, 7))
			sem |= flag;
		else
			sem &= ~flag;
		if (!busy && queue_count)
			deliver_frames = SC88_HLE_DELIVER_FRAMES;
	}
	else if (offset == 0xfe)
		port_w(this, data);
	else if (offset == 0xff)
		spcon = data;
}

/* ---------------------------------------------------------------- */
/* IPC messages to the main CPU                                     */

static void enqueue(Sc88Hle *sub, uint8_t code, uint8_t flags, uint8_t d1, uint8_t d2,
		const uint8_t *block, uint8_t block_size);

static void post_lost(Sc88Hle *sub, int source, uint8_t reason)
{
	enqueue(sub, LOST_CODE, SOURCE_FLAGS[source], reason, LOST_MARK, nullptr, 0);
}

static void flush_lost(Sc88Hle *sub)
{
	for (int source = 0; source < SC88_HLE_SOURCES && sub->lost_pending && sub->queue_count < SC88_HLE_QUEUE_SIZE; source++)
		if (bit(sub->lost_pending, source))
		{
			sub->lost_pending &= (uint8_t)~(1u << source);
			post_lost(sub, source, SC88_HLE_LOST_QUEUE);
		}
}

static void deliver(Sc88Hle *sub)
{
	if (sub->busy || !sub->queue_count)
		return;
	if (sub->listening && !sub->listening(sub->user))
	{
		sub->deliver_frames = SC88_HLE_DELIVER_FRAMES;
		return;
	}

	Sc88Hle::Message *m = &sub->queue[sub->queue_head];
	const int src = (m->flags >> 4) & 3;
	if (m->block_size)
	{
		if (bit(sub->sem, src))
		{
			if (sub->sem_wait_frames < SC88_HLE_BLOCK_TIMEOUT_FRAMES)
			{
				sub->sem_wait_frames += SC88_HLE_BLOCK_RETRY_FRAMES;
				sub->deliver_frames = SC88_HLE_BLOCK_RETRY_FRAMES;
				return;
			}
			sub->block_drops++;
		}
		sub->sem_wait_frames = 0;
		memcpy(&sub->dpram[0], m->block.data(), m->block_size);
		sub->sem |= 1u << src;
	}

	sub->ipcer[0] = m->code;
	sub->ipcer[1] = m->flags;
	sub->ipcer[2] = m->d1;
	sub->ipcer[3] = m->d2;
	sub->queue_head = (sub->queue_head + 1) % SC88_HLE_QUEUE_SIZE;
	sub->queue_count--;
	sub->busy = true;
	set_int(sub, true);
	flush_lost(sub);
}

bool Sc88Hle::ready() const
{
	return queue_count + (SC88_HLE_MAX_EXCLUSIVE + SC88_HLE_BLOCK_SIZE - 1) / SC88_HLE_BLOCK_SIZE <= SC88_HLE_QUEUE_SIZE;
}

static void enqueue(Sc88Hle *sub, uint8_t code, uint8_t flags, uint8_t d1, uint8_t d2,
		const uint8_t *block, uint8_t block_size)
{
	if (sub->queue_count >= SC88_HLE_QUEUE_SIZE)
	{
		sub->queue_drops++;
		if (code != TX_ROOM_CODE)
			sub->lost_pending |= 1u << ((flags >> 4) & 3);
		return;
	}

	Sc88Hle::Message *m = &sub->queue[(sub->queue_head + sub->queue_count) % SC88_HLE_QUEUE_SIZE];
	m->code = code;
	m->flags = flags;
	m->d1 = d1;
	m->d2 = d2;
	m->block_size = block_size;
	if (block_size)
		memcpy(m->block.data(), block, block_size);
	sub->queue_count++;

	if (!sub->busy)
		deliver(sub);
}

/* ---------------------------------------------------------------- */
/* MIDI input parsing                                               */

/* s->sysex holds the bytes after F0, ending with F7 */
static void send_sysex(Sc88Hle *sub, int src, const Sc88Hle::Source *s)
{
	const uint8_t *x = s->sysex;
	const uint16_t size = s->sysex_size;
	uint8_t code;
	uint8_t chan = 0;
	uint8_t request = 0;

	if (size >= 9 && x[0] == 0x41 && x[2] == 0x45 && (x[3] == 0x12 || x[3] == 0x11) && sub->raw_45)
		code = RAW_45_CODE;
	else if (size >= 8 && x[0] == 0x41 && (x[2] == 0x42 || x[2] == 0x45) && (x[3] == 0x12 || x[3] == 0x11))
	{
		if (x[1] != sub->dpram[DEVICE_ID_BASE + src])
			return;
		const exclusive_block_t *block = nullptr;
		for (size_t i = 0; i < sizeof(BLOCKS) / sizeof(BLOCKS[0]); i++)
			if (BLOCKS[i].model == x[2] && BLOCKS[i].address == x[4] && (BLOCKS[i].paged || (x[5] & 0xf0) == 0))
				block = &BLOCKS[i];
		if (!block)
			return;
		code = block->code + (block->paged ? (x[5] >> 4) : 0);
		chan = x[5] & 0x0f;
		request = (x[3] == 0x11) ? 0x80 : 0x00;
	}
	else if (size >= 5 && x[0] == 0x7e)
		code = 0xee;
	else if (size >= 5 && x[0] == 0x7f)
		code = 0xef;
	else if (size >= 5 && x[0] == 0x43 && sub->xg)
		code = 0xec;
	else
		return;

	if (size > SC88_HLE_MAX_EXCLUSIVE)
	{
		sub->sysex_drops++;
		return;
	}

	const uint16_t total = size - 1;
	for (uint16_t pos = 0; pos < total; pos += SC88_HLE_BLOCK_SIZE)
	{
		const uint16_t left = total - pos;
		const uint8_t len = left < SC88_HLE_BLOCK_SIZE ? left : SC88_HLE_BLOCK_SIZE;
		const bool more = pos + len < total;
		enqueue(sub, pos ? 0xe7 : code,
				(uint8_t)(SOURCE_FLAGS[src] | 0x80 | (more ? 0x40 : 0) | chan),
				(uint8_t)(len | (pos ? 0 : request)), 0,
				&x[pos], len);
	}
}

void Sc88Hle::midi_byte(int source, uint8_t data)
{
	if (source < 0 || source >= SC88_HLE_SOURCES)
		return;

	Source *s = &src[source];

	sense_left[source] = SC88_HLE_SENSE_PERIODS;
	if (data == SENSING_CODE)
		sense_seen |= 1u << source;

	if (data >= 0xf8)
		return;

	if (data >= 0x80)
	{
		if (s->in_sysex)
		{
			if (data == 0xf7)
			{
				s->sysex[s->sysex_size++] = data;
				send_sysex(this, source, s);
			}
			s->in_sysex = false;
			s->sysex_size = 0;
		}
		if (data == 0xf0)
		{
			s->in_sysex = true;
			s->status = 0;
		}
		else if (data < 0xf0)
		{
			s->status = data;
			s->count = 0;
		}
		else
			s->status = 0;
		return;
	}

	if (s->in_sysex)
	{
		if (s->sysex_size < SC88_HLE_MAX_EXCLUSIVE + 8)
			s->sysex[s->sysex_size++] = data;
		return;
	}
	if (s->status == 0)
		return;

	s->data[s->count++] = data;
	const int type = s->status >> 4;
	const int length = (type == 0xc || type == 0xd) ? 1 : 2;
	if (s->count < length)
		return;
	s->count = 0;

	enqueue(this, type - 7, (s->status & 0x0f) | SOURCE_FLAGS[source],
			s->data[0], (length == 2) ? s->data[1] : 0, nullptr, 0);
}

void Sc88Hle::midi_error(int source)
{
	if (source < 0 || source >= SC88_HLE_SOURCES)
		return;
	post_lost(this, source, SC88_HLE_LOST_ERROR);
}

void Sc88Hle::set_key(int row, int bit, bool down)
{
	if (down)
		keys[row & 3] &= (uint8_t)~(1u << bit);
	else
		keys[row & 3] |= 1u << bit;
}

/* ---------------------------------------------------------------- */
/* MIDI OUT: bytes queued by the main CPU in the dual port RAM ring  */

static uint8_t ring_advance(uint8_t offset, uint16_t count)
{
	return TX_RING_START + (offset - TX_RING_START + count) % (TX_RING_END - TX_RING_START);
}

static void tx_release(Sc88Hle *sub, uint8_t read)
{
	sub->dpram[TX_READ_PTR] = read;
	if (bit(sub->sem, TX_WAIT_BIT))
		enqueue(sub, TX_ROOM_CODE, 0, 0, 0, nullptr, 0);
}

static bool tx_fetch(Sc88Hle *sub, uint8_t *data, bool *head)
{
	int guard = (TX_RING_END - TX_RING_START) / 4 + 1;
	*head = false;
	while (!sub->tx_left)
	{
		if (sub->tx_rd == sub->dpram[TX_WRITE_PTR] || !guard--)
			return false;
		sub->tx_left = sub->dpram[sub->tx_rd];
		sub->tx_end = ring_advance(sub->tx_rd, (sub->tx_left + 4) & ~3);
		sub->tx_rd = ring_advance(sub->tx_rd, 1);
		*head = true;
		if (!sub->tx_left)
		{
			sub->tx_rd = sub->tx_end;
			tx_release(sub, sub->tx_rd);
		}
	}

	*data = sub->dpram[sub->tx_rd];
	sub->tx_rd = ring_advance(sub->tx_rd, 1);
	if (!--sub->tx_left)
	{
		sub->tx_rd = sub->tx_end;
		tx_release(sub, sub->tx_rd);
	}
	return true;
}

static void tx_drain(Sc88Hle *sub)
{
	uint8_t data;
	bool head;

	sub->tx_frames = 0;
	while (tx_fetch(sub, &data, &head))
	{
		if (sub->pause_need)
		{
			sub->pause_need--;
			continue;
		}
		if (head && data == TX_PAUSE_CODE)
		{
			sub->pause_need = 2;
			continue;
		}
		if (sub->midi_out)
			sub->midi_out(sub->user, data);
	}
	sub->tx_running = false;
}

void Sc88Hle::set_unpaced(bool on)
{
	unpaced = on;
	if (on)
		tx_drain(this);
}

static void tx_step(Sc88Hle *sub)
{
	uint8_t data;
	bool head;

	if (sub->unpaced)
	{
		tx_drain(sub);
		return;
	}

	while (tx_fetch(sub, &data, &head))
	{
		if (sub->pause_need)
		{
			sub->pause_count = (sub->pause_count << 8) | data;
			if (--sub->pause_need)
				continue;
			sub->tx_running = true;
			sub->tx_frames = sub->pause_count ? (uint32_t)sub->pause_count * SC88_HLE_PAUSE_UNIT_FRAMES : 1;
			return;
		}
		if (head && data == TX_PAUSE_CODE)
		{
			sub->pause_need = 2;
			sub->pause_count = 0;
			continue;
		}

		if (sub->midi_out)
			sub->midi_out(sub->user, data);

		sub->tx_running = true;
		sub->tx_frames = SC88_HLE_TX_BYTE_FRAMES;
		return;
	}
	sub->tx_running = false;
}

static void sense_in(Sc88Hle *sub)
{
	for (int source = 0; source < SC88_HLE_SOURCES; source++)
	{
		if (sub->sense_left[source])
			sub->sense_left[source]--;
		if (!sub->sense_left[source] && bit(sub->sense_seen, source))
		{
			sub->sense_seen &= (uint8_t)~(1u << source);
			post_lost(sub, source, SC88_HLE_LOST_SENSING);
		}
	}
}

static void sense_out(Sc88Hle *sub)
{
	if (!sub->sense_out_on)
		return;
	if (sub->tx_running || sub->pause_need)
		return;
	if (sub->midi_out)
		sub->midi_out(sub->user, SENSING_CODE);
	sub->tx_running = true;
	sub->tx_frames = SC88_HLE_TX_BYTE_FRAMES;
}

void Sc88Hle::frame()
{
	if (deliver_frames && !--deliver_frames)
	{
		busy = false;
		deliver(this);
	}

	if (tx_running && tx_frames && !--tx_frames)
		tx_step(this);

	if (++sense_phase >= SC88_HLE_SENSE_PERIOD_FRAMES)
	{
		sense_phase = 0;
		sense_in(this);
	}
	if (++sense_out_phase >= SC88_HLE_SENSE_OUT_FRAMES)
	{
		sense_out_phase = 0;
		sense_out(this);
	}
}

/* ---------------------------------------------------------------- the state */

void Sc88Hle::state(StateRegistry *reg)
{
	reg->array(1, dpram);
	reg->array(2, ipcm);
	reg->array(3, ipcer);
	reg->array(4, flags);
	reg->var(5, sem);
	reg->var(6, spcon);
	reg->var(7, pa);
	reg->var(8, pa_dir);
	reg->var(9, pb);
	reg->var(10, pb_dir);
	reg->flag(11, int_state);
	reg->flag(12, in_reset);

	reg->field(13, src.data(), SC88_HLE_SOURCES, &src[0].status);
	reg->field(14, src.data(), SC88_HLE_SOURCES, &src[0].data[0]);
	reg->field(15, src.data(), SC88_HLE_SOURCES, &src[0].data[1]);
	reg->field(16, src.data(), SC88_HLE_SOURCES, &src[0].count);
	reg->field(17, src.data(), SC88_HLE_SOURCES, &src[0].sysex_size);
	reg->flag_field(18, src.data(), SC88_HLE_SOURCES, &src[0].in_sysex);
	for (int n = 0; n < SC88_HLE_SOURCES; n++)
		reg->array(1000 + n, src[n].sysex);

	reg->field(20, queue, SC88_HLE_QUEUE_SIZE, &queue[0].code);
	reg->field(21, queue, SC88_HLE_QUEUE_SIZE, &queue[0].flags);
	reg->field(22, queue, SC88_HLE_QUEUE_SIZE, &queue[0].d1);
	reg->field(23, queue, SC88_HLE_QUEUE_SIZE, &queue[0].d2);
	reg->field(24, queue, SC88_HLE_QUEUE_SIZE, &queue[0].block_size);
	for (int n = 0; n < SC88_HLE_QUEUE_SIZE; n++)
		reg->array(1100 + n, queue[n].block);

	reg->var(26, queue_head);
	reg->var(27, queue_count);
	reg->flag(28, busy);
	reg->var(29, deliver_frames);
	reg->var(30, sem_wait_frames);
	reg->var(state_hint(31), queue_drops);
	reg->var(state_hint(32), sysex_drops);
	reg->var(state_hint(33), block_drops);
	reg->var(34, tx_rd);
	reg->var(35, tx_left);
	reg->var(36, tx_end);
	reg->flag(37, tx_running);
	reg->var(38, tx_frames);
	reg->var(39, pause_need);
	reg->var(40, pause_count);
	reg->var(41, sense_seen);
	reg->array(42, sense_left);
	reg->var(43, sense_phase);
	reg->var(44, sense_out_phase);
	reg->var(45, lost_pending);
	reg->array(46, keys);
}
}
