// What the synths' effects pages build their blocks with: a parameter's control for a panel's group, sized as the XV
// family's are, an output's end, the page's views (a block chosen on it), and its drawing again as its routing changes.

import { knob, num, toggle, choice, select } from './ui.js';
import { COLUMN } from './strips.js';
import { platform } from './platform.js';

const longest = (ls) => ls.reduce((m, l) => Math.max(m, String(l).length), 0);
const colsOf = (px) => Math.max(1, Math.ceil((px + 8) / COLUMN));

// a parameter's control and its room: off and on a toggle, a few short names a switch, more a picker, a wide range a
// knob, a short one a value box; none where the block lacks it.  o.key the item's key, o.primary, o.badges, o.knob
// (a knob whatever its range)
export function item(S, at, name, label, o = {}) {
	if (typeof name !== 'object' && S.map && S.map.has && !S.map.has(at.id, name))
		return null;
	const p = typeof name === 'object' ? name : S.param(at, name);
	if (!p || p.absent)
		return null;
	const labels = p.fmt.labels;
	const n = p.max - p.min + 1;
	let it;
	if (labels && n === 2 && /^OFF$/i.test(labels[0]))
		it = { node: toggle(S, at, p, { label }), cols: 1, h: 70 };
	else if (labels && n <= 4 && labels.every((l) => String(l).length <= 8))
		it = { node: choice(S, at, p, { label }), cols: colsOf(longest(labels) * 7 + 24), h: 70 };
	else if (labels && !o.knob) {
		const w = Math.max(60, Math.min(5 * COLUMN - 12, longest(labels) * 7 + 30));
		it = { node: select(S, at, p, { label, w }), cols: colsOf(w), h: 84 };
	} else
		it = n > 24 || o.knob ? { node: knob(S, at, p, { label }), cols: 1, h: 84 } : { node: num(S, at, p, { label, w: 44 }), cols: 1, h: 84 };
	return Object.assign(it, { key: o.key != null ? o.key : `${at.base}:${p.name}` }, o.primary ? { primary: true } : {}, o.badges ? { badges: o.badges } : {});
}

// a group of a panel: its title and the items given (those the block lacks left out)
export const group = (title, items) => ({ title, items: items.filter(Boolean) });

// a block's switch, level or primary parameter as fxpage.js takes it
export const ref = (S, at, p, label, key) => ({ store: S, at, p, label, key: key != null ? key : `${at.base}:${typeof p === 'object' ? p.name : p}` });

// a page's views for the tours (pagetrees.js, pageshots.js): each block but the ends chosen
export const viewsOf = (ctx, d) => (d ? d.blocks.filter((b) => b.kind !== 'end').map((b) => ({ name: b.title, show: () => { ctx.state.fxSel = b.id; ctx.render(false); } })) : []);

// an output at the graph's right end
export const end = (id, title, description) => ({ id, kind: 'end', title, description });

// A page drawn again where its routing changes: a parameter named by o.routes; a send or level (o.sends) to or from
// nothing; an effect's type (o.type), its parameters read again once the unit has set their defaults
export function watchRouting(ctx, ats, o) {
	const S = ctx.store, zero = new Map();
	for (const at of ats)
		S.bind(at, (q) => {
			if (!q)
				return;
			if (o.type && o.type.test(q.name)) {
				platform.timer(() => S.read(at).then(() => ctx.render(false)), 300);
				return ctx.render(false);
			}
			if (o.routes.test(q.name))
				return ctx.render(false);
			if (o.sends && o.sends.test(q.name)) {
				const k = `${at.base}:${q.name}`, z = !S.get(at, q.name);
				if (zero.has(k) && zero.get(k) !== z)
					ctx.render(false);
				zero.set(k, z);
			}
		});
}
