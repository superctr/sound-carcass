// The pages.  A page is { nav, build(ctx) -> widgets (ui.js), reads(ctx) -> leaves to fetch from the unit }.  Most rows
// are the map's own parameters picked by name, so whatever the manual lists is editable; envelopes, the mixer,
// the key ranges, the rhythm keys and the structures are drawn.
//
// What a page edits is the patch mode's temporary patch or rhythm set, or, under a performance's PART pages,
// that part's (ctx.part).

import { h, section, num, select, toggle, knob, fader, hslider, auto, nameField, envelope, waveSource, waveField, tri, cell, band, line, stack, lfoPlot, filterGraph, biasPlot, rangeBar, grow, live, picture, watchStore, watchSignal, signal, heldNote, holdHandlers, PREVIEW_MS, activity } from './ui.js';
import { noteName, toAddr } from './map.js';
import { slotLabel } from './library.js';
import { soundPicker } from './soundbrowser.js';
import { xvEffects, xvEffectsPage } from './fx_xv.js';
import { systemControls } from './system.js';
import { view } from './view.js';
import { channel, editing } from './unit.js';
import { readPartials } from './fw/partials.js';
import { strips, copyStrip, bare, across, curvePick, mixerBox } from './strips.js';
import { soundHead, soundTools } from './head.js';
import { partsBank as partsIn, structSteps, kit } from './tonekit.js';
import { xvTone, xvPatch, toneChips, toneOf, toneSub, TONE_BLOCKS, xvRhythmWave, xvKey, xvRhythmSet, xvController, setChips, keyChips, keyStripTakers, waveSub, waveOf, KEY_BLOCKS } from './tone_xv.js';
import { PART, KEY, tabOf, openPart, partsFrame, partList, midiTable, splitsTable, keysFrame, muteSolo, toneTable, setTab, partBoxes, partsViews } from './parts.js';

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

// a tab as the machine names it (machine.modeNames: the Studio Canvases' NATIVE for PERFORMANCE), and what it calls
// the things the pages name (machine.words: the SC-880's, the Studio Canvases' multitimbre)
export const modeName = (ctx, m) => (ctx.machine.modeNames || {})[m] || m;
export const word = (ctx, w) => (ctx.machine.words || {})[w] ?? w;
// an MFX among several: an XV's MFX A-C, a Studio Canvas's MFX1-3 (machine.mfxNumbered)
const mfxName = (ctx, i, n) => (n < 2 ? 'MFX' : ctx.machine.mfxNumbered ? `MFX${i + 1}` : `MFX ${'ABC'[i]}`);
// a tone's wave group type, where its map has one (a Studio Canvas's waves are a group ID's alone)
const groupType = (ctx, at, pre) => (ctx.map.has(at.id, `${pre}Wave Group Type`) ? `${pre}Wave Group Type` : null);
export const range = (n) => Array.from({ length: n }, (_, i) => i);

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

// The tones of a patch as vertical strips: a tone a column, its head holding its switch (as the unit hears it) and
// LINK, marking it for editing together: an edit to a marked tone goes to every marked tone.  A tone's name dragged
// onto another copies its parameters there, this tab's or all.
// sw: get(t) a tone's switch, node(t) its control; rows: [[heading, tools, (tone's leaf, its number) => [[control,
// columns, left]...]]]
export function toneStrips(ctx, tones, sw, rows, label = (t) => `TONE ${t + 1}`) {
	const st = ctx.state;
	const items = tones.map((_, t) => {
		const linked = st.linked.includes(t);
		return { label: label(t), sw: sw.node ? sw.node(t) : null, on: !!sw.get(t), linked,
			pick: () => { st.linked = linked ? st.linked.filter((x) => x !== t) : [...st.linked, t].sort(); ctx.render(); } };
	});
	const all = (a, b) => ctx.map.block(tones[a].id).params.map((p) => [[tones[a], p.name], [tones[b], p.name]]);
	return strips(items, rows.filter(Boolean).map(([head, tools, f]) => [head, tools, (i) => f(tones[i], i)]),
		{ store: ctx.store, word: 'tone', copy: (a, b, shown) => copyStrip(ctx.store, a, b, shown, all, label) });
}
// a row of one picture across each strip, its view switch (where it has one) in the row's heading
export function picRow(head, ats, graph) {
	const g = ats.map(graph);
	return [head, bare(g[0])[1], (at, i) => [[bare(g[i])[0], 4]]];
}

// an edit to a marked tone goes to the other marked tones too, as one step to undo
export function linkTones(ctx, tones) {
	const st = ctx.state;
	if (st.linked.length < 2)
		return;
	ctx.store.linked = (at) => {
		const t = tones.findIndex((x) => x.base === at.base);
		return t >= 0 && st.linked.includes(t) ? st.linked.filter((x) => x !== t).map((x) => tones[x]) : null;
	};
}

// a pair's structure drawn small beside its type (structSteps, tonekit.js): a column a block, the first tone's line,
// the join's and the second's
function drawStructure(g, type, a) {
	const T = structSteps(type);
	const bw = 34, bh = 18, Y = { 1: 8, 2: 54, 0: 31 };
	const X = (c) => 16 + c * 44;
	const C = { WG: 'wg', TVF: 'tvf', TVA: 'tva', B: 'booster', R: 'ring' };
	const node = ({ c, line, t }) => {
		const n = { x: X(c), y: Y[line], t };
		if (t === 'mix') {
			g.circle(n.x + bw / 2, n.y + bh / 2, 3.5, { fill: 'green' });
			n.l = n.x + bw / 2 - 3; n.r = n.x + bw / 2 + 3;
		} else {
			g.rect(n.x, n.y, bw, bh, { rx: 3, fill: C[t] });
			g.text(n.x + bw / 2, n.y + 13, t, { anchor: 'middle', fill: 'white', size: 10, weight: 'bold' });
			n.l = n.x; n.r = n.x + bw;
		}
		return n;
	};
	const wire = (p, q) => g.line(p.r, p.y + bh / 2, q.l, q.y + bh / 2, { stroke: 'green', width: 1.6 });
	g.text(0, Y[1] + 13, String(a), { fill: 'dim', size: 11 });
	g.text(0, Y[2] + 13, String(a + 1), { fill: 'dim', size: 11 });
	const drawn = [];
	for (const [k, i, j] of T.steps)
		if (k === 'n')
			drawn[i] = node(T.nodes[i]);
		else
			wire(drawn[i], drawn[j]);
}

// the two pairs' structures, drawn again whenever a type changes
export function structure(ctx, at, names) {
	const S = ctx.store;
	const pair = (a) => {
		const svg = picture({ w: 320, h: 80, cls: 'struct', watch: watchStore(S, at, (q) => !q || q.name === names.type(a)),
			draw: (g) => drawStructure(g, S.get(at, names.type(a)) + 1, a) });
		return cell(`Tones ${a} \u00b7 ${a + 1}`, stack(auto(S, at, names.type(a), { label: 'Type' }), auto(S, at, names.boost(a), { label: 'Booster', cols: 4 })), h('div', {}, svg));
	};
	return band('STRUCTURE', pair(1), pair(3), names.extra ? cell('Velocity', names.extra()) : null);
}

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

// the tones' switches: a switch thrown dims or lights its strip
function switches(ctx, P) {
	const S = ctx.store;
	S.bind(P.tmt, (q) => { if (q && /Tone Switch$/.test(q.name)) ctx.render(); });
	return {
		get: (t) => S.get(P.tmt, `TMT${t + 1} Tone Switch`),
		node: (t) => toggle(S, P.tmt, `TMT${t + 1} Tone Switch`, { label: '' }),
	};
}
const tonesOf = (ctx, P, rows) => [toneStrips(ctx, P.tones, switches(ctx, P), rows)];

const env = (ctx, at, kind, o) => {
	const T = [1, 2, 3, 4].map((i) => `${kind} Env Time ${i}`);
	const L = [0, 1, 2, 3, 4].map((i) => `${kind} Env Level ${i}`).map((n) => (ctx.map.block(at.id).byName[n] ? n : null));
	return envelope(ctx.store, at, T, L, o);
};

const xvStructure = (ctx, P) => structure(ctx, P.tmt, {
	type: (a) => `Structure Type ${a} & ${a + 1}`, boost: (a) => `Booster ${a} & ${a + 1}`,
	extra: () => auto(ctx.store, P.tmt, 'TMT Velocity Control', { label: 'Control' }),
});

const curve = (ctx, at, name, label = 'Curve', o = {}) => curvePick(ctx.store, at, name, ctx.curves.velocity, { label, ...o });
const filterNames = { type: 'TVF Filter Type', cutoff: 'TVF Cutoff Frequency', resonance: 'TVF Resonance', keyfollow: 'TVF Cutoff Keyfollow' };
const filterOf = (ctx, at, o = {}) => filterGraph(ctx.store, at, filterNames, { rate: ctx.map.model === 'XV-3080' ? 32000 : 44100, feedback: ctx.curves.resonance, ...o });

const PATCH_PAGES = {
	Common: (ctx, P) => {
		const S = ctx.store, C = P.common;
		const k = (n, label, o = {}) => knob(S, C, n, { label, ...o });
		return [
			soundHead(ctx, 'PATCHES', 'PATCH', stack(nameField(S, C, 'Name'), select(S, C, 'Patch Category', { label: 'Category' }))),
			band('MASTER',
				cell('Output', k('Patch Level', 'LEVEL'), k('Patch Pan', 'PAN')),
				cell('Tune', k('Octave Shift', 'OCTAVE'), k('Patch Coarse Tune', 'COARSE'), k('Patch Fine Tune', 'FINE'),
					auto(S, C, 'Stretch Tune Depth', { label: 'Stretch' })),
				cell('Bend range', k('Pitch Bend Range Up', 'UP'), k('Pitch Bend Range Down', 'DOWN')),
				cell('Voice', auto(S, C, 'Patch Priority', { label: 'Priority' }), k('Analog Feel', 'ANALOG FEEL'),
					auto(S, C, 'Tone Type', { label: 'Tone type' }))),
			band('PLAY',
				cell('Mono', auto(S, C, 'Mono/Poly', { label: 'Mono / poly' }), toggle(S, C, 'Legato Switch', { label: 'Legato' }),
					toggle(S, C, 'Legato Retrigger', { label: 'Retrigger' })),
				cell('Portamento', toggle(S, C, 'Portamento Switch', { label: 'On' }), auto(S, C, 'Portamento Mode', { label: 'Mode' }),
					auto(S, C, 'Portamento Type', { label: 'Type' }), auto(S, C, 'Portamento Start', { label: 'Start' }), k('Portamento Time', 'TIME')),
				cell('Tempo', auto(S, C, 'Patch Clock Source', { label: 'Clock' }), k('Patch Tempo', 'TEMPO'), toggle(S, C, 'One Shot Mode', { label: 'One shot' }))),
			// (a Studio Canvas's patch vibrato)
			ctx.map.has(C.id, 'Vibrato Rate') ? band('VIBRATO',
				cell('Vibrato', select(S, C, 'Vibrato Form', { label: 'Form' }), k('Vibrato Rate', 'RATE'), k('Vibrato Delay Time', 'DELAY'), k('Vibrato Fade Time', 'FADE')),
				cell('Depth', k('Vibrato Pitch Depth', 'PITCH'), k('Vibrato TVF Depth', 'TVF'), k('Vibrato TVA Depth', 'TVA'))) : null,
			band('OFFSETS',
				cell('All tones', ['Cutoff', 'Resonance', 'Attack Time', 'Release Time', 'Velocity Sens'].map((n) =>
					k(`${n} Offset`, n.replace(' Time', '').toUpperCase())))),
			isMulti(ctx, P) ? null : xvStructure(ctx, P),
		];
	},
	Splits: (ctx, P) => splits(ctx, P),
	Ranges: (ctx, P) => ranges(ctx, P),
	'WG \u00b7 Pitch': (ctx, P) => {
		const S = ctx.store, k = (at, n, label) => [knob(S, at, n, { label })];
		return tonesOf(ctx, P, [
			['Wave', null, (at) => [[stack(waveSource(S, at, groupType(ctx, at, ''), 'Wave Group ID', ctx.waveGroups()),
				waveField(S, at, groupType(ctx, at, ''), 'Wave Group ID', 'Wave Number L (Mono)', ctx, { label: 'L (mono)' }),
				waveField(S, at, groupType(ctx, at, ''), 'Wave Group ID', 'Wave Number R', ctx, { label: 'R' })), 3, true],
			[auto(S, at, 'Wave Gain', { label: 'Gain' })]]],
			['FXM \u00b7 Sync', null, (at) => [[toggle(S, at, 'Wave FXM Switch', { label: 'FXM' })], [auto(S, at, 'Wave FXM Color', { label: 'Color' })],
				k(at, 'Wave FXM Depth', 'Depth'), [toggle(S, at, 'Wave Tempo Sync', { label: 'Tempo' })]]],
			['Tune', null, (at) => [k(at, 'Tone Coarse Tune', 'Coarse'), k(at, 'Tone Fine Tune', 'Fine'), k(at, 'Tone Random Pitch Depth', 'Random'),
				k(at, 'Wave Pitch Keyfollow', 'Keyfollow')]],
			['Pitch envelope', null, (at) => [k(at, 'Pitch Env Depth', 'Depth'), k(at, 'Pitch Env Velocity Sens', 'Velocity'), k(at, 'Pitch Env Time Keyfollow', 'Time KF')]],
			['Time velocity', null, (at) => [k(at, 'Pitch Env Time 1 Velocity Sens', 'T1 vel'), k(at, 'Pitch Env Time 4 Velocity Sens', 'T4 vel')]],
			picRow('Envelope curve', P.tones, (at) => env(ctx, at, 'Pitch', { color: 'accent', w: across() })),
		]);
	},
	TVF: (ctx, P) => {
		const S = ctx.store, k = (at, n, label) => [knob(S, at, n, { label })];
		return tonesOf(ctx, P, [
			['Filter', null, (at) => [[auto(S, at, 'TVF Filter Type', { label: 'Type' }), 2], k(at, 'TVF Cutoff Frequency', 'Cutoff'), k(at, 'TVF Resonance', 'Resonance')]],
			picRow('Frequency response', P.tones, (at) => filterOf(ctx, at, { w: across() })),
			['Cutoff', null, (at) => [k(at, 'TVF Cutoff Keyfollow', 'Keyfollow'), [curve(ctx, at, 'TVF Cutoff Velocity Curve', 'Vel curve')],
				k(at, 'TVF Cutoff Velocity Sens', 'Vel sens'), k(at, 'TVF Resonance Velocity Sens', 'Res vel')]],
			['Envelope', null, (at) => [k(at, 'TVF Env Depth', 'Depth'), [curve(ctx, at, 'TVF Env Velocity Curve', 'Vel curve')],
				k(at, 'TVF Env Velocity Sens', 'Vel depth'), k(at, 'TVF Env Time Keyfollow', 'Time KF')]],
			['Time velocity', null, (at) => [k(at, 'TVF Env Time 1 Velocity Sens', 'T1 vel'), k(at, 'TVF Env Time 4 Velocity Sens', 'T4 vel')]],
			picRow('Envelope curve', P.tones, (at) => env(ctx, at, 'TVF', { w: across() })),
		]);
	},
	TVA: (ctx, P) => {
		const S = ctx.store, k = (at, n, label) => [knob(S, at, n, { label })];
		return tonesOf(ctx, P, [
			['Level', null, (at) => [k(at, 'Tone Level', 'Level'), [curve(ctx, at, 'TVA Level Velocity Curve', 'Vel curve')], k(at, 'TVA Level Velocity Sens', 'Velocity')]],
			['Pan', null, (at) => [k(at, 'Tone Pan', 'Pan'), k(at, 'Tone Pan Keyfollow', 'Keyfollow'), k(at, 'Tone Random Pan Depth', 'Random'),
				k(at, 'Tone Alternate Pan Depth', 'Alternate')]],
			['Bias', null, (at) => [k(at, 'Bias Level', 'Level'), [num(S, at, 'Bias Position', { label: 'Point', w: 52 })],
				[auto(S, at, 'Bias Direction', { label: 'Direction' }), 2]]],
			picRow('Bias curve', P.tones, (at) => biasPlot(S, at, { w: across(), h: 84 })),
			['Envelope', null, (at) => [k(at, 'TVA Env Time 1 Velocity Sens', 'T1 vel'), k(at, 'TVA Env Time 4 Velocity Sens', 'T4 vel'), k(at, 'TVA Env Time Keyfollow', 'Time KF')]],
			picRow('Envelope curve', P.tones, (at) => env(ctx, at, 'TVA', { color: 'green', w: across() })),
		]);
	},
	LFO: (ctx, P) => {
		const S = ctx.store;
		return tonesOf(ctx, P, [1, 2].flatMap((n) => {
			const L = `LFO${n} `, k = (at, x, label) => [knob(S, at, L + x, { label })];
			return [
				[`LFO ${n}`, null, (at) => [[select(S, at, L + 'Wave Form', { label: 'Form', w: 60 })], [toggle(S, at, L + 'Key Trigger', { label: 'Key sync' })],
					k(at, 'Rate', 'Rate'), k(at, 'Rate Detune', 'Detune')]],
				[`LFO ${n} offset`, null, (at) => [[auto(S, at, L + 'Offset', { label: '', cols: 5 }), 4]]],
				picRow(`LFO ${n} waveform`, P.tones, (at) => lfoPlot(S, at, L, { w: across(), h: 96, color: n === 1 ? 'accent' : 'orange' })),
				[`LFO ${n} delay \u00b7 fade`, null, (at) => [k(at, 'Delay Time', 'Delay'), k(at, 'Delay Time Keyfollow', 'Delay KF'),
					[auto(S, at, L + 'Fade Mode', { label: 'Fade' })], k(at, 'Fade Time', 'Fade time')]],
				[`LFO ${n} depth`, null, (at) => [k(at, 'Pitch Depth', 'Pitch'), k(at, 'TVF Depth', 'TVF'), k(at, 'TVA Depth', 'TVA'), k(at, 'Pan Depth', 'Pan')]],
			];
		}));
	},
	'Control Switch': (ctx, P) => {
		const S = ctx.store;
		return tonesOf(ctx, P, [
			['Receive', null, (at) => [[toggle(S, at, 'Tone Receive Bender', { label: 'Bender' })], [toggle(S, at, 'Tone Receive Expression', { label: 'Expression' })],
				[toggle(S, at, 'Tone Receive Hold-1', { label: 'Hold-1' })], [toggle(S, at, 'Tone Redamper Switch', { label: 'Redamper' })]]],
			['Modes', null, (at) => [[auto(S, at, 'Tone Receive Pan Mode', { label: 'Pan' }), 2], [auto(S, at, 'Tone Env Mode', { label: 'Envelope' }), 2]]],
			['Delay', null, (at) => [[select(S, at, 'Tone Delay Mode', { label: 'Mode' }), 3, true], [knob(S, at, 'Tone Delay Time', { label: 'Time' })]]],
		]);
	},
	'Matrix Control': (ctx, P) => [systemControls(ctx), ...matrix(ctx, P)],
	Controller: (ctx, P) => controllerBands(ctx, P.controller),
	Effects: (ctx, P) => effects(ctx, 'PATCH'),
};

// Matrix control as Roland's own editor lays it out: a row a control, its source at the left, then its four
// destinations, each with how far it goes and which tones it reaches (OFF, ON or reversed, a switch a tone).
function matrix(ctx, P) {
	const S = ctx.store;
	return range(4).map((m) => {
		const c = m + 1;
		return h('div', { class: 'section matrix' },
			h('div', { class: 'src' }, h('b', {}, `MATRIX CONTROL ${c}`),
				select(S, P.common, `Matrix Control ${c} Source`, { label: 'Source' })),
			range(4).map((d) => h('div', { class: 'dest' },
				select(S, P.common, `Matrix Control ${c} Destination ${d + 1}`, { label: `Destination ${d + 1}` }),
				h('div', { class: 'grid', style: { alignItems: 'flex-end', gap: '6px' } },
					range(4).map((t) => tri(S, P.tones[t], `Tone Control ${c} Switch ${d + 1}`, { label: `T${t + 1}`, title: `Tone ${t + 1}` })),
					knob(S, P.common, `Matrix Control ${c} Sens ${d + 1}`, { label: 'SENS', size: 13 })))));
	});
}

function ranges(ctx, P) {
	const S = ctx.store;
	const bar = (t, kind) => rangeBar(S, P.tmt, {
		lower: `TMT${t} ${kind} Range Lower`, upper: `TMT${t} ${kind} Range Upper`,
		fadeLower: `TMT${t} ${kind} Fade Width Lower`, fadeUpper: `TMT${t} ${kind} Fade Width Upper`,
	}, { color: kind === 'Keyboard' ? null : 'green88' });
	const n = (t, x, label) => [num(S, P.tmt, `TMT${t} ${x}`, { label, w: 44 })];
	const values = (kind) => (at, i) => [n(i + 1, `${kind} Range Lower`, 'Lower'), n(i + 1, `${kind} Range Upper`, 'Upper'),
		n(i + 1, `${kind} Fade Width Lower`, 'Fade lo'), n(i + 1, `${kind} Fade Width Upper`, 'Fade hi')];
	return tonesOf(ctx, P, [
		['Keyboard', null, values('Keyboard')],
		['Keyboard range', null, (at, i) => [[bar(i + 1, 'Keyboard'), 4]]],
		['Velocity', null, values('Velocity')],
		['Velocity range', null, (at, i) => [[bar(i + 1, 'Velocity'), 4]]],
	]);
}

// ------------------------------------------------------------------ a Multi-Partial Patch's split keys

// The 88 keys at once, as the panel never shows them: their partials as runs over the keys, and a list of the runs.
// A press on the keys chooses one, shift extends the choice, a drag chooses the keys it crosses; a run chosen by a
// press on it or its row.  A run's edge dragged moves the split: the keys it passes take every setting of the run
// that grows.  An edit on the right goes to every chosen key, as one step to undo.
const SPLIT_KEYS = range(88).map((i) => i + 21);
const isBlack = (n) => [1, 3, 6, 8, 10].includes(n % 12);
const partialName = (ctx, n) => (n && ctx.partials ? ctx.partials.get(n) || '' : '');
const partialText = (ctx, n) => (n ? `${String(n).padStart(4, '0')} ${partialName(ctx, n)}`.trim() : 'OFF');
const splitChanged = signal();

function splitSel(ctx) {
	const [a, b] = ctx.state.splitSel || [60, 60];
	return [Math.min(a, b), Math.max(a, b)];
}

function chooseKeys(ctx, a, b) {
	ctx.state.splitSel = [a, b];
	splitChanged.emit();
}

// the keys' runs: neighbours on one partial
function splitRuns(ctx, P) {
	const S = ctx.store, runs = [];
	for (const n of SPLIT_KEYS) {
		const v = S.get(P.key(n), 'Partial Number'), last = runs[runs.length - 1];
		if (last && last.v === v)
			last.hi = n;
		else
			runs.push({ lo: n, hi: n, v });
	}
	return runs;
}

// every setting of one key given to others, the chosen keys' link put aside
function copyKey(ctx, P, from, to) {
	const S = ctx.store, was = S.linked, ps = ctx.map.block(P.key(from).id).params;
	S.linked = null;
	try {
		S.group(() => to.forEach((n) => ps.forEach((p) => S.set(P.key(n), p.name, S.get(P.key(from), p.name)))));
	} finally {
		S.linked = was;
	}
}

// the runs over the keys: a semitone a column, the runs above, the keys below
function splitMap(ctx, P) {
	const S = ctx.store, st = ctx.state;
	const H = 76, RH = 30, KY = RH + 2;
	const keyAt = (x, W) => 21 + Math.max(0, Math.min(87, Math.floor((x / W) * 88)));
	let anchor = splitSel(ctx)[0];
	const draw = (g, W) => {
		const cw = W / 88, X = (n) => (n - 21) * cw;
		const [lo, hi] = splitSel(ctx);
		g.rect(0, 0, W, H, { rx: 3, fill: 'well' });
		const runs = splitRuns(ctx, P);
		let shade = 0;
		runs.forEach((r) => {
			if (!r.v)
				return;
			const x = X(r.lo), w = (r.hi - r.lo + 1) * cw, fill = shade++ % 2 ? 'green' : 'accent';
			const pick = { click: () => { anchor = r.lo; chooseKeys(ctx, r.lo, r.hi); ctx.render(); } };
			g.rect(x + 0.5, 2, w - 1, RH - 4, { rx: 3, fill, opacity: 0.8, cursor: 'pointer' }).on = pick;
			const name = partialName(ctx, r.v), room = Math.floor((w - 8) / 6.4);
			const label = room >= 6 && name ? `${r.v} ${name}` : String(r.v);
			if (room >= 1)
				g.text(x + 4, RH - 9, label.length > room ? label.slice(0, Math.max(room, 0)) : label, { fill: 'white', size: 10.5, cursor: 'pointer' }).on = pick;
		});
		// the edge between two runs, dragged
		runs.slice(1).forEach((r, i) => {
			const left = runs[i];
			let at = r.lo;
			g.rect(X(r.lo) - 3, 0, 6, RH, { rx: 2, fill: 'white', opacity: 0.85, cursor: 'ew-resize' }).on = {
				down: () => true,
				move: (e) => {
					// a run keeps its last key; a gap (no partial) can be closed
					const t = Math.max(left.lo + (left.v ? 1 : 0), Math.min(r.hi + (r.v ? 0 : 1), Math.round((e.x / W) * 88) + 21));
					if (t > at)
						copyKey(ctx, P, at - 1, range(t - at).map((k) => at + k));
					else if (t < at)
						copyKey(ctx, P, at, range(at - t).map((k) => t + k));
					// the chosen keys' end on the edge goes with it
					const [lo, hi] = splitSel(ctx);
					if (t !== at && (lo === at || hi === at - 1)) {
						let nlo = lo === at ? t : lo, nhi = hi === at - 1 ? t - 1 : hi;
						// an edge dragged past the chosen keys' other end leaves the one key beside it
						if (nlo > nhi)
							[nlo, nhi] = lo === at ? [nlo, nlo] : [nhi, nhi];
						nlo = Math.max(21, Math.min(108, nlo));
						nhi = Math.max(21, Math.min(108, nhi));
						anchor = nlo;
						chooseKeys(ctx, nlo, nhi);
					}
					at = t;
				},
				up: () => ctx.render(),
			};
		});
		// a white key reaches under half of each black neighbour, the black keys drawn over them
		for (const n of SPLIT_KEYS.filter((x) => !isBlack(x))) {
			const a = X(n) - (n > 21 && isBlack(n - 1) ? cw / 2 : 0), z = X(n + 1) + (n < 108 && isBlack(n + 1) ? cw / 2 : 0);
			g.rect(a + 0.5, KY, z - a - 1, H - KY - 2, { rx: 1.5, fill: 'key' });
			if (n % 12 === 0 && z - a > 14)
				g.text(a + 2, H - 5, noteName(n), { fill: 'ink', size: 8.5 });
		}
		for (const n of SPLIT_KEYS.filter(isBlack))
			g.rect(X(n) + 0.5, KY, cw - 1, (H - KY) * 0.6, { rx: 1.5, fill: 'key-black' });
		g.rect(X(lo), 0.5, (hi - lo + 1) * cw, H - 1, { rx: 3, fill: 'none', stroke: 'orange', width: 2 });
		g.rect(0, KY, W, H - KY, { fill: '#00000000', cursor: 'pointer' }).on = {
			down: (e) => {
				const n = keyAt(e.x, W);
				if (!e.shiftKey)
					anchor = n;
				chooseKeys(ctx, anchor, n);
				ctx.audition(n);
				return true;
			},
			move: (e) => chooseKeys(ctx, anchor, keyAt(e.x, W)),
			up: () => ctx.render(),
		};
	};
	return picture({ w: 0, h: H, fill: true, cls: 'splitmap', draw,
		watch: [watchSignal(splitChanged), ...SPLIT_KEYS.map((n) => watchStore(S, P.key(n)))] });
}

// The partials the sample memory holds, to choose one for the chosen keys: as the wave browser, a press chooses and
// plays the chosen keys' middle, a double-click chooses and closes
const partialFilter = { text: '' };
function partialBrowser(ctx, cur, key, onPick) {
	const hold = heldNote(ctx.midi);
	let pressed = false;
	const build = () => {
		const f = partialFilter.text.trim().toLowerCase();
		const rows = [[0, 'OFF'], ...(ctx.partials ? [...ctx.partials] : [])]
			.filter(([k, n]) => !f || n.toLowerCase().includes(f) || String(k) === f);
		return [h('h3', {}, 'Partial'),
			ctx.partials ? null : h('div', { class: 'hint' }, 'The partials’ names are read from an emulated unit’s memory; type the partial’s number on the page instead.'),
			h('div', { class: 'grid', style: { margin: '8px 0' } },
				h('input', { type: 'text', placeholder: 'Filter: part of a name, or a number', value: partialFilter.text, spellcheck: 'false', autofocus: true,
					oninput: (e) => { partialFilter.text = e.value; d.update(); } }),
				h('span', { class: 'hint' }, ctx.partials ? `${ctx.partials.size} partials in the sample memory` : '')),
			h('div', { class: 'wavelist' }, rows.map(([k, n]) => h('div', { class: 'it' + (k === cur ? ' sel' : ''), key: String(k), reveal: k === cur && !pressed,
				...holdHandlers(() => { pressed = true; cur = k; onPick(k); hold.press(() => channel(ctx), k ? key : null, PREVIEW_MS); d.update(); }, hold.release),
				ondblclick: () => d.close() }, h('span', { class: 'n' }, k ? String(k).padStart(4, '0') : ''), h('span', {}, n)))),
			h('div', { class: 'grid', style: { marginTop: '10px' } }, h('span', { style: { flex: 1 } }), h('button', { class: 'on', onclick: () => d.close() }, 'Close'))];
	};
	const d = view.dialog(build, { cls: 'wide', onClose: () => hold.stop() });
}

function splits(ctx, P) {
	const S = ctx.store, st = ctx.state;
	const [lo, hi] = splitSel(ctx);
	const K = P.key(lo);
	const chosen = range(hi - lo + 1).map((k) => lo + k);
	// an edit to the first chosen key goes to the others
	S.linked = (at) => (chosen.length > 1 && at.base === K.base ? chosen.slice(1).map((n) => P.key(n)) : null);
	const k = (n, label) => knob(S, K, n, { label });
	const mixed = (name) => chosen.some((n) => S.get(P.key(n), name) !== S.get(K, name));
	const partial = h('div', { class: 'ctl' }, h('label', {}, 'Name'), live(chosen.map((n) => watchStore(S, P.key(n))), () =>
		h('button', { class: 'wavebtn', title: 'Choose the partial in the list of the sample memory’s partials',
			onclick: () => partialBrowser(ctx, S.get(K, 'Partial Number'), Math.round((lo + hi) / 2), (v) => S.set(K, 'Partial Number', v)) },
		(mixed('Partial Number') ? '(several) ' : '') + partialText(ctx, S.get(K, 'Partial Number')))));
	const list = live(SPLIT_KEYS.map((n) => watchStore(S, P.key(n))), () => h('div', { class: 'list' }, splitRuns(ctx, P).map((r) => {
		const sel = r.lo === lo && r.hi === hi;
		const at = P.key(r.lo);
		return h('div', { class: 'k' + (sel ? ' sel' : ''), reveal: sel, onclick: () => { chooseKeys(ctx, r.lo, r.hi); ctx.render(); } },
			h('span', { class: 'nn' }, r.lo === r.hi ? noteName(r.lo) : `${noteName(r.lo)}–${noteName(r.hi)}`),
			h('span', {}, partialText(ctx, r.v)),
			h('span', { class: 'c' }, r.v ? `${S.text(at, 'Assign Type')} · ${S.text(at, 'Split Output Assign')}` : ''));
	})));
	const read = ctx.partials ? `${ctx.partials.size} partials in the sample memory` : 'the partials’ names not read';
	return [
		soundHead(ctx, 'PATCHES', 'PATCH', nameField(S, P.common, 'Name')),
		band('MASTER',
			cell('Voice', auto(S, P.common, 'Tone Type', { label: 'Tone type' })),
			cell('Output', auto(S, P.common, 'Patch Output Assign', { label: 'Patch (TONE: each key’s)' })),
			cell('Sample memory', h('div', { class: 'hint' }, read), h('button', { title: 'Read the keys and the sample memory’s partials again (after a disk load)', onclick: () => ctx.reloadSoon(0) }, 'READ AGAIN'))),
		h('div', { class: 'hint' }, 'On the keys above: press a key, shift-press another for a range, or drag across the keys; press a run for its keys; drag the edge between two runs to move the split.'),
		h('div', { class: 'split' },
			h('div', { class: 'section rkeys sruns' }, h('h3', {}, h('span', {}, 'RUNS')), list),
			h('div', { class: 'pane' },
				band(`KEYS ${lo === hi ? noteName(lo) : `${noteName(lo)}–${noteName(hi)} (${hi - lo + 1})`}`,
					line(cell('Partial', partial, num(S, K, 'Partial Number', { label: 'Number', w: 52 }),
						h('button', { class: 'cool', title: 'Give the chosen keys a partial: a new run over them',
							onclick: () => partialBrowser(ctx, S.get(K, 'Partial Number'), Math.round((lo + hi) / 2), (v) => S.set(K, 'Partial Number', v)) }, 'ASSIGN PARTIAL…')),
						cell('Play', auto(S, K, 'Assign Type', { label: 'Assign' }), auto(S, K, 'Mute Group', { label: 'Mute group' }))),
					line(cell('Output', auto(S, K, 'Split Output Assign', { label: 'Output' }), k('Split Dry Send Level', 'DRY')),
						cell('Sends through the MFX', k('Split Chorus Send Level (MFX)', 'CHO'), k('Split Reverb Send Level (MFX)', 'REV')),
						cell('Sends past the MFX', k('Split Chorus Send Level (non MFX)', 'CHO'), k('Split Reverb Send Level (non MFX)', 'REV')))),
				h('div', { class: 'hint' }, chosen.length > 1
					? 'The controls show the first chosen key; an edit goes to every chosen key. On a USER patch the unit plays the edit once the patch is chosen again.'
					: 'Shift-press another key, or drag across the keys, to edit several at once.')))];
}

// whether a patch is shown as every tone a strip and a block a tab (PALETTE), or a tone at a time (the tone page)
const palette = (ctx) => !!ctx.state.palette;
const toneMode = (ctx, P) => !palette(ctx) && !isMulti(ctx, P);
// the block the tone pages are on: the one shown, else the one last shown
function blockNow(ctx) {
	const T = toneOf((ctx.state.sub[ctx.state.mode] || '').replace(PART, ''));
	return T ? T.block : ctx.state.toneBlock || 'WG';
}
// PARTS, before the banks of a browser that copies part of a sound (tonekit.js partsBank): the other parts of the
// performance or multitimbre, by what each plays; null where the machine has no performance
function partsBank(ctx, kind) {
	let parts;
	try {
		parts = allParts(ctx).filter((p) => p !== ctx.part);
		ctx.partAt(0);
		(kind === 'RHYTHM SETS' ? ctx.tempRhythm : ctx.tempPatch)(0);
	} catch {
		return null;
	}
	return partsIn(ctx, kind, parts, (p) => selText(ctx, ctx.partAt(p)));
}

// what the tone page (tone_xv.js) is told: pre the sub-pages' lead ('Part › ' on a performance's part)
const toneKnows = (ctx, pre) => ({ groupType, filterOf, curve, patchIn: (at) => patchIn(ctx, at), parts: (kind) => partsBank(ctx, kind),
	go: (t, block) => ctx.goto(ctx.state.mode, pre + toneSub(t, block || blockNow(ctx))), goCommon: () => ctx.goto(ctx.state.mode, pre + 'Common'),
	goController: () => ctx.goto(ctx.state.mode, pre + 'Controller') });

// PALETTE thrown: the place shown on the other kind of page, the tone's block on the tab that holds it and back
const TO_PALETTE = { WG: 'WG \u00b7 Pitch', PITCH: 'WG \u00b7 Pitch', TVF: 'TVF', TVA: 'TVA', OUTPUT: 'TVA', 'LFO 1': 'LFO', 'LFO 2': 'LFO', CONTROL: 'Matrix Control' };
const FROM_PALETTE = { Ranges: 'WG', 'WG \u00b7 Pitch': 'WG', TVF: 'TVF', TVA: 'TVA', LFO: 'LFO 1', 'Control Switch': 'WG', 'Matrix Control': 'CONTROL' };
function togglePalette(ctx, pre, sub) {
	ctx.state.palette = !ctx.state.palette;
	ctx.goto(ctx.state.mode, paletteSub(ctx, pre + sub), 'replace');
}
// A sub-page (a part's led by PART) as the kind of page PALETTE now shows has it: a tone's block on the palette's tab
// that holds it and back, a rhythm key's wave's block likewise; the pages' mapSub, for a place in the history kept from
// the other kind (the shell's)
export function paletteSub(ctx, sub) {
	const st = ctx.state, pre = sub.startsWith(PART) ? PART : '', s = sub.slice(pre.length);
	if (s.startsWith(KEY)) {
		const k = s.slice(KEY.length), W = waveOf(k);
		return pre + KEY + (st.palette ? (W ? KEY_TO_PALETTE[W.block] : k) : KEY_FROM_PALETTE[k] ? waveSub(st.waveSel || 0, KEY_FROM_PALETTE[k]) : k);
	}
	const T = toneOf(s);
	return pre + (st.palette ? (T ? TO_PALETTE[T.block] : s) : FROM_PALETTE[s] ? toneSub(st.toneSel || 0, FROM_PALETTE[s]) : s);
}
// the tone page's blocks as its views, on the first tone's page (the tours')
function toneViews(ctx, tab, pre) {
	const s = ctx.state.sub[tab] || '';
	const T = s.startsWith(pre) ? toneOf(s.slice(pre.length)) : null;
	return !T || T.t ? [] : TONE_BLOCKS.filter((b) => b !== T.block).map((b) => ({ name: b, show: () => ctx.goto(tab, pre + toneSub(0, b)) }));
}

function buildPatch(ctx, sub, pre = '') {
	const P = patchAt(ctx);
	const T = toneOf(sub);
	if (T && toneMode(ctx, P)) {
		ctx.state.toneBlock = T.block;
		ctx.state.toneSel = T.t;
		return [xvTone(ctx, P, T.t, T.block, toneKnows(ctx, pre))];
	}
	// the patch's own page, its values as sections; its controller's likewise
	if (sub === 'Common' && toneMode(ctx, P))
		return [xvPatch(ctx, P, toneKnows(ctx, pre))];
	// a Multi-Partial Patch's own page (its tones play no part, PALETTE is not offered)
	if (sub === 'Common' && isMulti(ctx, P))
		return [xvPatch(ctx, P, toneKnows(ctx, pre), true)];
	if (sub === 'Controller' && P.controller && toneMode(ctx, P))
		return [xvController(ctx, P.controller, 'Arpeggio', `${P.at.base}`)];
	linkTones(ctx, P.tones);
	// a page of the other kind of patch (a tone's on a Multi-Partial Patch) is its Common
	if (!patchPageNames(ctx).includes(sub))
		sub = 'Common';
	return (PATCH_PAGES[sub] || PATCH_PAGES.Common)(ctx, P);
}

function readsPatch(ctx, sub) {
	const P = patchAt(ctx);
	if (sub === 'Splits' && P.key)
		return [P.common, ...SPLIT_KEYS.map((n) => P.key(n)), { task: async () => {
			try {
				ctx.partials = await readPartials(ctx.model);
			} catch (e) {
				ctx.partials = null;
			}
		} }];
	// (row 2's CONTROLLER chip on the tone page reads the controller)
	const chip = toneMode(ctx, P) && P.controller ? [P.controller] : [];
	if (sub === 'Effects')
		return [P.common, P.mfx, P.chorus, P.reverb, ...chip, () => (isMulti(ctx, P) ? SPLIT_KEYS.map((n) => P.key(n)) : P.tones)];
	// (on the tone page, with the tones row 2's chips show)
	if (sub === 'Controller')
		return [P.common, P.controller, ...(toneMode(ctx, P) ? [P.tmt, ...P.tones] : [])];
	// the system controls the matrix's System control sources are
	return [P.common, P.tmt, ...P.tones, ...chip, ...(sub === 'Matrix Control' || toneOf(sub) ? [ctx.common] : [])];
}

// whether the map's patches or rhythm sets have a controller block (the Fantom's)
const hasEntry = (ctx, name) => Object.values(ctx.map.blocks).some((b) => (b.entries || []).some((e) => e.name === name));
// a patch's pages, the controller's where it has one; a Multi-Partial Patch's its common, its split keys and its effects
// (the tone page: its own pages, a tone's page a tone at the block shown, its effects)
function patchPageNames(ctx, part = ctx.part) {
	if (isMulti(ctx, patchAt(ctx, part)))
		return ['Common', 'Splits', 'Effects'];
	const all = Object.keys(PATCH_PAGES).filter((k) => k !== 'Splits' && (k !== 'Controller' || hasEntry(ctx, 'Patch Controller')));
	if (palette(ctx))
		return all;
	const b = blockNow(ctx);
	return [...all.filter((k) => k === 'Common' || k === 'Controller'), ...[0, 1, 2, 3].map((t) => toneSub(t, b)), 'Effects'];
}

// a sub-page's label on its tab: the first names the item
export const tabLabel = (sub, first) => (sub === 'Common' ? first : sub.toUpperCase());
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

// A patch's frame: its crumb after `crumbs`, its tabs (their sub-pages led by `pre`: a part's 'Part › '), a
// Multi-Partial Patch's split keys in row 2.  o.part the part it is (null: the patch mode's), o.pos, o.list
// On the tone page row 2 is the patch's chip and its tones', the crumbs end in the tone, and the patch's own pages
// alone have tabs; PALETTE (not on a Multi-Partial Patch) turns it to the other kind of page
function patchFrame(ctx, sub, pre, crumbs, o) {
	const P = patchAt(ctx, o.part), s = sub.slice(pre.length);
	tabOf(ctx).patch = s;
	const multi = isMulti(ctx, P), tones = toneMode(ctx, P), T = tones ? toneOf(s) : null;
	const go = (x) => ctx.goto(ctx.state.mode, pre + x);
	const tone = T ? { name: `Tone ${T.t + 1}`, sub, list: () => [0, 1, 2, 3].map((i) => ({ pos: '', name: `Tone ${i + 1}`, sel: i === T.t, go: () => go(toneSub(i, T.block)) })) } : null;
	return {
		crumbs: [...crumbs, { pos: o.pos, name: ctx.store.name(P.common), sub: pre + 'Common', list: o.list }, tone].filter(Boolean),
		strip: multi ? splitMap(ctx, P) : tones ? toneChips(ctx, P, T ? T.t : null, toneKnows(ctx, pre), s === 'Controller' ? 'CONTROLLER' : 'PATCH') : null,
		// (the controller a chip of row 2 on the tone page)
		tabs: T || (tones && P.controller) ? null : patchPageNames(ctx, o.part).filter((n) => n !== 'Effects' && !toneOf(n)).map((n) => [pre + n, tabLabel(n, 'PATCH')]),
		switches: multi ? null : [{ label: 'PALETTE', on: palette(ctx), title: 'Every tone as a strip, a tab a block', run: () => togglePalette(ctx, pre, s) }],
	};
}

export const patchPage = {
	get nav() { return null; },
	navOf(ctx) { return [['PATCH', patchPageNames(ctx)]]; },
	mapSub: paletteSub,
	over: () => [['Effects', 'EFFECTS']],
	frame(ctx, sub) {
		const F = patchFrame(ctx, sub, '', [], { part: null, pos: posOf(ctx, 'PATCHES') });
		return { ...F, tree: () => [{ d: 0, pos: F.crumbs[0].pos, name: F.crumbs[0].name, sel: true }] };
	},
	build(ctx) { return buildPatch(ctx, ctx.state.sub.PATCH || 'Common', ''); },
	reads(ctx) { return readsPatch(ctx, ctx.state.sub.PATCH || 'Common'); },
	title(ctx) { return ctx.store.name(patchAt(ctx).common); },
	views: (ctx) => [...effectsViews(ctx, 'PATCH', 'PATCH'), ...toneViews(ctx, 'PATCH', '')],
	// the patch's type changed: its pages are the other kind's (an undo names no parameter: the shell's replay sees it)
	edited(ctx, at, p) { if (p && p.name === 'Tone Type') ctx.reloadSoon(); },
};

// ------------------------------------------------------------------ the performance

// the blocks of the area of parts being edited, a performance or a multitimbre (ctx.multi): its common, its effects
// (an XV's one MFX that MFX A-C each take when their source is the performance's own, a multitimbre's MFX1-3 one
// each), its parts, and its MIDI channels (a Studio Canvas's two ports' 16 each), as the map lists them
// (the same leaves whenever it is asked, so kept by map and area: every part's name asks for them)
const perfs = new WeakMap();
export function perfAt(ctx) {
	const kept = perfs.get(ctx.map) || perfs.set(ctx.map, {}).get(ctx.map);
	return kept[ctx.multi] || (kept[ctx.multi] = perfOf(ctx));
}
function perfOf(ctx) {
	const at = ctx.multiAt(), w = ctx.multi;
	const c = (n) => ctx.map.child(at, n);
	const entries = ctx.map.block(at.id).entries;
	const own = entries.filter((e) => / Common MFX\d$/.test(e.name)).map((e) => ({ base: at.base + toAddr(e.addr), id: e.block }));
	const midi = entries.filter((e) => / MIDI \(/.test(e.name));
	const sub = (e) => ({ base: at.base + toAddr(e.addr), id: e.block });
	const controller = entries.find((e) => / Controller$/.test(e.name));
	return {
		at, common: c(`${w} Common`), mfx: own[0] || c(`${w} Common MFX`), mfxs: own.length ? own : null,
		chorus: c(`${w} Common Chorus`), reverb: c(`${w} Common Reverb`),
		parts: range(ctx.map.parts).map((p) => c(`${w} Part (Part ${p + 1})`)),
		midi: midi.map((e) => ({ base: at.base + toAddr(e.addr), id: e.block })),
		// each MIDI block's channel and port, as its entry names them
		midiNames: midi.map((e) => /\((.*)\)$/.exec(e.name)[1]),
		// a performance's keyboard zones, a channel each, and its controllers (the Fantom's)
		zones: entries.filter((e) => / Zone \(/.test(e.name)).map(sub),
		controller: controller ? sub(controller) : null,
	};
}

// a part's bank select as its family names it
export const bankName = (ctx, msb, lsb, pc) => ctx.machine.family.bankName(msb, lsb, pc);

// whether a part plays a rhythm set, the common block that names what it plays, and its name: a GM2 sound's
// (MSB 120 and 121) from the names read at start, since no edit buffer holds it.  Only a part whose bank select
// names a patch or a rhythm set (MSB 86-93) has an edit buffer the unit answers for (`edits`); one that names
// nothing (127, a performance bank) plays nothing.
export function partName(ctx, p) {
	const S = ctx.store, part = perfAt(ctx).parts[p], F = ctx.machine.family;
	const msb = S.get(part, 'Patch Bank Select MSB (CC# 0)');
	// a sound the family names itself (the Fantom's in GS mode, by a GS bank select)
	const own = F.namedSound ? F.namedSound(ctx, p, msb, S.get(part, 'Patch Bank Select LSB (CC# 32)'), S.get(part, 'Patch Program Number (PC)')) : null;
	const rhythm = own ? own.rhythm : F.isRhythm(msb);
	const edits = !own && F.partEdits(msb);
	const at = rhythm ? ctx.map.child(ctx.tempRhythm(p), 'Rhythm Common') : ctx.map.child(ctx.tempPatch(p), 'Patch Common');
	let gm = own ? own.name : null;
	// a GM2 sound named from the names read at start, where no edit buffer holds it
	if (!own && (msb === 120 || msb === 121) && !edits) {
		const g = ((ctx.soundNames || {})[rhythm ? 'RHYTHM SETS' : 'PATCHES'] || {}).GM2;
		const lsb = S.get(part, 'Patch Bank Select LSB (CC# 32)'), pc = S.get(part, 'Patch Program Number (PC)');
		const k = g ? g.sel.findIndex((x) => x[1] === (rhythm ? 0 : lsb) && x[2] === pc) : -1;
		gm = k >= 0 ? g.names[k] : '';
	}
	return { at, rhythm, gm, edits, name: () => (gm != null ? gm : edits ? S.name(at) : '') };
}

// A mixer strip's level beside its channel's expression, and its channel's pitch bend below (channels.js): the
// channel the one the part takes, and drawn again when that changes
export function levels(ctx, p, at, level, rx) {
	const S = ctx.store;
	return live(watchStore(S, at, (q) => !q || rx.test(q.name)), () => {
		const C = ctx.channels, cat = ctx.partChannel(p);
		const heard = cat.port ? ' (MIDI IN B: shown as heard, the editor plays MIDI IN A)' : '';
		return h('div', { class: 'levels' }, h('div', { class: 'grow' }, h('div', { class: 'pair' },
			fader(S, at, level, { label: 'Vol', h: 80, fill: true }), fader(C, cat, 'Expression', { label: 'Exp', h: 80, fill: true, color: 'green-dim' }),
			activity(C, cat))),
		hslider(C, cat, 'Bend', { label: '', w: 80, spring: 8192, title: `Pitch bend, channel ${cat.ch + 1}${heard}` }));
	});
}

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

const PERF_PAGES = {
	// the set's own values as sections in a row (tonepage.js), over its parts' rows: its name with COPY FROM… and INIT,
	// the modes the multitimbre plays in where it has several (the Fantom's MULTI and GM modes), MASTER, and each part's
	// voice reserve as a bar
	Common: (ctx, X, tab) => {
		const S = ctx.store, C = X.common, F = ctx.machine.family;
		const { has, L, T, G } = kit(ctx);
		const kind = ctx.multi === 'Multitimbre' ? 'MULTITIMBRES' : 'PERFORMANCES';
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
		return setTab(ctx, tab, partsOf(ctx, tab, X), { key: `perfown:${ctx.machine.id}:${tab}`, shown: `${tab}:${S.name(C)}`, title: ctx.multi.toUpperCase(),
			name: { node: nameField(S, C, 'Name'), cols: 3, h: 50 }, tools: soundTools(ctx, kind), sections: [modes, master],
			reserve: { S, at: C, names: allParts(ctx).map((i) => `Voice Reserve ${i + 1}`).filter((n) => has(C, n)) } });
	},
	Parts: (ctx, X, tab) => partList(ctx, tab, partsOf(ctx, tab, X)),
	Tone: (ctx, X, tab) => toneTable(ctx, partsOf(ctx, tab, X)),
	// the parts as the mixer's strips, a hundred pixels each, their faders as tall as the pane leaves them
	Mixer: (ctx, X, tab) => {
		const S = ctx.store, st = ctx.state, D = partsOf(ctx, tab, X);
		const strips = allParts(ctx).map((p) => {
			const at = X.parts[p];
			const nm = partName(ctx, p);
			const b = partBank(ctx, at);
			const name = live(watchStore(S, nm.at), () => h('div', { class: 'pname', title: 'Click to choose what the part plays',
				onclick: (e) => { e.stopPropagation(); st.part = p; soundPicker(ctx, p); } },
			h('small', { class: nm.rhythm ? 'rhy' : '' }, `${b.kind} ${b.text}`), nm.name() || '—'));
			const edit = h('button', { title: 'Edit the part’s patch or rhythm set', onclick: (e) => { e.stopPropagation(); partsOf(ctx, tab, X).edit(p); } }, 'EDIT');
			const part = h('button', { title: 'PARTS, this part’s row open', onclick: (e) => { e.stopPropagation(); openPart(ctx, tab, p); } }, 'PART');
			return h('div', { class: 'strip' + (st.part === p ? ' sel' : ''), reveal: st.revealPart === p ? 'x' : false,
				onclick: () => { st.revealPart = null; if (st.part !== p) { st.part = p; ctx.render(); } } },
				h('div', { class: 'head' }, `PART ${p + 1}`), name,
				select(S, at, 'Receive Channel', { label: '', labels: (t) => `Channel ${t}` }),
				h('div', { class: 'grid opt', style: { gap: '2px', justifyContent: 'center' } },
					knob(S, at, 'Part Chorus Send Level (CC# 93)', { label: 'CHO', size: 11, value: false }),
					knob(S, at, 'Part Reverb Send Level (CC# 91)', { label: 'REV', size: 11, value: false })),
				h('div', { class: 'opt' }, knob(S, at, 'Part Pan (CC# 10)', { label: 'PAN', size: 12 })),
				select(S, at, 'Part Output Assign', { label: '', labels: (t) => outputName(ctx, t) }),
				// the MFX the part goes through, where it goes through one (or its patch says); not on a unit with one MFX
				S.param(at, 'Part Output MFX Select').absent ? null : live(watchStore(S, at, (q) => !q || q.name === 'Part Output Assign'),
					() => select(S, at, 'Part Output MFX Select', { label: '', disabled: !/^(MFX|PATCH)$/.test(S.text(at, 'Part Output Assign')) })),
				levels(ctx, p, at, 'Part Level (CC# 7)', /^Receive (Channel|MIDI)/),
				muteSolo(ctx, D, p), h('div', { class: 'eb' }, part, edit));
		});
		return [mixerBox(strips)];
	},
	Splits: (ctx, X, tab) => splitsTable(ctx, partsOf(ctx, tab, X)),
	// the keyboard's zones: each sends what is played in its range on its channel, to the parts that take that
	// channel (Internal) and to MIDI OUT (External) with a bank select, program, level and pan of its own
	Zones: (ctx, X) => {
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
	},
	MIDI: (ctx, X, tab) => {
		// a channel chosen anew: the row shows that channel's filters
		X.parts.forEach((at) => ctx.store.bind(at, (q) => { if (q && /^Receive (Channel|MIDI|PORT)/i.test(q.name)) ctx.render(); }));
		return midiTable(ctx, partsOf(ctx, tab, X));
	},
	Controller: (ctx, X) => controllerBands(ctx, X.controller),
	Effects: () => null,
};
// the pages a unit has only where its map has what they show
const PERF_WHEN = { Zones: (ctx) => perfAt(ctx).zones.length > 0, Controller: (ctx) => !!perfAt(ctx).controller,
	Splits: (ctx) => ctx.map.has(perfAt(ctx).parts[0].id, 'Keyboard Range Lower') };
const PERF_ORDER = ['Common', 'Parts', 'Tone', 'MIDI', 'Splits', 'Zones', 'Controller', 'Mixer', 'Effects'];
const perfPageNames = (ctx) => PERF_ORDER.filter((k) => PERF_PAGES[k] && (!PERF_WHEN[k] || PERF_WHEN[k](ctx)));

// a part's bank select as its strip names it, and whether it plays a sound
const partBank = (ctx, at) => bankName(ctx, ctx.store.get(at, 'Patch Bank Select MSB (CC# 0)'), ctx.store.get(at, 'Patch Bank Select LSB (CC# 32)'), ctx.store.get(at, 'Patch Program Number (PC)'));
const partUsed = (ctx, p) => { const nm = partName(ctx, p); return nm.edits || nm.gm != null; };

// a performance's PART pages: the part's own patch's or rhythm set's pages
function partPages(ctx) {
	const st = ctx.state;
	if (st.part >= ctx.map.parts)
		st.part = 0;
	return (partName(ctx, st.part).rhythm ? rhythmSubs(ctx) : patchPageNames(ctx, st.part)).filter((s) => s !== 'Effects');
}

const RX_SHORT = [['Polyphonic Key Pressure', 'Poly AT'], ['Channel Pressure', 'Ch AT'], ['Program Change', 'Program'], ['Bank Select', 'Bank'], ['Modulation', 'Mod'],
	['Expression', 'Expr'], ['Velocity Curve Type', 'Vel curve'], ['Phase Lock', 'Phase']];
const rxShort = (n) => RX_SHORT.reduce((s, [a, b]) => s.replace(a, b), n.replace(/^Receive /, ''));

// The parts of a performance or a multitimbre as parts.js lays them out: what a part plays, PARTS' columns and an
// open row's tabs as the map has them, the MIDI channels' filters beside the parts' own, the key ranges
function partsOf(ctx, tab, X) {
	const S = ctx.store, st = ctx.state, C = X.common;
	const P0 = X.parts[0], has = (n) => ctx.map.has(P0.id, n) && !ctx.map.param(P0.id, n).absent;
	// the MIDI channel's block a part takes its filters from
	const midiAt = (p) => {
		const c = X.midi.length ? ctx.partChannel(p) : null;
		return c ? X.midi[X.midi.length > 16 ? (c.port || 0) * 16 + c.ch : c.ch] || null : null;
	};
	const edit = (p) => {
		st.part = p;
		const want = PART + ((partName(ctx, p).rhythm ? tabOf(ctx).rhythm : tabOf(ctx).patch) || 'Common');
		ctx.goto(tab, partPages(ctx).map((s) => PART + s).includes(want) ? want : PART + 'Common');
	};
	const tops = perfPageNames(ctx).filter((n) => n !== 'Mixer' && n !== 'Effects');
	return {
		S, parts: allParts(ctx), at: (p) => X.parts[p], C: ctx.channels, chan: (p) => ctx.partChannel(p),
		info: (p) => {
			const at = X.parts[p], nm = partName(ctx, p), b = partBank(ctx, at);
			return { n: String(p + 1), ch: `CH ${S.text(at, 'Receive Channel')}`, bank: `${b.kind} ${b.text}`, name: nm.name(), rhythm: nm.rhythm, used: partUsed(ctx, p) };
		},
		watch: (p) => partName(ctx, p).at,
		pick: (p) => { st.part = p; soundPicker(ctx, p); },
		edit, canEdit: () => true,
		set: { pos: posOf(ctx, ctx.multi === 'Multitimbre' ? 'MULTITIMBRES' : 'PERFORMANCES', ctx.multi), name: S.name(C) },
		tops: tops.map((n) => [n, tabLabel(n, ctx.multi.toUpperCase())]), listTab: 'Common',
		sound: (sub, crumbs, o) => {
			const nm = partName(ctx, st.part);
			return !nm.edits ? null : nm.rhythm ? rhythmFrame(ctx, sub, PART, crumbs, o) : patchFrame(ctx, sub, PART, crumbs, o);
		},
		cols: (H) => [H.pick('Receive Channel', 'Ch', 60), H.sound,
			H.slider('Part Level (CC# 7)', 'Level', 120), H.slider('Part Pan (CC# 10)', 'Pan', 100),
			H.slider('Part Chorus Send Level (CC# 93)', 'Chorus', 70), H.slider('Part Reverb Send Level (CC# 91)', 'Reverb', 70),
			H.keys, H.slider('Part Octave Shift', 'Octave', 64, 2), H.slider('Part Coarse Tune (RPN# 2)', 'Coarse', 76, 3),
			H.slider('Part Cutoff Offset (CC# 74)', 'Cutoff', 76, 4), H.slider('Part Resonance Offset (CC# 71)', 'Reso', 76, 5),
			H.slider('Part Attack Time Offset (CC# 73)', 'Attack', 76, 6), H.slider('Part Release Time Offset (CC# 72)', 'Release', 76, 7),
			H.bend, H.pick('Part Mono/Poly (MONO ON/POLY ON)', 'Mode', 76, 0.2, { dim: (v, t) => t === 'PATCH' }), H.meter, H.pick('Part Output Assign', 'Output', 88, null, { dim: (v, t) => t === 'PATCH' })],
		mute: has('Mute Switch') ? (p) => ({ on: !!S.get(X.parts[p], 'Mute Switch'), toggle: () => S.set(X.parts[p], 'Mute Switch', S.get(X.parts[p], 'Mute Switch') ? 0 : 1) }) : null,
		solo: ctx.map.has(C.id, 'Solo Part Select') ? (p) => ({ on: S.get(C, 'Solo Part Select') === p + 1,
			toggle: () => S.set(C, 'Solo Part Select', S.get(C, 'Solo Part Select') === p + 1 ? 0 : p + 1) }) : null,
		// an open row: PART what is set most (its tune, its offsets to its sound, its voice, where it goes), then the
		// rest, each a tab of boxes; the velocity's with the vibrato's where the part has one, else with MIDI's
		body: (p) => {
			const at = X.parts[p], M = midiAt(p), c = ctx.partChannel(p);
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
		},
		midi: [...ctx.map.block(P0.id).params.filter((q) => /^Receive /.test(q.name) && !q.absent).map((q) => ({ q, label: rxShort(q.name), at: (p) => X.parts[p] })),
			...(X.midi.length ? ctx.map.block(X.midi[0].id).params.filter((q) => !q.absent).map((q) => ({ q, label: rxShort(q.name), at: midiAt,
				g: 'Channel' })) : [])],
		tone: [['Part Coarse Tune (RPN# 2)', 'Coarse'], ['Part Fine Tune (RPN# 1)', 'Fine'], ['Part Octave Shift', 'Octave'], ['Part Cutoff Offset (CC# 74)', 'Cutoff'],
			['Part Resonance Offset (CC# 71)', 'Reso'], ['Part Attack Time Offset (CC# 73)', 'Attack'], ['Part Decay Time Offset (CC# 75)', 'Decay'],
			['Part Release Time Offset (CC# 72)', 'Release'], ['Part Vibrato Rate (CC# 76)', 'Vib rate'], ['Part Vibrato Depth (CC# 77)', 'Vib depth'],
			['Part Vibrato Delay (CC# 78)', 'Vib delay'], ['Part Velocity Sens Offset', 'Vel sens']],
		split: { names: { lower: 'Keyboard Range Lower', upper: 'Keyboard Range Upper', fadeLower: has('Keyboard Fade Width Lower') ? 'Keyboard Fade Width Lower' : null,
			fadeUpper: has('Keyboard Fade Width Upper') ? 'Keyboard Fade Width Upper' : null }, color: (p) => (partName(ctx, p).rhythm ? 'orange' : null) },
	};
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

// a tab of parts: PERFORMANCE, MULTITIMBRE
function multiPage(tab) {
	return {
		get nav() { return null; },
		first: 'Common',
		navOf(ctx) { return [[modeName(ctx, tab), perfPageNames(ctx)], ['PART', partPages(ctx).map((s) => PART + s)]]; },
		mapSub: paletteSub,
		over: () => [['Mixer', 'MIXER'], ['Effects', 'EFFECTS']],
		frame(ctx, sub) { return partsFrame(ctx, tab, sub, partsOf(ctx, tab, perfAt(ctx))); },
		// a program or bank change heard on some channels: on the set's own pages the parts on those channels and their
		// sounds' names are read, not the whole set (a part's sound's pages are read whole: null)
		reselect(ctx, chans) {
			if ((ctx.state.sub[tab] || '').startsWith(PART))
				return null;
			const X = perfAt(ctx), parts = allParts(ctx).filter((p) => { const c = ctx.partChannel(p); return c && chans.some((x) => x.port === c.port && x.ch === c.ch); });
			return [...parts.map((p) => X.parts[p]), () => parts.filter((p) => partName(ctx, p).edits).map((p) => ({ at: partName(ctx, p).at, n: 12 }))];
		},
		build(ctx) { return perfBody(ctx, tab); },
		reads(ctx) { return perfReads(ctx, tab); },
		views: (ctx) => [...effectsViews(ctx, tab, tab), ...toneViews(ctx, tab, PART), ...keyViews(ctx, tab, PART),
			...(ctx.state.sub[tab] === 'Parts' ? partsViews(ctx, tab, partsOf(ctx, tab, perfAt(ctx))) : [])],
		// (on a part's pages the part's sound)
		title(ctx) { return ctx.part != null ? partName(ctx, ctx.part).name() : ctx.store.name(perfAt(ctx).common); },
	};
}
export const perfPage = multiPage('PERFORMANCE');
export const mtPage = multiPage('MULTITIMBRE');

// the page a tab of parts' sub-page shows, and what it reads
function perfBody(ctx, tab) {
	const sub = ctx.state.sub[tab] || 'Common';
	if (sub.startsWith(PART)) {
		const s = sub.slice(PART.length);
		const nm = partName(ctx, ctx.state.part);
		if (!nm.edits)
			return [h('div', { class: 'hint' }, nm.gm != null
				? `Part ${ctx.state.part + 1} plays the GM2 sound “${nm.gm}”, which has no edit buffer to edit.`
				: `Part ${ctx.state.part + 1} plays nothing: its bank select names no patch or rhythm set. Choose one in PARTS, with its sound’s name.`)];
		return nm.rhythm ? buildRhythm(ctx, s, PART) : buildPatch(ctx, s, PART);
	}
	if (sub === 'Effects')
		return effects(ctx, tab);
	return (PERF_PAGES[sub] || PERF_PAGES.Common)(ctx, perfAt(ctx), tab);
}

function perfReads(ctx, tab) {
	const sub = ctx.state.sub[tab] || 'Common';
	const X = perfAt(ctx);
	// a part on a GM2 sound has no edit buffer to name it
	const names = () => range(ctx.map.parts).filter((p) => partName(ctx, p).edits).map((p) => ({ at: partName(ctx, p).at, n: 12 }));
	if (sub.startsWith(PART)) {
		const s = sub.slice(PART.length);
		const nm = () => partName(ctx, ctx.state.part);
		return [X.common, X.parts[ctx.state.part], names, () => (!nm().edits ? [] : nm().rhythm ? readsRhythm(ctx, s) : readsPatch(ctx, s))];
	}
	if (sub === 'Effects')
		return [X.common, ...(X.mfxs || [X.mfx]), X.chorus, X.reverb, ...X.parts, names, () => fxSourceReads(ctx, tab)];
	return [X.common, ...X.parts, ...X.midi, ...X.zones, ...(X.controller ? [X.controller] : []), names];
}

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

// a rhythm set's pages: its own (the controller's where it has one), a key's, its effects.  A key's pages are its
// own page (KEY) and its four waves' at the block shown (the tone page), or with PALETTE its three as tabs.
const KEY_TABS = [['Key', 'RHYTHM KEY'], ['WG', 'WG'], ['Envelopes', 'PITCH \u00b7 TVF \u00b7 TVA']];
const KEY_TAILS = ['Key', ...[0, 1, 2, 3].flatMap((w) => KEY_BLOCKS.map((b) => waveSub(w, b)))];
// the block a key's waves' pages are on: the one shown, else the one last shown
function keyBlockNow(ctx) {
	const s = (ctx.state.sub[ctx.state.mode] || '').replace(PART, '');
	const W = s.startsWith(KEY) ? waveOf(s.slice(KEY.length)) : null;
	return W ? W.block : ctx.state.keyBlock || 'WG';
}
const keyTails = (ctx) => (palette(ctx) ? KEY_TABS.map(([k]) => k) : ['Key', ...[0, 1, 2, 3].map((w) => waveSub(w, keyBlockNow(ctx)))]);
const rhythmSubs = (ctx) => ['Common', ...(hasEntry(ctx, 'Rhythm Controller') ? ['Controller'] : []), ...keyTails(ctx).map((k) => KEY + k), 'Effects'];
const RHYTHM_KEYS = range(88).map((i) => i + 21);

// what a key's tone pages (tone_xv.js) are told: pre the sub-pages' lead ('Part › ' on a performance's part)
const keyKnows = (ctx, pre) => ({ groupType, filterOf, curve, rhythmIn: (at) => rhythmIn(ctx, at), parts: (kind) => partsBank(ctx, kind),
	go: (w, block) => ctx.goto(ctx.state.mode, pre + KEY + waveSub(w ?? ctx.state.waveSel ?? 0, block || keyBlockNow(ctx))),
	goKey: () => ctx.goto(ctx.state.mode, pre + KEY + 'Key') });

// PALETTE thrown on a rhythm set: a wave's block on the tab that holds it and back
const KEY_TO_PALETTE = { WG: 'WG', PITCH: 'Envelopes', TVF: 'Envelopes', TVA: 'Envelopes', OUTPUT: 'Key' };
const KEY_FROM_PALETTE = { WG: 'WG', Envelopes: 'PITCH' };
function keyPalette(ctx, pre, tail) {
	ctx.state.palette = !ctx.state.palette;
	ctx.goto(ctx.state.mode, paletteSub(ctx, pre + tail), 'replace');
}
// a key's blocks as its views, on its first wave's page (the tours')
function keyViews(ctx, tab, pre) {
	const s = ctx.state.sub[tab] || '';
	const W = s.startsWith(pre + KEY) ? waveOf(s.slice(pre.length + KEY.length)) : null;
	return !W || W.w ? [] : KEY_BLOCKS.filter((b) => b !== W.block).map((b) => ({ name: b, show: () => ctx.goto(tab, pre + KEY + waveSub(0, b)) }));
}

// a rhythm set's frame (parts.js keysFrame): the patch mode's, or a part's (o.part, o.pos, o.list).  On the tone page a
// key's pages have no tabs: under the key strip the key's chip and its waves', the crumbs ending in the wave.
function rhythmFrame(ctx, sub, pre, crumbs, o) {
	const S = ctx.store, R = rhythmAt(ctx, o.part), tones = !palette(ctx), tail = sub.slice(pre.length);
	const onKey = tail.startsWith(KEY), W = tones && onKey ? waveOf(tail.slice(KEY.length)) : null;
	const go = (x) => ctx.goto(ctx.state.mode, pre + x);
	const wave = W ? { name: `Wave ${W.w + 1}`, sub, list: () => [0, 1, 2, 3].map((i) => ({ pos: '', name: `Wave ${i + 1}`, sel: i === W.w, go: () => go(KEY + waveSub(i, W.block)) })) } : null;
	const F = keysFrame(ctx, sub, pre, crumbs, { S, name: S.name(R.common), pos: o.pos, list: o.list, lo: 21, hi: 108, keyName: (n) => S.name(R.key(n)),
		watch: (n) => watchStore(S, R.key(n), (q) => !q || /Name/.test(q.name)), keyTabs: tones ? null : KEY_TABS, keyTails: tones ? KEY_TAILS : null, keyOwn: tones ? 'Key' : null,
		crumb: wave, chips: tones && onKey ? () => keyChips(ctx, R, R.key(ctx.state.key), W ? W.w : null, keyKnows(ctx, pre)) : null,
		takers: tones && onKey ? (at) => keyStripTakers(ctx, R, R.key(ctx.state.key), W ? W.w : null, at) : null,
		setChips: tones && R.controller ? () => setChips(ctx, R, tail === 'Controller', { goCommon: () => go('Common'), goController: () => go('Controller') }) : null,
		setTabs: [['Common', 'RHYTHM SET'], ...(hasEntry(ctx, 'Rhythm Controller') ? [['Controller', 'CONTROLLER']] : [])] });
	return { ...F, switches: [{ label: 'PALETTE', on: palette(ctx), title: 'A key’s waves as strips, its blocks on tabs', run: () => keyPalette(ctx, pre, tail) }] };
}

function buildRhythm(ctx, sub, pre = '') {
	if (sub === 'Effects')
		return effects(ctx, 'RHYTHM');
	const S = ctx.store, st = ctx.state, R = rhythmAt(ctx);
	if (sub === 'Controller')
		return palette(ctx) ? controllerBands(ctx, R.controller) : [xvController(ctx, R.controller, 'Pattern', `${R.at.base}`)];
	const K = R.key(st.key);
	// the tone page: a wave's page, else the key's own (a PALETTE page's name among them)
	if (!palette(ctx) && sub.startsWith(KEY)) {
		const W = waveOf(sub.slice(KEY.length));
		if (W) {
			st.keyBlock = W.block;
			st.waveSel = W.w;
			return [xvRhythmWave(ctx, R, K, W.w, W.block, keyKnows(ctx, pre))];
		}
		return [xvKey(ctx, R, K, keyKnows(ctx, pre))];
	}
	const k = (n, label) => knob(S, K, n, { label });
	if (sub === KEY + 'WG') {
		// the key's four waves as strips; a switch thrown dims or lights its strip
		S.bind(K, (q) => { if (q && /Wave Switch$/.test(q.name)) ctx.render(); });
		const W = (w) => `WMT${w + 1} `;
		const kw = (w, n, label) => [knob(S, K, W(w) + n, { label })];
		const n = (w, x, label) => [num(S, K, W(w) + x, { label, w: 44 })];
		// a wave's name dragged onto another copies its parameters there
		const all = (a, b) => ctx.map.block(K.id).params.filter((p) => p.name.startsWith(W(a))).map((p) => [[K, p.name], [K, W(b) + p.name.slice(W(a).length)]]);
		const copy = { store: S, word: 'wave', copy: (a, b, shown) => copyStrip(S, a, b, shown, all, (i) => `WAVE ${i + 1}`) };
		return [strips(range(4).map((w) => ({ label: `WAVE ${w + 1}`, sw: toggle(S, K, W(w) + 'Wave Switch', { label: '' }), on: !!S.get(K, W(w) + 'Wave Switch') })), [
			['Wave', null, (w) => [[stack(waveSource(S, K, groupType(ctx, K, W(w)), W(w) + 'Wave Group ID', ctx.waveGroups()),
				waveField(S, K, groupType(ctx, K, W(w)), W(w) + 'Wave Group ID', W(w) + 'Wave Number L (Mono)', ctx, { label: 'L (mono)' }),
				waveField(S, K, groupType(ctx, K, W(w)), W(w) + 'Wave Group ID', W(w) + 'Wave Number R', ctx, { label: 'R' })), 3, true],
			[auto(S, K, W(w) + 'Wave Gain', { label: 'Gain' })]]],
			['FXM \u00b7 Sync', null, (w) => [[toggle(S, K, W(w) + 'Wave FXM Switch', { label: 'FXM' })], [auto(S, K, W(w) + 'Wave FXM Color', { label: 'Color' })],
				kw(w, 'Wave FXM Depth', 'Depth'), [toggle(S, K, W(w) + 'Wave Tempo Sync', { label: 'Tempo' })]]],
			['Tune \u00b7 output', null, (w) => [kw(w, 'Wave Coarse Tune', 'Coarse'), kw(w, 'Wave Fine Tune', 'Fine'), kw(w, 'Wave Level', 'Level'), kw(w, 'Wave Pan', 'Pan')]],
			['Pan mode', null, (w) => [[toggle(S, K, W(w) + 'Wave Random Pan Switch', { label: 'Random' })], [tri(S, K, W(w) + 'Wave Alternate Pan Switch', { label: 'Alternate' })]]],
			['Velocity', null, (w) => [n(w, 'Velocity Range Lower', 'Lower'), n(w, 'Velocity Range Upper', 'Upper'),
				n(w, 'Velocity Fade Width Lower', 'Fade lo'), n(w, 'Velocity Fade Width Upper', 'Fade hi')]],
			['Velocity range', null, (w) => [[rangeBar(S, K, { lower: W(w) + 'Velocity Range Lower', upper: W(w) + 'Velocity Range Upper',
				fadeLower: W(w) + 'Velocity Fade Width Lower', fadeUpper: W(w) + 'Velocity Fade Width Upper' }, { color: 'green88' }), 4]]],
		], copy)];
	}
	if (sub === KEY + 'Envelopes')
		return [band('PITCH ENV', cell('Envelope', k('Pitch Env Depth', 'Depth'), k('Pitch Env Velocity Sens', 'Velocity'), k('Pitch Env Time 1 Velocity Sens', 'T1 vel'),
			k('Pitch Env Time 4 Velocity Sens', 'T4 vel')), cell(null, env(ctx, K, 'Pitch', { color: 'accent' }))),
		band('TVF',
			line(cell('Filter', auto(S, K, 'TVF Filter Type', { label: 'Type' }), k('TVF Cutoff Frequency', 'Cutoff'), k('TVF Resonance', 'Resonance'),
				k('TVF Resonance Velocity Sens', 'Res vel')),
			cell(null, filterOf(ctx, K)),
			cell('Cutoff velocity', curve(ctx, K, 'TVF Cutoff Velocity Curve'), k('TVF Cutoff Velocity Sens', 'Sens'))),
			line(cell('Envelope', k('TVF Env Depth', 'Depth'), curve(ctx, K, 'TVF Env Velocity Curve Type'), k('TVF Env Velocity Sens', 'Vel depth'),
				k('TVF Env Time 1 Velocity Sens', 'T1 vel'), k('TVF Env Time 4 Velocity Sens', 'T4 vel')),
			cell(null, env(ctx, K, 'TVF')))),
		band('TVA', cell('Level', curve(ctx, K, 'TVA Level Velocity Curve'), k('TVA Level Velocity Sens', 'Velocity'),
			k('TVA Env Time 1 Velocity Sens', 'T1 vel'), k('TVA Env Time 4 Velocity Sens', 'T4 vel')), cell(null, env(ctx, K, 'TVA', { color: 'green' })))];
	if (sub === KEY + 'Key')
		return [band(`KEY ${noteName(st.key)}`,
			line(cell('Name', nameField(S, K, 'Name')),
				cell('Play', auto(S, K, 'Assign Type', { label: 'Assign' }), select(S, K, 'Mute Group', { label: 'Mute group', w: 70 }), auto(S, K, 'Tone Env Mode', { label: 'Envelope' }),
					auto(S, K, 'WMT Velocity Control', { label: 'Velocity control' })),
				cell('Tune', k('Tone Coarse Tune', 'Note'), k('Tone Fine Tune', 'Fine'), k('Tone Random Pitch Depth', 'Random'))),
			line(cell('Output', k('Tone Level', 'Level'), k('Tone Pan', 'Pan'), k('Tone Random Pan Depth', 'Random'), k('Tone Alternate Pan Depth', 'Alternate')),
				cell('Sends', select(S, K, 'Tone Output Assign', { label: 'Output', w: 80 }), k('Tone Dry Send Level', 'Dry'), k('Tone Chorus Send Level', 'Chorus'),
					k('Tone Reverb Send Level', 'Reverb')),
				cell('Receive', k('Tone Pitch Bend Range', 'Bend'), toggle(S, K, 'Tone Receive Expression', { label: 'Expression' }),
					toggle(S, K, 'Tone Receive Hold-1', { label: 'Hold-1' }), auto(S, K, 'Tone Receive Pan Mode', { label: 'Pan' }))))];
	// the set's own page
	return [xvRhythmSet(ctx, R)];
}

function readsRhythm(ctx, sub) {
	const R = rhythmAt(ctx);
	// (the set's own pages' CONTROLLER chip, under the key strip on the tone page, reads the controller)
	const chip = !palette(ctx) && R.controller && !sub.startsWith(KEY) ? [R.controller] : [];
	if (sub === 'Effects')
		return [R.common, R.mfx, R.chorus, R.reverb, ...chip, ...RHYTHM_KEYS.map((n) => R.key(n))];
	if (sub === 'Controller')
		return [R.common, R.controller, ...RHYTHM_KEYS.map((n) => ({ at: R.key(n), n: 12 }))];
	return [R.common, ...chip, R.key(ctx.state.key), ...RHYTHM_KEYS.map((n) => ({ at: R.key(n), n: 12 }))];
}

export const rhythmPage = {
	get nav() { return null; },
	first: KEY + 'Key',
	navOf(ctx) { return [['RHYTHM SET', rhythmSubs(ctx)]]; },
	mapSub: paletteSub,
	over: () => [['Effects', 'EFFECTS']],
	frame(ctx, sub) {
		const F = rhythmFrame(ctx, sub, '', [], { part: null, pos: posOf(ctx, 'RHYTHM SETS') });
		return { ...F, tree: () => [{ d: 0, pos: F.crumbs[0].pos, name: F.crumbs[0].name, sel: F.crumbs.length === 1, open: true, go: () => ctx.goto('RHYTHM', 'Common') }, ...F.keys(1)] };
	},
	// (the sub-page the shell shows where none is chosen: the first)
	build(ctx) { return buildRhythm(ctx, ctx.state.sub.RHYTHM || KEY + 'Key', ''); },
	reads(ctx) { return readsRhythm(ctx, ctx.state.sub.RHYTHM || KEY + 'Key'); },
	views: (ctx) => [...effectsViews(ctx, 'RHYTHM', 'RHYTHM'), ...keyViews(ctx, 'RHYTHM', '')],
	title(ctx) { return ctx.store.name(rhythmAt(ctx).common); },
};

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

// the page itself (fx_xv.js), told what this file knows of the unit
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
