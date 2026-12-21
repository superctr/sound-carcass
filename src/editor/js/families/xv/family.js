// The XV family's ways (the XV-5080, the XV-3080): the patch mode holds patches and rhythm sets alike, told apart by
// the bank select, and a performance part plays a rhythm set by its bank select too.

import { GM2_MSB } from '../../banks.js';
import { own, boards, load, empty } from '../../tables.js';
import { memory } from '../../direct.js';

// the bank selects (MSB) of rhythm sets: USER and the presets, an SR-JV80 board's (90 for numbers from 65), an SRX
// board's, GM2's; a patch's are one above, GM2's 121
export const RHYTHM_MSB = [86, 88, 90, 92, 120];
const SEL = ['Patch Bank Select MSB (CC# 0)', 'Patch Bank Select LSB (CC# 32)', 'Patch Program Number (PC)'];
// the groups a bank select's LSB names: USER, a card's, the presets'
const GROUPS = { 0: 'USER', 32: 'CD-A', 33: 'CD-B', 34: 'CD-C', 35: 'CD-D', 36: 'CD-E', 37: 'CD-F', 38: 'CD-G', 39: 'CD-H', 64: 'PR-A', 65: 'PR-B', 66: 'PR-C', 67: 'PR-D', 68: 'PR-E', 69: 'PR-F', 70: 'PR-G', 71: 'PR-H' };

// An effect's type set by a data set, which keeps the parameters the type before had (the MFX's, chorus's and
// reverb's; the panel sets the new type's): the new type's initial values (ctx.fx, the type's list), and the MFX's
// control assigns OFF, as the unit's own panel sets them
const FX_TYPES = { 'MFX Type': ['mfx', 'MFX'], 'Chorus Type': ['chorus', 'Chorus'], 'Reverb Type': ['reverb', 'Reverb'] };
function fxTypeDefaults(ctx, at, p, v) {
	const kind = FX_TYPES[p.name], S = ctx.store;
	if (!kind || !ctx.fx || !ctx.fx[kind[0]])
		return null;
	const defs = ctx.fx[kind[0]][v] || [];
	const out = [];
	for (const d of defs)
		if (d.init != null && ctx.map.has(at.id, `${kind[1]} Parameter ${d.n}`))
			out.push([S.param(at, `${kind[1]} Parameter ${d.n}`), d.init + 32768]);
	for (const c of [1, 2, 3, 4])
		if (ctx.map.has(at.id, `${kind[1]} Control Assign ${c}`))
			out.push([S.param(at, `${kind[1]} Control Assign ${c}`), 0]);
	return out;
}

// The partials in the XV-5080's sample memory, by number, with their names: what a Multi-Partial Patch's split keys
// name.  The sample memory is a heap of blocks in the SIMMs, each a header of six cells {next, key, size} (big-endian
// longs) and its data; a partial's key is 0x10000 + its number, and its data starts with its 16-character name.  The
// firmware keeps 1024 chains of blocks in its DRAM, one for each value of a key's low ten bits, the head of each a
// cell address in the wave space; a chain is followed one link at a time for every chain at once.

// the chains' heads (1024 longs), in the firmware's DRAM, and where the sample memory's cells may lie
const XV5080 = { heads: 0x01045D30, chains: 1024, cells: [0x0C000000, 0x10000000] };
const HEADER = 14;
const u32 = (b, o = 0) => ((b[o] << 24) | (b[o + 1] << 16) | (b[o + 2] << 8) | b[o + 3]) >>> 0;

// a halfword of a cell read: the platform gives a 16-bit read's bytes in one order or the other
const order = (b) => (b[4] === 0 && (b[5] === 1 || b[5] === 2) ? 'be' : b[5] === 0 && (b[4] === 1 || b[4] === 2) ? 'le' : null);
const cellsOf = (b, o) => Array.from({ length: b.length / 2 }, (_, i) => (o === 'be' ? (b[2 * i] << 8) | b[2 * i + 1] : b[2 * i] | (b[2 * i + 1] << 8)));

// Map of number -> name, or null where the machine's memory cannot be read (direct.js)
export async function readPartials(ctx) {
	if (ctx.model !== 'xv5080')
		return null;
	const first = await memory(ctx, [['program', XV5080.heads, XV5080.chains * 4, 8]]);
	if (!first)
		return null;
	const [heads] = first;
	const inside = (a) => a >= XV5080.cells[0] && a < XV5080.cells[1];
	let todo = Array.from({ length: XV5080.chains }, (_, k) => u32(heads, 4 * k)).filter(inside);
	const names = new Map(), seen = new Set();
	let o = null;
	for (let round = 0; todo.length && round < 64; round++) {
		todo = todo.filter((a) => !seen.has(a));
		todo.forEach((a) => seen.add(a));
		const got = await memory(ctx, todo.map((a) => ['wave', a, HEADER, 16]));
		if (!got)
			return null;
		const next = [];
		got.forEach((b) => {
			o = o || order(b);
			if (!o)
				return;
			const c = cellsOf(b, o);
			const link = ((c[0] << 16) | c[1]) >>> 0, key = ((c[2] << 16) | c[3]) >>> 0;
			if (key >>> 16 === 1 && (key & 0xffff) >= 1 && (key & 0xffff) <= 4096)
				names.set(key & 0xffff, String.fromCharCode(...c.slice(6, 14).flatMap((v) => [v >> 8, v & 0xff]))
					.replace(/[^\x20-\x7e]/g, ' ').replace(/\s+$/, ''));
			if (inside(link))
				next.push(link);
		});
		todo = next;
	}
	return new Map([...names].sort((a, b) => a[0] - b[0]));
}

export const xv = {
	id: 'xv',
	// what an edit brings with it (store.follows): an effect type's initial values
	follows: fxTypeDefaults,
	// a part has an edit buffer the unit answers for only while its bank select names a patch or a rhythm set
	partEdits: (msb) => msb >= 86 && msb <= 93,
	// whether a part's bank select names a rhythm set
	isRhythm: (msb) => RHYTHM_MSB.includes(msb),
	// a part's bank select as a mixer strip names it: its kind (a patch, a rhythm set, a GM2 sound) and its bank and
	// number ("PR-A:001", "XP1:129", "GM2:001.2")
	bankName(msb, lsb, pc) {
		if (msb === 127)
			return { kind: '', text: 'no sound' };
		const kind = GM2_MSB.includes(msb) ? 'GM' : RHYTHM_MSB.includes(msb) ? 'RHY' : RHYTHM_MSB.includes(msb - 1) ? 'PAT' : `${msb}`;
		if (GM2_MSB.includes(msb))
			return { kind: 'GM', text: `GM2:${String(pc + 1).padStart(3, '0')}${msb === 121 && lsb ? `.${lsb}` : ''}` };
		const g = msb === 89 || msb === 88 ? `XP${(lsb >> 1) + 1}` : GROUPS[lsb] || `${lsb}`;
		return { kind, text: `${g}:${String(pc + 1 + (msb >= 88 && msb <= 91 && lsb & 1 ? 128 : 0)).padStart(3, '0')}` };
	},
	// the Sound Mode each sound tab puts the unit in (GM's is the unit's own list's)
	soundMode: { PATCH: 1, PERFORMANCE: 0, RHYTHM: 1 },
	// an XV answers in every mode
	async wake() { return false; },
	// in the patch mode, a patch or a rhythm set chosen as the tab asks: the last of each kept to go back to; true
	// when the selection changed
	select(ctx, tab, want) {
		if (want !== 1)
			return false;
		const S = ctx.store, sys = ctx.sys, state = ctx.state;
		const sel = SEL.map((n) => S.get(sys, n));
		const rhythm = sel[0] === 86;
		if (rhythm)
			state.lastRhythm = sel;
		else
			state.lastPatch = sel;
		const to = tab === 'RHYTHM' && !rhythm ? state.lastRhythm || [86, 64, 0] : tab === 'PATCH' && rhythm ? state.lastPatch || [87, 64, 0] : null;
		if (!to)
			return false;
		SEL.forEach((n, i) => S.set(sys, n, to[i], false, true));
		return true;
	},
	// the sound tab that matches the unit's Sound Mode (not a GM one)
	tabFor(ctx, v) {
		return v === 0 ? 'PERFORMANCE' : ctx.store.get(ctx.sys, SEL[0]) === 86 ? 'RHYTHM' : 'PATCH';
	},
	// the part the RHYTHM tab edits: none, the patch mode's rhythm set
	rhythmPart: () => null,
	// whether a performance part plays a rhythm set
	playsRhythm(ctx, part, area) {
		const at = ctx.partAt(part, area);
		return this.isRhythm(ctx.store.get(at, 'Patch Bank Select MSB (CC# 0)'));
	},
	// the unit reports the patch mode's sound by its bank select, which the library finds again
	reportsSlot: false,
	// its system chooses every mode's sound: put back as it was, it puts back the sound of the mode it was in
	modeKeepsSounds: true,
	// the wave group of a board in a socket: an SR-JV80's 1, an SRX's 2
	boardGroup: (srx) => (srx ? 2 : 1),
	// a wave group's number as its board prints it, and the name of a group that is no board's
	groupNumber: (type, nn) => (type === 1 ? `SR-JV80-${nn}` : type === 2 ? `SRX-${nn}` : ''),
	groupName: (type, id) => (type === 0 ? 'INT' : `SAMPLE ${id}`),

	// the library: a USER patch carries its category; the kinds a part's sound is chosen from
	userCategories: true,
	partKinds: () => ['PATCHES', 'RHYTHM SETS'],
	// USER's bank select, and the banks after USER: the presets (each manual's tables), and the fitted boards, an
	// SR-JV80 by its card number (89/2(n-1), 88 for rhythm sets), an SRX by the bank numbers read off it
	// (tables.js)
	userSel: (K) => (k) => [K.msb, 0, k],
	banks(ctx, kind, K, cardNumber) {
		const out = [];
		const n = ctx.machine.presets[kind] || 0;
		const per = kind === 'PATCHES' ? 128 : kind === 'PERFORMANCES' ? 32 : 2;
		for (let b = 0; b < n; b++)
			out.push({ id: `PR-${'ABCDEFGH'[b]}`, label: `PR-${'ABCDEFGH'[b]}`, count: per, sel: (k) => [K.msb, 64 + b, k] });
		for (const [sock, card] of Object.entries((ctx.run && ctx.run.cards) || {})) {
			const m = /srjv80?-?(\d+)|srjv(\d+)/i.exec(card);
			const info = (ctx.run.boards || {})[sock];
			const tag = `XP-${sock.toUpperCase()}`;
			if (m && kind !== 'PERFORMANCES') {
				const c = +(m[1] || m[2]) % 100, msb = (kind === 'PATCHES' ? 89 : 88) + (c >= 65 ? 2 : 0), lsb = 2 * ((c - 1) % 64);
				out.push({ id: tag, label: `${tag} ${ctx.groupLabel(1, c)}`, count: kind === 'PATCHES' ? 256 : 4,
					sel: (k) => [msb, lsb + (k >> 7), k & 127] });
			} else if (info && kind !== 'PERFORMANCES') {
				const first = kind === 'PATCHES' ? info.patch : info.rhythm, count = kind === 'PATCHES' ? info.patches : info.rhythms;
				if (count)
					out.push({ id: tag, label: `${tag} ${ctx.groupLabel(2, cardNumber(card))}`, count, sel: (k) => { const id = first + (k >> 7); return [id >> 7, id & 127, k & 127]; } });
			}
		}
		return out;
	},
	// the USER slot a kind's selection is on: the system's bank select, or the part's
	currentSlot(ctx, kind, part) {
		const S = ctx.store;
		const at = kind === 'PERFORMANCES' || part == null ? ctx.sys : ctx.partAt(part);
		const pre = kind === 'PERFORMANCES' ? 'Performance' : 'Patch';
		const msb = S.get(at, `${pre} Bank Select MSB (CC# 0)`), lsb = S.get(at, `${pre} Bank Select LSB (CC# 32)`);
		return msb === ctx.machine.kinds[kind].msb && lsb === 0 ? S.get(at, `${pre} Program Number (PC)`) : null;
	},
	// a sound chosen: by the system's selection parameters, or a part's (an edit of the performance, one step to
	// undo); `again` by bank select and program change on its channel, which the unit takes even for the sound it is
	// on, where the system's parameters ignore the same value
	choose(ctx, kind, [msb, lsb, pc], part, again, select, partAt) {
		const S = ctx.store, sys = ctx.sys;
		if (again)
			return select(kind === 'PERFORMANCES' ? S.get(sys, 'Performance Control Channel')
				: part != null ? S.get(partAt(part), 'Receive Channel') : S.get(sys, 'Patch Receive Channel'));
		if (kind === 'PERFORMANCES') {
			S.set(sys, 'Performance Bank Select MSB (CC# 0)', msb, false, true);
			S.set(sys, 'Performance Bank Select LSB (CC# 32)', lsb, false, true);
			S.set(sys, 'Performance Program Number (PC)', pc, false, true);
		} else if (part == null) {
			S.set(sys, 'Patch Bank Select MSB (CC# 0)', msb, false, true);
			S.set(sys, 'Patch Bank Select LSB (CC# 32)', lsb, false, true);
			S.set(sys, 'Patch Program Number (PC)', pc, false, true);
		} else {
			const at = partAt(part);
			S.group(() => {
				S.set(at, 'Patch Bank Select MSB (CC# 0)', msb, true, true);
				S.set(at, 'Patch Bank Select LSB (CC# 32)', lsb, true, true);
				S.set(at, 'Patch Program Number (PC)', pc, true, true);
			});
		}
		S.flush();
		return undefined;
	},
	// before READ puts a sound in its buffer: nothing, the XV takes any in any mode
	async prepareRead() {},
	// after a bank's names were scanned: the system's selection, put back whole by the library, is enough
	restoreAfterScan() {},
};

// the XV-5080 and XV-3080: an SR-JV80 board's waves in group 1, an SRX board's in group 2, a board's sounds under XP-A
export async function readXV(model, cards, say = () => {}) {
	const out = empty();
	await own(model, out, say);
	await boards(model, cards, out, say, (srx) => (srx ? 2 : 1), (sock) => `XP-${sock.toUpperCase()}`);
	out.curves = await load(`maps/curves_${model}.json`);
	return out;
}
