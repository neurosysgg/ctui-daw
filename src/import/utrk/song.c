#include "song.h"

/* No libc: this file is compiled both into the guest (against uOS's own
 * freestanding libc) and natively by tools/utracker_host_test.c, and
 * the only way one source satisfies both is to reach for nothing. Same
 * discipline as user/utone/osc.c. */

static int is_space(char c) { return c == ' ' || c == '\t' || c == '\r'; }
static int is_digit(char c) { return c >= '0' && c <= '9'; }

static uint32_t str_len(const char *s) {
    uint32_t n = 0;
    while (s[n]) {
        n++;
    }
    return n;
}

static int str_eq_n(const char *a, const char *b, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) {
        if (a[i] != b[i]) {
            return 0;
        }
    }
    return 1;
}

static void copy_bounded(char *dst, const char *src, uint32_t n, uint32_t max) {
    uint32_t i = 0;
    for (; i < n && i + 1 < max; i++) {
        dst[i] = src[i];
    }
    dst[i] = '\0';
}

static uint32_t parse_u32(const char *s, uint32_t len, uint32_t fallback) {
    if (len == 0) {
        return fallback;
    }
    uint32_t v = 0;
    for (uint32_t i = 0; i < len; i++) {
        if (!is_digit(s[i])) {
            return fallback;
        }
        v = v * 10 + (uint32_t)(s[i] - '0');
    }
    return v;
}

/* Appends a decimal number. Every writer below goes through this rather
 * than a snprintf that does not exist on both sides of the build. */
static uint32_t put_u32(char *out, uint32_t max, uint32_t pos, uint32_t v) {
    char tmp[12];
    int n = 0;
    if (v == 0) {
        tmp[n++] = '0';
    }
    while (v > 0) {
        tmp[n++] = (char)('0' + (v % 10));
        v /= 10;
    }
    while (n > 0 && pos + 1 < max) {
        out[pos++] = tmp[--n];
    }
    return pos;
}

static uint32_t put_str(char *out, uint32_t max, uint32_t pos, const char *s) {
    while (*s && pos + 1 < max) {
        out[pos++] = *s++;
    }
    return pos;
}

/* --- notes --- */

static const char NOTE_LETTER[12] = {'C', 'C', 'D', 'D', 'E', 'F', 'F', 'G', 'G', 'A', 'A', 'B'};
static const char NOTE_SHARP[12] = {'-', '#', '-', '#', '-', '-', '#', '-', '#', '-', '#', '-'};

void utrk_note_name(uint8_t note, char *out) {
    if (note < UTRK_NOTE_MIN || (note > UTRK_NOTE_MAX && note != UTRK_NOTE_OFF)) {
        note = UTRK_NOTE_NONE;
    }
    if (note == UTRK_NOTE_NONE) {
        out[0] = '.';
        out[1] = '.';
        out[2] = '.';
        out[3] = '\0';
        return;
    }
    if (note == UTRK_NOTE_OFF) {
        out[0] = 'o';
        out[1] = 'f';
        out[2] = 'f';
        out[3] = '\0';
        return;
    }
    /* MIDI 60 is C4 here (the "middle C is C4" convention, which is
     * what a tracker's own display uses -- not the C3 variant some DAWs
     * show, and worth naming because the two differ by an octave and
     * nothing about a wrong octave looks like a bug). */
    uint8_t pc = (uint8_t)(note % 12);
    int octave = (int)(note / 12) - 1;
    out[0] = NOTE_LETTER[pc];
    out[1] = NOTE_SHARP[pc];
    out[2] = (char)('0' + octave);
    out[3] = '\0';
}

uint8_t utrk_note_parse(const char *text) {
    if (text[0] == 'o' && text[1] == 'f' && text[2] == 'f') {
        return UTRK_NOTE_OFF;
    }
    if (text[0] == '.' || text[0] == '\0') {
        return UTRK_NOTE_NONE;
    }
    int pc = -1;
    for (int i = 0; i < 12; i++) {
        if (NOTE_LETTER[i] == text[0] && NOTE_SHARP[i] == text[1]) {
            pc = i;
            break;
        }
    }
    if (pc < 0 || !is_digit(text[2])) {
        return UTRK_NOTE_NONE;
    }
    int octave = text[2] - '0';
    int n = (octave + 1) * 12 + pc;
    if (n < UTRK_NOTE_MIN || n > UTRK_NOTE_MAX) {
        return UTRK_NOTE_NONE;
    }
    return (uint8_t)n;
}

/* 2^(n/12) as a rational, evaluated in integer arithmetic. A table
 * rather than powf() because this file has no libm on either side of
 * the build, and because a table of twelve is exact where twelve
 * successive multiplications drift. Values are (2^(k/12)) * 2^20,
 * k = 0..11. */
static const uint64_t SEMITONE_Q20[12] = {
    1048576, 1110928, 1176987, 1246974, 1321123, 1399681,
    1482910, 1571089, 1664511, 1763488, 1868350, 1979448,
};

/* MIDI 0 (C-1) in MICROhertz: 440 / 2^(69/12) = 8.175798915... Hz.
 * Microhertz and not millihertz because the octave shift below
 * multiplies whatever rounding error is here by up to 512, and three
 * spare digits is what keeps the top octave inside a thousandth of a
 * cent. */
#define UTRK_C_MINUS1_UHZ 8175799ull

uint64_t utrk_pitch_ratio_q32(int semitones) {
    /* Floor division, not C's truncation-toward-zero: -1 semitone has
     * to land on octave -1, pitch class 11, and -1/12 == 0 in C. Getting
     * this wrong makes every downward transposition an octave too high
     * for eleven of every twelve notes. */
    int oct = semitones / 12;
    int pc = semitones % 12;
    if (pc < 0) {
        pc += 12;
        oct -= 1;
    }

    uint64_t ratio = SEMITONE_Q20[pc] << 12; /* Q20 -> Q32 */
    if (oct > 0) {
        if (oct > 20) {
            oct = 20;
        }
        ratio <<= oct;
    } else if (oct < 0) {
        int down = -oct;
        if (down > 40) {
            down = 40;
        }
        ratio >>= down;
    }
    return ratio;
}

uint32_t utrk_note_millihz(uint8_t note) {
    if (note < UTRK_NOTE_MIN || note > UTRK_NOTE_MAX) {
        return 0;
    }
    /* Take the octave and the semitone apart rather than raising 2 to a
     * twelfth power: the octave is an exact shift, so only the semitone
     * carries any error at all, and it comes from one table lookup
     * instead of eleven successive multiplications that would compound.
     * tools/utracker_host_test.c checks the whole range against the
     * host's real pow() -- worst case 0.0006 cents. */
    uint32_t octave = (uint32_t)(note / 12);
    uint32_t pc = (uint32_t)(note % 12);
    uint64_t v = (UTRK_C_MINUS1_UHZ * SEMITONE_Q20[pc]) >> 20;
    v <<= octave;
    return (uint32_t)(v / 1000ull);
}

/* --- song --- */

void utrk_song_init(UTRK_SONG *s) {
    for (uint32_t i = 0; i < sizeof(UTRK_SONG); i++) {
        ((char *)s)[i] = 0;
    }
    s->bpm = 120;
    s->ticks_per_beat = 24;
    s->rows_per_beat = 4;
    s->lane_count = 1;
    s->pattern_count = 1;
    s->order_count = 1;
    s->lane[0].source = UTRK_SRC_OSC;
    s->lane[0].gain_milli = 1000;
    copy_bounded(s->lane[0].name, "lane1", 5, UTRK_NAME_MAX);
    s->pattern[0].rows = 16;
}

uint32_t utrk_ticks_per_row(const UTRK_SONG *s) {
    if (s->rows_per_beat == 0) {
        return 1;
    }
    uint32_t t = s->ticks_per_beat / s->rows_per_beat;
    return t == 0 ? 1 : t;
}

uint32_t utrk_frames_per_tick_q16(const UTRK_SONG *s, uint32_t sample_rate) {
    if (s->bpm == 0 || s->ticks_per_beat == 0) {
        return 0;
    }
    /* frames_per_tick = 60 * rate / (bpm * ticks_per_beat), in Q16. The
     * numerator is built at full 64-bit width before the divide so the
     * shift does not lose the fraction the carry depends on. */
    uint64_t num = 60ull * (uint64_t)sample_rate << 16;
    uint64_t den = (uint64_t)s->bpm * (uint64_t)s->ticks_per_beat;
    return (uint32_t)(num / den);
}

int32_t utrk_auto_value(const UTRK_AUTOMATION *a, uint32_t tick) {
    if (a->point_count == 0) {
        return 0;
    }
    if (tick <= a->point[0].tick) {
        return a->point[0].value;
    }
    for (uint32_t i = 1; i < a->point_count; i++) {
        if (tick <= a->point[i].tick) {
            const UTRK_AUTO_POINT *p0 = &a->point[i - 1];
            const UTRK_AUTO_POINT *p1 = &a->point[i];
            uint32_t span = p1->tick - p0->tick;
            if (span == 0) {
                return p1->value;
            }
            /* Integer interpolation, in int64 so a wide span times a
             * large value cannot wrap: a cutoff sweeping 20 -> 18000
             * over 1536 ticks is 27 million before the divide, which
             * fits int32 -- but a parameter with a bigger range would
             * not, and the failure would be a sweep that jumped
             * backwards partway through. */
            int64_t d = (int64_t)(p1->value - p0->value);
            int64_t at = (int64_t)(tick - p0->tick);
            return (int32_t)(p0->value + d * at / (int64_t)span);
        }
    }
    return a->point[a->point_count - 1].value;
}

int utrk_song_set_event(UTRK_SONG *s, uint32_t pattern, uint8_t lane, uint32_t tick,
                        uint8_t note, uint8_t volume) {
    if (pattern >= s->pattern_count || lane >= s->lane_count) {
        return 0;
    }
    UTRK_PATTERN *p = &s->pattern[pattern];

    for (uint32_t i = 0; i < p->event_count; i++) {
        if (p->events[i].lane == lane && p->events[i].tick == tick) {
            if (note == UTRK_NOTE_NONE) {
                for (uint32_t j = i; j + 1 < p->event_count; j++) {
                    p->events[j] = p->events[j + 1];
                }
                p->event_count--;
            } else {
                p->events[i].note = note;
                p->events[i].volume = volume;
            }
            return 1;
        }
    }
    if (note == UTRK_NOTE_NONE) {
        return 1; /* removing something that was not there is not an error */
    }
    if (p->event_count >= UTRK_MAX_EVENTS) {
        return 0;
    }

    /* Insert in (tick, lane) order. The engine walks events forward
     * against a rising playhead, so sorted-on-edit costs one memmove of
     * a small array and saves a sort per playback. */
    uint32_t at = p->event_count;
    for (uint32_t i = 0; i < p->event_count; i++) {
        if (p->events[i].tick > tick ||
            (p->events[i].tick == tick && p->events[i].lane > lane)) {
            at = i;
            break;
        }
    }
    for (uint32_t j = p->event_count; j > at; j--) {
        p->events[j] = p->events[j - 1];
    }
    p->events[at].lane = lane;
    p->events[at].tick = tick;
    p->events[at].note = note;
    p->events[at].volume = volume;
    p->events[at].reserved = 0;
    p->event_count++;
    return 1;
}

/* --- the text format --- */

typedef struct {
    const char *p;
    uint32_t len;
} TOKEN;

/* Splits `line` into at most `max` whitespace-separated tokens.
 * Returns the count, and sets `*overflow` if the line had MORE than
 * `max` -- which the caller must treat as an error.
 *
 * That flag is the whole point. This used to just stop at `max` and
 * return, which silently dropped the tail of any long line: an `order`
 * of eight patterns parsed as seven and the song was a bar short, with
 * nothing anywhere saying so. Truncating input quietly is the failure
 * mode this codebase's own boundary rule exists to prevent -- reject
 * and report, never accept-and-mangle. */
static uint32_t tokenize(const char *line, uint32_t line_len, TOKEN *out, uint32_t max,
                         int *overflow) {
    uint32_t n = 0, i = 0;
    *overflow = 0;
    for (;;) {
        while (i < line_len && is_space(line[i])) {
            i++;
        }
        if (i >= line_len) {
            break;
        }
        if (n >= max) {
            *overflow = 1;
            break;
        }
        out[n].p = line + i;
        uint32_t start = i;
        while (i < line_len && !is_space(line[i])) {
            i++;
        }
        out[n].len = i - start;
        n++;
    }
    return n;
}

static int tok_is(const TOKEN *t, const char *word) {
    uint32_t n = str_len(word);
    return t->len == n && str_eq_n(t->p, word, n);
}

/* `key=value` -- returns the value's start/len, or 0 if the token is
 * not that key. Attribute-style rather than positional so a line can
 * grow a field without invalidating every file written before it. */
static int tok_kv(const TOKEN *t, const char *key, const char **val, uint32_t *val_len) {
    uint32_t k = str_len(key);
    if (t->len < k + 1 || !str_eq_n(t->p, key, k) || t->p[k] != '=') {
        return 0;
    }
    *val = t->p + k + 1;
    *val_len = t->len - k - 1;
    return 1;
}

static void fail(char *err, uint32_t err_max, const char *what, uint32_t line_no) {
    uint32_t pos = 0;
    pos = put_str(err, err_max, pos, "line ");
    pos = put_u32(err, err_max, pos, line_no);
    pos = put_str(err, err_max, pos, ": ");
    pos = put_str(err, err_max, pos, what);
    if (pos < err_max) {
        err[pos] = '\0';
    }
}

static const char *WAVE_NAME[5] = {"sine", "square", "saw", "triangle", "noise"};

static uint32_t wave_by_name(const char *s, uint32_t len) {
    for (uint32_t i = 0; i < 5; i++) {
        uint32_t n = str_len(WAVE_NAME[i]);
        if (n == len && str_eq_n(s, WAVE_NAME[i], n)) {
            return i;
        }
    }
    return 0;
}

int utrk_song_parse(UTRK_SONG *s, const char *text, char *err, uint32_t err_max) {
    utrk_song_init(s);
    /* init() seeds a one-lane, one-pattern song so a minimal file
     * parses; a file that declares its own replaces those wholesale
     * rather than adding to them. */
    int saw_lane = 0, saw_pattern = 0, saw_order = 0;
    s->lane_count = 0;
    s->pattern_count = 0;
    s->order_count = 0;

    uint32_t line_no = 0, i = 0;
    while (text[i]) {
        uint32_t start = i;
        while (text[i] && text[i] != '\n') {
            i++;
        }
        uint32_t line_len = i - start;
        const char *line = text + start;
        if (text[i] == '\n') {
            i++;
        }
        line_no++;

        /* 32, not 8. An `auto` line is three tokens plus up to
         * UTRK_MAX_AUTO_POINTS breakpoints, and an `order` can name
         * many patterns -- both were being cut off at eight. Sized for
         * the longest legal line rather than for the shortest, and
         * bounded because this is a stack array in a program whose
         * spawned stack is one page. A line past it is an error, not a
         * truncation; `order` may be repeated across lines, and the
         * writer below splits long ones for exactly that reason. */
        TOKEN t[32];
        int overflow = 0;
        uint32_t nt = tokenize(line, line_len, t, 32, &overflow);
        if (overflow) {
            fail(err, err_max, "too many values on one line (split it)", line_no);
            return 0;
        }
        if (nt == 0 || t[0].p[0] == '#') {
            continue;
        }

        if (tok_is(&t[0], "utracker")) {
            if (nt < 2 || parse_u32(t[1].p, t[1].len, 0) != 1) {
                fail(err, err_max, "unsupported utracker file version", line_no);
                return 0;
            }
        } else if (tok_is(&t[0], "bpm") && nt >= 2) {
            s->bpm = parse_u32(t[1].p, t[1].len, 120);
            if (s->bpm < 20 || s->bpm > 400) {
                fail(err, err_max, "bpm out of range (20..400)", line_no);
                return 0;
            }
        } else if (tok_is(&t[0], "ticks_per_beat") && nt >= 2) {
            s->ticks_per_beat = parse_u32(t[1].p, t[1].len, 24);
        } else if (tok_is(&t[0], "rows_per_beat") && nt >= 2) {
            s->rows_per_beat = parse_u32(t[1].p, t[1].len, 4);
        } else if (tok_is(&t[0], "lane")) {
            if (s->lane_count >= UTRK_MAX_LANES) {
                fail(err, err_max, "too many lanes", line_no);
                return 0;
            }
            UTRK_LANE *l = &s->lane[s->lane_count];
            l->source = UTRK_SRC_OSC;
            l->gain_milli = 1000;
            /* C-4 unless the file says otherwise: middle C is where a
             * sampler's "unpitched" has to sit for a tracker's note
             * column to read the way anyone expects. */
            l->root_note = 60;
            copy_bounded(l->name, "lane", 4, UTRK_NAME_MAX);
            for (uint32_t k = 2; k < nt; k++) {
                const char *v;
                uint32_t vl;
                if (tok_kv(&t[k], "name", &v, &vl)) {
                    copy_bounded(l->name, v, vl, UTRK_NAME_MAX);
                } else if (tok_kv(&t[k], "wave", &v, &vl)) {
                    l->waveform = wave_by_name(v, vl);
                } else if (tok_kv(&t[k], "gain", &v, &vl)) {
                    l->gain_milli = parse_u32(v, vl, 1000);
                    if (l->gain_milli > 1000) {
                        l->gain_milli = 1000;
                    }
                } else if (tok_kv(&t[k], "mute", &v, &vl)) {
                    l->muted = (vl == 1 && v[0] == '1');
                } else if (tok_kv(&t[k], "sample", &v, &vl)) {
                    copy_bounded(l->sample, v, vl, UTRK_PATH_MAX);
                    l->source = UTRK_SRC_SAMPLE;
                } else if (tok_kv(&t[k], "root", &v, &vl)) {
                    char nb[8];
                    copy_bounded(nb, v, vl, sizeof(nb));
                    uint8_t n = utrk_note_parse(nb);
                    if (n != UTRK_NOTE_NONE && n != UTRK_NOTE_OFF) {
                        l->root_note = n;
                    }
                } else if (tok_kv(&t[k], "loop", &v, &vl)) {
                    l->loop = (vl == 2 && v[0] == 'o' && v[1] == 'n');
                }
            }
            s->lane_count++;
            saw_lane = 1;
        } else if (tok_is(&t[0], "pattern")) {
            if (s->pattern_count >= UTRK_MAX_PATTERNS) {
                fail(err, err_max, "too many patterns", line_no);
                return 0;
            }
            UTRK_PATTERN *p = &s->pattern[s->pattern_count];
            p->rows = 16;
            p->event_count = 0;
            for (uint32_t k = 2; k < nt; k++) {
                const char *v;
                uint32_t vl;
                if (tok_kv(&t[k], "rows", &v, &vl)) {
                    p->rows = parse_u32(v, vl, 16);
                }
            }
            s->pattern_count++;
            saw_pattern = 1;
        } else if (tok_is(&t[0], "ev")) {
            if (!saw_pattern) {
                fail(err, err_max, "event before any pattern", line_no);
                return 0;
            }
            if (nt < 4) {
                fail(err, err_max, "ev needs <lane> <tick> <note> [volume]", line_no);
                return 0;
            }
            uint32_t lane = parse_u32(t[1].p, t[1].len, 0);
            uint32_t tick = parse_u32(t[2].p, t[2].len, 0);
            char note_buf[8];
            copy_bounded(note_buf, t[3].p, t[3].len, sizeof(note_buf));
            uint8_t note = utrk_note_parse(note_buf);
            if (note == UTRK_NOTE_NONE) {
                fail(err, err_max, "unrecognized note", line_no);
                return 0;
            }
            uint32_t vol = nt >= 5 ? parse_u32(t[4].p, t[4].len, 100) : 100;
            if (vol > 100) {
                vol = 100;
            }
            if (lane >= s->lane_count) {
                fail(err, err_max, "event names a lane that was never declared", line_no);
                return 0;
            }
            if (!utrk_song_set_event(s, s->pattern_count - 1, (uint8_t)lane, tick, note,
                                     (uint8_t)vol)) {
                fail(err, err_max, "pattern is full", line_no);
                return 0;
            }
        } else if (tok_is(&t[0], "auto")) {
            if (!saw_pattern) {
                fail(err, err_max, "automation before any pattern", line_no);
                return 0;
            }
            if (nt < 4) {
                fail(err, err_max,
                     "auto needs <lane> <target> <tick>:<value> ...", line_no);
                return 0;
            }
            UTRK_PATTERN *p = &s->pattern[s->pattern_count - 1];
            if (p->auto_count >= UTRK_MAX_AUTO) {
                fail(err, err_max, "too many automated parameters in one pattern",
                     line_no);
                return 0;
            }
            uint32_t lane = parse_u32(t[1].p, t[1].len, 0);
            if (lane >= s->lane_count) {
                fail(err, err_max, "auto names a lane that was never declared", line_no);
                return 0;
            }

            /* The target: "gain", or "fx:<slot>:<param>". Resolved
             * against the plugin actually in that slot, so a target
             * naming a parameter the effect does not have is an error
             * at load rather than an automation lane that silently
             * moves nothing. */
            UTRK_AUTOMATION *a = &p->autos[p->auto_count];
            a->lane = (uint8_t)lane;
            a->point_count = 0;
            if (t[2].len == 4 && str_eq_n(t[2].p, "gain", 4)) {
                a->fx_slot = UTRK_AUTO_LANE_GAIN;
                a->param = 0;
            } else if (t[2].len > 3 && str_eq_n(t[2].p, "fx:", 3)) {
                uint32_t c1 = 3;
                while (c1 < t[2].len && t[2].p[c1] != ':') {
                    c1++;
                }
                if (c1 >= t[2].len) {
                    fail(err, err_max, "auto target is fx:<slot>:<param>", line_no);
                    return 0;
                }
                uint32_t slot = parse_u32(t[2].p + 3, c1 - 3, UTRK_MAX_FX);
                if (slot >= UTRK_MAX_FX || !s->lane[lane].fx[slot].name[0]) {
                    fail(err, err_max, "auto targets an empty fx slot", line_no);
                    return 0;
                }
                const UTRK_PLUGIN *plug = utrk_fx_find(s->lane[lane].fx[slot].name);
                int pi = utrk_fx_param_index(plug, t[2].p + c1 + 1,
                                             t[2].len - c1 - 1);
                if (pi < 0) {
                    fail(err, err_max, "that effect has no such parameter", line_no);
                    return 0;
                }
                a->fx_slot = (uint8_t)slot;
                a->param = (uint8_t)pi;
            } else {
                fail(err, err_max, "auto target is \"gain\" or fx:<slot>:<param>",
                     line_no);
                return 0;
            }

            for (uint32_t k = 3; k < nt; k++) {
                if (a->point_count >= UTRK_MAX_AUTO_POINTS) {
                    fail(err, err_max, "too many breakpoints", line_no);
                    return 0;
                }
                uint32_t colon = 0;
                while (colon < t[k].len && t[k].p[colon] != ':') {
                    colon++;
                }
                if (colon == t[k].len) {
                    fail(err, err_max, "a breakpoint is <tick>:<value>", line_no);
                    return 0;
                }
                UTRK_AUTO_POINT *pt = &a->point[a->point_count];
                pt->tick = parse_u32(t[k].p, colon, 0);
                int neg = (colon + 1 < t[k].len && t[k].p[colon + 1] == '-');
                uint32_t vs = colon + 1 + (neg ? 1u : 0u);
                int32_t v = (int32_t)parse_u32(t[k].p + vs, t[k].len - vs, 0);
                pt->value = neg ? -v : v;
                if (a->point_count > 0 && pt->tick < a->point[a->point_count - 1].tick) {
                    /* Rejected rather than sorted: utrk_auto_value()
                     * walks these in order, and a file that lists them
                     * out of order is far more likely to be a typo than
                     * an intention. */
                    fail(err, err_max, "breakpoints must be in tick order", line_no);
                    return 0;
                }
                a->point_count++;
            }
            if (a->point_count == 0) {
                fail(err, err_max, "an automation lane needs at least one breakpoint",
                     line_no);
                return 0;
            }
            p->auto_count++;
        } else if (tok_is(&t[0], "fx")) {
            if (nt < 4) {
                fail(err, err_max, "fx needs <lane> <slot> <plugin> [param=value]",
                     line_no);
                return 0;
            }
            uint32_t lane = parse_u32(t[1].p, t[1].len, 0);
            uint32_t slot = parse_u32(t[2].p, t[2].len, 0);
            if (lane >= s->lane_count) {
                fail(err, err_max, "fx names a lane that was never declared", line_no);
                return 0;
            }
            if (slot >= UTRK_MAX_FX) {
                fail(err, err_max, "fx slot out of range", line_no);
                return 0;
            }
            char pname[UTRK_FX_NAME_MAX];
            copy_bounded(pname, t[3].p, t[3].len, UTRK_FX_NAME_MAX);
            const UTRK_PLUGIN *plug = utrk_fx_find(pname);
            if (!plug) {
                fail(err, err_max, "no such effect in this build", line_no);
                return 0;
            }

            UTRK_FX_SLOT *fxs = &s->lane[lane].fx[slot];
            copy_bounded(fxs->name, pname, (uint32_t)str_len(pname), UTRK_FX_NAME_MAX);
            for (uint32_t d = 0; d < plug->param_count && d < UTRK_MAX_FX_PARAMS; d++) {
                fxs->param[d] = plug->params[d].def;
            }
            for (uint32_t k = 4; k < nt; k++) {
                /* `name=value`, matched against the plugin's own
                 * parameter table -- so a typo is an error at load
                 * rather than a value that silently does nothing. */
                uint32_t eq = 0;
                while (eq < t[k].len && t[k].p[eq] != '=') {
                    eq++;
                }
                if (eq == t[k].len) {
                    fail(err, err_max, "fx parameters are name=value", line_no);
                    return 0;
                }
                int idx = utrk_fx_param_index(plug, t[k].p, eq);
                if (idx < 0) {
                    fail(err, err_max, "this effect has no such parameter", line_no);
                    return 0;
                }
                int neg = (eq + 1 < t[k].len && t[k].p[eq + 1] == '-');
                uint32_t vstart = eq + 1 + (neg ? 1u : 0u);
                int32_t val = (int32_t)parse_u32(t[k].p + vstart, t[k].len - vstart, 0);
                fxs->param[idx] = neg ? -val : val;
            }
        } else if (tok_is(&t[0], "order")) {
            for (uint32_t k = 1; k < nt && s->order_count < UTRK_MAX_ORDER; k++) {
                uint32_t idx = parse_u32(t[k].p, t[k].len, 0);
                if (idx >= s->pattern_count) {
                    fail(err, err_max, "order names a pattern that does not exist", line_no);
                    return 0;
                }
                s->order[s->order_count++] = (uint8_t)idx;
            }
            saw_order = 1;
        } else {
            fail(err, err_max, "unrecognized directive", line_no);
            return 0;
        }
    }

    if (!saw_lane || !saw_pattern) {
        fail(err, err_max, "a song needs at least one lane and one pattern", line_no);
        return 0;
    }
    if (!saw_order || s->order_count == 0) {
        /* A song with patterns and no order plays them once each, in
         * order. Defaulting rather than rejecting: the order list is
         * the arrangement, and a file being written by hand for a quick
         * test should not have to state the obvious one. */
        for (uint32_t k = 0; k < s->pattern_count && k < UTRK_MAX_ORDER; k++) {
            s->order[s->order_count++] = (uint8_t)k;
        }
    }
    return 1;
}

uint32_t utrk_song_write(const UTRK_SONG *s, char *out, uint32_t max) {
    uint32_t pos = 0;
    pos = put_str(out, max, pos, "utracker 1\n");
    pos = put_str(out, max, pos, "bpm ");
    pos = put_u32(out, max, pos, s->bpm);
    pos = put_str(out, max, pos, "\nticks_per_beat ");
    pos = put_u32(out, max, pos, s->ticks_per_beat);
    pos = put_str(out, max, pos, "\nrows_per_beat ");
    pos = put_u32(out, max, pos, s->rows_per_beat);
    pos = put_str(out, max, pos, "\n\n");

    for (uint32_t i = 0; i < s->lane_count; i++) {
        const UTRK_LANE *l = &s->lane[i];
        pos = put_str(out, max, pos, "lane ");
        pos = put_u32(out, max, pos, i);
        pos = put_str(out, max, pos, " name=");
        pos = put_str(out, max, pos, l->name);
        if (l->source == UTRK_SRC_SAMPLE && l->sample[0]) {
            char rb[4];
            utrk_note_name(l->root_note, rb);
            pos = put_str(out, max, pos, " sample=");
            pos = put_str(out, max, pos, l->sample);
            pos = put_str(out, max, pos, " root=");
            pos = put_str(out, max, pos, rb);
            if (l->loop) {
                pos = put_str(out, max, pos, " loop=on");
            }
        } else {
            pos = put_str(out, max, pos, " wave=");
            pos = put_str(out, max, pos, WAVE_NAME[l->waveform < 5 ? l->waveform : 0]);
        }
        pos = put_str(out, max, pos, " gain=");
        pos = put_u32(out, max, pos, l->gain_milli);
        if (l->muted) {
            pos = put_str(out, max, pos, " mute=1");
        }
        pos = put_str(out, max, pos, "\n");
    }

    for (uint32_t i = 0; i < s->lane_count; i++) {
        for (uint32_t f = 0; f < UTRK_MAX_FX; f++) {
            const UTRK_FX_SLOT *fxs = &s->lane[i].fx[f];
            if (!fxs->name[0]) {
                continue;
            }
            const UTRK_PLUGIN *plug = utrk_fx_find(fxs->name);
            pos = put_str(out, max, pos, "fx ");
            pos = put_u32(out, max, pos, i);
            pos = put_str(out, max, pos, " ");
            pos = put_u32(out, max, pos, f);
            pos = put_str(out, max, pos, " ");
            pos = put_str(out, max, pos, fxs->name);
            for (uint32_t d = 0; plug && d < plug->param_count && d < UTRK_MAX_FX_PARAMS;
                 d++) {
                pos = put_str(out, max, pos, " ");
                pos = put_str(out, max, pos, plug->params[d].name);
                pos = put_str(out, max, pos, "=");
                if (fxs->param[d] < 0) {
                    pos = put_str(out, max, pos, "-");
                    pos = put_u32(out, max, pos, (uint32_t)(-fxs->param[d]));
                } else {
                    pos = put_u32(out, max, pos, (uint32_t)fxs->param[d]);
                }
            }
            pos = put_str(out, max, pos, "\n");
        }
    }

    for (uint32_t i = 0; i < s->pattern_count; i++) {
        const UTRK_PATTERN *p = &s->pattern[i];
        pos = put_str(out, max, pos, "\npattern ");
        pos = put_u32(out, max, pos, i);
        pos = put_str(out, max, pos, " rows=");
        pos = put_u32(out, max, pos, p->rows);
        pos = put_str(out, max, pos, "\n");
        for (uint32_t ai = 0; ai < p->auto_count; ai++) {
            const UTRK_AUTOMATION *a = &p->autos[ai];
            pos = put_str(out, max, pos, "  auto ");
            pos = put_u32(out, max, pos, a->lane);
            pos = put_str(out, max, pos, " ");
            if (a->fx_slot == UTRK_AUTO_LANE_GAIN) {
                pos = put_str(out, max, pos, "gain");
            } else {
                const UTRK_PLUGIN *plug = utrk_fx_find(s->lane[a->lane].fx[a->fx_slot].name);
                pos = put_str(out, max, pos, "fx:");
                pos = put_u32(out, max, pos, a->fx_slot);
                pos = put_str(out, max, pos, ":");
                pos = put_str(out, max, pos,
                              (plug && a->param < plug->param_count)
                                  ? plug->params[a->param].name
                                  : "?");
            }
            for (uint32_t k = 0; k < a->point_count; k++) {
                pos = put_str(out, max, pos, " ");
                pos = put_u32(out, max, pos, a->point[k].tick);
                pos = put_str(out, max, pos, ":");
                if (a->point[k].value < 0) {
                    pos = put_str(out, max, pos, "-");
                    pos = put_u32(out, max, pos, (uint32_t)(-a->point[k].value));
                } else {
                    pos = put_u32(out, max, pos, (uint32_t)a->point[k].value);
                }
            }
            pos = put_str(out, max, pos, "\n");
        }
        for (uint32_t e = 0; e < p->event_count; e++) {
            char note[4];
            utrk_note_name(p->events[e].note, note);
            pos = put_str(out, max, pos, "  ev ");
            pos = put_u32(out, max, pos, p->events[e].lane);
            pos = put_str(out, max, pos, " ");
            pos = put_u32(out, max, pos, p->events[e].tick);
            pos = put_str(out, max, pos, " ");
            pos = put_str(out, max, pos, note);
            pos = put_str(out, max, pos, " ");
            pos = put_u32(out, max, pos, p->events[e].volume);
            pos = put_str(out, max, pos, "\n");
        }
    }

    /* Split at 16 per line: `order` accumulates across lines, and a
     * 64-entry arrangement on one line would be 65 tokens against the
     * parser's 32. Writing a file its own parser rejects is a
     * particular kind of bad, so the split is here rather than left to
     * whoever notices. */
    for (uint32_t i = 0; i < s->order_count; i++) {
        if ((i % 16u) == 0) {
            pos = put_str(out, max, pos, "\norder");
        }
        pos = put_str(out, max, pos, " ");
        pos = put_u32(out, max, pos, s->order[i]);
        if ((i % 16u) == 15u || i + 1 == s->order_count) {
            pos = put_str(out, max, pos, "\n");
        }
    }
    if (s->order_count == 0) {
        pos = put_str(out, max, pos, "\n");
    }

    if (pos + 1 >= max) {
        return 0;
    }
    out[pos] = '\0';
    return pos;
}
