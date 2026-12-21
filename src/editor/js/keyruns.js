// A sampler patch's keys as runs of what they play, over a key strip: a lane a kind of
// thing a key plays (a partial; a first and a second tone), a run the keys side by side that play the same one.  No
// machine's knowledge here: a machine's page describes its lanes and hands them over.
//
// A lane: { name(k) the parameter that says what key k plays, also(k) the parameters a key takes along with it where
// it takes a run's (how it is assigned; none: nothing), none the value of a key that plays nothing (undefined: every
// key plays something, so the runs cover the keys and only the edges between them move), label(v) a run's words
// (short(v) those of a run too narrow for them), colors [two, alternate runs'], dim() whether it is not heard now
// (drawn faint), match what tells its parameters' names }.  Where a key is not a parameter of the patch's leaf (a
// leaf of its own), the lane says how its keys are reached instead of name, also and match: get(k), set(k, v),
// snap(k) what a key takes along as it is now and put(k, snap) that given to a key, watch what the strip is drawn
// again for.

import { watchStore, heldNote } from './ui.js';
import { keyStrip, drawKeys } from './strips.js';
import { noteName } from './map.js';

// the runs of a lane's keys lo to hi: [{ lo, hi, v }], the keys that play nothing left out
export function runsOf(S, P, lane, lo, hi) {
	const out = [], get = lane.get || ((k) => S.get(P, lane.name(k)));
	for (let k = lo; k <= hi; k++) {
		const v = get(k), last = out[out.length - 1];
		if (lane.none !== undefined && v === lane.none)
			continue;
		if (last && last.v === v && last.hi === k - 1)
			last.hi = k;
		else
			out.push({ lo: k, hi: k, v });
	}
	return out;
}
export const runAt = (runs, key) => runs.find((r) => key >= r.lo && key <= r.hi) || null;
export const runPos = (r) => (r.lo === r.hi ? noteName(r.lo) : `${noteName(r.lo)}–${noteName(r.hi)}`);

// a key of the strip or an item of a list heard while the pointer holds it, wherever it is let go
let held = null;
export function heldKeys(ctx) {
	if (!held) {
		held = heldNote(ctx.midi);
		const doc = globalThis.document;
		if (doc && doc.addEventListener)
			['pointerup', 'pointercancel'].forEach((t) => doc.addEventListener(t, () => held.release(), true));
	}
	return held;
}

// The key strip of a patch's lanes.  A run's end is dragged: the keys it takes play its value, the keys it leaves
// nothing; where two runs touch the edge pulls the run on the side pressed away, and with shift moves both (on a lane
// whose keys all play something, always both).  Keys that play nothing take a value chosen on a click (o.fill); a
// run clicked opens what it plays (o.go(key, lane)); a short click plays nothing, a press held sounds the key until
// it is let go.  o:
//   S, P        the store and the patch's leaf; lo, hi its keys; lanes [lane...], the first nearest the keys
//   cur         { key, lane } chosen (its run outlined; a key pressed chooses it), or null on the patch's own page
//               (own: a press on the keys is heard alone)
//   fill(e, lane, lo, hi, give)  a value chosen for keys that play nothing, give(v) setting them
//   go(key, lane), channel() the channel a held key sounds on, ctx (its MIDI), at (where the strip is), picAttrs,
//   over (the tone page's carrying), moved(lane, v) told once an end is let go (v what the chosen key played
//               as it was pressed)
// One lane is 76 px high, the strip's height; two lanes 96.
const RH1 = 30, RH2 = 20;
export function runStrip(o) {
	const S = o.S, P = o.P, LO = o.lo, HI = o.hi, lanes = o.lanes, n = lanes.length;
	const RH = n > 1 ? RH2 : RH1, KY = n * (RH + 2), H = n > 1 ? 96 : 76, cur = o.cur;
	const laneY = (i) => (n - 1 - i) * (RH + 2);
	const runs = (i) => runsOf(S, P, lanes[i], LO, HI);
	const also = (L, k) => (L.also ? L.also(k) : []);
	// a lane's keys: what one plays, that set, what it takes along as it is, that given to a key
	const get = (L, k) => (L.get ? L.get(k) : S.get(P, L.name(k)));
	const set = (L, k, v) => (L.set ? L.set(k, v) : S.set(P, L.name(k), v));
	const snap = (L, k) => (L.snap ? L.snap(k) : also(L, k).map((x) => S.get(P, x)));
	const put = (L, k, was) => (L.put ? L.put(k, was) : also(L, k).forEach((q, j) => S.set(P, q, was[j])));
	// what the chosen key played as a gesture began, told to o.moved as it ends
	const shownNow = () => (cur ? (runAt(runs(cur.lane), cur.key) || {}).v : null);
	let shown = null;
	const ended = (li) => { S.end(); if (o.moved) o.moved(li, shown); };
	// the edge between runs i - 1 and i of a lane moved: both
	const drag = (li, i) => {
		const L = lanes[li];
		let was = null;
		return {
			down: () => { const r = runs(li); was = { a: r[i - 1], b: r[i] }; shown = shownNow(); S.begin(); return true; },
			move: (e) => {
				if (!was || !e.cw)
					return;
				const k = Math.max(was.a.lo + 1, Math.min(was.b.hi, e.from + Math.round(e.x / e.cw)));
				for (let x = was.a.lo + 1; x <= was.b.hi; x++) {
					const from = x < k ? was.a.lo : was.b.hi;
					if (get(L, x) !== get(L, from)) {
						put(L, x, snap(L, from));
						set(L, x, get(L, from));
					}
				}
			},
			up: () => { was = null; ended(li); },
		};
	};
	// an end of run i (or, of two that touch, one of them alone): it moves between min and max, the keys it leaves
	// playing nothing, the keys it takes playing the run's value and taking what goes with it from the key at that end
	const free = (li, i, low, min, max) => {
		const L = lanes[li];
		let was = null;
		return {
			down: () => { const r = runs(li)[i]; was = { r, how: snap(L, low ? r.lo : r.hi) }; shown = shownNow(); S.begin(); return true; },
			move: (e) => {
				if (!was || !e.cw)
					return;
				const edge = e.from + Math.round(e.x / e.cw), k = Math.max(min, Math.min(max, low ? edge : edge - 1)), r = was.r;
				for (let x = Math.min(min, r.lo); x <= Math.max(max, r.hi); x++) {
					const inside = low ? x >= k && x <= r.hi : x >= r.lo && x <= k;
					if (inside && get(L, x) !== r.v)
						put(L, x, was.how);
					if (get(L, x) !== (inside ? r.v : L.none))
						set(L, x, inside ? r.v : L.none);
				}
			},
			up: () => { was = null; ended(li); },
		};
	};
	return keyStrip({ H, min: 14, lo: LO, hi: HI, focus: cur ? cur.key : 60, at: o.at, cls: 'runs', picAttrs: o.picAttrs, over: o.over,
		watch: lanes.flatMap((L) => L.watch || [watchStore(S, P, (q) => !q || L.match.test(q.name))]),
		paint: (g, from, to, X, cw, W) => {
			const all = lanes.map((_, i) => runs(i)), here = cur ? runAt(all[cur.lane], cur.key) : null;
			const vis = (r) => [Math.max(from, r.lo), Math.min(to, r.hi)];
			const keyAt = (e) => Math.max(from, Math.min(to, from + Math.floor(e.x / cw)));
			const laneAt = (e) => { for (let i = 0; i < n; i++) if (e.y >= laneY(i) && e.y < laneY(i) + RH + 2) return i; return null; };
			g.rect(0, 0, W, H, { rx: 3, fill: 'well' });
			lanes.forEach((L, li) => {
				const y = laneY(li), faint = L.dim && L.dim();
				all[li].forEach((r, i) => {
					const [a, b] = vis(r);
					if (b < a)
						return;
					const x = X(a), w = (b - a + 1) * cw, cs = L.colors || ['accent', 'green'];
					g.rect(x + 0.5, y + 2, w - 1, RH - 4, { rx: 3, fill: cs[i % 2], opacity: faint ? 0.3 : 0.8 });
					const words = w > 70 ? L.label(r.v) : L.short && w > 14 ? L.short(r.v) : null;
					if (words)
						g.text(x + (w > 70 ? 6 : 4), y + RH - (n > 1 ? 6 : 10), words.slice(0, Math.floor((w - 4) / 6.4)), { size: n > 1 ? 10.5 : 11, fill: 'white', opacity: faint ? 0.6 : 1 });
				});
			});
			drawKeys(g, from, to, X, cw, KY, H - KY - 2, { hit: (k) => !!here && k >= here.lo && k <= here.hi });
			if (here) {
				const [a, b] = vis(here), y = laneY(cur.lane);
				if (b >= a)
					g.rect(X(a), y + 0.5, (b - a + 1) * cw, H - 1 - y, { rx: 3, fill: 'none', stroke: 'orange', width: 2 });
			}
			// (keys that play nothing, pressed over the keyboard: a value chosen for them; a click, not a press, opens:
			// a run pressed may be carried to the pipeline)
			const empty = (e) => { const li = laneAt(e); return li != null && !runAt(all[li], keyAt(e)); };
			g.rect(0, 0, W, H, { fill: '#00000000', cursor: 'pointer' }).on = { click: (e) => {
				const k = keyAt(e), li = laneAt(e);
				if (li != null && empty(e)) {
					const rs = all[li], before = rs.filter((r) => r.hi < k).pop(), after = rs.find((r) => r.lo > k);
					const lo = before ? before.hi + 1 : LO, hi = after ? after.lo - 1 : HI, L = lanes[li];
					o.fill(e, li, lo, hi, (v) => S.group(() => { for (let x = lo; x <= hi; x++) set(L, x, v); }));
				}
				else if (li != null)
					o.go(k, li);
				else if (cur)
					o.go(k, cur.lane);
			},
			// (held, the key is heard: the press is left to whoever else takes it, a run carried)
			down: (e) => { if (!empty(e)) heldKeys(o.ctx).press(o.channel, keyAt(e), 200); return false; } };
			// the runs' ends, where they are in view.  Where two touch, the edge between them is one handle: the run on
			// the side pressed is pulled away, the keys it leaves playing nothing; with shift the edge moves both
			const handle = (y, x, pick) => {
				let d = null;
				g.rect(x - 3, y, 6, RH, { rx: 2, fill: 'white', opacity: 0.85, cursor: 'ew-resize' }).on = {
					down: (e) => { d = pick(e); return d.down(); }, move: (e) => d && d.move({ ...e, from, cw }), up: () => { const u = d; d = null; if (u) u.up(); } };
			};
			lanes.forEach((L, li) => {
				const rs = all[li], y = laneY(li), loose = L.none !== undefined;
				rs.forEach((r, i) => {
					const prev = rs[i - 1], next = rs[i + 1], joined = prev && prev.hi === r.lo - 1;
					// (an end at the strip's own edge has its handle just inside it)
					if (r.lo >= from && r.lo <= to && (loose || joined))
						handle(y, Math.max(X(r.lo), 3), (e) => (!joined ? free(li, i, true, prev ? prev.hi + 1 : LO, r.hi)
							: e.shiftKey || !loose ? drag(li, i) : e.x < X(r.lo) ? free(li, i - 1, false, prev.lo, prev.hi) : free(li, i, true, r.lo, r.hi)));
					if (loose && !(next && next.lo === r.hi + 1) && r.hi >= from && r.hi <= to)
						handle(y, Math.min(X(r.hi + 1), X(to + 1) - 3), () => free(li, i, false, r.lo, next ? next.lo - 1 : HI));
				});
			});
		} });
}
