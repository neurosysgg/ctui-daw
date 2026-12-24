#ifndef DAW_VST3_HOSTING_WIN_H
#define DAW_VST3_HOSTING_WIN_H

/* `ctui-daw-vst3.exe host BUNDLE CID FDS` (hosting_win.c): one instance
 * played through the bridge, as hosting.h's Linux one, on what FDS names
 * of the DAW's: "h:BLOCK,IN,OUT,ASKED,DONE", handles inherited from a
 * Windows DAW (io/plugins/vst3link_win.c), or "PID:BLOCK,IN,OUT,ASKED,DONE", a
 * Linux DAW's descriptors under wine (io/plugins/wine.h). The exit status:
 * 0 done, 1 it never got READY. */

int daw_vst3_host_win(const char *bundle, const char *cid, const char *fds);

#endif
