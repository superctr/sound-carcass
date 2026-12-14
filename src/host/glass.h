/* The unit's display as the editor's glass shows it, for scgui's editor and scemu-cli's: RGBA as a canvas keeps it,
 * drawn at `pitch` whole pixels a dot pitch (1 for a pixel a dot), each dot smaller than its pitch by the glass's
 * gap, its edges covering their pixels in part so that the gaps fade rather than vanish at a small pitch.  The XVs'
 * and the JVs' glasses are opaque, with the unlit dots faintly there, or `clear`, the dots alone over a clear glass
 * for a panel drawing's own glass to show through; the Sound Canvases' are clear always, their lit dots alone (the
 * panel drawing has the unlit ones), laid out as the panel's cells, fields and level bars.  A glass whose backlight is
 * off (scemu_backlight) is drawn dark, opaque.  Not the library's. */
#ifndef SCEMU_GLASS_H
#define SCEMU_GLASS_H

#include <stdbool.h>
#include <stdint.h>
#include "scemu/scemu.h"

/* the most pixels a glass has: a larger pitch is taken down to the largest that fits */
#define SCEMU_GLASS_PIXELS (1 << 21)
#define SCEMU_GLASS_PITCH_MAX 32

namespace scemu::host
{

/* the glass's size at a pixel a pitch, 0 by 0 for a model without one */
void scemu_glass_size(const char *model, int *width, int *height);
/* the glass blank, before the machine runs */
void scemu_glass_blank(const char *model, int pitch, bool clear, uint8_t *rgba, int *width, int *height);
/* the machine's display now, `blink` the phase of the cursor's blink; false where it cannot be read */
bool scemu_glass(scemu_t *m, const char *model, bool blink, int pitch, bool clear, uint8_t *rgba, int *width,
                 int *height);

/* what a panel drawing shows of the glass beside its dots: whether the display is on (its unlit glass shown while it
 * is off) and whether the Sound Canvases' L and R marks are lit; false for a model without a glass */
bool scemu_glass_state(scemu_t *m, const char *model, bool *display_on, bool *marks);

}

#endif
