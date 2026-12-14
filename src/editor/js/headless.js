// A renderer that draws nothing: the page's tree and the dialog's are kept as they are built, for scemu's host before
// its window draws them (and for checking that host against the browser).

import { install } from './view.js';

// the browser's window and document as far as the shell and the panel ask them: a size, listeners never called,
// a body to mark and no elements
if (!globalThis.window) {
	const quiet = { addEventListener() {}, removeEventListener() {} };
	globalThis.document = { ...quiet, body: { classList: { toggle() {}, add() {}, remove() {} } }, getElementById: () => null };
	globalThis.window = { ...quiet, innerWidth: 1600, innerHeight: 1000, document: globalThis.document };
	globalThis.requestAnimationFrame = () => 0;
}

export const shown = { nodes: [], page: [], dialog: null, title: '' };

install({
	onKey: () => {},
	onKeyUp: () => {},
	start(nodes) { shown.nodes = nodes; },
	page(nodes) { shown.page = nodes; },
	place: () => null,
	drop(box, build, o = {}) {
		const d = { nodes: build(), close() { if (o.onClose) o.onClose(); } };
		return d;
	},
	undrop() {},
	dialog(build, o = {}) {
		const d = {
			update() { if (shown.dialog === d) d.nodes = build(); },
			close() {
				if (shown.dialog !== d)
					return;
				shown.dialog = null;
				if (o.onClose)
					o.onClose();
			},
			nodes: build(),
			key: o.onKey || null,
			notes: !!o.notes,
		};
		shown.dialog = d;
		return d;
	},
	title(t) { shown.title = t; },
});
