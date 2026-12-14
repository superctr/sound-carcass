// The XV family's ways (the XV-5080, the XV-3080): the patch mode holds patches and rhythm sets alike, told apart by
// the bank select, and a performance part plays a rhythm set by its bank select too.

// the bank selects (MSB) of rhythm sets: USER and the presets, an SR-JV80 board's (90 for numbers from 65), an SRX
// board's, GM2's; a patch's are one above, GM2's 121
export const RHYTHM_MSB = [86, 88, 90, 92, 120];
export const GM2_MSB = [120, 121];
const SEL = ['Patch Bank Select MSB (CC# 0)', 'Patch Bank Select LSB (CC# 32)', 'Patch Program Number (PC)'];
// the groups a bank select's LSB names: USER, a card's, the presets'
const GROUPS = { 0: 'USER', 32: 'CD-A', 33: 'CD-B', 34: 'CD-C', 35: 'CD-D', 36: 'CD-E', 37: 'CD-F', 38: 'CD-G', 39: 'CD-H', 64: 'PR-A', 65: 'PR-B', 66: 'PR-C', 67: 'PR-D', 68: 'PR-E', 69: 'PR-F', 70: 'PR-G', 71: 'PR-H' };

export const xv = {
	id: 'xv',
	// a part has an edit buffer the unit answers for only while its bank select names a patch or a rhythm set
	partEdits: (msb) => msb >= 86 && msb <= 93,
	// whether a part's bank select names a rhythm set
	isRhythm: (msb) => RHYTHM_MSB.includes(msb),
	// a part's bank select as a mixer strip names it: its kind (a patch, a rhythm set, a GM2 sound) and its bank and
	// number ("PR-A:001", "XP1:129", "GM2:001.2")
	bankName(msb, lsb, pc) {
		if (msb === 127)
			return { kind: '', text: 'no sound' };
		const kind = GM2_MSB.includes(msb) ? 'GM' : RHYTHM_MSB.includes(msb) ? 'RHY' : RHYTHM_MSB.includes(msb - 1) ? 'PAT' : `${msb}`;
		if (GM2_MSB.includes(msb))
			return { kind: 'GM', text: `GM2:${String(pc + 1).padStart(3, '0')}${msb === 121 && lsb ? `.${lsb}` : ''}` };
		const g = msb === 89 || msb === 88 ? `XP${(lsb >> 1) + 1}` : GROUPS[lsb] || `${lsb}`;
		return { kind, text: `${g}:${String(pc + 1 + (msb >= 88 && msb <= 91 && lsb & 1 ? 128 : 0)).padStart(3, '0')}` };
	},
	// the Sound Mode each sound tab puts the unit in (GM's is the unit's own list's)
	soundMode: { PATCH: 1, PERFORMANCE: 0, RHYTHM: 1 },
	// an XV answers in every mode
	async wake() { return false; },
	// in the patch mode, a patch or a rhythm set chosen as the tab asks: the last of each kept to go back to; true
	// when the selection changed
	select(ctx, tab, want) {
		if (want !== 1)
			return false;
		const S = ctx.store, sys = ctx.sys, state = ctx.state;
		const sel = SEL.map((n) => S.get(sys, n));
		const rhythm = sel[0] === 86;
		if (rhythm)
			state.lastRhythm = sel;
		else
			state.lastPatch = sel;
		const to = tab === 'RHYTHM' && !rhythm ? state.lastRhythm || [86, 64, 0] : tab === 'PATCH' && rhythm ? state.lastPatch || [87, 64, 0] : null;
		if (!to)
			return false;
		SEL.forEach((n, i) => S.set(sys, n, to[i], false, true));
		return true;
	},
	// the sound tab that matches the unit's Sound Mode (not a GM one)
	tabFor(ctx, v) {
		return v === 0 ? 'PERFORMANCE' : ctx.store.get(ctx.sys, SEL[0]) === 86 ? 'RHYTHM' : 'PATCH';
	},
	// the part the RHYTHM tab edits: none, the patch mode's rhythm set
	rhythmPart: () => null,
	// whether a performance part plays a rhythm set
	playsRhythm(ctx, part, area) {
		const at = ctx.partAt(part, area);
		return this.isRhythm(ctx.store.get(at, 'Patch Bank Select MSB (CC# 0)'));
	},
	// the unit reports the patch mode's sound by its bank select, which the library finds again
	reportsSlot: false,
	// its system chooses every mode's sound: put back as it was, it puts back the sound of the mode it was in
	modeKeepsSounds: true,
	// the wave group of a board in a socket: an SR-JV80's 1, an SRX's 2
	boardGroup: (srx) => (srx ? 2 : 1),
	// a wave group's number as its board prints it, and the name of a group that is no board's
	groupNumber: (type, nn) => (type === 1 ? `SR-JV80-${nn}` : type === 2 ? `SRX-${nn}` : ''),
	groupName: (type, id) => (type === 0 ? 'INT' : `SAMPLE ${id}`),

	// the library: a USER patch carries its category; the kinds a part's sound is chosen from
	userCategories: true,
	partKinds: () => ['PATCHES', 'RHYTHM SETS'],
	// USER's bank select, and the banks after USER: the presets (each manual's tables), and the fitted boards, an
	// SR-JV80 by its card number (89/2(n-1), 88 for rhythm sets), an SRX by the bank numbers read off it
	// (tables.js)
	userSel: (K) => (k) => [K.msb, 0, k],
	banks(ctx, kind, K, cardNumber) {
		const out = [];
		const n = ctx.machine.presets[kind] || 0;
		const per = kind === 'PATCHES' ? 128 : kind === 'PERFORMANCES' ? 32 : 2;
		for (let b = 0; b < n; b++)
			out.push({ id: `PR-${'ABCDEFGH'[b]}`, label: `PR-${'ABCDEFGH'[b]}`, count: per, sel: (k) => [K.msb, 64 + b, k] });
		for (const [sock, card] of Object.entries((ctx.run && ctx.run.cards) || {})) {
			const m = /srjv80?-?(\d+)|srjv(\d+)/i.exec(card);
			const info = (ctx.run.boards || {})[sock];
			const tag = `XP-${sock.toUpperCase()}`;
			if (m && kind !== 'PERFORMANCES') {
				const c = +(m[1] || m[2]) % 100, msb = (kind === 'PATCHES' ? 89 : 88) + (c >= 65 ? 2 : 0), lsb = 2 * ((c - 1) % 64);
				out.push({ id: tag, label: `${tag} ${ctx.groupLabel(1, c)}`, count: kind === 'PATCHES' ? 256 : 4,
					sel: (k) => [msb, lsb + (k >> 7), k & 127] });
			} else if (info && kind !== 'PERFORMANCES') {
				const first = kind === 'PATCHES' ? info.patch : info.rhythm, count = kind === 'PATCHES' ? info.patches : info.rhythms;
				if (count)
					out.push({ id: tag, label: `${tag} ${ctx.groupLabel(2, cardNumber(card))}`, count, sel: (k) => { const id = first + (k >> 7); return [id >> 7, id & 127, k & 127]; } });
			}
		}
		return out;
	},
	// the USER slot a kind's selection is on: the system's bank select, or the part's
	currentSlot(ctx, kind, part) {
		const S = ctx.store;
		const at = kind === 'PERFORMANCES' || part == null ? ctx.sys : ctx.partAt(part);
		const pre = kind === 'PERFORMANCES' ? 'Performance' : 'Patch';
		const msb = S.get(at, `${pre} Bank Select MSB (CC# 0)`), lsb = S.get(at, `${pre} Bank Select LSB (CC# 32)`);
		return msb === ctx.machine.kinds[kind].msb && lsb === 0 ? S.get(at, `${pre} Program Number (PC)`) : null;
	},
	// a sound chosen: by the system's selection parameters, or a part's (an edit of the performance, one step to
	// undo); `again` by bank select and program change on its channel, which the unit takes even for the sound it is
	// on, where the system's parameters ignore the same value
	choose(ctx, kind, [msb, lsb, pc], part, again, select, partAt) {
		const S = ctx.store, sys = ctx.sys;
		if (again)
			return select(kind === 'PERFORMANCES' ? S.get(sys, 'Performance Control Channel')
				: part != null ? S.get(partAt(part), 'Receive Channel') : S.get(sys, 'Patch Receive Channel'));
		if (kind === 'PERFORMANCES') {
			S.set(sys, 'Performance Bank Select MSB (CC# 0)', msb, false, true);
			S.set(sys, 'Performance Bank Select LSB (CC# 32)', lsb, false, true);
			S.set(sys, 'Performance Program Number (PC)', pc, false, true);
		} else if (part == null) {
			S.set(sys, 'Patch Bank Select MSB (CC# 0)', msb, false, true);
			S.set(sys, 'Patch Bank Select LSB (CC# 32)', lsb, false, true);
			S.set(sys, 'Patch Program Number (PC)', pc, false, true);
		} else {
			const at = partAt(part);
			S.group(() => {
				S.set(at, 'Patch Bank Select MSB (CC# 0)', msb, true, true);
				S.set(at, 'Patch Bank Select LSB (CC# 32)', lsb, true, true);
				S.set(at, 'Patch Program Number (PC)', pc, true, true);
			});
		}
		S.flush();
		return undefined;
	},
	// before READ puts a sound in its buffer: nothing, the XV takes any in any mode
	async prepareRead() {},
	// after a bank's names were scanned: the system's selection, put back whole by the library, is enough
	restoreAfterScan() {},
};
