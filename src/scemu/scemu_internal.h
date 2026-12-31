#ifndef SCEMU_INTERNAL_H
#define SCEMU_INTERNAL_H

#include <memory>
#include "scemu/scemu.h"
#include "board/board.h"
#include "core/state.h"
#include "core/media.h"
#include "core/midi_queue.h"
#include "scemu/midi_map.h"

namespace scemu
{

namespace cpu { class Sh2; }

/* scemu_read's part the boards share: the CPU's mapped memory a byte an address */
void scemu_peek_cpu(const cpu::Sh2 *cpu, uint32_t address, uint8_t *buffer, size_t count);

/* an FNV-1a hash of a program ROM image, as modes.c's tables name the firmware by */
uint64_t scemu_program_hash(const void *data, size_t size);

}

struct scemu_machine
{
	int model;                        /* its place in scemu_models' list */
	uint64_t program_id;              /* the program ROM's hash, as given (modes.c's tables are keyed by it) */
	scemu_config_t config;
	const char *error;
	std::unique_ptr<scemu::board::Board> board;
	scemu::MidiMap map;
	bool active_sensing;
	scemu_midi_out_fn out_fn;
	void *out_user;
	scemu_drive_event_fn drive_fn;
	void *drive_user;
	void (*boot_hook)(void *user);
	void *boot_user;
	uint64_t process_from;            /* the board's frame as scemu_process started */
	int phase;                        /* the next sample of the board's frame, where it has several (output_phases) */
	bool blank;                       /* without the board's own factory reset: the battery memory blank */
	std::unique_ptr<uint8_t[]> fresh; /* while it is, the machine as reset, a state */
	size_t fresh_size;
	int computer_switch = -1;         /* the rear switch as the host set it, or -1; a power cycle keeps it */
	uint32_t plugs = ~0u;             /* the input jacks with a plug in, as the host set them */
	bool routed = false;              /* some input channel is not its own: route[] applies */
	int8_t route[SCEMU_MAX_INPUTS][2] = {}; /* each input channel's source as the jacks make it: 0 left, 1 right, -1 none */
	uint32_t out_plugs = ~0u;         /* the output jacks with a plug in, as the host set them */
	bool out_mixed = false;           /* some output pair is not as the board gives it: out_mix[] applies */
	struct
	{
		bool on;                      /* the pair's channels are not its own */
		double gain[2][2];            /* each channel of the jacks from the board's left and right */
	} out_mix[SCEMU_MAX_OUTPUTS] = {};
};


#endif
