#include <string.h>
#include "periph/s7_ga.h"
#include "core/state.h"

#define REG_STATUS 0xa
#define REG_MIDI 0xb
#define REG_COUNT 0xc
#define REG_ADDRESS 0xd
#define REG_CONTROL 0xe
#define VECTOR_ADDRESS 0x203a
#define VECTOR_BASE 0x0120
#define MIDI_FRAME_BITS 10

void s7_ga_init(s7_ga_t *ga, i80c196kb_t *cpu, uint8_t *dram, uint32_t clock, const s7_ga_link_t *link)
{
	memset(ga, 0, sizeof(*ga));
	ga->link = *link;
	ga->cpu = cpu;
	ga->dram = dram;
	ga->bit_states = clock / 31250;
}

void s7_ga_reset(s7_ga_t *ga)
{
	memset(ga->regs, 0, sizeof(ga->regs));
	for (int i = 0; i < 8; i++)
		ga->regs[i] = (uint16_t)(0x0780 | ((i & 3) << 4));
	ga->pending = 0;
	ga->line = false;
	ga->dma_ctrl = 0;
	ga->dma_addr = 0;
	ga->dma_count = 0;
	ga->dma_active = false;
	ga->dreq[0] = ga->dreq[1] = false;
	ga->wave_word = 0;
	ga->midi_rx = 0;
	ga->midi_rx_full = false;
	ga->tx_free = 0;
}

/* ---------------------------------------------------------------- interrupts */

static void set_line(s7_ga_t *ga, bool line)
{
	if (line != ga->line)
	{
		ga->line = line;
		i80c196kb_set_pin(ga->cpu, I80C196KB_EXTINT, line);
	}
}

static void update_irq(s7_ga_t *ga)
{
	set_line(ga, (ga->pending & (ga->regs[REG_STATUS] >> 8)) != 0);
}

void s7_ga_irq(s7_ga_t *ga, int source, bool state)
{
	if (state)
		ga->pending |= (uint8_t)(1u << source);
	else
		ga->pending &= (uint8_t)~(1u << source);
	update_irq(ga);
}

int s7_ga_vector(const s7_ga_t *ga)
{
	const uint8_t active = ga->pending & (ga->regs[REG_STATUS] >> 8);
	if (!active)
		return -1;
	return VECTOR_BASE + 4 * __builtin_ctz(active);
}

/* ---------------------------------------------------------------- DMA */

static uint8_t dram_read(const s7_ga_t *ga)
{
	return ga->dram[ga->dma_addr & 0xfffff];
}

static void dram_write(s7_ga_t *ga, uint8_t data)
{
	ga->dram[ga->dma_addr & 0xfffff] = data;
}

/* the source (bits 5-4) and the destination (bits 2-1) of a transfer */
enum { PARTY_SCSI, PARTY_FDC, PARTY_WAVE, PARTY_DRAM };

void s7_ga_dma_service(s7_ga_t *ga)
{
	if (ga->in_service)
		return;
	ga->in_service = true;
	while (ga->dma_active)
	{
		const uint8_t c = ga->dma_ctrl;
		const int from = (c >> 4) & 3, to = (c >> 1) & 3;
		const bool fdc = from == PARTY_FDC || to == PARTY_FDC;
		const bool paced = fdc || from == PARTY_SCSI || to == PARTY_SCSI;
		const int device = fdc ? S7_GA_DEVICE_FDC : S7_GA_DEVICE_SCSI;
		if (paced && !ga->dreq[device])
			break;

		const bool high = ga->dma_count & 1;
		uint8_t data;
		if (from == PARTY_DRAM)
			data = dram_read(ga);
		else if (from == PARTY_WAVE)
		{
			if (!high)
				ga->wave_word = ga->link.wave_read(ga->link.user);
			data = (uint8_t)(ga->wave_word >> (high ? 8 : 0));
		}
		else
			data = ga->link.dma_read(ga->link.user, device);
		if (to == PARTY_DRAM)
			dram_write(ga, data);
		else if (to == PARTY_WAVE)
		{
			if (!high)
				ga->wave_word = data;
			else
				ga->link.wave_write(ga->link.user, (uint16_t)(ga->wave_word | (data << 8)));
		}
		else
			ga->link.dma_write(ga->link.user, device, data);

		ga->dma_addr = (ga->dma_addr + 1) & 0xfffff;
		ga->regs[REG_ADDRESS] = (uint16_t)ga->dma_addr;
		ga->regs[REG_CONTROL] = (uint16_t)((ga->regs[REG_CONTROL] & 0xff00) | ((ga->dma_addr >> 16) & 0x0f));
		ga->regs[REG_COUNT] = --ga->dma_count;
		if (!ga->dma_count)
		{
			ga->dma_active = false;
			if (fdc && ga->link.tc)
				ga->link.tc(ga->link.user, true);
			s7_ga_irq(ga, S7_GA_IRQ_DMA, true);
		}
	}
	ga->in_service = false;
}

void s7_ga_dreq(s7_ga_t *ga, int device, bool state)
{
	ga->dreq[device] = state;
	s7_ga_dma_service(ga);
}

/* ---------------------------------------------------------------- MIDI */

static bool tx_empty(const s7_ga_t *ga)
{
	return ga->cpu->states >= ga->tx_free;
}

bool s7_ga_midi_rx(s7_ga_t *ga, uint8_t data)
{
	if (ga->midi_rx_full)
		return false;
	ga->midi_rx = data;
	ga->midi_rx_full = true;
	s7_ga_irq(ga, S7_GA_IRQ_MIDI_RX, true);
	return true;
}

/* ---------------------------------------------------------------- the registers */

uint16_t s7_ga_peek(const s7_ga_t *ga, unsigned offset)
{
	uint16_t data = ga->regs[offset & 15];
	if (offset == REG_STATUS)
		data = (uint16_t)((data & 0xff00) | (tx_empty(ga) ? 0x02 : 0x00) | (ga->midi_rx_full ? 0x01 : 0x00));
	else if (offset == REG_MIDI)
		data = (uint16_t)((data & 0xff00) | ga->midi_rx);
	return data;
}

uint16_t s7_ga_read(s7_ga_t *ga, unsigned offset, uint16_t mask)
{
	offset &= 15;
	const uint16_t data = s7_ga_peek(ga, offset);
	if (offset == REG_MIDI && (mask & 0x00ff))
	{
		ga->midi_rx_full = false;
		s7_ga_irq(ga, S7_GA_IRQ_MIDI_RX, false);
	}
	else if (offset == REG_CONTROL && (mask & 0xff00) && (ga->pending & (1u << S7_GA_IRQ_DMA)))
		s7_ga_irq(ga, S7_GA_IRQ_DMA, false);
	return data;
}

void s7_ga_write(s7_ga_t *ga, unsigned offset, uint16_t data, uint16_t mask)
{
	offset &= 15;
	if (offset == REG_MIDI && (mask & 0x00ff))
	{
		if (tx_empty(ga))
		{
			ga->tx_free = ga->cpu->states + (uint64_t)MIDI_FRAME_BITS * ga->bit_states;
			if (ga->link.midi_tx)
				ga->link.midi_tx(ga->link.user, (uint8_t)data);
		}
		return;
	}
	ga->regs[offset] = (uint16_t)((ga->regs[offset] & ~mask) | (data & mask));
	if (offset < 8)
		s7_ga_map(ga);
	else if (offset == REG_STATUS && (mask & 0xff00))
		update_irq(ga);
	else if (offset == REG_CONTROL && (mask & 0xff00))
	{
		ga->dma_ctrl = (uint8_t)(ga->regs[REG_CONTROL] >> 8);
		ga->dma_addr = ga->regs[REG_ADDRESS] | ((uint32_t)(ga->regs[REG_CONTROL] & 0x000f) << 16);
		ga->dma_count = ga->regs[REG_COUNT];
		ga->dma_active = true;
		if (ga->link.tc)
			ga->link.tc(ga->link.user, false);
		s7_ga_dma_service(ga);
	}
}

/* ---------------------------------------------------------------- the bus */

static uint8_t space_read(s7_ga_t *ga, uint16_t bank, uint16_t address)
{
	const uint32_t a = s7_ga_address(bank, address);
	if (!s7_ga_boot(bank))
		return ga->dram[a];
	return ga->link.boot_read(ga->link.user, a);
}

static void space_write(s7_ga_t *ga, uint16_t bank, uint16_t address, uint8_t data)
{
	const uint32_t a = s7_ga_address(bank, address);
	if (!s7_ga_boot(bank))
		ga->dram[a] = data;
	else if (ga->link.boot_write)
		ga->link.boot_write(ga->link.user, a, data);
}

static uint8_t bus_fetch(void *user, uint16_t address)
{
	s7_ga_t *ga = user;
	return space_read(ga, s7_ga_bank(ga, true, address), address);
}

static uint16_t data_read16(s7_ga_t *ga, uint16_t address, uint16_t mask)
{
	if (address >= 0xc000 || (address >= 0x0100 && address < 0x0120))
	{
		const uint16_t data = (address >= 0xc000 ? ga->link.io_read(ga->link.user, address, mask)
		                                         : s7_ga_read(ga, (address - 0x0100) >> 1, mask)) & mask;
		if (ga->trace)
			ga->trace(ga->trace_user, ga->cpu->states, false, address, data, mask);
		return data;
	}
	if (address == VECTOR_ADDRESS)
	{
		const int vector = s7_ga_vector(ga);
		if (vector >= 0)
		{
			set_line(ga, false);
			return (uint16_t)vector;
		}
	}
	const uint16_t bank = s7_ga_bank(ga, false, address);
	uint16_t data = 0;
	if (mask & 0x00ff)
		data |= space_read(ga, bank, address);
	if (mask & 0xff00)
		data |= (uint16_t)(space_read(ga, bank, (uint16_t)(address + 1)) << 8);
	return data;
}

static void data_write16(s7_ga_t *ga, uint16_t address, uint16_t data, uint16_t mask)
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
		s7_ga_write(ga, (address - 0x0100) >> 1, data, mask);
		return;
	}
	const uint16_t bank = s7_ga_bank(ga, false, address);
	if (mask & 0x00ff)
		space_write(ga, bank, address, (uint8_t)data);
	if (mask & 0xff00)
		space_write(ga, bank, (uint16_t)(address + 1), (uint8_t)(data >> 8));
}

static uint8_t bus_read8(void *user, uint16_t address)
{
	const uint16_t mask = (address & 1) ? 0xff00 : 0x00ff;
	return (uint8_t)(data_read16(user, address & 0xfffe, mask) >> ((address & 1) * 8));
}

static uint16_t bus_read16(void *user, uint16_t address)
{
	return data_read16(user, address, 0xffff);
}

static void bus_write8(void *user, uint16_t address, uint8_t data)
{
	const unsigned shift = (address & 1) * 8;
	data_write16(user, address & 0xfffe, (uint16_t)(data << shift), (uint16_t)(0xff << shift));
}

static void bus_write16(void *user, uint16_t address, uint16_t data)
{
	data_write16(user, address, data, 0xffff);
}

void s7_ga_bus(s7_ga_t *ga, i80c196kb_bus_t *bus)
{
	bus->fetch = bus_fetch;
	bus->read8 = bus_read8;
	bus->read16 = bus_read16;
	bus->write8 = bus_write8;
	bus->write16 = bus_write16;
	bus->user = ga;
}

static const uint8_t *page_of(s7_ga_t *ga, uint16_t bank, uint16_t address)
{
	const uint32_t a = s7_ga_address(bank, address);
	if (!s7_ga_boot(bank))
		return ga->dram + a;
	return ga->link.boot_page ? ga->link.boot_page(ga->link.user, a) : NULL;
}

void s7_ga_map(s7_ga_t *ga)
{
	i80c196kb_t *cpu = ga->cpu;
	for (unsigned page = 0; page < I80C196KB_PAGES; page++)
	{
		const uint16_t address = (uint16_t)(page << 8);
		const uint16_t fetch_bank = s7_ga_bank(ga, true, address);
		cpu->fetch_page[page] = page_of(ga, fetch_bank, address);
		cpu->read_page[page] = cpu->write_page[page] = NULL;
		if (page < 0x02 || address >= 0xc000)
			continue;
		const uint16_t bank = s7_ga_bank(ga, false, address);
		const uint8_t *p = page_of(ga, bank, address);
		if (page != (VECTOR_ADDRESS >> 8))
			cpu->read_page[page] = p;
		if (!s7_ga_boot(bank))
			cpu->write_page[page] = (uint8_t *)p;
	}
}

/* ---------------------------------------------------------------- the state */

void s7_ga_state(s7_ga_t *ga, state_registry_t *reg)
{
	state_array(reg, 1, ga->regs);
	state_var(reg, 2, ga->pending);
	state_bool(reg, 3, ga->line);
	state_var(reg, 4, ga->dma_ctrl);
	state_var(reg, 5, ga->dma_addr);
	state_var(reg, 6, ga->dma_count);
	state_bool(reg, 7, ga->dma_active);
	state_bool(reg, 8, ga->dreq[0]);
	state_bool(reg, 9, ga->dreq[1]);
	state_var(reg, 10, ga->wave_word);
	state_var(reg, 11, ga->midi_rx);
	state_bool(reg, 12, ga->midi_rx_full);
	state_var(reg, 13, ga->tx_free);
}
