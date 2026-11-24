// The JV-880's pages: the JV-1080's layout and controls over the JV-880's own parameters.  Its patch is four tones
// under one common block that holds the reverb and chorus; each tone has a dry level and two sends, out to MAIN or
// SUB; its controllers are each tone's own, four destinations for each of modulation, aftertouch and expression.
// A performance is eight parts, part 8 the rhythm set's; its own reverb and chorus take the place of the patches',
// each part switching its sends to them on or off.  A rhythm set is a tone on each key from C2 to C7, without a name.

import { h, knob, select, nameField, cell, band, line, stack, lfoPlot, live, watchStore, rangeBar, toggle, waveSource, waveField, filterGraph, filterPlot } from './ui.js';
import { noteName } from './map.js';
import { soundBrowser } from './library.js';
import { soundHead, initCopy } from './head.js';
import { range, linkTones, routing, levels } from './pages_xv.js';
import { kit, env, jvKeysFrame, tonesOf, pics, patchFrameOf } from './pages_jv1080.js';
import { across, curvePick, mixerBox } from './strips.js';
import { PART, KEY, tabOf, openPart, partsFrame, partList, midiTable, muteSolo, toneTable } from './parts.js';

function patchAt(ctx) {
	const at = ctx.map.tempPatch(ctx.part);
	return { at, common: ctx.map.child(at, 'Patch Common'), tones: range(4).map((t) => ctx.map.child(at, `Patch Tone (Tone ${t + 1})`)) };
}

// the wave a tone plays: its group (the internal waves, the expansion board, the PCM card) and its number, named
// where the machine's tables name the group's waves
const waveOf = (ctx, at) => stack(waveSource(ctx.store, at, 'Wave group', null, ctx.waveGroups()),
	waveField(ctx.store, at, 'Wave group', null, 'Wave number', ctx, { label: 'Wave' }));
const wave = (ctx, at) => cell('Wave', waveOf(ctx, at));

// The filter as the GP-4 runs it, from the firmware's tables (maps/curves_jv880.json): the cutoff a coefficient, the resonance a
// damping by SOFT's table or HARD's (HARD's falls twice as fast), and the coefficient held under what that damping
// allows.  Resonance 0 damps low cutoffs a little more, as the unit's own registers show.
function gpFilter(T, S, at, names = TVF) {
	const tap = { LPF: 'low', HPF: 'high' }[S.text(at, names.type)] || 'off';
	const c = S.get(at, names.cutoff), r = S.get(at, names.resonance), hard = S.text(at, 'Resonance mode') === 'HARD';
	const w = T.cutoff[c];
	const d = r ? (hard ? T.hard : T.soft)[r] >> 8 : Math.max(64, 75 - Math.floor((w + 3632) / 2075));
	const top = T.cap[hard ? r : (r + 1) >> 1] >> 8;
	return { f: Math.min(w >> 8, top) / 128, q: d / 64, tap };
}
const TVF = { type: 'Filter mode', cutoff: 'Cutoff frequency', resonance: 'Resonance', keyfollow: 'Cutoff key follow' };
const tvfGraph = (ctx, at, o = {}) => (ctx.curves.gp ? filterGraph(ctx.store, at, TVF, { rate: 32000, coefficients: () => gpFilter(ctx.curves.gp, ctx.store, at), ...o }) : null);
const curve = (ctx, at, name, label = 'Vel curve') => curvePick(ctx.store, at, name, ctx.curves.velocity, { fixed: false, label });

// the tones' velocity ranges: the values, and the range as a bar to drag
function ranges(ctx, P) {
	const S = ctx.store;
	return tonesOf(ctx, P, [
		['Velocity', null, ({ n }) => [[n('Velocity range lower', 'Lower', { w: 44 })], [n('Velocity range upper', 'Upper', { w: 44 })]]],
		['Velocity range', null, (K, at) => [[rangeBar(S, at, { lower: 'Velocity range lower', upper: 'Velocity range upper' }, { color: 'green88' }), 4]]],
	]);
}

// The effects: a patch's tones (each its dry level to MAIN or SUB and its sends to the chorus and the reverb) or a
// performance's parts (each to MAIN, SUB or as its patch says, its sends switched on or off), the chorus into the
// reverb or the mix, both to MAIN; a block clicked for its settings below
function effects(ctx, fxAt, sources) {
	const S = ctx.store, st = ctx.state, C = fxAt, perf = sources.perf;
	const own = perf ? /^part\d$/ : /^tone\d$/, word = perf ? 'part' : 'tone';
	const sel = st.fxSel === 'chorus' || own.test(st.fxSel || '') ? st.fxSel : 'reverb';
	const pick = (k) => () => { st.fxSel = k; ctx.render(); };
	const G = 'green', O = 'orange';
	const OUT = { MAIN: 'oMAIN', SUB: 'oSUB', PATCH: 'oPATCH' };
	const modelOf = () => {
		const wires = [];
		const srcs = sources.list.map((at, t) => {
			const id = `s${t}`;
			if (!perf && S.get(at, 'Dry level'))
				wires.push({ from: id, to: OUT[S.text(at, 'Output select')] || 'oMAIN', color: G });
			if (perf)
				wires.push({ from: id, to: OUT[S.text(at, 'Output select')] || 'oMAIN', color: G });
			if (perf ? S.get(at, 'Chorus switch') : S.get(at, 'Chorus send level'))
				wires.push({ from: id, to: 'cho', color: O, dash: true });
			if (perf ? S.get(at, 'Reverb switch') : S.get(at, 'Reverb send level'))
				wires.push({ from: id, to: 'rev', color: O, dash: true });
			return { id, label: sources.label(t), sub: perf ? null : `out ${S.get(at, 'Dry level')} · cho ${S.get(at, 'Chorus send level')} · rev ${S.get(at, 'Reverb send level')}`,
				click: pick(`${word}${t}`), sel: sel === `${word}${t}` };
		});
		const fx = [
			{ id: 'cho', label: 'CHORUS', sub: `${S.text(C, 'Chorus type')} · rate ${S.get(C, 'Chorus rate')}`, click: pick('chorus'), sel: sel === 'chorus',
				levels: `level ${S.get(C, 'Chorus level')}` },
			{ id: 'rev', label: 'REVERB', sub: S.text(C, 'Reverb type'), click: pick('reverb'), sel: sel === 'reverb', levels: `level ${S.get(C, 'Reverb level')}` },
		];
		wires.push(S.text(C, 'Chorus output') === 'REV' ? { from: 'cho', to: 'rev', color: O, dash: true } : { from: 'cho', to: 'oMAIN', color: G });
		wires.push({ from: 'rev', to: 'oMAIN', color: G });
		const outputs = [{ id: 'oMAIN', label: 'MAIN L·R' }, { id: 'oSUB', label: 'SUB L·R' }, ...(perf ? [{ id: 'oPATCH', label: 'AS THE PATCH' }] : [])];
		const cols = Object.fromEntries([...srcs.map((x) => [x.id, 0]), ['cho', 1], ['rev', 1], ...outputs.map((o) => [o.id, 3])]);
		return { sources: srcs, sourceH: perf ? 22 : 34, mfx: fx, fx2: [], outputs, wires, longWires: wires.filter((w) => cols[w.to] - cols[w.from] > 1).length,
			note: `click a ${word} for its output and sends` };
	};
	const routes = (q) => !q || /level|switch$|Output select|type$|^Chorus (rate|output)$/.test(q.name);
	const graph = live([C, ...sources.list].map((at) => watchStore(S, at, routes)), () => routing(ctx, modelOf()), { lazy: true });
	const { k, a, s } = kit(ctx, C);
	let body;
	if (sel === 'chorus')
		body = band('CHORUS', cell('Type', s('Chorus type', 'Type')), cell('Level', k('Chorus level', 'LEVEL'), a('Chorus output', 'Output')),
			cell('Modulation', k('Chorus rate', 'RATE'), k('Chorus depth', 'DEPTH'), k('Chorus feedback', 'FEEDBACK')));
	else if (own.test(sel)) {
		const n = +sel.slice(word.length), t = kit(ctx, sources.list[n]);
		body = perf ? band(`PART ${n + 1}`, cell('Output', t.s('Output select', 'Output')), cell('Sends', t.t('Chorus switch', 'Chorus'), t.t('Reverb switch', 'Reverb')))
			: band(`TONE ${n + 1}`, cell('Output', t.s('Output select', 'Output'), t.k('Dry level', 'LEVEL'),
				t.k('Chorus send level', 'CHORUS'), t.k('Reverb send level', 'REVERB')));
	} else
		body = band('REVERB', cell('Type', s('Reverb type', 'Type')), cell('Level', k('Reverb level', 'LEVEL')),
			cell('Reverb', k('Reverb time', 'TIME'), k('Delay feedback', 'FEEDBACK'), k('Reverb feedback', 'FEEDBACK')));
	const sw = kit(ctx, ctx.sys);
	return [h('div', { class: 'hint' }, 'Click a block for its settings.'), graph, body,
		band('SYSTEM', cell('Set for the whole unit', sw.a('Output mode', 'Outputs'), sw.t('Chorus switch', 'Chorus'), sw.t('Reverb switch', 'Reverb')),
			cell(perf ? 'The patches’ own chorus and reverb are not heard in a performance; with the outputs at OUT4 the sound leaves dry, by each output select.'
				: 'With the outputs at OUT4 the sound leaves dry, by each tone’s output select.'))];
}

const PATCH_PAGES = {
	Common: (ctx, P) => {
		const S = ctx.store, C = P.common, { k, a, t } = kit(ctx, C);
		return [
			soundHead(ctx, 'PATCHES', 'PATCH', nameField(S, C, 'Name')),
			band('MASTER',
				cell('Output', k('Patch level', 'LEVEL'), k('Patch pan', 'PAN')),
				cell('Bend range', k('Bend range up', 'UP'), k('Bend range down', 'DOWN')),
				cell('Voice', k('Analog feel', 'ANALOG FEEL'))),
			band('PLAY',
				cell('Solo', a('Key assign', 'Mono / poly'), t('Solo legato', 'Legato')),
				cell('Portamento', t('Portamento switch', 'On'), a('Portamento mode', 'Mode'), a('Portamento type', 'Type'), k('Portamento time', 'TIME')),
				cell('Velocity range', t('Velocity switch', 'Ranges'))),
		];
	},
	Ranges: (ctx, P) => [h('div', { class: 'hint' }, 'The velocity ranges count while the patch’s velocity range switch (PATCH) is on.'), ...ranges(ctx, P)],
	// an envelope's on-time sense moves T1 by the note-on velocity, its off-time sense T4 by the note-off velocity
	'WG · Pitch': (ctx, P) => tonesOf(ctx, P, [
		['Wave', null, (K, at) => [[waveOf(ctx, at), 3, true]]],
		['FXM', null, ({ k, t }) => [[t('FXM switch', 'FXM')], [k('FXM depth', 'Depth')]]],
		['Delay', null, ({ k, s }) => [[s('Tone delay mode', 'Mode'), 3, true], [k('Tone delay time', 'Time')]]],
		['Tune', null, ({ k }) => [[k('Pitch coarse', 'Coarse')], [k('Pitch fine', 'Fine')], [k('Random pitch depth', 'Random')], [k('Pitch key follow', 'Keyfollow')]]],
		['Pitch envelope', null, ({ k }) => [[k('P-ENV depth', 'Depth')], [k('P-ENV velocity level sense', 'Velocity')], [k('P-ENV time key follow', 'Time KF')]]],
		['Time velocity', null, ({ k }) => [[k('P-ENV velocity on time sense', 'T1 vel')], [k('P-ENV velocity off time sense', 'T4 vel')]]],
		pics('Envelope curve', P, (at) => env(ctx, at, 'P-ENV', 4, { color: 'accent', w: across() })),
	]),
	TVF: (ctx, P) => tonesOf(ctx, P, [
		['Filter', null, ({ k, a }) => [[a('Filter mode', 'Type')], [k('Cutoff frequency', 'Cutoff')], [k('Resonance', 'Resonance')], [a('Resonance mode', 'Res mode')]]],
		ctx.curves.gp ? pics('Frequency response', P, (at) => tvfGraph(ctx, at, { w: across() })) : null,
		['Cutoff', null, ({ k }) => [[k('Cutoff key follow', 'Keyfollow')]]],
		['Envelope', null, ({ k }, at) => [[k('TVF-ENV depth', 'Depth')], [curve(ctx, at, 'TVF-ENV velocity curve')], [k('TVF-ENV velocity level sense', 'Vel depth')],
			[k('TVF-ENV time key follow', 'Time KF')]]],
		['Time velocity', null, ({ k }) => [[k('TVF-ENV velocity on time sense', 'T1 vel')], [k('TVF-ENV velocity off time sense', 'T4 vel')]]],
		pics('Envelope curve', P, (at) => env(ctx, at, 'TVF-ENV', 4, { w: across() })),
	].filter(Boolean)),
	TVA: (ctx, P) => tonesOf(ctx, P, [
		['Level', null, ({ k }, at) => [[k('Level', 'Level')], [curve(ctx, at, 'TVA-ENV velocity curve')], [k('TVA-ENV velocity level sense', 'Velocity')], [k('Level key follow', 'Keyfollow')]]],
		['Pan', null, ({ k }) => [[k('Pan', 'Pan')], [k('Panning key follow', 'Keyfollow')]]],
		['Envelope', null, ({ k }) => [[k('TVA-ENV velocity on time sense', 'T1 vel')], [k('TVA-ENV velocity off time sense', 'T4 vel')], [k('TVA-ENV time key follow', 'Time KF')]]],
		pics('Envelope curve', P, (at) => env(ctx, at, 'TVA-ENV', 3, { color: 'green', w: across() })),
	]),
	LFO: (ctx, P) => tonesOf(ctx, P, [1, 2].flatMap((n) => {
		const L = `LFO ${n} `;
		return [
			[`LFO ${n}`, null, ({ k, t, s }) => [[s(L + 'form', 'Form', { w: 60 })], [t(L + 'synchro', 'Key sync')], [k(L + 'rate', 'Rate')]]],
			[`LFO ${n} offset`, null, ({ a }) => [[a(L + 'offset', '', { cols: 5 }), 4]]],
			pics(`LFO ${n} waveform`, P, (at) => lfoPlot(ctx.store, at, L, { w: across(), h: 96, color: n === 1 ? 'accent' : 'orange',
				names: { 'Wave Form': 'form', Offset: 'offset', 'Delay Time': 'delay', 'Fade Time': 'fade time', 'Fade Mode': 'fade polarity' } })),
			[`LFO ${n} delay \u00b7 fade`, null, ({ k, a }) => [[k(L + 'delay', 'Delay')], [a(L + 'fade polarity', 'Fade'), 2], [k(L + 'fade time', 'Fade time')]]],
			[`LFO ${n} depth`, null, ({ k }) => [[k(L + 'pitch depth', 'Pitch')], [k(L + 'TVF depth', 'TVF')], [k(L + 'TVA depth', 'TVA')]]],
		];
	})),
	'Control Switch': (ctx, P) => tonesOf(ctx, P, [
		['Receive', null, ({ t }) => [[t('Volume switch', 'Volume')], [t('Hold-1 switch', 'Hold-1')]]],
	]),
	// each tone's three controllers, four destinations each with how far each goes
	Controllers: (ctx, P) => tonesOf(ctx, P, ['Modulation', 'Aftertouch', 'Expression'].flatMap((c) => [1, 2, 3, 4].map((d) =>
		[`${c} \u00b7 ${d}`, null, ({ k, s }) => [[s(`${c} destination ${d}`, 'To'), 3, true], [k(`${c} sense ${d}`, 'Depth')]]]))),
	Effects: (ctx, P) => effects(ctx, P.common, { list: P.tones, label: (t) => `Tone ${t + 1}` }),
};

function buildPatch(ctx, sub) {
	const P = patchAt(ctx);
	linkTones(ctx, P.tones);
	return (PATCH_PAGES[sub] || PATCH_PAGES.Common)(ctx, P);
}

const readsPatch = (ctx) => { const P = patchAt(ctx); return [P.common, ...P.tones, ...(/Effects$/.test(ctx.state.sub[ctx.state.mode] || '') ? [ctx.sys] : [])]; };

const patchFrame = patchFrameOf(PATCH_PAGES);

export const jv880PatchPage = {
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
	return { at, common: ctx.map.child(at, 'Performance Common'), parts: range(8).map((p) => ctx.map.child(at, `Performance Part (Part ${p + 1})`)) };
}

// What a part plays, by its number as the library's banks name it: INT, CARD, PR-A and PR-B, 64 patches each, or on
// part 8 one rhythm set each
const BANKS = ['INT', 'CARD', 'PR-A', 'PR-B'];
function soundOf(ctx, p) {
	const n = ctx.store.get(perfAt(ctx).parts[p], 'Patch number');
	return p === ctx.map.rhythmPart ? `RHY ${BANKS[n >> 6]}` : `PAT ${BANKS[n >> 6]}:${String((n & 63) + 1).padStart(2, '0')}`;
}
// a part's name: its patch's, read from its temporary patch; the rhythm set has none, and is named by its bank
function partName(ctx, p) {
	if (p === ctx.map.rhythmPart)
		return { at: perfAt(ctx).parts[p], rhythm: true, name: () => `${BANKS[ctx.store.get(perfAt(ctx).parts[p], 'Patch number') >> 6]} rhythm set` };
	const at = ctx.map.child(ctx.map.tempPatch(p), 'Patch Common');
	return { at, rhythm: false, name: () => ctx.store.name(at) };
}

const PERF_PAGES = {
	// the name and the voices kept for each part, out of the unit's 28
	Common: (ctx, X) => {
		const S = ctx.store;
		const total = () => range(8).reduce((n, p) => n + S.get(X.common, `Part ${p + 1} voice reserve`), 0);
		return [soundHead(ctx, 'PERFORMANCES', 'PERFORMANCE', nameField(S, X.common, 'Name')),
			band('VOICE RESERVE', cell('Voices kept for each part', stack(h('div', { class: 'grid16' }, range(8).map((p) =>
				knob(S, X.common, `Part ${p + 1} voice reserve`, { label: `${p + 1}`, size: 13 }))),
			live(watchStore(S, X.common, (q) => !q || /voice reserve$/.test(q.name)), () =>
				h('span', { class: 'hint' }, `${total()} of the 28 voices kept; together they cannot pass 28.`)))))];
	},
	Mixer: (ctx, X) => {
		const S = ctx.store, st = ctx.state;
		return [mixerBox(range(8).map((p) => {
				const at = X.parts[p], nm = partName(ctx, p);
				const name = live([watchStore(S, nm.at), watchStore(S, at, (q) => !q || q.name === 'Patch number')], () => h('div', { class: 'pname', title: 'Click to choose what the part plays',
					onclick: (e) => { e.stopPropagation(); st.part = p; soundBrowser(ctx, p); } }, h('small', { class: nm.rhythm ? 'rhy' : '' }, soundOf(ctx, p)), nm.name() || '—'));
				const on = S.get(at, 'MIDI receive switch');
				return h('div', { class: 'strip' + (st.part === p ? ' sel' : ''), onclick: () => { if (st.part !== p) { st.part = p; ctx.render(); } } },
					h('div', { class: 'head' }, `PART ${p + 1}`), name,
					select(S, at, 'MIDI channel', { label: '', labels: (t) => `Channel ${t}` }),
					h('div', { class: 'grid opt', style: { gap: '2px', justifyContent: 'center' } },
						toggle(S, at, 'Chorus switch', { label: 'CHO' }), toggle(S, at, 'Reverb switch', { label: 'REV' })),
					h('div', { class: 'opt' }, knob(S, at, 'Part pan', { label: 'PAN', size: 12 })),
					select(S, at, 'Output select', { label: '' }),
					levels(ctx, p, at, 'Part level', /^MIDI channel$/),
					muteSolo(ctx, partsOf(ctx, X), p),
					h('div', { class: 'eb' }, h('button', { title: 'PARTS, this part’s row open', onclick: (e) => { e.stopPropagation(); openPart(ctx, 'PERFORMANCE', p); } }, 'PART'),
						h('button', { title: 'Edit the part’s patch (part 8: the rhythm set)', onclick: (e) => { e.stopPropagation(); partsOf(ctx, X).edit(p); } }, 'EDIT')));
			}))];
	},
	Parts: (ctx, X) => partList(ctx, 'PERFORMANCE', partsOf(ctx, X)),
	Tone: (ctx, X) => toneTable(ctx, partsOf(ctx, X)),
	MIDI: (ctx, X) => midiTable(ctx, partsOf(ctx, X)),
	Effects: (ctx, X) => effects(ctx, X.common, { perf: true, list: X.parts, label: (p) => `${p + 1} ${partName(ctx, p).name() || ''}`.slice(0, 20) }),
};

const RHYTHM_SUBS = ['Common', KEY + 'Key'];
const PERF_SUBS = ['Common', 'Parts', 'Tone', 'MIDI', 'Mixer', 'Effects'];
const partSubs = (ctx) => (ctx.state.part === ctx.map.rhythmPart ? RHYTHM_SUBS : Object.keys(PATCH_PAGES).filter((n) => n !== 'Effects'));

// the performance's parts as parts.js lays them out
function partsOf(ctx, X) {
	const S = ctx.store, st = ctx.state;
	const edit = (p) => {
		st.part = p;
		const want = PART + ((p === ctx.map.rhythmPart ? tabOf(ctx).rhythm : tabOf(ctx).patch) || 'Common');
		ctx.goto('PERFORMANCE', partSubs(ctx).map((s) => PART + s).includes(want) ? want : PART + (p === ctx.map.rhythmPart ? KEY + 'Key' : 'Common'));
	};
	const q = (n) => ctx.map.param(X.parts[0].id, n);
	return {
		S, parts: range(8), at: (p) => X.parts[p], C: ctx.channels, chan: (p) => ctx.partChannel(p),
		info: (p) => {
			const at = X.parts[p], nm = partName(ctx, p);
			return { n: String(p + 1), ch: `CH ${S.text(at, 'MIDI channel')}`, name: nm.name(), rhythm: nm.rhythm, used: !!S.get(at, 'MIDI receive switch'), bank: soundOf(ctx, p) };
		},
		watch: (p) => partName(ctx, p).at,
		pick: (p) => { st.part = p; soundBrowser(ctx, p); },
		edit, canEdit: () => true,
		set: { pos: '', name: S.name(X.common) },
		tops: [['Common', 'PERFORMANCE'], ['Parts', 'PARTS'], ['Tone', 'TONE'], ['MIDI', 'MIDI']],
		sound: (sub, crumbs, o) => (st.part === ctx.map.rhythmPart ? rhythmFrame(ctx, sub, PART, crumbs, o) : patchFrame(ctx, sub, PART, crumbs, o)),
		cols: (H) => [H.pick('MIDI channel', 'Ch', 60), H.sound, H.slider('Part level', 'Level', 120), H.slider('Part pan', 'Pan', 100),
			{ t: 'Chorus', w: 64, cls: 'tc', cell: (p) => toggle(S, X.parts[p.n], 'Chorus switch', { label: '' }) },
			{ t: 'Reverb', w: 64, cls: 'tc', cell: (p) => toggle(S, X.parts[p.n], 'Reverb switch', { label: '' }) },
			H.bend, H.meter, H.pick('Output select', 'Output', 88)],
		mute: (p) => ({ on: !S.get(X.parts[p], 'MIDI receive switch'), title: 'MIDI receive switch off',
			toggle: () => S.set(X.parts[p], 'MIDI receive switch', S.get(X.parts[p], 'MIDI receive switch') ? 0 : 1) }),
		body: (p) => {
			const { k, t, s } = kit(ctx, X.parts[p]);
			return {
				MIDI: () => [cell('Receive', t('MIDI receive switch', 'On'), s('MIDI channel', 'Channel', { w: 60 }), t('Receive program change', 'Program'),
					t('Receive volume', 'Volume'), t('Receive hold-1', 'Hold-1'))],
				TUNE: () => [cell('Tune', k('Part coarse tune', 'Coarse'), k('Part fine tune', 'Fine'))],
				OUTPUT: () => [cell('Output', s('Output select', 'Output', { w: 88 }), t('Chorus switch', 'Chorus'), t('Reverb switch', 'Reverb')),
					cell('Voices', knob(S, X.common, `Part ${p + 1} voice reserve`, { label: 'Reserve' }))],
			};
		},
		tone: [['Part coarse tune', 'Coarse'], ['Part fine tune', 'Fine']],
		midi: [['MIDI receive switch', 'Receive'], ['MIDI channel', 'Channel'], ['Receive program change', 'Program'], ['Receive volume', 'Volume'], ['Receive hold-1', 'Hold-1']]
			.filter(([n]) => ctx.map.has(X.parts[0].id, n)).map(([n, label]) => ({ q: q(n), label, at: (p) => X.parts[p] })),
	};
}

export const jv880PerfPage = {
	nav: null,
	first: 'Parts',
	navOf(ctx) {
		const st = ctx.state;
		if (st.part > 7)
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
		const names = range(8).filter((p) => p !== ctx.map.rhythmPart).map((p) => ({ at: partName(ctx, p).at, n: 12 }));
		if (sub.startsWith(PART))
			return [X.common, X.parts[ctx.state.part], ...names, ...(ctx.state.part === ctx.map.rhythmPart ? readsRhythm(ctx) : readsPatch(ctx))];
		return [X.common, ...X.parts, ...names, ...(sub === 'Effects' ? [ctx.sys] : [])];
	},
	title(ctx) { return ctx.store.name(perfAt(ctx).common); },
};

// ------------------------------------------------------------------ the rhythm set (part 8's)

const KEYS = [36, 96];
const keyAt = (ctx, n) => ctx.map.child(ctx.map.tempRhythm(ctx.map.rhythmPart), `Rhythm Note (Key # ${n})`);
const RTVF = { type: 'Filter mode', cutoff: 'Cutoff', resonance: 'Resonance' };

// the rhythm set in the frame, its keys named by their waves; a key is one page, as the JV-1080's
function rhythmFrame(ctx, sub, pre, crumbs, o) {
	if (ctx.state.key < KEYS[0] || ctx.state.key > KEYS[1])
		ctx.state.key = KEYS[0];
	return jvKeysFrame(ctx, sub, pre, crumbs, o, { name: partName(ctx, ctx.map.rhythmPart).name(), lo: KEYS[0], hi: KEYS[1], keyAt: (n) => keyAt(ctx, n) });
}

function buildRhythm(ctx, sub) {
	const S = ctx.store, st = ctx.state;
	if (st.key < KEYS[0] || st.key > KEYS[1])
		st.key = KEYS[0];
	if (sub !== KEY + 'Key')
		return [band('RHYTHM SET', cell('Part 8 of the performance; a rhythm set has no name', h('div', { class: 'hint' }, 'A key on the strip above opens its page.')),
			initCopy(ctx, 'RHYTHM SETS')),
			band('MASTER', cell('Edit key', kit(ctx, ctx.sys).a('Rhythm edit key', 'Chosen by')))];
	const K = keyAt(ctx, st.key), { k, a, t, s } = kit(ctx, K);
	const tvf = ctx.curves.gp ? filterPlot(S, K, RTVF, { rate: 32000, coefficients: () => gpFilter(ctx.curves.gp, S, K, RTVF) }) : null;
	return [
		band(`KEY ${noteName(st.key)}`, cell('Tone', t('Tone switch', 'On')), wave(ctx, K),
			cell('Play', k('Pitch bend range', 'Bend'), s('Mute group', 'Mute group', { w: 70 }), a('Envelope mode', 'Envelope'))),
		band('PITCH', cell('Tune', k('Coarse tune', 'Note'), k('Pitch fine', 'Fine'), k('Random pitch depth', 'Random')),
			cell('Envelope', k('P-ENV depth', 'Depth'), k('P-ENV velocity level sense', 'Velocity'), k('P-ENV velocity time sense', 'T1 vel')),
			cell(null, env(ctx, K, 'P-ENV', 4, { color: 'accent' }))),
		band('TVF', line(cell('Filter', a('Filter mode', 'Type'), k('Cutoff', 'Cutoff'), k('Resonance', 'Resonance'), a('Resonance mode', 'Res mode')),
			cell(null, tvf)),
		line(cell('Envelope', k('TVF-ENV depth', 'Depth'), k('TVF-ENV velocity level sense', 'Velocity'), k('TVF-ENV velocity time sense', 'T1 vel')),
			cell(null, env(ctx, K, 'TVF-ENV', 4)))),
		band('TVA', cell('Level', k('Level', 'Level'), k('TVA-ENV velocity level sense', 'Velocity'), k('TVA-ENV velocity time sense', 'T1 vel')),
			cell('Pan', k('Pan', 'Pan')),
			cell(null, env(ctx, K, 'TVA-ENV', 3, { color: 'green' }))),
		band('OUTPUT', cell('Output', s('Output select', 'Output'), k('Dry level', 'Level'), k('Chorus send level', 'Chorus'), k('Reverb send level', 'Reverb')))];
}

function readsRhythm(ctx) {
	const keys = [];
	for (let n = KEYS[0]; n <= KEYS[1]; n++)
		keys.push(keyAt(ctx, n));
	return [ctx.sys, perfAt(ctx).parts[ctx.map.rhythmPart], ...keys];
}

export const jv880RhythmPage = {
	nav: [['RHYTHM SET', RHYTHM_SUBS]],
	first: KEY + 'Key',
	frame(ctx, sub) {
		const F = rhythmFrame(ctx, sub, '', [], { pos: '' });
		return { ...F, tree: () => [{ d: 0, pos: '', name: F.crumbs[0].name, sel: F.crumbs.length === 1, open: true, go: () => ctx.goto('RHYTHM', 'Common') }, ...F.keys(1)] };
	},
	build(ctx) { return buildRhythm(ctx, ctx.state.sub.RHYTHM || KEY + 'Key'); },
	reads: readsRhythm,
	title(ctx) { return partName(ctx, ctx.map.rhythmPart).name(); },
};
