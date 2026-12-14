// The JV-880's pages: the JV-1080's layout and controls over the JV-880's own parameters.  Its patch is four tones
// under one common block that holds the reverb and chorus; each tone has a dry level and two sends, out to MAIN or
// SUB; its controllers are each tone's own, four destinations for each of modulation, aftertouch and expression.
// A performance is eight parts, part 8 the rhythm set's; its own reverb and chorus take the place of the patches',
// each part switching its sends to them on or off.  A rhythm set is a tone on each key from C2 to C7, without a name.

import { h, knob, select, nameField, cell, band, line, stack, lfoPlot, live, watchStore, rangeBar, toggle, waveSource, waveField, filterGraph, filterPlot } from './ui.js';
import { noteName } from './map.js';
import { soundPicker } from './soundbrowser.js';
import { soundHead, soundTools } from './head.js';
import { kit as tkit } from './tonekit.js';
import { range, levels } from './pages_xv.js';
import { jv880EffectsPage, jv880EffectsViews } from './fx_jv.js';
import { kit, env, jvKeysFrame, tonesOf, pics, tonePatchFrameOf, patchIn, rhythmIn, patchNames, rhythmNames, jvPaletteSub, jvViews, buildPatchOf, buildKeyOf, jvRhythmSet } from './pages_jv1080.js';
import { across, curvePick, mixerBox } from './strips.js';
import { PART, KEY, tabOf, openPart, partsFrame, partList, midiTable, muteSolo, toneTable, setTab, partBoxes, partsViews } from './parts.js';

const patchAt = (ctx) => patchIn(ctx, ctx.map.tempPatch(ctx.part));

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
const curve = (ctx, at, name, label = 'Vel curve', o = {}) => curvePick(ctx.store, at, name, ctx.curves.velocity, { fixed: false, label, ...o });

// the tones' velocity ranges: the values, and the range as a bar to drag
function ranges(ctx, P) {
	const S = ctx.store;
	return tonesOf(ctx, P, [
		['Velocity', null, ({ n }) => [[n('Velocity range lower', 'Lower', { w: 44 })], [n('Velocity range upper', 'Upper', { w: 44 })]]],
		['Velocity range', null, (K, at) => [[rangeBar(S, at, { lower: 'Velocity range lower', upper: 'Velocity range upper' }, { color: 'green88' }), 4]]],
	]);
}

// the effects (fx_jv.js): a patch's tones or a performance's parts, through its chorus and reverb
const patchFx = (P) => ({ list: P.tones, label: (t) => `Tone ${t + 1}` });
const perfFx = (ctx, X) => ({ perf: true, list: X.parts, label: (p) => partName(ctx, p).name() || '',
	open: (p) => { if (p != null) ctx.state.part = ctx.state.revealPart = p; ctx.goto('PERFORMANCE', 'Mixer'); } });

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
	Effects: (ctx, P) => jv880EffectsPage(ctx, P.common, patchFx(P)),
};

function buildPatch(ctx, sub, pre = '') {
	return buildPatchOf(ctx, sub, pre, JV880);
}

// the system for the effects
const readsPatch = (ctx) => { const P = patchAt(ctx); return [P.common, ...P.tones, ...(/Effects$/.test(ctx.state.sub[ctx.state.mode] || '') ? [ctx.sys] : [])]; };

// what the tone pages (tone_jv.js) take of this file: its pages, the filters' graphs, what a part plays
const JV880 = { pages: PATCH_PAGES, patchAt, keyPage: (ctx, K) => keyPage(ctx, K), curve, filterOf: tvfGraph,
	keyFilterOf: (ctx, at, o = {}) => (ctx.curves.gp ? filterPlot(ctx.store, at, RTVF, { rate: 32000, coefficients: () => gpFilter(ctx.curves.gp, ctx.store, at, RTVF), ...o }) : null),
	plays: (ctx, p) => soundOf(ctx, p) };
const patchFrame = tonePatchFrameOf(JV880);

export const jv880PatchPage = {
	get nav() { return null; },
	navOf(ctx) { return [['PATCH', patchNames(ctx, PATCH_PAGES)]]; },
	mapSub: jvPaletteSub,
	over: () => [['Effects', 'EFFECTS']],
	frame(ctx, sub) {
		const F = patchFrame(ctx, sub, '', [], { part: ctx.part, pos: '' });
		return { ...F, tree: () => [{ d: 0, pos: '', name: F.crumbs[0].name, sel: true }] };
	},
	build(ctx) { return buildPatch(ctx, ctx.state.sub.PATCH || 'Common'); },
	reads: readsPatch,
	views: (ctx) => (ctx.state.sub.PATCH === 'Effects' ? jv880EffectsViews(ctx, patchAt(ctx).common, patchFx(patchAt(ctx))) : jvViews(ctx)),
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
	// the name and the voices kept for each part, out of the unit's 28, over the parts' rows
	Common: (ctx, X) => {
		const S = ctx.store, C = X.common;
		return setTab(ctx, 'PERFORMANCE', partsOf(ctx, X), { key: `perfown:${ctx.machine.id}`, shown: S.name(C), title: 'PERFORMANCE',
			name: { node: nameField(S, C, 'Name'), cols: 3, h: 50 }, tools: soundTools(ctx, 'PERFORMANCES'),
			reserve: { S, at: C, names: range(8).map((p) => `Part ${p + 1} voice reserve`), of: 28 } });
	},
	Mixer: (ctx, X) => {
		const S = ctx.store, st = ctx.state;
		return [mixerBox(range(8).map((p) => {
				const at = X.parts[p], nm = partName(ctx, p);
				const name = live([watchStore(S, nm.at), watchStore(S, at, (q) => !q || q.name === 'Patch number')], () => h('div', { class: 'pname', title: 'Click to choose what the part plays',
					onclick: (e) => { e.stopPropagation(); st.part = p; soundPicker(ctx, p); } }, h('small', { class: nm.rhythm ? 'rhy' : '' }, soundOf(ctx, p)), nm.name() || '—'));
				const on = S.get(at, 'MIDI receive switch');
				return h('div', { class: 'strip' + (st.part === p ? ' sel' : ''), reveal: st.revealPart === p ? 'x' : false,
					onclick: () => { st.revealPart = null; if (st.part !== p) { st.part = p; ctx.render(); } } },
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
	Effects: (ctx, X) => jv880EffectsPage(ctx, X.common, perfFx(ctx, X)),
};

const PERF_SUBS = ['Common', 'Parts', 'Tone', 'MIDI', 'Mixer', 'Effects'];
const partSubs = (ctx) => (ctx.state.part === ctx.map.rhythmPart ? rhythmNames(ctx) : patchNames(ctx, PATCH_PAGES).filter((n) => n !== 'Effects'));

// the performance's parts as parts.js lays them out
function partsOf(ctx, X) {
	const S = ctx.store, st = ctx.state;
	const edit = (p) => {
		st.part = p;
		const want = PART + ((p === ctx.map.rhythmPart ? tabOf(ctx).rhythm : tabOf(ctx).patch) || 'Common');
		ctx.goto('PERFORMANCE', partSubs(ctx).map((s) => PART + s).includes(want) ? want : PART + (p === ctx.map.rhythmPart ? rhythmNames(ctx)[1] : 'Common'));
	};
	const q = (n) => ctx.map.param(X.parts[0].id, n);
	return {
		S, parts: range(8), at: (p) => X.parts[p], C: ctx.channels, chan: (p) => ctx.partChannel(p),
		info: (p) => {
			const at = X.parts[p], nm = partName(ctx, p);
			return { n: String(p + 1), ch: `CH ${S.text(at, 'MIDI channel')}`, name: nm.name(), rhythm: nm.rhythm, used: !!S.get(at, 'MIDI receive switch'), bank: soundOf(ctx, p) };
		},
		watch: (p) => partName(ctx, p).at,
		pick: (p) => { st.part = p; soundPicker(ctx, p); },
		edit, canEdit: () => true,
		set: { pos: '', name: S.name(X.common) },
		tops: [['Common', 'PERFORMANCE'], ['Parts', 'PARTS'], ['Tone', 'TONE'], ['MIDI', 'MIDI']], listTab: 'Common',
		sound: (sub, crumbs, o) => (st.part === ctx.map.rhythmPart ? rhythmFrame(ctx, sub, PART, crumbs, o) : patchFrame(ctx, sub, PART, crumbs, o)),
		cols: (H) => [H.pick('MIDI channel', 'Ch', 60), H.sound, H.slider('Part level', 'Level', 120), H.slider('Part pan', 'Pan', 100),
			{ t: 'Chorus', w: 64, cls: 'tc', cell: (p) => toggle(S, X.parts[p.n], 'Chorus switch', { label: '' }) },
			{ t: 'Reverb', w: 64, cls: 'tc', cell: (p) => toggle(S, X.parts[p.n], 'Reverb switch', { label: '' }) },
			H.slider('Part coarse tune', 'Coarse', 76, 2), H.slider('Part fine tune', 'Fine', 76, 3), H.bend, H.meter, H.pick('Output select', 'Output', 88)],
		mute: (p) => ({ on: !S.get(X.parts[p], 'MIDI receive switch'), title: 'MIDI receive switch off',
			toggle: () => S.set(X.parts[p], 'MIDI receive switch', S.get(X.parts[p], 'MIDI receive switch') ? 0 : 1) }),
		// an open row: its tune, where it goes and what it receives, as boxes
		body: (p) => {
			const at = X.parts[p], { K, T, L, G } = tkit(ctx);
			return { PART: () => [partBoxes(ctx, 'PERFORMANCE', G('Tune', K(at, 'Part coarse tune', 'Coarse'), K(at, 'Part fine tune', 'Fine')),
				G('Output', L(at, 'Output select', 'Output', 88), T(at, 'Chorus switch', 'Chorus'), T(at, 'Reverb switch', 'Reverb')),
				G('Receive', T(at, 'MIDI receive switch', 'On'), L(at, 'MIDI channel', 'Channel', 60), T(at, 'Receive program change', 'Program'), T(at, 'Receive volume', 'Volume'),
					T(at, 'Receive hold-1', 'Hold-1')))] };
		},
		tone: [['Part coarse tune', 'Coarse'], ['Part fine tune', 'Fine']],
		midi: [['MIDI receive switch', 'Receive'], ['MIDI channel', 'Channel'], ['Receive program change', 'Program'], ['Receive volume', 'Volume'], ['Receive hold-1', 'Hold-1']]
			.filter(([n]) => ctx.map.has(X.parts[0].id, n)).map(([n, label]) => ({ q: q(n), label, at: (p) => X.parts[p] })),
	};
}

export const jv880PerfPage = {
	nav: null,
	first: 'Common',
	navOf(ctx) {
		const st = ctx.state;
		if (st.part > 7)
			st.part = 0;
		return [['PERFORMANCE', PERF_SUBS], ['PART', partSubs(ctx).map((s) => PART + s)]];
	},
	over: () => [['Mixer', 'MIXER'], ['Effects', 'EFFECTS']],
	frame(ctx, sub) { return partsFrame(ctx, 'PERFORMANCE', sub, partsOf(ctx, perfAt(ctx))); },
	build(ctx) {
		const sub = ctx.state.sub.PERFORMANCE || 'Common';
		if (sub.startsWith(PART))
			return ctx.state.part === ctx.map.rhythmPart ? buildRhythm(ctx, sub.slice(PART.length), PART) : buildPatch(ctx, sub.slice(PART.length), PART);
		return (PERF_PAGES[sub] || PERF_PAGES.Common)(ctx, perfAt(ctx));
	},
	reads(ctx) {
		const X = perfAt(ctx);
		const sub = ctx.state.sub.PERFORMANCE || 'Common';
		const names = range(8).filter((p) => p !== ctx.map.rhythmPart).map((p) => ({ at: partName(ctx, p).at, n: 12 }));
		if (sub.startsWith(PART))
			return [X.common, X.parts[ctx.state.part], ...names, ...(ctx.state.part === ctx.map.rhythmPart ? readsRhythm(ctx) : readsPatch(ctx))];
		return [X.common, ...X.parts, ...names, ...(sub === 'Effects' ? [ctx.sys] : [])];
	},
	views: (ctx) => (ctx.state.sub.PERFORMANCE === 'Parts' ? partsViews(ctx, 'PERFORMANCE', partsOf(ctx, perfAt(ctx))) : ctx.state.sub.PERFORMANCE === 'Effects' ? jv880EffectsViews(ctx, perfAt(ctx).common, perfFx(ctx, perfAt(ctx))) : jvViews(ctx)),
	mapSub: jvPaletteSub,
	// (on a part's pages the part's sound)
	title(ctx) { return ctx.part != null ? partName(ctx, ctx.part).name() : ctx.store.name(perfAt(ctx).common); },
};

// ------------------------------------------------------------------ the rhythm set (part 8's)

const KEYS = [36, 96];
const keyAt = (ctx, n) => ctx.map.child(ctx.map.tempRhythm(ctx.map.rhythmPart), `Rhythm Note (Key # ${n})`);
const RTVF = { type: 'Filter mode', cutoff: 'Cutoff', resonance: 'Resonance' };

// the rhythm set in the frame, its keys named by their waves; a key is one page, as the JV-1080's
function rhythmFrame(ctx, sub, pre, crumbs, o) {
	if (ctx.state.key < KEYS[0] || ctx.state.key > KEYS[1])
		ctx.state.key = KEYS[0];
	return jvKeysFrame(ctx, sub, pre, crumbs, o, { name: partName(ctx, ctx.map.rhythmPart).name(), lo: KEYS[0], hi: KEYS[1], keyAt: (n) => keyAt(ctx, n),
		set: rhythmIn(ctx, ctx.map.tempRhythm(ctx.map.rhythmPart)) }, JV880);
}

function buildRhythm(ctx, sub, pre = '') {
	const st = ctx.state;
	if (st.key < KEYS[0] || st.key > KEYS[1])
		st.key = KEYS[0];
	if (!sub.startsWith(KEY)) {
		const { G, A } = tkit(ctx);
		return [jvRhythmSet(ctx, ctx.map.tempRhythm(ctx.map.rhythmPart), [G('Edit key', A(ctx.sys, 'Rhythm edit key', 'Chosen by'))], [], 'part 8 of the performance')];
	}
	return buildKeyOf(ctx, sub, pre, JV880, rhythmIn(ctx, ctx.map.tempRhythm(ctx.map.rhythmPart)), keyAt(ctx, st.key));
}

// a rhythm key as one page (PALETTE)
function keyPage(ctx, K) {
	const S = ctx.store, st = ctx.state, { k, a, t, s } = kit(ctx, K);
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
	get nav() { return null; },
	navOf(ctx) { return [['RHYTHM SET', rhythmNames(ctx)]]; },
	first: (ctx) => rhythmNames(ctx)[1],
	mapSub: jvPaletteSub,
	views: jvViews,
	frame(ctx, sub) {
		const F = rhythmFrame(ctx, sub, '', [], { pos: '' });
		return { ...F, tree: () => [{ d: 0, pos: '', name: F.crumbs[0].name, sel: F.crumbs.length === 1, open: true, go: () => ctx.goto('RHYTHM', 'Common') }, ...F.keys(1)] };
	},
	build(ctx) { return buildRhythm(ctx, ctx.state.sub.RHYTHM || KEY + 'Key'); },
	reads: readsRhythm,
	title(ctx) { return partName(ctx, ctx.map.rhythmPart).name(); },
};
