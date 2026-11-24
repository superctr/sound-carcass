// The S-700 samplers' pages (the S-760, S-770, S-750 and SP-700): the volume's records as the unit keeps them in
// memory, each by its number, with no edit buffer between.  PERFORMANCE: a performance's 32 parts, and under a part
// its patch; PATCH: a patch, its keys as runs of partials over the key strip, and under a run its partial; PARTIAL:
// any partial of the volume.  A sample's own values (its points, its loops) are left to the unit's panel and screen.  What a model lacks (the S-770's extended performance, the
// SP-700's sub-samples) is left out.

import { h, live, watchStore, watchSignal, signal, picture, band, cell, line, stack, knob, select, toggle, num, choice, nameField, envelope, filterPlot, fader, activity, hslider, rangeBar } from './ui.js';
import { strips, across, COLUMN, mixerBox, keyStrip, drawKeys, partRows, slider, soundBox, bare } from './strips.js';
import { PART, KEY, tabOf, stripOf, partsFrame, partList, midiTable, splitsTable, muteSolo, openPart } from './parts.js';
import { noteName } from './map.js';
import { view } from './view.js';
import { platform } from './platform.js';
import { initCopy } from './head.js';
import { initData, hasInit } from './library.js';

const range = (n) => Array.from({ length: n }, (_, i) => i);
const LO = 21, HI = 108;

// ------------------------------------------------------------------ the records

// a kind of record: its entries' name in the map, the digits of its number, how many there are
const KINDS = { perf: ['Performance', 2, 64], ext: ['Extended Performance', 2, 64], patch: ['Patch', 3, 128], partial: ['Partial', 3, 256],
	sample: ['Sample', 3, 512] };
const WORD = { perf: 'performance', patch: 'patch', partial: 'partial', sample: 'sample' };
const num0 = (kind, n) => (kind === 'perf' ? `P${String(n + 1).padStart(2, '0')}` : String(n + 1).padStart(3, '0'));

// a record's leaf, or null where the model has no such record (or n is none)
function rec(ctx, kind, n) {
	if (n == null || n < 0 || n >= KINDS[kind][2])
		return null;
	const c = ctx.s7recs || (ctx.s7recs = new Map()), k = `${kind}:${n}`;
	if (!c.has(k)) {
		const [word, digits] = KINDS[kind], name = `${word} (${String(n + 1).padStart(digits, '0')})`;
		c.set(k, ctx.map.hasTop(name) ? ctx.map.top(name) : null);
	}
	return c.get(k);
}

// a record's name: 16 characters, a nibble pair each (bit 7 of one is not the name's); 7FH reads as a blank, and
// an unused record's name (7FH, blanks and the colon after its category) as none
function nameOf(S, at) {
	if (!at)
		return '';
	const b = S.leaf(at).bytes;
	let s = '';
	for (let i = 0; i < 16; i++) {
		const c = ((b[2 * i] << 4) | b[2 * i + 1]) & 0x7f;
		s += String.fromCharCode(c && c < 127 ? c : 32);
	}
	return blank(s) ? '' : s.replace(/\s+$/, '');
}
const blank = (name) => !name.replace(/[ :]/g, '');
// the names as a store of the name box's kind
const names = (S) => ({
	name: (at) => nameOf(S, at), bind: (at, fn) => S.bind(at, fn),
	// a name is its category (three characters), a colon, and twelve characters: one typed without the colon in
	// its place keeps the category it had (what is before a colon typed earlier is the category)
	setName(at, text) {
		const ps = S.map.block(at.id).params.slice(0, 16), was = nameOf(S, at).padEnd(16);
		const c = text.indexOf(':'), cat = c >= 0 && c <= 3 ? text.slice(0, c) : was.slice(0, 3), rest = c >= 0 && c <= 3 ? text.slice(c + 1) : text;
		const s = `${cat.padEnd(3).slice(0, 3)}:${rest.padEnd(12).slice(0, 12)}`;
		S.group(() => ps.forEach((p, i) => {
			const c = Math.max(32, Math.min(127, s.charCodeAt(i)));
			if (((S.get(at, p) & 127) % 127 || 32) !== c)
				S.set(at, p, c);
		}));
	},
});
const nameBox = (S, at) => nameField(names(S), at, 'Name', 16);

// what the editor is on: a performance, a patch and a partial by their numbers (state.s7)
const sel = (ctx) => ctx.state.s7 || (ctx.state.s7 = { perf: 0, patch: 0, partial: 0 });

// the names of every record of a kind read once, a record a request: what the lists choose from
async function readNames(ctx, kind) {
	const S = ctx.store, got = ctx.s7names || (ctx.s7names = {});
	if (got[kind] || !ctx.midi.connected())
		return;
	const todo = range(KINDS[kind][2]).map((n) => rec(ctx, kind, n)).filter((at) => at && !S.leaf(at).seen);
	for (let i = 0; i < todo.length; i++) {
		if (i % 16 === 0)
			ctx.status(`Reading the ${WORD[kind]}s’ names… (${i} of ${todo.length})`);
		if (!(await S.read(todo[i], 32)))
			return;
	}
	got[kind] = true;
}
// the records of a kind that have a name, and the one chosen whatever it has
const used = (ctx, kind, cur) => range(KINDS[kind][2]).filter((n) => { const at = rec(ctx, kind, n); return n === cur || (S_seen(ctx, at) && !blank(nameOf(ctx.store, at))); });
const S_seen = (ctx, at) => !!at && !!ctx.store.leaf(at).seen;
// a kind's records as a crumb's list: [{ pos, name, sel, go }]
const listOf = (ctx, kind, cur, go) => used(ctx, kind, cur).map((n) => ({ pos: num0(kind, n), name: nameOf(ctx.store, rec(ctx, kind, n)) || '—', sel: n === cur, go: () => go(n) }));
// A record chosen from the volume's records of its kind, in a browser with a filter: pick(n), n -1 for none where
// o.off; SHOW UNUSED lists the records without a name too, to start a new one
const filters = {};
async function pickRecord(ctx, e, kind, cur, pick, o = {}) {
	if (e && e.stopPropagation)
		e.stopPropagation();
	await readNames(ctx, kind);
	ctx.status('');
	const build = () => {
		const f = (filters[kind] || '').trim().toLowerCase();
		const rows = [...(o.off ? [{ n: -1, pos: '', name: 'OFF' }] : []), ...(filters.unused ? range(KINDS[kind][2]) : used(ctx, kind, cur)).map((n) => ({ n, pos: num0(kind, n), name: nameOf(ctx.store, rec(ctx, kind, n)) || '—' }))]
			.filter((r) => !f || r.name.toLowerCase().includes(f) || r.pos.toLowerCase().includes(f));
		return [h('h3', {}, o.title || `Choose the ${WORD[kind]}`),
			h('div', { class: 'grid', style: { margin: '8px 0' } },
				h('input', { type: 'text', placeholder: 'Filter: part of a name, or a number', value: filters[kind] || '', spellcheck: 'false', autofocus: true,
					oninput: (ev) => { filters[kind] = ev.value; d.update(); } }),
				h('span', { class: 'hint' }, `${used(ctx, kind, -1).length} ${WORD[kind]}s in the volume`),
				h('button', { class: filters.unused ? 'on' : null, title: 'List the unused ones too, to start a new one', onclick: () => { filters.unused = !filters.unused; d.update(); } }, 'SHOW UNUSED')),
			h('div', { class: 'wavelist' }, rows.map((r) => h('div', { class: 'it' + (r.n === cur ? ' sel' : ''), key: String(r.n), reveal: r.n === cur,
				onclick: () => { cur = r.n; d.close(); pick(r.n); } }, h('span', { class: 'n' }, r.pos), h('span', {}, r.name)))),
			h('div', { class: 'grid', style: { marginTop: '10px' } }, h('span', { style: { flex: 1 } }), h('button', { onclick: () => d.close() }, 'Close'))];
	};
	const d = view.dialog(build, { cls: 'wide' });
}
// a record's number and name in the mixer's name box, opening the list
const recBox = (ctx, kind, n, pick, o = {}) => soundBox(n < 0 ? '' : num0(kind, n), n < 0 ? 'OFF' : nameOf(ctx.store, rec(ctx, kind, n)) || '—', false,
	(e) => pickRecord(ctx, e, kind, n, pick, o), `Choose the ${WORD[kind]}`);

// ------------------------------------------------------------------ INIT and COPY FROM

// a record's bytes written whole, in DT1s of 128 bytes
async function writeRecord(ctx, at, bytes) {
	const S = ctx.store;
	S.apply(at.base, bytes, true);
	S.leaf(at).bytes.set(bytes);
	for (let i = 0; i < bytes.length; i += 128) {
		ctx.midi.dt1(at.base + i, bytes.slice(i, i + 128));
		await platform.sleep(40);
	}
}
// what a kind's record goes with: a performance's extension, where the model has one
const withExt = (kind) => (kind === 'perf' ? [kind, 'ext'] : [kind]);
const INIT_KINDS = { perf: 'PERFORMANCES', ext: 'EXTENDED PERFORMANCES', patch: 'PATCHES' };

// the head's buttons over the record chosen: INIT from the unit's own initial record, COPY FROM another of the volume's
function recordButtons(ctx, kind, n) {
	const what = `${WORD[kind]} ${num0(kind, n)}`;
	const sure = (how) => platform.confirm(`${how} ${what}${nameOf(ctx.store, rec(ctx, kind, n)) ? ` (${nameOf(ctx.store, rec(ctx, kind, n))})` : ''}? The unit’s memory is written at once.`);
	const init = async () => {
		if (!(await sure('Initialise')))
			return;
		for (const k of withExt(kind)) {
			const rows = await initData(ctx, INIT_KINDS[k]), at = rec(ctx, k, n);
			if (!rows || !at)
				continue;
			const bytes = [...rows[0][1]];
			// a patch's own Program Change # is its number, as the unit's Initialize leaves it (a nibble pair)
			if (k === 'patch')
				bytes.splice(32, 2, n >> 4, n & 15);
			await writeRecord(ctx, at, bytes);
		}
		ctx.status(`${what} initialised.`);
		ctx.reload();
	};
	const copy = (e) => pickRecord(ctx, e, kind, -1, async (from) => {
		if (from === n || !(await sure(`Copy ${WORD[kind]} ${num0(kind, from)} over`)))
			return;
		for (const k of withExt(kind)) {
			const a = rec(ctx, k, from), b = rec(ctx, k, n);
			if (!a || !b)
				continue;
			if (ctx.midi.connected() && !(await ctx.store.read(a))) {
				ctx.status('The unit did not answer.');
				return;
			}
			await writeRecord(ctx, b, [...ctx.store.leaf(a).bytes]);
		}
		ctx.status(`${WORD[kind]} ${num0(kind, from)} copied into ${what}.`);
		ctx.reload();
	}, { title: `Copy a ${WORD[kind]} into ${what}` });
	return initCopy(ctx, INIT_KINDS[kind], { init, copy, can: hasInit(ctx, INIT_KINDS[kind]) });
}

// the controls of a leaf, each null where the model has no such parameter
function kit(ctx, at) {
	const S = ctx.store, has = (n) => !!at && ctx.map.has(at.id, n);
	return {
		has,
		k: (n, label, o = {}) => (has(n) ? knob(S, at, n, { label, ...o }) : null),
		t: (n, label) => (has(n) ? toggle(S, at, n, { label }) : null),
		s: (n, label, o = {}) => (has(n) ? select(S, at, n, { label, ...o }) : null),
		// a switch, or a value box where the parameter's values have no names
		c: (n, label, o = {}) => (!has(n) ? null : S.param(at, n).fmt.labels ? choice(S, at, n, { label, ...o }) : num(S, at, n, { label, w: 44 })),
		v: (n, label, o = {}) => (has(n) ? num(S, at, n, { label, w: 52, ...o }) : null),
	};
}

// ------------------------------------------------------------------ a patch: its keys as runs of partials

// the patch's keys as runs: [{ lo, hi, partial }], the keys that play no partial left out
function runsOf(ctx, P) {
	const S = ctx.store, out = [];
	for (let k = LO; k <= HI; k++) {
		const p = S.get(P, `Partial Select Key # ${k}`), last = out[out.length - 1];
		if (p < 0)
			continue;
		if (last && last.partial === p && last.hi === k - 1)
			last.hi = k;
		else
			out.push({ lo: k, hi: k, partial: p });
	}
	return out;
}
const runAt = (runs, key) => runs.find((r) => key >= r.lo && key <= r.hi) || null;
const runPos = (r) => (r.lo === r.hi ? noteName(r.lo) : `${noteName(r.lo)}–${noteName(r.hi)}`);

// the keys chosen on SPLITS: [lowest, highest] (state.s7keys)
const keysChanged = signal();
function keySel(ctx) {
	const [a, b] = ctx.state.s7keys || [60, 60];
	return [Math.max(LO, Math.min(a, b)), Math.min(HI, Math.max(a, b))];
}
function chooseKeys(ctx, a, b) {
	ctx.state.s7keys = [a, b];
	keysChanged.emit();
}

// The key strip of a patch: its partials as runs over the keys, each named; an edge between two runs is dragged.
// On a patch's other pages a press on a run or a key chooses the key (go(key)), the chosen key's run outlined; on
// SPLITS (choose: true) the keys are chosen as on the XV-5080's split keys: a press on a run its keys, a press on a
// key that key, shift or a drag a range, the chosen keys outlined
function runStrip(ctx, P, cur, go, at, choose = false) {
	const S = ctx.store, H = 76, RH = 30, KY = RH + 2;
	let anchor = keySel(ctx)[0];
	const drag = (i) => {
		let was = null;
		return {
			down: () => { const r = runsOf(ctx, P); was = { a: r[i - 1], b: r[i] }; S.begin(); return true; },
			move: (e) => {
				if (!was || !e.cw)
					return;
				const k = Math.max(was.a.lo + 1, Math.min(was.b.hi, e.from + Math.round(e.x / e.cw)));
				for (let n = was.a.lo + 1; n <= was.b.hi; n++)
					for (const what of ['Partial Select', 'Assign Type'])
						S.set(P, `${what} Key # ${n}`, S.get(P, `${what} Key # ${n < k ? was.a.lo : was.b.hi}`));
			},
			up: () => { was = null; S.end(); if (choose) ctx.render(); },
		};
	};
	return keyStrip({ H, min: 14, lo: LO, hi: HI, focus: choose ? keySel(ctx)[0] : cur != null ? cur : 60, at, cls: 'runs',
		watch: [watchStore(S, P, (q) => !q || /^Partial Select/.test(q.name)), watchSignal(keysChanged)],
		paint: (g, from, to, X, cw, W) => {
			const runs = runsOf(ctx, P), here = cur != null ? runAt(runs, cur) : null;
			const vis = (r) => [Math.max(from, r.lo), Math.min(to, r.hi)];
			const keyAt = (e) => Math.max(from, Math.min(to, from + Math.floor(e.x / cw)));
			const out = choose ? { lo: keySel(ctx)[0], hi: keySel(ctx)[1] } : here;
			g.rect(0, 0, W, H, { rx: 3, fill: 'well' });
			runs.forEach((r, i) => {
				const [a, b] = vis(r);
				if (b < a)
					return;
				const x = X(a), w = (b - a + 1) * cw;
				g.rect(x + 0.5, 2, w - 1, RH - 4, { rx: 3, fill: i % 2 ? 'green' : 'accent', opacity: 0.8 });
				if (w > 70)
					g.text(x + 6, RH - 10, `${num0('partial', r.partial)} ${nameOf(S, rec(ctx, 'partial', r.partial))}`.slice(0, Math.floor(w / 6.4)), { size: 11, fill: 'white' });
			});
			drawKeys(g, from, to, X, cw, KY, H - KY - 2, { hit: (n) => !!out && n >= out.lo && n <= out.hi });
			if (out) {
				const [a, b] = vis(out);
				if (b >= a)
					g.rect(X(a), 0.5, (b - a + 1) * cw, H - 1, { rx: 3, fill: 'none', stroke: 'orange', width: 2 });
			}
			g.rect(0, 0, W, H, { fill: '#00000000', cursor: 'pointer' }).on = !choose ? { down: (e) => { go(keyAt(e)); return false; } } : {
				down: (e) => {
					const k = keyAt(e), r = e.y < KY ? runAt(runs, k) : null;
					if (r) {
						anchor = r.lo;
						chooseKeys(ctx, r.lo, r.hi);
						ctx.render();
						return false;
					}
					if (!e.shiftKey)
						anchor = k;
					chooseKeys(ctx, anchor, k);
					ctx.audition(k);
					return true;
				},
				move: (e) => chooseKeys(ctx, anchor, keyAt(e)),
				up: () => ctx.render(),
			};
			// the edge between two runs that touch, where it is in view
			runs.forEach((r, i) => {
				if (!i || runs[i - 1].hi !== r.lo - 1 || r.lo <= from || r.lo > to)
					return;
				const d = drag(i), on = { down: d.down, move: (e) => d.move({ ...e, from, cw }), up: d.up };
				g.rect(X(r.lo) - 3, 0, 6, RH, { rx: 2, fill: 'white', opacity: 0.85, cursor: 'ew-resize' }).on = on;
			});
		} });
}

const PATCH_SUBS = ['Patch', 'Splits', 'Control', KEY + 'Partial', KEY + 'SMT'];
const PATCH_TABS = [['Patch', 'PATCH'], ['Splits', 'SPLITS'], ['Control', 'CONTROL']];
const KEY_TABS = [['Partial', 'PARTIAL'], ['SMT', 'SMT']];

// A patch's frame: its crumb after `crumbs` and, on a key's pages, the run's partial; row 2 the key strip; keys(d)
// its runs as the sidebar's rows.  Its sub-pages are led by `pre` (a part's 'Part › '), a key's by KEY after it.
// o.list the patch's neighbours.
function patchFrame(ctx, sub, pre, crumbs, n, o = {}) {
	const S = ctx.store, st = ctx.state, T = tabOf(ctx), P = rec(ctx, 'patch', n);
	const tail = sub.slice(pre.length), onKey = tail.startsWith(KEY);
	if (onKey)
		T.s7key = tail.slice(KEY.length);
	else
		T.s7patch = tail;
	const runs = P ? runsOf(ctx, P) : [];
	// a key's pages on a key that plays a partial: the first that does, where the chosen one plays none
	if (onKey && runs.length && !runAt(runs, st.key))
		st.key = runs[0].lo;
	const here = onKey ? runAt(runs, st.key) : null;
	const keySub = () => pre + KEY + (KEY_TABS.some(([k]) => k === T.s7key) ? T.s7key : 'Partial');
	const goKey = (k, play = true) => {
		if (!runAt(runsOf(ctx, P), k))
			return;
		st.key = k;
		ctx.goto(st.mode, keySub());
		if (play)
			ctx.audition(k);
	};
	const partial = (r) => nameOf(S, rec(ctx, 'partial', r.partial)) || '—';
	const keys = (d) => runs.map((r) => ({ d, pos: runPos(r), name: partial(r), sel: r === here, go: () => goKey(r.lo) }));
	return {
		crumbs: [...crumbs, { pos: num0('patch', n), name: nameOf(S, P), sub: pre + (PATCH_TABS.some(([k]) => k === T.s7patch) ? T.s7patch : 'Patch'), list: o.list },
			...(here ? [{ pos: runPos(here), name: partial(here), sub: keySub(), list: () => keys(0) }] : [])],
		strip: P ? runStrip(ctx, P, onKey ? st.key : null, goKey, stripOf(`s7keys:${n}`), tail === 'Splits') : null,
		tabs: (onKey ? KEY_TABS.map(([k, l]) => [pre + KEY + k, l]) : PATCH_TABS.map(([k, l]) => [pre + k, l])),
		keys, all: false,
		heard: (note, ch, port) => { if (onKey && here && (note < here.lo || note > here.hi) && channelOf(ctx) === port * 16 + ch) goKey(note, false); },
	};
}

// the outputs a record goes to, by each of the unit's three output modes: the one in use is the unit's to say
const outputs = (K, w = 2 * COLUMN - 12) => stack(K.s('Output Assign (stereo+6outs)', 'Stereo + 6', { w }), K.s('Out Assign (8outs)', '8 outs', { w }), K.s('Output Assign (8outs)', '8 outs', { w }),
	K.s('Out Assign (4stereo)', '4 stereo', { w }), K.s('Output Assign', 'Output', { w }));

function buildPatch(ctx, tail, n, pre) {
	const S = ctx.store, st = ctx.state, P = rec(ctx, 'patch', n);
	if (!P)
		return [h('div', { class: 'hint' }, 'The part plays no patch: choose one in PARTS.')];
	const K = kit(ctx, P);
	if (tail.startsWith(KEY)) {
		const run = runAt(runsOf(ctx, P), st.key);
		if (!run)
			return [h('div', { class: 'hint' }, 'No key of the patch plays a partial: give its keys their partials in SPLITS.')];
		return buildPartial(ctx, tail.slice(KEY.length), run.partial);
	}
	if (tail === 'Splits') {
		// the chosen keys, edited together: the controls show the first, an edit goes to every one, as one step
		const [lo, hi] = keySel(ctx), chosen = range(hi - lo + 1).map((i) => lo + i);
		const key = (k) => `Partial Select Key # ${k}`;
		const assign = (v) => { S.group(() => chosen.forEach((k) => S.set(P, key(k), v))); ctx.render(true); };
		const own = (n) => (typeof n === 'object' ? n : S.param(P, `${n} Key # ${lo}`));
		const keys = { param: (at, n) => own(n), get: (at, n) => S.get(P, own(n)), text: (at, n) => S.text(P, own(n)), bind: (at, fn) => S.bind(P, fn),
			begin: () => S.begin(), end: () => S.end(),
			set: (at, n, v) => { const base = own(n).name.replace(/\d+$/, ''); S.group(() => chosen.forEach((k) => S.set(P, base + k, v))); } };
		const cur = S.get(P, key(lo)), mixed = chosen.some((k) => S.get(P, key(k)) !== cur);
		const list = live(watchStore(S, P, (q) => !q || /Key # \d+$/.test(q.name)), () => h('div', { class: 'list' }, runsOf(ctx, P).map((r) => {
			const on = r.lo === lo && r.hi === hi;
			return h('div', { class: 'k' + (on ? ' sel' : ''), reveal: on, onclick: () => { chooseKeys(ctx, r.lo, r.hi); ctx.render(); } },
				h('span', { class: 'nn' }, runPos(r)), h('span', {}, `${num0('partial', r.partial)} ${nameOf(S, rec(ctx, 'partial', r.partial))}`),
				h('span', { class: 'c' }, S.text(P, `Assign Type Key # ${r.lo}`)));
		})));
		return [h('div', { class: 'hint' }, 'On the keys above: press a key, shift-press another for a range, or drag across the keys; press a run for its keys; drag the edge between two runs to move the split.'),
			h('div', { class: 'split' },
				h('div', { class: 'section rkeys sruns' }, h('h3', {}, h('span', {}, 'RUNS')), list),
				h('div', { class: 'pane' },
					band(`KEYS ${lo === hi ? noteName(lo) : `${noteName(lo)}–${noteName(hi)} (${hi - lo + 1})`}`,
						cell(mixed ? 'Partial (several: the first key’s)' : 'Partial', recBox(ctx, 'partial', cur, assign, { off: true }),
							h('button', { class: 'cool', title: 'Give the chosen keys a partial: a new run over them', onclick: (e) => pickRecord(ctx, e, 'partial', cur, assign, { off: true }) }, 'ASSIGN PARTIAL…'),
							cur >= 0 ? h('button', { class: 'go', title: 'Edit the first chosen key’s partial', onclick: () => { st.key = lo; ctx.goto(st.mode, pre + KEY + 'Partial'); } }, 'EDIT') : null),
						cell('Play', select(keys, P, 'Assign Type', { label: 'Assign', w: 100 }))),
					h('div', { class: 'hint' }, chosen.length > 1 ? 'The controls show the first chosen key; an edit goes to every chosen key.'
						: 'Shift-press another key, or drag across the keys, to edit several at once.')))];
	}
	if (tail === 'Control') {
		const lfo = (src) => [K.k(`${src} LFO Rate Ctrl`, 'LFO rate'), K.k(`${src} LFO Pitch Depth`, 'LFO pitch'), K.k(`${src} LFO TVF Depth`, 'LFO TVF'),
			K.k(`${src} LFO TVA Depth`, 'LFO TVA'), K.k(`${src} LFO Pan Depth`, 'LFO pan')];
		return [band('BENDER', cell('Pitch', K.k('Bender Pitch Ctrl Up', 'Up'), K.k('Bender Pitch Ctrl Down', 'Down')), cell('Level', K.k('Bender TVF Ctrl', 'TVF'), K.k('Bender TVA Ctrl', 'TVA'))),
			band('AFTERTOUCH', cell('Level', K.k('After Touch Pitch Ctrl', 'Pitch'), K.k('After Touch TVF Ctrl', 'TVF'), K.k('After Touch TVA Ctrl', 'TVA')), cell('LFO', lfo('After Touch'))),
			band('MODULATION', cell('LFO', lfo('Modulation'))),
			band('CONTROLLER', cell('Source', K.s('Controller Select', 'Controller', { w: 2 * COLUMN - 12 })),
				cell('Level', K.k('Controller Pitch Ctrl', 'Pitch'), K.k('Controller TVF Ctrl', 'TVF'), K.k('Controller TVA Ctrl', 'TVA')), cell('LFO', lfo('Controller')))];
	}
	return [band('PATCH', cell('Name', nameBox(S, P)), recordButtons(ctx, 'patch', n)),
		band('MASTER',
			line(cell('Output', K.k('Patch Level', 'Level'), K.k('Total Panning', 'Pan'), K.k('Stereo MIX Level', 'Stereo mix')), cell('Outputs', outputs(K)),
				cell('Tune', K.v('Octave Shift', 'Octave'), K.k('Coarse Tune', 'Coarse'), K.k('Fine Tune', 'Fine')), cell('Voice', K.t('Priority', 'Priority'), K.k('Analog Feel', 'Analog feel'))),
			line(cell('Offsets', K.k('Cutoff Offset', 'Cutoff'), K.k('TVF Resonance Offset', 'Resonance'), K.k('Velocity Sensitivity Offset', 'Velocity'),
				K.k('TVA Attack Offset', 'Attack'), K.k('TVA Release Offset', 'Release')),
			cell('Sample mix', K.c('SMT Ctrl Select', 'Control'), K.k('SMT Ctrl Sensitivity', 'Sens')),
			cell('Play', K.t('One Shot Mode', 'One shot'), K.v('Program Change #', 'Program'))))];
}

// what a patch's pages read: itself, the names of its keys' partials and, on a key's pages, the key's partial
function readsPatch(ctx, tail, n) {
	const P = rec(ctx, 'patch', n);
	if (!P)
		return [];
	const partials = () => [...new Set(runsOf(ctx, P).map((r) => r.partial))].map((p) => rec(ctx, 'partial', p)).filter(Boolean);
	return [P, () => partials().map((at) => ({ at, n: 32 })),
		() => { const run = tail.startsWith(KEY) ? runAt(runsOf(ctx, P), ctx.state.key) || runsOf(ctx, P)[0] : null; return run ? readsPartial(ctx, run.partial) : []; },
		...(tail === 'Splits' ? [{ task: () => readNames(ctx, 'partial') }] : [])];
}

// ------------------------------------------------------------------ a partial

// one item's groups as strips side by side: [[heading, columns, [group...]]], the nth group of every strip in one
// row, so each starts at the same height and every strip ends with the tallest
function groupStrips(cols) {
	const n = Math.max(...cols.map(([, , g]) => g.length));
	const w = (c) => c * COLUMN + 24;
	const at = (r, i) => `${r === n - 1 ? ' last' : ''}${i === cols.length - 1 ? '' : ' gap'}`;
	return h('div', { class: 'vgrid gstrips', style: { gridTemplateColumns: cols.map(([, c]) => `${w(c)}px`).join(' ') } },
		cols.map(([head], i) => h('div', { class: `gs head${at(-1, i)}` }, head)),
		range(n).map((r) => cols.map(([, , g], i) => h('div', { class: `gs${at(r, i)}${g[r] && g[r].pair ? ' pair' : ''}` }, g[r] ? g[r].pair || g[r] : null))));
}
// a group: its title (and the tools its picture brings), its controls each in its columns ([control, columns])
const grp = (t, ...ks) => {
	ks = ks.filter((x) => x && x[0]);
	const tools = ks.map(([k]) => k && k.tools).find(Boolean) || null;
	return h('div', { class: 'cell' }, h('div', { class: 't' }, h('span', {}, t), tools),
		h('div', { class: 'cg' }, ks.map(([k, c = 1]) => h('div', { class: 'vc', style: { width: `${c * COLUMN}px` } }, k.heading ? bare(k)[0] : k))));
};
// two groups in one row, a divider between them
const pair = (a, b) => ({ pair: [a, b] });

// the LFO's shape: three and a half cycles of its form, flat until its delay
function lfoShape(S, at, w) {
	const H = 80, pad = 6;
	const wave = (form, ph) => {
		const f = ph - Math.floor(ph);
		switch (form) {
		case 'SIN': return Math.sin(2 * Math.PI * f);
		case 'TRI': return f < 0.25 ? 4 * f : f < 0.75 ? 2 - 4 * f : 4 * f - 4;
		case 'SAW+': return 2 * f - 1;
		case 'SAW-': return 1 - 2 * f;
		case 'SQU': return f < 0.5 ? 1 : -1;
		case 'RND': return Math.sin(Math.floor(ph * 2) * 12.9898 + 78.233) * 43758.5453 % 1;
		case 'BEND+': return 1 - 2 * (1 - Math.min(ph, 1)) ** 2;
		case 'BEND-': return -1 + 2 * (1 - Math.min(ph, 1)) ** 2;
		default: return 0;
		}
	};
	return picture({ w, h: H, cls: 'env', watch: watchStore(S, at, (q) => !q || /^LFO/.test(q.name)), draw: (g) => {
		const form = S.text(at, 'LFO Wave Form'), span = w - 2 * pad, delay = S.get(at, 'LFO Delay') * span * 0.35 / 127, amp = (H / 2 - pad) * 0.8;
		const d = [];
		for (let x = 0; x <= span; x++)
			d.push(`${pad + x},${(H / 2 - (x < delay ? 0 : wave(form, (x - delay) / span * 3.5)) * amp).toFixed(1)}`);
		g.line(pad, H / 2, w - pad, H / 2, { stroke: 'line2', dash: '3,3' });
		if (delay > 0)
			g.line(pad + delay, 3, pad + delay, H - 3, { stroke: 'dim', dash: '2,3' });
		g.path('M' + d.join(' L'), { fill: 'none', stroke: 'accent', width: 1.6 });
	} });
}

const SMT_NAMES = (i) => ({ lower: `Slot ${i} SMT Vel Lower`, upper: `Slot ${i} SMT Vel Upper`, fadeLower: `Slot ${i} SMT Lower Fade Width`, fadeUpper: `Slot ${i} SMT Upper Fade Width` });

function buildPartial(ctx, tab, n) {
	const S = ctx.store, A = rec(ctx, 'partial', n);
	if (!A)
		return [h('div', { class: 'hint' }, 'No partial.')];
	const K = kit(ctx, A);
	if (tab === 'SMT') {
		const slot = (i) => S.get(A, `Slot ${i + 1} Sample Select`);
		const items = range(4).map((i) => ({ label: `SMT ${i + 1}`, on: slot(i) >= 0 }));
		return [strips(items, [
			['Sample', null, (i) => [[live(watchStore(S, A, (q) => !q || q.name === `Slot ${i + 1} Sample Select`), () =>
				recBox(ctx, 'sample', slot(i), (v) => { S.set(A, `Slot ${i + 1} Sample Select`, v); ctx.render(true); }, { off: true })), 3, true],
			[K.t(`Slot ${i + 1} Sub-Sample Parameter enable`, 'Sub-sample')]]],
			['Output · tune', null, (i) => [[K.k(`Slot ${i + 1} Level`, 'Level')], [K.k(`Slot ${i + 1} Panning`, 'Pan')], [K.k(`Slot ${i + 1} Coarse Tune`, 'Coarse')], [K.k(`Slot ${i + 1} Fine Tune`, 'Fine')]]],
			['Pitch', null, (i) => [[K.k(`Slot ${i + 1} Pitch KF`, 'Pitch KF')]]],
			['Velocity', null, (i) => [[K.v(`Slot ${i + 1} SMT Vel Lower`, 'Lower', { w: 44 })], [K.v(`Slot ${i + 1} SMT Vel Upper`, 'Upper', { w: 44 })],
				[K.v(`Slot ${i + 1} SMT Lower Fade Width`, 'Fade lo', { w: 44 })], [K.v(`Slot ${i + 1} SMT Upper Fade Width`, 'Fade hi', { w: 44 })]]],
			['Velocity range', null, (i) => [[rangeBar(S, A, SMT_NAMES(i + 1)), 4]]],
		])];
	}
	const W6 = across(6), W4 = across(4), W3 = across(3);
	const tvfEnv = envelope(S, A, ['TVF Time 1', 'TVF Time 2', 'TVF Time 3', 'TVF Time 4 (R)'], ['TVF Level 0,4', 'TVF Level 1', 'TVF Level 2', 'TVF Level 3 (S)', 'TVF Level 0,4'], { w: W6 });
	const tvaEnv = envelope(S, A, ['TVA Time 1', 'TVA Time 2', 'TVA Time 3', 'TVA Time 4 (R)'], [null, 'TVA Level 1', 'TVA Level 2', 'TVA Level 3 (S)', null], { w: W6, color: 'green' });
	const response = filterPlot(S, A, { type: 'TVF Filter Mode', cutoff: 'TVF Cutoff', resonance: 'TVF Resonance' }, { w: W3 });
	return [groupStrips([
		['COMMON', 2, [
			grp('Name', [nameBox(S, A), 2]),
			grp('Output', [K.k('Partial Level', 'Level')], [K.k('Panning', 'Pan')]),
			grp('Tune', [K.k('Coarse Tune', 'Coarse')], [K.k('Fine Tune', 'Fine')]),
			grp('Outputs', [outputs(K), 2]),
			grp('Sample mix', [K.t('SMT Velocity Ctrl', 'By velocity')], [K.k('Stereo MIX Level', 'Stereo mix')]),
		]],
		['TVF', 6, [
			pair(grp('Filter', [K.c('TVF Filter Mode', 'Mode')], [K.k('TVF Cutoff', 'Cutoff')], [K.k('TVF Resonance', 'Resonance')]),
				grp('Cutoff velocity', [K.c('TVF Velocity Curve Type', 'Curve')], [K.k('TVF Velocity Curve Ratio', 'Ratio')], [K.k('TVF Cutoff Velocity Sensitivity', 'Sens')])),
			pair(grp('Response', [response, 3]),
				grp('Key follow', [K.v('TVF KF Point', 'Point')], [K.k('TVF Cutoff KF', 'Cutoff KF')], [K.k('ENV Depth KF', 'Depth KF')])),
			pair(grp('Envelope', [K.k('ENV TVF Depth', 'TVF depth')], [K.k('ENV Pitch Depth', 'Pitch depth')]),
				grp('Times', [K.k('TVF Time Velocity Sensitivity', 'Velocity')], [K.k('TVF Release Velocity Sensitivity', 'Release vel')], [K.k('ENV Time KF', 'Time KF')])),
			grp('Envelope', [tvfEnv, 6]),
		]],
		['TVA', 6, [
			grp('Velocity', [K.c('TVA Velocity Curve Type', 'Curve')], [K.k('TVA Velocity Curve Ratio', 'Ratio')], [K.k('TVA Time Velocity Sensitivity', 'Time sens')],
				[K.k('TVA Release Velocity Sensitivity', 'Release vel')]),
			grp('Key follow', [K.v('TVA KF Point', 'Point')], [K.k('TVA Level KF', 'Level KF')], [K.k('TVA ENV Time KF', 'Time KF')]),
			null,
			grp('Envelope', [tvaEnv, 6]),
		]],
		['LFO', 4, [
			grp('LFO', [K.s('LFO Wave Form', 'Form', { w: COLUMN - 8 })], [K.t('LFO Key Sync', 'Key sync')], [K.k('LFO Rate', 'Rate')], [K.k('LFO Detune', 'Detune')]),
			grp('Waveform', [lfoShape(S, A, W4), 4]),
			grp('Delay', [K.k('LFO Delay', 'Delay')], [K.k('LFO Delay KF', 'Delay KF')]),
			grp('Depth', [K.k('LFO Pitch Mod Depth', 'Pitch')], [K.k('LFO TVF Mod Depth', 'TVF')], [K.k('LFO TVA Mod Depth', 'TVA')], [K.k('LFO Pan Mod Depth', 'Pan')]),
		]],
	])];
}

// what a partial's pages read: itself and the names of its samples
function readsPartial(ctx, n) {
	const S = ctx.store, A = rec(ctx, 'partial', n);
	if (!A)
		return [];
	return [A, () => range(4).map((i) => rec(ctx, 'sample', S.get(A, `Slot ${i + 1} Sample Select`))).filter(Boolean).map((at) => ({ at, n: 32 }))];
}

// ------------------------------------------------------------------ a performance

const perfAt = (ctx) => rec(ctx, 'perf', sel(ctx).perf);
const extAt = (ctx) => rec(ctx, 'ext', sel(ctx).perf);
const partPatch = (ctx, p) => ctx.store.get(perfAt(ctx), `Part ${p + 1} Patch Select`);
const hasEq = (ctx) => !!extAt(ctx) && ctx.map.has(extAt(ctx).id, 'EQ 1 High Gain');
const choosePerf = (ctx, n) => { sel(ctx).perf = n; ctx.goto('PERFORMANCE'); };

// the channel the keyboard plays: a performance's chosen part's; a patch's where a part of the performance plays it
function channelOf(ctx) {
	const S = ctx.store, st = ctx.state, P = perfAt(ctx);
	const ch = (p) => S.get(P, `Part ${p + 1} MIDI Ch`);
	if (st.mode === 'PERFORMANCE')
		return ch(Math.min(31, st.part || 0));
	if (st.mode === 'PATCH') {
		const p = range(32).find((i) => partPatch(ctx, i) === sel(ctx).patch);
		return p != null ? ch(p) : 0;
	}
	return 0;
}

// the performance's parts as parts.js lays them out
function perfParts(ctx) {
	const S = ctx.store, st = ctx.state, P = perfAt(ctx), X = extAt(ctx), C = ctx.channels;
	const N = (p, n) => `Part ${p + 1} ${n}`;
	const xhas = (n) => !!X && ctx.map.has(X.id, n);
	const patch = (p) => S.get(P, N(p, 'Patch Select'));
	const chan = (p) => C.at(0, S.get(P, N(p, 'MIDI Ch')));
	const flag = (n) => (xhas(`${n} Part 1`) ? (p) => ({ on: !!S.get(X, `${n} Part ${p + 1}`), toggle: () => S.set(X, `${n} Part ${p + 1}`, S.get(X, `${n} Part ${p + 1}`) ? 0 : 1) }) : null);
	const edit = (p) => {
		st.part = p;
		const want = PART + (tabOf(ctx).s7patch || 'Patch');
		ctx.goto('PERFORMANCE', PATCH_SUBS.map((s) => PART + s).includes(want) ? want : PART + 'Patch');
	};
	const col = (n, t, w, o) => ({ t, w, cell: (p) => slider(S, P, N(p.n, n), o) });
	const xcol = (n, t, w) => (xhas(N(0, n)) ? { t, w, cell: (p) => slider(S, X, N(p.n, n)) } : null);
	return {
		S, parts: range(32), at: () => P, C, chan: (p) => (patch(p) >= 0 ? chan(p) : null),
		info: (p) => {
			const n = patch(p);
			return { n: String(p + 1), ch: `CH ${S.get(P, N(p, 'MIDI Ch')) + 1}`, bank: n < 0 ? '' : `PATCH ${num0('patch', n)}`, name: n < 0 ? '' : nameOf(S, rec(ctx, 'patch', n)), rhythm: false, used: n >= 0 };
		},
		watch: (p) => (cb) => {
			watchStore(S, P, (q) => !q || q.name === N(p, 'Patch Select') || q.name === N(p, 'MIDI Ch'))(cb);
			if (patch(p) >= 0)
				watchStore(S, rec(ctx, 'patch', patch(p)), (q) => !q || /^Patch Name/.test(q.name))(cb);
		},
		pick: (p, e) => { st.part = p; pickRecord(ctx, e, 'patch', patch(p), (v) => { S.set(P, N(p, 'Patch Select'), v); ctx.render(true); }, { off: true }); },
		edit, canEdit: (p) => patch(p) >= 0,
		set: { pos: num0('perf', sel(ctx).perf), name: nameOf(S, P), list: () => listOf(ctx, 'perf', sel(ctx).perf, (n) => choosePerf(ctx, n)) },
		tops: [['Performance', 'PERFORMANCE'], ['Parts', 'PARTS'], ['MIDI', 'MIDI'], ['Splits', 'SPLITS']],
		sound: (sub, crumbs, o) => patchFrame(ctx, sub, PART, crumbs, patch(st.part), { list: o && o.list }),
		cols: (H) => [{ t: 'Ch', w: 72, cell: (p) => select(S, P, N(p.n, 'MIDI Ch'), { label: '' }) }, H.sound, col('Level', 'Level', 120), xcol('Panning', 'Pan', 100),
			H.bend, H.meter, xhas(N(0, 'Output Assign')) ? { t: 'Output', w: 88, cell: (p) => select(S, X, N(p.n, 'Output Assign'), { label: '' }) } : null],
		mute: flag('Part Mute'), solo: flag('Part Solo'),
		body: (p) => ({
			MIDI: () => [cell('Receive', toggle(S, P, N(p, 'MIDI Ch Switch'), { label: 'On' }), select(S, P, N(p, 'MIDI Ch'), { label: 'Channel', w: 60 }))],
			OUTPUT: () => [cell('Output', knob(S, P, N(p, 'Level'), { label: 'Level' }), xhas(N(p, 'Panning')) ? knob(S, X, N(p, 'Panning'), { label: 'Pan' }) : null,
				xhas(N(p, 'Output Assign')) ? select(S, X, N(p, 'Output Assign'), { label: 'Output', w: 88 }) : null)],
		}),
		midi: [{ q: (p) => S.param(P, N(p, 'MIDI Ch')), label: 'Channel', at: () => P }, { q: (p) => S.param(P, N(p, 'MIDI Ch Switch')), label: 'Receive', at: () => P }],
		split: { names: (p) => ({ lower: N(p, 'Zone Range Lower'), upper: N(p, 'Zone Range Upper'), fadeLower: N(p, 'Zone Fade Width Lower'), fadeUpper: N(p, 'Zone Fade Width Upper') }) },
	};
}

// what each MIDI channel receives, a channel a row: the performance's switches by channel
const CH_SWITCHES = [['Program Change Switch', 'Program'], ['Pitch Bender & Bend Range Switch', 'Bend'], ['Modulation Switch', 'Mod'], ['Hold Pedal Switch', 'Hold'],
	['Phase Lock Switch', 'Phase lock'], ['MIDI Volume Switch', 'Volume'], ['After Touch Switch', 'Aftertouch'], ['After Touch Mode', 'AT mode'], ['Velocity Curve Type', 'Vel curve'],
	['Pan Switch', 'Pan'], ['Part Mode', 'Part mode']];
function channelTable(ctx) {
	const S = ctx.store, P = perfAt(ctx), X = extAt(ctx);
	const where = (n) => (ctx.map.has(P.id, `${n} Ch 1`) ? P : X && ctx.map.has(X.id, `${n} Ch 1`) ? X : null);
	const cols = [{ t: 'Channel', w: 72, cell: (r) => h('span', { class: 'pno' }, String(r.n + 1)) },
		...CH_SWITCHES.filter(([n]) => where(n)).map(([n, label]) => {
			const at = where(n), q = (c) => S.param(at, `${n} Ch ${c + 1}`), two = /^OFF$/.test((q(0).fmt.labels || [])[0] || '');
			return { t: label, w: two ? 72 : 110, cls: 'tc', tip: n,
				head: two ? h('span', { class: 'colsw', title: `${n}: set or clear the column`, onclick: () => {
					const on = range(16).some((c) => !S.get(at, q(c)));
					S.group(() => range(16).forEach((c) => S.set(at, q(c), on ? 1 : 0)));
				} }, label) : null,
				cell: (r) => (two ? toggle(S, at, q(r.n), { label: '' }) : select(S, at, q(r.n), { label: '' })) };
		})];
	return partRows(cols, range(16).map((c) => ({ key: c, n: c })), {}, { fixed: true, cls: 'midi' });
}

const PERF_PAGES = {
	Performance: (ctx) => {
		const S = ctx.store, P = perfAt(ctx), n = range(32).filter((p) => partPatch(ctx, p) >= 0).length;
		return [band('PERFORMANCE', cell('Name', nameBox(S, P)), recordButtons(ctx, 'perf', sel(ctx).perf)),
			band('MASTER', cell('Parts', h('div', { class: 'hint' }, `${n} of 32 parts play a patch. The unit plays the performance chosen on its own Perform page: choose this one there to hear it.`)))];
	},
	Parts: (ctx) => partList(ctx, 'PERFORMANCE', perfParts(ctx)),
	// the parts' channels beside what each channel receives
	MIDI: (ctx) => [h('div', { class: 'tables' }, midiTable(ctx, perfParts(ctx)), channelTable(ctx))],
	Splits: (ctx) => splitsTable(ctx, perfParts(ctx)),
	Mixer: (ctx) => {
		const S = ctx.store, st = ctx.state, P = perfAt(ctx), X = extAt(ctx), C = ctx.channels, D = perfParts(ctx);
		const N = (p, n) => `Part ${p + 1} ${n}`;
		return [mixerBox(range(32).map((p) => {
			const i = D.info(p);
			const name = live(D.watch(p), () => { const x = D.info(p); return h('div', { class: 'pname', title: 'Click to choose the part’s patch', onclick: (e) => D.pick(p, e) },
				h('small', {}, x.bank || '—'), x.name || '(no patch)'); });
			const levels = live(watchStore(S, P, (q) => !q || q.name === N(p, 'MIDI Ch')), () => {
				const cat = C.at(0, S.get(P, N(p, 'MIDI Ch')));
				return h('div', { class: 'levels' }, h('div', { class: 'grow' }, h('div', { class: 'pair' },
					fader(S, P, N(p, 'Level'), { label: 'Vol', h: 80, fill: true }), fader(C, cat, 'Expression', { label: 'Exp', h: 80, fill: true, color: 'green-dim' }), activity(C, cat))),
				hslider(C, cat, 'Bend', { label: '', w: 80, spring: 8192, title: `Pitch bend, channel ${cat.ch + 1}` }));
			});
			return h('div', { class: `strip${st.part === p ? ' sel' : ''}${i.used ? '' : ' idle'}`, onclick: () => { if (st.part !== p) { st.part = p; ctx.render(); } } },
				h('div', { class: 'head' }, `PART ${p + 1}`), name,
				select(S, P, N(p, 'MIDI Ch'), { label: '', labels: (t) => `Channel ${t}` }),
				X && ctx.map.has(X.id, N(p, 'Panning')) ? h('div', { class: 'opt' }, knob(S, X, N(p, 'Panning'), { label: 'PAN', size: 12 })) : null,
				X && ctx.map.has(X.id, N(p, 'Output Assign')) ? select(S, X, N(p, 'Output Assign'), { label: '' }) : null,
				levels, muteSolo(ctx, D, p),
				h('div', { class: 'eb' }, h('button', { title: 'PARTS, this part’s row open', onclick: (e) => { e.stopPropagation(); openPart(ctx, 'PERFORMANCE', p); } }, 'PART'),
					h('button', { title: 'Edit the part’s patch', disabled: !i.used, onclick: (e) => { e.stopPropagation(); D.edit(p); } }, 'EDIT')));
		}))];
	},
	EQ: (ctx) => {
		const K = kit(ctx, extAt(ctx));
		return [strips(range(8).map((i) => ({ label: `EQ ${i + 1}` })), [
			['High', null, (i) => [[K.k(`EQ ${i + 1} High Gain`, 'Gain')], [K.s(`EQ ${i + 1} High Frequency`, 'Freq', { w: COLUMN - 8 })]]],
			['Low', null, (i) => [[K.k(`EQ ${i + 1} Low Gain`, 'Gain')], [K.s(`EQ ${i + 1} Low Frequency`, 'Freq', { w: COLUMN - 8 })]]],
		], { cols: 2 })];
	},
};
const perfSubs = (ctx) => ['Performance', 'Parts', 'MIDI', 'Splits', 'Mixer', ...(hasEq(ctx) ? ['EQ'] : [])];

export const s7PerfPage = {
	nav: null,
	first: 'Parts',
	navOf(ctx) {
		if (ctx.state.part > 31)
			ctx.state.part = 0;
		return [['PERFORMANCE', perfSubs(ctx)], ['PART', PATCH_SUBS.map((s) => PART + s)]];
	},
	over: (ctx) => [['Mixer', 'MIXER'], ...(hasEq(ctx) ? [['EQ', 'EQ']] : [])],
	frame(ctx, sub) { return partsFrame(ctx, 'PERFORMANCE', sub, perfParts(ctx)); },
	build(ctx) {
		const sub = ctx.state.sub.PERFORMANCE || 'Parts';
		if (sub.startsWith(PART))
			return buildPatch(ctx, sub.slice(PART.length), partPatch(ctx, ctx.state.part), PART);
		return (PERF_PAGES[sub] || PERF_PAGES.Parts)(ctx);
	},
	reads(ctx) {
		const sub = ctx.state.sub.PERFORMANCE || 'Parts', P = perfAt(ctx), X = extAt(ctx);
		const patches = () => [...new Set(range(32).map((p) => partPatch(ctx, p)).filter((n) => n >= 0))].map((n) => ({ at: rec(ctx, 'patch', n), n: 32 }));
		return [P, X, patches, { task: () => readNames(ctx, 'perf') }, { task: () => readNames(ctx, 'patch') },
			() => (sub.startsWith(PART) ? readsPatch(ctx, sub.slice(PART.length), partPatch(ctx, ctx.state.part)) : [])].filter(Boolean);
	},
	title(ctx) { return nameOf(ctx.store, perfAt(ctx)); },
	namePick: (ctx) => ({ title: 'Choose the performance', run: () => pickRecord(ctx, null, 'perf', sel(ctx).perf, (n) => choosePerf(ctx, n)) }),
	channel: channelOf,
};

// ------------------------------------------------------------------ PATCH, PARTIAL: any one of the volume

const choosePatch = (ctx) => (k) => { sel(ctx).patch = k; ctx.goto('PATCH'); };
export const s7PatchPage = {
	nav: [['PATCH', PATCH_SUBS]],
	first: 'Patch',
	frame(ctx, sub) {
		const n = sel(ctx).patch;
		const F = patchFrame(ctx, sub, '', [], n, { list: () => listOf(ctx, 'patch', n, choosePatch(ctx)) });
		const c = F.crumbs[0];
		// the sidebar: the volume's patches, the chosen one's runs under it
		return { ...F, tree: () => listOf(ctx, 'patch', n, choosePatch(ctx)).flatMap((r) => (r.sel
			? [{ d: 0, pos: c.pos, name: c.name || '—', sel: !sub.startsWith(KEY), open: true, go: () => ctx.goto('PATCH', c.sub) }, ...F.keys(1)]
			: [{ d: 0, pos: r.pos, name: r.name, open: false, go: r.go }])) };
	},
	build(ctx) { return buildPatch(ctx, ctx.state.sub.PATCH || 'Patch', sel(ctx).patch, ''); },
	reads(ctx) { return [...readsPatch(ctx, ctx.state.sub.PATCH || 'Patch', sel(ctx).patch), perfAt(ctx), { task: () => readNames(ctx, 'patch') }]; },
	title(ctx) { return nameOf(ctx.store, rec(ctx, 'patch', sel(ctx).patch)); },
	namePick: (ctx) => ({ title: 'Choose the patch', run: () => pickRecord(ctx, null, 'patch', sel(ctx).patch, choosePatch(ctx)) }),
	channel: channelOf,
};

// a kind's records as the sidebar's rows, the chosen one's pages under tabs
function recFrame(ctx, kind, mode, sub, tabs) {
	const n = sel(ctx)[kind], S = ctx.store;
	const go = (k) => { sel(ctx)[kind] = k; ctx.goto(mode); };
	const list = () => listOf(ctx, kind, n, go);
	return { crumbs: [{ pos: num0(kind, n), name: nameOf(S, rec(ctx, kind, n)), sub: tabs ? tabs[0][0] : sub, list }], strip: null, tabs,
		tree: () => list().map((r) => ({ d: 0, pos: r.pos, name: r.name, sel: r.sel, go: r.go })), all: false };
}

export const s7PartialPage = {
	nav: [['PARTIAL', ['Partial', 'SMT']]],
	first: 'Partial',
	frame(ctx, sub) { return recFrame(ctx, 'partial', 'PARTIAL', sub, [['Partial', 'PARTIAL'], ['SMT', 'SMT']]); },
	build(ctx) { return buildPartial(ctx, ctx.state.sub.PARTIAL || 'Partial', sel(ctx).partial); },
	reads(ctx) { return [...readsPartial(ctx, sel(ctx).partial), { task: () => readNames(ctx, 'partial') }]; },
	title(ctx) { return nameOf(ctx.store, rec(ctx, 'partial', sel(ctx).partial)); },
	namePick: (ctx) => ({ title: 'Choose the partial', run: () => pickRecord(ctx, null, 'partial', sel(ctx).partial, (k) => { sel(ctx).partial = k; ctx.goto('PARTIAL'); }) }),
	channel: channelOf,
};
