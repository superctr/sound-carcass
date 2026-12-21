// The SC-55: the Sound Canvases' description (families/sc/base.js) with the SC-55s' (SC55); its map and its sounds'
// names its own (maps/sc55.json, maps/names/sc55.json).

import { SC, SC55 } from '../../families/sc/base.js';

export const machine = { ...SC, id: 'sc55', title: 'SC-55', nameFile: 'sc55', ...SC55 };
