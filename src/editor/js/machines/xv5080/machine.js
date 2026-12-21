// The XV-5080: the XVs' description (families/xv/base.js) with its keys, its strip, its presets, its SIMMs and its
// media.

import { XV } from '../../families/xv/base.js';
import { xv5080 as strip } from '../../families/xv/strip.js';

// its default keys (keys.js): the lines of its section, over the keys of every model
const KEYS = `
f1 = f1
f2 = f2
f3 = f3
f4 = f4
f5 = f5
f6 = f6
backspace = exit
shift+z = undo
ctrl+d = disk
ctrl+f = effects
escape = system
shift+u = user
shift+k = card
shift+p = preset
shift+x = exp
shift+1 = part-9
shift+2 = part-10
shift+3 = part-11
shift+4 = part-12
shift+5 = part-13
shift+6 = part-14
shift+7 = part-15
shift+8 = part-16
shift+a = part-a
shift+b = part-b
shift+c = part-c
shift+d = part-d
shift+e = part-e
shift+f = part-f
shift+g = part-g
shift+h = part-h
shift+comma = value
shift+period = patch-finder
shift+r = midi-message
shift+s = part-select
`;

// MACHINE: its SIMMs' sizes; a hard disk it formats with DISK › Format › Quick, or made formatted as FAT
export const machine = { ...XV, id: 'xv5080', title: 'XV-5080', keys: KEYS, strip,
	presets: { PATCHES: 7, 'RHYTHM SETS': 7, PERFORMANCES: 2 }, txEditName: 'MIDI Tx EditData (SYSTEM › MIDI)',
	simm: { sizes: [0, 16, 32, 64] },
	media: { disk: { format: 'DISK › Format › Quick',
		formatted: [{ label: 'FAT', word: 'fat', what: 'Formatted for DOS and Windows: FAT16 below 512 MB, FAT32 from there.', name: 11 }] } } };
