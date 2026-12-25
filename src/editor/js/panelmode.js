// The unit code a family takes where its unit's Panel mode chooses patch or performance and its rhythm set is a
// performance part's (the map's rhythm part): each piece a set of the family's members (machine_kit.js), spread into the
// family that shares it, which says which it takes.

import { platform } from './platform.js';
import { unitTells, unitParam } from './direct.js';

// A performance's parts: a part's patch always has its edit buffer; a part plays a patch, or the rhythm part its
// rhythm set; no tab chooses a sound by the sound mode; no category kept with a USER patch
export const rhythmPart = {
	partEdits: () => true,
	select: () => false,
	rhythmPart: (ctx) => ctx.map.rhythmPart,
	playsRhythm: (ctx, part) => part === ctx.map.rhythmPart,
	userCategories: false,
	partKinds: (ctx, part) => [part === ctx.map.rhythmPart ? 'RHYTHM SETS' : 'PATCHES'],
};

// Panel mode: patch mode (1) for PATCH, performance mode (0) for PERFORMANCE and RHYTHM.  RHYTHM and PERFORM are one
// Panel mode, which the firmware's play screens tell apart: where the emulator reads them (direct.js, unitParam), the
// mode key the tab asks for pressed once the Panel mode is sent, and again while the firmware has not taken it (a unit
// that drops keys while its glass says it transmits)
export const panelMode = {
	soundMode: { PATCH: 1, PERFORMANCE: 0, RHYTHM: 0 },
	async entered(ctx, tab) {
		const P = platform.panel;
		if (!unitTells() || !P.keys || !['RHYTHM', 'PERFORMANCE'].includes(tab))
			return;
		let ram = unitParam('play-mode');
		for (let t = 0; ram === 'patch' && t < 8; t++) {
			await platform.sleep(125);
			ram = unitParam('play-mode');
		}
		const key = tab === 'RHYTHM' && ram === 'performance' ? 'rhythm' : tab === 'PERFORMANCE' && ram === 'rhythm' ? 'perform' : null;
		if (!key)
			return;
		const want = tab === 'RHYTHM' ? 'rhythm' : 'performance';
		for (let tries = 0; tries < 8 && unitParam('play-mode') !== want; tries++) {
			P.keys([[0, key, 1], [80, key, 0]]);
			for (let t = 0; t < 4 && unitParam('play-mode') !== want; t++)
				await platform.sleep(125);
		}
	},
	tabFor: (ctx, v) => (v === 0 ? (ctx.state.mode === 'RHYTHM' ? 'RHYTHM' : 'PERFORMANCE') : 'PATCH'),
};

// Choosing a sound: bank select and program change on the channel that plays it (the system's selection parameters
// report the choice and do not make it): the patch mode's, the control channel for a performance, a part's own channel
// (the rhythm part's for its rhythm set).  Reading one: the unit takes a patch-mode patch only in patch mode, and a
// performance's or a part's sound only in performance mode; the channel it is chosen on is read from the unit first
export const chooseInMode = {
	choose(ctx, kind, sel, part, again, select, partAt) {
		const S = ctx.store, sys = ctx.sys;
		return select(kind === 'PERFORMANCES' ? S.get(sys, 'Control channel')
			: kind === 'RHYTHM SETS' || part != null ? S.get(partAt(kind === 'RHYTHM SETS' ? ctx.map.rhythmPart : part), 'MIDI channel')
				: S.get(sys, 'Patch receive channel'));
	},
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
};
