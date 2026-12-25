// The host's storage requests as the editor asks them (scgui's samples-* and folder-show, host/storage.h): a request
// answered, the state of its jobs, a job followed to its end, a folder opened in the desktop's file browser.

import { h } from './ui.js';
import { platform } from './platform.js';

export const ask = (request) => {
	const got = platform.machine ? platform.machine(request) : null;
	try { return got ? JSON.parse(got) : null; } catch { return null; }
};
// the host's storage, where it has it (scgui)
export const hostHas = () => !!(platform.machine && ask('samples-state'));
// whether the host opens a folder in the desktop's file browser, asked once; and a folder opened there (null, or why not)
let showing = null;
export const canShowFolder = () => (showing != null ? showing : (showing = !!(platform.machine && (ask('folder-show') || {}).can)));
export const showFolder = (path) => {
	const r = ask(`folder-show ${path}`);
	return !r ? 'no answer' : r.error || null;
};
// a small button opening a folder in the file browser, where the host can; disabled without a path
export const showButton = (path, status, label = 'OPEN') => (canShowFolder() ? h('button', { class: 'showdir', disabled: !path,
	title: path ? `Open ${path} in the file browser` : 'No folder', onclick: () => {
		const why = showFolder(path);
		if (why && status)
			status(`The folder is not opened: ${why}.`);
	} }, label) : null);
export const state = () => ask('samples-state') || {};

// a job of the host's followed until it ends: then() once done, failed(why) else, each(state) meanwhile
export function follow(ctx, doing, then, failed, each) {
	const wait = () => {
		const s = state().job || {};
		if (s.state === 'busy') {
			if (each)
				each(s);
			else if (s.total > 1)
				ctx.status(`${doing}: ${Math.round(100 * s.done / s.total)}%…`);
			return platform.timer(wait, 250);
		}
		if (s.state === 'failed') {
			if (failed)
				return failed(s.error);
			return ctx.status(`${doing}: not done. ${s.error}.`);
		}
		then();
	};
	platform.timer(wait, 120);
}
