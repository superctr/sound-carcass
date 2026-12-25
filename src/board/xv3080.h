#ifndef SCEMU_XV3080_H
#define SCEMU_XV3080_H

#include <cstdint>
#include <cstddef>
#include "scemu/scemu.h"
#include "board/board.h"
#include "board/board_shared.h"
#include "scemu/scemu.h"
#include "cpu/sh2.h"
#include "dsp/xp.h"
#include "core/bus.h"
#include "periph/lcd.h"
#include "periph/smartmedia.h"
#include "core/midi_queue.h"
#include "core/jit.h"
#include "periph/tc160g22af.h"
#include "analog/xv_out.h"

namespace scemu::core
{
class StateRegistry;
class StateWriter;
class StateReader;
}

namespace scemu::board
{

/* The XV-3080 board.  One frame of the XPs' sample clock is the unit of time: the SH7042A
 * runs its 1031 and a quarter cycles, the gate array ticks, XP #0 produces its sample and
 * then XP #1, which #0's frame clocks. */

#define XV3080_SAMPLE_RATE 32000u
#define XV3080_SH2_CLOCK 33000000u
#define XV3080_CYCLE_QUARTERS_PER_FRAME 4125u

#define XV3080_BOOT_ROM_SIZE 0x40000
#define XV3080_PROGRAM_ROM_SIZE 0x200000
#define XV3080_WAVE_ROM_SIZE 0x2000000
#define XV3080_WAVE_SPACE_SIZE 0x8000000
#define XV3080_RAM_SIZE 0x400000
#define XV3080_DRAM_SIZE 0x200000
#define XV3080_SRAM_SIZE 0x40000
#define XV3080_OUTPUTS 3
#define XV3080_MIDI_PORTS 1
#define XV3080_SETTLE_SECONDS 4u

#define XV3080_SRJV80_BASE 0x2000000u
#define XV3080_SRJV80_SIZE 0x800000u
#define XV3080_SRX_SLOTS 2
#define XV3080_SRX_BASE 0x4000000u
#define XV3080_SRX_SIZE 0x2000000u

#define XV3080_DISPLAY_REQUEST_CYCLES 1320u

class Xv3080 final : public Board, public Slots, public DataCard, public Drives
{
public:
	static const BoardType type;
	static const char *validate_roms(const scemu_roms_t *roms);
	static uint32_t fixes_known(const void *rom, size_t size);
	static std::unique_ptr<Board> create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error);
	Xv3080(const Xv3080 &) = delete;
	Xv3080 &operator=(const Xv3080 &) = delete;

	const char *set_board(scemu_slot_kind_t kind, int slot, const void *image, size_t size) override;
	bool has_board(scemu_slot_kind_t kind, int slot) const override;
	void reset() override;
	void run_frame() override;
	bool idle() const override;
	void button(scemu_button_t button, bool down) override;
	void dial(int steps) override;
	uint32_t leds() const override;
	bool has_factory_reset() const override { return true; }
	bool factory_reset() override;
	void state_register(core::StateRegistry *reg) override;
	uint64_t frame() const override;
	uint64_t rom_id() const override;
	uint32_t fixes() const override;
	uint32_t sample_rate() const override;
	int output_count() const override;
	int32_t output(int pair, int channel) const override;
	analog::Stage *analog() override;
	const char *set_data_card(const void *image, size_t size, bool write_protected) override;
	void set_data_card_protect(bool write_protected) override;
	bool has_data_card() const override;
	bool data_card_protected() const override;
	uint32_t data_card_writes() const override;
	size_t data_card_get(void *buffer, size_t size) const override;
	const char *set_medium(int drive, scemu_medium_kind_t kind, const core::Media *media) override;
	scemu_medium_kind_t medium(int drive) const override;
	core::MidiQueue *midi() override;
	void set_midi_out(scemu_midi_out_fn fn, void *user) override;
	const scemu_lcd_t *lcd() override;
	void lcd_ack() override;
	scemu_display_kind_t display_kind() const override;
	bool memory_damaged() const override;
	size_t nvram_size() const override;
	size_t nvram_get(void *buffer, size_t size) const override;
	bool nvram_set(const void *buffer, size_t size) override;
	int unit_setting(const char *key) const override;
	const char *set_unit_setting(const char *key, int value) override;
	void read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width) override;
	Slots *slots() override { return this; }
	DataCard *data_card() override { return this; }
	Drives *drives() override { return this; }

	std::unique_ptr<uint8_t[]> boot_rom;
	std::unique_ptr<uint8_t[]> program_rom;
	std::unique_ptr<uint8_t[]> wave;
	std::unique_ptr<uint8_t[]> ram;
	std::unique_ptr<uint8_t[]> dram;
	std::unique_ptr<uint8_t[]> sram;
	cpu::Sh2 cpu{};
	core::Space wave_space{};              /* the wave ROMs' bus as the board answers it */
	dsp::Xp master{};
	dsp::Xp slave{};
	periph::Lcd hd44780{};
	periph::Tc160g22af ga{};
	periph::Smartmedia card{};
	analog::Stage analog_out{};

private:
	Xv3080() = default;
	bool init(const scemu_roms_t *roms, const scemu_config_t *config);
	void ga_write(uint32_t reg, uint8_t data);
	uint8_t card_lines() const;
	void card_write(uint8_t data);
	void update_rom_id();
	void apply_fixes(uint32_t wanted);
	const char *card_insert(const core::Media *media, const void *image, size_t size, bool write_protected);
	static void master_irq(void *user, bool state);
	static void slave_irq(void *user, bool state);
	static int32_t master_link_in(void *user, int strobe);
	static int32_t slave_link_in(void *user, int strobe);
	static uint8_t bus_read8(void *user, uint32_t address);
	static uint16_t bus_read16(void *user, uint32_t address);
	static void bus_write8(void *user, uint32_t address, uint8_t data);
	static void bus_write16(void *user, uint32_t address, uint16_t data);
	static void bus_sci_tx(void *user, int channel, uint8_t byte);
	static bool state_restored(void *user);
	static void card_back_put(core::StateWriter *w, void *user);
	static void card_back_get(core::StateReader *r, void *user);

	core::JitAlloc jit_{};
	uint32_t fixes_{};              /* SCEMU_FIX_* made to the program */
	uint64_t base_id_{};
	uint64_t rom_id_{};

	uint64_t board_id_[SCEMU_SRJV80_SLOTS + SCEMU_SRX_SLOTS]{};
	bool board_present_[SCEMU_SRJV80_SLOTS + SCEMU_SRX_SLOTS]{};

	uint32_t cpu_overshoot_{};
	uint32_t cycle_quarters_{};
	uint32_t display_cycles_{};
	scemu_lcd_t lcd_view_{};
	uint64_t card_busy_until_{};           /* the CPU's cycle the card's R/B line rises after a page program or block erase */
	uint64_t card_back_{};                 /* the CPU's cycle the card is sensed again after a state's load or a swap */
	uint8_t card_latch_{};

	uint64_t frame_{};
	analog::Linear analog_model_{};
	uint64_t stable_since_{};
	uint8_t lcd_seen_[80]{};
	bool damaged_{};
	Sh2Midi midi_{};
};



}

#endif
