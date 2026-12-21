// A patch's tone on the JV-1080 and the JV-2080 (one map; the JV-2080's has more at the blocks' ends), as
// toneblocks.js assembles it: WG, PITCH, TVF, TVA and OUTPUT, then LFO 1, LFO 2 and CONTROL (the tone's controllers'
// destinations and depths, the patch's sources and hold settings), every parameter of the tone; the patch's own page
// with its structures; a rhythm key, one tone of WG, PITCH, TVF, TVA and OUTPUT.  This file is the description: the
// blocks' parameters, their groups and lines, PALETTE's rows.

import { nameField, biasPlot, watchStore } from '../../ui.js';
import { noteName } from '../../map.js';
import { structurePicture, STRUCT_SIZE, STRUCT_LEAST, said } from '../../tonekit.js';
import { toneBlocks } from '../../toneblocks.js';

const LFO = { 'Wave Form': 'waveform', Offset: 'level offset', 'Delay Time': 'delay time', 'Fade Time': 'fade time', 'Fade Mode': 'fade mode', Rate: 'rate' };
const OUTPUT = { to: 'Output assign', level: 'Output level' };

// the patch's structure as tonekit.js's picture reads it: the pairs' types in its common, the tones' switches in theirs
const structureOf = (S, P) => ({ watch: [watchStore(S, P.common, (q) => !q || /^(Structure type|Booster level)/.test(q.name)), ...P.tones.map((a) => watchStore(S, a, (q) => !q || q.name === 'Tone switch'))],
	type: (a) => S.get(P.common, `Structure type ${a}&${a + 1}`) + 1, on: (t) => !!S.get(P.tones[t], 'Tone switch') });

export const jvTones = toneBlocks({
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
	keyParams: {
		WG: /^Wave /,
		PITCH: /^(Source key|Fine tune|Random pitch|P-ENV )/,
		TVF: /^(Filter type|Cutoff |Resonance|F-ENV )/,
		TVA: /^(Tone level|A-ENV |Tone pan|Random pan|Alternate pan|Pan control switch)/,
		OUTPUT: /^(Output |Chorus send|Reverb send)/,
	},
	// a block of a tone or a rhythm key in a few words, where the browser shows another sound's
	glance: {
		WG: (ctx, at) => `gain ${said(ctx, at, 'Wave gain') || '—'}${ctx.store.get(at, 'FXM switch') ? ' · FXM' : ''}`,
		PITCH: (ctx, at) => `coarse ${said(ctx, at, 'Coarse tune')} · fine ${said(ctx, at, 'Fine tune')}`,
		TVF: (ctx, at) => `${said(ctx, at, 'Filter type')} · cutoff ${said(ctx, at, 'Cutoff frequency')}`,
		TVA: (ctx, at) => `level ${said(ctx, at, 'Tone level')} · pan ${said(ctx, at, 'Tone pan')}`,
		OUTPUT: (ctx, at) => `to ${said(ctx, at, OUTPUT.to)}`,
		'LFO 1': (ctx, at) => `${said(ctx, at, `LFO 1 ${LFO['Wave Form']}`)} · rate ${said(ctx, at, 'LFO 1 rate')}`,
		'LFO 2': (ctx, at) => `${said(ctx, at, `LFO 2 ${LFO['Wave Form']}`)} · rate ${said(ctx, at, 'LFO 2 rate')}`,
	},
	// an LFO's names (lead "LFO 1 ") as ui.js's pictures take the XV's, and its depths' (the LFO's number for #)
	lfo: LFO,
	depths: [['Pitch LFO # depth', 'PITCH', 'Pitch'], ['Filter LFO # depth', 'TVF', 'TVF'], ['Amplitude LFO # depth', 'TVA', 'TVA'], ['Pan LFO # depth', 'TVA', 'Pan']],
	keys: [35, 98],
	// its controllers' sources: the first fixed, the others the patch's (Patch control source 2, 3)
	controls: ['Modulation'],
	control: { title: (c) => `Controller ${c}`, dest: (c, d) => `Controller ${c} destination ${d}`, depth: (c, d) => `Controller ${c} depth ${d}`, source: (c) => `Patch control source ${c}` },
	keyRanges: true,

	blocks: (ctx, at, C, { K, T, W, L, V, G, CV, SW, graph, lines, text, sl, menu, shows, waveBox, ranges, H }) => ({
		WG: { card: [['Gain', shows(at, () => text(at, 'Wave gain'))],
			['FXM', shows(at, () => (ctx.store.get(at, 'FXM switch') ? [`color ${text(at, 'FXM color')}`, text(at, 'FXM depth')].filter(Boolean).join(' · ') : 'off'))],
			['Keys', shows(at, () => `${noteName(ctx.store.get(at, 'Key range lower'))}–${noteName(ctx.store.get(at, 'Key range upper'))}`)]],
		lines: lines([G('Wave', { node: waveBox(at, 'Wave'), cols: 3, h: 50 }, W(at, 'Wave gain', 'Gain', 4)),
			G('FXM', T(at, 'FXM switch', 'Switch'), W(at, 'FXM color', 'Color', 4), K(at, 'FXM depth', 'Depth')),
			G('Velocity', T(C, 'Velocity range switch', 'Ranges'), K(at, 'Velocity cross fade depth', 'X-fade'))],
		[ranges(), G('Tone delay', L(at, 'Tone delay mode', 'Mode', 120), K(at, 'Tone delay time', 'Time')),
			G('Receives', SW(T(at, 'Bender control switch', 'Bender'), T(at, 'Volume control switch', 'Volume'), T(at, 'Hold-1 control switch', 'Hold-1'),
				T(at, 'Redamper control switch', 'Redamper'))),
			G('Pan received', W(at, 'Pan control switch', ''))]) },
		PITCH: { card: [['Coarse', sl('Coarse tune')], ['Fine', sl('Fine tune')], ['Env depth', sl('P-ENV depth')]],
			lines: lines([G('Pitch', K(at, 'Coarse tune', 'Coarse'), K(at, 'Fine tune', 'Fine'), K(at, 'Random pitch depth', 'Random'), K(at, 'Pitch keyfollow', 'Keyfollow')),
				G('Envelope', K(at, 'P-ENV depth', 'Depth'), K(at, 'P-ENV velocity sensitivity', 'Vel sens')),
				G('Times', K(at, 'P-ENV velocity time 1 sensitivity', 'T1 vel'), K(at, 'P-ENV velocity time 4 sensitivity', 'T4 vel'), K(at, 'P-ENV time keyfollow', 'Time KF'))]) },
		TVF: { card: [['Type', menu(at, 'Filter type')], ['Cutoff', sl('Cutoff frequency')], ['Resonance', sl('Resonance')]],
			lines: lines([G('Filter', W(at, 'Filter type', 'Type'), K(at, 'Cutoff frequency', 'Cutoff'), K(at, 'Resonance', 'Resonance'), K(at, 'Resonance velocity sensitivity', 'Res vel')),
				graph(5, 84, (w) => H.filterOf(ctx, at, { w, h: 70 }), null)],
			[G('Cutoff', K(at, 'Cutoff keyfollow', 'Keyfollow')),
				G('Envelope', K(at, 'F-ENV depth', 'Depth'), CV(at, 'F-ENV velocity curve', 'Vel curve'), K(at, 'F-ENV velocity sensitivity', 'Vel sens')),
				G('Times', K(at, 'F-ENV velocity time 1 sensitivity', 'T1 vel'), K(at, 'F-ENV velocity time 4 sensitivity', 'T4 vel'), K(at, 'F-ENV time keyfollow', 'Time KF'))]) },
		TVA: { card: [['Level', sl('Tone level')], ['Pan', sl('Tone pan')], ['Vel sens', sl('A-ENV velocity sensitivity')]],
			lines: lines([G('Bias', W(at, 'Bias direction', 'Direction'), V(at, 'Bias point', 'Point'), K(at, 'Bias level', 'Level'),
				graph(6, 84, (w) => biasPlot(ctx.store, at, { w, h: 60, names: { level: 'Bias level', position: 'Bias point', direction: 'Bias direction' } })))],
			[G('Level', K(at, 'Tone level', 'Level'), CV(at, 'A-ENV velocity curve', 'Vel curve'), K(at, 'A-ENV velocity sensitivity', 'Vel sens')),
				G('Pan', K(at, 'Tone pan', 'Pan'), K(at, 'Pan keyfollow', 'Keyfollow'), K(at, 'Random pan depth', 'Random'), K(at, 'Alternate pan depth', 'Alternate')),
				G('Times', K(at, 'A-ENV velocity time 1 sensitivity', 'T1 vel'), K(at, 'A-ENV velocity time 4 sensitivity', 'T4 vel'), K(at, 'A-ENV time keyfollow', 'Time KF'))]) },
	}),
	// OUTPUT of a tone or a rhythm key: where it goes, its level and sends
	output: ({ K, L, G, lines, sl, menu }, at) => ({
		card: [['Output', menu(at, OUTPUT.to)], ['Level', sl(OUTPUT.level)], ['Chorus', sl('Chorus send level')], ['Reverb', sl('Reverb send level')]],
		lines: lines([G('Output', L(at, OUTPUT.to, 'To', 116), K(at, OUTPUT.level, 'Level')), G('Sends', K(at, 'Chorus send level', 'Chorus'), K(at, 'Reverb send level', 'Reverb'))]) }),
	lfoLines: ({ K, T, W, L, G, lines }, at, { f, p, depths }) => lines(
		[G('Wave', L(at, f('Wave Form'), 'Form', 116), K(at, f('Rate'), 'Rate'), T(at, p + 'key trigger', 'Key trigger'), W(at, p + 'external sync', 'Sync')), G('Offset', W(at, f('Offset'), '', 5))],
		[G('Delay', K(at, f('Delay Time'), 'Time')), G('Fade', W(at, f('Fade Mode'), 'Mode'), K(at, f('Fade Time'), 'Time')),
			G('Depth', ...depths.map(([x, label]) => K(at, x, label)))]),
	// CONTROL: a controller a group, the patch's hold settings beside the third
	controlLines: ({ W, G, lines, ctlGroup }, at, C) => lines([ctlGroup(1), ctlGroup(2)],
		[ctlGroup(3), G('Hold or peak', W(C, 'Control 1 hold/peak', 'Ctrl 1'), W(C, 'Control 2 hold/peak', 'Ctrl 2'), W(C, 'Control 3 hold/peak', 'Ctrl 3'), W(C, 'EFX control hold/peak', 'EFX'))]),

	// PALETTE's rows in the order the unit's own pages list them (where the JV-1080's and the JV-2080's differ, the
	// XV-5080's)
	palette: ({ R, one, sub, flags, span, wave, faders }, ats, C) => ({
		WG: [wave, R('Gain', 'Wave gain'), R('FXM', 'FXM switch'), R('FXM color', 'FXM color'), R('FXM depth', 'FXM depth'),
			R('Delay mode', 'Tone delay mode'), R('Delay time', 'Tone delay time'),
			flags('Receives', [['Volume', 'Volume control switch'], ['Bender', 'Bender control switch'], ['Hold-1', 'Hold-1 control switch'], ['Redamp', 'Redamper control switch']]),
			R('Pan received', 'Pan control switch', ['OFF', 'CONT', 'KEY-ON']),
			sub('Key range'), span('Keys', 'Key range'),
			sub('Velocity range'), span('Velocity', 'Velocity range'), R('Cross fade', 'Velocity cross fade depth'),
			one('Range switch', C, 'Velocity range switch')],
		PITCH: [R('Coarse', 'Coarse tune'), R('Fine', 'Fine tune'), R('Random', 'Random pitch depth'), R('Keyfollow', 'Pitch keyfollow'),
			sub('Envelope'), R('Depth', 'P-ENV depth'), R('Velocity sens', 'P-ENV velocity sensitivity'),
			R('T1 velocity sens', 'P-ENV velocity time 1 sensitivity'), R('T4 velocity sens', 'P-ENV velocity time 4 sensitivity'),
			R('Time keyfollow', 'P-ENV time keyfollow'), faders('PITCH')],
		TVF: [R('Filter type', 'Filter type'), R('Cutoff', 'Cutoff frequency'), R('Resonance', 'Resonance'), R('Resonance velocity', 'Resonance velocity sensitivity'),
			R('Cutoff keyfollow', 'Cutoff keyfollow'),
			sub('Envelope'), R('Depth', 'F-ENV depth'), R('Velocity sens', 'F-ENV velocity sensitivity'),
			R('Velocity curve', 'F-ENV velocity curve'), R('T1 velocity sens', 'F-ENV velocity time 1 sensitivity'),
			R('T4 velocity sens', 'F-ENV velocity time 4 sensitivity'), R('Time keyfollow', 'F-ENV time keyfollow'), faders('TVF')],
		TVA: [R('Level', 'Tone level'), R('Velocity curve', 'A-ENV velocity curve'), R('Velocity sens', 'A-ENV velocity sensitivity'),
			R('Bias level', 'Bias level'), R('Bias point', 'Bias point', 'num'), R('Bias direction', 'Bias direction'),
			R('Pan', 'Tone pan'), R('Pan keyfollow', 'Pan keyfollow'), R('Random pan', 'Random pan depth'), R('Alternate pan', 'Alternate pan depth'),
			sub('Envelope'), R('T1 velocity sens', 'A-ENV velocity time 1 sensitivity'),
			R('T4 velocity sens', 'A-ENV velocity time 4 sensitivity'), R('Time keyfollow', 'A-ENV time keyfollow'), faders('TVA')],
		OUTPUT: [R('Output', 'Output assign'), R('Level', 'Output level'), R('Chorus', 'Chorus send level'), R('Reverb', 'Reverb send level')],
	}),
	paletteLfo: ({ R, sub }, f, n, depths) => [R('Wave form', f('Wave Form')), R('Key trigger', `LFO ${n} key trigger`), R('Rate', f('Rate')), R('External sync', `LFO ${n} external sync`),
		R('Fade mode', f('Fade Mode')), R('Delay time', f('Delay Time')), R('Fade time', f('Fade Time')), R('Offset', f('Offset')),
		sub('Depth'), ...depths.map(([x, label]) => R(label, x))],
	// CONTROL: a controller its source, the patch's hold or peak, then its destinations and depths; the EFX's hold last
	paletteControl: ({ one, sub, source, dests }, C) => [...[1, 2, 3].flatMap((c) => [sub(''), { label: `Source ${c}`, all: source(c) }, one('Hold or peak', C, `Control ${c} hold/peak`), ...dests(c)]),
		sub(''), one('EFX hold or peak', C, 'EFX control hold/peak')],

	// The patch's own values: PATCH (its name and output), TUNE and VOICE, then STRUCTURE with PLAY at its right.  INIT
	// and COPY FROM… of the whole patch in PATCH's bar.
	patch: (ctx, P, H, { has, K, T, L, W, V, A, G, lines, rank, column, tools }) => {
		const S = ctx.store, C = P.common;
		const name = { node: nameField(S, C, 'Name'), cols: 3, h: 50 }, cat = L(C, 'Patch category', 'Category', 186);
		const out = G('Output', K(C, 'Patch level', 'Level'), K(C, 'Patch pan', 'Pan'));
		const tune = G('Tune', K(C, 'Octave shift', 'Octave'), has(C, 'Stretch tune depth') ? W(C, 'Stretch tune depth', 'Stretch', 1) : null);
		const mono = rank(G('Mono', A(C, 'Key assign mode', 'Mono / poly'), T(C, 'Solo legato', 'Legato')), 'mono');
		const porta = rank(G('Portamento', T(C, 'Portamento switch', 'Switch'), A(C, 'Portamento mode', 'Mode'), A(C, 'Portamento type', 'Type'),
			A(C, 'Portamento start', 'Start'), V(C, 'Portamento time', 'Time')), 'porta');
		const bend = rank(G('Bend range', V(C, 'Bender range up', 'Up'), V(C, 'Bender range down', 'Down')), 'bend');
		const voice = rank(G('Voice', A(C, 'Voice priority', 'Priority'), K(C, 'Analog feel depth', 'Analog feel')), 'voice');
		const tempo = rank(G('Tempo', A(C, 'Clock source', 'Clock'), K(C, 'Default tempo', 'Tempo')), 'tempo');
		const vel = G('Velocity', T(C, 'Velocity range switch', 'Ranges'));
		// (the name with the patch's output, so that the first row's sections are alike in height)
		const patch = { id: 'PATCH', title: 'PATCH', tools, forms: [{ lines: lines([G('Patch', name, cat), out]) }, { lines: lines([G('Patch', name, cat)], [out]) }] };
		const play = { id: 'PLAY', title: 'PLAY', forms: [{ lines: lines([mono, bend], [porta]) }, { lines: lines([mono, porta, bend]) }] };
		const pair = (a) => G(`Tones ${a} and ${a + 1}`, L(C, `Structure type ${a}&${a + 1}`, 'Type', 50), { ...W(C, `Booster level ${a}&${a + 1}`, 'Booster', 4), cols: 3 });
		// (the type over the booster)
		const tall = (a) => column(pair(a), 104);
		const master = { id: 'TUNE', title: 'TUNE', forms: [{ lines: lines([tune]) }] };
		const more = { id: 'VOICE', title: 'VOICE', forms: [{ lines: lines([voice, tempo]) }] };
		const structure = { id: 'STRUCTURE', title: 'STRUCTURE', forms: [{ lines: lines([pair(1)], [pair(3)]), side: vel }, { lines: lines([tall(1)], [tall(3)]), side: vel },
			{ lines: lines([pair(1)], [pair(3)], [vel]) }, { lines: lines([pair(1), pair(3), vel]) }],
			picture: { title: 'Tones', ...STRUCT_SIZE, least: STRUCT_LEAST, grow: 1.5, draw: (w, hh) => structurePicture(structureOf(S, P), H, w, hh) } };
		return { rows: [[patch, master, more], [structure, play]], narrow: [[patch, master], [structure], [play], [more]] };
	},

	// A rhythm key, one tone: its WG, PITCH, TVF, TVA (with how it takes pan) and OUTPUT
	key: (ctx, at, { K, W, G, graph, lines, text, sl, menu, shows, waveBox, H }) => {
		const S = ctx.store;
		return {
			WG: { card: [['Gain', shows(at, () => text(at, 'Wave gain'))]], lines: lines([G('Wave', { node: waveBox(at, 'Wave'), cols: 3, h: 50 }, W(at, 'Wave gain', 'Gain', 4))]) },
			PITCH: { tag: () => `note ${S.text(at, 'Source key')} · fine ${S.text(at, 'Fine tune')}`,
				card: [['Note', sl('Source key')], ['Fine', sl('Fine tune')], ['Env depth', sl('P-ENV depth')]],
				lines: lines([G('Pitch', K(at, 'Source key', 'Note'), K(at, 'Fine tune', 'Fine'), K(at, 'Random pitch depth', 'Random')),
					G('Envelope', K(at, 'P-ENV depth', 'Depth'), K(at, 'P-ENV velocity sensitivity', 'Vel sens'), K(at, 'P-ENV velocity time sensitivity', 'Time vel'))]) },
			TVF: { tag: () => `${S.text(at, 'Filter type')} · cutoff ${S.text(at, 'Cutoff frequency')}`,
				card: [['Type', menu(at, 'Filter type')], ['Cutoff', sl('Cutoff frequency')], ['Resonance', sl('Resonance')]],
				lines: lines([G('Filter', W(at, 'Filter type', 'Type'), K(at, 'Cutoff frequency', 'Cutoff'), K(at, 'Resonance', 'Resonance'), K(at, 'Resonance velocity sensitivity', 'Res vel')),
					G('Envelope', K(at, 'F-ENV depth', 'Depth'), K(at, 'F-ENV velocity sensitivity', 'Vel sens'), K(at, 'F-ENV velocity time sensitivity', 'Time vel'))],
				[graph(10, 84, (w) => H.filterOf(ctx, at, { w, h: 70 }), null)]) },
			TVA: { tag: () => `level ${S.text(at, 'Tone level')} · pan ${S.text(at, 'Tone pan')}`,
				card: [['Level', sl('Tone level')], ['Pan', sl('Tone pan')], ['Vel sens', sl('A-ENV velocity sensitivity')]],
				lines: lines([G('Level', K(at, 'Tone level', 'Level'), K(at, 'A-ENV velocity sensitivity', 'Vel sens'), K(at, 'A-ENV velocity time sensitivity', 'Time vel')),
					G('Pan', K(at, 'Tone pan', 'Pan'), K(at, 'Random pan depth', 'Random'), K(at, 'Alternate pan depth', 'Alternate'), W(at, 'Pan control switch', 'Received'))]) },
		};
	},
	// A rhythm key's own values: the voices it mutes, its envelope's mode, its bend range, what it receives
	keyOwn: (at, { T, L, W, V, G, SW, rank }) => {
		const voices = G('Voices', L(at, 'Mute group', 'Mute group', 70));
		const env = rank(G('Envelope', W(at, 'Envelope mode', 'Mode')), 'env');
		const bend = rank(G('Bend', V(at, 'Bender range', 'Range')), 'bend');
		const rx = rank(G('Receives', SW(T(at, 'Volume control switch', 'Volume'), T(at, 'Hold-1 control switch', 'Hold-1'))), 'rx');
		return { own: [[voices, env, bend, rx]], narrow: [[voices, env], [bend, rx]] };
	},
	keyTag: { watch: /^(Mute group|Envelope mode)/, text: (S, at) => `mute ${S.text(at, 'Mute group')} · ${S.text(at, 'Envelope mode')}` },
});
