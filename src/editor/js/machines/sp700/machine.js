// The SP-700: the S-7xx samplers' description (families/s7/base.js) without a CRT, with its SIMM sockets.

import { S7 } from '../../families/s7/base.js';

export const machine = { ...S7, id: 'sp700', title: 'SP-700', keys: '', compact: false,
	simm: { sizes: [0, 8], socket: (i) => `SIM-8 ${i + 1}`, hint: '8 MB on the board, then the SIM-8 sockets in order; an empty socket ends the memory.' } };
