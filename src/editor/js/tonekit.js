// What the families' tone pages share (families/xv/tone.js, families/jv1080/tone.js): the
// tones' colours, the structure of a pair of tones and its picture, the kit of a section's items, the envelopes on one
// time scale, INIT from the unit's own data, the copies between a page's things and COPY FROM… another sound read where
// it lies, a sound's own page of few values.

import { h, stack, addClass, knob, toggle, choice, select, num, envelopeSet, envSegments, envChanged, live, watchStore, watchSignal, picture } from './ui.js';
import { slider, copyPairs, confirmCopy } from './strips.js';
import { word } from './words.js';
import { noteName } from './map.js';
import { singular } from './unit.js';
import { platform } from './platform.js';
import { orth } from './fxpage.js';
import { slotIn, hasInit, initData, throughBuffer, readArea, soundRows, passRefused } from './library.js';
import { soundPicker } from './soundbrowser.js';
import { view } from './view.js';
import { soundActions } from './head.js';
import { ownPage } from './tonepage.js';
import { isHeld } from './midi.js';

// a patch's tone's blocks, a rhythm key's
export const TONE_BLOCKS = ['WG', 'PITCH', 'TVF', 'TVA', 'OUTPUT', 'LFO 1', 'LFO 2', 'CONTROL'];
export const KEY_BLOCKS = ['WG', 'PITCH', 'TVF', 'TVA', 'OUTPUT'];

// a tone's place among the pages ("Tone 2 › TVF") and back
export const toneSub = (t, block) => `Tone ${t + 1} › ${block}`;
// the crumb of a block shown (a tone's, a key's): its neighbours `blocks`, go(block) to another, sub its own place
export const blockCrumb = (block, blocks, sub, go) => ({ pos: '', name: block, sub,
	list: () => blocks.map((b) => ({ pos: '', name: b, sel: b === block, go: () => go(b) })) });
export function toneOf(sub) {
	const m = /^Tone (\d) › (.+)$/.exec(sub || '');
	return m && TONE_BLOCKS.includes(m[2]) ? { t: Number(m[1]) - 1, block: m[2] } : null;
}
// a rhythm key's wave's place among the pages ("Key › Wave 2 › TVF", after the key's) and back, where a key has waves
export const waveSub = (w, block) => `Wave ${w + 1} › ${block}`;
export function waveOf(tail) {
	const m = /^Wave (\d) › (.+)$/.exec(tail || '');
	return m && KEY_BLOCKS.includes(m[2]) ? { w: Number(m[1]) - 1, block: m[2] } : null;
}

// the tones' colours, in the ranges' picture and on their chips; the LFOs', their wires' and pictures'
export const TONE_COLORS = ['accent', 'green', 'orange', 'cap'];
export const LFO_COLOR = { 'LFO 1': 'accent', 'LFO 2': 'orange' };

// The structure of a pair of tones as the manual draws its ten types: what follows each wave generator, where
// the two join (a mix, the booster or the ring modulator) and what follows the join, on which line; a bypass is
// the second line also going on past the join, into the first block on its line after it (true) or into the block
// of that place after it (a number).
const STRUCT = {
	1: { pre: [['TVF', 'TVA'], ['TVF', 'TVA']] },
	2: { pre: [['TVA'], []], join: 'mix', post: [['TVF', 1], ['TVF', 2], ['TVA', 2]] },
	3: { pre: [['TVA'], []], join: 'mix', post: [['TVF', 1], ['B', 0], ['TVF', 2], ['TVA', 2]] },
	4: { pre: [['TVA'], []], join: 'B', post: [['TVF', 1], ['TVF', 2], ['TVA', 2]] },
	5: { pre: [['TVA'], []], join: 'R', post: [['TVF', 1], ['TVF', 2], ['TVA', 2]] },
	6: { pre: [['TVA'], []], join: 'R', post: [['TVF', 1], ['TVF', 2], ['TVA', 2]], bypass: true },
	7: { pre: [['TVF', 'TVA'], []], join: 'R', post: [['TVF', 2], ['TVA', 2]] },
	8: { pre: [['TVF', 'TVA'], []], join: 'R', post: [['TVF', 2], ['TVA', 2]], bypass: true },
	9: { pre: [['TVF', 'TVA'], ['TVF']], join: 'R', post: [['TVA', 2]] },
	10: { pre: [['TVF', 'TVA'], ['TVF']], join: 'R', post: [['TVA', 2]], bypass: true },
};
// a structure type (1-10; of `table`, the XVs' and JVs' else) as what is drawn in turn: nodes { c (its column), line
// (1 the first tone's, 2 the second's, 0 the join's), t (WG, TVF, TVA, mix, B, R) }, steps ['n', node] and ['w', from,
// to] in drawing order, and the nodes the pair ends in; cols the columns it takes
export function structSteps(type, table = STRUCT) {
	const T = table[type] || table[1], nodes = [], steps = [];
	const node = (c, line, t) => { nodes.push({ c, line, t }); steps.push(['n', nodes.length - 1]); return nodes.length - 1; };
	const wire = (a, b) => steps.push(['w', a, b]);
	let ends = [1, 2].map((line) => {
		let prev = node(0, line, 'WG');
		T.pre[line - 1].forEach((t, i) => { const n = node(i + 1, line, t); wire(prev, n); prev = n; });
		return prev;
	});
	if (T.join) {
		const jc = Math.max(T.pre[0].length, T.pre[1].length) + 1;
		const j = node(jc, 0, T.join);
		wire(ends[0], j);
		wire(ends[1], j);
		let prev = j;
		const by = T.bypass === true ? T.post.findIndex((x) => x[1] === 2) : T.bypass;
		T.post.forEach(([t, line], i) => {
			const n = node(jc + 1 + i, line, t);
			wire(prev, n);
			if (by != null && i === by)
				wire(ends[1], n);
			prev = n;
		});
		ends = [prev];
	}
	return { nodes, steps, ends, cols: Math.max(...nodes.map((n) => n.c)) + 1 };
}
const colsIn = (table) => Math.max(...Object.keys(table).map((k) => structSteps(Number(k), table).cols));
export const STRUCT_COLS = colsIn(STRUCT);

// a width in pixels as the 68 px columns it takes
export const colsOf = (px) => Math.max(1, Math.ceil((px + 16) / 68));

// ------------------------------------------------------------------ a section's items

// a group's items: a knob, a switch, a switch of a few ways, a picker, a value box, whichever of them fits (A); a
// group of them, a section's lines of groups.  H.curve(ctx, at, name, label, o) the velocity curve's picker
export function kit(ctx, H = null) {
	const S = ctx.store;
	const has = (a, x) => ctx.map.has(a.id, x) && !S.param(a, x).absent && !S.param(a, x).ignored;
	// (none where the machine lacks the parameter or takes no notice of it)
	const mine = (f) => (a, x, ...r) => (has(a, x) ? f(a, x, ...r) : null);
	const K = mine((a, x, label) => ({ node: knob(S, a, x, { label }), cols: 1, h: 84 }));
	const T = mine((a, x, label) => ({ node: toggle(S, a, x, { label }), cols: 1, h: 70 }));
	const W = mine((a, x, label, cols) => {
		const ls = S.param(a, x).fmt.labels || [], c = cols || (ls.length <= 4 ? 1 : 2);
		return { node: choice(S, a, x, { label, ...(cols ? { cols } : {}) }), cols: colsOf(c * (Math.max(1, ...ls.map((l) => l.length)) * 6.5 + 12)), h: 26 + 17 * Math.ceil(ls.length / c) };
	});
	const L = mine((a, x, label, w) => ({ node: select(S, a, x, { label, w }), cols: colsOf(w), h: 50 }));
	const V = mine((a, x, label) => ({ node: num(S, a, x, { label, w: 44 }), cols: 1, h: 50 }));
	const A = (a, x, label) => {
		if (!has(a, x))
			return null;
		const p = S.param(a, x);
		return p.max - p.min === 1 && !p.fmt.labels ? T(a, x, label) : p.fmt.labels && p.fmt.labels.length <= 8 ? W(a, x, label) : p.max - p.min >= 20 ? K(a, x, label) : V(a, x, label);
	};
	const G = (title, ...items) => { const its = items.filter((i) => i && i.node); return its.length ? { title, items: its } : null; };
	const lines = (...ls) => ls.map((l) => l.filter(Boolean)).filter((l) => l.length);
	const text = (a, x) => (has(a, x) ? S.text(a, x) : '');
	// a velocity curve that picks itself (H.curve); a picture in a group, taking what its box gains where the line is
	// stretched
	const CV = (a, x, label) => ({ node: H.curve(ctx, a, x, label), cols: 1, h: 84 });
	const grows = (n, cols, hh) => ({ node: Object.assign(h('div', { class: 'ctl tgrow' }, n), { heading: n.heading, tools: n.tools }), cols, h: hh });
	// a picture made w pixels wide for cols columns of a line (make(w) -> node, none: no item), growing as grows' does;
	// title its group's (none: a group's own item)
	const graph = (cols, hh, make, title) => { const n = make(cols * 68 - 20); return n ? { ...(title === undefined ? {} : { title }), ...grows(n, cols, hh) } : null; };
	// switches one under another, each with its name beside it
	const SW = (...ts) => { const its = ts.filter(Boolean); return its.length ? { node: addClass(stack(its.map((x) => x.node)), 'sws'), cols: 2, h: 24 * its.length } : null; };
	return { has, K, T, W, L, V, A, G, CV, SW, grows, graph, lines, text };
}

// values as sliders among a section's groups, each with its name at its left, `n` a line: list [[name, slider]...]
export const sliderRows = (n, list) => ({ node: h('div', { class: 'hsl', style: { gridTemplateColumns: Array(n).fill('max-content 104px').join(' ') } },
	list.map(([label, s]) => [h('label', {}, label), s])), cols: Math.ceil(n * 2.4), h: 20 + 26 * (Math.ceil(list.length / n) - 1) });

// values of one kind for several things in one box, a thing a column (heads, each w px wide) and a value a row: rows
// [[label, [a node a column]]...]; title the box's
export const valueGrid = (heads, rows, w, title = null) => h('div', { class: 'hsl', style: { gridTemplateColumns: `max-content ${heads.map(() => `${w}px`).join(' ')}`, columnGap: '6px' }, ...(title ? { title } : {}) },
	h('span', {}), heads.map((t) => h('label', {}, t)), rows.map(([label, nodes]) => [h('label', {}, label), nodes]));

// like things as rows of a group's grid (template its columns), a value a column: heads its headings ('' an empty
// cell, null none), rows each row's cells in turn
export const gridRows = (title, cols, hh, template, heads, rows) => ({ title, cols, h: hh, node: h('div', { class: 'assigns wrows', style: { gridTemplateColumns: template } },
	heads.filter((x) => x !== null).map((x) => (x ? h('label', {}, x) : h('span'))), rows) });

// ------------------------------------------------------------------ the envelopes

// the envelopes' points held, by block, and the ones behind hidden (kept while the editor runs): one point a block on
// every page that shows its envelope
const segs = { PITCH: 1, TVF: 2, TVA: 2 };
const hidden = new Set(JSON.parse(platform.storage.get('xv-editor-env-hidden') || '[]'));
export const envHeld = (id) => ({ seg: () => segs[id], pick: (i) => { segs[id] = i; } });

// an envelope's times and levels in the order it runs, a time then the level it reaches: [[tag, name, point]...]; a
// level held from the point before (the JD-990's pitch sustain) once.  The tags are e.names' where it has them (the
// segments' "T2 · Ls (HELD)"), else T1-T4 and L0-L4
const envTags = (e, i) => {
	const n = e.names && e.names[i] ? e.names[i].replace(/\s*\(.*\)$/, '').split(' · ') : null;
	return !n ? [`T${i}`, `L${i}`] : n.length > 1 ? n : /^T/.test(n[0]) ? [n[0], null] : [null, n[0]];
};
const envRun = (e) => e.levels.flatMap((l, i) => {
	const [tt, lt] = envTags(e, i);
	return [...(i && e.times[i - 1] ? [[tt, e.times[i - 1], i]] : []), ...(l && !(i && l === e.levels[i - 1]) ? [[lt, l, i]] : [])];
});

// a picture's legend: a swatch and name an item ({ id, name, color }), the one shown lit, those hid(id) dimmed;
// another's act(id)
export const legend = (items, cur, hid, act, title = null) => h('div', { class: 'lg' }, items.map((e) => h('span', {
	class: e.id === cur ? 'on' : hid(e.id) ? 'hid' : null, ...(title ? { title: e.id === cur ? null : title } : {}), onclick: e.id === cur ? null : () => act(e.id) },
	h('i', { style: { background: `var(--${e.color})` } }), e.name)));

// The envelopes of a tone or a rhythm key, on one time scale: the picture a block with an envelope shows, its legend
// switching the others behind it (at least min high), and its card's small one.  envs [{ id (its block), name, color,
// at, times: [T1-T4 names], levels: [L0-L4 names, null where it has none] }]; kind another kind of envelope's picture
// and cards, { set, segments } taking envelopeSet's and envSegments' arguments, and envs as it describes them
// (envpoints.js: points of a rate and a level each)
export function envKit(ctx, envs, min = 150, kind = { set: envelopeSet, segments: envSegments }) {
	const S = ctx.store;
	const envOf = (id) => envs.findIndex((e) => e.id === id);
	const shows = (id) => live(watchSignal(envChanged), () => legend(envs, id, (x) => hidden.has(x), (x) => {
		if (!hidden.delete(x))
			hidden.add(x);
		platform.storage.set('xv-editor-env-hidden', JSON.stringify([...hidden]));
		envChanged.emit();
	}, 'Show or hide it behind'));
	const envPicture = (id) => ({ env: true, title: 'Envelope', tools: shows(id), min, low: 120, underH: 88,
		draw: (w, hh) => kind.set(S, envs, envOf(id), { w, h: hh, ...envHeld(id), hidden: (x) => hidden.has(x) }),
		under: () => kind.segments(S, envs[envOf(id)], envHeld(id)) });
	const envThumb = (id) => (w, hh) => kind.set(S, envs, envOf(id), { w, h: hh, small: true });
	return { envPicture, envThumb };
}

// ------------------------------------------------------------------ PALETTE

// the sections unfolded (kept while the editor runs)
const palOpen = {};

// a parameter's control in a palette's cell: a switch, a few short ways side by side, a list, a number, else a slider
// (the wheel over them scrolls the sheet); null where the machine lacks it
export function palCell(ctx, a, x, kind) {
	const S = ctx.store;
	if (!ctx.map.has(a.id, x) || S.param(a, x).absent || S.param(a, x).ignored)
		return null;
	const p = S.param(a, x), ls = p.fmt.labels;
	if (kind === 'num')
		return num(S, a, x, { label: '', w: 44, nowheel: true });
	// (its ways side by side under shorter words)
	if (Array.isArray(kind))
		return choice(S, a, x, { label: '', cols: kind.length, labels: kind });
	if (p.max - p.min === 1 && (!ls || /^off$/i.test(ls[0])))
		return toggle(S, a, x, { label: '' });
	if (ls && ls.length <= 3 && ls.join('').length <= 16)
		return choice(S, a, x, { label: '', cols: ls.length });
	if (ls || p.fmt.named)
		return select(S, a, x, { label: '', nowheel: true });
	return slider(S, a, x, { nowheel: true });
}

// an envelope's faders in the order it runs (a time, then the level it reaches) on a leaf (at), e its names as envRun
// takes them, the point held of block id lit where `hot`
export function palFaders(ctx, at, e, id, hot) {
	return live(watchSignal(envChanged), () => h('div', { class: 'palfads' },
		// (the held point's faders lit by their boxes' class: a control drawn again keeps what it was made with)
		envRun(e).map(([tag, x, n]) => h('div', { class: hot && envHeld(id).seg() === n ? 'fbox hot' : 'fbox' },
			slider(ctx.store, at, x, { upright: true, nowheel: true, tag, ondown: () => {
				// (a fader pressed holds its point, in the picture too)
				if (envHeld(id).seg() !== n) {
					envHeld(id).pick(n);
					envChanged.emit();
				}
			} })))));
}

// A palette's rows (palette.js) over n items: R a parameter of each item's leaf (ats[i]), of(label, at(i) -> [leaf,
// name]) a row whose items' parameters lie elsewhere, one a control across the columns, sub a heading, span a range's
// lower and upper ends side by side (at(i) -> [leaf, lower, upper]), flags several switches in a cell; each row null
// where no item has it
export function palRows(ctx, ats) {
	const N = ats.map((_, i) => i);
	const of = (label, at, kind) => { const cells = N.map((i) => palCell(ctx, ...at(i), kind)); return cells.some(Boolean) ? { label, cells } : null; };
	return {
		of,
		R: (label, x, kind) => of(label, (i) => [ats[i], x], kind),
		one: (label, a, x) => { const c = palCell(ctx, a, x); return c ? { label, all: c } : null; },
		// switches of one kind side by side, each a small button lit while on: list [[its word, the parameter]...]
		flags: (label, list) => {
			const cell = (i) => { const ts = list.map(([w, x]) => (ctx.map.has(ats[i].id, x) ? toggle(ctx.store, ats[i], x, { label: w }) : null)).filter(Boolean); return ts.length ? h('div', { class: 'flags' }, ts) : null; };
			const cells = N.map(cell);
			return cells.some(Boolean) ? { label, cells } : null;
		},
		sub: (x) => ({ sub: x }),
		span: (label, at) => ({ label, cells: N.map((i) => { const [a, lo, hi] = at(i);
			return h('div', { class: 'pair' }, num(ctx.store, a, lo, { label: '', w: 44, nowheel: true }), h('span', {}, '–'), num(ctx.store, a, hi, { label: '', w: 44, nowheel: true })); }) }),
	};
}

// A palette's items chosen together on their tiles (ctx.state[k] their numbers), edited together: with Shift every item
// from the chosen one (cur) to the tile, with Ctrl the tile's with those chosen, or without; a tile clicked alone is
// the one chosen again (go(i) another)
export function together(ctx, k, cur, go) {
	const st = ctx.state, now = () => st[k] || [];
	const linked = (i) => now().length > 1 && now().includes(i);
	return { linked, picked: linked(cur) ? now() : [cur],
		link: (i, range) => {
			const L = now(), x = range ? [0, 1, 2, 3].filter((n) => n >= Math.min(cur, i) && n <= Math.max(cur, i))
				: L.includes(i) ? L.filter((n) => n !== i) : [...new Set([...L, cur, i])].sort();
			st[k] = x.length > 1 ? x : [];
			ctx.render(false);
		},
		alone: (i) => {
			st[k] = [];
			if (i === cur)
				ctx.render(false);
			else
				go(i);
		} };
}

// An edit to one of the tones chosen together (state.linked) goes to the others too, as one step to undo: an edit in a
// tone's leaf (tones[i]) to the same parameter of theirs, but for the tone's switch; one in a leaf that keeps a row for
// each tone (shared: [leaf, of(name) -> [the tone, (i) -> the same row's name for tone i], or null]) to theirs.  Set by
// the pages that show the tones chosen (PALETTE's tiles, EFFECTS' cards)
export function linkTones(ctx, tones, shared = null) {
	const L = ctx.state.linked || [];
	if (L.length < 2)
		return;
	ctx.store.linked = (at, p) => {
		if (/^tone switch$/i.test(p.name))
			return null;
		const t = tones.findIndex((x) => x.base === at.base);
		if (t >= 0)
			return L.includes(t) ? L.filter((x) => x !== t).map((x) => tones[x]) : null;
		const m = shared && at.base === shared[0].base ? shared[1](p.name) : null;
		return m && L.includes(m[0]) ? L.filter((x) => x !== m[0]).map((x) => [shared[0], m[1](x)]) : null;
	};
}

// The tones' cards on an effects page (fxpage.js) chosen together as PALETTE's tiles are, the same tones: id(i) tone i's
// card, chosen the card chosen, choose(id) another.  A click with Shift chooses every tone from the chosen one (the
// chosen card's, else PALETTE's) to it, with Ctrl adds or takes away one; a plain click chooses one alone.  card(i) ->
// { linked, pick (the card's click) }
export function togetherCards(ctx, id, chosen, choose) {
	const st = ctx.state, mine = [0, 1, 2, 3].find((i) => id(i) === chosen), cur = mine ?? (st.toneSel || 0);
	const T = together(ctx, 'linked', cur, () => {});
	return (i) => ({ linked: T.linked(i), pick: (e) => {
		if (e && (e.shiftKey || e.ctrlKey || e.metaKey))
			return T.link(i, !!e.shiftKey);
		if (i === mine)
			return;
		st.linked = [];
		choose(id(i));
	} });
}

// a section chosen on a palette: the one shown folded or unfolded, another unfolded and shown (go(id)); open(id)
export function sectionsOf(ctx, block, go) {
	const open = (id) => (id in palOpen ? palOpen[id] : id === block);
	return { open, pick: (id) => {
		if (id === block) {
			palOpen[id] = !open(id);
			ctx.render(false);
		} else {
			palOpen[id] = true;
			go(id);
		}
	} };
}

// A palette's envelope picture: every item's (envs [{ id (the item's number), name, color, at, times, levels }]) on one
// time scale, the chosen one's (cur) dragged; its legend the items', those hid(i) dimmed, another's go(i); tag after its
// title; watch what else draws it again
export function palEnvelope(ctx, envs, cur, id, tag, hid, go, watch) {
	return { title: `${id} envelope`, tag, tools: legend(envs, cur, hid, go),
		draw: (w, hh) => envelopeSet(ctx.store, envs, cur, { w, h: hh, ...envHeld(id), hidden: hid, watch }) };
}

// ------------------------------------------------------------------ the structure

// The four tones as their pairs' structures join them: a lane a tone in its colour, the lanes evenly spaced, WG, TVF
// and TVA its boxes, each pair drawn by its type (structSteps) and a tone switched off dimmed, the pairs' ends meeting
// at OUTPUT; at its own size in the middle of w by hh, larger where they have room (to half as large again), smaller
// where they have not, pad at least on every side.  A box opens its tone at that block, and lights under the pointer;
// after a join the shared blocks are the second tone's, on its line.  N: type(a) the type (1-10) of the pair from tone
// a (1 or 3), on(t) whether tone t (0-3) is switched on, watch what tells of either changing; N.table the types' table
// (none: STRUCT), N.name(t) a tone's name (none: TONE 1-4), N.out what the pairs meet (none: OUTPUT); H.go(t, block)
const SG = { bw: 44, bh: 20, cw: 58, lx: 66, lane: 40, pad: 14, bus: 18, ow: 62 };
const sizeOf = (cols) => ({ w: SG.lx + (cols - 1) * SG.cw + SG.bw + SG.bus + 14 + SG.ow + 2, h: 2 * SG.pad + 3 * SG.lane + SG.bh });
export const STRUCT_SIZE = sizeOf(STRUCT_COLS);
// (drawn smaller beside its groups where the row has no more room, a performance part's pane among them)
export const STRUCT_LEAST = 480;
export function structurePicture(N, H, w, hh) {
	return picture({ w, h: hh, cls: 'struct', title: 'A box opens its tone at that block', watch: N.watch, draw: (g) => {
		const table = N.table || STRUCT, cols = table === STRUCT ? STRUCT_COLS : colsIn(table), size = sizeOf(cols);
		const k = Math.min(1.5, (w - 2 * SG.pad) / size.w, (hh - 2 * SG.pad) / (3 * SG.lane + SG.bh)), f = Math.min(1.25, Math.sqrt(k));
		const [bw, bh, cw, lane] = [SG.bw, SG.bh, SG.cw, SG.lane].map((v) => v * k);
		const ox = Math.round((w - size.w * k) / 2), oy = Math.round((hh - 3 * lane - bh) / 2);
		const on = N.on;
		const bx = ox + (SG.lx + (cols - 1) * SG.cw + SG.bw + SG.bus) * k, obx = bx + 14 * k, ow = SG.ow * k;
		const arrow = (x, y, o) => g.path(`M${x - 6},${y - 3.5} L${x - 6},${y + 3.5} L${x},${y} Z`, { fill: 'dim', stroke: 'none', opacity: o });
		const ends = [];
		for (const a of [0, 1]) {
			const type = N.type(2 * a + 1), St = structSteps(type, table);
			const y0 = oy + a * 2 * lane, Y = { 1: y0, 2: y0 + lane, 0: y0 + lane / 2 };
			const toneOf = (line) => 2 * a + line - 1;
			for (const line of [1, 2]) {
				const t = toneOf(line), o = on(t) ? 1 : 0.4;
				g.circle(ox + 4 * k, Y[line] + bh / 2, 3.5 * f, { fill: TONE_COLORS[t], opacity: o });
				g.text(ox + 13 * k, Y[line] + bh / 2 + 3.5 * f, N.name ? N.name(t) : `TONE ${t + 1}`, { size: 10 * f, weight: 'bold', fill: 'text', opacity: o });
			}
			const node = ({ c, line, t }) => {
				const x = ox + (SG.lx + c * SG.cw) * k, y = Y[line], tone = line ? toneOf(line) : null, o = tone == null || on(tone) ? 1 : 0.4;
				if (t === 'mix') {
					g.circle(x + bw / 2, y + bh / 2, 4.5 * f, { fill: 'dim', opacity: o });
					return { l: x + bw / 2 - 4.5 * f, r: x + bw / 2 + 4.5 * f, y, o };
				}
				if (t === 'B' || t === 'R') {
					g.rect(x - 4 * k, y, bw + 8 * k, bh, { rx: bh / 2, fill: 'pane2', stroke: 'orange', width: 1.2 });
					g.text(x + bw / 2, y + bh / 2 + 3 * f, t === 'B' ? 'BOOSTER' : 'RING MOD', { anchor: 'middle', size: 8.5 * f, weight: 'bold', fill: 'orange' });
					return { l: x - 4 * k, r: x + bw + 4 * k, y, o };
				}
				const box = g.rect(x, y, bw, bh, { rx: 3, fill: 'pane2', stroke: TONE_COLORS[tone], width: 1.4, opacity: o, cursor: 'pointer', role: 'opens' });
				box.on = { click: () => H.go(tone, t) };
				g.text(x + bw / 2, y + bh / 2 + 3.5 * f, t, { anchor: 'middle', size: 10 * f, weight: 'bold', fill: 'text', opacity: o, role: 'over' });
				return { l: x, r: x + bw, y, o };
			};
			const wire = (p, q) => {
				const y1 = p.y + bh / 2, y2 = q.y + bh / 2, o = Math.min(p.o, q.o), mx = q.l - 9 * k;
				g.path(y1 === y2 ? `M${p.r},${y1} L${q.l - 5},${y2}` : orth([[p.r, y1], [mx, y1], [mx, y2], [q.l - 5, y2]], 3), { fill: 'none', stroke: 'dim', width: 1.3, opacity: o });
				arrow(q.l, y2, o);
			};
			const drawn = [];
			for (const [kind, i, j] of St.steps)
				if (kind === 'n')
					drawn[i] = node(St.nodes[i]);
				else
					wire(drawn[i], drawn[j]);
			for (const e of St.ends)
				ends.push(drawn[e]);
		}
		// (the pairs' ends along to a bus, and from it into OUTPUT)
		const ys = ends.map((p) => p.y + bh / 2), oyc = oy + 1.5 * lane + bh / 2, lit = Math.max(...ends.map((p) => p.o));
		ends.forEach((p, i) => g.line(p.r, ys[i], bx, ys[i], { stroke: 'dim', width: 1.3, opacity: p.o }));
		g.line(bx, Math.min(oyc, ...ys), bx, Math.max(oyc, ...ys), { stroke: 'dim', width: 1.3, opacity: lit });
		g.line(bx, oyc, obx - 5, oyc, { stroke: 'dim', width: 1.3, opacity: lit });
		arrow(obx, oyc, lit);
		g.rect(obx, oyc - bh / 2 - 2, ow, bh + 4, { rx: 4, fill: 'pane2', stroke: 'green', width: 1.4 });
		g.text(obx + ow / 2, oyc + 3.2 * f, N.out || 'OUTPUT', { anchor: 'middle', size: 9 * f, weight: 'bold', fill: 'text' });
	} });
}

// a chip's range drawn small: span() its ends as shares of the whole (0 to 1), drawn again as the parameters led by
// `lead` change
export const chipRange = (S, at, lead, span, color) => picture({ w: 84, h: 16, cls: 'krange', watch: watchStore(S, at, (q) => !q || q.name.startsWith(lead)), draw: (g, w) => {
	const x = (f) => 1 + Math.max(0, Math.min(1, f)) * (w - 2), [a, z] = span();
	g.rect(0.5, 3.5, w - 1, 9, { rx: 2, fill: 'well', stroke: 'line' });
	g.rect(x(a), 5, Math.max(1, x(z) - x(a)), 6, { rx: 1, fill: color });
} });

// the system controls the patch's SYS sources are, set for the whole unit on MACHINE
export function sysControls(ctx) {
	const S = ctx.store, at = ctx.common, names = ctx.machine.systemControls || [];
	if (!at || !names.length || !names.every((x) => ctx.map.has(at.id, x)))
		return null;
	return { title: 'System controls', cols: 4, h: 30 + 22 * names.length, node: h('div', { class: 'sysc' },
		live(watchStore(S, at), () => h('div', { class: 'assigns', style: { gridTemplateColumns: '40px 150px' } }, names.map((x, i) => [h('i', {}, `SYS${i + 1}`), h('span', {}, word(S.text(at, x)))]))),
		h('button', { title: 'The unit’s system settings, on MACHINE', onclick: () => ctx.goto('MACHINE', 'System') }, 'SYSTEM…')) };
}

// ------------------------------------------------------------------ a sound's own page

// INIT and COPY FROM… of a whole sound (head.js soundActions; o as it takes) as a section's bar's buttons, those it
// can do
export function soundTools(ctx, kind, o = {}) {
	const A = soundActions(ctx, kind, o);
	return [A.copy ? { label: 'COPY FROM…', title: A.copy.title, run: A.copy.run } : null,
		A.init.can ? { label: 'INIT', title: A.init.title, run: A.init.run } : null].filter(Boolean);
}

// The own page of a sound with few values (a rhythm set's, a rhythm key's) on one row: its section (o.title, o.tag a
// few words of what it is, its lines of groups o.own, o.narrow where the pane is narrow; INIT and COPY FROM… of the
// whole sound, kind o.kind, in its bar, o.actions as soundTools takes them, or o.tools) and MASTER (its lines
// o.master) beside it, one under the other where the pane is narrow.  o.key the page's name, o.shown the sound shown.
export function fewOwn(ctx, o) {
	const { lines } = kit(ctx);
	const own = { id: 'OWN', title: o.title, tag: o.tag || null, tools: o.tools || soundTools(ctx, o.kind, o.actions),
		forms: [{ lines: lines(...o.own) }, ...(o.narrow ? [{ lines: lines(...o.narrow) }] : [])] };
	const master = lines(...(o.master || [])).length ? { id: 'MASTER', title: 'MASTER', forms: [{ lines: lines(...o.master) }] } : null;
	return ownPage({ key: o.key, shown: o.shown, rows: [[own, master].filter(Boolean)], narrow: [[own], ...(master ? [[master]] : [])], again: () => ctx.render(false) });
}

// ------------------------------------------------------------------ INIT and copies

// two lists of [leaf, parameter] pairs as the pairs a copy sets, the first's values into the second's
export const paired = (A, B) => A.map((x, i) => [x, B[i]]).filter(([, y]) => y);

// pairs set from the unit's INIT data (rows: [[offset from base, bytes]]) as one step to undo; alone: each value as
// given, none bringing others with it (store.follows: an effect's type its initial values)
export function initFrom(ctx, rows, base, list, alone = false) {
	const S = ctx.store, was = S.linked, follows = S.follows;
	S.linked = null;
	if (alone)
		S.follows = null;
	try {
		S.group(() => {
			for (const [a, p] of list) {
				const row = rows.find(([off]) => off === a.base - base);
				if (row)
					S.set(a, p, S.decode(row[1], p));
			}
		});
	} finally {
		S.linked = was;
		S.follows = follows;
	}
}

// INIT in a bar: the pairs list() gives as the unit's INIT sound of the kind has them (its leaves at base), one step to
// undo, `done` said after; none where the unit's INIT is not known
export function initTool(ctx, kind, base, list, title, done) {
	if (!hasInit(ctx, kind))
		return [];
	return [{ label: 'INIT', title, run: async () => {
		const rows = await initData(ctx, kind);
		if (!rows)
			return;
		initFrom(ctx, rows, base, list());
		ctx.status(done);
	} }];
}
// a rhythm key's block's bar (id; null the whole key's, on its own page): COPY FROM… (from(id)) and INIT (params(id)
// its pairs) as the INIT rhythm set has the same key; R the rhythm set (R.at its area)
export function keyTools(ctx, R, id, from, params) {
	const key = noteName(ctx.state.key);
	return [{ label: 'COPY FROM…', title: id ? `${id} from another rhythm set’s key` : 'The whole key from another rhythm set’s key', run: () => from(id) },
		...initTool(ctx, 'RHYTHM SETS', R.at.base, () => params(id), `${id || 'The whole key'} as the INIT rhythm set has it`, `Key ${key}${id ? `’s ${id}` : ''} initialised.`)];
}
// several tones in a few words ("Tones 1, 2 and 4"; name(i) a tone's: none, TONE 1-4); several waves, as 'Waves'
export function tonesSaid(ts, name = (i) => `TONE ${i + 1}`, word = 'Tones') {
	const ns = ts.map((i) => name(i).replace(/^TONE\s*/i, ''));
	return `${word} ${ns.slice(0, -1).join(', ')} and ${ns[ns.length - 1]}`;
}

// a patch's tone t's blocks' bars: init(id) the block as the INIT patch has it (params(id) its pairs; the whole tone's
// for null), tools(id) COPY FROM… (from(id)) and INIT, WG's INIT TONE too; name the tone's (none: Tone 1-4).  o: kind
// the sound's (PATCHES), first the block that holds the whole tone's (WG), word its button's (TONE), one a tone in
// words (a tone)
export function toneTools(ctx, P, t, params, from, name = `Tone ${t + 1}`, o = {}) {
	const kind = o.kind || 'PATCHES', what = singular(kind), first = o.first || 'WG', button = o.word || 'TONE', one = o.one || 'a tone';
	const init = (id) => initTool(ctx, kind, P.at.base, () => params(id), `${id} as the INIT ${what} has it`, `${name}’s ${id} initialised.`);
	// (WG's bar holds the whole tone's too, asked first)
	const whole = initTool(ctx, kind, P.at.base, () => params(null), `Every block as the INIT ${what} has it`, `${name} initialised.`)
		.map((x) => ({ ...x, label: `INIT ${button}`, below: true, run: () => confirmCopy(`Initialise ${name}?`, `Every block of it, as the INIT ${what} has it.`, x.run, 'INIT') }));
	return { init, tools: (id) => [{ label: 'COPY FROM…', title: `${id} from ${one} of another ${what}`, run: () => from(id) },
		...init(id), ...(id === first ? whole : [])] };
}

// leaves read from the unit (where one is there), in turn while alive() holds: 'ok', 'failed' where the unit did not
// answer for one, null where it stopped.  A read the unit was held for (reach.js: switched off, its ports gone) is
// made again once it can be reached, while it is still wanted
export async function readLeaves(ctx, leaves, alive) {
	for (const l of leaves) {
		let ok = null;
		for (let tries = 0; ; tries++) {
			if (!alive())
				return null;
			ok = ctx.midi.connected() ? await ctx.store.read(l) : true;
			if (!isHeld(ok))
				break;
			if (tries >= 3)
				return null;
			while (alive() && ctx.reach && ctx.reach.held())
				await platform.sleep(250);
		}
		if (!ok)
			return alive() ? 'failed' : null;
	}
	return alive() ? 'ok' : null;
}
// The sound COPY FROM… copies from: one with an address read where it lies (USER, a card, a part's own buffer); a
// file's or another profile's from its messages; one with none (a preset, a board's) passed through the edit buffer
// (library.js throughBuffer, which keeps the sound being edited, edits and all, and puts it back).  The last two are
// held in the store at a place no unit has (SCRATCH), the leaves they hold known, so that the copy reads them as a
// slot's; a tone or key whose leaves the file does not hold cannot be copied from.
const SCRATCH = 0x20000000;
export function scratchArea(ctx, area, rows) {
	const S = ctx.store, at = { ...area, base: SCRATCH };
	for (const [key, l] of [...S.leaves])
		if (l.base >= SCRATCH)
			S.leaves.delete(key);
	const byOff = new Map(rows.map(([off, bytes]) => [off, bytes]));
	for (const l of ctx.map.leaves(at)) {
		const L = S.leaf(l), bytes = byOff.get(l.base - SCRATCH);
		L.known = !!bytes;
		if (bytes)
			L.bytes.set(bytes.slice(0, L.bytes.length));
	}
	return at;
}
// why a bank's sound cannot be copied from now, or null: another model's file, or one that would pass through the edit
// buffer where that is refused
function copyOff(ctx, kind, b, k) {
	if (b.area)
		return null;
	if (b.file !== undefined) {
		const snd = b.file && b.sound(k);
		return !snd ? 'Not read yet' : snd.set.map !== ctx.map ? `A ${snd.set.map.model}’s: not copied from here` : null;
	}
	if (!ctx.machine.family.soundMode)
		return 'Read only by choosing it: copy from PARTS';
	return !ctx.midi.connected() ? 'Not connected' : passRefused(ctx, kind);
}
// a sound's area to read the copy from -> { area, scratch (held already), why (none: what stopped it) }; busy(text)
// says what it is doing while it passes through the edit buffer.  A sound with no address (a preset's, a board's) is
// the same until the unit is switched on again: what it was read as is kept, by store, until then
const passed = new WeakMap();
async function copySource(ctx, kind, b, k, busy) {
	if (b.area)
		return { area: b.area(k) };
	if (b.file) {
		const snd = b.sound(k);
		return { area: scratchArea(ctx, snd.area, soundRows(ctx, snd, snd.area)), scratch: true };
	}
	const S = ctx.store, kept = passed.get(S) || new Map(), id = `${kind}\n${b.id}\n${k}`, had = kept.get(id);
	passed.set(S, kept);
	if (had && had.when > S.foundAt)
		return { area: scratchArea(ctx, had.from, had.rows), scratch: true };
	let rows = null, from = null;
	busy(`Reading ${slotIn(ctx, kind, b, k)}…`);
	try {
		const done = await throughBuffer(ctx, kind, `Reading ${slotIn(ctx, kind, b, k)}…`, async (area, pass) => {
			await pass(b, k, 300);
			from = area;
			rows = await readArea(ctx, area);
			return !!rows;
		}, { shown: true });
		if (done !== true)
			return { why: done };
	} finally {
		busy(null);
		ctx.status('');
	}
	kept.set(id, { from, rows, when: ++S.tick });
	return { area: scratchArea(ctx, from, rows), scratch: true };
}
// the leads' reads, those of the source shown (banks: none, all of them)
const leadsLoad = (leads) => async (kind, alive, update, banks) => {
	for (const l of leads)
		if ((!banks || banks.some((b) => b.id === l.bank.id)) && !(await l.load(alive, update)))
			return false;
	return true;
};
// a copy's source as its side panel names it
const sourceLabel = (ctx, kind, b, k) => (b.said ? b.said(k) : b.file ? b.sound(k).num : slotIn(ctx, kind, b, k));

// PARTS, before the banks of a browser that copies part of a sound: the patches (kind PATCHES) or rhythm sets the area
// of parts' other parts play, each read from its part's own buffer, which nothing chooses.  parts the parts that may
// (the part edited not among them), label(p) what a part plays after its name.  null where there are none.  { bank,
// load(alive, update), off() }: with a unit, until load has read which parts play the kind the bank lists every part
// and off() says why none may be picked yet; with none, only the parts that play the kind as the editor has them.
// o.area the area of parts (none: the one the editor is on), o.id and o.label the bank's (none: PARTS)
export function partsBank(ctx, kind, parts, label, o = {}) {
	const rhythm = kind === 'RHYTHM SETS', S = ctx.store, common = (ctx.machine.kinds[kind] || {}).common, A = o.area || ctx.multi;
	// (with no unit, the parts that play the kind as the editor has them; with one, each read from it first)
	const all = [...parts];
	parts = ctx.midi.connected() ? [...all] : all.filter((p) => !!ctx.machine.family.playsRhythm(ctx, p, A) === rhythm);
	if (!parts.length || !common)
		return null;
	const names = parts.map(() => '');
	let known = !ctx.midi.connected();
	const area = (p) => (rhythm ? ctx.tempRhythm(p, A) : ctx.tempPatch(p, A));
	// a part whose bank select names no patch or rhythm set has no edit buffer: the unit answers nothing for it (an
	// XV-5080's parts 17 to 32 as it comes), so it is not listed or asked
	const MSB = 'Patch Bank Select MSB (CC# 0)';
	const edits = (p) => { const at = ctx.partAt(p, A), F = ctx.machine.family; return !F.partEdits || !ctx.map.has(at.id, MSB) || F.partEdits(S.get(at, MSB)); };
	// (numbered as the parts are elsewhere: 2, not 002)
	const bank = { id: o.id || 'PARTS', label: o.label || 'PARTS', parts: true, said: (k) => `PART ${parts[k] + 1}`, count: parts.length, names: () => names, num: (k) => parts[k] + 1, own: (k) => String(parts[k] + 1),
		sel: () => null, area: (k) => area(parts[k]) };
	const lead = { bank, off: () => (known ? null : 'Reading which parts play one…'), load: async (alive, update) => {
		if (!ctx.midi.connected())
			return true;
		// (what the store holds as the unit has it now is not asked again, nor a name the unit left unanswered)
		for (const p of all)
			if (!alive() || !S.holds(ctx.partAt(p, A)) && !(await S.read(ctx.partAt(p, A))))
				return alive();
		const mine = all.filter((p) => !!ctx.machine.family.playsRhythm(ctx, p, A) === rhythm && edits(p));
		if (!known || mine.join() !== parts.join()) {
			parts.splice(0, parts.length, ...mine);
			names.splice(0, names.length, ...mine.map(() => ''));
		}
		bank.count = parts.length;
		known = true;
		update();
		const n = ctx.machine.nameBytes[kind];
		for (let k = 0; k < parts.length; k++) {
			if (!alive())
				return false;
			const at = ctx.map.child(area(parts[k]), common), held = S.holds(at, n) || S.unheard(at);
			if (!held)
				await S.read(at, n);
			names[k] = `${S.name(at) || '—'}  ${label(parts[k])}`;
			if (!held && k % 4 === 3)
				update();
		}
		update();
		return true;
	} };
	bank.lead = lead;
	return lead;
}
// PATCH (or RHYTHM), a bank of one: the patch mode's own patch or rhythm set, read from its buffer; null where the
// machine has none
export function patchBank(ctx, kind) {
	const rhythm = kind === 'RHYTHM SETS', S = ctx.store, common = (ctx.machine.kinds[kind] || {}).common, label = rhythm ? 'RHYTHM' : 'PATCH';
	let area = null;
	try {
		area = rhythm ? ctx.map.tempRhythm(null) : ctx.map.tempPatch(null);
	} catch {
		return null;
	}
	if (!common)
		return null;
	const at = ctx.map.child(area, common), names = [''];
	const bank = { id: 'TEMP', label, parts: true, said: () => label, count: 1, names: () => names, num: () => 1, own: () => '', sel: () => null, area: () => area };
	const lead = { bank, off: () => null, load: async (alive, update) => {
		if (ctx.midi.connected() && !S.holds(at, ctx.machine.nameBytes[kind]))
			await S.read(at, ctx.machine.nameBytes[kind]);
		names[0] = S.name(at) || '—';
		update();
		return alive();
	} };
	bank.lead = lead;
	return lead;
}
// The banks before a copy's own (COPY FROM…): each area of parts the machine has under its tab's name (PERFORMANCE,
// MULTITIMBRE), then the patch mode's own sound where no part's buffer is the same; the sound being edited is among
// them (another tone of it is copied from as any other's).  label(p, area) what a part
// plays; o.parts(area) the parts that may hold the kind (none: every part).  null where there are none
export function copyLeads(ctx, kind, label, o = {}) {
	const rhythm = kind === 'RHYTHM SETS', base = (f) => { try { return f().base; } catch { return null; } };
	const of = (p, area) => base(() => (rhythm ? ctx.tempRhythm(p, area) : ctx.tempPatch(p, area)));
	const seen = new Set(), leads = [];
	for (const [tab, area] of Object.entries(ctx.machine.multis || {})) {
		const parts = (o.parts ? o.parts(area) : Array.from({ length: ctx.map.parts }, (_, i) => i)).filter((p) => of(p, area) != null && base(() => ctx.partAt(p, area)) != null);
		const L = parts.length ? partsBank(ctx, kind, parts, (p) => label(p, area), { area, id: `PARTS:${tab}`, label: tab }) : null;
		if (L) {
			leads.push(L);
			parts.forEach((p) => seen.add(of(p, area)));
		}
	}
	const T = patchBank(ctx, kind);
	if (T && (ctx.machine.modes || []).includes('PATCH') && !seen.has(T.bank.area().base))
		leads.push(T);
	return leads.length ? leads : null;
}

// A rhythm key's block (id; null the whole key) carried onto another key of the strip, from key `from` to key `to`: the
// pairs A into B, confirmed (line(n) what goes, a few words) and one step to undo
export function keyOntoKey(ctx, from, to, id, A, B, line) {
	const key = (n) => `KEY ${noteName(n)}`;
	confirmCopy(id ? `Copy ${key(from)}’s ${id} into ${key(to)}’s?` : `Copy ${key(from)} into ${key(to)}?`, line(A.length), async () => {
		if (!(await copyPairs(ctx.store, paired(A, B))))
			return ctx.status('The unit did not answer.');
		ctx.status(`${id ? `Key ${noteName(from)}’s ${id}` : `Key ${noteName(from)}`} copied into key ${noteName(to)}.`);
	});
}

// A rhythm key that is one tone (the JVs') carried onto another key of the strip: its chips, the whole key;
// a block's card, that block into the key.  D: params(K, id) a key's block's pairs (id null the whole key's), whole(n)
// the whole key's line given its count, lo and hi the keys that take it (none: any)
const KEY_SET = {};
export function keyCarry(ctx, R, K, D) {
	const cur = ctx.state.key, key = (n) => `KEY ${noteName(n)}`;
	const may = (n) => n !== cur && (D.lo == null || (n >= D.lo && n <= D.hi));
	return {
		set: KEY_SET,
		lifts: (k) => {
			const T = keyOf(k);
			return T.kind === 'chip' || T.kind === 'own' ? { label: key(cur), what: { key: true } } : T.kind === 'card' ? { label: `${key(cur)}’s ${T.x}`, what: { block: T.x } } : null;
		},
		takes: (x, k) => {
			const T = keyOf(k);
			if (T.kind === 'keys')
				return 'keys';
			return T.kind === 'key' && may(T.x) ? (x.key ? `${key(cur)} → ${key(T.x)}` : `${key(cur)}’s ${x.block} → ${key(T.x)}`) : null;
		},
		drop: (x, k) => {
			const T = keyOf(k), id = x.key ? null : x.block;
			keyOntoKey(ctx, cur, T.x, id, D.params(K, id), D.params(R.key(T.x), id), (n) => (id ? `Its ${n} parameters.` : D.whole(n)));
		},
	};
}

// A rhythm key of waves (WG each wave's, the other blocks shared by them): a wave's chip onto WG, or onto another wave's
// chip, that wave into the other (its WG); WG's card onto a wave's chip, the chosen wave (w) into it; the KEY chip onto
// a key of the key strip, the whole key; a shared block's card onto a key of the strip, that block into the key.  The
// shared blocks are the key's, and take no wave.  D: params(K, id) a key's block's pairs (id null the whole key's),
// waveParams(K, i) wave i's (its WG, its switch not), n the waves
const WAVE_KEYS = {};
export function waveKeyCarry(ctx, R, K, w, D) {
	const cur = ctx.state.key, wave = (i) => `WAVE ${i + 1}`, key = (n) => `KEY ${noteName(n)}`;
	const whole = (x) => !!x.key || (!!x.block && x.block !== 'WG');
	return {
		set: WAVE_KEYS,
		lifts: (k) => {
			const T = keyOf(k);
			if (T.kind === 'own')
				return { label: key(cur), what: { key: true } };
			if (T.kind === 'chip')
				return { label: wave(T.x), what: { wave: T.x } };
			if (T.kind === 'card')
				return T.x === 'WG' ? (w != null ? { label: `${wave(w)}’s WG`, what: { wave: w, block: 'WG' } } : null) : { label: `${key(cur)}’s ${T.x}`, what: { block: T.x } };
			return null;
		},
		takes: (x, k) => {
			const T = keyOf(k);
			if (T.kind === 'keys')
				return whole(x) ? 'keys' : null;
			if (T.kind === 'key')
				return whole(x) && T.x !== cur ? (x.key ? `${key(cur)} → ${key(T.x)}` : `${key(cur)}’s ${x.block} → ${key(T.x)}`) : null;
			if (T.kind === 'chip' && x.wave != null && T.x !== x.wave)
				return `${wave(x.wave)}${x.block ? '’s WG' : ''} → ${wave(T.x)}`;
			if (T.kind === 'card' && T.x === 'WG' && x.wave != null && !x.block && w != null && x.wave !== w)
				return `${wave(x.wave)}’s WG → ${wave(w)}`;
			return null;
		},
		drop: (x, k) => {
			const T = keyOf(k), S = ctx.store;
			if (T.kind === 'key') {
				const id = x.key ? null : x.block;
				keyOntoKey(ctx, cur, T.x, id, D.params(K, id), D.params(R.key(T.x), id),
					(n) => (id ? `Its ${n} parameters, shared by the key’s waves.` : `Every parameter of the key (${n}): its name, its ${NUMBERS[D.n]} waves and what they share.`));
				return;
			}
			const to = T.kind === 'chip' ? T.x : w, A = D.waveParams(K, x.wave), B = D.waveParams(K, to);
			confirmCopy(`Copy ${wave(x.wave)} into ${wave(to)}?`, `Its ${A.length} parameters (its WG); its switch stays.`, async () => {
				if (!(await copyPairs(S, paired(A, B))))
					return ctx.status('The unit did not answer.');
				ctx.status(`Wave ${x.wave + 1} copied into wave ${to + 1}.`);
			});
		},
	};
}
// a few things counted in words
export const NUMBERS = ['no', 'one', 'two', 'three', 'four', 'five', 'six', 'seven', 'eight'];

// a parameter's text in a leaf, empty where the machine lacks it (a block in a few words)
export const said = (ctx, at, x) => (ctx.map.has(at.id, x) && !ctx.store.param(at, x).absent ? ctx.store.text(at, x) : '');

// what row 2's chips, the pipeline's cards and a key strip's keys are keyed by ('own', 'chip:2', 'card:TVF', 'key:60')
export const keyOf = (k) => {
	const m = /^(chip|card|key):(.+)$/.exec(k);
	return m ? { kind: m[1], x: m[1] === 'card' ? m[2] : Number(m[2]) } : { kind: k };
};

// Row 2's chips and the pipeline's cards carried to each other (tonepage.js), each copy confirmed in a dialog and one
// step to undo.  A patch's tones: a tone's chip onto a block's card, that tone's block into the chosen tone's (t); a
// card onto another tone's chip, the chosen tone's block into it; a chip onto a chip, the whole tone.  D:
//   params(t, id)  tone t's block id's [leaf, parameter] pairs, the whole tone's for id null (its switch not)
//   refuse         the blocks that are the patch's, which take nothing and carry nothing
//   wg             what WG's copy takes with it, a few words; whole the whole tone's line, given its count
//   name(i)        a tone's name (none: TONE 1-4)
//   block          the block shown, which a tone carried onto a tone may copy alone (none: the whole tone only)
export const TONES = {};
export function toneCarry(ctx, t, D) {
	const name = D.name || ((i) => `TONE ${i + 1}`), own = (id) => (D.refuse || []).includes(id), said = (i) => name(i).replace(/^TONE/, 'Tone');
	return {
		set: TONES,
		lifts: (k) => {
			const K = keyOf(k);
			return K.kind === 'chip' ? { label: name(K.x), what: { tone: K.x } }
				: K.kind === 'card' && !own(K.x) && t != null ? { label: `${name(t)}’s ${K.x}`, what: { tone: t, block: K.x } } : null;
		},
		takes: (w, k) => {
			const K = keyOf(k);
			if (K.kind === 'chip' && K.x !== w.tone)
				return w.block ? `${name(w.tone)}’s ${w.block} → ${name(K.x)}` : `${name(w.tone)} → ${name(K.x)}`;
			if (K.kind === 'card' && !w.block && t != null && w.tone !== t && !own(K.x))
				return `${name(w.tone)}’s ${K.x} → ${name(t)}`;
			return null;
		},
		drop: (w, k) => {
			const K = keyOf(k);
			const [to, id] = K.kind === 'chip' ? [K.x, w.block || null] : [t, K.x];
			const A = D.params(w.tone, id);
			const copy = (bid) => async () => {
				if (!(await copyPairs(ctx.store, paired(D.params(w.tone, bid), D.params(to, bid)))))
					return ctx.status('The unit did not answer.');
				ctx.status(`${bid ? `${said(w.tone)}’s ${bid}` : said(w.tone)} copied into ${name(to).replace(/^TONE/, 'tone')}.`);
			};
			// (a whole tone onto a tone: the block shown alone, where it is the tone's, offered beside all of it)
			const only = !id && D.block && !own(D.block) ? D.block : null;
			confirmCopy(id ? `Copy ${name(w.tone)}’s ${id} into ${name(to)}’s?` : `Copy ${name(w.tone)} into ${name(to)}?`,
				id ? `Its ${A.length} parameters${id === 'WG' && D.wg ? `, ${D.wg}` : ''}.` : D.whole(A.length),
				copy(id), only ? 'COPY ALL' : 'COPY', only ? [{ label: `ONLY ${only}`, run: copy(only) }] : []);
		},
	};
}

// COPY FROM… one of a few sounds listed by number and name (a sampler's records, read where they lie): o.lists() the
// lists in turn, { head (none: no heading), short, style, items: [{ k, n, name }] }; the one picked (o.picked(), o.pick(k))
// marked; o.foot() what the copy does; COPY, once o.ready(), closes and copies (o.copy()); o.onClose as the dialog's
export function listCopy(o) {
	const row = (x) => h('div', { class: 'it' + (o.picked() === x.k ? ' sel' : ''), key: String(x.k), onclick: () => o.pick(x.k) }, h('span', { class: 'n' }, x.n), h('span', {}, x.name));
	const d = view.dialog(() => [h('h3', {}, o.title),
		...o.lists().flatMap((l) => [...(l.head ? [h('div', { class: 'lsh' }, l.head)] : []), h('div', { class: l.short ? 'wavelist short' : 'wavelist', ...(l.style ? { style: l.style } : {}) }, l.items.map(row))]),
		h('div', { class: 'grid', style: { marginTop: '10px' } },
			h('span', { style: { flex: 1 } }, o.foot()),
			h('button', { class: 'cool', disabled: !o.ready(), onclick: () => { d.close(); o.copy(); } }, 'COPY'),
			h('button', { onclick: () => d.close() }, 'Close'))], { cls: 'wide', onClose: o.onClose });
	return d;
}

// COPY FROM… one of a few named alike (another of the unit's drum kits), each a button: o.title; o.items [{ label }];
// COPY, once one is picked, closes and copies it (o.copy(item))
export function choiceCopy(o) {
	let pick = null;
	const d = view.dialog(() => [h('h3', {}, o.title),
		h('div', { class: 'grid' }, o.items.map((x) => h('button', { class: pick === x ? 'on' : '', onclick: () => { pick = x; d.update(); } }, x.label))),
		h('div', { class: 'grid', style: { marginTop: '12px' } }, h('span', { style: { flex: 1 } }),
			h('button', { onclick: () => d.close() }, 'Cancel'),
			h('button', { class: 'cool', disabled: !pick, onclick: () => { d.close(); o.copy(pick); } }, 'COPY'))]);
	return d;
}

// COPY FROM… of tone t's block `id`: the sound browser (PARTS first, where the performance's parts are in reach), and
// beside its list the picked patch's four tones, each with the block small, a tone switched off dimmed.  Nothing is
// copied on a pick: a patch, then a tone, the foot reading what goes where; COPY sets the block from that tone, one
// step to undo.  A patch is read where it lies (USER, or a part's own buffer), never chosen, so what plays stays; one
// the unit did not answer for cannot be copied from.  D:
//   parts          the banks before its own (copyLeads', or one partsBank's), or null; patchIn(area) a patch's leaves there; leaves(P) what of it is read
//   params(P, t, id)  as toneCarry's, of the patch P; on(P, i) whether its tone i is switched on
//   waves(at)      a tone's waves in a few words; glance(at) its block in a few words; thumb(at) its block small, or null
//   name(i)        a tone's name (none: TONE 1-4)
//   into           the tones it is copied into, where they are more than tone t (the palette's, chosen together)
//   catalog        the sounds listed in place of the library's (soundbrowser.js's catalog, its banks' area(k) each
//                  sound held where it is read); off(b, k) why one cannot be copied from yet; kind the sounds' kind
//                  (PATCHES); word the side's heading (TONES); load as soundPicker's (none: the leads'); copyAll
//                  false where the source's whole tone is not offered (COPY ALL)
export function blockFrom(ctx, P, t, id, D) {
	const S = ctx.store, src = { key: null, P: null, read: null, tone: null, label: '' };
	const leads = [D.parts || []].flat(), name = D.name || ((i) => `TONE ${i + 1}`), said = (i) => name(i).replace(/^TONE/, 'Tone');
	const into = D.into && D.into.length > 1 ? D.into : [t], dest = into.length > 1 ? tonesSaid(into, name) : said(t);
	// (a held sound's tone whose leaves it lacks: a file's that does not hold it)
	const lacks = (i) => D.params(src.P, i, id).some(([l]) => !S.leaf(l).known);
	const ready = () => src.read === 'ok' && src.tone != null && !lacks(src.tone);
	let busy = null;
	const copy = async (bid) => {
		if (!(await copyPairs(S, into.flatMap((i) => paired(D.params(src.P, src.tone, bid), D.params(P, i, bid))))))
			return ctx.status('The unit did not answer.');
		ctx.status(`${src.label} ${name(src.tone).replace(/^TONE/, 'tone')}${bid ? `’s ${bid}` : ''} copied into ${dest.replace(/^T/, 't')}.`);
	};
	const kind = D.kind || 'PATCHES';
	soundPicker(ctx, null, kind, {
		title: `Copy ${id} from…  into ${dest}’s ${id}`,
		lead: () => leads.map((l) => l.bank),
		load: D.load || (leads.length ? leadsLoad(leads) : null), loadShown: !D.load,
		off: D.off || ((b, k) => (b.lead ? b.lead.off() : copyOff(ctx, kind, b, k))),
		files: true, busy: () => busy, catalog: D.catalog,
		pick: async (b, k, update, alive) => {
			const key = `${b.id}:${k}`;
			if (src.key === key)
				return;
			Object.assign(src, { key, P: null, read: null, tone: null, label: sourceLabel(ctx, kind, b, k) });
			update();
			const got = await copySource(ctx, kind, b, k, (x) => { busy = x; update(); });
			if (src.key !== key)
				return;
			if (!got.area) {
				src.read = got.why;
				return update();
			}
			src.P = D.patchIn(got.area);
			const read = got.scratch ? 'ok' : await readLeaves(ctx, D.leaves(src.P).filter((l) => !S.holds(l)), () => alive() && src.key === key);
			if (read) {
				src.read = read;
				update();
			}
		},
		unpick: () => Object.assign(src, { key: null, P: null, read: null, tone: null, label: '' }),
		side: (update) => h('div', { class: 'sside' }, h('div', { class: 'sh' }, D.word || 'TONES'),
			!src.key ? null : [h('div', { class: 'sn' }, h('small', {}, src.label), src.read === 'ok' ? S.name(src.P.common) : ''),
				!src.read ? h('div', { class: 'hint' }, 'Reading…') : src.read !== 'ok' ? h('div', { class: 'hint' }, src.read === 'failed' ? 'The unit did not answer.' : src.read) : src.P.tones.map((at, i) => {
					if (lacks(i))
						return h('div', { class: 'src off' }, h('b', {}, name(i)), h('div', { class: 'tx' }, h('span', {}, 'not in the file')));
					const on = D.on(src.P, i), th = D.thumb ? D.thumb(at) : null;
					return h('div', { class: `src${src.tone === i ? ' sel' : ''}${on ? '' : ' off'}`, title: on ? null : 'Switched off', onclick: () => { src.tone = i; update(); } },
						h('b', {}, name(i)), h('div', { class: 'tx' }, h('span', {}, D.waves(at)), h('small', {}, D.glance(at))),
						th ? h('div', { class: 'th' }, th(68, 26)) : null);
				})]),
		foot: () => (ready() ? h('span', {}, 'Copies ', h('b', {}, `${src.label} ${S.name(src.P.common)} · ${said(src.tone)}’s ${id}`), ` into ${dest}’s.`) : ''),
		ready, ok: `ONLY ${id}`,
		copy: () => copy(id),
		// (the whole tone, where the source holds all of it)
		more: D.copyAll === false ? [] : [{ label: 'COPY ALL', ready: () => ready() && !D.params(src.P, src.tone, null).some(([l]) => !S.leaf(l).known), copy: () => copy(null) }],
	});
}

// COPY FROM… of a rhythm key's block `id` (WG of a key with waves: wave w's, or every wave D.into names; null: the
// whole key): the sound browser's rhythm sets, and beside the list the picked set's keys, by name; for a wave's WG the
// picked key's four waves after them.  As blockFrom.  D:
//   parts, rhythmIn(area) a rhythm set's leaves there (R.common, none where the set has no name; R.key(n))
//   lo, hi         its keys; names(R) [[leaf, bytes]] read for the keys' names, keyName(R, n) a key's
//   params(K, id, w)  a key's block's pairs (id WG and w: the wave's), the whole key's for id null
//   waves          whether a key has waves (WMT1-4); waveOn(K, i), waveName(K, i)
export function keyFrom(ctx, K, w, id, D) {
	const S = ctx.store, cur = noteName(ctx.state.key);
	const src = { key: null, R: null, names: false, n: null, read: null, wave: null, label: '' };
	const leads = [D.parts || []].flat(), waved = D.waves && id === 'WG', into = waved && D.into && D.into.length > 1 ? D.into : [w];
	const what = waved ? (into.length > 1 ? tonesSaid(into, (i) => String(i + 1), 'Waves') : `Wave ${w + 1}`) : id ? `Key ${cur}’s ${id}` : `Key ${cur}`;
	const from = () => (waved ? `key ${noteName(src.n)}’s wave ${src.wave + 1}` : id ? `key ${noteName(src.n)}’s ${id}` : `key ${noteName(src.n)}`);
	// (a held set's key whose leaf it lacks: a file's that does not hold it)
	const lacks = (n) => src.scratch && !S.leaf(src.R.key(n)).known;
	const ready = () => src.read === 'ok' && (!waved || src.wave != null) && !lacks(src.n);
	let open = () => true;
	const pickKey = async (n, update) => {
		Object.assign(src, { n, read: null, wave: null });
		update();
		const key = src.key;
		const got = src.scratch || S.holds(src.R.key(n)) ? 'ok' : await readLeaves(ctx, [src.R.key(n)], () => open() && src.key === key && src.n === n);
		if (got) {
			src.read = got;
			update();
		}
	};
	const keyRows = (update) => h('div', { class: 'keys' }, Array.from({ length: D.hi - D.lo + 1 }, (_, i) => i + D.lo).map((n) => {
		if (src.names && lacks(n))
			return h('div', { class: 'it empty', key: `k${n}` }, h('span', { class: 'n' }, noteName(n)), h('span', {}, 'not in the file'));
		const nm = src.names ? D.keyName(src.R, n) : '';
		return h('div', { class: `it${src.n === n ? ' sel' : ''}${nm ? '' : ' empty'}`, key: `k${n}`, onclick: () => pickKey(n, update) }, h('span', { class: 'n' }, noteName(n)), h('span', {}, nm || '—'));
	}));
	const below = (update) => (src.n == null ? null : !src.read ? h('div', { class: 'hint' }, 'Reading…')
		: src.read !== 'ok' ? h('div', { class: 'hint' }, 'The unit did not answer.') : !waved ? null
			: h('div', { class: 'waves' }, [0, 1, 2, 3].map((i) => {
				const KK = src.R.key(src.n), on = D.waveOn(KK, i);
				return h('div', { class: `src${src.wave === i ? ' sel' : ''}${on ? '' : ' off'}`, title: D.waveName(KK, i) || 'off',
					onclick: () => { src.wave = i; update(); } }, h('b', {}, `WAVE ${i + 1}`));
			})));
	const setName = () => (src.R && src.R.common ? S.name(src.R.common) : '');
	let busy = null;
	soundPicker(ctx, null, 'RHYTHM SETS', {
		title: `Copy ${id ? `${id} ` : 'a key '}from…  into ${what}`,
		lead: () => leads.map((l) => l.bank),
		load: leads.length ? leadsLoad(leads) : null, loadShown: true,
		off: (b, k) => (b.lead ? b.lead.off() : copyOff(ctx, 'RHYTHM SETS', b, k)),
		files: true, busy: () => busy,
		pick: async (b, k, update, alive) => {
			open = alive;
			const key = `${b.id}:${k}`;
			if (src.key === key)
				return;
			Object.assign(src, { key, R: null, names: false, n: null, read: null, wave: null, why: null, scratch: false, label: sourceLabel(ctx, 'RHYTHM SETS', b, k) });
			update();
			const got = await copySource(ctx, 'RHYTHM SETS', b, k, (x) => { busy = x; update(); });
			if (src.key !== key)
				return;
			if (!got.area) {
				src.why = got.why;
				return update();
			}
			Object.assign(src, { R: D.rhythmIn(got.area), scratch: !!got.scratch });
			update();
			// (its name and its keys' names; another set picked, or the browser closed, stops them)
			if (!got.scratch)
				for (const [at, n] of D.names(src.R)) {
					if (!alive() || src.key !== key)
						return;
					if (ctx.midi.connected() && !S.holds(at, n))
						await S.read(at, n);
				}
			src.names = true;
			update();
		},
		unpick: () => Object.assign(src, { key: null, R: null, names: false, n: null, read: null, wave: null, why: null, scratch: false, label: '' }),
		side: (update) => h('div', { class: 'sside' }, h('div', { class: 'sh' }, 'KEYS'),
			!src.key ? null : [h('div', { class: 'sn' }, h('small', {}, src.label), setName()),
				src.why ? h('div', { class: 'hint' }, src.why) : !src.names ? h('div', { class: 'hint' }, 'Reading…') : keyRows(update), below(update)]),
		foot: () => (ready() ? h('span', {}, 'Copies ', h('b', {}, `${src.label} ${setName()} · ${from()}`.replace(/  +/g, ' ')), ` into ${what}.`) : ''),
		ready,
		copy: async () => {
			const KK = src.R.key(src.n);
			if (!(await copyPairs(S, into.flatMap((i) => paired(D.params(KK, id, src.wave), D.params(K, id, i))))))
				return ctx.status('The unit did not answer.');
			ctx.status(`${src.label} ${from()} copied into ${what}.`);
		},
	});
}

// A list of names in w by hh, as a section's picture: number and name in columns filled downwards, a page of them at
// a time (the arrows at its foot where they are more), the chosen one lit.  A press chooses one and, held, sounds a
// note until it is let go.
//   o.entries() -> [[value, its number as shown, its name]] (those found already), o.cur() the chosen value (null:
//   none of these), o.at { page } the page shown (null: the chosen one's) and o.turned() told when it changes,
//   o.pick(value), o.held a heldNote, o.channel() and o.key() the note heard (a key of null: none), o.watch, o.cls,
//   o.empty() what an empty list says (null: None found)
const LIST_ROW = 22, LIST_COL = 150;
export function nameList(w, hh, o) {
	return picture({ w, h: hh, cls: o.cls || 'mslist', watch: o.watch, draw: (g) => {
		const all = o.entries(), cur = o.cur(), L = o.at;
		const rows = Math.max(1, Math.floor((hh - 30) / LIST_ROW)), cols = Math.max(1, Math.floor((w - 8) / LIST_COL)), per = rows * cols;
		const pages = Math.max(1, Math.ceil(all.length / per)), at0 = all.findIndex(([v]) => v === cur);
		const page = Math.min(pages - 1, L.page ?? Math.max(0, Math.floor(at0 / per)));
		const cw = (w - 8) / cols;
		all.slice(page * per, (page + 1) * per).forEach(([v, n, name], i) => {
			const x = 4 + Math.floor(i / rows) * cw, y = 4 + (i % rows) * LIST_ROW, on = v === cur;
			const r = g.rect(x, y, cw - 6, LIST_ROW - 2, { rx: 3, fill: on ? 'sel' : '#00000000', cursor: 'pointer', role: on ? null : 'over-row' });
			g.text(x + 7, y + 14, n, { size: 10, font: 'mono', fill: on ? 'white' : 'accent' });
			g.text(x + 7 + (n.length + 1) * 6.6, y + 14, name || '—', { size: 12, fill: on ? 'white' : 'text' });
			r.on = {
				down: (e) => {
					if (e.button !== 0)
						return false;
					o.pick(v);
					if (o.held)
						o.held.press(o.channel, o.key(), 200);
					return true;
				},
				up: () => o.held && o.held.release(),
			};
		});
		if (!all.length)
			g.text(12, 20, (o.empty && o.empty()) || 'None found', { size: 12, fill: 'faint' });
		if (pages > 1) {
			const y = hh - 22, turn = (d) => ({ click: () => { L.page = Math.max(0, Math.min(pages - 1, page + d)); o.turned(); } });
			g.text(w / 2, y + 14, `${page + 1} / ${pages}`, { size: 10.5, fill: 'dim', anchor: 'middle', font: 'mono' });
			g.rect(w / 2 - 70, y, 34, 18, { rx: 3, fill: 'pane2', stroke: 'line2', cursor: 'pointer', opacity: page ? 1 : 0.35 }).on = page ? turn(-1) : null;
			g.text(w / 2 - 53, y + 13, '◀', { size: 10, fill: 'text', anchor: 'middle' });
			g.rect(w / 2 + 36, y, 34, 18, { rx: 3, fill: 'pane2', stroke: 'line2', cursor: 'pointer', opacity: page < pages - 1 ? 1 : 0.35 }).on = page < pages - 1 ? turn(1) : null;
			g.text(w / 2 + 53, y + 13, '▶', { size: 10, fill: 'text', anchor: 'middle' });
		}
	} });
}
