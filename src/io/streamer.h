#ifndef DAW_STREAMER_H
#define DAW_STREAMER_H

#include "engine/stream.h"

/* The reader side of streaming (engine/stream.h's protocol): a claimed
 * slot's file opened at its start and read ahead into its ring
 * (src/io/audio.c's decoders), a released one closed and freed. A thread
 * for the realtime engine; or pumped by hand, a pass filling every
 * claimed ring as far as it goes, before each of the offline render's
 * blocks (DAW_HOST.pump) -- so a render with streamed samples is the
 * same bits as with them whole. */

typedef struct DAW_STREAMER DAW_STREAMER;

/* a reader over `streams` (outliving it); NULL out of memory */
DAW_STREAMER *daw_streamer_new(DAW_STREAMS *streams);
/* its thread, polling every ~2 ms while there's nothing to read; 0 if it
 * couldn't start */
int daw_streamer_start(DAW_STREAMER *streamer);
/* the thread stopped (if started), every file closed, `streamer` freed */
void daw_streamer_free(DAW_STREAMER *streamer);

/* one pass by hand: every released slot freed, every claimed ring filled
 * as far as it goes (not with the thread running) */
void daw_streamer_pump(DAW_STREAMER *streamer);
/* DAW_HOST.pump's shape: user is the DAW_STREAMER */
void daw_streamer_pump_cb(void *user);

#endif
