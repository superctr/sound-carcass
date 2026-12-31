// The machines the editor knows: one line a model, by hand, here and in files.cmake.  Each model's description is
// its directory's machine.js (machines/<model>/), the members machine_kit.js documents; what a family's machines
// share is the family's (families/<family>/).  The shell and the pages ask the description, never a model's name.

import { knownMachines } from '../machine_kit.js';
import { machine as xv5080 } from './xv5080/machine.js';
import { machine as xv3080 } from './xv3080/machine.js';
import { machine as jv1080 } from './jv1080/machine.js';
import { machine as jv2080 } from './jv2080/machine.js';
import { machine as jv880 } from './jv880/machine.js';
import { machine as sc55 } from './sc55/machine.js';
import { machine as sc55mk2 } from './sc55mk2/machine.js';
import { machine as sc88 } from './sc88/machine.js';
import { machine as sc88vl } from './sc88vl/machine.js';
import { machine as sc88pro } from './sc88pro/machine.js';
import { machine as vegspro } from './vegspro/machine.js';
import { machine as sc880 } from './sc880/machine.js';
import { machine as sc8820 } from './sc8820/machine.js';
import { machine as sc8850 } from './sc8850/machine.js';
import { machine as sd80 } from './sd80/machine.js';
import { machine as sd90 } from './sd90/machine.js';
import { machine as fantom } from './fantom/machine.js';
import { machine as sp700 } from './sp700/machine.js';
import { machine as s760 } from './s760/machine.js';
import { machine as s770 } from './s770/machine.js';
import { machine as s750 } from './s750/machine.js';
import { machine as m01rw } from './01rw/machine.js';
import { machine as m03rw } from './03rw/machine.js';
import { machine as m1r } from './m1r/machine.js';

export const MACHINES = {
	xv5080,
	xv3080,
	jv1080,
	jv2080,
	jv880,
	sc55,
	sc55mk2,
	sc88,
	sc88vl,
	sc88pro,
	vegspro,
	sc880,
	sc8820,
	sc8850,
	sd80,
	sd90,
	fantom,
	sp700,
	s760,
	s770,
	s750,
	'01rw': m01rw,
	'03rw': m03rw,
	m1r,
};

knownMachines(MACHINES);

// a machine's description, with what it runs now laid over it (machine.running), asked as the editor starts
export const machineOf = (id) => {
	const m = MACHINES[id] || null;
	return m && m.running ? { ...m, ...m.running() } : m;
};
