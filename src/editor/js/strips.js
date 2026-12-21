// What the edit pages are laid out with besides the bands (ui.js): a set of like items as vertical strips, an item a
// column and a group a row across them; the key strips and the part strip of a page's head; a performance's parts as
// thin rows; the controls those take (a slider, a sound's name box, a list given by hand, a curve that picks itself).
// All of them widget trees, as ui.js's.

import { h, picture, live, signal, watchSignal, watchStore, valueDrag, mixedCase, toggleFade, rangeEnd, fader, hslider, activity } from './ui.js';
import { metrics } from './theme.js';
import { view } from './view.js';
import { noteName } from './map.js';
import { platform } from './platform.js';

export const COLUMN = metrics.column;

// ------------------------------------------------------------------ controls

// a list of labels chosen from by hand, drawn as a parameter's picker is: index() the one chosen, pick(i) chooses
export function listOf(labels, index, pick, o = {}) {
	const p = { name: o.title || '', min: 0, max: labels.length - 1, fmt: {} };
	const source = { bind() {}, get: () => index(), set: (at, q, v) => pick(Math.max(0, Math.min(labels.length - 1, Math.round(v)))) };
	const c = { tag: 'ctl', kind: 'dropdown', store: source, at: { base: o.key || 0 }, p, o, labels };
	return o.label === undefined ? c : h('div', { class: 'ctl' }, o.label ? h('label', {}, o.label) : null, c);
}

// A value as a bar in its box, dragged sideways and double-clicked to type (a part's level, pan and sends): o.rnd(v)
// the value drawn as stripes (a random pan), o.text(v) its text; o.upright: standing, dragged up and down, o.tag a
// short name under it (the palette's envelopes); o.nowheel: the wheel is left to what scrolls under it
export function slider(store, at, name, o = {}) {
	const p = typeof name === 'object' ? name : store.param(at, name);
	if (p.absent)
		return null;
	return { tag: 'ctl', kind: 'slider', store, at, p, o };
}

// A channel's activity (channels.js) as a bar on its side, as wide as its cell: green, orange from half, red near the
// top
export const meter = (C, at) => picture({ w: 0, h: 14, fill: true, cls: 'pmeter', title: 'The notes the part plays', watch: C.watchLevel(at), lazy: true,
	draw: (g, W) => {
		const v = C.level(at);
		g.rect(0.5, 3.5, Math.max(0, W - 1), 7, { rx: 3, fill: 'well', stroke: 'line' });
		if (v >= 0.004)
			g.rect(1.5, 4.5, Math.max(0, (W - 3) * v), 5, { rx: 2, fill: v > 0.9 ? 'red' : v > 0.5 ? 'orange' : 'green', opacity: 0.85 });
	} });

// The mixer's strips in their box, as tall as the pane leaves it: where that is too short for a whole strip, the
// strips' parts marked `opt` (the pan and send knobs) are left out and the faders take what there is.
// o.before and o.after: nodes at its left and right (the arrows to its other groups); o.cls a class of its own (wide)
const mixerAt = {};
export function mixerBox(strips, o = {}) {
	const short = signal();
	const box = live(watchSignal(short), () => h('div', { class: `mixer${o.cls ? ` ${o.cls}` : ''}${mixerAt.short ? ' short' : ''}`, onbox: (b) => {
		const s = b.height < 500;
		if (b.height && s !== !!mixerAt.short) {
			mixerAt.short = s;
			short.emit();
		}
	} }, strips));
	return o.before || o.after ? h('div', { class: 'mixrow' }, o.before || null, box, o.after || null) : box;
}

// a mixer strip's level alone beside its channel's activity (C channels.js, cat the channel)
export const levelAlone = (S, at, level, label, C, cat) => h('div', { class: 'levels' }, h('div', { class: 'grow' }, h('div', { class: 'pair' },
	fader(S, at, level, { label, h: 80, fill: true }), activity(C, cat))));
// A part's strip on the mixer (mixerBox): o.head its heading, then kids (the sound it plays, its controls, its
// buttons); o.sel the part chosen, o.idle dimmed, o.reveal scrolled to (none where the page reveals no part), o.onclick
export const mixStrip = (o, ...kids) => h('div', { class: 'strip' + (o.sel ? ' sel' : '') + (o.idle ? ' idle' : ''), ...(o.reveal !== undefined ? { reveal: o.reveal } : {}),
	onclick: o.onclick }, h('div', { class: 'head' }, o.head), ...kids);
// the sound a strip's part plays, its bank small over its name; a click (onclick) chooses another; rhythm: its bank in
// the rhythm sets' colour (undefined: no colour of its own)
export const stripSound = (title, onclick, bank, name, rhythm) => h('div', { class: 'pname', title, onclick },
	h('small', rhythm === undefined ? {} : { class: rhythm ? 'rhy' : '' }, bank), name);
// a strip's buttons at its foot, each { label, title, disabled, run } (null: none), a press not choosing the strip
export const stripButtons = (...bs) => h('div', { class: 'eb' }, bs.filter(Boolean).map((b) => h('button',
	{ title: b.title, ...('disabled' in b ? { disabled: b.disabled } : {}), onclick: (e) => { e.stopPropagation(); b.run(); } }, b.label)));

// a sound's name box on one line: its bank and number in small capitals, its name, ▾; a click opens the browser
export const soundBox = (bank, name, rhythm, onclick, title = 'Choose the sound in the sound browser') =>
	h('div', { class: 'snd', title, onclick }, h('small', { class: rhythm ? 'rhy' : null }, bank), h('span', {}, name || '—'), h('span', { class: 'dd' }, '▾'));

// A velocity curve that is its own picker: the curve the parameter names out of the machine's own, its number in the
// corner; the wheel or a drag steps it, a click lists the curves drawn.  Without the curves (a real unit, not read)
// the number alone is the control.  o.fixed false: the list has no FIXED before its curves.
export function curvePick(store, at, name, curves, o = {}) {
	const p = store.param(at, name);
	if (p.absent)
		return null;
	const W = o.w || 56, H = o.h || 64, pad = 3;
	const of = (v) => (curves ? curves[v - p.min - (o.fixed === false ? 0 : 1)] : null);
	const top = curves ? Math.max(...curves.flat(), 1) : 1;
	const draw = (v, w, hh) => (g) => {
		const c = of(v), d = [];
		for (let x = 0; x < 128; x += 3)
			d.push(`${(pad + x / 127 * (w - 2 * pad)).toFixed(1)},${(hh - pad - (c ? c[x] / top : 0.5) * (hh - 2 * pad)).toFixed(1)}`);
		g.path('M' + d.join(' L'), { fill: 'none', stroke: o.color || 'accent', width: 1.6, dash: c ? '' : '3,3' });
	};
	const drag = valueDrag(store, at, p, 8);
	let moved = false;
	const face = picture({ w: W, h: H, cls: 'env curvepick', title: `${p.name}: wheel or drag to step, click for the curves`, watch: watchStore(store, at),
		on: {
			down: (e) => { moved = false; return drag.down(e); },
			move: (e) => { if (Math.abs(e.dy) > 3) moved = true; drag.move(e); },
			wheel: drag.wheel,
			// a press let go where it was made lists the curves
			up: (e) => {
				drag.up(e);
				if (moved)
					return;
				const cur = store.get(at, p);
				let d = null;
				d = view.drop(e.box, () => Array.from({ length: p.max - p.min + 1 }, (_, i) => p.min + i).map((v) =>
					h('div', { class: `crow curve${v === cur ? ' sel' : ''}`, reveal: v === cur, onclick: () => { store.set(at, p, v); d.close(); } },
						picture({ w: 40, h: 26, cls: 'env', draw: draw(v, 40, 26) }), h('span', { class: 'name' }, p.fmt.text(v)))), { width: 120 });
			},
		},
		draw: (g) => {
			const v = store.get(at, p), t = p.fmt.text(v);
			draw(v, W, H)(g);
			g.text(5, 12, /^FIX/i.test(t) ? 'FIX' : t, { size: 9.5, fill: 'dim', font: 'mono' });
			g.text(W - 4, H - 4, '▾', { size: 8, fill: 'faint', anchor: 'end' });
		} });
	return h('div', { class: 'ctl center' }, o.label === '' ? null : h('label', {}, mixedCase(o.label || 'Curve')), face);
}

// ------------------------------------------------------------------ vertical strips

// a control in its columns: n of them, set at the left where it is a column of pickers
export const vc = (k, n = 1, left = false) => h('div', { class: `vc${left ? ' l' : ''}`, style: { width: `${n * COLUMN}px` } }, k || null);

// A set of like items as vertical strips: an item a column four columns wide, a group a row across them.
//   items: [{ label, sw (its on switch, a node), on (false dims it) }]
//   rows:  [[heading, tools, (i) => [[control, columns, left]...]]]; a row no item has a control for is left out
// o.cols: the strips' width in columns (4), o.head: the corner's node
export function strips(items, rows, o = {}) {
	const n = o.cols || 4, SW = n * COLUMN + 16;
	const last = (i) => (i === items.length - 1 ? ' lastcol' : '');
	const cls = (t) => (t.on === false ? ' off' : '');
	const built = rows.filter(Boolean).map(([head, tools, f]) => [head, tools, items.map((_, i) => (f(i) || []).filter(Boolean))])
		.filter(([, , cells]) => cells.some((c) => c.some(([k]) => k)));
	return h('div', { class: 'vgrid', style: { gridTemplateColumns: `136px repeat(${items.length}, ${SW}px)` } },
		h('div', { class: 'vcorner' }, o.head || null),
		items.map((t, i) => h('div', { class: `shead${cls(t)}${last(i)}` }, t.sw || null, h('span', { class: 'name' }, t.label))),
		built.map(([head, tools, cells], r) => {
			const lr = r === built.length - 1 ? ' lastrow' : '';
			return [h('div', { class: `vhead${lr}` }, h('span', {}, head), tools || null),
				items.map((t, i) => h('div', { class: `vcell${cls(t)}${last(i)}${lr}` }, cells[i].map(([k, w, l]) => vc(k, w || 1, l))))];
		}));
}

// [[leaf, parameter], [leaf, parameter]] pairs, each the first's value set into the second, as one step to undo with
// linking off.  With a unit, every leaf of them not yet read whole is read first: a value the editor never heard would
// be copied, or left unsent where the copy's equals it, and undone to.  -> false (nothing set) where the unit did not
// answer
export async function copyPairs(store, pairs) {
	const leaves = new Map();
	for (const [[a], [b]] of pairs)
		for (const l of [a, b])
			leaves.set(`${l.base}:${l.id}`, l);
	if (store.midi && store.midi.connected && store.midi.connected())
		for (const l of leaves.values())
			if (!store.leaf(l).known && !(await store.read(l)))
				return false;
	const was = store.linked;
	store.linked = null;
	try {
		store.group(() => pairs.forEach(([[a, p], [b, q]]) => store.set(b, q, store.get(a, p))));
	} finally {
		store.linked = was;
	}
	return true;
}

// A copy confirmed after a drop: the question, a line of what goes, COPY (ok another word) and Cancel; run() on it;
// more [{ label, run }] other copies offered before it
export function confirmCopy(question, what, run, ok = 'COPY', more = []) {
	const d = view.dialog(() => [h('h3', {}, question), what ? h('p', {}, what) : null,
		h('div', { class: 'grid', style: { marginTop: '10px' } }, h('span', { style: { flex: 1 } }),
			more.map((m) => h('button', { onclick: () => { d.close(); m.run(); } }, m.label)),
			h('button', { class: 'cool', onclick: () => { d.close(); run(); } }, ok),
			h('button', { onclick: () => d.close() }, 'Cancel'))]);
}

// ------------------------------------------------------------------ the head's rows

const BLACK = [1, 3, 6, 8, 10];
export const isBlack = (n) => BLACK.includes(n % 12);

// keys lo to hi drawn a semitone a column (X(n) a key's left, cw a column): a white key reaches under half of each
// black neighbour, the black keys drawn over them; o.hit(n) lights a key
export function drawKeys(g, lo, hi, X, cw, y, H, o = {}) {
	for (let n = lo; n <= hi; n++)
		if (!isBlack(n)) {
			const a = X(n) - (n > lo && isBlack(n - 1) ? cw / 2 : 0), z = X(n + 1) + (n < hi && isBlack(n + 1) ? cw / 2 : 0);
			g.rect(a + 0.5, y, z - a - 1, H, { rx: 1.5, fill: o.hit && o.hit(n) ? '#9cc8ec' : 'cap' });
			if (n % 12 === 0 && z - a > 12)
				g.text(a + 2, y + H - 4, noteName(n), { size: 8.5, fill: 'ink' });
		}
	for (let n = lo; n <= hi; n++)
		if (isBlack(n))
			g.rect(X(n) + 0.5, y, cw - 1, H * 0.6, { rx: 1.5, fill: o.hit && o.hit(n) ? '#3a6f99' : 'key-black' });
}

// A key strip: one height whatever its width.  A column a semitone, at least o.min px; where every key fits, the
// columns widen to fill it; else it shows what fits about o.focus, and ◀ ▶ move it an octave, greyed at the end.
//   o.H its height, o.lo and o.hi its keys (21 to 108), o.at an object that keeps where it is ({ from }),
//   o.paint(g, from, to, X, cw, W) what is drawn, o.watch what it is drawn again for, o.cls; o.picAttrs the drawing's
//   box's handlers, o.over a node over it (at.from and at.cw tell where the keys are)
export function keyStrip(o) {
	const lo = o.lo ?? 21, hi = o.hi ?? 108, at = o.at || {}, moved = signal(), ends = signal();
	let end = [true, true], told = null;
	const pic = picture({ w: 0, h: o.H, fill: true, cls: `kpic${o.cls ? ` ${o.cls}` : ''}`, watch: [watchSignal(moved), ...[o.watch].flat().filter(Boolean)],
		draw: (g, W) => {
			if (!W)
				return;
			const all = hi - lo + 1, fit = Math.max(12, Math.floor(W / o.min)), n = Math.min(all, fit), cw = W / n;
			if (at.from == null || at.focus !== o.focus) {
				// what is chosen kept in view: the strip moves only when it is not
				if (at.from == null || o.focus == null || o.focus < at.from || o.focus > at.from + n - 1)
					at.from = all <= fit ? lo : (o.focus ?? 60) - (n >> 1);
				at.focus = o.focus;
			}
			at.from = Math.max(lo, Math.min(hi - n + 1, at.from));
			const from = at.from, to = from + n - 1;
			at.cw = cw;
			o.paint(g, from, to, (k) => (k - from) * cw, cw, W);
			const now = [from <= lo, to >= hi];
			if (now[0] !== end[0] || now[1] !== end[1]) {
				end = now;
				platform.cancel(told);
				told = platform.timer(() => ends.emit(), 0);
			}
		} });
	const step = (d) => () => { at.from = (at.from ?? lo) + d; moved.emit(); };
	const button = (k, d, label, title) => live(watchSignal(ends), () => h('button', { class: 'scroll', title, disabled: end[k], onclick: step(d) }, label));
	return h('div', { class: 'kstrip', style: { height: `${o.H}px` } }, button(0, -12, '◀', 'An octave down'),
		h('div', { class: 'pic', ...(o.picAttrs || {}) }, pic, o.over || null), button(1, 12, '▶', 'An octave up'));
}

// A rhythm set's keys, each named on a slant above it, the chosen key outlined: name(n) a key's name, cur the chosen
// key or null, pick(n) a press on a key or its name; o.picAttrs and o.over as keyStrip's
export function drumStrip(o) {
	const H = 124, LH = 82;
	return keyStrip({ H, min: 30, lo: o.lo, hi: o.hi, focus: o.cur ?? 48, at: o.at, watch: o.watch, picAttrs: o.picAttrs, over: o.over, paint: (g, from, to, X, cw, W) => {
		for (let n = from; n <= to; n++) {
			const name = o.name(n);
			if (name) {
				const cx = X(n) + cw / 2, on = n === o.cur;
				g.text(cx, LH - 4, name, { size: 11, fill: on ? 'white' : 'dim', weight: on ? 'bold' : 'normal', rotate: -55 });
			}
		}
		drawKeys(g, from, to, X, cw, LH, H - LH, { hit: (n) => n === o.cur });
		if (o.cur != null && o.cur >= from && o.cur <= to)
			g.rect(X(o.cur), LH - 1, cw, H - LH + 1, { rx: 2, fill: 'none', stroke: 'orange', width: 2 });
		g.rect(0, 0, W, H, { fill: '#00000000', cursor: 'pointer' }).on = {
			down: (e) => {
				// a name is over its key's column where it starts, and runs up to the right
				const n = from + Math.max(0, Math.min(to - from, Math.floor((e.y < LH ? e.x - (LH - e.y) * 0.7 : e.x) / cw)));
				o.pick(n);
				return false;
			},
		};
	} });
}

// A performance's parts as the mixer's strips cut to their heads (the part, its channel, its sound), in the key
// strip's place: at least 96 px each, widened to fill where all fit, else ◀ ▶ move them.
//   parts: [{ n (its number as shown), ch, bank, name, rhythm, idle, here, pick(), menu() -> [{ label, run() }] (a
//            right click's: where the part is opened), word (what the menu's head calls it: PART) }]
//   at: an object that keeps where the strip is ({ from, fit })
export function partStrip(parts, at = {}) {
	const moved = signal();
	return live(watchSignal(moved), () => {
		const fit = Math.max(1, at.fit || 13), all = parts.length <= fit;
		const here = parts.findIndex((p) => p.here);
		// the chosen part kept in view
		if (!all && here >= 0 && at.seen !== here) {
			if (here < (at.from || 0) || here >= (at.from || 0) + fit)
				at.from = here - (fit >> 1);
			at.seen = here;
		}
		at.from = all ? 0 : Math.max(0, Math.min(parts.length - fit, at.from || 0));
		const shown = all ? parts : parts.slice(at.from, at.from + fit);
		const go = (d) => () => { at.from += d; moved.emit(); };
		return h('div', { class: 'pstrip' },
			h('button', { class: 'scroll', title: 'The parts before', disabled: at.from <= 0, onclick: go(-8) }, '◀'),
			h('div', { class: 'parts', onbox: (b) => {
				const f = Math.max(1, Math.floor((b.width + 4) / 100));
				if (f !== at.fit) {
					at.fit = f;
					moved.emit();
				}
			} }, shown.map((p) => h('div', { class: `cs${p.here ? ' here' : ''}${p.idle ? ' idle' : ''}`, key: `p${p.n}`,
				title: 'A click chooses the part; a right click for where to open it', onclick: p.pick,
				oncontextmenu: p.menu ? (e) => {
					e.preventDefault();
					const d = view.dialog(() => [h('div', { class: 'menu-head' }, `${p.word || 'PART'} ${p.n}${p.name ? `  ${p.name}` : ''}`),
						...p.menu().map((m) => h('div', { class: 'combo', onclick: () => { d.close(); m.run(); } }, m.label))],
					{ cls: 'ctxmenu', at: { x: e.clientX, y: e.clientY } });
				} : null },
			h('div', { class: 'top' }, h('b', {}, p.n), h('span', {}, p.ch)),
			h('div', { class: 'pname' }, h('small', { class: p.rhythm ? 'rhy' : null }, p.bank), p.name || '—')))),
			h('button', { class: 'scroll', title: 'The parts after', disabled: all || at.from + fit >= parts.length, onclick: go(8) }, '▶'));
	});
}

// the item's tabs: [[id, label]...], on the one shown, pick(id)
export const tabBar = (tabs, on, pick, extra) => h('div', { class: 'tabs' }, tabs.map(([id, label]) =>
	h('button', { class: id === on ? 'on' : null, onclick: () => pick(id) }, label)), extra || null);

// ------------------------------------------------------------------ a performance's parts as rows

// Parts as thin rows under one heading row, across the pane's width: the columns with a priority show in its order
// as the width allows (a 'gap' column counted at its least), and what is left goes to the 'gap' column, else to the
// flex column, which narrows to its least before the rows scroll sideways.
//   cols:  [{ t (heading), w (px, or 'gap'), cell(part) -> node, pri (0 or none: always), tip, head (the heading's
//            own node), min (a 'gap' column's least), flex and least (the column that takes what is left);
//            in a spread table: lead (kept at the left when it scrolls), g (its group's title), gt (a lead
//            column's own title in the groups' row) }]
//   parts: [{ key, open, here, idle, toggle() (its ▸), body() -> nodes (an open row's) }]
//   at:    an object that keeps the width seen ({ w })
// o.cls, o.fixed (the columns as given, no fitting: the grid as wide as they are), o.spread (a table: every column
// shown, sharing the width in its groups, spreadRows)
export function partRows(cols, parts, at = {}, o = {}) {
	const fitted = signal();
	// The columns shown at a width: those with no priority always; the rest in their order while it has room (the
	// meter, which takes what is left of the width and at least c.min, among them).  Where no such column shows, the
	// column marked flex (the sound) takes what is left, and narrows to c.least before the rows scroll sideways.
	const gap = (c) => c.w === 'gap', least = (c) => (gap(c) ? c.min || 0 : c.w);
	const shows = (W) => {
		const show = cols.map((c) => !c.pri);
		let used = 28 + cols.filter((c) => !c.pri).reduce((n, c) => n + least(c), 0), full = false;
		cols.map((c, i) => [c, i]).filter(([c]) => c.pri).sort((x, y) => x[0].pri - y[0].pri).forEach(([c, i]) => {
			if (!full && used + least(c) <= W) {
				show[i] = true;
				used += least(c);
			} else
				full = true;
		});
		return show;
	};
	if (o.spread)
		return spreadRows(cols, parts, o);
	return live(watchSignal(fitted), () => {
		const show = o.fixed ? cols.map(() => true) : shows((at.w || 1340) - 2);
		const on = cols.filter((c, i) => show[i]), spread = on.some((c) => gap(c) && (c.min || c.pri));
		const flex = (c) => !o.fixed && !spread && c.flex;
		const tmpl = `28px ${on.map((c) => (gap(c) ? `minmax(${c.min || 0}px, 1fr)` : flex(c) ? `minmax(${c.least || c.w}px, 1fr)` : `${c.w}px`)).join(' ')}`;
		const min = 28 + on.reduce((n, c) => n + (flex(c) ? c.least || c.w : least(c)), 0);
		const row = (cls, kids, a = {}) => h('div', { class: `prt ${cls}`, style: { gridTemplateColumns: tmpl }, ...a }, kids);
		return h('div', { class: `plist${o.fixed ? '' : ' wide'}${o.cls ? ` ${o.cls}` : ''}`, style: o.fixed ? null : { minWidth: `${min}px` }, onbox: o.fixed ? null : (b) => {
			const was = shows((at.w || 1340) - 2).join();
			at.w = b.width;
			if (shows(b.width - 2).join() !== was)
				fitted.emit();
		} },
		row('phead', [h('span'), cols.filter((c, i) => show[i]).map((c) => c.head || h('span', { title: c.tip || null }, c.t))]),
		parts.map((p) => [row(`${p.open ? ' open' : ''}${p.here ? ' here' : ''}${p.idle ? ' idle' : ''}`,
			[p.toggle ? h('span', { class: 'caret', title: p.open ? 'Close' : 'Open the part’s other values', onclick: p.toggle }, p.open ? '▾' : '▸') : h('span'),
				cols.filter((c, i) => show[i]).map((c) => h('div', { class: c.cls || null }, c.cell(p) || null))], { key: `r${p.key}`, reveal: p.reveal || null }),
		p.open && p.body ? h('div', { class: `pbody${p.here ? ' here' : ''}`, key: `b${p.key}` }, p.body()) : null]));
	});
}
// Every part's voice reserve as a bar a part, as wide as its cell: a bar dragged up and down, its count in it, its
// part under it, a gap after each sixteen; a bar is full at 32 voices (or the most a part may keep, where less),
// and dragged on past its top for more.  names: the parameters, a part each, in `at`
export function reserveBars(store, at, names, o = {}) {
	const H = o.h || 58, TOP = 1, BOT = 12, n = names.length, gaps = Math.ceil(n / 16) - 1;
	const p0 = store.param(at, names[0]), max = p0.max - p0.min || 1, top = Math.min(max, 32);
	const bw = (W) => (W - 8 * gaps) / n, x = (i, W) => i * bw(W) + 8 * Math.floor(i / 16);
	const at_ = (e) => { for (let i = n - 1; i >= 0; i--) if (e.x >= x(i, e.w)) return i; return 0; };
	const set = (i, e) => store.set(at, names[i], p0.min + Math.max(0, Math.min(max, Math.round((1 - (e.y - TOP) / (H - TOP - BOT)) * top))));
	let held = 0;
	return picture({ w: 0, h: H, fill: true, cls: 'pic vreserve', title: 'Voices kept for each part: drag a bar', watch: watchStore(store, at, (q) => !q || names.includes(q.name)),
		on: { down: (e) => { held = at_(e); set(held, e); return true; }, move: (e) => set(held, e) },
		draw: (g, W) => {
			const b = Math.max(3, bw(W) - 3), hh = H - TOP - BOT;
			names.forEach((nm, i) => {
				const v = store.get(at, nm) - p0.min, x0 = x(i, W), f = Math.min(1, v / top);
				g.rect(x0 + 0.5, TOP + 0.5, b, hh, { rx: 3, fill: 'well', stroke: 'line', cursor: 'ns-resize' });
				if (v) {
					g.rect(x0 + 1, TOP + 1 + hh * (1 - f), b - 1, hh * f - 1, { rx: 2, fill: 'accent-dim' });
					g.rect(x0 + 1, TOP + 1 + hh * (1 - f), b - 1, 2, { fill: 'accent' });
					g.text(x0 + b / 2, TOP + 11, String(v), { size: 10, fill: 'text', anchor: 'middle' });
				}
				g.text(x0 + b / 2, H - 2, String(i + 1), { size: b < 14 ? 8.5 : 9.5, fill: 'dim', anchor: 'middle' });
			});
		} });
}

// A table of every part (TONE, MIDI; o.spread): the columns marked lead (the part, its sound) keep their widths and
// stay at the left when the table scrolls sideways; the others share the pane's width, each at least c.w and at most
// SPREAD times it, so a table of few columns is no wider than they need.  Columns with a group (c.g) stand under its
// title, a rule before each group.
const SPREAD = 1.6, CARET = 28;
function spreadRows(cols, parts, o) {
	const cap = (c) => Math.round(c.w * SPREAD);
	const tmpl = `${CARET}px ${cols.map((c) => (c.lead ? `${c.w}px` : `minmax(${c.w}px, ${cap(c)}px)`)).join(' ')}`;
	const min = CARET + cols.reduce((n, c) => n + c.w, 0), most = CARET + cols.reduce((n, c) => n + (c.lead ? c.w : cap(c)), 0);
	// a lead column's place at the left, the pane's padding taken off
	const left = (i) => CARET + cols.slice(0, i).reduce((n, c) => n + c.w, 0) - 16;
	const first = (i) => !cols[i].lead && (i === 0 || cols[i - 1].lead || cols[i - 1].g !== cols[i].g);
	const cls = (c, i) => `${c.cls || ''}${c.lead ? ' lead' : ''}${first(i) ? ' g0' : ''}`.trim() || null;
	const style = (c, i) => (c.lead ? { left: `${left(i)}px` } : null);
	const row = (kind, kids, a = {}) => h('div', { class: `prt ${kind}`, style: { gridTemplateColumns: tmpl }, ...a }, kids);
	return h('div', { class: `plist spread${most > 1300 ? ' wide' : ''}${o.cls ? ` ${o.cls}` : ''}`, style: { minWidth: `${min}px` } },
		// (a group's title in its first column's cell, running on over the cells after it; a lead column's own, gt)
		cols.some((c) => c.g) ? row('phead gh', [h('span', { class: 'lead', style: { left: '-16px' } }),
			cols.map((c, i) => h('span', { class: cls(c, i), style: style(c, i) }, first(i) ? c.g || '' : c.gt || ''))]) : null,
		row('phead', [h('span', { class: 'lead', style: { left: '-16px' } }), cols.map((c, i) => h('span', { class: cls(c, i), style: style(c, i), title: c.tip || null }, c.head || c.t))]),
		parts.map((p) => row(`${p.here ? ' here' : ''}${p.idle ? ' idle' : ''}`,
			[h('span', { class: 'lead', style: { left: '-16px' } }), cols.map((c, i) => h('div', { class: cls(c, i), style: style(c, i) }, c.cell(p) || null))], { key: `r${p.key}`, reveal: p.reveal || null })));
}

// the column that takes what is left of the width
export const GAP = { t: '', w: 'gap', cell: () => null };

// a part's key range drawn small in its row (span() its ends as shares of all the keys, fade() its fades'), drawn again
// as the part changes; a click goes where `go` says (SPLITS); title its tooltip, where it is another range
export const rowRange = (store, at, span, color, go, title = 'The key range: SPLITS') => h('div', { class: 'rrange', title, onclick: go },
	picture({ w: 88, h: 16, cls: 'krange', watch: watchStore(store, at), draw: (g, w) => {
		const x = (f) => 1 + Math.max(0, Math.min(1, f)) * (w - 2), [a, z, fa, fz] = span();
		g.rect(0.5, 2.5, w - 1, 11, { rx: 2, fill: 'well', stroke: 'line' });
		if (fa < a || fz > z)
			g.path(`M${x(fa)},13 L${x(a)},4 L${x(z)},4 L${x(fz)},13 Z`, { fill: color || 'accent', opacity: 0.35 });
		g.rect(x(a), 4, Math.max(1, x(z) - x(a)), 9, { rx: 1.5, fill: color || 'accent', opacity: 0.85 });
	} }));

// A key range over all 128 keys (a part's in SPLITS), under the keyboard splitKeys draws once in the heading: the
// range's ends dragged by their white grips, its fades (names.fadeLower, fadeUpper: where the machine has them) by a
// dot at each slope's foot, shown while the fade has a width; an end dragged keeps its fade's far foot (endDrag); a double-click beside the range, or on
// an end or a fade's dot, toggles that side's fade (toggleFade).  o.w its width; o.lo and o.hi the values it spans
// where they are not the keys (a velocity range's 1 to 127, under splitScale's numbers), its ends' text then theirs
export const splitKeys = (o = {}) => {
	const W = o.w || 960, cw = W / 128;
	return picture({ w: W, h: 20, cls: 'pic splitkeys', title: o.title || null, draw: (g) => drawKeys(g, 0, 127, (k) => k * cw, cw, 0, 20) });
};
export const splitScale = (o = {}) => {
	const W = o.w || 240, lo = o.lo ?? 1, hi = o.hi ?? 127, X = (v) => ((v - lo) / (hi - lo + 1)) * W;
	return picture({ w: W, h: 20, cls: 'pic splitkeys', title: o.title || null, draw: (g) => {
		g.rect(0, 2, W, 16, { rx: 2, fill: 'well' });
		for (const v of [lo, 32, 64, 96, hi]) {
			g.rect(Math.round(X(v)) + 0.5, 2, 1, 4, { fill: 'line2' });
			g.text(Math.min(W - 2, Math.max(2, X(v))), 15, String(v), { size: 9, fill: 'dim', anchor: v === lo ? 'start' : v === hi ? 'end' : 'middle' });
		}
	} });
};
export function splitStrip(store, at, names, o = {}) {
	const lo0 = o.lo ?? 0, N = (o.hi ?? 127) - lo0 + 1, keys = o.lo == null && o.hi == null;
	const W = o.w || 960, cw = W / N, X = (k) => (k - lo0) * cw, B = 22;
	const get = (n) => (n && !store.param(at, n).absent ? store.get(at, n) : 0);
	const has = (n) => !!n && !store.param(at, n).absent;
	const key = (e) => lo0 + (e.x / e.w) * N;
	const drag = (set) => ({ down: () => { if (o.grab) o.grab(); return true; }, move: (e) => set(key(e)) });
	const on = has(names.fadeLower) || has(names.fadeUpper) ? { dblclick: (e) => toggleFade(store, at, names, Math.floor(key(e))) } : null;
	return picture({ w: W, h: B + 2, cls: 'pic splitstrip', on, watch: watchStore(store, at), draw: (g) => {
		const lo = get(names.lower), hi = get(names.upper), fl = get(names.fadeLower), fu = get(names.fadeUpper);
		const a = X(lo), z = X(hi + 1), fa = X(Math.max(lo0, lo - fl)), fz = X(Math.min(lo0 + N, hi + 1 + fu));
		g.rect(0, 1, W, B, { rx: 3, fill: 'well' });
		if (fl || fu)
			g.path(`M${fa},${B} L${a},2 L${z},2 L${fz},${B} Z`, { fill: o.color || 'accent', opacity: 0.3 });
		g.rect(a, 2, Math.max(0, z - a), B - 1, { rx: 2, fill: o.color || 'accent', opacity: 0.85 });
		if (z - a > 70)
			g.text(a + 8, 16, keys ? `${noteName(lo)} – ${noteName(hi)}` : `${lo} – ${hi}`, { size: 11, fill: 'white' });
		if (fl)
			g.text(fa - 4, 16, `fade ${fl}`, { size: 9.5, fill: 'dim', anchor: 'end' });
		if (fu)
			g.text(fz + 4, 16, `fade ${fu}`, { size: 9.5, fill: 'dim' });
		// the ends taken a little wider than drawn
		g.rect(a - 2, 0, 4, B + 2, { rx: 1, fill: 'white' });
		g.rect(z - 2, 0, 4, B + 2, { rx: 1, fill: 'white' });
		g.rect(a - 6, 0, 12, B + 2, { fill: 'white', opacity: 0, cursor: 'ew-resize' }).on = rangeEnd(store, at, names, true, key, o);
		g.rect(z - 6, 0, 12, B + 2, { fill: 'white', opacity: 0, cursor: 'ew-resize' }).on = rangeEnd(store, at, names, false, key, o);
		// a fade's dot only while it has a width (a double-click makes one)
		if (has(names.fadeLower) && fl)
			g.circle(fa, B - 1, 3.5, { fill: 'white', cursor: 'ew-resize' }).on = { ...drag((k) => store.set(at, names.fadeLower, get(names.lower) - Math.round(k))),
				dblclick: () => toggleFade(store, at, names, 0, 'lower') };
		if (has(names.fadeUpper) && fu)
			g.circle(fz, B - 1, 3.5, { fill: 'white', cursor: 'ew-resize' }).on = { ...drag((k) => store.set(at, names.fadeUpper, Math.round(k) - get(names.upper) - 1)),
				dblclick: () => toggleFade(store, at, names, 0, 'upper') };
	} });
}

// A mixer strip's level beside its channel's expression, and its channel's pitch bend below (channels.js): the
// channel the one the part takes (chan(): channels.js's, where it is not ctx.partChannel's), and drawn again when that
// changes
export function levels(ctx, p, at, level, rx, chan = () => ctx.partChannel(p)) {
	const S = ctx.store;
	return live(watchStore(S, at, (q) => !q || rx.test(q.name)), () => {
		const C = ctx.channels, cat = chan();
		const heard = cat.port ? ' (MIDI IN B: shown as heard, the editor plays MIDI IN A)' : '';
		return h('div', { class: 'levels' }, h('div', { class: 'grow' }, h('div', { class: 'pair' },
			fader(S, at, level, { label: 'Vol', h: 80, fill: true }), fader(C, cat, 'Expression', { label: 'Exp', h: 80, fill: true, color: 'green-dim' }),
			activity(C, cat))),
		hslider(C, cat, 'Bend', { label: '', w: 80, spring: 8192, title: `Pitch bend, channel ${cat.ch + 1}${heard}` }));
	});
}
