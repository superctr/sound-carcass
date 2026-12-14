import { xv } from './families/xv.js';
import { jv1080 as jv1080Family } from './families/jv1080.js';
import { jv2080 as jv2080Family } from './families/jv2080.js';
import { jv880 as jv880Family } from './families/jv880.js';
import { sc } from './families/sc.js';
import { sd } from './families/sd.js';
import { fantom as fantomFamily } from './families/fantom.js';
import { xv5080, xv3080 } from './panels/xv.js';
import { jv1080 } from './panels/jv1080.js';
import { jv2080 } from './panels/jv2080.js';
import { jv880 } from './panels/jv880.js';
import { readXV, readJV1080, readJV2080, readJV880, readSD, readFantom } from './tables.js';
import { patchPage, perfPage, mtPage, rhythmPage } from './pages_xv.js';
import { jv1080PatchPage, jv1080PerfPage, jv1080RhythmPage } from './pages_jv1080.js';
import { jv880PatchPage, jv880PerfPage, jv880RhythmPage } from './pages_jv880.js';
import { scPatchPage, scSoundPage, scDrumPage, scInstPage } from './pages_sc.js';
import { sc880Pick, sc880Family } from './pages_sc880.js';
import { scUserEffects } from './library_sc.js';
import { audioPage, sdFiles } from './pages_sd.js';
import { monitorPage } from './monitor.js';
import { s7 as s7Family } from './families/s7.js';
import { s7PerfPage, s7PatchPage, s7PartialPage } from './pages_s7.js';

// The machines the editor knows, each as what sets it apart: its family, its tabs, the names the shell reads its
// settings by, its USER memory, its panel's compact strip.  What a machine takes (its sockets and cards) is the
// host's to say (MACHINE).  The shell and the pages ask the machine, never a model's
// name; a field is here when two machines differ in it.

// the settings the shell reads, under each family's names
const XV_NAMES = { soundMode: 'Sound Mode', patchChannel: 'Patch Receive Channel', partChannel: 'Receive Channel' };
const JV1080_NAMES = { soundMode: 'Panel mode', patchChannel: 'Patch receive channel', partChannel: 'MIDI channel' };
// a performance part's settings that a channel message moves
const XV_PART_NAMES = { channel: 'Receive Channel', on: 'Receive Switch', Volume: 'Part Level (CC# 7)', Pan: 'Part Pan (CC# 10)',
	Chorus: 'Part Chorus Send Level (CC# 93)', Reverb: 'Part Reverb Send Level (CC# 91)' };
const JV1080_PART_NAMES = { channel: 'MIDI channel', on: 'MIDI receive switch', Volume: 'Part level', Pan: 'Part pan',
	Chorus: 'Chorus send level', Reverb: 'Reverb send level' };

// USER memory by kind: how many, where each is (the map's own accessor), its common block, its edit buffer, and the
// bank select an XV reaches it by
const XV_KINDS = {
	PATCHES: { count: 128, user: 'userPatch', common: 'Patch Common', temp: 'tempPatch', msb: 87 },
	PERFORMANCES: { count: 64, user: 'userPerformance', common: 'Performance Common', temp: 'tempPerformance', msb: 85 },
	'RHYTHM SETS': { count: 4, user: 'userRhythm', common: 'Rhythm Common', temp: 'tempRhythm', msb: 86 },
};
// the JV-880's parts: a level and pan, and reverb and chorus switches instead of sends
const JV880_PART_NAMES = { channel: 'MIDI channel', on: 'MIDI receive switch', Volume: 'Part level', Pan: 'Part pan' };
// the JV-880's internal memory and its card alike, a rhythm set without a name
const JV880_KINDS = {
	PATCHES: { ...XV_KINDS.PATCHES, count: 64, card: 'cardPatch' },
	PERFORMANCES: { ...XV_KINDS.PERFORMANCES, count: 16, card: 'cardPerformance' },
	'RHYTHM SETS': { ...XV_KINDS['RHYTHM SETS'], count: 1, card: 'cardRhythm', common: null },
};
const JV1080_KINDS = {
	PATCHES: { ...XV_KINDS.PATCHES },
	PERFORMANCES: { ...XV_KINDS.PERFORMANCES, count: 32 },
	'RHYTHM SETS': { ...XV_KINDS['RHYTHM SETS'], count: 2 },
};

const XV = {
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
	// an effect's type set by a data set keeps the parameters the type before had (the panel sets the new type's)
	fxTypeKeeps: true,
	// another model's Data Sets it takes, by that model's map (maps/<map>.json) and the areas of it it converts: the
	// JV-1080's temporary and user patches and rhythm sets (not its system, performances or card)
	takes: [{ map: 'jv1080', areas: /^(Temporary|User) (Patch|Rhythm) / }],
};
const JV1080 = {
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

// The Sound Canvases: their own GS maps (maps/sc*.json), the temporary patch on PATCH; their full panels drawn, and no
// compact strip yet (compact false); a headless one has no panel, and its editor is always shown.  LIBRARY's kinds
// (library_sc.js): the setups, which no memory of theirs keeps, the maps' instruments and drum sets with the user ones
const SC_KINDS = { SETUPS: { count: 0 }, INSTRUMENTS: { count: 0, home: 'INST' }, 'DRUM SETS': { count: 0, home: 'DRUM' } };
const SC = { family: sc, modes: ['PATCH', 'INSTRUMENT', 'DRUM', 'LIBRARY', 'MACHINE'],
	sounds: { PATCH: scPatchPage, INSTRUMENT: scInstPage, DRUM: scDrumPage }, compact: false, strip: null, tables: null, kinds: SC_KINDS,
	// the map is a GS map: the GS editor works on it directly
	gs: 'self', systemControls: [], system: false,
	// a request answered only as far as the next gap in the map (the SC-55s: one parameter a request)
	reads: 'stretch',
	// its battery memory in words (MACHINE), and no MAME order of it offered
	memory: 'settings', mameNvram: false,
	// a mixer strip a part: parts may share a channel (the SC-880's patches layer theirs on one)
	mixer: 'parts' };
// the SC-55s: no User Instruments; a request answered a parameter at a time; no answer to the identity request (the
// mkII shows Address Error for it)
const SC55 = { reads: 'param', modes: ['PATCH', 'DRUM', 'LIBRARY', 'MACHINE'], identity: false, universalAll: true };
// the SC-88Pro's: its preset and user patches, its User Effects on a page of LIBRARY's own
const SC88PRO = { kinds: { SETUPS: SC_KINDS.SETUPS, PATCHES: { count: 16 }, INSTRUMENTS: SC_KINDS.INSTRUMENTS, 'DRUM SETS': SC_KINDS['DRUM SETS'] },
	libraryFiles: scUserEffects };
// each with its map (the SC-88VL takes the SC-88's, the VE-GS Pro the SC-88Pro's) and the file of what it calls its
// sounds (maps/names/<id>.json; the VE-GS Pro the SC-88Pro's)
const SOUND_CANVASES = Object.fromEntries([
	['sc55', 'SC-55', SC55], ['sc55mk2', 'SC-55mkII', SC55],
	['sc88', 'SC-88', { identity: false, universalAll: true }], ['sc88vl', 'SC-88VL', { map: 'sc88' }], ['sc88pro', 'SC-88Pro', SC88PRO],
	['vegspro', 'VE-GS Pro', { ...SC88PRO, headless: true, map: 'sc88pro', nameFile: 'sc88pro' }],
	// the SC-880: the SC-88Pro's map and sounds under its own names, its patches and performances loaded by its own
	// banks (LIBRARY's, picked by the mode bar's name), its user memories under model ID 45H (docs/editor/machines.md)
	['sc880', 'SC-880', { nameFile: 'sc88pro', modes: ['PERFORMANCE', 'PATCH', 'TONE', 'RHYTHM', 'LIBRARY', 'MACHINE'],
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
		userMap: 'sc880u' }],
	['sc8820', 'SC-8820'], ['sc8850', 'SC-8850'],
].map(([id, title, more]) => [id, { ...SC, id, title, nameFile: id, ...more }]));

// the Studio Canvases: their one multitimbre (NATIVE, the unit's native mode), its parts' patches and rhythm sets
// edited on its PART pages; their own map (maps/sd80.json, sd90.json); their full panels drawn and no compact strip
// yet; their settings are in their flash
const SD = { family: sd, modes: ['MULTITIMBRE', 'GM', 'MACHINE'], modeNames: { MULTITIMBRE: 'NATIVE' }, sounds: { MULTITIMBRE: mtPage },
	multis: { MULTITIMBRE: 'Multitimbre' },
	names: {}, partNames: XV_PART_NAMES,
	// GM2, GS and XG modes on the GM tab, its GS pages over the GS map (maps/gs.json, shared), which the unit takes
	// but answers no requests of: two groups of 16 parts, port B's reached on its own port at port A's addresses
	// its effect tables the XV-5080's, with GM2's chorus and reverb (tables.js readSD)
	compact: false, strip: null, tables: readSD, gs: 'gs', gsGroups: 2, systemControls: [1, 2, 3, 4].map((c) => `System Control ${c} Source`),
	// the kinds a part plays, without a user memory (the SD-80 has one)
	kinds: { PATCHES: { count: 0, common: 'Patch Common', temp: 'tempPatch' }, 'RHYTHM SETS': { count: 0, common: 'Rhythm Common', temp: 'tempRhythm' } },
	nameBytes: { PATCHES: 12, 'RHYTHM SETS': 12 },
	// LIBRARY's FILES: the multitimbre, a part and the audio to and from .syx files
	libraryFiles: sdFiles,
	fxName: 'MFX', mfxNumbered: true, system: false, memory: 'settings', mameNvram: false,
	// its GS groups are its MIDI ports (PART A and B)
	words: { GROUP: 'PORT', romNames: 'Names as the unit gives them, kept in the editor’s names file (maps/names).',
		favorites: 'The editor’s own favorites, kept by the editor: a star on any list adds or removes one. The unit has no favorite list of its own.',
		'The part’s own copy of its patch or rhythm set; WRITE keeps the edit in a USER slot (PERFORM + SHIFT on the unit).': 'The part’s own copy of its patch or rhythm set.' } };

// The S-7xx samplers: the volume's records by their numbers (pages_s7.js), MACHINE, LIBRARY's MEDIA pages where the host
// has its library, and MONITOR where the machine has a CRT (the SP-700 has none); the
// full panel, and in place of a compact strip the CRT beside the RC-100 (crt: panel.js); their memory the EEPROM's settings;
// device ID 1 as they leave the factory, since they do not answer the identity request; a record's answer in messages of
// 256 bytes some 150 ms apart
const S7_SOUNDS = { PERFORMANCE: s7PerfPage, PATCH: s7PatchPage, PARTIAL: s7PartialPage };
const S7_MODES = ['PERFORMANCE', 'PATCH', 'PARTIAL', 'LIBRARY', 'MACHINE'];
const S7 = { family: s7Family, modes: S7_MODES, sounds: S7_SOUNDS, strip: null, tables: null, gs: null, system: false, device: 0,
	systemControls: [], names: {}, memory: 'settings', mameNvram: false, gap: 400 };
const S7_CRT = { ...S7, crt: true, modes: ['MONITOR', ...S7_MODES], sounds: { MONITOR: monitorPage, ...S7_SOUNDS } };

export const MACHINES = {
	xv5080: { ...XV, id: 'xv5080', title: 'XV-5080', strip: xv5080,
		presets: { PATCHES: 7, 'RHYTHM SETS': 7, PERFORMANCES: 2 } },
	xv3080: { ...XV, id: 'xv3080', title: 'XV-3080', strip: xv3080, universalAll: true,
		presets: { PATCHES: 6, 'RHYTHM SETS': 6, PERFORMANCES: 2 } },
	jv1080: { ...JV1080, id: 'jv1080', title: 'JV-1080', strip: jv1080, tables: readJV1080, universalAll: true },
	// the JV-2080: the JV-1080's pages over its own map (more at each block's end: three EFX in a performance, a part's
	// EFX select, a patch's category and clock source), five preset groups and eight sockets (families/jv2080.js); its
	// presets' categories in the library's finder
	jv2080: { ...JV1080, id: 'jv2080', title: 'JV-2080', strip: jv2080, family: jv2080Family, tables: readJV2080,
		kinds: { ...JV1080_KINDS }, systemControls: [1, 2].map((c) => `System control source ${c}`),
		// a name read takes a patch's whole common: its category is at the end of it
		nameBytes: { PATCHES: 74, PERFORMANCES: 12, 'RHYTHM SETS': 12 } },
	// the JV-880: its own pages (pages_jv880.js) over the JV-1080's layout
	jv880: { ...JV1080, id: 'jv880', title: 'JV-880', strip: jv880, family: jv880Family,
		sounds: { PATCH: jv880PatchPage, PERFORMANCE: jv880PerfPage, RHYTHM: jv880RhythmPage }, modes: ['PERFORMANCE', 'PATCH', 'RHYTHM', 'LIBRARY', 'MACHINE'],
		partNames: JV880_PART_NAMES, kinds: JV880_KINDS, tables: readJV880 },
	...SOUND_CANVASES,
	// the SD-80's user memory: 128 patches and 16 rhythm sets (LIBRARY), reached by bank select 87 and 86
	sd80: { ...SD, id: 'sd80', title: 'SD-80', modes: ['MULTITIMBRE', 'GM', 'LIBRARY', 'MACHINE'],
		kinds: { PATCHES: { count: 128, user: 'userPatch', common: 'Patch Common', temp: 'tempPatch', msb: 87 },
			'RHYTHM SETS': { count: 16, user: 'userRhythm', common: 'Rhythm Common', temp: 'tempRhythm', msb: 86 } },
		nameBytes: { PATCHES: 13, 'RHYTHM SETS': 12 },
		// OUTPUT 1 and 2 (stereo) and their four jacks, by the SD-80's own names
		outputs: { mains: ['1', '2'], singles: ['1L', '1R', '2L', '2R'], single: 'Output' } },
	// the SD-90's audio mixer and AFX (AUDIO; its effects' parameters maps/sd90_afx.json)
	sd90: { ...SD, id: 'sd90', title: 'SD-90', modes: ['MULTITIMBRE', 'GM', 'AUDIO', 'LIBRARY', 'MACHINE'], sounds: { ...SD.sounds, AUDIO: audioPage }, afx: 'sd90_afx' },
	// the Fantom: the XV's patch mode, performance and rhythm sets, and a multitimbre beside the performance
	// (MULTITIMBRE); its presets named from maps/names/fantom.json, its effects from maps/fx_fantom.json.  Its
	// keyboard is a MIDI port of its own (KEYBOARD, port 1), E1 to G7, which the editor's keyboard plays with the
	// bender, modulation and hold
	// (its GM modes are the multitimbre's: no GM tab)
	fantom: { ...XV, family: fantomFamily, id: 'fantom', title: 'Fantom', modes: ['PERFORMANCE', 'MULTITIMBRE', 'PATCH', 'RHYTHM', 'LIBRARY', 'MACHINE'],
		sounds: { ...XV.sounds, MULTITIMBRE: mtPage }, multis: { PERFORMANCE: 'Performance', MULTITIMBRE: 'Multitimbre' },
		kinds: { PATCHES: { ...XV_KINDS.PATCHES }, PERFORMANCES: { ...XV_KINDS.PERFORMANCES },
			MULTITIMBRES: { count: 16, user: 'userMultitimbre', common: 'Multitimbre Common', temp: 'tempMultitimbre', msb: 85 },
			'RHYTHM SETS': { ...XV_KINDS['RHYTHM SETS'], count: 16 } },
		nameBytes: { PATCHES: 13, PERFORMANCES: 12, MULTITIMBRES: 12, 'RHYTHM SETS': 12 },
		compact: false, strip: null, tables: readFantom, mfxNumbered: true, memory: 'USER patches, performances, multitimbres and rhythm sets', mameNvram: false,
		keyboard: { port: 1, lo: 28, hi: 103 } },
	sp700: { ...S7, id: 'sp700', title: 'SP-700', compact: false },
	s760: { ...S7_CRT, id: 's760', title: 'S-760' },
	s770: { ...S7_CRT, id: 's770', title: 'S-770' },
	s750: { ...S7_CRT, id: 's750', title: 'S-750' },
};

// a machine's description
export const machineOf = (id) => MACHINES[id] || null;
