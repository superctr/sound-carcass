// A CD-ROM drive's transport, for a machine whose firmware plays no disc itself (and beside the S-760's own CD Player,
// which drives the same drive): the host's cd-player request, asked while a transport is shown.  The disc is heard on
// the main output and feeds the DIGITAL IN, so a track playing can be sampled; the host's own player (the SD-90's)
// feeds the DIGITAL IN or the INPUT alone.  MONITOR shows it for whatever audio disc is in a drive,
// with the disc's level in the main output under the keys; LIBRARY's contents pane for the disc it lists when that one
// is in.

import { h, live, signal, watchSignal, section } from './ui.js';
import { platform } from './platform.js';

const changed = signal();
let now = null, key = '', polling = false;

function ask(verb) {
	let r = null;
	try { r = JSON.parse(platform.machine(`cd-player${verb ? ` ${verb}` : ''}`) || 'null'); } catch { /* none */ }
	const got = r && !r.error ? r : null, k = JSON.stringify(got);
	if (k !== key) {
		key = k;
		now = got;
		changed.emit();
	}
	return got;
}

function poll() {
	ask('');
	platform.timer(poll, now && now.state === 'playing' ? 250 : 1000);
}

// the drive's state now: { drive, path, state, track, sector, lead_out, tracks }, null where the host has none
export function cdState() {
	if (!platform.machine)
		return null;
	if (!polling) {
		polling = true;
		ask('');
		platform.timer(poll, 500);
	}
	return now;
}
export const cdChanged = changed;
export const cdPlay = (track) => ask(`play ${track}`);

const clock = (sectors) => {
	const s = Math.max(0, Math.floor(sectors / 75));
	return `${String(Math.floor(s / 60)).padStart(2, '0')}:${String(s % 60).padStart(2, '0')}`;
};

// the keys and the place: previous, back, play or pause, stop, on, next, and for the host's own player round the
// track or not; "Track 2 of 5 · 01:23 / 04:56"
function transport(d) {
	const audio = d.tracks.filter((t) => t.audio), t = d.tracks.find((x) => x.n === d.track);
	const at = t && t.audio ? `Track ${t.n} of ${d.tracks[d.tracks.length - 1].n} · ${clock(d.sector - t.start)} / ${clock(t.sectors)}`
		: `${audio.length} audio track${audio.length === 1 ? '' : 's'}`;
	const key = (label, verb, title, on) => h('button', { class: on ? 'on' : '', title, onclick: () => ask(verb) }, label);
	return h('div', { class: 'cdp' },
		h('div', { class: `cdp-keys${d.player ? ' loops' : ''}` },
			key('|◁', 'prev', 'The start of the track, or the track before'),
			key('−10', 'skip -10', 'Ten seconds back'),
			d.state === 'playing' ? key('❙❙', 'pause', 'Pause', true) : key('▶', 'play', d.state === 'paused' ? 'Go on' : 'Play'),
			key('■', 'stop', 'Stop'),
			key('+10', 'skip 10', 'Ten seconds on'),
			key('▷|', 'next', 'The next track'),
			d.player ? key('↻', `loop ${d.loop ? 0 : 1}`, 'Go round the track it plays', d.loop) : null),
		h('div', { class: 'cdp-at' }, `${at}${d.state === 'paused' ? ' · paused' : ''}`));
}

// a gain's place as decibels: 100 as it comes, 0.4 dB a step below it, 12 dB over the 27 above
export const gainText = (v) => {
	const db = v < 100 ? (v - 100) * 0.4 : (v - 100) * 12 / 27;
	return v <= 0 ? 'off' : `${db > 0 ? '+' : ''}${db.toFixed(1)} dB`;
};

// a level's slider, 0-127, its default marked under the track and its value dimmed there: send(v) as it moves, and with
// the default (or o.back, what puts it back, such as 'default') on a double click or a click on the mark; o.text the
// value's words (its place), o.title
export function levelSlider(value, def, send, o = {}) {
	const back = () => send(o.back != null ? o.back : def);
	return h('div', { class: `gain${value === def ? ' dflt' : ''}`, title: o.title || '' },
		h('div', { class: 'gain-track' },
			h('input', { type: 'range', min: 0, max: 127, step: 1, value, oninput: (e) => send(Number(e.value)), ondblclick: back }),
			h('div', { class: 'gain-marks' }, h('b', { style: { left: `${(def * 100) / 127}%` }, title: 'Back to the default', onclick: back }))),
		h('span', { class: 'gain-v' }, o.text ? o.text(value) : `${value}`));
}

// the disc's level in the main output, sent as the slider moves (the host's gain cd, MACHINE's Audio page's too); a
// double click or the mark puts it back as it comes
function monitorLevel(d) {
	const send = (v) => {
		try { platform.machine(`gain cd ${v}`); } catch { /* none */ }
		ask('');
	};
	return h('div', { class: 'cdp-level', title: 'How loud the disc is in the main output: all the way down is silent, and it still feeds DIGITAL IN' },
		h('label', {}, 'Monitor'), levelSlider(d.gain, 100, send, { text: gainText }));
}

const hasAudio = (d) => !!(d && (d.drive >= 0 || d.player) && d.tracks.some((t) => t.audio));

// MONITOR's: whatever audio disc is in a drive, named by its file
export function cdSection() {
	if (!platform.machine)
		return null;
	cdState();
	return h('div', {}, live(watchSignal(changed), () => {
		const d = now;
		// a live part is always an element: an empty one, hidden, while no audio disc is in a drive
		if (!hasAudio(d))
			return h('div', { style: { display: 'none' } });
		const name = d.path.replace(/^.*[\\/]/, '');
		return h('div', { style: { marginBottom: '16px' } }, section('CD PLAYER', d.player ? null : `SCSI ${d.drive}`, h('div', { class: 'hint cdp-name', title: d.path }, name),
			transport(d), d.player ? null : monitorLevel(d)));
	}));
}

// LIBRARY's: the disc listed, where it is the one in a drive; null else
export function cdBar(path) {
	const d = cdState();
	return hasAudio(d) && d.path === path ? transport(d) : null;
}
