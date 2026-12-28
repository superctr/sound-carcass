// The JV-1080's ways, which the JV-2080's take for their own where they do not differ (machines/jv2080/machine.js):
// Panel mode chooses patch or performance, and the rhythm set is a performance part's, the map's rhythm part.

import { platform } from '../../platform.js';
import { rhythmPart, panelMode, chooseInMode } from '../../panelmode.js';
import { own, boards, load, empty } from '../../tables.js';
import { cardBank } from './card.js';

// a performance's place in the system's Performance number by its bank select: USER 0-31, the card 32-63, the
// presets' banks from 64, 32 each; null for none of them
const performanceNumber = ([msb, lsb, pc]) => (pc > 31 ? null : msb === 80 ? pc : msb === 82 ? 32 + pc : msb === 81 ? 64 + 32 * lsb + pc : null);

export const jv1080 = {
	id: 'jv1080',
	// its parts and rhythm part, Panel mode and how a sound is chosen and read (panelmode.js)
	...rhythmPart, ...panelMode, ...chooseInMode,
	// a JV-1080 in GM mode takes no exclusive messages but the universal ones: GM System Off brings it back; true
	// when it did
	async wake(ctx, tab) {
		if (tab === 'GM' || (await ctx.store.read(ctx.sys)))
			return false;
		ctx.midi.gmOff();
		await platform.sleep(800);
		await ctx.store.read(ctx.sys);
		return true;
	},
	// a performance chosen by the system's Performance number, which the unit takes whatever its control channel (OFF
	// among its values, where no program change chooses one); `again` by program change on the control channel, which
	// the unit takes even for the performance it is on.  Patches and parts by program change on their channels, which
	// have no OFF (panelmode.js)
	choose(ctx, kind, sel, part, again, select, partAt) {
		const n = kind === 'PERFORMANCES' && !again ? performanceNumber(sel) : null;
		if (n == null)
			return chooseInMode.choose(ctx, kind, sel, part, again, select, partAt);
		ctx.store.set(ctx.sys, 'Performance number', n, false, true);
		ctx.store.flush();
		return undefined;
	},
	// the unit reports the patch mode's patch by group, ID and number, the slot the library reads it from
	reportsSlot: true,
	boardGroup: () => 2,
	groupNumber: (type, nn) => (type === 2 ? `SR-JV80-${nn}` : ''),
	groupName: (type, id) => (type === 0 ? `INT-${'AB'[id - 1] || id}` : `PCM ${id}`),

	// the JV-1080's numbers: 80 USER, 81 PR-A to PR-D by LSB, 84 a board by socket (LSB bit 0 its second 128)
	userSel: () => (k) => [80, 0, k],
	banks(ctx, kind, K, cardNumber) {
		const out = [cardBank(ctx, kind)];
		if (kind === 'PATCHES') {
			for (let b = 0; b < 4; b++)
				out.push({ id: `PR-${'ABCD'[b]}`, label: `PR-${'ABCD'[b]}`, count: 128, sel: (k) => [81, b, k] });
			for (const sock of Object.keys((ctx.run && ctx.run.cards) || {}).filter((x) => 'abcd'.includes(x))) {
				const s = 'abcd'.indexOf(sock);
				out.push({ id: `EXP-${sock.toUpperCase()}`, label: `EXP-${sock.toUpperCase()} ${ctx.groupLabel(2, cardNumber(ctx.run.cards[sock]))}`, count: 256,
					card: cardNumber(ctx.run.cards[sock]), sel: (k) => [84, 2 * s + (k >> 7), k & 127] });
			}
		}
		if (kind === 'RHYTHM SETS')
			for (let b = 0; b < 4; b++)
				out.push({ id: `PR-${'ABCD'[b]}`, label: `PR-${'ABCD'[b]}`, count: 2, sel: (k) => [81, b, k] });
		if (kind === 'PERFORMANCES')
			for (let b = 0; b < 2; b++)
				out.push({ id: `PR-${'AB'[b]}`, label: `PR-${'AB'[b]}`, count: 32, sel: (k) => [81, b, k] });
		return out;
	},
	// a patch or the rhythm part's set that is not USER's, by the group, ID and number the unit reports: a preset group
	// is group 0 with the IDs from 3, a board group 2 with its number as the ID
	currentSound(ctx, kind, part, list) {
		// (the performance by the system's number: CARD from 32, the presets from 64, 32 to a bank)
		if (kind === 'PERFORMANCES') {
			const n = ctx.store.get(ctx.sys, 'Performance number');
			const bank = n >= 64 ? list.filter((b) => /^PR-/.test(b.id))[(n - 64) >> 5] : n >= 32 ? list.find((b) => b.id === 'CARD') : null;
			return bank && (n & 31) < bank.count ? { bank, k: n & 31 } : null;
		}
		if (kind !== 'PATCHES' && !(kind === 'RHYTHM SETS' && part != null))
			return null;
		const S = ctx.store;
		const at = part == null ? ctx.sys : ctx.map.child(ctx.map.tempPerformance(), `Performance Part (Part ${part + 1})`);
		const g = part == null ? 'Patch mode patch group' : 'Patch group', n = part == null ? 'Patch mode patch number' : 'Patch number';
		const group = S.get(at, g), id = S.get(at, `${g} ID`), k = S.get(at, n);
		const presets = list.filter((b) => /^PR-/.test(b.id));
		const bank = group === 0 && id === 2 ? list.find((b) => b.id === 'CARD') : group === 0 && id >= 3 ? presets[id - 3] : group === 2 ? list.find((b) => b.card === id) : null;
		return bank && k < bank.count ? { bank, k } : null;
	},
	// USER is the patch group 0, its ID 1
	currentSlot(ctx, kind, part) {
		const S = ctx.store, sys = ctx.sys;
		if (kind === 'PERFORMANCES')
			return S.get(sys, 'Performance number') < 32 ? S.get(sys, 'Performance number') : null;
		const at = part == null ? sys : ctx.map.child(ctx.map.tempPerformance(), `Performance Part (Part ${part + 1})`);
		const g = part == null ? 'Patch mode patch group' : 'Patch group', n = part == null ? 'Patch mode patch number' : 'Patch number';
		return S.get(at, g) === 0 && S.get(at, `${g} ID`) === 1 ? S.get(at, n) : null;
	},
	// after a bank's names were scanned: the patch mode's patch chosen again by bank select, its system taking no
	// selection
	restoreAfterScan(ctx, kind, back, choose) {
		const S = ctx.store, sys = ctx.sys;
		const was = (n) => S.decode(back, ctx.map.param(sys.id, n));
		const g = was('Patch mode patch group'), id = was('Patch mode patch group ID'), num = was('Patch mode patch number');
		const to = g === 0 && id === 1 ? [80, 0] : g === 0 && id === 2 ? [82, 0] : g === 0 && id >= 3 && id <= 6 ? [81, id - 3] : g === 2 ? [84, num >> 7] : null;
		if (kind === 'PATCHES' && to)
			choose(ctx, kind, { sel: (k) => [...to, k & 127] }, num);
	},
};

// the JV-1080: its boards' waves in group 2, their sounds under EXP-A
export async function readJV1080(model, cards, say = () => {}) {
	const out = empty();
	await own(model, out, say);
	await boards(model, cards, out, say, () => 2, (sock) => `EXP-${sock.toUpperCase()}`);
	out.curves = await load(`maps/curves_${model}.json`);
	return out;
}
