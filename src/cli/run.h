/* scemu-cli --editor --run FILE.js [MODEL|PROFILE] --temp DIR [--seconds LIMIT]: a scenario of the end-to-end tests run in the editor
 * (js/scripting.js's runScenario) against the machine a profile makes, as scgui makes it (host/machine.h, and the drive
 * and projects of host/storage.h), with no window: the machine runs on its own time, a millisecond at a time, and the
 * editor's time is the machine's, so the scenario's waits move the machine on and a run gives the same answers each
 * time.  The settings and profile are a scratch configuration in DIR (made from the user's ROM and samples folders
 * where it is not there), never the user's own.  Each step and its answer are written to standard
 * output as the scenario takes them, and a last line "e2e: pass|fail|skip: ..."; the exit status 0, 1 or 77.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef CLI_RUN_H
#define CLI_RUN_H

namespace scemu::cli
{

/* the arguments after --editor --run */
int run_scenario(int argc, char **argv);

}

#endif
