// The JV-880's ways: Panel mode chooses patch or performance, the rhythm set is part 8's, and a part plays a
// patch by its number alone (I01-I64 the internal ones, C the card's, A and B the presets).  It has no GM mode and
// reports neither the patch mode's patch nor the performance mode's performance over MIDI: the emulator reads them
// from the firmware's RAM (platform.panel.slot).
//
// Its banks over MIDI: bank select MSB 81 reaches the presets, any other the internal memory and the card; the
// program then chooses within them, 0-63 the internal memory's or preset A's, 64-127 the card's or preset B's.  A
// performance is chosen on the control channel the same way, sixteen to a bank (a program taken modulo 16); a rhythm
// set, one to a bank, on part 8's channel.  The bank select's LSB is ignored.

import { platform } from '../platform.js';
import { jv1080 } from './jv1080.js';

// a sound's number, 0-255, the four banks' 64 each in turn: a part's patch and the rhythm set (part 8's) from the
// performance, the patch mode's patch and the performance mode's performance where the emulator reads them
function soundNumber(ctx, kind, part) {
	const P = platform.panel;
	if (kind === 'PERFORMANCES')
		return P && P.slot ? P.slot('performance') : null;
	if (kind === 'RHYTHM SETS')
		part = ctx.map.rhythmPart;
	if (part != null)
		return ctx.store.get(ctx.map.child(ctx.map.tempPerformance(), `Performance Part (Part ${part + 1})`), 'Patch number');
	return P && P.slot ? P.slot('patch') : null;
}

const half = (kind) => ({ PATCHES: 64, PERFORMANCES: 16, 'RHYTHM SETS': 1 }[kind]);

export const jv880 = {
	...jv1080,
	id: 'jv880',
	wake: async () => false,
	reportsSlot: false,
	userLabel: 'INT',
	// a wave group is its type alone: the internal waves, the expansion board (named by its number), the PCM card
	boardGroup: () => 1,
	groupNumber: (type, nn) => (type === 1 ? `SR-JV80-${nn}` : ''),
	groupName: (type) => ['INT', 'EXP', 'PCM'][type] || `${type}`,
	userSel: () => (k) => [80, 0, k],
	// the card read and written like INT, by its addresses; the presets named by their map (maps/names/jv880.json)
	banks(ctx, kind, K) {
		const n = half(kind);
		return [
			{ id: 'CARD', label: 'CARD', count: n, user: true, area: (k) => ctx.map[K.card](k), sel: (k) => [80, 0, 64 + k] },
			{ id: 'PR-A', label: 'PR-A', count: n, sel: (k) => [81, 0, k] },
			{ id: 'PR-B', label: 'PR-B', count: n, sel: (k) => [81, 0, 64 + k] },
		];
	},
	currentSlot(ctx, kind, part) {
		const n = soundNumber(ctx, kind, part);
		return n != null && n < 64 ? n : null;
	},
	currentSound(ctx, kind, part, all) {
		const n = soundNumber(ctx, kind, part);
		if (n == null)
			return null;
		const bank = all.find((b) => b.id === ['USER', 'CARD', 'PR-A', 'PR-B'][n >> 6]);
		return bank ? { bank, k: n & 63 } : null;
	},
	restoreAfterScan: () => {},
};
