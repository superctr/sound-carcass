// A sampler's partial on the tone page (the S-760, S-770, S-750 and SP-700; tonepage.js): PARTIAL, its own values set
// apart, then SMT in the WG's place (its four samples and how velocity mixes them), TVF, TVA and OUTPUT, and its one
// LFO; the patch's own page (its common values, its controllers and its keys).  The partials are the volume's records,
// each written as it is edited: a copy into one changes it in every patch that plays it.
//
// H: what the pages know (pages.js): n the partial's number, A its leaf; P the patch (null on PARTIAL, any partial of
// the volume) and run() the run of keys the partial plays there, runs() all of them; partialAt(n), label(n) a partial's
// leaf and its number and name; sampleName(n); nameBox(at); recBox(kind, n, pick, o) a record's box opening the list;
// names(kind) the volume's records of a kind that have a name, read first; go(block) a block of this partial shown;
// goKey(key) the partial a key plays

import { h, live, watchStore, watchSignal, signal, select, toggle, num, stack, filterPlot, velocityRanges, lfoTimeline, lfoWave, picture } from '../../ui.js';
import { slider, copyPairs, confirmCopy } from '../../strips.js';
import { noteName } from '../../map.js';
import { tonePage, ownPage } from '../../tonepage.js';
import { kit, envKit, TONE_COLORS, keyOf, paired, readLeaves, initFrom, gridRows, listCopy, nameList } from '../../tonekit.js';
import { hasInit, initData } from '../../library.js';
import { platform } from '../../platform.js';
import { lift } from '../../carry.js';

const range = (n) => Array.from({ length: n }, (_, i) => i);
const LO = 21, HI = 108;
export const S7_BLOCKS = ['PARTIAL', 'SMT', 'TVF', 'TVA', 'OUTPUT', 'LFO'];
// the partials' list: the page shown, the words looked for
const PL = { page: null, find: '' }, plChanged = signal();

// each block's parameters, a partial's names (the copies take them); PARTIAL alone is the whole partial but its name
const OWN = {
	SMT: /^(Slot \d |SMT Velocity Ctrl$|Number Of Sample$)/,
	TVF: /^(TVF |ENV )/,
	TVA: /^TVA /,
	OUTPUT: /^(Partial Level$|Panning$|Output Assign|Out Assign|Stereo MIX Level$)/,
	LFO: /^LFO /,
};
export function partialParams(ctx, at, id) {
	return ctx.map.block(at.id).params.filter((q) => !q.absent && (id && id !== 'PARTIAL' ? OWN[id].test(q.name) : !/ Name \d+$/.test(q.name))).map((q) => [at, q]);
}

// a block of a partial in a few words
const said = (ctx, at, x) => (ctx.map.has(at.id, x) ? ctx.store.text(at, x) : '');
const slotOn = (S, at, i) => S.get(at, `Slot ${i + 1} Sample Select`) >= 0;
const GLANCE = {
	SMT: (ctx, at, H) => range(4).filter((i) => slotOn(ctx.store, at, i)).map((i) => H.sampleName(ctx.store.get(at, `Slot ${i + 1} Sample Select`)) || '—').join(' · ') || 'no samples',
	TVF: (ctx, at) => (ctx.store.get(at, 'TVF Filter Mode') < 0 ? 'off' : `${said(ctx, at, 'TVF Filter Mode')} · cutoff ${said(ctx, at, 'TVF Cutoff')}`),
	TVA: (ctx, at) => `levels ${['TVA Level 1', 'TVA Level 2', 'TVA Level 3 (S)'].map((x) => said(ctx, at, x)).join(' · ')}`,
	OUTPUT: (ctx, at) => `level ${said(ctx, at, 'Partial Level')} · pan ${said(ctx, at, 'Panning')}`,
	LFO: (ctx, at) => `${said(ctx, at, 'LFO Wave Form')} · rate ${said(ctx, at, 'LFO Rate')}`,
	PARTIAL: (ctx, at, H) => GLANCE.SMT(ctx, at, H),
};

// the envelopes, TVF's (which moves the pitch too) and TVA's, on one time scale
function envs(ctx, at) {
	return envKit(ctx, [
		{ id: 'TVF', name: 'TVF', color: 'orange', at, times: ['TVF Time 1', 'TVF Time 2', 'TVF Time 3', 'TVF Time 4 (R)'],
			levels: ['TVF Level 0,4', 'TVF Level 1', 'TVF Level 2', 'TVF Level 3 (S)', 'TVF Level 0,4'] },
		{ id: 'TVA', name: 'TVA', color: 'green', at, times: ['TVA Time 1', 'TVA Time 2', 'TVA Time 3', 'TVA Time 4 (R)'],
			levels: [null, 'TVA Level 1', 'TVA Level 2', 'TVA Level 3 (S)', null] },
	]);
}

// the LFO's delay as ui.js's picture takes it: no fade and no offset, the wave from its delay's end
const lfoTiming = (S, at) => ({ get: () => ({ offKey: false, fadeIn: true, delay: S.get(at, 'LFO Delay'), fade: 0, off: 0, noFade: true }),
	set: (k, v) => { if (k === 'delay') S.set(at, 'LFO Delay', v); } });
// the depths of the LFO and the blocks they move
const DEPTHS = [['LFO Pitch Mod Depth', 'SMT', 'Pitch'], ['LFO TVF Mod Depth', 'TVF', 'TVF'], ['LFO TVA Mod Depth', 'TVA', 'TVA'], ['LFO Pan Mod Depth', 'OUTPUT', 'Pan']];
// the LFO small: three and a half cycles, flat until its delay
const lfoThumb = (S, at) => (w, hh) => picture({ w, h: hh, cls: 'env thumb', watch: watchStore(S, at, (q) => !q || /^LFO/.test(q.name)), draw: (g) => {
	const form = S.text(at, 'LFO Wave Form'), delay = S.get(at, 'LFO Delay') * w * 0.3 / 127, d = [];
	for (let x = 0; x <= w; x++)
		d.push(`${x},${(hh / 2 - (x < delay ? 0 : lfoWave(form, (x - delay) / w * 3.5)) * (hh / 2 - 3)).toFixed(1)}`);
	g.path('M' + d.join(' L'), { fill: 'none', stroke: 'accent', width: 1.5 });
} });

// the samples' velocity ranges as ui.js's picture takes them: a lane a sample
const slots = (S, at, H) => range(4).map((i) => ({ label: `${i + 1}`, color: TONE_COLORS[i], on: () => slotOn(S, at, i),
	name: () => (slotOn(S, at, i) ? H.sampleName(S.get(at, `Slot ${i + 1} Sample Select`)) || `Sample ${S.get(at, `Slot ${i + 1} Sample Select`) + 1}` : ''),
	vel: { lower: `Slot ${i + 1} SMT Vel Lower`, upper: `Slot ${i + 1} SMT Vel Upper`, fadeLower: `Slot ${i + 1} SMT Lower Fade Width`, fadeUpper: `Slot ${i + 1} SMT Upper Fade Width` } }));
// the sample chosen in SMT's picture (kept while the editor runs)
let slotSel = 0;

// ------------------------------------------------------------------ the keys a partial plays in its patch

// The run of the patch's keys the partial plays as a store of three values (the key strip's run under them): its
// lowest and highest keys, which take keys over from their neighbours or give them back, else leave them playing
// nothing, and how its keys are assigned (every key of the run set).  A gesture (the sets until the pointer is let go,
// or, with none held, a pause) works from the keys as they were at its start, so only its net change is made.
const GESTURE_IDLE = 600;
// (kept across the page's drawings, which each edit brings: the patch and partial it is of, the keys at its start;
// whether a pointer is held, while which a pause does not end it)
const gesture = { key: null, snap: null, idle: null, held: false };
{
	const doc = globalThis.document;
	if (doc && doc.addEventListener) {
		doc.addEventListener('pointerdown', () => { gesture.held = true; }, true);
		doc.addEventListener('pointerup', () => { gesture.held = false; gesture.snap = null; }, true);
	}
}
function runStore(ctx, H) {
	const S = ctx.store, P = H.P, note = S.param(H.A, 'TVF KF Point');
	const KEYS = { Lowest: { ...note, name: 'Lowest' }, Highest: { ...note, name: 'Highest' } };
	const run = () => H.run();
	const select = (k) => `Partial Select Key # ${k}`, assign = (k) => `Assign Type Key # ${k}`;
	const all = range(HI - LO + 1).map((i) => LO + i);
	const param = (at, n) => (typeof n === 'object' ? n : KEYS[n] || S.param(P, assign(run().lo)));
	const get = (at, n) => {
		const p = param(at, n), r = run();
		return !r ? 0 : p.name === 'Lowest' ? r.lo : p.name === 'Highest' ? r.hi : S.get(P, assign(r.lo));
	};
	// the keys at the gesture's start, until it ends
	const G = gesture, key = `${P.base}:${H.n}`;
	const done = () => { if (G.held) G.idle = platform.timer(done, GESTURE_IDLE); else G.snap = null; };
	const start = () => {
		if (!G.snap || G.key !== key) {
			const r = run();
			G.key = key;
			G.snap = { lo: r.lo, hi: r.hi, sel: all.map((k) => S.get(P, select(k))), asg: all.map((k) => S.get(P, assign(k))) };
		}
		platform.cancel(G.idle);
		G.idle = platform.timer(done, GESTURE_IDLE);
		return G.snap;
	};
	const set = (at, n, v) => {
		const p = param(at, n), r = run();
		if (!r)
			return;
		v = Math.round(Math.max(p.min, Math.min(p.max, v)));
		S.group(() => {
			if (p.name === 'Lowest' || p.name === 'Highest') {
				const o = start(), low = p.name === 'Lowest';
				const lo = low ? Math.min(v, o.hi) : o.lo, hi = low ? o.hi : Math.max(v, o.lo), kind = o.asg[o.lo - LO];
				all.forEach((k, i) => {
					const [want, how] = k >= lo && k <= hi ? [H.n, k >= o.lo && k <= o.hi ? o.asg[i] : kind] : k >= o.lo && k <= o.hi ? [-1, o.asg[i]] : [o.sel[i], o.asg[i]];
					if (S.get(P, select(k)) !== want)
						S.set(P, select(k), want);
					if (S.get(P, assign(k)) !== how)
						S.set(P, assign(k), how);
				});
				H.keep(lo, hi);
			} else
				range(r.hi - r.lo + 1).forEach((i) => S.set(P, assign(r.lo + i), v));
		});
	};
	return { param, get, set, text: (at, n) => param(at, n).fmt.text(get(at, n)), bind: (at, fn) => S.bind(P, fn), begin: () => S.begin(), end: () => S.end() };
}

// ------------------------------------------------------------------ copying

// what the tone page's things carry: the pipeline's cards (a block of the partial; PARTIAL the whole partial) and the
// runs of the key strip (another partial of the patch, `key:<n>` a key of its run).  A run onto a card copies that
// partial's block into this one (onto PARTIAL, the whole partial); a card onto a run, this partial's block into that
// partial; each confirmed (saying where the partial written to is played besides) and one step to undo.
const PARTIALS = {};
export function partialCarry(ctx, H) {
	const n = H.n, part = (p) => `PARTIAL ${H.num(p)}`;
	const at = (k) => {
		const K = keyOf(k);
		if (K.kind !== 'key' || !H.P)
			return null;
		const r = H.runs().find((x) => K.x >= x.lo && K.x <= x.hi);
		return r ? r.partial : null;
	};
	const copy = (from, to, id) => {
		const A = partialParams(ctx, H.partialAt(from), id), B = partialParams(ctx, H.partialAt(to), id);
		confirmCopy(id ? `Copy ${part(from)}’s ${id} into ${part(to)}’s?` : `Copy ${part(from)} into ${part(to)}?`,
			`${id ? `Its ${A.length} parameters.` : `Every parameter of the partial (${A.length}); its name stays.`}${H.shared(to)}`, async () => {
				if (!(await copyPairs(ctx.store, paired(A, B))))
					return ctx.status('The unit did not answer.');
				ctx.status(`${id ? `Partial ${H.num(from)}’s ${id}` : `Partial ${H.num(from)}`} copied into partial ${H.num(to)}.`);
			});
	};
	return {
		set: PARTIALS,
		lifts: (k) => {
			const K = keyOf(k);
			if (K.kind === 'card')
				return K.x === 'PARTIAL' ? { label: part(n), what: { from: n } } : { label: `${part(n)}’s ${K.x}`, what: { from: n, block: K.x } };
			const p = at(k);
			return p != null && p !== n ? { label: part(p), what: { from: p, run: true } } : null;
		},
		takes: (w, k) => {
			const K = keyOf(k);
			if (K.kind === 'keys')
				return w.run ? null : 'keys';
			if (K.kind === 'card')
				return w.run ? (K.x === 'PARTIAL' ? `${part(w.from)} → ${part(n)}` : `${part(w.from)}’s ${K.x} → ${part(n)}`) : null;
			const p = at(k);
			return w.run || p == null || p === n ? null : w.block ? `${part(n)}’s ${w.block} → ${part(p)}` : `${part(n)} → ${part(p)}`;
		},
		drop: (w, k) => {
			const K = keyOf(k);
			if (K.kind === 'card')
				copy(w.from, n, K.x === 'PARTIAL' ? null : K.x);
			else
				copy(n, at(k), w.block || null);
		},
	};
}
// a key strip's runs lifted: the run under the pointer as it is pressed
export function runLifter(C, keyAt) {
	let down = null;
	return {
		onpointerdown: (e) => {
			down = keyAt(e);
			const L = down && C.lifts(down);
			if (L)
				lift(C.set, down, L.label, L.what).onpointerdown(e);
		},
		onpointerleave: () => { if (down) lift(C.set, down).onpointerleave(); },
	};
}

// COPY FROM… of a block (id; null the whole partial) from another of the volume's partials, open at once while the
// volume's names are read: the patch's first, then the rest with a name; one picked is read where it lies (its
// samples' names with it), its block shown in a few words, COPY copies it (one step to undo)
export function partialFrom(ctx, H, id) {
	const S = ctx.store, n = H.n;
	const src = { p: null, read: null };
	let open = true, named = false;
	const mine = H.P ? [...new Set(H.runs().map((r) => r.partial))].filter((p) => p !== n) : [];
	const rest = () => H.used('partial').filter((p) => p !== n && !mine.includes(p));
	const pick = async (p) => {
		Object.assign(src, { p, read: null });
		d.update();
		const A = H.partialAt(p), alive = () => open && src.p === p;
		let got = await readLeaves(ctx, [A], alive);
		// (its samples' names, where the unit answers for them)
		for (const at of got === 'ok' && ctx.midi.connected() ? H.samplesOf(A) : [])
			if (alive())
				await S.read(at, 32);
		if (got) {
			src.read = got;
			d.update();
		}
	};
	const items = (ps) => ps.map((p) => ({ k: p, n: H.num(p), name: H.name(p) || '—' }));
	const ready = () => src.p != null && src.read === 'ok';
	const d = listCopy({ title: `Copy ${id ? `${id} ` : 'a partial '}from…  into partial ${H.num(n)}`, picked: () => src.p, pick, ready,
		lists: () => [...(mine.length ? [{ head: 'THIS PATCH', short: true, items: items(mine) }] : []),
			{ head: named ? 'THE VOLUME' : 'THE VOLUME  ·  Reading the names…', style: mine.length ? { height: '40vh' } : null, items: items(rest()) }],
		foot: () => (src.p == null ? '' : !src.read ? 'Reading…' : src.read !== 'ok' ? 'The unit did not answer.'
			: id ? [h('span', {}, 'Copies '), h('b', {}, `${H.num(src.p)} ${H.name(src.p)}’s ${id}`), ` (${GLANCE[id](ctx, H.partialAt(src.p), H)}) into partial ${H.num(n)}’s.${H.shared(n)}`]
				: [h('span', {}, 'Copies '), h('b', {}, `${H.num(src.p)} ${H.name(src.p)}`), ` into partial ${H.num(n)}; its name stays.${H.shared(n)}`]),
		copy: async () => {
			if (!(await copyPairs(S, paired(partialParams(ctx, H.partialAt(src.p), id), partialParams(ctx, H.A, id)))))
				return ctx.status('The unit did not answer.');
			ctx.status(id ? `Partial ${H.num(src.p)}’s ${id} copied into partial ${H.num(n)}.` : `Partial ${H.num(src.p)} copied into partial ${H.num(n)}.`);
		},
		onClose: () => { open = false; } });
	H.names('partial', () => open, () => d.update()).then(() => { named = true; if (open) d.update(); });
}

// ------------------------------------------------------------------ the partial

export function s7Partial(ctx, H, block) {
	const S = ctx.store, A = H.A;
	const { has, K, T, W, L, V, G, grows, lines, text } = kit(ctx);
	const { envPicture, envThumb } = envs(ctx, A);
	const watch = [watchStore(S, A)];
	const sl = (x) => slider(S, A, x);
	const b = (fn) => live(watchStore(S, A), () => h('b', {}, fn()));
	const tools = (id) => [{ label: 'COPY FROM…', title: `${id === 'PARTIAL' ? 'The whole partial' : id} from another partial`, run: () => partialFrom(ctx, H, id === 'PARTIAL' ? null : id) },
		...(hasInit(ctx, 'PARTIALS') ? [{ label: 'INIT', title: `${id === 'PARTIAL' ? 'The partial' : id} as the unit initialises it`, run: () => initPartial(id) }] : [])];
	// INIT, asked first: the block (PARTIAL: the partial but its name) as the unit's initial partial has it, one step
	const initPartial = async (id) => {
		const rows = await initData(ctx, 'PARTIALS'), list = partialParams(ctx, A, id), n = H.num(H.n);
		if (rows)
			confirmCopy(id === 'PARTIAL' ? `Initialise partial ${n}?` : `Initialise partial ${n}’s ${id}?`,
				`${id === 'PARTIAL' ? 'Every parameter but its name.' : `Its ${list.length} parameters.`}${H.shared(H.n)}`, () => {
					initFrom(ctx, rows, A.base, list);
					ctx.status(id === 'PARTIAL' ? `Partial ${n} initialised.` : `Partial ${n}’s ${id} initialised.`);
				}, 'INIT');
	};
	const keys = H.P && H.run() ? runStore(ctx, H) : null;
	const keysText = () => { const r = H.run(); return r ? (r.lo === r.hi ? noteName(r.lo) : `${noteName(r.lo)}–${noteName(r.hi)}`) : '—'; };

	// SMT: the samples as rows, beside them their velocity ranges
	const cur = Math.min(3, slotSel);
	const sub = has(A, 'Slot 1 Sub-Sample Parameter enable');
	const vals = [['Level', 'Level'], ['Panning', 'Pan'], ['Coarse Tune', 'Coarse'], ['Fine Tune', 'Fine'], ['Pitch KF', 'Pitch KF'], ['SMT Vel Lower', 'Vel lo'],
		['SMT Vel Upper', 'Vel hi'], ['SMT Lower Fade Width', 'Fade lo'], ['SMT Upper Fade Width', 'Fade hi']];
	const sample = (i) => live(watchStore(S, A, (q) => !q || q.name === `Slot ${i + 1} Sample Select`), () => {
		const v = S.get(A, `Slot ${i + 1} Sample Select`);
		return H.recBox('sample', v, (x) => { S.set(A, `Slot ${i + 1} Sample Select`, x); ctx.render(false); }, { off: true });
	});
	const table = gridRows('Samples', 9, 26 + 4 * 30, `12px 116px repeat(${vals.length}, 38px)${sub ? ' 30px' : ''}`, ['', 'Sample', ...vals.map(([, l]) => l), sub ? 'Sub' : null],
		range(4).map((i) => [h('i', { class: slotOn(S, A, i) ? null : 'off' }, String(i + 1)), sample(i), vals.map(([x]) => num(S, A, `Slot ${i + 1} ${x}`, { label: '', w: 38 })),
			sub ? toggle(S, A, `Slot ${i + 1} Sub-Sample Parameter enable`, { label: '' }) : null]));
	const smtTag = () => { const k = range(4).filter((i) => slotOn(S, A, i)).length; return `${k} of 4 samples${S.get(A, 'SMT Velocity Ctrl') ? ', mixed by velocity' : ''}`; };

	// what the LFO moves
	const depths = DEPTHS.filter(([x]) => has(A, x));
	const lfoTo = () => [...new Set(depths.filter(([x]) => S.get(A, x) !== 0).map(([, to]) => to))];
	const moves = () => depths.map(([x, , l]) => [l, S.get(A, x)]).filter(([, v]) => v).map(([l]) => `${l} ${text(A, depths.find((d) => d[2] === l)[0])}`).join(' · ') || 'nothing';
	const wave = G('Wave', L(A, 'LFO Wave Form', 'Form', 116), K(A, 'LFO Rate', 'Rate'), T(A, 'LFO Key Sync', 'Key sync'), K(A, 'LFO Detune', 'Detune'));
	const delay = G('Delay', K(A, 'LFO Delay', 'Delay'), K(A, 'LFO Delay KF', 'Delay KF'));
	const depth = G('Depth', ...depths.map(([x, , l]) => K(A, x, l)));

	const outputs = [['Output Assign (stereo+6outs)', 'Stereo + 6'], ['Out Assign (8outs)', '8 outs'], ['Output Assign (8outs)', '8 outs'], ['Out Assign (4stereo)', '4 stereo'], ['Output Assign', 'Output']]
		.filter(([x]) => has(A, x));
	const blocks = [
		{ id: 'PARTIAL', title: 'PARTIAL', kind: 'own', watch, tag: () => `${H.name(H.n) || '—'}${keys ? ` · ${keysText()}` : ''}`,
			card: { waves: [keys ? live(watch, () => H.recBox('partial', H.n, H.assign, { off: true })) : b(() => H.name(H.n) || '—')], rows: [...(keys ? [['Keys', live(watchStore(S, H.P), () => h('b', {}, keysText()))]] : []),
				['Tune', b(() => `${text(A, 'Coarse Tune')} · ${text(A, 'Fine Tune')}`)]] },
			lines: lines([G('Partial', { node: H.nameBox(A), cols: 3, h: 50 }), G('Tune', K(A, 'Coarse Tune', 'Coarse'), K(A, 'Fine Tune', 'Fine')),
				keys ? G('Keys in this patch', { node: num(keys, A, 'Lowest', { label: 'Lowest', w: 44 }), cols: 1, h: 50 }, { node: num(keys, A, 'Highest', { label: 'Highest', w: 44 }), cols: 1, h: 50 },
					{ node: select(keys, A, 'Assign', { label: 'Assign', w: 80 }), cols: 2, h: 50 }) : null]),
			picture: { title: 'Partials', min: 200, tall: 420, wrap: true,
				tools: [h('input', { type: 'text', class: 'find', placeholder: 'Find', value: PL.find, spellcheck: 'false', oninput: (e) => { PL.find = e.value || ''; PL.page = null; plChanged.emit(); } })],
				draw: (w, hh) => nameList(w, hh, { watch: [watch, watchSignal(plChanged)].flat(), at: PL, turned: () => plChanged.emit(), held: H.held, channel: H.channel, key: () => (keys ? H.run().lo : null),
					entries: () => { const f = PL.find.trim().toLowerCase(); return H.used('partial').map((p) => [p, H.num(p), H.name(p) || '']).filter(([, n, name]) => !f || name.toLowerCase().includes(f) || n.includes(f)); },
					cur: () => H.n, pick: (p) => { if (p !== H.n) H.pick(p); } }) },
			tools: tools('PARTIAL') },
		{ id: 'SMT', title: 'SMT', kind: 'path', watch, tag: smtTag,
			card: { lines: () => range(4).map((i) => [String(i + 1), slotOn(S, A, i) ? H.sampleName(S.get(A, `Slot ${i + 1} Sample Select`)) || `Sample ${S.get(A, `Slot ${i + 1} Sample Select`) + 1}` : '—', !slotOn(S, A, i)]) },
			lines: lines([table]), side: G('Mix', T(A, 'SMT Velocity Ctrl', 'By velocity')),
			picture: { title: 'Velocity', min: 200, tall: 420, draw: (w, hh) => velocityRanges(S, A, slots(S, A, H), cur, { w, h: hh, pick: (i) => { slotSel = i; ctx.render(false); } }) },
			tools: tools('SMT') },
		{ id: 'TVF', title: 'TVF', kind: 'path', color: 'orange', watch, tag: () => GLANCE.TVF(ctx, A),
			card: { rows: [['Mode', select(S, A, 'TVF Filter Mode', { label: '' })], ['Cutoff', sl('TVF Cutoff')], ['Resonance', sl('TVF Resonance')]], thumb: envThumb('TVF') },
			lines: lines([G('Filter', W(A, 'TVF Filter Mode', 'Mode'), K(A, 'TVF Cutoff', 'Cutoff'), K(A, 'TVF Resonance', 'Resonance')),
				{ title: 'Response', ...grows(filterPlot(S, A, { type: 'TVF Filter Mode', cutoff: 'TVF Cutoff', resonance: 'TVF Resonance' }, { w: 5 * 68 - 20, h: 70 }), 5, 84) },
				G('Envelope', K(A, 'ENV TVF Depth', 'Depth'), K(A, 'ENV Pitch Depth', 'Pitch'))],
			[G('Cutoff velocity', V(A, 'TVF Velocity Curve Type', 'Curve'), K(A, 'TVF Velocity Curve Ratio', 'Ratio'), K(A, 'TVF Cutoff Velocity Sensitivity', 'Sens')),
				G('Key follow', V(A, 'TVF KF Point', 'Point'), K(A, 'TVF Cutoff KF', 'Cutoff'), K(A, 'ENV Depth KF', 'Depth')),
				G('Times', K(A, 'TVF Time Velocity Sensitivity', 'Velocity'), K(A, 'TVF Release Velocity Sensitivity', 'Release'), K(A, 'ENV Time KF', 'Time KF'))]),
			picture: envPicture('TVF'), tools: tools('TVF') },
		{ id: 'TVA', title: 'TVA', kind: 'path', color: 'green', watch, tag: () => GLANCE.TVA(ctx, A),
			card: { rows: [['Vel ratio', sl('TVA Velocity Curve Ratio')], ['Level KF', sl('TVA Level KF')]], thumb: envThumb('TVA') },
			lines: lines([G('Velocity', V(A, 'TVA Velocity Curve Type', 'Curve'), K(A, 'TVA Velocity Curve Ratio', 'Ratio')),
				G('Key follow', V(A, 'TVA KF Point', 'Point'), K(A, 'TVA Level KF', 'Level')),
				G('Times', K(A, 'TVA Time Velocity Sensitivity', 'Velocity'), K(A, 'TVA Release Velocity Sensitivity', 'Release'), K(A, 'TVA ENV Time KF', 'Time KF'))]),
			picture: envPicture('TVA'), tools: tools('TVA') },
		{ id: 'OUTPUT', title: 'OUTPUT', kind: 'path', watch, tag: () => GLANCE.OUTPUT(ctx, A),
			card: { rows: [['Level', sl('Partial Level')], ['Pan', sl('Panning')], ...outputs.slice(0, 1).map(([x]) => ['Output', select(S, A, x, { label: '' })])] },
			lines: lines([G('Output', K(A, 'Partial Level', 'Level'), K(A, 'Panning', 'Pan'), K(A, 'Stereo MIX Level', 'Stereo mix')),
				G('Outputs', ...outputs.map(([x, l]) => L(A, x, l, 100)))]),
			tools: tools('OUTPUT') },
		{ id: 'LFO', title: 'LFO', kind: 'mod', color: 'accent', wire: 'accent', to: lfoTo, watch, tag: () => GLANCE.LFO(ctx, A),
			card: { rows: [['Form', select(S, A, 'LFO Wave Form', { label: '' })], ['Rate', sl('LFO Rate')], ['Moves', b(moves)]], thumb: lfoThumb(S, A) },
			lines: depths.length > 3 ? lines([wave, delay], [depth]) : lines([wave, delay, depth]),
			picture: { title: 'Wave from key on', tall: 380, min: 150, draw: (w, hh) => lfoTimeline(S, A, 'LFO ', { w, h: hh, timing: lfoTiming(S, A) }) },
			tools: tools('LFO') },
	];
	return tonePage({ key: `partial:${ctx.machine.id}`, blocks, selected: block, choose: (id) => H.go(id), again: () => ctx.render(false), carry: H.P ? partialCarry(ctx, H) : null });
}

// ------------------------------------------------------------------ the patch's own page

// The patch's own values: PATCH (its name and program, its output and tune), VOICE and OFFSETS; KEYS (the runs, and
// the keys chosen on the strip given a partial and an assignment) beside OUTPUTS; CONTROL (what the bender,
// aftertouch, modulation and a controller move).  The groups less used ranked by how often the library's patches
// leave them alone.  o: tools (COPY FROM… and INIT), keys() the keys chosen, choose(lo, hi), chosen() their
// controls
export function s7PatchOwn(ctx, H, o) {
	const S = ctx.store, P = H.P;
	const { has, K, T, W, L, V, G, lines } = kit(ctx);
	const rank = (g, r) => g && { ...g, rank: r };
	const outs = [['Output Assign (stereo+6outs)', 'Stereo + 6'], ['Out Assign (8outs)', '8 outs'], ['Out Assign (4stereo)', '4 stereo'], ['Output Assign', 'Output']].filter(([x]) => has(P, x));
	const name = G('Patch', { node: H.nameBox(P), cols: 3, h: 50 }, V(P, 'Program Change #', 'Program'));
	const out = G('Output', K(P, 'Patch Level', 'Level'), K(P, 'Total Panning', 'Pan'), K(P, 'Stereo MIX Level', 'Stereo mix'));
	const outputs = outs.length ? { title: 'Outputs', items: [{ node: stack(outs.map(([x, l]) => select(S, P, x, { label: l, w: 110 }))), cols: 2, h: 50 * outs.length }] } : null;
	const tune = G('Tune', V(P, 'Octave Shift', 'Octave'), K(P, 'Coarse Tune', 'Coarse'), K(P, 'Fine Tune', 'Fine'));
	const voice = rank(G('Voice', T(P, 'Priority', 'Priority'), K(P, 'Analog Feel', 'Analog feel'), T(P, 'One Shot Mode', 'One shot')), 5);
	const mix = G('Sample mix', W(P, 'SMT Ctrl Select', 'Control', 2), K(P, 'SMT Ctrl Sensitivity', 'Sens'));
	const offsets = rank(G('Offsets', K(P, 'Cutoff Offset', 'Cutoff'), K(P, 'TVF Resonance Offset', 'Resonance'), K(P, 'Velocity Sensitivity Offset', 'Velocity'),
		K(P, 'TVA Attack Offset', 'Attack'), K(P, 'TVA Release Offset', 'Release')), 2);
	const lfo = (src) => [K(P, `${src} LFO Rate Ctrl`, 'Rate'), K(P, `${src} LFO Pitch Depth`, 'Pitch'), K(P, `${src} LFO TVF Depth`, 'TVF'), K(P, `${src} LFO TVA Depth`, 'TVA'),
		K(P, `${src} LFO Pan Depth`, 'Pan')];
	const bender = G('Bender', K(P, 'Bender Pitch Ctrl Up', 'Up'), K(P, 'Bender Pitch Ctrl Down', 'Down'), K(P, 'Bender TVF Ctrl', 'TVF'), K(P, 'Bender TVA Ctrl', 'TVA'));
	const after = rank(G('Aftertouch', K(P, 'After Touch Pitch Ctrl', 'Pitch'), K(P, 'After Touch TVF Ctrl', 'TVF'), K(P, 'After Touch TVA Ctrl', 'TVA')), 4);
	const afterLfo = rank(G('Aftertouch LFO', ...lfo('After Touch')), 1);
	const mod = G('Modulation LFO', ...lfo('Modulation'));
	const ctl = rank(G('Controller', L(P, 'Controller Select', 'Source', 80), K(P, 'Controller Pitch Ctrl', 'Pitch'), K(P, 'Controller TVF Ctrl', 'TVF'), K(P, 'Controller TVA Ctrl', 'TVA')), 3);
	const ctlLfo = rank(G('Controller LFO', ...lfo('Controller')), 6);
	// CONTROL's two lines on one grid: the boxes under each other as wide, the narrower filled out with empty columns
	const colsIn = (g) => (g ? g.items.reduce((a, i) => a + i.cols, 0) : 0);
	const even = (a, b) => [a, b].map((g) => g && { ...g, items: [...g.items, ...range(Math.max(colsIn(a), colsIn(b)) - colsIn(g)).map(() => ({ node: h('span'), cols: 1, h: 0 }))] });
	const [modC, afterLfoC] = even(mod, afterLfo), [benderC, ctlC] = even(bender, ctl), [afterC, ctlLfoC] = even(after, ctlLfo);

	// KEYS: the runs, a row each: its keys, its partial (a click chooses another), how its keys are assigned, EDIT and
	// DELETE
	const RUNS_H = 150, COLS = '84px 260px 100px 64px 78px';
	const runs = { title: 'Runs', items: [{ cols: 14, h: RUNS_H, node: live(watchStore(S, P, (q) => !q || /Key # \d+$/.test(q.name)), () => {
		const rs = o.runs();
		return h('div', { class: 'wavelist sruns', style: { height: `${RUNS_H}px` } }, rs.length ? rs.map((r) => h('div', { class: 'it', key: `r${r.lo}`, style: { gridTemplateColumns: COLS } },
			h('span', { class: 'n' }, r.pos), h('span', { class: 'rname', title: 'Choose the run’s partial', onclick: r.pick }, h('span', { class: 'n' }, r.num), ` ${r.name}`), r.assign,
			h('button', { class: 'go', title: 'Edit the run’s partial', onclick: r.edit }, 'EDIT'),
			h('button', { title: 'The run’s keys play nothing', onclick: r.remove }, 'DELETE')))
			: h('div', { class: 'hint' }, 'No key plays a partial: click the strip over the keys to give them one.'));
	}) }] };
	const sec = (id, title, forms, x = {}) => ({ id, title, forms, ...x });
	const patch = sec('PATCH', 'PATCH', [{ lines: lines([name, out, tune]) }, { lines: lines([name, out], [tune]) }, { lines: lines([name], [out, tune]) }], { tools: o.tools });
	const voiceSec = sec('VOICE', 'VOICE', [{ lines: lines([voice, mix]) }, { lines: lines([voice], [mix]) }]);
	const offSec = sec('OFFSETS', 'OFFSETS', [{ lines: lines([offsets]) }]);
	const keysSec = sec('KEYS', 'KEYS', [{ lines: lines([runs]) }]);
	const outSec = outputs ? sec('OUTPUTS', 'OUTPUTS', [{ lines: lines([outputs]) }]) : null;
	const control = sec('CONTROL', 'CONTROL', [{ lines: lines([modC, benderC, afterC], [afterLfoC, ctlC, ctlLfoC]) },
		{ lines: lines([modC, benderC], [afterLfoC, ctlC], [afterC, ctlLfoC]) }]);
	return ownPage({ key: `own:${ctx.machine.id}`, shown: `${P.base}`, rows: [[patch, voiceSec, offSec], [keysSec, outSec].filter(Boolean), [control]],
		narrow: [[patch], [voiceSec, offSec], [keysSec, outSec].filter(Boolean), [control]], again: () => ctx.render(false) });
}
