// The JV-1080: the JV-1080's and JV-2080's description (families/jv1080/base.js) with its keys, its strip, its tables
// and its layout options.

import { JV1080 } from '../../families/jv1080/base.js';
import { readJV1080 } from '../../families/jv1080/family.js';
import { jv1080 as strip } from './strip.js';

// its default keys (keys.js): the lines of its section, over the keys of every model
const KEYS = `
ctrl+g = shift+perform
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
ctrl+f = effects
escape = system
ctrl+u = utility
ctrl+d = part-range
shift+1 = palette
shift+2 = parameter
shift+a = sound-a
shift+b = sound-b
shift+c = sound-c
shift+d = sound-d
shift+u = user-card
shift+k = user-card
shift+p = preset
shift+x = exp
`;

export const machine = { ...JV1080, id: 'jv1080', title: 'JV-1080', keys: KEYS, strip, tables: readJV1080, universalAll: true,
	layout: { patch: { ranks: { voice: 1, tempo: 2, porta: 3, mono: 4, bend: 5 } }, key: { ranks: { env: 1, bend: 2, rx: 3 } } } };
