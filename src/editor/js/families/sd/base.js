// What the Studio Canvases' descriptions share (machines/<model>/machine.js): their family, tabs and pages, their
// kinds, their LIBRARY's files and WRITE…, their words

import { sd, readSD } from './family.js';
import { sdFiles, sdSaves } from './pages.js';
import { mtPage } from '../xv/pages.js';
import { XV_PART_NAMES } from '../xv/base.js';

// the Studio Canvases: their one multitimbre (NATIVE, the unit's native mode), its parts' patches and rhythm sets
// edited on its PART pages; their own map (maps/sd80.json, sd90.json); their full panels drawn and no compact strip
// yet; their settings are in their flash
export const SD = { family: sd, modes: ['MULTITIMBRE', 'GM', 'MACHINE'], modeNames: { MULTITIMBRE: 'NATIVE' }, sounds: { MULTITIMBRE: mtPage },
	multis: { MULTITIMBRE: 'Multitimbre' },
	names: {}, partNames: XV_PART_NAMES,
	// GM2, GS and XG modes on the GM tab, its GS pages over the GS map (maps/gs.json, shared), which the unit takes
	// but answers no requests of: two groups of 16 parts, port B's reached on its own port at port A's addresses
	// its effect tables the XV-5080's, with GM2's chorus and reverb (family.js readSD)
	compact: false, strip: null, tables: readSD, gs: 'gs', gsGroups: 2, systemControls: [1, 2, 3, 4].map((c) => `System Control ${c} Source`),
	// the kinds a part plays, without a user memory (the SD-80 has one)
	kinds: { PATCHES: { count: 0, common: 'Patch Common', temp: 'tempPatch' }, 'RHYTHM SETS': { count: 0, common: 'Rhythm Common', temp: 'tempRhythm' } },
	nameBytes: { PATCHES: 12, 'RHYTHM SETS': 12 },
	// LIBRARY's FILES: the multitimbre, a part and the audio to and from .syx files; WRITE… saves them as files too
	libraryFiles: sdFiles, write: { title: 'Save the multitimbre, a part or what the unit keeps as a file, chosen in a list', target: 'file', of: (ctx) => ({ kinds: sdSaves(ctx) }) },
	fxName: 'MFX', mfxNumbered: true, system: false, memory: 'settings', mameNvram: false, txEditName: 'Control Output (SYSTEM)',
	// the layout's options: the own pages' groups by how seldom the factory presets change them, the least changed last
	layout: { patch: { ranks: { vibrato: 1, tempo: 2, voice: 3, vibDelay: 4, vibDepth: 5, porta: 6, mono: 7, bend: 8, offsets: 9 } }, key: { ranks: { bend: 1, voices: 2, env: 3, rx: 4, vel: 5 } } },
	// its GS groups are its MIDI ports (PART A and B)
	words: { GROUP: 'PORT', romNames: 'Names as the unit gives them, kept in the editor’s names file (maps/names).',
		favorites: 'The editor’s own favorites, kept by the editor: a star on any list adds or removes one. The unit has no favorite list of its own.',
		'The part’s own copy of its patch or rhythm set; WRITE keeps the edit in a USER slot (PERFORM + SHIFT on the unit).': 'The part’s own copy of its patch or rhythm set.' } };
