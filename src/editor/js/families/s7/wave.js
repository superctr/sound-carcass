// The S-7xx samplers' waves, WAVE's back end (wavepage.js): a sample's wave read from the emulated unit's wave memory
// as its voices address it, its points translated between the record in memory (24.8 word addresses in that memory)
// and frames counted from the sample's first word.  Offline: the edits are held on the host (the frames at hand, edited
// here), and APPLY gives the S-760 in scemu the sample whole by its Remote Mode over its SCSI target, the host its
// initiator: the mode on, the sample RECEIVEd (its record as the unit keeps it), the edited record and segments SENT at
// the same number, the mode off, the record read again.  Its other settings, its number and the partials that play
// it are kept; a length changed takes as many segments as the wave needs.  One step to undo: the sample as it was
// RECEIVEd is kept and SENT back, and the one it replaced kept for REDO.  A real unit, and the S-770, S-750 and
// SP-700, which have no Remote Mode, are shown and searched but not changed.  The loops are shown as the frames they
// play, from the first to the one after the last: a record's loop plays the words after its start up to its end.
// AUDITION plays the wave at hand, as edited, on the host.

import { platform } from '../../platform.js';
import { signal } from '../../ui.js';
import { unitRegion, unitParam, emulated } from '../../direct.js';
import { memorySource, searchLoops, framesCut, framesTrim, framesNormalize, cutPlace, trimPlace, hearFrames, onWhole } from '../../wavesrc.js';
import { pcmSource } from '../../wavepic.js';
import { toAddr } from '../../map.js';
import { ask, follow } from '../../storage.js';
import { heard } from '../../heard.js';

// a segment of wave memory, in words; the rates by the record's code; the record's bytes
export const SEGMENT = 4608;
const RATES = [48000, 44100, 24000, 22050, 30000, 15000, 32000, 16000];
const RECORD = 48, POINTS_AT = 16, TOP_AT = 40, LENGTH_AT = 42, RATE_AT = 44;
// the five points in the record's order, and the names the page gives them
export const POINTS = ['Start Point', 'Sustain Loop Start Point', 'Sustain Loop End Point', 'Release Loop Start Point', 'Release Loop End Point'];
// the frames a read of wave memory takes
const CHUNK = 65536;
// the words the unit keeps between the start and the sustain loop's end (its own page stops the start there)
const START_GAP = 4;
// Remote Mode's switch (two nibbles), answered by the unit with the same
const REMOTE = toAddr([0x01, 0x00, 0x00, 0x08]);
// how long after Remote Mode is left the unit is let be before it is asked anything
const LEFT_MS = 1000;
// a mark that outlasts the editor (started again, its window closed) while it has the unit in Remote Mode
const MARK = (ctx) => `xv-editor-remote-mode:${ctx.machine.id}`;

const le32 = (b, o) => (b[o] | (b[o + 1] << 8) | (b[o + 2] << 16) | (b[o + 3] << 24)) >>> 0;
const le16 = (b, o) => b[o] | (b[o + 1] << 8);
const put32 = (b, o, v) => { for (let i = 0; i < 4; i++) b[o + i] = (v >>> (8 * i)) & 255; };
const hex = (b) => { let s = ''; for (let i = 0; i < b.length; i++) s += (b[i] < 16 ? '0' : '') + b[i].toString(16); return s; };
const unhex = (t) => { const out = new Uint8Array(t.length >> 1); for (let i = 0; i < out.length; i++) out[i] = parseInt(t.substr(2 * i, 2), 16); return out; };

// a sample's record as the store holds it (its 96 nibbles), as the unit's 48 bytes
export function recordOf(S, at) {
	const b = S.leaf(at).bytes, out = new Uint8Array(RECORD);
	for (let i = 0; i < RECORD; i++)
		out[i] = ((b[2 * i] & 15) << 4) | (b[2 * i + 1] & 15);
	return out;
}
// what the record says: { top (its first segment), segments, rate, points (24.8 each, as they are) }
export const facts = (r) => ({ top: le16(r, TOP_AT), segments: le16(r, LENGTH_AT), rate: RATES[r[RATE_AT] & 7] || 44100,
	points: POINTS.map((x, i) => le32(r, POINTS_AT + 4 * i)) });

// ------------------------------------------------------------------ where the wave is

// the first word of wave memory as the voices address it, by the store: asked once of the emulated unit (direct.js's
// number 'sample-base', of the programs the host knows it in), else taken from the sample itself (its start's 64K block less its segments), null while unread
const bases = new WeakMap();
export async function readBase(ctx) {
	if (bases.has(ctx.store) || !emulated(ctx))
		return;
	const base = unitParam('sample-base', ctx);
	bases.set(ctx.store, base == null ? -1 : base >>> 0);
}
// sample n's first word in the voices' addresses, or null where it is not known yet
function firstWord(ctx, f) {
	if (!bases.has(ctx.store))
		return null;
	const b = bases.get(ctx.store);
	return (b >= 0 ? b : (((f.points[0] >>> 8) - f.top * SEGMENT) & ~0xffff) >>> 0) + f.top * SEGMENT;
}
// a point as frames from the sample's first word
const frameOf = (p, first) => (p >>> 8) - first;
// the record's points (frames from the first word) as the page shows them, and back: the start as it is, a loop's
// ends one on (its first frame played, the frame after its last)
const shownOf = (ps) => ps.map((p, i) => (i ? p + 1 : p));
const unshown = (ps) => ps.map((p, i) => (i ? Math.max(0, p - 1) : p));

// ------------------------------------------------------------------ the back end

// whether the editor can write this unit's samples: the S-760 in scemu, its host's Remote Mode at hand
export const writable = (ctx) => !!ctx.machine.remoteSamples && emulated(ctx) && !!ask('samples-state');
export function whyReadOnly(ctx) {
	if (!ctx.machine.remoteSamples)
		return `Read-only: the ${ctx.machine.title} has no Remote Mode`;
	if (!emulated(ctx))
		return 'Read-only: a real S-760’s Remote Mode needs a SCSI host';
	return writable(ctx) ? null : 'Read-only: this host has no SCSI host';
}

let running = false, cancelled = false;
const busy = () => running, changed = signal();
// whether an APPLY (or its UNDO) runs: the unit in Remote Mode answers no MIDI meanwhile
export const waveBusy = busy;
const run = (on) => { running = on; changed.emit(); };
// how many times a wave was changed while the editor runs
let changes = 0;
// the sources kept, by the store: the sample's record as they were made of it
const sources = new WeakMap();

// sample n's wave and its points: { at (its record's leaf), record, f (facts), first, frames (its segments whole),
// points (frames), loop }, or { why }
function sampleNow(ctx, n, at) {
	const S = ctx.store;
	if (!at || !S.leaf(at).known)
		return { why: 'Reading the sample…' };
	const record = recordOf(S, at), f = facts(record);
	if (!f.segments || f.top === 0xffff)
		return { why: 'This sample holds no wave.' };
	if (!emulated(ctx))
		return { why: 'A real unit’s wave is not read.' };
	const first = firstWord(ctx, f);
	if (first == null)
		return { why: 'Reading the sample…' };
	const frames = f.segments * SEGMENT, points = shownOf(f.points.map((p) => Math.max(0, Math.min(frames - 1, frameOf(p, first)))));
	return { at, record, f, first, frames, points, loop: [points[1], points[2]] };
}

function memoryWave(ctx, s) {
	const src = memorySource({ frames: s.frames, rate: s.f.rate, channels: 1, chunk: CHUNK, bits: 16, loop: s.loop,
		read: async (from, count) => {
			// (the emulated unit's wave memory, direct.js's region 'sample-memory': from the voices' first word on, two
			// bytes a word, the high one first)
			const got = await unitRegion(ctx, 'sample-memory', null, 2 * (s.first + from), 2 * count);
			if (!got)
				return null;
			const v = new DataView(got.buffer, got.byteOffset, got.byteLength), out = new Int16Array(count);
			for (let i = 0; i < count; i++)
				out[i] = v.getInt16(2 * i, false);
			return out;
		} });
	return Object.assign(src, { points: s.points });
}

// the edits held made on the frames at hand, in turn; the points follow a cut or a trim: { pcm, points, said } or { error }
function edited(src, edits) {
	if (!src.pcm || !src.whole())
		return { error: 'the wave is still being read' };
	let pcm = src.pcm.slice(0, src.frames), points = [...src.points], said = '';
	const frames = () => pcm.length;
	for (const e of edits) {
		const [a, z] = [Math.min(e.from, e.to), Math.max(e.from, e.to)];
		if (e.op === 'cut' || e.op === 'trim') {
			if (z - a < 1 || (e.op === 'cut' && z - a >= frames()))
				return { error: e.op === 'cut' ? 'nothing would be left' : 'nothing is selected' };
			const left = e.op === 'cut' ? frames() - (z - a) : z - a, place = e.op === 'cut' ? cutPlace : trimPlace;
			// (a loop's end is the frame after its last; its first played the second frame at the least, the record's
			// start the word before it)
			points = points.map((p, i) => (i === 2 || i === 4 ? place(Math.max(0, p - 1), a, z, left) + 1 : i ? Math.max(1, place(p, a, z, left)) : place(p, a, z, left)));
			pcm = e.op === 'cut' ? framesCut(pcm, 1, a, z) : framesTrim(pcm, 1, a, z);
		} else if (e.op === 'normalize')
			pcm = framesNormalize(pcm, 1, e.from, e.to);
		else if (e.op === 'loop') {
			points[1] = Math.max(1, a);
			points[2] = Math.max(points[1] + 1, Math.min(frames(), z));
			if (points[0] > points[2] - 1 - START_GAP)
				return { error: 'the start lies past the loop’s end' };
			said = `loop ${points[1]}–${points[2]}`;
		} else if (e.op === 'start') {
			// (the loop's end shown is the frame after its last word)
			if (e.from > points[2] - 1 - START_GAP)
				return { error: 'the start lies past the loop’s end' };
			points[0] = Math.min(frames() - 1, e.from);
			said = `start ${points[0]}`;
		} else if (e.op === 'release') {
			points[3] = Math.max(1, a);
			points[4] = Math.max(points[3] + 1, Math.min(frames(), z));
			said = `release loop ${points[3]}–${points[4]}`;
		}
	}
	return { pcm, points, said };
}

// the record and segments to SEND: the record RECEIVEd with the points the edits moved and the segments the wave takes
function toSend(got, kept, made) {
	const record = unhex(got.record), segments = Math.max(1, Math.ceil(made.pcm.length / SEGMENT)), raw = unshown(made.points);
	made.points.forEach((p, i) => {
		if (p !== kept.points[i])
			put32(record, POINTS_AT + 4 * i, (raw[i] << 8) >>> 0);
	});
	record[TOP_AT] = record[TOP_AT + 1] = 0;
	record[LENGTH_AT] = segments & 255;
	record[LENGTH_AT + 1] = segments >> 8;
	const wave = new Uint8Array(segments * SEGMENT * 2);
	for (let i = 0; i < made.pcm.length; i++) {
		wave[2 * i] = made.pcm[i] & 255;
		wave[2 * i + 1] = (made.pcm[i] >> 8) & 255;
	}
	return { record: hex(record), wave: hex(wave), segments };
}

// a job of the host's (samples-remote) to its end, its segments said: null, or why not
function job(ctx, request, say) {
	const r = ask(request);
	if (!r || r.error)
		return Promise.resolve(r ? r.error : 'no answer');
	return new Promise((done) => follow(ctx, '', () => done(null), (why) => done(why || 'not done'),
		(s) => { if (s.total > 0) say(`${Math.round(100 * s.done / s.total)} %`); }));
}

// Remote Mode switched, once the unit is in reach (left even where the editor still holds its messages back, after a
// while): whether it answered
async function remoteMode(ctx, on) {
	for (let t = 0; t < 100 && !ctx.midi.reaches(); t++)
		await platform.sleep(100);
	const echo = heard(ctx, (addr, data) => (addr === REMOTE && data.length >= 2 ? (data[0] << 4 | data[1]) === (on ? 1 : 0) : undefined), 5000);
	const body = [0x01, 0x00, 0x00, 0x08, 0, on ? 1 : 0];
	const sum = (0x80 - (body.reduce((a, b) => a + b, 0) & 0x7f)) & 0x7f;
	if (!ctx.midi.dt1(REMOTE, body.slice(4)) && (on || !ctx.midi.out([...ctx.midi.header(0x12), ...body, sum, 0xf7])))
		return false;
	return !!(await echo);
}

// Remote Mode left where an editor before this one had the unit in it and was gone before it left (its mark kept)
export async function leftInRemote(ctx) {
	if (!ctx.machine.remoteSamples || !platform.storage.get(MARK(ctx)))
		return;
	ctx.status('Leaving Remote Mode…');
	if (await remoteMode(ctx, false))
		platform.storage.set(MARK(ctx), null);
	await platform.sleep(LEFT_MS);
}

// Inside Remote Mode, the unit's panel locked: fn(say) run, the mode left whatever happens; null, or why not
async function inRemote(ctx, word, fn) {
	const say = (s) => ctx.status(`${word}, the unit’s panel locked: ${s}…`);
	platform.storage.set(MARK(ctx), true);
	say('entering');
	// (asked again once after a pause: a unit just out of the mode, or busy with its screen, may let it pass)
	let entered = await remoteMode(ctx, true);
	if (!entered) {
		await remoteMode(ctx, false);
		await platform.sleep(LEFT_MS);
		entered = await remoteMode(ctx, true);
	}
	if (!entered) {
		await remoteMode(ctx, false);
		return 'the unit did not enter Remote Mode';
	}
	let why = null;
	try {
		why = await fn(say);
	} catch (err) {
		why = String(err && err.message ? err.message : err);
	} finally {
		ctx.status(`${word}: leaving Remote Mode…`);
		// (asked again once after a pause: a unit still busy with the SEND it took may let it pass)
		if ((await remoteMode(ctx, false)) || (await platform.sleep(LEFT_MS), await remoteMode(ctx, false)))
			platform.storage.set(MARK(ctx), null);
		else if (!why)
			why = 'the unit did not leave Remote Mode';
		// (the unit answers no request for a moment after it, its screen drawn again)
		await platform.sleep(LEFT_MS);
	}
	return why;
}

// sample n RECEIVEd: { record, wave } in hex, or why not
async function receive(ctx, n, say) {
	say('reading the sample');
	const why = await job(ctx, `samples-remote receive ${n}`, (p) => say(`reading the sample, ${p}`));
	if (why)
		return why;
	const got = ask('samples-remote-data');
	return got && got.number === n ? got : 'the host kept no sample';
}
// a sample SENT at n: null, or why not
async function send(ctx, n, s, say, what = 'writing the sample') {
	say(what);
	return job(ctx, `samples-remote send ${n}\n${s.record}\n${s.wave}`, (p) => say(`${what}, ${p}`));
}

// the sample's record read again (asked again where the unit does not answer at once), and its wave with it; sent:
// whether a SEND took, so that the edits held on the wave as it was are let go
async function readAgain(ctx, at, sent) {
	for (let k = 0; k < 3 && !(await ctx.store.read(at)); k++)
		await platform.sleep(LEFT_MS);
	if (sent) {
		changes++;
		sources.delete(ctx.store);
	}
}

const segmentsOf = (s) => { const r = unhex(s.record); return le16(r, LENGTH_AT); };
// why a SEND of `want` over the sample `had` failed, and the sample put back: in words
function notSent(ctx, n, want, had, sent, say) {
	return send(ctx, n, had, say, 'putting the sample back').then((back) => {
		const put = back ? `, and not put back: ${back}` : '';
		return cancelled ? `cancelled${put}` : /refused/.test(sent) && segmentsOf(want) > segmentsOf(had) ? `the unit has no room for ${segmentsOf(want)} segments${put}`
			: `${sent}${put}`;
	});
}

// the sample at n given the other kept (an undo or a redo): the one there now kept in its place; whether it was
function swapper(ctx, n, at, label, pair) {
	return async (done) => {
		if (running)
			return false;
		run(true);
		cancelled = false;
		ctx.render(false);
		let swapped = false;
		const word = `APPLY ${done}`;
		const why = await inRemote(ctx, word, async (say) => {
			const now = await receive(ctx, n, say);
			if (typeof now === 'string')
				return now;
			const want = pair.other;
			const sent = await send(ctx, n, want, say);
			// (a SEND broken off or refused has left the slot empty: the sample as it was is SENT back whole)
			if (sent)
				return notSent(ctx, n, want, now, sent, say);
			pair.other = { record: now.record, wave: now.wave };
			swapped = true;
			return null;
		});
		await readAgain(ctx, at, swapped);
		run(false);
		cancelled = false;
		ctx.status(why ? `${word}: ${label()} not changed: ${why}.` : `${word}: ${label()}.`);
		ctx.render(false);
		return swapped;
	};
}

// The S-7xx's WAVE as wavepage.js asks it.  o: rec(n) a sample's leaf, label(n)
export function s7Wave(o) {
	const B = {
		kind: 'offline',
		held: new Map(),
		codes: { cut: 'cut', trim: 'trim', normalize: 'normalize', loop: 'loop', start: 'start', release: 'release' },
		whyNot: 'The sample’s wave is not read',
		busy,
		changed,
		readOnly: (ctx) => whyReadOnly(ctx),
		// (the sample's own, not its place: the unit moves a sample as others are SENT)
		key: (ctx, n) => {
			const at = o.rec(ctx, n), s = sampleNow(ctx, n, at);
			if (s.why)
				return `${changes} ${at && ctx.store.leaf(at).known ? hex(recordOf(ctx.store, at)) : ''}`;
			const r = s.record.slice();
			r.fill(0, POINTS_AT, POINTS_AT + 4 * POINTS.length);
			r[TOP_AT] = r[TOP_AT + 1] = 0;
			return `${changes} ${hex(r)} ${s.points.join(' ')}`;
		},
		source: (ctx, n) => {
			const at = o.rec(ctx, n), s = sampleNow(ctx, n, at);
			if (s.why) {
				if (!bases.has(ctx.store) && emulated(ctx))
					readBase(ctx).then(() => ctx.render(false));
				return s;
			}
			const k = `${n} ${hex(s.record)} ${s.first}`, had = sources.get(ctx.store);
			if (!had || had.k !== k)
				sources.set(ctx.store, { k, s, src: memoryWave(ctx, s) });
			return sources.get(ctx.store).src;
		},
		draft: (ctx, n, edits) => {
			const src = B.source(ctx, n);
			if (src.why)
				return { error: src.why };
			src.peaks(0, src.frames, 1);
			if (!src.whole()) {
				onWhole(src, () => ctx.render(false));
				return { error: 'the wave is still being read', wait: true };
			}
			const made = edited(src, edits);
			if (made.error)
				return made;
			return Object.assign(pcmSource(made.pcm, 1, src.rate), { loop: [made.points[1], made.points[2]], points: made.points, edited: true, said: made.said, made });
		},
		drop: () => {},
		audition: (ctx, n, from, to, loop, isEdited) => {
			const src = B.source(ctx, n);
			if (src.why || !src.whole())
				return null;
			const w = isEdited ? B.draft(ctx, n, (B.held.get(n) || { wave: { list: [] } }).wave.list) : null;
			return hearFrames(w && w.made ? w.made.pcm : src.pcm.subarray(0, src.frames), src.rate, from, to, loop);
		},
		findLoops: async (ctx, n, start, end, window, tempo, isEdited) => {
			const src = B.source(ctx, n);
			if (src.why)
				return src.why;
			src.peaks(0, src.frames, 1);
			for (let t = 0; t < 600 && !src.whole(); t++)
				await platform.sleep(50);
			if (!src.whole())
				return 'the wave is not read';
			const w = isEdited ? B.draft(ctx, n, (B.held.get(n) || { wave: { list: [] } }).wave.list) : null;
			const pcm = w && w.made ? w.made.pcm : src.pcm.subarray(0, src.frames);
			return searchLoops(pcm, 1, pcm.length, start, end, window);
		},
		cancel: () => {
			if (!running || cancelled)
				return;
			cancelled = true;
			ask('samples-cancel');
		},
		// the edits held, made and SENT as one; undone by the sample as it was RECEIVEd
		apply: async (ctx, n, pend) => {
			if (running)
				return;
			const at = o.rec(ctx, n), src = B.source(ctx, n);
			const made = src.why ? { error: src.why } : edited(src, pend.wave.list);
			const label = () => o.label(ctx, n);
			if (made.error)
				return ctx.status(`APPLY: ${label()} not changed: ${made.error}.`);
			run(true);
			cancelled = false;
			ctx.render(false);
			let before = null;
			const why = await inRemote(ctx, 'APPLY', async (say) => {
				const got = await receive(ctx, n, say);
				if (typeof got === 'string' || cancelled)
					return cancelled ? 'cancelled' : got;
				const kept = sources.get(ctx.store).s;
				before = { record: got.record, wave: got.wave };
				const out = toSend(got, kept, made);
				const sent = await send(ctx, n, out, say);
				if (!sent)
					return null;
				const why = await notSent(ctx, n, out, before, sent, say);
				before = null;
				return why;
			});
			await readAgain(ctx, at, !!before);
			run(false);
			cancelled = false;
			if (!why && before) {
				const pair = { other: before };
				const swap = swapper(ctx, n, at, label, pair);
				ctx.store.pushAction({ kind: 'wave', busy, undo: () => swap('undone'), redo: () => swap('done again') }, true);
				pend.revert();
				ctx.status(`APPLY: ${label()}.`);
			} else
				ctx.status(`APPLY: ${label()} not changed: ${why || 'not done'}.`);
			ctx.render(false);
		},
	};
	return B;
}
