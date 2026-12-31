// The model's parameter address map (maps/<model>.json, read out of its manual by make_map.py; the S-700 series'
// are synthfs's, thirdparty/synthfs/maps, built in under the same names): where every block of parameters lives,
// and how each parameter's raw value reads.
//
// Addresses are base-128 numbers held as plain integers: four 7-bit bytes on the wire, and adding an offset
// is adding integers.
//
// Blocks and parameters go by the manual's own names.  An area of parts is a performance or a multitimbre (the
// Studio Canvases', the Fantom's), its parts' patches and rhythm sets in "Temporary Patch/Rhythm (<area> Mode Part n)".

import { platform } from './platform.js';

export const toAddr = (bytes) => bytes.reduce((a, b) => a * 128 + b, 0);
export const fromAddr = (v, n = 4) => {
	const out = [];
	for (let i = 0; i < n; i++) { out.unshift(v % 128); v = Math.floor(v / 128); }
	return out;
};
export const hexAddr = (v) => fromAddr(v).map((b) => b.toString(16).padStart(2, '0').toUpperCase()).join(' ');

const NOTE = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];
// the controllers' names as the MIDI specification gives them, for the lists that choose one ("CC01 MODULATION")
const CC_NAMES = {
	0: 'BANK SELECT', 1: 'MODULATION', 2: 'BREATH', 4: 'FOOT', 5: 'PORTA TIME', 6: 'DATA ENTRY', 7: 'VOLUME', 8: 'BALANCE',
	10: 'PAN', 11: 'EXPRESSION', 12: 'EFFECT 1', 13: 'EFFECT 2', 16: 'GENERAL 1', 17: 'GENERAL 2', 18: 'GENERAL 3',
	19: 'GENERAL 4', 64: 'HOLD 1', 65: 'PORTAMENTO', 66: 'SOSTENUTO', 67: 'SOFT', 68: 'LEGATO', 69: 'HOLD 2',
	70: 'VARIATION', 71: 'RESONANCE', 72: 'RELEASE', 73: 'ATTACK', 74: 'CUTOFF', 75: 'DECAY', 76: 'VIBRATO RATE',
	77: 'VIBRATO DEPTH', 78: 'VIBRATO DELAY', 79: 'SOUND CTRL 10', 80: 'GENERAL 5', 81: 'GENERAL 6', 82: 'GENERAL 7',
	83: 'GENERAL 8', 84: 'PORTA CONTROL', 91: 'REVERB', 92: 'TREMOLO', 93: 'CHORUS', 94: 'CELESTE', 95: 'PHASER',
};
export const noteName = (n) => NOTE[n % 12] + (Math.floor(n / 12) - 1);
// a time or a rate in note values, as the XVs' manuals list them (MUSICAL-NOTES, an effect's "note"): the 22 from
// a sixty-fourth-note triplet to a double note; the effects' shorter list is the ten from the sixteenth to the half
export const NOTE_VALUES = ['64th triplet', '64th', '32nd triplet', '32nd', '16th triplet', 'dotted 32nd', '16th', '8th triplet', 'dotted 16th', '8th',
	'quarter triplet', 'dotted 8th', 'quarter', 'half triplet', 'dotted quarter', 'half', 'whole triplet', 'dotted half', 'whole', 'double triplet',
	'dotted whole', 'double'];
// the note value the k-th (from 1) of a list of n reads as, or null where the list is not one of the two
export const noteValue = (k, n) => (n === 22 ? NOTE_VALUES[k - 1] : n === 10 ? NOTE_VALUES[k + 5] : null) ?? null;

export class AddressMap {
	static async load(model) {
		return new AddressMap(await platform.load(`maps/${model}.json`));
	}

	constructor(json) {
		this.json = json;
		this.model = json.model;
		this.modelId = json.model_id;
		this.parts = json.parts;
		// the performance part that plays the rhythm set on a JV: the JV-1080's 10, the JV-880's 8
		this.rhythmPart = json.rhythm_part ?? 9;
		this.names = json.names || {};
		this.blocks = json.blocks;
		// an address's bytes: four, a GS map's three
		this.addrBytes = ((json.blocks.top.entries || [])[0] || { addr: [0, 0, 0, 0] }).addr.length;
		// a Sound Canvas's port groups, and what the first address byte gains to reach the other from the same port
		this.groups = json.groups || 1;
		this.otherGroup = json.other_group || 0;
		for (const b of Object.values(this.blocks)) {
			if (!b.params)
				continue;
			b.byName = {};
			for (const p of b.params) {
				p.fmt = makeFormat(p);
				b.byName[p.name] = p;
			}
		}
		this.formatNamed();
	}

	// a top-level entry by its name, or null (the first of that name)
	topEntry(name) {
		if (!this.topByName) {
			this.topByName = new Map();
			for (const e of this.blocks.top.entries || [])
				if (!this.topByName.has(e.name))
					this.topByName.set(e.name, e);
		}
		return this.topByName.get(name) || null;
	}
	// the start address of a top-level entry, by its name in the manual's table
	top(name) {
		const e = this.topEntry(name);
		if (!e)
			throw new Error(`no top-level entry ${name}`);
		return { base: toAddr(e.addr), id: e.block };
	}

	// an entry inside a block of entries: { base, id }
	child(at, name) {
		const b = this.blocks[at.id];
		const e = b.entries.find((x) => x.name === name || x.name.startsWith(name + ' ('));
		if (!e)
			throw new Error(`no ${name} in ${b.name}`);
		return { base: at.base + toAddr(e.addr), id: e.block };
	}

	block(id) { return this.blocks[id]; }
	param(id, name) {
		const p = this.blocks[id].byName[name];
		if (!p)
			throw new Error(`no parameter ${name} in ${this.blocks[id].name}`);
		return p;
	}

	// the areas the editor works on
	system() { return this.top('System'); }
	tempPerformance() { return this.top('Temporary Performance'); }
	// the JVs (one byte of model ID) name their temporary areas apart (a patch per part, the rhythm set on the
	// rhythm part alone), the XV machines as a patch-and-rhythm pair per part
	get tempsApart() { return this.modelId.length === 1; }
	// a part's patch and rhythm set, in a performance or (`area`) a multitimbre; the patch mode's for no part
	tempPatchRhythm(part, area = 'Performance') {
		return part == null ? this.top('Temporary Patch/Rhythm (Patch Mode)')
			: this.top(`Temporary Patch/Rhythm (${area} Mode Part ${part + 1})`);
	}
	tempPatch(part, area) {
		if (this.tempsApart)
			return this.top(part == null || part === this.rhythmPart ? 'Temporary Patch (Patch Mode)' : `Temporary Patch (Performance Mode Part ${part + 1})`);
		return this.child(this.tempPatchRhythm(part, area), 'Temporary Patch');
	}
	tempRhythm(part, area) {
		if (this.tempsApart)
			return this.top(`Temporary Rhythm (Performance Mode Part ${this.rhythmPart + 1})`);
		return this.child(this.tempPatchRhythm(part, area), 'Temporary Rhythm');
	}
	has(id, name) { return !!(this.blocks[id] && this.blocks[id].byName && this.blocks[id].byName[name]); }
	// whether the map has a top-level entry
	hasTop(name) { return this.blocks.top.entries.some((x) => x.name === name); }
	userPatch(n) { return this.top(`User Patch (${String(n + 1).padStart(3, '0')})`); }
	userRhythm(n) { return this.top(`User Rhythm (${String(n + 1).padStart(3, '0')})`); }
	userPerformance(n) { return this.top(`User Performance (${String(n + 1).padStart(2, '0')})`); }
	tempMultitimbre() { return this.top('Temporary Multitimbre'); }
	userMultitimbre(n) { return this.top(`User Multitimbre (${String(n + 1).padStart(2, '0')})`); }
	// a JV-880's memory card
	cardPatch(n) { return this.top(`Card Patch (${String(n + 1).padStart(3, '0')})`); }
	cardRhythm(n) { return this.top(`Card Rhythm (${String(n + 1).padStart(3, '0')})`); }
	cardPerformance(n) { return this.top(`Card Performance (${String(n + 1).padStart(2, '0')})`); }

	// every leaf block (one with parameters) under an area, with its base: what a full read or copy covers
	leaves(at, filter = () => true) {
		const out = [];
		const walk = (x) => {
			const b = this.blocks[x.id];
			if (b.params) {
				out.push(x);
				return;
			}
			for (const e of b.entries || [])
				if (e.block && filter(e.name))
					walk({ base: x.base + toAddr(e.addr), id: e.block, name: e.name });
		};
		walk(at);
		return out;
	}

	formatNamed() {
		const set = (id, name, labels) => {
			const b = this.blocks[id];
			if (b && b.byName[name] && labels)
				b.byName[name].fmt = enumFormat(b.byName[name], labels);
		};
		if (this.modelId.length === 1) {
			set('1-2-1', 'EFX:Type', this.names.efx);
			set('1-3-1', 'EFX:Type', this.names.efx);
			return;
		}
		// the effects' types wherever a sound keeps its effects ("Performance Common MFX", "Patch Common Chorus")
		for (const [id, b] of Object.entries(this.blocks)) {
			if (/ Common MFX$/.test(b.name))
				set(id, 'MFX Type', this.names.mfx);
			else if (/ Common Chorus$/.test(b.name))
				set(id, 'Chorus Type', this.names.chorus);
			else if (/ Common Reverb$/.test(b.name))
				set(id, 'Reverb Type', this.names.reverb);
		}
		const full = this.names.category_names || [];
		const common = Object.keys(this.blocks).find((id) => this.blocks[id].name === 'Patch Common');
		set(common, 'Patch Category', this.names.categories && this.names.categories.map((c, i) => (i && full[i] ? `${c} (${full[i]})` : c)));
	}
}

export function enumFormat(p, labels) {
	return {
		labels: labels.map((l, i) => (i < labels.length ? `${String(i).padStart(2, '0')} ${l}` : String(i))),
		text: (v) => (labels[v - p.min] != null ? labels[v - p.min] : String(v)),
		count: p.max - p.min + 1,
	};
}

// How a raw value reads, from the manual's display line: "OFF, ON", "-63 - +63", "L64 - 63R", "C-1 - G9",
// "0 - 127, PATCH", "OFF, CC01 - CC31, CC33 - CC95, BEND, AFT", "-100.0 - 100.0 [cent]", "200, 400 [Hz]".
export function makeFormat(p) {
	const n = p.max - p.min + 1;
	let disp = (p.display || '').trim();
	let unit = '';
	const u = disp.match(/\s*\[(.*?)\]$/);
	if (u) {
		// (semitones are told by what the value is, a key shift or a bend range: no unit after them)
		unit = u[1] === 'ASCII' || u[1] === 'semitone' ? '' : ' ' + u[1];
		disp = disp.slice(0, u.index);
	}
	if (p.segments)
		return segmentFormat(p, unit);
	// a list the map gives a name a value (`labels`, whole: a name may hold a comma), each from min or each at its
	// value in `values`; the unit after a name that does not end with it already, a list of signed numbers centred
	// where it reads 0
	const bare = (l) => (unit && l.endsWith(unit.trim()) ? l.slice(0, -unit.trim().length) : l);
	if (p.labels && !p.values) {
		// a value past the top that the unit reads as the top (`held`) named as it
		const held = (v) => (p.held && v > p.max ? p.max : v);
		const text = (u) => { const v = held(u); return p.labels[v - p.min] != null ? (bare(p.labels[v - p.min]) === p.labels[v - p.min] ? p.labels[v - p.min] + unit : p.labels[v - p.min]) : String(v); };
		const nums = p.labels.map((l) => (/^[+-]?\d+(\.\d+)?$/.test(bare(l)) ? parseFloat(bare(l)) : NaN));
		const zero = nums.every((x) => !Number.isNaN(x)) && nums.some((x) => x < 0) && nums.some((x) => x > 0) ? nums.indexOf(0) : -1;
		return { text, count: n, labels: Array.from({ length: n }, (_, i) => text(p.min + i)), ...(zero >= 0 ? { bipolar: true, center: p.min + zero } : {}) };
	}
	// a list of the values the manual names, the others between them not to be chosen (MFX, A, PATCH at 0, 1, 13)
	if (p.values) {
		const names = p.labels || disp.split(/,\s*/);
		const text = (v) => { const i = p.values.indexOf(v); return i >= 0 ? names[i] + unit : `(${v})`; };
		return { text, count: n, labels: Array.from({ length: n }, (_, i) => text(p.min + i)), gap: (v) => !p.values.includes(v) };
	}
	if (u && u[1] === 'ASCII')
		return { text: (v) => String.fromCharCode(v), count: n, ascii: true };
	if (!disp)
		return { text: (v) => String(v), count: n };
	if (disp === 'L64 - 63R' || disp === 'L63 - 63R') {
		const c = p.min + (disp === 'L64 - 63R' ? 64 : 63);
		return { text: (v) => (v < c ? `L${c - v}` : v > c ? `${v - c}R` : '0'), count: n, center: c };
	}
	const items = disp.split(/,\s*/).map((s) => {
		const r = s.match(/^([A-Za-z]*)(-?\d+(?:\.\d+)?)([A-Za-z]*) - ([A-Za-z]*)(\+?-?\d+(?:\.\d+)?)([A-Za-z]*)$/);
		if (r && r[1] === r[4]) {
			const lo = parseFloat(r[2]), hi = parseFloat(r[5]);
			const dec = (r[2].split('.')[1] || '').length;
			return { range: true, pre: r[1], lo, hi, dec, pad: r[1] ? r[2].length : 0, plus: r[5].startsWith('+'), post: r[3] };
		}
		const pan = s.match(/^L(\d+) - (\d+)R$/);
		if (pan)
			return { pan: true, lo: -+pan[1], hi: +pan[2], count: +pan[1] + +pan[2] + 1 };
		if (/^(C-1|LOWER|1) - (G9|UPPER|127)$/.test(s) || /^C-1 - /.test(s) || s === '0 - UPPER')
			return { notes: !/^[01] -/.test(s) && !/127$/.test(s), range: true, lo: 0, hi: 127, raw: true };
		// keys named by their raw numbers ("A0 - C8" over 21-108)
		if (/^[A-G]#?\d - [A-G]#?\d$/.test(s))
			return { notes: true, range: true, lo: 0, hi: 127, raw: true };
		return { label: s };
	});
	// each range's count; one that does not add up takes what is left
	let fixed = 0;
	for (const it of items) {
		if (it.pan) {
			fixed += it.count;
			continue;
		}
		if (it.label)
			it.count = 1;
		else if (it.raw)
			it.count = n;
		else
			it.count = Number.isInteger(it.lo) && Number.isInteger(it.hi) && !it.dec ? Math.abs(it.hi - it.lo) + 1 : 0;
		fixed += it.count;
	}
	// a value the manual leaves out between two ranges but the unit keeps a place for: "CC01 - CC31, CC33 - CC95"
	// has 32 between them, unused
	let gaps = [];
	if (fixed < n) {
		items.forEach((it, i) => {
			const was = items[i - 1];
			if (was && was.range && it.range && was.pre && was.pre === it.pre && it.lo === was.hi + 2)
				gaps.push(i);
		});
		if (fixed + gaps.length === n) {
			for (const i of [...gaps].reverse())
				items.splice(i, 0, { label: '—', count: 1, gap: true });
			fixed = n;
		} else
			gaps = [];
	}
	// a list that does not add up: a range given in steps takes what is left, or a plural label at the end
	// (MUSICAL-NOTES), or the values the manual does not name read as raw numbers
	if (fixed !== n) {
		const single = items.length === 1 && items[0].range && !items[0].raw ? items[0] : null;
		const stepped = items.find((it) => it.range && it.count === 0) || single;
		const last = items[items.length - 1];
		if (stepped) {
			stepped.count += n - fixed;
			// a range as far below zero as above over an even count (a GS controller's -9600 - +9600 over 0-127):
			// zero at its middle value, as many steps either side of it as the lower half has (40H is 0)
			if (stepped.lo === -stepped.hi && stepped.count % 2 === 0)
				stepped.half = stepped.count / 2;
		}
		else if (last.label && /S$/.test(last.label) && n > fixed)
			Object.assign(last, { count: 1 + n - fixed, labelsFrom: true });
		else if (n > fixed)
			items.push({ unnamed: true, count: n - fixed });
	}
	const text = (v) => {
		let k = v - p.min;
		for (const it of items) {
			if (k < it.count) {
				if (it.unnamed)
					return `(${v})`;
				if (it.pan) {
					const x = it.lo + k;
					return x < 0 ? `L${-x}` : x > 0 ? `${x}R` : '0';
				}
				if (it.label)
					return it.labelsFrom ? (it.label === 'MUSICAL-NOTES' && noteValue(k + 1, it.count)) || `${it.label.replace(/S$/, '')} ${k + 1}` : it.label;
				if (it.raw)
					return it.notes ? noteName(v) : String(v);
				const step = it.half ? it.hi / it.half : it.count > 1 ? (it.hi - it.lo) / (it.count - 1) : 0;
				const x = it.half ? (k - it.half) * step : it.lo + k * step;
				let s = it.dec ? x.toFixed(it.dec) : String(Math.round(x));
				if (it.pad)
					s = s.padStart(it.pad, '0');
				if (it.plus && x > 0)
					s = '+' + s;
				return it.pre + s + it.post + unit;
			}
			k -= it.count;
		}
		return String(v);
	};
	const labels = (items.every((it) => it.label) && n <= 64) || n <= 16 ? Array.from({ length: n }, (_, i) => text(p.min + i)) : null;
	// a list of signed numbers ("-100, -70, ... 0, ... +100") has its middle where it reads 0, wherever that falls
	const numbers = items.every((it) => it.label && /^[+-]?\d+(\.\d+)?$/.test(it.label)) ? items.map((it) => parseFloat(it.label)) : null;
	const listZero = numbers && numbers.some((x) => x < 0) && numbers.some((x) => x > 0) ? numbers.indexOf(0) : -1;
	const bipolar = items.some((it) => it.range && it.lo < 0 && it.hi > 0) || listZero >= 0;
	// a list of controllers: each named in the list to choose from
	const named = items.some((it) => it.range && it.pre === 'CC')
		? (v) => { const t = text(v), m = /^CC(\d+)$/.exec(t); return m && CC_NAMES[+m[1]] ? `${t} ${CC_NAMES[+m[1]]}` : t; } : null;
	// the values a list to choose from leaves out: those kept for a gap
	const gap = gaps.length ? (v) => { let k = v - p.min; for (const it of items) { if (k < it.count) return !!it.gap; k -= it.count; } return false; } : null;
	// a range's middle where it reads 0 ("-50 - +200" has it a fifth of the way)
	const one = items.length === 1 && items[0].range && !items[0].raw ? items[0] : null;
	const rangeZero = one && one.half ? one.half
		: one && one.lo < 0 && one.hi > 0 && n > 1 ? Math.round(-one.lo / ((one.hi - one.lo) / (n - 1))) : -1;
	return { text, count: n, labels, named, gap, bipolar,
		center: listZero >= 0 ? p.min + listZero : rangeZero >= 0 ? p.min + rangeZero : bipolar ? p.min + Math.round((n - 1) / 2) : undefined };
}

// A value read through a table of ranges (a Sound Canvas's delay time, a depth with its zero in the middle): each
// segment [raw from, raw to, value from, value to], straight between; the decimals the table's values have
function segmentFormat(p, unit) {
	const seg = p.segments;
	const dec = seg.some((x) => !Number.isInteger(x[2]) || !Number.isInteger(x[3])) ? 1 : 0;
	const at = (v) => {
		const x = seg.find((g) => v >= g[0] && v <= g[1]) || (v < seg[0][0] ? seg[0] : seg[seg.length - 1]);
		const f = x[1] === x[0] ? 0 : (Math.max(x[0], Math.min(x[1], v)) - x[0]) / (x[1] - x[0]);
		return x[2] + f * (x[3] - x[2]);
	};
	const zero = seg.find((g) => g[2] === 0 && g[3] > 0 || g[3] === 0 && g[2] < 0);
	const signed = seg.some((g) => g[2] < 0);
	return {
		text: (v) => { const x = at(v), t = x.toFixed(dec); return (signed && x > 0 ? '+' : '') + t + unit; },
		count: p.max - p.min + 1, bipolar: signed,
		center: signed && zero ? (zero[2] === 0 ? zero[0] : zero[1]) : undefined,
	};
}
