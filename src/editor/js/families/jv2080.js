// The JV-2080's ways: the JV-1080's (families/jv1080.js) with five preset groups and eight sockets.  Its presets are
// reached by bank select 81 and LSB 0 to 4 (PR-D is the GM group), its USER by 80, a board in socket A to H by 84 and
// LSB 0 to 15 (each socket's second 128 at the odd LSB); a preset's patch group is 0 and its ID 3 to 7.

import { jv1080 } from './jv1080.js';

const GROUPS = 'ABCDE';
const SOCKETS = 'abcdefgh';

export const jv2080 = {
	...jv1080,
	id: 'jv2080',
	// the library: a USER patch carries its category, the last parameter of its common
	userCategories: true,
	categoryParam: 'Patch category',
	banks(ctx, kind, K, cardNumber) {
		const out = [];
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
		const to = g === 0 && id === 1 ? [80, 0] : g === 0 && id >= 3 && id <= 7 ? [81, id - 3] : g === 2 ? [84, num >> 7] : null;
		if (kind === 'PATCHES' && to)
			choose(ctx, kind, { sel: (k) => [...to, k & 127] }, num);
	},
};
