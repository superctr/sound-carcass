// The PCM card in the slot, as its header tells it, on the emulated unit (its region 'pcm-card', the card's words as
// the voices read them): "KORG", the machine's byte (0F an M1's, 1F a 01/W's) and a zero, then from +0x10 entries of
// a table's word address (four bytes), its count (two, low byte first) and a word: the multisounds' table first, the
// drum sounds' second.  A multisound is 14 bytes, its name the last ten; a drum sound 12, its name the last ten.  An
// M1's card is its bytes, two to a word, low byte first; a 01/W's the words' upper bytes.  Nothing is known on a real
// unit or with no card: count null, no names.  Read once a card goes in, the page drawn again then (family.js drops
// it as the card changes).
//
// A card's multisounds are numbered after the M1R's 100, or as the 01R/W's and the 03R/W's CARD bank; its drum sounds
// after the unit's own (the map's first run of drum names), from 45 on the M1R, 120 on the 01R/W and 115 on the 03R/W.

import { unitRegion } from '../../direct.js';
import { korgOf } from './family.js';

const HEAD = 0x20, KEY = [0x4b, 0x4f, 0x52, 0x47], NAME = 10, MS = 14, DRUM = 12, MOST = 256;
const is01 = (ctx) => !!ctx.machine.korg01;

// n of the card's bytes from byte `at` on, or null
async function cardBytes(ctx, at, n) {
	if (is01(ctx)) {
		const b = await unitRegion(ctx, 'pcm-card', null, 2 * at, 2 * n);
		return b && Array.from({ length: n }, (_, k) => b[2 * k]);
	}
	const from = at & ~1, b = await unitRegion(ctx, 'pcm-card', null, from, ((at + n + 1) & ~1) - from);
	return b && Array.from({ length: n }, (_, k) => b[(at + k - from) ^ 1]);
}
const word = (b, k) => b[k] | (b[k + 1] << 8);
const nameAt = (b, k) => String.fromCharCode(...b.slice(k, k + NAME).map((c) => (c >= 0x20 && c < 0x7f ? c : 0x20))).trimEnd();

// a table of the header's entry e (its word address the card's byte on a 01/W, twice it on an M1): its records'
// names, or [] where it cannot be read
async function names(ctx, head, e, size) {
	const w = word(head, e) + word(head, e + 2) * 0x10000, at = is01(ctx) ? w : 2 * w, n = Math.min(word(head, e + 4), MOST);
	if (!n)
		return [];
	const b = await cardBytes(ctx, at, n * size);
	return b ? Array.from({ length: n }, (_, k) => nameAt(b, k * size + size - NAME)) : [];
}

// { count, names, drums }: the multisounds' count (null unknown) and names, the drum sounds' names
export function pcmCard(ctx) {
	const K = korgOf(ctx);
	if (!K.pcm) {
		const e = K.pcm = { count: null, names: [], drums: [] };
		(async () => {
			const head = await cardBytes(ctx, 0, HEAD);
			if (!head || K.pcm !== e || !KEY.every((c, k) => head[k] === c) || head[4] !== (is01(ctx) ? 0x1f : 0x0f) || head[5] !== 0)
				return;
			const [ms, drums] = [await names(ctx, head, 0x10, MS), await names(ctx, head, 0x18, DRUM)];
			if (K.pcm !== e)
				return;
			Object.assign(e, { count: word(head, 0x14), names: ms, drums });
			ctx.render(false);
		})().catch(() => null);
	}
	return K.pcm;
}
export const pcmCount = (ctx) => pcmCard(ctx).count;
// the card's multisound i by name, or ''
export const cardSoundName = (ctx, i) => pcmCard(ctx).names[i] || '';

// the first drum number that is the card's
export function firstCardDrum(ctx) {
	const run = ((ctx.map.json.name_values || {}).drums || [])[0];
	return run ? run[0] + run[1] : null;
}
// a kit key's drum v by name: the card's where it is one of them, else the map's text
export function drumText(ctx, v, text) {
	const first = firstCardDrum(ctx), d = pcmCard(ctx).drums;
	return first != null && v >= first && v - first < d.length ? d[v - first] : text;
}
