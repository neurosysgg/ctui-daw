#ifndef DAW_VST3LINK_H
#define DAW_VST3LINK_H

/* What joins the DAW to a plugin's helper, whatever the system: the block
 * both map, the wakes about it, the control channel, the process itself.
 * What goes over them is vst3host.c's. vst3link_posix.c: a memfd, futexes,
 * a socket, a pidfd (under wine pipes: wine.h); vst3link_win.c: a file
 * mapping, events, a pipe each way, a process handle. One of them is
 * built. */

#include <stddef.h>
#include <stdint.h>

#include "engine/bridge.h"

typedef struct DAW_VST3_LINK DAW_VST3_LINK;

/* a block of size bytes, zeroed, and the ways to a helper for pl's bundle
 * (none started yet): NULL and why in err when there's none to have */
DAW_VST3_LINK *daw_vst3_link_new(const DAW_BRIDGE_PLUGIN *plugin, size_t size,
                                 char *err, size_t cap);
/* the block, as the DAW maps it */
DAW_BRIDGE_SHM *daw_vst3_link_shm(const DAW_VST3_LINK *conn);
/* the helper started on it, the block's head filled in: 0 and why in err.
 * Its output's dropped unless $CTUI_DAW_VST3_LOG names a file for it */
int daw_vst3_link_start(DAW_VST3_LINK *conn, const char *helper,
                        const DAW_BRIDGE_PLUGIN *plugin, char *err, size_t cap);
/* the helper's loaded, or won't be: what was kept for its start let go */
void daw_vst3_link_up(DAW_VST3_LINK *conn);
/* the channel closed, the helper given ms to end, then killed. The block
 * stays; the caller has set QUIT and moved request on */
void daw_vst3_link_quit(DAW_VST3_LINK *conn, unsigned ms);
/* quit already: the block and the rest let go */
void daw_vst3_link_free(DAW_VST3_LINK *conn);

/* the helper's pid, -1 none */
int daw_vst3_link_pid(const DAW_VST3_LINK *conn);
/* whether it's gone, at once; realtime */
int daw_vst3_link_gone(const DAW_VST3_LINK *conn);
/* killed, not waited for; realtime */
void daw_vst3_link_kill(DAW_VST3_LINK *conn);
/* what else to say of a helper that ended loading `plugin` ("" nothing) */
const char *daw_vst3_link_hint(const DAW_BRIDGE_PLUGIN *plugin);

/* the helper told request moved; realtime */
void daw_vst3_link_wake(DAW_VST3_LINK *conn);
/* until done isn't d, at most ns, or a spurious wake; realtime */
void daw_vst3_link_nap(DAW_VST3_LINK *conn, uint32_t d, int64_t ns);
/* until state isn't STARTING, at most ns, or a spurious wake */
void daw_vst3_link_nap_starting(DAW_VST3_LINK *conn, int64_t ns);

/* the control channel (vst3proto_kinds.h's messages): one sent, 0 if it
 * couldn't be */
int daw_vst3_link_send(DAW_VST3_LINK *conn, uint32_t kind, const void *ctx,
                       uint32_t len);
/* the next one, waited for at most ms: its bytes malloc'd, a NUL past
 * them. 0 none (the end, an error, the time), -1 one past the limit: the
 * channel's out of step for good */
int daw_vst3_link_recv(DAW_VST3_LINK *conn, uint32_t *kind, void **data,
                       uint32_t *len, int ms);
/* whether the channel's open; closed for good */
int daw_vst3_link_open(const DAW_VST3_LINK *conn);
void daw_vst3_link_hang_up(DAW_VST3_LINK *conn);
/* the helper let put a window of its own in front of ours (Windows keeps
 * that to the program in front) */
void daw_vst3_link_front(const DAW_VST3_LINK *conn);

/* the helper's `scan` of bundle, its whole output (malloc'd, a NUL past
 * it), read as it comes: silence for timeout_ms is a hang, and ends it
 * (timed: 1). NULL and why it gave none: it didn't start, crashed, hung */
char *daw_vst3_link_scan(const char *helper, const char *bundle,
                         unsigned timeout_ms, int *timed, char *why,
                         size_t cap);

#endif
