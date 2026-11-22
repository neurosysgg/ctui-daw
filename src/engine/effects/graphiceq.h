#ifndef DAW_GRAPHICEQ_H
#define DAW_GRAPHICEQ_H

#include "engine/device.h"
#include "engine/monitors/monitor.h"

/* daw.graphiceq: a graphic EQ of 31 bands a third of an octave apart,
 * Kilohearts' Carve EQ's (notes/vst-replace.md "Carve EQ,
 * measured"; decided: a device of its own) -- c-µdsp's geq.c:
 * zero-latency matched bells whose gains are solved from the curve drawn
 * (+-16 dB a band), so the response passes through it at the centres.
 * Two curves, A and B: left and right, or mid and side (the default);
 * an amount scaling both in dB (Carve's mix: 50 % half the curve), an
 * output gain. The curve moves a step of its own (GEQ_WINDOW frames) at
 * a time, re-solved, the bells ramping to it over the glide; the output
 * glides per frame. */

#define GEQ_BANDS 31
#define GEQ_RANGE 16.0f /* a band's dB either way (Carve's) */

enum {
  GEQ_A0,                        /* curve A's band 0 (20 Hz) .. 30 (20 kHz) */
  GEQ_B0 = GEQ_A0 + GEQ_BANDS,   /* curve B's */
  GEQ_MODE = GEQ_B0 + GEQ_BANDS, /* 0 L / R, 1 M / S */
  GEQ_AMOUNT,                    /* % */
  GEQ_OUTPUT,                    /* dB */
  GEQ_PARAMS
};

extern const DAW_DEVICE_TYPE daw_graphiceq_type;

/* its output's tap (engine/monitors/monitor.h's DAW_MON_TAP: written while
 * watched), from daw_plan_state()'s state */
DAW_MON_TAP *daw_graphiceq_tap(const void *state);

#endif
