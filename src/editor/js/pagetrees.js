// Every page of the editor as the window shows it once the unit has been read, each as its tree in JSON (tree.js):
// the browser's and scemu's host's, built from the same machine, are the same.

import { snapshot } from './tree.js';
import { platform } from './platform.js';

export async function pageTrees(ctx) {
	await ctx.tables;
	await unitReady(ctx);
	const out = [];
	for (const mode of Object.keys(ctx.modes)) {
		const page = ctx.modes[mode];
		await ctx.goto(mode);
		const nav = page.navOf ? page.navOf(ctx) : page.nav;
		for (const sub of nav ? nav.flatMap(([, items]) => items) : [null]) {
			if (sub)
				await ctx.goto(mode, sub);
			// a framed page's head with it: its crumbs, its tabs, its strip and the sidebar's rows
			const over = page.over && page.over(ctx).some(([s]) => s === sub);
			const F = page.frame && (!page.framed || page.framed(ctx)) && sub && !over ? page.frame(ctx, sub) : null;
			out.push({ mode, sub, tree: snapshot([page.build(ctx)].flat(2).filter(Boolean)),
				...(F ? { frame: { crumbs: F.crumbs.map((c) => [c.pos || '', c.name || '']), tabs: F.tabs || null, strip: snapshot(F.strip ? [F.strip] : []),
					tree: F.tree ? F.tree().map((r) => [r.d, r.pos || '', r.name || '']) : null } } : {}) });
		}
	}
	return out;
}

// the unit's mode waited for, where its family reads it as it connects (a Studio Canvas)
export async function unitReady(ctx) {
	if (!ctx.machine.family.readMode)
		return;
	for (let k = 0; k < 200 && ctx.state.sdMode === undefined; k++)
		await platform.sleep(50);
}
