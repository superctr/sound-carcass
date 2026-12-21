// An envelope of points, each a rate and the level it goes to: from key on it runs from point to point, the key held
// at its sustain point until key off, and it ends at its end point; the points after that are not played.  The
// envelope kind tonekit.js's envKit takes (kind) for such envelopes, in place of ui.js's envelopeSet of four times.
//
// env { id, name, color, at, rates: [names], levels: [names], sustain, end }: the points' parameters in order; sustain
// and end the parameters that name a point, their values its number less one.  A rate is faster as it is higher.

import { h, picture, live, watchStore, watchSignal, knob, envChanged } from './ui.js';

// the length a segment takes at a rate, and the key held at the sustain point, in the picture's units
const SLOW = 132, HOLD = 90;
const valuesOf = (S, e) => ({ R: e.rates.map((n) => S.get(e.at, n)), L: e.levels.map((n) => S.get(e.at, n)),
	sus: S.get(e.at, e.sustain) + 1, end: S.get(e.at, e.end) + 1, max: S.param(e.at, e.levels[0]).max });
const spanOf = (v) => v.R.slice(0, v.end).reduce((s, r) => s + SLOW - r, 0) + (v.sus <= v.end ? HOLD : 0);
// its points from key on: [x, y, n] (n the point's number, 0 the start, -1 the key off after the sustain), those
// played and then those after the end
function pointsOf(v, x0, u, top, bot) {
	const y = (l) => bot - l / Math.max(1, v.max) * (bot - top), p = [[x0, bot, 0]];
	let x = x0;
	for (let i = 0; i < v.R.length; i++) {
		p.push([x += (SLOW - v.R[i]) * u, y(v.L[i]), i + 1]);
		if (i + 1 === v.sus && v.sus <= v.end)
			p.push([x += HOLD * u, y(v.L[i]), -1]);
	}
	const cut = p.findIndex((q) => q[2] === v.end) + 1;
	return { played: p.slice(0, cut), after: p.slice(cut - 1) };
}
const pathOf = (p) => 'M' + p.map((q) => `${q[0].toFixed(1)},${q[1].toFixed(1)}`).join(' L');

// the picture: the chosen envelope (which) in full, its points dragged (sideways its rate, up and down its level, a
// drag one step to undo), the others behind it where shown; o as envelopeSet's (w, h, small, seg(), pick(i), hidden)
let scaleHeld = null;
export function pointEnvelope(S, envs, which, o = {}) {
	const W = o.w || 380, H = o.h || 110, small = !!o.small, E = envs[which];
	const box = small ? { L: 3, R: 3, T: 4, B: 4 } : { L: 34, R: 12, T: 14, B: 16 };
	const shown = () => envs.filter((e, i) => i === which || !(o.hidden && o.hidden(e.id)));
	const span = () => scaleHeld || Math.max(...shown().map((e) => spanOf(valuesOf(S, e)))) + 30;
	const ats = [...new Map(envs.map((e) => [`${e.at.base}:${e.at.id}`, e.at])).values()];
	const drag = (n) => {
		let start = null;
		return {
			down: (e) => {
				if (e.button !== 0)
					return false;
				if (o.pick)
					o.pick(n);
				scaleHeld = span();
				start = { r: S.get(E.at, E.rates[n - 1]), l: S.get(E.at, E.levels[n - 1]), u: (W - box.L - box.R) / scaleHeld, moved: false };
				S.begin();
				return true;
			},
			move: (e) => {
				if (!start || (!start.moved && Math.abs(e.dx) < 3 && Math.abs(e.dy) < 3))
					return;
				start.moved = true;
				const pr = S.param(E.at, E.rates[n - 1]), pl = S.param(E.at, E.levels[n - 1]);
				S.set(E.at, E.rates[n - 1], Math.max(pr.min, Math.min(pr.max, Math.round(start.r - e.dx / start.u))));
				S.set(E.at, E.levels[n - 1], Math.max(pl.min, Math.min(pl.max, Math.round(start.l - e.dy / (H - box.T - box.B) * (pl.max - pl.min)))));
			},
			up: () => { start = null; scaleHeld = null; S.end(); envChanged.emit(); },
		};
	};
	return picture({ w: W, h: H, cls: small ? 'env thumb' : 'env', watch: [...ats.map((a) => watchStore(S, a)), watchSignal(envChanged), o.watch],
		draw: (g) => {
			const u = (W - box.L - box.R) / span(), top = box.T, bot = H - box.B, v = valuesOf(S, E), c = E.color || 'orange';
			const { played, after } = pointsOf(v, box.L, u, top, bot);
			const last = played[played.length - 1];
			if (!small) {
				for (let t = 0; t < span(); t += 50)
					g.line(box.L + t * u, top, box.L + t * u, bot, { stroke: 'line', opacity: t % 100 ? 0.45 : 1 });
				for (const [t, yy] of [[String(v.max), top], [String(Math.round(v.max / 2)), (top + bot) / 2], ['0', bot]]) {
					g.line(box.L, yy, W - box.R, yy, { stroke: 'line2', dash: '3,3' });
					g.text(box.L - 6, yy + 3, t, { size: 9, fill: 'faint', font: 'mono', anchor: 'end' });
				}
				const off = played.findIndex((q) => q[2] === -1);
				if (off > 0) {
					const a = played[off - 1][0], z = played[off][0];
					g.rect(a, top, z - a, bot - top, { fill: '#ffffff07' });
					g.line(z, 3, z, H - 3, { stroke: 'dim', dash: '2,3' });
					g.text(z + 5, H - 4, 'KEY OFF', { size: 9, fill: 'dim' });
					if (z - a > 50)
						g.text((a + z) / 2, top + 10, 'SUSTAIN', { size: 9, fill: 'dim', anchor: 'middle' });
				}
				g.text(box.L + 2, H - 4, 'KEY ON', { size: 9, fill: 'dim' });
				envs.forEach((e, i) => {
					if (i === which || (o.hidden && o.hidden(e.id)))
						return;
					const q = pointsOf(valuesOf(S, e), box.L, u, top, bot).played, z = q[q.length - 1];
					g.path(pathOf(q), { fill: 'none', stroke: e.color, width: 1.3, opacity: 0.38, join: 'round' });
					g.text(z[0] + 5, z[1] - 4, e.name, { size: 8.5, fill: e.color, opacity: 0.6 });
				});
				g.path(pathOf(after), { fill: 'none', stroke: c, width: 1.2, opacity: 0.3, dash: '3,3' });
			}
			g.path(`${pathOf(played)} L${last[0].toFixed(1)},${bot} Z`, { fill: c, opacity: small ? 0.16 : 0.13, stroke: 'none' });
			g.path(pathOf(played), { fill: 'none', stroke: c, width: small ? 1.5 : 2, join: 'round' });
			if (small)
				return;
			const seg = o.seg ? o.seg() : -1;
			const nodes = [...played, ...after.slice(1)].filter((q) => q[2] > 0);
			const all = [...played, ...after.slice(1)];
			if (seg > 0) {
				const k = all.findIndex((q) => q[2] === seg);
				if (k > 0)
					g.path(pathOf([all[k - 1], all[k]]), { fill: 'none', stroke: 'white', width: 2.4, cap: 'round', opacity: seg > v.end ? 0.4 : 1 });
			}
			nodes.forEach((q) => {
				const n = q[2], on = n === seg, sus = n === v.sus, past = n > v.end;
				g.circle(q[0], q[1], on ? 6 : 4.5, { fill: sus ? 'well' : c, stroke: on ? 'white' : sus ? c : 'well', width: sus || on ? 2 : 1.2, cursor: 'grab', opacity: past ? 0.35 : 1 }).on = drag(n);
				g.text(q[0], q[1] - 9, String(n), { size: 9, fill: on ? 'white' : 'faint', font: 'mono', anchor: 'middle', opacity: past ? 0.5 : 1 });
				if (n === v.end) {
					g.path(`M${q[0]},${top - 10} L${q[0] + 9},${top - 6} L${q[0]},${top - 2} Z`, { fill: 'white', stroke: 'none' });
					g.text(q[0] + 12, top - 2, 'END', { size: 9, fill: 'dim' });
				}
			});
		} });
}

// The points as cards under the picture, a Rate and a Level knob each, the chosen one marked, its sustain and end
// named and those past the end dimmed; o.seg(), o.pick(i) as the picture's
export function pointSegments(S, env, o = {}) {
	return live([watchSignal(envChanged), watchStore(S, env.at, (q) => !q || q.name === env.sustain || q.name === env.end)], () => {
		const sus = S.get(env.at, env.sustain) + 1, end = S.get(env.at, env.end) + 1;
		return h('div', { class: 'segs pts' }, env.rates.map((r, i) => h('div', { class: `seg${o.seg && o.seg() === i + 1 ? ' on' : ''}${i + 1 > end ? ' past' : ''}`,
			onclick: () => { if (o.pick) o.pick(i + 1); envChanged.emit(); } },
		h('b', {}, `${i + 1}${i + 1 === sus ? ' · SUSTAIN' : i + 1 === end ? ' · END' : ''}`),
		h('div', { class: 'sk' }, knob(S, env.at, r, { label: 'Rate', size: 11 }), knob(S, env.at, env.levels[i], { label: 'Level', size: 11 })))));
	});
}

// the kind envKit takes
export const POINTS = { set: pointEnvelope, segments: pointSegments };
