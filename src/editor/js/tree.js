// A widget tree (ui.js) as plain JSON, the same wherever it was built: the browser's page and scemu's host build the
// same page into the same JSON, which is how the host is checked before anything is drawn.  A handler is kept as
// true, a control as its kind, leaf and parameter, a picture as the items it draws (at its own size, numbers to a
// thousandth: two engines' sines may differ in the last place), a live part as what it builds now.

import { record } from './draw.js';

const round = (v) => (typeof v === 'number' && !Number.isInteger(v) ? Math.round(v * 1000) / 1000 : v);

function plain(v) {
	if (typeof v === 'function')
		return true;
	if (Array.isArray(v))
		return v.map(plain);
	if (v && typeof v === 'object') {
		const out = {};
		for (const k of Object.keys(v).sort())
			out[k] = plain(v[k]);
		return out;
	}
	return round(v);
}

// path numbers in a picture's path data, rounded as the rest
const roundPath = (d) => d.replace(/-?\d+\.\d+/g, (x) => String(round(parseFloat(x))));

export function snapshot(n) {
	if (n == null || typeof n !== 'object')
		return n == null ? null : String(n);
	if (Array.isArray(n))
		return n.map(snapshot);
	if (n.tag === 'ctl') {
		const { kind, at, p, o, labels, cols, rows, marks, label, title, n: chars } = n;
		return plain({ tag: 'ctl', kind, at: at.base, p: p ? p.name : null, o: o || {}, labels, cols, rows, marks, label, title, chars });
	}
	if (n.tag === 'picture') {
		const w = n.view ? n.view[0] : n.w, h = n.view ? n.view[1] : n.h;
		const items = record(n.draw, w, h).map((it) => {
			const { img, ...rest } = it;
			if (rest.d)
				rest.d = roundPath(rest.d);
			return plain(img ? { ...rest, img: [img.width, img.height] } : rest);
		});
		return { tag: 'picture', w: n.w, h: n.h, fill: !!n.fill, view: n.view || null, cls: n.cls || null, title: n.title || null,
			raster: !!n.raster, on: plain(n.on || null), items };
	}
	if (n.tag === 'live')
		return { tag: 'live', lazy: n.lazy, of: snapshot(n.build()) };
	if (n.line)
		return { line: snapshot(n.line) };
	const { heading, tools } = n;
	return { tag: n.tag, attrs: plain(n.attrs), kids: n.kids.map(snapshot), ...(heading ? { heading, tools: snapshot(tools || null) } : {}) };
}
