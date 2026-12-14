// The JVs' EFFECTS, as blocks for fxpage.js, in the XV family's shape (fx_xv.js).  The JV-1080 and JV-2080: a patch's
// tones, each with its output and its sends, or a performance's parts as one card (where each goes; their sends are
// MIXER's) at the left; the EFX (on a JV-2080's performance
// three, A to C, each its own or a part's patch's, a part choosing which by its EFX select) with its type, its
// parameters as the type's own pages have them (maps/fx_<model>.json), its sends and output, and its two controls;
// the chorus, into the reverb or the mix, and the reverb; the outputs.  The JV-880: the tones (each a dry level to
// MAIN or SUB and two sends) or the parts as one card (each to MAIN, SUB or as its patch says), the chorus and the
// reverb, and the unit's own switches.

import { select, fxParam } from './ui.js';
import { slider } from './strips.js';
import { platform } from './platform.js';
import { diagramFor } from './fx_diagrams.js';
import { fxPage, assignGroup } from './fxpage.js';
import { item, group, ref, viewsOf } from './fx_synth.js';
import { partsCard } from './fx_parts.js';
import { togetherCards, linkTones } from './tonekit.js';

// an output assign's text as the end it reaches
const OUTS = { MIX: 'oMIX', OUTPUT1: 'oOUT1', OUTPUT2: 'oOUT2', DIR1: 'oOUT1', DIR2: 'oOUT2', MAIN: 'oMAIN', SUB: 'oSUB', PATCH: 'oPATCH' };
const DOES = {
	cho: 'A stereo chorus: a delay swept by an LFO, fed back.',
	rev: 'Rooms, halls, a plate and delays, by its type.',
	ctl: 'Each control moves the EFX’s controlled parameter.',
	mix: 'The stereo mix.',
};
const end = (id, title, description) => ({ id, kind: 'end', title, description });

// H: what pages_jv1080.js knows of the unit (patchAt, perfAt, partName, efxSlots, efxFrom)
export function jvEffects(ctx, mode, H) {
	const S = ctx.store, st = ctx.state, sel = st.fxSel;
	const P = mode === 'PATCH' ? H.patchAt(ctx) : null, X = P ? null : H.perfAt(ctx);
	const fxAt = P ? P.common : X.common;
	const slots = H.efxSlots(ctx, X).map(([id, letter, param]) => {
		const from = X ? H.efxFrom(S.get(X.common, param)) : null;
		return { id, letter, param, from, at: from == null ? fxAt : ctx.map.child(ctx.map.tempPatch(from), 'Patch Common') };
	});
	const direct = /DIR1/.test((ctx.map.param(fxAt.id, 'EFX:Output assign') || {}).display || '');
	const blocks = [], wires = [], sources = [];
	const it = (at, n, label, o) => item(S, at, n, label, o);

	// ---------------------------------------------------------------- the sources
	const source = (at, id, title, tag, description, on, more = {}) => {
		const a = S.text(at, 'Output assign');
		const efxSel = ctx.map.has(at.id, 'EFX select');
		sources.push(id);
		blocks.push({ id, title, kind: 'source', slim: !P, tag: P ? `→ ${a}` : tag, on, off: on ? !S.get(on.at, on.p) : false, ...more,
			minis: [ref(S, at, 'Output level', 'Out'), ref(S, at, 'Chorus send level', 'Cho'), ref(S, at, 'Reverb send level', 'Rev')],
			description,
			groups: [group('Output', [it(at, 'Output assign', 'Assign'), efxSel ? it(at, 'EFX select', 'EFX') : null]),
				group('Levels', [it(at, 'Output level', 'Output', { knob: true }), it(at, 'Chorus send level', 'Chorus', { knob: true }), it(at, 'Reverb send level', 'Reverb', { knob: true })])] });
		if (on && !S.get(on.at, on.p))
			return;
		if (a === 'EFX')
			wires.push([id, slots[efxSel ? Math.min(S.get(at, 'EFX select'), slots.length - 1) : 0].id, 'ins']);
		else if (OUTS[a])
			wires.push([id, OUTS[a], 'out']);
		if (sel === id) {
			if (S.get(at, 'Chorus send level'))
				wires.push([id, 'cho', 'send']);
			if (S.get(at, 'Reverb send level'))
				wires.push([id, 'rev', 'send']);
		}
	};
	if (P) {
		// (the tones chosen together, as on PALETTE)
		const card = togetherCards(ctx, (t) => `tone${t}`, sel, (id) => { st.fxSel = id; ctx.render(false); });
		P.tones.forEach((at, t) => source(at, `tone${t}`, `TONE ${t + 1}`, '', `Tone ${t + 1}’s output, its level and its sends to the chorus and the reverb.`,
			ref(S, at, 'Tone switch'), card(t)));
	}
	else {
		// the parts as one card: where each goes; their levels, pans, sends and outputs are MIXER's
		const efxSel = ctx.map.has(X.parts[0].id, 'EFX select');
		const C = partsCard({
			parts: X.parts.map((at, p) => {
				const a = S.text(at, 'Output assign');
				return { p, label: String(p + 1), name: S.name(H.partName(ctx, p).at) || '',
					to: a === 'EFX' ? slots[efxSel ? Math.min(S.get(at, 'EFX select'), slots.length - 1) : 0].id : OUTS[a] || a };
			}),
			dests: [...slots.map((x) => ({ key: x.id, label: x.letter ? `EFX-${x.letter}` : 'EFX', id: x.id, kind: 'ins' })),
				{ key: 'oMIX', label: 'MIX', id: 'oMIX' }, { key: 'oOUT1', label: direct ? 'DIR 1' : 'OUT 1', id: 'oOUT1' },
				{ key: 'oOUT2', label: direct ? 'DIR 2' : 'OUT 2', id: 'oOUT2' }, { key: 'oPATCH', label: 'PATCH', id: null }],
			chosen: sel === 'parts', wide: slots.length > 1,
			sends: [['Chorus send level', 'cho'], ['Reverb send level', 'rev']].filter(([n]) => X.parts.some((at) => S.get(at, n))).map(([, id]) => id),
			open: (p) => H.openMixer(ctx, p),
			description: 'Where each part goes: through an EFX, to an output, or as its patch says.',
		});
		sources.push('parts');
		blocks.push(C.block);
		wires.push(...C.wires);
	}

	// ---------------------------------------------------------------- the EFX and their controls
	const ctlLines = [], ctlGroups = [];
	slots.forEach((x) => {
		const at = x.at, name = x.letter ? `EFX-${x.letter}` : 'EFX';
		const type = S.get(at, 'EFX:Type');
		const defs = ctx.fx && ctx.fx.mfx && ctx.fx.mfx[type];
		let groups;
		if (defs) {
			const pages = [...new Set(defs.map((d) => d.page))];
			groups = pages.map((pg, i) => group(pages.length > 1 ? `Page ${i + 1}` : 'Parameters', defs.filter((d) => d.page === pg).map((d) => {
				const q = fxParam(S, at, `EFX:Parameter ${d.n}`, d, 0);
				return item(S, at, q, d.name, { key: `efx:${d.n}`, knob: !q.fmt.labels || q.fmt.labels.length > 24 });
			})));
		} else {
			const params = (ctx.map.block(at.id).params || []).filter((q) => /^EFX:Parameter /.test(q.name));
			groups = [group('Parameters', params.map((q) => it(at, q.name, q.name.replace('EFX:Parameter ', ''), { knob: true })))];
		}
		const rows = [1, 2].map((c) => {
			const src = S.get(at, `EFX:Control source ${c}`);
			const off = !src;
			ctlLines.push([String(c), off ? 'OFF' : `${slots.length > 1 ? `${name} · ` : ''}${S.text(at, `EFX:Control source ${c}`)} · ${S.text(at, `EFX:Control depth ${c}`)}`, off]);
			return { n: c, off, source: select(S, at, `EFX:Control source ${c}`, { label: '', w: 110 }), target: slider(S, at, `EFX:Control depth ${c}`), range: [] };
		});
		ctlGroups.push(assignGroup(slots.length > 1 ? name : 'Controls', rows, ['Source', 'Depth'], { sourceW: 110, targetW: 160 }));
		const typeText = S.text(at, 'EFX:Type');
		const pic = diagramFor('JV-1080', 'mfx', type);
		blocks.push({ id: x.id, title: name, kind: 'insert', tag: x.from == null ? (X ? 'PERFORM' : '') : `PART ${x.from + 1}`,
			type: ref(S, at, 'EFX:Type'), output: ref(S, at, 'EFX:Output assign'),
			minis: [ref(S, at, 'EFX:Output level', 'Out'), ref(S, at, 'EFX:Chorus send level', 'Cho'), ref(S, at, 'EFX:Reverb send level', 'Rev')],
			dtag: typeText.replace(/^\d+\s+/, ''), description: x.from == null ? `The insertion effect: ${typeText.replace(/^\d+\s+/, '').toLowerCase()}.`
				: `Part ${x.from + 1}’s patch’s insertion effect: ${typeText.replace(/^\d+\s+/, '').toLowerCase()}.`,
			drawing: pic, drawingSize: pic ? { w: pic.w || 200, h: pic.h || 96 } : null,
			groups: [...(X ? [{ title: 'Source', items: [{ node: select(S, X.common, x.param, { label: `${name} from`, w: 200,
				labels: (t) => (/^\d+$/.test(t) ? `Part ${t}: ${S.name(H.partName(ctx, +t - 1).at) || '—'}` : t) }), cols: 3, h: 84, key: `${X.common.base}:${x.param}` }] }] : []), ...groups,
				group('Output', [it(at, 'EFX:Output assign', 'To'), it(at, 'EFX:Output level', 'Level', { knob: true }),
					it(at, 'EFX:Chorus send level', 'Chorus', { knob: true }), it(at, 'EFX:Reverb send level', 'Reverb', { knob: true })])] });
		wires.push([x.id, OUTS[S.text(at, 'EFX:Output assign')] || 'oMIX', 'out']);
		if (S.get(at, 'EFX:Chorus send level'))
			wires.push([x.id, 'cho', 'send']);
		if (S.get(at, 'EFX:Reverb send level'))
			wires.push([x.id, 'rev', 'send']);
	});
	blocks.push({ id: 'ctl', title: 'EFX CONTROL', kind: 'control', lines: ctlLines, description: DOES.ctl, groups: ctlGroups });

	// ---------------------------------------------------------------- the chorus and the reverb
	blocks.push({ id: 'cho', title: 'CHORUS', kind: 'send', tag: X ? 'PERFORM' : '', levels: [ref(S, fxAt, 'Chorus:Level', 'Level')], output: ref(S, fxAt, 'Chorus:Output assign'),
		primary: [ref(S, fxAt, 'Chorus:Rate', 'Rate'), ref(S, fxAt, 'Chorus:Depth', 'Depth')], description: DOES.cho,
		groups: [group('Level', [it(fxAt, 'Chorus:Level', 'Level', { knob: true }), it(fxAt, 'Chorus:Output assign', 'Output')]),
			group('Modulation', [it(fxAt, 'Chorus:Rate', 'Rate', { knob: true, primary: true }), it(fxAt, 'Chorus:Depth', 'Depth', { knob: true, primary: true }),
				it(fxAt, 'Chorus:Pre delay', 'Pre-delay', { knob: true }), it(fxAt, 'Chorus:Feedback', 'Feedback', { knob: true })])] });
	blocks.push({ id: 'rev', title: 'REVERB', kind: 'send', tag: X ? 'PERFORM' : '', type: ref(S, fxAt, 'Reverb:Type'), levels: [ref(S, fxAt, 'Reverb:Level', 'Level')],
		primary: [ref(S, fxAt, 'Reverb:Time', 'Time'), ref(S, fxAt, 'Reverb:Feedback', 'Fbk')], dtag: S.text(fxAt, 'Reverb:Type'), description: DOES.rev,
		groups: [group('Type', [it(fxAt, 'Reverb:Type', 'Type')]), group('Level', [it(fxAt, 'Reverb:Level', 'Level', { knob: true })]),
			group('Reverb', [it(fxAt, 'Reverb:Time', 'Time', { knob: true, primary: true }), it(fxAt, 'Reverb:HF damp', 'HF damp'), it(fxAt, 'Reverb:Feedback', 'Feedback', { knob: true, primary: true })])] });
	const co = S.text(fxAt, 'Chorus:Output assign');
	if (co !== 'REV')
		wires.push(['cho', 'oMIX', 'out']);
	if (co !== 'MIX')
		wires.push(['cho', 'rev', 'send']);
	wires.push(['rev', 'oMIX', 'out']);

	// ---------------------------------------------------------------- the outputs
	const used = new Set(wires.map((w) => w[1]));
	const outs = [['oMIX', 'MIX L·R', 'The stereo mix, MIX OUT.'], ['oOUT1', direct ? 'DIRECT 1' : 'OUTPUT 1', 'The stereo pair 1, dry of the chorus and reverb.'],
		['oOUT2', direct ? 'DIRECT 2' : 'OUTPUT 2', 'The stereo pair 2, dry of the chorus and reverb.']].filter(([id]) => id === 'oMIX' || used.has(id));
	for (const [id, title, description] of outs)
		blocks.push(end(id, title, description));
	const ids = new Set(blocks.map((b) => b.id));
	const last = slots[slots.length - 1].id;
	// (a performance's three EFX in a column: their controls under the parts, the chorus and the reverb under the outputs
	// they return to, beside the EFX)
	const low = slots.length > 1, lastOut = outs[outs.length - 1][0];
	return {
		key: `${ctx.machine.id}:${mode}`, blocks,
		chain: [sources.map((x) => [x]), slots.map((x) => [x.id]), ...(low ? [] : [[['cho'], ['rev']]]), outs.map(([id]) => [id])],
		links: false, under: low ? { ctl: 'parts', cho: lastOut, rev: lastOut } : { ctl: last }, below: low ? {} : { cho: last },
		wires: wires.filter(([x, y]) => ids.has(x) && ids.has(y)),
		selected: ids.has(sel) && !/^o/.test(sel) ? sel : slots[0].id,
		choose: (id) => { st.fxSel = id; ctx.render(false); },
		again: () => ctx.render(false),
		move: null,
	};
}

// the page, drawn again where the routing changes (an assign, a type, a source, a switch, a send to or from nothing);
// a type's parameters read again once the unit has set their defaults
function watch(ctx, ats) {
	const S = ctx.store, zero = new Map();
	for (const at of ats)
		S.bind(at, (q) => {
			if (!q)
				return;
			if (/:Type$/.test(q.name)) {
				platform.timer(() => S.read(at).then(() => ctx.render(false)), 300);
				return ctx.render(false);
			}
			if (/Output (assign|select)$|Source$|EFX select$|switch$|Control source \d$|^Chorus output$/.test(q.name))
				return ctx.render(false);
			if (/send level$|^Dry level$/.test(q.name)) {
				const k = `${at.base}:${q.name}`, z = !S.get(at, q.name);
				if (zero.has(k) && zero.get(k) !== z)
					ctx.render(false);
				zero.set(k, z);
			}
		});
}
export function jvEffectsPage(ctx, mode, H) {
	const d = jvEffects(ctx, mode, H);
	const P = mode === 'PATCH' ? H.patchAt(ctx) : null, X = P ? null : H.perfAt(ctx);
	const S = ctx.store;
	const lent = X ? H.efxSlots(ctx, X).map(([, , n]) => H.efxFrom(S.get(X.common, n))).filter((p) => p != null).map((p) => ctx.map.child(ctx.map.tempPatch(p), 'Patch Common')) : [];
	watch(ctx, P ? [P.common, ...P.tones] : [X.common, ...X.parts, ...lent]);
	// (an edit to one of the tones chosen together goes to the others)
	if (P)
		linkTones(ctx, P.tones);
	return [fxPage(d)];
}
export const jvEffectsViews = (ctx, mode, H) => viewsOf(ctx, jvEffects(ctx, mode, H));

// ------------------------------------------------------------------ the JV-880

// fxAt: the patch's or the performance's common; list: the tones or the parts; perf; label(i) a part's sound; open(p)
// MIXER, part p chosen
export function jv880Effects(ctx, fxAt, o) {
	const S = ctx.store, st = ctx.state, sel = st.fxSel, C = fxAt, perf = !!o.perf, sys = ctx.sys;
	const blocks = [], wires = [], sources = [];
	const it = (at, n, label, x) => item(S, at, n, label, x);
	const word = perf ? 'part' : 'tone';
	if (perf) {
		// the parts as one card: where each goes; their levels, pans, sends and outputs are MIXER's
		const C = partsCard({
			parts: o.list.map((at, p) => ({ p, label: String(p + 1), name: o.label(p), to: OUTS[S.text(at, 'Output select')] || 'oMAIN' })),
			dests: [{ key: 'oMAIN', label: 'MAIN', id: 'oMAIN' }, { key: 'oSUB', label: 'SUB', id: 'oSUB' }, { key: 'oPATCH', label: 'PATCH', id: 'oPATCH' }],
			chosen: sel === 'parts',
			sends: [['Chorus switch', 'cho'], ['Reverb switch', 'rev']].filter(([n]) => o.list.some((at) => S.get(at, n))).map(([, id]) => id),
			open: o.open,
			description: 'Where each part goes: MAIN, SUB or as its patch says.',
		});
		sources.push('parts');
		blocks.push(C.block);
		wires.push(...C.wires);
	} else {
		// (the tones chosen together, as on PALETTE)
		const card = togetherCards(ctx, (t) => `${word}${t}`, sel, (id) => { st.fxSel = id; ctx.render(false); });
		o.list.forEach((at, t) => {
			const id = `${word}${t}`, out = OUTS[S.text(at, 'Output select')] || 'oMAIN';
			sources.push(id);
			blocks.push({ id, title: `${word.toUpperCase()} ${t + 1}`, kind: 'source', tag: `→ ${S.text(at, 'Output select')}`, ...card(t),
				minis: [ref(S, at, 'Dry level', 'Dry'), ref(S, at, 'Chorus send level', 'Cho'), ref(S, at, 'Reverb send level', 'Rev')],
				description: `Tone ${t + 1}’s dry level to MAIN or SUB, and its sends to the chorus and the reverb.`,
				groups: [group('Output', [it(at, 'Output select', 'Output'), it(at, 'Dry level', 'Dry', { knob: true })]),
					group('Sends', [it(at, 'Chorus send level', 'Chorus', { knob: true }), it(at, 'Reverb send level', 'Reverb', { knob: true })])] });
			if (S.get(at, 'Dry level'))
				wires.push([id, out, 'out']);
			if (sel === id) {
				if (S.get(at, 'Chorus send level'))
					wires.push([id, 'cho', 'send']);
				if (S.get(at, 'Reverb send level'))
					wires.push([id, 'rev', 'send']);
			}
		});
	}
	const unit = (n) => group('Whole unit', [it(sys, n, 'On')]);
	blocks.push({ id: 'cho', title: 'CHORUS', kind: 'send', tag: perf ? 'PERFORM' : '', type: ref(S, C, 'Chorus type'), levels: [ref(S, C, 'Chorus level', 'Level')],
		output: ref(S, C, 'Chorus output'), off: !S.get(sys, 'Chorus switch'), primary: [ref(S, C, 'Chorus rate', 'Rate'), ref(S, C, 'Chorus depth', 'Depth')],
		dtag: S.text(C, 'Chorus type'), description: 'A chorus or a flanger, by its type.',
		groups: [group('Type', [it(C, 'Chorus type', 'Type')]), group('Level', [it(C, 'Chorus level', 'Level', { knob: true }), it(C, 'Chorus output', 'Output')]),
			group('Modulation', [it(C, 'Chorus rate', 'Rate', { knob: true, primary: true }), it(C, 'Chorus depth', 'Depth', { knob: true, primary: true }),
				it(C, 'Chorus feedback', 'Feedback', { knob: true })]), unit('Chorus switch')] });
	blocks.push({ id: 'rev', title: 'REVERB', kind: 'send', tag: perf ? 'PERFORM' : '', type: ref(S, C, 'Reverb type'), levels: [ref(S, C, 'Reverb level', 'Level')],
		off: !S.get(sys, 'Reverb switch'), primary: [ref(S, C, 'Reverb time', 'Time')], dtag: S.text(C, 'Reverb type'), description: DOES.rev,
		groups: [group('Type', [it(C, 'Reverb type', 'Type')]), group('Level', [it(C, 'Reverb level', 'Level', { knob: true })]),
			group('Reverb', [it(C, 'Reverb time', 'Time', { knob: true, primary: true }), ctx.map.has(C.id, 'Delay feedback') ? it(C, 'Delay feedback', 'Feedback', { knob: true }) : null,
				ctx.map.has(C.id, 'Reverb feedback') ? it(C, 'Reverb feedback', 'Feedback', { knob: true }) : null]), unit('Reverb switch')] });
	wires.push(S.text(C, 'Chorus output') === 'REV' ? ['cho', 'rev', 'send'] : ['cho', 'oMAIN', 'out'], ['rev', 'oMAIN', 'out']);
	const used = new Set(wires.map((w) => w[1]));
	const outs = [['oMAIN', 'MAIN L·R', 'The main outputs, with the chorus and the reverb.'], ['oSUB', 'SUB L·R', 'The sub outputs, dry.'],
		['oPATCH', 'AS THE PATCH', 'Each part’s patch’s own output select.']].filter(([id]) => id === 'oMAIN' || used.has(id));
	for (const [id, title, description] of outs)
		blocks.push(end(id, title, description));
	blocks.push({ id: 'sys', title: 'OUTPUT MODE', kind: 'control', lines: [['', `${S.text(sys, 'Output mode')}`]],
		description: 'The whole unit’s output mode: at OUT4 every output is dry.',
		groups: [group('Outputs', [it(sys, 'Output mode', 'Outputs')]), group('Switches', [it(sys, 'Chorus switch', 'Chorus'), it(sys, 'Reverb switch', 'Reverb')])] });
	const ids = new Set(blocks.map((b) => b.id));
	return {
		key: `${ctx.machine.id}:${perf ? 'PERFORMANCE' : 'PATCH'}`, blocks,
		chain: [sources.map((x) => [x]), [['cho'], ['rev']], outs.map(([id]) => [id])],
		links: false, under: { sys: 'rev' },
		wires: wires.filter(([x, y]) => ids.has(x) && ids.has(y)),
		selected: ids.has(sel) && !/^o/.test(sel) ? sel : 'rev',
		choose: (id) => { st.fxSel = id; ctx.render(false); },
		again: () => ctx.render(false),
		move: null,
	};
}
export function jv880EffectsPage(ctx, fxAt, o) {
	watch(ctx, [fxAt, ...o.list, ctx.sys]);
	// (an edit to one of the tones chosen together goes to the others)
	if (!o.perf)
		linkTones(ctx, o.list);
	return [fxPage(jv880Effects(ctx, fxAt, o))];
}
export const jv880EffectsViews = (ctx, fxAt, o) => viewsOf(ctx, jv880Effects(ctx, fxAt, o));
