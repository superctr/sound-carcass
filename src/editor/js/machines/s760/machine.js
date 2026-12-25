// The S-760: the S-7xx samplers' description with its CRT (families/s7/base.js), its remote over MIDI, its SIMMs,
// Controller and media.

import { S7_CRT, S7_DISKS } from '../../families/s7/base.js';
import { s760Remote } from '../../families/s7/family.js';

// its remote's keys over MIDI on MONITOR; its CRT an option board's; its samples given and taken whole by its Remote
// Mode over SCSI (SAMPLE's WAVE, families/s7/wave.js)
export const machine = { ...S7_CRT, id: 's760', title: 'S-760', keys: '', remote: s760Remote, remoteSamples: true, crtOption: 'OP-760-1',
	simm: { sizes: [0, 8, 16], hint: '2 MB on the board, unused when both SIMMs are fitted.' },
	controller: { names: ['Panel+LCD', 'Mouse+CRT', 'RC100+CRT'] },
	media: { disk: { sizes: S7_DISKS, formatted: [{ label: 'S-760', word: 's760', what: 'Formatted as the S-760 formats it, ready to save to.', name: 12 }] },
		floppy: { formatted: [{ label: 'S-760', word: 's760fd', what: 'Formatted as the S-760 formats it, ready to save to.' }] } } };
