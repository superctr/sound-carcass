// The M1R: Korg's AI synthesis' description (families/korg_ai/base.js) over the pageless units' (machine_kit.js
// FX), with its number in Korg's exclusive messages.

import { FX } from '../../machine_kit.js';
import { SENT, KORG } from '../../families/korg_ai/base.js';

export const machine = { ...FX, ...SENT, ...KORG, id: 'm1r', title: 'M1R', keys: '', dumps: 0x19, sines: false, memory: 'programs, combinations, songs and settings' };
