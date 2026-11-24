// The JV-1080's pages: the XV pages' layout and controls over the JV's own parameters, each named and given the
// control the XV's like it has (a knob for an amount, its list's steps among them).  Its patch is four tones under
// one common block that also holds the EFX, chorus and reverb; a performance's rhythm set is part 10's.

import { h, num, select, toggle, knob, auto, nameField, envelope, waveSource, waveField, cell, band, line, stack, lfoPlot, fxParam, fxControl, rangeBar, filterGraph, filterPlot, live, watchStore } from './ui.js';
import { noteName } from './map.js';
import { soundBrowser } from './library.js';
import { soundHead } from './head.js';
import { diagramFor } from './fx_diagrams.js';
import { range, toneStrips, picRow, tabLabel, linkTones, structure, cellOf, levels, routing, followType } from './pages_xv.js';
import { across, curvePick, mixerBox } from './strips.js';
import { PART, KEY, tabOf, openPart, partsFrame, partList, midiTable, splitsTable, keysFrame, muteSolo, toneTable } from './parts.js';
import { systemControls } from './system.js';

// the TVF's response as the XVs' graph draws it: the same cutoff scale and resonance table, at the JV-1080's 32 kHz;
// its velocity curves the XVs' seven, numbered from 1 with no FIXED before them
const TVF = { type: 'Filter type', cutoff: 'Cutoff frequency', resonance: 'Resonance', keyfollow: 'Cutoff keyfollow' };
const tvfGraph = (ctx, at, o = {}) => filterGraph(ctx.store, at, TVF, { rate: 32000, feedback: ctx.curves.resonance, ...o });
export const curve = (ctx, at, name, label = 'Vel curve') => curvePick(ctx.store, at, name, ctx.curves.velocity, { fixed: false, label });

// the controls of a block by the JV's names: a knob, the control its kind takes, a switch, a list; none for a
// parameter the block does not have
export function kit(ctx, at) {
	const S = ctx.store, has = (n) => ctx.map.has(at.id, n);
	return {
		k: (n, label, o = {}) => (has(n) ? knob(S, at, n, { label, ...o }) : null),
		a: (n, label, o = {}) => (has(n) ? auto(S, at, n, { label, ...o }) : null),
		t: (n, label) => (has(n) ? toggle(S, at, n, { label }) : null),
		s: (n, label, o = {}) => (has(n) ? select(S, at, n, { label, ...o }) : null),
		n: (n, label, o = {}) => (has(n) ? num(S, at, n, { label, w: 52, ...o }) : null),
	};
}

function patchAt(ctx) {
	const at = ctx.map.tempPatch(ctx.part);
	return { at, common: ctx.map.child(at, 'Patch Common'), tones: range(4).map((t) => ctx.map.child(at, `Patch Tone (Tone ${t + 1})`)) };
}

// an envelope by the JV's names: times 1-4 and the levels it has (no level 0)
export const env = (ctx, at, kind, levels, o) => envelope(ctx.store, at, [1, 2, 3, 4].map((k) => `${kind} time ${k}`),
	[null, ...range(4).map((k) => (k < levels ? `${kind} level ${k + 1}` : null))], o);

// the tones' switches, each in its tone's block: a switch thrown dims or lights its strip
function switches(ctx, P) {
	const S = ctx.store;
	P.tones.forEach((at) => S.bind(at, (q) => { if (q && q.name === 'Tone switch') ctx.render(); }));
	return { get: (t) => S.get(P.tones[t], 'Tone switch'), node: (t) => toggle(S, P.tones[t], 'Tone switch', { label: '' }) };
}
// the tones as strips; rows: [[heading, tools, (the tone's controls (kit), its leaf) => [[control, columns, left]...]]]
export const tonesOf = (ctx, P, rows) => [toneStrips(ctx, P.tones, switches(ctx, P), rows.map((r) => (typeof r[2] === 'function' && r.kit !== false
	? [r[0], r[1], (at, i) => r[2](kit(ctx, at), at, i)] : r)))];
// a row built by picRow, which takes the leaf alone
export const pics = (head, P, graph) => Object.assign(picRow(head, P.tones, graph), { kit: false });

const jvStructure = (ctx, P) => structure(ctx, P.common, {
	type: (a) => `Structure type ${a}&${a + 1}`, boost: (a) => `Booster level ${a}&${a + 1}`,
	extra: () => toggle(ctx.store, P.common, 'Velocity range switch', { label: 'Ranges' }),
});

// the EFX type's parameters by name, as its own screens show them a page each (read from its program ROM,
// maps/fx_jv1080.json); without them the twelve parameters as numbers
function efxParams(ctx, at) {
	const S = ctx.store;
	const defs = ctx.fx && ctx.fx.mfx && ctx.fx.mfx[S.get(at, 'EFX:Type')];
	if (!defs)
		return cellOf(ctx, at, 'Parameters', /^EFX:Parameter/, { strip: 'EFX:' });
	const pages = [...new Set(defs.map((d) => d.page))];
	return pages.map((pg, i) => cell(i ? null : 'Parameters', defs.filter((d) => d.page === pg)
		.map((d) => fxControl(S, at, fxParam(S, at, `EFX:Parameter ${d.n}`, d, 0), d.name))));
}

// The effects as the XVs' page has them: the routing graph of the tones (a performance's parts) through the EFX, the
// chorus and the reverb to the outputs, a block clicked for its settings below.  A performance's EFX is its own or
// a part's patch's (EFX source); its chorus and reverb are its own.
const OUTS = { MIX: 'oMIX', OUTPUT1: 'oOUT1', OUTPUT2: 'oOUT2' };
function effectsOf(ctx, mode) {
	const S = ctx.store, st = ctx.state;
	const P = mode === 'PATCH' ? patchAt(ctx) : null, X = P ? null : perfAt(ctx);
	const fxAt = P ? P.common : X.common;
	// the EFX source: PERFORM, parts 1-9 and 11-16 (part 10 plays the rhythm set)
	const src = X ? S.get(X.common, 'EFX:Source') : 0;
	const from = src ? (src <= 9 ? src - 1 : src) : null;
	const efxAt = from == null ? fxAt : ctx.map.child(ctx.map.tempPatch(from), 'Patch Common');
	const sel = st.fxSel === 'chorus' || st.fxSel === 'reverb' || /^(tone|part)\d+$/.test(st.fxSel || '') ? st.fxSel : 'efx';
	const pick = (k) => () => { st.fxSel = k; ctx.render(); };
	const G = 'green', BL = 'accent', O = 'orange';
	// the graph's blocks and wires as the values stand
	const modelOf = () => {
		const sources = [], wires = [];
		const source = (id, at, label, click, selected) => {
			const a = S.text(at, 'Output assign');
			sources.push({ id, label, sub: P ? `out ${S.get(at, 'Output level')} · cho ${S.get(at, 'Chorus send level')} · rev ${S.get(at, 'Reverb send level')}` : null,
				click, sel: selected });
			if (a === 'EFX')
				wires.push({ from: id, to: 'efx', color: BL });
			else if (OUTS[a])
				wires.push({ from: id, to: OUTS[a], color: G });
		};
		if (P)
			P.tones.forEach((at, t) => source(`s${t}`, at, `Tone ${t + 1}`, pick(`tone${t}`), sel === `tone${t}`));
		else
			X.parts.forEach((at, p) => source(`s${p}`, at, `${p + 1} ${S.name(partName(ctx, p).at) || ''}`.slice(0, 20), pick(`part${p}`), sel === `part${p}`));
		const efx = [{ id: 'efx', label: 'EFX', sub: (from == null ? '' : `part ${from + 1}'s: `) + S.text(efxAt, 'EFX:Type').replace(/^\d+ /, ''),
			click: pick('efx'), sel: sel === 'efx',
			levels: `out ${S.get(efxAt, 'EFX:Output level')} · cho ${S.get(efxAt, 'EFX:Chorus send level')} · rev ${S.get(efxAt, 'EFX:Reverb send level')}` }];
		wires.push({ from: 'efx', to: OUTS[S.text(efxAt, 'EFX:Output assign')] || 'oMIX', color: G });
		if (S.get(efxAt, 'EFX:Chorus send level'))
			wires.push({ from: 'efx', to: 'cho', color: O, dash: true });
		if (S.get(efxAt, 'EFX:Reverb send level'))
			wires.push({ from: 'efx', to: 'rev', color: O, dash: true });
		const fx2 = [
			{ id: 'cho', label: 'CHORUS', sub: `rate ${S.get(fxAt, 'Chorus:Rate')} · depth ${S.get(fxAt, 'Chorus:Depth')}`, click: pick('chorus'), sel: sel === 'chorus',
				levels: `level ${S.get(fxAt, 'Chorus:Level')}` },
			{ id: 'rev', label: 'REVERB', sub: S.text(fxAt, 'Reverb:Type'), click: pick('reverb'), sel: sel === 'reverb', levels: `level ${S.get(fxAt, 'Reverb:Level')}` },
		];
		const co = S.text(fxAt, 'Chorus:Output assign');
		if (co !== 'REV')
			wires.push({ from: 'cho', to: 'oMIX', color: G });
		if (co !== 'MIX')
			wires.push({ from: 'cho', to: 'rev', color: O, dash: true });
		wires.push({ from: 'rev', to: 'oMIX', color: G });
		const outputs = [{ id: 'oMIX', label: 'MIX L·R' }, { id: 'oOUT1', label: 'OUTPUT 1 L·R' }, { id: 'oOUT2', label: 'OUTPUT 2 L·R' }];
		const cols = Object.fromEntries([...sources.map((x) => [x.id, 0]), ['efx', 1], ['cho', 2], ['rev', 2], ...outputs.map((o) => [o.id, 3])]);
		return { sources, sourceH: P ? 34 : 22, mfx: efx, fx2, outputs, wires, longWires: wires.filter((w) => cols[w.to] - cols[w.from] > 1).length,
			note: P ? 'click a tone for its output and sends' : 'click a part for its output and sends' };
	};
	// the graph follows the sends, levels, outputs and types as they change
	const routes = (q) => !q || /send level|Output (assign|level)|Type$|Source$|^Chorus:(Level|Rate|Depth)$|^Reverb:Level$/.test(q.name);
	const watched = [fxAt, efxAt, ...(P ? P.tones : X.parts)];
	const graph = live(watched.map((at) => watchStore(S, at, routes)), () => routing(ctx, modelOf()), { lazy: true });
	const { k, a, s } = kit(ctx, fxAt), e = kit(ctx, efxAt);
	let body;
	if (sel === 'chorus')
		body = band('CHORUS', cell('Level', k('Chorus:Level', 'LEVEL'), a('Chorus:Output assign', 'Output')),
			cell('Modulation', k('Chorus:Rate', 'RATE'), k('Chorus:Depth', 'DEPTH'), k('Chorus:Pre delay', 'PRE-DELAY'), k('Chorus:Feedback', 'FEEDBACK')));
	else if (sel === 'reverb')
		body = band('REVERB', cell('Type', s('Reverb:Type', 'Type')), cell('Level', k('Reverb:Level', 'LEVEL')),
			cell('Reverb', k('Reverb:Time', 'TIME'), s('Reverb:HF damp', 'HF damp', { w: 90 }), k('Reverb:Feedback', 'FEEDBACK')));
	else if (/^tone\d$/.test(sel) && P)
		body = band(`TONE ${+sel.slice(4) + 1}`, toneOutput(ctx, P.tones[+sel.slice(4)]));
	else if (/^part\d+$/.test(sel) && X)
		body = band(`PART ${+sel.slice(4) + 1}`, toneOutput(ctx, X.parts[+sel.slice(4)]));
	else
		body = [band('EFX', cell('Type', e.s('EFX:Type', 'Type')),
			cell('Output', e.a('EFX:Output assign', 'Output'), e.k('EFX:Output level', 'LEVEL'), e.k('EFX:Chorus send level', 'CHORUS'), e.k('EFX:Reverb send level', 'REVERB')),
			cell(from == null ? (ctx.fx && ctx.fx.mfx ? 'names and values from the firmware’s own pages' : '') : `part ${from + 1}’s patch: its source is set under SOURCES`)),
		followType(S, efxAt, 'EFX:Type', () => [band(null, cell(null, diagramFor('JV-1080', 'mfx', S.get(efxAt, 'EFX:Type'))), efxParams(ctx, efxAt))]),
		band('CONTROL', [1, 2].map((c) => cell(`Control ${c}`, e.s(`EFX:Control source ${c}`, 'Source'), e.k(`EFX:Control depth ${c}`, 'DEPTH'))))];
	const head = h('div', { class: 'hint' }, 'Click a block for its settings.');
	const sourcesBand = X ? band('SOURCES', cell('The EFX the performance plays: its own (PERFORM) or a part’s patch’s',
		select(S, X.common, 'EFX:Source', { label: 'EFX', w: 200, labels: (t) => (/^\d+$/.test(t) ? `Part ${t}: ${S.name(partName(ctx, +t - 1).at) || '—'}` : t) }))) : null;
	if (X)
		S.bind(X.common, (q) => { if (q && q.name === 'EFX:Source') ctx.render(true); });
	return [head, graph, sourcesBand, ...[body].flat()];
}
const toneOutput = (ctx, at) => {
	const { k, s } = kit(ctx, at);
	return cell('Output', s('Output assign', 'Output'), k('Output level', 'LEVEL'), k('Chorus send level', 'CHORUS'), k('Reverb send level', 'REVERB'));
};

// the tones' key and velocity ranges: the values, and the ranges as bars to drag
function ranges(ctx, P) {
	const S = ctx.store;
	return tonesOf(ctx, P, [
		['Keyboard', null, ({ n }) => [[n('Key range lower', 'Lower', { w: 44 })], [n('Key range upper', 'Upper', { w: 44 })]]],
		['Keyboard range', null, (K, at) => [[rangeBar(S, at, { lower: 'Key range lower', upper: 'Key range upper' }, {}), 4]]],
		['Velocity', null, ({ n, k }) => [[n('Velocity range lower', 'Lower', { w: 44 })], [n('Velocity range upper', 'Upper', { w: 44 })], [k('Velocity cross fade depth', 'X-fade')]]],
		['Velocity range', null, (K, at) => [[rangeBar(S, at, { lower: 'Velocity range lower', upper: 'Velocity range upper' }, { color: 'green88' }), 4]]],
	]);
}

const PATCH_PAGES = {
	Common: (ctx, P) => {
		const S = ctx.store, C = P.common, { k, a, t } = kit(ctx, C);
		return [
			soundHead(ctx, 'PATCHES', 'PATCH', nameField(S, C, 'Name')),
			band('MASTER',
				cell('Output', k('Patch level', 'LEVEL'), k('Patch pan', 'PAN')),
				cell('Tune', k('Octave shift', 'OCTAVE'), a('Stretch tune depth', 'Stretch')),
				cell('Bend range', k('Bender range up', 'UP'), k('Bender range down', 'DOWN')),
				cell('Voice', a('Voice priority', 'Priority'), k('Analog feel depth', 'ANALOG FEEL'))),
			band('PLAY',
				cell('Solo', a('Key assign mode', 'Mono / poly'), t('Solo legato', 'Legato')),
				cell('Portamento', t('Portamento switch', 'On'), a('Portamento mode', 'Mode'), a('Portamento type', 'Type'),
					a('Portamento start', 'Start'), k('Portamento time', 'TIME')),
				cell('Tempo', k('Default tempo', 'TEMPO'))),
			jvStructure(ctx, P),
		];
	},
	Ranges: (ctx, P) => [h('div', { class: 'hint' }, 'The velocity ranges count while the patch’s velocity range switch (PATCH) is on.'), ...ranges(ctx, P)],
	'WG · Pitch': (ctx, P) => tonesOf(ctx, P, [
		['Wave', null, ({ a }, at) => [[stack(waveSource(ctx.store, at, 'Wave group', 'Wave group ID', ctx.waveGroups()),
			waveField(ctx.store, at, 'Wave group', 'Wave group ID', 'Wave number', ctx, { label: 'Wave' })), 3, true], [a('Wave gain', 'Gain')]]],
		['FXM', null, ({ k, a, t }) => [[t('FXM switch', 'FXM')], [a('FXM color', 'Color')], [k('FXM depth', 'Depth')]]],
		['Delay', null, ({ k, s }) => [[s('Tone delay mode', 'Mode'), 3, true], [k('Tone delay time', 'Time')]]],
		['Tune', null, ({ k }) => [[k('Coarse tune', 'Coarse')], [k('Fine tune', 'Fine')], [k('Random pitch depth', 'Random')], [k('Pitch keyfollow', 'Keyfollow')]]],
		['Pitch envelope', null, ({ k }) => [[k('P-ENV depth', 'Depth')], [k('P-ENV velocity sensitivity', 'Velocity')], [k('P-ENV time keyfollow', 'Time KF')]]],
		['Time velocity', null, ({ k }) => [[k('P-ENV velocity time 1 sensitivity', 'T1 vel')], [k('P-ENV velocity time 4 sensitivity', 'T4 vel')]]],
		pics('Envelope curve', P, (at) => env(ctx, at, 'P-ENV', 4, { color: 'accent', w: across() })),
	]),
	TVF: (ctx, P) => tonesOf(ctx, P, [
		['Filter', null, ({ k, a }) => [[a('Filter type', 'Type'), 2], [k('Cutoff frequency', 'Cutoff')], [k('Resonance', 'Resonance')]]],
		pics('Frequency response', P, (at) => tvfGraph(ctx, at, { w: across() })),
		['Cutoff', null, ({ k }) => [[k('Cutoff keyfollow', 'Keyfollow')], [k('Resonance velocity sensitivity', 'Res vel')]]],
		['Envelope', null, ({ k }, at) => [[k('F-ENV depth', 'Depth')], [curve(ctx, at, 'F-ENV velocity curve')], [k('F-ENV velocity sensitivity', 'Vel depth')],
			[k('F-ENV time keyfollow', 'Time KF')]]],
		['Time velocity', null, ({ k }) => [[k('F-ENV velocity time 1 sensitivity', 'T1 vel')], [k('F-ENV velocity time 4 sensitivity', 'T4 vel')]]],
		pics('Envelope curve', P, (at) => env(ctx, at, 'F-ENV', 4, { w: across() })),
	]),
	TVA: (ctx, P) => tonesOf(ctx, P, [
		['Level', null, ({ k }, at) => [[k('Tone level', 'Level')], [curve(ctx, at, 'A-ENV velocity curve')], [k('A-ENV velocity sensitivity', 'Velocity')]]],
		['Pan', null, ({ k }) => [[k('Tone pan', 'Pan')], [k('Pan keyfollow', 'Keyfollow')], [k('Random pan depth', 'Random')], [k('Alternate pan depth', 'Alternate')]]],
		['Bias', null, ({ k, a }) => [[k('Bias level', 'Level')], [k('Bias point', 'Point')], [a('Bias direction', 'Direction'), 2]]],
		['Envelope', null, ({ k }) => [[k('A-ENV velocity time 1 sensitivity', 'T1 vel')], [k('A-ENV velocity time 4 sensitivity', 'T4 vel')], [k('A-ENV time keyfollow', 'Time KF')]]],
		pics('Envelope curve', P, (at) => env(ctx, at, 'A-ENV', 3, { color: 'green', w: across() })),
	]),
	LFO: (ctx, P) => tonesOf(ctx, P, [1, 2].flatMap((n) => {
		const L = `LFO ${n} `;
		return [
			[`LFO ${n}`, null, ({ k, a, t, s }) => [[s(L + 'waveform', 'Form', { w: 60 })], [t(L + 'key trigger', 'Key sync')], [k(L + 'rate', 'Rate')], [a(L + 'external sync', 'Sync')]]],
			[`LFO ${n} offset`, null, ({ a }) => [[a(L + 'level offset', '', { cols: 5 }), 4]]],
			pics(`LFO ${n} waveform`, P, (at) => lfoPlot(ctx.store, at, L, { w: across(), h: 96, color: n === 1 ? 'accent' : 'orange',
				names: { 'Wave Form': 'waveform', Offset: 'level offset', 'Delay Time': 'delay time', 'Fade Time': 'fade time', 'Fade Mode': 'fade mode' } })),
			[`LFO ${n} delay \u00b7 fade`, null, ({ k, a }) => [[k(L + 'delay time', 'Delay')], [a(L + 'fade mode', 'Fade'), 2], [k(L + 'fade time', 'Fade time')]]],
			[`LFO ${n} depth`, null, ({ k }) => [[k(`Pitch LFO ${n} depth`, 'Pitch')], [k(`Filter LFO ${n} depth`, 'TVF')], [k(`Amplitude LFO ${n} depth`, 'TVA')], [k(`Pan LFO ${n} depth`, 'Pan')]]],
		];
	})),
	'Control Switch': (ctx, P) => tonesOf(ctx, P, [
		['Receive', null, ({ t }) => [[t('Bender control switch', 'Bender')], [t('Volume control switch', 'Volume')], [t('Hold-1 control switch', 'Hold-1')],
			[t('Redamper control switch', 'Redamper')]]],
		['Pan', null, ({ a }) => [[a('Pan control switch', 'Pan'), 2]]],
	]),
	// the patch's controllers as the XVs' matrix: the sources the patch chooses, then each tone's four destinations of
	// each controller with how far each goes
	Controllers: (ctx, P) => {
		const c = kit(ctx, P.common);
		return [systemControls(ctx),
			band('SOURCES', cell('Controller 2', c.s('Patch control source 2', 'Source')), cell('Controller 3', c.s('Patch control source 3', 'Source')),
				cell('Hold / peak', c.a('EFX control hold/peak', 'EFX'), c.a('Control 1 hold/peak', 'Controller 1'),
					c.a('Control 2 hold/peak', 'Controller 2'), c.a('Control 3 hold/peak', 'Controller 3'))),
			...tonesOf(ctx, P, [1, 2, 3].flatMap((n) => [1, 2, 3, 4].map((d) =>
				[`Controller ${n} \u00b7 ${d}`, null, ({ k, s }) => [[s(`Controller ${n} destination ${d}`, 'To'), 3, true], [k(`Controller ${n} depth ${d}`, 'Depth')]]])))];
	},
	Effects: (ctx) => effectsOf(ctx, 'PATCH'),
};

function buildPatch(ctx, sub) {
	const P = patchAt(ctx);
	linkTones(ctx, P.tones);
	return (PATCH_PAGES[sub] || PATCH_PAGES.Common)(ctx, P);
}

// the system controls the patch's System control sources are, for its Controllers page
const readsPatch = (ctx) => { const P = patchAt(ctx); return [P.common, ...P.tones, ...(/Controllers$/.test(ctx.state.sub[ctx.state.mode] || '') ? [ctx.sys] : [])]; };

// a JV patch's frame, of the pages `pages`: its crumb after `crumbs`, its tabs led by `pre` (a part's 'Part › ')
export const patchFrameOf = (pages) => (ctx, sub, pre, crumbs, o) => {
	tabOf(ctx).patch = sub.slice(pre.length);
	return { crumbs: [...crumbs, { pos: o.pos, name: ctx.store.name(ctx.map.child(ctx.map.tempPatch(o.part), 'Patch Common')), sub: pre + 'Common', list: o.list }], strip: null,
		tabs: Object.keys(pages).filter((n) => n !== 'Effects').map((n) => [pre + n, tabLabel(n, 'PATCH')]) };
};
const patchFrame = patchFrameOf(PATCH_PAGES);

export const jv1080PatchPage = {
	nav: [['PATCH', Object.keys(PATCH_PAGES)]],
	over: () => [['Effects', 'EFFECTS']],
	frame(ctx, sub) {
		const F = patchFrame(ctx, sub, '', [], { part: ctx.part, pos: '' });
		return { ...F, tree: () => [{ d: 0, pos: '', name: F.crumbs[0].name, sel: true }] };
	},
	build(ctx) { return buildPatch(ctx, ctx.state.sub.PATCH || 'Common'); },
	reads: readsPatch,
	title(ctx) { return ctx.store.name(patchAt(ctx).common); },
};

// ------------------------------------------------------------------ the performance

function perfAt(ctx) {
	const at = ctx.map.tempPerformance();
	return { at, common: ctx.map.child(at, 'Performance Common'), parts: range(16).map((p) => ctx.map.child(at, `Performance Part (Part ${p + 1})`)) };
}

function partName(ctx, p) {
	return p === ctx.map.rhythmPart ? { at: ctx.map.child(ctx.map.tempRhythm(p), 'Rhythm Common'), rhythm: true }
		: { at: ctx.map.child(ctx.map.tempPatch(p), 'Patch Common'), rhythm: false };
}

// what a part plays as the library names it: the internal group's USER (ID 1) and PR-A to PR-D (IDs 3 to 6), a PCM
// card's, an expansion board's (its ID the board's number)
function soundOf(group, id, n) {
	const num = String(n + 1).padStart(3, '0');
	if (group === 0)
		return `${id === 1 ? 'USER' : id >= 3 && id <= 6 ? `PR-${'ABCD'[id - 3]}` : `INT ${id}`}:${num}`;
	return `${group === 1 ? 'CARD' : `EXP ${id}`}:${num}`;
}

const PERF_PAGES = {
	Common: (ctx, X) => {
		const { k, t } = kit(ctx, X.common);
		return [soundHead(ctx, 'PERFORMANCES', 'PERFORMANCE', nameField(ctx.store, X.common, 'Name')),
		band('MASTER', cell('Play', k('Default tempo', 'TEMPO'), t('Key range switch', 'Key ranges'))),
		band('VOICE RESERVE', cell('Voices kept for each part', h('div', { class: 'grid16' }, range(16).map((p) =>
			knob(ctx.store, X.common, `Part ${p + 1} voice reserve`, { label: `${p + 1}`, size: 13 })))))];
	},
	Mixer: (ctx, X) => {
		const S = ctx.store, st = ctx.state;
		return [mixerBox(range(16).map((p) => {
			const at = X.parts[p], nm = partName(ctx, p);
			const sel = `${p === ctx.map.rhythmPart ? 'RHY' : 'PAT'} ${soundOf(S.get(at, 'Patch group'), S.get(at, 'Patch group ID'), S.get(at, 'Patch number'))}`;
			const name = live(watchStore(S, nm.at), () => h('div', { class: 'pname', title: 'Click to choose what the part plays',
				onclick: (e) => { e.stopPropagation(); st.part = p; soundBrowser(ctx, p); } }, h('small', { class: nm.rhythm ? 'rhy' : '' }, sel), S.name(nm.at) || '—'));
			const on = S.get(at, 'MIDI receive switch');
			return h('div', { class: 'strip' + (st.part === p ? ' sel' : ''), onclick: () => { if (st.part !== p) { st.part = p; ctx.render(); } } },
				h('div', { class: 'head' }, `PART ${p + 1}`), name,
				select(S, at, 'MIDI channel', { label: '', labels: (t) => `Channel ${t}` }),
				h('div', { class: 'grid opt', style: { gap: '2px', justifyContent: 'center' } },
					knob(S, at, 'Chorus send level', { label: 'CHO', size: 11, value: false }),
					knob(S, at, 'Reverb send level', { label: 'REV', size: 11, value: false })),
				h('div', { class: 'opt' }, knob(S, at, 'Part pan', { label: 'PAN', size: 12 })),
				select(S, at, 'Output assign', { label: '' }),
				levels(ctx, p, at, 'Part level', /^MIDI channel$/),
				muteSolo(ctx, partsOf(ctx, X), p),
				h('div', { class: 'eb' }, h('button', { title: 'PARTS, this part’s row open', onclick: (e) => { e.stopPropagation(); openPart(ctx, 'PERFORMANCE', p); } }, 'PART'),
					h('button', { title: 'Edit the part’s patch (part 10: the rhythm set)', onclick: (e) => { e.stopPropagation(); partsOf(ctx, X).edit(p); } }, 'EDIT')));
		}))];
	},
	Splits: (ctx, X) => [h('div', { class: 'hint' }, 'The key ranges count while the performance’s key range switch (PERFORMANCE) is on.'), ...splitsTable(ctx, partsOf(ctx, X))],
	Parts: (ctx, X) => partList(ctx, 'PERFORMANCE', partsOf(ctx, X)),
	Tone: (ctx, X) => toneTable(ctx, partsOf(ctx, X)),
	MIDI: (ctx, X) => midiTable(ctx, partsOf(ctx, X)),
	Effects: (ctx) => effectsOf(ctx, 'PERFORMANCE'),
};

const RHYTHM_SUBS = ['Common', KEY + 'Key'];
const PERF_SUBS = ['Common', 'Parts', 'Tone', 'MIDI', 'Splits', 'Mixer', 'Effects'];
const partSubs = (ctx) => (ctx.state.part === ctx.map.rhythmPart ? RHYTHM_SUBS : Object.keys(PATCH_PAGES).filter((n) => n !== 'Effects'));

// the performance's parts as parts.js lays them out
function partsOf(ctx, X) {
	const S = ctx.store, st = ctx.state;
	const edit = (p) => {
		st.part = p;
		const want = PART + ((p === ctx.map.rhythmPart ? tabOf(ctx).rhythm : tabOf(ctx).patch) || 'Common');
		ctx.goto('PERFORMANCE', partSubs(ctx).map((s) => PART + s).includes(want) ? want : PART + 'Common');
	};
	const rx = (p) => ({ on: !S.get(X.parts[p], 'MIDI receive switch'), title: 'MIDI receive switch off',
		toggle: () => S.set(X.parts[p], 'MIDI receive switch', S.get(X.parts[p], 'MIDI receive switch') ? 0 : 1) });
	const q = (n) => ctx.map.param(X.parts[0].id, n);
	return {
		S, parts: range(16), at: (p) => X.parts[p], C: ctx.channels, chan: (p) => ctx.partChannel(p),
		info: (p) => {
			const at = X.parts[p], nm = partName(ctx, p);
			return { n: String(p + 1), ch: `CH ${S.text(at, 'MIDI channel')}`, name: S.name(nm.at), rhythm: nm.rhythm, used: !!S.get(at, 'MIDI receive switch'),
				bank: `${nm.rhythm ? 'RHY' : 'PAT'} ${soundOf(S.get(at, 'Patch group'), S.get(at, 'Patch group ID'), S.get(at, 'Patch number'))}` };
		},
		watch: (p) => partName(ctx, p).at,
		pick: (p) => { st.part = p; soundBrowser(ctx, p); },
		edit, canEdit: () => true,
		set: { pos: '', name: S.name(X.common) },
		tops: [['Common', 'PERFORMANCE'], ['Parts', 'PARTS'], ['Tone', 'TONE'], ['MIDI', 'MIDI'], ['Splits', 'SPLITS']],
		sound: (sub, crumbs, o) => (st.part === ctx.map.rhythmPart ? rhythmFrame(ctx, sub, PART, crumbs, o) : patchFrame(ctx, sub, PART, crumbs, o)),
		cols: (H) => [H.pick('MIDI channel', 'Ch', 60), H.sound, H.slider('Part level', 'Level', 120), H.slider('Part pan', 'Pan', 100),
			H.slider('Chorus send level', 'Chorus', 70), H.slider('Reverb send level', 'Reverb', 70), H.bend, H.meter, H.pick('Output assign', 'Output', 88)],
		mute: rx,
		body: (p) => {
			const { k, t, s } = kit(ctx, X.parts[p]);
			return {
				MIDI: () => [cell('Receive', t('MIDI receive switch', 'On'), s('MIDI channel', 'Channel', { w: 60 }), t('Receive program change', 'Program'),
					t('Receive volume', 'Volume'), t('Receive hold-1', 'Hold-1'))],
				TUNE: () => [cell('Tune', k('Pitch coarse tune', 'Coarse'), k('Pitch fine tune', 'Fine'))],
				OUTPUT: () => [cell('Output', s('Output assign', 'Output', { w: 88 }), k('Output level', 'Level')),
					cell('Sends', k('Chorus send level', 'Chorus'), k('Reverb send level', 'Reverb')),
					cell('Voices', knob(S, X.common, `Part ${p + 1} voice reserve`, { label: 'Reserve' }))],
			};
		},
		tone: [['Pitch coarse tune', 'Coarse'], ['Pitch fine tune', 'Fine'], ['Output level', 'Out level']],
		midi: [['MIDI receive switch', 'Receive'], ['MIDI channel', 'Channel'], ['Receive program change', 'Program'], ['Receive volume', 'Volume'], ['Receive hold-1', 'Hold-1']]
			.filter(([n]) => ctx.map.has(X.parts[0].id, n)).map(([n, label]) => ({ q: q(n), label, at: (p) => X.parts[p] })),
		split: { names: { lower: 'Key range lower', upper: 'Key range upper' }, color: (p) => (p === ctx.map.rhythmPart ? 'orange' : null) },
	};
}

export const jv1080PerfPage = {
	nav: null,
	first: 'Parts',
	navOf(ctx) {
		const st = ctx.state;
		if (st.part > 15)
			st.part = 0;
		return [['PERFORMANCE', PERF_SUBS], ['PART', partSubs(ctx).map((s) => PART + s)]];
	},
	over: () => [['Mixer', 'MIXER'], ['Effects', 'EFFECTS']],
	frame(ctx, sub) { return partsFrame(ctx, 'PERFORMANCE', sub, partsOf(ctx, perfAt(ctx))); },
	build(ctx) {
		const sub = ctx.state.sub.PERFORMANCE || 'Parts';
		if (sub.startsWith(PART))
			return ctx.state.part === ctx.map.rhythmPart ? buildRhythm(ctx, sub.slice(PART.length)) : buildPatch(ctx, sub.slice(PART.length));
		return (PERF_PAGES[sub] || PERF_PAGES.Parts)(ctx, perfAt(ctx));
	},
	reads(ctx) {
		const X = perfAt(ctx);
		const sub = ctx.state.sub.PERFORMANCE || 'Parts';
		const names = range(16).map((p) => ({ at: partName(ctx, p).at, n: 12 }));
		if (sub.startsWith(PART))
			return [X.common, X.parts[ctx.state.part], ...names, ...(ctx.state.part === ctx.map.rhythmPart ? readsRhythm(ctx) : readsPatch(ctx))];
		// the EFX a part's patch lends the performance
		const src = ctx.store.get(X.common, 'EFX:Source');
		const lent = sub === 'Effects' && src ? [ctx.map.child(ctx.map.tempPatch(src <= 9 ? src - 1 : src), 'Patch Common')] : [];
		return [X.common, ...X.parts, ...names, ...lent];
	},
	title(ctx) { return ctx.store.name(perfAt(ctx).common); },
};

// ------------------------------------------------------------------ the rhythm set (part 10's)

// a rhythm key's wave by its name, where the machine's tables name its group's waves
function waveName(ctx, at) {
	const S = ctx.store, g = S.get(at, 'Wave group'), n = S.get(at, 'Wave number');
	const id = ctx.map.has(at.id, 'Wave group ID') ? S.get(at, 'Wave group ID') : (ctx.waveGroups().find((x) => x.type === g) || { id: 1 }).id;
	const names = ctx.waveNames(g, id);
	return names && names[n] ? names[n] : `${S.text(at, 'Wave group')} ${n + 1}`;
}

// a JV's rhythm set in the frame (parts.js keysFrame): its keys lo to hi, each named by its wave while its tone is
// on; keyAt(n) a key's leaf.  A key is one page, so it has no tabs
export function jvKeysFrame(ctx, sub, pre, crumbs, o, R) {
	const S = ctx.store;
	return keysFrame(ctx, sub, pre, crumbs, { S, name: R.name, pos: o.pos, list: o.list, lo: R.lo, hi: R.hi,
		keyName: (n) => (S.get(R.keyAt(n), 'Tone switch') ? waveName(ctx, R.keyAt(n)) : ''),
		watch: (n) => watchStore(S, R.keyAt(n), (q) => !q || /^(Tone switch|Wave)/.test(q.name)),
		setTabs: [['Common', 'RHYTHM SET']], keyTabs: [['Key', 'RHYTHM KEY']] });
}
const rhythmOf = (ctx) => {
	const R = ctx.map.tempRhythm(ctx.map.rhythmPart);
	return { common: ctx.map.child(R, 'Rhythm Common'), key: (n) => ctx.map.child(R, `Rhythm Note (Key # ${n})`) };
};
function rhythmFrame(ctx, sub, pre, crumbs, o) {
	const R = rhythmOf(ctx);
	if (ctx.state.key < 35 || ctx.state.key > 98)
		ctx.state.key = 36;
	return jvKeysFrame(ctx, sub, pre, crumbs, o, { name: ctx.store.name(R.common), lo: 35, hi: 98, keyAt: R.key });
}

function buildRhythm(ctx, sub) {
	const S = ctx.store, st = ctx.state, R = rhythmOf(ctx);
	if (st.key < 35 || st.key > 98)
		st.key = 36;
	if (sub !== KEY + 'Key')
		return [soundHead(ctx, 'RHYTHM SETS', 'RHYTHM SET', nameField(S, R.common, 'Name')),
			band(null, cell('Part 10 of the performance', h('div', { class: 'hint' }, 'A key on the strip above opens its page.')))];
	const K = R.key(st.key), { k, a, t, s, n } = kit(ctx, K);
	return [
		band(`KEY ${noteName(st.key)}`, cell('Tone', t('Tone switch', 'On')),
			cell('Wave', stack(waveSource(S, K, 'Wave group', 'Wave group ID', ctx.waveGroups()),
				waveField(S, K, 'Wave group', 'Wave group ID', 'Wave number', ctx, { label: 'Wave' })), a('Wave gain', 'Gain')),
			cell('Play', k('Bender range', 'Bend'), s('Mute group', 'Mute group', { w: 70 }), a('Envelope mode', 'Envelope'), n('Source key', 'Source key')),
			cell('Receive', t('Volume control switch', 'Volume'), t('Hold-1 control switch', 'Hold-1'), a('Pan control switch', 'Pan'))),
		band('PITCH', cell('Tune', k('Fine tune', 'Fine'), k('Random pitch depth', 'Random')),
			cell('Envelope', k('P-ENV depth', 'Depth'), k('P-ENV velocity sensitivity', 'Velocity'), k('P-ENV velocity time sensitivity', 'Time vel')),
			cell(null, env(ctx, K, 'P-ENV', 4, { color: 'accent' }))),
		band('TVF', line(cell('Filter', a('Filter type', 'Type'), k('Cutoff frequency', 'Cutoff'), k('Resonance', 'Resonance'), k('Resonance velocity sensitivity', 'Res vel')),
			cell(null, filterPlot(S, K, TVF, { rate: 32000, feedback: ctx.curves.resonance }))),
		line(cell('Envelope', k('F-ENV depth', 'Depth'), k('F-ENV velocity sensitivity', 'Velocity'), k('F-ENV velocity time sensitivity', 'Time vel')),
			cell(null, env(ctx, K, 'F-ENV', 4)))),
		band('TVA', cell('Level', k('Tone level', 'Level'), k('A-ENV velocity sensitivity', 'Velocity'), k('A-ENV velocity time sensitivity', 'Time vel')),
			cell('Pan', k('Tone pan', 'Pan'), k('Random pan depth', 'Random'), k('Alternate pan depth', 'Alternate')),
			cell(null, env(ctx, K, 'A-ENV', 3, { color: 'green' }))),
		band('OUTPUT', toneOutput(ctx, K))];
}

function readsRhythm(ctx) {
	const R = ctx.map.tempRhythm(ctx.map.rhythmPart);
	const keys = [];
	for (let n = 35; n <= 98; n++)
		keys.push(ctx.map.child(R, `Rhythm Note (Key # ${n})`));
	return [ctx.map.child(R, 'Rhythm Common'), ...keys];
}

export const jv1080RhythmPage = {
	nav: [['RHYTHM SET', RHYTHM_SUBS]],
	first: KEY + 'Key',
	frame(ctx, sub) {
		const F = rhythmFrame(ctx, sub, '', [], { pos: '' });
		return { ...F, tree: () => [{ d: 0, pos: '', name: F.crumbs[0].name, sel: F.crumbs.length === 1, open: true, go: () => ctx.goto('RHYTHM', 'Common') }, ...F.keys(1)] };
	},
	build(ctx) { return buildRhythm(ctx, ctx.state.sub.RHYTHM || KEY + 'Key'); },
	// the part too: the strip plays on its channel
	reads: (ctx) => [ctx.partAt(ctx.map.rhythmPart), ...readsRhythm(ctx)],
	title(ctx) { return ctx.store.name(rhythmOf(ctx).common); },
};
