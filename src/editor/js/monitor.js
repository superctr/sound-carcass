// MONITOR: the sampler's CRT, the host's pointer over it the firmware's (the panel's CRT, panel.js), and beside it,
// on the S-760, a remote: its key codes over MIDI, as the RC-760 sends them (a DT1 to 01 00 00 10, the code in two
// nibbles).  The S-770 and S-750 have no remote.  While the panel shows the CRT the page leaves it there and shows
// the side alone.  Below the remote, where the host runs the machine
// (scgui), the emulation's speed, to shorten a load from disc: 1, 2, 4 or 8 times, or as fast as the host can; and
// the speed it runs at, asked of the host every half second.  Between them a CD player (cdplayer.js), while an audio
// disc is in a drive.

import { h, live, watchSignal, signal, section } from './ui.js';
import { platform } from './platform.js';
import { cdSection } from './cdplayer.js';

const S760_KEYS = [
	[4, [['MODE', 0x01], ['MENU', 0x24], ['COMMAND', 0x12], ['EXIT', 0x16]]],
	[4, [['JUMP', 0x15], ['MARK', 0x10], ['HOME', 0x23], ['START/STOP', 0x13]]],
	[6, [['F1', 0x17], ['F2', 0x18], ['F3', 0x19], ['F4', 0x1a], ['F5', 0x1b], ['F6', 0x1c]]],
	[3, [['S1', 0x2e], ['△', 0x2d], ['S2', 0x2f], ['◁', 0x2b], ['▽', 0x2a], ['▷', 0x2c]]],
	[2, [['DEC', 0x30], ['INC', 0x31]]],
	[3, [['7', 0x39], ['8', 0x3a], ['9', 0x3b], ['4', 0x36], ['5', 0x37], ['6', 0x38], ['1', 0x33], ['2', 0x34], ['3', 0x35], ['0', 0x32], ['ENTER', 0x3c]]],
];
const PANE = 360, GAP = 16;
const SPEEDS = [['1×', '1'], ['2×', '2'], ['4×', '4'], ['8×', '8'], ['Max', 'max']];

function keyEntry(ctx, code) {
	const body = [0x01, 0x00, 0x00, 0x10, code >> 4, code & 15];
	const sum = (128 - body.reduce((a, b) => a + b, 0) % 128) % 128;
	ctx.midi.send([0xf0, 0x41, ctx.midi.device, 0x34, 0x12, ...body, sum, 0xf7]);
}

const cols = (n) => ({ display: 'grid', gridTemplateColumns: `repeat(${n}, minmax(0, 1fr))`, gap: '6px' });

function remote(ctx) {
	if (ctx.model !== 's760')
		return null;
	const key = ([label, k]) => h('button', { onpointerdown: () => keyEntry(ctx, k) }, label);
	return section('REMOTE (MIDI)', null,
		h('div', { style: { display: 'grid', gap: '12px' } },
			S760_KEYS.map(([n, ks]) => h('div', { class: 'monitor-keys', style: cols(n) }, ks.map(key)))));
}

const speedChanged = signal();
let speedNow = null, polling = false;

function askSpeed(request) {
	let r = null;
	try { r = JSON.parse(platform.machine(request) || 'null'); } catch { /* none */ }
	const got = r && r.speed != null ? { speed: String(r.speed), actual: Number(r.actual) || 0 } : null;
	if (JSON.stringify(got) !== JSON.stringify(speedNow)) {
		speedNow = got;
		speedChanged.emit();
	}
	return got;
}

function pollSpeed() {
	askSpeed('speed');
	platform.timer(pollSpeed, 500);
}

function speed() {
	if (!platform.machine || askSpeed('speed') == null)
		return null;
	if (!polling) {
		polling = true;
		platform.timer(pollSpeed, 500);
	}
	return h('div', {}, live(watchSignal(speedChanged), () => {
		const now = speedNow || { speed: '1', actual: 0 };
		return section('EMULATION SPEED', `actual ${now.actual.toFixed(2)}×`,
			h('div', { class: 'monitor-keys', style: { display: 'grid', gridTemplateColumns: `repeat(${SPEEDS.length}, minmax(0, 1fr))`, gap: '6px' } },
				SPEEDS.map(([label, v]) => h('button', { class: v === now.speed ? 'on' : '', onclick: () => askSpeed(`speed ${v}`) }, label))));
	}));
}

function side(ctx) {
	return h('div', { style: { width: `${PANE}px`, flex: 'none', display: 'flex', flexDirection: 'column', gap: `${GAP}px` } },
		remote(ctx), h('div', {}, cdSection(), speed()));
}

export const monitorPage = {
	title: () => 'Monitor',
	where: () => 'The screen, a remote where the unit has one, and the emulation’s speed',
	build(ctx) {
		const crt = ctx.panel && ctx.panel.crt;
		const signals = [ctx.panelChanged, ...(crt ? crt.signals : [])].filter(Boolean).map(watchSignal);
		return live(signals, () => {
			const inPanel = !!(ctx.panel && ctx.panel.crt) && ['compact', 'crt'].includes(ctx.panelShown());
			const W = Math.max(200, window.innerWidth - PANE - 3 * GAP);
			const ca = crt ? crt.aspect() : 4 / 3;
			const room = window.innerHeight - 190 - (crt && ['full', 'sb55'].includes(ctx.panelShown()) ? crt.fullHeight() : 0);
			const H = Math.floor(Math.max(150, Math.min(W / ca, room))), cw = Math.round(H * ca);
			const note = (text) => h('div', { class: 'hint', style: { width: `${cw}px`, height: `${H}px`, flex: 'none', display: 'flex',
				alignItems: 'center', justifyContent: 'center', border: '1px dashed var(--line)', boxSizing: 'border-box' } }, text);
			const screen = !crt ? note('No CRT.') : inPanel ? note('The CRT is in the panel above.') : crt.screen(cw, H);
			return h('div', { style: { display: 'flex', gap: `${GAP}px`, padding: `${GAP}px`, alignItems: 'flex-start' } },
				h('div', { style: { width: `${cw}px`, height: `${H}px`, flex: 'none', overflow: 'hidden' } }, screen), side(ctx));
		});
	},
};
