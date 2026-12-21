// The XV family's EFFECTS page (the XV-5080's and XV-3080's, the Fantom's, the Studio Canvases' multitimbre): the
// routing of a patch's tones, a rhythm set's keys or an area's parts (one card, where each part goes; their sends are
// MIXER's) through the MFX (one, or three on an area that has them), the chorus and the reverb to the outputs, as
// blocks for fxpage.js.  A block's parameters are its type's (the effect tables, ctx.fx), grouped as the unit's own
// pages group them; an MFX's primary parameters are those its controls can move (maps/mfx_controls.json); MFX
// CONTROL holds the four controls of each MFX as assign rows.  A type with a chain of its own in an order Sequence
// sets (JD MULTI) shows the chain as chips, dragged to reorder.

import { h, knob, num, toggle, choice, select, fxParam } from '../../ui.js';
import { COLUMN, slider } from '../../strips.js';
import { platform } from '../../platform.js';
import { diagramFor } from '../../fx_diagrams.js';
import { fxPage, assignGroup } from '../../fxpage.js';
import { typeBrowser } from '../../typebrowser.js';
import { partsCard } from '../../fx_parts.js';
import { togetherCards, linkTones } from '../../tonekit.js';

// ------------------------------------------------------------------ what a type does

const DOES = [
	[/^THROUGH$/, 'Passes the sound on unchanged.'],
	[/^JD MULTI$/, 'The JD-800’s distortion, phaser, spectrum and enhancer in series, in the order Sequence sets.'],
	[/^STEREO EQ$/, 'Four bands of equalisation: a low and a high shelf and two middle bands.'],
	[/^(STEREO )?OVERDRIVE( 2)?$/, 'Drives the sound into a soft distortion, an amplifier’s speaker after it.'],
	[/^(STEREO )?DISTORTION( 2)?$/, 'Drives the sound into a hard distortion, an amplifier’s speaker after it.'],
	[/^(STEREO )?PHASER( 2)?$/, 'A phaser: notches moved through the sound by an LFO.'],
	[/^(STEREO )?SPECTRUM$/, 'Fixed bands, each with its own gain, that change the sound’s character.'],
	[/^ENHANCER$/, 'Adds high harmonics, for a brighter, clearer sound.'],
	[/^(STEREO )?AUTO WAH$/, 'A filter swept by an LFO or by how hard the sound is played.'],
	[/^ROTARY( 2)?$/, 'A rotary speaker, its rotors turning slow or fast.'],
	[/^ROTARY MULTI$/, 'An overdrive, an equaliser and a rotary speaker in series, for an organ.'],
	[/^(STEREO )?COMPRESSOR$/, 'Evens out the level: loud sounds are turned down, soft ones sustain.'],
	[/^(STEREO )?LIMITER$/, 'Holds the level under its threshold.'],
	[/^HEXA-CHORUS$/, 'Six choruses of different delays and depths, spread across the stereo field.'],
	[/^TREMOLO CHORUS$/, 'A chorus with a tremolo on what it gives.'],
	[/^SPACE-D$/, 'A multiple chorus of two-phase modulation: a wide spread with little sense of modulation.'],
	[/^(STEREO |3D )?CHORUS$/, 'A stereo chorus: delays swept by an LFO.'],
	[/^KEYSYNC FLANGER$/, 'A flanger whose LFO starts again with each note.'],
	[/^STEP FLANGER$/, 'A flanger whose sweep moves in steps.'],
	[/^(STEREO |3D )?FLANGER$/, 'A flanger: a short delay swept by an LFO and fed back.'],
	[/^MODULATION DELAY$/, 'A delay each side, its time swept by an LFO.'],
	[/^(TRIPLE|QUADRUPLE|MULTI) TAP DELAY( 2)?$/, 'Taps of the sound, each at its own delay, level and place between left and right.'],
	[/^TIME CONTROL DELAY$/, 'A delay whose time changes smoothly as it is moved, its pitch following.'],
	[/^REVERSE DELAY( 2)?$/, 'A delay that plays what it holds backwards.'],
	[/^SHUFFLE DELAY( 2)?$/, 'A delay whose repeats swing.'],
	[/^(STEREO |3D )?DELAY( 2)?$/, 'Repeats the sound after a delay, fed back for more repeats.'],
	[/^2VOICE PITCH SHIFTER$/, 'Two copies of the sound, each shifted in pitch.'],
	[/^3VOICE PITCH SHIFTER$/, 'Three copies of the sound, each shifted in pitch.'],
	[/^FBK PITCH SHIFTER$/, 'A pitch shifter fed back: each repeat shifted further.'],
	[/^GATED REVERB$/, 'A reverb cut off sharply, as a gate cuts it.'],
	[/^REVERB$/, 'A reverb: a room’s, a hall’s or a plate’s.'],
	[/^GATE$/, 'Cuts the sound when its level falls under the threshold.'],
	[/^TREMOLO$/, 'Moves the level up and down.'],
	[/^AUTO PAN$/, 'Moves the sound between left and right.'],
	[/^SLICER$/, 'Cuts the sound into a rhythm of steps.'],
	[/^RING MODULATOR$/, 'Multiplies the sound by an oscillator, for a metallic, bell-like tone.'],
	[/^ISOLATOR( 2)?$/, 'Three bands, each cut or boosted, so a band can be taken out entirely.'],
	[/^(STEREO )?LOFI (COMPRESS|NOISE)$/, 'Lowers the sound’s fidelity: fewer bits, a lower rate, noise.'],
	[/^(ST )?FORMANT FILTER$/, 'Gives the sound the formants of a vowel.'],
	[/^VOCODER$/, 'Imposes one part’s sound on another’s.'],
	[/^GUITAR AMP SIMULATOR$/, 'A guitar amplifier and its speaker.'],
	[/^SPEAKER SIMULATOR$/, 'A speaker cabinet and the microphone in front of it.'],
	[/^3D (AUTO SPIN|MANUAL)$/, 'Places the sound around the listener, turning it or where it is set.'],
	[/^(CLEAN )?GUITAR MULTI [ABC]$/, 'A guitar’s effects in series: compressor, distortion, equaliser and more.'],
	[/^BASS MULTI$/, 'A bass guitar’s effects in series.'],
	[/^RHODES MULTI$/, 'An electric piano’s effects in series.'],
	[/^KEYBOARD MULTI$/, 'A keyboard’s effects in series.'],
];
// the Studio Canvases' short names in full
const LONG = [[/^St /, 'STEREO '], [/^Od\b/, 'OVERDRIVE'], [/^Dist\b/, 'DISTORTION'], [/\bCho$/, 'CHORUS'], [/\bDly$|\bDelay$/, 'DELAY'],
	[/\bFlng$/, 'FLANGER'], [/^Enh\b/, 'ENHANCER'], [/^Rvs /, 'REVERSE '], [/^Sfl /, 'SHUFFLE '], [/\bComp$/, 'COMPRESSOR'], [/\bMlt$/, 'MULTI']];
const full = (name) => LONG.reduce((s, [re, w]) => s.replace(re, w), name).replace(/\s*→\s*/g, '→').toUpperCase();
const doesOne = (n) => (DOES.find(([re]) => re.test(n)) || [null, ''])[1];
function does(name) {
	const n = full(name.replace(/^\d+\s+/, ''));
	const one = doesOne(n);
	if (one)
		return one;
	// two effects in series (A→B) or side by side (A/B)
	const m = n.match(/^(.+?)(→|\/)(.+)$/);
	if (m) {
		const art = (x) => { const w = x.toLowerCase().replace(/^stereo /, ''); return `${/^[aeiou]/.test(w) ? 'an' : 'a'} ${w}`; };
		const s = m[2] === '→' ? `${art(m[1])}, then ${art(m[3])} on what it gives.` : `${art(m[1])} and ${art(m[3])} side by side.`;
		return s[0].toUpperCase() + s.slice(1);
	}
	return '';
}
const CHORUS_DOES = { CHORUS: 'A stereo chorus, a filter before it.', DELAY: 'A delay of three taps, left, right and centre, fed back.',
	'GM2 CHORUS': 'The General MIDI 2 chorus: choruses, a flanger and a feedback delay.', OFF: 'Off: the sends reach no chorus.' };
const REVERB_DOES = { REVERB: 'Rooms, halls, a plate and delays, by its type.', 'SRV ROOM': 'A room’s reverb, its size, density and damping set.',
	'SRV HALL': 'A hall’s reverb, its size, density and damping set.', 'SRV PLATE': 'A plate’s bright, dense reverb.',
	'GM2 REVERB': 'The General MIDI 2 reverb: rooms, halls and a plate.', OFF: 'Off: the sends reach no reverb.' };

// ------------------------------------------------------------------ controls

// an MFX type as the diagrams number it: the XV-3080's 71 and 72 are the XV-5080's 76 and 77
const mfxDrawn = (ctx, type) => (ctx.map.model === 'XV-3080' && type > 70 ? type + 5 : type);
const longest = (ls) => ls.reduce((m, l) => Math.max(m, String(l).length), 0);
const colsOf = (px) => Math.max(1, Math.ceil((px + 8) / COLUMN));
// a parameter's control and its room: off and on a toggle, a few short names a switch, more a picker, a wide range a
// knob, a short one a value box
function item(S, at, p, label, key) {
	const labels = p.fmt.labels;
	const n = p.max - p.min + 1;
	if (labels && n === 2 && /^OFF$/i.test(labels[0]))
		return { node: toggle(S, at, p, { label }), cols: 1, h: 70, key };
	if (labels && n <= 4 && labels.every((l) => String(l).length <= 8))
		return { node: choice(S, at, p, { label }), cols: colsOf(longest(labels) * 7 + 24), h: 70, key };
	if (labels) {
		const w = Math.max(60, Math.min(5 * COLUMN - 12, longest(labels) * 7 + 30));
		return { node: select(S, at, p, { label, w }), cols: colsOf(w), h: 84, key };
	}
	return n > 24 ? { node: knob(S, at, p, { label }), cols: 1, h: 84, key } : { node: num(S, at, p, { label, w: 44 }), cols: 1, h: 84, key };
}

// a block's parameters as its type names them (the effect tables), else as the map's numbered ones
function typed(ctx, at, kind, typeName, prefix) {
	const S = ctx.store;
	const defs = ctx.fx && ctx.fx[kind] && ctx.fx[kind][S.get(at, typeName)];
	if (defs)
		return defs.map((d, k) => ({ d, p: fxParam(S, at, `${prefix} ${d.n || k + 1}`, d) }));
	const re = new RegExp(`^${prefix} \\d+$`);
	return ctx.map.block(at.id).params.filter((q) => re.test(q.name)).map((q) => ({ d: { name: q.name.replace(`${prefix} `, '') }, p: S.param(at, q.name) }));
}

// the drawing of a type, with its size for the panel's reckoning
function drawing(ctx, kind, type) {
	const pic = diagramFor(kind, kind === 'mfx' ? mfxDrawn(ctx, type) : type);
	return pic ? { node: () => pic, size: { w: pic.w || 200, h: pic.h || 96 } } : null;
}

// an MFX's types browsed (typebrowser.js): by the XV-5080's categories, each with what it does and its drawing
function mfxBrowser(ctx, at, title, only) {
	const S = ctx.store, p = S.param(at, 'MFX Type'), labels = p.fmt.labels || [];
	const text = (v) => String(labels[v - p.min] ?? p.fmt.text(v));
	const name = (v) => text(v).replace(/^\d+\s+/, '');
	return (o = {}) => typeBrowser({
		key: `${ctx.machine.id}:mfx`, title: `${title} type`, store: S, at, p, only: o.cat ?? null,
		values: only || labels.map((_, i) => p.min + i),
		name, num: (v) => (/^\d+/.exec(text(v)) || [String(v).padStart(2, '0')])[0],
		fx: ctx.fx, kind: 'mfx',
		desc: (v) => does(text(v)), drawing: (v) => diagramFor('mfx', mfxDrawn(ctx, v)),
		// (a type chosen resets the MFX's parameters: Escape puts back the type and then the rest as they were)
		keep: {
			save: () => S.leaf(at).bytes.slice(),
			restore: (b) => {
				S.set(at, p, S.decode(b, p), false, true);
				platform.timer(() => {
					for (const q of ctx.map.block(at.id).params)
						if (q.name !== p.name && !q.absent)
							S.set(at, q, S.decode(b, q), false, true);
				}, 150);
			},
		},
	});
}

// ------------------------------------------------------------------ the page

// H: what pages.js knows of the unit (the patch, rhythm set and area, the parts, the outputs, the MFX names)
export function xvEffects(ctx, mode, H) {
	const S = ctx.store, st = ctx.state;
	const OUT = H.outputs(ctx);
	const B = H.fxBlocks(ctx, mode);
	const parts = H.ofParts(mode);
	const blocks = [], wires = [], sources = [];
	const outOf = (at, name) => (ctx.map.has(at.id, name) ? S.text(at, name) : OUT.mains[0]);
	const mini = (at, name, label) => ({ store: S, at, p: name, label, key: `${at.base}:${name}` });
	const ki = (at, name, label) => ({ node: knob(S, at, name, { label }), cols: 1, h: 84, key: `${at.base}:${name}` });
	const pick = (at, name, label, w = 90) => (ctx.map.has(at.id, name) && !S.param(at, name).absent ? item(S, at, S.param(at, name), label, `${at.base}:${name}`) : null);
	const on = (at, name) => ({ store: S, at, p: name });
	const sel = st.fxSel;

	// ---------------------------------------------------------------- the sources
	if (parts) {
		// the parts as one card: where each goes; their levels, pans, sends and outputs are MIXER's
		const X = H.perfAt(ctx), n = B.mfx.length;
		const list = H.allParts(ctx).map((p) => {
			const at = X.parts[p], a = S.text(at, 'Part Output Assign');
			const hasSel = ctx.map.has(at.id, 'Part Output MFX Select') && !ctx.map.param(at.id, 'Part Output MFX Select').absent;
			const m = hasSel ? Math.min(S.get(at, 'Part Output MFX Select'), n - 1) : 0;
			return { p, label: String(p + 1), name: H.partName(ctx, p).name() || '', to: a === 'MFX' ? `m${m + 1}` : /^PAT/.test(a) ? 'PATCH' : `o${a}` };
		});
		const sendsTo = (name) => H.allParts(ctx).some((p) => S.get(X.parts[p], name));
		const P = partsCard({
			parts: list,
			dests: [...B.mfx.map((_, i) => ({ key: `m${i + 1}`, label: H.mfxName(ctx, i, n), id: `m${i + 1}`, kind: 'ins' })),
				...[...OUT.mains, ...OUT.singles].map((o) => ({ key: `o${o}`, label: OUT.mains.includes(o) ? `OUT ${o}` : `${OUT.single === 'Individual' ? 'IND' : 'OUT'} ${o}`, id: `o${o}`, kind: 'out' })),
				{ key: 'PATCH', label: 'PATCH', id: null }],
			chosen: sel === 'parts', wide: B.mfx.length > 1,
			sends: [...(sendsTo('Part Chorus Send Level (CC# 93)') ? ['cho'] : []), ...(sendsTo('Part Reverb Send Level (CC# 91)') ? ['rev'] : [])],
			open: (p) => H.openMixer(ctx, mode, p),
			description: `Where each part goes: through ${n > 1 ? 'an MFX' : 'the MFX'}, to an output, or as its patch says.`,
		});
		sources.push('parts');
		blocks.push(P.block);
		wires.push(...P.wires);
	} else if (mode === 'PATCH' && H.isMulti(ctx, H.patchAt(ctx))) {
		// a Multi-Partial Patch: its split keys in one, wired to every output a key with a partial takes
		const P = H.patchAt(ctx), assign = S.text(P.common, 'Patch Output Assign');
		const keys = H.SPLIT_KEYS.filter((n) => S.get(P.key(n), 'Partial Number'));
		sources.push('keys');
		blocks.push({ id: 'keys', title: 'SPLIT KEYS', kind: 'source', tag: `${keys.length} keys`,
			description: 'The keys with a partial, each with its own output and sends.',
			groups: [{ title: 'Output', items: [pick(P.common, 'Patch Output Assign', 'Patch')] },
				{ title: 'Keys', node: h('button', { onclick: () => ctx.goto('PATCH', 'Splits') }, 'SPLITS'), cols: 2, h: 50 }] });
		for (const a of new Set(keys.map((n) => (assign === 'TONE' ? S.text(P.key(n), 'Split Output Assign') : assign))))
			wires.push(['keys', a === 'MFX' ? 'm1' : `o${a}`, a === 'MFX' ? 'ins' : 'out']);
	} else if (mode === 'PATCH') {
		const P = H.patchAt(ctx), assign = S.text(P.common, 'Patch Output Assign');
		// (the tones chosen together, as on PALETTE)
		const card = togetherCards(ctx, (t) => `t${t}`, sel, (id) => { st.fxSel = id; ctx.render(false); });
		for (let t = 0; t < 4; t++) {
			const at = P.tones[t], id = `t${t}`;
			const a = assign === 'TONE' ? S.text(at, 'Tone Output Assign') : assign;
			const via = a === 'MFX', k = via ? '(MFX)' : '(non MFX)';
			sources.push(id);
			blocks.push({ id, title: `TONE ${t + 1}`, kind: 'source', tag: `→ ${via ? 'MFX' : a}`, on: on(P.tmt, `TMT${t + 1} Tone Switch`),
				off: !S.get(P.tmt, `TMT${t + 1} Tone Switch`), ...card(t),
				minis: [mini(at, 'Tone Dry Send Level', 'Dry'), mini(at, `Tone Chorus Send Level ${k}`, 'Cho'), mini(at, `Tone Reverb Send Level ${k}`, 'Rev')],
				description: `Tone ${t + 1}’s output, and its sends to the chorus and the reverb.`,
				groups: [{ title: 'Output', items: [pick(P.common, 'Patch Output Assign', 'Patch'), pick(at, 'Tone Output Assign', 'Tone')] },
					{ title: 'Dry', items: [ki(at, 'Tone Dry Send Level', 'Dry')] },
					{ title: 'Sends through the MFX', items: [ki(at, 'Tone Chorus Send Level (MFX)', 'Chorus'), ki(at, 'Tone Reverb Send Level (MFX)', 'Reverb')] },
					{ title: 'Sends past the MFX', items: [ki(at, 'Tone Chorus Send Level (non MFX)', 'Chorus'), ki(at, 'Tone Reverb Send Level (non MFX)', 'Reverb')] }] });
			if (S.get(P.tmt, `TMT${t + 1} Tone Switch`))
				wires.push([id, via ? 'm1' : `o${a}`, via ? 'ins' : 'out']);
			if (sel === id) {
				if (S.get(at, `Tone Chorus Send Level ${k}`))
					wires.push([id, 'cho', 'send']);
				if (S.get(at, `Tone Reverb Send Level ${k}`))
					wires.push([id, 'rev', 'send']);
			}
		}
	} else {
		const R = H.rhythmAt(ctx), a = S.text(R.common, 'Rhythm Output Assign');
		sources.push('keys');
		blocks.push({ id: 'keys', title: 'RHYTHM KEYS', kind: 'source', tag: `→ ${a}`,
			description: 'The rhythm set’s keys and their output.',
			groups: [{ title: 'Output', items: [pick(R.common, 'Rhythm Output Assign', 'Assign')] }] });
		wires.push(['keys', a === 'MFX' || a === 'TONE' ? 'm1' : `o${a}`, a === 'MFX' || a === 'TONE' ? 'ins' : 'out']);
	}

	// ---------------------------------------------------------------- the MFX and their controls
	const fromTag = (b) => (b.from == null ? (parts ? ctx.map.param(H.perfAt(ctx).common.id, 'Chorus Source').fmt.text(0) : '') : `PART ${b.from + 1}`);
	const sourceGroup = (name, label) => (parts && ctx.map.has(H.perfAt(ctx).common.id, name) ? [{ title: 'Source',
		items: [{ node: select(S, H.perfAt(ctx).common, name, { label, w: 170,
			labels: (t, v) => (v === 0 ? t : `Part ${v}${v <= ctx.map.parts ? `: ${H.partName(ctx, v - 1).name() || '—'}` : ''}`) }), cols: 3, h: 84 }] }] : []);
	const controlsMap = (ctx.fx && ctx.fx.mfx_controls) || null;
	// a control's destination among the type's own, named by the parameter it moves (the one that moves none is
	// SLICER's pattern reset)
	const destinations = (at, c) => {
		const p = S.param(at, `MFX Control Assign ${c}`);
		const type = S.get(at, 'MFX Type');
		const dd = controlsMap ? controlsMap[type] : null;
		if (dd == null)
			return p;
		const params = (ctx.fx.mfx && ctx.fx.mfx[type]) || [];
		const named = (q) => (q.section ? `${q.section} · ${q.name}` : q.name);
		const names = dd.map((n) => { const q = params.find((r) => r.n === n); return n == null ? 'Reset' : q ? named(q) : `Parameter ${n}`; });
		return { ...p, max: p.min + names.length, fmt: { ...p.fmt, labels: ['OFF', ...names] } };
	};
	const ctlLines = [], ctlGroups = [];
	const mfxIds = B.mfx.map((_, i) => `m${i + 1}`);
	B.mfx.forEach((b, i) => {
		const at = b.at, id = mfxIds[i], type = S.get(at, 'MFX Type');
		const name = H.mfxName(ctx, i, B.mfx.length);
		const t = typed(ctx, at, 'mfx', 'MFX Type', 'MFX Parameter');
		const dests = controlsMap && controlsMap[type] ? controlsMap[type] : [];
		// the controls aimed: each's source and the parameter it moves
		const aims = new Map(), badges = [];
		const rows = [];
		for (let c = 1; c <= 4; c++) {
			const src = S.get(at, `MFX Control ${c} Source`), dst = S.get(at, `MFX Control Assign ${c}`);
			const dp = destinations(at, c);
			const off = !src || !dst;
			const n = dst ? dests[dst - 1] : null;
			if (!off) {
				badges.push(`C${c}`);
				if (n != null)
					aims.set(n, [...(aims.get(n) || []), `C${c}`]);
			}
			rows.push({ n: c, off, source: select(S, at, `MFX Control ${c} Source`, { label: '', w: 110 }), target: select(S, at, dp, { label: '', w: 220 }),
				range: [slider(S, at, `MFX Control ${c} Sens`)], aim: off || n == null ? null : { id, badge: `C${c}`, label: name } });
			const txt = off ? 'OFF' : `${S.text(at, `MFX Control ${c} Source`)} · ${S.text(at, `MFX Control ${c} Sens`)} → ${dp.fmt.labels ? dp.fmt.labels[dst] : S.text(at, dp)}`;
			if (!parts || !off)
				ctlLines.push([String(c), B.mfx.length > 1 ? (off ? 'OFF' : `${name} · ${txt}`) : txt, off]);
		}
		const g = assignGroup(B.mfx.length > 1 ? name : 'Controls', rows, ['Source', 'Parameter', 'Sens'], { sourceW: 110, targetW: 220, rangeW: 90 });
		ctlGroups.push(g);
		// the parameters by section (the XV-3080's by page): a parameter without one keeps the one before it
		const prim = [...new Set(dests.filter((n) => n != null))].slice(0, 4);
		const seq = t.find((x) => x.d.name === 'Sequence' && x.d.values && /›/.test(x.d.values[0]));
		const groups = [], items = new Map();
		let last = null;
		for (const x of t) {
			if (seq && x.d.section === seq.d.section && / Switch$/.test(x.d.name))
				continue;
			const sec = x.d.section != null ? x.d.section : last && last.page === (x.d.pages || [x.d.page]).join() ? last.sec
				: x.d.page != null ? `Page ${x.d.page + 1}` : 'Parameters';
			last = { sec, page: (x.d.pages || [x.d.page]).join() };
			if (!items.has(sec)) {
				items.set(sec, []);
				groups.push({ title: sec, items: items.get(sec), pages: x.d.pages });
			}
			const it = item(S, at, x.p, x.d.name, `mfx:${x.d.n}`);
			if (prim.includes(x.d.n))
				it.primary = true;
			if (aims.has(x.d.n))
				it.badges = aims.get(x.d.n);
			items.get(sec).push(it);
		}
		// a type with its own chain (JD MULTI): the chain's blocks, each with its switch, in the order Sequence sets
		let inner = null;
		if (seq) {
			const orders = seq.d.values.map((v) => v.split(/\s*›\s*/));
			const names = orders[0];
			const pages = (ctx.fx.mfx_pages || [])[type] || [];
			const title = (n) => pages.find((p) => p && p.toLowerCase().startsWith(n.toLowerCase())) || n;
			const short = (n) => { const w = title(n); const c = w.slice(1).match(/[^aeiouAEIOU]/); return (w[0] + (c ? c[0] : w[1])).toUpperCase(); };
			const swOf = (n) => t.find((x) => x.d.name === `${n} Switch`);
			const cur = orders[Math.max(0, Math.min(orders.length - 1, S.get(at, seq.p) - seq.p.min))];
			inner = {
				items: names.map((n) => ({ id: n, label: title(n), short: short(n), on: swOf(n) ? { store: S, at, p: swOf(n).p } : null })),
				order: cur,
				label: (o) => o.map(short).join('-'),
				ok: (o) => orders.some((x) => x.join() === o.join()),
				move: (_, o) => {
					const k = orders.findIndex((x) => x.join() === o.join());
					if (k >= 0)
						S.set(at, seq.p, seq.p.min + k);
				},
			};
			// the groups follow the chain
			const place = (g) => {
				const pg = g.pages && g.pages.length === 1 ? pages[g.pages[0]] : null;
				const k = pg ? cur.findIndex((n) => title(n) === pg) : -1;
				return g.title === seq.d.section ? -1 : k >= 0 ? k : 99;
			};
			groups.sort((x, y) => place(x) - place(y));
		}
		const typeText = S.text(at, 'MFX Type');
		const pic = drawing(ctx, 'mfx', type);
		const outAssign = ctx.map.has(at.id, 'MFX Output Assign');
		const bc = i > 0 && ctx.fx && ctx.fx.mfx_bc ? [0, ...ctx.fx.mfx_bc] : null;
		blocks.push({ id, title: name, kind: 'insert', tag: parts ? fromTag(b) : '', badges,
			type: { store: S, at, p: 'MFX Type', only: bc, browse: mfxBrowser(ctx, at, name, bc) }, inner,
			minis: [mini(at, 'MFX Dry Send Level', 'Dry'), mini(at, 'MFX Chorus Send Level', 'Cho'), mini(at, 'MFX Reverb Send Level', 'Rev')],
			output: outAssign ? { store: S, at, p: 'MFX Output Assign' } : null,
			primary: t.filter((x) => prim.includes(x.d.n)).slice(0, 4).map((x) => ({ store: S, at, p: x.p, label: x.d.name })),
			dtag: typeText.replace(/^\d+\s+/, ''), description: does(typeText),
			drawing: pic ? pic.node : null, drawingSize: pic ? pic.size : null,
			groups: [...sourceGroup(`MFX${i + 1} Source`, `${name} from`), ...groups] });
		wires.push([id, `o${outOf(at, 'MFX Output Assign')}`, 'out']);
		if (S.get(B.chorus.at, 'Chorus Type') && S.get(at, 'MFX Chorus Send Level'))
			wires.push([id, 'cho', 'send']);
		if (S.get(B.reverb.at, 'Reverb Type') && S.get(at, 'MFX Reverb Send Level'))
			wires.push([id, 'rev', 'send']);
		if (badges.length)
			wires.push(['ctl', id, 'ctl']);
	});
	if (parts && !ctlLines.length)
		ctlLines.push(['', 'every control OFF', true]);
	blocks.push({ id: 'ctl', title: 'MFX CONTROL', kind: 'control', lines: ctlLines,
		description: 'Each control moves one of the MFX’s parameters.',
		groups: ctlGroups });

	// ---------------------------------------------------------------- the chorus and the reverb
	const fx2 = (kind, C, b) => {
		const at = b.at, type = S.get(at, `${C} Type`), tt = S.text(at, `${C} Type`);
		const t = typed(ctx, at, kind, `${C} Type`, `${C} Parameter`);
		const prim = t.filter((x) => !(x.p.fmt.labels && x.p.max - x.p.min === 1)).slice(0, kind === 'chorus' ? 2 : 2);
		const params = t.map((x) => Object.assign(item(S, at, x.p, x.d.name, `${kind}:${x.d.n}`), { primary: prim.includes(x) }));
		const pic = drawing(ctx, kind, type);
		const id = kind === 'chorus' ? 'cho' : 'rev';
		return { id, title: C.toUpperCase(), kind: 'send', tag: parts ? fromTag(b) : '',
			type: { store: S, at, p: `${C} Type` }, off: !type,
			levels: [{ store: S, at, p: `${C} Level`, label: 'Level', key: `${at.base}:${C} Level` }],
			output: ctx.map.has(at.id, `${C} Output Assign`) ? { store: S, at, p: `${C} Output Assign` } : null,
			primary: type ? prim.map((x) => ({ store: S, at, p: x.p, label: x.d.name })) : [],
			dtag: tt, description: (kind === 'chorus' ? CHORUS_DOES : REVERB_DOES)[tt] || '',
			drawing: pic ? pic.node : null, drawingSize: pic ? pic.size : null,
			groups: [...sourceGroup(`${C} Source`, `${C} from`),
				...(kind === 'chorus' && ctx.map.has(at.id, 'Chorus Output Select') ? [{ title: 'Output', items: [pick(at, 'Chorus Output Select', 'To')] }] : []),
				...(type && params.length ? [{ title: 'Parameters', items: params }] : [])] };
	};
	blocks.push(fx2('chorus', 'Chorus', B.chorus), fx2('reverb', 'Reverb', B.reverb));
	const choOn = S.get(B.chorus.at, 'Chorus Type') !== 0, revOn = S.get(B.reverb.at, 'Reverb Type') !== 0;
	const cs = ctx.map.has(B.chorus.at.id, 'Chorus Output Select') ? S.text(B.chorus.at, 'Chorus Output Select') : 'MAIN';
	if (choOn && cs !== 'REV')
		wires.push(['cho', `o${outOf(B.chorus.at, 'Chorus Output Assign')}`, 'out']);
	if (choOn && revOn && cs !== 'MAIN')
		wires.push(['cho', 'rev', 'send']);
	if (revOn)
		wires.push(['rev', `o${outOf(B.reverb.at, 'Reverb Output Assign')}`, 'out']);

	// ---------------------------------------------------------------- the outputs
	const used = new Set(wires.map((w) => w[1]));
	const assignP = ctx.map.param(H.perfAt(ctx).parts[0].id, 'Part Output Assign');
	const outs = [...OUT.mains, ...OUT.singles].filter((o) => (OUT.mains.includes(o) && assignP.fmt.labels.includes(o)) || used.has(`o${o}`));
	for (const o of outs)
		blocks.push({ id: `o${o}`, kind: 'end', title: OUT.mains.includes(o) ? `OUTPUT ${o}` : OUT.single === 'Individual' ? `INDIV ${o}` : `OUT ${o}`,
			description: OUT.mains.includes(o) ? `The stereo pair ${o}.` : `A single output, ${o}.` });
	const ids = new Set(blocks.map((b) => b.id));
	const last = mfxIds[mfxIds.length - 1];
	const selected = ids.has(sel) ? sel : 'm1';
	// (an area's several MFX in a column: their controls under the parts, the chorus and the reverb under the outputs
	// they return to, beside the MFX)
	const low = parts && mfxIds.length > 1;
	return {
		key: `${ctx.machine.id}:${mode}`, blocks,
		chain: [sources.map((x) => [x]), mfxIds.map((x) => [x]), ...(low ? [] : [[['cho'], ['rev']]]), outs.map((o) => [`o${o}`])],
		links: false, under: low ? { ctl: 'parts', cho: `o${outs[outs.length - 1]}`, rev: `o${outs[outs.length - 1]}` } : { ctl: last }, below: low ? {} : { cho: last },
		wires: wires.filter(([x, y]) => ids.has(x) && ids.has(y)),
		selected,
		choose: (id) => { st.fxSel = id; ctx.render(false); },
		again: () => ctx.render(false),
		move: null,
	};
}

// the page, drawn again where the routing changes (an assign, a type, a source, a send to or from nothing), a type's
// block read again once the unit has set its parameters' defaults
export function xvEffectsPage(ctx, mode, H) {
	const S = ctx.store;
	const B = H.fxBlocks(ctx, mode);
	const parts = H.ofParts(mode);
	const watched = [...B.mfx.map((b) => b.at), B.chorus.at, B.reverb.at];
	const zero = new Map();
	const routes = (at) => (q) => {
		if (!q)
			return;
		if (/ Type$/.test(q.name)) {
			platform.timer(() => S.read(at).then(() => ctx.render(false)), 300);
			return ctx.render(false);
		}
		if (/Output (Assign|Select|MFX Select)$| Source$|Tone Switch$|^MFX Control Assign|^MFX Control \d Source|^Sequence$/.test(q.name))
			return ctx.render(false);
		if (/Send Level/.test(q.name)) {
			const k = `${at.base}:${q.name}`, z = !S.get(at, q.name);
			if (zero.has(k) && zero.get(k) !== z)
				ctx.render(false);
			zero.set(k, z);
		}
	};
	for (const at of watched)
		S.bind(at, routes(at));
	if (parts) {
		const X = H.perfAt(ctx);
		S.bind(X.common, routes(X.common));
		for (const p of H.allParts(ctx))
			S.bind(X.parts[p], routes(X.parts[p]));
	} else if (mode === 'PATCH') {
		const P = H.patchAt(ctx);
		for (const at of [P.common, P.tmt, ...P.tones])
			S.bind(at, routes(at));
		// (an edit to one of the tones chosen together goes to the others; a Multi-Partial Patch has none)
		if (!H.isMulti(ctx, P))
			linkTones(ctx, P.tones);
	} else
		S.bind(H.rhythmAt(ctx).common, routes(H.rhythmAt(ctx).common));
	const d = xvEffects(ctx, mode, H);
	return [fxPage(d)];
}
