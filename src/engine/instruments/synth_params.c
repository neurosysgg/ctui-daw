#include "synth_internal.h"

/* --- the parameters ---------------------------------------------------- */

const char *const daw_synth_groups[G_COUNT] = {
    "Osc 1", "Osc 2", "FM",     "Filter", "Amp",          "Env 2",
    "LFO 1", "LFO 2", "Matrix", "Voice",  "LFO 1 points", "LFO 2 points"};

static const char *const WAVES[] = {"sine", "square", "saw", "triangle",
                                    "noise"};
static const char *const RATIOS[] = {"0.5", "1", "2", "3", "4",
                                     "5",   "6", "7", "8"};
const double daw_synth_ratio[] = {0.5, 1, 2, 3, 4, 5, 6, 7, 8};
static const char *const FILTERS[] = {"low", "band", "high", "notch"};
static const char *const SHAPES[] = {"sine",   "triangle", "saw up", "saw dn",
                                     "square", "random",   "custom"};
/* a synced LFO's cycle */
static const char *const DIVS[] = {"2 bars", "1 bar", "1/2",  "1/4",
                                   "1/8",    "1/16",  "1/32", "1/4T",
                                   "1/8T",   "1/16T", "1/4.", "1/8."};
const double daw_synth_div_beats[] = {
    8, 4, 2, 1, 0.5, 0.25, 0.125, 2.0 / 3, 1.0 / 3, 1.0 / 6, 1.5, 0.75};
static const char *const SRCS[] = {"off",        "lfo 1", "lfo 2", "env 2",
                                   "vel",        "key",   "wheel", "pressure",
                                   "note press", "timbre"};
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
#define MOD_ROW(id, number)                                                    \
  {id,       "mod" #number " src", "", 0, SYN_SRCS - 1, 0, LIST, SRCS, A,      \
   G_MATRIX, "src " #number},                                                  \
      {id + 1,   "mod" #number " dst", "", 0, DST_MAX, 0, LIST, DSTS, A,       \
       G_MATRIX, "dst " #number},                                              \
  {                                                                            \
    id + 2, "mod" #number " amount", "", -1, 1, 0, LIN, NULL, A, G_MATRIX,     \
        "amt " #number                                                         \
  }

/* the ids are what projects store: never renumbered */
const DAW_PARAM_INFO daw_synth_params[SYN_PARAMS] = {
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
    {33, "mod1 src", "", 0, SYN_SRCS - 1, 1, LIST, SRCS, A, G_MATRIX, "src 1"},
    {34, "mod1 dst", "", 0, DST_MAX, 0, LIST, DSTS, A, G_MATRIX, "dst 1"},
    {35, "mod1 amount", "", -1, 1, 0, LIN, NULL, A, G_MATRIX, "amt 1"},
    {36, "mod2 src", "", 0, SYN_SRCS - 1, 6, LIST, SRCS, A, G_MATRIX, "src 2"},
    {37, "mod2 dst", "", 0, DST_MAX, 3, LIST, DSTS, A, G_MATRIX, "dst 2"},
    {38, "mod2 amount", "", -1, 1, 0, LIN, NULL, A, G_MATRIX, "amt 2"},
    {39, "mod3 src", "", 0, SYN_SRCS - 1, 0, LIST, SRCS, A, G_MATRIX, "src 3"},
    {40, "mod3 dst", "", 0, DST_MAX, 0, LIST, DSTS, A, G_MATRIX, "dst 3"},
    {41, "mod3 amount", "", -1, 1, 0, LIN, NULL, A, G_MATRIX, "amt 3"},
    {42, "mod4 src", "", 0, SYN_SRCS - 1, 0, LIST, SRCS, A, G_MATRIX, "src 4"},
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
int daw_synth_smoothed(uint32_t i) {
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

int daw_synth_src_bipolar(int src) {
  return src == SYN_SRC_LFO1 || src == SYN_SRC_LFO2 || src == SYN_SRC_KEY;
}
