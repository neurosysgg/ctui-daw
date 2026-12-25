#include "cr.h"
#include "fm_internal.h"
#include "fx/zdf.h"
#include "synth/lfo.h"
#include "synth/openv.h"
#include "synth/osc.h"
#include "synth/pitch.h"
#include "synth/smooth.h"
#include "synth/wtab.h"
#include <string.h>

/* --- the parameters ---------------------------------------------------- */

const char *const daw_fm_groups[G_COUNT] = {
    "A",          "B",      "C",     "D",          "A env",      "B env",
    "C env",      "D env",  "Voice", "A partials", "B partials", "C partials",
    "D partials", "Filter", "F env", "P env",      "LFO",        "Matrix"};

static const char *const ALGOS[FM_ALGORITHMS] = {"1", "2", "3", "4",  "5", "6",
                                                 "7", "8", "9", "10", "11"};
static const char *const MODES[] = {"poly", "mono", "legato"};
static const char *const WAVES[FM_WAVES] = {
    "sine",   "sine 4bit", "sine 8bit", "saw D",  "saw 3",  "saw 4",
    "saw 6",  "saw 8",     "saw 16",    "saw 32", "saw 64", "square D",
    "sqr 3",  "sqr 4",     "sqr 6",     "sqr 8",  "sqr 16", "sqr 32",
    "sqr 64", "triangle",  "noise",     "user"};
static const char *const COARSE[] = {
    "0.5", "1",  "2",  "3",  "4",  "5",  "6",  "7",  "8",  "9",
    "10",  "11", "12", "13", "14", "15", "16", "17", "18", "19",
    "20",  "21", "22", "23", "24", "25", "26", "27", "28", "29",
    "30",  "31", "32", "33", "34", "35", "36", "37", "38", "39",
    "40",  "41", "42", "43", "44", "45", "46", "47", "48"};
static const char *const LOOPS[] = {"none", "loop", "beat", "sync", "trigger"};
/* beat and sync's repeat */
static const char *const REPEATS[] = {"1/32",  "1/16T",  "1/16",  "1/8T",
                                      "1/8",   "1/4T",   "1/4",   "1/2",
                                      "1 bar", "2 bars", "4 bars"};
const double daw_fm_repeat_beats[] = {
    0.125, 1.0 / 6, 0.25, 1.0 / 3, 0.5, 2.0 / 3, 1, 2, 4, 8, 16};
static const char *const FILTERS[] = {"low", "band", "high", "notch"};
/* c-µdsp's LFO shapes, in its order (what a matrix source draws) */
static const char *const LFO_SHAPES[] = {"sine",   "triangle", "saw up",
                                         "saw dn", "square",   "random"};
/* a synced LFO's cycle (the synth's) */
static const char *const DIVS[] = {"2 bars", "1 bar", "1/2",  "1/4",
                                   "1/8",    "1/16",  "1/32", "1/4T",
                                   "1/8T",   "1/16T", "1/4.", "1/8."};
const double daw_fm_div_beats[] = {8,     4,       2,       1,       0.5, 0.25,
                                   0.125, 2.0 / 3, 1.0 / 3, 1.0 / 6, 1.5, 0.75};
static const char *const SRCS[FM_SRCS] = {"off", "lfo", "f env", "p env",
                                          "vel", "key", "wheel", "pressure"};
static const char *const DSTS[FM_DSTS] = {
    "pitch",  "A level",  "B level", "C level", "D level", "A fdbk",
    "B fdbk", "C fdbk",   "D fdbk",  "cutoff",  "res",     "filt env",
    "p env",  "lfo rate", "volume",  "amt 1",   "amt 2",   "amt 3",
    "amt 4",  "amt 5",    "amt 6",   "amt 7",   "amt 8"};

#define A DAW_PARAM_AUTOMATE
#define H DAW_PARAM_HIDDEN
#define E DAW_PARAM_EDITOR
#define LIN DAW_SCALE_LINEAR
#define LOG DAW_SCALE_LOG
#define LIST DAW_SCALE_LIST

/* the ids are what projects store: never renumbered */
const DAW_PARAM_INFO daw_fm_params[FM_PARAMS] = {
    {1, "algorithm", "", 0, FM_ALGORITHMS - 1, 0, LIST, ALGOS, A, G_VOICE,
     "algo"},
    {2, "mode", "", 0, 2, 0, LIST, MODES, A, G_VOICE, NULL},
    {3, "voices", "", 1, FM_VOICES, 8, DAW_SCALE_INT, NULL, A, G_VOICE, NULL},
    {4, "glide", "ms", 0, 2000, 0, LIN, NULL, A, G_VOICE, NULL},
    {5, "spread", "%", 0, 100, 0, LIN, NULL, A, G_VOICE, NULL},
    {6, "transpose", "st", -48, 48, 0, DAW_SCALE_INT, NULL, A, G_VOICE,
     "transp"},
    {7, "time", "%", -100, 100, 0, LIN, NULL, A, G_VOICE, NULL},
    {8, "bend range", "st", 0, 24, 2, DAW_SCALE_INT, NULL, A, G_VOICE, "bend"},
    {9, "volume", "dB", -48, 6, -12, LIN, NULL, A, G_VOICE, NULL},
    {10, "mod wheel", "", 0, 1, 0, LIN, NULL, A | H, G_VOICE, NULL},
    {11, "pressure", "", 0, 1, 0, LIN, NULL, A | H, G_VOICE, NULL},
    {12, "pitch bend", "", -1, 1, 0, LIN, NULL, A | H, G_VOICE, NULL},
    {100, "a wave", "", 0, FM_WAVES - 1, 0, LIST, WAVES, A, G_OSC + 0, "wave"},
    {101, "a coarse", "", 0, 48, 1, LIST, COARSE, A, G_OSC + 0, "coarse"},
    {102, "a fine", "", 0, 1000, 0, LIN, NULL, A, G_OSC + 0, "fine"},
    {103, "a fixed", "", 0, 1, 0, DAW_SCALE_TOGGLE, NULL, A, G_OSC + 0,
     "fixed"},
    {104, "a freq", "Hz", 1, 20000, 1000, LOG, NULL, A, G_OSC + 0, "freq"},
    {105, "a level", "dB", -60, 0, 0, LIN, NULL, A, G_OSC + 0, "level"},
    {106, "a feedback", "%", 0, 100, 0, LIN, NULL, A, G_OSC + 0, "fdbk"},
    {107, "a vel", "%", -100, 100, 0, LIN, NULL, A, G_OSC + 0, "vel"},
    {108, "a key", "%", -100, 100, 0, LIN, NULL, A, G_OSC + 0, "key"},
    {109, "a phase", "°", 0, 360, 0, LIN, NULL, A, G_OSC + 0, "phase"},
    {110, "a retrig", "", 0, 1, 1, DAW_SCALE_TOGGLE, NULL, A, G_OSC + 0,
     "retrig"},
    {111, "a attack", "ms", 0.1f, 20000, 0.1f, LOG, NULL, A, G_ENV + 0,
     "attack"},
    {112, "a decay", "ms", 1, 20000, 600, LOG, NULL, A, G_ENV + 0, "decay"},
    {113, "a release", "ms", 1, 20000, 50, LOG, NULL, A, G_ENV + 0, "release"},
    {114, "a initial", "%", 0, 100, 0, LIN, NULL, A, G_ENV + 0, "init"},
    {115, "a peak", "%", 0, 100, 100, LIN, NULL, A, G_ENV + 0, "peak"},
    {116, "a sustain", "%", 0, 100, 100, LIN, NULL, A, G_ENV + 0, "sustain"},
    {117, "a attack slope", "", -1, 1, 0, LIN, NULL, A, G_ENV + 0, "a slope"},
    {118, "a decay slope", "", -1, 1, 0, LIN, NULL, A, G_ENV + 0, "d slope"},
    {119, "a release slope", "", -1, 1, 0, LIN, NULL, A, G_ENV + 0, "r slope"},
    {120, "a loop", "", 0, 4, 0, LIST, LOOPS, A, G_ENV + 0, "loop"},
    {121, "a loop time", "ms", 1, 20000, 100, LOG, NULL, A, G_ENV + 0,
     "loop t"},
    {122, "a repeat", "", 0, N(REPEATS) - 1, 6, LIST, REPEATS, A, G_ENV + 0,
     "repeat"},
    {140, "b wave", "", 0, FM_WAVES - 1, 0, LIST, WAVES, A, G_OSC + 1, "wave"},
    {141, "b coarse", "", 0, 48, 1, LIST, COARSE, A, G_OSC + 1, "coarse"},
    {142, "b fine", "", 0, 1000, 0, LIN, NULL, A, G_OSC + 1, "fine"},
    {143, "b fixed", "", 0, 1, 0, DAW_SCALE_TOGGLE, NULL, A, G_OSC + 1,
     "fixed"},
    {144, "b freq", "Hz", 1, 20000, 1000, LOG, NULL, A, G_OSC + 1, "freq"},
    {145, "b level", "dB", -60, 0, -60, LIN, NULL, A, G_OSC + 1, "level"},
    {146, "b feedback", "%", 0, 100, 0, LIN, NULL, A, G_OSC + 1, "fdbk"},
    {147, "b vel", "%", -100, 100, 0, LIN, NULL, A, G_OSC + 1, "vel"},
    {148, "b key", "%", -100, 100, 0, LIN, NULL, A, G_OSC + 1, "key"},
    {149, "b phase", "°", 0, 360, 0, LIN, NULL, A, G_OSC + 1, "phase"},
    {150, "b retrig", "", 0, 1, 1, DAW_SCALE_TOGGLE, NULL, A, G_OSC + 1,
     "retrig"},
    {151, "b attack", "ms", 0.1f, 20000, 0.1f, LOG, NULL, A, G_ENV + 1,
     "attack"},
    {152, "b decay", "ms", 1, 20000, 600, LOG, NULL, A, G_ENV + 1, "decay"},
    {153, "b release", "ms", 1, 20000, 50, LOG, NULL, A, G_ENV + 1, "release"},
    {154, "b initial", "%", 0, 100, 0, LIN, NULL, A, G_ENV + 1, "init"},
    {155, "b peak", "%", 0, 100, 100, LIN, NULL, A, G_ENV + 1, "peak"},
    {156, "b sustain", "%", 0, 100, 100, LIN, NULL, A, G_ENV + 1, "sustain"},
    {157, "b attack slope", "", -1, 1, 0, LIN, NULL, A, G_ENV + 1, "a slope"},
    {158, "b decay slope", "", -1, 1, 0, LIN, NULL, A, G_ENV + 1, "d slope"},
    {159, "b release slope", "", -1, 1, 0, LIN, NULL, A, G_ENV + 1, "r slope"},
    {160, "b loop", "", 0, 4, 0, LIST, LOOPS, A, G_ENV + 1, "loop"},
    {161, "b loop time", "ms", 1, 20000, 100, LOG, NULL, A, G_ENV + 1,
     "loop t"},
    {162, "b repeat", "", 0, N(REPEATS) - 1, 6, LIST, REPEATS, A, G_ENV + 1,
     "repeat"},
    {180, "c wave", "", 0, FM_WAVES - 1, 0, LIST, WAVES, A, G_OSC + 2, "wave"},
    {181, "c coarse", "", 0, 48, 1, LIST, COARSE, A, G_OSC + 2, "coarse"},
    {182, "c fine", "", 0, 1000, 0, LIN, NULL, A, G_OSC + 2, "fine"},
    {183, "c fixed", "", 0, 1, 0, DAW_SCALE_TOGGLE, NULL, A, G_OSC + 2,
     "fixed"},
    {184, "c freq", "Hz", 1, 20000, 1000, LOG, NULL, A, G_OSC + 2, "freq"},
    {185, "c level", "dB", -60, 0, -60, LIN, NULL, A, G_OSC + 2, "level"},
    {186, "c feedback", "%", 0, 100, 0, LIN, NULL, A, G_OSC + 2, "fdbk"},
    {187, "c vel", "%", -100, 100, 0, LIN, NULL, A, G_OSC + 2, "vel"},
    {188, "c key", "%", -100, 100, 0, LIN, NULL, A, G_OSC + 2, "key"},
    {189, "c phase", "°", 0, 360, 0, LIN, NULL, A, G_OSC + 2, "phase"},
    {190, "c retrig", "", 0, 1, 1, DAW_SCALE_TOGGLE, NULL, A, G_OSC + 2,
     "retrig"},
    {191, "c attack", "ms", 0.1f, 20000, 0.1f, LOG, NULL, A, G_ENV + 2,
     "attack"},
    {192, "c decay", "ms", 1, 20000, 600, LOG, NULL, A, G_ENV + 2, "decay"},
    {193, "c release", "ms", 1, 20000, 50, LOG, NULL, A, G_ENV + 2, "release"},
    {194, "c initial", "%", 0, 100, 0, LIN, NULL, A, G_ENV + 2, "init"},
    {195, "c peak", "%", 0, 100, 100, LIN, NULL, A, G_ENV + 2, "peak"},
    {196, "c sustain", "%", 0, 100, 100, LIN, NULL, A, G_ENV + 2, "sustain"},
    {197, "c attack slope", "", -1, 1, 0, LIN, NULL, A, G_ENV + 2, "a slope"},
    {198, "c decay slope", "", -1, 1, 0, LIN, NULL, A, G_ENV + 2, "d slope"},
    {199, "c release slope", "", -1, 1, 0, LIN, NULL, A, G_ENV + 2, "r slope"},
    {200, "c loop", "", 0, 4, 0, LIST, LOOPS, A, G_ENV + 2, "loop"},
    {201, "c loop time", "ms", 1, 20000, 100, LOG, NULL, A, G_ENV + 2,
     "loop t"},
    {202, "c repeat", "", 0, N(REPEATS) - 1, 6, LIST, REPEATS, A, G_ENV + 2,
     "repeat"},
    {220, "d wave", "", 0, FM_WAVES - 1, 0, LIST, WAVES, A, G_OSC + 3, "wave"},
    {221, "d coarse", "", 0, 48, 1, LIST, COARSE, A, G_OSC + 3, "coarse"},
    {222, "d fine", "", 0, 1000, 0, LIN, NULL, A, G_OSC + 3, "fine"},
    {223, "d fixed", "", 0, 1, 0, DAW_SCALE_TOGGLE, NULL, A, G_OSC + 3,
     "fixed"},
    {224, "d freq", "Hz", 1, 20000, 1000, LOG, NULL, A, G_OSC + 3, "freq"},
    {225, "d level", "dB", -60, 0, -60, LIN, NULL, A, G_OSC + 3, "level"},
    {226, "d feedback", "%", 0, 100, 0, LIN, NULL, A, G_OSC + 3, "fdbk"},
    {227, "d vel", "%", -100, 100, 0, LIN, NULL, A, G_OSC + 3, "vel"},
    {228, "d key", "%", -100, 100, 0, LIN, NULL, A, G_OSC + 3, "key"},
    {229, "d phase", "°", 0, 360, 0, LIN, NULL, A, G_OSC + 3, "phase"},
    {230, "d retrig", "", 0, 1, 1, DAW_SCALE_TOGGLE, NULL, A, G_OSC + 3,
     "retrig"},
    {231, "d attack", "ms", 0.1f, 20000, 0.1f, LOG, NULL, A, G_ENV + 3,
     "attack"},
    {232, "d decay", "ms", 1, 20000, 600, LOG, NULL, A, G_ENV + 3, "decay"},
    {233, "d release", "ms", 1, 20000, 50, LOG, NULL, A, G_ENV + 3, "release"},
    {234, "d initial", "%", 0, 100, 0, LIN, NULL, A, G_ENV + 3, "init"},
    {235, "d peak", "%", 0, 100, 100, LIN, NULL, A, G_ENV + 3, "peak"},
    {236, "d sustain", "%", 0, 100, 100, LIN, NULL, A, G_ENV + 3, "sustain"},
    {237, "d attack slope", "", -1, 1, 0, LIN, NULL, A, G_ENV + 3, "a slope"},
    {238, "d decay slope", "", -1, 1, 0, LIN, NULL, A, G_ENV + 3, "d slope"},
    {239, "d release slope", "", -1, 1, 0, LIN, NULL, A, G_ENV + 3, "r slope"},
    {240, "d loop", "", 0, 4, 0, LIST, LOOPS, A, G_ENV + 3, "loop"},
    {241, "d loop time", "ms", 1, 20000, 100, LOG, NULL, A, G_ENV + 3,
     "loop t"},
    {242, "d repeat", "", 0, N(REPEATS) - 1, 6, LIST, REPEATS, A, G_ENV + 3,
     "repeat"},
    {300, "a partial 1", "", 0, 1, 1, LIN, NULL, E, G_PARTS + 0, NULL},
    {301, "a partial 2", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {302, "a partial 3", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {303, "a partial 4", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {304, "a partial 5", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {305, "a partial 6", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {306, "a partial 7", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {307, "a partial 8", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {308, "a partial 9", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {309, "a partial 10", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {310, "a partial 11", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {311, "a partial 12", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {312, "a partial 13", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {313, "a partial 14", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {314, "a partial 15", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {315, "a partial 16", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {316, "a partial 17", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {317, "a partial 18", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {318, "a partial 19", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {319, "a partial 20", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {320, "a partial 21", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {321, "a partial 22", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {322, "a partial 23", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {323, "a partial 24", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {324, "a partial 25", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {325, "a partial 26", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {326, "a partial 27", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {327, "a partial 28", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {328, "a partial 29", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {329, "a partial 30", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {330, "a partial 31", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {331, "a partial 32", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {332, "a partial 33", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {333, "a partial 34", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {334, "a partial 35", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {335, "a partial 36", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {336, "a partial 37", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {337, "a partial 38", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {338, "a partial 39", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {339, "a partial 40", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {340, "a partial 41", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {341, "a partial 42", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {342, "a partial 43", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {343, "a partial 44", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {344, "a partial 45", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {345, "a partial 46", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {346, "a partial 47", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {347, "a partial 48", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {348, "a partial 49", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {349, "a partial 50", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {350, "a partial 51", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {351, "a partial 52", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {352, "a partial 53", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {353, "a partial 54", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {354, "a partial 55", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {355, "a partial 56", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {356, "a partial 57", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {357, "a partial 58", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {358, "a partial 59", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {359, "a partial 60", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {360, "a partial 61", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {361, "a partial 62", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {362, "a partial 63", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {363, "a partial 64", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 0, NULL},
    {364, "b partial 1", "", 0, 1, 1, LIN, NULL, E, G_PARTS + 1, NULL},
    {365, "b partial 2", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {366, "b partial 3", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {367, "b partial 4", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {368, "b partial 5", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {369, "b partial 6", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {370, "b partial 7", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {371, "b partial 8", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {372, "b partial 9", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {373, "b partial 10", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {374, "b partial 11", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {375, "b partial 12", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {376, "b partial 13", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {377, "b partial 14", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {378, "b partial 15", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {379, "b partial 16", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {380, "b partial 17", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {381, "b partial 18", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {382, "b partial 19", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {383, "b partial 20", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {384, "b partial 21", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {385, "b partial 22", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {386, "b partial 23", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {387, "b partial 24", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {388, "b partial 25", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {389, "b partial 26", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {390, "b partial 27", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {391, "b partial 28", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {392, "b partial 29", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {393, "b partial 30", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {394, "b partial 31", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {395, "b partial 32", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {396, "b partial 33", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {397, "b partial 34", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {398, "b partial 35", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {399, "b partial 36", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {400, "b partial 37", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {401, "b partial 38", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {402, "b partial 39", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {403, "b partial 40", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {404, "b partial 41", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {405, "b partial 42", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {406, "b partial 43", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {407, "b partial 44", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {408, "b partial 45", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {409, "b partial 46", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {410, "b partial 47", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {411, "b partial 48", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {412, "b partial 49", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {413, "b partial 50", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {414, "b partial 51", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {415, "b partial 52", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {416, "b partial 53", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {417, "b partial 54", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {418, "b partial 55", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {419, "b partial 56", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {420, "b partial 57", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {421, "b partial 58", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {422, "b partial 59", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {423, "b partial 60", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {424, "b partial 61", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {425, "b partial 62", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {426, "b partial 63", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {427, "b partial 64", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 1, NULL},
    {428, "c partial 1", "", 0, 1, 1, LIN, NULL, E, G_PARTS + 2, NULL},
    {429, "c partial 2", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {430, "c partial 3", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {431, "c partial 4", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {432, "c partial 5", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {433, "c partial 6", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {434, "c partial 7", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {435, "c partial 8", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {436, "c partial 9", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {437, "c partial 10", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {438, "c partial 11", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {439, "c partial 12", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {440, "c partial 13", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {441, "c partial 14", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {442, "c partial 15", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {443, "c partial 16", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {444, "c partial 17", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {445, "c partial 18", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {446, "c partial 19", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {447, "c partial 20", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {448, "c partial 21", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {449, "c partial 22", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {450, "c partial 23", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {451, "c partial 24", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {452, "c partial 25", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {453, "c partial 26", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {454, "c partial 27", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {455, "c partial 28", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {456, "c partial 29", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {457, "c partial 30", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {458, "c partial 31", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {459, "c partial 32", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {460, "c partial 33", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {461, "c partial 34", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {462, "c partial 35", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {463, "c partial 36", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {464, "c partial 37", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {465, "c partial 38", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {466, "c partial 39", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {467, "c partial 40", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {468, "c partial 41", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {469, "c partial 42", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {470, "c partial 43", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {471, "c partial 44", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {472, "c partial 45", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {473, "c partial 46", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {474, "c partial 47", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {475, "c partial 48", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {476, "c partial 49", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {477, "c partial 50", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {478, "c partial 51", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {479, "c partial 52", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {480, "c partial 53", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {481, "c partial 54", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {482, "c partial 55", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {483, "c partial 56", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {484, "c partial 57", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {485, "c partial 58", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {486, "c partial 59", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {487, "c partial 60", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {488, "c partial 61", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {489, "c partial 62", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {490, "c partial 63", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {491, "c partial 64", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 2, NULL},
    {492, "d partial 1", "", 0, 1, 1, LIN, NULL, E, G_PARTS + 3, NULL},
    {493, "d partial 2", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {494, "d partial 3", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {495, "d partial 4", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {496, "d partial 5", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {497, "d partial 6", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {498, "d partial 7", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {499, "d partial 8", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {500, "d partial 9", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {501, "d partial 10", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {502, "d partial 11", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {503, "d partial 12", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {504, "d partial 13", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {505, "d partial 14", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {506, "d partial 15", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {507, "d partial 16", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {508, "d partial 17", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {509, "d partial 18", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {510, "d partial 19", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {511, "d partial 20", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {512, "d partial 21", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {513, "d partial 22", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {514, "d partial 23", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {515, "d partial 24", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {516, "d partial 25", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {517, "d partial 26", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {518, "d partial 27", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {519, "d partial 28", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {520, "d partial 29", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {521, "d partial 30", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {522, "d partial 31", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {523, "d partial 32", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {524, "d partial 33", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {525, "d partial 34", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {526, "d partial 35", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {527, "d partial 36", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {528, "d partial 37", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {529, "d partial 38", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {530, "d partial 39", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {531, "d partial 40", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {532, "d partial 41", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {533, "d partial 42", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {534, "d partial 43", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {535, "d partial 44", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {536, "d partial 45", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {537, "d partial 46", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {538, "d partial 47", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {539, "d partial 48", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {540, "d partial 49", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {541, "d partial 50", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {542, "d partial 51", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {543, "d partial 52", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {544, "d partial 53", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {545, "d partial 54", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {546, "d partial 55", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {547, "d partial 56", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {548, "d partial 57", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {549, "d partial 58", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {550, "d partial 59", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {551, "d partial 60", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {552, "d partial 61", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {553, "d partial 62", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {554, "d partial 63", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    {555, "d partial 64", "", 0, 1, 0, LIN, NULL, E, G_PARTS + 3, NULL},
    /* d8c: the filter, its envelope, the pitch envelope, the LFO, the
     * matrix */
    {600, "filter", "", 0, 1, 0, DAW_SCALE_TOGGLE, NULL, A, G_FILTER, "on"},
    {601, "filter mode", "", 0, 3, 0, LIST, FILTERS, A, G_FILTER, "mode"},
    {602, "cutoff", "Hz", 20, 20000, 2000, LOG, NULL, A, G_FILTER, NULL},
    {603, "res", "", 0, 1, 0.2f, LIN, NULL, A, G_FILTER, NULL},
    {604, "filter env", "st", -72, 72, 0, LIN, NULL, A, G_FILTER, "env"},
    {605, "filter key", "", 0, 1, 0.5f, LIN, NULL, A, G_FILTER, "key"},
    {606, "filter vel", "st", 0, 48, 0, LIN, NULL, A, G_FILTER, "vel"},
    {620, "fenv attack", "ms", 0.1f, 20000, 0.1f, LOG, NULL, A, G_FENV,
     "attack"},
    {621, "fenv decay", "ms", 1, 20000, 600, LOG, NULL, A, G_FENV, "decay"},
    {622, "fenv sustain", "%", 0, 100, 0, LIN, NULL, A, G_FENV, "sustain"},
    {623, "fenv release", "ms", 1, 20000, 50, LOG, NULL, A, G_FENV, "release"},
    {624, "fenv initial", "%", 0, 100, 0, LIN, NULL, A, G_FENV, "init"},
    {625, "fenv peak", "%", 0, 100, 100, LIN, NULL, A, G_FENV, "peak"},
    {626, "fenv end", "%", 0, 100, 0, LIN, NULL, A, G_FENV, "end"},
    {627, "fenv attack slope", "", -1, 1, 0, LIN, NULL, A, G_FENV, "a slope"},
    {628, "fenv decay slope", "", -1, 1, 0, LIN, NULL, A, G_FENV, "d slope"},
    {629, "fenv release slope", "", -1, 1, 0, LIN, NULL, A, G_FENV, "r slope"},
    {630, "fenv loop", "", 0, 4, 0, LIST, LOOPS, A, G_FENV, "loop"},
    {631, "fenv loop time", "ms", 1, 20000, 100, LOG, NULL, A, G_FENV,
     "loop t"},
    {632, "fenv repeat", "", 0, N(REPEATS) - 1, 6, LIST, REPEATS, A, G_FENV,
     "repeat"},
    {640, "penv attack", "ms", 0.1f, 20000, 0.1f, LOG, NULL, A, G_PENV,
     "attack"},
    {641, "penv decay", "ms", 1, 20000, 600, LOG, NULL, A, G_PENV, "decay"},
    {642, "penv sustain", "%", -100, 100, 0, LIN, NULL, A, G_PENV, "sustain"},
    {643, "penv release", "ms", 1, 20000, 50, LOG, NULL, A, G_PENV, "release"},
    {644, "penv initial", "%", -100, 100, 0, LIN, NULL, A, G_PENV, "init"},
    {645, "penv peak", "%", -100, 100, 100, LIN, NULL, A, G_PENV, "peak"},
    {646, "penv end", "%", -100, 100, 0, LIN, NULL, A, G_PENV, "end"},
    {647, "penv attack slope", "", -1, 1, 0, LIN, NULL, A, G_PENV, "a slope"},
    {648, "penv decay slope", "", -1, 1, 0, LIN, NULL, A, G_PENV, "d slope"},
    {649, "penv release slope", "", -1, 1, 0, LIN, NULL, A, G_PENV, "r slope"},
    {650, "penv loop", "", 0, 4, 0, LIST, LOOPS, A, G_PENV, "loop"},
    {651, "penv loop time", "ms", 1, 20000, 100, LOG, NULL, A, G_PENV,
     "loop t"},
    {652, "penv repeat", "", 0, N(REPEATS) - 1, 6, LIST, REPEATS, A, G_PENV,
     "repeat"},
    {660, "penv amount", "st", -48, 48, 0, LIN, NULL, A, G_PENV, "amount"},
    {661, "penv a", "", 0, 1, 1, DAW_SCALE_TOGGLE, NULL, A, G_PENV, "to A"},
    {662, "penv b", "", 0, 1, 1, DAW_SCALE_TOGGLE, NULL, A, G_PENV, "to B"},
    {663, "penv c", "", 0, 1, 1, DAW_SCALE_TOGGLE, NULL, A, G_PENV, "to C"},
    {664, "penv d", "", 0, 1, 1, DAW_SCALE_TOGGLE, NULL, A, G_PENV, "to D"},
    {670, "lfo shape", "", 0, 5, 0, LIST, LFO_SHAPES, A, G_LFO, "shape"},
    {671, "lfo rate", "Hz", 0.05f, 40, 4, LOG, NULL, A, G_LFO, "rate"},
    {672, "lfo sync", "", 0, 1, 0, DAW_SCALE_TOGGLE, NULL, A, G_LFO, "sync"},
    {673, "lfo div", "", 0, 11, 3, LIST, DIVS, A, G_LFO, "div"},
    {674, "lfo retrig", "", 0, 1, 1, DAW_SCALE_TOGGLE, NULL, A, G_LFO,
     "retrig"},
    {680, "mod1 src", "", 0, FM_SRCS - 1, 0, LIST, SRCS, A, G_MATRIX, "src 1"},
    {681, "mod1 dst", "", 0, FM_DSTS - 1, 0, LIST, DSTS, A, G_MATRIX, "dst 1"},
    {682, "mod1 amount", "", -1, 1, 0, LIN, NULL, A, G_MATRIX, "amt 1"},
    {683, "mod2 src", "", 0, FM_SRCS - 1, 0, LIST, SRCS, A, G_MATRIX, "src 2"},
    {684, "mod2 dst", "", 0, FM_DSTS - 1, 0, LIST, DSTS, A, G_MATRIX, "dst 2"},
    {685, "mod2 amount", "", -1, 1, 0, LIN, NULL, A, G_MATRIX, "amt 2"},
    {686, "mod3 src", "", 0, FM_SRCS - 1, 0, LIST, SRCS, A, G_MATRIX, "src 3"},
    {687, "mod3 dst", "", 0, FM_DSTS - 1, 0, LIST, DSTS, A, G_MATRIX, "dst 3"},
    {688, "mod3 amount", "", -1, 1, 0, LIN, NULL, A, G_MATRIX, "amt 3"},
    {689, "mod4 src", "", 0, FM_SRCS - 1, 0, LIST, SRCS, A, G_MATRIX, "src 4"},
    {690, "mod4 dst", "", 0, FM_DSTS - 1, 0, LIST, DSTS, A, G_MATRIX, "dst 4"},
    {691, "mod4 amount", "", -1, 1, 0, LIN, NULL, A, G_MATRIX, "amt 4"},
    {692, "mod5 src", "", 0, FM_SRCS - 1, 0, LIST, SRCS, A, G_MATRIX, "src 5"},
    {693, "mod5 dst", "", 0, FM_DSTS - 1, 0, LIST, DSTS, A, G_MATRIX, "dst 5"},
    {694, "mod5 amount", "", -1, 1, 0, LIN, NULL, A, G_MATRIX, "amt 5"},
    {695, "mod6 src", "", 0, FM_SRCS - 1, 0, LIST, SRCS, A, G_MATRIX, "src 6"},
    {696, "mod6 dst", "", 0, FM_DSTS - 1, 0, LIST, DSTS, A, G_MATRIX, "dst 6"},
    {697, "mod6 amount", "", -1, 1, 0, LIN, NULL, A, G_MATRIX, "amt 6"},
    {698, "mod7 src", "", 0, FM_SRCS - 1, 0, LIST, SRCS, A, G_MATRIX, "src 7"},
    {699, "mod7 dst", "", 0, FM_DSTS - 1, 0, LIST, DSTS, A, G_MATRIX, "dst 7"},
    {700, "mod7 amount", "", -1, 1, 0, LIN, NULL, A, G_MATRIX, "amt 7"},
    {701, "mod8 src", "", 0, FM_SRCS - 1, 0, LIST, SRCS, A, G_MATRIX, "src 8"},
    {702, "mod8 dst", "", 0, FM_DSTS - 1, 0, LIST, DSTS, A, G_MATRIX, "dst 8"},
    {703, "mod8 amount", "", -1, 1, 0, LIN, NULL, A, G_MATRIX, "amt 8"},
};

/* the ones that glide when they move */
int daw_fm_smoothed(uint32_t i) {
  if (i >= FM_OP1 && i < FM_PARTIALS1) {
    const int p = (int)(i - FM_OP1) % FM_P_COUNT;
    return p == FM_P_LEVEL || p == FM_P_FEEDBACK;
  }

  if (i >= FM_MOD1_SRC) {
    return (i - FM_MOD1_SRC) % 3 == 2; /* the rows' amounts */
  }

  switch (i) {
  case FM_VOLUME:
  case FM_WHEEL:
  case FM_PRESSURE:
  case FM_BEND:
  case FM_CUTOFF:
  case FM_RES:
  case FM_FILTER_ENV:
  case FM_FILTER_KEY:
  case FM_PENV_AMOUNT:
    return 1;
  default:
    return 0;
  }
}

/* --- the matrix's destinations ------------------------------------------ */

static int dst_param(int dst) {
  if (dst < 0 || dst >= FM_DSTS) {
    return -1;
  }

  if (dst >= FM_DST_AMT1) {
    return (int)daw_fm_mod_row(dst - FM_DST_AMT1) + 2;
  }

  if (dst >= FM_DST_LEVEL_A && dst < FM_DST_LEVEL_A + FM_OPS) {
    return (int)daw_fm_param(dst - FM_DST_LEVEL_A, FM_P_LEVEL);
  }

  if (dst >= FM_DST_FEEDBACK_A && dst < FM_DST_FEEDBACK_A + FM_OPS) {
    return (int)daw_fm_param(dst - FM_DST_FEEDBACK_A, FM_P_FEEDBACK);
  }

  switch (dst) {
  case FM_DST_CUTOFF:
    return FM_CUTOFF;
  case FM_DST_RES:
    return FM_RES;
  case FM_DST_FILTER_ENV:
    return FM_FILTER_ENV;
  case FM_DST_PENV:
    return FM_PENV_AMOUNT;
  case FM_DST_LFO_RATE:
    return FM_LFO_RATE;
  case FM_DST_VOLUME:
    return FM_VOLUME;
  default:
    return -1; /* pitch */
  }
}

static int dst_of(uint32_t param) {
  for (int d = 0; d < FM_DSTS; d++) {
    if (dst_param(d) == (int)param) {
      return d;
    }
  }

  return -1;
}

static double dst_travel(int dst) {
  switch (dst) {
  case FM_DST_PITCH:
    return 0.0;
  case FM_DST_CUTOFF:
    return 60.0 / 12.0 / OCT_CUTOFF;
  default:
    return dst >= 0 && dst < FM_DSTS ? 1.0 : 0.0;
  }
}

static int src_bipolar(int src) {
  return src == FM_SRC_LFO || src == FM_SRC_PENV || src == FM_SRC_KEY;
}

/* --- the type ---------------------------------------------------------- */

static int fm_midi_param(const DAW_DEVICE_TYPE *type, uint32_t controller) {
  (void)type;
  switch (controller) {
  case 1:
    return FM_WHEEL;
  case DAW_CTL_PRESSURE:
    return FM_PRESSURE;
  case DAW_CTL_BEND:
    return FM_BEND;
  default:
    return -1;
  }
}

static const DAW_MOD_MATRIX MATRIX = {
    .group = G_MATRIX,
    .rows = FM_MOD_ROWS,
    .row = daw_fm_mod_row,
    .dst_of = dst_of,
    .dst_param = dst_param,
    .travel = dst_travel,
    .bipolar = src_bipolar,
    .sources = {{G_LFO, FM_SRC_LFO, FM_LFO_SHAPE, FM_LFO_SHAPE, -1, -1},
                {G_FENV, FM_SRC_FENV, -1, FM_FENV, -1, -1},
                {G_PENV, FM_SRC_PENV, -1, FM_PENV, -1, -1}},
    .n_sources = 3,
};

/* the panel's pictures (d8d): the algorithm in Voice, each operator's
 * wave and envelope in theirs (the filter's and the pitch envelope are
 * the matrix's sources: drawn as those) */
static const DAW_PICTURE PICTURES[] = {
    {G_VOICE, DAW_PICTURE_ALGORITHM, 0, 0, NULL, 0, 0, 0},
    {G_OSC + 0, DAW_PICTURE_WAVE, 0, 0, NULL, 0, 0, 0},
    {G_ENV + 0, DAW_PICTURE_ENVELOPE, 0, 0, NULL, 0, 0, 0},
    {G_OSC + 1, DAW_PICTURE_WAVE, 1, 0, NULL, 0, 0, 0},
    {G_ENV + 1, DAW_PICTURE_ENVELOPE, 1, 0, NULL, 0, 0, 0},
    {G_OSC + 2, DAW_PICTURE_WAVE, 2, 0, NULL, 0, 0, 0},
    {G_ENV + 2, DAW_PICTURE_ENVELOPE, 2, 0, NULL, 0, 0, 0},
    {G_OSC + 3, DAW_PICTURE_WAVE, 3, 0, NULL, 0, 0, 0},
    {G_ENV + 3, DAW_PICTURE_ENVELOPE, 3, 0, NULL, 0, 0, 0},
};

/* a matrix row takes its modulation from source src */
static int src_used(const float *params, int src) {
  for (int r = 0; r < FM_MOD_ROWS; r++) {
    if ((int)params[daw_fm_mod_row(r)] == src) {
      return 1;
    }
  }

  return 0;
}

/* what a new instance starts folded (decided, session 37): the
 * sections its sound leaves unused -- a silent operator and its
 * envelope, the filter while off, the envelopes and the LFO nothing
 * takes */
static uint32_t fm_folded(const float *params) {
  uint32_t groups = 0;
  for (int k = 0; k < FM_OPS; k++) {
    if (params[daw_fm_param(k, FM_P_LEVEL)] <=
        daw_fm_params[daw_fm_param(k, FM_P_LEVEL)].min) {
      groups |= 1u << (G_OSC + k) | 1u << (G_ENV + k);
    }
  }

  if (params[FM_FILTER_ON] < 0.5f) {
    groups |= 1u << G_FILTER;
    groups |= src_used(params, FM_SRC_FENV) ? 0 : 1u << G_FENV;
  }

  if (params[FM_PENV_AMOUNT] == 0.0f && !src_used(params, FM_SRC_PENV)) {
    groups |= 1u << G_PENV;
  }

  if (!src_used(params, FM_SRC_LFO)) {
    groups |= 1u << G_LFO;
  }

  return groups;
}

const DAW_DEVICE_TYPE daw_fm_type = {
    .id = "daw.fm",
    .name = "FM",
    .role = DAW_ROLE_INSTRUMENT,
    .n_params = FM_PARAMS,
    .params = daw_fm_params,
    .size = daw_fm_size,
    .init = daw_fm_init,
    .set_param = daw_fm_set,
    .process = daw_fm_process,
    .tail = daw_fm_tail,
    .groups = daw_fm_groups,
    .n_groups = G_COUNT,
    .midi_param = fm_midi_param,
    .matrix = &MATRIX,
    .pictures = PICTURES,
    .n_pictures = N(PICTURES),
    .folded = fm_folded,
};
