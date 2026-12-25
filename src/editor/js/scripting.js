// Scripting the editor: `app`, what a test works the editor, the unit and its panel with, in every host.  A scenario
// of the end-to-end tests (a script: runScenario) and a line of a test's control (scgui's --eval and --control,
// __eval) both use it.  Each function does what a user's press, a MIDI message or a key of the unit's panel does, or
// asks what the window shows or the unit holds; it answers with a value, or throws with the reason.  Every wait is on
// a condition, on the editor's time: the machine's, where the host runs it (scemu-cli --run), so a run there gives the
// same answers each time.  The window's own functions (a picture of it, its size) are the window's alone and
// refuse elsewhere.  `expect` is the scenarios' check.  Loaded by the editor's entry, it changes nothing until used.

import { platform } from './platform.js';
import { parseValue } from './ui.js';
import { toAddr, fromAddr } from './map.js';
import './control.js';
import { regionFaults } from './direct.js';

const H = globalThis.__host || null;
const ctx = () => {
	if (!globalThis.xv)
		throw new Error('the editor has not started');
	return globalThis.xv;
};
const sleep = (ms) => platform.sleep(ms);
const now = () => platform.now();

// ------------------------------------------------------------------ text both ways

export function show(value) {
	if (value === undefined)
		return '';
	if (typeof value === 'string')
		return value;
	if (value instanceof Uint8Array)
		value = [...value];
	try {
		return JSON.stringify(value);
	} catch {
		return String(value);
	}
}
const oneLine = (s) => String(s).replace(/\s*\n\s*/g, ' | ');

function utf8(bytes) {
	let out = '';
	for (let i = 0; i < bytes.length;) {
		const b = bytes[i++];
		let c = b;
		if (b >= 0xf0)
			c = ((b & 7) << 18) | ((bytes[i++] & 63) << 12) | ((bytes[i++] & 63) << 6) | (bytes[i++] & 63);
		else if (b >= 0xe0)
			c = ((b & 15) << 12) | ((bytes[i++] & 63) << 6) | (bytes[i++] & 63);
		else if (b >= 0xc0)
			c = ((b & 31) << 6) | (bytes[i++] & 63);
		out += String.fromCodePoint(c);
	}
	return out;
}
function utf8Bytes(text) {
	const out = [];
	for (const ch of String(text)) {
		const c = ch.codePointAt(0);
		if (c < 0x80)
			out.push(c);
		else if (c < 0x800)
			out.push(0xc0 | (c >> 6), 0x80 | (c & 63));
		else if (c < 0x10000)
			out.push(0xe0 | (c >> 12), 0x80 | ((c >> 6) & 63), 0x80 | (c & 63));
		else
			out.push(0xf0 | (c >> 18), 0x80 | ((c >> 12) & 63), 0x80 | ((c >> 6) & 63), 0x80 | (c & 63));
	}
	return Uint8Array.from(out);
}

// ------------------------------------------------------------------ the journal

// every step a scenario takes and its answer, in order: shown as they come, and whole where a run fails
const journal = [];
let quiet = 0;
function note(line) {
	journal.push(line);
	if (journal.length > 400)
		journal.shift();
	if (globalThis.__scenario)
		console.log(`  ${line}`);
}
// a function of app's, its calls written down with their answers (the calls it makes itself not)
function step(name, fn) {
	return (...args) => {
		if (quiet)
			return fn(...args);
		const short = (t) => (t.length > 100 ? `${t.slice(0, 96)} …` : t);
		const call = `${name}(${args.map((a) => (typeof a === 'function' ? 'ƒ' : short(show(a)))).join(', ')})`;
		quiet++;
		let r;
		try {
			r = fn(...args);
		} catch (e) {
			quiet--;
			note(`${call} ✗ ${e.message}`);
			throw e;
		}
		if (!(r instanceof Promise)) {
			quiet--;
			note(`${call} → ${short(oneLine(show(r)))}`);
			return r;
		}
		quiet--;
		const t0 = now();
		return r.then((v) => {
			note(`${call} → ${short(oneLine(show(v)))}  [${((now() - t0) / 1000).toFixed(2)} s]`);
			return v;
		}, (e) => {
			note(`${call} ✗ ${e && e.message}`);
			throw e;
		});
	};
}

// ------------------------------------------------------------------ waits

// until fn() gives something true (a promise waited for), looked at every 20 ms of the editor's time; its value, or a
// timeout after `seconds` with what was waited for
async function until(fn, seconds = 60, what = 'the condition') {
	const end = now() + seconds * 1000;
	// (the calls the condition makes are not steps of the scenario's)
	quiet++;
	try {
		for (;;) {
			const v = await fn();
			if (v)
				return v;
			if (now() >= end)
				throw new Error(`timeout after ${seconds} s: ${typeof what === 'function' ? what() : what}`);
			await sleep(20);
		}
	} finally {
		quiet--;
	}
}

const machineAsk = (request) => {
	if (!platform.machine)
		return null;
	try {
		return JSON.parse(platform.machine(request) || 'null');
	} catch {
		return null;
	}
};

// why the editor is not idle, or '': a request awaiting its answer, a page read, a copy; MIDI within 500 ms (not
// counting what went before `after`); the host's own work (scgui's reading of an image or the library, the drive's job)
function busyWhy(after = 0) {
	const own = globalThis.__control ? globalThis.__control('busy') : '';
	if (own)
		return own;
	if (H && H.midiAt && H.midiAt() > after && now() - H.midiAt() < 500)
		return 'MIDI went to or came from the machine within 500 ms';
	const host = machineAsk('busy');
	return host && host.busy ? host.busy : '';
}

// (and the unit has taken the data sets sent to it: one it answers a request after them, asked where none was
// answered since, on a unit that answers requests by address and is in reach; it may still be at them after the
// editor's last message, a run of them that ends a copy through its edit buffer.  Its answer stands for the wait on
// MIDI after it: what the unit had to say came before it)
async function idle(seconds = 60) {
	let since = null, why = '';
	const quiet = (after = 0) => until(() => {
		why = busyWhy(after);
		if (why) {
			since = null;
			return false;
		}
		if (since == null)
			since = now();
		return now() - since >= 300;
	}, seconds, () => `not idle: ${why || 'idle, not yet for 0.3 s'}`);
	const c = globalThis.xv, m = c && c.midi;
	const asks = () => m && c.sys && c.map && !(c.store && c.store.readBytes) && !c.machine.family.listens && m.answers && m.reaches() && m.writes > m.takenAsOf;
	await quiet();
	if (!asks())
		return true;
	const sent = m.writes;
	const answered = await m.taken(c.sys.base, 5000, c.store && !c.store.runs ? c.store.leaf(c.sys).bytes.length : 1);
	if (!answered)
		m.takenAsOf = Math.max(m.takenAsOf, sent);
	since = null;
	await quiet(answered && H && H.midiAt ? H.midiAt() : 0);
	return true;
}

async function booted(seconds = 180) {
	let why = '';
	await until(() => {
		const p = machineAsk('progress');
		if (p && p.state === 'failed')
			throw new Error(`the machine will not boot: ${p.text}`);
		if (p && p.state !== 'ready' && p.state !== 'none') {
			why = p.text || 'loading';
			return false;
		}
		const l = platform.panel && platform.panel.lamps();
		if (l && l.power !== 'on') {
			why = `the machine is ${l.power}`;
			return false;
		}
		if (!globalThis.xv) {
			why = 'the editor is starting';
			return false;
		}
		if (globalThis.xv.midi && !globalThis.xv.midi.connected() && !globalThis.xv.noMachine) {
			why = 'the editor has no link to the unit';
			return false;
		}
		return true;
	}, seconds, () => `not booted: ${why}`);
	await idle(seconds);
	return true;
}

// ------------------------------------------------------------------ pages

const navItems = (c, mode) => {
	const page = c.modes[mode], nav = page.navOf ? page.navOf(c) : page.nav;
	return nav ? nav.flatMap(([, items]) => items) : [];
};
// a tab's pages, the tab shown's where none is named; a tab the model lacks refused with the tabs there are
function pages(mode) {
	const c = ctx(), m = mode || c.state.mode;
	if (!c.modes[m])
		throw new Error(`no tab ${m}: the tabs are ${Object.keys(c.modes).join(', ')}`);
	return navItems(c, m);
}
// the page shown: its tab, and the page chosen on it (else the one it opens on)
function place() {
	const c = ctx(), mode = c.state.mode, items = navItems(c, mode), page = c.modes[mode];
	const first = typeof page.first === 'function' ? page.first(c) : page.first;
	const sub = (c.state.sub && c.state.sub[mode]) || (items.includes(first) ? first : items[0]);
	return sub ? `${mode}/${sub}` : mode;
}
// a page's name of before, or of the other kind of page, that the tab's own mapping knows (the shell maps it): the page
// it maps to is among the tab's pages as they stand with it shown on its tab, and is not what the mapping gives a name
// it does not know (the name with a character no page has after it)
function mapsTo(c, mode, sub) {
	const page = c.modes[mode], st = c.state;
	if (!page.mapSub)
		return false;
	const none = page.mapSub(c, `${sub}\u0001`), mapped = page.mapSub(c, sub);
	if (!mapped || mapped === none)
		return false;
	const was = st.sub[mode], wasMode = st.mode;
	st.sub[mode] = mapped;
	st.mode = mode;
	try {
		return navItems(c, mode).includes(mapped);
	} finally {
		st.sub[mode] = was;
		st.mode = wasMode;
	}
}
async function go(where) {
	const c = ctx();
	const [mode, ...rest] = String(where).split('/');
	// (a page's name of before, where its tab knows it)
	const sub = rest.length && c.modes[mode] && c.modes[mode].alias ? c.modes[mode].alias(rest.join('/')) : rest.join('/') || null;
	if (!c.modes[mode])
		throw new Error(`no tab ${mode}: the tabs are ${Object.keys(c.modes).join(', ')}`);
	const items = navItems(c, mode);
	if (sub && !items.includes(sub) && !mapsTo(c, mode, sub))
		throw new Error(`no page ${sub} on ${mode}: its pages are ${items.join(', ')}`);
	await c.goto(mode, sub || undefined);
	await idle();
	return place();
}

// ------------------------------------------------------------------ the pointer, the keys, the controls on screen

const ask = (kind, arg) => JSON.parse(globalThis.__control(kind, JSON.stringify(arg)));
// the pointer and the keys into the document, as a window's events; given as the editor's time next moves on
async function input(...events) {
	if (!H || !H.input)
		throw new Error('this host takes no input from a script');
	for (const e of events)
		H.input(...e);
	await sleep(1);
	await frames();
}
const frames = () => new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)));

// a control pressed as the pointer would, the topmost layer's (js/control.js); one disabled waited for as a user waits
// for it, o.wait seconds (30)
async function press(text, o = {}) {
	let at = null;
	await until(() => {
		at = ask('press', { text, n: o.n || 0 });
		if (at.error && !/ is disabled$/.test(at.error))
			throw new Error(at.error);
		return !at.error;
	}, o.wait ?? 30, () => at.error);
	const clicks = o.double ? 2 : 1, ev = [['move', at.x, at.y]];
	for (let i = 0; i < clicks; i++)
		ev.push(['down', at.x, at.y, 0], ['up', at.x, at.y, 0]);
	await input(...ev);
	if (o.idle !== false)
		await idle();
	return at.text;
}

// keys of the computer's keyboard: a key by its DOM name, after Shift+, Ctrl+, Alt+ as held with it ("Enter", "Ctrl+a")
async function keys(...names) {
	for (const name of names) {
		let k = name, mods = 0;
		for (let m; (m = /^(Shift|Ctrl|Alt)\+(.+)$/.exec(k));) {
			mods |= { Shift: 1, Ctrl: 2, Alt: 4 }[m[1]];
			k = m[2];
		}
		await input(['key', 0, 0, 0, 0, mods, k], ['keyup', 0, 0, 0, 0, mods, k]);
	}
	return true;
}
// text typed where the keys go
async function type(text) {
	await input(['text', 0, 0, 0, 0, 0, String(text)]);
	return true;
}
// a text field (by its text, title or placeholder, as press finds it) given a text in place of its own
async function fill(what, text, o = {}) {
	await press(what, { ...o, idle: false });
	await keys('Ctrl+a');
	await type(text);
	return true;
}

function find(text, o = {}) {
	const all = ask('find', { text, contains: !!o.contains });
	return all.map((m) => ({ text: m.text, tag: m.tag, box: m.box, layer: m.layer, ...(m.disabled ? { disabled: true } : {}), ...(m.hidden ? { hidden: true } : {}) }));
}

// the text of what matches: the innermost element whose text is it, begins with it or (else) holds it; several are
// an error that lists them, o.n picks one
function textOf(what, o = {}) {
	let all = ask('find', { text: what, contains: false });
	if (!all.length)
		all = ask('find', { text: what, contains: true });
	if (!all.length)
		throw new Error(`no "${what}" on screen`);
	if (o.n)
		return (all[o.n - 1] || {}).text ?? null;
	if (all.length > 1)
		throw new Error(`${all.length} matches of "${what}": ${all.slice(0, 8).map((m, i) => `#${i + 1} "${m.text}"`).join('; ')}`);
	return all[0].text;
}

// the rows of the list or table shown that hold a text: each row's cells' texts
function rows(what = '') {
	const out = [];
	for (const r of document.querySelectorAll('tr, .row, .crow, .mrow')) {
		const cells = [...r.children].map((c) => c.textContent.replace(/\s+/g, ' ').trim());
		const t = cells.join(' ');
		if (!what || t.includes(what))
			out.push(cells);
	}
	return out;
}

// The parameters' controls on the page.  A control is named as the user reads it (its label, else its title) or by
// the map's name for its parameter; where the name repeats, `in` picks by a group it sits in: a heading over it (a
// cell's title, a section's, a band's head) or the part of the unit's memory it edits (its block's place in the map,
// "Part 2"); `n` the Nth of those left.
function mapPlaces(c) {
	if (c.__places)
		return c.__places;
	const map = c.map, out = new Map();
	// (a machine without a map: no place but the page's own)
	if (!map)
		return out;
	const walk = (id, base, path) => {
		const b = map.blocks[id];
		if (!b)
			return;
		if (b.params) {
			out.set(`${base}:${id}`, path);
			return;
		}
		for (const e of b.entries || [])
			if (e.block)
				walk(e.block, base + toAddr(e.addr), [...path, e.name]);
	};
	walk('top', 0, []);
	c.__places = out;
	return out;
}
const clean = (s) => String(s ?? '').replace(/\s+/g, ' ').trim();
const same = (a, b) => clean(a).toLowerCase() === clean(b).toLowerCase();
const heads = (el) => {
	const out = [];
	for (let a = el.parentElement; a && a !== document.body; a = a.parentElement) {
		const cls = a.classList;
		const head = cls.contains('cell') ? a.querySelector(':scope > .t') : cls.contains('section') ? a.querySelector(':scope > h3')
			: cls.contains('band') ? a.querySelector(':scope > .cell.head') : null;
		if (head && clean(head.textContent))
			out.push(clean(head.textContent));
	}
	return out;
};
function controls() {
	const c = ctx(), places = mapPlaces(c), out = [];
	const seen = (el) => { const r = el.getBoundingClientRect(); return r.width > 0 && r.height > 0; };
	for (const el of document.querySelectorAll('*')) {
		const n = el.__n;
		if (!n || n.tag !== 'ctl' || !n.p || !seen(el))
			continue;
		const parent = el.parentElement;
		const lab = parent && parent.classList.contains('ctl') ? parent.querySelector(':scope > label') : null;
		const label = clean(lab ? lab.textContent : n.label || (n.o && typeof n.o.label === 'string' ? n.o.label : '') || '');
		const where = places.get(`${n.at.base}:${n.at.id}`) || [];
		out.push({ el, n, label, param: n.p.name, title: el.title || '', groups: heads(el), place: where.join(' / ') });
	}
	return out;
}
const describe = (k) => `"${k.label || k.param}" (${k.param}${k.place ? ` in ${k.place}` : ''}${k.groups.length ? `; under ${k.groups.join(' › ')}` : ''})`;
function control(name, o = {}) {
	const all = controls();
	let got = all.filter((k) => same(k.label, name));
	if (!got.length)
		got = all.filter((k) => same(k.param, name) || same(k.title, name));
	// (a parameter's name before the parentheses the map adds to it: "Part Level" for "Part Level (CC# 7)")
	if (!got.length)
		got = all.filter((k) => same(k.param.replace(/ \([^)]*\)$/, ''), name));
	if (!got.length) {
		const near = all.filter((k) => clean(k.label + ' ' + k.param).toLowerCase().includes(clean(name).toLowerCase())).slice(0, 6).map(describe);
		throw new Error(`no control "${name}" on the page${near.length ? `; near it: ${near.join(', ')}` : ''}`);
	}
	if (o.in) {
		const g = clean(o.in).toLowerCase();
		const inGroup = (k) => k.groups.some((x) => x.toLowerCase() === g || x.toLowerCase().startsWith(`${g} `))
			|| k.place.toLowerCase().split(' / ').some((p) => p === g || p.endsWith(`(${g})`) || p.startsWith(`${g} (`));
		const kept = got.filter(inGroup);
		if (!kept.length)
			throw new Error(`no control "${name}" in "${o.in}": there are ${got.map(describe).join(', ')}`);
		got = kept;
	}
	if (o.n) {
		if (!got[o.n - 1])
			throw new Error(`no #${o.n}: ${got.length} controls "${name}"`);
		return got[o.n - 1];
	}
	if (got.length > 1)
		throw new Error(`${got.length} controls "${name}": ${got.map((k, i) => `#${i + 1} ${describe(k)}`).join(', ')}; name one with { in } or { n }`);
	return got[0];
}
async function set(name, value, o = {}) {
	const k = control(name, o), { store, at, p } = k.n;
	const v = typeof value === 'number' ? value : parseValue(p, String(value));
	if (v == null || v < p.min || v > p.max)
		throw new Error(`${describe(k)} takes ${p.fmt.text(p.min)} to ${p.fmt.text(p.max)} (${p.min}-${p.max}), not ${show(value)}`);
	store.set(at, p, v);
	await idle();
	return p.fmt.text(store.get(at, p));
}
function value(name, o = {}) {
	const { store, at, p } = control(name, o).n;
	return store.get(at, p);
}
function shown(name, o = {}) {
	const { store, at, p } = control(name, o).n;
	return p.fmt.text(store.get(at, p));
}

// ------------------------------------------------------------------ the unit, over the editor's link

// a place in the unit's memory by the map's names, "Performance/Part 1/Level" (" / " between the steps where a name
// holds a slash): each step an entry's name (or what its parentheses hold), the last a parameter where there is one;
// { base, id, p } (p null for a block)
function resolve(path) {
	// (" / " between the steps where a name holds a slash of its own: "Temporary Patch/Rhythm (Patch Mode) / ...")
	const c = ctx(), map = c.map, steps = String(path).split(/ \/ /.test(path) ? ' / ' : '/').map(clean);
	let at = { base: 0, id: 'top' };
	for (let i = 0; i < steps.length; i++) {
		const b = map.blocks[at.id], s = steps[i].toLowerCase();
		if (b.params) {
			if (i !== steps.length - 1)
				throw new Error(`${steps.slice(0, i + 1).join('/')}: a parameter, nothing under it`);
			const p = b.params.find((q) => q.name.toLowerCase() === s) || b.params.find((q) => q.name.toLowerCase().replace(/ \([^)]*\)$/, '') === s);
			if (!p)
				throw new Error(`no parameter ${steps[i]} in ${b.name}: it has ${b.params.slice(0, 40).map((q) => q.name).join(', ')}`);
			return { ...at, p };
		}
		const e = (b.entries || []).find((x) => x.name.toLowerCase() === s)
			|| (b.entries || []).find((x) => x.name.toLowerCase().startsWith(`${s} (`) || x.name.toLowerCase().endsWith(`(${s})`));
		if (!e || !e.block)
			throw new Error(`no ${steps[i]} in ${b.name || 'the map'}: it has ${(b.entries || []).slice(0, 12).map((x) => x.name).join(', ')}${(b.entries || []).length > 12 ? ' …' : ''}`);
		at = { base: at.base + toAddr(e.addr), id: e.block };
	}
	return { ...at, p: null };
}
const addressOf = (a) => (Array.isArray(a) ? toAddr(a) : typeof a === 'string' ? resolve(a).base : a);

async function read(address, size) {
	// (a store that asks its unit its own way)
	const S = ctx().store;
	const got = S && S.readBytes ? await S.readBytes(addressOf(address), size) : await ctx().midi.rq1(addressOf(address), size);
	if (!got)
		throw new Error(`the unit did not answer the request of ${size} bytes at ${fromAddr(addressOf(address)).map((b) => b.toString(16).padStart(2, '0')).join(' ')}`);
	return [...got];
}
function write(address, bytes) {
	ctx().midi.dt1(addressOf(address), [...bytes]);
	return true;
}
async function param(path) {
	const c = ctx(), r = resolve(path);
	if (!r.p)
		throw new Error(`${path} is a block: name a parameter`);
	const got = await read(r.base + r.p.offset, r.p.size);
	const buf = new Uint8Array(c.map.blocks[r.id].size);
	buf.set(got, r.p.offset);
	return c.store.decode(buf, r.p);
}
async function paramText(path) {
	const r = resolve(path);
	return r.p.fmt.text(await param(path));
}
async function setParam(path, v) {
	const c = ctx(), r = resolve(path);
	if (!r.p)
		throw new Error(`${path} is a block: name a parameter`);
	const raw = typeof v === 'number' ? v : parseValue(r.p, String(v));
	if (raw == null || raw < r.p.min || raw > r.p.max)
		throw new Error(`${path} takes ${r.p.min}-${r.p.max}, not ${show(v)}`);
	const buf = new Uint8Array(c.map.blocks[r.id].size);
	c.store.encode(buf, r.p, raw);
	write(r.base + r.p.offset, buf.slice(r.p.offset, r.p.offset + r.p.size));
	return raw;
}
// what the unit holds for a control on the page (named as app.set names it), read from it now: { value, text }
async function ofControl(name, o = {}) {
	const k = control(name, o), { store, at, p } = k.n;
	const c = ctx(), size = c.map.blocks[at.id] ? c.map.blocks[at.id].size : p.offset + p.size;
	const got = await read(at.base + p.offset, p.size);
	const buf = new Uint8Array(Math.max(size, p.offset + p.size));
	buf.set(got, p.offset);
	const v = store.decode ? store.decode(buf, p) : c.store.decode(buf, p);
	return { value: v, text: p.fmt.text(v) };
}
// a block, or every block under a place, read whole from the unit: its bytes in order
async function dump(path) {
	const c = ctx(), r = resolve(path), out = [];
	for (const leaf of c.map.leaves({ base: r.base, id: r.id }))
		out.push(...await read(leaf.base, c.map.blocks[leaf.id].size));
	return Uint8Array.from(out);
}

const midiOut = (bytes, port = 0) => {
	ctx().midi.send([...bytes], port);
	return true;
};
async function playNote(key, velocity = 100, ms = 500, channel = 0, port = 0) {
	midiOut([0x90 | channel, key, velocity], port);
	await sleep(ms);
	midiOut([0x80 | channel, key, 64], port);
	return true;
}

// ------------------------------------------------------------------ the unit's panel

let panelMap = null;
async function lampNames() {
	if (!panelMap) {
		const c = ctx();
		const m = await platform.load(`panel/${c.model}.json`);
		const out = {};
		for (const k of (m && m.keys) || [])
			if (k.lamp && k.lamp.led != null)
				out[k.name] = k.lamp.led;
		for (const l of (m && m.lamps) || [])
			if (l.name && l.led != null)
				out[l.name] = l.led;
		panelMap = out;
	}
	return panelMap;
}
const P = () => {
	if (!platform.panel)
		throw new Error('this host does not play the unit\'s panel');
	return platform.panel;
};
async function key(name, ms = 100) {
	const a = P().keys([[0, name, 1], [ms, name, 0]]);
	if (a && a.error)
		throw new Error(`key ${name}: ${a.error}`);
	await sleep(ms + 20);
	return true;
}
async function turn(steps) {
	const a = P().dial(steps);
	if (a && a.error)
		throw new Error(`the dial: ${a.error}`);
	await sleep(30);
	return true;
}
async function knob(which, v) {
	if (typeof which === 'number' && typeof v === 'number' && P().control && P().control(which, null) != null)
		return P().control(which, v);
	const a = P().knob(which, v);
	if (a && a.error)
		throw new Error(`knob ${which}: ${a.error}`);
	await sleep(30);
	return true;
}
// the display: its lines of text, or a graphic one's size and dots' hash, its picture kept in the scenario's folder
// (display-N.pgm, where the run gives one; o.save another path) so that a hash that changed can be looked at, the last
// named in a failure's line
let pictures = 0, lastPicture = null;
function display(o = {}) {
	const at = o.save || (tempDir ? `${tempDir}/display-${++pictures}.pgm` : '');
	const d = machineAsk(at ? `display ${at}` : 'display');
	if (!d || d.error)
		throw new Error(`no display: ${d ? d.error : 'the host does not tell'}`);
	if (d.kind === 'none')
		throw new Error('no display: the machine\'s screen, where it has one, is a video output (app.panel.video())');
	if (d.kind !== 'graphic')
		return d.lines.map((l) => l.replace(/\s+$/, ''));
	if (d.picture)
		lastPicture = d.picture;
	return { kind: d.kind, width: d.width, height: d.height, hash: d.hash, ...(d.picture ? { picture: d.picture } : {}) };
}
// a video output's frame (the CRT, output 0 where none is named): its size and hash, its picture kept in the
// scenario's folder (video-N.ppm) as the display's is
function video(output = 0) {
	const at = tempDir ? `${tempDir}/video-${++pictures}.ppm` : '';
	const d = machineAsk(`video-hash ${output}${at ? ` ${at}` : ''}`);
	if (!d || d.error)
		throw new Error(`no video: ${d ? d.error : 'the host does not tell'}`);
	if (at)
		lastPicture = at;
	return { width: d.size[0], height: d.size[1], hash: d.hash, ...(at ? { picture: at } : {}) };
}
async function lamps() {
	const l = P().lamps(), names = await lampNames();
	if (!l)
		throw new Error('no lamps');
	return Object.entries(names).filter(([, led]) => ((led < 32 ? l.lamps : l.lampsHigh) >>> (led & 31)) & 1).map(([n]) => n);
}

// ------------------------------------------------------------------ sound, coarsely

// the main pair, or with { input: KEY } what an input pair is given
async function listen(seconds = 1, { input } = {}) {
	const a = machineAsk(`listen ${seconds}${input ? ` input ${input}` : ''}`);
	if (!a || a.error)
		throw new Error(`nothing to listen to: ${a ? a.error : 'the host does not tell'}`);
	const got = await until(() => {
		const s = machineAsk('listen');
		if (s && s.error)
			throw new Error(`nothing heard: ${s.error}`);
		return s && s.state === 'done' ? s : null;
	}, seconds + 30, 'the sound');
	return { peak: got.peak, f0: got.f0, rate: got.rate };
}

// ------------------------------------------------------------------ files and dialogs

let tempDir = null, tempCount = 0;
function temp(name) {
	if (!tempDir)
		throw new Error('no folder for a scenario\'s files: the run gives none');
	return `${tempDir}/${name || `file${++tempCount}`}`;
}
// another file's script run with app and expect in reach, its path from the scenario's folder: what it returns (a
// scenario's helpers: `const lib = await app.include('../lib/import.js')`, the file ending `return { ... }`)
async function include(path) {
	const base = String(globalThis.__scenario || '').replace(/[^/]*$/, '');
	const whole = path.startsWith('/') ? path : base + path;
	const parts = [];
	for (const p of whole.split('/'))
		if (p === '..' && parts.length > 1)
			parts.pop();
		else if (p !== '.')
			parts.push(p);
	return new AsyncFunction('app', 'expect', utf8(readFile(parts.join('/'))))(app, expect);
}
function readFile(path) {
	const got = platform.readPath ? platform.readPath(path) : null;
	if (!got)
		throw new Error(`${path}: cannot be read`);
	return got;
}
function writeFile(path, bytes) {
	if (!platform.writePath || !platform.writePath(path, bytes instanceof Uint8Array ? bytes : typeof bytes === 'string' ? utf8Bytes(bytes) : Uint8Array.from(bytes)))
		throw new Error(`${path}: cannot be written`);
	return path;
}
// A WAV file made for a scenario: a sine (hz) at rate for seconds, 16-bit, mono or stereo, at amp of full scale,
// fading by e every `decay` seconds where given; with a smpl chunk where o.key is given (its unity note) and an acid
// chunk where o.tempo (BPM) is (o.beats, o.meter [numerator, denominator]); written to `path` or a scenario's file
function wav(o = {}) {
	const { hz = 440, seconds = 1, rate = 44100, channels = 1, amp = 0.5, decay = 0 } = o;
	const frames = Math.round(seconds * rate), data = new Uint8Array(frames * channels * 2);
	for (let i = 0; i < frames; i++) {
		const v = Math.round(32767 * amp * Math.sin(2 * Math.PI * hz * i / rate) * (decay ? Math.exp(-i / rate / decay) : 1));
		for (let c = 0; c < channels; c++) {
			data[(i * channels + c) * 2] = v & 255;
			data[(i * channels + c) * 2 + 1] = (v >> 8) & 255;
		}
	}
	const chunks = [];
	const u32 = (v) => [v & 255, (v >> 8) & 255, (v >> 16) & 255, (v >>> 24) & 255], u16 = (v) => [v & 255, (v >> 8) & 255];
	const chunk = (id, body) => chunks.push([...id].map((ch) => ch.charCodeAt(0)), u32(body.length), body, body.length & 1 ? [0] : []);
	chunk('fmt ', [...u16(1), ...u16(channels), ...u32(rate), ...u32(rate * channels * 2), ...u16(channels * 2), ...u16(16)]);
	if (o.key != null)
		chunk('smpl', [...u32(0), ...u32(0), ...u32(Math.round(1e9 / rate)), ...u32(o.key), ...u32(0), ...u32(0), ...u32(0), ...u32(0), ...u32(0)]);
	if (o.tempo != null) {
		const [num, den] = o.meter || [4, 4], f = new DataView(new ArrayBuffer(4));
		f.setFloat32(0, o.tempo, true);
		chunk('acid', [...u32(0), ...u16(60), ...u16(0), ...u32(0), ...u32(o.beats || 4), ...u16(den), ...u16(num),
			...[0, 1, 2, 3].map((i) => f.getUint8(i))]);
	}
	const body = [...[...'WAVE'].map((ch) => ch.charCodeAt(0)), ...chunks.flat(2)];
	const head = [...[...'RIFF'].map((ch) => ch.charCodeAt(0)), ...u32(body.length + 8 + data.length), ...body, ...[...'data'].map((ch) => ch.charCodeAt(0)), ...u32(data.length)];
	const out = new Uint8Array(head.length + data.length);
	out.set(head);
	out.set(data, head.length);
	return writeFile(o.path || temp(o.name || `tone${++tempCount}.wav`), out);
}

// the next file dialogs answered with these paths (an array: one dialog that takes many), none opened
const canned = [];
let browseWrapped = false;
function browse(paths) {
	if (!browseWrapped) {
		if (!platform.browse)
			throw new Error('this host opens no file dialogs');
		const own = platform.browse;
		platform.browse = (o) => (canned.length ? Promise.resolve(canned.shift()) : own(o));
		browseWrapped = true;
	}
	canned.push(paths == null ? null : [paths].flat().join('\n'));
	return true;
}

// FNV-1a over bytes, 64 bits as hex: what must come back the same compared in one value
function hash(bytes) {
	if (typeof bytes === 'string')
		bytes = utf8Bytes(bytes);
	let hi = 0xcbf29ce4, lo = 0x84222325;
	for (const b of bytes) {
		lo ^= b;
		// times 0x100000001b3: lo * 0x1b3 and the shifts carried into hi
		const l = lo * 0x1b3, h = hi * 0x1b3 + lo * 0x100;
		lo = l >>> 0;
		hi = (h + Math.floor(l / 4294967296)) >>> 0;
	}
	return hi.toString(16).padStart(8, '0') + lo.toString(16).padStart(8, '0');
}

// where two byte strings differ: [[offset, a's, b's]], the first `max` of them, and their lengths where those differ
function diff(a, b, max = 24) {
	const out = [];
	for (let i = 0; i < Math.max(a.length, b.length) && out.length < max; i++)
		if (a[i] !== b[i])
			out.push([i, a[i] ?? null, b[i] ?? null]);
	return out;
}

// ------------------------------------------------------------------ the machine

async function restart() {
	const pp = P();
	pp.power(false);
	await until(() => (pp.lamps() || {}).power === 'off', 10, 'the machine switched off');
	await sleep(1000);
	pp.power(true, [], [], '');
	await booted();
	return true;
}
function stateSave(path) {
	const a = machineAsk(`state-save ${path}`);
	if (!a || a.error)
		throw new Error(`the state not saved: ${a ? a.error : 'no answer'}`);
	return path;
}
async function stateLoad(path) {
	const a = machineAsk(`state-load ${path}`);
	if (!a || a.error)
		throw new Error(`the state not loaded: ${a ? a.error : 'no answer'}`);
	await idle();
	return true;
}
// a card image put in the unit's card slot (null: the card taken out); o.blank a blank card of the model's where there
// is no file at the path yet
function card(path, o = {}) {
	const a = machineAsk(path ? `${o.blank ? 'card-new' : 'card'} ${path}` : 'card');
	if (!a || a.error)
		throw new Error(`the card not put in: ${a ? a.error : 'no answer'}`);
	return true;
}
async function reread() {
	ctx().render(true);
	await idle();
	return true;
}

// ------------------------------------------------------------------ the window (scgui's)

// the pointer at a point of the document, in any host that takes input from a script
const pointerIn = (what) => {
	if (!H || !H.input)
		throw new Error(`app.${what}: this host takes no input from a script`);
};
const win = (what) => {
	if (!H || !H.window)
		throw new Error(`app.${what}: only in scgui's window (a scenario that needs it says host: window)`);
	return H.window;
};
async function click(x, y, o = {}) {
	pointerIn('click');
	const b = o.button || 0, ev = [['move', x, y]];
	for (let i = 0; i < (o.double ? 2 : 1); i++)
		ev.push(['down', x, y, b, 0, o.mods || 0], ['up', x, y, b, 0, o.mods || 0]);
	await input(...ev);
	return true;
}
// a drag from one point to another in o.steps moves (8), o.mods the keys held (1 shift, 2 ctrl), o.hold to stop before
// the release (app.release lets go), o.idle false not to wait for the editor after it
async function drag(x0, y0, x1, y1, o = {}) {
	pointerIn('drag');
	const n = o.steps || 8, ev = [['move', x0, y0], ['down', x0, y0, 0, 0, o.mods || 0]];
	for (let i = 1; i <= n; i++)
		ev.push(['move', x0 + (x1 - x0) * i / n, y0 + (y1 - y0) * i / n, 0, 0, o.mods || 0]);
	if (!o.hold)
		ev.push(['up', x1, y1, 0, 0, o.mods || 0]);
	await input(...ev);
	if (o.idle !== false)
		await idle();
	return true;
}
// the pointer let go at a point (after a drag held)
async function release(x, y) {
	pointerIn('release');
	await input(['up', x, y, 0, 0, 0]);
	return true;
}
async function wheel(x, y, lines) {
	pointerIn('wheel');
	await input(['move', x, y], ['wheel', x, y, 0, lines]);
	return true;
}
async function shot(path) {
	const w = win('shot');
	const n = parseInt(w(`shot ${path}`), 10);
	await until(() => parseInt(w('shots'), 10) >= n, 10, 'the picture');
	return path;
}
function size() {
	const [w, h] = win('size')('size').split('x').map(Number);
	return { width: w, height: h };
}
// the window closed, scgui ended: a moment after, so that the line's answer is given first
function quit() {
	const w = win('quit');
	platform.timer(() => w('quit'), 250);
	return true;
}
// the boxes of the elements a CSS selector matches that are shown, the largest first: for the pointer on a picture
function boxes(css) {
	return [...document.querySelectorAll(css)].map((el) => el.getBoundingClientRect()).filter((r) => r.width > 0 && r.height > 0)
		.map((r) => ({ x: r.left, y: r.top, width: r.width, height: r.height, cx: r.left + r.width / 2, cy: r.top + r.height / 2 }))
		.sort((a, b) => b.width * b.height - a.width * a.height);
}
// the box of what matches on screen, its middle: for the pointer
function box(text, o = {}) {
	const all = find(text, o);
	if (!all.length)
		throw new Error(`no "${text}" on screen`);
	const m = all[(o.n || 1) - 1];
	if (!m)
		throw new Error(`no #${o.n} of "${text}"`);
	const [x, y, w, h] = m.box;
	return { x, y, width: w, height: h, cx: x + w / 2, cy: y + h / 2 };
}

// the emulated unit's memory by name, as the host gives it (direct.js's regions and numbers), for a check against the
// unit itself: `count` bytes of a region from `offset` on (a 16-bit one's two a word, the high one first), and a number
function unitBytes(name, offset, count) {
	const got = H && H.region ? H.region(name, offset, count) : null;
	if (!got || !got.bytes || got.bytes.byteLength !== count)
		throw new Error(`the unit gives no ${count} bytes of '${name}' at ${offset}`);
	return new Uint8Array(got.bytes);
}
function unitNumber(name) {
	const v = H && H.number ? H.number(name) : null;
	if (v == null)
		throw new Error(`the unit gives no number '${name}'`);
	return v;
}

// ------------------------------------------------------------------ checks

class Skip extends Error {}
export function expect(v) {
	const eq = (a, b) => Object.is(a, b) || (typeof a === 'object' && typeof b === 'object' && !!a && !!b && show(a) === show(b));
	const checks = {
		toBe: [(x) => eq(v, x), (x) => `to be ${show(x)}`],
		toEqual: [(x) => eq(v, x), (x) => `to equal ${show(x)}`],
		toBeCloseTo: [(x, within = 0.01) => Math.abs(v - x) <= within, (x, within = 0.01) => `to be within ${within} of ${x}`],
		toBeGreaterThan: [(x) => v > x, (x) => `to be greater than ${x}`],
		toBeLessThan: [(x) => v < x, (x) => `to be less than ${x}`],
		toMatch: [(re) => (re instanceof RegExp ? re : new RegExp(re)).test(String(v)), (re) => `to match ${re}`],
		toContain: [(x) => !!v && !!v.includes && v.includes(x), (x) => `to contain ${show(x)}`],
		toBeTruthy: [() => !!v, () => 'to be true'],
	};
	const make = (negated) => Object.fromEntries(Object.entries(checks).map(([name, [test, says]]) => [name, (...a) => {
		if (!!test(...a) === negated)
			throw new Error(`expected ${show(v)} ${negated ? 'not ' : ''}${says(...a)}`);
		return true;
	}]));
	return { ...make(false), not: make(true) };
}

// ------------------------------------------------------------------ app

const HELP = `waits     app.booted([s])  app.idle([s])  app.until(fn, [s], [what])  app.sleep(ms)
pages     app.go('MODE/Page')  app.page()  app.tabs()  app.pages(mode)  app.reread()
controls  app.press(text, {n, double})  app.find(text, {contains})  app.text(what, {n})  app.rows(what)
          app.keys('Enter', 'Ctrl+a')  app.type(text)  app.fill(field, text)
          app.controls()  app.set(name, value, {in, n})  app.value(name, {in, n})  app.shown(name, {in, n})
          a control's name is its label, else the map's name for its parameter; {in} a heading over it or its block
the unit  app.unit.read(addr, size)  app.unit.write(addr, bytes)  app.unit.dump(place)
          app.unit.region(name, offset, count) -> bytes of the emulated unit's memory by name   app.unit.number(name)
          app.unit.param('Performance/Part 1/Level')  app.unit.text(place)  app.unit.set(place, value)
          app.unit.control(name, {in, n}) -> { value, text }: what the unit holds for a control on the page
          app.midi.send(bytes, port)  app.midi.note(key, velocity, ms, channel, port)
the panel app.panel.key(name, [ms])  app.panel.turn(steps)  app.panel.knob(n, value)  app.panel.lamps()
          app.panel.display({save}) -> lines, or a graphic one's { hash, picture } (its dots kept as a PGM)
          app.panel.video([output]) -> a video output's { width, height, hash } (the CRT)
sound     app.audio.listen(seconds, { input }) -> { peak (dBFS), f0 (Hz) }: the main pair, or what an input pair is given
files     app.browse(paths)  app.file.temp(name)  app.file.wav({hz, seconds, rate, channels, amp, decay, key, tempo})
          app.file.read(path)  app.file.write(path, bytes)  app.hash(bytes)  app.diff(a, b) -> [[offset, a, b]]
machine   app.machine.restart()  app.machine.card(path, {blank})  app.machine.state.save(path)  app.machine.state.load(path)
pointer   app.click(x, y, {double, button, mods})  app.drag(x0, y0, x1, y1, {mods, steps, hold})  app.release(x, y)
          app.wheel(x, y, lines)  app.box(text)  app.boxes(css)
window    app.shot(path)  app.size()  app.quit()          (scgui's window only)
helpers   await app.include('../lib/x.js') -> what the file returns   app.host(request) -> the host's answer
checks    expect(v).toBe(x) .toEqual .toBeCloseTo(x, within) .toMatch(re) .toBeGreaterThan .toContain
          app.skip(why)  app.log(...)`;

const wrap = (prefix, o) => Object.fromEntries(Object.entries(o).map(([k, f]) => [k, typeof f === 'function' ? step(`${prefix}${k}`, f) : f]));

export const app = {
	help: () => HELP,
	...wrap('app.', {
		booted, idle, until: (fn, seconds, what) => until(fn, seconds, what), sleep: (ms) => sleep(ms),
		go, page: place, tabs: () => Object.keys(ctx().modes), pages, reread,
		press, find, text: textOf, rows, keys, type, fill,
		controls: () => controls().map((k) => ({ label: k.label, param: k.param, place: k.place, groups: k.groups })),
		set, value, shown,
		browse, hash, diff, include,
		host: (request) => { const a = machineAsk(request); if (a && a.error) throw new Error(a.error); return a; },
		click, drag, release, wheel, shot, size, quit, box, boxes,
	}),
	unit: wrap('app.unit.', { read, write, dump, param, text: paramText, set: setParam, control: ofControl, region: unitBytes, number: unitNumber }),
	midi: wrap('app.midi.', { send: midiOut, note: playNote }),
	panel: wrap('app.panel.', { key, turn, knob, display, video, lamps }),
	audio: wrap('app.audio.', { listen }),
	file: wrap('app.file.', { temp, wav, read: readFile, write: writeFile, text: (path) => utf8(readFile(path)) }),
	machine: {
		...wrap('app.machine.', { restart, card }),
		state: wrap('app.machine.state.', { save: stateSave, load: stateLoad }),
	},
	skip: (why) => { throw new Skip(why); },
	log: (...a) => note(a.map(show).join(' ')),
	get journal() { return [...journal]; },
};
globalThis.app = app;
globalThis.expect = expect;

// ------------------------------------------------------------------ lines and scenarios

const AsyncFunction = Object.getPrototypeOf(async () => {}).constructor;
// a line of JavaScript: an expression (its value), else statements; app and expect in reach, a promise waited for
async function evaluate(text) {
	let fn;
	try {
		fn = new AsyncFunction('app', 'expect', `return (${text}\n)`);
	} catch {
		fn = new AsyncFunction('app', 'expect', text);
	}
	return fn(app, expect);
}
let serial = 0;
const answers = new Map();
globalThis.__eval = (text) => {
	const id = ++serial;
	evaluate(text).then((v) => answers.set(id, `ok${v === undefined ? '' : ` ${oneLine(show(v))}`}`),
		(e) => answers.set(id, `error ${oneLine(e && e.message ? e.message : String(e))}`));
	return id;
};
globalThis.__answer = (id) => {
	if (!answers.has(id))
		return null;
	const a = answers.get(id);
	answers.delete(id);
	return a;
};

// A scenario's header: its first comment lines' "key: value" pairs, a value running to the next of the header's own
// keys, so that it may hold colons ("profile: scsi4 = hd:disk.img"); the keys are tests/e2e/run.py's
const HEADER_KEYS = ['machine', 'system', 'needs', 'host', 'share', 'tier', 'profile', 'make', 'timeout', 'frame'];
const HEADER_KEY = new RegExp(`(?:^|(?<=\\s))(${HEADER_KEYS.join('|')}):\\s*(.*?)(?=\\s+(?:${HEADER_KEYS.join('|')}):|$)`, 'g');
export function header(text) {
	const out = {};
	for (const line of text.split('\n')) {
		if (!/^\s*\/\//.test(line))
			break;
		for (const m of line.replace(/^\s*\/\/\s*/, '').matchAll(HEADER_KEY))
			out[m[1]] = m[2].trim();
	}
	return out;
}

// the header of the first scenario the editor was started to run (scemu-cli --editor --run), {} where it was not: what
// of it the editor's own start goes by (app.js: `frame: none`, the shell with no host's frame round it)
export function firstHeader() {
	const first = ((platform.options && platform.options.scenarios) || [])[0];
	try {
		return first ? header(utf8(readFile(first))) : {};
	} catch {
		return {};
	}
}

// A scenario run: the file at `path` (its own folder for its files, else the host's), the editor's time it took; a
// line "e2e: pass NAME in S s", "e2e: skip: WHY", or "e2e: fail: WHY" and the steps taken until then
export async function runScenario(path, o = {}) {
	const outer = globalThis.__scenario;
	globalThis.__scenario = path;
	tempDir = o.temp || (platform.options && platform.options.temp) || null;
	lastPicture = null;
	const name = String(path).split('/').slice(-2).join('/');
	const text = utf8(readFile(path));
	const t0 = now();
	// (an exception a page's handler threw, here or since the last scenario, fails it: the page broke under it)
	const thrown = () => {
		// (and a part of the unit's memory the host and the editor take for different sizes: direct.js)
		if (regionFaults.length)
			return regionFaults[0];
		const e = H && H.errors ? H.errors() : null;
		return e ? `the page threw${e.count > 1 ? ` ${e.count} times, first` : ''}: ${oneLine(e.first.trim())}` : null;
	};
	const before = thrown();
	try {
		await new AsyncFunction('app', 'expect', text)(app, expect);
		const after = before || thrown();
		if (after)
			throw new Error(after);
		return `e2e: pass ${name} in ${((now() - t0) / 1000).toFixed(1)} s of the editor's time`;
	} catch (e) {
		if (e instanceof Skip)
			return `e2e: skip: ${e.message}`;
		// (the scenario's own line, where the stack has it)
		const line = e && e.stack ? (/anonymous \(<input>:(\d+)/.exec(String(e.stack)) || [])[1] : null;
		const on = (() => { try { return place(); } catch { return '?'; } })();
		// (the steps were written as they came, but where nobody reads the editor's lines: a window's)
		const steps = H && H.window ? `\n  the steps:\n${journal.slice(-40).map((l) => `    ${l}`).join('\n')}` : '';
		const pic = lastPicture ? `; the display last read: ${lastPicture}` : '';
		return `e2e: fail: ${e && e.message ? e.message : String(e)}${line ? ` (line ${line - 1})` : ''}; after ${((now() - t0) / 1000).toFixed(1)} s, on ${on}${pic}${steps}`;
	} finally {
		globalThis.__scenario = outer || null;
	}
}
app.run = step('app.run', async (path, o = {}) => runScenario(path, o));
