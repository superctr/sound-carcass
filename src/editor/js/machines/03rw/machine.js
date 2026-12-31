// The 03R/W: the pageless units' description (machine_kit.js FX); its panel and MACHINE, no map yet.

import { FX } from '../../machine_kit.js';

// the computer's arrows on the keys that move the cursor in the edit pages (+1 up, -1 down, -10 left, +10 right),
// plus and minus on +1 and -1
const KEYS = 'up = plus-1\ndown = minus-1\nleft = minus-10\nright = plus-10\nplus = plus-1\nequals = plus-1\nminus = minus-1';

export const machine = { ...FX, id: '03rw', title: '03R/W', keys: KEYS, sines: false, memory: 'programs, combinations and settings' };
