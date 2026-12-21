// The XV family's pages (the XV-5080, the XV-3080, the Fantom and the Studio Canvases' multitimbre) as soundpages.js
// lays them out: the description of its patches, rhythm sets and tabs of parts, and what it has that no other machine
// has yet: a Multi-Partial Patch's split keys (SPLITS and its strip), the keyboard's zones (ZONES), a sound's
// controllers by bands (CONTROLLER on a tab of parts).  The tone pages are tone.js's, the effects fx.js's.
//
// What a page edits is the patch mode's temporary patch or rhythm set, or, under a tab of parts' PART pages, that
// part's (ctx.part).

import { h, section, num, select, toggle, knob, auto, nameField, cell, band, line, stack, filterGraph, rangeBar, live, picture, watchStore, watchSignal, signal, heldNote, holdHandlers, PREVIEW_MS } from '../../ui.js';
import { noteName } from '../../map.js';
import { slotLabel } from '../../library.js';
import { xvEffects, xvEffectsPage } from './fx.js';
import { view } from '../../view.js';
import { channel, editing } from '../../unit.js';
import { curvePick } from '../../strips.js';
import { runsOf, runStrip, runAt, runPos } from '../../keyruns.js';
import { ownPage } from '../../tonepage.js';
import { platform } from '../../platform.js';
import { copyLeads, kit, toneOf, TONE_BLOCKS, KEY_BLOCKS, waveSub, waveOf } from '../../tonekit.js';
import { range, perfAt, partName } from '../../pagekit.js';
import { patchPage as soundPatchPage, rhythmPage as soundRhythmPage, perfPage as soundPerfPage } from '../../soundpages.js';
import { readPartials } from './family.js';
import { xvTones, groupType, xvRhythmSet, xvController, setChips } from './tone.js';
import { PART, KEY, partBoxes } from '../../parts.js';

// controls for every parameter whose name matches, the prefix taken off the label
export function group(ctx, at, match, o = {}) {
	const b = ctx.map.block(at.id);
	const ps = b.params.filter((p) => (typeof match === 'function' ? match(p.name) : match.test(p.name)));
	return h('div', { class: 'grid' }, ps.map((p) => {
		const label = o.strip ? p.name.replace(o.strip, '') : p.name;
		if (o.knobs && !p.fmt.labels && p.max - p.min >= 20)
			return knob(ctx.store, at, p.name, { label });
		return auto(ctx.store, at, p.name, { label, w: o.w });
	}));
}

// an MFX among several: an XV's MFX A-C, a Studio Canvas's MFX1-3 (machine.mfxNumbered)
const mfxName = (ctx, i, n) => (n < 2 ? 'MFX' : ctx.machine.mfxNumbered ? `MFX${i + 1}` : `MFX ${'ABC'[i]}`);

// a parameter in a grid of parts or channels: a switch, a list to choose from (a channel, a short list), else its
// value
export function gridCtl(S, at, p, w = 52) {
	if (p.max - p.min === 1)
		return toggle(S, at, p.name, { label: '' });
	if (p.fmt.labels || p.fmt.named || /channel/i.test(p.name) || p.max - p.min < 24)
		return select(S, at, p.name, { label: '', w: Math.max(w, 56) });
	return num(S, at, p.name, { label: '', w: 44 });
}

export const allParts = (ctx) => range(ctx.map.parts);
// MIXER on a tab of parts, part p chosen and its strip scrolled into view (none: the one chosen stays)
function openMixer(ctx, tab, p) {
	if (p != null)
		ctx.state.part = ctx.state.revealPart = p;
	ctx.goto(tab, 'Mixer');
}

// ------------------------------------------------------------------ the tones of a patch

// ------------------------------------------------------------------ the patch

export const patchAt = (ctx, part = ctx.part) => patchIn(ctx, ctx.tempPatch(part));
// a patch's leaves in an area that holds one: an edit buffer, a USER slot
export function patchIn(ctx, at) {
	const c = (n) => ctx.map.child(at, n);
	return {
		at, common: c('Patch Common'), mfx: c('Patch Common MFX'), chorus: c('Patch Common Chorus'),
		reverb: c('Patch Common Reverb'), tmt: c('Patch TMT (Tone Mix Table)'),
		tones: range(4).map((t) => c(`Patch Tone (Tone ${t + 1})`)),
		// its D Beam, realtime controls and arpeggio (the Fantom's)
		controller: ctx.map.block(at.id).entries.some((e) => e.name === 'Patch Controller') ? c('Patch Controller') : null,
		// a Multi-Partial Patch's 88 split keys (the XV-5080's)
		key: ctx.map.block(at.id).entries.some((e) => e.name === 'Patch Split Key (Key # 21)') ? (n) => c(`Patch Split Key (Key # ${n})`) : null,
	};
}

// whether the patch is a Multi-Partial one: its split keys play, its tones do not
const isMulti = (ctx, P) => !!P.key && ctx.map.has(P.common.id, 'Tone Type') && ctx.store.get(P.common, 'Tone Type') === 1;

const curve = (ctx, at, name, label = 'Curve', o = {}) => curvePick(ctx.store, at, name, ctx.curves.velocity, { label, ...o });
const filterNames = { type: 'TVF Filter Type', cutoff: 'TVF Cutoff Frequency', resonance: 'TVF Resonance', keyfollow: 'TVF Cutoff Keyfollow' };
const filterOf = (ctx, at, o = {}) => filterGraph(ctx.store, at, filterNames, { rate: ctx.map.model === 'XV-3080' ? 32000 : 44100, feedback: ctx.curves.resonance, ...o });

// ------------------------------------------------------------------ a Multi-Partial Patch's split keys

// The 88 keys at once, as the panel never shows them: their partials as runs over the keys (keys that play nothing,
// partial 0, in none), on the key strip and as SPLITS' list, one run chosen (ctx.state.splitKey a key of it) and its
// keys' values edited together.
const SPLIT_KEYS = range(88).map((i) => i + 21);
const partialName = (ctx, n) => (n && ctx.own.partials ? ctx.own.partials.get(n) || '' : '');
const partialText = (ctx, n) => (n ? `${String(n).padStart(4, '0')} ${partialName(ctx, n)}`.trim() : 'OFF');

// the keys as the run strip's lane (keyruns.js): a key a leaf of its own, taking every setting of a run's key along;
// each key's own edit (SPLITS' link of a run's keys put aside)
function splitLane(ctx, P) {
	const S = ctx.store, at = (k) => P.key(k), ps = () => ctx.map.block(at(21).id).params.filter((q) => q.name !== 'Partial Number');
	return { none: 0, get: (k) => S.get(at(k), 'Partial Number'), set: (k, v) => bare(S, () => S.set(at(k), 'Partial Number', v)),
		snap: (k) => ps().map((q) => S.get(at(k), q.name)), put: (k, was) => bare(S, () => ps().forEach((q, j) => S.set(at(k), q.name, was[j]))),
		label: (v) => `${v} ${partialName(ctx, v)}`.trim(), short: (v) => String(v),
		watch: SPLIT_KEYS.map((n) => watchStore(S, at(n), (q) => !q || q.name === 'Partial Number')) };
}
// the keys' runs: neighbours on one partial, the keys that play none left out
const splitRuns = (ctx, P) => runsOf(ctx.store, P, splitLane(ctx, P), 21, 108);
// the run chosen: the one under the key chosen, else the first (the key moved into it); none where no key plays
function chosenRun(ctx, P) {
	const runs = splitRuns(ctx, P), st = ctx.state, r = runAt(runs, st.splitKey ?? 60) || runs[0] || null;
	if (r)
		st.splitKey = Math.max(r.lo, Math.min(r.hi, st.splitKey ?? r.lo));
	return r;
}

// edits made key by key, each key's own (SPLITS' link of a run's keys put aside)
function bare(S, f) {
	const was = S.linked;
	S.linked = null;
	try {
		return f();
	} finally {
		S.linked = was;
	}
}
// keys lo-hi given partial v as one step (0: they play nothing)
function giveKeys(ctx, P, lo, hi, v) {
	const S = ctx.store;
	bare(S, () => S.group(() => { for (let k = lo; k <= hi; k++) S.set(P.key(k), 'Partial Number', v); }));
}

// SPLITS with the run of key k chosen (the page the strip's patch is on: the patch mode's, or a part's)
function openRun(ctx, k) {
	const st = ctx.state, sub = st.sub[st.mode] || '';
	st.splitKey = k;
	ctx.goto(st.mode, (sub.startsWith(PART) ? PART : '') + 'Splits');
}

// The strip: the runs above the keys (keyruns.js), the chosen one outlined on SPLITS.  A click on a run opens it on
// SPLITS; on keys that play nothing, a partial chosen for the whole stretch.
const stripAt = {};
function splitMap(ctx, P) {
	const S = ctx.store, st = ctx.state, shown = (st.sub[st.mode] || '').endsWith('Splits');
	return runStrip({ ctx, S, P, lo: 21, hi: 108, lanes: [splitLane(ctx, P)], at: stripAt, cur: shown && st.splitKey != null ? { key: st.splitKey, lane: 0 } : null,
		channel: () => channel(ctx), moved: () => ctx.render(),
		go: (k) => { if (runAt(splitRuns(ctx, P), k)) openRun(ctx, k); },
		fill: (e, li, lo, hi, give) => partialBrowser(ctx, 0, Math.round((lo + hi) / 2), (v) => { give(v); st.splitKey = lo; },
			{ title: `A partial for ${runPos({ lo, hi })}`, closed: () => (S.get(P.key(lo), 'Partial Number') ? openRun(ctx, lo) : ctx.render()) }) });
}

// The partials the sample memory holds, to choose one: a press chooses it and plays `key`, a double-click chooses and
// closes; a number typed in the filter is offered whether its name is known or not.  o.title, o.closed()
const partialFilter = { text: '' };
function partialBrowser(ctx, cur, key, onPick, o = {}) {
	const hold = heldNote(ctx.midi), S = ctx.store;
	let pressed = false, open = false;
	const build = () => {
		const f = partialFilter.text.trim().toLowerCase(), typed = /^\d+$/.test(f) && +f >= 1 && +f <= 4096 ? +f : null;
		const known = ctx.own.partials ? [...ctx.own.partials] : [];
		const rows = [[0, 'OFF'], ...known, ...(typed && !known.some(([k]) => k === typed) ? [[typed, '']] : [])]
			.filter(([k, n]) => !f || n.toLowerCase().includes(f) || String(k) === String(typed));
		return [h('h3', {}, o.title || 'Partial'),
			h('div', { class: 'grid', style: { margin: '8px 0' } },
				h('input', { type: 'text', placeholder: 'Name or number', value: partialFilter.text, spellcheck: 'false', autofocus: true,
					oninput: (e) => { partialFilter.text = e.value; d.update(); } }),
				h('span', { class: 'hint' }, ctx.own.partials ? `${ctx.own.partials.size} partials in the sample memory` : 'Names not read')),
			h('div', { class: 'wavelist' }, rows.map(([k, n]) => h('div', { class: 'it' + (k === cur ? ' sel' : ''), key: String(k), reveal: k === cur && !pressed,
				...holdHandlers(() => {
					pressed = true;
					cur = k;
					// (the dialog's choices one step to undo)
					if (!open) {
						open = true;
						S.begin();
					}
					onPick(k);
					hold.press(() => channel(ctx), k ? key : null, PREVIEW_MS);
					d.update();
				}, hold.release),
				ondblclick: () => d.close() }, h('span', { class: 'n' }, k ? String(k).padStart(4, '0') : ''), h('span', {}, n)))),
			h('div', { class: 'grid', style: { marginTop: '10px' } }, h('span', { style: { flex: 1 } }), h('button', { class: 'on', onclick: () => d.close() }, 'Close'))];
	};
	const d = view.dialog(build, { cls: 'wide', onClose: () => {
		hold.stop();
		if (open)
			S.end();
		if (o.closed)
			o.closed();
	} });
}

// SPLITS: KEYS (the runs, a row each: its keys, its partial (a click chooses another), how its keys are assigned, EDIT,
// DELETE; the patch's output; the sample memory's partials read again) and RUN (the chosen run's partial and the values
// each of its keys has, edited together)
function splits(ctx, P) {
	const S = ctx.store, st = ctx.state, C = P.common;
	const { K, L, V, A, G, lines } = kit(ctx);
	const runs = splitRuns(ctx, P), here = chosenRun(ctx, P);
	st.splitShown = here ? `${here.lo}-${here.hi}:${here.v}` : '';
	// (an edit to a run's first key goes to its other keys)
	S.linked = (at) => { const r = splitRuns(ctx, P).find((x) => P.key(x.lo).base === at.base); return r && r.hi > r.lo ? range(r.hi - r.lo).map((i) => P.key(r.lo + 1 + i)) : null; };
	const keysWatch = SPLIT_KEYS.map((n) => watchStore(S, P.key(n)));
	const choose = (r) => () => partialBrowser(ctx, r.v, Math.round((r.lo + r.hi) / 2), (v) => giveKeys(ctx, P, r.lo, r.hi, v),
		{ title: `A partial for ${runPos(r)}`, closed: () => ctx.render() });
	const RUNS_H = 180, COLS = '76px 196px 96px 60px 74px';
	const list = { title: 'Runs', items: [{ cols: 9, h: RUNS_H, node: live(keysWatch, () => {
		const rs = splitRuns(ctx, P);
		return h('div', { class: 'wavelist sruns', style: { height: `${RUNS_H}px` } }, rs.length ? rs.map((r) => h('div', { class: `it${here && r.lo === here.lo ? ' sel' : ''}`, key: `r${r.lo}`, style: { gridTemplateColumns: COLS } },
			h('span', { class: 'n' }, runPos(r)),
			h('span', { class: 'rname', title: 'Choose the run’s partial', onclick: choose(r) }, h('span', { class: 'n' }, String(r.v).padStart(4, '0')), ` ${partialName(ctx, r.v)}`),
			select(S, P.key(r.lo), 'Assign Type', { label: '', w: 90 }),
			h('button', { class: 'go', title: 'The run’s values', onclick: () => { st.splitKey = r.lo; ctx.render(); } }, 'EDIT'),
			h('button', { title: 'The run’s keys play nothing', onclick: () => { giveKeys(ctx, P, r.lo, r.hi, 0); ctx.render(); } }, 'DELETE')))
			: h('div', { class: 'hint' }, 'No key plays a partial.'));
	}) }] };
	const K0 = here ? P.key(here.lo) : null;
	const partial = here ? { node: h('div', { class: 'ctl' }, h('label', {}, 'Partial'), live(keysWatch, () => h('button', { class: 'wavebtn', title: 'Choose the run’s partial', onclick: choose(here) },
		partialText(ctx, S.get(K0, 'Partial Number'))))), cols: 3, h: 50 } : null;
	const g = here ? {
		partial: G('Partial', partial, V(K0, 'Partial Number', 'Number')), play: G('Play', A(K0, 'Assign Type', 'Assign'), V(K0, 'Mute Group', 'Mute group')),
		out: G('Output', L(K0, 'Split Output Assign', 'Output', 90), K(K0, 'Split Dry Send Level', 'Dry')),
		mfx: G('Sends through the MFX', K(K0, 'Split Chorus Send Level (MFX)', 'Chorus'), K(K0, 'Split Reverb Send Level (MFX)', 'Reverb')),
		past: G('Sends past the MFX', K(K0, 'Split Chorus Send Level (non MFX)', 'Chorus'), K(K0, 'Split Reverb Send Level (non MFX)', 'Reverb')) } : null;
	const run = here ? { id: 'RUN', title: 'RUN', tag: runPos(here), forms: [{ lines: lines([g.partial, g.play], [g.out, g.mfx, g.past]) },
		{ lines: lines([g.partial, g.play, g.out], [g.mfx, g.past]) }] } : null;
	const keys = { id: 'KEYS', title: 'KEYS', tag: `${runs.length} run${runs.length === 1 ? '' : 's'}`,
		tools: [{ label: 'READ AGAIN', title: 'The keys and the sample memory’s partials read again', run: () => ctx.reloadSoon(0) }],
		forms: [{ lines: lines([list, G('Output', L(C, 'Patch Output Assign', 'Patch', 90))]) }, { lines: lines([list], [G('Output', L(C, 'Patch Output Assign', 'Patch', 90))]) }] };
	return [ownPage({ key: `splits:${ctx.machine.id}`, shown: `${P.common.base}:${st.splitShown}`, rows: [[keys, run].filter(Boolean)],
		narrow: [[keys], [run].filter(Boolean)].filter((r) => r.length), again: () => ctx.render(false) })];
}

// a sound's place as its bank select names it ("PR-A:001"), read at a leaf whose selection is named `pre`
function selText(ctx, at, pre = 'Patch') {
	try {
		const S = ctx.store;
		return bankName(ctx, S.get(at, `${pre} Bank Select MSB (CC# 0)`), S.get(at, `${pre} Bank Select LSB (CC# 32)`), S.get(at, `${pre} Program Number (PC)`)).text;
	} catch {
		return '';
	}
}

// the crumb's place of the patch mode's patch or rhythm set, or the performance: "---" for a buffer INIT or COPY FROM
// filled, as the mode bar shows it
function posOf(ctx, kind, pre) {
	const ed = editing(ctx);
	const part = kind === 'PERFORMANCES' || kind === 'MULTITIMBRES' ? null : ed && ed.kind === kind ? ed.part : null;
	return ctx.isReplaced && ctx.isReplaced(kind, part) ? '---' : slotLabel(ctx, kind, part) || selText(ctx, ctx.sys, pre);
}

// the banks before a copy's own (tonekit.js copyLeads): the performance's and the multitimbre's parts by what each
// plays, and the patch mode's own sound
const partsBank = (ctx, kind) => copyLeads(ctx, kind, (p, area) => selText(ctx, ctx.partAt(p, area)));
// whether the map's patches or rhythm sets have a controller block (the Fantom's)
const hasEntry = (ctx, name) => Object.values(ctx.map.blocks).some((b) => (b.entries || []).some((e) => e.name === name));

// what a patch's page reads: a Multi-Partial Patch's split keys and the sample memory's partials; the effects with the
// tones or keys they show; the controller and, on the tone page, the tones row 2's chips show; else the common, the tone
// mix table and the tones, and the system controls the matrix's System control sources are
function readsPatch(ctx, sub, P) {
	if (sub === 'Splits' && P.key)
		return [P.common, ...SPLIT_KEYS.map((n) => P.key(n)), { task: async () => {
			try {
				ctx.own.partials = await readPartials(ctx);
			} catch (e) {
				ctx.own.partials = null;
			}
		} }];
	// (row 2's CONTROLLER chip on the tone page reads the controller)
	const tones = !isMulti(ctx, P), chip = tones && P.controller ? [P.controller] : [];
	if (sub === 'Effects')
		return [P.common, P.mfx, P.chorus, P.reverb, ...chip, () => (isMulti(ctx, P) ? SPLIT_KEYS.map((n) => P.key(n)) : P.tones)];
	// (on the tone page, with the tones row 2's chips show)
	if (sub === 'Controller')
		return [P.common, P.controller, ...(tones ? [P.tmt, ...P.tones] : [])];
	return [P.common, P.tmt, ...P.tones, ...chip, ...(sub === 'Matrix Control' || toneOf(sub) ? [ctx.common] : []),
		() => (isMulti(ctx, P) ? SPLIT_KEYS.map((n) => P.key(n)) : [])];
}

// The XV's patches as soundpages.js lays them out: tones under a common with their tone mix table, a Multi-Partial
// Patch's split keys in their place (its own page, SPLITS, its effects), the controller's own page where the map has
// one; PALETTE's place kept from the tabs it had before
const XV = {
	tones: { blocks: TONE_BLOCKS, keyBlocks: KEY_BLOCKS, from: { Ranges: 'WG', 'WG \u00b7 Pitch': 'WG', TVF: 'TVF', TVA: 'TVA', LFO: 'LFO 1', 'Control Switch': 'WG', 'Matrix Control': 'CONTROL' },
		keyFrom: { WG: 'WG', Envelopes: 'PITCH' } },
	tone: xvTones,
	patchAt: (ctx, part) => patchAt(ctx, part), patchIn: (ctx, at) => patchIn(ctx, at),
	rhythmAt: (ctx, part) => rhythmAt(ctx, part), rhythmIn: (ctx, at) => rhythmIn(ctx, at),
	curve, filterOf, keyFilterOf: filterOf, knows: { groupType },
	parts: (ctx, kind) => partsBank(ctx, kind),
	// a rhythm set's 88 keys, each named, of four waves; the controller's own page where the map has one, its chip and
	// the set's under the key strip; the set's own page tone.js's
	rhythm: {
		keys: [21, 108], named: true, nameWatch: /Name/,
		waves: { n: 4, sub: waveSub, of: waveOf },
		pages: { Controller: { when: (ctx) => hasEntry(ctx, 'Rhythm Controller'), build: (ctx, R) => [xvController(ctx, R.controller, 'Pattern', `${R.at.base}`)] } },
		setChips: (ctx, R, ctl, H) => setChips(ctx, R, ctl, H),
		set: (ctx, R) => xvRhythmSet(ctx, R),
		link: (ctx, K) => linkWaves(ctx, K),
		pos: (ctx) => posOf(ctx, 'RHYTHM SETS'),
		read: readsRhythm,
		effects: { page: (ctx) => effects(ctx, 'RHYTHM'), views: (ctx) => effectsViews(ctx, 'RHYTHM', 'RHYTHM') },
	},
	patch: {
		multi: isMulti, multiPages: ['Common', 'Splits', 'Effects'],
		pages: { Splits: { multi: true, build: (ctx, P) => splits(ctx, P) },
			Controller: { when: (ctx) => hasEntry(ctx, 'Patch Controller'), build: (ctx, P) => [xvController(ctx, P.controller, 'Arpeggio', `${P.at.base}`)] } },
		strip: (ctx, P) => splitMap(ctx, P),
		pos: (ctx) => posOf(ctx, 'PATCHES'),
		read: readsPatch,
		effects: { page: (ctx) => effects(ctx, 'PATCH'), views: (ctx) => effectsViews(ctx, 'PATCH', 'PATCH') },
		// the patch's type changed: its pages are the other kind's (an undo names no parameter: the shell's replay sees it);
		// a step undone or redone that changed the run SPLITS shows: drawn again
		edited(ctx, at, p) {
			if (p && p.name === 'Tone Type')
				ctx.reloadSoon();
			const sub = ctx.state.sub[ctx.state.mode] || '', P = patchAt(ctx);
			if (!p && sub.endsWith('Splits') && P.key && isMulti(ctx, P)) {
				const r = chosenRun(ctx, P);
				if ((r ? `${r.lo}-${r.hi}:${r.v}` : '') !== ctx.state.splitShown)
					platform.timer(() => ctx.render(false), 0);
			}
		},
	},
};
export const patchPage = soundPatchPage(XV);
export const rhythmPage = soundRhythmPage(XV);

// ------------------------------------------------------------------ the performance

// a part's bank select as its family names it
export const bankName = (ctx, msb, lsb, pc) => ctx.machine.family.bankName(msb, lsb, pc);

// the keys' names along a range bar's width
const keyAxis = () => h('div', { class: 'bar', style: { height: '18px' } }, Array.from({ length: 11 }, (_, i) => i * 12).map((n) =>
	h('span', { style: { position: 'absolute', left: `${(n / 128) * 100}%`, fontSize: '10px', color: 'var(--dim)' } }, noteName(n))));

// a unit's outputs: its stereo main outputs and its single jacks, as its map names them (the XV's A-D and
// individuals 1-8 unless the machine says otherwise)
const XV_OUTPUTS = { mains: ['A', 'B', 'C', 'D'], singles: ['1', '2', '3', '4', '5', '6', '7', '8'], single: 'Individual' };
const outputsOf = (ctx) => ctx.machine.outputs || XV_OUTPUTS;
// an output's name in a list: the main outputs and the single ones told apart
const outputName = (ctx, t) => {
	const O = outputsOf(ctx);
	return O.mains.includes(t) ? `Output ${t}` : O.singles.includes(t) ? `${O.single} ${t}` : t;
};

// a part's channel's block it takes its MIDI filters from (X.midi, a port's 16 each)
const midiAt = (ctx, X, p) => {
	const c = X.midi.length ? ctx.partChannel(p) : null;
	return c ? X.midi[X.midi.length > 16 ? (c.port || 0) * 16 + c.ch : c.ch] || null : null;
};
// a part's bank select as its strip names it, and whether it plays a sound
const partBank = (ctx, at) => bankName(ctx, ctx.store.get(at, 'Patch Bank Select MSB (CC# 0)'), ctx.store.get(at, 'Patch Bank Select LSB (CC# 32)'), ctx.store.get(at, 'Patch Program Number (PC)'));
const partUsed = (ctx, p) => { const nm = partName(ctx, p); return nm.edits || nm.gm != null; };

const RX_SHORT = [['Polyphonic Key Pressure', 'Poly AT'], ['Channel Pressure', 'Ch AT'], ['Program Change', 'Program'], ['Bank Select', 'Bank'], ['Modulation', 'Mod'],
	['Expression', 'Expr'], ['Velocity Curve Type', 'Vel curve'], ['Phase Lock', 'Phase']];
const rxShort = (n) => RX_SHORT.reduce((s, [a, b]) => s.replace(a, b), n.replace(/^Receive /, ''));

// the set's own sections beside its name (tonepage.js): the modes the multitimbre plays in where it has several (the
// Fantom's MULTI and GM modes), MASTER
function perfSections(ctx, C) {
	const S = ctx.store, F = ctx.machine.family;
	const { has, L, T, G } = kit(ctx);
	const modes = F.multiModes && ctx.multi === 'Multitimbre' ? { id: 'MODE', title: 'MODE', forms: [{ lines: [[{ title: 'The unit’s mode', cols: 4, h: 30,
		node: h('div', { class: 'grid' }, F.multiModes(ctx).map((m) => h('button', { class: m.on ? 'on' : '',
			title: 'GM1, GM2 and GS load the GM2 Template; MULTI loads the multitimbre the unit had chosen again',
			onclick: () => {
				m.send();
				ctx.status(`${m.label} mode set.`);
				ctx.unitReset();
				ctx.modeSent(m.kind);
			} }, m.label))) }]] }] } : null;
	// the channel that controls the MFX (an XV-5080's on its MIDI 1 and 2), or each MFX's on its port (a Studio Canvas:
	// the three side by side in one box)
	const mfxs = [1, 2, 3].filter((m) => has(C, `MFX${m} Control Channel`));
	const master = { id: 'MASTER', title: 'MASTER', forms: [{ lines: [[G('Solo', L(C, 'Solo Part Select', 'Part', 64)),
		G('MFX control', L(C, 'MFX Control Channel', 'Channel', 64), T(C, 'MFX Control MIDI1', 'MIDI 1'), T(C, 'MFX Control MIDI2', 'MIDI 2')),
		mfxs.length ? G('MFX control', { cols: mfxs.length, h: 72, node: h('div', { class: 'hsl', style: { gridTemplateColumns: `max-content ${mfxs.map(() => '64px').join(' ')}`, columnGap: '6px' }, title: 'The channel and the port each MFX is controlled on' },
			h('span', {}), mfxs.map((m) => h('label', {}, `MFX ${m}`)),
			[['Channel', 'Ch'], ['PORT', 'Port']].map(([x, t]) => [h('label', {}, t), mfxs.map((m) => select(S, C, `MFX${m} Control ${x}`, { label: '', w: 64, labels: (l) => String(l).replace(/^PORT ?/, '') }))])) }) : null].filter(Boolean)] }] };
	return [modes, master];
}

// an open row of PARTS: PART what is set most (its tune, its offsets to its sound, its voice, where it goes), then the
// rest, each a tab of boxes; the velocity's with the vibrato's where the part has one, else with MIDI's
function partTabs(ctx, tab, X, p) {
	const S = ctx.store;
	const at = X.parts[p], M = midiAt(ctx, X, p), c = ctx.partChannel(p);
	const { K, T, L, A, G } = kit(ctx);
	const of = (a, re) => ctx.map.block(a.id).params.filter((q) => re.test(q.name) && !q.absent);
	const boxes = (...g) => [partBoxes(ctx, tab, g)];
	const vib = G('Vibrato', K(at, 'Part Vibrato Rate (CC# 76)', 'Rate'), K(at, 'Part Vibrato Depth (CC# 77)', 'Depth'), K(at, 'Part Vibrato Delay (CC# 78)', 'Delay'));
	const velocity = G('Velocity', K(at, 'Part Velocity Sens Offset', 'Sens'), M ? A(M, 'Velocity Curve Type', 'Curve') : null, M ? T(M, 'Phase Lock', 'Phase lock') : null);
	const outs = [L(at, 'Part Output Assign', 'Output', 100), L(at, 'Part Output MFX Select', 'MFX', 100)].filter(Boolean);
	return {
		PART: () => boxes(
			G('Tune', K(at, 'Part Octave Shift', 'Octave'), K(at, 'Part Coarse Tune (RPN# 2)', 'Coarse'), K(at, 'Part Fine Tune (RPN# 1)', 'Fine'), K(at, 'Part Pitch Bend Range (RPN# 0)', 'Bend range')),
			G('Offsets', K(at, 'Part Cutoff Offset (CC# 74)', 'Cutoff'), K(at, 'Part Resonance Offset (CC# 71)', 'Resonance'), K(at, 'Part Attack Time Offset (CC# 73)', 'Attack'),
				K(at, 'Part Decay Time Offset (CC# 75)', 'Decay'), K(at, 'Part Release Time Offset (CC# 72)', 'Release')),
			G('Voice', A(at, 'Part Mono/Poly (MONO ON/POLY ON)', 'Mode'), A(at, 'Part Legato Switch (CC# 68)', 'Legato'), A(at, 'Part Portamento Switch (CC# 65)', 'Portamento'),
				K(at, 'Part Portamento Time (CC# 5)', 'Time')),
			G('Output', outs.length > 1 ? { node: stack(outs.map((i) => i.node)), cols: outs[0].cols, h: 104 } : outs[0], K(at, 'Part Dry Send Level', 'Dry'))),
		[vib ? 'MIDI' : 'MIDI · VELOCITY']: () => boxes(G('Receive', L(at, 'Receive Channel', 'Channel', 60), ...of(at, /^Receive (?!Channel)/).map((q) => A(at, q.name, rxShort(q.name)))),
			M ? G(`Channel ${c.ch + 1} receives`, ...ctx.map.block(M.id).params.filter((q) => !q.absent && q.max - q.min === 1 && /^Receive /.test(q.name)).map((q) => T(M, q.name, rxShort(q.name)))) : null,
			vib ? null : velocity),
		...(vib ? { 'VELOCITY · VIBRATO': () => boxes(vib, velocity) } : {}),
		SCALE: () => boxes(G('Scale tune', ...of(at, /Scale Tune/).map((q) => ({ node: knob(S, at, q.name, { label: q.name.replace(/^Part /, '').replace(/Scale Tune(?: for)? ?/, '') || q.name }), cols: 1, h: 84 })))),
		CONTROL: () => boxes([['CAf ', 'Aftertouch'], ['CC ', 'Control change'], ['Mod ', 'Modulation']].map(([pre, title]) =>
			G(title, ...of(at, new RegExp(`^${pre}`)).map((q) => A(at, q.name, q.name.slice(pre.length).replace(/ Control$/, '')))))),
		GM2: () => boxes(G('GM2', ...of(at, /^GM2 /).map((q) => A(at, q.name, q.name.slice(4))))),
	};
}
// PARTS' and MIDI's columns of receive filters: the part's own, then its channel's
const midiCols = (ctx, X) => [...ctx.map.block(X.parts[0].id).params.filter((q) => /^Receive /.test(q.name) && !q.absent).map((q) => ({ q, label: rxShort(q.name), at: (p) => X.parts[p] })),
	...(X.midi.length ? ctx.map.block(X.midi[0].id).params.filter((q) => !q.absent).map((q) => ({ q, label: rxShort(q.name), at: (p) => midiAt(ctx, X, p),
		g: 'Channel' })) : [])];

// the keyboard's zones: each sends what is played in its range on its channel, to the parts that take that channel
// (Internal) and to MIDI OUT (External) with a bank select, program, level and pan of its own
function zonesPage(ctx, X) {
	const S = ctx.store, st = ctx.state;
	const z0 = Math.min(st.zone || 0, X.zones.length - 1);
	const rows = X.zones.flatMap((at, z) => {
		const sel = z === z0;
		const lbl = live(watchStore(S, at), () => {
			const ch = S.get(at, 'Transmit Channel');
			const parts = allParts(ctx).filter((p) => S.get(X.parts[p], 'Receive Channel') === ch && S.get(X.parts[p], 'Receive Switch'));
			const to = [S.get(at, 'Internal Switch') ? (parts.length ? parts.map((p) => `${p + 1} ${partName(ctx, p).name()}`).join(', ') : 'no part') : null,
				S.get(at, 'External Switch') ? 'MIDI OUT' : null].filter(Boolean).join(' · ');
			return h('div', { class: 'lbl' + (sel ? ' sel' : ''), title: to || 'off', onclick: () => { st.zone = z; ctx.render(); } },
				h('b', {}, `${String(z + 1).padStart(2)} `), `ch ${ch + 1}`, h('span', { class: 'hint', style: { marginLeft: '8px' } }, to || 'off'));
		});
		const on = S.get(at, 'Internal Switch') || S.get(at, 'External Switch');
		return [lbl, rangeBar(S, at, { lower: 'Keyboard Range Lower', upper: 'Keyboard Range Upper' },
			{ h: 22, bg: sel ? 'pane2' : null, color: on ? null : 'dim', grab: () => { st.zone = z; } })];
	});
	const ps = ctx.map.block(X.zones[0].id).params.filter((p) => !/^Keyboard Range/.test(p.name));
	const table = h('table', { class: 'parts16' }, h('tr', {}, h('td'), X.zones.map((_, z) => h('th', {}, `${z + 1}`))),
		ps.map((p) => h('tr', {}, h('td', { class: 'hint' }, p.name), X.zones.map((at) => h('td', {}, gridCtl(S, at, p))))));
	return [h('div', { class: 'hint' }, 'Drag a bar’s white ends for the zone’s range; a zone plays the parts on its channel and sends to MIDI OUT.'),
		h('div', { class: 'krange' }, h('div'), keyAxis(), rows),
		section('ZONES', 'what each zone sends, and which controllers it passes', table)];
}

// A sound's controllers, as the unit groups them (the Fantom's): the realtime control knobs and switches and the D
// Beam, the arpeggio (a patch's, a performance's) or the rhythm pattern (a rhythm set's, a performance's), a
// performance's tempo; on a performance each on a zone.  Only what the block has is shown.
export function controllerBands(ctx, C) {
	const S = ctx.store, has = (n) => ctx.map.has(C.id, n);
	const opt = (n, f) => (has(n) ? f(n) : null);
	const zone = (n) => opt(n, () => auto(S, C, n, { label: 'Zone' }));
	const on = (n) => opt(n, () => toggle(S, C, n, { label: n.replace(/^(Beam|Arpeggio|Pattern) /, '') }));
	const a = (n, label, o = {}) => opt(n, () => auto(S, C, n, { label, ...o }));
	const k = (n, label) => opt(n, () => knob(S, C, n, { label }));
	const list = (n, label, w) => opt(n, () => select(S, C, n, { label, w }));
	const play = (w) => [cell('Groove', k(`${w} Accent Rate`, 'Accent'), k(`${w} Shuffle Rate`, 'Shuffle'), a(`${w} Shuffle Resolution`, 'Resolution')),
		cell('Keys', a(`${w} Keyboard Velocity`, 'Velocity'), a(`${w} Octave Range`, 'Octaves'), a(`${w} Note Assign`, 'Note'), on(`${w} Key Trigger`), zone(`${w} Zone Number`))];
	return [band('REALTIME CONTROL',
		line([1, 2, 3, 4].map((c) => cell(`Knob ${c}`, stack(list(`Knob ${c} Assign`, 'Assign', 140), zone(`Knob ${c} Zone Number`))))),
		line([1, 2, 3, 4].map((c) => cell(`Switch ${c}`, stack(list(`Switch ${c} Assign`, 'Assign', 140), a(`Switch ${c} Assign Mode`, 'Mode'),
			zone(`Switch ${c} Zone Number`)))))),
	band('D BEAM', cell('D Beam', on('Beam Switch'), list('Beam Assign', 'Assign'), a('Beam Polarity', 'Polarity'), zone('Beam Zone Number')),
		cell('Range', k('Beam Range Lower', 'Lower'), k('Beam Range Upper', 'Upper'))),
	has('Arpeggio Switch') ? band('ARPEGGIO', cell('Arpeggio', on('Arpeggio Switch'), on('Arpeggio Hold'), list('Arpeggio Style', 'Style', 180),
		a('Arpeggio Variation', 'Variation'), a('Arpeggio Motif', 'Motif')), play('Arpeggio')) : null,
	has('Pattern Switch') ? band('RHYTHM PATTERN', cell('Pattern', on('Pattern Switch'), on('Pattern Hold'), list('Pattern Style', 'Style', 180)), play('Pattern')) : null,
	has('Sequencer Tempo Override') ? band('TEMPO', cell('Sequencer', toggle(S, C, 'Sequencer Tempo Override', { label: 'Override' }),
		a('Overriding Tempo', 'Tempo'))) : null];
}

// what a tab of parts' page reads: a part's sound's pages its part, the parts' names and the sound's; the effects with
// the parts' sounds that lend them; else the area's blocks, its MIDI channels, zones and controller
function perfReads(ctx, tab, sub, X, H) {
	// a part on a GM2 sound has no edit buffer to name it
	const names = () => range(ctx.map.parts).filter((p) => partName(ctx, p).edits).map((p) => ({ at: partName(ctx, p).at, n: 12 }));
	if (sub.startsWith(PART)) {
		const s = sub.slice(PART.length);
		const nm = () => partName(ctx, ctx.state.part);
		return [X.common, X.parts[ctx.state.part], names, () => (!nm().edits ? [] : nm().rhythm ? H.rhythm(s) : H.patch(s))];
	}
	if (sub === 'Effects')
		return [X.common, ...(X.mfxs || [X.mfx]), X.chorus, X.reverb, ...X.parts, names, () => fxSourceReads(ctx, tab)];
	return [X.common, ...X.parts, ...X.midi, ...X.zones, ...(X.controller ? [X.controller] : []), names];
}

// The XV's tabs of parts as soundpages.js lays them out: a performance and a multitimbre (the Fantom's, a Studio
// Canvas's), its parts' names and banks from the map, SPLITS where its parts have key ranges, ZONES and CONTROLLER
// where it has them, outputs by the machine's names and the part's MFX on the mixer's strips
const keyRanges = (ctx, X) => ctx.map.has(X.parts[0].id, 'Keyboard Range Lower');
XV.perf = {
	at: (ctx) => perfAt(ctx), partName: (ctx, p) => partName(ctx, p),
	bank: (ctx, p) => { const b = partBank(ctx, perfAt(ctx).parts[p]); return `${b.kind} ${b.text}`; },
	channel: 'Receive Channel', level: 'Part Level (CC# 7)', levelWatch: /^Receive (Channel|MIDI)/, on: (S, at, ctx, p) => partUsed(ctx, p),
	pos: (ctx) => posOf(ctx, ctx.multi === 'Multitimbre' ? 'MULTITIMBRES' : 'PERFORMANCES', ctx.multi),
	splits: { when: (ctx) => keyRanges(ctx, perfAt(ctx)),
		names: (ctx, X) => { const has = (n) => ctx.map.has(X.parts[0].id, n) && !ctx.map.param(X.parts[0].id, n).absent;
			return { lower: 'Keyboard Range Lower', upper: 'Keyboard Range Upper', fadeLower: has('Keyboard Fade Width Lower') ? 'Keyboard Fade Width Lower' : null,
				fadeUpper: has('Keyboard Fade Width Upper') ? 'Keyboard Fade Width Upper' : null }; } },
	pages: { Zones: { when: (ctx) => perfAt(ctx).zones.length > 0, build: (ctx, X) => zonesPage(ctx, X) },
		Controller: { when: (ctx) => !!perfAt(ctx).controller, build: (ctx, X) => controllerBands(ctx, X.controller) } },
	mute: (ctx, X) => { const S = ctx.store, P0 = X.parts[0];
		return ctx.map.has(P0.id, 'Mute Switch') && !ctx.map.param(P0.id, 'Mute Switch').absent
			? (p) => ({ on: !!S.get(X.parts[p], 'Mute Switch'), toggle: () => S.set(X.parts[p], 'Mute Switch', S.get(X.parts[p], 'Mute Switch') ? 0 : 1) }) : null; },
	solo: (ctx, X) => { const S = ctx.store, C = X.common;
		return ctx.map.has(C.id, 'Solo Part Select') ? (p) => ({ on: S.get(C, 'Solo Part Select') === p + 1,
			toggle: () => S.set(C, 'Solo Part Select', S.get(C, 'Solo Part Select') === p + 1 ? 0 : p + 1) }) : null; },
	cols: (H) => [H.pick('Receive Channel', 'Ch', 60), H.sound,
			H.slider('Part Level (CC# 7)', 'Level', 120), H.slider('Part Pan (CC# 10)', 'Pan', 100),
			H.slider('Part Chorus Send Level (CC# 93)', 'Chorus', 70), H.slider('Part Reverb Send Level (CC# 91)', 'Reverb', 70),
			H.keys, H.slider('Part Octave Shift', 'Octave', 64, 2), H.slider('Part Coarse Tune (RPN# 2)', 'Coarse', 76, 3),
			H.slider('Part Cutoff Offset (CC# 74)', 'Cutoff', 76, 4), H.slider('Part Resonance Offset (CC# 71)', 'Reso', 76, 5),
			H.slider('Part Attack Time Offset (CC# 73)', 'Attack', 76, 6), H.slider('Part Release Time Offset (CC# 72)', 'Release', 76, 7),
			H.bend, H.pick('Part Mono/Poly (MONO ON/POLY ON)', 'Mode', 76, 0.2, { dim: (v, t) => t === 'PATCH' }), H.meter, H.pick('Part Output Assign', 'Output', 88, null, { dim: (v, t) => t === 'PATCH' })],
	tabs: partTabs, midiCols,
	tone: [['Part Coarse Tune (RPN# 2)', 'Coarse'], ['Part Fine Tune (RPN# 1)', 'Fine'], ['Part Octave Shift', 'Octave'], ['Part Cutoff Offset (CC# 74)', 'Cutoff'],
			['Part Resonance Offset (CC# 71)', 'Reso'], ['Part Attack Time Offset (CC# 73)', 'Attack'], ['Part Decay Time Offset (CC# 75)', 'Decay'],
			['Part Release Time Offset (CC# 72)', 'Release'], ['Part Vibrato Rate (CC# 76)', 'Vib rate'], ['Part Vibrato Depth (CC# 77)', 'Vib depth'],
			['Part Vibrato Delay (CC# 78)', 'Vib delay'], ['Part Velocity Sens Offset', 'Vel sens']],
	mixer: [{ pair: [['knob', 'Part Chorus Send Level (CC# 93)', 'CHO'], ['knob', 'Part Reverb Send Level (CC# 91)', 'REV']] }, { knob: ['Part Pan (CC# 10)', 'PAN'] },
		{ list: 'Part Output Assign', labels: (ctx, t) => outputName(ctx, t) },
		// (the MFX the part goes through, where it goes through one (or its patch says); not on a unit with one MFX)
		{ list: 'Part Output MFX Select', follow: 'Part Output Assign', off: (S, at) => !/^(MFX|PATCH)$/.test(S.text(at, 'Part Output Assign')) }],
	editTitle: () => 'Edit the part’s patch or rhythm set',
	// (a part on a GM2 sound, or on none, has no edit buffer)
	idle: (ctx, nm, p) => (nm.gm != null ? `Part ${p + 1} plays the GM2 sound “${nm.gm}”, which has no edit buffer to edit.`
		: `Part ${p + 1} plays nothing: its bank select names no patch or rhythm set. Choose one in PARTS, with its sound’s name.`),
	midiFollows: /^Receive (Channel|MIDI|PORT)/i,
	sections: (ctx, C) => perfSections(ctx, C),
	reserve: (ctx, C) => allParts(ctx).map((i) => `Voice Reserve ${i + 1}`).filter((n) => ctx.map.has(C.id, n) && !ctx.store.param(C, n).absent && !ctx.store.param(C, n).ignored),
	effects: { page: (ctx, X, tab) => effects(ctx, tab), views: (ctx, X, tab) => effectsViews(ctx, tab, tab) },
	read: perfReads,
	// a program or bank change heard on some channels: on the set's own pages the parts on those channels and their
	// sounds' names are read, not the whole set (a part's sound's pages are read whole: null)
	reselect(ctx, tab, X, chans) {
		if ((ctx.state.sub[tab] || '').startsWith(PART))
			return null;
		const parts = allParts(ctx).filter((p) => { const c = ctx.partChannel(p); return c && chans.some((x) => x.port === c.port && x.ch === c.ch); });
		return [...parts.map((p) => X.parts[p]), () => parts.filter((p) => partName(ctx, p).edits).map((p) => ({ at: partName(ctx, p).at, n: 12 }))];
	},
};
export const perfPage = soundPerfPage(XV, 'PERFORMANCE');
export const mtPage = soundPerfPage(XV, 'MULTITIMBRE');

// ------------------------------------------------------------------ the rhythm set

export const rhythmAt = (ctx, part = ctx.part) => rhythmIn(ctx, ctx.tempRhythm(part));
// a rhythm set's leaves in an area that holds one
export function rhythmIn(ctx, at) {
	const c = (n) => ctx.map.child(at, n);
	return {
		at, common: c('Rhythm Common'), mfx: c('Rhythm Common MFX'), chorus: c('Rhythm Common Chorus'), reverb: c('Rhythm Common Reverb'),
		key: (n) => c(`Rhythm Tone (Key # ${n})`),
		// its D Beam, realtime controls and rhythm pattern (the Fantom's)
		controller: ctx.map.block(at.id).entries.some((e) => e.name === 'Rhythm Controller') ? c('Rhythm Controller') : null,
	};
}

// an edit to a wave chosen with others on PALETTE goes to theirs too (its WG, the wave's own; its switch not), as one
// step to undo
function linkWaves(ctx, K) {
	const st = ctx.state, L = st.wavesLinked || [];
	if (L.length < 2)
		return;
	ctx.store.linked = (at, p) => {
		const m = at.base === K.base ? /^WMT(\d) (.+)$/.exec(p.name) : null;
		return m && m[2] !== 'Wave Switch' && L.includes(m[1] - 1) ? L.filter((x) => x !== m[1] - 1).map((x) => [K, `WMT${x + 1} ${m[2]}`]) : null;
	};
}
// what a rhythm set's page reads: the controller where the set's own pages' CONTROLLER chip shows it, the effects with
// the keys they show, the keys' names, the key shown
const RHYTHM_KEYS = range(88).map((i) => i + 21);
function readsRhythm(ctx, sub, R) {
	// (the set's own pages' CONTROLLER chip, under the key strip on the tone page, reads the controller)
	const chip = R.controller && !sub.startsWith(KEY) ? [R.controller] : [];
	if (sub === 'Effects')
		return [R.common, R.mfx, R.chorus, R.reverb, ...chip, ...RHYTHM_KEYS.map((n) => R.key(n))];
	if (sub === 'Controller')
		return [R.common, R.controller, ...RHYTHM_KEYS.map((n) => ({ at: R.key(n), n: 12 }))];
	return [R.common, ...chip, R.key(ctx.state.key), ...RHYTHM_KEYS.map((n) => ({ at: R.key(n), n: 12 }))];
}

// ------------------------------------------------------------------ the effects

// whether a tab's effects are an area of parts' (a performance's, a multitimbre's)
const ofParts = (mode) => mode !== 'PATCH' && mode !== 'RHYTHM';

// the effect blocks a patch, rhythm set or area of parts uses, and where they come from: a performance's MFX A-C,
// chorus and reverb are its own (PERFORM) or a part's patch's
function fxBlocks(ctx, mode) {
	const S = ctx.store;
	if (!ofParts(mode)) {
		const R = mode === 'RHYTHM' ? rhythmAt(ctx) : patchAt(ctx);
		return { mfx: [{ at: R.mfx, from: null }], chorus: { at: R.chorus, from: null }, reverb: { at: R.reverb, from: null } };
	}
	const X = perfAt(ctx);
	const own = (src, kind, i = 0) => {
		if (!src)
			return { at: kind === 'mfx' && X.mfxs ? X.mfxs[i] : X[kind], from: null };
		const p = src - 1;
		const R = partName(ctx, p).rhythm ? ctx.tempRhythm(p) : ctx.tempPatch(p);
		const pre = partName(ctx, p).rhythm ? 'Rhythm' : 'Patch';
		return { at: ctx.map.child(R, `${pre} Common ${kind === 'mfx' ? 'MFX' : kind === 'chorus' ? 'Chorus' : 'Reverb'}`), from: p };
	};
	const has = (n) => ctx.map.has(X.common.id, n) && !ctx.map.param(X.common.id, n).absent;
	const mfx = [1, 2, 3].filter((m) => m === 1 || has(`MFX${m} Source`)).map((m) => own(has(`MFX${m} Source`) ? S.get(X.common, `MFX${m} Source`) : 0, 'mfx', m - 1));
	return { mfx, chorus: own(has('Chorus Source') ? S.get(X.common, 'Chorus Source') : 0, 'chorus'),
		reverb: own(has('Reverb Source') ? S.get(X.common, 'Reverb Source') : 0, 'reverb') };
}

function fxSourceReads(ctx, tab) {
	const B = fxBlocks(ctx, tab);
	return [...B.mfx, B.chorus, B.reverb].filter((b) => b.from != null).map((b) => b.at);
}

// the page itself (fx.js), told what this file knows of the unit
const fxKnows = () => ({ outputs: outputsOf, fxBlocks, ofParts, perfAt, patchAt, rhythmAt, partName, isMulti, allParts, openMixer, mfxName, SPLIT_KEYS });
function effects(ctx, mode) {
	return xvEffectsPage(ctx, mode, fxKnows());
}
// the page's description of its blocks (the checks')
export const effectsOf = (ctx, mode) => xvEffects(ctx, mode, fxKnows());
// EFFECTS with each of its blocks chosen, for the page tours (pagetrees.js, pageshots.js)
function effectsViews(ctx, tab, mode) {
	if (ctx.state.sub[tab] !== 'Effects')
		return [];
	const blocks = xvEffects(ctx, mode, fxKnows()).blocks.filter((b) => b.kind !== 'end');
	// the first MFX's type browser open, all its types and those of one category
	const typed = blocks.find((b) => b.type && b.type.browse);
	return [...blocks.map((b) => ({ name: b.title, show: () => { ctx.state.fxSel = b.id; ctx.render(false); } })),
		...(typed ? [{ name: `${typed.title} types`, show: () => typed.type.browse() },
			{ name: `${typed.title} types in Delay`, show: () => typed.type.browse({ cat: 1 }) }] : [])];
}
