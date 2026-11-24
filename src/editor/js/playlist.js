// The playlist's window (scgui's): Standard MIDI Files and Recomposer songs played into the machine, a Recomposer
// song made a Standard MIDI File as it is about to play ("Converting…" until it is), or written as one from its menu.
// The list and the player are the emulator's (src/scgui/playlist.c); this page shows them and asks for changes through
// its "playlist" requests.  Who runs the list is the emulator's control mode: the list itself, or the Sound Brush while
// it is shown, when the keys here are the Brush's own (SONG ◀ ▶, PLAY, PAUSE, STOP) and do what they do on an SB-55.
//
// A row is chosen to play with a double-click or Enter, dragged to another place, and has a menu on the right
// button; Space pauses and plays, Delete takes the selected row off the list, Ctrl+O adds files.  Files dragged in
// from the desktop go in before the row they are dropped on, or at the end (the dataTransfer's files have their
// paths where the host is scgui's window).

import { platform } from './platform.js';
import { view } from './view.js';
import { h, live, signal, watchSignal } from './ui.js';
import { SONG_FILES, isRecomposer } from './songs.js';

const ask = (request) => {
	try { return JSON.parse(platform.machine(request) || 'null'); } catch { return null; }
};
const MORE_KEY = 'xv-playlist-more';
const POLL = 200;

let st = ask('playlist') || { songs: [], current: -1, loaded: -1 };
let routing = ask('midi') || { outputs: [] };
let selected = st.current;
let drag = null;                 // a row being dragged: { from, over, moved }
let dropAt = null;               // where files dragged in from outside would go: a row they go before, or the end
let onRow = false;
let more = !!platform.storage.get(MORE_KEY);
const changed = signal();

function take(got) {
	if (!got || got.error)
		return;
	st = got;
	if (selected >= st.songs.length)
		selected = st.songs.length - 1;
	changed.emit();
}
const request = (r) => take(ask(r));

// what the window shows changes with the list, the song's place and the transport
const shown = (s) => [s.generation, s.bar, s.playing, s.paused, s.converting, s.title, s.name, Math.floor(s.position || 0), s.reset, s.map].join('|');
function poll() {
	const got = ask('playlist');
	if (got && !got.error && shown(got) !== shown(st))
		take(got);
	platform.timer(poll, POLL);
}

async function add() {
	if (!platform.browse)
		return;
	const paths = await platform.browse({ kind: 'open-many', title: 'Add Songs', filters: SONG_FILES });
	if (paths)
		request(`playlist add\n${paths}`);
}

const clock = (s) => `${Math.floor(s / 60)}:${String(Math.floor(s % 60)).padStart(2, '0')}`;
const brush = () => st.mode === 'brush';

function toolbar() {
	const key = (k) => () => request(`playlist key ${k}`);
	const b = (label, title, onclick, o = {}) => h('button', { title, onclick, ...o }, label);
	return h('div', { id: 'pl-bar' },
		b('+', 'Add Standard MIDI Files and Recomposer songs (Ctrl+O)', add, { class: 'pl-add' }),
		h('span', { class: 'pl-transport' },
			b('◀◀', brush() ? 'SONG ◀ on the Sound Brush' : 'The song before', key('prev')),
			b(st.playing && !st.paused ? '❚❚' : '▶', brush() ? 'PLAY, or PAUSE while a song plays, on the Sound Brush (Space)'
				: 'Play, pause and play on (Space)', key('toggle'), { class: st.paused ? 'on' : '' }),
			b('■', brush() ? 'STOP on the Sound Brush' : 'Stop', key('stop')),
			b('▶▶', brush() ? 'SONG ▶ on the Sound Brush' : 'The song after', key('next'))),
		h('span', { class: 'pl-right' }, b('CLEAR', 'Take every song off the list', () => request('playlist clear'), { disabled: !st.songs.length }),
		b('MORE', 'The reset before each song, the instrument map, and the devices the song goes to as well', () => {
			more = !more;
			platform.storage.set(MORE_KEY, more);
			if (more)
				routing = ask('midi') || routing;
			changed.emit();
		}, { class: more ? 'on' : '' })));
}

function nowPlaying() {
	const song = st.songs[st.loaded];
	const name = song ? (st.name || '').trim() || st.title.trim() || song.name : 'No song';
	const where = song && st.bars ? `bar ${Math.min(st.bar, st.bars)} of ${st.bars}   ${clock(st.position)} / ${clock(st.length)}` : '';
	return h('div', { id: 'pl-now' },
		h('span', { class: 'pl-title', title: song ? (name !== song.name ? `${name}\n${song.path}` : song.path) : '' }, st.paused ? `${name} (paused)` : name),
		h('span', { class: 'pl-where' }, song && st.converting ? 'Converting…' : where));
}

// a Recomposer song written as a Standard MIDI File where the dialog says
async function saveAsMidi(i) {
	const song = st.songs[i];
	const path = song && platform.browse ? await platform.browse({ kind: 'save', title: 'Save as MIDI',
		name: `${song.name.replace(/\.[^.]*$/, '')}.mid`, filters: [['Standard MIDI Files', 'mid']] }) : null;
	if (!path)
		return;
	const got = ask(`playlist export ${i}\n${path}`);
	if (got && got.error)
		console.warn(got.error);
}

function menu(i, e) {
	selected = i;
	changed.emit();
	const item = (label, run) => h('div', { class: 'combo', onclick: () => { d.close(); run(); } }, label);
	const d = view.dialog(() => [
		h('div', { class: 'menu-head' }, st.songs[i].name),
		item('Play', () => request(`playlist choose ${i}`)),
		item('Show in its folder', () => ask(`playlist folder ${i}`)),
		isRecomposer(st.songs[i].path) ? item('Save as MIDI…', () => saveAsMidi(i)) : null,
		item('Remove', () => request(`playlist remove ${i}`)),
	], { cls: 'ctxmenu', at: { x: e.clientX, y: e.clientY } });
}

function row(song, i) {
	const cls = ['plrow', i === st.current ? 'cur' : '', i === selected ? 'sel' : '',
		drag && drag.moved && i === drag.over ? (drag.over < drag.from ? 'over-up' : 'over-down') : '',
		dropAt === i ? 'over-up' : dropAt === st.songs.length && i === dropAt - 1 ? 'over-down' : ''].filter(Boolean).join(' ');
	return h('div', {
		class: cls, key: `${i}:${song.path}`, title: song.path,
		onpointerdown: (e) => {
			if (e.button === 2)
				return menu(i, e);
			if (e.button)
				return;
			selected = i;
			drag = { from: i, over: i, moved: false };
			changed.emit();
		},
		onpointerenter: () => {
			if (drag && drag.over !== i) {
				drag.over = i;
				drag.moved = true;
				changed.emit();
			}
		},
		ondblclick: () => request(`playlist choose ${i}`),
		ondragover: () => { onRow = true; dropTo(i); },
	},
	h('span', { class: 'pl-n' }, i === st.loaded ? (st.playing && !st.paused ? '▶' : '❚❚') : String(i + 1)),
	h('span', { class: 'pl-name' }, song.name));
}

// files dragged in: over a row they would go before it, elsewhere at the end
function dropTo(at) {
	if (dropAt !== at) {
		dropAt = at;
		changed.emit();
	}
}
document.addEventListener('dragover', (e) => {
	e.preventDefault();
	if (!onRow)
		dropTo(st.songs.length);
	onRow = false;
});
document.addEventListener('dragleave', (e) => { if (!e.relatedTarget) dropTo(null); });
document.addEventListener('drop', (e) => {
	e.preventDefault();
	const paths = [...((e.dataTransfer && e.dataTransfer.files) || [])].map((f) => f.path).filter(Boolean);
	const at = dropAt;
	dropTo(null);
	if (paths.length)
		request(`playlist add ${at == null || at >= st.songs.length ? '' : at}\n${paths.join('\n')}`);
});

// a drag ends where the pointer lets go: on another row the row moves there
function drop() {
	if (!drag)
		return;
	const d = drag;
	drag = null;
	if (d.moved && d.over !== d.from)
		request(`playlist move ${d.from} ${d.over}`);
	else
		changed.emit();
}

function list() {
	if (!st.songs.length)
		return h('div', { id: 'pl-list', class: 'empty' },
			h('p', {}, 'Drag files to this window to add them.'));
	return h('div', { id: 'pl-list', onpointerup: drop, onpointerleave: drop }, st.songs.map(row));
}

function settings() {
	if (!more)
		return h('div', {});
	const field = (label, kids) => h('label', { class: 'pl-field' }, h('span', {}, label), kids);
	const choose = (k, title) => h('select', { title, onchange: (e) => {
		const got = platform.midi.routing.tie(k, e.value);
		if (got && got.error)
			console.warn(got.error);
		routing = ask('midi') || routing;
		changed.emit();
	} }, h('option', { value: '' }, '—'), routing.outputs.map((n) => h('option', { value: n, selected: n === routing[k.replace('-', '_')] }, n)));
	return h('div', { id: 'pl-more' },
		field('Before each song', h('select', { title: 'The message sent before each song, kept in the profile',
			onchange: (e) => request(`playlist reset ${e.value}`) },
			(st.resets || []).map((r) => h('option', { value: r.word, selected: r.word === st.reset }, r.name)))),
		st.maps ? field('Instrument map', h('select', { title: 'The map every part plays from, whatever the song selects; kept in the profile',
			onchange: (e) => request(`playlist map ${e.value}`) },
			[['native', 'As the song selects'], ['sc55', 'SC-55 map'], ['sc88', 'SC-88 map'], ['sc88pro', 'SC-88Pro map'], ['sc8850', 'SC-8850 map']]
				.map(([w, n]) => h('option', { value: w, selected: w === st.map }, n)))) : null,
		platform.midi && platform.midi.routing ? [
			field('The song to A', choose('song-a', 'A device the song’s port A goes to as well, for a unit beside the emulated one')),
			field('The song to B', choose('song-b', 'A device the song’s port B goes to as well')),
			routing.groups === 4 ? [field('The song to C', choose('song-c', 'A device the song’s port C goes to as well')),
				field('The song to D', choose('song-d', 'A device the song’s port D goes to as well'))] : null,
		] : null);
}

function status() {
	const n = st.songs.length;
	return h('div', { id: 'pl-status' },
		h('span', {}, `${n} ${n === 1 ? 'song' : 'songs'}`),
		h('span', { class: 'pl-mode' }, brush() ? 'Run by the Sound Brush' : ''));
}

view.onKey = (e) => {
	if (e.typing || e.dialog)
		return;
	if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'o') {
		add();
		e.preventDefault();
	} else if (e.key === ' ') {
		request('playlist key toggle');
		e.preventDefault();
	} else if (e.key === 'Enter' && selected >= 0) {
		request(`playlist choose ${selected}`);
		e.preventDefault();
	} else if (e.key === 'Delete' && selected >= 0) {
		request(`playlist remove ${selected}`);
		e.preventDefault();
	} else if ((e.key === 'ArrowUp' || e.key === 'ArrowDown') && st.songs.length) {
		selected = Math.max(0, Math.min(st.songs.length - 1, selected + (e.key === 'ArrowUp' ? -1 : 1)));
		changed.emit();
		e.preventDefault();
	}
};
view.onKeyUp = () => {};
view.onBlur = () => { drag = null; };

const watch = watchSignal(changed);
// the window's rows, as the body's grid lays them out
view.start([['pl-top', toolbar], ['pl-song', nowPlaying], ['pl-rows', list], ['pl-settings', settings], ['pl-foot', status]]
	.map(([id, build]) => h('div', { id }, live(watch, build))));
platform.timer(poll, POLL);
