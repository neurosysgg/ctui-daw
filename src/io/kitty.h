#ifndef DAW_IO_KITTY_H
#define DAW_IO_KITTY_H

#include <stddef.h>
#include <stdint.h>

/* kitty's theme for a window drawn without kitty (`-w`'s own): the cells
 * on the default colours and the 16 indexed ones as kitty would show
 * them, read by the installed kitty's own config parser (its includes
 * too) -- ctui-wm's ctui-host asks it the same way. */

/* color0-15, then foreground and background, 0xRRGGBB */
#define DAW_KITTY_COLOURS 18
#define DAW_KITTY_FG 16
#define DAW_KITTY_BG 17

/* asks `kitty +runpy` (~50 ms, 5 s at most): 1, or 0 (why in why, `palette`
 * left alone) when there's no kitty or it said something else */
int daw_kitty_palette(uint32_t palette[DAW_KITTY_COLOURS], char *why,
                      size_t cap);
/* the script's output (`len` bytes: a "#rrggbb" line a colour) into
 * `palette`: 1, or 0 (`palette` left alone) unless it's DAW_KITTY_COLOURS
 * such lines exactly */
int daw_kitty_palette_parse(const char *out, size_t len,
                            uint32_t palette[DAW_KITTY_COLOURS]);

#endif
