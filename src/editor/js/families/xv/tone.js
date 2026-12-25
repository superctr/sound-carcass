// A patch's tone on the XV family's machines (the XV-5080, the XV-3080, the Fantom, the Studio Canvases), as
// toneblocks.js assembles it (xvTones, the description at the end): WG, PITCH, TVF, TVA and OUTPUT, then LFO 1, LFO 2
// and CONTROL (the patch's matrix control and whether this tone takes it), every parameter of the tone and of its rows
// in the tone mix table; row 2's chips of the tones; PALETTE; the patch's own page; a rhythm key of four waves, each
// its WG, sharing PITCH, TVF, TVA and OUTPUT.  This file is the description: the blocks' parameters, their groups and
// lines, PALETTE's rows.  Besides it, what only the Fantom has (its controller's own page and chip) and the rhythm
// set's own page.
//
// H: what pages.js knows (groupType, filterOf, curve, go(t, block): a tone's block shown, P.at the patch's area)

import { h, stack, nameField, select, tri, waveField, biasPlot, live, watchStore } from '../../ui.js';
import { noteName } from '../../map.js';
import { ownPage, itemChips } from '../../tonepage.js';
import { toneBlocks } from '../../toneblocks.js';
import { kit, structurePicture, STRUCT_SIZE, STRUCT_LEAST, said, fewOwn } from '../../tonekit.js';

// a tone's wave group type, where its map has one (a Studio Canvas's waves are a group ID's alone); pre a rhythm key's
// wave's lead
export const groupType = (ctx, at, pre) => (ctx.map.has(at.id, `${pre}Wave Group Type`) ? `${pre}Wave Group Type` : null);

// the blocks a matrix control's destination reaches
const DEST_TO = [[/^(PCH|PIT-ATK|PIT-DCY|PIT-REL)$/, 'PITCH'], [/^(CUT|RES|TVF-ATK|TVF-DCY|TVF-REL)$/, 'TVF'], [/^(LEV|PAN|TVA-ATK|TVA-DCY|TVA-REL)$/, 'TVA'],
	[/^(DRY|CHO|REV)$/, 'OUTPUT'], [/LFO1/, 'LFO 1'], [/LFO2/, 'LFO 2'], [/^(FXM|TMT)$/, 'WG']];

// each block's parameters, a leaf's names (for INIT)
const OWN = {
	WG: /^(Wave (?!Pitch)|Tone Delay |Tone Env Mode|Tone Receive |Tone Redamper)/,
	PITCH: /^(Pitch Env |Tone Coarse Tune|Tone Fine Tune|Tone Random Pitch|Wave Pitch Keyfollow)/,
	TVF: /^TVF /,
	TVA: /^(TVA |Bias |Tone Level$|Tone Pan$|Tone Pan Keyfollow|Tone Random Pan|Tone Alternate Pan)/,
	OUTPUT: /^Tone (Output Assign|Dry Send|Chorus Send|Reverb Send)/,
	'LFO 1': /^LFO1 /, 'LFO 2': /^LFO2 /,
	CONTROL: /^Tone Control \d Switch/,
};
// a rhythm key's: its shared blocks' (PITCH, TVF, TVA, OUTPUT)
const KEY_OWN = {
	PITCH: /^(Pitch Env |Tone Coarse Tune|Tone Fine Tune|Tone Random Pitch)/,
	TVF: /^TVF /,
	TVA: /^(TVA |Tone Level$|Tone Pan$|Tone Random Pan|Tone Alternate Pan)/,
	OUTPUT: /^Tone (Output Assign|Dry Send|Chorus Send|Reverb Send)/,
};
// a rhythm key's wave's parameters' lead; its velocity range and fades
const WMT = (w) => `WMT${w + 1} `;
const velNames = (w) => ({ lower: `${WMT(w)}Velocity Range Lower`, upper: `${WMT(w)}Velocity Range Upper`, fadeLower: `${WMT(w)}Velocity Fade Width Lower`,
	fadeUpper: `${WMT(w)}Velocity Fade Width Upper` });

// the patch's switch whether its tone mix table follows the matrix control (its common's), where the map has it: on
// the tone page's CONTROL and PALETTE's
const TMT_CONTROL = { label: 'Tone mix control', x: 'TMT Control Switch' };

// a block of a tone or a rhythm key (at) in a few words: its card's line, and the line a browser shows of another
// sound's
const GLANCE = {
	WG: (ctx, at) => `gain ${said(ctx, at, 'Wave Gain')}${ctx.map.has(at.id, 'Wave FXM Switch') && ctx.store.get(at, 'Wave FXM Switch') ? ' · FXM' : ''}`,
	PITCH: (ctx, at) => `coarse ${said(ctx, at, 'Tone Coarse Tune')} · fine ${said(ctx, at, 'Tone Fine Tune')}`,
	TVF: (ctx, at) => `${said(ctx, at, 'TVF Filter Type')} · cutoff ${said(ctx, at, 'TVF Cutoff Frequency')}`,
	TVA: (ctx, at) => `level ${said(ctx, at, 'Tone Level')} · pan ${said(ctx, at, 'Tone Pan')}`,
	OUTPUT: (ctx, at) => `to ${said(ctx, at, 'Tone Output Assign')}`,
	'LFO 1': (ctx, at) => `${said(ctx, at, 'LFO1 Wave Form')} · rate ${said(ctx, at, 'LFO1 Rate')}`,
	'LFO 2': (ctx, at) => `${said(ctx, at, 'LFO2 Wave Form')} · rate ${said(ctx, at, 'LFO2 Rate')}`,
};

// ------------------------------------------------------------------ the waves and the envelopes

// a wave's name as its box shows it (null: OFF; with `named`, also where its group names no wave there), its group
// read from the parameters led by pre (a key's "WMT1 "); a tone's or a key's wave its left and right waves' names
function nameOfWave(ctx, at, pre, x, H, named = false) {
	const S = ctx.store, p = S.param(at, pre + x), v = S.get(at, p), gt = H.groupType(ctx, at, pre);
	if (p.fmt.text(p.min) === 'OFF' && v === 0)
		return null;
	const names = ctx.waveNames(gt ? S.get(at, gt) : 0, S.get(at, pre + 'Wave Group ID'));
	const k = v + (p.fmt.text(p.min) === 'OFF' ? 0 : 1);
	return (names && names[k - 1]) || (named ? null : String(k).padStart(4, '0'));
}
function wavesText(ctx, at, pre, H) {
	const l = nameOfWave(ctx, at, pre, 'Wave Number L (Mono)', H), r = nameOfWave(ctx, at, pre, 'Wave Number R', H);
	return !l && !r ? 'no wave' : !r || r === l ? l || r : `${l || 'OFF'} / ${r}`;
}

// A block's envelope's times and levels on a tone or a rhythm key (at): { times: [T1-T4], levels: [L0-L4, null where
// it has none] }
const ENV_LEAD = { PITCH: 'Pitch', TVF: 'TVF', TVA: 'TVA' };
function envNames(ctx, at, id) {
	const k = ENV_LEAD[id], has = (x) => ctx.map.has(at.id, x) && !ctx.store.param(at, x).absent;
	return { times: [1, 2, 3, 4].map((i) => `${k} Env Time ${i}`), levels: [0, 1, 2, 3, 4].map((i) => (has(`${k} Env Level ${i}`) ? `${k} Env Level ${i}` : null)) };
}
// ------------------------------------------------------------------ the controller

// The groups of the controller's page by how seldom the factory presets change them, the least changed last
const CTL_RANKS = { switches: 1, keys: 2, range: 3 };

// The Fantom's controller of a patch or a rhythm set (C its leaf): REALTIME CONTROL (the four knobs' and the four
// switches' assigns, a row each), D BEAM, and the arpeggio, or the set's rhythm pattern (w 'Arpeggio' or 'Pattern').
// The groups the factory presets leave alone most often rank after the rest.
export function xvController(ctx, C, w, shown) {
	const S = ctx.store;
	const { has, K, T, L, V, A, G, lines } = kit(ctx);
	const rank = (g, k) => g && { ...g, rank: CTL_RANKS[k] };
	const rows = (title, n, cols, row) => ({ title, cols, h: 24 + 4 * 28, node: h('div', { class: 'assigns', style: { gridTemplateColumns: `14px ${n}` } },
		[1, 2, 3, 4].map((c) => [h('i', {}, String(c)), row(c)])) });
	const knobs = rows('Knobs', '140px', 3, (c) => select(S, C, `Knob ${c} Assign`, { label: '', w: 140 }));
	const switches = rank(rows('Switches', '140px 96px', 5, (c) => [select(S, C, `Switch ${c} Assign`, { label: '', w: 140 }), select(S, C, `Switch ${c} Assign Mode`, { label: '', w: 96 })]), 'switches');
	const realtime = { id: 'REALTIME', title: 'REALTIME CONTROL', forms: [{ lines: lines([knobs, switches]) }, { lines: lines([knobs], [switches]) }] };
	const beam = { id: 'BEAM', title: 'D BEAM', forms: [{ lines: lines([G('D Beam', T(C, 'Beam Switch', 'Switch'), L(C, 'Beam Assign', 'Assign', 140), A(C, 'Beam Polarity', 'Polarity')),
		rank(G('Range', K(C, 'Beam Range Lower', 'Lower'), K(C, 'Beam Range Upper', 'Upper')), 'range')]) }] };
	const p = `${w} `;
	const play = G(w === 'Pattern' ? 'Pattern' : 'Arpeggio', T(C, p + 'Switch', 'Switch'), T(C, p + 'Hold', 'Hold'), L(C, p + 'Style', 'Style', 180), V(C, p + 'Variation', 'Variation'),
		L(C, p + 'Motif', 'Motif', 120));
	const groove = G('Groove', K(C, p + 'Accent Rate', 'Accent'), K(C, p + 'Shuffle Rate', 'Shuffle'), A(C, p + 'Shuffle Resolution', 'Resolution'));
	const keys = rank(G('Keys', A(C, p + 'Keyboard Velocity', 'Velocity'), A(C, p + 'Octave Range', 'Octaves'), V(C, p + 'Note Assign', 'Note'), T(C, p + 'Key Trigger', 'Key trigger')), 'keys');
	const arp = has(C, p + 'Switch') ? { id: 'ARP', title: w === 'Pattern' ? 'RHYTHM PATTERN' : 'ARPEGGIO', forms: [{ lines: lines([play, groove, keys]) }, { lines: lines([play], [groove, keys]) }] } : null;
	return ownPage({ key: `ctlown:${ctx.machine.id}`, shown, rows: [[realtime, beam], ...(arp ? [[arp]] : [])], narrow: [[realtime], [beam], ...(arp ? [[arp]] : [])],
		again: () => ctx.render(false) });
}

// the CONTROLLER chip of row 2, after the item's own (C the controller's leaf; w the arpeggio's or the pattern's lead):
// its arpeggio's or pattern's style, or that it is off
export function controllerChip(ctx, C, w, sel, go) {
	const S = ctx.store;
	const name = live(watchStore(S, C, (q) => !q || q.name.startsWith(w)), () => h('span', {}, S.get(C, `${w} Switch`) ? S.text(C, `${w} Style`) : `${w.toLowerCase()} off`));
	return { label: 'CONTROLLER', name, sel, go };
}

// ------------------------------------------------------------------ a rhythm set

// The rhythm set's own values: RHYTHM SET (its name and level; INIT and COPY FROM… of the whole set in its bar), MASTER
// beside it
export function xvRhythmSet(ctx, R) {
	const S = ctx.store, C = R.common;
	const { K, T, A, G } = kit(ctx);
	return fewOwn(ctx, { key: `setown:${ctx.machine.id}`, shown: `${R.at.base}:${S.name(C)}`, kind: 'RHYTHM SETS', title: 'RHYTHM SET',
		own: [[G('Rhythm set', { node: nameField(S, C, 'Name'), cols: 3, h: 50 }), G('Output', K(C, 'Rhythm Level', 'Level'))]],
		master: [[G('Tempo', A(C, 'Rhythm Clock Source', 'Clock'), K(C, 'Rhythm Tempo', 'Tempo')), G('Play', T(C, 'One Shot Mode', 'One shot'))]] });
}

// Row 2 of a rhythm set's own pages where it has a controller, under its key strip: RHYTHM SET and CONTROLLER (ctl:
// the controller's shown); H { goCommon, goController }
export function setChips(ctx, R, ctl, H) {
	const S = ctx.store;
	const name = live(watchStore(S, R.common, (q) => !q || /Name/.test(q.name)), () => h('span', {}, S.name(R.common) || '—'));
	return itemChips([{ label: 'RHYTHM SET', name, sel: !ctl, go: H.goCommon }, controllerChip(ctx, R.controller, 'Pattern', ctl, H.goController)], []);
}

// ------------------------------------------------------------------ the description

// an LFO's names after its lead ("LFO1 "), as ui.js's pictures take them
const LFO = { 'Wave Form': 'Wave Form', Offset: 'Offset', 'Delay Time': 'Delay Time', 'Fade Time': 'Fade Time', 'Fade Mode': 'Fade Mode', Rate: 'Rate' };
// a tone's rows of the tone mix table (its switch not); its key's or velocity's range and fades there
const TMT = (t) => `TMT${t + 1} `;
const TMT_ROWS = ['Keyboard Range Lower', 'Keyboard Range Upper', 'Keyboard Fade Width Lower', 'Keyboard Fade Width Upper', 'Velocity Range Lower', 'Velocity Range Upper',
	'Velocity Fade Width Lower', 'Velocity Fade Width Upper'];
const tmtRange = (t, k) => ({ lower: `${TMT(t)}${k} Range Lower`, upper: `${TMT(t)}${k} Range Upper`, fadeLower: `${TMT(t)}${k} Fade Width Lower`, fadeUpper: `${TMT(t)}${k} Fade Width Upper` });
const WAVE_L = 'Wave Number L (Mono)', WAVE_R = 'Wave Number R';
// a wave parameter's box (x; of a rhythm key's wave led by pre), which opens the wave browser
const waveBoxOf = (ctx, at, label, x, pre = '') => waveField(ctx.store, at, groupType(ctx, at, pre), pre + 'Wave Group ID', pre + x, ctx, { label, box: true });

// the patch's structure as tonekit.js's picture reads it: the pairs' types and the tones' switches, in the tone mix table
const structureOf = (S, M) => ({ watch: watchStore(S, M, (q) => !q || /^(Structure Type|Booster)|Tone Switch$/.test(q.name)),
	type: (a) => S.get(M, `Structure Type ${a} & ${a + 1}`) + 1, on: (t) => !!S.get(M, `TMT${t + 1} Tone Switch`) });

// the description itself, for a family that builds on it
export const XV_TONE = {
	envelope: (id, ctx, at) => envNames(ctx, at, id),
	own: OWN,
	keyParams: KEY_OWN,
	glance: GLANCE,
	lfo: LFO,
	lfoLead: (n) => `LFO${n} `,
	depths: [['LFO# Pitch Depth', 'PITCH', 'Pitch'], ['LFO# TVF Depth', 'TVF', 'TVF'], ['LFO# TVA Depth', 'TVA', 'TVA'], ['LFO# Pan Depth', 'TVA', 'Pan']],
	keys: [21, 108],
	// the patch's matrix control: four controllers, each its source and four destinations with their sensitivities, a
	// tone whether it takes each; the patch's switch whether its tone mix table follows them beside them
	controls: [],
	control: { kind: 'matrix', count: 4, title: (c) => `Matrix control ${c}`, source: (c) => `Matrix Control ${c} Source`, dest: (c, d) => `Matrix Control ${c} Destination ${d}`,
		depth: (c, d) => `Matrix Control ${c} Sens ${d}`, sw: (c, d) => `Tone Control ${c} Switch ${d}`, heads: ['Source', 'Moves', 'Sens', 'This tone'],
		widths: { sourceW: 116, targetW: 90, rangeW: 124 }, to: DEST_TO, side: ({ G, T }, C) => [G(TMT_CONTROL.label, T(C, TMT_CONTROL.x, 'Switch'))] },
	// the tones' switches, key and velocity ranges and their fades in the tone mix table
	held: { leaf: (P) => P.tmt, sw: (t) => `${TMT(t)}Tone Switch`, rows: (t) => TMT_ROWS.map((x) => TMT(t) + x), key: (t) => tmtRange(t, 'Keyboard'), vel: (S, M, t) => tmtRange(t, 'Velocity'),
		lead: (t) => `${TMT(t)}Keyboard`, watch: /Tone Switch$/, said: 'its key and velocity ranges' },
	keyRanges: true,
	// a tone's left and right waves, named by their group (a tone switched off whose wave has no name, as a Studio
	// Canvas's unused tones: no wave, not a number)
	wave: { text: (ctx, at, H, pre) => wavesText(ctx, at, pre, H), name: (ctx, at, H, off, pre = '') => nameOfWave(ctx, at, pre, WAVE_L, H, off),
		boxes: (ctx, at, H, pre = '') => [waveBoxOf(ctx, at, '', WAVE_L, pre), ...(nameOfWave(ctx, at, pre, WAVE_R, H) && nameOfWave(ctx, at, pre, WAVE_R, H) !== nameOfWave(ctx, at, pre, WAVE_L, H) ? [waveBoxOf(ctx, at, '', WAVE_R, pre)] : [])],
		box: (ctx, at, label, x, pre = '') => waveBoxOf(ctx, at, label, x, pre), whileOn: true, watch: /^Wave (Group|Number)/ },
	// CONTROLLER after PATCH, where the patch has a controller (the Fantom's)
	chips: (ctx, P, t, H, own) => (P.controller ? [controllerChip(ctx, P.controller, 'Arpeggio', t == null && own === 'CONTROLLER', H.goController)] : []),

	blocks: (ctx, at, C, { K, T, W, L, V, G, CV, SW, graph, lines, text, sl, menu, shows, waveBox, ranges, leaf, t, H }) => ({
		WG: { card: [['Gain', shows(at, () => text(at, 'Wave Gain'))],
			['FXM', shows(at, () => (ctx.store.get(at, 'Wave FXM Switch') ? `color ${text(at, 'Wave FXM Color')} · ${text(at, 'Wave FXM Depth')}` : 'off'))],
			['Keys', shows(leaf, () => `${noteName(ctx.store.get(leaf, tmtRange(t, 'Keyboard').lower))}–${noteName(ctx.store.get(leaf, tmtRange(t, 'Keyboard').upper))}`)]],
		lines: lines([G('Wave', { node: waveBox(at, 'Left (or mono)', WAVE_L), cols: 3, h: 50 }, { node: waveBox(at, 'Right', WAVE_R), cols: 3, h: 50 },
			W(at, 'Wave Gain', 'Gain', 4), T(at, 'Wave Tempo Sync', 'Tempo sync'))],
		[G('FXM', T(at, 'Wave FXM Switch', 'Switch'), W(at, 'Wave FXM Color', 'Color', 4), K(at, 'Wave FXM Depth', 'Depth')),
			G('Tone delay', L(at, 'Tone Delay Mode', 'Mode', 120), K(at, 'Tone Delay Time', 'Time')),
			G('Receives', SW(T(at, 'Tone Receive Bender', 'Bender'), T(at, 'Tone Receive Expression', 'Expression'), T(at, 'Tone Receive Hold-1', 'Hold-1'),
				T(at, 'Tone Redamper Switch', 'Redamper')))],
		[ranges(), G('Modes', W(at, 'Tone Env Mode', 'Envelopes'), W(at, 'Tone Receive Pan Mode', 'Pan received'))]) },
		PITCH: { card: [['Coarse', sl('Tone Coarse Tune')], ['Fine', sl('Tone Fine Tune')], ['Env depth', sl('Pitch Env Depth')]],
			lines: lines([G('Pitch', K(at, 'Tone Coarse Tune', 'Coarse'), K(at, 'Tone Fine Tune', 'Fine'), K(at, 'Tone Random Pitch Depth', 'Random'), K(at, 'Wave Pitch Keyfollow', 'Keyfollow')),
				G('Envelope', K(at, 'Pitch Env Depth', 'Depth'), K(at, 'Pitch Env Velocity Sens', 'Vel sens')),
				G('Times', K(at, 'Pitch Env Time 1 Velocity Sens', 'T1 vel'), K(at, 'Pitch Env Time 4 Velocity Sens', 'T4 vel'), K(at, 'Pitch Env Time Keyfollow', 'Time KF'))]) },
		TVF: { card: [['Type', menu(at, 'TVF Filter Type')], ['Cutoff', sl('TVF Cutoff Frequency')], ['Resonance', sl('TVF Resonance')]],
			lines: lines([G('Filter', W(at, 'TVF Filter Type', 'Type'), K(at, 'TVF Cutoff Frequency', 'Cutoff'), K(at, 'TVF Resonance', 'Resonance'), K(at, 'TVF Resonance Velocity Sens', 'Res vel')),
				graph(5, 84, (w) => H.filterOf(ctx, at, { w, h: 70 }), null)],
			[G('Cutoff', K(at, 'TVF Cutoff Keyfollow', 'Keyfollow'), CV(at, 'TVF Cutoff Velocity Curve', 'Vel curve'), K(at, 'TVF Cutoff Velocity Sens', 'Vel sens')),
				G('Envelope', K(at, 'TVF Env Depth', 'Depth'), CV(at, 'TVF Env Velocity Curve', 'Vel curve'), K(at, 'TVF Env Velocity Sens', 'Vel sens')),
				G('Times', K(at, 'TVF Env Time 1 Velocity Sens', 'T1 vel'), K(at, 'TVF Env Time 4 Velocity Sens', 'T4 vel'), K(at, 'TVF Env Time Keyfollow', 'Time KF'))]) },
		TVA: { card: [['Level', sl('Tone Level')], ['Pan', sl('Tone Pan')], ['Vel sens', sl('TVA Level Velocity Sens')]],
			lines: lines([G('Bias', W(at, 'Bias Direction', 'Direction'), V(at, 'Bias Position', 'Point'), K(at, 'Bias Level', 'Level'),
				graph(6, 84, (w) => biasPlot(ctx.store, at, { w, h: 60 })))],
			[G('Level', K(at, 'Tone Level', 'Level'), CV(at, 'TVA Level Velocity Curve', 'Vel curve'), K(at, 'TVA Level Velocity Sens', 'Vel sens')),
				G('Pan', K(at, 'Tone Pan', 'Pan'), K(at, 'Tone Pan Keyfollow', 'Keyfollow'), K(at, 'Tone Random Pan Depth', 'Random'), K(at, 'Tone Alternate Pan Depth', 'Alternate')),
				G('Times', K(at, 'TVA Env Time 1 Velocity Sens', 'T1 vel'), K(at, 'TVA Env Time 4 Velocity Sens', 'T4 vel'), K(at, 'TVA Env Time Keyfollow', 'Time KF'))]) },
	}),
	// OUTPUT of a tone, or (key) of a rhythm key: where it goes, its dry level and its sends through and past the MFX
	output: ({ K, L, G, lines, sl, menu }, at, key) => {
		const mfx = key ? '' : ' (MFX)';
		return { card: [['Output', menu(at, 'Tone Output Assign')], ['Dry', sl('Tone Dry Send Level')], ['Chorus', sl(`Tone Chorus Send Level${mfx}`)], ['Reverb', sl(`Tone Reverb Send Level${mfx}`)]],
			lines: lines([G('Output', L(at, 'Tone Output Assign', 'To', 116), K(at, 'Tone Dry Send Level', 'Dry')),
				G('Sends through the MFX', K(at, `Tone Chorus Send Level${mfx}`, 'Chorus'), K(at, `Tone Reverb Send Level${mfx}`, 'Reverb')),
				G('Sends past the MFX', K(at, 'Tone Chorus Send Level (non MFX)', 'Chorus'), K(at, 'Tone Reverb Send Level (non MFX)', 'Reverb'))]) };
	},
	lfoLines: ({ K, T, W, L, G, lines }, at, { f, p, depths }) => lines(
		[G('Wave', L(at, f('Wave Form'), 'Form', 116), K(at, f('Rate'), 'Rate'), K(at, p + 'Rate Detune', 'Detune'), T(at, p + 'Key Trigger', 'Key trigger')),
			G('Offset', W(at, f('Offset'), '', 5))],
		[G('Delay', K(at, f('Delay Time'), 'Time'), K(at, p + 'Delay Time Keyfollow', 'Keyfollow')), G('Fade', W(at, f('Fade Mode'), 'Mode'), K(at, f('Fade Time'), 'Time')),
			G('Depth', ...depths.map(([x, label]) => K(at, x, label)))]),
	// CONTROL: the patch's four controllers, two by two
	controlLines: ({ lines, ctlGroup }) => lines([ctlGroup(1), ctlGroup(2)], [ctlGroup(3), ctlGroup(4)]),

	// PALETTE's rows in the order the unit's own pages list them; a tone's rows of the tone mix table WG's
	palette: ({ R, of, sub, pair, flags, waveRow, faders, leaf }) => {
		const RM = (label, x, kind) => of(label, (i) => [leaf, TMT(i) + x], kind);
		const span = (label, k) => pair(label, (i) => [leaf, tmtRange(i, k).lower, tmtRange(i, k).upper]);
		return {
			WG: [waveRow('Wave', WAVE_L), waveRow('Wave, right', WAVE_R), R('Gain', 'Wave Gain'), R('Tempo sync', 'Wave Tempo Sync'),
				R('FXM', 'Wave FXM Switch'), R('FXM color', 'Wave FXM Color'), R('FXM depth', 'Wave FXM Depth'), R('Delay mode', 'Tone Delay Mode'), R('Delay time', 'Tone Delay Time'),
				flags('Receives', [['Bender', 'Tone Receive Bender'], ['Expr', 'Tone Receive Expression'], ['Hold-1', 'Tone Receive Hold-1'], ['Redamp', 'Tone Redamper Switch']]),
				R('Pan received', 'Tone Receive Pan Mode'), R('Envelope mode', 'Tone Env Mode'),
				sub('Key range'), span('Keys', 'Keyboard'), RM('Fade lower', 'Keyboard Fade Width Lower'), RM('Fade upper', 'Keyboard Fade Width Upper'),
				sub('Velocity range'), span('Velocity', 'Velocity'), RM('Fade lower', 'Velocity Fade Width Lower'), RM('Fade upper', 'Velocity Fade Width Upper')],
			PITCH: [R('Coarse', 'Tone Coarse Tune'), R('Fine', 'Tone Fine Tune'), R('Random', 'Tone Random Pitch Depth'), R('Keyfollow', 'Wave Pitch Keyfollow'),
				sub('Envelope'), R('Depth', 'Pitch Env Depth'), R('Time keyfollow', 'Pitch Env Time Keyfollow'), R('Velocity sens', 'Pitch Env Velocity Sens'),
				R('T1 velocity sens', 'Pitch Env Time 1 Velocity Sens'), R('T4 velocity sens', 'Pitch Env Time 4 Velocity Sens'), faders('PITCH')],
			TVF: [R('Filter type', 'TVF Filter Type'), R('Cutoff', 'TVF Cutoff Frequency'), R('Resonance', 'TVF Resonance'), R('Resonance velocity', 'TVF Resonance Velocity Sens'),
				R('Cutoff keyfollow', 'TVF Cutoff Keyfollow'), R('Cutoff velocity curve', 'TVF Cutoff Velocity Curve'), R('Cutoff velocity sens', 'TVF Cutoff Velocity Sens'),
				sub('Envelope'), R('Depth', 'TVF Env Depth'), R('Time keyfollow', 'TVF Env Time Keyfollow'), R('Velocity sens', 'TVF Env Velocity Sens'),
				R('T1 velocity sens', 'TVF Env Time 1 Velocity Sens'), R('T4 velocity sens', 'TVF Env Time 4 Velocity Sens'), R('Velocity curve', 'TVF Env Velocity Curve'), faders('TVF')],
			TVA: [R('Level', 'Tone Level'), R('Velocity curve', 'TVA Level Velocity Curve'), R('Velocity sens', 'TVA Level Velocity Sens'),
				R('Bias level', 'Bias Level'), R('Bias point', 'Bias Position', 'num'), R('Bias direction', 'Bias Direction'),
				R('Pan', 'Tone Pan'), R('Pan keyfollow', 'Tone Pan Keyfollow'), R('Random pan', 'Tone Random Pan Depth'), R('Alternate pan', 'Tone Alternate Pan Depth'),
				sub('Envelope'), R('Time keyfollow', 'TVA Env Time Keyfollow'), R('T1 velocity sens', 'TVA Env Time 1 Velocity Sens'), R('T4 velocity sens', 'TVA Env Time 4 Velocity Sens'),
				faders('TVA')],
			OUTPUT: [R('Output', 'Tone Output Assign'), R('Dry', 'Tone Dry Send Level'), sub('Sends through the MFX'), R('Chorus', 'Tone Chorus Send Level (MFX)'),
				R('Reverb', 'Tone Reverb Send Level (MFX)'), sub('Sends past the MFX'), R('Chorus', 'Tone Chorus Send Level (non MFX)'), R('Reverb', 'Tone Reverb Send Level (non MFX)')],
		};
	},
	paletteLfo: ({ R, sub }, f, n, depths) => {
		const p = `LFO${n} `;
		return [R('Wave form', f('Wave Form')), R('Offset', f('Offset')), R('Rate', f('Rate')), R('Rate detune', p + 'Rate Detune'), R('Delay time', f('Delay Time')),
			R('Delay keyfollow', p + 'Delay Time Keyfollow'), R('Fade mode', f('Fade Mode')), R('Fade time', f('Fade Time')), R('Key trigger', p + 'Key Trigger'),
			sub('Depth'), ...depths.map(([x, label]) => R(label, x))];
	},
	// CONTROL: a controller its source, then its destinations, each with the tones' switches; the tone mix control last
	paletteControl: ({ one, sub, source, dests }, C) => [...[1, 2, 3, 4].flatMap((c) => [sub(''), { label: `Source ${c}`, all: source(c) }, ...dests(c)]),
		...((r) => (r ? [sub(''), r] : []))(one(TMT_CONTROL.label, C, TMT_CONTROL.x))],

	// The patch's own values: PATCH, MASTER (the offsets with it) and VOICE, then STRUCTURE with PLAY at its right (a
	// Studio Canvas's vibrato in PLAY); INIT and COPY FROM… of the whole patch in PATCH's bar.  A Multi-Partial Patch's
	// (multi) has no structure.
	patch: (ctx, P, H, { has, K, T, L, W, V, A, G, lines, rank, tools }, multi) => {
		const S = ctx.store, C = P.common, M = P.tmt;
		const name = { node: nameField(S, C, 'Name'), cols: 3, h: 50 }, cat = L(C, 'Patch Category', 'Category', 186);
		const out = G('Output', K(C, 'Patch Level', 'Level'), K(C, 'Patch Pan', 'Pan'));
		const tune = G('Tune', K(C, 'Octave Shift', 'Octave'), K(C, 'Patch Coarse Tune', 'Coarse'), K(C, 'Patch Fine Tune', 'Fine'),
			has(C, 'Stretch Tune Depth') ? W(C, 'Stretch Tune Depth', 'Stretch', 1) : null);
		const mono = rank(G('Mono', A(C, 'Mono/Poly', 'Mono / poly'), T(C, 'Legato Switch', 'Legato'), T(C, 'Legato Retrigger', 'Retrigger')), 'mono');
		const porta = rank(G('Portamento', T(C, 'Portamento Switch', 'Switch'), A(C, 'Portamento Mode', 'Mode'), A(C, 'Portamento Type', 'Type'),
			A(C, 'Portamento Start', 'Start'), V(C, 'Portamento Time', 'Time')), 'porta');
		const bend = rank(G('Bend range', V(C, 'Pitch Bend Range Up', 'Up'), V(C, 'Pitch Bend Range Down', 'Down')), 'bend');
		// (the tone type where the machine takes it)
		const voice = rank(G('Voice', A(C, 'Patch Priority', 'Priority'), K(C, 'Analog Feel', 'Analog feel'), A(C, 'Tone Type', 'Tone type')), 'voice');
		const tempo = rank(G('Tempo', A(C, 'Patch Clock Source', 'Clock'), K(C, 'Patch Tempo', 'Tempo'), T(C, 'One Shot Mode', 'One shot')), 'tempo');
		const offsets = rank(G('Offsets', ...['Cutoff', 'Resonance', 'Attack Time', 'Release Time', 'Velocity Sens'].map((n) => K(C, `${n} Offset`, n.replace(' Time', '').replace(' Sens', '')))), 'offsets');
		// a Studio Canvas's vibrato, the patch's own
		const vib = rank(G('Vibrato', L(C, 'Vibrato Form', 'Form', 90), K(C, 'Vibrato Rate', 'Rate')), 'vibrato');
		const vibDelay = rank(G('Vibrato delay', K(C, 'Vibrato Delay Time', 'Time'), K(C, 'Vibrato Fade Time', 'Fade')), 'vibDelay');
		const vibDepth = rank(G('Vibrato depth', K(C, 'Vibrato Pitch Depth', 'Pitch'), K(C, 'Vibrato TVF Depth', 'TVF'), K(C, 'Vibrato TVA Depth', 'TVA')), 'vibDepth');
		const pair = (a) => G(`Tones ${a} and ${a + 1}`, L(M, `Structure Type ${a} & ${a + 1}`, 'Type', 50), { ...W(M, `Booster ${a} & ${a + 1}`, 'Booster', 4), cols: 3 });
		// (the type over the booster)
		const tall = (a) => { const g = pair(a); return { title: g.title, node: stack(g.items.map((i) => i.node)), cols: 3, h: 104 }; };
		const vel = G('Velocity', A(M, 'TMT Velocity Control', 'Control'));
		const patch = { id: 'PATCH', title: 'PATCH', tools, forms: [{ lines: lines([G('Patch', name, cat)]) },
			{ lines: lines([{ title: 'Patch', node: stack(name.node, cat.node), cols: Math.max(3, cat.cols), h: 104 }]) }] };
		const master = { id: 'MASTER', title: 'MASTER', forms: [{ lines: lines([out, tune, offsets]) }] };
		const structure = { id: 'STRUCTURE', title: 'STRUCTURE', forms: [{ lines: lines([pair(1)], [pair(3)]), side: vel }, { lines: lines([tall(1)], [tall(3)]), side: vel }, { lines: lines([pair(1)], [pair(3)], [vel]) },
			{ lines: lines([pair(1), pair(3), vel]) }],
			picture: { title: 'Tones', ...STRUCT_SIZE, least: STRUCT_LEAST, grow: 1.5, draw: (w, hh) => structurePicture(structureOf(S, M), H, w, hh) } };
		const play = { id: 'PLAY', title: 'PLAY', forms: vib ? [{ lines: lines([vib, vibDelay], [vibDepth], [mono, bend], [porta]) }]
			: [{ lines: lines([mono, bend], [porta]) }, { lines: lines([mono, porta, bend]) }] };
		const more = { id: 'VOICE', title: 'VOICE', forms: [{ lines: lines([voice, tempo]) }] };
		if (multi)
			return { key: 'multi', rows: [[patch, master, more], [play]], narrow: [[patch, master], [play], [more]] };
		return { rows: [[patch, master, more], [structure, play]], narrow: [[patch, master], [structure], [play], [more]] };
	},

	// A rhythm key: four waves, each its WG, sharing PITCH, TVF, TVA and OUTPUT; its own page's wave rows; its chip's name
	keyWaves: { n: 4, lead: WMT, sw: 'Wave Switch', vel: velNames, wave: WAVE_L,
		rows: [['Wave Level', 'Level'], ['Wave Pan', 'Pan'], ['Velocity Range Lower', 'Vel lo'], ['Velocity Range Upper', 'Vel hi']] },
	keyTag: { watch: /Name/, text: (S, K) => S.name(K) || '—' },
	// wave w's WG (its lead p), the shared blocks (TVF's second line a little lower, on smaller knobs and curves, so that
	// the sections with an envelope fit under the key strip)
	key: (ctx, K, { K: Kn, T, W, L, V, G, CV, graph, lines, text, sl, menu, shows, waveBox, velRange, small, w, p, H }) => {
		const S = ctx.store;
		return {
			WG: { card: [['Level', sl(p + 'Wave Level')], ['Pan', sl(p + 'Wave Pan')], ['Velocity', shows(K, () => `${S.get(K, velNames(w).lower)}–${S.get(K, velNames(w).upper)}`)]],
				lines: lines([G('Wave', { node: waveBox(K, 'Left (or mono)', WAVE_L, p), cols: 3, h: 50 }, { node: waveBox(K, 'Right', WAVE_R, p), cols: 3, h: 50 },
					V(K, p + 'Wave Gain', 'Gain'), T(K, p + 'Wave Tempo Sync', 'Tempo sync')),
				G('Tune', V(K, p + 'Wave Coarse Tune', 'Coarse'), V(K, p + 'Wave Fine Tune', 'Fine'))],
				[G('FXM', T(K, p + 'Wave FXM Switch', 'Switch'), W(K, p + 'Wave FXM Color', 'Color'), Kn(K, p + 'Wave FXM Depth', 'Depth')),
					G('Level', Kn(K, p + 'Wave Level', 'Level'), Kn(K, p + 'Wave Pan', 'Pan'), T(K, p + 'Wave Random Pan Switch', 'Random pan'),
						{ node: tri(S, K, p + 'Wave Alternate Pan Switch', { label: 'Alternate' }), cols: 1, h: 70 }),
					velRange()]) },
			PITCH: { tag: () => `note ${text(K, 'Tone Coarse Tune')} · fine ${text(K, 'Tone Fine Tune')}`,
				card: [['Note', sl('Tone Coarse Tune')], ['Fine', sl('Tone Fine Tune')], ['Env depth', sl('Pitch Env Depth')]],
				lines: lines([G('Pitch', Kn(K, 'Tone Coarse Tune', 'Note'), Kn(K, 'Tone Fine Tune', 'Fine'), Kn(K, 'Tone Random Pitch Depth', 'Random')),
					G('Envelope', Kn(K, 'Pitch Env Depth', 'Depth'), Kn(K, 'Pitch Env Velocity Sens', 'Vel sens')),
					G('Times', Kn(K, 'Pitch Env Time 1 Velocity Sens', 'T1 vel'), Kn(K, 'Pitch Env Time 4 Velocity Sens', 'T4 vel'))]) },
			TVF: { tag: () => `${text(K, 'TVF Filter Type')} · cutoff ${text(K, 'TVF Cutoff Frequency')}`,
				card: [['Type', menu(K, 'TVF Filter Type')], ['Cutoff', sl('TVF Cutoff Frequency')], ['Resonance', sl('TVF Resonance')]],
				lines: lines([G('Filter', W(K, 'TVF Filter Type', 'Type'), Kn(K, 'TVF Cutoff Frequency', 'Cutoff'), Kn(K, 'TVF Resonance', 'Resonance'), Kn(K, 'TVF Resonance Velocity Sens', 'Res vel')),
					graph(5, 84, (ww) => H.filterOf(ctx, K, { w: ww, h: 70 }), null)],
				[G('Cutoff', small.CV(K, 'TVF Cutoff Velocity Curve', 'Vel curve'), small.K(K, 'TVF Cutoff Velocity Sens', 'Vel sens')),
					G('Envelope', small.K(K, 'TVF Env Depth', 'Depth'), small.CV(K, 'TVF Env Velocity Curve Type', 'Vel curve'), small.K(K, 'TVF Env Velocity Sens', 'Vel sens')),
					G('Times', small.K(K, 'TVF Env Time 1 Velocity Sens', 'T1 vel'), small.K(K, 'TVF Env Time 4 Velocity Sens', 'T4 vel'))]) },
			TVA: { tag: () => `level ${text(K, 'Tone Level')} · pan ${text(K, 'Tone Pan')}`,
				card: [['Level', sl('Tone Level')], ['Pan', sl('Tone Pan')], ['Vel sens', sl('TVA Level Velocity Sens')]],
				lines: lines([G('Level', Kn(K, 'Tone Level', 'Level'), CV(K, 'TVA Level Velocity Curve', 'Vel curve'), Kn(K, 'TVA Level Velocity Sens', 'Vel sens')),
					G('Pan', Kn(K, 'Tone Pan', 'Pan'), Kn(K, 'Tone Random Pan Depth', 'Random'), Kn(K, 'Tone Alternate Pan Depth', 'Alternate')),
					G('Times', Kn(K, 'TVA Env Time 1 Velocity Sens', 'T1 vel'), Kn(K, 'TVA Env Time 4 Velocity Sens', 'T4 vel'))]) },
		};
	},
	// PALETTE on a rhythm key: a row a wave's (WG), a row the key's across the columns (the shared blocks)
	keyPalette: ({ of, one, sub, span, waveRow, faders }, K) => {
		const RW = (label, x, kind) => of(label, (i) => [K, WMT(i) + x], kind);
		const RK = (label, x) => one(label, K, x);
		return {
			WG: [waveRow('Wave', WAVE_L), waveRow('Wave, right', WAVE_R), RW('Gain', 'Wave Gain'), RW('Tempo sync', 'Wave Tempo Sync'),
				RW('FXM', 'Wave FXM Switch'), RW('FXM color', 'Wave FXM Color'), RW('FXM depth', 'Wave FXM Depth'), RW('Coarse', 'Wave Coarse Tune'), RW('Fine', 'Wave Fine Tune'),
				RW('Level', 'Wave Level'), RW('Pan', 'Wave Pan'), RW('Random pan', 'Wave Random Pan Switch'), RW('Alternate pan', 'Wave Alternate Pan Switch'),
				sub('Velocity range'), span('Velocity', (i) => [K, velNames(i).lower, velNames(i).upper]), RW('Fade lower', 'Velocity Fade Width Lower'), RW('Fade upper', 'Velocity Fade Width Upper')],
			PITCH: [RK('Note', 'Tone Coarse Tune'), RK('Fine', 'Tone Fine Tune'), RK('Random', 'Tone Random Pitch Depth'),
				sub('Envelope'), RK('Depth', 'Pitch Env Depth'), RK('Velocity sens', 'Pitch Env Velocity Sens'), RK('T1 velocity sens', 'Pitch Env Time 1 Velocity Sens'),
				RK('T4 velocity sens', 'Pitch Env Time 4 Velocity Sens'), faders('PITCH')],
			TVF: [RK('Filter type', 'TVF Filter Type'), RK('Cutoff', 'TVF Cutoff Frequency'), RK('Resonance', 'TVF Resonance'), RK('Resonance velocity', 'TVF Resonance Velocity Sens'),
				RK('Cutoff velocity curve', 'TVF Cutoff Velocity Curve'), RK('Cutoff velocity sens', 'TVF Cutoff Velocity Sens'),
				sub('Envelope'), RK('Depth', 'TVF Env Depth'), RK('Velocity sens', 'TVF Env Velocity Sens'), RK('T1 velocity sens', 'TVF Env Time 1 Velocity Sens'),
				RK('T4 velocity sens', 'TVF Env Time 4 Velocity Sens'), RK('Velocity curve', 'TVF Env Velocity Curve Type'), faders('TVF')],
			TVA: [RK('Level', 'Tone Level'), RK('Velocity curve', 'TVA Level Velocity Curve'), RK('Velocity sens', 'TVA Level Velocity Sens'),
				RK('Pan', 'Tone Pan'), RK('Random pan', 'Tone Random Pan Depth'), RK('Alternate pan', 'Tone Alternate Pan Depth'),
				sub('Envelope'), RK('T1 velocity sens', 'TVA Env Time 1 Velocity Sens'), RK('T4 velocity sens', 'TVA Env Time 4 Velocity Sens'), faders('TVA')],
			OUTPUT: [RK('Output', 'Tone Output Assign'), RK('Dry', 'Tone Dry Send Level'), sub('Sends through the MFX'), RK('Chorus', 'Tone Chorus Send Level'),
				RK('Reverb', 'Tone Reverb Send Level'), sub('Sends past the MFX'), RK('Chorus', 'Tone Chorus Send Level (non MFX)'), RK('Reverb', 'Tone Reverb Send Level (non MFX)')],
		};
	},
	// The key's own values: KEY (its name, how its waves follow velocity) and PLAYING (how it plays); the groups the
	// factory presets leave alone most often rank after the rest
	keyOwn: (K, { T, L, V, W, A, G, lines, rank, store }) => {
		const name = { node: nameField(store, K, 'Name'), cols: 3, h: 50 };
		const voices = rank(G('Voices', A(K, 'Assign Type', 'Assign'), L(K, 'Mute Group', 'Mute group', 70)), 'voices');
		const env = rank(G('Envelope', A(K, 'Tone Env Mode', 'Mode')), 'env');
		const vel = rank(G('Velocity', W(K, 'WMT Velocity Control', 'Control', 3)), 'vel');
		const bend = rank(G('Bend', V(K, 'Tone Pitch Bend Range', 'Range')), 'bend');
		const rx = rank(G('Receives', T(K, 'Tone Receive Expression', 'Expression'), T(K, 'Tone Receive Hold-1', 'Hold-1'), A(K, 'Tone Receive Pan Mode', 'Pan')), 'rx');
		return { own: [[G('Key', name), vel]], narrow: [[G('Key', name)], [vel]],
			more: [{ id: 'PLAYING', title: 'PLAYING', forms: [{ lines: lines([voices, env, bend, rx]) }, { lines: lines([voices, env], [bend, rx]) }] }] };
	},
};
export const xvTones = toneBlocks(XV_TONE);
