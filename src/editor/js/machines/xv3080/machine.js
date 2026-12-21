// The XV-3080: the XVs' description (families/xv/base.js) with its keys, its strip, its presets and its layout
// options.

import { XV, XV_PATCH_RANKS } from '../../families/xv/base.js';
import { xv3080 as strip } from '../../families/xv/strip.js';

// its default keys (keys.js): the lines of its section, over the keys of every model
const KEYS = `
f1 = f1
f2 = f2
f3 = f3
f4 = f4
f5 = f5
f6 = f6
f7 = f7
f8 = f8
backspace = exit
enter = enter
shift+z = undo
ctrl+f = effects
escape = system
ctrl+u = utility
shift+u = user
shift+k = card
shift+p = preset
shift+x = exp
shift+1 = palette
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

export const machine = { ...XV, id: 'xv3080', title: 'XV-3080', keys: KEYS, strip, universalAll: true, txEditName: 'Tx Edit (SYSTEM › MIDI)',
	presets: { PATCHES: 6, 'RHYTHM SETS': 6, PERFORMANCES: 2 },
	layout: { patch: { ranks: XV_PATCH_RANKS }, key: { ranks: { voices: 1, bend: 2, env: 3, rx: 4, vel: 5 } } } };
