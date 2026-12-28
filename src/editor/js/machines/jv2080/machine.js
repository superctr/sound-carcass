// The JV-2080: its description (the machine's entry, below) and its ways: the JV-1080's (families/jv1080/family.js)
// with five preset groups and eight sockets.  Its presets are reached by bank select 81 and LSB 0 to 4 (PR-D is the GM
// group), its USER by 80, a board in socket A to H by 84 and LSB 0 to 15 (each socket's second 128 at the odd LSB); a
// preset's patch group is 0 and its ID 3 to 7.

import { jv1080 } from '../../families/jv1080/family.js';
import { cardBank } from '../../families/jv1080/card.js';
import { own, boards, load, empty } from '../../tables.js';
import { JV1080, JV1080_KINDS } from '../../families/jv1080/base.js';
import { jv2080 as strip } from './strip.js';

const GROUPS = 'ABCDE';
const SOCKETS = 'abcdefgh';

export const jv2080 = {
	...jv1080,
	id: 'jv2080',
	// the library: a USER patch carries its category, the last parameter of its common
	userCategories: true,
	categoryParam: 'Patch category',
	banks(ctx, kind, K, cardNumber) {
		const out = [cardBank(ctx, kind)];
		if (kind === 'PATCHES') {
			for (let b = 0; b < 5; b++)
				out.push({ id: `PR-${GROUPS[b]}`, label: `PR-${GROUPS[b]}`, count: 128, sel: (k) => [81, b, k] });
			for (const sock of Object.keys((ctx.run && ctx.run.cards) || {}).filter((x) => SOCKETS.includes(x))) {
				const s = SOCKETS.indexOf(sock);
				out.push({ id: `EXP-${sock.toUpperCase()}`, label: `EXP-${sock.toUpperCase()} ${ctx.groupLabel(2, cardNumber(ctx.run.cards[sock]))}`, count: 256,
					card: cardNumber(ctx.run.cards[sock]), sel: (k) => [84, 2 * s + (k >> 7), k & 127] });
			}
		}
		if (kind === 'RHYTHM SETS')
			for (let b = 0; b < 5; b++)
				out.push({ id: `PR-${GROUPS[b]}`, label: `PR-${GROUPS[b]}`, count: 2, sel: (k) => [81, b, k] });
		if (kind === 'PERFORMANCES')
			for (let b = 0; b < 2; b++)
				out.push({ id: `PR-${GROUPS[b]}`, label: `PR-${GROUPS[b]}`, count: 32, sel: (k) => [81, b, k] });
		return out;
	},
	restoreAfterScan(ctx, kind, back, choose) {
		const S = ctx.store, sys = ctx.sys;
		const was = (n) => S.decode(back, ctx.map.param(sys.id, n));
		const g = was('Patch mode patch group'), id = was('Patch mode patch group ID'), num = was('Patch mode patch number');
		const to = g === 0 && id === 1 ? [80, 0] : g === 0 && id === 2 ? [82, 0] : g === 0 && id >= 3 && id <= 7 ? [81, id - 3] : g === 2 ? [84, num >> 7] : null;
		if (kind === 'PATCHES' && to)
			choose(ctx, kind, { sel: (k) => [...to, k & 127] }, num);
	},
};

// the JV-2080: the JV-1080's, its internal waves, velocity curves and resonance table the JV-1080's own (the same
// tables in its flash)
export async function readJV2080(model, cards, say = () => {}) {
	const out = empty();
	await own(model, out, say);
	Object.assign(out.waves, await load('maps/waves/jv1080.json'));
	await boards(model, cards, out, say, () => 2, (sock) => `EXP-${sock.toUpperCase()}`);
	out.curves = await load('maps/curves_jv1080.json');
	return out;
}

// the JV-2080: the JV-1080's pages over its own map (more at each block's end: three EFX in a performance, a part's
// EFX select, a patch's category and clock source), five preset groups and eight sockets (machine.js); its
// presets' categories in the library's finder
export const machine = { ...JV1080, id: 'jv2080', title: 'JV-2080', strip, family: jv2080, tables: readJV2080, txEditName: 'Tx Edit Data (SYSTEM)',
	kinds: { ...JV1080_KINDS }, systemControls: [1, 2].map((c) => `System control source ${c}`),
	// a name read takes a patch's whole common: its category is at the end of it
	nameBytes: { PATCHES: 74, PERFORMANCES: 12, 'RHYTHM SETS': 12 },
	layout: { patch: { ranks: { tempo: 1, porta: 2, voice: 3, mono: 4, bend: 5 } }, key: { ranks: { bend: 1, env: 2, rx: 3 } } } };
