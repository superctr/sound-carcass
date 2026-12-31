#ifndef SCEMU_SC88_H
#define SCEMU_SC88_H

#include <array>
#include <cstdint>
#include <cstddef>
#include <memory>
#include "board/board.h"
#include "board/board_shared.h"
#include "board/sc_shared.h"
#include "cpu/h8500.h"
#include "dsp/xp.h"
#include "core/bus.h"
#include "dsp/lsp.h"
#include "periph/lcd.h"
#include "periph/t6a04.h"
#include "periph/sc88_hle.h"
#include "core/midi_queue.h"
#include "core/jit.h"
#include "analog/sc55_out.h"
#include "analog/sc88_out.h"
#include "analog/xv_out.h"
#include "periph/wave_rom.h"

namespace scemu::board
{

/* The SC-88 family board.  One frame of the XP's sample clock is the unit of
 * time: the H8 runs its share of cycles, the sub-CPU and gate array tick, the
 * XP produces a sample and, on the Pro, clocks the LSP once through the serial
 * link. */

constexpr uint32_t SC88_SAMPLE_RATE = 32000u;
constexpr uint32_t SC88_XP_CLOCK = 24576000u;
constexpr uint32_t SC88_XP_CLOCKS_PER_FRAME = 768u;
constexpr uint32_t SC88_H8_CLOCK = 10000000u;
constexpr uint32_t SC88_H8_HALF_CYCLES_PER_FRAME = 625u;

constexpr int SC88_SRAM_SIZE = 0x10000;
constexpr int SC880_SRAM_SIZE = 0x40000;
constexpr int SC88_MIDI_PORTS = 2;

class Sc88Family : public Board
{
public:
	/* uPD65622 gate array: interrupt aggregator on IRQ0, LED driver, LCD command/data FIFO. */
	class Ga
	{
	public:
		void init(periph::Lcd *display, void (*on_irq)(void *user, bool state), void *owner);
		void reset();
		uint8_t read(uint32_t offset);
		void write(uint32_t offset, uint8_t data);
		void frame();

		std::array<uint8_t, 0x100> regs;
		uint8_t int_pending;
		uint8_t int_mask;
		uint16_t leds;
		uint8_t lcd_fifo[13];
		uint8_t lcd_fifo_count;
		bool lcd_command_pending;
		uint32_t lcd_busy_frames;
		periph::Lcd *lcd;
		periph::T6a04 *glass;           /* the SC-880's controller, which the FIFO feeds in the HD44780's place */
		void (*irq)(void *user, bool state);
		void *user;
	};

	struct Map
	{
		uint32_t sram_base;
		uint32_t sram_alias[2];
		uint32_t xp_base;
		uint32_t sub_base;
		uint32_t ga_base;
		uint32_t lsp_base;
	};

	/* what tells the models apart where it is only data */
	struct Model
	{
		size_t program_size;
		bool program_word_swapped;
		const periph::WaveSet *waves;
		uint32_t wave_select;
		const Map *map;
		size_t sram_size;
		const analog::Circuit *circuit;   /* none where the output stage is not modelled */
		bool lsp;
		bool panel;
		bool lcd_line;            /* the glass lit from P6-0 (LCDBL) */
		bool xg;
		bool strobes_low;
		bool raw_45;
	};

	Sc88Family(const Sc88Family &) = delete;
	Sc88Family &operator=(const Sc88Family &) = delete;

	void reset() override;
	void run_frame() override;
	bool idle() const override;
	uint64_t frame() const override;
	uint64_t rom_id() const override;
	uint32_t sample_rate() const override;
	int output_count() const override;
	int32_t output(int pair, int channel) const override;
	int output_phases() const override;
	int32_t output_at(int pair, int channel, int phase) const override;
	analog::Stage *analog() override;
	core::MidiQueue *midi() override;
	void set_midi_out(scemu_midi_out_fn fn, void *user) override;
	void set_active_sensing(bool on) override;
	void set_computer_switch(scemu_computer_switch_t sw) override;
	void button(scemu_button_t button, bool down) override;
	uint32_t leds() const override;
	const scemu_lcd_t *lcd() override;
	void lcd_ack() override;
	scemu_display_kind_t display_kind() const override;
	size_t nvram_size() const override;
	size_t nvram_get(void *buffer, size_t size) const override;
	bool nvram_set(const void *buffer, size_t size) override;
	void state_register(core::StateRegistry *reg) override;
	void read(scemu_space_t space, uint32_t address, uint8_t *buffer, size_t count, int width) override;

	/* a key by its place in the matrix: its strobe row and return bit (the SC-880's, which scemu's buttons do not name) */
	void matrix_key(int row, int bit, bool down);
	/* the MIDI bytes due, into the sub-CPU or the SCI */
	void deliver_midi();
	bool muted() const { return mute_; }

	std::unique_ptr<uint8_t[]> program_rom;
	WaveImage wave;
	std::unique_ptr<uint8_t[]> sram;
	cpu::H8500 cpu{};
	core::Space wave_space{};              /* the wave ROMs' bus as the board answers it */
	dsp::Xp xp{};
	dsp::Lsp lsp{};
	Ga ga{};
	periph::Lcd hd44780{};
	periph::T6a04 glass{};
	periph::Sc88Hle sub{};
	analog::Stage analog_out{};

protected:
	bool dial_phase_ = true;
	explicit Sc88Family(const Model &model) : model_(&model) {}
	static const char *validate(const Model &model, const scemu_roms_t *roms);
	template <class B> static std::unique_ptr<B> make(const scemu_roms_t *roms, const scemu_config_t *config,
	                                                  const char **error);

private:
	bool init(const scemu_roms_t *roms, const scemu_config_t *config);
	void update_display();
	void display_restored();
	int decode(uint32_t address, uint32_t *offset) const;
	int32_t dac_word(int pair, int channel) const;
	bool phased() const;
	static void ga_irq(void *user, bool state);
	static void xp_irq(void *user, bool state);
	static void sub_irq(void *user, bool state);
	static bool sub_listening(void *user);
	static void sub_midi_out(void *user, uint8_t byte);
	static void xp_port_out(void *user, int port, int32_t word);
	static int32_t xp_port_a_in(void *user, int strobe);
	static uint16_t bus_read16(void *user, uint32_t address);
	static uint8_t bus_read8(void *user, uint32_t address);
	static void bus_write8(void *user, uint32_t address, uint8_t data);
	static void bus_write16(void *user, uint32_t address, uint16_t data);
	static uint8_t bus_read_port(void *user, int port);
	static void bus_write_port(void *user, int port, uint8_t data, uint8_t ddr);
	static uint16_t bus_read_adc(void *user, int channel);
	static void bus_sci_tx(void *user, int channel, uint8_t byte);
	static bool midi_take(void *user, int port, uint8_t byte);
	static bool state_restored(void *user);

	const Model *model_;
	Map map_{};
	core::JitAlloc jit_{};
	uint64_t rom_id_{};
	size_t program_rom_size_{};
	size_t sram_size_{};
	uint32_t cpu_half_cycles_{};
	bool has_lsp_{};
	bool has_panel_{};
	bool lcd_line_{};

	bool xp_int_{};
	bool mute_{};
	/* the output stage, at two samples a word but on the SC-880, whose board is not read: its D/A an AKM part not
	 * known, the SC-8850's circuit at one sample a word stands in */
	analog::Linear analog_model_{};
	analog::Phased analog_phased_{};
	bool lcd_lit_{};          /* the SC-88VL's LCDBL line, its P6-0; the glass is dark without it */
	bool lcd_powered_{};      /* the controller's own display-on bit, before that line */
	bool lsp_mute_{};
	uint8_t lsp_falls_{};
	scemu_computer_switch_t computer_switch_{};

	uint64_t frame_{};
	core::MidiQueue midi_{};
	scemu_midi_out_fn midi_out_{};
	void *midi_out_user_{};
};

class Sc88 : public Sc88Family
{
public:
	static const BoardType type;
	static const char *validate_roms(const scemu_roms_t *roms);
	static std::unique_ptr<Board> create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error);

protected:
	explicit Sc88(const Model &model) : Sc88Family(model) {}

private:
	friend class Sc88Family;
	Sc88();
};

/* The SC-88VL: the SC-88 with a POWER/STANDBY key and lamp and a glass lit from the CPU. */
class Sc88vl final : public Sc88
{
public:
	static const BoardType type;
	static const char *validate_roms(const scemu_roms_t *roms);
	static std::unique_ptr<Board> create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error);

	void button(scemu_button_t button, bool down) override;
	uint32_t leds() const override;

private:
	friend class Sc88Family;
	Sc88vl();
};

/* The SC-88Pro: the LSP for the insertion effect, a second output pair, the lens's red die on the second common. */
class Sc88Pro : public Sc88Family
{
public:
	static const BoardType type;
	static const char *validate_roms(const scemu_roms_t *roms);
	static std::unique_ptr<Board> create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error);

	uint32_t leds() const override;

protected:
	explicit Sc88Pro(const Model &model) : Sc88Family(model) {}

private:
	friend class Sc88Family;
	Sc88Pro();
};

/* The VE-GS Pro: no panel, its MIDI on the CPU's own SCI. */
class VegsPro final : public Sc88Pro
{
public:
	static const BoardType type;
	static const char *validate_roms(const scemu_roms_t *roms);
	static std::unique_ptr<Board> create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error);

	uint32_t leds() const override;

private:
	friend class Sc88Family;
	VegsPro();
};

/* The SC-880: the SC-88Pro's board with a graphic glass on a T6A04-like controller, a VALUE dial and its own keys. */
class Sc880 final : public Sc88Pro
{
public:
	static const BoardType type;
	static const char *validate_roms(const scemu_roms_t *roms);
	static std::unique_ptr<Board> create(const scemu_roms_t *roms, const scemu_config_t *config, const char **error);

	void run_frame() override;
	void button(scemu_button_t button, bool down) override;
	void dial(int steps) override;
	uint32_t leds() const override;
	const scemu_lcd_t *lcd() override;
	scemu_display_kind_t display_kind() const override;
	bool bitmap(uint8_t *frame) override;
	core::Size bitmap_size() const override;
	uint32_t bitmap_generation() const override;
	int segments(uint8_t *digits, int max) const override;

private:
	friend class Sc88Family;
	Sc880();
	void dial_frame();

	scemu_lcd_t graphic_{};             /* the display for the API: blank, but for whether it is on */
	uint32_t generation_{};             /* the glass, moved on as the controller's memory changes */
	int dial_steps_{};                  /* the dial: detents still to step, and the frames left of the one going */
	uint32_t dial_frames_{};
};

}

#endif
