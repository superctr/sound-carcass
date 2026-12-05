#include <stdlib.h>
#include <string.h>
#include "scemu/scemu_internal.h"
#include "periph/wave_rom.h"

#define IO_SP 0xc000
#define IO_SP_END 0xc800
#define IO_TVF 0xd000
#define IO_TVF_END 0xd080
#define IO_MEQ 0xd400
#define IO_MEQ_END 0xd40c
#define IO_SPC 0xd800
#define IO_SPC_END 0xd820
#define IO_LCD 0xdc00
#define IO_LCD_END 0xdc04
#define IO_AES 0xf400
#define IO_AES_END 0xf420
#define AES_RATE 3
#define DAC_DROPPED 0x3f

static const uint16_t LATCH_STEPS[MEQ_LATCHES] = { 0x01d, 0x03d, 0x05d, 0x07d, 0x09d, 0x0bd, 0x0dd, 0x0ff };

const char *sp700_validate_roms(const scemu_roms_t *roms)
{
	if (!roms->boot_rom || roms->boot_rom_size != SP700_IC54_SIZE)
		return "IC54 must be 256 KB";
	if (!roms->program_rom || roms->program_rom_size != SP700_IC55_SIZE)
		return "IC55 must be 128 KB";
	return NULL;
}

/* ---------------------------------------------------------------- the sample clock */

static void set_rate(sp700_t *b, uint32_t rate)
{
	if (rate == b->rate)
		return;
	b->rate = rate;
	sp_set_rate(&b->sp, rate);
	tvf_set_rate(&b->tvf, rate);
	midi_queue_set_rate(&b->midi, rate);
}

/* ---------------------------------------------------------------- wave memory */

static void wave_map(sp700_t *b)
{
	for (unsigned blk = 0; blk < SP_WAVE_BLOCKS; blk++)
		sp_set_wave_block(&b->sp, blk, NULL);
	for (int s = 0; s <= SP700_WAVE_SOCKETS; s++)
	{
		if (!b->wave[s])
			continue;
		const unsigned first = (unsigned)s * SP700_WAVE_MB * SP700_WAVE_BLOCKS_PER_MB;
		for (unsigned n = 0; n < b->wave_mb[s] * SP700_WAVE_BLOCKS_PER_MB && first + n < SP_WAVE_BLOCKS; n++)
			sp_set_wave_block(&b->sp, first + n, b->wave[s] + (size_t)n * SP_BLOCK_WORDS);
	}
}

static const char *fit_wave(sp700_t *b, int s, unsigned mb)
{
	if (mb == b->wave_mb[s])
		return NULL;
	uint16_t *words = NULL;
	if (mb)
	{
		words = calloc((size_t)mb << 19, sizeof(uint16_t));
		if (!words)
			return "out of memory for the wave memory";
	}
	free(b->wave[s]);
	b->wave[s] = words;
	b->wave_mb[s] = (uint8_t)mb;
	wave_map(b);
	return NULL;
}

const char *sp700_set_simm(sp700_t *b, int slot, unsigned mb)
{
	if (slot < 0 || slot >= SP700_WAVE_SOCKETS)
		return "no such SIM-8 socket";
	if (mb != 0 && mb != SP700_WAVE_MB)
		return "a SIM-8 is 8 MB";
	return fit_wave(b, slot + 1, mb);
}

unsigned sp700_simm(const sp700_t *b, int slot)
{
	return slot >= 0 && slot < SP700_WAVE_SOCKETS ? b->wave_mb[slot + 1] : 0;
}

/* ---------------------------------------------------------------- SCSI */

const char *sp700_set_scsi(sp700_t *b, int id, bool present, scsi_kind_t kind, const media_t *media)
{
	if (id < 0 || id >= SP700_SCSI_UNITS)
		return "a SCSI unit's ID is 0 to 6";
	scsi_target_t *t = &b->scsi[id];
	if (!present)
	{
		mb89352_attach(&b->spc, (unsigned)id, NULL);
		b->scsi_present[id] = false;
		scsi_target_init(t, kind);
		return NULL;
	}
	const bool fresh = !b->scsi_present[id] || t->kind != kind;
	if (fresh)
	{
		mb89352_attach(&b->spc, (unsigned)id, NULL);
		scsi_target_init(t, kind);
		scsi_target_set_speed(t, SP700_CD_SPEED);
	}
	const char *why = scsi_target_insert(t, media, !fresh);
	if (why)
		return why;
	b->scsi_present[id] = true;
	mb89352_attach(&b->spc, (unsigned)id, t);
	return NULL;
}

static void spc_dreq(void *user, bool state)
{
	sp700_t *b = user;
	s7_ga_dreq(&b->ga, S7_GA_DEVICE_SCSI, state);
}

/* ---------------------------------------------------------------- the gate array's side */

static const uint8_t *boot_page(void *user, uint32_t address)
{
	sp700_t *b = user;
	if ((address & 0xe0000) == SP700_FLASH_BASE)
		return flash_in_array(&b->flash) ? b->flash_data + (address & (SP700_FLASH_SIZE - 1) & ~0xffu) : NULL;
	return b->boot + (address & ~0xffu);
}

static uint8_t boot_read(void *user, uint32_t address)
{
	sp700_t *b = user;
	if ((address & 0xe0000) == SP700_FLASH_BASE)
		return flash_read8(&b->flash, address);
	return b->boot[address];
}

static void boot_write(void *user, uint32_t address, uint8_t data)
{
	sp700_t *b = user;
	if ((address & 0xe0000) != SP700_FLASH_BASE)
		return;
	const bool was = flash_in_array(&b->flash);
	flash_write8(&b->flash, address, data);
	if (was != flash_in_array(&b->flash) || !was)
		s7_ga_map(&b->ga);
}

static uint8_t dma_read(void *user, int device)
{
	sp700_t *b = user;
	b->io_touched = true;
	return device == S7_GA_DEVICE_SCSI ? mb89352_dma_read(&b->spc, b->cpu.states) : 0xff;
}

static void dma_write(void *user, int device, uint8_t data)
{
	sp700_t *b = user;
	b->io_touched = true;
	if (device == S7_GA_DEVICE_SCSI)
		mb89352_dma_write(&b->spc, data, b->cpu.states);
}

static uint16_t wave_read(void *user)
{
	return sp_wave_data_r(&((sp700_t *)user)->sp);
}

static void wave_write(void *user, uint16_t data)
{
	sp_wave_data_w(&((sp700_t *)user)->sp, data, 0xffff);
}

static void midi_tx(void *user, uint8_t data)
{
	sp700_t *b = user;
	if (b->midi_out)
		b->midi_out(0, &data, 1, b->midi_out_user);
}

static void sp_irq(void *user, bool state)
{
	sp700_t *b = user;
	s7_ga_irq(&b->ga, S7_GA_IRQ_SAMPLER, state);
}

/* ---------------------------------------------------------------- the I/O window */

static uint16_t merge(uint16_t old, uint16_t data, uint16_t mask)
{
	return (uint16_t)((old & ~mask) | (data & mask));
}

static uint16_t io_read(void *user, uint16_t address, uint16_t mask)
{
	sp700_t *b = user;
	uint16_t data = 0;
	if (address >= IO_SP && address < IO_SP_END)
	{
		data = sp_read(&b->sp, (address - IO_SP) >> 1);
		sp_update_int(&b->sp);
	}
	else if (address >= IO_TVF && address < IO_TVF_END)
		data = tvf_read(&b->tvf, (address - IO_TVF) >> 1);
	else if (address >= IO_MEQ && address < IO_MEQ_END)
		data = meq_read(&b->meq, (address - IO_MEQ) >> 1);
	else if (address >= IO_SPC && address < IO_SPC_END)
	{
		b->io_touched = true;
		if (mask & 0x00ff)
			data = mb89352_read(&b->spc, (address - IO_SPC) >> 1, b->cpu.states);
	}
	else if (address >= IO_LCD && address < IO_LCD_END)
	{
		if (mask & 0x00ff)
			data = address & 2 ? t6963c_status(&b->lcd) : t6963c_data_read(&b->lcd);
	}
	return data;
}

static void io_write(void *user, uint16_t address, uint16_t data, uint16_t mask)
{
	sp700_t *b = user;
	if (address >= IO_SP && address < IO_SP_END)
	{
		sp_write(&b->sp, (address - IO_SP) >> 1, data, mask);
		sp_update_int(&b->sp);
	}
	else if (address >= IO_TVF && address < IO_TVF_END)
	{
		const unsigned offset = (address - IO_TVF) >> 1;
		tvf_write(&b->tvf, offset, mask == 0xffff ? data : merge(tvf_read(&b->tvf, offset), data, mask));
	}
	else if (address >= IO_MEQ && address < IO_MEQ_END)
	{
		const unsigned offset = (address - IO_MEQ) >> 1;
		meq_write(&b->meq, offset, mask == 0xffff ? data : merge(meq_read(&b->meq, offset), data, mask));
	}
	else if (address >= IO_SPC && address < IO_SPC_END)
	{
		b->io_touched = true;
		if (mask & 0x00ff)
			mb89352_write(&b->spc, (address - IO_SPC) >> 1, (uint8_t)data, b->cpu.states);
	}
	else if (address >= IO_LCD && address < IO_LCD_END)
	{
		if (mask & 0x00ff)
		{
			if (address & 2)
				t6963c_command(&b->lcd, (uint8_t)data);
			else
				t6963c_data_write(&b->lcd, (uint8_t)data);
		}
	}
	else if (address >= IO_AES && address < IO_AES_END)
	{
		const unsigned offset = ((address - IO_AES) >> 1) & 15;
		b->aes[offset] = merge(b->aes[offset], data, mask);
		if (offset == AES_RATE)
			set_rate(b, (b->aes[AES_RATE] & 2) ? 48000 : 44100);
	}
}

/* ---------------------------------------------------------------- the ports */

static uint8_t read_port(void *user, int port)
{
	const sp700_t *b = ((s7_ga_t *)user)->link.user;
	if (port != 0)
		return 0xff;
	uint8_t keys = 0;
	for (int c = 0; c < 4; c++)
		if (!((b->p1 >> c) & 1))
			keys |= b->keys[c];
	return keys;
}

static void write_port(void *user, int port, uint8_t latch)
{
	sp700_t *b = ((s7_ga_t *)user)->link.user;
	if (port != 1)
		return;
	b->p1 = latch;
	const unsigned columns = ~latch & 0x0fu;
	if (columns && !(columns & (columns - 1)))
		b->lamps[__builtin_ctz(columns)] = latch >> 4;
}

/* ---------------------------------------------------------------- lifetime */

bool sp700_init(sp700_t *b, const scemu_roms_t *roms, const scemu_config_t *config)
{
	memset(b, 0, sizeof(*b));
	jit_alloc_init(&b->jit, config);
	midi_queue_init(&b->midi, SP700_MIDI_PORTS, SP700_DEFAULT_RATE);
	b->boot = malloc(SP700_BOOT_SPACE);
	b->dram = calloc(1, S7_GA_DRAM_SIZE);
	b->flash_data = malloc(SP700_FLASH_SIZE);
	if (!b->boot || !b->dram || !b->flash_data)
		return false;
	memset(b->boot, 0xff, SP700_BOOT_SPACE);
	memcpy(b->boot + SP700_IC55_BASE, roms->program_rom, SP700_IC55_SIZE);
	memcpy(b->boot + SP700_IC54_BASE, roms->boot_rom, SP700_IC54_SIZE);
	memset(b->flash_data, 0xff, SP700_FLASH_SIZE);
	flash_init_28f010(&b->flash, b->flash_data, SP700_FLASH_SIZE);

	uint64_t id = WAVE_ID_SEED;
	id = wave_hash_add(id, roms->boot_rom, roms->boot_rom_size);
	id = wave_hash_add(id, roms->program_rom, roms->program_rom_size);
	b->rom_id = id;

	const s7_ga_link_t link = { boot_page, boot_read, boot_write, io_read, io_write, dma_read, dma_write, wave_read,
	                            wave_write, NULL, midi_tx, b };
	s7_ga_init(&b->ga, &b->cpu, b->dram, SP700_STATE_CLOCK, &link);
	i80c196kb_bus_t bus;
	memset(&bus, 0, sizeof(bus));
	s7_ga_bus(&b->ga, &bus);
	bus.read_port = read_port;
	bus.write_port = write_port;
	i80c196kb_init(&b->cpu, &bus);

	const sp_link_t sl = { sp_irq, b };
	sp_init(&b->sp, &sl, SP700_DEFAULT_RATE, false);
	tvf_init(&b->tvf, SP700_DEFAULT_RATE);
	b->rate = SP700_DEFAULT_RATE;
	analog_stage_init(&b->analog, &sp700_out_circuit, &b->analog_model);
	if (!meq_init(&b->meq, &b->jit))
		return false;
	b->meq_ok = true;
	meq_set_latch_steps(&b->meq, 1, LATCH_STEPS);

	const mb89352_link_t ml = { NULL, spc_dreq, b };
	mb89352_init(&b->spc, SP700_STATE_CLOCK, 8000000u, &ml);
	for (int id = 0; id < SP700_SCSI_UNITS; id++)
		scsi_target_init(&b->scsi[id], SCSI_DISK);

	t6963c_init(&b->lcd, SP700_LCD_RAM, 6, 40, 8);
	if (fit_wave(b, 0, SP700_WAVE_MB))
		return false;
	return true;
}

void sp700_release(sp700_t *b)
{
	if (b->meq_ok)
		meq_release(&b->meq);
	b->meq_ok = false;
	for (int s = 0; s <= SP700_WAVE_SOCKETS; s++)
	{
		free(b->wave[s]);
		b->wave[s] = NULL;
		b->wave_mb[s] = 0;
	}
	free(b->flash_data);
	free(b->dram);
	free(b->boot);
	b->flash_data = b->dram = b->boot = NULL;
}

void sp700_set_mame_compat(sp700_t *b, bool on)
{
	b->mame_compat = on;
	i80c196kb_pwm_to_hsi(&b->cpu, on ? 0 : 1);
}

void sp700_reset(sp700_t *b)
{
	b->frame = 0;
	b->stable_since = 0;
	b->lcd_hash = 0;
	b->lcd_content = false;
	b->state_rest = 0;
	b->p1 = 0xff;
	memset(b->lamps, 0, sizeof(b->lamps));
	b->dial_pending = 0;
	b->dial_next = 0;
	b->hsi_level = false;
	b->hsi_next = SP700_MAME_HSI_STATES;
	b->io_touched = false;
	memset(b->aes, 0, sizeof(b->aes));
	memset(b->out, 0, sizeof(b->out));
	analog_stage_reset(&b->analog);
	midi_queue_reset(&b->midi);

	set_rate(b, SP700_DEFAULT_RATE);
	sp_reset(&b->sp);
	tvf_reset(&b->tvf);
	meq_reset(&b->meq);
	flash_reset(&b->flash);
	t6963c_reset(&b->lcd);
	s7_ga_reset(&b->ga);
	b->cpu.states = 0;
	i80c196kb_reset(&b->cpu);
	b->cpu.states = 0;
	mb89352_reset(&b->spc, 0);
	for (int id = 0; id < SP700_SCSI_UNITS; id++)
		scsi_target_reset(&b->scsi[id]);
	i80c196kb_pwm_to_hsi(&b->cpu, b->mame_compat ? 0 : 1);
	s7_ga_map(&b->ga);
	b->frame_end = 0;
}

/* ---------------------------------------------------------------- the frame */

static bool midi_take(void *user, int port, uint8_t byte)
{
	sp700_t *b = user;
	(void)port;
	return s7_ga_midi_rx(&b->ga, byte);
}

static void dial_step(sp700_t *b)
{
	const bool down = b->dial_pending < 0;
	b->dial_pending += down ? 1 : -1;
	i80c196kb_set_pin(&b->cpu, I80C196KB_T2UPDN, down);
	i80c196kb_set_pin(&b->cpu, I80C196KB_T2CLK, true);
	i80c196kb_set_pin(&b->cpu, I80C196KB_HSI1, true);
	i80c196kb_set_pin(&b->cpu, I80C196KB_T2CLK, false);
	i80c196kb_set_pin(&b->cpu, I80C196KB_HSI1, false);
	b->dial_next = b->cpu.states + SP700_DIAL_STATES;
}

static void run_cpu(sp700_t *b, uint64_t target)
{
	i80c196kb_t *cpu = &b->cpu;
	while (cpu->states < target)
	{
		uint64_t limit = target;
		const uint64_t ev = mb89352_next_event(&b->spc);
		if (ev > cpu->states && ev < limit)
			limit = ev;
		if (b->mame_compat && b->hsi_next < limit)
			limit = b->hsi_next;
		if (b->dial_pending && b->dial_next < limit)
			limit = b->dial_next > cpu->states ? b->dial_next : cpu->states + 1;
		b->io_touched = false;
		while (cpu->states < limit && !b->io_touched)
			i80c196kb_step(cpu);
		mb89352_advance(&b->spc, cpu->states);
		if (b->mame_compat)
			while (cpu->states >= b->hsi_next)
			{
				b->hsi_level = !b->hsi_level;
				i80c196kb_set_pin(cpu, I80C196KB_HSI0, b->hsi_level);
				b->hsi_next += SP700_MAME_HSI_STATES;
			}
		if (b->dial_pending && cpu->states >= b->dial_next)
			dial_step(b);
	}
}

static uint32_t lcd_hash(const sp700_t *b, bool *content)
{
	uint8_t dots[SP700_SCREEN_WIDTH * SP700_SCREEN_HEIGHT];
	t6963c_render(&b->lcd, dots, SP700_SCREEN_WIDTH, SP700_SCREEN_HEIGHT);
	uint32_t h = 0x811c9dc5u;
	bool any = false;
	for (size_t n = 0; n < sizeof(dots); n++)
	{
		h = (h ^ dots[n]) * 0x01000193u;
		any |= dots[n] != 0;
	}
	*content = any;
	return h;
}

void sp700_run_frame(sp700_t *b)
{
	midi_queue_deliver(&b->midi, (uint32_t)b->frame, midi_take, b);

	b->state_rest += SP700_STATE_CLOCK;
	b->frame_end += b->state_rest / b->rate;
	b->state_rest %= b->rate;
	run_cpu(b, b->frame_end);

	sp_run(&b->sp, NULL);
	int32_t in[TVF_VOICES] = { 0 };
	for (int v = 0; v < SP_VOICES; v++)
		in[v < 16 ? (v + 28) & 31 : v - 8] += b->sp.out[v];
	tvf_run(&b->tvf, in);
	for (int v = 0; v < MEQ_VOICES; v++)
		meq_set_voice(&b->meq, v, meq_word(tvf_output_float(b->tvf.out[v]) * 0.5f));
	meq_run_sample(&b->meq);
	for (int p = 0; p < SP700_OUTPUTS; p++)
	{
		const int left = p ? 2 * (p - 1) : 6;
		b->out[p][0] = meq_output(&b->meq, 1, left);
		b->out[p][1] = meq_output(&b->meq, 1, left + 1);
	}
	if (b->analog.on)
	{
		int32_t words[SP700_OUT_CHANNELS];
		for (int n = 0; n < SP700_OUT_CHANNELS; n++)
			words[n] = b->out[n >> 1][n & 1] & ~DAC_DROPPED;
		analog_stage_run(&b->analog, words, b->rate);
	}

	if ((b->frame & 1023) == 0)
	{
		bool content;
		const uint32_t h = lcd_hash(b, &content);
		if (h != b->lcd_hash || !content)
		{
			b->lcd_hash = h;
			b->stable_since = b->frame;
		}
		b->lcd_content = content;
	}
	b->frame++;
}

/* a play page: its title in brackets at the top left of the text layer, held for the settling time */
bool sp700_idle(const sp700_t *b)
{
	const t6963c_t *l = &b->lcd;
	return b->lcd_content && l->memory[l->text_home & l->ram_mask] == '[' &&
		b->frame - b->stable_since >= (uint64_t)b->rate * SP700_SETTLE_SECONDS;
}

/* ---------------------------------------------------------------- the panel */

typedef struct panel_key
{
	scemu_button_t button;
	uint8_t column;
	uint8_t bit;
} panel_key_t;

static const panel_key_t KEYS[] =
{
	{ SCEMU_BUTTON_PERFORM, 0, 0 }, { SCEMU_BUTTON_PATCH, 0, 1 }, { SCEMU_BUTTON_PARTIAL, 0, 2 }, { SCEMU_BUTTON_DISK, 0, 3 },
	{ SCEMU_BUTTON_SYSTEM, 0, 4 }, { SCEMU_BUTTON_JUMP, 0, 5 }, { SCEMU_BUTTON_F1, 0, 6 }, { SCEMU_BUTTON_F2, 0, 7 },
	{ SCEMU_BUTTON_LIST, 1, 0 }, { SCEMU_BUTTON_NEXT, 1, 1 }, { SCEMU_BUTTON_INC, 1, 2 }, { SCEMU_BUTTON_CURSOR_RIGHT, 1, 3 },
	{ SCEMU_BUTTON_SHIFT, 1, 4 },
	{ SCEMU_BUTTON_NAME, 2, 0 }, { SCEMU_BUTTON_CURSOR_UP, 2, 2 }, { SCEMU_BUTTON_CURSOR_DOWN, 2, 3 }, { SCEMU_BUTTON_HOME, 2, 4 },
	{ SCEMU_BUTTON_F3, 2, 7 },
	{ SCEMU_BUTTON_COMMAND, 3, 0 }, { SCEMU_BUTTON_PREVIOUS, 3, 1 }, { SCEMU_BUTTON_DEC, 3, 2 }, { SCEMU_BUTTON_CURSOR_LEFT, 3, 3 },
	{ SCEMU_BUTTON_MARK, 3, 4 }, { SCEMU_BUTTON_EXIT, 3, 5 }, { SCEMU_BUTTON_F5, 3, 6 }, { SCEMU_BUTTON_F4, 3, 7 },
};

void sp700_button(sp700_t *b, scemu_button_t button, bool down)
{
	for (size_t n = 0; n < sizeof(KEYS) / sizeof(KEYS[0]); n++)
		if (KEYS[n].button == button)
		{
			const uint8_t m = (uint8_t)(1u << KEYS[n].bit);
			b->keys[KEYS[n].column] = down ? (uint8_t)(b->keys[KEYS[n].column] | m) : (uint8_t)(b->keys[KEYS[n].column] & ~m);
		}
}

void sp700_dial(sp700_t *b, int steps)
{
	if (!b->dial_pending && b->dial_next < b->cpu.states)
		b->dial_next = b->cpu.states;
	b->dial_pending += steps;
}

/* ---------------------------------------------------------------- the factory state */

static bool factory_reset(sp700_t *b)
{
	memset(b->flash_data, 0xff, SP700_FLASH_SIZE);
	sp700_reset(b);
	const uint64_t limit = 120 * (uint64_t)SP700_DEFAULT_RATE;
	do
		sp700_run_frame(b);
	while (!sp700_idle(b) && b->frame < limit);
	return sp700_idle(b);
}

/* ---------------------------------------------------------------- the state */

#define WAVE_PAGE_WORDS 2048u

static bool page_clear(const uint16_t *page)
{
	for (uint32_t n = 0; n < WAVE_PAGE_WORDS; n++)
		if (page[n])
			return false;
	return true;
}

static void wave_put(state_writer_t *w, void *user)
{
	sp700_t *b = user;
	for (int s = 0; s <= SP700_WAVE_SOCKETS; s++)
	{
		put8(w, b->wave_mb[s]);
		const uint32_t pages = ((uint32_t)b->wave_mb[s] << 19) / WAVE_PAGE_WORDS;
		uint32_t used = 0;
		for (uint32_t p = 0; p < pages; p++)
			used += !page_clear(b->wave[s] + (size_t)p * WAVE_PAGE_WORDS);
		put32(w, used);
		for (uint32_t p = 0; p < pages; p++)
		{
			const uint16_t *page = b->wave[s] + (size_t)p * WAVE_PAGE_WORDS;
			if (page_clear(page))
				continue;
			put32(w, p);
			for (uint32_t n = 0; n < WAVE_PAGE_WORDS; n++)
				put16(w, page[n]);
		}
	}
}

static void wave_get(state_reader_t *r, void *user)
{
	sp700_t *b = user;
	for (int s = 0; s <= SP700_WAVE_SOCKETS && r->ok; s++)
	{
		const unsigned mb = get8(r);
		if ((s == 0 && mb != SP700_WAVE_MB) || (s && mb != 0 && mb != SP700_WAVE_MB) || fit_wave(b, s, mb))
		{
			r->ok = false;
			return;
		}
		const uint32_t pages = ((uint32_t)mb << 19) / WAVE_PAGE_WORDS;
		if (mb)
			memset(b->wave[s], 0, ((size_t)mb << 19) * sizeof(uint16_t));
		const uint32_t used = get32(r);
		for (uint32_t n = 0; n < used && r->ok; n++)
		{
			const uint32_t p = get32(r);
			if (p >= pages)
			{
				r->ok = false;
				return;
			}
			uint16_t *page = b->wave[s] + (size_t)p * WAVE_PAGE_WORDS;
			for (uint32_t c = 0; c < WAVE_PAGE_WORDS; c++)
				page[c] = get16(r);
		}
	}
}

static bool state_restored(void *user)
{
	sp700_t *b = user;
	const uint32_t rate = b->rate;
	b->rate = 0;
	set_rate(b, rate);
	wave_map(b);
	s7_ga_map(&b->ga);
	return true;
}

void sp700_state_register(sp700_t *b, state_registry_t *reg)
{
	state_flags(reg, b->mame_compat ? 1u : 0u);

	state_chunk(reg, "BRD7");
	state_var(reg, 1, b->rate);
	state_var(reg, 2, b->state_rest);
	state_var(reg, 3, b->frame_end);
	state_var(reg, 4, b->p1);
	state_array(reg, 5, b->keys);
	state_var(reg, 6, b->dial_pending);
	state_var(reg, 7, b->dial_next);
	state_bool(reg, 8, b->hsi_level);
	state_var(reg, 9, b->hsi_next);
	state_array(reg, 10, b->aes);
	state_var(reg, 11, b->frame);
	state_var(reg, 12, b->stable_since);
	state_var(reg, 13, b->lcd_hash);
	state_bool(reg, 14, b->lcd_content);

	state_chunk(reg, "CPU ");
	i80c196kb_state(&b->cpu, reg);

	state_chunk(reg, "DRAM");
	state_block(reg, 1, b->dram, S7_GA_DRAM_SIZE);

	state_chunk(reg, "GA7 ");
	s7_ga_state(&b->ga, reg);

	state_chunk(reg, "FLSD");
	state_block(reg, 1, b->flash_data, SP700_FLASH_SIZE);
	state_chunk(reg, "FLSH");
	flash_state(&b->flash, reg);

	state_chunk(reg, "SP  ");
	sp_state(&b->sp, reg);

	state_chunk(reg, "TVF ");
	tvf_state(&b->tvf, reg);

	state_chunk(reg, "MEQ ");
	meq_state(&b->meq, reg);

	state_chunk(reg, "WAVE");
	state_custom(reg, 1, wave_put, wave_get, b);

	state_chunk(reg, "LCD ");
	t6963c_state(&b->lcd, reg);

	state_chunk(reg, "SPC ");
	mb89352_state(&b->spc, reg);
	for (int id = 0; id < SP700_SCSI_UNITS; id++)
	{
		state_chunk_n(reg, "SCS", id);
		scsi_target_state(&b->scsi[id], reg);
	}

	state_chunk(reg, "MIDI");
	midi_queue_state(&b->midi, reg);

	state_after_load(reg, state_restored, b);
}

/* ---------------------------------------------------------------- the board as the API sees it */

static const char *ops_validate_roms(const scemu_roms_t *roms) { return sp700_validate_roms(roms); }
static bool ops_init(void *b, const scemu_roms_t *roms, const scemu_config_t *config) { return sp700_init(b, roms, config); }
static void ops_release(void *b) { sp700_release(b); }
static void ops_reset(void *b) { sp700_reset(b); }
static void ops_run_frame(void *b) { sp700_run_frame(b); }
static bool ops_idle(const void *b) { return sp700_idle(b); }
static uint64_t ops_frame(const void *b) { return ((const sp700_t *)b)->frame; }
static uint64_t ops_rom_id(const void *b) { return ((const sp700_t *)b)->rom_id; }
static uint32_t ops_sample_rate(const void *b) { return ((const sp700_t *)b)->rate; }
static int ops_output_count(const void *b) { (void)b; return SP700_OUTPUTS; }

static int32_t ops_output(const void *board, int pair, int channel)
{
	const sp700_t *b = board;
	if (pair < 0 || pair >= SP700_OUTPUTS)
		return 0;
	return b->analog.on ? b->analog.out[pair * 2 + (channel & 1)] : b->out[pair][channel & 1];
}

static analog_stage_t *ops_analog(void *b) { return &((sp700_t *)b)->analog; }

static midi_queue_t *ops_midi(void *b) { return &((sp700_t *)b)->midi; }

static void ops_set_midi_out(void *board, scemu_midi_out_fn fn, void *user)
{
	sp700_t *b = board;
	b->midi_out = fn;
	b->midi_out_user = user;
}

static void ops_button(void *b, scemu_button_t button, bool down) { sp700_button(b, button, down); }
static uint32_t ops_leds(const void *board)
{
	static const uint8_t lamp[4][4] = {
		{ SCEMU_S7_LED_PARTIAL, SCEMU_S7_LED_DISK, SCEMU_S7_LED_PERFORM, SCEMU_S7_LED_PATCH },
		{ SCEMU_S7_LED_SHIFT, SCEMU_S7_LED_MIDI, SCEMU_S7_LED_LIST_RED, SCEMU_S7_LED_LIST },
		{ SCEMU_S7_LED_HOME, SCEMU_S7_LED_SYSTEM, SCEMU_S7_LED_NAME_RED, SCEMU_S7_LED_NAME },
		{ SCEMU_S7_LED_MARK, SCEMU_S7_LED_SCSI, SCEMU_S7_LED_COMMAND_RED, SCEMU_S7_LED_COMMAND } };
	const sp700_t *b = board;
	uint32_t leds = 0;
	for (int c = 0; c < 4; c++)
		for (int r = 0; r < 4; r++)
			if ((b->lamps[c] >> r) & 1)
				leds |= 1u << lamp[c][r];
	return leds;
}

static bool ops_bitmap(void *board, uint8_t *frame)
{
	sp700_t *b = board;
	t6963c_render(&b->lcd, frame, SP700_SCREEN_WIDTH, SP700_SCREEN_HEIGHT);
	for (int n = 0; n < SP700_SCREEN_WIDTH * SP700_SCREEN_HEIGHT; n++)
		frame[n] = (uint8_t)(255 - frame[n]);
	return true;
}

static void ops_bitmap_size(const void *board, int *width, int *height)
{
	(void)board;
	*width = SP700_SCREEN_WIDTH;
	*height = SP700_SCREEN_HEIGHT;
}

static uint32_t ops_bitmap_generation(const void *board) { return ((const sp700_t *)board)->lcd.generation; }
static scemu_display_kind_t ops_display_kind(const void *b) { (void)b; return SCEMU_DISPLAY_GRAPHIC; }
static void ops_dial(void *b, int steps) { sp700_dial(b, steps); }
static bool ops_factory_reset(void *b) { return factory_reset(b); }
static size_t ops_nvram_size(const void *b) { (void)b; return SP700_FLASH_SIZE; }

static size_t ops_nvram_get(const void *board, void *buffer, size_t size)
{
	const sp700_t *b = board;
	if (size < SP700_FLASH_SIZE)
		return 0;
	memcpy(buffer, b->flash_data, SP700_FLASH_SIZE);
	return SP700_FLASH_SIZE;
}

static bool ops_nvram_set(void *board, const void *buffer, size_t size)
{
	sp700_t *b = board;
	if (size != SP700_FLASH_SIZE)
		return false;
	memcpy(b->flash_data, buffer, SP700_FLASH_SIZE);
	return true;
}

static bool ops_clear_memory(void *board)
{
	sp700_t *b = board;
	memset(b->flash_data, 0xff, SP700_FLASH_SIZE);
	return true;
}

static void ops_state_register(void *board, state_registry_t *reg) { sp700_state_register(board, reg); }
static const char *ops_set_simm(void *b, int slot, unsigned mb) { return sp700_set_simm(b, slot, mb); }
static unsigned ops_simm(const void *b, int slot) { return sp700_simm(b, slot); }

static const char *ops_set_medium(void *board, int drive, scemu_medium_kind_t kind, const media_t *media)
{
	if (kind == SCEMU_MEDIUM_NONE)
		return sp700_set_scsi(board, drive, false, SCSI_DISK, NULL);
	return sp700_set_scsi(board, drive, true, kind == SCEMU_MEDIUM_CDROM ? SCSI_CDROM : SCSI_DISK, media);
}

static scsi_target_t *ops_cd_drive(void *board, int drive)
{
	sp700_t *b = board;
	return drive < SP700_SCSI_UNITS && b->scsi_present[drive] && b->scsi[drive].kind == SCSI_CDROM ? &b->scsi[drive] : NULL;
}

static scemu_medium_kind_t ops_medium(const void *board, int drive)
{
	const sp700_t *b = board;
	if (drive < 0 || drive >= SP700_SCSI_UNITS || !b->scsi_present[drive])
		return SCEMU_MEDIUM_NONE;
	return b->scsi[drive].kind == SCSI_CDROM ? SCEMU_MEDIUM_CDROM : SCEMU_MEDIUM_DISK;
}

static void ops_set_cd_speed(void *board, int drive, unsigned speed)
{
	sp700_t *b = board;
	if (drive >= 0 && drive < SP700_SCSI_UNITS)
		scsi_target_set_speed(&b->scsi[drive], speed);
}

/* the program space as the gate array's bus: DRAM at 00000-FFFFF, the boot space at 100000-1FFFFF; the wave space a
 * word an address, as MAME's share holds it */
static void ops_read(void *board, scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width)
{
	sp700_t *b = board;
	if (space == SCEMU_SPACE_WAVE)
	{
		for (size_t n = 0; n < count; n++)
		{
			const uint32_t a = address + (uint32_t)n;
			const unsigned s = a >> 22;
			const uint16_t word = s <= SP700_WAVE_SOCKETS && b->wave[s] && (a & 0x3fffff) < ((uint32_t)b->wave_mb[s] << 19)
				? b->wave[s][a & 0x3fffff] : 0;
			if (width == 16)
			{
				buffer[2 * n] = (uint8_t)word;
				buffer[2 * n + 1] = (uint8_t)(word >> 8);
			}
			else
				buffer[n] = (uint8_t)word;
		}
		return;
	}
	for (size_t n = 0; n < count; n++)
	{
		const uint32_t a = (address + (uint32_t)n) & 0x1fffff;
		if (a < S7_GA_DRAM_SIZE)
			buffer[n] = b->dram[a];
		else if ((a & 0xe0000) == SP700_FLASH_BASE)
			buffer[n] = b->flash_data[a & (SP700_FLASH_SIZE - 1)];
		else
			buffer[n] = b->boot[a & (SP700_BOOT_SPACE - 1)];
	}
}

const scemu_board_ops_t sp700_board_ops =
{
	.validate_roms = ops_validate_roms, .init = ops_init, .release = ops_release, .reset = ops_reset,
	.run_frame = ops_run_frame, .idle = ops_idle, .frame = ops_frame, .rom_id = ops_rom_id, .sample_rate = ops_sample_rate,
	.output_count = ops_output_count, .output = ops_output,
	.midi = ops_midi, .set_midi_out = ops_set_midi_out, .button = ops_button, .leds = ops_leds,
	.bitmap = ops_bitmap, .bitmap_generation = ops_bitmap_generation, .display_kind = ops_display_kind,
	.dial = ops_dial, .factory_reset = ops_factory_reset, .analog = ops_analog,
	.nvram_size = ops_nvram_size, .nvram_get = ops_nvram_get, .nvram_set = ops_nvram_set,
	.state_register = ops_state_register, .read = ops_read,
	.set_simm = ops_set_simm, .simm = ops_simm, .set_medium = ops_set_medium, .medium = ops_medium, .cd_drive = ops_cd_drive,
	.set_cd_speed = ops_set_cd_speed,
	.bitmap_size = ops_bitmap_size, .clear_memory = ops_clear_memory,
};
