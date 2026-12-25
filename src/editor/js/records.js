// A sampler's memory as records by their numbers (a volume's performances, patches, partials; a set's patches and
// tones), with no edit buffer between: each kind's records looked up, their names read one by one for the lists, and a
// record chosen from those of its kind.  No machine's knowledge here: a family describes its kinds and hands them over.
//
// records(ctx, R) -> the kinds' ways.  R:
//   key          ctx.own's keys are led by it (`${key}names`, `${key}scans`, `${key}failed`, `${key}recs`)
//   where        where the records are, in a few words ('in memory' where not given)
//   kinds        { kind: { count, word, words (its name, its plural), top(n) the map's entry of record n, num(n) its
//                number as shown, name(leaf) its name ('' where it has none: an unused record), bytes (a name's read) } }
//   program()    where given, the program the unit runs, told afresh at each read of names: a promise of { id, names }
//                (names false: a program that keeps none, of which nothing is asked), or null where it is not known (a
//                unit not emulated, an unknown program, none loaded); where it changes, every record read under the one
//                before is taken as unread again (and changed() told)
//   names(kind, program)
//                where given, every name of a kind read another way than a request each (the emulated unit's memory,
//                where program() knows the program): a promise of whether they were (the leaves given their bytes), else
//                the requests are made; read again as a list opens

import { h } from './ui.js';
import { soundBox } from './strips.js';
import { view } from './view.js';
import { isHeld } from './midi.js';
import { platform } from './platform.js';

const range = (n) => Array.from({ length: n }, (_, i) => i);
// the words a list was filtered by, and whether it lists the unused ones, by kind (kept while the editor runs)
const filters = {};

export function records(ctx, R) {
	const S = ctx.store, own = ctx.own, K = R.kinds, k = R.key;
	const mine = (x, make) => own[`${k}${x}`] || (own[`${k}${x}`] = make());
	// a record's leaf, or null where the model has no such record (or n is none)
	const rec = (kind, n) => {
		if (n == null || n < 0 || n >= K[kind].count)
			return null;
		const c = mine('recs', () => new Map()), key = `${kind}:${n}`;
		if (!c.has(key)) {
			const name = K[kind].top(n);
			c.set(key, ctx.map.hasTop(name) ? ctx.map.top(name) : null);
		}
		return c.get(key);
	};
	const nameOf = (kind, n) => { const at = rec(kind, n); return at ? K[kind].name(at) : ''; };
	const seen = (at) => !!at && !!S.leaf(at).seen;
	// the records of a kind that have a name, and the one chosen whatever it has
	const used = (kind, cur) => range(K[kind].count).filter((n) => n === cur || (seen(rec(kind, n)) && !!nameOf(kind, n)));
	// a kind's records as a crumb's list: [{ pos, name, sel, go }]
	const listOf = (kind, cur, go) => used(kind, cur).map((n) => ({ pos: K[kind].num(n), name: nameOf(kind, n) || '—', sel: n === cur, go: () => go(n) }));

	// The program the unit runs, as R.program() tells it; a change takes every record read under the one before as
	// unread (blank), and its lists to be read again
	async function program() {
		if (!R.program)
			return null;
		const p = await R.program(), id = p ? p.id : null, was = own[`${k}program`];
		own[`${k}program`] = id;
		if (was !== undefined && was !== id) {
			for (const kind of Object.keys(K))
				for (let n = 0; n < K[kind].count; n++) {
					const at = rec(kind, n), l = at && S.leaf(at);
					if (l) {
						l.bytes.fill(0);
						l.seen = l.known = l.named = false;
					}
				}
			delete own[`${k}names`];
			delete own[`${k}failed`];
			if (R.changed)
				R.changed();
		}
		return p;
	}

	// The names of every record of a kind read once, a record a request (from the emulated unit's memory where R.names
	// reads them: each time, where `fresh`).  One pass of a kind at a time, which a second asker joins (alive() whether
	// it still wants it, step() told as names come); the pass ends early once none does, and a record that did not
	// answer is not asked again.  -> whether every name has been asked for
	function readNames(kind, alive = () => true, step = null, fresh = false) {
		const scans = mine('scans', () => ({}));
		if (!ctx.midi.connected())
			return Promise.resolve(true);
		const run = scans[kind] || (scans[kind] = { alive: [], step: [], p: null });
		run.alive.push(alive);
		if (step)
			run.step.push(step);
		if (!run.p)
			run.p = (async () => {
				const p = await program();
				// (after program(), which may have dropped them)
				const got = mine('names', () => ({})), failed = mine('failed', () => new Set());
				if (p && !p.names)
					return (got[kind] = true);
				if (got[kind] && !(fresh && p))
					return true;
				if (p && R.names && (await R.names(kind, p))) {
					got[kind] = true;
					run.step.forEach((f) => f());
					return true;
				}
				if (got[kind])
					return true;
				const todo = range(K[kind].count).map((n) => rec(kind, n)).filter((at) => at && !S.leaf(at).seen && !failed.has(at.base));
				for (let i = 0; i < todo.length; i++) {
					if (!run.alive.some((f) => f()))
						return false;
					if (i % 16 === 0) {
						ctx.status(`Reading the ${K[kind].words}’ names… (${i} of ${todo.length})`);
						run.step.forEach((f) => f());
					}
					const ok = await S.read(todo[i], K[kind].bytes);
					// (held: the unit out of reach, the rest asked again once it is back)
					if (isHeld(ok))
						return false;
					if (!ok)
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
	const named = (kind) => !!(own[`${k}names`] && own[`${k}names`][kind]);

	// A record chosen from the records of its kind, in a list with a filter: pick(n), n -1 for none where o.off
	// (o.offLabel its name); SHOW UNUSED lists the records without a name too, to start a new one
	function pick(e, kind, cur, take, o = {}) {
		if (e && e.stopPropagation)
			e.stopPropagation();
		const D = K[kind];
		let open = true;
		const build = () => {
			const f = (filters[kind] || '').trim().toLowerCase();
			const rows = [...(o.off ? [{ n: -1, pos: '', name: o.offLabel || 'OFF' }] : []), ...(filters.unused ? range(D.count) : used(kind, cur)).map((n) => ({ n, pos: D.num(n), name: nameOf(kind, n) || '—' }))]
				.filter((r) => !f || r.name.toLowerCase().includes(f) || r.pos.toLowerCase().includes(f));
			return [h('h3', {}, o.title || `Choose the ${D.word}`),
				h('div', { class: 'grid', style: { margin: '8px 0' } },
					h('input', { type: 'text', placeholder: 'Filter: part of a name, or a number', value: filters[kind] || '', spellcheck: 'false', autofocus: true,
						oninput: (ev) => { filters[kind] = ev.value; d.update(); } }),
					h('span', { class: 'hint' }, named(kind) || !ctx.midi.connected() ? `${used(kind, -1).length} ${D.words} ${R.where || 'in memory'}` : 'Reading the names…'),
					h('button', { class: filters.unused ? 'on' : null, title: 'List the unused ones too, to start a new one', onclick: () => { filters.unused = !filters.unused; d.update(); } }, 'SHOW UNUSED')),
				h('div', { class: 'wavelist' }, rows.map((r) => h('div', { class: 'it' + (r.n === cur ? ' sel' : ''), key: String(r.n), reveal: r.n === cur,
					onclick: () => { cur = r.n; d.close(); take(r.n); } }, h('span', { class: 'n' }, r.pos), h('span', {}, r.name)))),
				h('div', { class: 'grid', style: { marginTop: '10px' } }, h('span', { style: { flex: 1 } }), h('button', { onclick: () => d.close() }, 'Close'))];
		};
		const d = view.dialog(build, { cls: 'wide', onClose: () => { open = false; } });
		readNames(kind, () => open, () => d.update(), true).then(() => { if (open) d.update(); });
	}
	// a record's number and name in the mixer's name box, opening the list
	const box = (kind, n, take, o = {}) => soundBox(n < 0 ? '' : K[kind].num(n), n < 0 ? o.offLabel || 'OFF' : nameOf(kind, n) || '—', false,
		(e) => pick(e, kind, n, take, o), o.boxTitle || `Choose the ${K[kind].word}`);

	return { rec, nameOf, used, listOf, readNames, named, pick, box, program };
}

// A record's bytes written whole, in DT1s of 128 bytes gap ms apart: the values it changes, as a step to undo ([]
// where the record was never read)
export async function writeRecord(ctx, at, bytes, gap = 40) {
	const S = ctx.store, l = S.leaf(at), step = [];
	if (l.known)
		for (const p of ctx.map.block(at.id).params) {
			const old = S.decode(l.bytes, p), v = S.decode(bytes, p);
			if (!p.absent && old !== v)
				step.push({ at, p, old, v });
		}
	S.apply(at.base, bytes, true);
	S.leaf(at).bytes.set(bytes);
	for (let i = 0; i < bytes.length; i += 128) {
		ctx.midi.dt1(at.base + i, bytes.slice(i, i + 128));
		await platform.sleep(gap);
	}
	return step;
}
// the steps of a record's writes (and its extension's) as one step of the history
export function recordStep(ctx, steps) {
	if (!steps.length)
		return;
	ctx.store.record(steps);
	ctx.store.onEdit(steps[0].at, steps[0].p);
}
