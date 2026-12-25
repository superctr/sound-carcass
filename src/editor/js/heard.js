// The data sets a unit sends, heard by whoever waits for one: listen(ctx, fn) hears each (fn(addr, data)) until the
// function it gives back is called; heard(ctx, fn, ms, gap) a promise of fn's first answer that is not undefined, or
// null when none has come for `gap` ms after the first (where gap), or in `ms` in all.

import { platform } from './platform.js';

// every data set the unit sends, to those listening for one (a command's progress, a list's entries)
export const listen = (ctx, fn) => ctx.midi.listen({ data: (addr, data, asOf, own, v) => { if (!v) fn(addr, data); } });
// data sets heard until fn says done (true) or none has come for `gap` ms after the first, or `ms` in all
export function heard(ctx, fn, ms = 3000, gap = 0) {
	return new Promise((done) => {
		let t = null, last = null;
		const end = (v) => { stop(); platform.cancel(t); platform.cancel(last); done(v); };
		const stop = listen(ctx, (addr, data) => {
			const r = fn(addr, data);
			if (r !== undefined)
				return end(r);
			if (gap) {
				platform.cancel(last);
				last = platform.timer(() => end(null), gap);
			}
		});
		t = platform.timer(() => end(null), ms);
	});
}
