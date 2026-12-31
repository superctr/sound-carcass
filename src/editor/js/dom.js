// The browser's renderer: the widget tree (ui.js) as HTML elements, pictures as SVG, the column grid measured
// once a page is laid out.  A live part is built again when what it watches changes and drawn over its old
// elements in place, so what has the pointer or the keys keeps them.

import { install, view } from './view.js';
import { takeKeys, dropKeys, keysFinder, valueDrag, parseValue } from './ui.js';
import { record } from './draw.js';
import { color, styled, fonts, metrics, css } from './theme.js';

const SVGNS = 'http://www.w3.org/2000/svg';

// what has to wait until an element is in the page: scrolling to it, focusing it
let after = [];
const later = (fn) => after.push(fn);
function settle() {
	const fns = after;
	after = [];
	for (const fn of fns)
		fn();
	snapAll();
}

// The pictures kept on whole pixels (o.snap): each drawn shifted by what its place has past a whole pixel (its
// viewBox's origin), looked at as a page settles and a few times a second, as a part beside one may move it
const snapped = new Set();
function snapAll() {
	for (const s of snapped) {
		if (!s.isConnected) {
			if (s.__shown)
				snapped.delete(s);
			continue;
		}
		s.__shown = true;
		const r = s.getBoundingClientRect();
		const vb = `${+(r.left - Math.round(r.left)).toFixed(3)} ${+(r.top - Math.round(r.top)).toFixed(3)} ${s.__n.w} ${s.__n.h}`;
		if (s.getAttribute('viewBox') !== vb)
			s.setAttribute('viewBox', vb);
	}
}
setInterval(snapAll, 250);

// ------------------------------------------------------------------ plain elements

// a handler's event: the keys held, the field's value, the list's index, the pointer's buttons and place, a drag's
// dataTransfer
const wrap = (ev) => ({
	shiftKey: ev.shiftKey, ctrlKey: ev.ctrlKey, metaKey: ev.metaKey, altKey: ev.altKey,
	value: ev.target && ev.target.value, index: ev.target && ev.target.selectedIndex,
	button: ev.button, buttons: ev.buttons, clientX: ev.clientX, clientY: ev.clientY, dataTransfer: ev.dataTransfer,
	deltaX: ev.deltaX, deltaY: ev.deltaY,
	// the element whose handler this is, where it is on the page (asked while the handler runs)
	get box() { const t = ev.currentTarget; return t && t.getBoundingClientRect ? t.getBoundingClientRect() : null; },
	stopPropagation: () => ev.stopPropagation(), preventDefault: () => ev.preventDefault(),
});

const NOT_ATTRS = new Set(['key', 'reveal', 'scrollto', 'autofocus', 'style', 'value', 'selected', 'disabled', 'checked']);
function attrs(e, was, now) {
	for (const k of new Set([...Object.keys(was), ...Object.keys(now)])) {
		const v = now[k];
		if (k === 'onbox') {
			if (v && !e.__box)
				watchBox(e);
			continue;
		}
		if (k.startsWith('on')) {
			const type = k.slice(2);
			if (v && !(e.__on || (e.__on = new Set())).has(type)) {
				e.__on.add(type);
				e.addEventListener(type, (ev) => { const f = e.__n.attrs[k]; if (f) f(wrap(ev)); });
			}
			continue;
		}
		if (k === 'style') {
			const s = v || {}, o = was.style || {};
			for (const p of Object.keys(o))
				if (!(p in s))
					e.style[p] = '';
			Object.assign(e.style, s);
			continue;
		}
		if (k === 'value') {
			if (e.tagName === 'OPTION')
				e.setAttribute('value', v ?? '');
			else if (e.value !== String(v ?? ''))
				e.value = v ?? '';
			continue;
		}
		if (k === 'selected' || k === 'disabled' || k === 'checked') {
			e[k] = !!v;
			if (v)
				e.setAttribute(k, '');
			else
				e.removeAttribute(k);
			continue;
		}
		if (k === 'reveal') {
			if (v && !was.reveal)
				later(() => requestAnimationFrame(() => reveal(e, v === 'x')));
			continue;
		}
		// a region that scrolls, put where it was when it is first made
		if (k === 'scrollto') {
			if (v && was.scrollto == null)
				later(() => { if (typeof v === 'object') { e.scrollTop = v.top || 0; e.scrollLeft = v.left || 0; } else e.scrollTop = v; });
			continue;
		}
		if (NOT_ATTRS.has(k))
			continue;
		if (v == null || v === false)
			e.removeAttribute(k);
		else if (was[k] !== v || !e.hasAttribute(k))
			e.setAttribute(k, v === true ? '' : v);
	}
}

// an element's box told to its onbox handler ({ width, height, top }: its content's size and how far it is scrolled)
// whenever it changes; the native window fires no scroll events, so the scroll is looked at a few times a second too
function watchBox(e) {
	e.__box = true;
	let last = '', shown = false;
	const tell = () => {
		if (!e.isConnected)
			return;
		shown = true;
		const f = e.__n && e.__n.attrs.onbox;
		const b = { width: e.clientWidth, height: e.clientHeight, top: e.scrollTop, left: e.scrollLeft };
		const now = `${b.width} ${b.height} ${b.top} ${b.left}`;
		if (f && now !== last) {
			last = now;
			f(b);
		}
	};
	new ResizeObserver(tell).observe(e);
	e.addEventListener('scroll', tell);
	let tries = 0;
	const look = () => {
		if (!e.isConnected && (shown || ++tries > 50))
			return;
		tell();
		setTimeout(look, 120);
	};
	setTimeout(look, 0);
}

// an element centred in the region that scrolls about it, the nearest alone (one taller than the region from its
// top): scrollIntoView would move every region around it too, the page with a list inside it.  across: the region
// that scrolls from side to side (a strip of the mixer's)
function reveal(e, across = false) {
	for (let p = e.parentElement; p; p = p.parentElement) {
		const s = getComputedStyle(p), o = across ? s.overflowX : s.overflowY;
		if ((o === 'auto' || o === 'scroll') && (across ? p.scrollWidth > p.clientWidth : p.scrollHeight > p.clientHeight)) {
			const r = e.getBoundingClientRect(), q = p.getBoundingClientRect();
			if (across)
				p.scrollLeft += (r.left + r.right) / 2 - (q.left + q.right) / 2;
			else
				p.scrollTop += r.bottom - r.top > q.bottom - q.top ? r.top - q.top : (r.top + r.bottom) / 2 - (q.top + q.bottom) / 2;
			return;
		}
	}
}

export function create(n) {
	if (typeof n !== 'object')
		return document.createTextNode(String(n));
	if (n.tag === 'ctl')
		return control(n);
	if (n.tag === 'picture')
		return pictureOf(n);
	if (n.tag === 'live')
		return liveOf(n);
	const e = document.createElement(n.tag);
	e.__n = n;
	attrs(e, {}, n.attrs);
	for (const k of n.kids)
		e.append(create(k));
	if (n.attrs.autofocus)
		later(() => e.focus());
	return e;
}

// whether b can be drawn over a's element
function same(a, b) {
	if (typeof a !== 'object' || typeof b !== 'object')
		return typeof a !== 'object' && typeof b !== 'object';
	if (a.tag !== b.tag)
		return false;
	if (a.tag === 'ctl')
		return a.kind === b.kind && a.store === b.store && a.at.base === b.at.base && (a.p || {}).name === (b.p || {}).name;
	// an element keyed anew is another (an effect's bands for another type: what they were measured as goes with them)
	if (a.attrs && b.attrs && a.attrs.key !== b.attrs.key)
		return false;
	return a.tag !== 'picture' && a.tag !== 'live';
}

// b drawn over the element a was drawn as: the element kept where it can be, else a new one in its place
function patch(e, a, b) {
	if (!same(a, b)) {
		const f = create(b);
		e.replaceWith(f);
		return f;
	}
	if (typeof b !== 'object') {
		if (e.nodeValue !== String(b))
			e.nodeValue = String(b);
		return e;
	}
	// a control is kept as it is, bound to its value; only whether a list can be used follows the tree
	if (b.tag === 'ctl') {
		if (b.kind === 'dropdown')
			e.classList.toggle('disabled', !!(b.o && b.o.disabled));
		e.__n = b;
		return e;
	}
	attrs(e, a.attrs, b.attrs);
	e.__n = b;
	patchKids(e, a.kids, b.kids);
	return e;
}

function patchKids(e, was, now) {
	const els = [...e.childNodes];
	const keyed = now.length && now.every((k) => typeof k === 'object' && k.attrs && k.attrs.key != null);
	if (keyed) {
		const old = new Map();
		was.forEach((k, i) => { if (typeof k === 'object' && k.attrs && k.attrs.key != null) old.set(k.attrs.key, [els[i], k]); });
		const out = now.map((k) => {
			const o = old.get(k.attrs.key);
			if (o) {
				old.delete(k.attrs.key);
				return patch(o[0], o[1], k);
			}
			return create(k);
		});
		for (const [el] of old.values())
			el.remove();
		out.forEach((x, i) => { if (e.childNodes[i] !== x) e.insertBefore(x, e.childNodes[i] || null); });
		while (e.childNodes.length > out.length)
			e.lastChild.remove();
		return;
	}
	now.forEach((k, i) => {
		if (i < was.length)
			patch(els[i], was[i], k);
		else
			e.append(create(k));
	});
	for (let i = now.length; i < was.length; i++)
		els[i].remove();
}

// a part built again whenever what it watches changes (n.lazy: once a frame at most); a watch that hands back
// how to stop is stopped once the part has left the page
function liveOf(n) {
	let cur = n.build();
	let el = create(cur);
	const stops = [];
	let queued = false;
	const draw = () => {
		const next = n.build();
		el = patch(el, cur, next);
		cur = next;
		settle();
	};
	const again = () => {
		if (!el.isConnected) {
			for (const s of stops.splice(0))
				s();
			return;
		}
		if (!n.lazy)
			return draw();
		if (queued)
			return;
		queued = true;
		requestAnimationFrame(() => { queued = false; if (el.isConnected) draw(); });
	};
	for (const w of n.watch) {
		const s = w(again);
		if (typeof s === 'function')
			stops.push(s);
	}
	keepWatching(() => el, stops);
	return el;
}

// The subscriptions of the parts drawn again on a signal (live parts, pictures), each let go once its element has
// been on the page and left it: when the next page is drawn, or within a few seconds.  Otherwise a part watching a
// signal that seldom fires (a level meter's, in silence) keeps the page it was on until the signal does.
const watching = new Set();
function keepWatching(el, stops) {
	if (!stops.length)
		return;
	const w = { el, stops, shown: false };
	watching.add(w);
	later(() => { if (el().isConnected) w.shown = true; });
}
function sweep() {
	for (const w of watching)
		if (w.el().isConnected)
			w.shown = true;
		else if (w.shown) {
			watching.delete(w);
			for (const s of w.stops.splice(0))
				s();
		}
}
setInterval(sweep, 2000);

// ------------------------------------------------------------------ pictures

// an item's style as SVG's attributes
function paint(el, s) {
	s = styled(s);
	const set = (k, v) => { if (v != null && v !== '') el.setAttribute(k, v); };
	set('fill', s.fill != null ? color(s.fill) : el.tagName === 'text' ? null : 'none');
	set('stroke', s.stroke != null ? color(s.stroke) : null);
	set('stroke-width', s.width);
	set('stroke-dasharray', s.dash);
	set('stroke-linecap', s.cap);
	set('stroke-linejoin', s.join);
	set('opacity', s.opacity);
	set('rx', s.rx);
	set('font-size', s.size);
	set('font-weight', s.weight);
	set('text-anchor', s.anchor);
	if (s.font)
		el.setAttribute('font-family', fonts[s.font] || s.font);
	if (s.role)
		el.setAttribute('class', s.role);
	if (s.cursor)
		el.style.cursor = s.cursor;
}

function itemOf(it) {
	const make = (tag, a) => {
		const el = document.createElementNS(SVGNS, tag);
		for (const [k, v] of Object.entries(a))
			el.setAttribute(k, v);
		return el;
	};
	let el;
	switch (it.type) {
	case 'path': el = make('path', { d: it.d }); break;
	case 'line': el = make('line', { x1: it.x1, y1: it.y1, x2: it.x2, y2: it.y2 }); break;
	case 'rect': el = make('rect', { x: it.x, y: it.y, width: Math.max(0, it.w), height: Math.max(0, it.h) }); break;
	case 'circle': el = make('circle', { cx: it.cx, cy: it.cy, r: it.r }); break;
	case 'text':
		el = make('text', { x: it.x, y: it.y });
		el.textContent = it.text;
		if (it.style && it.style.rotate)
			el.setAttribute('transform', `rotate(${it.style.rotate} ${it.x} ${it.y})`);
		break;
	default: return null;
	}
	paint(el, it.style);
	el.__item = it;
	return el;
}

// a picture of pixels (n.raster: the glass), its images drawn into a canvas of the view's size
function rasterOf(n) {
	const cv = document.createElement('canvas');
	[cv.width, cv.height] = n.view || [n.w, n.h];
	Object.assign(cv.style, { width: `${n.w}px`, height: `${n.h}px` });
	if (n.cls)
		cv.className = n.cls;
	const g = cv.getContext('2d');
	const draw = () => {
		for (const it of record(n.draw, cv.width, cv.height)) {
			if (it.type !== 'image')
				continue;
			const { width, height, bgra, rgba } = it.img, img = g.createImageData(width, height);
			if (rgba)
				img.data.set(rgba);
			else
				for (let i = 0; i < width * height; i++) {
					img.data[4 * i] = bgra[4 * i + 2];
					img.data[4 * i + 1] = bgra[4 * i + 1];
					img.data[4 * i + 2] = bgra[4 * i];
					img.data[4 * i + 3] = 255;
				}
			g.putImageData(img, it.x, it.y);
		}
	};
	if (n.on)
		pointer(cv, () => null, n.on, () => n.w, () => n.h);
	watchWhileShown(cv, n.watch, draw);
	draw();
	return cv;
}

// what a picture watches, followed while it is on the page: the first change after it has left stops the watching
function watchWhileShown(el, watch, draw) {
	const stops = [];
	const again = () => {
		if (el.isConnected)
			return draw();
		for (const s of stops.splice(0))
			if (typeof s === 'function')
				s();
	};
	for (const w of watch) {
		const s = w(again);
		if (typeof s === 'function')
			stops.push(s);
	}
	keepWatching(() => el, stops);
}

function pictureOf(n) {
	if (n.raster)
		return rasterOf(n);
	const svg = document.createElementNS(SVGNS, 'svg');
	svg.__n = n;
	let W = n.w || 0, H = n.h;
	if (n.w)
		svg.setAttribute('width', n.w);
	svg.setAttribute('height', H);
	if (n.fillH)
		Object.assign(svg.style, { flex: '1 1 0', minHeight: `${n.h}px` });
	if (n.view)
		svg.setAttribute('viewBox', `0 0 ${n.view[0]} ${n.view[1]}`);
	if (n.cls)
		svg.setAttribute('class', n.cls);
	if (n.title)
		svg.setAttribute('title', n.title);
	if (n.fill && n.w)
		svg.style.minWidth = `${n.w}px`;
	if (n.snap && n.w && n.h && !n.view) {
		snapped.add(svg);
		later(snapAll);
	}
	const draw = () => svg.replaceChildren(...record(n.draw, n.view ? n.view[0] : W, n.view ? n.view[1] : H).map(itemOf).filter(Boolean));
	let queued = false;
	const again = () => {
		if (!n.lazy)
			return draw();
		if (queued)
			return;
		queued = true;
		requestAnimationFrame(() => { queued = false; if (svg.isConnected) draw(); });
	};
	watchWhileShown(svg, n.watch, again);
	draw();
	if (n.fill || n.fillH)
		new ResizeObserver(() => {
			const w = n.fill ? svg.clientWidth : W, hh = n.fillH ? svg.clientHeight : H;
			if (w && hh && (w !== W || hh !== H)) {
				W = w;
				H = hh;
				draw();
			}
		}).observe(svg);
	// the pointer: the item pressed takes the moves and the release, else the picture's own handlers do
	pointer(svg, (ev) => (ev.target.__item && ev.target.__item.on) || null, n.on, () => W, () => H);
	if (n.on && n.on.keys) {
		const k = n.on.keys();
		keyed(svg, k.store, k.at, k.p);
	}
	return svg;
}

// An element's pointer handlers ({down, move, up, click, wheel}): those of what was pressed (item(ev), which keeps
// the press from the element's own) or the element's own.  A handler's event: the pointer in the element, how far it
// has moved since the press, the button, the keys held, the wheel, and take(store, at, p), which hands the arrow keys
// to that parameter.  A down that answers false takes no moves; a wheel that answers false is left to what scrolls
// around the element.  e.keys(fn) gives the keyboard's keys to fn(key) (answering whether it took one) until another
// control takes them.
// the drags held (a press a picture took), and what waits for the last to end
let held = 0, afterHeld = [];
function release() {
	held = Math.max(0, held - 1);
	if (held)
		return;
	const fs = afterHeld;
	afterHeld = [];
	fs.forEach((f) => f());
}
function pointer(el, item, own, width = () => 0, height = () => 0) {
	let active = null;
	const at = (ev) => {
		const r = el.getBoundingClientRect();
		const x = ev.clientX - r.left, y = ev.clientY - r.top;
		return { x, y, w: width() || r.width, h: height() || r.height, dx: active ? x - active.x : 0, dy: active ? y - active.y : 0,
			button: ev.button, buttons: ev.buttons, clientX: ev.clientX, clientY: ev.clientY, shiftKey: ev.shiftKey, ctrlKey: ev.ctrlKey, metaKey: ev.metaKey, altKey: ev.altKey, deltaX: ev.deltaX, deltaY: ev.deltaY,
			box: r,
			take: (store, at_, p) => takeKeys(tokenFor(el, store, at_, p)),
			keys: (fn) => takeKeys({ key: fn, alive: () => el.isConnected, mark: (on) => el.classList.toggle('keys', on) }) };
	};
	el.addEventListener('pointerdown', (ev) => {
		const it = item(ev), on = it || own;
		if (!on || !on.down)
			return;
		const e = at(ev);
		if (on.down(e) === false)
			return;
		if (!active)
			held++;
		active = { on, x: e.x, y: e.y };
		try { el.setPointerCapture(ev.pointerId); } catch { /* still drags */ }
		if (it)
			ev.stopPropagation();
		ev.preventDefault();
	});
	el.addEventListener('pointermove', (ev) => { if (active && active.on.move) active.on.move(at(ev)); });
	const up = (ev) => {
		const a = active;
		active = null;
		if (a && a.on.up)
			a.on.up(at(ev));
		if (a)
			release();
	};
	el.addEventListener('pointerup', up);
	el.addEventListener('pointercancel', up);
	el.addEventListener('click', (ev) => { const on = item(ev) || own; if (on && on.click) on.click(at(ev)); });
	el.addEventListener('dblclick', (ev) => { const it = item(ev), on = it && it.dblclick ? it : own; if (on && on.dblclick) on.dblclick(at(ev)); });
	if (own && own.wheel)
		el.addEventListener('wheel', (ev) => { if (own.wheel(at(ev)) !== false) ev.preventDefault(); }, { passive: false });
}

// ------------------------------------------------------------------ controls

// A control that can have the arrow keys: its parameter and, for a picker, its step through its own list, kept on
// its element so that a control drawn in its place takes the keys on (keysFinder): the same store, leaf and parameter,
// and the same run of enclosing elements (a type on a card, not the same type in a panel's head)
const keyable = new Set();
function keyed(e, store, at, p, step = null) {
	e.__keys = { store, at, p, step };
	keyable.add(e);
}
const sameAt = (a, b) => a === b || (!!a && !!b && a.base === b.base && a.id === b.id);
const sameP = (a, b) => a === b || (!!a && !!b && typeof a === 'object' && typeof b === 'object' && (a.id ?? a.name) === (b.id ?? b.name) && a.offset === b.offset);
function placeOf(el) {
	const out = [];
	for (let e = el.parentElement; e && e !== document.body; e = e.parentElement)
		out.push(typeof e.className === 'string' && e.className ? e.className.split(' ')[0] : e.tagName);
	return out.join('<');
}
function tokenFor(el, store, at, p) {
	const k = el.__keys && sameP(el.__keys.p, p) ? el.__keys : null;
	return { store, at, p, step: k ? k.step : null, place: el.isConnected ? placeOf(el) : null,
		alive: () => el.isConnected, mark: (on) => el.classList.toggle('keys', on) };
}
keysFinder((t) => {
	let first = null;
	for (const e of keyable) {
		if (!e.isConnected) {
			keyable.delete(e);
			continue;
		}
		const k = e.__keys;
		if (k.store !== t.store || !sameAt(k.at, t.at) || !sameP(k.p, t.p))
			continue;
		const tok = tokenFor(e, k.store, k.at, k.p);
		if (tok.place === t.place)
			return tok;
		first = first || tok;
	}
	return first;
});

// a value typed in place: an input over the element, Enter or leaving it sets, Escape leaves it as it was
function typeIn(el, store, at, p) {
	if (el.querySelector('input'))
		return;
	const i = Object.assign(document.createElement('input'), { type: 'text', className: 'typein', value: p.fmt.text(store.get(at, p)), spellcheck: false });
	let done = false;
	const end = (ok) => {
		if (done)
			return;
		done = true;
		const v = ok ? parseValue(p, i.value) : null;
		i.remove();
		el.classList.remove('typing');
		if (v != null)
			store.set(at, p, v);
	};
	i.addEventListener('keydown', (e) => {
		e.stopPropagation();
		if (e.key === 'Enter') end(true);
		else if (e.key === 'Escape') end(false);
	});
	i.addEventListener('blur', () => end(true));
	i.addEventListener('pointerdown', (e) => e.stopPropagation());
	// the value stays under the input, hidden, so the box keeps its size
	el.classList.add('typing');
	el.append(i);
	i.focus();
	i.select();
}

const el = (tag, cls, a = {}) => {
	const e = document.createElement(tag);
	if (cls)
		e.className = cls;
	Object.assign(e, a);
	return e;
};

function control(n) {
	const { store, at, p, o = {} } = n;
	let e;
	switch (n.kind) {
	case 'value': {
		e = el('div', o.cls);
		if (o.title)
			e.title = o.title;
		if (o.w)
			e.style.minWidth = `${o.w}px`;
		const upd = () => { if (!e.querySelector('input')) e.textContent = p.fmt.text(store.get(at, p)); };
		store.bind(at, upd);
		upd();
		if (o.cls === 'val') {
			if (o.step)
				keyed(e, store, at, p, (d) => store.set(at, p, store.get(at, p) + d * o.step));
			// (o.nowheel: the wheel over it scrolls what holds it)
			pointer(e, () => null, { ...valueDrag(store, at, p, 4, o.step), ...(o.nowheel ? { wheel: () => false } : {}) });
			e.addEventListener('dblclick', () => typeIn(e, store, at, p));
		} else
			e.addEventListener('click', () => typeIn(e, store, at, p));
		break;
	}
	case 'dropdown': {
		// a picker: the value's text and ▾ in a box that takes no focus; the wheel or a drag steps through the values,
		// a click lists them over the page (the longest text, hidden, keeps the box's width whatever is chosen)
		e = el('div', 'val pick', { title: p.name });
		const text = el('span', 'pv'), longest = n.labels.reduce((a, l) => (String(l).length > a.length ? String(l) : a), '');
		const box = el('span', 'pw');
		box.append(text, el('span', 'sizer', { textContent: longest }));
		e.append(box, el('span', 'dd', { textContent: '▾' }));
		if (o.w)
			e.style.width = `${o.w}px`;
		e.classList.toggle('disabled', !!o.disabled);
		// the list's values, where it leaves some out; else each from the least on
		const vals = n.values;
		const index = () => (vals ? vals.indexOf(store.get(at, p)) : store.get(at, p) - p.min);
		const pick = (k) => { if (k >= 0 && k < n.labels.length) store.set(at, p, vals ? vals[k] : p.min + k); };
		// a step from the value: within the list to its neighbour, stopping at the ends; from a value the list does not
		// offer, to the value the format says it was before (p.fmt.backFrom), else from just past the end it lies beyond
		const last = n.labels.length - 1;
		const backTo = () => {
			const v = store.get(at, p), back = p.fmt.backFrom ? p.fmt.backFrom(store, at, v) : null;
			const j = back == null ? -1 : vals ? vals.indexOf(back) : back - p.min;
			return j >= 0 && j <= last ? j : null;
		};
		// (where a drag starts: the value's place, the one it was before, or just past the end it lies beyond)
		const start = () => { const k = index(); return k >= 0 && k <= last ? k : backTo() ?? (store.get(at, p) > p.max ? last + 1 : -1); };
		const step = (d) => {
			const k = index();
			if (k >= 0 && k <= last)
				return pick(Math.max(0, Math.min(last, k + d)));
			const j = backTo();
			if (j != null)
				return pick(j);
			const t = start() + d;
			if (t >= 0 && t <= last)
				pick(t);
		};
		keyed(e, store, at, p, (d) => step(d));
		// a value outside the range (an effect's left from the type before, which the unit keeps) shows as its number
		const upd = () => {
			const k = index();
			text.textContent = k >= 0 && k < n.labels.length ? n.labels[k] : `(${store.get(at, p) - (p.fmt.zero || 0)})`;
			// (o.dim(value, text): the value it is left at, dimmed so that what is set stands out)
			if (o.dim)
				e.classList.toggle('dflt', !!o.dim(store.get(at, p), text.textContent));
		};
		store.bind(at, upd);
		upd();
		const off = () => e.classList.contains('disabled');
		let k0 = null, moved = false;
		pointer(e, () => null, {
			down: (ev) => {
				if (ev.button !== 0 || off())
					return false;
				ev.take(store, at, p);
				if (ev.ctrlKey || ev.metaKey) {
					store.set(at, p, p.fmt.center != null ? p.fmt.center : p.min);
					return false;
				}
				k0 = start();
				moved = false;
				return true;
			},
			move: (ev) => {
				const d = Math.round(-ev.dy / 8);
				if (k0 == null || (!moved && !d))
					return;
				moved = true;
				const t = k0 + d;
				if (k0 >= 0 && k0 <= last)
					pick(Math.max(0, Math.min(last, t)));
				else if (t >= 0 && t <= last)
					pick(t);
			},
			// a press let go where it was made opens the list (the release, not a click: a captured press may send none)
			up: (ev) => {
				const held = k0 != null;
				k0 = null;
				if (!held || moved || off())
					return;
				// (a list of its own, a browser, in place of the one dropped here)
				if (o.open) {
					o.open(ev.box);
					return;
				}
				const cur = index();
				let d = null;
				d = browser.drop(ev.box, () => n.labels.map((l, i) => ({ tag: 'div', attrs: { class: `crow${i === cur ? ' sel' : ''}`, reveal: i === cur,
					onclick: () => { pick(i); d.close(); } }, kids: [{ tag: 'span', attrs: { class: 'name' }, kids: [l] }] })),
				{ onClose: () => e.classList.remove('open') });
				e.classList.add('open');
			},
			wheel: (ev) => {
				const dy = Math.abs(ev.deltaY || 0);
				if (o.nowheel || off() || !dy || Math.abs(ev.deltaX || 0) >= dy)
					return false;
				step(ev.deltaY < 0 ? -1 : 1);
			},
		});
		break;
	}
	case 'slider': {
		// a value as a bar in its box (a part's level, pan and sends): dragged sideways, double-clicked to type; one
		// about a middle fills from the middle, and is dimmed at it (as one at o.def is); o.rnd(value) the value that is no place on it (a random pan), striped
		const mid = p.fmt.center != null ? (p.fmt.center - p.min) / Math.max(1, p.max - p.min) : null;
		if (o.upright) {
			// the same standing (an envelope's time or level): its figures over it, o.tag its short name under it, dragged up
			// and down; o.ondown() as it is pressed
			e = el('div', 'fdr', { title: o.title || p.name });
			const text = el('span'), box = el('div', mid != null ? 'fv bi' : 'fv'), fill = el('i');
			box.append(fill);
			if (mid != null) {
				const mark = el('b');
				mark.style.top = `${(1 - mid) * 100}%`;
				box.append(mark);
			}
			e.append(text, box);
			if (o.tag)
				e.append(el('label', '', { textContent: o.tag }));
			const upd = () => {
				if (e.querySelector('input'))
					return;
				const v = store.get(at, p), f = (v - p.min) / Math.max(1, p.max - p.min), a = Math.min(f, mid ?? 0), z = Math.max(f, mid ?? 0);
				e.classList.toggle('dflt', mid != null && v === p.fmt.center);
				fill.style.bottom = `${a * 100}%`;
				fill.style.height = `${(z - a) * 100}%`;
				text.textContent = p.fmt.text(v);
			};
			store.bind(at, upd);
			upd();
			let v0 = null;
			pointer(e, () => null, {
				down: (ev) => {
					if (ev.button !== 0)
						return false;
					ev.take(store, at, p);
					if (o.ondown)
						o.ondown();
					if (ev.ctrlKey || ev.metaKey) {
						store.set(at, p, p.fmt.center != null ? p.fmt.center : p.min);
						return false;
					}
					v0 = store.get(at, p);
					return true;
				},
				move: (ev) => { if (v0 != null) store.set(at, p, v0 - ev.dy / (ev.shiftKey ? 8 : Math.max(0.5, 50 / Math.max(1, p.max - p.min)))); },
				up: () => { v0 = null; },
				wheel: (ev) => {
					const dy = Math.abs(ev.deltaY || 0);
					if (o.nowheel || !dy || Math.abs(ev.deltaX || 0) >= dy)
						return false;
					store.set(at, p, store.get(at, p) + (ev.deltaY < 0 ? 1 : -1));
				},
			});
			e.addEventListener('dblclick', () => typeIn(text, store, at, p));
			break;
		}
		e = el('div', 'lv', { title: o.title || p.name });
		const fill = el('i'), text = el('span');
		e.append(fill);
		if (mid != null) {
			e.classList.add('bi');
			const mark = el('b');
			mark.style.left = `${mid * 100}%`;
			e.append(mark);
		}
		e.append(text);
		const upd = () => {
			if (e.querySelector('input'))
				return;
			const v = store.get(at, p), f = (v - p.min) / Math.max(1, p.max - p.min), rnd = !!(o.rnd && o.rnd(v));
			const a = Math.min(f, mid ?? 0), z = Math.max(f, mid ?? 0);
			e.classList.toggle('rnd', rnd);
			// (dimmed at the value it is left at: a middle's middle, or o.def)
			e.classList.toggle('dflt', !rnd && (o.def != null ? v === o.def : p.fmt.center != null && v === p.fmt.center));
			fill.style.display = rnd ? 'none' : '';
			fill.style.left = `${a * 100}%`;
			fill.style.width = `${(z - a) * 100}%`;
			text.textContent = o.text ? o.text(v) : p.fmt.text(v);
		};
		store.bind(at, upd);
		upd();
		let v0 = null;
		pointer(e, () => null, {
			down: (ev) => {
				if (ev.button !== 0)
					return false;
				ev.take(store, at, p);
				if (ev.ctrlKey || ev.metaKey) {
					store.set(at, p, p.fmt.center != null ? p.fmt.center : p.min);
					return false;
				}
				v0 = store.get(at, p);
				return true;
			},
			move: (ev) => { if (v0 != null) store.set(at, p, v0 + ev.dx / (ev.shiftKey ? 8 : Math.max(0.5, (ev.w - 4) / Math.max(1, p.max - p.min)))); },
			up: () => { v0 = null; },
			wheel: (ev) => {
				const dy = Math.abs(ev.deltaY || 0);
				if (o.nowheel || !dy || Math.abs(ev.deltaX || 0) >= dy)
					return false;
				store.set(at, p, store.get(at, p) + (ev.deltaY < 0 ? 1 : -1));
			},
		});
		e.addEventListener('dblclick', () => typeIn(text, store, at, p));
		break;
	}
	case 'choice': {
		e = el('div', 'choice', { title: p.name });
		e.style.gridTemplateColumns = `repeat(${n.cols}, 1fr)`;
		const all = n.labels.map((l, i) => {
			const s = el('span', '', { textContent: l });
			s.addEventListener('click', () => { takeKeys(tokenFor(e, store, at, p)); store.set(at, p, n.values ? n.values[i] : p.min + i); });
			e.append(s);
			return s;
		});
		// the last row's gap filled
		for (let i = n.labels.length; i < n.rows * n.cols; i++)
			e.append(el('i'));
		// (given the values the labels set: the one lit whose label is the value's text)
		const upd = () => {
			const k = n.values ? n.labels.indexOf(store.text(at, p)) : store.get(at, p) - p.min;
			all.forEach((c, i) => c.classList.toggle('on', i === k));
		};
		store.bind(at, upd);
		upd();
		break;
	}
	case 'toggle': {
		e = el('div', 'toggle', { title: p.name });
		e.append(el('div', 'sw'), el('span', '', { textContent: n.label }));
		e.addEventListener('click', () => { takeKeys(tokenFor(e, store, at, p)); store.set(at, p, store.get(at, p) === p.min ? p.max : p.min); });
		const upd = () => e.classList.toggle('on', store.get(at, p) !== p.min);
		store.bind(at, upd);
		upd();
		break;
	}
	case 'tri': {
		e = el('div', 'tri', { title: n.title });
		const spans = n.marks.map((m, i) => {
			const s = el('span', '', { textContent: m });
			s.addEventListener('click', () => store.set(at, p, p.min + i));
			e.append(s);
			return s;
		});
		const upd = () => {
			const v = store.get(at, p) - p.min;
			spans.forEach((c, i) => c.classList.toggle('on', i === v));
		};
		store.bind(at, upd);
		upd();
		break;
	}
	case 'name': {
		e = el('input', 'val text', { type: 'text', maxLength: n.n, size: n.n + 2, spellcheck: false });
		e.addEventListener('change', () => store.setName(at, e.value, n.n));
		const upd = () => { if (document.activeElement !== e) e.value = store.name(at, n.n); };
		store.bind(at, upd);
		upd();
		break;
	}
	default:
		e = el('span', '', { textContent: `(${n.kind})` });
	}
	if (!e.__keys && p && typeof p === 'object')
		keyed(e, store, at, p);
	e.__n = n;
	return e;
}

// ------------------------------------------------------------------ the column grid

// Bands on one grid of columns: every control in a cell takes a whole number of columns, every cell the sum of
// its controls' and a band's heading two, so the controls of one line up under another's and a line too wide
// for the page wraps onto the same columns.  Measured once the page is laid out; a line with a cell that takes
// what is left keeps its flow.
const COLUMN = metrics.column;
const centred = (k) => k.classList.contains('center') || k.classList.contains('toggle');
// the margins a control leaves in its columns, and those its measure needs (a centred label may reach into them)
const room = (k, last) => (centred(k) || last ? 16 : 8);
const need = (k, last) => (centred(k) ? 0 : room(k, last));
const headed = (k) => k.__n && k.__n.heading;
export function align(root) {
	// every line measured first, then every line set: a read after a write lays the page out again
	const lines = [];
	for (const b of root.querySelectorAll('.line, .band.inner')) {
		const cells = [...b.children];
		if (!b.offsetParent || cells.some((c) => !c.classList.contains('cell') || c.classList.contains('grow')))
			continue;
		const spans = cells.map((c) => {
			if (c.classList.contains('head'))
				return [2, []];
			const kids = [...c.querySelector(':scope > .cg').children];
			// a centred control's label may reach into the margins its columns leave; one set at the left keeps
			// the margin before it and runs to the next column's, or short of the cell's end
			const ks = kids.map((k, i) => Math.max(1, Math.ceil((k.getBoundingClientRect().width + need(k, i === kids.length - 1)) / COLUMN)));
			const t = c.querySelector(':scope > .t');
			const title = t ? Math.ceil((t.scrollWidth + 16) / COLUMN) : 1;
			const n = ks.reduce((a, x) => a + x, 0);
			if (n < title)
				ks[ks.length - 1] += title - n;
			return [Math.max(n, title), kids.map((k, i) => [k, ks[i]])];
		});
		lines.push([b, cells, spans]);
	}
	for (const [b, cells, spans] of lines) {
		cells.forEach((c, i) => {
			c.style.width = `${spans[i][0] * COLUMN}px`;
			spans[i][1].forEach(([k, n], j) => { k.style.width = `${n * COLUMN - room(k, j === spans[i][1].length - 1)}px`; });
		});
		b.classList.add('aligned');
	}
	// a graph's title row ends where the graph does, its tools at the graph's right edge
	const titles = [];
	for (const t of root.querySelectorAll('.cell > .t')) {
		const g = [...t.parentElement.querySelector(':scope > .cg').children].find(headed);
		if (g && g.__n.tools)
			titles.push([t, g.getBoundingClientRect().right - t.getBoundingClientRect().left + parseFloat(getComputedStyle(t).paddingRight)]);
	}
	for (const [t, w] of titles)
		t.style.width = `${w}px`;
}

// ------------------------------------------------------------------ the window

const dlg = document.createElement('dialog');
dlg.id = 'dlg';
let dialogNow = null, dropNow = null;

const typing = (t) => t && t.matches && (t.matches('input[type=text], input[type=number], input:not([type]), textarea, select') || t.isContentEditable);
const key = (ev) => ({
	key: ev.key, ctrlKey: ev.ctrlKey, shiftKey: ev.shiftKey, altKey: ev.altKey, metaKey: ev.metaKey, repeat: ev.repeat,
	typing: !!typing(ev.target), dialog: dlg.open && !(dialogNow && dialogNow.notes), preventDefault: () => ev.preventDefault(),
});

const browser = {
	onKey: () => {},
	onKeyUp: () => {},
	onBlur: () => {},
	start(nodes) {
		const style = document.createElement('style');
		style.textContent = css();
		document.head.append(style);
		document.body.prepend(...nodes.map(create));
		document.body.append(dlg);
		settle();
		// a press anywhere but on the control that has the arrow keys takes them from it (another control takes them
		// as it is pressed), and a list or a text box that has the keyboard gives it up: the computer's keys are the
		// panel's and the keyboard's again
		document.addEventListener('pointerdown', (ev) => {
			const t = ev.target, f = document.activeElement;
			// a press in a list dropped over the page is its picker's own: the picker keeps the keys
			if (t && t.closest && t.closest('.drop'))
				return;
			// (the compact panel's own class is `keys` too)
			const k = t && t.closest ? t.closest('.keys') : null;
			if (!k || k.id === 'panel-compact')
				dropKeys();
			if (f && f !== document.body && /^(SELECT|INPUT|TEXTAREA)$/.test(f.tagName) && f !== t && !(f.contains && f.contains(t)))
				f.blur();
		}, true);
		document.addEventListener('keydown', (ev) => {
			// Escape closes a list dropped over the page
			if (ev.key === 'Escape' && dropNow) {
				dropNow.close();
				ev.preventDefault();
				return;
			}
			// a dialog that takes keys of its own (a list stepped by the arrow keys) has them first
			if (dialogNow && dialogNow.key && dlg.open && dialogNow.key(key(ev))) {
				ev.preventDefault();
				return;
			}
			view.onKey(key(ev));
		});
		document.addEventListener('keyup', (ev) => view.onKeyUp(key(ev)));
		window.addEventListener('blur', () => view.onBlur());
		// the window's size changed (a resize told with the size as it was is none)
		let size = `${window.innerWidth} ${window.innerHeight}`;
		window.addEventListener('resize', () => {
			const now = `${window.innerWidth} ${window.innerHeight}`;
			if (now === size)
				return;
			size = now;
			if (view.onResize)
				view.onResize();
		});
	},
	// the page drawn anew: a framed one (a head over a pane, .tpane) keeps the pane's place both ways, or takes the
	// place given (where the pane was when its tab was left)
	page(nodes, keepScroll, place) {
		const pg = document.getElementById('page');
		browser.undrop();
		const scroll = keepScroll ? pg.scrollTop : 0;
		const pane = () => pg.querySelector(':scope > .tpane');
		const was = pane(), at = keepScroll && was ? { top: was.scrollTop, left: was.scrollLeft } : place || null;
		// the regions that scroll inside the page (a split page's list and pane), kept where they were in turn,
		// but for one its page puts back at its top (a list whose filter changed)
		const INNER = '.list, .pane, .liblist, .sbscroll, .mediascroll, .ctree';
		const inner = keepScroll ? [...pg.querySelectorAll(INNER)].map((e) => e.scrollTop) : [];
		try {
			pg.replaceChildren(...nodes.map(create));
		} catch (e) {
			pg.replaceChildren(create({ tag: 'pre', attrs: { class: 'hint' }, kids: [`${e}\n${e.stack || ''}`] }));
		}
		settle();
		sweep();
		align(pg);
		pg.scrollTop = scroll;
		const now = pane();
		if (now && at) {
			now.scrollTop = at.top;
			now.scrollLeft = at.left;
		}
		[...pg.querySelectorAll(INNER)].forEach((e, i) => { if (inner[i] != null && !(e.__n && e.__n.attrs.scrollto === 0)) e.scrollTop = inner[i]; });
	},
	// where the page's pane is scrolled to
	place() {
		const pane = document.querySelector('#page > .tpane');
		return pane ? { top: pane.scrollTop, left: pane.scrollLeft } : null;
	},
	// A list dropped over the page under a box (a picker's values, a crumb's neighbours): build()'s nodes in a box of
	// their own that takes no focus, so the computer keyboard keeps playing; a press outside it or Escape closes it.
	// { close() }; o.onClose, o.cls, o.width (its least: the box's)
	drop(box, build, o = {}) {
		browser.undrop();
		const e = el('div', `drop list${o.cls ? ` ${o.cls}` : ''}`);
		e.append(...build().filter(Boolean).map(create));
		document.body.append(e);
		e.style.minWidth = `${Math.max(o.width || 0, box.width)}px`;
		const r = e.getBoundingClientRect();
		const h = Math.min(r.height, window.innerHeight - 8);
		// under the box, or over it where the window ends first; kept inside the window
		const top = box.bottom + 2 + h <= window.innerHeight - 4 ? box.bottom + 2 : Math.max(4, box.top - 2 - h);
		Object.assign(e.style, { left: `${Math.max(4, Math.min(box.left, window.innerWidth - r.width - 4))}px`, top: `${top}px`, maxHeight: `${h}px` });
		settle();
		const outside = (ev) => { if (!e.contains(ev.target)) d.close(); };
		const d = {
			close() {
				if (dropNow !== d)
					return;
				dropNow = null;
				document.removeEventListener('pointerdown', outside, true);
				e.remove();
				if (o.onClose)
					o.onClose();
			},
		};
		dropNow = d;
		// after this press, which opened it
		setTimeout(() => { if (dropNow === d) document.addEventListener('pointerdown', outside, true); }, 0);
		return d;
	},
	undrop() { if (dropNow) dropNow.close(); },
	dialog(build, o = {}) {
		if (dialogNow)
			dialogNow.gone();
		// the build's nodes, an empty place (a note not shown) left out
		const built = () => build().filter(Boolean);
		let cur = built();
		dlg.className = o.cls || '';
		dlg.replaceChildren(...cur.map(create));
		// a menu at a point (o.at, the window's): its corner there, kept inside the window; a press outside it closes it
		const place = () => {
			if (!o.at)
				return;
			const r = dlg.getBoundingClientRect();
			const x = Math.max(4, Math.min(o.at.x, window.innerWidth - r.width - 4));
			const y = Math.max(4, Math.min(o.at.y, window.innerHeight - r.height - 4));
			Object.assign(dlg.style, { position: 'fixed', margin: '0px', left: `${x}px`, top: `${y}px` });
		};
		const outside = (ev) => {
			const r = dlg.getBoundingClientRect();
			if (ev.target === dlg && (ev.clientX < r.left || ev.clientX >= r.right || ev.clientY < r.top || ev.clientY >= r.bottom))
				d.close();
		};
		const d = {
			update() {
				if (dialogNow !== d)
					return;
				const next = built();
				patchKids(dlg, cur, next);
				cur = next;
				settle();
				place();
			},
			close() { if (dialogNow === d) dlg.close(); },
			key: o.onKey || null,
			notes: !!o.notes,
			gone() {
				dialogNow = null;
				dlg.removeEventListener('close', d.gone);
				dlg.removeEventListener('pointerdown', outside);
				dlg.className = '';
				for (const k of ['position', 'margin', 'left', 'top'])
					dlg.style[k] = '';
				dlg.replaceChildren();
				if (o.onClose)
					o.onClose();
			},
		};
		dialogNow = d;
		dlg.addEventListener('close', d.gone);
		if (o.at)
			dlg.addEventListener('pointerdown', outside);
		if (!dlg.open)
			dlg.showModal();
		settle();
		place();
		return d;
	},
	title(t) { document.title = t; },
	// f run once no drag is held (at once where none is): a page drawn again then, not under the pointer's drag
	afterDrag(f) {
		if (held)
			afterHeld.push(f);
		else
			f();
	},
};

install(browser);
