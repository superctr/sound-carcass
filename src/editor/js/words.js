// The editor's own words for what the address maps name in short forms: one style for every machine, full forms in
// mixed case, but OFF kept in capitals, where it should stand out.  The maps spell a value the same way across
// machines (PCH, PIT-LFO1, SYS1, BEND); the controls show it as these words.  A value without one here is shown as the
// map has it.

const WORDS = {
	// what a controller moves
	PCH: 'Pitch', CUT: 'Cutoff', RES: 'Resonance', LEV: 'Level', PAN: 'Pan', DRY: 'Dry level', MIX: 'Output level',
	CHO: 'Chorus send', REV: 'Reverb send', TMT: 'Tone mix table', FXM: 'FXM depth',
	'PIT-LFO1': 'Pitch LFO 1', 'PIT-LFO2': 'Pitch LFO 2', 'TVF-LFO1': 'TVF LFO 1', 'TVF-LFO2': 'TVF LFO 2',
	'TVA-LFO1': 'TVA LFO 1', 'TVA-LFO2': 'TVA LFO 2', 'PAN-LFO1': 'Pan LFO 1', 'PAN-LFO2': 'Pan LFO 2',
	'LFO1-RATE': 'LFO 1 rate', 'LFO2-RATE': 'LFO 2 rate',
	'PIT-ATK': 'Pitch attack', 'PIT-DCY': 'Pitch decay', 'PIT-REL': 'Pitch release',
	'TVF-ATK': 'TVF attack', 'TVF-DCY': 'TVF decay', 'TVF-REL': 'TVF release',
	'TVA-ATK': 'TVA attack', 'TVA-DCY': 'TVA decay', 'TVA-REL': 'TVA release',
	MFX1: 'MFX control 1', MFX2: 'MFX control 2', MFX3: 'MFX control 3', MFX4: 'MFX control 4',
	// what moves it
	BEND: 'Bender', AFT: 'Aftertouch', SYS1: 'System control 1', SYS2: 'System control 2', SYS3: 'System control 3',
	SYS4: 'System control 4', VELOCITY: 'Velocity', KEYFOLLOW: 'Keyfollow', TEMPO: 'Tempo', LFO1: 'LFO 1', LFO2: 'LFO 2',
	'PIT-ENV': 'Pitch envelope', 'TVF-ENV': 'TVF envelope', 'TVA-ENV': 'TVA envelope', PLAYMATE: 'Playmate',
};

// the parameters whose values are controllers or what they move, on every machine
const CONTROL = /destination \d+$|^(Patch|EFX:Control|System) control source \d+$|^(Matrix|MFX|System) Control \d+ (Source|Destination)/i;

export const isControl = (name) => CONTROL.test(name);
export const word = (t) => WORDS[t] || t;
