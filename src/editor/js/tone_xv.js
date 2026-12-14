// A patch's tone on the XV family's machines (the XV-5080, the XV-3080, the Fantom, the Studio Canvases), on
// tonepage.js: WG, PITCH, TVF, TVA and OUTPUT, then LFO 1, LFO 2 and CONTROL (the patch's matrix control and whether
// this tone takes it), every parameter of the tone and of its row in the tone mix table; row 2's chips of the tones.
//
// xvTone(ctx, P, t, block, H) -> node: tone t (0-3) of the patch P (pages_xv.js patchAt) with `block` chosen.
// H: what pages_xv.js knows (groupType, filterOf, curve, go(t, block): a tone's block shown, P.at the patch's area)

import { h, stack, nameField, knob, toggle, choice, select, num, tri, waveField, biasPlot, lfoPlot, rangesPicture, velocityRanges, lfoTimeline, live, watchStore, picture, envelopeSet } from './ui.js';
import { slider, copyPairs, confirmCopy } from './strips.js';
import { word } from './words.js';
import { noteName } from './map.js';
import { tonePage, ownPage, itemChips, keyTakers } from './tonepage.js';
import { palettePage } from './palette.js';
import { assignGroup } from './fxpage.js';
import { KEY_BLOCKS, TONE_COLORS, LFO_COLOR, initTool, keyTools, toneTools, keyOntoKey, kit, envKit, structurePicture, STRUCT_SIZE, STRUCT_LEAST, chipRange, sysControls, paired, keyOf, envHeld, legend, toneCarry as carryTones, blockFrom as fromBlock,
	keyFrom as fromKey, said, soundTools, fewOwn, tonesSaid, palCell, palFaders, palRows, palEnvelope, together, linkTones, sectionsOf } from './tonekit.js';

export { TONE_BLOCKS, toneSub, toneOf } from './tonekit.js';

// the ranges' picture at most this tall
const TALL_RANGES = 520;

// the blocks a mover reaches through what it sets: an LFO's depths, a matrix control's destinations
const LFO_TO = [['Pitch Depth', 'PITCH'], ['TVF Depth', 'TVF'], ['TVA Depth', 'TVA'], ['Pan Depth', 'TVA']];
const DEST_TO = [[/^(PCH|PIT-ATK|PIT-DCY|PIT-REL)$/, 'PITCH'], [/^(CUT|RES|TVF-ATK|TVF-DCY|TVF-REL)$/, 'TVF'], [/^(LEV|PAN|TVA-ATK|TVA-DCY|TVA-REL)$/, 'TVA'],
	[/^(DRY|CHO|REV)$/, 'OUTPUT'], [/LFO1/, 'LFO 1'], [/LFO2/, 'LFO 2'], [/^(FXM|TMT)$/, 'WG']];
const destBlock = (t) => (DEST_TO.find(([re]) => re.test(t)) || [])[1] || null;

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

// the patch's switch whether its tone mix table follows the matrix control (its common's), where the map has it: on
// the tone page's CONTROL and PALETTE's
const TMT_CONTROL = { label: 'Tone mix control', x: 'TMT Control Switch' };

// a block of a tone or a rhythm key (at) in a few words: its card's line, and the line a browser shows of another
// sound's; THUMB its small picture, where it has one
const GLANCE = {
	WG: (ctx, at) => `gain ${said(ctx, at, 'Wave Gain')}${ctx.map.has(at.id, 'Wave FXM Switch') && ctx.store.get(at, 'Wave FXM Switch') ? ' · FXM' : ''}`,
	PITCH: (ctx, at) => `coarse ${said(ctx, at, 'Tone Coarse Tune')} · fine ${said(ctx, at, 'Tone Fine Tune')}`,
	TVF: (ctx, at) => `${said(ctx, at, 'TVF Filter Type')} · cutoff ${said(ctx, at, 'TVF Cutoff Frequency')}`,
	TVA: (ctx, at) => `level ${said(ctx, at, 'Tone Level')} · pan ${said(ctx, at, 'Tone Pan')}`,
	OUTPUT: (ctx, at) => `to ${said(ctx, at, 'Tone Output Assign')}`,
	'LFO 1': (ctx, at) => `${said(ctx, at, 'LFO1 Wave Form')} · rate ${said(ctx, at, 'LFO1 Rate')}`,
	'LFO 2': (ctx, at) => `${said(ctx, at, 'LFO2 Wave Form')} · rate ${said(ctx, at, 'LFO2 Rate')}`,
};
const THUMB = {
	PITCH: (ctx, at) => envs(ctx, at).envThumb('PITCH'),
	TVF: (ctx, at) => envs(ctx, at).envThumb('TVF'),
	TVA: (ctx, at) => envs(ctx, at).envThumb('TVA'),
	'LFO 1': (ctx, at) => (w, hh) => lfoPlot(ctx.store, at, 'LFO1 ', { w, h: hh, color: LFO_COLOR['LFO 1'] }),
	'LFO 2': (ctx, at) => (w, hh) => lfoPlot(ctx.store, at, 'LFO2 ', { w, h: hh, color: LFO_COLOR['LFO 2'] }),
};

// ------------------------------------------------------------------ what a block is, to INIT and to copy

// A tone's block's parameters as [leaf, parameter] pairs, in the same order from tone to tone and patch to patch: what
// INIT sets and a copy takes.  Its leaf's that OWN names (its section's), and with WG the tone's key and velocity
// ranges in the tone mix table; the whole tone (id null) every parameter of its leaf and those ranges, its switch not.
export function toneParams(ctx, P, t, id) {
	const at = P.tones[t], n = `TMT${t + 1} `;
	const mine = ctx.map.block(at.id).params.filter((q) => !q.absent && (!id || OWN[id].test(q.name))).map((q) => [at, q]);
	const ranges = !id || id === 'WG' ? ctx.map.block(P.tmt.id).params.filter((q) => !q.absent && q.name.startsWith(n) && /^(Keyboard|Velocity) /.test(q.name.slice(n.length))).map((q) => [P.tmt, q]) : [];
	return [...mine, ...ranges];
}
// a rhythm key's wave's parameters (its WG), its switch not; a shared block's (id), the whole key's (id null)
function waveParams(ctx, K, w) {
	const p = WMT(w);
	return ctx.map.block(K.id).params.filter((q) => !q.absent && q.name.startsWith(p) && q.name !== `${p}Wave Switch`).map((q) => [K, q]);
}
function keyParams(ctx, K, id) {
	return ctx.map.block(K.id).params.filter((q) => !q.absent && (!id || KEY_OWN[id].test(q.name))).map((q) => [K, q]);
}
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
// The envelopes of a tone or a rhythm key (at), on one time scale (tonekit.js envKit), the pictures at least min high
function envs(ctx, at, min = 150) {
	return envKit(ctx, [['PITCH', 'accent'], ['TVF', 'orange'], ['TVA', 'green']].map(([id, color]) => ({ id, name: id, color, at, ...envNames(ctx, at, id) })), min);
}

export function xvTone(ctx, P, t, block, H) {
	const S = ctx.store, at = P.tones[t], C = P.common, M = P.tmt, n = `TMT${t + 1} `;
	const { has, K, T, W, L, V, G, CV, SW, grows, lines, text } = kit(ctx, H);
	const dot = (x) => (x && x !== '0' && !/^[+-]?0$/.test(x) ? x : null);

	const { envPicture, envThumb } = envs(ctx, at);

	// the tones' ranges
	const tones = [0, 1, 2, 3].map((i) => ({ label: `TONE ${i + 1}`, color: TONE_COLORS[i], on: () => !!S.get(M, `TMT${i + 1} Tone Switch`),
		key: { lower: `TMT${i + 1} Keyboard Range Lower`, upper: `TMT${i + 1} Keyboard Range Upper`, fadeLower: `TMT${i + 1} Keyboard Fade Width Lower`, fadeUpper: `TMT${i + 1} Keyboard Fade Width Upper` },
		vel: { lower: `TMT${i + 1} Velocity Range Lower`, upper: `TMT${i + 1} Velocity Range Upper`, fadeLower: `TMT${i + 1} Velocity Fade Width Lower`, fadeUpper: `TMT${i + 1} Velocity Fade Width Upper` } }));

	// the waves, as boxes that open the wave browser
	const gt = H.groupType(ctx, at, '');
	const wave = (x, label) => waveField(S, at, gt, 'Wave Group ID', x, ctx, { label, box: true });
	const waveName = (x) => nameOfWave(ctx, at, '', x, H);
	const waves = () => wavesText(ctx, at, '', H);

	// the tone's key and velocity ranges, a row each
	const ranges = () => ({ title: 'Ranges', cols: 5, h: 70, node: h('div', { class: 'assigns', style: { gridTemplateColumns: '58px repeat(4, 58px)' } },
		h('span'), ['Lower', 'Upper', 'Fade lower', 'Fade upper'].map((x) => h('label', {}, x)),
		[['Keyboard', 'Key'], ['Velocity', 'Velocity']].map(([k, label]) => [h('label', {}, label),
			['Range Lower', 'Range Upper', 'Fade Width Lower', 'Fade Width Upper'].map((x) => num(S, M, `${n}${k} ${x}`, { label: '', w: 58 }))])) });

	// what the movers reach
	const lfoTo = (k) => [...new Set(LFO_TO.filter(([x]) => { const p = S.param(at, `LFO${k} ${x}`); return !p.absent && S.get(at, p) !== (p.fmt.center ?? 0); }).map(([, b]) => b))];
	const matrix = (c) => [1, 2, 3, 4].map((d) => ({ d, dest: text(C, `Matrix Control ${c} Destination ${d}`), sw: has(at, `Tone Control ${c} Switch ${d}`) ? S.get(at, `Tone Control ${c} Switch ${d}`) : 0 }));
	const sourceOn = (c) => has(C, `Matrix Control ${c} Source`) && S.get(C, `Matrix Control ${c} Source`) !== 0;
	const ctlTo = () => [...new Set([1, 2, 3, 4].filter(sourceOn).flatMap((c) => matrix(c).filter((m) => m.sw && m.dest !== 'OFF').map((m) => destBlock(m.dest)).filter(Boolean)))];

	// COPY FROM… and INIT in a block's bar
	const { init, tools } = toneTools(ctx, P, t, (id) => toneParams(ctx, P, t, id), (id) => blockFrom(ctx, P, t, id, H));

	const watchTone = [watchStore(S, at), watchStore(S, M)];
	const sl = (x) => slider(S, at, x);
	const lfo = (k) => {
		const p = `LFO${k} `, id = `LFO ${k}`, color = LFO_COLOR[id];
		const moves = () => LFO_TO.map(([x, b]) => [x.replace(' Depth', ''), text(at, p + x)]).filter(([, v]) => dot(v)).map(([x, v]) => `${x} ${v}`).join(' · ') || 'nothing';
		return { id, title: id, kind: 'mod', color, wire: color, to: () => lfoTo(k), watch: watchTone,
			tag: () => GLANCE[id](ctx, at),
			card: { rows: [['Form', select(S, at, p + 'Wave Form', { label: '' })], ['Rate', sl(p + 'Rate')], ['Moves', live(watchStore(S, at), () => h('b', {}, moves()))]],
				thumb: THUMB[id](ctx, at) },
			lines: lines([G('Wave', L(at, p + 'Wave Form', 'Form', 116), K(at, p + 'Rate', 'Rate'), K(at, p + 'Rate Detune', 'Detune'), T(at, p + 'Key Trigger', 'Key trigger')),
				G('Offset', W(at, p + 'Offset', '', 5))],
			[G('Delay', K(at, p + 'Delay Time', 'Time'), K(at, p + 'Delay Time Keyfollow', 'Keyfollow')),
				G('Fade', W(at, p + 'Fade Mode', 'Mode'), K(at, p + 'Fade Time', 'Time')),
				G('Depth', K(at, p + 'Pitch Depth', 'Pitch'), K(at, p + 'TVF Depth', 'TVF'), K(at, p + 'TVA Depth', 'TVA'), K(at, p + 'Pan Depth', 'Pan'))]),
			picture: { title: 'From key on', tall: 380, min: 150, draw: (w, hh) => lfoTimeline(S, at, p, { w, h: hh, color }) },
			tools: tools(id) };
	};

	const blocks = [
		{ id: 'WG', title: 'WG', kind: 'path', watch: watchTone, tag: waves,
			card: { waves: [wave('Wave Number L (Mono)', ''), ...(waveName('Wave Number R') && waveName('Wave Number R') !== waveName('Wave Number L (Mono)') ? [wave('Wave Number R', '')] : [])],
				rows: [['Gain', live(watchStore(S, at), () => h('b', {}, text(at, 'Wave Gain')))],
					['FXM', live(watchStore(S, at), () => h('b', {}, S.get(at, 'Wave FXM Switch') ? `color ${text(at, 'Wave FXM Color')} · ${text(at, 'Wave FXM Depth')}` : 'off'))],
					['Keys', live(watchStore(S, M), () => h('b', {}, `${noteName(S.get(M, n + 'Keyboard Range Lower'))}–${noteName(S.get(M, n + 'Keyboard Range Upper'))}`))]] },
			lines: lines([G('Wave', { node: wave('Wave Number L (Mono)', 'Left (or mono)'), cols: 3, h: 50 }, { node: wave('Wave Number R', 'Right'), cols: 3, h: 50 },
				W(at, 'Wave Gain', 'Gain', 4), T(at, 'Wave Tempo Sync', 'Tempo sync'))],
			[G('FXM', T(at, 'Wave FXM Switch', 'Switch'), W(at, 'Wave FXM Color', 'Color', 4), K(at, 'Wave FXM Depth', 'Depth')),
				G('Tone delay', L(at, 'Tone Delay Mode', 'Mode', 120), K(at, 'Tone Delay Time', 'Time')),
				G('Receives', SW(T(at, 'Tone Receive Bender', 'Bender'), T(at, 'Tone Receive Expression', 'Expression'), T(at, 'Tone Receive Hold-1', 'Hold-1'),
					T(at, 'Tone Redamper Switch', 'Redamper')))],
			[ranges(), G('Modes', W(at, 'Tone Env Mode', 'Envelopes'), W(at, 'Tone Receive Pan Mode', 'Pan received'))]),
			picture: { title: 'Ranges', min: 200, tall: TALL_RANGES,
				tools: legend(tones.map((q, i) => ({ id: i, name: q.label, color: q.color })), t, (i) => !tones[i].on(), (i) => H.go(i, 'WG')),
				draw: (w, hh) => rangesPicture(S, M, tones, t, { w, h: hh, pick: (i) => H.go(i, 'WG') }) },
			tools: tools('WG') },
		{ id: 'PITCH', title: 'PITCH', kind: 'path', color: 'accent', watch: watchTone, tag: () => GLANCE.PITCH(ctx, at),
			card: { rows: [['Coarse', sl('Tone Coarse Tune')], ['Fine', sl('Tone Fine Tune')], ['Env depth', sl('Pitch Env Depth')]], thumb: envThumb('PITCH') },
			lines: lines([G('Pitch', K(at, 'Tone Coarse Tune', 'Coarse'), K(at, 'Tone Fine Tune', 'Fine'), K(at, 'Tone Random Pitch Depth', 'Random'), K(at, 'Wave Pitch Keyfollow', 'Keyfollow')),
				G('Envelope', K(at, 'Pitch Env Depth', 'Depth'), K(at, 'Pitch Env Velocity Sens', 'Vel sens')),
				G('Times', K(at, 'Pitch Env Time 1 Velocity Sens', 'T1 vel'), K(at, 'Pitch Env Time 4 Velocity Sens', 'T4 vel'), K(at, 'Pitch Env Time Keyfollow', 'Time KF'))]),
			picture: envPicture('PITCH'), tools: tools('PITCH') },
		{ id: 'TVF', title: 'TVF', kind: 'path', color: 'orange', watch: watchTone, tag: () => GLANCE.TVF(ctx, at),
			card: { rows: [['Type', select(S, at, 'TVF Filter Type', { label: '' })], ['Cutoff', sl('TVF Cutoff Frequency')], ['Resonance', sl('TVF Resonance')]], thumb: envThumb('TVF') },
			lines: lines([G('Filter', W(at, 'TVF Filter Type', 'Type'), K(at, 'TVF Cutoff Frequency', 'Cutoff'), K(at, 'TVF Resonance', 'Resonance'), K(at, 'TVF Resonance Velocity Sens', 'Res vel')),
				{ title: null, ...grows(H.filterOf(ctx, at, { w: 5 * 68 - 20, h: 70 }), 5, 84) }],
			[G('Cutoff', K(at, 'TVF Cutoff Keyfollow', 'Keyfollow'), CV(at, 'TVF Cutoff Velocity Curve', 'Vel curve'), K(at, 'TVF Cutoff Velocity Sens', 'Vel sens')),
				G('Envelope', K(at, 'TVF Env Depth', 'Depth'), CV(at, 'TVF Env Velocity Curve', 'Vel curve'), K(at, 'TVF Env Velocity Sens', 'Vel sens')),
				G('Times', K(at, 'TVF Env Time 1 Velocity Sens', 'T1 vel'), K(at, 'TVF Env Time 4 Velocity Sens', 'T4 vel'), K(at, 'TVF Env Time Keyfollow', 'Time KF'))]),
			picture: envPicture('TVF'), tools: tools('TVF') },
		{ id: 'TVA', title: 'TVA', kind: 'path', color: 'green', watch: watchTone, tag: () => GLANCE.TVA(ctx, at),
			card: { rows: [['Level', sl('Tone Level')], ['Pan', sl('Tone Pan')], ['Vel sens', sl('TVA Level Velocity Sens')]], thumb: envThumb('TVA') },
			lines: lines([G('Bias', W(at, 'Bias Direction', 'Direction'), V(at, 'Bias Position', 'Point'), K(at, 'Bias Level', 'Level'),
				grows(biasPlot(S, at, { w: 6 * 68 - 20, h: 60 }), 6, 84))],
			[G('Level', K(at, 'Tone Level', 'Level'), CV(at, 'TVA Level Velocity Curve', 'Vel curve'), K(at, 'TVA Level Velocity Sens', 'Vel sens')),
				G('Pan', K(at, 'Tone Pan', 'Pan'), K(at, 'Tone Pan Keyfollow', 'Keyfollow'), K(at, 'Tone Random Pan Depth', 'Random'), K(at, 'Tone Alternate Pan Depth', 'Alternate')),
				G('Times', K(at, 'TVA Env Time 1 Velocity Sens', 'T1 vel'), K(at, 'TVA Env Time 4 Velocity Sens', 'T4 vel'), K(at, 'TVA Env Time Keyfollow', 'Time KF'))]),
			picture: envPicture('TVA'), tools: tools('TVA') },
		{ id: 'OUTPUT', title: 'OUTPUT', kind: 'path', watch: watchTone, tag: () => GLANCE.OUTPUT(ctx, at),
			card: { rows: [['Output', select(S, at, 'Tone Output Assign', { label: '' })], ['Dry', sl('Tone Dry Send Level')],
				['Chorus', sl('Tone Chorus Send Level (MFX)')], ['Reverb', sl('Tone Reverb Send Level (MFX)')]] },
			lines: lines([G('Output', L(at, 'Tone Output Assign', 'To', 116), K(at, 'Tone Dry Send Level', 'Dry')),
				G('Sends through the MFX', K(at, 'Tone Chorus Send Level (MFX)', 'Chorus'), K(at, 'Tone Reverb Send Level (MFX)', 'Reverb')),
				G('Sends past the MFX', K(at, 'Tone Chorus Send Level (non MFX)', 'Chorus'), K(at, 'Tone Reverb Send Level (non MFX)', 'Reverb'))]),
			tools: tools('OUTPUT') },
		lfo(1), lfo(2),
		{ id: 'CONTROL', title: 'CONTROL', kind: 'mod', wire: 'dim', to: ctlTo, watch: [watchStore(S, at), watchStore(S, C)],
			tag: () => `${[1, 2, 3, 4].filter((c) => sourceOn(c) && matrix(c).some((m) => m.sw && m.dest !== 'OFF')).length} of 4 for this tone`,
			card: { lines: () => [1, 2, 3, 4].map((c) => {
				const ms = matrix(c).filter((m) => m.dest !== 'OFF'), mine = ms.filter((m) => m.sw);
				const src = text(C, `Matrix Control ${c} Source`);
				return [String(c), !sourceOn(c) || !ms.length ? 'off' : mine.length ? `${word(src)} → ${mine.map((m) => m.dest).join(' · ')}` : `${word(src)}: not this tone`, !sourceOn(c) || !mine.length];
			}) },
			// (a control a group, two by two with the system controls and the tone mix control beside them, packed
			// where the width does not hold them; wider than a picture's groups, as CONTROL has no picture)
			side: [sysControls(ctx), G(TMT_CONTROL.label, T(C, TMT_CONTROL.x, 'Switch'))].filter(Boolean),
			lines: ((m) => lines([m[0], m[1]], [m[2], m[3]]))([1, 2, 3, 4].map((c) => assignGroup(`Matrix control ${c}`, [1, 2, 3, 4].map((d) => ({
				n: d === 1 ? c : '', off: !sourceOn(c) || text(C, `Matrix Control ${c} Destination ${d}`) === 'OFF',
				source: d === 1 ? select(S, C, `Matrix Control ${c} Source`, { label: '' }) : h('span'),
				target: select(S, C, `Matrix Control ${c} Destination ${d}`, { label: '' }),
				range: [slider(S, C, `Matrix Control ${c} Sens ${d}`), choice(S, at, `Tone Control ${c} Switch ${d}`, { label: '', cols: 3 })] })),
			['Source', 'Moves', 'Sens', 'This tone'], { sourceW: 116, targetW: 90, rangeW: 124 }))),
			tools: init('CONTROL') },
	];
	return tonePage({ key: `tone:${ctx.machine.id}`, blocks, selected: block, choose: (id) => H.go(t, id), again: () => ctx.render(false), carry: toneCarry(ctx, P, t, block) });
}

// ------------------------------------------------------------------ PALETTE

// an envelope's faders on a tone or a rhythm key (at), the point held lit where `hot`
const envFaders = (ctx, at, id, hot) => palFaders(ctx, at, envNames(ctx, at, id), id, hot);

// PALETTE (palette.js): the patch's four tones at once, a tone a column, the tone page's blocks its sections in the
// same order, every parameter of them a row in the order the unit's own pages list it; an envelope's times and levels
// a row of faders in the order it runs.  The chosen block's picture holds every tone's, the chosen tone's dragged.
// xvPalette(ctx, P, t, block, H) -> nodes: tone t (0-3) and `block` chosen; H as xvTone's
export function xvPalette(ctx, P, t, block, H) {
	const S = ctx.store, C = P.common, M = P.tmt, ats = P.tones, N = [0, 1, 2, 3];
	const on = (i) => !!S.get(M, `TMT${i + 1} Tone Switch`);
	// (a switch thrown dims or lights its column)
	S.bind(M, (q) => { if (q && /Tone Switch$/.test(q.name)) ctx.render(false); });
	const { R, of, one: RA, sub, span: pair, flags } = palRows(ctx, ats);
	// (a tone's row of the tone mix table; one of the patch's, across the columns: whether the tone mix table follows
	// the matrix control)
	const RM = (label, x, kind) => of(label, (i) => [M, `TMT${i + 1} ${x}`], kind);
	const span = (label, k) => pair(label, (i) => [M, `TMT${i + 1} ${k} Range Lower`, `TMT${i + 1} ${k} Range Upper`]);
	const wave = (label, x) => ({ label, cells: ats.map((a) => waveField(S, a, H.groupType(ctx, a, ''), 'Wave Group ID', x, ctx, { label: '', box: true })) });
	// an envelope's faders in the order it runs: a time, then the level it reaches
	const faders = (id) => ({ label: 'Envelope', tall: true, cells: ats.map((a, i) => envFaders(ctx, a, id, i === t && id === block)) });

	// (COPY FROM… and INIT act on every tone chosen together)
	const { picked, linked, link, alone } = together(ctx, 'linked', t, (i) => H.go(i, block));
	// (an edit to one of them goes to the others, the tone mix table's rows for each tone too)
	linkTones(ctx, ats, [M, (x) => { const m = /^TMT(\d) (.+)$/.exec(x); return m && m[2] !== 'Tone Switch' ? [m[1] - 1, (i) => `TMT${i + 1} ${m[2]}`] : null; }]);
	const { init, tools } = toneTools(ctx, P, t, (id) => picked.flatMap((i) => toneParams(ctx, P, i, id)), (id) => blockFrom(ctx, P, t, id, H, picked),
		picked.length > 1 ? tonesSaid(picked) : undefined);
	const lfo = (k) => { const p = `LFO${k} `;
		return [R('Wave form', p + 'Wave Form'), R('Offset', p + 'Offset'), R('Rate', p + 'Rate'), R('Rate detune', p + 'Rate Detune'), R('Delay time', p + 'Delay Time'),
			R('Delay keyfollow', p + 'Delay Time Keyfollow'), R('Fade mode', p + 'Fade Mode'), R('Fade time', p + 'Fade Time'), R('Key trigger', p + 'Key Trigger'),
			sub('Depth'), R('Pitch', p + 'Pitch Depth'), R('TVF', p + 'TVF Depth'), R('TVA', p + 'TVA Depth'), R('Pan', p + 'Pan Depth')]; };
	const source = (c) => select(S, C, `Matrix Control ${c} Source`, { label: '', nowheel: true });
	const matrix = [1, 2, 3, 4].flatMap((c) => [sub(''), { label: `Source ${c}`, all: source(c) },
		...[1, 2, 3, 4].map((d) => ({ lead: [select(S, C, `Matrix Control ${c} Destination ${d}`, { label: '', nowheel: true }), slider(S, C, `Matrix Control ${c} Sens ${d}`, { nowheel: true })],
			cells: ats.map((a) => palCell(ctx, a, `Tone Control ${c} Switch ${d}`)) }))]);
	const sec = (id, color, rows, tl = tools(id), fold = null) => ({ id, title: id, color, rows: rows.filter(Boolean), tools: tl, fold });
	const sections = [
		sec('WG', null, [wave('Wave', 'Wave Number L (Mono)'), wave('Wave, right', 'Wave Number R'), R('Gain', 'Wave Gain'), R('Tempo sync', 'Wave Tempo Sync'),
			R('FXM', 'Wave FXM Switch'), R('FXM color', 'Wave FXM Color'), R('FXM depth', 'Wave FXM Depth'), R('Delay mode', 'Tone Delay Mode'), R('Delay time', 'Tone Delay Time'),
			flags('Receives', [['Bender', 'Tone Receive Bender'], ['Expr', 'Tone Receive Expression'], ['Hold-1', 'Tone Receive Hold-1'], ['Redamp', 'Tone Redamper Switch']]),
			R('Pan received', 'Tone Receive Pan Mode'), R('Envelope mode', 'Tone Env Mode'),
			sub('Key range'), span('Keys', 'Keyboard'), RM('Fade lower', 'Keyboard Fade Width Lower'), RM('Fade upper', 'Keyboard Fade Width Upper'),
			sub('Velocity range'), span('Velocity', 'Velocity'), RM('Fade lower', 'Velocity Fade Width Lower'), RM('Fade upper', 'Velocity Fade Width Upper')]),
		sec('PITCH', 'accent', [R('Coarse', 'Tone Coarse Tune'), R('Fine', 'Tone Fine Tune'), R('Random', 'Tone Random Pitch Depth'), R('Keyfollow', 'Wave Pitch Keyfollow'),
			sub('Envelope'), R('Depth', 'Pitch Env Depth'), R('Time keyfollow', 'Pitch Env Time Keyfollow'), R('Velocity sens', 'Pitch Env Velocity Sens'),
			R('T1 velocity sens', 'Pitch Env Time 1 Velocity Sens'), R('T4 velocity sens', 'Pitch Env Time 4 Velocity Sens'), faders('PITCH')]),
		sec('TVF', 'orange', [R('Filter type', 'TVF Filter Type'), R('Cutoff', 'TVF Cutoff Frequency'), R('Resonance', 'TVF Resonance'), R('Resonance velocity', 'TVF Resonance Velocity Sens'),
			R('Cutoff keyfollow', 'TVF Cutoff Keyfollow'), R('Cutoff velocity curve', 'TVF Cutoff Velocity Curve'), R('Cutoff velocity sens', 'TVF Cutoff Velocity Sens'),
			sub('Envelope'), R('Depth', 'TVF Env Depth'), R('Time keyfollow', 'TVF Env Time Keyfollow'), R('Velocity sens', 'TVF Env Velocity Sens'),
			R('T1 velocity sens', 'TVF Env Time 1 Velocity Sens'), R('T4 velocity sens', 'TVF Env Time 4 Velocity Sens'), R('Velocity curve', 'TVF Env Velocity Curve'), faders('TVF')]),
		sec('TVA', 'green', [R('Level', 'Tone Level'), R('Velocity curve', 'TVA Level Velocity Curve'), R('Velocity sens', 'TVA Level Velocity Sens'),
			R('Bias level', 'Bias Level'), R('Bias point', 'Bias Position', 'num'), R('Bias direction', 'Bias Direction'),
			R('Pan', 'Tone Pan'), R('Pan keyfollow', 'Tone Pan Keyfollow'), R('Random pan', 'Tone Random Pan Depth'), R('Alternate pan', 'Tone Alternate Pan Depth'),
			sub('Envelope'), R('Time keyfollow', 'TVA Env Time Keyfollow'), R('T1 velocity sens', 'TVA Env Time 1 Velocity Sens'), R('T4 velocity sens', 'TVA Env Time 4 Velocity Sens'),
			faders('TVA')]),
		sec('OUTPUT', null, [R('Output', 'Tone Output Assign'), R('Dry', 'Tone Dry Send Level'), sub('Sends through the MFX'), R('Chorus', 'Tone Chorus Send Level (MFX)'),
			R('Reverb', 'Tone Reverb Send Level (MFX)'), sub('Sends past the MFX'), R('Chorus', 'Tone Chorus Send Level (non MFX)'), R('Reverb', 'Tone Reverb Send Level (non MFX)')]),
		sec('LFO 1', LFO_COLOR['LFO 1'], lfo(1)), sec('LFO 2', LFO_COLOR['LFO 2'], lfo(2)),
		sec('CONTROL', null, [...matrix, ...((r) => (r ? [sub(''), r] : []))(RA(TMT_CONTROL.label, C, TMT_CONTROL.x))], init('CONTROL'), { label: 'Sources', all: [1, 2, 3, 4].map(source) }),
	];

	// the chosen block's pictures: an envelope every tone's on one time scale, the chosen tone's dragged; the tones'
	// ranges; an LFO from key on
	const lg = () => legend(N.map((i) => ({ id: i, name: String(i + 1), color: TONE_COLORS[i] })), t, (i) => !on(i), alone);
	const tag = `Tone ${t + 1}`;
	const envOf = (id) => palEnvelope(ctx, N.map((i) => ({ id: i, name: String(i + 1), color: TONE_COLORS[i], at: ats[i], ...envNames(ctx, ats[i], id) })), t, id, tag,
		(i) => !on(i), alone, watchStore(S, M));
	const rangesOf = () => {
		const tones = N.map((i) => ({ label: `TONE ${i + 1}`, color: TONE_COLORS[i], on: () => on(i),
			key: { lower: `TMT${i + 1} Keyboard Range Lower`, upper: `TMT${i + 1} Keyboard Range Upper`, fadeLower: `TMT${i + 1} Keyboard Fade Width Lower`, fadeUpper: `TMT${i + 1} Keyboard Fade Width Upper` },
			vel: { lower: `TMT${i + 1} Velocity Range Lower`, upper: `TMT${i + 1} Velocity Range Upper`, fadeLower: `TMT${i + 1} Velocity Fade Width Lower`, fadeUpper: `TMT${i + 1} Velocity Fade Width Upper` } }));
		return { title: 'Ranges', tag, tools: lg(), draw: (w, hh) => rangesPicture(S, M, tones, t, { w, h: hh, pick: alone }) };
	};
	const pictures = (w) => {
		if (block === 'PITCH')
			return [envOf('PITCH')];
		if (block === 'TVF')
			return [{ title: 'Frequency response', tag, h: 96, draw: (ww, hh) => H.filterOf(ctx, ats[t], { w: ww, h: hh }) }, envOf('TVF')];
		if (block === 'TVA')
			return [envOf('TVA')];
		if (/^LFO/.test(block))
			return [{ title: `${block} from key on`, tag, draw: (ww, hh) => lfoTimeline(S, ats[t], `${block.replace(' ', '')} `, { w: ww, h: hh, color: LFO_COLOR[block] }) }];
		return [rangesOf()];
	};
	const { open, pick } = sectionsOf(ctx, block, (id) => H.go(t, id));
	return palettePage({ key: `palette:${ctx.machine.id}`, own: { label: 'PATCH', name: S.name(C), go: () => H.goCommon() },
		items: N.map((i) => ({ label: `TONE ${i + 1}`, color: TONE_COLORS[i], on: on(i), sw: toggle(S, M, `TMT${i + 1} Tone Switch`, { label: '' }),
			text: live(watchStore(S, ats[i], (q) => !q || /^Wave (Group|Number)/.test(q.name)), () => h('span', {}, nameOfWave(ctx, ats[i], '', 'Wave Number L (Mono)', H, !on(i)) || 'no wave')),
			go: () => alone(i), linked: linked(i) })),
		link, cur: t, sections, selected: block, open, pick, pictures, carry: toneCarry(ctx, P, t, block), again: () => ctx.render(false) });
}

// ------------------------------------------------------------------ the patch's own page

// The groups of a patch's and a rhythm key's own pages by how seldom each machine's factory presets change them, the
// least changed last (the XV-5080's where a machine's are the same)
const RANKS = {
	patch: { xv: { porta: 1, voice: 2, tempo: 3, mono: 4, bend: 5, offsets: 6 },
		sd: { vibrato: 1, tempo: 2, voice: 3, vibDelay: 4, vibDepth: 5, porta: 6, mono: 7, bend: 8, offsets: 9 } },
	key: { xv: { bend: 1, voices: 2, env: 3, rx: 4, vel: 5 }, xv3080: { voices: 1, bend: 2, env: 3, rx: 4, vel: 5 },
		fantom: { bend: 1, voices: 2, env: 3, vel: 4, rx: 5 } },
};
const ranksOf = (ctx, page) => RANKS[page][ctx.machine.id] || RANKS[page][ctx.machine.family.id] || RANKS[page].xv;

// The patch's own values: PATCH, MASTER (the offsets with it) and VOICE, then STRUCTURE with PLAY at its right (a
// Studio Canvas's vibrato in PLAY); INIT and COPY FROM… of the whole patch in PATCH's bar.  The groups the factory
// presets leave alone most often rank after the rest (behind tabs, or a button, where the pane is short).
// xvPatch(ctx, P, H, multi) -> node; H as xvTone's; multi: a Multi-Partial Patch's, which has no structure
export function xvPatch(ctx, P, H, multi = false) {
	const S = ctx.store, C = P.common, M = P.tmt;
	const { has, K, T, L, W, V, A, G, lines } = kit(ctx);
	const tools = soundTools(ctx, 'PATCHES');
	const ranks = ranksOf(ctx, 'patch'), rank = (g, k) => g && { ...g, rank: ranks[k] };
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
		return ownPage({ key: `own:${ctx.machine.id}:multi`, shown: `${P.at.base}:${S.name(C)}`, rows: [[patch, master, more], [play]], narrow: [[patch, master], [play], [more]],
			again: () => ctx.render(false) });
	return ownPage({ key: `own:${ctx.machine.id}`, shown: `${P.at.base}:${S.name(C)}`, rows: [[patch, master, more], [structure, play]], narrow: [[patch, master], [structure], [play], [more]],
		again: () => ctx.render(false) });
}

// the patch's structure as tonekit.js's picture reads it: the pairs' types and the tones' switches, in the tone mix table
const structureOf = (S, M) => ({ watch: watchStore(S, M, (q) => !q || /^(Structure Type|Booster)|Tone Switch$/.test(q.name)),
	type: (a) => S.get(M, `Structure Type ${a} & ${a + 1}`) + 1, on: (t) => !!S.get(M, `TMT${t + 1} Tone Switch`) });

// Row 2 of a patch's tone page: PATCH (its own values), CONTROLLER where the patch has one (own: the one of them shown),
// then a chip a tone: its switch, name, wave, key range small
export function toneChips(ctx, P, t, H, own = 'PATCH') {
	const S = ctx.store, M = P.tmt;
	const range = (i) => chipRange(S, M, `TMT${i + 1} Keyboard`, () => [S.get(M, `TMT${i + 1} Keyboard Range Lower`) / 128, (S.get(M, `TMT${i + 1} Keyboard Range Upper`) + 1) / 128], TONE_COLORS[i]);
	// (a tone switched off whose wave has no name, as a Studio Canvas's unused tones: no wave, not a number)
	const on = (i) => !!S.get(M, `TMT${i + 1} Tone Switch`);
	return itemChips([{ label: 'PATCH', name: S.name(P.common), sel: t == null && own === 'PATCH', go: () => H.goCommon() },
		...(P.controller ? [controllerChip(ctx, P.controller, 'Arpeggio', t == null && own === 'CONTROLLER', H.goController)] : [])],
		P.tones.map((at, i) => ({ label: `TONE ${i + 1}`, sel: i === t, on: on(i),
			sw: toggle(S, M, `TMT${i + 1} Tone Switch`, { label: '' }), text: live([watchStore(S, at, (q) => !q || /^Wave (Group|Number)/.test(q.name)), watchStore(S, M, (q) => !q || q.name === `TMT${i + 1} Tone Switch`)],
				() => h('span', {}, nameOfWave(ctx, at, '', 'Wave Number L (Mono)', H, !on(i)) || 'no wave')),
			range: range(i), go: () => H.go(i) })), toneCarry(ctx, P, t));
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

// ------------------------------------------------------------------ a rhythm key

// A rhythm key's wave: WG the chosen wave's own, PITCH, TVF, TVA and OUTPUT the key's, shared by its four waves;
// the key's place among the pages ("Key › Wave 2 › TVF") and back.  The key has no LFOs or matrix control.
export { KEY_BLOCKS } from './tonekit.js';
export const waveSub = (w, block) => `Wave ${w + 1} › ${block}`;
export function waveOf(tail) {
	const m = /^Wave (\d) › (.+)$/.exec(tail || '');
	return m && KEY_BLOCKS.includes(m[2]) ? { w: Number(m[1]) - 1, block: m[2] } : null;
}
// each shared block's parameters, a leaf's names (for INIT)
const KEY_OWN = {
	PITCH: /^(Pitch Env |Tone Coarse Tune|Tone Fine Tune|Tone Random Pitch)/,
	TVF: /^TVF /,
	TVA: /^(TVA |Tone Level$|Tone Pan$|Tone Random Pan|Tone Alternate Pan)/,
	OUTPUT: /^Tone (Output Assign|Dry Send|Chorus Send|Reverb Send)/,
};
const SHARED = 'key’s waves';
const WMT = (w) => `WMT${w + 1} `;
const velNames = (w) => ({ lower: `${WMT(w)}Velocity Range Lower`, upper: `${WMT(w)}Velocity Range Upper`, fadeLower: `${WMT(w)}Velocity Fade Width Lower`,
	fadeUpper: `${WMT(w)}Velocity Fade Width Upper` });

// xvRhythmWave(ctx, R, K, w, block, H) -> nodes: wave w (0-3) of the rhythm set R's key K (its leaf) with `block`
// chosen.  H as xvTone's, go(w, block) a wave's block shown (block null: the one shown), goKey() the key's own page
export function xvRhythmWave(ctx, R, K, w, block, H) {
	const S = ctx.store, p = WMT(w);
	const { K: Kn, T, W, L, V, G, CV, grows, lines, text } = kit(ctx, H);
	// (TVF's second line a little lower: smaller knobs and curves, so the sections with an envelope fit under the key strip)
	const Ks = (a, x, label) => ({ node: knob(S, a, x, { label, size: 13 }), cols: 1, h: 67 });
	const CVs = (a, x, label) => ({ node: H.curve(ctx, a, x, label, { h: 56 }), cols: 1, h: 67 });
	const { envPicture, envThumb } = envs(ctx, K, 130);
	const watchKey = [watchStore(S, K)];
	const sl = (x) => slider(S, K, x);
	const gt = H.groupType(ctx, K, p);
	const wave = (x, label) => waveField(S, K, gt, p + 'Wave Group ID', p + x, ctx, { label, box: true });
	const waveName = (x) => nameOfWave(ctx, K, p, x, H);
	// COPY FROM… and INIT in a block's bar (WG's of the wave)
	const tools = (id) => (id !== 'WG' ? keyTools(ctx, R, id, (x) => keyFrom(ctx, K, w, x, H), (x) => keyParams(ctx, K, x))
		: [{ label: 'COPY FROM…', title: 'A wave of another rhythm set’s key', run: () => keyFrom(ctx, K, w, id, H) },
			...initTool(ctx, 'RHYTHM SETS', R.at.base, () => waveParams(ctx, K, w), `Wave ${w + 1} as the INIT rhythm set has it`, `Wave ${w + 1} initialised.`)]);

	// the wave's velocity range and fades, a value box each
	const velRange = () => ({ title: 'Velocity range', cols: 3, h: 50, node: h('div', { class: 'assigns', style: { gridTemplateColumns: 'repeat(4, 40px)' } },
		['Lower', 'Upper', 'Fade lo', 'Fade hi'].map((x) => h('label', {}, x)), Object.values(velNames(w)).map((x) => num(S, K, x, { label: '', w: 40 }))) });
	// the key's four waves by velocity
	const waves = [0, 1, 2, 3].map((i) => ({ label: `WAVE ${i + 1}`, color: TONE_COLORS[i], on: () => !!S.get(K, `${WMT(i)}Wave Switch`),
		name: () => nameOfWave(ctx, K, WMT(i), 'Wave Number L (Mono)', H) || '', vel: velNames(i) }));

	const blocks = [
		{ id: 'WG', title: 'WG', kind: 'path', watch: watchKey, tag: () => wavesText(ctx, K, p, H),
			card: { waves: [wave('Wave Number L (Mono)', ''), ...(waveName('Wave Number R') && waveName('Wave Number R') !== waveName('Wave Number L (Mono)') ? [wave('Wave Number R', '')] : [])],
				rows: [['Level', sl(p + 'Wave Level')], ['Pan', sl(p + 'Wave Pan')],
					['Velocity', live(watchStore(S, K), () => h('b', {}, `${S.get(K, velNames(w).lower)}–${S.get(K, velNames(w).upper)}`))]] },
			lines: lines([G('Wave', { node: wave('Wave Number L (Mono)', 'Left (or mono)'), cols: 3, h: 50 }, { node: wave('Wave Number R', 'Right'), cols: 3, h: 50 },
				V(K, p + 'Wave Gain', 'Gain'), T(K, p + 'Wave Tempo Sync', 'Tempo sync')),
				G('Tune', V(K, p + 'Wave Coarse Tune', 'Coarse'), V(K, p + 'Wave Fine Tune', 'Fine'))],
			[G('FXM', T(K, p + 'Wave FXM Switch', 'Switch'), W(K, p + 'Wave FXM Color', 'Color'), Kn(K, p + 'Wave FXM Depth', 'Depth')),
				G('Level', Kn(K, p + 'Wave Level', 'Level'), Kn(K, p + 'Wave Pan', 'Pan'), T(K, p + 'Wave Random Pan Switch', 'Random pan'),
					{ node: tri(S, K, p + 'Wave Alternate Pan Switch', { label: 'Alternate' }), cols: 1, h: 70 }),
				velRange()]),
			picture: { title: 'Velocity: the key’s four waves', min: 200, tall: 420,
				tools: legend(waves.map((q, i) => ({ id: i, name: q.label, color: q.color })), w, (i) => !waves[i].on(), (i) => H.go(i, 'WG')),
				draw: (ww, hh) => velocityRanges(S, K, waves, w, { w: ww, h: hh, pick: (i) => H.go(i, 'WG') }) },
			tools: tools('WG') },
		{ id: 'PITCH', title: 'PITCH', kind: 'path', color: 'accent', shared: SHARED, watch: watchKey,
			tag: () => `note ${text(K, 'Tone Coarse Tune')} · fine ${text(K, 'Tone Fine Tune')}`,
			card: { rows: [['Note', sl('Tone Coarse Tune')], ['Fine', sl('Tone Fine Tune')], ['Env depth', sl('Pitch Env Depth')]], thumb: envThumb('PITCH') },
			lines: lines([G('Pitch', Kn(K, 'Tone Coarse Tune', 'Note'), Kn(K, 'Tone Fine Tune', 'Fine'), Kn(K, 'Tone Random Pitch Depth', 'Random')),
				G('Envelope', Kn(K, 'Pitch Env Depth', 'Depth'), Kn(K, 'Pitch Env Velocity Sens', 'Vel sens')),
				G('Times', Kn(K, 'Pitch Env Time 1 Velocity Sens', 'T1 vel'), Kn(K, 'Pitch Env Time 4 Velocity Sens', 'T4 vel'))]),
			picture: envPicture('PITCH'), tools: tools('PITCH') },
		{ id: 'TVF', title: 'TVF', kind: 'path', color: 'orange', shared: SHARED, watch: watchKey, tag: () => `${text(K, 'TVF Filter Type')} · cutoff ${text(K, 'TVF Cutoff Frequency')}`,
			card: { rows: [['Type', select(S, K, 'TVF Filter Type', { label: '' })], ['Cutoff', sl('TVF Cutoff Frequency')], ['Resonance', sl('TVF Resonance')]], thumb: envThumb('TVF') },
			lines: lines([G('Filter', W(K, 'TVF Filter Type', 'Type'), Kn(K, 'TVF Cutoff Frequency', 'Cutoff'), Kn(K, 'TVF Resonance', 'Resonance'), Kn(K, 'TVF Resonance Velocity Sens', 'Res vel')),
				{ title: null, ...grows(H.filterOf(ctx, K, { w: 5 * 68 - 20, h: 70 }), 5, 84) }],
			[G('Cutoff', CVs(K, 'TVF Cutoff Velocity Curve', 'Vel curve'), Ks(K, 'TVF Cutoff Velocity Sens', 'Vel sens')),
				G('Envelope', Ks(K, 'TVF Env Depth', 'Depth'), CVs(K, 'TVF Env Velocity Curve Type', 'Vel curve'), Ks(K, 'TVF Env Velocity Sens', 'Vel sens')),
				G('Times', Ks(K, 'TVF Env Time 1 Velocity Sens', 'T1 vel'), Ks(K, 'TVF Env Time 4 Velocity Sens', 'T4 vel'))]),
			picture: envPicture('TVF'), tools: tools('TVF') },
		{ id: 'TVA', title: 'TVA', kind: 'path', color: 'green', shared: SHARED, watch: watchKey, tag: () => `level ${text(K, 'Tone Level')} · pan ${text(K, 'Tone Pan')}`,
			card: { rows: [['Level', sl('Tone Level')], ['Pan', sl('Tone Pan')], ['Vel sens', sl('TVA Level Velocity Sens')]], thumb: envThumb('TVA') },
			lines: lines([G('Level', Kn(K, 'Tone Level', 'Level'), CV(K, 'TVA Level Velocity Curve', 'Vel curve'), Kn(K, 'TVA Level Velocity Sens', 'Vel sens')),
				G('Pan', Kn(K, 'Tone Pan', 'Pan'), Kn(K, 'Tone Random Pan Depth', 'Random'), Kn(K, 'Tone Alternate Pan Depth', 'Alternate')),
				G('Times', Kn(K, 'TVA Env Time 1 Velocity Sens', 'T1 vel'), Kn(K, 'TVA Env Time 4 Velocity Sens', 'T4 vel'))]),
			picture: envPicture('TVA'), tools: tools('TVA') },
		{ id: 'OUTPUT', title: 'OUTPUT', kind: 'path', shared: SHARED, watch: watchKey, tag: () => `to ${text(K, 'Tone Output Assign')}`,
			card: { rows: [['Output', select(S, K, 'Tone Output Assign', { label: '' })], ['Dry', sl('Tone Dry Send Level')],
				['Chorus', sl('Tone Chorus Send Level')], ['Reverb', sl('Tone Reverb Send Level')]] },
			lines: lines([G('Output', L(K, 'Tone Output Assign', 'To', 116), Kn(K, 'Tone Dry Send Level', 'Dry')),
				G('Sends through the MFX', Kn(K, 'Tone Chorus Send Level', 'Chorus'), Kn(K, 'Tone Reverb Send Level', 'Reverb')),
				G('Sends past the MFX', Kn(K, 'Tone Chorus Send Level (non MFX)', 'Chorus'), Kn(K, 'Tone Reverb Send Level (non MFX)', 'Reverb'))]),
			tools: tools('OUTPUT') },
	];
	return tonePage({ key: `key:${ctx.machine.id}`, blocks, selected: block, choose: (id) => H.go(w, id), again: () => ctx.render(false), carry: keyCarry(ctx, R, K, w) });
}

// PALETTE on a rhythm key (palette.js): its four waves at once, a wave a column, the key's tone page's blocks its
// sections in the same order.  WG is each wave's; PITCH, TVF, TVA and OUTPUT are the key's, shared by its waves, a
// row one control across the columns and an envelope's faders once.  The chosen block's picture: the waves' velocity
// ranges, or the key's envelope.
// xvKeyPalette(ctx, R, K, w, block, H) -> nodes: wave w (0-3) of the rhythm set R's key K and `block` chosen; H as
// xvRhythmWave's
export function xvKeyPalette(ctx, R, K, w, block, H) {
	const S = ctx.store, N = [0, 1, 2, 3];
	const on = (i) => !!S.get(K, `${WMT(i)}Wave Switch`);
	// (a switch thrown dims or lights its column)
	S.bind(K, (q) => { if (q && /Wave Switch$/.test(q.name)) ctx.render(false); });
	// a row a wave's, a row the key's (across the columns)
	const { of, one, sub, span: pair } = palRows(ctx, N.map(() => K));
	const RW = (label, x, kind) => of(label, (i) => [K, WMT(i) + x], kind);
	const RK = (label, x) => one(label, K, x);
	const wave = (label, x) => ({ label, cells: N.map((i) => waveField(S, K, H.groupType(ctx, K, WMT(i)), WMT(i) + 'Wave Group ID', WMT(i) + x, ctx, { label: '', box: true })) });
	const span = pair('Velocity', (i) => [K, velNames(i).lower, velNames(i).upper]);
	const faders = (id) => ({ label: 'Envelope', tall: true, all: envFaders(ctx, K, id, id === block) });

	// (COPY FROM… and INIT of WG act on every wave chosen together; the shared blocks' on the key's)
	const { picked, linked, link, alone } = together(ctx, 'wavesLinked', w, (i) => H.go(i, block));
	const whose = picked.length > 1 ? tonesSaid(picked, (i) => String(i + 1), 'Waves') : `Wave ${w + 1}`;
	const tools = (id) => (id !== 'WG' ? keyTools(ctx, R, id, (x) => keyFrom(ctx, K, w, x, H), (x) => keyParams(ctx, K, x))
		: [{ label: 'COPY FROM…', title: 'A wave of another rhythm set’s key', run: () => keyFrom(ctx, K, w, id, H, picked) },
			...initTool(ctx, 'RHYTHM SETS', R.at.base, () => picked.flatMap((i) => waveParams(ctx, K, i)), `${whose} as the INIT rhythm set has it`, `${whose} initialised.`)]);
	const sec = (id, color, rows) => ({ id, title: id, color, rows: rows.filter(Boolean), tools: tools(id) });
	const sections = [
		sec('WG', null, [wave('Wave', 'Wave Number L (Mono)'), wave('Wave, right', 'Wave Number R'), RW('Gain', 'Wave Gain'), RW('Tempo sync', 'Wave Tempo Sync'),
			RW('FXM', 'Wave FXM Switch'), RW('FXM color', 'Wave FXM Color'), RW('FXM depth', 'Wave FXM Depth'), RW('Coarse', 'Wave Coarse Tune'), RW('Fine', 'Wave Fine Tune'),
			RW('Level', 'Wave Level'), RW('Pan', 'Wave Pan'), RW('Random pan', 'Wave Random Pan Switch'), RW('Alternate pan', 'Wave Alternate Pan Switch'),
			sub('Velocity range'), span, RW('Fade lower', 'Velocity Fade Width Lower'), RW('Fade upper', 'Velocity Fade Width Upper')]),
		sec('PITCH', 'accent', [RK('Note', 'Tone Coarse Tune'), RK('Fine', 'Tone Fine Tune'), RK('Random', 'Tone Random Pitch Depth'),
			sub('Envelope'), RK('Depth', 'Pitch Env Depth'), RK('Velocity sens', 'Pitch Env Velocity Sens'), RK('T1 velocity sens', 'Pitch Env Time 1 Velocity Sens'),
			RK('T4 velocity sens', 'Pitch Env Time 4 Velocity Sens'), faders('PITCH')]),
		sec('TVF', 'orange', [RK('Filter type', 'TVF Filter Type'), RK('Cutoff', 'TVF Cutoff Frequency'), RK('Resonance', 'TVF Resonance'), RK('Resonance velocity', 'TVF Resonance Velocity Sens'),
			RK('Cutoff velocity curve', 'TVF Cutoff Velocity Curve'), RK('Cutoff velocity sens', 'TVF Cutoff Velocity Sens'),
			sub('Envelope'), RK('Depth', 'TVF Env Depth'), RK('Velocity sens', 'TVF Env Velocity Sens'), RK('T1 velocity sens', 'TVF Env Time 1 Velocity Sens'),
			RK('T4 velocity sens', 'TVF Env Time 4 Velocity Sens'), RK('Velocity curve', 'TVF Env Velocity Curve Type'), faders('TVF')]),
		sec('TVA', 'green', [RK('Level', 'Tone Level'), RK('Velocity curve', 'TVA Level Velocity Curve'), RK('Velocity sens', 'TVA Level Velocity Sens'),
			RK('Pan', 'Tone Pan'), RK('Random pan', 'Tone Random Pan Depth'), RK('Alternate pan', 'Tone Alternate Pan Depth'),
			sub('Envelope'), RK('T1 velocity sens', 'TVA Env Time 1 Velocity Sens'), RK('T4 velocity sens', 'TVA Env Time 4 Velocity Sens'), faders('TVA')]),
		sec('OUTPUT', null, [RK('Output', 'Tone Output Assign'), RK('Dry', 'Tone Dry Send Level'), sub('Sends through the MFX'), RK('Chorus', 'Tone Chorus Send Level'),
			RK('Reverb', 'Tone Reverb Send Level'), sub('Sends past the MFX'), RK('Chorus', 'Tone Chorus Send Level (non MFX)'), RK('Reverb', 'Tone Reverb Send Level (non MFX)')]),
	];

	// the chosen block's pictures: the waves' velocity ranges, the chosen one's dragged; a shared block's envelope
	const tag = `Key ${noteName(ctx.state.key)}`;
	const waves = N.map((i) => ({ label: `WAVE ${i + 1}`, color: TONE_COLORS[i], on: () => on(i), name: () => nameOfWave(ctx, K, WMT(i), 'Wave Number L (Mono)', H) || '', vel: velNames(i) }));
	const ranges = () => ({ title: 'Velocity', tag: `Wave ${w + 1}`, tools: legend(waves.map((q, i) => ({ id: i, name: String(i + 1), color: q.color })), w, (i) => !on(i), alone),
		draw: (ww, hh) => velocityRanges(S, K, waves, w, { w: ww, h: hh, pick: alone }) });
	const envOf = (id, color) => ({ title: `${id} envelope`, tag,
		draw: (ww, hh) => envelopeSet(S, [{ id, name: id, color, at: K, ...envNames(ctx, K, id) }], 0, { w: ww, h: hh, ...envHeld(id) }) });
	const pictures = () => (block === 'PITCH' ? [envOf('PITCH', 'accent')]
		: block === 'TVF' ? [{ title: 'Frequency response', tag, h: 96, draw: (ww, hh) => H.filterOf(ctx, K, { w: ww, h: hh }) }, envOf('TVF', 'orange')]
			: block === 'TVA' ? [envOf('TVA', 'green')] : [ranges()]);
	const { open, pick } = sectionsOf(ctx, block, (id) => H.go(w, id));
	return palettePage({ key: `keypalette:${ctx.machine.id}`, own: { label: `KEY ${noteName(ctx.state.key)}`, name: S.name(K), go: () => H.goKey() },
		items: N.map((i) => ({ label: `WAVE ${i + 1}`, color: TONE_COLORS[i], on: on(i), sw: toggle(S, K, `${WMT(i)}Wave Switch`, { label: '' }),
			text: live(watchStore(S, K, (q) => !q || q.name.startsWith(WMT(i))), () => h('span', {}, nameOfWave(ctx, K, WMT(i), 'Wave Number L (Mono)', H) || 'off')),
			go: () => alone(i), linked: linked(i) })),
		link, cur: w, sections, selected: block, open, pick, pictures, carry: keyCarry(ctx, R, K, w), again: () => ctx.render(false) });
}

// The key's own values: KEY (its name, how its waves follow velocity; INIT of the whole key in its bar), PLAYING (how
// it plays) and WAVES, its four waves as rows beside a picture of them running into the blocks they share.  The
// groups the factory presets leave alone most often rank after the rest.
// xvKey(ctx, R, K, H) -> node; H as xvRhythmWave's
export function xvKey(ctx, R, K, H) {
	const S = ctx.store, key = noteName(ctx.state.key);
	const { T, L, V, W, A, G, lines } = kit(ctx);
	const ranks = ranksOf(ctx, 'key'), rank = (g, k) => g && { ...g, rank: ranks[k] };
	const name = { node: nameField(S, K, 'Name'), cols: 3, h: 50 };
	const voices = rank(G('Voices', A(K, 'Assign Type', 'Assign'), L(K, 'Mute Group', 'Mute group', 70)), 'voices');
	const env = rank(G('Envelope', A(K, 'Tone Env Mode', 'Mode')), 'env');
	const vel = rank(G('Velocity', W(K, 'WMT Velocity Control', 'Control', 3)), 'vel');
	const bend = rank(G('Bend', V(K, 'Tone Pitch Bend Range', 'Range')), 'bend');
	const rx = rank(G('Receives', T(K, 'Tone Receive Expression', 'Expression'), T(K, 'Tone Receive Hold-1', 'Hold-1'), A(K, 'Tone Receive Pan Mode', 'Pan')), 'rx');
	const own = { id: 'KEY', title: `KEY ${key}`, tools: keyTools(ctx, R, null, () => keyFrom(ctx, K, null, null, H), (x) => keyParams(ctx, K, x)),
		forms: [{ lines: lines([G('Key', name), vel]) }, { lines: lines([G('Key', name)], [vel]) }] };
	const play = { id: 'PLAYING', title: 'PLAYING', forms: [{ lines: lines([voices, env, bend, rx]) }, { lines: lines([voices, env], [bend, rx]) }] };
	const waves = { id: 'WAVES', title: 'WAVES', forms: [{ lines: lines([waveRows(ctx, K, H)]) }],
		picture: { title: 'The key', ...KEY_SIZE, grow: 1.5, draw: (w, hh) => keyPicture(S, K, H, w, hh) } };
	return ownPage({ key: `keyown:${ctx.machine.id}`, shown: `${K.base}:${S.name(K)}`, rows: [[own, play], [waves]], narrow: [[own], [play], [waves]], again: () => ctx.render(false) });
}

// the key's four waves as rows: its switch, its wave (the box that opens the wave browser), level, pan, velocity range
function waveRows(ctx, K, H) {
	const S = ctx.store, cols = '34px 186px repeat(4, 44px)';
	const row = (w) => {
		const p = WMT(w);
		return [toggle(S, K, p + 'Wave Switch', { label: '' }), waveField(S, K, H.groupType(ctx, K, p), p + 'Wave Group ID', p + 'Wave Number L (Mono)', ctx, { label: '', box: true }),
			...['Wave Level', 'Wave Pan', 'Velocity Range Lower', 'Velocity Range Upper'].map((x) => num(S, K, p + x, { label: '', w: 40 }))];
	};
	return { title: 'Waves', cols: 7, h: 24 + 4 * 24, node: h('div', { class: 'assigns wrows', style: { gridTemplateColumns: cols } },
		h('span'), ['Wave', 'Level', 'Pan', 'Vel lo', 'Vel hi'].map((x) => h('label', {}, x)), [0, 1, 2, 3].map(row)) };
}

// The key's four waves running into the blocks they share: a lane a wave in its colour, its WG box, the lanes joined
// into PITCH, TVF, TVA and OUTPUT; a wave switched off dimmed.  At its own size in the middle of w by hh, larger where
// they have room (to half as large again), smaller where they have not, pad at least on every side.  A WG box opens
// its wave's WG, a shared block's box that block on the wave last shown; each lights under the pointer.
const KG = { lx: 74, bw: 56, bh: 20, lane: 30, pad: 14, bus: 22, gap: 30, ow: 66 };
const KEY_SIZE = { w: KG.lx + KG.bw + KG.bus + 10 + 3 * (KG.bw + KG.gap) + KG.ow + 2, h: 2 * KG.pad + 3 * KG.lane + KG.bh };
function keyPicture(S, K, H, w, hh) {
	const watch = watchStore(S, K, (q) => !q || /Wave Switch$/.test(q.name));
	return picture({ w, h: hh, cls: 'struct', title: 'A box opens that block', watch, draw: (g) => {
		const inner = KEY_SIZE.w - 2, k = Math.min(1.5, (w - 2 * KG.pad) / inner, (hh - 2 * KG.pad) / (3 * KG.lane + KG.bh)), f = Math.min(1.25, Math.sqrt(k));
		const [bw, bh, lane] = [KG.bw, KG.bh, KG.lane].map((v) => v * k);
		const ox = Math.round((w - inner * k) / 2), oy = Math.round((hh - 3 * lane - bh) / 2);
		const arrow = (x, y, o) => g.path(`M${x - 6},${y - 3.5} L${x - 6},${y + 3.5} L${x},${y} Z`, { fill: 'dim', stroke: 'none', opacity: o });
		const box = (x, y, ww, label, stroke, o, go) => {
			const b = g.rect(x, y, ww, bh, { rx: 3, fill: 'pane2', stroke, width: 1.4, opacity: o, cursor: 'pointer', role: 'opens' });
			b.on = { click: go };
			g.text(x + ww / 2, y + bh / 2 + 3.5 * f, label, { anchor: 'middle', size: 10 * f, weight: 'bold', fill: 'text', opacity: o, role: 'over' });
		};
		const bx = ox + (KG.lx + KG.bw + KG.bus) * k, my = oy + 1.5 * lane + bh / 2;
		const ys = [0, 1, 2, 3].map((i) => oy + i * lane + bh / 2), lit = [0, 1, 2, 3].map((i) => (S.get(K, `${WMT(i)}Wave Switch`) ? 1 : 0.4));
		for (let i = 0; i < 4; i++) {
			g.circle(ox + 4 * k, ys[i], 3.5 * f, { fill: TONE_COLORS[i], opacity: lit[i] });
			g.text(ox + 13 * k, ys[i] + 3.5 * f, `WAVE ${i + 1}`, { size: 10 * f, weight: 'bold', fill: 'text', opacity: lit[i] });
			box(ox + KG.lx * k, ys[i] - bh / 2, bw, 'WG', TONE_COLORS[i], lit[i], () => H.go(i, 'WG'));
			g.line(ox + KG.lx * k + bw, ys[i], bx, ys[i], { stroke: 'dim', width: 1.3, opacity: lit[i] });
		}
		const on = Math.max(...lit);
		g.line(bx, ys[0], bx, ys[3], { stroke: 'dim', width: 1.3, opacity: on });
		let x = bx + 10 * k;
		g.line(bx, my, x - 5, my, { stroke: 'dim', width: 1.3, opacity: on });
		arrow(x, my, on);
		const xs = [];
		[['PITCH', 'accent'], ['TVF', 'orange'], ['TVA', 'green'], ['OUTPUT', 'line2']].forEach(([id, c], i) => {
			const ww = id === 'OUTPUT' ? KG.ow * k : bw;
			if (i) {
				g.line(x - KG.gap * k, my, x - 5, my, { stroke: 'dim', width: 1.3, opacity: on });
				arrow(x, my, on);
			}
			box(x, my - bh / 2, ww, id, c, 1, () => H.go(null, id));
			xs.push([x, x + ww]);
			x += ww + KG.gap * k;
		});
		g.text((xs[0][0] + xs[3][1]) / 2, my + bh / 2 + 16 * f, 'shared by the key’s waves', { anchor: 'middle', size: 9 * f, fill: 'dim' });
	} });
}

// Row 2 of a rhythm key's pages, under its key strip: KEY (the key's own values), then a chip a wave: its switch, name,
// wave, velocity range small
export function keyChips(ctx, R, K, w, H) {
	const S = ctx.store;
	const range = (i) => chipRange(S, K, `${WMT(i)}Velocity`, () => [(S.get(K, velNames(i).lower) - 1) / 127, S.get(K, velNames(i).upper) / 127], TONE_COLORS[i]);
	const name = live(watchStore(S, K, (q) => !q || /Name/.test(q.name)), () => h('span', {}, S.name(K) || '—'));
	return itemChips({ label: `KEY ${noteName(ctx.state.key)}`, name, sel: w == null, go: () => H.goKey() },
		[0, 1, 2, 3].map((i) => ({ label: `WAVE ${i + 1}`, sel: i === w, on: !!S.get(K, `${WMT(i)}Wave Switch`),
			sw: toggle(S, K, `${WMT(i)}Wave Switch`, { label: '' }),
			text: live(watchStore(S, K, (q) => !q || q.name.startsWith(WMT(i))), () => h('span', {}, nameOfWave(ctx, K, WMT(i), 'Wave Number L (Mono)', H) || 'off')),
			range: range(i), go: () => H.go(i) })), keyCarry(ctx, R, K, w));
}

// ------------------------------------------------------------------ copying

// Row 2's chips and the pipeline's cards carried to each other (tonekit.js toneCarry): CONTROL is the patch's, and takes
// nothing
const KEYS = {};
export const toneCarry = (ctx, P, t, block = null) => carryTones(ctx, t, { block, params: (i, id) => toneParams(ctx, P, i, id), refuse: ['CONTROL'],
	wg: 'the key and velocity ranges with them', whole: (n) => `Every parameter of the tone and its key and velocity ranges (${n}); its switch stays.` });

// A rhythm key's: a wave's chip onto WG, or onto another wave's chip, that wave into the other (its WG); WG's card
// onto a wave's chip, the chosen wave into it; the KEY chip onto a key of the key strip, the whole key; a shared
// block's card onto a key of the strip, that block into the key.  The shared blocks are the key's, and take no wave.
export function keyCarry(ctx, R, K, w) {
	const cur = ctx.state.key, wave = (i) => `WAVE ${i + 1}`, key = (n) => `KEY ${noteName(n)}`;
	const whole = (x) => !!x.key || (!!x.block && x.block !== 'WG');
	return {
		set: KEYS,
		lifts: (k) => {
			const T = keyOf(k);
			if (T.kind === 'own')
				return { label: key(cur), what: { key: true } };
			if (T.kind === 'chip')
				return { label: wave(T.x), what: { wave: T.x } };
			if (T.kind === 'card')
				return T.x === 'WG' ? (w != null ? { label: `${wave(w)}’s WG`, what: { wave: w, block: 'WG' } } : null) : { label: `${key(cur)}’s ${T.x}`, what: { block: T.x } };
			return null;
		},
		takes: (x, k) => {
			const T = keyOf(k);
			if (T.kind === 'keys')
				return whole(x) ? 'keys' : null;
			if (T.kind === 'key')
				return whole(x) && T.x !== cur ? (x.key ? `${key(cur)} → ${key(T.x)}` : `${key(cur)}’s ${x.block} → ${key(T.x)}`) : null;
			if (T.kind === 'chip' && x.wave != null && T.x !== x.wave)
				return `${wave(x.wave)}${x.block ? '’s WG' : ''} → ${wave(T.x)}`;
			if (T.kind === 'card' && T.x === 'WG' && x.wave != null && !x.block && w != null && x.wave !== w)
				return `${wave(x.wave)}’s WG → ${wave(w)}`;
			return null;
		},
		drop: (x, k) => {
			const T = keyOf(k), S = ctx.store;
			if (T.kind === 'key') {
				const id = x.key ? null : x.block;
				keyOntoKey(ctx, cur, T.x, id, keyParams(ctx, K, id), keyParams(ctx, R.key(T.x), id),
					(n) => (id ? `Its ${n} parameters, shared by the key’s waves.` : `Every parameter of the key (${n}): its name, its four waves and what they share.`));
				return;
			}
			const to = T.kind === 'chip' ? T.x : w, A = waveParams(ctx, K, x.wave), B = waveParams(ctx, K, to);
			confirmCopy(`Copy ${wave(x.wave)} into ${wave(to)}?`, `Its ${A.length} parameters (its WG); its switch stays.`, async () => {
				if (!(await copyPairs(S, paired(A, B))))
					return ctx.status('The unit did not answer.');
				ctx.status(`Wave ${x.wave + 1} copied into wave ${to + 1}.`);
			});
		},
	};
}
// the key strip's keys as takers, on a rhythm key's tone pages (keysFrame's strip)
export const keyStripTakers = (ctx, R, K, w, at) => keyTakers(keyCarry(ctx, R, K, w), at);

// COPY FROM… of tone t's block `id` (tonekit.js blockFrom), of a rhythm key's block (keyFrom: WG wave w's; id null the
// whole key)
const blockFrom = (ctx, P, t, id, H, into = null) => fromBlock(ctx, P, t, id, { into, parts: H.parts ? H.parts('PATCHES') : null, patchIn: H.patchIn,
	leaves: (Q) => [Q.common, Q.tmt, ...Q.tones], params: (Q, i, x) => toneParams(ctx, Q, i, x), on: (Q, i) => !!ctx.store.get(Q.tmt, `TMT${i + 1} Tone Switch`),
	waves: (at) => wavesText(ctx, at, '', H), glance: (at) => GLANCE[id](ctx, at), thumb: THUMB[id] ? (at) => THUMB[id](ctx, at) : null });
const keyFrom = (ctx, K, w, id, H, into = null) => fromKey(ctx, K, w, id, { into, parts: H.parts ? H.parts('RHYTHM SETS') : null, rhythmIn: H.rhythmIn, lo: 21, hi: 108,
	names: (R) => [[R.common, ctx.machine.nameBytes['RHYTHM SETS']], ...Array.from({ length: 88 }, (_, i) => [R.key(i + 21), ctx.store.nameLen || 12])],
	keyName: (R, n) => ctx.store.name(R.key(n)), waves: true, waveOn: (KK, i) => !!ctx.store.get(KK, `${WMT(i)}Wave Switch`),
	waveName: (KK, i) => nameOfWave(ctx, KK, WMT(i), 'Wave Number L (Mono)', H),
	params: (KK, x, i) => (x === 'WG' ? waveParams(ctx, KK, i) : keyParams(ctx, KK, x)) });
