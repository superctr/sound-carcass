// A list of types too long for a picker (an MFX's ninety), browsed: the list browser
// (library.js listBrowser) over the types, their categories in its column, each row the type's number, name and what
// it does, the chosen type's drawing and description at the side.  A click or the arrow keys choose the type at once,
// so that it is heard while the list stays open; Enter closes it, Escape puts the type back as it was and closes it.
// The computer keys play notes while it is open.
//
// typeBrowser(o): o.key (kept: the search and category), o.title, o.store, o.at, o.p (the type's parameter or its
// name), o.values (the types the list holds), o.name(v), o.num(v), o.cat(v) and o.categories ([{ value, label }]),
// or o.fx and o.kind where the effect tables give the categories (maps/fx_<model>.json: <kind>_categories, the
// categories' names in order, and <kind>_category, each type's index into them or null),
// o.only the category shown first (else all), o.desc(v) a line of what it does, o.more(v) a longer text for the chosen
// one, o.drawing(v) a picture node or null, o.choose(v) in place of setting the store (a value the unit takes
// otherwise), o.keys false where a choice costs too much to be stepped through (it is then chosen by a click alone,
// and Escape only closes); o.keep { save(), restore(saved) } what Escape puts back where a type's change resets more
// than the type (an MFX's parameters)

import { h } from './ui.js';
import { listBrowser } from './library.js';

// a picker shows a browser in place of its list from this many types on
export const TYPE_BROWSE = 17;

// a picture made at most w wide, its drawing scaled with it
function fit(pic, w) {
	if (!pic || !pic.w || pic.w <= w)
		return pic;
	const k = w / pic.w;
	return { ...pic, w: Math.round(pic.w * k), h: Math.round(pic.h * k), view: pic.view || [pic.w, pic.h] };
}

// the categories as the effect tables give them, or null
function mapped(fx, kind) {
	const names = fx && fx[`${kind}_categories`], of = fx && fx[`${kind}_category`];
	return names && of ? { cat: (v) => of[v] ?? null, categories: names.map((label, value) => ({ value, label })) } : null;
}

export function typeBrowser(o) {
	o = { ...o, ...(o.fx ? mapped(o.fx, o.kind) : null) };
	const p = typeof o.p === 'string' ? o.store.param(o.at, o.p) : o.p;
	const start = o.store.get(o.at, p), kept = o.keep ? o.keep.save() : null;
	const set = (v) => (o.choose ? o.choose(v) : o.store.set(o.at, p, v));
	const rows = o.values.map((v) => ({ key: v, num: o.num(v), name: o.name(v), cat: o.cat ? o.cat(v) : null, desc: o.desc ? o.desc(v) || '' : '' }));
	const catLabel = new Map((o.categories || []).map((c) => [c.value, c.label]));
	const keys = o.keys !== false;
	return listBrowser(null, {
		key: `types:${o.key}`, title: o.title, cls: 'wide types',
		banks: [{ id: 'T', label: 'Types' }], rows: () => rows,
		categories: o.categories || null, catTitle: o.categories ? 'Category' : null, cat: o.only ?? null,
		current: () => o.store.get(o.at, p),
		choose: async (row) => { await set(row.key); },
		keys, notes: keys,
		revert: () => {
			if (kept)
				o.keep.restore(kept);
			else if (o.store.get(o.at, p) !== start)
				set(start);
		},
		preview: (row) => {
			const pic = o.drawing ? fit(o.drawing(row.key), 280) : null;
			const more = o.more ? o.more(row.key) : null;
			return [h('div', { class: 'tph' }, h('div', { class: 'tpn' }, h('span', { class: 'n' }, row.num), ` ${row.name}`),
				row.cat != null && catLabel.has(row.cat) ? h('div', { class: 'tpc' }, catLabel.get(row.cat)) : null),
			pic ? h('div', { class: 'tpd' }, pic) : null,
			h('div', { class: 'tpt' }, row.desc ? h('p', {}, row.desc) : null, more && more !== row.desc ? h('p', { class: 'hint' }, more) : null)];
		},
	});
}
