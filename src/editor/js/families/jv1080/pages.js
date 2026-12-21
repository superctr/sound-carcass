// The JV-1080's pages (the JV-2080's too), as soundpages.js lays them out: the XV pages' layout and controls over the
// JV's own parameters.  Its patch is four tones under one common block that also holds the EFX, chorus and reverb; a
// performance is sixteen parts, part 10 the rhythm set's.

import { filterGraph, filterPlot, nameField } from '../../ui.js';
import { curvePick } from '../../strips.js';
import { patchPage, perfPage, rhythmPage, patchIn, perfIn, partNameOf, openMixer } from '../../soundpages.js';
import { jvEffectsPage, jvEffectsViews } from './fx.js';
import { KEY_BLOCKS, TONE_BLOCKS, toneOf } from '../../tonekit.js';
import { jvTones } from './tone.js';

// the TVF's response as the XVs' graph draws it: the same cutoff scale and resonance table, at the JV-1080's 32 kHz;
// its velocity curves the XVs' seven, numbered from 1 with no FIXED before them
const TVF = { type: 'Filter type', cutoff: 'Cutoff frequency', resonance: 'Resonance', keyfollow: 'Cutoff keyfollow' };
const tvfGraph = (ctx, at, o = {}) => filterGraph(ctx.store, at, TVF, { rate: 32000, feedback: ctx.curves.resonance, ...o });
const curve = (ctx, at, name, label = 'Vel curve', o = {}) => curvePick(ctx.store, at, name, ctx.curves.velocity, { fixed: false, label, ...o });

// what a part plays as the library names it: the internal group's USER (ID 1) and PR-A to PR-D (IDs 3 to 6), a PCM
// card's, an expansion board's (its ID the board's number)
function soundOf(group, id, n) {
	const num = String(n + 1).padStart(3, '0');
	if (group === 0)
		return `${id === 1 ? 'USER' : id >= 3 && id <= 6 ? `PR-${'ABCD'[id - 3]}` : `INT ${id}`}:${num}`;
	return `${group === 1 ? 'CARD' : `EXP ${id}`}:${num}`;
}
const plays = (ctx, p) => { const S = ctx.store, at = ctx.partAt(p); return soundOf(S.get(at, 'Patch group'), S.get(at, 'Patch group ID'), S.get(at, 'Patch number')); };
const perfAt = (ctx) => perfIn(ctx, 16);
const bank = (ctx, p) => {
	const S = ctx.store, at = perfAt(ctx).parts[p];
	return `${p === ctx.map.rhythmPart ? 'RHY' : 'PAT'} ${soundOf(S.get(at, 'Patch group'), S.get(at, 'Patch group ID'), S.get(at, 'Patch number'))}`;
};

// The effects (fx.js): a performance's EFX is its own or a part's patch's (EFX source); its chorus and reverb are
// its own.  A JV-2080's performance has three EFX, A to C, each with its source, and a part's EFX select says which its
// EFX output goes to; its outputs are DIRECT 1 and 2.
// the performance's EFX: each its block's id in the graph and its source's parameter
const efxSlots = (ctx, X) => (X && ctx.map.has(X.common.id, 'EFX-B:Source')
	? [['efx', 'A', 'EFX:Source'], ['efxB', 'B', 'EFX-B:Source'], ['efxC', 'C', 'EFX-C:Source']] : [['efx', null, 'EFX:Source']]);
// the part (from 0) whose patch an EFX source names, or null for the performance's own: PERFORM, parts 1-9 and 11-16
// (part 10 plays the rhythm set)
const efxFrom = (src) => (src ? (src <= 9 ? src - 1 : src) : null);
// the page itself (fx.js), told what this file knows of the unit
const fxKnows = () => ({ patchAt: (ctx) => patchIn(ctx, ctx.map.tempPatch(ctx.part)), perfAt, partName: partNameOf, efxSlots, efxFrom, openMixer });
const effects = (mode) => ({ page: (ctx) => jvEffectsPage(ctx, mode, fxKnows()), views: (ctx) => jvEffectsViews(ctx, mode, fxKnows()) });

// PALETTE's tabs before it was the tone page's, and the block that holds each
const FROM_PALETTE = { Ranges: 'WG', 'WG \u00b7 Pitch': 'WG', TVF: 'TVF', TVA: 'TVA', LFO: 'LFO 1', 'Control Switch': 'WG', Controllers: 'CONTROL' };

const JV1080 = {
	tones: { blocks: TONE_BLOCKS, keyBlocks: KEY_BLOCKS, from: FROM_PALETTE },
	tone: jvTones,
	curve, filterOf: tvfGraph, keyFilterOf: (ctx, at, o = {}) => filterPlot(ctx.store, at, TVF, { rate: 32000, feedback: ctx.curves.resonance, ...o }),
	plays,
	// the system controls the patch's System control sources are, for CONTROL
	patch: { effects: effects('PATCH'), reads: (ctx, s) => (toneOf(s) ? [ctx.sys] : []) },
	perf: {
		parts: 16, bank,
		sections: (ctx, C, { V, A, T, G }) => [{ id: 'MASTER', title: 'MASTER', forms: [{ lines: [[G('Play', V(C, 'Default tempo', 'Tempo'), A(C, 'Clock source', 'Clock'), T(C, 'Key range switch', 'Key ranges'))]] }] }],
		splits: { names: { lower: 'Key range lower', upper: 'Key range upper' }, hint: 'The key ranges count while the performance’s key range switch (PERFORMANCE) is on.' },
		mixer: [{ pair: [['knob', 'Chorus send level', 'CHO'], ['knob', 'Reverb send level', 'REV']] }, { knob: ['Part pan', 'PAN'] }, { list: 'Output assign' }],
		cols: (H) => [H.pick('MIDI channel', 'Ch', 60), H.sound, H.slider('Part level', 'Level', 120), H.slider('Part pan', 'Pan', 100),
			H.slider('Chorus send level', 'Chorus', 70), H.slider('Reverb send level', 'Reverb', 70), H.keys, H.slider('Pitch coarse tune', 'Coarse', 76, 2),
			H.slider('Pitch fine tune', 'Fine', 76, 3), H.slider('Output level', 'Out level', 76, 4), H.bend, H.meter, H.pick('Output assign', 'Output', 88)],
		// an open row: its tune, where it goes and what it receives, as boxes
		body: (ctx, at, { K, T, L, G }) => [G('Tune', K(at, 'Pitch coarse tune', 'Coarse'), K(at, 'Pitch fine tune', 'Fine')),
			G('Output', L(at, 'Output assign', 'Output', 88), L(at, 'EFX select', 'EFX', 52), K(at, 'Output level', 'Level')),
			G('Receive', T(at, 'MIDI receive switch', 'On'), L(at, 'MIDI channel', 'Channel', 60), T(at, 'Receive program change', 'Program'), T(at, 'Receive volume', 'Volume'),
				T(at, 'Receive hold-1', 'Hold-1'))],
		tone: [['Pitch coarse tune', 'Coarse'], ['Pitch fine tune', 'Fine'], ['Output level', 'Out level']],
		midi: [['MIDI receive switch', 'Receive'], ['MIDI channel', 'Channel'], ['Receive program change', 'Program'], ['Receive volume', 'Volume'], ['Receive hold-1', 'Hold-1']],
		effects: effects('PERFORMANCE'),
		// the EFX parts' patches lend the performance
		reads: (ctx, X, sub) => (sub === 'Effects' ? [...new Set(efxSlots(ctx, X).map(([, , n]) => efxFrom(ctx.store.get(X.common, n))).filter((p) => p != null))]
			.map((p) => ctx.map.child(ctx.map.tempPatch(p), 'Patch Common')) : []),
	},
	rhythm: {
		keys: [35, 98], first: 36, tag: 'part 10 of the performance',
		own: (ctx, R, { G }) => [[G('Rhythm set', { node: nameField(ctx.store, R.common, 'Name'), cols: 3, h: 50 })]],
	},
};

export const jv1080PatchPage = patchPage(JV1080);
export const jv1080PerfPage = perfPage(JV1080);
export const jv1080RhythmPage = rhythmPage(JV1080);
