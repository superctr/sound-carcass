// The JV-880's pages, as soundpages.js lays them out.  Its patch is four tones under one common block that holds the
// reverb and chorus; each tone has a dry level and two sends, out to MAIN or SUB; its controllers are each tone's own,
// four destinations for each of modulation, aftertouch and expression.  A performance is eight parts, part 8 the
// rhythm set's; its own reverb and chorus take the place of the patches', each part switching its sends to them on or
// off.  A rhythm set is a tone on each key from C2 to C7, without a name.

import { toggle, filterGraph, filterPlot } from '../../ui.js';
import { curvePick } from '../../strips.js';
import { patchPage, perfPage, rhythmPage, perfIn, openMixer } from '../../soundpages.js';
import { jv880EffectsPage, jv880EffectsViews } from './fx.js';
import { KEY_BLOCKS, TONE_BLOCKS } from '../../tonekit.js';
import { jv880Tones } from './tone.js';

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
const RTVF = { type: 'Filter mode', cutoff: 'Cutoff', resonance: 'Resonance' };
const tvfGraph = (ctx, at, o = {}) => (ctx.curves.gp ? filterGraph(ctx.store, at, TVF, { rate: 32000, coefficients: () => gpFilter(ctx.curves.gp, ctx.store, at), ...o }) : null);
const keyGraph = (ctx, at, o = {}) => (ctx.curves.gp ? filterPlot(ctx.store, at, RTVF, { rate: 32000, coefficients: () => gpFilter(ctx.curves.gp, ctx.store, at, RTVF), ...o }) : null);
const curve = (ctx, at, name, label = 'Vel curve', o = {}) => curvePick(ctx.store, at, name, ctx.curves.velocity, { fixed: false, label, ...o });

const perfAt = (ctx) => perfIn(ctx, 8);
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
		return { at: perfAt(ctx).parts[p], rhythm: true, named: false, name: () => `${BANKS[ctx.store.get(perfAt(ctx).parts[p], 'Patch number') >> 6]} rhythm set` };
	const at = ctx.map.child(ctx.map.tempPatch(p), 'Patch Common');
	return { at, rhythm: false, name: () => ctx.store.name(at) };
}

// the effects (fx.js): a patch's tones or a performance's parts, through its chorus and reverb
const patchFx = (P) => ({ list: P.tones, label: (t) => `Tone ${t + 1}` });
const perfFx = (ctx, X) => ({ perf: true, list: X.parts, label: (p) => partName(ctx, p).name() || '', open: (p) => openMixer(ctx, p) });
// the system for the effects
const sysOnEffects = (ctx, s) => (/Effects$/.test(s) ? [ctx.sys] : []);

// PALETTE's tabs before it was the tone page's, and the block that holds each
const FROM_PALETTE = { Ranges: 'WG', 'WG \u00b7 Pitch': 'WG', TVF: 'TVF', TVA: 'TVA', LFO: 'LFO 1', 'Control Switch': 'WG', Controllers: 'CONTROL' };

const JV880 = {
	tones: { blocks: TONE_BLOCKS, keyBlocks: KEY_BLOCKS, from: FROM_PALETTE },
	tone: jv880Tones,
	curve, filterOf: tvfGraph, keyFilterOf: keyGraph,
	plays: soundOf,
	patch: { effects: { page: (ctx, P) => jv880EffectsPage(ctx, P.common, patchFx(P)), views: (ctx, P) => jv880EffectsViews(ctx, P.common, patchFx(P)) }, reads: sysOnEffects },
	perf: {
		// the voices kept for each part, out of the unit's 28
		parts: 8, voices: 28, bank: soundOf, partName, plays: /^Patch number$/,
		mixer: [{ pair: [['toggle', 'Chorus switch', 'CHO'], ['toggle', 'Reverb switch', 'REV']] }, { knob: ['Part pan', 'PAN'] }, { list: 'Output select' }],
		cols: (H, S, X) => [H.pick('MIDI channel', 'Ch', 60), H.sound, H.slider('Part level', 'Level', 120), H.slider('Part pan', 'Pan', 100),
			{ t: 'Chorus', w: 64, cls: 'tc', cell: (p) => toggle(S, X.parts[p.n], 'Chorus switch', { label: '' }) },
			{ t: 'Reverb', w: 64, cls: 'tc', cell: (p) => toggle(S, X.parts[p.n], 'Reverb switch', { label: '' }) },
			H.slider('Part coarse tune', 'Coarse', 76, 2), H.slider('Part fine tune', 'Fine', 76, 3), H.bend, H.meter, H.pick('Output select', 'Output', 88)],
		// an open row: its tune, where it goes and what it receives, as boxes
		body: (ctx, at, { K, T, L, G }) => [G('Tune', K(at, 'Part coarse tune', 'Coarse'), K(at, 'Part fine tune', 'Fine')),
			G('Output', L(at, 'Output select', 'Output', 88), T(at, 'Chorus switch', 'Chorus'), T(at, 'Reverb switch', 'Reverb')),
			G('Receive', T(at, 'MIDI receive switch', 'On'), L(at, 'MIDI channel', 'Channel', 60), T(at, 'Receive program change', 'Program'), T(at, 'Receive volume', 'Volume'),
				T(at, 'Receive hold-1', 'Hold-1'))],
		tone: [['Part coarse tune', 'Coarse'], ['Part fine tune', 'Fine']],
		midi: [['MIDI receive switch', 'Receive'], ['MIDI channel', 'Channel'], ['Receive program change', 'Program'], ['Receive volume', 'Volume'], ['Receive hold-1', 'Hold-1']],
		effects: { page: (ctx, X) => jv880EffectsPage(ctx, X.common, perfFx(ctx, X)), views: (ctx, X) => jv880EffectsViews(ctx, X.common, perfFx(ctx, X)) },
		reads: (ctx, X, sub) => sysOnEffects(ctx, sub),
	},
	rhythm: {
		keys: [36, 96], tag: 'part 8 of the performance',
		name: (ctx) => partName(ctx, ctx.map.rhythmPart).name(),
		own: (ctx, R, { G, A }) => [[G('Edit key', A(ctx.sys, 'Rhythm edit key', 'Chosen by'))]],
		// the key edited is the system's; the part's patch number chooses the set (the part is read as the one the
		// keyboard plays, unit.js, and on a tab of parts as the part)
		reads: (ctx, keys) => [ctx.sys, ...keys],
	},
};

export const jv880PatchPage = patchPage(JV880);
export const jv880PerfPage = perfPage(JV880);
export const jv880RhythmPage = rhythmPage(JV880);
