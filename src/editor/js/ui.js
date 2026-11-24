// The widgets the pages are made of: a tree of plain objects naming what is shown and what it is bound to (a
// store, a leaf, a parameter), holding no element.  A renderer turns the tree into what is seen (view.js; dom.js
// is the browser's).  Each control is bound to one parameter of one leaf: it draws the store's value and sets it.
// Drag up and down to change a value, shift for fine steps, or turn the wheel a step at a time; double-click a
// value box to type, ctrl-click to return it to its resting value.
//
// The nodes:
//   h(tag, attrs, ...kids)     a plain element, its tag one of HTML's few the pages use (div span b small h3 h4 p a
//                              pre label button input select option table tr td th img); attrs: class, id, title,
//                              style, value, placeholder, the input's type, size, min, max, selected, disabled,
//                              key (a list's kids matched by it when drawn again), reveal (scrolled into view),
//                              autofocus, and on* handlers, called with { shiftKey, ctrlKey, metaKey, altKey,
//                              value, index, dataTransfer (a drag's), stopPropagation() }
//   { tag: 'ctl', kind }       a control bound to a parameter: value, dropdown, choice, toggle, tri, name
//   { tag: 'picture' }         a drawing (draw.js) bound to what it watches
//   { tag: 'live' }            a part built again whenever what it watches changes, and drawn over the old in place;
//                              its build is always a node (an empty div while it shows nothing): a part a model has
//                              no parameter for (a control of an absent one is null) is left out of the tree instead

import { platform } from './platform.js';
import { isControl, word } from './words.js';
import { view } from './view.js';
import { channel } from './unit.js';
import { noteName } from './map.js';

export function h(tag, attrs = {}, ...kids) {
	return { tag, attrs: attrs || {}, kids: kids.flat(Infinity).filter((k) => k != null && k !== false) };
}

export const hasClass = (n, c) => !!(n && n.attrs && n.attrs.class && n.attrs.class.split(' ').includes(c));
export function addClass(n, c) {
	if (n)
		n.attrs.class = n.attrs.class ? `${n.attrs.class} ${c}` : c;
	return n;
}

// what changes, for a live part or a picture to follow: a signal, emitted by hand, or a leaf of a store (every change,
// or those of the parameters filter(param) passes)
export function signal() {
	const subs = new Set();
	return {
		on: (fn) => { subs.add(fn); return () => subs.delete(fn); },
		emit: () => { for (const fn of [...subs]) fn(); },
	};
}
export const watchStore = (store, at, filter) => (cb) => { store.bind(at, (q) => { if (!filter || filter(q)) cb(); }); };
export const watchSignal = (s) => (cb) => s.on(cb);
export const live = (watch, build, o = {}) => ({ tag: 'live', watch: [watch].flat().filter(Boolean), build, lazy: !!o.lazy });

// A picture: o.draw(g, w, h) records it (draw.js), drawn again when what o.watch names changes; o.w and o.h its
// size, o.fill to take its parent's width (o.w the least), o.fillH the height its flex column leaves it (o.h the
// least), o.on the pointer on the whole picture, o.cls, o.title;
// o.raster for pixels drawn as they are (images alone: the glass), o.view the size they are drawn at.
export const picture = (o) => ({ tag: 'picture', ...o, watch: [o.watch].flat().filter(Boolean) });

export function section(title, right, ...kids) {
	return h('div', { class: 'section' }, h('h3', {}, h('span', {}, title), right ? h('small', {}, right) : null), ...kids);
}

// a section holding a long list: on a page it takes the height the rest leaves, the list scrolled inside it; tip is
// its title row's tooltip
export function listSection(title, right, list, tip) {
	const n = addClass(section(title, right, h('div', { class: 'liblist' }, list)), 'libbox');
	if (tip)
		n.kids[0].attrs.title = tip;
	return n;
}

// The layout the pages share: a band of cells side by side, divided by lines, each cell a titled group of
// controls (a parameter group of the unit's own pages).  A band may lead with a heading cell, and may hold its
// cells in lines one under another (line()), each wrapping on its own when the page is narrow.
// Every cell has its title row, and its controls and graphs stand centred in the strip below it, so across a
// line a graph's middle is a knob's.
// A graph names itself (node.heading) and may bring its own tools for the title row (node.tools), which a cell
// without a title takes.
export function cell(title, ...kids) {
	kids = kids.flat().filter(Boolean);
	if (!kids.length)
		return null;
	const g = !title && kids.find((k) => k.heading);
	const t = g ? h('div', { class: 't' }, h('span', {}, g.heading), g.tools || null) : h('div', { class: 't' }, title || ' ');
	return h('div', { class: 'cell' }, t, h('div', { class: 'cg' }, kids));
}
const titled = (n, heading, tools) => Object.assign(n, { heading, tools });
// a cell that takes what is left of its line
export const grow = (c) => addClass(c, 'grow');
export function stack(...kids) {
	return h('div', { class: 'stack' }, kids.flat().filter(Boolean));
}
export const line = (...cells) => ({ line: cells.flat().filter(Boolean) });
export function band(head, ...cells) {
	cells = cells.flat().filter(Boolean);
	const lines = cells.some((c) => c.line) ? cells.map((c) => c.line || [c]) : [cells];
	return h('div', { class: 'band' }, head ? h('div', { class: 'cell head' }, head) : null,
		h('div', { class: 'lines' }, lines.map((l) => h('div', { class: 'line' }, l))));
}

// a control's label in mixed case: one written in capitals ("TIME KF") reads "Time KF", its acronyms, its single
// letters ("MFX A") and its numbered names kept
const ACRONYMS = new Set(['TVF', 'TVA', 'LFO', 'MFX', 'EFX', 'EQ', 'FXM', 'MIDI', 'KF', 'WG', 'CC', 'GM', 'GS', 'GM2', 'RPN', 'NRPN']);
export function mixedCase(s) {
	if (typeof s !== 'string' || /[a-z]/.test(s))
		return s;
	return s.split(' ').map((w, i) => (ACRONYMS.has(w) || w.length === 1 || /\d/.test(w) ? w
		: i === 0 ? w.charAt(0) + w.slice(1).toLowerCase() : w.toLowerCase())).join(' ');
}
function short(name, label) {
	return mixedCase(label != null ? label : typeof name === 'object' ? name.name : name);
}
const labelOf = (name, o) => (o.label === '' ? null : h('label', {}, short(name, o.label)));

// The control last touched with the mouse takes the arrow keys after it: up and right a step more, down and left a
// step less, shift ten.  It shows an outline while it has them.  The renderer hands over a token: the control's
// store, leaf and parameter, whether it is still shown (alive) and how to mark it.
let held = null;
export function takeKeys(token) {
	if (held && held.mark && held !== token)
		held.mark(false);
	held = token;
	if (token.mark)
		token.mark(true);
}
// the arrow keys taken back from the control that has them
export function dropKeys() {
	if (held && held.mark)
		held.mark(false);
	held = null;
}
// whether a control has the arrow keys
export const hasKeys = () => !!held && held.alive();
export function nudge(d) {
	if (!held || !held.alive())
		return false;
	held.store.set(held.at, held.p, held.store.get(held.at, held.p) + d);
	return true;
}

// a parameter's resting value, which ctrl-click returns it to
export const resting = (p) => (p.fmt.center != null ? p.fmt.center : p.min);

// The step of a wheel for a control it turns: 1 up, -1 down, 0 when it moves mostly sideways (a second wheel, a
// touchpad scrolling across), which the control leaves to what scrolls around it (its handler answers false).
export function wheelStep(e) {
	const dx = Math.abs(e.deltaX || 0), dy = Math.abs(e.deltaY || 0);
	return !dy || dx >= dy ? 0 : e.deltaY < 0 ? 1 : -1;
}

// vertical drag and the wheel, in raw steps (the wheel one a notch): the pointer handlers of a value box or a
// knob.  e.take() hands the control the arrow keys.
export function valueDrag(store, at, p, pxPerStep) {
	let v0 = null;
	return {
		down: (e) => {
			if (e.button !== 0)
				return false;
			e.take(store, at, p);
			if (e.ctrlKey || e.metaKey) {
				store.set(at, p, resting(p));
				return false;
			}
			v0 = store.get(at, p);
			return true;
		},
		move: (e) => {
			if (v0 == null)
				return;
			const range = p.max - p.min;
			const per = e.shiftKey ? 8 : Math.max(0.6, Math.min(pxPerStep, 300 / Math.max(range, 1)));
			store.set(at, p, v0 - e.dy / per);
		},
		up: () => { v0 = null; },
		wheel: (e) => {
			const d = wheelStep(e);
			if (!d)
				return false;
			store.set(at, p, store.get(at, p) + d);
		},
	};
}

// what a typed value means: the display text it matches, else the value whose text reads nearest the number
// ("-20" finds L20 on a pan), else the number as the raw value
export function parseValue(p, s) {
	s = s.trim();
	if (!s)
		return null;
	const flat = (t) => t.toLowerCase().replace(/\s+/g, '');
	const numOf = (t) => {
		t = t.trim();
		let m = t.match(/^L(\d+(?:\.\d+)?)$/);
		if (m)
			return -parseFloat(m[1]);
		m = t.match(/^(\d+(?:\.\d+)?)R$/);
		if (m)
			return parseFloat(m[1]);
		m = t.match(/[-+]?\d+(?:\.\d+)?/);
		return m ? parseFloat(m[0]) : NaN;
	};
	const want = flat(s), x = numOf(s);
	const n = p.max - p.min + 1;
	if (n <= 4096) {
		let best = null, bd = Infinity;
		for (let v = p.min; v <= p.max; v++) {
			const t = p.fmt.text(v);
			if (flat(t) === want)
				return v;
			const d = Math.abs(numOf(t) - x);
			if (d < bd) { bd = d; best = v; }
		}
		return isNaN(x) ? null : best;
	}
	if (isNaN(x))
		return null;
	const a = numOf(p.fmt.text(p.min)), b = numOf(p.fmt.text(p.max));
	if (isNaN(a) || isNaN(b) || a === b)
		return Math.round(x);
	return Math.round(p.min + (x - a) / (b - a) * (p.max - p.min));
}

const ctl = (kind, store, at, p, o, extra = {}) => ({ tag: 'ctl', kind, store, at, p, o, ...extra });

// A value's text, bound to it: o.cls 'val' (a box that drags, typed into on a double-click) or 'v' (a knob's or a
// fader's, typed into on a click); o.w the box's least width.  Typing keeps the text under the field, so the box
// keeps its size.
export const value = (store, at, p, o = {}) => ctl('value', store, at, p, o);

export function num(store, at, name, o = {}) {
	const p = store.param(at, name);
	if (p.absent)
		return null;
	return h('div', { class: 'ctl' }, labelOf(name, o), value(store, at, p, { cls: 'val', w: o.w || 64,
		title: `${p.name}  (${p.min}–${p.max}); double-click to type` }));
}

// a list of every value, a value outside the range (an effect's left from the type before, which the unit keeps)
// shown as its number; o.w its width, o.labels(text) a value's text in the list, o.disabled
// a dropdown over a store-like source of its own ({ bind, get, set }: a value that is more than one parameter), its
// labels given
export const dropdown = (store, at, p, o, labels) => ctl('dropdown', store, at, p, o, { labels });

export function select(store, at, name, o = {}) {
	const p = store.param(at, name);
	if (p.absent)
		return null;
	let labels = p.fmt.labels || Array.from({ length: p.max - p.min + 1 }, (_, i) => (p.fmt.named || p.fmt.text)(p.min + i));
	if (isControl(name))
		labels = labels.map(word);
	if (o.labels)
		labels = labels.map(o.labels);
	// a value kept for a gap in the list (the controllers' CC32) is not one to choose
	let values = null;
	if (p.fmt.gap) {
		values = labels.map((_, i) => p.min + i).filter((v) => !p.fmt.gap(v));
		labels = values.map((v) => labels[v - p.min]);
	}
	// the values a place takes of the parameter's (the Fantom's MFX2 and MFX3 types)
	if (o.only) {
		const all = values || labels.map((_, i) => p.min + i);
		values = all.filter((v) => o.only.includes(v));
		labels = values.map((v) => labels[all.indexOf(v)]);
	}
	return h('div', { class: 'ctl' }, labelOf(name, o), ctl('dropdown', store, at, p, o, { labels, values }));
}

export function toggle(store, at, name, o = {}) {
	const p = store.param(at, name);
	if (p.absent)
		return null;
	return ctl('toggle', store, at, p, o, { label: short(name, o.label) });
}

// a knob's face: the arc from its start (a centred one's from its middle, c the middle's place from 0 to 1, true for
// half way) to its value, and its pointer
export function drawKnob(g, W, r, f, c) {
	const a0 = Math.PI * 0.75, a1 = Math.PI * 2.25;
	const pt = (a, rr) => [W / 2 + rr * Math.cos(a), W / 2 + rr * Math.sin(a)];
	g.circle(W / 2, W / 2, r, { fill: 'well', stroke: 'line2', role: 'knob-body' });
	const start = c === true ? Math.PI * 1.5 : typeof c === 'number' ? a0 + (a1 - a0) * c : a0, end = a0 + (a1 - a0) * f;
	const lo = Math.min(start, end), hi = Math.max(start, end);
	const [x0, y0] = pt(lo, r + 4), [x1, y1] = pt(hi, r + 4);
	g.path(hi - lo > 0.01 ? `M${x0},${y0} A${r + 4},${r + 4} 0 ${hi - lo > Math.PI ? 1 : 0} 1 ${x1},${y1}` : '',
		{ fill: 'none', stroke: 'accent', width: 2.5, cap: 'round' });
	const [px, py] = pt(end, r - 4);
	g.line(W / 2, W / 2, px, py, { stroke: 'text', width: 2, cap: 'round' });
}

export function knob(store, at, name, o = {}) {
	const p = store.param(at, name);
	if (p.absent)
		return null;
	const r = o.size || 17;
	const W = 2 * r + 14;
	const face = picture({ w: W, h: W, cls: 'knob', title: p.name, watch: watchStore(store, at), on: valueDrag(store, at, p, 2),
		draw: (g) => drawKnob(g, W, r, (store.get(at, p) - p.min) / Math.max(1, p.max - p.min),
			p.fmt.center != null && (p.fmt.center - p.min) / Math.max(1, p.max - p.min)) });
	return h('div', { class: 'ctl center', title: p.name }, labelOf(name, o), face,
		o.value === false ? null : value(store, at, p, { cls: 'v', title: 'Click to type a value' }));
}

// a vertical fader, o.h tall, or with o.fill as tall as its flex column leaves it (o.h the least); o.color its
// level's colour (the theme's accent-dim)
export function fader(store, at, name, o = {}) {
	const p = store.param(at, name);
	if (p.absent)
		return null;
	let H = o.h || 140;
	const W = 26;
	const set = (e) => store.set(at, p, p.min + (1 - (e.y - 5) / H) * (p.max - p.min));
	const face = picture({ w: W, h: H + 10, fillH: !!o.fill, cls: 'fader', watch: watchStore(store, at),
		on: {
			down: (e) => {
				e.take(store, at, p);
				if (e.ctrlKey || e.metaKey) {
					store.set(at, p, resting(p));
					return false;
				}
				set(e);
				return true;
			},
			move: set,
			wheel: (e) => {
				const d = wheelStep(e);
				if (!d)
					return false;
				store.set(at, p, store.get(at, p) + d);
			},
		},
		draw: (g, w, hh) => {
			H = hh - 10;
			const f = (store.get(at, p) - p.min) / Math.max(1, p.max - p.min);
			const y = 5 + H * (1 - f);
			g.rect(W / 2 - 4, 5, 8, H, { rx: 3, fill: 'well', stroke: 'line' });
			g.rect(W / 2 - 3, y, 6, Math.max(0, 5 + H - y), { rx: 2, fill: o.color || 'accent-dim' });
			g.rect(2, y - 5, W - 4, 10, { rx: 2, fill: 'cap', stroke: 'cap-edge' });
		} });
	return h('div', { class: 'ctl center', title: p.name }, labelOf(name, o), face,
		value(store, at, p, { cls: 'v', title: 'Click to type a value' }));
}

// A channel's activity (channels.js), a bar beside its faders as tall as their flex column leaves it: green, orange
// from half, red near the top
export function activity(C, at, o = {}) {
	// laid out as a fader is, a label above and a value below, so its bar is as tall as theirs
	return h('div', { class: 'ctl center activity' }, h('label', {}, '\u00a0'), activityBar(C, at, o), h('div', { class: 'v' }, '\u00a0'));
}
function activityBar(C, at, o) {
	// as wide as a fader, its bar as wide as a fader's track and in the middle, so the gaps between them are even
	const W = 26, B = 8;
	return picture({ w: W, h: o.h || 80, fillH: true, title: 'The notes the channel plays', watch: watchSignal(C.levelChanged),
		draw: (g, w, hh) => {
			const H = hh - 10, v = C.level(at), x = (W - B) / 2;
			g.rect(x, 5, B, H, { rx: 3, fill: 'well', stroke: 'line' });
			if (v >= 0.004)
				g.rect(x + 1, 5 + H * (1 - v), B - 2, H * v, { rx: 2, fill: v > 0.9 ? 'red' : v > 0.5 ? 'orange' : 'green', opacity: 0.85 });
		} });
}

// a horizontal slider o.w wide (a pitch bend's): with o.spring it goes back to that value when let go
export function hslider(store, at, name, o = {}) {
	const p = store.param(at, name);
	if (p.absent)
		return null;
	const W = o.w || 80, H = 14;
	const set = (e) => store.set(at, p, p.min + Math.max(0, Math.min(1, (e.x - 6) / (W - 12))) * (p.max - p.min));
	const face = picture({ w: W, h: H, cls: 'hfader', title: o.title || p.name, watch: watchStore(store, at),
		on: {
			down: (e) => {
				e.take(store, at, p);
				set(e);
				return true;
			},
			move: set,
			up: () => { if (o.spring != null) store.set(at, p, o.spring); },
		},
		draw: (g) => {
			const f = (store.get(at, p) - p.min) / Math.max(1, p.max - p.min);
			const x = 6 + (W - 12) * f;
			g.rect(4, H / 2 - 3, W - 8, 6, { rx: 3, fill: 'well', stroke: 'line' });
			if (p.fmt.center != null)
				g.line(W / 2, 2, W / 2, H - 2, { stroke: 'line2', width: 1 });
			g.rect(x - 5, 1, 10, H - 2, { rx: 2, fill: 'cap', stroke: 'cap-edge' });
		} });
	return h('div', { class: 'ctl center', title: o.title || p.name }, labelOf(name, o), face);
}

// A switch of a few ways, every choice in view: one click chooses.  Up to four stand one above another, more
// in two columns, or as many columns as o.cols asks (a row of them, where the row spans what is above it).  The
// renderer fills the last row's gap.
export function choice(store, at, name, o = {}) {
	const p = store.param(at, name);
	if (p.absent)
		return null;
	const labels = p.fmt.labels;
	const cols = o.cols || (labels.length <= 4 ? 1 : 2);
	return h('div', { class: 'ctl' }, labelOf(name, o), ctl('choice', store, at, p, o, { labels, cols, rows: Math.ceil(labels.length / cols) }));
}

// whether a parameter's choices fit a switch: up to four of any length short of a line, up to eight short ones
const fitsSwitch = (labels) => labels.length <= 4 ? labels.every((l) => l.length <= 16)
	: labels.length <= 8 && labels.every((l) => l.length <= 6);

// the right control for a parameter's kind; a fixed width (a table's cell) keeps a list a dropdown
export function auto(store, at, name, o = {}) {
	const p = store.param(at, name);
	if (p.absent)
		return null;
	if (p.max - p.min === 1 && p.fmt.labels && /^OFF$/.test(p.fmt.labels[0]))
		return toggle(store, at, name, o);
	if (p.fmt.labels)
		return o.cols || (!o.w && fitsSwitch(p.fmt.labels)) ? choice(store, at, name, o) : select(store, at, name, o);
	return num(store, at, name, o);
}

// the patch's or the key's name, as many characters as it has
export function nameField(store, at, label, n = 12) {
	return h('div', { class: 'ctl' }, h('label', {}, label), { tag: 'ctl', kind: 'name', store, at, n });
}

// An envelope as the unit draws it: a fixed time scale, T1-T3 each up to a quarter of the width at 127 one after
// another, key-off at three quarters whatever they are, T4 after it.  `levels` names L0..L4 (null where the level
// is fixed: the TVA's L0 and L4 at the bottom, the pitch envelope's at the centre).  Every point drags in time
// and, where it has a level, in level; the release's end drags in time.
// Every envelope as its graph or as its values (T1-T4, the levels), one switch in each one's corner turning them
// all; the choice kept.  envView.onChange redraws the page.
export const envView = { table: false, onChange: () => {} };
envView.table = platform.storage.get('xv-editor-env') === 'values';
export function envelope(store, at, times, levels, o = {}) {
	const W = o.w || 380, H = o.h || 110;
	const sw = h('div', { class: 'envsw' }, ['Graph', 'Values'].map((t, i) => h('span', {
		class: envView.table === !!i ? 'on' : '',
		onclick: () => {
			envView.table = !!i;
			platform.storage.set('xv-editor-env', i ? 'values' : 'graph');
			envView.onChange();
		} }, t)));
	const v = envView.table ? envelopeValues(store, at, times, levels, W, H) : envelopeGraph(store, at, times, levels, o);
	return titled(h('div', { class: 'envbox', style: { width: `${W}px` } }, v), envView.table ? 'Envelope values' : 'Envelope curve', sw);
}

function envelopeValues(store, at, times, levels, W, H) {
	const n = (name, label) => (name ? num(store, at, name, { label, w: 44 }) : h('div', { class: 'ctl' }));
	// T1 over L1 and so on, each time standing over the level it ends at; nothing over L0
	return h('div', { class: 'env envvals', style: { width: `${W}px`, height: `${H}px` } },
		h('div', {}), times.map((t, i) => n(t, `T${i + 1}`)), levels.map((l, i) => n(l, `L${i}`)));
}

function envelopeGraph(store, at, times, levels, o = {}) {
	const W = o.w || 380, H = o.h || 110, pad = 8;
	const tp = times.map((n) => store.param(at, n));
	const lp = levels.map((n) => (n ? store.param(at, n) : null));
	const color = o.color || 'orange';
	const lead = lp.find((x) => x);
	const bip = lead && lead.fmt.center != null;
	const span = W - 2 * pad, seg = span * 0.23, xoff = pad + span * 0.77;
	const frac = (p, v) => (v - p.min) / Math.max(1, p.max - p.min);
	const fixedY = bip ? H / 2 : H - pad;
	// a point's drag: from its time and level when taken
	const drags = [0, 1, 2, 3, 4].map((i) => {
		let start = null;
		return {
			down: () => {
				start = { t: i ? store.get(at, tp[i - 1]) : 0, l: lp[i] ? store.get(at, lp[i]) : 0 };
				store.begin();
				return true;
			},
			move: (e) => {
				if (!start)
					return;
				if (i > 0)
					store.set(at, tp[i - 1], start.t + e.dx / seg * tp[i - 1].max);
				if (lp[i])
					store.set(at, lp[i], start.l - e.dy / (H - 2 * pad) * (lp[i].max - lp[i].min));
			},
			up: () => {
				start = null;
				store.end();
			},
		};
	});
	return picture({ w: W, h: H, cls: 'env', watch: watchStore(store, at), draw: (g) => {
		const t = tp.map((p) => store.get(at, p) / p.max);
		const xs = [pad, pad + t[0] * seg];
		xs.push(xs[1] + t[1] * seg, xs[1] + t[1] * seg + t[2] * seg);
		xs.push(xoff + t[3] * seg);
		const ly = lp.map((p) => (p ? H - pad - (H - 2 * pad) * frac(p, store.get(at, p)) : fixedY));
		const pts = [[xs[0], ly[0]], [xs[1], ly[1]], [xs[2], ly[2]], [xs[3], ly[3]], [xoff, ly[3]], [xs[4], ly[4]]];
		const d = 'M' + pts.map((q) => q.join(',')).join(' L');
		if (bip)
			g.line(pad, H / 2, W - pad, H / 2, { stroke: 'line2', dash: '3,3' });
		g.path(`${d} L${xs[4]},${fixedY} L${pad},${fixedY} Z`, { fill: color + '22', stroke: 'none' });
		g.path(d, { fill: 'none', stroke: color, width: 1.8, join: 'round' });
		g.line(xoff, 3, xoff, H - 3, { stroke: 'dim', dash: '2,3' });
		g.text(xoff + 4, 12, 'KEY OFF', { size: 9.5, fill: 'dim' });
		const dp = [pts[0], pts[1], pts[2], pts[3], pts[5]];
		dp.forEach((q, i) => {
			if (i || lp[0])
				g.circle(q[0], q[1], 4.5, { fill: color, stroke: 'well', width: 1.2, cursor: 'grab' }).on = drags[i];
		});
	} });
}

// An LFO's shape as the unit plots it: four and a half cycles of its waveform at any rate, flat until its delay,
// its fade in or out marked, shifted by its offset.  The names are the block's (prefix "LFO1 ").
export function lfoPlot(store, at, prefix, o = {}) {
	const W = o.w || 300, H = o.h || 80, pad = 6;
	const N = { 'Wave Form': 'Wave Form', Offset: 'Offset', 'Delay Time': 'Delay Time', 'Fade Time': 'Fade Time', 'Fade Mode': 'Fade Mode', ...(o.names || {}) };
	const P = (n) => store.param(at, prefix + N[n]);
	const rnd = Array.from({ length: 64 }, (_, i) => Math.sin(i * 12.9898 + 78.233) * 43758.5453 % 1);
	const wave = (form, ph) => {
		const f = ph - Math.floor(ph);
		switch (form) {
		case 'SIN': return Math.sin(2 * Math.PI * f);
		case 'TRI': return f < 0.25 ? 4 * f : f < 0.75 ? 2 - 4 * f : 4 * f - 4;
		case 'SAW-UP': return 2 * f - 1;
		case 'SAW-DW': return 1 - 2 * f;
		case 'SQR': return f < 0.5 ? 1 : -1;
		case 'RND': case 'S&H': return rnd[Math.floor(ph * 2) & 63];
		case 'BEND-UP': return 1 - 2 * Math.pow(1 - Math.min(ph, 1), 2);
		case 'BEND-DW': return -1 + 2 * Math.pow(1 - Math.min(ph, 1), 2);
		case 'TRP': return f < 0.2 ? 5 * f : f < 0.5 ? 1 : f < 0.7 ? 1 - 5 * (f - 0.5) : 0;
		case 'CHS': return Math.sin(7.3 * ph) * Math.cos(3.1 * ph * ph);
		default: return 0;
		}
	};
	return titled(picture({ w: W, h: H, cls: 'env', watch: watchStore(store, at), draw: (g) => {
		const form = store.text(at, prefix + N['Wave Form']).replace(/^SAW$/, 'SAW-UP').replace(/^RND\d$/, 'RND');
		const span = W - 2 * pad, unit = span * 0.35 / 127;
		const delay = store.get(at, P('Delay Time')) * unit, fade = store.get(at, P('Fade Time')) * unit;
		const mode = store.text(at, prefix + N['Fade Mode']);
		const off = parseFloat(store.text(at, prefix + N.Offset)) || 0;
		const amp = (H / 2 - pad) * 0.8;
		const d = [];
		for (let x = 0; x <= span; x++) {
			let gain;
			if (/IN$/.test(mode))
				gain = x < delay ? 0 : x < delay + fade ? (x - delay) / fade : 1;
			else
				gain = x < delay ? 1 : x < delay + fade ? 1 - (x - delay) / fade : 0;
			const v = gain * (wave(form, x / span * 4.5) + off / 100);
			d.push(`${pad + x},${H / 2 - v * amp}`);
		}
		g.line(pad, H / 2, W - pad, H / 2, { stroke: 'line2', dash: '3,3' });
		const mx = pad + delay + (fade || 0);
		if (delay + fade > 0)
			g.line(mx, 3, mx, H - 3, { stroke: 'dim', dash: '2,3' });
		g.path('M' + d.join(' L'), { fill: 'none', stroke: o.color || 'accent', width: 1.6 });
	} }), 'Waveform');
}

// The tone generator's filter as its coefficients make it: a state-variable filter at the machine's rate (o.rate)
//   low += f·band;  high = in − q·band − low;  band += f·high
// with f = 2·sin(π·fc/fs), fc = 4.97348 Hz · 2^(cents/1200) and the cutoff 0-127 across 13972 cents; q the feedback
// by resonance index (o.feedback, the firmware's table in Q15; 2^(−6r/127) without it), f held where f·(f + q) = 2
// (the pole at a quarter of the rate).  At resonance 0, q = max(1, 1.16068 − f/4) under f ≤ 1.  LPF2 ignores the
// resonance, critically damped at most; LPF3 is one pole (f·q = 1).  LPF, BPF, HPF and PKG take low, band, high
// and low − high.  Drawn exactly, as the filter's response at each frequency.
export function filterCoefficients(type, cutoff, resonance, rate, feedback) {
	const fc = 4.97348 * 2 ** (Math.floor(cutoff * 13972 / 127) / 1200);
	const F = Math.min(65535 / 32768, 2 * Math.sin(Math.PI * Math.min(fc, rate / 2) / rate));
	const r = Math.max(0, Math.min(127, resonance));
	const fb = (i) => (feedback ? feedback[i] / 32768 : 2 ** (-6 * i / 127));
	if (type === 'LPF2') {
		const f = Math.min(F, 1);
		return { f, q: Math.min(Math.max(1, 1.1608 - f / 4), 2 - f), tap: 'low' };
	}
	if (type === 'LPF3') {
		const f = Math.min(F, 1);
		return { f, q: Math.max(1, Math.min(65535 / 32768, 1 / f)), tap: 'low' };
	}
	const tap = { LPF: 'low', BPF: 'band', HPF: 'high', PKG: 'peak' }[type] || 'off';
	if (r === 0) {
		const f = Math.min(F, 1);
		return { f, q: Math.max(fb(0), 1.16068 - f / 4), tap };
	}
	const q = fb(r);
	return { f: Math.min(F, (Math.sqrt(q * q + 8) - q) / 2), q, tap };
}

// the response's gain at w radians a sample
export function filterGain({ f, q, tap }, w) {
	if (tap === 'off')
		return 1;
	// z⁻¹ and a = 1 − z⁻¹, complex as [re, im]
	const zr = Math.cos(w), zi = -Math.sin(w), ar = 1 - zr, ai = -zi;
	const mul = (x, y) => [x[0] * y[0] - x[1] * y[1], x[0] * y[1] + x[1] * y[0]];
	const div = (x, y) => { const d = y[0] * y[0] + y[1] * y[1]; return [(x[0] * y[0] + x[1] * y[1]) / d, (x[1] * y[0] - x[0] * y[1]) / d]; };
	const z = [zr, zi], a = [ar, ai];
	// band·(a/f + q·z⁻¹ + f·z⁻¹/a) = in
	const za = div(z, a);
	const k = [a[0] / f + q * zr + f * za[0], a[1] / f + q * zi + f * za[1]];
	const band = div([1, 0], k);
	const low = mul([f * za[0], f * za[1]], band);
	const high = [band[0] * a[0] / f - band[1] * a[1] / f, band[0] * a[1] / f + band[1] * a[0] / f];
	const out = tap === 'low' ? low : tap === 'band' ? band : tap === 'high' ? high : [low[0] - high[0], low[1] - high[1]];
	return Math.hypot(out[0], out[1]);
}

// o.coefficients(): the filter's {f, q, tap} where a machine computes its own, else the XV's from the names' values
export function filterPlot(store, at, names, o = {}) {
	// at least its own width, and as wide as its columns make it: drawn again at the width it is given
	const H = o.h || 84, pad = 4, rate = o.rate || 44100;
	const f0 = Math.log10(20), f1 = Math.log10(Math.min(20000, rate / 2)), top = 24, bottom = -36;
	const color = o.color || 'orange';
	const svg = picture({ w: o.w || 200, h: H, fill: true, cls: 'env fill', watch: watchStore(store, at), draw: (g, W) => {
		const x = (f) => pad + (Math.log10(f) - f0) / (f1 - f0) * (W - 2 * pad);
		const y = (db) => pad + (top - Math.max(bottom, Math.min(top, db))) / (top - bottom) * (H - 2 * pad);
		for (const f of [100, 1000, 10000])
			g.line(x(f), pad, x(f), H - pad, { stroke: 'line' });
		g.line(pad, y(0), W - pad, y(0), { stroke: 'line2', dash: '3,3' });
		const c = o.coefficients ? o.coefficients() : filterCoefficients(store.text(at, names.type), store.get(at, names.cutoff), store.get(at, names.resonance), rate, o.feedback);
		const d = [];
		for (let i = 0; i <= 160; i++) {
			const fr = 10 ** (f0 + (f1 - f0) * i / 160);
			d.push(`${x(fr).toFixed(1)},${y(20 * Math.log10(filterGain(c, 2 * Math.PI * fr / rate) || 1e-6)).toFixed(1)}`);
		}
		g.path(`M${pad},${H - pad} L` + d.join(' L') + ` L${W - pad},${H - pad} Z`, { fill: color + '30', stroke: 'none' });
		g.path('M' + d.join(' L'), { fill: 'none', stroke: color, width: 1.6 });
	} });
	return titled(h('div', { class: 'ctl' }, o.label ? h('label', {}, o.label) : null, svg), 'Frequency response');
}

// A value against the key as the unit draws one: keys 0-127 across, the pivot key marked, a level of 100 moving the
// line a half-height over 64 keys from the pivot, clipped at the box.  `at(key)` is the value at a key in those units
// (100 for a half-height at 64 keys).
function keyPlot(store, watchAt, pivot, at, o = {}) {
	const H = o.h || 84, pad = 4, color = o.color || 'green';
	return picture({ w: o.w || 200, h: H, fill: true, cls: 'env fill', watch: watchStore(store, watchAt), draw: (g, W) => {
		const x = (k) => pad + k / 127 * (W - 2 * pad), mid = H / 2, half = H / 2 - pad;
		const y = (v) => mid - Math.max(-1, Math.min(1, v / 100)) * half;
		for (let k = 0; k <= 120; k += 12)
			g.line(x(k), H - pad - 3, x(k), H - pad, { stroke: 'line2' });
		g.line(pad, mid, W - pad, mid, { stroke: 'line2', dash: '3,3' });
		g.line(x(pivot()), pad, x(pivot()), H - pad, { stroke: 'dim', dash: '2,3' });
		const d = [];
		for (let k = 0; k <= 127; k++)
			d.push(`${x(k).toFixed(1)},${y(at(k)).toFixed(1)}`);
		g.path(`M${pad},${mid} L` + d.join(' L') + ` L${W - pad},${mid} Z`, { fill: color + '30', stroke: 'none' });
		g.path('M' + d.join(' L'), { fill: 'none', stroke: color, width: 1.6 });
	} });
}

// The TVA's bias: the level moved by the distance from the position, below it (LOWER), above it (UPPER), both ways
// (LOWER&UPPER) or across it, down on one side and up on the other (ALL)
export function biasPlot(store, at, o = {}) {
	const level = () => parseFloat(store.text(at, 'Bias Level')) || 0;
	const pos = () => store.get(at, 'Bias Position');
	const f = (k) => {
		const d = (k - pos()) / 64 * level(), dir = store.text(at, 'Bias Direction');
		return dir === 'LOWER' ? (k < pos() ? -d : 0) : dir === 'UPPER' ? (k > pos() ? d : 0) : dir === 'ALL' ? d : Math.abs(d);
	};
	return titled(keyPlot(store, at, pos, f, o), 'Bias');
}

// The TVF's cutoff keyfollow: the cutoff moved across the keys about C4, +100 an octave an octave
export function keyfollowPlot(store, at, name, o = {}) {
	return keyPlot(store, at, () => 60, (k) => (k - 60) / 64 * (parseFloat(store.text(at, name)) || 0), o);
}

// The TVF's graph: its frequency response, or its cutoff against the key; one switch in each one's corner turning
// them all, the choice kept.  filterView.onChange redraws the page.
export const filterView = { keyfollow: platform.storage.get('xv-editor-tvf-graph') === 'keyfollow', onChange: () => {} };
export function filterGraph(store, at, names, o = {}) {
	const sw = h('div', { class: 'envsw' }, ['Response', 'Keyfollow'].map((t, i) => h('span', {
		class: filterView.keyfollow === !!i ? 'on' : '',
		onclick: () => {
			filterView.keyfollow = !!i;
			platform.storage.set('xv-editor-tvf-graph', i ? 'keyfollow' : 'response');
			filterView.onChange();
		} }, t)));
	const v = filterView.keyfollow ? h('div', { class: 'ctl' }, keyfollowPlot(store, at, names.keyfollow, o)) : filterPlot(store, at, names, o);
	return titled(v, filterView.keyfollow ? 'Cutoff keyfollow' : 'Frequency response', sw);
}

// A velocity curve as the unit draws one beside its value: the curve the parameter names out of the machine's
// own (from its curves map, maps/curves_<model>.json), velocity across, its effect up; FIXED a flat line.  None without the
// curves.  o.fixed false: the list has no FIXED before its curves (the JV-1080's 1 to 7).
export function curvePlot(store, at, name, curves, o = {}) {
	const p = store.param(at, name);
	if (p.absent || !curves)
		return null;
	const W = o.w || 56, H = o.h || 64, pad = 3;
	return h('div', { class: 'ctl' }, picture({ w: W, h: H, cls: 'env', watch: watchStore(store, at), draw: (g) => {
		const c = curves[store.get(at, p) - p.min - (o.fixed === false ? 0 : 1)];
		const top = Math.max(...curves.flat(), 1);
		const d = [];
		for (let v = 0; v < 128; v += 3)
			d.push(`${(pad + v / 127 * (W - 2 * pad)).toFixed(1)},${(H - pad - (c ? c[v] / top : 0.5) * (H - 2 * pad)).toFixed(1)}`);
		g.path('M' + d.join(' L'), { fill: 'none', stroke: o.color || 'accent', width: 1.6, dash: c ? '' : '3,3' });
	} }));
}

// A range's fades: a double-click beside the range toggles that side's, where it has none one reaching the key; on an
// end or a fade's dot (side 'lower' or 'upper') that side's, FADE keys wide as far as the keyboard goes
const FADE = 12;
const fadeOf = (store, at, n) => (n && !store.param(at, n).absent ? n : null);
export function toggleFade(store, at, names, k, side = null) {
	const lo = store.get(at, names.lower), hi = store.get(at, names.upper);
	if (!side && k >= lo && k <= hi)
		return;
	const lower = side ? side === 'lower' : k < lo;
	const n = fadeOf(store, at, lower ? names.fadeLower : names.fadeUpper);
	if (!n)
		return;
	const w = store.get(at, n) ? 0 : side ? Math.min(FADE, lower ? lo : 127 - hi) : lower ? lo - k : k - hi;
	store.set(at, n, Math.min(store.param(at, n).max, w));
}

// One drag of a range's end (lower or upper) to the key boundary x: its fade's far foot stays where it was until the
// end reaches it, and the fade is then gone for the rest of the drag.  Made when the end is pressed.
export function endDrag(store, at, names, lower) {
	const get = (n) => (n ? store.get(at, n) : 0);
	const fn = fadeOf(store, at, lower ? names.fadeLower : names.fadeUpper);
	const w0 = get(fn), foot = lower ? get(names.lower) - w0 : get(names.upper) + w0;
	let kept = w0 > 0;
	return (x) => store.group(() => {
		const e = lower ? Math.min(Math.round(x), get(names.upper)) : Math.max(Math.round(x) - 1, get(names.lower));
		store.set(at, lower ? names.lower : names.upper, e);
		if (kept) {
			const w = lower ? e - foot : foot - e;
			kept = w > 0;
			store.set(at, fn, Math.max(0, Math.min(store.param(at, fn).max, w)));
		}
	});
}

// a range's end as the pointer takes it: dragged (endDrag), double-clicked for its side's fade; o.grab() when taken
export function rangeEnd(store, at, names, lower, key, o = {}) {
	let move = null;
	return { down: () => { if (o.grab) o.grab(); move = endDrag(store, at, names, lower); return true; }, move: (e) => move && move(key(e)),
		dblclick: () => toggleFade(store, at, names, 0, lower ? 'lower' : 'upper') };
}

// A range over 0-127 drawn as a bar: its lower and upper ends dragged by their white handles, its fade widths (where
// it has them, shown only while wider than zero) by the dim ones past each end, the faded span drawn lighter.  names: lower, upper, fade lower,
// fade upper; an end dragged keeps its fade's far foot (endDrag); a double-click beside the range, or on an end or a
// fade's handle, toggles that side's fade (toggleFade); o.grab() when a handle is taken,
// o.color the range's, o.h the bar's height, o.bg its ground.
export function rangeBar(store, at, names, o = {}) {
	const H = o.h || 18;
	const get = (n) => (n ? store.get(at, n) : 0);
	// a handle's value where the pointer is: an end the key under it, a fade the distance from its end
	const drag = (set) => ({
		down: () => { if (o.grab) o.grab(); return true; },
		move: (e) => set((e.x / e.w) * 128),
	});
	const key = (e) => (e.x / e.w) * 128;
	const hl = rangeEnd(store, at, names, true, key, o), hu = rangeEnd(store, at, names, false, key, o);
	const fl = { ...drag((x) => store.set(at, names.fadeLower, get(names.lower) - Math.round(x))), dblclick: () => toggleFade(store, at, names, 0, 'lower') };
	const fu = { ...drag((x) => store.set(at, names.fadeUpper, Math.round(x) - get(names.upper) - 1)), dblclick: () => toggleFade(store, at, names, 0, 'upper') };
	const on = names.fadeLower || names.fadeUpper ? { dblclick: (e) => toggleFade(store, at, names, Math.floor((e.x / e.w) * 128)) } : null;
	return picture({ w: 0, h: H, fill: true, cls: 'rangebar', on, watch: watchStore(store, at), draw: (g, W) => {
		const px = (v) => Math.round((v / 128) * W);
		const lo = get(names.lower), hi = get(names.upper), wl = get(names.fadeLower), wu = get(names.fadeUpper);
		const a = Math.max(0, lo - wl), z = Math.min(128, hi + 1 + wu);
		const c = o.color || 'accent88';
		if (o.bg !== null)
			g.rect(0, 0, W, H, { rx: 3, fill: o.bg || 'well' });
		g.rect(px(a), 3, px(z - a), H - 6, { rx: 3, fill: c, opacity: 0.35 });
		g.rect(px(lo), 3, px(hi + 1 - lo), H - 6, { rx: 3, fill: c });
		// the ends taken a little wider than drawn; a fade's handle only while it has a width (a double-click makes one)
		g.rect(px(lo) - 3, 0, 7, H, { rx: 2, fill: 'white' });
		g.rect(px(hi + 1) - 4, 0, 7, H, { rx: 2, fill: 'white' });
		g.rect(px(lo) - 7, 0, 15, H, { fill: 'white', opacity: 0, cursor: 'ew-resize' }).on = hl;
		g.rect(px(hi + 1) - 8, 0, 15, H, { fill: 'white', opacity: 0, cursor: 'ew-resize' }).on = hu;
		if (names.fadeLower && wl)
			g.rect(px(a) - 2, 0, 5, H, { rx: 2, fill: 'dim', cursor: 'ew-resize' }).on = fl;
		if (names.fadeUpper && wu)
			g.rect(px(z) - 3, 0, 5, H, { rx: 2, fill: 'dim', cursor: 'ew-resize' }).on = fu;
	} });
}

// The keyboard below the editor.  A held mouse button slides from key to key; press(n, on) plays a key from
// elsewhere (the computer keyboard) and lights it.  The key's velocity is how far down it is pressed.  hear(message)
// lights the keys the unit's inputs are playing (a MIDI keyboard, a sequencer), on any channel, without sending them;
// hear(message, true) those its MIDI OUT plays, orange where no one else plays them (its arpeggio, its transpose).
// range(from) moves the keys by octaves to start at `from`, the keys held let go first.
export function keyboard(lo, hi, onNote) {
	const black = (n) => [1, 3, 6, 8, 10].includes(n % 12);
	let ww = 0, pos = {};
	const layout = () => {
		const whites = [];
		for (let n = lo; n <= hi; n++)
			if (!black(n))
				whites.push(n);
		ww = 1 / whites.length;
		pos = {};
		whites.forEach((n, i) => { pos[n] = i * ww; });
	};
	layout();
	const WH = 52, BH = 32;
	const keyAt = (n) => (black(n) ? { x: pos[n - 1] + ww * 0.65, w: ww * 0.7, h: BH } : { x: pos[n], w: ww, h: WH });
	const changed = signal();
	const held = new Map();      // note -> how many hold it (the mouse, a computer key)
	const heard = new Map();     // channel * 128 + note -> how many note-ons the unit heard without their note-off
	const sent = new Map();      // the same of what the unit's MIDI OUT played
	const has = (m, n) => { for (let c = 0; c < 16; c++) if (m.has(c * 128 + n)) return true; return false; };
	// a note off the keys (the computer keyboard an octave further) plays all the same, unlit
	const press = (n, vel) => {
		if (n < 0 || n > 127)
			return;
		const c = held.get(n) || 0;
		if (vel) {
			held.set(n, c + 1);
			changed.emit();
			// a key held already plays again: its note ends first, so the unit hears one note-off for each note-on
			if (c)
				onNote(n, 0);
			onNote(n, vel);
		} else if (c) {
			if (c > 1) {
				held.set(n, c - 1);
				return;
			}
			held.delete(n);
			changed.emit();
			onNote(n, 0);
		}
	};
	const hear = (d, out = false) => {
		const m = out ? sent : heard;
		const kind = d[0] & 0xf0, ch = d[0] & 15;
		if (kind === 0x90 || kind === 0x80) {
			const k = ch * 128 + d[1], c = m.get(k) || 0;
			if (kind === 0x90 && d[2])
				m.set(k, c + 1);
			else if (c > 1)
				m.set(k, c - 1);
			else if (c)
				m.delete(k);
			else
				return;
			changed.emit();
		} else if (kind === 0xb0 && (d[1] === 120 || d[1] === 123)) {
			// All Sound Off, All Notes Off: the channel's keys let go
			let any = false;
			for (const k of [...m.keys()])
				if ((k >> 7) === ch) {
					m.delete(k);
					any = true;
				}
			if (any)
				changed.emit();
		}
	};
	// the key under the pointer, the black keys over the white
	const under = (e) => {
		const fx = e.x / e.w;
		for (const pass of [true, false])
			for (let n = lo; n <= hi; n++) {
				if (black(n) !== pass)
					continue;
				const k = keyAt(n);
				if (fx >= k.x && fx < k.x + k.w && e.y >= 0 && e.y < k.h)
					return n;
			}
		return null;
	};
	const velAt = (n, e) => Math.max(16, Math.min(127, Math.round(127 * e.y / keyAt(n).h)));
	let mouse = null;            // the note the mouse holds
	const up = () => {
		if (mouse == null)
			return;
		press(mouse, 0);
		mouse = null;
	};
	const node = picture({ w: 0, h: 54, fill: true, cls: 'keyboard', watch: watchSignal(changed),
		on: {
			down: (e) => {
				const n = under(e);
				if (n == null || e.button !== 0)
					return false;
				mouse = n;
				press(mouse, velAt(n, e));
				return true;
			},
			move: (e) => {
				if (mouse == null)
					return;
				const n = under(e);
				if (n == null || n === mouse)
					return;
				press(mouse, 0);
				mouse = n;
				press(mouse, velAt(n, e));
			},
			up,
		},
		draw: (g, W) => {
			for (const pass of [false, true])
				for (let n = lo; n <= hi; n++) {
					if (black(n) !== pass)
						continue;
					const k = keyAt(n);
					const x = k.x * W, w = k.x * W + k.w * W;
					g.rect(x + 0.5, -3, w - x - 1, k.h + 2.5, { rx: 3, fill: held.has(n) || has(heard, n) ? 'accent' : has(sent, n) ? 'orange' : pass ? 'key-black' : 'key', stroke: 'key-edge' });
				}
		} });
	const range = (from) => {
		if (from === lo)
			return;
		mouse = null;
		for (const n of [...held.keys()]) {
			held.delete(n);
			onNote(n, 0);
		}
		hi += from - lo;
		lo = from;
		layout();
		changed.emit();
	};
	return { node, press, hear, range };
}

// Beside the keyboard below: the bender, dragged up and down and back in the middle when let go (pitch bend), the
// modulation wheel, where it is left (CC1; the mouse wheel turns it too), and HOLD, the hold pedal down while it is lit
// (CC64), each sent by send(bytes), on channel 1 for send to put where the keyboard plays.
export function wheels(send) {
	const changed = signal(), WH = 54;
	let bend = 0, mod = 0, hold = false;      // bend -1 to 1, mod 0 to 127
	const sendBend = () => {
		const v = Math.max(0, Math.min(16383, Math.round(8192 + bend * 8192)));
		send([0xe0, v & 127, v >> 7]);
	};
	const wheel = (x, label, value, on) => (g) => {
		g.rect(x, 4, 16, WH - 18, { rx: 3, fill: 'well', stroke: 'line2' });
		const y = 4 + (WH - 18 - 6) * (1 - value());
		g.rect(x + 1, y, 14, 6, { rx: 2, fill: 'cap', stroke: 'cap-edge' });
		g.text(x + 8, WH - 3, label, { size: 8, anchor: 'middle', fill: 'dim' });
		g.rect(x, 0, 16, WH, { fill: '#00000000', cursor: 'ns-resize' }).on = on;
	};
	let from = 0;
	const bendOn = {
		down: () => true,
		move: (e) => {
			bend = Math.max(-1, Math.min(1, -e.dy / 18));
			sendBend();
			changed.emit();
		},
		up: () => { bend = 0; sendBend(); changed.emit(); },
	};
	const setMod = (v) => {
		v = Math.max(0, Math.min(127, Math.round(v)));
		if (v !== mod) {
			mod = v;
			send([0xb0, 1, mod]);
			changed.emit();
		}
	};
	const modOn = {
		down: () => { from = mod; return true; },
		move: (e) => setMod(from - e.dy * 127 / 36),
	};
	const node = picture({ w: 84, h: WH, cls: 'wheels', watch: watchSignal(changed),
		on: { wheel: (e) => (e.x * 84 / e.w >= 24 && e.x * 84 / e.w < 44 && wheelStep(e) ? setMod(mod + 8 * wheelStep(e)) : false) },
		draw: (g) => {
			wheel(4, 'BEND', () => (bend + 1) / 2, bendOn)(g);
			wheel(26, 'MOD', () => mod / 127, modOn)(g);
			g.rect(48, 14, 32, 18, { rx: 3, fill: hold ? 'accent' : 'pane2', stroke: 'line2' });
			g.text(64, 27, 'HOLD', { size: 8.5, anchor: 'middle', fill: hold ? 'white' : 'text' });
			g.rect(48, 14, 32, 18, { fill: '#00000000', cursor: 'pointer' }).on = { down: () => {
				hold = !hold;
				send([0xb0, 64, hold ? 127 : 0]);
				changed.emit();
				return true;
			} };
		} });
	return node;
}

// A tone's wave: where it comes from (one list of the groups the machine has: the internal waves, each fitted
// board, the sample memory) and which wave, chosen in the wave browser.  The groups' names come from the maps and
// the host (tables.js); without them the group type, ID and number are edited as numbers.
// idName null: the group is its type alone (the JV-880's), its ID the one group of that type the machine has;
// typeName null: the group is its ID alone (a Studio Canvas's), its type taken as 0
export function waveSource(store, at, typeName, idName, groups, o = {}) {
	if (!typeName)
		return num(store, at, idName, { label: 'Group ID', w: 54 });
	const pt = store.param(at, typeName), pi = idName ? store.param(at, idName) : null;
	if (pt.absent || !groups.length)
		return [auto(store, at, typeName, { label: 'Group' }), pi ? num(store, at, idName, { label: 'Group ID', w: 54 }) : null];
	const mine = (q) => !q || q === pt || q === pi || q.name === typeName || (pi && q.name === idName);
	return live(watchStore(store, at, mine), () => {
		const t = store.get(at, pt), id = pi ? store.get(at, pi) : (groups.find((g) => g.type === t) || { id: 0 }).id;
		const list = [...groups];
		if (!list.some((g) => g.type === t && g.id === id))
			list.push({ type: t, id, label: `${pt.fmt.text(t)}${pi ? ` ${id}` : ''} (not fitted)` });
		// a picker over the groups, a value that is two parameters
		const cur = list.findIndex((g) => g.type === t && g.id === id);
		const source = { bind() {}, get: () => cur, set: (_, q, v) => {
			const g = list[Math.max(0, Math.min(list.length - 1, Math.round(v)))];
			store.set(at, pt, g.type);
			if (pi)
				store.set(at, pi, g.id);
		} };
		return h('div', { class: 'ctl' }, h('label', {}, o.label || 'Group'), { tag: 'ctl', kind: 'dropdown', store: source, at: { base: at.base },
			p: { name: 'The wave group: the internal waves, a fitted board or the sample memory', min: 0, max: list.length - 1, fmt: {} }, o: {}, labels: list.map((g) => g.label) });
	});
}

export function waveField(store, at, typeName, idName, numberName, ctx, o = {}) {
	const p = store.param(at, numberName);
	if (p.absent)
		return null;
	// the XV's wave numbers start with OFF; the JV-1080's raw 0 is wave 1
	const off = p.fmt.text(p.min) === 'OFF' ? 1 : 0;
	const idOf = (t) => (idName ? store.get(at, idName) : (ctx.waveGroups().find((g) => g.type === t) || { id: 1 }).id);
	const typeOf = () => (typeName ? store.get(at, typeName) : 0);
	const open = () => waveBrowser(ctx, { type: typeOf(), id: idOf(typeOf()), number: store.get(at, p) + 1 - off },
		(g, n) => {
			if (g) {
				if (typeName)
					store.set(at, typeName, g.type);
				if (idName)
					store.set(at, idName, g.id);
			}
			store.set(at, p, n - 1 + off);
		}, o.label || 'Wave', off);
	return h('div', { class: 'ctl' }, h('label', {}, o.label || 'Wave'), live(watchStore(store, at), () => {
		const v = store.get(at, p), n = v + 1 - off;
		const names = ctx.waveNames(typeOf(), idOf(typeOf()));
		return h('button', { class: 'wavebtn', title: 'Choose the wave in the wave browser', onclick: open },
			off && v === 0 ? 'OFF' : `${String(n).padStart(4, '0')} ${names && names[n - 1] ? names[n - 1] : ''}`);
	}));
}

// The wave browser: a tab per group the machine has, a filter, the list; a press chooses, and plays a note on the
// keyboard's channel while held (the unit given a moment to take the wave first), a double-click chooses and closes.  Its last tab, filter and place are kept for the next time.
const browse = { filter: '' };
export function waveBrowser(ctx, cur, onPick, title = 'Wave', hasOff = 1) {
	const groups = ctx.waveGroups(), hold = heldNote(ctx.midi);
	// the wave chosen scrolled to as the browser opens, not as one is pressed
	let pressed = false;
	let tab = Math.max(0, groups.findIndex((g) => g.type === cur.type && g.id === cur.id));
	let chosen = groups[tab] && groups[tab].type === cur.type && groups[tab].id === cur.id ? cur.number : -1;
	const go = (mode) => { d.close(); ctx.goto(mode); };
	const build = () => {
		const g = groups[tab];
		const f = browse.filter.trim().toLowerCase();
		const rows = !g ? [] : [...(hasOff ? [[0, 'OFF']] : []), ...g.names.map((n, i) => [i + 1, n])]
			.filter(([k, n]) => !f || n.toLowerCase().includes(f) || String(k) === f);
		return [h('h3', {}, title),
			h('div', { class: 'grid' }, groups.map((x, i) => h('button', { class: i === tab ? 'on' : '', onclick: () => { tab = i; d.update(); } },
				`${x.label} (${x.names.length})`))),
			h('div', { class: 'grid', style: { margin: '8px 0' } },
				h('input', { type: 'text', placeholder: 'Filter: part of a name, or a number', value: browse.filter, spellcheck: 'false', autofocus: true,
					oninput: (e) => { browse.filter = e.value; d.update(); } })),
			h('div', { class: 'wavelist' }, rows.map(([k, n]) => {
				const sel = g.type === cur.type && g.id === cur.id && k === chosen;
				return h('div', { class: 'it' + (sel ? ' sel' : ''), key: `${g.type}:${g.id}:${k}`, reveal: sel && !pressed,
					...holdHandlers(() => { pressed = true; cur = { type: g.type, id: g.id }; chosen = k; onPick(g, k); hold.press(() => channel(ctx), previewNote('tone'), PREVIEW_MS); d.update(); }, hold.release),
					ondblclick: () => d.close() }, h('span', { class: 'n' }, k ? String(k).padStart(4, '0') : ''), h('span', {}, n));
			})),
			h('div', { class: 'grid', style: { marginTop: '10px' } }, previewPick('tone'),
				h('button', { onclick: () => go('MACHINE') }, 'Wave expansion…'),
				h('button', { onclick: () => go('MACHINE') }, 'Sample memory…'),
				h('span', { style: { flex: 1 } }), h('button', { class: 'on', onclick: () => d.close() }, 'Close'))];
	};
	const d = view.dialog(build, { cls: 'wide', onClose: () => hold.stop() });
}

// A three-way switch (OFF, ON, REVERSE): one click a step, as a tone's switch for a matrix control
export function tri(store, at, name, o = {}) {
	const p = store.param(at, name);
	if (p.absent)
		return null;
	return h('div', { class: 'ctl center' }, labelOf(name, o), ctl('tri', store, at, p, o, {
		marks: o.marks || ['OFF', 'ON', 'REV'], title: `${o.title || p.name}: OFF, ON, REVERSE` }));
}

// An effect parameter of the type in use: the block's "Parameter n" (a value 32768 above the type's own), with
// the type's name for it, its range and how it reads, as the effect tables give them (maps/fx_<model>.json): its texts,
// a list of them to choose from where they name choices, its middle where it has one.
export function fxParam(store, at, blockName, def, Z = 32768) {
	const bp = store.param(at, blockName);
	const text = (raw) => {
		const t = def.values && def.values[raw - Z - def.min];
		return t != null ? t : String(raw - Z);
	};
	const n = def.max - def.min + 1;
	const labels = def.list && n <= 64 ? Array.from({ length: n }, (_, i) => text(def.min + i + Z)) : null;
	return { ...bp, name: def.name, min: def.min + Z, max: def.max + Z, fallback: def.init != null ? def.init + Z : null,
		fmt: { text, labels, center: def.center != null ? def.center + Z : undefined, count: n, zero: Z } };
}

// the control an effect parameter takes: a list to choose from, a knob for a wide range, else a value box
export function fxControl(store, at, p, label) {
	return p.fmt.labels ? auto(store, at, p, { label }) : p.max - p.min >= 20 ? knob(store, at, p, { label }) : num(store, at, p, { label, w: 56 });
}

// the note a list's wave or sound is heard by, a moment after it is chosen: a list's kind its own choice, kept for
// the viewer (a tone's C, a drum set's drum, a drum note's source the note itself), or none
export const PREVIEW_MS = 120;
const PREVIEWS = {
	tone: { notes: [null, 36, 48, 60, 72, 84], rest: 60, label: (n) => noteName(n) },
	drum: { notes: [null, 36, 38, 42, 46, 49], rest: 38, label: (n) => `${{ 36: 'Kick', 38: 'Snare', 42: 'Closed HH', 46: 'Open HH', 49: 'Crash' }[n]} (${noteName(n)})` },
	note: { notes: [null, 'note'], rest: 'note', label: () => 'The note' },
};
export function previewNote(kind) {
	const P = PREVIEWS[kind], v = platform.storage.get(`xv-editor-preview-${kind}`);
	if (v === 'off')
		return null;
	return P.notes.find((n) => n != null && String(n) === v) ?? P.rest;
}
// the list's choice of it, facing its Close: a list of notes, or (a drum note's source, which plays the note itself)
// a switch
export function previewPick(kind) {
	const P = PREVIEWS[kind], key = `xv-editor-preview-${kind}`;
	const keep = (n) => platform.storage.set(key, n == null ? 'off' : String(n));
	if (P.notes.length === 2) {
		const changed = signal();
		return live(watchSignal(changed), () => h('div', { class: 'toggle' + (previewNote(kind) != null ? ' on' : ''),
			title: 'Hear a pressed sound while the button is held',
			onclick: () => { keep(previewNote(kind) != null ? null : P.notes[1]); changed.emit(); } }, h('div', { class: 'sw' }), h('span', {}, 'Preview')));
	}
	const cur = previewNote(kind);
	return h('div', { class: 'grid', style: { alignItems: 'center' } }, h('span', { class: 'hint' }, 'Preview'), h('select', {
		title: 'The note a pressed sound is heard by while the button is held', onchange: (e) => keep(P.notes[+e.value]) },
	P.notes.map((n, i) => h('option', { value: i, selected: n === cur }, n == null ? 'Off' : P.label(n)))));
}

// A list's sound heard while its row is held: press() chooses (the caller) and, once the unit has had `delay` ms to
// take the sound, starts the note on the channel ch() gives (its port above its four bits) where the button is still
// down; release() ends it, and a press let go before then plays nothing.  stop() ends it however (a list closing).
export function heldNote(midi) {
	let sounding = null, pending = null;
	const stop = () => {
		platform.cancel(pending);
		pending = null;
		if (sounding)
			midi.note(sounding.ch, sounding.key, 0);
		sounding = null;
	};
	return {
		press(ch, key, delay) {
			stop();
			if (key == null)
				return;
			pending = platform.timer(() => {
				pending = null;
				const c = ch();
				if (c == null)
					return;
				midi.note(c, key, 100);
				sounding = { ch: c, key };
			}, delay);
		},
		release: stop,
		stop,
	};
}
// the pointer handlers that hold a row's note: a left press `press`, its release (or the pointer leaving) `release`
export const holdHandlers = (press, release) => ({
	onpointerdown: (e) => { if (e.button === 0) press(e); },
	onpointerup: release, onpointerleave: release, onpointercancel: release,
});
