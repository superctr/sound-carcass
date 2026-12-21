// The browser's platform: the query string, fetch, Web MIDI, localStorage, the browser's dialogs, a download
// and a file input, run.py's glass, memory reads and boards' contents under /run/.

import { install } from './platform.js';

const query = new URLSearchParams(location.search);
const url = (path) => (path.startsWith('run/') ? `/${path}` : path);

async function load(path, as = 'json') {
	try {
		const r = await fetch(url(path));
		if (!r.ok)
			return null;
		return as === 'json' ? await r.json() : as === 'text' ? await r.text() : new Uint8Array(await r.arrayBuffer());
	} catch {
		return null;
	}
}

// values are kept as JSON; a value stored before as a bare string reads back as that string
const storage = {
	get(key) {
		let s = null;
		try { s = localStorage.getItem(key); } catch { /* storage off */ }
		if (s == null)
			return null;
		try { return JSON.parse(s); } catch { return s; }
	},
	set(key, value) {
		try { localStorage.setItem(key, JSON.stringify(value)); } catch { /* storage off */ }
	},
};

let access = null;
const midi = {
	onChange: () => {},
	async init() {
		if (!navigator.requestMIDIAccess)
			throw new Error('this browser has no Web MIDI');
		access = await navigator.requestMIDIAccess({ sysex: true });
		access.onstatechange = () => midi.onChange();
	},
	ports() {
		if (!access)
			return { inputs: [], outputs: [] };
		const list = (m) => [...m.values()].map((p) => ({ id: p.id, name: p.name }));
		return { inputs: list(access.inputs), outputs: list(access.outputs) };
	},
	// Firefox drops what is sent before a port has finished opening, so a port is open when the promise is
	async input(id, receive) {
		const p = access && access.inputs.get(id);
		if (!p)
			return null;
		p.onmidimessage = (e) => receive(e.data);
		await p.open().catch(() => null);
		return { close: () => { p.onmidimessage = null; } };
	},
	async output(id) {
		const p = access && access.outputs.get(id);
		if (!p)
			return null;
		await p.open().catch(() => null);
		return { send: (bytes) => p.send(bytes) };
	},
};

function saveFile(name, bytes) {
	const a = document.createElement('a');
	a.href = URL.createObjectURL(new Blob([bytes], { type: 'application/octet-stream' }));
	a.download = name;
	a.click();
	return true;
}

function openFile(accept) {
	return new Promise((resolve) => {
		const input = Object.assign(document.createElement('input'), { type: 'file', accept });
		input.onchange = async () => {
			const f = input.files[0];
			resolve(f ? { name: f.name, bytes: new Uint8Array(await f.arrayBuffer()) } : null);
		};
		input.oncancel = () => resolve(null);
		input.click();
	});
}

// run.py writes MAME's screen as raw BGRA beside its size, a pixel a dot and opaque whatever the frame asks for
async function glass() {
	const dims = await load('run/glass.txt', 'text');
	const [width, height] = (dims || '').split(/\s+/).map(Number);
	if (!width || !height)
		return null;
	return {
		width, height,
		frame: async () => {
			const bgra = await load('run/glass.raw', 'bytes');
			if (!bgra || bgra.length < width * height * 4)
				return null;
			const rgba = new Uint8Array(width * height * 4);
			for (let i = 0; i < width * height; i++) {
				rgba[4 * i] = bgra[4 * i + 2];
				rgba[4 * i + 1] = bgra[4 * i + 1];
				rgba[4 * i + 2] = bgra[4 * i];
				rgba[4 * i + 3] = 255;
			}
			return { width, height, rgba };
		},
	};
}

// run.py's reads of the machine's memory
async function read(reqs) {
	const r = await fetch('/run/read', { method: 'POST', body: JSON.stringify(reqs) });
	if (!r.ok)
		throw new Error(`memory read: ${r.status}`);
	const all = new Uint8Array(await r.arrayBuffer());
	let o = 0;
	return reqs.map(([, , count, width = 8]) => {
		const n = count * width / 8;
		const b = all.slice(o, o + n);
		o += n;
		return b;
	});
}
// a board's contents, where run.py lists them (scemu-cli --board-contents)
const board = (sock) => load(`run/board/${sock}`);

install({
	options: Object.fromEntries(query),
	load, storage, midi, saveFile, openFile, glass, read, board,
	// a test replaces window.confirm, so it is looked up at each call
	confirm: async (text) => window.confirm(text),
	timer: (fn, ms) => setTimeout(fn, ms),
	cancel: (t) => clearTimeout(t),
	now: () => Date.now(),
});
