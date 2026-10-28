#ifndef DAW_VST3_HOSTING_H
#define DAW_VST3_HOSTING_H

/* `ctui-daw-vst3 host BUNDLE CID`: one instance of a class, played
 * through the bridge's block (engine/bridge.h) mapped from fd 3, its
 * state over the control socket on fd 4 (io/plugins/vst3proto.h). The instance
 * is set up as a host does -- buses arranged (stereo where it can,
 * else what the plugin says) and activated, setupProcessing, setActive,
 * setProcessing -- the block READY, then blocks are processed on a
 * thread of their own (FTZ, SCHED_FIFO when the system lets it) until
 * the DAW says QUIT or the socket closes. The exit status: 0 done, 1 it
 * never got READY. */

int daw_vst3_host_main(const char *bundle, const char *cid, int shm_fd,
                       int ctl_fd);

#endif
