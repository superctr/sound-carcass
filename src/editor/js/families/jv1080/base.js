// What the JV-1080's and JV-2080's descriptions share (machines/<model>/machine.js): their family, tabs and pages,
// the names the shell reads their settings by, their USER memory

import { jv1080 as jv1080Family } from './family.js';
import { jv1080PatchPage, jv1080PerfPage, jv1080RhythmPage } from './pages.js';
import { XV_KINDS } from '../xv/base.js';

// the settings the shell reads, under the family's names
export const JV1080_NAMES = { soundMode: 'Panel mode', patchChannel: 'Patch receive channel', partChannel: 'MIDI channel' };
// a performance part's settings that a channel message moves
export const JV1080_PART_NAMES = { channel: 'MIDI channel', on: 'MIDI receive switch', Volume: 'Part level', Pan: 'Part pan',
	Chorus: 'Chorus send level', Reverb: 'Reverb send level' };

// USER memory by kind: how many, where each is (the map's own accessor), its common block, its edit buffer, and the
// bank select an XV reaches it by
export const JV1080_KINDS = {
	PATCHES: { ...XV_KINDS.PATCHES, card: 'cardPatch' },
	PERFORMANCES: { ...XV_KINDS.PERFORMANCES, count: 32, card: 'cardPerformance' },
	'RHYTHM SETS': { ...XV_KINDS['RHYTHM SETS'], count: 2, card: 'cardRhythm' },
};

export const JV1080 = {
	family: jv1080Family, modes: ['PERFORMANCE', 'PATCH', 'RHYTHM', 'GM', 'LIBRARY', 'MACHINE'],
	sounds: { PATCH: jv1080PatchPage, PERFORMANCE: jv1080PerfPage, RHYTHM: jv1080RhythmPage },
	multis: { PERFORMANCE: 'Performance' },
	names: JV1080_NAMES, partNames: JV1080_PART_NAMES, kinds: JV1080_KINDS,
	nameBytes: { PATCHES: 12, PERFORMANCES: 12, 'RHYTHM SETS': 12 },
	presets: {},
	tables: null,
	gs: null,
	systemControls: [1, 2].map((c) => `System control source ${c}`),
	fxName: 'EFX',
};
