// A sampler's wave as a picture: its channels' peaks over a time axis, its loop and its markers where it has them, a
// zoom (− + FIT, the wheel about the pointer), a pan (the wheel sideways or with shift, a drag along the time axis) and
// a selection dragged across it (its ends dragged to move them), its times shown.  Nothing of any one
// machine: a page hands it the wave as a source and what to mark on it.
//
// A source: { frames, rate, channels, peaks(from, to, bins) -> [per channel: [min, max, ...] a pair a bin, -1 to 1],
// zero(at) -> the zero crossing nearest frame `at`, -1 for none (optional), changed (optional: a signal emitted as more of
// it arrives, the picture drawn again) } (pcmSource makes one of frames held here; a host may answer peaks and zero
// itself; wavesrc.js has the others).
// waveView() -> the view kept between drawings (the frames shown, the selection), its signal `changed`.
// wavePicture(src, view, o) -> the picture; o: w, h, selText (the selection's times drawn over it), loop { start, end,
// on, held (a held edit's: its ends drawn in the held tone) } (frames; off drawn dim), markers
// [{ at (a frame), label }]: a label that would run into the one before it or past the edge goes before its line, or
// is left out where there is no room there either.  A selection's ends snap as the editor's snap switches say
// (waveSnap): to a marker within a few pixels, else to the nearest zero crossing.
// waveTools(src, view, o) -> the picture's title row's tools: the selection's times, the edits where o.edit is given
// (cut(from, to), trim(from, to), normalize(from, to) (from equal to to: the whole wave), setLoop(from, to),
// findLoop(), busy() while one runs; each a function, a tool left out where it is not), o.ops a back end's own after
// them ({ word, name, text, needs, run(from, to) }), AUDITION where o.audition is
// given (called with the selection's frames, else the whole wave's, while the button is held; it may return a function
// that stops it), −, +, FIT; with o.events the snap switches after the mode's.
// o.events (wavePicture's and waveTools'): the wave's events edited on the picture, its EVENTS mode (waveMode, kept while
// the editor runs): { set (pendingEdits: its events are those edited), move (false: events are not moved, only picked,
// added and deleted), why() (why the events cannot be changed now, else null: they are still picked), say(text) (a
// word for the status line) }.  In EVENTS mode each event has a tab in a
// strip over the lanes: a press picks it (shift or ctrl adds or takes it), a drag of one picked before the press moves
// those picked, stopped as near their neighbours as an added event may be (the set's `least`) and snapped to zero
// crossings by the switch; a double-click on the wave adds one (moved out from its neighbours as far), Delete or
// Backspace removes those picked, Escape puts a drag back.  An event marked fixed is drawn and never picked; one marked added drawn in a tone of its own.
// While a held wave edit moves the wave's frames under its events (set.wave.reshaped(): a cut or a trim), EVENTS shows
// no tabs: the strip says the events are found again at APPLY, its tools disabled saying so.
// waveTools' o.pending: { set (pendingEdits), apply() (the edits held, done; a promise), why() (why APPLY cannot run,
// else null), title (APPLY's), revert() (REVERT's, else set.revert()), undo() (where given, ↶ while events' changes, wave edits or
// settings are held: the latest dropped, set.dropLast()), busy() (why ↶ and REVERT wait, else null) and changed (its
// signal) }; without apply the page applies them itself, the row has no
// APPLY.  The tools whose picture reads at once are glyphs (icons.js), named by their words: the count of the edits
// held, ↶, REVERT and APPLY (in SELECT mode only while there are any).  A page that holds its wave edits hands the
// picture and the tools a source of the wave as edited so far (its working copy) and applies the list itself.
// pendingEdits({ key, frames, events: [{ at, fixed, added, bound }], least: { after, before, start } }) -> a wave's edits held until applied: its kinds of entry, each
// counting its changes (events the first, the wave's edits the second), count(), revert(), changed; keptPending(map, k, key, o) keeps one a place
// while its wave's key stays the same.
// snapSwitches() -> the snap switches as a store-like source for toggles (ui.js toggle) under the names 'Snap
// to zero crossings' and 'Snap to events', kept in the editor's storage.
// findLoopDialog(src, o) -> FIND LOOP…'s dialog: loops near o.around ([start, end], end the frame after the loop's
// last) with each end within a window of frames, searched by o.search(start, end, window) (a promise of [{ start, end,
// match (0-1000), beats }]); a loop heard by o.hear(loop) while its AUDITION is held (it returns a function that
// stops it; no AUDITION without it), taken by o.set(loop); o.tempo the wave's tempo (BPM, for the beats' words), o.title.

import { h, picture, live, signal, watchSignal, wheelStep, holdHandlers, choice } from './ui.js';
import { platform } from './platform.js';
import { view as views } from './view.js';
import { iconButton } from './icons.js';

// a picture's margins: the time axis under the lanes; the least frames in view
const L = 6, R = 6, T = 6, AXIS = 18, LEAST = 32;
// a marker's label's width a character, at its size; how near a marker an end snaps to it, in pixels
const LABEL_W = 6, SNAP_PX = 8;
// EVENTS mode: the strip of the events' tabs over the lanes, a tab's height; how far a tab is dragged before it moves
const STRIP = 16, TAB_H = 13, DRAG_PX = 4;
// an event edited (moved or added) and not yet applied drawn in this tone, one the wave has that was added in this
const EDITED = 'orange', PLAIN = 'white', QUIET = 'dim';

// frames interleaved (16-bit integers or floats from -1 to 1) as a source
export function pcmSource(pcm, channels, rate) {
	const ch = Math.max(1, channels), frames = Math.floor(pcm.length / ch), scale = pcm instanceof Int16Array ? 1 / 32768 : 1;
	const mix = (f) => { let s = 0; for (let c = 0; c < ch; c++) s += pcm[f * ch + c]; return s; };
	const zero = (at, radius = 4096) => {
		at = Math.max(0, Math.min(frames - 1, Math.round(at)));
		for (let d = 0; d <= radius; d++)
			for (const f of d ? [at - d, at + d] : [at]) {
				if (f < 0 || f >= frames)
					continue;
				const v = mix(f);
				if (v === 0)
					return f;
				for (const g of [f - 1, f + 1])
					if (g >= 0 && g < frames && Math.abs(g - at) <= d && (v < 0) !== (mix(g) < 0))
						return Math.abs(v) <= Math.abs(mix(g)) ? f : g;
			}
		return -1;
	};
	return { frames, rate, channels: ch, zero, peaks: (from, to, bins) => Array.from({ length: ch }, (_, c) => {
		const out = new Array(2 * bins).fill(0);
		for (let b = 0; b < bins; b++) {
			const a = Math.max(0, Math.floor(from + (to - from) * b / bins)), z = Math.min(frames, Math.max(a + 1, Math.floor(from + (to - from) * (b + 1) / bins)));
			let lo = 0, hi = 0;
			for (let f = a; f < z; f++) {
				const v = pcm[f * ch + c] * scale;
				if (f === a || v < lo)
					lo = v;
				if (f === a || v > hi)
					hi = v;
			}
			out[2 * b] = lo;
			out[2 * b + 1] = hi;
		}
		return out;
	}) };
}

// ------------------------------------------------------------------ the snap

// the snap switches, kept between runs of the editor
const SNAP_KEY = 'wave-snap';
export const waveSnap = (() => {
	let kept = null;
	try { kept = JSON.parse(platform.storage.get(SNAP_KEY) || 'null'); } catch { kept = null; }
	return { zero: kept ? !!kept.zero : true, events: kept ? !!kept.events : true, changed: signal() };
})();
const SNAPS = { 'Snap to zero crossings': 'zero', 'Snap to events': 'events' };
export function snapSwitches() {
	const fns = new Set();
	const param = (at, n) => { const name = typeof n === 'object' ? n.name : n; return { name, min: 0, max: 1, fmt: { text: (v) => (v ? 'on' : 'off') } }; };
	const key = (n) => SNAPS[typeof n === 'object' ? n.name : n];
	return {
		param, get: (at, n) => (waveSnap[key(n)] ? 1 : 0),
		set: (at, n, v) => {
			waveSnap[key(n)] = !!v;
			platform.storage.set(SNAP_KEY, JSON.stringify({ zero: waveSnap.zero, events: waveSnap.events }));
			fns.forEach((f) => f());
			waveSnap.changed.emit();
		},
		text: (at, n) => (waveSnap[key(n)] ? 'on' : 'off'), bind: (at, fn) => fns.add(fn), begin: () => {}, end: () => {},
	};
}
// a frame snapped as the switches say: to a marker within `near` frames, else to the nearest zero crossing
function snapped(src, f, markers, near) {
	if (waveSnap.events && markers && markers.length) {
		const m = markers.reduce((a, x) => (Math.abs(x.at - f) < Math.abs(a.at - f) ? x : a));
		if (Math.abs(m.at - f) <= near)
			return m.at;
	}
	if (waveSnap.zero && src.zero) {
		const z = src.zero(f);
		if (z >= 0)
			return z;
	}
	return f;
}

// ------------------------------------------------------------------ edits held until applied

// the picture's mode, kept while the editor runs: SELECT (a stretch of the wave) or EVENTS (the events' tabs)
export const waveMode = { events: false, changed: signal() };

// A wave's edits held until applied or dropped.  Each kind of entry counts its changes and drops them (revert); the
// page that applies them reads each kind.  Events are the first kind: the wave's own (o.events, those marked fixed
// never picked, moved or deleted) as they are edited, each { id, at, was (its frame in the wave, null for one added),
// fixed, added (the wave's, added before) }, and those picked (sel, ids).  An event added or moved lies at least
// o.least.after frames after the one before it (o.least.start after a fixed one at zero) and o.least.before frames
// before the next.  found(ats, model) puts the events a detector found in place of all but the fixed, its sensitivity
// kept (model) until undone or dropped.  o.frames the wave's length, o.key its identity.
// The wave's edits are the second: the page's entries in the order made (wave.list), each { word, reshapes (whether it
// moves the frames under the events: a cut, a trim) } and what the page needs to make it again, applied in turn by the page's apply.  The file's
// settings are the third: values kept with the wave that change none of its frames, each by its name (settings.held),
// a change each.  last() the latest held of the second and third kinds ({ word }), dropLast() drops it.
export function pendingEdits(o = {}) {
	const P = { key: o.key, frames: o.frames || 0, least: o.least, changed: signal(), kinds: [], seq: 0 };
	P.events = eventEdits(o.events || [], P);
	P.wave = waveEdits(P);
	P.settings = settingEdits(P);
	P.kinds.push(P.events, P.wave, P.settings);
	P.count = () => P.kinds.reduce((a, k) => a + k.count(), 0);
	P.revert = () => { P.kinds.forEach((k) => k.revert()); P.changed.emit(); };
	P.last = () => {
		const w = P.wave.list[P.wave.list.length - 1], s = P.settings.latest(), e = P.events.latest();
		const l = [['wave', w], ['settings', s], ['events', e]].filter(([, x]) => x).reduce((a, x) => (!a || x[1].seq > a[1].seq ? x : a), null);
		return l ? { kind: l[0], word: l[1].word } : null;
	};
	P.dropLast = () => {
		const l = P.last();
		if (l && l.kind === 'wave')
			P.wave.pop();
		else if (l && l.kind === 'events')
			P.events.undo();
		else if (l)
			P.settings.drop(P.settings.latest().name);
		return l;
	};
	return P;
}
// the edits held for place k of a map the page keeps, made anew where there are none or its wave's key changed
export function keptPending(map, k, key, o) {
	const P = map.get(k);
	if (P && P.key === key)
		return P;
	const fresh = pendingEdits({ ...o, key });
	map.set(k, fresh);
	return fresh;
}

// the wave's edits held, in the order made
function waveEdits(P) {
	const W = { list: [] };
	W.count = () => W.list.length;
	W.revert = () => { W.list = []; };
	W.add = (e) => { W.list.push({ ...e, seq: ++P.seq }); P.changed.emit(); };
	W.pop = () => { const e = W.list.pop(); P.changed.emit(); return e; };
	// whether one moves the wave's frames under its events (they are then found again)
	W.reshaped = () => W.list.some((e) => e.reshapes);
	return W;
}

// the file's settings held, by name: { value, word, seq }; one set back to the value the wave has is no longer held
function settingEdits(P) {
	const S = { held: new Map() };
	S.count = () => S.held.size;
	S.revert = () => { S.held.clear(); };
	S.get = (name) => (S.held.has(name) ? S.held.get(name).value : null);
	S.set = (name, value, was, word = name) => {
		if (value === was)
			S.held.delete(name);
		else
			S.held.set(name, { name, value, word, seq: ++P.seq });
		P.changed.emit();
	};
	S.drop = (name) => { S.held.delete(name); P.changed.emit(); };
	S.latest = () => [...S.held.values()].reduce((a, x) => (!a || x.seq > a.seq ? x : a), null);
	return S;
}

// (an event marked bound is fixed where the played region ends: bounds() moves them with a loop held)
function eventEdits(base, P) {
	let next = 0;
	const copy = (e) => ({ id: next++, at: e.at, was: e.at, fixed: !!e.fixed, listed: !!e.listed, added: !!e.added, bound: !!e.bound });
	const fresh = () => base.map(copy);
	const least = { after: 1, before: 1, start: 1, ...(P.least || {}) };
	// (model: the detector's sensitivity the events were last found at here, null for none)
	const E = { items: fresh(), sel: new Set(), least, steps: [], model: null };
	// the events as they were before each change held, the latest last: mark() before one, undo() puts the latest back
	E.mark = (word, items = E.items) => { E.steps.push({ seq: ++P.seq, word, items: items.map((x) => ({ ...x })), model: E.model }); };
	E.latest = () => E.steps[E.steps.length - 1] || null;
	E.undo = () => { const st = E.steps.pop(); if (st) { E.items = st.items; E.model = st.model; E.sel.clear(); P.changed.emit(); } return st; };
	// (a drag that moved events, let go: they were at `start` (by id) before it)
	E.moved = (start) => { if (E.items.some((x) => start.has(x.id) && start.get(x.id) !== x.at)) E.mark('the events’ move', E.items.map((x) => (start.has(x.id) ? { ...x, at: start.get(x.id) } : x))); };
	// the least frames after an event for one added
	E.after = (x) => (x.fixed && x.at <= 0 ? least.start : least.after);
	E.sorted = () => [...E.items].sort((a, b) => a.at - b.at);
	E.count = () => E.items.filter((x) => !x.bound && (x.was == null || x.at !== x.was)).length + base.filter((x) => !x.bound).length
		- E.items.filter((x) => !x.bound && x.was != null).length;
	E.revert = () => { E.items = fresh(); E.sel.clear(); E.steps = []; E.model = null; };
	// the events a detector found at frames `ats` at sensitivity `model` in place of all but the fixed, one step: whether
	// they differ from those held
	E.found = (ats, model) => {
		const fixed = E.items.filter((x) => x.fixed), mine = new Set(base.filter((x) => !x.fixed).map((x) => x.at));
		const now = E.items.filter((x) => !x.fixed).map((x) => x.at).sort((a, b) => a - b).join(' ');
		if (now === ats.filter((at) => !fixed.some((x) => x.at === at)).join(' '))
			return false;
		E.mark('the events found');
		E.items = [...fixed, ...ats.filter((at) => !fixed.some((x) => x.at === at)).map((at) => ({ id: next++, at, was: mine.has(at) ? at : null, fixed: false, added: false }))];
		E.model = model;
		E.sel.clear();
		P.changed.emit();
		return true;
	};
	// the bound events at frames `ats` (the played region's ends within the wave): the wave's own where it had them there
	E.bounds = (ats) => {
		const now = E.items.filter((x) => x.bound).map((x) => x.at).sort((a, b) => a - b).join(' ');
		if (now === [...ats].sort((a, b) => a - b).join(' '))
			return;
		E.items = [...E.items.filter((x) => !x.bound), ...ats.map((at) => copy(base.find((b) => b.bound && b.at === at) || { at, fixed: true, bound: true }))];
	};
	// the frames of the events the wave is to have, but those fixed
	E.frames = () => E.sorted().filter((x) => !x.fixed || x.listed).map((x) => Math.round(x.at));
	// where an event added at a frame goes: as far from the events about it as an added one must be (moved in from
	// either), at the zero crossing nearest it that is (zero(f), -1 for none) where one is given; null where the events
	// about it leave no room
	E.place = (at, zero = null) => {
		let p = null, q = null;
		for (const x of E.items) {
			if (x.at <= at && (!p || x.at > p.at))
				p = x;
			if (x.at > at && (!q || x.at < q.at))
				q = x;
		}
		const lo = p ? p.at + E.after(p) : 1, hi = q ? q.at - least.before : (P.frames || Infinity) - 1;
		if (lo > hi)
			return null;
		const f = Math.max(lo, Math.min(hi, Math.round(at))), z = zero ? zero(f) : -1;
		return z >= lo && z <= hi ? z : f;
	};
	// an event added at a frame (placed as E.place places it), picked alone: it, or null where there is no room
	E.add = (at, zero = null) => {
		at = E.place(at, zero);
		if (at == null)
			return null;
		const it = { id: next++, at, was: null, fixed: false, added: true };
		E.mark('the event added');
		E.items.push(it);
		E.sel = new Set([it.id]);
		P.changed.emit();
		return it;
	};
	// those picked removed: how many
	E.remove = () => {
		const n = E.items.filter((x) => E.sel.has(x.id) && !x.fixed).length;
		if (n)
			E.mark(n === 1 ? 'the event erased' : 'the events erased');
		E.items = E.items.filter((x) => !E.sel.has(x.id) || x.fixed);
		E.sel.clear();
		P.changed.emit();
		return n;
	};
	// every event but the fixed removed: how many
	E.clear = () => { E.sel = new Set(E.items.filter((x) => !x.fixed).map((x) => x.id)); return E.remove(); };
	E.pick = (ids) => { E.sel = new Set(ids); P.changed.emit(); };
	// why an event cannot be added: the distances
	E.tooNear = () => `an added event lies ${least.after} samples after the one before it and ${least.before} before the next at least`;
	return E;
}

// ------------------------------------------------------------------ the view

export function waveView() {
	return { from: 0, to: 0, sel: null, frames: 0, changed: signal() };
}
// the view on a source: the whole wave where it has not been shown before or was of another length
function fitted(src, v) {
	if (v.frames !== src.frames || v.to <= v.from) {
		Object.assign(v, { from: 0, to: src.frames, sel: null, frames: src.frames });
	}
	return v;
}
// the frames shown zoomed by k about frame `at`, kept within the wave
function zoom(src, v, k, at) {
	const span = Math.min(src.frames, Math.max(LEAST, (v.to - v.from) * k));
	let from = at - (at - v.from) * span / (v.to - v.from);
	from = Math.max(0, Math.min(src.frames - span, from));
	v.from = from;
	v.to = from + span;
	v.changed.emit();
}

// the frames shown moved by `by`, kept within the wave
function pan(src, v, by) {
	const span = v.to - v.from, from = Math.max(0, Math.min(src.frames - span, v.from + by));
	if (from === v.from)
		return;
	v.from = from;
	v.to = from + span;
	v.changed.emit();
}

const secs = (src, f) => f / src.rate;
// a normalized stretch's peak below full scale (the host's edit does it)
export const HEADROOM_DB = 0.3;
const timeText = (t) => `${t.toFixed(t < 10 ? 3 : 2)} s`;
// a step of the time axis giving about n ticks over a span of seconds
function tickStep(span, n) {
	const raw = span / n, p = Math.pow(10, Math.floor(Math.log10(raw)));
	return [1, 2, 5, 10].map((m) => m * p).find((s) => s >= raw) || 10 * p;
}

export function wavePicture(src, v, o = {}) {
	fitted(src, v);
	const W = o.w || 600, H = o.h || 200;
	const lanes = src.channels;
	const xOf = (f) => L + (f - v.from) / (v.to - v.from) * (W - L - R);
	const frameAt = (x) => Math.max(0, Math.min(src.frames, v.from + (x - L) / (W - L - R) * (v.to - v.from)));
	// EVENTS mode where the page edits events: the strip of their tabs over the lanes
	const ev = o.events || null;
	const evOn = () => !!ev && waveMode.events;
	// (a held edit that changes the frames: no tabs, the events found again at APPLY)
	const reshaped = () => !!ev && !!ev.set.wave && ev.set.wave.reshaped();
	const E = () => ev.set.events;
	// the events' tabs as drawn: { it, n (its number), x, w, fixed }
	const tabs = () => E().sorted().map((it, i) => {
		const label = String(i + 1), x = xOf(it.at);
		return { it, n: i + 1, label, x, w: Math.max(14, label.length * LABEL_W + 6) };
	});
	// the tab under the pointer (the nearest of those it is on), never a fixed one
	const tabAt = (x, y) => {
		if (y < T || y > T + STRIP)
			return null;
		let best = null;
		for (const t of tabs())
			if (!t.it.fixed && Math.abs(t.x - x) <= t.w / 2 && (!best || Math.abs(t.x - x) < Math.abs(best.x - x)))
				best = t;
		return best;
	};
	// the zero crossing nearest a frame where the switch is on (for E.place)
	const zeroSnap = () => (waveSnap.zero && src.zero ? src.zero : null);
	const evSnap = (f) => {
		if (waveSnap.zero && src.zero) {
			const z = src.zero(f);
			if (z >= 0)
				return z;
		}
		return f;
	};
	// a drag of the events picked: their frames at the press, how far they may go each way, whether it has moved; whether
	// the last press was on the wave (not on a tab), which a double-click needs
	let drag = null, onWave = false;
	const dragFrom = (t, e) => {
		const S = E(), sorted = S.sorted(), start = new Map();
		let lo = -Infinity, hi = Infinity;
		sorted.forEach((it, i) => {
			if (!S.sel.has(it.id))
				return;
			start.set(it.id, it.at);
			let p = i - 1, q = i + 1;
			while (p >= 0 && S.sel.has(sorted[p].id))
				p--;
			while (q < sorted.length && S.sel.has(sorted[q].id))
				q++;
			lo = Math.max(lo, p >= 0 ? sorted[p].at + S.after(sorted[p]) - it.at : 1 - it.at);
			hi = Math.min(hi, q < sorted.length ? sorted[q].at - S.least.before - it.at : src.frames - 1 - it.at);
			// (those picked side by side move as added ones: as far apart as those must be)
			if (i + 1 < sorted.length && S.sel.has(sorted[i + 1].id) && sorted[i + 1].at - it.at < Math.max(S.least.after, S.least.before))
				lo = Infinity;
		});
		return { id: t.it.id, x0: e.x, start, lo, hi, moved: false, cancelled: false };
	};
	const dragTo = (e) => {
		const d0 = drag.start.get(drag.id), clamp = (d) => Math.max(drag.lo, Math.min(drag.hi, d));
		let d = clamp(Math.round(frameAt(e.x) - frameAt(drag.x0)));
		const z = Math.round(evSnap(d0 + d)) - d0;
		if (z >= drag.lo && z <= drag.hi)
			d = z;
		for (const it of E().items)
			if (drag.start.has(it.id))
				it.at = drag.start.get(it.id) + d;
		ev.set.changed.emit();
	};
	// the keys while the picture has them, in EVENTS mode: Delete or Backspace removes those picked, Escape puts a drag back
	const keys = (k) => {
		if (!evOn() || reshaped())
			return false;
		if (k.key === 'Escape' && drag && drag.moved && !drag.cancelled) {
			for (const it of E().items)
				if (drag.start.has(it.id))
					it.at = drag.start.get(it.id);
			drag.cancelled = true;
			ev.set.changed.emit();
			return true;
		}
		if ((k.key === 'Delete' || k.key === 'Backspace') && E().sel.size && !(ev.why && ev.why())) {
			const n = E().remove();
			if (ev.say)
				ev.say(`${n} event${n === 1 ? '' : 's'} erased; APPLY encodes the wave again without them.`);
			return true;
		}
		return false;
	};
	const evDown = (e) => {
		if (e.keys)
			e.keys(keys);
		drag = null;
		if (reshaped())
			return true;
		const S = E(), t = tabAt(e.x, e.y);
		onWave = !t;
		if (!t) {
			if (S.sel.size)
				S.pick([]);
			return true;
		}
		if (e.shiftKey || e.ctrlKey) {
			const sel = new Set(S.sel);
			if (sel.has(t.it.id))
				sel.delete(t.it.id);
			else
				sel.add(t.it.id);
			S.pick(sel);
			return true;
		}
		// (a tab moves only where it was picked before the press)
		if (!S.sel.has(t.it.id)) {
			S.pick([t.it.id]);
			return true;
		}
		if (ev.move !== false && !(ev.why && ev.why()))
			drag = dragFrom(t, e);
		if (drag && drag.lo > drag.hi) {
			drag.cancelled = true;
			if (ev.say)
				ev.say(`No room to move ${S.sel.size === 1 ? 'it' : 'them'}: ${E().tooNear()}.`);
		}
		return true;
	};
	const evMove = (e) => {
		if (!drag || drag.cancelled)
			return;
		if (!drag.moved && Math.abs(e.x - drag.x0) <= DRAG_PX)
			return;
		drag.moved = true;
		dragTo(e);
	};
	const evUp = () => {
		// (a press on one of several picked, let go where it was, picks it alone)
		if (drag && !drag.moved && E().sel.size > 1)
			E().pick([drag.id]);
		else if (drag && drag.moved) {
			if (!drag.cancelled)
				E().moved(drag.start);
			ev.set.changed.emit();
		}
		drag = null;
	};
	// a press on the time axis pans; one on a selection's end moves that end; else a press starts a selection, and one
	// let go where it was pressed clears it
	let anchor = null, moved = false, panning = null;
	const onAxis = (y) => y >= H - AXIS;
	const endAt = (x) => {
		if (!v.sel)
			return -1;
		const a = Math.abs(x - xOf(v.sel[0])), z = Math.abs(x - xOf(v.sel[1]));
		return Math.min(a, z) > SNAP_PX / 2 + 1 ? -1 : z < a ? 1 : 0;
	};
	const on = {
		down: (e) => {
			if (onAxis(e.y)) {
				panning = { x0: e.x, from: v.from };
				return true;
			}
			if (evOn())
				return evDown(e);
			const k = endAt(e.x);
			anchor = k < 0 ? frameAt(e.x) : v.sel[1 - k];
			moved = k >= 0;
			return true;
		},
		move: (e) => {
			if (panning) {
				pan(src, v, panning.from - (e.x - panning.x0) * (v.to - v.from) / (W - L - R) - v.from);
				return;
			}
			if (evOn())
				return evMove(e);
			if (anchor == null)
				return;
			const f = frameAt(e.x);
			if (Math.abs(e.dx) > 2)
				moved = true;
			if (moved) {
				const near = SNAP_PX * (v.to - v.from) / (W - L - R), a = snapped(src, Math.min(anchor, f), o.markers, near), z = snapped(src, Math.max(anchor, f), o.markers, near);
				v.sel = z > a ? [a, z] : [Math.min(anchor, f), Math.max(anchor, f)];
				v.changed.emit();
			}
		},
		up: () => {
			if (panning) {
				panning = null;
				return;
			}
			if (evOn())
				return evUp();
			if (anchor != null && !moved && v.sel) {
				v.sel = null;
				v.changed.emit();
			}
			anchor = null;
		},
		wheel: (e) => {
			const dx = e.deltaX || 0, dy = e.deltaY || 0, across = Math.abs(dx) > Math.abs(dy) ? dx : e.shiftKey ? dy : 0;
			if (across) {
				pan(src, v, Math.max(-3, Math.min(3, across)) * 0.1 * (v.to - v.from));
				return true;
			}
			const s = wheelStep(e);
			if (!s)
				return false;
			zoom(src, v, s > 0 ? 0.8 : 1.25, frameAt(e.x));
			return true;
		},
	};
	// a double-click on the wave in EVENTS mode adds an event there
	if (ev)
		on.dblclick = (e) => {
			if (!evOn() || reshaped() || (ev.why && ev.why()) || !onWave || tabAt(e.x, e.y))
				return;
			const it = E().add(frameAt(e.x), zeroSnap());
			if (ev.say)
				ev.say(it ? `Event added at ${timeText(secs(src, it.at))}; APPLY encodes the wave again with it.` : `No room for an event there: ${E().tooNear()}.`);
		};
	const base = ev ? [watchSignal(v.changed), watchSignal(waveMode.changed), watchSignal(ev.set.changed)] : watchSignal(v.changed);
	// (a source that fills in as it arrives drawn again as it does)
	const watch = src.changed ? [base, watchSignal(src.changed)].flat() : base;
	return picture({ w: W, h: H, cls: 'wavepic', watch, on, draw: (g) => {
		const top = evOn() ? T + STRIP : T, laneH = (H - top - AXIS) / lanes;
		const bins = Math.max(1, Math.floor(W - L - R));
		const peaks = src.peaks(v.from, v.to, bins);
		const loop = o.loop && o.loop.end > o.loop.start ? o.loop : null;
		// the loop under the wave, its ends flagged
		if (loop) {
			const a = Math.max(L, xOf(loop.start)), z = Math.min(W - R, xOf(loop.end));
			if (z > a)
				g.rect(a, top, z - a, H - top - AXIS, { fill: 'green', opacity: loop.on ? 0.1 : 0.04 });
		}
		for (let c = 0; c < lanes; c++) {
			const mid = top + laneH * (c + 0.5), amp = laneH / 2 - 2, P = peaks[c] || [];
			g.line(L, mid, W - R, mid, { stroke: 'line' });
			const d = [];
			for (let b = 0; b < bins; b++) {
				const x = (L + b + 0.5).toFixed(1), y1 = mid - (P[2 * b + 1] || 0) * amp, y0 = mid - (P[2 * b] || 0) * amp;
				d.push(`M${x},${y1.toFixed(1)} L${x},${Math.max(y0, y1 + 0.6).toFixed(1)}`);
			}
			g.path(d.join(' '), { fill: 'none', stroke: 'accent', width: 1 });
			if (lanes > 1)
				g.text(L + 4, top + laneH * c + 12, c ? 'R' : 'L', { size: 9, fill: 'dim' });
		}
		if (loop)
			[[loop.start, 'LOOP', 'start'], [loop.end, 'END', 'end']].forEach(([f, t, anchorAt]) => {
				const x = xOf(f), tone = loop.held ? EDITED : 'green';
				if (x < L - 1 || x > W - R + 1)
					return;
				g.line(x, top, x, H - AXIS, { stroke: tone, width: 1.5, opacity: loop.on ? 1 : 0.5 });
				const tw = t.length * 6.5 + 8, bx = anchorAt === 'start' ? x : x - tw;
				g.rect(bx, top, tw, 13, { fill: tone, opacity: loop.on ? 1 : 0.5 });
				g.text(bx + 4, top + 10, t, { size: 9, fill: '#000000' });
			});
		if (evOn() && reshaped()) {
			g.rect(L, T, W - L - R, STRIP - 2, { fill: 'pane2', rx: 2 });
			g.text(L + 6, T + 10, 'The events are found again at APPLY', { size: 9, fill: QUIET });
		} else if (evOn())
			drawTabs(g, top);
		else {
			// the markers by place, each label after its line where it has room, else before it, else none
			let room = L;
			(o.markers || []).map((m) => ({ ...m, x: xOf(m.at) })).sort((a, b) => a.x - b.x).forEach((m) => {
				const x = m.x;
				if (x < L || x > W - R)
					return;
				g.line(x, T, x, H - AXIS, { stroke: QUIET, dash: '2,3' });
				g.path(`M${x - 4},${H - AXIS} L${x + 4},${H - AXIS} L${x},${H - AXIS - 7} Z`, { fill: QUIET, stroke: 'none' });
				if (!m.label)
					return;
				const tw = m.label.length * LABEL_W;
				const at = x + 3 >= room && x + 3 + tw <= W - R ? x + 3 : x - 3 - tw >= room ? x - 3 - tw : null;
				if (at == null)
					return;
				g.text(at, H - AXIS - 9, m.label, { size: 9, fill: QUIET });
				room = at + tw + 3;
			});
		}
		if (v.sel) {
			// (in EVENTS mode drawn dim, kept for SELECT)
			const dim = evOn() ? 0.5 : 1;
			const a = Math.max(L, xOf(v.sel[0])), z = Math.min(W - R, xOf(v.sel[1]));
			if (z > a) {
				g.rect(a, top, z - a, H - top - AXIS, { fill: 'white', opacity: 0.1 * dim });
				g.line(a, top, a, H - AXIS, { stroke: 'white', opacity: 0.6 * dim });
				g.line(z, top, z, H - AXIS, { stroke: 'white', opacity: 0.6 * dim });
			}
			if (o.selText && !evOn()) {
				const t = `${timeText(secs(src, v.sel[0]))} – ${timeText(secs(src, v.sel[1]))} · ${Math.round(v.sel[1] - v.sel[0])} samples`;
				g.text(Math.max(L + 4, Math.min(W - R - t.length * 5.6 - 4, (a + z) / 2 - t.length * 2.8)), T + 24, t, { size: 10, fill: 'white' });
			}
		}
		// the time axis
		const t0 = secs(src, v.from), t1 = secs(src, v.to), step = tickStep(t1 - t0, Math.max(2, Math.floor((W - L - R) / 110)));
		const dec = Math.max(0, -Math.floor(Math.log10(step) + 1e-9));
		g.line(L, H - AXIS, W - R, H - AXIS, { stroke: 'line2' });
		for (let t = Math.ceil(t0 / step) * step; t <= t1 + 1e-9; t += step) {
			const x = xOf(t * src.rate);
			g.line(x, H - AXIS, x, H - AXIS + 4, { stroke: 'dim' });
			g.text(Math.min(W - R - 30, x + 3), H - 4, `${t.toFixed(dec)} s`, { size: 9, fill: 'dim' });
		}
		g.rect(0, 0, W, H - AXIS, { fill: '#00000000', cursor: 'crosshair' });
		g.rect(0, H - AXIS, W, AXIS, { fill: '#00000000', cursor: 'grab' });
		if (v.sel && !evOn())
			v.sel.forEach((f) => {
				const x = xOf(f);
				if (x >= L - 1 && x <= W - R + 1)
					g.rect(x - SNAP_PX / 2, top, SNAP_PX, H - top - AXIS, { fill: '#00000000', cursor: 'ew-resize' });
			});
	} });
	// the events' tabs in their strip, each line down through the lanes: the wave's own orange, those moved or added in
	// a second tone, those picked filled; a fixed one dim, with no number; the one dragged shows its time
	function drawTabs(g, top) {
		g.rect(L, T, W - L - R, STRIP - 2, { fill: 'pane2', rx: 2 });
		const S = E();
		// while a drag moves events, where they may not go: about each of the others
		if (drag && drag.moved && !drag.cancelled)
			for (const it of S.items)
				if (!drag.start.has(it.id)) {
					const a = Math.max(L, xOf(it.at - S.least.before)), z = Math.min(W - R, xOf(it.at + S.after(it)));
					if (z > a)
						g.rect(a, top, z - a, H - top - AXIS, { fill: 'red', opacity: 0.07 });
				}
		// (those picked over the others, the one dragged over all)
		const rank = (t) => (drag && drag.id === t.it.id ? 2 : S.sel.has(t.it.id) ? 1 : 0);
		for (const t of tabs().sort((a, b) => rank(a) - rank(b))) {
			const x = t.x;
			if (x < L - 1 || x > W - R + 1)
				continue;
			const it = t.it, picked = S.sel.has(it.id), tone = it.fixed ? 'faint' : it.was == null || it.at !== it.was ? EDITED : PLAIN;
			g.line(x, top, x, H - AXIS, { stroke: tone, width: picked ? 1.5 : 1, ...(picked ? {} : { dash: '2,3' }) });
			const label = it.fixed ? '' : drag && drag.moved && !drag.cancelled && drag.id === it.id ? `${t.n} · ${timeText(secs(src, it.at))}` : t.label;
			const w = it.fixed ? 8 : Math.max(t.w, label.length * LABEL_W + 6), bx = Math.max(L, Math.min(W - R - w, x - w / 2));
			g.rect(bx, T + 1, w, TAB_H, { fill: picked ? tone : it.fixed ? 'faint' : 'well', stroke: tone, width: 1, rx: 2, opacity: it.fixed ? 0.6 : 1 });
			if (label)
				g.text(bx + w / 2, T + 11, label, { size: 9, fill: picked ? '#000000' : tone, anchor: 'middle' });
		}
	}
}

// a button's title: the action named, then what it does or why it cannot ('Cut: removes the selection')
const titled = (name, text) => `${name}: ${text.charAt(0).toLowerCase()}${text.slice(1)}`;
const stopped = (fn) => (e) => { if (e && e.stopPropagation) e.stopPropagation(); fn(); };
// a tool's button: a glyph where one reads at once (named for scripts by its word), else its word
const tool = (glyph, word, name, text, why, run, attrs = {}) => {
	const at = { ...attrs, title: titled(name, why || text), disabled: !!why, onclick: stopped(() => { if (!why) run(); }) };
	return glyph ? iconButton(glyph, word, at) : h('button', at, word);
};

export function waveTools(src, v, o = {}) {
	fitted(src, v);
	const mid = () => (v.from + v.to) / 2;
	let stop = null;
	const hear = () => {
		const s = o.audition(v.sel ? v.sel[0] : 0, v.sel ? v.sel[1] : src.frames);
		stop = typeof s === 'function' ? s : null;
	};
	const unhear = () => { if (stop) { const s = stop; stop = null; s(); } };
	const E = o.edit || {};
	const busy = () => !!(E.busy && E.busy());
	// an edit's button: disabled without a selection where it needs one, while an edit runs, or where the wave is not to
	// be changed (E.readOnly, the reason; `looks` an edit that changes nothing)
	const edit = (glyph, word, name, run, text, needs, looks = false) => (run ? live(watchSignal(v.changed), () => {
		const why = busy() ? 'An edit is under way' : E.readOnly && !looks ? E.readOnly : needs && !v.sel ? 'Select a stretch of the wave first' : null;
		return tool(glyph, word, name, text, why, () => run(...(v.sel ? v.sel.map(Math.round) : [0, 0])));
	}) : null);
	const auditionBtn = () => (o.audition ? live(watchSignal(v.changed), () => iconButton('play', '▶', { class: 'play', title: titled('Play', v.sel ? 'Plays the selection while held' : 'Plays the wave while held'),
		onclick: (e) => { if (e && e.stopPropagation) e.stopPropagation(); }, ...holdHandlers(hear, unhear) })) : null);
	const zooms = () => [tool('zoom-out', '−', 'Zoom out', 'Shows more of the wave', null, () => zoom(src, v, 2, mid())),
		tool('zoom-in', '+', 'Zoom in', 'Shows less of the wave, larger', null, () => zoom(src, v, 0.5, v.sel ? (v.sel[0] + v.sel[1]) / 2 : mid())),
		tool('fit', 'FIT', 'Fit', 'Shows the whole wave', null, () => { v.from = 0; v.to = src.frames; v.changed.emit(); })];
	const selectEdits = () => [edit('cut', 'CUT', 'Cut', E.cut, 'Removes the selection', true),
		edit('trim', 'TRIM', 'Trim', E.trim, 'Keeps the selection alone', true),
		edit(null, 'NORMALIZE', 'Normalize', E.normalize, `The selection, else the whole wave, to ${HEADROOM_DB} dB below full scale`, false),
		edit(null, 'SET LOOP', 'Set loop', E.setLoop, 'The loop takes the selection', true),
		edit(null, 'FIND LOOP…', 'Find loop', E.findLoop && (() => E.findLoop(v.sel)), 'Loops near the selection, else near the loop, whose join is smooth', false, true),
		// (a back end's own operations, each with its dialog: o.ops [{ word, name, text, needs (a selection), run(from, to) }])
		...(o.ops || []).map((x) => edit(null, x.word, x.name, x.run, x.text, !!x.needs))];
	if (!o.events)
		// (with the edits the row has no room for the times: the picture shows the selection's)
		return [o.edit ? null : live(watchSignal(v.changed), () => h('span', { class: 'wsel' }, v.sel ? `Selection ${timeText(secs(src, v.sel[0]))} – ${timeText(secs(src, v.sel[1]))}`
			: `${timeText(secs(src, v.from))} – ${timeText(secs(src, v.to))}`)),
		...selectEdits(), ...pendingTools(o.pending), auditionBtn(), ...zooms()];
	const tools = [h('div', { class: 'tg' }, live(watchSignal(waveMode.changed), () => h('div', { class: 'tg' }, waveMode.events ? eventTools(src, v, o) : selectEdits())),
		...pendingTools(o.pending), ...zooms())];
	// the mode's switch and the play button lead the row, at the picture's left
	tools.lead = h('div', { class: 'tg wlead' }, modeSwitch(), snapTools(), auditionBtn());
	return tools;
}

// the snap switches as glyphs, lit while on
function snapTools() {
	const S = snapSwitches();
	const one = (glyph, word, name, text) => live(watchSignal(waveSnap.changed), () => {
		const lit = !!S.get(null, name);
		return iconButton(glyph, word, { class: lit ? 'on' : null, title: `${name}: ${lit ? 'on' : 'off'}; ${text}`, onclick: stopped(() => S.set(null, name, lit ? 0 : 1)) });
	});
	return h('div', { class: 'tg' }, one('snap-zero', 'ZERO SNAP', 'Snap to zero crossings', 'a selection’s ends and events moved go to the nearest'),
		one('snap-event', 'EVENT SNAP', 'Snap to events', 'a selection’s ends go to an event near them'));
}

// SELECT or EVENTS: the picture's mode (a switch of a store of its own, at a place of no block)
const MODE_AT = { base: -1, id: 'wave-mode' };
function modeSwitch() {
	const labels = ['SELECT', 'EVENTS'];
	const M = {
		param: () => ({ name: 'Picture mode', min: 0, max: 1, fmt: { labels, text: (x) => labels[x] } }),
		get: () => (waveMode.events ? 1 : 0), text: () => labels[waveMode.events ? 1 : 0],
		bind: (at, fn) => waveMode.changed.on(fn), begin: () => {}, end: () => {},
		set: (at, p, x) => { if (!!x !== waveMode.events) { waveMode.events = !!x; waveMode.changed.emit(); } },
	};
	return choice(M, MODE_AT, 'Picture mode', { label: '', cols: 2 });
}

// EVENTS mode's tools: ADD, DELETE, CLEAR ALL
function eventTools(src, v, o) {
	const ev = o.events, P = ev.set, E = P.events;
	return live(watchSignal(P.changed), () => {
		const why = (P.wave && P.wave.reshaped() ? 'The events are found again at APPLY: a held edit moves the wave under them' : null) || (ev.why ? ev.why() : null);
		const say = (t) => ev.say && ev.say(t);
		const plural = (n) => `${n} event${n === 1 ? '' : 's'}`;
		const add = () => {
			const it = E.add((v.from + v.to) / 2, waveSnap.zero && src.zero ? src.zero : null);
			say(it ? `Event added at ${timeText(secs(src, it.at))}; APPLY encodes the wave again with it.` : `No room for an event at the middle of the view: ${E.tooNear()}.`);
		};
		const del = () => say(`${plural(E.remove())} erased; APPLY encodes the wave again without them.`);
		const clear = () => say(`${plural(E.clear())} erased; APPLY encodes the wave again without them.`);
		const any = E.items.some((x) => !x.fixed);
		return h('div', { class: 'tg' },
			tool('event-add', 'ADD', 'Add event', 'An event at the middle of the view: it divides the phrase where it plays by events; the sound’s analysis stays', why, add),
			tool('event-delete', 'DELETE', 'Delete events', 'Erases the events picked, as if never found: the sound is analysed without them', why || (E.sel.size ? null : 'Pick an event’s tab first'), del),
			tool(null, 'CLEAR ALL', 'Clear all', 'Erases every event', why || (any ? null : 'No events to erase'), clear));
	});
}

// the edits held: their count, ↶, REVERT and APPLY
function pendingTools(pd) {
	if (!pd)
		return [];
	const P = pd.set;
	// (in SELECT mode only while there are changes)
	return [live([watchSignal(P.changed), watchSignal(waveMode.changed), ...(pd.changed ? [watchSignal(pd.changed)] : [])], () => {
		const n = P.count(), why = n ? pd.why && pd.why() : 'Nothing to apply', last = P.last(), busy = pd.busy ? pd.busy() : null;
		if (!n && !waveMode.events)
			return h('div', { class: 'tg' });
		return h('div', { class: 'tg' }, n ? h('span', { class: 'wsel' }, `${n} change${n === 1 ? '' : 's'}`) : null,
			pd.undo && last ? tool('undo', '↶', 'Undo edit', `Drops the last edit held, ${last.word}`, busy, pd.undo) : null,
			tool(null, 'REVERT', 'Revert', 'Drops the changes', busy || (n ? null : 'Nothing to drop'), () => (pd.revert ? pd.revert() : P.revert())),
			pd.apply ? tool(null, 'APPLY', 'Apply', pd.title || 'The changes made', why, () => pd.apply(), { class: 'warm' }) : null);
	})];
}

// ------------------------------------------------------------------ FIND LOOP…

const grouped = (n) => String(Math.round(n)).replace(/\B(?=(\d{3})+(?!\d))/g, ' ');

export function findLoopDialog(src, o) {
	const X = { window: 2000, found: null, searching: false, error: '', pick: 0, alive: true };
	const [s0, e0] = o.around;
	const search = async () => {
		X.searching = true;
		X.error = '';
		X.found = null;
		d.update();
		const got = await o.search(s0, e0, X.window);
		X.searching = false;
		if (!X.alive)
			return;
		if (typeof got === 'string')
			X.error = got;
		else {
			X.found = got || [];
			X.pick = 0;
		}
		d.update();
	};
	let stop = null;
	const hear = (c) => { const s = o.hear(c); stop = typeof s === 'function' ? s : null; };
	const unhear = () => { if (stop) { const s = stop; stop = null; s(); } };
	const beatsText = (c) => (c.beats && o.tempo ? ` · ${c.beats} beat${c.beats === 1 ? '' : 's'} at ${o.tempo.toFixed(2)}` : '');
	const row = (c, i) => h('div', { class: `offer choose${X.pick === i ? ' on' : ''}`, key: `c${c.start}-${c.end}`, onclick: () => { X.pick = i; d.update(); } },
		h('span', { class: 'pill' }, String(i + 1)),
		h('div', { class: 'what' }, `Start ${grouped(c.start)} · End ${grouped(c.end)}`,
			h('small', {}, `match ${Math.round(c.match / 10)}% · ${grouped(c.end - c.start)} samples · ${(c.end - c.start) / src.rate < 10 ? ((c.end - c.start) / src.rate).toFixed(3) : ((c.end - c.start) / src.rate).toFixed(2)} s${beatsText(c)}`)),
		o.hear ? h('button', { title: 'Plays the loop going round while held', onclick: (e) => { if (e && e.stopPropagation) e.stopPropagation(); }, ...holdHandlers(() => hear(c), unhear) }, 'AUDITION') : null);
	const build = () => [h('h3', {}, o.title || 'Find loop'),
		h('div', { class: 'via' }, 'Around ', h('b', {}, `start ${grouped(s0)} · end ${grouped(e0)}`), ', within'),
		h('div', { class: 'grid' }, h('input', { type: 'text', value: String(X.window), spellcheck: 'false', title: 'How far each end may move, in samples', style: { width: '64px' },
			oninput: (e) => { const n = parseInt(e.value, 10); if (n >= 16 && n <= 100000) X.window = n; } }),
		h('span', { style: { flex: 1 } }, `samples of each end${o.tempo ? '; lengths that keep the tempo first' : ''}`),
		h('button', { disabled: X.searching, title: 'Search again within that many samples', onclick: search }, 'SEARCH')),
		X.searching ? h('p', { class: 'hint' }, 'Searching…') : X.error ? h('p', { class: 'hint warn' }, `Not searched: ${X.error}.`)
			: X.found && !X.found.length ? h('p', { class: 'hint' }, 'No loop found there.') : null,
		...(X.found || []).map(row),
		h('div', { class: 'grid' }, h('span', { style: { flex: 1 } }),
			h('button', { onclick: () => d.close() }, 'CANCEL'),
			h('button', { class: 'cool', disabled: !X.found || !X.found.length, onclick: () => { const c = X.found[X.pick]; d.close(); o.set(c); } }, 'SET LOOP'))];
	const d = views.dialog(build, { cls: 'mediadlg samplesdlg loopdlg', onClose: () => { X.alive = false; unhear(); } });
	search();
	return d;
}
