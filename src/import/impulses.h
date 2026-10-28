#ifndef DAW_IMPULSES_H
#define DAW_IMPULSES_H

#include <stddef.h>

/* Where impulse responses live (d12; the user's call: Serum 2's way,
 * ~/Documents/Xfer/Serum 2 Presets/Impulses/{Factory,User}):
 * ~/Documents/ctui-daw/Impulses -- $CTUI_DAW_IMPULSES instead when set
 * -- its Factory folder ours, generated (engine/effects/irgen.h), its User one
 * yours. The browser has it as a place; a file under it opened makes a
 * Convolver. */

/* the folder into out; 0 if there's no home to put it in */
int daw_impulses_dir(char *out, size_t cap);

/* dir/Factory's files made where missing (FLAC, 24 bits, 48 kHz; none
 * overwritten: one replaced by hand stays) and dir/User made: the files
 * written, -1 on a failure (its reason in err) */
int daw_impulses_make(const char *dir, char *err, size_t errlen);

#endif
