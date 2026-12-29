// scemu's platform: the editor run in QuickJS by the emulator (src/editor/host.c), which gives it globalThis.__host:
// its files, the machine's memory and MIDI, a ROM image beside the machine, and the time, which is the machine's.
// The host moves the time on through __tick, which runs the timers due, and hands over what the machine sends
// through __receive, and what the machine's inputs heard from elsewhere through __heard.  One MIDI port each way,
// the machine's, reaching its MIDI IN A to D (a Sound Canvas's port groups) and their outputs, and the machine's own ports tied to the host's devices through the emulator (routing); storage is
// kept for the session, the panel's and the editor's view in the emulator's settings, and what lasts in the host's
// file where it keeps one (scgui's window).  The confirm dialog is the editor's own, drawn in the window.

import { install, platform } from './platform.js';
import { view } from './view.js';

const H = globalThis.__host;
if (!globalThis.console) {
	const say = (...a) => H.log(a.map((x) => (typeof x === 'string' ? x : JSON.stringify(x))).join(' '));
	globalThis.console = { log: say, warn: say, error: say, info: say };
}

// the timers, by when they are due; ties by the order they were set
let timers = [], serial = 0;
globalThis.__tick = (now) => {
	for (;;) {
		const due = timers.filter((t) => t.at <= now).sort((a, b) => a.at - b.at || a.n - b.n)[0];
		if (!due)
			return;
		timers = timers.filter((t) => t !== due);
		due.fn();
	}
};

let receive = null, heard = null;
globalThis.__receive = (buffer, port) => { if (receive) receive(new Uint8Array(buffer), port | 0); };
globalThis.__heard = (buffer, port) => { if (heard) heard(new Uint8Array(buffer), port | 0); };

// the machine's MIDI ports tied to the host's devices, through the emulator's requests
const ask = (request) => {
	try { return JSON.parse(H.machine(request) || 'null'); } catch { return null; }
};
const routing = H.machine && ask('midi') ? { get: () => ask('midi'), tie: (which, name) => ask(`midi-tie ${which} ${name}`) } : null;

// the unit's panel, played through the emulator's requests
const panel = H.machine && ask('volume') ? {
	key: (name, down) => ask(`key ${name} ${down ? 1 : 0}`),
	dial: (steps) => ask(`dial ${steps}`),
	// an encoder beside the glass turned (the SD-90's V1-V3, 0-2)
	knob: (n, steps) => ask(`knob ${n} ${steps}`),
	// a panel control that stands where it is put (the Korgs' VALUE), by its number: where it stands, 0-1023, put at v
	// where given; null where the machine has no such control
	control: (n, v) => { const a = ask(v == null ? `control ${n}` : `control ${n} ${Math.round(v)}`); return a && a.value != null ? a.value : null; },
	lamps: () => {
		const a = ask('lamps');
		return a && a.lamps != null ? { lamps: a.lamps >>> 0, dim: (a.dim || 0) >>> 0, display: a.display !== false, marks: !!a.marks, power: a.power || 'on', segments: a.segments || null,
			remote: a.remote != null ? a.remote >>> 0 : null, floppy: a.floppy == null ? null : !!a.floppy,
			card: a.card == null ? null : !!a.card, protect: !!a.protect, pcm: a.pcm == null ? null : !!a.pcm } : null;
	},
	// the machine's video outputs ({ outputs: [{ name, key, aspect, size }], port, pointer, at }), and an output's frame
	// ({ width, height, generation, rgba }, without rgba where it is the generation's given)
	video: () => ask('video'),
	frame: (output, generation = 0) => {
		const f = H.video ? H.video(output, generation) : null;
		return f ? { width: f.width, height: f.height, generation: f.generation, rgba: f.pixels ? new Uint8Array(f.pixels) : null } : null;
	},
	// the firmware's pointer placed at a dot of an output's frame: whether it could be; the mouse moved and its buttons
	// (1 left, 2 right) as now held
	pointer: (output, x, y) => { const a = ask(`pointer ${output} ${Math.round(x)} ${Math.round(y)}`); return !!(a && a.placed); },
	mouse: (dx, dy, buttons) => ask(`mouse ${Math.round(dx)} ${Math.round(dy)} ${buttons}`),
	// the RC-100's keys (host/keys.c's names) and its dial
	remote: { key: (name, down) => ask(`remote ${name} ${down ? 1 : 0}`), dial: (steps) => ask(`remote-dial ${steps}`), combos: () => [] },
	// a knob of the input's (rec-level, rec-level-l, rec-level-r, sens): its place 0-127, turned to v where given
	level: (name, v) => { const a = ask(v == null ? `level ${name}` : `level ${name} ${Math.round(v)}`); return a && a.level != null ? a.level : null; },
	// a floppy image put in the drive, or the disk there taken out (no path): null, else what went wrong
	floppy: (path) => { const a = ask(path ? `floppy ${path}` : 'floppy'); return a && a.error ? a.error : a ? null : 'no answer'; },
	// keys on the machine's clock: [ms from now, name, 1 down or 0 up]
	keys: (timeline) => ask(`timeline\n${timeline.map(([t, n, d]) => `${Math.round(t)} ${n} ${d}`).join('\n')}`),
	// the power switch: off, or on with keys held through the boot and a timeline from its end; on with the profile
	// changed, the machine is made again of it (the editor started again, on `tab` where that is MACHINE or LIBRARY)
	power: (on, hold = [], timeline = [], tab = '') => ask(on ? `power 1${tab ? ` ${tab}` : ''}\nhold ${hold.join(' ')}\n${timeline.map(([t, n, d]) => `${Math.round(t)} ${n} ${d}`).join('\n')}` : 'power 0'),
	combos: () => { const a = ask('combos'); return (a && a.combos) || []; },
	volume: (v) => { const a = ask(v == null ? 'volume' : `volume ${v}`); return a ? a.volume : 127; },
	// the analog output stage's model, turned on or off where `on` is given: { on, variant, variants, forced_off }, or
	// null on a machine without one; analogVariant puts it at one of its variants by name
	analog: (on) => { const a = ask(on == null ? 'analog' : `analog ${on ? 1 : 0}`); return (a && a.analog) || null; },
	analogVariant: (name) => { const a = ask(`analog-variant ${name}`); return (a && a.analog) || null; },
} : null;

// what the emulated unit tells beside MIDI, by name (platform.js): its state as the emulator reads it where it knows
// the firmware, and its memory's named regions
const NUMBER = /^(patch|performance|rhythm)-number$/;
const unit = {
	// (whether the host tells the unit's sound mode: where it plays the unit's panel)
	modes: !!panel,
	param: (name) => {
		// the sound mode and the sound each mode is on, by the emulator's table of firmwares
		const a = panel && (name === 'play-mode' || NUMBER.test(name)) ? ask('mode') : null, kind = NUMBER.exec(name);
		if (name === 'play-mode')
			return (a && a.mode) || null;
		if (a && kind && a[kind[1]] != null)
			return a[kind[1]];
		// else a number the host reads from the unit's memory
		const v = H.number ? H.number(name) : null;
		return v == null ? null : v;
	},
	region: async (name, offset, count) => {
		const got = H.region ? H.region(name, offset, count) : null;
		return got ? { size: got.size, base: got.base, fixed: got.fixed, bytes: new Uint8Array(got.bytes) } : null;
	},
};

// the desktop's file dialogs, where the host opens them (scgui's window): each answer comes to __browsed by its id
const asked = new Map();
globalThis.__browsed = ({ id, path }) => {
	const done = asked.get(id);
	asked.delete(id);
	if (done)
		done(path);
};
const browse = H.browse ? (o) => new Promise((resolve) => {
	const id = H.browse(o);
	if (id == null)
		return resolve(null);
	asked.set(id, resolve);
}) : null;
const baseName = (path) => path.split(/[\\/]/).pop();

const PORT = { id: 'scemu', name: 'scemu' };
// storage is the session's, but for the panel shown and the editor's being shown, which the emulator keeps in its
// settings where it has them (scgui's), and what lasts (below)
const kept = new Map();
const VIEW = { 'xv-editor-panel': 'panel', 'xv-editor-shown': 'editor' };
const shown = H.machine && ask('view') ? () => ask('view') : null;
// what lasts from one session to the next, where the host keeps a file of it: the favorites, the names read by
// scanning a bank, the SC-88Pro's preset names, the views chosen, the keyboard's port, channel and octave, the programs
// added to LIBRARY's Software and the cards each ran from; written whole when one of them changes
const LASTING = /^(xv-favorites:|media-favorites:|media-recent$|software-added:|software-cards$|sysex-pins:|sysex-added:|sysex-recent:|xv-names:|sc-presets:|xv-editor-preview-|xv-editor-keys:|xv-editor-env$|xv-editor-tvf-graph$)/;
const lasting = (() => {
	try { return (H.kept && JSON.parse(H.kept() || '{}')) || {}; } catch { return {}; }
})();
// a plugin's storage, in its project, keeps the editor's view too: its pages and part (the tab is the machine's); elsewhere
// LIBRARY's place and filters last
const lasts = (key) => !!H.keep && (LASTING.test(key) || (H.keepsView ? /^xv-editor-view:/ : /^xv-editor-library:/).test(key));

// a yes or no in a dialog of the editor's: Escape or Cancel no, Enter or OK yes
const confirm = (text) => new Promise((resolve) => {
	let answer = false, was = null;
	const d = view.dialog(() => [{ tag: 'p', attrs: { style: { maxWidth: '520px', margin: '0 0 12px' } }, kids: [String(text)] },
		{ tag: 'div', attrs: { class: 'grid' }, kids: [
			{ tag: 'button', attrs: { onclick: () => d.close() }, kids: ['Cancel'] },
			{ tag: 'button', attrs: { class: 'on', onclick: () => { answer = true; d.close(); } }, kids: ['OK'] }] }], {
		onClose: () => {
			if (view.onKey === enter)
				view.onKey = was;
			resolve(answer);
		},
	});
	const enter = (e) => {
		if (e.key === 'Enter' && !e.repeat) {
			e.preventDefault();
			answer = true;
			d.close();
		} else if (was)
			was(e);
	};
	was = view.onKey;
	view.onKey = enter;
});

install({
	options: H.options,
	async load(path, as = 'json') {
		const got = H.load(path, as === 'bytes');
		if (got == null)
			return null;
		return as === 'json' ? JSON.parse(got) : as === 'bytes' ? new Uint8Array(got) : got;
	},
	storage: {
		get: (key) => {
			if (shown && VIEW[key])
				return (shown() || {})[VIEW[key]] ?? null;
			if (lasts(key))
				return lasting[key] ?? null;
			return kept.has(key) ? JSON.parse(kept.get(key)) : null;
		},
		set: (key, value) => {
			if (shown && VIEW[key])
				return void ask(`view ${VIEW[key]} ${VIEW[key] === 'editor' ? (value ? 1 : 0) : value}`);
			if (lasts(key)) {
				const was = JSON.stringify(lasting[key] ?? null), now = JSON.stringify(value ?? null);
				if (was !== now) {
					lasting[key] = JSON.parse(now);
					if (!H.keep(JSON.stringify(lasting)))
						console.warn('the editor\'s storage: not written');
				}
				return;
			}
			kept.set(key, JSON.stringify(value));
		},
	},
	midi: {
		onChange: () => {},
		async init() {},
		ports: () => ({ inputs: [PORT], outputs: [PORT] }),
		async input(id, fn) {
			receive = fn;
			return { close: () => { receive = null; } };
		},
		async output() {
			return { send: (bytes, port = 0) => H.midiSend(Uint8Array.from(bytes), port) };
		},
		// the machine's MIDI IN A to D
		reach: 4,
		routing,
		listen(fn) { heard = fn; },
	},
	confirm,
	browse,
	async saveFile(name, bytes) {
		const ext = (/\.(\w+)$/.exec(name) || [])[1];
		// (the platform's dialog, which a scenario answers in its place)
		const pick = platform.browse || browse;
		const path = pick && await pick({ kind: 'save', title: 'Save', name, filters: ext ? [[`.${ext} files`, ext]] : [] });
		if (!path)
			return null;
		if (H.writeFile(path, bytes))
			return path;
		console.warn(`${path}: not written`);
		return false;
	},
	// a file by its path, read whole (null where it cannot be), and written whole (whether it was)
	readPath: (path) => {
		const got = H.readFile(path);
		return got ? new Uint8Array(got) : null;
	},
	writePath: (path, bytes) => !!H.writeFile(path, bytes),
	async openFile(accept) {
		const exts = String(accept || '').split(',').map((x) => x.trim().replace(/^\./, '')).filter(Boolean);
		const pick = platform.browse || browse;
		const path = pick && await pick({ kind: 'open', title: 'Open', filters: exts.length ? [[exts.map((x) => `.${x}`).join(', '), exts.join(',')]] : [] });
		const got = path ? H.readFile(path) : null;
		return got ? { name: baseName(path), bytes: new Uint8Array(got) } : null;
	},
	timer: (fn, ms) => {
		const t = { fn, at: H.now() + Math.max(0, ms || 0), n: serial++ };
		timers.push(t);
		return t;
	},
	cancel: (t) => { timers = timers.filter((x) => x !== t); },
	now: () => H.now(),
	// whether the document is drawn (a window), where what only its pictures show is worth making
	drawn: () => !!H.drawn,
	// the unit's display, where the host has one
	async glass() {
		const g = H.glass && H.glass(1);
		if (!g)
			return null;
		let first = g;            // the frame this asked for, the first handed over
		return {
			width: g.width, height: g.height,
			// at `pitch` pixels a dot pitch, its dots alone where `clear`; null where the display has not changed
			frame: async (pitch = 1, clear = false) => {
				const f = first || H.glass(pitch, clear);
				first = null;
				return f && f.pixels ? { width: f.width, height: f.height, rgba: new Uint8Array(f.pixels) } : null;
			},
		};
	},
	machine: (request) => (H.machine ? H.machine(request) : null),
	async board(sock) {
		const text = H.board ? H.board('abcdefgh'.indexOf(sock)) : null;
		return text ? JSON.parse(text) : null;
	},
	resizeWindow: H.resizeWindow ? (w, h) => H.resizeWindow(Math.round(w), Math.round(h)) : null,
	panel,
	unit,
});
