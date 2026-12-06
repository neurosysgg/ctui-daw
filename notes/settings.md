# Settings and the start screen (v0.2.x, decided 2026-12-06)

Two UI/UX asks from the user: a settings menu for everything configurable
(plus sensible additions: themes, the palette, keybinds), and a start
screen with recent projects and room for templates (templates a later
step).

## What there is

- config.json (`$XDG_CONFIG_HOME/ctui-daw/config.json`, docs/config.md) is
  read, never written: `projects`, `threads`, `ahead`, `autosave`,
  `record_offset_ms`, `sysex_gap_ms`, `browser.places`, `look`,
  `desktop_scaling`. `look` and `browser.places` fall back to ctui-wm's
  file. Each `daw_screen_config_number()` call opens and parses the file
  again (screen.c); sysex_view.c and roll_sysex.c read theirs on use.
- `--driver` and `--quantum` are the command line's only (cli_screen.c).
- The look is ctui's (`win95`, `nt-dark`, `flat`, or an object over one:
  colours by role, bevel, ...; lookconf.h). The DAW's own colours aren't in
  it: ~170 RGB literals over ~30 files in src/ui/ and src/ui/screen/ (the
  track palette in arranger.c, the meters' zones, the spectrum, the
  monitors' pictures, the waveforms, ...).
- Keys: hardcoded `switch`es across ~25 files (~250 cases). help.c's table
  is hand-kept beside them; docs/keys.md is generated from it.
- The Projects view (projects.c / projects_view.c) opens at start when no
  song is named and the projects folder has any; it lists only that folder.
- The pinned ctui has `json/jsonedit.h`: a member set or removed in the
  text of a hand-written JSON file, its comments and layout kept, each
  result parsed again and checked. That's what makes writing the user's
  config.json safe.

## The calls (user, 2026-12-06)

- Keybinds: **global commands** rebindable -- an action table (transport,
  file, views, track and clip edits: the menus' and the top-level keys);
  keys inside a view (the roll's, a dialog's) stay fixed for now. help.c's
  rows for those come from the table, so keys.md follows a rebinding's
  defaults.
- Themes: **the look plus the DAW's palette**. A theme file holds a ctui
  look and the DAW's own colours; built-ins ship, the user's are in
  `$XDG_DATA_HOME/ctui-daw/themes/`; switched live from the settings.
- The start screen **replaces** the Projects view at start: recent projects
  (from anywhere), New / Open, a Templates column (empty until st5), a way
  into the full Projects view. File > Start screen opens it again.
- This session: the study and st1.

## Design

### The config, one owner (st1)

`src/io/config.c` (json/json.h and jsonedit.h only, so the suites test it):
the file read once into a `DAW_CONFIG` of typed fields with their defaults
(the table docs/config.md has), and written one key at a time through
`ctui_json_edit_set`, then a temporary file renamed over the old one. A file
that doesn't parse is never written over: the settings say so and change
the session only. ctui-wm's fallback stays read-only (a key the user sets
in the settings is written to ctui-daw's file, which then wins).

Everything that read the file reads `DAW_CONFIG` instead (the screen holds
one; the command line's commands load their own).

### The settings screen (st1)

A full-screen view like Projects: sections down the left (General, Audio,
Look, Paths; Keys in st3), the section's rows on the right, each with its
value, its range or choices, and when it takes effect ("now" or "next
start"). Keys: ↑ ↓ a row, ← → a step (shift: ten), Enter edits a text or
number by typing, Space toggles, Del back to the default (the key removed
from the file), Esc closes. The mouse: a click picks, the wheel steps.

The logic is headless (`src/ui/settings.c`: the rows from a table, the
cursor, a value stepped, clamped and formatted, typing parsed); the screen's
side (`src/ui/screen/settings_view.c`) draws it and applies a change: the
config written, then the session told.

Applied now: autosave's interval, the record offset, the SysEx gap, the
projects folder, desktop scaling, the look. At the next start: threads,
ahead, the driver and quantum (the command line's flags still win over
them).

Additions in st1: `driver` and `quantum` as config keys (defaults for
`ctui-daw [song]`; the flags override). Others wait for a need (a new
project's tempo, the metronome's level, ...).

Opened from File > Settings... (ctrl+, as most programs) and from the start
screen.

### Themes (st2, built: HISTORY.md "Session 157")

What the survey found: 66 distinct colours over 30 files, 14 of the device
pictures' colour sets (src/ui/*.c's DAW_UI_*_COLORS, every field an RGB
triple) and ~25 literals in the screen's files. 17 of them make up most
uses (the pictures' background, grid, mid line, focus, the blue, the
amber, the meters' zones...); the rest are one place's tints.

The call (2026-12-06, mine): a role per shared colour (palette.h, 19 roles
and the 8 track colours) and **no annotation for the tints**: each follows
the role nearest it in the default palette, moved by as much as that role
moved (clamped). The default palette is then the identity (the bits as
before, without a field-by-field map), and a theme that moves `bg` brings
the pictures' darker shades along. A colour set's fields are all triples, so
daw_ui_palette_set() remaps every set's bytes from its defaults (kept the
first time); a screen literal goes through daw_ui_pal() or a role read. A
light theme is possible but untried: the tints only shift, they don't
invert.

A theme (src/ui/theme.c) is `{"look": ..., "palette": {role: "#rrggbb",
"tracks": [...]}}`; built-ins `default` (no look: config.json's, ctui-wm's,
nt-dark as before; the default palette), `classic`, `flat`, `dusk`, `ember`;
the user's in `$XDG_DATA_HOME/ctui-daw/themes/*.json`, one named as a
built-in in its place. The look's order: config.json's `look`, the theme's,
ctui-wm's, nt-dark. A theme change: the palette set, the look found again,
the styles and the pictures (look_serial) made again.

### Keybinds (st3, built: HISTORY.md "Session 157")

An action table (`src/ui/actions.c`: id, name, the default keys, help
section and text) for the global commands; the top-level key handler maps
key -> action -> the code that runs now; the menu bar shows each action's
binding. config.json's `keys`: `{"action": ["ctrl+s", ...]}`. The Keys
section lists actions with their keys; Enter waits for a key; a key already
bound says which action has it and swaps on a second Enter. help.c's rows
for these come from the table (defaults), so keys.md stays generated.

As built (calls of mine, 2026-12-06): 55 commands, the menus' and the
top-level keys' (26 anywhere, 29 the Arrangement's); a view's own keys
(the roll's, the devices' letters, a dialog's, the arrows, Enter, Del) stay.
The old dispatch order is kept: each check sits where its key was, the
command looked up on the key as it came and else as chord() makes it. A
command on a plain character waits for the views and the notes (so a user's
letter never takes the roll's or the keyboard's); while the keyboard plays,
only play, the tempo, the keyboard, the track keys and the help take a
plain character that isn't a note. help.c's rows carry their command and
show its keys once rebound; keys.md gets the commands' table from
actions.c. Undocumented shift variants were dropped (ctrl+shift+D did
ctrl+D's).

### The start screen (st4, built: HISTORY.md "Session 158")

Recent projects: `$XDG_STATE_HOME/ctui-daw/recent.json`, the last 20
opened or saved (a folder, a package or an imported file; its name, path,
when), the missing ones shown dimmed and droppable. The screen: a column of
recent, a column of actions (New, Open..., Projects..., Settings...), a
Templates column ("none yet" until st5). Shown at start when no song is
named (where Projects showed), and from File > Start screen.

As built: a project's folder each (an import or a package opened is the
folder it went into), noted on every open (open_project) and save, and at
the start for a song named; each note reads the file again first, so two
sessions both keep theirs. Shown at the start when there's a recent one or
a project in the projects folder (a first start with neither opens the
starter as before: the screens cases without a song stay as they were).
Gone ones are "(gone)", Del forgets one. Its Open is the Projects view (the
start screen left for it); Settings opens over it. File gained New (the
starter, asked once over unsaved changes) and Start screen.... Not built:
the start screen as a command of its own (a key): a menu item only.

### Templates (st5, built: HISTORY.md "Session 158")

A project saved as a template into `$XDG_DATA_HOME/ctui-daw/templates/`
(File > Save as template...), listed on the start screen; New from one
copies it into a new untitled project.

As built: a template is a project's folder, named by the folder (the name
typed, the project's offered; one taken asked over once). New from one
loads the folder as an open does and opens it untitled ("new project", no
folder): nothing is copied until the first save, which copies the samples
from the template's folder as Save as does. The start screen's actions
column lists them under Templates (as many as fit). Not built: deleting or
renaming one from the screen (the folder's the user's).

## Steps

- st1: the config (read once, written in place) and the settings screen
  for what's configurable today, plus `driver` / `quantum`
- st2: the palette collected, themes
- st3: keybinds for the global commands
- st4: the start screen and recent projects
- st5: templates
