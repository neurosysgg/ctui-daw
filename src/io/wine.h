#ifndef DAW_WINE_H
#define DAW_WINE_H

/* Windows VST3s under wine (ctui-wm's notes/render-tests.md "The bridge
 * under wine"): with $CTUI_DAW_WINE naming a wine prefix, its
 * "Program Files/Common Files/VST3" is searched too (vst3_bundle.h) and
 * a bundle with a Windows module (Contents/x86_64-win/NAME.vst3, or a
 * bare PE .vst3) is scanned and hosted by ctui-daw-vst3.exe -- the
 * helper built for Windows (src/vst3/'s _win.c files), beside this program or
 * $CTUI_DAW_VST3_EXE -- run by wine in that prefix: no Mono / Gecko
 * prompts (their installers overridden away), wine's chatter off, no
 * display unless $CTUI_DAW_WINE_DISPLAY lends one (an X server of its
 * own, never the desktop's: iZotope's plugins open a window loading and
 * die without one).
 *
 * The bridge's block and wakes as wine can reach them: the block a
 * memfd, the control channel a pipe each way, a block's wake a byte on a
 * pipe each way (asked, done) -- wine runs no futex of a Windows
 * program's. Wine's server opens a program's files, not the program, so
 * the helper's ends are named as the DAW's (Z:\proc\PID\fd\N), the DAW
 * keeping them until the helper's up. A round trip ~7 us. */

#include <spawn.h>
#include <stddef.h>
#include <sys/types.h>

/* the prefix ($CTUI_DAW_WINE) into out; 0 if none is set */
int daw_wine_prefix(char *out, size_t cap);
/* its VST3 folder; 0 if no prefix */
int daw_wine_vst3_dir(char *out, size_t cap);
/* whether bundle holds a Windows module (and so wants wine), its path
 * into out (NULL: not asked) */
int daw_wine_module(const char *bundle, char *out, size_t cap);
/* the helper started: wine, the Windows helper, verb ("scan", "host"),
 * the bundle as wine's path, cid and fds ("PID:N,N,N,N,N": the block,
 * the channel's in and out, asked, done; NULL: none), with fa's files
 * and the prefix's environment; -1 if no prefix, no helper or no wine */
pid_t daw_wine_spawn(const char *verb, const char *bundle, const char *cid,
                     const char *fds, const posix_spawn_file_actions_t *fa);

#endif
