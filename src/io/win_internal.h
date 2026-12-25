#ifndef DAW_WIN_INTERNAL_H
#define DAW_WIN_INTERNAL_H

#include <pthread.h>
#include <stdint.h>

#include "driver.h"
#include "engine/midi.h"

/* What Windows' audio drivers share (wasapi_win.c), whichever makes the
 * sound: a realtime thread, and MIDI through WinMM (winmm_win.c).
 * windows.h stays inside the _win.c files. */

/* the monotonic clock (ns): what a cycle and a MIDI message are timed by */
int64_t daw_win_now(void);

/* a thread in MMCSS's "Pro Audio" class (the class is the calling
 * thread's to join, so the thread joins it before fn), time-critical where
 * the service refuses; pthread_create's result. Joined with pthread_join */
int daw_win_thread(pthread_t *pthread, void *(*fn)(void *), void *arg);

/* --- MIDI (WinMM, MIDI 1.0) ----------------------------------------------
 * In: every input the system has is opened as it comes (WinMM tells
 * nothing: looked for once a second), its callback decoding into a ring of
 * its own, each event with the time it came. Out: a slot a thread, sending
 * each message when it's due; a SysEx's pieces put together first and sent
 * whole. The realtime side only touches rings. A port is named by its
 * device ("TD-3"; a second one of the name "TD-3 (2)"). */

typedef struct DAW_WIN_MIDI DAW_WIN_MIDI;

/* in: MIDI in too, not just out; NULL out of memory */
DAW_WIN_MIDI *daw_win_midi_new(int in);
/* once the realtime thread is done with it */
void daw_win_midi_free(DAW_WIN_MIDI *midi);

/* the realtime thread's: what came since the last take, in order, at most
 * max, a SysEx's bytes copied into `sysex` (cap; one past it waits). An event's
 * offset: its place in the frames before ref (the cycle's time) */
uint32_t daw_win_midi_take(DAW_WIN_MIDI *midi, DAW_MIDI_EVENT *out,
                           uint32_t max, uint8_t *sysex, size_t cap,
                           int64_t ref, uint32_t frames, uint32_t rate);
/* the realtime thread's: `count` messages to their slots, each due its offset
 * after ref */
void daw_win_midi_send(DAW_WIN_MIDI *midi, const DAW_DRIVER_MIDI_OUT *midi_out,
                       uint32_t count, int64_t ref, uint32_t rate);

/* driver.h's calls of the same names, from any one thread */
size_t daw_win_midi_ports(DAW_DRIVER_PORT *out, size_t max);
size_t daw_win_midi_sources(DAW_DRIVER_PORT *out, size_t max);
void daw_win_midi_patch(DAW_WIN_MIDI *midi, const char *const *names,
                        size_t count);
void daw_win_midi_in_patch(DAW_WIN_MIDI *midi, const char *const *names,
                           size_t count);
void daw_win_midi_inputs(DAW_WIN_MIDI *midi, char *buf, size_t len);

#endif
