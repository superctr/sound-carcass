// Every page of the editor laid out, each as its elements' boxes in the window: the browser's (dom.js on its own
// DOM) and scemu's (dom.js on quickdom's), which are the same.  An element is its tag, id
// and classes, its box rounded to a tenth of a pixel; what a picture draws is not in it.

const frame = () => new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)));

function boxes(root) {
	const out = [];
	const walk = (el, path) => {
		for (const c of el.children) {
			if (c.localName === 'style' || c.localName === 'script')
				continue;
			const r = c.getBoundingClientRect();
			const name = c.localName + (c.id ? `#${c.id}` : '') + [...c.classList].map((k) => `.${k}`).join('');
			const at = `${path}/${name}`;
			if (r.width || r.height)
				out.push([at, ...[r.left, r.top, r.width, r.height].map((v) => Math.round(v * 10) / 10)]);
			if (c.namespaceURI !== 'http://www.w3.org/2000/svg' && c.localName !== 'select')
				walk(c, at);
		}
	};
	walk(root, '');
	return out;
}

export async function pageBoxes(ctx, only) {
	await ctx.tables;
	const out = [];
	for (const mode of Object.keys(ctx.modes)) {
		const page = ctx.modes[mode];
		const nav = page.navOf ? page.navOf(ctx) : page.nav;
		for (const sub of nav ? nav.flatMap(([, items]) => items) : [null]) {
			if (only && !only.includes(`${mode}/${sub}`))
				continue;
			await ctx.goto(mode, sub || undefined);
			// the editor follows the unit's mode once its ports are open, which may come after
			if (ctx.state.mode !== mode)
				await ctx.goto(mode, sub || undefined);
			await frame();
			out.push({ mode, sub, boxes: boxes(document.body) });
		}
	}
	return out;
}
