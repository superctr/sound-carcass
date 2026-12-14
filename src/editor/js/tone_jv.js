// A patch's tone on the JV family's machines (the JV-1080, the JV-2080, the JV-880), on tonepage.js: WG, PITCH, TVF,
// TVA and OUTPUT, then LFO 1, LFO 2 and CONTROL (the tone's controllers' destinations and depths, and on the
// JV-1080 and JV-2080 the patch's sources and hold settings), every parameter of the tone; row 2's chips of the
// tones; the patch's own page; a rhythm key, which is one tone: its WG, PITCH, TVF, TVA and OUTPUT.  The JV-880's
// tone is the simpler one its map has, its patch without structures.
//
// H: what the pages know (pages_jv1080.js, pages_jv880.js): curve(ctx, at, name, label, o) the velocity curve's
// picker, filterOf(ctx, at, o) the filter's graph, patchIn(area) and rhythmIn(area) a sound's leaves there,
// parts(kind) PARTS for COPY FROM…, waveName(ctx, at) a tone's wave by name, go(t, block) a tone's block shown,
// goCommon() the patch's own page, goKey(block) a rhythm key's block shown

import { h, nameField, toggle, select, num, waveField, biasPlot, rangesPicture, velocityRanges, lfoTimeline, lfoPlot, live, watchStore } from './ui.js';
import { slider } from './strips.js';
import { word } from './words.js';
import { noteName } from './map.js';
import { tonePage, ownPage, itemChips, keyTakers } from './tonepage.js';
import { palettePage } from './palette.js';
import { assignGroup } from './fxpage.js';
import { TONE_COLORS, LFO_COLOR, keyTools, toneTools, kit, envKit, structurePicture, STRUCT_SIZE, STRUCT_LEAST, chipRange, sysControls, said,
	toneCarry as carryTones, keyCarry as carryKey, blockFrom as fromBlock, keyFrom as fromKey, soundTools, fewOwn, legend, tonesSaid, palRows, palFaders,
	palEnvelope, together, linkTones, sectionsOf } from './tonekit.js';

// The two maps' names: the JV-1080's (the JV-2080's the same, with more at the blocks' ends) and the JV-880's
const JV1080 = {
	// the envelopes: each block's name lead and its levels (none at 0)
	env: { PITCH: ['P-ENV', 4], TVF: ['F-ENV', 4], TVA: ['A-ENV', 3] },
	// each block's parameters, a leaf's names (INIT and the copies take them), of a tone and of a rhythm key
	own: {
		WG: /^(Wave |FXM |Tone delay |Velocity cross fade|Velocity range |Key range |(Redamper|Volume|Hold-1|Bender|Pan) control switch)/,
		PITCH: /^(Coarse tune|Fine tune|Random pitch|Pitch keyfollow|P-ENV )/,
		TVF: /^(Filter type|Cutoff |Resonance|F-ENV )/,
		TVA: /^(Tone level|Bias |A-ENV |Tone pan|Pan keyfollow|Random pan|Alternate pan)/,
		OUTPUT: /^(Output |Chorus send|Reverb send)/,
		'LFO 1': /^(LFO 1 |(Pitch|Filter|Amplitude|Pan) LFO 1 )/, 'LFO 2': /^(LFO 2 |(Pitch|Filter|Amplitude|Pan) LFO 2 )/,
		CONTROL: /^Controller \d /,
	},
	keyOwn: {
		WG: /^Wave /,
		PITCH: /^(Source key|Fine tune|Random pitch|P-ENV )/,
		TVF: /^(Filter type|Cutoff |Resonance|F-ENV )/,
		TVA: /^(Tone level|A-ENV |Tone pan|Random pan|Alternate pan|Pan control switch)/,
		OUTPUT: /^(Output |Chorus send|Reverb send)/,
	},
	// an LFO's names (lead "LFO 1 ") as ui.js's pictures take the XV's, and its depths' (the LFO's number for #)
	lfo: { 'Wave Form': 'waveform', Offset: 'level offset', 'Delay Time': 'delay time', 'Fade Time': 'fade time', 'Fade Mode': 'fade mode', Rate: 'rate' },
	depths: [['Pitch LFO # depth', 'PITCH', 'Pitch'], ['Filter LFO # depth', 'TVF', 'TVF'], ['Amplitude LFO # depth', 'TVA', 'TVA'], ['Pan LFO # depth', 'TVA', 'Pan']],
	keys: [35, 98],
	// its controllers' sources: the first fixed, the others the patch's (Patch control source 2, 3)
	controls: ['Modulation'],
};
const JV880 = {
	env: { PITCH: ['P-ENV', 4], TVF: ['TVF-ENV', 4], TVA: ['TVA-ENV', 3] },
	own: {
		WG: /^(Wave |FXM |Tone delay |Velocity range |Volume switch|Hold-1 switch)/,
		PITCH: /^(Pitch coarse|Pitch fine|Random pitch|Pitch key follow|P-ENV )/,
		TVF: /^(Filter mode|Cutoff |Resonance|TVF-ENV )/,
		TVA: /^(Level|Pan|TVA-ENV )/,
		OUTPUT: /^(Dry level|Reverb send|Chorus send|Output select)/,
		'LFO 1': /^LFO 1 /, 'LFO 2': /^LFO 2 /,
		CONTROL: /^(Modulation|Aftertouch|Expression) /,
	},
	keyOwn: {
		WG: /^Wave /,
		PITCH: /^(Coarse tune|Pitch fine|Random pitch|P-ENV )/,
		TVF: /^(Filter mode|Cutoff|Resonance|TVF-ENV )/,
		TVA: /^(Level|Pan|TVA-ENV )/,
		OUTPUT: /^(Dry level|Reverb send|Chorus send|Output select)/,
	},
	lfo: { 'Wave Form': 'form', Offset: 'offset', 'Delay Time': 'delay', 'Fade Time': 'fade time', 'Fade Mode': 'fade polarity', Rate: 'rate' },
	depths: [['LFO # pitch depth', 'PITCH', 'Pitch'], ['LFO # TVF depth', 'TVF', 'TVF'], ['LFO # TVA depth', 'TVA', 'TVA']],
	keys: [36, 96],
	// its three controllers, each a tone's own
	controls: ['Modulation', 'Aftertouch', 'Expression'],
};
const namesOf = (ctx) => (ctx.machine.id === 'jv880' ? JV880 : JV1080);
export const jvKeys = (ctx) => namesOf(ctx).keys;

// a block of a tone or a rhythm key in a few words, where the browser shows another sound's; its small picture
const first = (ctx, at, ...xs) => xs.find((x) => ctx.map.has(at.id, x)) || xs[0];
const GLANCE = {
	WG: (ctx, at) => `gain ${said(ctx, at, 'Wave gain') || '—'}${ctx.store.get(at, 'FXM switch') ? ' · FXM' : ''}`,
	PITCH: (ctx, at) => `coarse ${said(ctx, at, first(ctx, at, 'Coarse tune', 'Pitch coarse'))} · fine ${said(ctx, at, first(ctx, at, 'Fine tune', 'Pitch fine'))}`,
	TVF: (ctx, at) => `${said(ctx, at, first(ctx, at, 'Filter type', 'Filter mode'))} · cutoff ${said(ctx, at, 'Cutoff frequency')}`,
	TVA: (ctx, at) => `level ${said(ctx, at, first(ctx, at, 'Tone level', 'Level'))} · pan ${said(ctx, at, first(ctx, at, 'Tone pan', 'Pan'))}`,
	OUTPUT: (ctx, at) => `to ${said(ctx, at, first(ctx, at, 'Output assign', 'Output select'))}`,
	'LFO 1': (ctx, at) => `${said(ctx, at, `LFO 1 ${namesOf(ctx).lfo['Wave Form']}`)} · rate ${said(ctx, at, 'LFO 1 rate')}`,
	'LFO 2': (ctx, at) => `${said(ctx, at, `LFO 2 ${namesOf(ctx).lfo['Wave Form']}`)} · rate ${said(ctx, at, 'LFO 2 rate')}`,
	CONTROL: (ctx, at) => `${controlRows(ctx, at).filter((r) => r.on).length} destinations`,
};
const THUMB = {
	PITCH: (ctx, at) => envs(ctx, at).envThumb('PITCH'),
	TVF: (ctx, at) => envs(ctx, at).envThumb('TVF'),
	TVA: (ctx, at) => envs(ctx, at).envThumb('TVA'),
	'LFO 1': (ctx, at) => (w, hh) => lfoPlot(ctx.store, at, 'LFO 1 ', { w, h: hh, color: LFO_COLOR['LFO 1'], names: namesOf(ctx).lfo }),
	'LFO 2': (ctx, at) => (w, hh) => lfoPlot(ctx.store, at, 'LFO 2 ', { w, h: hh, color: LFO_COLOR['LFO 2'], names: namesOf(ctx).lfo }),
};

// a block's envelope's times and levels on a tone or a rhythm key (at): { times: [T1-T4], levels: [L0-L4, null where it
// has none] }
function envNames(ctx, at, id) {
	const [k, n] = namesOf(ctx).env[id], has = (x) => !!ctx.map.block(at.id).byName[x];
	return { times: [1, 2, 3, 4].map((i) => `${k} time ${i}`), levels: [0, 1, 2, 3, 4].map((i) => (i && i <= n && has(`${k} level ${i}`) ? `${k} level ${i}` : null)) };
}
// the envelopes of a tone or a rhythm key (at) on one time scale (tonekit.js envKit), the pictures at least min high
function envs(ctx, at, min = 150) {
	return envKit(ctx, [['PITCH', 'accent'], ['TVF', 'orange'], ['TVA', 'green']].map(([id, color]) => ({ id, name: id, color, at, ...envNames(ctx, at, id) })), min);
}

// a tone's wave as a box that opens the wave browser
const waveBox = (ctx, at, label) => waveField(ctx.store, at, 'Wave group', ctx.map.has(at.id, 'Wave group ID') ? 'Wave group ID' : null, 'Wave number', ctx, { label, box: true });

// ------------------------------------------------------------------ what a block is, to INIT and to copy

// A tone's block's parameters as [leaf, parameter] pairs, in the same order from tone to tone and patch to patch: the
// block's (own), the whole tone's (id null) every parameter but its switch
export function toneParams(ctx, P, t, id) {
	const at = P.tones[t], O = namesOf(ctx).own;
	return ctx.map.block(at.id).params.filter((q) => !q.absent && (id ? O[id].test(q.name) : q.name !== 'Tone switch')).map((q) => [at, q]);
}
// a rhythm key's block's, the whole key's (id null) every parameter
function keyParams(ctx, K, id) {
	const O = namesOf(ctx).keyOwn;
	return ctx.map.block(K.id).params.filter((q) => !q.absent && (!id || O[id].test(q.name))).map((q) => [K, q]);
}

// a tone's controllers' destinations and depths: { c (1-3), d (1-4), dest, depth, src (the patch's source parameter,
// none where it is fixed), on }
function controlRows(ctx, at) {
	const S = ctx.store, C = namesOf(ctx) === JV880 ? JV880.controls : null;
	const rows = [];
	for (let c = 1; c <= 3; c++)
		for (let d = 1; d <= 4; d++) {
			const dest = C ? `${C[c - 1]} destination ${d}` : `Controller ${c} destination ${d}`, depth = C ? `${C[c - 1]} sense ${d}` : `Controller ${c} depth ${d}`;
			if (ctx.map.has(at.id, dest))
				rows.push({ c, d, dest, depth, on: S.text(at, dest) !== 'OFF' });
		}
	return rows;
}
// the blocks a controller's destination moves
const DEST_TO = [[/^PCH$/, 'PITCH'], [/^(CUT|RES)$/, 'TVF'], [/^(LEV|PAN)$/, 'TVA'], [/^(MIX|CHO|REV)$/, 'OUTPUT'], [/LFO1/, 'LFO 1'], [/LFO2/, 'LFO 2']];
const destBlock = (t) => (DEST_TO.find(([re]) => re.test(t)) || [])[1] || null;

// ------------------------------------------------------------------ a patch's tone

export function jvTone(ctx, P, t, block, H) {
	const S = ctx.store, at = P.tones[t], C = P.common, N = namesOf(ctx), jv880 = N === JV880;
	const { has, K, T, W, L, V, G, CV, SW, grows, lines, text } = kit(ctx, H);
	const { envPicture, envThumb } = envs(ctx, at);
	const watchTone = [watchStore(S, at)];
	const sl = (x) => slider(S, at, x);
	const n = (x) => first(ctx, at, ...x.split('|'));

	// the tones' ranges: the key and velocity ranges of each (the JV-880's velocity alone)
	const tones = P.tones.map((a, i) => ({ label: `TONE ${i + 1}`, color: TONE_COLORS[i], at: a, on: () => !!S.get(a, 'Tone switch'),
		name: () => H.waveName(ctx, a) || '', key: { lower: 'Key range lower', upper: 'Key range upper' }, vel: { lower: 'Velocity range lower', upper: 'Velocity range upper' } }));
	const pick = (i) => H.go(i, 'WG');
	const legend = h('div', { class: 'lg' }, tones.map((q, i) => h('span', { class: i === t ? 'on' : q.on() ? null : 'hid', onclick: i === t ? null : () => pick(i) },
		h('i', { style: { background: `var(--${q.color})` } }), q.label)));
	const rangesPic = jv880 ? { title: 'Velocity: the patch’s four tones', min: 200, tall: 420, tools: legend, draw: (w, hh) => velocityRanges(S, at, tones, t, { w, h: hh, pick }) }
		: { title: 'Ranges', min: 200, tall: 520, tools: legend, draw: (w, hh) => rangesPicture(S, at, tones, t, { w, h: hh, pick }) };
	// the tone's ranges as value boxes, a row each
	const rows = [...(has(at, 'Key range lower') ? [['Key range', 'Key']] : []), ['Velocity range', 'Velocity']];
	const ranges = () => ({ title: 'Ranges', cols: 3, h: 30 + 24 * rows.length, node: h('div', { class: 'assigns', style: { gridTemplateColumns: '58px repeat(2, 52px)' } },
		h('span'), ['Lower', 'Upper'].map((x) => h('label', {}, x)),
		rows.map(([k, label]) => [h('label', {}, label), ['lower', 'upper'].map((x) => num(S, at, `${k} ${x}`, { label: '', w: 52 }))])) });

	// what the movers reach
	const lfoTo = (k) => [...new Set(N.depths.filter(([x]) => { const p = S.param(at, x.replace('#', k)); return !p.absent && S.get(at, p) !== (p.fmt.center ?? 0); }).map(([, b]) => b))];
	const sourceOn = (c) => (jv880 || c === 1 ? true : has(C, `Patch control source ${c}`) && S.get(C, `Patch control source ${c}`) !== 0);
	const ctlTo = () => [...new Set(controlRows(ctx, at).filter((r) => r.on && sourceOn(r.c)).map((r) => destBlock(S.text(at, r.dest))).filter(Boolean))];

	// COPY FROM… and INIT in a block's bar
	const { tools } = toneTools(ctx, P, t, (id) => toneParams(ctx, P, t, id), (id) => blockFrom(ctx, P, t, id, H));

	const lfo = (k) => {
		const p = `LFO ${k} `, id = `LFO ${k}`, color = LFO_COLOR[id], f = (x) => p + N.lfo[x];
		const depth = (x) => x.replace('#', k);
		const moves = () => N.depths.map(([x, , label]) => [label, text(at, depth(x))]).filter(([, v]) => v && !/^[+-]?0$/.test(v)).map(([x, v]) => `${x} ${v}`).join(' · ') || 'nothing';
		return { id, title: id, kind: 'mod', color, wire: color, to: () => lfoTo(k), watch: watchTone, tag: () => GLANCE[id](ctx, at),
			card: { rows: [['Form', select(S, at, f('Wave Form'), { label: '' })], ['Rate', sl(f('Rate'))], ['Moves', live(watchStore(S, at), () => h('b', {}, moves()))]],
				thumb: THUMB[id](ctx, at) },
			lines: lines([G('Wave', L(at, f('Wave Form'), 'Form', 116), K(at, f('Rate'), 'Rate'), T(at, p + (jv880 ? 'synchro' : 'key trigger'), 'Key trigger'), W(at, p + 'external sync', 'Sync')),
				G('Offset', W(at, f('Offset'), '', 5))],
			[G('Delay', K(at, f('Delay Time'), 'Time')), G('Fade', W(at, f('Fade Mode'), 'Mode'), K(at, f('Fade Time'), 'Time')),
				G('Depth', ...N.depths.map(([x, , label]) => K(at, depth(x), label)))]),
			picture: { title: 'From key on', tall: 380, min: 150, draw: (w, hh) => lfoTimeline(S, at, p, { w, h: hh, color, names: N.lfo }) },
			tools: tools(id) };
	};

	// CONTROL: a controller a group, its four destinations and depths as rows; the JV-1080's sources are the patch's
	// (the first fixed), with how each holds, the system controls beside them
	const ctlGroup = (c) => {
		const rs = controlRows(ctx, at).filter((r) => r.c === c);
		const src = jv880 || c === 1 ? h('span', {}, N.controls[c - 1]) : select(S, C, `Patch control source ${c}`, { label: '' });
		return assignGroup(jv880 ? N.controls[c - 1] : `Controller ${c}`, rs.map((r) => ({ n: r.d === 1 ? c : '', off: !sourceOn(c) || !r.on,
			source: r.d === 1 ? src : h('span'), target: select(S, at, r.dest, { label: '' }), range: [slider(S, at, r.depth)] })),
		['Source', 'Moves', 'Depth'], { sourceW: 116, targetW: 90, rangeW: 124 });
	};
	const hold = jv880 ? null : G('Hold or peak', W(C, 'Control 1 hold/peak', 'Ctrl 1'), W(C, 'Control 2 hold/peak', 'Ctrl 2'), W(C, 'Control 3 hold/peak', 'Ctrl 3'),
		W(C, 'EFX control hold/peak', 'EFX'));

	const blocks = [
		{ id: 'WG', title: 'WG', kind: 'path', watch: watchTone, tag: () => H.waveName(ctx, at) || 'no wave',
			card: { waves: [waveBox(ctx, at, '')],
				rows: [...(has(at, 'Wave gain') ? [['Gain', live(watchStore(S, at), () => h('b', {}, text(at, 'Wave gain')))]] : []),
					['FXM', live(watchStore(S, at), () => h('b', {}, S.get(at, 'FXM switch') ? [has(at, 'FXM color') ? `color ${text(at, 'FXM color')}` : null, text(at, 'FXM depth')].filter(Boolean).join(' · ') : 'off'))],
					jv880 ? ['Velocity', live(watchStore(S, at), () => h('b', {}, `${S.get(at, 'Velocity range lower')}–${S.get(at, 'Velocity range upper')}`))]
						: ['Keys', live(watchStore(S, at), () => h('b', {}, `${noteName(S.get(at, 'Key range lower'))}–${noteName(S.get(at, 'Key range upper'))}`))]] },
			lines: lines([G('Wave', { node: waveBox(ctx, at, 'Wave'), cols: 3, h: 50 }, W(at, 'Wave gain', 'Gain', 4)),
				G('FXM', T(at, 'FXM switch', 'Switch'), W(at, 'FXM color', 'Color', 4), K(at, 'FXM depth', 'Depth')),
				G('Velocity', T(C, first(ctx, C, 'Velocity range switch', 'Velocity switch'), 'Ranges'), K(at, 'Velocity cross fade depth', 'X-fade'))],
			[ranges(), G('Tone delay', L(at, 'Tone delay mode', 'Mode', 120), K(at, 'Tone delay time', 'Time')),
				G('Receives', SW(T(at, 'Bender control switch', 'Bender'), T(at, n('Volume control switch|Volume switch'), 'Volume'), T(at, n('Hold-1 control switch|Hold-1 switch'), 'Hold-1'),
					T(at, 'Redamper control switch', 'Redamper'))),
				G('Pan received', W(at, 'Pan control switch', ''))]),
			picture: rangesPic, tools: tools('WG') },
		{ id: 'PITCH', title: 'PITCH', kind: 'path', color: 'accent', watch: watchTone, tag: () => GLANCE.PITCH(ctx, at),
			card: { rows: [['Coarse', sl(n('Coarse tune|Pitch coarse'))], ['Fine', sl(n('Fine tune|Pitch fine'))], ['Env depth', sl('P-ENV depth')]], thumb: envThumb('PITCH') },
			lines: lines([G('Pitch', K(at, n('Coarse tune|Pitch coarse'), 'Coarse'), K(at, n('Fine tune|Pitch fine'), 'Fine'), K(at, 'Random pitch depth', 'Random'),
				K(at, n('Pitch keyfollow|Pitch key follow'), 'Keyfollow')),
			G('Envelope', K(at, 'P-ENV depth', 'Depth'), K(at, n('P-ENV velocity sensitivity|P-ENV velocity level sense'), 'Vel sens')),
			G('Times', K(at, n('P-ENV velocity time 1 sensitivity|P-ENV velocity on time sense'), 'T1 vel'), K(at, n('P-ENV velocity time 4 sensitivity|P-ENV velocity off time sense'), 'T4 vel'),
				K(at, n('P-ENV time keyfollow|P-ENV time key follow'), 'Time KF'))]),
			picture: envPicture('PITCH'), tools: tools('PITCH') },
		{ id: 'TVF', title: 'TVF', kind: 'path', color: 'orange', watch: watchTone, tag: () => GLANCE.TVF(ctx, at),
			card: { rows: [['Type', select(S, at, n('Filter type|Filter mode'), { label: '' })], ['Cutoff', sl('Cutoff frequency')], ['Resonance', sl('Resonance')]], thumb: envThumb('TVF') },
			lines: jv880 ? lines([G('Filter', W(at, 'Filter mode', 'Type'), K(at, 'Cutoff frequency', 'Cutoff'), K(at, 'Resonance', 'Resonance'), W(at, 'Resonance mode', 'Res mode')),
				((f) => (f ? { title: null, ...grows(f, 6, 84) } : null))(H.filterOf(ctx, at, { w: 6 * 68 - 20, h: 70 }))],
			[G('Cutoff', K(at, 'Cutoff key follow', 'Keyfollow')),
				G('Envelope', K(at, 'TVF-ENV depth', 'Depth'), CV(at, 'TVF-ENV velocity curve', 'Vel curve'), K(at, 'TVF-ENV velocity level sense', 'Vel sens')),
				G('Times', K(at, 'TVF-ENV velocity on time sense', 'T1 vel'), K(at, 'TVF-ENV velocity off time sense', 'T4 vel'), K(at, 'TVF-ENV time key follow', 'Time KF'))])
				: lines([G('Filter', W(at, 'Filter type', 'Type'), K(at, 'Cutoff frequency', 'Cutoff'), K(at, 'Resonance', 'Resonance'), K(at, 'Resonance velocity sensitivity', 'Res vel')),
					{ title: null, ...grows(H.filterOf(ctx, at, { w: 5 * 68 - 20, h: 70 }), 5, 84) }],
				[G('Cutoff', K(at, 'Cutoff keyfollow', 'Keyfollow')),
					G('Envelope', K(at, 'F-ENV depth', 'Depth'), CV(at, 'F-ENV velocity curve', 'Vel curve'), K(at, 'F-ENV velocity sensitivity', 'Vel sens')),
					G('Times', K(at, 'F-ENV velocity time 1 sensitivity', 'T1 vel'), K(at, 'F-ENV velocity time 4 sensitivity', 'T4 vel'), K(at, 'F-ENV time keyfollow', 'Time KF'))]),
			picture: envPicture('TVF'), tools: tools('TVF') },
		{ id: 'TVA', title: 'TVA', kind: 'path', color: 'green', watch: watchTone, tag: () => GLANCE.TVA(ctx, at),
			card: { rows: [['Level', sl(n('Tone level|Level'))], ['Pan', sl(n('Tone pan|Pan'))], ['Vel sens', sl(n('A-ENV velocity sensitivity|TVA-ENV velocity level sense'))]], thumb: envThumb('TVA') },
			lines: jv880 ? lines([G('Level', K(at, 'Level', 'Level'), CV(at, 'TVA-ENV velocity curve', 'Vel curve'), K(at, 'TVA-ENV velocity level sense', 'Vel sens'), K(at, 'Level key follow', 'Keyfollow')),
				G('Pan', K(at, 'Pan', 'Pan'), K(at, 'Panning key follow', 'Keyfollow'))],
			[G('Times', K(at, 'TVA-ENV velocity on time sense', 'T1 vel'), K(at, 'TVA-ENV velocity off time sense', 'T4 vel'), K(at, 'TVA-ENV time key follow', 'Time KF'))])
				: lines([G('Bias', W(at, 'Bias direction', 'Direction'), V(at, 'Bias point', 'Point'), K(at, 'Bias level', 'Level'),
					grows(biasPlot(S, at, { w: 6 * 68 - 20, h: 60, names: { level: 'Bias level', position: 'Bias point', direction: 'Bias direction' } }), 6, 84))],
				[G('Level', K(at, 'Tone level', 'Level'), CV(at, 'A-ENV velocity curve', 'Vel curve'), K(at, 'A-ENV velocity sensitivity', 'Vel sens')),
					G('Pan', K(at, 'Tone pan', 'Pan'), K(at, 'Pan keyfollow', 'Keyfollow'), K(at, 'Random pan depth', 'Random'), K(at, 'Alternate pan depth', 'Alternate')),
					G('Times', K(at, 'A-ENV velocity time 1 sensitivity', 'T1 vel'), K(at, 'A-ENV velocity time 4 sensitivity', 'T4 vel'), K(at, 'A-ENV time keyfollow', 'Time KF'))]),
			picture: envPicture('TVA'), tools: tools('TVA') },
		output(ctx, at, watchTone, tools('OUTPUT')),
		lfo(1), lfo(2),
		{ id: 'CONTROL', title: 'CONTROL', kind: 'mod', wire: 'dim', to: ctlTo, watch: [watchStore(S, at), watchStore(S, C)],
			tag: () => `${controlRows(ctx, at).filter((r) => r.on && sourceOn(r.c)).length} destinations`,
			card: { lines: () => [1, 2, 3].map((c) => {
				const mine = controlRows(ctx, at).filter((r) => r.c === c && r.on);
				const src = jv880 || c === 1 ? N.controls[c - 1] : word(text(C, `Patch control source ${c}`));
				return [String(c), !sourceOn(c) || !mine.length ? 'off' : `${src} → ${mine.map((r) => text(at, r.dest)).join(' · ')}`, !sourceOn(c) || !mine.length];
			}) },
			side: jv880 ? null : sysControls(ctx),
			lines: lines([ctlGroup(1), ctlGroup(2)], [ctlGroup(3), hold]),
			tools: tools('CONTROL') },
	];
	return tonePage({ key: `tone:${ctx.machine.id}`, blocks, selected: block, choose: (id) => H.go(t, id), again: () => ctx.render(false), carry: toneCarry(ctx, P, t, block) });
}

// OUTPUT of a tone or a rhythm key: where it goes, its level and sends
function output(ctx, at, watch, tools) {
	const S = ctx.store, { K, L, G, lines } = kit(ctx), n = (...x) => first(ctx, at, ...x);
	const to = n('Output assign', 'Output select'), lev = n('Output level', 'Dry level');
	return { id: 'OUTPUT', title: 'OUTPUT', kind: 'path', watch, tag: () => GLANCE.OUTPUT(ctx, at),
		card: { rows: [['Output', select(S, at, to, { label: '' })], ['Level', slider(S, at, lev)], ['Chorus', slider(S, at, 'Chorus send level')], ['Reverb', slider(S, at, 'Reverb send level')]] },
		lines: lines([G('Output', L(at, to, 'To', 116), K(at, lev, 'Level')), G('Sends', K(at, 'Chorus send level', 'Chorus'), K(at, 'Reverb send level', 'Reverb'))]),
		tools };
}

// ------------------------------------------------------------------ PALETTE

// PALETTE (palette.js): the patch's four tones at once, a tone a column, the tone page's blocks its sections in the
// same order, every parameter of them a row in the order the unit's own pages list it (where the JV-1080's and the
// JV-2080's differ, the XV-5080's); an envelope's times and levels a row of faders in the order it runs.  CONTROL is the tone's own: a controller its source (the first, and each of
// the JV-880's, fixed), how the patch holds it, its four destinations and depths.  The chosen block's picture holds
// every tone's, the chosen tone's dragged.
// jvPalette(ctx, P, t, block, H) -> nodes: tone t (0-3) and `block` chosen; H as jvTone's
export function jvPalette(ctx, P, t, block, H) {
	const S = ctx.store, C = P.common, ats = P.tones, N = [0, 1, 2, 3], NM = namesOf(ctx), jv880 = NM === JV880;
	const on = (i) => !!S.get(ats[i], 'Tone switch');
	// (a switch thrown dims or lights its column)
	ats.forEach((a) => S.bind(a, (q) => { if (q && q.name === 'Tone switch') ctx.render(false); }));
	const { R: row, one, sub, span: pair, flags } = palRows(ctx, ats);
	// (a row by the first of its names the machine has: the JV-1080's, else the JV-880's)
	const R = (label, x, kind) => row(label, first(ctx, ats[0], ...x.split('|')), kind);
	const span = (label, k) => pair(label, (i) => [ats[i], `${k} lower`, `${k} upper`]);
	const wave = { label: 'Wave', cells: ats.map((a) => waveBox(ctx, a, '')) };
	const faders = (id) => ({ label: 'Envelope', tall: true, cells: ats.map((a, i) => palFaders(ctx, a, envNames(ctx, a, id), id, i === t && id === block)) });

	// (COPY FROM… and INIT act on every tone chosen together)
	const { picked, linked, link, alone } = together(ctx, 'linked', t, (i) => H.go(i, block));
	// (an edit to one of them goes to the others; each tone's switch its own)
	linkTones(ctx, ats);
	const { tools } = toneTools(ctx, P, t, (id) => picked.flatMap((i) => toneParams(ctx, P, i, id)), (id) => blockFrom(ctx, P, t, id, H, picked),
		picked.length > 1 ? tonesSaid(picked) : undefined);
	const lfo = (k) => {
		const p = `LFO ${k} `, f = (x) => p + NM.lfo[x];
		const form = R('Wave form', f('Wave Form')), trig = R('Key trigger', p + (jv880 ? 'synchro' : 'key trigger')), rate = R('Rate', f('Rate')), offset = R('Offset', f('Offset'));
		const delay = R('Delay time', f('Delay Time')), mode = R('Fade mode', f('Fade Mode')), fade = R('Fade time', f('Fade Time'));
		return [form, trig, rate, ...(jv880 ? [offset, delay, mode, fade] : [R('External sync', p + 'external sync'), mode, delay, fade, offset]),
			sub('Depth'), ...NM.depths.map(([x, , label]) => R(label, x.replace('#', k)))];
	};
	// CONTROL: a controller its source, the patch's hold or peak, then its destinations and depths; the EFX's hold last
	const source = (c) => (jv880 || c === 1 ? h('span', { class: 'fix' }, NM.controls[c - 1]) : select(S, C, `Patch control source ${c}`, { label: '', nowheel: true }));
	const control = [1, 2, 3].flatMap((c) => [sub(''), { label: `Source ${c}`, all: source(c) }, one('Hold or peak', C, `Control ${c} hold/peak`),
		...[1, 2, 3, 4].flatMap((d) => (jv880 ? [R(`Destination ${d}`, `${NM.controls[c - 1]} destination ${d}`), R(`Depth ${d}`, `${NM.controls[c - 1]} sense ${d}`)]
			: [R(`Destination ${d}`, `Controller ${c} destination ${d}`), R(`Depth ${d}`, `Controller ${c} depth ${d}`)]))]);
	const efx = one('EFX hold or peak', C, 'EFX control hold/peak');
	const sec = (id, color, rows, fold = null) => ({ id, title: id, color, rows: rows.filter(Boolean), tools: tools(id), fold });
	const sections = [
		sec('WG', null, [wave, R('Gain', 'Wave gain'), R('FXM', 'FXM switch'), R('FXM color', 'FXM color'), R('FXM depth', 'FXM depth'),
			R('Delay mode', 'Tone delay mode'), R('Delay time', 'Tone delay time'),
			flags('Receives', [['Volume', 'Volume control switch'], ['Volume', 'Volume switch'], ['Bender', 'Bender control switch'], ['Hold-1', 'Hold-1 control switch'], ['Hold-1', 'Hold-1 switch'],
				['Redamp', 'Redamper control switch']]),
			R('Pan received', 'Pan control switch', ['OFF', 'CONT', 'KEY-ON']),
			...(jv880 ? [] : [sub('Key range'), span('Keys', 'Key range')]),
			sub('Velocity range'), span('Velocity', 'Velocity range'), R('Cross fade', 'Velocity cross fade depth'),
			one('Range switch', C, first(ctx, C, 'Velocity range switch', 'Velocity switch'))]),
		sec('PITCH', 'accent', [R('Coarse', 'Coarse tune|Pitch coarse'), R('Fine', 'Fine tune|Pitch fine'), R('Random', 'Random pitch depth'), R('Keyfollow', 'Pitch keyfollow|Pitch key follow'),
			sub('Envelope'), R('Depth', 'P-ENV depth'), R('Velocity sens', 'P-ENV velocity sensitivity|P-ENV velocity level sense'),
			R('T1 velocity sens', 'P-ENV velocity time 1 sensitivity|P-ENV velocity on time sense'), R('T4 velocity sens', 'P-ENV velocity time 4 sensitivity|P-ENV velocity off time sense'),
			R('Time keyfollow', 'P-ENV time keyfollow|P-ENV time key follow'), faders('PITCH')]),
		sec('TVF', 'orange', [R('Filter type', 'Filter type|Filter mode'), R('Cutoff', 'Cutoff frequency'), R('Resonance', 'Resonance'), R('Resonance velocity', 'Resonance velocity sensitivity'),
			R('Resonance mode', 'Resonance mode'), R('Cutoff keyfollow', 'Cutoff keyfollow|Cutoff key follow'),
			sub('Envelope'), R('Depth', 'F-ENV depth|TVF-ENV depth'), R('Velocity sens', 'F-ENV velocity sensitivity|TVF-ENV velocity level sense'),
			R('Velocity curve', 'F-ENV velocity curve|TVF-ENV velocity curve'), R('T1 velocity sens', 'F-ENV velocity time 1 sensitivity|TVF-ENV velocity on time sense'),
			R('T4 velocity sens', 'F-ENV velocity time 4 sensitivity|TVF-ENV velocity off time sense'), R('Time keyfollow', 'F-ENV time keyfollow|TVF-ENV time key follow'), faders('TVF')]),
		sec('TVA', 'green', [R('Level', 'Tone level|Level'), R('Level keyfollow', 'Level key follow'), R('Velocity curve', 'A-ENV velocity curve|TVA-ENV velocity curve'),
			R('Velocity sens', 'A-ENV velocity sensitivity|TVA-ENV velocity level sense'),
			R('Bias level', 'Bias level'), R('Bias point', 'Bias point', 'num'), R('Bias direction', 'Bias direction'),
			R('Pan', 'Tone pan|Pan'), R('Pan keyfollow', 'Pan keyfollow|Panning key follow'), R('Random pan', 'Random pan depth'), R('Alternate pan', 'Alternate pan depth'),
			sub('Envelope'), R('T1 velocity sens', 'A-ENV velocity time 1 sensitivity|TVA-ENV velocity on time sense'),
			R('T4 velocity sens', 'A-ENV velocity time 4 sensitivity|TVA-ENV velocity off time sense'), R('Time keyfollow', 'A-ENV time keyfollow|TVA-ENV time key follow'), faders('TVA')]),
		sec('OUTPUT', null, jv880 ? [R('Level', 'Dry level'), R('Chorus', 'Chorus send level'), R('Reverb', 'Reverb send level'), R('Output', 'Output select')]
			: [R('Output', 'Output assign'), R('Level', 'Output level'), R('Chorus', 'Chorus send level'), R('Reverb', 'Reverb send level')]),
		sec('LFO 1', LFO_COLOR['LFO 1'], lfo(1)), sec('LFO 2', LFO_COLOR['LFO 2'], lfo(2)),
		sec('CONTROL', null, [...control, ...(efx ? [sub(''), efx] : [])], { label: 'Sources', all: [1, 2, 3].map(source) }),
	];

	// the chosen block's pictures: an envelope every tone's on one time scale, the chosen tone's dragged; the tones'
	// ranges (the JV-880's velocity alone); the filter's response; an LFO from key on
	const tag = `Tone ${t + 1}`, go = alone;
	const lg = () => legend(N.map((i) => ({ id: i, name: String(i + 1), color: TONE_COLORS[i] })), t, (i) => !on(i), go);
	const envOf = (id) => palEnvelope(ctx, N.map((i) => ({ id: i, name: String(i + 1), color: TONE_COLORS[i], at: ats[i], ...envNames(ctx, ats[i], id) })), t, id, tag,
		(i) => !on(i), go, null);
	const tones = N.map((i) => ({ label: `TONE ${i + 1}`, color: TONE_COLORS[i], at: ats[i], on: () => on(i), name: () => H.waveName(ctx, ats[i]) || '',
		key: { lower: 'Key range lower', upper: 'Key range upper' }, vel: { lower: 'Velocity range lower', upper: 'Velocity range upper' } }));
	const ranges = () => (jv880 ? { title: 'Velocity', tag, tools: lg(), draw: (w, hh) => velocityRanges(S, ats[t], tones, t, { w, h: hh, pick: go }) }
		: { title: 'Ranges', tag, tools: lg(), draw: (w, hh) => rangesPicture(S, ats[t], tones, t, { w, h: hh, pick: go }) });
	const pictures = () => {
		if (block === 'PITCH' || block === 'TVA')
			return [envOf(block)];
		if (block === 'TVF')
			return [...(H.filterOf(ctx, ats[t], { w: 40, h: 20 }) ? [{ title: 'Frequency response', tag, h: 96, draw: (w, hh) => H.filterOf(ctx, ats[t], { w, h: hh }) }] : []), envOf('TVF')];
		if (/^LFO/.test(block))
			return [{ title: `${block} from key on`, tag, draw: (w, hh) => lfoTimeline(S, ats[t], `${block} `, { w, h: hh, color: LFO_COLOR[block], names: NM.lfo }) }];
		return [ranges()];
	};
	const { open, pick } = sectionsOf(ctx, block, (id) => H.go(t, id));
	return palettePage({ key: `palette:${ctx.machine.id}`, own: { label: 'PATCH', name: S.name(C), go: () => H.goCommon() },
		items: N.map((i) => ({ label: `TONE ${i + 1}`, color: TONE_COLORS[i], on: on(i), sw: toggle(S, ats[i], 'Tone switch', { label: '' }),
			text: live(watchStore(S, ats[i], (q) => !q || /^Wave/.test(q.name)), () => h('span', {}, H.waveName(ctx, ats[i]) || 'no wave')),
			go: () => alone(i), linked: linked(i) })),
		link, cur: t, sections, selected: block, open, pick, pictures, carry: toneCarry(ctx, P, t, block), again: () => ctx.render(false) });
}

// ------------------------------------------------------------------ the patch's own page

// The groups of the patch's own page by how seldom each machine's factory presets change them, the least changed last
const RANKS = {
	jv1080: { voice: 1, tempo: 2, porta: 3, mono: 4, bend: 5 },
	jv2080: { tempo: 1, porta: 2, voice: 3, mono: 4, bend: 5 },
	jv880: { voice: 1, porta: 2, bend: 3, mono: 4 },
};

// The patch's own values: PATCH (its name and output), TUNE and VOICE, then STRUCTURE with PLAY at its right; the
// JV-880's PATCH, VOICE and PLAY, then its four tones as rows.  INIT and COPY FROM… of the whole patch in PATCH's bar.
export function jvPatch(ctx, P, H) {
	const S = ctx.store, C = P.common, jv880 = namesOf(ctx) === JV880;
	const { has, K, T, L, W, V, A, G, lines } = kit(ctx);
	const tools = soundTools(ctx, 'PATCHES');
	const ranks = RANKS[ctx.machine.id] || RANKS.jv1080, rank = (g, k) => g && { ...g, rank: ranks[k] };
	const name = { node: nameField(S, C, 'Name'), cols: 3, h: 50 }, cat = L(C, 'Patch category', 'Category', 186);
	const out = G('Output', K(C, 'Patch level', 'Level'), K(C, 'Patch pan', 'Pan'));
	const tune = G('Tune', K(C, 'Octave shift', 'Octave'), has(C, 'Stretch tune depth') ? W(C, 'Stretch tune depth', 'Stretch', 1) : null);
	const mono = rank(G('Mono', A(C, jv880 ? 'Key assign' : 'Key assign mode', 'Mono / poly'), T(C, 'Solo legato', 'Legato')), 'mono');
	const porta = rank(G('Portamento', T(C, 'Portamento switch', 'Switch'), A(C, 'Portamento mode', 'Mode'), A(C, 'Portamento type', 'Type'),
		A(C, 'Portamento start', 'Start'), (jv880 ? K : V)(C, 'Portamento time', 'Time')), 'porta');
	const bend = rank(G('Bend range', V(C, jv880 ? 'Bend range up' : 'Bender range up', 'Up'), V(C, jv880 ? 'Bend range down' : 'Bender range down', 'Down')), 'bend');
	const voice = rank(G('Voice', A(C, 'Voice priority', 'Priority'), K(C, jv880 ? 'Analog feel' : 'Analog feel depth', 'Analog feel')), 'voice');
	const tempo = rank(G('Tempo', A(C, 'Clock source', 'Clock'), K(C, 'Default tempo', 'Tempo')), 'tempo');
	const vel = G('Velocity', T(C, jv880 ? 'Velocity switch' : 'Velocity range switch', 'Ranges'));
	// (the name with the patch's output, so that the first row's sections are alike in height)
	const patch = { id: 'PATCH', title: 'PATCH', tools, forms: [{ lines: lines([G('Patch', name, cat), out]) }, { lines: lines([G('Patch', name, cat)], [out]) }] };
	if (jv880) {
		const play = { id: 'PLAY', title: 'PLAY', forms: [{ lines: lines([mono, porta, bend]) }, { lines: lines([mono, bend], [porta]) }] };
		const more = { id: 'VOICE', title: 'VOICE', forms: [{ lines: lines([voice, vel]) }] };
		// (beside them, the tones' velocity ranges: a lane a tone, a range opening its tone's WG)
		const lanes = P.tones.map((a, i) => ({ label: `TONE ${i + 1}`, color: TONE_COLORS[i], at: a, on: () => !!S.get(a, 'Tone switch'), name: () => H.waveName(ctx, a) || '',
			vel: { lower: 'Velocity range lower', upper: 'Velocity range upper' } }));
		const tonesSec = { id: 'TONES', title: 'TONES', forms: [{ lines: lines([toneRows(ctx, P, H)]) }],
			picture: { title: 'Velocity ranges', w: 420, h: 130, grow: 1.5, draw: (w, hh) => velocityRanges(S, P.tones[0], lanes, -1, { w, h: hh, pick: (i) => H.go(i, 'WG') }) } };
		return ownPage({ key: `own:${ctx.machine.id}`, shown: `${P.at.base}:${S.name(C)}`, rows: [[patch, more, play], [tonesSec]], narrow: [[patch, more], [play], [tonesSec]],
			again: () => ctx.render(false) });
	}
	const play = { id: 'PLAY', title: 'PLAY', forms: [{ lines: lines([mono, bend], [porta]) }, { lines: lines([mono, porta, bend]) }] };
	const pair = (a) => G(`Tones ${a} and ${a + 1}`, L(C, `Structure type ${a}&${a + 1}`, 'Type', 50), { ...W(C, `Booster level ${a}&${a + 1}`, 'Booster', 4), cols: 3 });
	// (the type over the booster)
	const tall = (a) => { const g = pair(a); return { title: g.title, node: h('div', {}, g.items.map((i) => i.node)), cols: 3, h: 104 }; };
	const master = { id: 'TUNE', title: 'TUNE', forms: [{ lines: lines([tune]) }] };
	const more = { id: 'VOICE', title: 'VOICE', forms: [{ lines: lines([voice, tempo]) }] };
	const structure = { id: 'STRUCTURE', title: 'STRUCTURE', forms: [{ lines: lines([pair(1)], [pair(3)]), side: vel }, { lines: lines([tall(1)], [tall(3)]), side: vel },
		{ lines: lines([pair(1)], [pair(3)], [vel]) }, { lines: lines([pair(1), pair(3), vel]) }],
		picture: { title: 'Tones', ...STRUCT_SIZE, least: STRUCT_LEAST, grow: 1.5, draw: (w, hh) => structurePicture(structureOf(S, P), H, w, hh) } };
	return ownPage({ key: `own:${ctx.machine.id}`, shown: `${P.at.base}:${S.name(C)}`, rows: [[patch, master, more], [structure, play]], narrow: [[patch, master], [structure], [play], [more]],
		again: () => ctx.render(false) });
}

// the patch's structure as tonekit.js's picture reads it: the pairs' types in its common, the tones' switches in theirs
const structureOf = (S, P) => ({ watch: [watchStore(S, P.common, (q) => !q || /^(Structure type|Booster level)/.test(q.name)), ...P.tones.map((a) => watchStore(S, a, (q) => !q || q.name === 'Tone switch'))],
	type: (a) => S.get(P.common, `Structure type ${a}&${a + 1}`) + 1, on: (t) => !!S.get(P.tones[t], 'Tone switch') });

// the JV-880's four tones as rows: a button opening the tone, its switch, its wave, tune, filter, level, pan, dry level
function toneRows(ctx, P, H) {
	const S = ctx.store, cols = '64px 34px 186px repeat(7, 44px)';
	const row = (at, i) => [h('button', { title: `Tone ${i + 1}’s blocks`, onclick: () => H.go(i, 'WG') }, `TONE ${i + 1}`), toggle(S, at, 'Tone switch', { label: '' }), waveBox(ctx, at, ''),
		...['Pitch coarse', 'Pitch fine', 'Cutoff frequency', 'Resonance', 'Level', 'Pan', 'Dry level'].map((x) => num(S, at, x, { label: '', w: 40 }))];
	return { title: 'Tones', cols: 10, h: 24 + 4 * 24, node: h('div', { class: 'assigns wrows', style: { gridTemplateColumns: cols } },
		h('span'), h('span'), ['Wave', 'Coarse', 'Fine', 'Cutoff', 'Res', 'Level', 'Pan', 'Dry'].map((x) => h('label', {}, x)), P.tones.map(row)) };
}

// Row 2 of a patch's tone page: PATCH (its own values), then a chip a tone: its switch, name, wave, range small (its keys;
// the JV-880's velocity)
export function jvToneChips(ctx, P, t, H) {
	const S = ctx.store, jv880 = namesOf(ctx) === JV880;
	const range = (at, i) => (jv880 ? chipRange(S, at, 'Velocity range', () => [S.get(at, 'Velocity range lower') / 128, (S.get(at, 'Velocity range upper') + 1) / 128], TONE_COLORS[i])
		: chipRange(S, at, 'Key range', () => [S.get(at, 'Key range lower') / 128, (S.get(at, 'Key range upper') + 1) / 128], TONE_COLORS[i]));
	return itemChips({ label: 'PATCH', name: S.name(P.common), sel: t == null, go: () => H.goCommon() },
		P.tones.map((at, i) => ({ label: `TONE ${i + 1}`, sel: i === t, on: !!S.get(at, 'Tone switch'), sw: toggle(S, at, 'Tone switch', { label: '' }),
			text: live(watchStore(S, at, (q) => !q || /^(Wave|Tone switch)/.test(q.name)), () => h('span', {}, H.waveName(ctx, at) || 'no wave')),
			range: range(at, i), go: () => H.go(i) })), toneCarry(ctx, P, t));
}

// ------------------------------------------------------------------ a rhythm key

// A rhythm key, one tone: its WG, PITCH, TVF, TVA (with how it takes pan) and OUTPUT; its own values on its own page
// (jvKeyOwn).  R the rhythm set (R.at its area), K the key's leaf
export function jvKey(ctx, R, K, block, H) {
	const S = ctx.store;
	const { K: Kn, W, L, G, grows, lines, text } = kit(ctx, H);
	const { envPicture, envThumb } = envs(ctx, K, 130);
	const watchKey = [watchStore(S, K)];
	const sl = (x) => slider(S, K, x);
	const n = (x) => first(ctx, K, ...x.split('|'));
	const tools = (id) => keyTools(ctx, R, id, (x) => keyFrom(ctx, R, K, x, H), (x) => keyParams(ctx, K, x));
	const filter = H.filterOf(ctx, K, { w: 10 * 68 - 20, h: 70 });
	const blocks = [
		{ id: 'WG', title: 'WG', kind: 'path', watch: watchKey, tag: () => H.waveName(ctx, K) || 'no wave',
			card: { waves: [waveBox(ctx, K, '')], rows: ctx.map.has(K.id, 'Wave gain') ? [['Gain', live(watchStore(S, K), () => h('b', {}, text(K, 'Wave gain')))]] : [] },
			lines: lines([G('Wave', { node: waveBox(ctx, K, 'Wave'), cols: 3, h: 50 }, W(K, 'Wave gain', 'Gain', 4))]),
			tools: tools('WG') },
		{ id: 'PITCH', title: 'PITCH', kind: 'path', color: 'accent', watch: watchKey, tag: () => `note ${S.text(K, n('Source key|Coarse tune'))} · fine ${S.text(K, n('Fine tune|Pitch fine'))}`,
			card: { rows: [['Note', sl(n('Source key|Coarse tune'))], ['Fine', sl(n('Fine tune|Pitch fine'))], ['Env depth', sl('P-ENV depth')]], thumb: envThumb('PITCH') },
			lines: lines([G('Pitch', Kn(K, n('Source key|Coarse tune'), 'Note'), Kn(K, n('Fine tune|Pitch fine'), 'Fine'), Kn(K, 'Random pitch depth', 'Random')),
				G('Envelope', Kn(K, 'P-ENV depth', 'Depth'), Kn(K, n('P-ENV velocity sensitivity|P-ENV velocity level sense'), 'Vel sens'), Kn(K, n('P-ENV velocity time sensitivity|P-ENV velocity time sense'), 'Time vel'))]),
			picture: envPicture('PITCH'), tools: tools('PITCH') },
		{ id: 'TVF', title: 'TVF', kind: 'path', color: 'orange', watch: watchKey, tag: () => `${S.text(K, n('Filter type|Filter mode'))} · cutoff ${S.text(K, n('Cutoff frequency|Cutoff'))}`,
			card: { rows: [['Type', select(S, K, n('Filter type|Filter mode'), { label: '' })], ['Cutoff', sl(n('Cutoff frequency|Cutoff'))], ['Resonance', sl('Resonance')]], thumb: envThumb('TVF') },
			lines: lines([G('Filter', W(K, n('Filter type|Filter mode'), 'Type'), Kn(K, n('Cutoff frequency|Cutoff'), 'Cutoff'), Kn(K, 'Resonance', 'Resonance'), Kn(K, 'Resonance velocity sensitivity', 'Res vel'),
				W(K, 'Resonance mode', 'Res mode')),
			G('Envelope', Kn(K, n('F-ENV depth|TVF-ENV depth'), 'Depth'), Kn(K, n('F-ENV velocity sensitivity|TVF-ENV velocity level sense'), 'Vel sens'),
				Kn(K, n('F-ENV velocity time sensitivity|TVF-ENV velocity time sense'), 'Time vel'))],
			[filter ? { title: null, ...grows(filter, 10, 84) } : null]),
			picture: envPicture('TVF'), tools: tools('TVF') },
		{ id: 'TVA', title: 'TVA', kind: 'path', color: 'green', watch: watchKey, tag: () => `level ${S.text(K, n('Tone level|Level'))} · pan ${S.text(K, n('Tone pan|Pan'))}`,
			card: { rows: [['Level', sl(n('Tone level|Level'))], ['Pan', sl(n('Tone pan|Pan'))], ['Vel sens', sl(n('A-ENV velocity sensitivity|TVA-ENV velocity level sense'))]], thumb: envThumb('TVA') },
			lines: lines([G('Level', Kn(K, n('Tone level|Level'), 'Level'), Kn(K, n('A-ENV velocity sensitivity|TVA-ENV velocity level sense'), 'Vel sens'),
				Kn(K, n('A-ENV velocity time sensitivity|TVA-ENV velocity time sense'), 'Time vel')),
			G('Pan', Kn(K, n('Tone pan|Pan'), 'Pan'), Kn(K, 'Random pan depth', 'Random'), Kn(K, 'Alternate pan depth', 'Alternate'), W(K, 'Pan control switch', 'Received'))]),
			picture: envPicture('TVA'), tools: tools('TVA') },
		output(ctx, K, watchKey, tools('OUTPUT')),
	];
	return tonePage({ key: `key:${ctx.machine.id}`, blocks, selected: block, choose: (id) => H.goKey(id), again: () => ctx.render(false), carry: keyCarry(ctx, R, K) });
}

// The groups of a rhythm key's own page by how seldom each machine's factory presets change them, the least changed last
const KEY_RANKS = {
	jv1080: { env: 1, bend: 2, rx: 3 },
	jv2080: { bend: 1, env: 2, rx: 3 },
	jv880: { bend: 1, env: 2 },
};

// A rhythm key's own values: KEY (the voices it mutes, its envelope's mode, its bend range, what it receives; COPY
// FROM… and INIT of the whole key in its bar).  R the rhythm set, K the key's leaf
export function jvKeyOwn(ctx, R, K, H) {
	const key = noteName(ctx.state.key);
	const { T, L, W, V, G, SW } = kit(ctx);
	const ranks = KEY_RANKS[ctx.machine.id] || KEY_RANKS.jv1080, rank = (g, k) => g && { ...g, rank: ranks[k] };
	const voices = G('Voices', L(K, 'Mute group', 'Mute group', 70));
	const env = rank(G('Envelope', W(K, 'Envelope mode', 'Mode')), 'env');
	const bend = rank(G('Bend', V(K, first(ctx, K, 'Bender range', 'Pitch bend range'), 'Range')), 'bend');
	const rx = rank(G('Receives', SW(T(K, 'Volume control switch', 'Volume'), T(K, 'Hold-1 control switch', 'Hold-1'))), 'rx');
	return fewOwn(ctx, { key: `keyown:${ctx.machine.id}`, shown: `${K.base}`, title: `KEY ${key}`,
		tools: keyTools(ctx, R, null, () => keyFrom(ctx, R, K, null, H), (x) => keyParams(ctx, K, x)),
		own: [[voices, env, bend, rx]], narrow: [[voices, env], [bend, rx]] });
}

// Row 2 of a rhythm key's pages, under its key strip: KEY (its own values; own whether they are shown), then its one
// tone: its switch, its wave
export function jvKeyChips(ctx, R, K, H, own) {
	const S = ctx.store;
	const glance = live(watchStore(S, K, (q) => !q || /^(Mute group|Envelope mode)/.test(q.name)), () => h('span', {}, `mute ${S.text(K, 'Mute group')} · ${S.text(K, 'Envelope mode')}`));
	return itemChips({ label: `KEY ${noteName(ctx.state.key)}`, name: glance, sel: own, go: () => H.goKey('Key') },
		[{ label: 'TONE', sel: !own, on: !!S.get(K, 'Tone switch'), sw: toggle(S, K, 'Tone switch', { label: '' }),
			text: live(watchStore(S, K, (q) => !q || /^(Wave|Tone switch)/.test(q.name)), () => h('span', {}, H.waveName(ctx, K) || 'no wave')),
			go: () => H.goKey(ctx.state.keyBlock || 'WG') }], keyCarry(ctx, R, K));
}

// ------------------------------------------------------------------ copying

// Row 2's chips and the pipeline's cards carried to each other (tonekit.js toneCarry): every block is the tone's own
export const toneCarry = (ctx, P, t, block = null) => carryTones(ctx, t, { block, params: (i, id) => toneParams(ctx, P, i, id), refuse: [],
	wg: namesOf(ctx) === JV880 ? 'the velocity range with them' : 'the key and velocity ranges with them',
	whole: (n) => `Every parameter of the tone (${n}); its switch stays.` });

// A rhythm key's: its chip onto a key of the key strip, the whole key; a block's card onto a key of the strip, that
// block into the key (tonekit.js keyCarry)
const keyCarry = (ctx, R, K) => carryKey(ctx, R, K, { params: (KK, id) => keyParams(ctx, KK, id),
	whole: (n) => `Every parameter of the key (${n}), its switch with them.` });
// the key strip's keys as takers, on a rhythm key's tone pages (keysFrame's strip)
export const jvKeyTakers = (ctx, R, K, at) => keyTakers(keyCarry(ctx, R, K), at);

// COPY FROM… of a tone's block (tonekit.js blockFrom; into the tones chosen together on PALETTE), of a rhythm key's
// (keyFrom)
const blockFrom = (ctx, P, t, id, H, into = null) => fromBlock(ctx, P, t, id, { into, parts: H.parts('PATCHES'), patchIn: H.patchIn,
	leaves: (Q) => [Q.common, ...Q.tones], params: (Q, i, x) => toneParams(ctx, Q, i, x), on: (Q, i) => !!ctx.store.get(Q.tones[i], 'Tone switch'),
	waves: (at) => H.waveName(ctx, at) || 'no wave', glance: (at) => GLANCE[id](ctx, at), thumb: THUMB[id] ? (at) => THUMB[id](ctx, at) : null });
const keyFrom = (ctx, R, K, id, H) => {
	const [lo, hi] = namesOf(ctx).keys;
	return fromKey(ctx, K, null, id, { parts: H.parts('RHYTHM SETS'), rhythmIn: H.rhythmIn, lo, hi,
		names: (Q) => [...(Q.common ? [[Q.common, 12]] : []), ...Array.from({ length: hi - lo + 1 }, (_, i) => [Q.key(lo + i), 5])],
		keyName: (Q, k) => (ctx.store.get(Q.key(k), 'Tone switch') ? H.waveName(ctx, Q.key(k)) : ''),
		params: (KK, x) => keyParams(ctx, KK, x) });
};
