// The SC-88Pro: the Sound Canvases' description (families/sc/base.js) with the SC-88Pro's (SC88PRO); its map and its
// sounds' names its own (maps/sc88pro.json, maps/names/sc88pro.json).  The SB-55 sits on it.

import { SC, SC88PRO } from '../../families/sc/base.js';

export const machine = { ...SC, id: 'sc88pro', title: 'SC-88Pro', nameFile: 'sc88pro', ...SC88PRO, underBrush: true, keys: '' };
