/* scgui: --control DIR, the windows driven from outside for tests.
 *
 * DIR/cmd is a file of commands, a line each, taken whole (renamed, read, removed) as soon as the commands before
 * it are done; a writer makes it whole and links it in only where none is there.  The commands are run one at a time,
 * the window drawn between them, and each is answered in DIR/out, a line each, once it has taken effect: its number
 * (counted on from the last line already in DIR/out), then "ok" with any answer, or "error: " and why.  An error of
 * the editor's script (an exception, a promise rejected with no handler) is a line of its own, "! error: " and its
 * message and stack.  The commands (TEXT may be in double quotes, and must be where it ends in a number):
 *   shot NAME                   the window as it is now, at its own size, into DIR/NAME.ppm; answers the size
 *   size                        the window's size in the page's pixels, as WxH
 *   click X Y, dbl X Y          the left button pressed there (twice)
 *   mdown X Y BUTTON MODS, mup  one button pressed or let go there (0 left, 1 middle, 2 right; MODS 1 Shift, 2 Ctrl, 4 Alt)
 *   move X Y                    the pointer moved there
 *   wheel X Y DY [DX]           the wheel turned there, DY lines (positive down), DX sideways (positive right)
 *   text STRING                 typed
 *   key NAME, down NAME, up NAME  a key pressed and let go, held, let go (the editor's names, after Shift+, Ctrl+,
 *                               Alt+ as held with it)
 *   press TEXT [#N], dblpress   the control on screen whose text, title or name (a glyph's button's aria-label) is
 *                               TEXT (else the one it begins), the topmost layer's (a list dropped over the page, a
 *                               dialog, the page), scrolled into view and pressed at its middle as the pointer would
 *                               (js/control.js); #N the Nth of several, which is otherwise an error naming them
 *   find TEXT                   the controls press would choose among, a box each (x,y wxh); an error where none
 *   wait idle [SECONDS]         until the editor is idle (editor_host_idle) and scgui's own work for it done
 *                               (ops.busy), for 0.3 s on end with the window drawn since
 *   wait text TEXT [SECONDS]    until TEXT is on screen (in any element's text)
 *   wait boot [SECONDS]         until the machine has loaded and booted (60 s by default for each)
 *   req REQUEST                 one of the editor's requests of scgui ("\n" a new line), answered
 *   browse PATH                 the next file dialog answered with PATH, none opened ("browse" alone: cancelled);
 *                               several paths with "\n" between them, for a dialog that takes many
 *   quit                        scgui ended as by closing its window
 * A command led by "list " goes to the playlist's window.  Any other line is JavaScript, run in the editor as a test's
 * line is (js/scripting.js: the object `app`, whose app.help() lists what it can do, and `expect`): its value answered
 * after "ok" (JSON where it is not a string), a promise waited for, or "error: " and the exception's message.  The
 * commands above stay as they were; a line led by one of their words is that command.
 *
 * Without a directory (scgui's --eval LINE alone) the lines are those given (control_add), and the answers go to
 * standard output. */
#ifndef SCGUI_CONTROL_H
#define SCGUI_CONTROL_H

#include <stdbool.h>
#include <stddef.h>
#include "editor/window.h"

namespace scemu::scgui
{

typedef struct control control_t;

typedef struct control_ops
{
	void *user;
	/* an editor's request of scgui answered (malloc'd, or NULL) */
	char *(*request)(void *user, const char *request);
	/* the machine booted (1), not yet (0), or never to be (-1, why in why) */
	int (*booted)(void *user, char *why, size_t why_size);
	/* scgui asked to end */
	void (*quit)(void *user);
	/* scgui's own work for the editor under way (an image's contents being read, the library walked): true, what in why */
	bool (*busy)(void *user, char *why, size_t why_size);
} control_ops_t;

/* `dir` NULL: no directory, the lines added alone */
control_t *control_open(const char *dir, const control_ops_t *ops);
/* a line to run after those taken already (scgui's --eval), before DIR/cmd's */
void control_add(control_t *c, const char *line);
void control_close(control_t *c);
/* the commands due run on the windows (the playlist's NULL where it is not open); once each time they are pumped */
void control_run(control_t *c, editor::editor_window_t *main_window, editor::editor_window_t *list_window);

}

#endif
