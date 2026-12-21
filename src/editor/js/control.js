// What scgui's --control asks of the editor drawn in its window, for scripted tests: the controls on screen found by
// their text, where to press one, and whether the editor is busy.  Loaded by the host at the first question
// (editor_host_ask); globalThis.__control(kind, arg) answers in JSON.
//   find {text, n, contains}   the matches: [{ text, tag, box: [x, y, w, h], disabled, layer }], the topmost layer's
//                              (a list dropped over the page, then a dialog, then the page), an exact text, title or
//                              name (a glyph's button's aria-label) first, else those it begins
//   press {text, n}            the match scrolled into view, the point to press: { x, y, text }, or { error }; n past
//                              the shown matches counts on into those scrolled away
//   busy                       why the editor is not idle, or '' where it is

import { busyPassing } from './library.js';

const clean = (s) => String(s || '').replace(/\s+/g, ' ').trim();

// an element's text, its descendants' put together
function textOf(el, memo) {
	if (memo.has(el))
		return memo.get(el);
	let t = '';
	for (const c of el.childNodes) {
		if (c.nodeType === 3)
			t += c.data;
		else if (c.nodeType === 1 && c.localName !== 'style' && c.localName !== 'script')
			t += ` ${textOf(c, memo)} `;
	}
	t = clean(t);
	memo.set(el, t);
	return t;
}

// the layers over the page, the topmost first
function layers() {
	const out = [];
	const drop = [...document.querySelectorAll('.drop')].pop();
	if (drop)
		out.push(['list', drop]);
	const dlg = document.getElementById('dlg');
	if (dlg && dlg.open)
		out.push(['dialog', dlg]);
	out.push(['page', document.body]);
	return out;
}

const shown = (r) => r.width > 0 && r.height > 0;
const CONTROL = 'button, a, select, input, textarea, option, label, summary';
// the element a press on el reaches: the nearest with a handler of the editor's or a control's own
function controlOf(el) {
	for (let e = el; e && e !== document.body; e = e.parentElement)
		if ((e.__on && e.__on.size) || (e.matches && e.matches(CONTROL)))
			return e;
	return el;
}

// the part of an element the window shows: its box cut by the regions that scroll around it and by the window
function seen(el) {
	const r = el.getBoundingClientRect();
	let l = Math.max(r.left, 0), t = Math.max(r.top, 0), rr = Math.min(r.right, window.innerWidth), b = Math.min(r.bottom, window.innerHeight);
	for (let a = el.parentElement; a && a !== document.body && a !== document.documentElement; a = a.parentElement)
		if (a.scrollHeight > a.clientHeight + 1 || a.scrollWidth > a.clientWidth + 1) {
			const q = a.getBoundingClientRect();
			l = Math.max(l, q.left);
			t = Math.max(t, q.top);
			rr = Math.min(rr, q.right);
			b = Math.min(b, q.bottom);
		}
	return rr - l >= 1 && b - t >= 1 ? { left: l, top: t, width: rr - l, height: b - t } : null;
}

// the matches of the topmost layer that has any: those whose text, title or name is the text, else those it begins, else
// (contains) those it is in, any case; of each the elements shown, else those laid out but scrolled away; and of
// those, the ones a press reaches a control through, where any does
const isControl = (el) => controlOf(el) !== el || (el.matches && el.matches(CONTROL)) || !!(el.__on && el.__on.size);

function matches(text, contains, all = false) {
	const want = clean(text), lower = want.toLowerCase();
	for (const [layer, root] of layers()) {
		const memo = new Map(), exact = [], begins = [], within = [];
		for (const el of root.querySelectorAll('*')) {
			if (layer === 'page' && (el.closest('#dlg') || el.closest('.drop')))
				continue;
			const t = textOf(el, memo), title = clean(el.getAttribute && el.getAttribute('title'));
			// (a button drawn as a glyph is named: its aria-label, its word)
			const name = clean(el.getAttribute && el.getAttribute('aria-label'));
			// (its own text beside an element's: a name after a mark)
			const own = clean([...el.childNodes].filter((c) => c.nodeType === 3).map((c) => c.data).join(' '));
			const hit = t === want || own === want || title === want || (name && name === want) ? exact
				: t.startsWith(want) || title.startsWith(want) || (name && name.startsWith(want)) ? begins
					: contains && (t || name).toLowerCase().includes(lower) ? within : null;
			if (hit)
				hit.push({ el, t: t || name || title });
		}
		// of an element and those inside it that match the same, the innermost
		const inner = (list) => {
			const laid = list.filter((m) => !list.some((o) => o !== m && m.el.contains(o.el)))
				.filter((m) => shown(m.el.getBoundingClientRect())).map((m) => ({ ...m, seen: seen(m.el), layer }));
			// (all: those scrolled away after the shown ones, for a press by number past them)
			const on = laid.filter((m) => m.seen), some = all && on.length ? [...on, ...laid.filter((m) => !m.seen)] : on.length ? on : laid;
			// (to press: those a press reaches a handler or a control through, where there are any)
			const pressed = contains ? [] : some.filter((m) => isControl(m.el));
			return pressed.length ? pressed : some;
		};
		const found = [exact, begins, within].map(inner).find((l) => l.length);
		if (found)
			return found;
	}
	return [];
}

const box = (m) => { const r = m.seen || m.el.getBoundingClientRect(); return [r.left, r.top, r.width, r.height].map((v) => Math.round(v)); };
const describe = (m) => {
	const c = controlOf(m.el);
	return { text: m.t.slice(0, 80), tag: c.localName, box: box(m), disabled: !!c.disabled, layer: m.layer, hidden: !m.seen };
};
const listed = (all) => all.slice(0, 12).map((m, i) => `#${i + 1} ${describe(m).tag} "${m.t.slice(0, 40)}" at ${box(m).join(',')}${m.seen ? '' : ' scrolled away'}`)
	.join('; ') + (all.length > 12 ? `; ${all.length - 12} more` : '');

function pick(arg) {
	const all = matches(arg.text, false);
	if (!all.length) {
		const near = matches(arg.text, true).slice(0, 5).map((m) => `"${m.t.slice(0, 40)}"`);
		return { error: `no "${arg.text}" on screen${near.length ? `; with it in their text: ${near.join(', ')}` : ''}` };
	}
	// (a number past the shown ones counts on into those scrolled away: a row further down a pane that scrolls)
	const every = arg.n > all.length ? matches(arg.text, false, true) : all;
	if (arg.n)
		return every[arg.n - 1] ? { m: every[arg.n - 1] } : { error: `no #${arg.n}: ${every.length} match${every.length > 1 ? 'es' : ''} of "${arg.text}"` };
	if (all.length > 1)
		return { error: `${all.length} matches of "${arg.text}": ${listed(all)}` };
	return { m: all[0] };
}

function press(arg) {
	const { m, error } = pick(arg);
	if (error)
		return { error };
	const c = controlOf(m.el);
	if (c.disabled)
		return { error: `"${m.t}" is disabled` };
	const r0 = m.el.getBoundingClientRect(), s0 = seen(m.el);
	if (!s0 || s0.width < r0.width - 1 || s0.height < r0.height - 1)
		m.el.scrollIntoView({ block: 'nearest', inline: 'nearest' });
	const r = seen(m.el);
	if (!r)
		return { error: `"${m.t}" cannot be scrolled into view` };
	let x = r.left + r.width / 2, y = r.top + r.height / 2;
	const reaches = (hit) => hit && (m.el.contains(hit) || (hit.contains(m.el) && controlOf(m.el) === controlOf(hit)));
	let hit = document.elementFromPoint(x, y);
	// (under a heading that stays at the top of its list: brought to the middle of it)
	if (!reaches(hit)) {
		m.el.scrollIntoView({ block: 'center', inline: 'nearest' });
		const again = seen(m.el);
		if (again) {
			x = again.left + again.width / 2;
			y = again.top + again.height / 2;
			hit = document.elementFromPoint(x, y);
		}
	}
	if (!reaches(hit))
		return { error: `"${m.t}" is covered at ${Math.round(x)},${Math.round(y)} by ${hit ? `${hit.localName}${hit.id ? `#${hit.id}` : ''}${hit.className && typeof hit.className === 'string' ? `.${hit.className.split(' ').join('.')}` : ''}` : 'nothing'}` };
	return { x, y, text: m.t };
}

function busy() {
	const xv = globalThis.xv;
	if (!xv)
		return 'the editor is starting';
	const midi = xv.midi;
	if (midi && midi.busy)
		return 'a request is awaiting its answer';
	if (midi && midi.queue && midi.queue.length)
		return `${midi.queue.length} requests are queued`;
	if (midi && midi.collecting)
		return 'a dump is being taken';
	// (a store that sends and asks its own way)
	const own = xv.store && xv.store.busy ? xv.store.busy() : '';
	if (own)
		return own;
	if (xv.reads && xv.reads())
		return 'the page is being read';
	if (xv.panelResting && xv.panelResting())
		return 'what the unit\'s panel chose is being looked at';
	if (busyPassing())
		return 'sounds are being copied';
	return '';
}

globalThis.__control = (kind, arg) => {
	const a = arg ? JSON.parse(arg) : {};
	if (kind === 'find')
		return JSON.stringify(matches(a.text, !!a.contains).map(describe));
	if (kind === 'press')
		return JSON.stringify(press(a));
	if (kind === 'busy')
		return busy();
	return JSON.stringify({ error: `no such question: ${kind}` });
};
