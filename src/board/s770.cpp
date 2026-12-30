#include <algorithm>
#include <vector>
#include <new>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include "scemu/scemu_internal.h"
#include "board/s770.h"
#include "board/model.h"
#include "periph/wave_rom.h"

namespace scemu::board
{

constexpr int IO_SP = 0xc000;
constexpr int IO_SP_END = 0xc800;
constexpr int IO_TVF = 0xd000;
constexpr int IO_TVF_END = 0xd080;
constexpr int IO_AES = 0xd400;
constexpr int IO_AES_END = 0xd420;
constexpr int IO_MIX = 0xd800;
constexpr int IO_MIX_END = 0xd880;
constexpr int IO_FDC = 0xe000;
constexpr int IO_FDC_END = 0xe004;
constexpr int IO_SPC = 0xe400;
constexpr int IO_SPC_END = 0xe420;
constexpr int IO_VDP = 0xe800;
constexpr int IO_VDP_END = 0xe820;
constexpr int IO_PANEL = 0xf000;
constexpr int IO_PANEL_END = 0xf020;
constexpr int IO_LCD = 0xf400;
constexpr int IO_LCD_END = 0xf404;

constexpr int PANEL_PORT_A = 0;
constexpr int PANEL_PORT_B = 1;
constexpr int PANEL_EXT_MODE = 3;
constexpr int PANEL_EXT = 4;
constexpr int PANEL_KEYS = 5;
constexpr int PANEL_LAMPS = 8;
constexpr int PANEL_DIAL = 9;
constexpr int PORT_A_MONITOR_OFF = 0x04;
constexpr int PORT_A_48K = 0x20;
constexpr uint8_t PORT_B_FOOTSW = 0x20;
constexpr int PORT_A_VCXCOM = 0x08;
constexpr int KEY_ROWS = 3;

constexpr int SYSTEM_ENTRY = 0xc000;
constexpr int BOOT_SIGNATURE_BYTES = 15;
constexpr int EEPROM_BOOT_WORD = 1;
constexpr int EEPROM_CONTROLLER_WORD = 0;
constexpr int EEPROM_MODEL_WORD = 48;
constexpr uint16_t EEPROM_MODEL_S750 = 0x72;
constexpr int BOOT_FROM_FLOPPY = 0x08;
constexpr int PSW_I = 0x0200;
constexpr uint32_t DISK_2DD = 737280u;
constexpr uint32_t DISK_2HD = 1474560u;
constexpr uint32_t SYSTEM_FIRST_2DD = 0x2400u;
constexpr uint32_t SYSTEM_FIRST_2HD = 0x4800u;

using namespace scemu::analog;
using namespace scemu::core;
using namespace scemu::cpu;
using namespace scemu::dsp;
using namespace scemu::periph;


/* the boot ROMs whose floppy loader an instant boot takes the place of, by the hash of their first 16 KB */
typedef struct loader
{
	uint64_t id;
	uint16_t entry;
	uint16_t signature;
	bool turbo;
} loader_t;

static const loader_t LOADERS[] =
{
	{ 0xdcb4ca996b7ff422ull, 0x2216, 0x0446, false },   /* S-770 1.12 */
	{ 0xbc323ac709266c1aull, 0x22be, 0x041e, false },   /* S-770 1.00 */
	{ 0xd9f6a9df31d5f12bull, 0x2216, 0x0446, false },   /* S-750 1.02 */
	{ 0x7550a7c921ed07a5ull, 0x2216, 0x0446, true },    /* S-750 Turbo Kit 1.50 */
};

constexpr uint32_t ROM_ID_BYTES = 0x4000u;

/* the system's EE PROM Initialize, but System Exclusive (byte 29) on, so that an editor reaches the machine */
static const uint16_t EEPROM_DEFAULT[64] =
{
	0x0107, 0x0801, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x0000, 0x0000, 0x01ff, 0x0100, 0x0000, 0x0000, 0xff00,
	0x0000, 0x0000, 0x0000, 0x3c7f, 0x0000, 0x0000, 0x0001, 0x0000,
	0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x4f52, 0x616c, 0x646e, 0x2020, 0x2020, 0x2020, 0x2020, 0x2020,
	0x2020, 0x2020, 0x2020, 0x2020, 0x2020, 0x2020, 0x2020, 0x2020,
};

static_assert(S770_SCSI_UNITS == S7_SCSI_UNITS && S770_EEPROM_BYTES == 2 * EE93C46_WORDS, "s7_shared.h's sizes");

void S770::eeprom_default(uint16_t words[64], bool digital)
{
	memcpy(words, EEPROM_DEFAULT, sizeof(EEPROM_DEFAULT));
	if (!digital)
		words[EEPROM_MODEL_WORD] = (words[EEPROM_MODEL_WORD] & 0xff00) | EEPROM_MODEL_S750;
}

const char *S770::validate_roms(const scemu_roms_t *roms)
{
	size_t size;
	if (!s7_boot_rom(roms, &size) || (size != 0x4000 && size != 0x8000))
		return "the boot ROM must be 16 or 32 KB";
	return nullptr;
}

/* ---------------------------------------------------------------- the sample clock */

void S770::set_rate(uint32_t rate)
{
	if (rate == rate_)
		return;
	rate_ = rate;
	sp.set_rate(rate);
	tvf.set_rate(rate);
	midi_.set_rate(rate);
}

/* ---------------------------------------------------------------- wave memory */

void S770::wave_map()
{
	for (unsigned blk = 0; blk < SP_WAVE_BLOCKS; blk++)
		sp.set_wave_block(blk, nullptr);
	const unsigned blocks = (S770_INTERNAL_MB + expansion_mb_) * S770_BLOCKS_PER_MB;
	for (unsigned n = 0; n < blocks && S770_WAVE_FIRST_BLOCK + n < SP_WAVE_BLOCKS; n++)
		sp.set_wave_block(S770_WAVE_FIRST_BLOCK + n, wave.get() + (size_t)n * SP_BLOCK_WORDS);
}

const char *S770::fit_wave(unsigned expansion)
{
	if (wave && expansion == expansion_mb_)
		return nullptr;
	std::unique_ptr<uint16_t[]> words(new (std::nothrow) uint16_t[(size_t)(S770_INTERNAL_MB + expansion) << 19]());
	if (!words)
		return "out of memory for the wave memory";
	wave = std::move(words);
	expansion_mb_ = expansion;
	wave_map();
	return nullptr;
}

const char *S770::set_simm(int slot, unsigned mb)
{
	if (slot != 0)
		return "no such wave memory socket";
	if (mb & 1 || mb > expansion_max_)
		return expansion_max_ == S750_EXPANSION_MAX ? "the S-750's expansion is 0 to 16 MB in steps of 2"
		                                            : "the S-770's expansion is 0 to 14 MB in steps of 2";
	return fit_wave(mb);
}

unsigned S770::simm(int slot) const
{
	return slot == 0 ? expansion_mb_ : 0;
}

/* ---------------------------------------------------------------- drives */

const char *S770::set_system_disk(const void *image, size_t size)
{
	if (!image)
	{
		system_.reset();
		system_size_ = 0;
		return nullptr;
	}
	if (size != DISK_2DD && size != DISK_2HD)
		return "a system disk is a 720 KB or 1.44 MB image";
	std::unique_ptr<uint8_t[]> copy(new (std::nothrow) uint8_t[S770_SYSTEM_BYTES]);
	if (!copy)
		return "out of memory for the system disk";
	memcpy(copy.get(), image, S770_SYSTEM_BYTES);
	system_ = std::move(copy);
	system_size_ = size;
	if (!frame_)
		empty_drive_at_power_on();
	return nullptr;
}

void S770::spc_dreq(void *user, bool state)
{
	S770 *b = static_cast<S770 *>(user);
	b->ga.set_dreq(S7_GA_DEVICE_SCSI, state);
}

void S770::fdc_intrq(void *user, bool state)
{
	S770 *b = static_cast<S770 *>(user);
	b->ga.irq(S7_GA_IRQ_FDC, state);
}

void S770::fdc_drq(void *user, bool state)
{
	S770 *b = static_cast<S770 *>(user);
	b->io_touched_ = true;
	b->ga.set_dreq(S7_GA_DEVICE_FDC, state);
}

void S770::fdc_motor(void *user, unsigned drive, bool on)
{
	S770 *b = static_cast<S770 *>(user);
	if (on)
		b->disk_wait_.reset();
	if (b->drive_event_)
		b->drive_event_(b->drive_user_, SCEMU_DRIVE_FLOPPY(drive), on ? SCEMU_DRIVE_MOTOR_ON : SCEMU_DRIVE_MOTOR_OFF,
		               b->fdc.drive[drive].present, b->frame_);
}

void S770::fdc_step(void *user, unsigned drive)
{
	S770 *b = static_cast<S770 *>(user);
	if (b->drive_event_)
		b->drive_event_(b->drive_user_, SCEMU_DRIVE_FLOPPY(drive), SCEMU_DRIVE_STEP, b->fdc.drive[drive].present, b->frame_);
}

/* ---------------------------------------------------------------- the gate array's side */

const uint8_t *S770::boot_page(void *user, uint32_t address)
{
	S770 *b = static_cast<S770 *>(user);
	return b->boot_.get() + (address & (b->boot_size_ - 1) & ~0xffu);
}

uint8_t S770::boot_read(void *user, uint32_t address)
{
	S770 *b = static_cast<S770 *>(user);
	return b->boot_[address & (b->boot_size_ - 1)];
}

uint8_t S770::dma_read(void *user, int device)
{
	S770 *b = static_cast<S770 *>(user);
	b->io_touched_ = true;
	if (device == S7_GA_DEVICE_SCSI)
		return b->spc.dma_read(b->cpu.states);
	return b->fdc.dma_read(b->cpu.states);
}

void S770::dma_write(void *user, int device, uint8_t data)
{
	S770 *b = static_cast<S770 *>(user);
	b->io_touched_ = true;
	if (device == S7_GA_DEVICE_SCSI)
		b->spc.dma_write(data, b->cpu.states);
	else
		b->fdc.dma_write(data, b->cpu.states);
}

uint16_t S770::wave_read(void *user)
{
	return static_cast<S770 *>(user)->sp.wave_data_r();
}

void S770::wave_write(void *user, uint16_t data)
{
	static_cast<S770 *>(user)->sp.wave_data_w(data, 0xffff);
}

void S770::fdc_tc(void *user, bool state)
{
	S770 *b = static_cast<S770 *>(user);
	if (state)
		b->fdc.terminal_count(b->cpu.states);
}

void S770::midi_tx(void *user, uint8_t data)
{
	S770 *b = static_cast<S770 *>(user);
	if (b->midi_out_)
		b->midi_out_(0, &data, 1, b->midi_out_user_);
}

void S770::sp_irq(void *user, bool state)
{
	S770 *b = static_cast<S770 *>(user);
	b->ga.irq(S7_GA_IRQ_SAMPLER, state);
}

void S770::mix_serial(void *user, int channel, uint32_t word)
{
	S770 *b = static_cast<S770 *>(user);
	b->sp.record_w(channel, word);
}

/* ---------------------------------------------------------------- the panel gate array */

uint8_t S770::panel_read(unsigned offset)
{
	switch (offset)
	{
	case PANEL_PORT_B:
		disk_wait_.sensed(frame_, rate_);
		return (fdc.disk_changed(0) || frame_ < swap_until_ ? 0x00 : 0x01) | (fdc.disk_hd(0) ? 0x00 : 0x02) | PORT_B_FOOTSW
		                 | (digital_ ? s7_digital_status(digital_rate_, digital_emphasis_) : 0x00);
	case PANEL_KEYS:
	{
		const unsigned row = key_row_ & 3;
		const uint8_t data = row < KEY_ROWS ? (uint8_t)~keys_[row] : 0xff;
		key_row_++;
		return data;
	}
	case PANEL_EXT:
		return ext.read(cpu.states);
	case PANEL_DIAL:
		return dial_.read(0x03, 0x02);
	default:
		return panel_[offset];
	}
}

uint32_t S770::clock_rate() const
{
	const uint8_t a = panel_[PANEL_PORT_A];
	return (a & PORT_A_VCXCOM) && digital_ && digital_rate_ ? digital_rate_ : a & PORT_A_48K ? 48000 : 44100;
}

void S770::panel_write(unsigned offset, uint8_t data)
{
	if (offset == PANEL_KEYS)
		key_row_ = data;
	else if (offset == PANEL_EXT_MODE)
		ext.write_mode(data, cpu.states);
	else if (offset == PANEL_EXT)
		ext.write(data, cpu.states);
	panel_[offset] = data;
	if (offset == PANEL_PORT_A)
		set_rate(clock_rate());
}

/* ---------------------------------------------------------------- the I/O window */

uint16_t S770::io_read(void *user, uint16_t address, uint16_t mask)
{
	S770 *b = static_cast<S770 *>(user);
	uint16_t data = 0;
	if (address >= IO_SP && address < IO_SP_END)
	{
		data = b->sp.read((address - IO_SP) >> 1);
		b->sp.update_int();
	}
	else if (address >= IO_TVF && address < IO_TVF_END)
		data = b->tvf.read((address - IO_TVF) >> 1);
	else if (address >= IO_MIX && address < IO_MIX_END)
		data = b->mix.read((address - IO_MIX) >> 1);
	else if (address >= IO_FDC && address < IO_FDC_END)
	{
		b->io_touched_ = true;
		if (mask & 0x00ff)
			data = b->fdc.read((address - IO_FDC) >> 1, b->cpu.states);
	}
	else if (address >= IO_SPC && address < IO_SPC_END)
	{
		b->io_touched_ = true;
		if (mask & 0x00ff)
			data = b->spc.read((address - IO_SPC) >> 1, b->cpu.states);
	}
	else if (address >= IO_VDP && address < IO_VDP_END)
	{
		if (mask & 0x00ff)
			data = b->vdp.read((address - IO_VDP) >> 1, b->cpu.states);
	}
	else if (address >= IO_PANEL && address < IO_PANEL_END)
	{
		if (mask & 0x00ff)
			data = b->panel_read((address - IO_PANEL) >> 1);
	}
	else if (address >= IO_LCD && address < IO_LCD_END)
	{
		if (mask & 0x00ff)
			data = address & 2 ? b->t6963c.status() : b->t6963c.data_read();
	}
	return data;
}

void S770::io_write(void *user, uint16_t address, uint16_t data, uint16_t mask)
{
	S770 *b = static_cast<S770 *>(user);
	if (address >= IO_SP && address < IO_SP_END)
	{
		b->sp.write((address - IO_SP) >> 1, data, mask);
		b->sp.update_int();
	}
	else if (address >= IO_TVF && address < IO_TVF_END)
	{
		const unsigned offset = (address - IO_TVF) >> 1;
		b->tvf.write(offset, mask == 0xffff ? data : s7_merge(b->tvf.read(offset), data, mask));
	}
	else if (address >= IO_AES && address < IO_AES_END)
	{
		const unsigned offset = (address - IO_AES) >> 1;
		b->aes_[offset] = s7_merge(b->aes_[offset], data, mask);
	}
	else if (address >= IO_MIX && address < IO_MIX_END)
	{
		const unsigned offset = (address - IO_MIX) >> 1;
		b->mix.write(offset, mask == 0xffff ? data : s7_merge(b->mix.read(offset), data, mask));
	}
	else if (address >= IO_FDC && address < IO_FDC_END)
	{
		b->io_touched_ = true;
		if (mask & 0x00ff)
			b->fdc.write((address - IO_FDC) >> 1, data, b->cpu.states);
	}
	else if (address >= IO_SPC && address < IO_SPC_END)
	{
		b->io_touched_ = true;
		b->disk_wait_.reset();
		if (mask & 0x00ff)
			b->spc.write((address - IO_SPC) >> 1, data, b->cpu.states);
	}
	else if (address >= IO_VDP && address < IO_VDP_END)
	{
		if (mask & 0x00ff)
			b->vdp.write((address - IO_VDP) >> 1, data, b->cpu.states);
	}
	else if (address >= IO_PANEL && address < IO_PANEL_END)
	{
		if (mask & 0x00ff)
			b->panel_write((address - IO_PANEL) >> 1, data);
	}
	else if (address >= IO_LCD && address < IO_LCD_END)
	{
		if (mask & 0x00ff)
		{
			if (address & 2)
				b->t6963c.command(data);
			else
				b->t6963c.data_write(data);
		}
	}
}

/* ---------------------------------------------------------------- the ports */

uint8_t S770::read_port(void *user, int port)
{
	S770 *b = static_cast<S770 *>((static_cast<S7Ga *>(user))->link.user);
	if (port == 2)
		return 0x7f | (b->eeprom.data_out(b->cpu.states) ? 0x80 : 0x00);
	return 0xff;
}

void S770::write_port(void *user, int port, uint8_t latch)
{
	S770 *b = static_cast<S770 *>((static_cast<S7Ga *>(user))->link.user);
	if (port == 1)
		b->eeprom.write_pins(latch & 1, (latch >> 1) & 1, (latch >> 2) & 1, b->cpu.states);
}

/* ---------------------------------------------------------------- lifetime */

bool S770::init(const scemu_roms_t *roms, const scemu_config_t *config, bool digital)
{
	analog_out.init(&s770_out_circuit, &analog_model_);
	analog_in.init(&s7_in_s770_circuit, &analog_in_model_);
	analog_out.join(&analog_in);
	digital_ = digital;
	expansion_max_ = digital ? S770_EXPANSION_MAX : S750_EXPANSION_MAX;
	size_t size;
	const void *rom = s7_boot_rom(roms, &size);
	boot_size_ = size;
	boot_.reset(new (std::nothrow) uint8_t[size]);
	dram.reset(new (std::nothrow) uint8_t[S7_GA_DRAM_SIZE]());
	if (!boot_ || !dram || fit_wave(0))
		return false;
	memcpy(boot_.get(), rom, size);

	rom_id_ = wave_hash_add(WAVE_ID_SEED, rom, size);
	const uint64_t id = wave_hash_add(WAVE_ID_SEED, rom, ROM_ID_BYTES);
	for (int n = 0; n < std::ssize(LOADERS); n++)
		if (LOADERS[n].id == id)
			loader_ = n;
	clock_ = loader_ >= 0 && LOADERS[loader_].turbo ? S770_TURBO_STATE_CLOCK : S770_STATE_CLOCK;
	midi_.init(S770_MIDI_PORTS, S770_DEFAULT_RATE);

	const S7Ga::Link link = { boot_page, boot_read, nullptr, io_read, io_write, dma_read, dma_write, wave_read,
	                            wave_write, fdc_tc, midi_tx, this };
	ga.init(&cpu, dram.get(), clock_, &link);
	I80c196kb::Bus bus;
	bus = {};
	ga.bus(&bus);
	bus.read_port = read_port;
	bus.write_port = write_port;
	cpu.init(&bus);

	const Sp::Link sl = { sp_irq, this };
	sp.init(&sl, S770_DEFAULT_RATE, true);
	tvf.init(S770_DEFAULT_RATE);
	rate_ = S770_DEFAULT_RATE;
	mix.init();
	mix.set_serial_callback(mix_serial, this);
	wave_map();

	const Upd765::Link fl = { fdc_intrq, fdc_drq, fdc_motor, fdc_step, this };
	const Upd765::Config fc = { S770_FLOPPY_DRIVES, true, true, 255 };
	fdc.init(clock_, &fc, &fl);

	const Mb89352::Link ml = { nullptr, spc_dreq, this };
	spc.init(clock_, 8000000u, &ml);
	scsi.init();

	t6963c.init(S770_LCD_RAM, 6, 40, 8);
	if (roms->lcd_rom && roms->lcd_rom_size == T6963C_CG_ROM_SIZE)
	{
		cg_rom_.reset(new (std::nothrow) uint8_t[T6963C_CG_ROM_SIZE]);
		if (cg_rom_)
		{
			memcpy(cg_rom_.get(), roms->lcd_rom, T6963C_CG_ROM_SIZE);
			t6963c.set_cg_rom(cg_rom_.get());
		}
	}
	vdp.init(clock_);
	eeprom.init(clock_);
	eeprom_default(eeprom.data.data(), digital_);
	ext.init(clock_);
	return true;
}

/* an empty drive's change line is up, and the boot ROM goes on to the SCSI units; the instant boot's system disk stands
 * in for one in the drive */
void S770::empty_drive_at_power_on()
{
	if (!fdc.has_disk(0))
		fdc.drive[0].changed = !system_disk_fits();
}

void S770::reset()
{
	analog_out.reset();
	frame_ = 0;
	stable_since_ = 0;
	lcd_hash_ = 0;
	lcd_page_ = false;
	system_since_ = 0;
	disk_wait_.reset();
	swap_until_ = 0;
	state_rest_ = 0;
	key_row_ = 0;
	dial_.pending = 0;
	dial_.idle = 0;
	io_touched_ = false;
	trap_armed_ = loader_ >= 0;
	std::ranges::fill(panel_, 0);
	std::ranges::fill(aes_, 0);
	memset(out_, 0, sizeof(out_));
	midi_.reset();

	set_rate(S770_DEFAULT_RATE);
	wave_map();
	sp.reset();
	tvf.reset();
	mix.reset();
	t6963c.reset();
	eeprom.reset();
	ga.reset();
	cpu.states = 0;
	cpu.reset();
	cpu.states = 0;
	vdp.reset(0);
	ext.reset(0);
	pointer_.pending = false;
	fdc.reset(0);
	fdc.drive[0].changed = false;
	empty_drive_at_power_on();
	spc.reset(0);
	scsi.reset();
	ga.map();
	frame_end_ = 0;
}

/* ---------------------------------------------------------------- the instant boot */

bool S770::system_disk_fits() const
{
	if (!system_ || loader_ < 0)
		return false;
	const uint8_t *sector = system_.get();
	const uint8_t kind = sector[BOOT_SIGNATURE_BYTES];
	return !memcmp(sector, boot_.get() + LOADERS[loader_].signature, BOOT_SIGNATURE_BYTES) && (kind == '0' || kind == '1');
}

void S770::instant_boot()
{
	trap_armed_ = false;
	if (!system_disk_fits())
		return;
	const uint32_t first = system_size_ == DISK_2HD ? SYSTEM_FIRST_2HD : SYSTEM_FIRST_2DD;
	memcpy(dram.get(), system_.get() + first, S770_SYSTEM_BYTES - first);
	uint16_t *w = &eeprom.data[EEPROM_BOOT_WORD];
	*w = (*w & 0x00ff) | (BOOT_FROM_FLOPPY << 8);
	eeprom.written = true;
	ga.write(3, 0x0000, 0xffff);
	cpu.psw &= ~PSW_I;
	cpu.pc = SYSTEM_ENTRY;
}

bool S770::at_loader() const
{
	return cpu.pc == LOADERS[loader_].entry && s7_ga_boot(ga.regs[0]);
}

/* ---------------------------------------------------------------- the frame */

bool S770::midi_take(void *user, int port, uint8_t byte)
{
	S770 *b = static_cast<S770 *>(user);
	(void)port;
	return b->ga.receive_midi(byte);
}

void S770::run_cpu(uint64_t target)
{
	I80c196kb *const c = &cpu;
	while (c->states < target)
	{
		uint64_t limit = target;
		const uint64_t spc_at = spc.next_event(), fdc_at = fdc.next_event();
		if (spc_at > c->states && spc_at < limit)
			limit = spc_at;
		if (fdc_at > c->states && fdc_at < limit)
			limit = fdc_at;
		io_touched_ = false;
		if (trap_armed_)
			while (c->states < limit && !io_touched_)
			{
				if (at_loader())
				{
					instant_boot();
					break;
				}
				c->step();
			}
		else if (pointer_.pending)
			while (c->states < limit && !io_touched_ && pointer_.pending)
			{
				pointer_.watch(&ga);
				c->step();
			}
		else
			while (c->states < limit && !io_touched_)
				c->step();
		spc.advance(c->states);
		fdc.advance(c->states);
	}
}

/* a page of the system's has its function keys' labels along the bottom, light on a dark bar; the boot ROM's screens
 * and the system's start-up messages leave the bottom rows light (the chip's dots set) */
uint32_t S770::lcd_hash(bool *page) const
{
	uint8_t dots[S770_SCREEN_WIDTH * S770_SCREEN_HEIGHT];
	t6963c.render(dots, S770_SCREEN_WIDTH, S770_SCREEN_HEIGHT);
	const uint32_t h = s7_dots_hash(dots, sizeof(dots));
	const size_t bar = 8 * S770_SCREEN_WIDTH;
	size_t dark = 0;
	for (size_t n = 0; n < bar; n++)
		dark += !dots[sizeof(dots) - bar + n];
	*page = dark > bar / 2 && dark < bar;
	if (*page || !system_since_)
		return h;
	std::vector<uint8_t> crt(RF5C16_WIDTH * RF5C16_HEIGHT);
	vdp.render(crt.data());
	size_t lit = 0;
	for (uint8_t c : crt)
		lit += c != 0;
	*page = lit != 0;
	return h ^ s7_dots_hash(crt.data(), crt.size());
}

void S770::run_sound()
{
	const int32_t *record = in_[0];
	if (analog_out.on)
	{
		analog_in.run(in_[0], rate_);
		record = analog_in.out;
	}
	sp.run(record);
	int32_t in[TVF_VOICES] = { 0 };
	for (int v = 0; v < SP_VOICES; v++)
		in[v < 16 ? (v + 28) & 31 : v - 8] += sp.out[v];
	tvf.run(in);
	for (int v = 0; v < MIX_VOICES; v++)
		mix.set_input(v, mix_voice_word(tvf_output_float(tvf.out[v]) * 0.25f));
	if (digital_)
		mix.set_serial_input(in_[1][0], in_[1][1]);
	mix.run_sample();
	const bool monitor = !(panel_[PANEL_PORT_A] & PORT_A_MONITOR_OFF);
	for (int c = 0; c < 2; c++)
		out_[0][c] = mix.output[MIX_OUTPUT_LEFT + c] * 16 + (monitor ? (int32_t)((int64_t)in_[0][c] * 125 / 1024) : 0);
	for (int p = 0; p < 3; p++)
		for (int c = 0; c < 2; c++)
			out_[1 + p][c] = (int64_t)mix.output[MIX_OUTPUT_INDIVIDUAL + 2 * p + c] * 16 * 22 / 39;
	if (digital_)
		for (int c = 0; c < 2; c++)
			out_[4][c] = mix.serial_output[c];
}

void S770::run_frame()
{
	midi_.deliver(frame_, midi_take, this);
	ext.advance(cpu.states);
	pointer_.apply(&ga, frame_, rate_);

	state_rest_ += clock_;
	frame_end_ += state_rest_ / rate_;
	state_rest_ %= rate_;
	run_cpu(frame_end_);
	run_sound();

	if ((frame_ & 1023) == 0)
	{
		bool page;
		const uint32_t h = lcd_hash(&page);
		if (h != lcd_hash_ || !page)
		{
			lcd_hash_ = h;
			stable_since_ = frame_;
		}
		lcd_page_ = page;
		if (!system_since_ && !s7_ga_boot(ga.regs[0]))
			system_since_ = frame_;
	}
	if (analog_out.on)
	{
		int32_t words[8];
		for (int n = 0; n < 8; n++)
			words[n] = out_[n >> 1][n & 1];
		analog_out.run(words, rate_);
	}
	frame_++;
}

/* the system is up: DRAM's program running (window 0000 off the boot ROM), a page of its own drawn and settled; or the
 * boot ROM waits for a system disk */
bool S770::idle() const
{
	if (!system_since_)
		return disk_wait_.holds(frame_, rate_);
	return lcd_page_ && frame_ - stable_since_ >= (uint64_t)rate_ * S770_SETTLE_SECONDS;
}

/* ---------------------------------------------------------------- the panel */

static const S7Key KEYS[] =
{
	{ SCEMU_BUTTON_CURSOR_RIGHT, 0, 0 }, { SCEMU_BUTTON_CURSOR_DOWN, 0, 1 }, { SCEMU_BUTTON_CURSOR_LEFT, 0, 2 },
	{ SCEMU_BUTTON_INC, 0, 3 }, { SCEMU_BUTTON_CURSOR_UP, 0, 4 }, { SCEMU_BUTTON_DEC, 0, 5 },
	{ SCEMU_BUTTON_EXIT, 1, 0 }, { SCEMU_BUTTON_F5, 1, 1 }, { SCEMU_BUTTON_F4, 1, 2 }, { SCEMU_BUTTON_F3, 1, 3 },
	{ SCEMU_BUTTON_F2, 1, 4 }, { SCEMU_BUTTON_F1, 1, 5 }, { SCEMU_BUTTON_JUMP, 1, 6 },
	{ SCEMU_BUTTON_INDEX, 2, 0 }, { SCEMU_BUTTON_MARK, 2, 1 }, { SCEMU_BUTTON_COMMAND, 2, 2 },
	{ SCEMU_BUTTON_GRAPHIC, 2, 3 }, { SCEMU_BUTTON_SOUND_PLAY, 2, 4 }, { SCEMU_BUTTON_SYSTEM, 2, 5 },
	{ SCEMU_BUTTON_SOUND, 2, 6 }, { SCEMU_BUTTON_PERFORM, 2, 7 },
};

void S770::button(scemu_button_t button, bool down)
{
	s7_press(KEYS, keys_, button, down);
}

/* ---------------------------------------------------------------- the factory state */

bool S770::factory_reset()
{
	eeprom_default(eeprom.data.data(), digital_);
	reset();
	const uint64_t limit = 120 * (uint64_t)S770_DEFAULT_RATE;
	do
		run_frame();
	while (!idle() && frame_ < limit);
	return idle();
}

/* ---------------------------------------------------------------- the state */

void S770::wave_put(StateWriter *w, void *user)
{
	S770 *b = static_cast<S770 *>(user);
	w->put8(b->expansion_mb_);
	s7_put_wave(w, b->wave.get(), (S770_INTERNAL_MB + b->expansion_mb_) << 19);
}

void S770::wave_get(StateReader *r, void *user)
{
	S770 *b = static_cast<S770 *>(user);
	const unsigned mb = r->get8();
	if (mb & 1 || mb > b->expansion_max_ || b->fit_wave(mb))
	{
		r->ok = false;
		return;
	}
	s7_get_wave(r, b->wave.get(), (S770_INTERNAL_MB + mb) << 19);
}

bool S770::state_restored(void *user)
{
	S770 *b = static_cast<S770 *>(user);
	const uint32_t rate = b->rate_;
	b->rate_ = 0;
	b->set_rate(rate);
	b->wave_map();
	b->ga.map();
	b->ext.restored();
	b->pointer_.pending = false;
	return true;
}

void S770::state_register(StateRegistry *reg)
{
	reg->chunk("BRD7");
	reg->var(1, rate_);
	reg->var(2, state_rest_);
	reg->var(3, frame_end_);
	reg->array(4, panel_);
	reg->array(5, aes_);
	reg->var(6, key_row_);
	reg->array(7, keys_);
	reg->var(8, dial_.pending);
	reg->var(9, dial_.idle);
	reg->flag(10, trap_armed_);
	reg->var(11, frame_);
	reg->var(12, stable_since_);
	reg->var(13, lcd_hash_);
	reg->flag(14, lcd_page_);
	reg->var(15, system_since_);
	reg->var(core::state_hint(16), disk_wait_.since);
	reg->var(core::state_hint(17), disk_wait_.last);
	reg->var(core::state_hint(18), swap_until_);

	reg->chunk("CPU ");
	cpu.state(reg);

	reg->chunk("DRAM");
	reg->block(1, dram.get(), S7_GA_DRAM_SIZE);

	reg->chunk("GA7 ");
	ga.state(reg);

	reg->chunk("EEPR");
	eeprom.state(reg);

	reg->chunk("SP  ");
	sp.state(reg);

	reg->chunk("TVF ");
	tvf.state(reg);

	reg->chunk("MIX ");
	mix.state(reg);

	reg->chunk("WAVE");
	reg->custom(1, wave_put, wave_get, this);

	reg->chunk("LCD ");
	t6963c.state(reg);

	reg->chunk("VDP ");
	vdp.state(reg);

	reg->chunk("EXT ");
	ext.state(reg);

	reg->chunk("FDC ");
	fdc.state(reg);

	reg->chunk("SPC ");
	spc.state(reg);
	scsi.state(reg);

	reg->chunk("MIDI");
	midi_.state(reg);

	reg->after_load(state_restored, this);
}

/* ---------------------------------------------------------------- the board as the API sees it */

const BoardType S770::type = { S770::validate_roms, nullptr, S770::create };
const BoardType S750::type = { S770::validate_roms, nullptr, S750::create };

template <class B> std::unique_ptr<Board> S770::make(const scemu_roms_t *roms, const scemu_config_t *config, bool digital,
                                                     const char **error)
{
	std::unique_ptr<B> b(new (std::nothrow) B());
	if (!b)
	{
		*error = "out of memory";
		return nullptr;
	}
	if (!b->init(roms, config, digital))
	{
		*error = "machine initialisation failed";
		return nullptr;
	}
	return b;
}

std::unique_ptr<Board> S770::create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error)
{
	return make<S770>(roms, config, true, error);
}

std::unique_ptr<Board> S750::create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error)
{
	return make<S750>(roms, config, false, error);
}

int32_t S770::output(int pair, int channel) const
{
	if (pair < 0 || pair >= output_count())
		return 0;
	return analog_out.on && pair < S770_OUT_SLOTS / 2 ? analog_out.out[pair * 2 + (channel & 1)] : out_[pair][channel & 1];
}

const char *S770::set_digital_input(int pair, uint32_t rate, bool emphasis)
{
	(void)pair;
	if (!s7_digital_rate_ok(rate))
		return "a digital input runs at 44100, 48000 or 32000 Hz";
	digital_rate_ = rate;
	digital_emphasis_ = emphasis;
	if (panel_[PANEL_PORT_A] & PORT_A_VCXCOM)
		set_rate(clock_rate());
	return nullptr;
}

const char *S750::set_digital_input(int pair, uint32_t rate, bool emphasis)
{
	(void)pair, (void)rate, (void)emphasis;
	return "the S-750 has no digital input";
}

void S770::input(int pair, int32_t left, int32_t right)
{
	if (pair >= 0 && pair < (digital_ ? S770_INPUTS : S750_INPUTS))
	{
		in_[pair][0] = left;
		in_[pair][1] = right;
	}
}

void S770::set_midi_out(scemu_midi_out_fn fn, void *user)
{
	midi_out_ = fn;
	midi_out_user_ = user;
}

uint32_t S770::leds() const
{
	static const int8_t LAMPS[8] = { SCEMU_S7_LED_JUMP, SCEMU_S7_LED_GRAPHIC, SCEMU_S7_LED_SYSTEM, SCEMU_S7_LED_SOUND,
	                                 SCEMU_S7_LED_PERFORM, -1, SCEMU_S7_LED_MIDI, SCEMU_S7_LED_SCSI };
	uint32_t leds = 0;
	for (int n = 0; n < 8; n++)
		if (LAMPS[n] >= 0 && (panel_[PANEL_LAMPS] & (1u << n)))
			leds |= 1u << LAMPS[n];
	if (fdc.drive[0].motor)
		leds |= 1u << SCEMU_S7_LED_DRIVE;
	return leds;
}

/* the module shows a set dot clear and an unset one dark */
bool S770::bitmap(uint8_t *frame)
{
	t6963c.render(frame, S770_SCREEN_WIDTH, S770_SCREEN_HEIGHT);
	for (size_t n = 0; n < (size_t)S770_SCREEN_WIDTH * S770_SCREEN_HEIGHT; n++)
		frame[n] = ~frame[n];
	return true;
}

core::Size S770::bitmap_size() const
{
	return { S770_SCREEN_WIDTH, S770_SCREEN_HEIGHT };
}

static const scemu_video_output_t VIDEO[] = { { "CRT", "crt", 4, 3 } };

const scemu_video_output_t *S770::video_outputs(int *count) const
{
	*count = 1;
	return VIDEO;
}

core::Size S770::video_size(int output) const
{
	(void)output;
	return { RF5C16_WIDTH, RF5C16_HEIGHT };
}

void S770::video(int output, uint8_t *rgba)
{
	(void)output;
	vdp.render_rgba(S770_CRT_MIDDLE, rgba);
}

uint32_t S770::video_generation(int output) const
{
	(void)output;
	return vdp.generation;
}

const char *S770::set_ext_port(scemu_ext_port_t device)
{
	if ((unsigned)device > SCEMU_EXT_PORT_REMOTE_MOUSE)
		return "no such device for the port";
	ext.plug(device, cpu.states);
	return nullptr;
}

void S770::mouse(int dx, int dy, unsigned buttons)
{
	ext.move_mouse(dx, dy, buttons);
}

bool S770::pointer_set(int output, int x, int y)
{
	return output == 0 && pointer_.set_dots(&ga, &vdp, frame_, rate_, x, y);
}

std::optional<PointerAt> S770::pointer_get()
{
	const std::optional<core::Point> p = pointer_.get_dots(&ga, &vdp, frame_, rate_);
	return p ? std::optional<PointerAt>(PointerAt{ 0, p->x, p->y }) : std::nullopt;
}

void S770::remote_key(scemu_remote_key_t key, bool down)
{
	ext.remote_key(key, down);
}

void S770::remote_dial(int steps)
{
	ext.remote_dial(steps);
}

uint32_t S770::remote_leds() const
{
	return ext.remote_leds();
}

void S770::set_drive_events(void (*fn)(void *user, int drive, scemu_drive_event_t event, bool disk, uint64_t frame), void *user)
{
	drive_event_ = fn;
	drive_user_ = user;
}

size_t S770::nvram_get(void *buffer, size_t size) const
{
	return s7_eeprom_get(eeprom, buffer, size);
}

bool S770::nvram_set(const void *buffer, size_t size)
{
	return s7_eeprom_set(eeprom, buffer, size);
}

bool S770::clear_memory()
{
	eeprom_default(eeprom.data.data(), digital_);
	return true;
}

int S770::controller() const
{
	return eeprom.data[EEPROM_CONTROLLER_WORD] >> 8;
}

void S770::set_controller(int controller)
{
	uint16_t *w = &eeprom.data[EEPROM_CONTROLLER_WORD];
	*w = (*w & 0x00ff) | (controller << 8);
	eeprom.written = true;
}

/* asking for another disk, the boot ROM waits to see the drive empty: a disk put in another's place comes a second after it */
const char *S770::set_medium(int drive, scemu_medium_kind_t kind, const Media *media)
{
	if (drive == SCEMU_DRIVE_FLOPPY(0) && kind != SCEMU_MEDIUM_NONE && fdc.has_disk(0) && frame_ && !system_since_)
		swap_until_ = frame_ + (uint64_t)rate_ * S7_SWAP_SECONDS;
	if (drive == SCEMU_DRIVE_FLOPPY(0))
		return fdc.insert(0, kind == SCEMU_MEDIUM_NONE ? nullptr : media, cpu.states);
	return scsi.set(spc, drive, kind, media, S770_CD_SPEED, nullptr);
}

ScsiTarget *S770::cd_drive(int drive)
{
	return scsi.cd_drive(drive);
}

scemu_medium_kind_t S770::medium(int drive) const
{
	if (drive == SCEMU_DRIVE_FLOPPY(0))
		return fdc.has_disk(0) ? SCEMU_MEDIUM_FLOPPY : SCEMU_MEDIUM_NONE;
	return scsi.medium(drive);
}

void S770::set_cd_speed(int drive, unsigned speed)
{
	scsi.set_cd_speed(drive, speed);
}

/* the program space as the gate array's bus: DRAM at 00000-FFFFF, the boot ROM at 100000 (mirrored); the wave space a
 * word an address, as MAME's share holds it: the board's 2 MB and the expansion above it from word 0; and from
 * S7_WAVE_AS_CHIP as the voice chip addresses it */
void S770::read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width)
{
	const uint32_t wave_words = (S770_INTERNAL_MB + expansion_mb_) << 19;
	for (size_t n = 0; n < count; n++)
	{
		const uint32_t a = address + (uint32_t)n;
		if (space == SCEMU_SPACE_WAVE)
		{
			const uint16_t word = a >= S7_WAVE_AS_CHIP ? sp.wave_peek(a - S7_WAVE_AS_CHIP) : a < wave_words ? wave[a] : 0;
			if (width == 16)
			{
				buffer[2 * n] = word;
				buffer[2 * n + 1] = word >> 8;
			}
			else
				buffer[n] = word;
		}
		else
		{
			const uint32_t p = a & 0x1fffff;
			buffer[n] = p < S7_GA_DRAM_SIZE ? dram[p] : boot_[p & (boot_size_ - 1)];
		}
	}
}

/* ---------------------------------------------------------------- the models */

namespace
{

const scemu_pair_t OUT_S770[] = { { "STEREO OUT", "stereo", true, false }, { "INDIVIDUAL OUT 1/2", "indiv12", true, false },
                                         { "INDIVIDUAL OUT 3/4", "indiv34", true, false }, { "INDIVIDUAL OUT 5/6", "indiv56", true, false },
                                         { "DIGITAL OUT", "digital", false, true } };
const scemu_pair_t IN_S770[] = { { "INPUT", "in", true, false }, { "DIGITAL IN", "digital", false, true } };
/* the front panel's phone jacks; while one is empty its channel takes the rear XLR's, which is not modelled */
const scemu_jack_t JACKS_S770[] = { { "INPUT L (MONO)", "input-l", 0, 0, -1 }, { "INPUT R", "input-r", 0, 1, -1 } };

/* STEREO OUT's jacks cross-wired through their contacts; the INDIVIDUAL OUTs a mono jack a channel */
const scemu_jack_t OUT_JACKS_S770[] = {
	{ "STEREO OUT L (MONO)", "out-stereo-l", 0, 0, 1, 0.53611 },
	{ "STEREO OUT R", "out-stereo-r", 0, 1, 0, 0.53611 },
	{ "INDIVIDUAL OUT 1", "out-1", 1, 0, -1 },
	{ "INDIVIDUAL OUT 2", "out-2", 1, 1, -1 },
	{ "INDIVIDUAL OUT 3", "out-3", 2, 0, -1 },
	{ "INDIVIDUAL OUT 4", "out-4", 2, 1, -1 },
	{ "INDIVIDUAL OUT 5", "out-5", 3, 0, -1 },
	{ "INDIVIDUAL OUT 6", "out-6", 3, 1, -1 }
};

const Model MODELS[] = {
	{ 27, { SCEMU_MODEL("s750", "S-750", "S-7xx"), .emulated = true, .headless = false,
		  .sockets = { .simm_slots = S770_WAVE_SOCKETS, .scsi_ids = S770_SCSI_UNITS, .cd_speed = S770_CD_SPEED,
		               .floppy_drives = S770_FLOPPY_DRIVES, .ext_port = "EXT CTRL" },
		  SCEMU_PAIRS(OUT_S770, S750_OUTPUTS), .inputs = IN_S770, .input_count = S750_INPUTS, SCEMU_JACKS(JACKS_S770), SCEMU_OUT_JACKS(OUT_JACKS_S770), SCEMU_MIDI(MIDI_IN_ONE, MIDI_OUT_ONE), SCEMU_ANALOG(analog::standard_variants),
		  .category = "Samplers" },
	  &S750::type, 24, 0, 0, true, false, false },
	{ 29, { SCEMU_MODEL("s770", "S-770", "S-7xx"), .emulated = true, .headless = false,
		  .sockets = { .simm_slots = S770_WAVE_SOCKETS, .scsi_ids = S770_SCSI_UNITS, .cd_speed = S770_CD_SPEED,
		               .floppy_drives = S770_FLOPPY_DRIVES, .ext_port = "EXT CTRL" },
		  SCEMU_PAIRS(OUT_S770, S770_OUTPUTS), .inputs = IN_S770, .input_count = S770_INPUTS, SCEMU_JACKS(JACKS_S770), SCEMU_OUT_JACKS(OUT_JACKS_S770), SCEMU_MIDI(MIDI_IN_ONE, MIDI_OUT_ONE), SCEMU_ANALOG(analog::standard_variants),
		  .category = "Samplers", .cd_input = true },
	  &S770::type, 23, 0, 0, true, false, false },
};

}

extern const Models s770_models = { MODELS, sizeof(MODELS) / sizeof(MODELS[0]) };

}
