// The JV-1080's pages: the XV pages' layout and controls over the JV's own parameters, each named and given the
// control the XV's like it has (a knob for an amount, its list's steps among them).  Its patch is four tones under
// one common block that also holds the EFX, chorus and reverb; a performance's rhythm set is part 10's.

import { h, num, select, toggle, knob, auto, nameField, filterGraph, filterPlot, live, watchStore } from './ui.js';
import { soundPicker } from './soundbrowser.js';
import { soundTools } from './head.js';
import { range, levels } from './pages_xv.js';
import { curvePick, mixerBox } from './strips.js';
import { PART, KEY, tabOf, openPart, partsFrame, partList, midiTable, splitsTable, keysFrame, muteSolo, toneTable, setTab, partBoxes, partsViews } from './parts.js';
import { jvEffectsPage, jvEffectsViews } from './fx_jv.js';
import { toneSub, toneOf, blockCrumb, KEY_BLOCKS, TONE_BLOCKS, copyLeads, fewOwn, kit as tkit } from './tonekit.js';
import { jvTone, jvPalette, jvPatch, jvToneChips, jvKey, jvKeyOwn, jvKeyChips, jvKeyTakers } from './tone_jv.js';

// the TVF's response as the XVs' graph draws it: the same cutoff scale and resonance table, at the JV-1080's 32 kHz;
// its velocity curves the XVs' seven, numbered from 1 with no FIXED before them
const TVF = { type: 'Filter type', cutoff: 'Cutoff frequency', resonance: 'Resonance', keyfollow: 'Cutoff keyfollow' };
const tvfGraph = (ctx, at, o = {}) => filterGraph(ctx.store, at, TVF, { rate: 32000, feedback: ctx.curves.resonance, ...o });
export const curve = (ctx, at, name, label = 'Vel curve', o = {}) => curvePick(ctx.store, at, name, ctx.curves.velocity, { fixed: false, label, ...o });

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

const patchAt = (ctx) => patchIn(ctx, ctx.map.tempPatch(ctx.part));
// a JV's patch's leaves in an area that holds one (an edit buffer, a USER slot), a rhythm set's
export const patchIn = (ctx, at) => ({ at, common: ctx.map.child(at, 'Patch Common'), tones: range(4).map((t) => ctx.map.child(at, `Patch Tone (Tone ${t + 1})`)) });
export const rhythmIn = (ctx, at) => ({ at, common: ctx.map.block(at.id).entries.some((e) => e.name === 'Rhythm Common') ? ctx.map.child(at, 'Rhythm Common') : null,
	key: (n) => ctx.map.child(at, `Rhythm Note (Key # ${n})`) });

// The effects (fx_jv.js): a performance's EFX is its own or a part's patch's (EFX source); its chorus and reverb are
// its own.  A JV-2080's performance has three EFX, A to C, each with its source, and a part's EFX select says which its
// EFX output goes to; its outputs are DIRECT 1 and 2.
// the performance's EFX: each its block's id in the graph and its source's parameter
const efxSlots = (ctx, X) => (X && ctx.map.has(X.common.id, 'EFX-B:Source')
	? [['efx', 'A', 'EFX:Source'], ['efxB', 'B', 'EFX-B:Source'], ['efxC', 'C', 'EFX-C:Source']] : [['efx', null, 'EFX:Source']]);
// the part (from 0) whose patch an EFX source names, or null for the performance's own: PERFORM, parts 1-9 and 11-16
// (part 10 plays the rhythm set)
const efxFrom = (src) => (src ? (src <= 9 ? src - 1 : src) : null);
// the page itself (fx_jv.js), told what this file knows of the unit
// MIXER, part p chosen (none: the one chosen stays)
const openMixer = (ctx, p) => { if (p != null) ctx.state.part = ctx.state.revealPart = p; ctx.goto('PERFORMANCE', 'Mixer'); };
const fxKnows = () => ({ patchAt, perfAt, partName, efxSlots, efxFrom, openMixer });
const effectsOf = (ctx, mode) => jvEffectsPage(ctx, mode, fxKnows());
// EFFECTS with each of its blocks chosen, for the page tours
const effectsViews = (ctx, mode) => jvEffectsViews(ctx, mode, fxKnows());
// the patch's pages besides the tone page's: its effects
const PATCH_PAGES = {
	Effects: (ctx) => effectsOf(ctx, 'PATCH'),
};

// the patch's pages (its own page, a tone's at the block shown, on the tone page or PALETTE; its effects) built, the
// patch's or a part's (pre its sub-pages' lead)
function buildPatch(ctx, sub, pre = '') {
	return buildPatchOf(ctx, sub, pre, JV);
}

// the system controls the patch's System control sources are, for CONTROL
const readsPatch = (ctx) => {
	const P = patchAt(ctx), s = (ctx.state.sub[ctx.state.mode] || '').replace(PART, '');
	return [P.common, ...P.tones, ...(toneOf(s) ? [ctx.sys] : [])];
};

// ------------------------------------------------------------------ the tone page (tone_jv.js), the JV-880's too

// whether a patch's tones are shown all at once, a tone a column (PALETTE), or one at a time (the tone page)
export const palette = (ctx) => !!ctx.state.palette;
const subNow = (ctx) => (ctx.state.sub[ctx.state.mode] || '').replace(PART, '');
// the block the tone pages are on: the one shown, else the one last shown; a rhythm key's likewise
const blockNow = (ctx) => { const T = toneOf(subNow(ctx)); return T ? T.block : ctx.state.toneBlock || 'WG'; };
const keyBlockNow = (ctx, W) => { const k = subNow(ctx).startsWith(KEY) ? subNow(ctx).slice(KEY.length) : null; return W.keyBlocks.includes(k) ? k : ctx.state.keyBlock || 'WG'; };
// a patch's sub-pages: its own page, a tone's at the block shown, its effects
export const patchNames = (ctx) => ['Common', ...[0, 1, 2, 3].map((t) => toneSub(t, blockNow(ctx))), 'Effects'];
// a rhythm set's: its own page, a key's (the key at the block shown, then the key's own page); W the machine's tone
// pages' blocks (JV_TONES)
export const rhythmNames = (ctx, W = JV_TONES) => ['Common', KEY + keyBlockNow(ctx, W), KEY + 'Key'];

// the banks before COPY FROM…'s own: the performance's other parts that play the kind (a JV's rhythm part alone a
// rhythm set), each by what it plays (M.plays), and the patch mode's own patch
function jvParts(ctx, kind, M) {
	return copyLeads(ctx, kind, (p) => M.plays(ctx, p), { parts: () => range(ctx.map.parts).filter((p) => (p === ctx.map.rhythmPart) === (kind === 'RHYTHM SETS')) });
}
// what the tone pages (tone_jv.js) are told: pre the sub-pages' lead ('Part › ' on a performance's part); M the
// machine's pages' own (curve, filterOf and keyFilterOf the filters' graphs of a tone and of a rhythm key, plays)
export const jvKnows = (ctx, pre, M, key = false) => ({ curve: M.curve, filterOf: key ? M.keyFilterOf : M.filterOf, waveName,
	patchIn: (at) => patchIn(ctx, at), rhythmIn: (at) => rhythmIn(ctx, at), parts: (kind) => (M.parts ? M.parts(ctx, kind) : jvParts(ctx, kind, M)),
	go: (t, block) => ctx.goto(ctx.state.mode, pre + toneSub(t, block || blockNow(ctx))), goCommon: () => ctx.goto(ctx.state.mode, pre + 'Common'),
	goKey: (block) => ctx.goto(ctx.state.mode, pre + KEY + block) });

// PALETTE thrown: a patch's place is the same on either kind of page (a tone and its block), a rhythm key's pages the
// tone page's either way.  A machine's tone pages (W): blocks a tone's, keyBlocks a rhythm key's, from the tabs PALETTE
// had before and the block that holds each, for a place kept from them
const FROM_PALETTE = { Ranges: 'WG', 'WG \u00b7 Pitch': 'WG', TVF: 'TVF', TVA: 'TVA', LFO: 'LFO 1', 'Control Switch': 'WG', Controllers: 'CONTROL' };
const JV_TONES = { blocks: TONE_BLOCKS, keyBlocks: KEY_BLOCKS, from: FROM_PALETTE };
// a sub-page (a part's led by PART) as either kind of page has it; the pages' mapSub, for a place in the history
export const jvPaletteSubOf = (W) => (ctx, sub) => {
	const pre = sub.startsWith(PART) ? PART : '', s = sub.slice(pre.length);
	return pre + (W.from[s] ? toneSub(ctx.state.toneSel || 0, W.from[s]) : s);
};
export const jvPaletteSub = jvPaletteSubOf(JV_TONES);
const togglePalette = (ctx, sub, W = JV_TONES) => {
	ctx.state.palette = !ctx.state.palette;
	ctx.goto(ctx.state.mode, jvPaletteSubOf(W)(ctx, sub), 'replace');
};
// the tone page's blocks as its views, on the first tone's page; a rhythm key's on its page (the tours')
const jvViewsOf = (W) => (ctx) => {
	const tab = ctx.state.mode, s = ctx.state.sub[tab] || '', pre = s.startsWith(PART) ? PART : '', T = toneOf(s.slice(pre.length));
	if (T)
		return T.t ? [] : W.blocks.filter((b) => b !== T.block).map((b) => ({ name: b, show: () => ctx.goto(tab, pre + toneSub(0, b)) }));
	const k = s.slice(pre.length).startsWith(KEY) ? s.slice(pre.length + KEY.length) : null;
	return W.keyBlocks.includes(k) ? W.keyBlocks.filter((b) => b !== k).map((b) => ({ name: b, show: () => ctx.goto(tab, pre + KEY + b) })) : [];
};
export const jvViews = jvViewsOf(JV_TONES);

// a JV patch's page built: a tone's (on the tone page, or PALETTE: every tone a column), the patch's own, its effects
// of M.pages.  A machine with tone pages of its own gives them in M: tone, palette, patch, chips, key, keyOwn,
// keyChips, keyTakers as tone_jv.js's, toneName(t) a tone's name, W its blocks (JV_TONES')
export function buildPatchOf(ctx, sub, pre, M) {
	const P = M.patchAt(ctx), T = toneOf(sub);
	if (T) {
		ctx.state.toneBlock = T.block;
		ctx.state.toneSel = T.t;
		if (!palette(ctx))
			return [(M.tone || jvTone)(ctx, P, T.t, T.block, jvKnows(ctx, pre, M))];
		return (M.palette || jvPalette)(ctx, P, T.t, T.block, jvKnows(ctx, pre, M));
	}
	if (sub !== 'Effects')
		return [(M.patch || jvPatch)(ctx, P, jvKnows(ctx, pre, M))];
	return M.pages.Effects(ctx, P);
}

// a JV patch's frame: its crumb after `crumbs` (and the tone's on a tone's page), its tabs led by `pre` (a part's
// 'Part › '); row 2 is the patch's chip and its tones' (PALETTE's tiles in their place on a tone's page), and the
// patch's own page alone has a tab
export const tonePatchFrameOf = (M) => (ctx, sub, pre, crumbs, o) => {
	const s = sub.slice(pre.length), T = toneOf(s), P = patchIn(ctx, ctx.map.tempPatch(o.part));
	tabOf(ctx).patch = s;
	const name = M.toneName || ((i) => `Tone ${i + 1}`);
	const tone = T ? { name: name(T.t), sub, list: () => [0, 1, 2, 3].map((i) => ({ pos: '', name: name(i), sel: i === T.t, go: () => ctx.goto(ctx.state.mode, pre + toneSub(i, T.block)) })) } : null;
	return { crumbs: [...crumbs, { pos: o.pos, name: ctx.store.name(P.common), sub: pre + 'Common', list: o.list }, tone,
		T ? blockCrumb(T.block, (M.W || JV_TONES).blocks, sub, (b) => ctx.goto(ctx.state.mode, pre + toneSub(T.t, b))) : null].filter(Boolean),
		strip: T && palette(ctx) ? null : (M.chips || jvToneChips)(ctx, P, T ? T.t : null, jvKnows(ctx, pre, M)),
		tabs: T ? null : [[pre + 'Common', 'PATCH']],
		switches: [{ label: 'PALETTE', on: palette(ctx), title: 'Every tone at once, a tone a column', run: () => togglePalette(ctx, sub, M.W) }] };
};

// what the tone pages take of this file: the JV-1080's and JV-2080's pages, graphs and parts
const JV = { pages: PATCH_PAGES, patchAt, curve, filterOf: tvfGraph, keyFilterOf: (ctx, at, o = {}) => filterPlot(ctx.store, at, TVF, { rate: 32000, feedback: ctx.curves.resonance, ...o }),
	plays: (ctx, p) => { const S = ctx.store, at = ctx.partAt(p); return soundOf(S.get(at, 'Patch group'), S.get(at, 'Patch group ID'), S.get(at, 'Patch number')); } };
const patchFrame = tonePatchFrameOf(JV);

export const jv1080PatchPage = {
	get nav() { return null; },
	navOf(ctx) { return [['PATCH', patchNames(ctx)]]; },
	mapSub: jvPaletteSub,
	over: () => [['Effects', 'EFFECTS']],
	frame(ctx, sub) {
		const F = patchFrame(ctx, sub, '', [], { part: ctx.part, pos: '' });
		return { ...F, tree: () => [{ d: 0, pos: '', name: F.crumbs[0].name, sel: true }] };
	},
	build(ctx) { return buildPatch(ctx, ctx.state.sub.PATCH || 'Common'); },
	reads: readsPatch,
	views: (ctx) => (ctx.state.sub.PATCH === 'Effects' ? effectsViews(ctx, 'PATCH') : jvViews(ctx)),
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
	// the performance's own values as sections in a row, over its parts' rows
	Common: (ctx, X) => {
		const S = ctx.store, C = X.common, { V, A, T, G } = tkit(ctx);
		const master = { id: 'MASTER', title: 'MASTER', forms: [{ lines: [[G('Play', V(C, 'Default tempo', 'Tempo'), A(C, 'Clock source', 'Clock'), T(C, 'Key range switch', 'Key ranges'))]] }] };
		return setTab(ctx, 'PERFORMANCE', partsOf(ctx, X), { key: `perfown:${ctx.machine.id}`, shown: S.name(C), title: 'PERFORMANCE',
			name: { node: nameField(S, C, 'Name'), cols: 3, h: 50 }, tools: soundTools(ctx, 'PERFORMANCES'), sections: [master],
			reserve: { S, at: C, names: range(16).map((p) => `Part ${p + 1} voice reserve`) } });
	},
	Mixer: (ctx, X) => {
		const S = ctx.store, st = ctx.state;
		return [mixerBox(range(16).map((p) => {
			const at = X.parts[p], nm = partName(ctx, p);
			const sel = `${p === ctx.map.rhythmPart ? 'RHY' : 'PAT'} ${soundOf(S.get(at, 'Patch group'), S.get(at, 'Patch group ID'), S.get(at, 'Patch number'))}`;
			const name = live(watchStore(S, nm.at), () => h('div', { class: 'pname', title: 'Click to choose what the part plays',
				onclick: (e) => { e.stopPropagation(); st.part = p; soundPicker(ctx, p); } }, h('small', { class: nm.rhythm ? 'rhy' : '' }, sel), S.name(nm.at) || '—'));
			const on = S.get(at, 'MIDI receive switch');
			return h('div', { class: 'strip' + (st.part === p ? ' sel' : ''), reveal: st.revealPart === p ? 'x' : false,
				onclick: () => { st.revealPart = null; if (st.part !== p) { st.part = p; ctx.render(); } } },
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

const PERF_SUBS = ['Common', 'Parts', 'Tone', 'MIDI', 'Splits', 'Mixer', 'Effects'];
const partSubs = (ctx) => (ctx.state.part === ctx.map.rhythmPart ? rhythmNames(ctx) : patchNames(ctx).filter((n) => n !== 'Effects'));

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
		pick: (p) => { st.part = p; soundPicker(ctx, p); },
		edit, canEdit: () => true,
		set: { pos: '', name: S.name(X.common) },
		tops: [['Common', 'PERFORMANCE'], ['Parts', 'PARTS'], ['Tone', 'TONE'], ['MIDI', 'MIDI'], ['Splits', 'SPLITS']], listTab: 'Common',
		sound: (sub, crumbs, o) => (st.part === ctx.map.rhythmPart ? rhythmFrame(ctx, sub, PART, crumbs, o) : patchFrame(ctx, sub, PART, crumbs, o)),
		cols: (H) => [H.pick('MIDI channel', 'Ch', 60), H.sound, H.slider('Part level', 'Level', 120), H.slider('Part pan', 'Pan', 100),
			H.slider('Chorus send level', 'Chorus', 70), H.slider('Reverb send level', 'Reverb', 70), H.keys, H.slider('Pitch coarse tune', 'Coarse', 76, 2),
			H.slider('Pitch fine tune', 'Fine', 76, 3), H.slider('Output level', 'Out level', 76, 4), H.bend, H.meter, H.pick('Output assign', 'Output', 88)],
		mute: rx,
		// an open row: its tune, where it goes and what it receives, as boxes
		body: (p) => {
			const at = X.parts[p], { K, T, L, G } = tkit(ctx);
			return { PART: () => [partBoxes(ctx, 'PERFORMANCE', G('Tune', K(at, 'Pitch coarse tune', 'Coarse'), K(at, 'Pitch fine tune', 'Fine')),
				G('Output', L(at, 'Output assign', 'Output', 88), L(at, 'EFX select', 'EFX', 52), K(at, 'Output level', 'Level')),
				G('Receive', T(at, 'MIDI receive switch', 'On'), L(at, 'MIDI channel', 'Channel', 60), T(at, 'Receive program change', 'Program'), T(at, 'Receive volume', 'Volume'),
					T(at, 'Receive hold-1', 'Hold-1')))] };
		},
		tone: [['Pitch coarse tune', 'Coarse'], ['Pitch fine tune', 'Fine'], ['Output level', 'Out level']],
		midi: [['MIDI receive switch', 'Receive'], ['MIDI channel', 'Channel'], ['Receive program change', 'Program'], ['Receive volume', 'Volume'], ['Receive hold-1', 'Hold-1']]
			.filter(([n]) => ctx.map.has(X.parts[0].id, n)).map(([n, label]) => ({ q: q(n), label, at: (p) => X.parts[p] })),
		split: { names: { lower: 'Key range lower', upper: 'Key range upper' }, color: (p) => (p === ctx.map.rhythmPart ? 'orange' : null) },
	};
}

export const jv1080PerfPage = {
	nav: null,
	first: 'Common',
	navOf(ctx) {
		const st = ctx.state;
		if (st.part > 15)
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
		const names = range(16).map((p) => ({ at: partName(ctx, p).at, n: 12 }));
		if (sub.startsWith(PART))
			return [X.common, X.parts[ctx.state.part], ...names, ...(ctx.state.part === ctx.map.rhythmPart ? readsRhythm(ctx) : readsPatch(ctx))];
		// the EFX parts' patches lend the performance
		const lent = sub === 'Effects' ? [...new Set(efxSlots(ctx, X).map(([, , n]) => efxFrom(ctx.store.get(X.common, n))).filter((p) => p != null))]
			.map((p) => ctx.map.child(ctx.map.tempPatch(p), 'Patch Common')) : [];
		return [X.common, ...X.parts, ...names, ...lent];
	},
	views: (ctx) => (ctx.state.sub.PERFORMANCE === 'Parts' ? partsViews(ctx, 'PERFORMANCE', partsOf(ctx, perfAt(ctx))) : ctx.state.sub.PERFORMANCE === 'Effects' ? effectsViews(ctx, 'PERFORMANCE') : jvViews(ctx)),
	mapSub: jvPaletteSub,
	// (on a part's pages the part's sound)
	title(ctx) { return ctx.store.name(ctx.part != null ? partName(ctx, ctx.part).at : perfAt(ctx).common); },
};

// ------------------------------------------------------------------ the rhythm set (part 10's)

// a tone's or a rhythm key's wave by its name, where the machine's tables name its group's waves
export function waveName(ctx, at) {
	const S = ctx.store, g = S.get(at, 'Wave group'), n = S.get(at, 'Wave number');
	const id = ctx.map.has(at.id, 'Wave group ID') ? S.get(at, 'Wave group ID') : (ctx.waveGroups().find((x) => x.type === g) || { id: 1 }).id;
	const names = ctx.waveNames(g, id);
	return names && names[n] ? names[n] : `${S.text(at, 'Wave group')} ${n + 1}`;
}

// a JV's rhythm set in the frame (parts.js keysFrame): its keys lo to hi, each named by its wave while its tone is
// on; keyAt(n) a key's leaf, set the set's leaves (rhythmIn); R.keyName(n) and R.watch(n) where a key is named
// otherwise.  A key's blocks are its sub-pages, its chip under the key strip, its own page (KEY) the key's crumb's; a
// key is one tone, so PALETTE is not offered.  M as jvKnows' and buildPatchOf's
export function jvKeysFrame(ctx, sub, pre, crumbs, o, R, M) {
	const W = M.W || JV_TONES, S = ctx.store, onKey = sub.slice(pre.length).startsWith(KEY), own = sub.slice(pre.length) === KEY + 'Key';
	const block = onKey && W.keyBlocks.includes(sub.slice(pre.length + KEY.length)) ? sub.slice(pre.length + KEY.length) : null;
	return keysFrame(ctx, sub, pre, crumbs, { S, name: R.name, pos: o.pos, list: o.list, lo: R.lo, hi: R.hi,
		keyName: R.keyName || ((n) => (S.get(R.keyAt(n), 'Tone switch') ? waveName(ctx, R.keyAt(n)) : '')),
		watch: R.watch || ((n) => watchStore(S, R.keyAt(n), (q) => !q || /^(Tone switch|Wave)/.test(q.name))),
		setTabs: [['Common', 'RHYTHM SET']], keyTabs: null, keyTails: [...W.keyBlocks, 'Key'], keyOwn: 'Key',
		crumb: block ? [blockCrumb(block, W.keyBlocks, sub, (b) => ctx.goto(ctx.state.mode, pre + KEY + b))] : null,
		chips: onKey ? () => (M.keyChips || jvKeyChips)(ctx, R.set, R.keyAt(ctx.state.key), jvKnows(ctx, pre, M, true), own) : null,
		takers: onKey ? (at) => (M.keyTakers || jvKeyTakers)(ctx, R.set, R.keyAt(ctx.state.key), at) : null });
}
// a JV rhythm key's page built: the key at a block or its own page (KEY)
export function buildKeyOf(ctx, sub, pre, M, R, K) {
	const k = sub.slice(KEY.length), W = M.W || JV_TONES;
	if (k === 'Key')
		return [(M.keyOwn || jvKeyOwn)(ctx, R, K, jvKnows(ctx, pre, M, true))];
	const block = W.keyBlocks.includes(k) ? k : ctx.state.keyBlock || 'WG';
	ctx.state.keyBlock = block;
	return [(M.key || jvKey)(ctx, R, K, block, jvKnows(ctx, pre, M, true))];
}
// a JV's rhythm set's own page: RHYTHM SET (own, a line of groups as tonekit.js's kit makes them; INIT and COPY FROM…
// of the set in its bar; tag what part of the performance it is), MASTER (a line of groups) beside it
export function jvRhythmSet(ctx, at, own, master, tag) {
	return fewOwn(ctx, { key: `setown:${ctx.machine.id}`, shown: `${at.base}`, kind: 'RHYTHM SETS', title: 'RHYTHM SET', tag, own: [own], master: [master] });
}
const rhythmOf = (ctx) => rhythmIn(ctx, ctx.map.tempRhythm(ctx.map.rhythmPart));
function rhythmFrame(ctx, sub, pre, crumbs, o) {
	const R = rhythmOf(ctx);
	if (ctx.state.key < 35 || ctx.state.key > 98)
		ctx.state.key = 36;
	return jvKeysFrame(ctx, sub, pre, crumbs, o, { name: ctx.store.name(R.common), lo: 35, hi: 98, keyAt: R.key, set: R }, JV);
}

function buildRhythm(ctx, sub, pre = '') {
	const S = ctx.store, st = ctx.state, R = rhythmOf(ctx);
	if (st.key < 35 || st.key > 98)
		st.key = 36;
	if (!sub.startsWith(KEY))
		return [jvRhythmSet(ctx, R.at, [tkit(ctx).G('Rhythm set', { node: nameField(S, R.common, 'Name'), cols: 3, h: 50 })], [], 'part 10 of the performance')];
	return buildKeyOf(ctx, sub, pre, JV, R, R.key(st.key));
}

function readsRhythm(ctx) {
	const R = ctx.map.tempRhythm(ctx.map.rhythmPart);
	const keys = [];
	for (let n = 35; n <= 98; n++)
		keys.push(ctx.map.child(R, `Rhythm Note (Key # ${n})`));
	return [ctx.map.child(R, 'Rhythm Common'), ...keys];
}

export const jv1080RhythmPage = {
	get nav() { return null; },
	navOf(ctx) { return [['RHYTHM SET', rhythmNames(ctx)]]; },
	first: (ctx) => rhythmNames(ctx)[1],
	mapSub: jvPaletteSub,
	views: jvViews,
	frame(ctx, sub) {
		const F = rhythmFrame(ctx, sub, '', [], { pos: '' });
		return { ...F, tree: () => [{ d: 0, pos: '', name: F.crumbs[0].name, sel: F.crumbs.length === 1, open: true, go: () => ctx.goto('RHYTHM', 'Common') }, ...F.keys(1)] };
	},
	build(ctx) { return buildRhythm(ctx, ctx.state.sub.RHYTHM || rhythmNames(ctx)[1]); },
	// the part too: the strip plays on its channel
	reads: (ctx) => [ctx.partAt(ctx.map.rhythmPart), ...readsRhythm(ctx)],
	title(ctx) { return ctx.store.name(rhythmOf(ctx).common); },
};
