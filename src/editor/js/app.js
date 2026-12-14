// The editor: the machine's context (context.js) and the shell over it (shell.js).  Every host starts it by this
// module: the browser's page, scemu's player and its command-line tool.

import { makeContext } from './context.js';
import { startShell } from './shell.js';
import { importFile } from './library.js';
import * as syx from './syx.js';
import { addSources } from './soundbrowser.js';
import { fileSources } from './libfiles.js';
import './scripting.js';

// the library's files and the other profiles as sources of the sound browser, after the machine's own
addSources(fileSources);

const ctx = await makeContext();
ctx.syx = syx;
ctx.importFile = importFile;
await startShell(ctx);
// the context where tests and tools reach it, once the shell stands, under the name it had when the editor was the
// XVs' alone
globalThis.xv = ctx;
