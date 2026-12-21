// The SD-80: the Studio Canvases' description (families/sd/base.js) with its keys, its user memory and its outputs.

import { SD } from '../../families/sd/base.js';

// its default keys (keys.js): the lines of its section, over the keys of every model
const KEYS = `
plus = dial+
equals = dial+
minus = dial-
`;

// the SD-80's user memory: 128 patches and 16 rhythm sets (LIBRARY), reached by bank select 87 and 86
export const machine = { ...SD, id: 'sd80', title: 'SD-80', keys: KEYS, modes: ['MULTITIMBRE', 'GM', 'LIBRARY', 'MACHINE'],
	kinds: { PATCHES: { count: 128, user: 'userPatch', common: 'Patch Common', temp: 'tempPatch', msb: 87 },
		'RHYTHM SETS': { count: 16, user: 'userRhythm', common: 'Rhythm Common', temp: 'tempRhythm', msb: 86 } },
	nameBytes: { PATCHES: 13, 'RHYTHM SETS': 12 },
	// OUTPUT 1 and 2 (stereo) and their four jacks, by the SD-80's own names
	outputs: { mains: ['1', '2'], singles: ['1L', '1R', '2L', '2R'], single: 'Output' } };
