// A wave's sources for its picture (wavepic.js): what a page's back end (wavepage.js) hands the picture, of any machine.
//
// hostSource(got, ask) -> a wave the host answers for: got its facts (frames, rate, channels, loop, events, serial),
// ask.peaks(k) and ask.zero(at) the host's answers to the peaks of a stretch ('FROM TO BINS') and the zero crossing
// nearest a frame; the last peaks asked kept.
// memorySource(o) -> a wave that fills in as it arrives: o.frames, o.rate, o.channels, o.read(from, count) (a promise
// of the frames from-to as 16-bit integers, interleaved, or null), o.chunk the frames a read; what is held answered,
// zero where nothing is, the rest asked for as the picture shows it, `changed` emitted as each part comes in; `bits`
// what the frames are worth.  `zero` answers where its stretch is held, else asks for it and answers none; whole()
// whether every part is held, settled() whether no part's read is under way.
//
// A source may hold only part of its wave: { changed (a signal: more has come), bits } beside a source's own.
//
// searchLoops(pcm, channels, frames, start, end, window) -> loops searched in frames at hand (a source's pcm).
// framesCut, framesTrim, framesNormalize, cutPlace, trimPlace: a wave's frames edited where they are at hand (16-bit,
// interleaved), as the host's wave_edit does them: a new array each, and where a frame goes after a cut or a trim.
// onWhole(src, fn): fn called once a memorySource holds every part (at once where it does), once however often asked.
// hearFrames(pcm, rate, from, to, loop) -> frames at hand (16-bit, mono) heard on the host's player: a function that
// stops it, or null where the host plays none.

import { signal } from './ui.js';
import { pcmSource, HEADROOM_DB } from './wavepic.js';
import { ask } from './storage.js';

export function hostSource(got, ask, edited = false) {
	let last = null;
	const zero = (at) => { const r = ask.zero(Math.round(at)); return r && r.at != null ? r.at : -1; };
	return { frames: got.frames, rate: got.rate, channels: got.channels, loop: got.loop || null, events: got.events || [], serial: got.serial, edited, zero,
		peaks: (from, to, bins) => {
			const k = `${Math.floor(from)} ${Math.ceil(to)} ${bins}`;
			if (!last || last.k !== k) {
				const r = ask.peaks(k);
				last = { k, p: (r && r.peaks ? r.peaks : []).map((c) => c.map((v) => v / 32768)) };
			}
			return last.p;
		} };
}

export function memorySource(o) {
	const ch = Math.max(1, o.channels), frames = o.frames, chunk = Math.max(1, o.chunk || 65536);
	const parts = Math.ceil(frames / chunk), pcm = new Int16Array(frames * ch);
	// each part: 0 not asked, 1 asked, 2 held, 3 refused
	const state = new Uint8Array(parts), changed = signal(), inner = pcmSource(pcm, ch, o.rate);
	const ask = (from, to) => {
		for (let c = Math.max(0, Math.floor(from / chunk)); c < Math.min(parts, Math.ceil(to / chunk)); c++) {
			if (state[c])
				continue;
			state[c] = 1;
			const at = c * chunk, count = Math.min(chunk, frames - at);
			Promise.resolve(o.read(at, count)).then((got) => {
				state[c] = got && got.length >= count * ch ? 2 : 3;
				if (state[c] === 2)
					pcm.set(got.subarray ? got.subarray(0, count * ch) : got.slice(0, count * ch), at * ch);
				changed.emit();
			}, () => { state[c] = 3; changed.emit(); });
		}
	};
	return { frames, rate: o.rate, channels: ch, bits: o.bits || 16, changed, loop: o.loop || null, events: [],
		// whether every part is held; whether every part asked is in or refused
		whole: () => state.every((x) => x === 2),
		settled: () => state.every((x) => x !== 1),
		peaks: (from, to, bins) => { ask(from, to); return inner.peaks(from, to, bins); },
		zero: (at) => {
			const c = Math.floor(Math.max(0, Math.min(frames - 1, at)) / chunk);
			if (state[c] !== 2 || (c > 0 && state[c - 1] !== 2 && at - c * chunk < 4096) || (c + 1 < parts && state[c + 1] !== 2 && (c + 1) * chunk - at < 4096)) {
				ask(at - 4096, at + 4096);
				return -1;
			}
			return inner.zero(at);
		},
		// the frames held, interleaved (zero where not yet read)
		pcm };
}

const waiting = new WeakSet();
export function onWhole(src, fn) {
	if (src.whole())
		return fn();
	if (waiting.has(src))
		return;
	waiting.add(src);
	const off = src.changed.on(() => {
		if (src.whole()) {
			off();
			waiting.delete(src);
			fn();
		}
	});
}

// loops whose ends are rising zero crossings within `window` frames of start and end, the best joins first: the frames
// about the end against those about the start (where the loop goes back to), 0-1000
const JOIN = 128;
export function searchLoops(pcm, ch, frames, start, end, window) {
	const m = (f) => { let v = 0; for (let c = 0; c < ch; c++) v += pcm[f * ch + c]; return v; };
	const rises = (a, z) => {
		const out = [];
		for (let f = Math.max(JOIN + 1, a); f < Math.min(frames - JOIN, z); f++)
			if (m(f - 1) < 0 && m(f) >= 0)
				out.push(f);
		return out;
	};
	const S = rises(start - window, start + window), E = rises(end - window, end + window), found = [];
	for (const s of S)
		for (const e of E) {
			if (e - s < 2 * JOIN)
				continue;
			let d = 0, w = 0;
			for (let k = -JOIN; k < JOIN; k++) {
				const a = m(s + k), b = m(e + k);
				d += (a - b) * (a - b);
				w += a * a + b * b;
			}
			found.push({ start: s, end: e, match: w ? Math.max(0, Math.round(1000 * (1 - d / w))) : 0, beats: 0 });
		}
	return found.sort((x, y) => y.match - x.match).slice(0, 8);
}

// ------------------------------------------------------------------ frames edited at hand

const ordered = (frames, from, to) => { const a = Math.min(from, to), z = Math.max(from, to); return [Math.min(a, frames), Math.min(z, frames)]; };
// frames from-to removed, the rest closed up
export function framesCut(pcm, ch, from, to) {
	const [a, z] = ordered(pcm.length / ch, from, to), out = new Int16Array(pcm.length - (z - a) * ch);
	out.set(pcm.subarray(0, a * ch));
	out.set(pcm.subarray(z * ch), a * ch);
	return out;
}
// frames from-to alone kept
export function framesTrim(pcm, ch, from, to) {
	const [a, z] = ordered(pcm.length / ch, from, to);
	return pcm.slice(a * ch, z * ch);
}
// frames from-to (the whole where they are the same) scaled so that their peak is full scale less HEADROOM_DB
export function framesNormalize(pcm, ch, from, to) {
	const frames = pcm.length / ch;
	const [a, z] = from === to ? [0, frames] : ordered(frames, from, to), out = pcm.slice();
	let peak = 0;
	for (let k = a * ch; k < z * ch; k++)
		peak = Math.max(peak, Math.abs(pcm[k]));
	if (!peak)
		return out;
	const gain = 32767 * Math.pow(10, -HEADROOM_DB / 20) / peak;
	for (let k = a * ch; k < z * ch; k++)
		out[k] = Math.max(-32768, Math.min(32767, Math.floor(pcm[k] * gain + 0.5)));
	return out;
}
// where frame f is after a cut or a trim of from-to, within the frames left
export const cutPlace = (f, from, to, left) => Math.min(f < from ? f : f < to ? from : f - (to - from), left - 1);
export const trimPlace = (f, from, to, left) => Math.min(f < from ? 0 : f - from, left - 1);

// ------------------------------------------------------------------ frames heard

// (only what is heard is sent: the stretch, and for a loop the half second before it; a minute at most)
export function hearFrames(pcm, rate, from, to, loop) {
	const frames = pcm.length;
	let a = from != null && to > from ? Math.max(0, Math.floor(from)) : 0, z = from != null && to > from ? Math.min(frames, Math.ceil(to)) : frames;
	if (z <= a || !rate)
		return null;
	const lead = loop ? Math.min(a, rate >> 1) : 0, end = loop ? z : Math.min(z, a + 60 * rate), hex = [];
	for (let i = a - lead; i < end; i++) {
		const v = pcm[i] & 0xffff, lo = v & 255, hi = v >> 8;
		hex.push((lo < 16 ? '0' : '') + lo.toString(16) + (hi < 16 ? '0' : '') + hi.toString(16));
	}
	const r = ask(`samples-hear ${rate} ${lead} ${end - a + lead}${loop ? ' loop' : ''}\n${hex.join('')}`);
	return r && !r.error ? () => ask('samples-stop') : null;
}
