// The JV-880: its description (the machine's entry, below: its map's names, its memory, its pages, its panel strip,
// its keys and its layout options) and its ways.  Panel mode chooses patch or performance, the rhythm set is part 8's, and a part plays a
// patch by its number alone (I01-I64 the internal ones, C the card's, A and B the presets).  It has no GM mode and
// reports neither the patch mode's patch nor the performance mode's performance over MIDI: the emulator reads them
// from the firmware's RAM (direct.js, unitParam).
//
// Its banks over MIDI: bank select MSB 81 reaches the presets, any other the internal memory and the card; the
// program then chooses within them, 0-63 the internal memory's or preset A's, 64-127 the card's or preset B's.  A
// performance is chosen on the control channel the same way, sixteen to a bank (a program taken modulo 16); a rhythm
// set, one to a bank, on part 8's channel.  The bank select's LSB is ignored.

import { unitParam } from '../../direct.js';
import { rhythmPart, panelMode, chooseInMode } from '../../panelmode.js';
import { own, boards, load, empty } from '../../tables.js';
import { jv880PatchPage, jv880PerfPage, jv880RhythmPage } from './pages.js';
import { jv880 as strip } from './strip.js';

// a sound's number, 0-255, the four banks' 64 each in turn: a part's patch and the rhythm set (part 8's) from the
// performance, the patch mode's patch and the performance mode's performance where the emulator reads them
function soundNumber(ctx, kind, part) {
	if (kind === 'PERFORMANCES')
		return unitParam('performance-number');
	if (kind === 'RHYTHM SETS')
		part = ctx.map.rhythmPart;
	if (part != null)
		return ctx.store.get(ctx.map.child(ctx.map.tempPerformance(), `Performance Part (Part ${part + 1})`), 'Patch number');
	return unitParam('patch-number');
}

const half = (kind) => ({ PATCHES: 64, PERFORMANCES: 16, 'RHYTHM SETS': 1 }[kind]);

const family = {
	id: 'jv880',
	// its parts and rhythm part, Panel mode and how a sound is chosen and read (panelmode.js)
	...rhythmPart, ...panelMode, ...chooseInMode,
	wake: async () => false,
	reportsSlot: false,
	userLabel: 'INT',
	// a wave group is its type alone: the internal waves, the expansion board (named by its number), the PCM card
	boardGroup: () => 1,
	groupNumber: (type, nn) => (type === 1 ? `SR-JV80-${nn}` : ''),
	groupName: (type) => ['INT', 'EXP', 'PCM'][type] || `${type}`,
	userSel: () => (k) => [80, 0, k],
	// the card read and written like INT, by its addresses; the presets named by their map (maps/names/jv880.json)
	banks(ctx, kind, K) {
		const n = half(kind);
		return [
			{ id: 'CARD', label: 'CARD', count: n, user: true, card: true, area: (k) => ctx.map[K.card](k), sel: (k) => [80, 0, 64 + k] },
			{ id: 'PR-A', label: 'PR-A', count: n, sel: (k) => [81, 0, k] },
			{ id: 'PR-B', label: 'PR-B', count: n, sel: (k) => [81, 0, 64 + k] },
		];
	},
	currentSlot(ctx, kind, part) {
		const n = soundNumber(ctx, kind, part);
		return n != null && n < 64 ? n : null;
	},
	currentSound(ctx, kind, part, all) {
		const n = soundNumber(ctx, kind, part);
		if (n == null)
			return null;
		const bank = all.find((b) => b.id === ['USER', 'CARD', 'PR-A', 'PR-B'][n >> 6]);
		return bank ? { bank, k: n & 63 } : null;
	},
	restoreAfterScan: () => {},
};

// the JV-880: its board's waves in group 1; the board's sounds are read through its addresses, as INT's
export async function readJV880(model, cards, say = () => {}) {
	const out = empty();
	await own(model, out, say);
	await boards(model, cards, out, say, () => 1, null);
	out.curves = await load(`maps/curves_${model}.json`);
	return out;
}

// its default keys (keys.js): the lines of its section, over the keys of every model
const KEYS = `
ctrl+e = none
ctrl+g = none
plus = dial+
equals = dial+
minus = dial-
left = left
right = right
shift = tone-select
shift+1 = edit
escape = system
ctrl+u = utility
f1 = part-a
f2 = part-b
f3 = part-c
f4 = part-d
enter = part-d
`;

// The JV-880 as the editor knows it: its tabs, the names the shell reads its settings by (the system's, a performance
// part's: a level and pan, and reverb and chorus switches instead of sends), its internal memory and its card alike (a
// rhythm set without a name), its pages (pages.js, laid out by soundpages.js), its panel's compact strip
export const machine = {
	id: 'jv880', title: 'JV-880', family, keys: KEYS, strip, tables: readJV880,
	modes: ['PERFORMANCE', 'PATCH', 'RHYTHM', 'LIBRARY', 'MACHINE'],
	sounds: { PATCH: jv880PatchPage, PERFORMANCE: jv880PerfPage, RHYTHM: jv880RhythmPage },
	multis: { PERFORMANCE: 'Performance' },
	names: { soundMode: 'Panel mode', patchChannel: 'Patch receive channel', partChannel: 'MIDI channel' },
	partNames: { channel: 'MIDI channel', on: 'MIDI receive switch', Volume: 'Part level', Pan: 'Part pan' },
	kinds: {
		PATCHES: { count: 64, user: 'userPatch', common: 'Patch Common', temp: 'tempPatch', msb: 87, card: 'cardPatch' },
		PERFORMANCES: { count: 16, user: 'userPerformance', common: 'Performance Common', temp: 'tempPerformance', msb: 85, card: 'cardPerformance' },
		'RHYTHM SETS': { count: 1, user: 'userRhythm', common: null, temp: 'tempRhythm', msb: 86, card: 'cardRhythm' },
	},
	nameBytes: { PATCHES: 12, PERFORMANCES: 12, 'RHYTHM SETS': 12 },
	// a data set sent while its glass says "Now bulk sending" after an answer is held, up to two seconds
	pace: { after: 2000 },
	presets: {},
	gs: null,
	// the layout's options: the own pages' groups by how seldom the factory presets change them, the least changed last
	layout: { patch: { ranks: { voice: 1, porta: 2, bend: 3, mono: 4 } }, key: { ranks: { bend: 1, env: 2 } } },
};
