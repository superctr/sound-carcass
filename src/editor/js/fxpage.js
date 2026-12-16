// One effects page for every machine: the routing as the page, every block a card in the order the signal runs
// (sources at the left, outputs at the right, wires between the cards' heads), the chosen block's parameters in a
// panel beside or under it, and, where the pane has room left, its neighbours' panels after it.  No machine's
// knowledge here: a machine's page describes its blocks and hands them over.
//
// fxPage(d) -> node.  d:
//   key        the page's name, under which the pane's size and the panels' heights are kept
//   blocks     [block...]
//   chain      the signal's order: a block's id, an array a series, an array of arrays paths side by side
//              (['in', 'eq', [['er'], ['rev']], 'gate', 'out'])
//   under      { id: anchor }: a block (a control's) set under the column that holds anchor
//   wires      [[from, to, kind]]: wires besides the chain's; kind 'send', 'out', 'ctl'
//   selected   the chosen block's id; choose(id) chooses another (the page drawn again)
//   again()    draws the page again (the pane's size changed)
//   move(id, order)  a movable block's new place: the ids of its series in their new order (not drawn yet)
//   links      false: the chain is a series of columns placed alone, and wires are d.wires' only (a synth's routing)
//   below      { id: anchor }: the column that holds id starts under the anchor's card (a send column under the
//              inserts' row), on the anchor's row
//   orderOk(id, order), orderLabel(order)  whether the unit takes an order of a movable series, and its name
//   swap       true: the movable blocks trade places wherever they stand (a drop on another swaps the two), one row of
//              them all; move(id, order) is told the order with the two swapped
//   frames     [{ id, ids, title, head }]: a dashed frame round the column that holds ids (a group of blocks), its
//              title and head (a node: the group's order, its switches) along its top; while a block is dragged the
//              frames it is not in dim
//   breaks     [id]: the column that holds id (or the frame of that id) starts a row of its own
// A block:
//   id, title, kind ('source', 'insert', 'send', 'output', 'control', 'end')
//   tag        a short text after the title (the type's short name; a chip's head shows it)
//   on, type, output   controls as { store, at, p }: the switch in the head, the type (a switch for four choices
//              or fewer, else a picker; type.browse() opens a browser of the types in place of a long list), where
//              it goes
//   levels     [{ store, at, p, label, key }]: small sliders (key: the same as a group's item's, where one holds it)
//   primary    [{ store, at, p, label }], at most four: knobs on a roomy card, a line of their values otherwise
//   minis      [{ store, at, p, label }]: small sliders on one line, their names in them (a source's sends)
//   lines      [[n, text, off]]: a control's card, its assigns as lines
//   inner      a type's own chain of blocks: { items: [{ id, label, short, on }], order: [id...], move(id, order),
//              ok(order), label(order) }: chips with grips on the card and in the panel's head, dragged to reorder
//   w          an end's width; another's open (not a chip), where it is narrower than the rest (a summary's)
//   body       { node, h }: a node of the block's own on an open card, h pixels tall (a table, a picture)
//   slim       a source of many alike (a performance's parts): as a chip, a thinner head, its column's cards closer
//   badges     ['C1'...]: the controls aimed at it
//   groups     the panel's groups in the unit's order: { title, items: [{ node, cols, primary, h, key, badges, aimed }] } or a
//              node of its own { title, node, cols, h, fit(cols) } (assignGroup; fit: the node made for fewer columns, where
//              it can be); badges the controls aimed at an item, on its label,
//              aimed the same not shown (a badge in the head brings the page that holds it)
//   description, drawing (a node, or a function giving one), dtitle and dtag (the panel's head, if not the card's)
//   movable, locked
//   linked, pick(e)   chosen with the chosen one (outlined as it is); a click on the card, in place of choosing it

import { h, picture, live, watchStore, watchSignal, signal, knob, choice, select, toggle, cell, line, band, stack, addClass } from './ui.js';
import { platform } from './platform.js';
import { slider } from './strips.js';
import { metrics } from './theme.js';
import { TYPE_BROWSE } from './typebrowser.js';
import { view } from './view.js';

const COLUMN = metrics.column;
// a card's measures: its width open and as a chip, its head, its body's rows
const CARD_W = 3 * COLUMN, CHIP_W = 160, HEAD = 26, PAD_T = 6, PAD_B = 8, GAP = 5;
const ROW = { pick: 22, switch: 18, level: 18, out: 22, line: 15, sum: 15, prim: 76, chips: 20 };
// the map's gaps: between columns, paths, wrapped rows, a column and what stands under it; its margins
const GX = 32, GY = 10, ROWGAP = 36, UNDER = 10, PADL = 16, PADR = 12, PADT = 6, PADB = 14, LANE = 7;
// the detail beside the map at least eight columns wide; the gaps between the map and the panels, and between panels
const DETAIL_MIN = 8 * COLUMN + 24, SIDE_GAP = 16, STACK_GAP = 16, PANEL_GAP = 12;
// the arrangements tried in order, the first that fits kept: side (the detail beside the map) or stack (under it);
// open (cards with their primary parameters as knobs), normal (as a line), chip (heads alone); a map that does not
// fit the pane's width in one row, wrapped, its cards readable before they are chips
const TRIES = [['side', 'open'], ['side', 'normal'], ['stack', 'open'], ['stack', 'normal'],
	['side', 'open', true], ['side', 'normal', true], ['stack', 'open', true], ['stack', 'normal', true],
	['side', 'chip'], ['stack', 'chip'], ['stack', 'chip', true], ['side', 'chip', true]];

// a frame's padding round its cards and its head's height; the gap over a row a frame starts (its head is room enough)
const FRAME_P = 10, FRAME_H = 30, FRAME_GAP = 22;

const WIRE = { ins: ['accent', null, 1.6], out: ['green', null, 1.6], send: ['orange', '5,4', 1.4], ctl: ['dim', '2,3', 1.2] };

// what is kept between drawings: each page's pane, the panels' heights as measured
const rooms = new Map(), heights = new Map();

const pOf = (c) => c.store.param(c.at, c.p);
const labelsOf = (c) => pOf(c).fmt.labels || [];
const isSwitch = (c) => { const n = labelsOf(c).length; return n > 0 && n <= 4; };


// ------------------------------------------------------------------ dragging to reorder

// A row of blocks the unit lets reorder (a series of cards, a type's own chain): { key, order, slots: Map(id ->
// { x, y, w, h }), label(order), ok(order), move(id, order) }.  A grip pressed and moved lifts its block: its old place
// a dashed outline, the block following the pointer along the row, an orange bar where it would land with the name
// of the order that gives, the places that would give an order the unit does not take dimmed.  Let go, the new order
// is handed to move().
const dragged = signal();
let drag = null;

// where the dragged block lands: the order, the bar's place; in a row of swaps (row.swap), the block under the dragged
// one's middle trades places with it (on: that block)
function landing(D) {
	const { row, id, dx } = D;
	if (row.swap) {
		const me = row.slots.get(id), cx = me.x + me.w / 2 + dx, cy = me.y + me.h / 2 + (D.dy || 0);
		const on = row.order.find((x) => { const s = row.slots.get(x); return x !== id && cx >= s.x && cx <= s.x + s.w && cy >= s.y - 6 && cy <= s.y + s.h + 6; });
		return { order: on ? row.order.map((x) => (x === id ? on : x === on ? id : x)) : row.order, on: on || null, x: 0 };
	}
	const me = row.slots.get(id), centre = me.x + me.w / 2 + dx;
	const others = row.order.filter((x) => x !== id);
	const at = others.filter((x) => { const s = row.slots.get(x); return s.x + s.w / 2 < centre; }).length;
	const order = [...others.slice(0, at), id, ...others.slice(at)];
	const prev = at ? row.slots.get(others[at - 1]) : null, next = at < others.length ? row.slots.get(others[at]) : null;
	const x = prev && next ? (prev.x + prev.w + next.x) / 2 : prev ? prev.x + prev.w + 4 : next.x - 4;
	return { order, x };
}
const okOrder = (row, order) => !row.ok || row.ok(order);

function grabber(row, id) {
	return {
		down: (e) => {
			if (e.button !== 0)
				return false;
			drag = { row, id, dx: 0, moving: false };
			return true;
		},
		move: (e) => {
			if (!drag || drag.row.key !== row.key)
				return;
			drag.dx = e.dx;
			drag.dy = e.dy;
			if (!drag.moving && Math.abs(e.dx) + Math.abs(e.dy) > 4)
				drag.moving = true;
			if (drag.moving)
				dragged.emit();
		},
		up: () => {
			const D = drag;
			drag = null;
			if (!D || !D.moving)
				return;
			dragged.emit();
			const { order } = landing(D);
			if (order.join() !== D.row.order.join() && okOrder(D.row, order))
				platform.timer(() => D.row.move(D.id, order), 0);
		},
	};
}

// what is drawn over a row while one of its blocks is dragged: its old place, the places that would not take it, the
// block lifted, the bar where it lands and its order's name; nothing at other times.  top: the room above the row
// for the name
function dragOverlay(row, w, hh, name, top = 18) {
	return live(watchSignal(dragged), () => {
		const D = drag;
		if (!D || !D.moving || D.row.key !== row.key)
			return h('i', { class: 'dragov off' });
		const me = row.slots.get(D.id), L = landing(D);
		if (row.swap)
			return picture({ w, h: hh + top + 6, cls: 'dragov', draw: (g) => {
				g.rect(me.x + 0.5, top + me.y + 0.5, me.w - 1, me.h - 1, { rx: 4, fill: 'bg', stroke: 'line2', dash: '3,3' });
				for (const x of row.order)
					if (x !== D.id && !okOrder(row, row.order.map((y) => (y === D.id ? x : y === x ? D.id : y)))) {
						const s = row.slots.get(x);
						g.rect(s.x, top + s.y, s.w, s.h, { rx: 4, fill: '#00000099', stroke: 'none' });
					}
				const ok = !L.on || okOrder(row, L.order);
				if (L.on) {
					const s = row.slots.get(L.on);
					g.rect(s.x - 2, top + s.y - 2, s.w + 4, s.h + 4, { rx: 5, fill: 'none', stroke: ok ? 'orange' : 'red', width: 2 });
				}
				const lx = Math.max(0, Math.min(w - me.w, me.x + D.dx)), ly = Math.max(0, top + me.y + (D.dy || 0));
				g.rect(lx, ly, me.w, me.h, { rx: 4, fill: 'pane2', stroke: 'orange', width: 1.5 });
				g.text(lx + 8, ly + me.h / 2 + 4, name(D.id), { fill: 'white', size: 11, weight: 'bold' });
				const t = L.on && row.label ? row.label(L.order) : '';
				if (t) {
					const s = row.slots.get(L.on), tw = t.length * 6.6 + 12, tx = Math.max(0, Math.min(w - tw, s.x + s.w / 2 - tw / 2)), ty = Math.max(0, top + s.y - 19);
					g.rect(tx, ty, tw, 15, { rx: 3, fill: ok ? 'orange' : 'red', stroke: 'none' });
					g.text(tx + tw / 2, ty + 11, t, { fill: 'ink', size: 10.5, weight: 'bold', font: 'mono', anchor: 'middle' });
				}
			} });
		return picture({ w, h: hh + top + 6, cls: 'dragov', draw: (g) => {
			g.rect(me.x + 0.5, top + me.y + 0.5, me.w - 1, me.h - 1, { rx: 4, fill: 'bg', stroke: 'line2', dash: '3,3' });
			for (const x of D.row.order)
				if (x !== D.id) {
					const others = D.row.order.filter((y) => y !== D.id), i = others.indexOf(x);
					if (!okOrder(D.row, [...others.slice(0, i), D.id, ...others.slice(i)])) {
						const s = row.slots.get(x);
						g.rect(s.x, top + s.y, s.w, s.h, { rx: 4, fill: '#00000099', stroke: 'none' });
					}
				}
			const lx = Math.max(0, Math.min(w - me.w, me.x + D.dx));
			g.rect(lx, top + me.y - 3, me.w, me.h, { rx: 4, fill: 'pane2', stroke: 'orange', width: 1.5 });
			g.text(lx + 8, top + me.y - 3 + me.h / 2 + 4, name(D.id), { fill: 'white', size: 11, weight: 'bold' });
			const ok = okOrder(D.row, L.order);
			// (a row of a map of several rows: the bar and the order's name at that row's height)
			const by = row.band ? row.band.y : 0, bh = row.band ? row.band.h : hh, ty = row.band ? top + by - 22 : 0;
			g.rect(L.x - 2, top + by - 4, 4, bh + 8, { rx: 2, fill: ok ? 'orange' : 'red', stroke: 'none' });
			const t = row.label ? row.label(L.order) : '';
			if (t) {
				const tw = t.length * 6.6 + 12, tx = Math.max(0, Math.min(w - tw, L.x - tw / 2));
				g.rect(tx, ty, tw, 15, { rx: 3, fill: ok ? 'orange' : 'red', stroke: 'none' });
				g.text(tx + tw / 2, ty + 11, t,{ fill: 'ink', size: 10.5, weight: 'bold', font: 'mono', anchor: 'middle' });
			}
		} });
	});
}

// a grip and a name, which drag their block
function gripLabel(row, id, label, w, hh, off) {
	return picture({ w, h: hh, cls: 'grip', title: 'Drag to change the order', on: row ? grabber(row, id) : null, draw: (g) => {
		for (let y = hh / 2 - 4; y <= hh / 2 + 4; y += 4)
			for (const x of [3, 7])
				g.circle(x, y, 1.1, { fill: 'dim' });
		if (label)
			g.text(13, hh / 2 + 4, label, { fill: off ? 'faint' : 'text', size: 11 });
	} });
}

// A type's own chain as chips: the card's small ones (grip and short name), the panel's big ones (grip, name, switch)
const chipW = (it, big) => Math.round(big ? it.label.length * 7 + 22 + (it.on ? 34 : 0) : it.short.length * 6.8 + 21);
function innerRow(key, b, big) {
	const I = b.inner, byId = new Map(I.items.map((i) => [i.id, i]));
	const hh = big ? 24 : 18, gap = big ? 14 : 9;
	const slots = new Map();
	let x = 0;
	for (const id of I.order) {
		const w = chipW(byId.get(id), big);
		slots.set(id, { x, y: 0, w, h: hh });
		x += w + gap;
	}
	const W = Math.max(0, x - gap);
	const row = { key, order: I.order, slots, label: I.label, ok: I.ok, move: I.move };
	const offOf = (it) => !!(it.on && !it.on.store.get(it.on.at, it.on.p));
	const chips = I.order.map((id, k) => {
		const it = byId.get(id), s = slots.get(id), off = offOf(it);
		const tw = s.w - (big && it.on ? 34 : 0);
		return [k ? h('i', { style: { left: `${s.x - gap / 2 - 3}px`, top: `${hh / 2 - 8}px` } }, '›') : null,
			h('div', { class: `chipb${off ? ' off' : ''}`, key: id, style: { left: `${s.x}px`, width: `${s.w}px`, height: `${hh}px` } },
				live(it.on ? watchStore(it.on.store, it.on.at) : null, () => gripLabel(row, id, big ? it.label : it.short, tw - 2, hh - 2, offOf(it))),
				big && it.on ? toggle(it.on.store, it.on.at, it.on.p, { label: '' }) : null)];
	});
	return h('div', { class: `chips${big ? ' big' : ''}`, style: { width: `${W}px`, height: `${hh}px` } }, chips,
		h('div', { class: 'dragat', style: { top: `${-18}px` } }, dragOverlay(row, W, hh, (id) => (big ? byId.get(id).label : byId.get(id).short))));
}

// a control's label with the badges of the controls aimed at its parameter
function withBadges(node, list) {
	if (!list || !list.length || !node || !node.kids)
		return node;
	return { ...node, kids: node.kids.map((k) => (k && k.tag === 'label' ? { ...k, attrs: { ...k.attrs, class: 'badged' },
		kids: [...k.kids, ...list.map((x) => h('span', { class: 'badge' }, x))] } : k)) };
}

// ------------------------------------------------------------------ the cards

function bodyRows(b, dens) {
	const rows = [];
	if (b.type)
		rows.push(isSwitch(b.type) ? ROW.switch : ROW.pick);
	if (b.inner)
		rows.push(ROW.chips);
	if (b.minis && b.minis.length)
		rows.push(ROW.level);
	for (const _ of b.levels || [])
		rows.push(ROW.level);
	if (b.output)
		rows.push(ROW.out);
	if (b.lines && b.lines.length)
		rows.push(b.lines.length * ROW.line + (b.lines.length - 1) * 2);
	if (b.body)
		rows.push(b.body.h);
	const prim = b.primary || [];
	if (prim.length && dens === 'normal')
		rows.push(ROW.sum);
	if (prim.length && dens === 'open')
		rows.push(ROW.prim);
	return rows;
}

const endW = (b) => b.w || Math.max(54, Math.round(b.title.length * 7 + 28));
const SLIM_H = 22, SLIM_GY = 4;
function cardSize(b, dens) {
	if (b.kind === 'end')
		return { w: endW(b), h: 26 };
	if (b.slim && dens === 'chip')
		return { w: CHIP_W, h: SLIM_H, slim: true };
	const w = dens === 'chip' ? CHIP_W : b.w || CARD_W;
	const rows = dens === 'chip' ? [] : bodyRows(b, dens);
	return { w, h: HEAD + 2 + (rows.length ? PAD_T + rows.reduce((a, r) => a + r, 0) + GAP * (rows.length - 1) + PAD_B : 0) };
}

// a grip (a block the unit lets move) and a lock (one that stays put among them)
const grip = () => picture({ w: 8, h: 14, cls: 'grip', title: 'Drag to change the order', draw: (g) => {
	for (let y = 2; y < 14; y += 4)
		for (const x of [2, 6])
			g.circle(x, y, 1.1, { fill: 'dim' });
} });
const lock = () => picture({ w: 9, h: 11, cls: 'lock', draw: (g) => {
	g.path('M2.2,5 V3.4 A2.3,2.3 0 0 1 6.8,3.4 V5', { fill: 'none', stroke: 'faint', width: 1.2 });
	g.rect(0.6, 5, 7.8, 5.4, { rx: 1, fill: 'faint' });
} });

const badges = (b) => (b.badges || []).map((x) => h('span', { class: 'badge' }, x));

// a type's control: a switch for a few, a picker for more, which opens the block's type browser (c.browse()) in place
// of its list where there are many
function typeNode(c, w) {
	const n = labelsOf(c).length, many = (c.only ? c.only.length : n) >= TYPE_BROWSE;
	return isSwitch(c) ? choice(c.store, c.at, c.p, { label: '', cols: n })
		: select(c.store, c.at, c.p, { label: '', w, ...(c.only ? { only: c.only } : {}), ...(c.browse && many ? { open: c.browse } : {}) });
}

// the primary parameters' values as one line
function summary(prim) {
	const draw = () => h('div', { class: 'sum' }, prim.flatMap((c, i) => {
		const p = pOf(c);
		return [i ? ' · ' : null, `${c.label || p.short || p.name} `, h('b', {}, p.fmt.text(c.store.get(c.at, p)))];
	}));
	return live(prim.map((c) => watchStore(c.store, c.at)), draw);
}

function card(b, dens, sel, box, choose, row, key) {
	const chip = dens === 'chip' || b.kind === 'end';
	const cls = ['fxc', b.kind || 'insert', chip ? 'chip' : dens, b.id === sel ? 'sel' : null, b.linked ? 'linked' : null, b.off ? 'off' : null, b.movable ? 'move' : null, b.slim && chip ? 'slim' : null]
		.filter(Boolean).join(' ');
	const head = h('div', { class: 'bh' }, b.movable ? (row ? gripLabel(row, b.id, '', 10, 16) : grip()) : b.locked ? lock() : null, h('span', { class: 'bn' }, b.title),
		b.kind !== 'end' && b.tag ? h('span', { class: chip ? 'ty' : 'tag' }, b.tag) : null,
		h('span', { class: 'sp' }), badges(b), b.on ? toggle(b.on.store, b.on.at, b.on.p, { label: '' }) : null);
	const style = { left: `${box.x}px`, top: `${box.y}px`, width: `${box.w}px`, height: `${box.h}px` };
	const go = (e) => { if (b.pick) b.pick(e); else if (b.id !== sel) choose(b.id); };
	if (chip)
		return h('div', { class: cls, style, key: b.id, title: b.description || null, onclick: go }, head);
	const body = [];
	if (b.type)
		body.push(h('div', { class: isSwitch(b.type) ? 'trow sw' : 'trow' }, typeNode(b.type, CARD_W - 18)));
	if (b.inner)
		body.push(h('div', { class: 'crow' }, innerRow(`${key}:${b.id}:c`, b, false)));
	if (b.minis && b.minis.length)
		body.push(h('div', { class: 'minis' }, b.minis.map((m) => {
			const q = pOf(m);
			return slider(m.store, m.at, q, { text: (v) => `${m.label || q.short || q.name} ${q.fmt.text(v)}`, title: q.name });
		})));
	for (const l of b.levels || [])
		body.push(h('div', { class: 'lvrow' }, h('span', {}, l.label || pOf(l).short), slider(l.store, l.at, l.p)));
	if (b.output)
		body.push(h('div', { class: 'lvrow' }, h('span', {}, 'Out'), select(b.output.store, b.output.at, b.output.p, { label: '' })));
	if (b.lines && b.lines.length)
		body.push(h('div', { class: 'lines' }, b.lines.map(([n, t, off]) => [h('i', {}, n), h('span', { class: off ? 'off' : null }, t)])));
	if (b.body)
		body.push(h('div', { class: 'own', style: { height: `${b.body.h}px` } }, typeof b.body.node === 'function' ? b.body.node() : b.body.node));
	const prim = b.primary || [];
	if (prim.length && dens === 'normal')
		body.push(summary(prim));
	if (prim.length && dens === 'open')
		body.push(h('div', { class: 'prim' }, prim.map((c) => {
			const n = labelsOf(c).length;
			return n && n <= 4 ? choice(c.store, c.at, c.p, { label: c.label }) : n > 4 && n <= 24
				? select(c.store, c.at, c.p, { label: c.label, w: 60 }) : knob(c.store, c.at, c.p, { label: c.label, size: 12 });
		})));
	return h('div', { class: cls, style, key: b.id, onclick: go }, head, body.length ? h('div', { class: 'bb' }, body) : null);
}

// ------------------------------------------------------------------ the map

// the chain as units: a block, a series, paths side by side
function unitOf(x) {
	if (typeof x === 'string')
		return { t: 'b', id: x };
	if (x.length && x.every(Array.isArray))
		return { t: 'par', paths: x.map((p) => ({ t: 'ser', items: p.map(unitOf) })) };
	return { t: 'ser', items: x.map(unitOf) };
}
function measure(u, size) {
	if (u.t === 'b')
		Object.assign(u, size(u.id));
	else if (u.t === 'par') {
		u.paths.forEach((p) => measure(p, size));
		u.gap = u.paths.every((p) => p.items.length === 1 && p.items[0].slim) ? SLIM_GY : GY;
		u.w = Math.max(0, ...u.paths.map((p) => p.w));
		u.h = u.paths.reduce((a, p) => a + p.h, 0) + u.gap * Math.max(0, u.paths.length - 1);
	} else {
		u.items.forEach((i) => measure(i, size));
		u.w = u.items.reduce((a, i) => a + i.w, 0) + GX * Math.max(0, u.items.length - 1);
		u.h = Math.max(0, ...u.items.map((i) => i.h));
	}
}
const idsIn = (u) => (u.t === 'b' ? [u.id] : u.t === 'par' ? u.paths.flatMap(idsIn) : u.items.flatMap(idsIn));

// a unit put at x, y: its blocks' boxes, the wires inside it; what takes its input and what gives its output
function place(u, x, y, M) {
	const join = M.join !== false;
	if (u.t === 'b') {
		M.pos.set(u.id, { x, y, w: u.w, h: u.h });
		return { ins: [u.id], outs: [u.id] };
	}
	if (u.t === 'par') {
		const ins = [], outs = [];
		let yy = y;
		for (const p of u.paths) {
			const r = place(p, x, yy, M);
			ins.push(...r.ins);
			outs.push(...r.outs);
			yy += p.h + (u.gap ?? GY);
		}
		return { ins, outs };
	}
	let xx = x, first = null, prev = null, end = 0;
	for (const it of u.items) {
		const r = place(it, xx, y, M);
		if (prev && join)
			for (const a of prev.outs)
				for (const b of r.ins)
					M.links.push({ a, b, from: end });
		first = first || r;
		prev = r;
		end = xx + it.w;
		xx += it.w + GX;
	}
	return { ins: first ? first.ins : [], outs: prev ? prev.outs : [] };
}

// a path through points, its corners rounded (arcs: the drawing takes no curves)
export function orth(pts, r = 6) {
	let d = `M${pts[0][0]},${pts[0][1]}`;
	for (let i = 1; i < pts.length - 1; i++) {
		const [x0, y0] = pts[i - 1], [x1, y1] = pts[i], [x2, y2] = pts[i + 1];
		const l1 = Math.hypot(x1 - x0, y1 - y0), l2 = Math.hypot(x2 - x1, y2 - y1);
		if (!l1 || !l2) {
			continue;
		}
		const rr = Math.min(r, l1 / 2, l2 / 2);
		const ax = x1 - (x1 - x0) / l1 * rr, ay = y1 - (y1 - y0) / l1 * rr, bx = x1 + (x2 - x1) / l2 * rr, by = y1 + (y2 - y1) / l2 * rr;
		const cross = (x1 - x0) * (y2 - y1) - (y1 - y0) * (x2 - x1);
		d += ` L${ax.toFixed(1)},${ay.toFixed(1)}`;
		if (rr > 0.5)
			d += ` A${rr.toFixed(1)},${rr.toFixed(1)} 0 0 ${cross > 0 ? 1 : 0} ${bx.toFixed(1)},${by.toFixed(1)}`;
	}
	const [xl, yl] = pts[pts.length - 1];
	return `${d} L${xl},${yl}`;
}

// The map laid out for a density: cards' boxes, the wires' paths, its size.  maxW the width it may take; wrap: the
// chain's columns wrap onto rows as a line of text does
function layout(d, dens, maxW, wrap) {
	const byId = new Map(d.blocks.map((b) => [b.id, b]));
	const size = (id) => cardSize(byId.get(id), dens);
	// (a page of its own wires: the chain a series of columns, each a block or paths side by side)
	const top = d.links === false ? { t: 'ser', items: d.chain.map(unitOf) } : unitOf(d.chain);
	const items = top.t === 'ser' ? top.items : [top];
	const unders = Object.entries(d.under || {});
	const lowered = Object.entries(d.below || {});
	const cols = items.map((u) => {
		measure(u, size);
		const ids = idsIn(u);
		const under = unders.filter(([, a]) => ids.includes(a)).map(([id]) => ({ id, ...size(id) }));
		const low = lowered.find(([id]) => ids.includes(id));
		const frame = (d.frames || []).find((f) => f.ids.length && f.ids.every((id) => ids.includes(id))) || null;
		const fp = frame ? FRAME_P : 0, fh = frame ? FRAME_H : 0;
		return { u, ids, under, low: low ? low[1] : null, frame, fp, fh, w: Math.max(u.w, ...under.map((x) => x.w)) + 2 * fp,
			h: u.h + under.reduce((a, x) => a + x.h + UNDER, 0) + fh + fp };
	});
	const breaks = new Set(d.breaks || []);
	const breaksAt = (c) => c.ids.some((id) => breaks.has(id)) || (c.frame && breaks.has(c.frame.id));
	const run = (padT) => {
		const M = { pos: new Map(), links: [], rows: [], gaps: [], join: d.links !== false, frames: [], forced: 0 };
		let x = PADL, y = padT, rowH = 0, right = 0;
		cols.forEach((c, i) => {
			const forced = i && breaksAt(c);
			if (forced || (wrap && i && x + c.w > maxW - PADR)) {
				if (forced)
					M.forced++;
				M.rows.push(y + rowH);
				M.gaps.push(c.frame ? FRAME_GAP : ROWGAP);
				y += rowH + M.gaps[M.gaps.length - 1];
				x = PADL;
				rowH = 0;
			}
			// a column set under its anchor's card, where that is on the same row
			const A = c.low && M.pos.get(c.low), ac = c.low && cols.find((k) => k.ids.includes(c.low));
			const lift = A && ac && ac.row === M.rows.length ? Math.max(0, A.y + A.h + UNDER + 4 - y) : 0;
			Object.assign(c, { x, y, row: M.rows.length });
			c.io = place(c.u, x + c.fp, y + lift + c.fh, M);
			if (c.frame)
				M.frames.push({ f: c.frame, x, y: y + lift, w: c.w, h: c.h });
			let yy = y + lift + c.fh + c.u.h + UNDER;
			for (const k of c.under) {
				M.pos.set(k.id, { x: x + c.fp, y: yy, w: k.w, h: k.h });
				yy += k.h + UNDER;
			}
			rowH = Math.max(rowH, c.h + lift);
			right = Math.max(right, x + c.w);
			x += c.w + GX;
		});
		M.rows.push(y + rowH);
		M.w = right + PADR;
		M.h = y + rowH + PADB;
		// the columns joined: in the gap between them, or, onto the next row, down the gap after the one, back
		// under its row and in from the left
		for (let i = 1; i < cols.length && M.join; i++) {
			const p = cols[i - 1], c = cols[i];
			for (const a of p.io.outs)
				for (const b of c.io.ins)
					M.links.push(p.row === c.row ? { a, b, from: p.x + p.w } : { a, b, from: p.x + p.w, wrap: M.rows[p.row], gap: M.gaps[p.row] });
		}
		return M;
	};
	let M = run(PADT);
	// the wires besides the chain's: one with cards between its ends goes over them on a lane at the top
	// (with d.below, one to a card in the lower half goes under the map on a lane at the bottom; on a page of its own
	// wires, a lane each target and kind, shared as a bus)
	const free = d.links === false;
	const extra = () => {
		const out = [];
		const lanes = [new Map(), new Map()];
		const boxes = [...M.pos.entries()];
		const mid = Math.max(...boxes.map(([, c]) => c.y + c.h)) / 2;
		(d.wires || []).forEach(([a, b, kind], i) => {
			const A = M.pos.get(a), B = M.pos.get(b);
			if (!A || !B)
				return;
			const y1 = A.y + 13, y2 = B.y + 13;
			// (a frame neither end is in counts as a card in the way)
			const framed = M.frames.filter((F) => !F.f.ids.includes(a) && !F.f.ids.includes(b)).map((F) => ['', F]);
			const between = B.x >= A.x + A.w && [...boxes, ...framed].some(([id, c]) => id !== a && id !== b && c.x >= A.x + A.w - 1 && c.x + c.w <= B.x + 1
				&& c.y + c.h > Math.min(y1, y2) - 4 && c.y < Math.max(y1, y2) + 4);
			if ((!between && B.x >= A.x + A.w) || (free && Math.abs(A.x - B.x) < 4)) {
				out.push({ a, b, kind, lane: null });
				return;
			}
			const low = (d.below || M.rows.length > 1) && y2 > mid ? 1 : 0, k = free ? `${b}:${kind || ''}` : i;
			if (!lanes[low].has(k))
				lanes[low].set(k, lanes[low].size);
			out.push({ a, b, kind, low, lane: lanes[low].get(k) });
		});
		return { out, lanes: lanes[0].size, low: lanes[1].size };
	};
	let X = extra();
	if (X.lanes) {
		M = run(PADT + 10 + LANE * X.lanes);
		X = extra();
	}
	const bottom = Math.max(...[...M.pos.values()].map((c) => c.y + c.h)) + 12;
	if (X.low)
		M.h = Math.max(M.h, bottom + LANE * X.low + PADB);
	const kindOf = (b) => ((byId.get(b) || {}).kind === 'output' ? 'out' : 'ins');
	M.wires = [];
	for (const l of M.links) {
		const A = M.pos.get(l.a), B = M.pos.get(l.b);
		const x1 = A.x + A.w, y1 = A.y + 13, x2 = B.x, y2 = B.y + 13;
		let pts;
		if (l.wrap != null) {
			const xr = l.from + 12, ym = l.wrap + l.gap / 2, xl = Math.max(4, x2 - 12);
			pts = [[x1, y1], [xr, y1], [xr, ym], [xl, ym], [xl, y2], [x2, y2]];
		} else {
			const xm = Math.round((l.from + x2) / 2);
			pts = y1 === y2 ? [[x1, y1], [x2, y2]] : [[x1, y1], [xm, y1], [xm, y2], [x2, y2]];
		}
		M.wires.push({ d: orth(pts), kind: kindOf(l.b), end: [x2, y2] });
	}
	// (the wires that turn in the same gap a few pixels apart, each source's at its own place)
	const turns = new Map();
	const turn = (x1, x2, a) => {
		const g = `${x1}|${x2}`, m = turns.get(g) || turns.set(g, new Map()).get(g);
		if (!m.has(a))
			m.set(a, m.size);
		const k = m.get(a);
		return Math.round((x1 + x2) / 2) + (k % 2 ? 1 : -1) * Math.ceil(k / 2) * 4;
	};
	const aside = new Map();
	for (const e of X.out) {
		const A = M.pos.get(e.a), B = M.pos.get(e.b);
		// (one card over the other in a column: straight up or down between them, or, with others of the column between
		// them, on a lane beside the column, one a target)
		if (free && Math.abs(A.x - B.x) < 4) {
			const col = [...M.pos.entries()].filter(([, c]) => Math.abs(c.x - A.x) < 4);
			const lo = Math.min(A.y + A.h, B.y + B.h), hi = Math.max(A.y, B.y);
			if (col.some(([id, c]) => id !== e.a && id !== e.b && c.y >= lo && c.y + c.h <= hi)) {
				if (!aside.has(e.b))
					aside.set(e.b, aside.size);
				const lx = Math.max(...col.map(([, c]) => c.x + c.w)) + 6 + 5 * aside.get(e.b), ya = A.y + 13, yb = B.y + 13;
				M.wires.push({ d: orth([[A.x + A.w, ya], [lx, ya], [lx, yb], [B.x + B.w, yb]]), kind: e.kind || 'ins', end: [B.x + B.w, yb], dir: 'left' });
				M.w = Math.max(M.w, lx + 6);
				continue;
			}
			const x = A.x + Math.min(A.w, B.w) / 2, up = B.y < A.y;
			const [ya, yb] = up ? [A.y, B.y + B.h] : [A.y + A.h, B.y];
			M.wires.push({ d: `M${x},${ya} L${x},${yb}`, kind: e.kind || 'ins', end: [x, yb], dir: up ? 'up' : 'down' });
			continue;
		}
		const x1 = A.x + A.w, y1 = A.y + 13, x2 = B.x, y2 = B.y + 13;
		const ly = e.low ? bottom + LANE * e.lane : 8 + LANE * e.lane;
		const xm = e.lane != null ? 0 : free ? turn(x1, x2, e.a) : Math.round((x1 + x2) / 2), xo = free ? x1 + 10 + 3 * (e.lane % 3) : x1 + 12;
		const pts = e.lane == null ? (free && y1 === y2 ? [[x1, y1], [x2, y2]] : [[x1, y1], [xm, y1], [xm, y2], [x2, y2]])
			: [[x1, y1], [xo, y1], [xo, ly], [x2 - 12, ly], [x2 - 12, y2], [x2, y2]];
		M.wires.push({ d: orth(pts), kind: e.kind || 'ins', end: [x2, y2] });
	}
	M.oneRow = M.rows.length === 1 + M.forced;
	// (wrapped to a column a row)
	M.column = cols.length > 2 && M.rows.length >= cols.length;
	return M;
}

function wiresPicture(M, sel, arr) {
	return picture({ w: M.w, h: M.h, cls: 'fxwires', draw: (g) => {
		for (const w of M.wires) {
			const [c, dash, width] = WIRE[w.kind] || WIRE.ins;
			g.path(w.d, { fill: 'none', stroke: c, width, dash, opacity: 0.9 });
			const [x, y] = w.end;
			const s = w.dir === 'up' ? 1 : w.dir === 'down' ? -1 : 0, r = w.dir === 'left' ? -1 : 1;
			g.path(s ? `M${x - 4},${y + 7 * s} L${x},${y} L${x + 4},${y + 7 * s} Z` : `M${x - 7 * r},${y - 4} L${x},${y} L${x - 7 * r},${y + 4} Z`, { fill: c, stroke: 'none' });
		}
		// the chosen card's notch, pointing at its panel
		const s = sel && M.pos.get(sel);
		if (s && arr === 'side')
			g.path(`M${s.x + s.w + 2},${s.y + 8} L${s.x + s.w + 8},${s.y + 13} L${s.x + s.w + 2},${s.y + 18} Z`, { fill: 'orange', stroke: 'none' });
		else if (s)
			g.path(`M${s.x + s.w / 2 - 5},${s.y + s.h + 2} L${s.x + s.w / 2},${s.y + s.h + 8} L${s.x + s.w / 2 + 5},${s.y + s.h + 2} Z`, { fill: 'orange', stroke: 'none' });
	} });
}

// ------------------------------------------------------------------ the panels

const titleCols = (t) => Math.max(1, Math.ceil((String(t || '').length * 7.4 + 18) / COLUMN));

// what a chip's card leaves out, at the head of its panel: its levels and where it goes
function essentials(b) {
	const out = [];
	// (those its groups hold already left out)
	const held = new Set((b.groups || []).flatMap((g) => (g.items || []).map((i) => i.key)).filter((k) => k != null));
	const lv = [...(b.minis || []), ...(b.levels || [])].filter((l) => l.key == null || !held.has(l.key)).map((l) => ({ node: knob(l.store, l.at, l.p, { label: l.label }), cols: 1 }));
	// (a type that is a switch, which the panel's head does not show)
	if (b.type && isSwitch(b.type) && !(b.type.key != null && held.has(b.type.key)))
		out.push({ title: 'Type', items: [{ node: choice(b.type.store, b.type.at, b.type.p, { label: '' }), cols: 2, h: 70 }] });
	if (lv.length)
		out.push({ title: b.kind === 'source' ? 'Sends' : 'Levels', items: lv });
	if (b.output)
		out.push({ title: 'Output', items: [{ node: select(b.output.store, b.output.at, b.output.p, { label: 'To', w: 90 }), cols: 2 }] });
	return out;
}

// groups packed into lines `room` pixels wide, each a cell of whole columns with a gap after it, a group wider than a
// line going on in cells of its own.  As few lines as can be, then balanced: as narrow as they can be without taking
// another line, so the last is no short tail.  A line breaks between groups where that takes no more lines, a group
// wider than a line cut into runs of about the same width; else a long group's run fills its line and the rest goes
// on beside the next group.  Where that takes more than one line, a group's pickers side by side stand one above the
// other, two in a column, if that saves a line
export const CELL_GAP = 8;
const isPicker = (n) => !!(n && n.kids && n.kids.some((k) => k && k.tag === 'ctl' && k.kind === 'dropdown'));
function stacked(groups) {
	let any = false;
	const out = groups.map((g) => {
		if (g.node || !g.items)
			return g;
		const items = [];
		for (const it of g.items) {
			const prev = items[items.length - 1];
			if (prev && !prev.pair && isPicker(prev.node) && isPicker(it.node)) {
				items[items.length - 1] = { pair: [prev, it], cols: Math.max(prev.cols, it.cols), h: 104 };
				any = true;
			} else
				items.push(it);
		}
		return { ...g, items };
	});
	return any ? out : null;
}
export function pack(groups, room, whole = null) {
	const lines = packed(groups, room, whole);
	const two = lines.length > 1 && stacked(groups);
	const fewer = two && packed(two, room, whole);
	return fewer && fewer.length < lines.length ? fewer : lines;
}
// the groups kept whole where that takes no more lines than cutting them (or as asked)
function packed(groups, room, whole) {
	if (whole != null)
		return balanced(groups, room, whole);
	const kept = balanced(groups, room, true), cut = kept.length > 1 ? balanced(groups, room, false) : kept;
	return kept.length <= cut.length ? kept : cut;
}
// the narrowest lines that are no more than the pane's width gives
function balanced(groups, room, whole) {
	const lines = packLines(groups, room, room, whole);
	if (lines.length < 2)
		return lines;
	let lo = whole ? Math.max(...lines.flat().map((x) => x.n * COLUMN + 2)) : COLUMN, hi = room, best = lines;
	while (hi - lo > COLUMN / 2) {
		const mid = (lo + hi) / 2, L = packLines(groups, room, mid, whole);
		if (L.length <= lines.length) {
			best = L;
			hi = mid;
		} else
			lo = mid;
	}
	return best;
}
// a group's items cut into runs of at most `cap` columns, as the greedy cut does; even: as many runs, as even as they
// can be
function runs(items, cap, even) {
	const cut = (c) => {
		const out = [];
		let run = [], n = 0;
		for (const it of items) {
			if (n + it.cols > c && run.length) {
				out.push(run);
				run = [];
				n = 0;
			}
			run.push(it);
			n += it.cols;
		}
		if (run.length)
			out.push(run);
		return out;
	};
	const most = cut(cap);
	if (!even || most.length < 2)
		return most;
	const total = items.reduce((a, x) => a + x.cols, 0);
	for (let c = Math.ceil(total / most.length); c < cap; c++) {
		const r = cut(c);
		if (r.length <= most.length)
			return r;
	}
	return most;
}
// a run's columns as the grid gives them: the last control in a cell keeps a wider margin after it (dom.js align), a
// picker or a value box one column more where that crosses a column
const boxW = (n) => {
	const k = n && n.kids && n.kids.find((x) => x && x.tag === 'ctl' && (x.kind === 'dropdown' || x.kind === 'value'));
	return k && k.o && k.o.w ? k.o.w : 0;
};
const lastCols = (it) => {
	const w = it.pair ? Math.max(...it.pair.map((x) => boxW(x.node))) : boxW(it.node);
	return w ? Math.max(it.cols, Math.ceil((w + 16) / COLUMN)) : it.cols;
};
const runCols = (run) => run.reduce((a, x) => a + x.cols, 0) - run[run.length - 1].cols + lastCols(run[run.length - 1]);

// lines lineRoom pixels wide (a cell as wide as the pane's room standing alone); whole: a group cut only where it is
// wider than a line, into even runs, else into runs that fill the line
function packLines(groups, room, lineRoom = room, whole = true) {
	// (the columns one cell can take: a gap only between cells)
	const cols = Math.max(1, Math.floor((room - 2) / COLUMN));
	const lineCols = Math.max(1, Math.min(cols, Math.floor((lineRoom - 2) / COLUMN)));
	const lines = [];
	let cur = [], used = 0;
	const put = (title, items, node, n, hh, part, parts) => {
		const need = Math.min(cols, Math.max(n, titleCols(title)));
		const px = need * COLUMN + 2;
		if (cur.length && used + CELL_GAP + px > lineRoom) {
			lines.push(cur);
			cur = [];
			used = 0;
		}
		cur.push({ title, items, node, h: hh, n: need, part, parts });
		used += (cur.length > 1 ? CELL_GAP : 0) + px;
	};
	const free = () => Math.floor((lineRoom - used - (cur.length ? CELL_GAP : 0) - 2) / COLUMN);
	for (const g of groups) {
		if (g.node) {
			// (a node that can be laid out narrower, made for the columns a line has where it is wider)
			const f = g.fit && (g.cols || 1) > cols ? g.fit(cols) : g;
			put(g.title, null, f.node, f.cols || 1, f.h || 84, 0, 1);
			continue;
		}
		const total = g.items.reduce((a, x) => a + x.cols, 0);
		let rs;
		const f = free();
		if (whole || total <= f || 2 * total <= lineCols)
			rs = runs(g.items, cols, true);
		else {
			// (the first run fills what the line has left, those after it a line each; no run of fewer than three
			// columns left behind)
			const first = f >= 3 && total - f >= 3 ? f : lineCols;
			rs = [];
			let rest = g.items;
			for (let cap = first; rest.length; cap = lineCols) {
				const r = runs(rest, Math.max(1, cap), false)[0];
				rs.push(r);
				rest = rest.slice(r.length);
			}
		}
		rs.forEach((run, k) => put(g.title, run, null, runCols(run), Math.max(...run.map((x) => x.h || 84)), k, rs.length));
	}
	if (cur.length)
		lines.push(cur);
	return lines;
}

const groupsOf = (b, dens, chosen) => [...(chosen && dens === 'chip' ? essentials(b) : []), ...(b.groups || [])];
const drawingOf = (b) => (typeof b.drawing === 'function' ? b.drawing() : b.drawing || null);

// A panel's forms, in the order they are wanted: its groups on one line, or on two; else as pages under tabs in its
// head (beside the type's picker, else a row of their own), two lines a page, then one.  More than two lines are
// always pages.  { tabs, per, pages: [[line...]...] }
const TABS_H = 32;
function formsOf(b, dens, chosen, w) {
	const groups = groupsOf(b, dens, chosen);
	const lines = pack(groups, w - 22);
	if (lines.length <= 1)
		return [{ tabs: false, pages: [lines] }];
	// (pages break between groups where that takes no more pages)
	const kept = pack(groups, w - 22, true);
	const by = (k) => {
		const L = Math.ceil(kept.length / k) <= Math.ceil(lines.length / k) ? kept : lines;
		return { tabs: true, per: k, pages: Array.from({ length: Math.ceil(L.length / k) }, (_, i) => L.slice(k * i, k * i + k)) };
	};
	if (lines.length === 2)
		return [{ tabs: false, pages: [lines] }, by(1)];
	// (a last page of one small group: beside the page before's last line where it fits there, else that page's
	// second line where it has one)
	const two = by(2), one = by(1), forms = [two, one];
	const P2 = two.pages, L = P2[P2.length - 2] && P2[P2.length - 2][P2[P2.length - 2].length - 1];
	if (P2.length > 1 && lone(P2[P2.length - 1]) && L.reduce((a, x) => a + x.n * COLUMN + 2 + CELL_GAP, 0) + P2[P2.length - 1][0][0].n * COLUMN + 2 <= w - 22)
		forms[0] = P2.length === 2 ? { tabs: false, pages: [[...P2[0].slice(0, -1), [...L, P2[1][0][0]]]] }
			: { ...two, pages: [...P2.slice(0, -2), [...P2[P2.length - 2].slice(0, -1), [...L, P2[P2.length - 1][0][0]]]] };
	const P1 = one.pages;
	if (P1.length > 2 && lone(P1[P1.length - 1]) && P1[P1.length - 2].length === 1)
		forms.splice(1, 0, { ...one, joined: true, pages: [...P1.slice(0, -2), [P1[P1.length - 2][0], P1[P1.length - 1][0]]] });
	return forms;
}
// a page of one group of a few columns, not a part of one cut across pages
const lone = (page) => page.length === 1 && page[0].length === 1 && page[0][0].n <= 3 && !(page[0][0].parts > 1);
// a page whose tabs end in one small group
const tail = (F) => !!(F && F.tabs && F.pages.length > 1 && lone(F.pages[F.pages.length - 1]));
const formKey = (F) => (F.tabs ? `t${F.per}${F.joined ? 'j' : ''}` : 'a');

// the pages' names: what their groups are called, a group cut across pages numbered by its page (Delay 1/2)
export function pageNames(pages) {
	const where = new Map();
	pages.forEach((lines, i) => lines.flat().forEach((x) => {
		if (x.title != null && x.title !== '' && x.parts > 1)
			where.set(x.title, [...new Set([...(where.get(x.title) || []), i])]);
	}));
	return pages.map((lines, i) => {
		const titles = [];
		for (const x of lines.flat()) {
			if (x.title == null || x.title === '')
				continue;
			const on = where.get(x.title) || [i];
			const t = on.length > 1 ? `${x.title} ${on.indexOf(i) + 1}/${on.length}` : String(x.title);
			if (!titles.includes(t))
				titles.push(t);
		}
		if (!titles.length)
			return String(i + 1);
		const all = titles.join(' · '), two = titles.slice(0, 2).join(' · ');
		return titles.length === 1 || all.length <= 30 ? all : two.length <= 24 ? `${two} …` : `${titles[0]} …`;
	});
}

// the head's height, reckoned
function headHeight(b, w) {
	const pic = b.drawingSize || null;
	// the drawing beside the text, or under it where the two do not fit side by side
	const beside = pic && w - 24 - pic.w - 18 >= 260;
	const textW = Math.min(520, Math.max(160, w - 24 - (beside ? pic.w + 18 : 0)));
	const desc = b.description ? Math.ceil(b.description.length * 6.3 / textW) : 0;
	const typeH = b.type && !isSwitch(b.type) ? 28 : 0;
	const text = 16 + 18 + typeH + (desc ? 4 + 15 * desc : 0);
	return (!pic ? text : beside ? Math.max(text, pic.h + 16) : text + 8 + pic.h) + (b.inner ? 34 : 0);
}
export const linesHeight = (lines) => (lines.length ? 20 + lines.reduce((a, l) => a + 44 + Math.max(...l.map((x) => x.h)), 0) + 8 * (lines.length - 1) : 0);

// a panel's height in a form (its tallest page), each page as measured where it has been drawn at that width, else
// as reckoned
const heightKey = (key, b, dens, chosen, w, F, page) => `${key}|${b.id}|${chosen && dens === 'chip' ? 'e' : ''}|${Math.round(w)}|${formKey(F)}|${page}`;
function panelHeight(key, b, dens, chosen, w, F) {
	const head = headHeight(b, w) + (F.tabs && !fitTabs(b, w, pageNames(F.pages)).beside ? TABS_H : 0);
	return Math.max(...F.pages.map((lines, i) => {
		const k = heightKey(key, b, dens, chosen, w, F, i);
		if (heights.has(k))
			return heights.get(k);
		const est = 3 + head + 1 + linesHeight(lines);
		// (the panel as drawn chosen among chips, its card's levels and output added, is no lower than without them)
		const e = heightKey(key, b, 'chip', true, w, F, i);
		return !k.includes('|e|') && heights.has(e) ? Math.min(est, heights.get(e)) : est;
	}));
}
// a panel's width with its groups on one line
const naturalW = (b, dens, chosen) => {
	const l = pack(groupsOf(b, dens, chosen), 1e5)[0] || [];
	// (a column's slack a cell: the grid may give a control one more than reckoned)
	return Math.max(l.reduce((a, x) => a + (x.n + 1) * COLUMN + 2, 0) + CELL_GAP * Math.max(0, l.length - 1) + 22, 300);
};

// the page shown of a block's pages, kept for the block and its type while the page is open
const tabsShown = new Map();
const tabKey = (d, b) => `${d.key}|${b.id}|${b.dtag || ''}|${b.tag || ''}`;
const tabOf = (d, b, F) => tabShown(tabKey(d, b), F.pages.length);
// a page shown of n, by its key, kept while the editor runs; another shown
export const tabShown = (k, n) => Math.min(n - 1, tabsShown.get(k) || 0);
export const showTab = (k, i) => tabsShown.set(k, i);
// the chosen panel's pages as last drawn, for the tours (pagetrees.js, pageshots.js): { names, shown, show(i) }
let lastTabs = null;
export function takeTabs() {
	const t = lastTabs;
	lastTabs = null;
	return t;
}
// a page's pages under tabs offered to the tours (null: none)
export function offerTabs(t) {
	lastTabs = t;
}

// the width the panel's head gives its text beside the drawing, and the tabs' names made to fit one line of it: beside
// the type's picker where they fit there, else on a line of their own; then by their first titles, then by number
function headText(b, w) {
	const pic = b.drawingSize || null;
	const beside = pic && w - 24 - pic.w - 18 >= 260;
	return Math.min(520, Math.max(160, w - 24 - (beside ? pic.w + 18 : 0)));
}
export const tabsWidth = (names) => names.reduce((a, n) => a + Math.ceil(n.length * 6.6) + 22, 0) + 2 * (names.length - 1);
function fitTabs(b, w, names) {
	const room = headText(b, w), picker = b.type && !isSwitch(b.type);
	const beside = picker && tabsWidth(names) <= room - 260 - 18;
	return { shown: beside ? names : namesIn(names, room), beside };
}
// tabs' names made to fit room pixels: by their first titles, then by number
export function namesIn(names, room) {
	let shown = names;
	if (tabsWidth(shown) > room)
		shown = names.map((n) => (n.includes(' · ') ? `${n.split(' · ')[0]} …` : n));
	if (tabsWidth(shown) > room)
		shown = names.map((n, i) => String(i + 1));
	return shown;
}
// the tabs: names as shown (the whole name its title where it is cut), the one at `at` on, show(i)
export const tabRow = (names, shown, at, show) => h('div', { class: 'tabs ptabs' }, names.map((n, i) => h('button', { class: i === at ? 'on' : null, title: shown[i] !== n ? n : null,
	onclick: () => show(i) }, shown[i])));
// the page of a block's pages that holds the parameter a control's badge names
const aimedAt = (i, x) => (i.pair ? i.pair.some((j) => aimedAt(j, x)) : (i.badges || []).includes(x) || (i.aimed || []).includes(x));
const pageOfBadge = (F, x) => F.pages.findIndex((lines) => lines.flat().some((c) => (c.items || []).some((i) => aimedAt(i, x))));

function panel(d, b, dens, chosen, w, F, measure) {
	const pic = drawingOf(b);
	// (chosen from an assign's target: the page that holds its parameter)
	const want = chosen && wanted.get(d.key);
	if (want && want.id === b.id) {
		wanted.delete(d.key);
		const i = F.tabs ? pageOfBadge(F, want.badge) : -1;
		if (i >= 0)
			tabsShown.set(tabKey(d, b), i);
	}
	const at = F.tabs ? tabOf(d, b, F) : 0;
	const show = (i) => { tabsShown.set(tabKey(d, b), i); d.again(); };
	const names = F.tabs ? pageNames(F.pages) : null;
	if (chosen)
		lastTabs = F.tabs ? { names, shown: at, show } : null;
	// a badge in the head brings the page of the parameter its control moves
	const badgeNode = (x) => {
		const i = F.tabs ? pageOfBadge(F, x) : -1;
		return h('span', { class: `badge${i >= 0 && i !== at ? ' go' : ''}`, title: i >= 0 && i !== at ? `Show ${names[i]}` : null,
			onclick: i >= 0 && i !== at ? (e) => { if (e && e.stopPropagation) e.stopPropagation(); show(i); } : null }, x);
	};
	// the pages' tabs beside the type's picker, or in a row of their own under the description
	const picker = b.type && !isSwitch(b.type);
	const fit = F.tabs ? fitTabs(b, w, names) : null;
	const tabs = F.tabs ? tabRow(names, fit.shown, at, show) : null;
	const head = h('div', { class: 'dh' },
		h('div', { class: 'dt' },
			h('div', { class: 'dn' }, h('span', {}, b.dtitle || b.title), b.dtag || b.tag ? h('span', { class: 'tag' }, b.dtag || b.tag) : null, (b.badges || []).map(badgeNode),
				b.on ? toggle(b.on.store, b.on.at, b.on.p, { label: '' }) : null),
			picker ? h('div', { class: 'dtype' }, typeNode(b.type, 260), fit && fit.beside ? tabs : null) : null,
			fit && !fit.beside && picker ? tabs : null,
			b.description ? h('div', { class: 'desc' }, b.description) : null,
			picker ? null : tabs),
		pic ? h('div', { class: 'dpic' }, pic) : null,
		b.inner ? h('div', { class: 'crow' }, innerRow(`${d.key}:${b.id}:p`, b, true)) : null);
	const item = (i) => withBadges(i.primary && i.node.attrs ? addClass(i.node, 'pri') : i.node, i.badges);
	const go = () => { if (b.id !== d.selected) d.choose(b.id); };
	return h('div', { class: `fxd${chosen ? ' sel' : ''}`, key: `p${b.id}`, style: { width: `${Math.floor(w)}px` }, onclick: chosen ? null : go,
		onbox: measure && measure(at) }, head, groupBoxes(F.pages[at], item));
}

// a packed line's groups as cells: a group's node, or its items (a pair stacked), each item's node as item() gives it
export const groupCells = (l, item = (i) => i.node) => l.map((x) => cell(x.title, x.node ? [x.node] : x.items.map((i) => (i.pair ? stack(i.pair.map(item)) : item(i)))));
// packed lines as a panel's groups: each group a box of its own with its title, gaps between them; grow(l, i): the
// line's boxes share what the line leaves, each by its columns (class gN, once the grid has measured them)
export const groupBoxes = (lines, item, grow) => (lines.length ? h('div', { class: 'groups' }, band(null, lines.map((l, i) => {
	const cells = groupCells(l, item);
	if (grow && grow(l, i))
		cells.forEach((c, k) => addClass(c, `g${Math.max(1, Math.min(12, l[k].n))}`));
	return line(cells);
}))) : null);

// ------------------------------------------------------------------ assigns as rows

// A control's assigns as thin rows read left to right: its number, the source, an arrow, the target, its range in the
// target's own values (min and max, or a depth).  rows: [{ n, source, target, range: [node...], off, aim }]; heads:
// the columns' names ([source, target, ...range]).  aim { id, badge, label }: the block that holds the target (none:
// the one whose parameters carry the badge), the badge, the block's name; the name, after the target, chooses the
// block and shows the page of its panel that holds the parameter, as the badge does.  A group for a panel (fxPage's
// groups), as wide as its columns.
export function assignGroup(title, rows, heads = ['Source', 'Target', 'Min', 'Max'], o = {}) {
	const k = Math.max(1, ...rows.map((r) => r.range.length));
	const sw = o.sourceW || 96, tw = o.targetW || 220, rw = o.rangeW || 104;
	const aims = rows.some((r) => r.aim), aw = aims ? Math.max(40, ...rows.filter((r) => r.aim).map((r) => Math.ceil(r.aim.label.length * 6.6) + 16)) : 0;
	const tmpl = `16px ${sw}px 14px ${tw}px${aims ? ` ${aw}px` : ''}${` ${rw}px`.repeat(k)}`;
	const go = (aim) => (e) => {
		if (e && e.stopPropagation)
			e.stopPropagation();
		aimAt(aim);
	};
	const node = h('div', { class: 'assigns', style: { gridTemplateColumns: tmpl } },
		h('span'), h('label', {}, heads[0]), h('span'), h('label', {}, heads[1]), aims ? h('span') : null, heads.slice(2, 2 + k).map((x) => h('label', {}, x)),
		rows.map((r) => [h('i', { class: r.off ? 'off' : null }, String(r.n)), h('div', { class: r.off ? 'off' : null }, r.source), h('b', { class: r.off ? 'off' : null }, '→'),
			h('div', { class: r.off ? 'off' : null }, r.target),
			aims ? (r.aim ? h('a', { class: `aim${r.off ? ' off' : ''}`, title: `Show it in ${r.aim.label}`, onclick: go(r.aim) }, `${r.aim.label} ›`) : h('span')) : null,
			r.range.map((x) => h('div', { class: r.off ? 'off' : null }, x))]));
	const width = 16 + sw + 14 + tw + (aims ? aw + 8 : 0) + k * rw + (3 + k) * 8;
	return { title, node, cols: Math.ceil((width + 16) / COLUMN), h: 16 + rows.length * 26 };
}

// a block chosen from an assign's target, the page of its panel that holds the parameter shown: the page drawn last,
// what is wanted of it ({ id, badge } by the page's key)
let drawn = null;
const wanted = new Map();
function aimAt(aim) {
	const d = drawn;
	if (!d)
		return;
	// (the block that holds it, where the assign does not name it: the one whose groups carry its badge)
	const id = aim.id || (d.blocks.find((b) => b.kind !== 'control' && (b.groups || []).some((g) => (g.items || []).some((i) => aimedAt(i, aim.badge)))) || {}).id;
	if (!id)
		return;
	wanted.set(d.key, { id, badge: aim.badge });
	if (d.selected !== id)
		d.choose(id);
	else
		d.again();
}

// ------------------------------------------------------------------ the page

// the arrangement for the room the pane gives: the first of TRIES whose map and chosen panel fit without scrolling,
// else the one that leaves the least of them out of sight.
// It is chosen for the chosen panel alone: the neighbours' panels are given up first, opened only in the room it
// leaves (neighbours()), and never change it or the map.  The map's size comes first: the arrangement is the first
// that fits the chosen panel in its smallest form (one line, or one line a page); there the panel takes the first of
// its forms that fits (formsOf: one line, two lines, two lines a page, one line a page)
function arrange(d, room) {
	const sel = d.blocks.find((b) => b.id === d.selected) || d.blocks.find((b) => b.kind !== 'end');
	let best = null, found = null;
	// (a map wrapped to a card a row is a list rather than a map: tried only where nothing else fits)
	for (const lists of [false, true]) {
		const seen = new Set();
		for (const [arr, dens, wrap] of TRIES) {
			// (a panel whose tabs end in one small group: two lines, or that group with the page before, where another
			// arrangement of the map as large gives them room)
			if (found && (dens !== found.dens || !!wrap !== found.wrap) || lists && !wrap)
				continue;
			const maxW = arr === 'side' ? room.w - SIDE_GAP - DETAIL_MIN : room.w;
			const M = layout(d, dens, maxW, !!wrap);
			// (a wrapped map that did not wrap is the one tried already)
			if (M.w > maxW || !wrap && !M.oneRow || wrap && (M.column !== lists || M.oneRow && seen.has(`${arr} ${dens}`)))
				continue;
			seen.add(`${arr} ${dens}`);
			const dw = arr === 'side' ? room.w - M.w - SIDE_GAP : room.w;
			const forms = sel ? formsOf(sel, dens, true, dw) : [];
			const hs = forms.map((F) => panelHeight(d.key, sel, dens, true, dw, F));
			const fits = (hh) => (arr === 'side' ? M.h <= room.h && hh <= room.h : M.h + STACK_GAP + hh <= room.h);
			const i = hs.findIndex(fits), f = i < 0 ? forms.length - 1 : i;
			const A = { arr, dens, M, sel, dw, F: forms[f] || null, dh: sel ? hs[f] : 0, wrap: !!wrap };
			if (found) {
				if (i >= 0 && !tail(A.F))
					return A;
				continue;
			}
			if (sel ? i >= 0 : M.h <= room.h) {
				if (!tail(A.F))
					return A;
				found = A;
				continue;
			}
			// (none fits: the one that leaves the least out of sight)
			const over = (arr === 'side' ? Math.max(M.h, A.dh) : M.h + STACK_GAP + A.dh) - room.h;
			if (!best || over < best.over)
				best = { over, A };
		}
		if (found)
			return found;
	}
	return best ? best.A : null;
}

// the order the blocks are reached in, for the panels opened after the chosen one: nearest first, the one after
// before the one before
function nearest(d, sel) {
	const order = [];
	const walk = (x) => (typeof x === 'string' ? order.push(x) : x.forEach(walk));
	walk(d.chain);
	for (const [id, a] of Object.entries(d.under || {})) {
		const i = order.indexOf(a);
		order.splice(i < 0 ? order.length : i + 1, 0, id);
	}
	const at = order.indexOf(sel);
	const out = [];
	for (let k = 1; k < order.length; k++)
		for (const i of [at + k, at - k])
			if (i >= 0 && i < order.length)
				out.push(order[i]);
	return out;
}

// the panels after the chosen one: in rows of the area's width, nearest first, stopping at the first that does not fit
// in any of its forms
function neighbours(d, A, room) {
	const areaW = A.dw, areaH = (A.arr === 'side' ? room.h : room.h - A.M.h - STACK_GAP) - A.dh - PANEL_GAP;
	const byId = new Map(d.blocks.map((b) => [b.id, b]));
	const out = [];
	let x = 0, rowH = 0, used = 0;
	for (const id of nearest(d, A.sel.id)) {
		const b = byId.get(id);
		if (!b || b.kind === 'end' || !(b.groups || []).length)
			continue;
		const w = Math.min(areaW, naturalW(b, A.dens, false));
		let put = null;
		for (const F of formsOf(b, A.dens, false, w)) {
			const hh = panelHeight(d.key, b, A.dens, false, w, F);
			let nx = x ? x + PANEL_GAP + w : w, nRowH = Math.max(rowH, hh), nUsed = used;
			if (x && nx > areaW) {
				nUsed = used + rowH + PANEL_GAP;
				nx = w;
				nRowH = hh;
			}
			if (nUsed + nRowH <= areaH) {
				put = { F, nx, nRowH, nUsed };
				break;
			}
		}
		if (!put)
			break;
		out.push({ b, w, F: put.F });
		x = put.nx;
		rowH = put.nRowH;
		used = put.nUsed;
	}
	return out;
}

// The pane a page has: measured, for the window's size, as the widest and tallest it has been (a scroll bar
// coming and going changes neither; a pane narrower by more than one is taken), less a scroll bar's width; at first a
// guess from the window
const SCROLLBAR = 12;
const winKey = () => (globalThis.window ? `${window.innerWidth}x${window.innerHeight}` : '');
export function roomOf(key) {
	const r = rooms.get(key);
	if (r && r.win === winKey())
		return { w: r.w - SCROLLBAR, h: r.h };
	const W = globalThis.window ? window.innerWidth : 1600, H = globalThis.window ? window.innerHeight : 1000;
	return { w: Math.max(400, W - 40 - SCROLLBAR), h: Math.max(300, H - 330) };
}

export function fxPage(d) {
	chosenAnew(d.key, d.selected);
	const room = roomOf(d.key);
	lastTabs = null;
	drawn = d;
	const A = arrange(d, room);
	if (!A)
		return h('div', { class: 'fxroot' });
	const { arr, dens, M, sel } = A;
	const byId = new Map(d.blocks.map((b) => [b.id, b]));
	// what decides the drawing: the arrangement, the panels' width and the panels open
	const sig = (a, r) => `${a.arr} ${a.dens} ${a.M.w} ${Math.round(a.dw)} ${a.F ? formKey(a.F) : ''} ${neighbours(d, a, r).map((x) => x.b.id + formKey(x.F)).join()}`;
	const now = sig(A, room);
	const redo = redrawer(d, now, (R) => { const next = arrange(d, R); return next ? sig(next, R) : null; });
	// a panel's height as drawn (its page shown), kept for the next arrangement
	const measure = (b, chosen, w, F) => (page) => (box) => {
		const k = heightKey(d.key, b, dens, chosen, w, F, page);
		const hh = box.height + 3;
		if (!box.height || Math.abs((heights.get(k) || 0) - hh) < 4)
			return;
		heights.set(k, hh);
		redo();
	};
	const rows = cardRows(d, M);
	const map = h('div', { class: 'fxmap', style: { width: `${M.w}px`, height: `${M.h}px` } },
		M.frames.length ? framesOf(M) : null,
		wiresPicture(M, sel && sel.id, arr),
		[...M.pos.entries()].map(([id, box]) => card(byId.get(id), dens, sel && sel.id, box, d.choose, rows.of.get(id), d.key)),
		rows.list.map((r) => h('div', { class: 'dragat', style: { top: `${-18}px` } },
			dragOverlay(r, M.w, M.h, (id) => byId.get(id).title))),
		M.frames.length ? h('div', { class: 'dragat', style: { top: '0px' } }, framesDim(M)) : null);
	const others = sel ? neighbours(d, A, room) : [];
	const panels = sel ? h('div', { class: 'fxpanels', style: { width: `${Math.floor(A.dw)}px` } },
		panel(d, sel, dens, true, A.dw, A.F, measure(sel, true, A.dw, A.F)),
		others.map((x) => panel(d, x.b, dens, false, x.w, x.F, measure(x.b, false, x.w, x.F)))) : null;
	return h('div', { class: `fxroot ${arr} ${dens}`, onbox: trackRoom(d.key, redo) }, h('div', { class: `fxpage ${arr}` }, map, panels));
}

// The pane's box as a page's root is told it (onbox): kept for roomOf, redo() called where it changed
export function trackRoom(key, redo) {
	return (b) => {
		if (!b.width || !b.height)
			return;
		const win = winKey(), was = rooms.get(key);
		// (narrower by more than a scroll bar: the pane itself narrower, a list beside it come since)
		const narrower = was && was.win === win && was.w - b.width > SCROLLBAR + 4;
		const r = was && was.win === win ? { ...was, w: narrower ? b.width : Math.max(was.w, b.width), h: Math.max(was.h, b.height) } : { win, w: b.width, h: b.height, again: 0 };
		if (was && was.win === win && !narrower && r.w - was.w < 2 && r.h - was.h < 2)
			return;
		rooms.set(key, r);
		redo();
	};
}
// a page's chosen block changed: its count of drawings again for one window's size starts anew
export function chosenAnew(key, sel) {
	const kept = rooms.get(key);
	if (kept && kept.sel !== sel) {
		kept.sel = sel;
		kept.again = 0;
	}
}
// A page drawn again where a measure changes it, a few times at most for one window's size (no two measures chasing
// each other): now what decides the drawing as drawn, at(room) what it would be in the room the pane has now
export function redrawer(d, now, at) {
	let pending = false;
	return () => {
		const r = rooms.get(d.key);
		if (pending || (r && r.again > 6))
			return;
		const next = at(roomOf(d.key));
		if (next != null && next !== now) {
			pending = true;
			if (r)
				r.again = (r.again || 0) + 1;
			// (not while a control is dragged: the drawing would take the element the drag holds)
			if (view.afterDrag)
				view.afterDrag(d.again);
			else
				d.again();
		}
	};
}

// The frames round groups of blocks: a dashed outline under the cards and wires, and each one's head (its title and
// its own node) along its top
function framesOf(M) {
	return [picture({ w: M.w, h: M.h, cls: 'fxframes', draw: (g) => {
		for (const F of M.frames)
			g.rect(F.x + 0.5, F.y + 0.5, F.w - 1, F.h - 1, { rx: 6, fill: 'none', stroke: 'line2', dash: '4,4' });
	} }), M.frames.map((F) => h('div', { class: 'fxframe', key: `f${F.f.id}`, style: { left: `${F.x + 1}px`, top: `${F.y + 1}px`, width: `${F.w - 2}px`, height: `${FRAME_H - 4}px` } },
		h('span', { class: 'fn' }, F.f.title || ''), F.f.head ? (typeof F.f.head === 'function' ? F.f.head() : F.f.head) : null))];
}
// while a block is dragged, the frames it is not in dimmed
function framesDim(M) {
	return live(watchSignal(dragged), () => {
		const D = drag;
		if (!D || !D.moving)
			return h('i', { class: 'dragov off' });
		const others = M.frames.filter((F) => !F.f.ids.includes(D.id));
		if (!others.length)
			return h('i', { class: 'dragov off' });
		return picture({ w: M.w, h: M.h, cls: 'dragov', draw: (g) => {
			for (const F of others)
				g.rect(F.x, F.y, F.w, F.h, { rx: 6, fill: '#000000aa', stroke: 'none' });
		} });
	});
}

// the series of movable cards (a block's id in a series among others' ids), each a row to drag along: of, each movable
// card's row
function cardRows(d, M) {
	const list = [], of = new Map();
	if (!d.move)
		return { list, of };
	const byId = new Map(d.blocks.map((b) => [b.id, b]));
	// (a page whose blocks trade places wherever they stand, d.swap: one row of them all)
	if (d.swap) {
		const order = [];
		const all = (x) => (typeof x === 'string' ? (byId.get(x) && (byId.get(x).movable || byId.get(x).locked) && order.push(x)) : x.forEach(all));
		all(d.chain);
		if (order.length && order.every((y) => M.pos.get(y))) {
			const row = { key: `${d.key}:swap`, order, swap: true, slots: new Map(order.map((y) => [y, { ...M.pos.get(y), h: 26 }])), label: d.orderLabel || null,
				ok: (o) => (!d.orderOk || d.orderOk(null, o)) && o.every((y, i) => !byId.get(y).locked || order[i] === y), move: d.move };
			list.push(row);
			order.filter((y) => byId.get(y).movable).forEach((y) => of.set(y, row));
		}
		return { list, of };
	}
	const walk = (x) => {
		if (typeof x === 'string' || !Array.isArray(x))
			return;
		if (x.every((y) => typeof y === 'string') && x.some((y) => (byId.get(y) || {}).movable)) {
			const order = x.filter((y) => byId.get(y) && (byId.get(y).movable || byId.get(y).locked));
			const slots = new Map(order.map((y) => [y, { ...M.pos.get(y), h: 26 }]));
			if (order.every((y) => slots.get(y).x != null)) {
				const ys = order.map((y) => slots.get(y).y);
				const row = { key: `${d.key}:${order.join()}`, order, slots, label: d.orderLabel || null, band: { y: Math.min(...ys), h: 26 },
					ok: (o) => (!d.orderOk || d.orderOk(null, o)) && o.every((y, i) => !byId.get(y).locked || order[i] === y), move: d.move };
				list.push(row);
				order.filter((y) => byId.get(y).movable).forEach((y) => of.set(y, row));
			}
		}
		x.forEach(walk);
	};
	walk(d.chain);
	return { list, of };
}

// the arrangement a pane of w by h gives (for the status line and the checks), with the chosen panel's pages
export function arrangementFor(d, w, hh) {
	const A = arrange(d, { w, h: hh });
	return A ? `${A.arr} ${A.dens}${A.F && A.F.tabs ? ` tabs ${A.F.pages.length}x${A.F.per}` : ''}` : '';
}
