// The GS effects page (EFFECTS on a Sound Canvas, and on a GM mode over a GS map), as blocks for fxpage.js: the parts
// as one source, where each goes (their sends are MIXER's); the insertion effect (EFX) with its type, sends and
// parameters and its two controls, where the machine has one; the reverb, the chorus and the delay in a column; the
// equalizer, which takes the parts whose EQ is on and, by its switch, the insertion effect; the output.  A machine
// with fewer blocks shows fewer cards.

import { h, select, choice, num, toggle } from './ui.js';
import { slider } from './strips.js';
import { platform } from './platform.js';
import { scDiagram } from './fx_diagrams.js';
import { fxPage, assignGroup } from './fxpage.js';
import { item, group, ref, viewsOf } from './fx_synth.js';
import { partsCard } from './fx_parts.js';
import { pickList } from './rowpick.js';
import { efxGroups, efxParam, GS_REVERB, GS_CHORUS } from './gs.js';

const range = (n) => Array.from({ length: n }, (_, i) => i);
// a part's sends by the map's names: reverb, chorus, delay
const SENDS = [['R', /^Reverb Send Level/], ['C', /^Chorus Send Level/], ['D', /^Delay Send Level/]];

// what the page knows of the map: the parts' send parameters, the extension's EQ and EFX switches
function partsOf(G) {
	const names = (G.map.block(G.part(0).id).params || []).map((q) => q.name);
	const sends = SENDS.map(([k, re]) => [k, names.find((n) => re.test(n))]).filter(([, n]) => n);
	const ext = G.ext(0);
	return { sends, eq: ext && G.has(ext, 'EQ ON/OFF') ? 'EQ ON/OFF' : null, efx: ext && G.has(ext, 'Part EFX Assign') ? 'Part EFX Assign' : null };
}

// the insertion effect's types: the unit's presets (maps/sc_efx.json) and, where it has them, the User Effects as their
// source types, the list showing one set or the other
let efxShown = null, efxRead = null;
function efxTypes(ctx, G) {
	const S = G.store, E = G.efx, T = G.userEfxTypes;
	const presets = (ctx.scEfx || {}).types || [];
	const users = T && S.leaf(T).seen ? range(64).map((pp) => {
		const n = String(pp + 1).padStart(2, '0');
		const src = presets.find((t) => t.msb === S.get(T, `User Effect ${n} Type`) && t.lsb === S.get(T, `User Effect ${n} Type LSB`));
		return src && { ...src, msb: 0x40, lsb: pp, label: `${n}x ${src.name}` };
	}).filter(Boolean) : [];
	const types = [...presets, ...users];
	const typeOf = () => types.find((t) => t.msb === S.get(E, 'EFX Type') && t.lsb === S.get(E, 'EFX Type LSB'));
	const shown = T ? efxShown || (S.get(E, 'EFX Type') === 0x40 ? 'user' : 'preset') : 'preset';
	const list = shown === 'user' ? users : presets;
	// the type chosen: both bytes, even one the store holds already (the unit takes neither alone), and the type's
	// defaults, which the unit sets, read back
	const choose = (t) => {
		S.group(() => { S.set(E, 'EFX Type', t.msb, true, true); S.set(E, 'EFX Type LSB', t.lsb, true, true); });
		S.flush();
		platform.cancel(efxRead);
		efxRead = platform.timer(() => S.read(E).then(() => ctx.render(false)), 300);
	};
	const off = list.includes(typeOf()) ? 0 : 1;
	const typeParam = { name: 'EFX Type', min: 0, max: Math.max(list.length - 1 + off, 0),
		fmt: { labels: [...(off ? ['—'] : []), ...list.map((x) => x.label || `${String(x.n).padStart(2, '0')} ${x.name}`)] } };
	const typeStore = { param: (at, p) => p, bind: (at, f) => S.bind(E, f), get: () => list.indexOf(typeOf()) + off,
		set: (at, p, v) => list[v - off] && choose(list[v - off]) };
	const listParam = { name: 'The unit\'s types or the User Effects', min: 0, max: 1, fmt: { labels: ['Preset', 'User'], text: (v) => ['Preset', 'User'][v] } };
	const listStore = { param: (at, p) => p, bind: () => {}, get: () => (shown === 'user' ? 1 : 0), set: (at, p, v) => { efxShown = v ? 'user' : 'preset'; ctx.render(false); } };
	return { typeOf, list, typeStore, typeParam, listStore, listParam, hasUsers: !!T, any: types.length > 0 };
}

const DOES = {
	ctl: 'Two controllers, each moving the parameter its type gives it.',
	rev: 'Rooms, halls, a plate and delays, by its macro.',
	cho: 'Choruses, a flanger and short delays, by its macro.',
	dly: 'A delay of three taps: centre, left and right.',
	eq: 'A two-band equalizer on the parts whose EQ is on.',
	out: 'The mix of every part and effect.',
};

// what an insertion effect's type is, by the group the unit lists it in
function efxDoes(t) {
	if (!t.params.length)
		return 'Passes the sound on unchanged.';
	if (/^Series/.test(t.group))
		return `${t.name}: effects in series, each on what the one before gives.`;
	if (/^Parallel/.test(t.group))
		return `${t.name}: two effects side by side, their outputs mixed.`;
	return t.group && t.group !== 'Others' ? `${t.name}, one of the ${t.group.toLowerCase()} types.` : `${t.name}.`;
}

// G: the GS area (gs.js gsArea)
// more: groups a GM mode adds to a block's panel, by the block's id (the GM2 reverb's and chorus's universal messages)
export function scEffects(ctx, G, more = {}) {
	const S = G.store, C = G.common, E = G.efx, st = ctx.state;
	const K = partsOf(G);
	const parts = range(G.parts).filter((p) => G.reaches(G.group(p)));
	const blocks = [], wires = [];
	const sel = st.fxSel;
	const hasDelay = G.has(C, 'Delay Macro');
	const name = (n) => (G.has(C, n) ? n : null);
	const it = (at, n, label, o) => (G.has(at, n) ? item(S, at, n, label, o) : null);

	// ---------------------------------------------------------------- the parts
	// one card: where each part goes; their levels, pans and sends are MIXER's, their EFX and EQ switches and the voices
	// kept for them this page's too
	const reserve = G.has(C, /^Voice Reserve/) ? (G.map.block(C.id).params || []).filter((q) => /^Voice Reserve/.test(q.name)) : [];
	const throughEq = (p) => K.eq && G.eq && S.get(G.ext(p), K.eq);
	const openMixer = (p) => {
		if (p != null) {
			st.gsPart = st.revealPart = p;
			st.gsGroup = G.group(p);
		}
		ctx.goto(st.mode, 'Mixer');
	};
	// in the panel a row a part, its EFX and EQ switches, the parts chosen set together
	const efxOn = K.efx && E, eqOn = K.eq && G.eq;
	const list = efxOn || eqOn ? pickList({ id: `${ctx.machine.id}:${st.mode}:parts`, title: 'Parts', keys: parts, at: (p) => G.ext(p), store: S,
		label: (p) => G.label(p), tip: (p) => `Part ${G.label(p)} on MIXER`, open: openMixer, render: () => ctx.render(false), w: (efxOn ? 56 : 0) + (eqOn ? 50 : 0),
		cells: (p, M) => [efxOn ? toggle(M, G.ext(p), K.efx, { label: 'EFX' }) : null, eqOn ? toggle(M, G.ext(p), K.eq, { label: 'EQ' }) : null] }) : null;
	const P = partsCard({
		list,
		parts: parts.map((p) => ({ p, label: G.label(p), to: K.efx && E && S.get(G.ext(p), K.efx) ? 'efx' : throughEq(p) ? 'eq' : 'out' })),
		dests: [{ key: 'efx', label: 'EFX', id: 'efx', kind: 'ins' }, { key: 'eq', label: 'EQ', id: 'eq' }, { key: 'out', label: 'OUT', id: 'out' }],
		open: openMixer,
		group: (p) => G.group(p),
		description: `Where each part goes: ${[K.efx && E ? 'through the insertion effect' : null, K.eq && G.eq ? 'through the equalizer' : null].filter(Boolean).concat(['straight to the output']).join(', ').replace(/, (?=[^,]*$)/, ' or ')}.`,
		extra: [...(reserve.length ? [{ title: 'Voice reserve', node: h('div', { class: 'grid16' }, reserve.map((q) => num(S, C, q.name, { label: q.name.replace('Voice Reserve ', ''), w: 40 }))),
				cols: 9, h: 70 }] : [])],
	});
	blocks.push(P.block);
	wires.push(...P.wires);

	// ---------------------------------------------------------------- the insertion effect and its controls
	const T = E ? efxTypes(ctx, G) : null;
	if (E) {
		const t = T.typeOf();
		const aims = new Map(), lines = [], rows = [];
		for (const c of [1, 2]) {
			const p = t && t.params.find((x) => x.ctrl === c);
			const src = S.text(E, `EFX Control Source ${c}`), dep = S.text(E, `EFX Control Depth ${c}`);
			const off = !S.get(E, `EFX Control Source ${c}`) || !p;
			if (!off)
				aims.set(p.name, [...(aims.get(p.name) || []), `C${c}`]);
			lines.push([String(c), off ? (p ? 'OFF' : 'moves nothing') : `${src} → ${p.name} · ${dep}`, off]);
			rows.push({ n: c, off, source: select(S, E, `EFX Control Source ${c}`, { label: '', w: 110 }),
				target: h('span', { class: 'tgt' }, p ? p.name : 'nothing in this type'), range: [slider(S, E, `EFX Control Depth ${c}`)],
				aim: off ? null : { id: 'efx', badge: `C${c}`, label: 'EFX' } });
		}
		const badges = [...new Set([...aims.values()].flat())];
		const typed = t ? efxGroups(t).map((gr) => group(gr.title, gr.params.map(([d, label]) => {
			const q = efxParam(ctx, S, E, d);
			return item(S, E, q, label, { key: `efx:${d.addr}`, badges: aims.get(d.name) || null, primary: !!d.ctrl, knob: !q.fmt.labels });
		}))) : [group('Parameters', range(20).map((i) => it(E, `EFX Parameter ${i + 1}`, `${i + 1}`, { knob: true })))];
		const prim = t ? t.params.filter((d) => d.ctrl).slice(0, 4).map((d) => ({ store: S, at: E, p: efxParam(ctx, S, E, d), label: d.name })) : [];
		const pic = t ? scDiagram(t.n) : null;
		const sendIt = (n, label) => it(E, n, label, { knob: true });
		blocks.push({ id: 'efx', title: 'EFX', kind: 'insert', badges,
			type: T.any ? { store: T.typeStore, at: E, p: T.typeParam } : null,
			minis: [['EFX Send Level to Reverb', 'Rev'], ['EFX Send Level to Chorus', 'Cho'], ['EFX Send Level to Delay', 'Dly']].filter(([n]) => G.has(E, n)).map(([n, l]) => ref(S, E, n, l)),
			primary: prim, dtag: t ? t.name : '', description: t ? efxDoes(t) : 'The insertion effect, its twenty parameters by number.',
			drawing: pic, drawingSize: pic ? { w: pic.w || 200, h: pic.h || 96 } : null,
			groups: [...(T.hasUsers ? [{ title: 'List', node: choice(T.listStore, E, T.listParam, { label: '', cols: 2 }), cols: 2, h: 50 }] : []),
				...(T.any ? [] : [group('Type', [it(E, 'EFX Type', 'MSB'), it(E, 'EFX Type LSB', 'LSB')])]),
				...typed,
				group('Sends', [sendIt('EFX Send Level to Reverb', 'Reverb'), sendIt('EFX Send Level to Chorus', 'Chorus'), sendIt('EFX Send Level to Delay', 'Delay'),
					it(E, 'EFX Send EQ Switch', 'EQ')])] });
		blocks.push({ id: 'ctl', title: 'EFX CONTROL', kind: 'control', lines, description: DOES.ctl,
			groups: [assignGroup('Controls', rows, ['Source', 'Moves', 'Depth'], { sourceW: 110, targetW: 160, rangeW: 110 })] });
		if (badges.length)
			wires.push(['ctl', 'efx', 'ctl']);
		wires.push(['efx', G.eq && G.has(E, 'EFX Send EQ Switch') && S.get(E, 'EFX Send EQ Switch') ? 'eq' : 'out', 'out']);
		for (const [n, id] of [['EFX Send Level to Reverb', 'rev'], ['EFX Send Level to Chorus', 'cho'], ['EFX Send Level to Delay', 'dly']])
			if (G.has(E, n) && S.get(E, n))
				wires.push(['efx', id, 'send']);
	}

	// ---------------------------------------------------------------- the reverb, chorus and delay
	const macro = (n, labels) => {
		const p = S.param(C, n);
		return labels ? { ...p, fmt: { ...p.fmt, labels: range(p.max - p.min + 1).map((v) => labels[v] || p.fmt.text(p.min + v)) } } : p;
	};
	const rev = macro('Reverb Macro', GS_REVERB), chr = macro('Reverb Character', GS_REVERB), cho = macro('Chorus Macro', GS_CHORUS);
	blocks.push({ id: 'rev', title: 'REVERB', kind: 'send', type: { store: S, at: C, p: rev }, levels: [ref(S, C, 'Reverb Level', 'Level')],
		primary: [ref(S, C, 'Reverb Time', 'Time'), ref(S, C, chr, 'Char')], dtag: rev.fmt.labels[S.get(C, rev) - rev.min], description: DOES.rev,
		groups: [group('Type', [item(S, C, rev, 'Macro'), item(S, C, chr, 'Character', { primary: true })]),
			group('Sound', [it(C, 'Reverb Pre-LPF', 'Pre-LPF', { knob: true }), it(C, 'Reverb Time', 'Time', { primary: true, knob: true }),
				it(C, 'Reverb Delay Feedback', 'Delay FB', { knob: true }), it(C, 'Reverb Predelay Time', 'Predelay', { knob: true })]),
			group('Output', [it(C, 'Reverb Level', 'Level', { knob: true }), it(C, 'Reverb Send Level to Chorus', 'To chorus', { knob: true })]), ...(more.rev || [])] });
	blocks.push({ id: 'cho', title: 'CHORUS', kind: 'send', type: { store: S, at: C, p: cho }, levels: [ref(S, C, 'Chorus Level', 'Level')],
		primary: [ref(S, C, 'Chorus Rate', 'Rate'), ref(S, C, 'Chorus Depth', 'Depth')], dtag: cho.fmt.labels[S.get(C, cho) - cho.min], description: DOES.cho,
		groups: [group('Type', [item(S, C, cho, 'Macro')]),
			group('Sound', [it(C, 'Chorus Pre-LPF', 'Pre-LPF', { knob: true }), it(C, 'Chorus Feedback', 'Feedback', { knob: true }), it(C, 'Chorus Delay', 'Delay', { knob: true }),
				it(C, 'Chorus Rate', 'Rate', { primary: true, knob: true }), it(C, 'Chorus Depth', 'Depth', { primary: true, knob: true })]),
			group('Output', [it(C, 'Chorus Level', 'Level', { knob: true }), it(C, 'Chorus Send Level to Reverb', 'To reverb', { knob: true }),
				it(C, 'Chorus Send Level to Delay', 'To delay', { knob: true })]), ...(more.cho || [])] });
	if (hasDelay)
		blocks.push({ id: 'dly', title: 'DELAY', kind: 'send', type: { store: S, at: C, p: 'Delay Macro' }, levels: [ref(S, C, 'Delay Level', 'Level')],
			primary: [ref(S, C, 'Delay Time Center', 'Time'), ref(S, C, 'Delay Feedback', 'Fbk')], dtag: S.text(C, 'Delay Macro'), description: DOES.dly,
			groups: [group('Type', [it(C, 'Delay Macro', 'Macro')]),
				group('Time', [it(C, 'Delay Time Center', 'Center', { primary: true, knob: true }), it(C, 'Delay Time Ratio Left', 'Left %', { knob: true }),
					it(C, 'Delay Time Ratio Right', 'Right %', { knob: true })]),
				group('Taps', [it(C, 'Delay Level Center', 'Center', { knob: true }), it(C, 'Delay Level Left', 'Left', { knob: true }), it(C, 'Delay Level Right', 'Right', { knob: true })]),
				group('Sound', [it(C, 'Delay Pre-LPF', 'Pre-LPF', { knob: true }), it(C, 'Delay Feedback', 'Feedback', { primary: true, knob: true })]),
				group('Output', [it(C, 'Delay Level', 'Level', { knob: true }), it(C, 'Delay Sendlevel to Reverb', 'To reverb', { knob: true })])] });
	const on = (n) => name(n) && S.get(C, n);
	if (on('Chorus Send Level to Reverb'))
		wires.push(['cho', 'rev', 'send']);
	if (hasDelay && on('Chorus Send Level to Delay'))
		wires.push(['cho', 'dly', 'send']);
	if (hasDelay && on('Delay Sendlevel to Reverb'))
		wires.push(['dly', 'rev', 'send']);
	if (on('Reverb Send Level to Chorus'))
		wires.push(['rev', 'cho', 'send']);
	for (const id of ['cho', ...(hasDelay ? ['dly'] : []), 'rev'])
		wires.push([id, 'out', 'out']);

	// ---------------------------------------------------------------- the equalizer and the output
	if (G.eq) {
		const Q = G.eq;
		blocks.push({ id: 'eq', title: 'EQ', kind: 'insert', locked: true, description: DOES.eq,
			primary: [ref(S, Q, 'EQ Low Gain', 'Low'), ref(S, Q, 'EQ High Gain', 'High')],
			lines: [['L', `${S.text(Q, 'EQ Low Freq')} · ${S.text(Q, 'EQ Low Gain')}`], ['H', `${S.text(Q, 'EQ High Freq')} · ${S.text(Q, 'EQ High Gain')}`]],
			groups: [group('Low', [it(Q, 'EQ Low Freq', 'Freq'), it(Q, 'EQ Low Gain', 'Gain', { primary: true, knob: true })]),
				group('High', [it(Q, 'EQ High Freq', 'Freq'), it(Q, 'EQ High Gain', 'Gain', { primary: true, knob: true })])] });
		wires.push(['eq', 'out', 'out']);
	}
	blocks.push({ id: 'out', title: 'OUTPUT', kind: 'end', tag: 'L·R', description: DOES.out });

	const sends = ['cho', ...(hasDelay ? ['dly'] : []), 'rev'];
	const ids = new Set(blocks.map((b) => b.id));
	return {
		key: `${ctx.machine.id}:${ctx.state.mode}:GS`, blocks,
		chain: [[['parts']], ...(E ? [[['efx']]] : []), sends.map((x) => [x]), ...(G.eq ? [[['eq']]] : []), [['out']]],
		links: false, under: E ? { ctl: 'efx' } : {}, below: E ? { [sends[0]]: 'efx' } : {},
		wires: wires.filter(([x, y]) => ids.has(x) && ids.has(y)),
		selected: ids.has(sel) && sel !== 'out' ? sel : E ? 'efx' : 'rev',
		choose: (id) => { st.fxSel = id; ctx.render(false); },
		again: () => ctx.render(false),
		move: null,
	};
}

// the page, drawn again where the routing changes (a type, a switch, a send to or from nothing, a control's source); a
// macro read back once the unit has set its parameters
let macroRead = null;
export function scEffectsPage(ctx, G, more) {
	const S = G.store, C = G.common, E = G.efx, K = partsOf(G);
	const zero = new Map();
	const routes = (at) => (q) => {
		if (!q)
			return;
		if (/^(Reverb|Chorus|Delay) Macro$/.test(q.name)) {
			platform.cancel(macroRead);
			macroRead = platform.timer(() => S.read(C).then(() => ctx.render(false)), 300);
			return ctx.render(false);
		}
		if (/^EFX Type|^EFX Control Source|Switch$|^EQ ON\/OFF$|^Part EFX Assign$|Macro$|Character$/.test(q.name))
			return ctx.render(false);
		if (/Send ?Level|^EQ (Low|High)/.test(q.name)) {
			const k = `${at.base}:${q.name}`, z = !S.get(at, q.name);
			if (/^EQ /.test(q.name) || (zero.has(k) && zero.get(k) !== z))
				ctx.render(false);
			zero.set(k, z);
		}
	};
	for (const at of [C, E, G.eq].filter(Boolean))
		S.bind(at, routes(at));
	if (K.eq || K.efx)
		for (const p of range(G.parts).filter((q) => G.reaches(G.group(q)) && G.ext(q)))
			S.bind(G.ext(p), routes(G.ext(p)));
	return [fxPage(scEffects(ctx, G, more))];
}
export const scEffectsViews = (ctx, G) => viewsOf(ctx, G ? scEffects(ctx, G) : null);

// what the page reads besides the system effects: the parts' EFX and EQ switches (their sends are MIXER's, read there)
export function scEffectsReads(ctx, G) {
	const K = partsOf(G);
	if (!K.eq && !K.efx)
		return [];
	return range(G.parts).filter((p) => G.reaches(G.group(p)) && G.ext(p)).map((p) => ({ at: G.ext(p), only: [K.eq, K.efx].filter(Boolean) }));
}
