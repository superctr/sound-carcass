// The S-700 samplers' pages (the S-760, S-770, S-750 and SP-700): the volume's records as the unit keeps them in
// memory, each by its number, with no edit buffer between.  PERFORMANCE: a performance's 32 parts, and under a part
// its patch; PATCH: a patch, its keys as runs of partials over the key strip, its own page and under a run its partial
// on the tone page (tone.js); PARTIAL: any partial of the volume on the tone page.  A sample's own values (its
// points, its loops) are left to the unit's panel and screen.  What a model lacks (the S-770's extended performance,
// the SP-700's sub-samples) is left out.

import { h, live, watchStore, watchSignal, signal, cell, stack, knob, select, toggle, nameField } from '../../ui.js';
import { runsOf as keyRuns, runStrip as keyRunStrip, runPos, heldKeys } from '../../keyruns.js';
import { strips, COLUMN, mixerBox, partRows, slider, levels, mixStrip, stripSound, stripButtons } from '../../strips.js';
import { PART, KEY, tabOf, stripOf, partsFrame, partList, midiTable, splitsTable, muteSolo, openPart, setTab, partBoxes, partsViews, colSwitch } from '../../parts.js';
import { noteName } from '../../map.js';
import { platform } from '../../platform.js';
import { isHeld } from '../../midi.js';
import { unitRegion, unitText } from '../../direct.js';
import { soundTools } from '../../head.js';
import { records, writeRecord, recordStep } from '../../records.js';
import { initData, hasInit } from '../../library.js';
import { dt1, folders, freePath, syxName, writeBytes, setPinned } from '../../libfiles.js';
import { keyTakers } from '../../tonepage.js';
import { blockCrumb } from '../../tonekit.js';
import { S7_BLOCKS, s7Partial, s7PatchOwn, partialCarry, runLifter } from './tone.js';

const range = (n) => Array.from({ length: n }, (_, i) => i);
const LO = 21, HI = 108;

// ------------------------------------------------------------------ the records

// a kind of record: its entries' name in the map, the digits of its number, how many there are
const KINDS = { perf: ['Performance', 2, 64], ext: ['Extended Performance', 2, 64], patch: ['Patch', 3, 128], partial: ['Partial', 3, 256],
	sample: ['Sample', 3, 512], extp: ['Extended Partial', 3, 256] };
const WORD = { perf: 'performance', patch: 'patch', partial: 'partial', sample: 'sample' };
const WORDS = { perf: 'performances', patch: 'patches', partial: 'partials', sample: 'samples' };
export const num0 = (kind, n) => (kind === 'perf' ? `P${String(n + 1).padStart(2, '0')}` : String(n + 1).padStart(3, '0'));

// The programs that keep the volume's records in memory, byte for byte as an RQ1 gives them (a nibble pair a byte),
// told by the title of the system that runs (direct.js's region 'system-title'): each kind's records are a region of
// the emulated unit's ('memory-performances', 'memory-patches', 'memory-partials', 'memory-samples'); `partials` how
// many of the partials' places a program keeps (the last is no partial's on some)
const RECORDS = [
	{ title: 'S-760 System  Ver. 2.24', partials: 255 },
	...['2.21', '2.23', '2.24', '2.25'].map((v) => ({ title: `S-772 System Disk  Ver. ${v}`, partials: 255 })),
	{ title: 'S-772 System Disk  Ver. 1.12', partials: 256 },
];
const REGION = { perf: 'memory-performances', patch: 'memory-patches', partial: 'memory-partials', sample: 'memory-samples' };
// a record's size in memory, by its leaf (two nibbles a byte); a kind's records as the emulated unit keeps them
const sizeOf = (ctx, kind) => ctx.store.leaf(rec(ctx, kind, 0)).bytes.length / 2;
const countIn = (R, kind) => (kind === 'partial' ? R.partials : KINDS[kind][2]);
const stored = (ctx, R, kind) => unitRegion(ctx, REGION[kind], countIn(R, kind) * sizeOf(ctx, kind));
// the program the emulated unit runs, by its title: { id, names, R }, or null
async function program(ctx) {
	const title = await unitText(ctx, 'system-title');
	const R = title && RECORDS.find((x) => x.title === title);
	return R ? { id: R.title, names: true, R } : null;
}
const nibbles = (b) => Array.from(b).flatMap((x) => [x >> 4, x & 15]);
// a kind's names read at once from the emulated unit's memory: whether they were
async function namesOf(ctx, kind, { R }) {
	if (!REGION[kind])
		return false;
	const size = sizeOf(ctx, kind), n = countIn(R, kind);
	const got = await stored(ctx, R, kind);
	if (!got)
		return false;
	for (let i = 0; i < n; i++) {
		const at = rec(ctx, kind, i);
		if (at)
			ctx.store.apply(at.base, nibbles(got.subarray(i * size, i * size + 16)), true);
	}
	return true;
}

// the volume's records (records.js): a record's leaf, or null where the model has no such record (or n is none)
const recs = (ctx) => ctx.own.s7R || (ctx.own.s7R = records(ctx, { key: 's7', where: 'in the volume', program: () => program(ctx), names: (kind, p) => namesOf(ctx, kind, p),
	changed: () => { delete ctx.own.s7keys; delete ctx.own.s7failed; ctx.s7keysAll = false; }, kinds: Object.fromEntries(Object.entries(KINDS).map(([kind, [word, digits, count]]) =>
	[kind, { count, word: WORD[kind] || word.toLowerCase(), words: WORDS[kind] || `${word.toLowerCase()}s`, top: (n) => `${word} (${String(n + 1).padStart(digits, '0')})`,
		num: (n) => num0(kind, n), name: (at) => nameOf(ctx.store, at), bytes: 32 }])) }));
export const rec = (ctx, kind, n) => recs(ctx).rec(kind, n);

// a record's name: 16 characters, a nibble pair each (bit 7 of one is not the name's); 7FH reads as a blank, and
// an unused record's name (7FH, blanks and the colon after its category) as none
export function nameOf(S, at) {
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
export const nameBox = (S, at) => nameField(names(S), at, 'Name', 16);

// what the editor is on: a performance, a patch and a partial by their numbers (state.s7)
export const sel = (ctx) => ctx.state.s7 || (ctx.state.s7 = { perf: 0, patch: 0, partial: 0 });

// The names of every record of a kind read once, a record a request (or from the emulated unit's memory): what the lists
// choose from (records.js)
export const readNames = (ctx, kind, alive, step) => recs(ctx).readNames(kind, alive, step);
// Every named patch's key assignments read, a patch a request (at once from the emulated unit's memory where its
// program is known, each time), after the patches' names: what tells where else a partial is played.  A patch read
// whole, or its keys once, is not asked again; the pass stops where alive() says the page no longer wants it (a picker
// opened, another page), and goes on from there the next time.  -> whether every named patch's keys are known
const KEY_NAMES = range(HI - LO + 1).map((i) => `Partial Select Key # ${LO + i}`);
async function readKeys(ctx, alive) {
	if (!ctx.midi.connected())
		return true;
	// (from the emulated unit's memory each time, where it is known)
	const p = await recs(ctx).program();
	const S = ctx.store, done = ctx.own.s7keys || (ctx.own.s7keys = new Set()), failed = ctx.own.s7failed || (ctx.own.s7failed = new Set());
	if (p) {
		if (!(await readNames(ctx, 'patch', alive)) || !alive())
			return false;
		if (await keysOf(ctx, p, done))
			return (ctx.s7keysAll = true);
	}
	if (ctx.s7keysAll)
		return true;
	if (!(await readNames(ctx, 'patch', alive)) || !alive())
		return false;
	const todo = used(ctx, 'patch', -1).map((n) => rec(ctx, 'patch', n)).filter((at) => !S.leaf(at).known && !done.has(at.base) && !failed.has(at.base));
	for (let i = 0; i < todo.length; i++) {
		if (!alive())
			return false;
		if (i % 8 === 0)
			ctx.status(`Reading the patches’ keys… (${i} of ${todo.length})`);
		const ok = await S.read(todo[i], null, KEY_NAMES, alive);
		if (isHeld(ok))
			return false;
		if (ok)
			done.add(todo[i].base);
		else if (alive())
			failed.add(todo[i].base);
	}
	ctx.status('');
	return (ctx.s7keysAll = alive());
}
// the named patches' key assignments read at once from the emulated unit's memory (the bytes of their span alone):
// whether they were
async function keysOf(ctx, { R }, done) {
	const S = ctx.store, todo = used(ctx, 'patch', -1).map((n) => [n, rec(ctx, 'patch', n)]).filter(([, at]) => !S.leaf(at).known);
	if (!todo.length)
		return true;
	const ps = KEY_NAMES.map((name) => ctx.map.param(todo[0][1].id, name)), lo = Math.min(...ps.map((x) => x.offset)) & ~1;
	const hi = Math.max(...ps.map((x) => x.offset + x.size)), size = sizeOf(ctx, 'patch');
	const got = await stored(ctx, R, 'patch');
	if (!got)
		return false;
	for (const [n, at] of todo) {
		S.apply(at.base + lo, nibbles(got.subarray(n * size + lo / 2, n * size + Math.ceil(hi / 2))), true);
		done.add(at.base);
	}
	return true;
}
// whether a patch's key assignments are known (read whole, or by readKeys)
const keysKnown = (ctx, at) => ctx.store.leaf(at).known || !!(ctx.own.s7keys && ctx.own.s7keys.has(at.base));

// a page's own scan of names wanted while its mode is shown
export const here = (ctx) => { const mode = ctx.state.mode; return () => ctx.state.mode === mode; };
// the records of a kind that have a name, and the one chosen whatever it has; a kind's records as a crumb's list
const used = (ctx, kind, cur) => recs(ctx).used(kind, cur);
export const listOf = (ctx, kind, cur, go) => recs(ctx).listOf(kind, cur, go);
// a record chosen from the volume's records of its kind (pick(n), n -1 for none where o.off), and its box opening that
export const pickRecord = (ctx, e, kind, cur, pick, o = {}) => recs(ctx).pick(e, kind, cur, pick, o);
const recBox = (ctx, kind, n, pick, o = {}) => recs(ctx).box(kind, n, pick, o);

// ------------------------------------------------------------------ INIT and COPY FROM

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
		const steps = [];
		for (const k of withExt(kind)) {
			const rows = await initData(ctx, INIT_KINDS[k]), at = rec(ctx, k, n);
			if (!rows || !at)
				continue;
			const bytes = [...rows[0][1]];
			// a patch's own Program Change # is its number, as the unit's Initialize leaves it (a nibble pair)
			if (k === 'patch')
				bytes.splice(32, 2, n >> 4, n & 15);
			steps.push(...await writeRecord(ctx, at, bytes));
		}
		recordStep(ctx, steps);
		ctx.status(`${what} initialised.`);
		ctx.reload();
	};
	const copy = (e) => pickRecord(ctx, e, kind, -1, async (from) => {
		if (from === n || !(await sure(`Copy ${WORD[kind]} ${num0(kind, from)} over`)))
			return;
		const steps = [];
		for (const k of withExt(kind)) {
			const a = rec(ctx, k, from), b = rec(ctx, k, n);
			if (!a || !b)
				continue;
			if (ctx.midi.connected() && !(await ctx.store.read(a))) {
				recordStep(ctx, steps);
				ctx.status('The unit did not answer.');
				return;
			}
			steps.push(...await writeRecord(ctx, b, [...ctx.store.leaf(a).bytes]));
		}
		recordStep(ctx, steps);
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

// the patch's keys as one lane of runs (keyruns.js): a key's partial, its assignment taken along
const LANE = { name: (k) => `Partial Select Key # ${k}`, also: (k) => [`Assign Type Key # ${k}`], none: -1, match: /^Partial Select/ };
// the patch's keys as runs: [{ lo, hi, partial }], the keys that play no partial left out
const runsOf = (ctx, P) => keyRuns(ctx.store, P, LANE, LO, HI).map((r) => ({ lo: r.lo, hi: r.hi, partial: r.v }));

// The key strip of a patch: its partials as runs over the keys, each named (keyruns.js).  A click on a run opens its
// partial (go(key)); on keys that play nothing, a partial chosen for them.  On a partial's pages the chosen key's run
// is outlined, a key pressed chooses it, and o.picAttrs and o.over carry the runs to the pipeline and back; on the
// patch's own page (own: true) a key pressed is heard
const holder = heldKeys;
function runStrip(ctx, P, cur, go, at, own = false, o = {}) {
	const S = ctx.store;
	return keyRunStrip({ ctx, S, P, lo: LO, hi: HI, at, picAttrs: o.picAttrs, over: o.over, cur: cur != null ? { key: cur, lane: 0 } : null,
		lanes: [{ ...LANE, label: (p) => `${num0('partial', p)} ${nameOf(S, rec(ctx, 'partial', p))}`, short: (p) => num0('partial', p) }],
		go: (k) => go(k), channel: () => channelOf(ctx),
		fill: (e, li, lo, hi, give) => pickRecord(ctx, e, 'partial', -1, (n) => {
			give(n);
			if (n >= 0 && !own)
				go(lo);
			else
				ctx.render(true);
		}, { title: `A partial for ${lo === hi ? noteName(lo) : `${noteName(lo)}–${noteName(hi)}`}` }),
		// (a partial's page keeps its partial: the key chosen moved into a run of it where the edge passed it)
		moved: (li, shown) => {
			const r = runsOf(ctx, P), st = ctx.state;
			if (shown != null && (runAt(r, st.key) || {}).partial !== shown) {
				const mine = r.find((x) => x.partial === shown);
				if (mine)
					st.key = mine.lo;
			}
			ctx.render();
		} });
}
const runAt = (runs, key) => runs.find((r) => key >= r.lo && key <= r.hi) || null;

// the partial's tabs before the tone page, as the blocks that hold them
const OLD_TABS = { Partial: 'PARTIAL' };
// a partial's blocks (tone.js): b where it is one, else the one shown, else the one last shown
function blockOf(ctx, b) {
	const st = ctx.state, s = (st.sub[st.mode] || '').replace(PART, '').replace(KEY, '');
	return [b, s, tabOf(ctx).s7key].map((x) => OLD_TABS[x] || x).find((x) => S7_BLOCKS.includes(x)) || 'SMT';
}
// a patch's sub-pages: its own page, its partial's at the block shown; a place of the pages before the tone page's
const patchSubs = (ctx) => ['Patch', KEY + blockOf(ctx)];
const patchSub = (ctx, s) => (s.startsWith(KEY) ? KEY + blockOf(ctx, s.slice(KEY.length)) : 'Patch');

// what the partial's pages (tone.js) are told: the partial n, the patch P (null: none) and the run of it the
// partial plays (the one under the key chosen, else its first, the key moved into it; none where it plays none), go(block)
function knows(ctx, n, P, go) {
	const S = ctx.store, st = ctx.state;
	const run = () => {
		const mine = P ? runsOf(ctx, P).filter((r) => r.partial === n) : [], r = runAt(mine, st.key) || mine[0] || null;
		if (r && (st.key < r.lo || st.key > r.hi))
			st.key = r.lo;
		return r;
	};
	// the run's keys given another partial (none: they play nothing)
	const assign = (p) => {
		const r = run();
		if (!r)
			return;
		S.group(() => { for (let k = r.lo; k <= r.hi; k++) S.set(P, `Partial Select Key # ${k}`, p); });
		ctx.render(true);
	};
	return { n, A: rec(ctx, 'partial', n), P, go, run, assign, held: holder(ctx), channel: () => channelOf(ctx), pick: (p) => (P ? assign(p) : choosePartial(ctx)(p)),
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
			...(here ? [{ pos: runPos(here), name: partial(here), sub: pre + KEY + 'PARTIAL', list: () => keys(0) },
				blockCrumb(blockOf(ctx), S7_BLOCKS, keySub(), (b) => ctx.goto(st.mode, pre + KEY + b))] : [])],
		strip: P ? runStrip(ctx, P, onKey ? st.key : null, goKey, at, !onKey, carry) : null,
		tabs: null, keys, all: false,
		heard: (note, ch, port) => { if (onKey && here && (note < here.lo || note > here.hi) && channelOf(ctx) === port * 16 + ch) goKey(note, false); },
	};
}

// the patch's runs as its own page lists them: each its keys, its partial (pick(e) another), how its keys are assigned,
// edit() its partial's pages and remove() its keys left playing nothing
function runRows(ctx, P, pre) {
	const S = ctx.store, st = ctx.state, key = (k) => `Partial Select Key # ${k}`;
	return runsOf(ctx, P).map((r) => {
		const give = (p) => { S.group(() => { for (let k = r.lo; k <= r.hi; k++) S.set(P, key(k), p); }); ctx.render(true); };
		const own = (n) => (typeof n === 'object' ? n : S.param(P, `${n} Key # ${r.lo}`));
		const keys = { param: (at, n) => own(n), get: (at, n) => S.get(P, own(n)), text: (at, n) => S.text(P, own(n)), bind: (at, fn) => S.bind(P, fn),
			begin: () => S.begin(), end: () => S.end(),
			set: (at, n, v) => { const base = own(n).name.replace(/\d+$/, ''); S.group(() => { for (let k = r.lo; k <= r.hi; k++) S.set(P, base + k, v); }); } };
		return { ...r, pos: runPos(r), num: num0('partial', r.partial), name: nameOf(S, rec(ctx, 'partial', r.partial)) || '—',
			pick: (e) => pickRecord(ctx, e, 'partial', r.partial, give), remove: () => give(-1),
			edit: () => { st.key = r.lo; ctx.goto(st.mode, pre + KEY + blockOf(ctx)); },
			assign: select(keys, P, 'Assign Type', { w: 90 }) };
	});
}

function buildPatch(ctx, tail, n, pre) {
	const st = ctx.state, P = rec(ctx, 'patch', n);
	if (!P)
		return [h('div', { class: 'hint' }, 'The part plays no patch: choose one in PARTS.')];
	if (tail.startsWith(KEY)) {
		const run = runAt(runsOf(ctx, P), st.key);
		tabOf(ctx).s7shown = run ? run.partial : null;
		if (!run)
			return [h('div', { class: 'hint' }, 'No key plays a partial.')];
		return s7Partial(ctx, knows(ctx, run.partial, P, (b) => ctx.goto(st.mode, pre + KEY + b)), blockOf(ctx, tail.slice(KEY.length)));
	}
	const A = recordActions(ctx, 'patch', n);
	const tools = [{ label: 'COPY FROM…', title: `Another of the volume’s patches over this one`, run: A.copy }, ...(A.can ? [{ label: 'INIT', title: 'The patch as the unit initialises it', run: A.init }] : [])];
	return [s7PatchOwn(ctx, knows(ctx, -1, P, () => {}), { tools, runs: () => runRows(ctx, P, pre) })];
}

// a step undone or redone (p null) on patch n's keys while its partial's pages show: drawn again where the chosen key
// now plays another partial or none (the frame then moves the key into a run, where one is left)
function keysReplayed(ctx, sub, n, at, p) {
	const P = rec(ctx, 'patch', n);
	if (p || !sub.startsWith(KEY) || !P || !at || at.base !== P.base)
		return;
	const run = runAt(runsOf(ctx, P), ctx.state.key);
	if ((run ? run.partial : null) !== tabOf(ctx).s7shown)
		platform.timer(() => ctx.render(false), 0);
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
				head: two ? colSwitch(n, label, () => {
					const on = range(16).some((c) => !S.get(at, q(c)));
					S.group(() => range(16).forEach((c) => S.set(at, q(c), on ? 1 : 0)));
				}) : null,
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
			const name = live(D.watch(p), () => { const x = D.info(p); return stripSound('Click to choose the part’s patch', (e) => D.pick(p, e), x.bank || '—', x.name || '(no patch)'); });
			const ch = N(p, 'MIDI Ch'), chan = new RegExp(`^${ch}$`);
			return mixStrip({ sel: st.part === p, idle: !i.used, head: `PART ${p + 1}`, onclick: () => { if (st.part !== p) { st.part = p; ctx.render(); } } }, name,
				select(S, P, ch, { label: '', labels: (t) => `Channel ${t}` }),
				X && ctx.map.has(X.id, N(p, 'Panning')) ? h('div', { class: 'opt' }, knob(S, X, N(p, 'Panning'), { label: 'PAN', size: 12 })) : null,
				X && ctx.map.has(X.id, N(p, 'Output Assign')) ? select(S, X, N(p, 'Output Assign'), { label: '' }) : null,
				levels(ctx, p, P, N(p, 'Level'), chan, () => C.at(0, S.get(P, ch))), muteSolo(ctx, D, p),
				stripButtons({ label: 'PART', title: 'PARTS, this part’s row open', run: () => openPart(ctx, 'PERFORMANCE', p) },
					{ label: 'EDIT', title: 'Edit the part’s patch', disabled: !i.used, run: () => D.edit(p) }));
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
	edited(ctx, at, p) {
		const sub = ctx.state.sub.PERFORMANCE || '';
		if (sub.startsWith(PART))
			keysReplayed(ctx, sub.slice(PART.length), partPatch(ctx, ctx.state.part), at, p);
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
		// the sidebar: the volume's patches (the chosen one's keys are the strip's)
		return { ...F, tree: () => listOf(ctx, 'patch', n, choosePatch(ctx)).map((r) => (r.sel
			? { d: 0, pos: c.pos, name: c.name || '—', sel: true, go: () => ctx.goto('PATCH', c.sub) } : { d: 0, pos: r.pos, name: r.name, go: r.go })) };
	},
	build(ctx) { return buildPatch(ctx, ctx.state.sub.PATCH || 'Patch', sel(ctx).patch, ''); },
	reads(ctx) { return [...readsPatch(ctx, ctx.state.sub.PATCH || 'Patch', sel(ctx).patch), perfAt(ctx), { task: () => readNames(ctx, 'patch', here(ctx)) },
		...((ctx.state.sub.PATCH || '').startsWith(KEY) ? [keysTask(ctx), { task: () => readNames(ctx, 'partial', here(ctx)) }] : [])]; },
	views: (ctx) => partialViews(ctx, KEY),
	edited: (ctx, at, p) => keysReplayed(ctx, ctx.state.sub.PATCH || 'Patch', sel(ctx).patch, at, p),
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

// ------------------------------------------------------------------ WRITE…: a volume dump

// The volume's records as Data Sets, the unit's own way to take them back: its name, then every named sample (its
// parameters, no wave: its Segment Top FFFF, a sample to be loaded again by its name), partial (with its extension),
// patch and performance (with its extension), a record in messages of 128 bytes; then, where `load` and the model
// takes it, the Request for Sample Load, which has the unit look for those samples' waves on its SCSI drives.
// said(text) tells how far it is; null where the unit did not answer
const DUMP_KINDS = [['sample', ['sample']], ['partial', ['partial', 'extp']], ['patch', ['patch']], ['perf', ['perf', 'ext']]];
export const canLoadSamples = (ctx) => ctx.map.hasTop('Request for Sample Load');
async function volumeDump(ctx, load, alive, said) {
	const S = ctx.store, M = ctx.map, out = [];
	const put = (at, bytes) => {
		for (let i = 0; i < bytes.length; i += 128)
			out.push(...dt1(ctx.midi.device, M.modelId, at.base + i, bytes.slice(i, i + 128), M.addrBytes));
	};
	const vol = M.top('Volume');
	if (!(await S.read(vol)))
		return null;
	put(vol, [...S.leaf(vol).bytes]);
	const top = M.param(rec(ctx, 'sample', 0).id, 'Segment Top');
	for (const [kind, with_] of DUMP_KINDS) {
		// (every name read again: the unit's panel may have named or cleared records since the lists read them)
		const named = [];
		for (let n = 0; n < KINDS[kind][2]; n++) {
			if (!alive())
				return null;
			if (n % 16 === 0)
				said(`Reading the ${WORDS[kind]}’ names: ${n} of ${KINDS[kind][2]}…`);
			const at = rec(ctx, kind, n);
			if (!at || !(await S.read(at, 32)))
				return null;
			if (nameOf(S, at))
				named.push(n);
		}
		for (let i = 0; i < named.length; i++) {
			if (!alive())
				return null;
			said(`Reading the ${WORDS[kind]}: ${i + 1} of ${named.length}…`);
			for (const k of with_) {
				const at = rec(ctx, k, named[i]);
				if (!at)
					continue;
				if (!(await S.read(at)))
					return null;
				const b = [...S.leaf(at).bytes];
				if (k === 'sample')
					b.fill(15, top.offset, top.offset + top.size);
				put(at, b);
			}
		}
	}
	if (load && canLoadSamples(ctx))
		out.push(...dt1(ctx.midi.device, M.modelId, M.top('Request for Sample Load').base, [2, 0, 0, 0], M.addrBytes));
	return Uint8Array.from(out);
}

// WRITE… (machine.write, write.js's project target): the volume dump saved as a .syx file, its name and folder asked
// first (the volume's name, the library's first folder), whether the unit is to load the waves after it
export function s7Volume(ctx) {
	const vol = ctx.map.top('Volume'), name = nameOf(ctx.store, vol);
	return { title: 'Save the volume', name, named: !name && ctx.midi.connected() ? ctx.store.read(vol).then(() => nameOf(ctx.store, vol)) : null,
		nameTitle: 'The file’s name', placeholder: 'The file’s name', folder: folders()[0] || '', browse: 'A folder for the file', other: 'Another folder for the file',
		offers: () => [{ title: 'The volume’s records', small: 'performances, patches, partials, the samples’ parameters' },
			{ title: 'No waves', small: 'each sample to be loaded again by its name' }],
		toggle: canLoadSamples(ctx) ? { label: 'The waves loaded from the SCSI drives after it', on: true } : null,
		save: async (X, D) => {
			const name = X.name.trim();
			if (!name || !X.folder) {
				X.error = name ? 'No folder for the file.' : 'The file needs a name.';
				return D.update();
			}
			const path = await freePath(`${X.folder}/${syxName(name)}`, D.confirm);
			if (!path)
				return;
			X.error = '';
			X.running = 'Reading…';
			D.update();
			const bytes = await volumeDump(ctx, X.on, D.open, (t) => { X.running = t; D.update(); });
			X.running = null;
			if (!D.open())
				return;
			if (!bytes) {
				X.error = 'The unit did not answer: no file made.';
				return D.update();
			}
			if (!writeBytes(ctx, path, bytes))
				return D.update();
			setPinned(ctx, path, true);
			D.close();
			ctx.status(`${syxName(name)} made: the volume’s records, no waves.`);
		} };
}
