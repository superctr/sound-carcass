// The SC-88: the Sound Canvases' description (families/sc/base.js); its map and its sounds' names its own
// (maps/sc88.json, maps/names/sc88.json).  No answer to the identity request; the SB-55 sits on it.

import { SC } from '../../families/sc/base.js';

export const machine = { ...SC, id: 'sc88', title: 'SC-88', nameFile: 'sc88', identity: false, universalAll: true, underBrush: true, keys: '' };
