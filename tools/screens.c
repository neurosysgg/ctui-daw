/* build/bin/screens [-o DIR] [BINARY [CASE...]]: ctui-daw's screens as
 * text, for diffing a change to the screen (or a ctui bump) against
 * another build (tools/screens.py runs it for two).
 *
 * Runs BINARY (./ctui-daw by default) on vendor/ctui's pty harness
 * (vendor/ctui/tools/harness/) in a sandbox: a scratch HOME (no config:
 * the built-in look, no kitty, so knobs are text bars; but for "ahead":
 * 0, nothing played ahead), the null driver
 * (nothing plays out), no display (the clipboard), stderr dropped. The
 * sandbox's path shows as SANDBOX. Nothing here plays: the transport
 * stays at 1.1.000, so the dumps don't depend on timing.
 *
 * Without -o: CASE's dumps (arrange by default) on stdout. With -o DIR:
 * each CASE (all by default) into DIR/CASE.txt, and DIR/CASE.style (the
 * dumps' colours and attributes: ctui_vt_styles()).
 *
 * The cases:
 *   arrange  tests/data/utrk/fixture.utrk in the Arrangement: the cursor,
 *            a split, a duplicate, two tracks grouped, folded, a track
 *            renamed, a clip dragged onto the grid, a new track and clip,
 *            undone, zoom, the lanes taller, the devices' line dragged,
 *            a clip copied and pasted twice, a clip muted and undone
 *   select   the same song: the menu bar's File and Edit, F10; two tracks
 *            apart ctrl+clicked, grouped, undone
 *   picks    the same song: two tracks apart ctrl+clicked, dragged by one
 *            to the end together, a plain click on one of them (it alone);
 *            the Mixer: strips ctrl+clicked, alt+clicked, a right click
 *   devices  the same song's devices: a knob stepped, the effect picker,
 *            an effect added and undone, the help
 *   duck     the same song: a Duck added from the picker, its panel
 *   monitors the same song: the Spectrum and the Loudness Meter from the
 *            picker, their panels
 *   bands    the same song: Multiband Dynamics and the Disperser added
 *            from the picker (d10b, d10c), their panels
 *   bandslp  the same song: the Multiband Compressor LP from the picker,
 *            its band display
 *   curve    the same song: the Parametric EQ from the picker, its curve:
 *            a node clicked, dragged, its gain stepped; the first band's
 *            node clicked, turned on
 *   dynamics the same song: the Compressor, the Dynamics and the Limiter
 *            from the picker, their transfer curves: a threshold clicked,
 *            stepped, the keys on to the next; a ceiling clicked
 *   geq      the same song: the Graphic EQ from the picker, its bars: a
 *            stroke drawn across them, a band stepped, undone; the Side
 *            tab, a band of it pressed
 *   vocoder  the same song: the Vocoder from the picker, its filterbank:
 *            its low, high and gate clicked, the gate stepped; the carrier
 *            to pitch tracking
 *   gaintool the same song: the Gain Tool from the picker, its levels: the
 *            gain clicked, stepped; the balance clicked
 *   transient the same song: the Transient Shaper from the picker, its hit
 *            shaped: the pump and the sustain clicked, the attack stepped
 *   delay    the same song: the Delay from the picker, its repeats: the
 *            feedback clicked; sync off, the left's time clicked; the
 *            link off, the right's clicked
 *   reverb   the same song: the Reverb from the picker, its decay: the
 *            decay clicked longer, the predelay clicked, stepped
 *   width    the same song: Stereo Width from the picker, its bands: two
 *            bands' widths clicked, one stepped; a split clicked
 *   multifx  the same song: Multi FX from the picker, its response: the
 *            EQ on, its low shelf dragged; the filter on as formants, one
 *            clicked
 *   arp      the same song: the Arpeggiator from the picker, its pattern:
 *            the style stepped, a transposed step more
 *   saturation the same song: Saturation from the picker, its curve: the
 *            bias clicked, the keys on to the drive, stepped; the curve
 *            stepped to fold
 *   nested   the same song: the sine's voice grouped into racks four
 *            deep (on the same rows as the rest), the outer one's list
 *            and knobs shown from its strip, the second folded
 *   roll     the same song's first clip in the piano roll: a note made,
 *            moved, transposed, lengthened; all duplicated, quantized,
 *            deleted; the devices and back; a note by a double click,
 *            dragged
 *   starter  no song (the starter project): every track deleted, a new
 *            one, an instrument picked onto it, a clip, the project saved
 *            under ~/Music/ctui-daw
 *   browser  the starter project, a new track, a sample from ~/Music
 *            loaded onto it from the browser (the track named after it)
 *   audio    the starter project, an audio track, a 44.1 kHz file put on
 *            it as a clip (converted), opened: its gain and fade in
 *            moved, put back, undone; its fades' curves, the fade out
 *            longer; the whole sample, its start and end moved, cropped;
 *            split, the lanes taller
 *   import   the starter project, ~/Music/song.dawproject opened from the
 *            browser (imported into ~/Music/ctui-daw/song): its markers,
 *            a group, a placeholder for a CLAP synth, an audio clip
 *   moves    the fixture: a track moved by a key, undone, by its name
 *   search   the browser's / over ~/Music: found, nothing found, back
 *   cliplook the fixture: a clip renamed and coloured from its menu, undone
 *   rollband the fixture's first clip in the roll: notes copied, a rubber
 *            band dragged, pasted, undone
 *   rolllane the fixture's first clip in the roll: shift+E's new-lane menu,
 *            the bend picked, its keys (shift+A): two points, one raised,
 *            its curve type (exponential); the menu again; undone twice;
 *            "nrpn 9:82" typed into the menu's number...: its lane, a
 *            point an MSB up
 *   rollexpr the fixture's first clip in the roll (m7 e4): the new-lane
 *            menu's Note pitch with no note at the cursor (Enter kept), a
 *            note made, its keys: two points, the second raised three
 *            semitones, the note marked; undone
 *   rollsysex the fixture's first clip in the roll (m5c): the new-lane
 *            menu's SysEx, its keys: Enter's files (the SysEx folder's
 *            patch.syx) put in at the cursor, the first moved a step,
 *            deleted; undone twice
 *   autosave no song, what a session left behind in the state folder:
 *            the menu asking, restored, ctrl+Q asking as it's unsaved
 *   library  the starter project, a project in ~/Music (the fixture
 *            saved): the browser into it -- its tracks, the first's
 *            devices, back -- and that track imported (the library, l1)
 *   libplace the Library place: scanned, a candidate's uses, saved as a
 *            preset, brought in (l5)
 *   intotrack the fixture, a return's track preset (seeded): loaded into
 *            kick by shift+Enter, its devices after kick's; undone
 *   projects no song, a projects folder (~/Music/ctui-daw: the fixture
 *            saved as a project, a group holding another, a package
 *            alone): the start screen's Open, the Projects view, the
 *            group entered and left, sorted by name; the package opened
 *            (unpacked beside it); ctrl+O over it, the open one marked
 *   start    no song, a project in the projects folder and the recent
 *            projects (it and one gone): the start screen at the start,
 *            the gone one's Enter and Del; left; File > Start screen,
 *            the project opened; File > New (st4)
 *   templates the fixture saved as a template (File > Save as
 *            template..., its name offered); File > Start screen lists
 *            it, a new project from it (untitled); saved as it again:
 *            asked over, Esc keeps it (st5)
 *   inputs   the starter project, an audio track (the null driver's
 *            silent source its input), armed, monitoring In; the input
 *            picker: its second channel picked; disarmed; undone
 *   record   the starter project, an audio track armed, the record
 *            button on, the count-in and punch shown; a bar's brace,
 *            punched: played past it, stopped, the take a bar's clip
 *            (the null driver's silence), undone
 *   midirec  the starter project, its MIDI track armed, two notes played
 *            on the keyboard while recording (the take's message
 *            waited for, undone); a new clip's notes: two by step input,
 *            undone
 *   takes    the starter project, an audio track armed, a bar looped
 *            and recorded 2.5 times (the null driver's silence): three
 *            take lanes; the last (cut short) deleted, Take 1 comped
 *            whole, Take 2's first grid step over it; the lanes hidden
 *   mixer    the same song in the Mixer: faders stepped, a pan, a mute,
 *            the master's volume typed, a fader dragged, a solo clicked,
 *            undone, reset; the help; back to the Arrangement
 *   returns  the same song, two return tracks (ctrl+alt+T): their lanes,
 *            the Mixer's strips; a send stepped by keys, another
 *            dragged, a return's Pre; undone; the help
 *   retinto  the same song, a return (ctrl+alt+T), sine grouped: the
 *            return's Output into the group from its header's menu, the
 *            Mixer's sends (sine's alone); a Receive on tri, its
 *            Sidechain from menu: sine, after its mixer
 *   drumret  the starter project, a drum rack on a new track, two returns
 *            of its own (ctrl+alt+T in the devices), the first shown, its
 *            Pre; deleted, undone
 *   automation  the same song in automation mode (A): points made by
 *            keys, lowered, a segment bent (its handle), held, stairs,
 *            a curve again; a point moved, one clicked;
 *            the next lane; the lanes' menu (alt+E), the volume from
 *            its Mixer's; a knob's lane; overridden by a hand move, R;
 *            a stretch copied, pasted further on, a point's Delete point
 *   export   the same song's Export Audio: FLAC, 16 bits, -14 LUFS,
 *            stems; exported into the sandbox's ~/Music
 *   modulation  the starter project, the synth on a new track: its
 *            sources' views and its matrix; LFO 1 dragged onto the
 *            cutoff (a row, the knob marked); the cutoff's right-click
 *            menu, its lane added (its dot); the menu again; the new
 *            row's target list
 *   lfo      the same synth: LFO 1's editor (its view clicked), the sine
 *            made points, one lowered, a segment bent, a point clicked
 *            in; a square from its key, undone; back to the devices
 *   fm       the starter project, FM on a new track (the picker's
 *            second): its panel, its pictures; the algorithm stepped up,
 *            undone; its view (e): A's envelope, a corner dragged; B
 *            clicked, its partials (the user wave made by an edit), the
 *            next algorithm, the filter's envelope, a corner's time; back
 *            to the panel (its unused sections folded: d10a); B's column
 *            double-clicked open, the device folded to its title and back
 *   menus    the starter project (refinements round 2): an empty lane's
 *            menu (a clip), a double click's clip, a clip's menu; the
 *            ruler's menu: 100 BPM in 3/4 from bar 3; the transport's
 *            tempo typed, its meter wheeled; the grid fixed, triplets,
 *            its menu; the key's menu: A minor, locked; the clip's notes:
 *            an empty cell's menu, a note added, draw mode's note, up a
 *            degree, its velocity dragged; + Audio; the devices' +
 *   tempo    the starter project: the tempo lane (alt+T); a point made
 *            high at bar 3, one low further on; the first ramped (its
 *            menu); the second dragged up; the ruler's labels; the high
 *            one taken out (a double click), undone; hidden again
 *   latency  the fixture (d9c): a limiter on sine, its 3 ms under its
 *            panel; its lookahead wheeled to 6 ms (the plan built again
 *            for it); the Mixer's row and total; a strip's menu,
 *            Reduced latency when monitoring turned on
 *   freeze   the fixture (d9e): sine frozen from its header's menu, ❄
 *            and its clip icy, its devices greyed and a knob refused,
 *            the Mixer's ❄, its menu's Unfreeze and tail; unfrozen
 *   bounce   the fixture (d9f): sine frozen, flattened from its menu (an
 *            audio track of its file), undone; bounced to a new track
 *   midifx   the fixture (d11): an Arpeggiator and a Chord from the
 *            picker, ahead of the instrument; the Arpeggiator's style
 *            stepped
 *   external the starter project (m4c): a new MIDI track, an External
 *            Instrument from the picker, shift+K's input picker (the null
 *            driver's source's pair picked), k's port picker (its port
 *            picked): the panel's edge names both
 *   midiin   the starter project (m3): a new MIDI track, its input
 *            picker (All ins, the keyboard, the null driver's port, No
 *            input), the port picked, then channel 2; armed, In; In undone;
 *            the port again, MPE's lower zone (m7 e5a), its bend range
 *            24
 *   sysex    the starter project (m5b): Edit > SysEx... (the receive
 *            box), closed; ~/Music/patch.syx from the browser: the send
 *            box, the gap up 5 ms, sent to the null driver's port
 *   midifile the starter project (m6): ~/Music/song.mid from the browser:
 *            into the song, its two tracks each with a Synth; undone;
 *            shift+Enter on it: imported as a project of its own
 *            (~/Music/ctui-daw/song), opened
 *   midiexport the fixture (m6b): File > Export MIDI... (the box),
 *            exported; the sine's clip's menu's Export MIDI... (its own
 *            box: the clip's bars, its name), exported
 *   info     the fixture: File > Project info... (the box), the title
 *            typed, the artist typed in UTF-8, closed; ctrl+Z: the artist
 *            undone, the box again
 *   settings the fixture: File > Settings... (General), autosave a
 *            step on, Audio's threads typed, the theme stepped and back to
 *            its default, closed; ctrl+, again (on Look)
 *   keys     the fixture: Settings > Keys, Save given ctrl+W, Save as
 *            taking it over (asked, then Enter); the File menu, the help;
 *            Save back to its defaults
 *   midiout  the fixture (m4a): a MIDI Out from the picker ahead of the
 *            instrument, k's port picker, the null driver's port picked:
 *            the panel's edge names it; its menu's MIDI Port...; Edit's
 *            MIDI outputs... (m4b), the clock turned on at the port;
 *            its mpe knob up a step (m7 e5b): lower
 *   convolver  the fixture (d12): a Convolver from the picker; its
 *            picture clicked, the browser at ~/Documents/ctui-daw/
 *            Impulses (written at start), Halls' Large Hall TS loaded
 *            onto it, undone
 *   sampswap the starter project: a sample on a Sampler, its title clicked,
 *            the next sample loaded onto it, undone
 *   irswap   the fixture's Convolver: a response loaded, another device
 * focused, the picture clicked again and the next response loaded in its place
 *   fxmove   the fixture's devices moved: alt+<-, a handle dragged, let
 *            go by Esc, a folded one by the keys
 *   granular  the starter project: a Granular on a new track, a sample
 *            from the browser onto it, its waveform on the panel
 *   wheel    the fixture's devices: the wheel over the pan knob (not
 *            focused: nothing), the knob clicked and wheeled (a step), a
 *            click off the knobs (none focused), the wheel again
 *            (nothing); Esc; the same over the Mixer's first fader
 *   range    the fixture's time selection: ctrl+drag over two tracks,
 *            its menu, copied, pasted two bars on; ctrl+drag on the
 *            ruler (every track), its menu, deleted, undone; an empty
 *            stretch of a lane, a MIDI clip its size from its menu
 *   time     the fixture's time over every track: a bar of silence
 *            put in at bar 1 (ctrl+I), deleted (ctrl+shift+Del); bar 1
 *            duplicated after it, undone; copied, pasted with its time
 *            at bar 4
 *   colours  the fixture: a track's header menu, its Colour submenu (the
 *            swatches), Orange picked; undone; zoomed in, the lanes
 *            taller: the lanes' and the song's overviews, the song's
 *            clicked along */
#define _DEFAULT_SOURCE /* mkdtemp */

#include "harness/harness.h"

#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>

#define K(lit) CTUI_HS_KEYS(lit)
/* a press and release of button b at (c, r), 1-based */
#define CLICK(button, col, row)                                                \
  K("\x1b[<" #button ";" #col ";" #row "M\x1b[<" #button ";" #col ";" #row "m")
/* after a key: the app's redraw done */
#define Q CTUI_HS_QUIET
#define D Q, CTUI_HS_DUMP
/* kitty's reports for what the legacy keys can't say */
#define SHIFT_DOWN "\x1b[1;2B"
#define CTRL_SHIFT_M "\x1b[109:77;6u" /* kitty's, flags 15 */
#define CTRL_SHIFT_T "\x1b[116:84;6u"
#define CTRL_DEL "\x1b[3;5~"
#define CTRL_SHIFT_R "\x1b[114:82;6u"
#define CTRL_SHIFT_O "\x1b[111:79;6u"
#define CTRL_SHIFT_I "\x1b[105:73;6u"
#define CTRL_SHIFT_D "\x1b[100:68;6u"
#define CTRL_SHIFT_V "\x1b[118:86;6u"
#define CTRL_SHIFT_DEL "\x1b[3;6~"
#define CTRL_I "\x1b[105;5u"
#define F9 "\x1b[20~"
#define SHIFT_F9 "\x1b[20;2~"
#define CTRL_F9 "\x1b[20;5~"
#define F6 "\x1b[17~"
#define ALT_F9 "\x1b[20;3~"
#define CTRL_SHIFT_E "\x1b[101:69;6u"
#define ALT_RIGHT "\x1b[1;3C"
#define ALT_LEFT "\x1b[1;3D"
#define ALT_DOWN "\x1b[1;3B"
#define CTRL_ALT_T "\x1b[116;7u"
#define ALT_UP "\x1b[1;3A"
#define CTRL_ALT_UP "\x1b[1;7A"
#define SHIFT_RIGHT "\x1b[1;2C"
/* a key down and up (kitty's, flags 15: the keyboard's releases) */
#define TAP(code)                                                              \
  K("\x1b[" #code "u"), CTUI_HS_WAIT(150), K("\x1b[" #code ";1:3u")
/* ctrl+Q twice (unsaved changes ask once): it ended well */
#define BYE K("\x11"), Q, K("\x11"), CTUI_HS_ENDED, CTUI_HS_END
/* a drag with the left button from (c0, r0) to (c1, r1), 1-based */
#define DRAG(c0, r0, c1, r1)                                                   \
  K("\x1b[<0;" #c0 ";" #r0 "M"), K("\x1b[<32;" #c1 ";" #r1 "M"),               \
      K("\x1b[<0;" #c1 ";" #r1 "m")

static const CTUI_HARNESS_STEP arrange_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), D,
    /* three beats on, the sine's clip split there, its tail duplicated */
    K(CTUI_HK_RIGHT), K(CTUI_HK_RIGHT), K(CTUI_HK_RIGHT), K("\x05"), D,
    K("\x04"), D,
    /* sine and kick into a group, folded, unfolded; kick renamed */
    K(SHIFT_DOWN), K("\x07"), D, K(CTUI_HK_ENTER), D, K(CTUI_HK_ENTER),
    K(CTUI_HK_DOWN), K(CTUI_HK_DOWN), K("\x12"), D,
    K("\x7f\x7f\x7f\x7f"
      "drum" CTUI_HK_ENTER),
    D,
    /* the drum clip dragged 20 columns on: the ghost, then dropped onto
     * the beat */
    K("\x1b[<0;31;9M"), K("\x1b[<32;51;9M"), D, K("\x1b[<0;51;9m"), D,
    /* a new track after it, a clip on it; both undone */
    K(CTRL_SHIFT_T), K(CTRL_SHIFT_M), D, K("\x1a"), K("\x1a"), D,
    /* zoomed in twice, out five times; the lanes taller */
    K("="), K("="), D, K("-"), K("-"), K("-"), K("-"), K("-"), D, K("\x1b="), D,
    /* the line over the devices dragged down seven rows */
    DRAG(40, 14, 40, 21), D,
    /* the clip at the cursor copied, pasted twice at the song's end */
    K("\x03"), K(CTUI_HK_END), K("\x16"), K("\x16"), D,
    /* the first clip muted (grey, "(muted)"), unmuted by undo */
    K(CTUI_HK_HOME), K("0"), D, K("\x1a"), D, BYE};

static const CTUI_HARNESS_STEP devices_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), Q,
    /* the devices take the keys: the first knob, stepped up twice */
    K(F6), D, K(CTUI_HK_RIGHT), K(CTUI_HK_UP), K(CTUI_HK_UP), D,
    /* the keyboard off; the picker (its categories folded), Dynamics
     * unfolded; "filter" searched, the Filter added, undone */
    K("M"), K("a"), D, K(CTUI_HK_DOWN CTUI_HK_DOWN CTUI_HK_DOWN CTUI_HK_DOWN),
    K(CTUI_HK_RIGHT), D, K("filter"), D, K(CTUI_HK_ENTER), D, K("\x1a"), D,
    /* the help; back to the Arrangement */
    K("?"), D, K(CTUI_HK_ESC), Q, K(CTUI_HK_ESC), D, BYE};

/* d10b, d10c: the Multiband Compressor and the Dispersion after it (the
 * picker searched), their panels; g2: the band display -- the middle
 * band's track clicked at -20 dB (its above threshold, the nearer, there),
 * stepped up twice, the keys on to its below; the crossover clicked at
 * ~370 Hz (the low split, the nearer) */
static const CTUI_HARNESS_STEP bands_steps[] = {CTUI_HS_UNTIL("fixture.utrk"),
                                                Q,
                                                K(F6),
                                                K("M"),
                                                K("a"),
                                                K("multiband compressor"),
                                                D,
                                                K(CTUI_HK_ENTER),
                                                D,
                                                CTUI_HS_CLICK(53, 30),
                                                D,
                                                K(CTUI_HK_UP CTUI_HK_UP),
                                                D,
                                                K(CTUI_HK_RIGHT),
                                                D,
                                                CTUI_HS_CLICK(42, 25),
                                                D,
                                                K("a"),
                                                K("dispersion"),
                                                K(CTUI_HK_ENTER),
                                                D,
                                                BYE};

/* g2: the Multiband Compressor LP (the picker searched), its band
 * display -- four bands, a threshold and a limiter's each: the low band's
 * track clicked at -20 dB (its threshold, the first of the two at 0),
 * stepped down; the keys on to its limiter's, twenty steps down; the limiter
 * turned on (its band's lim); the bands down to two from their knob; the
 * high band's track clicked (its knobs the ones shown) */
static const CTUI_HARNESS_STEP bandslp_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"),
    Q,
    K(F6),
    K("M"),
    K("a"),
    K("multiband compressor lp"),
    D,
    K(CTUI_HK_ENTER),
    D,
    CTUI_HS_CLICK(57, 33),
    D,
    K(CTUI_HK_DOWN),
    D,
    K(CTUI_HK_RIGHT CTUI_HK_PGDN CTUI_HK_PGDN),
    D,
    CTUI_HS_CLICK(83, 30),
    D,
    CTUI_HS_CLICK(66, 26),
    K(CTUI_HK_DOWN CTUI_HK_DOWN),
    D,
    CTUI_HS_CLICK(53, 27),
    D,
    BYE};

/* g2: the Parametric EQ (the picker searched), its curve -- each band a
 * node on it: the third's dragged up and right (its knobs shown, its
 * frequency and gain at once), the wheel on it twice (its Q); the keys on
 * to its gain, up twice;
 * the first band's node clicked, turned on from its knob */
static const CTUI_HARNESS_STEP curve_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"),
    Q,
    K(F6),
    K("M"),
    K("a"),
    K("parametric eq"),
    D,
    K(CTUI_HK_ENTER),
    D,
    K("\x1b[<0;51;30M"),
    K("\x1b[<32;55;29M"),
    K("\x1b[<32;58;27M"),
    D,
    K("\x1b[<0;58;27m"),
    D,
    K("\x1b[<64;58;27M\x1b[<64;58;27M"),
    D,
    K(CTUI_HK_RIGHT CTUI_HK_UP CTUI_HK_UP),
    D,
    CTUI_HS_CLICK(33, 30),
    D,
    CTUI_HS_CLICK(99, 26),
    D,
    BYE};

/* g2: the dynamics' transfer curves -- the Compressor (the picker
 * searched): its threshold clicked on its curve, stepped down; the
 * Dynamics after it: its low threshold clicked, the keys on to its high;
 * the Limiter: its ceiling clicked */
static const CTUI_HARNESS_STEP dynamics_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"),
    Q,
    K(F6),
    K("M"),
    K("a"),
    K("compressor"),
    D,
    K(CTUI_HK_ENTER),
    D,
    CTUI_HS_CLICK(33, 30),
    K(CTUI_HK_DOWN),
    D,
    K("a"),
    K("dynamics"),
    K(CTUI_HK_ENTER),
    D,
    CTUI_HS_CLICK(98, 31),
    D,
    K(CTUI_HK_RIGHT CTUI_HK_UP CTUI_HK_UP),
    D,
    K("a"),
    K("limiter"),
    K(CTUI_HK_ENTER),
    D,
    CTUI_HS_CLICK(170, 28),
    D,
    BYE};

/* g2: the Graphic EQ (the picker searched), its bars -- a stroke drawn
 * across ten bands from high to low; its first band's stepped up twice;
 * undone, then the stroke (one step); a band pressed high; the Side tab
 * clicked (that band a dot behind), a band of it pressed low */
static const CTUI_HARNESS_STEP geq_steps[] = {CTUI_HS_UNTIL("fixture.utrk"),
                                              Q,
                                              K(F6),
                                              K("M"),
                                              K("a"),
                                              K("graphic eq"),
                                              D,
                                              K(CTUI_HK_ENTER),
                                              D,
                                              K("\x1b[<0;37;27M"),
                                              K("\x1b[<32;41;31M"),
                                              K("\x1b[<32;46;34M"),
                                              K("\x1b[<0;46;34m"),
                                              D,
                                              K(CTUI_HK_UP CTUI_HK_UP),
                                              D,
                                              K("\x1a"),
                                              D,
                                              K("\x1a"),
                                              D,
                                              CTUI_HS_CLICK(50, 27),
                                              D,
                                              CTUI_HS_CLICK(33, 25),
                                              D,
                                              CTUI_HS_CLICK(30, 34),
                                              D,
                                              BYE};

/* g2: the Vocoder (the picker searched), its filterbank -- its low
 * clicked up (the nearest handle), its high down; its gate pressed off its
 * foot, stepped up; the carrier stepped to pitch tracking (Noise's knobs
 * gone, Tracking's there) */
static const CTUI_HARNESS_STEP vocoder_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"),
    Q,
    K(F6),
    K("M"),
    K("a"),
    K("vocoder"),
    D,
    K(CTUI_HK_ENTER),
    D,
    CTUI_HS_CLICK(60, 30),
    D,
    CTUI_HS_CLICK(70, 29),
    D,
    CTUI_HS_CLICK(65, 34),
    D,
    K(CTUI_HK_UP CTUI_HK_UP CTUI_HK_UP CTUI_HK_UP CTUI_HK_UP),
    D,
    CTUI_HS_CLICK(24, 26),
    K(CTUI_HK_UP CTUI_HK_UP CTUI_HK_UP),
    D,
    BYE};

/* g2: Saturation (the picker searched), its curve -- its bias clicked
 * right (the nearest handle), the keys back to its drive, stepped up; the
 * curve stepped to fold */
static const CTUI_HARNESS_STEP saturation_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"),
    Q,
    K(F6),
    K("M"),
    K("a"),
    K("saturation"),
    D,
    K(CTUI_HK_ENTER),
    D,
    CTUI_HS_CLICK(37, 26),
    D,
    K(CTUI_HK_LEFT),
    K(CTUI_HK_UP CTUI_HK_UP CTUI_HK_UP),
    D,
    CTUI_HS_CLICK(49, 25),
    K(CTUI_HK_UP CTUI_HK_UP),
    D,
    BYE};

/* g2: the Gain Tool (the picker searched), its levels -- its gain
 * clicked near its top, stepped down; its balance clicked left */
static const CTUI_HARNESS_STEP gaintool_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"),
    Q,
    K(F6),
    K("M"),
    K("a"),
    K("gain tool"),
    D,
    K(CTUI_HK_ENTER),
    D,
    CTUI_HS_CLICK(85, 33),
    K(CTUI_HK_DOWN CTUI_HK_DOWN CTUI_HK_DOWN),
    D,
    CTUI_HS_CLICK(73, 34),
    D,
    BYE};

/* g2: the Transient Shaper (the picker searched), its hit shaped -- the
 * pump's stretch clicked low (deep), the tail's low (sustain cut), stepped
 * up; the keys back to the attack, stepped up */
static const CTUI_HARNESS_STEP transient_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"),
    Q,
    K(F6),
    K("M"),
    K("a"),
    K("transient"),
    D,
    K(CTUI_HK_ENTER),
    D,
    CTUI_HS_CLICK(31, 30),
    D,
    CTUI_HS_CLICK(46, 31),
    K(CTUI_HK_UP CTUI_HK_UP),
    D,
    K(CTUI_HK_LEFT CTUI_HK_LEFT),
    K(CTUI_HK_UP CTUI_HK_UP CTUI_HK_UP CTUI_HK_UP CTUI_HK_UP CTUI_HK_UP),
    D,
    BYE};

/* g2: the Delay (the picker searched), its repeats -- synced: no times'
 * handles; the feedback clicked high; sync off: the times' handles, the
 * left's clicked, the link off, the right's clicked */
static const CTUI_HARNESS_STEP delay_steps[] = {CTUI_HS_UNTIL("fixture.utrk"),
                                                Q,
                                                K(F6),
                                                K("M"),
                                                K("a"),
                                                K("delay"),
                                                D,
                                                K(CTUI_HK_ENTER),
                                                D,
                                                CTUI_HS_CLICK(53, 27),
                                                D,
                                                CTUI_HS_CLICK(58, 26),
                                                D,
                                                CTUI_HS_CLICK(27, 30),
                                                D,
                                                CTUI_HS_CLICK(66, 26),
                                                D,
                                                CTUI_HS_CLICK(35, 33),
                                                D,
                                                BYE};

/* g2: the Reverb (the picker searched), its decay -- the decay clicked
 * longer, the predelay clicked, stepped */
static const CTUI_HARNESS_STEP reverb_steps[] = {CTUI_HS_UNTIL("fixture.utrk"),
                                                 Q,
                                                 K(F6),
                                                 K("M"),
                                                 K("a"),
                                                 K("reverb"),
                                                 D,
                                                 K(CTUI_HK_ENTER),
                                                 D,
                                                 CTUI_HS_CLICK(57, 33),
                                                 D,
                                                 CTUI_HS_CLICK(41, 26),
                                                 K(CTUI_HK_UP CTUI_HK_UP),
                                                 D,
                                                 BYE};

/* g2: Stereo Width (the picker searched), its bands -- the second band
 * clicked high (wider), the first low (narrower), stepped down; the
 * second split clicked up */
static const CTUI_HARNESS_STEP width_steps[] = {CTUI_HS_UNTIL("fixture.utrk"),
                                                Q,
                                                K(F6),
                                                K("M"),
                                                K("a"),
                                                K("stereo width"),
                                                D,
                                                K(CTUI_HK_ENTER),
                                                D,
                                                CTUI_HS_CLICK(38, 27),
                                                D,
                                                CTUI_HS_CLICK(26, 33),
                                                K(CTUI_HK_DOWN CTUI_HK_DOWN),
                                                D,
                                                CTUI_HS_CLICK(45, 26),
                                                D,
                                                BYE};

/* g2: Multi FX (the picker searched), its response -- the EQ on, its low
 * shelf's node dragged up and down in frequency; the filter on, to the
 * formants, the first one's frequency clicked up */
static const CTUI_HARNESS_STEP multifx_steps[] = {CTUI_HS_UNTIL("fixture.utrk"),
                                                  Q,
                                                  K(F6),
                                                  K("M"),
                                                  K("a"),
                                                  K("multi fx"),
                                                  D,
                                                  K(CTUI_HK_ENTER),
                                                  D,
                                                  CTUI_HS_CLICK(66, 26),
                                                  D,
                                                  K("\x1b[<0;42;31M"),
                                                  K("\x1b[<32;39;28M"),
                                                  K("\x1b[<0;39;28m"),
                                                  D,
                                                  CTUI_HS_CLICK(75, 26),
                                                  CTUI_HS_CLICK(75, 30),
                                                  K(CTUI_HK_UP),
                                                  D,
                                                  CTUI_HS_CLICK(56, 26),
                                                  D,
                                                  BYE};

/* g2: the Arpeggiator (the picker searched), its pattern; the style
 * stepped twice (UpDown), a transposed step more */
static const CTUI_HARNESS_STEP arp_steps[] = {CTUI_HS_UNTIL("fixture.utrk"),
                                              Q,
                                              K(F6),
                                              K("M"),
                                              K("a"),
                                              K("arpeggiator"),
                                              D,
                                              K(CTUI_HK_ENTER),
                                              D,
                                              CTUI_HS_CLICK(38, 28),
                                              K(CTUI_HK_UP CTUI_HK_UP),
                                              D,
                                              CTUI_HS_CLICK(72, 33),
                                              K(CTUI_HK_UP),
                                              D,
                                              BYE};

/* session 91: the Duck (searched in the picker), its panel;
 * its curve's view clicked: the LFO editor, the built-in duck drawn dim */
static const CTUI_HARNESS_STEP duck_steps[] = {CTUI_HS_UNTIL("fixture.utrk"),
                                               Q,
                                               K(F6),
                                               K("M"),
                                               K("a"),
                                               K("duck"),
                                               D,
                                               K(CTUI_HK_ENTER),
                                               D,
                                               BYE};

/* the monitors: the Spectrum and the Loudness Meter from the picker, their
 * panels on silence (half blocks: no kitty here) */
static const CTUI_HARNESS_STEP monitors_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"),
    Q,
    K(F6),
    K("M"),
    K("a"),
    K("spectrum"),
    D,
    K(CTUI_HK_ENTER),
    D,
    K("a"),
    K("loudness"),
    K(CTUI_HK_ENTER),
    D,
    BYE};

/* d10d: an Audio Effect Rack (the picker's FX Rack), split into bands from
 * its menu (three chains made), a chain added (four bands, a third
 * split knob), mid / side (the last two chains dim) */
static const CTUI_HARNESS_STEP split_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), Q, K(F6), K("M"), K("a"), K("fx rack"),
    K(CTUI_HK_ENTER), D,
    /* its menu (a right click on its strip's name): Split, Bands */
    CLICK(2, 23, 30), D, K("t"), D, K("b"), D,
    /* Add a chain: a fourth band */
    CLICK(2, 23, 30), K("h"), D,
    /* Split, Mid / Side */
    CLICK(2, 23, 30), K("t"), K("m"), D, BYE};

/* d13b: an Audio Effect Rack's modulators: the "+ Mod" cell (an LFO
 * added), its view dragged onto a knob inside (a route: the knob's ring),
 * the knob's menu (Modulate with, the route's depth); its shape drawn
 * (the LFO editor); an envelope added (its slopes), the rack's menu
 * (where its modulators' notes come from) */
static const CTUI_HARNESS_STEP rackmod_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), Q, K(F6), K("M"), K("a"), K("fx rack"),
    K(CTUI_HK_ENTER), D,
    /* its knobs shown (its strip's toggle) */
    CLICK(0, 23, 27), D,
    /* "+ Mod" (after the rack's Mix): Add an LFO -- before the Mix */
    CLICK(0, 60, 26), D, K("l"), D,
    /* its view dragged onto Macro 1 */
    K("\x1b[<0;52;26M"), K("\x1b[<32;40;29M"), K("\x1b[<32;28;31M"), D,
    K("\x1b[<0;28;31m"), D,
    /* the knob's menu: the route's submenu */
    CLICK(2, 28, 31), D, K(CTUI_HK_ESC), D,
    /* its view's menu: Draw its shape -- the LFO editor, a saw up as
     * points (3), back */
    CLICK(0, 52, 26), D, K("d"), D, K("3"), D, K(CTUI_HK_ESC), D,
    /* the next "+ Mod": an envelope; the rack's menu, its notes from */
    CLICK(0, 85, 26), D, K("e"), D, CLICK(2, 23, 30), D, K("n"), D,
    K(CTUI_HK_ESC), K(CTUI_HK_ESC), D, BYE};

/* d12: a Convolver (searched in the picker), no response yet;
 * its picture clicked: the browser at the Impulses (the factory set
 * written at start), Halls' Large Hall loaded onto it */
static const CTUI_HARNESS_STEP convolver_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), Q, K(F6), K("M"), K("a"), K("convolver"), D,
    K(CTUI_HK_ENTER), D,
    /* the picture: the browser there; Factory, Halls, Large Hall */
    CLICK(0, 23, 27), D, K(CTUI_HK_ENTER),
    K(CTUI_HK_DOWN CTUI_HK_DOWN CTUI_HK_DOWN), K(CTUI_HK_ENTER), D,
    K(CTUI_HK_DOWN CTUI_HK_DOWN), K(CTUI_HK_ENTER), D,
    /* undone: no response again */
    K(CTUI_HK_ESC), K("\x1a"), D, BYE};

/* a Convolver's response changed: Large Hall loaded onto it; a knob of the
 * instrument focused, then its picture clicked and the next one loaded --
 * onto it, not a second Convolver */
static const CTUI_HARNESS_STEP irswap_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"),
    Q,
    K(F6),
    K("M"),
    K("a"),
    K("convolver"),
    K(CTUI_HK_ENTER),
    Q,
    CLICK(0, 23, 27),
    Q,
    K(CTUI_HK_ENTER),
    K(CTUI_HK_DOWN CTUI_HK_DOWN CTUI_HK_DOWN),
    K(CTUI_HK_ENTER),
    Q,
    K(CTUI_HK_DOWN CTUI_HK_DOWN),
    K(CTUI_HK_ENTER),
    D,
    CLICK(0, 41, 32),
    D,
    CLICK(0, 58, 27),
    K(CTUI_HK_DOWN),
    K(CTUI_HK_ENTER),
    D,
    BYE};

/* devices moved along their chain: alt+<-, a handle dragged (the line where
 * it'd land), Esc while dragging, one folded moved by the keys */
static const CTUI_HARNESS_STEP fxmove_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), Q, K(F6), K("M"), K("a"), K("filter"),
    K(CTUI_HK_ENTER), Q, K("a"), K("gate"), K(CTUI_HK_ENTER), D,
    /* the Gate before the Filter; no further: the instrument's there */
    K(ALT_LEFT), D, K(ALT_LEFT), D,
    /* its handle dragged over the Filter (the line past it), Esc: it stays;
     * again, let go there; undone */
    K("\x1b[<0;24;24M"), K("\x1b[<32;88;28M"), D, K(CTUI_HK_ESC),
    K("\x1b[<0;88;28m"), D, DRAG(24, 24, 88, 28), D, K("\x1a"), D,
    /* dragged over the instrument: it stays first of the effects */
    K("\x1b[<0;86;24M"), K("\x1b[<32;8;28M"), D, K("\x1b[<0;8;28m"), D,
    /* the first folded (a double click on its title), moved by the keys */
    CLICK(0, 28, 24), CLICK(0, 28, 24), D, K(ALT_RIGHT), D, BYE};

/* daw.granular (searched among the instruments) on a new track, no sample yet;
 * the browser: Music, the sample onto it, its waveform on the panel */
static const CTUI_HARNESS_STEP granular_steps[] = {
    CTUI_HS_UNTIL("Layers"),
    Q,
    K(CTRL_SHIFT_T),
    K("M"),
    K("a"),
    Q,
    K("granular"),
    K(CTUI_HK_ENTER),
    D,
    K("\x02"),
    CTUI_HS_UNTIL("Music"),
    D,
    K(CTUI_HK_DOWN),
    K(CTUI_HK_ENTER),
    CTUI_HS_UNTIL("hit.wav"),
    D,
    K(CTUI_HK_DOWN),
    K(CTUI_HK_ENTER),
    CTUI_HS_UNTIL("on the Granular"),
    D,
    K(CTUI_HK_ESC),
    D,
    BYE};

/* d11: the Arpeggiator (searched) ahead of the instrument, a
 * Chord after it; the Arpeggiator's style stepped (Down, the wheel) */
static const CTUI_HARNESS_STEP midifx_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), Q, K(F6), K("M"), K("a"), K("arp"),
    K(CTUI_HK_ENTER), D, K("a"), K("chord"), K(CTUI_HK_ENTER), D,
    /* its style focused (a click), the wheel on it: Down */
    CLICK(0, 5, 26), K("\x1b[<64;5;26M"), D, BYE};

/* m4a: a MIDI Out (searched) ahead of the instrument; k's picker, its
 * port (the null driver's) picked; the picker again, Esc */
static const CTUI_HARNESS_STEP midiout_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), Q, K(F6), K("M"), K("a"), K("midi out"),
    K(CTUI_HK_ENTER), D, K("k"), D, K(CTUI_HK_DOWN), K(CTUI_HK_ENTER), D,
    K("k"), D, K(CTUI_HK_ESC), D,
    /* F10, Edit, MIDI outputs */
    K("\x1b[21~"), K(CTUI_HK_RIGHT), D, K("o"), D, K(CTUI_HK_ENTER), D,
    K(CTUI_HK_ESC), D,
    /* m7 e5b: its mpe knob clicked, the wheel up: the lower zone */
    CLICK(0, 5, 34), K("\x1b[<64;5;34M"), D, BYE};

/* racks in racks: the voice grouped four times (g keeps it focused), each
 * rack a strip and a bracket around the next; the outer one's list and
 * knobs shown (its strip's toggles), the second folded (its strip's ▾) */
static const CTUI_HARNESS_STEP nested_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), Q, K(F6), K("M"), K(CTUI_HK_RIGHT), K("g"),
    D, K("g"), K("g"), K("g"), D,
    /* the outer rack's ≡ and ◎ */
    CLICK(0, 3, 26), D, CLICK(0, 3, 27), D,
    /* the second rack's ▾ */
    CLICK(0, 55, 25), D, BYE};

/* d11b: a MIDI Effect Rack (the picker's Note FX Rack), a chain added from its
 * menu, an Arpeggiator into it (its empty chain's [+], the search) */
static const CTUI_HARNESS_STEP midirack_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), Q, K(F6), K("M"), K("a"), K("note fx"),
    K(CTUI_HK_ENTER), D,
    /* its menu (its strip's name): Add a chain */
    CLICK(2, 3, 30), D, K("h"), D,
    /* the empty chain's [+]: its menu's search, the Arpeggiator */
    CLICK(0, 6, 32), D, K("h"), K("arp"), D, K(CTUI_HK_ENTER), D, BYE};

/* after a note heard (a preview's 300 ms): its key no longer lit */
#define DH CTUI_HS_WAIT(400), D

static const CTUI_HARNESS_STEP roll_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), Q,
    /* the sine's clip opened under the Arrangement */
    K(CTUI_HK_ENTER), DH,
    /* a note at the cursor, moved a step on, up a semitone, longer */
    K(CTUI_HK_UP), K(CTUI_HK_UP), K(CTUI_HK_ENTER), DH, K("\x1b[1;2C"),
    K("\x1b[1;2A"), K("\x1b[1;3C"), DH,
    /* every note selected, duplicated after them, quantized, deleted;
     * the devices and back (shift+Tab); Esc twice: the Arrangement */
    K("\x01"), K("\x04"), DH, K("\x15"), DH, K(CTUI_HK_DELETE), DH,
    K(CTUI_HK_BTAB), DH, K(CTUI_HK_BTAB), DH,
    /* a double click on an empty cell: a note; dragged by its body */
    K("\x1b[<0;40;21M\x1b[<0;40;21m\x1b[<0;40;21M\x1b[<0;40;21m"), DH,
    K("\x1b[<0;41;21M"), K("\x1b[<32;49;23M"), DH, K("\x1b[<0;49;23m"), DH,
    K(CTUI_HK_ESC), K(CTUI_HK_ESC), DH, BYE};

static const CTUI_HARNESS_STEP rolllane_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), Q,
    /* the clip opened; shift+E past the velocities: the new-lane menu,
     * its first (the bend) picked */
    K(CTUI_HK_ENTER), DH, K("E"), DH, K(CTUI_HK_DOWN), K(CTUI_HK_ENTER), DH,
    /* the lane's keys: a point at the cursor, two steps on another, it
     * raised, the segment made exponential */
    K("A"), DH, K(CTUI_HK_ENTER), K(CTUI_HK_RIGHT), K(CTUI_HK_RIGHT),
    K(CTUI_HK_ENTER), K("\x1b[1;3A"), K("\x1b[1;3A"), DH, K(CTUI_HK_LEFT),
    K(CTUI_HK_LEFT), K("J"), DH,
    /* the notes' keys again; the next lane: past the last, the menu */
    K(CTUI_HK_ESC), K("E"), DH, K(CTUI_HK_ESC), DH,
    /* undone: the curve type, then the point raised */
    K("\x1a"), K("\x1a"), DH,
    /* the menu's number..., an NRPN typed as MSB:LSB: its lane, a point
     * an MSB up */
    K("E"), DH, K("E"), DH, K("n"), DH, K("nrpn 9:82"), DH, K(CTUI_HK_ENTER),
    DH, K("A"), K(CTUI_HK_ENTER), K("\x1b[1;3A"), DH, BYE};

static const CTUI_HARNESS_STEP rollexpr_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), Q,
    /* the clip opened: no note at the cursor, the menu's Note pitch (past
     * the bend, pressure, program and SysEx) saying so, Enter kept */
    K(CTUI_HK_ENTER), DH, K("E"), DH, K(CTUI_HK_DOWN), K(CTUI_HK_DOWN),
    K(CTUI_HK_DOWN), K(CTUI_HK_DOWN), K(CTUI_HK_DOWN), K(CTUI_HK_ENTER), DH,
    K("A"), K(CTUI_HK_ENTER), DH,
    /* the notes' keys: a note there, four steps long (selected alone) */
    K(CTUI_HK_ESC), K(CTUI_HK_ENTER), K("\x1b[1;3C"), K("\x1b[1;3C"),
    K("\x1b[1;3C"), DH,
    /* the lane's keys: a point at the cursor, another two steps on,
     * raised three semitones */
    K("A"), K(CTUI_HK_ENTER), K(CTUI_HK_RIGHT), K(CTUI_HK_RIGHT),
    K(CTUI_HK_ENTER), K("\x1b[1;3A"), K("\x1b[1;3A"), K("\x1b[1;3A"), DH,
    /* the notes' keys again; undone: the last step */
    K(CTUI_HK_ESC), DH, K("\x1a"), DH, BYE};

static const CTUI_HARNESS_STEP rollsysex_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), Q,
    /* the clip opened; shift+E past the velocities: the menu, SysEx */
    K(CTUI_HK_ENTER), DH, K("E"), DH, K(CTUI_HK_DOWN), K(CTUI_HK_DOWN),
    K(CTUI_HK_DOWN), K(CTUI_HK_DOWN), K(CTUI_HK_ENTER), DH,
    /* its keys: Enter's files, patch.syx put in at the cursor */
    K("A"), K(CTUI_HK_ENTER), DH, K(CTUI_HK_DOWN), K(CTUI_HK_ENTER), DH,
    /* the first a step along, then out */
    K("\x1b[1;2C"), DH, K(CTUI_HK_DELETE), DH,
    /* undone twice: moved back, then there again */
    K("\x1a"), DH, K("\x1a"), DH, BYE};

static const CTUI_HARNESS_STEP starter_steps[] = {
    CTUI_HS_UNTIL("Layers"), D,
    /* both tracks selected, deleted */
    K(SHIFT_DOWN), K(CTRL_DEL), D,
    /* a new one; the keyboard off, the picker: the instruments open, the
     * Synth searched */
    K(CTRL_SHIFT_T), D, K("M"), K("a"), D, K("synth"), K(CTUI_HK_ENTER), D,
    /* a clip; saved: the folder asked, then written */
    K(CTRL_SHIFT_M), D, K("\x13"), D, K(CTUI_HK_ENTER), CTUI_HS_UNTIL("Saved"),
    D,
    /* nothing unsaved: q quits at once */
    K("q"), CTUI_HS_ENDED, CTUI_HS_END};

static const CTUI_HARNESS_STEP browser_steps[] = {
    CTUI_HS_UNTIL("Layers"), Q,
    /* a new track; the browser: Music, the sample, loaded onto it */
    K(CTRL_SHIFT_T), K("\x02"), CTUI_HS_UNTIL("Music"), D, K(CTUI_HK_DOWN),
    K(CTUI_HK_ENTER), CTUI_HS_UNTIL("hit.wav"), D, K(CTUI_HK_DOWN),
    K(CTUI_HK_ENTER), CTUI_HS_UNTIL("rooted"), D,
    /* back to the Arrangement; undone: the track empty again */
    K(CTUI_HK_ESC), K("\x1a"), D, BYE};

/* a sample on a Sampler of its own; its title clicked, the next one goes
 * onto it; undone: the first again */
static const CTUI_HARNESS_STEP sampswap_steps[] = {
    CTUI_HS_UNTIL("Layers"),
    Q,
    K(CTRL_SHIFT_T),
    K("\x02"),
    CTUI_HS_UNTIL("Music"),
    K(CTUI_HK_DOWN),
    K(CTUI_HK_ENTER),
    CTUI_HS_UNTIL("hit.wav"),
    K(CTUI_HK_DOWN),
    K(CTUI_HK_ENTER),
    CTUI_HS_UNTIL("rooted"),
    D,
    CLICK(0, 45, 24),
    K(CTUI_HK_DOWN),
    K(CTUI_HK_ENTER),
    CTUI_HS_UNTIL("on the Sampler"),
    Q,
    D,
    K("\x1a"),
    D,
    BYE};

static const CTUI_HARNESS_STEP audio_steps[] = {
    CTUI_HS_UNTIL("Layers"), Q,
    /* an audio track; the browser: Music, take.wav (44.1 kHz) put on it
     * as a clip, converted */
    K("\x14"), D, K("\x02"), CTUI_HS_UNTIL("Music"), K(CTUI_HK_DOWN),
    K(CTUI_HK_ENTER), CTUI_HS_UNTIL("take.wav"), K(CTUI_HK_DOWN),
    K(CTUI_HK_DOWN), K(CTUI_HK_ENTER), CTUI_HS_UNTIL("converted"), D,
    /* back to the Arrangement: the clip opened -- its gain up a dB, its
     * fade in 20 ms longer, then back to its default; undone */
    K(CTUI_HK_ESC), K(CTUI_HK_ENTER), D, K(CTUI_HK_UP), K(CTUI_HK_UP),
    K(CTUI_HK_RIGHT), K(CTUI_HK_UP), K(CTUI_HK_UP), D, K(CTUI_HK_DELETE), D,
    K("\x1a"), D,
    /* its fade in's curve fuller (+0.10), its fade out's 100 ms longer and
     * its curve slower (-0.20) */
    K(CTUI_HK_RIGHT), K(CTUI_HK_UP), K(CTUI_HK_UP), D, K(CTUI_HK_RIGHT),
    K(CTUI_HK_UP), K(CTUI_HK_UP), K(CTUI_HK_UP), K(CTUI_HK_UP), K(CTUI_HK_UP),
    K(CTUI_HK_UP), K(CTUI_HK_UP), K(CTUI_HK_UP), K(CTUI_HK_UP), K(CTUI_HK_UP),
    K(CTUI_HK_RIGHT), K(CTUI_HK_DOWN), K(CTUI_HK_DOWN), K(CTUI_HK_DOWN),
    K(CTUI_HK_DOWN), D,
    /* its warp (d7: on, the loop's BPM guessed): off, on again; its BPM
     * doubled (read at half the speed on the song's 120: an octave
     * down, half as much of it in the clip) */
    K(CTUI_HK_RIGHT), K(CTUI_HK_DOWN), D, K(CTUI_HK_UP), K(CTUI_HK_RIGHT),
    K("*"), D,
    /* a warp marker (d7b) at the playhead, moved two 16ths on */
    K("m"), D, K("\x1b[1;3C"), K("\x1b[1;3C"), D,
    /* reversed (the marker mirrored with it), inverted; both undone */
    K(CTUI_HK_ESC), K(CTUI_HK_RIGHT), K(CTUI_HK_RIGHT), K(CTUI_HK_RIGHT),
    K(CTUI_HK_RIGHT), K(CTUI_HK_RIGHT), K(CTUI_HK_RIGHT), K(CTUI_HK_UP), D,
    K(CTUI_HK_RIGHT), K(CTUI_HK_UP), D, K("\x1a"), K("\x1a"), D,
    /* se2: the whole sample; its start 100 ms later, its end 50 ms
     * earlier; cropped to a new file; the clip again */
    K("W"), D, K(CTUI_HK_LEFT), K(CTUI_HK_LEFT), K(CTUI_HK_LEFT), K(CTUI_HK_UP),
    K(CTUI_HK_UP), K(CTUI_HK_UP), K(CTUI_HK_UP), K(CTUI_HK_UP), K(CTUI_HK_UP),
    K(CTUI_HK_UP), K(CTUI_HK_UP), K(CTUI_HK_UP), K(CTUI_HK_UP), D,
    K(CTUI_HK_RIGHT), K(CTUI_HK_DOWN), K(CTUI_HK_DOWN), K(CTUI_HK_DOWN),
    K(CTUI_HK_DOWN), K(CTUI_HK_DOWN), D, K("C"), CTUI_HS_UNTIL("Cropped"), D,
    K("W"), D,
    /* se3: a fifth up (rendered behind), then Tonal */
    K(CTUI_HK_LEFT), K(CTUI_HK_LEFT), K(CTUI_HK_LEFT), K(CTUI_HK_UP),
    K(CTUI_HK_UP), K(CTUI_HK_UP), K(CTUI_HK_UP), K(CTUI_HK_UP), K(CTUI_HK_UP),
    K(CTUI_HK_UP), CTUI_HS_GONE("rendering"), D, K(CTUI_HK_LEFT), K(CTUI_HK_UP),
    CTUI_HS_GONE("rendering"), D,
    /* the Arrangement: the clip split a beat in, the lanes taller; zoomed
     * in, its title says Tonal (cut at its end) */
    K(CTUI_HK_ESC), K(CTUI_HK_RIGHT), K("\x05"), K("\x1b="), K("\x1b="), D,
    K("="), K("="), K("="), D, BYE};

static const CTUI_HARNESS_STEP import_steps[] = {
    CTUI_HS_UNTIL("Layers"), Q,
    /* the browser: Music, song.dawproject (between the two WAVs) */
    K("\x02"), CTUI_HS_UNTIL("Music"), K(CTUI_HK_DOWN), K(CTUI_HK_ENTER),
    CTUI_HS_UNTIL("song.dawproject"), K(CTUI_HK_DOWN), K(CTUI_HK_DOWN), D,
    K(CTUI_HK_ENTER), CTUI_HS_UNTIL("Imported"), D,
    /* the Arrangement; the synth's track: its placeholder */
    K(CTUI_HK_ESC), K(CTUI_HK_DOWN), D, BYE};

static const CTUI_HARNESS_STEP library_steps[] = {
    CTUI_HS_UNTIL("Layers"), Q,
    /* the browser: Music, the project (◈) opened: its tracks */
    K("\x02"), CTUI_HS_UNTIL("Music"), K(CTUI_HK_DOWN), K(CTUI_HK_ENTER),
    CTUI_HS_UNTIL("fixture song"), K(CTUI_HK_DOWN), K(CTUI_HK_ENTER),
    CTUI_HS_UNTIL("Master"), K(CTUI_HK_DOWN), D,
    /* the first track's devices, back; the track imported */
    K(CTUI_HK_RIGHT), D, K(CTUI_HK_LEFT), K(CTUI_HK_ENTER),
    CTUI_HS_UNTIL("from fixture song"), D,
    /* the Arrangement: the track at the end */
    K(CTUI_HK_ESC), D, BYE};

static const CTUI_HARNESS_STEP libplace_steps[] = {
    CTUI_HS_UNTIL("Recent projects"), K(CTUI_HK_ESC), CTUI_HS_UNTIL("Layers"),
    Q,
    /* the browser: the Library place, nothing scanned; scanned */
    K("\x02"), CTUI_HS_UNTIL("Library"), K(CTUI_HK_DOWN), K(CTUI_HK_DOWN),
    K(CTUI_HK_ENTER), CTUI_HS_UNTIL("scans the projects"), D, K("r"),
    CTUI_HS_UNTIL("candidates in"), D,
    /* its devices: the first candidate, where it's used, back */
    K(CTUI_HK_END), K(CTUI_HK_ENTER), CTUI_HS_UNTIL("Tracker voice"),
    K(CTUI_HK_DOWN), D, K(CTUI_HK_RIGHT), CTUI_HS_UNTIL("A ·"), D,
    K(CTUI_HK_LEFT),
    /* saved as a preset, its name asked; brought in */
    K("s"), CTUI_HS_UNTIL("Preset name"), D, K(CTUI_HK_ENTER),
    CTUI_HS_UNTIL("Saved as"), D, K(CTUI_HK_ENTER), CTUI_HS_UNTIL("from A"), D,
    K(CTUI_HK_ESC), D, BYE};

static const CTUI_HARNESS_STEP cliplook_steps[] = {
    CTUI_HS_UNTIL("sine"), Q,
    /* a clip's menu: renamed; its colours' list, the second picked */
    CLICK(2, 32, 6), D, K("n"), D,
    K("\x7f\x7f\x7f\x7f\x7f\x7f\x7f\x7f"
      "Hook" CTUI_HK_ENTER),
    D, CLICK(2, 32, 6), K("r"), D, K(CTUI_HK_DOWN), K(CTUI_HK_ENTER), D,
    /* the track below selected: its colour shows, unlit */
    K(CTUI_HK_DOWN), D, K(CTUI_HK_UP),
    /* undone, both */
    K("\x1a"), K("\x1a"), D, BYE};

static const CTUI_HARNESS_STEP rollband_steps[] = {
    CTUI_HS_UNTIL("sine"), Q, K(CTUI_HK_ENTER), D,
    /* all selected and copied, none; a band from empty over a note */
    K("\x01"), K("\x03"), D, K(CTUI_HK_ESC), D, K("\x1b[<0;60;20M"),
    K("\x1b[<32;34;25M"), D, K("\x1b[<0;34;25m"), D,
    /* pasted at the cursor, undone */
    K("\x16"), D, K("\x1a"), D, BYE};

static const CTUI_HARNESS_STEP moves_steps[] = {
    CTUI_HS_UNTIL("sine"), Q,
    /* the first track down by a key; undone; dragged by its name under
     * the last (the line shown, then let go) */
    K("\x1b[1;7B"), D, K("\x1a"), D, K("\x1b[<0;8;5M"), K("\x1b[<32;8;10M"), D,
    K("\x1b[<0;8;10m"), D, K("\x1a"), D,
    /* two effects from the picker, the focus on the last, it moved left */
    K(F6), K("M"), K("a"), D, K("gate"), K(CTUI_HK_ENTER), K("a"), K("chorus"),
    K(CTUI_HK_ENTER), D, K(CTUI_HK_END), K("\x1b[1;3D"), D, K("\x1a"), D, BYE};

static const CTUI_HARNESS_STEP search_steps[] = {
    CTUI_HS_UNTIL("Layers"), Q,
    /* the browser, Music; hit searched, a word that's nowhere, Esc back */
    K("\x02"), D, K(CTUI_HK_DOWN), K(CTUI_HK_ENTER), D, K("/"),
    CTUI_HS_UNTIL("files to search"), K("hit"), D, K(CTUI_HK_ENTER), D, K("/"),
    K("x"), D, K(CTUI_HK_ESC), D, BYE};

static const CTUI_HARNESS_STEP autosave_steps[] = {
    /* what a session left: offered over the starter, restored (a track
     * the starter hasn't), unsaved: ctrl+Q asks */
    CTUI_HS_UNTIL("ended early"),
    D,
    K("r"),
    CTUI_HS_UNTIL("Restored"),
    CTUI_HS_GONE("Restore the"),
    D,
    K("\x11"),
    CTUI_HS_UNTIL("Unsaved"),
    K("\x11"),
    CTUI_HS_ENDED,
    CTUI_HS_END};

static const CTUI_HARNESS_STEP projects_steps[] = {
    /* the start screen (no recent ones): its Open, the Projects view */
    CTUI_HS_UNTIL("Recent projects"), D, K(CTUI_HK_DOWN), K(CTUI_HK_ENTER),
    CTUI_HS_UNTIL("PROJECTS"), D,
    /* the group (first), entered and left */
    K(CTUI_HK_ENTER), CTUI_HS_UNTIL("EP/"), D, K(CTUI_HK_LEFT), D,
    /* by name; the package (last) opened: unpacked beside it */
    K("s"), D, K(CTUI_HK_END), D, K(CTUI_HK_ENTER), CTUI_HS_UNTIL("Opened"), D,
    /* ctrl+O: the open one marked, the package with its folder now */
    K("\x0f"), CTUI_HS_UNTIL("PROJECTS"), D, K(CTUI_HK_ESC), D, BYE};

/* st4: the start screen at the start -- a recent project, one gone (Enter
 * says so, Del forgets it, the file written); left; File > Start screen
 * (the gone one stays forgotten), the project opened; File > New */
static const CTUI_HARNESS_STEP start_steps[] = {
    CTUI_HS_UNTIL("Recent projects"),
    D,
    K(CTUI_HK_DOWN),
    K(CTUI_HK_ENTER),
    D,
    K(CTUI_HK_DELETE),
    D,
    K(CTUI_HK_ESC),
    D,
    K("\x1b[21~"),
    D,
    K("r"),
    CTUI_HS_UNTIL("Recent projects"),
    D,
    K(CTUI_HK_ENTER),
    CTUI_HS_UNTIL("Opened"),
    D,
    K("\x1b[21~"),
    K("n"),
    CTUI_HS_UNTIL("A new project"),
    D,
    BYE};

/* st5: the fixture saved as a template (its name offered); the start
 * screen lists it, a new project from it (untitled); saved as it again:
 * asked over, kept */
static const CTUI_HARNESS_STEP templates_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), Q, K("\x1b[21~"), K("p"), D,
    K(CTUI_HK_ENTER), CTUI_HS_UNTIL("Saved as the template"), D, K("\x1b[21~"),
    K("r"), CTUI_HS_UNTIL("Recent projects"), K(CTUI_HK_DOWN), K(CTUI_HK_DOWN),
    K(CTUI_HK_DOWN), D, K(CTUI_HK_ENTER), CTUI_HS_UNTIL("from the template"), D,
    /* its name offered "new project": typed over as fixture's */
    K("\x1b[21~"), K("p"), K("\x7f\x7f\x7f\x7f\x7f\x7f\x7f\x7f\x7f\x7f\x7f"),
    K("fixture"), K(CTUI_HK_ENTER), D, K(CTUI_HK_ESC), D, BYE};

static const CTUI_HARNESS_STEP inputs_steps[] = {
    CTUI_HS_UNTIL("Layers"), Q,
    /* an audio track: its input the default source's 1/2; armed, In */
    K("\x14"), D, K(CTRL_SHIFT_R), K(CTRL_SHIFT_O), D,
    /* the picker: its second channel alone */
    K(CTRL_SHIFT_I), D, K(CTUI_HK_DOWN), K(CTUI_HK_DOWN), D, K(CTUI_HK_ENTER),
    D,
    /* disarmed; the input's change undone */
    K(CTRL_SHIFT_R), K("\x1a"), D, BYE};

/* m3: a MIDI track's input -- the picker's ports (the null driver's
 * keyboard), its channels, channel 2 picked; armed, In; In undone; an MPE
 * zone and its bend range */
static const CTUI_HARNESS_STEP midiin_steps[] = {
    CTUI_HS_UNTIL("Layers"), Q,
    /* a MIDI track (ctrl+alt+M, as kitty sends it): All ins */
    K("\x1b[109;7u"), D, K(CTRL_SHIFT_I), D, K(CTUI_HK_DOWN), K(CTUI_HK_DOWN),
    K(CTUI_HK_ENTER), D, K(CTUI_HK_DOWN), K(CTUI_HK_DOWN), K(CTUI_HK_ENTER), D,
    /* armed, its monitoring In; that undone (the input stays) */
    K(CTRL_SHIFT_R), K(CTRL_SHIFT_O), D, K("\x1a"), D,
    /* m7 e5a: the picker again, its port, the lower MPE zone (15 lines
     * past channel 2) */
    K(CTRL_SHIFT_I), K(CTUI_HK_ENTER), K(CTUI_HK_DOWN), K(CTUI_HK_DOWN),
    K(CTUI_HK_DOWN), K(CTUI_HK_DOWN), K(CTUI_HK_DOWN), K(CTUI_HK_DOWN),
    K(CTUI_HK_DOWN), K(CTUI_HK_DOWN), K(CTUI_HK_DOWN), K(CTUI_HK_DOWN),
    K(CTUI_HK_DOWN), K(CTUI_HK_DOWN), K(CTUI_HK_DOWN), K(CTUI_HK_DOWN),
    K(CTUI_HK_DOWN), D, K(CTUI_HK_ENTER), D,
    /* its bend range: 24 semitones, a step above MPE's 48 */
    K(CTUI_HK_UP), K(CTUI_HK_ENTER), D, BYE};

/* m5b: Edit > SysEx... (receiving: the null driver's keyboard listened
 * to), closed; the browser's patch.syx: the send box, the gap up, sent
 * to the null driver's port, closed */
static const CTUI_HARNESS_STEP sysex_steps[] = {CTUI_HS_UNTIL("Layers"),
                                                Q,
                                                K("\x1b[21~"),
                                                K(CTUI_HK_RIGHT),
                                                D,
                                                K("e"),
                                                D,
                                                K(CTUI_HK_ESC),
                                                D,
                                                K("\x02"),
                                                CTUI_HS_UNTIL("Music"),
                                                K(CTUI_HK_DOWN),
                                                K(CTUI_HK_ENTER),
                                                CTUI_HS_UNTIL("patch.syx"),
                                                K(CTUI_HK_DOWN),
                                                K(CTUI_HK_DOWN),
                                                K(CTUI_HK_ENTER),
                                                D,
                                                K("+"),
                                                D,
                                                K(CTUI_HK_ENTER),
                                                CTUI_HS_UNTIL("messages sent"),
                                                D,
                                                K(CTUI_HK_ESC),
                                                D,
                                                BYE};

/* m6: the browser's song.mid into the song; undone */
static const CTUI_HARNESS_STEP midifile_steps[] = {CTUI_HS_UNTIL("Layers"),
                                                   Q,
                                                   K("\x02"),
                                                   CTUI_HS_UNTIL("Music"),
                                                   K(CTUI_HK_DOWN),
                                                   K(CTUI_HK_ENTER),
                                                   CTUI_HS_UNTIL("song.mid"),
                                                   K(CTUI_HK_DOWN),
                                                   K(CTUI_HK_DOWN),
                                                   K(CTUI_HK_ENTER),
                                                   D,
                                                   K(CTUI_HK_ESC),
                                                   D,
                                                   K("\x1a"),
                                                   D,
                                                   K("\x02"),
                                                   K("\x1b[13;2u"),
                                                   CTUI_HS_UNTIL("Imported"),
                                                   D,
                                                   BYE};

/* m6b: File > Export MIDI..., exported; a clip's menu's, exported */
static const CTUI_HARNESS_STEP midiexport_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), Q, K("\x1b[21~"), D, K("m"), D,
    K(CTUI_HK_ENTER), CTUI_HS_UNTIL("Exported"), D,
    /* the sine's clip's menu: Export MIDI...; its box, exported */
    CTUI_HS_RCLICK(35, 6), D, K("x"), D, K(CTUI_HK_ENTER),
    CTUI_HS_UNTIL("sine.mid"), D, BYE};

/* File > Project info...: two fields typed, closed, one undone */
static const CTUI_HARNESS_STEP info_steps[] = {CTUI_HS_UNTIL("fixture.utrk"),
                                               Q,
                                               K("\x1b[21~"),
                                               D,
                                               K("i"),
                                               D,
                                               K(CTUI_HK_ENTER),
                                               K("Night Bus"),
                                               D,
                                               K(CTUI_HK_ENTER),
                                               K(CTUI_HK_DOWN),
                                               K(CTUI_HK_ENTER),
                                               K("n\xc3\xa9uro \xe2\x9c\x93"),
                                               K(CTUI_HK_ENTER),
                                               D,
                                               K(CTUI_HK_ESC),
                                               K("\x1a"),
                                               D,
                                               K("\x1b[21~"),
                                               D,
                                               K("i"),
                                               D,
                                               K(CTUI_HK_ESC),
                                               BYE};

/* File > Settings...: autosave a step on, Audio's threads typed, the
 * theme stepped live (classic: win95's look) and back to its default,
 * closed; ctrl+, opens it again on the section it was left on */
static const CTUI_HARNESS_STEP settings_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"),
    Q,
    K("\x1b[21~"),
    D,
    K("t"),
    D,
    K(CTUI_HK_RIGHT),
    D,
    K(CTUI_HK_TAB),
    K(CTUI_HK_DOWN),
    K(CTUI_HK_DOWN),
    K(CTUI_HK_ENTER),
    K("\x15"),
    K("4"),
    K(CTUI_HK_ENTER),
    D,
    K(CTUI_HK_TAB),
    K(" "),
    D,
    K(CTUI_HK_DELETE),
    D,
    K(CTUI_HK_ESC),
    D,
    K("\x1b[44;5u"),
    D,
    K(CTUI_HK_ESC),
    BYE};

/* Settings > Keys: Save given ctrl+W, then Save as asking for it too --
 * Save's, a second Enter takes it over (Save left with none); the File
 * menu's and the help's keys follow; Save back to its defaults (Del) */
static const CTUI_HARNESS_STEP keys_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"),
    Q,
    K("\x1b[44;5u"),
    K(CTUI_HK_TAB),
    K(CTUI_HK_TAB),
    K(CTUI_HK_TAB),
    D,
    K(CTUI_HK_DOWN CTUI_HK_DOWN CTUI_HK_DOWN CTUI_HK_DOWN CTUI_HK_DOWN
          CTUI_HK_DOWN CTUI_HK_DOWN),
    K(CTUI_HK_ENTER),
    D,
    K("\x17"),
    D,
    K(CTUI_HK_DOWN),
    K(CTUI_HK_ENTER),
    K("\x17"),
    D,
    K(CTUI_HK_ENTER),
    D,
    K(CTUI_HK_ESC),
    K("\x1b[21~"),
    D,
    K(CTUI_HK_ESC),
    K(CTUI_HK_ESC),
    K("?"),
    K(CTUI_HK_END),
    D,
    K(CTUI_HK_ESC),
    K("\x1b[44;5u"),
    K(CTUI_HK_UP),
    K(CTUI_HK_DELETE),
    D,
    K(CTUI_HK_ESC),
    BYE};

static const CTUI_HARNESS_STEP external_steps[] = {
    CTUI_HS_UNTIL("Layers"), Q,
    /* a MIDI track (ctrl+alt+M, as kitty sends it), an instrument */
    K("\x1b[109;7u"), D, K(F6), K("M"), K("a"), K("external"), K(CTUI_HK_ENTER),
    D,
    /* its input, then its port */
    K("K"), D, K(CTUI_HK_DOWN), K(CTUI_HK_ENTER), D, K("k"), D, K(CTUI_HK_DOWN),
    K(CTUI_HK_ENTER), D, BYE};

static const CTUI_HARNESS_STEP record_steps[] = {
    CTUI_HS_UNTIL("Layers"), Q,
    /* an audio track armed; the record button, the count-in, punch */
    K("\x14"), K(CTRL_SHIFT_R), K(F9), D, K(SHIFT_F9), D, K(SHIFT_F9),
    K(SHIFT_F9), Q,
    /* the first bar's brace (looped, then not: kept), punch on */
    K("\x0c"), K("\x0c"), K(CTRL_F9), D,
    /* played past the bar, stopped: the take placed, the bar's */
    K(" "), CTUI_HS_WAIT(2600), K(" "), CTUI_HS_UNTIL("Recorded"),
    CTUI_HS_CLICK(28, 4), D,
    /* undone */
    K("\x1a"), D, BYE};

static const CTUI_HARNESS_STEP midirec_steps[] = {
    CTUI_HS_UNTIL("Layers"), Q,
    /* the MIDI track armed; recording: two notes on the keyboard (where
     * they land is the clock's: only the message waited for) */
    K(CTRL_SHIFT_R), D, K(F9), K(" "), CTUI_HS_WAIT(400), TAP(97),
    CTUI_HS_WAIT(300), TAP(100), CTUI_HS_WAIT(300), K(" "),
    CTUI_HS_UNTIL("Recorded 2 notes on Synth"),
    /* undone, the playhead back at the start */
    K("\x1a"), CTUI_HS_CLICK(28, 4), D,
    /* a clip, its notes; stopped and armed: two by step input */
    K(CTRL_SHIFT_M), K(CTUI_HK_ENTER), D, TAP(97), TAP(103), D,
    /* undone */
    K("\x1a"), K("\x1a"), D, BYE};

#define CTRL_ENTER "\x1b[13;5u"
#define CTRL_ALT_U "\x1b[117;7u"

static const CTUI_HARNESS_STEP takes_steps[] = {
    CTUI_HS_UNTIL("Layers"), Q,
    /* an audio track armed, the first bar looped; recorded 2.5 passes */
    K("\x14"), K(CTRL_SHIFT_R), K("\x0c"), K(F9), K(" "), CTUI_HS_WAIT(5000),
    K(" "), CTUI_HS_UNTIL("takes on lanes"), CTUI_HS_CLICK(28, 4),
    /* the third take (cut short where it stopped: the clock's) deleted */
    K(CTUI_HK_DOWN), K(CTUI_HK_DOWN), K(CTUI_HK_DOWN), K(CTRL_DEL), Q,
    /* Take 1 comped whole, then Take 2's first grid step */
    K(CTUI_HK_UP), K(CTUI_HK_ENTER), D, K(CTUI_HK_DOWN), K(CTRL_ENTER), D,
    /* the lanes hidden */
    K(CTRL_ALT_U), D, BYE};

static const CTUI_HARNESS_STEP mixer_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), Q, K("M"),
    /* the Mixer: the first strip's fader up, the next's panned right,
     * muted; the master's (past the last) down 6 dB typed */
    K(CTUI_HK_TAB), D, K(CTUI_HK_UP), K(CTUI_HK_PGUP), K(CTUI_HK_RIGHT),
    K(ALT_RIGHT), K(ALT_RIGHT), K("m"), D, K(CTUI_HK_END), K(CTUI_HK_ENTER),
    K("-6" CTUI_HK_ENTER), D,
    /* the first strip's fader dragged down, its solo clicked; undone
     * twice; Del: 0 dB again */
    DRAG(3, 13, 3, 17), K("\x1b[<0;4;9M\x1b[<0;4;9m"), D, K("\x1a"), K("\x1a"),
    D, K(CTUI_HK_HOME), K(CTUI_HK_DELETE), D,
    /* the help; Tab: the Arrangement again */
    K("?"), D, K(CTUI_HK_ESC), Q, K(CTUI_HK_TAB), D, BYE};

static const CTUI_HARNESS_STEP returns_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), Q, K("M"),
    /* two returns (ctrl+alt+T), the Arrangement's lanes; the Mixer */
    K(CTRL_ALT_T), K(CTRL_ALT_T), D, K(CTUI_HK_TAB), D,
    /* the first track's send A up (alt+down twice: the pan, then A),
     * its B by a click and a drag; A's Pre */
    K(CTUI_HK_HOME), K(ALT_DOWN), K(ALT_DOWN), K(CTUI_HK_PGUP), K(CTUI_HK_PGUP),
    K(CTUI_HK_PGUP), D, DRAG(4, 10, 4, 5), D, K(CTUI_HK_END), K(CTUI_HK_LEFT),
    K(CTUI_HK_LEFT), K("P"), D,
    /* undone: Pre, the drag; the help */
    K("\x1a"), K("\x1a"), D, K("?"), D, K(CTUI_HK_ESC), Q, BYE};

static const CTUI_HARNESS_STEP retinto_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), Q, K("M"),
    /* a return (ctrl+alt+T); the first track grouped (ctrl+G) */
    K(CTRL_ALT_T), K(CTUI_HK_UP), K(CTUI_HK_UP), K(CTUI_HK_UP), K("\x07"), D,
    /* the return's header menu: Output, into the group */
    CTUI_HS_RCLICK(3, 13), D, K("p"), D, K(CTUI_HK_DOWN), K(CTUI_HK_ENTER), D,
    /* the Mixer: sine's send into A, kick's and tri's none */
    K(CTUI_HK_TAB), D,
    /* a Receive on tri (the picker); its title's menu: Sidechain from */
    K(CTUI_HK_TAB), K(CTUI_HK_UP), K(F6), K("a"), K("receive"),
    K(CTUI_HK_ENTER), D, CTUI_HS_RCLICK(26, 24), D, K("m"), D,
    /* from sine (its source on the panel's edge); after its mixer */
    K(CTUI_HK_DOWN), K(CTUI_HK_DOWN), K(CTUI_HK_ENTER), D,
    CTUI_HS_RCLICK(26, 24), K("m"), K(CTUI_HK_END), K(CTUI_HK_ENTER), D, BYE};

static const CTUI_HARNESS_STEP drumret_steps[] = {
    CTUI_HS_UNTIL("Layers"), Q,
    /* a new MIDI track, a drum rack on it (the picker's Pad Rack) */
    K(CTRL_SHIFT_T), K("M"), K("a"), K("pad rack"), K(CTUI_HK_ENTER), D,
    /* the devices: two returns (ctrl+alt+T), the first shown; its Pre */
    K(F6), K(CTRL_ALT_T), K(CTRL_ALT_T), D, K("\x1b[<0;7;34M\x1b[<0;7;34m"), D,
    K("\x1b[<0;29;34M\x1b[<0;29;34m"), D,
    /* A deleted (B now A), undone */
    K(CTRL_DEL), D, K("\x1a"), D, BYE};

/* a ctrl+drag from (c0, r0) to (c1, r1): a time selection */
#define CTRL_DRAG(c0, r0, c1, r1)                                              \
  K("\x1b[<16;" #c0 ";" #r0 "M"), K("\x1b[<48;" #c1 ";" #r1 "M"),              \
      K("\x1b[<16;" #c1 ";" #r1 "m")

static const CTUI_HARNESS_STEP automation_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), Q, K("M"),
    /* automation on: the sine's volume; a point at 1.1, another four
     * steps on, lowered; the segment bent */
    K("A"), D, K(CTUI_HK_ENTER), K(CTUI_HK_RIGHT), K(CTUI_HK_RIGHT),
    K(CTUI_HK_RIGHT), K(CTUI_HK_RIGHT), K(ALT_DOWN), K(ALT_DOWN), K(ALT_DOWN),
    K(ALT_DOWN), K(ALT_DOWN), K(ALT_DOWN), K(ALT_DOWN), K(ALT_DOWN), D,
    K(CTUI_HK_LEFT), K(CTRL_ALT_UP), K(CTRL_ALT_UP), K(CTRL_ALT_UP), D,
    /* its curve type: a hold (J three times), stairs; round to a curve */
    K("J"), K("J"), K("J"), D, K("J"), D, K("J"), K("J"), K("J"), K("J"), D,
    /* the point moved a step on; a click makes one on the kick's lane */
    K(CTUI_HK_RIGHT), K(SHIFT_RIGHT), D, K("\x1b[<0;60;8M\x1b[<0;60;8m"), D,
    /* E: the sine's pan; the devices' first knob: its lane */
    K(CTUI_HK_UP), K("E"), D,
    /* alt+E: its lanes' menu; the Mixer's, the volume picked; E: the pan
     * again */
    K("\x1b"
      "e"),
    D, K("m"), D, K(CTUI_HK_ENTER), D, K("E"), K(F6), D, K(CTUI_HK_ESC), D,
    /* the sine's fader moved in the Mixer: overridden (↺), R back; A
     * off */
    K(CTUI_HK_TAB), K(CTUI_HK_HOME), K(CTUI_HK_UP), D, K("R"), D,
    /* Automation Arm on (∿), off */
    K(ALT_F9), D, K(ALT_F9), K(CTUI_HK_TAB), K("A"), D,
    /* A on: a stretch of the kick's lane copied; a click further on (a
     * point there, the selection dropped), pasted there; the pasted
     * point's menu: Delete point */
    K("A"), CTRL_DRAG(50, 8, 70, 8), K("\x03"), D, CLICK(0, 90, 8), K("\x16"),
    D, CTUI_HS_RCLICK(102, 8), D, K("l"), D, BYE};

static const CTUI_HARNESS_STEP export_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), Q, K("M"),
    /* the dialog; FLAC, 16 bits, normalized to -14 LUFS, stems */
    K(CTRL_SHIFT_E), D, K(CTUI_HK_DOWN), K(CTUI_HK_DOWN), K(CTUI_HK_RIGHT),
    K(CTUI_HK_DOWN), K(CTUI_HK_LEFT), K(CTUI_HK_DOWN), K(CTUI_HK_DOWN),
    K(CTUI_HK_DOWN), K(CTUI_HK_RIGHT), K(CTUI_HK_RIGHT), K(CTUI_HK_RIGHT),
    K(CTUI_HK_DOWN), K(CTUI_HK_RIGHT), D,
    /* exported (into ~/Music/ctui-daw/Exports) */
    K(CTUI_HK_DOWN), K(CTUI_HK_DOWN), K(CTUI_HK_DOWN), K(CTUI_HK_ENTER),
    CTUI_HS_UNTIL("Exported"), D, BYE};

static const CTUI_HARNESS_STEP fm_steps[] = {
    CTUI_HS_UNTIL("Layers"), Q,
    /* a new track, FM on it: its panel */
    K(CTRL_SHIFT_T), K("M"), K("a"), Q, K("fm"), K(CTUI_HK_ENTER), D,
    /* the devices: the algorithm stepped up, undone */
    K(F6), K(CTUI_HK_UP), D, K("\x1a"), D,
    /* the last knob (back from the first): the matrix, the sources */
    K(CTUI_HK_LEFT), D,
    /* e on the first knob again: FM's view (d8d), A picked; its decay's
     * corner dragged down and back (a lower sustain, a shorter decay) */
    K(CTUI_HK_RIGHT), K("e"), D, DRAG(46, 27, 40, 32), D,
    /* B clicked; its partials (Tab), the second raised: the sine made the
     * user wave */
    K("\x1b[<0;11;31M\x1b[<0;11;31m"), K(CTUI_HK_TAB), K(CTUI_HK_RIGHT),
    K(CTUI_HK_UP), K(CTUI_HK_UP), K(CTUI_HK_UP), D,
    /* the next algorithm; the filter's envelope (5), its decay's time up */
    K(CTUI_HK_PGDN), K("5"), K(CTUI_HK_RIGHT), K("\x1b[1;2C"), K("\x1b[1;2C"),
    D, K(CTUI_HK_ESC), D,
    /* folding (d10a): B's folded column double-clicked open; the title
     * double-clicked, FM folded to it; again, back */
    K("\x1b[<0;108;28M\x1b[<0;108;28m\x1b[<0;108;28M\x1b[<0;108;28m"), D,
    K("\x1b[<0;10;25M\x1b[<0;10;25m\x1b[<0;10;25M\x1b[<0;10;25m"), D,
    K("\x1b[<0;3;31M\x1b[<0;3;31m\x1b[<0;3;31M\x1b[<0;3;31m"), D, BYE};

/* the wheel over knobs: only the focused one turns */
static const CTUI_HARNESS_STEP wheel_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), Q, K(F6), K("M"), D, K("\x1b[<64;35;17M"), D,
    CLICK(0, 35, 17), K("\x1b[<64;35;17M"), D, CLICK(0, 60, 21),
    K("\x1b[<64;35;17M"), D, CLICK(0, 35, 17), K(CTUI_HK_ESC), D,
    /* the Mixer's: the wheel over the first fader (not held: nothing),
     * the fader clicked and wheeled (a step), a click off the strips,
     * the wheel again (nothing) */
    K(CTUI_HK_TAB), K("\x1b[<64;3;9M"), D, CLICK(0, 3, 9), K("\x1b[<64;3;9M"),
    D, CLICK(0, 50, 9), K("\x1b[<64;3;9M"), D, BYE};

/* a time selection: copied and pasted, the ruler's deleted, a clip */
static const CTUI_HARNESS_STEP range_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), Q,
    /* sine and kick from beat 2 to bar 2; its menu: copied */
    CTRL_DRAG(32, 5, 44, 7), D, CLICK(2, 36, 7), D, K("c"),
    /* the cursor at bar 3 on sine (a click: the selection dropped),
     * pasted: both tracks there, selected */
    CLICK(0, 60, 5), D, K("\x16"), D,
    /* the ruler's bar 1 beats 1-2 over every track; its menu, deleted */
    CTRL_DRAG(28, 4, 35, 4), CLICK(2, 30, 4), D, K("e"), D, K("\x1a"), D,
    /* tri's empty bar 4: a MIDI clip its size from its menu */
    CTRL_DRAG(76, 9, 91, 9), CLICK(2, 80, 9), D, K("h"), D, BYE};

/* the time's edits over every track: silence put in, deleted; a bar
 * duplicated, undone; copied and pasted with its time */
static const CTUI_HARNESS_STEP time_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), Q,
    /* the ruler's bar 1: a bar of silence there (the song a bar on),
     * then that bar deleted (back) */
    CTRL_DRAG(28, 4, 43, 4), D, K(CTRL_I), D, K(CTRL_SHIFT_DEL), D,
    /* bar 1 duplicated after it (what's after a bar on); undone */
    CTRL_DRAG(28, 4, 43, 4), K(CTRL_SHIFT_D), D, K("\x1a"), D,
    /* copied; the cursor at bar 4, pasted with its time */
    K("\x03"), CLICK(0, 76, 5), K(CTRL_SHIFT_V), D, BYE};

#define BACK7 "\x7f\x7f\x7f\x7f\x7f\x7f\x7f\x7f"

/* refinements round 2: the mouse's menus, the tempo, the grid, the key */
static const CTUI_HARNESS_STEP menus_steps[] = {
    CTUI_HS_UNTIL("Layers"), Q,
    /* an empty lane's menu (bar 2 of Synth): a MIDI clip inserted */
    CLICK(2, 44, 6), D, K("c"), D,
    /* a double click on bar 4's empty lane: another clip */
    CLICK(0, 76, 6), CLICK(0, 76, 6), D,
    /* the first clip's menu */
    CLICK(2, 47, 6), D, K(CTUI_HK_ESC),
    /* the ruler's menu at bar 3: 100 BPM in 3/4 from there */
    CLICK(2, 60, 4), D, K("t"), D, K(BACK7 "100 3/4" CTUI_HK_ENTER), D,
    /* the transport's tempo clicked: 140 typed; the meter wheeled down */
    CLICK(0, 10, 2), K(BACK7 "140" CTUI_HK_ENTER), D, K("\x1b[<65;20;2M"), D,
    /* the grid fixed (ctrl+5), triplets (ctrl+3); the ruler's grid menu */
    K("\x1b[53;5u"), K("\x1b[51;5u"), D, CLICK(0, 24, 4), D, K(CTUI_HK_ESC),
    /* the key's menu (the transport's): A minor (its scales' list), locked */
    CLICK(0, 36, 2), D, K("r"), D, K(CTUI_HK_END), K(CTUI_HK_UP), K(CTUI_HK_UP),
    K(CTUI_HK_ENTER), CLICK(0, 36, 2), K("s"), K(CTUI_HK_DOWN), K(CTUI_HK_DOWN),
    D, K(CTUI_HK_ENTER), CLICK(0, 36, 2), K("l"), D,
    /* the first clip's notes (a double click): the rows out of key; an
     * empty cell's menu, a note added there (A3) */
    CLICK(0, 47, 6), CLICK(0, 47, 6), D, CLICK(2, 12, 23), D, K("a"), D,
    /* draw mode (b): a note drawn on G3 a beat long; up a degree (A3:
     * the key's); its velocity dragged down */
    K("b"), DRAG(20, 25, 31, 25), D, K("\x1b[1;2A"), D, K("\x1b[<0;20;32M"),
    K("\x1b[<32;20;34M"), K("\x1b[<0;20;34m"), D,
    /* the Arrangement: + Audio; the devices' + : a menu of what to add, a
     * submenu per category; Analyzers' first added */
    K(CTUI_HK_ESC), K(CTUI_HK_ESC), CLICK(0, 10, 9), D, CLICK(0, 3, 26), D,
    K(CTUI_HK_DOWN), K(CTUI_HK_ENTER), D, K(CTUI_HK_ENTER), D, BYE};

/* d9c: latency shown -- a limiter's on its title, the Mixer's row and
 * total; the track menu's Reduced latency when monitoring */
static const CTUI_HARNESS_STEP latency_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), Q, K("M"),
    /* a limiter on the first track (searched in the picker: the Limiter
     * before the Mastering Limiter) */
    K(F6), K("a"), K("limiter"), K(CTUI_HK_ENTER), D,
    /* its lookahead focused (a click), up to 6 ms (the wheel) while it
     * plays: built again for it */
    CLICK(0, 33, 27), K("\x1b[<64;33;27M"), CTUI_HS_WAIT(300), D,
    /* the Mixer: its row, the song's total; a strip's menu, the option
     * on */
    K(CTUI_HK_ESC), K(CTUI_HK_TAB), D, CLICK(2, 3, 6), D, K("l"), D, BYE};

/* d9e: a track frozen from its header's menu -- the box, then ❄ and its
 * clips icy, its devices greyed and locked, the Mixer's ❄, the menu's
 * Unfreeze and tail; unfrozen */
static const CTUI_HARNESS_STEP freeze_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), Q, K("M"),
    /* sine's header menu: Freeze track */
    CLICK(2, 3, 5), D, K("f"), CTUI_HS_UNTIL("frozen (its tail"), D,
    /* its devices: greyed; a knob stepped: locked */
    K(F6), K(CTUI_HK_RIGHT), K(CTUI_HK_UP), D, K(CTUI_HK_ESC),
    /* the Mixer's strip; its menu: Unfreeze, the tail's choices */
    K(CTUI_HK_TAB), D, K(CTUI_HK_TAB), CLICK(2, 3, 5), D, K("z"), D,
    K(CTUI_HK_ESC), K(CTUI_HK_ESC),
    /* unfrozen */
    CLICK(2, 3, 5), K("f"), D, BYE};

/* d9f: sine frozen, flattened (an audio track of its file), undone;
 * bounced to a new track under it */
static const CTUI_HARNESS_STEP bounce_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), Q, K("M"), CLICK(2, 3, 5), K("f"),
    CTUI_HS_UNTIL("frozen (its tail"), Q,
    /* its menu: Flatten */
    CLICK(2, 3, 5), D, K("t"), D,
    /* undone: frozen again */
    K("\x1a"), D,
    /* Bounce to new track */
    CLICK(2, 3, 5), K("b"), CTUI_HS_UNTIL("bounced to"), D, BYE};

/* the tempo lane: points made, ramped, dragged, taken out */
static const CTUI_HARNESS_STEP tempo_steps[] = {
    CTUI_HS_UNTIL("Layers"), Q, K("\x1bt"), D,
    /* a point high at col 60, one low at col 90 */
    CLICK(0, 60, 5), D, CLICK(0, 90, 7), D,
    /* the first point's menu: a ramp to the next */
    CLICK(2, 28, 6), D, K("r"), D,
    /* the low point dragged up a row */
    DRAG(90, 7, 90, 6), D,
    /* the high one out (a double click), undone */
    CLICK(0, 60, 5), CLICK(0, 60, 5), D, K("\x1a"), D,
    /* hidden */
    K("\x1bt"), D, BYE};

static const CTUI_HARNESS_STEP modulation_steps[] = {
    CTUI_HS_UNTIL("Layers"), Q,
    /* a new track, the synth on it: its views, its matrix */
    K(CTRL_SHIFT_T), K("M"), K("a"), Q, K("synth"), K(CTUI_HK_ENTER), D,
    /* LFO 1 dragged onto the cutoff: a row (its amount 25 %), the ring's
     * mark */
    DRAG(89, 27, 40, 27), D,
    /* the cutoff's menu (a right click): its lane added; the menu again */
    K("\x1b[<2;40;27M"), K("\x1b[<2;40;27m"), D, K("a"), D, K("\x1b[<2;40;27M"),
    K("\x1b[<2;40;27m"), D, K(CTUI_HK_ESC), D,
    /* the new row's target: its list (a click), grouped by the knobs' */
    K("\x1b[<0;153;29M\x1b[<0;153;29m"), D, K(CTUI_HK_ESC), BYE};

#define CTRL_UP "\x1b[1;5A"

static const CTUI_HARNESS_STEP lfo_steps[] = {
    CTUI_HS_UNTIL("Layers"), Q,
    /* the synth on a new track; LFO 1's view clicked: its editor, the
     * sine dim */
    K(CTRL_SHIFT_T), K("M"), K("a"), Q, K("synth"), K(CTUI_HK_ENTER), Q,
    K("\x1b[<0;89;27M\x1b[<0;89;27m"), D,
    /* Enter: the sine as points; at 1/4 its peak lowered, its segment
     * bent; a point clicked in at 9/16, low */
    K(CTUI_HK_ENTER), K(CTUI_HK_RIGHT), K(CTUI_HK_RIGHT), K(CTUI_HK_RIGHT),
    K(CTUI_HK_RIGHT), K(CTUI_HK_DOWN), K(CTUI_HK_DOWN), K(CTUI_HK_DOWN),
    K(CTRL_UP), K(CTRL_UP), D, K("\x1b[<0;120;37M\x1b[<0;120;37m"), D,
    /* 5: a square instead; undone; Esc: the devices, the view drawn */
    K("5"), D, K("\x1a"), D, K(CTUI_HK_ESC), D, BYE};

/* the Plugins place (d6c1): the suites' VST3 alone in the sandbox's
 * plugins (scanned behind as the screen starts); its sine onto a track
 * of its own, its gain after it */
static const CTUI_HARNESS_STEP plugins_steps[] = {
    CTUI_HS_UNTIL("Layers"), Q, K("\x02"), CTUI_HS_UNTIL("Plugins"),
    K(CTUI_HK_END), K(CTUI_HK_ENTER), CTUI_HS_UNTIL("Instruments"), D,
    K(CTUI_HK_DOWN), K(CTUI_HK_DOWN), K(CTUI_HK_ENTER),
    CTUI_HS_UNTIL("ctui-daw tests"), K(CTUI_HK_DOWN), K(CTUI_HK_ENTER),
    CTUI_HS_UNTIL("Test Sine"), K(CTUI_HK_DOWN), D, K(CTUI_HK_ENTER),
    CTUI_HS_UNTIL("Test Sine: 6 parameters"), D,
    /* the effects: the gain after the sine */
    K(CTUI_HK_LEFT), K(CTUI_HK_LEFT), K(CTUI_HK_UP), K(CTUI_HK_ENTER),
    CTUI_HS_UNTIL("ctui-daw tests"), K(CTUI_HK_DOWN), K(CTUI_HK_ENTER),
    CTUI_HS_UNTIL("Test Gain"), K(CTUI_HK_DOWN), K(CTUI_HK_ENTER),
    CTUI_HS_UNTIL("Test Gain: 5 parameters"), D, K(CTUI_HK_ESC), D,
    /* the keyboard off; the gain's parameters (d6c2): its text, Hang
     * found and taken off the panel, a value moved, closed */
    K("M"), K("c"), CTUI_HS_UNTIL("PARAMETERS"), D, K("ha"), D,
    K(CTUI_HK_ENTER), D, K(CTUI_HK_ESC), K(CTUI_HK_UP), K(CTUI_HK_UP),
    K(CTUI_HK_UP), K(CTUI_HK_LEFT), D, K(CTUI_HK_ESC), D, BYE};

/* session 97: a track's colour from its header's menu; the
 * Arrangement's overviews (its scrollbars over the clips in miniature) */
static const CTUI_HARNESS_STEP colours_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), Q,
    /* the first track's header: its menu, Colour, Orange */
    CLICK(2, 5, 5), D, K("o"), D, K("o"), D,
    /* undone: the palette's again */
    K("\x1a"), D,
    /* zoomed in four times, the lanes taller three times */
    K("===="), K("\x1b=\x1b=\x1b="), D,
    /* the song's overview clicked near its end */
    CLICK(0, 100, 18), D, BYE};

/* a return's track preset (Presets/tracks, seeded) loaded into kick by
 * shift+Enter: its devices after kick's, no track added; undone */
static const CTUI_HARNESS_STEP intotrack_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), Q,
    /* kick; the browser: Presets, tracks, the return's preset */
    K(CTUI_HK_DOWN), K("\x02"), CTUI_HS_UNTIL("Presets"), K(CTUI_HK_DOWN),
    K(CTUI_HK_DOWN), K(CTUI_HK_DOWN), K(CTUI_HK_ENTER), CTUI_HS_UNTIL("tracks"),
    K(CTUI_HK_DOWN), K(CTUI_HK_ENTER), CTUI_HS_UNTIL("Space"), K(CTUI_HK_DOWN),
    D,
    /* shift+Enter: into kick, after its voice */
    K("\x1b[13;2u"), CTUI_HS_UNTIL("into kick"), D,
    /* the devices; undone: kick's voice alone */
    K(CTUI_HK_ESC), D, K("\x1a"), D, BYE};

/* the menu bar's menus, then tracks picked apart and grouped */
static const CTUI_HARNESS_STEP select_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), D,
    /* a click on File, Right to Edit, Esc; F10 */
    CLICK(0, 13, 1), D, K(CTUI_HK_RIGHT), D, K(CTUI_HK_ESC), D, K("\x1b[21~"),
    D, K(CTUI_HK_ESC),
    /* the bar shut: a header's menu is its own, Right stays in it */
    K("\x1b[<2;8;5M"), K("\x1b[<2;8;5m"), D, K(CTUI_HK_RIGHT), D,
    K(CTUI_HK_ESC), D, K(CTUI_HK_ESC),
    /* ctrl+click the first and the third header, ctrl+G, undone, redone
     * (ctrl+Y), undone again */
    K("\x1b[<16;8;5M"), K("\x1b[<16;8;5m"), K("\x1b[<16;8;9M"),
    K("\x1b[<16;8;9m"), D, K("\x07"), D, K("\x1a"), D, K("\x19"), D, K("\x1a"),
    D,
    /* kitty's chords as ctrl+alt, sent as kitty sends them (screen_keys.c's
     * chord()): R arms the track, M a new MIDI track */
    K("\x1b[114;7u"), D, K("\x1b[109;7u"), D, BYE};

/* several tracks dragged by one of them; the Mixer's strips picked */
static const CTUI_HARNESS_STEP picks_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"), D,
    /* ctrl+click the first (sine) and the third (tri) header */
    K("\x1b[<16;8;5M"), K("\x1b[<16;8;5m"), K("\x1b[<16;8;9M"),
    K("\x1b[<16;8;9m"), D,
    /* sine's name dragged below the last track: both go, kick first */
    K("\x1b[<0;8;5M"), K("\x1b[<32;8;8M"), K("\x1b[<32;8;12M"), D,
    K("\x1b[<0;8;12m"), D,
    /* a plain click on one of the two (sine, now second): it alone */
    CLICK(0, 8, 7), D,
    /* the Mixer (kick, sine, tri): a plain click on sine, ctrl+click tri,
     * alt+click kick (the run tri..kick), a right click on sine (the
     * menu: the tracks), Esc */
    K("\t"), D, CLICK(0, 12, 5), D, CLICK(16, 21, 5), D, CLICK(8, 3, 5), D,
    CLICK(2, 12, 5), D, K(CTUI_HK_ESC),
    /* kick's fader dragged down: the three selected go down together, each
     * from where it was; one undo puts them all back */
    DRAG(3, 8, 3, 10), D, K("\x1a"), D, K("\t"), D, BYE};

/* the vertical zoom: the lanes taller to 5 rows, fitted to the window
 * (alt+H) and back, down to a row each, then up a row with ctrl+shift+wheel
 * over the second lane */
static const CTUI_HARNESS_STEP lanezoom_steps[] = {
    CTUI_HS_UNTIL("fixture.utrk"),
    D,
    K("\x1b="),
    K("\x1b="),
    K("\x1b="),
    D,
    K("\x1bh"),
    D,
    K("\x1bh"),
    D,
    K("\x1b-"),
    K("\x1b-"),
    K("\x1b-"),
    K("\x1b-"),
    K("\x1b-"),
    D,
    K("\x1b[<84;40;7M"),
    D,
    BYE};

static const struct {
  const char *name;
  const CTUI_HARNESS_STEP *steps;
  int song; /* the fixture */
  int rows, cols;
} cases[] = {{"arrange", arrange_steps, 1, 31, 110},
             {"select", select_steps, 1, 31, 110},
             {"picks", picks_steps, 1, 31, 110},
             {"devices", devices_steps, 1, 31, 110},
             {"roll", roll_steps, 1, 35, 110},
             {"starter", starter_steps, 0, 35, 120},
             {"browser", browser_steps, 0, 31, 110},
             {"audio", audio_steps, 0, 31, 110},
             {"import", import_steps, 0, 31, 110},
             {"projects", projects_steps, 0, 31, 130},
             {"start", start_steps, 0, 31, 130},
             {"templates", templates_steps, 1, 31, 130},
             {"autosave", autosave_steps, 0, 31, 110},
             {"cliplook", cliplook_steps, 1, 31, 110},
             {"moves", moves_steps, 1, 31, 110},
             {"search", search_steps, 0, 31, 110},
             {"rollband", rollband_steps, 1, 35, 110},
             {"rolllane", rolllane_steps, 1, 35, 110},
             {"rollexpr", rollexpr_steps, 1, 35, 110},
             {"rollsysex", rollsysex_steps, 1, 35, 110},
             {"library", library_steps, 0, 31, 110},
             {"libplace", libplace_steps, 0, 31, 110},
             {"inputs", inputs_steps, 0, 31, 110},
             {"record", record_steps, 0, 31, 110},
             {"midirec", midirec_steps, 0, 35, 110},
             {"takes", takes_steps, 0, 35, 110},
             {"mixer", mixer_steps, 1, 41, 110},
             {"returns", returns_steps, 1, 41, 110},
             {"retinto", retinto_steps, 1, 41, 110},
             {"drumret", drumret_steps, 0, 41, 110},
             {"automation", automation_steps, 1, 41, 110},
             {"export", export_steps, 1, 41, 110},
             {"modulation", modulation_steps, 0, 41, 200},
             {"lfo", lfo_steps, 0, 41, 200},
             {"plugins", plugins_steps, 0, 35, 110},
             {"fm", fm_steps, 0, 41, 200},
             {"menus", menus_steps, 0, 35, 120},
             {"tempo", tempo_steps, 0, 35, 120},
             {"latency", latency_steps, 1, 41, 110},
             {"freeze", freeze_steps, 1, 41, 110},
             {"bounce", bounce_steps, 1, 41, 110},
             {"bands", bands_steps, 1, 41, 200},
             {"bandslp", bandslp_steps, 1, 41, 200},
             {"curve", curve_steps, 1, 41, 200},
             {"dynamics", dynamics_steps, 1, 41, 200},
             {"geq", geq_steps, 1, 41, 200},
             {"vocoder", vocoder_steps, 1, 41, 200},
             {"saturation", saturation_steps, 1, 41, 200},
             {"gaintool", gaintool_steps, 1, 41, 200},
             {"transient", transient_steps, 1, 41, 200},
             {"delay", delay_steps, 1, 41, 200},
             {"reverb", reverb_steps, 1, 41, 200},
             {"width", width_steps, 1, 41, 200},
             {"multifx", multifx_steps, 1, 41, 200},
             {"arp", arp_steps, 1, 41, 200},
             {"duck", duck_steps, 1, 41, 200},
             {"monitors", monitors_steps, 1, 41, 200},
             {"split", split_steps, 1, 41, 200},
             {"nested", nested_steps, 1, 41, 200},
             {"midifx", midifx_steps, 1, 41, 200},
             {"midiout", midiout_steps, 1, 41, 200},
             {"external", external_steps, 0, 41, 200},
             {"midiin", midiin_steps, 0, 41, 200},
             {"sysex", sysex_steps, 0, 41, 200},
             {"midifile", midifile_steps, 0, 41, 200},
             {"midiexport", midiexport_steps, 1, 41, 200},
             {"info", info_steps, 1, 41, 200},
             {"settings", settings_steps, 1, 41, 200},
             {"keys", keys_steps, 1, 41, 200},
             {"convolver", convolver_steps, 1, 41, 200},
             {"sampswap", sampswap_steps, 0, 41, 200},
             {"irswap", irswap_steps, 1, 41, 200},
             {"fxmove", fxmove_steps, 1, 41, 200},
             {"granular", granular_steps, 0, 41, 200},
             {"midirack", midirack_steps, 1, 41, 200},
             {"rackmod", rackmod_steps, 1, 41, 200},
             {"wheel", wheel_steps, 1, 31, 110},
             {"range", range_steps, 1, 31, 110},
             {"time", time_steps, 1, 31, 110},
             {"intotrack", intotrack_steps, 1, 31, 110},
             {"colours", colours_steps, 1, 31, 110},
             {"lanezoom", lanezoom_steps, 1, 31, 110}};
#define NCASES (int)(sizeof cases / sizeof *cases)

static int put_file(const char *path, const void *data, size_t len) {
  FILE *file = fopen(path, "wb");
  if (file == NULL) {
    return -1;
  }

  size_t w = fwrite(data, 1, len, file);
  return (fclose(file) != 0 || w != len) ? -1 : 0;
}

static void le16(uint8_t *bytes, unsigned value) {
  bytes[0] = (uint8_t)value;
  bytes[1] = (uint8_t)(value >> 8);
}

static void le32(uint8_t *bytes, uint32_t value) {
  le16(bytes, value & 0xffff);
  le16(bytes + 2, value >> 16);
}

/* a tone of hz, frames long, fading out over its length: 16-bit mono */
static int put_wav(const char *path, unsigned rate, unsigned frames,
                   double hz) {
  const unsigned DATA = 2 * frames;
  static uint8_t wav[44 + 2 * 48000];

  if (DATA > sizeof wav - 44) {
    return -1;
  }

  memcpy(wav, "RIFF", 4);
  le32(wav + 4, 36 + DATA);
  memcpy(wav + 8, "WAVEfmt ", 8);
  le32(wav + 16, 16);
  le16(wav + 20, 1);
  le16(wav + 22, 1);
  le32(wav + 24, rate);
  le32(wav + 28, rate * 2);
  le16(wav + 32, 2);
  le16(wav + 34, 16);
  memcpy(wav + 36, "data", 4);
  le32(wav + 40, DATA);

  for (unsigned i = 0; i < frames; i++) {
    double fade = rate == 48000 ? 1.0 : 1.0 - (double)i / frames;
    double value = sin(2.0 * M_PI * hz * i / rate) * 8000.0 * fade;

    le16(wav + 44 + 2 * i, (unsigned)(int16_t)lround(value) & 0xffff);
  }

  return put_file(path, wav, 44 + DATA);
}

static int mkdirs(const char *sandbox, const char *const *dirs) {
  char path[4096];
  for (; *dirs; dirs++) {
    snprintf(path, sizeof path, "%s/%s", sandbox, *dirs);
    if (mkdir(path, 0755) != 0) {
      return -1;
    }
  }

  return 0;
}

/* zip's CRC-32 */
static uint32_t crc32(const uint8_t *bytes, size_t len) {
  uint32_t c = 0xffffffffu;
  for (size_t i = 0; i < len; i++) {
    c ^= bytes[i];
    for (int k = 0; k < 8; k++) {
      c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
    }
  }

  return ~c;
}

/* a .dawproject: project.xml and audio/take.wav (the WAV at wav), stored */
static const char SONG_XML[] =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
    "<Project version=\"1.0\"><Transport><Tempo unit=\"bpm\" value=\"128\"/>"
    "<TimeSignature numerator=\"4\" denominator=\"4\"/></Transport>"
    "<Structure><Track id=\"g\" name=\"Synths\" contentType=\"tracks\">"
    "<Channel id=\"gc\" role=\"master\"/><Track id=\"p\" name=\"Pad\" "
    "contentType=\"notes\"><Channel id=\"pc\"><Devices><ClapPlugin "
    "deviceName=\"Pad Synth\" deviceID=\"org.example.pad\" "
    "deviceRole=\"instrument\"/><Equalizer><Band type=\"lowShelf\">"
    "<Freq unit=\"hertz\" value=\"120\"/><Gain unit=\"decibel\" "
    "value=\"-4\"/></Band></Equalizer></Devices></Channel></Track></Track>"
    "<Track id=\"a\" name=\"Take\" contentType=\"audio\"><Channel id=\"ac\">"
    "<Volume unit=\"linear\" value=\"0.7\"/></Channel></Track></Structure>"
    "<Arrangement><Markers><Marker time=\"0\" name=\"Intro\"/>"
    "<Marker time=\"16\" name=\"Drop\"/></Markers><Lanes timeUnit=\"beats\">"
    "<Lanes track=\"p\"><Clips><Clip time=\"0\" duration=\"8\"><Notes>"
    "<Note time=\"0\" duration=\"2\" key=\"60\" vel=\"0.8\"/>"
    "<Note time=\"2\" duration=\"2\" key=\"64\" vel=\"0.8\"/>"
    "<Note time=\"4\" duration=\"4\" key=\"67\" vel=\"0.8\"/></Notes>"
    "</Clip></Clips></Lanes><Lanes track=\"a\"><Clips><Clip time=\"16\" "
    "duration=\"4\" contentTimeUnit=\"seconds\"><Audio><File "
    "path=\"audio/take.wav\"/></Audio></Clip></Clips></Lanes></Lanes>"
    "</Arrangement></Project>\n";

static int put_song(const char *path, const char *wav) {
  static uint8_t take[44 + 2 * 48000];
  static uint8_t packed[sizeof take + 8192];
  FILE *file = fopen(wav, "rb");
  size_t got = file ? fread(take, 1, sizeof take, file) : 0;

  if (file) {
    fclose(file);
  }

  const struct {
    const char *name;
    const uint8_t *data;
    size_t n;
  } m[2] = {{"project.xml", (const uint8_t *)SONG_XML, sizeof SONG_XML - 1},
            {"audio/take.wav", take, got}};
  size_t at = 0;
  size_t local[2];

  for (int i = 0; i < 2; i++) {
    size_t nl = strlen(m[i].name);
    local[i] = at;
    uint8_t *h = packed + at;

    memset(h, 0, 30);
    le32(h, 0x04034b50);
    le16(h + 4, 20);
    le32(h + 14, crc32(m[i].data, m[i].n));
    le32(h + 18, (uint32_t)m[i].n);
    le32(h + 22, (uint32_t)m[i].n);
    le16(h + 26, (unsigned)nl);
    memcpy(h + 30, m[i].name, nl);
    memcpy(h + 30 + nl, m[i].data, m[i].n);
    at += 30 + nl + m[i].n;
  }

  size_t cd = at;
  for (int i = 0; i < 2; i++) {
    size_t nl = strlen(m[i].name);
    uint8_t *h = packed + at;

    memset(h, 0, 46);
    le32(h, 0x02014b50);
    le16(h + 4, 20);
    le16(h + 6, 20);
    le32(h + 16, crc32(m[i].data, m[i].n));
    le32(h + 20, (uint32_t)m[i].n);
    le32(h + 24, (uint32_t)m[i].n);
    le16(h + 28, (unsigned)nl);
    le32(h + 42, (uint32_t)local[i]);
    memcpy(h + 46, m[i].name, nl);
    at += 46 + nl;
  }

  uint8_t *end = packed + at;
  memset(end, 0, 22);
  le32(end, 0x06054b50);
  le16(end + 8, 2);
  le16(end + 10, 2);
  le32(end + 12, (uint32_t)(at - cd));
  le32(end + 16, (uint32_t)cd);

  return got ? put_file(path, packed, at + 22) : -1;
}

/* the sandbox at sb: HOME with ~/Music and a sample in it (and, song
 * set, a .dawproject) */
/* an autosave left by a session: a track of its own, a fixed time */
static int autosave_left(const char *sandbox) {
  static const char *const dirs[] = {
      "home/.local", "home/.local/state", "home/.local/state/ctui-daw",
      "home/.local/state/ctui-daw/autosave", NULL};
  static const char text[] =
      "{\"ctui-daw\": \"project\", \"version\": 1, \"rate\": 48000,\n"
      "  \"length\": 0, \"tempo\": [{\"tick\": 0, \"num\": \"2880000000\",\n"
      "    \"den\": \"115200000\", \"beats\": 4}],\n"
      "  \"tracks\": [{\"id\": 1, \"name\": \"Rescued\", \"kind\": \"midi\",\n"
      "    \"parent\": -1, \"chain\": {\"name\": \"Rescued\", \"volume\": "
      "0.5,\n"
      "      \"devices\": []}}]}\n";
  char path[4096];
  snprintf(path, sizeof path,
           "%s/home/.local/state/ctui-daw/autosave/"
           "untitled.json",
           sandbox);
  const struct utimbuf at = {1000000000, 1000000000};

  return mkdirs(sandbox, dirs) || put_file(path, text, sizeof text - 1) ||
         utime(path, &at);
}

static int sandbox(const char *sandbox, int song) {
  static const char *const dirs[] = {"home", "home/Music", "home/.config",
                                     "home/.config/ctui-daw", NULL};
  char path[4096];

  snprintf(path, sizeof path, "%s/home/Music/hit.wav", sandbox);
  if (mkdirs(sandbox, dirs) != 0 || put_wav(path, 48000, 4800, 440.0) != 0) {
    return -1;
  }

  /* nothing played ahead (notes/daw-threads.md "a"): a note's
   * light would come a window later, at whatever moment the dump's taken
   * -- the dumps don't hang on timing */
  snprintf(path, sizeof path, "%s/home/.config/ctui-daw/config.json", sandbox);
  FILE *cfg = fopen(path, "w");

  if (!cfg || fputs("{\"ahead\": 0}\n", cfg) < 0) {
    if (cfg) {
      fclose(cfg);
    }

    return -1;
  }

  fclose(cfg);
  /* a second at 44.1 kHz, fading: an audio clip's, converted */
  snprintf(path, sizeof path, "%s/home/Music/take.wav", sandbox);

  if (put_wav(path, 44100, 44100, 220.0) != 0) {
    return -1;
  }

  /* a .dawproject holding that take */
  char file[4096];
  snprintf(file, sizeof file, "%s/home/Music/song.dawproject", sandbox);
  return song ? put_song(file, path) : 0;
}

/* m5b: a .syx of two messages in ~/Music (the sysex case's alone: the
 * other cases' browser lists stay as they were) */
static int sysex_dir(const char *sandbox) {
  static const uint8_t two[] = {0xf0, 0x41, 0x10, 0x42, 0x12, 0x00, 0xf7,
                                0xf0, 0x00, 0x20, 0x32, 0x01, 0x7f, 0xf7};
  char path[4096];
  snprintf(path, sizeof path, "%s/home/Music/patch.syx", sandbox);
  FILE *file = fopen(path, "wb");
  const int ok = file && fwrite(two, 1, sizeof two, file) == sizeof two;

  if (file) {
    fclose(file);
  }

  return ok ? 0 : -1;
}

/* m6: tests/data/smf/song.mid in ~/Music (the midifile case's alone) */
static int midifile_dir(const char *sandbox) {
  char path[4096];
  snprintf(path, sizeof path, "%s/home/Music/song.mid", sandbox);
  FILE *in = fopen("tests/data/smf/song.mid", "rb");
  static uint8_t bytes[4096];
  const size_t got = in ? fread(bytes, 1, sizeof bytes, in) : 0;

  if (in) {
    fclose(in);
  }

  return got ? put_file(path, bytes, got) : -1;
}

/* m5c: the same .syx in the SysEx folder, for the roll's lane */
static int rollsysex_dir(const char *sandbox) {
  static const char *const dirs[] = {"home/Documents",
                                     "home/Documents/ctui-daw",
                                     "home/Documents/ctui-daw/SysEx", NULL};
  static const uint8_t two[] = {0xf0, 0x41, 0x10, 0x42, 0x12, 0x00, 0xf7,
                                0xf0, 0x00, 0x20, 0x32, 0x01, 0x7f, 0xf7};
  char path[4096];

  snprintf(path, sizeof path, "%s/home/Documents/ctui-daw/SysEx/patch.syx",
           sandbox);
  return mkdirs(sandbox, dirs) || put_file(path, two, sizeof two);
}

/* bin run with argv (its cwd `sandbox`: its ctui.log there); 0 if it exited 0
 * */
static int run_bin(const char *sandbox, const char *const *argv) {
  pid_t pid = fork();
  if (pid == 0) {
    if (chdir(sandbox) == 0) {
      const int null = open("/dev/null", O_WRONLY);
      dup2(null, 1);
      dup2(null, 2);
      execv(argv[0], (char *const *)argv);
    }

    _exit(127);
  }

  int status;
  return pid > 0 && waitpid(pid, &status, 0) == pid && WIFEXITED(status) &&
                 WEXITSTATUS(status) == 0
             ? 0
             : -1;
}

/* path's time set (the listing's "Saved" the same every run) */
static int stamp(const char *path, time_t when) {
  const struct timespec times[2] = {{when, 0}, {when, 0}};
  return utimensat(AT_FDCWD, path, times, 0);
}

/* the projects case's folder: the fixture saved as a project (at a fixed
 * time), the same in a group EP/ (a day later), and packed alone (its
 * folder removed; a day earlier) */
static int projects_dir(const char *sandbox, const char *bin) {
  static const char *const dirs[] = {"home/Music/ctui-daw",
                                     "home/Music/ctui-daw/EP", NULL};
  char real[4096];
  char song[4096];
  char path_a[4096];
  char path_b[4096];
  char path_c[4096];
  char file_name[4200];

  if (!realpath(bin, real) || !realpath("tests/data/utrk/fixture.utrk", song) ||
      mkdirs(sandbox, dirs) != 0) {
    return -1;
  }

  snprintf(path_a, sizeof path_a, "%s/home/Music/ctui-daw/fixture song",
           sandbox);
  snprintf(path_b, sizeof path_b, "%s/home/Music/ctui-daw/EP/second song",
           sandbox);
  snprintf(path_c, sizeof path_c, "%s/home/Music/ctui-daw/packed song",
           sandbox);
  const char *const save_a[] = {real, "save", song, path_a, NULL};
  const char *const save_b[] = {real, "save", song, path_b, NULL};
  const char *const save_c[] = {real, "save", song, path_c, NULL};
  const char *const pack_c[] = {real, "pack", path_c, NULL};
  const time_t when = 1798000000; /* 2026-12-23 */

  if (run_bin(sandbox, save_a) || run_bin(sandbox, save_b) ||
      run_bin(sandbox, save_c)) {
    return -1;
  }

  /* the times the package keeps, then the package a minute later */
  snprintf(file_name, sizeof file_name, "%s/project.json", path_c);
  if (stamp(file_name, when - 86400) || stamp(path_c, when - 86400) ||
      run_bin(sandbox, pack_c)) {
    return -1;
  }

  const char *const rm_c[] = {"/bin/rm", "-rf", path_c, NULL};
  if (run_bin(sandbox, rm_c)) {
    return -1;
  }

  snprintf(file_name, sizeof file_name, "%s/project.json", path_a);
  int rc = stamp(file_name, when);

  snprintf(file_name, sizeof file_name, "%s/project.json", path_b);
  rc |= stamp(file_name, when + 86400);
  snprintf(file_name, sizeof file_name, "%s.tar.gz", path_c);

  return rc | stamp(file_name, when - 86400 + 60);
}

/* the start case's: the fixture saved as a project, it and one that's gone
 * in the recent projects */
static int start_dir(const char *sandbox, const char *bin) {
  static const char *const dirs[] = {"home/Music/ctui-daw", "home/.local",
                                     "home/.local/state",
                                     "home/.local/state/ctui-daw", NULL};
  char real[4096];
  char song[4096];
  char path_a[4096];
  char path[4096];
  char text[8192];

  if (!realpath(bin, real) || !realpath("tests/data/utrk/fixture.utrk", song) ||
      mkdirs(sandbox, dirs) != 0) {
    return -1;
  }

  snprintf(path_a, sizeof path_a, "%s/home/Music/ctui-daw/fixture song",
           sandbox);
  const char *const save[] = {real, "save", song, path_a, NULL};

  if (run_bin(sandbox, save)) {
    return -1;
  }

  const int written =
      snprintf(text, sizeof text,
               "{\"recent\": [{\"path\": \"%s\", \"name\": \"fixture song\", "
               "\"when\": 1798000000},\n  {\"path\": \"/nowhere/old song\", "
               "\"name\": \"old song\", \"when\": 1797900000}]}\n",
               path_a);
  snprintf(path, sizeof path, "%s/home/.local/state/ctui-daw/recent.json",
           sandbox);
  return put_file(path, text, (size_t)written);
}

/* the library case's project: the fixture saved as ~/Music/fixture song */
static int library_dir(const char *sandbox, const char *bin) {
  char real[4096];
  char song[4096];
  char path_a[4096];

  if (!realpath(bin, real) || !realpath("tests/data/utrk/fixture.utrk", song)) {
    return -1;
  }

  snprintf(path_a, sizeof path_a, "%s/home/Music/fixture song", sandbox);
  const char *const save[] = {real, "save", song, path_a, NULL};
  return run_bin(sandbox, save);
}

/* the intotrack case's: a return's chain saved as a track preset */
static int intotrack_dir(const char *sandbox) {
  static const char *const dirs[] = {
      "home/.local",
      "home/.local/share",
      "home/.local/share/ctui-daw",
      "home/.local/share/ctui-daw/presets",
      "home/.local/share/ctui-daw/presets/tracks",
      NULL};
  static const char text[] =
      "{\"ctui-daw\": \"track\", \"version\": 1, \"tracks\": [{\"id\": 1,\n"
      "  \"name\": \"Space\", \"kind\": \"return\", \"parent\": -1,\n"
      "  \"chain\": {\"name\": \"Space\", \"devices\": [\n"
      "    {\"type\": \"daw.chorus\"}, {\"type\": \"daw.reverb\"}]}}]}\n";
  char path[4096];

  snprintf(path, sizeof path,
           "%s/home/.local/share/ctui-daw/presets/tracks/Space.json", sandbox);
  return mkdirs(sandbox, dirs) || put_file(path, text, sizeof text - 1);
}

/* the Library place's: two projects with the same in them */
static int libplace_dir(const char *sandbox, const char *bin) {
  char real[4096];
  char song[4096];
  char path_a[4096];
  char path_b[4096];

  if (!realpath(bin, real) || !realpath("tests/data/utrk/fixture.utrk", song)) {
    return -1;
  }

  snprintf(path_a, sizeof path_a, "%s/home/Music/ctui-daw/A", sandbox);
  snprintf(path_b, sizeof path_b, "%s/home/Music/ctui-daw/B", sandbox);
  const char *const save_a[] = {real, "save", song, path_a, NULL};
  const char *const save_b[] = {real, "save", song, path_b, NULL};

  return run_bin(sandbox, save_a) || run_bin(sandbox, save_b);
}

/* the sandbox's plugins: an empty folder, or the suites' VST3 linked in
 * (build/test/vst3's, as `make test` builds it) */
static int vst3_dir(const char *sandbox, int with) {
  char path[4096];
  char to[4096];

  snprintf(path, sizeof path, "%s/vst3", sandbox);
  if (mkdir(path, 0755) != 0) {
    return -1;
  }

  if (!with) {
    return 0;
  }

  if (!realpath("build/test/vst3/ctui-daw-test.vst3", to)) {
    fprintf(stderr, "plugins: no build/test/vst3 (make test first)\n");
    return -1;
  }

  snprintf(path, sizeof path, "%s/vst3/ctui-daw-test.vst3", sandbox);
  return symlink(to, path);
}

/* data with every `sandbox` replaced by SANDBOX, written to `file` */
static void put_masked(FILE *file, const char *data, size_t len,
                       const char *sandbox) {
  size_t mlen = strlen(sandbox);
  for (size_t i = 0; i < len;) {
    if (len - i >= mlen && memcmp(data + i, sandbox, mlen) == 0) {
      fputs("SANDBOX", file);
      i += mlen;
    }

    else {
      fputc(data[i++], file);
    }
  }
}

/* one case: its dumps to out, their styles to styles (NULL: none);
 * 0, else -1 (the reason on stderr) */
static int run_case(int idx, const char *bin, const char *song, FILE *out,
                    FILE *styles) {
  /* one length every run: labels clip alike */
  char sb[] = "/tmp/ctui-daw-screens.XXXXXX";
  if (mkdtemp(sb) == NULL) {
    perror("mkdtemp");
    return -1;
  }

  int returns = -1;
  char home[64];
  char runtime[64];
  char vst3[80];

  snprintf(home, sizeof home, "HOME=%s/home", sb);
  snprintf(runtime, sizeof runtime, "XDG_RUNTIME_DIR=%s", sb);
  /* the plugins: the sandbox's own folder, never the system's */
  snprintf(vst3, sizeof vst3, "VST3_PATH=%s/vst3", sb);
  const char *const env[] = {
      home, runtime, vst3, "TERM=xterm-256color", "COLORTERM=truecolor", NULL};
  static const char *const unset[] = {"KITTY_WINDOW_ID",
                                      "PIPEWIRE_REMOTE",
                                      "PIPEWIRE_RUNTIME_DIR",
                                      "WAYLAND_DISPLAY",
                                      "DISPLAY",
                                      "XDG_CONFIG_HOME",
                                      "XDG_DATA_HOME",
                                      "XDG_STATE_HOME",
                                      "XDG_CACHE_HOME",
                                      NULL};
  const char *const with_song[] = {
      "/bin/sh", "-c", "exec \"$0\" \"$1\" --driver null 2>/dev/null",
      bin,       song, NULL};
  const char *const without[] = {
      "/bin/sh", "-c", "exec \"$0\" --driver null 2>/dev/null", bin, NULL};

  if (sandbox(sb, cases[idx].steps == import_steps) != 0 ||
      vst3_dir(sb, cases[idx].steps == plugins_steps) != 0 ||
      (cases[idx].steps == autosave_steps && autosave_left(sb) != 0) ||
      (cases[idx].steps == projects_steps && projects_dir(sb, bin) != 0) ||
      (cases[idx].steps == start_steps && start_dir(sb, bin) != 0) ||
      (cases[idx].steps == library_steps && library_dir(sb, bin) != 0) ||
      (cases[idx].steps == libplace_steps && libplace_dir(sb, bin) != 0) ||
      (cases[idx].steps == intotrack_steps && intotrack_dir(sb) != 0) ||
      (cases[idx].steps == sysex_steps && sysex_dir(sb) != 0) ||
      (cases[idx].steps == rollsysex_steps && rollsysex_dir(sb) != 0) ||
      (cases[idx].steps == midifile_steps && midifile_dir(sb) != 0)) {
    fprintf(stderr, "%s: its sandbox failed\n", cases[idx].name);
    goto done;
  }

  CTUI_PTY *pty = ctui_pty_spawn(
      &(CTUI_PTY_SPAWN){.argv = cases[idx].song ? with_song : without,
                        .cwd = sb,
                        .env = env,
                        .unset = unset,
                        .rows = cases[idx].rows,
                        .cols = cases[idx].cols});
  if (pty == NULL) {
    fprintf(stderr, "%s: no pty\n", cases[idx].name);
    goto done;
  }

  char *dump = NULL;
  char *style = NULL;
  size_t len = 0;
  size_t slen = 0;
  FILE *file = open_memstream(&dump, &len);
  FILE *sf = styles ? open_memstream(&style, &slen) : NULL;

  if (file == NULL || (styles && sf == NULL)) {
    if (file) {
      fclose(file);
    }

    if (sf) {
      fclose(sf);
    }

    free(dump);
    free(style);
    ctui_pty_close(pty, NULL);
    goto done;
  }

  returns = ctui_harness_steps(pty, cases[idx].steps, file, sf);
  if (returns != 0) {
    fprintf(stderr, "%s: a wait failed (in its dump)\n", cases[idx].name);
  }

  ctui_pty_close(pty, file);
  fclose(file);
  put_masked(out, dump, len, sb);
  free(dump);

  if (sf) {
    fclose(sf);
    put_masked(styles, style, slen, sb);
    free(style);
  }

done:;
  char rm[128];

  snprintf(rm, sizeof rm, "rm -rf '%s'", sb);
  if (system(rm) != 0) {
    fprintf(stderr, "%s: %s left behind\n", cases[idx].name, sb);
  }

  return returns;
}

static int find_case(const char *name) {
  for (int c = 0; c < NCASES; c++) {
    if (strcmp(cases[c].name, name) == 0) {
      return c;
    }
  }

  return -1;
}

int main(int argc, char **argv) {
  const char *dir = NULL;
  int at = 1;

  if (at + 1 < argc && strcmp(argv[at], "-o") == 0) {
    dir = argv[at + 1];
    at += 2;
  }

  const char *bin = at < argc ? argv[at++] : "./ctui-daw";
  char real[4096];
  char song[4096 + 64];

  if (realpath(bin, real) == NULL) {
    fprintf(stderr, "%s: no %s\n", argv[0], bin);
    return 2;
  }

  /* the fixture beside the binary's tree (a worktree's has its own) */
  snprintf(song, sizeof song, "%s", real);
  char *slash = strrchr(song, '/');

  snprintf(slash ? slash + 1 : song, 64, "tests/data/utrk/fixture.utrk");
  if (access(song, R_OK) != 0) {
    fprintf(stderr, "%s: no %s\n", argv[0], song);
    return 2;
  }

  int todo[NCASES];
  int count = 0;

  for (; at < argc; at++) {
    int found_at = find_case(argv[at]);
    if (found_at < 0 || count == NCASES) {
      fprintf(stderr,
              "%s: no case %s (arrange devices roll starter browser audio "
              "import inputs)\n",
              argv[0], argv[at]);
      return 2;
    }

    todo[count++] = found_at;
  }

  if (count == 0) {
    for (; count < (dir ? NCASES : 1); count++) {
      todo[count] = count;
    }
  }

  ctui_log_init(E_ERR);
  int bad = 0;

  for (int i = 0; i < count; i++) {
    if (dir == NULL) {
      bad |= run_case(todo[i], real, song, stdout, NULL) != 0;
      continue;
    }

    char path[4096];
    snprintf(path, sizeof path, "%s/%s.txt", dir, cases[todo[i]].name);
    FILE *out = fopen(path, "w");
    snprintf(path, sizeof path, "%s/%s.style", dir, cases[todo[i]].name);
    FILE *styles = fopen(path, "w");

    if (out == NULL || styles == NULL) {
      fprintf(stderr, "%s: can't write into %s\n", argv[0], dir);
      if (out) {
        fclose(out);
      }

      if (styles) {
        fclose(styles);
      }

      return 2;
    }

    bad |= run_case(todo[i], real, song, out, styles) != 0;
    bad |= fclose(out) != 0;
    bad |= fclose(styles) != 0;
  }

  return bad;
}
