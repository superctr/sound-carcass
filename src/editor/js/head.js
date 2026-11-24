// The first strip of a sound's first page: its name (and category), then INIT and COPY FROM, as the GM tab and a
// Sound Canvas's PATCH start with their resets.  What else the page held of the sound goes in a MASTER strip below.

import { h, band, cell, stack } from './ui.js';
import { editing, singular } from './unit.js';
import { soundBrowser, copyInto, hasInit, initSound } from './library.js';
import { platform } from './platform.js';

const WHOLE = ['PERFORMANCES', 'MULTITIMBRES'];

// the part whose buffer a kind is in: none for a performance or multitimbre, the part being edited for the others
function partOf(ctx, kind) {
	if (WHOLE.includes(kind))
		return null;
	const ed = editing(ctx);
	return ed && ed.kind === kind ? ed.part : ctx.part;
}

// the edits dropped, asked first where there are any
const mayDrop = async (ctx, what) => !ctx.dirty() || platform.confirm(`Drop the edits to the ${what}?`);

// the buttons alone, for a page whose own first strip names the sound some other way
export function initCopy(ctx, kind, o = {}) {
	const what = singular(kind), part = partOf(ctx, kind);
	const init = o.init || (async () => {
		if (await mayDrop(ctx, what))
			await initSound(ctx, kind, part);
	});
	const copy = o.copy || (() => soundBrowser(ctx, part, kind, { copy: async (bank, k) => {
		if (await mayDrop(ctx, what))
			await copyInto(ctx, kind, part, bank, k);
	} }));
	const can = o.can ?? hasInit(ctx, kind);
	// nothing to copy from where the machine keeps no sounds of the kind (the Studio Canvases' multitimbre)
	const copies = !!o.copy || !!(ctx.machine.kinds || {})[kind];
	return cell(' ', stack(
		h('button', { disabled: !can, title: can ? `Every parameter of the ${what} as the unit’s own INIT leaves it` : `The unit’s INIT ${what} has not been captured for this model yet`,
			onclick: init }, `INIT ${what.toUpperCase()}`),
		copies ? h('button', { title: `Another ${what}’s parameters into this one, which stays where it came from`, onclick: copy }, 'COPY FROM…') : null));
}

// the strip: its title, the name's cell (and a category's, where the kind has one), the buttons
export function soundHead(ctx, kind, title, name, o = {}) {
	return band(title, cell('Name', name), initCopy(ctx, kind, o));
}
