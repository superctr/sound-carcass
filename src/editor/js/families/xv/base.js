// What the XVs' descriptions share (machines/<model>/machine.js): their family, tabs and pages, the names the shell
// reads their settings by, their USER memory, their layout options

import { xv, readXV } from './family.js';
import { patchPage, perfPage, rhythmPage } from './pages.js';

// the settings the shell reads, under the family's names
export const XV_NAMES = { soundMode: 'Sound Mode', patchChannel: 'Patch Receive Channel', partChannel: 'Receive Channel' };
// a performance part's settings that a channel message moves
export const XV_PART_NAMES = { channel: 'Receive Channel', on: 'Receive Switch', Volume: 'Part Level (CC# 7)', Pan: 'Part Pan (CC# 10)',
	Chorus: 'Part Chorus Send Level (CC# 93)', Reverb: 'Part Reverb Send Level (CC# 91)' };
// USER memory by kind: how many, where each is (the map's own accessor), its common block, its edit buffer, and the
// bank select an XV reaches it by
export const XV_KINDS = {
	PATCHES: { count: 128, user: 'userPatch', common: 'Patch Common', temp: 'tempPatch', msb: 87 },
	PERFORMANCES: { count: 64, user: 'userPerformance', common: 'Performance Common', temp: 'tempPerformance', msb: 85 },
	'RHYTHM SETS': { count: 4, user: 'userRhythm', common: 'Rhythm Common', temp: 'tempRhythm', msb: 86 },
};
// a patch's own page's groups by how seldom the XVs' factory presets change them, the least changed last
export const XV_PATCH_RANKS = { porta: 1, voice: 2, tempo: 3, mono: 4, bend: 5, offsets: 6 };
export const XV = {
	family: xv, modes: ['PERFORMANCE', 'PATCH', 'RHYTHM', 'GM', 'LIBRARY', 'MACHINE'],
	// the sound tabs' pages; GM, LIBRARY and MACHINE are every machine's
	sounds: { PATCH: patchPage, PERFORMANCE: perfPage, RHYTHM: rhythmPage },
	// the tabs that edit an area of parts, by the map's word for it
	multis: { PERFORMANCE: 'Performance' },
	names: XV_NAMES, partNames: XV_PART_NAMES, kinds: XV_KINDS,
	// a USER patch's name read: the name, and the category after it
	nameBytes: { PATCHES: 13, PERFORMANCES: 12, 'RHYTHM SETS': 12 },
	// what the editor gathers at start of its sounds and tables (tables.js), or null
	tables: readXV,
	// the GS map it answers in GS mode (maps/gs.json, shared), or null
	gs: 'gs',
	// the system controls' sources, as the map names them, and what the patch's effect is called
	systemControls: [1, 2, 3, 4].map((c) => `System Control ${c} Source`),
	fxName: 'MFX',
	// another model's Data Sets it takes, by that model's map (maps/<map>.json) and the areas of it it converts: the
	// JV-1080's temporary and user patches and rhythm sets (not its system, performances or card)
	takes: [{ map: 'jv1080', areas: /^(Temporary|User) (Patch|Rhythm) / }],
	// the layout's options: the own pages' groups by how seldom the factory presets change them, the least changed last
	layout: { patch: { ranks: XV_PATCH_RANKS }, key: { ranks: { bend: 1, voices: 2, env: 3, rx: 4, vel: 5 } } },
};
