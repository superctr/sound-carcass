// The S-750: the S-7xx samplers' description with its CRT and the S-770's media (families/s7/base.js), its keys, its
// expansion and its program ROM's kit.

import { S7_CRT, S770, steps } from '../../families/s7/base.js';

// its default keys (keys.js): the lines of its section, over the keys of every model
const KEYS = `
space = sound-play
`;

// its program ROM's Turbo Kit version
export const machine = { ...S7_CRT, ...S770, id: 's750', title: 'S-750', keys: KEYS, simm: { sizes: steps(16), socket: () => 'Expansion', hint: '2 MB on the board plus the expansion.' },
	romKits: { '1.50': 'Turbo Kit, the CPU at 16 MHz' } };
