#ifndef DAW_MODULATOR_H
#define DAW_MODULATOR_H

#include <stdint.h>

#include "device.h"
#include "model.h"

/* A rack's modulators (d13; model.h's DAW_RACK_MOD has their fields), the
 * realtime side's arithmetic: pure, no allocation. Each is worked out on
 * a tick every DAW_MOD_CR frames: while the transport plays on the song's
 * frames (their multiples) as the rack's input hears them -- as late as
 * that audio comes, its notes too --, else counted on from the last
 * (plan.c's clock, kept from plan to plan), whichever blocks it's played
 * in -- so a render is the same bits at any block size, any latency the
 * rest of the project or its own track adds and from wherever it
 * starts. An LFO is c-µdsp's
 * shapes on a 32-bit phase, a random one a new xorshift value every turn
 * (held, or gliding there over its smooth's part of the turn). A synced
 * one goes on the tempo's grid where the transport starts or jumps, and
 * runs on from there, as the synth's LFOs do. An envelope (d13b) is
 * segments at the tick's rate: attack to 1 from where it is, decay to
 * the sustain, held there, released to 0 once no note is held; each
 * bent by its slope (FM's curve: 0 a line, the same bits as before the
 * slopes). Every note on the rack hears starts it again (from where it
 * is: no jump -- a bent attack from the point of its curve at that
 * level), and an LFO or a random one with its retrigger goes back to its
 * phase; retriggered once, it plays that cycle and holds its end until
 * the next note (free-running before the first, and again where the
 * transport starts or jumps). */

#define DAW_MOD_CR 32

#define DAW_MOD_SHAPES_N 6
#define DAW_MOD_DRAWN 5 /* the shape list's last: drawn by its points */
#define DAW_MOD_DIVS_N 12
extern const char *const DAW_MOD_KIND_LABELS[];   /* DAW_MOD_KINDS_N */
extern const char *const DAW_MOD_SHAPE_LABELS[];  /* DAW_MOD_SHAPES_N */
extern const char *const DAW_MOD_DIV_LABELS[];    /* DAW_MOD_DIVS_N */
extern const char *const DAW_MOD_RETRIG_LABELS[]; /* DAW_MOD_RETRIGS_N */
/* a division's (DAW_MOD_DIV_LABELS') quarter notes */
double daw_mod_div_beats(int division);

enum {
  DAW_ENV_IDLE,
  DAW_ENV_ATTACK,
  DAW_ENV_DECAY,
  DAW_ENV_SUSTAIN,
  DAW_ENV_RELEASE
};

typedef struct {
  uint32_t phase; /* at the last tick; a turn is 2^32 */
  uint32_t rng;   /* never 0 */
  float from, to; /* random: the turn's start and the value it goes to */
  float value;    /* the last tick's: -1..1, 0..1 unipolar; 0 off */
  uint8_t started;
  /* retriggered once: 1 playing its cycle, 2 held at its end */
  uint8_t once;
  uint8_t stage; /* an envelope's (DAW_ENV_*) */
  float env;     /* its level, 0..1 */
  float rel;     /* the level its release started from */
  /* how far along its segment, as the level a line would be at (a slope
   * of 0: env itself) */
  float lin;
} DAW_MOD_STATE;

typedef struct {
  DAW_MOD_STATE m[DAW_RACK_MODS];
  uint8_t was_playing;
  int64_t next_frame; /* where the transport's next block should start */
  uint32_t held;      /* the notes the rack hears held now */
  uint8_t ticked;     /* a tick's been: it runs (none before its song) */
} DAW_MODS;

/* each modulator at its start, its random values from seed on */
void daw_mods_init(DAW_MODS *mods, uint32_t seed);

/* realtime: a block's start (params: the rack's, DAW_RACK_ALL of them);
 * its first tick `ahead` frames into it. A synced modulator put where the
 * tempo's grid says when the transport starts or jumps. */
void daw_mods_block(DAW_MODS *mods, const float *params,
                    const DAW_TRANSPORT *transport, uint32_t frames,
                    uint32_t ahead);

/* realtime: a tick -- each modulator a period on (the first where it is)
 * and its value; bpm the tempo now (a synced one's rate) */
void daw_mods_tick(DAW_MODS *mods, const float *params, double bpm,
                   uint32_t rate);

/* realtime: a note the rack hears (on 1, off 0), before the tick it's
 * at: the envelopes started or released, the retriggered ones' phases
 * back */
void daw_mods_note(DAW_MODS *mods, const float *params, int on);

/* x (0..1 along an envelope's segment) bent by slope (-1..1): FM's curve,
 * x itself at 0 */
float daw_mod_bend(float x, float slope);

/* an LFO's or a random one's turns a second at params (synced: at bpm) */
double daw_mod_hz(const float *params, int idx, double bpm);

#endif
