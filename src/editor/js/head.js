// The first strip of a sound's first page: its name (and category), then INIT and COPY FROM, as the GM tab and a
// Sound Canvas's PATCH start with their resets.  What else the page held of the sound goes in a MASTER strip below.

import { h, band, cell, stack } from './ui.js';
import { editing, singular } from './unit.js';
import { copyInto, hasInit, initSound } from './library.js';
import { soundPicker } from './soundbrowser.js';
import { platform } from './platform.js';

const WHOLE = ['PERFORMANCES', 'MULTITIMBRES'];

// the part whose buffer a kind is in: none for a performance or multitimbre, the part being edited for the others
function partOf(ctx, kind) {
	if (WHOLE.includes(kind))
		return null;
	const ed = editing(ctx);
	return ed && ed.kind === kind ? ed.part : ctx.part;
}

// the edits to the sound in a kind's buffer (part's) dropped, asked first where there are any; edits made to another
// buffer are not this one's to drop, and stay where they are
const mayDrop = async (ctx, kind, part, what) => !ctx.dirty({ kind, part }) || platform.confirm(`Drop the edits to the ${what}?`);

// INIT and COPY FROM… of a sound as actions: { init: { run, can, title }, copy: { run, title } or null }
export function soundActions(ctx, kind, o = {}) {
	const what = singular(kind), part = partOf(ctx, kind);
	const init = o.init || (async () => {
		if (await mayDrop(ctx, kind, part, what))
			await initSound(ctx, kind, part);
	});
	const copy = o.copy || (() => soundPicker(ctx, part, kind, { files: true, copy: async (bank, k) => {
		if (await mayDrop(ctx, kind, part, what))
			await copyInto(ctx, kind, part, bank, k);
	} }));
	const can = o.can ?? hasInit(ctx, kind);
	// nothing to copy from where the machine keeps no sounds of the kind (the Studio Canvases' multitimbre)
	const copies = !!o.copy || !!(ctx.machine.kinds || {})[kind];
	return {
		init: { run: init, can, title: can ? `Every parameter of the ${what} as the unit’s own INIT leaves it` : `The unit’s INIT ${what} has not been captured for this model yet` },
		copy: copies ? { run: copy, title: `Another ${what}’s parameters into this one, which stays where it came from` } : null,
	};
}

// the two as a section's buttons (tonepage.js's tools)
export function soundTools(ctx, kind, o = {}) {
	const A = soundActions(ctx, kind, o);
	return [A.copy ? { label: 'COPY FROM…', title: A.copy.title, run: A.copy.run } : null, { label: 'INIT', title: A.init.title, can: A.init.can, run: A.init.run }].filter(Boolean);
}

// the buttons alone, for a page whose own first strip names the sound some other way
export function initCopy(ctx, kind, o = {}) {
	const what = singular(kind), A = soundActions(ctx, kind, o);
	return cell(' ', stack(
		h('button', { disabled: !A.init.can, title: A.init.title, onclick: A.init.run }, `INIT ${what.toUpperCase()}`),
		A.copy ? h('button', { title: A.copy.title, onclick: A.copy.run }, 'COPY FROM…') : null));
}

// the strip: its title, the name's cell (and a category's, where the kind has one), the buttons
export function soundHead(ctx, kind, title, name, o = {}) {
	return band(title, cell('Name', name), initCopy(ctx, kind, o));
}
