// A patch's tone, PALETTE, row 2's chips, the patch's own page, a rhythm key and its own page, on tonepage.js and
// palette.js, assembled from a machine's tone description: a tone of WG, PITCH, TVF, TVA and OUTPUT, then LFO 1, LFO 2
// and CONTROL (its controllers' destinations and depths, a controller's source fixed or the patch's); a rhythm key one
// tone of WG, PITCH, TVF, TVA and OUTPUT, and LFO 1, LFO 2 and CONTROL where it has them, or waves, each its own WG,
// sharing PITCH, TVF, TVA and OUTPUT (keyWaves; PALETTE then shows a key's waves at once).  No machine's knowledge here:
// what each block holds and where its groups go is the description's; the blocks' cards, tags, pictures, wires, bars
// and copies are made here.
//
// toneBlocks(T) -> { tone, palette, patch, chips, key, keyPalette, keyOwn, keyChips, keyTakers } as soundpages.js takes
// them (a key of waves' with the wave shown, w).  T:
//   env        { PITCH, TVF, TVA: [its parameters' lead, its levels (none at 0)] }; or envelope(id, ctx, at) -> { times,
//              levels, tnames, names } a block's envelope by its own segments (ui.js envelopeSet's), or by what the leaf
//              at has
//   own, keyParams { block: regex }: each block's parameters by name, of a tone and of a rhythm key (INIT and the copies
//              take them)
//   glance     { block: (ctx, at) -> text }: a block in a few words, its card's line and the browser's
//   lfo        an LFO's names (after its lead) as ui.js's pictures take them; lfoLead(n) the lead of LFO n's names (default
//              "LFO 1 "); lfoTiming(S, at, n) its delay and fade where the machine keeps them otherwise (ui.js lfoTimeline's
//              o.timing)
//   depths     [[name ('#' the LFO's number), block, label]...]: an LFO's depths and the blocks they reach
//   controls   the controllers whose source is fixed, by name (the first; any others take the patch's, source(c))
//   control    { title(c), dest(c, d), depth(c, d), source(c), count (default 3), by ('depth': a destination is on
//              where its depth is away from its centre, whatever its source; default where it is not OFF and its
//              source not OFF), widths (assignGroup's sourceW, targetW, rangeW), to [[regex, block]...] (the blocks a
//              destination's text reaches; default a JV's) }: a controller's group, a destination's and depth's
//              parameters, the patch's source parameter.  kind 'matrix': the controllers are the patch's, each its
//              source, destinations and depths (depth(c, d) its sensitivity) in the patch's leaf, a tone only
//              whether it takes each (sw(c, d) its switch there); heads its group's columns' heads, side(k, C) groups
//              beside them; INIT alone in CONTROL's bar, which carries nothing
//   letters    the tones' names, a character each (default '1234': TONE 1, Tone 1)
//   held       where the patch keeps each tone's switch and ranges in one leaf of its own (the common, a tone mix
//              table): { leaf(P), sw(t) its switch, rows(t) its rows there, which WG and the whole tone take with it
//              and an edit to tones chosen together carries, key(t) { lower, upper } its key range, vel(S, at, t) its
//              velocity as the ranges picture takes it, lead(t) its key range's names' lead, watch a regex of the
//              switches' names, said its rows in a few words }; default the tone's own leaf ('Tone switch', 'Key
//              range lower' ...)
//   keyRanges  its tones have key ranges as well as velocity ranges (with held.key(t)'s and vel's fadeLower and
//              fadeUpper, k.ranges() their fades too)
//   wave       a tone's waves where they are not one 'Wave group' and 'Wave number' (H.waveName): { text(ctx, at, H,
//              pre) its waves in a few words (WG's tag, the copies'), boxes(ctx, at, H, pre) WG's card's boxes, name(ctx,
//              at, H, off, pre) the chips' and tiles' words (none: no wave; off the tone switched off), whileOn (a name
//              shown only while the tone is on: the chips watch the switch), watch a regex of the parameters that name
//              it, box(ctx, at, label, x, pre) the box of its wave parameter x }; pre a rhythm key's wave's lead
//   chips(ctx, P, t, H, own)  row 2's chips after the patch's own, own the one of them shown (default none)
//   keys       [lo, hi]: a rhythm set's keys
//   keySwitch  a rhythm key's switch (default 'Tone switch'; null: a key has none, it always sounds)
//   keyName    the characters of a rhythm key's own name, where keys have one (else a key goes by its wave); setName
//              the bytes of a rhythm set's name read (default 12)
//   keyMovers  a rhythm key has LFO 1, LFO 2 and CONTROL as a tone's, its controllers' sources the set's common's
//   paletteRanges  the blocks whose PALETTE shows the tones' ranges (default every one with no picture of its own)
//   blocks(ctx, at, C, k)  -> { WG, PITCH, TVF, TVA: { card (rows), lines } } of a tone; k the kit's makers
//   output(k, at, key) -> { card, lines }: OUTPUT of a tone or (key) a rhythm key; null where it has none
//   lfoLines(k, at, L) -> lines: an LFO's (L { f(name) its parameter by lfo's names, p its lead, n, depths: [[its
//              depth's parameter, label]...] })
//   controlLines(k, at, C) -> lines: CONTROL's (k.ctlGroup(c) a controller's group)
//   palette(k, ats, C) -> { block: rows }: PALETTE's rows in the unit's own pages' order (k as palette.js' rows,
//              lfo(n) and the controllers' rows below; k.wave the tones' waves' row, waveRow(label, x) a row of the
//              wave parameter x's boxes, leaf as a tone's); a block without rows has no section
//   paletteLfo(k, f, n, depths) -> rows; paletteControl(k, C) -> rows (k.source(c), k.dests(c) a controller's; a
//              matrix control's a row a destination, its parameter and sensitivity before the tones' switches)
//   patch(ctx, P, H, k, multi) -> { rows, narrow, key }: the patch's own page's sections (tonepage.js ownPage), multi
//              where the patch's tones play no part (soundpages.js patch.multi); key after the page's own where it is
//              another page
//   key(ctx, K, k) -> { WG, PITCH, TVF, TVA: { tag, card, lines } } of a rhythm key (of a key of waves: WG wave k.w's,
//              its parameters led by k.p; k.velRange() its velocity range and fades as value boxes, k.small the knobs
//              and curves of fit's small form)
//   keyOwn(K, k) -> { own, narrow, more }: a key's own page's lines of groups (more: sections after KEY, where a key has
//              waves); keyTag { watch, text(S, K) } its chip's words
//   keyWaves   a rhythm key of waves, WG each wave's and the other blocks the key's, shared by them: { n, lead(w) a wave's
//              parameters' lead, sw its switch, vel(w) its velocity range's and fades' names, wave its wave parameter,
//              rows [[parameter, head]...] its row's value boxes on the key's own page }; keyPalette(k, K) -> { block:
//              rows } PALETTE's rows of the key's waves (k as palette's, waveRow(label, x) a row of each wave's x,
//              faders(id) the key's envelope)
// k, the makers a description's lines and cards are written with: tonekit.js kit's (K, T, W, L, V, A, G, CV, SW,
// grows, graph, lines, text, has), and sl(name) a slider of the leaf, menu(at, name) a list, shows(at, f) words that follow
// the leaf, waveBox(at, label, x, pre) (T.wave.box's), store, fit { K, CV, box, pic } the knobs, curves and heights of the blocks with an envelope
// (smaller on a rhythm key where the machine's layout.key.density is 'small': its box a control's height, pic a
// graph's); on a tone t its number, leaf the patch's leaf that holds its ranges (held), ranges() its ranges as value
// boxes and ctlGroup(c); on the own pages rank(g, name) (the machine's
// layout.patch.ranks or layout.key.ranks: a group's rank by its name), tools (the sound's INIT and COPY FROM…), column(g,
// h) a group's controls one over another in one box, tonesRows(names, heads) the tones as rows; on PALETTE store, pair
// (palRows' span: at(i) -> [leaf, lower, upper]) and dim(label,
// at(i) -> [leaf, name], off(i), watch(i), kind) a row whose cells dim where off(i) holds, drawn again as the parameter
// watch(i) names changes

import { h, knob, toggle, choice, select, num, waveField, rangesPicture, velocityRanges, lfoTimeline, lfoPlot, live, watchStore, picture, envelopeSet } from './ui.js';
import { slider } from './strips.js';
import { word } from './words.js';
import { noteName } from './map.js';
import { tonePage, ownPage, itemChips, keyTakers } from './tonepage.js';
import { palettePage } from './palette.js';
import { layoutOf } from './machine_kit.js';
import { assignGroup } from './fxpage.js';
import { TONE_COLORS, LFO_COLOR, NUMBERS, keyTools, toneTools, initTool, kit, envKit, envHeld, chipRange, sysControls, soundTools, waveKeyCarry,
	toneCarry as carryTones, keyCarry as carryKey, blockFrom as fromBlock, keyFrom as fromKey, fewOwn, legend, tonesSaid, palRows, palFaders,
	palEnvelope, palCell, together, linkTones, sectionsOf, gridRows } from './tonekit.js';

// the blocks a controller's destination moves (control.to's default)
const DEST_TO = [[/^PCH$/, 'PITCH'], [/^(CUT|RES)$/, 'TVF'], [/^(LEV|PAN)$/, 'TVA'], [/^(MIX|CHO|REV)$/, 'OUTPUT'], [/LFO1/, 'LFO 1'], [/LFO2/, 'LFO 2']];

// a tone's wave as a box that opens the wave browser
const waveBox = (ctx, at, label) => waveField(ctx.store, at, 'Wave group', ctx.map.has(at.id, 'Wave group ID') ? 'Wave group ID' : null, 'Wave number', ctx, { label, box: true });

// the tones as rows of a group: a button opening the tone, its switch, its wave, then a value box a parameter (names,
// headed by heads)
function tonesRows(ctx, P, H, names, heads) {
	const S = ctx.store, cols = `64px 34px 186px repeat(${names.length}, 44px)`;
	const row = (at, i) => [h('button', { title: `Tone ${i + 1}’s blocks`, onclick: () => H.go(i, 'WG') }, `TONE ${i + 1}`), toggle(S, at, 'Tone switch', { label: '' }), waveBox(ctx, at, ''),
		...names.map((x) => num(S, at, x, { label: '', w: 40 }))];
	return gridRows('Tones', names.length + 3, 24 + 4 * 24, cols, ['', '', 'Wave', ...heads], P.tones.map(row));
}

// the knobs and curves of the blocks with an envelope, smaller where a rhythm key's are to be (layout.key.density)
const fitOf = (ctx, H, small) => {
	const k = kit(ctx, H), S = ctx.store;
	if (!small)
		return { K: k.K, CV: k.CV, box: 84, pic: 70 };
	return { K: (a, x, label) => (k.has(a, x) ? { node: knob(S, a, x, { label, size: 13 }), cols: 1, h: 67 } : null),
		CV: (a, x, label) => ({ node: H.curve(ctx, a, x, label, { h: 56 }), cols: 1, h: 67 }), box: 67, pic: 56 };
};
// the makers every description's lines and cards take beside tonekit.js kit's (above); box(ctx, at, label, x, pre) a
// wave's box where the description gives one
const makers = (ctx, at, H, small = false, box = null) => ({ ...kit(ctx, H), H, store: ctx.store, sl: (x) => slider(ctx.store, at, x), menu: (a, x) => select(ctx.store, a, x, { label: '' }),
	shows: (a, f) => live(watchStore(ctx.store, a), () => h('b', {}, f())), waveBox: (a, label, x, pre) => (box ? box(ctx, a, label, x, pre) : waveBox(ctx, a, label)), fit: fitOf(ctx, H, small) });
// a key of waves' picture (toneBlocks' keyPicture): its boxes' and lanes' sizes, its size for n waves
const KG = { lx: 74, bw: 56, bh: 20, lane: 30, pad: 14, bus: 22, gap: 30, ow: 66 };
const keySize = (n) => ({ w: KG.lx + KG.bw + KG.bus + 10 + 3 * (KG.bw + KG.gap) + KG.ow + 2, h: 2 * KG.pad + (n - 1) * KG.lane + KG.bh });
// a layout option of the machine's: its own pages' groups by rank (layout[page].ranks)
const ranksOf = (ctx, page) => layoutOf(ctx.machine, page).ranks || {};

export function toneBlocks(T) {
	const fixed = (c) => c <= T.controls.length;
	const C_N = (T.control.count || 3), CS = Array.from({ length: C_N }, (_, i) => i + 1);
	const byDepth = T.control.by === 'depth';
	const L = T.letters || '1234';
	// a tone's names: its chip's and tile's (TONE 1), in words (Tone 1), alone (1)
	const up = (i) => `TONE ${L[i]}`, name = (i) => `Tone ${L[i]}`;
	const H_ = T.held;
	// where a tone's switch and ranges are: its leaf, its switch's name
	const leafOf = (P, i) => (H_ ? H_.leaf(P) : P.tones[i]);
	const swOf = (i) => (H_ ? H_.sw(i) : 'Tone switch');
	const keyOf = (i) => (H_ ? H_.key(i) : { lower: 'Key range lower', upper: 'Key range upper' });
	const velOf = (S, P, i) => (H_ ? H_.vel(S, H_.leaf(P), i) : { lower: 'Velocity range lower', upper: 'Velocity range upper' });
	const named = !!T.keyName;
	const keySw = T.keySwitch === undefined ? 'Tone switch' : T.keySwitch;
	// an LFO's names' lead; a controller's destination's block
	const lfoLead = T.lfoLead || ((n) => `LFO ${n} `);
	const destTo = T.control.to || DEST_TO, destBlock = (x) => (destTo.find(([re]) => re.test(x)) || [])[1] || null;
	const matrix = T.control.kind === 'matrix';
	// a tone's waves: in a few words, WG's card's boxes, the chips' and tiles' words, a wave parameter's box
	const W_ = T.wave || {};
	const wavesText = (ctx, at, H, pre = '') => (W_.text ? W_.text(ctx, at, H, pre) : H.waveName(ctx, at) || 'no wave');
	const waveBoxes = (ctx, at, H, pre = '') => (W_.boxes ? W_.boxes(ctx, at, H, pre) : [waveBox(ctx, at, '')]);
	const waveWords = (ctx, at, H, off, pre = '') => (W_.name ? W_.name(ctx, at, H, off, pre) : H.waveName(ctx, at));
	const boxOf = W_.box || null;

	// a block's envelope's times and levels on a tone or a rhythm key (at): { times: [T1-T4], levels: [L0-L4, null where
	// it has none] }, or the description's own segments
	function envNames(ctx, at, id) {
		if (T.envelope)
			return T.envelope(id, ctx, at);
		const [k, n] = T.env[id], has = (x) => !!ctx.map.block(at.id).byName[x];
		return { times: [1, 2, 3, 4].map((i) => `${k} time ${i}`), levels: [0, 1, 2, 3, 4].map((i) => (i && i <= n && has(`${k} level ${i}`) ? `${k} level ${i}` : null)) };
	}
	// the envelopes of a tone or a rhythm key (at) on one time scale (tonekit.js envKit), the pictures at least min high
	const envs = (ctx, at, min = 150) => envKit(ctx, [['PITCH', 'accent'], ['TVF', 'orange'], ['TVA', 'green']].map(([id, color]) => ({ id, name: id, color, at, ...envNames(ctx, at, id) })), min);
	const timing = (S, at, n) => (T.lfoTiming ? { timing: T.lfoTiming(S, at, n) } : {});
	const THUMB = {
		PITCH: (ctx, at) => envs(ctx, at).envThumb('PITCH'),
		TVF: (ctx, at) => envs(ctx, at).envThumb('TVF'),
		TVA: (ctx, at) => envs(ctx, at).envThumb('TVA'),
		'LFO 1': (ctx, at) => (w, hh) => lfoPlot(ctx.store, at, lfoLead(1), { w, h: hh, color: LFO_COLOR['LFO 1'], names: T.lfo, ...timing(ctx.store, at, 1) }),
		'LFO 2': (ctx, at) => (w, hh) => lfoPlot(ctx.store, at, lfoLead(2), { w, h: hh, color: LFO_COLOR['LFO 2'], names: T.lfo, ...timing(ctx.store, at, 2) }),
	};
	const GLANCE = { ...T.glance, CONTROL: (ctx, at) => `${controlRows(ctx, at).filter((r) => r.on).length} destinations` };

	// ---------------------------------------------------------------- what a block is, to INIT and to copy

	// A tone's block's parameters as [leaf, parameter] pairs, in the same order from tone to tone and patch to patch:
	// the block's (own), the whole tone's (id null) every parameter but its switch; WG and the whole tone with the rows
	// the patch keeps for the tone (held)
	const toneParams = (ctx, P, t, id) => {
		const own = ctx.map.block(P.tones[t].id).params.filter((q) => !q.absent && (id ? T.own[id].test(q.name) : q.name !== 'Tone switch')).map((q) => [P.tones[t], q]);
		const leaf = H_ && (!id || id === 'WG') ? H_.leaf(P) : null;
		return leaf ? [...own, ...H_.rows(t).map((x) => [leaf, ctx.map.param(leaf.id, x)])] : own;
	};
	// a rhythm key's block's, the whole key's (id null) every parameter
	const keyParams = (ctx, K, id) => ctx.map.block(K.id).params.filter((q) => !q.absent && (!id || T.keyParams[id].test(q.name))).map((q) => [K, q]);

	// a tone's controllers' destinations and depths: { c, d (1-4), dest, depth, on }
	function controlRows(ctx, at) {
		const S = ctx.store, rows = [];
		for (const c of CS)
			for (let d = 1; d <= 4; d++) {
				const dest = T.control.dest(c, d), depth = T.control.depth(c, d);
				if (ctx.map.has(at.id, dest)) {
					const p = byDepth ? S.param(at, depth) : null;
					rows.push({ c, d, dest, depth, on: byDepth ? S.get(at, p) !== (p.fmt.center ?? 0) : S.text(at, dest) !== 'OFF' });
				}
			}
		return rows;
	}

	// ---------------------------------------------------------------- the movers

	// LFO 1, LFO 2 and CONTROL of a tone or a rhythm key (at; C the common whose sources its controllers take): their
	// bars' tools by tools(id) (init(id) INIT alone), K the makers
	function movers(ctx, at, C, watch, tools, K, init) {
		const S = ctx.store, { has, text } = K;
		const lfoTo = (n) => [...new Set(T.depths.filter(([x]) => { const p = S.param(at, x.replace('#', n)); return !p.absent && S.get(at, p) !== (p.fmt.center ?? 0); }).map(([, b]) => b))];
		const sourceOn = (c) => (byDepth || fixed(c) ? true : has(C, T.control.source(c)) && S.get(C, T.control.source(c)) !== 0);
		const ctlTo = () => [...new Set(controlRows(ctx, at).filter((r) => r.on && sourceOn(r.c)).map((r) => destBlock(S.text(at, r.dest))).filter(Boolean))];
		const lfo = (n) => {
			const p = lfoLead(n), id = `LFO ${n}`, color = LFO_COLOR[id], f = (x) => p + T.lfo[x];
			const depth = (x) => x.replace('#', n);
			const moves = () => T.depths.map(([x, , label]) => [label, text(at, depth(x))]).filter(([, v]) => v && !/^[+-]?0$/.test(v)).map(([x, v]) => `${x} ${v}`).join(' · ') || 'nothing';
			return { id, title: id, kind: 'mod', color, wire: color, to: () => lfoTo(n), watch, tag: () => GLANCE[id](ctx, at),
				card: { rows: [['Form', select(S, at, f('Wave Form'), { label: '' })], ['Rate', K.sl(f('Rate'))], ['Moves', live(watchStore(S, at), () => h('b', {}, moves()))]],
					thumb: THUMB[id](ctx, at) },
				lines: T.lfoLines(K, at, { f, p, n, depths: T.depths.map(([x, , label]) => [depth(x), label]) }),
				picture: { title: 'From key on', tall: 380, min: 150, draw: (w, hh) => lfoTimeline(S, at, p, { w, h: hh, color, names: T.lfo, ...timing(S, at, n) }) },
				tools: tools(id) };
		};
		const control = matrix ? matrixControl(ctx, at, C, K, init) : { id: 'CONTROL', title: 'CONTROL', kind: 'mod', wire: 'dim', to: ctlTo, watch: [watchStore(S, at), watchStore(S, C)],
			tag: () => `${controlRows(ctx, at).filter((r) => r.on && sourceOn(r.c)).length} destinations`,
			card: { lines: () => CS.map((c) => {
				const mine = controlRows(ctx, at).filter((r) => r.c === c && r.on);
				const src = fixed(c) ? T.controls[c - 1] : word(text(C, T.control.source(c)));
				return [String(c), !sourceOn(c) || !mine.length ? 'off' : `${src} → ${mine.map((r) => text(at, r.dest)).join(' · ')}`, !sourceOn(c) || !mine.length];
			}) },
			side: sysControls(ctx),
			lines: T.controlLines(K, at, C),
			tools: tools('CONTROL') };
		return [lfo(1), lfo(2), control];
	}
	// CONTROL of a patch's matrix control (control.kind 'matrix'): a controller's source, destinations and
	// sensitivities the patch's (C), whether the tone (at) takes each destination its own
	const mxOn = (S, has, C, c) => has(C, T.control.source(c)) && S.get(C, T.control.source(c)) !== 0;
	const mxRows = (S, has, text, at, C, c) => [1, 2, 3, 4].map((d) => ({ d, dest: text(C, T.control.dest(c, d)), sw: has(at, T.control.sw(c, d)) ? S.get(at, T.control.sw(c, d)) : 0 }));
	function matrixControl(ctx, at, C, K, init) {
		const S = ctx.store, { has, text } = K;
		const on = (c) => mxOn(S, has, C, c), rows = (c) => mxRows(S, has, text, at, C, c);
		const takes = (m) => m.sw && m.dest !== 'OFF';
		return { id: 'CONTROL', title: 'CONTROL', kind: 'mod', wire: 'dim', watch: [watchStore(S, at), watchStore(S, C)],
			to: () => [...new Set(CS.filter(on).flatMap((c) => rows(c).filter(takes).map((m) => destBlock(m.dest)).filter(Boolean)))],
			tag: () => `${CS.filter((c) => on(c) && rows(c).some(takes)).length} of ${C_N} for this tone`,
			card: { lines: () => CS.map((c) => {
				const ms = rows(c).filter((m) => m.dest !== 'OFF'), mine = ms.filter((m) => m.sw);
				const src = text(C, T.control.source(c));
				return [String(c), !on(c) || !ms.length ? 'off' : mine.length ? `${word(src)} → ${mine.map((m) => m.dest).join(' · ')}` : `${word(src)}: not this tone`, !on(c) || !mine.length];
			}) },
			// (beside the controllers the system controls and the description's own)
			side: [sysControls(ctx), ...(T.control.side ? T.control.side(K, C) : [])].filter(Boolean),
			lines: T.controlLines(K, at, C),
			tools: init('CONTROL') };
	}
	// CONTROL: a controller a group, its four destinations and depths as rows; its source fixed or the patch's (a
	// matrix control's: the destinations and sensitivities the patch's, the tone's switch of each beside them)
	const ctlGroupOf = (ctx, at, C) => (c) => {
		const S = ctx.store, { has, text } = kit(ctx);
		if (matrix) {
			const on = mxOn(S, has, C, c);
			return assignGroup(T.control.title(c), [1, 2, 3, 4].map((d) => ({ n: d === 1 ? c : '', off: !on || text(C, T.control.dest(c, d)) === 'OFF',
				source: d === 1 ? select(S, C, T.control.source(c), { label: '' }) : h('span'), target: select(S, C, T.control.dest(c, d), { label: '' }),
				range: [slider(S, C, T.control.depth(c, d)), choice(S, at, T.control.sw(c, d), { label: '', cols: 3 })] })), T.control.heads, T.control.widths);
		}
		const sourceOn = byDepth || fixed(c) ? true : has(C, T.control.source(c)) && S.get(C, T.control.source(c)) !== 0;
		const rs = controlRows(ctx, at).filter((r) => r.c === c);
		const src = fixed(c) ? h('span', {}, T.controls[c - 1]) : select(S, C, T.control.source(c), { label: '' });
		return assignGroup(T.control.title(c), rs.map((r) => ({ n: r.d === 1 ? c : '', off: !sourceOn || !r.on,
			source: r.d === 1 ? src : h('span'), target: select(S, at, r.dest, { label: '' }), range: [slider(S, at, r.depth)] })),
		['Source', 'Moves', 'Depth'], T.control.widths || { sourceW: 116, targetW: 90, rangeW: 124 });
	};

	// ---------------------------------------------------------------- a patch's tone

	function tone(ctx, P, t, block, H) {
		const S = ctx.store, at = P.tones[t], C = P.common;
		const { has } = kit(ctx, H);
		const { envPicture, envThumb } = envs(ctx, at);
		const watchTone = H_ ? [watchStore(S, at), watchStore(S, H_.leaf(P))] : [watchStore(S, at)];

		// the tones' ranges: the key and velocity ranges of each (or the velocity's alone)
		const tones = rangeTones(ctx, P, H);
		const pick = (i) => H.go(i, 'WG');
		const lg = h('div', { class: 'lg' }, tones.map((q, i) => h('span', { class: i === t ? 'on' : q.on() ? null : 'hid', onclick: i === t ? null : () => pick(i) },
			h('i', { style: { background: `var(--${q.color})` } }), q.label)));
		const rangesAt = leafOf(P, t);
		const rangesPic = T.keyRanges ? { title: 'Ranges', min: 200, tall: 520, tools: lg, draw: (w, hh) => rangesPicture(S, rangesAt, tones, t, { w, h: hh, pick }) }
			: { title: 'Velocity: the patch’s four tones', min: 200, tall: 420, tools: lg, draw: (w, hh) => velocityRanges(S, rangesAt, tones, t, { w, h: hh, pick }) };
		// the tone's ranges as value boxes, a row each
		const rows = [...(has(at, 'Key range lower') ? [['Key range', 'Key']] : []), ['Velocity range', 'Velocity']];
		// (with their fades, where the patch keeps them: the key's and the velocity's, a row each)
		const kn = keyOf(t), fades = !!kn.fadeLower;
		const ranges = () => (fades ? { title: 'Ranges', cols: 5, h: 70, node: h('div', { class: 'assigns', style: { gridTemplateColumns: '58px repeat(4, 58px)' } },
			h('span'), ['Lower', 'Upper', 'Fade lower', 'Fade upper'].map((x) => h('label', {}, x)),
			[[kn, 'Key'], [velOf(S, P, t), 'Velocity']].map(([nm, label]) => [h('label', {}, label),
				['lower', 'upper', 'fadeLower', 'fadeUpper'].map((x) => num(S, rangesAt, nm[x], { label: '', w: 58 }))])) }
			: { title: 'Ranges', cols: 3, h: 30 + 24 * rows.length, node: h('div', { class: 'assigns', style: { gridTemplateColumns: '58px repeat(2, 52px)' } },
				h('span'), ['Lower', 'Upper'].map((x) => h('label', {}, x)),
				rows.map(([key, label]) => [h('label', {}, label), ['lower', 'upper'].map((x) => num(S, at, `${key} ${x}`, { label: '', w: 52 }))])) });

		// COPY FROM… and INIT in a block's bar
		const { tools, init } = toneTools(ctx, P, t, (id) => toneParams(ctx, P, t, id), (id) => blockFrom(ctx, P, t, id, H), name(t));
		const K = { ...makers(ctx, at, H, false, boxOf), t, leaf: H_ ? H_.leaf(P) : null, ranges, ctlGroup: ctlGroupOf(ctx, at, C) };
		const B = T.blocks(ctx, at, C, K);
		const out = T.output(K, at, false);
		const blocks = [
			{ id: 'WG', title: 'WG', kind: 'path', watch: watchTone, tag: () => wavesText(ctx, at, H),
				card: { waves: waveBoxes(ctx, at, H), rows: B.WG.card }, lines: B.WG.lines, picture: rangesPic, tools: tools('WG') },
			...[['PITCH', 'accent'], ['TVF', 'orange'], ['TVA', 'green']].map(([id, color]) => ({ id, title: id, kind: 'path', color, watch: watchTone, tag: () => GLANCE[id](ctx, at),
				card: { rows: B[id].card, thumb: envThumb(id) }, lines: B[id].lines, picture: envPicture(id), tools: tools(id) })),
			...(out ? [{ id: 'OUTPUT', title: 'OUTPUT', kind: 'path', watch: watchTone, tag: () => GLANCE.OUTPUT(ctx, at), card: { rows: out.card }, lines: out.lines, tools: tools('OUTPUT') }] : []),
			...movers(ctx, at, C, watchTone, tools, K, init),
		];
		return tonePage({ key: `tone:${ctx.machine.id}`, blocks, selected: block, choose: (id) => H.go(t, id), again: () => ctx.render(false), carry: toneCarry(ctx, P, t, block),
			cols: layoutOf(ctx.machine, 'tone').cols });
	}

	// the tones' ranges as the ranges pictures take them: each tone's key and velocity ranges, where the patch keeps them
	const rangeTones = (ctx, P, H) => P.tones.map((a, i) => ({ label: up(i), color: TONE_COLORS[i], ...(H_ ? { at: H_.leaf(P) } : { at: a }),
		on: () => !!ctx.store.get(leafOf(P, i), swOf(i)), name: () => H.waveName(ctx, a) || '', key: keyOf(i), vel: velOf(ctx.store, P, i) }));

	// ---------------------------------------------------------------- PALETTE

	// PALETTE (palette.js): the patch's four tones at once, a tone a column, the tone page's blocks its sections in the
	// same order, every parameter of them a row in the order the description gives; an envelope's times and levels a
	// row of faders in the order it runs.  The chosen block's picture holds every tone's, the chosen tone's dragged.
	function palette(ctx, P, t, block, H) {
		const S = ctx.store, C = P.common, ats = P.tones, N = [0, 1, 2, 3];
		const on = (i) => !!S.get(leafOf(P, i), swOf(i));
		// (a switch thrown dims or lights its column)
		if (H_)
			S.bind(H_.leaf(P), (q) => { if (q && H_.watch.test(q.name)) ctx.render(false); });
		else
			ats.forEach((a) => S.bind(a, (q) => { if (q && q.name === 'Tone switch') ctx.render(false); }));
		const rows = palRows(ctx, ats);
		const span = (label, key) => rows.span(label, (i) => [ats[i], `${key} lower`, `${key} upper`]);
		// (a row of the tones' waves: of the wave parameter x, where the description's boxes name one)
		const waveRow = (label, x) => ({ label, cells: ats.map((a) => (boxOf ? boxOf(ctx, a, '', x) : waveBox(ctx, a, ''))) });
		const wave = boxOf ? null : waveRow('Wave');
		const faders = (id) => ({ label: 'Envelope', tall: true, cells: ats.map((a, i) => palFaders(ctx, a, envNames(ctx, a, id), id, i === t && id === block)) });
		// (a row whose cells dim where off(i): a value the tone takes no notice of)
		const dim = (label, at, off, watch, kind) => ({ label, cells: N.map((i) => { const [a, x] = at(i);
			return live(watchStore(S, a, (q) => !q || q.name === watch(i)), () => h('div', { class: off(i) ? 'pdim dim' : 'pdim' }, palCell(ctx, a, x, kind))); }) });

		// (COPY FROM… and INIT act on every tone chosen together)
		const { picked, linked, link, alone } = together(ctx, 'linked', t, (i) => H.go(i, block));
		// (an edit to one of them goes to the others, the rows the patch keeps for each tone too)
		linkTones(ctx, ats, ...(H_ ? [[H_.leaf(P), (x) => { for (const i of N) { const k = H_.rows(i).indexOf(x); if (k >= 0) return [i, (j) => H_.rows(j)[k]]; } return null; }]] : []));
		const { tools, init } = toneTools(ctx, P, t, (id) => picked.flatMap((i) => toneParams(ctx, P, i, id)), (id) => blockFrom(ctx, P, t, id, H, picked),
			picked.length > 1 ? tonesSaid(picked, up) : name(t));
		// CONTROL: a controller its source, then its destinations and depths (a matrix control's the patch's, a row each
		// with the tones' switches in their columns)
		const source = (c) => (fixed(c) ? h('span', { class: 'fix' }, T.controls[c - 1]) : select(S, C, T.control.source(c), { label: '', nowheel: true }));
		const dests = (c) => (matrix ? [1, 2, 3, 4].map((d) => ({ lead: [select(S, C, T.control.dest(c, d), { label: '', nowheel: true }), slider(S, C, T.control.depth(c, d), { nowheel: true })],
			cells: ats.map((a) => palCell(ctx, a, T.control.sw(c, d))) }))
			: [1, 2, 3, 4].flatMap((d) => [rows.R(`Destination ${d}`, T.control.dest(c, d)), rows.R(`Depth ${d}`, T.control.depth(c, d))]));
		const K = { ...rows, store: S, span, pair: rows.span, wave, waveRow, faders, source, dests, dim, leaf: H_ ? H_.leaf(P) : null };
		const R = T.palette(K, ats, C);
		const depthsOf = (n) => T.depths.map(([x, , label]) => [x.replace('#', n), label]);
		const sec = (id, color, list, fold = null, tl = tools(id)) => ({ id, title: id, color, rows: list.filter(Boolean), tools: tl, fold });
		const sections = [
			sec('WG', null, R.WG), sec('PITCH', 'accent', R.PITCH), sec('TVF', 'orange', R.TVF), sec('TVA', 'green', R.TVA), ...(R.OUTPUT ? [sec('OUTPUT', null, R.OUTPUT)] : []),
			sec('LFO 1', LFO_COLOR['LFO 1'], T.paletteLfo(K, (x) => lfoLead(1) + T.lfo[x], 1, depthsOf(1))), sec('LFO 2', LFO_COLOR['LFO 2'], T.paletteLfo(K, (x) => lfoLead(2) + T.lfo[x], 2, depthsOf(2))),
			sec('CONTROL', null, T.paletteControl(K, C), { label: 'Sources', all: CS.map(source) }, matrix ? init('CONTROL') : tools('CONTROL')),
		];

		// the chosen block's pictures: an envelope every tone's on one time scale, the chosen tone's dragged; the tones'
		// ranges; the filter's response; an LFO from key on
		const tag = name(t), go = alone;
		const lg = () => legend(N.map((i) => ({ id: i, name: L[i], color: TONE_COLORS[i] })), t, (i) => !on(i), go);
		const envOf = (id) => palEnvelope(ctx, N.map((i) => ({ id: i, name: L[i], color: TONE_COLORS[i], at: ats[i], ...envNames(ctx, ats[i], id) })), t, id, tag,
			(i) => !on(i), go, H_ ? watchStore(S, H_.leaf(P)) : null);
		const tones = rangeTones(ctx, P, H), rangesAt = leafOf(P, t);
		const ranges = () => (T.keyRanges ? { title: 'Ranges', tag, tools: lg(), draw: (w, hh) => rangesPicture(S, rangesAt, tones, t, { w, h: hh, pick: go }) }
			: { title: 'Velocity', tag, tools: lg(), draw: (w, hh) => velocityRanges(S, rangesAt, tones, t, { w, h: hh, pick: go }) });
		const pictures = () => {
			if (block === 'PITCH' || block === 'TVA')
				return [envOf(block)];
			if (block === 'TVF')
				return [...(H.filterOf(ctx, ats[t], { w: 40, h: 20 }) ? [{ title: 'Frequency response', tag, h: 96, draw: (w, hh) => H.filterOf(ctx, ats[t], { w, h: hh }) }] : []), envOf('TVF')];
			if (/^LFO/.test(block))
				return [{ title: `${block} from key on`, tag, draw: (w, hh) => lfoTimeline(S, ats[t], lfoLead(Number(block.slice(-1))), { w, h: hh, color: LFO_COLOR[block], names: T.lfo, ...timing(S, ats[t], Number(block.slice(-1))) }) }];
			return !T.paletteRanges || T.paletteRanges.includes(block) ? [ranges()] : [];
		};
		const { open, pick } = sectionsOf(ctx, block, (id) => H.go(t, id));
		return palettePage({ key: `palette:${ctx.machine.id}`, own: { label: 'PATCH', name: S.name(C), go: () => H.goCommon() },
			items: N.map((i) => ({ label: up(i), color: TONE_COLORS[i], on: on(i), sw: toggle(S, leafOf(P, i), swOf(i), { label: '' }),
				text: live(watchStore(S, ats[i], (q) => !q || (W_.watch || /^Wave/).test(q.name)), () => h('span', {}, waveWords(ctx, ats[i], H, !on(i)) || 'no wave')),
				go: () => alone(i), linked: linked(i) })),
			link, cur: t, sections, selected: block, open, pick, pictures, carry: toneCarry(ctx, P, t, block), again: () => ctx.render(false) });
	}

	// ---------------------------------------------------------------- the patch's own page

	// the patch's own values as the description places them; INIT and COPY FROM… of the whole patch in its first
	// section's bar (k.tools)
	function patch(ctx, P, H, multi = false) {
		const S = ctx.store, ranks = ranksOf(ctx, 'patch');
		const rank = (g, x) => g && { ...g, rank: ranks[x] };
		const column = (g, hh) => ({ title: g.title, node: h('div', {}, g.items.map((i) => i.node)), cols: 3, h: hh });
		const d = T.patch(ctx, P, H, { ...makers(ctx, P.common, H), rank, column, tools: soundTools(ctx, 'PATCHES'), tonesRows: (names, heads) => tonesRows(ctx, P, H, names, heads) }, multi);
		return ownPage({ key: `own:${ctx.machine.id}${d.key ? `:${d.key}` : ''}`, shown: `${P.at.base}:${S.name(P.common)}`, rows: d.rows, narrow: d.narrow, again: () => ctx.render(false) });
	}

	// Row 2 of a patch's tone page: PATCH (its own values) and the description's chips after it (own the one of them
	// shown), then a chip a tone: its switch, name, wave, range small (its keys, else its velocity)
	function chips(ctx, P, t, H, own = 'PATCH') {
		const S = ctx.store;
		const range = (i) => {
			const a = leafOf(P, i);
			if (!T.keyRanges)
				return chipRange(S, a, 'Velocity range', () => [S.get(a, 'Velocity range lower') / 128, (S.get(a, 'Velocity range upper') + 1) / 128], TONE_COLORS[i]);
			const k = keyOf(i);
			return chipRange(S, a, H_ ? H_.lead(i) : 'Key range', () => [S.get(a, k.lower) / 128, (S.get(a, k.upper) + 1) / 128], TONE_COLORS[i]);
		};
		const shown = W_.watch || (H_ ? /^Wave/ : /^(Wave|Tone switch)/), on = (i) => !!S.get(leafOf(P, i), swOf(i));
		// (a name shown only while the tone is on follows its switch too)
		const watch = (at, i) => {
			const w = watchStore(S, at, (q) => !q || shown.test(q.name));
			return W_.whileOn && H_ ? [w, watchStore(S, leafOf(P, i), (q) => !q || q.name === swOf(i))] : w;
		};
		return itemChips([{ label: 'PATCH', name: S.name(P.common), sel: t == null && own === 'PATCH', go: () => H.goCommon() }, ...(T.chips ? T.chips(ctx, P, t, H, own) : [])],
			P.tones.map((at, i) => ({ label: up(i), sel: i === t, on: on(i), sw: toggle(S, leafOf(P, i), swOf(i), { label: '' }),
				text: live(watch(at, i), () => h('span', {}, waveWords(ctx, at, H, !on(i)) || 'no wave')),
				range: range(i), go: () => H.go(i) })), toneCarry(ctx, P, t));
	}

	// ---------------------------------------------------------------- a rhythm key

	// A rhythm key, one tone: its WG, PITCH, TVF, TVA and OUTPUT, LFO 1, LFO 2 and CONTROL where it has them (keyMovers);
	// its own values on its own page (keyOwn).  R the rhythm set (R.at its area), K the key's leaf
	function key(ctx, R, K, block, H) {
		const S = ctx.store, small = layoutOf(ctx.machine, 'key').density === 'small';
		const { envPicture, envThumb } = envs(ctx, K, small ? 120 : 130);
		const watchKey = [watchStore(S, K)];
		const tools = (id) => keyTools(ctx, R, id, (x) => keyFrom(ctx, R, K, x, H), (x) => keyParams(ctx, K, x));
		const KK = { ...makers(ctx, K, H, small), ctlGroup: ctlGroupOf(ctx, K, R.common) };
		const B = T.key(ctx, K, KK), out = T.output(KK, K, true);
		const blocks = [
			{ id: 'WG', title: 'WG', kind: 'path', watch: watchKey, tag: () => H.waveName(ctx, K) || 'no wave',
				card: { waves: [waveBox(ctx, K, '')], rows: B.WG.card }, lines: B.WG.lines, tools: tools('WG') },
			...[['PITCH', 'accent'], ['TVF', 'orange'], ['TVA', 'green']].map(([id, color]) => ({ id, title: id, kind: 'path', color, watch: watchKey, tag: B[id].tag,
				card: { rows: B[id].card, thumb: envThumb(id) }, lines: B[id].lines, picture: envPicture(id), tools: tools(id) })),
			{ id: 'OUTPUT', title: 'OUTPUT', kind: 'path', watch: watchKey, tag: () => GLANCE.OUTPUT(ctx, K), card: { rows: out.card }, lines: out.lines, tools: tools('OUTPUT') },
			...(T.keyMovers ? movers(ctx, K, R.common, watchKey, tools, KK) : []),
		];
		return tonePage({ key: `key:${ctx.machine.id}`, blocks, selected: block, choose: (id) => H.goKey(id), again: () => ctx.render(false), carry: keyCarry(ctx, R, K),
			cols: layoutOf(ctx.machine, 'tone').cols });
	}

	// A rhythm key's own values, as the description places them (KEY; COPY FROM… and INIT of the whole key in its bar).
	// R the rhythm set, K the key's leaf
	function keyOwn(ctx, R, K, H) {
		const ranks = ranksOf(ctx, 'key'), rank = (g, x) => g && { ...g, rank: ranks[x] };
		const d = T.keyOwn(K, { ...makers(ctx, K, H), rank });
		return fewOwn(ctx, { key: `keyown:${ctx.machine.id}`, shown: `${K.base}`, title: `KEY ${noteName(ctx.state.key)}`,
			tools: keyTools(ctx, R, null, () => keyFrom(ctx, R, K, null, H), (x) => keyParams(ctx, K, x)), own: d.own, narrow: d.narrow });
	}

	// Row 2 of a rhythm key's pages, under its key strip: KEY (its own values; own whether they are shown), then its one
	// tone: its switch where it has one, its wave
	function keyChips(ctx, R, K, H, own) {
		const S = ctx.store;
		const glance = live(watchStore(S, K, (q) => !q || T.keyTag.watch.test(q.name)), () => h('span', {}, T.keyTag.text(S, K)));
		const text = live(watchStore(S, K, (q) => !q || (keySw ? /^(Wave|Tone switch)/ : /^Wave/).test(q.name)), () => h('span', {}, H.waveName(ctx, K) || 'no wave'));
		return itemChips({ label: `KEY ${noteName(ctx.state.key)}`, name: glance, sel: own, go: () => H.goKey('Key') },
			[{ label: 'TONE', sel: !own, ...(keySw ? { on: !!S.get(K, keySw), sw: toggle(S, K, keySw, { label: '' }) } : { on: true }), text,
				go: () => H.goKey(ctx.state.keyBlock || 'WG') }], keyCarry(ctx, R, K));
	}

	// ---------------------------------------------------------------- a rhythm key of waves

	// A rhythm key of waves (keyWaves): WG the chosen wave's own, PITCH, TVF, TVA and OUTPUT the key's, shared by its
	// waves; no LFOs or controllers.  Its own page the key's own values beside its waves as rows and a picture of them
	// running into the blocks they share; PALETTE its waves at once.  w the wave shown (0 to n - 1), R the rhythm set, K
	// the key's leaf
	const V_ = T.keyWaves, VN = V_ ? Array.from({ length: V_.n }, (_, i) => i) : [];
	const lead = (i) => V_.lead(i), waveOn = (S, K, i) => !!S.get(K, lead(i) + V_.sw);
	// a wave's parameters (its WG), its switch not
	const waveParams = (ctx, K, i) => ctx.map.block(K.id).params.filter((q) => !q.absent && q.name.startsWith(lead(i)) && q.name !== lead(i) + V_.sw).map((q) => [K, q]);
	// WG's bar: COPY FROM… a wave of another set's key and INIT, into wave w or every wave chosen together (into)
	const waveTools = (ctx, R, K, w, H, into = null) => {
		const ws = into || [w], whose = ws.length > 1 ? tonesSaid(ws, (i) => String(i + 1), 'Waves') : `Wave ${w + 1}`;
		return [{ label: 'COPY FROM…', title: 'A wave of another rhythm set’s key', run: () => keyFrom(ctx, R, K, 'WG', H, w, into) },
			...initTool(ctx, 'RHYTHM SETS', R.at.base, () => ws.flatMap((i) => waveParams(ctx, K, i)), `${whose} as the INIT rhythm set has it`, `${whose} initialised.`)];
	};
	// the key's waves as the velocity picture takes them
	const keyWaves = (ctx, K, H) => VN.map((i) => ({ label: `WAVE ${i + 1}`, color: TONE_COLORS[i], on: () => waveOn(ctx.store, K, i),
		name: () => waveWords(ctx, K, H, false, lead(i)) || '', vel: V_.vel(i) }));

	function keyWave(ctx, R, K, w, block, H) {
		const S = ctx.store, p = lead(w);
		const { envPicture, envThumb } = envs(ctx, K, 130);
		const watchKey = [watchStore(S, K)];
		const tools = (id) => (id !== 'WG' ? keyTools(ctx, R, id, (x) => keyFrom(ctx, R, K, x, H, w), (x) => keyParams(ctx, K, x)) : waveTools(ctx, R, K, w, H));
		// (the wave's velocity range and fades, a value box each)
		const velRange = () => ({ title: 'Velocity range', cols: 3, h: 50, node: h('div', { class: 'assigns', style: { gridTemplateColumns: 'repeat(4, 40px)' } },
			['Lower', 'Upper', 'Fade lo', 'Fade hi'].map((x) => h('label', {}, x)), Object.values(V_.vel(w)).map((x) => num(S, K, x, { label: '', w: 40 }))) });
		const KK = { ...makers(ctx, K, H, false, boxOf), small: fitOf(ctx, H, true), w, p, velRange };
		const B = T.key(ctx, K, KK), out = T.output(KK, K, true);
		const waves = keyWaves(ctx, K, H), shared = 'key’s waves';
		const blocks = [
			{ id: 'WG', title: 'WG', kind: 'path', watch: watchKey, tag: () => wavesText(ctx, K, H, p),
				card: { waves: waveBoxes(ctx, K, H, p), rows: B.WG.card }, lines: B.WG.lines,
				picture: { title: `Velocity: the key’s ${NUMBERS[V_.n]} waves`, min: 200, tall: 420,
					tools: legend(waves.map((q, i) => ({ id: i, name: q.label, color: q.color })), w, (i) => !waves[i].on(), (i) => H.go(i, 'WG')),
					draw: (ww, hh) => velocityRanges(S, K, waves, w, { w: ww, h: hh, pick: (i) => H.go(i, 'WG') }) },
				tools: tools('WG') },
			...[['PITCH', 'accent'], ['TVF', 'orange'], ['TVA', 'green']].map(([id, color]) => ({ id, title: id, kind: 'path', color, shared, watch: watchKey, tag: B[id].tag,
				card: { rows: B[id].card, thumb: envThumb(id) }, lines: B[id].lines, picture: envPicture(id), tools: tools(id) })),
			{ id: 'OUTPUT', title: 'OUTPUT', kind: 'path', shared, watch: watchKey, tag: () => GLANCE.OUTPUT(ctx, K), card: { rows: out.card }, lines: out.lines, tools: tools('OUTPUT') },
		];
		return tonePage({ key: `key:${ctx.machine.id}`, blocks, selected: block, choose: (id) => H.go(w, id), again: () => ctx.render(false), carry: waveCarry(ctx, R, K, w),
			cols: layoutOf(ctx.machine, 'tone').cols });
	}

	// PALETTE on a rhythm key (palette.js): its waves at once, a wave a column, the key's tone page's blocks its sections
	// in the same order.  WG is each wave's; the shared blocks are the key's, a row one control across the columns and
	// an envelope's faders once.  The chosen block's picture: the waves' velocity ranges, or the key's envelope.
	function keyPalette(ctx, R, K, w, block, H) {
		const S = ctx.store, N = VN;
		const on = (i) => waveOn(S, K, i);
		// (a switch thrown dims or lights its column)
		S.bind(K, (q) => { if (q && q.name.endsWith(V_.sw)) ctx.render(false); });
		// a row a wave's, a row the key's (across the columns)
		const rows = palRows(ctx, N.map(() => K));
		const waveRow = (label, x) => ({ label, cells: N.map((i) => boxOf(ctx, K, '', x, lead(i))) });
		const faders = (id) => ({ label: 'Envelope', tall: true, all: palFaders(ctx, K, envNames(ctx, K, id), id, id === block) });
		// (COPY FROM… and INIT of WG act on every wave chosen together; the shared blocks' on the key's)
		const { picked, linked, link, alone } = together(ctx, 'wavesLinked', w, (i) => H.go(i, block));
		const tools = (id) => (id !== 'WG' ? keyTools(ctx, R, id, (x) => keyFrom(ctx, R, K, x, H, w), (x) => keyParams(ctx, K, x)) : waveTools(ctx, R, K, w, H, picked));
		const RS = T.keyPalette({ ...rows, waveRow, faders }, K);
		const sec = (id, color, list) => ({ id, title: id, color, rows: list.filter(Boolean), tools: tools(id) });
		const sections = [sec('WG', null, RS.WG), sec('PITCH', 'accent', RS.PITCH), sec('TVF', 'orange', RS.TVF), sec('TVA', 'green', RS.TVA), sec('OUTPUT', null, RS.OUTPUT)];

		// the chosen block's pictures: the waves' velocity ranges, the chosen one's dragged; a shared block's envelope
		const tag = `Key ${noteName(ctx.state.key)}`;
		const waves = keyWaves(ctx, K, H);
		const ranges = () => ({ title: 'Velocity', tag: `Wave ${w + 1}`, tools: legend(waves.map((q, i) => ({ id: i, name: String(i + 1), color: q.color })), w, (i) => !on(i), alone),
			draw: (ww, hh) => velocityRanges(S, K, waves, w, { w: ww, h: hh, pick: alone }) });
		const envOf = (id, color) => ({ title: `${id} envelope`, tag,
			draw: (ww, hh) => envelopeSet(S, [{ id, name: id, color, at: K, ...envNames(ctx, K, id) }], 0, { w: ww, h: hh, ...envHeld(id) }) });
		const pictures = () => (block === 'PITCH' ? [envOf('PITCH', 'accent')]
			: block === 'TVF' ? [{ title: 'Frequency response', tag, h: 96, draw: (ww, hh) => H.filterOf(ctx, K, { w: ww, h: hh }) }, envOf('TVF', 'orange')]
				: block === 'TVA' ? [envOf('TVA', 'green')] : [ranges()]);
		const { open, pick } = sectionsOf(ctx, block, (id) => H.go(w, id));
		return palettePage({ key: `keypalette:${ctx.machine.id}`, own: { label: `KEY ${noteName(ctx.state.key)}`, name: S.name(K), go: () => H.goKey() },
			items: N.map((i) => ({ label: `WAVE ${i + 1}`, color: TONE_COLORS[i], on: on(i), sw: toggle(S, K, lead(i) + V_.sw, { label: '' }),
				text: live(watchStore(S, K, (q) => !q || q.name.startsWith(lead(i))), () => h('span', {}, waveWords(ctx, K, H, false, lead(i)) || 'off')),
				go: () => alone(i), linked: linked(i) })),
			link, cur: w, sections, selected: block, open, pick, pictures, carry: waveCarry(ctx, R, K, w), again: () => ctx.render(false) });
	}

	// The key's own values (KEY: as the description places them, INIT and COPY FROM… of the whole key in its bar; its
	// other sections after it), then WAVES: its waves as rows beside a picture of them running into the blocks they share
	function waveKeyOwn(ctx, R, K, H) {
		const S = ctx.store, ranks = ranksOf(ctx, 'key'), rank = (g, x) => g && { ...g, rank: ranks[x] };
		const k = { ...makers(ctx, K, H), rank }, { lines } = k;
		const d = T.keyOwn(K, k), more = d.more || [];
		const own = { id: 'KEY', title: `KEY ${noteName(ctx.state.key)}`, tools: keyTools(ctx, R, null, () => keyFrom(ctx, R, K, null, H, null), (x) => keyParams(ctx, K, x)),
			forms: [{ lines: lines(...d.own) }, ...(d.narrow ? [{ lines: lines(...d.narrow) }] : [])] };
		const waves = { id: 'WAVES', title: 'WAVES', forms: [{ lines: lines([waveRows(ctx, K)]) }],
			picture: { title: 'The key', ...keySize(V_.n), grow: 1.5, draw: (w, hh) => keyPicture(S, K, H, w, hh) } };
		return ownPage({ key: `keyown:${ctx.machine.id}`, shown: `${K.base}:${S.name(K)}`, rows: [[own, ...more], [waves]], narrow: [[own], ...more.map((m) => [m]), [waves]],
			again: () => ctx.render(false) });
	}
	// the key's waves as rows: its switch, its wave (the box that opens the wave browser), then a value box a parameter
	// (keyWaves.rows)
	function waveRows(ctx, K) {
		const S = ctx.store, cols = `34px 186px repeat(${V_.rows.length}, 44px)`;
		const row = (i) => [toggle(S, K, lead(i) + V_.sw, { label: '' }), boxOf(ctx, K, '', V_.wave, lead(i)), ...V_.rows.map(([x]) => num(S, K, lead(i) + x, { label: '', w: 40 }))];
		return gridRows('Waves', V_.rows.length + 3, 24 + V_.n * 24, cols, ['', 'Wave', ...V_.rows.map(([, head]) => head)], VN.map(row));
	}
	// The key's waves running into the blocks they share: a lane a wave in its colour, its WG box, the lanes joined into
	// PITCH, TVF, TVA and OUTPUT; a wave switched off dimmed.  At its own size in the middle of w by hh, larger where
	// they have room (to half as large again), smaller where they have not, pad at least on every side.  A WG box opens
	// its wave's WG, a shared block's box that block on the wave last shown; each lights under the pointer.
	function keyPicture(S, K, H, w, hh) {
		const n = V_.n, size = keySize(n), watch = watchStore(S, K, (q) => !q || q.name.endsWith(V_.sw));
		return picture({ w, h: hh, cls: 'struct', title: 'A box opens that block', watch, draw: (g) => {
			const inner = size.w - 2, k = Math.min(1.5, (w - 2 * KG.pad) / inner, (hh - 2 * KG.pad) / ((n - 1) * KG.lane + KG.bh)), f = Math.min(1.25, Math.sqrt(k));
			const [bw, bh, lane] = [KG.bw, KG.bh, KG.lane].map((v) => v * k);
			const ox = Math.round((w - inner * k) / 2), oy = Math.round((hh - (n - 1) * lane - bh) / 2);
			const arrow = (x, y, o) => g.path(`M${x - 6},${y - 3.5} L${x - 6},${y + 3.5} L${x},${y} Z`, { fill: 'dim', stroke: 'none', opacity: o });
			const box = (x, y, ww, label, stroke, o, go) => {
				const b = g.rect(x, y, ww, bh, { rx: 3, fill: 'pane2', stroke, width: 1.4, opacity: o, cursor: 'pointer', role: 'opens' });
				b.on = { click: go };
				g.text(x + ww / 2, y + bh / 2 + 3.5 * f, label, { anchor: 'middle', size: 10 * f, weight: 'bold', fill: 'text', opacity: o, role: 'over' });
			};
			const bx = ox + (KG.lx + KG.bw + KG.bus) * k, my = oy + ((n - 1) / 2) * lane + bh / 2;
			const ys = VN.map((i) => oy + i * lane + bh / 2), lit = VN.map((i) => (waveOn(S, K, i) ? 1 : 0.4));
			for (let i = 0; i < n; i++) {
				g.circle(ox + 4 * k, ys[i], 3.5 * f, { fill: TONE_COLORS[i], opacity: lit[i] });
				g.text(ox + 13 * k, ys[i] + 3.5 * f, `WAVE ${i + 1}`, { size: 10 * f, weight: 'bold', fill: 'text', opacity: lit[i] });
				box(ox + KG.lx * k, ys[i] - bh / 2, bw, 'WG', TONE_COLORS[i], lit[i], () => H.go(i, 'WG'));
				g.line(ox + KG.lx * k + bw, ys[i], bx, ys[i], { stroke: 'dim', width: 1.3, opacity: lit[i] });
			}
			const on = Math.max(...lit);
			g.line(bx, ys[0], bx, ys[n - 1], { stroke: 'dim', width: 1.3, opacity: on });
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
	function waveKeyChips(ctx, R, K, w, H) {
		const S = ctx.store;
		const range = (i) => chipRange(S, K, `${lead(i)}Velocity`, () => [(S.get(K, V_.vel(i).lower) - 1) / 127, S.get(K, V_.vel(i).upper) / 127], TONE_COLORS[i]);
		const name = live(watchStore(S, K, (q) => !q || T.keyTag.watch.test(q.name)), () => h('span', {}, T.keyTag.text(S, K)));
		return itemChips({ label: `KEY ${noteName(ctx.state.key)}`, name, sel: w == null, go: () => H.goKey() },
			VN.map((i) => ({ label: `WAVE ${i + 1}`, sel: i === w, on: waveOn(S, K, i), sw: toggle(S, K, lead(i) + V_.sw, { label: '' }),
				text: live(watchStore(S, K, (q) => !q || q.name.startsWith(lead(i))), () => h('span', {}, waveWords(ctx, K, H, false, lead(i)) || 'off')),
				range: range(i), go: () => H.go(i) })), waveCarry(ctx, R, K, w));
	}

	// ---------------------------------------------------------------- copying

	// Row 2's chips and the pipeline's cards carried to each other (tonekit.js toneCarry): every block is the tone's own
	const toneCarry = (ctx, P, t, block = null) => carryTones(ctx, t, { block, params: (i, id) => toneParams(ctx, P, i, id), refuse: matrix ? ['CONTROL'] : [], ...(H_ ? { name: up } : {}),
		wg: T.keyRanges ? 'the key and velocity ranges with them' : 'the velocity range with them',
		whole: (n) => `Every parameter of the tone${H_ ? ` and ${H_.said}` : ''} (${n}); its switch stays.` });
	// A rhythm key's: its chip onto a key of the key strip, the whole key; a block's card onto a key of the strip, that
	// block into the key (tonekit.js keyCarry)
	const keyCarry = (ctx, R, K) => carryKey(ctx, R, K, { params: (KK, id) => keyParams(ctx, KK, id), lo: T.keys[0], hi: T.keys[1],
		whole: (n) => `Every parameter of the key (${n}), its ${named ? 'name' : 'switch'} with them.` });
	// a key of waves' (tonekit.js waveKeyCarry): the chosen wave w's
	const waveCarry = (ctx, R, K, w) => waveKeyCarry(ctx, R, K, w, { params: (KK, id) => keyParams(ctx, KK, id), waveParams: (KK, i) => waveParams(ctx, KK, i), n: V_.n });

	// COPY FROM… of a tone's block (tonekit.js blockFrom; into the tones chosen together on PALETTE), of a rhythm key's
	// (keyFrom)
	const blockFrom = (ctx, P, t, id, H, into = null) => fromBlock(ctx, P, t, id, { into, parts: H.parts('PATCHES'), patchIn: H.patchIn, ...(H_ ? { name: up } : {}),
		leaves: (Q) => [Q.common, ...(H_ && H_.leaf(Q) !== Q.common ? [H_.leaf(Q)] : []), ...Q.tones], params: (Q, i, x) => toneParams(ctx, Q, i, x),
		on: (Q, i) => !!ctx.store.get(leafOf(Q, i), swOf(i)),
		waves: (at) => wavesText(ctx, at, H), glance: (at) => GLANCE[id](ctx, at), thumb: THUMB[id] ? (at) => THUMB[id](ctx, at) : null });
	// (a key of waves: WG wave w's, into the waves chosen together; its keys go by their names, and by the store's
	// length where the description gives none)
	const keyFrom = (ctx, R, K, id, H, w = null, into = null) => {
		const [lo, hi] = T.keys;
		if (V_)
			return fromKey(ctx, K, w, id, { into, parts: H.parts('RHYTHM SETS'), rhythmIn: H.rhythmIn, lo, hi,
				names: (Q) => [[Q.common, T.setName || 12], ...Array.from({ length: hi - lo + 1 }, (_, i) => [Q.key(lo + i), T.keyName || ctx.store.nameLen || 12])],
				keyName: (Q, n) => ctx.store.name(Q.key(n), T.keyName), waves: true, waveOn: (KK, i) => waveOn(ctx.store, KK, i),
				waveName: (KK, i) => waveWords(ctx, KK, H, false, lead(i)),
				params: (KK, x, i) => (x === 'WG' ? waveParams(ctx, KK, i) : keyParams(ctx, KK, x)) });
		return fromKey(ctx, K, null, id, { parts: H.parts('RHYTHM SETS'), rhythmIn: H.rhythmIn, lo, hi,
			names: (Q) => [...(Q.common ? [[Q.common, T.setName || 12]] : []), ...Array.from({ length: hi - lo + 1 }, (_, i) => [Q.key(lo + i), named ? T.keyName : 5])],
			keyName: named ? (Q, n) => ctx.store.name(Q.key(n), T.keyName) : (Q, n) => (ctx.store.get(Q.key(n), 'Tone switch') ? H.waveName(ctx, Q.key(n)) : ''),
			params: (KK, x) => keyParams(ctx, KK, x) });
	};

	// (a key of waves: its wave w's pages)
	return { tone, palette, patch, chips,
		key: (ctx, R, K, block, H, w) => (V_ ? keyWave(ctx, R, K, w, block, H) : key(ctx, R, K, block, H)),
		keyPalette: V_ ? keyPalette : null,
		keyOwn: (ctx, R, K, H) => (V_ ? waveKeyOwn(ctx, R, K, H) : keyOwn(ctx, R, K, H)),
		keyChips: (ctx, R, K, H, own, w) => (V_ ? waveKeyChips(ctx, R, K, w, H) : keyChips(ctx, R, K, H, own)),
		keyTakers: (ctx, R, K, at, w) => keyTakers(V_ ? waveCarry(ctx, R, K, w) : keyCarry(ctx, R, K), at) };
}
