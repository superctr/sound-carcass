// The JV-1080's and JV-2080's DATA card: a bank of its own beside USER, read and written by its addresses (the
// map's Card Patch, Card Performance and Card Rhythm) and chosen by bank select 82.  A formatted card holds one
// half of 64 patches, 16 performances and a rhythm set, or two where it is the larger (a 64 kB card: 128, 32
// and 2); the unit answers no request at an address the card does not hold, and none with no card in.  The card's
// size is read from its patches: the first, and the sixty-fifth.

import { watchSlots } from '../../direct.js';
import { platform } from '../../platform.js';
import { readSlots } from '../../library.js';

const COMMON = { PATCHES: 'cardPatch', PERFORMANCES: 'cardPerformance', 'RHYTHM SETS': 'cardRhythm' };
const PER_HALF = { PATCHES: 64, PERFORMANCES: 16, 'RHYTHM SETS': 1 };

// how often a slot with no card that answers is asked again
const EMPTY_MS = 4000;

const held = new WeakMap();

const stateOf = (ctx) => {
	let st = held.get(ctx);
	if (!st) {
		st = { halves: 0, at: -EMPTY_MS, reading: false };
		held.set(ctx, st);
		watchSlots(ctx, (now, was) => {
			if (now.card !== was.card)
				platform.timer(() => look(ctx, st), 700);
		});
	}
	return st;
};

// the card's halves read: 0 with none in or none formatted, 1 or 2
async function look(ctx, st) {
	if (st.reading || !ctx.midi.connected())
		return;
	st.reading = true;
	try {
		const common = (i) => ctx.map.child(ctx.map.cardPatch(i), 'Patch Common');
		const n = ctx.machine.nameBytes.PATCHES;
		const first = (await ctx.store.read(common(0), n)) === true;
		const second = first && (await ctx.store.read(common(PER_HALF.PATCHES), n)) === true;
		const halves = first ? (second ? 2 : 1) : 0;
		st.at = platform.now();
		if (halves !== st.halves) {
			st.halves = halves;
			for (const kind of Object.keys(COMMON))
				readSlots(kind, 'CARD').clear();
			ctx.render(false);
		}
	} finally {
		st.reading = false;
	}
}

// the halves the card has: looked at once, again as a card goes in or out of the emulated unit, and every EMPTY_MS
// while none answers (a card formatted on the unit's own page); a card that answers is not asked again, since each
// answer is a transmission the unit's display tells of
const halvesOf = (ctx) => {
	const st = stateOf(ctx);
	if (!st.reading && (st.at < 0 || (!st.halves && platform.now() - st.at > EMPTY_MS)))
		look(ctx, st);
	return st.halves;
};

// the card's bank of a kind: a source of its own, user memory in all but its place
export const cardBank = (ctx, kind) => ({
	id: 'CARD', src: { id: 'CARD', label: 'CARD' }, user: true, card: true,
	get label() { return halvesOf(ctx) ? 'CARD' : 'CARD (none)'; },
	get count() { return halvesOf(ctx) * PER_HALF[kind]; },
	area: (k) => ctx.map[COMMON[kind]](k),
	sel: (k) => [82, 0, k],
});
