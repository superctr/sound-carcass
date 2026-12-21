// The VE-GS Pro: the Sound Canvases' description (families/sc/base.js) with the SC-88Pro's (SC88PRO), over its map
// and its sounds' names; headless, no panel, its editor always shown.  It builds what it sends in a ring of 256 bytes,
// and an answer that starts 5 or 8 bytes before the ring's end runs on past it, over the timers after the ring: the
// answer is cut after its header and the unit may fall silent.  The editor keeps track of the ring from the answers
// and sends the master volume's request first where an answer would leave the next one starting there (pace.ring);
// a request left unanswered all the same is asked once more (pace.retry).

import { SC, SC88PRO } from '../../families/sc/base.js';

export const machine = { ...SC, id: 'vegspro', title: 'VE-GS Pro', nameFile: 'sc88pro', ...SC88PRO, headless: true, map: 'sc88pro',
	pace: { retry: true, ring: { size: 256, cuts: [5, 8], pad: [0x40, 0x00, 0x04] } } };
