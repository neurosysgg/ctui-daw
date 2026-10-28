#ifndef DAW_PITCHSHIFT_H
#define DAW_PITCHSHIFT_H

#include "engine/device.h"

/* daw.pitchshift (v4d7, ctui-wm's notes/vst-replace.md): a granular
 * pitch shifter, Kilohearts' Pitch Shifter's -- two taps into a delay
 * line half a grain apart, each sweeping the grain at the pace the pitch
 * asks (2^(st / 12) - 1 frames a frame: up shortens its delay, down
 * lengthens it), faded in and out over its sweep (sin^2: the two always
 * sum to one), so it never jumps where a tap starts over. Jitter moves
 * each grain's start by up to its share of a grain (a seeded random:
 * the same bits every time). The wet is late by about the grain; at 0
 * semitones it's that delay alone. Dry / wet glides, at equal power as
 * the plugin's (cos and sin of a quarter turn's share: its 50 % 3 dB
 * louder than a straight blend; measured, session 89); the pitch moves
 * the sweep at once, the grain at a tap's next start. */

enum { PS_PITCH, PS_GRAIN, PS_JITTER, PS_MIX, PS_PARAMS };

#define DAW_PITCHSHIFT_MAX_MS 200

extern const DAW_DEVICE_TYPE daw_pitchshift_type;

#endif
