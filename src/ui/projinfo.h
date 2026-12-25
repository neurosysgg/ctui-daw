#ifndef DAW_UI_PROJINFO_H
#define DAW_UI_PROJINFO_H

#include <stddef.h>
#include <stdint.h>

#include "engine/edit.h"
#include "engine/model.h"

/* Project info on the screen (File > Project info...): the song's fields
 * (model.h's DAW_INFO) edited a line at a time -- the screen's logic, no
 * ctui (the suites test it headless). */

/* the longest field the box edits, in bytes (a longer one, an import's
 * comment, is shown and not edited) */
#define DAW_UI_INFO_TEXT 8192

/* field f's label ("Title", ...); "" past them */
const char *daw_ui_info_label(DAW_INFO info);

/* a typed character (its code point) after text's as UTF-8, if it fits in
 * cap bytes; 0 for a control character or when it doesn't */
int daw_ui_text_type(char *text, size_t cap, uint32_t ch);
/* text's last character taken off (a whole UTF-8 sequence) */
void daw_ui_text_back(char *text);

/* field `info` set to text, blanks at its ends trimmed (empty: unset), as a
 * step of h's command (begun by the caller); 0 when it's that already or
 * out of memory */
int daw_ui_info_set(DAW_HISTORY *history, DAW_PROJECT *project, DAW_INFO info,
                    const char *text);

#endif
