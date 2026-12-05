#include <stdlib.h>
#include <string.h>
#include "board/sc8850.h"
#include "board/matrix.h"
#include "scemu/scemu_internal.h"
#include "periph/wave_rom.h"

#define GA_SCAN_FRAMES 8
#define GA_TICK_FRAMES 320
#define GA_SEQUENCER_FRAMES 32

#define GA_SOURCE_SWITCHES 0
#define GA_SOURCE_ENCODER 1
#define GA_SOURCE_UIPC_TX 2
#define GA_SOURCE_UIPC_RX 3
#define GA_SOURCE_TICK 10
#define GA_SOURCE_SEQUENCER 11

#define GA_LEDS_LOW 0x38
#define GA_LEDS_HIGH 0x39
#define GA_ENABLE_LOW 0x3e
#define GA_ENABLE_HIGH 0x3f
#define GA_SOURCE 0x40
#define GA_ENCODER 0x42
#define GA_SWITCH 0x43

#define PE_MUTE_RELEASE 0x2000
#define PA_EVENT 0x0100


const char *sc8850_validate_roms(sc_model_t model, const scemu_roms_t *roms)
{
	if (model != SC_MODEL_SC8850)
		return "not an SC-8850";
	if (!roms->boot_rom || roms->boot_rom_size != SC8850_BOOT_ROM_SIZE)
		return "boot ROM must be 64 KB";
	if (!roms->program_rom || roms->program_rom_size != SC8850_PROGRAM_ROM_SIZE)
		return "program flash must be 1 MB";
	if (!roms->tone_rom || roms->tone_rom_size != SC8850_TONE_ROM_SIZE)
		return "tone flash must be 2 MB";
	return wave_set_check(&WAVE_SET_SC8850, roms);
}

/* ---------------------------------------------------------------- the gate array */

static void ga_present(sc8850_t *b)
{
	sc8850_ga_t *ga = &b->ga;
	const uint16_t enabled = ga->requests & (uint16_t)(ga->regs[GA_ENABLE_LOW] | (ga->regs[GA_ENABLE_HIGH] << 8));
	if (ga->pending || !enabled)
		return;
	ga->source = 0;
	while (!((enabled >> ga->source) & 1))
		ga->source++;
	ga->pending = true;
	sh2_set_irq(&b->cpu, SH2_IRQ2, true);
}

static void ga_raise(sc8850_t *b, int source)
{
	b->ga.requests |= (uint16_t)(1u << source);
	ga_present(b);
}

static void ga_lower(sc8850_t *b)
{
	sc8850_ga_t *ga = &b->ga;
	ga->requests &= (uint16_t)~(1u << ga->source);
	ga->pending = false;
	sh2_set_irq(&b->cpu, SH2_IRQ2, false);
	ga_present(b);
}

static void ga_update_leds(sc8850_ga_t *ga)
{
	const uint8_t low = ga->regs[GA_LEDS_LOW], high = ga->regs[GA_LEDS_HIGH];
	uint32_t leds = 0;
	if (!(low & 0x01))
		leds |= 1u << SCEMU_SC_LED_SOLO;
	if (!(low & 0x02))
		leds |= 1u << SCEMU_SC_LED_MUTE;
	if (!(high & 0x01))
		leds |= 1u << SCEMU_SC_LED_EDIT;
	if (!(high & 0x02))
		leds |= 1u << SCEMU_SC_LED_DRUM;
	if (!(high & 0x04))
		leds |= 1u << SCEMU_SC_LED_EFFECTS;
	ga->leds = leds;
}

static void ga_reset(sc8850_t *b)
{
	sc8850_ga_t *ga = &b->ga;
	memset(ga->regs, 0, sizeof(ga->regs));
	memset(ga->key_state, 0, sizeof(ga->key_state));
	ga->requests = 0;
	ga->source = 0;
	ga->event = 0;
	ga->pending = false;
	ga->encoder = 0;
	ga->scan_position = 0;
	ga->scan_encoder = false;
	ga->scan_frames = 0;
	ga->tick_frames = 0;
	ga->sequencer_frames = 0;
	ga_update_leds(ga);
}

static uint8_t ga_read(sc8850_t *b, uint32_t offset)
{
	sc8850_ga_t *ga = &b->ga;
	switch (offset)
	{
	case GA_SOURCE:
	{
		const uint8_t data = ga->source;
		if (ga->source > GA_SOURCE_ENCODER)
			ga_lower(b);
		return data;
	}
	case GA_ENCODER:
	{
		const int32_t clamped = ga->encoder < -128 ? -128 : ga->encoder > 127 ? 127 : ga->encoder;
		ga->encoder -= clamped;
		ga_lower(b);
		return (uint8_t)clamped;
	}
	case GA_SWITCH:
	{
		const uint8_t data = ga->event;
		ga_lower(b);
		return data;
	}
	default:
		return ga->regs[offset];
	}
}

static void ga_write(sc8850_t *b, uint32_t offset, uint8_t data)
{
	sc8850_ga_t *ga = &b->ga;
	ga->regs[offset] = data;
	switch (offset)
	{
	case GA_LEDS_LOW:
	case GA_LEDS_HIGH:
		ga_update_leds(ga);
		break;
	case GA_ENABLE_LOW:
	case GA_ENABLE_HIGH:
		ga_present(b);
		break;
	default:
		break;
	}
}

static void ga_scan(sc8850_t *b)
{
	sc8850_ga_t *ga = &b->ga;
	if (ga->requests & 0x0003)
		return;

	ga->scan_encoder = !ga->scan_encoder;
	if (ga->scan_encoder && ga->encoder != 0)
	{
		ga_raise(b, GA_SOURCE_ENCODER);
		return;
	}

	for (int n = 0; n < 32; n++)
	{
		ga->scan_position = (uint8_t)((ga->scan_position + 1) & 0x1f);
		const int row = ga->scan_position >> 3, column = ga->scan_position & 7;
		const uint8_t mask = (uint8_t)(1u << column);
		if (((ga->keys[row] ^ ga->key_state[row]) & mask) == 0)
			continue;
		ga->key_state[row] ^= mask;
		const bool up = ((ga->key_state[row] & mask) != 0) == (column == 7);
		ga->event = (uint8_t)((up ? 0x80 : 0x00) | (row << 3) | column);
		ga_raise(b, GA_SOURCE_SWITCHES);
		return;
	}
}

static void ga_frame(sc8850_t *b)
{
	sc8850_ga_t *ga = &b->ga;
	const uint32_t rate = xp_frame_rate(&b->master);
	if (++ga->scan_frames >= xp_frames_for(GA_SCAN_FRAMES, rate))
	{
		ga->scan_frames = 0;
		ga_scan(b);
	}
	if (++ga->tick_frames >= xp_frames_for(GA_TICK_FRAMES, rate))
	{
		ga->tick_frames = 0;
		ga_raise(b, GA_SOURCE_TICK);
	}
	if (++ga->sequencer_frames >= xp_frames_for(GA_SEQUENCER_FRAMES, rate))
	{
		ga->sequencer_frames = 0;
		ga_raise(b, GA_SOURCE_SEQUENCER);
	}
	if (uipc_waiting(&b->uipc))
		ga_raise(b, GA_SOURCE_UIPC_RX);
}

/* ---------------------------------------------------------------- the USB controller's mailboxes */

static void uipc_rx_event(void *user)
{
	ga_raise(user, GA_SOURCE_UIPC_RX);
}

static void uipc_tx_event(void *user)
{
	ga_raise(user, GA_SOURCE_UIPC_TX);
}

static void uipc_midi_out(void *user, int port, const uint8_t *bytes, size_t count)
{
	sc8850_t *b = user;
	if (b->midi_out)
		b->midi_out(port, bytes, count, b->midi_out_user);
}

static scemu_computer_switch_t uipc_computer_switch(void *user)
{
	return ((sc8850_t *)user)->computer_switch;
}

/* ---------------------------------------------------------------- the chips' wiring */

static void master_irq(void *user, bool state)
{
	sc8850_t *b = user;
	sh2_set_irq(&b->cpu, SH2_IRQ1, state);
}

static void slave_irq(void *user, bool state)
{
	sc8850_t *b = user;
	sh2_set_irq(&b->cpu, SH2_IRQ0, state);
}

static int32_t master_link_in(void *user, int strobe)
{
	sc8850_t *b = user;
	return xp_port_a_out(&b->slave, strobe);
}

static int32_t slave_link_in(void *user, int strobe)
{
	sc8850_t *b = user;
	return xp_port_a_out(&b->master, strobe);
}

static void slave_port_out(void *user, int port, int32_t word)
{
	sc8850_t *b = user;
	if ((port >> 1) != XP_PORT_C)
		return;
	lsp_serial_write(&b->lsp, port & 1, word);
	if (port & 1)
		lsp_run_sample(&b->lsp);
}

static int32_t slave_port_b_in(void *user, int group)
{
	sc8850_t *b = user;
	return -(lsp_serial_read(&b->lsp, group & 1) >> 8);
}

/* ---------------------------------------------------------------- the SH-2's bus */

enum { DEV_NONE, DEV_DRAM, DEV_GLCD, DEV_UIPC0, DEV_UIPC1, DEV_LSP, DEV_GA, DEV_SLAVE, DEV_MASTER, DEV_PROGRAM_FLASH, DEV_TONE_FLASH };

static int decode(uint32_t address, uint32_t *offset)
{
	if (address & 0x01000000)
	{
		*offset = address & (SC8850_DRAM_SIZE - 1);
		return DEV_DRAM;
	}
	switch ((address >> 22) & 3)
	{
	case 0:
		if ((address & 0xffffff) < SC8850_BOOT_ROM_SIZE)
			return DEV_NONE;
		*offset = address & (SC8850_PROGRAM_ROM_SIZE - 1);
		return DEV_PROGRAM_FLASH;
	case 3:
		*offset = address & (SC8850_TONE_ROM_SIZE - 1);
		return DEV_TONE_FLASH;
	case 1:
		switch ((address >> 18) & 0xf)
		{
		case 0x4: *offset = address & 1; return DEV_GLCD;
		case 0x5: *offset = address & 1; return DEV_UIPC0;
		case 0x6: *offset = address & 1; return DEV_UIPC1;
		case 0x7: *offset = address & 0xf; return DEV_LSP;
		case 0xb: *offset = address & 0xff; return DEV_GA;
		default: return DEV_NONE;
		}
	case 2:
		*offset = address & 0x3fff;
		if ((address & 0xffc000) == 0x00a00000)
			return DEV_SLAVE;
		if ((address & 0xffc000) == 0x00a80000)
			return DEV_MASTER;
		return DEV_NONE;
	default:
		return DEV_NONE;
	}
}

static uint8_t bus_read8(void *user, uint32_t address)
{
	sc8850_t *b = user;
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_DRAM:  return b->dram[offset];
	case DEV_GLCD:  return glcd_read(&b->glcd, offset);
	case DEV_UIPC0: return uipc_read(&b->uipc, 0, offset);
	case DEV_UIPC1: return uipc_read(&b->uipc, 1, offset);
	case DEV_LSP:   return lsp_host_read(&b->lsp, offset);
	case DEV_GA:    return ga_read(b, offset);
	case DEV_SLAVE:
	{
		const uint16_t word = xp_read(&b->slave, offset >> 1, (address & 1) ? 0x00ff : 0xff00);
		return (uint8_t)((address & 1) ? word : word >> 8);
	}
	case DEV_MASTER:
	{
		const uint16_t word = xp_read(&b->master, offset >> 1, (address & 1) ? 0x00ff : 0xff00);
		return (uint8_t)((address & 1) ? word : word >> 8);
	}
	case DEV_PROGRAM_FLASH:
	{
		const uint16_t word = flash_read(&b->program_flash, offset);
		return (uint8_t)((address & 1) ? word : word >> 8);
	}
	case DEV_TONE_FLASH:
	{
		const uint16_t word = flash_read(&b->tone_flash, offset);
		return (uint8_t)((address & 1) ? word : word >> 8);
	}
	default:        return 0;
	}
}

static uint16_t bus_read16(void *user, uint32_t address)
{
	sc8850_t *b = user;
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_DRAM:   return (uint16_t)((b->dram[offset] << 8) | b->dram[offset + 1]);
	case DEV_SLAVE:  return xp_read(&b->slave, offset >> 1, 0xffff);
	case DEV_MASTER: return xp_read(&b->master, offset >> 1, 0xffff);
	case DEV_PROGRAM_FLASH: return flash_read(&b->program_flash, offset);
	case DEV_TONE_FLASH:    return flash_read(&b->tone_flash, offset);
	case DEV_NONE:   return 0;
	default:         return (uint16_t)((bus_read8(user, address) << 8) | bus_read8(user, address + 1));
	}
}

static void flash_bus_write(sc8850_t *b, flash_t *f, uint32_t offset, uint16_t data)
{
	flash_write(f, offset, data);
	if (sh2_bypass(&b->cpu, f->data, !flash_in_array(f)))
		sh2_jit_remap(&b->cpu);
	if (f->erased)
	{
		f->erased = false;
		b->code_flush_pending = true;
	}
}

static void bus_write8(void *user, uint32_t address, uint8_t data)
{
	sc8850_t *b = user;
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_DRAM:
		b->dram[offset] = data;
		sh2_jit_written(&b->cpu, 0x01000000 + offset, 1);
		break;
	case DEV_GLCD:   glcd_write(&b->glcd, offset, data); break;
	case DEV_LSP:    lsp_host_write(&b->lsp, offset, data); b->tg_written = b->frame; break;
	case DEV_UIPC0:  uipc_write(&b->uipc, 0, offset, data); break;
	case DEV_UIPC1:  uipc_write(&b->uipc, 1, offset, data); break;
	case DEV_GA:     ga_write(b, offset, data); break;
	case DEV_SLAVE:  xp_write(&b->slave, offset >> 1, (uint16_t)(data * 0x101), (address & 1) ? 0x00ff : 0xff00); b->tg_written = b->frame; break;
	case DEV_MASTER: xp_write(&b->master, offset >> 1, (uint16_t)(data * 0x101), (address & 1) ? 0x00ff : 0xff00); b->tg_written = b->frame; break;
	case DEV_PROGRAM_FLASH: flash_bus_write(b, &b->program_flash, offset, data); break;
	case DEV_TONE_FLASH:    flash_bus_write(b, &b->tone_flash, offset, data); break;
	default: break;
	}
}

static void bus_write16(void *user, uint32_t address, uint16_t data)
{
	sc8850_t *b = user;
	uint32_t offset;
	switch (decode(address, &offset))
	{
	case DEV_DRAM:
		b->dram[offset] = (uint8_t)(data >> 8);
		b->dram[offset + 1] = (uint8_t)data;
		sh2_jit_written(&b->cpu, 0x01000000 + offset, 2);
		break;
	case DEV_SLAVE:
		xp_write(&b->slave, offset >> 1, data, 0xffff);
		b->tg_written = b->frame;
		break;
	case DEV_MASTER:
		xp_write(&b->master, offset >> 1, data, 0xffff);
		b->tg_written = b->frame;
		break;
	case DEV_PROGRAM_FLASH:
		flash_bus_write(b, &b->program_flash, offset, data);
		break;
	case DEV_TONE_FLASH:
		flash_bus_write(b, &b->tone_flash, offset, data);
		break;
	case DEV_NONE:
		break;
	default:
		bus_write8(user, address, (uint8_t)(data >> 8));
		bus_write8(user, address + 1, (uint8_t)data);
		break;
	}
}

static uint16_t bus_read_port(void *user, int port)
{
	sc8850_t *b = user;
	if (port == SH2_PORT_A)
		return b->ga.pending ? 0x0000 : PA_EVENT;
	return 0;
}

static void bus_write_port(void *user, int port, uint16_t data, uint16_t ior)
{
	sc8850_t *b = user;
	if (port == SH2_PORT_E && (ior & PE_MUTE_RELEASE))
		b->mute = !(data & PE_MUTE_RELEASE);
}

static uint16_t bus_read_adc(void *user, int channel)
{
	sc8850_t *b = user;
	if (channel != 0)
		return 0;
	switch (b->computer_switch)
	{
	case SCEMU_COMPUTER_PC1: return 0x180;
	case SCEMU_COMPUTER_PC2: return 0x280;
	case SCEMU_COMPUTER_MAC: return 0x3ff;
	default:                 return 0x000;
	}
}

static void bus_sci_tx(void *user, int channel, uint8_t byte)
{
	sc8850_t *b = user;
	if (channel == SH2_SCI0 && b->midi_out)
		b->midi_out(SC_MIDI_IN_A, &byte, 1, b->midi_out_user);
}

/* ---------------------------------------------------------------- lifetime */

bool sc8850_init(sc8850_t *b, sc_model_t model, const scemu_roms_t *roms, const scemu_config_t *config)
{
	memset(b, 0, sizeof(*b));
	analog_stage_init(&b->analog, &xv_out_circuits[XV_OUT_SC8850], &b->analog_model);
	midi_queue_init(&b->midi, SC8850_MIDI_PORTS, SC8850_SAMPLE_RATE);
	jit_alloc_init(&b->jit, config);

	uint64_t id = WAVE_ID_SEED;
	id = wave_hash_add(id, roms->boot_rom, roms->boot_rom_size);
	id = wave_hash_add(id, roms->program_rom, roms->program_rom_size);
	id = wave_hash_add(id, roms->tone_rom, roms->tone_rom_size);

	b->boot_rom = scemu_copy(roms->boot_rom, SC8850_BOOT_ROM_SIZE);
	b->program_rom = scemu_copy(roms->program_rom, SC8850_PROGRAM_ROM_SIZE);
	b->tone_rom = scemu_copy(roms->tone_rom, SC8850_TONE_ROM_SIZE);
	if (!b->boot_rom || !b->program_rom || !b->tone_rom)
		return false;
	flash_init(&b->program_flash, b->program_rom, SC8850_PROGRAM_ROM_SIZE, SC8850_PROGRAM_FLASH_DEVICE);
	flash_init(&b->tone_flash, b->tone_rom, SC8850_TONE_ROM_SIZE, SC8850_TONE_FLASH_DEVICE);

	const wave_set_t *wave = &WAVE_SET_SC8850;
	b->wave_rom_size = wave->size;
	if (!(b->wave_rom = wave_set_take(wave, roms, &b->wave_owned)))
		return false;
	b->rom_id = wave_hash_add(id, b->wave_rom, b->wave_rom_size);

	sh2_bus_t bus =
	{
		bus_read8, bus_read16, NULL, bus_write8, bus_write16, NULL,
		bus_read_port, bus_write_port, bus_read_adc, bus_sci_tx, b
	};
	sh2_init(&b->cpu, &bus);
	sh2_map(&b->cpu, 0x00000000, SC8850_BOOT_ROM_SIZE, b->boot_rom, false);
	sh2_map(&b->cpu, 0x00200000, SC8850_PROGRAM_ROM_SIZE, b->program_rom, false);
	sh2_map(&b->cpu, 0x00d00000, SC8850_TONE_ROM_SIZE, b->tone_rom, false);
	sh2_map(&b->cpu, 0x01000000, SC8850_DRAM_SIZE, b->dram, true);
	sh2_jit_attach(&b->cpu, &b->jit);
	if (config->sh2_interpreter)
		b->cpu.jit_enabled = false;

	xp_link_t master_link = { master_irq, NULL, master_link_in, NULL, b };
	xp_link_t slave_link = { slave_irq, slave_port_out, slave_link_in, slave_port_b_in, b };
	space_init(&b->wave_space, 8, space_pulled_up, b);
	wave_map_selects(&b->wave_space, b->wave_rom, b->wave_rom_size, 0x400000);
	if (!xp_init(&b->master, &master_link, &b->jit, &b->wave_space.bus))
		return false;
	if (!xp_init(&b->slave, &slave_link, &b->jit, &b->wave_space.bus))
		return false;
	if (!lsp_init(&b->lsp, &b->jit))
		return false;
	glcd_init(&b->glcd);
	uipc_link_t uipc_link = { uipc_rx_event, uipc_tx_event, uipc_midi_out, uipc_computer_switch, b };
	uipc_init(&b->uipc, &uipc_link, false);
	return true;
}

void sc8850_release(sc8850_t *b)
{
	sh2_jit_detach(&b->cpu);
	lsp_release(&b->lsp);
	xp_release(&b->slave);
	xp_release(&b->master);
	free(b->wave_owned);
	free(b->tone_rom);
	free(b->program_rom);
	free(b->boot_rom);
	b->wave_rom = NULL;
	b->wave_owned = NULL;
	b->tone_rom = NULL;
	b->program_rom = NULL;
	b->boot_rom = NULL;
}

void sc8850_reset(sc8850_t *b)
{
	analog_stage_reset(&b->analog);
	b->cpu_overshoot = 0;
	b->mute = true;
	b->frame = 0;
	b->tg_written = 0;
	b->code_flush_pending = false;
	uipc_reset(&b->uipc);
	midi_queue_reset(&b->midi);
	xp_reset(&b->master);
	xp_reset(&b->slave);
	lsp_reset(&b->lsp);
	glcd_reset(&b->glcd);
	flash_reset(&b->program_flash);
	flash_reset(&b->tone_flash);
	sh2_bypass(&b->cpu, NULL, false);
	sh2_jit_remap(&b->cpu);
	ga_reset(b);
	sh2_reset(&b->cpu);
}

/* ---------------------------------------------------------------- the frame */

static bool midi_take(void *user, int port, uint8_t byte)
{
	sc8850_t *b = user;
	if (uipc_host(&b->uipc))
		return uipc_offer(&b->uipc, port, byte);
	if (port >= 2)
		return true;
	if (b->cpu.sci[port].rx_pending)
		return false;
	sh2_sci_rx(&b->cpu, port, byte);
	return true;
}

void sc8850_deliver_midi(sc8850_t *b)
{
	b->midi.unpaced = uipc_host(&b->uipc);
	midi_queue_deliver(&b->midi, (uint32_t)b->frame, midi_take, b);
}

void sc8850_run_frame(sc8850_t *b)
{
	const uint32_t rate = xp_frame_rate(&b->master);
	midi_queue_set_rate(&b->midi, rate);
	sc8850_deliver_midi(b);

	const int cycles = (int)(xp_per_frame(SC8850_SH2_CYCLES_PER_FRAME, rate) - b->cpu_overshoot);
	const int ran = sh2_run(&b->cpu, cycles);
	if (b->code_flush_pending)
	{
		b->code_flush_pending = false;
		sh2_jit_flush(&b->cpu);
	}
	b->cpu_overshoot = ran > cycles ? (uint32_t)(ran - cycles) : 0;

	ga_frame(b);
	uipc_frame(&b->uipc);
	xp_run_frame(&b->master);
	xp_run_frame(&b->slave);
	glcd_frame(&b->glcd);
	if (b->analog.on)
	{
		int32_t words[4];
		for (int n = 0; n < 4; n++)
			words[n] = xp_output(&b->master, 2 + n);
		analog_stage_run(&b->analog, words, xp_frame_rate(&b->master));
	}
	b->frame++;
}

bool sc8850_idle(const sc8850_t *b)
{
	return !b->mute && b->frame - b->tg_written >= SC8850_IDLE_FRAMES;
}

/* ---------------------------------------------------------------- the panel */

static const matrix_key_t KEYS[] =
{
	{ SCEMU_BUTTON_MAP, MATRIX_KEY(0, 0) }, { SCEMU_BUTTON_F4, MATRIX_KEY(0, 1) },
	{ SCEMU_BUTTON_F3, MATRIX_KEY(0, 2) },
	{ SCEMU_BUTTON_F2, MATRIX_KEY(0, 3) }, { SCEMU_BUTTON_F1, MATRIX_KEY(0, 4) },
	{ SCEMU_BUTTON_VALUE, MATRIX_KEY(0, 7) },
	{ SCEMU_BUTTON_EDIT, MATRIX_KEY(1, 0) }, { SCEMU_BUTTON_DRUM, MATRIX_KEY(1, 1) },
	{ SCEMU_BUTTON_EFFECTS, MATRIX_KEY(1, 2) },
	{ SCEMU_BUTTON_SHIFT, MATRIX_KEY(1, 3) }, { SCEMU_BUTTON_PREVIEW, MATRIX_KEY(1, 7) },
	{ SCEMU_BUTTON_PART_LEFT, MATRIX_KEY(2, 0) }, { SCEMU_BUTTON_CURSOR_DOWN, MATRIX_KEY(2, 1) },
	{ SCEMU_BUTTON_EXIT, MATRIX_KEY(2, 2) },
	{ SCEMU_BUTTON_SOLO, MATRIX_KEY(2, 3) },
	{ SCEMU_BUTTON_PART_RIGHT, MATRIX_KEY(3, 0) }, { SCEMU_BUTTON_CURSOR_UP, MATRIX_KEY(3, 1) },
	{ SCEMU_BUTTON_ENTER, MATRIX_KEY(3, 2) },
	{ SCEMU_BUTTON_MUTE, MATRIX_KEY(3, 3) }, { SCEMU_BUTTON_DEC, MATRIX_KEY(3, 4) },
	{ SCEMU_BUTTON_INC, MATRIX_KEY(3, 5) },
};

void sc8850_button(sc8850_t *b, scemu_button_t button, bool down)
{
	const int code = matrix_find(MATRIX_KEYS(KEYS), button);
	if (code >= 0)
		matrix_set(b->ga.keys, code, down);
}

void sc8850_dial(sc8850_t *b, int steps)
{
	b->ga.encoder += steps;
}

/* ---------------------------------------------------------------- the board as the API sees it */

static const char *ops_validate_roms(const scemu_roms_t *roms) { return sc8850_validate_roms(SC_MODEL_SC8850, roms); }
static bool ops_init(void *b, const scemu_roms_t *roms, const scemu_config_t *config) { return sc8850_init(b, SC_MODEL_SC8850, roms, config); }
static void ops_release(void *b) { sc8850_release(b); }
static void ops_reset(void *b) { sc8850_reset(b); }
static void ops_run_frame(void *board)
{
	sc8850_t *b = board;
	sc8850_run_frame(b);
	if (b->glcd.out.changed)
	{
		b->glcd.out.changed = false;
		b->generation++;
	}
}
static bool ops_idle(const void *b) { return sc8850_idle(b); }
static uint64_t ops_frame(const void *b) { return ((const sc8850_t *)b)->frame; }
static uint64_t ops_rom_id(const void *b) { return ((const sc8850_t *)b)->rom_id; }
static uint32_t ops_sample_rate(const void *b) { return xp_frame_rate(&((const sc8850_t *)b)->master); }
static int ops_output_count(const void *b) { (void)b; return 2; }

/* the master's two DACs: SDOC carries OUTPUT 1 as words 2 and 3, SDOD OUTPUT 2 as 4 and 5 */
static int32_t ops_output(const void *board, int pair, int channel)
{
	const sc8850_t *b = board;
	if (b->mute)
		return 0;
	return b->analog.on ? b->analog.out[pair * 2 + channel] : xp_output(&b->master, 2 + pair * 2 + channel);
}

static analog_stage_t *ops_analog(void *b) { return &((sc8850_t *)b)->analog; }

static midi_queue_t *ops_midi(void *b) { return &((sc8850_t *)b)->midi; }
static void ops_set_midi_out(void *board, scemu_midi_out_fn fn, void *user)
{
	sc8850_t *b = board;
	b->midi_out = fn;
	b->midi_out_user = user;
}
static void ops_button(void *b, scemu_button_t button, bool down) { sc8850_button(b, sc_button(button), down); }
static void ops_set_computer_switch(void *b, scemu_computer_switch_t sw) { ((sc8850_t *)b)->computer_switch = sw; }
static uint32_t ops_leds(const void *b) { return ((const sc8850_t *)b)->ga.leds; }
static const scemu_lcd_t *ops_lcd(void *board)
{
	sc8850_t *b = board;
	b->graphic.display_on = b->glcd.out.display_on;
	return &b->graphic;
}
static bool ops_bitmap(void *b, uint8_t *frame) { glcd_bitmap(&((sc8850_t *)b)->glcd.out, frame); return true; }
static uint32_t ops_bitmap_generation(const void *b) { return ((const sc8850_t *)b)->generation; }
static void ops_bitmap_size(const void *b, int *width, int *height)
{
	(void)b;
	*width = GLCD_WIDTH;
	*height = GLCD_HEIGHT;
}
static scemu_display_kind_t ops_display_kind(const void *b) { (void)b; return SCEMU_DISPLAY_GRAPHIC; }
static void ops_dial(void *b, int steps) { sc8850_dial(b, steps); }

static size_t ops_nvram_size(const void *b) { (void)b; return SC8850_NVRAM_SIZE; }

static size_t ops_nvram_get(const void *board, void *buffer, size_t size)
{
	const sc8850_t *b = board;
	if (size < SC8850_NVRAM_SIZE)
		return 0;
	memcpy(buffer, b->program_rom + SC8850_NVRAM_BASE, SC8850_NVRAM_SIZE);
	return SC8850_NVRAM_SIZE;
}

static bool ops_nvram_set(void *board, const void *buffer, size_t size)
{
	sc8850_t *b = board;
	if (size != SC8850_NVRAM_SIZE)
		return false;
	memcpy(b->program_rom + SC8850_NVRAM_BASE, buffer, SC8850_NVRAM_SIZE);
	sh2_jit_flush(&b->cpu);
	return true;
}

/* ---------------------------------------------------------------- the state */

static bool state_restored(void *user)
{
	sc8850_t *b = user;
	sh2_bypass(&b->cpu, b->program_flash.data, !flash_in_array(&b->program_flash));
	sh2_bypass(&b->cpu, b->tone_flash.data, !flash_in_array(&b->tone_flash));
	sh2_jit_flush(&b->cpu);
	return true;
}

static void ops_state_register(void *board, state_registry_t *reg)
{
	sc8850_t *b = board;

	state_chunk(reg, "BRD2");
	state_var(reg, 1, b->cpu_overshoot);
	state_bool(reg, 2, b->mute);
	state_var(reg, 3, b->computer_switch);
	state_var(reg, 4, b->frame);
	state_var(reg, 5, b->tg_written);

	state_chunk(reg, "SH2 ");
	sh2_state(&b->cpu, reg);

	state_chunk(reg, "DRAM");
	state_array(reg, 1, b->dram);

	state_chunk(reg, "XP1 ");
	xp_state(&b->master, reg);

	state_chunk(reg, "XP2 ");
	xp_state(&b->slave, reg);

	state_chunk(reg, "LSP ");
	lsp_state(&b->lsp, reg);

	state_chunk(reg, "GA2 ");
	state_array(reg, 1, b->ga.regs);
	state_var(reg, 2, b->ga.requests);
	state_var(reg, 3, b->ga.source);
	state_var(reg, 4, b->ga.event);
	state_bool(reg, 5, b->ga.pending);
	state_var(reg, 6, b->ga.encoder);
	state_array(reg, 7, b->ga.keys);
	state_array(reg, 8, b->ga.key_state);
	state_var(reg, 9, b->ga.scan_position);
	state_bool(reg, 10, b->ga.scan_encoder);
	state_var(reg, 11, b->ga.scan_frames);
	state_var(reg, 12, b->ga.tick_frames);
	state_var(reg, 13, b->ga.sequencer_frames);
	state_var(reg, 14, b->ga.leds);

	state_chunk(reg, "GLCD");
	glcd_state(&b->glcd, reg);

	state_chunk_n(reg, "FLS", 0);
	flash_state(&b->program_flash, reg);
	state_chunk_n(reg, "FLS", 1);
	flash_state(&b->tone_flash, reg);
	state_chunk(reg, "NVRM");
	state_block(reg, 1, b->program_rom + SC8850_NVRAM_BASE, SC8850_NVRAM_SIZE);

	state_chunk(reg, "UIPC");
	uipc_state(&b->uipc, reg);

	state_chunk(reg, "MIDI");
	midi_queue_state(&b->midi, reg);

	state_after_load(reg, state_restored, b);
}

const scemu_board_ops_t sc8850_board_ops =
{
	.validate_roms = ops_validate_roms, .init = ops_init, .release = ops_release, .reset = ops_reset,
	.run_frame = ops_run_frame, .idle = ops_idle, .frame = ops_frame, .rom_id = ops_rom_id, .sample_rate = ops_sample_rate,
	.output_count = ops_output_count, .output = ops_output, .analog = ops_analog, .midi = ops_midi, .set_midi_out = ops_set_midi_out,
	.button = ops_button, .leds = ops_leds, .set_computer_switch = ops_set_computer_switch,
	.nvram_size = ops_nvram_size, .nvram_get = ops_nvram_get, .nvram_set = ops_nvram_set,
	.state_register = ops_state_register,
	.lcd = ops_lcd, .bitmap = ops_bitmap, .bitmap_generation = ops_bitmap_generation, .bitmap_size = ops_bitmap_size,
	.display_kind = ops_display_kind, .dial = ops_dial,
};
