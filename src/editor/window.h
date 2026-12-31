#ifndef EDITOR_WINDOW_H
#define EDITOR_WINDOW_H

/* The editor in a window of its own: quickdom_pugl's window (a PUGL view with OpenGL, the pointer and the keys handed
 * to the document, its frames drawn by quickdom_gl) showing the editor's host (host.h), with the desktop's file
 * dialogs.  The caller owns the machine and the clock: it gives the host's operations, hands over what the machine
 * sends, moves the editor's time on and pumps the window from the thread that made it. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "editor/host.h"

namespace scemu::editor
{

typedef struct editor_window editor_window_t;

/* options and files as editor_host_create's; the size in the page's pixels; `parent` a native window to sit in, or 0
 * for a window of its own; `entry` the module to start (NULL: the editor's own, js/scemu_window.js) */
editor_window_t *editor_window_create(const editor_host_ops_t *ops, const char *options, const char *const *files,
                                      const char *title, int width, int height, uintptr_t parent, const char *entry,
                                      char *err, size_t err_size);
/* its host, for a test that drives it */
editor_host_t *editor_window_host(editor_window_t *w);
/* the editor started again in the window, a new host with these options and files (another machine's); false
 * with why in err, the window then without one */
bool editor_window_restart(editor_window_t *w, const char *options, const char *const *files, const char *title, char *err,
                           size_t err_size);
void editor_window_destroy(editor_window_t *w);
bool editor_window_show(editor_window_t *w);
/* hidden again, until the next show; one in a host's then runs no frames, its timers going on */
void editor_window_hide(editor_window_t *w);
/* the scale a plugin's host gives, device pixels per page pixel; zero: the system's */
void editor_window_set_scale(editor_window_t *w, double scale);
/* its size now, in the page's pixels */
void editor_window_size(const editor_window_t *w, int *width, int *height);
/* its size in device pixels, now and asked for (a plugin's host sizing it) */
void editor_window_pixels(const editor_window_t *w, int *width, int *height);
void editor_window_set_pixels(editor_window_t *w, int width, int height);
/* what the editor keeps between sessions as it holds it now, with the ops' kept (NULL without) */
const char *editor_window_kept(const editor_window_t *w);

/* the MIDI the machine sent; the editor's time on to `ms`; the window's events for up to `timeout` seconds */
void editor_window_receive(editor_window_t *w, int port, const uint8_t *bytes, size_t count);
void editor_window_heard(editor_window_t *w, int port, const uint8_t *bytes, size_t count);
void editor_window_advance(editor_window_t *w, double ms);
void editor_window_pump(editor_window_t *w, double timeout);
/* with the ops' source, the reload Ctrl+R asked for since the last call: the start options' page as JSON ({ mode, sub }),
 * malloc'd, or NULL; the caller restarts the editor once the pump has returned */
char *editor_window_take_reload(editor_window_t *w);
/* the user closed it, or a script asked it to (the window operation "quit") */
bool editor_window_closed(const editor_window_t *w);

/* the editor laid out at width x height and drawn into an image instead of the screen (an RGBA buffer width x height
 * x 4), in the window's context without showing it, for tests */
bool editor_window_snapshot(editor_window_t *w, uint8_t *rgba, int width, int height);
/* the next file dialog answered with path ("" cancelled) and not opened, for tests */
void editor_window_browse_as(editor_window_t *w, const char *path);

}

#endif
