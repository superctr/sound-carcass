// The parts of a performance, a multitimbre or a Sound Canvas as one source card on an effects page (fxpage.js): where
// each part goes, as lines of part numbers by destination, and wires to the blocks they reach.  A part's level, pan,
// sends and output are the mixer's; a part number clicked opens MIXER at that part.
//
// partsCard(o) -> { block, wires }.  o:
//   parts    [{ p, label, to, name }]: a part, its number as the unit shows it, the key of where it goes, its sound
//   dests    [{ key, label, id, kind, short }]: where parts go, in the order the card lists them; id the block a wire
//            reaches (none: no wire), kind its wire's ('ins', 'out'), short its name under a part's number
//   sends    [id]: the send blocks some part reaches, wired (dashed) while the card is the one chosen (chosen)
//   open(p)  MIXER, part p chosen (none: the part chosen stays); wide: as wide as the other cards (narrower by default,
//            the map the narrower for it)
//   group(p) the bank a part is in (a Sound Canvas's port group), for the runs of numbers; extra: the panel's groups
//            after the parts, what the mixer does not set; description
//   list     the panel's group in place of the buttons (a pickList: the sources' rows, chosen together)
//   noun     what the sources are ('parts' by default; a rhythm set's 'keys'), one the word for one of them, where what open() opens ('MIXER'), tip(x) a source's tooltip

import { h } from './ui.js';
import { COLUMN } from './strips.js';

// the parts given as runs of consecutive numbers in one bank: [[first, last]...]
function runs(list, group) {
	const out = [];
	for (const x of list) {
		const r = out[out.length - 1];
		if (r && x.p === r[1].p + 1 && group(x.p) === group(r[1].p))
			r[1] = x;
		else
			out.push([x, x]);
	}
	return out;
}

export function partsCard(o) {
	const group = o.group || (() => 0);
	const open = (p) => (e) => { e.stopPropagation(); o.open(p); };
	const noun = o.noun || 'parts', Noun = noun === 'parts' ? 'PARTS' : noun.toUpperCase(), where = o.where || 'MIXER';
	const one = o.one || (noun === 'parts' ? 'Part' : 'Key');
	const shown = o.dests.map((d) => ({ ...d, parts: o.parts.filter((x) => x.to === d.key) })).filter((d) => d.parts.length);
	const lines = () => h('div', { class: 'routes' }, shown.map((d) => [h('i', {}, d.label),
		h('span', {}, runs(d.parts, group).flatMap(([a, b], k) => [k ? ', ' : null,
			h('a', { title: `${one} ${a.label}${a.name ? `: ${a.name}` : ''} on ${where}`, onclick: open(a.p) }, a === b ? a.label : `${a.label}–${b.label}`)]))]));
	const short = new Map(o.dests.map((d) => [d.key, d.short || d.label]));
	// (the buttons 16 a row, or as many as a narrower panel's columns take)
	const gridOf = (per) => ({ node: h('div', { class: 'pgrid', style: { gridTemplateColumns: `repeat(${per}, 36px)` } }, o.parts.map((x) =>
		h('button', { title: o.tip ? o.tip(x) : `${o.one || 'Part'} ${x.label}${x.name ? `: ${x.name}` : ''}, to ${short.get(x.to) || x.to}: its level, pan, sends and output on MIXER`, onclick: open(x.p) },
			h('b', {}, x.label), h('small', {}, short.get(x.to) || '')))), cols: Math.ceil((per * 38 + 8) / COLUMN), h: 22 + Math.ceil(o.parts.length / per) * 36 });
	const per = o.parts.length > 8 ? 16 : 8, grid = gridOf(per);
	const block = { id: noun, title: Noun, kind: 'source', locked: true, tag: `${o.parts.length} ${noun}`, w: o.wide ? null : 150,
		body: { node: lines, h: shown.length * 15 + Math.max(0, shown.length - 1) * 2 },
		description: o.description || 'Where each part goes.',
		groups: [o.list || { title: noun === 'parts' ? 'Parts' : 'Keys', ...grid, fit: (cols) => {
			// (the rows as even as they can be)
			const most = Math.max(4, Math.floor((cols * COLUMN - 8) / 38));
			return gridOf(Math.ceil(o.parts.length / Math.ceil(o.parts.length / most)));
		} },
			...(o.extra || [])] };
	const wires = [];
	for (const d of shown)
		if (d.id)
			wires.push([noun, d.id, d.kind || 'out']);
	for (const id of o.chosen ? o.sends || [] : [])
		wires.push([noun, id, 'send']);
	return { block, wires };
}
