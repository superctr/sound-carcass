// A compact strip from its description (panel.js draws it, from its kit: the keys, caps, glass, dial and lamps): the
// face's finish, the glass's height, the room it takes for more of the keys, and its columns as nodes.
//
// D:
//   face       the finish of the panel's face behind the keys: 'taupe', 'graphite' or 'black' (editor.css face-*)
//   glassH     the glass's height
//   room       { left, gaps, wide: [columns, px, gaps], narrow: [columns, px, gaps] }: what the window's width must
//              leave beside the glass (panel.js room: left the width left of the glass, gaps the gaps between the
//              strip's columns) for the wide keys and for the narrow ones, in the kit's key columns, pixels and gaps;
//              none where the strip takes the same room at every width
//   nodes      the strip's columns, as nodes:
//                text, null, or a list of nodes
//                'brand', 'volume', 'preview', 'dial' (VALUE), 'list' (LIST), 'glass', 'gap' (a gap that widens),
//                'fill' (room that stretches)
//                { key: [name, label, cls, tone] } a key with its name above it (label a text, or texts and
//                [text, tone] pairs); { cap: [name, title, cls] } a cap alone; { combo: [first, target, label,
//                title, cls] } two keys held together; { shifted: [target, label, title] } SHIFT and a key
//                { lamp: name } a lamp's bar; { knob: size } the dial's picture alone
//                { col, row, div, span, i: cls, style, kids }: a column (pc-col cls), a row (pc-row cls), or an
//                element; style.width 'glass' the glass's width and its border
//                { wide, narrow, either: node }: the node where the window's width has room for the wide keys, for
//                the narrow ones only, or for either
//                { picture: (kit) -> { w, h, cls, ops } } a printed diagram: ops [['line', x1, y1, x2, y2, style],
//                ['text', x, y, text, style]] in turn

import { h, picture } from './ui.js';

export function stripOf(D) {
	const fits = (kit) => {
		if (!D.room)
			return { wide: false, narrow: false };
		const room = kit.room(D.room.left, D.glassH, D.room.gaps);
		const need = ([cols, px, gaps]) => cols * kit.COLUMN + px + gaps * kit.GAP;
		const wide = room >= need(D.room.wide);
		return { wide, narrow: !wide && room >= need(D.room.narrow) };
	};
	function build(kit, parts) {
		const { wide, narrow } = fits(kit);
		const style = (s) => (s && s.width === 'glass' ? { ...s, width: `${parts.gw + 8}px` } : s);
		const attrs = (cls, s) => ({ ...(cls != null ? { class: cls } : {}), ...(s ? { style: style(s) } : {}) });
		const node = (n) => {
			if (n == null || typeof n !== 'object')
				return n === 'brand' || n === 'volume' || n === 'preview' || n === 'list' ? parts[n]
					: n === 'dial' ? parts.valueDial : n === 'glass' ? h('div', { class: 'glass-live big' }, kit.glass(parts.gw, parts.gh, 'glass-fit'))
						: n === 'gap' ? h('div', { class: 'pc-gap' }) : n === 'fill' ? h('div', { class: 'pc-fill' }) : n;
			if (Array.isArray(n))
				return n.map(node);
			if (n.key)
				return kit.key(...n.key);
			if (n.cap)
				return kit.cap(...n.cap);
			if (n.combo)
				return kit.combo(...n.combo);
			if (n.shifted)
				return kit.shifted(...n.shifted);
			if (n.lamp)
				return kit.lampBar(n.lamp);
			if (n.knob)
				return kit.dialPicture(n.knob);
			if ('wide' in n)
				return wide ? node(n.wide) : null;
			if ('narrow' in n)
				return narrow ? node(n.narrow) : null;
			if ('either' in n)
				return wide || narrow ? node(n.either) : null;
			if (n.picture)
				return diagram(n.picture(kit));
			if ('col' in n)
				return h('div', attrs(n.col ? `pc-col ${n.col}` : 'pc-col', n.style), ...[n.kids].flat().map(node));
			if ('row' in n)
				return h('div', attrs(n.row ? `pc-row ${n.row}` : 'pc-row', n.style), ...[n.kids].flat().map(node));
			const tag = ['div', 'span', 'i'].find((t) => t in n);
			return h(tag, attrs(n[tag], n.style), ...[n.kids].flat().map(node));
		};
		return h('div', { id: 'panel-compact', class: `keys face-${D.face}` }, ...D.nodes.map(node));
	}
	return { glassH: D.glassH, fits, build };
}

// a printed diagram's lines and texts, drawn in turn
const diagram = ({ w, h: hh, cls, ops }) => picture({ w, h: hh, cls, draw: (g) => {
	for (const [op, ...a] of ops)
		g[op](...a);
} });
