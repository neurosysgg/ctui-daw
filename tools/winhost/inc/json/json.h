#ifndef DAW_WIN_JSON_H
#define DAW_WIN_JSON_H

/* The little of ctui's json.h the Windows helper's scan writes with
 * (src/vst3/scan.c; ctui's own is POSIX through ctui.h): tools/winhost/
 * json_lite.c, the same output. */

#include "json/buf.h"

/* `text` (UTF-8) as a JSON string: ctui_json_quote's escapes */
void ctui_json_quote(CTUI_BUF *buf, const char *text);

#endif
