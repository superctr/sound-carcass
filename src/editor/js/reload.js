// The editor run from its sources (scgui --editor-source): Ctrl+R asks the window to start the editor again on the
// page it is on, and a start that failed puts its error on the page.  Its own module graph, so that both work when
// one of the editor's modules does not load.

let shown = null;
const show = (text, error) => {
	if (!shown) {
		shown = document.createElement('pre');
		(document.body || document.documentElement).appendChild(shown);
	}
	shown.setAttribute('style', `position: fixed; left: 0; right: 0; top: 0; margin: 0; padding: 6px 10px; z-index: 100000; white-space: pre-wrap;
		font: 13px monospace; color: #fff; background: ${error ? '#a02020' : '#404040'}`);
	shown.textContent = text;
	if (!error)
		setTimeout(() => { if (shown && shown.textContent === text) { shown.remove(); shown = null; } }, 3000);
};

document.addEventListener('keydown', (ev) => {
	if (!ev.ctrlKey || ev.altKey || ev.metaKey || ev.shiftKey || (ev.key || '').toLowerCase() !== 'r')
		return;
	ev.preventDefault();
	ev.stopImmediatePropagation();
	if (ev.repeat)
		return;
	let busy = '';
	try {
		busy = JSON.parse(__host.machine('busy') || '{}').busy || '';
	} catch {
		busy = '';
	}
	if (busy) {
		show(`No reload: ${busy}`, false);
		return;
	}
	const s = globalThis.xv && globalThis.xv.state;
	globalThis.__reload = JSON.stringify(s ? { mode: s.mode, sub: (s.sub && s.sub[s.mode]) || null } : {});
}, true);

export async function start(modules) {
	try {
		for (const m of modules)
			await import(m);
	} catch (e) {
		show(`The editor did not start: ${e && e.message ? e.message : e}\n${(e && e.stack) || ''}\nCtrl+R reloads.`, true);
		throw e;
	}
}
