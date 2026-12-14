// A thing carried by the pointer from what was pressed onto what takes it: a strip's head onto another's (strips.js),
// a tone's chip onto a block's card (the tone page).  One at a time.  It is lifted once the pointer leaves what it
// pressed, so a plain click stays a click; its label follows the pointer; a release on what takes it hands it over,
// and a release anywhere else, or the pointer leaving the area it is carried in for none, lets it go.
//
// A set is whose the thing is (a token compared by identity): only its own takers take it.
//   lift(set, key, label, what)  a pressed element's handlers: it lifts `what`, `label` beside the pointer
//   take(set, key, drop)         a taker's: key its name among the set's takers (or key(e) where it is a function of
//                                the pointer: a key of a key strip), drop(what, key) once the release is through
//   area(set)                    the handlers of the area it is carried in (set null: any thing)
//   ghost(set)                   the label beside the pointer (set null: the things of a set with no ghost of its own)
//   carried(set)                 what is carried { what, label, over (the key of the taker under the pointer) }, or null
//   carryChanged                 a signal: lifted, let go, or over another taker

import { h, live, signal, watchSignal } from './ui.js';
import { platform } from './platform.js';

let held = null;
// how long the pointer may be out of every area before what it carries is let go
const CROSS_MS = 150;
export const carryChanged = signal();
const moved = signal();
const ownGhost = new WeakSet();

export const carried = (set) => (held && held.moving && (set == null || held.set === set) ? held : null);

function letGo() {
	if (!held)
		return;
	const was = held.moving;
	held = null;
	if (was) {
		carryChanged.emit();
		moved.emit();
	}
}

// a release anywhere lets it go, after what it was let go on has had it (the area's leaving is not always told: a page
// drawn again under the pointer takes the element the pointer was over, and its leaving with it)
function releaseAnywhere() {
	const doc = globalThis.document;
	if (!doc || !doc.addEventListener)
		return;
	const up = () => {
		doc.removeEventListener('pointerup', up);
		letGo();
	};
	doc.addEventListener('pointerup', up);
}

export function lift(set, key, label, what) {
	return {
		onpointerdown: (e) => {
			if (e.button !== 0)
				return;
			held = { set, key, label, what, moving: false, x: e.clientX, y: e.clientY, over: null, hit: null };
			releaseAnywhere();
		},
		onpointerleave: () => {
			if (held && held.set === set && held.key === key && !held.moving) {
				held.moving = true;
				carryChanged.emit();
			}
		},
	};
}

export function take(set, key, drop) {
	const keyOf = (e) => (typeof key === 'function' ? key(e) : key);
	return {
		// (the area's own handler, after this one, sees which taker the pointer is over)
		onpointermove: (e) => { if (held && held.moving && held.set === set) held.hit = keyOf(e); },
		onpointerup: (e) => {
			const d = held;
			if (!d || d.set !== set || !d.moving)
				return;
			const k = keyOf(e);
			letGo();
			// handed over once the release is through, not inside it
			if (k != null)
				platform.timer(() => drop(d.what, k), 0);
		},
	};
}

export function area(set) {
	const mine = () => held && (set == null || held.set === set);
	return {
		onpointerup: () => { if (mine()) letGo(); },
		// (into another area, or across the gap to one, it goes on)
		onpointerleave: () => {
			if (!mine())
				return;
			const was = held;
			was.out = true;
			platform.timer(() => { if (held === was && was.out) letGo(); }, CROSS_MS);
		},
		onpointermove: (e) => {
			if (!mine())
				return;
			held.out = false;
			if (!held.moving)
				return;
			held.x = e.clientX;
			held.y = e.clientY;
			const over = held.hit ?? null;
			held.hit = null;
			if (over !== held.over) {
				held.over = over;
				carryChanged.emit();
			}
			moved.emit();
		},
	};
}

export function ghost(set) {
	if (set != null)
		ownGhost.add(set);
	return live(watchSignal(moved), () => {
		const c = carried(set);
		return c && (set != null || !ownGhost.has(c.set))
			? h('div', { class: 'dragghost', style: { left: `${c.x + 14}px`, top: `${c.y + 10}px` } }, c.label) : h('div', { class: 'dragghost off' });
	});
}
