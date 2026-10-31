#ifndef DAW_SCREEN_H
#define DAW_SCREEN_H

#include <stdint.h>

#include "engine/model.h"

/* ctui-daw's screen (d2b): the transport, the tracks, the selected
 * track's device chain as knobs (racks Ableton's way), the computer
 * keyboard as a MIDI keyboard into that track, a piano strip showing
 * what it holds. The project plays live on driver ("pipewire", "null")
 * at quantum frames a cycle while the keyboard or the transport is on.
 * Takes p (frees it); title names it on the transport bar, dir is the
 * project's folder ctrl+S saves into (NULL: not saved yet, asked);
 * projects opens the Projects view over it at the start. 0 on a clean
 * exit. */
/* warn: what loading p left to say, NULL none */
int daw_screen_run(DAW_PROJECT *p, const char *title, const char *dir,
                   const char *driver, uint32_t quantum, int projects,
                   const char *warn);

/* a number from ctui-daw's config.json, fallback when it isn't there */
double daw_screen_config_number(const char *key, double fallback);

#endif
