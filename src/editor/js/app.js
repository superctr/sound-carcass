// The editor: the machine's context (context.js) and the shell over it (shell.js), in the host's frame (hostframe.js).  Every host starts it by this
// module: the browser's page, scemu's player and its command-line tool.

import { makeContext } from './context.js';
import { startShell } from './shell.js';
import { hostFrame } from './hostframe.js';
import { importFile } from './library.js';
import * as syx from './syx.js';
import { addSources } from './soundbrowser.js';
import { fileSources } from './libfiles.js';
import { firstHeader } from './scripting.js';

// the library's files and the other profiles as sources of the sound browser, after the machine's own
addSources(fileSources);

const ctx = await makeContext();
ctx.syx = syx;
ctx.importFile = importFile;
// (a scenario may ask for the shell alone, as where there is no player about it: its header's `frame: none`)
await startShell(ctx, firstHeader().frame === 'none' ? null : hostFrame(ctx));
// the context where tests and tools reach it, once the shell stands, under the name it had when the editor was the
// XVs' alone
globalThis.xv = ctx;
