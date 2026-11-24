// The pages.  A page is { nav, build(ctx) -> widgets (ui.js), reads(ctx) -> leaves to fetch from the unit }.  Most rows
// are the map's own parameters picked by name, so whatever the manual lists is editable; envelopes, the mixer,
// the key ranges, the rhythm keys, the structures and the routing graph are drawn.
//
// What a page edits is the patch mode's temporary patch or rhythm set, or, under a performance's PART pages,
// that part's (ctx.part).

import { h, section, num, select, toggle, knob, fader, hslider, auto, nameField, envelope, waveSource, waveField, fxParam, fxControl, tri, cell, band, line, stack, lfoPlot, filterGraph, biasPlot, rangeBar, grow, live, picture, watchStore, watchSignal, signal, heldNote, holdHandlers, PREVIEW_MS, activity } from './ui.js';
import { noteName, toAddr } from './map.js';
import { soundBrowser, slotLabel } from './library.js';
import { diagramFor } from './fx_diagrams.js';
import { systemControls } from './system.js';
import { platform } from './platform.js';
import { view } from './view.js';
import { channel, editing } from './unit.js';
import { readPartials } from './fw/partials.js';
import { strips, copyStrip, bare, across, curvePick, mixerBox } from './strips.js';
import { soundHead } from './head.js';
import { PART, KEY, tabOf, openPart, partsFrame, partList, midiTable, splitsTable, keysFrame, muteSolo, toneTable } from './parts.js';

// The bands an effect's type decides (its parameters, its controls' destinations), drawn again in place where the
// type changes, and its block read back once the unit has set the type's defaults: the type's list kept, and the
// keys with it, so the arrow keys step through the types (a reload would build the page anew and take them)
let typeRead = null;
export function followType(S, at, typeName, build) {
	S.bind(at, (q) => {
		if (q && q.name === typeName) {
			platform.cancel(typeRead);
			typeRead = platform.timer(() => S.read(at), 300);
		}
	});
	return live(watchStore(S, at, (q) => !q || q.name === typeName), () => h('div', { class: 'bands', key: `${typeName}:${S.get(at, typeName)}` }, build()));
}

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

// a titled cell of every parameter whose name matches, as group() picks its controls (knobs for wide ranges)
export function cellOf(ctx, at, title, match, o = {}) {
	return cell(title, group(ctx, at, match, { knobs: true, ...o }).kids);
}

export const allParts = (ctx) => range(ctx.map.parts);
// the sixteen parts a page of the routing graph shows, and the buttons that choose them
const bankParts = (ctx) => range(16).map((i) => (ctx.state.partBank || 0) * 16 + i).filter((p) => p < ctx.map.parts);
function partBanks(ctx, hint) {
	const st = ctx.state;
	const n = Math.ceil(ctx.map.parts / 16);
	return h('div', { class: 'grid' },
		n > 1 ? range(n).map((k) => h('button', { class: (st.partBank || 0) === k ? 'on' : '', onclick: () => { st.partBank = k; ctx.render(true); } },
			`PARTS ${k * 16 + 1}\u2013${k * 16 + 16}`)) : null,
		h('span', { class: 'hint' }, hint));
}

// ------------------------------------------------------------------ the tones of a patch

// The tones of a patch as vertical strips: a tone a column, its head holding its switch (as the unit hears it) and
// LINK, marking it for editing together: an edit to a marked tone goes to every marked tone.  A tone's name dragged
// onto another copies its parameters there, this tab's or all.
// sw: get(t) a tone's switch, node(t) its control; rows: [[heading, tools, (tone's leaf, its number) => [[control,
// columns, left]...]]]
export function toneStrips(ctx, tones, sw, rows) {
	const st = ctx.state;
	const items = tones.map((_, t) => {
		const linked = st.linked.includes(t);
		return { label: `TONE ${t + 1}`, sw: sw.node ? sw.node(t) : null, on: !!sw.get(t), linked,
			pick: () => { st.linked = linked ? st.linked.filter((x) => x !== t) : [...st.linked, t].sort(); ctx.render(); } };
	});
	const all = (a, b) => ctx.map.block(tones[a].id).params.map((p) => [[tones[a], p.name], [tones[b], p.name]]);
	return strips(items, rows.filter(Boolean).map(([head, tools, f]) => [head, tools, (i) => f(tones[i], i)]),
		{ store: ctx.store, word: 'tone', copy: (a, b, shown) => copyStrip(ctx.store, a, b, shown, all, (i) => `TONE ${i + 1}`) });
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

// The structure of a pair of tones as the manual draws its ten types: what follows each wave generator, where
// the two join (a mix, the booster or the ring modulator) and what follows the join, on which line; a bypass is
// the second line also going on past the join.
const STRUCT = {
	1: { pre: [['TVF', 'TVA'], ['TVF', 'TVA']] },
	2: { pre: [['TVA'], []], join: 'mix', post: [['TVF', 1], ['TVF', 2], ['TVA', 2]] },
	3: { pre: [['TVA'], []], join: 'mix', post: [['TVF', 1], ['B', 0], ['TVF', 2], ['TVA', 2]] },
	4: { pre: [['TVA'], []], join: 'B', post: [['TVF', 1], ['TVF', 2], ['TVA', 2]] },
	5: { pre: [['TVA'], []], join: 'R', post: [['TVF', 1], ['TVF', 2], ['TVA', 2]] },
	6: { pre: [['TVA'], []], join: 'R', post: [['TVF', 1], ['TVF', 2], ['TVA', 2]], bypass: true },
	7: { pre: [['TVF', 'TVA'], []], join: 'R', post: [['TVF', 2], ['TVA', 2]] },
	8: { pre: [['TVF', 'TVA'], []], join: 'R', post: [['TVF', 2], ['TVA', 2]], bypass: true },
	9: { pre: [['TVF', 'TVA'], ['TVF']], join: 'R', post: [['TVA', 2]] },
	10: { pre: [['TVF', 'TVA'], ['TVF']], join: 'R', post: [['TVA', 2]], bypass: true },
};

function drawStructure(g, type, a) {
	const T = STRUCT[type] || STRUCT[1];
	const bw = 34, bh = 18, Y = { 1: 8, 2: 54, 0: 31 };
	const X = (c) => 16 + c * 44;
	const C = { WG: 'wg', TVF: 'tvf', TVA: 'tva', B: 'booster', R: 'ring' };
	const node = (c, line, t) => {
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
	const ends = [1, 2].map((line) => {
		let prev = node(0, line, 'WG');
		T.pre[line - 1].forEach((t, i) => { const n = node(i + 1, line, t); wire(prev, n); prev = n; });
		return prev;
	});
	if (T.join) {
		const jc = Math.max(T.pre[0].length, T.pre[1].length) + 1;
		const j = node(jc, 0, T.join);
		wire(ends[0], j);
		wire(ends[1], j);
		let prev = j;
		T.post.forEach(([t, line], i) => {
			const n = node(jc + 1 + i, line, t);
			wire(prev, n);
			if (T.bypass && i === T.post.findIndex((x) => x[1] === 2))
				wire(ends[1], n);
			prev = n;
		});
	}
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

export function patchAt(ctx, part = ctx.part) {
	const at = ctx.tempPatch(part);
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

const curve = (ctx, at, name, label = 'Curve') => curvePick(ctx.store, at, name, ctx.curves.velocity, { label });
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

function buildPatch(ctx, sub) {
	const P = patchAt(ctx);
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
	if (sub === 'Effects')
		return [P.common, P.mfx, P.chorus, P.reverb, () => (isMulti(ctx, P) ? SPLIT_KEYS.map((n) => P.key(n)) : P.tones)];
	// the system controls the matrix's System control sources are
	if (sub === 'Controller')
		return [P.common, P.controller];
	return [P.common, P.tmt, ...P.tones, ...(sub === 'Matrix Control' ? [ctx.common] : [])];
}

// whether the map's patches or rhythm sets have a controller block (the Fantom's)
const hasEntry = (ctx, name) => Object.values(ctx.map.blocks).some((b) => (b.entries || []).some((e) => e.name === name));
// a patch's pages, the controller's where it has one; a Multi-Partial Patch's its common, its split keys and its effects
const patchPageNames = (ctx, part = ctx.part) => (isMulti(ctx, patchAt(ctx, part)) ? ['Common', 'Splits', 'Effects']
	: Object.keys(PATCH_PAGES).filter((k) => k !== 'Splits' && (k !== 'Controller' || hasEntry(ctx, 'Patch Controller'))));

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
function patchFrame(ctx, sub, pre, crumbs, o) {
	const P = patchAt(ctx, o.part);
	tabOf(ctx).patch = sub.slice(pre.length);
	return {
		crumbs: [...crumbs, { pos: o.pos, name: ctx.store.name(P.common), sub: pre + 'Common', list: o.list }],
		strip: isMulti(ctx, P) ? splitMap(ctx, P) : null,
		tabs: patchPageNames(ctx, o.part).filter((n) => n !== 'Effects').map((n) => [pre + n, tabLabel(n, 'PATCH')]),
	};
}

export const patchPage = {
	get nav() { return null; },
	navOf(ctx) { return [['PATCH', patchPageNames(ctx)]]; },
	over: () => [['Effects', 'EFFECTS']],
	frame(ctx, sub) {
		const F = patchFrame(ctx, sub, '', [], { part: null, pos: posOf(ctx, 'PATCHES') });
		return { ...F, tree: () => [{ d: 0, pos: F.crumbs[0].pos, name: F.crumbs[0].name, sel: true }] };
	},
	build(ctx) { return buildPatch(ctx, ctx.state.sub.PATCH || 'Common'); },
	reads(ctx) { return readsPatch(ctx, ctx.state.sub.PATCH || 'Common'); },
	title(ctx) { return ctx.store.name(patchAt(ctx).common); },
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
	Common: (ctx, X) => {
		const S = ctx.store, C = X.common, F = ctx.machine.family;
		// the modes the multitimbre plays in, where it has several (the Fantom's MULTI and GM modes)
		const modes = F.multiModes && ctx.multi === 'Multitimbre' ? band('MODE', cell('The unit’s mode', h('div', { class: 'grid' },
			F.multiModes(ctx).map((m) => h('button', { class: m.on ? 'on' : '', onclick: () => {
				m.send();
				ctx.status(`${m.label} mode set.`);
				ctx.unitReset();
				ctx.modeSent(m.kind);
			} }, m.label)))),
		grow(cell(null, h('div', { class: 'hint' }, 'GM1, GM2 and GS load the GM2 Template, every part on its GM sounds; MULTI loads the multitimbre the unit had chosen again, so edits made in a GM mode are lost.')))) : null;
		const kind = ctx.multi === 'Multitimbre' ? 'MULTITIMBRES' : 'PERFORMANCES';
		return [soundHead(ctx, kind, ctx.multi.toUpperCase(), nameField(S, C, 'Name')), modes, band('MASTER',
			cell('Solo', auto(S, C, 'Solo Part Select', { label: 'Part' })),
			// the channel that controls the MFX (an XV-5080's on its MIDI 1 and 2), or each MFX's on its port (a Studio Canvas)
			ctx.map.has(C.id, 'MFX Control Channel')
				? cell('MFX control', auto(S, C, 'MFX Control Channel', { label: 'Channel' }), toggle(S, C, 'MFX Control MIDI1', { label: 'MIDI 1' }),
					toggle(S, C, 'MFX Control MIDI2', { label: 'MIDI 2' }))
				: [1, 2, 3].filter((m) => ctx.map.has(C.id, `MFX${m} Control Channel`)).map((m) => cell(`MFX${m} control`,
					auto(S, C, `MFX${m} Control Channel`, { label: 'Channel' }), auto(S, C, `MFX${m} Control PORT`, { label: 'Port' })))),
		band('VOICE RESERVE', cell('Voices kept for each part', h('div', { class: 'grid16' }, allParts(ctx).map((i) =>
			knob(S, C, `Voice Reserve ${i + 1}`, { label: `${i + 1}`, size: 13 })))))];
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
				onclick: (e) => { e.stopPropagation(); st.part = p; soundBrowser(ctx, p); } },
			h('small', { class: nm.rhythm ? 'rhy' : '' }, `${b.kind} ${b.text}`), nm.name() || '—'));
			const edit = h('button', { title: 'Edit the part’s patch or rhythm set', onclick: (e) => { e.stopPropagation(); partsOf(ctx, tab, X).edit(p); } }, 'EDIT');
			const part = h('button', { title: 'PARTS, this part’s row open', onclick: (e) => { e.stopPropagation(); openPart(ctx, tab, p); } }, 'PART');
			return h('div', { class: 'strip' + (st.part === p ? ' sel' : ''), onclick: () => { if (st.part !== p) { st.part = p; ctx.render(); } } },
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
		pick: (p) => { st.part = p; soundBrowser(ctx, p); },
		edit, canEdit: () => true,
		set: { pos: posOf(ctx, ctx.multi === 'Multitimbre' ? 'MULTITIMBRES' : 'PERFORMANCES', ctx.multi), name: S.name(C) },
		tops: tops.map((n) => [n, tabLabel(n, ctx.multi.toUpperCase())]),
		sound: (sub, crumbs, o) => {
			const nm = partName(ctx, st.part);
			return !nm.edits ? null : nm.rhythm ? rhythmFrame(ctx, sub, PART, crumbs, o) : patchFrame(ctx, sub, PART, crumbs, o);
		},
		cols: (H) => [H.pick('Receive Channel', 'Ch', 60), H.sound,
			H.slider('Part Level (CC# 7)', 'Level', 120), H.slider('Part Pan (CC# 10)', 'Pan', 100),
			H.slider('Part Chorus Send Level (CC# 93)', 'Chorus', 70), H.slider('Part Reverb Send Level (CC# 91)', 'Reverb', 70),
			H.bend, H.pick('Part Mono/Poly (MONO ON/POLY ON)', 'Mode', 76), H.meter, H.pick('Part Output Assign', 'Output', 88)],
		mute: has('Mute Switch') ? (p) => ({ on: !!S.get(X.parts[p], 'Mute Switch'), toggle: () => S.set(X.parts[p], 'Mute Switch', S.get(X.parts[p], 'Mute Switch') ? 0 : 1) }) : null,
		solo: ctx.map.has(C.id, 'Solo Part Select') ? (p) => ({ on: S.get(C, 'Solo Part Select') === p + 1,
			toggle: () => S.set(C, 'Solo Part Select', S.get(C, 'Solo Part Select') === p + 1 ? 0 : p + 1) }) : null,
		body: (p) => {
			const at = X.parts[p], M = midiAt(p), c = ctx.partChannel(p);
			const k = (n, label) => (has(n) ? knob(S, at, n, { label }) : null);
			const a = (n, label, o = {}) => (has(n) ? auto(S, at, n, { label, ...o }) : null);
			const pick = (n, label, w) => (has(n) ? select(S, at, n, { label, w }) : null);
			const of = (re) => ctx.map.block(at.id).params.filter((q) => re.test(q.name) && !q.absent);
			return {
				MIDI: () => [cell('Receive', pick('Receive Channel', 'Channel', 60), of(/^Receive (?!Channel)/).map((q) => auto(S, at, q.name, { label: rxShort(q.name) }))),
					M ? cell(`Channel ${c.ch + 1} receives`, ctx.map.block(M.id).params.filter((q) => !q.absent && q.max - q.min === 1 && /^Receive /.test(q.name)).map((q) =>
						toggle(S, M, q.name, { label: rxShort(q.name) }))) : null],
				VELOCITY: () => [M && ctx.map.has(M.id, 'Velocity Curve Type') ? cell('Channel', auto(S, M, 'Velocity Curve Type', { label: 'Curve' }),
					ctx.map.has(M.id, 'Phase Lock') ? toggle(S, M, 'Phase Lock', { label: 'Phase lock' }) : null) : null,
				cell('Part', k('Part Velocity Sens Offset', 'Sens'))],
				TUNE: () => [cell('Tune', k('Part Coarse Tune (RPN# 2)', 'Coarse'), k('Part Fine Tune (RPN# 1)', 'Fine'), k('Part Octave Shift', 'Octave')),
					cell('Bend', k('Part Pitch Bend Range (RPN# 0)', 'Range'))],
				SCALE: () => [cell('Scale tune', of(/Scale Tune/).map((q) => knob(S, at, q.name, { label: q.name.replace(/^Part /, '').replace(/Scale Tune(?: for)? ?/, '') || q.name })))],
				TONE: () => [cell('Filter', k('Part Cutoff Offset (CC# 74)', 'Cutoff'), k('Part Resonance Offset (CC# 71)', 'Resonance')),
					cell('Envelope', k('Part Attack Time Offset (CC# 73)', 'Attack'), k('Part Decay Time Offset (CC# 75)', 'Decay'), k('Part Release Time Offset (CC# 72)', 'Release')),
					cell('Vibrato', k('Part Vibrato Rate (CC# 76)', 'Rate'), k('Part Vibrato Depth (CC# 77)', 'Depth'), k('Part Vibrato Delay (CC# 78)', 'Delay')),
					cell('Voice', a('Part Mono/Poly (MONO ON/POLY ON)', 'Mode'), a('Part Legato Switch (CC# 68)', 'Legato')),
					cell('Portamento', a('Part Portamento Switch (CC# 65)', 'Portamento'), k('Part Portamento Time (CC# 5)', 'Time'))],
				CONTROL: () => [['CAf ', 'Aftertouch'], ['CC ', 'Control change'], ['Mod ', 'Modulation']].map(([pre, title]) =>
					cell(title, of(new RegExp(`^${pre}`)).map((q) => auto(S, at, q.name, { label: q.name.slice(pre.length).replace(/ Control$/, '') })))),
				OUTPUT: () => [cell('Output', pick('Part Output Assign', 'Output', 88), pick('Part Output MFX Select', 'MFX', 80)),
					cell('Sends', k('Part Dry Send Level', 'Dry'), k('Part Chorus Send Level (CC# 93)', 'Chorus'), k('Part Reverb Send Level (CC# 91)', 'Reverb')),
					ctx.map.has(C.id, `Voice Reserve ${p + 1}`) ? cell('Voices', knob(S, C, `Voice Reserve ${p + 1}`, { label: 'Reserve' })) : null,
					cell('GM2', of(/^GM2 /).map((q) => auto(S, at, q.name, { label: q.name.slice(4) })))],
			};
		},
		midi: [...ctx.map.block(P0.id).params.filter((q) => /^Receive /.test(q.name) && !q.absent).map((q) => ({ q, label: rxShort(q.name), at: (p) => X.parts[p] })),
			...(X.midi.length ? ctx.map.block(X.midi[0].id).params.filter((q) => !q.absent).map((q) => ({ q, label: rxShort(q.name), at: midiAt })) : [])],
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
		first: 'Parts',
		navOf(ctx) { return [[modeName(ctx, tab), perfPageNames(ctx)], ['PART', partPages(ctx).map((s) => PART + s)]]; },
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
		title(ctx) { return ctx.store.name(perfAt(ctx).common); },
	};
}
export const perfPage = multiPage('PERFORMANCE');
export const mtPage = multiPage('MULTITIMBRE');

// the page a tab of parts' sub-page shows, and what it reads
function perfBody(ctx, tab) {
	const sub = ctx.state.sub[tab] || 'Parts';
	if (sub.startsWith(PART)) {
		const s = sub.slice(PART.length);
		const nm = partName(ctx, ctx.state.part);
		if (!nm.edits)
			return [h('div', { class: 'hint' }, nm.gm != null
				? `Part ${ctx.state.part + 1} plays the GM2 sound “${nm.gm}”, which has no edit buffer to edit.`
				: `Part ${ctx.state.part + 1} plays nothing: its bank select names no patch or rhythm set. Choose one in PARTS, with its sound’s name.`)];
		return nm.rhythm ? buildRhythm(ctx, s) : buildPatch(ctx, s);
	}
	if (sub === 'Effects')
		return effects(ctx, tab);
	return (PERF_PAGES[sub] || PERF_PAGES.Parts)(ctx, perfAt(ctx), tab);
}

function perfReads(ctx, tab) {
	const sub = ctx.state.sub[tab] || 'Parts';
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

export function rhythmAt(ctx, part = ctx.part) {
	const at = ctx.tempRhythm(part);
	const c = (n) => ctx.map.child(at, n);
	return {
		at, common: c('Rhythm Common'), mfx: c('Rhythm Common MFX'), chorus: c('Rhythm Common Chorus'), reverb: c('Rhythm Common Reverb'),
		key: (n) => c(`Rhythm Tone (Key # ${n})`),
		// its D Beam, realtime controls and rhythm pattern (the Fantom's)
		controller: ctx.map.block(at.id).entries.some((e) => e.name === 'Rhythm Controller') ? c('Rhythm Controller') : null,
	};
}

// a rhythm set's pages: its own (the controller's where it has one), a key's three, its effects
const KEY_TABS = [['Key', 'RHYTHM KEY'], ['WG', 'WG'], ['Envelopes', 'PITCH \u00b7 TVF \u00b7 TVA']];
const rhythmSubs = (ctx) => ['Common', ...(hasEntry(ctx, 'Rhythm Controller') ? ['Controller'] : []), ...KEY_TABS.map(([k]) => KEY + k), 'Effects'];
const RHYTHM_KEYS = range(88).map((i) => i + 21);

// a rhythm set's frame (parts.js keysFrame): the patch mode's, or a part's (o.part, o.pos, o.list)
function rhythmFrame(ctx, sub, pre, crumbs, o) {
	const S = ctx.store, R = rhythmAt(ctx, o.part);
	return keysFrame(ctx, sub, pre, crumbs, { S, name: S.name(R.common), pos: o.pos, list: o.list, lo: 21, hi: 108, keyName: (n) => S.name(R.key(n)),
		watch: (n) => watchStore(S, R.key(n), (q) => !q || /Name/.test(q.name)), keyTabs: KEY_TABS,
		setTabs: [['Common', 'RHYTHM SET'], ...(hasEntry(ctx, 'Rhythm Controller') ? [['Controller', 'CONTROLLER']] : [])] });
}

function buildRhythm(ctx, sub) {
	if (sub === 'Effects')
		return effects(ctx, 'RHYTHM');
	const S = ctx.store, st = ctx.state, R = rhythmAt(ctx);
	if (sub === 'Controller')
		return controllerBands(ctx, R.controller);
	const K = R.key(st.key);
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
	return [soundHead(ctx, 'RHYTHM SETS', 'RHYTHM SET', nameField(S, R.common, 'Name')),
		band('MASTER',
			cell('Output', knob(S, R.common, 'Rhythm Level', { label: 'Level' })),
			cell('Tempo', auto(S, R.common, 'Rhythm Clock Source', { label: 'Clock' }), knob(S, R.common, 'Rhythm Tempo', { label: 'Tempo' })),
			cell('Play', toggle(S, R.common, 'One Shot Mode', { label: 'One shot' })))];
}

function readsRhythm(ctx, sub) {
	const R = rhythmAt(ctx);
	if (sub === 'Effects')
		return [R.common, R.mfx, R.chorus, R.reverb, ...RHYTHM_KEYS.map((n) => R.key(n))];
	if (sub === 'Controller')
		return [R.common, R.controller, ...RHYTHM_KEYS.map((n) => ({ at: R.key(n), n: 12 }))];
	return [R.common, R.key(ctx.state.key), ...RHYTHM_KEYS.map((n) => ({ at: R.key(n), n: 12 }))];
}

export const rhythmPage = {
	get nav() { return null; },
	first: KEY + 'Key',
	navOf(ctx) { return [['RHYTHM SET', rhythmSubs(ctx)]]; },
	over: () => [['Effects', 'EFFECTS']],
	frame(ctx, sub) {
		const F = rhythmFrame(ctx, sub, '', [], { part: null, pos: posOf(ctx, 'RHYTHM SETS') });
		return { ...F, tree: () => [{ d: 0, pos: F.crumbs[0].pos, name: F.crumbs[0].name, sel: F.crumbs.length === 1, open: true, go: () => ctx.goto('RHYTHM', 'Common') }, ...F.keys(1)] };
	},
	build(ctx) { return buildRhythm(ctx, ctx.state.sub.RHYTHM || 'Common'); },
	reads(ctx) { return readsRhythm(ctx, ctx.state.sub.RHYTHM || 'Common'); },
	title(ctx) { return ctx.store.name(rhythmAt(ctx).common); },
};

// ------------------------------------------------------------------ the effects

// The routing graph: columns (sources, MFX, chorus and reverb, outputs) with gaps between them.  A wire between
// neighbouring columns turns once in the gap, on a track of its own; a wire that skips a column climbs to a lane
// in the band above the nodes, crosses there and comes down in the gap before its target.  No wire crosses a node.
export function routing(ctx, model) {
	const band = 18 + 9 * model.longWires;
	// the nodes' places down the columns, which the width does not change
	const top = band + 10;
	const rows = [[0, model.sources, top, model.sourceH || 22, 6], [1, model.mfx, top + 10, 62, 20], [2, model.fx2, top + 30, 62, 36], [3, model.outputs, top, 26, 8]];
	const Hh = Math.max(...rows.flatMap(([, items, t, h_, gap]) => items.map((_, i) => t + i * (h_ + gap) + h_))) + 16;
	const draw = (g, width) => {
		const W = Math.max(900, width - 2);
		const colX = [0, 0.24, 0.52, 0.82].map((f) => Math.round(f * W));
		const colW = [Math.round(0.16 * W), Math.round(0.16 * W), Math.round(0.16 * W), Math.round(0.14 * W)];
		const nodes = [];
		for (const [col, items, t, h_, gap] of rows)
			items.forEach((it, i) => nodes.push({ ...it, col, x: colX[col], y: t + i * (h_ + gap), w: colW[col], h: h_ }));
		const find = (id) => nodes.find((n) => n.id === id);
		const track = new Map();
		const lane = { n: 0 };
		const gapX = (gp) => {
			const x0 = colX[gp] + colW[gp] + 10, x1 = colX[gp + 1] - 10;
			const k = track.get(gp) || 0;
			track.set(gp, k + 1);
			return x0 + ((k * 9) % Math.max(10, x1 - x0));
		};
		const portY = new Map();
		const port = (n, side) => {
			const key = n.id + side;
			const k = portY.get(key) || 0;
			portY.set(key, k + 1);
			return n.y + Math.min(n.h - 4, 8 + k * 5);
		};
		for (const w of model.wires) {
			const a = find(w.from), b = find(w.to);
			if (!a || !b)
				continue;
			const y1 = port(a, 'r'), y2 = port(b, 'l');
			const x1 = a.x + a.w, x2 = b.x;
			let pts;
			if (b.col === a.col + 1) {
				const gx = gapX(a.col);
				pts = [[x1, y1], [gx, y1], [gx, y2], [x2, y2]];
			} else {
				const gx1 = gapX(a.col), gx2 = gapX(b.col - 1);
				const ly = 8 + 9 * lane.n++;
				pts = [[x1, y1], [gx1, y1], [gx1, ly], [gx2, ly], [gx2, y2], [x2, y2]];
			}
			g.path('M' + pts.map((q) => q.join(',')).join(' L'), { fill: 'none', stroke: w.color, width: 1.5, dash: w.dash ? '5,4' : null, opacity: 0.85 });
		}
		for (const n of nodes) {
			const on = n.click ? { click: () => n.click() } : null;
			const cursor = n.click ? 'pointer' : null;
			const stroke = n.col === 1 ? 'accent' : n.col === 2 ? 'orange' : 'line2';
			const fill = n.col === 1 ? 'mfx-node' : n.col === 2 ? 'fx-node' : 'pane2';
			g.rect(n.x, n.y, n.w, n.h, { rx: 4, fill, stroke: n.sel ? 'white' : stroke, width: n.sel ? 2 : 1, cursor }).on = on;
			g.text(n.x + 8, n.y + 15, n.label, { role: 'route-text', cursor, ...(n.col === 1 ? { fill: 'accent', weight: 'bold' } : n.col === 2 ? { fill: 'orange', weight: 'bold' } : {}) }).on = on;
			if (n.sub)
				g.text(n.x + 8, n.y + (n.levels ? 34 : n.h > 40 ? 38 : n.h - 6), n.sub, { role: n.col === 0 ? 'route-small' : 'route-text', cursor }).on = on;
			if (n.levels)
				g.text(n.x + 8, n.y + n.h - 9, n.levels, { role: 'route-small', cursor }).on = on;
		}
	};
	return h('div', { class: 'section routing' }, h('h3', {}, h('span', {}, 'ROUTING'), h('small', {}, model.note)),
		picture({ w: 900, h: Hh, fill: true, cls: 'graph', draw }));
}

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

function effectsModel(ctx, mode) {
	const S = ctx.store, st = ctx.state;
	const OUT = outputsOf(ctx), outLabels = [...OUT.mains, ...OUT.singles];
	// where an effect goes: its own output assign, or the first main output of a unit whose effects have none
	const outOf = (at, name) => (ctx.map.has(at.id, name) ? S.text(at, name) : OUT.mains[0]);
	const sel = (k) => () => { st.fxSel = k; ctx.render(); };
	const B = fxBlocks(ctx, mode);
	const G = 'green', BL = 'accent', O = 'orange';
	const sources = [], wires = [];
	const fromText = (b) => (b.from == null ? '' : `part ${b.from + 1}'s: `);
	const mfx = B.mfx.map((b, i) => ({ id: `mfx${i + 1}`, label: mfxName(ctx, i, B.mfx.length),
		sub: fromText(b) + S.text(b.at, 'MFX Type'), click: sel(`mfx${i + 1}`), sel: st.fxSel === `mfx${i + 1}`,
		levels: `dry ${S.text(b.at, 'MFX Dry Send Level')} · cho ${S.text(b.at, 'MFX Chorus Send Level')} · rev ${S.text(b.at, 'MFX Reverb Send Level')}` }));
	let sourceH = 22;
	if (ofParts(mode)) {
		const X = perfAt(ctx);
		for (const p of bankParts(ctx)) {
			const at = X.parts[p], i = p;
			sources.push({ id: `s${i}`, label: `${p + 1} ${partName(ctx, p).name() || ''}`.slice(0, 20), click: sel(`part${p}`), sel: st.fxSel === `part${p}` });
			const a = S.text(at, 'Part Output Assign');
			const m = ctx.map.has(at.id, 'Part Output MFX Select') && !ctx.map.param(at.id, 'Part Output MFX Select').absent ? S.get(at, 'Part Output MFX Select') : 0;
			if (a === 'MFX')
				wires.push({ from: `s${i}`, to: `mfx${m + 1}`, color: BL });
			else if (a !== 'PATCH' && a !== 'PAT')
				wires.push({ from: `s${i}`, to: `o${a}`, color: G });
		}
	} else if (mode === 'PATCH' && isMulti(ctx, patchAt(ctx))) {
		// a Multi-Partial Patch: its split keys in one, wired to every output a key with a partial takes
		const P = patchAt(ctx), assign = S.text(P.common, 'Patch Output Assign');
		const keys = SPLIT_KEYS.filter((n) => S.get(P.key(n), 'Partial Number'));
		sourceH = 34;
		sources.push({ id: 's0', label: 'Split keys', sub: `${keys.length} keys with a partial`, click: () => ctx.goto('PATCH', 'Splits') });
		for (const a of new Set(keys.map((n) => (assign === 'TONE' ? S.text(P.key(n), 'Split Output Assign') : assign))))
			wires.push({ from: 's0', to: a === 'MFX' ? 'mfx1' : `o${a}`, color: a === 'MFX' ? BL : G });
	} else if (mode === 'PATCH') {
		const P = patchAt(ctx), assign = S.text(P.common, 'Patch Output Assign');
		sourceH = 34;
		for (let t = 0; t < 4; t++) {
			const at = P.tones[t];
			const a = assign === 'TONE' ? S.text(at, 'Tone Output Assign') : assign;
			const viaMfx = a === 'MFX';
			const sends = `dry ${S.get(at, 'Tone Dry Send Level')} · cho ${S.get(at, viaMfx ? 'Tone Chorus Send Level (MFX)' : 'Tone Chorus Send Level (non MFX)')} · rev ${S.get(at, viaMfx ? 'Tone Reverb Send Level (MFX)' : 'Tone Reverb Send Level (non MFX)')}`;
			sources.push({ id: `s${t}`, label: `Tone ${t + 1}`, sub: sends, click: sel(`tone${t}`), sel: st.fxSel === `tone${t}` });
			wires.push({ from: `s${t}`, to: viaMfx ? 'mfx1' : `o${a}`, color: viaMfx ? BL : G });
		}
	} else {
		const R = rhythmAt(ctx);
		sources.push({ id: 's0', label: 'Rhythm keys', click: sel('keys'), sel: st.fxSel === 'keys' });
		const a = S.text(R.common, 'Rhythm Output Assign');
		wires.push({ from: 's0', to: a === 'MFX' || a === 'TONE' ? 'mfx1' : `o${a}`, color: BL });
	}
	const choOn = S.get(B.chorus.at, 'Chorus Type') !== 0, revOn = S.get(B.reverb.at, 'Reverb Type') !== 0;
	const fx2 = [
		{ id: 'cho', label: 'CHORUS', sub: fromText(B.chorus) + S.text(B.chorus.at, 'Chorus Type'), click: sel('chorus'), sel: st.fxSel === 'chorus',
			levels: choOn ? `level ${S.text(B.chorus.at, 'Chorus Level')}` : null },
		{ id: 'rev', label: 'REVERB', sub: fromText(B.reverb) + S.text(B.reverb.at, 'Reverb Type'), click: sel('reverb'), sel: st.fxSel === 'reverb',
			levels: revOn ? `level ${S.text(B.reverb.at, 'Reverb Level')}` : null },
	];
	B.mfx.forEach((b, i) => {
		const id = `mfx${i + 1}`;
		wires.push({ from: id, to: `o${outOf(b.at, 'MFX Output Assign')}`, color: G });
		if (choOn && S.get(b.at, 'MFX Chorus Send Level'))
			wires.push({ from: id, to: 'cho', color: O, dash: true });
		if (revOn && S.get(b.at, 'MFX Reverb Send Level'))
			wires.push({ from: id, to: 'rev', color: O, dash: true });
	});
	const cs = S.text(B.chorus.at, 'Chorus Output Select');
	if (choOn && cs !== 'REV')
		wires.push({ from: 'cho', to: `o${outOf(B.chorus.at, 'Chorus Output Assign')}`, color: G });
	if (choOn && revOn && cs !== 'MAIN')
		wires.push({ from: 'cho', to: 'rev', color: O, dash: true });
	if (revOn)
		wires.push({ from: 'rev', to: `o${outOf(B.reverb.at, 'Reverb Output Assign')}`, color: G });
	const outputs = outLabels.map((o) => ({ id: `o${o}`, label: OUT.mains.includes(o) ? `OUTPUT ${o} L·R` : OUT.single === 'Individual' ? `INDIV ${o}` : `OUTPUT ${o}` }));
	const used = new Set(wires.map((w) => w.to));
	// the main outputs the parts can be assigned to, and any other in use
	const assign = ctx.map.param(perfAt(ctx).parts[0].id, 'Part Output Assign');
	const mains = OUT.mains.filter((o) => assign.fmt.labels.includes(o)).map((o) => `o${o}`);
	const outs = outputs.filter((o) => mains.includes(o.id) || used.has(o.id));
	const cols = Object.fromEntries([...sources.map((s) => [s.id, 0]), ...mfx.map((m) => [m.id, 1]), ...fx2.map((f) => [f.id, 2]), ...outs.map((o) => [o.id, 3])]);
	const longWires = wires.filter((w) => cols[w.to] - cols[w.from] > 1).length;
	return {
		B, sources, sourceH, mfx, fx2, outputs: outs, wires, longWires,
		note: ofParts(mode) ? `the parts shown; ${mfx.length > 1 ? `${mfxName(ctx, 0, 3)}–${mfxName(ctx, 2, 3).slice(-1)}` : 'one MFX'}, one chorus, one reverb, each the ${ctx.multi.toLowerCase()}’s own or a part’s`
			: mode === 'PATCH' ? (isMulti(ctx, patchAt(ctx)) ? 'click the split keys for their outputs and sends' : 'click a tone for its output and sends') : 'one MFX, one chorus, one reverb',
	};
}

function effects(ctx, mode) {
	const S = ctx.store, st = ctx.state;
	const model = effectsModel(ctx, mode);
	const B = model.B;
	// a block's parameters as its type names them (the firmware's tables), else as the map's numbered ones
	const typedDefs = (at, kind, typeName, prefix) => {
		const defs = ctx.fx && ctx.fx[kind] && ctx.fx[kind][S.get(at, typeName)];
		if (!defs)
			return null;
		return defs.map((d, k) => {
			return { d, c: fxControl(S, at, fxParam(S, at, `${prefix} ${d.n || k + 1}`, d), d.name) };
		});
	};
	const typed = (at, kind, typeName, prefix) => {
		const t = typedDefs(at, kind, typeName, prefix);
		return t ? t.map((x) => x.c) : group(ctx, at, new RegExp(`^${prefix} \\d`), { strip: prefix + ' ', w: 56 }).kids;
	};
	// an MFX type's parameters in the groups its own page shows: the XV-5080's under their headings (Overdrive,
	// Chorus, Output), the XV-3080's a page each, untitled
	const sectioned = (at) => {
		const t = typedDefs(at, 'mfx', 'MFX Type', 'MFX Parameter');
		if (!t) {
			const fig = diagramFor(ctx.map.model, 'mfx', S.get(at, 'MFX Type'));
			return [band(null, fig ? cell(null, fig) : null, grow(cell('Parameters', typed(at, 'mfx', 'MFX Type', 'MFX Parameter'))))];
		}
		// the parameters in cells by section (the XV-3080's by page, untitled)
		const cellsOf = (xs) => {
			const keyOf = (d) => (d.section != null ? `s:${d.section}` : d.page != null ? `p:${d.page}` : 'all');
			const groups = [];
			for (const x of xs) {
				const k = keyOf(x.d);
				let g = groups.find((y) => y.k === k);
				if (!g)
					groups.push(g = { k, title: x.d.section != null ? x.d.section : groups.length ? null : 'Parameters', items: [] });
				g.items.push(x.c);
			}
			return groups.map((g) => cell(g.title, g.items));
		};
		const fig = diagramFor(ctx.map.model, 'mfx', S.get(at, 'MFX Type'));
		// a type of several pages (the MULTI types) keeps what every page shows beside its diagram and the rest in
		// tabs, a page each, named by its title
		const pageCount = Math.max(0, ...t.map((x) => (x.d.pages ? Math.max(...x.d.pages) + 1 : 0)));
		if (pageCount < 2)
			return [band(null, fig ? cell(null, fig) : null, cellsOf(t))];
		const common = t.filter((x) => !x.d.pages || x.d.pages.length === pageCount);
		const titles = (ctx.fx.mfx_pages || [])[S.get(at, 'MFX Type')] || [];
		const tabs = Array.from({ length: pageCount }, (_, i) => Object.assign(t.filter((x) => x.d.pages && x.d.pages.length < pageCount && x.d.pages[0] === i), { title: titles[i] }))
			.filter((xs) => xs.length);
		const key = `fxPage:${S.get(at, 'MFX Type')}`;
		const cur = Math.min(ctx.state[key] || 0, tabs.length - 1);
		const bar = h('div', { class: 'grid tabs' }, tabs.map((xs, i) => h('button', { class: i === cur ? 'on' : '',
			onclick: () => { ctx.state[key] = i; ctx.render(); } }, xs.title)));
		return [band(null, fig ? cell(null, fig) : null, cellsOf(common)), bar, band(null, cellsOf(tabs[cur]))];
	};
	const k = (at, n, label) => knob(S, at, n, { label });
	let body;
	const sel = st.fxSel || 'mfx1';
	const m = sel.match(/^mfx(\d)$/);
	if (sel === 'chorus' || sel === 'reverb') {
		const C = sel === 'chorus' ? 'Chorus' : 'Reverb', b = B[sel];
		body = [band(C.toUpperCase(),
			cell('Type', auto(S, b.at, `${C} Type`, { label: 'Type' })),
			cell('Output', k(b.at, `${C} Level`, 'LEVEL'), ctx.map.has(b.at.id, `${C} Output Assign`) ? auto(S, b.at, `${C} Output Assign`, { label: 'Assign' }) : null,
				sel === 'chorus' ? auto(S, b.at, 'Chorus Output Select', { label: 'To' }) : null)),
		followType(S, b.at, `${C} Type`, () => [band(null, cell(null, diagramFor(ctx.map.model, sel, S.get(b.at, `${C} Type`))),
			grow(cell('Parameters', typed(b.at, sel, `${C} Type`, `${C} Parameter`))))])];
	} else if (/^tone\d$/.test(sel) && mode === 'PATCH' && !isMulti(ctx, patchAt(ctx))) {
		const P = patchAt(ctx), t = +sel.slice(4), at = P.tones[t];
		body = band(`TONE ${t + 1}`,
			cell('Output', auto(S, P.common, 'Patch Output Assign', { label: 'Patch' }), auto(S, at, 'Tone Output Assign', { label: 'Tone (patch: TONE)' })),
			cell('Dry', k(at, 'Tone Dry Send Level', 'DRY')),
			cell('Sends through the MFX', k(at, 'Tone Chorus Send Level (MFX)', 'CHORUS'), k(at, 'Tone Reverb Send Level (MFX)', 'REVERB')),
			cell('Sends past the MFX', k(at, 'Tone Chorus Send Level (non MFX)', 'CHORUS'), k(at, 'Tone Reverb Send Level (non MFX)', 'REVERB')));
	} else if (/^part\d+$/.test(sel) && ofParts(mode)) {
		const p = +sel.slice(4), at = perfAt(ctx).parts[p];
		body = band(`PART ${p + 1}`,
			cell('Output', auto(S, at, 'Part Output Assign', { label: 'Assign' }), auto(S, at, 'Part Output MFX Select', { label: 'MFX' })),
			cell('Sends', k(at, 'Part Dry Send Level', 'DRY'), k(at, 'Part Chorus Send Level (CC# 93)', 'CHORUS'), k(at, 'Part Reverb Send Level (CC# 91)', 'REVERB')));
	} else if (sel === 'keys' && mode === 'RHYTHM') {
		const R = rhythmAt(ctx);
		body = band('RHYTHM SET', cell('Output', auto(S, R.common, 'Rhythm Output Assign', { label: 'Assign' })));
	} else {
		// a control's destination among the type's own, named by the parameter it moves (maps/mfx_controls.json; the
		// one that moves none is SLICER's pattern reset)
		const destinations = (at, c) => {
			const p = S.param(at, `MFX Control Assign ${c}`);
			const type = S.get(at, 'MFX Type');
			const d = ctx.fx && ctx.fx.mfx_controls ? ctx.fx.mfx_controls[type] : null;
			if (d == null)
				return p;
			const params = (ctx.fx.mfx && ctx.fx.mfx[type]) || [];
			const named = (q) => (q.section ? `${q.section} \u00b7 ${q.name}` : q.name);
			const names = d.map((n) => { const q = params.find((r) => r.n === n); return n == null ? 'Reset' : q ? named(q) : `Parameter ${n}`; });
			return { ...p, max: p.min + names.length, fmt: { ...p.fmt, labels: ['OFF', ...names] } };
		};
		const i = Math.min(m ? +m[1] - 1 : 0, B.mfx.length - 1);
		const b = B.mfx[i];
		// the types a second or third MFX takes, where the unit limits them (the Fantom's, THROUGH among them)
		const bc = i > 0 && ctx.fx && ctx.fx.mfx_bc ? [0, ...ctx.fx.mfx_bc] : null;
		body = [band(mfxName(ctx, i, B.mfx.length),
			cell('Type', select(S, b.at, 'MFX Type', bc ? { label: 'Type', only: bc } : { label: 'Type' })),
			cell('Sends', k(b.at, 'MFX Dry Send Level', 'DRY'), k(b.at, 'MFX Chorus Send Level', 'CHORUS'), k(b.at, 'MFX Reverb Send Level', 'REVERB')),
			ctx.map.has(b.at.id, 'MFX Output Assign') ? cell('Output assign', auto(S, b.at, 'MFX Output Assign', { label: 'To' })) : null),
		followType(S, b.at, 'MFX Type', () => [...sectioned(b.at),
			band('CONTROL', [[1, 2], [3, 4]].map((cs) => line(cs.map((c) => cell(`Control ${c}`, select(S, b.at, `MFX Control ${c} Source`, { label: 'Source' }),
				k(b.at, `MFX Control ${c} Sens`, 'SENS'), select(S, b.at, destinations(b.at, c), { label: 'Parameter' }))))))])];
	}
	const head = ofParts(mode) ? partBanks(ctx, 'Click a block or a part for its settings.') : h('div', { class: 'hint' }, 'Click a block for its settings.');
	// a source chosen anew changes which blocks the graph names
	if (ofParts(mode))
		S.bind(perfAt(ctx).common, (q) => { if (q && / Source$/.test(q.name)) ctx.render(true); });
	// each block's source a list of the parts by the names of what they play
	const sourceOf = (n, label) => select(S, perfAt(ctx).common, n, { label, w: 170,
		labels: (t, v) => (v === 0 ? t : `Part ${v}${v <= ctx.map.parts ? `: ${partName(ctx, v - 1).name() || '\u2014'}` : ''}`) });
	const own = ctx.map.param(perfAt(ctx).common.id, 'Chorus Source').fmt.text(0);
	const sources = ofParts(mode) ? band('SOURCES', cell(`The ${ctx.multi.toLowerCase()}\u2019s own (${own}) or a part\u2019s patch\u2019s`,
		B.mfx.map((_, i) => sourceOf(`MFX${i + 1} Source`, mfxName(ctx, i, B.mfx.length))),
		sourceOf('Chorus Source', 'Chorus'), sourceOf('Reverb Source', 'Reverb'))) : null;
	// the graph follows the sends, levels, outputs and types as they change, redrawn alone (once a frame) so a control held
	// keeps going
	const routes = (q) => !q || /Send Level|^(Chorus|Reverb) Level$|Output (Assign|Select|MFX Select)| Type$/.test(q.name);
	const watched = [...B.mfx.map((b) => b.at), B.chorus.at, B.reverb.at, ...(mode === 'PATCH' ? [patchAt(ctx).common, ...(isMulti(ctx, patchAt(ctx)) ? SPLIT_KEYS.map((n) => patchAt(ctx).key(n)) : patchAt(ctx).tones)]
		: mode === 'RHYTHM' ? [rhythmAt(ctx).common] : bankParts(ctx).map((p) => perfAt(ctx).parts[p]))];
	let first = model;
	const graph = live(watched.map((at) => watchStore(S, at, routes)), () => {
		const m = first || effectsModel(ctx, mode);
		first = null;
		return routing(ctx, m);
	}, { lazy: true });
	return [head, graph, sources, body];
}
