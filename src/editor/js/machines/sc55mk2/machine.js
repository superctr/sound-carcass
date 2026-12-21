// The SC-55mkII: the Sound Canvases' description (families/sc/base.js) with the SC-55s' (SC55); its map and its
// sounds' names its own (maps/sc55mk2.json, maps/names/sc55mk2.json).

import { SC, SC55 } from '../../families/sc/base.js';

export const machine = { ...SC, id: 'sc55mk2', title: 'SC-55mkII', nameFile: 'sc55mk2', ...SC55 };
