// What the S-7xx samplers' descriptions share (machines/<model>/machine.js): their family, tabs and pages, their
// disks, WRITE…, the S-770's and S-750's Controller and media, the CRT

import { s7 as s7Family } from './family.js';
import { s7PerfPage, s7PatchPage, s7PartialPage, s7Volume } from './pages.js';
import { s7SamplePage } from './sample.js';
import { monitorPage } from '../../monitor.js';

// The S-7xx samplers: the volume's records by their numbers (pages.js), MACHINE, LIBRARY's MEDIA pages where the host
// has its library, and MONITOR where the machine has a CRT (the SP-700 has none); the
// full panel, and in place of a compact strip the CRT beside the RC-100 (crt: panel.js); their memory the EEPROM's settings;
// device ID 1 as they leave the factory, since they do not answer the identity request; a record's answer in messages of
// 256 bytes some 150 ms apart
export const S7_SOUNDS = { PERFORMANCE: s7PerfPage, PATCH: s7PatchPage, PARTIAL: s7PartialPage, SAMPLE: s7SamplePage };
export const S7_MODES = ['PERFORMANCE', 'PATCH', 'PARTIAL', 'SAMPLE', 'LIBRARY', 'MACHINE'];
// MACHINE: the system disk they boot; a hard disk made no larger than the 579 MB their format uses.  A file's Data
// Sets sent to the places they name in the loaded volume (dataSetsInPlace)
export const S7_DISKS = [100, 250, 500];
export const S7 = { family: s7Family, systemDisk: true, dataSetsInPlace: true, media: { disk: { sizes: S7_DISKS } }, modes: S7_MODES, sounds: S7_SOUNDS, strip: null, tables: null, gs: null, system: false, device: 0,
	systemControls: [], names: {}, memory: 'settings', mameNvram: false, pace: { gap: 400 },
	// WRITE… saves the volume's records as a file, without the waves
	write: { title: 'Save the volume’s records as a file, without the waves', target: 'project', of: s7Volume } };
// MACHINE: the S-770's and S-750's Controller, formatted disks and 720 KB floppies (S770)
export const steps = (top) => Array.from({ length: top / 2 + 1 }, (_, i) => 2 * i);
export const S770 = { controller: { names: ['Panel (LCD)', 'Mouse (CRT)', 'Mouse and RC-100 (CRT)'] },
	media: { disk: { sizes: S7_DISKS, formatted: [{ label: 'S-770', word: 's770', what: 'Formatted as the S-770 and S-750 format it, ready to save to.', name: 12 }] },
		floppy: { sizes: [720], formatted: [{ label: 'S-770', word: 's770fd', what: 'Formatted as the S-770 formats it, ready to save to.' }] } } };
export const S7_CRT = { ...S7, crt: true, software: 'disks', modes: ['MONITOR', ...S7_MODES], sounds: { MONITOR: monitorPage, ...S7_SOUNDS } };
