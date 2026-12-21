// A patch's tone on the JV-880, as toneblocks.js assembles it: WG, PITCH, TVF, TVA and OUTPUT (a dry level to MAIN or
// SUB and two sends), then LFO 1, LFO 2 and CONTROL (its three controllers, each the tone's own: modulation,
// aftertouch and expression, four destinations each), every parameter of the tone; the patch's own page, without
// structures, its tones as rows; a rhythm key, one tone of WG, PITCH, TVF, TVA and OUTPUT.  A tone has a velocity range
// and no key range.  This file is the description: the blocks' parameters, their groups and lines, PALETTE's rows.

import { nameField, velocityRanges } from '../../ui.js';
import { TONE_COLORS, said } from '../../tonekit.js';
import { toneBlocks } from '../../toneblocks.js';

const LFO = { 'Wave Form': 'form', Offset: 'offset', 'Delay Time': 'delay', 'Fade Time': 'fade time', 'Fade Mode': 'fade polarity', Rate: 'rate' };
const OUTPUT = { to: 'Output select', level: 'Dry level' };
const CONTROLS = ['Modulation', 'Aftertouch', 'Expression'];

export const jv880Tones = toneBlocks({
	// the envelopes: each block's name lead and its levels (none at 0)
	env: { PITCH: ['P-ENV', 4], TVF: ['TVF-ENV', 4], TVA: ['TVA-ENV', 3] },
	// each block's parameters, a leaf's names (INIT and the copies take them), of a tone and of a rhythm key
	own: {
		WG: /^(Wave |FXM |Tone delay |Velocity range |Volume switch|Hold-1 switch)/,
		PITCH: /^(Pitch coarse|Pitch fine|Random pitch|Pitch key follow|P-ENV )/,
		TVF: /^(Filter mode|Cutoff |Resonance|TVF-ENV )/,
		TVA: /^(Level|Pan|TVA-ENV )/,
		OUTPUT: /^(Dry level|Reverb send|Chorus send|Output select)/,
		'LFO 1': /^LFO 1 /, 'LFO 2': /^LFO 2 /,
		CONTROL: /^(Modulation|Aftertouch|Expression) /,
	},
	keyParams: {
		WG: /^Wave /,
		PITCH: /^(Coarse tune|Pitch fine|Random pitch|P-ENV )/,
		TVF: /^(Filter mode|Cutoff|Resonance|TVF-ENV )/,
		TVA: /^(Level|Pan|TVA-ENV )/,
		OUTPUT: /^(Dry level|Reverb send|Chorus send|Output select)/,
	},
	// a block of a tone in a few words, where the browser shows another sound's
	glance: {
		WG: (ctx, at) => `FXM ${ctx.store.get(at, 'FXM switch') ? said(ctx, at, 'FXM depth') : 'off'}`,
		PITCH: (ctx, at) => `coarse ${said(ctx, at, 'Pitch coarse')} · fine ${said(ctx, at, 'Pitch fine')}`,
		TVF: (ctx, at) => `${said(ctx, at, 'Filter mode')} · cutoff ${said(ctx, at, 'Cutoff frequency')}`,
		TVA: (ctx, at) => `level ${said(ctx, at, 'Level')} · pan ${said(ctx, at, 'Pan')}`,
		OUTPUT: (ctx, at) => `to ${said(ctx, at, OUTPUT.to)}`,
		'LFO 1': (ctx, at) => `${said(ctx, at, `LFO 1 ${LFO['Wave Form']}`)} · rate ${said(ctx, at, 'LFO 1 rate')}`,
		'LFO 2': (ctx, at) => `${said(ctx, at, `LFO 2 ${LFO['Wave Form']}`)} · rate ${said(ctx, at, 'LFO 2 rate')}`,
	},
	// an LFO's names (lead "LFO 1 ") as ui.js's pictures take the XV's, and its depths' (the LFO's number for #)
	lfo: LFO,
	depths: [['LFO # pitch depth', 'PITCH', 'Pitch'], ['LFO # TVF depth', 'TVF', 'TVF'], ['LFO # TVA depth', 'TVA', 'TVA']],
	keys: [36, 96],
	// its three controllers, each a tone's own and its source fixed
	controls: CONTROLS,
	control: { title: (c) => CONTROLS[c - 1], dest: (c, d) => `${CONTROLS[c - 1]} destination ${d}`, depth: (c, d) => `${CONTROLS[c - 1]} sense ${d}` },
	keyRanges: false,

	blocks: (ctx, at, C, { K, T, W, L, G, CV, SW, graph, lines, text, sl, menu, shows, waveBox, ranges, H }) => ({
		WG: { card: [['FXM', shows(at, () => (ctx.store.get(at, 'FXM switch') ? [text(at, 'FXM depth')].filter(Boolean).join(' · ') : 'off'))],
			['Velocity', shows(at, () => `${ctx.store.get(at, 'Velocity range lower')}–${ctx.store.get(at, 'Velocity range upper')}`)]],
		lines: lines([G('Wave', { node: waveBox(at, 'Wave'), cols: 3, h: 50 }),
			G('FXM', T(at, 'FXM switch', 'Switch'), K(at, 'FXM depth', 'Depth')),
			G('Velocity', T(C, 'Velocity switch', 'Ranges'))],
		[ranges(), G('Tone delay', L(at, 'Tone delay mode', 'Mode', 120), K(at, 'Tone delay time', 'Time')),
			G('Receives', SW(T(at, 'Volume switch', 'Volume'), T(at, 'Hold-1 switch', 'Hold-1')))]) },
		PITCH: { card: [['Coarse', sl('Pitch coarse')], ['Fine', sl('Pitch fine')], ['Env depth', sl('P-ENV depth')]],
			lines: lines([G('Pitch', K(at, 'Pitch coarse', 'Coarse'), K(at, 'Pitch fine', 'Fine'), K(at, 'Random pitch depth', 'Random'), K(at, 'Pitch key follow', 'Keyfollow')),
				G('Envelope', K(at, 'P-ENV depth', 'Depth'), K(at, 'P-ENV velocity level sense', 'Vel sens')),
				G('Times', K(at, 'P-ENV velocity on time sense', 'T1 vel'), K(at, 'P-ENV velocity off time sense', 'T4 vel'), K(at, 'P-ENV time key follow', 'Time KF'))]) },
		TVF: { card: [['Type', menu(at, 'Filter mode')], ['Cutoff', sl('Cutoff frequency')], ['Resonance', sl('Resonance')]],
			lines: lines([G('Filter', W(at, 'Filter mode', 'Type'), K(at, 'Cutoff frequency', 'Cutoff'), K(at, 'Resonance', 'Resonance'), W(at, 'Resonance mode', 'Res mode')),
				graph(6, 84, (w) => H.filterOf(ctx, at, { w, h: 70 }), null)],
			[G('Cutoff', K(at, 'Cutoff key follow', 'Keyfollow')),
				G('Envelope', K(at, 'TVF-ENV depth', 'Depth'), CV(at, 'TVF-ENV velocity curve', 'Vel curve'), K(at, 'TVF-ENV velocity level sense', 'Vel sens')),
				G('Times', K(at, 'TVF-ENV velocity on time sense', 'T1 vel'), K(at, 'TVF-ENV velocity off time sense', 'T4 vel'), K(at, 'TVF-ENV time key follow', 'Time KF'))]) },
		TVA: { card: [['Level', sl('Level')], ['Pan', sl('Pan')], ['Vel sens', sl('TVA-ENV velocity level sense')]],
			lines: lines([G('Level', K(at, 'Level', 'Level'), CV(at, 'TVA-ENV velocity curve', 'Vel curve'), K(at, 'TVA-ENV velocity level sense', 'Vel sens'), K(at, 'Level key follow', 'Keyfollow')),
				G('Pan', K(at, 'Pan', 'Pan'), K(at, 'Panning key follow', 'Keyfollow'))],
			[G('Times', K(at, 'TVA-ENV velocity on time sense', 'T1 vel'), K(at, 'TVA-ENV velocity off time sense', 'T4 vel'), K(at, 'TVA-ENV time key follow', 'Time KF'))]) },
	}),
	// OUTPUT of a tone or a rhythm key: where it goes, its dry level and sends
	output: ({ K, L, G, lines, sl, menu }, at) => ({
		card: [['Output', menu(at, OUTPUT.to)], ['Level', sl(OUTPUT.level)], ['Chorus', sl('Chorus send level')], ['Reverb', sl('Reverb send level')]],
		lines: lines([G('Output', L(at, OUTPUT.to, 'To', 116), K(at, OUTPUT.level, 'Level')), G('Sends', K(at, 'Chorus send level', 'Chorus'), K(at, 'Reverb send level', 'Reverb'))]) }),
	lfoLines: ({ K, T, W, L, G, lines }, at, { f, p, depths }) => lines(
		[G('Wave', L(at, f('Wave Form'), 'Form', 116), K(at, f('Rate'), 'Rate'), T(at, p + 'synchro', 'Key trigger')), G('Offset', W(at, f('Offset'), '', 5))],
		[G('Delay', K(at, f('Delay Time'), 'Time')), G('Fade', W(at, f('Fade Mode'), 'Mode'), K(at, f('Fade Time'), 'Time')),
			G('Depth', ...depths.map(([x, label]) => K(at, x, label)))]),
	// CONTROL: a controller a group
	controlLines: ({ lines, ctlGroup }) => lines([ctlGroup(1), ctlGroup(2)], [ctlGroup(3)]),

	// PALETTE's rows in the order the unit's own pages list them
	palette: ({ R, one, sub, flags, span, wave, faders }, ats, C) => ({
		WG: [wave, R('FXM', 'FXM switch'), R('FXM depth', 'FXM depth'),
			R('Delay mode', 'Tone delay mode'), R('Delay time', 'Tone delay time'),
			flags('Receives', [['Volume', 'Volume switch'], ['Hold-1', 'Hold-1 switch']]),
			sub('Velocity range'), span('Velocity', 'Velocity range'),
			one('Range switch', C, 'Velocity switch')],
		PITCH: [R('Coarse', 'Pitch coarse'), R('Fine', 'Pitch fine'), R('Random', 'Random pitch depth'), R('Keyfollow', 'Pitch key follow'),
			sub('Envelope'), R('Depth', 'P-ENV depth'), R('Velocity sens', 'P-ENV velocity level sense'),
			R('T1 velocity sens', 'P-ENV velocity on time sense'), R('T4 velocity sens', 'P-ENV velocity off time sense'),
			R('Time keyfollow', 'P-ENV time key follow'), faders('PITCH')],
		TVF: [R('Filter type', 'Filter mode'), R('Cutoff', 'Cutoff frequency'), R('Resonance', 'Resonance'),
			R('Resonance mode', 'Resonance mode'), R('Cutoff keyfollow', 'Cutoff key follow'),
			sub('Envelope'), R('Depth', 'TVF-ENV depth'), R('Velocity sens', 'TVF-ENV velocity level sense'),
			R('Velocity curve', 'TVF-ENV velocity curve'), R('T1 velocity sens', 'TVF-ENV velocity on time sense'),
			R('T4 velocity sens', 'TVF-ENV velocity off time sense'), R('Time keyfollow', 'TVF-ENV time key follow'), faders('TVF')],
		TVA: [R('Level', 'Level'), R('Level keyfollow', 'Level key follow'), R('Velocity curve', 'TVA-ENV velocity curve'),
			R('Velocity sens', 'TVA-ENV velocity level sense'),
			R('Pan', 'Pan'), R('Pan keyfollow', 'Panning key follow'),
			sub('Envelope'), R('T1 velocity sens', 'TVA-ENV velocity on time sense'),
			R('T4 velocity sens', 'TVA-ENV velocity off time sense'), R('Time keyfollow', 'TVA-ENV time key follow'), faders('TVA')],
		OUTPUT: [R('Level', 'Dry level'), R('Chorus', 'Chorus send level'), R('Reverb', 'Reverb send level'), R('Output', 'Output select')],
	}),
	paletteLfo: ({ R, sub }, f, n, depths) => [R('Wave form', f('Wave Form')), R('Key trigger', `LFO ${n} synchro`), R('Rate', f('Rate')),
		R('Offset', f('Offset')), R('Delay time', f('Delay Time')), R('Fade mode', f('Fade Mode')), R('Fade time', f('Fade Time')),
		sub('Depth'), ...depths.map(([x, label]) => R(label, x))],
	// CONTROL: a controller its source, then its destinations and depths
	paletteControl: ({ sub, source, dests }) => [1, 2, 3].flatMap((c) => [sub(''), { label: `Source ${c}`, all: source(c) }, ...dests(c)]),

	// The patch's own values: PATCH (its name and output), VOICE and PLAY, then its four tones as rows beside their
	// velocity ranges (a lane a tone, a range opening its tone's WG).  INIT and COPY FROM… of the whole patch in PATCH's
	// bar.
	patch: (ctx, P, H, { K, T, L, A, V, G, lines, rank, tools, tonesRows }) => {
		const S = ctx.store, C = P.common;
		const name = { node: nameField(S, C, 'Name'), cols: 3, h: 50 }, cat = L(C, 'Patch category', 'Category', 186);
		const out = G('Output', K(C, 'Patch level', 'Level'), K(C, 'Patch pan', 'Pan'));
		const mono = rank(G('Mono', A(C, 'Key assign', 'Mono / poly'), T(C, 'Solo legato', 'Legato')), 'mono');
		const porta = rank(G('Portamento', T(C, 'Portamento switch', 'Switch'), A(C, 'Portamento mode', 'Mode'), A(C, 'Portamento type', 'Type'),
			K(C, 'Portamento time', 'Time')), 'porta');
		const bend = rank(G('Bend range', V(C, 'Bend range up', 'Up'), V(C, 'Bend range down', 'Down')), 'bend');
		const voice = rank(G('Voice', K(C, 'Analog feel', 'Analog feel')), 'voice');
		const vel = G('Velocity', T(C, 'Velocity switch', 'Ranges'));
		// (the name with the patch's output, so that the first row's sections are alike in height)
		const patch = { id: 'PATCH', title: 'PATCH', tools, forms: [{ lines: lines([G('Patch', name, cat), out]) }, { lines: lines([G('Patch', name, cat)], [out]) }] };
		const play = { id: 'PLAY', title: 'PLAY', forms: [{ lines: lines([mono, porta, bend]) }, { lines: lines([mono, bend], [porta]) }] };
		const more = { id: 'VOICE', title: 'VOICE', forms: [{ lines: lines([voice, vel]) }] };
		const lanes = P.tones.map((a, i) => ({ label: `TONE ${i + 1}`, color: TONE_COLORS[i], at: a, on: () => !!S.get(a, 'Tone switch'), name: () => H.waveName(ctx, a) || '',
			vel: { lower: 'Velocity range lower', upper: 'Velocity range upper' } }));
		const tones = { id: 'TONES', title: 'TONES',
			forms: [{ lines: lines([tonesRows(['Pitch coarse', 'Pitch fine', 'Cutoff frequency', 'Resonance', 'Level', 'Pan', 'Dry level'], ['Coarse', 'Fine', 'Cutoff', 'Res', 'Level', 'Pan', 'Dry'])]) }],
			picture: { title: 'Velocity ranges', w: 420, h: 130, grow: 1.5, draw: (w, hh) => velocityRanges(S, P.tones[0], lanes, -1, { w, h: hh, pick: (i) => H.go(i, 'WG') }) } };
		return { rows: [[patch, more, play], [tones]], narrow: [[patch, more], [play], [tones]] };
	},

	// A rhythm key, one tone: its WG, PITCH, TVF, TVA and OUTPUT
	key: (ctx, at, { K, W, G, graph, lines, sl, menu, waveBox, H }) => {
		const S = ctx.store;
		return {
			WG: { card: [], lines: lines([G('Wave', { node: waveBox(at, 'Wave'), cols: 3, h: 50 })]) },
			PITCH: { tag: () => `note ${S.text(at, 'Coarse tune')} · fine ${S.text(at, 'Pitch fine')}`,
				card: [['Note', sl('Coarse tune')], ['Fine', sl('Pitch fine')], ['Env depth', sl('P-ENV depth')]],
				lines: lines([G('Pitch', K(at, 'Coarse tune', 'Note'), K(at, 'Pitch fine', 'Fine'), K(at, 'Random pitch depth', 'Random')),
					G('Envelope', K(at, 'P-ENV depth', 'Depth'), K(at, 'P-ENV velocity level sense', 'Vel sens'), K(at, 'P-ENV velocity time sense', 'Time vel'))]) },
			TVF: { tag: () => `${S.text(at, 'Filter mode')} · cutoff ${S.text(at, 'Cutoff')}`,
				card: [['Type', menu(at, 'Filter mode')], ['Cutoff', sl('Cutoff')], ['Resonance', sl('Resonance')]],
				lines: lines([G('Filter', W(at, 'Filter mode', 'Type'), K(at, 'Cutoff', 'Cutoff'), K(at, 'Resonance', 'Resonance'), W(at, 'Resonance mode', 'Res mode')),
					G('Envelope', K(at, 'TVF-ENV depth', 'Depth'), K(at, 'TVF-ENV velocity level sense', 'Vel sens'), K(at, 'TVF-ENV velocity time sense', 'Time vel'))],
				[graph(10, 84, (w) => H.filterOf(ctx, at, { w, h: 70 }), null)]) },
			TVA: { tag: () => `level ${S.text(at, 'Level')} · pan ${S.text(at, 'Pan')}`,
				card: [['Level', sl('Level')], ['Pan', sl('Pan')], ['Vel sens', sl('TVA-ENV velocity level sense')]],
				lines: lines([G('Level', K(at, 'Level', 'Level'), K(at, 'TVA-ENV velocity level sense', 'Vel sens'), K(at, 'TVA-ENV velocity time sense', 'Time vel')),
					G('Pan', K(at, 'Pan', 'Pan'))]) },
		};
	},
	// A rhythm key's own values: the voices it mutes, its envelope's mode, its bend range
	keyOwn: (at, { L, W, V, G, rank }) => {
		const voices = G('Voices', L(at, 'Mute group', 'Mute group', 70));
		const env = rank(G('Envelope', W(at, 'Envelope mode', 'Mode')), 'env');
		const bend = rank(G('Bend', V(at, 'Pitch bend range', 'Range')), 'bend');
		return { own: [[voices, env, bend]], narrow: [[voices, env], [bend]] };
	},
	keyTag: { watch: /^(Mute group|Envelope mode)/, text: (S, at) => `mute ${S.text(at, 'Mute group')} · ${S.text(at, 'Envelope mode')}` },
});
