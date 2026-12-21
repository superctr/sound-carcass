// The effect types' signal flow, drawn small beside their parameters: our own drawings, described here as a few
// segments between an L and an R line, left to right.  The descriptions follow the owner's manual's figures
// (manuals/XV-5080_OM.pdf, chapter 2), with blocks named short.
//
//   dual(chain)            each channel through the chain (or dual([L chain], [R chain]) two chains)
//   sum(chain, out, post)  L and R summed through the chain, then out to both: 'pan' (a pan a side), 'fork' (the
//                          same to both) or 'stereo' (the chain's own stereo out); post: a chain on each side after
//   wet(chain, post)       the dry signal kept on L and R (Balance D), the chain fed from their sum and mixed back on
//                          each side (Balance W); post: a chain on each side after
//
//   cross()                each line panned, the two summed across (a parallel pair's outputs)
//   xfb(loop, pre)         each line through pre, then the loop's blocks with the dry signal around them and a D/W
//                          balance, each line's loop fed back into the other line's
//   xmix(chain)            each line through the chain with the dry signal around it and a D/W balance, each line's
//                          wet signal mixed into the other line's too
//
// In a chain, a string is a block; fb(block, label) feeds the block's output back to its input (fb([blocks]) a chain's,
// a delay and its damping); mix(chain) keeps the dry signal around the chain with a level on the chain's (Mix);
// bal(chain) with a D/W balance; split(chain, label) parts the line in two bands by a filter (label), the high through
// the chain and the low around it.
//
// A description may come as data (an effect table's `flow`): the same segments as these helpers make them.

import { picture } from './ui.js';

const fb = (b, label = 'Fbk') => ({ fb: b, label });
const mix = (...c) => ({ around: c, knob: 'Mix' });
const bal = (...c) => ({ around: c, knob: 'D/W' });
const dual = (...c) => ({ dual: Array.isArray(c[0]) ? c : [c, c] });
const sum = (chain, out = 'pan', post = null) => ({ sum: chain, out, post });
const wet = (chain, post = null) => ({ wet: chain, post });
const cross = () => ({ cross: true });

const odx = (fx) => [sum(['OD'], 'fork'), wet([fx])];
const dsx = (fx) => [sum(['Dist'], 'fork'), wet([fx])];
const enx = (fx) => [dual(mix('Enh')), wet([fx])];

export const MFX = {
	0: [dual()],
	1: [dual('EQ4')],
	2: [sum(['OD', 'Amp', 'EQ2'])],
	3: [sum(['Dist', 'Amp', 'EQ2'])],
	4: [sum([mix(fb('Phs', 'Res'))])],
	5: [sum(['Spct'])],
	6: [dual(mix('Enh'), 'EQ2')],
	7: [sum(['Wah'], 'fork')],
	8: [sum(['Rot'], 'stereo')],
	9: [sum(['Cmp', 'EQ2'])],
	10: [sum(['Lim', 'EQ2'])],
	11: [wet(['Hexa'])],
	12: [wet(['TrCho'])],
	13: [dual(bal('SpcD'), 'EQ2')],
	14: [dual(bal('Cho'), 'EQ2')],
	15: [dual(bal(fb('Flg')), 'EQ2')],
	16: [dual(bal(fb('StFlg')), 'EQ2')],
	17: [dual(bal(fb('Dly')), 'EQ2')],
	18: [dual(bal(fb('Dly'), 'Mod'), 'EQ2')],
	19: [wet([fb('Tap3')], ['EQ2'])],
	20: [wet([fb('Tap4')])],
	21: [wet([fb('TCDly')], ['EQ2'])],
	22: [wet(['PS×2'])],
	23: [wet([fb('PS')], ['EQ2'])],
	24: [wet(['Rev'], ['EQ2'])],
	25: [wet(['GRev'], ['EQ2'])],
	26: odx('Cho'), 27: odx(fb('Flg')), 28: odx(fb('Dly')),
	29: dsx('Cho'), 30: dsx(fb('Flg')), 31: dsx(fb('Dly')),
	32: enx('Cho'), 33: enx(fb('Flg')), 34: enx(fb('Dly')),
	35: [wet(['Cho']), wet([fb('Dly')])],
	36: [wet([fb('Flg')]), wet([fb('Dly')])],
	37: [wet(['Cho']), wet([fb('Flg')])],
	38: [dual([bal('Cho')], [bal(fb('Dly'))])],
	39: [dual([bal(fb('Flg'))], [bal(fb('Dly'))])],
	40: [dual([bal('Cho')], [bal(fb('Flg'))])],
	41: [dual(mix(fb('Phs', 'Res')), 'EQ2')],
	42: [dual(bal(fb('Flg')), 'EQ2')],
	43: [sum(['OD', 'Fmt', 'EQ2'])],
	44: [dual('RM', 'EQ2')],
	45: [wet([fb('Tap4')], ['EQ2'])],
	46: [wet([fb('RvDly'), 'Dly'], ['EQ2'])],
	47: [wet([fb('Shfl')], ['EQ2'])],
	48: [wet([fb('3DDly')], ['EQ2'])],
	49: [wet([fb('PS×3')])],
	50: [sum(['LoFi', 'EQ2'])],
	51: [sum([bal('LoFi', 'Nz'), 'EQ2'])],
	52: [dual('Spk')],
	53: [sum(['OD', 'Amp', 'EQ2'])],
	54: [sum(['Dist', 'Amp', 'EQ2'])],
	55: [dual('Cmp', 'EQ2')],
	56: [dual('Lim', 'EQ2')],
	57: [dual('Gate')],
	58: [dual('Slc')],
	59: [dual('Iso', 'LoBst')],
	60: [wet(['3DCho'], ['EQ2'])],
	61: [wet(['3DFlg'], ['EQ2'])],
	62: [dual('Trem', 'EQ2')],
	63: [dual('APan', 'EQ2')],
	64: [dual(mix(fb('Phs', 'Res')), 'EQ2')],
	65: [dual('Wah', 'EQ2')],
	66: [dual('OD', 'Fmt', 'EQ2')],
	67: [wet([fb('Tap4')], ['EQ2'])],
	68: [wet([fb('RvDly'), 'Dly'], ['EQ2'])],
	69: [wet([fb('Shfl')], ['EQ2'])],
	70: [wet([fb('3DDly')], ['EQ2'])],
	71: [sum(['Rot'], 'stereo', ['EQ2'])],
	72: [sum(['OD/Ds', 'Amp', 'EQ3', 'Rot', 'Pan'], 'stereo')],
	73: [dual('RM', 'EQ3'), wet([fb('PS')]), wet([fb('Phs', 'Res')]), wet([fb('Dly')])],
	74: [dual(mix('Enh')), wet([fb('Phs', 'Res')]), dual(bal(fb('C/F')), 'T/P')],
	75: [sum(['Dist', 'Phs', 'Spct', 'Enh'], 'fork')],
	76: [dual('LoFi', 'EQ2')],
	77: [dual(bal('LoFi', 'Nz'), 'EQ2')],
	78: [sum(['PreAmp', 'Spk'])],
	79: [dual('OD', 'Amp', 'EQ2')],
	80: [dual('Dist', 'Amp', 'EQ2')],
	81: [sum(['Cmp', 'OD/Ds', 'Amp', 'Dly', 'C/F', 'Pan'], 'stereo')],
	82: [sum(['Cmp', 'OD/Ds', 'Amp', 'EQ3', 'C/F'], 'stereo')],
	83: [sum(['OD/Ds', 'Wah', 'Amp', 'Dly', 'C/F', 'Pan'], 'stereo')],
	84: [sum(['Cmp', 'EQ3', 'Dly', 'C/F', 'Pan'], 'stereo')],
	85: [sum(['Wah', 'EQ3', 'Dly', 'C/F', 'Pan'], 'stereo')],
	86: [sum(['Cmp', 'OD/Ds', 'Amp', 'EQ3', 'C/F'], 'stereo')],
	87: [dual('Iso', 'Fltr', 'LoBst')],
	88: [dual('Spct')],
	89: [sum(['3DAuto'], 'stereo')],
	90: [sum(['3DMan'], 'stereo')],
};
export const CHORUS = { 1: [sum(['Cho'], 'stereo')], 2: [sum([fb('Dly')], 'stereo')] };
export const REVERB = { 1: [sum(['Rev'], 'stereo')], 2: [sum(['Room'], 'stereo')], 3: [sum(['Hall'], 'stereo')], 4: [sum(['Plate'], 'stereo')] };

// The Sound Canvases' insertion effects (maps/sc_efx.json's types), after the SC-8850 owner's manual's figures
// (manuals/SC-8850_OM.pdf, chapter 9): only the feedback they draw
const DLY = fb(['Dly', 'HF']);
const sx = (pre, fx) => [sum([pre], 'fork'), wet([fx], ['EQ'])];
const ehx = (fx) => [dual('Enh'), wet([fx], ['EQ'])];
const par = (a, b) => [dual(a, b), cross()];
export const SC_EFX = {
	0: [dual()],
	1: [dual('EQ')],
	2: [sum(['Spectrum'])],
	3: [dual(mix('Enh'), 'EQ')],
	4: [sum(['Humanizer', 'EQ'])],
	5: [sum(['OD', 'Amp', 'EQ'])],
	6: [sum(['Dist', 'Amp', 'EQ'])],
	7: [dual('Phaser', 'EQ')],
	8: [sum(['Wah', 'EQ'])],
	9: [sum(['Rotary'], 'stereo'), dual('EQ')],
	10: [dual(bal('Flanger'), 'EQ')],
	11: [dual(bal('StepFl'), 'EQ')],
	12: [dual('Tremolo', 'EQ')],
	13: [dual('AutoPan', 'EQ')],
	14: [sum(['Comp', 'EQ'])],
	15: [sum(['Limiter', 'EQ'])],
	16: [wet(['HexaCho'], ['EQ'])],
	17: [wet(['TremCho'], ['EQ'])],
	18: [dual(bal('Chorus'), 'EQ')],
	19: [wet(['Space D'], ['EQ'])],
	20: [wet(['3D Cho'], ['EQ'])],
	21: [dual(bal(DLY), 'EQ')],
	22: [dual(bal(fb(['ModDly', 'HF'])), 'EQ')],
	23: [wet([fb(['3 Tap', 'HF'])])],
	24: [wet([fb(['4 Tap', 'HF'])])],
	25: [wet([DLY, 'Pan'], ['EQ'])],
	26: [wet(['Reverb'], ['EQ'])],
	27: [wet(['GateRev'], ['EQ'])],
	28: [wet([fb(['3D Dly', 'HF'])], ['EQ'])],
	29: [wet(['Pitch×2'], ['EQ'])],
	30: [wet([fb('Pitch'), 'Pan'], ['EQ'])],
	31: [sum(['3D Auto'], 'stereo')],
	32: [sum(['3D Locate'], 'stereo')],
	33: [sum(['Lo-Fi', 'EQ'])],
	34: [dual(bal('Lo-Fi', 'Noise'), 'EQ')],
	35: sx('OD', 'Chorus'), 36: sx('OD', 'Flanger'), 37: sx('OD', 'Delay'),
	38: sx('Dist', 'Chorus'), 39: sx('Dist', 'Flanger'), 40: sx('Dist', 'Delay'),
	41: ehx('Chorus'), 42: ehx('Flanger'), 43: ehx('Delay'),
	44: [wet(['Chorus']), wet(['Delay'], ['EQ'])],
	45: [wet(['Flanger']), wet(['Delay'], ['EQ'])],
	46: [wet(['Chorus']), wet(['Flanger'], ['EQ'])],
	47: [sum(['OD', 'EQ', 'Rotary'], 'stereo')],
	48: [sum(['Cmp', 'OD', 'CF', 'Delay'], 'stereo')],
	49: [sum(['Cmp', 'OD', 'EQ', 'CF'], 'stereo')],
	50: [sum(['Wah', 'OD', 'CF', 'Delay'], 'stereo')],
	51: [sum(['Cmp', 'EQ', 'CF', 'Delay'], 'stereo')],
	52: [sum(['AW', 'EQ', 'CF', 'Delay'], 'stereo')],
	53: [sum(['Cmp', 'OD', 'EQ', 'CF'], 'stereo')],
	54: [dual('EH'), wet(['PH']), wet(['CF']), dual('TP')],
	55: [dual('RM', 'EQ'), wet(['PS']), wet(['PH']), wet(['Dly'])],
	56: par([bal('Chorus')], [bal('Delay')]),
	57: par([bal('Flanger')], [bal('Delay')]),
	58: par([bal('Chorus')], [bal('Flanger')]),
	59: par(['OD 1'], ['OD 2']),
	60: par(['OD'], ['Rotary']),
	61: par(['OD'], ['Phaser']),
	62: par(['OD'], ['AutoWah']),
	63: par(['Phaser'], ['Rotary']),
	64: par(['Phaser'], ['AutoWah']),
};
export const scDiagram = (n) => (SC_EFX[n] ? draw(SC_EFX[n]) : null);

// a flow given as data (an effect table's), drawn; none where it has no segments
export const flowDiagram = (segments) => (segments && segments.length ? draw(segments) : null);

// the diagram of a type, MFX's as this file numbers them
export function diagramFor(kind, type) {
	if (kind === 'mfx')
		return MFX[type] ? draw(MFX[type]) : null;
	const d = (kind === 'chorus' ? CHORUS : REVERB)[type];
	return d ? draw(d) : null;
}

// ---------------------------------------------------------------- drawing

const BH = 13, GAP = 7, YL = 16, YR = 80, YM = 48, H = 96;
const bw = (label) => Math.max(22, label.length * 6 + 8);

// a chain's width
function chainW(chain) {
	return chain.reduce((w, e) => w + elemW(e) + GAP, 0);
}
function elemW(e) {
	if (typeof e === 'string')
		return bw(e);
	if (e.fb)
		return fbW(e.fb) + 8;
	if (e.around)
		return chainW(e.around) + 18;
	if (e.split)
		return bw(e.label) + chainW(e.split) + 16;
	return 0;
}
// the width of a line's dry tap, its loop and its balance (xfb)
const loopW = (loop) => 14 + fbW(loop);

// the blocks in a feedback loop, side by side
const fbBlocks = (b) => (Array.isArray(b) ? b : [b]);
const fbW = (b) => fbBlocks(b).reduce((w, l, k) => w + bw(l) + (k ? GAP : 0), 0);

// drawn once to find its width, then at 1.3 times its size
function draw(segments) {
	const W = flow(null, segments) + 12;
	return picture({ w: W * 1.3, h: H * 1.3, view: [W, H], cls: 'fxdiagram', draw: (g) => flow(g, segments) });
}

// the flow drawn, and its width; without g only measured
function flow(g0, segments) {
	const none = () => ({});
	const g = g0 || { line: none, path: none, circle: none, rect: none, text: none };
	let x = 14;
	const line = (x1, y1, x2, y2, o = {}) => g.line(x1, y1, x2, y2, { role: o.dash ? 'fx-feedback' : 'fx-wire' });
	const path = (d, role = 'fx-wire') => g.path(d, { role });
	const dot = (cx, cy) => g.circle(cx, cy, 1.8, { role: 'fx-dot' });
	const sumNode = (cx, cy) => g.circle(cx, cy, 3.2, { role: 'fx-sum' });
	const label = (lx, ly, t) => g.text(lx, ly, t, { role: 'fx-label' });
	const knob = (cx, cy, text) => {
		g.circle(cx, cy, 2.6, { role: 'fx-knob' });
		g.line(cx - 3, cy + 3, cx + 3, cy - 3, { role: 'fx-wire' });
		if (text)
			label(cx + 6, cy + 2.5, text);
	};
	const block = (label, bx, cy) => {
		const w = bw(label);
		g.rect(bx, cy - BH / 2, w, BH, { rx: 2, role: 'fx-block' });
		g.text(bx + w / 2, cy + 3.5, label, { role: 'fx-block-text', anchor: 'middle' });
		return w;
	};
	// a chain on the line at y from x0: blocks, feedback loops (drawn on the side away from `away`), dry bypasses
	const chain = (c, x0, y, away) => {
		let cx = x0;
		for (const e of c) {
			line(cx, y, cx + GAP, y);
			cx += GAP;
			if (typeof e === 'string')
				cx += block(e, cx, y);
			else if (e.fb) {
				let w = 0;
				fbBlocks(e.fb).forEach((l, k) => {
					if (k) {
						line(cx + 4 + w, y, cx + 4 + w + GAP, y);
						w += GAP;
					}
					w += block(l, cx + 4 + w, y);
				});
				const ly = y + (y === YM || away > y ? (y === YM ? BH / 2 + 5 : -BH / 2 - 5) : BH / 2 + 5);
				line(cx, y, cx + 4, y);
				sumNode(cx, y);
				path(`M${cx + w + 6},${y} V${ly} H${cx} V${y + (ly > y ? 3 : -3)}`, 'fx-feedback');
				line(cx + w + 4, y, cx + w + 8, y);
				cx += w + 8;
			} else if (e.around) {
				const inner = chainW(e.around);
				const by = y + (away > y ? 12 : -12);
				dot(cx, y);
				path(`M${cx},${y} V${by} H${cx + inner + 12} V${y}`);
				if (e.knob === 'D/W')
					knob(cx + inner + 4, by, 'D');
				chain(e.around, cx, y, away);
				const ex = cx + inner;
				line(ex, y, ex + 12, y);
				knob(ex + 5, y, null);
				label(ex + 1, y + (away > y ? -5 : 10), e.knob === 'D/W' ? 'W' : 'Mix');
				sumNode(ex + 12, y);
				cx = ex + 18;
				line(cx - 6, y, cx, y);
			} else if (e.split) {
				// the filter, the high band through the chain, the low band around it on the line's outer side
				const w = block(e.label, cx, y), sx = cx + w;
				const inner = chainW(e.split);
				const by = y + (away > y ? -10 : 10);
				path(`M${sx},${y} H${sx + 3} V${by} H${sx + inner + 10} V${y + (by > y ? 3 : -3)}`);
				label(sx + 6, by + (by > y ? 9 : -3), 'Lo');
				const ex = chain(e.split, sx, y, away);
				line(ex, y, ex + 7, y);
				sumNode(ex + 10, y);
				cx = ex + 13;
				line(cx, y, cx + 3, y);
				cx += 3;
			}
		}
		return cx;
	};
	// a line's dry tap and balance round its middle (drawn on the line's outer side), the middle drawn by body(x, y),
	// which gives its end; w the middle's width
	const balanced = (x0, y, w, body) => {
		const by = y + (y < YM ? -11 : 11);
		dot(x0, y);
		path(`M${x0},${y} V${by} H${x0 + w + 12} V${y + (by > y ? 3 : -3)}`);
		knob(x0 + w / 2 + 6, by, 'D');
		const ex = body(x0, y);
		line(ex, y, x0 + w + 9, y);
		knob(x0 + w + 4, y, null);
		label(x0 + w - 2, y + (y < YM ? 10 : -5), 'W');
		sumNode(x0 + w + 12, y);
		line(x0 + w + 15, y, x0 + w + 20, y);
	};
	label(2, YL + 3, 'L');
	label(2, YR + 3, 'R');
	for (const s of segments) {
		if (s.dual) {
			const w = Math.max(chainW(s.dual[0]), chainW(s.dual[1]));
			const e0 = chain(s.dual[0], x, YL, YR), e1 = chain(s.dual[1], x, YR, YL);
			line(e0, YL, x + w, YL);
			line(e1, YR, x + w, YR);
			if (!w) {
				line(x, YL, x + 30, YL);
				line(x, YR, x + 30, YR);
			}
			x += Math.max(w, s.dual[0].length ? 0 : 30);
		} else if (s.sum) {
			path(`M${x},${YL} H${x + 4} L${x + 12},${YM - 3}`);
			path(`M${x},${YR} H${x + 4} L${x + 12},${YM + 3}`);
			sumNode(x + 12, YM);
			const e = chain(s.sum, x + 15, YM, YR);
			const ox = e + 8;
			line(e, YM, ox, YM);
			if (s.out === 'stereo') {
				path(`M${ox - 8},${YM - 3} H${ox} L${ox + 10},${YL} H${ox + 16}`);
				path(`M${ox - 8},${YM + 3} H${ox} L${ox + 10},${YR} H${ox + 16}`);
			} else {
				dot(ox, YM);
				path(`M${ox},${YM} L${ox + 10},${YL} H${ox + 16}`);
				path(`M${ox},${YM} L${ox + 10},${YR} H${ox + 16}`);
				if (s.out === 'pan') {
					knob(ox + 6, YM - 13, null);
					knob(ox + 6, YM + 13, null);
					label(ox + 12, YM + 3, 'Pan');
				}
			}
			x = ox + 16;
			if (s.post) {
				const w = chainW(s.post);
				chain(s.post, x, YL, YR);
				chain(s.post, x, YR, YL);
				x += w;
			}
		} else if (s.cross) {
			// each line panned, then summed across
			knob(x + 6, YL, null);
			knob(x + 6, YR, null);
			label(x + 1, YL - 6, 'Pan');
			label(x + 1, YR + 11, 'Pan');
			line(x, YL, x + 12, YL);
			line(x, YR, x + 12, YR);
			path(`M${x + 12},${YL} H${x + 30}`);
			path(`M${x + 12},${YR} H${x + 30}`);
			path(`M${x + 12},${YL} L${x + 30},${YR - 3}`);
			path(`M${x + 12},${YR} L${x + 30},${YL + 3}`);
			sumNode(x + 33, YL);
			sumNode(x + 33, YR);
			line(x + 36, YL, x + 42, YL);
			line(x + 36, YR, x + 42, YR);
			x += 42;
		} else if (s.xfb) {
			// each line through pre, then its loop with the dry signal around it; each loop's output fed into the
			// other line's loop, the two feedback paths crossing between the lines
			const pre = s.pre || [], pw = chainW(pre), w = loopW(s.xfb);
			const ins = [], outs = [];
			for (const [y, away] of [[YL, YR], [YR, YL]]) {
				const e = chain(pre, x, y, away);
				line(e, y, x + pw, y);
				balanced(x + pw, y, w, (x0) => {
					line(x0, y, x0 + 4, y);
					sumNode(x0 + 7, y);
					ins.push(x0 + 7);
					let bx = x0 + 10;
					fbBlocks(s.xfb).forEach((l, k) => {
						if (k) {
							line(bx, y, bx + GAP, y);
							bx += GAP;
						}
						bx += block(l, bx, y);
					});
					dot(bx + 2, y);
					outs.push(bx + 2);
					return bx;
				});
			}
			path(`M${outs[0]},${YL} V${YM - 9} L${ins[1]},${YM + 9} V${YR - 3}`, 'fx-feedback');
			path(`M${outs[1]},${YR} V${YM + 9} L${ins[0]},${YM - 9} V${YL + 3}`, 'fx-feedback');
			x += pw + w + 20;
		} else if (s.xmix) {
			// each line through the chain with the dry signal around it; each wet signal into both lines' sums
			const w = chainW(s.xmix) + 4, ends = [];
			for (const [y, away] of [[YL, YR], [YR, YL]])
				balanced(x, y, w, (x0) => {
					const e = chain(s.xmix, x0, y, away);
					dot(e + 2, y);
					ends.push(e + 2);
					return e;
				});
			path(`M${ends[0]},${YL} L${x + w + 10},${YR - 3}`);
			path(`M${ends[1]},${YR} L${x + w + 10},${YL + 3}`);
			x += w + 20;
		} else if (s.wet) {
			const w = chainW(s.wet);
			const x0 = x + 6, x1 = x0 + 12 + w + 10;
			// dry on both lines, D knobs
			line(x, YL, x1 + 10, YL);
			line(x, YR, x1 + 10, YR);
			knob((x0 + x1) / 2, YL, 'D');
			knob((x0 + x1) / 2, YR, 'D');
			dot(x0, YL);
			dot(x0, YR);
			path(`M${x0},${YL} L${x0 + 8},${YM - 3}`);
			path(`M${x0},${YR} L${x0 + 8},${YM + 3}`);
			sumNode(x0 + 8, YM);
			const e = chain(s.wet, x0 + 11, YM, YR);
			path(`M${e},${YM - 2} H${x1 - 4} L${x1 + 6},${YL + 3}`);
			path(`M${e},${YM + 2} H${x1 - 4} L${x1 + 6},${YR - 3}`);
			knob(x1, YM - 9, 'W');
			knob(x1, YM + 9, null);
			sumNode(x1 + 8, YL);
			sumNode(x1 + 8, YR);
			x = x1 + 12;
			if (s.post) {
				const pw = chainW(s.post);
				chain(s.post, x, YL, YR);
				chain(s.post, x, YR, YL);
				x += pw;
			}
		}
	}
	path(`M${x},${YL} h8 m-3,-2.5 l3,2.5 l-3,2.5`);
	path(`M${x},${YR} h8 m-3,-2.5 l3,2.5 l-3,2.5`);
	return x;
}
