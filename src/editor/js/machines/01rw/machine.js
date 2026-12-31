// The 01R/W: Korg's AI synthesis' description (families/korg_ai/base.js) over the pageless units' (machine_kit.js
// FX), with its number in Korg's exclusive messages.

import { FX } from '../../machine_kit.js';
import { SENT, KORG } from '../../families/korg_ai/base.js';

// the M1R and the 01R/W: the panel, their records' tabs (KORG), LIBRARY and MACHINE.  dumps: the machine's number in
// Korg's exclusive messages, which LIBRARY sends it (dumps.js); diskDumps: a floppy's sounds are sent so too, the
// rack having no drive.  What is on its way there is lost by a restart
export const machine = { ...FX, ...SENT, ...KORG, id: '01rw', title: '01R/W', korg01: true, keys: '', dumps: 0x2b, diskDumps: true, sines: false, memory: 'programs, combinations, songs and settings' };
