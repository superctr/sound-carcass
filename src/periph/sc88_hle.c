#include <string.h>
#include "periph/sc88_hle.h"
#include "core/state.h"

#define BIT(x, n) (((x) >> (n)) & 1)

static const uint8_t SOURCE_FLAGS[SC88_HLE_SOURCES] = { 0x00, 0x10, 0x20 };

#define TX_RING_START 0x24
#define TX_RING_END 0xc0
#define TX_WRITE_PTR 0xd5
#define TX_READ_PTR 0xd4
#define TX_ROOM_CODE 0xe1
#define TX_WAIT_BIT 5
#define TX_PAUSE_CODE 0xff
#define DEVICE_ID_BASE 0xd0
#define LOST_CODE 0xe0
#define LOST_MARK 0xff
#define SENSING_CODE 0xfe
#define RAW_45_CODE 0xeb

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

static void set_int(sc88_hle_t *sub, bool state)
{
	sub->int_state = state;
	if (sub->irq)
		sub->irq(sub->user, state);
}

void sc88_hle_init(sc88_hle_t *sub, void (*irq)(void *user, bool state), void (*midi_out)(void *user, uint8_t byte), void *user)
{
	memset(sub, 0, sizeof(*sub));
	sub->irq = irq;
	sub->midi_out = midi_out;
	sub->user = user;
	memset(sub->keys, 0xff, sizeof(sub->keys));
}

static void tx_drain(sc88_hle_t *sub);

void sc88_hle_reset(sc88_hle_t *sub)
{
	memset(sub->dpram, 0, sizeof(sub->dpram));
	memset(sub->ipcm, 0, sizeof(sub->ipcm));
	memset(sub->ipcer, 0, sizeof(sub->ipcer));
	memset(sub->flags, 0, sizeof(sub->flags));
	sub->sem = 0x80;
	sub->spcon = 0;
	sub->pa = sub->pa_dir = sub->pb = sub->pb_dir = 0;
	set_int(sub, false);

	memset(sub->src, 0, sizeof(sub->src));
	sub->queue_head = sub->queue_count = 0;
	sub->busy = false;
	sub->deliver_frames = 0;
	sub->sem_wait_frames = 0;

	sub->dpram[TX_READ_PTR] = sub->dpram[TX_WRITE_PTR] = TX_RING_START;
	sub->tx_rd = TX_RING_START;
	sub->tx_left = 0;
	sub->tx_end = TX_RING_START;
	sub->tx_running = false;
	sub->tx_frames = 0;
	sub->pause_need = 0;
	sub->pause_count = 0;

	sub->sense_seen = 0;
	memset(sub->sense_left, 0, sizeof(sub->sense_left));
	sub->sense_phase = sub->sense_out_phase = 0;
	sub->lost_pending = 0;
}

/* ---------------------------------------------------------------- */
/* system bus interface                                             */

static uint8_t port_r(const sc88_hle_t *sub)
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
			if (BIT(strobes, row))
				keys &= sub->keys[row];
		return keys;
	}
	default: return 0xff;
	}
}

static void port_w(sc88_hle_t *sub, uint8_t data)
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

void sc88_hle_reset_w(sc88_hle_t *sub, bool state)
{
	if (sub->in_reset == !state)
		return;
	sub->in_reset = !state;
	if (sub->in_reset)
		sc88_hle_reset(sub);
}

uint8_t sc88_hle_read(sc88_hle_t *sub, uint32_t offset)
{
	offset &= 0xff;
	if (offset < 0xd8)
	{
		sub->flags[offset >> 3] &= (uint8_t)~(1u << (offset & 7));
		return sub->dpram[offset];
	}
	if (offset < 0xdc)
		return sub->ipcm[offset & 3];
	if (offset < 0xe0)
	{
		const uint8_t data = sub->ipcer[offset & 3];
		sub->ipcer[offset & 3] = 0;
		if (offset == 0xdc && sub->int_state)
		{
			set_int(sub, false);
			sub->deliver_frames = SC88_HLE_DELIVER_FRAMES;
		}
		return data;
	}
	if (offset < 0xfb)
		return sub->flags[offset - 0xe0];
	if (offset == 0xfd)
		return sub->sem;
	if (offset == 0xfe)
		return port_r(sub);
	if (offset == 0xff)
		return sub->spcon;
	return 0xff;
}

void sc88_hle_write(sc88_hle_t *sub, uint32_t offset, uint8_t data)
{
	offset &= 0xff;
	if (offset < 0xd8)
	{
		sub->dpram[offset] = data;
		sub->flags[offset >> 3] |= (uint8_t)(1u << (offset & 7));
		if (offset == TX_WRITE_PTR && sub->unpaced)
			tx_drain(sub);
		else if (offset == TX_WRITE_PTR && !sub->tx_running)
		{
			sub->tx_running = true;
			sub->tx_frames = 1;
		}
		return;
	}

	if (offset < 0xdc)
	{
		sub->ipcm[offset & 3] = data;
		if (offset == 0xd8)
			sub->sem &= 0x7f;
	}
	else if (offset == 0xfd)
	{
		const uint8_t bit = (uint8_t)(1u << (data & 7));
		if (BIT(data, 7))
			sub->sem |= bit;
		else
			sub->sem &= (uint8_t)~bit;
		if (!sub->busy && sub->queue_count)
			sub->deliver_frames = SC88_HLE_DELIVER_FRAMES;
	}
	else if (offset == 0xfe)
		port_w(sub, data);
	else if (offset == 0xff)
		sub->spcon = data;
}

/* ---------------------------------------------------------------- */
/* IPC messages to the main CPU                                     */

static void queue(sc88_hle_t *sub, uint8_t code, uint8_t flags, uint8_t d1, uint8_t d2,
		const uint8_t *block, uint8_t block_size);

static void post_lost(sc88_hle_t *sub, int source, uint8_t reason)
{
	queue(sub, LOST_CODE, SOURCE_FLAGS[source], reason, LOST_MARK, NULL, 0);
}

static void flush_lost(sc88_hle_t *sub)
{
	for (int source = 0; source < SC88_HLE_SOURCES && sub->lost_pending && sub->queue_count < SC88_HLE_QUEUE_SIZE; source++)
		if (BIT(sub->lost_pending, source))
		{
			sub->lost_pending &= (uint8_t)~(1u << source);
			post_lost(sub, source, SC88_HLE_LOST_QUEUE);
		}
}

static void deliver(sc88_hle_t *sub)
{
	if (sub->busy || !sub->queue_count)
		return;
	if (sub->listening && !sub->listening(sub->user))
	{
		sub->deliver_frames = SC88_HLE_DELIVER_FRAMES;
		return;
	}

	sub_message_t *m = &sub->queue[sub->queue_head];
	const int src = (m->flags >> 4) & 3;
	if (m->block_size)
	{
		if (BIT(sub->sem, src))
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
		memcpy(&sub->dpram[0], m->block, m->block_size);
		sub->sem |= (uint8_t)(1u << src);
	}

	sub->ipcer[0] = m->code;
	sub->ipcer[1] = m->flags;
	sub->ipcer[2] = m->d1;
	sub->ipcer[3] = m->d2;
	sub->queue_head = (uint8_t)((sub->queue_head + 1) % SC88_HLE_QUEUE_SIZE);
	sub->queue_count--;
	sub->busy = true;
	set_int(sub, true);
	flush_lost(sub);
}

bool sc88_hle_ready(const sc88_hle_t *sub)
{
	return sub->queue_count + (SC88_HLE_MAX_EXCLUSIVE + SC88_HLE_BLOCK_SIZE - 1) / SC88_HLE_BLOCK_SIZE <= SC88_HLE_QUEUE_SIZE;
}

static void queue(sc88_hle_t *sub, uint8_t code, uint8_t flags, uint8_t d1, uint8_t d2,
		const uint8_t *block, uint8_t block_size)
{
	if (sub->queue_count >= SC88_HLE_QUEUE_SIZE)
	{
		sub->queue_drops++;
		if (code != TX_ROOM_CODE)
			sub->lost_pending |= (uint8_t)(1u << ((flags >> 4) & 3));
		return;
	}

	sub_message_t *m = &sub->queue[(sub->queue_head + sub->queue_count) % SC88_HLE_QUEUE_SIZE];
	m->code = code;
	m->flags = flags;
	m->d1 = d1;
	m->d2 = d2;
	m->block_size = block_size;
	if (block_size)
		memcpy(m->block, block, block_size);
	sub->queue_count++;

	if (!sub->busy)
		deliver(sub);
}

/* ---------------------------------------------------------------- */
/* MIDI input parsing                                               */

/* s->sysex holds the bytes after F0, ending with F7 */
static void send_sysex(sc88_hle_t *sub, int src, const sub_source_t *s)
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
		const exclusive_block_t *block = NULL;
		for (size_t i = 0; i < sizeof(BLOCKS) / sizeof(BLOCKS[0]); i++)
			if (BLOCKS[i].model == x[2] && BLOCKS[i].address == x[4] && (BLOCKS[i].paged || (x[5] & 0xf0) == 0))
				block = &BLOCKS[i];
		if (!block)
			return;
		code = (uint8_t)(block->code + (block->paged ? (x[5] >> 4) : 0));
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

	const uint16_t total = (uint16_t)(size - 1);
	for (uint16_t pos = 0; pos < total; pos += SC88_HLE_BLOCK_SIZE)
	{
		const uint16_t left = (uint16_t)(total - pos);
		const uint8_t len = (uint8_t)(left < SC88_HLE_BLOCK_SIZE ? left : SC88_HLE_BLOCK_SIZE);
		const bool more = pos + len < total;
		queue(sub, pos ? 0xe7 : code,
				(uint8_t)(SOURCE_FLAGS[src] | 0x80 | (more ? 0x40 : 0) | chan),
				(uint8_t)(len | (pos ? 0 : request)), 0,
				&x[pos], len);
	}
}

void sc88_hle_midi_byte(sc88_hle_t *sub, int source, uint8_t data)
{
	if (source < 0 || source >= SC88_HLE_SOURCES)
		return;

	sub_source_t *s = &sub->src[source];

	sub->sense_left[source] = SC88_HLE_SENSE_PERIODS;
	if (data == SENSING_CODE)
		sub->sense_seen |= (uint8_t)(1u << source);

	if (data >= 0xf8)
		return;

	if (data >= 0x80)
	{
		if (s->in_sysex)
		{
			if (data == 0xf7)
			{
				s->sysex[s->sysex_size++] = data;
				send_sysex(sub, source, s);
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

	queue(sub, (uint8_t)(type - 7), (uint8_t)((s->status & 0x0f) | SOURCE_FLAGS[source]),
			s->data[0], (length == 2) ? s->data[1] : 0, NULL, 0);
}

void sc88_hle_midi_error(sc88_hle_t *sub, int source)
{
	if (source < 0 || source >= SC88_HLE_SOURCES)
		return;
	post_lost(sub, source, SC88_HLE_LOST_ERROR);
}

void sc88_hle_set_key(sc88_hle_t *sub, int row, int bit, bool down)
{
	if (down)
		sub->keys[row & 3] &= (uint8_t)~(1u << bit);
	else
		sub->keys[row & 3] |= (uint8_t)(1u << bit);
}

/* ---------------------------------------------------------------- */
/* MIDI OUT: bytes queued by the main CPU in the dual port RAM ring  */

static uint8_t ring_advance(uint8_t offset, uint16_t count)
{
	return (uint8_t)(TX_RING_START + (offset - TX_RING_START + count) % (TX_RING_END - TX_RING_START));
}

static void tx_release(sc88_hle_t *sub, uint8_t read)
{
	sub->dpram[TX_READ_PTR] = read;
	if (BIT(sub->sem, TX_WAIT_BIT))
		queue(sub, TX_ROOM_CODE, 0, 0, 0, NULL, 0);
}

static bool tx_fetch(sc88_hle_t *sub, uint8_t *data, bool *head)
{
	int guard = (TX_RING_END - TX_RING_START) / 4 + 1;
	*head = false;
	while (!sub->tx_left)
	{
		if (sub->tx_rd == sub->dpram[TX_WRITE_PTR] || !guard--)
			return false;
		sub->tx_left = sub->dpram[sub->tx_rd];
		sub->tx_end = ring_advance(sub->tx_rd, (uint16_t)((sub->tx_left + 4) & ~3));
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

static void tx_drain(sc88_hle_t *sub)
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

void sc88_hle_set_unpaced(sc88_hle_t *sub, bool on)
{
	sub->unpaced = on;
	if (on)
		tx_drain(sub);
}

static void tx_step(sc88_hle_t *sub)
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
			sub->pause_count = (uint16_t)((sub->pause_count << 8) | data);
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

static void sense_in(sc88_hle_t *sub)
{
	for (int source = 0; source < SC88_HLE_SOURCES; source++)
	{
		if (sub->sense_left[source])
			sub->sense_left[source]--;
		if (!sub->sense_left[source] && BIT(sub->sense_seen, source))
		{
			sub->sense_seen &= (uint8_t)~(1u << source);
			post_lost(sub, source, SC88_HLE_LOST_SENSING);
		}
	}
}

static void sense_out(sc88_hle_t *sub)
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

void sc88_hle_frame(sc88_hle_t *sub)
{
	if (sub->deliver_frames && !--sub->deliver_frames)
	{
		sub->busy = false;
		deliver(sub);
	}

	if (sub->tx_running && sub->tx_frames && !--sub->tx_frames)
		tx_step(sub);

	if (++sub->sense_phase >= SC88_HLE_SENSE_PERIOD_FRAMES)
	{
		sub->sense_phase = 0;
		sense_in(sub);
	}
	if (++sub->sense_out_phase >= SC88_HLE_SENSE_OUT_FRAMES)
	{
		sub->sense_out_phase = 0;
		sense_out(sub);
	}
}

/* ---------------------------------------------------------------- the state */

void sc88_hle_state(sc88_hle_t *sub, state_registry_t *reg)
{
	state_array(reg, 1, sub->dpram);
	state_array(reg, 2, sub->ipcm);
	state_array(reg, 3, sub->ipcer);
	state_array(reg, 4, sub->flags);
	state_var(reg, 5, sub->sem);
	state_var(reg, 6, sub->spcon);
	state_var(reg, 7, sub->pa);
	state_var(reg, 8, sub->pa_dir);
	state_var(reg, 9, sub->pb);
	state_var(reg, 10, sub->pb_dir);
	state_bool(reg, 11, sub->int_state);
	state_bool(reg, 12, sub->in_reset);

	state_field(reg, 13, sub->src, SC88_HLE_SOURCES, status);
	state_field(reg, 14, sub->src, SC88_HLE_SOURCES, data[0]);
	state_field(reg, 15, sub->src, SC88_HLE_SOURCES, data[1]);
	state_field(reg, 16, sub->src, SC88_HLE_SOURCES, count);
	state_field(reg, 17, sub->src, SC88_HLE_SOURCES, sysex_size);
	state_bool_field(reg, 18, sub->src, SC88_HLE_SOURCES, in_sysex);
	for (int n = 0; n < SC88_HLE_SOURCES; n++)
		state_array(reg, 1000 + n, sub->src[n].sysex);

	state_field(reg, 20, sub->queue, SC88_HLE_QUEUE_SIZE, code);
	state_field(reg, 21, sub->queue, SC88_HLE_QUEUE_SIZE, flags);
	state_field(reg, 22, sub->queue, SC88_HLE_QUEUE_SIZE, d1);
	state_field(reg, 23, sub->queue, SC88_HLE_QUEUE_SIZE, d2);
	state_field(reg, 24, sub->queue, SC88_HLE_QUEUE_SIZE, block_size);
	for (int n = 0; n < SC88_HLE_QUEUE_SIZE; n++)
		state_array(reg, 1100 + n, sub->queue[n].block);

	state_var(reg, 26, sub->queue_head);
	state_var(reg, 27, sub->queue_count);
	state_bool(reg, 28, sub->busy);
	state_var(reg, 29, sub->deliver_frames);
	state_var(reg, 30, sub->sem_wait_frames);
	state_var(reg, STATE_HINT(31), sub->queue_drops);
	state_var(reg, STATE_HINT(32), sub->sysex_drops);
	state_var(reg, STATE_HINT(33), sub->block_drops);
	state_var(reg, 34, sub->tx_rd);
	state_var(reg, 35, sub->tx_left);
	state_var(reg, 36, sub->tx_end);
	state_bool(reg, 37, sub->tx_running);
	state_var(reg, 38, sub->tx_frames);
	state_var(reg, 39, sub->pause_need);
	state_var(reg, 40, sub->pause_count);
	state_var(reg, 41, sub->sense_seen);
	state_array(reg, 42, sub->sense_left);
	state_var(reg, 43, sub->sense_phase);
	state_var(reg, 44, sub->sense_out_phase);
	state_var(reg, 45, sub->lost_pending);
	state_array(reg, 46, sub->keys);
}
