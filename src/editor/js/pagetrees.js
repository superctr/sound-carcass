// Every page of the editor as the window shows it once the unit has been read, each as its tree in JSON (tree.js):
// the browser's and scemu's host's, built from the same machine, are the same.

import { snapshot } from './tree.js';
import { platform } from './platform.js';
import { takeTabs } from './fxpage.js';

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
			takeTabs();
			out.push({ mode, sub, tree: snapshot([page.build(ctx)].flat(2).filter(Boolean)),
				...(F ? { frame: { crumbs: F.crumbs.map((c) => [c.pos || '', c.name || '']), tabs: F.tabs || null, strip: snapshot(F.strip ? [F.strip] : []),
					tree: F.tree ? F.tree().map((r) => [r.d, r.pos || '', r.name || '']) : null } } : {}) });
			out.push(...tabs(ctx, page, { mode, sub }, null));
			// its views (a block chosen on it, a dialog open over it), each a tree of its own
			for (const v of page.views ? page.views(ctx) : []) {
				takeTabs();
				const d = await v.show();
				out.push({ mode, sub, view: v.name, tree: snapshot(d && d.nodes ? d.nodes : [page.build(ctx)].flat(2).filter(Boolean)) });
				if (!(d && d.nodes))
					out.push(...tabs(ctx, page, { mode, sub }, v.name));
				if (d && d.close)
					d.close();
			}
		}
	}
	return out;
}

// an effects page's chosen panel shown as pages: each page after the first, a tree of its own (the first shown again)
function tabs(ctx, page, at, view) {
	const T = takeTabs(), out = [];
	if (!T)
		return out;
	T.names.forEach((name, i) => {
		if (i === T.shown)
			return;
		T.show(i);
		out.push({ ...at, view: `${view ? `${view} · ` : ''}${name}`, tree: snapshot([page.build(ctx)].flat(2).filter(Boolean)) });
	});
	T.show(T.shown);
	takeTabs();
	return out;
}

// the unit's mode waited for, where its family reads it as it connects (a Studio Canvas)
export async function unitReady(ctx) {
	if (!ctx.machine.family.readMode)
		return;
	for (let k = 0; k < 200 && ctx.state.sdMode === undefined; k++)
		await platform.sleep(50);
}
