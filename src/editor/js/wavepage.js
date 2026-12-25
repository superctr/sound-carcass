// A sample's WAVE section on the tone page (tonepage.js), of any machine: the picture and its tools (wavepic.js), the
// loop's and the selection's boxes, the edits and FIND LOOP…, over a back end the machine hands it.
//
// wavePage(ctx, n, B, o) -> the section's parts for sample n: { src (the wave as edited so far, else as the back end
// has it), kept (as the back end has it), view, pend (the edits held, offline), loop(), hold(kind, from, to, word),
// frames (the boxes' group), picture, foot (APPLY's, offline), thumb (the card's), busyWhy(), changes(), dropping(),
// reshaped(), list (the back end's events) }.  o: S and at (the store and the place of the unit's points), names (its
// loop's start and end there), loopOn() (the loop switch), title (FIND LOOP…'s), tempo() (BPM x 10000, 0 unknown),
// known() (whether the unit's points are read), rows(W) more rows of boxes for the loop's group ([name, box, box]; W: src,
// kept, hold, can(), why()), marks() (the markers drawn, in place of the events: [{ at, label }]).
//
// The back end B:
//   kind 'offline' (the edits held on the host's working copy, given to the unit at APPLY) or 'online' (each run on
//     the unit at once, with its progress);
//   held: a Map the page's edits are kept in (offline), by sample;
//   source(ctx, n) -> the wave as a source, or { why };
//   key(ctx, n) -> its identity now (what the held edits belong to);
//   whyNot: why there is nothing to edit (no source), in a few words;
//   busy() -> whether an edit runs;
//   codes: the back end's numbers for 'cut', 'trim', 'normalize', 'loop' (offline: the working copy's);
//   draft(ctx, n, edits) -> the working copy with the edits made, a source's facts, or { error } ({ error, wait } where
//     the wave is still being read: the edits kept, the page drawn again once it is); drop(ctx, n) lets it go;
//   apply(ctx, n, pend, W) -> the edits held, given to the unit (a promise);
//   events(ctx, n, src) -> { events, least, editable, model } where the back end edits events, else null;
//   eventsWhy() -> why the events are shown, not changed;
//   findLoops(ctx, n, start, end, window, tempo, edited) -> a promise of [{ start, end, match, beats }], or why not;
//   audition(ctx, n, from, to, loop, edited) -> a function that stops it, or null;
//   readOnly(ctx, n) -> why the wave is not changed here (its picture, points and FIND LOOP… kept; no APPLY), else null;
//   cancel(ctx) -> an APPLY under way given up, where the back end can (shown in APPLY's place while one runs);
//   changed: a signal, emitted as an edit starts and ends.
// A working copy may say what an edit held did (`said`), for the status line.

import { h, live, watchStore, watchSignal, value, picture, paneHint } from './ui.js';
import { wavePicture, waveTools, waveView, findLoopDialog, keptPending } from './wavepic.js';
import { platform } from './platform.js';

// a group of frames as a grid: a row a pair of boxes under the columns' names, each row named at its left
export const FRAME_W = 88;
export const frameGrid = (title, heads, rs) => ({ title, items: [{ cols: 4, h: 34 + 30 * rs.length, node: h('div', { class: 'framegrid' },
	h('div', {}, h('span', { class: 'rl' }), heads.map((t) => h('label', { style: { width: `${FRAME_W}px` } }, t))),
	rs.map(([name, ...boxes]) => h('div', {}, h('span', { class: 'rl' }, name), boxes))) }] });

// the view of each sample's wave, kept while the editor runs (by the back end, then the sample)
const views = new Map();
// what a back end's page last said of why its wave is not changed (said once a sample)
const said = new Map();
const viewOf = (B, n) => {
	if (!views.has(B))
		views.set(B, new Map());
	const m = views.get(B);
	if (!m.has(n))
		m.set(n, waveView());
	return m.get(n);
};

// the wave small, a card's: its peaks, else a flat line
export const waveThumb = (src) => (w, hh) => picture({ w, h: hh, cls: 'env thumb', ...(src.changed ? { watch: watchSignal(src.changed) } : {}), draw: (g) => {
	if (!src.frames) {
		g.line(0, hh / 2, w, hh / 2, { stroke: 'line2' });
		return;
	}
	const P = src.peaks(0, src.frames, Math.max(1, Math.floor(w))), d = [];
	const ch = P.length, lh = hh / ch;
	for (let c = 0; c < ch; c++)
		for (let x = 0; x < Math.floor(w); x++) {
			const mid = lh * (c + 0.5), a = lh / 2 - 1;
			d.push(`M${x + 0.5},${(mid - P[c][2 * x + 1] * a).toFixed(1)} L${x + 0.5},${(mid - P[c][2 * x] * a + 0.6).toFixed(1)}`);
		}
	g.path(d.join(' '), { fill: 'none', stroke: 'accent', width: 1 });
} });

// The unit's loop as boxes to type into, bare (the loop held where wave edits are, o.now() [start, end], else the
// unit's): a value set is the loop asked for, held (o.hold) a moment after the last change (offline: the unit takes no
// loop by message)
function loopBoxes(ctx, o) {
	const S = o.S, Wv = o.at, pend = {}, fns = new Set();
	let timer = null;
	const NAMES = o.names;
	const name = (p) => (typeof p === 'object' ? p.name : p);
	const LS = {
		param: (at, p) => ({ ...S.param(Wv, name(p)), read_only: false }),
		get: (at, p) => (pend[name(p)] != null ? pend[name(p)] : o.now() ? o.now()[NAMES.indexOf(name(p))] : S.get(Wv, name(p))),
		text: (at, p) => String(LS.get(at, p)),
		bind: (at, fn) => { fns.add(fn); S.bind(Wv, fn); },
		begin: () => {}, end: () => {},
		set: (at, p, v) => {
			const frames = o.frames();
			pend[name(p)] = Math.max(0, Math.min(frames, Math.round(v)));
			fns.forEach((f) => f());
			platform.cancel(timer);
			timer = platform.timer(async () => {
				const [a, z] = NAMES.map((x) => LS.get(Wv, x));
				NAMES.forEach((x) => { delete pend[x]; });
				const [a0, z0] = NAMES.map((x) => LS.get(Wv, x));
				if (z > a && (a !== a0 || z !== z0))
					o.hold(a, z);
				else if (z <= a)
					ctx.status('A loop ends after it starts.');
				fns.forEach((f) => f());
			}, 900);
		},
	};
	return NAMES.map((x) => live(watchStore(S, Wv), () => (o.can() ? value(LS, Wv, LS.param(Wv, x), { cls: 'val', w: FRAME_W, title: `${x}: ${o.heldWord}` })
		: h('span', { class: 'val', style: { minWidth: `${FRAME_W}px` }, title: `${x}: ${o.whyNot}` }, String(S.get(Wv, x))))));
}

export function wavePage(ctx, n, B, o) {
	const S = o.S, Wv = o.at;
	const kept = B.source(ctx, n), wv = viewOf(B, n);
	const offline = B.kind === 'offline';
	const ro = B.readOnly ? B.readOnly(ctx, n) : null;
	if (ro && said.get(B) !== `${n} ${ro}`) {
		said.set(B, `${n} ${ro}`);
		ctx.status(`${ro}.`);
	}
	// the events edited on the picture, held until APPLY: the list the back end gives (else the events the wave holds,
	// not to be changed); the first (at zero) and the closing one (at the wave's end) the back end's own
	const list = kept.frames && B.events ? B.events(ctx, n, kept) : null;
	const listed = list && !list.error ? list.events : (kept.events || []).filter((at) => at > 0 && at < kept.frames).map((at) => ({ at, added: false }));
	// the played region's ends are the encoder's too: an event there is fixed (and still the list's where it was), one
	// drawn there where the list has none; they follow a loop held
	const ends = (l, frames) => (l || []).filter((at) => at > 0 && at < frames);
	const bounds = ends(kept.loop, kept.frames);
	const bounded = [...listed.map((e) => (bounds.includes(e.at) ? { ...e, fixed: true, listed: true, bound: true } : e)),
		...bounds.filter((at) => !listed.some((e) => e.at === at)).map((at) => ({ at, fixed: true, bound: true }))].sort((a, b) => a.at - b.at);
	const pend = offline && !ro && kept.frames ? keptPending(B.held, n, `${B.key(ctx, n)} ${kept.serial} ${kept.frames} ${listed.map((e) => `${e.at}${e.added ? '+' : ''}`).join(' ')} / ${bounds.join(' ')}`, {
		frames: kept.frames, least: list && list.least, events: [{ at: 0, fixed: true }, ...bounded, { at: kept.frames, fixed: true }] }) : null;
	// the wave as edited so far: the back end's working copy of the wave edits held, else the kept wave
	let src = kept;
	if (pend && pend.wave.count()) {
		const got = B.draft(ctx, n, pend.wave.list);
		if (got && !got.error)
			src = got;
		else if (!got || !got.wait) {
			pend.wave.revert();
			ctx.status(`The wave’s edits held are dropped: ${got ? got.error : 'no answer'}.`);
		}
	}
	// (a wave edit held that changes the frames: the events are found again at APPLY, none edited meanwhile)
	const reshaped = () => !!pend && pend.wave.reshaped();
	if (pend && !reshaped())
		pend.events.bounds(ends(src.loop, src.frames));
	const changes = () => { const k = pend.count(); return `${k} change${k === 1 ? '' : 's'}`; };
	// what a dialog that changes the wave at once says of the changes held, and drops as it starts
	const dropping = () => (pend && pend.count() ? { held: changes(), start: () => { pend.revert(); B.drop(ctx, n); } } : {});
	const lengthText = (f) => `${(f / (src.rate || 44100)).toFixed(2)} s`;
	const C = B.codes || {};
	// an edit held: the working copy made with it first (refused: said, not held); one that changes the frames drops the
	// event changes held, said
	const hold = (kind, a, z, word) => {
		if (!pend || B.busy())
			return;
		// (a cut or a trim moves the frames under the events: they are found again at APPLY; a normalize keeps them)
		const e = { op: C[kind], from: Math.round(a), to: Math.round(z), word, reshapes: kind === 'cut' || kind === 'trim' };
		const got = B.draft(ctx, n, [...pend.wave.list, e]);
		if (!got || got.error)
			return ctx.status(`${word}: not held: ${got ? got.error : 'no answer'}.`);
		const k = e.reshapes ? pend.events.count() : 0;
		if (k)
			pend.events.revert();
		pend.wave.add(e);
		const what = got.said ? got.said : kind === 'loop' ? `loop ${got.loop[0]}–${got.loop[1]}` : kind === 'normalize' ? `${e.from === e.to ? 'the whole wave' : 'the selection'} normalized`
			: `${lengthText(src.frames)} → ${lengthText(got.frames)}`;
		ctx.status(`${word} held: ${what}; ${changes()} until APPLY.${k ? ` The ${k} event change${k === 1 ? '' : 's'} held ${k === 1 ? 'is' : 'are'} dropped: the events are found again at APPLY.` : ''}`);
		ctx.render(false);
	};
	// the loop's ends and the selection's on the picture, in frames: a selection's typed sets it (one end typed where
	// there is none: the other the wave's; an end typed past the other, the two in order)
	const SEL = ['Selection Start', 'Selection End'];
	// (the boxes told of a change by the view's one listener, the set made anew each drawing)
	if (!wv.selFns)
		wv.changed.on(() => wv.selFns.forEach((f) => f()));
	wv.selFns = new Set();
	const SS = {
		param: (at, p) => ({ name: typeof p === 'object' ? p.name : p, min: 0, max: src.frames, fmt: { text: (v) => (wv.sel ? String(v) : '—') } }),
		get: (at, p) => { const i = SEL.indexOf(typeof p === 'object' ? p.name : p); return wv.sel ? Math.round(wv.sel[i]) : i ? src.frames : 0; },
		text: (at, p) => (wv.sel ? String(SS.get(at, p)) : '—'),
		bind: (at, fn) => wv.selFns.add(fn), begin: () => {}, end: () => {},
		set: (at, p, v) => {
			const i = SEL.indexOf(typeof p === 'object' ? p.name : p), e = [SS.get(at, SEL[0]), SS.get(at, SEL[1])];
			e[i] = Math.max(0, Math.min(src.frames, Math.round(v)));
			wv.sel = e[1] !== e[0] ? [Math.min(...e), Math.max(...e)] : null;
			wv.changed.emit();
		},
	};
	const selBoxes = SEL.map((x) => (src.frames ? value(SS, Wv, SS.param(Wv, x), { cls: 'val', w: FRAME_W, title: `${x}: the selection on the picture; double-click to type` })
		: h('span', { class: 'val', style: { minWidth: `${FRAME_W}px` } }, '—')));
	const canEdit = () => !ro && (B.editable ? B.editable(ctx, n) : !kept.why);
	const frames = frameGrid('Loop and selection', ['Start', 'End'], [['Loop', ...loopBoxes(ctx, { S, at: Wv, names: o.names, now: () => (src.edited && src.loop ? src.loop : null),
		frames: () => src.frames || o.unitFrames(), hold: (a, z) => (o.setLoop ? o.setLoop(a, z) : hold('loop', a, z, 'LOOP')), can: () => canEdit() && !B.busy(),
		heldWord: o.loopWord, whyNot: ro || o.loopWhyNot })], ['Selection', ...selBoxes],
		...(o.rows ? o.rows({ src, kept, hold, can: () => canEdit() && !B.busy(), why: () => ro || (canEdit() ? (B.busy() ? 'An edit is under way' : null) : B.whyNot) }) : [])]);
	// the loop as the source has it (its played region, the loop the unit plays; as edited, held where an edit moved
	// it), else as the unit's points say; switched by the sample's switch
	const loop = () => (src.loop ? { start: src.loop[0], end: src.loop[1], on: o.loopOn(), held: !!src.edited && (src.loop[0] !== kept.loop[0] || src.loop[1] !== kept.loop[1]) }
		: o.known() ? { start: S.get(Wv, o.names[0]), end: S.get(Wv, o.names[1]), on: o.loopOn() } : null);
	const hear = (from, to) => (B.audition ? B.audition(ctx, n, from, to, false, !!src.edited) : null);
	const findLoop = (sel) => {
		const l = loop();
		const around = sel ? sel.map(Math.round) : l ? [l.start, l.end] : [0, src.frames];
		const tempo = o.tempo();
		findLoopDialog(src, { title: o.title, around, tempo: tempo / 10000,
			search: (a, z, w) => B.findLoops(ctx, n, a, z, w, tempo, !!src.edited), hear: B.loops === false ? null : (c) => B.audition(ctx, n, c.start, c.end, true, !!src.edited),
			set: (c) => (ro ? ctx.status(`SET LOOP: ${c.start}–${c.end} not set: ${ro}.`) : o.setLoop ? o.setLoop(c.start, c.end) : hold('loop', c.start, c.end, 'SET LOOP')) });
	};
	// the edits: offline each held, the page drawn again with the wave as edited; online the back end's own (o.edit)
	const held1 = (kind, word) => (a, z) => hold(kind, a, z, word);
	const edit = offline ? { busy: B.busy, readOnly: ro, cut: held1('cut', 'CUT'), trim: held1('trim', 'TRIM'), normalize: held1('normalize', 'NORMALIZE'), setLoop: held1('loop', 'SET LOOP'), findLoop }
		: { busy: B.busy, findLoop, ...(o.edit || {}) };
	// SELECT's markers: the events, numbered as EVENTS' tabs are, the played region's ends where a loop held puts them;
	// none while a held edit changes the frames
	const markers = o.marks ? o.marks() : (!src.frames ? src.events || [] : reshaped() ? []
		: [0, ...bounded.filter((e) => !e.bound).map((e) => e.at), ...ends(src.loop, src.frames), src.frames].sort((a, b) => a - b)).map((at, i) => ({ at, label: String(i + 1) }));
	const editable = !!(list && list.editable);
	const busyWhy = () => (ro || (!canEdit() ? B.whyNot : B.busy() ? 'An edit is under way' : null));
	const eventsWhy = () => busyWhy() || (editable ? null : B.eventsWhy());
	const events = pend && B.events && { set: pend, why: eventsWhy, say: (t) => ctx.status(t) };
	const applyWhy = () => busyWhy() || (pend.events.count() && !editable ? eventsWhy() : null);
	const W = { src, kept, view: wv, pend, list, editable, loop, hold, reshaped, changes, dropping, busyWhy, eventsWhy, markers };
	const pending = pend && { set: pend, busy: () => (B.busy() ? 'An edit is under way' : null), changed: B.changed,
		apply: () => {
			const p = B.apply(ctx, n, pend, W);
			wv.changed.emit();
			return p;
		},
		revert: () => { const k = changes(); pend.revert(); B.drop(ctx, n); ctx.status(`${k} dropped.`); ctx.render(false); },
		undo: () => {
			const e = pend.dropLast();
			if (e && e.kind === 'wave' && !pend.wave.count())
				B.drop(ctx, n);
			if (e)
				ctx.status(`${e.word} dropped; ${changes()} held.`);
			ctx.render(false);
		} };
	const picTools = src.frames ? waveTools(src, wv, { audition: B.audition ? hear : null, edit, events, ops: o.ops, pending: pending && { ...pending, apply: null } }) : null;
	// APPLY: the changes held, made as one
	const foot = ro ? null : offline ? { h: 48, node: () => live([...o.watch, ...(pend ? [watchSignal(pend.changed)] : []), ...(B.changed ? [watchSignal(B.changed)] : [])], () => {
		const k = pend ? pend.count() : 0, why = ro || (!pend ? B.whyNot : !k ? 'Nothing to apply' : applyWhy());
		if (B.cancel && B.busy())
			return h('button', { title: 'Gives the change under way up; the unit is left as it was', onclick: () => B.cancel(ctx) }, 'CANCEL');
		return h('button', { class: 'warm', disabled: !!why, title: why || o.applyTitle,
			onclick: () => { if (!why) pending.apply(); } }, k ? `APPLY · ${changes()}` : 'APPLY');
	}) } : o.foot || null;
	const pictureItem = { title: picTools && picTools.lead ? picTools.lead : o.picTitle || '', min: 180, tall: 520, tools: picTools, wrap: true,
		draw: (w, hh) => (src.frames ? wavePicture(src, wv, { w, h: hh, loop: loop(), markers, selText: true, events })
			: paneHint(src.why)) };
	return Object.assign(W, { frames, picture: pictureItem, foot, thumb: waveThumb(src), events });
}
