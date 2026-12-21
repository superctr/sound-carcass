// The S-770: the S-7xx samplers' description with its CRT and the S-770's media (families/s7/base.js), its keys and
// its expansion.

import { S7_CRT, S770, steps } from '../../families/s7/base.js';

// its default keys (keys.js): the lines of its section, over the keys of every model
const KEYS = `
space = sound-play
`;

export const machine = { ...S7_CRT, ...S770, id: 's770', title: 'S-770', keys: KEYS, simm: { sizes: steps(14), socket: () => 'Expansion', hint: '2 MB on the board plus the expansion.' } };
