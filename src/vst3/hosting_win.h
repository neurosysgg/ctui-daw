#ifndef DAW_VST3_HOSTING_WIN_H
#define DAW_VST3_HOSTING_WIN_H

/* `ctui-daw-vst3.exe host BUNDLE CID FDS` (hosting_win.c): one instance
 * played through the bridge under wine, as hosting.h's Linux one, on
 * the DAW's descriptors FDS names ("PID:BLOCK,IN,OUT,ASKED,DONE";
 * io/plugins/wine.h). The exit status: 0 done, 1 it never got READY. */

int daw_vst3_host_wine(const char *bundle, const char *cid, const char *fds);

#endif
