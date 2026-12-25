#include "help.h"

#include <stdio.h>
#include <string.h>

/* act: the global command(s) the row's keys are (A1, A2), whose keys it
 * shows instead once they're rebound; 0 for a view's own keys */
typedef struct {
  const char *keys, *what;
  int act;
} ITEM;

/* a row without act is a view's: zero, as C has it */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"

#define A1(x) (DAW_ACT_##x + 1)
#define A2(x, y) (A1(x) | A1(y) << 8)

typedef struct {
  const char *name;
  const ITEM *items;
  int count;
} SECTION;

static const ITEM TRANSPORT[] = {
    {"Space", "Play from the cursor / stop", A1(PLAY)},
    {"shift+Space", "Play on from where it stopped", A1(PLAY_ON)},
    {"click ▶ ● ♩", "Play / stop, record, the metronome"},
    {"click the ruler", "The playhead (and the cursor) there"},
    {"shift+T  click the BPM",
     "Type the tempo and / or meter (\"128\", \"6/8\")", A1(TEMPO)},
    {"drag  wheel the BPM",
     "The tempo (a BPM a column / step; shift: a tenth)"},
    {"wheel the meter", "Its beats a bar; a click types it"},
    {"right click the BPM", "Double / halve; a change from the cursor's bar"},
    {"right click the ruler", "Loop a bar; a tempo / meter change from it (♩)"},
    {"click the key", "The song's key: root, scale, the roll locked to it"},
};

static const ITEM GRID[] = {
    {"ctrl+1 ctrl+2", "The grid narrower / wider (adaptive: its width, fixed: "
                      "its value)"},
    {"ctrl+3", "Triplets on / off (1/3, 1/6, 1/12 ...)"},
    {"ctrl+4", "Snap to the grid on / off (alt while dragging: the other)"},
    {"ctrl+5", "Fixed at what it shows / adaptive again"},
    {"click its name  menus", "The grid's menu: widths, 8 Bars .. 1/32, "
                              "triplets, snap"},
};

static const ITEM ARRANGE[] = {
    {"Esc  click", "The Arrangement takes the keys (F6: either)"},
    {"↑ ↓", "Previous / next track (shift: a range)"},
    {"← →", "The cursor a grid step (ctrl: to a clip's edge)"},
    {"Home End", "The cursor to the start / the end"},
    {"shift+← →", "The clip at the cursor a grid step along"},
    {"alt+↑ ↓", "... onto the track of its kind above / below"},
    {"drag a clip", "Move it (onto another track too; alt: off the grid)"},
    {"drag its edge", "Trim it (its notes / audio stay: drag it out)"},
    {"drag ■ ○ (selected)", "An audio clip's fade: its length, its curve"},
    {"ctrl+D", "Duplicate the clip after itself", A1(DUPLICATE)},
    {"ctrl+C ctrl+X", "Copy / cut the clip", A2(COPY, CUT)},
    {"ctrl+V", "Paste it at the cursor (again: after it)", A1(PASTE)},
    {"ctrl+E", "Split the clip at the cursor", A1(SPLIT)},
    {"ctrl+shift+M", "A new MIDI clip, a bar long", A1(NEW_CLIP)},
    {"Del", "Delete the clip"},
    {"0", "Mute / unmute the clip (kept, not played)", A1(MUTE_CLIP)},
    {"ctrl+L", "Loop the clip (or its bar) / off", A1(LOOP)},
    {"- =", "Zoom out / in (ctrl+wheel: at the pointer)",
     A2(ZOOM_OUT, ZOOM_IN)},
    {"alt+- alt+=", "Lanes lower / taller (ctrl+shift+wheel: at the pointer)",
     A2(LANES_LOWER, LANES_TALLER)},
    {"alt+H", "Lanes as tall as shows every track / back", A1(LANE_FIT)},
    {"alt+shift+- =", "The selected tracks lower / taller",
     A2(ROWS_FEWER, ROWS_MORE)},
    {"alt+Z", "Auto Zoom: the selected track enlarged / off", A1(AUTO_ZOOM)},
    {"alt+wheel  alt+G", "Waveforms taller / lower, by dB or linear"},
    {"drag a header's edge", "The track lower / taller"},
    {"wheel", "Scroll the lanes (shift, a tilt: along)"},
    {"ctrl+F", "Follow the playhead on / off", A1(FOLLOW)},
    {"Tab", "The Mixer in its place / back"},
    {"right click", "A clip's, a lane's, a header's menu (a strip's too)"},
    {"double click a lane", "A MIDI clip there, a bar long (an audio track: "
                            "the browser)"},
    {"double click below", "A new MIDI track (+ MIDI / Audio / Return too)"},
    {"double click a name", "Rename the track"},
    {"ctrl+drag", "A time selection on the tracks dragged over (on the "
                  "ruler: every track)"},
    {"ctrl+C ctrl+X ctrl+V",
     "The selection copied, cut, pasted at the cursor (over what's there)"},
    {"(its automation)", "Copied with it, the ruler's with the tempo too"},
    {"Del  ctrl+L  Esc", "The selection deleted (the gap left), looped, "
                         "dropped"},
    {"ctrl+I  ctrl+shift+Del",
     "Its time deleted / as much silence put in (every track)"},
    {"ctrl+alt+X V D", "Its time cut / pasted at the cursor / duplicated "
                       "(what's after moves)"},
    {"right click it", "Its menu: loop, cut, copy, delete, the time's; a "
                       "clip its size"},
};

static const ITEM AUTOMATION[] = {
    {"shift+A", "Automation on / off: each track's lane over its clips",
     A1(AUTOMATION)},
    {"shift+E", "The track's next lane (volume, pan, those with points)"},
    {"alt+E  click its name", "A menu of the track's lanes: each device's"},
    {"(a knob's focus)", "Its lane the track's (the Mixer's: what alt+↑ ↓ "
                         "picks)"},
    {"Enter", "A point at the cursor / the one there out"},
    {"alt+↑ ↓", "The point at the cursor up / down (shift: finer)"},
    {"ctrl+alt+↑ ↓", "The segment the cursor's in bent (its handle up / down)"},
    {"shift+J", "Its curve type, the next (curves, hold, stairs, pulse, wave)"},
    {"shift+← →", "The point at the cursor a grid step along"},
    {"Del", "The point at the cursor out"},
    {"ctrl+drag",
     "A stretch: its menu's shapes, Del, ctrl+C X V (this lane's)"},
    {"alt+↑ ↓  shift+drag it", "Trim the stretch (shift+alt: finer)"},
    {"shift+H", "Thin the lane (points on a straight line out)"},
    {"click  drag", "A point made / moved (alt: off the grid)"},
    {"drag ○", "A segment's tension: its handle (steps' or cycles' count)"},
    {"alt+drag", "A segment bent, anywhere along it"},
    {"double click", "A point out; on ○ the tension back to none"},
    {"right click ○  the line", "The segment's curve type, its tension reset"},
    {"right click a point", "Delete point; its segment's curve type"},
    {"shift+R  click ↺",
     "Overridden automation back on (a knob moved by hand "
     "overrides its lane)",
     A1(REENABLE)},
    {"alt+F9  click ∿", "Automation Arm: knobs moved while recording (F9) "
                        "write their lanes"},
};

static const ITEM TEMPO_LANE[] = {
    {"alt+T  menus", "The tempo lane under the ruler on / off", A1(TEMPO_LANE)},
    {"click  drag", "A tempo point made / moved (alt: off the grid; shift: "
                    "hundredths)"},
    {"double click", "A point out (the first stays)"},
    {"right click", "Ramp to the next point or step; a tempo / meter there"},
};

static const ITEM MIXER[] = {
    {"Tab", "The Mixer / the Arrangement"},
    {"← →", "Previous / next strip (past the last: the master)"},
    {"Home End", "The first strip / the master"},
    {"↑ ↓", "Volume up / down (shift: finer)"},
    {"PgUp PgDn", "... ten steps"},
    {"alt+← →", "Pan left / right"},
    {"alt+↑ ↓", "Pick what ↑ ↓ move: the volume, the pan, a send"},
    {"Enter", "Type its value (dB; the pan -1 .. 1)"},
    {"Del  shift+Del", "It to its default (0 dB, a send off) / pan centred"},
    {"drag", "A fader, a pan or a send (shift: finer)"},
    {"wheel", "The one clicked (or alt+↑ ↓ picked; elsewhere: scroll the "
              "strips)"},
    {"click off it  Esc", "None held for the wheel"},
    {"shift+P  click", "A return's sends taken pre / post fader"},
    {"click M S ●", "Mute, solo, arm (ctrl: arm another too)"},
    {"click the peak", "Its number cleared (the loudest since)"},
    {"click ▾", "Fold / unfold a group's strips"},
    {"ctrl+click  alt+click", "A name: tracks selected as in the "
                              "Arrangement"},
    {"(several selected)", "One's fader, pan or send moves them all, each "
                           "from where it is"},
};

static const ITEM ROLL[] = {
    {"Enter  double click", "A clip's notes under the Arrangement"},
    {"shift+Tab", "The notes / the devices", A1(DETAIL)},
    {"↑ ↓ ← →", "The cursor: a pitch, a grid step (ctrl+← →: notes)"},
    {"Enter", "A note at the cursor / the one there out"},
    {"shift+arrows", "Move the notes selected (else the cursor's)"},
    {"alt+↑ ↓", "... an octave"},
    {"alt+← →", "Shorter / longer by a grid step"},
    {"ctrl+↑ ↓", "Velocity up / down"},
    {"ctrl+A  shift+click", "Select all / one more"},
    {"drag on empty", "A rubber band selects notes (shift: adds to them)"},
    {"ctrl+C  ctrl+X  ctrl+V", "Notes copied, cut, pasted at the cursor"},
    {"ctrl+D", "Duplicate them after themselves"},
    {"ctrl+U", "Quantize (none selected: all)"},
    {"Del", "Delete them"},
    {"drag", "Move (alt: off the grid); its edges: trim, resize"},
    {"PgUp PgDn  wheel", "An octave / three rows up or down"},
    {"Esc", "None selected; again: the Arrangement"},
    {"(armed, stopped)", "Step input: notes played go in at the cursor"},
    {"right click", "Its menu: add, delete, transpose, velocity, the key, "
                    "the grid"},
    {"b  ✎", "Draw mode: a press draws a note (drag: longer), on one: out"},
    {"drag a velocity", "Its row: the note's velocity (the selection's too)"},
    {"shift+E", "Under the notes: the velocities, each lane, a new lane"},
    {"shift+A", "The keys to the lane shown / back to the notes"},
    {"(its keys) Enter", "A point at the cursor / the one there out"},
    {"alt+↑ ↓  ctrl+alt+↑ ↓",
     "... its value (shift: finer) / its segment bent"},
    {"shift+J  shift+← →", "... its curve type / it a grid step along"},
    {"Del  Esc", "... it out / the notes' keys again"},
    {"click  drag (a lane)", "A point made / moved (alt: off the grid)"},
    {"right click (a lane)", "The point there out; elsewhere a new lane"},
    {"(the SysEx lane) Enter", "A .syx from the SysEx folder in at the cursor"},
    {"(the SysEx lane) shift+← →  Del",
     "The message there a grid step along / out"},
    {"(the SysEx lane) drag  right click", "A message moved / out"},
    {"(a note's lane)", "One note's curve: the one selected, else the "
                        "cursor's"},
    {"(a key locked)", "Rows out of it dark; the cursor, moves, new notes "
                       "stay in it"},
};

static const ITEM AUDIO[] = {
    {"Enter (browser)", "An audio file: a clip (a loop warped to the song)"},
    {"/ (browser)", "Search the folder and what's under it (the places: all)"},
    {"Enter  double click", "A clip's settings under the Arrangement"},
    {"← →",
     "Gain / fades, curves / warp, BPM, mode / pitch, formants / start, end"},
    {"↑ ↓  wheel", "Change it (shift: finer); Mode: Re-Pitch / Tonal"},
    {"(Pitch)", "Transpose: semitones (shift: cents), its speed kept"},
    {"click a switch", "Mode, Formants, Rev, Invert, Swap, Mono, Norm"},
    {"* /", "Its BPM doubled / halved"},
    {"Del", "Back to its default"},
    {"shift+W", "The whole sample: what it plays lit, its start / end"},
    {"drag [ ]  (whole)", "Its start / end in the sample; the clip stays put"},
    {"shift+C", "Crop: a new file of what it plays (the old one kept)"},
    {"drag ◆", "A fade's length, from its handle on the waveform's top"},
    {"drag in a fade", "Its curve: up fuller, down slower"},
    {"double click  m", "A warp marker: at the click / the playhead"},
    {"drag ▼  alt+← →", "Move a warp marker (16ths; shift: free)"},
    {"ctrl+wheel  - =", "Zoom the waveform, down to its samples"},
    {"shift+wheel  [ ]", "Along the zoomed waveform"},
    {"0", "The whole clip again"},
    {", .  right click", "Pick a marker; take one out (Del: the picked)"},
};

static const ITEM ARRANGE_TRACKS[] = {
    {"ctrl+T", "A new audio track after the selected one", A1(AUDIO_TRACK)},
    {"ctrl+alt+M", "A new MIDI track after the selected one", A1(MIDI_TRACK)},
    {"ctrl+alt+T", "A new return track (A, B, ...: after them all)",
     A1(RETURN_TRACK)},
    {"ctrl+G", "The tracks selected into a group", A1(GROUP)},
    {"ctrl+alt+↑ ↓", "The tracks selected moved (or drag one's name)"},
    {"alt+← →", "The device selected moved (or drag its ⠿)"},
    {"Enter  click ▾", "Fold / unfold a group"},
    {"ctrl+R", "Rename the track", A1(RENAME)},
    {"ctrl+Del", "Delete the tracks selected"},
    {"ctrl+click", "One more track selected, or one less (either button)"},
    {"alt+click", "A run of tracks (shift+click where the terminal passes it)"},
    {"drag the line", "The devices taller / lower"},
};

static const ITEM RECORD[] = {
    {"click ●  ctrl+alt+R", "Arm the track (the others off; ctrl+click: more)",
     A1(ARM)},
    {"click Auto  ctrl+alt+O", "Monitoring: Auto / In / Off", A1(MONITOR)},
    {"click its input  ctrl+shift+I", "Its input: a source's channel or pair",
     A1(INPUTS)},
    {"(armed)", "Its meter shows the input"},
    {"(MIDI) its input", "A port and channel, All ins, the keyboard, none"},
    {"(MIDI, armed or In)", "Its input plays it, selected or not"},
    {"(no MIDI armed)", "The selected MIDI track plays its input"},
    {"(none armed)", "The selected MIDI track records (its ● lit)"},
    {"F9  click ●", "Record: the armed tracks (playing: from now)", A1(RECORD)},
    {"Edit > SysEx...", "A synth's dump received, saved as a .syx"},
    {"(SysEx box) ↑ ↓", "The port: listened to, or sent to"},
    {"(SysEx box) + -", "Sending: the gap between messages, 5 ms"},
    {"(SysEx box) Enter", "Save the dump (named) / send the .syx"},
    {"(SysEx box) c", "The .syx into the open clip at the roll's cursor"},
    {"shift+F9", "Count-in: off / 1 bar / 2 bars", A1(COUNT_IN)},
    {"ctrl+F9", "Punch: keep only what's inside the loop brace", A1(PUNCH)},
    {"ctrl+alt+U", "Take lanes: a loop's passes, takes over clips", A1(TAKES)},
    {"Enter  click (a take)", "Comp: that take into the track there"},
    {"ctrl+Enter  drag", "... a grid step (the cursor on) / a range"},
    {"Del  ctrl+Del (a take)", "Its clip there / the take lane"},
};

static const ITEM KEYBOARD[] = {
    {"shift+M", "The keyboard on / off (its letters play)", A1(KEYBOARD)},
    {"A S D F … '", "White keys, from the octave's C"},
    {"w e t y u o p", "Black keys"},
    {"z x", "Octave down / up"},
    {"c v", "Velocity down / up"},
};

static const ITEM KNOBS[] = {
    {"F6  click", "The devices take the keys", A1(PANE)},
    {"Tab →", "Next knob"},
    {"←", "Previous knob"},
    {"↑ ↓", "Step it (shift: finer)"},
    {"PgUp PgDn", "Ten steps"},
    {"Enter", "Type a value (Enter sets, Esc cancels)"},
    {"Del", "Back to its default"},
    {"drag", "Turn it (shift: finer)"},
    {"double click", "Back to its default"},
    {"wheel", "Step the knob focused (elsewhere: scroll the devices)"},
    {"click off the knobs", "No knob focused"},
    {"Esc", "No knob focused, the Arrangement takes the keys"},
    {"right click  shift+F10", "Its menu: the default, its automation lane, "
                               "its modulation"},
    {"●", "It has an automation lane (grey: overridden)"},
};

static const ITEM MODULATION[] = {
    {"drag ✥",
     "A source (an LFO, an envelope) onto a knob: a row of the matrix "
     "onto it"},
    {"~  the ring", "The knob is modulated (the look: the sweep around it)"},
    {"click  Enter", "A row's source / target: picked from its list"},
    {"drag ← →", "A row's amount (↑ ↓ too)"},
    {"right click", "A row's menu: invert, remove; a knob's: Modulate with"},
    {"click a view  e", "An LFO's editor (e: the focused knob's LFO)"},
    {"e  click ⧉", "A plugin's own editor: its window shown / closed"},
};

static const ITEM RACK_MODS[] = {
    {"click + Mod", "A rack's modulator: an LFO, a random one, an envelope "
                    "(eight)"},
    {"drag ✥", "It onto a knob inside the rack or one of its macros: a "
               "route (+25 %)"},
    {"click its view", "Its kind (LFO, random), or take it out"},
    {"right click a knob", "Modulate with; a route's depth typed, inverted, "
                           "removed"},
    {"alt+drag a knob", "A route's depth (its menu's last; shift: finer)"},
    {"Draw its shape  e", "An LFO's points in the LFO editor (its view's "
                          "menu; e on its knob)"},
    {"the dot on a ring", "Where the modulators have the knob now"},
    {"an envelope", "Started by the rack's notes (an effect rack's menu: "
                    "from a track)"},
    {"Retrig", "An LFO or a random one back to its phase at a note"},
};

static const ITEM LFO_EDITOR[] = {
    {"← →", "The cursor a sixteenth (alt: finer)"},
    {"Enter", "A point at the cursor / the one there out"},
    {"↑ ↓", "The point at the cursor up / down (shift: finer)"},
    {"shift+← →", "... along"},
    {"ctrl+↑ ↓", "The segment the cursor's in bent"},
    {"Del", "The point at the cursor out"},
    {"1 … 6", "Start from sine, triangle, saw up / down, square, random"},
    {"click  drag", "A point made / moved (alt: off the grid)"},
    {"alt+drag", "A segment bent"},
    {"double click", "A point out"},
    {"right click", "Start from a shape, clear, back"},
    {"Esc  shift+Tab", "Back to the devices"},
};

static const ITEM FM_VIEW[] = {
    {"click a picture  e", "FM's view (e: what the focused knob is part of)"},
    {"click a box  1 … 6", "Pick operator A-D, the filter's or the pitch "
                           "envelope"},
    {"PgUp PgDn  wheel", "The algorithm (the wheel over it)"},
    {"Tab", "The envelope / the partials (an operator's)"},
    {"← →", "The envelope's corner / the partial at the cursor"},
    {"↑ ↓", "Its level (alt: finer)"},
    {"shift+← →", "The corner's time (alt: finer)"},
    {"ctrl+↑ ↓", "The segment to the corner bent"},
    {"drag a corner", "Its time and level (alt+drag a segment: bent)"},
    {"click  drag", "Partials painted (a wave other than the user one "
                    "becomes it)"},
    {"right click", "The algorithm, what's shown, the user wave, clear"},
    {"Esc  shift+Tab", "Back to the devices"},
};

static const ITEM TRACKS[] = {
    {"[ ]", "Previous / next track", A2(TRACK_PREV, TRACK_NEXT)},
    {"click", "A track, its M / S"},
    {"a", "An empty track: an instrument first"},
    {"click ●", "A device on / off"},
    {"click", "A rack's chain: show it, its M / S"},
    {"click a pad", "Show it and hear it (an empty one: load onto it)"},
    {"ctrl+alt+T", "A drum rack's return (under its pads; click: shown)"},
    {"ctrl+Del", "The drum rack's return shown, deleted"},
};

static const ITEM BROWSER[] = {
    {"ctrl+B", "The browser: open, its keys, closed", A1(BROWSER)},
    {"↑ ↓ PgUp PgDn", "Move through it"},
    {"Enter → ←", "Open a folder; up (also Backspace)"},
    {"Enter", "Load: onto the device selected, else a clip, a track"},
    {"Enter", "A preset (◆): onto the device selected, else added"},
    {"shift+Enter", "A track preset: its devices into the selected track"},
    {"Enter", "A .dawproject / .flp / FL zip (▣): imported, opened"},
    {"shift+Enter", "A MIDI file: imported as a project, opened"},
    {"shift+Enter", "A folder: an instrument, or a kit's rack"},
    {"Enter", "A ctui-daw project (◈): its tracks (≡), the master"},
    {"Enter",
     "Its track: brought whole -- clips, automation, a group's tracks"},
    {"Enter", "Its device or rack (◆ ▤): after the one in focus"},
    {"→", "A track's devices, a rack's chains (▸)"},
    {"r", "Library: scan the projects for what recurs"},
    {"Enter", "Library: a candidate (★) brought in; → where it's used"},
    {"s", "Library: saved as a preset, what varies on macros"},
    {"Enter", "A .syx (▦): sent to a synth (the librarian's box)"},
    {"space", "Preview the file"},
    {"Esc", "Back to the devices"},
};

static const ITEM KEYS_OFF[] = {
    {"o", "Metronome on / off", A1(METRONOME)},
    {"b", "The knob's device on / off"},
    {"a", "Add an effect after the knob's device"},
    {"a, then → ←", "The picker: a category unfolded, folded"},
    {"a, then type", "The picker searched: names, vendors (Esc clears)"},
    {"click a device", "Select it: a load goes onto it, a b x g on it"},
    {"drag ⠿ (its title)", "Move it along its chain (Esc: not); alt+← →"},
    {"click [+]  right click", "Add a device; a device's menu"},
    {"double click a title", "Fold / unfold the device (its menu: Fold)"},
    {"double click a section", "Fold / unfold it: its name under its knobs, "
                               "or its ▸ column"},
    {"a rack's menu", "Chains added, deleted; Split: bands, mid / side"},
    {"click ▾ ≡ ◎ (a rack)", "Fold it; its chain list, its macros shown / "
                             "hidden (its strip)"},
    {"click a rack's [+]", "Add a device into its empty chain"},
    {"c", "A plugin's parameters: knobs picked, values"},
    {"shift+C", "The plugin started again (crashed, hung)"},
    {"x", "Remove the knob's device"},
    {"k", "Its sidechain: from the next track; a MIDI Out's port"},
    {"shift+K", "Its sidechain: post FX / post mixer; an External "
                "Instrument's input"},
    {"m s", "Mute / solo the track", A2(MUTE, SOLO)},
    {"q", "Quit", A1(QUIT)},
};

static const ITEM MACROS[] = {
    {"g", "The knob's device into a rack of its own"},
    {"1 … 8", "The knob onto its rack's macro (again: off it)"},
    {"l", "MIDI learn: the knob takes the next controller"},
    {"Del", "Learning: forget the knob's controller"},
    {"Esc", "Learning: done"},
    {"r", "The knob's macro / controller range, min .. max"},
    {"w", "Save the knob's device as a preset (a rack's: all)"},
};

static const ITEM PROJECT[] = {
    {"ctrl+Z", "Undo", A1(UNDO)},
    {"ctrl+Y ctrl+shift+Z", "Redo", A1(REDO)},
    {"ctrl+S", "Save (the first time: asks for its folder)", A1(SAVE)},
    {"ctrl+alt+S", "Save in another folder", A1(SAVE_AS)},
    {"ctrl+O", "The projects: open one, p pack it", A1(PROJECTS)},
    {"ctrl+alt+E",
     "Export audio: the song or the loop, WAV / FLAC, "
     "stems, normalized",
     A1(EXPORT)},
    {"File > Export MIDI...", "The song or the loop as a .mid"},
    {"(a MIDI clip's menu) Export MIDI...", "That clip as a .mid"},
    {"File > Project info...", "The song's title, artist, genre...: tags "
                               "in its exports"},
};

static const ITEM WINDOW[] = {
    {"?", "These keys", A1(HELP)},
    {"F10  click a title", "The menu bar; ← → its menus"},
    {"ctrl+,  File > Settings...",
     "The settings: autosave, audio, the look "
     "(written to config.json)",
     A1(SETTINGS)},
    {"ctrl+Q", "Quit (unsaved changes: asked once)", A1(QUIT)},
};

#pragma GCC diagnostic pop

#define SEC(name, items) {name, items, (int)(sizeof items / sizeof *items)}

static const SECTION SECTIONS[] = {
    SEC("Transport", TRANSPORT),
    SEC("The Arrangement", ARRANGE),
    SEC("The grid (the Arrangement's, the roll's)", GRID),
    SEC("The Arrangement's tracks", ARRANGE_TRACKS),
    SEC("The Mixer", MIXER),
    SEC("Automation", AUTOMATION),
    SEC("Tempo lane", TEMPO_LANE),
    SEC("Inputs and recording", RECORD),
    SEC("A clip's notes (the piano roll)", ROLL),
    SEC("Audio clips", AUDIO),
    SEC("The computer keyboard", KEYBOARD),
    SEC("Knobs (the devices)", KNOBS),
    SEC("Modulation (the synth's and FM's matrices)", MODULATION),
    SEC("Rack modulators", RACK_MODS),
    SEC("An LFO's editor", LFO_EDITOR),
    SEC("FM's view", FM_VIEW),
    SEC("Tracks and devices", TRACKS),
    SEC("The browser", BROWSER),
    SEC("With the keyboard off", KEYS_OFF),
    SEC("Macros, MIDI learn, presets (keyboard off)", MACROS),
    SEC("The project", PROJECT),
    SEC("The window", WINDOW),
};

/* a row's command(s) not at their defaults */
static int rebound(const DAW_ACTMAP *actmap, int act) {
  for (; act; act >>= 8) {
    if (!daw_actmap_is_default(actmap, (act & 0xff) - 1)) {
      return 1;
    }
  }

  return 0;
}

/* the row's command(s) keys as they are ("—" for none) */
static void keys_of(const DAW_ACTMAP *actmap, int act, char *out, size_t cap) {
  out[0] = '\0';
  for (; act; act >>= 8) {
    char one[64];
    daw_actmap_text(actmap, (act & 0xff) - 1, 0, one, sizeof one);
    const size_t at = strlen(out);

    snprintf(out + at, cap - at, "%s%s", at ? "  " : "", one[0] ? one : "—");
  }
}

int daw_help_lines(DAW_HELP_LINE *out, int cap, const DAW_ACTMAP *actmap) {
  int count = 0;
  for (size_t s = 0; s < sizeof SECTIONS / sizeof *SECTIONS; s++) {
    if (count < cap) {
      out[count++] = (DAW_HELP_LINE){.header = 1, .what = SECTIONS[s].name};
    }

    for (int i = 0; i < SECTIONS[s].count && count < cap; i++) {
      const ITEM *item = &SECTIONS[s].items[i];
      out[count] = (DAW_HELP_LINE){.what = item->what};
      snprintf(out[count].keys, sizeof out[count].keys, "%s", item->keys);

      if (actmap && rebound(actmap, item->act)) {
        keys_of(actmap, item->act, out[count].keys, sizeof out[count].keys);
      }

      count++;
    }
  }

  return count;
}

int daw_help_split(const DAW_HELP_LINE *lines, int count) {
  int best = count;
  int best_h = daw_help_rows(lines, 0, count);

  for (int i = 1; i < count; i++) {
    if (!lines[i].header) {
      continue;
    }

    int rows = daw_help_rows(lines, 0, i);
    int rows_at = daw_help_rows(lines, i, count);
    int h = rows > rows_at ? rows : rows_at;

    if (h < best_h) {
      best_h = h;
      best = i;
    }
  }

  return best;
}

int daw_help_rows(const DAW_HELP_LINE *lines, int from, int to) {
  int rows = 0;
  for (int i = from; i < to; i++) {
    rows += 1 + (lines[i].header && i > from);
  }

  return rows;
}

int daw_help_width(const char *text) {
  int w = 0;
  for (; *text; text++) {
    w += ((unsigned char)*text & 0xc0) != 0x80;
  }

  return w;
}

void daw_help_place(const DAW_HELP_LINE *lines, int count, const char *hint,
                    int max_w, int max_h, DAW_HELP_BOX *box) {
  box->keys_w = 0;
  for (int i = 0; i < count; i++) {
    int width = daw_help_width(lines[i].keys);
    box->keys_w = !lines[i].header && width > box->keys_w ? width : box->keys_w;
  }

  box->col_w = 0;
  for (int i = 0; i < count; i++) {
    int w =
        daw_help_width(lines[i].what) + (lines[i].header ? 0 : box->keys_w + 2);
    box->col_w = w > box->col_w ? w : box->col_w;
  }

  /* one column while it fits the height, two while they fit the width */
  int one = daw_help_rows(lines, 0, count);
  box->split = count;
  box->total = one;
  int content = box->col_w;

  if (one + DAW_HELP_CHROME > max_h &&
      2 * box->col_w + DAW_HELP_GAP + 4 <= max_w) {
    box->split = daw_help_split(lines, count);
    int rows = daw_help_rows(lines, 0, box->split);
    int rows_at = daw_help_rows(lines, box->split, count);

    box->total = rows > rows_at ? rows : rows_at;
    content = 2 * box->col_w + DAW_HELP_GAP;
  }

  int width = daw_help_width(hint);
  content = width > content ? width : content;
  /* a cell of padding inside each border */
  box->w = content + 4 < max_w ? content + 4 : max_w;
  box->h = box->total + DAW_HELP_CHROME < max_h ? box->total + DAW_HELP_CHROME
                                                : max_h;
  box->w = box->w < 0 ? 0 : box->w;
  box->h = box->h < 0 ? 0 : box->h;
  box->rows = box->h > DAW_HELP_CHROME ? box->h - DAW_HELP_CHROME : 0;
}

int daw_help_scroll(const DAW_HELP_BOX *box, int scroll, int delta) {
  int most = box->total - box->rows;
  int to = scroll + delta;
  return to > most ? (most > 0 ? most : 0) : (to < 0 ? 0 : to);
}
