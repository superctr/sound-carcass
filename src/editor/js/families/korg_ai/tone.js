// A Korg program's oscillator on tonepage.js (the M1R's and the 01R/W's): a program is what a patch is elsewhere, an
// oscillator what a tone is.  The path OSC, PITCH, VDF and VDA (on the 01R/W WS before VDF and OUTPUT after VDA, an
// oscillator's pan); what moves it after the path: the pitch MG, the VDF MG and CONTROL (the joystick and after
// touch).  On the M1R the two MGs and CONTROL are the program's, (shared); on the 01R/W a pitch MG is an oscillator's
// own and the pitch envelope the program's.  OSC's picture is the multisounds as a list; WS's the table as a curve.
// Row 2's chips: PROGRAM and an oscillator each; PALETTE, a column an oscillator; the program's own page with the
// oscillators drawn as the signal runs.  Every parameter lies in the program's one record, an oscillator's named
// OSC1 or OSC2 before the rest.
//
// A DRUMS program's oscillator 1 has its drum kit (DRUM KIT) in OSC's place.
//
// H: what pages.js knows: go(t, block) an oscillator's block shown, goOwn() the program's own page, kitBlock(watch)
// the DRUM KIT block, kitName(v) the kit a DRUMS program's value plays, kits() the values that choose a kit, kitLabel(v)
// its name, kitChooser() the kits side by side, effects() the effects' page

import { h, nameField, select, choice, live, watchStore, watchSignal, picture, signal, lfoTimeline, heldNote, previewNote, holdHandlers } from '../../ui.js';
import { slider, confirmCopy } from '../../strips.js';
import { tonePage, ownPage, itemChips } from '../../tonepage.js';
import { palettePage } from '../../palette.js';
import { kit, envKit, chipRange, toneCarry as carryTones, palCell, palFaders, palEnvelope, legend, together, sectionsOf, toneTools, blockFrom, soundTools, nameList } from '../../tonekit.js';
import { copyFrom, wholeActions, saveTool } from './copy.js';
import { pcmCount, cardSoundName } from './pcm.js';
import { metrics } from '../../theme.js';
import { view } from '../../view.js';

const COLUMN = metrics.column;
export const OSC_COLORS = ['accent', 'green'];
const MG_FORMS = { TRIANGLE: 'TRI', 'SAW UP': 'SAW-UP', 'SAW DOWN': 'SAW-DW', SQUARE: 'SQR', RANDOM: 'RND' };

// the machine: the 01R/W and the 03R/W (machine.korg01) pan an oscillator and have its own pitch MG an oscillator; the
// 01R/W has waveshaping too (its map's WS Table)
const is01 = (ctx) => !!ctx.machine.korg01;
const hasWs = (ctx) => ctx.map.has(programAt(ctx).id, 'OSC1 WS Table');
export const programAt = (ctx) => ctx.map.top('Program');
// an oscillator's parameter's name (t 0 or 1)
const O = (t, x) => `OSC${t + 1} ${x}`;
export const oscName = (t) => `OSC ${t + 1}`;
// the program's oscillator mode: 0 SINGLE, 1 DOUBLE, 2 DRUMS
export const oscMode = (ctx) => ctx.store.get(programAt(ctx), 'Oscillator Mode');
export const oscOn = (ctx, t) => t === 0 || oscMode(ctx) === 1;

// the blocks of an oscillator's page, in the pipeline's order; those the program has once
export const blocksOf = (ctx) => (is01(ctx) ? ['OSC', 'PITCH', ...(hasWs(ctx) ? ['WS'] : []), 'VDF', 'VDA', 'OUTPUT', 'PITCH MG', 'VDF MG', 'CONTROL'] : ['OSC', 'PITCH', 'VDF', 'VDA', 'PITCH MG', 'VDF MG', 'CONTROL']);
export const KIT = 'DRUM KIT';
// an oscillator's blocks as the program's mode has them
export const blocksFor = (ctx, t) => (t === 0 && oscMode(ctx) === 2 ? blocksOf(ctx).map((b) => (b === 'OSC' ? KIT : b)) : blocksOf(ctx));
const sharedOf = (ctx) => (is01(ctx) ? ['VDF MG', 'CONTROL'] : ['PITCH MG', 'VDF MG', 'CONTROL']);

// ------------------------------------------------------------------ what a block is, to copy

// an oscillator's block's parameters as [leaf, parameter] pairs, by the name after the oscillator's, so that the same
// place holds the same parameter in either oscillator; the whole oscillator's (id null) every one of its own
const GROUP = { OSC: 'OSC', PITCH: 'PITCH', WS: 'WS', VDF: 'VDF', VDA: 'VDA', OUTPUT: 'OSC', 'PITCH MG': 'PITCH MG' };
export function oscParams(ctx, t, id, at = programAt(ctx)) {
	const pre = O(t, '');
	const mine = (p) => p.name.startsWith(pre) && (!id || (p.group === `${GROUP[id]} ${t + 1}` && (id === 'OUTPUT' ? / Pan$/.test(p.name) : id !== 'OSC' || !/ Pan$/.test(p.name))));
	return ctx.map.block(at.id).params.filter(mine).sort((a, b) => (a.name.slice(pre.length) < b.name.slice(pre.length) ? -1 : 1)).map((p) => [at, p]);
}

// What INIT and COPY FROM… of a block set, as [leaf, parameter] pairs (the program at `at`): an oscillator's block's
// its own (oscParams), with what of the program it shows (the 01R/W's pitch envelope); a block both share (shared) the
// program's.  INIT (init) takes oscillator 2's values of the program's tune with it too (its interval, detune, delay)
const SHOWN = { PITCH: 'PITCH EG' }, TWO = { OSC: ['Delay Start'], PITCH: ['Interval', 'Detune'] };
export const shared = (ctx, id) => sharedOf(ctx).includes(id);
export function blockParams(ctx, t, id, at = programAt(ctx), init = false) {
	const ps = ctx.map.block(at.id).params, of = (f) => ps.filter(f).map((p) => [at, p]);
	if (shared(ctx, id))
		return of((p) => p.group === id);
	const two = init && t === 1 ? (id ? TWO[id] || [] : [...TWO.OSC, ...TWO.PITCH]) : [];
	return [...oscParams(ctx, t, id, at), ...of((p) => SHOWN[id] === p.group || two.includes(p.name))];
}

// both oscillators' values exchanged, one step to undo
export function swapOscillators(ctx) {
	const S = ctx.store, at = programAt(ctx), A = oscParams(ctx, 0, null), B = oscParams(ctx, 1, null);
	confirmCopy('Swap oscillator 1 and oscillator 2?', `Their ${A.length} parameters each; what the program has once stays.`, () => {
		const was = S.linked;
		S.linked = null;
		try {
			S.group(() => A.forEach(([, p], i) => {
				const q = B[i][1], a = S.get(at, p), b = S.get(at, q);
				S.set(at, p, b);
				S.set(at, q, a);
			}));
		} finally {
			S.linked = was;
		}
		ctx.status('Oscillators 1 and 2 swapped.');
	}, 'SWAP');
}

// ------------------------------------------------------------------ INIT and COPY FROM…

// A block's bar (id; tonekit.js toneTools): COPY FROM… the same block of another program or of the other oscillator,
// and INIT as the INIT program has it; OSC's the whole oscillator's INIT too.  A block both oscillators share is the
// program's
function oscTools(ctx, t, H) {
	const P = { at: programAt(ctx) }, o = { kind: 'PROGRAMS', first: 'OSC', word: 'OSC', one: 'an oscillator' };
	const of = (name) => toneTools(ctx, P, t, (id) => blockParams(ctx, t, id, P.at, true), (id) => copyBlock(ctx, t, id, H), name, o);
	const own = of(oscName(t)), prog = of('The program');
	return (id) => (shared(ctx, id) ? prog : own).tools(id);
}

// COPY FROM… of oscillator t's block `id` (tonekit.js blockFrom): the program being edited, the combination's timbres'
// programs (H.timbres), the unit's and LIBRARY's; beside the list the picked program's oscillators (a shared block:
// the program alone)
function copyBlock(ctx, t, id, H) {
	const S = ctx.store, one = shared(ctx, id);
	blockFrom(ctx, { common: programAt(ctx) }, t, id, { ...copyFrom(ctx, 'Program', { here: true, timbres: H.timbres }), kind: 'PROGRAMS',
		word: one ? 'PROGRAM' : 'OSCILLATORS', copyAll: !one, leaves: () => [],
		patchIn: (area) => ({ common: area, tones: one ? [area] : [0, 1].map((osc) => ({ ...area, osc })) }),
		params: (Q, i, bid) => (bid ? blockParams(ctx, i, bid, Q.common) : oscParams(ctx, i, null, Q.common)),
		on: (Q, i) => one || i === 0 || S.get(Q.common, 'Oscillator Mode') === 1,
		waves: (a) => (one ? '' : soundName(ctx, a.osc, H, a)), glance: () => '',
		name: (i) => (one ? 'PROGRAM' : oscName(i)) });
}

// Row 2's chips and the cards carried to each other (tonekit.js toneCarry): a chip onto the other, the whole
// oscillator; a block shared by both takes and carries nothing
export const oscCarry = (ctx, t, block = null) => carryTones(ctx, t, { block, params: (i, id) => oscParams(ctx, i, id), refuse: sharedOf(ctx), name: (i) => oscName(i),
	whole: (n) => `Every parameter of the oscillator (${n}); what the program has once stays.` });

// ------------------------------------------------------------------ names

// the multisound an oscillator plays, in a few words: INT's by name, a card's by its number and its name where the
// card is read; a DRUMS program's kit
export function soundName(ctx, t, H, at = programAt(ctx)) {
	const S = ctx.store, v = S.get(at, O(t, 'Multisound'));
	if (t === 0 && S.get(at, 'Oscillator Mode') === 2)
		return H.kitName(v);
	if (is01(ctx)) {
		const bank = S.get(at, O(t, 'Multisound Bank'));
		return bank ? named(`${S.text(at, O(t, 'Multisound Bank'))} ${String(v).padStart(3, '0')}`, bank === 16 ? cardSoundName(ctx, v) : '') : S.text(at, O(t, 'Multisound'));
	}
	return v < 100 ? S.text(at, O(t, 'Multisound')) : named(`CARD ${String(v - 100).padStart(2, '0')}`, cardSoundName(ctx, v - 100));
}

// ------------------------------------------------------------------ the envelopes

// an oscillator's three envelopes, by Korg's names (the 01R/W's pitch envelope the program's); tags the palette's
// faders' (short), else the segments' cards'
function envList(ctx, t, short = false) {
	const at = programAt(ctx), p = is01(ctx) ? (x) => `Pitch EG ${x}` : (x) => O(t, `Pitch EG ${x}`);
	const f = (x) => O(t, `VDF EG ${x}`), a = (x) => O(t, `VDA EG ${x}`);
	const names = short ? [null, 'AT · A', 'DT · B', 'ST · S', 'RT · R'] : [null, 'ATTACK', 'DECAY · BREAK', 'SLOPE · SUSTAIN', 'RELEASE'];
	return [
		{ id: 'PITCH', name: 'PITCH EG', color: 'accent', at, times: [p('Attack Time'), p('Decay Time'), null, p('Release Time')],
			levels: [p('Start Level'), p('Attack Level'), null, null, p('Release Level')], tnames: ['AT', 'DT', null, 'RT'],
			names: short ? ['S', 'AT · A', 'DT · ', null, 'RT · R'] : ['START', 'ATTACK', 'DECAY', null, 'RELEASE'] },
		{ id: 'VDF', name: 'VDF EG', color: 'orange', at, times: [f('Attack Time'), f('Decay Time'), f('Slope Time'), f('Release Time')],
			levels: [null, f('Attack Level'), f('Break Point'), f('Sustain Level'), f('Release Level')], tnames: ['AT', 'DT', 'ST', 'RT'], names },
		{ id: 'VDA', name: 'VDA EG', color: 'green', at, times: [a('Attack Time'), a('Decay Time'), a('Slope Time'), a('Release Time')],
			levels: [null, a('Attack Level'), a('Break Point'), a('Sustain Level'), null], tnames: ['AT', 'DT', 'ST', 'RT'], names },
	];
}
const envOf = (ctx, t, id, short) => envList(ctx, t, short).find((e) => e.id === id);

// ------------------------------------------------------------------ groups of their own

// values as rows, a name at the left of each; a rule with a word over some ({ sub }): OSC's beside its list
function rowsGroup(title, rows, cols = 4) {
	const list = rows.filter((r) => r && (r.sub || r[1]));
	const node = h('div', { class: 'korows', style: { gridTemplateColumns: 'max-content minmax(0, 1fr)' } },
		list.map((r) => (r.sub ? [h('div', { class: 'sub' }, r.sub), h('div', { class: 'sub' })] : [h('label', {}, r[0]), r[1]])));
	return { title, node, cols, h: 8 + list.reduce((a, r) => a + (r.sub ? 22 : 26), 0) };
}

// A table of like rows: a name a row and controls under the columns' heads; null cells left empty
function tableGroup(title, heads, rows, widths, h0 = 26) {
	const tmpl = widths.map((w) => `${w}px`).join(' ');
	const node = h('div', { class: 'assigns ktab', style: { gridTemplateColumns: tmpl } }, heads.map((x) => h('label', {}, x)),
		rows.map((r) => r.map((c, i) => (i ? h('div', {}, c || h('span', { class: 'none' }, '·')) : h('span', { class: 'rn' }, c)))));
	const width = widths.reduce((a, w) => a + w, 0) + 8 * (widths.length - 1);
	return { title, node, cols: Math.ceil((width + 16) / COLUMN), h: 16 + rows.length * h0 };
}

// what the velocity and the key do to an envelope's times: an amount and a sign a time, a row each
function timesGroup(ctx, t, blk) {
	const S = ctx.store, at = programAt(ctx), x = (n) => O(t, `${blk} EG Time ${n}`);
	const sw = (n) => choice(S, at, n, { label: '', cols: 3 });
	const row = (label, amount, k) => [label, slider(S, at, x(amount)), ...['Attack', 'Decay', 'Slope', 'Release'].map((s) => sw(x(`${k} ${s}`)))];
	return tableGroup('Envelope times', ['', 'Amount', 'Attack', 'Decay', 'Slope', 'Release'],
		[row('Velocity', 'Velocity Sense', 'Velocity'), row('Keyboard', 'KBD Track', 'KBD Track')], [62, 104, 66, 66, 66, 66]);
}

// ------------------------------------------------------------------ OSC's picture: the multisounds as a list

// what the list shows, by machine and oscillator: INT or CARD, the words found, the page
const lists = new Map();
const listChanged = signal();
const listOf = (ctx, t) => {
	const k = `${ctx.machine.id}:${t}`;
	if (!lists.has(k))
		lists.set(k, { card: null, find: '', page: null });
	return lists.get(k);
};
let held = null;

const named = (n, name) => (name ? `${n} ${name}` : n);

// the entries a list holds: [value, its number as shown, its name]; on the 01R/W a card's are numbers in its bank.  A
// card's as many as its header counts, where that is known, named by its table
function entries(ctx, t, card) {
	const S = ctx.store, at = programAt(ctx), p = S.param(at, O(t, 'Multisound'));
	const lo = card && !is01(ctx) ? 100 : 0, n = card ? pcmCount(ctx) : null;
	const hi = n != null ? Math.min(lo + n - 1, p.max) : is01(ctx) || card ? p.max : 99;
	const out = [];
	for (let v = lo; v <= hi; v++)
		out.push([v, String(v - lo).padStart(is01(ctx) ? 3 : 2, '0'), card ? cardSoundName(ctx, v - lo) : p.fmt.text(v)]);
	return out;
}
// a card that holds drum sounds alone says so
const noneOnCard = (ctx) => (pcmCount(ctx) === 0 ? 'The card holds no multisounds' : null);
// whether an oscillator plays a card's multisound
function onCard(ctx, t) {
	const S = ctx.store, at = programAt(ctx);
	return is01(ctx) ? S.get(at, O(t, 'Multisound Bank')) === 16 : S.get(at, O(t, 'Multisound')) >= 100;
}

// the list's tools: INT and CARD as a switch, the words looked for
function listTools(ctx, t) {
	const L = listOf(ctx, t), S = ctx.store, card = () => L.card ?? onCard(ctx, t);
	const sw = (label, on) => h('span', { class: card() === on ? 'on' : null, onclick: () => { L.card = on; L.page = null; listChanged.emit(); } }, label);
	return [live([watchSignal(listChanged), watchStore(S, programAt(ctx), (q) => !q || /Multisound/.test(q.name))], () => h('div', { class: 'envsw' }, sw('INT', false), sw('CARD', true))),
		h('input', { type: 'text', class: 'find', placeholder: 'Find', value: L.find, spellcheck: 'false',
			oninput: (e) => { L.find = e.value || ''; L.page = null; listChanged.emit(); } })];
}

// The list itself in w by hh: number and name in columns, a page of them at a time (the arrows at its foot where
// they are more); the chosen one lit.  A press chooses one and, held, sounds a note until it is let go.
function multisoundList(ctx, t, w, hh) {
	const S = ctx.store, at = programAt(ctx), L = listOf(ctx, t);
	held = held || heldNote(ctx.midi);
	const card = () => L.card ?? onCard(ctx, t);
	return nameList(w, hh, { watch: [watchStore(S, at, (q) => !q || /Multisound/.test(q.name)), watchSignal(listChanged)], at: L, turned: () => listChanged.emit(), held,
		entries: () => { const find = L.find.trim().toLowerCase(); return entries(ctx, t, card()).filter(([, n, name]) => !find || name.toLowerCase().includes(find) || n.includes(find)); },
		cur: () => (card() === onCard(ctx, t) ? S.get(at, O(t, 'Multisound')) : null), empty: () => (card() && !L.find.trim() ? noneOnCard(ctx) : null),
		pick: (v) => S.group(() => {
			if (is01(ctx))
				S.set(at, O(t, 'Multisound Bank'), card() ? 16 : 0);
			S.set(at, O(t, 'Multisound'), v);
		}),
		channel: () => ctx.store.unit.channel ?? 0, key: () => previewNote('tone') });
}

// ------------------------------------------------------------------ WS's picture: the table and the level

// A table drawn in the square side at x0, y0: its frame, the axes and the straight line, under() what lies over them
// and under the curve, then the curve in colour c (none for a table out of the list: its number in the middle)
function wsFace(g, curves, v, x0, y0, side, c, o = {}) {
	const mid = y0 + side / 2, cv = curves && curves.curves[v];
	g.rect(x0, y0, side, side, { fill: 'none', stroke: 'line2' });
	g.line(x0, mid, x0 + side, mid, { stroke: 'line' });
	g.line(x0 + side / 2, y0, x0 + side / 2, y0 + side, { stroke: 'line' });
	g.line(x0, y0 + side, x0 + side, y0, { stroke: 'line2', dash: '3,3' });
	if (o.under)
		o.under();
	if (cv)
		g.path('M' + cv.map((u, i) => `${(x0 + i / (cv.length - 1) * side).toFixed(1)},${(mid - u * side / 2).toFixed(1)}`).join(' L'), { fill: 'none', stroke: c, width: o.width || 1.8, join: 'round' });
	else
		g.text(x0 + side / 2, mid + 4, String(v), { size: 11, font: 'mono', fill: 'dim', anchor: 'middle' });
}

// The store as WS's table's controls see it: a table chosen (an edit, not an undo) turns WS on with it in the same
// step, as the unit's own choice of a table does, so that an undo puts both back
const wsStore = (S) => new Proxy(S, { get: (T, k) => (k === 'set'
	? (at, n, v, history = true, force = false) => {
		const p = T.param(at, n);
		if (!history || !/ WS Table$/.test(p.name))
			return T.set(at, n, v, history, force);
		T.group(() => {
			T.set(at, p, v, history, force);
			T.set(at, p.name.replace(/Table$/, 'Switch'), 0);
		});
	}
	: typeof T[k] === 'function' ? T[k].bind(T) : T[k]) });

// WS's table as a picker (its number and name; the wheel, a drag or the keys step it) between − and + (the table
// before and after, none past the ends), whose click opens the tables drawn: a grid in the unit's order, the current
// one lit, a click on one chooses it and closes it; as many columns as the window holds.  Each choice turns WS on
// with it (wsStore), one step to undo, the unit set at once.  o.label the label over it, o.w the box's width, o.bare
// the box alone (a card's)
const WS_CELL = { w: 112, side: 56 };
function wsTable(ctx, at, name, o = {}) {
	const S = ctx.store, W = wsStore(S), curves = ctx.map.korgWs;
	const open = curves ? (box) => {
		const p = S.param(at, name), cur = S.get(at, name);
		const cols = Math.max(1, Math.min(10, Math.floor((window.innerWidth - 24) / WS_CELL.w)));
		let d = null;
		const cell = (v) => {
			const on = v === cur;
			return h('div', { class: `wscell${on ? ' sel' : ''}`, reveal: on || null, title: `${String(v).padStart(2, '0')} ${p.fmt.text(v)}`,
				onclick: () => { W.set(at, name, v); d.close(); } },
			picture({ w: WS_CELL.w - 8, h: WS_CELL.side + 4, draw: (g) => wsFace(g, curves, v, (WS_CELL.w - 8 - WS_CELL.side) / 2, 2, WS_CELL.side, on ? 'white' : 'orange', { width: 1.4 }) }),
			h('div', { class: 'wsn' }, h('b', {}, String(v).padStart(2, '0')), h('span', {}, p.fmt.text(v))));
		};
		d = view.drop(box, () => [h('div', { class: 'wsgrid', style: { gridTemplateColumns: `repeat(${cols}, ${WS_CELL.w}px)` } },
			Array.from({ length: p.max - p.min + 1 }, (_, i) => cell(p.min + i)))], { cls: 'wsdrop', width: cols * WS_CELL.w + 12 });
	} : null;
	const step = (d) => live(watchStore(S, at, (q) => !q || q.name === name), () => {
		const p = S.param(at, name), v = S.get(at, name), to = Math.max(p.min, Math.min(p.max, v + d));
		return h('button', { disabled: to === v || null, title: d < 0 ? 'The table before' : 'The table after', onclick: () => W.set(at, name, to) }, d < 0 ? '−' : '+');
	});
	const box = select(W, at, name, { label: '', ...(o.w ? { w: o.w } : {}), ...(o.nowheel ? { nowheel: true } : {}), ...(open ? { open } : {}) });
	if (o.bare)
		return box;
	return h('div', { class: 'ctl' }, o.label ? h('label', {}, o.label) : null, h('div', { class: 'wsstep' }, step(-1), box, step(1)));
}

// The 01R/W's waveshaping (maps/ws_01rw.json, a curve a table): the table's curve, input across and output up, the
// part of it the level reaches lit (at the start and held at the sustain); beside it the level over time
function wsPicture(ctx, t, w, hh) {
	const S = ctx.store, at = programAt(ctx), x = (n) => O(t, `WS ${n}`), curves = ctx.map.korgWs;
	return picture({ w, h: hh, cls: 'env', watch: watchStore(S, at, (q) => !q || /WS /.test(q.name)), draw: (g) => {
		const T = 12, B = 18, side = Math.max(40, Math.min(hh - T - B, w * 0.42)), x0 = 40, y0 = T, mid = y0 + side / 2;
		const on = S.get(at, x('Switch')) === 0, c = on ? 'orange' : 'faint';
		const reach = (l, op) => { const r = side / 2 * l / 99; g.rect(x0 + side / 2 - r, y0, 2 * r, side, { fill: c, opacity: op, stroke: 'none' }); };
		wsFace(g, curves, S.get(at, x('Table')), x0, y0, side, c, { under: () => {
			reach(S.get(at, x('EG Start Level')), 0.07);
			reach(S.get(at, x('EG Sustain Level')), 0.1);
		} });
		g.text(x0 + side / 2, y0 + side + 13, 'IN', { size: 9, fill: 'dim', anchor: 'middle' });
		g.text(x0 - 8, mid + 3, 'OUT', { size: 9, fill: 'dim', anchor: 'end' });
		// the level over time: from the start to the sustain over the decay time
		const ex = x0 + side + 60, ew = w - ex - 14, Y = (l) => y0 + side - l / 99 * side;
		if (ew < 120)
			return;
		const s = S.get(at, x('EG Start Level')), u = S.get(at, x('EG Sustain Level')), xd = ex + ew * (0.04 + 0.6 * S.get(at, x('EG Decay Time')) / 99);
		for (const l of [0, 50, 99]) {
			g.line(ex, Y(l), ex + ew, Y(l), { stroke: 'line2', dash: '3,3' });
			g.text(ex - 6, Y(l) + 3, String(l), { size: 9, fill: 'faint', font: 'mono', anchor: 'end' });
		}
		g.path(`M${ex},${Y(s)} L${xd},${Y(u)} L${ex + ew},${Y(u)} L${ex + ew},${Y(0)} L${ex},${Y(0)} Z`, { fill: c, opacity: 0.12, stroke: 'none' });
		g.path(`M${ex},${Y(s)} L${xd},${Y(u)} L${ex + ew},${Y(u)}`, { fill: 'none', stroke: c, width: 2 });
		// the nodes dragged, one step to undo a drag: the start up and down its level, the sustain's sideways the decay
		// time and up and down its level
		const drag = (time, level) => {
			let from = null;
			return {
				down: (e) => {
					if (e.button !== 0)
						return false;
					from = { t: time ? S.get(at, x(time)) : 0, l: S.get(at, x(level)) };
					S.begin();
					return true;
				},
				move: (e) => {
					if (!from)
						return;
					if (time)
						S.set(at, x(time), Math.max(0, Math.min(99, Math.round(from.t + e.dx / (0.6 * ew) * 99))));
					S.set(at, x(level), Math.max(0, Math.min(99, Math.round(from.l - e.dy / side * 99))));
				},
				up: () => {
					from = null;
					S.end();
				},
			};
		};
		g.circle(ex, Y(s), 4.5, { fill: c, stroke: 'well', width: 1.2, cursor: 'grab' }).on = drag(null, 'EG Start Level');
		g.circle(xd, Y(u), 4.5, { fill: c, stroke: 'well', width: 1.2, cursor: 'grab' }).on = drag('EG Decay Time', 'EG Sustain Level');
		g.text(ex + 2, y0 + side + 13, 'KEY ON', { size: 9, fill: 'dim' });
		g.text(ex + ew, y0 + side + 13, 'SHAPING LEVEL', { size: 9, fill: 'dim', anchor: 'end' });
	} });
}

// ------------------------------------------------------------------ the movers

// an MG's wave from key on: its delay (and on the 01R/W's pitch MG its fade in) dragged; prefix its parameters'
const mgTiming = (S, at, prefix, fade) => ({
	get: () => ({ offKey: false, fadeIn: true, delay: S.get(at, `${prefix}Delay`), fade: fade ? S.get(at, `${prefix}Fade In`) : 0, off: 0, noFade: !fade }),
	set: (k, v) => { const n = k === 'delay' ? `${prefix}Delay` : `${prefix}Fade In`; if (k === 'delay' || fade) S.set(at, n, Math.max(0, Math.min(99, v))); },
});
const mgPicture = (S, at, prefix, color, fade) => (w, hh) => lfoTimeline(S, at, prefix, { w, h: hh, color, forms: MG_FORMS,
	names: { 'Wave Form': 'Waveform', Rate: 'Frequency' }, timing: mgTiming(S, at, prefix, fade) });

// the blocks a source's depths reach (CONTROL's wires), by the parameter's name
const CONTROL_TO = [[/Pitch( Bend| Bend Range)?$/, 'PITCH'], [/VDF (Cutoff|Sweep Int)$/, 'VDF'], [/VDA Amplitude$/, 'VDA']];

// The M1R's CONTROL: the joystick's directions and after touch as rows against what each moves; the 01R/W's: the
// bends and the cutoff and amplitude by after touch (the MGs' own depths are in their sections)
function controlRows(ctx) {
	if (is01(ctx))
		return { heads: ['', 'Pitch', 'VDF cutoff', 'VDA'], rows: [
			['Joystick ◀ ▶', 'Joy Stick Pitch Bend Range', 'Joy Stick VDF Sweep Int', null],
			['After touch', 'After Touch Pitch Bend Range', 'After Touch VDF Cutoff', 'After Touch VDA Amplitude']] };
	return { heads: ['', 'Pitch', 'Pitch MG', 'MG frequency', 'VDF cutoff', 'VDF MG', 'MG frequency', 'VDA'], rows: [
		['Joystick ◀ ▶', 'Joy Stick Pitch Bend', null, null, 'Joy Stick VDF Sweep Int', null, null, null],
		['Joystick ▲', null, 'Joy Stick Pitch MG Int', 'Joy Stick Pitch MG Frequency', null, null, null, null],
		['Joystick ▼', null, null, null, null, 'Joy Stick VDF MG Int', 'Joy Stick VDF MG Frequency', null],
		['After touch', 'After Touch Pitch', 'After Touch Pitch MG', null, 'After Touch VDF Cutoff', 'After Touch VDF MG', null, 'After Touch VDA Amplitude']] };
}
const deep = (S, at, n) => { const p = S.param(at, n); return S.get(at, p) !== (p.fmt.center ?? (p.min < 0 ? 0 : p.min)); };

function movers(ctx, t, watch, tools) {
	const S = ctx.store, at = programAt(ctx), { K, T, W, L, G, lines } = kit(ctx);
	const sl = (n) => slider(S, at, n);
	// an MG's oscillators: whether this one is among them
	const moves = (sel) => [0, 1, 2, 3][S.get(at, sel)] & (t + 1);
	const mg = (id, title, pre, color, to, shared, extra = [], fade = false) => ({
		id, title, kind: 'mod', color, wire: color, shared: shared ? 'oscillators' : null, watch, to: () => (to() ? [id === 'VDF MG' ? 'VDF' : 'PITCH'] : []),
		tag: () => `${S.text(at, `${pre}Waveform`)} · frequency ${S.text(at, `${pre}Frequency`)}`,
		card: { rows: [['Wave', select(S, at, `${pre}Waveform`, { label: '' })], ['Frequency', sl(`${pre}Frequency`)], ['Intensity', sl(`${pre}Intensity`)],
			...(ctx.map.has(at.id, `${pre}OSC Select`) ? [['Moves', live(watchStore(S, at), () => h('b', {}, S.text(at, `${pre}OSC Select`)))]] : [])] },
		lines: lines([G('Wave', L(at, `${pre}Waveform`, 'Waveform', 110), K(at, `${pre}Frequency`, 'Frequency'), T(at, `${pre}Key Sync`, 'Key sync')),
			G('Depth', K(at, `${pre}Intensity`, 'Intensity'), K(at, `${pre}Delay`, 'Delay'), fade ? K(at, `${pre}Fade In`, 'Fade in') : null),
			ctx.map.has(at.id, `${pre}OSC Select`) ? G('Moves', W(at, `${pre}OSC Select`, 'Oscillator')) : null], ...extra),
		picture: { title: 'Wave from key on', tall: 380, min: 150, draw: mgPicture(S, at, pre, color, fade) }, tools: tools(id) });
	const out = [];
	if (is01(ctx)) {
		const pre = O(t, 'Pitch MG ');
		out.push(mg('PITCH MG', `PITCH MG ${t + 1}`, pre, 'accent', () => deep(S, at, `${pre}Intensity`), false,
			[[G('Frequency by', K(at, `${pre}Frequency KBD Track`, 'Keyboard'), K(at, `${pre}Frequency by AT+JS`, 'AT + joystick')),
				G('Intensity by', K(at, `${pre}Intensity by After Touch`, 'After touch'), K(at, `${pre}Intensity by Joy Stick`, 'Joystick ▲'))]], true));
		out.push(mg('VDF MG', 'VDF MG', 'VDF MG ', 'orange', () => moves('VDF MG OSC Select'), true,
			[[G('Intensity by', K(at, 'After Touch VDF MG Int', 'After touch'), K(at, 'Joy Stick VDF MG Int', 'Joystick ▼'))]]));
	} else {
		out.push(mg('PITCH MG', 'PITCH MG', 'Pitch MG ', 'accent', () => moves('Pitch MG OSC Select'), true));
		out.push(mg('VDF MG', 'VDF MG', 'VDF MG ', 'orange', () => moves('VDF MG OSC Select'), true));
	}
	const C = controlRows(ctx);
	const cells = (r) => [r[0], ...r.slice(1).map((n) => (n ? slider(S, at, n) : null))];
	const widths = [96, ...C.heads.slice(1).map(() => (is01(ctx) ? 120 : 92))];
	out.push({ id: 'CONTROL', title: 'CONTROL', kind: 'mod', wire: 'dim', shared: 'oscillators', watch,
		to: () => [...new Set(C.rows.flatMap((r) => r.slice(1).filter((n) => n && deep(S, at, n)).map((n) => (CONTROL_TO.find(([re]) => re.test(n)) || [])[1]).filter(Boolean)))],
		tag: 'the joystick and after touch',
		card: { lines: () => C.rows.map((r) => {
			const on = r.slice(1).map((n, i) => (n && deep(S, at, n) ? C.heads[i + 1] : null)).filter(Boolean);
			return [{ 'Joystick ◀ ▶': '◀▶', 'Joystick ▲': '▲', 'Joystick ▼': '▼', 'After touch': 'AT' }[r[0]], on.length ? on.join(' · ') : 'off', !on.length];
		}) },
		lines: [[tableGroup('What each moves', C.heads, C.rows.map(cells), widths)]], tools: tools('CONTROL') });
	return out;
}

// ------------------------------------------------------------------ an oscillator's page

// The tone page of oscillator t, block shown; H as the file's head says
export function korgOsc(ctx, t, block, H) {
	const S = ctx.store, at = programAt(ctx), { K, T, W, L, V, G, lines } = kit(ctx);
	const watch = [watchStore(S, at)];
	const two = t === 1, drums = t === 0 && oscMode(ctx) === 2, x = (n) => O(t, n);
	const sl = (n) => slider(S, at, n);
	const has = (n) => ctx.map.has(at.id, n);
	const { envPicture, envThumb } = envKit(ctx, envList(ctx, t));
	const tools = oscTools(ctx, t, H);
	const octave = () => choice(S, at, x('Octave'), { label: '', cols: S.param(at, x('Octave')).fmt.labels.length });
	// the oscillator's multisound in the waves' box: its bank and number small before its name; a click lists its
	// bank's, a press there choosing one and, held, sounding it (a drum kit's oscillator names its kit)
	const pickSound = (e) => {
		e.stopPropagation();
		const card = onCard(ctx, t), p = O(t, 'Multisound');
		held = held || heldNote(ctx.midi);
		const d = view.dialog(() => [h('h3', {}, 'Choose the multisound'),
			card && pcmCount(ctx) === 0 ? h('p', { class: 'hint' }, noneOnCard(ctx)) : null,
			h('div', { class: 'wavelist' }, entries(ctx, t, card).map(([v, n, name]) => h('div', { class: 'it' + (v === S.get(at, p) ? ' sel' : ''), key: String(v), reveal: v === S.get(at, p),
				...holdHandlers(() => { S.set(at, p, v); held.press(() => ctx.store.unit.channel ?? 0, previewNote('tone'), 200); d.update(); }, () => held.release()) },
			h('span', { class: 'n' }, n), h('span', {}, name || '—')))),
			h('div', { class: 'grid', style: { marginTop: '10px' } }, h('span', { style: { flex: 1 } }), h('button', { onclick: () => d.close() }, 'Close'))], { cls: 'wide', onClose: () => held.stop() });
	};
	// (a 01R/W's multisound by its bank: a card's by its number, as the list shows it; a card's as many as its header
	// counts, where that is known, and the one chosen, the M1R's INT ones before them.  Keyed by the bank and the count,
	// so that the picker is made anew with its labels and values)
	const only = () => {
		if (pcmCount(ctx) == null)
			return undefined;
		const v = S.get(at, x('Multisound')), out = [...(is01(ctx) ? [] : entries(ctx, t, false)), ...entries(ctx, t, true)].map(([w]) => w);
		return out.includes(v) ? out : [...out, v].sort((p, q) => p - q);
	};
	// (the M1R's card multisounds, 100 on, as CARD and their number, and their names where the card is read)
	const cardLabels = (l, i) => (i < 100 ? l : named(`CARD ${String(i - 100).padStart(2, '0')}`, cardSoundName(ctx, i - 100)));
	const msSelect = () => {
		if (!is01(ctx))
			return pcmCount(ctx) == null ? select(S, at, x('Multisound'), { label: '', labels: cardLabels })
				: h('div', { key: `ms:${pcmCount(ctx)}` }, select(S, at, x('Multisound'), { label: '', labels: cardLabels, only: only() }));
		return live(watchStore(S, at, (q) => !q || /Multisound/.test(q.name)), () => (onCard(ctx, t)
			? h('div', { key: pcmCount(ctx) == null ? 'card' : `card:${pcmCount(ctx)}` }, select(S, at, x('Multisound'), { label: '', labels: (l, i) => named(`CARD ${String(i).padStart(3, '0')}`, cardSoundName(ctx, i)), only: only() }))
			: h('div', { key: 'int' }, select(S, at, x('Multisound'), { label: '' }))));
	};
	const soundBox = () => live(watchStore(S, at, (q) => !q || /Multisound|Oscillator Mode/.test(q.name)), () => {
		if (drums)
			return h('b', { class: 'msname' }, soundName(ctx, t, H));
		const card = onCard(ctx, t), e = entries(ctx, t, card).find(([v]) => v === S.get(at, O(t, 'Multisound'))) || [0, '', ''];
		return h('button', { class: 'wavebtn wbox', title: 'Choose the multisound', onclick: pickSound }, h('small', {}, `${card ? 'CARD' : 'INT'} ${e[1]}`), h('span', {}, e[2]), h('span', { class: 'dd' }, '▾'));
	});
	// (the 01R/W's pitch envelope is the program's)
	const pitchEnv = is01(ctx) ? { ...envPicture('PITCH'), title: 'Envelope (shared by the oscillators)' } : envPicture('PITCH');
	const tune = [['Octave', octave()], two ? ['Interval', sl('Interval')] : null, two ? ['Detune', sl('Detune')] : null];
	const blocks = [
		{ id: 'OSC', title: 'OSC', kind: 'path', color: OSC_COLORS[t], watch, tag: () => soundName(ctx, t, H),
			card: { waves: [soundBox()], rows: [['Level', sl(x('Level'))], ...(two ? [['Delay', sl('Delay Start')]] : [])] },
			cols: 4, lines: [[rowsGroup('Oscillator', [['Multisound', msSelect()], ['Level', sl(x('Level'))], two ? ['Delay', sl('Delay Start')] : null,
				{ sub: 'Tune' }, ...tune])]],
			picture: { title: 'Multisounds', tools: listTools(ctx, t), wrap: true, tall: 520, min: 200, draw: (w, hh) => multisoundList(ctx, t, w, hh) }, tools: tools('OSC') },
		{ id: 'PITCH', title: 'PITCH', kind: 'path', color: 'accent', watch, tag: () => [S.text(at, x('Octave')), two ? `interval ${S.text(at, 'Interval')} · detune ${S.text(at, 'Detune')}` : null].filter(Boolean).join(' · '),
			card: { rows: [['Octave', select(S, at, x('Octave'), { label: '' })], ...(two ? [['Interval', sl('Interval')], ['Detune', sl('Detune')]] : []),
				...(has(x('Pitch EG Intensity')) ? [['EG int', sl(x('Pitch EG Intensity'))]] : [])], thumb: envThumb('PITCH') },
			lines: lines([G('Tune', W(at, x('Octave'), 'Octave'), two ? K(at, 'Interval', 'Interval') : null, two ? K(at, 'Detune', 'Detune') : null,
				has(x('Pitch EG Intensity')) ? K(at, x('Pitch EG Intensity'), 'EG intensity') : null),
			G(is01(ctx) ? 'Envelope by velocity (shared)' : 'Envelope by velocity', K(at, is01(ctx) ? 'Pitch EG Level Velocity Sense' : x('Pitch EG Level Velocity Sense'), 'Level'),
				K(at, is01(ctx) ? 'Pitch EG Time Velocity Sense' : x('Pitch EG Time Velocity Sense'), 'Time'))]),
			picture: pitchEnv, tools: tools('PITCH') },
	];
	if (hasWs(ctx))
		blocks.push({ id: 'WS', title: 'WS', kind: 'path', color: 'orange', watch, tag: () => (S.get(at, x('WS Switch')) ? 'off' : S.text(at, x('WS Table'))),
			card: { rows: [['Table', wsTable(ctx, at, x('WS Table'), { bare: true })], ['Start', sl(x('WS EG Start Level'))], ['Sustain', sl(x('WS EG Sustain Level'))]] },
			lines: lines([G('Wave shaping', W(at, x('WS Switch'), 'Switch'), { ...L(at, x('WS Table'), 'Table', 188), node: wsTable(ctx, at, x('WS Table'), { label: 'Table', w: 140 }) }, K(at, x('WS Velocity Sense'), 'Velocity')),
				G('Level over time', K(at, x('WS EG Start Level'), 'Start'), K(at, x('WS EG Decay Time'), 'Decay time'), K(at, x('WS EG Sustain Level'), 'Sustain'))]),
			picture: { title: 'Table and level', tall: 360, min: 180, draw: (w, hh) => wsPicture(ctx, t, w, hh) }, tools: tools('WS') });
	const track = (blk, what) => (has(x(`${blk} KBD Track Mode`))
		? G('Keyboard tracking', W(at, x(`${blk} KBD Track Mode`), 'Mode'), V(at, x(`${blk} KBD Track Key`), 'Key'), K(at, x(blk === 'VDF' ? 'VDF Cutoff KBD Track' : 'VDA Amp KBD Track'), what))
		: G('Keyboard tracking', V(at, x(`${blk} KBD Track Center`), 'Center key'), K(at, x(blk === 'VDF' ? 'VDF Cutoff KBD Track' : 'VDA Amp KBD Track'), what)));
	blocks.push(
		{ id: 'VDF', title: 'VDF', kind: 'path', color: 'orange', watch, tag: () => `cutoff ${S.text(at, x('VDF Cutoff'))}${has(x('Emphasis Intensity')) ? ` · emphasis ${S.text(at, x('Emphasis Intensity'))}` : ''}`,
			card: { rows: [['Cutoff', sl(x('VDF Cutoff'))], has(x('Emphasis Intensity')) ? ['Emphasis', sl(x('Emphasis Intensity'))] : ['EG int', sl(x('VDF EG Intensity'))]], thumb: envThumb('VDF') },
			lines: has(x('Emphasis Intensity'))
				? lines([G('Emphasis', K(at, x('Emphasis Intensity'), 'Intensity'), K(at, x('Emphasis Velocity Sense'), 'Velocity')),
					G('Filter', K(at, x('VDF Cutoff'), 'Cutoff'), K(at, x('VDF EG Intensity'), 'EG intensity'), K(at, x('VDF EG Intensity Velocity Sense'), 'Velocity')), track('VDF', 'Intensity')],
				[timesGroup(ctx, t, 'VDF')])
				: lines([G('Filter', K(at, x('VDF Cutoff'), 'Cutoff'), K(at, x('VDF EG Intensity'), 'EG intensity')), track('VDF', 'Cutoff'),
					G('Velocity', K(at, x('VDF EG Intensity Velocity Sense'), 'EG intensity'))], [timesGroup(ctx, t, 'VDF')]),
			picture: envPicture('VDF'), tools: tools('VDF') },
		{ id: 'VDA', title: 'VDA', kind: 'path', color: 'green', watch, tag: () => `velocity ${S.text(at, x('VDA Amp Velocity Sense'))}`,
			card: { rows: [['Velocity', sl(x('VDA Amp Velocity Sense'))], ['Keyboard', sl(x('VDA Amp KBD Track'))]], thumb: envThumb('VDA') },
			lines: lines([G('Velocity', K(at, x('VDA Amp Velocity Sense'), 'Amplitude')), track('VDA', has(x('VDA KBD Track Mode')) ? 'Intensity' : 'Amplitude')], [timesGroup(ctx, t, 'VDA')]),
			picture: envPicture('VDA'), tools: tools('VDA') });
	if (is01(ctx))
		blocks.push({ id: 'OUTPUT', title: 'OUTPUT', kind: 'path', watch, tag: () => `to ${S.text(at, x('Pan'))}`,
			card: { rows: [['Pan', select(S, at, x('Pan'), { label: '' })]] },
			lines: lines([G('To the effects', L(at, x('Pan'), 'Pan', 90))]), tools: tools('OUTPUT') });
	blocks.push(...movers(ctx, t, watch, tools));
	if (drums)
		blocks[0] = H.kitBlock(watch);
	return tonePage({ key: `tone:${ctx.machine.id}`, blocks, selected: block, choose: (id) => H.go(t, id), again: () => ctx.render(false), carry: oscCarry(ctx, t, block) });
}

// Row 2: PROGRAM (its own values), then a chip an oscillator: its name, its multisound (a DRUMS program's kit), its
// level small; oscillator 2 dimmed but in DOUBLE
export function korgChips(ctx, t, H, block = null) {
	const S = ctx.store, at = programAt(ctx);
	return itemChips({ label: 'PROGRAM', name: S.name(at, 10), sel: t == null, go: () => H.goOwn() },
		[0, 1].map((i) => ({ label: oscName(i), sel: i === t, on: oscOn(ctx, i),
			text: live(watchStore(S, at), () => h('span', {}, soundName(ctx, i, H))),
			range: chipRange(S, at, O(i, 'Level'), () => [0, S.get(at, O(i, 'Level')) / 99], OSC_COLORS[i]),
			go: () => H.go(i) })), oscCarry(ctx, t, block));
}

// ------------------------------------------------------------------ the program's own page

// The two oscillators as the signal runs: a lane each through the path's boxes (a box opens its block), the lanes
// meeting at EFFECTS (which opens the effects); what moves them dashed under the boxes they reach, a dotted wire up
// to each oscillator it is set to.  At its own size in the middle of w by hh, larger where it has room
const SIG = { w: 760, h: 230 };
function signalPicture(ctx, H, w, hh) {
	const S = ctx.store, at = programAt(ctx), path = is01(ctx) ? ['OSC', ...(hasWs(ctx) ? ['WS'] : []), 'VDF', 'VDA'] : ['OSC', 'VDF', 'VDA'];
	return picture({ w, h: hh, cls: 'struct', title: 'A box opens its block', watch: watchStore(S, at), draw: (g) => {
		const k = Math.min(1.3, w / SIG.w, hh / SIG.h), ox = (w - SIG.w * k) / 2, oy = (hh - SIG.h * k) / 2;
		const X = (v) => ox + v * k, Y = (v) => oy + v * k, n = path.length, L = 82, R = 230, lane = 58, T = 16, bw = 84, bh = 26;
		const cx = (c) => L + (c + 0.5) * (SIG.w - L - R) / n, cy = (i) => T + (i + 0.5) * lane, bus = SIG.w - R + 96, my = T + 2 * lane + 36;
		const wire = (d, o = 1, dash = null, c = 'dim') => g.path(d, { fill: 'none', stroke: c, width: 1.4, opacity: o, dash, join: 'round' });
		const tip = (x, y, o = 1, c = 'dim') => g.path(`M${X(x) - 6},${Y(y) - 3.5} L${X(x) - 6},${Y(y) + 3.5} L${X(x)},${Y(y)} Z`, { fill: c, stroke: 'none', opacity: o });
		const box = (x, y, label, c, go, o = {}) => {
			const r = g.rect(X(x - bw / 2), Y(y - bh / 2), bw * k, bh * k, { rx: 4, fill: 'pane2', stroke: c, width: 1.4, dash: o.dash ? '4,3' : null, opacity: o.off ? 0.4 : 1, cursor: 'pointer', role: 'opens' });
			r.on = { click: go };
			g.text(X(x), Y(y) + 3.5, label, { size: 10 * Math.min(1.2, k), weight: 'bold', anchor: 'middle', fill: 'text', opacity: o.off ? 0.4 : 1, role: 'over' });
		};
		const P = (x1, y1, x2, y2) => `M${X(x1)},${Y(y1)} L${X(x2)},${Y(y2)}`;
		for (const i of [0, 1]) {
			const on = oscOn(ctx, i), o = on ? 1 : 0.4, c = OSC_COLORS[i];
			g.circle(X(14), Y(cy(i)), 4 * k, { fill: on ? c : 'none', stroke: c });
			g.text(X(24), Y(cy(i)) + 3.5, oscName(i), { size: 10 * Math.min(1.2, k), weight: 'bold', fill: on ? 'text' : 'faint' });
			path.forEach((b, j) => {
				box(cx(j), cy(i), b, c, () => H.go(i, b), { off: !on });
				if (j) {
					wire(P(cx(j - 1) + bw / 2, cy(i), cx(j) - bw / 2 - 6, cy(i)), o);
					tip(cx(j) - bw / 2, cy(i), o);
				}
			});
			wire(P(cx(n - 1) + bw / 2, cy(i), bus, cy(i)), o);
			const to = is01(ctx) ? S.text(at, O(i, 'Pan')) : 'A+B';
			g.rect(X(cx(n - 1) + bw / 2 + 18), Y(cy(i) - 9), 50 * k, 18 * k, { rx: 9 * k, fill: 'well', stroke: 'line2', opacity: o });
			g.text(X(cx(n - 1) + bw / 2 + 43), Y(cy(i)) + 3.5, to, { size: 9.5, font: 'mono', fill: 'dim', anchor: 'middle', opacity: o });
		}
		const ey = (cy(0) + cy(1)) / 2;
		wire(P(bus, cy(0), bus, cy(1)));
		wire(P(bus, ey, bus + 30, ey));
		tip(bus + 36, ey);
		const e = g.rect(X(bus + 36), Y(ey - 15), 100 * k, 30 * k, { rx: 4, fill: 'pane2', stroke: 'green', width: 1.4, cursor: 'pointer', role: 'opens' });
		e.on = { click: () => H.effects() };
		g.text(X(bus + 86), Y(ey) + 3.5, 'EFFECTS', { size: 10 * Math.min(1.2, k), weight: 'bold', anchor: 'middle', fill: 'text', role: 'over' });
		// the movers, under the block they reach, each wired to the oscillators it is set to
		const sel = (n) => [0, 1, 2, 3][S.get(at, n)];
		const movers = [
			{ name: 'PITCH MG', at: 'OSC', id: 'PITCH MG', c: 'accent', to: is01(ctx) ? [0, 1].filter((i) => deep(S, at, O(i, 'Pitch MG Intensity'))) : [0, 1].filter((i) => sel('Pitch MG OSC Select') & (i + 1)) },
			{ name: 'VDF MG', at: 'VDF', id: 'VDF MG', c: 'orange', to: [0, 1].filter((i) => sel('VDF MG OSC Select') & (i + 1)) },
			{ name: 'CONTROL', at: 'VDA', id: 'CONTROL', c: 'dim', to: [0, 1] }];
		for (const m of movers) {
			const c2 = path.indexOf(m.at), xx = cx(c2) - bw / 2 - 10;
			box(cx(c2), my, m.name, m.c, () => H.go(0, m.id), { dash: true });
			if (m.to.length)
				wire(`M${X(cx(c2) - bw / 2)},${Y(my)} L${X(xx)},${Y(my)} L${X(xx)},${Y(cy(m.to[0]) + 7)}`, 1, '2,3', m.c);
			for (const i of m.to) {
				wire(P(xx, cy(i) + 7, cx(c2) - bw / 2 - 5, cy(i) + 7), 1, '2,3', m.c);
				tip(cx(c2) - bw / 2, cy(i) + 7, 1, m.c);
			}
		}
	} });
}

// PROGRAM (its name; COPY FROM… and INIT of the whole program in its bar), PLAY (assign and hold), OSCILLATORS (the
// mode, the signal drawn, SWAP 1 ↔ 2 in its bar)
export function korgProgram(ctx, H) {
	const S = ctx.store, at = programAt(ctx), { W, T, G } = kit(ctx);
	const prog = { id: 'PROGRAM', title: 'PROGRAM', tools: [...soundTools(ctx, 'PROGRAMS', wholeActions(ctx, 'Program', { timbres: H.timbres })), saveTool(ctx, 'Program')],
		forms: [{ lines: [[G('Program', { node: nameField(S, at, 'Name', 10), cols: 3, h: 50 })]] }] };
	const play = { id: 'PLAY', title: 'PLAY', forms: [{ lines: [[G('Voices', W(at, 'Assign', 'Assign'), T(at, 'Hold', 'Hold'))]] }] };
	const struct = { id: 'OSCILLATORS', title: 'OSCILLATORS', tag: () => S.text(at, 'Oscillator Mode'),
		tools: [{ label: 'SWAP 1 ↔ 2', title: 'Oscillator 1’s values to oscillator 2 and 2’s to 1', run: () => swapOscillators(ctx) }],
		forms: [{ lines: [[G('Mode', W(at, 'Oscillator Mode', 'OSC mode'))]] }],
		picture: { title: 'The signal', ...SIG, least: 520, grow: 1.4, draw: (w, hh) => signalPicture(ctx, H, w, hh) } };
	return ownPage({ key: `own:${ctx.machine.id}`, shown: S.name(at, 10), rows: [[prog, play], [struct]], narrow: [[prog], [play], [struct]], again: () => ctx.render(false) });
}

// ------------------------------------------------------------------ PALETTE

// Both oscillators at once, a column each, the tone page's blocks its sections in their order, the rows in the
// unit's own pages' order; what the program has once runs across both columns, a value oscillator 2 alone has leaves
// oscillator 1's cell empty.  The chosen block's picture holds both oscillators' (an envelope, the WS table, an MG).
export function korgPalette(ctx, t, block, H) {
	const S = ctx.store, at = programAt(ctx), N = [0, 1];
	const cell = (n, kind) => palCell(ctx, at, n, kind);
	const R = (label, x, kind) => ({ label, cells: N.map((i) => cell(O(i, x), kind)) });
	const two = (label, x) => ({ label, cells: [null, cell(x)] });
	const one = (label, x, kind) => (ctx.map.has(at.id, x) ? { label, all: [cell(x, kind)] } : null);
	const sub = (x) => ({ sub: x });
	const faders = (id) => ({ label: 'Envelope', tall: true, cells: N.map((i) => palFaders(ctx, at, envOf(ctx, i, id, true), id, i === t && id === block)) });
	const pitchFaders = () => (is01(ctx) ? { label: 'Envelope', tall: true, all: palFaders(ctx, at, envOf(ctx, 0, 'PITCH', true), 'PITCH', block === 'PITCH') } : faders('PITCH'));
	const signs = (blk, k) => ['Attack', 'Decay', 'Slope', 'Release'].map((s) => R(`by ${k === 'Velocity' ? 'velocity' : 'key'}: ${s.toLowerCase()}`, `${blk} EG Time ${k} ${s}`));
	const { linked, link, alone } = together(ctx, 'linked', t, (i) => H.go(i, block));
	linkOscillators(ctx);
	const tools = oscTools(ctx, t, H);
	const sec = (id, color, rows) => ({ id, title: id === 'PITCH MG' && is01(ctx) ? 'PITCH MG' : id, color, rows: rows.filter(Boolean), tools: tools(id) });
	const p01 = is01(ctx), drums = oscMode(ctx) === 2;
	// (a DRUMS program's oscillator 1 plays a kit: the kits its choice)
	const kitCell = () => select(S, at, O(0, 'Multisound'), { label: '', nowheel: true, labels: (l, v) => H.kitLabel(v), only: H.kits() });
	const chooser = drums ? H.kitChooser() : null;
	const sections = [
		sec('OSC', null, [drums ? { label: 'Drum kit', cells: [kitCell(), cell(O(1, 'Multisound'))] } : R('Multisound', 'Multisound'), p01 ? R('Bank', 'Multisound Bank') : null,
			R('Level', 'Level'), two('Delay', 'Delay Start')]),
		sec('PITCH', 'accent', [R('Octave', 'Octave'), two('Interval', 'Interval'), two('Detune', 'Detune'), p01 ? R('EG intensity', 'Pitch EG Intensity') : null,
			sub(p01 ? 'Pitch EG (shared)' : 'Pitch EG'),
			p01 ? one('Level by velocity', 'Pitch EG Level Velocity Sense') : R('Level by velocity', 'Pitch EG Level Velocity Sense'),
			p01 ? one('Time by velocity', 'Pitch EG Time Velocity Sense') : R('Time by velocity', 'Pitch EG Time Velocity Sense'), pitchFaders()]),
		hasWs(ctx) ? sec('WS', 'orange', [R('Switch', 'WS Switch'), { label: 'Table', cells: N.map((i) => wsTable(ctx, at, O(i, 'WS Table'), { label: '', nowheel: true })) }, R('Velocity', 'WS Velocity Sense'), sub('Level over time'),
			R('Start', 'WS EG Start Level'), R('Decay time', 'WS EG Decay Time'), R('Sustain', 'WS EG Sustain Level')]) : null,
		sec('VDF', 'orange', [R('Cutoff', 'VDF Cutoff'), R('EG intensity', 'VDF EG Intensity'), p01 ? R('Emphasis', 'Emphasis Intensity') : null,
			p01 ? R('Emphasis by velocity', 'Emphasis Velocity Sense') : null, sub('Velocity'), R('EG intensity', 'VDF EG Intensity Velocity Sense'),
			R('EG time', 'VDF EG Time Velocity Sense'), ...signs('VDF', 'Velocity'), sub('Keyboard tracking'),
			p01 ? R('Mode', 'VDF KBD Track Mode') : null, R(p01 ? 'Key' : 'Center key', p01 ? 'VDF KBD Track Key' : 'VDF KBD Track Center', 'num'),
			R('Cutoff', 'VDF Cutoff KBD Track'), R('EG time', 'VDF EG Time KBD Track'), ...signs('VDF', 'KBD Track'), sub('VDF EG'), faders('VDF')]),
		sec('VDA', 'green', [R('Amp by velocity', 'VDA Amp Velocity Sense'), R('EG time by velocity', 'VDA EG Time Velocity Sense'), ...signs('VDA', 'Velocity'),
			sub('Keyboard tracking'), p01 ? R('Mode', 'VDA KBD Track Mode') : null, R(p01 ? 'Key' : 'Center key', p01 ? 'VDA KBD Track Key' : 'VDA KBD Track Center', 'num'),
			R('Amplitude', 'VDA Amp KBD Track'), R('EG time', 'VDA EG Time KBD Track'), ...signs('VDA', 'KBD Track'), sub('VDA EG'), faders('VDA')]),
		p01 ? sec('OUTPUT', null, [R('Pan', 'Pan')]) : null,
		p01 ? sec('PITCH MG', 'accent', [R('Waveform', 'Pitch MG Waveform'), R('Frequency', 'Pitch MG Frequency'), R('Delay', 'Pitch MG Delay'), R('Fade in', 'Pitch MG Fade In'),
			R('Intensity', 'Pitch MG Intensity'), R('Key sync', 'Pitch MG Key Sync'), sub('By the controls'), R('Frequency by key', 'Pitch MG Frequency KBD Track'),
			R('Frequency by AT + JS', 'Pitch MG Frequency by AT+JS'), R('Intensity by AT', 'Pitch MG Intensity by After Touch'), R('Intensity by JS', 'Pitch MG Intensity by Joy Stick')])
			: sec('PITCH MG', 'accent', ['Waveform', 'Frequency', 'Delay', 'Intensity', 'OSC Select', 'Key Sync'].map((x) => one(x.replace('OSC Select', 'Oscillators').replace('Key Sync', 'Key sync'), `Pitch MG ${x}`))),
		sec('VDF MG', 'orange', [...['Waveform', 'Frequency', 'Delay', 'Intensity', 'OSC Select', 'Key Sync'].map((x) => one(x.replace('OSC Select', 'Oscillators').replace('Key Sync', 'Key sync'), `VDF MG ${x}`)),
			p01 ? one('Intensity by AT', 'After Touch VDF MG Int') : null, p01 ? one('Intensity by JS', 'Joy Stick VDF MG Int') : null]),
		sec('CONTROL', null, controlRows(ctx).rows.flatMap((r) => r.slice(1).map((n, i) => (n ? one(`${r[0]} → ${controlRows(ctx).heads[i + 1]}`, n) : null)))),
	].filter(Boolean);
	// the chosen block's pictures: an envelope both oscillators' on one time scale; WS's table; an MG from key on
	const tag = oscName(t), hid = () => false;
	const envs = (id) => palEnvelope(ctx, N.map((i) => ({ ...envOf(ctx, i, id), id: i, name: String(i + 1), color: OSC_COLORS[i] })), t, `${id}`, tag, hid, alone, null);
	const pictures = () => {
		if (block === 'PITCH' || block === 'VDF' || block === 'VDA')
			return [envs(block)];
		if (block === 'WS')
			return [{ title: 'Table and level', tag, draw: (w, hh) => wsPicture(ctx, t, w, hh) }];
		if (block === 'PITCH MG') {
			const pre = p01 ? O(t, 'Pitch MG ') : 'Pitch MG ';
			return [{ title: 'Pitch MG from key on', tag: p01 ? tag : 'both oscillators', draw: mgPicture(S, at, pre, 'accent', p01) }];
		}
		if (block === 'VDF MG')
			return [{ title: 'VDF MG from key on', tag: 'both oscillators', draw: mgPicture(S, at, 'VDF MG ', 'orange', false) }];
		if (block === 'OSC' && drums && t === 0)
			return [{ title: 'Drum kit', tag, tools: legend(N.map((i) => ({ id: i, name: String(i + 1), color: OSC_COLORS[i] })), t, hid, alone),
				draw: (w, hh) => h('div', { style: { width: `${w}px`, height: `${hh}px`, padding: '8px', display: 'flex', alignItems: 'flex-start' } }, chooser) }];
		if (block === 'OSC')
			return [{ title: 'Multisounds', tag, tools: legend(N.map((i) => ({ id: i, name: String(i + 1), color: OSC_COLORS[i] })), t, hid, alone), draw: (w, hh) => multisoundList(ctx, t, w, hh) }];
		return [];
	};
	const { open, pick } = sectionsOf(ctx, block, (id) => H.go(t, id));
	return palettePage({ key: `palette:${ctx.machine.id}`, own: { label: 'PROGRAM', name: S.name(at, 10), go: () => H.goOwn() },
		items: N.map((i) => ({ label: oscName(i), color: OSC_COLORS[i], on: oscOn(ctx, i),
			text: live(watchStore(S, at, (q) => !q || /Multisound/.test(q.name)), () => h('span', {}, soundName(ctx, i, H))), go: () => alone(i), linked: linked(i) })),
		link, cur: t, sections, selected: block, open, pick, pictures, carry: oscCarry(ctx, t, block), again: () => ctx.render(false) });
}

// both oscillators chosen together on PALETTE's tiles: an edit to one goes to the other's same parameter
function linkOscillators(ctx) {
	const L = ctx.state.linked || [];
	if (L.length < 2)
		return;
	ctx.store.linked = (at, p) => {
		const m = /^OSC([12]) (.+)$/.exec(p.name);
		if (!m)
			return null;
		const other = `OSC${m[1] === '1' ? 2 : 1} ${m[2]}`;
		return ctx.map.has(at.id, other) ? [[at, other]] : null;
	};
}
