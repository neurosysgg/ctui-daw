#include "synth.h"

#include <string.h>

#include "synth/adsr.h"
#include "fx/dyn.h"
#include "synth/lfo.h"
#include "synth/osc.h"
#include "synth/pitch.h"
#include "synth/smooth.h"
#include "fx/zdf.h"

#include "cr.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

/* --- the parameters ---------------------------------------------------- */

enum {
  G_OSC1,
  G_OSC2,
  G_FM,
  G_FILTER,
  G_AMP,
  G_ENV2,
  G_LFO1,
  G_LFO2,
  G_MATRIX,
  G_VOICE,
  G_LFO1_PTS,
  G_LFO2_PTS,
};

static const char *const GROUPS[] = {
    "Osc 1", "Osc 2", "FM",     "Filter", "Amp",          "Env 2",
    "LFO 1", "LFO 2", "Matrix", "Voice",  "LFO 1 points", "LFO 2 points"};

static const char *const WAVES[] = {"sine", "square", "saw", "triangle",
                                    "noise"};
static const char *const RATIOS[] = {"0.5", "1", "2", "3", "4",
                                     "5",   "6", "7", "8"};
static const double RATIO[] = {0.5, 1, 2, 3, 4, 5, 6, 7, 8};
static const char *const FILTERS[] = {"low", "band", "high", "notch"};
static const char *const SHAPES[] = {"sine",   "triangle", "saw up", "saw dn",
                                     "square", "random",   "custom"};
/* a synced LFO's cycle */
static const char *const DIVS[] = {"2 bars", "1 bar", "1/2",  "1/4",
                                   "1/8",    "1/16",  "1/32", "1/4T",
                                   "1/8T",   "1/16T", "1/4.", "1/8."};
static const double DIV_BEATS[] = {8,     4,       2,       1,       0.5, 0.25,
                                   0.125, 2.0 / 3, 1.0 / 3, 1.0 / 6, 1.5, 0.75};
static const char *const SRCS[] = {"off", "lfo 1", "lfo 2", "env 2",
                                   "vel", "key",   "wheel", "pressure"};
static const char *const DSTS[] = {
    "pitch",    "pitch 2",  "fm",        "cutoff",    "res",      "amp",
    "level 1",  "level 2",  "fine 2",    "filt env",  "filt key", "attack",
    "decay",    "sustain",  "release",   "vel sens",  "env2 att", "env2 dec",
    "env2 sus", "env2 rel", "lfo1 rate", "lfo2 rate", "glide",    "volume",
    "amt 1",    "amt 2",    "amt 3",     "amt 4",     "amt 5",    "amt 6",
    "amt 7",    "amt 8",    "amt 9",     "amt 10",    "amt 11",   "amt 12",
    "amt 13",   "amt 14",   "amt 15",    "amt 16"};
static const char *const MODES[] = {"poly", "mono", "legato"};

#define A DAW_PARAM_AUTOMATE
#define LIN DAW_SCALE_LINEAR
#define LOG DAW_SCALE_LOG
#define LIST DAW_SCALE_LIST
#define E DAW_PARAM_EDITOR
#define DST_MAX (SYN_DSTS - 1)

/* rows 5-16 of the matrix: off, onto pitch, nothing */
#define MOD_ROW(id, n)                                                         \
  {id, "mod" #n " src", "", 0, 7, 0, LIST, SRCS, A, G_MATRIX, "src " #n},      \
      {id + 1, "mod" #n " dst", "",       0, DST_MAX, 0, LIST, DSTS,           \
       A,      G_MATRIX,        "dst " #n},                                    \
  {                                                                            \
    id + 2, "mod" #n " amount", "", -1, 1, 0, LIN, NULL, A, G_MATRIX,          \
        "amt " #n                                                              \
  }

/* the ids are what projects store: never renumbered */
static const DAW_PARAM_INFO PARAMS[SYN_PARAMS] = {
    {1, "osc1 wave", "", 0, 4, 2, LIST, WAVES, A, G_OSC1, "wave"},
    {2, "osc1 level", "", 0, 1, 0.8f, LIN, NULL, A, G_OSC1, "level"},
    {3, "osc2 wave", "", 0, 4, 1, LIST, WAVES, A, G_OSC2, "wave"},
    {4, "osc2 level", "", 0, 1, 0, LIN, NULL, A, G_OSC2, "level"},
    {5, "osc2 coarse", "st", -24, 24, 0, DAW_SCALE_INT, NULL, A, G_OSC2,
     "coarse"},
    {6, "osc2 fine", "ct", -50, 50, 0, LIN, NULL, A, G_OSC2, "fine"},
    {7, "fm amount", "", 0, 1, 0, LIN, NULL, A, G_FM, "amount"},
    {8, "fm ratio", "", 0, 8, 1, LIST, RATIOS, A, G_FM, "ratio"},
    {9, "cutoff", "Hz", 20, 20000, 2000, LOG, NULL, A, G_FILTER, NULL},
    {10, "res", "", 0, 1, 0.2f, LIN, NULL, A, G_FILTER, NULL},
    {11, "filter mode", "", 0, 3, 0, LIST, FILTERS, A, G_FILTER, "mode"},
    {12, "filter env", "", -1, 1, 0.3f, LIN, NULL, A, G_FILTER, "env"},
    {13, "filter key", "", 0, 1, 0.5f, LIN, NULL, A, G_FILTER, "key"},
    {14, "attack", "ms", 0.5f, 10000, 2, LOG, NULL, A, G_AMP, NULL},
    {15, "decay", "ms", 1, 10000, 300, LOG, NULL, A, G_AMP, NULL},
    {16, "sustain", "", 0, 1, 0.7f, LIN, NULL, A, G_AMP, NULL},
    {17, "release", "ms", 1, 10000, 200, LOG, NULL, A, G_AMP, NULL},
    {18, "velocity", "", 0, 1, 0.5f, LIN, NULL, A, G_AMP, "vel"},
    {19, "env2 attack", "ms", 0.5f, 10000, 5, LOG, NULL, A, G_ENV2, "attack"},
    {20, "env2 decay", "ms", 1, 10000, 400, LOG, NULL, A, G_ENV2, "decay"},
    {21, "env2 sustain", "", 0, 1, 0, LIN, NULL, A, G_ENV2, "sustain"},
    {22, "env2 release", "ms", 1, 10000, 300, LOG, NULL, A, G_ENV2, "release"},
    {23, "lfo1 shape", "", 0, 6, 0, LIST, SHAPES, A, G_LFO1, "shape"},
    {24, "lfo1 rate", "Hz", 0.05f, 40, 4, LOG, NULL, A, G_LFO1, "rate"},
    {25, "lfo1 sync", "", 0, 1, 0, DAW_SCALE_TOGGLE, NULL, A, G_LFO1, "sync"},
    {26, "lfo1 div", "", 0, 11, 3, LIST, DIVS, A, G_LFO1, "div"},
    {27, "lfo1 retrig", "", 0, 1, 0, DAW_SCALE_TOGGLE, NULL, A, G_LFO1,
     "retrig"},
    {28, "lfo2 shape", "", 0, 6, 1, LIST, SHAPES, A, G_LFO2, "shape"},
    {29, "lfo2 rate", "Hz", 0.05f, 40, 0.5f, LOG, NULL, A, G_LFO2, "rate"},
    {30, "lfo2 sync", "", 0, 1, 0, DAW_SCALE_TOGGLE, NULL, A, G_LFO2, "sync"},
    {31, "lfo2 div", "", 0, 11, 1, LIST, DIVS, A, G_LFO2, "div"},
    {32, "lfo2 retrig", "", 0, 1, 0, DAW_SCALE_TOGGLE, NULL, A, G_LFO2,
     "retrig"},
    {33, "mod1 src", "", 0, 7, 1, LIST, SRCS, A, G_MATRIX, "src 1"},
    {34, "mod1 dst", "", 0, DST_MAX, 0, LIST, DSTS, A, G_MATRIX, "dst 1"},
    {35, "mod1 amount", "", -1, 1, 0, LIN, NULL, A, G_MATRIX, "amt 1"},
    {36, "mod2 src", "", 0, 7, 6, LIST, SRCS, A, G_MATRIX, "src 2"},
    {37, "mod2 dst", "", 0, DST_MAX, 3, LIST, DSTS, A, G_MATRIX, "dst 2"},
    {38, "mod2 amount", "", -1, 1, 0, LIN, NULL, A, G_MATRIX, "amt 2"},
    {39, "mod3 src", "", 0, 7, 0, LIST, SRCS, A, G_MATRIX, "src 3"},
    {40, "mod3 dst", "", 0, DST_MAX, 0, LIST, DSTS, A, G_MATRIX, "dst 3"},
    {41, "mod3 amount", "", -1, 1, 0, LIN, NULL, A, G_MATRIX, "amt 3"},
    {42, "mod4 src", "", 0, 7, 0, LIST, SRCS, A, G_MATRIX, "src 4"},
    {43, "mod4 dst", "", 0, DST_MAX, 0, LIST, DSTS, A, G_MATRIX, "dst 4"},
    {44, "mod4 amount", "", -1, 1, 0, LIN, NULL, A, G_MATRIX, "amt 4"},
    {45, "mode", "", 0, 2, 0, LIST, MODES, A, G_VOICE, NULL},
    {46, "voices", "", 1, SYNTH_VOICES, 8, DAW_SCALE_INT, NULL, A, G_VOICE,
     NULL},
    {47, "glide", "ms", 0, 2000, 0, LIN, NULL, A, G_VOICE, NULL},
    {48, "bend range", "st", 0, 24, 2, DAW_SCALE_INT, NULL, A, G_VOICE, "bend"},
    {49, "volume", "dB", -48, 6, -12, LIN, NULL, A, G_VOICE, NULL},
    {50, "mod wheel", "", 0, 1, 0, LIN, NULL, A | DAW_PARAM_HIDDEN, G_VOICE,
     NULL},
    {51, "pressure", "", 0, 1, 0, LIN, NULL, A | DAW_PARAM_HIDDEN, G_VOICE,
     NULL},
    {52, "pitch bend", "", -1, 1, 0, LIN, NULL, A | DAW_PARAM_HIDDEN, G_VOICE,
     NULL},
    MOD_ROW(53, 5),
    MOD_ROW(56, 6),
    MOD_ROW(59, 7),
    MOD_ROW(62, 8),
    MOD_ROW(65, 9),
    MOD_ROW(68, 10),
    MOD_ROW(71, 11),
    MOD_ROW(74, 12),
    MOD_ROW(77, 13),
    MOD_ROW(80, 14),
    MOD_ROW(83, 15),
    MOD_ROW(86, 16),
    /* the LFOs' points (their editor's, not knobs) */
    {89, "lfo1 points", "", 0, SYN_LFO_POINTS, 0, DAW_SCALE_INT, NULL, E,
     G_LFO1_PTS, NULL},
    {90, "lfo1 p1 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {91, "lfo1 p1 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {92, "lfo1 p1 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {93, "lfo1 p2 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {94, "lfo1 p2 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {95, "lfo1 p2 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {96, "lfo1 p3 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {97, "lfo1 p3 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {98, "lfo1 p3 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {99, "lfo1 p4 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {100, "lfo1 p4 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {101, "lfo1 p4 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {102, "lfo1 p5 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {103, "lfo1 p5 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {104, "lfo1 p5 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {105, "lfo1 p6 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {106, "lfo1 p6 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {107, "lfo1 p6 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {108, "lfo1 p7 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {109, "lfo1 p7 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {110, "lfo1 p7 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {111, "lfo1 p8 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {112, "lfo1 p8 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {113, "lfo1 p8 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {114, "lfo1 p9 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {115, "lfo1 p9 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {116, "lfo1 p9 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {117, "lfo1 p10 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {118, "lfo1 p10 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {119, "lfo1 p10 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {120, "lfo1 p11 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {121, "lfo1 p11 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {122, "lfo1 p11 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {123, "lfo1 p12 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {124, "lfo1 p12 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {125, "lfo1 p12 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {126, "lfo1 p13 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {127, "lfo1 p13 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {128, "lfo1 p13 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {129, "lfo1 p14 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {130, "lfo1 p14 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {131, "lfo1 p14 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {132, "lfo1 p15 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {133, "lfo1 p15 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {134, "lfo1 p15 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {135, "lfo1 p16 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {136, "lfo1 p16 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {137, "lfo1 p16 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {138, "lfo1 p17 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {139, "lfo1 p17 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {140, "lfo1 p17 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {141, "lfo1 p18 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {142, "lfo1 p18 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {143, "lfo1 p18 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {144, "lfo1 p19 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {145, "lfo1 p19 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {146, "lfo1 p19 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {147, "lfo1 p20 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {148, "lfo1 p20 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {149, "lfo1 p20 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {150, "lfo1 p21 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {151, "lfo1 p21 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {152, "lfo1 p21 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {153, "lfo1 p22 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {154, "lfo1 p22 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {155, "lfo1 p22 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {156, "lfo1 p23 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {157, "lfo1 p23 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {158, "lfo1 p23 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {159, "lfo1 p24 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {160, "lfo1 p24 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {161, "lfo1 p24 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {162, "lfo1 p25 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {163, "lfo1 p25 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {164, "lfo1 p25 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {165, "lfo1 p26 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {166, "lfo1 p26 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {167, "lfo1 p26 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {168, "lfo1 p27 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {169, "lfo1 p27 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {170, "lfo1 p27 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {171, "lfo1 p28 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {172, "lfo1 p28 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {173, "lfo1 p28 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {174, "lfo1 p29 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {175, "lfo1 p29 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {176, "lfo1 p29 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {177, "lfo1 p30 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {178, "lfo1 p30 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {179, "lfo1 p30 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {180, "lfo1 p31 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {181, "lfo1 p31 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {182, "lfo1 p31 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {183, "lfo1 p32 x", "", 0, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {184, "lfo1 p32 y", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {185, "lfo1 p32 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO1_PTS, NULL},
    {186, "lfo2 points", "", 0, SYN_LFO_POINTS, 0, DAW_SCALE_INT, NULL, E,
     G_LFO2_PTS, NULL},
    {187, "lfo2 p1 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {188, "lfo2 p1 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {189, "lfo2 p1 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {190, "lfo2 p2 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {191, "lfo2 p2 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {192, "lfo2 p2 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {193, "lfo2 p3 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {194, "lfo2 p3 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {195, "lfo2 p3 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {196, "lfo2 p4 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {197, "lfo2 p4 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {198, "lfo2 p4 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {199, "lfo2 p5 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {200, "lfo2 p5 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {201, "lfo2 p5 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {202, "lfo2 p6 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {203, "lfo2 p6 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {204, "lfo2 p6 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {205, "lfo2 p7 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {206, "lfo2 p7 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {207, "lfo2 p7 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {208, "lfo2 p8 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {209, "lfo2 p8 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {210, "lfo2 p8 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {211, "lfo2 p9 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {212, "lfo2 p9 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {213, "lfo2 p9 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {214, "lfo2 p10 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {215, "lfo2 p10 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {216, "lfo2 p10 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {217, "lfo2 p11 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {218, "lfo2 p11 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {219, "lfo2 p11 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {220, "lfo2 p12 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {221, "lfo2 p12 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {222, "lfo2 p12 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {223, "lfo2 p13 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {224, "lfo2 p13 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {225, "lfo2 p13 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {226, "lfo2 p14 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {227, "lfo2 p14 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {228, "lfo2 p14 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {229, "lfo2 p15 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {230, "lfo2 p15 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {231, "lfo2 p15 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {232, "lfo2 p16 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {233, "lfo2 p16 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {234, "lfo2 p16 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {235, "lfo2 p17 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {236, "lfo2 p17 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {237, "lfo2 p17 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {238, "lfo2 p18 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {239, "lfo2 p18 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {240, "lfo2 p18 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {241, "lfo2 p19 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {242, "lfo2 p19 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {243, "lfo2 p19 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {244, "lfo2 p20 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {245, "lfo2 p20 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {246, "lfo2 p20 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {247, "lfo2 p21 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {248, "lfo2 p21 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {249, "lfo2 p21 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {250, "lfo2 p22 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {251, "lfo2 p22 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {252, "lfo2 p22 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {253, "lfo2 p23 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {254, "lfo2 p23 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {255, "lfo2 p23 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {256, "lfo2 p24 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {257, "lfo2 p24 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {258, "lfo2 p24 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {259, "lfo2 p25 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {260, "lfo2 p25 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {261, "lfo2 p25 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {262, "lfo2 p26 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {263, "lfo2 p26 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {264, "lfo2 p26 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {265, "lfo2 p27 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {266, "lfo2 p27 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {267, "lfo2 p27 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {268, "lfo2 p28 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {269, "lfo2 p28 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {270, "lfo2 p28 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {271, "lfo2 p29 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {272, "lfo2 p29 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {273, "lfo2 p29 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {274, "lfo2 p30 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {275, "lfo2 p30 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {276, "lfo2 p30 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {277, "lfo2 p31 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {278, "lfo2 p31 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {279, "lfo2 p31 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {280, "lfo2 p32 x", "", 0, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {281, "lfo2 p32 y", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
    {282, "lfo2 p32 curve", "", -1, 1, 0, LIN, NULL, E, G_LFO2_PTS, NULL},
};

/* the ones that glide when they move (the rest are lists, switches and
 * times: they take effect as they are) */
static int smoothed(uint32_t i) {
  switch (i) {
  case SYN_OSC1_LEVEL:
  case SYN_OSC2_LEVEL:
  case SYN_OSC2_FINE:
  case SYN_FM_AMOUNT:
  case SYN_CUTOFF:
  case SYN_RES:
  case SYN_FILTER_ENV:
  case SYN_FILTER_KEY:
  case SYN_AMP_S:
  case SYN_ENV2_S:
  case SYN_MOD1_AMT:
  case SYN_MOD2_AMT:
  case SYN_MOD3_AMT:
  case SYN_MOD4_AMT:
  case SYN_VOLUME:
  case SYN_WHEEL:
  case SYN_PRESSURE:
  case SYN_BEND:
    return 1;
  default:
    return i >= SYN_MOD5_SRC && (i - SYN_MOD5_SRC) % 3 == 2; /* amounts */
  }
}

/* --- the matrix's destinations ------------------------------------------ */

/* the knob each destination moves (-1: none); past AMP along its travel */
static const int DST_PARAM[SYN_DSTS] = {
    [SYN_DST_PITCH] = -1,
    [SYN_DST_PITCH2] = SYN_OSC2_COARSE,
    [SYN_DST_FM] = SYN_FM_AMOUNT,
    [SYN_DST_CUTOFF] = SYN_CUTOFF,
    [SYN_DST_RES] = SYN_RES,
    [SYN_DST_AMP] = -1,
    [SYN_DST_LEVEL1] = SYN_OSC1_LEVEL,
    [SYN_DST_LEVEL2] = SYN_OSC2_LEVEL,
    [SYN_DST_FINE2] = SYN_OSC2_FINE,
    [SYN_DST_FILTER_ENV] = SYN_FILTER_ENV,
    [SYN_DST_FILTER_KEY] = SYN_FILTER_KEY,
    [SYN_DST_AMP_A] = SYN_AMP_A,
    [SYN_DST_AMP_D] = SYN_AMP_D,
    [SYN_DST_AMP_S] = SYN_AMP_S,
    [SYN_DST_AMP_R] = SYN_AMP_R,
    [SYN_DST_VELOCITY] = SYN_VELOCITY,
    [SYN_DST_ENV2_A] = SYN_ENV2_A,
    [SYN_DST_ENV2_D] = SYN_ENV2_D,
    [SYN_DST_ENV2_S] = SYN_ENV2_S,
    [SYN_DST_ENV2_R] = SYN_ENV2_R,
    [SYN_DST_LFO1_RATE] = SYN_LFO1_RATE,
    [SYN_DST_LFO2_RATE] = SYN_LFO2_RATE,
    [SYN_DST_GLIDE] = SYN_GLIDE,
    [SYN_DST_VOLUME] = SYN_VOLUME,
};

/* log2(max / min) of the geometric knobs a destination moves (their
 * travel in octaves), from the table above */
#define OCT_ATTACK 14.287712379549449 /* 0.5 .. 10000 ms */
#define OCT_TIME 13.287712379549449   /* 1 .. 10000 ms */
#define OCT_RATE 9.643856189774724    /* 0.05 .. 40 Hz */
#define OCT_CUTOFF 9.965784284662087  /* 20 .. 20000 Hz */

int daw_synth_dst_param(int dst) {
  if (dst < 0 || dst >= SYN_DSTS) {
    return -1;
  }
  if (dst >= SYN_DST_AMT1) {
    return (int)daw_synth_mod_src(dst - SYN_DST_AMT1) + 2;
  }
  return DST_PARAM[dst];
}

int daw_synth_dst_of(uint32_t param) {
  for (int d = 0; d < SYN_DSTS; d++) {
    if (daw_synth_dst_param(d) == (int)param) {
      return d;
    }
  }
  return -1;
}

double daw_synth_dst_travel(int dst) {
  switch (dst) {
  case SYN_DST_PITCH:
  case SYN_DST_AMP:
    return 0.0;
  case SYN_DST_PITCH2:
    return 24.0 / 48.0; /* of the coarse knob's -24 .. 24 */
  case SYN_DST_CUTOFF:
    return 60.0 / 12.0 / OCT_CUTOFF;
  default:
    return dst >= 0 && dst < SYN_DSTS ? 1.0 : 0.0;
  }
}

/* how far along (0..1) a segment's value is at u (0..1) for curve c:
 * daw_env_shape's power bend, through c-µdsp's log2 / exp2 */
static float bend(float u, float c) {
  if (c == 0.0f || u <= 0.0f || u >= 1.0f) {
    return u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);
  }
  const float k = 1.0f + 3.0f * (c < 0.0f ? -c : c);
  return c > 0.0f ? udsp_exp2f(k * udsp_log2f(u))
                  : 1.0f - udsp_exp2f(k * udsp_log2f(1.0f - u));
}

float daw_synth_points_at(const float *params, uint32_t points, double t) {
  int n = (int)params[points];
  n = n > SYN_LFO_POINTS ? SYN_LFO_POINTS : n;
  if (n <= 0) {
    return 0.0f;
  }
  const float *p = params + points + 1; /* x, y, curve each */
  /* the last point at or before t; before the first, the last a cycle
   * back -- the segment from it to the next (past the last: the first a
   * cycle on) */
  int i = -1;
  for (int k = 0; k < n && p[3 * k] <= t; k++) {
    i = k;
  }
  const int a = i < 0 ? n - 1 : i, b = i + 1 < n ? i + 1 : 0;
  const double x0 = i < 0 ? p[3 * a] - 1.0 : p[3 * a];
  const double x1 = i + 1 < n ? p[3 * b] : p[0] + 1.0;
  const float y0 = p[3 * a + 1], y1 = p[3 * b + 1];
  if (x1 <= x0) {
    return y1; /* a jump */
  }
  const float u = (float)((t - x0) / (x1 - x0));
  return y0 + (y1 - y0) * bend(u, p[3 * a + 2]);
}

int daw_synth_src_bipolar(int src) {
  return src == SYN_SRC_LFO1 || src == SYN_SRC_LFO2 || src == SYN_SRC_KEY;
}

/* --- the state --------------------------------------------------------- */

/* a phase modulation of 1 is this many turns: 8 radians, a bright
 * bell's index */
#define FM_TURNS (8.0f / 6.2831853f)
#define SMOOTH_MS 20

typedef DAW_CR_RAMP RAMP;

static void ramp_next(RAMP *r) { daw_cr_next(r, SYNTH_CR); }

static void ramp_to(RAMP *r, float target, uint32_t pos) {
  daw_cr_to(r, target, pos, SYNTH_CR);
}

static void ramp_set(RAMP *r, float value, uint32_t pos) {
  daw_cr_set(r, value, pos);
}

static float ramp_at(const RAMP *r, uint32_t j) { return daw_cr_at(r, j); }

typedef struct {
  int note;     /* sounding (held or releasing); -1 free */
  int held;     /* its key down (the gate on) */
  uint32_t age; /* when it started: older ones are stolen first */
  float velocity;
  double pitch, glide_from; /* the note, gliding to it from glide_from */
  uint32_t glide_left, glide_len;
  double cur; /* the pitch now (glided) */
  UDSP_OSC o1, o2, mod;
  UDSP_ZDF filter;
  UDSP_ADSR amp, env2;
  RAMP fm, gain;
  RAMP lv[2]; /* the matrix's offsets to the oscillators' levels */
  /* voice_control()'s exp2s: the oscillators' increments; the filter's
   * settings (NaN at first: never equal) */
  DAW_MEMO inc[2];
  float cutoff_was, res_was;
  int mode_was;
} SYN_VOICE;

typedef struct {
  float lfo[2];
  float wheel, pressure;
} GLOBAL_MOD;

typedef struct {
  uint32_t rate;
  int live;
  float p[SYN_PARAMS]; /* the plain values, as set */
  /* every knob's value now: the gliding ones' moving, the rest p[] */
  UDSP_SMOOTH sm[SYN_PARAMS];
  uint64_t gliding[(SYN_PARAMS + 63) / 64]; /* sm[]'s not settled */
  SYN_VOICE v[SYNTH_VOICES];
  uint32_t clock;
  double last_pitch; /* the note played last: where a glide starts */
  int have_last;
  /* mono and legato: the keys down, the latest last */
  uint8_t stack[128];
  int n_stack;
  /* the control period: frames into it (SYNTH_CR: one is due) */
  uint32_t pos;
  int started;
  GLOBAL_MOD g; /* the period's */
  UDSP_LFO lfo[2];
  uint32_t lfo_inc[2]; /* their rates' own increments, unmodulated */
  uint64_t mask;       /* the destinations rows with a source move */
  SYN_VOICE none;      /* no note: the LFOs' rates' sources without one */
  /* the rows with a source, in order */
  uint8_t rows[SYN_MOD_ROWS];
  int n_rows;
  RAMP level[2], volume;
  const DAW_TRANSPORT *tr; /* this process()'s */
  int64_t next_frame;      /* where the next block starts if none is skipped */
  int was_playing;
  float mono[DAW_MAX_BLOCK];
  /* each voice's period before its filter: the filters run side by side */
  float vb[SYNTH_VOICES][SYNTH_CR];
  float b2[SYNTH_CR], bm[SYNTH_CR], be[SYNTH_CR];
} SYNTH;

static float val(const SYNTH *s, uint32_t i) { return s->sm[i].value; }

static float clampf(float x, float lo, float hi) {
  return x < lo ? lo : (x > hi ? hi : x);
}

/* dB to a gain, without libm */
static float db_gain(float db) {
  return (float)udsp_exp2(db * (3.321928094887362 / 20.0));
}

static void voice_envelopes(SYNTH *s, SYN_VOICE *v) {
  udsp_adsr_set(&v->amp, s->p[SYN_AMP_A], s->p[SYN_AMP_D], val(s, SYN_AMP_S),
                s->p[SYN_AMP_R], s->rate);
  udsp_adsr_set(&v->env2, s->p[SYN_ENV2_A], s->p[SYN_ENV2_D],
                val(s, SYN_ENV2_S), s->p[SYN_ENV2_R], s->rate);
}

/* an LFO's increment: its rate, or its division at the tempo */
static void lfo_rate(SYNTH *s, int k) {
  const uint32_t base = k ? SYN_LFO2_SHAPE : SYN_LFO1_SHAPE;
  double hz = s->p[base + 1];
  if (s->p[base + 2] >= 0.5f) {
    double bpm = s->tr && s->tr->bpm > 0.0 ? s->tr->bpm : 120.0;
    hz = bpm / 60.0 / DIV_BEATS[(int)s->p[base + 3]];
  }
  s->lfo_inc[k] = s->lfo[k].inc = udsp_osc_inc_hz(hz, s->rate);
}

#define BIT(d) ((uint64_t)1 << (d))
#define AMT_BITS ((BIT(SYN_MOD_ROWS) - 1) << SYN_DST_AMT1)
#define LEVEL_BITS (BIT(SYN_DST_LEVEL1) | BIT(SYN_DST_LEVEL2))
#define AMP_ENV_BITS                                                           \
  (BIT(SYN_DST_AMP_A) | BIT(SYN_DST_AMP_D) | BIT(SYN_DST_AMP_S) |              \
   BIT(SYN_DST_AMP_R))
#define ENV2_BITS                                                              \
  (BIT(SYN_DST_ENV2_A) | BIT(SYN_DST_ENV2_D) | BIT(SYN_DST_ENV2_S) |           \
   BIT(SYN_DST_ENV2_R))
#define RATE_BITS (BIT(SYN_DST_LFO1_RATE) | BIT(SYN_DST_LFO2_RATE))

/* a row's source is one (source() gives it) */
static int source_on(int src) {
  return src >= SYN_SRC_LFO1 && src <= SYN_SRC_PRESSURE;
}

/* which destinations the rows with a source move; the rows with one */
static uint64_t mask_of(SYNTH *s) {
  uint64_t m = 0;
  s->n_rows = 0;
  for (int r = 0; r < SYN_MOD_ROWS; r++) {
    const uint32_t b = daw_synth_mod_src(r);
    const int d = (int)s->p[b + 1];
    if ((int)s->p[b] != SYN_SRC_OFF && d >= 0 && d < SYN_DSTS) {
      m |= BIT(d);
    }
    if (source_on((int)s->p[b])) {
      s->rows[s->n_rows++] = (uint8_t)r;
    }
  }
  return m;
}

/* knob i's value v moved x of its travel (linear knobs), or x times its
 * travel in octaves (geometric ones), kept in its range */
static float mod_lin(uint32_t i, float v, float x) {
  return clampf(v + x * (PARAMS[i].max - PARAMS[i].min), PARAMS[i].min,
                PARAMS[i].max);
}

static float mod_geo(uint32_t i, float v, float x, double oct) {
  return clampf((float)(v * udsp_exp2(x * oct)), PARAMS[i].min, PARAMS[i].max);
}

static size_t synth_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(SYNTH);
}

static void synth_init(void *st, const DAW_SETUP *setup, const void *data) {
  (void)data;
  SYNTH *s = st;
  s->rate = setup->rate;
  const uint32_t frames = s->rate * SMOOTH_MS / 1000;
  for (uint32_t i = 0; i < SYN_PARAMS; i++) {
    s->p[i] = PARAMS[i].def;
    udsp_smooth_init(&s->sm[i], PARAMS[i].def, frames);
  }
  for (int i = 0; i < SYNTH_VOICES; i++) {
    SYN_VOICE *v = &s->v[i];
    v->note = -1;
    udsp_osc_init(&v->o1, UDSP_OSC_SAW, 0x9e3779b9u + (uint32_t)i);
    udsp_osc_init(&v->o2, UDSP_OSC_SQUARE, 0x7f4a7c15u + (uint32_t)i);
    udsp_osc_init(&v->mod, UDSP_OSC_SINE, 1);
    udsp_zdf_reset(&v->filter);
    voice_envelopes(s, v);
    daw_memo_clear(&v->inc[0]);
    daw_memo_clear(&v->inc[1]);
    v->cutoff_was = v->res_was = NAN;
  }
  udsp_lfo_init(&s->lfo[0], UDSP_LFO_SINE, 0x1234567u);
  udsp_lfo_init(&s->lfo[1], UDSP_LFO_TRIANGLE, 0x89abcdeu);
  lfo_rate(s, 0);
  lfo_rate(s, 1);
  s->none.note = -1;
  s->none.pitch = 60.0;
  s->mask = mask_of(s);
  s->pos = SYNTH_CR;
}

/* --- control: every SYNTH_CR frames ------------------------------------ */

/* a source's value for a voice; 0 (and *on 0) for none */
static float source(const SYNTH *s, const SYN_VOICE *v, float env2, int src,
                    int *on) {
  *on = 1;
  switch (src) {
  case SYN_SRC_LFO1:
    return s->g.lfo[0];
  case SYN_SRC_LFO2:
    return s->g.lfo[1];
  case SYN_SRC_ENV2:
    return env2;
  case SYN_SRC_VELOCITY:
    return v->velocity;
  case SYN_SRC_KEY:
    return clampf((float)(v->pitch - 60.0) / 60.0f, -1.0f, 1.0f);
  case SYN_SRC_WHEEL:
    return s->g.wheel;
  case SYN_SRC_PRESSURE:
    return s->g.pressure;
  default:
    *on = 0;
    return 0.0f;
  }
}

/* the matrix's sum for each target, for a voice: the rows onto other
 * rows' amounts first (by the amounts as set), then the rest in order */
static void matrix(const SYNTH *s, const SYN_VOICE *v, float env2,
                   float dst[SYN_DSTS]) {
  for (int d = 0; d < SYN_DSTS; d++) {
    dst[d] = 0.0f;
  }
  dst[SYN_DST_AMP] = 1.0f;
  float amt[SYN_MOD_ROWS];
  for (int j = 0; j < s->n_rows; j++) {
    const int r = s->rows[j];
    amt[r] = val(s, daw_synth_mod_src(r) + 2);
  }
  if (s->mask & AMT_BITS) {
    for (int j = 0; j < s->n_rows; j++) {
      const uint32_t base = daw_synth_mod_src(s->rows[j]);
      const int d = (int)s->p[base + 1];
      int on;
      const float x = source(s, v, env2, (int)s->p[base], &on);
      if (on && d >= SYN_DST_AMT1) {
        dst[d] += val(s, base + 2) * x;
      }
    }
    for (int j = 0; j < s->n_rows; j++) {
      const int k = s->rows[j];
      if (s->mask & BIT(SYN_DST_AMT1 + k)) {
        amt[k] = clampf(amt[k] + 2.0f * dst[SYN_DST_AMT1 + k], -1.0f, 1.0f);
      }
    }
  }
  for (int j = 0; j < s->n_rows; j++) {
    const int r = s->rows[j];
    const uint32_t base = daw_synth_mod_src(r);
    int on;
    const float x = source(s, v, env2, (int)s->p[base], &on);
    const int d = (int)s->p[base + 1];
    if (!on || d >= SYN_DST_AMT1) {
      continue;
    }
    if (d == SYN_DST_AMP) {
      dst[d] *= clampf(1.0f + amt[r] * x, 0.0f, 2.0f);
    } else {
      dst[d] += amt[r] * x;
    }
  }
}

/* a voice's envelopes as the matrix moves their knobs */
static void voice_envelopes_mod(SYNTH *s, SYN_VOICE *v, const float *dst) {
  const uint64_t m = s->mask;
  if (m & AMP_ENV_BITS) {
    udsp_adsr_set(
        &v->amp,
        m & BIT(SYN_DST_AMP_A) ? mod_geo(SYN_AMP_A, s->p[SYN_AMP_A],
                                         dst[SYN_DST_AMP_A], OCT_ATTACK)
                               : s->p[SYN_AMP_A],
        m & BIT(SYN_DST_AMP_D)
            ? mod_geo(SYN_AMP_D, s->p[SYN_AMP_D], dst[SYN_DST_AMP_D], OCT_TIME)
            : s->p[SYN_AMP_D],
        m & BIT(SYN_DST_AMP_S)
            ? mod_lin(SYN_AMP_S, val(s, SYN_AMP_S), dst[SYN_DST_AMP_S])
            : val(s, SYN_AMP_S),
        m & BIT(SYN_DST_AMP_R)
            ? mod_geo(SYN_AMP_R, s->p[SYN_AMP_R], dst[SYN_DST_AMP_R], OCT_TIME)
            : s->p[SYN_AMP_R],
        s->rate);
  }
  if (m & ENV2_BITS) {
    udsp_adsr_set(
        &v->env2,
        m & BIT(SYN_DST_ENV2_A) ? mod_geo(SYN_ENV2_A, s->p[SYN_ENV2_A],
                                          dst[SYN_DST_ENV2_A], OCT_ATTACK)
                                : s->p[SYN_ENV2_A],
        m & BIT(SYN_DST_ENV2_D) ? mod_geo(SYN_ENV2_D, s->p[SYN_ENV2_D],
                                          dst[SYN_DST_ENV2_D], OCT_TIME)
                                : s->p[SYN_ENV2_D],
        m & BIT(SYN_DST_ENV2_S)
            ? mod_lin(SYN_ENV2_S, val(s, SYN_ENV2_S), dst[SYN_DST_ENV2_S])
            : val(s, SYN_ENV2_S),
        m & BIT(SYN_DST_ENV2_R) ? mod_geo(SYN_ENV2_R, s->p[SYN_ENV2_R],
                                          dst[SYN_DST_ENV2_R], OCT_TIME)
                                : s->p[SYN_ENV2_R],
        s->rate);
  }
}

static int ramp_live(const RAMP *r) {
  return r->base != 0.0f || r->step != 0.0f;
}

/* a voice's pitch, filter and gains for the rest of the period, from
 * frame pos of it: at the period's start, or as a note starts */
static void voice_control(SYNTH *s, SYN_VOICE *v, uint32_t pos) {
  double pitch = v->pitch;
  if (v->glide_left) {
    pitch +=
        (v->glide_from - v->pitch) * ((double)v->glide_left / v->glide_len);
    const uint32_t k = SYNTH_CR - pos;
    v->glide_left = v->glide_left > k ? v->glide_left - k : 0;
  }
  v->cur = pitch;
  const float env2 = v->env2.value;
  float dst[SYN_DSTS];
  matrix(s, v, env2, dst);

  const uint64_t m = s->mask;
  const double bend = (double)val(s, SYN_BEND) * s->p[SYN_BEND_RANGE];
  const double p1 = pitch + bend + 24.0 * dst[SYN_DST_PITCH];
  const float fine =
      m & BIT(SYN_DST_FINE2)
          ? mod_lin(SYN_OSC2_FINE, val(s, SYN_OSC2_FINE), dst[SYN_DST_FINE2])
          : val(s, SYN_OSC2_FINE);
  const double p2 =
      p1 + s->p[SYN_OSC2_COARSE] + fine / 100.0 + 24.0 * dst[SYN_DST_PITCH2];
  if (!daw_memo_hit(&v->inc[0], p1)) {
    v->o1.inc = udsp_note_inc(p1, s->rate);
  }
  if (!daw_memo_hit(&v->inc[1], p2)) {
    v->o2.inc = udsp_note_inc(p2, s->rate);
  }
  const double minc = (double)v->o1.inc * RATIO[(int)s->p[SYN_FM_RATIO]];
  v->mod.inc = minc < 2147483647.0 ? (uint32_t)minc : 2147483647u;
  ramp_to(&v->fm,
          clampf(val(s, SYN_FM_AMOUNT) + dst[SYN_DST_FM], 0.0f, 1.0f) *
              FM_TURNS,
          pos);

  /* the filter: its envelope, key tracking and the matrix in semitones */
  const float fenv = m & BIT(SYN_DST_FILTER_ENV)
                         ? mod_lin(SYN_FILTER_ENV, val(s, SYN_FILTER_ENV),
                                   dst[SYN_DST_FILTER_ENV])
                         : val(s, SYN_FILTER_ENV);
  const float fkey = m & BIT(SYN_DST_FILTER_KEY)
                         ? mod_lin(SYN_FILTER_KEY, val(s, SYN_FILTER_KEY),
                                   dst[SYN_DST_FILTER_KEY])
                         : val(s, SYN_FILTER_KEY);
  const double semis =
      60.0 * fenv * env2 + fkey * (pitch - 60.0) + 60.0 * dst[SYN_DST_CUTOFF];
  const float cutoff = (float)(val(s, SYN_CUTOFF) * udsp_exp2(semis / 12.0));
  const float res = val(s, SYN_RES) + dst[SYN_DST_RES];
  const int mode = (int)s->p[SYN_FILTER_MODE];
  if (cutoff != v->cutoff_was || res != v->res_was || mode != v->mode_was) {
    udsp_zdf_set(&v->filter, cutoff, res, (UDSP_ZDF_MODE)mode, s->rate);
    v->cutoff_was = cutoff;
    v->res_was = res;
    v->mode_was = mode;
  }

  /* velocity and the matrix's amp (and volume: the dB it moves) */
  const float vs =
      m & BIT(SYN_DST_VELOCITY)
          ? mod_lin(SYN_VELOCITY, val(s, SYN_VELOCITY), dst[SYN_DST_VELOCITY])
          : val(s, SYN_VELOCITY);
  float amp = dst[SYN_DST_AMP];
  if (m & BIT(SYN_DST_VOLUME)) {
    const float vol = val(s, SYN_VOLUME);
    amp *= db_gain(mod_lin(SYN_VOLUME, vol, dst[SYN_DST_VOLUME]) - vol);
  }
  ramp_to(&v->gain, (1.0f - vs + vs * v->velocity) * amp, pos);

  /* the levels' offsets, back to none once no row moves them */
  for (int k = 0; k < 2; k++) {
    const uint32_t lp = k ? SYN_OSC2_LEVEL : SYN_OSC1_LEVEL;
    const int d = k ? SYN_DST_LEVEL2 : SYN_DST_LEVEL1;
    if (m & BIT(d)) {
      ramp_to(&v->lv[k], mod_lin(lp, val(s, lp), dst[d]) - val(s, lp), pos);
    } else if (ramp_live(&v->lv[k])) {
      ramp_to(&v->lv[k], 0.0f, pos);
    }
  }
  voice_envelopes_mod(s, v, dst);
}

/* the LFOs' rates for the next period: as set, or moved by the matrix
 * (the newest voice's sources, none's without a note) */
static void lfo_mod(SYNTH *s) {
  if (!(s->mask & RATE_BITS)) {
    s->lfo[0].inc = s->lfo_inc[0];
    s->lfo[1].inc = s->lfo_inc[1];
    return;
  }
  const SYN_VOICE *nv = &s->none;
  for (int i = 0; i < SYNTH_VOICES; i++) {
    const SYN_VOICE *v = &s->v[i];
    if (v->note >= 0 && (nv == &s->none || v->age > nv->age)) {
      nv = v;
    }
  }
  float dst[SYN_DSTS];
  matrix(s, nv, nv->env2.value, dst);
  const double lo = udsp_osc_inc_hz(PARAMS[SYN_LFO1_RATE].min, s->rate),
               hi = udsp_osc_inc_hz(PARAMS[SYN_LFO1_RATE].max, s->rate);
  for (int k = 0; k < 2; k++) {
    const int d = k ? SYN_DST_LFO2_RATE : SYN_DST_LFO1_RATE;
    double inc = s->lfo_inc[k];
    if (s->mask & BIT(d)) {
      inc *= udsp_exp2(dst[d] * OCT_RATE);
      inc = inc < lo ? lo : (inc > hi ? hi : inc);
    }
    s->lfo[k].inc = (uint32_t)inc;
  }
}

/* a period's start: the values the last one ended on, then the new ones */
static void control(SYNTH *s) {
  if (s->started) {
    udsp_lfo_advance(&s->lfo[0], SYNTH_CR);
    udsp_lfo_advance(&s->lfo[1], SYNTH_CR);
    for (uint32_t w = 0; w < N(s->gliding); w++) {
      for (uint64_t bits = s->gliding[w]; bits; bits &= bits - 1) {
        const uint32_t p = 64 * w + (uint32_t)__builtin_ctzll(bits);
        udsp_smooth_skip(&s->sm[p], SYNTH_CR);
        if (udsp_smooth_settled(&s->sm[p])) {
          s->gliding[w] &= ~((uint64_t)1 << (p % 64));
        }
        if (p == SYN_AMP_S || p == SYN_ENV2_S) {
          for (int i = 0; i < SYNTH_VOICES; i++) {
            UDSP_ADSR *e = p == SYN_AMP_S ? &s->v[i].amp : &s->v[i].env2;
            e->sustain = s->sm[p].value;
          }
        }
      }
    }
    ramp_next(&s->level[0]);
    ramp_next(&s->level[1]);
    ramp_next(&s->volume);
  } else {
    /* the first: levels where they're set, not ramped from 0 */
    ramp_set(&s->level[0], val(s, SYN_OSC1_LEVEL), 0);
    ramp_set(&s->level[1], val(s, SYN_OSC2_LEVEL), 0);
    ramp_set(&s->volume, db_gain(val(s, SYN_VOLUME)), 0);
    s->started = 1;
  }
  s->pos = 0;
  s->g = (GLOBAL_MOD){{udsp_lfo_value(&s->lfo[0]), udsp_lfo_value(&s->lfo[1])},
                      val(s, SYN_WHEEL),
                      val(s, SYN_PRESSURE)};
  for (int k = 0; k < 2; k++) {
    if ((int)s->p[k ? SYN_LFO2_SHAPE : SYN_LFO1_SHAPE] == SYN_LFO_CUSTOM) {
      s->g.lfo[k] =
          daw_synth_points_at(s->p, k ? SYN_LFO2_POINTS : SYN_LFO1_POINTS,
                              s->lfo[k].phase * (1.0 / 4294967296.0));
    }
  }
  ramp_to(&s->level[0], val(s, SYN_OSC1_LEVEL), 0);
  ramp_to(&s->level[1], val(s, SYN_OSC2_LEVEL), 0);
  ramp_to(&s->volume, db_gain(val(s, SYN_VOLUME)), 0);
  for (int i = 0; i < SYNTH_VOICES; i++) {
    SYN_VOICE *v = &s->v[i];
    if (v->note >= 0) {
      ramp_next(&v->fm);
      ramp_next(&v->gain);
      ramp_next(&v->lv[0]);
      ramp_next(&v->lv[1]);
      voice_control(s, v, 0);
    }
  }
  lfo_mod(s);
}

/* --- voices ------------------------------------------------------------ */

static void voice_off(SYN_VOICE *v) {
  v->held = 0;
  udsp_adsr_gate(&v->amp, 0);
  udsp_adsr_gate(&v->env2, 0);
}

static void all_off(SYNTH *s) {
  for (int i = 0; i < SYNTH_VOICES; i++) {
    if (s->v[i].held) {
      voice_off(&s->v[i]);
    }
  }
  s->n_stack = 0;
}

/* the voice to the note: from silence its oscillators and filter start
 * afresh (a note sounds the same every time); a voice still sounding
 * goes on from where it is, so a steal or a retrigger doesn't click.
 * gate: the envelopes start again (not for a legato step); glide: from
 * the note before */
static void voice_go(SYNTH *s, SYN_VOICE *v, int note, float velocity, int gate,
                     int glide) {
  if (s->pos == SYNTH_CR) {
    control(s);
  }
  const int fresh = v->note < 0;
  if (fresh) {
    v->o1.phase = v->o2.phase = v->mod.phase = 0;
    udsp_zdf_reset(&v->filter);
    v->amp.value = v->env2.value = 0.0f;
    ramp_set(&v->fm, 0.0f, s->pos);
    ramp_set(&v->gain, 0.0f, s->pos);
    ramp_set(&v->lv[0], 0.0f, s->pos);
    ramp_set(&v->lv[1], 0.0f, s->pos);
  }
  float glide_ms = s->p[SYN_GLIDE];
  if (s->mask & BIT(SYN_DST_GLIDE)) {
    /* the note's own sources: its velocity and key, its envelope from 0 */
    SYN_VOICE probe = *v;
    probe.pitch = note;
    probe.velocity = gate ? velocity : v->velocity;
    float dst[SYN_DSTS];
    matrix(s, &probe, gate ? 0.0f : v->env2.value, dst);
    glide_ms = mod_lin(SYN_GLIDE, glide_ms, dst[SYN_DST_GLIDE]);
  }
  const uint32_t frames = (uint32_t)(glide_ms * (float)s->rate / 1000.0f);
  if (glide && frames && s->have_last) {
    v->glide_from = fresh ? s->last_pitch : v->cur;
    v->glide_left = v->glide_len = frames;
  } else {
    v->glide_left = 0;
  }
  v->note = note;
  v->pitch = note;
  v->held = 1;
  v->age = ++s->clock;
  if (gate) {
    v->velocity = velocity;
    udsp_adsr_gate(&v->amp, 1);
    udsp_adsr_gate(&v->env2, 1);
  }
  s->last_pitch = note;
  s->have_last = 1;
  voice_control(s, v, s->pos);
}

/* a voice for a new note: the one already on that key, a free one, the
 * quietest released one, else the oldest held */
static SYN_VOICE *voice_for(SYNTH *s, int note) {
  const int n = (int)s->p[SYN_VOICES];
  SYN_VOICE *free_v = NULL, *released = NULL, *oldest = NULL;
  for (int i = 0; i < SYNTH_VOICES; i++) {
    SYN_VOICE *v = &s->v[i];
    if (v->note == note) {
      return v;
    }
    if (i >= n) {
      continue; /* past the count: left to finish */
    }
    if (v->note < 0) {
      free_v = free_v ? free_v : v;
    } else if (!v->held) {
      released = !released || v->amp.value < released->amp.value ? v : released;
    } else if (!oldest || v->age < oldest->age) {
      oldest = v;
    }
  }
  return free_v ? free_v : (released ? released : oldest);
}

static void stack_remove(SYNTH *s, int note) {
  for (int i = 0; i < s->n_stack; i++) {
    if (s->stack[i] == note) {
      memmove(&s->stack[i], &s->stack[i + 1], (size_t)(s->n_stack - i - 1));
      s->n_stack--;
      return;
    }
  }
}

static void synth_note(void *st, const DAW_NOTE_EVENT *ev) {
  SYNTH *s = st;
  if (ev->on == DAW_NOTE_CHOKE) {
    all_off(s); /* released: the synth's own release */
    return;
  }
  const int mode = (int)s->p[SYN_MODE];
  if (mode == SYN_MODE_POLY) {
    if (ev->on) {
      voice_go(s, voice_for(s, ev->pitch), ev->pitch, ev->velocity, 1, 1);
    } else {
      for (int i = 0; i < SYNTH_VOICES; i++) {
        if (s->v[i].note == ev->pitch && s->v[i].held) {
          voice_off(&s->v[i]);
        }
      }
    }
  } else {
    /* one voice, the latest key down; legato doesn't start the
     * envelopes again (nor glide) unless the keys don't overlap */
    SYN_VOICE *v = &s->v[0];
    if (ev->on) {
      const int overlap = s->n_stack > 0;
      stack_remove(s, ev->pitch);
      s->stack[s->n_stack++] = ev->pitch;
      const int legato = mode == SYN_MODE_LEGATO && overlap;
      voice_go(s, v, ev->pitch, ev->velocity, !legato,
               mode == SYN_MODE_MONO || legato);
    } else {
      const int top = s->n_stack ? s->stack[s->n_stack - 1] : -1;
      stack_remove(s, ev->pitch);
      if (ev->pitch != top || !v->held) {
        return;
      }
      if (s->n_stack) {
        /* back to the key still down */
        voice_go(s, v, s->stack[s->n_stack - 1], v->velocity,
                 mode == SYN_MODE_MONO, 1);
      } else {
        voice_off(v);
      }
    }
  }
  for (int k = 0; k < 2 && ev->on; k++) {
    if (s->p[k ? SYN_LFO2_RETRIG : SYN_LFO1_RETRIG] >= 0.5f) {
      udsp_lfo_reset(&s->lfo[k], 0);
    }
  }
}

/* --- parameters -------------------------------------------------------- */

static void synth_set(void *st, uint32_t i, float x) {
  SYNTH *s = st;
  const int was = (int)s->p[SYN_MODE];
  s->p[i] = x;
  if (smoothed(i) && s->live) {
    udsp_smooth_to(&s->sm[i], x);
    if (!udsp_smooth_settled(&s->sm[i])) {
      s->gliding[i / 64] |= (uint64_t)1 << (i % 64);
    }
  } else {
    udsp_smooth_init(&s->sm[i], x, s->sm[i].frames);
  }
  if (PARAMS[i].group == G_MATRIX) {
    const uint64_t was_mask = s->mask;
    s->mask = mask_of(s);
    if ((was_mask ^ s->mask) & (AMP_ENV_BITS | ENV2_BITS)) {
      for (int k = 0; k < SYNTH_VOICES; k++) {
        voice_envelopes(s, &s->v[k]); /* a row gone: the knobs' own again */
      }
    }
  }
  switch (i) {
  case SYN_AMP_A:
  case SYN_AMP_D:
  case SYN_AMP_S: /* playing: it glides (control()), from where it is */
  case SYN_AMP_R:
  case SYN_ENV2_A:
  case SYN_ENV2_D:
  case SYN_ENV2_S:
  case SYN_ENV2_R:
    for (int k = 0; k < SYNTH_VOICES; k++) {
      voice_envelopes(s, &s->v[k]);
    }
    break;
  case SYN_OSC1_WAVE:
  case SYN_OSC2_WAVE:
    for (int k = 0; k < SYNTH_VOICES; k++) {
      UDSP_OSC *o = i == SYN_OSC1_WAVE ? &s->v[k].o1 : &s->v[k].o2;
      o->wave = (UDSP_OSC_WAVE)(int)x;
    }
    break;
  case SYN_LFO1_SHAPE:
  case SYN_LFO2_SHAPE: /* drawn: its points read in control() instead */
    s->lfo[i == SYN_LFO2_SHAPE].shape =
        (int)x < UDSP_LFO_SHAPES ? (UDSP_LFO_SHAPE)(int)x : UDSP_LFO_SINE;
    break;
  case SYN_LFO1_RATE:
  case SYN_LFO1_SYNC:
  case SYN_LFO1_DIV:
    lfo_rate(s, 0);
    break;
  case SYN_LFO2_RATE:
  case SYN_LFO2_SYNC:
  case SYN_LFO2_DIV:
    lfo_rate(s, 1);
    break;
  case SYN_MODE:
    if ((int)x != was) {
      all_off(s);
    }
    break;
  default:
    break;
  }
}

/* --- rendering --------------------------------------------------------- */

/* k frames of voice v, from frame pos of the period, added to out */
/* a voice's period up to its filter, into b1 */
static void voice_source(SYNTH *s, SYN_VOICE *v, float *b1, uint32_t pos,
                         uint32_t k) {
  udsp_adsr_skip(&v->env2, k); /* only read at the periods' starts */

  /* osc 1, phase-modulated while FM is (or is ramping) on */
  if (v->fm.base != 0.0f || v->fm.step != 0.0f) {
    udsp_osc_render(&v->mod, s->bm, k);
    for (uint32_t i = 0; i < k; i++) {
      s->bm[i] *= ramp_at(&v->fm, pos + i);
    }
    udsp_osc_render_pm(&v->o1, s->bm, b1, k);
  } else {
    udsp_osc_render(&v->o1, b1, k);
  }

  /* the mix, the levels ramped */
  const RAMP *l1 = &s->level[0], *l2 = &s->level[1];
  if (ramp_live(&v->lv[0]) || ramp_live(&v->lv[1])) {
    /* the matrix moves them: each voice's own */
    const RAMP *o1 = &v->lv[0], *o2 = &v->lv[1];
    if (ramp_live(l2) || ramp_live(o2)) {
      udsp_osc_render(&v->o2, s->b2, k);
      for (uint32_t i = 0; i < k; i++) {
        b1[i] = b1[i] * (ramp_at(l1, pos + i) + ramp_at(o1, pos + i)) +
                   s->b2[i] * (ramp_at(l2, pos + i) + ramp_at(o2, pos + i));
      }
    } else {
      for (uint32_t i = 0; i < k; i++) {
        b1[i] *= ramp_at(l1, pos + i) + ramp_at(o1, pos + i);
      }
    }
  } else if (l2->base != 0.0f || l2->step != 0.0f) {
    udsp_osc_render(&v->o2, s->b2, k);
    for (uint32_t i = 0; i < k; i++) {
      b1[i] =
          b1[i] * ramp_at(l1, pos + i) + s->b2[i] * ramp_at(l2, pos + i);
    }
  } else {
    for (uint32_t i = 0; i < k; i++) {
      b1[i] *= ramp_at(l1, pos + i);
    }
  }

}

/* and after it, the amp, into out */
static void voice_amp(SYNTH *s, SYN_VOICE *v, const float *b1, float *out,
                      uint32_t pos, uint32_t k) {
  udsp_adsr_render(&v->amp, s->be, k);
  for (uint32_t i = 0; i < k; i++) {
    out[i] += b1[i] * s->be[i] * ramp_at(&v->gain, pos + i);
  }
  if (udsp_adsr_idle(&v->amp)) {
    v->note = -1;
    v->held = 0;
  }
}

static void synth_render(void *st, float *io, uint32_t frames) {
  SYNTH *s = st;
  for (uint32_t at = 0; at < frames;) {
    if (s->pos == SYNTH_CR) {
      control(s);
    }
    const uint32_t left = SYNTH_CR - s->pos;
    const uint32_t k = frames - at < left ? frames - at : left;
    float *mono = s->mono + at;
    memset(mono, 0, k * sizeof(float));
    UDSP_ZDF *f[SYNTH_VOICES];
    float *x[SYNTH_VOICES];
    int on[SYNTH_VOICES];
    size_t n = 0;
    for (int i = 0; i < SYNTH_VOICES; i++) {
      if (s->v[i].note >= 0) {
        voice_source(s, &s->v[i], s->vb[i], s->pos, k);
        f[n] = &s->v[i].filter;
        x[n] = s->vb[i];
        on[n++] = i;
      }
    }
    /* the voices' filters side by side: their chains overlap */
    udsp_zdf_monos(f, x, n, k);
    for (size_t j = 0; j < n; j++) {
      voice_amp(s, &s->v[on[j]], s->vb[on[j]], mono, s->pos, k);
    }
    for (uint32_t i = 0; i < k; i++) {
      const float y = mono[i] * ramp_at(&s->volume, s->pos + i);
      io[2 * (at + i)] = y;
      io[2 * (at + i) + 1] = y;
    }
    s->pos += k;
    at += k;
  }
}

static const DAW_SPLIT SPLIT = {synth_set, synth_note, synth_render};

static void synth_process(void *st, const DAW_PROCESS *p) {
  SYNTH *s = st;
  s->live = 1;
  s->tr = p->transport;
  const int playing = s->tr && s->tr->playing;
  /* a synced LFO follows the tempo, and starts on the grid where the
   * transport starts or jumps (in between it runs on: the same bits at
   * any block size) */
  for (int k = 0; k < 2; k++) {
    const uint32_t sync = k ? SYN_LFO2_SYNC : SYN_LFO1_SYNC;
    if (s->p[sync] < 0.5f) {
      continue;
    }
    lfo_rate(s, k);
    if (playing && (!s->was_playing || s->tr->frame != s->next_frame)) {
      double cycles = s->tr->beat / DIV_BEATS[(int)s->p[sync + 1]];
      double frac = cycles - (double)(int64_t)cycles;
      s->lfo[k].phase = (uint32_t)(frac * 4294967296.0);
    }
  }
  s->was_playing = playing;
  s->next_frame = s->tr ? s->tr->frame + p->frames : 0;
  daw_process_split(st, p, &SPLIT);
}

/* the release, from full scale: the longest a note sounds on */
static uint32_t synth_tail(const void *st) {
  const SYNTH *s = st;
  return (uint32_t)(s->p[SYN_AMP_R] * (float)s->rate / 1000.0f) + 1;
}

static int synth_midi_param(const DAW_DEVICE_TYPE *t, uint32_t controller) {
  (void)t;
  switch (controller) {
  case 1:
    return SYN_WHEEL;
  case DAW_CTL_PRESSURE:
    return SYN_PRESSURE;
  case DAW_CTL_BEND:
    return SYN_BEND;
  default:
    return -1;
  }
}

uint32_t daw_synth_voices(const void *st, int *notes) {
  const SYNTH *s = st;
  uint32_t n = 0;
  for (int i = 0; i < SYNTH_VOICES; i++) {
    if (s->v[i].note >= 0) {
      if (notes) {
        notes[n] = s->v[i].note;
      }
      n++;
    }
  }
  return n;
}

static uint32_t mod_row(int r) { return daw_synth_mod_src(r); }

static const DAW_MOD_MATRIX MATRIX = {
    .group = G_MATRIX,
    .rows = SYN_MOD_ROWS,
    .row = mod_row,
    .dst_of = daw_synth_dst_of,
    .dst_param = daw_synth_dst_param,
    .travel = daw_synth_dst_travel,
    .bipolar = daw_synth_src_bipolar,
    .sources = {{G_ENV2, SYN_SRC_ENV2, -1, SYN_ENV2_A, -1, -1},
                {G_LFO1, SYN_SRC_LFO1, SYN_LFO1_SHAPE, SYN_LFO1_SHAPE,
                 SYN_LFO_CUSTOM, SYN_LFO1_POINTS},
                {G_LFO2, SYN_SRC_LFO2, SYN_LFO2_SHAPE, SYN_LFO2_SHAPE,
                 SYN_LFO_CUSTOM, SYN_LFO2_POINTS}},
    .n_sources = 3,
    .max_points = SYN_LFO_POINTS,
    .points_at = daw_synth_points_at,
};

const DAW_DEVICE_TYPE daw_synth_type = {
    .id = "daw.synth",
    .name = "Synth",
    .role = DAW_ROLE_INSTRUMENT,
    .n_params = SYN_PARAMS,
    .params = PARAMS,
    .size = synth_size,
    .init = synth_init,
    .set_param = synth_set,
    .process = synth_process,
    .tail = synth_tail,
    .groups = GROUPS,
    .n_groups = N(GROUPS),
    .midi_param = synth_midi_param,
    .matrix = &MATRIX,
};
