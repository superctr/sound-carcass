// The JV-1080's ways, which the JV-880's take for their own where they do not differ (families/jv880.js): Panel mode
// chooses patch or performance, and the rhythm set is a performance part's, the map's rhythm part.

import { platform } from '../platform.js';

export const jv1080 = {
	id: 'jv1080',
	// a part's patch always has its edit buffer
	partEdits: () => true,
	soundMode: { PATCH: 1, PERFORMANCE: 0, RHYTHM: 0 },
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
	select: () => false,
	// RHYTHM and PERFORM are one Panel mode, which the firmware's play screens tell apart: where the emulator reads
	// them (platform.panel.mode), the mode key the tab asks for pressed once the Panel mode is sent, and again while
	// the firmware has not taken it (a JV-1080 drops keys while its glass says it transmits)
	async entered(ctx, tab) {
		const P = platform.panel;
		if (!P || !P.mode || !P.keys || !['RHYTHM', 'PERFORMANCE'].includes(tab))
			return;
		let ram = P.mode();
		for (let t = 0; ram === 'patch' && t < 8; t++) {
			await platform.sleep(125);
			ram = P.mode();
		}
		const key = tab === 'RHYTHM' && ram === 'performance' ? 'rhythm' : tab === 'PERFORMANCE' && ram === 'rhythm' ? 'perform' : null;
		if (!key)
			return;
		const want = tab === 'RHYTHM' ? 'rhythm' : 'performance';
		for (let tries = 0; tries < 8 && P.mode() !== want; tries++) {
			P.keys([[0, key, 1], [80, key, 0]]);
			for (let t = 0; t < 4 && P.mode() !== want; t++)
				await platform.sleep(125);
		}
	},
	tabFor: (ctx, v) => (v === 0 ? (ctx.state.mode === 'RHYTHM' ? 'RHYTHM' : 'PERFORMANCE') : 'PATCH'),
	rhythmPart: (ctx) => ctx.map.rhythmPart,
	playsRhythm: (ctx, part) => part === ctx.map.rhythmPart,
	// the unit reports the patch mode's patch by group, ID and number, the slot the library reads it from
	reportsSlot: true,
	boardGroup: () => 2,
	groupNumber: (type, nn) => (type === 2 ? `SR-JV80-${nn}` : ''),
	groupName: (type, id) => (type === 0 ? `INT-${'AB'[id - 1] || id}` : `PCM ${id}`),

	userCategories: false,
	// a part plays a patch, or the rhythm part its rhythm set
	partKinds: (ctx, part) => [part === ctx.map.rhythmPart ? 'RHYTHM SETS' : 'PATCHES'],
	// the JV-1080's numbers: 80 USER, 81 PR-A to PR-D by LSB, 84 a board by socket (LSB bit 0 its second 128)
	userSel: () => (k) => [80, 0, k],
	banks(ctx, kind, K, cardNumber) {
		const out = [];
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
		if (kind !== 'PATCHES' && !(kind === 'RHYTHM SETS' && part != null))
			return null;
		const S = ctx.store;
		const at = part == null ? ctx.sys : ctx.map.child(ctx.map.tempPerformance(), `Performance Part (Part ${part + 1})`);
		const g = part == null ? 'Patch mode patch group' : 'Patch group', n = part == null ? 'Patch mode patch number' : 'Patch number';
		const group = S.get(at, g), id = S.get(at, `${g} ID`), k = S.get(at, n);
		const presets = list.filter((b) => /^PR-/.test(b.id));
		const bank = group === 0 && id >= 3 ? presets[id - 3] : group === 2 ? list.find((b) => b.card === id) : null;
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
	// bank select and program change on the channel that plays the sound (the system's selection parameters report
	// the choice and do not make it): the patch mode's, the control channel for a performance, a part's own channel
	// (the rhythm part's for its rhythm set)
	choose(ctx, kind, sel, part, again, select, partAt) {
		const S = ctx.store, sys = ctx.sys;
		return select(kind === 'PERFORMANCES' ? S.get(sys, 'Control channel')
			: kind === 'RHYTHM SETS' || part != null ? S.get(partAt(kind === 'RHYTHM SETS' ? ctx.map.rhythmPart : part), 'MIDI channel')
				: S.get(sys, 'Patch receive channel'));
	},
	// a JV takes a patch-mode patch only in patch mode, and a performance's or a part's sound only in performance
	// mode; the channel it is chosen on is read from the unit first
	async prepareRead(ctx, kind, part) {
		if (!ctx.midi.connected())
			return;
		const want = kind === 'PATCHES' && part == null ? 1 : 0;
		await ctx.store.read(ctx.sys);
		if (part != null)
			await ctx.store.read(ctx.map.child(ctx.map.tempPerformance(), `Performance Part (Part ${part + 1})`));
		if (ctx.store.get(ctx.sys, 'Panel mode') !== want) {
			ctx.store.set(ctx.sys, 'Panel mode', want, false);
			ctx.store.flush();
			await platform.sleep(500);
		}
	},
	// after a bank's names were scanned: the patch mode's patch chosen again by bank select, its system taking no
	// selection
	restoreAfterScan(ctx, kind, back, choose) {
		const S = ctx.store, sys = ctx.sys;
		const was = (n) => S.decode(back, ctx.map.param(sys.id, n));
		const g = was('Patch mode patch group'), id = was('Patch mode patch group ID'), num = was('Patch mode patch number');
		const to = g === 0 && id === 1 ? [80, 0] : g === 0 && id >= 3 && id <= 6 ? [81, id - 3] : g === 2 ? [84, num >> 7] : null;
		if (kind === 'PATCHES' && to)
			choose(ctx, kind, { sel: (k) => [...to, k & 127] }, num);
	},
};
