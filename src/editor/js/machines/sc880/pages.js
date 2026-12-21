// The SC-880's patches and performances: a patch is parts A01 to A06 with the effects, a performance all 32 parts;
// either is loaded into the temporary area by the setup's two bytes at 00 00 00, its bank the bank select that chooses
// it (machine.patchBanks: 50H and 51H the preset and user patches, perfBanks: 60H and 61H the preset and user
// performances), and the unit reads them back as the sound last loaded.  They are the library's PATCHES and PERFORMANCES
// (families/sc/library.js), listed on LIBRARY and picked by the mode bar's name on the PATCH and PERFORMANCE tabs.  The
// user memories are the unit's own under model ID 45H (ctx.user: maps/sc880u.json).  Before each kind's first preset is
// a blank one, P-000, which bank 00 and number 00 load in whichever mode the unit is in, and which reads back so.

import { platform } from '../../platform.js';
import { soundPicker } from '../../soundbrowser.js';
import { sc } from '../../families/sc/family.js';
import { current, ramKind, lastLoaded, sendMemory } from '../../families/sc/library.js';

// what the mode bar's name does on each tab: the sound browser of the kind
export const sc880Pick = {
	patch: (ctx) => ({ title: 'Choose the patch loaded into the temporary area', run: () => soundPicker(ctx, null, 'PATCHES') }),
	performance: (ctx) => ({ title: 'Choose the performance loaded into the temporary area', run: () => soundPicker(ctx, null, 'PERFORMANCES') }),
};

// the tab of each kind
const TABS = { PATCH: 'PATCHES', PERFORMANCE: 'PERFORMANCES' };
const tabOf = (kind) => (kind === 'PATCHES' ? 'PATCH' : 'PERFORMANCE');
const noun = (kind) => (kind === 'PATCHES' ? 'patch' : 'performance');

// The SC-880's ways: a Sound Canvas's, with a patch mode and a performance mode, which the PATCH and PERFORMANCE tabs
// follow as an XV's do.  The unit's mode is the kind of sound it last loaded (current): read on a refresh, and followed
// by the tabs when the editor connects and after a mode switch it heard; choosing either tab loads that kind's sound
// last seen where the unit is in the other mode or one it does not say, as its PERFORM and PATCH keys do.
async function readMode(ctx) {
	await ctx.store.read(ctx.gs.setup, null, ['Patch Bank', 'Patch Number']);
	const c = current(ctx);
	if (c)
		lastLoaded[c.kind] = [c.g, c.k];
	return c;
}
async function follow(ctx) {
	const c = await readMode(ctx);
	if (c && TABS[ctx.state.mode])
		ctx.state.mode = tabOf(c.kind);
}
export const sc880Family = {
	...sc,
	async connect(ctx) {
		if (!(await sc.connect(ctx)))
			return false;
		await follow(ctx);
		return true;
	},
	readMode,
	follow,
	async enter(ctx, tab) {
		const kind = TABS[tab];
		if (!kind || !ctx.midi.connected())
			return;
		// the mode the emulator reads from RAM, else the setup's (after a GS reset its bank reads 00 in either mode,
		// which is taken to be the other one)
		const now = ramKind() || ((await readMode(ctx)) || {}).kind;
		if (now === kind)
			return;
		if (ctx.dirty() && !(await platform.confirm(`Drop the edits to the temporary area and put the unit in ${noun(kind)} mode?`))) {
			if (now)
				ctx.state.mode = tabOf(now);
			return;
		}
		const [g, k] = lastLoaded[kind];
		await sendMemory(ctx, kind, g, k);
		await platform.sleep(300);
	},
};
