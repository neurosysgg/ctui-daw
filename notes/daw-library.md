# ctui-daw's library: what's in the other projects, brought in (study)

(Moved from the repo ctui-daw grew in; session numbers are
HISTORY.md's.)

Session 97. Asked for: a "native browser"
-- tracks, racks, presets and samples brought from the other ctui-daw
projects into the one open; track (and rack) presets saved and listed;
a scan of the library that finds what's worth keeping as a preset by
how often it recurs, with racks hashed as trees so the parts that
change from song to song (a disperser keyed to the song) come out as
parameters instead of splitting a rack into a variant per song.

## What exists

- Device and rack presets (d2g, preset.h): one device's JSON, a rack
  with its chains, zones, mixers and macros; saved under
  `~/.local/share/ctui-daw/presets/<type>/`, listed by the browser as
  `.json` files, built into a chain by `daw_preset_build`. A project's
  devices are the same JSON plus an `"id"`, sidechain `"inputs"` and a
  voice's `"sample"` (devjson.c, hooks for the project's paths).
- The project reader (project.c) maps the file's ids to new objects
  (tracks, devices), so reading some of a project's tracks into another
  project is the same reader with a selection: the ids are new anyway.
- The browser (ui/browser.c): places, folders, files by kind; a native
  project's folder shows as a plain folder (its `samples/` and
  `project.json` inside, the JSON taken for a preset). `.dawproject` /
  `.flp` open as new projects.
- No track preset; no way into another project short of opening it.

## Measured (the test library)

A Python prototype over the 35 projects (25.6 MB of project.json):
every device and every chain of more than one device hashed twice --
**exact** (its type, its parameters, its keymap, its children's exact
hashes: a Merkle tree, names left out) and **shape** (its type and its
children's shapes, no values). 0.8 s in Python, the scan is cheap.

- 8 259 nodes, 2 754 distinct exactly; 979 exact subtrees occur in
  two projects or more. The top of the list is the projects' shared template:
  Insert 32's Wet EQ (30 projects), a wet bass layer's Multipass bands
  (28-29), a percussion bus's phaser rack (29), the pre-master's Ozone
  chain (25), a 14-device pre-master rack exactly in 17.
- 53 rack shapes occur in two projects or more. Inside a shape the
  values mostly agree: the wet bass layer's 11-device rack, 46 uses in
  29 projects, 119 parameters, 31 vary; the 64-device Snap Heap, 19
  projects, 1 056 parameters, 33 vary.
- **Varying values move together.** In the Snap Heap's shape the same
  `daw.dynamics` parameter 8 varies in five devices at once with the
  same value (17.9 / 100 / 69.4 ...): one knob, copied. Grouping
  varying parameters by how they co-vary collapses 33 to a handful.
- **The motivating case, measured.** A main bass track's two
  dispersers (param 2, frequency) per song: project I C#7-34c / C#6-28c,
  projects H and M D#7-12c / D#6-46c, project K F#7-28c / F#6-42c,
  project N B6+4c / B5-30c, project L F7+11c -- the song's key within
  ±45 cents (set by ear), the pair an octave apart (ratio 1.99-2.04). One
  parameter, "Key", two devices following it an octave apart.
- Whole track chains repeat less (90 in two projects or more; the
  most: an empty "MIDI Out" in 9, "pre master" in 5, a rim-shot track in
  3-4): racks and devices are where the reuse is, tracks second.
- Names don't identify: FL's "Insert 32" is the same chain as a track
  named by hand in another project. A candidate is named by its most common
  non-generic name among its uses ("Insert N", "Track N" left out).

## Decided (session 97)

1. **A track preset is the sound; importing a track brings it all.**
   Saved: its chain and mixer (volume, pan, sends by the returns'
   names, colour), a group with its tracks. Imported from another
   project: the whole track -- clips, automation, takes, frozen audio,
   its samples (copied into this project on save, as any) -- and a
   group with its tracks (Ableton's saved track vs "import from set").
2. **Varying parameters become macros, pitch snapped.** Each group of
   parameters that move together is one macro on the rack (the two
   dispersers one "Key" macro, its two ranges keeping the octave); a
   value that reads as a pitch (a frequency, an "x semitones") is shown
   and set as a note; the preset's value is the most common one.
3. **A "Library" place in the browser**, the candidates ranked by the
   projects they're in (Tracks / Racks / Devices), each with its
   variants and where it's used; Enter imports, a key saves it as a
   preset. The scan on demand (a key, `ctui-daw library scan`), cached
   by each project's mtime.

## Design

- **Import** (project.c): `daw_project_import(p, src, which, n, ...)`
  -- the source's tracks by index read into p by the project's own
  reader: paths from the source's folder, new ids, a group's parent
  mapped to its new index (a selected group brings its tracks), sends
  mapped by return name (a return of p by the same name, else the
  imported return if it came too, else dropped with a line in warn),
  mixer-send automation the same way, sidechains and `notes_from` kept
  when their source came too (a line in warn when not), learned
  controllers not brought. Clip positions are ticks: they land on the
  same bars whatever the tempo. One undo step. A device or rack from a
  project: its JSON from the source's track chain, built by the same
  reader into the focused chain (no inputs).
- **Browser into a project**: a native project's folder lists as one
  (a ◆-marked entry) instead of a plain folder; Enter goes in -- its
  tracks (indented under their groups, Master last), `→`/Enter on a
  track lists its devices (a rack's chains below it); Enter on a track
  imports it (`i` too), on a device builds it into the focused chain
  like a preset. Paths as `project:DIR#t3/d0/c1/d2`.
- **Track presets**: `{"ctui-daw": "track", "version": 1, "tracks":
  [...]}` -- the project's track objects, clips/automation/takes left
  out, sends as `{"return name": gain}`; saved under
  `presets/tracks/NAME.json`, built by `daw_project_import`'s reader.
- **The scan** (import/library.c): per project its project.json's
  tracks, every device and multi-device chain hashed (exact, shape;
  64-bit FNV-1a over a canonical byte form: type, parameter ids and
  float bits sorted by id, keymap source, children's hashes -- names,
  ids, inputs left out), counted per project; the cache
  `$XDG_CACHE_HOME/ctui-daw/library.json` by project path + mtime + size.
- **Candidates**: shape groups used in two projects or more, ranked by
  projects x log2(1 + devices); inside a group its exact variants. Of a
  group with values that vary: per parameter the values per use; the
  varying ones clustered by co-variation (equal across uses, or a fixed
  ratio for log-scaled ones -- a frequency's octave); each cluster a
  macro (rack with < 8 macros free: the rest left at the common value,
  said so). Pitch reading: a parameter whose unit is Hz, snapped to the
  nearest note when every use lies within 50 cents of one.

## Steps

All built and merged in session 97 (below).

- **l1** -- import from a project: `daw_project_import` and the device
  import, the browser into a native project, the screen's Enter,
  `ctui-daw take FOLDER FROM TRACK...`.
- **l2** -- track presets: save (the track menu), the format, load as
  new tracks.
- **l3** -- the scan: library.c's hashes, the cache,
  `ctui-daw library scan|list`; the candidates ranked.
- **l4** -- the varying parameters: co-variation clusters, macros,
  pitch snapping; a candidate saved as a preset with them.
- **l5** -- the Library place: candidates, variants, uses, import,
  save.

## l1 built (session 97)

On a branch at first (another session was changing the main checkout);
merged into ctui-daw's main the next day, after that work was committed.

- `daw_project_import` (project.c): the project reader with a selection
  -- the file's tracks by index, a group's tracks with it, each one's
  new index for its tracks' parents, the source's returns mapped to
  this project's by name (a return brought along takes its sends;
  mixer-send automation follows), sidechains kept when their source came
  too. Frozen tracks stay frozen only when the source has the same rate
  and its tempo map puts every tick on the same frame; else they play
  their devices (said so). Fails whole: what was read is taken out
  again. `daw_project_import_device`: a device or rack by its path in a
  track's chain, built by the same reader (paths from the source's
  folder), its sidechains dropped. project.c's files moved to
  project_files.c on the way (it'd have passed 1 000 lines).
- `daw_project_outline` (project_outline.c): a project's tracks /
  devices / chains read from its JSON for the browser, nothing built.
- The browser: a ctui-daw project's folder is ◈ (sorted with folders);
  inside it, `DIR/project.json:AT` paths -- its tracks (≡, a group's
  indented, Master last), → into a track's devices (◆, a rack ▤), a
  rack's chains (▸); ← back onto where it came from. Enter on a track
  imports it (one undo step: each new track recorded, lowest first),
  on a device builds it after the one in focus (else at the end of the
  selected track, else on a new track). The help line and `?` say so.
- `ctui-daw take FOLDER FROM TRACK...` (by name or index).
- Tests: project_test's test_import (a group, sends by name, a return
  brought, sidechains, automation, a bad index, devices at depth 1 and
  3), ui_test's test_browser_project, the screens case `library`.
- Measured on the test library (scratch copies): project K's main bass
  group (5 tracks, Serum / Trash / Phasis placeholders, a consolidated audio
  track) in 0.08 s; project L's in 0.15 s -- its send into the wet bass
  layer (a return there) dropped, said so; with that return brought too, the
  send lands on it. The result loads, its plan builds.
- Open: a big audio clip's sample is loaded (and converted) on the UI
  thread at import, as a project's open does; the header shows where in
  the project as indexes ("Song ▸ 3/0"), not names.

## l2-l5 built (session 97, 2026-10-30)

Where the build departed from the design, and why:

- **Runs, a kind the design didn't have.** Whole chains hide the motivating
  example: the main bass tracks' chains all differ further on (an extra
  rack, a Duck), so its best whole-chain shape is in 3 projects and the
  dispersers never get enough variants to read as a key. Every run of
  2-8 effects in a row is hashed too (a run's shape is a whole chain's of
  the same devices). 546 run candidates on the library: long, ranked,
  overlapping; a run is folded away only into one a device longer in as
  many projects. Multiband / disperser / disperser / multiband / EQ: 11
  projects, 9 variants.
- **Octaves folded.** The study said "an octave apart"; in projects O, L
  and B the pair is two octaves apart (ratio 4). So pitches are
  compared on the circle of an octave, within 0.06 of one (72 cents),
  each target's distance the one most uses have.
- **"Within 50 cents of a note" means nothing**: every frequency is. Any
  log-scaled Hz parameter counts as a pitch and is snapped; several
  moving together are "Key", one alone "Pitch" (an EQ band's frequency,
  say).
- **Macro order.** A few variants differ in dozens of single values:
  in order of discovery the key got pushed past the eight macros. Keys
  first, then by targets, then by how many uses differ; with five uses
  or more, a value differing in fewer than two is a tweak, left at the
  common value. Only what fits is wrapped into a rack.
- **Macros needed names and notes**: `macro_name`, `macro_notes` on
  DAW_DEVICE (`macro_names`, `macro_notes` in the JSON, only when set).
  At least an octave of notes, so any key can be reached.

Measured: 33 projects, 0.2 s, 0.02 s from the cache (1.7 MB), 729
candidates. Run 99 (the dispersers): Key on both, B6-B7 and B5-B6, the
pair's octave kept, set to the common D#. The Library place driven in
the screens case `libplace`: scan, uses, saved, brought in.

Open: presets aren't self-contained (samples and placeholders' states by
whole paths); the scan on the UI thread; a macro's name not editable;
candidates are by shape, one device more being another candidate.
