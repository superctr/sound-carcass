#include <bit>
#include <type_traits>
#include <cstring>
#include "periph/s7_ga.h"
#include "core/state.h"

namespace scemu::periph
{

constexpr int REG_STATUS = 0xa;
constexpr int REG_MIDI = 0xb;
constexpr int REG_COUNT = 0xc;
constexpr int REG_ADDRESS = 0xd;
constexpr int REG_CONTROL = 0xe;
constexpr int VECTOR_ADDRESS = 0x203a;
constexpr int VECTOR_BASE = 0x0120;
constexpr int MIDI_FRAME_BITS = 10;

static_assert(std::is_standard_layout_v<S7Ga> && std::is_trivially_copyable_v<S7Ga>, "the chip is plain data");
using namespace scemu::core;
using namespace scemu::cpu;


void S7Ga::init(I80c196kb *processor, uint8_t *memory, uint32_t clock_hz, const S7Ga::Link *wiring)
{
	*this = S7Ga{};
	link = *wiring;
	cpu = processor;
	dram = memory;
	bit_states = clock_hz / 31250;
}

void S7Ga::reset()
{
	regs = {};
	for (int i = 0; i < 8; i++)
		regs[i] = 0x0780 | ((i & 3) << 4);
	pending = 0;
	line = false;
	dma_ctrl = 0;
	dma_addr = 0;
	dma_count = 0;
	dma_active = false;
	dreq[0] = dreq[1] = false;
	wave_word = 0;
	midi_rx = 0;
	midi_rx_full = false;
	tx_free = 0;
}

/* ---------------------------------------------------------------- interrupts */

static void set_line(S7Ga *ga, bool line)
{
	if (line != ga->line)
	{
		ga->line = line;
		ga->cpu->set_pin(I80c196kb::EXTINT, line);
	}
}

static void update_irq(S7Ga *ga)
{
	set_line(ga, (ga->pending & (ga->regs[REG_STATUS] >> 8)) != 0);
}

void S7Ga::irq(int source, bool state)
{
	if (state)
		pending |= 1u << source;
	else
		pending &= (uint8_t)~(1u << source);
	update_irq(this);
}

int S7Ga::vector() const
{
	const uint8_t active = pending & (regs[REG_STATUS] >> 8);
	if (!active)
		return -1;
	return VECTOR_BASE + 4 * std::countr_zero(active);
}

/* ---------------------------------------------------------------- DMA */

static uint8_t dram_read(const S7Ga *ga)
{
	return ga->dram[ga->dma_addr & 0xfffff];
}

static void dram_write(S7Ga *ga, uint8_t data)
{
	ga->dram[ga->dma_addr & 0xfffff] = data;
}

/* the source (bits 5-4) and the destination (bits 2-1) of a transfer */
enum { PARTY_SCSI, PARTY_FDC, PARTY_WAVE, PARTY_DRAM };

void S7Ga::dma_service()
{
	if (in_service)
		return;
	in_service = true;
	while (dma_active)
	{
		const uint8_t c = dma_ctrl;
		const int from = (c >> 4) & 3, to = (c >> 1) & 3;
		const bool fdc = from == PARTY_FDC || to == PARTY_FDC;
		const bool paced = fdc || from == PARTY_SCSI || to == PARTY_SCSI;
		const int device = fdc ? S7_GA_DEVICE_FDC : S7_GA_DEVICE_SCSI;
		if (paced && !dreq[device])
			break;

		const bool high = dma_count & 1;
		uint8_t data;
		if (from == PARTY_DRAM)
			data = dram_read(this);
		else if (from == PARTY_WAVE)
		{
			if (!high)
				wave_word = link.wave_read(link.user);
			data = wave_word >> (high ? 8 : 0);
		}
		else
			data = link.dma_read(link.user, device);
		if (to == PARTY_DRAM)
			dram_write(this, data);
		else if (to == PARTY_WAVE)
		{
			if (!high)
				wave_word = data;
			else
				link.wave_write(link.user, wave_word | (data << 8));
		}
		else
			link.dma_write(link.user, device, data);

		dma_addr = (dma_addr + 1) & 0xfffff;
		regs[REG_ADDRESS] = dma_addr;
		regs[REG_CONTROL] = (regs[REG_CONTROL] & 0xff00) | ((dma_addr >> 16) & 0x0f);
		regs[REG_COUNT] = --dma_count;
		if (!dma_count)
		{
			dma_active = false;
			if (fdc && link.tc)
				link.tc(link.user, true);
			irq(S7_GA_IRQ_DMA, true);
		}
	}
	in_service = false;
}

void S7Ga::set_dreq(int device, bool state)
{
	dreq[device] = state;
	dma_service();
}

/* ---------------------------------------------------------------- MIDI */

static bool tx_empty(const S7Ga *ga)
{
	return ga->cpu->states >= ga->tx_free;
}

bool S7Ga::receive_midi(uint8_t data)
{
	if (midi_rx_full)
		return false;
	midi_rx = data;
	midi_rx_full = true;
	irq(S7_GA_IRQ_MIDI_RX, true);
	return true;
}

/* ---------------------------------------------------------------- the registers */

uint16_t S7Ga::peek(unsigned offset) const
{
	uint16_t data = regs[offset & 15];
	if (offset == REG_STATUS)
		data = (data & 0xff00) | (tx_empty(this) ? 0x02 : 0x00) | (midi_rx_full ? 0x01 : 0x00);
	else if (offset == REG_MIDI)
		data = (data & 0xff00) | midi_rx;
	return data;
}

uint16_t S7Ga::read(unsigned offset, uint16_t mask)
{
	offset &= 15;
	const uint16_t data = peek(offset);
	if (offset == REG_MIDI && (mask & 0x00ff))
	{
		midi_rx_full = false;
		irq(S7_GA_IRQ_MIDI_RX, false);
	}
	else if (offset == REG_CONTROL && (mask & 0xff00) && (pending & (1u << S7_GA_IRQ_DMA)))
		irq(S7_GA_IRQ_DMA, false);
	return data;
}

static void map_fetch(S7Ga *ga, unsigned window);
static void map_data(S7Ga *ga, unsigned window);

void S7Ga::write(unsigned offset, uint16_t data, uint16_t mask)
{
	offset &= 15;
	if (offset == REG_MIDI && (mask & 0x00ff))
	{
		if (tx_empty(this))
		{
			tx_free = cpu->states + (uint64_t)MIDI_FRAME_BITS * bit_states;
			if (link.midi_tx)
				link.midi_tx(link.user, data);
		}
		return;
	}
	const uint16_t was = regs[offset];
	regs[offset] = (regs[offset] & ~mask) | (data & mask);
	if (offset < 8)
	{
		if (regs[offset] == was)
			return;
		if (offset < 4)
			map_fetch(this, offset);
		else
			map_data(this, offset - 4);
	}
	else if (offset == REG_STATUS && (mask & 0xff00))
		update_irq(this);
	else if (offset == REG_CONTROL && (mask & 0xff00))
	{
		dma_ctrl = regs[REG_CONTROL] >> 8;
		dma_addr = regs[REG_ADDRESS] | ((uint32_t)(regs[REG_CONTROL] & 0x000f) << 16);
		dma_count = regs[REG_COUNT];
		dma_active = true;
		if (link.tc)
			link.tc(link.user, false);
		dma_service();
	}
}

/* ---------------------------------------------------------------- the bus */

static uint8_t space_read(S7Ga *ga, uint16_t bank, uint16_t address)
{
	const uint32_t a = s7_ga_address(bank, address);
	if (!s7_ga_boot(bank))
		return ga->dram[a];
	return ga->link.boot_read(ga->link.user, a);
}

static void space_write(S7Ga *ga, uint16_t bank, uint16_t address, uint8_t data)
{
	const uint32_t a = s7_ga_address(bank, address);
	if (!s7_ga_boot(bank))
		ga->dram[a] = data;
	else if (ga->link.boot_write)
		ga->link.boot_write(ga->link.user, a, data);
}

static uint8_t bus_fetch(void *user, uint16_t address)
{
	S7Ga *ga = static_cast<S7Ga *>(user);
	return space_read(ga, ga->bank(true, address), address);
}

static uint16_t data_read16(S7Ga *ga, uint16_t address, uint16_t mask)
{
	if (address >= 0xc000 || (address >= 0x0100 && address < 0x0120))
	{
		const uint16_t data = (address >= 0xc000 ? ga->link.io_read(ga->link.user, address, mask)
		                                         : ga->read((address - 0x0100) >> 1, mask)) & mask;
		if (ga->trace)
			ga->trace(ga->trace_user, ga->cpu->states, false, address, data, mask);
		return data;
	}
	if (address == VECTOR_ADDRESS)
	{
		const int vector = ga->vector();
		if (vector >= 0)
		{
			set_line(ga, false);
			return vector;
		}
	}
	const uint16_t bank = ga->bank(false, address);
	uint16_t data = 0;
	if (mask & 0x00ff)
		data |= space_read(ga, bank, address);
	if (mask & 0xff00)
		data |= space_read(ga, bank, (uint16_t)(address + 1)) << 8;
	return data;
}

static void data_write16(S7Ga *ga, uint16_t address, uint16_t data, uint16_t mask)
{
	if (ga->trace && (address >= 0xc000 || (address >= 0x0100 && address < 0x0120)))
		ga->trace(ga->trace_user, ga->cpu->states, true, address, data & mask, mask);
	if (address >= 0xc000)
	{
		ga->link.io_write(ga->link.user, address, data, mask);
		return;
	}
	if (address >= 0x0100 && address < 0x0120)
	{
		ga->write((address - 0x0100) >> 1, data, mask);
		return;
	}
	const uint16_t bank = ga->bank(false, address);
	if (mask & 0x00ff)
		space_write(ga, bank, address, data);
	if (mask & 0xff00)
		space_write(ga, bank, address + 1, data >> 8);
}

static uint8_t bus_read8(void *user, uint16_t address)
{
	const uint16_t mask = (address & 1) ? 0xff00 : 0x00ff;
	return data_read16(static_cast<S7Ga *>(user), address & 0xfffe, mask) >> ((address & 1) * 8);
}

static uint16_t bus_read16(void *user, uint16_t address)
{
	return data_read16(static_cast<S7Ga *>(user), address, 0xffff);
}

static void bus_write8(void *user, uint16_t address, uint8_t data)
{
	const unsigned shift = (address & 1) * 8;
	data_write16(static_cast<S7Ga *>(user), address & 0xfffe, data << shift, 0xff << shift);
}

static void bus_write16(void *user, uint16_t address, uint16_t data)
{
	data_write16(static_cast<S7Ga *>(user), address, data, 0xffff);
}

void S7Ga::bus(I80c196kb::Bus *bus)
{
	bus->fetch = bus_fetch;
	bus->read8 = bus_read8;
	bus->read16 = bus_read16;
	bus->write8 = bus_write8;
	bus->write16 = bus_write16;
	bus->user = this;
}

static const uint8_t *page_of(S7Ga *ga, uint16_t bank, uint16_t address)
{
	const uint32_t a = s7_ga_address(bank, address);
	if (!s7_ga_boot(bank))
		return ga->dram + a;
	return ga->link.boot_page ? ga->link.boot_page(ga->link.user, a) : nullptr;
}

constexpr unsigned WINDOW_PAGES = 0x4000 >> 8;
constexpr unsigned BLOCK_PAGES = 0x400 >> 8;

static void map_fetch(S7Ga *ga, unsigned window)
{
	const uint16_t bank = ga->regs[window];
	const uint8_t **fetch = ga->cpu->fetch_page;
	for (unsigned page = window * WINDOW_PAGES; page < (window + 1) * WINDOW_PAGES; page += BLOCK_PAGES)
	{
		const uint8_t *p = page_of(ga, bank, page << 8);
		for (unsigned k = 0; k < BLOCK_PAGES; k++)
			fetch[page + k] = p ? p + (k << 8) : nullptr;
	}
}

static void map_data(S7Ga *ga, unsigned window)
{
	I80c196kb *c = ga->cpu;
	const uint16_t bank = ga->regs[4 + window];
	const bool boot = s7_ga_boot(bank);
	for (unsigned page = window * WINDOW_PAGES; page < (window + 1) * WINDOW_PAGES; page += BLOCK_PAGES)
	{
		const uint8_t *p = page < 0xc000 >> 8 ? page_of(ga, bank, page << 8) : nullptr;
		uint8_t *w = p && !boot ? ga->dram + s7_ga_address(bank, page << 8) : nullptr;
		for (unsigned k = 0; k < BLOCK_PAGES; k++)
		{
			const unsigned at = page + k;
			const bool open = at >= 0x02 && p;
			c->read_page[at] = open && at != (VECTOR_ADDRESS >> 8) ? p + (k << 8) : nullptr;
			c->write_page[at] = open && w ? w + (k << 8) : nullptr;
		}
	}
}

void S7Ga::map()
{
	for (unsigned window = 0; window < 4; window++)
	{
		map_fetch(this, window);
		map_data(this, window);
	}
}

/* ---------------------------------------------------------------- the state */

void S7Ga::state(StateRegistry *reg)
{
	reg->array(1, regs);
	reg->var(2, pending);
	reg->flag(3, line);
	reg->var(4, dma_ctrl);
	reg->var(5, dma_addr);
	reg->var(6, dma_count);
	reg->flag(7, dma_active);
	reg->flag(8, dreq[0]);
	reg->flag(9, dreq[1]);
	reg->var(10, wave_word);
	reg->var(11, midi_rx);
	reg->flag(12, midi_rx_full);
	reg->var(13, tx_free);
}
}
