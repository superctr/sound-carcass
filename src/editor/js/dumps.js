// A Korg's exclusive messages into the running machine: a program or combination to its edit buffer, where it is heard at
// once and nothing stored is touched, and whole banks into its memory, or an M1's onto the memory card, once that is
// agreed to.  Only the dumps listed here are sent, one file or entry at a time.  The machine answers each message on its
// own global channel, which a mode request sent on all sixteen finds; one that answers nothing does not take exclusive
// messages.

import { h } from './ui.js';
import { platform } from './platform.js';
import * as syx from './syx.js';
import { view } from './view.js';

// a DRUMS program's file and its kit's question (families/korg_ai/copy.js's, which tells them here)
let drums = { file: () => null, sendKit: async () => {} };
export const drumFiles = (o) => { drums = o; };

const REQUEST = 0x12, MODE = 0x42, CHANGE = 0x4e;
const PROGRAM = 0x40, COMBINATION = 0x49;
const MODES = { [PROGRAM]: 2, [COMBINATION]: 0 }, MODE_NAMES = { 0: 'COMBI', 2: 'PROG' };
const M1 = 0x19;
const WIRE = 0.32;                    // ms a byte
const one = (m) => m[4] in MODES;
// what a dump fills, by its function; an M1's says in the byte after it whether that is the memory card's (bit 0) and
// whether its memory is split into 50 programs and 50 combinations (bit 1)
const flags = (m, id) => (id === M1 && m[4] !== 0x52 && !one(m) ? m[5] : 0);
const what = (m, id) => {
	const half = flags(m, id) & 2;
	return { 0x4c: half ? 'all 50 programs' : 'all programs', 0x4d: half ? 'all 50 combinations' : 'all combinations',
		0x48: 'all songs and patterns', 0x52: 'the drum kits', 0x51: id === M1 ? 'the global settings and drum kits' : 'the global settings',
		0x50: 'all its programs, combinations, drum kits, songs and global settings' }[m[4]];
};
const listed = (all) => (all.length > 1 ? `${all.slice(0, -1).join(', ')} and ${all[all.length - 1]}` : all[0]);
const count = (n, thing) => `${n} ${thing}${n === 1 ? '' : 's'}`;

// the answers to a message
const ANSWERS = {
	0x21: { ok: true }, 0x23: { ok: true },
	0x22: { why: (title) => `the ${title} could not write it: its memory may be protected (GLOBAL)` },
	0x24: { why: (title) => `the ${title} refused it: its memory may be protected (GLOBAL)` },
	0x26: { why: (title) => `the ${title} found it malformed: the file may be damaged` },
};

// the send under way: { name, long, cut(why), note, until }, the note shown in place of its progress for a moment
let sending = null;
// whether one is under way: the editor's own messages wait behind it (families/korg_ai/store.js)
export const sendingNow = () => !!sending;

// a message or more out, and the first answer `wanted` takes: { d }, or { why } where none came within `ms`
function asked(ctx, messages, wanted, ms) {
	return new Promise((done) => {
		const end = (r) => {
			platform.cancel(t);
			ctx.midi.answered = null;
			if (sending)
				sending.cut = null;
			done(r);
		};
		if (sending && sending.lost)
			return void done({ why: sending.lost });
		const t = platform.timer(() => end({ why: `no answer from the ${ctx.machine.title}` }), ms);
		ctx.midi.answered = (d) => { if (wanted(d)) end({ d }); };
		if (sending)
			sending.cut = (why) => end({ why });
		if (!messages.every((m) => ctx.midi.send(m) !== false))
			end({ why: 'it finds no room behind what still waits to go out', unsent: true });
	});
}

const own = (d, id) => d[0] === 0xf0 && d[1] === 0x42 && (d[2] & 0xf0) === 0x30 && d[3] === id;

// the machine's channel and mode, or { why }
async function found(ctx, id) {
	const all = Array.from({ length: 16 }, (_, ch) => [0xf0, 0x42, 0x30 | ch, id, REQUEST, 0xf7]);
	const r = await asked(ctx, all, (m) => own(m, id) && m[4] === MODE, 1500);
	return r.d ? { channel: r.d[2] & 15, mode: r.d[5] } : r;
}

// a message sent and answered: null, or { why } it was not taken, `unsent` where it never went out
async function taken(ctx, id, message, ms) {
	const r = await asked(ctx, [message], (m) => own(m, id) && m[4] in ANSWERS, ms);
	const a = r.d && ANSWERS[r.d[4]];
	return a ? (a.ok ? null : { why: a.why(ctx.machine.title) }) : r;
}

// the messages of a file's or an entry's bytes that are the machine's
export const dumpsIn = (ctx, bytes) => syx.exclusivesOf(bytes).filter((m) => own(m, ctx.machine.dumps));

const powerNow = () => { try { return JSON.parse(platform.machine('power')).power; } catch { return null; } };

async function send(ctx, name, msgs, rest) {
	const id = ctx.machine.dumps, title = ctx.machine.title;
	if (powerNow() === 'off')
		return `${name}: not sent. The ${title} is switched off.`;
	if (ctx.midi.held)
		return `${name}: not sent. ${ctx.reach ? ctx.reach.why() : `The ${title} is out of reach.`}`;
	const at = await found(ctx, id);
	if (at.why)
		return `${name}: not sent. ${sending.lost || (at.unsent ? at.why : `The ${title} does not answer: its MIDI filter (GLOBAL) may keep exclusive messages out`)}.`;
	let mode = at.mode;
	const changed = mode;
	for (let n = 0; n < msgs.length; n++) {
		const m = msgs[n], needs = MODES[m[4]] ?? mode;
		let why = null;
		if (needs !== mode) {
			why = await taken(ctx, id, [0xf0, 0x42, 0x30 | at.channel, id, CHANGE, needs, 0, 0xf7], 2000);
			if (why)
				return `${name}: not sent. The ${title} did not go to ${MODE_NAMES[needs]} mode: ${why.why}.`;
			mode = needs;
		}
		const wire = m.length * WIRE, began = platform.now();
		const said = () => ctx.status(sending.note && platform.now() < sending.until ? sending.note
			: `Sending ${name}${msgs.length > 1 ? `, ${n + 1} of ${msgs.length}` : ''}: ${Math.min(99, Math.round(100 * (platform.now() - began) / wire))}%…`);
		let running = wire > 1000;
		const tick = () => {
			if (!running)
				return;
			if (powerNow() === 'off')
				return sendingCut();
			said();
			platform.timer(tick, 300);
		};
		tick();
		why = await taken(ctx, id, [m[0], m[1], 0x30 | at.channel, ...m.slice(3)], wire * 1.5 + 4000);
		running = false;
		if (!why)
			continue;
		if (one(m))
			return `${name}: not taken: ${sending.lost || why.why}.`;
		// what is there now, what may be in part, and what was not sent
		const names = msgs.map((x) => what(x, id)), past = names.slice(0, n), left = names.slice(why.unsent ? n : n + 1);
		return `${name}: ${sending.lost || why.why}.${past.length ? ` Replaced: ${listed(past)}.` : ''}${why.unsent ? '' : ` Not replaced, or only in part: ${names[n]}.`}${left.length ? ` Not sent: ${listed(left)}.` : ''}`;
	}
	// (the editor's store holds what the edit buffer now has)
	if (msgs.every(one) && ctx.store && ctx.store.sentToBuffer)
		ctx.store.sentToBuffer(msgs, mode);
	if (msgs.every(one))
		return `${name} is in the edit buffer, in place of what was edited there${mode !== changed ? `, the machine now in ${MODE_NAMES[mode]} mode` : ''}: play it, or write it from the panel to keep it.${rest}`;
	return `${name} is ${msgs.every((m) => flags(m, id) & 1) ? 'on the memory card' : `in the ${title}`}.${rest}`;
}

// one send at a time: the machine's answers do not say which message they are to
async function put(ctx, name, msgs, rest = '') {
	if (sending) {
		sending.note = `${name}: not sent. ${sending.name} is still on its way: send it again after that.`;
		sending.until = platform.now() + 4000;
		return ctx.status(sending.note);
	}
	sending = { name, title: ctx.machine.title, long: msgs.some((m) => !one(m)) };
	let end, broken = false;
	try {
		// (what the editor's own has out answered first)
		const U = ctx.store && ctx.store.unit;
		for (let n = 0; U && U.busy && n < 100; n++)
			await platform.sleep(50);
		end = await send(ctx, name, msgs, rest);
		broken = sending.long && !!sending.lost;
	} finally {
		sending = null;
	}
	// (the editor's store told of what may now be in the machine's memory, sent whole or in part)
	if (msgs.some((m) => !one(m)) && ctx.store && ctx.store.sentToMemory)
		ctx.store.sentToMemory(msgs);
	// (the status line is soon the machine's own again once it starts)
	if (broken) {
		const d = view.dialog(() => [h('h3', {}, 'Broken off'), h('p', { class: 'hint' }, end),
			h('div', { class: 'grid', style: { marginTop: '12px' } }, h('button', { class: 'on', onclick: () => d.close() }, 'OK'))]);
	}
	return ctx.status(end);
}

// what switching off or starting again would break off, said; '' for nothing
export const sendingLoss = () => (sending && sending.long ? ` ${sending.name} is being sent: the ${sending.title}’s memory would be left with a part of it.` : '');
// the machine switched off and on, or put in another state: what was on its way to it ends there
export function sendingCut() {
	if (!sending)
		return;
	sending.lost = `broken off: the ${sending.title} was switched off or put in another state before it had it all`;
	if (sending.cut)
		sending.cut(sending.lost);
}

// bytes of messages into the machine: an edit buffer's at once, whole banks once agreed to
export function sendDumps(ctx, name, bytes) {
	const id = ctx.machine.dumps, title = ctx.machine.title, all = dumpsIn(ctx, bytes);
	if (!all.length)
		return ctx.status(`${name}: nothing in it for the ${title}.`);
	const single = all.filter(one), banks = all.filter((m) => what(m, id)), others = all.length - single.length - banks.length;
	const left = others ? ` Left out: ${count(others, 'message')} of other kinds, which are no dumps.` : '';
	if (!single.length && !banks.length)
		return ctx.status(`${name}: not sent. None of its ${count(all.length, 'message')} is a dump.`);
	// (a DRUMS program's file: the program to the edit buffer, its kit asked for and sent alone, the other kits and
	// the global settings kept)
	const file = ctx.store && ctx.store.unit && drums.file(ctx, all);
	if (file)
		return put(ctx, name, [all[0]]).then(() => drums.sendKit(ctx, file));
	if (!banks.length)
		return put(ctx, name, single.slice(-1), `${single.length > 1 ? ` It holds one of the file’s ${single.length}, the last: VIEW CONTENTS has them each.` : ''}${left}`);
	const card = banks.filter((m) => flags(m, id) & 1), inside = banks.filter((m) => !card.includes(m));
	if (card.length) {
		const slot = (platform.panel && platform.panel.lamps()) || {};
		if (slot.card === false)
			return ctx.status(`${name}: not sent. It fills the memory card, and none is in the ${title}’s slot.`);
		if (slot.card && slot.protect)
			return ctx.status(`${name}: not sent. It fills the memory card, whose PROTECT switch is on.`);
	}
	const places = [[inside, `in the ${title}’s memory`], [card, 'on the memory card']].filter(([m]) => m.length)
		.map(([m, where]) => `${listed([...new Set(m.map((x) => what(x, id)))])} ${where}`);
	const seconds = Math.round(banks.reduce((a, m) => a + m.length, 0) * WIRE / 1000);
	const apart = single.length ? ` The file’s ${count(single.length, 'single sound')} for the edit buffer ${single.length === 1 ? 'is' : 'are'} not sent: VIEW CONTENTS has ${single.length === 1 ? 'it' : 'them each'}.` : '';
	const d = view.dialog(() => [h('h3', {}, name),
		h('p', { class: 'hint' }, `This replaces ${places.join(', and ')}.${apart}${left}`),
		h('p', { class: 'hint' }, 'What is being edited on the panel and not written is lost.'),
		seconds > 1 ? h('p', { class: 'hint' }, `It takes about ${seconds} seconds: keep the machine on until it is done.`) : null,
		h('div', { class: 'grid', style: { marginTop: '12px' } },
			h('button', { onclick: () => d.close() }, 'Cancel'),
			h('button', { class: 'on', onclick: () => { d.close(); put(ctx, name, banks, `${apart}${left}`); } }, 'Send'))]);
	return null;
}
