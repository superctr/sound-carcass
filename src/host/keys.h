/* The panels' keys by name, one table for every front end (host/keys.c).
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef SCEMU_KEYS_H
#define SCEMU_KEYS_H

#include "scemu/scemu.h"

namespace scemu::host
{

/* a key of the model's panel by the editor's panels' name for it, or -1 */
int scemu_key_named(const char *model, const char *name);
/* the name of a key of the model's panel, "" for none */
const char *scemu_key_name(const char *model, scemu_button_t button);
/* the table's names one by one, NULL past the last: for a usage line */
const char *scemu_key_at(int n);
/* a model's own names for its keys, which it takes beside the table's (the JD-990's: "tone-switch-1"), one by one */
const char *scemu_key_of_at(const char *model, int n);

/* what the port for a mouse or a remote holds, by name: "none", "mouse", "rc100", "rc100+mouse" (scemu_ext_port_t);
 * -1 for another */
int scemu_ext_port_named(const char *name);
const char *scemu_ext_port_name(scemu_ext_port_t device);
/* the RC-100's keys by name ("edit", "f1", "inc", "start-stop", ...; scemu_remote_key_t), or -1; one by one for a
 * usage line, NULL past the last */
int scemu_remote_key_named(const char *name);
const char *scemu_remote_key_at(int n);

}

#endif
