#ifndef SCEMU_MR_H
#define SCEMU_MR_H

#include <array>
#include <cstdint>
#include "core/jit.h"

namespace scemu::core
{
class StateRegistry;
}

namespace scemu::dsp
{

/* Roland MR (the SD-90's MR3): a 512-row program run once a sample on eight input and eight output lanes,
 * reached by its host through a small window.  The rows run only as translated code. */

constexpr int MR_ROWS = 512;
constexpr int MR_CELLS = 256;
constexpr int MR_ERAM_WORDS = 0x5000;
constexpr int MR_LANES = 8;
constexpr int MR_RESULTS = 4;
constexpr int MR_CONTROLS = 0x20;
constexpr int MR_CLOCKS_PER_SAMPLE = 384;

enum
{
	MR_CMD_NONE = 0x0000, MR_CMD_WRITE = 0x0200, MR_CMD_READ = 0x0400, MR_CMD_FIELD = 0x0600,
	MR_CMD_COEFFICIENT = 0x0800, MR_CMD_EXTENDED = 0x0a00
};

/* what a row does, decoded from its word and, for the external memory's address, the word before it */
enum
{
	MR_OP_INVALID, MR_OP_ACC, MR_OP_EXT, MR_OP_ABS, MR_OP_STORE_ABS, MR_OP_CROSS, MR_OP_CONTINUE, MR_OP_K_LOAD,
	MR_OP_ADDRESS, MR_OP_HOST, MR_OP_TRANSFER, MR_OP_K_FORM, MR_OP_NOP, MR_OP_INTERPOLATED, MR_OP_WRAP,
	MR_OP_POSITIVE, MR_OP_COMPARE, MR_OP_SIGN, MR_OP_JUMP, MR_OP_INPUT, MR_OP_SEND, MR_OP_RETURN, MR_OP_TRIANGLE
};

/* The comparison gate's window: rows armed + 4 and + 5 of one path after a value at or above zero, + 6 to + 8
 * after a negative one; `blank_row` is armed, below zero once carried into the next sample. */
constexpr int MR_BLANK_NONE = -9;
constexpr int MR_BLANK_SPAN = 8 + MR_ROWS + 24;

class Mr
{
public:
	struct Row
	{
		uint8_t kind;
		uint8_t path;
		uint8_t cell;
		uint8_t arg;
		bool start;
		bool stores;
		bool gates;
		bool flag;
		int32_t coefficient;
		uint16_t target;
	};

	/* The operands the translated code reads from memory rather than carrying, so that a host write that changes
	 * only these needs no new code: the coefficient, the data cell and the external memory's address. */
	struct Operand
	{
		int64_t coefficient;
		int64_t cell;
		int64_t target;
	};

	bool init(core::JitAlloc *alloc);
	void drop_code();
	void reset();
	/* the host port, as the window maps it: data at +0 (32 bits), the command at +4 (16), the controls at +6, +7
	 * and +1a, the results at +8 to +0f (16 each) and the status at +1e; big-endian, `size` 1, 2 or 4 bytes */
	uint32_t read(uint32_t offset, int size);
	void write(uint32_t offset, uint32_t value, int size);
	uint32_t data_read() const;
	void data_write(uint32_t value, uint32_t mask);
	void command_write(uint16_t value);
	uint16_t result_read(int offset) const;
	uint8_t status_read() const;
	void control_write(int offset, uint8_t value);
	/* A lane's word in Q23, clamped to [-2^23, 2^23 - 1] as the stream takes it; a sample; an output lane's
	 * word, the saturated value in the same scale. */
	void set_input(int lane, int32_t word);
	void run_sample();
	int32_t output_word(int lane) const;
	/* false when there is no translator for the host: the rows then do not run and the outputs stay zero */
	bool translated() const;
	void state(core::StateRegistry *reg);

	/* the data cells twice over, ring[n] equal to ring[n + 256], so the code reads a cell without wrapping */
	std::array<int64_t, 2 * MR_CELLS> ring;

	std::array<uint32_t, MR_ROWS> program;
	std::array<Row, MR_ROWS> rows;
	Operand operand_of[MR_ROWS];

	uint32_t data;
	uint16_t last_command;
	std::array<uint8_t, MR_CONTROLS> control;

	std::array<int32_t, MR_ERAM_WORDS> eram;
	std::array<int64_t, 4> k;
	int64_t address;
	int64_t acc[2];
	int64_t history[3][2];
	uint8_t history_pos;
	int64_t operand;
	uint8_t ring_pos;
	uint16_t eram_pos;
	uint8_t second_pos;
	int64_t second[2][2];
	std::array<int64_t, MR_RESULTS> result;
	std::array<int64_t, MR_LANES> input;
	std::array<int64_t, MR_LANES> output;

	int32_t blank_row;
	uint8_t blank_path;
	uint8_t blank_negative;
	uint8_t blank[2][MR_BLANK_SPAN];

	/* the code's own: the history oldest first on the way in and out, the steps it took modulo three as the
	 * row it left from counts them and as the jumps' skipped rows correct that, and whether the row before a
	 * join armed the gate */
	int64_t history_in[3][2];
	int64_t steps;
	int64_t skew;
	uint8_t armed;

	bool dirty;
	uint32_t compiles;
	core::JitAlloc *jit;
	core::JitCode code;
	void (*sample)(Mr *mr);
};

}

#endif
