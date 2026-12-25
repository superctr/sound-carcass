// The host's frame round the shell (shell.js): what a player of the emulated machine puts about the editor.  The
// shell knows none of it; it is handed the frame as it starts (app.js) and asks it at the places below, each of which
// a shell without a frame answers by itself (no panel, no MACHINE tab, nothing above the status line's words).
//
//   pages               the tabs the host adds to those every machine shares: MACHINE
//   emulated            whether the editor's machine is the host's own emulated one
//   saves()             whether a file can be saved into the library's folder
//   played(fn)          fn(what) told as the unit's own panel is played: a key, the dial, a knob, its mouse, its
//                       remote, the power switch, the floppy drive, each by its name
//   above(o)            what stands above the page, a promise of it: the unit's panel (panel.js) in one of its views
//                       or put away, and the editor under it shown or put away, the window sized to the panel then.
//                       o is the shell's part of it: textGlass, midiLamp, controllers, library(page), monitor(),
//                       switchingOff(), switchedOn(), powered(power, hard), showSoon(), resumed().  It answers
//                       { panel, changed (a signal: the view changed), view() the view kept, shown() the view drawn,
//                       editor() whether the editor is shown, button() the mode bar's button for it, node() its
//                       element, show() its first drawing, showEditor(on, kept), keyDown(e), keyUp(e), blur(),
//                       failed() a machine that did not load }
//   start(failed)       the machine as the host has it at the start (none puts the editor on MACHINE); with `failed`,
//                       a machine that did not load: whether MACHINE is shown alone for it
//   up(why)             a promise of whether the machine loading behind the window runs: how far it is said in the
//                       status line meanwhile, why(text) told where it did not load
//   tone                the host's own sound into the machine's input: source(kind) 'sine' or 'sample', send(bytes)
//   portNames()         the unit's MIDI ports by the names the host ties them under, or null
//   keyDown(e), keyUp(e)  a key the host takes before the shell does (the key bindings' page waiting for one)
//   shortcut(e)         a shortcut of the host's own, with Ctrl held (the playlist's window)
//   quick()             what stands at the left of the status line: the profile playing, the playlist

import { h, signal } from './ui.js';
import { view } from './view.js';
import { machinePage, panelMedia, switchingOn, switchedOn } from './machine.js';
import { mediaPages } from './media.js';
import { makePanel } from './panel.js';
import { keyCapture } from './keys.js';
import { folders } from './libfiles.js';
import { platform } from './platform.js';

// The panel above the editor: the unit's full panel, the compact strip, or nothing, with the glass of the emulated
// unit as the host (or run.py's MAME) draws it; and the editor below it shown or put away (the panel's chevron), the
// panel and the status line left.  A headless machine has no panel, and a machine whose panel is not drawn yet
// neither: the editor is then always shown.
async function above(ctx, o) {
	const { machine, model, opt, run } = ctx;
	const hasPanel = machine.panel !== false && !machine.headless;
	const ui = { panel: 'full', editor: true };
	const changed = signal(), editorShown = signal();
	const lcd = run && hasPanel ? await platform.glass() : null;
	ui.editor = !hasPanel || platform.storage.get('xv-editor-shown') !== false;
	// where the window can be sized (scgui), it takes the panel's height while the editor is put away, and the height
	// it had again when the editor comes back
	let editorHeight = window.innerHeight;
	function fitWindow() {
		if (ui.editor || !platform.resizeWindow)
			return;
		requestAnimationFrame(() => {
			const panelEl = document.getElementById('panel'), statusEl = document.getElementById('status');
			if (ui.editor || !panelEl || !statusEl)
				return;
			const want = Math.ceil(panelEl.getBoundingClientRect().height + statusEl.getBoundingClientRect().height);
			if (want > 0 && Math.abs(want - window.innerHeight) > 1)
				platform.resizeWindow(window.innerWidth, want);
		});
	}
	// kept: the user's choice, remembered (scgui's settings); else the start's or a machine's that did not load
	function showEditor(on, kept = false) {
		on = on || !hasPanel;
		const was = ui.editor;
		ui.editor = on;
		if (kept)
			platform.storage.set('xv-editor-shown', on);
		document.body.classList.toggle('no-editor', !on);
		editorShown.emit();
		// the editor's last word goes with it
		if (!on && was)
			ctx.status('');
		if (on && !was)
			o.resumed();
		if (!platform.resizeWindow || was === on)
			return fitWindow();
		if (!on) {
			editorHeight = window.innerHeight;
			fitWindow();
		} else
			platform.resizeWindow(window.innerWidth, Math.max(editorHeight, 400));
	}
	window.addEventListener('resize', fitWindow);
	const panel = hasPanel ? await makePanel({ model, name: machine.title, strip: machine.strip, compact: machine.compact, crt: !!machine.crt, lcd, textGlass: o.textGlass, midiLamp: o.midiLamp,
		controllers: o.controllers,
		editor: { shown: () => ui.editor, toggle: () => showEditor(!ui.editor, true), signal: editorShown },
		// the card slot's and the floppy drive's media, and LIBRARY's page of them, shown with the editor
		media: platform.machine ? { ...panelMedia(ctx), library: (page) => { if (!ui.editor) showEditor(true, true); o.library(page); },
			pages: () => mediaPages(ctx) } : null,
		monitor: () => o.monitor() && ui.editor, switchingOn: () => switchingOn(ctx),
		switchingOff: o.switchingOff,
		switchedOn: () => { switchedOn(); return o.switchedOn(); },
		powered: o.powered }) : null;
	// the view asked for or kept, where the machine has it; else the full panel, or the compact one without
	const panelFirst = hasPanel && !panel.has('full') && panel.has('compact') ? 'compact' : 'full';
	ui.panel = !hasPanel ? 'none' : opt.panel || platform.storage.get('xv-editor-panel') || panelFirst;
	if (hasPanel && ui.panel !== 'none' && !panel.has(ui.panel))
		ui.panel = panelFirst;
	// the editor put away with no panel kept: a panel, with its chevron to bring the editor back, kept so
	if (hasPanel && !opt.panel && ui.panel === 'none' && !ui.editor) {
		ui.panel = panelFirst;
		platform.storage.set('xv-editor-panel', ui.panel);
	}
	// the view the panel's button shows again: the last one shown, else the first
	const shownView = () => {
		const v = ui.panel !== 'none' ? ui.panel : platform.storage.get('xv-editor-panel-shown');
		return v && v !== 'none' && panel.has(v) ? v : panelFirst;
	};
	function panelView(v, kept = false) {
		ui.panel = v;
		if (kept)
			platform.storage.set('xv-editor-panel', v);
		if (kept && v !== 'none')
			platform.storage.set('xv-editor-panel-shown', v);
		changed.emit();
		o.showSoon();
		fitWindow();
		// without a panel there is no chevron to bring the editor back
		if (v === 'none' && !ui.editor)
			showEditor(true, kept);
	}
	// the panel's split button: its name shows the panel or puts it away, the arrow chooses which view of it
	function panelButton() {
		const views = [['sb55', 'Full panel with SB-55'], ['full', 'Full panel'], ['compact', machine.crt ? 'CRT and RC-100' : 'Compact panel'],
			['crt', 'CRT only']].filter(([v]) => panel.has(v));
		const on = ui.panel !== 'none', shown = shownView();
		const label = (views.find(([v]) => v === shown) || views[0] || [null, 'Panel'])[1];
		const choose = (e) => {
			const r = e.box || { left: e.clientX, bottom: e.clientY };
			const d = view.dialog(() => [h('div', { class: 'menu-head' }, 'PANEL'),
				...views.map(([v, l]) => h('div', { class: 'combo', onclick: () => { d.close(); panelView(v, true); } },
					h('span', { class: 'tick' }, on && ui.panel === v ? '✓' : ''), l))],
			{ cls: 'ctxmenu', at: { x: r.left, y: r.bottom + 4 } });
		};
		return h('div', { id: 'panel-view', class: 'split' },
			h('button', { class: on ? null : 'off', disabled: ctx.noMachine, title: on ? 'Put the panel away' : 'Show the panel above the editor',
				onclick: () => panelView(on ? 'none' : shown, true) }, label),
			h('button', { class: 'caret', disabled: ctx.noMachine || !views.length, title: 'Which view of the panel', onclick: choose }, '▾'));
	}
	const shown = () => (ctx.noMachine || !panel ? 'none' : ui.panel);
	return {
		panel, changed, shown,
		view: () => ui.panel,
		editor: () => ui.editor,
		button: () => (hasPanel ? panelButton() : null),
		node: () => { const v = shown(); return h('header', { id: 'panel', class: `panel-${v}` }, panel ? panel.view(v) : null); },
		show: () => panelView(ui.panel),
		showEditor,
		// the computer's keys that press the panel's
		keyDown: (e) => !!panel && !e.typing && !e.dialog && !e.metaKey && panel.keyDown(e),
		keyUp: (e) => { if (panel) panel.keyUp(e); },
		blur: () => { if (panel) panel.blur(); },
		failed: () => { changed.emit(); showEditor(true); },
	};
}

export function hostFrame(ctx) {
	return {
		pages: { MACHINE: machinePage },
		emulated: !!platform.machine,
		saves: () => !!folders()[0] && !!platform.writePath,
		played: (fn) => {
			const wrap = (o, names) => {
				for (const k of names)
					if (o && typeof o[k] === 'function') {
						const f = o[k];
						o[k] = (...a) => { fn(k); return f(...a); };
					}
			};
			wrap(platform.panel, ['key', 'dial', 'knob', 'mouse', 'keys', 'power', 'floppy']);
			wrap(platform.panel && platform.panel.remote, ['key', 'dial']);
		},
		above: (o) => above(ctx, o),
		start: (failed) => (failed ? !!platform.machine && machinePage.start(ctx, true) : machinePage.start(ctx, false)),
		// an emulator's machine loading behind the window: how far it is in the status line until it runs
		up: async (why) => {
			if (!platform.machine)
				return true;
			for (;;) {
				let p = null;
				try { p = JSON.parse(platform.machine('progress') || 'null'); } catch { /* none */ }
				if (!p || p.state === 'ready' || p.state === 'none')
					return true;
				ctx.status(p.text);
				if (p.state === 'failed') {
					why(p.text);
					return false;
				}
				await platform.sleep(100);
			}
		},
		tone: platform.machine ? {
			source: (kind) => platform.machine(`tone-source ${kind}`),
			send: (bytes) => platform.machine(`tone ${bytes.join(' ')}`),
		} : null,
		portNames: () => {
			const R = platform.midi && platform.midi.routing, r = R && R.get();
			return r && Array.isArray(r.ports) && r.ports.some((x) => x) ? [...r.ports] : null;
		},
		keyDown: (e) => {
			if (!keyCapture.take || e.dialog)
				return false;
			keyCapture.take(e, true);
			return true;
		},
		keyUp: (e) => {
			if (!keyCapture.take)
				return false;
			keyCapture.take(e, false);
			return true;
		},
		// the emulator's playlist window
		shortcut: (e) => e.key.toLowerCase() === 'l' && !e.shiftKey && !e.altKey && !!platform.machine && !!platform.machine('playlist show'),
		// the profile playing (the profiles' dialog, from any page and with the editor put away) and the playlist's window
		quick: () => {
			if (!platform.machine || !platform.machine('playlist'))
				return null;
			const name = machinePage.profileName();
			return h('span', { id: 'status-quick' },
				h('button', { id: 'btn-profile', title: 'Choose, make or delete a profile', onclick: () => machinePage.pick(ctx) },
					h('span', {}, name || 'No profile'), h('span', { class: 'caret' }, '▾')),
				ctx.noMachine ? null : h('button', { id: 'btn-playlist', title: 'The playlist: Standard MIDI Files played into the machine (Ctrl+L)',
					onclick: () => platform.machine('playlist show') }, 'PLAYLIST'));
		},
	};
}
