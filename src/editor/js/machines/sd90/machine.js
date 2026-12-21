// The SD-90: the Studio Canvases' description (families/sd/base.js) with its audio mixer and AFX (AUDIO) and the CD
// player wired to its digital input.

import { SD } from '../../families/sd/base.js';
import { audioPage } from '../../families/sd/pages.js';

// the SD-90's audio mixer and AFX (AUDIO; its effects' parameters maps/sd90_afx.json)
// a CD player wired to its digital input (cdPlayer)
export const machine = { ...SD, id: 'sd90', title: 'SD-90', keys: '', cdPlayer: true, modes: ['MULTITIMBRE', 'GM', 'AUDIO', 'LIBRARY', 'MACHINE'], sounds: { ...SD.sounds, AUDIO: audioPage }, afx: 'sd90_afx' };
