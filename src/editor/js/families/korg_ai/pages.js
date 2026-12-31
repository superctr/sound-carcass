// The Korgs' pages (the M1R's and the 01R/W's).  PROGRAM is the tone page's (tone.js): the program's own page, an
// oscillator's at the block shown, or PALETTE, both at once; EFFECTS over them (fx.js).
// COMBINATION is a set of parts (parts.js), a timbre a part.  A DRUMS program's kit is a block of its oscillator 1.
// Each is read from the unit as shown.  UNDO and REDO the edits; READ the stored program or combination chosen again, its edits dropped, where the editor knows its number
// (one it wrote or chose); WRITE the edit buffer into a slot chosen in a dialog.  The drum kits are sent whole as an
// edit ends and have no slot: READ reads them again.

import { h, auto, band, cell, nameField, select, num, toggle, knob, live, watchStore, heldNote, PREVIEW_MS } from '../../ui.js';
import { view } from '../../view.js';
import { platform } from '../../platform.js';
import { unitOf, korgOf } from './family.js';
import { drumText } from './pcm.js';
import { korgOsc, korgChips, korgProgram, korgPalette, blocksOf, blocksFor, oscName, KIT } from './tone.js';
import { blockCrumb, kit as tkit, sliderRows } from '../../tonekit.js';
import { slider, mixerBox, rowRange, drumStrip, COLUMN, mixStrip, stripSound, stripButtons, levelAlone } from '../../strips.js';
import { openPart, partsFrame, partList, midiTable, splitsTable, setTab, partBoxes, partsViews, stripOf } from '../../parts.js';
import { pickList, chooseRows } from '../../rowpick.js';
import { soundPicker } from '../../soundbrowser.js';
import { writeDialog } from '../../write.js';
import { noteName } from '../../map.js';
import { korgEffectsPage, korgEffectsViews, korgTypeBrowser, typeAt, nameTypes } from './fx.js';
import { soundTools } from '../../head.js';
import { systemOwn, sysSection, sysGroup, known, table } from '../../system.js';
import { readStored, putStored, wholeActions, kitTools, unitBanks, KIND, slotNow, timbreSlot, timbreValue, saveTool, storedRead, cardAgain, cardPress, storedDirect, slotName, slotTitle } from './copy.js';

const NAME = 10;


// a block's parameters by their groups, in the map's order, the name's characters left out
function groups(ctx, id) {
	const out = new Map();
	for (const p of ctx.map.block(id).params) {
		if (p.fmt.ascii)
			continue;
		if (!out.has(p.group))
			out.set(p.group, []);
		out.get(p.group).push(p);
	}
	return [...out];
}
const controls = (ctx, at, ps) => ps.map((p) => auto(ctx.store, at, p.name, { label: p.name }));
const silent = (ctx) => !ctx.midi.connected() || unitOf(ctx).silent;

// a slot as the unit shows it, by its bank's letter (the number a write request gives it) and its number
const slotText = (ctx, s) => (s ? slotName(ctx, s.bank, s.n) : '---');

// WRITE…: the edit buffer into a slot chosen in a list of those the unit can write (its internal banks, and the card's
// where one is in and not protected), by their numbers and names as read (the slot it is in selected); written by the
// unit's write request, the stored ones' list updated, and the unit then put on that slot
async function writeSlot(ctx, r, kind) {
	const K = korgOf(ctx), U = unitOf(ctx), name = r.name;
	let update = () => {};
	await U.ask();
	const all = () => unitBanks(ctx, name, () => update());
	const here = slotNow(ctx, name) || K.number[name];
	const banks = all().filter((b) => !b.protect);
	const bankIx = Math.max(0, banks.findIndex((b) => here && b.i === here.bank));
	return writeDialog(ctx, { target: 'slots', what: `the ${kind} being edited`, banks, bank: bankIx, cur: here && banks[bankIx] && banks[bankIx].i === here.bank ? here.n : null,
		name: (b, k) => b.names()[k] || '', num: (b, k) => b.num(k), at: (b, k) => b.num(k),
		load: async (alive, up) => {
			update = () => { if (alive()) up(); };
			cardAgain(ctx);
			await readStored(ctx, name, true);
			update();
		},
		write: async (b, k, at) => {
			if (U.reading)
				return ctx.status(`Not written: the ${ctx.machine.title}’s card is being read. Write after it.`);
			// (what waits to be sent goes first)
			if (ctx.store.dirty.size)
				ctx.store.sendDirty();
			const slot = { bank: b.i, n: k }, bytes = ctx.store.bytesOf(r);
			const ok = await U.write(r, b.i, k);
			if (!ok) {
				ctx.status(ok === false ? `The ${ctx.machine.title} did not write it: its ${b.card ? 'card' : 'internal'} ${kind} memory is protected (GLOBAL), or the card is.`
					: `No answer from the ${ctx.machine.title}.`);
				return;
			}
			putStored(ctx, name, slot, bytes);
			await chooseSlot(ctx, name, b.i, k);
			ctx.written(name);
			ctx.status(`The ${kind} is written to ${at}.`);
			ctx.render(false);
		} });
}

// The mode bar's name: the program (or combination) chosen from the unit's stored ones, the internal ones read once a
// session by the dump of all of them, the card's as their bank is listed (copy.js); a press puts the unit in the
// play mode and chooses it there by a program change (a 01R/W's bank by its bank select, an M1R's by the mode change's
// bank), and the edit buffer is read.  The edits are dropped, asked before it opens (one dialog at a time)
async function pickStored(ctx, name) {
	const U = unitOf(ctx), K = korgOf(ctx), r = ctx.store.records.find((x) => x.name === name);
	const what = name === 'Program' ? 'program' : 'combination';
	if (ctx.dirty(name) && !(await platform.confirm(`Drop the edits to the ${what} and choose another?`)))
		return null;
	let update = () => {};
	const banks = () => unitBanks(ctx, name, () => update());
	const src = () => ({ id: 'UNIT', label: `${name}s`, group: ctx.machine.title, banks: banks() });
	// (the edit buffer read once the picker closes, as the Rolands' pages are: a sound chosen is heard at once, and the
	// last one chosen is the one read; an edit made meanwhile waits for it)
	let last = null;
	const readChosen = () => {
		if (!last)
			return;
		const done = (async () => {
			// (a choice queued behind the one under way as it closed is waited for too)
			for (let seen = null; seen !== last;) {
				seen = last;
				await seen;
				await platform.sleep(50);
			}
			last = null;
			await ctx.store.read(r.at);
			ctx.loaded(name);
		})();
		U.choosing = done;
		done.finally(() => { if (U.choosing === done) U.choosing = null; });
	};
	return soundPicker(ctx, null, KIND[name], { title: `The ${what}`, closed: readChosen,
		load: async (kind, alive, up) => { update = () => { if (alive()) up(); }; cardAgain(ctx); await U.ask(); await readStored(ctx, name, true); update(); return true; },
		catalog: { kinds: [KIND[name]], sources: () => [src()], opensBank: true,
			current: () => { const n = slotNow(ctx, name), b = n && banks().find((x) => x.i === n.bank); return b ? { bank: b, k: n.n } : null; },
			offs: () => (b, k) => b.off(k), offPress: (kind, b, k) => cardPress(ctx, name, () => update())(kind, b, k),
			choose: async (kind, b, k) => {
				last = chooseSlot(ctx, name, b.i, k);
				await last;
				return true;
			} } });
}
// a stored slot chosen on the unit, in the play mode: an M1R's bank by the mode change (each mode has its own, so it is
// always sent), a 01R/W's by its bank select
export async function chooseSlot(ctx, name, bank, n) {
	const U = unitOf(ctx), K = korgOf(ctx), m1 = !ctx.map.json.bank_select, mode = name === 'Program' ? 2 : 0;
	if (U.mode !== mode || m1)
		await U.setMode(mode, m1 ? bank : null);
	if (m1)
		K.bank = bank;
	K.number[name] = { bank, n };
	await U.chooseInTurn(ctx.store.records.find((x) => x.name === name), n, m1 ? null : bank);
	(K.replaced || {})[name] = null;
}

// a page of a record: the program's or the combination's edit buffer, or the drum kits
function recordPage(name, kind) {
	const at = (ctx) => ctx.map.top(name);
	const rec = (ctx) => ctx.store.records.find((r) => r.name === name);
	return {
		title: (ctx) => {
			const S = ctx.store, a = at(ctx);
			return S.leaf(a).known ? S.name(a, NAME) : '';
		},
		where: (ctx) => `The ${ctx.machine.title}’s ${kind} edit buffer`,
		reads: (ctx) => (silent(ctx) ? [] : [at(ctx)]),
		build(ctx) {
			const a = at(ctx);
			return [band(null, cell('Name', nameField(ctx.store, a, 'Name', NAME))),
				...groups(ctx, a.id).map(([g, ps]) => band(null, cell(g, controls(ctx, a, ps))))];
		},
		bar(ctx) {
			const S = ctx.store, K = korgOf(ctx), U = unitOf(ctx), r = rec(ctx), slot = K.number[name], here = slotNow(ctx, name);
			// (the stored ones from the emulated unit's memory: the slot's number found by its bytes at once)
			const reading = storedDirect(ctx, name);
			if (reading)
				reading.then((list) => { if (list) ctx.render(false); });
			return {
				pos: slotText(ctx, here), posTitle: here ? 'The slot READ chooses again, selected in WRITE’s list' : 'In no slot the editor knows',
				pick: silent(ctx) ? null : () => pickStored(ctx, name), pickTitle: `Choose the ${kind} from the unit’s`, dirty: ctx.dirty(name),
				undo: { can: S.canUndo(), run: () => S.undo() },
				redo: { can: S.canRedo(), run: () => S.redo() },
				read: { label: 'READ', title: slot ? `Choose ${slotText(ctx, slot)} again on the unit: the edits are dropped` : 'The slot the unit is on is not known to the editor: WRITE names one',
					can: !!slot && !silent(ctx), run: async () => {
						// (a program change is taken in the play mode)
						if (U.mode === (name === 'Program' ? 3 : 1))
							await U.setMode(name === 'Program' ? 2 : 0);
						await chooseSlot(ctx, name, slot.bank, slot.n);
						await platform.sleep(300);
						ctx.loaded(name);
						ctx.render(true);
					} },
				write: { label: 'WRITE…', title: U.reading ? 'The card is being read' : `Store the edit buffer in a slot, chosen in a dialog (now ${slotText(ctx, slot)})`, can: !silent(ctx) && !U.reading, run: () => writeSlot(ctx, r, kind) },
			};
		},
	};
}

// ------------------------------------------------------------------ COMBINATION

// The combination on parts.js, a timbre a part.  An M1R's type decides its timbres (SINGLE one, LAYER, SPLIT and
// VELOCITY SW two, MULTI eight) and which of their values there are: those whose parameter change the type has, the
// split point and the velocity switch point where it has them.  A 01R/W has eight, each with its mode (OFF, INT, EXT).
// A timbre's program is named from the unit's programs, read by the dump of all of them once a session.
const COMBI = 'COMBINATION';
const SUBS = ['Combination', 'Timbres', 'MIDI', 'Splits', 'Mixer', 'Effects'];
const TIMBRES = { single: 1, layer: 2, split: 2, velocity: 2, multi: 8 };
const Tn = (t, x) => `Timbre ${t + 1} ${x}`;
const combiAt = (ctx) => ctx.map.top('Combination');
const combiRec = (ctx) => ctx.store.records.find((r) => r.name === 'Combination');
const pad = (n, w = 2) => String(n).padStart(w, '0');
// the M1R's type ('single' ... 'multi'), or null on a 01R/W
const typeOf = (ctx) => unitOf(ctx).variant(combiRec(ctx));
const timbres = (ctx) => Array.from({ length: TIMBRES[typeOf(ctx)] || 8 }, (_, t) => t);
// whether the combination has a value now: in the map, and on an M1R in its type's pages
function has(ctx, name) {
	const C = combiAt(ctx);
	if (!ctx.map.has(C.id, name))
		return false;
	const ty = typeOf(ctx), c = ctx.map.param(C.id, name).change;
	return !ty || (c && !Array.isArray(c) ? !!c[ty] : ty === 'multi');
}
const own = (ctx) => !typeOf(ctx) || typeOf(ctx) === 'multi';

// the programs' names, read with the stored programs (copy.js, by value, A00 or I00 the first; from the emulated
// unit's memory again as a picker opens); told as they come
const namesRead = storedRead;
const readNames = (ctx) => (silent(ctx) ? Promise.resolve() : readStored(ctx, 'Program', true));
const progName = (ctx, v) => { const at = timbreSlot(ctx, v); return slotTitle(ctx, 'Program', at.bank, at.n); };

// a timbre's mode: a 01R/W's OFF, INT or EXT; an M1R's, in MULTI, whether it is on; null where it has none
const modeName = (ctx, t) => (has(ctx, Tn(t, 'Mode')) ? Tn(t, 'Mode') : typeOf(ctx) === 'multi' ? Tn(t, 'On') : null);
const modeLabel = (ctx) => (typeOf(ctx) ? 'On' : 'Mode');
const isOff = (ctx, t) => { const m = modeName(ctx, t); return !!m && ctx.store.text(combiAt(ctx), m) === 'OFF'; };
const isExt = (ctx, t) => has(ctx, Tn(t, 'Mode')) && ctx.store.text(combiAt(ctx), Tn(t, 'Mode')) === 'EXT';
// the channel a timbre takes: its own, else the unit's global channel
const chanOf = (ctx, t) => (has(ctx, Tn(t, 'MIDI Channel')) ? ctx.store.get(combiAt(ctx), Tn(t, 'MIDI Channel')) : unitOf(ctx).channel ?? 0);

// the M1R's split point and velocity switch point as the ranges of its two timbres: timbre 1 below the point, timbre 2
// from it on; the ends that do not move fixed
const fixed = (v) => ({ name: `Fixed ${v}`, offset: 0, size: 1, bits: 8, min: v, max: v, fmt: { text: String, count: 1 } });
const below = (p) => ({ ...p, name: `${p.name} (below)`, min: p.min - 1, max: p.max - 1, shift: -1, fmt: { text: String, count: p.max - p.min + 1 } });
function rangeNames(ctx, t, vel) {
	const C = combiAt(ctx), ty = typeOf(ctx);
	if (!ty || ty === 'multi')
		return vel ? { lower: Tn(t, 'Velocity Window Bottom'), upper: Tn(t, 'Velocity Window Top') } : { lower: Tn(t, 'Key Window Bottom'), upper: Tn(t, 'Key Window Top') };
	const lo = vel ? 1 : 0;
	if (ty !== (vel ? 'velocity' : 'split'))
		return { lower: fixed(lo), upper: fixed(127) };
	const pt = ctx.store.param(C, vel ? 'Velocity Switch Point' : 'Split Point');
	return t ? { lower: pt, upper: fixed(127) } : { lower: fixed(lo), upper: below(pt) };
}
// a range's ends now, [lo, hi]
const rangeOf = (ctx, t, vel) => { const N = rangeNames(ctx, t, vel), S = ctx.store, C = combiAt(ctx); return [S.get(C, N.lower), S.get(C, N.upper)]; };
// whether SPLITS has something to set: the windows, or the type's one point
const hasSplits = (ctx) => own(ctx) || ['split', 'velocity'].includes(typeOf(ctx));

// what the timbre's sound box shows: its program's number and name; EXT the program number it sends; OFF
function soundOf(ctx, t) {
	const S = ctx.store, C = combiAt(ctx), v = S.get(C, Tn(t, 'Program'));
	if (isOff(ctx, t))
		return { bank: '', name: 'OFF' };
	if (isExt(ctx, t))
		return { bank: 'EXT', name: `P${pad(v, 3)}` };
	const at = timbreSlot(ctx, v);
	return { bank: slotName(ctx, at.bank, at.n), name: progName(ctx, v) };
}

// a timbre's program chosen: in the browser of the unit's programs, their names read while it is open; an EXT
// timbre's program number from a list under the box
function pickProgram(ctx, t, e) {
	const S = ctx.store, C = combiAt(ctx), name = Tn(t, 'Program');
	if (isExt(ctx, t)) {
		let d = null;
		const cur = S.get(C, name);
		d = view.drop(e.box, () => Array.from({ length: 128 }, (_, v) => h('div', { class: `crow${v === cur ? ' sel' : ''}`, reveal: v === cur,
			onclick: () => { d.close(); S.set(C, name, v); } }, h('span', { class: 'pos' }, `P${pad(v, 3)}`))), { width: 120 });
		return;
	}
	// (the unit's stored programs a timbre can play: an M1R's internal and card ones; a 01R/W's of its combination's
	// side, A and B, or C and D on the card; a 03R/W's of its combination's bank, and bank G)
	let update = () => {};
	const value = (i, k) => timbreValue(ctx, i, k);
	const banks = () => unitBanks(ctx, 'Program', () => update()).filter((b) => b.i === timbreSlot(ctx, value(b.i, 0)).bank);
	const src = () => ({ id: 'PROGRAMS', label: 'Programs', group: ctx.machine.title, banks: banks() });
	return soundPicker(ctx, null, 'PROGRAMS', { title: `Timbre ${t + 1}’s program`, channel: () => chanOf(ctx, t),
		load: async (kind, alive, up) => { update = () => { if (alive()) up(); }; cardAgain(ctx); await unitOf(ctx).ask(); await readNames(ctx); update(); return true; },
		catalog: { kinds: ['PROGRAMS'], sources: () => [src()], opensBank: true,
			current: () => { const at = timbreSlot(ctx, S.get(C, name)), b = banks().find((x) => x.i === at.bank); return b ? { bank: b, k: at.n } : null; },
			offs: () => (b, k) => b.off(k), offPress: (kind, b, k) => cardPress(ctx, 'Program', () => update())(kind, b, k),
			choose: async (kind, b, k) => { S.set(C, name, value(b.i, k)); return true; } } });
}

// EDIT: the timbre's program on PROGRAM.  The unit goes to PROG mode and the program is chosen there by a program
// change (an M1R's card program by its bank too, which loads the combination stored: the editor's is sent back as
// COMBINATION is chosen again).  The program's edits are dropped, asked first; the combination's history is kept
async function editProgram(ctx, t) {
	const S = ctx.store, U = unitOf(ctx), K = korgOf(ctx), v = S.get(combiAt(ctx), Tn(t, 'Program'));
	const { bank, n } = timbreSlot(ctx, v), m1 = !ctx.map.json.bank_select;
	if (ctx.dirty('Program') && !(await platform.confirm(`Drop the edits to the program and edit timbre ${t + 1}’s?`)))
		return;
	if (!silent(ctx)) {
		const card = m1 && bank !== (K.bank || 0);
		K.back = card ? { bank: (K.number.Combination || {}).bank || 0, bytes: S.known(combiRec(ctx)) ? S.bytesOf(combiRec(ctx)) : null } : null;
		const ok = await U.setMode(2, card ? bank : null);
		if (ok === false) {
			ctx.status(`The ${ctx.machine.title} did not go to PROG mode${card ? ': is a card in its slot?' : '.'}`);
			return;
		}
		K.bank = m1 ? bank : 0;
		await U.chooseInTurn(S.records.find((x) => x.name === 'Program'), n, m1 ? null : bank);
	}
	K.number.Program = { bank, n };
	ctx.loaded('Program');
	ctx.goto('PROGRAM', 'Program');
}

// the combination's timbres as parts.js lays them out
function timbresOf(ctx) {
	const S = ctx.store, st = ctx.state, C = combiAt(ctx), ts = timbres(ctx), U = unitOf(ctx);
	const col = (t, w, pri, name, cell) => (ts.some((x) => has(ctx, name(x))) ? { t, w, pri, cell: (r) => (has(ctx, name(r.n)) ? cell(name(r.n), r.n) : null) } : null);
	const sl = (t, w, pri, x) => col(t, w, pri, (n) => Tn(n, x), (nm) => slider(S, C, nm));
	const pk = (t, w, pri, name) => (ts.some((x) => name(x)) ? { t, w, pri, cell: (r) => (name(r.n) ? select(S, C, name(r.n), { label: '' }) : null) } : null);
	const splits = () => { st.reveal = st.part; ctx.goto(COMBI, 'Splits'); };
	const range = (t, vel) => (hasSplits(ctx) ? { t, w: 100, pri: vel ? 1.5 : 1, cell: (r) => rowRange(S, C, () => {
		const [a, z] = rangeOf(ctx, r.n, vel), lo = vel ? 1 : 0, n = vel ? 127 : 128;
		return [(a - lo) / n, (z + 1 - lo) / n, (a - lo) / n, (z + 1 - lo) / n];
	}, null, () => { st.part = r.n; splits(); }, vel ? 'The velocity range: SPLITS' : 'The key range: SPLITS') } : null);
	const filters = [['Damper Filter', 'Damper'], ['Program Change Filter', 'Program'], ['After Touch Filter', 'After touch'], ['Control Change Filter', 'Control']];
	const Q = (x) => (t) => S.param(C, Tn(t, x));
	return {
		S, parts: ts, at: () => C, C: ctx.channels, chan: (t) => ctx.channels.at(0, chanOf(ctx, t)), word: 'Timbre',
		info: (t) => {
			const o = soundOf(ctx, t);
			return { n: String(t + 1), ch: `CH ${chanOf(ctx, t) + 1}`, bank: o.bank, name: o.name, rhythm: false, used: !isOff(ctx, t) };
		},
		watch: (t) => (cb) => { watchStore(S, C, (q) => !q || q.name.startsWith(Tn(t, '')))(cb); namesRead.on(cb); },
		pick: (t, e) => { st.part = t; pickProgram(ctx, t, e); },
		edit: (t) => editProgram(ctx, t), canEdit: (t) => !isOff(ctx, t) && !isExt(ctx, t), soundWord: 'program',
		set: { pos: '', name: S.leaf(C).known ? S.name(C, NAME) : '' },
		tops: [['Combination', COMBI], ['Timbres', 'TIMBRES'], own(ctx) ? ['MIDI', 'MIDI'] : null, hasSplits(ctx) ? ['Splits', 'SPLITS'] : null].filter(Boolean),
		listTab: 'Combination',
		cols: (H) => [pk('Ch', 60, 0, (t) => (has(ctx, Tn(t, 'MIDI Channel')) ? Tn(t, 'MIDI Channel') : null)), typeOf(ctx) ? (modeName(ctx, 0) ? { t: 'On', w: 44, cell: (r) => toggle(S, C, modeName(ctx, r.n), { label: '' }) } : null)
			: pk('Mode', 64, 0, (t) => modeName(ctx, t)), H.sound,
			sl('Level', 120, 0, 'Output Level'), sl('Pan', 100, 0, 'Pan'), range('Keys', false), range('Velocity', true),
			sl('Transpose', 76, 2, 'Key Transpose'), sl('Detune', 76, 3, 'Detune'), H.meter].filter(Boolean),
		// an open row: what its MIDI receives (the damper alone in the M1R's types of two)
		body: ts.some((t) => filters.some(([x]) => has(ctx, Tn(t, x)))) ? (t) => {
			const { T: TG, G } = tkit(ctx);
			return { TIMBRE: () => [partBoxes(ctx, COMBI, G('Receive', ...filters.map(([x, label]) => (has(ctx, Tn(t, x)) ? TG(C, Tn(t, x), label) : null))))] };
		} : null,
		midi: [...(has(ctx, Tn(0, 'MIDI Channel')) ? [{ q: Q('MIDI Channel'), label: 'Channel', g: 'Timbre', at: () => C }] : []),
			...(modeName(ctx, 0) ? [{ q: (t) => S.param(C, modeName(ctx, t)), label: modeLabel(ctx), g: 'Timbre', at: () => C }] : []),
			...filters.filter(([x]) => has(ctx, Tn(0, x))).map(([x, label]) => ({ q: Q(x), label, g: 'Receives', at: () => C }))],
		split: { soundT: 'Program', names: (t) => rangeNames(ctx, t, false), vel: (t) => rangeNames(ctx, t, true) },
	};
}

// MIXER: a strip a timbre, its level as a fader, its pan, its notes
function mixer(ctx) {
	const S = ctx.store, st = ctx.state, C = combiAt(ctx), D = timbresOf(ctx);
	return [mixerBox(D.parts.map((t) => {
		const i = D.info(t), ch = ctx.channels.at(0, chanOf(ctx, t));
		const name = live(D.watch(t), () => { const o = D.info(t); return stripSound('Click to choose the timbre’s program', (e) => { e.stopPropagation(); D.pick(t, e); }, o.bank, o.name || '—'); });
		return mixStrip({ sel: st.part === t, idle: !i.used, head: `TIMBRE ${t + 1}`, onclick: () => { if (st.part !== t) { st.part = t; ctx.render(); } } }, name,
			has(ctx, Tn(t, 'MIDI Channel')) ? select(S, C, Tn(t, 'MIDI Channel'), { label: '', labels: (x) => `Channel ${x}` }) : h('div', { class: 'opt dim' }, `Channel ${i.ch.slice(3)}`),
			h('div', { class: 'opt' }, knob(S, C, Tn(t, 'Pan'), { label: 'PAN', size: 12 })),
			levelAlone(S, C, Tn(t, 'Output Level'), 'Level', ctx.channels, ch),
			stripButtons({ label: 'TIMBRE', title: 'TIMBRES, this timbre’s row open', run: () => openPart(ctx, COMBI, t, 'Timbres', D) },
				D.canEdit(t) ? { label: 'EDIT', title: 'Edit the timbre’s program', run: () => D.edit(t) } : null));
	}))];
}

// an effect's type picker: the types' numbers and names, as the browser lists them, which it opens
const typePicker = (ctx, at, e, label, w) => {
	nameTypes(ctx);
	const p = ctx.store.param(at, `Effect ${e} Type`);
	return { node: select(ctx.store, at, p, { label, w, ...(typeAt(ctx, p.min) ? { open: korgTypeBrowser(ctx, at, e) } : {}) }), cols: Math.ceil((w + 8) / COLUMN), h: 50 };
};

// the combination's EFFECTS: its timbres by where their pans send them
function combinationEffects(ctx) {
	const S = ctx.store, C = combiAt(ctx);
	const parts = timbres(ctx).filter((t) => !isOff(ctx, t)).map((t) => ({ p: t, label: String(t + 1), name: soundOf(ctx, t).name, pan: S.text(C, Tn(t, 'Pan')) }));
	return { at: C, where: 'Combination', sources: { kind: 'timbres', parts, open: (t) => { ctx.state.part = t; ctx.goto(COMBI, 'Mixer'); } } };
}

// the combination's own values: its name, an M1R's type (and the point its type has), its effects' types and placement
function combinationOwn(ctx, D) {
	const S = ctx.store, C = combiAt(ctx), { W, V, G } = tkit(ctx);
	const type = typeOf(ctx) ? { id: 'TYPE', title: 'TYPE', forms: [{ lines: [[G('Type', W(C, 'Combination Type', 'Combination type', 2),
		typeOf(ctx) === 'split' ? V(C, 'Split Point', 'Split point') : null, typeOf(ctx) === 'velocity' ? V(C, 'Velocity Switch Point', 'Switch point') : null)]] }] } : null;
	const fx = { id: 'EFFECTS', title: 'EFFECTS', tag: () => S.text(C, 'Effect Placement'), watch: watchStore(S, C, (q) => !q || q.name === 'Effect Placement'),
		forms: [{ lines: [[G('Effects', typePicker(ctx, C, 1, 'Effect 1', 190), typePicker(ctx, C, 2, 'Effect 2', 190), W(C, 'Effect Placement', 'Placement'))]] }] };
	return setTab(ctx, COMBI, D, { key: `combiown:${ctx.machine.id}`, shown: S.name(C, NAME), title: COMBI, tools: [...soundTools(ctx, 'COMBINATIONS', wholeActions(ctx, 'Combination')), saveTool(ctx, 'Combination')],
		name: { node: nameField(S, C, 'Name', NAME), cols: 3, h: 50 }, sections: [type, fx].filter(Boolean) });
}

const combiSub = (ctx) => (SUBS.includes(ctx.state.sub[COMBI]) ? ctx.state.sub[COMBI] : 'Combination');
const combiBase = recordPage('Combination', 'combination');
export const korgCombinationPage = {
	...combiBase,
	nav: null,
	first: 'Combination',
	navOf: () => [[COMBI, SUBS]],
	over: () => [['Mixer', 'MIXER'], ['Effects', 'EFFECTS']],
	// the keyboard's channel on Auto: the chosen timbre's
	channel: (ctx) => chanOf(ctx, Math.min(ctx.state.part || 0, timbres(ctx).length - 1)),
	frame(ctx, sub) {
		if (ctx.state.part == null || ctx.state.part >= timbres(ctx).length)
			ctx.state.part = 0;
		const D = timbresOf(ctx), tabs = D.tops.map(([s]) => s);
		return { ...partsFrame(ctx, COMBI, tabs.includes(sub) || sub === 'Mixer' || sub === 'Effects' ? sub : 'Combination', D, { parts: 'Timbres' }), tree: null };
	},
	build(ctx) {
		const S = ctx.store, C = combiAt(ctx), sub = combiSub(ctx);
		// (a type or a timbre's mode changes the rows and tabs: the page drawn again)
		S.bind(C, (q) => { if (q && /^Combination Type$| Mode$| On$/.test(q.name)) platform.timer(() => ctx.render(false), 0); });
		// (the rows show their programs' numbers, and their names: at once from the emulated unit's memory, else once a
		// picker or COPY FROM… has read the programs, whose dump leaves the unit deaf to its panel and to notes while it
		// goes, 5 s on an M1R, 12.6 s on a 01R/W, so it is not asked for by itself; nor a card's)
		storedDirect(ctx, 'Program');
		const D = timbresOf(ctx);
		if (sub !== 'Combination' && sub !== 'Mixer' && sub !== 'Effects' && !D.tops.some(([s]) => s === sub))
			return combinationOwn(ctx, D);
		if (sub === 'Timbres')
			return partList(ctx, COMBI, D);
		if (sub === 'MIDI')
			return midiTable(ctx, D);
		if (sub === 'Splits')
			return splitsTable(ctx, D);
		if (sub === 'Mixer')
			return mixer(ctx);
		if (sub === 'Effects')
			return korgEffectsPage(ctx, combinationEffects(ctx));
		return combinationOwn(ctx, D);
	},
	views: (ctx) => (combiSub(ctx) === 'Timbres' ? partsViews(ctx, COMBI, timbresOf(ctx)) : combiSub(ctx) === 'Effects' ? korgEffectsViews(ctx, combinationEffects(ctx)) : []),
};

// ------------------------------------------------------------------ the drum kit

// A DRUMS program's kit, a block of its oscillator 1 (DRUM KIT, in OSC's place): its keys named over the key strip,
// the whole kit as rows in columns (rowpick.js: rows chosen together, set as one).  A key on the strip is heard
// through the program, at its octave; a key played finds its row.  The kits are the unit's, shared by every program
// that plays one, and go whole once an edit ends (store.js), in any mode.
function kitsOf(ctx) {
	const top = ctx.map.hasTop('Drum Kits') ? ctx.map.top('Drum Kits') : ctx.map.top('Global Data');
	return ctx.map.block(top.id).entries.filter((e) => /^Drum Kit /.test(e.name)).map((e) => ({ name: e.name, at: ctx.map.child(top, e.name) }));
}
const kitRecord = (ctx) => ctx.store.records.find((r) => r.name === (ctx.map.hasTop('Drum Kits') ? 'Drum Kits' : 'Global Data'));
// the kit the program plays, by its index among the unit's (null: one in ROM, a 03R/W's)
const kitNo = (ctx) => kitIndex(ctx, ctx.store.get(ctx.map.top('Program'), 'OSC1 Multisound'));
const kitNow = (ctx) => (kitNo(ctx) == null ? null : kitsOf(ctx)[kitNo(ctx)]);
// the kit's keys' leaves, in its order (none in ROM)
const kitKeys = (ctx) => { const k = kitNow(ctx); return k ? ctx.map.block(k.at.id).entries.map((e) => ctx.map.child(k.at, e.name)) : []; };
const kitList = (ctx) => `${ctx.machine.id}:kit:${kitNo(ctx)}`;
const sounding = (S, a) => S.get(a, 'Inst Number') > 0;
// a kit key's drum by name (a PCM card's by the card's, where it is read)
const instText = (ctx, a) => drumText(ctx, ctx.store.get(a, 'Inst Number'), ctx.store.text(a, 'Inst Number'));
// the row a key plays, the first that sounds on it
const rowOfKey = (ctx, n) => kitKeys(ctx).findIndex((a) => sounding(ctx.store, a) && ctx.store.get(a, 'Key') === n);
// what a note is above the kit's key it plays: the program's octave (16' plays a key an octave below the note)
const kitShift = (ctx) => { const f = parseInt(ctx.store.text(ctx.map.top('Program'), 'OSC1 Octave'), 10); return f ? Math.round(12 * Math.log2(f / 8)) : 0; };
// a row found: chosen alone and lit
function findRow(ctx, i) {
	if (i < 0)
		return;
	korgOf(ctx).row = i;
	chooseRows(kitList(ctx), [i]);
	ctx.render(false);
}
// a kit's name, by the value that chooses it (the program's now by default): the names file's where it has them (a
// 03R/W's, its ROM kits among them), else the kit's place's
const kitLabel = (ctx, v = ctx.store.get(ctx.map.top('Program'), 'OSC1 Multisound')) => (kitNames(ctx) ? kitNames(ctx)[Math.min(v, kitNames(ctx).length - 1)]
	: kitsOf(ctx)[kitIndex(ctx, v)].name.replace(/^Drum /, ''));

// the key strip over the chips, and the notes played followed to their rows
function kitStrip(ctx) {
	const S = ctx.store, K = korgOf(ctx), keys = kitKeys(ctx), U = unitOf(ctx);
	const row = K.row != null && keys[K.row] ? keys[K.row] : null;
	const named = (n) => { const i = rowOfKey(ctx, n); return i < 0 ? '' : instText(ctx, keys[i]); };
	const hold = K.hold || (K.hold = heldNote(ctx.midi));
	const play = (n) => {
		hold.press(() => U.channel ?? 0, n + kitShift(ctx), PREVIEW_MS);
		platform.timer(() => hold.release(), PREVIEW_MS + 250);
	};
	return {
		strip: drumStrip({ lo: 12, hi: 115, name: named, cur: row && sounding(S, row) ? S.get(row, 'Key') : null, at: stripOf(`korgkit:${ctx.machine.id}`),
			watch: keys.map((a) => watchStore(S, a, (q) => !q || /^(Inst Number|Key)$/.test(q.name))),
			pick: (n) => { play(n); findRow(ctx, rowOfKey(ctx, n)); } }),
		heard: (n, ch) => {
			const i = rowOfKey(ctx, n - kitShift(ctx));
			if (ctx.state.follow !== false && ch === (U.channel ?? 0) && i >= 0 && i !== K.row)
				findRow(ctx, i);
		},
	};
}

// the block: which of the unit's kits the program plays, oscillator 1's level, the kit's rows; its bar the kit's
// INIT and COPY FROM…
const KIT_HEADS = (ex) => [{ t: 'Key', w: 36 }, { t: 'Sound', w: 96 }, { t: 'Tune', w: 48 }, { t: 'Level', w: 48 }, { t: 'Decay', w: 48 }, { t: 'Pan', w: 46 },
	...(ex ? [{ t: 'Excl', w: 40 }] : [])];
// the kits a DRUMS program chooses among, side by side; the page drawn again as the kit changes (its keys, or none
// for one in ROM)
function kitChooser(ctx) {
	const S = ctx.store, K = korgOf(ctx), P = ctx.map.top('Program'), x = 'OSC1 Multisound';
	const n = kitsFor(ctx), cur = S.get(P, x);
	S.bind(P, (q) => { if (q && q.name === x) platform.timer(() => ctx.render(false), 0); });
	return h('div', { class: 'envsw' }, Array.from({ length: n }, (_, v) => h('span', { class: Math.min(cur, n - 1) === v ? 'on' : null,
		title: `The program plays ${kitLabel(ctx, v)}`, onclick: () => { K.row = null; S.set(P, x, v); } }, kitLabel(ctx, v))));
}
function kitBlock(ctx, watch) {
	const S = ctx.store, K = korgOf(ctx), P = ctx.map.top('Program'), { G } = tkit(ctx);
	const kits = kitChooser(ctx);
	// (a kit in ROM: chosen, not edited)
	if (!kitNow(ctx))
		return { id: KIT, title: 'DRUM KIT', kind: 'path', color: 'accent', watch, tag: () => `${kitLabel(ctx)} · in ROM`,
			card: { waves: [h('b', { class: 'msname' }, kitLabel(ctx))], rows: [['Level', slider(S, P, 'OSC1 Level')]] },
			cols: 2, lines: [[G('Oscillator', tkit(ctx).K(P, 'OSC1 Level', 'OSC level'))]],
			picture: { title: 'Keys', tools: [kits], tall: 120, min: 80, draw: (w, hh) => h('div', { class: 'none', style: { width: `${w}px`, height: `${hh}px`, padding: '8px' } },
				`${kitLabel(ctx)} is in the unit’s ROM: its keys are not edited.`) } };
	const keys = kitKeys(ctx), ex = ctx.map.has(keys[0].id, 'Exclusive Group');
	const heads = KIT_HEADS(ex);
	const list = pickList({ id: kitList(ctx), keys: keys.map((_, i) => i), at: (i) => keys[i], store: S, title: '',
		label: (i) => pad(i + 1), tip: (i) => `Key ${i + 1}: its key on the strip`, open: (i) => findRow(ctx, i), render: () => ctx.render(false),
		here: K.row, heads, w: heads.reduce((a, c) => a + c.w, 0) + 6 * (heads.length - 1),
		cells: (i, M) => [num(M, keys[i], 'Key', { label: '', w: 32 }), select(M, keys[i], 'Inst Number', { label: '', w: 96, labels: (v, n) => drumText(ctx, n, v.replace(/^\d+ /, '')) }),
			slider(M, keys[i], 'Tune'), slider(M, keys[i], 'Level'), slider(M, keys[i], 'Decay'), select(M, keys[i], 'Pan', { label: '', w: 46 }),
			ex ? select(M, keys[i], 'Exclusive Group', { label: '', w: 40, labels: (v) => v.replace('GROUP ', '') }) : null] });
	const used = () => keys.filter((a) => sounding(S, a)).length;
	return { id: KIT, title: 'DRUM KIT', kind: 'path', color: 'accent', watch: [...watch, ...keys.map((a) => watchStore(S, a, (q) => !q || q.name === 'Inst Number'))],
		tag: () => `${kitLabel(ctx)} · shared by its programs`,
		card: { waves: [h('b', { class: 'msname' }, kitLabel(ctx))], rows: [['Level', slider(S, P, 'OSC1 Level')], ['Sounds', h('span', {}, `${used()} of ${keys.length}`)]] },
		// (the oscillator's level at the left, the kit's keys beside it as its picture, the kit chosen in its bar)
		cols: 2, lines: [[G('Oscillator', tkit(ctx).K(P, 'OSC1 Level', 'OSC level'))]],
		picture: { title: 'Keys', tools: [kits], tall: list.h + 8, min: 160, draw: (w, hh) => {
			const f = list.fit(Math.max(1, Math.floor((w - 8) / COLUMN)));
			return h('div', { style: { width: `${w}px`, height: `${hh}px`, overflowY: 'auto' } }, f.node);
		} },
		tools: kitTools(ctx, kitNow(ctx), kitsOf(ctx)) };
}

// ------------------------------------------------------------------ PROGRAM

// a program's places: its own page, an oscillator's block ("OSC 2 › VDF"), the effects
const OWN = 'Program', FX = 'Effects';
const oscSub = (t, block) => `${oscName(t)} › ${block}`;
const oscOf = (ctx, sub) => {
	const m = /^OSC ([12]) › (.+)$/.exec(sub || '');
	return m && (blocksOf(ctx).includes(m[2]) || m[2] === KIT) ? { t: Number(m[1]) - 1, block: m[2] } : null;
};
// a block as oscillator t has it: a DRUMS program's oscillator 1 has DRUM KIT in OSC's place
const blockFor = (ctx, t, b) => (b === KIT || b === 'OSC' ? (t === 0 && drums(ctx) ? KIT : 'OSC') : b);
const progSub = (ctx) => ctx.state.sub.PROGRAM || OWN;
// the block the oscillators' pages are on: the one shown, else the one last shown
const blockNow = (ctx) => { const T = oscOf(ctx, progSub(ctx)); return T ? T.block : blocksOf(ctx).includes(ctx.state.korgBlock) || ctx.state.korgBlock === KIT ? ctx.state.korgBlock : 'OSC'; };
const progNames = (ctx) => [OWN, oscSub(0, blockFor(ctx, 0, blockNow(ctx))), oscSub(1, blockFor(ctx, 1, blockNow(ctx))), FX];
const palette = (ctx) => !!ctx.state.palette;

// the drum kits a DRUMS program chooses among, and the kit a value plays: the M1R's four; the 01R/W's two of the
// program's bank (A1 and A2, or B1 and B2); the 03R/W's the names file's list, its two in memory and then the ROM's,
// which play no kit of the map (null)
const kitNames = (ctx) => (ctx.map.korgNames || {}).kits || null;
const kitsFor = (ctx) => (kitNames(ctx) ? kitNames(ctx).length : ctx.map.hasTop('Drum Kits') ? 2 : 4);
const kitIndex = (ctx, v) => (kitNames(ctx) ? (v < kitsOf(ctx).length ? v : null)
	: ctx.map.hasTop('Drum Kits') ? Math.min(1, v) + ((korgOf(ctx).number.Program || {}).bank === 1 ? 2 : 0) : Math.min(3, v));

// what the tone pages are told (tone.js)
const knows = (ctx) => ({
	go: (t, block) => ctx.goto('PROGRAM', oscSub(t, blockFor(ctx, t, block || blockNow(ctx)))),
	goOwn: () => ctx.goto('PROGRAM', OWN),
	effects: () => ctx.goto('PROGRAM', FX),
	kitName: (v) => (kitNames(ctx) ? kitLabel(ctx, v) : kitsOf(ctx)[kitIndex(ctx, v)].name).toUpperCase(),
	kitBlock: (watch) => kitBlock(ctx, watch),
	// PALETTE's: the kits' values and names, their chooser
	kits: () => Array.from({ length: kitsFor(ctx) }, (_, v) => v),
	kitLabel: (v) => kitLabel(ctx, v),
	kitChooser: () => kitChooser(ctx),
	// the combination's timbres that play a program of the unit, and its value, for COPY FROM…: none before it is read
	timbres: () => (ctx.store.leaf(combiAt(ctx)).known ? timbres(ctx).filter((t) => !isOff(ctx, t) && !isExt(ctx, t))
		.map((t) => ({ t, v: ctx.store.get(combiAt(ctx), Tn(t, 'Program')) })) : []),
});


// the program's EFFECTS: its oscillators, or a DRUMS program's kit's keys, by where they go
const drums = (ctx) => ctx.store.text(ctx.map.top('Program'), 'Oscillator Mode') === 'DRUMS';
function programEffects(ctx) {
	const S = ctx.store, P = ctx.map.top('Program');
	if (drums(ctx)) {
		const parts = kitKeys(ctx).map((a, i) => ({ a, i })).filter(({ a }) => sounding(S, a))
			.map(({ a, i }) => ({ p: i, label: noteName(S.get(a, 'Key')), name: instText(ctx, a).replace(/^\d+ /, ''), pan: S.text(a, 'Pan') }));
		return { at: P, where: 'Program', sources: { kind: 'keys', parts, open: (i) => { ctx.goto('PROGRAM', oscSub(0, KIT)); findRow(ctx, i); } } };
	}
	const w01 = ctx.map.has(P.id, 'OSC1 Pan'), two = S.text(P, 'Oscillator Mode') === 'DOUBLE';
	return { at: P, where: 'Program', sources: { kind: 'osc', list: (two ? [0, 1] : [0]).map((t) => ({ t, pan: w01 ? `OSC${t + 1} Pan` : null, level: `OSC${t + 1} Level` })) } };
}

const base = recordPage('Program', 'program');
export const korgProgramPage = {
	...base,
	get nav() { return null; },
	navOf: (ctx) => [['PROGRAM', progNames(ctx)]],
	first: OWN,
	over: () => [[FX, 'EFFECTS']],
	// (EFFECTS and DRUM KIT on a DRUMS program: the kits too)
	reads: (ctx) => [...base.reads(ctx), ...((progSub(ctx) === FX || (oscOf(ctx, progSub(ctx)) || {}).block === KIT) && drums(ctx) && !silent(ctx) ? [kitRecord(ctx).at] : [])],
	// a place of the other kind of page, or of another block (from the history): the same oscillator and block, OSC
	// and DRUM KIT as the program's mode has them
	mapSub: (ctx, sub) => { const T = oscOf(ctx, sub); return T ? oscSub(T.t, blockFor(ctx, T.t, T.block)) : sub === OWN || sub === FX ? sub : OWN; },
	frame(ctx, sub) {
		const S = ctx.store, a = ctx.map.top('Program'), T = oscOf(ctx, sub), H = knows(ctx);
		const osc = T ? { name: oscName(T.t), sub, list: () => [0, 1].map((i) => ({ pos: '', name: oscName(i), sel: i === T.t, go: () => H.go(i, T.block) })) } : null;
		// (the kit's key strip over the chips, on DRUM KIT)
		const onKit = !!T && T.block === KIT && !palette(ctx), K = onKit ? kitStrip(ctx) : null;
		const chips = T && palette(ctx) ? null : korgChips(ctx, T ? T.t : null, H, T ? T.block : null);
		return { crumbs: [{ pos: '', name: S.leaf(a).known ? S.name(a, NAME) : '', sub: OWN }, osc,
			T ? blockCrumb(T.block, blocksFor(ctx, T.t), sub, (b) => H.go(T.t, b)) : null].filter(Boolean),
		strip: K ? [K.strip, chips] : chips, tabs: null, tree: null, heard: K ? K.heard : null,
		switches: [{ label: 'PALETTE', on: palette(ctx), title: 'Both oscillators at once, a column each', run: () => {
			ctx.state.palette = !ctx.state.palette;
			ctx.goto('PROGRAM', T ? sub : oscSub(ctx.state.toneSel || 0, blockNow(ctx)), 'replace');
		} }] };
	},
	build(ctx) {
		const sub = progSub(ctx), T = oscOf(ctx, sub), H = knows(ctx);
		if (sub === FX)
			return korgEffectsPage(ctx, programEffects(ctx));
		if (!T)
			return [korgProgram(ctx, H)];
		ctx.state.korgBlock = T.block;
		ctx.state.toneSel = T.t;
		return palette(ctx) ? korgPalette(ctx, T.t, T.block === KIT ? 'OSC' : T.block, H) : [korgOsc(ctx, T.t, T.block, H)];
	},
	// the oscillator's blocks as its views, on oscillator 1's page (the tours'); the effects' blocks on EFFECTS
	views: (ctx) => {
		if (progSub(ctx) === FX)
			return korgEffectsViews(ctx, programEffects(ctx));
		const T = oscOf(ctx, progSub(ctx));
		return T && !T.t ? blocksFor(ctx, 0).filter((b) => b !== T.block).map((b) => ({ name: b, show: () => ctx.goto('PROGRAM', oscSub(0, b)) })) : [];
	},
	title: (ctx) => base.title(ctx),
};

// ------------------------------------------------------------------ MACHINE › System

// The unit's GLOBAL mode as the global data holds it, in its own order: the master tune and key transpose, the pedals
// (the 01R/W's damper polarity; the M1R's GLOBAL has no page for it), the 01R/W's velocity and after touch curves, the
// scale.  The global data goes whole as an edit ends, the M1R's with its drum kits as read.  The MIDI channel and
// filters and the memory protects are in no message the unit takes: the channel is shown as the unit answers on it,
// the exclusive filter as the editor needs it.
const NOTES = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];
export const korgSystemReads = (ctx) => (silent(ctx) ? [] : [ctx.sys]);
export function korgSystemPage(ctx, o = {}) {
	const S = ctx.store, at = ctx.sys, U = unitOf(ctx), m1 = !ctx.map.json.bank_select, { W, V, L, G } = tkit(ctx);
	const sel = (n, w) => (ctx.map.has(at.id, n) ? select(S, at, n, { label: '', w }) : null);
	const master = sysSection('MASTER', null, G('Master', sliderRows(1, [['Tune', slider(S, at, 'Master Tune')], ['Transpose', slider(S, at, 'Key Transpose')]])));
	const midi = sysSection('MIDI', U.channel != null ? `channel ${U.channel + 1}` : null, sysGroup('Global',
		known('Channel', U.channel != null ? U.channel + 1 : null, 'The global channel, which the unit answers on (GLOBAL, MIDI): set on the unit'),
		known('Exclusive', U.silent ? null : 'ENA', 'The exclusive filter (GLOBAL, MIDI FILTERING): the editor needs ENA')));
	const keys = m1 ? null : sysSection('KEYBOARD', null, G('Curves', V(at, 'Velocity Curve', 'Velocity'), V(at, 'After Touch Curve', 'After touch')));
	const pedals = sysSection('PEDALS', null, table('Pedals', ['Assign', 'Polarity'], [['Damper', null, m1 ? null : sel('Damper Polarity', 60)],
		['Pedal 1', sel('Assignable Pedal 1', 150), null], ['Pedal 2', sel('Assignable Pedal 2', 150), null]], [64, 150, 60]));
	const names = NOTES.map((n) => `User Scale ${n}`);
	const notes = { title: 'User scale', cols: 6, h: 120, node: h('div', { class: 'palfads sysfads' },
		names.map((n, j) => h('div', { class: 'fbox' }, slider(S, at, n, { upright: true, nowheel: true, tag: NOTES[j] })))) };
	const scale = { id: 'SCALE', title: 'SCALE', tag: S.leaf(at).known ? S.text(at, 'Scale Type') : null, forms: [{ lines: [[G('Scale', W(at, 'Scale Type', 'Type'), L(at, 'Pure Type Key', 'Key', 60)), notes]] }],
		tools: [{ label: 'EQUAL', title: 'Every note of the user scale to zero', run: () => S.group(() => names.forEach((n) => S.set(at, n, 0))) }] };
	return systemOwn(ctx, [master, midi, keys, pedals, scale, o.editor || null]);
}
