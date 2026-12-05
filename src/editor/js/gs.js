// The GS editor: the pages over a GS map (the shared maps/gs.json the XVs answer in GS mode, or a Sound Canvas's own),
// its parts, their controllers and the system effects, and the sounds a channel plays.  The XVs' GM mode (gm.js) and
// the Sound Canvases' PATCH are both made of it; what a map does not have is left out.

import { h, section, auto, live, watchStore, band, cell, line, knob, toggle, select, choice, fader, hslider, num, activity, fxControl, dropdown, heldNote, holdHandlers, previewNote, previewPick } from './ui.js';
import { scDiagram } from './fx_diagrams.js';
import { group, range } from './pages_xv.js';
import { openPart, partsFrame, partList, midiTable, splitsTable, muteSolo, toneTable } from './parts.js';
import { mixerBox, slider } from './strips.js';
import { view } from './view.js';
import { platform } from './platform.js';
import { gmScheme, schemeSounds, schemeSound, capitalSound, soundNumber } from './banks.js';

const X = [1, 2, 3, 4, 5, 6, 7, 8, 9, 0, 10, 11, 12, 13, 14, 15];

// a GS part's parameters that a channel's messages set, by the channels' names (channels.js)
export const GS_CHANNEL = { Volume: 'Part Level (CC# 7)', Pan: 'Part Panpot (CC# 10)', Chorus: 'Chorus Send Level (CC# 93)',
	Reverb: 'Reverb Send Level (CC# 91)', Program: 'Tone Number PC Value', 'Bank MSB': 'Tone Number CC#00 Value' };

// what a part read from the unit says of its channel, kept as the channel's (nothing sent)
export function gsFollow(ctx, G, p) {
	const at = G.part(p), ch = G.store.get(at, 'Rx. Channel');
	if (ch < 16)
		for (const [name, q] of Object.entries(GS_CHANNEL))
			ctx.channels.keep(ctx.channels.at(G.group(p), ch), name, G.store.get(at, q), false);
}

// A GS map's areas as the pages reach them: the system, the patch common, each part's parameters, controllers and (on a
// Sound Canvas that has them) extension, by part from 0, sixteen a port group: group B's at the other group's address
// (50 for 40), C's and D's on their own ports (midi.js keeps a group's port above its address).  has(at, name) says
// whether the map has a parameter (a name or a pattern).
export function gsArea(map, store, midi = null) {
	const top = (name) => (map.topEntry(name) ? map.top(name) : null);
	const groups = map.groups || 1, stride = 128 ** map.addrBytes, row = 128 ** (map.addrBytes - 1);
	// an area at group g's addresses: group A's own, B's at the other group's address, C's and D's on their ports
	const atGroup = (at, g) => (at ? { ...at, base: at.base + (g === 1 && map.otherGroup ? map.otherGroup * row : g * stride) } : null);
	// part p's area named `name` (its number in the group put in), in its group; found once
	const areas = new Map();
	const inGroup = (p, name) => {
		let a = areas.get(name);
		if (!a)
			areas.set(name, a = []);
		if (a[p] === undefined) {
			const at = atGroup(top(name.replace('#', p % 16 + 1)), Math.floor(p / 16));
			a[p] = at && Object.freeze(at);
		}
		return a[p];
	};
	// a drum setup's or a User Drum Set's name and notes, by note from 0
	const notesOf = (at) => (at ? { at, name: map.child(at, 'Name'), note: (k) => map.child(at, `Note (${String(k).padStart(3, '0')})`) } : null);
	return {
		map, store, system: map.top('System'), common: map.top('Common'), parts: 16 * groups, groups, x: X,
		group: (p) => Math.floor(p / 16), atGroup,
		// a part's name: its number, or with more than one group the group's letter and its number in it (A01)
		label: (p) => (groups > 1 ? `${'ABCD'[Math.floor(p / 16)]}${String(p % 16 + 1).padStart(2, '0')}` : `${p + 1}`),
		// the groups the editor reaches: B by its address from port A, C and D where the platform reaches their ports
		reaches: (g) => g < 2 || !midi || g < midi.reach,
		// a Sound Canvas's: the system mode and each block's port, the EQ, the insertion effect
		setup: top('Setup'), eq: top('EQ'), efx: top('EFX'),
		part: (p) => inGroup(p, 'Part #'), ctrl: (p) => inGroup(p, 'Part # Controllers'),
		ext: (p) => inGroup(p, 'Part # Extension'),
		// group g's drum setup m (0 MAP1, 1 MAP2), and User Drum Set d (0 the 65th, 1 the 66th) where the map has them,
		// and how many (a machine that keeps more elsewhere, the SC-880, gives each with the store it is in: userSets)
		drum: (m, g) => notesOf(atGroup(top(`Drum Setup ${m + 1}`), g)),
		userDrum: (d) => notesOf(top(`User Drum Set (${65 + d})`)),
		userDrums: top('User Drum Set (65)') ? 2 : 0,
		// User Instrument pp (from 0) of bank b (0 variation 64, 1 variation 65), where the map has them
		userInst: (b, pp) => top(`User Instrument ${64 + b} (${String(pp + 1).padStart(3, '0')})`),
		// the User Effects' source types, a word each (the SC-88Pro's)
		userEfxTypes: top('User Effect Types'),
		has: (at, name) => !!at && (typeof name === 'string' ? map.has(at.id, name)
			: (map.block(at.id).params || []).some((q) => name.test(q.name))),
	};
}

// The GS map takes Data Sets but answers no requests (its manual lists DT1 alone for model 42H), so what the
// editor shows is what it has sent, from GS RESET's values: GS's own defaults.
export function gsDefaults(G) {
	const S = G.store;
	const fill = (at, values) => {
		const l = S.leaf(at);
		for (const [name, v] of Object.entries(values))
			if (G.map.has(at.id, name))
				S.encode(l.bytes, G.map.param(at.id, name), v);
	};
	fill(G.system, { 'Master Tune': 1024, 'Master Volume': 127, 'Master Key Shift': 64, 'Master Pan': 64 });
	const common = { 'Reverb Macro': 4, 'Reverb Character': 4, 'Reverb Level': 64, 'Reverb Time': 64, 'Chorus Macro': 2,
		'Chorus Level': 64, 'Chorus Feedback': 8, 'Chorus Delay': 80, 'Chorus Rate': 3, 'Chorus Depth': 19 };
	range(16).forEach((p) => { common[`Voice Reserve ${p + 1}`] = p === 9 ? 6 : 2; });
	fill(G.common, common);
	const block = (at) => G.map.block(at.id).params;
	range(16).forEach((p) => {
		const v = {};
		for (const q of block(G.part(p)))
			v[q.name] = /^Rx\. (?!Channel)/.test(q.name) ? 1 : /^(Tone Modify|Scale Tuning|Velocity Sens|Part Panpot|Pitch Key Shift)/.test(q.name) ? 64 : q.min;
		Object.assign(v, { 'Rx. Channel': p, 'Mono / Poly Mode': 1, 'Assign Mode': p === 9 ? 0 : 1, 'Use for Rhythm Part': p === 9 ? 1 : 0,
			'Pitch Offset Fine': 128, 'Part Level (CC# 7)': 100, 'Keyboard Range High': 127, 'CC1 Controller Number': 16,
			'CC2 Controller Number': 17, 'Reverb Send Level (CC# 91)': 40 });
		fill(G.part(p), v);
		const c = {};
		for (const q of block(G.ctrl(p)))
			c[q.name] = /(Pitch Control|TVF Cutoff Control|Amplitude Control|LFO\d Rate Control)$/.test(q.name) ? 64 : 0;
		Object.assign(c, { 'Bend Pitch Control': 66, 'Mod LFO1 Pitch Control': 10 });
		fill(G.ctrl(p), c);
	});
}

// GS's reverb and chorus macros (and the reverb's characters, named as its macros are)
const GS_REVERB = ['Room 1', 'Room 2', 'Room 3', 'Hall 1', 'Hall 2', 'Plate', 'Delay', 'Panning Delay'];
const GS_CHORUS = ['Chorus 1', 'Chorus 2', 'Chorus 3', 'Chorus 4', 'Feedback Chorus', 'Flanger', 'Short Delay', 'Short Delay (FB)'];

// General MIDI's instrument names, by program
const GM_PROGRAMS = [
	'Acoustic Grand Piano', 'Bright Acoustic Piano', 'Electric Grand Piano', 'Honky-tonk Piano', 'Electric Piano 1',
	'Electric Piano 2', 'Harpsichord', 'Clavi', 'Celesta', 'Glockenspiel', 'Music Box', 'Vibraphone', 'Marimba',
	'Xylophone', 'Tubular Bells', 'Dulcimer', 'Drawbar Organ', 'Percussive Organ', 'Rock Organ', 'Church Organ',
	'Reed Organ', 'Accordion', 'Harmonica', 'Tango Accordion', 'Acoustic Guitar (nylon)', 'Acoustic Guitar (steel)',
	'Electric Guitar (jazz)', 'Electric Guitar (clean)', 'Electric Guitar (muted)', 'Overdriven Guitar',
	'Distortion Guitar', 'Guitar Harmonics', 'Acoustic Bass', 'Electric Bass (finger)', 'Electric Bass (pick)',
	'Fretless Bass', 'Slap Bass 1', 'Slap Bass 2', 'Synth Bass 1', 'Synth Bass 2', 'Violin', 'Viola', 'Cello',
	'Contrabass', 'Tremolo Strings', 'Pizzicato Strings', 'Orchestral Harp', 'Timpani', 'String Ensemble 1',
	'String Ensemble 2', 'SynthStrings 1', 'SynthStrings 2', 'Choir Aahs', 'Voice Oohs', 'Synth Voice',
	'Orchestra Hit', 'Trumpet', 'Trombone', 'Tuba', 'Muted Trumpet', 'French Horn', 'Brass Section', 'SynthBrass 1',
	'SynthBrass 2', 'Soprano Sax', 'Alto Sax', 'Tenor Sax', 'Baritone Sax', 'Oboe', 'English Horn', 'Bassoon',
	'Clarinet', 'Piccolo', 'Flute', 'Recorder', 'Pan Flute', 'Blown Bottle', 'Shakuhachi', 'Whistle', 'Ocarina',
	'Lead 1 (square)', 'Lead 2 (sawtooth)', 'Lead 3 (calliope)', 'Lead 4 (chiff)', 'Lead 5 (charang)',
	'Lead 6 (voice)', 'Lead 7 (fifths)', 'Lead 8 (bass + lead)', 'Pad 1 (new age)', 'Pad 2 (warm)',
	'Pad 3 (polysynth)', 'Pad 4 (choir)', 'Pad 5 (bowed)', 'Pad 6 (metallic)', 'Pad 7 (halo)', 'Pad 8 (sweep)',
	'FX 1 (rain)', 'FX 2 (soundtrack)', 'FX 3 (crystal)', 'FX 4 (atmosphere)', 'FX 5 (brightness)', 'FX 6 (goblins)',
	'FX 7 (echoes)', 'FX 8 (sci-fi)', 'Sitar', 'Banjo', 'Shamisen', 'Koto', 'Kalimba', 'Bag pipe', 'Fiddle', 'Shanai',
	'Tinkle Bell', 'Agogo', 'Steel Drums', 'Woodblock', 'Taiko Drum', 'Melodic Tom', 'Synth Drum', 'Reverse Cymbal',
	'Guitar Fret Noise', 'Breath Noise', 'Seashore', 'Bird Tweet', 'Telephone Ring', 'Helicopter', 'Applause',
	'Gunshot',
];

// the names of the GM sounds by program, a rhythm part's or a tone part's: the scheme's sounds (banks.js) with no
// variation, the capital tones; else General MIDI's own names for a tone part, and none for a rhythm part
function programNames(ctx, rhythm, map = null, msb = 0) {
	// a Sound Canvas's map: the bank's names, else the capital tone's, which the unit plays for a variation it lacks
	if (map) {
		const out = new Array(128).fill(''), all = gmSounds(ctx, rhythm, map);
		for (const s of all)
			if (rhythm || s.msb === msb)
				out[s.pc] = s.name;
		for (const s of all)
			if (!rhythm && s.msb === 0 && !out[s.pc])
				out[s.pc] = s.name;
		return out;
	}
	const scheme = gmScheme(ctx), all = scheme ? schemeSounds(ctx, scheme, rhythm) : [];
	if (!all.length)
		return rhythm ? null : GM_PROGRAMS;
	const out = new Array(128).fill('');
	all.forEach((s) => { if (s.lsb === 0 && !out[s.pc]) out[s.pc] = s.name; });
	return out;
}
const isRhythm = (S, at) => S.get(at, 'Use for Rhythm Part') !== 0;

// GS's drum sets by program, the names every GS module gives them
const GS_DRUMS = { 0: 'Standard', 8: 'Room', 16: 'Power', 24: 'Electronic', 25: 'TR-808', 32: 'Jazz', 40: 'Brush', 48: 'Orchestra', 56: 'SFX' };

// The sounds a channel can choose, each { msb, lsb, pc, name }: a Sound Canvas's map's (maps/names/<model>.json, its
// LSB the map's number), the scheme's (banks.js) with their variations, else General MIDI's programs, and a drum
// channel's sets (GS's where none were read)
// (a list is sorted out of a map's thousand and more names: kept for the moment's askings, a part's name among them,
// and made again the next, since the User sets' names among them change)
let soundsKept = null;
function gmSounds(ctx, rhythm, map = null) {
	if (!soundsKept) {
		soundsKept = new Map();
		platform.timer(() => { soundsKept = null; }, 0);
	}
	const key = `${map}:${rhythm}`;
	if (!soundsKept.has(key))
		soundsKept.set(key, soundsOf(ctx, rhythm, map));
	return soundsKept.get(key);
}
function soundsOf(ctx, rhythm, map) {
	const own = map && ctx.scNames && ctx.scNames.maps[String(map)];
	if (own)
		return rhythm ? [...own.drums, ...userSets(ctx, map)].sort((a, b) => a[0] - b[0]).map(([pc, name]) => ({ msb: 0, lsb: map, pc, name }))
			: mergeTones(ownTones(own, map), userTones(ctx, map).sort(byNumber).map(([msb, pc, name]) => ({ msb, lsb: map, pc, name })));
	const scheme = gmScheme(ctx), all = scheme ? schemeSounds(ctx, scheme, rhythm) : [];
	if (all.length)
		return all.sort((a, b) => a.pc - b.pc || a.lsb - b.lsb);
	if (rhythm)
		return Object.entries(GS_DRUMS).map(([pc, name]) => ({ msb: 0, lsb: 0, pc: +pc, name }));
	return GM_PROGRAMS.map((name, pc) => ({ msb: 0, lsb: 0, pc, name }));
}

// a map's own tones in order, sorted once; the User Instruments merged in as they are named now
const byNumber = (a, b) => a[1] - b[1] || a[0] - b[0];
const tonesSorted = new WeakMap();
function ownTones(own, map) {
	if (!tonesSorted.has(own))
		tonesSorted.set(own, [...own.tones].sort(byNumber).map(([msb, pc, name]) => ({ msb, lsb: map, pc, name })));
	return tonesSorted.get(own);
}
function mergeTones(a, b) {
	const out = [];
	let i = 0, j = 0;
	while (i < a.length || j < b.length)
		out.push(j >= b.length || (i < a.length && (a[i].pc - b[j].pc || a[i].msb - b[j].msb) <= 0) ? a[i++] : b[j++]);
	return out;
}

// The User Drum Sets as drum sets 65 and on of the SC-88 map and later, by their names as the unit keeps them
function userSets(ctx, map) {
	const G = ctx.gs;
	if (!G || !G.userDrum || !G.userDrum(0) || map < 2)
		return [];
	return range(G.userDrums).map((d) => [64 + d, (G.userDrum(d).store || G.store).name(G.userDrum(d).name, 12) || `USER ${65 + d}`]);
}

// A machine's User Drum Sets kept under a map of their own (the SC-880's sixteen User Rhythm Sets, 70 0d under model
// ID 45H, of which the first two are the 21 0d sets): G's User Drum Sets made those, each with its store
export function userSetsFrom(G, user) {
	const M = user.map, top = (d) => M.top(`User Rhythm Set (${String(d + 1).padStart(2, '0')})`);
	G.userDrums = M.blocks.top.entries.filter((e) => e.block === 'sc880-rhythm').length;
	G.userDrum = (d) => (d < G.userDrums ? { at: top(d), name: M.child(top(d), 'Name'), store: user.store,
		note: (k) => M.child(top(d), `Note (${String(k).padStart(3, '0')})`) } : null);
}

// A tone of a Sound Canvas's map by its name: the bank's, else its program's capital tone's; '' for none
const tonesByNumber = new WeakMap();
export function toneName(ctx, map, msb, pc) {
	const own = ctx.scNames && ctx.scNames.maps[String(map)];
	if (!own)
		return '';
	let by = tonesByNumber.get(own);
	if (!by) {
		by = new Map();
		for (const t of own.tones)
			if (!by.has(t[0] * 128 + t[1]))
				by.set(t[0] * 128 + t[1], t);
		tonesByNumber.set(own, by);
	}
	const t = by.get(msb * 128 + pc) || by.get(pc);
	return t ? t[2] : '';
}

// the source a User Instrument plays, { map, msb, pc }, or null where it has not been read
export function userSource(G, at) {
	if (!at || !G.store.leaf(at).seen)
		return null;
	const S = G.store;
	return { map: S.get(at, 'Source Tone Map'), msb: S.get(at, 'Source Tone CC#00 Value'), pc: S.get(at, 'Source Tone PC Value') };
}
// a User Instrument's name: its source's, as the unit's display names it
export function userInstName(ctx, G, b, pp) {
	const s = userSource(G, G.userInst(b, pp));
	return (s && toneName(ctx, s.map, s.msb, s.pc)) || `USER ${64 + b}:${String(pp + 1).padStart(3, '0')}`;
}

// The User Instruments as variations 64 and 65 of the SC-88 map and later, each named as its source is
function userTones(ctx, map) {
	const G = ctx.gs;
	if (!G || !G.userInst || !G.userInst(0, 0) || map < 2)
		return [];
	return [0, 1].flatMap((b) => range(128).map((pp) => [64 + b, pp, userInstName(ctx, G, b, pp)]));
}
// what a page reads to name the User Instruments: their sources, a row a request (none where the map has none)
export function userInstReads(G) {
	if (!G.userInst || !G.userInst(0, 0))
		return [];
	const params = G.map.block(G.userInst(0, 0).id).params.filter((q) => q.name.startsWith('Source Tone'));
	return [0, 1].flatMap((b) => {
		range(128).forEach((pp) => G.store.leaf(G.userInst(b, pp)));
		return params.map((q) => ({ range: [G.userInst(b, 0).base + q.offset, 128] }));
	});
}

// a strip's kind: a tone part's TONE, a drum part's its drum map's (DRUM1, DRUM2) where its part is known
function kindOf(G, part, rhythm) {
	if (!rhythm)
		return 'TONE';
	const v = G && part != null && G.has(G.part(part), 'Use for Rhythm Part') ? G.store.get(G.part(part), 'Use for Rhythm Part') : 0;
	return v ? `DRUM${v}` : 'DRUM';
}

// A channel's selection as its strip shows it: { word, number, kit, name }, the word its kind (TONE, DRUM1; XG's
// bank), the number variation:program and the name the sound's (banks.js), else its program's capital tone's
function channelSound(ctx, G, part, rhythm, msb, lsb, pc, map = null) {
	const scheme = !map && gmScheme(ctx);
	if (!scheme)
		return { word: kindOf(G, part, rhythm), number: soundNumber(msb, lsb, pc), kit: rhythm, name: gmSoundName(ctx, rhythm, msb, lsb, pc, map) };
	const s = scheme.selection(msb, lsb, pc, rhythm), found = schemeSound(ctx, scheme, gmSounds(ctx, s.kit), s);
	return { word: scheme.word ? scheme.word(s) : kindOf(G, part, rhythm), number: scheme.number(s), kit: s.kit, name: found ? found.name : '' };
}

// what a channel plays, by its bank and program: the sound of those, else its program's capital tone
function gmSoundName(ctx, rhythm, msb, lsb, pc, map = null) {
	const all = gmSounds(ctx, rhythm, map);
	if (map) {
		const s = all.find((x) => x.pc === pc && (rhythm || x.msb === msb)) || all.find((x) => x.pc === pc && x.msb === 0);
		return s ? s.name : '';
	}
	const s = capitalSound(all, { msb, lsb, pc });
	return s ? s.name : '';
}

// The map a part's sounds come from, on a Sound Canvas with its names (ctx.scNames): the one the channel's bank LSB
// names, else the part's Tone Map Number (0 the one it was set to, Tone Map-0 Number), else the model's own (the
// last); null elsewhere
export function partMap(ctx, G, p, lsb = 0) {
	const maps = ctx.scNames && Object.keys(ctx.scNames.maps);
	if (!maps)
		return null;
	if (lsb >= 1 && lsb <= maps.length)
		return lsb;
	const ext = p != null && G ? G.ext(p) : null;
	if (G && G.has(ext, 'Tone Map Number')) {
		const v = G.store.get(ext, 'Tone Map Number');
		const m = v || (G.has(ext, 'Tone Map-0 Number') ? G.store.get(ext, 'Tone Map-0 Number') : maps.length);
		if (m >= 1 && m <= maps.length)
			return m;
	}
	return maps.length;
}

// a moment for the unit to take a sound chosen before it is heard
const SELECT_MS = 100;

// A channel's sound chosen from a list, as a performance part's is: searched by name or number, a pressed one heard
// on the channel while held, closed by a double-click or Close
let gmFilter = '';
// `o`: the GS part on the channel ({ G, part }), whose MELODIC, DRUM 1 and DRUM 2 (Use for Rhythm Part) the list then
// switches between; a title of its own.  A Sound Canvas's User Instruments (variations 64 and 65) are a tab of their own,
// USER, out of MELODIC's list.
export function gmBrowser(ctx, at, rhythm, map = null, o = {}) {
	const C = o.chooser || ctx.channels, G = o.G, part = o.part, hold = heldNote(ctx.midi);
	const partAt = G && part != null && G.has(G.part(part), 'Use for Rhythm Part') ? G.part(part) : null;
	const hasUser = !!map && userTones(ctx, map).length > 0;
	const isUser = (s) => hasUser && !rhythm && (s.msb === 64 || s.msb === 65);
	let all = gmSounds(ctx, rhythm, map);
	// the scheme the channel's bank select is read by (banks.js), none on a Sound Canvas's map
	const scheme = !map && gmScheme(ctx);
	const chosen = () => scheme.selection(C.get(at, 'Bank MSB'), C.get(at, 'Bank LSB'), C.get(at, 'Program'), rhythm);
	// a Sound Canvas's map's by the MSB; else as the scheme says, else GM2's bank MSB left out (GM2's 120 and 121 and
	// GS's 0 choose the same sound)
	const isCur = (s) => (map ? s.pc === C.get(at, 'Program') && (rhythm || s.msb === C.get(at, 'Bank MSB'))
		: scheme ? scheme.current(s, chosen())
			: s.pc === C.get(at, 'Program') && s.lsb === C.get(at, 'Bank LSB') && (rhythm || s.msb >= 120 || s.msb === C.get(at, 'Bank MSB')));
	// the USER tab shown: opened on it where the channel plays a User Instrument
	let user = hasUser && !rhythm && isUser({ msb: C.get(at, 'Bank MSB') });
	let scrolled = false;
	// the part made a tone part or a drum part (map 1 or 2): the list its sounds, the page read again when it closes
	let kindChanged = false;
	const tabs = [['MELODIC', 0, false], ...(hasUser ? [['USER', 0, true]] : []), ...(partAt ? [['DRUM 1', 1, false], ['DRUM 2', 2, false]] : [])];
	const kindOf = () => (partAt ? G.store.get(partAt, 'Use for Rhythm Part') : rhythm ? 1 : 0);
	// a scheme with banks of its own (XG's): a tab a bank, the voices' and the kits' together, opened on the channel's
	const banks = scheme && scheme.banks;
	let bank = banks ? banks.find((b) => b.msb === chosen().msb) || banks[0] : null;
	if (banks)
		all = [...gmSounds(ctx, false), ...gmSounds(ctx, true)];
	const bankTabs = () => h('div', { class: 'grid', style: { margin: '0 0 8px' } }, banks.map((b) => h('button', {
		class: bank === b ? 'on' : '', onclick: () => { bank = b; scrolled = false; d.update(); } }, b.label)));
	const kinds = () => (banks ? bankTabs() : partAt || hasUser ? h('div', { class: 'grid', style: { margin: '0 0 8px' } }, tabs.map(([label, v, u]) => h('button', {
		class: kindOf() === v && (v !== 0 || user === u) ? 'on' : '',
		onclick: () => {
			if (partAt && kindOf() !== v) {
				G.store.set(partAt, 'Use for Rhythm Part', v);
				G.store.flush();
				kindChanged = true;
			}
			rhythm = v !== 0;
			user = u;
			all = gmSounds(ctx, rhythm, map);
			scrolled = false;
			d.update();
		} }, label))) : null);
	const build = () => {
		const f = gmFilter.trim().toLowerCase();
		let marked = false;
		// USER's a bank after the other
		const shown = banks ? all.filter((s) => s.msb === bank.msb) : all.filter((s) => isUser(s) === user);
		const number = (s) => (scheme ? scheme.number(s) : soundNumber(s.msb, s.lsb, s.pc));
		const kit = banks ? bank.kit : rhythm;
		if (user)
			shown.sort((a, b) => a.msb - b.msb || a.pc - b.pc);
		const items = shown.filter((s) => !f || s.name.toLowerCase().includes(f) || String(s.pc + 1) === f
			|| number(s).replace(/:0+(?=\d)/, ':') === f.replace(/:0+(?=\d)/, ':')).map((s) => {
			const sel = isCur(s);
			marked = marked || sel;
			return h('div', { class: 'it' + (sel ? ' sel' : ''), key: `${s.msb}:${s.lsb}:${s.pc}`, reveal: sel && !scrolled,
				title: s.lsb ? `variation ${s.lsb}` : 'the capital tone',
				...holdHandlers(() => { scrolled = true; C.select(at, s.msb, s.lsb, s.pc); hold.press(() => at.port * 16 + at.ch, previewNote(kit ? 'drum' : 'tone'), SELECT_MS); d.update(); }, hold.release),
				ondblclick: () => d.close() },
			h('span', { class: 'n' }, number(s)), h('span', {}, s.name));
		});
		scrolled = scrolled || marked;
		return [h('h3', {}, o.title || `Channel ${at.ch + 1}${rhythm ? ' (drums)' : ''}`), kinds() || h('div', {}),
			h('div', { class: 'grid', style: { margin: '8px 0' } },
				h('input', { type: 'text', placeholder: 'Search name or number', value: gmFilter, spellcheck: 'false', autofocus: true,
					oninput: (e) => { gmFilter = e.value; d.update(); } })),
			h('div', { class: 'wavelist gm' }, items),
			h('div', { class: 'grid', style: { marginTop: '10px' } }, previewPick(kit ? 'drum' : 'tone'), h('span', { style: { flex: 1 } }), h('button', { class: 'on', onclick: () => d.close() }, 'Close'))];
	};
	const d = view.dialog(build, { cls: 'wide', onClose: () => { hold.stop(); if (kindChanged || o.reload) ctx.reloadSoon(300); } });
}
const channelName = (t) => (/^\d+$/.test(t) ? `Channel ${t}` : t);
const programLabel = (names) => (t, v) => `${v + 1}${names && names[v] ? ` ${names[v]}` : ''}`;

// a part's bank and program as lists, the program's by the names of what it plays (a rhythm part's its sets')
function programPick(ctx, S, at, o = {}) {
	return [select(S, at, 'Tone Number CC#00 Value', { label: o.label ? 'Bank' : '', w: 56 }),
		live(watchStore(S, at, (q) => !q || q.name === 'Use for Rhythm Part' || (o.map && q.name === 'Tone Number CC#00 Value')), () => select(S, at, 'Tone Number PC Value',
			{ label: o.label ? 'Program' : '', w: o.w || 170,
				labels: programLabel(programNames(ctx, isRhythm(S, at), o.map || null, S.get(at, 'Tone Number CC#00 Value'))) }))];
}

let macroRead = null;
export const gsPages = {
	// a strip a MIDI channel, as GM knows them: what the channels' messages set (channels.js), followed from what the
	// unit hears and sent as channel messages, which every GM mode takes; on the XV machines the GS parts on the
	// channel follow it, and EDIT opens the first
	Mixer: (ctx, G) => {
		if (G && ctx.machine.mixer === 'parts')
			return partMixer(ctx, G);
		const C = ctx.channels, st = ctx.state, g = shownGroup(ctx, G), D = G ? gsParts(ctx, G) : null;
		const strips = range(16).map((ch) => {
			const at = C.at(g, ch);
			const part = G ? range(16).map((k) => g * 16 + k).find((p) => G.store.get(G.part(p), 'Rx. Channel') === ch) : null;
			const rhythm = part != null ? isRhythm(G.store, G.part(part)) : !G && ch === 9;
			const mine = G ? part : ch, sel = mine != null && (st.gsPart || 0) === mine;
			return h('div', { class: 'strip' + (sel ? ' sel' : ''), onclick: () => { if (mine != null && !sel) { st.gsPart = mine; ctx.render(); } } },
				h('div', { class: 'head' }, `CH ${ch + 1}`),
				live(watchStore(C, at, (q) => !q || /^(Program|Bank)/.test(q.name)), () => {
					const msb = C.get(at, 'Bank MSB'), lsb = C.get(at, 'Bank LSB'), pc = C.get(at, 'Program');
					const map = partMap(ctx, G, part, lsb), s = channelSound(ctx, G, part, rhythm, msb, lsb, pc, map);
					return h('div', { class: 'pname', title: 'Click to choose what the channel plays', onclick: (e) => { e.stopPropagation(); gmBrowser(ctx, at, rhythm, map, { G, part }); } },
						h('small', { class: s.kit ? 'rhy' : '' }, `${s.word} ${s.number}`),
						s.name || '\u2014');
				}),
				h('div', { class: 'grid opt', style: { gap: '2px', justifyContent: 'center' } },
					knob(C, at, 'Chorus', { label: 'CHO', size: 11, value: false }),
					knob(C, at, 'Reverb', { label: 'REV', size: 11, value: false })),
				h('div', { class: 'opt' }, knob(C, at, 'Pan', { label: 'PAN', size: 12 })),
				h('div', { class: 'levels' }, h('div', { class: 'grow' }, h('div', { class: 'pair' },
					fader(C, at, 'Volume', { label: 'Vol', h: 80, fill: true }), fader(C, at, 'Expression', { label: 'Exp', h: 80, fill: true, color: 'green-dim' }),
					activity(C, at))),
				hslider(C, at, 'Bend', { label: '', w: 80, spring: 8192, title: `Pitch bend, channel ${ch + 1}` })),
				part != null ? muteSolo(ctx, D, part) : null, part != null ? editButtons(ctx, G, part) : null);
		});
		return [mixerBox(strips, groupArrows(ctx, G))];
	},
	Parts: (ctx, G) => partList(ctx, ctx.state.mode, gsParts(ctx, G)),
	Tone: (ctx, G) => toneTable(ctx, gsParts(ctx, G)),
	MIDI: (ctx, G) => midiTable(ctx, gsParts(ctx, G)),
	Splits: (ctx, G) => splitsTable(ctx, gsParts(ctx, G)),
	Effects: (ctx, G) => {
		const S = G.store, C = G.common, gctx = { ...ctx, map: G.map, store: S };
		const k = (n, label) => knob(S, C, n, { label });
		// a macro sets its effect's parameters on the unit: read back once it has, as the insertion effect's type is
		const laid = (S.map.block(C.id).params || []).filter((q) => q.offset >= 0x30 && q.offset <= 0x5a).map((q) => q.name);
		S.bind(C, (q) => {
			if (q && /^(Reverb|Chorus|Delay) Macro$/.test(q.name)) {
				platform.cancel(macroRead);
				macroRead = platform.timer(() => S.read(C, 0, laid), 300);
			}
		});
		return [band('REVERB',
			cell('Type', select(S, C, 'Reverb Macro', { label: 'Macro', w: 150, labels: (t, v) => GS_REVERB[v] || t }),
				select(S, C, 'Reverb Character', { label: 'Character', w: 150, labels: (t, v) => GS_REVERB[v] || t })),
			cell('Sound', k('Reverb Pre-LPF', 'Pre-LPF'), k('Reverb Time', 'TIME'), k('Reverb Delay Feedback', 'Delay FB'),
				G.has(C, 'Reverb Predelay Time') ? k('Reverb Predelay Time', 'PREDELAY') : null),
			cell('Output', k('Reverb Level', 'LEVEL'), G.has(C, 'Reverb Send Level to Chorus') ? k('Reverb Send Level to Chorus', 'TO CHORUS') : null)),
		band('CHORUS',
			cell('Type', select(S, C, 'Chorus Macro', { label: 'Macro', w: 150, labels: (t, v) => GS_CHORUS[v] || t })),
			cell('Sound', k('Chorus Pre-LPF', 'Pre-LPF'), k('Chorus Feedback', 'FEEDBACK'), k('Chorus Delay', 'DELAY'), k('Chorus Rate', 'RATE'),
				k('Chorus Depth', 'DEPTH')),
			cell('Output', k('Chorus Level', 'LEVEL'), k('Chorus Send Level to Reverb', 'TO REVERB'),
				G.has(C, 'Chorus Send Level to Delay') ? k('Chorus Send Level to Delay', 'TO DELAY') : null)),
		G.has(C, 'Delay Macro') ? band('DELAY',
			cell('Type', select(S, C, 'Delay Macro', { label: 'Macro', w: 150 })),
			cell('Time', k('Delay Time Center', 'CENTER'), k('Delay Time Ratio Left', 'LEFT %'), k('Delay Time Ratio Right', 'RIGHT %')),
			cell('Taps', k('Delay Level Center', 'CENTER'), k('Delay Level Left', 'LEFT'), k('Delay Level Right', 'RIGHT')),
			cell('Sound', k('Delay Pre-LPF', 'Pre-LPF'), k('Delay Feedback', 'FEEDBACK')),
			cell('Output', k('Delay Level', 'LEVEL'), k('Delay Sendlevel to Reverb', 'TO REVERB'))) : null,
		G.eq ? band('EQ', cell('Low', select(S, G.eq, 'EQ Low Freq', { label: 'Freq', w: 80 }), knob(S, G.eq, 'EQ Low Gain', { label: 'GAIN' })),
			cell('High', select(S, G.eq, 'EQ High Freq', { label: 'Freq', w: 80 }), knob(S, G.eq, 'EQ High Gain', { label: 'GAIN' }))) : null,
		G.efx ? efxBand(ctx, G) : null,
		G.has(C, /^Voice Reserve/) ? section('VOICE RESERVE', 'GS, a part each', group(gctx, C, /^Voice Reserve/, { strip: 'Voice Reserve ', w: 40 })) : null];
	},
};

// The port group the mixer and the parts' table show (a Sound Canvas's A to D), and the tabs that choose it; none on a
// map of one group
export function shownGroup(ctx, G) {
	const g = (G && ctx.state.gsGroup) || 0;
	return G && g < G.groups ? g : 0;
}
// the group shown changed to k: its first part chosen where the one chosen is another group's
function toGroup(ctx, G, k) {
	const st = ctx.state;
	st.gsGroup = k;
	if (G.group(st.gsPart) !== k)
		st.gsPart = k * 16;
	ctx.render(true);
}
const groupWord = (ctx) => (ctx.machine.words || {}).GROUP || 'GROUP';
// an arrow to the group d away, greyed at the end and where the platform does not reach it
function groupArrow(ctx, G, d) {
	const k = shownGroup(ctx, G) + d, can = k >= 0 && k < G.groups && G.reaches(k);
	return h('button', { class: 'scroll', disabled: !can, title: k < 0 || k >= G.groups ? '' : G.reaches(k) ? `The parts of ${groupWord(ctx).toLowerCase()} ${'ABCD'[k]}`
		: `${groupWord(ctx)} ${'ABCD'[k]} is reached on its own port, which this platform does not reach`, onclick: () => toGroup(ctx, G, k) }, d < 0 ? '◀' : '▶');
}
// the arrows either side of a mixer's strips, on a map of more than one group
const groupArrows = (ctx, G) => (!G || G.groups < 2 ? {} : { before: groupArrow(ctx, G, -1), after: groupArrow(ctx, G, 1) });
// the group shown named between its arrows, where a page shows one group's (DRUM's maps)
export function groupTabs(ctx, G) {
	if (!G || G.groups < 2)
		return null;
	return h('div', { class: 'grid groupstep' }, groupArrow(ctx, G, -1), h('b', {}, `${groupWord(ctx)} ${'ABCD'[shownGroup(ctx, G)]}`), groupArrow(ctx, G, 1));
}

// A strip a part, on a machine whose parts may share a channel (the Sound Canvases; the SC-880's patches layer theirs on
// one): its channel chosen below its sound, its sound, level, pan and sends its own, sent as its parameters; its expression,
// bend and activity its channel's
function partMixer(ctx, G) {
	const S = G.store, C = ctx.channels, st = ctx.state, g = shownGroup(ctx, G), D = gsParts(ctx, G);
	const strips = range(16).map((k) => {
		const p = g * 16 + k, at = G.part(p);
		return live(watchStore(S, at, (q) => !q || q.name === 'Rx. Channel'), () => {
			const ch = S.get(at, 'Rx. Channel'), chan = C.at(g, ch < 16 ? ch : k);
			const ours = (x) => (ch < 16 ? x : h('div', { style: { visibility: 'hidden' } }, x));
			return h('div', { class: 'strip' + (st.gsPart === p ? ' sel' : ''), onclick: () => { if (st.gsPart !== p) { st.gsPart = p; ctx.render(); } } },
				h('div', { class: 'head' }, `PART ${G.label(p)}`),
				live([watchStore(S, at, (q) => !q || /^(Tone Number|Use for Rhythm Part)/.test(q.name)), G.ext(p) ? watchStore(S, G.ext(p), (q) => !q || /^Tone Map/.test(q.name)) : null,
					watchStore(C, chan, (q) => !q || q.name === 'Bank LSB')], () => {
					const rhythm = isRhythm(S, at), msb = S.get(at, GS_CHANNEL['Bank MSB']), pc = S.get(at, GS_CHANNEL.Program);
					const map = partMap(ctx, G, p);
					return h('div', { class: 'pname', title: 'Click to choose what the part plays', onclick: (e) => { e.stopPropagation();
						gmBrowser(ctx, chan, rhythm, map, { G, part: p, title: `Part ${G.label(p)}`, chooser: partChooser(C, G, p, map) }); } },
					...(() => { const s = channelSound(ctx, G, p, rhythm, msb, partLsb(C, G, p, map), pc, map);
						return [h('small', { class: s.kit ? 'rhy' : '' }, `${s.word} ${s.number}`), s.name || '\u2014']; })());
				}),
				// the channel it receives on, below its sound as on the XVs' mixers
				select(S, at, 'Rx. Channel', { label: '', labels: (t) => (/^\d+$/.test(t) ? `Channel ${t}` : t) }),
				h('div', { class: 'grid opt', style: { gap: '2px', justifyContent: 'center' } },
					knob(S, at, GS_CHANNEL.Chorus, { label: 'CHO', size: 11, value: false }),
					knob(S, at, GS_CHANNEL.Reverb, { label: 'REV', size: 11, value: false })),
				h('div', { class: 'opt' }, knob(S, at, GS_CHANNEL.Pan, { label: 'PAN', size: 12 })),
				h('div', { class: 'levels' }, h('div', { class: 'grow' }, h('div', { class: 'pair' },
					fader(S, at, GS_CHANNEL.Volume, { label: 'Vol', h: 80, fill: true }),
					ours(fader(C, chan, 'Expression', { label: 'Exp', h: 80, fill: true, color: 'green-dim' })), ours(activity(C, chan))))),
				ours(hslider(C, chan, 'Bend', { label: '', w: 80, spring: 8192, title: `Pitch bend, channel ${chan.ch + 1}` })),
				muteSolo(ctx, D, p), editButtons(ctx, G, p));
		});
	});
	return [mixerBox(strips, groupArrows(ctx, G))];
}

// the channel a part receives on, null where it receives on none
function partChannel(C, G, p) {
	const ch = G.store.get(G.part(p), 'Rx. Channel');
	return ch < 16 ? C.at(G.group ? G.group(p) : 0, ch) : null;
}
// a part's bank select LSB, which the GS map has no parameter for: its channel's (a GM2 variation), none on a Sound
// Canvas's map, where the LSB names the map
const partLsb = (C, G, p, map) => { const chan = !map && partChannel(C, G, p); return chan ? C.get(chan, 'Bank LSB') : 0; };

// a part as the sound browser chooses for it: its tone number sent as the part's (a program change would choose for
// every part on its channel); a GM2 variation, which the part's parameters cannot name, by its channel's bank select
// and program change, which the part follows
const partChooser = (C, G, p, map) => ({
	get: (_, name) => (name === 'Bank LSB' ? partLsb(C, G, p, map) : G.store.get(G.part(p), GS_CHANNEL[name])),
	select: (_, msb, lsb, pc) => {
		const chan = !map && partChannel(C, G, p);
		if (chan && lsb && C.reaches(chan)) {
			C.select(chan, msb, lsb, pc);
			return;
		}
		if (chan)
			C.keep(chan, 'Bank LSB', 0, false);
		G.store.group(() => {
			G.store.set(G.part(p), GS_CHANNEL['Bank MSB'], msb, true, true);
			G.store.set(G.part(p), GS_CHANNEL.Program, pc, true, true);
		});
		G.store.flush();
	},
});

// a strip's EDIT, which opens its part, and its EFX beside it where the map has one
function editButtons(ctx, G, part) {
	const st = ctx.state;
	const edit = h('button', { title: `PARTS, part ${G.label(part)}’s row open`, onclick: (e) => { e.stopPropagation(); openPart(ctx, st.mode, part, 'Parts', gsParts(ctx, G)); } }, 'PART');
	const efx = efxButton(G, part);
	return h('div', { class: 'eb' }, edit, efx);
}

// The insertion effect a part goes through or around (PART EFX ASSIGN), where the map has one: on in the strip while
// it goes through
function efxButton(G, p) {
	const at = G.ext(p);
	if (!G.has(at, 'Part EFX Assign'))
		return null;
	const S = G.store;
	return live(watchStore(S, at, (q) => !q || q.name === 'Part EFX Assign'), () => {
		const on = S.get(at, 'Part EFX Assign') === 1;
		return h('button', { class: on ? 'on' : '', title: `Part ${G.label(p)} through the insertion effect`,
			onclick: (e) => { e.stopPropagation(); S.set(at, 'Part EFX Assign', on ? 0 : 1); } }, 'EFX');
	});
}

// The insertion effect: its type, chosen by name (the unit takes its MSB and LSB as one message, and sets the type's
// parameters to its defaults, which are then read back), its diagram, its parameters by name and value as the type
// has them (maps/sc_efx.json), its sends and its two control sources, each with the parameter it moves.  A type the
// file does not have shows its twenty parameters by number.
let efxRead = null;
let efxShown = null;
// a cell as wide as its controls, onto the next row whole where the line has no room for it (the widest, a rotary's
// twelve, fits a line at 1600 by 1000)
// (a key of its type's and place's own: a cell kept from another type keeps that one's width)
const whole = (c, key) => Object.assign(c, { attrs: { ...c.attrs, key, style: { flex: 'none' } } });
function efxBand(ctx, G) {
	const S = G.store, E = G.efx, k = (n, label) => knob(S, E, n, { label });
	const presets = (ctx.scEfx || {}).types || [];
	// and the User Effects (EFX type 40 pp), each as its source type once their types are read
	const T = G.userEfxTypes;
	const users = T && S.leaf(T).seen ? range(64).map((pp) => {
		const n = String(pp + 1).padStart(2, '0');
		const src = presets.find((t) => t.msb === S.get(T, `User Effect ${n} Type`) && t.lsb === S.get(T, `User Effect ${n} Type LSB`));
		return src && { ...src, msb: 0x40, lsb: pp, label: `${n}x ${src.name}` };
	}).filter(Boolean) : [];
	const types = [...presets, ...users];
	const typeOf = () => types.find((t) => t.msb === S.get(E, 'EFX Type') && t.lsb === S.get(E, 'EFX Type LSB'));
	// the list shows the presets or the User Effects, as chosen above it; until then, the set the type is one of
	const shown = T ? efxShown || (S.get(E, 'EFX Type') === 0x40 ? 'user' : 'preset') : 'preset';
	const list = shown === 'user' ? users : presets;
	const listStore = { bind: () => {}, param: () => ({ name: 'The unit\'s types or the User Effects', min: 0, max: 1, fmt: { labels: ['Preset', 'User'] } }),
		get: () => (shown === 'user' ? 1 : 0), set: (at, p, v) => { efxShown = v ? 'user' : 'preset'; ctx.render(false); } };
	const which = T ? choice(listStore, E, 'List', { cols: 2, label: 'List' }) : null;
	const choose = (t) => {
		// both bytes, even one the store holds already: the unit takes neither alone
		S.group(() => { S.set(E, 'EFX Type', t.msb, true, true); S.set(E, 'EFX Type LSB', t.lsb, true, true); });
		S.flush();
		// the type's defaults, which the unit has set, read back into the page as it stands (a reload would rebuild it
		// and take the focus from the list)
		platform.cancel(efxRead);
		efxRead = platform.timer(() => S.read(E), 300);
	};
	// the type as one list, kept as the same control while the page redraws (so the arrow keys step through it): its
	// place in the list read from and written to the type's two bytes
	// a dash first where the type is none of the list's (a preset's while the User Effects are shown)
	const off = list.includes(typeOf()) ? 0 : 1;
	const typeStore = { bind: (at, f) => S.bind(E, f), get: () => list.indexOf(typeOf()) + off, set: (at, p, v) => list[v - off] && choose(list[v - off]) };
	const typeParam = { name: 'EFX Type', min: 0, max: Math.max(list.length - 1 + off, 0), fmt: {} };
	const typeField = types.length ? h('div', { style: { display: 'flex', flexDirection: 'column', gap: '8px' } }, which,
		h('div', { class: 'ctl' }, h('label', {}, 'Type'),
			dropdown(typeStore, E, typeParam, { w: 220 }, [...(off ? ['—'] : []), ...list.map((x) => x.label || `${String(x.n).padStart(2, '0')} ${x.name}`)])))
		: h('div', { class: 'grid' }, num(S, E, 'EFX Type', { label: 'MSB', w: 48 }), num(S, E, 'EFX Type LSB', { label: 'LSB', w: 48 }));
	// what each control source moves in the type
	const moves = (c) => live(watchStore(S, E, (q) => !q || q.name.startsWith('EFX Type')), () => {
		const t = typeOf(), p = t && t.params.find((x) => x.ctrl === c);
		return h('span', { class: 'hint' }, t ? (p ? `moves ${p.name}` : 'moves nothing') : '');
	});
	const params = live(watchStore(S, E, (q) => !q || q.name.startsWith('EFX Type')), () => {
		const t = typeOf();
		// rows as a band draws its lines
		const rows = (rs) => h('div', { class: 'lines' }, rs.map((r) => h('div', { class: 'line' }, r)));
		if (!t)
			return rows([0, 10].map((a) => [cell(`${a + 1} - ${a + 10}`, range(10).map((i) => k(`EFX Parameter ${a + i + 1}`, String(a + i + 1))))]));
		// beside the diagram, as the XVs' MFX, the type's parameters in groups (efxGroups), each a cell: a long type's
		// in two lines (efxLines), a line wrapping a group whole where the band ends
		const groupCell = (g, i) => whole(cell(g.title, g.params.map(([d, label]) => fxControl(S, E, efxParam(ctx, S, E, d), label))), `${t.msb}:${t.lsb}:${i}`);
		let at = 0;
		const lines = efxLines(efxGroups(t)).map((gs) => h('div', { class: 'line' }, gs.map((g) => groupCell(g, at++))));
		return h('div', { class: 'grid', style: { alignItems: 'stretch', flexWrap: 'nowrap', gap: '0' } },
			h('div', { style: { padding: '6px 16px 4px 16px', flex: 'none', display: 'flex', alignItems: 'center', borderRight: '1px solid var(--line)' } }, scDiagram(t.n)),
			h('div', { class: 'lines', style: { flex: '1', minWidth: '0' } }, t.params.length ? lines : null));
	});
	return [band('INSERTION EFFECT',
		cell('Type', typeField),
		cell('Sends', k('EFX Send Level to Reverb', 'REVERB'), k('EFX Send Level to Chorus', 'CHORUS'), k('EFX Send Level to Delay', 'DELAY'),
			toggle(S, E, 'EFX Send EQ Switch', { label: 'EQ' })),
		cell('Control', h('div', {}, select(S, E, 'EFX Control Source 1', { label: 'Source 1', w: 120 }), moves(1)), k('EFX Control Depth 1', 'DEPTH 1'),
			h('div', {}, select(S, E, 'EFX Control Source 2', { label: 'Source 2', w: 120 }), moves(2)), k('EFX Control Depth 2', 'DEPTH 2'))),
	band(null, params)];
}

// A type's parameters in groups, from their names: the output at the end (its balance, EQ, pan and level), and before
// it each run of two or more that share their first word (a multi-effect's "OD Drive", "OD Amp", a Stereo-EQ's band),
// titled as its diagram names the block, the abbreviation written out, and each named without the word; the rest,
// each between, as groups of their own, titled by the type where it is the one.  Each [parameter, label]
const EFX_OUTPUT = new Set(['Balance', 'Low Gain', 'Hi Gain', 'Pan', 'Pan(Mono)', 'Level', 'Out', 'M/S']);
const EFX_PREFIXES = { OD: 'Overdrive', OD1: 'Overdrive 1', OD2: 'Overdrive 2', DS: 'Distortion', Cho: 'Chorus', FL: 'Flanger',
	Dly: 'Delay', EH: 'Enhancer', Cmp: 'Compressor', RT: 'Rotary', CF: 'Chorus/Flanger', PH: 'Phaser', AW: 'Auto Wah',
	TP: 'Tremolo/Pan', RM: 'Ring Modulator', PS: 'Pitch Shifter', Trem: 'Tremolo', Mod: 'Modulation', M1: 'Mid 1',
	M2: 'Mid 2' };
// the blocks a type's diagram draws where its names do not part them: (title, how many) in order
const EFX_BLOCKS = { 34: [['Lo-Fi', 3], ['Noise', 11]] };
function efxGroups(t) {
	const ps = t.params;
	let end = ps.length;
	while (end > 0 && EFX_OUTPUT.has(ps[end - 1].name))
		end--;
	const first = (d) => d.name.split(/[ .]/)[0];
	const out = [];
	if (EFX_BLOCKS[t.n]) {
		let at = 0;
		for (const [title, n] of EFX_BLOCKS[t.n]) {
			out.push({ title, params: ps.slice(at, at + n).map((d) => [d, d.name]) });
			at += n;
		}
		return [...out, { title: 'Output', params: ps.slice(at).map((d) => [d, d.name]) }];
	}
	const loose = (from, to) => (from < to ? [{ loose: true, params: ps.slice(from, to).map((d) => [d, d.name]) }] : []);
	for (let i = 0; i < end;) {
		let j = i + 1;
		while (j < end && first(ps[j]) === first(ps[i]) && ps[j].name !== first(ps[j]))
			j++;
		if (j - i >= 2 && ps[i].name !== first(ps[i])) {
			const w = first(ps[i]);
			out.push({ title: EFX_PREFIXES[w] || w, params: ps.slice(i, j).map((d) => [d, d.name.slice(w.length).replace(/^[ .]/, '')]) });
		} else {
			const last = out[out.length - 1];
			if (last && last.loose)
				last.params.push([ps[i], ps[i].name]);
			else
				out.push({ loose: true, params: [[ps[i], ps[i].name]] });
			j = i + 1;
		}
		i = j;
	}
	// the prefixes kept where they part a multi-effect's stages, a long type, or a type wholly (a Stereo-EQ's bands);
	// elsewhere the type is one group
	const multi = /^(Series|Parallel)/.test(t.group);
	const whole = out.every((g) => !g.loose);
	const groups = multi || ps.length > 14 || whole ? out : loose(0, end);
	if (groups.length === 1)
		groups[0].title = t.name;
	for (const g of groups)
		if (g.loose && !g.title)
			g.title = ' ';
	if (end < ps.length)
		groups.push({ title: 'Output', params: ps.slice(end).map((d) => [d, d.name]) });
	return groups;
}

// A type's groups in lines: one where it has up to 14 parameters (a line at 1600 by 1000 holds about that many), else
// two, parted between groups where the two come nearest in size
const EFX_LINE = 14;
function efxLines(groups) {
	const n = (gs) => gs.reduce((a, g) => a + g.params.length, 0);
	if (n(groups) <= EFX_LINE || groups.length < 2)
		return [groups];
	let best = 1;
	for (let k = 1; k < groups.length; k++)
		if (Math.max(n(groups.slice(0, k)), n(groups.slice(k))) < Math.max(n(groups.slice(0, best)), n(groups.slice(best))))
			best = k;
	return [groups.slice(0, best), groups.slice(best)];
}

// An insertion effect parameter as its type has it: the EFX block's Parameter n (40 03 03 is the first), with the
// type's name for it, its range, its default and its values' texts (a list's names, a range's numbers and unit, a pan,
// a balance, a column of the conversion table)
function efxParam(ctx, S, E, d) {
	const bp = S.param(E, `EFX Parameter ${d.addr - 2}`);
	const X = ctx.scEfx;
	let min, max, text, center, gap;
	if (d.list) {
		const names = new Map(d.list);
		min = d.list[0][0];
		max = d.list[d.list.length - 1][0];
		text = (v) => names.get(v) || String(v);
		gap = max - min + 1 > d.list.length ? (v) => !names.has(v) : undefined;
	} else {
		[min, max] = d.range;
		if (d.table) {
			const col = X.tables[String(d.table)], unit = X.units[String(d.table)];
			text = (v) => (col[v] && unit && /^[-.\d]+$/.test(col[v]) ? `${col[v]} ${unit}` : col[v] || String(v));
		} else if (d.show === 'pan') {
			center = 64;
			text = (v) => { const x = Math.max(v, 1) - 64; return x < 0 ? `L${-x}` : x > 0 ? `R${x}` : '0'; };
		} else if (d.show === 'balance') {
			center = 64;
			const [a, b] = d.sides;
			text = (v) => (v === 64 ? `${a}=${b}` : v < 64 ? `${a}>${Math.floor(v * 127 / 82)}${b}` : `${a}${Math.floor((127 - v) * 127 / 82)}<${b}`);
		} else {
			const step = d.step || 1, [a] = d.show;
			if (a < 0)
				center = min - a / step;
			text = (v) => { const x = a + (v - min) * step; return `${x > 0 && a < 0 ? '+' : ''}${x}${d.unit ? ` ${d.unit}` : ''}`; };
		}
	}
	const n = max - min + 1;
	const labels = d.list ? Array.from({ length: n }, (_, i) => text(min + i)) : null;
	return { ...bp, name: d.name, min, max, fallback: d.default, default: d.default,
		fmt: { ...bp.fmt, text, labels, center, gap, count: n } };
}

// The eight Tone Modify offsets of a part or a User Instrument, as knobs: vibrato, filter, envelope
const modifyName = (G, at, i) => (G.map.block(at.id).params.find((q) => q.name.startsWith(`Tone Modify ${i} `)) || {}).name;
function modifyCells(G, at) {
	const mk = (label, i) => knob(G.store, at, modifyName(G, at, i), { label });
	return [cell('Vibrato', mk('Rate', 1), mk('Depth', 2), mk('Delay', 8)), cell('Filter', mk('Cutoff', 3), mk('Resonance', 4)),
		cell('Envelope', mk('Attack', 5), mk('Decay', 6), mk('Release', 7))];
}
export const modifyBand = (G, at, title) => band(title, modifyCells(G, at));

// Solo, where the map has the level a part plays at while another is monitored (the Sound Canvases from the SC-88 on:
// what their Part Monitor and SOLO write): a part is soloed while some other part's level is 0 and its own is not.
// S on a part solos it alone, or with those soloed already; S on the last soloed part ends it, every part at 7FH.
const MONITOR = 'Part Monitor Level';
export const hasMonitor = (G) => !!G.ext(0) && G.has(G.ext(0), MONITOR);
// the units that answer for it (the SC-88 and SC-88Pro): elsewhere the level is as the editor last set it
export const monitorAnswers = (G) => /^SC-88(Pro|VL)?$/.test(G.map.model || '');
function soloOf(G, parts) {
	const S = G.store, level = (p) => S.get(G.ext(p), MONITOR);
	const any = () => parts.some((q) => level(q) === 0);
	return (p) => ({ on: any() && level(p) !== 0, toggle: () => S.group(() => {
		const soloed = any() ? parts.filter((q) => level(q) !== 0) : [];
		if (!soloed.includes(p))
			parts.forEach((q) => S.set(G.ext(q), MONITOR, q === p || soloed.includes(q) ? 127 : 0));
		else if (soloed.length > 1)
			S.set(G.ext(p), MONITOR, 0);
		else
			parts.forEach((q) => S.set(G.ext(q), MONITOR, 127));
	}) });
}
// a reset the unit heard: where the unit does not answer for the level, every part's is its rest again
export function monitorReset(G) {
	if (hasMonitor(G) && !monitorAnswers(G))
		for (let p = 0; p < G.parts; p++)
			G.store.local(G.ext(p), MONITOR, 127);
}

// The GS map's parts as parts.js lays them out, the same rows as a performance's: a part's channel, sound, level, pan
// and sends, its tone modify offsets as the width allows, its EFX button; an open row's tabs what it receives, its
// velocity, its tone modify, its scale, what the controllers move and its mode.  o.set and o.tops: the frame's crumb
// and tabs.
const RX = ['Note Message', 'Program Change', 'Bank Select', 'Bank Select LSB', 'Control Change', 'Pitch Bend', 'Channel Pressure',
	'Poly Pressure', 'RPN', 'NRPN', 'Modulation', 'Volume', 'Panpot', 'Expression', 'Hold-1', 'Portamento', 'Sostenuto', 'Soft'].map((n) => `Rx. ${n}`);
const RX_SHORT = { 'Note Message': 'Note', 'Program Change': 'Program', 'Bank Select': 'Bank', 'Bank Select LSB': 'Bank LSB', 'Control Change': 'CC', 'Pitch Bend': 'Bend',
	'Channel Pressure': 'Ch AT', 'Poly Pressure': 'Poly AT', Modulation: 'Mod', Expression: 'Expr', Portamento: 'Porta', Sostenuto: 'Sost' };
const rxShort = (n) => RX_SHORT[n.slice(4)] || n.slice(4);
const NOTES = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];
const SOURCES = { Mod: 'Modulation', Bend: 'Pitch bend', CAf: 'Channel aftertouch', PAf: 'Poly aftertouch', CC1: 'CC1', CC2: 'CC2' };
export function gsParts(ctx, G, o = {}) {
	const S = G.store, st = ctx.state, C = ctx.channels;
	const parts = range(G.parts).filter((p) => G.reaches(G.group(p)));
	const P0 = G.part(0), has = (n) => G.has(P0, n);
	const sound = (p) => {
		const at = G.part(p), rhythm = isRhythm(S, at);
		const map = partMap(ctx, G, p);
		return { rhythm, map, s: channelSound(ctx, G, p, rhythm, S.get(at, GS_CHANNEL['Bank MSB']), partLsb(C, G, p, map), S.get(at, GS_CHANNEL.Program), map) };
	};
	const chan = (p) => { const ch = S.get(G.part(p), 'Rx. Channel'); return C.at(G.group(p), ch < 16 ? ch : p % 16); };
	return {
		S, parts, at: (p) => G.part(p), C, chan: (p) => (S.get(G.part(p), 'Rx. Channel') < 16 ? chan(p) : null),
		// a row opened: its controllers read, where they have not been
		opened: (p) => { if (G.ctrl(p) && !S.leaf(G.ctrl(p)).seen && ctx.midi.connected()) S.read(G.ctrl(p)).then(() => ctx.render()); },
		cur: () => st.gsPart, choose: (p) => { st.gsPart = p; st.gsGroup = G.group(p); },
		info: (p) => {
			const at = G.part(p), { s } = sound(p), ch = S.text(at, 'Rx. Channel');
			return { n: G.label(p), ch: /^\d+$/.test(ch) ? `${G.groups > 1 ? 'ABCD'[G.group(p)] : 'CH '}${ch}` : ch, bank: `${s.word} ${s.number}`, name: s.name, rhythm: !!s.kit, used: /^\d+$/.test(ch) };
		},
		// a part's sound and its name follow its tone number and the map it is on
		watch: (p) => (cb) => {
			watchStore(S, G.part(p), (q) => !q || /^(Tone Number|Use for Rhythm Part|Rx\. Channel)/.test(q.name))(cb);
			if (G.ext(p))
				watchStore(S, G.ext(p), (q) => !q || /^Tone Map/.test(q.name))(cb);
			const c = partChannel(C, G, p);
			if (c)
				watchStore(C, c, (q) => !q || q.name === 'Bank LSB')(cb);
		},
		pick: (p) => { const x = sound(p); st.gsPart = p; gmBrowser(ctx, chan(p), x.rhythm, x.map, { G, part: p, title: `Part ${G.label(p)}`, chooser: partChooser(C, G, p, x.map) }); },
		// a drum part's set is edited on DRUM, where the machine has the tab
		rhythmWord: 'drum set', canEdit: (p) => !!o.drum && isRhythm(S, G.part(p)), edit: o.drum ? (p) => { st.gsPart = p; st.gsGroup = G.group(p); o.drum(p); } : null,
		set: o.set || { pos: '', name: '' }, tops: o.tops || [['Parts', 'PARTS']],
		cols: (H) => [H.pick('Rx. Channel', 'Ch', 72), H.sound,
			H.slider(GS_CHANNEL.Volume, 'Level', 120), H.slider(GS_CHANNEL.Pan, 'Pan', 100, 0, { rnd: (v) => v === 0 }),
			H.slider(GS_CHANNEL.Reverb, 'Reverb', 70), H.slider(GS_CHANNEL.Chorus, 'Chorus', 70), H.slider('Delay Send Level', 'Delay', 70),
			H.bend, H.pick('Mono / Poly Mode', 'Mode', 76), H.meter],
		extra: G.has(G.ext(0), 'Part EFX Assign') ? (p) => efxButton(G, p) : null,
		// a part muted, as the units' own MUTE keys mute one: its notes not received
		mute: has('Rx. Note Message') ? (p) => ({ on: !S.get(G.part(p), 'Rx. Note Message'), title: 'Mute (Rx. Note Message off)',
			toggle: () => S.set(G.part(p), 'Rx. Note Message', S.get(G.part(p), 'Rx. Note Message') ? 0 : 1) }) : null,
		solo: hasMonitor(G) ? soloOf(G, parts) : null,
		msWatch: (p) => [watchStore(S, G.part(p), (q) => !q || q.name === 'Rx. Note Message'),
			...(hasMonitor(G) ? parts.map((q) => watchStore(S, G.ext(q), (r) => !r || r.name === MONITOR)) : [])],
		body: (p) => {
			const at = G.part(p), gctx = { ...ctx, map: G.map, store: S };
			const tg = (n) => toggle(S, at, n, { label: rxShort(n) });
			const k = (n, label) => (G.has(at, n) ? knob(S, at, n, { label }) : null);
			return {
				MIDI: () => [line(cell('Channel', select(S, at, 'Rx. Channel', { label: 'Channel', w: 72 })), cell('Notes and programs', RX.slice(0, 4).filter((n) => G.has(at, n)).map(tg)),
					cell('Messages', RX.slice(4, 10).filter((n) => G.has(at, n)).map(tg))),
				line(cell('Controllers', RX.slice(10).filter((n) => G.has(at, n)).map(tg)))],
				VELOCITY: () => [cell('Velocity', k('Velocity Sens Depth', 'Depth'), k('Velocity Sens Offset', 'Offset'))],
				TONE: () => modifyCells(G, at),
				SCALE: () => [cell('Each note of the octave, in cents', NOTES.map((n) => knob(S, at, `Scale Tuning ${n}`, { label: n, size: 13 })))],
				CONTROL: () => (G.ctrl(p) ? Object.entries(SOURCES).map(([src, title]) => line(cell(title, group(gctx, G.ctrl(p), new RegExp(`^${src} `), { strip: `${src} `, knobs: true }).kids))) : []),
				MODE: () => [cell('Sound', programPick(ctx, S, at, { label: true, w: 200, map: partMap(ctx, G, p) })),
					cell('Voice', auto(S, at, 'Mono / Poly Mode', { label: 'Mode' }), G.has(at, 'Assign Mode') ? auto(S, at, 'Assign Mode', { label: 'Assign' }) : null,
						auto(S, at, 'Use for Rhythm Part', { label: 'Rhythm' })),
					cell('Pitch', k('Pitch Key Shift', 'Key shift'), k('Pitch Offset Fine', 'Offset')),
					cell('Controllers', num(S, at, 'CC1 Controller Number', { label: 'CC1', w: 48 }), num(S, at, 'CC2 Controller Number', { label: 'CC2', w: 48 }))],
			};
		},
		midi: [{ q: G.map.param(P0.id, 'Rx. Channel'), label: 'Channel', at: (p) => G.part(p) },
			...RX.filter(has).map((n) => ({ q: G.map.param(P0.id, n), label: rxShort(n), at: (p) => G.part(p) }))],
		tone: [['Pitch Key Shift', 'Shift'], ['Pitch Offset Fine', 'Fine'], [modifyName(G, P0, 3), 'Cutoff'], [modifyName(G, P0, 4), 'Reso'], [modifyName(G, P0, 5), 'Attack'],
			[modifyName(G, P0, 6), 'Decay'], [modifyName(G, P0, 7), 'Release'], [modifyName(G, P0, 1), 'Vib rate'], [modifyName(G, P0, 2), 'Vib depth'],
			[modifyName(G, P0, 8), 'Vib delay']],
		split: { names: { lower: 'Keyboard Range Low', upper: 'Keyboard Range High' }, color: (p) => (isRhythm(S, G.part(p)) ? 'orange' : null) },
	};
}
// The MIDI channels as parts.js lays parts out, where the unit has no GS map (a GM mode that answers nothing): a part
// a channel, its row what the channel's messages set (channels.js).  o.set and o.tops: the frame's crumb and tabs.
export function gmParts(ctx, o = {}) {
	const C = ctx.channels, st = ctx.state, at = (p) => C.at(0, p), rhythm = (p) => p === 9;
	const map = (p) => partMap(ctx, null, null, C.get(at(p), 'Bank LSB'));
	const sound = (p) => channelSound(ctx, null, null, rhythm(p), C.get(at(p), 'Bank MSB'), C.get(at(p), 'Bank LSB'), C.get(at(p), 'Program'), map(p));
	const col = (n, t, w) => ({ t, w, cell: (p) => slider(C, at(p.n), n) });
	return {
		S: C, parts: range(16), at, C, chan: at,
		cur: () => st.gsPart || 0, choose: (p) => { st.gsPart = p; },
		info: (p) => { const s = sound(p); return { n: `${p + 1}`, ch: `CH ${p + 1}`, bank: `${s.word} ${s.number}`, name: s.name, rhythm: !!s.kit, used: true }; },
		watch: (p) => watchStore(C, at(p), (q) => !q || /^(Program|Bank)/.test(q.name)),
		pick: (p) => { st.gsPart = p; gmBrowser(ctx, at(p), rhythm(p), map(p)); },
		set: o.set || { pos: '', name: '' }, tops: o.tops || [['Parts', 'PARTS']],
		cols: (H) => [H.sound, col('Volume', 'Level', 120), col('Pan', 'Pan', 100), col('Reverb', 'Reverb', 70), col('Chorus', 'Chorus', 70),
			col('Expression', 'Expr', 100), H.bend, H.meter],
	};
}
// the frame of a GS map's pages (parts.js): o.set its crumb, o.tops its tabs
export const gsFrame = (ctx, G, sub, o) => partsFrame(ctx, ctx.state.mode, sub, gsParts(ctx, G, o));
