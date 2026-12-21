// The SC-880: the Sound Canvases' description (families/sc/base.js) with its keys, its tabs and pages, its patches'
// and performances' banks (pages.js) and its user memories' map.

import { SC, SC_KINDS } from '../../families/sc/base.js';
import { scSoundPage, scDrumPage, scInstPage } from '../../families/sc/pages.js';
import { scUserEffects } from '../../families/sc/library.js';
import { sc880Pick, sc880Family } from './pages.js';

// its default keys (keys.js): the lines of its section, over the keys of every model
const KEYS = `
plus = dial+
equals = dial+
minus = dial-
`;

// the SC-880: the SC-88Pro's map and sounds under its own names, its patches and performances loaded by its own
// banks (LIBRARY's, picked by the mode bar's name), its user memories under model ID 45H
export const machine = { ...SC, id: 'sc880', title: 'SC-880', nameFile: 'sc88pro', keys: KEYS, modes: ['PERFORMANCE', 'PATCH', 'TONE', 'RHYTHM', 'LIBRARY', 'MACHINE'],
	sounds: { PERFORMANCE: scSoundPage('PERFORMANCE', sc880Pick.performance), PATCH: scSoundPage('PATCH', sc880Pick.patch),
		TONE: scInstPage, RHYTHM: scDrumPage },
	// LIBRARY's performances and patches, preset and user, before the setups
	kinds: { PERFORMANCES: { count: 8 }, PATCHES: { count: 128 }, ...SC_KINDS }, libraryFiles: scUserEffects,
	// its patch and performance modes, which the PATCH and PERFORMANCE tabs follow
	family: sc880Family,
	modeNames: { INSTRUMENT: 'TONE', DRUM: 'RHYTHM' },
	words: { PATCH: 'NAME', 'temporary patch': 'temporary area', 'User Instrument': 'User Tone', 'User drum set': 'User rhythm set',
		'User Drum Set': 'User Rhythm Set', 'drum map': 'rhythm setup' },
	patchBanks: { preset: 0x50, user: 0x51 }, perfBanks: { preset: 0x60, user: 0x61 },
	// its eight preset performances' names, as the unit's temporary area has each once loaded
	presetPerformances: ['Pop Set', 'Orchestra Set', 'Rock Set', 'Jazz Set', 'Hip Hop Set', 'Techno Set', 'Ethnic Set', 'SEQ Template'],
	// its user performances, patches and rhythm sets, under model ID 45H
	userMap: 'sc880u', write: null };
