// The GS editor: the pages over a GS map (the shared maps/gs.json the XVs answer in GS mode, or a Sound Canvas's own),
// its parts, their controllers and the system effects, and the sounds a channel plays.  The XVs' GM mode (gm.js) and
// the Sound Canvases' PATCH are both made of it; what a map does not have is left out.

import { h, live, watchStore, cell, knob, toggle, select, fader, hslider, num, activity } from './ui.js';
import { range } from './pagekit.js';
import { openPart, partsFrame, partList, midiTable, splitsTable, muteSolo, toneTable, partBoxes } from './parts.js';
import { kit } from './tonekit.js';
import { mixerBox, slider, partRows } from './strips.js';
import { scEffectsPage } from './fx_sc.js';
import { platform } from './platform.js';
import { gmScheme, schemeSounds, schemeSound, capitalSound, soundNumber, gmGroups } from './banks.js';
import { soundPicker } from './soundbrowser.js';
import { isKit } from './library.js';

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
export const GS_REVERB = ['Room 1', 'Room 2', 'Room 3', 'Hall 1', 'Hall 2', 'Plate', 'Delay', 'Panning Delay'];
export const GS_CHORUS = ['Chorus 1', 'Chorus 2', 'Chorus 3', 'Chorus 4', 'Feedback Chorus', 'Flanger', 'Short Delay', 'Short Delay (FB)'];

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
	const own = map && ctx.nameFile && ctx.nameFile.maps[String(map)];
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
	const own = ctx.nameFile && ctx.nameFile.maps[String(map)];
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

// The map a part's sounds come from, on a Sound Canvas with its names (ctx.nameFile): the one the channel's bank LSB
// names, else the part's Tone Map Number (0 the one it was set to, Tone Map-0 Number), else the model's own (the
// last); null elsewhere
export function partMap(ctx, G, p, lsb = 0) {
	const maps = ctx.nameFile && Object.keys(ctx.nameFile.maps);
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

// A part's drum map (Use for Rhythm Part 1 or 2) as last seen, by part, so that a drum part made a tone part and
// back plays the map it did (DRUM 1 where none was seen)
const drumMaps = new WeakMap();
export function rhythmOf(G, p) {
	const v = G.store.get(G.part(p), 'Use for Rhythm Part');
	if (v) {
		if (!drumMaps.has(G))
			drumMaps.set(G, new Map());
		drumMaps.get(G).set(p, v);
	}
	return v;
}
export const drumMapOf = (G, p) => (drumMaps.get(G) && drumMaps.get(G).get(p)) || 1;
// A part's sound as it is now (drum map, bank, program, Tone Map Number), and what puts exactly that back: the drum
// switch first, the sound a moment after it where the switch changed (the unit takes the switch's own sound with it)
const SOUND_OF = ['Use for Rhythm Part', 'Tone Number CC#00 Value', 'Tone Number PC Value'];
export function keepPart(ctx, G, p) {
	const S = G.store, at = G.part(p), ext = G.ext(p), map = G.has(ext, 'Tone Map Number') ? S.get(ext, 'Tone Map Number') : null;
	const was = SOUND_OF.map((n) => S.get(at, n));
	rhythmOf(G, p);
	return () => {
		const tone = () => {
			S.group(() => {
				if (map != null)
					S.set(ext, 'Tone Map Number', map, true, true);
				S.set(at, SOUND_OF[1], was[1], true, true);
				S.set(at, SOUND_OF[2], was[2], true, true);
			});
			S.flush();
		};
		if (S.get(at, SOUND_OF[0]) !== was[0]) {
			S.set(at, SOUND_OF[0], was[0], true, true);
			S.flush();
			platform.timer(tone, 150);
		} else
			tone();
	};
}

// What a channel or a part plays, chosen in the sound browser (soundbrowser.js): o.at its channel, o.G and o.part the GS
// part on it (whose Use for Rhythm Part a drum set chosen sets, DRUM MAP 1 or 2 in the head), o.map a Sound Canvas's
// map (the machine's own INSTRUMENTS and DRUM SETS then, chosen by the part's parameters), o.rhythm a drum channel's,
// o.title, o.chooser what reads and sets the channel's selection (partChooser: a GS part's), o.reload the page read
// again as it closes.  Elsewhere the sounds of the GM mode's scheme (banks.js), else General MIDI's programs and GS's
// drum sets, a bank each, the instruments by their GM groups.
export function pickSound(ctx, o) {
	const at = o.at, G = o.G, part = o.part;
	const partAt = G && part != null && G.has(G.part(part), 'Use for Rhythm Part') ? G.part(part) : null;
	const hearOn = () => at.port * 16 + at.ch;
	let changed = false;
	// a drum part's map, as the units' own DRUM 1 and DRUM 2: set as it is pressed
	const head = (kind, update) => (partAt && isKit(kind) ? h('div', { class: 'chips' }, [1, 2].map((v) => h('button', {
		class: G.store.get(partAt, 'Use for Rhythm Part') === v ? 'on' : '', title: `The part plays drum map ${v}`,
		onclick: () => { G.store.set(partAt, 'Use for Rhythm Part', v); G.store.flush(); changed = true; update(); } }, `DRUM ${v}`))) : null);
	const closed = () => { if (changed || o.reload) ctx.reloadSoon(300); };
	if (o.map != null && (ctx.machine.kinds || {}).INSTRUMENTS) {
		if (part != null)
			ctx.state.gsPart = part;
		return soundPicker(ctx, part, null, { title: o.title, channel: hearOn, head, closed, noFiles: true });
	}
	// (Put back: the channel's selection as it was, and the part's drum switch)
	const C = o.chooser || ctx.channels, sel = ['Bank MSB', 'Bank LSB', 'Program'].map((n) => C.get(at, n)), was = partAt ? rhythmOf(G, part) : null;
	const restore = () => () => {
		if (partAt && G.store.get(partAt, 'Use for Rhythm Part') !== was) {
			G.store.set(partAt, 'Use for Rhythm Part', was);
			G.store.flush();
			platform.timer(() => C.select(at, ...sel), 150);
		} else
			C.select(at, ...sel);
	};
	return soundPicker(ctx, part, null, { title: o.title || `Channel ${at.ch + 1}`, channel: hearOn, head, closed, restore,
		catalog: gmCatalog(ctx, o, partAt, () => { changed = true; }) });
}

// the GM mode's sounds as the browser's sources (pickSound): a bank of each kind, XG's banks each its own
function gmCatalog(ctx, o, partAt, changed) {
	const C = o.chooser || ctx.channels, at = o.at, G = o.G, scheme = gmScheme(ctx);
	const bank = (id, label, list, kit) => ({ id, label, count: list.length, list, kit, names: () => list.map((s) => s.name),
		sel: (k) => [list[k].msb, list[k].lsb, list[k].pc], tag: (k) => (scheme ? scheme.number(list[k]) : soundNumber(list[k].msb, list[k].lsb, list[k].pc)),
		...(kit ? {} : { category: (k) => (list[k].pc >> 3) + 1 }) });
	const all = scheme && scheme.banks
		? scheme.banks.map((b) => bank(`XG${b.msb}`, b.label, gmSounds(ctx, b.kit).filter((s) => s.msb === b.msb), b.kit))
		: [bank('GM', scheme ? scheme.key : 'GM', gmSounds(ctx, false), false), bank('KITS', 'Drum sets', gmSounds(ctx, true), true)];
	const banksOf = (kind) => all.filter((b) => b.kit === isKit(kind) && b.count);
	const rhythmNow = () => (partAt ? G.store.get(partAt, 'Use for Rhythm Part') !== 0 : !!o.rhythm);
	// a part that switches between tones and drums, or a scheme whose drum kits are banks of their own (GM2's, XG's)
	const both = !!partAt || !!scheme && scheme.id !== 'gs';
	return {
		kinds: both ? ['INSTRUMENTS', 'DRUM SETS'] : [o.rhythm ? 'DRUM SETS' : 'INSTRUMENTS'],
		sources: (kind) => banksOf(kind).map((b) => ({ id: b.id, label: b.label, group: 'GENERAL MIDI', banks: [b] })),
		categories: (kind) => (isKit(kind) ? { abbr: [], full: [] } : gmGroups),
		opensBank: true,
		current(kind) {
			const msb = C.get(at, 'Bank MSB'), lsb = C.get(at, 'Bank LSB'), pc = C.get(at, 'Program'), rhythm = rhythmNow();
			if (!scheme?.banks && isKit(kind) !== rhythm)
				return null;
			const chosen = scheme ? scheme.selection(msb, lsb, pc, rhythm) : null;
			const isCur = (s) => (scheme ? scheme.current(s, chosen)
				: s.pc === pc && s.lsb === lsb && (rhythm || s.msb >= 120 || s.msb === msb));
			for (const b of banksOf(kind)) {
				const k = b.list.findIndex(isCur);
				if (k >= 0)
					return { bank: b, k };
			}
			return null;
		},
		// (a part made a drum part or a tone part: its own drum map, and the sound chosen a moment after the switch)
		choose(kind, b, k) {
			const s = b.list[k];
			if (partAt && isKit(kind) !== rhythmNow()) {
				rhythmOf(G, o.part);
				G.store.set(partAt, 'Use for Rhythm Part', isKit(kind) ? drumMapOf(G, o.part) : 0);
				G.store.flush();
				changed();
				platform.timer(() => C.select(at, s.msb, s.lsb, s.pc), 150);
				return;
			}
			C.select(at, s.msb, s.lsb, s.pc);
		},
	};
}
const channelName = (t) => (/^\d+$/.test(t) ? `Channel ${t}` : t);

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
			return h('div', { class: 'strip' + (sel ? ' sel' : ''), reveal: mine != null && st.revealPart === mine ? 'x' : false,
				onclick: () => { st.revealPart = null; if (mine != null && !sel) { st.gsPart = mine; ctx.render(); } } },
				h('div', { class: 'head' }, `CH ${ch + 1}`),
				live(watchStore(C, at, (q) => !q || /^(Program|Bank)/.test(q.name)), () => {
					const msb = C.get(at, 'Bank MSB'), lsb = C.get(at, 'Bank LSB'), pc = C.get(at, 'Program');
					const map = partMap(ctx, G, part, lsb), s = channelSound(ctx, G, part, rhythm, msb, lsb, pc, map);
					return h('div', { class: 'pname', title: 'Click to choose what the channel plays', onclick: (e) => { e.stopPropagation(); pickSound(ctx, { at, rhythm, map, G, part }); } },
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
	// the routing as the page (fx_sc.js): the parts, the insertion effect, the reverb, chorus and delay, the equalizer
	Effects: (ctx, G, more) => scEffectsPage(ctx, G, more),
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
			return h('div', { class: 'strip' + (st.gsPart === p ? ' sel' : ''), reveal: st.revealPart === p ? 'x' : false,
				onclick: () => { st.revealPart = null; if (st.gsPart !== p) { st.gsPart = p; ctx.render(); } } },
				h('div', { class: 'head' }, `PART ${G.label(p)}`),
				live([watchStore(S, at, (q) => !q || /^(Tone Number|Use for Rhythm Part)/.test(q.name)), G.ext(p) ? watchStore(S, G.ext(p), (q) => !q || /^Tone Map/.test(q.name)) : null,
					watchStore(C, chan, (q) => !q || q.name === 'Bank LSB')], () => {
					const rhythm = isRhythm(S, at), msb = S.get(at, GS_CHANNEL['Bank MSB']), pc = S.get(at, GS_CHANNEL.Program);
					const map = partMap(ctx, G, p);
					return h('div', { class: 'pname', title: 'Click to choose what the part plays', onclick: (e) => { e.stopPropagation();
						pickSound(ctx, { at: chan, rhythm, map, G, part: p, title: `Part ${G.label(p)}`, chooser: partChooser(C, G, p, map) }); } },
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
export function efxGroups(t) {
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

// An insertion effect parameter as its type has it: the EFX block's Parameter n (40 03 03 is the first), with the
// type's name for it, its range, its default and its values' texts (a list's names, a range's numbers and unit, a pan,
// a balance, a column of the conversion table)
export function efxParam(ctx, S, E, d) {
	const bp = S.param(E, `EFX Parameter ${d.addr - 2}`);
	const X = ctx.efx;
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
// (each group's offsets: their labels and their numbers)
const MODIFY = [['Vibrato', [['Rate', 1], ['Depth', 2], ['Delay', 8]]], ['Filter', [['Cutoff', 3], ['Resonance', 4]]], ['Envelope', [['Attack', 5], ['Decay', 6], ['Release', 7]]]];
const modifyKnob = (G, at, label, i) => knob(G.store, at, modifyName(G, at, i), { label });
// the same as groups of an own page's section (tonepage.js)
export function modifyGroups(G, at) {
	return MODIFY.map(([title, ks]) => ({ title, items: ks.map(([l, i]) => ({ node: modifyKnob(G, at, l, i), cols: 1, h: 84 })) }));
}

// Solo, where the map has the level a part plays at while another is monitored (the Sound Canvases from the SC-88 on:
// what their Part Monitor and SOLO write): a part is soloed while some other part's level is 0 and its own is not.
// S on a part solos it alone, or with those soloed already; S on the last soloed part ends it, every part at 7FH.
export const MONITOR = 'Part Monitor Level';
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
	const pick = (p) => { const x = sound(p); st.gsPart = p; pickSound(ctx, { at: chan(p), rhythm: x.rhythm, map: x.map, G, part: p, title: `Part ${G.label(p)}`, chooser: partChooser(C, G, p, x.map) }); };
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
		pick,
		// a drum part's set is edited on DRUM, where the machine has the tab
		rhythmWord: 'drum set', canEdit: (p) => !!o.drum && isRhythm(S, G.part(p)), edit: o.drum ? (p) => { st.gsPart = p; st.gsGroup = G.group(p); o.drum(p); } : null,
		set: o.set || { pos: '', name: '' }, tops: o.tops || [['Parts', 'PARTS']], listTab: o.tops ? o.tops[0][0] : null,
		cols: (H) => [H.pick('Rx. Channel', 'Ch', 72), H.sound,
			H.slider(GS_CHANNEL.Volume, 'Level', 120), H.slider(GS_CHANNEL.Pan, 'Pan', 100, 0, { rnd: (v) => v === 0 }),
			H.slider(GS_CHANNEL.Reverb, 'Reverb', 70), H.slider(GS_CHANNEL.Chorus, 'Chorus', 70), H.slider('Delay Send Level', 'Delay', 70),
			H.keys, H.slider('Pitch Key Shift', 'Key shift', 76, 2), H.slider(modifyName(G, P0, 3), 'Cutoff', 76, 3), H.slider(modifyName(G, P0, 4), 'Reso', 76, 4),
			H.slider(modifyName(G, P0, 5), 'Attack', 76, 5), H.slider(modifyName(G, P0, 7), 'Release', 76, 6),
			H.bend, H.pick('Mono / Poly Mode', 'Mode', 76, 0.2, { dim: (v, t) => /^poly$/i.test(t) }), H.meter],
		extra: G.has(G.ext(0), 'Part EFX Assign') ? (p) => efxButton(G, p) : null,
		// a part muted, as the units' own MUTE keys mute one: its notes not received
		mute: has('Rx. Note Message') ? (p) => ({ on: !S.get(G.part(p), 'Rx. Note Message'), title: 'Mute (Rx. Note Message off)',
			toggle: () => S.set(G.part(p), 'Rx. Note Message', S.get(G.part(p), 'Rx. Note Message') ? 0 : 1) }) : null,
		solo: hasMonitor(G) ? soloOf(G, parts) : null,
		msWatch: (p) => [watchStore(S, G.part(p), (q) => !q || q.name === 'Rx. Note Message'),
			...(hasMonitor(G) ? parts.map((q) => watchStore(S, G.ext(q), (r) => !r || r.name === MONITOR)) : [])],
		// an open row: PART what is set most (its tune, its offsets to its sound, its voice), then the rest, each a tab
		// of boxes
		body: (p) => {
			const at = G.part(p), gctx = { ...ctx, map: G.map, store: S };
			const { K, T, A, L, G: grp } = kit(gctx);
			const tab = ctx.state.mode, boxes = (...g) => [partBoxes(ctx, tab, g)];
			const tg = (n) => T(at, n, rxShort(n));
			return {
				PART: () => boxes(grp('Tune', K(at, 'Pitch Key Shift', 'Key shift'), K(at, 'Pitch Offset Fine', 'Offset')),
					...modifyGroups(G, at).slice(1), modifyGroups(G, at)[0],
					grp('Voice', A(at, 'Mono / Poly Mode', 'Mode'), A(at, 'Assign Mode', 'Assign'), A(at, 'Use for Rhythm Part', 'Rhythm'))),
				'MIDI · VELOCITY': () => boxes(grp('Channel', L(at, 'Rx. Channel', 'Channel', 72)), grp('Notes and programs', ...RX.slice(0, 4).map(tg)),
					grp('Messages', ...RX.slice(4, 10).map(tg)), grp('Controllers', ...RX.slice(10).map(tg)),
					grp('Velocity', K(at, 'Velocity Sens Depth', 'Depth'), K(at, 'Velocity Sens Offset', 'Offset'))),
				SCALE: () => boxes(grp('Each note of the octave, in cents', ...NOTES.map((n) => K(at, `Scale Tuning ${n}`, n)))),
				// what each controller moves: a source a row, a slider a depth, as a table (CC1's and CC2's numbers in their rows)
				CONTROL: () => {
					const ctl = G.ctrl(p);
					if (!ctl)
						return [];
					const names = G.map.block(ctl.id).params.filter((q) => !q.absent).map((q) => q.name);
					const srcs = Object.entries(SOURCES).filter(([s]) => names.some((n) => n.startsWith(`${s} `)));
					if (!srcs.length)
						return [];
					const tails = [...new Set(names.filter((n) => n.startsWith(`${srcs[0][0]} `)).map((n) => n.slice(srcs[0][0].length + 1)))];
					const cc = (s) => (G.has(at, `${s} Controller Number`) ? num(S, at, `${s} Controller Number`, { label: '', w: 44 }) : null);
					const cols = [{ t: 'Source', w: 190, lead: true, cell: (r) => h('div', { class: 'csrc' }, h('span', { class: 'pname' }, srcs[r.n][1]), cc(srcs[r.n][0])) },
						...tails.map((x) => ({ t: x.replace(/^LFO\d /, '').replace(/ (Control|Depth)$/, '').replace(/^TVF Cutoff$/, 'Cutoff').replace(/^TV([FA])$/, 'TV$1 depth'),
							g: /^LFO1 /.test(x) ? 'LFO 1' : /^LFO2 /.test(x) ? 'LFO 2' : 'Depth', w: 80,
							cell: (r) => (names.includes(`${srcs[r.n][0]} ${x}`) ? slider(S, ctl, `${srcs[r.n][0]} ${x}`) : null) }))];
					return [partRows(cols, srcs.map((s, i) => ({ key: `${p}:${i}`, n: i })), {}, { spread: true, cls: 'tone ctltable' })];
				},
			};
		},
		midi: [{ q: G.map.param(P0.id, 'Rx. Channel'), label: 'Channel', at: (p) => G.part(p) },
			...RX.filter(has).map((n) => ({ q: G.map.param(P0.id, n), label: rxShort(n), at: (p) => G.part(p) }))],
		tone: [['Pitch Key Shift', 'Shift'], ['Pitch Offset Fine', 'Fine'], [modifyName(G, P0, 3), 'Cutoff'], [modifyName(G, P0, 4), 'Reso'], [modifyName(G, P0, 5), 'Attack'],
			[modifyName(G, P0, 6), 'Decay'], [modifyName(G, P0, 7), 'Release'], [modifyName(G, P0, 1), 'Vib rate'], [modifyName(G, P0, 2), 'Vib depth'],
			[modifyName(G, P0, 8), 'Vib delay']],
		split: { names: { lower: 'Keyboard Range Low', upper: 'Keyboard Range High' }, color: (p) => (isRhythm(S, G.part(p)) ? 'orange' : null) },
		splitTab: has('Keyboard Range Low') ? 'Splits' : null,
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
		pick: (p) => { st.gsPart = p; pickSound(ctx, { at: at(p), rhythm: rhythm(p), map: map(p) }); },
		set: o.set || { pos: '', name: '' }, tops: o.tops || [['Parts', 'PARTS']], listTab: o.tops ? o.tops[0][0] : null,
		cols: (H) => [H.sound, col('Volume', 'Level', 120), col('Pan', 'Pan', 100), col('Reverb', 'Reverb', 70), col('Chorus', 'Chorus', 70),
			col('Expression', 'Expr', 100), H.bend, H.meter],
	};
}
// the frame of a GS map's pages (parts.js): o.set its crumb, o.tops its tabs
export const gsFrame = (ctx, G, sub, o) => partsFrame(ctx, ctx.state.mode, sub, gsParts(ctx, G, o));
