# File formats

## Version policy

`"version": 1` is the format promised for the 0.x series. Later 0.x releases
read every version 1 file.

A file from a newer format is refused and left untouched: nothing is loaded, so
nothing can overwrite it. A device id this version doesn't know is refused the
same way, except a plugin device, which is kept as a placeholder (below). A
parameter id a device doesn't know is skipped, and a parameter the file doesn't
name keeps its default.

## The project folder

```
NAME/
  project.json       the project
  project.json.bak   the file as it was before the last save
  samples/           a copy of each single audio file it plays
    recorded/        takes
    frozen/          frozen tracks
    bounced/         bounces
    cropped/         cropped clips' files
  plugins/           plugin states
  import.txt         what didn't come across, after an import
```

A save collects each single file into `samples/`: a clip's sample, a sampler's
one file or drum pad, a Convolver's response, a Granular's source. Takes, freezes,
bounces and crops go straight into `recorded/`, `frozen/`, `bounced/` and
`cropped/` once the project has a folder; one made before its first save, or
brought along by a save into another folder, is collected into `samples/` itself
like any other file. A name clash with other bytes gets `-2`, `-3`, ... Instruments made of many files, an SFZ or
a folder of samples, stay where they are and are named by path, relative when
inside the folder. A file that's gone stays named, and the project loads with a
warning. A folder moved whole keeps working.

`project.json` is at most 64 MiB. Saving writes a temporary file and renames it
over the old one, so a crash leaves the old one. The same project writes the same
text. Device and track ids in the file are their places, so they don't change
between saves.

## project.json

Time is in ticks, 960 to a quarter note. Keys marked "if set" are written only
then.

| Key | Type | Meaning |
| --- | --- | --- |
| `ctui-daw` | string | `"project"` |
| `version` | number | 1 |
| `rate` | number | sample rate, 8000 to 768000 |
| `length` | number | ticks |
| `tempo` | array | tempo points, below |
| `markers` | array | `{"tick", "name"}`, if set |
| `info` | object | the song's info, each field a string if set: `title`, `artist`, `album`, `genre`, `year`, `track`, `comment`, `copyright`, `url` |
| `key` | object | `{"root", "scale", "lock"}`, if set |
| `grids` | object | `{"arrange": GRID, "roll": GRID}`, each `{"fixed", "width", "triplet", "snap"}`, if set |
| `lane_zoom`, `wave_log`, `tempo_lane` | true | if set |
| `wave_zoom` | number | if over 1 |
| `loop` | object | `{"start", "end", "on"}`, if set |
| `reduced_latency_monitoring` | true | if set |
| `freeze_tail_ms` | number | if set |
| `midi_clock` | array | the MIDI ports the clock goes to, by alias, if set |
| `tracks` | array | tracks in arranger order |
| `master` | object | the master's chain |
| `learn` | array | learned controllers |

A **tempo point**: `{"tick", "num", "den", "beats"}`, with `"unit"` when the
meter's denominator isn't 4 and `"ramp": true` when it ramps to the next point.
`num` and `den` are strings holding exact integers: frames a tick, `num / den`.

A **track**:

| Key | Meaning |
| --- | --- |
| `id` | its place + 1 |
| `name` | |
| `kind` | `"midi"`, `"audio"`, `"group"`, `"return"` |
| `parent` | its group's index, -1 none |
| `folded`, `color` (`"#rrggbb"`), `lane_rows` (its height in the Arrangement, in rows at the default zoom), `arm` | if set |
| `into` | a return inside a group: the group's `id` |
| `input` | audio tracks: `null` or `{"source", "channel", "channels"}` |
| `monitor` | audio tracks: `"auto"`, `"in"`, `"off"`; MIDI tracks: the same, if not `"auto"` |
| `midi_in` | MIDI tracks, if not every port's every channel: `{"port", "channel"}`, `port` a MIDI port's alias, `"@keys"` the computer keyboard alone, `"@none"` no input, or `null` every port; `channel` 0 for all, else 1 to 16; if an MPE zone, `mpe` (`"lower"`: master channel 1, notes on 2-16; `"upper"`: master 16, notes on 15-1) and, if not MPE's 48, `mpe_bend` (the notes' bend range, semitones, up to 96) |
| `frozen` | `{"sample", "frames"}`, if frozen |
| `chain` | its chain |
| `clips` | clips |
| `takes_shown`, `takes` | take lanes, `{"name", "clips"}` each, if any |
| `automation` | lanes, if any |

A **clip**: `start`, `length`, and if set `muted`, `name`, `color`.

- A MIDI clip has `notes`: `[start, length, pitch, velocity]` each, and if any
  `ctls`, its controller lanes' points: `[kind, number, tick, value]` each, then
  the segment's `curve` and shape as automation's if set. `kind` is `cc`,
  `cc14`, `rpn`, `nrpn`, `bend`, `pressure` or `program`, `number` the CC's or
  the parameter's (an RPN's or NRPN's, 0-16383; 0 for the rest),
  `value` 0..1 (a bend's rest 0.5, a program n / 127). If any, `expr`: its notes'
  expressions (MPE), `[note, dimension, tick, value]` each, then the segment's
  `curve` and shape as automation's if set. `note` is the note's index in
  `notes`, `dimension` `pitch` (semitones from the note's, -48..48), `pressure`
  or `timbre` (0..1), `tick` from the note's start. If any, `sysex`: its SysEx
  messages, `[tick, bytes]` each, the bytes a hex string from `F0` to `F7`
  (`"F041104212F7"`); one that isn't a whole message is skipped.
- An audio clip has `sample`, `offset` (frames), `gain` (dB), `fade_in`, `fade_out`
  (frames). If not linear, the fades' curves `curve_in`, `curve_out` (-0.95 .. 0.95;
  + fuller, - slower: halfway through a fade its gain is 1 / (1 + k),
  k = (1 - curve) / (1 + curve)). `tonal` (true) if its mode is Tonal; `transpose`
  (cents, -2400 .. 2400) if not 0, and `formants` (true) beside it if the formants
  are kept. If warped: `warp` and `bpm_milli` (thousandths of a BPM). If any:
  `markers`, `[tick, frame]` each. Its effects, if on: `reverse`, `invert`, `swap`,
  `mono`, `normalize`.

An **automation lane**:

- `{"mixer": "volume"|"pan"|"send"}`, with `"send": N` for a send, or
- `{"device": D, "param": ID}`: D is a device's file id, ID its parameter's. A
  placeholder's lane from an import has `"index"` in place of `"param"` (the
  plugin's parameter by its place, its ids not known yet). On a placeholder
  read from a project.json, its lanes, the macros and modulation onto it, its
  learned controllers and its `shown` knobs keep the plugin's ids as they came,
  written back unchanged until the plugin is found.

If set, `off` and `shown`. Then `points`: `[tick, value, curve, shape]`, value
0 to 1; curve (-1 to 1) the tension of the segment to the next point, written
if not 0 or a shape follows; shape written if not `"curve"`: `"exp"`,
`"s-curve"`, `"hold"`, `"stairs"`, `"smooth-stairs"`, `"pulse"`, `"wave"`
(an unknown one reads as `"curve"`). For stairs, pulses and waves the tension
sets the count: -1 one, 0 nine, 1 thirty-two.

A **learned controller**: `{"kind": "cc"|"cc14"|"note", "channel", "number",
"device", "param", "min", "max"}`.

A **chain**:

| Key | Meaning |
| --- | --- |
| `name` | |
| `volume`, `pan`, `mute`, `solo` | its mixer |
| `sends` | values up to the last that's on, if any |
| `pre` | a return's sends taken before the fader, if set |
| `keys`, `velocity`, `selector` | a rack chain's zones, `[lo, hi]` |
| `play` | the note a pad plays, -1 as it came |
| `choke` | a pad's choke group, 0 none |
| `devices` | its devices |

A **device**:

| Key | Meaning |
| --- | --- |
| `type` | its id ([devices.md](devices.md)), or `vst3.CID` for a plugin |
| `id` | project only: its file id. Devices are numbered as written |
| `bypass`, `folded`, `folded_groups`, `macro_names`, `macro_notes` | if set |
| `band` (a number, the low band 0: the band whose knobs a band display's panel shows) | if set |
| `rack_view` (`{"list": bool, "knobs": bool}`, a rack's chain list and knobs shown or hidden; absent: as the rack's contents say) | if set |
| `inputs` | project only: `[{"bus", "track", "tap": "post-fx"\|"post-mixer"}]`, its side inputs |
| `notes_from` | project only: a rack's modulators' notes from a track's id |
| `plugin` | `{"format", "name", "vendor", "id"}`, for a plugin or its placeholder; `"instrument"` too for a VST3, `"state"` too for a placeholder |
| `fresh` | a plugin that never played: its values are still its own to read |
| `state` | project: a state's file in `plugins/` |
| `state64` | preset or autosave: the state inline, base64 |
| `params` | `{"ID": value}`, plain values. Hidden parameters aren't saved, and neither are a rack's modulator parameters at their defaults |
| `shown` | a plugin's picked knobs, by id |
| `keymap` | a sampler: `{"source": "made"\|"sfz"\|"folder"\|"file"\|"pad"\|"kit", "path", "name"}` |
| `sample` | a Convolver's, Granular's or tracker voice's file |
| `port` | a MIDI Out or an External Instrument: the hardware MIDI port it sends to, by the port's alias (`"TD-3:TD-3 MIDI 1"`) |
| `audio_from` | an External Instrument: the input its synth's audio comes back on, `{"source", "channel", "channels"}` as a track's `input` |
| `split`, `dry` | an FX Rack: `"bands"`, `"mid_side"`, `"left_right"`, `"bands_12"`, `"bands_linear"`; `"dry": "bands"` |
| `chains`, `returns` | a rack's chains, and a Pad Rack's returns |
| `macros` | `[{"macro", "device": PATH, "param", "min", "max"}]` |
| `modulation` | `[{"mod", "device": PATH, "param", "depth"}]` |

PATH goes from the rack: chain, device, chain, device, ... `[]` is the rack's own
parameter.

## Presets

`$XDG_DATA_HOME/ctui-daw/presets/TYPE/NAME.json`. Sidechain routes aren't kept.
A sampler's SFZ, folder or file is loaded again by its path. Loading a preset
whose device type is unknown fails.

```json
{"ctui-daw": "preset", "version": 1, "device": {"type": "daw.synth", "params": {"9": 1200}}}
```

The device is as above, without the project's keys. Factory presets are the same
format, in `presets/` (installed in `share/ctui-daw/presets/`).

## Track presets

`presets/tracks/NAME.json`: the sound of tracks, with a group's tracks. There are
no clips, takes, automation or freeze. Paths are written whole and states inline.
Sends are `"sends": {"RETURN NAME": value}`, matched by the return's name on load.

```json
{"ctui-daw": "track", "version": 1, "tracks": []}
```

## Packages

`ctui-daw pack` writes `NAME.tar.gz` holding `NAME/` and everything under it,
except dot files and `.tmp`, `.bak` and `ctui.log` files. Any tar and gzip can read
it. It's ustar, with a pax header for a path past 255 bytes, and gzip in members
of at most 512 KiB of tar, each member's deflated length in its header's extra
field (`CD`, 4 bytes).

ctui-daw reads back its own packages and plain one-member `.tar.gz` files up to
1 GiB of gzip: regular files and folders, nothing outside the target folder.
Absolute paths and `..` are refused. Links and devices in a package aren't created;
`ctui-daw unpack` says how many were left out. The target must be empty or not exist.

Packing, a link to a file goes in as the file, and a link to a folder is refused.

## SysEx files

A `.syx` holds SysEx messages one after another, each `F0`, its data bytes and
`F7`, as librarians save a synth's dump. Reading one, bytes outside a message
are skipped and a message cut short or longer than 64 KiB is left out; both are
counted. The librarian's box and `ctui-daw sysex` write them the same way, the
messages as they came. A file is at most 64 MiB.

## project.json.bak

Each save first copies the existing `project.json` to `project.json.bak`, so one
step back is always there. It's the same format; to go back, copy it over
`project.json`. It isn't packed. The plugin state files it names stay in `plugins/`
until a later save no longer needs them.

## The autosave folder

Unsaved changes are written every `autosave` seconds to
`$XDG_STATE_HOME/ctui-daw/autosave/`, else `~/.local/state/ctui-daw/autosave/`:
one file a project, so `project.json` stays what you saved.

| File | Meaning |
| --- | --- |
| `HASH.json` | a project's, by the hash of its folder's real path |
| `untitled.json` | a project with no folder yet |
| `NAME.old.json` | moved aside when found at open, offered until answered |
| `NAME.kept.json` | the last one answered, for taking back by hand |

An autosave is a project's text, but nothing is collected: samples are named where
they are, plugin states are inline (`state64`). It may be up to 1 GiB. A save or a
quit removes it, so one left over means a session that ended early: opening that
project offers it if it's newer than `project.json`. Restored, the project counts
as unsaved until `ctrl+S`.

A plugin's state in an autosave is the one it last gave, at a save or a preset.
What changed only inside its editor since isn't in it.
