// The S-700 samplers' ways: no sound modes and no edit buffers.  The exclusive messages reach the volume's records
// where they lie in memory (its performances, patches, partials and samples, each by its number), so an edit is
// the record's at once and there is nothing to choose again or to write: the unit's own Disk Save keeps a volume.

export const s7 = {
	id: 's7',
	soundMode: null,
	async wake() { return false; },
	select: () => false,
	tabFor: () => 'PERFORMANCE',
	rhythmPart: () => null,
	playsRhythm: () => false,
	reportsSlot: false,
	partKinds: () => [],
	// the block read to see the unit answer: the volume's name
	sys: (map) => map.top('Volume'),
	// the keyboard's channel off a sound tab: the first
	channel: () => 0,
	async connect(ctx) {
		const { store, sys } = ctx;
		for (let k = 0; k < 20; k++) {
			if (await store.read(sys))
				return true;
			ctx.status(`Waiting for the unit to answer… (${k + 1})`);
		}
		ctx.status('The unit does not answer: check the ports, the device ID and that the unit takes system exclusive (System › MIDI: on an S-770 or S-750 its System Exclusive).');
		return false;
	},
};
