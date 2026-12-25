// Whether the editor can reach the unit, and why not: one state, its reasons each set by what knows it.  The shell
// says 'none' (no machine running, or one that did not start), the panel 'power' (the emulated unit switched off, or
// starting), the MIDI link 'ports' (no port open to the unit, or the port gone), and a family that can stop listening
// 'listens' (family.listens, below).  While any holds, ctx.midi holds the editor's requests and data sets back
// (Midi.hold), the status line leads with the first reason's words (`said`, why()), and `marked` marks the window:
// whatever is marked as needing the unit is greyed.  Once the last reason clears, `again` reads the page anew, unless
// whoever cleared it reads it itself (`read: false`: the ports' and the power switch's reconnect).
//
// family.listens = { memory, silence, why }: `memory(ctx)` gives true (listening), false, or
// null where the memory is not as it expects it, looked at every half second while the editor runs on the emulated
// unit, nothing asked of the unit; with `silence`, two requests in a row left unanswered by a unit that has answered
// before, and a request past the hold unanswered after them, tell it (said as not answering: some records do not
// answer anyway), and one request every two seconds, past the hold, tells that it is over; `why` the few words for it;
// `busy()` true while the editor's own job keeps the unit from answering (an S-7xx in Remote Mode for an APPLY), when
// neither tells anything.

import { platform } from './platform.js';
import { emulated } from './direct.js';

// the reasons in the order their words are shown
const ORDER = ['none', 'power', 'ports', 'listens'];
const LOOK = 500, ASK = 2000;

export function makeReach(ctx, { marked, said, again }) {
	const why = {};
	let held = false;
	const first = () => ORDER.map((k) => why[k]).find(Boolean) || null;
	// a reason's words, or null where it no longer holds
	function set(reason, words, { read = true } = {}) {
		words = words || null;
		if ((why[reason] || null) === words)
			return;
		const before = first();
		why[reason] = words;
		const now = first(), was = held;
		held = !!now;
		ctx.midi.hold(held);
		if (now !== before)
			said(now);
		if (held !== was) {
			marked();
			if (!held && read)
				again();
		}
	}
	return { set, held: () => held, why: first };
}

// the family's own reason: the unit not listening to MIDI for a while
export function watchListens(ctx) {
	const L = ctx.machine.family.listens, midi = ctx.midi, reach = ctx.reach;
	if (!L)
		return;
	const words = { memory: `The ${ctx.machine.title} is not listening to MIDI (${L.why}): the editor waits for it.`,
		silence: `The ${ctx.machine.title} does not answer: the editor waits for it.` };
	// what told it: 'memory' or 'silence', null while it listens
	let by = null, asking = null, misses = 0, seen = midi.answers;
	const deaf = (how) => {
		by = how;
		reach.set('listens', how ? words[how] : null);
	};
	const look = async () => (L.memory && emulated(ctx) ? L.memory(ctx) : null);
	// one request past the hold: any answer will do.  The system block whole, where the store keeps blocks: some
	// units answer no part of one
	const answers = async () => { const S = ctx.store, leaf = S.leaf(ctx.sys); return !!(await midi.request(leaf.base, S.runs ? 1 : leaf.bytes.length)); };
	const askLater = () => {
		platform.cancel(asking);
		asking = platform.timer(async () => {
			asking = null;
			if (by !== 'silence')
				return;
			if (await answers())
				deaf(null);
			else
				askLater();
		}, ASK);
	};
	if (L.silence)
		midi.onUnanswered = async () => {
			// (unanswered in a row: an answer between starts the count again)
			if (midi.answers !== seen) {
				seen = midi.answers;
				misses = 0;
			}
			if (by || reach.held() || !midi.answers || (L.busy && L.busy()) || ++misses < 2 || (await look()) != null)
				return;
			misses = 0;
			if (await answers()) {
				seen = midi.answers;
				return;
			}
			if (!by && !reach.held()) {
				deaf('silence');
				askLater();
			}
		};
	if (L.memory && emulated(ctx)) {
		const tick = async () => {
			if (L.busy && L.busy())
				return platform.timer(tick, LOOK);
			const v = await look();
			if (v != null)
				deaf(v ? null : 'memory');
			// (the memory no longer tells: asked by MIDI from here)
			else if (by === 'memory') {
				deaf('silence');
				askLater();
			}
			platform.timer(tick, LOOK);
		};
		platform.timer(tick, LOOK);
	}
}
