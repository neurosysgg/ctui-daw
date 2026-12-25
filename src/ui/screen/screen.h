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
 * projects opens the start screen over it (start_view.c: the recent
 * projects, New, Open) when there's a project to offer; window
 * (DAW_SCREEN_WINDOW_*) a window of its own: OWN opens one itself (ctui's
 * vk/host.h, built with DAW_OWN_WINDOW), else asks the desktop's ctui-host
 * (ctui's link/hostwin.h); HOST asks ctui-host first; the terminal when
 * neither can be had. Inside a ctui-term pane it's drawn over the pane's
 * link either way. 0 on a clean exit. */
enum { DAW_SCREEN_TERMINAL, DAW_SCREEN_WINDOW_OWN, DAW_SCREEN_WINDOW_HOST };
/* warn: what loading `project` left to say, NULL none */
int daw_screen_run(DAW_PROJECT *project, const char *title, const char *dir,
                   const char *driver, uint32_t quantum, int projects,
                   int window, const char *warn);

/* what opens without a song: a synth track (the synth into a delay) and a
 * rack layering two chains of tracker voices; NULL out of memory */
DAW_PROJECT *daw_screen_starter(void);

/* a number from ctui-daw's config.json, fallback when it isn't there */
double daw_screen_config_number(const char *key, double fallback);
/* the projects folder: config.json's "projects", else ~/Music/ctui-daw */
void daw_screen_projects_root(char *out, size_t cap);

#endif
