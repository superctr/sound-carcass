// Every page of the editor as scemu's window draws it, each drawn and handed to the window to keep (its frame as an
// image): the page's name in globalThis.__shot, the window answering through globalThis.__shotDone.

import { platform } from './platform.js';
import { unitReady } from './pagetrees.js';

const frame = () => new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)));

export function pageList(ctx) {
	const out = [];
	for (const mode of Object.keys(ctx.modes)) {
		const page = ctx.modes[mode];
		const nav = page.navOf ? page.navOf(ctx) : page.nav;
		for (const sub of nav ? nav.flatMap(([, items]) => items) : [null])
			out.push([mode, sub]);
	}
	return out;
}

// a page's file name: its mode, its place among all pages, its name
export const shotName = (mode, sub, n) => `${String(n).padStart(2, '0')}_${mode}_${String(sub).replace(/[^A-Za-z0-9]+/g, '_')}`;

export async function pageShots(ctx, only) {
	await ctx.tables;
	await unitReady(ctx);
	const all = pageList(ctx);
	for (let n = 0; n < all.length; n++) {
		const [mode, sub] = all[n];
		if (only && !only.includes(`${mode}/${sub}`))
			continue;
		await ctx.goto(mode, sub || undefined);
		if (ctx.state.mode !== mode)
			await ctx.goto(mode, sub || undefined);
		// what the unit answers drawn too
		await platform.sleep(1500);
		await frame();
		globalThis.__shot = shotName(mode, sub, n);
		await new Promise((r) => { globalThis.__shotDone = r; });
	}
}
