// The S-700 samplers' ways: no sound modes and no edit buffers.  The exclusive messages reach the volume's records
// where they lie in memory (its performances, patches, partials and samples, each by its number), so an edit is
// the record's at once and there is nothing to choose again or to write: the unit's own Disk Save keeps a volume.

import { noModes } from '../../machine_kit.js';
import { unitParam } from '../../direct.js';
import { leftInRemote, waveBusy } from './wave.js';

// Whether an S-7xx's program takes MIDI (its Sampling page sets it off), where the emulated unit tells it (direct.js's
// number 'midi-listening', of the programs the host knows it in): true, false, or null.  Other programs are told by
// their silence (reach.js)
const listening = (ctx) => {
	const v = unitParam('midi-listening', ctx);
	return v == null || v > 1 ? null : v === 1;
};

// The S-760's remote over MIDI (machine.remote, MONITOR): its keys as the RC-760 sends them, a DT1 to 01 00 00 10, the
// code in two nibbles.  The S-770 and S-750 have no remote.
const KEYS = [
	[4, [['MODE', 0x01], ['MENU', 0x24], ['COMMAND', 0x12], ['EXIT', 0x16]]],
	[4, [['JUMP', 0x15], ['MARK', 0x10], ['HOME', 0x23], ['START/STOP', 0x13]]],
	[6, [['F1', 0x17], ['F2', 0x18], ['F3', 0x19], ['F4', 0x1a], ['F5', 0x1b], ['F6', 0x1c]]],
	[3, [['S1', 0x2e], ['△', 0x2d], ['S2', 0x2f], ['◁', 0x2b], ['▽', 0x2a], ['▷', 0x2c]]],
	[2, [['DEC', 0x30], ['INC', 0x31]]],
	[3, [['7', 0x39], ['8', 0x3a], ['9', 0x3b], ['4', 0x36], ['5', 0x37], ['6', 0x38], ['1', 0x33], ['2', 0x34], ['3', 0x35], ['0', 0x32], ['ENTER', 0x3c]]],
];
export const s760Remote = {
	keys: KEYS,
	press(ctx, code) {
		const body = [0x01, 0x00, 0x00, 0x10, code >> 4, code & 15];
		const sum = (128 - body.reduce((a, b) => a + b, 0) % 128) % 128;
		ctx.midi.send([0xf0, 0x41, ctx.midi.device, 0x34, 0x12, ...body, sum, 0xf7]);
	},
};

export const s7 = {
	id: 's7',
	...noModes,
	tabFor: () => 'PERFORMANCE',
	// it takes no message while its Sampling page is open, nor while an APPLY holds it in Remote Mode (not a reason)
	listens: { memory: listening, silence: true, why: 'its Sampling page is open', busy: waveBusy },
	partKinds: () => [],
	// the block read to see the unit answer: the volume's name
	sys: (map) => map.top('Volume'),
	// the keyboard's channel off a sound tab: the first
	channel: () => 0,
	async connect(ctx) {
		const { store, sys } = ctx;
		for (let k = 0; k < 20; k++) {
			if (await store.read(sys)) {
				await leftInRemote(ctx);
				return true;
			}
			ctx.status(`Waiting for the unit to answer… (${k + 1})`);
		}
		ctx.status('The unit does not answer: check the ports, the device ID and that the unit takes system exclusive (on an S-770 or S-750 System › MIDI’s System Exclusive, on an SP-700 MIDI Volume Dump’s Exclusive RX).');
		return false;
	},
};
