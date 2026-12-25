// What the M1R's and 01R/W's descriptions share (machines/<model>/machine.js): their records' tabs and pages, their
// family, their tables, their System page, and what a restart breaks off

import { sendingLoss, sendingCut } from '../../dumps.js';
import { korg as korgFamily, readKorg } from './family.js';
import { korgProgramPage, korgCombinationPage, korgSystemPage, korgSystemReads } from './pages.js';

// a Korg's dumps on their way to it, which a restart breaks off
export const SENT = { restartLoss: sendingLoss, switchedOn: sendingCut };
// a Korg's records (maps/<model>.json, store.js): its program (a DRUMS one's kit with it) and combination, each a tab,
// before LIBRARY; its global data on MACHINE's System page
export const KORG = { family: korgFamily, map: undefined, identity: false, nameLen: 10, modes: ['COMBINATION', 'PROGRAM', 'LIBRARY', 'MACHINE'],
	sounds: { COMBINATION: korgCombinationPage, PROGRAM: korgProgramPage }, tables: readKorg,
	system: true, systemPage: korgSystemPage, systemReads: korgSystemReads };
