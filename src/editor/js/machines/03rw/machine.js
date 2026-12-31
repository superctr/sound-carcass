// The 03R/W: Korg's AI synthesis' description (families/korg_ai/base.js) over the pageless units' (machine_kit.js
// FX), with its number in Korg's exclusive messages; its effects the 01R/W's types with their own initial values; its
// MULTI mode a tab of its own (families/korg_ai/multi.js).

import { FX } from '../../machine_kit.js';
import { SENT, KORG } from '../../families/korg_ai/base.js';
import { korgMultiPage } from '../../families/korg_ai/multi.js';

// the computer's arrows on the keys that move the cursor in the edit pages (+1 up, -1 down, -10 left, +10 right),
// plus and minus on +1 and -1
const KEYS = 'up = plus-1\ndown = minus-1\nleft = minus-10\nright = plus-10\nplus = plus-1\nequals = plus-1\nminus = minus-1';

export const machine = { ...FX, ...SENT, ...KORG, id: '03rw', title: '03R/W', korg01: true, keys: KEYS,
	modes: ['COMBINATION', 'PROGRAM', 'MULTI', 'LIBRARY', 'MACHINE'], sounds: { ...KORG.sounds, MULTI: korgMultiPage }, dumps: 0x30, diskDumps: true, sines: false,
	memory: 'programs, combinations and settings' };
