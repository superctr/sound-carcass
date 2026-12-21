// A list's rows chosen together (an effects page's keys or parts): a click on a row chooses it alone, Ctrl (Cmd) a
// click or a click on its check mark adds it or takes it away, Shift a click the run from the row clicked before.  A
// value set in a chosen row is set in every chosen row, as one step to undo; a drag's values sent no faster than the
// unit's MIDI takes them.  The choice is kept per list while the editor runs.
//
// pickList(o) -> a panel group { title, node, cols, h, fit }.  o:
//   id        the list's name, for its choice
//   keys      the rows' keys in the list's order
//   at(k)     the leaf a row's values are in
//   store     the store
//   label(k), tip(k), open(k)   a row's number, its tooltip and what a click on it opens
//   name(k)   a row's name after its number (none: no name)
//   cells(k, store) its controls, bound to the store given (the chosen rows' as one)
//   render()  the page drawn again (a choice made)
//   w         a row's width beside its check mark and number; title the group's
//   heads     [{ t, w }]: the cells' headings over each column of rows, each cell as wide as its heading's w
//   here      the row lit and scrolled into view (a key strip's key's), where one is
//
// chooseRows(id, keys) makes the rows the list's choice (a key strip's key's row alone); chosenRows(id) the choice.

import { h } from './ui.js';
import { platform } from './platform.js';
import { COLUMN } from './strips.js';

const ROW = 22, HEAD = 22, GAP = 10, HEADS = 18;
// (a data set's bytes at MIDI's 3125 a second)
const PER_ROW = 4;

const lists = new Map();
function listOf(id) {
	let L = lists.get(id);
	if (!L)
		lists.set(id, L = { on: new Set(), last: null, keys: [], at: null, M: null });
	return L;
}

export function chooseRows(id, keys) {
	const L = listOf(id);
	L.on = new Set(keys);
	L.last = keys.length ? keys[0] : null;
}
export const chosenRows = (id) => [...listOf(id).on];

const keyOf = (at) => `${at.base}:${at.id}`;

// the store as the chosen rows' controls see it: a set in one of them goes to all of them
function sameStore(S, chosen, at) {
	let last = -1e9, timer = null, want = null;
	const apply = () => {
		timer = null;
		last = platform.now();
		const w = want;
		want = null;
		S.group(() => w.rows.forEach((k) => S.set(at(k), w.p, w.v)));
	};
	return {
		param: (a, n) => S.param(a, n), get: (a, n) => S.get(a, n), text: (a, n) => S.text(a, n), name: (a, n) => S.name(a, n),
		leaf: (a) => S.leaf(a), bind: (a, f) => S.bind(a, f), setName: (...x) => S.setName(...x),
		begin: () => S.begin(), end: () => S.end(), group: (f) => S.group(f),
		set: (a, n, v, history = true, force = false) => {
			const rows = chosen();
			if (!history || rows.length < 2 || !rows.some((k) => keyOf(at(k)) === keyOf(a)))
				return S.set(a, n, v, history, force);
			want = { rows, p: S.param(a, n), v };
			if (timer)
				return;
			const wait = last + rows.length * PER_ROW - platform.now();
			if (wait <= 0)
				apply();
			else
				timer = platform.timer(apply, wait);
		},
	};
}

export function pickList(o) {
	const L = listOf(o.id), keys = o.keys;
	const chosen = () => L.keys.filter((k) => L.on.has(k));
	// (one store for the list while the editor runs, so that the page drawn again keeps its controls)
	L.keys = keys;
	L.at = o.at;
	if (!L.M || L.S !== o.store) {
		L.S = o.store;
		L.M = sameStore(o.store, chosen, (k) => L.at(k));
	}
	const M = L.M;
	const pick = (k, add) => (e) => {
		e.stopPropagation();
		if (e.shiftKey && L.last != null && keys.includes(L.last)) {
			const a = keys.indexOf(L.last), b = keys.indexOf(k);
			if (!(e.ctrlKey || e.metaKey))
				L.on.clear();
			keys.slice(Math.min(a, b), Math.max(a, b) + 1).forEach((x) => L.on.add(x));
		} else {
			if (add || e.ctrlKey || e.metaKey) {
				if (!L.on.delete(k))
					L.on.add(k);
			} else
				L.on = new Set([k]);
			L.last = k;
		}
		o.render();
	};
	const clear = () => {
		L.on.clear();
		o.render();
	};
	// (the row's end left free, somewhere to click it)
	const rowW = 16 + 30 + (o.name ? 52 : 0) + o.w + 4 * 4 + 16;
	const make = (per) => {
		const rows = Math.ceil(keys.length / per);
		const n = chosen().length;
		const cell = (c, i) => h('div', { class: c.kind === 'slider' ? 'grow' : null, style: o.heads ? { width: `${o.heads[i].w}px` } : null, onclick: (e) => e.stopPropagation() }, c);
		const row = (k) => h('div', { class: `pkrow${L.on.has(k) ? ' sel' : ''}${o.here === k ? ' here' : ''}`, reveal: o.here === k || null, onclick: pick(k, false) },
			h('span', { class: 'ck', title: 'Select with the others', onclick: pick(k, true) }, L.on.has(k) ? '✓' : ''),
			h('a', { title: o.tip(k), onclick: (e) => { e.stopPropagation(); o.open(k); } }, o.label(k)),
			o.name ? h('span', { class: 'pn' }, o.name(k)) : null,
			h('div', { class: 'pc' }, o.heads ? o.cells(k, M).slice(0, o.heads.length).map((c, i) => cell(c || h('span'), i)) : o.cells(k, M).filter(Boolean).map(cell)));
		const heads = () => h('div', { class: 'pkrow pkh' }, h('span', { class: 'ck' }), h('a', {}, ''), o.name ? h('span', { class: 'pn' }) : null,
			h('div', { class: 'pc' }, o.heads.map((x) => h('div', { style: { width: `${x.w}px` } }, x.t))));
		const node = h('div', { class: 'picks' },
			h('div', { class: 'pkhead' }, n > 1 ? [h('span', {}, `${n} selected`), h('button', { onclick: clear }, 'CLEAR')] : null),
			h('div', { class: 'pklist' }, Array.from({ length: per }, (_, c) =>
				h('div', { class: 'pkcol', style: { width: `${rowW}px` } }, o.heads ? heads() : null, keys.slice(c * rows, (c + 1) * rows).map(row)))));
		return { node, cols: Math.ceil((per * (rowW + GAP) - GAP + 8) / COLUMN), h: 22 + HEAD + rows * ROW + (o.heads ? HEADS : 0) };
	};
	// (as many columns as fit, the rows as even as they can be)
	const perOf = (cols) => {
		const most = Math.max(1, Math.floor((cols * COLUMN - 8 + GAP) / (rowW + GAP)));
		return Math.ceil(keys.length / Math.ceil(keys.length / most));
	};
	return { title: o.title, ...make(perOf(24)), fit: (cols) => make(perOf(cols)) };
}
