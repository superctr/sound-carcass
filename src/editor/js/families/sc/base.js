// What the Sound Canvases' descriptions share (machines/<model>/machine.js): their family, tabs and pages, their
// LIBRARY's kinds, their WRITE…

import { sc } from './family.js';
import { scPatchPage, scDrumPage, scInstPage } from './pages.js';
import { scSaves, scUserEffects } from './library.js';

// The Sound Canvases: their own GS maps (maps/sc*.json), the temporary patch on PATCH; their full panels drawn, and no
// compact strip yet (compact false); a headless one has no panel, and its editor is always shown.  LIBRARY's kinds
// (library.js): the setups, which no memory of theirs keeps, the maps' instruments and drum sets with the user ones
export const SC_KINDS = { SETUPS: { count: 0 }, INSTRUMENTS: { count: 0, home: 'INST' }, 'DRUM SETS': { count: 0, home: 'DRUM' } };
export const SC = { family: sc, modes: ['PATCH', 'INSTRUMENT', 'DRUM', 'LIBRARY', 'MACHINE'],
	sounds: { PATCH: scPatchPage, INSTRUMENT: scInstPage, DRUM: scDrumPage }, compact: false, strip: null, tables: null, kinds: SC_KINDS,
	// the map is a GS map: the GS editor works on it directly
	gs: 'self', systemControls: [], system: false,
	// a request answered only as far as the next gap in the map (the SC-55s: one parameter a request)
	runs: 'stretch',
	// its battery memory in words (MACHINE), and no MAME order of it offered
	memory: 'settings', mameNvram: false,
	// a mixer strip a part: parts may share a channel (the SC-880's patches layer theirs on one)
	mixer: 'parts',
	// WRITE… saves as a file what it plays and keeps (no memory of a setup to write into)
	write: { title: 'Save the setup, a part or what the unit keeps as a file, chosen in a list', target: 'file', of: (ctx) => ({ kinds: scSaves(ctx) }) } };
// the SC-55s: the SB-55 sits on them (underBrush, as on the SC-88, SC-88VL and SC-88Pro); no User Instruments; a
// request answered a parameter at a time; no answer to the identity request (the mkII shows Address Error for it)
export const SC55 = { underBrush: true, keys: '', runs: 'param', modes: ['PATCH', 'DRUM', 'LIBRARY', 'MACHINE'], identity: false, universalAll: true };
// the SC-88Pro's: its preset and user patches, its User Effects on a page of LIBRARY's own
export const SC88PRO = { kinds: { SETUPS: SC_KINDS.SETUPS, PATCHES: { count: 16 }, INSTRUMENTS: SC_KINDS.INSTRUMENTS, 'DRUM SETS': SC_KINDS['DRUM SETS'] },
	libraryFiles: scUserEffects };
