// A Sound Canvas's PATCH: its temporary patch, which is the GS map itself: the system, the parts and their
// controllers, the effects (gs.js).  Each page reads what it shows from the unit, and the mixer follows the channels
// the unit hears.

import { h, select, nameField, live, watchStore, heldNote, holdHandlers, previewNote, PREVIEW_MS } from '../../ui.js';
import { noteName } from '../../map.js';
import { platform } from '../../platform.js';
import { range, modeName, word } from '../../pagekit.js';
import { drumStrip, slider } from '../../strips.js';
import { stripOf, partsViews } from '../../parts.js';
import { gsPages, gsFrame, hasMonitor, monitorAnswers, gsFollow, GS_CHANNEL, groupTabs, shownGroup, partMap, pickSound, modifyGroups, toneName, userSource, userInstName,
	userInstReads, gsParts } from '../../gs.js';
import { soundPicker } from '../../soundbrowser.js';
import { mapName, romBanks } from './library.js';
import { scEffectsReads, scEffectsViews } from '../../fx_sc.js';
import { ownPage } from '../../tonepage.js';
import { kit, sliderRows } from '../../tonekit.js';

// what a machine calls the things these pages name, shared with the XVs' pages
export { word };

const NAV = ['System', 'Parts', 'Tone', 'MIDI', 'Splits', 'Mixer', 'Effects'];
// the pages that show every part, each read whole (the system's has the parts' rows under it)
const WHOLE = ['System', 'Parts', 'Tone', 'MIDI', 'Splits'];
// what the mixer shows of a part
const MIXER = ['Rx. Channel', 'Use for Rhythm Part', ...Object.values(GS_CHANNEL)];
// and of its extension: the map its sounds are named from, and its EFX
const MIXER_EXT = ['Tone Map Number', 'Tone Map-0 Number', 'Part EFX Assign'];

// The system as an own page of sections (tonepage.js): PATCH (the temporary patch's name; GS RESET, which puts every
// part and effect back to its defaults, in its bar), the system mode where there is one (the SC-88's single or
// double module), MASTER; under them the parts' rows, as PARTS has them
function systemPage(ctx, G) {
	const S = G.store, { G: grp } = kit({ ...ctx, map: G.map, store: S });
	const reset = () => {
		S.set(G.system, 'Mode Set', 0, false, true);
		S.flush();
		ctx.status('GS Reset sent.');
		ctx.unitReset();
	};
	const patch = { id: 'PATCH', title: word(ctx, 'PATCH'), tools: [{ label: 'GS RESET', title: 'Every part and effect back to its defaults', run: reset }],
		forms: [{ lines: [[grp(capital(word(ctx, 'PATCH').toLowerCase()), { node: nameField(S, G.common, 'Name', NAME_LENGTH), cols: 3, h: 50 })]] }] };
	const mode = G.has(G.setup, 'System Mode Set') ? { id: 'SYSTEM', title: 'SYSTEM', forms: [{ lines: [[grp('System mode',
		{ node: select(S, G.setup, 'System Mode Set', { label: 'Mode', w: 160 }), cols: 3, h: 50 })]] }] } : null;
	const masters = G.map.block(G.system.id).params.filter((p) => /^Master/.test(p.name));
	const master = { id: 'MASTER', title: 'MASTER', forms: [{ lines: [[grp('Master', sliderRows(Math.min(2, masters.length),
		masters.map((p) => [p.name.replace(/^Master /, ''), slider(S, G.system, p.name)])))]] }] };
	return [ownPage({ key: `scown:${ctx.machine.id}`, shown: 'system', top: true, rows: [[patch, mode, master].filter(Boolean)], narrow: [[patch, mode].filter(Boolean), [master]],
		again: () => ctx.render(false) }), ...gsPages.Parts(ctx, G)];
}

// the patch's name: the common's first sixteen bytes
const NAME_LENGTH = 16;
const nameParams = (G) => G.map.block(G.common.id).params.filter((p) => p.fmt.ascii).map((p) => p.name);

// what a page shows, to read: the patch's name (the mode bar's) on every page, the parts each with its channel
// followed
function readsOf(ctx, sub) {
	const G = ctx.gs, out = [];
	if (sub !== 'Effects')
		out.push({ at: G.common, only: nameParams(G) });
	// the mixer's parts those of the group shown, the other pages' every group's the editor reaches
	const g = Math.min(ctx.state.gsGroup || 0, G.groups - 1);
	const parts = (fn) => (sub === 'Mixer' ? range(16).map((k) => g * 16 + k) : range(G.parts).filter((p) => G.reaches(G.group(p)))).forEach(fn);
	const partPage = sub === 'Mixer' || WHOLE.includes(sub);
	if (sub === 'System')
		out.push({ at: G.system, only: ctx.machine.family.sysParams });
	// the User Drum Sets' names, which the drum parts' strips and lists may show
	if (partPage && G.userDrum(0))
		out.push(...range(G.userDrums).map((d) => ({ at: G.userDrum(d).name, store: G.userDrum(d).store })));
	// and the User Instruments' sources, which name them
	if (partPage)
		out.push(...userInstReads(G));
	// the mixer needs a part's channel, sound, level, pan and sends alone, and its EFX
	if (partPage)
		parts((p) => {
			out.push({ at: G.part(p), only: sub === 'Mixer' ? MIXER : null, done: () => gsFollow(ctx, G, p) });
			if (G.ext(p))
				out.push({ at: G.ext(p), only: [...MIXER_EXT, ...(hasMonitor(G) && monitorAnswers(G) ? ['Part Monitor Level'] : [])].filter((n) => G.has(G.ext(p), n)) });
		});
	// an open row's controllers
	if (sub === 'Parts' || sub === 'System')
		out.push(...((ctx.state.open || {})[ctx.state.mode] || []).filter((p) => p < G.parts && G.ctrl(p)).map((p) => G.ctrl(p)));
	if (sub === 'Effects')
		out.push(...[G.common, G.eq, G.efx, G.userEfxTypes].filter(Boolean), ...scEffectsReads(ctx, G));
	return out;
}

const capital = (w) => w[0].toUpperCase() + w.slice(1);

// the page the tab opens on until another is chosen
const FIRST = 'System';

// The temporary patch's name in the mode bar opens LIBRARY's setups: what the unit plays is a setup, kept in files
const setupsPick = (ctx) => ({ title: 'The setups in LIBRARY', run: () => {
	ctx.state.libKind = 'SETUPS';
	ctx.state.libSel = [];
	ctx.goto('LIBRARY', 'The setup now');
} });

// The temporary patch's tab, as `mode`; what the mode bar's name picks where the machine has one (the SC-880's patches
// and performances), else LIBRARY's setups
export function scSoundPage(mode, namePick = setupsPick) {
	const sub = (ctx) => (NAV.includes(ctx.state.sub[mode]) ? ctx.state.sub[mode] : FIRST);
	return {
		navOf: () => [[mode, NAV]],
		first: FIRST,
		over: () => [['Mixer', 'MIXER'], ['Effects', 'EFFECTS']],
		// its parts follow the channels' messages as the unit hears them (context.js)
		follows: true,
		// the patch's own page first, named for it; a drum part's set is edited on DRUM
		frame(ctx, s) {
			const title = this.title(ctx);
			return gsFrame(ctx, ctx.gs, s, { set: { pos: '', name: title },
				tops: [['System', word(ctx, 'PATCH')], ['Parts', 'PARTS'], ['Tone', 'TONE'], ['MIDI', 'MIDI'], ['Splits', 'SPLITS']],
				drum: ctx.modes.DRUM ? () => ctx.goto('DRUM') : null });
		},
		build(ctx) {
			const s = sub(ctx);
			return s === 'System' ? systemPage(ctx, ctx.gs) : gsPages[s](ctx, ctx.gs);
		},
		reads: (ctx) => readsOf(ctx, sub(ctx)),
		// EFFECTS with each of its blocks chosen, for the page tours
		views: (ctx) => (sub(ctx) === 'Effects' ? scEffectsViews(ctx, ctx.gs) : sub(ctx) === 'Parts' ? partsViews(ctx, ctx.state.mode, gsParts(ctx, ctx.gs)) : []),
		namePick,
		// the patch's name, as the unit keeps it in the patch common
		title(ctx) {
			const n = ctx.store.name(ctx.gs.common, NAME_LENGTH);
			return n && n !== 'INIT' ? n : capital(word(ctx, 'temporary patch'));
		},
		where: (ctx) => `The ${word(ctx, 'temporary patch')}`,
	};
}

export const scPatchPage = scSoundPage('PATCH');

// ---------------------------------------------------------------- DRUM

// A drum map's setup (two a port group, MAP1 and MAP2, for the parts that play them) and the User Drum Sets, as the XVs'
// rhythm set is edited: its notes in a list, named as the set the map's part plays names them (maps/names/<model>.json),
// a click choosing one and playing it; the note chosen in bands.
// what a part needs read to say which drum map and set it plays
const PLAYER = ['Rx. Channel', 'Use for Rhythm Part', 'Tone Number CC#00 Value', 'Tone Number PC Value'];
// a User Drum Set's notes' sources, which name them in the list
const SOURCE = ['Source Drum Set Map', 'Source Drum Set PC Value', 'Source Note Number'];

const drumNav = (ctx) => ['Map 1', 'Map 2', ...(ctx.gs.userDrum(0) ? range(ctx.gs.userDrums).map((d) => `User Set ${65 + d}`) : [])];
const drumSub = (ctx) => (drumNav(ctx).includes(ctx.state.sub[modeName(ctx, 'DRUM')]) ? ctx.state.sub[modeName(ctx, 'DRUM')] : 'Map 1');
const isUser = (ctx) => drumSub(ctx).startsWith('User');

// a map's sounds' names: its drum sets', and a set's notes' {key: name}
const named = (ctx, map) => ctx.nameFile && ctx.nameFile.maps[String(map)];
function setName(ctx, map, pc) {
	const n = named(ctx, map), s = n && n.drums.find(([p]) => p === pc);
	return s ? s[1] : `set ${pc + 1}`;
}
function noteNames(ctx, map, pc) {
	const n = named(ctx, map), l = n && n.notes && n.notes[String(pc)];
	return l ? Object.fromEntries(l) : null;
}

// the part that plays what the page edits: the drum map's first, the User Drum Set's; null for none
function playerOf(ctx, G) {
	if (isUser(ctx))
		return userPlayer(ctx, G, +drumSub(ctx).slice(-2) - 65);
	return playersOf(ctx, G, +drumSub(ctx).slice(-1) - 1, shownGroup(ctx, G))[0] || null;
}
// its channel as the keyboard plays it (a port group's from 16 on), or null
function drumChannel(ctx) {
	const G = ctx.gs, x = playerOf(ctx, G);
	return x && x.ch < 16 ? G.group(x.p) * 16 + x.ch : null;
}

// An edit of a User Drum Set heard: the part that plays it plays the copy it took when the set was chosen, so the set
// is chosen on it again once the edits stop a moment
let rechoose = null;
// the User Drum Set the page edits chosen again on its part, now
function chooseAgain(ctx) {
	const G = ctx.gs, d = +drumSub(ctx).slice(-2) - 65;
	platform.cancel(rechoose);
	rechoose = null;
	const x = userPlayer(ctx, G, d);
	if (x && x.ch < 16)
		ctx.channels.select(ctx.channels.at(G.group(x.p), x.ch), 0, x.map, 64 + d);
}
function drumEdited(ctx, at) {
	const G = ctx.gs;
	if (!isUser(ctx) || !G.userDrum(0))
		return;
	const d = +drumSub(ctx).slice(-2) - 65, U = G.userDrum(d);
	if (at.id !== U.note(0).id && at.id !== U.name.id)
		return;
	platform.cancel(rechoose);
	rechoose = platform.timer(() => chooseAgain(ctx), 150);
}

// the first part of group A that plays User Drum Set d, or null
function userPlayer(ctx, G, d) {
	for (const m of [0, 1]) {
		const x = playersOf(ctx, G, m, 0).find((y) => userSetOf(G, y) === d);
		if (x)
			return x;
	}
	return null;
}

// a part's drum set's name: a User Drum Set's its own, as the unit keeps it
function playedName(ctx, G, x) {
	const u = userSetOf(G, x);
	return u != null ? setStore(G, G.userDrum(u)).name(G.userDrum(u).name, 12) || `USER ${65 + u}` : setName(ctx, x.map, x.pc);
}

// the parts of group g that play drum map m: each its part, channel, map and set
function playersOf(ctx, G, m, g) {
	const S = G.store;
	return range(16).map((k) => g * 16 + k).filter((p) => S.get(G.part(p), 'Use for Rhythm Part') === m + 1)
		.map((p) => ({ p, ch: S.get(G.part(p), 'Rx. Channel'), map: partMap(ctx, G, p), pc: S.get(G.part(p), 'Tone Number PC Value') }));
}
// the store a set is in: a User Drum Set's own where it has one (the SC-880's), else the editor's
const setStore = (G, D) => (D && D.store) || G.store;
const drumOf = (ctx, G) => (isUser(ctx) ? G.userDrum(+drumSub(ctx).slice(-2) - 65) : G.drum(+drumSub(ctx).slice(-1) - 1, shownGroup(ctx, G)));

// a User Drum Set's notes, each named as its source's.  A source note of 0 is the note itself: the SC-8850's factory
// sets read so and play each note's own (the sound of a note of theirs and their source set's the same, sample for
// sample)
function userNotes(ctx, G, d) {
	const D = G.userDrum(d), S = setStore(G, D);
	const nameOf = (k) => {
		const at = D.note(k), n = noteNames(ctx, S.get(at, SOURCE[0]), S.get(at, SOURCE[1]));
		return n && n[S.get(at, SOURCE[2]) || k];
	};
	return range(128).map((k) => [k, nameOf(k)]);
}
// the User Drum Set a part's set is: 65 or 66 of the SC-88 map and later (0 or 1), else null
const userSetOf = (G, x) => (G.userDrum(0) && x.map >= 2 && x.pc >= 64 && x.pc < 64 + G.userDrums ? x.pc - 64 : null);
// the model's own map: the last its names have
const ownMap = (ctx) => (ctx.nameFile ? Object.keys(ctx.nameFile.maps).length : 1);

// the notes in the list and their names: a drum map's those its first part's set names (a User Drum Set's its sources'),
// without a part the model's STANDARD's (set 1 of its own map); a User Drum Set's every note
function notesOf(ctx, G) {
	if (isUser(ctx))
		return userNotes(ctx, G, +drumSub(ctx).slice(-2) - 65);
	const first = playersOf(ctx, G, +drumSub(ctx).slice(-1) - 1, shownGroup(ctx, G))[0];
	const u = first ? userSetOf(G, first) : null;
	if (u != null) {
		const all = userNotes(ctx, G, u), some = all.filter(([, n]) => n);
		return some.length ? some : all;
	}
	const names = first ? noteNames(ctx, first.map, first.pc) : noteNames(ctx, ownMap(ctx), 0);
	return names ? Object.entries(names).map(([k, n]) => [+k, n]) : range(128).map((k) => [k, null]);
}
// the note chosen: the one kept where the list has it and it is named (or nothing is), else the lowest named one, else
// the list's first
function keyOf(ctx, notes) {
	const k = ctx.state.drumKey, any = notes.some(([, n]) => n);
	if (notes.some(([n, name]) => n === k && (name || !any)))
		return k;
	const named = notes.find(([, n]) => n);
	return named ? named[0] : notes.length ? notes[0][0] : 36;
}

// the note of a row of NOTES heard while it is held, one for each MIDI connection, kept across the page's drawings
const noteHolds = new WeakMap();
const noteHold = (midi) => noteHolds.get(midi) || noteHolds.set(midi, heldNote(midi)).get(midi);

// which parts play what a page edits, in words, as an item of a group on the columns its words take
const whoItem = (who) => ({ node: h('span', { class: 'hint' }, who), cols: Math.max(2, Math.ceil((who.length * 7 + 16) / 68)), h: 24 });

function drumPage(ctx, G) {
	const st = ctx.state, user = isUser(ctx), g = shownGroup(ctx, G), D = drumOf(ctx, G);
	// the set's own store (an SC-880 User Rhythm Set's), and G with it for what edits the set
	const S = setStore(G, D), GD = S === G.store ? G : { ...G, store: S };
	const m = user ? null : +drumSub(ctx).slice(-1) - 1;
	const players = user ? [] : playersOf(ctx, G, m, g), first = players[0];
	const notes = notesOf(ctx, G), key = keyOf(ctx, notes), K = D.note(key);
	// heard on the part that plays the map, or the User Drum Set; on none, nothing
	const player = playerOf(ctx, G);
	const hold = noteHold(ctx.midi);
	const name = (notes.find(([n]) => n === key) || [])[1];
	const who = user ? (player ? `part ${G.label(player.p)}` : 'no part: LOAD it on one to hear it')
		: players.length ? players.map((x) => `part ${G.label(x.p)}: ${playedName(ctx, G, x)}`).join(', ')
			: `no part of this group (named as ${setName(ctx, ownMap(ctx), 0)})`;
	const { K: Kn, T, V, G: grp } = kit({ ...ctx, map: G.map, store: S });
	const title = user ? `${word(ctx, 'User Drum Set').toUpperCase()} ${drumSub(ctx).slice(-2)}` : `${word(ctx, 'drum map').toUpperCase()} ${m + 1}`;
	const set = { id: 'SET', title, forms: [{ lines: [[grp('Name', { node: nameField(S, D.name, 'Name', 12), cols: 3, h: 50 }),
		grp(user ? 'Plays as' : 'Played by', whoItem(who)),
		grp('Play on a part', { node: loader(ctx, G, user ? +drumSub(ctx).slice(-2) - 65 : null, m, g), cols: 3, h: 30 })]] }] };
	const instrument = grp('Instrument', { node: h('span', {}, name || '\u2014'), cols: 2, h: 24 }, user ? { node: sourceField(ctx, GD, K, key), cols: 5, h: 50 } : null,
		Kn(K, user ? 'Play Note' : 'Play Note Number', 'Pitch'));
	const output = grp('Output', Kn(K, 'Level', 'Level'), Kn(K, 'Panpot', 'Pan'));
	const sends = grp('Sends', Kn(K, 'Reverb Send Level', 'Reverb'), Kn(K, 'Chorus Send Level', 'Chorus'), Kn(K, 'Delay Send Level', 'Delay'));
	const play = grp('Play', V(K, 'Assign Group Number', 'Group'), T(K, 'Rx. Note Off', 'Note off'), T(K, 'Rx. Note On', 'Note on'));
	const keySec = { id: 'KEY', title: `KEY ${noteName(key)}`, forms: [{ lines: [[instrument, output, sends, play]] }, { lines: [[instrument, output], [sends, play]] }] };
	return [user ? null : groupTabs(ctx, G),
		ownPage({ key: `scdrum:${ctx.machine.id}`, shown: `${drumSub(ctx)}:${key}`, rows: [[set], [keySec]], again: () => ctx.render(false) })];
}

// DRUM's frame: the map or the User Drum Set (its neighbours the others) and the key chosen; row 2 the keys, each
// named on a slant as the set the map's part plays names it; a key is one page.  The sidebar the maps and sets, the
// one shown with its named keys under it.
function drumFrame(ctx, sub) {
	const G = ctx.gs, st = ctx.state, mode = modeName(ctx, 'DRUM');
	const notes = notesOf(ctx, G), key = keyOf(ctx, notes), names = new Map(notes), any = notes.some(([, n]) => n);
	const hold = noteHold(ctx.midi);
	const pick = (n, play = true) => {
		st.drumKey = st.clickedKey = n;
		ctx.render(true);
		if (play) {
			hold.press(() => drumChannel(ctx), n, PREVIEW_MS);
			platform.timer(() => hold.release(), PREVIEW_MS + 250);
		}
	};
	const D = drumOf(ctx, G), setName_ = setStore(G, D).name(D.name, 12);
	const subs = drumNav(ctx), label = (s) => (s.startsWith('User') ? `U${s.slice(-2)}` : `MAP ${s.slice(-1)}`);
	const maps = () => subs.map((s) => ({ pos: label(s), name: s, sel: s === drumSub(ctx), go: () => ctx.goto(mode, s) }));
	const lo = Math.max(0, Math.min(21, ...notes.map(([n]) => n))), hi = Math.min(127, Math.max(108, ...notes.map(([n]) => n)));
	const keys = (d) => notes.filter(([n, name]) => name || !any || st.showAll || n === key).map(([n, name]) => ({ d, pos: noteName(n), name: name || '', empty: !name, sel: n === key, go: () => pick(n) }));
	return {
		crumbs: [{ pos: label(drumSub(ctx)), name: setName_ || drumSub(ctx), sub: drumSub(ctx), list: maps },
			{ pos: noteName(key), name: names.get(key) || '—', sub: drumSub(ctx), list: () => keys(0) }],
		strip: drumStrip({ lo, hi, name: (n) => names.get(n) || '', cur: key, pick, at: stripOf(`drum:${drumSub(ctx)}`) }),
		tabs: null, all: any && notes.some(([, n]) => !n),
		tree: () => subs.flatMap((s) => [{ d: 0, pos: label(s), name: s, open: s === drumSub(ctx), go: () => ctx.goto(mode, s) }, ...(s === drumSub(ctx) ? keys(1) : [])]),
		heard: (n, ch, port) => { if (n !== key && names.has(n) && drumChannel(ctx) === port * 16 + ch) pick(n, false); },
	};
}

// A part of the group (or of group A, for a User Drum Set) made to play this map, or the User Drum Set: the part chosen,
// then LOAD
function loader(ctx, G, user, m, g) {
	const S = G.store, st = ctx.state, group = user != null ? 0 : g;
	const parts = range(16).map((k) => group * 16 + k);
	if (!parts.includes(st.drumLoadPart))
		st.drumLoadPart = group * 16 + 9;
	const pick = h('select', { onchange: (e) => { st.drumLoadPart = +e.value; } },
		parts.map((p) => h('option', { value: p, selected: p === st.drumLoadPart }, `Part ${G.label(p)}`)));
	const load = () => {
		const p = st.drumLoadPart, at = G.part(p);
		if (user == null) {
			// the part's drum map: this one
			S.set(at, 'Use for Rhythm Part', m + 1);
			S.flush();
			ctx.status(`Part ${G.label(p)} plays drum map ${m + 1}.`);
		} else {
			// a drum part, the User Drum Set chosen as drum set 65 or 66 of the model's own map
			if (!S.get(at, 'Use for Rhythm Part')) {
				S.set(at, 'Use for Rhythm Part', 1);
				S.flush();
			}
			const ch = S.get(at, 'Rx. Channel'), maps = ctx.nameFile ? Object.keys(ctx.nameFile.maps).length : 0;
			if (ch < 16)
				ctx.channels.select(ctx.channels.at(G.group(p), ch), 0, maps, 64 + user);
			ctx.status(`Part ${G.label(p)} plays User Drum Set ${65 + user}.`);
		}
		ctx.reloadSoon(400);
	};
	return h('div', { class: 'grid' }, pick, h('button', { onclick: load }, 'LOAD'));
}

// the name in the mode bar chooses the drum set the map's first part plays (the map's own drum sets, by its map)
function drumPick(ctx) {
	const G = ctx.gs;
	if (isUser(ctx))
		return null;
	const first = playersOf(ctx, G, +drumSub(ctx).slice(-1) - 1, shownGroup(ctx, G))[0];
	if (!first || first.ch >= 16)
		return null;
	const at = ctx.channels.at(G.group(first.p), first.ch);
	return { title: `Choose the drum set part ${G.label(first.p)} plays`,
		run: () => pickSound(ctx, { at, G, part: first.p, map: first.map, rhythm: true, title: `Part ${G.label(first.p)}'s drum set`, reload: true }) };
}

// The ROM's sounds of a kind as the sound browser's one source of them (a User Instrument's or a User Drum Set note's
// source): the maps its banks, current(map, x) the one chosen, choose(map, x) taking it; o.side, o.channel as the
// browser's
function sourcePicker(ctx, kind, title, current, choose, o = {}) {
	const banks = romBanks(ctx, kind), src = { id: 'ROM', label: kind === 'INSTRUMENTS' ? 'Instruments' : 'Drum sets', group: ctx.machine.title, banks };
	const at = (b, k) => b.sel(k);
	return soundPicker(ctx, null, null, { title, ...o, catalog: { kinds: [kind], sources: () => [src], opensBank: true,
		current: () => {
			for (const b of banks)
				for (let k = 0; k < b.count; k++)
					if (current(at(b, k)))
						return { bank: b, k };
			return null;
		},
		choose: (kd, b, k) => choose(at(b, k)) } });
}

// A User Drum Set note's source, as the wave field is: its map, set and note by name, the browser opened by a click
function sourceField(ctx, G, K, key) {
	const S = G.store;
	return h('div', { class: 'ctl' }, h('label', {}, 'Map, set and note'), live(watchStore(S, K), () => {
		const map = S.get(K, SOURCE[0]), pc = S.get(K, SOURCE[1]), key = S.get(K, SOURCE[2]);
		const names = noteNames(ctx, map, pc) || {};
		return h('button', { class: 'wavebtn', style: { width: '320px' }, title: 'Choose the sound from the maps\' drum sets', onclick: () => sourceBrowser(ctx, G, K, key) },
			`${mapName(ctx, map)} \u00B7 ${setName(ctx, map, pc)} \u00B7 ${key} ${names[key] || noteName(key)}`);
	}));
}

// The source browser: the maps' drum sets in the sound browser, the set's notes beside the list.  A set pressed is
// the source with the note it had; a note pressed the source, heard where a part plays the set (the set chosen again on
// it first, which plays a copy of it)
function sourceBrowser(ctx, G, K, key) {
	const S = G.store, hold = heldNote(ctx.midi);
	// (the source as it opened, which Put back sets again: the note with the set)
	const was = SOURCE.map((n) => S.get(K, n));
	let touched = false;
	const set = (map, pc, note) => {
		touched = true;
		S.group(() => { S.set(K, SOURCE[0], map); S.set(K, SOURCE[1], pc); S.set(K, SOURCE[2], note); });
		S.flush();
		chooseAgain(ctx);
	};
	const notes = (update) => {
		const map = S.get(K, SOURCE[0]), pc = S.get(K, SOURCE[1]), cur = S.get(K, SOURCE[2]);
		const names = noteNames(ctx, map, pc) || {};
		return h('div', { class: 'sside' }, h('div', { class: 'sh' }, 'NOTE'), h('div', { class: 'sn' }, setName(ctx, map, pc)),
			h('div', { class: 'keys' }, Object.entries(names).map(([k, n]) => h('div', { class: `it${+k === cur ? ' sel' : ''}`, key: `${map}:${pc}:${k}`, reveal: +k === cur,
				...holdHandlers(() => { set(map, pc, +k); hold.press(() => drumChannel(ctx), previewNote('note') ? key : null, 120); update(); }, hold.release) },
			h('span', { class: 'n' }, noteName(+k)), h('span', {}, n)))));
	};
	sourcePicker(ctx, 'DRUM SETS', 'The note’s source', ([, map, pc]) => S.get(K, SOURCE[0]) === map && S.get(K, SOURCE[1]) === pc,
		([, map, pc]) => set(map, pc, S.get(K, SOURCE[2])), { side: notes, channel: () => drumChannel(ctx), closed: () => { hold.stop(); ctx.render(false); },
			restore: () => () => set(...was), touched: () => touched });
}

// what DRUM reads: the group's parts (which map and set each plays); the name and the note chosen; a User Drum Set's
// notes' sources (a row a request), which name its list
function drumReads(ctx) {
	const G = ctx.gs, g = shownGroup(ctx, G), D = drumOf(ctx, G), S = setStore(G, D);
	const out = [];
	// the parts (a User Drum Set's group A's, which LOAD plays it on)
	range(16).forEach((k) => {
			const p = (isUser(ctx) ? 0 : g) * 16 + k;
			out.push({ at: G.part(p), only: PLAYER });
			if (G.ext(p))
				out.push({ at: G.ext(p), only: ['Tone Map Number', 'Tone Map-0 Number'].filter((n) => G.has(G.ext(p), n)) });
		});
	if (isUser(ctx)) {
		range(128).forEach((k) => S.leaf(D.note(k)));
		const params = G.map.block(D.note(0).id).params.filter((q) => SOURCE.includes(q.name));
		out.push(...params.map((q) => ({ range: [D.at.base + q.offset, 128], store: S })));
	}
	out.push({ at: D.name, store: S }, () => {
		const more = [];
		const first = isUser(ctx) ? null : playersOf(ctx, G, +drumSub(ctx).slice(-1) - 1, g)[0];
		const u = first ? userSetOf(G, first) : null;
		if (u != null) {
			const U = G.userDrum(u), US = setStore(G, U);
			range(128).forEach((k) => US.leaf(U.note(k)));
			more.push({ at: U.name, store: US }, ...G.map.block(U.note(0).id).params.filter((q) => SOURCE.includes(q.name))
				.map((q) => ({ range: [U.at.base + q.offset, 128], store: US })));
		}
		return [...more, () => [{ at: D.note(keyOf(ctx, notesOf(ctx, G))), store: S }]];
	});
	return out;
}

export const scDrumPage = {
	navOf: (ctx) => [[modeName(ctx, 'DRUM'), drumNav(ctx)]],
	first: 'Map 1',
	frame: drumFrame,
	build: (ctx) => drumPage(ctx, ctx.gs),
	reads: drumReads,
	namePick: drumPick,
	channel: drumChannel,
	edited: drumEdited,
	title(ctx) {
		const D = drumOf(ctx, ctx.gs), n = setStore(ctx.gs, D).name(D.name, 12);
		return n || capital(word(ctx, isUser(ctx) ? 'User drum set' : 'drum map'));
	},
	where: (ctx) => (isUser(ctx) ? `A ${word(ctx, 'User Drum Set')}` : `${capital(word(ctx, 'drum map'))} ${drumSub(ctx).slice(-1)}`),
};

// ---------------------------------------------------------------- INSTRUMENT

// The User Instruments: 256 sounds, variations 64 and 65 of the SC-88 map and later, each a preset tone (its source)
// with the eight Tone Modify offsets of its own, which add to the part's.  A bank's 128 in a list, named as their
// sources (as the unit's display names them), those with an offset marked; the one chosen in bands.  A part plays
// the copy it took when the sound was chosen, so an edit chooses it again on the part that plays it.
const instNav = ['Bank 64', 'Bank 65'];
const instBank = (ctx) => (instNav.includes(ctx.state.sub[modeName(ctx, 'INSTRUMENT')]) ? instNav.indexOf(ctx.state.sub[modeName(ctx, 'INSTRUMENT')]) : 0);
const instProgram = (ctx) => ctx.state.instProgram || 0;
const MODIFY = (G) => G.map.block(G.userInst(0, 0).id).params.filter((q) => q.name.startsWith('Tone Modify'));
const instNumber = (b, pp) => `${64 + b}:${String(pp + 1).padStart(3, '0')}`;

// the parts of group A that play User Instrument pp of bank b (a tone part on the SC-88 map or later)
function instPlayers(ctx, G, b, pp) {
	const S = G.store;
	return range(16).filter((p) => !S.get(G.part(p), 'Use for Rhythm Part') && S.get(G.part(p), 'Tone Number CC#00 Value') === 64 + b
		&& S.get(G.part(p), 'Tone Number PC Value') === pp && partMap(ctx, G, p) >= 2)
		.map((p) => ({ p, ch: S.get(G.part(p), 'Rx. Channel'), map: partMap(ctx, G, p) }));
}
// the channel the keyboard plays the User Instrument on: its first part's, or null
function instChannel(ctx) {
	const G = ctx.gs, x = instPlayers(ctx, G, instBank(ctx), instProgram(ctx))[0];
	return x && x.ch < 16 ? x.ch : null;
}

// the User Instrument chosen again on the part that plays it, now
let instRechoose = null;
function instChooseAgain(ctx) {
	const G = ctx.gs, b = instBank(ctx), pp = instProgram(ctx);
	platform.cancel(instRechoose);
	instRechoose = null;
	const x = instPlayers(ctx, G, b, pp)[0];
	if (x && x.ch < 16)
		ctx.channels.select(ctx.channels.at(0, x.ch), 64 + b, x.map, pp);
}
function instEdited(ctx, at) {
	const G = ctx.gs, U = G.userInst(instBank(ctx), instProgram(ctx));
	if (at.id !== U.id || at.base !== U.base)
		return;
	platform.cancel(instRechoose);
	instRechoose = platform.timer(() => instChooseAgain(ctx), 150);
}

// whether a User Instrument has an offset of its own
function modified(G, at) {
	return G.store.leaf(at).seen && MODIFY(G).some((q) => G.store.get(at, q.name) !== 64);
}

function instPage(ctx, G) {
	const st = ctx.state, b = instBank(ctx), pp = instProgram(ctx), U = G.userInst(b, pp);
	const players = instPlayers(ctx, G, b, pp);
	const who = players.length ? players.map((x) => `part ${G.label(x.p)}`).join(', ') : 'no part: LOAD it on one to hear it';
	const { G: grp } = kit({ ...ctx, map: G.map, store: G.store });
	const inst = { id: 'INST', title: `${word(ctx, 'User Instrument').toUpperCase()} ${instNumber(b, pp)}`, forms: [{ lines: [[grp('Source', { node: instSourceField(ctx, G, U), cols: 5, h: 50 }),
		grp('Played by', whoItem(who)),
		grp('Play on a part', { node: instLoader(ctx, G, b, pp), cols: 3, h: 30 })]] }] };
	const modify = { id: 'MODIFY', title: 'TONE MODIFY', forms: [{ lines: [modifyGroups(G, U)] }] };
	return [ownPage({ key: `scinst:${ctx.machine.id}`, shown: `${b}:${pp}`, rows: [[inst], [modify]], again: () => ctx.render(false) })];
}

// INSTRUMENT's frame: the bank and the instrument chosen; the sidebar the banks, the one shown with its 128
// instruments under it, those with an offset of their own marked
function instFrame(ctx) {
	const G = ctx.gs, st = ctx.state, mode = modeName(ctx, 'INSTRUMENT'), b = instBank(ctx), pp = instProgram(ctx);
	const pick = (k) => { st.instProgram = st.clickedInst = k; ctx.render(true); };
	const insts = (d) => range(128).map((k) => ({ d, pos: String(k + 1).padStart(3, '0'), name: `${userInstName(ctx, G, b, k)}${modified(G, G.userInst(b, k)) ? ' \u2022' : ''}`,
		sel: k === pp, go: () => pick(k) }));
	const banks = () => instNav.map((s, i) => ({ pos: String(64 + i), name: s, sel: i === b, go: () => ctx.goto(mode, s) }));
	return {
		crumbs: [{ pos: String(64 + b), name: instNav[b], sub: instNav[b], list: banks },
			{ pos: String(pp + 1).padStart(3, '0'), name: userInstName(ctx, G, b, pp), sub: instNav[b], list: () => insts(0) }],
		strip: null, tabs: null,
		tree: () => instNav.flatMap((s, i) => [{ d: 0, pos: String(64 + i), name: s, open: i === b, go: () => ctx.goto(mode, s) }, ...(i === b ? insts(1) : [])]),
	};
}

// A part of group A made to play the User Instrument: a tone part, the instrument chosen on the model's own map
function instLoader(ctx, G, b, pp) {
	const S = G.store, st = ctx.state;
	if (st.instLoadPart == null || st.instLoadPart > 15)
		st.instLoadPart = 0;
	const pick = h('select', { onchange: (e) => { st.instLoadPart = +e.value; } },
		range(16).map((p) => h('option', { value: p, selected: p === st.instLoadPart }, `Part ${G.label(p)}`)));
	const load = () => {
		const p = st.instLoadPart, at = G.part(p);
		if (S.get(at, 'Use for Rhythm Part')) {
			S.set(at, 'Use for Rhythm Part', 0);
			S.flush();
		}
		const ch = S.get(at, 'Rx. Channel');
		if (ch < 16)
			ctx.channels.select(ctx.channels.at(0, ch), 64 + b, ownMap(ctx), pp);
		ctx.status(`Part ${G.label(p)} plays User Instrument ${instNumber(b, pp)}.`);
		ctx.reloadSoon(400);
	};
	return h('div', { class: 'grid' }, pick, h('button', { onclick: load }, 'LOAD'));
}

// The source, as the drum notes' is: its map, number and name, the browser opened by a click
function instSourceField(ctx, G, U) {
	const S = G.store;
	return h('div', { class: 'ctl' }, h('label', {}, 'Map and tone'), live(watchStore(S, U), () => {
		const s = userSource(G, U);
		return h('button', { class: 'wavebtn', style: { width: '320px' }, title: 'Choose the tone from the maps', onclick: () => instSourceBrowser(ctx, G, U) },
			s ? `${mapName(ctx, s.map)} · ${s.msb}:${String(s.pc + 1).padStart(3, '0')} ${toneName(ctx, s.map, s.msb, s.pc)}` : '—');
	}));
}

// The source browser: the maps' tones in the sound browser; a press takes one, heard where a part plays the User
// Instrument (chosen again on it first)
const SOURCE_TONE = ['Source Tone Map', 'Source Tone CC#00 Value', 'Source Tone PC Value'];
function instSourceBrowser(ctx, G, U) {
	const S = G.store;
	sourcePicker(ctx, 'INSTRUMENTS', 'The User Instrument’s source', ([msb, map, pc]) => { const s = userSource(G, U); return !!s && s.map === map && s.msb === msb && s.pc === pc; },
		([msb, map, pc]) => {
			S.group(() => { S.set(U, SOURCE_TONE[0], map); S.set(U, SOURCE_TONE[1], msb); S.set(U, SOURCE_TONE[2], pc); });
			S.flush();
			instChooseAgain(ctx);
		}, { channel: () => instChannel(ctx), closed: () => ctx.render(false) });
}

// what INSTRUMENT reads: group A's parts (which plays the instrument), the bank's every parameter (a row a request:
// the list's names and marks), the instrument chosen whole
function instReads(ctx) {
	const G = ctx.gs, b = instBank(ctx), out = [];
	range(16).forEach((p) => {
		out.push({ at: G.part(p), only: PLAYER });
		if (G.ext(p))
			out.push({ at: G.ext(p), only: ['Tone Map Number', 'Tone Map-0 Number'].filter((n) => G.has(G.ext(p), n)) });
	});
	range(128).forEach((pp) => G.store.leaf(G.userInst(b, pp)));
	out.push(...G.map.block(G.userInst(0, 0).id).params.map((q) => ({ range: [G.userInst(b, 0).base + q.offset, 128] })));
	return out;
}

export const scInstPage = {
	navOf: (ctx) => [[modeName(ctx, 'INSTRUMENT'), instNav]],
	first: 'Bank 64',
	frame: instFrame,
	build: (ctx) => instPage(ctx, ctx.gs),
	reads: instReads,
	namePick: (ctx) => ({ title: `Choose the ${word(ctx, 'User Instrument')}'s source`, run: () => instSourceBrowser(ctx, ctx.gs, ctx.gs.userInst(instBank(ctx), instProgram(ctx))) }),
	channel: instChannel,
	edited: instEdited,
	title: (ctx) => userInstName(ctx, ctx.gs, instBank(ctx), instProgram(ctx)),
	where: (ctx) => `${word(ctx, 'User Instrument')} ${instNumber(instBank(ctx), instProgram(ctx))}`,
};
