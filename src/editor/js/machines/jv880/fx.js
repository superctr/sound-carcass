// The JV-880's EFFECTS, as blocks for fxpage.js: the tones (each a dry level to MAIN or SUB and two sends) or the
// parts as one card (each to MAIN, SUB or as its patch says), the chorus and the reverb, and the unit's own switches.

import { fxPage } from '../../fxpage.js';
import { item, group, ref, viewsOf, end, watchRouting } from '../../fx_synth.js';
import { partsCard } from '../../fx_parts.js';
import { togetherCards, linkTones } from '../../tonekit.js';

// an output select's text as the end it reaches
const OUTS = { MAIN: 'oMAIN', SUB: 'oSUB', PATCH: 'oPATCH' };
// the page, drawn again where the routing changes (a select, a switch, the chorus's output, a send to or from nothing)
const ROUTING = { routes: /Output select$|switch$|^Chorus output$/, sends: /send level$|^Dry level$/ };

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
		off: !S.get(sys, 'Reverb switch'), primary: [ref(S, C, 'Reverb time', 'Time')], dtag: S.text(C, 'Reverb type'), description: 'Rooms, halls, a plate and delays, by its type.',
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
	watchRouting(ctx, [fxAt, ...o.list, ctx.sys], ROUTING);
	// (an edit to one of the tones chosen together goes to the others)
	if (!o.perf)
		linkTones(ctx, o.list);
	return [fxPage(jv880Effects(ctx, fxAt, o))];
}
export const jv880EffectsViews = (ctx, fxAt, o) => viewsOf(ctx, jv880Effects(ctx, fxAt, o));
