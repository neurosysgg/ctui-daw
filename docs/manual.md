# ctui-daw manual

This manual is organised by task. For the complete key list see
[keys.md](keys.md), or press `?` in the program. Other reference pages:
[devices.md](devices.md), [cli.md](cli.md), [config.md](config.md),
[formats.md](formats.md), [plugins.md](plugins.md), [import.md](import.md).

Key names are written as `ctrl+S`, `shift+M`, `alt+↑`. A lower-case letter
means the plain key and `shift+X` means the capital.

## The screen

From top to bottom:

- **The transport bar.** ■ stop and ▶ play, ● record, ♩ the metronome, the tempo
  and meter, the position as bar.beat.tick, the song's key, the computer
  keyboard's octave and velocity (⌨), the MIDI keyboard in use, the audio
  load and the xrun count. At the right are the project's name and a • when there
  are unsaved changes.
- **The Arrangement**, or the Mixer in its place. Tab switches between them.
- **The detail area.** The selected track's devices, or an opened clip, or an
  editor such as the LFO editor. The line between it and the Arrangement drags up
  and down.
- **The browser**, when it's open (ctrl+B).
- **The piano strip**, which shows what's being played.
- **The bottom line.** It shows the keys for what you're doing now, and messages
  when there are any. Read it when something doesn't happen: it usually says why.

### Which part has the keys

The keys go to the Arrangement (or Mixer) or to the detail area. F6 switches
between them, clicking one gives it the keys, and Esc returns to the Arrangement.
shift+Tab switches the detail area between an opened clip and the devices.

### The computer keyboard

When ctui-daw starts, the computer keyboard plays notes into the selected track:

`a s d f g h j k l ; '` are white keys from the octave's C, and `w e t y u o p`
black keys. `z` `x` change the octave and `c` `v` the velocity.

Keys go by their place on the keyboard rather than the letter they type, whatever
your layout, in a terminal with the kitty keyboard protocol.

**shift+M switches the keyboard off and on.** With it on, those letters are notes,
so plain-letter commands don't work. With it off, they're commands:

- `q` quits, `o` switches the metronome, `m` `s` mute and solo the track.
- `a` adds a device after the focused one, `x` removes it, `b` switches it on and
  off, `g` puts it in a rack of its own, `w` saves it as a preset.
- `1` .. `8` put the focused knob on a macro, `r` sets a macro's or a controller's
  range, `l` is MIDI learn, `k` and `shift+K` set a sidechain.
- `c` and `shift+C` are a plugin's parameters and restart, and `e` opens a plugin's
  editor, FM's view or an LFO's editor.

Commands with ctrl, alt or shift work either way, apart from the few that are
marked below.

### Menus

A right click opens a menu on nearly everything: clips, empty lanes, track
headers, the ruler, the BPM, devices and knobs, notes in the piano roll, Mixer
strips. shift+F10 opens the focused knob's menu from the keyboard. Take lanes have
no menu.

### The grid

The Arrangement and the piano roll each have a grid of their own, saved with the
project: adaptive (following the zoom) or fixed, from 8 bars down to 1/32, with
triplets. `ctrl+1` and `ctrl+2` make it narrower and wider, `ctrl+3` is triplets,
`ctrl+4` snapping, and `ctrl+5` fixes it at what it shows or makes it adaptive
again. Clicking the grid's name opens its menu. Holding alt while dragging does the
opposite of the snap setting.

### Text size in a window

A window of its own (`-w`) draws its text at the desktop's scale for the screen:
on a 4K screen at 150 %, the same size as other programs. **View → Desktop
scaling** turns that off and draws the text at 100 %, still sharp, so more fits:
on a 4K screen at 150 %, half as many rows and columns again. It's on again the
same way. `"desktop_scaling": false` in [config.json](config.md) starts at 100 %.
In a terminal or in ctui-wm, the text size is theirs and the entry is greyed out.

### Settings

**File → Settings...** (`ctrl+,`) lists what [config.json](config.md) can set,
under General (autosave, the projects folder, the SysEx gap), Audio (the driver,
the buffer size, threads, rendering ahead, the record offset) and Look (the theme,
the look, desktop scaling, opening in a window) and Keys (the global commands'
keys). A theme is a look and the DAW's
own colours together; [config.md](config.md#themes) has the built-ins and how to
make your own. `↑ ↓` picks a row, `← →` changes it
(shift: ten steps), Enter types a value or flips one, Del puts it back to its
default, Tab moves to the next section, Esc closes it. The wheel over a row changes
it too.

Keys lists the commands that work anywhere or across the Arrangement (play,
save, undo, the views, the tracks' and clips' edits: [keys.md](keys.md#the-commands-configjson-rebinds)
has them). Enter on one, then a key, gives it that key in place of its own;
`+` (or Insert) adds a key beside them. A key another command has is said first:
a second Enter takes it from that command, Esc leaves it. Del puts a command's
keys back, Backspace leaves it with none. The menus and `?` show the keys as
they are. A command on a plain character (a letter, a digit, a symbol) waits
for the part with the keys: its own key of that character comes first. While
the computer keyboard plays notes, its letters are notes, and of the other
plain characters only play, the tempo, the keyboard, the track keys' and the help's
commands take one. Keys inside a view stay as they are.

A change is written to config.json at once, only that key's text: your comments
and the rest of the file stay as they are, and the file before the change is kept
as `config.json.bak`. Most changes apply at once; a row marked *next start*
applies the next time ctui-daw starts, and `--driver` and `--quantum` on the
command line still win over it. If config.json doesn't parse, the settings say
so and changes last only for the session: the file isn't touched.

### Terminals

kitty gets pixel lanes and drawn controls; a terminal with the kitty keyboard
protocol gets key releases and ctrl+shift keys. The README's
[What you lose outside kitty](../README.md#what-you-lose-outside-kitty) has the
details.

## Projects and saving

### What a project is

A project is a folder:

```
My Song/
  project.json        the project, readable JSON
  project.json.bak    the previous save
  samples/            copies of the audio files it plays
    recorded/         audio takes
    frozen/           frozen tracks
    bounced/          bounces
    cropped/          cropped clips' files
  plugins/            plugins' saved states
  import.txt          after an import: what didn't come across
  Exports/            where exports go by default
```

New projects run at 48 kHz.

Each single audio file the project plays is copied into `samples/` when you save.
SFZ instruments and sample folders stay where they are and are named by path, so
**moving a project that uses them to another machine needs those files too**.

### Saving

- **ctrl+S** saves. The first time, it asks for a folder and offers one in the
  projects folder (`~/Music/ctui-daw`, or `"projects"` in
  [config.json](config.md)). A bare name goes under the projects folder, and `~`
  means your home.
- **ctrl+alt+S** saves into another folder. If that folder already holds a
  project, you're asked first: Enter again replaces it, Esc keeps it.
- **ctrl+Q** quits. With unsaved changes it warns once; ctrl+Q or `q` again quits
  without saving. In a window it opened itself (`-w`), its
  close button or the desktop's close does the same. A window's title is the
  project's name, with a • while there are unsaved changes.

Saves are written to a temporary file and renamed, so a crash can't leave half a
`project.json`. Before each save, the previous `project.json` is copied to
`project.json.bak`. To go back one save, copy it over `project.json`.

The project's JSON may be at most 64 MB; a save past that refuses, with a message,
and leaves the last save in place.

### Autosave and recovery

While there are unsaved changes, ctui-daw writes them every minute to one file per
project under `$XDG_STATE_HOME/ctui-daw/autosave` (by default
`~/.local/state/ctui-daw/autosave`). `project.json` is left alone. Change the
interval in File → Settings... (`"autosave"` in config.json, in seconds); 0 turns
it off.

Saving or quitting removes the autosave. So if one is left, a session ended early,
and the next time you open that project (or start with a new one, for work that
was never saved) a menu asks:

- **Restore the changes from *date***: the project comes back and counts as
  unsaved until you press ctrl+S.
- **Keep what's saved** (**Start empty** for a project without a folder).

The question comes back each time the project opens until you answer it. Once
it's answered, the file is kept as `NAME.kept.json` in the autosave folder, so you
can still take it back by hand. Only the last one is kept. Quitting without
saving (`q` twice) keeps the last autosave the same way.

An autosave holds each plugin's state as it was last taken (at a save, for
example), so changes made only inside a plugin's own window since then may not be
in it.

### Opening projects

**The start screen** is what ctui-daw opens on when it's started with no song and
there's a project to offer. It lists the recent projects (the last 20 opened or
saved here, newest first) beside New project, Open a project... (the Projects
view) and Settings..., and under them your templates. ↑ ↓ pick, Tab moves
between the columns, Enter opens, and Esc leaves it for the starter project
under it. A recent project whose folder is gone shows `(gone)`. Del
removes the one picked from the list, and leaves the project itself alone. File
→ Start screen... opens it again, and File → New starts a new project. Either
asks once first when there are unsaved changes. The list is kept in
`$XDG_STATE_HOME/ctui-daw/recent.json` (by default
`~/.local/state/ctui-daw/recent.json`).

**Templates**: File → Save as template... asks for a name (the project's is
offered) and saves the project as that template. A name that's taken asks once
before replacing it. A template is a project folder in
`$XDG_DATA_HOME/ctui-daw/templates/` (by default
`~/.local/share/ctui-daw/templates/`), so you can rename or delete one there. On
the start screen, Enter on a template starts a new, untitled project from it:
the first ctrl+S asks where to save it and copies its samples there. The
template is left as it was.

**ctrl+O** opens the Projects view: a row for each project in the projects folder,
with its tempo, length, tracks, size, the date it was saved and the state of its
package. A folder holding projects shows as a group.

Enter opens a project in the background (a group: goes in), and `←` or Backspace
back out. `s` sorts by date or name, `p` packs, `r` reads the folder again, and Esc
or ctrl+O closes. With unsaved changes, Enter asks once first.

### Missing files

A sample that isn't found doesn't stop a project from opening:

- An audio clip whose file is gone stays where it was, drawn with **(missing)**
  after its name, and is silent.
- Instruments keep their place and name, and are silent.
- The bottom line says how many problems there were, and all of them are in the
  log.

Missing samples **stay in the project**. Saving keeps naming the file, so when the
file is back, reopening the project finds it. A frozen track whose file is gone
opens unfrozen, playing its devices.

A plugin that isn't installed stays as a placeholder with its state kept, shown as
"(vst3, missing)". See [Plugins](#plugins).

### Moving a project: packages

`p` in the Projects view, or `ctui-daw pack FOLDER`, writes `FOLDER.tar.gz` beside
the folder: `project.json`, `samples/`, `plugins/` and everything else in it apart
from dot files and backups. Any `tar` can read it. In the Projects view, a project
whose package is up to date shows ✓, and "older" once it's been saved since.

To unpack, open the package: `ctui-daw PACKAGE.tar.gz`, or Enter on it in the
Projects view, unpacks it into a folder beside it and opens that. `ctui-daw unpack
PACKAGE.tar.gz FOLDER` unpacks elsewhere.

### Undo

ctrl+Z undoes, ctrl+shift+Z or ctrl+Y redoes. The last 500 steps are kept. A knob
turned in one gesture is one step. The history isn't saved with the project.

## Tracks

### Kinds of track

- **MIDI tracks** hold MIDI clips and play an instrument.
- **Audio tracks** hold audio clips and record from an input.
- **Group tracks** sum the tracks inside them. Groups nest.
- **Return tracks** (A, B, ..., up to 12) take sends, and sit after all other
  tracks.
- **The master** has a fader and a pan, but no mute, solo, clips or automation
  lanes. Devices an imported project put on it play, but the screen doesn't show
  them, so they can't be edited or added to.

### Making tracks

`ctrl+T` makes an audio track after the selected one, `ctrl+alt+M` a MIDI track
and `ctrl+alt+T` a return. You can also click **+ MIDI + Audio + Return** after the
last lane, double click below the lanes for a MIDI track, or use a header's menu.

On an empty MIDI track, `a` with the keyboard off offers an instrument, and the
browser loads onto it.

### Working with tracks

`↑` `↓` select a track. ctrl+click a header (either mouse button) adds or takes
away one track at a time; alt+click selects the run up to it, and shift+click
does too in a terminal that passes it (kitty keeps shift+click for its own text
selection, see the README). `ctrl+G` groups what's selected when it all sits
under the same parent, moving the tracks next to each other first. Other tracks
between them stay out of the group. `[` `]` work from either part of the screen.
Enter or a click on ▾ folds a group, `ctrl+R` or a double click on the name renames, and `ctrl+Del`
deletes.

`ctrl+alt+↑` `↓`, or dragging a name, moves the selected tracks. Drag any one of
them: tracks picked apart come along, side by side, and stay selected. A click on
one without dragging selects it alone. Dragged onto a
group's lower half they go inside it, and moved past its ends they leave it. A group
moves whole, and returns stay last. A right click inside the selection keeps it:
the header's menu acts on all of it.

A header's menu also has Colour, Save as a preset, Arm, Mute, Solo, Input, Freeze,
Bounce and Choose its automation lane.

### Heights and zoom

`-` `=` or ctrl+wheel zoom time. `alt+-` `alt+=`, or ctrl+shift+wheel at the
pointer, zoom the lanes' height, from a row a lane to eight; a track with a height of
its own grows and shrinks with the rest. `alt+H` makes the lanes as tall as shows
every track (a row each when even that's too many), and `alt+H` again puts them back.
`alt+shift+-` `alt+shift+=`, or dragging a header's bottom edge, change the selected
tracks'. `alt+Z` is Auto Zoom, which enlarges the selected track. alt+wheel changes
the waveforms' height and `alt+G` switches them between dB and linear. The wheel
scrolls down (shift: along), and so do `PgUp` `PgDn`. Tilting the wheel moves along
the timeline, and along the devices, the Mixer's strips, the notes and a clip's
waveform too. In a window of its own or in [ctui-wm](https://github.com/neurosysgg/ctui-wm), so does scrolling sideways on
a touchpad, and a hi-res wheel's or a touchpad's finer steps move the lanes a row at
a time and the timeline by part of a column. There the Arrangement also glides to
wherever it scrolls (the wheel, the keys, a scrollbar, the playhead followed): the
lanes, their headers, the ruler and the tempo lane move by the pixel, and a click
lands it at once. A finer step short of a row moves the lanes by its share of one,
and once the wheel's still for a moment they settle on the nearest row (a click
settles them at once). The devices' row glides along the same way, the notes both
ways (the keyboard down with them, the ruler and the velocities along), and the
browser's, the projects', the start screen's, the parameter list's and Settings >
Keys' lists down. In a terminal they move by whole cells. `ctrl+F` turns following
the playhead on and off.

While the song plays, an input's monitored or anything sounds (and a few seconds
after, while the meters fall), the screen is drawn up to 240 times a second in a
window of its own or in ctui-wm: the playhead, the meters, the analyzers and the
monitors move at the display's rate, and a window of its own draws once for each
frame its display shows. In a terminal it's about 30 times a second. Otherwise
the screen is drawn when something on it changes, and a few times a second.

Mute and solo are live. A muted track still uses the CPU its devices need. A solo
leaves the returns playing.

## Clips

### The cursor and playing

The cursor is the insert marker. `←` `→` move it a grid step (ctrl: to a clip's
edge), Home and End go to the start and end. Clicking the ruler puts the playhead
and the cursor there.

Space plays from the cursor or stops. shift+Space plays on from where it stopped.
Playing into a held note starts it there.

ctrl+L loops the clip at the cursor (or its bar), or turns the loop off. The ruler's
menu loops a bar; to loop anything else, select it (below) and press ctrl+L.

### Editing clips

| Key / mouse | Does |
| --- | --- |
| double click a lane | new MIDI clip there (audio track: the browser) |
| `ctrl+shift+M` | new MIDI clip, a bar long |
| drag a clip | move it, onto another track of its kind too |
| drag its edge | trim it |
| drag ■ ○ on the selected audio clip | its fade's length, its curve |
| `shift+←` `→` | move it a grid step |
| `alt+↑` `↓` | move it onto the track of its kind above / below |
| `ctrl+D` | duplicate after itself |
| `ctrl+C` `ctrl+X` `ctrl+V` | copy, cut, paste at the cursor |
| `ctrl+E` | split at the cursor |
| `Del` | delete |
| `0` | mute / unmute the clip |

Trimming never loses anything: trimmed notes and audio come back when you drag the
edge out. Clips don't overlap: what a clip lands on is cut back, split or replaced.
A muted clip is drawn grey and marked "(muted)", and is kept, copied and saved like
any other, but never played.

In kitty the selected audio clip shows a square handle (■) at the top of its
body where each fade ends (with no fade, just inside the clip's corner). Drag it
left or right to set the fade's length. Once a fade is wide enough, a ring (○) sits
halfway along its curve: drag it up for a fuller curve, down for a slower one. Each
drag is one undo, and the clip view follows it as it moves.

A clip's menu has Rename and Colour. Empty, or None, makes it follow its track.
Splits and copies keep them.

Notes crossing a clip's end are cut there.

### Time selections

ctrl+drag selects a stretch of time on the tracks dragged over; on the ruler, on
every track, with the tempo. `ctrl+C` `ctrl+X` `ctrl+V` copy, cut and paste it with
its automation, `Del` deletes it leaving the gap, `ctrl+L` loops it, and Esc drops
it. A right click also offers a clip of that size.

To change the song's length, use the time commands, where what's after moves:
`ctrl+alt+X` cuts time, `ctrl+alt+V` pastes it at the cursor, `ctrl+alt+D`
duplicates it, `ctrl+shift+Del` deletes it, and `ctrl+I` inserts as much silence.

## The piano roll

Press Enter on a MIDI clip, or double click it, to open its notes below the
Arrangement. shift+Tab goes between the notes and the devices. Esc deselects, and
again goes back to the Arrangement.

The rows are pitches and the velocities run along the bottom. Notes outside the
clip show dim.

| Key | Does |
| --- | --- |
| arrows | move the cursor (`ctrl+←` `→`: to the notes' starts; `PgUp` `PgDn`: an octave) |
| `Enter` | make a note a grid step long, or take out the one there |
| `shift+arrows` | move the notes selected (else the cursor's) |
| `alt+↑` `↓` | move an octave |
| `alt+←` `→` | shorter / longer by a grid step |
| `ctrl+↑` `↓` | velocity |
| `ctrl+A` | select all |
| `ctrl+C` `ctrl+X` `ctrl+V` | copy, cut, paste at the cursor, into any clip |
| `ctrl+D` `ctrl+U` `Del` | duplicate, quantize (none selected: all), delete |

With the mouse: drag a note to move it, its first column to trim, its last to
resize. A double click makes or deletes a note, and shift+click adds to the
selection. A drag from an empty spot is a rubber band (shift adds to the selection).
Clicking the keyboard plays a note. A drag in the velocity row sets velocity, for
the selected notes too.

`b` is draw mode (✎ in the corner): a press draws a note, dragging makes it longer,
and a press on a note takes it out.

What a note lands on gives way on its pitch.

### Controller lanes

A clip also holds controller lanes: pitch bend, channel pressure, program
changes, any CC or 14-bit CC, and RPNs and NRPNs (a synth's parameters by
number, sent as its number then the value's data entry). They play with the clip, to
the track's instrument. A built-in device or plugin that maps a controller to a
parameter gets it as that parameter's change, and a plugin with a program
parameter takes a program change as its program
([plugins](plugins.md#midi-to-a-plugin)). They move, copy and split with the
clip, and a locate sends each lane's value there first.

The panel under the notes shows the velocities or one lane. `shift+E` goes
through them, and past the last opens a menu of new lanes: bend, pressure,
program, SysEx, a note's pitch, pressure and timbre, the common CCs by name, and
"CC, RPN or NRPN number..." for any other: type a CC's number (`74`), `cc14 1`,
`rpn 0`, or `nrpn 1234` (`nrpn 9:82` the same, as MSB:LSB, the way synth manuals
list them). A lane is
drawn as automation's line, its name and the value at the cursor on the left. An
RPN's or NRPN's value is its data entry's: the MSB (`12`), with the LSB after it
when that isn't 0 (`64:5`); `alt+↑` `↓` steps it 8 MSBs (shift: one).

| Key | Does |
| --- | --- |
| `shift+E` | the panel's next lane (past the last: a new one) |
| `shift+A` | the keys to the lane shown, or back to the notes |
| `Enter` | (the lane's keys) a point at the cursor, or the one there out |
| `alt+↑` `↓` | the point's value (shift: finer); `ctrl+alt`: the segment bent |
| `shift+J` | the segment's curve type (curves, hold, stairs, pulse, wave) |
| `shift+←` `→` | the point a grid step along |
| `Del` | the point out |

With the mouse: click in a lane to make a point and drag to move it (alt: off the
grid); right click a point to take it out, elsewhere to pick a new lane.

A lane sends its value from the clip's start, then each change at its resolution
(7 bits; 14 for bend, a 14-bit CC, an RPN and an NRPN), on a 1/64-beat grid
along a moving segment. A program lane sends only at its points. An RPN or NRPN
sends its number every time, then the value's MSB and LSB (CC 101 / 100 or 99 /
98, then 6 and 38); a CC 6 or 38 lane of its own sends the null RPN first, so a
synth doesn't take it for the last parameter's.

The SysEx lane (in the new-lane menu after the program) holds SysEx messages, a
patch sent at the song's start or a bar, say. Each is a marker at its time,
labelled with its maker's ID and its length (`41 12B`; `+1` when another shares
its cell); with the cursor on one, its bytes show under it. With the lane's keys,
`Enter` lists the `.syx` files in the SysEx folder and puts the one picked in at
the cursor. A file's messages are spaced out: each next one after the one before
would have gone at MIDI's speed, and the gap after it (config.json's
`sysex_gap_ms`). `shift+←` `→` moves the one at the cursor a grid step, `Del`
takes it out. A `.syx` elsewhere goes in from the browser: Enter on it, then `c`
in the send box. With the mouse: drag a marker to move it, right click it to take
it out. A message's bytes aren't edited here. The messages play to the track's
MIDI Out, External Instrument or plugin at their times, and move, copy and split with the
clip. A locate doesn't send the ones before it again. In the Arrangement each
shows as a `◆` on its clip's title bar.

### A note's expressions

A note can have curves of its own (MPE's per-note expressions): pitch, in
semitones from the note's (up to 48 either way), pressure and timbre (0 to
100%). The Note pitch, Note pressure and Note timbre lanes (in the new-lane
menu after the SysEx; listed by `shift+E` once any note has one) show the curve
of one note: the one selected alone, else the one at the cursor. Editing a
curve selects its note, so moving the cursor away doesn't lose it. The lane's
keys and the mouse are a controller lane's. A curve is drawn along its note
only, and its points stay within the note. The pitch lane spans 12 semitones
either way (`alt+↑` `↓` a semitone, shift an eighth), 48 once a point is past
12. A note with curves shows `~` after its start.

The curves belong to the note: they move, transpose, copy, paste and duplicate
with it, and go when it's deleted. What each instrument does with them is in
[devices](devices.md) (the Synth, FM, Sampler and Granular). Played from an MPE
controller, they're [recorded](#recording-midi). A MIDI Out set to MPE
[sends them to hardware](#mpe-out), and [MIDI files](#midi-files) carry them both
ways. Plugins get them as VST3 note expressions or as MPE over MIDI channels,
whichever they take ([plugins](plugins.md#note-expressions)).

### The song's key

Click the key on the transport bar to pick a root and scale and to lock notes to the
key. With a key set, rows outside it are dark. Locked, the cursor, moves and new
notes stay in it, and up and down move by degrees. The menu also has Fit notes to
the key. Notes you play or record aren't moved into the key.

## Audio clips

### Putting audio on a track

Select an audio track, open the browser with ctrl+B, and press Enter on a file. It
lands at the cursor as a clip. With another kind of track selected, the file loads
into a sampler instead.

Decoded formats are WAV, AIFF, FLAC, MP3, Ogg Vorbis and Opus. A file at another
sample rate is converted once to the project's rate and kept in
`~/.cache/ctui-daw/resampled/`, and saving copies it into `samples/`. That cache
isn't cleaned automatically.

Audio clips move, trim, split, copy and paste like MIDI clips.

### The clip view

Press Enter on an audio clip to open it. `←` `→` pick a setting, and `↑` `↓` or the
wheel change it (shift: finer). Del puts it back to its default.

- **Gain**, **Fade in**, **In curve**, **Fade out**, **Out curve**. A curve goes
  from -0.95 to 0.95. At 0 (`lin`) the fade is a straight line. Above 0 it's fuller,
  rising fast and then levelling off (+0.4 is close to equal power). Below 0 it's
  slower, like an exponential.
- **Warp**, **BPM** and **Mode**: see below.
- **Pitch**: transposes the clip without changing its speed, two octaves either
  way (`↑` `↓` a semitone, shift a cent). **Formants** on keeps a voice's formants
  where they were, so it doesn't sound like a chipmunk or a giant. See Tonal below.
- **Start** and **End**: where in the file it starts and stops (`↑` `↓` 10 ms,
  shift 1 ms; Del: the file's first or last frame). See below.
- **Rev**, **Invert**, **Swap**, **Mono**, **Norm**: reverse, invert the phase, swap
  the channels, sum to mono, normalize to the whole file's loudest frame. These are
  live and undoable, and the file isn't touched.

With the mouse, each fade has a handle (◆) on the waveform's top row, where the fade
ends. Drag it to set the fade's length. Drag up or down anywhere inside a fade to set
its curve: up is fuller, down is slower. A drag is one undo.

In kitty the waveform is pixels, and the fades are drawn as lines over it. Zoom with
ctrl+wheel or `-` `=`, down to the samples; move along with shift+wheel or `[` `]`;
`0` shows the whole clip again. The Arrangement shows the same: each clip's waveform with its gain and fades, and in
kitty a fade longer than a few pixels as its curve, with handles on the selected
clip (see Editing clips).

Press shift+W to see the whole sample. What the clip plays is lit and the rest is dimmed,
with `[` and `]` at its start and end; drag them to change those. Moving the start
keeps the clip where it is on the timeline and keeps its last frame, so the clip
gets shorter or longer. It can grow over what comes after it on the track, and
replaces it. Shift+W goes back to the clip.

Shift+C crops (so does Crop to what it plays, in the clip's right-click menu in the
Arrangement): what the clip plays is written to a new file, and the clip plays that
file, sounding exactly as before. The original file isn't touched. The new file goes in
the project's `samples/cropped/` (before the first save, in the data folder; saving
collects it). It's one undo step, and undoing it puts the clip back on the old file.

### Warping

A warped clip follows the song's tempo from its own BPM. Its **Mode** says how:

- **Re-Pitch** (the default) changes speed and pitch together, like a record played
  faster. It plays live.
- **Tonal** keeps the pitch whatever the speed: the clip is stretched in time. Drum
  hits stay single hits rather than being smeared.

A Tonal clip, and any clip with **Pitch** not at 0, plays a render: the clip worked
out offline, at high quality, following the song's tempo map and its warp markers.
A render is made in the background after each change, and the info line says
`(rendering...)` meanwhile. Until it's ready the clip plays Re-Pitch, without its
transpose. In the Arrangement the clip's title shows its mode and pitch, such as
`[Tonal +7 st]`, or `[Tonal +7 st, formants]` with Formants on, with `(rendering)` after it while the render is being made. Once
it's ready the clip's waveform is the render's, in the Arrangement and in the clip
view alike (the whole sample's view still shows the file). A render follows the clip around: moving the clip on a steady tempo keeps
it, but changing the tempo under it, its markers or its settings makes a new one.
Renders live in memory and aren't saved; opening the project makes them again. An
export, a freeze and the command line's `render` wait for them.

Clicking **Mode** turns Tonal on and off, and turning it on warps the clip if it
wasn't.

A file between 0.25 and 32 seconds is treated as a loop when you put it on a track:
it's warped at a BPM guessed from its length alone, with no beat detection (the
power-of-two number of beats that lands nearest 120 BPM). Anything longer plays at
its own speed.

To set it by hand, turn **Warp** on in the clip view and set **BPM** with `↑` `↓`
(shift: a hundredth). `*` and `/` double and halve it. The BPM can be 20 to 999.

**Warp markers** pin a beat to a place in the file. Between two markers, the speed
is whatever joins them. A marker changes nothing until you move it.

A double click adds one there, and `m` adds one at the playhead. Drag ▼ to move one
(on 16ths; shift: free), or pick one with `,` `.` and move it with `alt+←` `→`. `Del`
or a right click takes it out. Markers show only in the clip view.

## Recording

### Inputs

An audio track shows its input on the second row of its header, for example
`● Auto 1/2 USB Interface`. A new audio track takes the first pair of the system's
default source; an imported project's tracks have no input until you pick one.

- Click ● or press `ctrl+alt+R` to arm. Other tracks disarm; ctrl+click arms more.
- Click Auto or press `ctrl+alt+O` for monitoring: **In** always hears the input,
  **Auto** while armed, unless the track is playing back and not recording, and
  **Off** never.
- Click the input or press `ctrl+shift+I` to pick a source's channel or pair.

An armed track's meter shows its input. Up to 16 tracks record at once. Inputs are
saved with the project; they have no gain or phase invert of their own.

### Recording audio

F9, or a click on the transport's ●, records the armed tracks. While stopped, it
records from the next play; while playing, from then on. F9 again, or stopping,
ends the take.

- **shift+F9** cycles the count-in: off, 1 bar, 2 bars.
- **ctrl+F9** turns punch on: only what's inside the loop brace is kept.

Takes are written as 32-bit float WAVs to the project's `samples/recorded/`, or
under `$XDG_DATA_HOME/ctui-daw/recorded/` before the project is saved, in which case
saving copies them in. The take shows red on its lanes as it grows and lands as
clips where it was played. Undo removes the clips and leaves the files on disk.

### Getting the timing right

Takes are shifted by the latency PipeWire reports. To measure what's really there,
connect your interface's output to an input, or hold a microphone to the speaker,
and run:

```sh
ctui-daw latency [--input SOURCE[:CHANNEL]]
```

**This makes sound.** It plays 8 clicks, listens, and prints the round trip heard,
the latency reported and the difference. Put that difference in
[config.json](config.md) as `"record_offset_ms"`.

### MIDI inputs

A MIDI track's second row shows its arm, its monitoring and its input, for
example `● Auto All ins` or `● In TD-3 MIDI 1 · 2`. Click the input or press
`ctrl+shift+I` to pick one: **All ins** (every MIDI port and the computer
keyboard, what a new track takes), **Computer keyboard** alone, one of the
system's MIDI ports, or **No input**. Picking a port then asks for a channel:
all of them, 1 to 16, or an MPE zone (below). A port that's unplugged shows "(not here)" and takes
nothing until it's back. Up to 8 ports can be picked across the project; a
ninth hears nothing, and its track's input says "(past 8 ports: unheard)". A
track's input is saved with it, and changing it is an undo step.

Which MIDI tracks hear their input:

- every armed one (ctrl+click arms several). Several tracks can take one port,
  each on its own channel, for a multitimbral synth, or the same notes layered;
- every one on **In**, armed or not;
- with no MIDI track armed, the selected one, as if it were.

Monitoring **Off** means an armed track records what it hears without playing
it. Monitoring decides only what a track hears from its input: its clips play
either way.

An MPE controller gives each note a channel of its own, so each note bends,
presses and slides on its own. Pick **MPE, lower zone** (master channel 1,
notes on 2 to 16) or **MPE, upper zone** (master 16, notes on 15 to 1), then
the notes' bend range (2, 12, 24, 48 or 96 semitones; 48 is MPE's default);
the input then shows `· MPE`. A note channel's pitch bend, pressure (channel or
polyphonic) and CC 74 become that note's own [expressions](#a-notes-expressions):
its pitch (over the bend range), pressure and timbre. What the
channel sent just before the note is where it starts. The master channel's
messages reach the track as any channel's do. A controller that announces its
zone (MPE's configuration message, RPN 6) sets it on the tracks hearing it,
and one that announces its notes' bend range (RPN 0 on a note channel) sets
that; each is an undo step. The track's instruments get the expressions as
they come, and so do a MIDI Out set to MPE and a plugin that takes them.

### Recording MIDI

Every armed MIDI track records what its input brings, each into its own clips
and take lanes. With no track armed at all, the selected MIDI track records,
and its ● lights.

Notes go into the clip under them, merged with what's there, or into a new clip
across what was played. With punch on, only notes starting in the loop brace are
kept.

Controllers played (CCs, pitch bend, channel pressure, program changes, RPNs and
NRPNs) go into the
clip under them as its [controller lanes](#controller-lanes), held from each value
to the next. An RPN's or NRPN's number CCs (101 / 100, 99 / 98) select it and
its data entry (CC 6, then 38) is its lane's value, an MSB alone a value whose
LSB is 0; a data entry with none selected (or after the null RPN) is a CC 6 or
38 as it is. Increment and decrement (CC 96, 97) stay CCs. In each lane, the stretch recorded replaces what was there. Where
there's no clip, one is made across what was played, as for notes, so knob turns
with no notes are kept too. The sustain pedal isn't a lane: it holds the notes longer. SysEx played in
goes into the clip under it as its SysEx lane's messages, the same way. On an
MPE input, each note's expressions go into its own curves, thinned (points a
straight line passes within a twentieth of a semitone or half a percent of are
left out); a curve that never left its rest isn't kept.

Up to 16 MIDI tracks record at once.

### MIDI keyboards

ctui-daw connects itself to every MIDI keyboard the system has, as they come and go.
The transport bar names the keyboard and flashes with what it sends, and the piano
strip lights its notes. What a keyboard sends goes to the tracks whose input takes
its port and channel ([MIDI inputs](#midi-inputs)). The sustain pedal and All
Notes Off act on the notes from their own port and channel.

### MIDI out to hardware

A MIDI Out device ([devices.md](devices.md#dawmidi_out-midi-out)) sends a
track's notes and controllers to a hardware synth. Add it to a MIDI track (`a`,
among the MIDI effects), then pick its port with `k` or MIDI Port... in its menu
(the hardware MIDI inputs the system has, not Midi Through). Its channel knob
sets the channel. The panel's bottom edge names the port. The port is saved
with the project, and an unplugged one shows "(not here)" and links again when it
comes back. Up to 8 ports at once: devices naming the same port share it.

The hardware sounds in time with what's heard. What it's sent is held back by
the song's latency and the output's, and the delay knob trims that for the
synth. Its audio isn't in an export: record it into an audio track first.

#### MPE out

For an MPE synth, set the MIDI Out's **mpe** knob to lower (master channel 1,
notes on 2 up) or upper (master 16, notes on 15 down); its channel knob is then
not used. **voices** is how many note channels the zone has (15 at most) and
**bend range** their pitch bend's range in semitones (48, MPE's default). Each
note goes out on a note channel of its own (the free one that has waited
longest, else the one that's been busy longest), and its
[expressions](#a-notes-expressions) are that channel's pitch bend, channel
pressure and CC 74, starting just before its note on. The track's other
controllers go to the master channel. The zone's configuration (RPN 6, then the
bend range as RPN 0) is sent when MPE is turned on and whenever a knob of it
changes, after ending the notes that are sounding.

### A hardware synth as an instrument

An External Instrument ([devices.md](devices.md#dawexternal-external-instrument))
plays a hardware synth like a software one: its notes go out over MIDI and
the synth's audio comes back through an audio input. Add it to a MIDI track
(`a`, among the instruments), pick the synth's MIDI port with `k` and the input
its audio comes back on with `shift+K` (or MIDI Port... and Audio From... in
its menu). The input is always heard, with no arm needed, and its gain sets the
level.

The synth plays in time with the rest. Its latency is the round trip, which
is the input's latency plus its hardware latency knob, and every other track
is delayed to meet it. Set the knob by ear against the other tracks. The port
and the input are saved with the project. Its audio isn't in an export: record it into an audio track from the
same input first.

### MIDI clock

Edit > MIDI outputs... lists the hardware MIDI ports. Enter (or a click) turns
the clock on or off at one, whether a MIDI Out sends there or not, so a drum
machine's or a synth's sequencer can follow the song. The clock is 24 pulses a
quarter note from the tempo, ramps included. It runs while the song plays, not
while it's stopped or counting in. Play sends a start from the song's beginning,
or else the song position (in sixteenths) and a continue. A locate or the
loop's wrap sends a stop, then the next sixteenth's position and a continue,
and the clock goes on from that sixteenth. Stop sends a stop. The clock is held
back as the notes are, so the hardware's sequencer is in time with what's heard.
The ports are saved with the project, and an unplugged one stays in the list as
"(not here)" until it's turned off. The clock and MIDI Outs share the 8 ports.

### SysEx

Synths keep patches and patterns in SysEx messages. ctui-daw sends and
receives them, and saves them as `.syx` files in `~/Documents/ctui-daw/SysEx`.
It doesn't know any synth's own messages.

- **Receiving a dump:** Edit > SysEx... opens a box listing the MIDI inputs.
  The one under the cursor is listened to; start the dump on the synth, and the
  box counts the messages and bytes as they come. Enter names the file and
  saves it, and Esc drops it. Moving to another port starts again.
- **Sending a file:** Enter on a `.syx` in the browser opens the box listing the
  MIDI outputs. `+` and `-` set the gap between messages (5 ms a step, from
  config.json's `sysex_gap_ms`, 20 ms by default): each message goes whole, and
  the next once it has and the gap has passed. Enter sends; the box shows how
  many went, and Esc stops after the one going out.
- A SysEx played into an armed MIDI track goes on to its MIDI Out, as its notes
  do, and a long one goes out over several cycles with the track's other
  messages after it. Recording, it goes into the clip (below).
- **In a clip:** a clip's SysEx lane holds messages to send at their times
  ([controller lanes](#controller-lanes)); `c` in the send box puts the file in at
  the piano roll's cursor.

The same from the command line: `ctui-daw sysex` ([cli.md](cli.md#sysex)).

### Step input

Stop, arm the track and open the piano roll. A note played goes in at the cursor, a
grid step long, and the cursor moves on once the chord is let go.

### Take lanes and comping

Recording over a loop puts each pass on a take lane of its own under the track
(Take 1, Take 2, ...), and the track plays the newest. A take over existing clips
first keeps those clips on a lane.

`ctrl+alt+U` shows or hides the take lanes, and `↑` `↓` walk through them. Enter or a
click puts that take into the track at that place, `ctrl+Enter` a grid step of it
with the cursor moving on, and a drag along a take the range dragged. `Del` deletes
a take's clip and `ctrl+Del` the lane.

What the track plays shows lit on its takes and the rest dim. Each comp is one undo,
and take lanes are saved with the project.

## Devices and racks

A track's devices run left to right in the detail area: MIDI effects, the instrument,
audio effects. For what each device does, see [devices.md](devices.md).

### Adding and removing

Click **[+]**, use a device's menu, or press `a` with the keyboard off. Effects go
after the focused device.

`a` opens the picker. It lists categories (Instruments on an empty MIDI track,
MIDI effects on a MIDI track, then Analyzers, Delay & Reverb, Distortion,
Dynamics, EQ & Filter, Modulation, Pitch & Creative, Utility & Stereo, Racks).
`→` or Enter unfolds a category and `←` folds it. Inside a category the built-in
devices come first, then the VST3 plugins found, each list A-Z, with a plugin's
vendor on the right. A plugin's category comes from its VST3 subcategories
(`Fx|Dynamics` goes under Dynamics), and one that names none goes under Other.
Typing searches names and vendors: every word has to match, and what matches is
listed under its categories. Backspace takes a letter back, and Esc clears the
search, then closes the picker. The menus' **Add** entries hold the same
categories, built-ins only, plus an entry that opens the picker for the plugins. `b` or a click on the device's ● switches it on and off,
and `x` removes it.

A click on a device's title, picture or panel selects it, with none of its knobs
focused: its handle, the `⠿` by its name, lights up. A focused knob selects its
device too. `b`, `x`, `g` and `w` act on the selected device, `a` adds after it, and
a file from the browser goes onto it if it takes one.

To rearrange devices, drag one by its `⠿` (or anywhere on its title). A line shows
where it lands, the chain scrolls when you hold it at either end or turn the wheel,
and Esc leaves it where it was. `alt+←` `→` move the selected device a place, as do
**Move left** and **Move right** in its menu. A folded device's handle is at its foot, a
rack's at the foot of its strip. A device moves inside its own chain, among its own
kind: MIDI effects, then the instrument, then audio effects.

A device's panel is divided into sections by thin lines, each
named on the bottom edge. A double click on a title or a section folds it.

### Knobs

Tab or `→` moves to the next knob and `←` to the previous one. `↑` `↓` or the wheel
step it (shift: finer), `PgUp` `PgDn` take ten steps, and a drag turns it. Enter
types a value, such as `1.2k` or `-6`. Del or a double click sets its default. A
right click or `shift+F10` opens its menu, with the default, automation lanes and
modulation. A knob marked ● has an automation lane.

Some devices draw parameters as handles in a picture instead of knobs, such as the
Multiband Compressors' thresholds and splits, a compressor's threshold on its
transfer curve, or the Graphic EQ's bands ([devices.md](devices.md)). Tab and
`→` reach a handle as they reach a knob, and the keys, the menu and the double
click work the same. Clicking a handle's track moves the nearest handle to the
pointer, and dragging moves it along. With shift held, a drag moves it finely from
where it was. On a band display, the band whose handle was reached last is the
one whose knobs are shown. The Parametric EQ's nodes are a pair of handles each
(frequency across, gain up): a node is grabbed where it's pressed, not moved to
the pointer, and dragging moves both. The Graphic EQ's bars are drawn: dragging
across them sets each band the pointer passes.

### Racks

Racks hold chains side by side:

- **Layer Rack**: layers of instruments.
- **Pad Rack**: pads, each taking one note.
- **FX Rack**: parallel effect chains.
- **Note FX Rack**: parallel MIDI effect chains, their notes merged into what
  follows.

`g` with the keyboard off, or a device's **Group into a rack**, puts a device in a
rack of its own. A rack's menu adds and deletes chains (a rack keeps at least one).
Clicking a chain shows it, and it has its own M and S.

A rack is drawn as a strip down its left edge, then the devices of the chain it
shows, on the same rows as every other device, and a bracket closing it. The strip
holds its ● (on / off), ▾ (fold), ≡ (the chain list) and ◎ (its macros and other
knobs), with its name upright under them. The list and the knobs show in a frame
between the strip and the devices. By default the list shows when the rack has
more than one chain (a Pad Rack's pads always), and the knobs show when they have
something to say: a macro mapped, a modulator in use, a split, or a knob moved from
its default. ≡ and ◎, or **Show its chain list** and **Show its macros** in the
rack's menu, show or hide them, and the project keeps that. An empty chain has a
**[+]** of its own that adds into it.

Racks nest, a strip and a bracket each, so a chain six racks deep stays on the
same rows. A rack's **selector** knob picks among chains by their zones. Zones come
with what fills a rack, such as a folder of samples or a preset; there's nowhere to
edit them on the screen.

An FX Rack's **Mix** group has its dry / wet and an output gain.

**Splits.** The Split menu of an FX Rack gives each chain a part of what
comes in: Bands (a chain each, up to five), Mid / Side, Left / Right, or Bands at
12 dB. The split points are knobs. Chains past the parts get nothing.

**Pad Rack.** Click a pad to show it and hear it; clicking an empty one loads onto
it. In a kit made from a folder, the hats choke each other. A Pad Rack has its own returns under its pads:
`ctrl+alt+T` adds one there, click shows it, `ctrl+Del` deletes the one shown. A pad
or return shown has a Mixer panel of its own, with volume, pan and sends.

### Macros

Every rack has 8 macros, and each moves any number of knobs inside the rack,
each between its own min and max.

With the keyboard off, focus a knob inside the rack and press `1` .. `8` to put it
on that macro; pressing it again takes it off. `r` types the range. Min above max
inverts it.

### Modulators

Every rack has 8 modulators: an LFO, a random one, or an envelope started by the
rack's notes. Click **+ Mod** on the rack's panel (◎ shows it), then drag its ✥
onto a knob inside the rack.

The knob's menu sets depth (Modulate with), or alt+drag on the knob does. The dot
on a knob's ring shows where the modulators have it now. The knob itself still sets
where it sits. To draw an LFO's shape, use **Draw its shape** from the modulator's
menu.

An envelope in an FX Rack hears notes from the track chosen with the
rack's menu, **Modulators' notes from**.

### The instruments' own modulation

Synth, FM and Granular have a modulation matrix. Drag a source (✥ on an LFO or
envelope) onto a knob to add a row. A modulated knob shows a ring with its sweep.
Click a row's source or target to pick from a list, drag its amount, and right click
for invert and remove.

`e` with the keyboard off, or clicking its picture, opens an LFO's editor or FM's
view. In the LFO editor, `1` .. `6` start from a shape; Enter adds or removes a
point; the mouse drags points and alt+drag bends segments. Esc goes back.

### Sidechains

A device with a sidechain input (Receive among them) has **Sidechain from** in its
title's right-click menu: none, or any other track, and **After its mixer** once one
is picked. With the keyboard off and one of its knobs focused, `k` steps to the next
track, and `shift+K` switches between after the source's devices and after its
mixer. The source shows in the title, or on the panel's bottom edge when the title
is too narrow. A muted source still keys. A return can't be a source: it plays
after every send.

### MIDI learn

With the keyboard off, focus a knob and press `l`, then move a controller or play a
note. A note toggles between min and max. Tab goes to the next knob, Del forgets the
controller, and Esc ends it. `r` sets the range. A learned controller belongs to its
knob alone, and its moves aren't undo steps.

### Presets

`w` with the keyboard off saves the focused device as a preset (a rack's own knob:
the whole rack). Presets are JSON under `$XDG_DATA_HOME/ctui-daw/presets/` (by
default `~/.local/share/ctui-daw/presets/`) and appear in the browser's Presets
place. The Factory place has the ones that come with ctui-daw.

A track header's menu saves the selected tracks' sound as a track preset: chains,
mixer, colour, a group with its tracks, sends by the returns' names. Clips and
automation aren't included.

Enter on a track preset in the browser adds its tracks, each as the kind it was
saved from (a return's preset comes back as a return). `shift+Enter` loads it into
the selected track instead: the first track's devices go after the focused device,
or at the track's end, and nothing else changes -- not its mixer, colour or sends.
Onto a MIDI track without an instrument the whole chain comes across; onto any
other track only the effects do, and the message says how many devices were left
out. One undo takes them all back.

## The Mixer

Tab shows the Mixer in the Arrangement's place, with a strip per track and the
master at the right.

`←` `→` pick a strip (past the last: the master). `↑` `↓` move the volume (shift:
finer), `PgUp` `PgDn` ten steps, and `alt+←` `→` the pan. `alt+↑` `↓` pick what the
arrows move: the volume, the pan or a send. Enter types the value, in dB, and Del
sets its default; `shift+Del` centres the pan.

With the mouse: drag a fader, pan or send, and use the wheel on the one you clicked.
Click M, S or ● (ctrl+click to arm another too), ▾ to fold a group, and the peak
number to clear it. ctrl+click and alt+click on a strip's name select tracks as
in the Arrangement, and a right click inside them keeps them for the track's menu.
With several selected, dragging one's fader, pan or send (or the wheel or the keys
on it) moves them all by as much, each keeping its distance, and one undo puts them
back.

Meters show RMS lit, the peak held, and red once clipped. Faders and pans are heard
at once.

### Returns and sends

A strip has a send per return, under its pan. Each return's Pst / Pre, by a click or
`shift+P` with the keyboard off, takes all its sends after or before the senders'
faders; it's set per return rather than per send. A return's strip can send only to
returns after it. Strips show as many sends as fit.

A return goes into the master unless its header's menu sets **Output** to a group.
Then it's summed into that group before the group's devices and fader, so a bus
for everything (a pre-master) also gets its returns. Only tracks inside that group
can send to such a return. A return can send to it if its own output lands in that
group or in a group inside it. Sends that can't reach it aren't shown. If the group
is deleted, the return goes into the master. Where a return goes (`→ Master`,
`→ Bus`) shows under its name in the Arrangement and on its strip, in the row its
own send would take.

### Latency

Latency from lookaheads and plugins is compensated across the whole graph: tracks
into groups, sends, sidechains, a rack's chains. Each device's latency shows on its
panel's edge, and each track's and the song's on the Mixer.

**Reduced latency when monitoring**, in a track header's menu and off by default,
stops armed tracks (unless their monitoring is Off) and tracks on In from being
delayed to match the others while you play.

## Automation

`shift+A` turns automation mode on: each track's lane shows one of its envelopes over
its clips, volume first. `shift+E` shows the next lane, and focusing a knob or
picking a control in the Mixer shows that one's. A knob's menu adds, shows and
deletes its lane.

The lane's chooser picks any of them: `alt+E`, a click on the lane's name in the
track's header, or Choose its automation lane... in the header's menu. On top are
the lanes that have points, each by its device and parameter; below, the mixer and
every device of the track, each a submenu of its parameters with those that have
points first. Picking one shows it, empty if it has no points yet (`Enter` adds
them).

| Key / mouse | Does |
| --- | --- |
| `Enter`, click | make a point (Enter on one takes it out) |
| drag, `shift+←` `→` | move a point (alt: off the grid) |
| `alt+↑` `↓` | move its value (shift: finer) |
| drag ○, alt+drag, `ctrl+alt+↑` `↓` | bend a segment (its tension) |
| double click ○ | its tension back to none |
| right click ○ or the line, `shift+J` | its curve type |
| `Del`, double click, right click a point | take a point out |
| `shift+H` | thin the lane |
| ctrl+drag | a stretch: its menu's shapes, Del, copy and paste |
| `alt+↑` `↓`, shift+drag on a stretch | trim it |

`ctrl+C` on a stretch copies that lane's points alone; `ctrl+V` pastes them at the
cursor (a click on a lane drops the stretch and puts the cursor there), onto
whichever lane is showing, another track's or another parameter's too. The stretch's
menu copies the clips with their automation, as off the mode.

### Curves

Between two points, a ○ handle sits on the line: dragging it up or down bends the
segment, and the line follows the pointer. Each segment has a curve type, picked
from the handle's menu:

| Type | Tension |
| --- | --- |
| Single curve | a power bend (x⁴ at the ends) |
| Exponential | steeper, as a synth envelope's (e¹²ˣ at the ends) |
| Double curve | both halves bent, mirrored: eased in and out, or a shelf in the middle |
| Hold | none: the value holds, then jumps to the next point |
| Stairs, Smooth stairs | the number of steps, 2 to 33 |
| Pulse | the number of square cycles between the two values, 1 to 32 |
| Wave | the number of half sine cycles, 1 to 63 |

The handle hides on segments too narrow to hold it; alt+drag and the keys still
work there. Pulses and waves end on the next point's value.

### Overriding and recording

A knob moved by hand overrides its lane, and ↺ shows in the transport bar. Clicking
↺, or `shift+R` with the keyboard off, puts every lane back.

**Automation Arm** is `alt+F9` or a click on ∿. While recording (F9), moving a knob,
fader, pan or send, or a learned controller, writes its lane. When you let go, the
lane carries on as it was; writing ends after a 400 ms pause. With no track armed,
it records the automation alone.

The master has no lanes, a rack chain's volume and pan can't be automated, and
points can be selected only by stretch.

## Tempo and meter

Tempo points each hold a tempo and a meter, and a point steps or ramps to the next.
Ramps are linear in BPM. The tempo can be 20 to 999 BPM.

- `shift+T` or a click on the BPM types the tempo and meter: `128`, `6/8`,
  `97.5 3/4`.
- A drag across the BPM moves it a BPM per column (shift: a tenth), and so does the
  wheel per step.
- The wheel on the meter changes its beats, and a click types it.
- A right click on the BPM doubles or halves it, or makes a change from the cursor's
  bar. The ruler's menu makes one from any bar, and shows ♩ on it.

### The tempo lane

`alt+T`, or the menus, shows a lane under the ruler with the tempo as a line. Click
to make a point (alt: off the grid; shift: hundredths of a BPM), drag to move it,
double click to remove one (the first stays). A right click ramps to the next point
or steps, or types a tempo and meter there.

Tempo changes aren't recorded; they're drawn. The lane has no keys of its own.

An unwarped audio clip keeps playing at its own speed when the tempo changes; a
warped one follows.

## Freezing and bouncing

All of these are in a track header's menu.

**Freeze track** renders what the track's devices give, before its fader, from the
song's start, in a box that Esc cancels. Like an export it first waits for samples
and renders still loading, with the screen answering, and Esc cancels the wait. Frozen, the track plays that file and its
devices use no CPU. Its clips and devices are locked and shown with ❄, while its
fader, pan, sends, mute and solo stay live. **Unfreeze track** thaws it. Only MIDI
and audio tracks freeze; a group's tracks freeze one by one. A track that sends
to hardware (a MIDI Out or External Instrument with a port) doesn't freeze,
since the file would be silent and the hardware would stop playing: record
what the hardware plays instead.

**Freeze tail** sets how much comes after the song's end: Auto (until it's quiet),
or 1, 2, 4, 8 or 16 seconds.

A frozen track isn't rendered again if the tempo changes later. While one is
selected, the browser won't load anything; select another track first.

**Flatten track**, on a frozen track, turns it into an audio track of its file, and
its devices go.

**Bounce to new track** renders a track or group onto a new audio track under it,
leaving the original as it was. The new track gets the volume and pan but no sends.
Returns don't bounce. What hardware plays isn't in the file, and the message
says so.

Each works on the whole song. Files go to the project's `samples/frozen/` or
`samples/bounced/`, or under `$XDG_DATA_HOME/ctui-daw/` until the project is saved.

## Export

`ctrl+alt+E` (or File > Export audio) opens Export Audio. `↑` `↓` pick a row, `←` `→` change it, Enter on
Save as edits the path, and Enter elsewhere exports. If the file or a stem is
already there, the first Enter says so and the second replaces it. Esc closes the
box, and during an export stops it. A file is written beside its name and renamed
when the export has finished, so a stopped or failed export leaves what was there.
If samples or clips' renders are still loading, the export waits for them first,
saying "Export: waiting for N loads"; the screen keeps answering meanwhile, and Esc
cancels before it starts.

| Row | Choices |
| --- | --- |
| Range | the song, or the loop if there is one |
| File | WAV, FLAC |
| Bits | 16, 24 (default), 32 float (WAV only) |
| Rate | the project's, 44100, 48000, 88200, 96000 Hz |
| Dither | TPDF, off (16 and 24 bits) |
| Normalize | off, peak 0 dB, peak -1 dB, -14, -16 or -23 LUFS |
| Stems | off, or every track, group and return |
| Tail | none, 1 s (default), 2 s, 4 s; none for the loop |
| Save as | the path, by default in the project's `Exports/` |

Stems are files beside the main one, from the same start. It's all the tracks or
none. LUFS normalizing is held under 0 dBFS.

Every file carries the [project info](#project-info) as tags: a WAV's LIST/INFO
chunk, a FLAC's Vorbis comments. A stem's title is its track's name. The URL has
no tag in either format.

`ctui-daw export` does the same from the command line ([cli.md](cli.md)). A render
uses several threads, a core each by default, and gives the same bits as on one.

### Project info

File > Project info... holds the song's title, artist, album, genre, year,
track number, comment, copyright and URL. They're saved with the song and become
an export's tags; the FL Studio and `.dawproject` imports fill them in
([import.md](import.md)). `↑` `↓` pick a field, Enter types it (UTF-8), and Enter
again puts it in, which is an undo step. While typing, Esc leaves the field as it
was and `ctrl+U` clears it. Del clears the field picked. Esc, or Enter on Done,
closes the box. A comment's lines show on one row. One over 8 KB is shown and
can't be edited here. `ctui-daw info` reads and sets them from the command line
([cli.md](cli.md)).

### MIDI files

File > Export MIDI... writes the song, or the loop if there is one, as a Standard
MIDI File. A MIDI clip's menu (right click) has Export MIDI... for that clip
alone, from its start. The box has the range, Save as (the path, by default
`Exports/` with a `.mid`) and Export. The keys are Export Audio's. The file is
written at once, nothing rendered. The status line says what was left out.

The file is format 1 at 960 ticks a quarter note:

- **The first track** holds the tempo map with its time signatures, the song's
  key if its scale is Major or Minor (a key signature can't say the others),
  and the markers (not for a clip). A tempo ramp is written as its steps, a tempo each.
- **Every MIDI track** with something in the range gets a track of its own,
  named as it is: its clips' notes, their [controller lanes](#controller-lanes) as
  they play (each lane's value at its clip's start, then each change), and their
  SysEx. A note is written when it starts in the range and ends where its clip
  does, if not before.
- **The channel** is the track's MIDI Out's or External Instrument's, else its
  MIDI input's channel if one is set, else 1.
- **Automation** goes in only where a [learned](#midi-learn) CC drives the
  parameter: the lane becomes that CC on the learned channel, scaled back over
  the learned range. Other lanes are left out.
- **MPE.** A track whose notes have [expressions](#a-notes-expressions) is
  written as MPE's lower zone: its configuration first (15 note channels, a
  bend range of 48), the track's controllers on channel 1, and each note on a
  channel of 2 to 16 of its own with its curves as that channel's bend,
  pressure and CC 74. The channel setting above isn't used for it, and the
  status line says which tracks went out this way.
- **Left out:** muted clips, audio tracks, and other automation. Track mute and
  solo are ignored. MIDI effects such as the Arpeggiator aren't applied: the
  clip's own notes are written, and the status line names the tracks that have
  them.

`ctui-daw export SONG OUT.mid` does the same from the command line.

## The browser and the library

ctrl+B opens the browser, gives it the keys, or closes it. Its places are Home,
Music, your own from [config.json](config.md), Library, Presets, Factory, Impulses,
and Plugins when any are installed.

`↑` `↓` `PgUp` `PgDn` move, Enter or `→` open a folder, `←` or Backspace go up, and
Space previews. Esc goes back to the devices.

What Enter does depends on the file and what's selected:

- **An audio file** goes into the selected Granular or Convolver, in place of what it
  had (a click on the device's picture selects it and opens the browser); else on a
  selected audio track as a clip; else on the picked pad; else into the selected
  Sampler; else into a Sampler on a track of its own.
- **An SFZ** goes into the selected Sampler (not one on a drum rack's pad), else it
  makes a track.
- **A MIDI file** goes into the song at the cursor: one track's onto the selected
  MIDI track, more tracks as new ones, each with the Synth
  ([import.md](import.md#midi-files)). shift+Enter imports it as a project of its
  own instead, opened as a `.dawproject` is.
- **A preset** goes on the selected device of its type, else it's added.
- **A plugin** goes after the selected device, or an instrument on its own track.
- **A `.dawproject`, `.flp` or FL zip** is imported into a new folder under the
  projects folder and opened. With unsaved changes it asks once first.

A folder loaded with shift+Enter is read by its file names, as one instrument across
the keys or a kit on a Pad Rack.

**Search.** `/` lists what's under the folder (from the places: under all of them),
matching every word you type in a name or its folders. Enter leaves the box for the
results, `/` goes back to it, and Esc or `←` ends it.

### Impulses

The Impulses place is `~/Documents/ctui-daw/Impulses`. Its `Factory/` folder is
written at the first start, 17 generated responses, and `User/` is yours. Opening a
file there makes a Convolver after the selected device, or goes into it if it's a
Convolver itself.

### Taking things from other projects

The browser lists a ctui-daw project's folder as ◈. Enter shows its tracks, and `→`
a track's devices or a rack's chains.

- Enter on a **track** brings it whole to the end of this project, with chain, mixer,
  clips, automation and takes, and a group with its tracks. It's one undo step. Sends
  follow returns by name. A sidechain whose source stayed behind is dropped, and you're
  told so.
- Enter on a **device or rack** builds it after the one selected.

From the command line: `ctui-daw take FOLDER FROM TRACK...`.

### The Library

The Library place ranks what recurs across your projects folder: tracks' chains,
racks, devices, and runs of effects in a row. A shape found in two projects or more
is a candidate.

`r` scans. Enter brings a candidate in (a run: as a rack), `→` shows where it's used,
and `s` saves it as a preset with what varies on macros. From the command line:
`ctui-daw library scan|list|save`.

## Plugins

ctui-daw hosts VST3 plugins: on Linux, Linux ones natively and Windows ones under
wine; on Windows, Windows ones. For setup, see [plugins.md](plugins.md).

Each plugin instance runs in a helper process of its own, `ctui-daw-vst3`. A plugin
that crashes or hangs takes only itself down.

**Finding them.** ctui-daw looks in `~/.vst3`, `/usr/lib/vst3` and
`/usr/local/lib/vst3`, or `$VST3_PATH`. New plugins are scanned in the background,
and results are cached. `ctui-daw plugins` lists them, with any failures, and
`--rescan` scans again. The browser's Plugins place shows them by Instruments /
Effects / MIDI Effects and vendor ([MIDI effect plugins](plugins.md#midi-effect-plugins)).

**Using them.** Enter in the browser puts a plugin on, with its own default patch.
A plugin of 32 parameters or fewer shows all of them as knobs; a bigger one shows
none until configured. `c` with the keyboard off opens the list of all parameters.
There, typing searches, Enter puts one on the panel or takes it off, and `←` `→` move
its value.

**Its own window.** `e` with the keyboard off, or a click on ⧉, opens the plugin's
editor, as an X11 window, so on Wayland it needs XWayland. Moves in the editor reach
undo and automation like a knob's.

**Saving.** A plugin's state is saved with the project in `plugins/` and in presets.

**Trouble.** The panel's top edge shows a plugin's latency, or **✕ crashed** or
**✕ didn't load**. `shift+C` with the keyboard off, or a click there, restarts it
from the state it last gave. What changed only inside it since then is lost.

**Plugins that aren't here.** A project naming a plugin not installed keeps it as a
placeholder, "(vst3, missing)", with its state, saved back as it was. An effect
passes audio through, and an instrument is silent. Once the VST3 is installed it plays.
CLAP, VST2 and AU stay placeholders.

## When things go wrong

**The log** is at `$XDG_STATE_HOME/ctui-daw/ctui.log` (by default
`~/.local/state/ctui-daw/ctui.log`). It starts over once it's past 16 MB.

**It's playing at the wrong speed or pitch.** ctui-daw asks PipeWire for the
project's rate. If your graph is held at another one, the engine runs at that rate.

**There's no sound after restarting PipeWire.** ctui-daw doesn't reconnect; restart
it.

**"The audio has stopped: the driver isn't running the DAW".** The audio driver
stopped asking ctui-daw for audio (its state and last cycle are in the message),
so changes wait until it runs again. With PipeWire, check that the graph is running
and ctui-daw's node is linked to an output, or restart ctui-daw. "The engine is
busy" alone, with the driver running, passes by itself: try again.

**A message mentions rtkit and dropouts.** The system refused some of the realtime
threads ctui-daw asked for, so expect dropouts on big projects.

**Big projects drop out.** Live, a project can use more threads, and `"threads"` and
`"ahead"` in [config.json](config.md) control that. `--quantum N` on the command
line sets the block size, 256 frames by default, from 16 to 8192.

**A project won't open.** The message says why: for example a project from a newer
ctui-daw, or a device this build doesn't know. The file isn't changed.
