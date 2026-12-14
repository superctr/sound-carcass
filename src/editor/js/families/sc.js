// The Sound Canvases' ways: no sound modes to switch between, one temporary patch (the GS map itself, model ID 42H),
// which the unit answers requests for in every mode.  Its parts' sounds are chosen by their own parameters (a program
// change on a channel chooses for every part on it); the library's kinds and banks are library_sc.js's.

import { scWays, scLibrary } from '../library_sc.js';

export const sc = {
	id: 'sc',
	// no sound mode: the tabs do not change what the unit plays
	soundMode: null,
	async wake() { return false; },
	select: () => false,
	tabFor: () => 'PATCH',
	rhythmPart: () => null,
	playsRhythm: () => false,
	reportsSlot: false,
	// the block read to see the unit answer, and what of it: the system's master settings (its MODE SET is received
	// only)
	sys: (map) => map.top('System'),
	sysParams: ['Master Tune', 'Master Volume', 'Master Key Shift', 'Master Pan'],
	// the ports chosen: the unit asked until it answers, then the page read
	async connect(ctx) {
		const { store, sys } = ctx;
		for (let k = 0; k < 20; k++) {
			if (await store.read(sys, null, ['Master Volume']))
				return true;
			ctx.status(`Waiting for the unit to answer… (${k + 1})`);
		}
		ctx.status('The unit does not answer: check the ports and the device ID.');
		return false;
	},
	// the library: its kinds' banks, what a part plays and how it is chosen, its own tools and files
	...scWays,
	library: scLibrary,
};
