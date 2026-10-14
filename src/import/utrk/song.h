#ifndef UTRACKER_SONG_H
#define UTRACKER_SONG_H

#include "fx.h"
#include <stdint.h>

/* docs/history/utracker-v1.md §3.3/§3.7: the song, and the text file it
 * is stored as.
 *
 * Standalone and host-portable on the same terms as user/utone/osc.h --
 * caller-owned buffers, no uOS headers, <stdint.h> only. That is what
 * lets tools/utracker_host_test.c parse, write and re-parse a real
 * project file natively, with a debugger, before any of it runs inside
 * QEMU. Parsing is the half most likely to be wrong and the half least
 * pleasant to debug over a serial line.
 *
 * TIME IS TICKS, NOT ROWS. An event carries an absolute tick within its
 * pattern; `rows` is how the editor draws a grid over that, and
 * `ticks_per_beat` sets the resolution. A row-indexed model would have
 * to invent a mapping in both directions the moment anything wants MIDI
 * import (utracker-v1.md §4.5a), and tempo would be baked into the
 * event stream rather than being a rendering decision. */

#define UTRK_MAX_LANES 8
#define UTRK_MAX_PATTERNS 16
#define UTRK_MAX_EVENTS 512
#define UTRK_MAX_ORDER 64
#define UTRK_NAME_MAX 24

/* A note is a MIDI note number: 60 is middle C, written "C-4" the way
 * every tracker since Amiga days writes it. 0 is not a note -- it means
 * "no event here" -- and UTRK_NOTE_OFF is a real event that silences
 * the lane, which is a different thing from an empty cell. */
#define UTRK_NOTE_NONE 0
#define UTRK_NOTE_OFF 255

/* The playable range is C-0 through B-9. Not an arbitrary cut: the name
 * is three characters with one digit for the octave, so MIDI 0..11
 * (octave -1) has no spelling in this notation and would not survive a
 * write/re-read. Restricting the model to what the format can express
 * is the difference between a round trip and a silent transposition --
 * the host test walks all 108 of them. */
#define UTRK_NOTE_MIN 12
#define UTRK_NOTE_MAX 119

typedef enum {
    UTRK_SRC_OSC = 0, /* an oscillator from user/utone/osc.c */
    UTRK_SRC_SAMPLE,  /* a µFS path, loaded whole -- not in v1 */
} UTRK_SOURCE_KIND;

typedef struct {
    uint8_t lane;
    uint8_t note;   /* MIDI number, or UTRK_NOTE_OFF */
    uint8_t volume; /* 0..100 */
    uint8_t reserved;
    uint32_t tick; /* absolute within the pattern */
} UTRK_EVENT;

/* Longest sample path a lane may name. Absolute µFS paths, no
 * project-relative resolution and no search path (§3.4): a path that
 * resolves or does not. */
#define UTRK_PATH_MAX 96

/* One effect slot as the file stores it: which plugin, and the
 * parameter values in that plugin's own declared order. Values, not
 * name/value pairs -- the plugin's UTRK_PARAM_INFO table already names
 * them, and storing the names again is how the two get to disagree. */
typedef struct {
    char name[UTRK_FX_NAME_MAX];
    int32_t param[UTRK_MAX_FX_PARAMS];
} UTRK_FX_SLOT;

typedef struct {
    char name[UTRK_NAME_MAX];
    UTRK_SOURCE_KIND source;
    uint32_t waveform;   /* UTONE_WAVEFORM when source is UTRK_SRC_OSC */
    uint32_t gain_milli; /* 0..1000, the lane's own level */
    int muted;

    /* The lane's effect chain, in order. An empty `name` is an empty
     * slot; slots are not compacted, so `fx 0 2 svf` stays in slot 2
     * whether or not slots 0 and 1 are filled -- an editor that
     * renumbered them under the user would move every automation
     * target with them. */
    UTRK_FX_SLOT fx[UTRK_MAX_FX];

    /* UTRK_SRC_SAMPLE only. `sample` being non-empty is what makes a
     * lane a sampler lane -- `source` is derived from it at parse time
     * rather than being a separate thing a file could disagree with
     * itself about. */
    char sample[UTRK_PATH_MAX];
    uint8_t root_note; /* the note at which the sample plays unpitched */
    uint8_t loop;      /* 1 = loop the whole sample, 0 = one-shot */
} UTRK_LANE;

/* docs/history/utracker-v1.md §3.5: one automated parameter, as a list
 * of breakpoints in tick order.
 *
 * Evaluated at BLOCK boundaries, not per sample. At the 48-frame
 * default that is 1 ms, which is inaudible for everything except a
 * per-sample-modulated cutoff -- and anything that genuinely needs that
 * gets it inside a plugin, where an LFO is a parameter rather than an
 * automation lane. Keeping it at block rate is what keeps automation
 * entirely off the hot path. */
#define UTRK_MAX_AUTO 4        /* automated parameters per pattern */
#define UTRK_MAX_AUTO_POINTS 16

/* `fx_slot == UTRK_AUTO_LANE_GAIN` targets the lane's own gain rather
 * than a plugin parameter -- the one lane property worth automating
 * that is not in a plugin. */
#define UTRK_AUTO_LANE_GAIN 0xFFu

typedef struct {
    uint32_t tick;
    int32_t value;
} UTRK_AUTO_POINT;

typedef struct {
    uint8_t lane;
    uint8_t fx_slot;
    uint8_t param;
    uint8_t point_count;
    UTRK_AUTO_POINT point[UTRK_MAX_AUTO_POINTS];
} UTRK_AUTOMATION;

typedef struct {
    uint32_t rows;
    uint32_t event_count;
    UTRK_EVENT events[UTRK_MAX_EVENTS];
    uint32_t auto_count;
    UTRK_AUTOMATION autos[UTRK_MAX_AUTO];
} UTRK_PATTERN;

typedef struct {
    uint32_t bpm;
    uint32_t ticks_per_beat;
    uint32_t rows_per_beat;
    uint32_t lane_count;
    uint32_t pattern_count;
    uint32_t order_count;
    UTRK_LANE lane[UTRK_MAX_LANES];
    UTRK_PATTERN pattern[UTRK_MAX_PATTERNS];
    uint8_t order[UTRK_MAX_ORDER];
} UTRK_SONG;

/* An empty song at 120 BPM with one sine lane -- what "new project"
 * means, and what the parser starts from so a file may omit anything it
 * does not care about. */
void utrk_song_init(UTRK_SONG *s);

/* Ticks per row, from `ticks_per_beat / rows_per_beat`. One place,
 * because getting it wrong makes a song play at the wrong tempo rather
 * than failing. */
uint32_t utrk_ticks_per_row(const UTRK_SONG *s);

/* Frames per tick in Q16 fixed point. Q16 and not a float: a BPM that
 * does not divide evenly (which is most of them) leaves a remainder
 * that has to be carried across ticks rather than rounded away each
 * time, or a four-minute song ends up seconds off. */
uint32_t utrk_frames_per_tick_q16(const UTRK_SONG *s, uint32_t sample_rate);

/* Hz for a MIDI note, in millihertz, so it feeds
 * UTONE_OSC.freq_millihz directly. A4 (69) is 440.000 Hz. */
uint32_t utrk_note_millihz(uint8_t note);

/* 2^(semitones/12) in Q32 -- the playback-rate ratio for transposing a
 * sample by `semitones`, positive or negative.
 *
 * Not derived by dividing two utrk_note_millihz() results, which is the
 * obvious way and is wrong in a way that matters: those are truncated
 * to whole millihertz, so an octave comes out as 130812/261625 rather
 * than exactly a half, and every octave compounds the error. Going
 * straight to the semitone table makes an octave an exact shift and
 * leaves exactly one rounding, in the table itself. */
uint64_t utrk_pitch_ratio_q32(int semitones);

/* "C-4" / "F#3" / "off" <-> note number. Returns UTRK_NOTE_NONE if the
 * text is not a note. `out` needs 4 bytes. */
uint8_t utrk_note_parse(const char *text);
void utrk_note_name(uint8_t note, char *out);

/* Parses a project file out of `text` (NUL-terminated, modified never).
 * Returns 1 on success. On failure returns 0 and writes a one-line
 * reason into `err` -- shown verbatim, the same contract fquery's
 * parser has, because "it didn't load" with no line number is the
 * least useful thing a tool can say about a text file. */
int utrk_song_parse(UTRK_SONG *s, const char *text, char *err, uint32_t err_max);

/* Writes `s` back out. Returns the number of bytes written (excluding
 * the NUL), or 0 if `max` was too small. Round-trip stable: parsing the
 * output must produce an identical UTRK_SONG, which is what
 * tools/utracker_host_test.c actually asserts. */
uint32_t utrk_song_write(const UTRK_SONG *s, char *out, uint32_t max);

/* Adds/replaces the event at (pattern, lane, tick). A note of
 * UTRK_NOTE_NONE removes it. Returns 1, or 0 if the pattern is full.
 * Events stay sorted by tick, then lane -- the engine walks them in
 * order and a sort at playback time would be a per-block cost for
 * something an edit can maintain for free. */
int utrk_song_set_event(UTRK_SONG *s, uint32_t pattern, uint8_t lane, uint32_t tick,
                        uint8_t note, uint8_t volume);

/* The automated value at `tick`, linearly interpolated between the two
 * surrounding breakpoints. Before the first point it holds the first
 * value and after the last it holds the last -- an automation lane
 * states what a parameter IS over its span, not how it changes, so
 * there is no "unset" to fall back to. */
int32_t utrk_auto_value(const UTRK_AUTOMATION *a, uint32_t tick);

#endif /* UTRACKER_SONG_H */
