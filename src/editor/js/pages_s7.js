// The S-700 samplers' pages (the S-760, S-770, S-750 and SP-700): the volume's records as the unit keeps them in
// memory, each by its number, with no edit buffer between.  PERFORMANCE: a performance's 32 parts, and under a part
// its patch; PATCH: a patch, its keys as runs of partials over the key strip, its own page and under a run its partial
// on the tone page (tone_s7.js); PARTIAL: any partial of the volume on the tone page.  A sample's own values (its
// points, its loops) are left to the unit's panel and screen.  What a model lacks (the S-770's extended performance,
// the SP-700's sub-samples) is left out.

import { h, live, watchStore, watchSignal, signal, cell, stack, knob, select, toggle, nameField, fader, activity, hslider } from './ui.js';
import { strips, COLUMN, mixerBox, keyStrip, drawKeys, partRows, slider, soundBox } from './strips.js';
import { PART, KEY, tabOf, stripOf, partsFrame, partList, midiTable, splitsTable, muteSolo, openPart, setTab, partBoxes, partsViews } from './parts.js';
import { noteName } from './map.js';
import { view } from './view.js';
import { platform } from './platform.js';
import { soundTools } from './head.js';
import { initData, hasInit } from './library.js';
import { keyTakers } from './tonepage.js';
import { blockCrumb } from './tonekit.js';
import { S7_BLOCKS, s7Partial, s7PatchOwn, partialCarry, runLifter } from './tone_s7.js';

const range = (n) => Array.from({ length: n }, (_, i) => i);
const LO = 21, HI = 108;

// ------------------------------------------------------------------ the records

// a kind of record: its entries' name in the map, the digits of its number, how many there are
const KINDS = { perf: ['Performance', 2, 64], ext: ['Extended Performance', 2, 64], patch: ['Patch', 3, 128], partial: ['Partial', 3, 256],
	sample: ['Sample', 3, 512] };
const WORD = { perf: 'performance', patch: 'patch', partial: 'partial', sample: 'sample' };
const WORDS = { perf: 'performances', patch: 'patches', partial: 'partials', sample: 'samples' };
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

// The names of every record of a kind read once, a record a request: what the lists choose from.  One pass of a kind
// at a time, which a second asker joins (alive() whether it still wants it, step() told as names come); the pass ends
// early once none does, and a record that did not answer is not asked again.  -> whether every name has been asked for
function readNames(ctx, kind, alive = () => true, step = null) {
	const S = ctx.store, got = ctx.s7names || (ctx.s7names = {}), scans = ctx.s7scans || (ctx.s7scans = {});
	const failed = ctx.s7failed || (ctx.s7failed = new Set());
	if (got[kind] || !ctx.midi.connected())
		return Promise.resolve(true);
	const run = scans[kind] || (scans[kind] = { alive: [], step: [], p: null });
	run.alive.push(alive);
	if (step)
		run.step.push(step);
	if (!run.p)
		run.p = (async () => {
			const todo = range(KINDS[kind][2]).map((n) => rec(ctx, kind, n)).filter((at) => at && !S.leaf(at).seen && !failed.has(at.base));
			for (let i = 0; i < todo.length; i++) {
				if (!run.alive.some((f) => f()))
					return false;
				if (i % 16 === 0) {
					ctx.status(`Reading the ${WORDS[kind]}’ names… (${i} of ${todo.length})`);
					run.step.forEach((f) => f());
				}
				if (!(await S.read(todo[i], 32)))
					failed.add(todo[i].base);
			}
			got[kind] = true;
			return true;
		})().finally(() => {
			delete scans[kind];
			ctx.status('');
		});
	return run.p;
}
// Every named patch's key assignments read, a patch a request, after the patches' names: what tells where else a
// partial is played.  A patch read whole, or its keys once, is not asked again; the pass stops where alive() says
// the page no longer wants it (a picker opened, another page), and goes on from there the next time.  -> whether every
// named patch's keys are known
const KEY_NAMES = range(HI - LO + 1).map((i) => `Partial Select Key # ${LO + i}`);
async function readKeys(ctx, alive) {
	const S = ctx.store, done = ctx.s7keys || (ctx.s7keys = new Set()), failed = ctx.s7failed || (ctx.s7failed = new Set());
	if (ctx.s7keysAll || !ctx.midi.connected())
		return true;
	if (!(await readNames(ctx, 'patch', alive)) || !alive())
		return false;
	const todo = used(ctx, 'patch', -1).map((n) => rec(ctx, 'patch', n)).filter((at) => !S.leaf(at).known && !done.has(at.base) && !failed.has(at.base));
	for (let i = 0; i < todo.length; i++) {
		if (!alive())
			return false;
		if (i % 8 === 0)
			ctx.status(`Reading the patches’ keys… (${i} of ${todo.length})`);
		if (await S.read(todo[i], null, KEY_NAMES, alive))
			done.add(todo[i].base);
		else if (alive())
			failed.add(todo[i].base);
	}
	ctx.status('');
	return (ctx.s7keysAll = alive());
}
// whether a patch's key assignments are known (read whole, or by readKeys)
const keysKnown = (ctx, at) => ctx.store.leaf(at).known || !!(ctx.s7keys && ctx.s7keys.has(at.base));

// a page's own scan of names wanted while its mode is shown
const here = (ctx) => { const mode = ctx.state.mode; return () => ctx.state.mode === mode; };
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
	let open = true;
	const build = () => {
		const f = (filters[kind] || '').trim().toLowerCase();
		const rows = [...(o.off ? [{ n: -1, pos: '', name: 'OFF' }] : []), ...(filters.unused ? range(KINDS[kind][2]) : used(ctx, kind, cur)).map((n) => ({ n, pos: num0(kind, n), name: nameOf(ctx.store, rec(ctx, kind, n)) || '—' }))]
			.filter((r) => !f || r.name.toLowerCase().includes(f) || r.pos.toLowerCase().includes(f));
		return [h('h3', {}, o.title || `Choose the ${WORD[kind]}`),
			h('div', { class: 'grid', style: { margin: '8px 0' } },
				h('input', { type: 'text', placeholder: 'Filter: part of a name, or a number', value: filters[kind] || '', spellcheck: 'false', autofocus: true,
					oninput: (ev) => { filters[kind] = ev.value; d.update(); } }),
				h('span', { class: 'hint' }, ctx.s7names && ctx.s7names[kind] || !ctx.midi.connected() ? `${used(ctx, kind, -1).length} ${WORDS[kind]} in the volume` : 'Reading the names…'),
				h('button', { class: filters.unused ? 'on' : null, title: 'List the unused ones too, to start a new one', onclick: () => { filters.unused = !filters.unused; d.update(); } }, 'SHOW UNUSED')),
			h('div', { class: 'wavelist' }, rows.map((r) => h('div', { class: 'it' + (r.n === cur ? ' sel' : ''), key: String(r.n), reveal: r.n === cur,
				onclick: () => { cur = r.n; d.close(); pick(r.n); } }, h('span', { class: 'n' }, r.pos), h('span', {}, r.name)))),
			h('div', { class: 'grid', style: { marginTop: '10px' } }, h('span', { style: { flex: 1 } }), h('button', { onclick: () => d.close() }, 'Close'))];
	};
	const d = view.dialog(build, { cls: 'wide', onClose: () => { open = false; } });
	readNames(ctx, kind, () => open, () => d.update()).then(() => { if (open) d.update(); });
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

// INIT of the record chosen from the unit's own initial record, COPY FROM another of the volume's: { init, copy, can }
function recordActions(ctx, kind, n) {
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
	return { init, copy, can: hasInit(ctx, INIT_KINDS[kind]) };
}

// the controls of a leaf, each null where the model has no such parameter
function kit(ctx, at) {
	const S = ctx.store, has = (n) => !!at && ctx.map.has(at.id, n);
	return {
		has,
		k: (n, label, o = {}) => (has(n) ? knob(S, at, n, { label, ...o }) : null),
		s: (n, label, o = {}) => (has(n) ? select(S, at, n, { label, ...o }) : null),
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

// the keys chosen on the patch's own page: [lowest, highest] (state.s7keys)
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
// On a partial's pages a click on a run or a key chooses the key (go(key)), the chosen key's run outlined, and o.picAttrs
// and o.over carry the runs to the pipeline and back; on the patch's own page (choose: true) the keys are chosen as on
// the XV-5080's split keys: a press on a run its keys, a press on a key that key, shift or a drag a range, the chosen
// keys outlined
function runStrip(ctx, P, cur, go, at, choose = false, o = {}) {
	const S = ctx.store, H = 76, RH = 30, KY = RH + 2;
	let anchor = keySel(ctx)[0];
	const drag = (i) => {
		let was = null;
		return {
			down: () => { const r = runsOf(ctx, P); was = { a: r[i - 1], b: r[i], shown: cur != null ? (runAt(r, cur) || {}).partial : null }; S.begin(); return true; },
			move: (e) => {
				if (!was || !e.cw)
					return;
				const k = Math.max(was.a.lo + 1, Math.min(was.b.hi, e.from + Math.round(e.x / e.cw)));
				for (let n = was.a.lo + 1; n <= was.b.hi; n++)
					for (const what of ['Partial Select', 'Assign Type'])
						S.set(P, `${what} Key # ${n}`, S.get(P, `${what} Key # ${n < k ? was.a.lo : was.b.hi}`));
			},
			up: () => {
				// (a partial's page keeps its partial: the key chosen moved into a run of it where the edge passed it)
				const r = runsOf(ctx, P), st = ctx.state, shown = was && was.shown;
				if (shown != null && (runAt(r, st.key) || {}).partial !== shown) {
					const mine = r.find((x) => x.partial === shown);
					if (mine)
						st.key = mine.lo;
				}
				was = null;
				S.end();
				ctx.render();
			},
		};
	};
	return keyStrip({ H, min: 14, lo: LO, hi: HI, focus: choose ? keySel(ctx)[0] : cur != null ? cur : 60, at, cls: 'runs', picAttrs: o.picAttrs, over: o.over,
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
			// (a click, not a press: a run pressed may be carried to the pipeline)
			g.rect(0, 0, W, H, { fill: '#00000000', cursor: 'pointer' }).on = !choose ? { click: (e) => go(keyAt(e)) } : {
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

// the partial's tabs before the tone page, as the blocks that hold them
const OLD_TABS = { Partial: 'PARTIAL' };
// a partial's blocks (tone_s7.js): b where it is one, else the one shown, else the one last shown
function blockOf(ctx, b) {
	const st = ctx.state, s = (st.sub[st.mode] || '').replace(PART, '').replace(KEY, '');
	return [b, s, tabOf(ctx).s7key].map((x) => OLD_TABS[x] || x).find((x) => S7_BLOCKS.includes(x)) || 'SMT';
}
// a patch's sub-pages: its own page, its partial's at the block shown; a place of the pages before the tone page's
const patchSubs = (ctx) => ['Patch', KEY + blockOf(ctx)];
const patchSub = (ctx, s) => (s.startsWith(KEY) ? KEY + blockOf(ctx, s.slice(KEY.length)) : 'Patch');

// what the partial's pages (tone_s7.js) are told: the partial n, the patch P (null: none) and the run of it the
// partial plays (the one under the key chosen, else its first, the key moved into it; none where it plays none), go(block)
function knows(ctx, n, P, go) {
	const S = ctx.store, st = ctx.state;
	const run = () => {
		const mine = P ? runsOf(ctx, P).filter((r) => r.partial === n) : [], r = runAt(mine, st.key) || mine[0] || null;
		if (r && (st.key < r.lo || st.key > r.hi))
			st.key = r.lo;
		return r;
	};
	return { n, A: rec(ctx, 'partial', n), P, go, run,
		runs: () => (P ? runsOf(ctx, P) : []),
		keep: (lo, hi) => { if (st.key < lo || st.key > hi) st.key = lo; },
		partialAt: (p) => rec(ctx, 'partial', p), num: (p) => num0('partial', p), name: (p) => nameOf(S, rec(ctx, 'partial', p)),
		sampleName: (s) => nameOf(S, rec(ctx, 'sample', s)), nameBox: (at) => nameBox(S, at), recBox: (kind, v, pick, o) => recBox(ctx, kind, v, pick, o),
		samplesOf: (at) => range(4).map((i) => rec(ctx, 'sample', S.get(at, `Slot ${i + 1} Sample Select`))).filter(Boolean),
		names: (kind, alive, step) => readNames(ctx, kind, alive, step), used: (kind) => used(ctx, kind, -1),
		shared: (p) => sharedBy(ctx, P, p) };
}

// where else a partial is played, in a few words for a copy's confirmation: the other runs of this patch that play it,
// and the volume's other patches that do, by number and name, the first three (of those whose keys are known, said so
// until every named patch's are)
function sharedBy(ctx, P, p) {
	const S = ctx.store, runs = P ? runsOf(ctx, P).filter((r) => r.partial === p).length : 0;
	const patches = range(KINDS.patch[2]).filter((k) => { const at = rec(ctx, 'patch', k); return at && (!P || at.base !== P.base) && keysKnown(ctx, at)
		&& KEY_NAMES.some((x) => S.get(at, x) === p); });
	const some = !ctx.s7keysAll && ctx.midi.connected() ? ' of those read' : '';
	const named = patches.slice(0, 3).map((k) => `${num0('patch', k)} ${nameOf(S, rec(ctx, 'patch', k)) || '—'}`).join(', ');
	const more = patches.length > 3 ? ` and ${patches.length - 3} more` : '';
	const say = [runs > 1 ? `${runs - 1} other run${runs > 2 ? 's' : ''} of this patch` : null,
		patches.length ? `patch${patches.length > 1 ? 'es' : ''}${some} ${named}${more}` : null].filter(Boolean);
	return say.length ? ` Also played by ${say.join(' and ')}.` : some ? ' Not played by the other patches read.' : '';
}

// A patch's frame: its crumb after `crumbs` and, on a partial's pages, the run's partial; row 2 the key strip; keys(d)
// its runs as the sidebar's rows.  Its sub-pages are led by `pre` (a part's 'Part › '), a partial's by KEY after it.
// o.list the patch's neighbours.
function patchFrame(ctx, sub, pre, crumbs, n, o = {}) {
	const S = ctx.store, st = ctx.state, T = tabOf(ctx), P = rec(ctx, 'patch', n);
	const tail = sub.slice(pre.length), onKey = tail.startsWith(KEY);
	if (onKey)
		T.s7key = blockOf(ctx, tail.slice(KEY.length));
	const runs = P ? runsOf(ctx, P) : [];
	// a partial's pages on a key that plays one: the first that does, where the chosen one plays none
	if (onKey && runs.length && !runAt(runs, st.key))
		st.key = runs[0].lo;
	const here = onKey ? runAt(runs, st.key) : null;
	const keySub = () => pre + KEY + blockOf(ctx);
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
	// (on a partial's pages the runs are carried to the pipeline and take its cards)
	const at = stripOf(`s7keys:${n}`), C = here ? partialCarry(ctx, knows(ctx, here.partial, P, () => {})) : null;
	const carry = C ? (() => {
		const T2 = keyTakers(C, at), keyAt = (e) => (e.box && at.cw ? `key:${at.from + Math.floor((e.clientX - e.box.left) / at.cw)}` : null);
		return { picAttrs: { ...T2.picAttrs, ...runLifter(C, keyAt) }, over: T2.over };
	})() : {};
	return {
		crumbs: [...crumbs, { pos: num0('patch', n), name: nameOf(S, P), sub: pre + 'Patch', list: o.list },
			...(here ? [{ pos: runPos(here), name: partial(here), sub: keySub(), list: () => keys(0) },
				blockCrumb(blockOf(ctx), S7_BLOCKS, keySub(), (b) => ctx.goto(st.mode, pre + KEY + b))] : [])],
		strip: P ? runStrip(ctx, P, onKey ? st.key : null, goKey, at, !onKey, carry) : null,
		tabs: null, keys, all: false,
		heard: (note, ch, port) => { if (onKey && here && (note < here.lo || note > here.hi) && channelOf(ctx) === port * 16 + ch) goKey(note, false); },
	};
}

// the keys chosen on the strip, edited together: the partial they play (the first's shown), how they are assigned
function chosenKeys(ctx, P, pre) {
	const S = ctx.store, st = ctx.state, [lo, hi] = keySel(ctx), chosen = range(hi - lo + 1).map((i) => lo + i);
	const key = (k) => `Partial Select Key # ${k}`;
	const assign = (v) => { S.group(() => chosen.forEach((k) => S.set(P, key(k), v))); ctx.render(true); };
	const own = (n) => (typeof n === 'object' ? n : S.param(P, `${n} Key # ${lo}`));
	const keys = { param: (at, n) => own(n), get: (at, n) => S.get(P, own(n)), text: (at, n) => S.text(P, own(n)), bind: (at, fn) => S.bind(P, fn),
		begin: () => S.begin(), end: () => S.end(),
		set: (at, n, v) => { const base = own(n).name.replace(/\d+$/, ''); S.group(() => chosen.forEach((k) => S.set(P, base + k, v))); } };
	const cur = S.get(P, key(lo)), mixed = chosen.some((k) => S.get(P, key(k)) !== cur);
	return { label: `Keys ${lo === hi ? noteName(lo) : `${noteName(lo)}–${noteName(hi)}`}`,
		partial: h('div', { class: 'ctl' }, h('label', {}, mixed ? 'Partial (the first’s)' : 'Partial'), recBox(ctx, 'partial', cur, assign, { off: true })),
		buttons: stack(h('button', { class: 'cool', title: 'Give the chosen keys a partial: a new run over them', onclick: (e) => pickRecord(ctx, e, 'partial', cur, assign, { off: true }) }, 'ASSIGN…'),
			cur >= 0 ? h('button', { class: 'go', title: 'Edit the first chosen key’s partial', onclick: () => { st.key = lo; ctx.goto(st.mode, pre + KEY + blockOf(ctx)); } }, 'EDIT') : null),
		assign: select(keys, P, 'Assign Type', { label: 'Assign', w: 100 }) };
}

function buildPatch(ctx, tail, n, pre) {
	const st = ctx.state, P = rec(ctx, 'patch', n);
	if (!P)
		return [h('div', { class: 'hint' }, 'The part plays no patch: choose one in PARTS.')];
	if (tail.startsWith(KEY)) {
		const run = runAt(runsOf(ctx, P), st.key);
		if (!run)
			return [h('div', { class: 'hint' }, 'No key plays a partial.')];
		return s7Partial(ctx, knows(ctx, run.partial, P, (b) => ctx.goto(st.mode, pre + KEY + b)), blockOf(ctx, tail.slice(KEY.length)));
	}
	const A = recordActions(ctx, 'patch', n);
	const tools = [{ label: 'COPY FROM…', title: `Another of the volume’s patches over this one`, run: A.copy }, ...(A.can ? [{ label: 'INIT', title: 'The patch as the unit initialises it', run: A.init }] : [])];
	return [s7PatchOwn(ctx, knows(ctx, -1, P, () => {}), { tools, keys: () => keySel(ctx), choose: (a, b) => { chooseKeys(ctx, a, b); ctx.render(); }, chosen: () => chosenKeys(ctx, P, pre) })];
}

// what a patch's pages read: itself, the names of its keys' partials and, on a partial's pages, the partial
function readsPatch(ctx, tail, n) {
	const P = rec(ctx, 'patch', n);
	if (!P)
		return [];
	const partials = () => [...new Set(runsOf(ctx, P).map((r) => r.partial))].map((p) => rec(ctx, 'partial', p)).filter(Boolean);
	return [P, () => partials().map((at) => ({ at, n: 32 })),
		() => { const run = tail.startsWith(KEY) ? runAt(runsOf(ctx, P), ctx.state.key) || runsOf(ctx, P)[0] : null; return run ? readsPartial(ctx, run.partial) : []; }];
}

// what a partial's pages read: itself and the names of its samples
function readsPartial(ctx, n) {
	const S = ctx.store, A = rec(ctx, 'partial', n);
	if (!A)
		return [];
	return [A, () => range(4).map((i) => rec(ctx, 'sample', S.get(A, `Slot ${i + 1} Sample Select`))).filter(Boolean).map((at) => ({ at, n: 32 }))];
}
// the patches' keys read last on a page with a partial's (readKeys)
const keysTask = (ctx) => ({ task: (alive) => readKeys(ctx, ((mine) => () => mine() && alive())(here(ctx))) });

// a partial's blocks as the page's views, chosen in turn (the tours')
function partialViews(ctx, lead) {
	const tab = ctx.state.mode, s = ctx.state.sub[tab] || '';
	if (!s.startsWith(lead))
		return [];
	const b = s.slice(lead.length);
	return S7_BLOCKS.includes(b) ? S7_BLOCKS.filter((x) => x !== b).map((x) => ({ name: x, show: () => ctx.goto(tab, lead + x) })) : [];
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
		ctx.goto('PERFORMANCE', PART + 'Patch');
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
		tops: [['Performance', 'PERFORMANCE'], ['Parts', 'PARTS'], ['MIDI', 'MIDI'], ['Splits', 'SPLITS']], listTab: 'Performance',
		sound: (sub, crumbs, o) => patchFrame(ctx, sub, PART, crumbs, patch(st.part), { list: o && o.list }),
		cols: (H) => [{ t: 'Ch', w: 72, cell: (p) => select(S, P, N(p.n, 'MIDI Ch'), { label: '' }) }, H.sound, col('Level', 'Level', 120), xcol('Panning', 'Pan', 100),
			H.keys, H.bend, H.meter, xhas(N(0, 'Output Assign')) ? { t: 'Output', w: 88, cell: (p) => select(S, X, N(p.n, 'Output Assign'), { label: '' }) } : null],
		mute: flag('Part Mute'), solo: flag('Part Solo'),
		// an open row: what it receives and where it goes, as boxes
		body: (p) => {
			const it = (node, cols, hh) => (node ? { node, cols, h: hh } : null), G = (title, ...its) => ({ title, items: its.filter(Boolean) });
			return { PART: () => [partBoxes(ctx, 'PERFORMANCE',
				G('Receive', it(toggle(S, P, N(p, 'MIDI Ch Switch'), { label: 'On' }), 1, 70), it(select(S, P, N(p, 'MIDI Ch'), { label: 'Channel', w: 60 }), 2, 50)),
				G('Output', it(knob(S, P, N(p, 'Level'), { label: 'Level' }), 1, 84), xhas(N(p, 'Panning')) ? it(knob(S, X, N(p, 'Panning'), { label: 'Pan' }), 1, 84) : null,
					xhas(N(p, 'Output Assign')) ? it(select(S, X, N(p, 'Output Assign'), { label: 'Output', w: 88 }), 2, 50) : null))] };
		},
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
	// (what a channel receives first, then its own settings)
	const own = ([n]) => /Phase Lock|Mode|Curve/.test(n);
	const cols = [{ t: 'Channel', w: 92, lead: true, gt: 'CHANNELS', cell: (r) => h('span', { class: 'pno' }, String(r.n + 1)) },
		...CH_SWITCHES.filter(([n]) => where(n)).sort((x, y) => own(x) - own(y)).map(([n, label]) => {
			const at = where(n), q = (c) => S.param(at, `${n} Ch ${c + 1}`), two = /^OFF$/.test((q(0).fmt.labels || [])[0] || '');
			return { t: label, g: own([n]) ? 'Channel' : 'Receives', w: two ? 60 : 110, cls: 'tc', tip: n,
				head: two ? h('span', { class: 'colsw', title: `${n}: set or clear the column`, onclick: () => {
					const on = range(16).some((c) => !S.get(at, q(c)));
					S.group(() => range(16).forEach((c) => S.set(at, q(c), on ? 1 : 0)));
				} }, label) : null,
				cell: (r) => (two ? toggle(S, at, q(r.n), { label: '' }) : select(S, at, q(r.n), { label: '' })) };
		})];
	return partRows(cols, range(16).map((c) => ({ key: c, n: c })), {}, { spread: true, cls: 'midi chans' });
}

const PERF_PAGES = {
	// the performance's name with its INIT and COPY FROM…, over its parts' rows
	Performance: (ctx) => {
		const S = ctx.store, P = perfAt(ctx), n = range(32).filter((p) => partPatch(ctx, p) >= 0).length;
		return setTab(ctx, 'PERFORMANCE', perfParts(ctx), { key: `perfown:${ctx.machine.id}`, shown: `perf:${sel(ctx).perf}`, title: 'PERFORMANCE',
			name: { node: nameBox(S, P), cols: 3, h: 50 }, tools: soundTools(ctx, INIT_KINDS.perf, recordActions(ctx, 'perf', sel(ctx).perf)),
			sections: [{ id: 'PARTS', title: 'PARTS', tag: `${n} of 32 play a patch`, forms: [{ lines: [[{ title: 'Heard', cols: 5, h: 50,
				node: h('div', { class: 'hint' }, 'The unit plays the performance chosen on its own Perform page.') }]] }] }] });
	},
	Parts: (ctx) => partList(ctx, 'PERFORMANCE', perfParts(ctx)),
	// the parts' channels beside what each channel receives, the channels under them where the pane is narrower
	MIDI: (ctx) => [h('div', { class: 'tables wrap' }, midiTable(ctx, perfParts(ctx)), channelTable(ctx))],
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
	first: 'Performance',
	navOf(ctx) {
		if (ctx.state.part > 31)
			ctx.state.part = 0;
		return [['PERFORMANCE', perfSubs(ctx)], ['PART', patchSubs(ctx).map((s) => PART + s)]];
	},
	mapSub: (ctx, s) => (s.startsWith(PART) ? PART + patchSub(ctx, s.slice(PART.length)) : null),
	views: (ctx) => (ctx.state.sub.PERFORMANCE === 'Parts' ? partsViews(ctx, 'PERFORMANCE', perfParts(ctx)) : partialViews(ctx, PART + KEY)),
	over: (ctx) => [['Mixer', 'MIXER'], ...(hasEq(ctx) ? [['EQ', 'EQ']] : [])],
	frame(ctx, sub) { return partsFrame(ctx, 'PERFORMANCE', sub, perfParts(ctx)); },
	build(ctx) {
		const sub = ctx.state.sub.PERFORMANCE || 'Performance';
		if (sub.startsWith(PART))
			return buildPatch(ctx, sub.slice(PART.length), partPatch(ctx, ctx.state.part), PART);
		return (PERF_PAGES[sub] || PERF_PAGES.Performance)(ctx);
	},
	reads(ctx) {
		const sub = ctx.state.sub.PERFORMANCE || 'Performance', P = perfAt(ctx), X = extAt(ctx);
		const patches = () => [...new Set(range(32).map((p) => partPatch(ctx, p)).filter((n) => n >= 0))].map((n) => ({ at: rec(ctx, 'patch', n), n: 32 }));
		return [P, X, patches, { task: () => readNames(ctx, 'perf', here(ctx)) }, { task: () => readNames(ctx, 'patch', here(ctx)) },
			() => (sub.startsWith(PART) ? readsPatch(ctx, sub.slice(PART.length), partPatch(ctx, ctx.state.part)) : []),
			sub.startsWith(PART + KEY) ? keysTask(ctx) : null].filter(Boolean);
	},
	title(ctx) { return nameOf(ctx.store, perfAt(ctx)); },
	namePick: (ctx) => ({ title: 'Choose the performance', run: () => pickRecord(ctx, null, 'perf', sel(ctx).perf, (n) => choosePerf(ctx, n)) }),
	channel: channelOf,
};

// ------------------------------------------------------------------ PATCH, PARTIAL: any one of the volume

const choosePatch = (ctx) => (k) => { sel(ctx).patch = k; ctx.goto('PATCH'); };
export const s7PatchPage = {
	nav: null,
	navOf: (ctx) => [['PATCH', patchSubs(ctx)]],
	mapSub: patchSub,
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
	reads(ctx) { return [...readsPatch(ctx, ctx.state.sub.PATCH || 'Patch', sel(ctx).patch), perfAt(ctx), { task: () => readNames(ctx, 'patch', here(ctx)) },
		...((ctx.state.sub.PATCH || '').startsWith(KEY) ? [keysTask(ctx)] : [])]; },
	views: (ctx) => partialViews(ctx, KEY),
	title(ctx) { return nameOf(ctx.store, rec(ctx, 'patch', sel(ctx).patch)); },
	namePick: (ctx) => ({ title: 'Choose the patch', run: () => pickRecord(ctx, null, 'patch', sel(ctx).patch, choosePatch(ctx)) }),
	channel: channelOf,
};

// PARTIAL: any partial of the volume on the tone page, the volume's partials in the sidebar; no key strip
const choosePartial = (ctx) => (k) => { sel(ctx).partial = k; ctx.goto('PARTIAL'); };
export const s7PartialPage = {
	nav: null,
	navOf: (ctx) => [['PARTIAL', [blockOf(ctx)]]],
	first: 'SMT',
	mapSub: (ctx, sub) => blockOf(ctx, sub),
	frame(ctx, sub) {
		const n = sel(ctx).partial, list = () => listOf(ctx, 'partial', n, choosePartial(ctx));
		tabOf(ctx).s7key = blockOf(ctx, sub);
		return { crumbs: [{ pos: num0('partial', n), name: nameOf(ctx.store, rec(ctx, 'partial', n)), sub: blockOf(ctx, sub), list },
			blockCrumb(blockOf(ctx, sub), S7_BLOCKS, blockOf(ctx, sub), (b) => ctx.goto('PARTIAL', b))], strip: null, tabs: null,
			tree: () => list().map((r) => ({ d: 0, pos: r.pos, name: r.name, sel: r.sel, go: r.go })), all: false };
	},
	build(ctx) {
		const n = sel(ctx).partial;
		return rec(ctx, 'partial', n) ? s7Partial(ctx, knows(ctx, n, null, (b) => ctx.goto('PARTIAL', b)), blockOf(ctx, ctx.state.sub.PARTIAL)) : [h('div', { class: 'hint' }, 'No partial.')];
	},
	reads(ctx) { return [...readsPartial(ctx, sel(ctx).partial), { task: () => readNames(ctx, 'partial', here(ctx)) }, keysTask(ctx)]; },
	views: (ctx) => partialViews(ctx, ''),
	title(ctx) { return nameOf(ctx.store, rec(ctx, 'partial', sel(ctx).partial)); },
	namePick: (ctx) => ({ title: 'Choose the partial', run: () => pickRecord(ctx, null, 'partial', sel(ctx).partial, choosePartial(ctx)) }),
	channel: channelOf,
};
