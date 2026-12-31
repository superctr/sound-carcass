// The Korgs' EFFECTS (the M1R's and the 01R/W's), as blocks for fxpage.js: a program's oscillators or its drum kit's
// keys, or a combination's timbres as one card, at the left, each going to the buses A and B (into EFFECT 1) or C and
// D; EFFECT 1 and EFFECT 2 where the placement puts them, the outputs 3 and 4 pans mixing into the pair, the outputs at
// the right; the placement and, on the 01R/W, the dynamic modulation as control cards.  An effect's types, its
// parameters by the bytes they take and the texts they show, its groups, line and drawing are the effect tables'
// (maps/fx_<model>.json, make_korg_fx.py); a type chosen sets the type's initial values with it, one step to undo.

import { select, num } from '../../ui.js';
import { flowDiagram } from '../../fx_diagrams.js';
import { fxPage, assignGroup } from '../../fxpage.js';
import { item, group, ref, viewsOf } from '../../fx_synth.js';
import { partsCard } from '../../fx_parts.js';
import { typeBrowser } from '../../typebrowser.js';

const pad = (n) => String(n).padStart(2, '0');
const tables = (ctx) => (ctx.fx && ctx.fx.types ? ctx.fx : null);
// an effect's type by the value its type byte holds
export const typeAt = (ctx, v) => (tables(ctx) ? tables(ctx).types.find((t) => t.value === v) || null : null);
// a type's number and name, as the unit shows them
export const typeLabel = (t) => `${pad(t.n)} ${t.name}`;
// the effects' type parameters named from the tables once they are read: each type's number and name, as the browser
// lists them
const named = new WeakSet();
export function nameTypes(ctx) {
	const fx = tables(ctx);
	if (!fx || named.has(ctx.map))
		return;
	named.add(ctx.map);
	for (const r of ['Program', 'Combination', 'Multi Setup'].filter((x) => ctx.map.hasTop(x)))
		for (const e of [1, 2]) {
			const p = ctx.map.param(ctx.map.top(r).id, `Effect ${e} Type`);
			const T = (v) => typeAt(ctx, v);
			p.fmt = { ...p.fmt, labels: Array.from({ length: p.max - p.min + 1 }, (_, i) => (T(p.min + i) ? typeLabel(T(p.min + i)) : String(p.min + i))),
				text: (v) => (T(v) ? T(v).name : String(v)) };
		}
}

// ------------------------------------------------------------------ an effect's parameters

// A type's parameter as the store takes it: its byte (or two, the low first; or a bit; two's complement where signed)
// among the effect's, or the effect's balance (on both channels, or one half's); its texts as the unit's display
// gives them, with the unit
function textOf(fx, d) {
	const unit = !d.unit ? '' : d.unit === '%' ? '%' : ` ${d.unit}`;
	if (d.scale === 'balance')
		return (v) => (v <= 0 ? 'DRY' : v >= 100 ? fx.balance_end : `${100 - v}:${v}`);
	if (d.values)
		return (v) => `${d.values[v - d.min] ?? v}${unit}`;
	if (d.table) {
		const T = fx.tables[d.table];
		return (v) => `${T[v - d.min] ?? v}${unit}`;
	}
	return (v) => {
		const x = d.base + d.step * v;
		return `${d.min < 0 && x > 0 ? '+' : ''}${x.toFixed(d.digits)}${unit}`;
	};
}
const made = new WeakMap();
function cache(ctx) {
	let m = made.get(ctx.map);
	if (!m)
		made.set(ctx.map, m = new Map());
	return m;
}
// where an effect's bytes are in a record: its eight parameters' first, its two balances
function placeOf(ctx, at, e) {
	const P = (n) => ctx.map.param(at.id, n).offset;
	return { base: P(`Effect ${e} Parameter 1`), L: P(`Effect ${e} L Balance`), R: P(`Effect ${e} R Balance`) };
}
// a type's parameters on effect e of the record at at: [{ d, p }]
export function paramsOf(ctx, at, e, T) {
	const k = `${at.id}:${e}:${T.value}`, C = cache(ctx);
	if (C.has(k))
		return C.get(k);
	const { base, L, R } = placeOf(ctx, at, e);
	const out = T.params.map((d) => {
		const offset = d.at === 'bal' || d.at === 'balL' ? L : d.at === 'balR' ? R : base + d.at;
		const p = { name: `Effect ${e} ${d.key} ${d.name}`, short: d.name, offset, size: d.size || 1, bits: 8, min: d.min, max: d.max, group: `EFFECT ${e}` };
		if (d.at === 'bal')
			p.mirror = [R];
		if (d.field)
			p.field = d.field;
		if (d.signed)
			p.signed = true;
		const labels = d.values ? d.values.map((x, i) => textOf(tables(ctx), d)(d.min + i)) : null;
		p.fmt = { text: textOf(tables(ctx), d), labels, count: d.max - d.min + 1, center: d.min < 0 ? 0 : undefined };
		return { d, p };
	});
	C.set(k, out);
	return out;
}
// an effect's eight parameter bytes and its two balances as they are stored, whatever the type: what a type's change
// sets and its undo puts back
function bytesOf(ctx, at, e) {
	const k = `${at.id}:${e}:bytes`, C = cache(ctx);
	if (!C.has(k)) {
		const { base, L, R } = placeOf(ctx, at, e);
		// (local: set by the unit itself as the type changes, sent only as an undo puts them back)
		const b = (offset, name) => ({ name, offset, size: 1, bits: 8, min: 0, max: 255, local: true, group: `EFFECT ${e}`, fmt: { text: String, count: 256 } });
		C.set(k, [...Array.from({ length: 8 }, (_, i) => b(base + i, `Effect ${e} Byte ${i + 1}`)), b(L, `Effect ${e} L Balance Byte`), b(R, `Effect ${e} R Balance Byte`)]);
	}
	return C.get(k);
}

// What an effect's type chosen brings with it (store.follows): the type's initial values in its bytes, as the unit
// sets them itself, in the same step; so its undo puts the type before's back with them
export function korgFollows(ctx, at, p, v) {
	const m = /^Effect ([12]) Type$/.exec(p.name || '');
	const T = m && typeAt(ctx, v);
	if (!T || !T.bytes)
		return null;
	return bytesOf(ctx, at, +m[1]).map((q, i) => [q, i < 8 ? T.bytes[i] : T.balance[i - 8]]);
}

// the types an effect may take beside the other's: an exclusive type not beside one it excludes
function allowed(ctx, at, e) {
	const fx = tables(ctx), other = typeAt(ctx, ctx.store.get(at, `Effect ${3 - e} Type`));
	const shut = (t, o) => !!o && ((t.exclusive && fx.exclusive_with.includes(o.n)) || (o.exclusive && fx.exclusive_with.includes(t.n)));
	return fx.types.filter((t) => !shut(t, other)).sort((a, b) => a.n - b.n).map((t) => t.value);
}

// a type's drawing, with its size for the panel's reckoning
function drawing(T) {
	const pic = T && flowDiagram(T.flow);
	return pic ? { node: () => pic, size: { w: pic.w || 200, h: pic.h || 96 } } : null;
}

// an effect's types browsed (typebrowser.js): by their groups, each with its line and its drawing
export function korgTypeBrowser(ctx, at, e) {
	const S = ctx.store, fx = tables(ctx), p = S.param(at, `Effect ${e} Type`);
	return (o = {}) => typeBrowser({
		key: `${ctx.machine.id}:fx`, title: `Effect ${e} type`, store: S, at, p, only: o.cat ?? null,
		values: allowed(ctx, at, e), name: (v) => typeAt(ctx, v).name, num: (v) => pad(typeAt(ctx, v).n),
		cat: (v) => typeAt(ctx, v).cat, categories: fx.categories.map((label, value) => ({ value, label })),
		desc: (v) => typeAt(ctx, v).desc, drawing: (v) => flowDiagram(typeAt(ctx, v).flow),
		// (Escape puts back the type and the bytes it had)
		keep: {
			save: () => S.leaf(at).bytes.slice(),
			restore: (b) => {
				S.set(at, p, S.decode(b, p), false);
				for (const q of bytesOf(ctx, at, e))
					S.set(at, q, S.decode(b, q), false);
			},
		},
	});
}

// ------------------------------------------------------------------ the blocks

// where a pan sends a source: the buses A and B (A, B and the ratios between), C, C and D, D, all four, or as its
// program does
function destOf(label) {
	return label === 'C' ? 'C' : label === 'C+D' ? 'CD' : label === 'D' ? 'D' : label === 'ALL' ? 'ALL' : label === 'PRG' ? 'PRG' : 'AB';
}
const DEST_LABEL = { AB: 'A·B', C: 'C', CD: 'C+D', D: 'D', ALL: 'ALL', PRG: 'PRG' };

// an effect's card and panel
function effectBlock(ctx, at, e, mod) {
	const S = ctx.store, tp = S.param(at, `Effect ${e} Type`), T = typeAt(ctx, S.get(at, tp));
	const sw = `Effect ${e} Switch`, on = !!S.get(at, sw) && !!T && T.kind !== 'none';
	const ps = T ? paramsOf(ctx, at, e, T) : [];
	const moved = !!(mod && mod.on);
	const badge = `M${e}`;
	const it = ({ d, p }) => item(S, at, p, d.name, { primary: d.primary, badges: d.dynmod && moved ? [badge] : null, knob: !d.values });
	const groups = [];
	if (T && T.halves)
		T.halves.forEach((name, h) => groups.push(group(name, ps.filter((x) => x.d.half === h).map(it))));
	else if (T) {
		groups.push(group(tables(ctx).categories[T.cat] || 'Effect', ps.filter((x) => x.d.group === 'own').map(it)));
		groups.push(group('EQ', ps.filter((x) => x.d.group === 'eq').map(it)));
		groups.push(group('Balance', ps.filter((x) => x.d.group === 'bal').map(it)));
	}
	const pic = drawing(T);
	// (a type of two effects: each on its own line, the two halves of a parallel one on the left and right channels)
	const lines = T && T.halves ? T.halves.map((name, h) => [T.combination === 'serial' ? String(h + 1) : h ? 'R' : 'L', name]) : null;
	return {
		id: `fx${e}`, title: `EFFECT ${e}`, kind: 'insert', tag: T ? T.short : '', dtag: T ? T.name : '',
		on: ref(S, at, sw), off: !on, badges: moved ? [badge] : null,
		type: { store: S, at, p: tp, browse: korgTypeBrowser(ctx, at, e) },
		lines, primary: ps.filter((x) => x.d.primary).slice(0, 4).map(({ d, p }) => ref(S, at, p, d.short || d.name)),
		description: T ? T.desc : 'No effect.',
		drawing: pic ? pic.node : null, drawingSize: pic ? pic.size : null,
		groups: groups.filter((g) => g.items.length),
	};
}

// The page.  H: what the pages know of the unit (pages.js): where ('Program', 'Combination' or a 03R/W's 'Multi'), the
// sources ({ kind: 'osc', list: [{ t, pan, level }] } or { kind: 'keys' | 'timbres' | 'tracks', parts: [{ p, label,
// name, pan }], open(p) }), also the leaf the sources' pans are in where it is not at's (MULTI's tracks)
export function korgEffects(ctx, H) {
	const S = ctx.store, st = ctx.state, sel = st.fxSel, at = H.at, w01 = ctx.map.has(at.id, 'Effect 1 Mod Source');
	if (!tables(ctx))
		return null;
	nameTypes(ctx);
	const place = S.text(at, 'Effect Placement');
	const serial = place === 'SERIAL', two = place === 'PARALLEL 2';
	// where the buses C and D go: through the pans to the outputs (and EFFECT 2), or into EFFECT 2
	const cd = serial ? 'pan' : 'fx2';
	const blocks = [], wires = [], sources = [];
	const target = (dest) => (dest === 'AB' ? ['fx1'] : dest === 'ALL' ? ['fx1', cd] : dest === 'PRG' ? [] : [cd]);

	// ---------------------------------------------------------------- the sources
	const src = H.sources;
	if (src.kind === 'osc')
		for (const o of src.list) {
			const id = `osc${o.t}`, dest = destOf(o.pan ? S.text(at, o.pan) : 'A');
			sources.push(id);
			blocks.push({ id, title: `OSC ${o.t + 1}`, kind: 'source', tag: `→ ${o.pan ? S.text(at, o.pan) : DEST_LABEL[dest]}`,
				minis: [ref(S, at, o.level, 'Level')],
				description: `Oscillator ${o.t + 1}’s level${o.pan ? ' and where it goes: the buses A and B into EFFECT 1, C and D, or all four' : ', into the buses A and B'}.`,
				groups: [group('Output', [item(S, at, o.level, 'Level', { knob: true }), o.pan ? item(S, at, o.pan, 'Pan') : null])] });
			for (const t of target(dest))
				wires.push([id, t, 'ins']);
		}
	else {
		const one = { keys: 'Key', timbres: 'Timbre', tracks: 'Track' }[src.kind], many = `${one.toLowerCase()}s`;
		const C = partsCard({
			parts: src.parts.map((x) => ({ ...x, to: destOf(x.pan) })),
			dests: ['AB', 'C', 'CD', 'D', 'ALL', 'PRG'].map((k) => ({ key: k, label: DEST_LABEL[k], id: target(k)[0] || null, kind: 'ins' })),
			chosen: sel === src.kind, noun: src.kind === 'keys' ? 'keys' : 'parts', one,
			where: src.kind === 'keys' ? 'DRUM KIT' : 'MIXER', open: src.open,
			description: src.kind === 'keys' ? 'Where the kit’s keys go, by their pans: the buses A and B into EFFECT 1, C and D.'
				: `Where each ${one.toLowerCase()} goes, by its pan: the buses A and B into EFFECT 1, C and D.`,
		});
		C.block.id = src.kind;
		C.block.title = many.toUpperCase();
		C.block.tag = `${src.parts.length} ${many}`;
		sources.push(src.kind);
		blocks.push(C.block);
		wires.push(...C.wires.map(([, b, k]) => [src.kind, b, k]));
		if (src.parts.some((x) => destOf(x.pan) === 'ALL'))
			wires.push([src.kind, cd, 'ins']);
	}

	// ---------------------------------------------------------------- the effects, the pans, the outputs
	const mods = w01 ? [1, 2].map((e) => {
		const v = S.get(at, `Effect ${e} Mod Source`), T = typeAt(ctx, S.get(at, `Effect ${e} Type`));
		const ds = T ? T.params.filter((x) => x.dynmod) : [];
		return { e, on: !!v && ds.length > 0, T, d: ds.length ? { name: ds.map((x) => x.name).join(' · ') } : null };
	}) : [null, null];
	blocks.push(effectBlock(ctx, at, 1, mods[0]), effectBlock(ctx, at, 2, mods[1]));
	const pans = ['Output 3 Pan', 'Output 4 Pan'], panned = pans.some((n) => S.get(at, n));
	blocks.push({ id: 'pan', title: 'PAN 3·4', kind: 'send', levels: pans.map((n, i) => ref(S, at, n, `Out ${i + 3}`)),
		description: serial ? 'The buses C and D out on 3 and 4; their pans take them into EFFECT 2 too.'
			: two ? 'EFFECT 2’s outputs 3 and 4, panned into EFFECT 1.' : 'EFFECT 2’s outputs 3 and 4, panned into 1/L and 2/R too.',
		groups: [group('Pans', pans.map((n, i) => item(S, at, n, `Out ${i + 3}`, { knob: true })))] });
	if (serial)
		wires.push(['fx1', 'fx2', 'ins'], ['fx2', 'o12', 'out'], ['pan', 'o3', 'out'], ['pan', 'o4', 'out'], ...(panned ? [['pan', 'fx2', 'send']] : []));
	else
		wires.push(['fx1', 'o12', 'out'], ['fx2', 'o3', 'out'], ['fx2', 'o4', 'out'], ...(panned ? [['fx2', 'pan', 'send'], ['pan', two ? 'fx1' : 'o12', two ? 'ins' : 'out']] : []));
	const end = (id, title, description) => ({ id, kind: 'end', title, description });
	blocks.push(end('o12', 'OUT 1/L·2/R', 'The outputs 1/L and 2/R.'), end('o3', 'OUT 3', 'The output 3.'), end('o4', 'OUT 4', 'The output 4.'));

	// ---------------------------------------------------------------- the controls
	blocks.push({ id: 'place', title: 'PLACEMENT', kind: 'control', type: ref(S, at, 'Effect Placement'),
		description: 'Where the two effects stand: one after the other, or side by side.',
		groups: [group('Placement', [item(S, at, 'Effect Placement', 'Placement')])] });
	if (w01) {
		const rows = mods.map((m) => ({ n: `M${m.e}`, off: !S.get(at, `Effect ${m.e} Mod Source`),
			source: select(S, at, `Effect ${m.e} Mod Source`, { label: '', w: 110 }), target: m.d ? m.d.name : '—',
			range: [num(S, at, `Effect ${m.e} Mod Amount`, { label: '', w: 56 })], aim: m.d ? { id: `fx${m.e}`, badge: `M${m.e}`, label: `EFFECT ${m.e}` } : null }));
		blocks.push({ id: 'mod', title: 'MODULATION', kind: 'control',
			lines: mods.map((m) => [`M${m.e}`, m.on ? `${S.text(at, `Effect ${m.e} Mod Source`)} → ${m.d.name} ${S.text(at, `Effect ${m.e} Mod Amount`)}` : 'OFF', !m.on]),
			description: 'What moves each effect’s parameter, and how far.',
			groups: [assignGroup('Dynamic modulation', rows, ['Source', 'Parameter', 'Intensity'], { sourceW: 110, targetW: 130, rangeW: 64 })] });
		for (const m of mods)
			if (m.on)
				wires.push(['mod', `fx${m.e}`, 'ctl']);
	}

	const ids = new Set(blocks.map((b) => b.id));
	const seen = new Set();
	const fx = two ? [['fx2'], ['fx1']] : serial ? [['fx1'], ['fx2']] : [[['fx1'], ['fx2']]];
	return {
		key: `${ctx.machine.id}:${H.where}`, blocks,
		chain: [sources.map((x) => [x]), ...fx.map((c) => (Array.isArray(c[0]) ? c : [c])), [['o12'], ['o3'], ['o4']]],
		links: false, under: { pan: 'fx2', place: sources[0], ...(w01 ? { mod: sources[0] } : {}) },
		wires: wires.filter(([x, y, k]) => ids.has(x) && ids.has(y) && !seen.has(`${x}>${y}>${k}`) && seen.add(`${x}>${y}>${k}`)),
		selected: ids.has(sel) && !/^o\d/.test(sel) ? sel : 'fx1',
		choose: (id) => { st.fxSel = id; ctx.render(false); },
		again: () => ctx.render(false),
		move: null,
	};
}

// the page, drawn again where the routing changes (a type, a switch, the placement, a pan, a source's mode or bus, a
// modulation's source)
const ROUTING = /^Effect [12] (Type|Switch|Mod Source)$|^Effect Placement$|^Output [34] Pan$|^Oscillator Mode$|Pan$| Mode$| On$| Switch$/;
export function korgEffectsPage(ctx, H) {
	const d = korgEffects(ctx, H);
	if (!d)
		return [];
	for (const at of [H.at, H.also].filter(Boolean))
		ctx.store.bind(at, (q) => {
			if (q && ROUTING.test(q.name))
				ctx.render(false);
		});
	return [fxPage(d)];
}
export const korgEffectsViews = (ctx, H) => viewsOf(ctx, korgEffects(ctx, H));
