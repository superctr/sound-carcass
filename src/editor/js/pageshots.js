// Every page of the editor as scemu's window draws it, each drawn and handed to the window to keep (its frame as an
// image): the page's name in globalThis.__shot, the window answering through globalThis.__shotDone.

import { platform } from './platform.js';
import { unitReady } from './pagetrees.js';
import { takeTabs } from './fxpage.js';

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
	// (a page's name of before, where its tab knows it)
	only = only && only.map((w) => {
		const [mode, sub, ...view] = w.split('/'), page = ctx.modes[mode];
		return sub && page && page.alias ? [mode, page.alias(sub), ...view].join('/') : w;
	});
	await ctx.tables;
	await unitReady(ctx);
	const all = pageList(ctx);
	for (let n = 0; n < all.length; n++) {
		const [mode, sub] = all[n];
		if (only && !only.includes(`${mode}/${sub}`))
			continue;
		takeTabs();
		await ctx.goto(mode, sub || undefined);
		if (ctx.state.mode !== mode)
			await ctx.goto(mode, sub || undefined);
		// what the unit answers drawn too
		await platform.sleep(1500);
		await frame();
		globalThis.__shot = shotName(mode, sub, n);
		await new Promise((r) => { globalThis.__shotDone = r; });
		await tabShots(takeTabs(), shotName(mode, sub, n));
		// the page's views asked for by name (MODE/PAGE/VIEW, or MODE/PAGE/* for all of them): a block chosen on it
		const page = ctx.modes[mode];
		for (const v of page.views ? page.views(ctx) : []) {
			if (!only || !(only.includes(`${mode}/${sub}/${v.name}`) || only.includes(`${mode}/${sub}/*`)))
				continue;
			takeTabs();
			const d = await v.show();
			await platform.sleep(300);
			await frame();
			const name = `${shotName(mode, sub, n)}_${v.name.replace(/[^A-Za-z0-9]+/g, '_')}`;
			globalThis.__shot = name;
			await new Promise((r) => { globalThis.__shotDone = r; });
			await tabShots(!(d && d.nodes) ? takeTabs() : null, name);
			if (d && d.close)
				d.close();
		}
	}
}

// a page's further pages, where it shows them under tabs (an effects page's chosen panel, a section of an item's own
// page), each a shot of its own; the page shown before shown again
async function tabShots(T, name) {
	for (let i = 0; T && i < T.names.length; i++) {
		if (i === T.shown)
			continue;
		T.show(i);
		await platform.sleep(300);
		await frame();
		globalThis.__shot = `${name}_tab${i + 1}`;
		await new Promise((r) => { globalThis.__shotDone = r; });
	}
	if (T) {
		T.show(T.shown);
		takeTabs();
	}
}
