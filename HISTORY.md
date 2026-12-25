# ctui-daw -- history

The session log, newest first. The study behind it: `notes/daw.md`.

## Session 166: the code made easier to read (2026-12-25)

Layout and names only, the program unchanged; ctui's and ctui-wm's rules
(CLAUDE.md "Names"), `NAMES.md` new.

- Braces always, `else` on its own line, a declaration and a statement a
  line, a blank line between steps; `.clang-format` holds what of it it can.
- Locals and parameters say what they are (~18,000); a formula's letters,
  the formats' and libraries' words, struct fields and functions stay. The
  comments that quoted an old name follow. utrk/ (but fx_names.c) and
  decode/ as they were.
- Checked by comparing objects before and after (`__LINE__` pinned, no debug
  info): v3, SSE2, DAW_PROFILE and Windows'. The same, but for the order of
  a few files' statics (gcc's goes by their names) and
  tests/project_test.c, whose CHECK prints its expression.
- lint-baseline.txt: 22 lines quoted a variable that has a new name.
- The files are longer (braces, blank lines): 32 past 1000 lines in src/,
  PLAN.md's list of splits brought up to date.

## Session 165: w5, the package for Windows (2026-12-24)

What's built: notes/roadmap.md "w5 built". `make WIN=1 dist-win` makes the
zip; docs/windows.md is its README.txt.

- A probe that found "no window" where the message box should be was the
  probe's: a shell's closed descriptors aren't what Explorer gives a program.
  Started detached, without handles, the box is there.
- windows.md's folders, menus and versions checked against the code: the
  manifest's UTF-8 code page asks for Windows 10 1903 (not 1803, the
  high-resolution timer's).
- winbits.py's kit takes the normal ctui-daw.exe now, its own late Vulkan
  gone.

Checks: 65 suites under ASan, TSan, SSE2, clang and plain (8977
assertions), 65 under wine (8965), test-x under WIN=1 (81), test-wine (63).
Lint: the 4 cppcheck findings known since session 160, none new. The real
Windows not tried yet.

## Session 164: w4, plugins on Windows: the helper, the scan, the editors (2026-12-24)

What's built and measured: notes/roadmap.md "w4 built".

- vst3host.c was half requests, half POSIX. What joins the DAW to a helper
  is behind vst3link.h now (vst3link_posix.c, the code as it was, and
  vst3link_win.c), the scan's helper run too; vst3host_none.c is gone. The
  helper is one ctui-daw-vst3.exe for both, a Windows DAW's and the wine
  bridge's: its FDS says which ("h:..." handles, "PID:..." descriptors).
- The helper's requests were posted to its main thread; a message loop that
  isn't ours (a plugin's dialog, a menu, a window's title held) drops a
  thread's messages. Harmless without editors, a lost request and replies out
  of step with them: posted to a message-only window now, one that comes while
  another's being answered waits. bridge_test has the plugin run a loop of
  its own; it fails with the old way (2 assertions).
- daw_os_set_mtime() failed on Windows for a program or DLL in use
  (_wutime64 asks to write the file): the attributes' right alone now.
  vst3_test beside bridge_test failed 5 runs of 6 for it, then 0 of 6.
- wine hands a title's drag to the X window manager, so SC_MOVE runs no
  modal loop there: the first form of that test passed nothing through one.

Checks: 65 suites under ASan, TSan, SSE2, clang and plain (8977
assertions), 65 under wine (8965; the plugin helper's three among them now),
test-x on both (85, 81), test-wine (63). Lint: the 4 cppcheck findings known
since session 160, none new. The real Windows not tried yet.

## Session 163: w3, Windows' audio and MIDI: WASAPI, WinMM, play and latency (2026-12-22)

What's built and measured: notes/roadmap.md "w3 built". ASIO skipped for
v0.3 (the user's call: its licence), to be reconsidered.

Found on the way:

- Every plain open() on Windows wrote and read in text mode: mingw's
  binmode.o, linked for this since w1, is empty for the UCRT.
  config_test's .bak had CR LF, and zip.c reads through one. os_win.c sets
  the mode before main now.
- `make WIN=1` alone built the resource file only: its rule came before
  `all`. .DEFAULT_GOAL says it.
- wine's WinMM answers 0 ports to a thread asking while another's first call
  loads it (6 of 6 runs of a probe; none once warmed): the suite's MIDI was
  skipped in half its runs. daw_win_midi_new() asks once before its thread
  starts, and the suite fails when the kernel has a Midi Through it doesn't
  list.
- tools/win-screen.sh passes --driver null: Windows' default driver is
  WASAPI now, and wine's sound is the desktop's.

Checks: the suites under ASan, TSan, SSE2, clang and plain (65 each), the
Windows ones under wine (62), `make WIN=1 test-wasapi` (34 assertions);
screens.py the same bar bandslp's load figure. Lint: the 4 cppcheck findings
known since session 160, none new. The real Windows not tried yet.

## Session 162: the bits on the real Windows; the gains' own arithmetic (2026-12-22)

tools/winbits.py's kit run on the user's VM (notes/roadmap.md "The bits on
the real UCRT" has the figures).

- The first run said 0 of 7 and had measured nothing: ctui-daw.exe links
  vulkan-1.dll, the VM has none, so it never started, and run.ps1 called a
  missing file a difference. Now: the kit's exe loads Vulkan at its first
  call (dlltool's delay import library, the kit's link only), run.ps1 stops
  when the program doesn't start and counts failures apart, a silent
  reference is refused (gigi_style_135 was one: all its sound is plugins'),
  genproj's three songs are in it (our synths, which the user's projects
  have none of), `renders` measures the WAVs brought back, four renders at
  a time.
- The second: 24 of 25 libm functions differ, 7 of 9 renders the same bits,
  genproj's dnb and dubstep apart by 7e-7 at most (-142 dB).
- Each function nudged by an ulp on Linux at its measured rate: only powf
  and cosf reach the audio. The mixer lanes' dB, the External Instrument's
  gain and the pans are c-µdsp's own arithmetic now (udsp_db_gain,
  udsp_pan_gains); nudged again, nothing moves.
- A deliberate change of bits on Linux: granular_test's golden regenerated
  (its pan spray; 2.28 % of samples, 1.2e-7 at most, -150.6 dB). The kit's
  songs: 3 of 9 the same, the rest within 2.5e-6 (-123 dB or less).
- The suites of several builds run side by side need a TEST_OUT each: they
  share build/test-out/ and overwrite one another's results.
- Lint's 4 "new" cppcheck findings are session 160's, not touched.

## Session 161: a device selected; the handle; a response changed in place (2026-12-22)

From the user: changing a Convolver's impulse response made a second
Convolver, and devices should be easy to rearrange.

- The cause: a load goes onto the focused device, and only a knob could be
  focused. A click on the Convolver's picture opened the browser without
  focusing anything, so the response went to "none focused": a new one
  after whatever knob was. The Granular's picture had it too.
- A device can be selected with none of its knobs focused (`dev_sel`,
  cleared when a knob's focused or the device leaves the layout): a click
  on its title, picture, a group's name or its panel, a fold.
  `daw_screen_selected()` is what acts on a whole device (loads, a, b, x,
  g, w, k, alt+<- ->); `daw_screen_focused()` stays the knob's, since the
  macros, MIDI learn and ranges index `slot[s->focus]` right after it. A
  folded device and a rack with its knobs hidden could not be moved by the
  keys before: they have no knob.
- A selected Sampler takes the next sample or SFZ (one on a drum rack's pad
  still by its pad). One just made by a load isn't selected, so loading
  several in a row makes a track each, as before.
- Moving was there (alt+<- ->, the title dragged) but nothing showed it: a
  handle now (`⠿`, lit while selected; a folded one's and a rack's strip's
  at their foot), a line where it would land (`daw_ui_drop`, clamped to its
  own kind), scrolling at the ends and by the wheel, Esc, Move left / right
  in its menu. A drag no longer counts as the first click of a double one
  (grabbing it again at once folded it).
- The title gave the handle a column: the switch's hit is the corner and
  the switch, the name starts one further on.
- tools/screens.py: irswap (two Convolvers on the build before, one now),
  fxmove, sampswap; the other cases the same bar the handle.

## Session 160: undo is ctui's (2026-12-16)

From ctui-ide, which wants the same undo for its text buffer.

- ctui (src/undo/, new): d3a's engine made generic, `CTUI_UNDO`. Commands
  of steps, merge keys, touch / array / string steps, the limit and
  saved / dirty / serial, all as edit.c had them. The structure steps'
  closed `switch` became a **custom step**: `{run(data, forward),
  drop(data, applied)}` with its data copied into the step. libc only
  like query/ (`make undo-alone`); its undo_test covers custom steps'
  ownership (let go of applied or not) and a failed run.
- edit.c is thin wrappers over it: `DAW_HISTORY` holds the `CTUI_UNDO`
  and the project, and the structure steps are two custom kinds, PLACE
  (a device, chain, return, track, clip or take put in or taken out) and
  GROUP. edit.h and its callers are unchanged, and tests/edit_test.c
  passes untouched, as do all 65 suites under ASan, TSan, SSE2, clang
  and plain.
- The boundary's one exception: `-Ivendor/ctui/src/undo` on every C
  file's include path, `undo.o` in LIB_OBJ, and tools/gen_devices.py
  links it for the devices' dump.
- Lint's 4 "new" cppcheck CTU findings (plan_gains.c, khs.c, monitor.c,
  monpaint.c) are on HEAD before this change too; not touched here.

## Session 159: smooth scrolling's remainders -- the spill column, the rest as pixels, the piano roll and the lists glide (2026-12-06)

PLAN's three: the glide's leftovers, then the piano roll and the DAW's own
lists; the frame's cells left.

- ctui (vk.c, gfx.h): a CTUI_GFX_PUT_SPILL placement is the layer's spill
  in either part -- the row below it (its corner too) or the column right
  of it; before, the column's wasn't matched (outside the layer, put where
  it was). vk_test's test_layer_places: an image on the spill column drawn
  7 px left inside the rect, not right of it, the column's own still
  (fails without the change). ctui's suites pass; ctui-wm passes the flag
  through as it is.
- The lanes' tile starting on the spill column is put with the flag
  instead of left out, as are the under-placements there (headers'
  buttons, wells, the devices' controls: daw_screen_glide_spill_col() now
  the lanes' and the ruler's column too, the devices' above their
  scrollbar); the cursor and playhead marks there are two cells wide from
  the layer's last column (inside it, so they move, no ctui change).
- A fine scroll's rest short of a row (s->wheel.rows, 120ths of one) is
  drawn as its share of a row down from the top, on layers, settled too;
  DAW_SCREEN_REST_MS (150) after the last scroll, or at a press, it
  rounds to the nearest row (past half: a row on) and the view glides
  there. None past either end (arranger.c drops it). glide.moving apart
  from glide.live: a settled offset isn't moving, so the round-off eases
  from its own frame, not from the one 150 ms back.
- The piano roll on layers both ways (arr_glide.c's rglide): its time view
  eased as the Arrangement's, its pitch as rows down from 127, through
  daw_arr_view_at(); the notes' rows drawn one more and the area a column
  wider while it moves; layers over the notes (both ways), the keyboard
  with its │ (down) and the ruler (across) made before the panel, whose
  first row is the notes' spill; then the panel (the velocities, or a
  lane, or SysEx) across. The velocities drawn in a loop of their own
  after the notes for that (the same bars). Another clip or zoom lands at
  once; a press lands it.
- The DAW's lists: daw_screen_list_glide() / daw_screen_list_layer() on
  ctui's CTUI_GLIDE (the tables' ease): the entry to draw from and one row
  more while it moves, drawn on the row under the list, moved into the
  layer's spill and that row's cells put back (a dialog's background and
  border stay). Another length (a folder, a search) or a press lands it.
  The browser, the projects dialog, the start screen's recent projects,
  the parameter list, Settings > Keys.

Seen in the DAW's own window (`-w`) in a private headless sway at
1920x1080 on a genproj house project, ctui-wm's vptr and vkbd (a scratch
vptr sending a touchpad's axis amounts), frames held by a scratch hold
(the glide pinned N px short; taken out): the notes 12 px short of a
wheel click down (keyboard with them, the ruler and velocities still) and
of a shift+wheel across (ruler and velocities with them, the keyboard
still); a frame where a tile started on the lanes' spill column, the
lanes reaching the layer's edge; three quarter-click touchpad events
drawn 1.5 rows on, then eased to the 2nd row ~150 ms later; the browser
8 px short of a page (the entry cut under the path, the incoming one at
the bottom, the help row under it intact). The roll's ▲ ▼ are in its
layer's last column and ride it while it moves (PLAN).

Checks: screens.py --ctui ../ctui the same bar the known flakes (load,
rackmod's LFO dot, bandslp); make check CTUI_DIR=../ctui: every suite in
every build, lint 0 new (after make format), docs-check; ctui's make
test. docs/manual.md says the rest, the roll and the lists;
development.md arr_glide.c's line.

## Session 158: st3 committed; st4 the start screen and recent projects; st5 templates (2026-12-06)

st3 (session 157's keybinds) committed after a make check (every build's
suites, lint 0 new, docs current). Then st4 (notes/settings.md "The start
screen"):

- ui/recent.c: recent.json in the state folder, the last 20 projects'
  folders opened or saved here (path, name, when), newest first; one opened
  again moves up; each note reads the file again before writing it (two
  sessions both keep theirs); a broken file an empty list; daw_recent_check
  marks those whose folder holds no project now.
- The screen notes the project on every open (daw_screen_open_project: an
  import, a package, a recovery too), every save, and at the start for a
  project named.
- start_view.c: the start screen -- the recent ones (name, path, date;
  "(gone)"; • the open one) beside New project / Open a project... (the
  Projects view, the start screen left for it) / Settings... (over it) and
  Templates ("none yet", st5). Tab between the columns, Enter, Del forgets
  one (the file written), Esc to the project under it; a click on an action
  does it, a double click opens a recent one; unsaved changes asked once.
  Shown at the start with no song when there's a recent project or one in
  the projects folder: a first start with neither is the starter as before.
- File gained New (the starter, now daw_screen_starter() in screen_file.c,
  moved from cli_screen.c; asked once over unsaved changes, reset as the
  quit's is) and Start screen....
- tests/recent_test.c (14); screens.c's "start" case (the gone one's Enter
  and Del, left, File > Start screen, the project opened, File > New: the
  same dump on a second run -- a reopen after an open would show that
  open's time, so the case doesn't); "projects" now starts on the start
  screen (its Open into the Projects view), libplace too (Esc off it): with
  --rev-cases, projects differs by that first screen alone, libplace the
  same. screens.py against HEAD: select, settings, keys, info, midiexport
  differ by File's two new rows; bandslp and rackmod the usual noise; the
  rest the same. make check: every build's suites pass, lint 0 new.

Not tried by hand: the start screen in kitty or a window, the mouse on it.

st4 committed; then st5 (notes/settings.md "Templates"):

- ui/templates.c: $XDG_DATA_HOME/ctui-daw/templates/, a project's folder
  each, listed by name (case aside; hidden ones and folders without a
  project left out); a name's check (not empty, no slash, no dot first).
- File > Save as template...: the name asked (the project's offered), one
  taken asked over once, the project saved there as a save does (its
  plugins' states taken, what's read behind waited for).
- The start screen's actions column lists the templates under Templates
  (as many as fit; "none yet" and how to make one otherwise); Enter or a
  click starts a new project from one: the folder loaded behind as an open
  is, opened untitled ("new project", no folder, not in the recent ones).
  Its first save copies the samples out of the template's folder (checked:
  a project saved from a project's folder by `ctui-daw save` carries its
  samples).
- tests/templates_test.c (9); screens.c's "templates" case (saved as a
  template, listed, a new project from it, saved as it again: asked over,
  Esc), the same dump on a second run.
- screens.py against HEAD: select, settings, keys, info, midiexport differ
  by File's new row; projects and start by the Templates column's hint;
  bandslp the usual noise; the rest the same. make check: 65 suites pass in
  every build, lint 0 new.
- tools/screens.c's case list: `make format` had reflowed st4's lines in
  its comment into the neighbouring cases' (a line past 80 columns): set
  right.

Not tried by hand: a template with plugins (their states go through the
save as a project's do).

The user tried the themes and the start screen (2026-12-06); keybinds and
templates left for when they need them. Next session: smooth scrolling's
remainders.

## Session 157: settings and the start screen, the study; st1 the config written and the Settings view; st2 the palette and themes; st3 the global commands' keys (2026-12-06)

The user asked for a settings menu for everything configurable (themes,
the palette, keybinds among the additions) and a start screen with recent
projects and room for templates. Their calls (2026-12-06): the global
commands rebindable (not every view's keys yet); a theme is the look plus
the DAW's own colours; the start screen replaces the Projects view at
start; this session the study and st1. The study: notes/settings.md (what
there is, the calls, st1-st5).

- io/config.c: config.json read once into memory and written a key at a
  time through ctui's jsonedit (the member's bytes only, comments and
  layout kept, config.json.bak beside it); a broken file never written
  over, the change held for the session. daw_config_user() replaces every
  re-read of the file (each daw_screen_config_number() parsed it again);
  the desktop shell's file read once too, for `look` and `browser.places`.
  A broken look now says why on the status line at start.
- ui/settings.c: the rows (General: autosave, projects folder, SysEx gap;
  Audio: driver, buffer size, threads, render ahead, record offset; Look:
  look, desktop scaling, open in a window), stepping (the buffer size on
  its doublings), typing, defaults. settings_view.c: File > Settings...,
  ctrl+, (kitty's keys only: ctrl+, isn't sent otherwise), a centred box;
  each change written and applied (autosave, record offset, SysEx gap,
  desktop scaling, the look live: daw_screen_look_apply, a look_serial in
  the lanes' and the clip picture's keys so their pixels are made again);
  the rest marked "next start".
- New keys: `driver`, `quantum`, `window` (the screen's defaults; the
  flags over them, `--terminal` new against `window`).
- tests/config_test.c (20), tests/settings_test.c (32); screens.c's
  "settings" case. screens.py against HEAD: select, info and midiexport
  differ by File's new row only; bandslp by the load meter (1 % / 0 %);
  rackmod same on a second run. make check: every build's suites pass;
  lint one new (an unchecked fopen in the test), fixed.

Not tried by hand: the look switched live in a window of its own and in
kitty (the pixels' colours; only the text dumps were read).

st2, after st1's commit (notes/settings.md "Themes"):

- The survey: 66 distinct colours, 14 picture colour sets (all RGB
  triples) and ~25 literals in the screen's files; 17 colours most of the
  uses. ui/palette.c: 19 roles and the track colours; a tint follows the
  role nearest it in the default palette, shifted as far as it moved, so
  the default palette is the identity and nothing is mapped by hand. The
  colour sets lost their const: daw_ui_palette_set() remaps them from their
  defaults; the screen's literals go through daw_ui_pal() / role reads
  (arranger's track palette, the frozen tint, the keys, the overview's
  trough, the lanes' tints, the clip's background...; monpaint's heat
  white stays white).
- ui/theme.c: built-ins default / classic / flat / dusk / ember, the user's
  themes folder; config.json's `theme`; the look's order config > theme >
  ctui-wm > nt-dark. Settings' Look section: Theme first (its choices the
  themes found: per-row choices in ui/settings.c), Look "theme's" by
  default. The settings table in designated initializers (clang-format had
  spread the positional one a field a line).
- tests/theme_test.c (28): identity, a role moved and its tints, the bits
  back, hex, the built-ins, parse errors, the user's folder (sorted, over a
  built-in). settings_test 38. tools/screens.py's CASES lacked st1's
  "settings": added. screens.py against st1: settings differs as meant (the
  Theme row); plugins, midifile, bandslp by the load meter, rackmod timing.
  make check: suites pass in every build; lint one new (an int cast to a
  pointer in the test), fixed.

Not tried: a theme by eye (dusk, ember) in kitty or a window; a light
theme (the tints shift, they don't invert).

st3, after st2's commit (notes/settings.md "Keybinds"):

- ui/actions.c: 55 commands (26 anywhere: the file's, the transport's,
  the views', the tracks' and the keyboard's; 29 the Arrangement's: the
  clips' and tracks' edits, zoom, lanes), each a config name, a label and
  up to 3 default keys; a key parsed as the help writes it, normalised as
  terminals send it (control characters, shift in a character, kitty's
  ctrl+letter, a US layout's shifted symbols: alt++ is alt+shift+=), spelled
  back for the help, the menus and config.json; the keymap (find, set,
  bind with take-over, reset, config.json's `keys` read, a fault skipped
  and said). Where a command had two keys the menus showed the kitty-safe
  ctrl+alt one: that's now its first.
- The dispatch kept the old order and guards: the command found on the key
  as it came, else as chord() made it (ctrl+alt+S its own key; ctrl+alt+D
  still the range's ctrl+shift+D), each check where its key was. New: a
  command on a plain character waits for the views (and for the notes);
  a chord's or a named key's goes first. Dropped: undocumented shift
  variants (ctrl+shift+D/C/X/V/G/L/F did what their ctrl+ did; alt+G/H/Z
  capitals).
- io/config.c: a dotted key ("keys.save") is a member's path, the object
  made when missing. help.c's rows carry their command(s) (A1/A2): a
  rebound one shows its keys (defaults: the rows as written, the help's
  layout the same); gen_keys.py skips the field and adds keys.md's table
  of the commands from actions.c. The menus' shortcuts come from the map.
- Settings: a Keys section (keys_view.c): Enter and a key, + / Insert one
  more, a key another command has said and taken over on a second Enter,
  Del the defaults, Backspace none; each written as `"keys": {"save":
  [...]}`. The box 12 rows of keys tall in every section.
- tests/actions_test.c (39), config_test 22 (the dotted key); screens.c's
  "keys" case (Save given ctrl+W, Save as taking it, the File menu and the
  help following, Save reset). screens.py against HEAD: settings differs as
  meant (the box, Keys); bandslp and rackmod the usual noise. make check:
  lint two new (a cppcheck uninit on a partly filled array, a test's
  shadowed name), fixed.

Not tried by hand: rebinding in kitty (its ctrl+shift+ keys are its own:
the Settings take what it sends, ctrl+alt+ for those).

## Session 156: the loudness meter at the display's rate; input under the monitors; frames by the display, idle at rest (2026-12-06)

The user's report on session 155: with who_are_u_idea_2's analyzers on the
pre master (Loudness Meter, Oscilloscope, Spectrum, EQ), mouse input slowed
the UI down to taking seconds to catch up; the Loudness Meter still moved
slower than the rest. The leftovers of session 155 asked for too.

- Loudness Meter: c-µdsp's R128 meter (../c-µdsp, not committed) adds 2.5 ms
  ticks (UDSP_R128_TICKS 40 a 100 ms hop): momentary and short-term are
  taken over the last 160 / 1200 ticks, so they move every tick, not every
  hop; integrated and LRA stay on the standard's 100 ms hops and blocks.
  tests/r128_test.c's test_meter_ticks (33/33), DESIGN.md. monitor.c
  publishes on a new tick and recomputes integrated / range on a new hop
  only; monpaint.c's history slides between its points (hist_back: the live
  value to the newest point, then point to point) instead of stepping each
  100 ms. tests/monitor_test.c: M up at once on a louder block (-22.99 ->
  -22.25 within a tick), the history's step moves left half a point on.
- The monitors' pictures go to the graphics sink as pixels (ctui_icon_slot +
  ctui_gfx_place_rgba, as the bands' since session 155) instead of a PNG a
  change; a terminal keeps the files.
- The input: in the rig (who_are_u_idea_2's copy with the monitors first in
  the pre master's chain, 4K at 240 Hz, a 1 kHz pointer wiggle over the
  oscilloscope for 4 s while playing; scratchpad's wiggle, a vptr with a
  motion-only mode) no backlog showed, before or after: the pointer's
  events handled at the rate they came (~213 a second after ctui's
  coalescing) and none after the wiggle stopped; frames 2.1-2.5 ms of
  the 4.17 there, 230-250 a second. Even with every frame 6 ms slower,
  none piled up. Not reproduced, so not proven fixed. What was found and
  changed:
  - the Spectrum's paint was the heaviest thing on screen, 2.1 ms a frame
    (of the monitors' 2.24; the analysis 0.14): heat() per pixel. Now a
    row's colour once (bars) and a 256-entry table (waterfall), fill() by
    rows: 0.65 ms, byte-identical (24 pictures, four monitors, three
    modes, two sizes, compared with HEAD's paint)
  - ../ctui app.c: the pointer's streamed frames wait also for 1 ms past
    the last frame's end (CTUI_APP_DRAIN_US), microsecond clock: a frame
    slower than 4 ms leaves the loop time to read what queued
- Frames by the display (leftover): ../ctui timer.c's
  ctui_timer_frame_vsync() and ctui_timer_set_vsync(); vk/host.c sets it,
  asks the frame at the next frame callback when one's in flight (100 ms
  fallback: a hidden window sends none). daw_screen_moving uses it: in
  the rig 220-228 frames a second drawn on callbacks (was ~265 on the
  4 ms timer, the extra held unseen). ctui's tests/timer_test.c: the
  fallback without a host, the timer with none in flight, the callback.
- Idle at rest (leftover): on_tick reports a change only when what it
  shows changed (idle_sig: the engine's state as shown, load as a whole
  percent, the message, MIDI shown, notes held and pending, the project
  and the plan), when the last frame drew something live that changed
  (live_drawn: a picture's pixels sent, an LFO's place, a modulated knob,
  a mixer meter or hold up), or 250 ms on. Idle 30 -> 7-14 frames a
  second, the main thread 7.25 -> 2.25 % of a core (the rig); after a
  stop 30 a second for ~27 s while the Loudness Meter's history scrolls
  silence in, then back.
- The other pictures (leftover): measured with the monitors first in the
  chain: per frame Loudness 0.13 ms, Oscilloscope 0.23, Spectrum 0.65
  (after), EQ 0.19. None needs layering now.
- The user's word: the lag's gone with this build. Then an addendum: at
  1-row lanes the clips of lanes one under another ran together (no
  header under 2 rows). lanepaint.c: a header-less clip's bottom pixel
  row is the edge its right side already had (0x101014);
  tests/lanepaint_test.c's test_row_edge (2 rows: body to the bottom; 1
  row: the edge under the body). Seen in the rig on who_are_u_idea_2's
  melody group at 1 row. The terminal's cells (text, no pictures) still
  run together at 1 row.
- The user's report: who_are_u_idea_2's "[Serum 2] VR - SYN Summit" lane
  blank (text and colour black) unless selected. Reproduced on a copy of
  the user's current project at 1-row lanes: the lane's picture gone,
  its grid too. Cause: the lanes' tiles (lane_view.c's lanes_tiled,
  since the tiles went in) are keyed by what they show, and a tile has
  one placement; the track's own colour (#8a6ad8) is its group's
  (MELODY), and STR - String Layer two lanes on has the same 31 clips:
  the same key, the same tile, put at the later lane -- the first left
  blank (selected: lit, another key). Now the key has the lane's track
  and take too. Seen fixed in the rig; not reachable by the suites (the
  tiles are src/ui/screen/'s).
- Committed (the user's go-ahead): c-µdsp 3373d1e, ctui c525c76, the
  pointers bumped from the local checkouts, ctui-daw e061df4; not pushed.
- Then the user's ask: the text at 100 % on the 4K screen at 150 %, a
  toggle. ../ctui (not committed): ctui_host_glyph_scale() -- the glyphs
  rasterised at a scale of the app's instead of the compositor's, the
  buffer still real pixels (sharp), applied as a resize on the loop's
  next round; vk/present.c's ctui_vk_win_glyph_scale(). Its
  present_test (headless sway at 1.5): 100 % gives ~1.5 times the
  cells, 0 the first grid again (57 passed). ctui-daw: View -> Desktop
  scaling (a window of its own's, greyed elsewhere), config.json's
  "desktop_scaling" the start's (the DAW reads its config, never writes
  it: the menu's choice is the session's). In the rig on the user's
  project: 25 bars across instead of 16, two more devices in the row,
  the text sharp; the menu's toggle live. manual.md "Text size in a
  window", config.md's key. make check against ../ctui; screens.py the
  same (menus and rackmod flip between runs).
- Committed and pushed (the user's go-ahead): ctui 06e2121 (and c525c76),
  c-µdsp 3373d1e (and the commit before it), ctui-daw with the pointers.
- Docs: manual.md (a window draws once a frame its display shows; idle
  when something changes), devices.md's Loudness Meter (the rates).
- Checks: make check against ../ctui and ../c-µdsp (59 suites, 8811);
  ctui's suites; screens.py --ctui ../ctui (UDSP_DIR through MAKEFLAGS):
  roll lit a previewed key too long first (the tick's note release wasn't
  in idle_sig: now it is), then the same; rackmod's LFO column flips
  between runs (timing); monitors and menus differ only because HEAD
  aborts against the new c-µdsp -- HEAD with its own pins is the same;
  the rest session 155's and the load figure.

## Session 155: vertical zoom; the widgets at the display's rate (2026-12-06)

The user's asks: vertical zoom for big projects (who_are_u_idea_2's 70
tracks), and whether the widgets (devices' pictures, analyzers) update at
the 240 Hz display's rate. The user's calls: whole rows plus a fit (no
lanes thinner than a row), and the display's rate while something moves.

- Vertical zoom: lane_h 1..8 rows (was 1..4); a track's own height is now
  in rows at the default zoom (DAW_ARR_LANE_DEF, 2) and zooms with the rest
  (daw_arr_track_rows; alt+shift+- = steps it in its own units, a header's
  drag converts, daw_arr_own_rows). alt+H fits every lane in the window
  (daw_arr_lane_fit, the tallest that fits, a row each when none does;
  Auto Zoom's track counted), again goes back. ctrl+shift+wheel zooms at
  the pointer; every lane-height change keeps the lane under the pointer
  (or the selected one) where it is on the screen (daw_screen_lane_h), and
  says "Lanes: N rows." alt+H in automation mode no longer thins (shift+H
  does, as before).
- The refresh, measured in the DAW's own window in a private headless sway
  at 3840x2160@240 (scale 1.5) on a copy of who_are_u_idea_2 (null
  driver, the selected track "pre master group": two EQ Eights, three
  monitors), renders a second counted and their parts timed by scratch
  timers (taken out): HEAD drew 30 frames a second whatever happened (the
  33 ms tick is what redraws; idle too), 75 % CPU playing, 33 % idle.
  Drawing every frame showed the cost: 66 fps playing, the EQ's picture
  13.5 ms a frame. Two causes, both fixed:
  - every picture (curves, bands, levels, monitors...) went to ctui as a
    PNG file written per change; through a graphics sink (a window,
    ctui-wm's link) daw_screen_img_put now places the pixels (ctui_icon_slot
    + ctui_gfx_place_rgba, as ctui's drawn.c does), the terminal keeps the
    files: 13.5 -> 5.2 ms.
  - the EQ's curve was repainted whole with every spectrum (its response
    twice a pixel column, a blend a pixel): now two layers painted when the
    curve changes (daw_ui_curve_layers: no spectrum, spectrum everywhere)
    and per frame only the rows each column's spectrum top moved through
    copied from them (daw_ui_curve_tops, _compose; ui_test: the same bytes
    as painted whole, at once and step by step): 5.2 -> 0.32 ms.
  - Frames: daw_screen_moving at each frame reads the engine's state and,
    while it plays, records, monitors an audio input or the master's meter
    is over -60 dB (the meters' floor; it has a release, ~13 dB/s) and 2 s
    after, asks for the next frame in daw_screen_frame_ms (4 through a
    sink, 33 in a terminal); the monitors' 20 ms and the EQ spectrum's
    16 ms floors are that too. "Active" alone wouldn't do: the computer
    keys are on by default, and a MIDI track counts as armed.
  - After: playing ~265 fps at 78 % CPU (the null driver's engine
    included), idle 30 fps at 31 %, after a stop ~265 fps for ~5 s then 30.
- ../ctui: CTUI_APP_FRAME_MS 7 -> 4 (the wheel's and motion's frames up to
  250 a second; a window's presenter holds what's faster than its
  display), docs/core-api.md; its suites pass. Not committed: the pointer
  isn't bumped (the DAW's playback frames don't go through that cap).
- Checks: make check; screens.py: a new case, lanezoom (5 rows, alt+H fit
  and back, 1 row, ctrl+shift+wheel); arrange's status line, mixer's and
  returns' help rows, colours' lanes 5 rows (the cap was 4), audio's view
  kept on the selected lane, intotrack's load figure (noise).

## Session 154: the polish pass, v0.2.1-beta out (2026-12-06)

A work order from a read-only audit of 2ed449e (user docs, CLI and format
docs, developer docs and tooling, code); the user's calls: the release is
0.2.1-beta, utrk/ and decode/ credited as the author's own lifted code,
the two never-called functions removed, the changelog drafted here, the
bump, commits, pushes and tag ours for this release (the GitHub release
the user's).

- src/import/smf/ joined FMT_SRC (clang-format had 59 warnings there),
  formatted in a commit of its own.
- Code: the help's `E` rows (LFO editor, FM's view) are `e`; Formants in
  the audio clip's `← →` row -- which had to stay within the help's widest
  row (71 columns; ui_test's two-column case fails past it), so the row
  dropped "/ effects" (the switches' row names them). `ctui-daw sysex`
  alone prints the usage (exit 2) instead of opening the screen as a
  song; the usage gained --window, --version, --help, sysex's --driver,
  .tgz and MIDI files, one continuation indent. daw_wav_crop writes its
  reason on a failed allocation or write, the caller's err starts empty.
  Status lines capitalised and ended alike, one wording for a busy
  engine ("The engine is busy: try again."), "right click", "waiting for
  N loads (Esc stops it)", the quit prompt "quitting again leaves
  without" (any quit asks: q, ctrl+Q, File > Quit, the window's close).
  daw_note_ex_remove and daw_plan_midi_dropped removed, and the plan's
  mout_dropped with it (nothing else read it); LEVEL_BITS, N_PARAMS
  gone; fx/dyn.h dropped from five screen files (math.h where used).
  Skipped: Crop's `.keys` hint in the Arrangement's clip menu (shift+C
  crops only in the clip view; there shift+C is nothing, so the hint
  would mislead).
- tools/screens.py: every case "same" but rackmod (the "right click"
  status line) and intotrack (the load meter's 0 % / 1 %: timing).
- Tooling: `test-x` and `dirt` phony; `clean` takes the .exe files and
  compile_commands.json; tools/dist.sh refuses a submodule off its pin
  or a tracked file changed; gen_devices.py --build (the Makefile passes
  $(BUILD), so `make ARCH= docs-check` reads build-sse2).
- Docs: the wrong keys (manual's `A`, plugins.md's `C` and `E`,
  devices.md's `A` and `E`); the zoom keys moved to the pixel waveform's
  paragraph; the suites' count dropped, the EQ sections seven (what was
  measured); the README's features (Tonal, Pitch, Formants, Start / End,
  crop, project info, MIDI files imported); cli.md's ranges; the man page
  (info, --tag, sysex --driver, --window, CTUI_DAW_SYSEX); config.md's
  CTUI_DAW_SYSEX and cropped/; formats.md (tonal / transpose / formants,
  mpe / mpe_bend, into, cropped/); import.md (fades linear, loops cut);
  the manual's lane chooser, stopped driver, export and freeze waiting.
  Credits: JetBrains Mono (OFL, embedded in -w builds), src/import/utrk/
  (utracker's song model, the author's hobby OS, MIT) and src/io/decode/
  (the author's music player, MIT; that repo is private, so not linked).
  docs/development.md: the source files missing from the layout added
  (src/os/, src/import/smf/, the MIDI update's and the sample editor's),
  flp_serumfx.c, the fuzzers midi / syx / smf, WIN= and HOST=, the
  targets, docs-check, the two boundary rules, CI's packages (python3,
  tar and gzip, Arch), the tools. CLAUDE.md: push when asked, the wav
  fuzzer, the prefixes (daw_flp_, daw_synth_, daw_mon_; library's LIB_
  types), Layout's page, check's docs-check. PLAN.md: done items out (the
  clip CCs do reach a plugin, through daw_plan_ctl_at and its MIDI
  mapping, so "never from clips" went); ctui-wm public (linked where
  named; the manual's one mention linked too).
- CHANGELOG.md's 0.2.1-beta: the fixes to Pitch's renders and Crop's
  error text left out (both features are new in this release); the rest
  as the order listed.
- The bump: src/version.h, the README, the man page's .TH.

Left out on purpose (the order's list): files past the size rule
(model.c 1454, screen.c 1363, arranger.c 1288, browser_view.c 1247,
chain_view.c 1235, clip_view.c 1163; src/ui/screen/ 59 modules, src/ui/
44) -- in PLAN.md; out-of-memory paths suspected, not verified
(tonal_jobs.c retrying a failed in-memory source on every reinstall,
tonal_src.c's underflow on an unknown length, daw_arr_clip_start
half-changed when daw_arr_clear fails); `--bits 20` and `.flac` with
`--bits 32` pass the range check and exit 1 in export.c, not 2; the
tarball ships everything tracked (notes/REVIEW.md: intentional); no
`make help`; notes/REVIEW.md's deferred items.

## Session 153: v0.2.1's fixes (2026-12-06)

The user tried Tonal / Pitch / Formants on who_are_u (confirmed working)
and asked for the fixes, some polish, then v0.2.1; Windows stays v0.3.

- The .dawproject import's slow input (session 143's fuzz timeout): not
  one loop but a looped clip inside a looped clip, the inner one starting
  long before each outer pass -- 4096 x 4096 passes (callgrind: daw_dp_at
  and the tempo map's tick under clip'2). The import now budgets every
  loop's repeats together (MAX_PASSES, 2^18) and says where it cut; the
  input 2.4 s -> 0.7 s (the rest the binary's start), 76 ms under the
  fuzz build (was 4.7 s). dawproject_test: nested loops, fails without
  the budget. tools/fuzz.py dawproject 240 s: nothing (corpus 40400 ->
  51276).
- "The engine is busy" for minutes (session 140): the filter is
  always-process and the plugin bridge's wait has a deadline, so the
  likeliest cause is the driver itself not running the cycle. The
  driver's info has its state now (PipeWire: the filter's, its links);
  an install refused as busy while the driver's cycles haven't moved
  for a second says "The audio has stopped: the driver isn't running the
  DAW (STATE; cycle N)" in place of "busy" (logged once, as failures
  are). Not reproduced; not covered by a suite (the null driver can't
  stall).
- The clips' renders: the screen keeps the keys it posted; a sync that no
  longer wants one cancels its job (a Pitch knob dragged no longer queues
  a render a step), a failed one is kept and not asked for again until
  no clip wants it. A running render isn't stopped (~2 ms per 16384
  frames: not worth chunking c-µdsp's pv).
- Export and freeze / bounce no longer hold the screen in loads_wait: they
  say how many loads they wait for and the tick starts them once those
  are in (Esc: not started). A save still waits.
- screens.py's info case: it ended with the info box open, which takes
  ctrl+Q as any box does -- the case closes it first (passes).
- Crop to what it plays in an audio clip's right-click menu (the
  Arrangement); the manual says so.
- The clip view's controls (17 of them, ~220 columns) fill up to three
  rows at its foot when one doesn't hold them (the waveform and its
  picture that much shorter: daw_screen_clip_wave_h); the row with the
  selection slides as the one row did.
- screens.py: audio differs where meant (the controls' rows, the
  waveform a row or two shorter); bandslp's load figure.
- make check: every variant's suites pass; lint's one new finding (the
  analyzer not seeing the controls fill every position) fixed.

## Session 152: the sample editor's changes in the Arrangement; fade handles there (2026-12-06)

The user's ask after trying se1-se5: the changes should show in the
Arrangement, live if possible (notes/daw.md "In the Arrangement").

- A render gets its waveform on the loader, after the render
  (daw_peaks_of: a file's peaks counted from memory), handed to the
  project's render with it and freed with it. The lanes draw a clip
  from its render once that has its peaks (daw_lane_clip_column_at /
  _range_at: the clip's timeline frames, forwards, the sign still
  flipped), the sample's along its map meanwhile; the lane's key has the
  render and its peaks, so the picture changes the moment it comes.
  Live as it was: every clip-view change reinstalls, the sync clears or
  assigns the render.
- The pixels' lanes draw each fade over a few px as its curve (pen.h,
  the clip view's line); a cut's declick isn't drawn. The text tier's
  waveform takes the fades too (it had only the gain).
- A Tonal or transposed clip's title: `[Tonal +7 st, formants]`,
  ` (rendering)` while it's made.
- lanepaint_test: the render's column only once it has peaks, the keys,
  reversed read forwards, nothing past its end; a fade's line where its
  gain is, bent by its curve, a declick not drawn.
- screens.py: audio differs where meant (a take's declick now shapes the
  text waveform's first column; a new step zooms in on the Tonal clip's
  title); plugins' load figure, info's wait: the known ones.
- make check: every variant's suites pass; lint clean after make format.

Then, the user's (confirmed working, "the last two as well"):

- The clip view draws from the render too (detailpaint.c's
  daw_detail_render: the frames one to one, the peaks, the samples zoomed
  in read from the render in memory, the braille's); the whole sample's
  view keeps the file. In the audio case a warped clip starting before its
  file now shows the vocoder's faint smear there (a sine's render measured
  first: full level from its first ms, so no ramp of the render's own).
- The Arrangement's fade handles, the selected audio clip's in pixels: a
  square where each fade ends on the body's top row (none: inside the
  corner, clear of the trims), a ring halfway on its curve once it's 16 px
  wide (automation's tension handle's look); a drag sets the length or
  the curve (the body's height is +2, the clip view's), one undo a drag,
  installed at each move, the one held lit. The text tier has none.
- The lanes' fade out now ends where the engine's does, at the sample's
  end when that comes first (the waveform's gain, the line, the handle).
- lanepaint_test: the handles' places, what a press finds, drawn on the
  selected clip alone, lit when held; the fade out at the sample's end;
  the clip view's render (its key, its frames, the whole view's sample).
- screens.py: the help's new line (devices, mixer, returns), audio's
  render in the clip view; info's wait as before. Not driven by a mouse
  in pixels (the harness is the text tier).

## Session 151: se3-se5, Tonal, Pitch and Formants (2026-12-06)

The user's ask carried on overnight (notes/daw.md "se3-se5 built"). A
clip's Mode (Re-Pitch / Tonal), Pitch (cents) and Formants: a Tonal or
transposed clip plays an offline render through its map, made on the
loader, kept in the project by a key of what it's made from.

- c-µdsp first (its commit "pv: ..."): a phase vocoder read where its
  caller says, rather than at one ratio (stretch.c's), so the map can be
  a tempo map's and the markers'. Its identity test caught a frame count
  one short (the last ~170 outputs under three frames of four) and a bin
  silent the frame before rotated by garbage (a sound starting); a phase
  reset at each onset alone made the clicks no sharper (the frames either
  side still smeared copies a hop apart), so the onsets are found first
  and their frames read one to one, the neighbours held off: 27 frames
  over 0.1 against 82 without, the peak 0.80 against 0.45. bench's pv:
  ~2 ms for 16384 stereo frames.
- tonal_test: a fifth up (659.25 Hz for 659.26), Tonal at 90 BPM keeping
  440 Hz, Re-Pitch an octave up at 90 BPM 660, reversed (the envelope
  falls, the region forwards), streamed (the source from the file, the
  same bits), the cache (moved: the same; one asked for two clips; freed
  after song 3). The suite's ~17 s of renders take 0.2 s.
- screens.py's audio case: the se2 steps after the warp had been off by
  two since Start / End went in (its "reversed, inverted" flipped Mono
  and Norm); counted again, they flip Rev and Invert, and Start / End
  then move as their comment says. New steps: a fifth up, then Tonal.
- make check: every variant's suites pass, the goldens unchanged (no
  clip has Mode or Pitch by default). Lint: a leak cppcheck couldn't see
  through the job's free, restructured; a test's dead stores asserted.

## Session 150: se2, the whole sample -- start, end, Crop (2026-12-06)

The user's ask in session 149, carried on (notes/daw.md "se2 built").
shift+W in the clip view shows the whole sample, what the clip plays lit
between [ and ] (dragged; Start / End controls too), shift+C crops: a
float WAV of just those frames (io/wav.c's daw_wav_crop, from memory or
the file past a streamed head), the clip on it, the same bits (an
unwarped clip's, reversed too: arrange_test renders before and after).

- First tried as plain w and C: the keyboard's notes (shift+M) take
  unmodified letters before the clip view, w is a black key; shift+ ones
  get past (screens.py's audio case showed it).
- screens.py caught a real bug: a warped clip whose marker had moved it to
  start before its file (offset -1100) cropped from frame -1100 cast to
  unsigned, which wrapped past daw_wav_crop's check and read before the
  sample's buffer. Crop now takes what's inside the file (the silence
  kept by the offset), the check can't wrap; a test for each.
- The same clip's Start, stepped up from -0.125 s, jumped to 0 (held to
  the file's first frame): a start already before it may stay there.
- clang-tidy: sizeof on the sample pointer the undo saves, written as
  the type.
- screens.py: audio's new steps read (the old build fails its wait for
  "Cropped": it has no Crop); bandslp and rackmod differed once, the same
  on a second run.

## Session 149: the sample editor's overhaul planned; se1, the fades' curves (2026-12-05)

The user asked for the clip view to be more useful: editable fades with
curves, a crop (the sample's start / end), and more stretch / transpose
algorithms, offline and high quality. Their calls (asked, the recommended
ones but the algorithms: Tonal / Complex, an independent transpose, a
formant-preserving shift; not Beats) are in notes/daw.md "The sample
editor's overhaul", the steps se1-se5 in PLAN.md.

se1 built (notes/daw.md "se1 built"): a curve each on a clip's fades,
-0.95 .. 0.95, the rational x / (x + k (1 - x)); 0 is the very division
of a linear fade, so every golden stayed (make check: the suites under
every build). In the clip view as In curve / Out curve, and with the
mouse: a ◆ handle where each fade ends (its length), a drag up or down
inside a fade (its curve); in kitty the fades drawn as anti-aliased lines
over the waveform (pen.h; the user's ask once it was in). Splits and range cuts leave the declick edges linear.

- ui_test's help check failed: help.c's lines had reached DAW_HELP_MAX
  (320) with the two new ones -- the last were being cut; now 400.
- screens.py: audio's new steps read; rackmod differed once (the LFO dot,
  the same on a second run); info's wait fails on both builds (not this
  change: open).

## Session 148: the frame's cells halved (2026-12-05)

PLAN's "the frame's cells", measured with scratch timers round the
frame's parts (removed after) in the DAW's own window at 3840x2160 (scale
1.5) in a headless sway, on a copy of who_are_u_idea_2, 60 wheel clicks
each way 15 ms apart (vptr; vkbd's shift for across). Before: a frame
2.5 ms idle, 2.2-2.3 scrolling; the device row 1.3-1.7 of it (the
modulators' and pictures' views 0.55, the knobs 0.65: every one drawn,
and analysed, however far scrolled off; the panels' frames 0.04), the
Arrangement 0.65 down and 0.85 across (grid built ~0.3, its cells put
0.14, the scrollbars 0.19 down and 0.38 across; the minimaps themselves
0.02 of it).

- The device row draws only the slots and views with something in the
  area (daw_screen_area_any; a view without a size is a slot's): chain_view
  1.31 -> 0.32 ms. A view scrolled off isn't analysed either (its spectrum
  fed again when back, its dt capped at a second, as ever).
- The scrollbars: ctui's CTUI_LOOK_CONTROL.map_key (ctui
  4fca138): a map named by its caller is keyed by that name,
  not by hashing every colour, and the map squeezed into the trough is
  kept (four, least recently used), so a thumb moved repaints without
  reading the map. lanes_map() returns the key: each run it paints, where
  and in what colour, in order. Down 0.19 -> 0.06 ms, across 0.36 -> 0.19
  (painting a bar 3000 px wide, the rest).

After: 1.07 ms idle, 1.10 down, 1.17 across -- a quarter of 240 Hz's 4.2.
Screens the same (bar the load figure and rackmod's LFO dot, the known
flakes); a first version skipped the modulators' views outright (theirs
have w = h = 0) and screens.py caught it.

## Session 147: pictures cropped at the area's edge; the Arrangement glides (2026-12-05)

The user's question first: the devices' pictures drop to text (half
blocks, braille, text bars) when a device is scrolled partly off -- can
the new crop help? They're kitty placeholder cells, not placements, and
a placeholder cell can name its own row and column of the image: only
ctui never wrote a column past 0, so the block's left edge had to show
and every caller checked "whole in the area?". ctui (f3cd8f4):
`ctui_widget_put_kitty_placeholder_part()`, a block from one of its cells
on (each row's first naming its column, up to 254, every row its own),
`ctui_drawn_put_part()` for a drawn control; core-api.md says it
(4c68774). Here chain_view.c's daw_screen_area_any / _area_pic /
_area_drawn put a picture as far as it's in the device area; the plots'
shared image put (bands_view.c: curve, taps, transfer, ... 14 views),
the monitors, the knobs, the mixer fader, a modulator's slider go
through them. Seen in kitty in a headless sway on a genproj house
project: the Parametric EQ scrolled half off on the left, its curve the
image cut at the area's edge, where HEAD drew braille. Screens the same
(the text tier has no images).

Then step 3 of the smooth scrolling: the Arrangement on ctui's scroll
layers (arr_glide.c). The view (keys, wheel, scrollbars, the playhead
followed) jumps as ever; the screen draws it from a position easing
after it per axis, in px (left / zoom columns, top rows; ctui's
ctui_glide_ease, its tau; two pages or more, another zoom, cell or lane
height: there at once). While it moves the frame is drawn from the view
at that position (daw_arr_view_at(), pure, arrange_test's test_shown:
whole rows, whole columns on from the view's left so the ticks' phase in
a column stays and the tiles are the same ones) swapped into s->view,
the lanes a row and the timeline a column wider, so every draw helper
draws the incoming edge unchanged; then three layers (lanes both ways,
headers down, ruler + tempo lane across) and the edges past them moved
into their spills, blanked where they were (the scrollbars and the
Master line are drawn after). Placements: the lanes' tiles and the
groups' wells and the headers' buttons on the spill row carry
CTUI_GFX_PUT_SPILL (daw_screen_under sets the widget's layer_spill
there; a tile whose spill state changes is unput under its old id); a
tile starting on the spill column is left out (vk moves a placement by
its top-left cell, and that one's outside the layer: a column short for
that frame), the cursor and playhead marks there too. Settled it's the
view itself and no layers: an idle frame as before. A press lands the
glide first, so a hit is on what's there. Where the screen draws no
layers (kitty) nothing glides.

Seen in the DAW's own window (`-w`) in a headless sway (ctui-wm's vptr
and vkbd: a click down, a shift+click across): a click down eases its
two rows in ~15 frames, across its eight columns likewise; the first
step was most of the way at first (the step's clock from the last frame
drawn, seconds before: now from the frame it starts, as ctui's follow).
Frames held mid-glide by a scratch hold (taken out): headers only down,
the ruler and tempo lane only across, lanes both, clips' pictures under
their text, the rows and columns coming in at the edges; the Master line
had gone a row down onto the device line (the arranger's tail read the
taller rows: fixed). Screens the same bar the known flakes (info's
wait, rackmod's LFO dot); make check clean.

The user, on the 4K screen at 240 Hz: "buttery"; the devices' row
next. It glides the same way across (arr_glide.c's cglide): s->scroll's
columns eased in px, the area a column wider while the chain's drawn
(the pictures cropped at its left edge since this morning), one layer
over the area above its scrollbar row, the column past it into the
spill (vk resolves a placeholder cell there from the layer's last
column), the scrollbar and the arrows from the real position; an under
placement starting on the spill column isn't put that frame (outside
the layer it wouldn't move); another track lands at once. A frame held
50 px on its way (a scratch hold, taken out): knobs and the EQ's curve
cut by the pixel at the left, the scrollbar and the arrow still.
Screens the same bar load readings; make check clean.

The rig, for next time: kitty under a headless sway needs sway's GLES
renderer, not pixman (EGL has no device otherwise), and runs outside
the sandbox; `kitty @ send-text` gets keys through but not SGR mouse
escapes (F6 and tabs scrolled the device row instead); grim is too slow
for a 75 ms glide (a trace or a hold instead).

## Session 146: fine scroll and the tilt; the lanes as tiles (2026-12-05)

The user's ask: how big ctui's smooth scrolling (ctui-wm's notes/mouse.md
s1-s5) would be here, and the G502's tilt. The overview: the ctui bump,
fine scroll and the tilt (steps 1-2), then the Arrangement on scroll
layers (step 3: three layers, the lanes both ways, the headers down, the
ruler across), the piano roll and the lists after.

Built: vendor/ctui to 872ec4e (fine scroll, layers, the glide), then to
2b5dc82 with two ctui changes of this session: a terminal's horizontal
wheel (SGR 66/67) as a sideways CTUI_MOUSE_SCROLL, and the loop's frames
capped for motion and scrolling (CTUI_APP_FRAME_MS, 7 ms; keys, clicks,
I/O and timers still at once: harness_test reads their frame as soon as
it's answered, an all-event cap failed it). Here the screen asks for fine
scroll; screen_mouse.c's fine_scroll() hands every view whole clicks down
(they know nothing else) and then the sideways part or a rest short of a
click once as itself; the Arrangement takes the amounts as they are, once
(daw_arr_wheel(): a click a lane's rows or eight columns as before, an
eighth its share, the rest kept per axis; the zooms by whole clicks). The
tilt moves along the timeline, the tempo lane, the devices, the Mixer's
strips, the notes and a clip's waveform (daw_screen_wheel_x()); the user
found the devices missing at first.

Measured, in a private headless sway on a copy of the user's "Chaos" (64
tracks), its own window, the wheel's eighths through a virtual pointer
(a scratch variant of ctui-wm's vptr; perf isn't allowed here, so timers
compiled in for the runs and taken out). Idle 27 % of a core (meters, the
engine). At 2560x1440 before the cap: vertical at 250 events/s 51 %,
sideways 73 %, sideways at 1 kHz (the G502's rate) 99 %, ~470 frames a
second; the cells 0.8-1.1 ms a frame, the lane images 0.27 ms down but
1.7 ms across (every visible lane repainted). With the cap: 40 %, 58 %,
57 % (930 frames -> 248). At 3840x2160 with the cap: sideways 83 % (lanes
4.7 ms + cells 2.1 ms a frame, ~135 frames a second: CPU-bound),
vertical 33 %, the time scrollbar dragged 50 % (lanes 2.7 ms), the lanes'
31 %. The user, on the 4K monitor: better, still choppy on quick scrolls
and scrollbar drags -- the lanes' repaint across, and the view moving by
whole cells (27 px rows, 13 px columns at 4K), which only the layers fix.

Decided (the user): the lanes as tiles painted once and moved, cropped at
the timeline's edges by a source rect on ctui's placements (A), over
repainting the edges' slivers in the DAW alone (B). The user's own idea,
the whole song painted once at the zoom, weighed: 104 MB for Chaos at the
default zoom, 834 MB and 81,000 px wide fully zoomed in (past a texture's
limit), a full repaint per zoom step or edit; tiles keep it to the view
and a margin.

Checks: arrange_test's test_wheel; ctui's input_test (66, 67 + shift,
64); make check clean; screens the same bar the help's wheel line and the
known flakes (load, rackmod's LFO dot, menus' one style frame).

Then A and the tiles (same day). ctui: `ctui_gfx_kitty_put_src()`, a
put of an image's pixel rect alone (kitty's x y w h on a=p); the card's
placement keeps the rect and draws the whole image around it at that
scale, clipped to the cells (no shader change); the link carries it in
the put's own x y w h, sent only to a host that says `CROP_CAN` (an
older one drops nothing it doesn't know, the app falls back); and a
commit of 0 x 0 cells holds an image without placing it (a=t), so a
tile is shown by its cropped put alone. ctui-wm's ctui-term passes both
on for its panes. The lanes: where the terminal crops, strips of ~512 px
(40 columns at 4K) of a lane's whole height at the timeline's columns,
each painted from a view whose left is its first column (the same pixels
as that strip of the lane whole: lanepaint_test's test_tiles; the
automation line now drawn a pixel past either edge so the segments
across a tile's edge aren't lost), keyed by the lane's key, the tile's
place and grid and its part of the tints (a take recording repaints the
tile at the playhead, not the lane), up to 1024 tiles and 96 MB, the
longest unseen going first; elsewhere the image a lane as before.

Measured at 3840x2160 against the cap build of this morning, the same
rig today: across 100 % of a core -> 48 % (lanes 4.7 -> 0.25 ms a
frame; ~1.4 tiles painted a frame); down 51 % -> 45-48 % (lanes 0.13
ms, the puts 0.02 ms). The headless sway's own CPU rose (12 -> 49 %
across): it composites in software the frames the DAW now makes. The
cells are what's left: 1.6-2.1 ms a frame.

Checks: ctui's suites (kitty_protocol_test the escape, vk_test the crop
and a held image, link_test CROP_CAN both ways); ctui-wm's 123 suites
against it (a worktree in scratch: its own tree had another session's
edit); the DAW's suites plain and under ASan+UBSan against ../ctui.

Then the user's report on the tiles: the devices' row smooth at any
speed now, the Arrangement still bogging down on who_are_u_idea_2 (70
tracks, 549 clips) on the 4K screen at 240 Hz, and the GPU's fans up.
Measured there (a copy, the samples linked; per thread from /proc, the
frame's parts by scratch timers): the main thread 99 % of a core
scrolling, the card at 116 W scrolling down against 35 W idle.

- The GPU: ctui's painter tested every placement at every pixel (~700
  tiles now, 8.3 M pixels a repaint). A tile's workgroup now tests them
  once into a bitmask: 116 W -> 39 W, the pixels the same.
- The cells were 7.1 ms a frame: the device row 4.8 of it, nearly all
  the Parametric EQ's curves (five, 0.77 ms each: a spectrum analysis
  and the curve painted every frame, stopped or not). The curve's image
  is keyed on what it's drawn from (the EQ's parameters, the spectrum's
  bands, the picked and focused band, the size) and put again unpainted
  while it holds; the spectrum analysed at most every 16 ms. The row 1.6
  ms.
- The Arrangement's grid: 0.9 ms of it setting every cell's glyph by
  snprintf. A row built and copied down, daw_screen_glyph a plain
  bounded copy: 0.11 ms.

The frame's cells 7.1 -> 3.4 ms; the main thread 99 -> 60 % across
(idle 23 -> 11 %). Left: the Arrangement's scrollbars (0.7 ms: ctui's
drawn control hashes the whole song's map at every call and paints the
bar anew at each thumb position: the thumb apart from the map, in ctui's
look), its cells written one by one (0.35 ms), the device row's knobs
and modulators (1.4 ms, redrawn though nothing in them moved); and the
engine's eight workers at 3-4 % each while stopped (the project's DSP:
not the screen's).

## Session 145: the look stays drawn behind a dialog (2026-12-04)

The user's report: a dialog (the export's) dropped the whole screen from
the look's pixels to its text tier. That was daw_screen_look_drawn's
overlay flags (session 96), with no reason written down: the look's
pictures under the text (the wells, etched frames, buttons:
ctui_drawn_under_z, below CTUI_GFX_KITTY_Z_UNDER_BG) show through every
cell on the terminal's background, and the dialogs were drawn on it. The
drawn knobs, meters and scrollbars are placeholder cells, which a dialog
just overwrites; nothing is placed over the text. The window's painter
(ctui's vk.c) composites the same way as kitty, so both had it.

The user's idea, a snapshot of the frame with the dialog drawn over it
(easy under Vulkan: vk.h's surface buffer; under kitty no readback), was
weighed against this and not taken: the backdrop would freeze (meters,
the playhead while it plays), and the two backends would part ways.

Built: the dialogs drawn on a background of their own. screen_frame.c
sets `s->dialog` around the overlays; daw_screen_put / put_cut turn a cell
on the terminal's background into RGB on `dialog_bg` (the groove a step
lighter, as the popup menu has had: kitty leaves a cell on the
terminal's own colour clear), its default fg the look's text, red and
yellow the meters'. daw_screen_look_drawn is the look and kitty alone;
the popup menu takes its background from `dialog_bg`. The freeze dialog
wasn't in the flags and had the wells through it; it's fixed with the
rest.

Checked in a private headless sway on a copy of one of the user's
projects (null driver, scratch home): ctrl+alt+E and ? in kitty, File >
Export audio... in `--window` (ctui-wm's vptr clicking): the look stays
around the dialog, the wells stop at its edges, the help hides the knob
and fader under it. Screens: text the same (bar a load reading), styles
differ only inside the dialogs (every cell compared: their background
#171717, the default fg #dcdcdc).

## Session 144: the automation lane's chooser (2026-12-04)

The user's ask, from use: a menu to change the lane a track shows; on FL
imports with several lanes on a track most parameters couldn't be found
(shift+E alone cycled them, and a click on the lane's name in the header
fell through to the track's input dialog).

Built: src/ui/screen/auto_menu.c, opened by alt+E, a click on the lane's
name in the header (automation mode), or the header's menu ("Choose its
automation lane..."). On top the lanes with points by their full name
("Synth: cutoff"; a submenu of them past half a screen); then the Mixer and
each device of the track as a submenu of its parameters, those with points
first and marked ●, the one shown checked; a long plugin's in runs that fit
the screen ("attack … cutoff", ctui's popmenu doesn't scroll). Picking one
with no lane makes it empty (Enter adds points). The list is envelope.c's
daw_ui_env_targets (headless, tests/ui_test.c's test_env_targets): the
mixer's volume, pan and a send per return, the devices in chain order
(racks' insides after them, hidden parameters only with points), lanes on
a device elsewhere last as a group of their own. Not tried on the user's
FL projects here: theirs to try.

## Session 143: w1-w2 committed, project info (2026-12-04)

w1 and w2 committed (ctui's src/win/ first, the pointer bumped; `make
check` and `make WIN=1 test` passed). The user's ask: FL's project info
window, the common tags, maybe the start of a library by tags; and
ctui-files' index for it. Planned (notes/roadmap.md "Project info", "The
library by tags": the user's places hold 21 816 audio files in 950
folders, ~60 ms to walk warm; ctui-files' f6 index is built, only
json-cache-engine.md's SIMD pass isn't). ctui-wm's CLAUDE.md:76, PLAN.md's
old f2 entry and json-cache-engine.md still call f6 unbuilt: left for a
session there.

Project info built (notes/daw.md "Project info built"): model.h's
DAW_INFO (title, artist, album, genre, year, track, comment, copyright,
url), project.json's "info"; File > Project info... (src/ui/projinfo.c,
screen/info_view.c: UTF-8 typed, each field an undo step); an export's
tags through sf_set_string (WAV's LIST/INFO, FLAC's Vorbis comments, a
stem's title its track's name, "ctui-daw VERSION" the software);
`ctui-daw info SONG [KEY=VALUE...]`, `export --tag`; .dawproject's
metadata.xml; FL's events 194 / 207 / 206 / 197 / 195 / 198 (the ids
checked on 400 of the user's .flp: 2 titles, 2 genres, 2 authors, 1 URL,
1 plain comment, 30 RTF comments all empty). FL ends a comment's lines
with CR alone. Of the user's FL projects with info, three came across
whole (the plain comment's 25 line ends kept).

## Session 142: w1 and w2, Windows' platform layer and window (2026-12-03)

The user's calls: the UCRT results don't block the port (they decide only
whether the engine needs libm functions of its own), so the VM kit first
and the w items meanwhile; the VM has CPU passthrough (a 5800X as it is).

w1 (notes/roadmap.md "w1 built"): src/os/ is the platform layer, every
call site moved onto it; the codecs cross-built by tools/win-deps.sh (hashes
pinned); `make WIN=1 test` runs 54 suites under wine, all passing, Linux's
58 unchanged. Found on the way: Windows' rename refuses to replace, its
stat has no inode and whole-second mtimes, mingw's opendir stops at
MAX_PATH (pack_test's deep folders: the layer's own, with `\\?\` past 248),
winpthreads' clock_nanosleep ignores TIMER_ABSTIME on CLOCK_MONOTONIC (the
null driver spun: a waitable timer now), a crash under wine waits in
winedbg unless it's turned off, wine prints its totals with `\r`.

The kit: `tools/winbits.py kit` (libm's 25 functions, and ctui-daw.exe
rendering seven of the user's projects, each render's data chunk hashed:
a float WAV's PEAK chunk holds the time). Under wine 7 of 7 the same bits as
here, once both sides play without plugins (with them here and none there,
nearly every sample differed).

w2 (notes/roadmap.md "w2 built"): ctui's window host on Win32 (ctui's
src/win/, behind wl.h's calls; the core loop's wait on Windows' messages and
handles; term, gfx and drawn building with no terminal), present.c's Win32
surface, Vulkan's headers and import library from win-deps. The screen in
ctui-daw.exe: its own window by default, the null driver, Windows' fonts for
the missing glyphs; cli_screen.c holds the screen's command now (both
platforms), cli_win.c only play and latency. tools/win-screen.sh drives it
under wine on a private X server (sway's: river's window manager showed
nothing without a zone; grim, as XWayland's root is empty) with
tools/winsend.c's SendInput: the screen as on Linux, keys, `?`, a menu
click, the frame's close, 0 % idle. tools/screens.py same (menus, bandslp,
intotrack vary between runs on HEAD too). `make check` passes against
../ctui; ctui's own 40 suites pass.

## Session 141: w0, Windows measured (2026-12-02)

Windows (v0.3) begun with w0's measure (notes/roadmap.md "w0 measured").
The system's clang targeting x86_64-w64-mingw32 over the mingw-w64
packages already installed builds and links (UCRT); llvm-mingw isn't
needed. Every source checked `-fsyntax-only` with the POSIX headers
stubbed: 291 of 340 build as they are (all of src/engine/ but pool.c, all
of c-µdsp); the other 49 want files' calls (`st_mtim`, two-argument mkdir,
O_CLOEXEC, realpath...), aligned memory (UCRT has no aligned_alloc, and
`_aligned_malloc` needs its own free), processes, pipes and shared memory,
and from ctui json's locale and core/io.h's fd_set. mingw's sys/stat.h
declares `dup` (clashing with edit.c's and model.c's static one) and
windows.h's names clash with ours: the platform layer keeps it in its .c
files.

With a throwaway shim (scratch, not kept) and the codecs and the realtime
guard stubbed, 45 of 58 suites link and run under wine: 33 pass whole, the
other 12 fail only where the shim stubs (codecs, the guard, `rm -rf`
cleanups); utrk's goldens pass. Wine's libm against glibc's, a million
inputs each: exp, log, pow, expf, logf, powf agree all but never-to-rarely;
sin, cos, tan, atan, log10 and the float sin / cos differ by an ulp on
1-4 % of inputs, hypot on 14 %. Still 10 of 11 of the user's projects
rendered 60 s on both the same bits (the 11th's .flac wasn't decoded: the
stub) -- the doubles' ulp doesn't survive the floats. Microsoft's own UCRT
is still unmeasured: the next step, on the user's VM.

## Session 140: the frame finished, v0.2.0-beta out (2026-12-02)

The user's calls: the frame checked by hand on their compositor (minimize,
maximize, close from its buttons); the hardware checks stay open for a few
days and Windows (v0.3) doesn't wait on them; the dirt deferred past v0.2.
The frame worked but looked "the normal" one for the WM: the user wanted it
"slightly cooler", in the app's style, showing something of the DAW's. Of
three ways offered (a status in the middle, the transport moved up into it,
accents alone) the user took the status.

Built: the header bar's title is the transport's state (▶ in the accent, ●
recording in red, ■), bar.beat, the tempo (whole: no decimals) and the
project's name with its dot; when that won't fit uncut, the name alone. A
load meter before the buttons (winframe.c lays it out: 9 cells, a cell's gap,
left out unless a title's least still fits): the look's LEDs over 4 cells,
else ▂▃▅▇ lit in the accent (red from 75 %), the percentage after it red once
there are xruns. The buttons are the look's caption chips (95's minimize /
maximize / restore / close glyphs, close tinted red under the pointer), the
old glyphs as text. The transport row leaves out its copy of the name when
framed. The bar widget has its own drawn-under list (the screen's is begun
and ended inside the screen's render). ui_test's winframe checks the meter's
layout; tools/screens.py same (the text tier has no window: the frame isn't
in its cases), bar a load reading's jitter.

The user's screenshot showed ctui-wm's frame, not ours: `-w` took ctui-host
over the link whenever it ran, and on the user's desktop it always does (the
earlier "confirmed" was ctui-wm's buttons too). The user's call: `-w` opens
our own window first, ctui-host's when it can't (not built, or none to be
had); `--ctui-host` the old order (notes/daw.md, "Reversed 2026-12-02").

Also found in ctui.log: 11873 lines of "the engine is busy" in one run --
the engine's command ring full, every reinstall refused. The likeliest
per-tick caller is on_tick's latency check: a plan whose device latency
moved asks for a reinstall each tick, and while installs fail the latest
plan (still moved) never changes. Why the engine stopped taking commands
isn't in the log (no times, nothing else around it). daw_screen_fail now
logs a repeated failure once, then its count when it changes.

The user's look at our window: black where kitty's gray was, two glyphs
missing before the tempo (♩ ↺), the tempo twice. ctui-host asks kitty for
its theme and draws what JetBrains Mono lacks from fontconfig's fonts; our
window (ctui's CTUI_HOST) did neither. Of the UI's literals 15 glyphs
aren't in the font (↺ ∿ ▣ ▤ ▦ ▬ ★ ♩ ♪ ♫ ⚿ ✎ ✥ ❄ ⧉). Now: io/kitty.c asks
`kitty +runpy` for color0-15, foreground and background (ctui-wm's script;
51 ms, background #161616 here) into ctui_host_set_palette / _set_default;
ui/screen/glyphs.c finds a font with the codepoint through fontconfig
(glyf only: ctui's ttf.h reads no CFF) and draws it with ttf.h, shrunk to
fit the cell -- all 15 drawn here, checked with a scratch harness. ctui
gets ctui_host_set_glyph_fn() (host.h's passthrough to vk.h's), so the
build needs ctui's commit; fontconfig joins the window's packages. The
header's title drops the tempo (the transport row keeps it: it's dragged
there).

Last of the frame (the user's): a line under the header bar (the look's
solid box edge along the row's bottom, under the chips; none as text), and
the buttons at the left in macOS's and ctui-wm's order -- close, minimize,
maximize -- the app's name and the menus after them (menubar.c's columns
offset by winframe.h's DAW_UI_FRAME_LEFT when framed), the meter at the
row's end.

Released: ctui's ctui_host_set_glyph_fn committed and pushed (872a5e9, its
two frame commits before it went up with it), vendor/ctui bumped, and v0.2
called (the user's): v0.2.0-beta, as v0.1 was -- src/version.h, the README,
the man page (-w's order, --ctui-host), CHANGELOG.md's 0.2.0-beta section
(the MIDI update's features weren't in Unreleased: written from the commits
since v0.1.0-beta), PLAN.md on to Windows with the hardware checks kept open;
tagged, pushed, released with `make dist`'s tarball as a pre-release.

## Session 139: RPN / NRPN lanes (2026-12-01)

Of session 138's two items left for the user's call, the user took RPN /
NRPN lanes for v0.2 and left a MIDI file's key changes for after it. The
user does change keys; FL projects imported so far do it by pitching a
pattern down, so no key change ever showed in an import.

Built (notes/daw.md "RPN / NRPN lanes built"): a lane's number 16 bits
through the model, the file ("rpn", "nrpn"), the score, capture and the
MIDI file writer; midi.c's daw_midi_param_in puts CC 101 / 100 / 99 / 98
and the data entry (6, 38) together, for live input (per port and
channel) and the MIDI file reader; out, the number every time, then the
data entry, and a CC 6 / 38 / 96 / 97 of its own after the null RPN; the
roll's "CC, RPN or NRPN number..." (`nrpn 9:82`, `cc14 1` too), the
lanes named and their values as the data entry's MSB (":LSB" when it has
one).

Tests: lanes_test's test_params (two NRPNs alike in their low byte kept
apart, played, saved, read back); midiout_test's test_params_in (the
assembler; an NRPN sent reads back as itself; CC 6 alone after the null
RPN); record_test's engine take (NRPN 9:82 played as 99, 98, 6, 38: its
MSB then its whole value, the number's CCs not recorded); smfout_test's
song (an NRPN ramp, RPN 0 and a CC 6 lane: the same score read back,
none of the number's CCs as lanes); roll_test (names, values, typed
lanes). screens case rolllane: a step typing `nrpn 9:82` (read: its lane,
a point 8 MSBs up); rollexpr / rollsysex differ by the menu's wider last
item (read); the rest same (eight first differed while the fuzzer ran
beside them; same on a quiet rerun). `tools/fuzz.py smf` 180 s (10103 ->
10820), `all --replay` clean. `make check`: 58 suites, 7334 passed;
lint's one new finding (a %u given an int) fixed, then clean.

## Session 138: v0.2's small leftovers -- the window's close and title, hardware freezes, MIDI in, 14-bit lanes, MPE's bend range (2026-11-30)

The user asked for small things to fold into v0.2 and took the list of
nine from PLAN.md's leftovers. By hand (the user's): MIDI out from clips
to two synths at once, on time and in step; the TD-3's slide on held
notes (it plays them legato, monophonic); SysEx and CC lanes not tried
yet.

Done (notes/daw.md "Session 138's small items"): the compositor's close
asks as quit does (ctui: ctui_host_ask_close, CTUI_CLOSE_EVENT; present_test
45 -> 50 checks, sway's `kill` asked twice and refused, then the loop's
end unasked); the window's title the project's, a dot while unsaved
(checked in a private headless sway: "new project - ctui-daw" in its tree,
a clean project quitting on `kill`; the unsaved path is quit's own, not
driven there: no keyboard into the headless window); a track sending to
hardware refuses to freeze, a bounce of one says so; an armed MIDI track
asks for the small quantum; a ninth input port's track says it's unheard;
MIDI files' 14-bit pairs read back as one lane; the MPE zone's bend range
picked after the zone.

Two of the nine weren't small: RPN / NRPN lanes from a MIDI file (no such
lane kind; a lane's number is 8 bits throughout) and a file's key changes
past the first (one key a song). Both left in PLAN.md for the user's
call. CC 64 reading back as the pedal stays: live input does the same.

Tests: midiout_test's test_track_hardware, ui_test's ninth port,
smfout_test's 14-bit lane (fails without the reader's change), the
screens case midiin's bend range step. `tools/fuzz.py smf` 240 s (9510 ->
10103), `all --replay` clean. `make CTUI_DIR=../ctui check` clean: 58
suites, 7319 passed; lint 0 new. tools/screens.py: midiin differs by the
new step (read), intotrack by the load figure, the rest same. ctui's
change sits uncommitted in ../ctui; vendor/ctui needs its commit and a
bump before ctui-daw's.

## Session 137: the frame into v0.2, Windows planned for v0.3, g4 built (2026-11-30)

The user's two wishes for after the MIDI update: a window frame of
ctui-daw's own, and Windows. Looked at what Windows touches (vector
extensions in ~30 files: clang, never MSVC; the engine's only OS calls in
pool.c; libm in ~100 places the goldens may feel; PipeWire, the
terminal, posix_spawn / socketpair / eventfd / mmap / dlopen in io and
vst3). The user's calls: the frame in v0.2, Windows as v0.3, windowed
only, ASIO with WASAPI, a build to their Windows VM last
(notes/roadmap.md "The frame", "Windows"; notes/daw.md).

Then g4a-g4c (notes/daw.md "g4 built"): the frame needed no ctui-wm
change once ctui-daw opens its own window through ctui's CTUI_HOST.
ctui got the edges and a caption callback (Win32's WM_NCHITTEST asks
the same question, for w2); present_test 35 -> 45 checks with a virtual
pointer in its headless sway. ctui-daw links the window where its
dependencies are and draws the header bar on the menu row. In a
headless sway: a title drag moved the window by +200,+100, a corner drag
resized it by -300,-200, close lit red and quit.

The first try had the buttons dead while the Projects list was open (a
modal blocks the bar): they work over anything now.

ctui committed (a17e489) and vendor/ctui bumped. `make check`: ASan's
bridge_test once missed the helper's second text answer (passed 3 of 3
alone, under load only); the other stages clean.
tools/screens.py: same, but rackmod's red modulation marker moves
between runs (styles only, two rows). `make test` 58 suites, 7312
passed; lint clean.

## Session 136: small items -- ranges, library, MIDI files' key, SysEx shown, returns' output (2026-11-30)

Session 135's m8b committed (2a808a9). Then three of the plan's small
items and a sweep of its stale entries:

- Bar ranges: `export --range A-B` took B as the end's bar start, `play
  --loop A-B` took B in. The user's call: inclusive for both
  (cli_play.c's daw_cli_bar_range, used by the audio and MIDI exports and
  play); `A-A` a bar for both (play refused it). Checked by hand on a beta
  corpus project at 140 BPM: 1-1 and 3-3 1.714 s, 1-2 3.429 s.
- `ctui-daw library` without a ROOT reads config's "projects", as the
  screen does (daw_screen_projects_root moved from screen_internal.h to
  screen.h). Checked with a scratch XDG_CONFIG_HOME: 35 projects read; none
  configured, ~/Music/ctui-daw as before.
- MIDI files' key: the first key signature becomes the song's key (major
  or minor; a later change counted in the report); out, a Major or Minor
  key as a key signature at 0 (other scales none), sharps -5 .. 6.
  Into the song from the browser takes no key, as it takes no tempo.
- PLAN.md's oldest leftovers checked against the code: offset-0 events,
  the control port, duplex, tails, tempo ramps / count-in / punch, the
  roll's CC lanes, the one recording track, All Channels gone (done since);
  the delay's maximum 4 s now.

Tests: smfout_test's test_key (24 keys round trip, Dorian writes none and
reads none; a hand-made file's G major after C minor: the first kept,
said). `tools/fuzz.py smf` 180 s (8359 -> 9510), `all --replay` clean.
CHANGELOG.md has an Unreleased section now (the range is a change a script
notices). Committed (a032906; make check's suites clean, its lint's
clang-format caught the test's byte table, formatted, lint clean).

Then the rest of the small list:

- bridge_test's flaky text (sessions 87, 92, the beta): the product's
  right (a slow text comes a frame later); the test asked for it in one
  frame's wait. It asks frame by frame now (up to 2 s), as its own "going
  on" check did. The SAN stage side by side 3 of 3 clean. (Twelve copies
  of bridge_test at once failed earlier, at the scan's 5 s: not this.)
- SysEx on the Arrangement's clips: a ◆ each on the title row, the cell's
  own colours; the cursor's mark, drawn only over blank cells, colours a ◆
  under it (it had hidden the cursor).
- Recording: controllers or SysEx with no note make the clip a note would
  (record.c's kept_in); a note's expression alone makes none.
- A return's output: `→ Master` / `→ Group` in its header's second row
  (the input's place) and on its strip in its own send's row (a return
  never sends to itself), from mixer.c's daw_mix_out_label.
- shift+Enter on a MIDI file in the browser: imported as a project of its
  own (screen_file.c's import job, a third kind: no work folder, its
  warnings the import.txt) and opened; the unsaved-changes ask shared
  with .dawproject's (browser_view.c's import_open).

Tests: record_test (a CC alone, a SysEx alone, outside a punch, an
expression alone); ui_test (the output's label). screens.py: rollsysex
(the ◆s), returns and retinto (the output), midifile (a step more: the
project opened, its report line), the rest same but bandslp's load % and
rackmod (once in two runs): timing.

## Session 135: m7 e5b-e5c, MPE out, in files and to plugins; m8, plugins' MIDI (2026-11-30)

Session 134's e5a committed (ea5ad17; its make check clean, a comment in
ui/inputs.h put back over its declaration). e5b's MIDI Out calls mine
(notes/daw.md "m7 e5b: the MIDI Out's calls"): three knobs, a note a
channel the one free longest, start values before the on, the
configuration on change. Built (notes/daw.md "m7 e5b built"): the sender's
zone (engine/midisend.c), the MIDI file's writer and reader, .dawproject's
note Points. Found on the way: a read note's curve held its first change
from its start -- now each starts at its channel's values. And a chord's
copies share their source's id: an off by id alone ended the wrong copy,
an expression bent only the first -- offs now by id and pitch,
expressions onto every note of the id. The MIDI Out's
knobs in their own column on the panel (groups) wrote over the port's name
on its edge: left in parameter order instead.

Tests: midiout_test's test_mpe (the configuration's bytes, each note's
channel and start, the master's CC, a channel reused at rest, a choke and
the zone off, a chord's two copies of one id each bent and each ended on
its own channel) and test_engine_mpe (rt_guard: a clip's pitch curve rising
to +12 on channel 2, its timbre before its on); smfout_test's test_mpe
(the configuration, channels, read back, written again the same bytes);
smf_test's test_mpe (a format 0 upper zone of 3, bend 24, poly pressure, a
channel outside it); dawproject_test's test_expressions. screens.py:
midiout the three knobs and a step turning mpe to lower; menus flickers
(a highlight's timing: same, differs, same on three runs). Fuzzed smf and
dawproject 3 minutes each, every corpus replayed:
clean. make check clean (bridge_test's quick-text frame failed once under
TSan while the fuzzer loaded the machine; three runs alone clean). Lint
found two unsequenced `n++` in an initializer (smf_build.c, smf_write.c).

e5b committed (c71a4eb), then e5c's calls (notes/daw.md "m7 e5c: the
calls"), the user's picks the recommended ones: both kinds (VST3 note
expressions, else MPE over JUCE's per-channel MIDI mapping), asked by the
helper at load. Built (notes/daw.md "m7 e5c built"): the bridge's
expressions (version 4), the helper's DAW_VST3_NX, the suites' plugin's
note expressions and its $DAW_TEST_PLUGIN_MPE variant. Found on the way:
Surge XT, expected to take note expressions, is JUCE's and lists none; it
took the channels' way, its bend range its own 2 (+12 of 48 came out a
half semitone: 134.6 Hz for 130.8) -- so the real-plugin check is a +48
curve against notes +2 by frequency, Surge's drift ruling a null out.

Tests: bridge_test's test_sine_expr (tuning and pressure by id through
the helper, to the bit; another id's to none) and test_sine_channels (a
note's bend and aftertouch on its own channel, to the bit; a plain note
on 1); vst3_test's test_lists (a chord of one id: two noteIds, poly
pressure and tuning each, the timbre dropped, the off its own; values
clamped; none taken: no ids). tools/plugin_null.py: Surge XT's +48 curve
at 147.5 Hz as its notes +2, 130.0 plain.
make check clean (after make format on the suites' plugin), make test-x,
make test-wine and tools/plugin_null.py (40 checks) clean.

e5c committed (7db7ca3), then m8's calls (notes/daw.md "m8: the
calls"), the user's picks the recommended ones: in first, then out; a
plugin's output down its chain; a program change its program parameter.
m8a (notes/daw.md "m8a built"): the bridge's events (version 5) carry poly
pressure and SysEx beside the expressions, a program change the program
parameter's change; the helper sends them as VST3's. The clips' CCs, bend
and channel pressure were already a plugin's through IMidiMapping.

Tests: bridge_test's test_sine_midi (the program parameter found; a SysEx
at 50 and a poly pressure at 150, a program change halving the next block,
to the bit); the sine's parameters 6 now (bridge_test, vst3_test; ASan
caught bridge_test's and plugins_test's arrays of the sine's values still
5 long). Lint caught the SysEx bound off by one (an id of the pool's size
read past it). make check, test-x and test-wine clean.

m8a committed (7e87e82), then m8b (notes/daw.md "m8b built"): the scan
(version 3) records a class's event outputs; a note effect (MIDI in and
out, no audio out) is a MIDI effect, its notes through the bridge's answer
(version 6) passed down its chain, checked, ended when it stops answering;
the Plugins place's MIDI Effects; `ctui-daw plugins` names them, --try
counts the notes sent on. Found on the way: m8a's sixth sine parameter
left tools/screens.c's plugins case waiting on "Test Sine: 5 parameters"
(fixed); HEAD's screens build filed the new Test Fifth among the effects
and picked it in the gain's place -- the diff read, the new dump right.

Tests: bridge_test's test_fifth (60 and 67 passed on at their offsets;
the fifth ahead of the sine renders as the sine playing 67, to the bit);
vst3_test's check of the bundle's three classes (the fifth a note effect,
the others not); ui_test's MIDI Effects kind. `ctui-daw plugins --try
"ctui-daw Test Fifth"`: 4 notes sent on. screens.py: plugins (MIDI
Effects listed; the gain picked again), menus flickering as before. make
check, test-x and test-wine clean.

## Session 134: m6b, MIDI files out; m7 e1-e5a, MPE played, drawn and recorded (2026-11-29)

m6b's calls (notes/daw.md "m6b: the calls"), the user's picks the
recommended ones: a track's channel is its MIDI Out's or External
Instrument's, else its MIDI input's, else 1; the clips as written (muted
clips out, mute and solo not looked at, MIDI effects not applied but
named); automation only where a learned CC drives the parameter. m6b
(notes/daw.md "m6b built"): import/smf/smf_write.c writes format 1 at 960:
the conductor (tempos, meters, a ramp's steps, markers), a track a MIDI
track (notes, the clips' lanes walked as the score plays them, SysEx,
learned automation as CCs), what's left out said. `ctui-daw export SONG
OUT.mid [--range]`, File > Export MIDI... (the song or the loop) and a
MIDI clip's menu's Export MIDI... (ui/screen/midiexport_view.c's box)
write it. Read back through m6a the score is the same event for event.
Found on the way, by the fuzzer: a gap past 2^28 ticks written as a
five-byte delta (split now); an End of Track past the reader's limit;
m6a's on at a track's last tick left outside its clip; m6a's tick limit
counted in the file's ticks, not ours.

Tests: smfout_test (new, 15): the song (format 1, 960, the channels --
the MIDI Out's 3, the input's 5 --, the conductor's tempo, meters and
marker, an off before an on, what's left out said, read back the same
score, tempo map and marker), a ramp (each step's tempo to 2e-6, read
back within a frame a point), learned automation (CC 20 on channel 2, 0
then 127; half the range: 127 past it; the unlearned lane said), bars 2-3
(three notes, the lane's value at the start, the marker at 0), one clip
(from 0, named, its MIDI effects said), an audio clip and an empty song
refused, a note 401596350 ticks in read back there. smf_test (26): an on
as a track's last event inside its clip; a file past the most in
DAW_PPQN cut there. Fuzzed: `smf` 3 + 3 + 4 + 4 minutes (8002 inputs; the
crashes above, then clean); `all --replay` clean. screens.py: a new case,
midiexport (the box from File, exported; a clip's, its bars, exported);
menus, select and cliplook show the menus' new items; starter and
bandslp their load meters; the rest same. make check clean. No golden
moved.

m6b committed (b01fef9), then m7's calls (notes/daw.md "m7: the calls"),
the user's picks the recommended ones: e1-e3 first (heard before edited), a
note's pitch always bending its voice with pressure and timbre routed (the
Synth's matrix, the others a fixed pair), the MIDI effects carrying
expression. e1-e3 (notes/daw.md "m7 e1-e3 built"): a note's curves in the
clip (by a key of the clip's own, copied with the note, saved as "expr"),
the score's DAW_EV_EXPR events after the notes at a frame and chased for
held notes, note ids carried through every MIDI effect, a DAW_SPLIT hook,
and the four built-ins voicing them (instruments/voice_expr.h). Found on
the way: the Synth's source knobs stopped at 7, so the two new sources
would have been clamped away (a test setting the parameter directly hid
it; the test goes through the clamp now).

Tests: noteex_test (new, 15): keys made once, kept by key, dimension and
tick, a jump's two, values clamped and along a segment, copies into their
own clip and another (their own curves), pruned; saved and read back the
same, a skipped note not shifting the rest, none written with none; a clip
copied, a split's second half, the roll's duplicate and a move keeping
them, undone to the byte. mpe_test (new, 15): the score's 33 pitch values
rising on the grid and the timbre once, after the on, none past the off; a
chase halfway (no lane's, the note's own); rendered and played (rt_guard)
to the instrument by id; a chord's copies and an arpeggio's steps the
source's id; Synth, FM, Sampler and Granular each a +12 curve as the
channel's bend of +12 to the bit, full pressure twice the level (the
Synth's through its matrix), the Sampler's timbre opening its filter.
screens.py (devices, modulation, lfo, roll, midifx, arp): same. make check
clean. No golden moved.

e1-e3 committed (0124f6c), then e4 on calls of mine (the user said to
continue; notes/daw.md "m7 e4: the calls"): the roll's Note pitch, Note
pressure and Note timbre lanes, a controller lane's keys and mouse on one
note's curve (the one selected alone, else the cursor's; an edit selects
it), drawn along the note, the pitch +-12 across (+-48 past 12), a note
with curves marked `~`; the roll's clipboard a clip of its own so the
curves go with copied notes, and a deleted note's pruned. Found on the
way: with no note under it, the lane's Enter fell through to the notes'
and made one (its edit keys are kept now); the help line first written
was too wide for the help's two columns (ui_test caught it).

Tests: roll_test's test_expr (new, 13): the lane's note (alone selected,
else the cursor's), an empty curve at rest, a curve stored from the clip's
ticks kept to the note, undone and redone to the byte, +12 the top and +-48
once past 12, a pressure's text, the lanes listed by dimension, copied and
pasted with both curves, a deleted note's curves gone and back on undo;
test_band and test_lanes moved to the new clipboard and menu. screens.py:
rollexpr (new; no note, then a note's two points), rolllane and rollsysex
the menu's three new entries only, roll and rollband same. make check
clean.

e4 committed (14226ce), then e5's calls (notes/daw.md "m7 e5: the
calls"), the user's picks the recommended ones: in, then out and files,
then plugins; MPE a setting of a track's input (the controller's RPN 6 / 0
setting it too); takes thinned; MIDI files' MPE written where there are
curves and read where the file says so. e5a (notes/daw.md "m7 e5a
built"): the listener's zone and bend range, a note channel's bend,
pressure and CC 74 the notes' expressions there (what came before an on
its start), recorded with their note's pitch and put onto the take's
notes, thinned; the input picker's two zones; the configuration picked
out of the events seen. Found on the way: thinning through a scaled
envelope gave 12.000001 back for 12 -- the points left are kept as they
were now.

Tests: mpe_test's test_live (rt_guard: a lower zone's values before an on,
+24 and 0.7 on the first note, -12 on the second's alone, the master's
bend the track's, the take's curves, one undo), test_thin (282 points to
3, a pressure at rest none), test_config (RPN 6 and 0 read, onto a track
once, a zone off, saved and read back). screens.py: midiin the picker's
zones and "· MPE" (a step added), inputs, midirec, record, takes and
midiout same.

## Session 133: m5c, SysEx in clips; m6a, MIDI files in (2026-11-28..29)

m5c (notes/daw.md "m5c built"), on m5's calls (session 132): a lane of
markers in clips, recorded, played, saved, no byte editor. A MIDI clip
holds SysEx messages at ticks, their bytes beside them in the clip, so undo,
copies, splits and trims treat them as they treat the notes. The score
sends each at its frame to the track's MIDI Outs and instruments; a locate
doesn't send one again (they aren't a value the chase holds). The file
writes a clip's as [tick, hex]. Played into a recording MIDI track, a SysEx
goes into the capture (its bytes copied on the realtime thread into room
made with the notes) and from there into the clip under it. The roll's
panel has a SysEx lane: markers labelled by maker and length, the bytes
under the cursor, Enter's menu of the SysEx folder's .syx files put in at
the cursor (spaced as the librarian would send them: DIN's rate and the
gap), moved, deleted, dragged; the browser's send box puts a .syx in with c.
Found on the way: a move back past one message compared the message with
itself going forward (clipsx_test caught it).

Tests: clipsx_test (new, 32): the model (by tick, bytes packed, moves either
way, refused ones, copy, cut), the score (frames, the pool, past the clip's
end, no chase, muted), the file (round trip to the byte, broken ones
skipped, lowercase read, none written when none), the edits (a split's
halves, a trimmed start's hidden one not played, undone to the byte), the
engine recording one under rt_guard and the take putting it in (one undo),
the roll's spacing, labels, lanes and moves. midiout_test (84): a clip's
SysEx out on the MIDI Out's slot at its start, held back, before the note
there, not again after a locate, under rt_guard. ui_test (796): the
folder's files by name. roll_test: the menu's order. screens.py: a new
case, rollsysex (the menu's SysEx, Enter's files, put in, moved, deleted,
undone twice); rolllane shows the menu's new item, sysex the send box's c;
rackmod its LFO dot (the known flake); the rest same. make check clean. No
golden moved.

m5c committed (eb8b83f), then m6's calls (notes/daw.md "m6: the calls"),
the user's picks the recommended ones: a Synth on each imported track, a
.mid from the browser into the song (its beats kept), export in three places
(m6b), one clip a track. m6a (notes/daw.md "m6a built"): the reader and the
project made of a file, through SONG, `ctui-daw import` and the browser.
Found on the way: the browser's Enter returned "not a file" for a kind it
didn't list (the screen case caught it); a chunk cut short counted twice.

Tests: smf_test (new, 24): the reader (refused kinds, running status across
a meta, an on at 0, packets joined, an escape and a stray byte skipped, cut
short, ticks rounded, SMPTE), the project (an exact tempo, 3/4, a marker,
the conductor no track, channels merged and said, first on first off, held
lanes, a 3/4 bar's clip; format 0 a track a channel, the pedal, all notes
off, poly pressure said), tests/data/smf/song.mid against its golden summary
(song.txt: division 384 rounding, a tempo of 428571 us, 7/8, a retrigger, the
pedal, CC 123, SysEx in packets, a UTF-8 name) and saved and read back the
same, and into a song (two tracks new at bar 2, the song's tempo kept; one
track onto the selected with a Synth; undone to the byte). Fuzzed: `smf` 3
minutes (5276 inputs); `all --replay` clean. screens.py: a new case,
midifile (song.mid from the browser into the song, undone); the rest same.
make check clean. No golden moved.

## Session 132: m3, MIDI in per track; m5a-b, SysEx on the wire and the librarian (2026-11-28)

m3 (notes/daw.md "m3: the calls", "m3 built"). The user picked the
recommended options: armed tracks hear their input, several at once,
and so do tracks on Monitor In; with no MIDI track armed, the selected one
does. A new track takes All ins. Each armed track records its own take.
The computer keyboard is a port of its own. Each MIDI track has an input
now: a port (or All ins, the computer keyboard, none) and a channel
(or all). ctrl+shift+I picks the port, then the channel.
Monitoring works on MIDI tracks too: Off records without playing. The
driver tags every event with the port it came on. PipeWire's MIDI-in filter
has a port for each of 8 named slots beside the catch-all one, and moves a
source's link when the patch names it. The engine's live notes are a pool
keyed by port, channel and pitch, so one keyboard can play two tracks
(each note its own id), and two keyboards the same pitch. The pedal and
All Notes Off act per port and channel. The capture has a MIDI lane per
recording track.
Found on the way: a MIDI track's arm was saved but never loaded back.
A note off from a source whose slot moved under a held key would have
left the note stuck. An off that matches no note from its own port now
ends the channel's pitch from any port. plan_test's "a MIDI track on In,
unarmed: not monitored" was the old meaning, and now says monitored.

Tests: live_test (26): a port's note to the track taking it alone, port 2's
channel 3 to both tracks, another channel not, the keyboard-only and
record-only listeners silent, the pedal of another channel holding
nothing and its own to its release, one pitch from two ports a note each,
CC 123 per port and channel, an off from a moved port, all under
rt_guard. record_test: two tracks recording from two ports, each lane
what its track heard, the keyboard's on its track, each take its own
notes. ui_test: the slots (one port shared), who listens (nothing armed:
the selected; armed and In; Off record-only; an audio track armed: the
selected plays, unrecorded; No input nothing), who records, the labels.
project_test: the round trip, the defaults saying nothing. driver_test
(`make test-pw`, PipeWire 1.6): the test keyboard among the sources, its
notes on slot 0, then on 3 once named, then on 0 again. screens.py: a
new case, midiin (the picker, the channel, armed, In). Every other case
differs only in a MIDI track's second row ("● Auto All ins"; the
monitoring shown), and bandslp and intotrack in their load meters (0 %
against 1 %). make check clean, make test-pw clean. No golden moved.
Not tried on the user's hardware yet.

m3 committed (f89d37d), then m5's calls, the user's picks the recommended
ones: a gap between messages sent (20 ms, set), a box to receive a dump
into, a lane of markers in clips (m5c, next). m5a (notes/daw.md "m5a
built"): SysEx decoded on the way in -- a port's own assembly across
buffers, UMP's 7-bit packets -- and sent out, a long one a piece a cycle
(254 bytes: whole packets), the port's other messages after its end and
the clock between its pieces. A SysEx played into an armed MIDI track goes
on to its MIDI Out. m5b (notes/daw.md "m5b built"): .syx files read and
written. The engine sends a file's messages one at a time with the gap
after each one's end, and keeps what comes in for the UI. Edit > SysEx...
receives a dump into ~/Documents/ctui-daw/SysEx; a .syx in the browser opens
the send box; `ctui-daw sysex ports / send / receive` does the same without
a project.
Found on the way: midisend's put() filled a message field by field into a
malloc'd list, so the new SysEx pointer kept garbage and every note looked
like a SysEx (midiout_test caught it). PipeWire 1.6's own conversion of a
raw-MIDI port to a UMP one doesn't carry a SysEx across buffers. That is
outside us: a source sending UMP, or bytes whole, comes through. m3 never
put `midi_in` or a MIDI track's `monitor` into formats.md; they're there now.

Tests: midi_test (27): bytes across buffers, a clock byte inside, cut short
by a note, past 64 KB, no room; UMP start / continue / end and back; the
plain decoder skipping as before; .syx parsing (junk skipped, broken
dropped, makers) and a file's round trip. midiout_test (81): a SysEx in to
a MIDI Out, out whole before the note at its frame; 1000 bytes in four
pieces, the note after its end, the clock between; the librarian's three
messages a gap after each one's end, straight out, done; cancelled after
one; what comes in kept with its port; all under rt_guard. ui_test: the
dump, the folder, the names. driver_test (`make test-pw`, PipeWire 1.6, 40):
the test keyboard's SysEx whole in our cycle; one whole and one in two
pieces reaching the test synth as they were. Fuzzed: `midi` 3 minutes
(9079 inputs), `syx` 3 minutes (786), both replayed clean. screens.py: a
new case, sysex (the receive box, patch.syx sent from the browser with its
gap up); midiout and select show Edit's new item; intotrack's load meter
(timing); every other case the same. make check clean. No golden moved.
Not tried on the user's hardware yet.

## Session 131: m4b, the MIDI clock; m4c, the External Instrument (2026-11-28)

The clock out (notes/daw.md "m4b built"). 24 clocks a quarter note on the
tempo map while the transport rolls, held back as the MIDI Outs' notes
are, so a hardware sequencer is in time with what's heard. Each port it
goes to starts on a sixteenth: a start at the song's beginning, otherwise
the song position and a continue. A locate or the loop's wrap sends a
stop, then the next sixteenth's position. Stop sends a stop. The ports
are set in Edit > MIDI outputs... (the picker's box: ● clock / ○ off per
hardware port, an unplugged one "(not here)") and saved with the project
as "midi_clock". The calls made without asking: no clock while stopped,
the setting in the project rather than config.json.
Found on the way: pw.c sent every message as a channel voice packet
(UMP type 2), so a clock would have gone out malformed. System messages
are type 1 now (midi.c's daw_midi_ump_word).

Tests: midiout_test (60): the start and the first clock at their frame,
24 a beat, the note on beat 1 with the clock's beat and after it, a
locate between sixteenths (stop, position 9, continue, the clock from
the sixteenth's frame), a slot taken off stopped and one turned on
joining in step, a stop to each, a loop's three starts, all under
rt_guard; the packets; the patch's clock slots and mask; the file's
round trip. driver_test (`make test-pw`, PipeWire 1.6): a clock at
frame 9 and a song position reach the test synth. screens.py: midiout
gets the new list (the null driver's port turned on); select shows Edit's
new item; every other case the same (menus and rackmod differed in a
colour once each, timing: the same on a rerun). make check clean on its
second run (the first had bridge_test's known empty plugin text); fuzz
all --replay clean, pack 2 minutes clean. No golden moved.
Not played on the user's hardware yet.

Then m4c (notes/daw.md "m4c: the calls", "m4c built"), the user's picks
the recommended ones: Audio From on the device, always heard, the synth's
latency a knob in ms. daw.external plays a hardware synth as an
instrument. Its notes and controllers go out as a MIDI Out's do, and the
code doing that is now shared (midisend.c). Its MIDI goes out at once,
and the synth's audio comes back from its input through a gain. Its
latency is the round trip (the input's, from the driver, plus the knob),
so the plan delays the rest of the song to meet it. An instrument runs in the
audio stage, possibly on the pool's threads, so each sending instrument
writes its own buffer, and the plan gathers them after the ops in a fixed
order. On the screen, shift+K (or Audio From...) picks the input. The panel's
bottom edge names the port and the input. The picker lists it among the instruments.
Found on the way: the export counted a device as hardware only with a
port, which missed an External Instrument with just an input.

Tests: midiout_test (71): the round trip as the plan's latency, the
input's pair heard stopped, the note out at once on its channel while
another track's MIDI Out is held back the round trip and the output's,
a stop's off, the gain doubling the level, under rt_guard; the patch's
slots (one shared with an audio track's), the export's list, the file.
ui_test: six instruments for an empty track. A screens case, external
(a MIDI track, the device from the picker, its input and port picked).
screens.py: external new; starter's picker lists the new instrument;
every other case the same (bandslp's load meter 0 % against 1 %:
timing). make check's suites clean (ASan, TSan, SSE2, clang, plain); lint
found a shadowed name in chain_view.c, renamed. fuzz all --replay clean,
pack 2 minutes clean. No golden moved. Not played on the user's hardware
yet.

## Session 130: m4a, MIDI Out (2026-11-28)

m4's calls (notes/daw.md "m4: the calls"), the recommended ones: MIDI Out
is a MIDI effect that passes its notes on; what it sends is lined up with
what's heard (the plan's latency and the output's, plus a trim); the clock
set per port (m4b); an export renders hardware silent and names it. m4
split in three: m4a MIDI Out, m4b the clock, m4c External Instrument.

Then m4a (notes/daw.md "m4a built"). The events go back into MIDI 1.0
bytes (midi.c). daw.midi_out sends its notes and its track's controllers
on its channel, offs before ons at a frame and overlaps as they came (the
TD-3's slide). The plan collects what it sends, and the engine holds each
message on the output's clock until its frame, the latency later. An off
never goes before its on, and what each port sounds is kept by device, so
a MIDI Out taken out of the song ends its notes at the switch. The
PipeWire node has 8 MIDI output ports (UMP on 1.1 and later), linked by
alias to the hardware inputs the MIDI Outs name. On the screen, k (or
MIDI Port... in the menu) picks the port in the input picker's box, and
the panel's bottom edge names it. A track with a MIDI Out never plays
ahead.

Tests: tests/midiout_test.c (40): the bytes (and a bend decoded back), the
device's order, channel, choke and full buffer, the engine's out under
rt_guard -- a clip's CC and note on 100 frames late (the output's latency
given), the off a beat later, a stop's off, a removed device's note ended
--, a MIDI Out track kept live, the patch's slots, the port's label, the
file, the export's list. driver_test's test_pipewire_midi_out (`make
test-pw`): a Midi/Bridge synth of the test's own gets slot 2's CC at frame
5 and note on at frame 17, nothing once unpatched, no allocation in the
cycle. ui_test's MIDI effects count went to eight. A screens case,
midiout. screens.py same for every other case (intotrack's load meter
0 % against 1 %: timing). make check clean (lint: two baselined pw.c
findings reworded by PORT's new fields), fuzz all --replay clean. No
golden moved. Not played on the user's hardware yet.

## Session 129: the MIDI update's calls (2026-11-28)

m0: the calls in notes/roadmap.md "Calls to make before building", answered
by the user, all the proposed ones (notes/daw.md "m0: the calls"). Controllers
live in the clip, which reverses d6e. MIDI out is two devices, External
Instrument and MIDI Out. The clock goes out only. SysEx is generic (in, out,
in clips, `.syx`). MPE's curves are per note, in a lane. MIDI 2.0 comes later,
on wide events. SMF type 1 maps per track and type 0 per channel. The order
went hardware first: m4 (MIDI out and the clock) before m3, so the user's
Volca Bass, Volca Kick and TD-3 play after m1, m2 and m4. The TD-3's slide
(overlapping notes) noted for m4's event order.

Then m1, the events (notes/daw.md "m1 built"). Note events carry an id: the
score numbers notes from 1 and the engine numbers live ones with a high
bit set. Controllers, bend, the two pressures, programs and SysEx are
DAW_CTL_EVENTs in a second per-block list, delivered to a track's
instruments once each, past its MIDI effects. An event the type maps
through midi_param arrives as that parameter's change at its offset;
daw_plan_controller is gone, and live controllers take this path at
their frame. The score carries controllers, but nothing produces them
until m2. The bridge's block grew with the note, so its version went to 3.
Tests: plan_test's test_ctl_events (zones, MIDI racks, the mapping, under
rt_guard; tests/taker_device.h, an instrument that logs what reaches it
and writes it into its audio), live_test's test_ctls (a keyboard's events
at their frames, live ids), engine_test's score ids, param_test's
controller numbers. No golden moved. make check, make test-wine clean.

Then m2's data half (notes/daw.md "m2's data built"). A clip's controller
lanes are one flat array of points, by lane and then tick, with
automation's curves and shapes. The score turns them into events: the
value at the clip's start, then each change at 7 or 14 bits on a 1/64-beat
grid, and a program only at its points. The sort is now total; it gives
the order glibc already did, so no golden moved. A lane index lets a
locate chase each lane's last value before the held notes. Clip edits
carry the lanes (a cut puts a point holding the value there; a trimmed
start keeps what's hidden), and the file has "ctls".
Found on the way: the offline render read every score event as a note.
The lanes' tests caught a CC heard as "note off, pitch 0", and the score's
program events were grouped by program number rather than as one lane.
New suite tests/lanes_test.c (32): the model's order, values, the score's
events, the chase through the engine under rt_guard, the file, a split's
same bits and undo. The analyzer's three findings were answered in the
code, not baselined. make check clean (bridge_test's known empty plugin
text once: rerun clean), fuzz all --replay clean, pack 2 minutes clean.

Then the roll's lanes (notes/daw.md "m2's roll: the calls", "m2's roll
built"). The user picked the recommended layout: a switchable panel at
the bottom, and a menu for a new lane. A lane is edited as an envelope,
so automation's edits apply to it unchanged, and it's stored back into
the clip as one undo step. The keys mirror automation mode's (shift+E,
shift+A, then Enter, alt+arrows, shift+J). The help's first wording
widened the keys box, which screens.py showed in three cases; shorter
entries fixed it. A new screens case, rolllane (the menu, the bend, two
points, a curve type, undone), and roll_test's test_lanes. The manual
and formats.md describe the lanes; keys.md is regenerated. make check
clean; screens.py same for every case but rolllane.

Then recording, which completes m2 (notes/daw.md "m2's recording
built"). The capture keeps the controllers beside the notes, appended at
the tick the notes would get. A take puts them into the clip under them
as held points, a lane's recorded stretch replacing its old points.
record_test covers the engine's capture (a CC and a bend at a note's
frame, the pedal not among them, under rt_guard) and a take's lanes (the
replaced stretch, the kept points either side, one undo). Found on the
way: a capture whose second allocation failed leaked the first. The
manual's MIDI recording section describes the lanes. make check clean
(TSan too: the capture's protocol).

## Session 128: after the beta, the plan (2026-11-28)

v0.1.0-beta out (tagged, the repo public, the release with the tarball).
PLAN.md brought up to date and slimmed (1385 -> 723 lines): the beta's done
items gone, its open ones gathered under "Open from the beta" (bridge_test's
empty plugin text, seen in sessions 87, 92 and the beta's check, now one
item), the 50-odd "State, session N" sections folded into one line each of
what they left open (the narration is in the sessions below; the modulators'
seed, done in session 127, dropped). The MIDI update decided as v0.2's first
step (notes/daw.md, notes/roadmap.md "The MIDI update"): MPE widened with MIDI
files, MIDI out to hardware, controllers in clips and SysEx -- where the code
stands (MIDI in only, SysEx skipped, no .mid, no out), steps m0-m8, the calls
to make first. Serum 2 probed for it (its note expressions, its
IMidiMapping: notes/roadmap.md "Where it stands"): MPE reaches it as VST3
note expressions, not channel-per-note -- its bend is one parameter on every
channel.

## Session 127: the release's extras (2026-11-27)

What v0.1 lacked, audited: the docs had kept up (every UI commit since
session 120 updated devices.md and the manual; the links resolve), and so had
the release plumbing (CI's four distros, the tarball built from scratch). Added:
a man page (docs/ctui-daw.1, by hand from cli.md and config.md: the commands,
the essential keys, files, environment), CHANGELOG.md (the first release as a
summary, compatibility, known issues), the docs, images and man page installed
by `make install` (CI checks two of them), two screenshots in the README --
kitty on an Xvfb of its own (scratch XDG dirs, keys through kitty's remote
control on an abstract socket: the scratchpad's path is past a socket's 108
bytes) playing genproj's house, the Arrangement and the Mixer. The README's
rough edges gained the master's devices, export's range against play's loop,
an autosave's plugin state. PLAN's open data-safety item was stale (put_at's
failure handled since e089500); failing the allocator in turn through
daw_track_add found the real one, the names unchecked (track, take lane,
every chain: a track handed back with a NULL name), now refused.
make check clean.

Then the README's "How it's made" (the AI disclosure: the user's direction,
architecture, calls and research tangents; the model's code, tests, docs,
measurements and write-ups, and its proposals; every commit's Co-Authored-By),
docs/philosophy.md (the principles each with what enforces it) and
docs/performance.md (the bench today, the s7 and session 109 rounds, the ISA
ladder, threads, session 108 against the replaced plugins, headroom, the
method, the weak spots; no plugin names, no claim against another DAW: the
Bitwig round never ran). Measured for it, 5800X, best of 3: genproj's three
songs at 256 frames 10.9-11.3 % of a core on one thread, 3.8-3.9 % on 4; at 64
12.7-13.2 % (block 0 late) and 5.5-5.6 %; SSE2 13.3-13.8 %. Checking the
hashes across builds found a bug instead: `make bench` (three songs in one
process) gave house 83d06b00..., house alone 76491291... -- a rack's random
modulators were seeded with the rack's id, a process-wide count, so a project
rendered differently after another had been loaded (the screen's second
project of a session too). Seeded by the rack's index in the plan now (tree
order); modulator_test's test_random_seed (fails before). No golden moved;
the three songs' hashes the same at 64 / 256, 1 / 4 threads, AVX2 / SSE2.

## Session 126: a stack of squashes' dirt measured (2026-11-26)

A note from a web chat (noise and aliasing in a dubstep chain of ~8
squashes with distortion between them: f64, oversampling or better
oscillators?) measured instead of built: tools/dirt.c (`make dirt`) drives
daw.multiband at 3-Band Squash and daw.saturator directly (as fx_test does),
at the rate, with the saturators alone at 4x (os.h) or the whole chain at
4x, measured in doubles (a 7-term Blackman-Harris, floor -152 dB); f64 as a
perturbation of every stage (linear: 2 eps 6 dB more), the crossover's own
f32 rounding against a double copy (-162.5 dBFS at 48 kHz, -156.8 at 192).
What it found (notes/dirt.md): the dirt of a deep stack is the squash's
makeup compounding -- a band with nothing at its thresholds gets +10.3 dB a
stage whatever it holds (69.9 dB through 8), its floor stopping the upward
boost but not that, and crossing the floor makes it jump (C7: -79.7 to -44.4
in one stage). The saturator's 4x: -37 to -64 dB alone, nothing in a squash
stack (the next squash lifts the empty band back). The fizz is gain
modulation (6.0 dB per halving of time, unmoved by 4x). The whole chain at
4x is worse than per node (cascaded clippers -27 vs -35.3) at 4x the cost.
None of the note's engine changes taken; PLAN.md has what's after v0.1.
Lint clean; nothing of the engine changed, no suite touched.

## Session 125: the device views' lines anti-aliased (2026-11-23)

The pictures' curves had stair-steps. Where it belongs: ctui core (look/paint.h
said "nothing is anti-aliased"), on the CPU -- the Vulkan backend composites the
pixels the look paints, it doesn't draw lines, and kitty needs the CPU's anyway.
ctui's `ctui_look_paint_polyline()` (any width, round ends
and joins, a pixel blended by its distance from the line, one coverage mask a
line so a join isn't counted twice; a level line on whole rows still exactly its
colour), its GRAPH control's line drawn through it (ctui-wm's sysview). Here a
pen (ui/pen.c: points gathered as a painter walks its curve, a run drawn at a
colour change or a gap, 512 points held, drawn in pieces past that) the only
file of src/ui/ over ctui (`make boundary`: its look/paint.h, pure pixels, still
headless); the transfer curve, Saturation's, the Parametric EQ's, Multi FX's
response, the Reverb's tail and highs, the Graphic EQ's other curve and the
Transient Shaper's shape and history through it. The handles' lines stay sharp;
the band display has no slanted line. The old 2 px lines were a column's run
from the last y, half a px under the curve's y: three ui_test pixel checks now
take the line's colour on the row or one beside it. ui_test's pen (past its 512
points, a colour change, a gap, a slanted edge); screens same (bandslp's load
flake); make check clean against the checkout, then vendor/ctui bumped.
Then the discs: ctui's `ctui_look_paint_disc()` (a radius, hollow inside
another for a ring, blended as the polyline's), through the pen
(daw_ui_pen_disc): the Parametric EQ's nodes and the picked one's ring (now
round: the old ones had a nub on each axis), Multi FX's shelves, Stereo Width's
bands, the transfer curve's level and the Transient Shaper's handles. ctui's
look_test (whole inside, half on the edge, a ring hollow, clipped); screens same
bar the known flakes (load, menus' meters, rackmod's LFO dot); make check clean.
Then the arranger's automation lanes (ui/lanepaint.c): the line through the pen
at 1.5 px (at 1 it read fainter than the old column runs), its y unrounded and
each point at its place across its px, so a spike under a px still reaches its
row (lanepaint_test's); the tension rings and the points' diamonds stay crisp
(anti-aliased, a 7 px ring fills in). A 2400 px lane, 500 paints: 42 us a paint
before, 177 with the line as it first went; the polyline's segment set up once
(a division a pixel gone, fminf / fmaxf calls) 138; the pen replacing a point on
the straight line from the one before the last (DAW_UI_PEN_TOL 0.1 px: a ramp a
px at a time one segment, the same pixels) 91, the rest the curves' own
coverage. The polyline also scans a long slanted segment column by column
(only the rows in reach: the transfer's unity diagonal tested ~48k px for
~300) and blends only the rows each column reached; same pixels. ui_test's pen
(a ramp one segment, a bend kept); screens same bar the flakes; make check clean.

## Session 124: the device view's tier 2 (2026-11-23)

g2's second tier (notes/daw-gui.md), by use in the corpus, done autonomously
with screenshots left for a look (kitty on a private Xvfb, the app driven by
kitty's remote control). **Saturation** (ui/shaper.c, DAW_PICTURE_SHAPER): its
curve, a sample out against in, from daw_saturator_curve (fx_test: a ramp through
the device on it to the bit, a steady level at 60 % dynamics); drive and bias
handles; its input's peak lit on the curve (DAW_FX_METER); Shaper and Out groups.
**Gain Tool** (ui/levels.c): peaks in and out per side, taken only while watched
(fx.h's DAW_FX_LEVELS: a countdown the UI refreshes, the output the same bits
watched or not), gain and balance handles on tracks. **Transient Shaper**
(ui/onset.c): its response to a hit (daw_transient_response: the device's own
followers on a made-up input, UI side), attack / pump / sustain handles each over
its stretch of the time, and a history of its gain, watched (daw_transient_trace).
**Delay** (ui/taps.c): an impulse's repeats through its own lines
(daw_delay_response), kept until a setting or the tempo moves; feedback up, the
times across their halves while free. **Reverb** (ui/decay.c): its tail's energy
by log time, whole and highs (daw_reverb_response, 4 s at most, carried on at the
decay's slope); predelay and decay handles. **Stereo Width** (ui/widths.c): bands
over frequency, splits and widths as handles. **Multi FX** (ui/response.c): its
frequency response (daw_multifx_response: an impulse, FFT'd), shelves as node
pairs, the filter's frequencies on a row over it. **Arpeggiator** (ui/steps.c):
its pattern over a Cmaj7 held for two bars (daw_arp_pattern), a piano roll. fx_test (the curve, the levels and
the trace watched, the responses), midifx_test (the pattern), ui_test (each
picture: handles, hits, geometry, readings, pixels); screens cases saturation,
gaintool, transient, delay, reverb, width, multifx, arp; against session 123's build the rest same but intotrack
(the Reverb's new panel) and the known flakes (bandslp's load, rackmod's LFO dot;
menus and takes once each by the load figure). Looked at in the real app: the
Delay's repeats were one-px spikes, too faint -- now against the loudest and
three px wide; a history's 0 dB was drawn as a lift -- grey. bridge_test's
test_inflight failed once more under make check (PLAN's), passed on the rerun.
devices.md (each panel), development.md. make check clean.

## Session 123: the dynamics family's transfer curve (2026-11-22)

g2's next panel (notes/daw-gui.md): one picture for six devices -- the
Compressor, the Feedback Compressor, the Gate, the Dynamics, the Limiter and the
Mastering Limiter. **The curve** (ui/transfer.c, screen/transfer_view.c,
DAW_PICTURE_TRANSFER): the level out against in on one dB scale (-60 .. 0; the
Gate and the Dynamics -80, the limiters -48), the unity line under it, in braille
or painted under kitty, the zones past a handle shaded the way it moves a level,
the Gate's return dashed. Its values from the engine (dynamics.h's
daw_dynamics_curve, from the parameters; the Feedback Compressor's detector
reading the output short of a steady level by its charge and leak, its auto gain
left out). **Handles**: thresholds across the plot (▼ / ▲), a ceiling ◀ up it --
an axis-1 handle alone, now taken by the rows in the hit test and the drag.
**Readings**: each device publishes its detector's peak and its gain a block
(fx.h's DAW_FX_METER; daw_dynamics_read), the output's bits the same (goldens and
every suite unchanged); the level a dot on the curve in its meter zone, the gain
a GR meter beside it and in figures ("-inf dB" a gate shut at no floor). The
Limiter got a group ("Limiter") for its picture; a group coming twice (the
Dynamics' lookahead after Out) gets its picture once. fx_test (each curve against
the device's render of a steady square, within 0.05 dB; the meters' level and
gain), ui_test (the handles, a press, the ceiling up its plot, the curve's rows,
the way, the meter, readings falling, the pixels); a dynamics case in
tools/screens.c (a threshold clicked and stepped, the Dynamics' low clicked, the
keys on to its high, the Limiter's ceiling clicked); latency and moves differ by
the Limiter's and the Gate's panels, the rest same. Painted to a PNG and looked
at. devices.md, manual.md, development.md (curve.c's lines too). make check
clean.

**The Graphic EQ's bars** (ui/bars.c, screen/bars_view.c, DAW_PICTURE_BARS): one
curve's 31 bands as bars from 0 dB, the other dim behind, the output's spectrum
behind both (its own tap, daw_graphiceq_tap); tabs over them pick the curve
(DAW_DEVICE.band; Mid / Side or Left / Right by its mode). Each band a handle up
its column (.draw): a drag across them draws the curve, the bands between two
pointer positions interpolated, one undo step. A picture's click reaches the
screen with its place (the tabs); a handle up its track takes the shift drag
vertically. About 190 columns (62 knobs) to 50. ui_test (the bands' slots, a
press, B's when picked, the tabs, the eighths, the pixels), monitor_test (its
tap); a geq case in tools/screens.c (a stroke across ten bands, a band stepped,
undone, the stroke undone as one, a band pressed, the Side tab, a band of it);
menus differed once (a piano roll row's highlight; three reruns the same as
HEAD's), bandslp by the load figure, rackmod by its LFO's dot, the rest same.
Painted to a PNG and looked at. devices.md, manual.md, development.md.

**The Vocoder's filterbank** (ui/filterbank.c, screen/fbank_view.c,
DAW_PICTURE_FILTERBANK): its bands at their centres, each a bar of the
modulator's envelope live (daw_vocoder_read: the followers at a block's end;
daw_vocoder_band_hz the centres as tuned), dim under the gate; low and high
handles across, the gate up. Its carriers' own knobs in sections of their own
(Noise, Tracking: appended groups), shown for their carrier only (`unused`).
**A group's knobs gathered** at its first, every device (layout.c): the
Vocoder's repeated sections, the Dynamics' second, the Reverb's alternating
Input / Tail. vocoder_test (the centres, the readings of a 1 kHz sine),
ui_test (handles, sections, groups once, a press, columns, falling, pixels); a
vocoder case in tools/screens.c (low, high and gate clicked, the gate stepped,
the carrier to tracking); dynamics and intotrack differ by the gathering (the
Dynamics' lookahead, the Reverb's sections), bandslp by the load figure, the
rest same. Painted to a PNG and looked at. devices.md (its sections' table
regenerated), development.md.

## Session 122: the Multiband Compressor LP's band display (2026-11-22)

g2's second panel (notes/daw-gui.md): daw.mbdynamics gets the Multiband
Compressor's picture. A band's pair of handles is its threshold and its limiting
stage's (ui/bands.h: `below` or `lim`, the other NONE), drawn ▼ and a red ▼ (▽
grey while `lim`'s off), the zone past the second tinted harder, in cells and in
the kitty image; "▼-20.0 lim -6.0" its figures. Its `bands` (1..4) says how many
are drawn, their handles and splits with them ("All" for one; four's names
LMid / HMid to fit). **Readings**: daw_mbdynamics_read -- each band's peak out of
the crossover and its gain at the block's end as its band mix takes it,
published by a process() that made a block (128 frames); the render's bits the
same (its golden hash and every suite unchanged). The float-in-an-atomic helpers
moved to fx.h, the multiband's on them too. **Unused groups**: a type's
`unused(params)` (device.h) leaves groups off the panel as the parameters are --
the LP's bands past its count (undo follows, nothing saved). **Focus**: a
relayout keeps the focus on the same device's parameter when its slot moved
(found from the screens case: fewer bands, fewer handles, the next key on band
1's attack); alt+arrows moving a device now keep it on that device (the moves
case's one difference). fx_test (the LP's readings: level, gain, half its mix,
two bands, blocks of 7), ui_test (its handles at four and two bands, the groups
hidden, its pixels with the limiter on and off); a bandslp case in
tools/screens.c (a threshold clicked and stepped, the keys on to the limiter's,
`lim` on, two bands); the other cases same but moves. devices.md, manual.md.

Then, in the cells, the limiter's zone ┅ (its red and the squash's ANSI red alike
in the built-in look). **One band's knobs**: a band display names its bands'
groups (DAW_PICTURE.band_group) and only the selected band's are on the panel
(DAW_DEVICE.band; picked by focusing one of its handles, a click on its track or
the keys; its name in the accent; saved as `"band"`, view state, out of the
library's hash). Both multibands: the LP ~120 columns from ~210, the Multiband
Compressor ~86 from 114. ui_test (one band's knobs, a threshold's band, the
fourth picked then two bands: the second's), preset_test (read back); bandslp's
last step the high band's track clicked; the bands case's panel narrower;
rackmod differs HEAD against HEAD too (its LFO's dot by the clock).
formats.md (`band`), devices.md, manual.md.

**The Parametric EQ's curve** (ui/curve.c, screen/curve_view.c): its response in
braille, or painted under kitty, each band a numbered node; a node a pair of
handles (DAW_UI_SLOT.axis / .pair: frequency across, gain up), a cut's frequency
alone on the curve; pressed: the nearest node both ways, grabbed where it is
(.node); dragged: both as one undo step (key_param); the wheel over the focused
one its Q. The curve in Out's group, shown first (a band picture's own group
leads); one band's knobs (on, shape, q) as the multibands'. 135 columns to ~82.
The band display's kitty image code shared (daw_screen_img_pixels / _put /
_drop). ui_test (the nodes' slots and pairs, a press both ways, the picked
band's knobs, the braille's rows, the pixels); a curve case in tools/screens.c
(a node dragged, the wheel, the keys on its gain, the first band clicked and
turned on). devices.md, manual.md.

**Its spectrum** (decided: the reduced buffer, the note): a DAW_MON_TAP
(engine/monitors/monitor.h), 8 k frames written only while the screen watches
(a countdown it refreshes each frame, process() counts down), the EQ's output
into it (daw_eq8_tap); the UI feeds it to the Spectrum's analysis
(daw_mon_view_feed) and draws its bands behind the curve. monitor_test (the tap
unwatched, watched, run out; the feed), ui_test (heights, pixels). make check
clean (its TSan stage the tap's).

## Session 121: the Multiband Compressor's band display (2026-11-22)

g2's first panel (notes/daw-gui.md): the Multiband Compressor, "barely usable GUI
wise" -- a row read "in below release in below release", the band only in the
bottom border. **Handles**: a picture's parameters can be drawn in it
(DAW_PICTURE.handles) as slots of their own (DAW_UI_SLOT_HANDLE, a track's columns
and its ends' values), not knobs: the keys, the menu, automation, macros and the
matrix take them as knobs (daw_ui_slot_knob), a press the nearest on its track at
the pointer, a drag along it (shift: fine, relative). **The picture**
(ui/bands.c, screen/bands_view.c): the crossover with its two splits, a track a
band, high on top, on -80 .. 0 dB -- ▲ below, ▼ above, the level in, the level
after the gain, the figures, the scale; fewer rows a band at fewer knob rows.
**Readings**: daw.multiband publishes each band's peak and gain a block in relaxed
atomics (daw_multiband_read; the output's bits the same: every suite and golden
unchanged); the screen holds and lets the level fall. A band's knobs now in,
down, up, attack, release, out; 114 columns, from 98. fx_test (the readings of a
known sine), ui_test (the handles, nearest hit, tracks, heights, readings falling);
the bands case: a track clicked, stepped, the keys on, the crossover clicked; the
other cases same. Looked at with readings faked in (the dumps can't play): a
lift's bar drawn over the level's last cell. devices.md (the panel), manual.md
(Knobs: handles), development.md. make check clean.

Then three asks from a look at it: the bars in a level meter's zones (green,
yellow from -12 dB, red from -3); under kitty a band's bars an image painted to
the pixel (daw_ui_bands_paint: zones, bars, thresholds, the gain's cut and lift;
a PNG a band as the monitors'), cells otherwise; every panel's groups apart, a
column and a thin line between them (DAW_UI_GROUP_GAP, ┬ ┴ on the edges). ui_test
(the zones, the painted pixels; the groups' columns with their gaps); the
modulation, lfo and rackmod cases' clicks moved with the knobs; the other cases'
differences the panels a column a group wider (read with the lines and spaces
taken out: nothing moved but that). Painted to a PNG and looked at.
make check clean.

## Session 120: racks drawn as Ableton's; the device view's overhaul planned (2026-11-22)

From daily use: nested racks "slowly slide off screen" (the growl chains, SNARE
six deep in "ill" and "die motherfucker", both copied into the beta corpus), and
the built-ins are "collections of knobs" -- the Multiband Compressor barely
usable. Decided: both pre-v0.1 polish, racks first; the study is
notes/daw-gui.md (g1 racks, g2 the panels, g3 a device in a window, g4 the
window's frame), with the audit of every built-in's panel.

**Racks** (layout.c, chain_view.c): a rack was a box with its chain inside,
a row down and two taller a level under knob rows fixed at 3, the chain list's
14 columns wanted or not. Now a strip down its left edge (bracket, ● on / off,
▾ fold, ≡ chain list, ◎ its knobs, the name upright), its own part framed only
if shown, the shown chain's devices on the rack's own rows, a bracket closing
it: three columns a level, the height never growing with depth. The list
shows by default for more than one chain (a Pad Rack's pads always), the knobs
when they have something to say (a macro mapped, a modulator in use, a split, a
knob off its default): layout.h's daw_ui_rack_list / daw_ui_rack_knobs; the
strip's toggles or the rack's menu (Show its chain list / pads, Show its
macros) override, saved as `rack_view` (the view's, no undo step; the library's
hash skips it). An empty shown chain has a [+] of its own (its add menu, or its
search, into it): with the knobs hidden there's no knob to focus for `a`. `g`
keeps the focus on the grouped device's knob (the new rack's first is hidden
now). Looked at on SNARE through the screens runner: every panel on one row
band. ui_test (the strip's hits, list / knobs hidden and shown, four deep on
row 0), preset_test (rack_view round trip, absent as the contents say); the
split, midirack, rackmod and drumret cases' clicks moved to the strip, the
[+], the shifted knobs, and a nested case (four deep, the strip's toggles, a
fold); the other cases same. The two new corpus projects save the same twice.
manual.md (Racks), formats.md (rack_view), help.c / keys.md.

**vendor/ctui** b972126 -> 8b849c5 (4 commits): xdg-decoration asked for by
every toplevel, ctui_wl_decorate() for a frame of the app's own, the vk
painter's 10-bit words, the c23 study. Nothing of ctui-daw's calls them: `-w`
is ctui-host's window over the link, so its frame is ctui-host's (g4 in the
note). make check: every stage clean but one bridge_test assertion once under
the ASan stage, 5 of 5 alone (PLAN.md).

## Session 119: a return into a group; a sidechain's source from a menu (2026-11-22)

From daily use: "sends/return tracks go straight to the master (i.e., they
bypass my pre-master)"; "the receiver ... couldn't find a way to actually set
what it receives from in the GUI". **Returns** always summed into the master
(daw_track_add refused one with a group). A return now has `into` (a group
track's id, 0 the master; model.h): its header's menu has **Output** (Master,
each group), and the plan sums it into that group after the group's tracks,
before its devices and fader -- Bitwig's group FX tracks. It stays among the
returns, in the master: the list's order (returns last) is what makes every
send into it built before it, as for one into the master. daw_track_up is
where a track's output is summed (a return's group), used by build_children,
the sidechains' `inside` (a device on such a return keyed by its own group is
a loop: "a sidechain loop"), the ahead settle (a group with a return into it
stays live: returns are never ahead) and the heard (soloing the return keeps
its group heard). daw_send_reaches says which sends are heard: a return into a
group only from inside it, never from the group itself (a loop), a return from
one whose output lands in that group or one inside it; the plan emits only
those, the Mixer and the devices' Mixer panel show only those (layout.c's
mixer panel takes a mask of sends now, not a range). Saved as the group's file
id ("into"), back by the new one; a group deleted, the return goes into the
master (its id dangles: undo brings it back). The .dawproject import makes an
effect track inside a group a return into it (was: an audio track), sends from
outside reported and dropped. **The sidechain** was settable (`k` / `shift+K`
on a focused knob, keyboard off) but nowhere in a menu, and a Receive's title
too narrow for "← source": the device's title menu has **Sidechain from**
(none, each track but its own and the returns -- a return never keys, the plan
skips it -- then After its mixer), and the source goes on the panel's bottom
edge when the title can't hold it. `k` skips the returns too. plan_test's
test_return_into (0.75 exact: b's pre send and g's own don't reach;
daw_send_reaches' cases; the group kept live; the loop), project_test's
test_return_into (round trip), dawproject_test's test_group_fx, ui_test's
route_next past a return; the retinto screens case (Output into the group,
the Mixer's sends, a Receive's Sidechain from: sine, after its mixer); the
other cases same. dawproject fuzzed 240 s (18196 -> 31227), all replayed
clean. manual.md (Returns and sends, Sidechains), devices.md, import.md.
Earlier advice this session was wrong: a Receive keyed by a return doesn't
work (collect() skips returns), so that wasn't a workaround.

## Session 118: a track preset loaded into the selected track (2026-11-20)

From daily use: "I wanted to save a tracks FX chain and load it into an
existing track / group ... loading automatically loaded it into a new return
track". A track preset only ever came back as new tracks, each its saved kind
(a return's preset a new return); nothing put one into a track there already.
**shift+Enter** on a track preset in the browser now does
(daw_track_preset_chain, project_import.c; library_view.c's
daw_screen_load_track_preset_into): the first track's devices after the
focused device, else at the selected track's end, one undo step; the mixer,
colour and sends untouched. Onto a MIDI track without an instrument the whole
chain, else the effects alone (instruments, MIDI effects and their racks left
out, said in the message); a group preset's own chain (its tracks left out,
said); sidechains dropped. Enter is as before. project_test's
test_track_preset_chain; the intotrack screens case (a return's preset,
seeded, into kick: its old build shows the bug, "1 track from its preset");
screens.py: the browser's hint line ("shift+Enter a folder, into the track")
in browser and search, library same. Help, keys.md, manual.md's Presets.
Left: a drop from the browser onto a track header doing the same.

## Session 117: an automation point's Delete, the lane's paste at the cursor (2026-11-14)

From daily use: "the right click menu for automation points needs a delete
option"; "we need a way to copy automations" -- it was there (A, ctrl+drag a
stretch, ctrl+C, ctrl+V onto any lane), "seemingly CTRL+C doesn't work, while
clicking it in the GUI after selection does". **The copy worked** (headless:
"Automation copied"); **the paste didn't seem to**: in automation mode a plain
click on a lane left the selection on, and the lane's ctrl+V pasted at the
selection's start, so onto what was copied. The menu's Copy is the range's
(clips with their automation), its paste at the cursor. Now the lane's paste
goes to the cursor (the selection's start until it moves), the pasted stretch
selected, the cursor past it (again: end to end); a plain click on a lane drops
the selection, as off the mode. **The point's menu**: a right click on a point
(before a handle or the line) opens De&lete point (l: d is Double curve's) over
the curve menu of the segment it starts; on a lane's last point Delete alone
(menu_point; DAW_SCREEN_CURVE_DELETE). Help, keys.md, manual.md's Automation.
The automation screens case: a stretch copied, pasted further on, the pasted
point deleted from its menu; screens.py: that case and the help's extra row
(devices, mixer, returns), the rest same but load / meter noise. Left: the
click that moves the cursor also makes a point there (the paste covers it, but
it snaps to the grid and the cursor doesn't, so it can sit just before).

## Session 116: drawn by ctui-host, not kitty (2026-11-13)

The user's call before v0.1: kitty's cost measured first (ctui-wm's
notes/kittyless.md "z8 step 3"): alien house playing at 1920 x 1080, kitty
took 10-12.5 % of a core, 40-46 % of ctui-daw + its display, with ctui-daw's
own side unchanged. **The port**: ctui's `link/hostwin.h` (promoted from
ctui-wm, ctui b972126; vendor/ctui bumped 49 commits from a1b700e) --
inside a ctui-term pane the screen goes over the pane's link, `-w` asks
the desktop's ctui-host for a window of its own, else the terminal as
before (screen.c's start; docs/cli.md). The Makefile builds ctui's
src/link/. **Measured** the same way: the screen as kitty's (knobs,
faders, meters, the pixel lanes), its renderer 1.2-1.6 % against kitty's
7.5-12.9 %, ctui-daw + renderer 28-46 % lower; the UI thread ~2 pp lower
(no escapes, no base64); 0 late cycles at q128 and q64 either way. Left:
the user trying it live; the Mixer's ~290 images/s go as memfd copies
(4.7 MB/s; a pool in ctui later); whether the host passes key releases
and the chords kitty keeps (ctrl+shift+E ..., shift+click) -- not
checked yet.

## Session 115: automation curves' tension handles and types (2026-11-07)

From daily use ("editable tensions for automation curves ... similarly
to FL; a pseudo-point on the curve between two concrete points that you can drag
to change the tension or right click to select different tensioning types";
modwheel-played Serum basses). **The model**: DAW_AUTO_POINT has a
`shape` beside its `curve` (now the segment's tension): Single curve (the power
bend as before, untouched: existing projects sound the same), Exponential
(e^12x at the ends), Double curve (both halves bent, mirrored: eased or a shelf),
Hold, Stairs, Smooth stairs, Pulse, Wave -- for the last four the tension is a
count, 1 / 9 / 32 at -1 / 0 / 1 (squared: finer low), pulses and waves ending on
the next point's value. daw_env_seg in automation.c, the plan's AUTO a shape
array beside the curves. **The file**: a point `[tick, value, curve, "shape"]`,
the shape only when not a curve (old readers ignore it, an unknown name reads as
a curve; formats.md). **Edits carry it**: a stretch's replace / copy / paste /
trim, a held or stepped segment through a stretch's start keeps its shape there;
the time edits (timeedit.c's pieces: a BEND of tension and shape; a curve's piece
fitted as before, another shape going on as it was -- a hold exactly); thin
leaves shaped segments alone. **The screen**: a ring on each segment at least 30
px wide (○ in the text tier, 3 columns), on the line where the tension moves it
(a curve's middle, a double curve's first quarter) or halfway between the values
(a count's, a hold's at its value). Dragging it bends the segment after the
pointer whichever way it runs (daw_ui_env_handle_dir), the line saying the type
and tension (+ above the straight line) or the count; a double click resets it;
a right click on it or on the line opens the curve menu (the types, the current
dotted; Reset tension), shift+J cycles the cursor's segment's type, ctrl+alt+↑ ↓
now moves its handle up / down (a fall's went the other way before). alt+drag
unchanged. Not done: FL's own types onto ours at import (flp_auto.c still samples
them into curve points; the importer's frozen) and .dawproject's hold points as
holds (still two points). Tests: plan_test's test_env_shapes, ui_test's handles,
project_test's round trip and an unknown shape, timeedit_test's held segment
cut, lanepaint_test's handles; the automation screens case runs shift+J round.
Seen as pixels through daw_lane_paint (a scratch program): every type at four
tensions.

## Session 114: the review's Tier 3, the cleanups, the Mixer's strips together (2026-11-04)

Items 6-9 of the triage. **CI**: Arch added, Fedora pinned to 44; each image
also runs `ARCH= test`, docs-check, an install into DESTDIR and the dist
tarball built and tested from scratch; an ASan + UBSan job on Arch. Its steps
tried locally in docker (ubuntu:24.04, archlinux:latest): green. Ubuntu's
fortify warned on vendor/ctui's three unchecked write() calls: fixed in ctui
(a1b700e, its output written whole through short writes, EINTR and a full
non-blocking pty), vendor/ctui bumped.
**Nits**: gcc 16's overread from SPA's builder quieted in driver_test (an
`-isystem` doesn't: gcc warns past inlining); an empty tests/ctui.log removed;
the CLI's numbers read whole and in range (daw_cli_count / daw_cli_number,
exit 2 naming the range; latency's channel before the driver opens; play says
when the pool's install fails); docs/cli.md, development.md and the README's
lines (libxcb the helper's; kitty, wine, Xvfb's packages); formats.md says
where takes and freezes made before a first save go (the code left: moving
them changes what a save writes). **The decoders fuzzed**: tools/fuzz/wav.c
over daw_audio_load (WAVE: PCM, float, smpl, Vorbis inside; AIFF by FORM),
240 s, 20811 inputs, nothing; audio_test's test_aiff. **screens.py
--rev-cases** (REV's side with its own runner); `select` goes on with redo and
ctrl+alt+R / M as kitty sends them (CSI u). **The log's fallback** said on the
line and in the log. **Cleanups**: engine/hash.h's daw_fnv for 16 copies,
daw_file_has_ext for 3 (decode/'s 2 are lifted), 5 dead functions gone,
daw_screen_fail for the 32 failures the line showed and nothing logged; lint
62 -> 57 (the hash loops), the rest each its reason. **The Mixer**: a fader,
pan or send of one of several selected strips moves them all by as much, each
from where it was (drag, wheel, keys), one undo; a press there keeps the
selection. The `picks` case drags kick's fader with three selected.

`make check` green (51 suites, 6641 assertions, every flavour; lint 57 / 0
new); screens.py against HEAD: all the same but `picks` (the change); the
corpus swept: all 21 lines as on 2026-10-31.

## Session 113: what a placeholder holds kept, save-as asking, several tracks dragged (2026-11-03)

Beta items 1-3 of the triage (PLAN.md's list). **A placeholder's controls by
id**: the lanes' fix of session 105 for the rest a file holds by a plugin's
parameter ids. DAW_LEARN, DAW_MACRO_MAP and DAW_MOD_ROUTE got `by_id` (the
plugin's id in param, inert: the placeholder has no parameters, so every guard
on `param < n_params` skips them; the lookups by (device, param) skip them
too, and mapping.c's note_map, which had no guard); read as they came
(project.c's read_learn, devjson's macros and modulation through
daw_macro_map_by_id / daw_mod_route_by_id), kept by daw_project_prune, written
back by id; the picked knobs on the placeholder's DAW_PLUGIN (shown ids,
configured), devjson leaving a placeholder's "shown" to project.c.
daw_control_rebind (control.c) moves them all onto the plugin when resolve
swaps it in -- the imports' learns, maps and routes on the old id too, which
nothing moved before -- clamping and checking each the way a file's read is.
plugins_test's test_resolve_controls_by_id (two saves without the plugin,
then resolved). The corpus swept with no plugins scanned (sweep.sh + a count
of lanes / macros / modulation / learn / shown per project): all 21 the same
before and after, project F's 4 pinned knobs among them (lost before); the
saves and renders hash as on 2026-10-31. **Save-as into a folder with files**
asks as onto a project does (daw_folder_used; project_test). **Several tracks
dragged**: a plain press on one of several selected keeps them (a click
without a drag selects it alone on the release); the drop gathers picked
tracks as ctrl+alt+up / down does (the drop's place kept as tracks across the
gathering), and the run stays selected after a move. A right click inside a
run kept it whole (daw_screen_track_cursor: the run as picks first), in the
Arrangement too -- it shrank to anchor..clicked before. Found on the way:
turning a run into picks asked "selected?" while filling the picks in, so a
ctrl+click after an alt+click kept the run's first track only (fixed in
runs_picked). The Mixer: ctrl+click / alt+click on a strip's name select as
the headers do, every selected strip lit, a right click keeps them for the
track menu. tools/screens.c's new `picks` case; every other case the same as
HEAD (menus' one style diff a flake: both builds the same bits twice); make
check (its lint caught clang-format only); help, manual, formats.md.

## Session 112: the screen's export on a thread, the render's ceiling measured (2026-11-03)

An export from the screen at ~120 % CPU raised the question whether the
offline render used one thread. It uses the pool, but on project F one chain
sets the time: `dawbench --graph --plugins` puts the critical path at 38.8 s of
83 s of ops (2.14x at most, the same on 4 threads as on 8), 85 % of it WET
LAYER 1 (Serum 2 14.9 s, the vocoder 6.2, Serum 2 FX 8.7, one after another).
`ctui-daw export`: 40 s at 8 threads (244 %), 47 s at 1. dawbench at 16
threads (the SMT siblings) is slower than at 8 (31-35 s against 18, blocks
over the deadline); the default of a thread per core avoids it. Built: the
screen's export renders on a thread of its own (export_view.c) instead of 25 ms
slices on the 33 ms tick. on_tick holds back what writes the model while it
runs (daw_screen_export_busy), and run_end stops one still running. 43.5 ->
39.9 s, as fast as the CLI, the same WAV (md5); Esc joins and removes the
files; tools/screens.py's export the same; make check. The freeze still renders
in slices. The pipelined render that would get past the chain (a chain costing
its slowest device, not their sum) is written up in
notes/daw-threads.md "o", not built.

## Session 111: the device picker in categories (2026-11-03)

From daily use ("very chaotic on the FX side"; FL's plugin
database, the layout picked): `a`'s picker was ~45 built-ins in the
registry's order, and no VSTs. Now ui/picker.c (no drawing, ui_test's
test_picker) sorts entries into folding categories: Instruments, MIDI effects,
Analyzers, Delay & Reverb, Distortion, Dynamics, EQ & Filter, Modulation,
Pitch & Creative, Utility & Stereo, Racks, Other. In each, ours come first,
then the plugins (vendor on the right), A-Z ignoring case. A built-in's
category comes from a table by id, and the test fails on one the table misses.
A plugin's comes from its VST3 subcategories (the scan's `sub`, now in
DAW_BROWSER_PLUGIN_INFO). Typing searches names and vendors, every word
matching. A plugin from the picker gets its bridge data the way the browser's
load_plugin gives it. The menus' Add entries: a submenu per category, ours only
(&& in the labels), then "All, plugins too..." (DAW_SCREEN_ACT_PICKER). The
screens' cases search by name instead of counting Down presses. screens.py's
list lacked 7 of the runner's cases (moves among them), added. Seen headless
with a local plugin cache: Dynamics 114, EQ & Filter 30 (LSP's Mono / Stereo /
LeftRight / MidSide variants each a line), Other 3. Confirmed live.

## Session 110: settled paths, the delay ring, the meters, slowed clips (2026-11-03)

After session 109, the corpus profiled again (`PROFILE=1 dawbench --runs 1`, the
21 projects; the two folders don't render) for what's still cheap to take. Four
loops, all hashes as HEAD's:

| where | before | after | how |
|---|---|---|---|
| daw.utility (446) | 16.8 s | 10.7 s | each stage's settled smoothers as their held values: the same expressions, vectors |
| daw.mbdynamics | 17.9 s | 16.8 s | the bands' mix settled: summed band by band, the same order (the rest is its convolution) |
| op delay | 4.1 s | ~2.2 s | the compensation ring swapped a run at a time by memcpy (a swap loop: gcc wouldn't vectorize it, 17 % slower) |
| op meter | 5.1 s | 2.0 s | eight lanes: the peaks exact in any order, the squares summed apart (the RMS shown, rounding only) |

Then warped clips (op audio, 12 % of the corpus). A cache of their resampled
frames measured first (a throwaway probe over the regions): up to 920 MB a
project (project R's 40 min of warped audio), and one pass plays each region
once, so it saves only repeats (project S's 606 s are 171 s of distinct regions,
project R's 2400 s are 2387) -- not built. perf put ~70 % of the sinc in its
weights, and ~70 % of the warped audio is slowed (speed <= 1), where the
kernel's scale is a whole 512 and the table's reads fall 4 KB apart. c-µdsp's
`udsp_vsinc_rows` (bf18f78): the points phase-major, two rows read straight,
the same bits (3.3-3.6x on its bench); the clip player builds them (~160 KB a
player). op audio 42.8 -> 23.8 s, project R's 14.3 -> 6.0; projects N and Q,
sped up, as they were. In all 348 -> ~330 s, every hash as before.

## Session 109: the slower built-in effects, faster (2026-11-03)

The three slower than the plugins they replace (notes/daw-compare.md)
and then the corpus's costliest, profiled with perf, the hot loops rewritten so
each lane runs the scalar code's operations in its order. No render moved: the
survey's 53 states, all 23 projects in ~/.cache/ctui-daw/beta-corpus and a
`-DUDSP_SCALAR` build hash the same as HEAD. Per instance, % of a core (saw,
block 256, 8 instances; dawbench wet minus dry):

| device | before | after | how |
|---|---|---|---|
| Transient Shaper | 0.30 | 0.09 | the followers a chunk at a time, log2 / exp2 over it in c-µdsp's lanes (`udsp_log2f_n`, `udsp_exp2f_n`), the pump's only when it pumps |
| Bitcrush | 0.81 | 0.40 | both channels' double biquads in one 2-lane vector; c-µdsp's 4x oversampler with both paths and channels in four lanes |
| Reverb (shelf, no modulation) | 0.25 | 0.18 | c-µdsp's FDN reads whole frames as taps (a zero still takes the Hermite: its sign) |
| Distortion (saturator, Kilohearts mode) | 0.63 | 0.49 | the oversampler |
| Multipass (5 bands) | 1.58 | 1.07 | c-µdsp's 4- and 5-band crossovers as a wavefront |

On the test projects (`dawbench --runs 1`, PROFILE=1; the corpus's 2668 s):
our devices 16.46 -> 13.40 % of a core. Saturator 2.37 -> 1.03 (also its fitted
cascade as a wavefront, the bias's shape once a frame, fmaxf's libm call gone),
Vocoder 1.85 -> 1.11 (the formant voices' shifted mix `udsp_mix_add_lerp`, the
bank and its followers four vectors at a time), daw.bands 1.52 -> 0.43. The
rest unchanged (the dynamics, EQs, limiters: already tuned serial loops). c-µdsp's
side: its bench/README.md "Session 314", ulp.c's new bits cases.

## Session 108: Kilohearts and others against ours (2026-11-02)

`tools/plugin_cost.py` and vst3host's `bench`: every replaced plugin's FL
states, the real one under wine against ours, alone (250 states), at block
sizes, through the bridge for headroom, and the 8 songs kept against imported,
plus `perf stat` on four. Results in notes/daw-compare.md: ours
cheaper per instance on 17 of 20 plugins, the songs 15-40 % less CPU live,
under half the memory, 1.6-2x offline; the Convolver the one headroom we lose
(its boundary transforms in step across instances); wine's crossing costs
nothing measurable, a helper per instance does.

Fixed on the way: a plugin's automation lanes dropped at load while it wasn't
scanned (1a6ce26: kept by the plugin's id, bound at resolve); test-wine's
offline latency case, a race between the helper's main loop and its processing
thread over a restart a block asked for (hostcore.c). Open in PLAN.md: the
same loss for MIDI learn / macros / pinned knobs, the Convolver's stagger,
the bridge's process per instance (measure first).

## Session 107: an outside meter (2026-11-01)

`tools/pw_meter.py`: any PipeWire client in a private PipeWire, pw-profiler's
per-cycle status and the process tree's CPU, a synthetic project writer and a
headroom search. The engine unchanged. Results in
notes/daw-compare.md; what they found open in PLAN.md.

## Session 106: the pre-beta review triaged (2026-11-01)

notes/REVIEW.md re-read against the code and worked through; each item there says
what it became. All findings held but the 0-BPM count-in (a project can't carry
one; a huge tempo gave count_beat 0 and a modulo by zero instead). Fixes that
differ from the note: the bridge's stride `max_block` was shared too, so the host
keeps its own copy of the whole layout; pool_state cleans up and the song stays on
one thread rather than the install failing; five popups bypassed
daw_screen_menu_show, and resetting bar_open there needs open_title to set it
after; the AIFF offset past EOF needs a clamp, not `>=`.

Tests: rt_guard's daw_rt_fail_in fails the nth allocation, and test_install_oom
walks every allocation of a second install (71-144 per setup, ahead or not, one or
four threads), each run compared sample for sample. With the hand-back removed
ASan finds the use after free in synth_process.

RLIMIT_CORE measured: a 1 GB process crashing here is found dead in 53 ms at 0
(systemd-coredump holds it, core_pattern piped), 3.6 ms at 1, the same as
PR_SET_DUMPABLE, which wasn't taken: it changes /proc and ptrace for plugins.

## Session 105: the first list from daily use (2026-11-01)

Multi-select in the Arrangement, a menu bar, kitty's chords, Serum's editor
looked at. `DAW_TRACK.picked` + `s->picks` beside the anchor's range;
`daw_arr_tracks_group` makes the group first and moves the others in: gathering
first put a track added after the track list's touch, and a redo brought it back
twice (the suite's ASan caught it). The bar is a widget of its own, `s->w` starts
a row down; popups got a full-screen widget (a copied widget writes through its
own `buf`, so `w.y = 0` on a copy of `s->w` drew a row low). Rows handed to popups
are absolute, px are shifted once in on_mouse, kitty's image rows take
DAW_SCREEN_BAR_H. tools/screens.c: every mouse row + 1, every case a row taller;
checked against a5d8540's dumps with the bar's row dropped: 42 of 46 cases
identical once key names are masked, the rest a popup a row off (bottom edge or
the top of the device list) and the plugins case, which didn't run on the old
tree. In a real kitty (headless sway): lanes and knobs line up, the bar and the
group work through pixel mouse reports.

kitty's defaults (kitty_mod = ctrl+shift): E hints, O, R, S, T, V, X, Z, Delete,
and shift+left / shift+right when grabbed. They win over any keyboard protocol.

## Session 104: the beta's audit, data safety (2026-10-31)

The feature freeze for v0.1 (PLAN.md's checklist). An audit of the repo, each
finding then re-read in the code: a plugin editor's moves and presets already
reach undo (quit asks), and an unknown device id is a clean refusal, so those
two left the list. Fixed: missing samples keep their clips (DAW_SAMPLE.missing;
one sample gone had cost 12 of project F's 33 clips at a load and a save, exit
0), shown on the line and logged; save-as onto a project asks; fsync of file and
folder, project.json.bak, temp names per pid; 64 MB refused at save, an autosave
read to 1 GB; an unpack through FOLDER.part; the recovery question kept until
answered; a browser import over unsaved changes asks; pax_parse's crash on a
crafted package (ASan: SEGV; regression test); the ahead thread's FTZ / DAZ;
rtkit's refusal said; PipeWire 1.0 builds (UMP behind a version check).

Then real plugins and release prep. tools/plugin_null.py: presets with an
answer known first (dry, shifted, inverted). It found renders never compensated
a latency said only after the first block (LSP's, 240 and 6144 frames): now the
plan's first question sends the plugin alone one silent block (bridge.c's
offline_settle, hostcore's daw_vst3_core_settled), -240 / -122 dB. Before,
a render came late by the plugin's latency and parallel paths through it
comb-filtered against the others (live was fine: a restart rebuilds the
song). The settle block puts each plugin's free-running state (LFOs,
random generators) 256 frames further along, so renders of such plugins
moved; built-ins and streams didn't. Surge XT drifts
on purpose (std::random_device): its level compared, not nulled. The 21 projects
with their Linux plugins: render, render again on other threads, save and
render: all -240 dB. `make install`, `make dist`, --version, CI, the log in the
state folder, the README and docs/ from the code.

Names: nothing on screen names a third-party plugin any more (decided):
Parametric EQ, 3-Band EQ, Multi FX (daw.multifx; daw.serumfx still loads), Dispersion,
Multiband Compressor, Feedback Compressor, Mastering Limiter, Stereo Width, Gain Tool,
Saturation, Pad / Layer / FX / Note FX Rack, the 3-Band Squash preset. Parser
keys kept. The 21 projects: the same bits.

Measured: the 21 projects, copied to ~/.cache/ctui-daw/beta-corpus (sweep.sh:
save, save again, render; no plugins, no wine), the same before and after, and
the same render hashes on Arch, Ubuntu 24.04, Debian 13 and Fedora 44 (gcc 13 to
16, glibc 2.39 to 2.44). Ubuntu 24.04's fortify level 3 found a short realpath
buffer in threads_test; fx_test's shelves hash is libm's (below glibc 2.41: not
compared). Fuzz: pack 120 s, `all --replay` clean.

## Session 103, later: the convolver's long stage spread (k6)

**A deliberate change of renders with a convolver, in their last bits** (the
sum's order). c-µdsp's udsp_conv_mac_range; stage_slice runs the long stage's
partitions from 1 up in 64 slices over its period, by pos, so the same bits at
any block size; the boundary is partition 0 and the transforms. project A at 64
frames, 4 threads: 37-58 misses -> 1 (block 0); at 32: 352 -> 1; project N the
same. Block 0 isn't page faults: touching the plan's memory at build moved
nothing, left out.

## Session 103 (2026-10-31): moves, chasing, the browser's search

The perf round after it: notes/daw-perf.md; dawbench gained --fx-on,
--clips-on, --slow US and a count of blocks past the deadline.

The triage's first three. Tracks: daw_arr_tracks_move rebuilds the order and
every parent index, undone as an array and the parents touched; nothing else
in the model holds a track's index. Devices: daw_edit_device_move, within a
chain's three parts. Chasing: the transport lives on the ahead side, so a jump
is a record; it chases its own plan and flags R_CHASE for the live one. The
score keeps what's sounding every 256 events (DAW_SCORE_EVERY), so
daw_score_held is a bounded walk on the realtime thread. Renders don't chase
(they start at 0), goldens unmoved. Search: daw_browser_index walks on the
loader, the filter runs per key on the UI's thread over at most 300k names.

## Session 102 (2026-10-30): autosave, clips' looks, the roll's band

The plan said tracks had no colours and the Arrangement no rubber band:
both stale (colours session 97, ctrl+drag's time selection session 47), so
only clips' names and colours and the roll's band and note clipboard were
built. DAW_CLIP.name / color (text only when set; copy_body and the range's
copies carry them); title, text cells and images by a clip_ink callback,
frozen tracks stay icy. The band is nd's DAW_ROLL_HIT_EMPTY kind, a press on
empty as before, a drag then selecting live over band.base (shift); a note
counts if it overlaps. The notes' board is apart from the clips', so a paste
lands in any clip, across projects too.


Autosave and crash recovery (import/autosave.c, ui/screen/autosave_view.c):
every 60 s while there are unsaved changes. `daw_project_text(p, NULL)` was
already what's needed: nothing collected, nothing beside the file, states
inline, so an autosave has no side effect on the folder and the file lives
in $XDG_STATE_HOME/ctui-daw/autosave by the folder's hash (untitled.json
without one). On the UI's thread: 9.5 ms on the largest of the test
projects, text and write. A save or a user's quit drops it; anything else
(a kill, a closed terminal) leaves it, offered at the next open if newer
than project.json. Offered means moved aside to *.old.json at once, so a
menu escaped can't lose it to the next autosave. Restored projects are
dirty (daw_history_unsaved). A project's folder is made absolute at the
command line: an autosave's paths are the model's, read from anywhere.
Not asked for plugins' states (a save's up to 10 s wait).

## Session 101 (2026-10-30): the sampler's effects on audio clips

Asked: the sampler's reverse etc on audio clips in the
Arrangement. Clips had gain and fades already; added Rev, Invert, Swap,
Mono and Norm (`DAW_CLIP.fx`, in the clip's panel: a click or ↑ ↓; live,
undoable, the file untouched; project.json's keys only when on).

Decided: a reversed clip reads its sample's **mirror** (frame f is the
file's total - 1 - f). Offset, markers, trims, splits, warp and the tick
maps are the same code as forwards; the toggle (daw_arr_clip_reverse)
mirrors offset and markers so the same stretch plays end to end, its
fades staying at the clip's edges. Unlike the sampler's, this reverses a
file of any length: a slot claimed backwards (daw_stream_claim_back)
holds the mirror, the reader seeking back a chunk at a time and flipping
it, so the head comes last and the cue ahead covers the start as past a
head. Invert is the region gain's sign; normalize is the whole file's
peak, counted with the waveform (DAW_SAMPLE.peak, so splits stay level).
The pictures read through daw_lane_clip_range / _column, the detail
view's raw samples through raw_clip; swap and mono don't show.

The controls row now slides to keep the selected one in view (at the
screens' width the effects were past its end). Tests: clips_test's
reverse (the mirror's frames; whole vs streamed the same bits, warped too,
no underrun) and each effect; arrange_test's markers and undo;
project_test's round trip; the screens case `audio`.

## Session 100 (2026-10-30): the sampler's effects, the granular

Asked: basic builtin effects on the sampler (reverse, invert,
etc), and a "(standalone?)" granular sampler in the spirit of Phase
Plant's and Serum 2's.

**The sampler's Sample section** (FL's channel sampler's list, a familiar
one, but live and undoable): reverse, invert, swap, mono, normalize,
fade in, fade out; parameter ids 15-21, appended, so the goldens and the
hash didn't move. A reversed voice counts frames from the region's end
(fill_reversed: offset and loop mirrored), latched at the note so a move
never jumps inside one. Invert is the volume ramp's sign: no click. Fades
are in the sample's own frames, so they pitch with it. DAW_SAMPLE.peak is
worked out in daw_sample_add. Streaming can't go backwards, so
daw_folder_single keeps one file whole up to DAW_SAMPLE_ONE_FILE (2^23
frames, ~3 min); past that, and for SFZ / folder regions longer than the
head, reverse and normalize see the head only.

**daw.granular**, decided standalone: it shares no voice model with the
sampler (a cloud, not a read head), and needs the whole sample for random
access, which is the convolver's load path, not a keymap's -- so
daw_type_takes_sample replaced the convolver checks in the plan, devjson
and the panel, and saving, presets and reading behind came for free.
c-µdsp's synth/grain.h is one grain (Q32 position, signed step, a 1024
point window table, five shapes); the device schedules them. To be the
same bits at any block size a voice's run is cut at each grain's start
and every frame sums in slot order, each voice with a generator of its
own. A grain's start is moved by its wait's fraction of a frame, or note
timing's pitch would be rounded to whole frames. The length gives way
before the cloud fills (64 grains), so spawns aren't dropped. Measured:
16 voices, 800 grains, stereo with the filter, 24.2 % of a core; 73 kB of
state.

Tests: c-µdsp's grain_test (windows, a constant shows the window, a ramp
read at speed and backwards exact, past the ends, any cut the same bits);
granular_test (a cloud's size, density isn't loudness, keys, note timing's
train, position and scan, the matrix, release, block sizes, a hash, under
rt_guard); sampler_test's three; project_test's round trip; the screens
case `granular`.

## Session 99 (2026-10-30): the lanes in pixels

Asked: waveforms and automation 1:1 with the screen's pixels,
snapped optionally, for tight automation and for telling sections apart;
a recon against other DAWs first (notes/daw-pixels.md, the
order, the calls made). Built: steps 1-4 of it.

Decided: an image per lane (`src/ui/lanepaint.c` paints, no ctui, in the
suites; `src/ui/screen/lane_view.c` sends), under every cell with a
background, so menus cover them and clips' titles stay text; the playhead
and the cursor thin images of their own (ctui-audio's way). Without kitty
graphics, the look or with the help / a list over them the cells as
before. Band colours by default, the track's colour the clip's header
and body (decided, FL's look): red highs, green mids, blue lows,
a brighter RMS core. The peaks gained three band energies per bin (two
one-poles at 250 Hz and 4 kHz, summed up the pyramid).

Measured (headless sway, 3444x2040 px of timeline, ctui's t=s images):
a lane dragged 60 fps at 6 % of a core in kitty; every lane or one whole
image the same 28 MB a frame: 60 fps at 85 %, 30 fps at 44 %. Over t=d
(base64) only 7 fps: `ctui_init` has to be asked for CTUI_GFX_KITTY or the
shm probe never runs, as the screen did until now.

Found on the way: a point's drag took its time from the cell (a 16th at
the default zoom, snap off too) and its value from braille dots (8 in a
2-row lane); the line was sampled at half columns, losing short pulses --
now every point inside a pixel counts. The Arrangement's waveforms ignored
fades. Still open: dragging a point across a neighbour stops at it.

Checked with a real pointer (tools/vptr in a headless sway): points land
on their pixel; send-text's faked SGR pixels read kitty's centring margin
(2 px) and aren't a test of that. `tests/lanepaint_test.c`.

## Session 99, clips by the pixel

With snap off (or alt) clips move and trim by the pixel; their edges are
6 px wide instead of a cell, a third of a thin clip each, none under 4 px
(`daw_lane_clip_at`): two clips in one cell can be told apart. The ruler's
click, the lanes' menus and the comp range take the same pointer tick
(`daw_screen_pointer_tick`, `daw_screen_arr_hit`). Checked with a real
pointer in a headless sway: a clip moved 37 px, its end 27 px, both exact.

## Session 99, last: stretches of automation, waveforms' scales

Steps 7-8 (notes/daw-pixels.md). The time selection is the
stretch: on the lanes ctrl+drag makes one (by the pixel; it used to make a
point), its right-click menu has Ableton's shapes (ramps, triangle, sine,
saw, square), alt+up / down or shift+drag trims it (REAPER's razor trim),
Del, ctrl+C X V take the selected track's shown lane alone. All one
`replace()` in src/ui/envelope.c: what's outside stays to the tick, with
a jump at either end where the inside doesn't meet it -- a tick holds two
points. Waveforms: alt+wheel vertical zoom, alt+G by dB over the last 60;
both saved, the Arrangement's and the detail view's. tests/envstretch_test.c.

## Session 99, later: track heights, the detail view in pixels

Steps 1-4 confirmed live, fullscreen, no performance
trouble. Step 5: `DAW_TRACK.lane_rows` (0 the view's; up to 32 rows where
the view stops at 4), alt+shift+- =, a drag on a header's bottom 5 px,
`lane_zoom` (alt+Z, Bitwig's Auto Zoom: 10 rows at least), both saved, not
undo steps. Another track enlarged keeps the selected lane where it is
on the screen -- it was just clicked there. A bug of step 2 shown by
this: a lane's image key lacked its screen row, so a lane moved with
nothing changed on it stayed behind; the group bars showed it.

Step 6: `src/ui/detailpaint.c`, `screen/detail_view.c`: the detail view's
waveform an image, zoomed in frames a pixel, a double of its own (the
Arrangement keeps whole ticks a column, decided), to 1/32 of a
frame. Peaks with bands; under a bin (64 frames a pixel) the samples'
extent, read as mono from the head or, streamed, the file; under a frame a
line through them; under 0.2 frames dots on them. Warped clips map through
daw_clip_source, fractions by a line. Warp markers grabbed and placed by
the pixel. The line between samples is linear, not the sinc REAPER draws.

## Session 98 (2026-10-30): the monitors

Asked: FFT and info code put to use as a new kind of device,
placed anywhere, the audio untouched -- LUFS, a Wave Candy-like spectrum
with keys, root notes and the like. Five types in `src/engine/monitors/`:
effects by role (`DAW_DEVICE_TYPE.monitor`: never asleep), a wide
`DAW_PICTURE_MONITOR` picture on the panel.

Decided: Loudness on the realtime thread (every frame must count, and
hidden panels too), the rest a relaxed-atomic ring and the FFTs on the UI
tick, only while shown. c-µdsp gained UDSP_R128_METER (M, S, program, LRA),
UDSP_TRUEPEAK (4x, 48 taps) and chroma.c (peaks, root by harmonics, chord
and Krumhansl-Kessler key). The spectrum runs two tiers split at 700 Hz, a
quarter-rate one for the low notes. c-µdsp's spectrum leaves the Hann
window's 6 dB in: added back here, a 0 dBFS sine reads 0.

Measured: `tests/monitor_test.c` -- with and without them the same bits
(before, in a rack, after), a tone's bands within 2 dB, -23 dBFS reads -23
LUFS, A0 under A minor named. On the isoxo project's "other" stem,
headless: Root D2, Gm7, A# major, -12.7 LUFS. ctui's PNG writer took 3 ms a
picture in DEFLATE (0.4 of a core for five); `monpng.c`'s stored PNGs bring
five to about 0.1 (6 s of CPU against 4 without, over 18 s). update 0.06,
paint 0.17 ms a view.

Screens: the picker's five new rows moved duck, bands and convolver's
counts; a `monitors` case added. The library's runs leave monitors out.

Decided at the end: the FL importer is finished for now, the projects
hand-tuned from here (PLAN.md).

## Session 97 (2026-10-29/30): track colours, overviews, the library

Two sessions' work, committed together on the 30th.

**Colours and overviews** (confirmed working live): a track's own
colour -- FL's, a .dawproject's, the header's Colour menu, 17 swatches,
undoable; a group's for its tracks without one; on clips, headers, the
Mixer and the piano roll, saved in project.json. The devices' and
lanes' scrollbars as overviews of all they scroll over, a horizontal one
on the Master row (ctui: a scrollbar's map, a popmenu's swatch, f09a765).
Open: the converted projects need a re-convert for FL's colours (and the
library's render check after it), clips have no colour of their own,
FL's playlist-track colours aren't read. The Serum 2 editors' garbled
titles weren't reproduced: a screenshot needed.

**The library** (notes/daw-library.md, l1-l5, all built):

- l1: `daw_project_import`, `daw_project_import_device`, the outline, the
  browser into a project (◈ ≡ ◆ ▤ ▸), `ctui-daw take`.
- l2: track presets, `presets/tracks/NAME.json`: the sound, sends by the
  returns' names, sidechains among its tracks.
- l3: `import/library.c`: every chain, rack, device -- and run of 2-8
  effects -- hashed exact and by shape, Merkle trees; 33 projects in
  0.2 s, 0.02 s cached, 729 candidates. Runs came from the measurement:
  BASSES MAIN's chains differ further on, so no whole chain recurs in
  more than 3 projects, while multiband / disperser / disperser /
  multiband / EQ is in 11.
- l4: `import/library_vary.c`: what varies gathered into macros.
  Frequencies are compared octaves aside (the pair is an octave apart in
  most songs, two in a few); with few variants everything "moves
  together", so a key takes three or more. Keyed macros rank first, a
  tweak in one use stays at the common value. DAW_DEVICE gained
  `macro_name`, `macro_notes`: stepped in semitones, shown and typed as
  notes. Effects not in a rack get one (daw_chain_group, then the run
  moved in).
- l5: the Library place: Tracks / Racks / Runs / Devices, r scan, Enter,
  → uses, s save. `ctui-daw library scan|list|save`.

The screens caught what the suites didn't: a macro's label read a NULL
device on the mixer's slots (every screen crashed), and the new prompt's
ASK entry had missed its table (read past it). `rackmod`'s style differed
once in 4 runs, a modulation mark's timing: not from this.

Open: a preset's samples and placeholders' states stay where they were
(paths whole); a big clip's sample loads on the UI thread at import; the
scan runs on the UI thread (0.2 s here); 546 runs overlap a lot, only
those a device longer in as many projects are folded; a macro's name
can't be edited yet; candidates are by shape, so a chain with one device
more is another candidate.

## Session 96, later (2026-10-29): the vocoder's unrouted sidechain, the library checked

Found after Xvfb: project A "plays gated white noise through its send",
project C silent. Ours, from the session's vocoder change: a
Vocodex modulated by a sidechain with nothing routed there became our
vocoder modulated by silence -- on pre master (both projects) the
song's silence, on project A's bass-layer return its carrier's noise
passing (spectral flatness 0.38). NI wasn't it. `flp_mixer.c` (after
the sidechains are wired): such a vocoder comes in off, its input
passing, reported (5b3d64d; flp_test's Vocodex default). The library
re-converted, then **every project rendered** (scratch libcheck.py:
LUFS, peak, median spectral flatness): all play but project J
(FL's MIDI Outs only) and project O (nothing on its playlist), both
silent in FL as well; project P at -30.6 LUFS is its own mutes (its
second snare's bus and three tracks muted in FL; HEAD~4's build had it silent);
project B's flatness 0.25 was 0.27 before (its rain and vinyl). NI's
demo mode not seen: project A's live growl chain (Phasis, Flair) noisy in 3 %
of its frames, a bar or half apart -- the growl's own.

## Session 96 (2026-10-29): project A's growls live, the vocoder's sidechain, NI through wine

Three asks: project A's growl chains far from its frozen stems; a
vocoder routable either way (the pick: our daw.vocoder with the modulator
from a sidechain, Vocodex's placeholders closed); NI's plugins through
the wine bridge (Native Access failed under wine; a Windows install's
SSD mounted -- its plugins read, its activation not carried over).

- **Project A's growls, measured**: `--live` (MIDI through the chains) against
  the default import (FL's renders) with the bridge on -- Phasis,
  Flair, Dirt and Trash as themselves --, the stems bar by bar (scratch
  cmp.py: level, octave balance, envelope correlation). The gaps, in
  order found: (1) the render clip's own **fade** (bar 17, 15 bars,
  25.7 s) and gains (-19.3 dB) lost when the render's muted; (2) the
  parts **skipped the render's insert** -- the growl group's EQ Eight and
  multiband, after the growl chain's render --: +9..13 dB at 62-125 Hz,
  -4 dB at 0.5-1 kHz. The Kilohearts / iZotope plugins as themselves
  (`--keep-plugins`) changed nothing: not ours. `flp_live.c`: the last
  of the switched-off inserts on the parts' way (where FL took the
  render) routed into the render's insert (3 routes in project A); the
  render's gain and fades a Utility's gain lane at the end of the insert
  where the parts meet its way (a linear amplitude ramp, 24 points; 75
  renders on 7 tracks) -- not on the parts' own tracks: the distortion
  chain flattened a fade put before it. After: the growl group's octaves
  within ~2 dB of FL's (+4 at 1-2 kHz), its level within ~2.5 dB, both
  buildups (bars 17, 65) and the fade-out back. Open: the bar-17
  buildup's curve -- FL's render itself rises -47 -> -8 dB over it, ours
  comes out of the chain flat (the bass high pass's frequency sweep lands on a
  band pass going 465 -> 20 Hz, the wrong way for a buildup; or a growl
  modwheel track vs its frozen copy): to look at. Fuzzed: a fade of 1e9 ms made
  the tempo map crawl -- the fades held inside their clip.
  flp_test's live song: a render bus with a Balance on, the render faded
  and at half its level.
- **The vocoder's modulator from the sidechain** (`VOC_SOURCE`, id 37,
  "modulator": input / sidechain): the inputs swapped run by run -- the
  sidechain modulates, the input is the external carrier; unrouted,
  silence. Vocodex MOD n imports onto it (CAR 0: external; CAR n the
  same sidechain: the modulator carrying); two sidechains or its synth
  stay placeholders. vocoder_test's swap: the same bits as the inputs
  exchanged.
- **The wine bridge by default**: `CTUI_DAW_WINE` unset is
  ~/.cache/ctui-daw/winhost when it's there ("off": none; the suites run
  with it off); the helpers' X display an Xvfb started once
  (pthread_once, -displayfd) and stopped at exit, never the desktop's --
  NI's plugins die loading without one (Trash doesn't), and a load that
  dies so says "install Xvfb". Phasis, Flair and Dirt copied from the
  Windows install into the prefix: they scan, load and process unactivated
  (2 s tried; a long render will show whether NI's demo mode cuts in).

## Session 95, last (2026-10-29): a switched-off slot, automation seen

Found deep in the converted projects: project C's main bass
"off until the first growl, ~bar 46"; Serum 2's modwheel automation
heard but not seen (not in the lanes, not on the panel).

- **The bass**: measured, not guessed -- our stems against FL's v25 bass
  stem bar by bar (scratch bars.py / sub.py: per-bar level and octave
  balance, aligned): bars 34-45 had 25-29 dB less sub (31-62 Hz), within
  1-4 dB from 46. The Serum stems had it; BASSES MAIN's output didn't:
  insert 10's slot 7, a Parametric EQ 2 with a 231 Hz high pass, is
  switched off in FL with its mix automated (ramped up over bars 32-34,
  down at 46). FL bypasses a switched-off slot, its mix moving nothing;
  we made the mix's dry / wet rack and its lanes regardless.
  `flp_mixer.c`: a slot is a rack only when its switch is automated, or
  it's on and its mix is; `flp_auto.c`: a switched-off slot's mix lane
  reported ("a mixer slot's mix while it's switched off (FL plays it
  dry)") and left out. Three such slots in that project; after: bars
  34-45's sub 3-4 dB under FL's stem, as after 46. flp_test: a ninth
  slot in the effects song, off, its mix automated (fails without).
  Open: the top end over bars 33-40 still above v25's stem (above it
  after 46 too, less): likely the stem's older than the project.
- **Automation seen**: the lanes were there (Serum 2's param 8 is its
  own "Mod Wheel"), but automation mode opened on the volume and a big
  plugin's panel shows only picked knobs. `daw_ui_env_shown` with none
  picked shows the first lane with points; the header names which of
  the track's moving lanes it is ("1/3"; "+2" on one without points: E
  cycles); `daw_ui_env_knobs` puts a plugin's automated parameters among
  its knobs (a big one's, a configured one's; a small unconfigured one
  shows them all already), run over every track when a project opens.
  Checked live on the re-imported project: the first bass's Serum panel a
  Mod Wheel knob, automation mode on Mod Wheel with its wobbles,
  a fill bass "Pitch Bend 1/2". ui_test's env_knobs.

## Session 95, later (2026-10-29): the look's controls, scrollbars

The calls (the four offered after the groups): the look where it
helps, and scrollbars -- the lanes', and the devices' (a click and a
drag to a huge chain's end).

- **Toggles** (`daw_screen_toggle`): M, S and the arm ● on a one-cell
  button of the look under the glyph, latched down while on (the
  Arrangement's headers, the input rows, the Mixer's strips); the glyph
  in the look's text while up, its own colour down.
- **Device frames** (chain_view.c `etched`): the look's group box (95's
  etched edge, 2 px: 1 px is its shadow alone on the lit sides, lost on
  a dark background) under the text along the cells' outer sides, the
  part in view, a side scrolled off left open; the box-drawing frame
  without the look.
- **The divider** over the devices: the look's splitter (pressed while
  dragged), the track's name on it.
- **Scrollbars** (`daw_screen_scrollbar`: the look's, else a line with
  its thumb lit; `daw_screen_scroll_at`): the lanes' in the timeline's
  last column (the ▲ ▼ marks gone), the devices' along their area's
  last row (the default area a row taller for it: 15 / 11, knob rows
  from area_h - 3). A press on either jumps the thumb's middle there, a
  drag follows (`SCREEN.sb_drag`, screen_mouse.c `scrollbar_at`).
  The view follows the focused knob only when the focus moves
  (`focus_seen`): it put the view back every frame, so the wheel and
  the scrollbar couldn't leave it.
- Shared: `daw_screen_look_drawn` (a look, kitty, no overlay over the
  screen) and `daw_screen_under`, the groups' wells onto them.
- Checked in kitty in a headless sway on project A (re-converted: below):
  zoomed screenshots of the buttons, the frames, both scrollbars; pre
  master's chain clicked and dragged to its end, the lanes dragged to
  the bottom. Screens: every case differs (the area's row, the
  timeline's column), looked over. `audio` failed its quiet wait 2 of
  40 runs here against 0 of 45 on HEAD's binary -- not significant, and
  nothing new writes in the text tier; watch it.
- The test library re-converted (`tools/fl_convert.py --force`, from
  the FL projects folder, 34 of 34): it was made
  before the Patcher and SerumFX; project A's four Patchers and both SerumFX
  ours now, the library's one Patcher placeholder project H's (a plugin fed
  by two).

## Session 95 (2026-10-29): groups in the look, folded tracks slim

The calls: groups recognizable at a glance (a sunken look),
a folded group's tracks still shown, slim.

- **Slim lanes** (`ui/arrange`): `DAW_ARR_LANE` has its own height and
  `slim`; a track inside a folded group (any depth) is a one-row lane, its
  clips thin lines in its colour, its header its name dim (a mute / solo
  on in the accent). Not a place of its own: `daw_arr_lane_at` (rows to
  lanes, a binary search) gives a slim row's folded group, so clicks, hits
  (`daw_arr_hit`), drags and menus act on the group as before;
  `daw_arr_lane_find` / `_of` skip slim lanes (a hidden track still has
  no lane), ↑ ↓ step over them; `daw_arr_lanes_rows` the total. Every
  `lane_h` that meant one lane's rows is its lane's `h` now.
- **Groups in the look** (screen/arranger.c `groups`): in kitty a group
  is a raised panel (the face: its header's rows, a strip down the left)
  holding a sunken well (the groove) with its tracks, nested by depth, put
  under the text (ctui's `CTUI_DRAWN_UNDER`, `SCREEN.under`, begun and
  ended every frame); across the lanes its header's band and the well.
  The groove alone was invisible: it's the test kitty's background
  (#161616), so the contrast is the panel's. Without the look drawn: a
  guide (`│` .. `╰`) down its tracks' headers. Left out under the
  full-screen overlays.
- **Menus painted** (mod_menu.c): their cells were the terminal's
  background, so the wells showed through; now the groove a step lighter
  (kitty leaves a cell of exactly its own background clear) and the
  look's text (an RGB background turned the default text black).
- Checked in kitty in a headless sway on project F (screenshots: the
  panels nested, the percussion group folded to ten slim rows, a menu over them);
  arrange_test's lanes (slim rows, rows to lanes); screens: arrange /
  import (the guides, the slim rows), menus (their colours) differ as
  meant, the rest the same (rackmod flaky: an animated modulator).

## Session 94, later (2026-10-29): SerumFX made ours

Xfer's SerumFX (Serum 1's effects, VST2 "YsfX";
notes/vst-replace.md "SerumFX made ours") measured through the plugin
under wine and made **daw.serumfx** (`engine/effects/serumfx.c`): the
Distortion's Downsample (a plain hold, the first a frame short), the
EQ's two RBJ shelves, the filter's Flg + (half a frame late, half a
period later through c-µdsp's Catmull-Rom line) or a bank of five
band-passes (its Formant-I at the corpus' setting), Serum's mix law (wet
1/2 - cos(pi m) / 2, dry 1 - wet^2), each module's output held to +-4,
the output. `flp_serumfx.c` reads the chunk (zlib of the preset layout:
the parameters at 13408 / 19168, the rack order at 15324, the
compressor's off byte at 15050) by the measured laws; anything else on
a placeholder, reported. On project A's growl stem against the plugin: -48.5
dB residual (the growl chain's first; its comb's saturated wet path not
modelled), -60.2 dB (its second). 34 of the corpus' 36 states ours.
Tests: fx_test's serumfx (the hold, the mix law, the comb's taps, the
bank, the shelf and its +-4, the output; blocks of 1024 / 333 / 7 the
same bits, a hash), flp_test's SerumFX (the two shapes' knobs, the
compressor's byte, a Reverb kept a placeholder). Seeds refreshed.

## Session 94 (2026-10-28): frozen tracks rebuilt -- the Patcher, --live, the gaps

Decided: the imported projects' consolidated tracks rebuilt
from scratch, the bass and drum chains first
(notes/render-tests.md "Frozen tracks rebuilt", notes/flp.md "Patcher").

- **FL's Patcher** (`flp_patcher.c`): its state read -- nested records,
  a node per plugin (its state exactly a slot's 213), ports, cables
  with gains --, the cables at 0 and the plugins off the way from its
  input to its output dropped, a rack with a chain per way through,
  each plugin made by daw_flp_plugin. A plugin fed by two or feeding
  two leaves it a placeholder. All three patches of the render-test
  projects come across (project A's two growl chains and its post chain, project
  B's); `daw_flp_text16` for its UTF-16 names.
- **Ozone 11's Equalizer alone** ("UZAZ"): the Ozone 11 reader as it is
  (its state the same, one module).
- **`import --live`** (`flp_live.c`, DAW_FLP_LIVE, the CLI's flags in
  any order): a render "NAME (consolidated).wav" with muted pattern
  items under it -- its pattern's or its playlist track's name (238 /
  239 now read: `track_name`) -- muted, they play; the muted automation
  under them that moves only their channels or the inserts on their way
  (not the renders') back (`daw_flp_target_owner`); an insert on their
  way with its effects off -- FL's freeze: the render routed back
  through it -- on again unless a render still playing goes through it;
  a render with nothing under it kept.
- **`tools/frozen_census.py`**: each track with muted MIDI, its
  instrument and every placeholder on its way to the master.
- Serum 2 FX probed with Serum 1 FX's state (raw, .fxp, FL's record
  53): refused every way. Trash under wine plays (project A live with it
  0.941 against its exports, -18 dB from the native render).
- Live against the exports (renders -> live): project A 0.959 -> 0.941, project
  B 0.963 -> 0.907, project J 0.975 -> 0.832 (Kontakt silent), project I
  0.908 -> 0.868, project D 0.989 -> 0.989.
- Tests: flp_test's Patcher (a chain past a muted branch, a dead end
  and the knobs; side by side with gains and FL's audio straight
  through; a plugin feeding two; a state not a Patcher's), --live (both
  ways; the pattern's name, the playlist track's; a copy kept; the
  automation; the insert's effects), the Ozone 11 Equalizer alone.
  Seeds refreshed (patcher, live); the fuzzer parses odd inputs live.

## Session 93 (2026-10-28): the caches measured, then playing ahead

**Playing ahead** (notes/daw-threads.md "a", the calls:
transport changes a window late for everything, 50 ms, automatic with
a switch): a1 the project in two plans, the same bits as one (a9fd8d3:
daw_plan_ahead_tracks / _build_ahead / _build_around, OP_TAKE, the
slots; dawbench --split: genproj and the 35 test projects the same
hashes); a2 the engine split, the transport moved to the ahead side
(engine_ahead.c) and the live side replaying its records (27dec35,
d19f183); a3 the ahead side on a thread of its own, a window ahead
(1b325ff); a4a a track handed over when it's played -- live a window
later, its instances kept across the plans -- and on by default
(78d1f48). project A live at 64 frames: off p99 1588 / max 4878 us against
1333 on 8 threads, 66.8 % CPU; ahead p99 250 / max 765, one realtime
thread, 20-36 % CPU, never late. With a4a on by default (50 ms ahead, 64
frames, play --stats over 20 s, the heaviest converted project): p50 121 /
p99 252 / p99.9 381 / max 503 us against the 1333 us quantum, 20.3 % CPU,
never late. A track changes sides by rebuilding the whole song: a rebuild
keeping its instances takes ~1 ms (0.7 on the largest project), ~840 ms
from scratch (a device's init is the cost). Live -> ahead waits while the
ahead thread runs: the ahead side would start on an instance the live side
still plays a window behind. Checked by an experiment, not kept: every
suite with every engine split (W = 0) gave the same results, but the cases
picking the MIDI track after the install (that track went ahead; a4 fixed
it). Left: a4b (tracks back ahead at a
stop), a5 (the ahead plan on a pool), a6 (more measured), then the
convolver's own spike (dsp-cache.md k6).

The caches:

notes/dsp-cache.md (outside advice on cache and AVX-512,
refined; k0-k2 measured here). dawbench (5f32a89): `--census` (states
by device type through the new `daw_plan_instance_size`, the buffers),
`--evict MB`, `--gap US [--spin]`, `--pin`, with `--threads` the pool's
summed work; and `DAW_RENDER.cut` set, so `--block N` renders N-frame
blocks again (session 89's grid had made them 1024-frame blocks handed
out in pieces), `--grid` the old shape -- genproj's hashes the same
both ways. Found: a cold block +120-155 us at any size; live at 256
the cost is mostly the clock waking from idle (perf: 4.58 -> 3.91 GHz),
not the caches; padding the buffers' stride and a home thread per task
tried and reverted (no gain / a loss). The test projects: up to 99
MB of state, nearly all the convolver; `stage_run`'s whole long-stage
multiply-add in one block is a 2.5-4 ms block every 4096 frames (project A).
Serum 2's helpers: ~4 % of a core each, +38 % with the L3 emptied.

## Session 92 (2026-10-28): a cleanliness pass -- folders, files split

The layout rules re-run over the tree now that the grunt work is done
(decided). **Folders** (43cdaf5, pure moves, every #include
rewritten from where it resolved before): src/engine/ keeps its own
machinery, its devices into effects/ (27), instruments/ and midifx/
(Ableton's three kinds), the plan into plan/; src/import/ a folder per
format (flp/, khs/, dawproject/, sfz/); src/io/plugins/ (the VST3 host
side); src/ui/arrange/. `make boundary` recursive over src/engine/, the
VST3 check over src/ but src/vst3/. CLAUDE.md "Files" says where a new
file goes.

**Files over ~1100 lines split by concern** (four helpers in worktrees
of their own, merged): main.c into src/cli/ (main.c, cli_project.c,
cli_render.c, cli_play.c, cli_plugins.c; daw_cli_*), project.c's writer
into project_write.c, khs_build.c's containers into khs_racks.c,
plan_build.c's gains and what's heard into plan_gains.c, engine.c's UI
side into engine_ui.c (engine_internal.h: the struct, the commands;
daw_engine_input kept beside daw_engine_process, which it inlines into
-- checked by disassembly against the old build), synth.c's and fm.c's
descriptions into synth_params.c / fm_params.c (the per-sample paths
whole), screen_internal.h over three headers (the state, the device
part's, the Arrangement's), mod_view.c's menu into mod_menu.c,
roll_view.c's edits into roll_edit.c. Largest left: effects.c 1074,
khs_build.c 1030, fm.c 1033, flp_auto.c 1014.

Checked: make check (lint 0 new), tools/screens.py against 43cdaf5 and
the moves against their parent (every case the same; one run in four
showed a highlight a frame off, the harness's timing), tools/fuzz.py
all --replay clean, make winhost, `make bench` the same hashes
(dubstep's render maybe 0.5-1 % slower, house and dnb in the noise).
bridge_test's plugin text (line 215) failed a few times while four
make checks ran at once (load 36 on 16 cores): a round trip with a
timeout, on a path nothing here touched; 20 runs quiet all passed.

## Session 91 (2026-10-28): muted clips, FL checked against itself, Receive, the Duck

Notes from trying the converted projects. **Muted clips**:
`DAW_CLIP.muted` (Ableton's clip activator: `0`, the clip's menu; an
undo step), skipped by the score and the audio regions, carried by
copies, splits, ranges and comps, saved as `"muted": true` (only when
set), drawn grey "(muted)"; FL's muted playlist items now muted clips
(their notes kept, the song's length what plays, what's counted
counted once). plan_test, project_test, flp_test.

**FL checked against itself** (`tools/flp_verify.py`; `import --map`
writes which track / device each insert, slot and channel became):
project F's pre-master as FL has it (its Multipass off at 0 % in FL
too: bit-identical with and without). Fixed from what the 34 projects
showed (notes/flp.md "Checked against FL"): an insert's routes
past its parent (FL sums every route that's on) were dropped -- now a
**Receive** (`daw.receive`, a track's audio summed in at a gain) at the
start of the other bus's chain, the master's too; FL 26.1's slot index
with bit 8 set (two plugins of project H dropped); a sidechain into the
master never wired, and one into an effect with no side input (saved,
dropped on reading back) -- now the first effect that takes one; an
audio clip channel played by a pattern's notes -- its sample on our
sampler on a track of its own. The checker clean on all 34; project.json
saved again the same text on all 34.

**The Duck** (decided: a sidechain drop-in keyed by the kick's
audio, for volume-only ducks): c-µdsp's `fx/onset.c` (its
52740ce), `daw.duck` (onsets of its key
bus each play its curve once, resting at its end -- no pumping without a
kick; points drawn in the LFO editor), the import's kick (the outermost
playing insert named kick, else a channel) keying every plain or split
LFOTool duck off the kick's own path. project F's bass: -48 dB from
the MIDI-retriggered rack (the notes on the kick there), -15 dB unkeyed.

Found on the way: the effect picker held 32 entries, so on a MIDI track
it stopped at the Disperser -- Imager, Dynamics, Vintage Compressor,
Maximizer and the Audio Effect Rack couldn't be picked, and the screens
cases meant to add the rack added the Disperser. DAW_UI_PICK_MAX 96;
the cases' keys counted to what their comments say; a `duck` case; the
`arrange` case mutes a clip and undoes it.

## Session 90 (2026-10-27): packages, the Projects view, the test projects converted

For "production" use (the calls: a converted FL zip is a folder
plus a .tar.gz beside it, like FL's zipped package; our own gzip on
ctui's deflate; the browser a start screen and ctrl+O).

**Packages** (`src/import/pack.c`): `ctui-daw pack FOLDER [OUT]` and
`unpack PKG FOLDER`; SONG takes a .tar.gz (unpacked into the cache's
packages/ for render / play / tree, marked once whole; on the screen
into the folder beside it, which is then the project). ustar with pax
past 255 bytes; gzip members of 512 KiB of tar (ctui's fixed-Huffman
deflate where smaller, else stored), each member's deflated length in a
"CD" extra field (BGZF's way) so reading is member by member in bounded
memory; a plain one-member .tar.gz (GNU tar's) read whole up to 1 GiB.
Files keep their times (a project's Saved, its package's freshness).
Refused: absolute paths, "..", links, a folder not empty. GNU tar and
gzip read ours, ours reads GNU's (ustar, gnu long names, pax). ~35 MB/s
packing (project D: 107.5 MB in 92.1, 3.1 s; GNU tar -6: 85.7);
unpacking 0.7 s. pack_test (round trip, long paths, members, broken and
cut-short packages, escaping paths), the fuzz harness `pack` (its first
run: OOMs from a forged trailer size -- now bounded by deflate's 1032:1;
9 min clean since).

**FL's paths re-rooted** (flp_file.c): a loose .flp's sample not beside
it is looked for at FL's own path, the drive letter dropped, below each
folder the .flp is in (nearest first), then with leading folders
dropped down to folder + file -- never the bare name ("SNARE
(consolidated).wav" names a different sound in every project). Project
M's seven missing samples all found (C:\<samples folder>\..., C:\<projects
folder>\SAMPLES\...), Project_1's Audio/ three of seven. flp_test: found
under Users/x/Packs, then under Packs.

**The Projects view** (`src/ui/projects.c`, `src/ui/screen/projects_view.c`):
config.json's `"projects"` (default ~/Music/ctui-daw) a row each --
BPM, length (the tempo map's segments), tracks, size, saved, packed (✓ /
older); groups (folders holding projects, an EP's) first; a package
alone. Enter opens behind (an open job beside the import's: IMPORT_KEY,
Esc stops it; unsaved changes ask once), a package alone unpacked
beside it first; p packs behind (PACK_KEY; a save doesn't wait for it),
s sorts, r reads again. `ctui-daw` without a song opens on it when there
are projects (none: as before, so every starter screen is the same).
ctrl+S's first folder and Export's default under the projects folder.
`daw_project_peek` reads a project.json's summary (23 entries listed
in 87 ms from the test folder). projects_test; the screens' new
`projects` case (a project, a group, a package opened); every other
screen the same as HEAD's.

**The test projects converted** (`tools/fl_convert.py SRC [DEST]`):
A projects folder's 34 FL projects (31 zips, 3 loose .flps; Backup/
autosaves, stems and remix-package zips left out) into ~/Music/ctui-daw,
subfolders mirrored (an EP's folder, an album's), FL's X/X.flp folded: 12
GB of folders, 31 packages; all load, all packages gzip -t / tar t
clean. Imports keep only the samples played (project E's zip holds
another song's stems: 501 MB -> 7 MB). Still missing: Project_1's four
V_RIOT foley hits (FL's path C:\<samples folder>\V_RIOT_sample_pack\..., on
disk one folder deeper), project C's drums MIDI (consolidated)
and SNARE (consolidated)_4 (nowhere on the drive).

## Session 89, final (2026-10-27): a stem's fader moves with its frames

Project B's chops track (no devices, one clip, a volume lane) read -18.5
dB: one 0.4 s stretch 6.9 dB apart -- its volume's step from -6.9 to 0
dB at tick 218880 (85.50 s at 160 BPM) came 0.42 s early in the real
render, on time in ours. Bisected to pre master (where it sums: the
real one's plugins late by that much). A track's stem is delayed to the
master's latency, and its fader's gain went on after that delay -- a
move landed early by however late what follows the track is. OP_STEM
now applies the gain to the frames it's for, then delays (a freeze's raw
stems as they were). Every exported stem of a track feeding a late group
or bus had its fader moves early by that much. plan_test: a fader's step
on its frame on the master with another track or a sibling late, and on
the track's own stem with its group late (it fails before).

## Session 89, end (2026-10-27): the Frequency Shifter's low cut goes with the shift

Project D's hihat (the percussion group's top contributor): its kHs Frequency
Shifter (+20.6 Hz) ours 8.4 / 4.2 dB short at 31-125 Hz. Measured
through the plugin on noise: no low cut shifting up; shifting down the
cut session 88 fitted at -769 Hz (97.7 Hz), but its corner goes with the
shift -- the same curve over f / shift from -100 to -3000 Hz (-20 dB at
2 %, -4 at 10 %, flat from 17 %). daw.shifter: the cut only shifting
down, at 0.1271 x the shift (97.7 Hz at -769, as fitted). The hihat's
lows the plugin's (-8.7 / -4.4 -> +1.8 / -0.2 dB); its residual stays
(+4.9 dB on its own): the shifted signal's phase is the plugin's
Hilbert pair's, not ours -- 70-80 deg an octave apart, not a delay nor
the oscillator's start. fx_test: the cut at -769 and -3000, none at +20.

## Session 89, after (2026-10-27): the Pitch Shifter's dry / wet at equal power

The kHs Pitch Shifter on the SNAREs (-12 st, mix 16.9 %): ours 1.4 dB
under the plugin. Its wet within 0.2 dB at 100 %; its blend not a
straight one -- at 50 % the plugin -0.4 dB, a straight blend -3.6; the
dry's share fitted 0.67 / 0.960 at 50 / 16.9 % (cos of a quarter turn's
share: 0.707 / 0.965). daw.pitchshift's dry / wet now cos / sin: the
snare's -0.1 dB the plugin's -0.1. In the songs project I's bass layer
-1.39 -> +0.01 dB; the SNAREs a little louder than the real ones now
(project D +0.73 dB): the Snap Heap's first Convolver lane +0.7 dB,
which the old blend had hidden -- a 0.16 % slice of its sample at 238 %,
the size law (-3.5 - 6.4 log size dB) fitted on whole samples 0.6 dB off
for it (and its fades and feedback on 5 ms off at small sizes). fx_test:
50 % on noise keeps the level; the render's hash.

## Session 89, last (2026-10-27): the render's blocks on the song's grid

Project G's fill-bass tracks, the worst in the eight projects (+0.6 dB
residual), play the same Serum 2 with the same state and notes on both
sides. Its sound moves with its blocks, and the render's blocks were
cut where the pre-roll ended: at the plan's latency -- different for the
real plugins and ours on another track (pre master), so every boundary
after moved by it. `render.c`: every block goes in on the song's own grid
(DAW_MAX_BLOCK from its start), whatever the latency, a range's start
or what a caller asks for at a time -- a block across the frames
dropped or past what's asked rendered whole, the rest carried (main and
stems) to the next call. `r.cut` keeps the old cut at a call's end for
what changes things live between calls (plan_test's and midifx_test's
live renders). The fill bass real against ours: bit-identical. The real
renders re-made too (st_keep10): project G's master -6.3 -> -19.3 dB,
project B's -13.6 -> -23.0 (its basses were this: -8.2 -> -33.1), project K's
-20.4 -> -21.4; every Serum 2 track bit-identical. plan_test: a device
playing its block's length the same with another track 100 frames late
and read 4096 or 777 at a time (it fails on the old render).

## Session 89, later (2026-10-27): the Transient Shaper's followers on audio

Project D's first SNARE Transient Shaper (attack +100, sustain -100,
pump 100, speed 1.72) -10.6 dB in context. On the snare alone the
residual sat in the tail: 3-5 dB bumps fired onsets in ours, not in the
plugin. The model's followers were fitted on DC only (session 75), where
nothing crosses zero; probed with bumps on tones (60, 150, 400 Hz), the
plugin let a +3 dB bump through as nothing, ours as +1.2 dB (+4: 0.7
against 2.7). Refitted at once on DC steps (attack, sustain, pump at
two speeds, a mix), the tones and the snare's own renders: the level's
fall 0.07 -> 0.44 ms, the slow part 0.27 -> 0.45 ms at 64.5 % (was
84.9), the slow follower 7.9 ms up / 16.9 down (7.2 / 15.5), the pump
31.4 dB at the power 1.22 (33.6, 1.34). The device in context -10.6 ->
-19.1 dB (its level +0.56 -> +0.01); the snare with pump alone -18.9 ->
-31.8; the tones 0.55 / 1.00 -> 0.47 / 0.49 dB rms at 150 / 400 Hz;
the DC steps the same or better but the mix (0.72 -> 0.86). The songs:
project J's KICK -20.9 -> -23.1, project K's inserts 1.6-3.2 dB, project G's
SNARE -29.9 -> -34.0, project D's KICK -27.9 -> -29.3 (its post-kick bus
-34.1 -> -32.3). fx_test: its hash, the sustain's first ms within 1.5.

## Session 89 (2026-10-27): Multipass's dry, the 3-Band EQ's shelves, Kilohearts' knob ranges

Project D's SNARE Snap Heap, its third lane (a nested Snap Heap,
"VR - ALL IN ONE": seven lanes, two Multipasses, eight macros) taken
apart against the real one, then the devices off measured through the
plugins.

- **A Multipass's dry is its crossover's sum**, not its input: at mix 0
  the real one gives the input through its crossovers whatever its lanes
  hold (-100.5 dB against our split with its bands bypassed). A rack's
  `dry_bands` (saved as `"dry": "bands"`; `plan_build.c`'s `dry_of`):
  its dry through a crossover of its own, a copy of the first band split
  in its first chain (`DRY_ID`, that split's points reaching it live
  too), the bands summed. The Multipass import sets it. The OTT
  Multipass at 39 %: +0.7 -> -38.7 dB.
- **Kilohearts' 3-Band EQ is two shelves, not a crossover**: RBJ's (c-µdsp's
  shelves) at Q 0.6 exactly, at the splits, at the low's and the high's
  gains less the mid's, the mid a gain over it all -- little phase (-13 deg
  at its split; our crossover turned 178 deg there, which cancelled
  against the dry). daw.eq3's new "shape" (`DAW_EQ3_SHELVES`; the
  crossover stays the default, Ableton's): the plugin's impulses to
  -98 .. -138 dB in seven settings; the import shapes it so; the low
  split from 20 Hz (theirs from 25).
- **Kilohearts' knob ranges, all measured** (vst3host's `sweep` on each
  plugin, its own texts; `khs_build.c`'s KNOBS, what a macro or
  modulator moves): Gain +-30 dB (ours +-36: the snare's Drive macro
  0.9 dB off), Filter +-12 dB and 20 .. 20480 Hz, Delay 10 ms .. 5 s,
  Reverb's decay from 0.5 s, the 3-Band EQ +-16 dB. The rest were right.
- The nested Snap Heap's lane 2 (+0.9 dB residual) -> -28.3; the whole
  Snap Heap -0.4 -> -21.3 dB. Found on the way, the real one's: an
  all-muted parallel pair after a pair whose last lane plays is silent
  (else it passes through); a snap-in "enabled": false inside it still
  colours (which one not found). Both only in our dissection: the
  project mutes nothing.
- The songs: project D's SNAREs +0.7 / -0.3 -> -3.5 / -4.0 dB, the
  master -7.7 -> -7.9; project J's snares too (master -13.5 -> -14.6);
  project G's bass layer -3.5 -> -15.3. A kHs Pitch Shifter
  decorrelates whatever changes before it (its grains): in context the
  SNARE's devices measure only with it bypassed on both sides -- the
  first Transient Shaper -10.6 dB, the Snap Heap -15.7, the Distortion
  -24.1, the second Transient Shaper -34.5.
- Tests: split_test's dry through the bands (mix 0, saved, a split point
  moved live -- broken on purpose, it fails); fx_test's shelves at the
  plugin's own levels, block sizes the same bits, their hash; khs_test's
  ranges, the Multipass's dry, the 3-Band EQ's shape.

## Session 88 (2026-10-27): Kilohearts' Convolver and Frequency Shifter, measured

With the real Convolver hearing its impulse at last, project D's
SNARE Snap Heap taken apart lane by lane against the real one (each lane
muted in turn, then each snap-in off) and the two devices that were off
measured through the plugin, one knob at a time, on clicks and tones.

- **The Convolver** (`src/engine/convolver.c`): its **tone** is a tilt of
  4 dB an octave at +-100 % round 700 Hz, flat under 25 Hz, minimum
  phase (a cepstrum's fold, one transform over the response), outside the
  feedback's loop and not renormalised -- ours was two +-6 dB shelves at
  1 kHz inside the loop, renormalised (-23..-40 dB of the plugin's now).
  Its **feedback** loop is the predelay and 65 frames more
  (H / (1 - g H z^-(d + 65)), g the knob over |H|'s peak: -97 dB on the
  plugin's own response); ours had the predelay alone. Its **fades**: the
  attack a quarter sine, the fade out exp(-5.36 u^1.657) (1 - u)^0.069
  (within 0.007), each made up for by the energy it takes on its own --
  ours was a line and a renormalised whole. The response normalised
  before them.
- **Its loudness on import** (`khs_build.c`): the plugin 3.5 dB under
  ours and quieter as it's stretched (size^-0.32 in amplitude from 60 %,
  the same under; 25 .. 300 %): the import sets our gain. Left: a
  start trim (+1 dB), very short slices (+0.4 .. 0.6), its anti-imaging
  above a stretched response's band (ours -58 dB, the plugin's -100).
- **The Frequency Shifter** (`src/engine/shifter.c`): what a shift
  down moves below 0 Hz goes (the shifted signal's positive frequencies
  only, through a second Hilbert pair: -40..-51 dB, the plugin's -52..-73)
  instead of folding back at full level; near 0 Hz its low cut, a
  2nd-order Butterworth at 97.7 Hz less 5.25 % of what it cut, 0 dB
  above (within 0.53 dB). Ring mode as it was.
- project D's SNARE Snap Heap: its first lane (a Convolver) +6.8 dB /
  residual +5.5 -> -21 dB; its second (Convolver, Shifter, Transient
  Shaper) +23 dB -> +1.7 (the shifter's start phase left); its third (a
  nested Snap Heap of Multipasses, macro-driven) not yet. The real Snap
  Heap's mutes: a serial lane muted passes through, a parallel group all
  muted passes through (ours: silence; the import never mutes, noted).
- Tests: convolver_test's fade out, feedback and tone at the measured
  laws; fx_test's shifter past 0 Hz and near it (its render hash);
  khs_test's Convolver gain.

## Session 87, last (2026-10-27): a message loop under wine

The real Kilohearts Convolver had never had its impulse under wine: it
loads the sample a state names from a message it posts itself once
active, and the wine helper's main thread never served its messages
(it sat in ReadFile on the pipe; the offline settle a Sleep). A click
through it came back a click (-67 dB after 10 ms). project D's
hihat, measured with it, was "ours 1247 frames late, -5 dB": ours was
right -- with the impulse in, the two peak at the same frame, within
2.5 dB a band (ours darker above 8 kHz, the tone's curve), -5 dB apart.
Snap Heap and Multipass hold Convolvers as snap-ins too.

- **The helper's main thread a message loop** (`src/vst3/hosting_win.c`):
  GetMessage, the requests posted to it by a thread reading the pipe
  (WM_REQUEST), as a Windows DAW's UI thread; `idle()` serves the
  messages bar the requests for its while (MsgWaitForMultipleObjects).
- **vst3host settles** (`tools/winhost/vst3host.c`): 50 ms of its
  messages after activating (VST3HOST_WAIT_MS another): its Convolver
  measurements were without the impulse too.
- Tests: the test plugin's late latency (a state's second double of 2)
  under wine is a thread timer (SetTimer, dispatched only from a message
  loop), so bridge_test's "said from its run loop" runs there too -- it
  failed (0) with the old helper.

## Session 87, later (2026-10-27): Multipass for real, a split's latency

The real plugins' renders had never had Kilohearts' Multipass in them:
it has 6 output buses, the helper refused past 4 and a plugin that fails
passes its input through -- silently.

- **Buses past four** (`src/vst3/hostcore.{c,h}`): up to
  `DAW_VST3_BUSES` (64) each way; the first four are the DAW's, the rest
  are deactivated, each with a buffer of its own (`spare`: silence in,
  output dropped). Multipass loads with its state.
- **A plugin that didn't load is said**: `render` and `export` print
  "a plugin didn't load, played through" with the reason.
- **Bands at linear phase** (`DAW_RACK_BANDS_LINEAR`, devjson
  "bands_linear", a rack option): c-µdsp's crossover FIRs as partitioned
  convolution (128-frame blocks), each band its low pass less the one
  below, the top the delayed input less the last; 784 frames late at
  48 kHz. Built for Multipass from its magnitudes, wrongly: its impulse
  (snap-ins off, the bands flat) starts at 784 with nothing before it --
  our IIR crossover (DAW_RACK_BANDS) exactly (-127 dB) behind a pure
  delay, its latency. The import keeps DAW_RACK_BANDS and now mutes a
  muted band's chain (measured silent). project A's Multipass alone against
  the real one: -0.2 dB -> -15.0 (snap-ins off -37.9).
- **A split's latency compensated**: `OP_SPLIT` ran its bands instance
  inside the op, so plan_latency.c left its latency out -- now the
  banded split's instance counts (found by split_test's new case).
- **A latency the state moves, taken at once** (hostcore.c's
  `set_state`): the helper read a plugin's latency at activation, its
  state loaded after. Multipass (0 -> 784), Snap Heap (1366), kHs Pitch
  Shifter (960 -> 1920) and Phase Plant say the new figure right after
  setState with no restart asked for: never compensated in a render.
  Ozone 11 and its Imager ask (kLatencyChanged), read again later from
  the edits' flush: a render's plan took it or not -- project A's 2nd snare not
  the same twice, the snares ~1700 frames off in projects J / D.
  Now read again (deactivated, activated) before the state's reply.
- **Offline, a load waits for a latency said later**: Serum 2 asks for
  its restart from its run loop 0-2 ms after setState (7 or 14 frames),
  after the reply -- project B's bass layer rendered two ways (-3.1 dB
  apart). An offline load now gives the plugin DAW_VST3_SETTLE_MS (50)
  after setState, its run loop served (Linux; a wait under wine), the
  figure taken before the reply: four renders the same.
- Tests: bridge_test's many buses (Linux and wine: a 6-output plugin,
  its aux buses 9.0, never in the DAW's); split_test's linear bands
  (sum exact, 784 late, -0.5 / -24.6 dB at the edges, saved); khs_test's
  Multipass muted; bridge_test's latency from a state (the
  test plugin's second double: the figure at once, no restart; 0 before;
  2, asked from its next timer tick, as Serum 2: 0 before).

## Session 87 (2026-10-27): a rack's modulators as late as its input

Decided (session 86's question): a rack's modulators follow its
input's lateness the way an automation lane does.

- Each rack's shift is its inner instances' earliest `in_lat` (its split
  points' instance too). While playing, its ticks are on the song's grid
  that many frames back (the beat too, at this tempo), so a synced LFO
  lines up with the audio it moves however late that comes. A rack that's
  never ticked (a render's) first ticks where its input reaches the song's
  start, so a free LFO starts with its audio. Stopped, the shared clock as
  before. The notes its ear hears are heard `shift` frames later.
  With no shift anywhere the ticks are where they were.
- Tests: modulator_test's shift (a 72-frame lookahead ahead of the rack:
  its stem the same as without, synced and free; failed before, 288 / 432
  samples) and the envelope's notes heard as late (992 before); the
  latency test's synced LFO at an eighth (its beat had no edge in the
  window).

## Session 86 (2026-10-26): Windows plugins under wine, through the bridge

`notes/render-tests.md` "The real plugins beside ours": the
idea -- pieces of a project rebuilt through our bridge for tighter
comparisons than whole songs against FL's exports.

- **The bridge under wine** (`src/io/wine.c`, `src/vst3/*_win.c`,
  `src/vst3/hostcore.c`): with `$CTUI_DAW_WINE` naming a prefix, its
  `Program Files/Common Files/VST3` is searched and a bundle with a
  Windows module is scanned and hosted by `ctui-daw-vst3.exe` (the helper
  built with mingw, `make winhost`) run by wine. The block a memfd, the
  control channel a pipe each way, a block's wake a byte on a pipe each
  way where Linux has futexes (wine runs no futex of a Windows
  program's: its syscalls are trapped); wine's server opens a program's
  files, so the helper opens the DAW's own descriptors as
  `Z:\proc\<the DAW's pid>\fd\N`, the DAW keeping its copies until the
  helper's up (`/proc/self` worked only when the wineserver had been
  started by the same process and inherited them). ~7 us a round trip.
  hosting.c split: the instance's part portable (hostcore.c: buses,
  setup, a block, the requests, the controller kept up, its edits), the
  Linux helper's loop and the Windows one's around it; the Windows one
  has no editor and no run loop, its edits from a thread of their own.
  A scan's class ids in text order (Windows' are COM's:
  `daw_vst3_tuid_com`, vst3host's own swap onto it).
  `$CTUI_DAW_WINE_DISPLAY` lends an X display (iZotope's want one
  loading). `vst3proto.h`'s framing on pipes too (the wine bridge
  ignores SIGPIPE).
- **`ctui-daw import --keep-plugins`** (`DAW_FLP_KEEP_PLUGINS`): an FL
  project's Kilohearts and iZotope VST3s kept as themselves --
  placeholders played where installed -- not ours; OTT and the other
  VST2s in a VST3's clothes stay ours. The same project rendered both
  ways: ours measured against the plugins in place.
- **Found by it, fixed: a send delayed its track** (`plan_latency.c`): a
  track sending to a return already later than it was delayed in place
  to the return -- its fader, its group, every track mixed after it (each
  track sends to every return, at 0 too). In project A every track after its
  late SNARE ran 1623-1718 frames late, the plan's latency 3509, and a
  group's output hung on unrelated tracks' latencies (its rack
  modulators against later audio). Now the send's copy is delayed, the
  track stays as early as it is.
- The rack modulators' ticks on the song's own frames while playing
  (modulator.h): a render's from frame 0 were already; a seek's now too.
- Tests: bridge_test's cases on the suites' plugin built for Windows
  under wine (`make test-wine`: 49); flp_test's khs (kept, not ours);
  plan_test's compensation (a send after a late one: its track and group
  on time; failed before the fix); modulator_test's latency.

## Session 85 (2026-10-26): Kilohearts' Bitcrush

`notes/render-tests.md` "Kilohearts' Bitcrush": the plugin
measured through vst3host, built as daw.bitcrush (bitcrush.c), the
import's for every kHs Bitcrush (khs_build.c; an ADC / DAC quality
between off and full reported).

- The wet at 4x (c-µdsp's os.h): the 44.1 kHz filter, the ADC (the
  filter at the rate, on from 50 %), a hold at the rate -- its value
  taken where the edge falls, its steps band-limited (a BLEP over 8
  samples either side) --, each held value dithered (uniform) and
  rounded to 2^-(bits - 1) by quantize's share, the DAC, the 44.1 kHz
  filter again. The filters analog prototypes (four zero pairs, four
  pole pairs) fitted to the plugin and mapped matched; the dry 8 frames
  late (7 with the ADC off), latency 11 / 10.
- Against the plugin: within 1 dB per band at six of the corpus'
  settings (the placeholder up to +15.5 dB); projects I and A render the same
  with it.
- Tests: fx_test's bitcrush (latencies; 0.3 at 4 and 3.5 bits, quantize
  half; a 6 kHz hold's droop and images; the ADC's -45 dB on a 5 kHz;
  the output filter at 19.8 kHz, the plugin's -9.44; fully dry the input
  late; blocks of 1024, 333, 7 the same bits); khs_test's bitcrush.

## Session 84 (2026-10-26): Kilohearts' Distortion's oversampling

`notes/render-tests.md` "The top end, looked into": above 16
kHz the renders were bright mostly where a kHs Distortion sits -- the
plugin's filters a wall from 20 kHz on its whole output, ours without.
Decided: build it.

- daw.saturator: "oversampling" appended (off, 4x, Kilohearts). At 4x
  (c-µdsp's os.h) the curve, the dry / wet and the follower run at four
  times the rate, the gains gliding a frame at a time; Kilohearts adds
  the Distortion's filters after (c-µdsp's sos.h, 6 biquads fitted so
  that the halfbands and they are the plugin's impulse response 11
  frames later, -52 dB). Its latency: 0, 5, 14 (the plugin's 3 + 11).
- The import (khs_build.c): a Distortion at Kilohearts.
- Against the plugin, driven: -14 dB off -> -23..-30 dB; the renders at
  20 kHz project L +9.4 -> +5.9 dB, project K +4.6 -> -1.5; render times as
  before. c-µdsp: fx/os.c, fx/sos.c.
- Tests: fx_test's saturator oversampling (the latencies; Kilohearts'
  small-signal response -0.6 / -6.6 / -30.9 dB at 10 / 20 / 22 kHz; a
  hard clip's fold-back at 13 kHz -13.5 dB off, -54 at 4x; blocks of
  1024, 333, 7 the same bits); khs_test's Distortion defaults.

## Session 83 (2026-10-26): FL's mixer EQ

`notes/render-tests.md` "The top end, looked into". The
inserts' own EQ, reported "left out" in every render test, now an EQ
Eight after the insert's slots when one of its three levels isn't 0:
a low shelf, a bell, a high shelf.

- flp.c reads 225's `0x1fd0-2` (levels, hundredths of a dB),
  `0x1fd8-a` (frequencies) and `0x1fe0-2` (widths) into FLP_INSERT's
  `eq_level` / `eq_freq` / `eq_width` (defaults 5777 / 33145 / 55825,
  17500; `eq` gone). flp_mixer.c's `mixer_eq`: the frequencies
  DawVert's law, `10 x 1600 ^ sqrt(raw / 65536)` (90 Hz, 1.9 kHz,
  9 kHz the defaults), the widths as Parametric EQ 2's, the shelves'
  curves guessed (the VM pins them); reported "the inserts' own EQ:
  EQ Eight (its widths and curves guessed)".
- The render tests: project J 0.971 -> 0.974, project D 0.985 ->
  0.988, the rest within 0.002.
- Tests: flp_test's mixer -- VERB's -18 dB high shelf from 3.7 kHz: an
  EQ Eight after its reverb, that band the only one on.

## Session 82 (2026-10-26): FL's mute bit

`notes/render-tests.md` "Found on the way: FL's mute bit".
A reported "Kontakt is frozen" is FL's Consolidate: the part rendered to
an audio clip on a track beside the MIDI, the MIDI's playlist items
muted. FL 25-26 mute an item with flag **0x2000**; the import read
0x1000 (on clips that play: project A's whispers). The render tests had
played every consolidated part twice (live and its render) and left
project A's whispers out.

- FLP_ITEM_MUTED 0x2000 (flp_internal.h); muted automation clips and
  audio channels' placement follow it.
- The render tests again: closer to the exports in five of seven
  (project J 0.959 -> 0.971, project K 0.811 -> 0.892, project I 0.879 -> 0.910),
  renders up to 4x faster; project L 0.964 -> 0.955 (its muted bass
  MIDI, no render beside it: open).
- Tests: flp_test's playlist -- a 0x1000 item plays, a 0x2000 one is
  left out.

## Session 81 (2026-10-26): Kilohearts' leftovers

`notes/vst-replace.md` "The Kilohearts leftovers": each
measured through vst3host, ours through a device renderer.

- **daw.delay**: "pan law" appended (id 17): balance (ours, the wet
  balanced) or into lines -- Kilohearts' Delay's: each line's input at
  sqrt 2 x the equal-power gain of the side it's heard on (crossed, the
  left's at the right's), the repeats as they come, the dry untouched.
- **daw.limiter**: "release law" appended (id 5): gain (ours) or level
  -- Kilohearts' Limiter's, over c-µdsp's new UDSP_LIMITER_LEVEL: the
  level over the ceiling held over the lookahead, a triangle over it for
  the attack, a release toward the held (the input's) level at a
  half-life, the larger; a frame less late. A "2 ms" lookahead appended
  to its list (Kilohearts' at every rate: 95 frames late at 48 kHz).
  Against the plugin on the drum / chord material: +20 dB 1.79 -> 0.016
  dB, at a 100 ms release 5.55 -> 0.010, +6 0.57 -> 0.007.
- The import (khs_build.c): the Limiter at the level law and 2 ms; the
  Delay's pan into its lines; a synced Delay's or Reverser's division
  we lack (7/32, 5/32, 5/16) as ms at the song's starting tempo (the
  state's ms was stale; DAW_KHS_BUILD's new bpm, flp_khs.c's
  daw_flp_start_bpm), reported with the ms; the Filter's band pass
  peaking at its Q (RBJ's constant skirt, measured: EQ Eight's output 20
  log10 Q; the shapes 0.01 dB). The relevant corpus: 255 of 262 as
  before.
- FL's start values (notes/render-tests.md, the render
  tests): event 216 -- the controls FL starts the song at, an automated
  one's first value -- now applied after everything, over 225's saved
  values; two of the tests' masters (automated) had read at half
  travel, -17 / -36 dB. flp_test's mixer: the master at 216's 0 dB, not
  225's half.
- Tests: fx_test's delay (into lines on impulses: the plugin's gains),
  limiter (level law: 95 frames late, the input under the ceiling,
  never past it, blocks of 1024 / 333 / 7 the same bits); khs_test's
  delay (7/32 at 140 BPM 375 ms), reverser (5/32 at 120 BPM), limiter
  (2 ms, level), filter (a band pass's output). c-µdsp's dyn_test.

## Session 80 (2026-10-26): Ozone 11's Vintage Compressor and Maximizer

`notes/vst-replace.md` "Ozone 11's Maximizer, first look" and
"Ozone 11's Vintage Compressor, measured and built". Decided:
the Vintage Compressor first, the Maximizer (IRC IV: spectral) after.

- **`daw.vintagecomp`** ("Vintage Compressor", src/engine/
  vintagecomp.c; one a channel in a mid / side rack, as
  daw.mbdynamics): Ozone's knobs and ranges -- threshold, ratio, attack,
  release (30-150 ms), mode (sharp / balanced / smooth), the key's high
  pass (20-400 Hz), bell (800-9000 Hz, +-8 dB, Q) and high shelf (4-12
  kHz, +-8 dB), auto gain, output -- over c-µdsp's new UDSP_VCOMP: a
  feedback compressor (the detector reads the output through the key's
  filters) with an analog peak detector, charged at 0.45 x attack while
  the output is above it, leaking at 10 + 0.53 x release always; its
  slope ratio - 1; balanced a 2.5 dB knee, smooth fitted on one setting
  (the threshold 7.3 dB up, 0.71 of the slope, an 8 dB knee); the bell
  at half its gain and 0.84 x its Q, the shelf at twice its gain, Q
  0.5; auto gain the input's and the output's mean |x| over 500 ms, their
  ratio the makeup. Idle: the detector and meters decay as on silence.
- The import (flp_ozone.c): the Vintage Compressor a mid / side rack of
  two (the "Aux:" keys the side's, a bypassed channel an empty chain),
  "Makeup Gain" the output; smooth, a soloed sidechain, the stereo mode
  (its link not measured) or the module's auto gain approximated,
  reported. Against the plugin: the module alone on the drum / chord
  material 0.10 dB at +6 dB (the dry 0.65), 0.22 at +9.5; the template's
  chain with it (the Maximizer bypassed in both) 0.13 dB (unchanged: at
  the material's level it doesn't act), 0.26 at +6. The relevant corpus:
  255 of 262 as before, all 243 Ozone 11s with it ours (486
  daw.vintagecomp), only the Maximizer a placeholder.
- Tests: fx_test's vintagecomp (under its threshold untouched; 12 dB
  over at 4:1 -9.2 dB, the auto gain back to 0, smooth gentler, a bell
  on the key more; blocks of 1024 / 333 / 7 the same bits, a hash);
  flp_test's Ozone 11 (the Vintage Compressor's rack and knobs, the
  release held at 150, smooth reported); dyn_test's vcomp in c-µdsp.
  Seeds refreshed.
- **`daw.maximizer`** ("Maximizer", src/engine/maximizer.c;
  notes/vst-replace.md "Ozone 11's Maximizer, measured and built"; decided:
  build at the model's ~0.93 dB rather than research further): Ozone
  11's Maximizer in IRC IV as a model fitted to it, over c-µdsp's new
  UDSP_MAXIM -- a lookahead limiter in dB a channel each (13 frames,
  0.6 linked, released over 7.2 ms, aiming 0.88 dB over the ceiling),
  its reduction weighted by band (a first-order low pass at 1176 Hz run
  twice, the rest the high band: 0.88 of it below, 0.48 above) and a
  tanh soft clip from 1.2 dB under the ceiling. Its knobs gain and
  ceiling; the fit's constants in maximizer.c. Latency 25 frames.
  Against the plugin on three songs and the drum / chord material at
  two levels each: 0.93 dB mean on their spectra (a lookahead limiter
  1.39, hard clip 1.38, gain alone 2.42; per-band timing, a linear-phase
  crossover no better). The import: the Maximizer ours ("Gain" the
  gain, "Margin" the ceiling); away from the setup measured (mode,
  style, Character, Transient Shaping, the links, soft clip, low-level
  boost, intersample prevention, auto gain) approximated, reported. The
  template's whole chain against the plugin's: 0.27 dB on the material
  (dry 2.62), 1.10 at +6 dB, 2.25 at +9.5. The relevant corpus: 255 of
  262 as before, all 243 Ozone 11s wholly ours (243 daw.maximizer; no
  placeholders left in them).
- Tests: fx_test's maximizer (quiet: up by the gain, the latency late;
  loud noise held under the ceiling; blocks of 1024 / 333 / 7 the same
  bits, a hash); flp_test's Ozone 11 (the Maximizer ours, its Character
  reported); dyn_test's maxim in c-µdsp. Seeds refreshed.

## Session 79 (2026-10-26): Carve EQ, Ozone 11 Imager, Ozone 11's EQs and Dynamics

`notes/vst-replace.md` "Carve EQ, measured and built", "Ozone
11 Imager, measured and built" and "Ozone 11 (begun)". The
calls: Carve EQ a device of its own; Ozone's modules a rack of ours;
Ozone 11 Imager a linear-phase imager device (its rack + Utility version
was 2.5 dB off: allpasses).

- **`daw.graphiceq`** ("Graphic EQ", src/engine/graphiceq.c): curves A
  and B (31 bands, +-16 dB), L / R or M / S, an amount (Carve's mix: a
  scale in dB), an output. c-µdsp's new `fx/geq.c` solves the 31 matched
  bells' gains so the response passes through the curve (re-solved at
  most every 256 frames while it moves, ~92 us; the bells ramping over
  the glide); one chain while the curves agree, the filters' states
  moved between L/R and M/S as they part and join. The import:
  khs_build.c's carve(), Carve's macros on its amount and output (a
  modulation's path a member's member now).
- **`daw.imager`** ("Imager", src/engine/imager.c): 1-4 bands (rebuild),
  their splits (rebuild), widths, stereoize (the Utility's taps,
  exported as `daw_utility_stz_taps`) and its time, recover (rebuild)
  and its gain: mid and side through three linear-phase low passes
  (c-µdsp's `udsp_xover_fir`) by partitioned convolution in blocks of
  128, the bands their differences, recover each low pass through
  `udsp_hilbert_fir`; latency 384 frames at 48k (1225 with recover), as
  Ozone's. The import (flp_imager.c): Ozone 11 Imager ("ZIAZ") onto it
  -- its active bands, splits, stereoize, recover; the chunk's length
  past its stream tolerated.
- **Ozone 11** (flp_ozone.c, "ZOAZ"; after the commit above): a rack of
  its modules in its chain's order (ElementChain's base64), its EQs EQ
  Eights -- a mid / side rack of two in mid / side mode, the bands by
  the laws measured (bells and shelves matched, shape 2's Q law, shape
  12's centre table, cuts Butterworth of an order by Q, a fourth-order
  one's second section in a free band) --, a module off or neutral
  left out, the rest "izotope" placeholders (their module's JSON kept).
  Both EQs 0.042 dB off the plugin; all 243 of the relevant corpus our
  rack. The iZotope state reader shared (daw_flp_iz_state / _value).
  Seeds: imager11.flp, ozone11.flp.
- c-µdsp 3944bdc: udsp_xover_fir samples the bilinear Butterworth's
  magnitude squared (Ozone's crossovers, measured: its Imager's and its
  Dynamics'), daw.imager's hash moved with it.
- EQ Eight's sixteen shapes: c-µdsp's matched ones appended -- the
  bell, low / high shelves (RBJ's analog), cuts at 6 dB an octave,
  first-order shelves (Ozone 11's EQ's, measured). tools/winhost:
  vst3host takes `RATE=` (44.1 kHz measurements).
- Against the plugins: Carve's template 0.003 dB; Ozone 11 Imager 0.16
  dB weighted (mid 0.006, side 0.45). The relevant corpus: 255 of 262 as
  before; all Carve EQs (456) and Ozone 11 Imagers (226) ours.
- Tests: fx_test's graphiceq (flat the input's bits, +6 at 1 kHz, 50 %
  half, L / R and M / S, parting / joining without a step, blocks of
  1024 / 333 / 7 the same bits, a hash) and imager (flat the input 384
  late, 1225 with recover; a band at -100 % its side gone; stereoize;
  recover at -6 dB; the same bits at any block size, a hash); khs_test's
  Carve EQ and its macros; flp_test's Ozone 11 Imager (the template,
  a band off, a band soloed a placeholder).
- **`daw.mbdynamics`** ("Multiband Dynamics LP", src/engine/
  mbdynamics.c; notes/vst-replace.md "Ozone 11's Dynamics, measured and
  built";
  decided: a device of its own, one a channel in a mid / side rack):
  1-4 bands split as daw.imager's (384 frames late), each band a
  c-µdsp UDSP_COMP -- a quadratic knee its width wide, the peak over the
  last 3.3-6.6 ms (blocks, no buffer) held over 0.0326 x release or the
  RMS read 3 dB up, the reduction smoothed in dB (0.5596 x attack,
  0.8119 x release, then 0.0681 x attack), the "Lim" stage a second knee
  smoothed apart (0.59 x its attack, 0.44 x its release, a tail of 0.139
  x the band's release) -- a gain and a mix a band; mix, output. The
  import: Ozone 11's Dynamics a mid / side rack of two (the "Aux:"
  side's; a bypassed channel an empty chain), its active bands, the knee
  1.48 x its knob (20 as 10), the Lim ratio at most 30, a bypassed band
  its mix 0; mode 0, a sidechain filter, the auto gain approximated,
  reported. Against the plugin: the template's chain (EQ, Dynamics, Post
  EQ) 0.13 dB off (mid 0.08, side 0.48; the dry 2.25 dB), the Dynamics'
  level within 0.02 dB. c-µdsp: UDSP_COMP's appendices (a second knee
  with its own smoother and tail, a post one-pole, the hold, the
  window). Tests: fx_test's mbdynamics (under its thresholds the input
  384 late; 14 dB over at 4:1 -10.5 dB, a band's mix 0 passing it; the
  Lim stage alone at 10:1 -12.6; any block size the same bits, a hash);
  flp_test's Ozone 11 (the Dynamics' rack, its knobs); dyn_test's in
  c-µdsp (the second's tail, the window). Seeds refreshed.

## Session 78 (2026-10-25): the vocoder, Vocodex onto it

`notes/vst-replace.md` "The vocoder". The calls:
Ableton's Vocoder's layout with Vocodex's extras appended; an IIR bank.

- **Built**: `daw.vocoder` (src/engine/vocoder.c, 36 parameters in six
  groups; a sidechain bus): the carrier noise (each band brought to a
  sine's level by its noise width; rate, density), external, the
  modulator itself (the bank analysed once) or pitch tracking (a saw or
  three pulses on c-µdsp's YIN every 20 ms, the runs cut on the hop so
  the estimates fall on the same frames at any block size); enhance;
  unvoiced (sens, slow / fast); 4-100 log bands between low and high,
  bw, precise / retro, gate, formant, depth, attack / release, mono /
  stereo / L/R, level, dry / wet; then Vocodex's order, hold, freeze,
  unison voices (each its own formant, panned), the modulator and the
  carrier passed through, added noise. Formant and unison pick the
  envelope a carrier band takes, so neither retunes the bank. c-µdsp's
  new `fx/bank.c` (the bands across the vector lanes, their responses
  and noise widths; the follower).
- **Found**: summed through itself, a bank of order-2 bands ripples up
  to 20 dB (neighbours cancel half way between them): every other
  carrier band is flipped (within 1 dB at any order); the output is
  scaled by the bank's own overlap, coherent for the modulator carrying
  itself, by power otherwise (a sine through itself within 0.3 dB).
  A shared noise stream drew in a run's order: one stream each.
- **The import** (src/import/flp_vocodex.c): the state's maps and ints
  read; MOD 0 + CAR 0 the modulator carrying itself, CAR n external, a
  sidechained modulator or its synth placeholders; its units guessed
  from the DLL's hints (notes); the Soundgoodizer our limiter after it.
  The relevant corpus: 255 of 262 as before, 171 Vocodex ours.
- **Cost**: the corpus' setting (100 bands, four voices, stereo) 3.7 %
  of a core.
- **Tests**: tests/vocoder_test.c (resynthesis, the noise carrier and
  formant, external, tracking, gate, freeze, unison, unvoiced, the
  passes, dry / wet 0, the same bits at blocks of 1, 37, 1024);
  flp_test's Vocodex (the template, the default's placeholder, a cut
  state); a vocodex.flp fuzz seed.

## Session 77 (2026-10-25): Kilohearts' Ensemble, Reverb, Phaser, Flanger

`notes/vst-replace.md` "The Ensemble, measured" -- through
tools/winhost's vst3host on click trains, sines and noise.

- **What it is**: everything 784 frames late at 48k (16.33 ms, its
  latency; the dry too); voices on delays wandering 12 ms either side of
  that, each side its own channel; added in pairs in a fixed order, a
  pair's second its first's mirror, polarities + - + -, even voices
  right and odd left by spread through an equal-power law at sqrt(2 /
  N) (an odd count's first in the middle); one voice is two; every path
  one fixed wandering function run 1 + 20 d^2 times faster with detune,
  at detune 0 smooth noise (value noise matches: uniform targets every
  6.5 s, a smoothstep). Its motion stops on silence.
- **Built**: `daw.ensemble` (src/engine/ensemble.c: voices 1-16,
  detune, spread, motion symmetric / random, dry / wet; the latency, the
  dry delayed by it, a tail; the motion on c-µdsp's new smooth random
  LFO, `UDSP_LFO_SMOOTH`, a path a pair or a voice, each seeded and
  started apart; no idle: it stops while it sleeps, as the plugin's
  does). The import: Kilohearts' knobs as they are (its defaults 6,
  25 %, 50 %, symmetric, 100 %), detune and spread in the macro table;
  the chorus' ensemble no longer stands in.
- **Against the plugin** (lined up by its latency): 2.90 -> 2.33 dB
  weighted by the relevant corpus' instances, the 16-voice setup 6.78
  -> 4.60; the plugin against itself with its motion moved on scores
  2.08 (4.22): no model of the motion gets under that.
- Tests: fx_test's ensemble (the latency, dry / wet 0 the input 784
  frames late to the bit, an impulse's voices within the span and never
  in the other channel, two voices mirrored, noise as loud as it came,
  the same bits at any block size, a hash); khs_test's mapping and
  defaults. c-µdsp: lfo_test's smooth shape. The relevant corpus
  imported again: 255 of 262 as before.
- **The Reverb** (notes/vst-replace.md "The Reverb, measured"): daw.reverb moved
  into reverb.c / reverb.h (the bits as they were) and given appended
  knobs -- a mix law (equal power: Kilohearts'), the damping's mode (the
  low-pass, or c-µdsp's two shelves round its frequency losing shelf dB a
  second), diffuse (the tail's level), early (Kilohearts' eight taps,
  crossfaded in, the tail fed by them), width to 150 %. c-µdsp's FDN:
  the shelves (lines whole frames then), the early taps, a tail gain,
  width to 2. The import: its T60 law, size 156.1 %, 0.8955 dB/s per %,
  the tail's level from a fit, equal power -- 4.39 -> 3.49 dB weighted
  (its own responses scrambled score 3.3-4.8: the score hears fine
  structure). Tests: fx_test's equal power, the taps' places, Kilohearts'
  knobs moving at any block size, a hash; khs_test's laws; c-µdsp's
  shelf (60 dB/s at 2 and 4 s, none at 0), taps exact and linear in
  early, diffuse, width 2. The corpus again: 255 of 262.
- **The Phaser and the Flanger** (notes/vst-replace.md "The Phaser and
  the Flanger, measured"): daw.phaser appended stages (second order: Simper's SVF
  allpass at Q 1 / sqrt 2, a notch each), shape (a triangle from its
  bottom) and scroll mode (shift: the input and a copy a frame short of
  the time made analytic -- c-µdsp's new hilbert, the Shifter's pair
  lifted out, its bits kept -- and shifted half the scroll up and down
  from half a turn, shared out at equal power, no dry; the sides spread
  / 8 of a turn apart). The import: order as second-order stages up to
  7, the cutoff 40 Hz .. 10 kHz, depth 4 octaves (80 % of ours), the
  triangle; the barberpole shifted, its scroll in Hz. Against the
  plugin: Phaser 3.86 -> 0.19 dB, Flanger 6.40 -> 0.43 (their LFOs'
  starts matched; their floors 3.54 / 8.69). Tests: fx_test's notches at
  the prototype's places, the triangle's bottom at once, the shift's one
  line at wet 0 and two beating at 100 %, the modes moving at any block
  size, a hash; khs_test's laws; c-µdsp's hilbert (90 degrees 30 Hz ..
  18 kHz, a shifted sine's other sideband 49 dB under). The corpus
  again: 255 of 262.

## Session 76 (2026-10-25): iZotope under the wine host

- `tools/winhost/run.sh`: `WINHOST_DISPLAY=:N` lends the host an X
  display (a headless sway's Xwayland) -- iZotope's plugins open a window
  as they load and die without one. With their installer's registry keys
  in the prefix (notes/vst-replace.md, session 76), Ozone 11
  and Ozone 11 Imager load and process.
- Kilohearts' guesses measured through vst3host
  (notes/vst-replace.md "The Kilohearts guesses, measured"), the corpus'
  setups scored against the plugin, weighted by the relevant corpus:
  - **daw.saturator**: drive from -12 dB; c-µdsp's tanh and quintic
    curves (Overdrive, Saturate); appended knobs bias, spread, dynamics
    (a level follower: g f(drive x / g), g = 1 - dyn + dyn * level) and
    a DC filter (10 Hz ours, the default; 30 Hz; off) -- the vector path
    and its bits kept while bias, spread and dynamics are 0. The import:
    Kilohearts' curves, defaults, all knobs, no Utility rack under 0 dB.
    Distortion 4.55 -> 0.55 dB;
  - **daw.delay**: ping pong a list (off, on -- the saved 1 --, crossed:
    Kilohearts'), a tone (first-order shelves on every pass, 48-49 dB a
    second of delay: 1140 Hz under 0, 524 Hz over), a duck mode
    (compress, ours; crossfade: the mix towards the dry by min(1, 10
    duck^2 level), a 72 ms mean square of the input). Delay 13.26 ->
    0.19 dB;
  - Limiter (0.21) and Filter (0.00) right already; the Ensemble, Reverb,
    Phaser and Flanger next.
  - Tests: fx_test's crossed ping pong, tone shelves, crossfade shares
    and a hash; khs_test's Distortion and Delay mappings. The relevant
    corpus imported again: 255 of 262 as before.

## Session 75 (2026-10-25): Kilohearts' Transient Shaper

`notes/vst-replace.md` "The Transient Shaper, measured and
built" -- measured through tools/winhost's vst3host on DC steps, ramps,
dips, bursts and gates (one gain per sample), then a model fitted to
270 of those traces.

- **What it is**: the gains add in dB (attack * A + sustain * S + pump *
  P, each linear in its knob); the level max(|l|, |r|) through two linear
  followers side by side (12-15 % near-instant, the rest ~0.3-0.6 ms)
  and a slow one following them (7.2 ms up, 15.5 down); their ratio
  through a measured curve (nothing under 1.7 x, 8 x = 18.06 dB all of
  it), held (down 41 ms); sustain a 172 ms release of that through its
  own curve (near T / (2 - T)), pump 33.6 dB * (a 133 ms release - the
  held share)^1.34 -- its dip at 69 ms whatever the onset. Speed divides
  the three releases exactly and leaves the followers; no onset under
  -50 dB, nothing under ~-120. Clip: unity to 0.9, then 1 - 0.1 / (1 + k
  + k^2), k = (|x| - 0.9) / 0.1, exact.
- **Built**: daw.transient rewritten as that model (two 33-knot tables,
  15 fitted numbers); speed 0.2 .. 5 (was 0.25 .. 4), pump glides; the
  import's speed range Kilohearts'. Not exact: steps and ramps don't
  share one static map, so a 6 dB step gets +0.9 dB (the plugin
  nothing), a step's first ms ~0.6 dB low.
- **Against the plugin**: the corpus' 59 enabled setups on drums 0.28 dB
  rms on average (0.34 weighted by their 1657 instances, the worst
  0.73); the old daw.transient 6.9 on the top 20. The 60th setup (231
  instances) is a disabled module: bypassed on import.
- **Checked**: fx_test's transient cases rewritten on the measured
  values (a 20 dB step's top and tail, no onset at 5 dB, the gate, the
  sustain's onset and held level, the pump's dip and its 1/speed time,
  the clip's knee, the render's hash new), khs_test's speed range;
  `make check`.

## Session 74, after: Kilohearts' Dynamics, measured

`notes/vst-replace.md` "Kilohearts' Dynamics, measured".

- **Its knobs** (vst3host's texts and states): thresholds -50..0 dB,
  knee 0..25, in / out +-24; the ratios stored as slopes -- below 30^(1 -
  2n) (1:30 .. 30:1), above 2 * 60^-n (1:2 .. 30:1, 1:1 at 0.17);
  attack and release multipliers 0.2 .. 5 (20 .. 500 %, 1 the default),
  not times.
- **Its sound**: a 139-frame lookahead (2.9 ms); the level the channels'
  mean square, 0.16 dB over ours, smoothed in dB (attack rising, release
  falling: an expansion's cut comes as the level falls), the curve's gain
  as it comes; the level held at -68.2 dB (a boost from below holds), no
  cap on a boost. Static curves within 0.04 dB after.
- **Built**: c-µdsp's power detector (383af6c, bumped); daw.dynamics'
  detector "power" (its window 3.5 ms, the calibration, the floor, no
  boost cap), a lookahead (id 12, 0-10 ms, its latency), the high ratio
  down to 0.5 and the knee to 25 dB. The import: power, 2.9 ms ahead,
  attack m - 0.3 ms, release through fitted points (2 ms at 0.2 -- tuned
  on drums at the corpus' setups --, 6.8 / 31.6 / 100 ms at 1 / 2.24 /
  5), the macro table's laws measured (thresholds, knee, ratios, times).
- **Against the plugin** (the corpus' 17 setups, mix at 1, synthetic
  drums, 1 ms windows): 0.38 dB rms on average, 5.19 before (the
  expansions 7-12 dB -> 0.07-0.6, the compressors 1.7-3.3 -> 0.52).
- **Checked**: dyn_test (power: channels, window, floor held, an
  expansion's pace; side by side), fx_test (power, lookahead to the
  bit), khs_test (the laws, a macro's travel); `make check` on fresh
  build dirs, test-wine, fuzz khs, every corpus replayed, the FL corpus
  under ASan, screens.

## Session 74, last: the Formant Filter, measured

Kilohearts installed into the winhost prefix (45 VST3s). The
first plugin through vst3host: kHs Formant Filter (`vocal_filter`).

- **Measured**: X / Y the formants, linear 200-900 Hz and 500-2500 Hz;
  Q linear 2-16 (the state's own units); impulse responses at six
  settings. It's two stages in series, bilinear at their frequencies:
  Lows off a resonant 12 dB high pass at Q, on a bell -- RBJ's, a gain
  of Q (linear) at a bandwidth Q: (s^2 + s / sqrt Q + 1) / (s^2 + s /
  (Q sqrt Q) + 1); Highs the same with a 12 dB low pass. Within 0.03 dB
  of the model at every setting.
- **Built**: no device of its own -- c-µdsp's EQ bands are those exact
  sections: `khs_build.c`'s formant() makes EQ Eight's bands 1-2 (a bell
  of 20 log10 Q dB at q Q, or a 12 dB cut at q Q); a Q past 7.94 (18 dB,
  EQ Eight's) held, reported (the corpus' highest 5.6); its two
  frequencies in the macro table.
- **Against the plugin**: all 306 corpus states (312 instances) within
  0.008 dB, 20 Hz-20 kHz (the plugin's response with each state, our
  EQ Eight's curve). The corpus: every Formant Filter ours.
- **vst3host**: a class id turned between a .vstpreset's text and
  Windows' COM layout (the first three fields little-endian) -- presets
  wouldn't load before; `classes` prints the text order (check.sh too).
- **Checked**: khs_test (the template, Lows / Highs off, Q 16 held);
  `make check`, `make test-wine`; fuzz khs 3 min and flp 2, every corpus
  replayed; the FL corpus under ASan.

## Session 74, later: a VST3 host under wine

The missing tool for Kilohearts' and iZotope's VST3-only plugins
(`notes/vst-replace.md` "The VST3 host").

- `tools/winhost/vst3host.c`: a Windows program (mingw) over the
  helper's portable half -- src/vst3/host.c (the host context, IBStream,
  messages), lists.c (IParameterChanges), the new instance.c (an
  instance made and connected, split out of module.c, which keeps the
  loading) -- and io/vstpreset.c: a bundle's DLL loaded, the class a
  .vstpreset's (its state set in VST3's order) or the first audio
  class; `classes`, `params` (ids, titles, units, values, the
  controller's texts), `sweep`, `state` (the component's state after
  changes reach the processor) and `proc` (stereo through, changes at
  the first frame, the latency). host.c answers for the Linux run loop
  only off Windows; the suites' plugin builds with mingw too.
- `tools/winhost/vst2host.c`: the VST2 host sessions 71-74 measured
  with, from scratch into the tree. `run.sh`: either under wine in a
  prefix of its own (~/.cache/ctui-daw/winhost; Mono / Gecko overridden
  away, no display).
- `make winhost`, `make test-wine` (check.sh: the suites' plugin as a
  DLL under wine -- classes, parameters and texts, a sweep, a gain
  heard from the first frame, the state after it read back through a
  .vstpreset). The only Windows VST3 on the test machine (Bertom Denoiser)
  is 32-bit; Kilohearts' and Ozone 11 aren't installed -- left to install.
- **Checked**: `make check`, `make test-x`, `make test-wine`; the VST2
  host against Ozone Imager 2 in the new prefix.

## Session 74 (2026-10-25): step 2, the triage's first fixes

`notes/vst-replace.md` "Step 2". The corpus imported again,
every `daw.missing` counted with whether it's heard (no bypassed device
or muted chain above it); the order picked: the empty wrappers, Imager
1, LFOTool's leftovers.

- **Empty wrappers** (581 placeholders, FL 20 mostly): FL's "Fruity
  Wrapper" with records 1 and 2 only -- a slot whose plugin never
  loaded. Left out, reported (`flp_devices.c`).
- **Ozone Imager 1** (1502; the VST3 wrapping the VST2 "ZOIM"): Imager
  2's JSON under its own magic (`52 c1 32 00`), the Stereo Imager's
  members flat in "ElementChain". Its one stereoizer measured (Ozone 8's
  Imager under wine, the module Imager 1 came from) against Imager 2's
  I: the same samples once its 384-frame latency is lined up. Made
  ours by flp_imager.c (`daw_flp_imager`'s v1); none automated in the
  corpus (its parameters' order not known).
- **LFOTool's split and pan**, measured through the plugin: the split
  20 * 1000^v Hz, Linkwitz-Riley's second order (12 dB an octave, the
  high side inverted, summing flat), the volume moving the low band (the
  high inverted); the pan the position amount * depth * (2 v - 1) at a
  law of 1 + x / sqrt 2 - (1 - 1 / sqrt 2) x^2 on the side panned to
  (the equal-power law's three points as a parabola; residuals 2e-5).
  Built: c-µdsp's `udsp_xover_set_lr2` (one section at Q 1/2 each way;
  the existing crossover the same bits); a rack split mode
  `DAW_RACK_BANDS_12` ("bands_12" saved; the split menu's "Bands at 12
  dB"; daw.bands' hidden "12 dB"); the Utility's pan (id 17, gliding a
  modulator's tick; exactly 1 at the centre, so the same bits at 0).
  The import: a split -> our rack split at 12 dB, the Utility in the
  ducked band's chain; the pan alone -> the LFO on the Utility's pan
  from -A at depth A. The filter stays a placeholder (13 of 581 heard).
- **Against the plugin**: the split's impulse responses to 4e-4
  (polarity too); the pan, all 130 instances (120 states), 0.09 % rms
  once a free LFO's phase is lined up (the plugin resumes one from a
  phase it saves, offset 18584; FL's runs on while stopped, so where it
  stands at play is arbitrary); the splits' ducks 0.71 % rms (403).
- **The corpus after** (ASan clean, exits as before 1181 / 3 / 661):
  LFOTool placeholders 1174 -> 641 (heard 450 -> 20), Imager 1 and empty
  wrappers none.
- **Checked**: c-µdsp's xover_test (LR2's levels, 2-5 bands flat, any
  call length), `make check` + `SAN=1 test` there; here fx_test (the
  pan's law), split_test (12 dB bands, saved), flp_test (an empty
  wrapper, Imager 1, the split and pan modes), an imager1.flp seed and
  lfotool.flp remade; `make check` (on fresh build dirs: objects built
  against the vendored xover.h before the struct grew overflowed under
  ASan -- dependency files don't track a header's other copy); fuzz flp 3 min, every corpus
  replayed; screens: bands shows the Utility's pan column, split the
  menu's new item (rackmod's one style row flaky, the same twice
  after).

## Session 73 (2026-10-25): v6b, iZotope's Ozone Imager 2

`notes/vst-replace.md` "v6b".

- **Read** (the corpus: 4276 instances, 269 distinct states; 4234 the
  VST3 -- Steinberg's wrapper of the VST2, class id "ZTSV" "IOO2"
  "zone Ima", no record 51 --, 42 the VST2 "2IOZ"): iZotope's chunk,
  `de 8a 68 00`, a version, the compressed and plain lengths, zlib,
  JSON (`{"Type", "Value"}` throughout); in FL's VST2 record past 21
  bytes, in the VST3's records 3 (and 2) without its length. Only the
  band's width, the stereoizer's switch, mode and delay ever differ;
  one band in every state.
- **Measured** under wine (an installed copy; the scratch host's
  new "proc"): the width the side times 1 + w / 100, the mid kept, to
  1e-8; stereoize w / 100 of the filtered mid into the side, w > 0 only
  -- I one tap the Amt back (1 + 19 v ms), II a velvet-noise
  decorrelator: 2 + 2 round((ms - 1) / 0.95) taps, four segments to
  2.2 / 8.8 / 32 / 100 % of the time at 0.2125 / 0.1375 / 0.0875 / 0.05,
  its places a draw of its own, fixed in ms at any rate.
- **Built**: c-µdsp's `fx/velvet` (segments, a seed; read over a
  UDSP_LINE a block at a time). The Utility's stereoize (id 15: off /
  delay / diffuse) and stz time (id 16, 1-20 ms): the mid into the side
  as much as the width is past 100 % (so the width's automation moves
  both), none in mid / side or mono; the switch crossfades, the time
  steps; the same bits as before when off or at 100 %; the diffuser's
  seed the one of 5000 closest to Ozone's 6 ms draw (3039). The import
  (`src/import/flp_imager.c`): a Utility at 100 + w %, stereoize I our
  delay, II our diffuser, at its time; the width's and time's
  automation ours; a state off Ozone's defaults a placeholder,
  reported. flp_devices.c takes any "?TSV" class id as a wrapped VST2,
  its id from the class id where record 51 is missing.
- **Measured** after (the real import and Utility against the plugin's
  renders of stereo noise, all 269 states): the width and stereoize I
  to float rounding (1.5e-7 relative); II's mid exact, its added side
  within 0.09 dB in energy, 2.7 dB rms apart in third-octave levels
  (worst 5.0; the plugin's own ripple 5.3 dB, ours 4.9). The corpus
  under ASan: all 2874 importable instances ours (II 1749, I 1103, the
  width alone 22); exits as before (1181 / 3 / 661).
- **Checked**: c-µdsp's velvet_test; fx_test (stereoize: the delay
  exact, the diffuser's taps and energies Ozone's at 1 / 6 / 20 ms,
  100 % the same bits, mid / side and mono none, any block size);
  flp_test (the VST2, the VST3, a mono one kept, the width's lane); an
  imager.flp seed; fuzz flp 3 min, every corpus replayed; `make check`
  in both; the screens: bands shows the Utility's stz column (the rest
  the load meter's noise).

## Session 72 (2026-10-25): v6a, Xfer's LFOTool

`notes/vst-replace.md` "v6a".

- **Measured** (the corpus: 5288 instances, 2400 distinct chunks, all
  the VST2 "OffX"): LFOTool itself under wine (an installed
  copy, with a go-ahead) through the scratch VST2 host -- each knob set
  and the chunk read back for its offset, the plugin's displays for all
  2400 states, DC rendered with the transport and notes. FL's record 53
  holds -9, an int, a byte, the length, 8 bytes, then the chunk; graphs
  as 12 x 64 curves, x (1/65536), y (0 the top), each ending at its
  first point at x = 1. The gain 1 - a (1 - v) (1 + a v below 0), a
  segment (1 - e^-ku) / (1 - e^-k) with k = 5 ln((1 - c) / c), Smooth a
  one-pole on the gain (its time constant measured per 0.05 of the
  knob), Env a cycle then held, free 440 v^4 Hz, synced a 42-slot grid
  (triplets 2/3 of their group's straight).
- **Built**: the rack LFO's retrigger a list off / on / once (old values
  kept; once a cycle from the note, held at its end, free before the
  first and from a transport jump); the Utility's level (id 14, 0-100 %
  linear, gliding DAW_MOD_CR frames; the same bits at 100 %); the import
  (`src/import/flp_lfotool.c`): an effect rack, a Utility at level 0
  moved all the way by a drawn unipolar LFO -- the gain over a cycle,
  Smooth baked in (from the held end for once, the steady state else),
  fitted into 32 points with our curves; synced or in Hz, phase,
  retrigger; hearing the FL MIDI Out channel on the wrapper's MIDI port
  (a post pass, `daw_flp_ears`); a cycle lengthened (in Hz) where Smooth
  still settles at its end. Kept a placeholder, reported: its filter,
  crossover split, pan, MIDI gate / velocity / rate modes, swing, PWM,
  a warp, a rate we can't hold. `daw_flp_vst2` takes the port;
  `daw_flp_start_bpm` shared.
- **Measured** after: the real import and modulator ticked against the
  plugin's renders on the 150 commonest plain states -- rms 0.27 % of
  full scale (weighted), a tick at the onsets the largest miss; a
  free-running hard square 3.6 % (its edges on our 32-frame tick). The
  corpus under ASan: 1741 ours, 1174 placeholders (filter 633, split
  407, pan 130), 144 retriggered ones hearing no MIDI Out channel
  (reported); exits as before (1181 / 3 / 661).
- **Checked**: modulator_test (once), fx_test (the level), flp_test (a
  duck on a MIDI Out channel's port, a filtered one kept), an
  lfotool.flp seed; `make check`; fuzz flp 3 min, every corpus
  replayed; the screens: bands shows the Utility's level column, the
  rest the same but menus -- which differs against HEAD with HEAD's own
  code too (its piano roll's key highlights: unstable, to look at).

## Session 71 (2026-10-25): v5, Xfer's OTT

`notes/vst-replace.md` "v5".

- **Measured** (the corpus: 6134 OTT instances, 2246 distinct states;
  all the VST2's 19 parameters in FL's wrapper layout, mda Overdrive's
  -- the 135 VST3 ones Steinberg's wrapper of it, class id "XTSV" + the
  VST2's "TTfX", the same record): OTT itself, from a local
  installer, under wine through a scratch VST2 host -- its parameters'
  names and displays (depth %, time 0..100..1000 %, in / out gain 2 v
  then 1 + 16 (v - 1/2), thresholds / gains / strengths 0..200 %, Clean
  XOV, six bypasses), its static curves per band and knob (sines at 40
  Hz / 700 Hz / 8 kHz, -110..+8 dB), its crossover (88 Hz / 2.5 kHz,
  24 dB), its gain after level steps. OTT: a makeup (+15 / +11 / +15
  dB), an upward stage under ~-48 dB at ~3.6:1 boosting at most 35 dB
  with **no floor** (-120 dB in is lifted 50 dB), a downward one over
  ~-42 dB at ~20:1 to infinity, its reduction capped at ~38 dB; depth
  scales both slopes linearly and the makeup by log2(1 + depth), a
  threshold knob moves both thresholds 48 (v - 1/2) dB, a gain is 2 v
  linear, the upward strength 2 u times its slope (past infinity at u ~
  0.7), the downward to its own at 100 % and no further; time moves the
  releases only, (2 v)^2 under its middle, OTT's % ^ 1.6 over.
- **Built**: daw.multiband's `up max` (+30 dB) and `floor` (-80 dB; its
  bottom, -150, none) appended in a "Lift" group (ids 7, 8; the same
  bits at their defaults: a render compared); the multiband now sets
  c-µdsp's udcomp by slopes. The import (`flp_fx.c`): OTT, VST2 or the
  VST3 wrapping it (flp_devices.c tries a wrapped VST2's id first) ->
  our Multiband Dynamics at OTT's fitted bands (thresholds, ratios,
  makeups, releases 84 / 72 / 18 ms, attack 1 ms, RMS), depth our
  amount -- unless an upward strength needs more than infinity: then
  the depth goes into the ratios (reported, its automation not
  followed); the depth's and out gain's automation onto ours; a gain or
  threshold past our ranges, Clean XOV reported. The mda reader's
  layout check shared (`vst2_params`); an unmapped parameter's
  automation now "an effect made ours" (VST2s too).
- **Measured** after: our static curves within ~1 dB rms of OTT's
  (1-1.5 dB in the gap between the thresholds; worse past 0 dBFS, its
  reduction cap, and past an upward strength of 0.75); on two test
  loops at the corpus' commonest settings the bands' envelopes
  spread 0.1-1 dB, the level within +-1 dB (+-2.7 at depth 100 % and
  time 37 %). The corpus: all 3972 OTTs in the importable projects ours
  (3874 VST2, 98 VST3), 645 with the depth in the ratios, 87 a gain or
  threshold held; exits as before (1181 / 3 / 661).
- **Checked**: fx_test (the floor, no floor, the up max), flp_test (the
  commonest state, a VST3-wrapped one with the depth in the ratios, the
  depth's lane), an ott.flp seed; the screens (bands: the Lift group);
  `make check`; fuzz flp 3 min, every corpus replayed; the FL corpus
  under ASan.

## Session 70 (2026-10-25): v4d, the inner modules

`notes/vst-replace.md` "v4d".

- **Measured** (every snap-in model in the corpus, Phase Plant's own
  objects left out: 83 distinct, 14251 instances; a few templates
  copied): Filter, Delay (880 duck fully, LFOs pan 880), Chorus,
  Ensemble, Reverb, Stereo, 3-Band EQ, Reverser, Phaser, Flanger
  (barberpole), Frequency Shifter, Transient Shaper, Pitch Shifter
  (granular, "correlated"), Carve EQ.
- **The calls**: the delay's duck and pan; a new EQ Three; a new
  Phaser-Flanger; Reverser, Frequency Shifter, Transient Shaper and a
  Pitch Shifter as devices; Carve EQ not now.
- **Built** (v4d1-v4d7): daw.delay's `duck` (a compressor keyed by the
  input on the heard wet, not the repeats) and `pan` (ids 13, 14; the
  same bits at 0); `eq3.c` (EQ Three over c-µdsp's crossover, gains
  -70..+24 dB -- Kilohearts' guessed range inside ours --, kills),
  `phaser.c` (phaser: first-order allpass pairs swept in octaves, tan
  from c-µdsp's sines; flanger: a swept delay or a barberpole -- two
  taps rising half a turn apart, sin^2 fades), `reverser.c` (grains of
  a slice and a fade, smoothstep crossfades; synced by the delay's
  divisions, now exported), `shifter.c` (Niemitalo's Hilbert pair -- the
  first chain late, 49 dB of the other sideband gone at 1 kHz --; ring,
  wide), `transient.c` (two pairs of followers on |x| averaged over 10
  ms, gain = attack x onset gap + sustain x tail gap, +-24 dB; speed,
  pump, clip), `pitchshift.c` (two taps sweeping a grain at 2^(st/12)
  - 1 frames a frame, sin^2 fades, seeded jitter). The import
  (`khs_build.c`): Filter -> EQ Eight (slope n as n 12 dB bands, the
  Butterworth's Qs, q on the last), Delay (2/16 our 1/8, ...), Chorus
  (multi-tap our ensemble), Ensemble (detune read as semitones: the
  sweep that bends so far), Reverb (damping a share, a guess), Stereo
  (the Utility: width = side / mid at the mid's gain), 3-Band EQ,
  Phaser (order our notches), Flanger (scroll 0..1 still at 0.5, a
  guess), Reverser, Frequency Shifter, Transient Shaper, Pitch Shifter;
  their knobs in the macro table (scales past mix guessed). The
  placeholder tests now use a Resonator.
- **Measured** (every project, 1181 imported, the same 661 / 3 as
  before): placeholders inside the containers 6058 -> 459 (Carve EQ
  456, Comb Filter 2, Formant Filter 1); top-level ours now: Transient
  Shaper 1272, Pitch Shifter 344, Frequency Shifter 213, Phaser 208,
  Flanger 208. Reported most: a Delay's tone (822), an Ensemble's voices
  (641), a Reverb's early reflections (230), a Pitch Shifter's
  correlated grains (358).
- **Checked**: fx_test (each device: what it does to a sine / ramp /
  pluck, dry/wet 0 the input's bits, any block size the same bits, a
  hash each), khs_test (each module's mapping, what's held and
  reported, the delay's pan and a Filter's cutoff under macros, the
  3-Band EQ's), a made-inner khs seed; the screens: the picker's new
  rows (taller, a ▼), and the latency case back on a Limiter (since
  some earlier insertion it had added a Gate); `make check`; fuzz khs
  and flp 3 min each, every corpus replayed; the FL corpus under ASan.

## Session 69 (2026-10-24): v4c, Kilohearts' Dynamics

`notes/vst-replace.md` "v4c".

- **Measured** (the corpus' states, a scratch probe over every
  state.json): 17 distinct Dynamics setups, 8726 instances -- ratios
  stored as slopes (high 0.0333 = 30:1; low 0.106-1 upward, 6.3-20.8 an
  expansion), attack / release 0.2 nearly everywhere (1 / 1 with a knee
  of 2.5 the defaults, it looks like), in / out gain within +-12 dB.
  The macros on its knobs say how they travel: the high ratio's "Comp"
  sweeps 1:1 .. ~30:1 over 0.81-0.83 of the knob in two designers'
  containers -- a slope of (1 - n)^2, to the third decimal; out gain's
  "Tone" / "Mids" pairs put it at +-24 dB.
- **c-µdsp** (`udsp_udcomp_set_slopes`): the up / down compressor by its
  slopes either side of 1 (expansion below, its cut held at -120 dB;
  upward above, capped) and a soft knee round each threshold;
  `udsp_udcomp_set` the same bits as before (plain, AVX2, scalar), the
  knee-free case on its own vector loop (1-4 % over before).
- **Built**: `daw.dynamics` (`src/engine/updown.c`): in gain, low
  threshold / ratio (0.01..100, under 1 an expansion; the top
  infinity), high threshold / ratio (1..100), knee, attack, release,
  peak / RMS, out gain, mix -- the dry the input as it came; boosts to
  +30 dB, none under -80. In the picker after the Limiter.
  `khs_build.c`: Kilohearts' Dynamics onto it (slopes 1 / s, attack and
  release read as ms -- a guess; RMS), its ten knobs in the macro table
  with the scales above (LOG for the times, HI_RATIO / LO_RATIO for the
  ratios), so the containers' macros map them.
- **Measured** (every project, 1181 imported, the same 664 not projects
  and 3 failing as before): Dynamics placeholders 5016 -> 0, their
  macros (attack / release / knee / mix 5016 each, ratios 2280, out gain
  1824, low threshold 912) mapped, none held at our ranges; inside the
  containers 3656 -> 8672 snap-ins ours, 11074 -> 6058 placeholders.
- **Checked**: fx_test (the defaults untouched; 4:1 above -5.24, 1:4
  below -39.0, upward +9.76 / infinity +13.0, in / out gains, half
  wet, the knee; blocks of 1024 / 333 / 7 the same bits, its hash in
  every build), khs_test (a Dynamics' values, an expansion, infinity, a
  gain held; Comp / Attack / a low ratio's macro mapped -- their ends
  and values), the placeholder cases now a Reverser; a made-dynamics
  khs seed; `make check`; fuzz khs and flp 3 min each, every corpus
  replayed; the FL corpus under ASan; the screens (the picker's new
  row only).

## Session 68 (2026-10-24): the Convolver's tone; v4a, the containers

`notes/vst-replace.md`: the last of Kilohearts' Convolver.

- **Measured** (the corpus' states, a scratch probe over every
  state.json): 774 Convolvers, nested ones counted; tone set in 766, -1
  to 1 (-0.44 in 229, 0.205 in 116, -1 in 111, 0.99 in 94, 0.353 in 87,
  1 in 52), nearly always beside feedback 0.5-0.89. Kilohearts' manual:
  "adjusts the brightness of processed output" -- no curve given; its
  feedback "feeds the processed output back", so tone sits in the loop.
- **Decided**: an in-loop tilt, baked like the feedback, its
  curve a guess to calibrate against FL's render later.
- **Built**: daw.convolver's `tone` (id 16, +-100 %, a rebuild knob in
  the Impulse group): a low shelf down and a high shelf up round 1 kHz
  (+-6 dB at the ends, q 0.71; c-µdsp's EQ, two channels at a time),
  after the shape and before irfb, so the loop's gain is taken over the
  tilted response; the response grows by 10 ms for the shelves' ringing
  (`size()` counts it). `khs_build.c` maps tone -1..1 to it, no longer
  reported.
- **Checked**: convolver_test (10 kHz over 200 Hz +12.0 / -12.0 dB at
  +-100 %; with feedback 90 % through 5 ms, the comb's teeth +27.9 /
  -22.8: the tilt compounding round the loop), khs_test (tone -0.44 as
  -44 %, nothing reported); the screens (only the convolver case: the
  new knob); `make check` (bridge_test's text empty once under SAN, then
  clean); the FL corpus under ASan; khs and flp corpora replayed.

v4a, `notes/vst-replace.md` "v4" (the corpus' containers
looked at and the calls there):

- **Built** (`khs_build.c`): Multipass and Snap Heap made ours, one
  device each -- an outer rack whose chain holds the container at its
  master's gain beside a Dry chain while its mix is under 1. Multipass:
  lane 6 (its pre lane: "Input Gain" macros raise it and lower lane 7),
  a rack split into its five bands at its four frequencies, lane 7.
  Snap Heap: its lanes in series, routing_k linking lanes side by side
  in a rack (Kilohearts' manual). A lane in a rack's chain: gain / pan
  the chain's, mix a Dry / Wet rack in it, off muted, solo soloed, mute
  its snap-ins bypassed; in series round a rack only where it isn't at
  unity, off there passed through and reported. A nested container
  inside its proxy's gain and mix; nesting capped at 6 (the corpus: 3;
  ctui's JSON reads ~9). Gain -> daw.utility. A snap-in we've no device
  for (or whose couldn't be made): daw.missing holding a "kilohearts"
  plugin by its type id, its model kept as a .json. `daw_khs_snapin_entry`
  (khs.c) for the type id; flp_khs.c builds containers, its
  unknown_inside gone (the builder reports).
- **Fixed**: the FL import's state hook (`flp_file.c`) overwrote a name
  kept twice (22 Dynamics placeholders in one file); now numbered within
  an import.
- **Measured** (every project, 1181 imported, none failing): all 472
  containers ours (243 Multipass, 229 Snap Heap); inside 3656 snap-ins
  ours, 11074 placeholders -- Dynamics 5016, Reverser 1233, Delay 1050,
  Filter 912, Chorus / Stereo 684, Ensemble / Reverb 639, Carve EQ 456,
  Phaser 411, 3-Band EQ 230, Frequency Shifter 226, Transient Shaper
  221; two lanes off in series. Project E renders.
- **Checked**: khs_test (a Multipass: pre / bands / post, splits, a
  band's gain, mute, a placeholder; a Snap Heap: two linked pairs, a
  lane's mix, off, a serial lane at gain, one off, a nested Multipass in
  its proxy's mix; the nesting cap), flp_test (the Snap Heap a rack with
  a placeholder inside; two snap-ins of one kind a file each through
  `daw_flp_import`); new khs seeds (made-multipass, made-snap-heap);
  `make check`; fuzz khs and flp 3 min each, every corpus replayed; the
  FL corpus under ASan.

v4b's first part (decided: effect racks get a dry / wet and a
gain of their own, for the macros Kilohearts' containers move):

- **Built**: model.h's `DAW_RACK_MIX` / `DAW_RACK_GAIN` after the
  modulators (effect racks only, ids 2000 / 2001, `DAW_RACK_ALL_FX`; the
  rack's own, so its macros and modulators reach them; a Mix group on its
  panel). `src/engine/rackmix.c`, daw.rackmix: made by the plan for every
  effect rack as daw.bands is for a split (`MIX_ID`), its main input the
  chains' sum, its aux input the rack's input copy -- the latency pass
  aligns it as it does a sidechain --; out = gain (mix wet + (1 - mix)
  dry), gliding; at its defaults, settled, io untouched.
  `daw_plan_rack_move` forwards the two knobs to it; the plan's rack
  arrays grew to `DAW_RACK_ALL_FX`.
- **Checked**: rackmix_test (the same bits at the defaults; a
  phase-turned chain gone at 50 %, a quarter at 25 % and -6 dB; the dry
  aligned behind a compressor's lookahead; an outer macro moving an inner
  rack's dry / wet; saved and read back); split / modulator / ui tests
  (a kept plan keeps the mix instance; "no such parameter" now past
  DAW_RACK_ALL_FX; the panel's groups); the rackmod screens case's "+
  Mod" clicks a group further right; project E's import rendered the same
  bits as before; `make check`.

v4b's import:

- **Built** (`khs_build.c`): the containers' mixes on the racks' own
  knobs -- a container's master its outer rack's dry / wet and gain, a
  nested one's proxy instead (the two are one knob, mirrored: equal in
  every one of the corpus'), a lane's mix a rack's dry / wet, a serial
  lane's gain the rack's gain. Every snap-in recorded by its
  instance_id; a container's `globals.modulations` (to numModulations)
  from a macro onto a snap-in our macro's mapping: its ends Kilohearts'
  base +- amount in the knob's travel (sources: unipolar v, bipolar 2v -
  1, inverted 1 - v), clamped, in our units -- a container's mix (exact),
  a nested one's macro value (exact), Gain's gain (-36..+36 dB guessed),
  the saturator's and the convolver's mix; then the macros' values (a
  nested one's its proxy's) through daw_control_move. Reported: a
  modulator's route (LFO 816, utility remap 228, audio follower 228 by
  instance), a macro on another modulation's depth (456), on a
  placeholder's knob (Dynamics' 5016 each of attack / release / knee /
  mix, ...), a second macro on a knob.
- **Checked**: khs_test (the mixes on the racks' knobs; a unipolar macro
  on a Distortion's mix, a bipolar one on a Gain, an inverted one on a
  nested Multipass' mix, one on its macro, what's reported), the corpus
  imported (1181, none failing), `make check`, fuzz khs and flp 3 min
  each, every corpus replayed, the FL corpus under ASan.

## Session 67 (2026-10-24): the Convolvers again; mda Overdrive

`notes/vst-replace.md` step 1: the corpus run again with a
local Kilohearts Grains folder in, and mda Overdrive after its look.

- **Measured**: every project imported (1845 .flp / .zip): no
  Kilohearts Convolver left a placeholder -- the 6 on
  Grains/Percussion/Cowbell.flac ours now.
- **Looked**: mda Overdrive's code (drobilla's mda.lv2, Paul Kellett's
  original): y = lowpass(x + drive (sign(x) sqrt|x| - x)) 10^(2 out - 1);
  the output's display 40 out - 20 dB. All 588 of the corpus' at 1.0:
  +20 dB really (drive 0.38 in 446, 0.55 in 133; muffle 0 in 579). FL's
  wrapper keeps the parameters as -9, a byte (4 or 5), -2, 12 zeros,
  their count, the floats, a program -- FL 12 to 25 alike.
- **Built**: c-µdsp's root curve (4ae7b93: sign(x) sqrt|x|, mda's own
  expression; the saturator's fifth, a static assert keeping the names
  in step); `flp_fx.c`'s `daw_flp_vst2` (a VST2 by its id; `Oadm` mda
  Overdrive): our saturator on root at 0 dB drive, mda's drive its
  dry/wet, the output its own up to +12 dB, past that all of it in a
  Utility after (the two in a rack: the slot's one device, its bypass);
  muffle (a one-pole low pass) reported; automation of drive onto the
  dry/wet, of the output onto whichever holds it.
- **Measured**: the 449 mda Overdrives in the projects imported, all
  placeholders before, all ours (8 report their muffle).
- **Checked**: c-µdsp's shape_test (root's values, its zeros' signs,
  shape_mix's bits over every curve), `make check` and SAN there;
  fx_test (root half wet: 0.375 from 0.25), flp_test 177 (the rack at
  +20, the saturator alone at +4, muffle reported, both automations; its
  song a new flp seed, vst2.flp); `tools/fuzz.py flp` 3 min, every corpus
  replayed; the FL corpus under ASan; `make check`.

## Session 66 (2026-10-24): v2, the Kilohearts reader; v3a, v3b

`notes/vst-replace.md` step 1, v2: Kilohearts' plugin states
read, the ground v3 (their modules as our devices) and v4 (Multipass,
Snap Heap) build on.

- **Built** (`src/import/khs.c`): the VST3 component state's `u32 1,
  u32 length`, its zip read from memory (`zip.c`'s `daw_zip_open_mem`:
  the file's reads and the bytes' one `read_at`), `state.json` through
  ctui's JSON (`daw_khs_read`, `daw_khs_parse` the text alone). Values
  as Kilohearts writes them -- strings -- and as JSON's own
  (`daw_khs_num` / `_bool` / `_str`, a fallback for junk, infinities);
  the module's on switch (`defaults.enabled`). The module table by the
  model's `$type` (35: name, effect / container / instrument), the same
  key a container's snap-ins carry; a container's lanes and snap-ins, a
  nested one's model through `main` with its `proxy` beside.
- **FL** (`flp_khs.c`, `flp_devices.c`): a VST3 by "Kilohearts" has its
  state read first, reported (the module, a container's unknown
  snap-ins, an unreadable state's reason); still a placeholder keeping
  its .vstpreset -- `daw_flp_khs` returns 1 once v3 makes one ours.
- **Measured** (the corpus, a scratch driver over khs.c under ASan):
  8766 distinct Kilohearts states, 8760 read, no module or snap-in
  unknown; 6 (one project) an older binary layout, refused with that
  reason. Inside the containers Dynamics leads (5390 instances), then
  Gain, Reverser, Delay, Filter (notes/vst-replace.md "v2:
  built").
- **Checked**: tests/khs_test.c (35), tests/flp_test.c 166 (Kilohearts
  plugins reported, another vendor's same bytes not, the .vstpreset
  kept); `tools/fuzz.py khs` (a state, or state.json's text alone past
  the zip's CRC; made seeds and six from the corpus), 2 minutes, every
  corpus replayed; the FL corpus under ASan (`flp_census.py --check`);
  `make check`.
- **v3a, built** (`src/import/khs_build.c`): Kilohearts' modules made
  ours, whoever read the state -- Disperser as the disperser (d10b's is
  Kilohearts'), kHs Limiter as the limiter at a 0 dB ceiling (lim(x pre,
  thr) post = thr post lim(x pre / thr, 1): ours at pre / thr, a Utility
  after at thr post, one before for what's under 0 dB), kHs Distortion as
  the saturator (saturate soft, overdrive tube, hard clip hard, foldback
  fold; its drive in dB, under 0 through a Utility; bias / spread /
  dynamics / the DC filter off reported). One device a module (a rack
  when several: the mixer takes the last one added as the slot's); a
  module that's off bypassed, `flp_mixer.c` keeping it so. FL: a made one
  remembered (`daw_flp_native`, FLP_NATIVE_KHS), its automation -- by
  Kilohearts' VST3 indices, unknown -- reported instead of laid on our
  parameters.
- **Measured**: the 508 FL 24+ projects, 3326 Kilohearts instances now
  ours (Disperser 1296, Limiter 1279, Distortion 751), none automated.
  The Convolver waits (v3b): its common setups are a sliver of Metallic
  with feedback -- a resonator -- so ours needs feedback first
  (notes/vst-replace.md "v3a: built").
- **Checked**: khs_test 53 (each mapping, the Limiter's identity in its
  three shapes, the ranges held, the reports), flp_test 171 (a Distortion
  that's off stays bypassed in a slot, a Limiter ours, automation on a
  made one reported, no lane laid), the khs fuzzer building what it reads
  (3 minutes), the FL corpus under ASan, `make check`.
- **v3b, built** (two power cuts on the way; the trees remade clean
  each time): the convolver's **feedback** -- decided: baked
  into the response, not a live loop. c-µdsp's `udsp_irfb` (fc8d120):
  H / (1 - g e^(-iwd) H) over one real transform twice the frames kept,
  the delay's rotation from the FFT's own twiddle table. The loop runs
  through the response and the predelay it's built with, its gain the
  knob over the loudest |H| (stable below 100 %; 100 % held at 0.999), to
  -90 dB or 30 s; `size()` counts it. A true stereo response is fed back
  a channel at a time. And a **fade out** (the last share down to 0, a
  line). Then Kilohearts' Convolver onto it (`khs_build.c`): the impulse
  by its factory path from the local Kilohearts folder
  (Impulses/User/Kilohearts; DAW_FLP_FILES' new `impulse` hook) or the
  sample its state's zip carries (`daw_khs_member`, kept beside); trims
  as start / end, size as stretch, fades as shares of the slice heard,
  pre-delay, reverse, feedback, mix; tone reported; an impulse not there
  a placeholder naming it (`daw_khs_buildable`: "a placeholder", not
  "none of ours").
- **Found**: the trims and fades are positions / shares (untouched ones
  are trim_end 1, fades 0); the common Metallic setups a 4-40 ms slice
  with feedback 0.64-0.89 -- with it, 9 ms of click becomes ~3/4 s of
  ringing at a pitch (a scratch render). The screens' convolver case had
  been picking the Disperser since v1 added a row to the picker (fixed:
  five up).
- **Measured**: the FL 24+ corpus' Kilohearts Convolvers 187 of 193 ours,
  the 6 left Grains/Percussion/Cowbell.flac (not an impulse; named);
  tone the only thing left out (186).
- **Checked**: c-µdsp's irfb_test (the loop simulated in time: 6e-8),
  `make check` there; convolver_test 44 (a comb from one tap at +-90 %,
  its frames, size, the cap; fade out's line), khs_test 62 (the factory
  path asked, every value, fades as shares, a missing file, `..` refused,
  no hooks, its own sample kept then read), flp_test 172 (through FL's
  hook); the khs fuzzer through the Convolver's paths (3 min); the FL
  corpus under ASan; `make check`; the screens (only the convolver case,
  which shows the Convolver again).

## Session 65 (2026-10-24): v1, the Utility

`notes/vst-replace.md` step 1, v1: a gain device first, the
building block the plugin replacements and FL's levels need. The
calls: Ableton's whole set; later, a Multipass / Snap Heap's
unknown module a placeholder inside its rack, a Convolver's missing
impulse a placeholder with a report.

- **Built** (`src/engine/utility.c`, `daw.utility`): the input's
  channels (left, stereo, right, swapped), either side's phase, a DC
  filter (the saturator's 10 Hz cut); width 0-400 % or mid / side, mono,
  bass mono (c-µdsp's Linkwitz-Riley crossover: the low band's mid on
  both sides); gain -70 (silence) .. +35 dB, balance (the mixer's law),
  mute. Every stage glides, the switches as 20 ms crossfades; channels,
  phase, width and output are each a matrix whose identity is exact, so
  a settled Utility at its defaults skips its work and leaves the input's
  bits. In the effect picker (one row more: the screens' only change).
- **Found on the way**: bass mono as the side minus its low-passed self
  leaves the lows in -- the low pass turns their phase (40 Hz on the
  left came out -1.6 / -6.1 dB); the crossover's split, the low band
  summed, gives -6.0 / -6.0.
- **FL** (`flp_fx.c`, `flp_mixer.c`, `flp_auto.c`): Balance and Stereo
  Enhancer a Utility (gain, balance), their automation onto its
  parameters -- no longer the track's volume, so it no longer fights a
  fader's lane. A slot whose on switch or mix is automated (a placed,
  unmuted clip) is a dry / wet rack, a Utility after the plugin in the
  wet chain and one alone in the dry: its lanes move their gains, one
  FL target making two lanes (`lane_of` returns how many); on and mix
  both automated, the first kept (reported). The master's slots stay as
  they were (no lanes on the master).
- **Checked**: tests/fx_test.c (the stages against their matrices, bass
  mono below and above, the DC, a mute and a phase flip automated
  without a step, blocks of 1024 / 333 / 7 the same bits, the hash; the
  same under `make ARCH=` and clang), tests/flp_test.c 159 (the Balance
  a Utility and its lane, a slot's mix and on switch as two lanes each),
  `make check`, the screens (the picker's row), the corpus under ASan.

## Session 64 (2026-10-24): fl4a, FL's own effects

`notes/flp.md` "fl4": the corpus (Parametric EQ 2 18005,
Limiter 5631, Reeverb 2 3037, Delay 2 1725; FPC / Slicex / the arp few),
DawVert's layouts and its dataset's ranges and automation indices, the
calls (the big four and the small ones, EQ Eight to +-18 dB, a
band-pass shape, a dry / wet rack).

- **c-µdsp** (97539b3, the submodule bumped): `UDSP_EQ_BAND_PASS`,
  appended.
- **EQ Eight**: the band pass a ninth shape (its name list asserted
  against c-µdsp's count), gains +-18 dB.
- **`flp_fx.c`**: `daw_flp_fx` makes a slot's Fruity plugin ours when
  its state is long enough -- Parametric EQ 2, Limiter (both modes),
  Reeverb 2, Delay 2 (dry / wet racks), Compressor, Soft Clipper,
  Balance, Stereo Enhancer -- scales DawVert's or read off the
  projects' defaults (notes/flp.md says which), a report line each
  saying what's guessed; `daw_flp_fx_param` maps FL's automation index
  onto the parameter (FL's 0..1 of the raw range, then our scale), a
  Balance's level and pan onto the track's volume and pan.
  `flp_devices.c` asks it before a placeholder; `flp_auto.c`'s plugin
  lanes go through it (`CONV_PLAIN`, `CONV_GAIN`).
- **On the way**: a sampled segment's samples closer than a tick are
  one (short segments made jumps of their own).
- **Checked**: tests/flp_test.c 156 (a group of eight slots, each
  effect's values and its automation), the fuzzer's new seed, the corpus
  under ASan, `make check`, fuzz flp 300 s, every corpus replayed;
  screens the same but import's EQ Eight bars (the wider gain, nine
  shapes). On
  project E against FL's render: the drop within 0.4 dB a bar (1.4
  before), the intro 10 dB down (14), bar 5 and the tail behind
  Effector and Kilohearts' placeholders.

## Session 63 (2026-10-24): fl3, FL's automation

`notes/flp.md` "fl3": the corpus measured for automation
(21982 targets in 812 files: plugin parameters first, then slots,
volumes, faders, the main pitch / volume; tempo 64), the calls
(shapes exact through extra points, plugin lanes kept on placeholders,
a folded fader's lane offset in dB, pattern automation onto lanes).

- **Found first**: a point's time is beats from the point before
  (DawVert sums them); an automation item's start / end offsets are
  f32 beats (-1 none) in FL 12, 20 and 25 alike; 227 comes before the
  clips' 234 (the channel by number); FL's tempo automation is 60 +
  120 x the value in BPM, values past 1 included (1.1667 = 200 BPM,
  checked against the projects' init values); FL repeats a remote
  control (project E: one target listed eight times); 223's values are
  the control's own units (12800 / 16000 scales; a plugin's and a
  slot's partly f32 bits).
- **Read** (`flp.c`): 234 (the points, absolute beats), 227 (the
  remotes), 223 (a pattern's values).
- **Built** (`flp_auto.c`): the targets decoded -- a channel's own
  (volume, pan; the rest named and reported), its plugin's, an
  insert's in both encodings (fader, pan, slot, route, plugin), main
  (tempo; volume, pitch, swing reported); a lane each, the value
  converted (a fader's and a channel knob's dB as fl2's curves, plus a
  folded part's static dB, clipped at +6 and counted), each placed item
  its window of the points, the value held before it a jump into it.
  Shapes: a straight or single-curve segment one of our points when the
  conversion is linear (a bend: our curve = -tension, a guess), a double
  curve two, a hold a jump, the rest sampled 32 a segment and thinned to
  0.002 of the travel (0.05 BPM for the tempo). The tempo's events
  merged with the signature's changes as the .dawproject import does
  (`flp_build.c`), a no-op one skipped. `flp_mixer.c` keeps where each
  insert, slot device and instrument went (`FLP_PLACED`, `inst`).
- **The model**: a lane on a placeholder keeps the parameter's index
  (inert, as before); `project.c` saves it as `"index"` and reads it
  back on a placeholder; `daw_plugins_resolve` moves a placeholder's
  lanes onto the plugin (they'd have been dropped on save, and lost
  their device on resolve).
- **Left** (reported): the master's automation (no lanes on the
  master), a slot's on / mix (a rack chain's level isn't a parameter),
  the main pitch, the channel's envelopes / arp / pitch / mod X Y, a
  plugin's values in a pattern. For the VM: the tension formula, which
  segment a point's shape belongs to (the one ending at it, assumed:
  a clip's last point carries a tension in 45 % of the corpus' clips,
  its first in 9 %), smooth /
  stairs / pulse / wave, FL's index of a VST3's parameter (taken as the
  plugin's own: the scan filters none).
- **Checked**: tests/flp_test.c 144 (a song of clips: a ramp on a
  plugin's parameter and a channel's volume, placed whole and windowed;
  a hold on a flattened insert's fader; the tempo; the master's and
  the main volume reported; a single curve one bend; a pattern's steps;
  a save and load keeping a placeholder's lane), plugins_test (a lane
  moved on resolve), the corpus under ASan (1248 files), `make check`,
  `tools/fuzz.py flp` 300 s and every corpus replayed clean.
  On the test projects: project H 13 lanes (its tempo clip among
  them, holding the song's tempo); project C 11 lanes,
  3981 points, 7.8 s as before; project E's 27 clips aren't on its
  playlist (reported as such).

## Session 62 (2026-10-24): fl2, FL's mixer

`notes/flp.md` "fl2": the calls (groups + returns, a
one-channel insert flattened, a slot's mix a rack, the curves
provisional).

- **Found first** (on project E): an insert's name comes before its 236
  (read the other way the routing makes no sense); FL 25 writes a
  channel's insert as event 104, not 22 (why DawVert routes every
  channel to the master); FL 2025's value targets are 0x7000 + insert *
  64 + slot, the low half 0x1fXX a parameter (slot on / mix, volume,
  pan, separation, EQ) or 0x20XX a route's level -- DawVert's
  `unknown3`. FL 25 stores the inserts only up to the last one used.
- **Read** (`flp.c`): FLP_INSERT (name, flags, ten slots, routing,
  route levels, volume, pan, separation, EQ used), the channel's insert,
  volume and pan; 216 / 225 in both encodings.
- **Built** (`flp_mixer.c`; `flp_devices.c` split out of
  `flp_build.c`, `FLP_BUILD` shared): what sounds; returns (no channel,
  never a fed insert's only target; up to DAW_SENDS); each other
  insert's place -- a bus before the master, whose route FL leaves on
  (the other route reported); the tree in FL's order; flattened inserts;
  the slots (bypass, the rack for a mix below 100 %), the master's on
  the master; faders by a power curve through 12800 = 0 dB and 16000 =
  +5.6 dB (route and send levels too), channels' volume knobs squared;
  pans, mute, solo; sends; a level-0 route keying the target's first
  effect.
- **The model**: `daw_device_route` takes any bus past the main one on
  a placeholder (kept for the plugin; the plan reads only a type's
  buses) -- a project's load dropped a placeholder's sidechain before.
- **Checked**: tests/flp_test.c 129 (the test song has a mixer now: a
  group holding a channel and a flattened insert, a return, a
  sidechain kept through a save and a load, a rack, a slot off, levels),
  the fuzzer's tree invariants, the corpus under ASan. On the test
  projects the trees follow FL's routing; project E's drop within 1.4 dB
  of FL's render, the intro and bar 5 down 14 / 36 dB behind FL's own
  and Kilohearts' plugins (placeholders): not judgeable until they play.

## Session 61 (2026-10-24): fl1, FL Studio projects imported

`notes/flp.md`: the question (how close to 1:1 an FL
Studio converter gets), a corpus of 1251 FLPs measured, the calls, fl1.

- **The reader** (`src/import/flp.c`): FLhd, the chunks up to FLdt, the
  events into a document (`flp_internal.h`'s FLP_DOC): channels up to
  the first mixer insert (type, name, sample, root key, sample and
  effect flags, the plugin's name and state, the volume envelope's on,
  the stretch, a layer's children), patterns (24-byte notes, 20 before
  FL 12), the first arrangement's playlist items (32, 60, 80 or 88
  bytes: the one where every item has the pattern base), its markers.
  FL 25.2+'s event 172 is 3 bytes (all 272 such files; DawVert's reader
  slips there and loses the tempo). Text UTF-16 from FL 11, bytes
  before (UTF-8 kept, Latin-1 converted). Limits: 16 M notes, 4 M
  items, 4096 channels; a short file read as far as it goes.
- **The project** (`flp_build.c`): the tempo (156, else 66 + 93/1000,
  else FL's 140), the signature and its markers' changes, the other
  markers; a track per channel in the rack's order, none for a layer,
  an automation clip or an audio clip channel never on the playlist; a
  pattern item -> a clip per channel with notes in its window (the
  start offset), a layer's notes on its channels, length 0 a step,
  velocity /128; an audio item from its start offset (f32 ms), fades
  (ms), gain, a stretched one warped (FL 25+: the sample spans time /
  192 beats x 2^(mult / 10000) -> its BPM; re-pitched); the sampler
  (folder.c's single keymap, FL's root key; one shot unless it loops or
  its volume envelope's on; a loop over the whole sample when it has
  no loop points); a VST3 a placeholder whose state is a .vstpreset
  made of the wrapper's records 3 and 2 (the class id from COM order),
  a VST2's state kept as .fst, FL's own as .flstate. Ticks x10 (PPQ 96),
  clamped at 2^40; overlapping clips reported.
- **Files** (`flp_file.c`): the zip's .flp (the one named as the zip,
  else the first), samples by file name in it (extracted under
  ~/.cache/ctui-daw/flp/NAME-HASH: files.c's `daw_file_work_dir`, now
  .dawproject's too), else beside the .flp. `daw_flp_is`: an .flp, or a
  zip holding one.
- **Ways in**: `ctui-daw import X.flp|X.zip FOLDER`, any SONG, the
  browser (▣ on an .flp or a zip with one; the import job takes either).
- **Checked**: tests/flp_test.c (104), `tools/fuzz.py flp` (seeds:
  `FLP_SEEDS=DIR build/test/flp_test`), `tools/flp_census.py --check
  build-fuzz/bin/fuzz-flp` over the FL corpus. On the test
  projects: project C (FL 26.1) 80 tracks, its 21 Serum 2s with
  their patches; project E (FL 25.2) against FL's own render: the intro
  0 ms apart and within 0.7 dB a bar, the drop within 1.5 dB with Serum
  2 playing its FL patches, no mixer yet.

## Session 60 (2026-10-24): u1e, the plugins' requests in flight

`notes/daw-threads.md` u1e: a plugin's state at a save and its
parameters' texts, the UI thread's last waits on a helper.

- **Measured first** (`ctui-daw plugins --try` prints them now): a
  state 0.08 ms (Dexed, 6 kB), 0.8 (Serum 2), 1.6 (Surge XT, 50 kB); a
  text ~20 us each. Small. What mattered: a helper hung but not gone
  had every request wait its 10 s on the UI thread -- every text drawn
  one -- and a reply that came after its request gave up was taken as
  the next request's.
- **vst3host.c, requests in flight**: a ring of what each reply's for
  (`ASKED`: a waiting caller, one given up on, a text, a state asked
  ahead); the helper answers in order on its own main thread, so a
  reply is the oldest's. `ask()` sends and reads replies until its own,
  putting the others where they go; given up, its entry's marked
  dropped. The oldest request past 250 ms (`STUCK_NS`): asks fail at
  once, texts aren't waited for, until the helper catches up.
- **Texts**: asked unless known or on the way (a newer value asked
  while an older one's out), waited for 2 ms (`TEXT_WAIT_MS`: a quick
  plugin's comes in the frame that asks); the last text for the
  parameter meanwhile (a drag's, a step behind) unless the helper's
  stuck; a late one kept when the tick's `daw_vst3_bridge_events`
  reads it.
- **States**: `daw_vst3_bridge_state_ask` / `_state_take` (by a
  deadline, `daw_vst3_deadline`); `get_state` is the two. A save's
  `daw_plugins_keep` asks every instance first, then takes each by one
  10 s deadline. Ten Surge XTs 13.4 -> 2.7 ms, eight Dexeds 0.6 -> 0.14,
  four Serum 2s 1.1 -> 0.3 (a scratch bench over the bridge).
- Tests (bridge_test's test_inflight): two states side by side; a
  helper SIGSTOPped -- the last text at once (2 ms), a parameter with
  none: the caller's own, a state not come by a 30 ms deadline dropped,
  then past 250 ms no stale text and asks failing at once; SIGCONT --
  the late text kept for its value, a state and a text each their own
  reply. `make check` (SAN, TSAN, SSE2, clang, plain, lint).

## Session 59 (2026-10-24): a code quality pass -- the gates, the big files split

Decided: before the noted DAW items, the gates a sibling project has
that ctui-daw didn't, and the huge files split. Taken over from that
port, adapted:

- **The suites side by side** (tools/run_tests.sh; outputs in
  build/test-out/, not $(BUILD)/test/ where the binaries live): 11.6 s
  -> 3 s. It showed bridge_test's "helper gone while loading" racing:
  under load the helper loaded before the kill. The test plugin now
  holds initialize() back by $DAW_TEST_PLUGIN_SLOW ms, set for that
  case only.
- **`make check`**: SAN, TSAN, SSE2 (ARCH=), clang (build-clang), the
  plain build, lint -- ~75 s on 16 threads.
- **`make lint`** (tools/lint.py; -isystem kept in the
  database for VST3's headers; bugprone-suspicious-memory-comparison
  quiet: renders are compared bit for bit on purpose), ruff and
  shellcheck. The first run: 176 findings, triaged by three agents
  (engine / import, io / vst3 / ui / tools, tests) and checked: real
  ones fixed -- bridge.c's mono input read a NULL inactive bus on the
  realtime side; project.c's and devjson.c's warnings with warnlen 0
  wrote through NULL; qsort of NULL in a kit; the VST3 host's
  attrs_set_binary(NULL, n) crashed the helper; export_close walked NULL
  arrays after a failed calloc; screen.c's retired list dangled when
  undo's history failed to allocate; an uninitialised tempo label; %u
  for an int; tests: a leak in engine_test, ui_test read views[-1] /
  groups[-1] after a failed search, zip_write.h used memory a failed
  deflate never wrote, and ~25 setups that would crash rather than
  FAIL -- plus -Wshadow and widening casts. 61 left in
  tools/lint-baseline.txt, each under its reason.
- **tools/fuzz.py** (FUZZ=1, build-fuzz/; the harnesses linked with
  the whole library, so DAW_SFZ_NO_LOAD is gone; corpora in
  ~/.cache/ctui-daw/fuzz/): not libFuzzer's -fork mode -- clang
  23.1.3's fork driver segfaults in itself now and then
  (FuzzWithFork -> secondsSinceProcessStartUp), a two-branch toy target
  too, so --jobs runs separate fuzzers on the shared corpus, restarted
  after a crash until the time's up. ~6 minutes over the three: clean,
  the corpora 18196 / 15320 / 198 inputs.
- **`make COV=1 coverage`** (tools/coverage.py): the engine 90.5 % of
  its lines, src/ui 89.9 %, src/import 82.3 %, src/io 63.5 %, the
  screen 0 % without SCREENS=1.
- **The screens' `plugins` case** had been failing since d9c (the test
  sine grew to 5 parameters, the case waited for "3 parameters"): it
  waits for each plugin's own line now.
- **The big files split** (CLAUDE.md "Files"): plan.c
  4531 -> plan.c 459, plan_build.c 1082, plan_process.c 891 (a block's
  whole run in one file: its per-sample helpers inline),
  plan_control.c 640, plan_deps.c 561, plan_latency.c 338,
  plan_internal.h; screen.c 2368 -> screen.c / _frame / _keys /
  _mouse / _file (646 / 428 / 495 / 448 / 344); arranger.c 1797 ->
  arranger.c / arr_edit.c / arr_keys.c; fm.c 1745 -> fm.c 1191 +
  fm_params.c (its parameters described); dawproject.c 1710 -> the
  document and time / _tracks / _clips; chain_view.c 1489 -> + 
  chain_menu.c; arrange.c 1449 -> + arrange_audio.c, arrange_tracks.c.
  Done mechanically: chunks cut at section headers, then the compiler's
  "undeclared" errors told which statics another file needs -- each
  renamed with its module's prefix at the exact positions, declared in
  the internal header. The same bits (the goldens, dawbench's hashes),
  the same speed (dawbench, HEAD vs split, interleaved: within noise),
  every screens case "same". `make boundary` checks an X_internal.h is
  only included from its directory.

Then, decided: a formatting-only commit (`make format` under
clang-format 23: 46 files, includes sorted, tables realigned; the same
bits, every screen the same) and `clang-format --dry-run` in lint
(`make format`'s list now tools/*.c and the fuzzers too).
Not ported:
musl-check, deps.py (make boundary covers the layering), valgrind.

## Session 58 (2026-10-24): p5, fewer splits

`notes/daw-threads.md` p5. The render and the engine cut a
block at every note of the score -- a process each side of it, on the
pool a fork and a join; the devices take notes at offsets already
(daw_process_split, the MIDI effects' walks, the bridge), the
modulators and automation run on grids of their own.

- **plan.h**: `daw_plan_note_at` (a note at an offset of the next
  process; `deliver` had the offset), `DAW_PLAN_NOTES_AT` 64 a process
  (each instance's queue holds 128: room for a MIDI effect's).
- **score.h**: `daw_score_take` -- what a process of up to N frames takes
  from the score, cut short past `most` (never between two notes on the
  same frame). render.c and engine.c deliver those at their offsets;
  `segment()` no longer stops at the next note (the loop's end, the
  metronome, the count-in and live MIDI in still cut).
- **arp.c, a bug found by it**: after a key (an off, a change) at offset
  x, the next step was looked for from the last step on, not from x --
  a key just after a step of the map, in a block that began before it,
  played that step (at the block's start, before the key). Score keys
  came at offset 0 until now, so only an automated rate change could
  show it. Now `t` is at least x.
- **genproj --humanize TICKS**: each note's start moved up to TICKS
  either way (its own numbers: the default songs the same bytes), a
  played part's frames. genproj's own songs gain little: their notes
  share a few frames (1892 -> 1796 processes for 1794 blocks at 256).
- Measured, `--humanize 20`, the same hashes as HEAD at 64 and 256 on 1
  and 8 threads (each project loaded in the same order: the modulators'
  seed, PLAN.md). Offline at 256, 8 threads: p50 ~143 -> ~132 us, p99
  425-440 -> 369-385; one thread ~5 % less. Live (pw-private, house, 10
  s), 8 threads: 256 frames p50 185 -> 167, p99 626 -> 573, 30.8 ->
  26.4 % of a core; 64 frames 69 -> 61, 310 -> 286, 44.8 -> 38.4 %; one
  thread the same (no fork to save). No xruns.
- Tests (midifx_test): a key at 6014 in a block from 5120 starts the
  arp at the key (fails without the fix); every MIDI effect at 70
  made-up settings and keys off the grid, blocks of 256 and 97 the same
  notes as blocks of one; the render and the engine: 280 events at
  their frames, a process a block (none cut at a note), 100 notes a
  tick apart cut past 64 in blocks of 1024, the engine guarded. Suites
  on v3, SAN, TSAN, SSE2, clang; boundary; test-pw.

### Session 58, then: u1, the UI thread's stalls

`notes/daw-threads.md` u1. Measured first: a plan's rebuild
per edit is 0.3 ms (instances kept; dawbench's 53 ms is the first
build), a new built-in instance at most ~5 ms (the FM) -- the build
stays. What stalled: Surge XT's load (148 ms cold, inside the build, one
after another), an audio clip's import (a 10-minute 44.1 kHz file 1.8 s),
SFZs / samples / responses, a .dawproject import. The calls: a
placeholder at once, a plugin silent until ready, the old project
playing until the new one's swapped in.

- **u1a, `src/io/loader.[ch]`**: one thread; a job's run() there, its
  apply() on the UI thread when collected (an eventfd ctui's loop
  watches); keys to cancel by; progress. loader_test (order, cancel
  queued / running / done, freed with jobs left).
- **u1b, audio clips**: `daw_clip_placeholder` / `_load_run` /
  `_load_apply` (audio_clip.h): a sample marked `loading` (its length
  the header's at the project's rate: the sinc's formula without its
  table), no plan plays it (`daw_clips_regions` skips it), filled in
  place once read -- its pointer the same, so the history's snapshots
  stay right. The clip's title says "(loading)". The UI's part 0.05 ms
  of the 1.8 s.
- **u1c, samplers and convolvers**: a keymap or response `loading`
  likewise; the plan gives its instance NULL meanwhile (`data_of`), so
  the filled one makes a new instance (the keep rule compares data).
  `daw_keymap_take` (model.h) moves a scratch project's keymap and
  samples in (the project's own whole sample of a path reused);
  `daw_sample_ir_placeholder` / `_fill`. SFZs, single samples and pads
  through it; a file's envelope onto the knobs left at their defaults.
  `daw_sample_load` skips placeholders.
- **u1d, plugins**: `DAW_VST3_HOST.behind` (the live host's): the
  helper spawned, not waited for; `daw_vst3_bridge_settle` (the tick's,
  via `daw_plugins_settle`) gives it its state and reads its values
  once READY, keeping what the device asked meanwhile where it differs,
  then `DAW_BRIDGE.ready` -- before it the block falls back (an effect
  its input, an instrument silence). Asks before READY fail at once (no
  10 s wait), texts aren't kept then. `DAW_PLUGIN_LOADING`, "loading…"
  on the panel. Five Surges: the UI's install 395 -> 0.7 ms, all up 79
  ms later; five Dexeds 66.5 -> 4.3 ms. Offline (render, export, --try)
  still waits.
- **u1f, a .dawproject import**: converted, saved, loaded on the
  loader's thread, swapped in at apply (Esc stops it; a plugin rescan's
  result waits meanwhile -- the load reads the types; `next_id` atomic).
  A save / export / freeze waits for the loads (`daw_screen_loads_wait`),
  an import done meanwhile held to the next tick.
- Tests: loader_test; audio_clip_test's behind (placeholder, no region
  meanwhile, the same frames / waveform as at once, a cancelled
  conversion leaves no copy); behind_test (new: a sampler / convolver
  on a placeholder silent / dry, then the same bits as loaded at once;
  an engine's instance made again; a sample reused); bridge_test's
  behind (the input through, a value asked while loading sent, an
  instrument silent, a helper killed while loading). Suites on v3, SAN,
  TSAN, SSE2, clang; boundary; test-pw, test-x; screens.py the same
  (the import case through the loader; plugins' load % noise).
- Not done (PLAN.md): u1e (a plugin's state at a save, its texts), a
  folder's load.

## Session 57 (2026-10-24): p4, the plugins' round trips overlapped

`notes/daw-threads.md` p4. A bridged plugin's block was a
round trip on its thread, one plugin after another (~15 us each for a
cheap one, mostly the two futex wake-ups); now a task waiting on its
helper parks and its thread takes other work.

- **device.h**: `start` / `ready` / `finish`, appended (NULL for the
  built-ins): process in two for a device whose work runs elsewhere.
  bridge.c's `daw_bridge_start` hands the block off (0: done whole --
  no helper, a late answer still out), `daw_bridge_ready` reads `done`,
  `daw_bridge_finish` waits and reads the outputs; process is the two.
  vst3dev.c's types have them.
- **plan.c**: `run` split into `run_begin` / `run_end` (the buses, the
  sleep, the latency read back). `task_on` runs a task's ops from one of
  them, parking at a device with `start` (a PARK slot per plugin per
  thread, made by pool_state); `unpark` goes on with a parked task whose
  answer came, or waits for the oldest. `tasks_run`: answers first, then
  the queue, then the oldest parked. A plan with plugins runs on tasks
  on one thread too (pool_state without a pool; `n_async`).
- **The bell** (`daw_pool_sleep` / `daw_pool_ring`, pool.c's futex): in
  such a plan a thread with nothing to take spins 5 us then sleeps,
  rung by a push and the last task's end. Before it, idle workers held
  the cores the helpers needed; live on 8 threads a song with plugins
  was killed in its first cycles (RLIMIT_RTTIME: realtime workers
  spinning inside a cycle past 200 ms -- the pool's nap is between
  jobs; HEAD did it, found measuring this).
- **The estimate**: a parked task's answer waited for is idle in
  `daw_plan_cost` (8 threads summed the same helpers' time 8 times: the
  count stuck on 8 for a song one thread plays at 18 %).
- **dawbench --plugins**: the cache's plugins through their helpers,
  offline, as `render` has them.
- Measured: genproj's house with an LSP Compressor Stereo on each of its
  43 tracks. Offline at 256 frames, one thread: p50 1210 -> 649 us (545
  without the plugins), p99 1935 -> 1114; 8 threads p99 3148 -> 1044,
  max 6075 -> 3186; the same hash. Live (pw-private, 10 s): 256 frames
  one thread p50 1266 -> 765, p99 1914 -> 1241; 64 frames 519 -> 228,
  935 -> 494; 8 threads, killed before, now p99 719 (256) and 517 (64);
  adaptive back to one thread at 10 s at 64 frames. No xruns.
- Tests: bridge_test's overlap -- six tracks of a voice and two test
  gains (x0.5, x2: exact) the same bits as without them on no pool and
  2, 4, 8 threads, nothing allocated or locked on any thread; four sines
  stalled 50 ms in one block: 50 ms on one thread (200 without p4).
  Suites on v3, SAN, TSAN, SSE2, clang; test-pw.
- Not done: the helpers realtime (rtkit's defaults: 15 processes, 25
  threads a user, 10 taken -- 43 helpers can't all be); a thread waits
  for its parked tasks oldest first; a block's deadline counts from its
  finish; heavier plugins not measured. `make format` with clang-format
  23 reformats ~50 files nobody touched: left alone (only the lines
  changed here formatted, clang-format-diff).

## Session 56 (2026-10-24): p3, live on the pool -- realtime workers, an adaptive count, a hint

`notes/daw-threads.md` p3. The realtime thread's process on
the pool, its workers realtime; decided on how many: adaptive,
with the last count a project ran on kept as a hint read at its load.

- **The pool** (`engine/pool.[ch]`): `daw_pool_new_with` (`DAW_POOL_OPTS`:
  a hook making the workers' threads, one run on each before it returns,
  the spin); `daw_pool_wake` (the cycle's start: workers spinning by the
  time the ops start), `daw_pool_rest` (its end: asleep now, not after
  their spin -- 8 threads at 64 frames 90 -> 44 % of a core);
  `daw_pool_use` / `daw_pool_using` (the threads taking jobs, the rest
  parked on a futex of their own; one: the plan's plain loop); a nap
  every 50 ms awake (RLIMIT_RTTIME: rtkit's 200 ms kill a realtime
  thread that never blocks); `daw_pool_tid`.
- **The driver** (`io/driver.[ch]`, pw.c): `daw_driver_pool` -- its
  workers made by module-rt's thread utils (it makes realtime only the
  threads it made: -ESRCH otherwise; rtkit takes the thread id it
  records), asked for realtime once running, the answer read back by
  `daw_driver_is_realtime` (the kernel's, by tid: module-rt says 0 also
  when rtkit refuses -- its burst limit, 25 requests in 20 s a user --,
  it asks from a thread of its own, glibc's pthread_getschedparam
  answers from a cache; musl's sched_getscheduler is a stub, so the
  system call). FTZ on each worker. RR 20 here, as the data loop.
- **The engine**: `daw_engine_set_pool` (songs installed after run on
  it), `daw_engine_threads(e, n, adapt)` (a command: the RT side's own
  pool pointer with it -- TSAN found the publish reading the UI's),
  `DAW_ENGINE_STATE.threads`. Each cycle's one-thread estimate: its time,
  the pool's part replaced by the threads' summed work
  (`daw_plan_cost`: a clock read where a thread starts and stops waiting
  for a task, not per task).
- **Adaptive** (`engine/adapt.[ch]`, decided): one thread until a
  cycle passes 0.5 of its period, then every thread at once; on the
  pool, a window (5 s playing) with no cycle past 0.8 tries one again; a
  try back up before its wait doubles the wait (to 80 s), one that held
  resets it. Stopped, nothing counts. Why a try: on 8 threads the
  estimate's median read 0.25 against one thread's 0.12 (dubstep and
  house, 64 frames) -- the work spread over cores costs more -- so it
  bounds one thread, it can't measure it.
- **The hint** (`io/livehint.[ch]`): `~/.cache/ctui-daw/live/<FNV of the
  real path>.json`, `{"project", "quantum", "threads"}`, saved when the
  project is left (quit, another opened; play's end), read at its load;
  another project's, another quantum's, out of range, broken: not taken.
- **play**: `--threads N` (fixed), `--stats` (cycle times by the us,
  CPU), the count in the status line and each change printed.
- Measured (tools/pw-private.sh, three genproj songs, 10 s each, fixed
  counts; notes/daw-threads.md has the table): no xruns
  anywhere; 64 frames p50 153-158 -> 67-85 us, p99 327-394 -> 245-300 at
  4-8 threads, 12 -> 23-26 % of a core at 4, 43-46 at 8; 256 frames p50
  615-667 -> 177-254, p99 1044-1126 -> 604-645. Adaptive: genproj's
  songs at 64 and 256 stay on one (12-13 %); at 32 frames on 8.
- Tests: engine_test plays the goldens on a live pool, also with the
  count moved every 3rd cycle (4, 1, 2, 3: every sample the
  reference's); the pool's hooks, wake and rest; the null driver's
  pool; driver_test (test-pw): a pool's realtime workers the ones the
  kernel schedules so; threads_test (new): adapt's arithmetic, the
  hint's file. Suites on v3, SAN, TSAN, SSE2 and clang; test-pw; TSAN
  over a live run (null driver, 8 threads). screens.py: the same
  (rackmod flaky once; plugins fails at HEAD too).

## Session 55 (2026-10-24): several cores -- p0 on paper, p1, p2 the threads

The idea: the engine on several cores, tracks that don't depend
on each other at once, a group once its children are done. The study:
`notes/daw-threads.md` (p0-p5, u1); p0 built, no threads yet.

- **`daw_plan_op_deps`** (plan.h; plan.c's `deps()`, at the build): what
  each op would wait for on other threads -- the last op before it to
  write what it reads (a buffer, an instance's state, a meter, a stem, an
  audio track's player), as if every buffer were its own. `daw_plan_op`
  names an op. plan_test's test_deps (103 assertions).
- **`daw_plan_profile_hook`** (PROFILE=1): each op's time per process.
- **`dawbench --graph [--handoff NS]`**: the blocks again on paper on 2,
  4, 8 threads and the critical path, and what that path is made of.
- Found: 3.5-4.0x at most (8 threads 3.3-3.8x), the worst block at 64
  frames 640-805 -> 499-561 us. The returns' reverbs are on the critical
  path: every track's sends are in the plan, off or not, so a return
  waits for every track; off sends not waited for (an experiment, not
  kept) lift it to 4.5-4.8x, the worst block to 312-382 us. Blocks split
  at every note event (1.01-1.06 processes a block on genproj's songs).
- The render hashes unchanged (dubstep 64f24f4c83fd502e). Suites on v3,
  SAN, SSE2 and clang; `make boundary`.

Then p1 (the same session): every buffer its own, still one thread.
`buf_take` a new buffer each time (genproj's songs: 68, 0.56 MB; the
bench unchanged, 10.0-10.1 % of a core, the same hashes). The
dependencies now with write-after-read too (a rack copies its input out,
then clears that buffer: p0 had missed it), exact for the buffers as
they are. `daw_plan_shuffle`: the ops in a random order their
dependencies allow; plan_test's test_shuffle (16 orders, the same bits;
it fails without the write-after-read waits) and `dawbench --shuffle
SEED` (genproj's three songs, their hashes under four seeds). What the
ops share besides buffers listed for p2 (the scratch, the streamer's
claim). Suites on v3, SAN, TSAN, SSE2 and clang; `make boundary`.

Then p2, the threads (the calls: a physical core each, the
export on threads by default, off sends' waits freed now).
`src/engine/pool.[ch]`: a pool run from one thread at a time, the
caller among its threads, workers spinning 200 us then on a futex.
plan.c: the ops as tasks (made with the dependencies), a process on a
pool through a ready queue, a thread going on with the costliest task
it made ready; a silent mix doesn't wait for its source (`mix_silent`,
the edges marked at the build); the scratch per thread; the streamer's
claim a compare-and-swap (TAKING). `DAW_HOST.pool`, attached at
`daw_render_open_host`: export, freeze, bounce, `render` / `export
--threads N`, config.json's `"threads"` (0 a core each, 1 none),
`src/io/cpu.[ch]` for the physical cores; live untouched (p3).
`dawbench --threads N`. 256 frames: 9.9-10.3 -> 2.7-2.8 % of a core on
8 threads (3.7x), the worst block 0.99-1.14 -> 0.52-0.58 ms; 16 threads
(the siblings too) a 10 ms worst block -- a worker the desktop takes the
CPU from holds the block up. `render` 1.25 -> 0.57 s, `export --stems`
2.2 -> 1.55 s, the same bytes. plan_test's test_threads (2, 4, 8
threads, moves while it renders, rt_guard's `daw_rt_guard_all`); TSAN
over two genproj songs on 8 threads. Suites on v3, SAN, TSAN, SSE2 and
clang.

Found, not the threads': a project loaded twice in a process renders
differently the second time -- the modulators' randoms are seeded by the
rack's id, ids from model.c's process-wide counter (HEAD the same; the
bench's hashes are those of its own order). PLAN.md.

## Between sessions 53 and 54: s7's speed passes (2026-10-23/24)

Each the same bits (the render hashes at 256 unchanged on gcc -O2, -v3 and
clang); dubstep's PROFILE=1 ms, the projects in % of a core (gcc -O2,
pinned, A/B against HEAD):

- genproj, not the engine, made clang differ: two rnd() calls as one call's
  arguments, evaluated in the compiler's order (fixed in tools/genproj.c).
- Multiband: the three bands' compressors in one udsp_udcomp_gains call,
  114 -> 96; the Compressor 79 -> 72 (c-µdsp's leaner exp2 / log2, key
  passes). The synth: a voice's period in two halves around one
  udsp_zdf_monos, env 2 not rendered when nothing reads it, 141 -> 132.
  Projects 14.5 / 14.5 / 14.9 -> 14.0 / 14.2 / 14.5 (-v3 12.5-12.8,
  clang 13.4-14.2).
- The sampler 94 -> 20: its window filled a frame at a time by memcpy (6.4 M
  calls) and a 64-voice scan every period, now runs and a bitmask of the
  sounding voices. The reverb 113 -> 101 (c-µdsp's FDN pushes a block at a
  time), the convolver 85 -> 81 (its head's four chains side by side).
  Projects 14.4 / 14.4 / 14.9 -> 13.3 / 13.4 / 13.8 (-v3 11.7-12.1, clang
  12.8-13.2).
- c-µdsp 8a7aaac: the varispeed sinc's table as (point, step) pairs,
  udsp_vsinc_run 1.38x gcc -O2, 1.45x -v3, 1.39x clang; projects 13.1 /
  13.2 / 13.6 -> 12.9 / 13.1 / 13.2.
- c-µdsp a85bead: the EQ's wavefront (a section's two channels side by side,
  each section two frames behind the one before where the registers allow)
  1.25x gcc -O2, 1.64x -v3, 1.11x clang; the parametric EQ 224 -> 199;
  projects 13.1-13.4 -> 12.9-13.2 (gcc), 11.5-11.7 -> 10.8-11.1 (-v3),
  12.6-12.9 -> 12.3-12.7 (clang). The EQ is register-bound on SSE2 -- the
  -v3 gain here is what made x86-64-v3 the default (session 54).

## Session 54 (2026-10-24): x86-64-v3 by default; the Disperser's blocks

(The s7 work between sessions 53 and 54 vendored c-µdsp's kernels.)
The build is x86-64-v3 (AVX2) by default -- the
EQ's wavefront gains most there (above) --, the SSE2 one `make ARCH=` (objects in build*-sse2/). The
binaries are linked `-z x86-64-v3`, so glibc's loader refuses them on an
older CPU ("CPU ISA level is lower than required") instead of an
illegal instruction mid-render; musl doesn't check. The same bits
(-ffp-contract=off; the goldens and the render hashes in both). `make
bench` at 256, pinned, alternated twice: 12.3 / 12.5 / 12.5 -> 10.3 /
10.6 / 10.5 % of a core, the blocks' p99 ~975 -> ~815 us. Suites on
v3, SAN, TSAN, SSE2 and clang.

Then s7's item 2, the Disperser: it called c-µdsp a control period (32
frames) at a time even with its knobs settled, so each call paid the
wavefront's head and tail (15 steps at AVX around 32 frames). Settled,
it now takes the rest of the block at once, as EQ Eight, Multiband and
the reverb do; the rack's band split (bands.c) the same. The same bits
(the state carries across calls). Dubstep, PROFILE=1: the Disperser 29
-> 19-20 ms, the band split 3.9 -> 2.8. c-µdsp's side (its remainder as
a padded wavefront, udsp_vsplat's -0) moves nothing here -- the
projects' 32 stages under gcc -v3 have no remainder -- and keeps the
render hashes in gcc -v3, SSE2 and clang (which match gcc's). Suites
on v3, SAN, TSAN, SSE2 and clang against ../c-µdsp.

Then item 3's delay (6.8 % of dubstep, not looked at before): a frame at
a time it called udsp_eq_stereo twice for one frame and read each line
once. Now a chunk (256 frames at most) at a time: the times first
(their glide doesn't hear the line), the chunk cut to the longest start
whose times are all longer than it (nothing it reads is among its own
pushes), then both lines' reads at once (udsp_line_reads, the chorus's),
the band as one udsp_eq_chain, the pushes written at once. The same
bits: fx_test's new short case (1 ms gliding to 4 and back -- chunks of
under 48 frames --, ping-pong, the band moving) pinned to the frame at
a time's hash, blocks of 1024, 333 and 7; the render hashes in gcc -v3,
SSE2 and clang. Dubstep, PROFILE=1: the delay 69.5 -> 39.7 ms, the
project 10.7 -> 10.4 % of a core.

Then the Saturator (5.6 %): a sample at a time through udsp_shape1 (a
call and a switch each). Once its three knobs settle, the rest of the
block goes to c-µdsp's new udsp_shape_mix (the curves in vector lanes,
the same bits); gliding, a frame at a time as before. 56.5 -> 22.4 ms,
dubstep 10.4 -> 10.0 % of a core; the render hashes unchanged at blocks
of 64, 256 and 1024, in gcc -v3, SSE2 and clang (the projects pick all
four curves).

## Session 53 (2026-10-23): the synth, Multiband, the chorus

s7's next leads (notes/self-improving.md "s7, the next
leads"), built against `../c-µdsp` (its crossover wavefront, line reads
and sines, uncommitted there). Every change the same bits: the render
hashes at 256 unchanged on gcc -O2 and -v3 (64f24f4c83fd502e /
bc78a8942420bffa / eed332661c8b2374) and on clang (a4e43941a3470737 /
db021117b9f3cac8 / 9031d885510e4ee5 -- HEAD's own under clang: they
differ from gcc's, and did before this session; to look into -- answered
between 53 and 54: the engine's bits were always the same, genproj drew two
rnd() calls in an order the compiler picks, so clang built other projects).
Dubstep's PROFILE=1 ms:

- **The synth** (synth.c) 192 -> 141: control() looked at all of its
  282 knobs' smoothers every period; now a bitset of the gliding ones
  (`gliding`, set as a glide starts, cleared as it settles), every
  knob's value in its smoother (`val` one load: the steady ones' as
  set). The matrix runs over the rows with a source (`rows`, kept by
  mask_of) instead of all 16. The oscillators' increments and the
  filter's coefficients only when their inputs move (cr.h's new
  `DAW_MEMO`: an exp2 is a chain of eleven double divisions).
- **FM** (fm.c) 91 -> 57: the same gliding bitset (427 knobs); memos on its
  operators' increments (a side each, ratio and fixed apart), their
  levels' and key's gains, the cutoff, the filter's coefficients.
- **Multiband** (multiband.c) 164 -> 113: c-µdsp's three-band crossover
  as one wavefront (3.8x on the kernel), and a whole block at once when
  the splits don't glide (eq8's rule).
- **The chorus** (effects.c) 123 -> 85: a run of 64 frames at a time --
  every voice's delays first (c-µdsp `udsp_osc_sines` for the sweep),
  then its reads all at once (`udsp_line_reads`) where every delay
  reaches back before the run (from 1 ms: all but the shortest at low
  rates), else a frame at a time as before; the pushes after.
- **The reverb** 140 -> 114: c-µdsp's FDN reads a load a lane
  (`udsp_vtaps`).
- The three projects 16.8 / 16.6 / 17.3 -> 14.5 / 14.5 / 14.9 % of a
  core at 256 (gcc -O2), 12.8-13.3 % -v3, 13.7-14.4 % clang (16.1-16.6
  before); dubstep's block median 886 -> 769 us. Suites: 38 on gcc,
  SAN=1, TSAN=1, -v3, clang.
- Tried and dropped: the synth's voices' filters side by side in c-µdsp
  lanes -- no faster (most synths here have a voice or two sounding).
  Taken after all between 53 and 54, another way (below).

## Session 52 (2026-10-23): the first leads, the same bits

s7's leads 1-3 (notes/self-improving.md "s7, the leads
taken"), built against `../c-µdsp` (`make UDSP_DIR=../c-µdsp`; its eq
chain, FDN and vsinc in lanes, uncommitted there).

- **dawbench** prints an FNV-1a hash of each render (`--dump F` writes its
  floats): the check that a change kept the bits. Blocks of 256:
  dubstep 264649dcd5bfba34, house 1dbb8c8ac87c4cd5, dnb fb10ba72b01a5053,
  unchanged by everything below on gcc -O2 and -march=x86-64-v3.
- **EQ Eight** (eq8.c): its bands on through `udsp_eq_chain` (one
  wavefront over all their sections), and a whole block at once when
  nothing glides or ramps (the period's updates would change nothing).
  630 -> 220 ms of dubstep's render.
- **Reverb** (effects.c): the same whole-block rule (size and decay
  settled); its low and high cut on the wet as one chain. 236 -> 136 ms
  (most of it c-µdsp's FDN in lanes).
- The warped clips 134 -> 81 ms (c-µdsp's vsinc).
- The three projects: 22.3 / 22.2 / 23.2 -> 16.5 / 16.4 / 17.0 % of a
  core at 256 (gcc -O2), 14.9-15.5 % with -march=x86-64-v3; the block
  median 1.19 -> 0.87 ms. Suites: 1973 on gcc, -v3, clang, SAN=1.
- Found: **automation is sampled at each block's first frame**
  (plan.c `automate`), so a render differs by block size (128 vs 256:
  from frame 234, up to 0.07). With it off, blocks of 100, 128 and 256
  give the same bits: it's the only cause. And effects see all-zero
  input for ~11 % of the render (71 ms of it zero out too).
- The calls on both (notes/daw.md "The engine's speed:
  two calls"):
  - **Automation every control period** (plan.c `automate`): each lane
    read every DAW_FX_STEP of its own timeline (its `shift` back) and at
    a block's start after a jump; a device's value queued at its offset
    (`put_at` now inserts in offset order: lanes come before the
    modulators' ticks), a fader's, pan's or send's move a GAIN_EV that
    `glide` renders its ramp up to. The queues get room for a lane's
    move every period. Renders the same bits at blocks of 100 / 128 /
    256 / 1024 (hashes now 64f24f4c83fd502e / bc78a8942420bffa /
    eed332661c8b2374); plan_test's `test_automation_blocks` (6000 / 100
    / 7). Two cases' expectations moved: a ramp now followed inside a
    block; a late track's lane read on its own grid.
  - **Sleep** (`daw_plan_sleep`, plan.h; the engine's plans at
    DAW_PLAN_SLEEP_DB, -90; renders never): an effect on its chain's
    path whose inputs (its sidechains too) stay under the threshold for
    its tail plus its latency (a second with no `tail`) and whose output
    is under too isn't run, silence out; an input over wakes it, a
    queued parameter or note for a block. Not a band split's (`run`'s
    `may_sleep`). A new device slot, `idle(st, frames)`: the chorus's
    sweep, the reverb's FDN modulation (c-µdsp `udsp_fdn_idle`), EQ
    Eight / Multiband / reverb / disperser's period place -- before
    them the live output strayed from the render by -14.7 dB (the
    reverb), after within -85 dB. `dawbench --sleep DB`: 16.5 -> 15.8 %
    of a core. `test_sleep` (a counting effect, guarded). Suites: 1977
    on gcc, -v3, clang, SAN=1.

## Session 51 (2026-10-23): real-sized projects, a bench, the plan's clock

Before optimizing the engine, baselines on what a real project costs
(notes/self-improving.md "s7" has the numbers and the leads).

- **`tools/genproj.c`** (`make genproj`; `build/bin/genproj DIR
  [dubstep|house|dnb] [--bars N] [--seed S]`): three made-up songs built
  through the model and saved as project folders -- 48 tracks in five
  groups and four returns, 26 automation lanes, racks with macros and
  modulators, sidechains keyed by the kick, OTT, EQ Eight nearly
  everywhere, a drum rack with a return, MIDI effects, warped and
  streamed audio clips. The one shots, loops and a hall's response are
  synthesised into its samples/ (kept in place by the save: below the
  folder already). A fixed seed: the same bytes every run, the same
  render bytes. Every stem checked to make sound.
- **`tools/dawbench.c`** (`make bench [BLOCK=N]`: the three made again in
  build/bench/ and timed): loaded whole, rendered a quantum at a time
  (`daw_render_next` with the quantum: the realtime thread's blocks),
  each block timed, best of `--runs`. 22-23 % of a core at 256; the
  worst block 1.7-1.9 ms of a 5.33 ms deadline.
- **The plan's clock** (`src/engine/profile.[ch]`; `make PROFILE=1`,
  objects in build-prof/): with `-DDAW_PROFILE` daw_plan_process times
  every instance's process() (the MIDI effects' in midi_stage too) and
  its steps (automation, MIDI, modulators, glides) and buffer ops by
  kind (a band split's instance not counted twice), CLOCK_MONOTONIC in
  ns; `daw_plan_profile` / `daw_plan_profile_inst` read them (plan.h;
  zeros in a plain build). dawbench prints them by device type and plan
  step, by track and by instance. 1.7-3 % overhead. The clock is in
  profile.c with its own `_POSIX_C_SOURCE`: in profile.h it compiled
  only by grace of pkg-config's `-D_REENTRANT` on glibc.
- Found (dubstep): EQ Eight 28.9 % of the render (52 instances), the
  reverbs 10.8 %, the synth 8.9 %, Multiband 7.3 %, the audio clips 6.2
  %, the chorus 5.7 %; the plan's own buffer ops ~5 %, automation and
  modulators 0.1 % each, outside the plan 1.4 %.

## Session 50 (2026-10-23): c-µdsp's second speed pass; the convolver's third stage

c-µdsp 80fbdd4 vendored (its bench/README.md "The second pass", picked
by this repo's render under callgrind): the FM operator from a table
without feedback 5x, the compressors and the gate 2-3.3x, the operator
envelope 2.5x, EQ Eight's bands and the crossover 1.6-1.8x, the
disperser 2.5x (6.5x with AVX2), the varispeed sinc 1.6x, the import's
sinc 1.9x. The same bits as before (the utracker goldens, a project's render
byte for byte) but the import's sinc: its sum is sixteen lanes now, the
same on every build, so a file converted again differs from an earlier
conversion by roundings -- deliberate, decided.

- **The convolver in three stages** (`BLOCK[] = {64, 512, 4096}`,
  CONV_MID 512, CONV_BLOCK 4096): the 512 stage covers 512 .. 4096
  only, partitions of 4096 the rest. A stage's multiply-adds a frame go
  with its partitions (the response over the block, times the block
  over the block), so the tail costs ~1/8 of what it did. A 4 s
  response at 48 kHz, blocks of 256 (a scratch harness on the suite's
  helpers): mono / stereo 1.4 -> 0.46 % of a core, true stereo 2.7 ->
  0.71 %, the worst block 370 -> 271 / 811 -> 404 us. Tried: {64, 256,
  2048} (1.0 % true stereo), {64, 512, 8192} (0.66 %, worst 463 us),
  four stages (worst 824-1271 us): this one balances both. The direct
  sum's test reaches the big stage now (7000 taps, worst 2.4e-7).
- Not here yet (s6 of the self-improving study, not moved here): the FM synth's
  feedback operators are a chain of ~70 cycles a sample; rendering an
  operator of several voices (or both sides) at once, with c-µdsp
  taking several `UDSP_FMOP` in one call, is the lever left.
- Seen: `ctui-daw render` spends ~77 % of its instructions in the VST3
  scan cache before rendering (~10 ms of a 45 ms run).

## Session 49 (2026-10-23): d13's leftovers; the loop in the project; cut curves

The open polish from sessions 45-48, asked for as "the remaining polish
items": the live dot and alt+drag (the "later" ones), envelope curves, a
rack LFO's drawn shape, the loop brace as an undo step, a cut curve's
bend. Tried; committed with ctui 7f068ea (the knob's dot)
vendored.

- **The live dot** (ctui's `CTUI_LOOK_CTL_MOD_AT` / `mod_at`, its own
  commit there): a knob a rack's modulators move shows where they have
  it now, a dot across its ring. The plan publishes, once a process,
  each modulated parameter's value and each rack's modulators' value
  and phase as float bits in atomics (`pl->shown`), read from any thread
  by `daw_plan_mod_now` / `daw_plan_rack_mod`; the screen reads them per
  frame (`daw_screen_knob_now`). A rack LFO's view lights the column
  its phase is at. The synth's matrix (per voice) has no dot.
- **alt+drag a knob**: a route's depth, up deeper (a knob's whole
  travel 100 %, shift a tenth), one undo step, the song built again
  each move as the tempo drag's. The route: the one picked last in the
  knob's menu, else the innermost rack's first (`daw_ui_mod_route_on`,
  `daw_ui_depth_drag`).
- **Envelope slopes**: A / D / R slope (-1..1) on the rack envelope,
  FM's curve ((2^kx - 1) / (2^k - 1), k = slope * 6; `daw_mod_bend`),
  ids 97-99 + 16 per modulator (the last of that room). The envelope
  keeps its line's progress (`lin`, the old level arithmetic) and bends
  it per stage, so slope 0 is the same bits as before; a note
  mid-attack goes on from the curve's point at its level (the inverse).
  The fields reordered so the panel's columns read Attack / A slope,
  Decay / D slope / Sustain, Release / R slope (indices are internal:
  projects save ids). The view draws the bends.
- **A rack LFO drawn by points**: a sixth shape, "drawn", playing 32
  points per modulator (rack parameters of the editor's, ids 1000 + 100
  per modulator: `DAW_MOD_POINTS`, saved only when set) through the
  synth's `daw_synth_points_at`. `lfoedit.c` takes a rack's modulator
  as a source beside a matrix's (`SOURCE`), so the synth's LFO editor
  edits it: its view's menu "Draw its shape…", or E on one of its
  knobs. `DAW_SCREEN_PARAMS_OLD` 512 -> 1024 (a rack's 917).
- **The loop brace in the project** (`p->loop`, `p->looping`): saved
  (`"loop": {start, end, on}`), every change an undo step
  (`daw_screen_loop_set`), played again after an undo / redo and at a
  project's open; the time's edits move it inside their command
  (`timeedit.c`'s `shift_loop`; a loop taken out whole is off).
- **A cut curve** (`daw_time_sub_curve`): a segment cut by a range's
  edge (delete, insert, paste, copy) gets each piece's bend fitted --
  exact where the power's self-similar (a bend up's start, a bend
  down's end), else the curve through the piece's middle: on a bent-up
  0.6 rise cut halfway 0.013 off where keeping the curve was 0.13 (one
  power's best: 0.012).
- **Left open**: a modulated MIDI effect's knob a block late (the
  modulators tick after the MIDI effects so an arpeggiator's notes
  start envelopes in the same block; both at once wants the MIDI effects
  run in tick-sized pieces); a tempo point off a bar line restarts its
  bars (the tempo map's rule); no dot on the synth matrix's knobs.
- **Tests**: modulator_test 40 (the screen's copy, a drawn LFO, slopes),
  ui_test (alt+drag's route and depth, envelope knobs, a rack's LFO
  edited by points), timeedit_test 38 (the loop moved / off / undone,
  cut curves), project_test (a drawn LFO's points, slopes, the loop
  round trip). Screens: `rackmod` its LFO drawn in the editor, the
  envelope's slopes; every other case the same as HEAD (`plugins`
  fails the same wait on both sides: its plugin's "3 parameters" never
  shows here -- the environment, not this). `tools/screens.py --ctui
  DIR` builds both sides against a ctui checkout. make test, SAN, TSAN,
  clang, x86-64-v3 clean; ctui's look_test and a sibling project's compat
  check clean.

## Session 48 (2026-10-21): the time's edits; the Mixer's wheel

Session 47's open items, the pick: the automation and the tempo
with a range, Delete / Insert Time, the Mixer's faders and the wheel.

- **The Mixer** (`screen/mixer_view.c`): a fader, a pan or a send takes
  the wheel only once held -- a click on it, or alt+↑ ↓ picking it --
  and only on its own strip; elsewhere the strips scroll. A click off
  it, or Esc, lets go (`mix_held`). Help: the Mixer's lines.
- **The automation with a range** (`src/ui/timeedit.c`): copying takes
  every lane with points of the tracks it's on -- its value at the
  start, the points inside, its value at the end -- groups' and
  returns' too. A paste lays each onto the same lane of the track it
  goes onto (made if there's none: the mixer's always, a device's only
  when the device is that track's), over [at, at + length]: a point
  either side keeps the line outside as it was, a jump where they
  differ (an empty lane's: its knob's value). Cut and Delete leave a
  straight line across the stretch from its value at a to the one at b.
- **The tempo with the ruler's range**: copied, the points inside and
  the tempo at its start (a ramp's value there, ramping on); pasted, the
  tempo there the copy's, the meters staying the ruler's (a point there
  changing the meter kept, the copied tempo on it), the tempo after the
  stretch as before. A point that would change nothing (the same tempo
  and meter, no ramps, its bars where they were) isn't made.
- **Time** (Ableton's): Delete Time (ctrl+shift+Del) takes [a, b) out
  of every track -- clips (take lanes' too) cut there, what starts
  after moving back; the lanes their line before a, then from b on;
  the tempo the same; markers in it to a, after it back; the song
  shorter --; Insert Silence (ctrl+I) puts the selection's length in at
  its start (a clip over it split, the lanes and the tempo held at
  their values there, a ramp's resumed after); Cut Time (ctrl+shift+X),
  Paste Time (ctrl+shift+V: the clipboard with as much time put in at
  the cursor first), Duplicate Time (ctrl+shift+D: after the
  selection). A frozen track anywhere refuses them (its render would be
  left behind). The loop brace and the cursor move with the time; a
  loop deleted whole is off. In both menus of a selection.
- **Kept as is**: a curved segment cut by an edge keeps its curve over
  what's left of it; a ramp into a pasted stretch ends at its tempo; a
  tempo point restarts its bars (tempo.h), so an edge off a bar line
  makes a short bar there -- the tempo lane's rule already.
- **Tests**: `tests/timeedit_test.c` 41 (lanes copied, pasted onto
  their own track and another -- a lane made, a device not its left
  out --, cleared; the tempo pasted, over a meter change, with no point
  needed, a ramp's middle copied; Delete Time over clips, a take, a
  lane, the tempo, a marker, the length; Insert Silence the same, at
  the start, inside a ramp; each undone / redone to the byte). Screens:
  `wheel` the Mixer's fader (unheld: nothing; clicked: a step; a click
  off: nothing), `time` new (silence at bar 1, deleted; bar 1
  duplicated, undone; pasted with its time at bar 4), `range` its menu's
  new items; the rest the same (`convolver`'s load % aside -- timing, at
  HEAD too). make test, SAN, TSAN clean.

## Session 47 (2026-10-20): knobs and the wheel; a time selection

The asks, in no particular order: the wheel caught knobs on its
own (scrolling past a rack turned what it passed, and focused it), no
way to let go of a knob; ctrl+drag in the Arrangement for a range, the
ruler's right click (loop, copy, cut, delete over every track), a
lane's (copy, cut, delete; a clip the selection's size), FL / Ableton's
copy, cut, paste.

- **Knobs**: the wheel turns only the focused knob (a click, the keys);
  over the others the devices scroll on. A click off the knobs (an empty
  part, a panel's) leaves none focused; Esc does too, as it goes back to
  the Arrangement. Help: the knobs' lines.
- **The selection** (`screen/range_view.c`): ctrl+drag on the lanes,
  [a, b) on the grid lines around the press and the pointer (alt: off
  the grid), on the tracks dragged across (folded ones left out); on the
  ruler, every track (a band on the ruler too). A plain click, Esc or an
  undo drops it. Drawn as a band of the accent dimmed over the lanes,
  what's there still showing.
- **Its edits** (ui/arrange.c's `daw_arr_range_copy` / `_paste`):
  copied, each track's stretch is its own clip from a (comp's cut: a
  declick on an audio edge, the notes starting inside); pasted at the
  cursor's grid line, [at, at + length) cleared first (the selection's
  silence too), onto the same tracks (the ruler's) or from the selected
  track down (MIDI onto MIDI, audio onto audio; others left out, said),
  the pasted span selected, the cursor after it. Cut and Delete clear
  it and leave the gap (Ableton's; no ripple). The clip clipboard and
  the range's: the last copied wins.
- **Menus**: the ruler's right click inside it (the selection then
  every track's): Loop the selection, Cut, Copy, Delete, Paste (a range
  copied from the ruler), then its old items; a lane's inside it: Cut,
  Copy, Delete, Paste, Create a MIDI clip here (empty, its size) or, on
  an audio track, Create an audio clip here... (the browser; the file
  put at its start, cut to its end), Loop the selection. Keys while it's
  there: ctrl+C / X / V, Del, ctrl+L (looped / off), ctrl+shift+M (the
  clip), Esc.
- **Tests**: arrange_test 168 (a range copied out of A and B -- the
  piece, its notes --, an empty stretch, pasted along A and over B,
  deleted, undone / redone to the byte; an audio stretch declicked and
  pasted onto the other audio track, the MIDI one left alone). Screens:
  `wheel` (pan unfocused: nothing; clicked: a step; a click off; Esc),
  `range` (two tracks copied and pasted, the ruler's deleted and undone,
  a clip in tri's empty bar); `midifx` and `latency` click their knob
  before wheeling it (same dumps); `automation`, `freeze`, `latency`
  differ only by the knob's highlight gone after Esc. make test, SAN,
  TSAN clean.

## Session 46 (2026-10-20): d13b, envelopes

- **The kind**: `envelope` (kind 3) with attack (0.1 ms-10 s), decay,
  sustain (%), release -- fields appended (ids 108-111 + 16 per
  modulator), and `retrig` (112): an LFO or a random one back to its
  phase at a note on. An envelope is linear segments at the tick's
  rate, 0..1: every note on the rack hears restarts the attack from
  where it is (no jump), the last note off releases from where it is;
  the held count lives in the modulators' state, so a rebuild keeps it.
- **What a rack hears** (plan.c's EAR): an instrument, drum or MIDI
  rack the notes reaching it (its zones on the way, whose node: behind a
  MIDI effect, what that gives); an effect rack its track's at that
  point -- or (`notes_from`, a MIDI sidechain) another track's, picked
  in its menu (Modulators' notes from: its own track, the MIDI tracks),
  saved with the project by the file's track ids (presets don't carry
  it). Heard notes queue on the rack and apply at the first tick at or
  after their offset; only racks with an envelope or a retrigger listen.
- **Order**: the modulators now tick after the MIDI effects ran, so an
  arpeggiator's notes start envelopes in the same block; a MIDI
  effect's own modulated knob takes its change at the next block's
  start (put_at's offset 0 for them).
- **The screen**: the kind menu and "+ Mod" have the envelope; its
  column shows attack, decay, sustain, release, its view the ADSR (log
  times, the sustain a fifth) and "ADSR" or "← Track" under it; LFOs and
  random ones got a Retrig knob; its routes sweep one way (0..1). Help:
  two lines.
- **Tests**: modulator_test 34 (the envelope tick by tick -- idle, a 10
  ms attack, the decay to its sustain, a second note from where it is,
  held, released; an LFO retriggered; through a plan: its track's note,
  an audio track's rack deaf then a MIDI track's as its sidechain,
  notes_from saved and read back, behind daw.pitch; no allocation or
  lock), ui_test (an envelope's four knobs, "Env 1"; Retrig on LFO and
  random). The d13a hash unchanged (26948875d6b7c783, plain, AVX2,
  clang). Screens: `rackmod` adds an envelope and opens the rack's menu;
  `split` differs by the menu's new item. make test, SAN, TSAN, AVX2,
  clang, boundary clean.
- Tried and confirmed: committed, d13 whole.

## Session 45 (2026-10-20): d13b, the modulators on the screen

- Looking for the modulators on the screen after d13a (engine
  only) found nothing to set up: the strip comes first, the note
  envelope after.
- **The strip** (`ui/rackmod.c`, layout.c, `screen/mod_view.c`): the
  racks' types have groups now -- Macros, Mod 1 .. 8 -- so a modulator
  in use is a column of its own: its view (its name, the ✥ handle, its
  shape in braille, its shape's or S&H / glide's name under it), then
  its kind's knobs (an LFO's shape, rate or division, sync, phase,
  unipolar; a random one's rate or division, sync, smooth, unipolar),
  named by the bottom border ("LFO 1"; a rack with no modulator shows no
  group names, as before). After them a "+ Mod" cell while one is free:
  a click, Add an LFO / Add a random one. A modulator's group folds as
  any section does.
- **Routes**: its view dragged onto a knob inside the rack or one of the
  rack's own (a macro, the selector, a split point, another modulator's
  knob) makes a route at +25 % (the synth's gesture: the knobs that take
  it lit, a ghost under the pointer); a click on the view: its kind or
  Remove (its routes with it). A knob's menu: Modulate with (the racks
  around it, innermost first -- their modulators in use, ticked where
  routed; "New LFO in ..." when a rack has none), and each route on it
  (Set depth... typed in %, Invert, Remove). A modulated knob's ring is
  the routes' sweep (the look's; `~` without it). Every edit an undo
  step, the song built again.
- **Tests**: ui_test's rack modulators (the add cell, an LFO's fields
  and group, random and synced ones', who reaches what, routes, sweeps
  bipolar and unipolar, depths typed, a saw's view, removed); the drum
  rack's width +1 slot (the "+ Mod" cell). Screens: a new case
  `rackmod` (+ Mod, an LFO, dragged onto Macro 1, the knob's menu);
  `drumret`, `menus`, `split`, `midirack` differ only by the cell.
  make test, SAN, clang, boundary clean.
- Tried and confirmed: committed. Left for later (as
  decided): a live dot of the modulated value on the knob, alt+drag
  of a route's depth.

## Session 44 (2026-10-20): d13a rack modulators, the engine

- **The calls** (notes/daw.md "d13: the calls"):
  modulators on racks (what a macro reaches), an LFO, a note-triggered
  envelope and random / sample-and-hold, monophonic, up to eight a
  rack in a strip on its panel, a drag making a route with a bipolar
  depth. d13a is the engine with the LFO and random; d13b the note
  envelope (a MIDI sidechain on an effect rack) and the screen.
- **The model** (model.h): a modulator is eight of its rack's
  parameters after the split points (kind -- off, LFO, random --,
  shape, rate, sync, division, phase, smooth, unipolar; ids 100 + 16
  per modulator), so automation, macros, learn, undo and saving take
  them as any other; every rack holds the split points now (hidden on
  all but the effect rack) so the indices are the same in all four
  (DAW_RACK_MOD, DAW_RACK_ALL). DAW_MOD_ROUTE on the rack (modulator,
  target by id and index, depth); control.h's `daw_mod_route` /
  `_route_of` / `_unroute` / `_routes_on` -- a target inside the rack or
  the rack's own parameters (its macros too: a modulator never loops
  back through them), automatable, not REBUILD.
- **The arithmetic** (`engine/modulator.c`): c-µdsp's LFO shapes on a
  32-bit phase, a random value from xorshift each turn (from the last
  step's value over the smooth's part of the turn), a synced one put on
  the grid where the transport starts or jumps (the synth's rule).
- **The plan**: a modulated parameter (MODT) keeps a base -- what its
  knob, lane, macro or learned controller set, intercepted in
  `queue_param` (now `set_at` / `put_at`, with an offset) and
  `rack_move` -- and its routes; a tick every 32 frames on a clock kept
  from plan to plan computes base's travel plus the routes, given at
  the tick's offset in the block when it changed. The racks' params go
  first, outer racks' first: a modulated macro fans out at that offset
  onto what it maps (a mapped parameter that's modulated too takes it
  as its base). A rack's modulator state (DAW_MODS) and the clock are
  borrowed from the plan before by id, as an instance is: a rebuild
  mid-song gives the same bits. The queues grow by a block's ticks for
  what modulation reaches; a kept instance it reached gets every value
  again (a route removed would leave it at its last modulated value).
  `daw_plan_value` is still the base; `daw_plan_modulated` the value
  with modulation (for d13b's rings). ~8 ns a frame for 16 routes onto
  16 devices (0.04 % of a core at 48 kHz), ~12 for 32.
- **Saved**: a rack's `"modulation"` list (modulator, the target's path
  and parameter id, depth); modulators' fields only where they differ
  from their defaults (64 more lines of defaults in every rack
  otherwise).
- **Fixed on the way**: `daw_project_prune` dropped a macro mapped onto
  its own rack's selector or split point whenever any device was
  removed (it only looked inside the rack); the writer walked a
  mapping's path through `chains[]` only, past them for a device in a
  drum rack's return (its path's indices are chains then returns).
- **Tests**: modulator_test 27 (a saw and a square tick by tick, phase,
  unipolar, off; random held, seeded, gliding; synced from half a beat
  in, running on, a jump onto the beat; through a plan a square LFO on
  the tick's frame, the same bits in blocks of 1, 37, 100, 333 and 1024
  -- 26948875d6b7c783 in the plain, AVX2 and clang builds --, no
  allocation or lock, depth -1 clamped; the base moved under it; a
  macro modulated, a modulator's rate modulated; rebuilt half way the
  same bits; a route removed: back to the knob's; refusals, saved and
  read back -- a drum rack's return too --, undone, pruned with the
  rack's own kept). split_test's "past the split points" index moved to
  DAW_RACK_ALL. make test, SAN, TSAN, AVX2, clang, boundary clean;
  screens the same as HEAD (`plugins`' wait fails on both sides, as in
  session 41).
- `make format` with clang-format 23 (installed 2026-10-18) reflows
  struct initializers across the tree (20 files I hadn't touched):
  those reverted, the new code kept in the tree's layout.
- Tried (nothing on the screen yet: everything as before):
  committed.

## Session 43 (2026-10-20): d12b no latency; stretch and pitch

- **The calls**: the zero-latency head (d12b, as planned);
  a stretch like Kilohearts' Convolver's -- theirs resamples, length and
  pitch together, which d12a's `size` already was -- so `size` became
  `stretch` with a wider range, and a separate `pitch` that keeps the
  length.
- **c-µdsp** (89d148c, vendored): conv.c's `udsp_conv_head` /
  `udsp_conv_direct` (a response's first taps direct, the vector lanes
  across outputs: each output's taps summed in one order on every
  build); `stretch.c`, a phase vocoder's offline time stretch (Hann
  frames ~21 ms -- 1024 at 44.1 / 48 kHz --, a quarter's hop, identity
  phase locking; atan2 / sin / cos as its own series, no libm, so the
  same bits on every libc). Tests: conv_test's direct head in odd
  pieces against the sum; stretch_test (a sine x0.5 .. x3.7 keeps 440
  Hz and its level, a decaying noise x2 its envelope twice as long
  within 0.9 dB, strides). bench's `conv_head64`.
- **No latency**: the head's 64 taps direct, a stage of 64-frame
  partitions over [64, 512), one of 512 from 512 on -- each stage's
  partitions start at its own block, so its latency is the frames ahead
  of them. All three run on frame counts, so the same bits however the
  host cuts its blocks; the dry is no longer delayed (dry only: the
  input's bits). `latency()` gone (0). A 4 s response: 293 ns a frame
  stereo vs d12a's 268 (+10 %), true stereo 543 vs 517 (plain -O2).
- **Stretch and pitch**: `size` (id 2) renamed `stretch`, 25-400 %;
  `pitch` (id 13) -24..+24 st, REBUILD. A pitch: the span stretched by
  its ratio (the phase vocoder, per channel, a buffer malloc'd for the
  while -- prepare is the UI side's), then the one varispeed pass reads
  it that much faster; the length comes from the span and stretch
  alone, so a pitch never moves it. ~125 ms of prepare for a 4 s stereo
  response. Past the vsinc's widest kernel (speed 4: a 96 kHz file at
  25 % stretch, or +24 st with stretch down) it aliases a little.
- **DAW_SETUP.params** (device.h): the parameters an instance is made
  with, so a size() can depend on its REBUILD ones (NULL: the largest).
  The convolver sizes for its span and stretch, not the widest range: a
  1 s true-stereo response at 100 % is 3.3 MB, 12.6 MB at 400 %.
- **Tests**: convolver_test 39 (the impulse at once, dry the same bits;
  a dense 3000-tap response against the direct sum across the stages'
  seams, 2.8e-7; a 1 kHz burst: +12 st 2 kHz, -7 a fifth down, stretch
  200 % 500 Hz twice as long, 200 % and +12 1 kHz twice as long; stretch
  400 / 25 %; sized by stretch and span; pitch saved and read back; the
  block-size hash with a pitch in it 1391ba839ef97b2b in the plain,
  AVX2, clang and UDSP_SCALAR builds). The whole suite 1734, SAN 1825,
  TSAN's convolver clean. Screens: `convolver` differs as meant (no
  "10.7 ms", stretch and pitch on the panel), `devices` the same.
- Tried and confirmed: committed.

## Session 42 (2026-10-20): d12a the Convolver

- **The calls** (notes/daw.md "d12: the calls"): uniform
  partitions first, their latency reported, the zero-latency head next
  (d12b); mono, stereo and true-stereo responses; the factory ones
  generated, written as files where the user adds theirs (Serum 2's
  way: `~/Documents/ctui-daw/Impulses/{Factory,User}`); a Convolver
  now, Hybrid Reverb later.
- **c-µdsp** (050c1ef, vendored):
  fft.c's `udsp_fft_real_inverse` (the real FFT's untangling undone, the
  complex transform with re and im swapped; unnormalized), `conv.c`
  (uniformly partitioned convolution, overlap-save: a response's
  partitions' spectra, an input's line of spectra, a multiply-add per
  input into an output's accumulator, its inverse a block); conv_test
  (against the direct sum, a delay, two inputs into one), ulp's
  `fft_real_inverse` (5.33 ULPs, tolerance 8) and `conv` (the same bits
  in every non-FMA build), bench's `conv512` / `conv256` (a 4 s
  response: ~84 ns a frame per input-output pair at AVX2, twice that at
  256).
- **The ABI** (device.h): DAW_SETUP.data (what init() will get: size()
  depends on the response's length), DAW_PARAM_REBUILD (a value the
  type's work is shaped by: a new value, a new instance, never through
  process(), never automated), a type's `prepare` (the UI side's, after
  init and the parameters, before it plays). plan.c: prev_inst keeps
  no instance whose REBUILD parameter changed; prepare runs after the
  set_params.
- **daw.convolver** (`src/engine/convolver.c`): the response made in
  prepare -- start / end cut, reversed, size and the file's rate in one
  varispeed sinc pass, attack and decay (an exponential, 100 % none),
  normalised (noise as loud out as in; the louder output of true
  stereo's two) -- then c-µdsp's convolution, CONV_BLOCK (512) frames of
  latency, the dry delayed with it; true stereo's LL, LR, RL, RR. Live:
  predelay (a gliding line ahead), width, low / high cut (off at their
  ends), gain, dry / wet. State: size() bytes over the response's
  longest (200 % size), capped at 30 s.
- **Files**: `daw_audio_load_all` (every channel: the reader kept the
  first two, a sampler's), `daw_sample_load_ir` (whole, all channels,
  a DAW_SAMPLE flagged so); devjson's `"sample"` for the convolver
  (presets carry it), the project's `sample_out` hook collecting it
  into `samples/`; one that won't read: a line in warn, an empty
  sample keeping its path (saved again as it was).
- **Impulses** (`src/engine/irgen.c`, `src/import/impulses.c`): 17
  factory responses generated -- rooms, halls (one true stereo), a
  cathedral (early reflections, then noise decaying per band through
  c-µdsp's crossover, tilted down, warmed), plates, a spring (an echo
  train through 96 allpasses twice), cabinets (an impulse through a
  speaker's bells and cuts), gated, a flutter tunnel -- FLAC 24 bits
  48 kHz, 4.8 MB, written at the screen's start where missing (~0.7 s
  the first time), never overwritten; `ctui-daw impulses`; the
  browser's Impulses place.
- **The screen**: a REBUILD knob builds the song again when its drag
  ends (`s->rebuild`), at once by the keys; a file loaded from the
  browser goes onto a focused Convolver (an undo step), or -- one under
  Impulses -- makes a Convolver after the focused device
  (`load_impulse`); its picture (a new DAW_PICTURE_SAMPLE: name, the
  response's level as kept over 60 dB, length and layout;
  `src/ui/irview.c`, `src/ui/screen/conv_view.c`) opens the browser at
  the Impulses, the response picked.
- **Tests**: convolver_test (30: an impulse a block late, dry the same
  bits; stereo, true stereo; the same bits at 1024 / 333 / 64 / 1 and
  in the plain, AVX2, clang and scalar builds -- 22c708757734a41e;
  size, a 24 kHz file, start, reverse, predelay, end; decay, attack;
  normalised; none; in a plan, latency and kept / new instances; the
  factory set written once, true stereo read with four channels, saved
  and read back, missing kept; the picture). Screens: `convolver` new;
  devices, starter, bands, midirack, menus differ by the picker's and
  the + menu's lists, browser by the Impulses place; plugins fails on
  both sides (as at 837ce57). SAN, TSAN, v3, clang clean.
- **Left**: d12b, the zero-latency head; a response's knob cuts what
  rang (a new instance; a crossfade from the old one later); true
  stereo from two stereo files; Hybrid Reverb (the convolution beside
  the FDN) later.
- Tried and confirmed (a local set of IRs beside the factory
  ones: Kilohearts' and Serum 2's, 416 FLACs in User/): committed.

## Session 41 (2026-10-20): d11b the MIDI Effect Rack

- **The rack** (`daw.midi_rack`, devices.c; `daw_type_midi` names it
  and the MIDI effects as what goes ahead of an instrument): the rack's
  parameters (selector, macros) as the others'; ctrl+G on a MIDI effect
  makes one.
- **The plan**: build_chain returns the zone at its end. A MIDI rack's
  chains build after their zones; each chain's end is a *link* (TARGET's
  shape, a list of its own beside the nodes) into a merge -- a
  pass-through node (midifx.c's hidden `daw.notes`, id the rack's with
  bit 30, kept plan to plan) appended after the chains' nodes, so the
  stage runs it once they're done; what follows the rack hears the
  merge. An empty chain's link is its zone: it passes what it takes. A
  link carries its chain's CHAIN_HEARD: a chain muted, another soloed or
  off the selector lets no note on out (live, as the audio racks'
  gains), its offs still.
- **The screen**: the picker's MIDI effects end with the rack; a MIDI
  effect after a focused MIDI rack, the rack's chains MIDI effects only
  (an audio device picked there goes to the track's end). With a rack
  focused and its shown chain empty, `a` adds into that chain -- any
  rack: until now an added chain couldn't be filled on the screen.
- **Tests**: midifx_test's rack (both chains merged, a chain muted
  live with a note held, a zone, the selector, grouped from an
  Arpeggiator, saved and read back); ui_test's MIDI rack placement.
  Screens: `midirack` new (the rack, a chain from its menu, an
  Arpeggiator into it).
- Tried and confirmed: committed. d11 whole.

## Session 40 (2026-10-20): d11a MIDI effects

- **The calls** (notes/daw.md "d11: the calls"): all seven of
  Ableton's MIDI effects; chains first (a MIDI Effect Rack a later step
  on the rack code); Live 12's clip generators later.
- **The ABI** (device.h): DAW_ROLE_MIDI -- notes in, notes out, io NULL,
  no buses; DAW_PROCESS.notes_out (a DAW_NOTES: `daw_notes_put` keeps
  them by offset); DAW_TRANSPORT gains the tempo map (what a step is
  placed on) and the song's key (the plan's, from the project). The
  positional initializers in the tests and main.c take the new fields.
- **The plan**: a MIDI effect is a node (TARGET's shape) instead of an
  op: what reaches it through the zones before it, `from` whose notes
  (0 the track's, k + 1 node k's). A stage before the ops runs the nodes
  in order, their notes delivered at their offsets to what hears them
  (MIDI effects, then instruments); after a node a chain's zones start
  again, a drum pad's choke kept. `queue_note` takes an offset and keeps
  the queue sorted. A node gone from one plan to the next (removed,
  bypassed) chokes the instruments on its track at daw_plan_start --
  the notes it held would never end.
- **The devices** (`arp.c`, `midifx.c`): the Arpeggiator -- the steps on
  the tempo map's ticks while playing and synced (the frame a clip's note
  on that tick has: block sizes and the engine vs the render agree),
  else its own clock from the pattern's first step (re-anchored on a new
  rate or when the song stops); the first step with the first key; 18
  styles; hold (a new chord replaces the held one), offset, repeats,
  retrigger (note, beat every 1/16 .. 8/1), transposed passes (Shift or
  Scale), a velocity decay to a target. Chord (strum on a queue of later
  notes, cancelled if the key's up first), Note Length (Note On / Note
  Off with a decay), Pitch / Random / Scale (an input's on becomes a
  pitch, its off goes there; Block drops both), Velocity (curve, ranges,
  Clip / Gate / Fixed, release velocities). An output pitch two inputs
  reach sounds until the last lets go; an off never seen goes on.
- **The screen**: the picker on a MIDI track lists instruments (none
  yet), the MIDI effects, the audio effects (Ableton's browser order);
  a MIDI effect goes after a focused one, else ahead of the instrument of
  the focused device's chain if it plays notes, else of the track's
  (`daw_screen_midi_place`; `daw_ui_takes_notes`, `daw_ui_midi_end`);
  an instrument goes after the MIDI effects at the head. A preset of one
  loads the same way. The picker scrolls (▲ ▼ on its border) -- 27
  entries no longer fit a 30-row screen. The song's key changed builds
  the plan again.
- **Tests**: midifx_test (51: every device alone over blocks; the plan's
  Arpeggiator rendered at 1024 / 300 frames and played by the engine at
  333, the same events, the stage under rt_guard; a rack chain's zone
  before its Pitch; the Arpeggiator removed mid-note, its instrument
  choked; saved and read back); ui_test's placement. Screens: `midifx`
  new; `devices` and `latency` step past the MIDI effects to the same
  effects as before; `devices`, `bands`, `starter` differ by the
  picker's list only.
- **Left**: the Arpeggiator's groove (swing) and Live 12's MPE-ish
  bits; Note Length's key scale; Scale's 12-key map grid (a scale and a
  snap direction instead); the rate and free knobs both shown whatever
  sync says; MIDI Effect Racks; the clip generators.
- Tried and confirmed: committed.

## Session 39 (2026-10-20): d10d an effect rack's split

- **The calls** (notes/daw.md "d10d: the calls"): the split on
  our racks, not a device; bands up to five, mid / side, left / right;
  modulators later.
- **The model**: a device's `split` (model.h's DAW_RACK_SPLIT_MODE; an
  undo step, saved as `"split": "bands" | "mid_side" | "left_right"`,
  absent whole); `daw_rack_parts` (the chains it feeds: all whole, five
  bands at most, two mid / side and left / right; an effect rack's only).
  The Audio Effect Rack's parameters gain four split points after the
  macros (DAW_RACK_SPLIT(k), ids 10-13, 120 Hz / 2.5k / 6k / 12k,
  automatable); a rack's own macros may move them (`daw_rack_own`).
- **The plan**: OP_SPLIT -- a band from `daw.bands` (`bands.c`: c-µdsp's
  crossover into buffers of its own, the split points gliding, held
  ascending; an instance per rack, id the rack's with the top bit, kept
  from plan to plan), run at the first band and copied out at each; mid
  / side and left / right per frame, each part in both channels. On the
  way out an OP_SCALE: the side's right turned over, left / right's own
  channel alone. The chains past the parts get silence. A split point
  moved live forwards from the rack to its bands (rack_move). OP_DEVICE's
  run factored out (`run`).
- **The screen**: a rack's menu gains Add a chain / Delete the shown
  chain (none for a drum rack: its pads) and, an effect rack's, Split
  (Whole, Bands, Mid / Side, Left / Right; checked), which adds chains up
  to its parts (three bands, two), named Band n / Mid, Side / Left,
  Right; the split knobs shown only between bands; the chains past the
  parts dim, the split named at the list's foot (◧). `daw_edit_chain_remove`.
- **Tests**: split_test (mid / side back within 3e-8, a part muted the
  other alone; left / right the same bits, a saturator on the left
  leaving the right; the parts; three and five bands flat, the middle
  muted -32 dB at 1k, split 2 moved; a split point moved live under
  rt_guard; the bands kept on a rebuild; saved and read); edit_test's
  split and a chain removed; ui_test's split knobs. Screens: `split` new,
  the rest the same. SAN, TSAN, clang clean. Tried and
  confirmed: committed.
- **Left**: the split points as knobs only -- no spectrum to drag them
  on yet; the chain names stay as made when the split changes.

## Session 38 (2026-10-20): d10b the Disperser, d10c Multiband Dynamics

- **c-µdsp** (aa11832, vendored): `xover.c` (a Linkwitz-Riley
  crossover, up to five bands at 24 dB an octave, summing flat in
  level), `disperse.c` (up to 128 SVF allpasses in series, the amount
  fractional, the spread a van der Corput fan) and dyn.c's `UDSP_UDCOMP`
  (down above one threshold, up below another, the boost capped, none
  under a floor); their tests, ulp and bench kernels.
- **daw.disperser** (effects.c): amount (0 .. 128 stages, glides),
  frequency, pinch, spread (octaves), dry / wet; Kilohearts' Disperser.
- **daw.multiband** (`src/engine/multiband.c`): Ableton's Multiband
  Dynamics -- three bands at two glided splits, each its in gain, above
  / below thresholds and ratios, attack, release, out gain; the amount
  scales every ratio's effect, the time every attack and release, peak
  or RMS, an output. Sections Global, Low, Mid, High. OTT a factory
  preset (`presets/daw.multiband/OTT.json`).
- **Tests**: fx_test (the disperser's level kept and a click smeared
  late, its tail; multiband flat at its defaults, the middle band's
  curve, amount 0 untouched, both in a row the same bits at blocks of
  1024 / 333 / 7, nothing allocated on the realtime side); preset_test's
  OTT (every parameter known and in range; quiet noise lifted, loud
  noise held). Screens: a new case `bands` (both added from the picker,
  their panels). Tried and confirmed: committed.

## Session 37 (2026-10-19): d10a folding

- **The calls** (notes/daw.md "d10+: the wishlist"): Ableton's
  fold, not an undo step (saved, as a group's fold is), the mouse only
  (no key), FM's unused sections folded when it's made.
- **The model**: a device's `folded` and `folded_groups` (a bit a type's
  group); a type's `folded(params)` slot (device.h, appended) says what
  a new instance starts folded -- `daw_device_fold_default`, from
  `daw_chain_add`. FM's: an operator at its least level and its
  envelope, the filter while off, F env (off, and no matrix row takes
  it), P env (no amount, no row), the LFO (no row).
- **Saved** (devjson, projects and presets alike): `"folded": true`,
  `"folded_groups"` by the groups' names -- written empty too for a type
  with a start; absent, the type's start from the parameters read (old
  projects' FM panels come up folded once).
- **The layout** (`ui/layout.c`): a folded device a DAW_UI_FOLD_W (3)
  column as tall as the knobs (a rack's list and chain not laid out); a
  folded group the same inside its panel, no knobs, no view; the groups
  laid out from a running column now (a width each, not a slot count).
  Hits: DAW_UI_HIT_TITLE (the top edge past the switch, a folded one
  whole) and DAW_UI_HIT_GROUP (a name in the bottom edge, a folded
  column).
- **The screen**: ▸ and the name upright down a folded column; a double
  click on a title or a section's name folds it (a plugin's top edge no
  longer opens its parameters, its body still does); the device menu's
  Fold (checked) and Fold sections (a submenu, checked: folded); two
  lines in `?`.
- **Tests**: ui_test's folding (FM's start, a group's column and
  width, the hits, two folded devices and a rack's chain); preset_test's
  folds (read back by name, written empty, absent: the start, B raised:
  open). Screens: `fm` differs by the folded strip and three new steps
  (B unfolded, the device folded and back); the rest same. SAN, TSAN.
  Tried and confirmed: committed.
- **Left**: a frozen track's area takes no clicks, folding too; the
  upright names have no separators (ten of FM's in a dense strip).

## Session 36 (2026-10-19): d9f flatten and bounce (d9 whole)

- **The pieces** (`ui/arrange.c`'s `daw_arr_render_parts`): the clips the
  track played (a group's tracks' for a group) sorted and joined into
  runs where they overlap or touch; a piece a run, starting on its first
  clip's tick with the file's frame there as its offset (so its frames
  are the file's to the frame), ending past the run as long as the
  waveform's peaks (level 0: 64 frames) stay above -100 dBFS -- rounded
  up to a tick, never past the next run's start; no fades (back to back
  where they meet). Nothing played: what's loud from the start.
- **Flatten** (`daw_arr_flatten`, one undo step): a frozen track's take
  lanes, clips and devices taken out, its kind audio, thawed, the pieces
  its clips (`daw_arr_place_parts`; a tail piece past the song's end
  grows the song, as any clip does); its mixer, sends and lanes kept.
- **Bounce** (`daw_arr_bounce`): the renderer's file for any track or
  group (io/freeze.c: a group's raw stem is its tracks through their
  faders and its devices; its auto tail its devices' plus its longest
  track's) on a new audio track under it -- after a group's tracks, in
  its group -- "NAME bounce", the source's volume and pan copied (the
  file's from before them; no sends), the original as it was. The
  screen's render box does both (" BOUNCE ", Esc cancels); the files in
  samples/bounced.
- **The menus**: a frozen track's "Flatten track", "Bounce to new
  track" on a MIDI, audio or group track's.
- **Tests**: freeze_test -- flattened, the song the same bits (its tail
  a clip now), undone back to frozen with its devices, the same bits; a
  track bounced (under it, its volume and pan, the original muted: the
  same bits), a group bounced (after its tracks, a piece per run, the
  group muted: the same bits); two runs a piece each, the first a little
  into the gap. Screens: a `bounce` case (frozen, flattened, undone,
  bounced); `latency` and `freeze` differ by the menu's items. SAN,
  TSAN, AVX2, clang. Tried and confirmed: committed. d9
  whole.

## Session 35 (2026-10-19): d9d's look, d9e freeze / unfreeze

d9d's look talked through first (notes/daw.md
"d9d: the look": Ableton's way throughout -- the track header's menu,
the tint and lock with ❄, a cancellable progress box, bounce under the
original, the tail shown and settable). d9e:

- **The render** (`io/freeze.c`): the song rendered as an export is
  (sidechains, latencies, plugins offline), the track's stem taken raw
  (`daw_plan_stems_raw`: before its fader and pan, heard or not, still
  delayed to the master's latency) into a 32-bit float WAV at the
  project's rate, in steps. Its tail: the project's `freeze_tail_ms`
  fixed, or auto -- until it's quiet (-100 dBFS for 100 ms past the
  song's end, the file's frames ending where the quiet began) or as long
  as its devices' summed `tail()` says (a rack's chains summed too:
  never short), whichever's first; a device ringing on for good
  (DAW_TAIL_FOREVER) leaves it to the quiet, a minute at most.
- **Frozen** (`DAW_TRACK.frozen`, `frozen_frames`; a MIDI or audio
  track's): the plan builds it as an audio source -- one region of its
  file from frame 0 at its own speed -- and leaves its chain out (no
  instances, no latency, no device lanes; its notes reach nothing); its
  mixer, sends, mute and solo as before, its input off. Saved as
  `"frozen": {"sample", "frames"}` (the file collected into samples/;
  a missing one thaws it, a line in the warnings); `"freeze_tail_ms"`.
- **The screen** (`ui/screen/freeze_view.c`): Freeze track / Unfreeze
  track and Freeze tail (Auto, 1 .. 16 s) in a MIDI or audio track's
  header menu (the Mixer's strips' too; no keys, as Ableton has none).
  The render in a box (its bar, the tail as it comes, Esc cancels:
  nothing changed, the file removed), 25 ms a frame; done, the file
  loaded as the project's sample and the track frozen -- an undo step,
  its arm off -- the file in the project's samples/frozen (or
  $XDG_DATA_HOME/ctui-daw/frozen until a save). Unfreeze an undo step
  too (the file kept for it). The look: its clips icy (#a8d8f0, cyan
  without the look), ❄ before its name on the header and the Mixer's
  strip, its device panels drawn off (greyed, ○). The lock
  (`daw_screen_frozen`, "X is frozen: unfreeze it first (its menu)"):
  the Arrangement's clip edits (move, trim, split, duplicate, new, cut,
  paste, delete, comps, take deletions), the devices pane's keys and
  mouse but its own mixer's (and moving, playing, the help), the roll's
  edits (its notes still shown), the picker, the browser's loads while
  it's selected, arming, its device lanes (its mixer's lanes live).
- **Tests**: freeze_test -- a lead through a delay and a late device
  with a send to a return, frozen: the song the same bits, its three
  instances and its latency out of the plan; muted, its file still what
  its devices gave, the song the same; auto tails (a voice cut where
  it's quiet, HUM never quiet held to its figure, ringing on for good a
  minute), a fixed 250 ms; cancelled after a step, its file gone; a bad
  track refused; saved and loaded (the file in the project's samples/,
  the tail setting). Screens: a `freeze` case (the menu, the frozen
  track's ❄ and icy clip, a knob refused, the Mixer's ❄, the menu's
  Unfreeze and tail list, unfrozen); `latency` differs by the menu's two
  new items, the rest the same. SAN, TSAN, AVX2, clang (and a clang
  warning in session 34's plan_test fixed). Tried and confirmed:
  committed.

## Session 34 (2026-10-19): d9c, latency changing live and shown

- **Seen** (`engine/plan.c`): after each device's process its type's
  `latency()` is asked again; a figure other than the one the plan was
  built on is kept (the instance's `now`) and the plan says so
  (`daw_plan_latency_moved`). The screen's tick builds the song again
  then; a kept instance's latency is its `now`, so the next plan aligns
  to what it says now (a pending parameter still to land: another
  rebuild after it). Nothing allocated: a call and two relaxed atomics.
- **Delays resized** (`delay_make`, `daw_plan_start`): a delay by the
  same key at another length takes prev's frames -- what went in last,
  as many as both hold -- copied in when the new plan starts (realtime;
  prev's ring still alive: it's freed only once handed back). Grown,
  the rest is silence; shrunk, seamless.
- **The bridge** (`vst3/hosting.c`): restartComponent's kLatencyChanged
  sets a flag; the helper's main loop restarts the processing as VST3
  asks (setProcessing off, setActive off / on, getLatencySamples and
  getTailSamples, setProcessing on) under a lock the process thread
  takes around each block (priority inheriting: a block coming meanwhile
  is late, its events kept -- the bridge's deadline as for any late
  block), then publishes the figures (the shm's latency and tail atomic
  now; DAW_BRIDGE_VERSION 2). The engine side sees them as any device's.
- **Reduced latency when monitoring** (call 3, Ableton's
  option, off by default; `"reduced_latency_monitoring"` in
  project.json, not an undo step): in plans the engine builds
  (`daw_plan_build_live`; renders align every track) a monitored track
  -- an audio track on In or on Auto armed, a MIDI track armed -- isn't
  delayed where it meets the rest, nor the rest for it: a sum of only
  such tracks is "early" until a track that's aligned joins it. Its
  stem is still delayed to the song's latency. Takes land as before
  (the song's latency is what the performer hears it by).
- **Shown**: a device's latency (its `now`) on its panel's top edge
  beside the name, or on the bottom edge when the name leaves no room
  and the panel has no groups (the Limiter's); a plugin's as before.
  The Mixer: a row under the buttons while any track has latency (a
  track's own path's -- `daw_plan_track_latency`, before it's aligned --
  the master's the song's), the total on its header with "· monitored
  tracks early" while the option's on. The option in a track header's
  menu (the Mixer's strips' too): "Reduced latency when monitoring".
- **Tests**: tests/late_device.h's LATER (LATE_N late while its
  parameter's on, its ring written all along); plan_test: switched live
  -- seen, the device's figure, the plan built again aligned once the
  new delay is full; a delay grown from LATE_N to 2 LATE_N aligned
  LATE_N after the swap (the carried frames), shrunk back aligned from
  the swap's frame; the option: an armed track not delayed to a late
  one (offline it is), an armed late track not delaying the rest, a
  MIDI track on In unarmed aligned, an audio track on In in a group, on
  Auto unarmed aligned. engine_test: daw_engine_param's switch seen,
  the song built again LATE_N late, settled. bridge_test: the suites'
  sine's hidden Late asks a restart from its process(), the helper
  restarts it, 64 frames said, a note heard after, 0 again
  (tests/vst3/plugin.c: the sine keeps its handler, its latency taken up
  at setActive). project_test: the option round trip. ui_test: the
  Mixer's latency row. Screens: a `latency` case (a limiter on the
  fixture's sine, its lookahead wheeled 3 -> 6 ms, the Mixer, the
  option turned on); the others the same. SAN, TSAN, AVX2, clang.
  Tried and confirmed: committed.

## Session 33 (2026-10-19): d9's calls, d9a the live mixer

d9's calls (notes/daw.md "d9: the calls"): delay
compensation over the whole graph, mute and solo as gains, Ableton's
"Reduced Latency When Monitoring" off by default, freeze and bounce at
d9's end (the look for them talked through first). d9a first:
with nothing left out of the plan, the paths d9b aligns stop changing
with every click on M.

- **The plan** (`engine/plan.c`): every track, chain, return and send
  is built whether it's heard or not. A live gain (`GAIN`) is keyed by
  a track or by a rack and its chain's daw_rack_inner index; a fader
  and a send taken before it follow `on`, which mute, solo and the
  selector set, gliding there in GLIDE_MS (20 ms). What's heard is the
  plan's own copy (`HEARD` by track, `CHAIN_HEARD` by chain), worked
  out on the realtime side by Ableton's rules over the tree in two
  passes (children after their group: one up for "something below is
  soloed", one down for "a group above is") -- no recursion; the
  builder runs the same code. A rack's chains at gain 0 (muted, a
  sibling soloed, outside the selector) still process; the selector
  moved (a knob, a macro, a learned controller, a lane) fades chains in
  and out through `rack_move`. An OP_MIX / OP_STEM whose gains are
  settled at 0 is skipped: a send off, a track muted cost nothing past
  their own devices, and the renders keep their bits (every golden and
  plan_test the same).
- **The engine**: `daw_engine_track` (mute, solo), `daw_engine_chain`
  (a chain's volume, pan, mute, solo), `daw_engine_chain_send`;
  `daw_engine_send` from off too. `daw_project_chain_rack` finds a
  chain's rack from its mixer.
- **The screen**: M / S on tracks (keys, headers, menus, the Mixer) and
  on chains go live (`daw_screen_mute`, `daw_screen_mixer_live`); a
  chain's fader, pan and sends, a send turned on, the selector (and
  `daw_ui_learned`'s) no longer build a song. Only a full command ring
  falls back to one.
- **Tests**: plan_test's live ones (a track muted, soloed in a group,
  unmuted; the selector moved; a chain muted, soloed, its fader; sends
  on from off, a track's and a chain's), each changed at frame 1500
  and, after the glide, the very bits of a song built with the change,
  not before it; engine_test's: a mute glides out (no step), the
  delay's tail rings on under it and comes back, a solo elsewhere, no
  new song all along; a muted plan keeps its instances. ui_test: the
  selector live. Tried and confirmed: committed.

d9b, delay compensation, call 1 (the whole graph):

- **The pass** (`engine/plan.c`, `compensate`): after the build, the
  ops walked once as a process runs them, each buffer's latency
  followed -- a device adds its own (read when it's made; a kept
  instance keeps its figure) to its main input's; where two meet (a
  sum, a device's sidechain beside its main input) the earlier is
  delayed in place to the later (`OP_DELAY`); a silent device input
  takes its key's latency. The master's is the plan's
  (`daw_plan_latency`); each stem gets a delay of its own up to it,
  run every block so an export's stems line up from the first frame.
- **Kept across edits**: ops that can need a delay carry a key (a
  device's id; a track's way out, send k; a rack's chain i, its send
  k; a stem), and a delay is found again by its key, role and length in
  the plan before, its ring handed over as an instance is -- a rebuild
  doesn't empty it (the engine test fails without it).
- **Around it**: the render goes the latency ahead and drops the first
  frames (output frame 0 is the song's); the engine publishes the heard
  playhead (pos - latency, not before where it started or jumped) and
  the latency, sounds the click its beat plus the latency, and a take's
  lanes and MIDI are placed the latency later. Automation lanes are
  read as late as their target's input (a fader's: its track's way
  out), so a move lands where it's drawn.
- **Tests**: plan_test with tests/late_device.h's LATE (a pure 100-frame
  delay saying so) -- two tracks, a late group, a late track in a late
  group, a late return, sidechains both ways, a rack's late chain -- all
  the voice alone, bit for bit; the stems; a lane on a late track the
  same output as without the delay (a test that fails without the
  shift); the limiter's lookahead (144 frames) compensated. engine_test:
  played live with the song built again every third cycle, the
  render's bits LATE_N frames later; the playhead heard; the first
  click at LATE_N; nothing allocated. SAN, TSAN, AVX2, clang; screens
  the same. Tried and confirmed: committed.

## Session 32 (2026-10-19): tempo automation

The calls (notes/daw.md "Tempo automation"): ramps as
fine exact steps, a global lane under the ruler, drawn only (no
recording yet).

- **Ramps** (`engine/tempo.c`): a point (`DAW_TEMPO_SEG.ramp`) goes
  linearly in BPM over the ticks to the next point's tempo. The map
  fills it with steps (`step` set, not points): every DAW_TEMPO_STEP
  ticks (a 128th; longer past 4096 a ramp), the first half a step in,
  each the line's tempo at its middle, the rate exact in integers
  (`between`: q * an * bn / ((q - p) * ad * bn + p * bd * an), cut to
  64 bits). Through a ramp the frames carry their fraction (32 bits),
  so the steps' floors don't add up: 120 -> 60 over 4 bars is 532336
  frames, the curve's 16 ln 2 s 532337.03 (each step's floor alone lost
  260; its start's tempo instead of its middle's 0.12 %). Maps without
  ramps keep their bits. The map remakes the steps after each change;
  what walks the points skips them (`daw_tempo_map_point`, `_next`):
  bars, beats and the snap start at points only, the transport's
  bar_beat too; a point set again keeps its ramp
  (`daw_tempo_map_set_ramp`).
- **Clips**: a warped clip's regions were allocated `m->n * WSEG_MAX`
  each -- with a ramp's thousands of steps megabytes a clip; now the
  segments under it plus its stretches, the loop only over those.
- **Files**: a point's `"ramp": true` in project.json (the steps never
  written), the lane shown as `"tempo_lane"`; `.dawproject`'s linear
  RealPoints ramps (no "stepped" report now), a meter change inside one
  a point of it at the line's tempo there, ramping on.
- **The lane** (`ui/tempolane.c`, `screen/tempo_view.c`): alt+T, the
  ruler's and the tempo's menus; three rows under the ruler, the line
  in braille over the points' range (a tenth more each way, 20 BPM at
  least), ◆ points, its header the tempo at the playhead / cursor and
  the range's ends. A click makes a point at the pointer's height (the
  grid's, alt off) and drags it (whole BPMs, shift hundredths; the
  range held still meanwhile; never past a neighbour, the first stays
  at 0); a double click on the same point takes it out; a right click:
  ramp or step to the next point, a tempo / meter there, the lane
  hidden. A point made inside a ramp ramps on (the lane, the ruler's
  changes, the prompt). The transport's edits act on the playhead's
  point, its BPM shows the step playing.
- **Tests**: tempo_test (the ramp's length within a frame of the
  curve, pinned; frames rising and back through it; 90 BPM halfway; no
  bars from steps; splits, keeps, removals; a long ramp's 4096 steps),
  project_test (the round trip with a ramp and the lane), dawproject
  (linear points, a meter inside a ramp), ui_test (the lane's range,
  line, adds / moves / ramps / removals undone). Screens: a `tempo`
  case (made, ramped, dragged, a double click, undone, hidden); the
  others the same but `menus` (the new item). SAN, TSAN, AVX2, clang;
  4 min of fuzz-dawproject (a ramps seed). Tried and
  confirmed: committed (ba27772).

## Session 31 (2026-10-19): Serum 2

Xfer's Serum 2 Linux beta installed (2.1.5, VST3 3.7.12,
/usr/lib/vst3) and recon asked for on its host requirements
(notes/daw.md "Serum 2"). AVX2, glibc >= 2.38, X11 and zenity were
there; it scanned (two classes, 2623 parameters each, 2080 MIDI
stand-ins) and played (`plugins --try`: 112 ms to load, 0.1 ms a
1024-frame block). But every instance printed "cannot function because
no global IRunLoop was provided to IPluginFactory3::setHostContext()".

- **Found**: Serum asks the host context for IRunLoop and puts
  everything there -- per instance a 16 ms timer, with its editor open
  four more (16, 100, 300 ms) and its X connection's fd -- never the
  frame's. Ours lived on an open editor's frame only: the window drew
  once and took no input.
- **The run loop** (`src/vst3/runloop.c`): one a helper process, its
  tables shared by the host context's (`daw_vst3_loop`, answered by
  the host application's queryInterface) and an editor's frame's (a
  `DAW_VST3_LOOP` of its own: asked for anything else it answers as
  the frame; freed with the editor, what was registered through it
  goes too). The helper's main loop serves it always (the editor's
  part is only its window now); `daw_vst3_module_close` lets every
  handler go before ModuleExit and dlclose. Dispatch takes what's due
  first and holds it, so a handler may (un)register any other.
- **Tests**: the suites' sine registers a 10 ms timer on the context's
  loop as it's initialized (taken off in terminate); Ticks (id 13,
  hidden, read-only) is on after three ticks -- bridge_test waits for
  it with no editor open. vst3_test: the context's IRunLoop, the wait
  lowered, a handler unregistering itself in its tick, an editor's loop
  answering as its frame and dropping its leftovers, reset.
- `ctui-daw plugins` takes the factory's vendor where a class has none
  (Serum's are empty; the browser already did).
- **Live** (a headless sway first): the editor took clicks (its
  authorization page went on). Serum authorized in ctui-daw
  by hand and played: everything works. Committed (f8ec4ce).

## Session 30 (2026-10-19): refinements, round 2

d8d committed (3296e8b): d8 whole. The second round of
refinements (notes/daw.md "Refinements, round 2"):

- **The meter** (`engine/tempo.c`): a tempo segment's meter is
  beats_per_bar / beat_unit (1 .. 64 of a 1 .. 32nd note: 3/4, 6/8,
  7/16); its beats are the unit's (the ruler's dots, the bars, the
  metronome and the count-in count them), the tempo stays quarter
  notes (Ableton's). VST3's process context gets the denominator and
  the bar's start. Saved as `"unit"` (absent: 4); a `.dawproject`'s
  signature kept as it is when a segment can have it (7/3 still a bar
  of quarters, reported). `daw_tempo_map_remove`, `daw_tempo_bpm_milli`.
- **The tempo and meter editable** (`screen/menus.c`): the transport's
  BPM dragged across (a BPM a column, shift a tenth), wheeled or
  clicked to type ("128", "6/8", "97.5 3/4": `daw_arr_tempo_parse`; T
  too) -- the playhead's segment; the meter wheeled or typed; a right
  click doubles / halves it or makes a change from the cursor's bar.
  The ruler's menu: loop the bar, a tempo / meter change from it,
  remove one there; changes drawn on the ruler (♩100 3/4). Every edit
  an undo step (a drag's one), the song installed again (the engine
  keeps the playhead's tick across it).
- **The grid** (`ui/arrange.c`, Ableton's): each view's (the
  Arrangement's, the roll's) adaptive at a width (narrowest .. widest:
  1, 2, 3, 6, 12 columns) or fixed (8 Bars .. 1/32), triplets (named as
  Ableton does: 1/3, 1/6, 1/12, 1/24, 1/48), snapping on / off (alt
  the other way); ctrl+1 .. 5, its menu (a click on its name, every
  right-click menu's Grid). Steps shorter than a bar start again at
  each bar (3/4's halves: 2 beats then 1). Its lines drawn in the lanes
  and the roll (bars ┊, the grid's ╎ fainter) while two columns apart.
  Kept with the project (`"grids"`, as the folds: not undo steps).
- **The song's key** (`engine/scale.c`, Ableton 12's scale awareness,
  project-wide): a root and one of 15 scales; the roll shades the rows
  out of it (instead of the black keys) and dots its keys, names its
  roots; locked, the cursor's up / down, shift+up / down and a note's
  vertical drag move by degrees (`daw_roll_move_key`: a note out of
  key takes its first step into it), new notes (Enter, a double click,
  the menu, draw mode) land in it; "Fit notes to the key"
  (`daw_roll_fit_key`). Picked from the transport's key (a click) or
  the roll's menu; undo steps; saved (`"key"`).
- **The mouse** -- right-click menus: a clip's (open, cut, copy,
  paste, duplicate, split there, delete, loop), an empty lane's (a MIDI
  clip there, paste, an audio file, new tracks), a header's and a Mixer
  strip's (new tracks, rename, group, delete, arm, mute, solo, fold,
  take lanes, input, devices, a device added), below the lanes (new
  tracks), the ruler's, the devices' (a panel's: on / off, its editor,
  configure, group, preset, delete, add after it; the empty part's:
  add, browse), the roll's (add, delete, duplicate, transpose,
  velocity, quantize, select, draw mode, the key, the grid). Double
  clicks: an empty MIDI lane a clip a bar long (an audio lane the
  browser, a group folds), below the lanes a MIDI track, a name renames.
  "+ MIDI + Audio + Return" after the last lane; "[+]" between the
  devices and the mixer (`DAW_UI_HIT_PLUS`: a menu of what to add; a
  double click on the empty part too); the effect picker takes the
  mouse. The roll: draw mode (b, ✎), the velocities' row dragged. The
  menus' actions are the keys' own (`daw_screen_arranger_act`,
  `daw_screen_roll_act`, `daw_screen_device_act`); arranger.c's menus
  moved to arr_menu.c (arranger.c 2029 -> 1727 lines).
- **Checked**: tempo_test (30: 6/8's beats and bars, 5/4 after it,
  a segment removed, meters refused, the BPM back), arrange_test (155:
  triplets' names and steps, widths, fixed values, 3/4's halves, the
  lines, the typed tempo), roll_test (50: scales, snapping, degrees, a
  transpose and a fit in key, undone and redone), project_test (51:
  7/8 saved, the key and grids round-tripped, bad ones as new),
  dawproject_test (72: 6/8 kept, 7/3 and a signature past every range
  as quarters), ui_test (469: the "+" and its hit); all suites, SAN,
  TSAN, clang, AVX2, boundary. The screens' new case "menus" (each menu,
  the double clicks, the ruler's tempo change, the transport typed and
  wheeled, the grid's keys and menu, the key's menu, the roll's menu,
  draw mode, a degree up, a velocity dragged, + Audio, the devices' +);
  the other cases as HEAD's but for what's meant (the grid's lines, the
  key's place on the transport, "+" rows, the mixer four columns on,
  the help). `make fuzz-dawproject` found an out-of-range numerator cast
  in the new signature import within a minute (fixed, its regression in
  dawproject_test), then 3 minutes clean (443k runs).

Tried; committed (fc6b73b).

## Session 29, later: d8d -- FM's panel pictures and its view

d8c committed (7622d7d). d8d (Operator's display, call 4):

- **The panel's pictures**: a type may name pictures for its groups
  (device.h's `DAW_PICTURE`: an algorithm, a wave, an envelope), drawn
  in the group's first knob slot as a matrix's source is (layout.h's
  views, `pic`; a hit `DAW_UI_HIT_PICTURE`). FM's: the algorithm in
  Voice (two lines, "B+(D→C) / →A"), each operator's wave (a cycle,
  braille) and envelope in theirs; a click opens the view on it. A
  click on the matrix's F env / P env opens it on those.
- **The view** (`DETAIL_FM`, the part's, as the LFO editor): the
  algorithm drawn as boxes and lines (`fmedit.c`: positions per
  algorithm, the lines from direction bits, the carriers joined to
  "out"), a box or [Filter] / [Pitch] picked by a click or 1-6, the
  wheel or PgUp / PgDn the algorithm; the picked one's envelope across
  the middle -- the attack, decay and release each as wide as its
  time's place on a log scale (0.1 ms .. 20 s), the sustain held a
  fifth -- its corners dragged (time and level), alt+drag a segment
  bent, the keys too; an operator's 64 partials right (two a braille
  cell when narrow), painted: a wave other than the user one drawn dim
  from its recipe, the first edit making it the user wave from there.
  Every edit a command (undo), what changed sent live; the editors'
  shared begin / end (`daw_screen_params_begin/end`, the LFO editor's
  too). Its right-click menu: the algorithm, what's shown, the user
  wave, clear. `e` on one of FM's knobs opens it on what the knob is
  part of. The help (`?`) has its keys.
- **Checked**: ui_test (432: algorithms drawn as text, every line a
  level, boxes hit; an envelope's corners on the scale, dragged,
  clamped, trigger mode; partials from saw 16's recipe, made the user
  wave, a line painted; FM's nine pictures and a picture's hit), all
  suites, SAN, TSAN, boundary, clang; screens as HEAD's but the fm
  case (the pictures; its new steps: the view by e, a corner dragged,
  B clicked, its partials, the next algorithm, the filter's envelope).

Tried; committed (3296e8b): d8 whole.

## Session 29, later: d8c -- FM's filter, envelopes, LFO, matrix, presets

d8a, d8b committed (bd08272; c-µdsp 6d4fdbf vendored). d8c, appended
to `daw.fm` (ids 600-703; projects with d8b's FM load as they were):

- **The filter**: the synth's ZDF (low, band, high, notch), a side each
  under spread, off by default; its cutoff moved by its envelope (in
  semitones), key and velocity and the matrix, set at the control rate.
  Its envelope and the **pitch envelope** are Operator's (c-µdsp's
  openv; the pitch one's levels -1..1), with the operators' loop modes;
  attack, decay, sustain, release first so the matrix's drawing reads
  them (modmatrix.c now draws sustain along its knob's range: the
  synth's 0..1 unchanged). The pitch envelope moves the operators whose
  switch is on (A-D).
- **The LFO**: per voice, the synth's shapes, a rate or a division of
  the tempo; retriggered at a note, or joining a free-running one (and
  that one starting on the grid where the transport starts or jumps).
- **The matrix**: eight rows of the synth's kind (`DAW_MOD_MATRIX`): the
  LFO, the two envelopes, velocity, key, wheel, pressure onto pitch, the
  four levels and feedbacks, cutoff, resonance, the two envelope
  amounts, the LFO's rate, volume (the heard operators') and the rows'
  amounts; the three sources drawn in their groups to drag from.
- **A voice ends at a period's start** (its heard operators done): a
  filter rings on to there, so the render is the same at any block size
  (it was cut where a block ended; d8b's bits unchanged).
- **Factory presets**: `presets/daw.fm/` -- E-Piano, Bell, FM Bass,
  Brass, Pad, Pluck, Kick -- found beside the binary (or
  `$CTUI_DAW_FACTORY`) as the browser's Factory place
  (`daw_preset_factory_dir`).
- **Checked**: fm_test (31: a low-pass at 300 Hz, its envelope opening
  then shut; the pitch envelope on A and not with A off; a square LFO on
  pitch through the matrix, velocity onto A's level; the destinations as
  knobs; every factory preset builds and sounds, then ends; d8b's hash
  unchanged and d8c's pinned, the same on gcc, AVX2, clang), all suites,
  SAN, TSAN, boundary; screens as HEAD's but the browser's Factory
  place, the fm case's new step (d8c's groups: Filter, F env and P env
  drawn, LFO, the Matrix) and the plugins case's load readout. The
  presets rendered to WAVs to listen to (a phrase, then a chord).

Tried; committed (7622d7d).

## Session 29: d8's calls; d8a, d8b -- FM after Operator

d7c committed (e43db40): d7 whole. d8's calls (notes/daw.md
"d8: the calls"): Operator's shape, its waves with drawn partials, its
envelopes, a panel and an FM view. The device is `daw.fm` ("FM"), not
named after Ableton's product.

- **d8a, c-µdsp** (6d4fdbf, vendored):
  `wtab.c` -- a wave of up to 64 harmonics as seven band-limited tables
  (64 .. 1 harmonics, a level per octave, picked from the increment),
  4096 points read linearly, summed from the oscillator's polynomial
  sine (the same table on every build); recipes for Operator's saws,
  squares (3 .. 64) and the triangle; `UDSP_FMOP`, an operator over a
  table or the exact sine, phase-modulated, its feedback the DX7's
  average of its last two outputs (scalar; a sine without feedback is
  `udsp_osc_render_pm`'s vectors). `openv.c` -- Operator's envelope:
  initial, peak, sustain and end levels, segments of a time and a slope
  (an exponential up to 2^6 between its ends, in double), hold / loop /
  trigger, beat and sync as `udsp_openv_restart()` the caller counts.
  wtab_test (13), openv_test (16); ulp's `fmop` and `openv` (bits),
  the bench's `fmop_fb`, `fmop_table`, `openv`; test-variants: all ten
  builds.
- **d8b, `src/engine/fm.c`**: four operators through eleven algorithms
  (a modulator only above what it moves: D > C > B > A down to all four
  heard); waves -- the sine (exact), 4- and 8-bit sines and the digital
  saw and square (raw tables: their aliasing is their sound), saws and
  squares of 3 .. 64 harmonics and the triangle (the shared tables,
  built by the first init), noise, a user wave of 64 partials (the
  instance's own table, rebuilt at the control period when they move
  live; editor parameters); coarse (0.5, 1 .. 48) and fine, or a fixed
  frequency; level (-60 dB off), velocity and key scaling, feedback,
  phase, retrigger; an envelope each (the loop modes; beat counted from
  the note, sync from the song's beat while playing, at the control
  period); 16 voices with the synth's stealing or mono / legato, glide,
  spread (each note twice, 25 cents apart at 100 %, left and right),
  transpose, time (x0.1 .. x10 on every envelope), bend, volume. The
  synth's control period and ramps (cr.h); the voices' rules copied
  from synth.c (its bits pinned: not refactored under it). The picker
  offers it second (layout.c).
- **Checked**: fm_test (22: ratios, fixed, transpose, bend; algorithms'
  shape, B's sidebands, side by side with C off; feedback's harmonics;
  saw 64 at 2.6 kHz with nothing at its alias, the digital saw's there;
  a user wave's partial 3, moved live; velocity; attack, trigger, beat;
  voices stolen, spread's detune; 1024 / 256 / 37 / 1-frame blocks, a
  hash pinned -- the same on gcc, AVX2 and clang), all suites, SAN,
  TSAN, boundary; screens as HEAD's but the picker's new line (starter,
  drumret's steps one Down more) and the new case `fm`. ~4 % of a core
  at 16 voices of four operators (6.7 % spread), scalar. Tried;
  committed.

## Session 28, later: d7c, `.dawproject` warps

d7b committed (75895d5). d7c, `src/import/dawproject.c`'s `warps`:

- **Warped clips**: a `<Warps>` with two warps or more in seconds of
  its file is a warped clip -- its BPM from the first warp to the last
  (ticks over frames); two: that BPM and the offset from the first (a
  pair within 0.5 % of a steady tempo takes the tempo's BPM: speed 1,
  a copy); more: the warps as warp markers too -- those in the clip
  and the one either side of it, at most `DAW_CLIP_MARKERS_MAX`. The
  clip is cut to the window and to where its file begins and ends
  through that map (a clip on the stack, `daw_clip_tick_of`).
- **What stays as before**: one warp, or warps in beats of content,
  places the file at its own speed from the first; a stretch faster
  than a clip plays (8x) or slower than 1/64, or a BPM outside the clip
  view's 20 .. 999, is placed so too and reported (DawVert's millions
  of beats). A warp out of order (going back in either) is dropped and
  reported.
- **The report**: Re-Pitch here; an `algorithm` other than repitch
  ("stretch", ...) reported as having kept pitch, none named reported
  too.
- **The model**: a clip holds at most `DAW_CLIP_MARKERS_MAX` (1024)
  warp markers (`daw_clip_marker_add` refuses past it) -- their map is
  a VLA where it's read, now bounded whatever a file says.
- **The fuzzer** (`tools/fuzz/dawproject.c`) gets audio now: every file
  silence an eighth of a second to a second long, an audio clip's
  offset, markers (rising, at most the cap) and BPM checked; a seed
  `warps.xml`. 4 min on 8 workers, nothing.
- **Checked**: dawproject_test (70: two warps -- 240 BPM, cut at the
  file's end, an odd one dropped; three -- markers from the clip's
  start, speed between, the BPM's past; 1:1 within the tolerance -- the
  tempo's BPM, the offset from a warp before the clip; the algorithms
  reported), clips_test (32: the cap); all 31 suites, SAN, TSAN, AVX2,
  clang, boundary. By hand: a .dawproject of a 440 Hz second warped
  0.5x then 1x, its BPM 160 past: rendered 220 / 439 / 331 Hz.
  Tried; committed (e43db40): d7 whole.

## Session 28, later: d7b, warp markers

d7a committed (0d239ef; c-µdsp 05b404f vendored). d7b:

- **The model** (model.h's `DAW_WARP_MARKER`, `DAW_CLIP.markers`):
  a beat of the clip (ticks from its start) pinned to a frame of its
  sample, kept rising in both (`daw_clip_marker_add` refuses one that
  would cross; `_remove`).
- **The map** (clips.c's `WSEG`): a warped clip's ticks -> frames as
  stretches -- its BPM's from its offset without markers; with them the
  BPM's before the first and past the last (from that marker), the
  joining speed between two. Regions are now per tempo segment *and*
  stretch, each exact at its start; a stretch mapping before the
  sample's start skips to where it begins. `daw_clip_offset_at`,
  `_tick_of`, `_source`, `_sample_end` read the stretches.
- **Edits** (arrange.c): `daw_arr_marker_add` (pinning what plays at
  the tick: the sound unchanged), `_move` (its frame kept, held a tick
  inside its neighbours), `_delete`, each recorded with the offset
  following; markers in the undo's clip touch, copies, splits (the
  tail's shifted) and trims (shifted back).
- **The clip view**: ▼ over the waveform; a double click adds (16ths,
  shift free), a drag moves (cv_mdrag routed from on_mouse), a right
  click deletes; m at the playhead, , and . pick, alt+← → move (shift:
  a tenth of a 16th), Del deletes, Esc lets go; the info line names
  the picked one (bar.beat.tick = seconds into the file).
- The project file: `"markers": [[tick, frame], ...]` (one out of
  order left out).
- **Checked**: clips_test (31: markers in order, a crossing refused; a
  beat at 2x through the sinc then the file as it is; ticks and frames
  through them; one left), arrange_test (136: added -- the same bits;
  moved past the next -- held, the sound changed; undone -- the same
  bits; a split's tail's; deleted), project_test (the markers round
  trip); all 31 suites, SAN, TSAN, AVX2, clang, boundary; screens as
  HEAD's but "audio" (a marker added at the playhead, moved two 16ths)
  and "plugins"'s load readout.

## Session 28, later: d7's calls; d7a, warping by a clip's tempo

d6e committed (e6534d3): d6 whole. d7's calls (notes/daw.md
"d7: the calls"), the first option of each: a clip's tempo then warp
markers (d7a, d7b), a live varispeed sinc in c-µdsp, loops warped by
default and long files not, `.dawproject` warps imported (d7c).

- **c-µdsp's `udsp_vsinc`** (sinc.c; uncommitted there, built with
  UDSP_DIR=../c-µdsp): one Kaiser sinc table (512 points a zero
  crossing, 32 zeros each side, ~100 dB) read linearly, positions in
  32.32 fixed point, the kernel widened by the speed (to 4x), each
  output normalised, speed 1 at a whole frame a copy; interleaved
  channels. Its tests: identity, DC at six speeds, sines at 1.5x, 0.7x
  and 1.0001x within 2e-6 of the ideal, 18 kHz at 2x -110 dB (not
  aliased), cut into blocks of 37 each given only its span: the same
  bits. ulp.py: the same bits as the plain build everywhere but the
  FMA-contracting builds (as `sinc`); bench ~0.3 ms a 1024-frame stereo
  block.
- **The clip** (model.h: `warp`, `bpm_milli`): warped, its beats are
  rate * 60000 / bpm_milli frames of its sample. **Regions**
  (clips.c): a warped clip is a region per tempo segment, each with the
  sample's position at its start exact (128-bit rationals: the song's
  frames a tick, the clip's) as a frame and a 32-bit fraction, and its
  speed as a 32.32 step; unwarped ones step 1 (the old copy, bit for
  bit); the fades from the clip's edges (its sound's end).
- **The player**: a warped region reads through a sliding window of the
  sample (the blocks' reads overlap by the kernel; a slot streams each
  frame once, in order), `next_read` predicting where the window's read
  goes on or starts so the slots ahead match; past 8x silent.
- **Edits**: `daw_clip_offset_at` / `daw_clip_tick_of` (a split's,
  a trim's offset; the furthest trims; takes compared), copies keep
  warp and BPM; the Arrangement's and the clip view's waveforms read
  through `daw_clip_offset_at` / `daw_clip_source`.
- **New clips**: `daw_clip_guess_bpm` -- the power-of-two beats (1 ..
  256) nearest 120 BPM, nothing past 32 s or under 1/4 s; a dropped
  loop warped at it, whole beats long. The clip view's Warp and BPM
  (* and / double, halve). The project file: `"warp"`, `"bpm_milli"`.
- **Checked**: clips_test (27: a warped clip at 2x the sinc's run on
  the file, the same bits streamed and live around a loop past the head
  and from a stop, no underrun; at the song's tempo the same bits as
  unwarped; across a tempo change the second region going on exactly;
  the guess; the tick/frame helpers), arrange_test (a dropped loop
  warped; a warped split's offset at 2x, its halves the same bits as
  one), project_test (the fields round trip); all 31 suites, SAN, TSAN,
  AVX2, clang, boundary; c-µdsp's tests, variants, ulp; screens as
  HEAD's but "audio" (the clip view's Warp and BPM, new steps: off, on,
  doubled).
- Tried; committed: c-µdsp 05b404f (not pushed), vendored,
  0d239ef.

## Session 28, later: d6e, live controllers to plugins

d6d committed (c533057). d6e, the plugins live (notes/daw.md
"d6+: the calls": IMidiMapping for the controllers, what Surge, LSP and
Dexed find):

- **IMidiMapping as the type's** (device.h's `midi_param(t, controller)`
  -- the type passed now, so a run-time one answers from its own table;
  the synth's and sampler's unchanged): vst3dev.c keeps each
  controller's parameter (channel 1's mappings first, then any
  channel's), the DAW's live controllers come without a channel.
- **The stand-ins sent** (bridge.h's `DAW_BRIDGE_CONTROLLER`): a
  controller's stand-in is never sent from the model (its value there is
  no patch's: what silenced Surge and Dexed in d6b) but is as a block's
  own change -- daw_plan_controller's, a late block's kept ones.
- **Bend onto a normalized parameter** (plan.c): -1..1 mapped onto the
  parameter's range when it doesn't go below 0 -- a plugin's bend
  stand-in rests at 0.5; the built-ins' -1..1 ones as before.
- `ctui-daw plugins` lists each class's mapped controllers: Surge XT and
  Dexed 128 CCs, the wheel, bend and pressure; LSP's effects none.
  `--try` on the three: Surge 0.11 ms a 1024-frame block (0.38 at most),
  Dexed and LSP's Compressor 0.03, nothing late; states 50 kB, 6 kB,
  0.5 kB.
- The test sine maps pitch bend to its CC 7 stand-in too, which is now
  its volume (a bend at rest heard as half); its controller remembers
  the stand-in's value.
- **Checked**: plugins_test (49: the type's mapping, CC 7 at 0.25 a
  quarter as loud, a bend at rest half, the controller told, the model
  untouched), vst3_test (63: the sine's 32 mappings), synth_test,
  bridge_test; all 31 suites, SAN, TSAN, clang, boundary, test-x;
  screens as HEAD's. Tried live; committed (e6534d3). d6 whole.

## Session 28, later: d6d, the plugins' own editors

d6c4 committed (98979f6). The call stood (option 1 of three
weighed: X11 through XWayland, floating; Wayland-first when a plugin
offers it, and an editor drawn inside the terminal through a hidden X
server, both left for later). VST3 3.8's header has a
`WaylandSurfaceID` window type; Surge XT, Dexed and LSP name only
`X11EmbedWindowID`.

- **The helper** (`src/vst3/editor.c`, hosting.c): the controller's
  "editor" view attached to an xcb window of the helper's -- created
  unmapped, the view attached, then mapped: a plugin resizes as it's
  attached, and sway keeps a mapped window's first size -- WM_CLASS
  ctui-daw-vst3, a dialog, size hints fixed at the plugin's size (also
  for a resizable view: a river WM floats a fixed window at its
  own size and centres it, tiles any other), WM_DELETE_WINDOW. The
  editor is the plugin's IPlugFrame (resizeView: the window and hints
  follow, onSize) and Linux IRunLoop (fds and timers). The main loop
  polls the socket, a wake pipe, the X connection and the plugin's fds,
  its timers' next as the timeout (30 ms with an editor open).
- **The controller kept up**: the process thread records the DAW's
  changes and the processor's own (each queue's last point) in a
  lock-free table by id (open addressing, atomics, made at start); the
  main thread hands what changed to setParamNormalized -- each tick with
  an editor open, before every request otherwise -- skipping the ids in
  a gesture (they'd lag the hand). get_params now reads what the DAW
  set (before, the controller kept its load-time values).
- **Edits back**: the component handler queues begin / perform / end /
  restart under a lock (a plugin may report from a thread of its own;
  a drag's performs coalesce into the latest), a pipe wakes the loop,
  which sends them unasked (DAW_VST3_EV_BEGIN..RESTART). The DAW's
  requests queue unasked messages met while waiting for their reply;
  `daw_vst3_bridge_events` drains, the screen's tick reads them all
  (`daw_plugins_events`): a perform goes through daw_screen_device_param
  (the model, the lane -- now the device's own track's, not the
  selected one's --, the engine), begin / end bound one undo step,
  kParamValuesChanged re-reads the values (`daw_plugins_reread`, an
  undo step "Plugin preset", the state kept), the window closed is a
  message.
- **The screen**: `e` on a plugin's knob (the LFO editor otherwise) or a
  click on the ⧉ in its panel's top edge (lit while shown, the latency
  before it) toggles the editor, titled "plugin - track".
  `ctui-daw plugins --editor NAME [SECONDS]`.
- **Tests on an X server of their own**: `tools/x-private.sh` (a
  headless river running a desktop shell's WM when that's built, else
  sway; pixman; scratch runtime, config and data dirs), `make test-x`.
  The test plugin's gain has an editor (resizes on attach and again
  once shown, ticks a timer, makes a gesture, loads a "preset").
  bridge_test (40; 49 under X: the window's size, class and later
  resize, requests answered while shown, a gesture told coalesced, the
  preset told, its close button, shown again and closed by the DAW, a
  plugin without one, no display refused), plugins_test (45: an id as
  a knob's value, a switch's step, values read back). All 31 suites,
  SAN and TSAN (with test-x too), clang, boundary; screens as HEAD's
  but the ⧉ in "plugins".
- **Live, headless**: Surge XT (1141 x 711), Dexed (866 x 674) and LSP
  Compressor Stereo (944 x 548, its first-run greeting a second window)
  drew in full, floated by that WM in its frame. A click on Dexed's
  Monophonic through a virtual pointer tool (a compositor pointer: XTEST
  through XWayland reaches only hover) came back as begin / perform 1 /
  end. A run before x-private.sh had scratch config dirs left
  ~/.config/lsp-plugins/ behind (LSP's greeting marked seen); its
  removal left to do by hand.
- Tried with Surge live; committed (c533057).

## Session 28, later: d6c4, placeholders played

d6c3 committed (db5b2be). d6c4:

- **`.vstpreset`** (`io/vstpreset.c`): Steinberg's preset file read into
  the bridge's state blob (its "Comp" and "Cont" chunks, the class id)
  and made from one; every offset and size checked against the file.
  `make fuzz-vstpreset` (seeds in tools/fuzz/seeds/vstpreset/; what it
  reads must make a preset that reads back the same): 149M runs in 3
  min, nothing.
- **Played** (`daw_plugins_resolve`): a placeholder whose format is
  vst3 and whose id -- upper-cased, dashes and braces dropped (a
  .dawproject may write a UID its own way) -- is a type here becomes it
  in place, racks' too: its bypass and sidechain inputs kept, its data
  fresh with the state (a `.vst3state` as it is, else a `.vstpreset`'s
  chunks; one that won't read a report line, the plugin's own patch),
  so the instance starts from the state and adopt reads its values
  back. Called for every project main.c loads (the screen's start, the
  command line), the screen's import, and when the scan behind finishes
  while the history's empty (no undo step may hold the replaced
  device): "N plugins found, loaded.".
- **Saved fresh**: a device never played (`ctui-daw save` of a
  .dawproject, a plugin that didn't load) writes `"fresh": true`, so
  the next load reads its values back again instead of sending the
  scan's defaults over the state.
- The import's report says "vst3 plugins: played if installed here,
  else kept as placeholders"; other formats "(only VST3s are hosted)".
- tests/zip_write.h: dawproject_test's zip writer shared with
  plugins_test. tools/screens.py builds ctui-daw-vst3 in the old
  worktree too: the "plugins" case now runs on both sides.
- **Checked**: plugins_test (41: a preset made and read back, every
  cut-short one and a lying list refused, three placeholders -- one
  played with its sidechain and bypass, one not installed kept, one in
  a rack played with its unreadable state reported --, the preset's
  gain read back through adopt, a never-played device saved and loaded
  fresh, a real .dawproject imported and its Vst3Plugin played with its
  .vstpreset); all 31 suites, SAN, TSAN, clang, boundary; screens all
  as HEAD's (plugins included); fuzz-dawproject a minute. Tried;
  committed (98979f6).

## Session 28 (2026-10-18): d6c3, a plugin's state

d6c2 committed (a72d833). d6c3:

- **Kept** (`io/plugins.c`: `daw_plugins_keep`, `_keep_device`; plan.h's
  `daw_plan_instance`): each bridged instance whose helper answers gives
  its state to its device's DAW_BRIDGE_DATA -- all of them before a
  project's save, a preset's and an export (whose offline instances
  start from them), and before every reinstall those the next plan
  won't keep (their device gone from the project or given other data):
  a device removed keeps its state, so its undo brings it back as it
  was.
- **Saved** (devjson.c, project.c): a bridged device writes `"plugin":
  {"format": "vst3", "name", "vendor", "id", "instrument"}` (the
  type's vendor now: DAW_BRIDGE_PLUGIN.vendor), its picked knobs
  (`"shown": [ids]`, any configured device) and its state -- in a
  project a file `plugins/<FNV-1a of its bytes>.vst3state` (the same
  state the same file, nothing to clash with a placeholder's; files the
  saved text doesn't name are removed after), in a preset (or a project
  written without a folder) inline, `"state64"` base64.
  `daw_file_bytes` / `daw_file_write` for the binary.
- **Loaded**: a bridged device gets data with the state (not fresh: its
  values the file's); the instance takes the state, then the values
  that differ. A project's plugin not installed here becomes
  `daw.missing[_instrument]` (devjson's `placeholders`, the project's
  only) keeping its DAW_PLUGIN and state file, a warning line; saved
  back as it was. A preset of one is refused ("Nowhere (vst3): not
  installed here").
- **Crashed** (`daw_plugins_status`: the dead flag or the pidfd at once;
  `daw_plugins_restart`): the panel's top edge says "✕ crashed · C
  restarts" / "✕ didn't load · C retries", else the latency in ms when
  there is one; shift+C or a click there gives the device a copy of its
  data, so the next plan makes a new instance from the last state.
- **Checked**: plugins_test (29: saved, the file's fields, loaded with
  its state and knobs, its instance started from it, a replaced state's
  old file gone, a removed device's state kept, a placeholder with its
  state saved back, a preset's inline state built back, a preset of a
  missing plugin refused, a killed helper seen crashed and restarted in
  a new instance); all 31 suites, SAN, clang, boundary; screens as
  HEAD's (the "plugins" case can't run in HEAD's worktree -- no test
  bundle there -- its new dump read: nothing new drawn, the test plugin
  has no latency). Tried; committed (db5b2be).

## Session 27 (2026-10-18): d6c2, a plugin's panel

d6c1 committed (6c3abc4). d6c2, on the call (Ableton's Configure
plus a list):

- **Configure** (`DAW_DEVICE.shown / n_shown / configured`, model.c's
  `daw_device_show`): a plugin's knobs are the parameters picked, in
  the order picked; until configured, all of them for a plugin of
  DAW_UI_CONFIGURE_ALL (32) or fewer, none past it (the panel says
  "c  parameters"). layout.c lays a plugin's out without sections.
- **The list** (`ui/paramlist.c`, `screen/param_view.c`): every
  parameter that could be a knob, in sections by the plugin's units (the
  type's groups now: "" the root, then each unit by its path, "Scene A /
  Osc 1"), searched as typed (each word in the name or the section's,
  any case), the cursor over parameters only, a heading kept in view
  above its first. `c` (keyboard off) or a click on a plugin's panel
  off its knobs opens it; Enter / a click on the mark / a double click
  picks or unpicks (a small plugin's default made its own first), ← →
  steps the value (`daw_screen_device_param`: the knob's path, an undo
  step, the lane, the engine), Esc clears the search, then closes.
- **The plugin's words**: `DAW_VST3_TEXT` / `DAW_VST3_PARSE` on the
  socket (getParamStringByValue / getParamValueByString), the DAW
  keeping each parameter's last text and the value it's for, its unit
  after unless the text has it; `daw_screen_param_text` / `_parse`
  route a plugin device's knobs, typed values and the list through it.
- **Checked**: ui_test (402: the default knobs, picking and its order,
  the panel's slots, the list's sections, moves, search, clicks),
  bridge_test (38: "-6.0 dB", "On", "0" read back as x1); the screens
  case "plugins" opens the gain's list, finds Hang, takes it off the
  panel, steps the gain (the others as HEAD's); all 31 suites, SAN,
  TSAN, clang, AVX2, boundary. Tried; committed (a72d833).

## Session 26 (2026-10-18): d6c's calls; d6c1, plugins in the DAW

d6b committed (d05631b). d6c's calls (notes/daw.md "d6c: the
calls"): Ableton's Configure plus a searchable list for the panel; the
cache now, the rest scanned behind; a Plugins place by vendor;
`.dawproject`'s VST3s loaded. d6c split in four; d6c1:

- **The run's plugins** (`io/plugins.c`): `daw_plugins_init` before any
  project loads (main.c, every command but `plugins`) registers the
  cache's classes as types without running the helper (the scan's new
  `cache_only`); the screen starts `daw_plugins_rescan` -- a thread
  running the full scan -- and its tick's `daw_plugins_poll` adds what
  it found. The hosts: `daw_plugins_bridge` fills a DAW_HOST's bridge,
  live (a block's length) or offline; the screen's engine, the export
  view, `render`, `export` and `play` all have it now.
- **A plugin added fresh** (`DAW_BRIDGE_DATA.fresh`, the project's,
  `daw_bridge_data_add`): its instance takes no set_param (the plan's
  model values are the scan's defaults), and after the reinstall
  `daw_plugins_adopt` reads its values and state back from the instance
  the plan made (`daw_engine_plan`, `daw_plan_state`) into the model,
  the plan's shadow set so nothing's queued again.
- **The Plugins place** (`ui/browser.c`): a virtual `vst3:` path --
  Instruments / Effects, the vendor (a slash in one made a dash), the
  plugins, each entry with its class id; `daw_browser_set_plugins` from
  the screen's list (rebuilt when the scan behind finishes).
  `browser_view.c`'s `load_plugin`: an effect after the focused device
  (else at the track's end), an instrument on a track of its own (the
  empty selected one reused), an undo step; the status line says how
  many parameters, or why it didn't load.
- **Screens**: every case gets `VST3_PATH` at its sandbox (otherwise
  each would scan the system's plugins behind); a "plugins" case with
  the suites' VST3: the place, the sine onto a track, the gain after
  it. The other cases as HEAD's.
- **Checked**: plugins_test (9: the first start, the scan behind, the
  next start from the cache with no helper, a fresh device adopted --
  its own 0.5 over the model's 0.125 -- and rendered at its own level),
  ui_test (389: the Plugins place); all 31 suites, SAN, TSAN, clang,
  AVX2, boundary. Tried; committed (6c3abc4).

## Session 25 (2026-10-18): d6b, the bridge

d6a committed (fb68f0e). d6b, a plugin played through a process of its
own (notes/daw.md "d6+: the calls": synchronous, a deadline
live, unbounded offline):

- **The engine's side** (`engine/bridge.c`, memory and atomics): the
  shared block (`DAW_BRIDGE_SHM`: the DAW's rate and block size, the
  helper's buses as negotiated, latency, tail; `request` / `done` seq
  futex words; a block's notes, parameter changes -- the plugin's ids,
  normalized -- and transport; planar audio, 8 channels a bus, 4 buses
  each way) and the device functions a bridged type has: stereo in and
  out converted to the plugin's channels (a mono bus the mean), what
  waits sent at a block's start then the block's own at their offsets
  (1024 a block, the rest the next), notes kept in step (a note-off
  that came while the helper was late sent at the next answered block;
  a choke as note-offs), a late block's input passed (an effect) or
  silence (an instrument) and the next one not waited for, a gone
  helper for good. The ABI: `DAW_SETUP.type` (a run-time type's init
  finds its plugin) and `DAW_DEVICE_TYPE.plugin` appended; `DAW_HOST`'s
  `bridge_open` / `bridge_close`; run-time types found by
  `daw_device_type` (`daw_device_type_add`), not in the built-ins' list;
  the plan's discard buffer counts their outputs too.
- **The helper's `host`** (`vst3/hosting.c`, `vst3/lists.c`): the block
  from fd 3, the socket on 4; buses arranged stereo where the plugin
  takes it (its own arrangement otherwise), all activated,
  setupProcessing (kOffline for an offline host), setActive,
  setProcessing; a process thread (FTZ / DAZ, SCHED_FIFO if it may)
  serving blocks into IEventList / IParameterChanges kept from the
  start (queues by id through an open-addressed table); the control
  socket for the state (component, controller told, controller's own)
  and the parameters' values; PR_SET_PDEATHSIG, no core dumps.
- **The DAW's side** (`io/vst3host.c`, `io/vst3dev.c`): a memfd and a
  socketpair per instance (kept off fds 3 / 4 so the dup2s take), the
  helper spawned, READY awaited (30 s, a pidfd telling a crash from a
  slow load); the wait spins 256 times, then sleeps on `done` in 20 ms
  slices, asking the pidfd between; the deadline a block's own length
  (`DAW_VST3_HOST.deadline`), offline 30 s before the helper's taken for
  hung and killed. A class as a type: its parameters (LINEAR, TOGGLE
  or INT by stepCount), hidden / read-only off the panel, its buses.
- **Found on the way**: the scan's defaults (ParameterInfo's) aren't a
  plugin's patch -- sent back, Surge XT and Dexed went silent -- and
  JUCE's VST3s carry 2080 "MIDI CC ch|cc" parameters standing for MIDI
  controllers (IMidiMapping), a CC 7 of 0 among them. So the host reads
  the values back as a plugin starts (`DAW_VST3_GET_PARAMS`, after any
  state) and a set_param equal to them sends nothing; the scan (version
  2: an older cache entry is scanned again) lists IMidiMapping's
  assignments and the type hides those and never sends them.
- **`ctui-daw plugins --try NAME`**: one plugin offline -- a note, or a
  sweep at -12 dBFS -- its load time, block times, levels, state size.
  Surge XT 69 ms to load, 0.1 ms a 1024-frame block, -8.9 dBFS; Dexed
  8 ms, -17.6; Surge XT Effects and LSP's compressor and 32-band EQ pass
  the sweep at -12.0; the bridge's round trip ~20 us.
- **The test plugin** gained Stall (a block 50 ms late, once) and a
  CC 7 stand-in through an IMidiMapping.
- **Checked**: bridge_test (36: the type, blocks bit for bit at
  parameter offsets, the sine's notes, the state both ways and the
  values read back, a render through a plan the same bits as without
  the plugin at unity and half at x0.5, a crash, a hang -- late within
  the block, the next not waited for, the helper killed on close --, a
  kill, plugins that won't load, fifty blocks under rt_guard), vst3_test
  (63); all 30 suites, SAN, TSAN, clang, AVX2, boundary. Tried;
  committed (d05631b).

## Session 24 (2026-10-18): the LFO editor committed; d6's calls; d6a

The LFO editor tried; committed (6bfb851). Then d6+'s calls
(notes/daw.md "d6+: the calls"): the VST3 bridge, then
Re-Pitch warping, then an FM synth; plugins isolated, a process per
instance; Steinberg's generated C API; editors in d6; installed:
Surge XT, LSP and Dexed. d6a, the plugins found:

- **`vendor/vst3_c_api`** (v3.8.1_build_84, 93a116f): one header, BSD-3
  style since 3.8. Included with -isystem (its `#if _WIN32` trips
  -Wundef); `make boundary` keeps it inside src/vst3/.
- **The helper** (`ctui-daw-vst3`, src/vst3/): host.c -- UTF-16 both
  ways (pairs, U+FFFD for strays, cut at a whole character), class ids
  as hex, IBStream over memory, IMessage / IAttributeList (int, float,
  string, binary), IHostApplication making them; module.c -- a bundle's
  module (Contents/<arch>-linux/NAME.so, or the only .so),
  ModuleEntry / ModuleExit (C++'s bool: one byte), the factory (2 for
  the class info, 3 given the host context), an instance as the SDK's
  PlugProvider makes one (the component initialized, its controller --
  a class of its own, initialized, or the component itself --,
  connected both ways, given the component's state); scan.c -- every
  "Audio Module Class" made once: its audio buses, event inputs,
  parameters, units, as JSON, a class at a time. Its stdout is kept for
  the JSON (a plugin printing goes to stderr).
- **The suites' plugin** (tests/vst3/plugin.c, C on the C API): Test
  Gain (a controller of its own, the two connected: a message made
  through the host travels from the component to the controller; a
  sidechain; Gain, Bypass, Crash, Hang, and Linked -- its default
  says the controller got the component's state and the message) and
  Test Sine (its own controller, one voice); built crashing and hanging
  at initialize too, as bundles under build/test/vst3/.
- **The DAW's side** (src/io/vst3_bundle.c, vst3scan.c): bundles found
  under ~/.vst3, /usr/lib/vst3, /usr/local/lib/vst3 or $VST3_PATH
  (into vendor folders), each scanned by the helper (posix_spawn, its
  stderr dropped) and killed after 20 s without output -- a crash and a
  timeout an error of the bundle's -- cached by the module's mtime and
  size as text (nanoseconds are past what a JSON double holds exactly:
  the first try missed every time). `ctui-daw plugins [--rescan]`.
- **Measured**: Dexed 1 class / 2238 parameters in 0.02 s, Surge XT 2855
  in 0.08 s (3 outputs, a sidechain in), Surge XT Effects 14, LSP 198
  classes in 17.3 s (the reason for a silence timeout, not a whole
  one); all four 17.6 s, then 0.2 s from the 7 MB cache.
- **Checked**: vst3_test (60: strings, the stream, messages, the scan
  in process and in the helper, the crash, the hang, the cache and a
  changed module); all suites, SAN=1 (the helper's own run leak-free),
  TSAN=1, clang, boundary. Tried; committed (fb68f0e).

## Session 23 (2026-10-17): round 1 committed; the LFO editor

Round 1 tried; committed (baf0b7d, ctui 9e50359). Then the LFO
editor, on the calls (asked first): in the part under the
Arrangement, the shape stored as parameters, a "custom" shape added to
the list, a grid of sixteenths with alt for free:

- **The engine** (`engine/synth.c`): each LFO's shape list gains
  "custom" (7th: old projects keep theirs); 2 x (a count + 32 points of
  x, y, curve) appended as parameters (ids 89-282), sorted by x, flagged
  `DAW_PARAM_EDITOR` (off the knob grid, saved and sent as any other);
  two groups "LFO n points". `daw_synth_points_at`: the segment over a
  phase, the last running into the first a cycle on, two at one x a
  jump, a curve bending it as an automation lane's power (through
  c-µdsp's log2f / exp2f: no libm). Read at the control period in place
  of c-µdsp's LFO value when the shape is custom; the matrix's
  DAW_MOD_MATRIX names the points (`custom`, `points`, `points_at`).
- **The logic** (`ui/lfoedit.c`): points inserted by x, moved between
  their neighbours, bent, taken out; the list shapes as points (a
  sine's quarters bent within 3 %, triangle, saws, square, random's
  eight held steps); a list shape made points by the first edit.
- **The editor** (`screen/lfo_view.c`, DETAIL_LFO): a click on an LFO's
  view (a drag still modulates) or `e` on one of its knobs; its cycle
  across, -1..1 up, the shape in braille over sixteenths, points marked,
  the cursor on a ruler; Enter, ↑ ↓, shift+← →, ctrl+↑ ↓, Del, 1-6 a
  shape to start from; click / drag a point (alt off the grid), alt+drag
  bends, a double click takes one out, a right click its menu; Esc or
  shift+Tab back. An edit's command touches the device's parameters and
  sends only those that changed. The view in the panel draws the points.
- **Checked**: synth_test (a square drawn by points the list's square bit
  for bit; a curve's u^4; the hash unchanged), ui_test (the edits, the
  near point and segment, the shapes, 32 at most, the help still fitting
  two columns -- its line cap 192 -> 256); the screens case "lfo"; the
  others as HEAD's but the LFO 2 shape knob's bar (a longer list); SAN=1,
  TSAN=1, AVX2, clang, boundary.

## Session 22 (2026-10-17): refinements, round 1

Before d6, the first round of refinements
(notes/daw.md "Refinements, round 1"; the calls: a drag makes a
modulation route, every continuous knob a target, 16 rows, a ring and a
lane dot):

- **A knob's menu** (`screen/mod_view.c`, ctui's popmenu): a right click
  on a knob, a fader, a send or a matrix part (shift+F10 the focused
  one's) -- Reset to default; Add automation lane (none with points
  yet: one point at the start at the value it's set to, automation
  mode on, the lane shown; off for a rack chain's mixer) or Show /
  Re-enable / Delete automation; on a synth knob a target can take,
  Modulate with (the sources, ticked where a row has one) and Remove
  <source> modulation per row. A row's amount: Invert, Remove
  modulation. In the look's colours on the terminal's background.
- **The synth's matrix, 16 rows** (`engine/synth.c`): rows 5-16 appended
  (ids 53-88: projects and presets keep theirs); 40 destinations -- the
  six there were, then a knob each along its travel (the levels, osc 2's
  fine, the filter's envelope and key, both envelopes' times and
  sustains, velocity, the LFOs' rates, glide, volume) and the rows'
  amounts (worked out first, from the amounts as set). Per voice (levels
  as offset ramps of a voice's own, envelopes' times set per control
  period, glide at a note's start, volume as a gain on the voice) but the
  LFOs' rates: the synth's, moved by the newest voice's sources. A mask
  of the destinations rows move: nothing new runs without one, and the
  render hash keeps its bits. device.h's `DAW_MOD_MATRIX` describes it
  (the rows, the destinations' knobs and travel, the sources' groups).
- **The panel** (`ui/layout.c`, `ui/modmatrix.c`): the matrix's rows
  leave the knobs for a table after them (Source -> Target, Amount: the
  rows in use and one more, a line each, as many columns as the height
  takes); Env 2's and the LFOs' groups start with a view of their shape
  (braille; the LFO's from c-µdsp's lfo, Env 2's ADSR from its knobs)
  and a handle ✥. Dragging a view onto a knob of the same synth makes a
  row onto it at 25 % (or finds the one there; the knobs that take it lit
  while dragging); a row's source / target is picked from a list (a
  click, Enter; targets grouped under the knobs' groups, the amounts in
  a submenu), its amount dragged across (or ↑ ↓).
- **Marks**: a modulated knob shows its sweep -- in the look, ctui's new
  knob ring (CTUI_LOOK_CONTROL.mod_lo / hi: the warm colour along the
  groove's inside), as text a `~` -- and an automated one a dot before
  its name (red, grey while overridden).
- **A latent bug**: the knobs', the Mixer's and the automation drags read
  `ctui_cell_px`'s outputs unset when the terminal gives no pixel size
  (it returns -1 then); they start at 0 now. The stack's garbage had
  been <= 0 by luck -- this round's changes moved it, and the screens
  cases "mixer" and "returns" showed drags going all the way.
- **Checked**: synth_test (velocity onto a level, a row onto another's
  amount, an LFO's rate doubled, velocity onto the attack and back
  without the row; the hash unchanged), ui_test (the layout's views and
  table, the helpers: a drop once, a list knob refused, sweeps clamped,
  cutoff's travel, rows cleared, shapes); ctui's look_test (the ring);
  the screens case "modulation" (the others identical to HEAD's but the
  synth's panel in starter, import and midirec); the look's ring seen in
  kitty in a headless sway; SAN=1, TSAN=1, AVX2 and clang builds (the
  render hash on each), boundary.

## Session 21 (2026-10-17): d5c committed; d5d, export

d5c3-4 tried; committed (5859e41). d5d built, on d5's call 4
(Ableton's export); tried, committed; d5 is whole with it:

- **Stems in one render** (`plan.c`, `render.c`): OP_STEM beside each
  track's meter adds what its group or the master gets (after its fader
  and pan, gliding gains included; its sends' returns not in it) into a
  stem buffer when one's wanted (`daw_plan_stems`); a render gives them
  with `daw_render_next_stems` (zeroed per block). `daw_render_range`:
  a range rendered from the song's start, the pre-roll dropped (so a
  delay's or reverb's tail from before it is in), ending where asked.
  The goldens keep their bits.
- **The writer** (`io/wav.c`): 24-bit (`daw_pcm24`: clamped, times
  8388607, rounded) and FLAC (libsndfile; float refused).
- **c-µdsp's dither** (`dither.h`, c-µdsp b8a261e, vendored):
  TPDF over one step either side, a xorshift32 seeded by the caller.
- **The exporter** (`io/export.c`): DAW_EXPORT_SET (range: the song and
  its tail, or ticks; WAV / FLAC; 16 / 24 / 32 float; a rate; dither;
  normalize off / to a peak / to a loudness, never past 0 dBFS; stems,
  named "<file> NN <track>"); rendered in steps; normalizing measures
  each file first (peak, c-µdsp's r128) in a first render and writes in
  a second (the same bits); another rate through c-µdsp's sinc streamed
  (each file's input history, the outputs as the window allows, the
  rest at the end); an unfinished export's files removed.
- **The CLI**: `ctui-daw export SONG OUT.wav|.flac [--range BAR-BAR]
  [--bits] [--rate] [--no-dither] [--peak DB | --lufs L] [--stems]
  [--tail-ms]`, printing each file (and its gain).
- **The screen** (`screen/export_view.c`): ctrl+shift+E, Export Audio
  over everything -- range (the loop's when there's one), file, bits,
  rate, dither, normalize (peak 0 / -1, -14 / -16 / -23 LUFS), stems,
  tail, the path (Enter types it; the extension follows the file) --
  Export renders 25 ms of work a frame under a bar; Esc stops it, its
  files gone. Its own streamer, pumped by hand (streamed samples whole).
- **Checked**: export_test (float bit for bit against the render; 24
  bits within two steps; dither the same twice and unlike without; FLAC
  = the WAV's samples; float FLAC refused; stems summing to the master
  bit for bit, their names; a peak at -1 dBFS, -20 LUFS measured back,
  0 LUFS held at 0 dBFS; 44.1 kHz's length and RMS; beats 1-3 bit for
  bit; a stopped export's file gone), plan_test (stems and a range bit
  for bit), c-µdsp's dither_test; the screens case "export"; ffmpeg's
  ebur128 reads -14.0 LUFS on a CLI export and a stem; SAN=1, TSAN=1,
  boundary.

## Session 20 (2026-10-17): d5c1-2 committed; d5c3-4

d5c1-2 tried; committed (d77d028). d5c3 and d5c4 built,
tried, committed:

- **Recording moves** (`ui/envelope.c`'s DAW_UI_ENV_REC,
  `screen/auto_view.c`): Automation Arm (alt+F9, ∿ in the bar while on);
  with the record button on and playing, a knob, fader, pan or send
  moved by hand -- or a MIDI-learned controller (daw_ui_learned now
  tells its target) -- writes a stretch into its lane at the playhead:
  what was there replaced from the first write to the last, the lane
  off meanwhile (played as the hand moves it), a point back to its old
  line after the stretch (a snapshot of it) when it had one -- Ableton's
  touch --, thinned as it goes (0.5 %). A pause of 400 ms, the playhead
  going back (a loop) or the recording's end ends a stretch. The writes
  join the knob's own command (one undo a gesture; a controller's a
  command of its own). With nothing armed, F9 with the Arm on records
  the automation alone.
- **A `.dawproject`'s automation** (`dawproject.c`): Points on a
  channel's Volume or Pan or a Send's Volume (their ids remembered as
  the channels are read) become lanes -- in dB, linear (a gain) or
  normalized (the pan), a hold a step (the value kept to a tick before
  the next point) --; any other target reported, as clip envelopes are.
- **Checked**: ui_test (a stretch over a lane, its ends and the way
  back, one undo; an empty lane's; a repeated tick; a loop's new
  stretch), dawproject_test (volume with a hold, pan, a send's level, an
  unknown target reported), the screens case "automation" (the Arm),
  3 minutes of fuzz-dawproject with the returns seed's automation;
  SAN=1, TSAN=1, boundary. Recording tried in kitty, headless, on the
  null driver: a fader ridden over two bars, the lane written.

## Session 19 (2026-10-17): d5b committed; d5c1-2, automation

d5b tried; committed (e089500). d5c (d5's call 3, Ableton's
envelopes) split: d5c1 the lanes in the model and the engine, d5c2 the
Arrangement's automation mode, d5c3 recording moves, d5c4 a
`.dawproject`'s automation. d5c1 and d5c2 built:

- **The model** (`engine/automation.h/.c`): a track's `envs` -- a lane
  moves a device's parameter on the track (its id, the index) or the
  track's own mixer's (volume, pan, a send); breakpoints of a tick, a
  value along the parameter's travel (0..1, daw_param_to_norm's: a
  cutoff's lane bends as its knob turns) and the curve of the segment
  after (a power bend, -1..1); held before the first and after the last.
  `off` (overridden by a hand move), `shown` (the view's). Lanes are
  made lazily and never an undo step; their points are
  (daw_edit_touch_array). The mixer's parameters moved here
  (`daw_mixer_params`, the dB <-> gain conversions; the UI's names are
  aliases).
- **The plan** (`plan.c`): the lanes with points and on compiled into
  AUTO entries (points in frames by the tempo map; a GAIN made for a
  mixer lane -- a send automated from off gets its op), evaluated at
  every process's first frame: a device's parameter queued as
  `daw_plan_param` (racks' macros too), a fader's volume or pan (GAIN
  now keeps both apart) or a send gliding there; the first evaluation
  jumps, so a song starts where its lanes are. Only a change is given.
- **Saved** (`project.c`): a track's `"automation"` after its clips --
  `{"device": file id, "param": id}` or `{"mixer": "volume" | "pan" |
  "send", "send": k}`, `"off"`, `"shown"`, `"points": [[tick, value,
  curve?]]`; empty lanes and a gone device's not written.
- **The screen** (`ui/envelope.c`, `screen/auto_view.c`): A shows each
  track's lane over its clips (their insides cleared, colour and titles
  kept): a braille line, its points ◆, the header's second row its name
  and value (at the playhead playing, else the cursor). The lane shown:
  the volume first, E the next (volume, pan, those with points), the
  focused knob's while the devices have the keys, the Mixer's picked
  control. Keys on the selected track: Enter a point at the cursor /
  out, alt+up / down its value (made if none), ctrl+alt+up / down the
  segment bent, shift+left / right moved a grid step, Del out, H thin
  (1 %). The mouse: a click makes a point (snapped; alt: off the grid)
  and drags it, alt+drag bends a segment, a double click takes one out.
  A knob, fader, pan or send moved by hand turns its lane off (↺ in the
  bar); R or a click on ↺ puts every lane back. Knobs, faders and the
  Mixer's strips show their lane's value at the playhead.
- **Checked**: plan_test (a fader lane from the first frame, a ramp
  down, overridden, a device's lane on the gain -- under rt_guard; the
  envelope's order, holds, curves, thinning, clearing), project_test
  (round trip), ui_test (the lane shown, cycling, labels and texts,
  dots, the point in a column, the edits undone). Screens case
  "automation"; the others identical to HEAD but the help popup. SAN=1,
  TSAN=1, boundary. In kitty, headless: the lanes drawn.

## Session 18 (2026-10-17): d5a committed; d5b, returns and sends

d5a tried; committed (e6ccbf3). d5b built, tried, committed. On d5's call 2
(Ableton's return tracks, a send per track to each, pre / post per
return, a return only into those after it; a drum rack's own returns):

- **The model** (`model.h/.c`): `DAW_TRACK_RETURN`, kept after every
  other track (`daw_track_add` puts other kinds before them,
  `daw_track_attach` refuses otherwise; twelve at most, never in a
  group); `daw_project_first_return` / `_returns`, `daw_return_order` /
  `_track`. `DAW_MIXER.send[DAW_SENDS]` (linear gains by return order --
  a fixed array, so an undo touch covers it), `DAW_CHAIN.pre` (a
  return's: its sends taken before the senders' faders). A drum rack's
  `returns` (`daw_rack_add_return` / `_detach_` / `_attach_return`); every
  walk over a rack's insides goes through its chains then its returns
  (`daw_rack_inner_n` / `daw_rack_inner`: by id, prune, macros' paths,
  learn, touch).
- **The plan** (`plan.c`): a buffer per return, cleared first; a
  track's sends mixed into them where it's built (sidechain-tapped ones
  where they're built ahead), post-fader as the fader's gains times the
  send's (`OP.gain2`, frame by frame while either glides -- `ramp2`); a
  return's input copied in, its own sends only forward. A solo leaves
  the returns playing (Ableton's), a mute silences a track's sends; a
  return can't key a sidechain. A rack's returns summed into its output
  after its chains, the pads' sends at build-time gains.
  `daw_plan_send` / `daw_engine_send` move a send live (one off at build
  needs a new song: the screen builds one then).
- **Saved** (`devjson.c`, `project.c`): a chain's `"sends"` (to the last
  one on) and `"pre"`; kind `"return"`; a rack's `"returns"`.
- **Edits** (`arrange.c`, `edit.c`): `daw_arr_return_new`; deleting a
  return moves every track's sends after it down one (one undo);
  `STEP_RETURN` and `daw_edit_return_added` / `_remove` for a rack's.
  Grouping refuses returns, a new track after one goes before them.
- **`.dawproject`** (`dawproject.c`): an `effect` channel in the master
  is a return; the `Send`s read once every track is there (by pointer:
  a later track moves the returns), dB or linear, `Enable` off skipped;
  a return's Pre from its first send (a mix reported), a send backwards
  or to anything else reported and dropped.
- **The Mixer** (`ui/mixer.c`, `screen/mixer_view.c`): the returns'
  strips pinned between the tracks and the master; a send a row (its
  letter, a slider) under the pan, as many as leave the fader three
  rows; a return's Pre / Pst where a track arms (click, shift+P);
  labels "A Verb". The keys' control picked by alt+↑ ↓ (volume, pan,
  the sends) for ↑ ↓, PgUp PgDn, Del, Enter (its value typed); a click
  on a send picks and drags it, the wheel steps it.
- **The devices** (`layout.c`, `chain_view.c`): the track's Mixer panel
  has a knob a send ("send A"); a drum rack lists its returns under its
  pads (click: shown; its Pst / Pre at the end switches), the pad or
  return shown gets a Mixer panel after its devices (a pad's: volume,
  pan, sends to the rack's returns). ctrl+alt+T makes a return (the
  Arrangement: a track; the devices: the drum rack's), ctrl+Del deletes
  the rack's return shown.
- **Checked**: plan_test (post, pre, solo, mute, A into B with no loop,
  the twelve-return limit and the order, a rack's return, a send moved
  live under rt_guard), arrange_test (made, deleted with the sends
  moved, undone to the byte), project_test (round trip), ui_test (the
  strips, sends' rows and hits, labels; a drum rack's returns, the
  inner Mixer panel and its send knobs), dawproject_test (Bitwig's
  effect tracks and sends). Screens cases "returns" and "drumret"
  (identical twice), the others identical to HEAD but the help's new
  line. `make fuzz-dawproject` 3 minutes (779k runs) with a returns
  seed; SAN=1, TSAN=1, boundary. In kitty in a headless sway: two
  returns metering what's sent, the sliders drawn.

## Session 17 (2026-10-17): d5's calls; d5a, the Mixer

d5's calls asked first (notes/daw.md "d5: the calls"; the
first option of each): the Mixer a view of its own (Tab), Ableton's
return tracks with pre / post sends, Ableton's envelopes (lanes,
curves, recorded moves), Ableton's export (range, WAV / FLAC, dither,
normalize / LUFS, stems). d5a built, tried, committed:

- **Live faders** (`plan.c`, `engine.c`): a track's and the master's
  volume and pan are gain slots in the plan (GAIN: one per track id, 0
  the master's), which their ops (the track's MIX and METER, a post-mixer
  tap's SCALE, the master's SCALE -- now always emitted: at 1 the same
  bits) read instead of build-time constants. `daw_engine_mixer` /
  `daw_plan_mixer` move them while it plays: both gains glide 20 ms
  (c-µdsp's UDSP_SMOOTH), frame by frame through the ops while they
  move, the constant path once settled. No new song for a fader any
  more (the devices' Mixer panel too); a rack chain's mixer still
  builds one. The goldens keep their bits.
- **The Mixer's logic** (`ui/mixer.h/.c`): `daw_mix_layout` -- the
  strips in the Arrangement's order (folded groups' tracks out, the
  first 256), scrolled to keep the selected one in view, the master's
  at the right edge; the parts' rows (name, pan knob and text, M S ●,
  the fader beside the meters, the held peak, the volume; under 11 rows
  no pan). `daw_mix_hit`, `daw_mix_hold` (the meter's held LED 1.5 s,
  then following the level down; the loudest since a reset, clipped at
  1), the pan's and level's texts.
- **The screen** (`screen/mixer_view.c`): Tab shows the Mixer in the
  Arrangement's place (and back; F6 now gives the devices the keys,
  their first knob focused, as Tab did). The strips drawn: the name on
  the track's colour, ctui's KNOB for the pan, ctui's fader, the meters
  as ctui's new zoned upright METER (one per channel: RMS lit, the held
  peak, the clip). Keys: ← → the strip (past the last the master's),
  ↑ ↓ / PgUp PgDn the volume, alt+← → the pan, Enter types the volume
  (TYPE_MIXER), Del 0 dB, shift+Del the pan centred; the mouse drags a
  fader (its height the travel) or a pan, the wheel steps them or
  scrolls the strips, M / S / ● click, a peak click clears it, ▾ folds.
  Each change one undo per gesture. The help's "The Mixer" section.
- **ctui** (09de9c7, vendored): `CTUI_LOOK_CTL_ZONED`, and `CTUI_CELL.kitty_col`
  -- the stereo meters showed one: kitty takes a placeholder's column
  from the cell to its left, so the same image twice side by side drew
  once. Each run's first cell now names its column.
- **Checked**: plan_test (a fader moved live: 960 frames down, then
  there; the master's; a pan; under rt_guard), ui_test (the strips,
  folding, scroll, the parts' hits, the hold, the texts). The screens
  case "mixer" (40 rows: steps, a pan, a mute, the master's volume
  typed, a fader dragged, a solo clicked, undone, reset, the help);
  the other cases identical to HEAD (devices with F6 for its Tab, against
  HEAD's own runner). In kitty in a headless sway: the strips drawn,
  playing on the null driver, both meters with their held peaks. SAN=1,
  TSAN=1, boundary.

## Session 16 (2026-10-17): d4c committed; d4d, take lanes

d4c tried; committed (f06f847). d4d built, on d4's call 3
(Ableton 12's take lanes: a take per loop pass or recording over a
clip, the newest playing, comping by range, the lanes under the track);
d4 is whole with it:

- **The model** (`model.h/.c`, `edit.h/.c`): a take lane is a
  `DAW_TRACK` of the owner's kind held in its `takes` (not in the
  project's list: the plan, score, meters and routing never see it), so
  every clip edit works on it as on a track. `daw_take_add` / `_detach`
  / `_attach`, the history's STEP_TAKE (`daw_edit_take_added` /
  `_remove`); `takes_shown` the view's (saved, not undone).
- **Saved** (`project.c`): `"takes_shown"` and `"takes": [{"name",
  "clips"}]` after a track's clips (the clips written and read as the
  track's); nothing for a track with none.
- **The Arrangement's logic** (`ui/arrange.h/.c`): `DAW_ARR_LANE.take`
  (-1 the track's own), the lanes under a track while shown,
  `daw_arr_lane_find` / `_lane_track`, hits carry the take.
  `daw_arr_take_new` ("Take N", one past the highest) / `_delete`;
  `daw_arr_comp`: [a, b) of a lane into the track -- cleared there, each
  take clip's stretch copied in (audio from where it played, a declick
  on a cut edge, its own fades on a whole one; notes starting there, the
  hidden ones with a whole clip); an empty stretch leaves silence.
  `daw_arr_take_used`: whether the track plays a take clip at a tick
  (the same sample at the same place; MIDI: the same notes sounding).
- **Recording into lanes** (`ui/record.c`): `daw_ui_take_lanes` -- a
  take's segments each on a lane when there's more than one (a loop) or
  the take went over clips; those clips kept first on a lane of their
  own while the track has none. `daw_ui_take_note_lanes` -- a MIDI
  loop's passes a lane each, with a clip across the pass and the notes
  played in it (the capture's notes carry their pass now: the mark they
  came after); a single pass makes none (its notes are the overdub).
  Both go before the track's own lane gets the take (the newest pass on
  top: the comp to start from); the message counts them.
- **The screen** (`arranger.c`): take lanes under their track (`└ Take
  2`, the clips in the track's colour, dimmed where the comp doesn't
  play them); `lane_take` beside `track` selects one (↑ ↓ through the
  lanes, a click); Enter comps the take clip at the cursor, ctrl+Enter
  the grid step there (the cursor on), a click on a take clip comps it,
  a drag along a lane the range (snapped to the grid, shown while
  dragging); Del a take clip, ctrl+Del the lane; ctrl+alt+U shows or
  hides the selected track's lanes. A track's other clip keys do
  nothing on a take lane.
- **Checked**: tests/arrange_test.c (lanes, hits, two audio comps and a
  MIDI one, what's lit, a lane deleted and the next one's name -- each
  undone to the byte and redone), tests/project_test.c (the lanes saved
  and loaded, the same text again), tests/record_test.c (68: a loop's
  three passes three lanes, one undo; none for a single take; a take
  over a clip keeps it on Take 1; a MIDI loop's passes their own notes;
  the engine's notes' passes). The screens case "takes" (a bar looped
  2.5 times on the null driver: three lanes, the short one deleted, Take
  1 comped, Take 2's first step over it, the lanes hidden: identical over
  three runs); the other cases identical to HEAD. SAN=1, TSAN=1,
  boundary clean.

## Session 15 (2026-10-17): d4b committed; d4c, MIDI recording

d4b tried; committed (7e8ef94). d4c built, on d4's calls
(notes/daw.md: audio and MIDI, Ableton's arrangement overdub,
step input):

- **The capture's notes** (`src/engine/capture.h/.c`): a capture made
  with room for 65536 ons and offs (`daw_capture_new(n, midi)`; a take
  may have no lanes now), its MIDI track and latency the UI's to fill.
  The engine appends, the UI reads once it's done; an on is dropped
  (counted in `notes_lost`) once only 128 places are left, so every off
  still fits. `daw_capture_spans`: the timeline's stretches the take
  played (the marks, no latency).
- **The engine** (`engine.c`): what it plays live on the capture's
  track is recorded as heard -- a live note's on, its off when it
  actually ends (`live_off`: the sustain pedal's release, CC 120 / 123,
  a restrike), the keyboard's notes (CMD_NOTE) too. Each at the
  timeline's tick in the song's tempo, the frame less the driver's out
  latency (what the performer heard when they played it) and not before
  the pass began. The notes held are kept (`rec_held`, their
  velocities): at a loop's end, a locate or a tempo swap they're ended
  there and struck again where the playhead lands; a stop ends them at
  the stop. Notes in ticks, not frames, so a tempo change mid-take
  doesn't move what came before.
- **On the timeline** (`src/ui/record.c`): `daw_ui_capture` takes the
  MIDI track (lanes may be none); `daw_ui_take_notes` pairs the ons and
  offs, merges the played stretches (a loop's passes one), makes a clip
  across each stretch over no clip if a note starts in it, and puts
  each note into the clip under its start with the roll's
  `daw_roll_add` (its rule for a pitch: overdubbing onto a note
  shortens it). Punch: the notes starting in the brace, ended at its
  end. `daw_ui_step_input`: a chord's keys held, the marker stepping on
  when the last is up.
- **The screen**: `daw_screen_route` -- the notes (keyboard, MIDI in)
  go to an armed MIDI track, else the selected track (`play_id`
  beside `sel_id`). A MIDI track arms (●, ctrl+shift+R, ctrl+click
  for more) and has a second header row (`● All ins`); with no track
  armed, the selected MIDI track records -- Ableton's auto-arm, its ●
  in the accent (`daw_screen_midi_rec`). F9 records it beside the
  armed audio tracks; the take's message says the notes ("Recorded 2
  notes on Synth", lost ones if any). Step input (`roll_view.c`): the
  roll showing a MIDI clip of the armed track, stopped, not recording:
  a note played (keyboard or MIDI in, not while learning) goes in at
  the cursor a grid step long, one undo step each; the cursor steps
  on when the chord's let go. A MIDI arm is saved with the project.
- **Checked**: tests/record_test.c (59, 16 new): the engine under
  rt_guard (live notes with the latency taken off, the pedal's release
  ending a note, the keyboard's notes, another track's not, the stop
  ending a held one; a loop: a note held over its end cut and struck
  again at its start, one played early in a pass not before it), the
  placing (a clip across what was played; overdubbed into the clip
  there with a clip made after it; a loop's three passes into one;
  punch; nothing played: no clip; each take one undo), step input's
  chords, the UI's capture for a MIDI track alone. The screens case
  "midirec" (the MIDI track armed, two notes played while recording --
  the message waited for, as their place is the clock's --, undone; a
  new clip, two notes by step input, undone: identical over three
  runs); the other cases differ from HEAD only by the MIDI tracks'
  second row. SAN=1, TSAN=1, `make test-pw`, boundary clean.

## Session 14 (2026-10-17): d4a committed; d4b, audio recording

d4a tried; committed (52d3195). d4b built, on d4's calls and
defaults (notes/daw.md "d4: the calls"):

- **The capture** (`src/engine/capture.h/.c`): stream.h's shape the
  other way -- memory and atomics, each side owning its fields. A
  capture is a take's: a lane per armed track (its input slots, mono or
  stereo, its latency, a ring of 2^18 frames: 5.5 s at 48k), handed to
  the engine (`daw_engine_record`) and the UI's again once `done` is
  set. The engine writes every lane while the transport rolls, and on
  `tail` frames after a stop (or the capture taken back: a punch-out
  by hand), so what was played to the last frames comes in too; a full
  ring drops the block and counts it (`lost`). Marks place the lanes'
  frames on the timeline: from mark k's file frame on, the timeline
  runs on from its pos -- the start, every loop pass, a locate, a tempo
  swap moving the playhead. `daw_capture_segments` turns them into
  segments with the latency taken off: lane frame j + latency sounds at
  pos(j), a negative offset cutting the first frames.
- **The engine** (`engine.c`): CMD_RECORD (a capture in; NULL: its
  tail, then done; replaced: done at once), a capture waiting until the
  transport rolls (stopped in the count-in: done, empty). The count-in
  (`daw_engine_play_count`): bars of clicks at the playhead's tempo
  (the metronome's sound, on or off) with the playhead held, the cycle
  cut on each beat; `counting` (beats left) and `recording`,
  `rec_from` (the pass's start) published with the state.
  `DAW_TRANSPORT.recording` is set while a capture runs, so Auto
  monitoring hears the input (d4a's rule).
- **The writer** (`src/io/recorder.c`): a thread every ~10 ms draining
  the lanes into WAVs (32-bit float, the project's rate, the lane's
  channels, libsndfile) -- or pumped by hand in the suites --, the take
  handed back once the capture's done and every frame is on disk. Eight
  slots, each FREE / WRITING / DONE owned in turn: no lock.
- **On the timeline** (`src/ui/record.c`, no ctui): the capture from the
  armed audio tracks with an input patched (latency by the first slot:
  the driver's out + that slot's in + `record_offset_ms` from
  config.json; the tail the largest of them plus a quantum), a take's
  file name (`TRACK N.wav`, the first N free), and a take's segments as
  clips (`daw_arr_new_audio_part`, replacing what's under them: a later
  pass over an earlier) -- clipped to the loop brace with punch on.
  Takes go into the project's `samples/recorded/` (kept by a save:
  under the folder), or `$XDG_DATA_HOME/ctui-daw/recorded` before the
  first save (collected into samples/ by it).
- **The screen** (`src/ui/screen/record_view.c`): the transport's
  `▶ ● ♩` -- ● the record button (red while on), the metronome now ♩
  (it was ●); then `count-in 1 bar` / `count-in 3` (counting) and
  `punch`. F9 / a click on ●: stopped, the next play records (Space or
  ▶; a take begun first, then the count-in); playing, from now; again,
  the take ends (its tail on). shift+F9 cycles the count-in (off, 1, 2
  bars), ctrl+F9 punch. A stop turns the button off (Ableton's). While a
  take runs its tracks' lanes show it red from the pass's start to the
  playhead. Finished, it's one undo step ("Record"), the message saying
  how long and where ("Recorded 2.0 s on 2 Audio", lost frames if any;
  an empty take's file removed).
- **`ctui-daw latency`** (`src/io/latency.c`): 8 clicks (4 frames of a
  square at -6 dB, half a second apart) out of the default sink, an
  input listened to (the default source's first channel, or
  `--input SOURCE[:CHANNEL]`), each click found again (where the input
  first reaches half its window's peak, standing 8x over the noise
  before it); prints the median round trip, its spread, the reported
  out + in and the difference as `record_offset_ms`. Makes sound: left
  to run by hand on the real graph.
- **Checked**: tests/record_test.c (43): the ring (interleaved, across
  its end, silent slots, a full one counted), segments (passes, a short
  tail, a negative offset), the engine's take under rt_guard (every
  frame from the play on with its tail, punched out by hand, never run,
  stopped in the count-in), a loop's passes (a segment from the start
  to the loop's end, then one a pass), the count-in (four beats held,
  recording from its end), the UI's capture (mono / stereo lanes, each
  its slot's latency), take names, the recorder to a file (twice the
  ring's length, pumped: every frame, none lost), placing (a loop's
  passes -- the last on top, the one before showing past it --, punch,
  one undo), the threads (the null driver's and the recorder's, under
  TSAN), `latency` over a loop of its own (a smeared, hissy 1234 frames:
  8 of 8 there, spread 0; nothing cabled: none). `ctui-daw latency` on
  the private PipeWire with the node's output pw-linked into the
  virtual mic: 8 of 8, 256 frames (the graph's one cycle: reported 0).
  The screens case "record" (an audio track armed, ●, the count-in and
  punch shown, a bar's brace punched, played 2.6 s, the bar's clip;
  undone: stable over three runs); the other cases differ from HEAD only
  by ♩ and the help's line. SAN=1, TSAN=1, AVX2 and clang builds,
  `make test-pw`, boundary clean.

## Session 13 (2026-10-17): d4's calls; d4a, audio inputs

d4 (recording) begun with its calls (notes/daw.md "d4: the
calls", the first option of each): capture through a self-linking
`pw_filter`, audio and MIDI both (overdub, step input), take lanes
(Ableton 12's), monitoring In / Auto / Off; defaults stated with them
(takes shifted by the reported latency plus a manual offset, a loopback
check, 32-bit float WAVs, a count-in, punch on the loop brace). d4 split
into d4a (inputs), d4b (audio recording), d4c (MIDI recording), d4d
(take lanes). d4a built:

- **The driver, duplex** (`src/io/pw.c`, rewritten): the playback
  `pw_stream` replaced by one `pw_filter` -- output_FL / output_FR and
  input_1..16 (mono DSP ports) -- so what's played and what's captured
  are the same cycle's. WirePlumber links no filter (d1's finding), so
  it links itself from the registry, as MIDI in already did: its
  outputs to the default sink's playback ports (the `default` metadata's
  `default.audio.sink`, followed; the first sink without one; FL / FR by
  channel, else MONO, else by place), its inputs to the source channels
  the patch names (`daw_driver_patch`: a slot per (source, channel)),
  every link made or dropped as ports come and go. `daw_driver_sources`
  lists the Audio/Source nodes (a virtual source's outputs are monitor
  ports: they count) with the default source (`default.audio.source`)
  marked. The cycle carries the slots' frames (`DAW_DRIVER_CYCLE.in`).
- **Latency**: a filter keeps Latency params to itself (param_changed
  never sees id 15) unless it says `PW_FILTER_FLAG_CUSTOM_LATENCY`; with
  it the ports get the graph's values (an endpoint passes nothing on, so
  nothing is lost). On the real graph (the test interface, read only, a
  silent probe): 1 quantum + 512 frames each way -- 768 frames (16 ms)
  in and 768 out at quantum 256, 1536 at 1024. `DAW_DRIVER_INFO`'s
  out_latency / in_latency[] carry it for d4b.
- **The real graph, checked** (a scratch probe, silence out): the node
  linked itself to the interface's sink and to its input 1, ran at 1024
  idle and 256 active, and the input carried the interface's noise floor
  (~-91 dBFS). The default sink and source untouched.
- **The model**: an audio track's `input` (a source by node name, its
  first channel, 1 or 2 channels), `arm` (saved, not an undo step) and
  `monitor` (In / Auto / Off, undoable); `slot[2]`, the driver's slots,
  the UI's (not saved). project.json: `"input"`, `"monitor"`, `"arm"`
  on audio tracks; older files read as no input, Auto.
- **The plan and the engine**: `daw_engine_input()` before a cycle
  (the driver's slot pointers; the engine offsets them per block);
  `daw_plan_inputs()` per block; an audio track's op runs its clips,
  then its input replaces them when heard -- In always, Auto while armed
  and stopped (or recording: `DAW_TRANSPORT.recording`, VST3's
  kRecording, 0 until d4b), Off never. Input peaks per track
  (`daw_engine_input_meter`), metered heard or not.
- **The screen**: an audio track's second header row, `● Auto 1/2
  <interface>` (● armed in the warning colour; the monitoring; the
  input, "(not here)" when its source is unplugged); clicks on each,
  ctrl+shift+R (arm; Ableton's exclusive arm, ctrl+click for more),
  ctrl+shift+O (monitoring), ctrl+shift+I (the input picker: none, then
  each source's pairs, then its channels; wheel, click, keys). A new
  audio track takes the default source's 1/2. An armed track's meter
  shows its input; while a track is armed or on In the driver holds the
  small quantum. `src/ui/inputs.c` (no ctui) makes the patch (a channel
  two tracks take shares its slot) and the picker's lines;
  `daw_screen_patch` sends the patch (when it changed) before every
  install. The null driver has one silent stereo source, so the screens
  show it headless. `daw_edit_name` takes NULL (an input cleared).
- **Checked**: driver_test 25 on a private PipeWire (`make test-pw`;
  pw-private.conf gains a virtual source, daw-test-mic, and loses the
  script's linker -- the node links itself now): the outputs linked to
  the sink, the mic listed, patched channels heard in the right slots,
  repatched, a missing source silent, nothing allocated in the cycle;
  engine_test's inputs (Auto stopped / playing, In with the cycle cut
  into blocks by live MIDI -- every frame in place --, Off still
  metered, mono on both sides, no input); project_test's round trip;
  ui_test's patch, labels and picker; the screens case "inputs"; the
  other screens identical to HEAD but for the help's new section and
  the audio tracks' second row. SAN=1, TSAN=1, boundary clean.
- `make format` would also reformat 8 files d3d left unformatted
  (clips.c/.h, audio_clip.c/.h, clip_view.c, three tests): left alone
  here, for a format-only commit.

## Session 12 (2026-10-17): d3d committed; d3e, `.dawproject` import

d3d confirmed: committed (b4a95ad) with c-µdsp's sinc
(b71792d, its local checkout's: not pushed). Then d3e on the
calls (notes/daw.md "d3e: the calls to make", the first option
of each): an XML reader and inflate promoted into ctui; a warped
clip at its own speed, the stretch reported; the spec's built-in devices
as ours and every plugin as a placeholder with its state kept; the
browser and `ctui-daw import`, the rest reported, no export.
Committed when asked (c-µdsp b71792d pushed).

- Recon: flp2bitwig's DawVert run on a test project
  (FL 25.2) into a scratch dir: FL's mixer inserts as nested
  `contentType="tracks"` groups, 12 note tracks, 2 audio, no devices,
  every member stored; an audio clip is a clip wrapping a clip (the
  outer a window, its playStart into the inner) over `<Warps>`; DawVert
  writes the tempo 120 (the project says 135), a signature over 0, a
  playStart of -9831 beats and a clip 5898752 beats long. Bitwig's
  Project.xsd for the rest.
- vendor/ctui d9b9c67: `json/xml.h` (a lenient pull reader,
  XML's entities or a caller's) and `ctui_inflate_raw` / `_zlib`.
- `src/import/zip.c`: the central directory (zip64's records and extra
  fields too), members read whole or extracted in pieces (a deflated one
  inflated whole), CRC-32 checked, `.tmp` then renamed.
- `src/import/dawproject.c`: project.xml as a tree of nodes (attributes
  read from the text as needed), then: Transport and the arrangement's
  tempo / signature automation into the tempo map (stepped); Structure's
  tracks (nested as groups; the master: a master-role channel with no
  destination and no tracks inside), their mixer (linear or dB volume,
  normalized pan, mute, solo), devices (Equalizer as EQ Eight's bands --
  a 24 dB/oct high pass as its 48 cut --, Compressor with its ratio from
  percent, NoiseGate's range as the gate's floor, Limiter's threshold as
  the ceiling; plugins as `daw.missing` / `daw.missing_instrument` over a
  DAW_PLUGIN); the arrangement's lanes by track id, clips placed through
  a MAP (content time 0's tick, or frame for seconds): a clip's window
  intersected with its parent's, its content from playStart (a negative
  one, DawVert's, from the content's start), nested clips' notes into
  the outermost MIDI clip, loops unrolled (at most 4096 times, a loop
  under a 1/64 note played once), audio placed by its first warp (a
  stretch reported) and cut at its file's end, gain from the clip's
  "gain" points, fades in either unit; markers; overlapping clips and
  everything dropped counted in the report (a line each, "(Nx)").
- `src/import/dawproject_file.c`: the zip behind the parser's file
  hooks, extracted under ~/.cache/ctui-daw/dawproject/NAME-HASH (kept for
  a second import; a member climbing out by "../" refused), audio
  through `daw_clip_sample` (converted as d3d's).
- The model: DAW_PLUGIN (format, name, vendor, id, state) and
  DAW_MARKER in the project; `daw_device_title` ("Serum 2 (vst3,
  missing)"). project.json: `"markers"` (only when there are any: old
  files unchanged) and a placeholder's `"plugin"`, its state collected
  into the folder's plugins/.
- The screen: the browser lists `.dawproject` (▣); Enter imports it into
  ~/Music/ctui-daw/NAME (numbered), saves, writes import.txt, loads it
  back and opens it in place of the project (`daw_screen_open_project`:
  undo, selection and views start over; the old project kept until the
  screen ends -- the realtime side may still hold a plan of it).
  Markers on the ruler; placeholders by their plugin's name; the picker
  doesn't offer them.
- `ctui-daw import FILE.dawproject FOLDER`; SONG may be a .dawproject
  for every command (its report on stderr).
- tests/dawproject_test.c (58): a full project by hand (tempo change,
  3/4, groups, master, mixer, EQ / compressor / gate / limiter, a VST3
  placeholder with its state, playStart, a loop, nested clips, audio in
  seconds with gain and fade, the report), DawVert's faults, odd input
  (empty, another root, 4000 tracks deep unclosed, numbers past an
  int's), seconds at 60 BPM and bare notes, zips (stored, deflated,
  zip64, a comment, a changed byte, cut short), a whole import (a 44.1
  kHz WAV converted, a CLAP state extracted, "../" refused, saved and
  loaded back). tools/fuzz/dawproject.c (`make fuzz-dawproject`, seeds
  of the suite's own): ~10 minutes; it found a band's order of 4.8e60
  cast to an int (now clamped, every seconds-to-frames too: the
  regression case above) and a loop of a few ticks repeated 100000
  times (2 s for 3 KB: the caps above).
- tools/screens.c's case "import": ~/Music/song.dawproject (made in the
  sandbox for that case only, so the others' screens stay the same)
  opened from the browser: 128 BPM, the Intro marker, a group, a CLAP
  synth's placeholder before its EQ Eight. The other six identical to
  HEAD.
- On that project: 23 tracks, 2 audio clips (the cowbell converted from
  44.1 kHz), saved, rendered (189 s); its report: the signature, two
  stretched clips, a formant, a transpose, the negative playStart.

## Session 11 (2026-10-17): ctrl+shift+M, d3a-d3c committed; d3d, audio clips

Found: ctrl+shift+M (a new clip) doing nothing in a real kitty.
ctui's decoder, under the flags 15 that `ctui_kitty_keys_enable_events()`
pushes (alternate keys among them), took kitty's "109:77;6u" as the
shifted "M" without shift, then ctrl folded it to 0x0d: ctrl+M, which the
arranger ignores. ctrl+shift+Z (redo) and ctrl+shift+S (save as) were
just as broken. tools/screens.c sent "109;6u", the form without the
shifted key, which always decoded right -- so the case passed. Fixed in
ctui (4d5d702: with ctrl on a letter the shifted key isn't taken, shift
stays); the case now sends kitty's form, its dumps the same as before.
Checked live: kitty in a headless sway, `kitten @ send-key ctrl+shift+m`
makes the clip, ctrl+Z / ctrl+shift+Z take it away and back. d3a-d3c
committed (5db6106) after a try.

Then d3d, audio clips, on the calls (asked at the start, the
first option of each: notes/daw.md "d3d: the calls to
make"): audio tracks a kind of their own; clips rendered as the track's
source ahead of its devices; long files streamed past a head; a
windowed-sinc resampler in c-µdsp at import; gain, fades and trims (no
looping, no warping). Tried and confirmed; committed with
c-µdsp b71792d (the sinc).

- c-µdsp: `src/sinc.{h,c}`, a polyphase Kaiser-windowed sinc (120 dB,
  128 zero crossings: the passband to 0.4695 of the lower rate), rows
  normalised to pass DC exactly, a ratio past 4096 phases interpolating
  between rows; its table without libm (a sine and I0 of its own in
  double) and its dot product four lanes in a fixed order on every
  build, so the bits are the same everywhere (bench/ulp.py: "=" in every
  build without contraction); input in windows, the output the same
  however it's cut. tests/sinc_test.c (23), `make test-variants` clean;
  ~44 ns a frame a channel at 44.1 -> 48 (a 10-minute stereo file in
  ~2.5 s).
- The model: DAW_TRACK_AUDIO; a clip's sample, offset (frames), gain
  (dB) and fades (frames); a sample's exact length (`total`) and its
  waveform (DAW_PEAKS: min / max per 64 frames, each level 4 times
  coarser). DAW_TRANSPORT got the loop (VST3's cycle).
- engine/clips.c: a track's clips as regions in frames (the plan's), a
  player kept from plan to plan as an instance is; it claims stream.h's
  slots ahead -- the head's end, the next clip, the loop's start when
  its end is within 16384 frames, and the playhead while stopped --
  and releases what isn't wanted; `daw_plan_cue()` runs the claims
  before the offline render's pump, so a render starting past a head is
  exact. A bug found by the suite: at a block ending on the loop's end
  the loop's want was dropped (`>` for `>=`), releasing the slot one
  block before the wrap. tests/clips_test.c (18): gain, fades, the
  sample's end and the song's; streamed offline the same bits as whole;
  live with the reader's thread around a loop, from a stop and across a
  new plan with no underrun; slots freed with the plan.
- import/audio_clip.c: a file at another rate converted in pieces
  (output blocks of 4096 from the input frames their span reads,
  planar) into the cache as NAME-HASH.RATE.wav (FNV of the path, size,
  time; written as .tmp, then renamed) and found there again; the
  waveform and length counted on the way (a file at the rate: one pass).
  wav.c's writer takes 1 or 2 channels. tests/audio_clip_test.c (12):
  the pieces the same bits as the sinc over the whole, mono and stereo.
- The project file: "kind": "audio", an audio clip's "sample" (collected
  into samples/), "offset", "gain", "fade_in", "fade_out"; a missing
  sample leaves the clip out with a warning. project_test's audio
  round trip (the same text, the same bits).
- arrange.c: an audio clip's offset follows its start (a trim, a cut by
  another clip, a split), a trim stops at the sample's ends, a cut edge
  gets a 4 ms declick, moves and pastes only onto a track of its kind,
  `daw_arr_new_audio`, `daw_arr_track_new` takes the kind; the clip's
  undo records its audio fields (the suite caught them missing).
  arrange_test (+14): split off the grid with the fades off renders the
  same bits as one clip.
- The screen: ctrl+T an audio track, ctrl+shift+T a MIDI one; the
  browser's Enter on an audio file with an audio track selected puts it
  at the cursor as a clip (the track named after it); clips drawn as
  their waveform; screen/clip_view.c: an opened audio clip -- its
  waveform with the gain and fades applied, gain / fade in / fade out
  picked with left / right and moved with up / down or the wheel, Del
  resetting. tools/screens.c: case "audio"; the others' ctrl+T made
  ctrl+shift+T; screens.py against HEAD: only the status line's and
  the help's new words.

25 suites, 845 assertions: plain, SAN, TSAN, AVX2 and clang.

## Session 10 (2026-10-17): d3b, the Arrangement view; d3c, the piano roll

Built on d3a's uncommitted tree, overnight, unattended (the
ask: "do as much of the ctui-daw work you'd like"); neither is
committed.

**The logic** (src/ui/arrange.c, no ctui: tests/arrange_test.c, 85):
the view (ticks a column, from a 32nd four columns to 64 beats one;
zoom keeping the tick under a column; the playhead followed a page at
a time, a cursor revealed with a margin); the lanes (the tracks not
inside a folded group, their depth; a hidden track's stand-in is the
outermost folded group around it); the adaptive grid (the finest of
1/32 .. 1/4 and 1 .. 64 bars three columns wide, bars by the tempo
segment's length, a segment's start always a line) with snapping
nearest / at or before / at or after and a step; the ruler as text
(bar numbers thinned to every 2nd, 4th, ... when they'd crowd, beat
dots with room) and the bar lines down the lanes; what a cell hits (a
clip's body, its first column its start, its last its end; a narrow
clip's last only). The clips' edits are commands on DAW_HISTORY: a
track's clip array changes only through structure steps (a clip moved
to another track is a copy there, the original going to the history --
an array touch plus structure steps on the same array would redo
wrong, and a removal step would free a clip the project still holds),
the insides through data steps. Ableton's rules: no overlaps (what a
clip lands on is cut back, split around it, its start trimmed, or
taken out), trims keep the notes (hidden before the start or past the
end; dragging the edge back brings them back), a split partitions
them (a note across the cut stays in the first, cut there), the song
grows to the furthest clip end. Move, trim start / end, split,
duplicate, paste (a clipboard copy, out of every track), new, delete,
clear; tracks: a new MIDI track after the selected one (after a group's
contents, in the same group, "N MIDI"), a range grouped (siblings, with
what's inside them; the new group's step first, then the parents
touched, so redo replays in order), deleted (a group with all inside).
The model got `folded` (saved as `"folded": true` on groups only: the
goldens' text unchanged; not an undo step) and daw_clip_free(NULL).

**The screen** split first (2565 lines): screen.c (the frame, keys and
the mouse handed out, undo, saving), chain_view.c (the devices), and
browser_view.c (the browser and its loads), screen_internal.h holding
SCREEN; the cross-file calls prefixed daw_screen_*. Every screen was
compared before and after on ctui's pty harness: identical. Then
arranger.c: the headers (name, ▾ / ▸, meter, M / S; a range lit), the
ruler (the part's name, the grid, the loop lit, ▼ the playhead), lanes
from a cell grid -- clips in their track's colour (a title row with the
track's name when the lanes are 2+ rows, the body the notes as braille,
two dots across a cell and four down, the clip's pitches spread over
them), groups' lanes their tracks' clips as bars, bar lines, the cursor
(the selection's colour while the Arrangement has the keys), the ghost
of a clip dragged, the playhead line while playing; ▲ ▼ for more lanes;
Master under them. The devices moved under it at full width, below a
line naming the track (dragged to give either more rows; by default
three rows of knobs when there's room). The keys go to one part: Esc
or a click the Arrangement, Tab or a click the devices, F6 either. The
Arrangement's keys are Ableton's where a terminal allows (ctrl+D,
ctrl+E, ctrl+shift+M through kitty's report, ctrl+C / X / V, ctrl+G,
ctrl+R, ctrl+L, Del; ctrl+T for a MIDI track -- ctrl+shift+T is kitty's
new tab), the rest README.md lists. Space plays from the cursor (shift:
on from where it stopped). Also: `a` on a track without an instrument
offers the synth and the racks first (the track named after it while
it has its new name), and the browser loads onto the selected track
when it's an empty one; the notes off go to the track their on went to
(the selection's id kept: an undo or a delete no longer leaves the index
pointing past the end); a press during a drag ends it; the browser
shows home as ~.

**tools/screens.c** (`make screens`, build/bin/screens) and
**tools/screens.py** (REV's build in a worktree vs the checkout's,
diffed), ported: five cases (arrange, devices, roll, starter,
browser) in
a sandbox, the null driver, the text tier; stable run to run, styles
included.

**d3c, the piano roll**, after it in the same session (the clips had
no way to get notes but a `.utrk`'s). src/ui/roll.c (headless:
tests/roll_test.c, 41): the view (the clip across, its pitches centred;
a pitch a row, C3 = 60 as Ableton names it), what a cell hits (a
note's body, its first column trims, its last resizes), a selection of
flags kept in step with the notes, and the edits -- add, remove, move /
transpose (clamped as a block: 0..127, not before the clip's start),
resize, trim, velocity (set or by), duplicate after the span, quantize
on the song's grid -- each one touch of the clip's notes array (a data
step: undo whole), each keeping Ableton's rule for a pitch (the note
started inside is taken out, the one it starts inside shortened).
roll_view.c draws it where the devices are: the ruler in the song's
bars, a keyboard (C's named, the cursor's pitch, keys held lit), black
keys' rows shaded, notes in the track's colour by velocity, lit when
selected, dim past the clip's end (┃), the velocities as bars along
the bottom, the cursor, the playhead; a drag's ghost (moved, trimmed or
resized) until the release commits it. Enter or a double click on a
clip opens it (the cursor onto another clip follows while it's open);
shift+Tab switches the notes and the devices (Ableton's detail view:
the knobs' "previous" is ← alone now). Notes heard when made, moved by
pitch or pressed (a preview on the track, NOTE_MS long); ctrl+up /
down velocity steps join into one undo while they run.

**A review** (a second pass by a fresh agent, reading and a random
stress of every edit with undo / redo compared as text: ~190 seeds of
1500-3000 operations, no mismatch, nothing for ASan / UBSan) found the
model side sound and seven input bugs on the screen, all fixed: PgUp /
PgDn in the Arrangement turned the hidden focused knob (now: a page of
lanes); the devices' letters (x, b, g, a, 1-8, ...) acted on the hidden
chain while the notes showed (now: a message); a click no longer ended
a typing prompt (a rename could land on the track clicked); a clip
drag's release moved the clip at the cursor rather than the one taken;
an undo kept the roll's selection flags (by position) and a note drag;
the roll's cursor moved by the asked amount, not the clamped one (it
could go before the clip); a clip gone was kept as the roll's (a new
one at its address was taken for it).

**Checked**: make test (23 suites), SAN=1 (no leaks, the screen too:
the cases under an ASan build, quitting to LSan's exit), TSAN=1, clang;
boundary; the screen's cases, and by hand on the harness: groups
folding by key and click, a range by shift, the separator, the wheel and
ctrl+wheel, zoom from 1/32 to 4 bars, lanes 1-4 rows, a loop while
playing, the help, the picker's instruments, the browser's sample onto
a new track, every track deleted and a new one made, undo / redo of
all of it. A segfault found on the way (ctrl+C with an empty clipboard
freed NULL) is fixed in the model.

## Session 9 (2026-10-16): d3a, the project file and undo

The calls for d3 first (notes/daw.md "d3 planned"),
each the recommended option: the foundation first (d3a the project
file and undo, then d3b the Arrangement view, d3c the piano roll, d3d
audio clips, d3e `.dawproject` import); the project a JSON folder with
its samples copied in; undo as reversible commands; the Arrangement
view only (no Session view).

**Undo** (src/engine/edit.c, the engine's: pure model, no I/O): a
command is a list of steps, each with its inverse. Data steps: a region
touched before it changes (a device's parameters -- a rack's with
everything inside it, a macro moves them --, a mixer, a flag, a route,
a pointer), or an array of plain elements (a rack's mappings, the
learned controllers, a clip's notes), its bytes before and, at the
command's end, after; the unchanged ones dropped, an empty command not
kept. Structure steps: a device, a rack's chain, a track or a clip put
in or taken out, a device grouped into a rack -- the model got detach /
attach calls for them (model.c), and nothing taken out is freed while a
command can bring it back, so an undo puts back the same object (its
id: the engine keeps its instance) and later steps' pointers stay
valid. Who owns what is plain: an undone insert or an applied removal
holds its object and frees it when the command goes (a new edit drops
the redo side; past 500 the oldest goes). A command begun with the
merge key of the last one, over the same things, joins it: the screen
keys a knob's turns by the knob and a gesture count (a drag, a focus
move starts a new one), so one undo takes a whole drag back. A
cancelled command runs back (a load that failed half way leaves no
empty track now). The saved state is the top command's serial.

**The project file** (src/import/project.c): NAME/project.json and
NAME/samples/. Every device is written as its preset (preset.c's
writer and reader moved to devjson.c, with hooks: extra fields, paths
both ways, a callback per device built), plus a file id, its
sidechains' sources and a tracker voice's sample; the file numbers the
devices and tracks itself (1, 2, ...), so the same project writes the
same text whatever ids the process gave it -- the suites compare texts.
Tempo segments' rationals as decimal strings (exact past 2^53), notes
as [start, length, pitch, velocity]. Saving copies each single file
(a tracker voice's sample, a sampler's one file or pad) into samples/
once a save, a different file of the same name getting "-2"; SFZs and
sample folders are named by path, relative when inside the folder. A
missing sample or SFZ loads with a warning line: the voice silent, the
sampler on an empty keymap that keeps its source (saved again as it
was). Refused: not JSON, not a project, a newer version, a rate outside
8-768 kHz, a track whose group isn't one before it, a broken tempo map,
a device type unknown here. files.c: read whole, mkdir -p, written
whole then renamed, copied, compared (preset.c uses them too).

**The command line**: SONG is a project's folder (or its project.json)
or a .utrk everywhere; `ctui-daw save SONG FOLDER` converts.

**The screen**: every edit a command (knobs and mixers, bypass, mute /
solo, add / remove an effect, sidechains, grouping, macros, learn,
ranges, presets, the browser's loads); ctrl+Z undo, ctrl+shift+Z /
ctrl+Y redo ("Undid: Add EQ Eight"; the song installed again, the
selection kept where it still is); ctrl+S saves into the folder (the
first time it asks, offering ~/Music/ctui-daw/NAME), ctrl+shift+S into
another; `•` before the name on the transport bar while there are
unsaved changes; q / ctrl+Q with them asks once. Help has "The project".

**Checked**: tests/edit_test.c (29: each command undone gives back the
project's text to the byte, redone its after; a drag merged; a rack
removed with the mappings and controller onto it, back as itself; a
group, a pad, a track with its devices, a track out of the middle with
the groups' indices following, clips; everything undone and redone;
the limit, the saved state, a new edit dropping the redo side, a
cancel), tests/project_test.c (31: the goldens' text read back writes
the same text and renders the same bits; a folder saved, its samples
copied once, loaded, moved and loaded; everything the model has round
trip; the missing and the refused). make test, SAN=1 (no leaks), TSAN=1,
clang; the screen through ctui's C harness (a knob's three steps one
undo, redo, an effect added and undone, the quit asked, the save
prompt, the folder reopened and saved by ctrl+S); `ctui-daw render` of
the fixture song and of its saved folder byte-identical.

## Session 8 (2026-10-16): d2g, macros, MIDI learn, presets

The calls first (PLAN.md had them asked; notes/daw.md
"d2g planned" has them and the design): macros on racks only, presets
as JSON by parameter id, device and rack presets in the browser, MIDI
learn on any knob from CCs and notes.

**The model**: a rack's parameters are its selector and eight macros
(ids 2..9, 0..127, continuous); DAW_MACRO_MAP on the rack (macro,
target id, param, min, max), DAW_LEARN on the project (CC, 14-bit pair,
note; channel, target, min, max). daw_chain_group (Ableton's ctrl+G:
the device keeps its id, so its instance carries on),
daw_project_device / daw_rack_holds / daw_project_prune (mappings onto
removed devices dropped). Keymaps remember their source (SFZ, folder,
file, pad, a kit's pad by name) so a preset can load them again.

**control.c** (the engine's, pure): a mapping interpolates in the
target's normalized travel (a cutoff logarithmic, as its knob), min >
max inverts; daw_control_move moves the model and what a macro maps,
through inner racks' macros and onto its own selector; one macro a
parameter (a new mapping replaces it, and drops a learn on it); the
learned controllers' resolver (daw_learn_take: a CC, a 14-bit MSB / LSB
pair, a note toggling to whichever end it's further from).

**The plan** compiles both: racks (not instances) get their values in
a table by id, their mappings a range of a flat array whose targets are
instances or racks; daw_plan_param on a rack's macro fans out through a
work list (no recursion, bounded by the mappings), daw_plan_learn runs
the learned controllers; each instance keeps `live`, its last values on
the realtime side (a toggle flips from it). The engine runs live MIDI
through them first: a learned controller is its mapping's alone (the
synth's mod wheel no longer gets a learned CC 1), but a note's off goes
where its on went when the note was learned in between. The UI side
mirrors the same events into the model (daw_ui_learned over
daw_engine_midi_seen), so the model is what plays.

**Presets** (src/import/preset.c, ctui's JSON; the suites link ctui as
an archive now): a device's params by id (hidden ones -- a controller's
state -- left out), bypass, a sampler's keymap source, a rack's chains
(zones, mixers, choke, play note) and macros (targets by path from the
rack); floats as the shortest text that reads back to the same bits;
unknown ids skipped, a newer version refused, what fails leaves the
chain as it was. A kit's pads find their folder's keymaps in the
project, or load the folder once. Saved under
~/.local/share/ctui-daw/presets/<type>/ (written whole, then renamed).

**The screen** (src/ui/mapping.c headless, screen.c): `g` group, `1`-`8`
the knob onto its rack's macro (the innermost rack around it; a rack's
selector its own rack's, a rack's macro the next rack out; again: off;
a macro's first mapping turns the macro to where the knob is, so
nothing jumps), the knob tagged `M3` or `•` (learned); a macro-mapped
knob refuses to turn (the macro does); `l` learn mode (the value row
shows what each knob answers to, `--` none; Tab moves on, Del forgets,
Esc ends; a CC already learned isn't learned again per message); `r`
the range typed as "min .. max"; `w` a preset's name typed and saved;
the browser lists `.json` (◆) and a Presets place, Enter loads one onto
the focused device of its type, after it (an effect), or onto a track
of its own (an instrument). The help has a section for them.

Found on the way: daw_folder_load qsorted a NULL array for a folder
without audio (UBSan, from the preset suite's vanished kit).

Seen through ctui's C harness (the text fallback, 150 columns): a synth
grouped, its level on Macro 1 (102 of 127: where the knob was) and the
macro turned up taking it to 1.00, a range typed, learn mode's view, a
rack saved as "Bright Lead" and loaded from the browser onto a track.
MIDI learn itself has no MIDI under the null driver: the suites cover
it (control_test: plan and model to the same bits under rt_guard, the
engine's learned CC against a command), a real keyboard the rest.

tests/control_test.c (27), tests/preset_test.c (19), ui_test (153);
543 assertions across 20 suites, under SAN, TSAN, AVX2 and clang; the
goldens unmoved; make boundary.

## Session 7 (2026-10-16): d2f, the effects and sidechains

The calls (end of session 6): the channel strip first, the EQ
Ableton's EQ Eight, the reverb an FDN, a sidechain now through buses
close to VST3's. In that order, each tested before the next.

**c-µdsp first** (uncommitted there): eq.c (a band: Simper's SVF with
its outputs mixed into eight shapes, its curve, and a ramp moving g, k
and the mix a frame at a time -- retuning every 32 frames had zippered a
15 dB glide in 0.5 dB steps), dyn.c (a float log2 / exp2 of its own;
the compressor's and the gate's gain from a key; a lookahead brickwall
limiter whose gain is the window's held minimum, released, averaged
over the window: nothing past the ceiling), line.c (a fractional delay
line, Catmull-Rom), fdn.c (eight lines, Hadamard, damped, gains from the
decay, modulated reads, predelay, diffusers), shape.c's saturator curves
(soft, hard, fold, tube). Suites, ulp.c rows (bits everywhere; log2f /
exp2f within 3 ULPs), bench.c rows: a band 3.2 ns a frame, a 48 dB cut
13, the compressor 19, the limiter 6.5, the FDN 73 (0.35 % of a core).

**EQ Eight** (`daw.eq8`, eq8.c): eight bands of on / shape / freq /
gain / Q, scale (-100 % flips boosts into cuts) and output; at its
defaults the input passes to the bit (flat bands skipped); the curve
it draws (`daw_eq8_curve`) is what it measures. fx.h has what the
effects share: the glide, dB without libm, the control period counted
from the instance's start (the same bits at any block size).

**Buses** (device.h, VST3's IComponent / ProcessData, checked against
the SDK's headers): a type's inputs / outputs (DAW_BUS_INFO: main / aux,
channels, default-active), DAW_PROCESS's inputs / outputs (DAW_BUS: data,
channels, active, silence flags), every bus given a buffer whether
routed or not; the main ones are `io`, in place, so the built-in devices
didn't change. activateBus becomes a flag riding with each block. The
model: DAW_ROUTE (a track by id, post FX or post mixer) per input bus.
The plan builds every tapped track ahead of everything, into buffers of
its own that live through the process, in dependency order (a group
keyed from its child fine, a track keyed from itself or its group a
build error), and sums those buffers where the tracks sit; a muted
track still keys post FX (Ableton's ghost kick), silent post mixer.
plan_test: a source after its device the same block, chains of keys
through a rack, loops refused.

**Dynamics** (dynamics.c): Compressor (threshold, ratio to infinity,
attack, release, knee, peak / RMS, makeup, dry / wet, lookahead 0 / 1 /
10 ms as latency), Gate (threshold, return, attack, hold, release,
floor), both with a sidechain bus -- the key through its own high or
low pass and gain, `listen` -- and Limiter (gain, ceiling, release,
lookahead 1.5 / 3 / 6 ms). `daw_dynamics_reduction` for a meter.

**Delay, Chorus, Saturator, Reverb** (effects.c): the delay synced or in
ms, linked, ping-pong, a band in its feedback, its times gliding (the
repeats bend like tape); chorus / ensemble / vibrato; the four curves
with a DC filter after; the FDN with low and high cut on the wet. The
tracker's udsp.delay and udsp.clip keep working, shown as "Simple
Delay" and "Soft Clip".

**The screen**: `a` (the keyboard off) opens a picker of the effects and
puts one after the focused knob's device (in its chain, a rack's
shown one too), `x` removes it, `k` steps its sidechain through the
tracks (a source that would loop is skipped), shift+K post FX / post
mixer; the source in the panel's title ("Compressor ← Layers"). The
model got daw_chain_insert / remove and daw_project_find. Seen through
ctui's C harness (250 columns: the picker, the inserted compressor,
its source, removal, the help).

tests/fx_test.c (43: each device against known values, glides without
steps, lookahead's latency, a sidechain keying, three render hashes
the same at blocks of 1024 / 333 / 7), plan_test, ui_test; every suite
under SAN, TSAN, AVX2 and clang (the hashes hold); make boundary.

## Session 6 (2026-10-16): d2e, the sampler and the drum rack

The calls first (notes/daw.md "d2e planned"): SFZ and
folders, streaming now, lifted decoders, a browser pane. Then six
steps, each tested before the next.

**e1, decoders.** A sibling music player's lifted into src/io/decode/
(its MUS_DECODER vtable, WAV / AIFF / PCM, libFLAC, minimp3, its Ogg
decoder compiled in rather than a plugin), its names and style kept; plus WAV's `smpl`
chunk (root, fine tune, the first loop) and Ogg Vorbis inside a RIFF
WAVE (tags 0x674f-0x6771: FL Studio's packs hold a plain Ogg stream in
the data chunk, read through the Ogg decoder over that byte range).
src/io/audio.c on top (open / read / seek, a head or the whole);
daw_wav_load goes through it (the .utrk goldens unchanged, same bits as
libsndfile's), libsndfile stays for writing. tests/audio_test.c.

**e2, c-µdsp** (uncommitted there): a cubic (Hermite) resampler over a
caller's window at a fractional Q32 step (-87 dB off a sine where
linear is -52; ~3.4 ns a frame) and YIN (udsp_yin, udsp_yin_note) --
both with tests, ulp.c rows (resample bits-identical on every build;
YIN 0.4 ULP of a double reference: its sums in vector lanes) and bench
rows.

**e3, `daw.sampler`** (sampler_device.c): a keymap of regions as its
data (model.h's DAW_KEYMAP, DAW_REGION: SFZ's model), voices with
stealing, the window copied per control period (loops unrolled on the
way) and resampled, the ZDF filter, the amp envelope, velocity's
square, round robins (sfizz's per-region counters), random layers from
a seeded PRNG, release triggers, off_by chokes; the same bits at any
block size, gcc / clang / AVX2 (a hash pinned). The control-rate ramps
moved to engine/cr.h, shared with the synth (its hash unchanged).
DAW_DEVICE.sample became `data`. The SFZ parser (sfz.c: levels as
opcode lists applied in order at each region, #define, #include,
comments) and the folder mapper (folder.c: names to tokens; an
instrument's roots from smpl -- distrusted when every file says the
same, FL's default 60 -- else YIN per file, the names keeping it honest:
numbered files step by YIN's median step, a slip goes to the octave it
expects; a kit's pads on GM's notes by name and rank, numbers as
layers when nothing else tells files apart). Checked on local FL
packs: the 88-key pianos A0-C8, the basses in thirds, the choirs on
their smpl roots, the HQ kits on GM's notes. `ctui-daw map`. A libFuzzer
harness (make fuzz-sfz) found two real bugs in its first minutes: a \v
in a value hung the scanner, and a file including itself a few times
blew up as k^8 (a cap of 256 includes now); both have tests. tests/
sfz_test.c, folder_test.c, sampler_test.c.

**e4, streaming** (engine/stream.h, io/streamer.c): slots and rings,
memory and atomics (FREE -> CLAIMED -> RELEASED -> FREE), a voice
claiming one past its sample's head at its note on, the reader filling
it (a thread live, a pump between the offline render's blocks); the
setup's new `host` (DAW_HOST, VST3's IHostApplication) carries the
slots; devices got `fini` (VST3's terminate) so a dropped instance lets
its slots go. A streamed render is the same bits as the whole sample,
offline and live with the thread (tests/stream_test.c, TSAN clean).
Samples keep DAW_SAMPLE_HEAD (65536) frames; a looped file is read
whole.

**e5, the drum rack** (daw.drum_rack): chains with a play note and a
choke group (model.h), the plan remapping notes and choking a group's
other pads (DAW_NOTE_CHOKE, which the synth, utrk.voice and the sampler
take), zones inside a pad matched against the note it plays;
daw_folder_add_device puts a kit's rack (hats one choke group) or an
instrument's sampler on a chain. tests/drum_test.c.

**e6, the screen**: the browser pane (ctrl+B; src/ui/browser.c, no
ctui, in ui_test: places, listings, the cursor, up to where it came
from), loads (a file onto the picked pad or as a sampler track, an SFZ,
a folder with shift+Enter), the preview (an engine command playing a
file beside the song, handed back and freed as songs are; engine_test),
the drum rack's pad grid (layout.c: 4 wide, the lowest at the bottom,
hits by note; a click shows and plays a pad, an empty one is picked for
the next sample), places from the config, the help's browser section;
the streamer started with the screen. Seen through ctui's C harness on
a scratch library (the HQ Funk kit, a bass).

Every suite under SAN, TSAN, AVX2 and clang; make boundary.

## Session 5 (2026-10-16): the keys' help

A sibling music player's `?` (its keyhelp through its modal): a popup over
the screen listing the keys by section -- transport, the computer
keyboard, knobs, tracks and devices, the letters with the keyboard
off, the window -- in two columns when one is too tall, scrolled by the
arrows / PgUp / PgDn / Home / End / Space / the wheel when even two
are ("↑↓ more"), closed by `?`, Esc or a click; nothing under it takes
keys or clicks meanwhile (key releases still end held notes). Its logic
is src/ui/help.c (no ctui, in ui_test: the lines, where the second
column starts -- the header evening the two best -- the box for a
window, the scroll's range); screen.c draws it last, over the knobs'
pictures (their placeholder cells overwritten). The bottom row shrank
to the keyboard's keys and "? help". That player's modal wasn't promoted
to ctui: it's built around its CTUI_MENU proxy, its keymap and the
look's dialog frame under kitty, and that player pins an older ctui; this
one is ~90 lines of drawing in the screen's own text style. Checked
through ctui's C harness (text: 120x30 two columns, 76x24 one,
scrolled; kitty's encoded `?` and Esc).

## Session 4 (2026-10-16): d2d, the synth

**c-µdsp first** (its DESIGN.md, bench/README.md; uncommitted there
until asked): `udsp_exp2` (a Taylor series and ldexp: 1e-13 of libm,
the same bits in every libc) and `udsp_note_inc` (a fractional note's
phase increment, any range); `udsp_osc_render_pm` (phase modulation:
FM, the vector path the scalar's bits, pm 0 the plain render's);
`UDSP_LFO` (six shapes, sample and hold); `UDSP_ADSR` (a linear attack,
exponential decay and release reaching -80 dB in their times, gates
from wherever the value is); `UDSP_ZDF` (Simper's trapezoidal SVF,
mono, its tan the oscillator's sine over its cosine: stable to 0.49 of
the rate swept every 16 frames at full resonance). Known values in
their suites, a bits row each in ulp.c, timings in bench.c; `make
test-variants` and `bench/ulp.py` clean (the same bits everywhere but
the FMA-contracted builds, like every kernel there).

**The ABI** (device.h): a parameter's `group` and `short_name` (VST3's
unitId and shortTitle) and the type's `groups`; `midi_param()`
(VST3's IMidiMapping: a CC, `DAW_CTL_PRESSURE` or `DAW_CTL_BEND` -> a
parameter). The engine turns a live controller into those parameters'
changes for the MIDI track's instruments (`daw_plan_controller`), so
bend, the mod wheel and pressure need nothing new in the event list. The
built-in types moved to designated initializers.

**The synth** (`daw.synth`, synth.c, 52 parameters in ten groups, three
of them hidden: the controllers). A voice: osc 1 (a 2-op FM carrier:
a sine modulator at 0.5-8x its pitch, index up to 8 rad) and osc 2
(coarse, fine) mixed into the ZDF filter (its envelope +-60 semitones,
key tracking) and the amp envelope (velocity). Poly up to 16 (the same
key's voice, a free one, the quietest released, the oldest held); mono
(retriggers, back to the key still down) and legato (a key overlapping
the held one glides there without retriggering; one that doesn't starts
afresh); glide in constant time from the last note. Two global LFOs (free, or synced: a division at
the tempo, starting on the grid where the transport starts or jumps;
retrigger on a note). A matrix of four slots. The continuous parameters glide over
20 ms (c-µdsp's smoother), the sustain levels into held voices too.

The control rate (32 frames) is counted from the instance's start, not
from a process() call, and the gains ramp anchored to that grid
(`RAMP`): a render is the **same bits at any block size** (1024, 256,
37, 1 checked) -- so the engine's live cycles and the offline render
agree -- and on every build (gcc / clang, SSE2 / AVX2, the scalar
c-µdsp: one hash pinned in the suite). No libm while it plays.

`tests/synth_test.c` (26): pitch to 0.1 cent, osc 2's octave and cents,
bend up and down, the voice count with stealing and a restrike, a
released voice taken first, silence to the bit after the release, mono
back to the held key, mono's retrigger vs legato's none, a legato glide,
FM's sidebands at Bessel's values (index 2.4, folded at ratio 1: 0.43,
0.72, 0.37 at f, 2f, 3f), the filter's cut and its envelope, a synced
square LFO gating the amp on the beat's grid, the block sizes and hash,
and bend + the mod wheel through the engine's live MIDI under rt_guard.
SAN, TSAN, AVX2 and clang clean. 16 voices with FM and both oscillators:
~1 % of a core (12-15 ns a voice-sample).

**The screen**: a type's groups each start a column, named in the
panel's bottom border; knobs show the short names; three knob rows when
the area is tall enough (two before), so a matrix slot reads down a
column (source, target, amount). The starter project's synth track is
the synth into a delay. Seen through the C harness (text fallback).

Played live ("a lot of fun with the classic dual sine FM
sound"), commit asked for; c-µdsp d1140c3, `vendor/c-µdsp` bumped to
it. Next noted: a help menu.

## Session 3 (2026-10-16): d2b, the screen; d2c, MIDI in

**ctui first** (its own commits, notes/daw.md "d2b built"):
`CTUI_LOOK_CTL_KNOB` -- the pick of three, a raised cap with a
pointer in a 270-degree groove lit in the accent (from the left end, or
from the top for a parameter around 0: a pan) -- and the slider drawn
upright when taller than wide (a fader); kitty's key events,
`ctui_kitty_keys_enable_events()`: releases as `CTUI_KEYRELEASE_EVENT`
(a type of its own, so nothing that only knows presses takes one for a
press), repeats flagged, and `base`, the key's place on a US layout
(kitty's base layout key). On a German keyboard, by place, the
QWERTZ Y plays where Ableton's Z is.

**The screen** (`src/ui/`): the logic without ctui -- `keys.c` (Ableton's
computer keyboard: the home row white from A = C, the row above black,
Z X C V octave and velocity; a key remembers the note it started, so an
octave change mid-note still ends it) and `layout.c` (a chain's panels:
devices side by side, 8 x 4 knob slots in up to two rows; a rack its
chain list and own knobs, the shown chain's devices inside its frame,
recursively; the track's mixer after them; hits; drags of 200 px a
travel, steps of 1 %) -- and `screen/screen.c`, ctui's: one widget, the
transport bar, the track list with meters (the look's METER), the
chain, a piano strip, a help line. Knob moves go to the model and
`daw_engine_param` (gliding); bypass, mute, solo, a mixer and a rack's
selector install a new song (applied at build). The driver holds the
small quantum while the keyboard is on or the transport plays. Without
releases (not kitty) a note lasts 300 ms; the first release seen turns
that off. The look is ctui-daw's config's, else the desktop
shell's (nt-dark, the purple accent), else nt-dark.

Checked in kitty in a headless sway (screenshots): the knobs, a rack's
chain picked by a click, drags (a cutoff 1.2 -> 12.1 kHz on 68 px, the
fader to -29 dB), a double click back to the default, a held key lit
for its whole hold and dark on release through the compositor's
virtual keyboard (a virtual keyboard tool got `down:` / `up:` for it), the
binary under ASan through all of it and a ctrl+Q quit (no reports).
`tests/ui_test.c` (45). The old Python pty harness can't follow ctui's
flush since s2 (relative moves, REP); the C harness can (a screens case
is open).

**d2c, MIDI in**, the same session (a test MIDI keyboard plugged
in for it, seen on the real graph read-only: the ALSA sequencer bridge's
port, "8 bit raw midi", physical). `src/engine/midi.c` decodes MIDI 1.0
bytes (running status across buffers, real-time bytes inside a message,
SysEx skipped, velocity 0 an off) and UMP (MIDI 1.0's type 2, MIDI
2.0's type 4 with 16-bit velocities and 32-bit controllers; velocity 0
a soft on there). The engine takes a cycle's events on the realtime side
(`daw_engine_midi`, before `daw_engine_process`) and plays them at their
frames, cutting its blocks there as it does for the score; notes go to
the MIDI track (`daw_engine_midi_track`, the screen's selected one), a
note's off to the track its on went to, CC 64 holds offs, CC 120 / 123
end the live notes; everything played goes back to the UI through a
ring (`daw_engine_midi_seen`). `tests/live_test.c`: a live note at frame
100 renders the same bits as the note sent as a command at a cycle cut
at 100; the pedal, CC 123 and a note off after a track switch the same
way; under rt_guard. The driver: pw.c now has a context and core of its
own (for a registry), and `src/io/pw_midi.c` a pw_filter with a UMP
input port, always processed, linking itself to every MIDI output port
of a Midi/Bridge node or a physical one (not Midi Through) through the
link factory, the links dropped with their sources; its process decodes
into a ring the stream's next cycle takes, at the same offsets.
`make test-pw`: a keyboard of the test's own (a Midi/Bridge filter with
a raw-MIDI port, a note at frame 17) found, linked, its note in our
cycle at frame 17, gone when it closes; under ASan and TSan too. On the
real graph, a silent probe (zeros at the idle quantum): linked from
"Midi-Bridge:<keyboard>: MIDI 1 (capture)", cycles running, the link
gone with it; Bluetooth MIDI's own endpoint (`bluez_midi.server`, port
"out", physical) is linked too but never named. The screen names the
keyboard on the transport bar, flashes with its events (the last note
or CC), lights its notes on the strip.

## Session 2 (2026-10-15): d1

**The tempo map** (tempo.c): segments, each an exact rational from its
start tick, its frame where the one before reaches it; a meter per
segment (the metronome's accent), bar.beat.tick both ways. One segment
at 0 is d0's tempo frame for frame (the goldens didn't move).

**Scores and kept instances.** render.c's event list became
`DAW_SCORE` (score.c), shared by the offline render and the engine.
Tracks and devices got ids (unique in the process); a plan built from
the one before it takes over every instance whose device is still there
(same id, type and sample) without touching it -- the realtime thread
may be in its process() -- and queues the parameters that changed, set
by daw_plan_start() on the realtime thread at the switch. A plan frees
only what no later plan took; a failed build gives everything back.
OP_METER ops (after each track's fader and pan, and the master) sum
peaks and squares into the plan.

**The engine** (engine.c): a song (plan, score, held notes) is built
on the UI side and handed over through an SPSC command ring
(ring.c); the realtime side switches at the cycle's start, carries the
held notes over by track id, keeps the playhead on its beat if the tempo
changed, and hands the old song back through a second ring -- only
after it's done reading it: TSan caught the first version handing it
back before the tempo comparison (a use-after-free waiting to happen).
The transport: play, stop (held notes off), locate, a loop (cut at its
end frame), a metronome (a 1.5 / 1 kHz sine burst falling to nothing in
30 ms, on the tempo map's beats). Blocks are cut at notes, the loop's
end and the clicks. Meters: peak (falling 20 dB in 1.5 s) and RMS
(~300 ms) per track in relaxed atomics; the state (playhead, song,
xruns, load) in a seqlock, Boehm's fence-free form (release stores,
acquire loads: what TSan can follow).

**Drivers** (src/io/): an interface (a thread calls process for every
cycle, with the cycle before's load and xruns), the null driver (paced
by clock_nanosleep) and PipeWire's (pw.c: a playback pw_stream,
interleaved float stereo, RT_PROCESS on PipeWire's data thread;
node.latency is the quantum asked while active and 1024 when idle;
FTZ / DAZ on the thread). On a PipeWire of its own (tools/pw-private.sh,
a sibling project's script: a dummy driver and a null sink) the graph runs at
1024 idle, 256 once active, 1024 again after: the latency handover
works.

It was a pw_filter first (notes/daw.md "I/O"'s pick), and the
first live `play` was silent with only `q` answering: on the real graph
nothing linked the node, so it never ran a cycle (the other keys are
commands the engine takes in its cycle). WirePlumber handles every
Stream/* node as an adapter and wants a node-level format, which a
filter's DSP ports don't have -- its log: "no usable format found for
node N". The private PipeWire's script links ports itself, so the test
couldn't see it. A pw_stream is linked (checked on the real graph with a
probe writing zeros: linked to the default sink, 256 frames a cycle);
same-cycle capture for recording (d4) reopens the filter question: a
filter linking its own ports, JACK-style.

**`ctui-daw play SONG.utrk`**: the keys (space, 0, `,` `.`, l, m, q) and
a status line (bar.beat.tick, time, quantum, load, xruns, the master's
peaks). The fixture plays at a 128-frame quantum with the load under
0.5 %.

**d2a, the parameters and a VST-shaped ABI** (after the calls:
the screen early, own code only, the synth first, "keep the core API
close to VST"). device.h maps VST3's processor: setupProcessing ->
DAW_SETUP for size() / init(), process(ProcessData) -> process(DAW_PROCESS)
with the notes (IEventList) and parameter changes (IParameterChanges)
each at its frame offset and the transport (ProcessContext: frame,
beat, bpm, meter), getLatencySamples / getTailSamples -> latency() /
tail(). set_param() became the UI side's, before an instance plays;
note() is gone. Values stay plain inside (Hz, ms), VST's normalized
0..1 only at the edge (param.c: linear / log / int / toggle / list
scales, text both ways -- "1.20 kHz", "1.50 s", "-6.0 dB", a list's
label -- and parsing "1.2k", "2 s", "high"). Every parameter has a
stable id. daw_process_split() cuts a block at its events for devices
that want them on their frames; the built-ins use it. The plan keeps a
note queue and a parameter queue per instance (filled on the realtime
thread; the pending changes of a kept instance go in at offset 0),
daw_plan_param() finds an instance by device id (a binary search over
an index each plan now keeps, which also replaced the build's own) and
daw_engine_param() sends a knob's move without a new song (and marks
the latest plan's copy, so the next song doesn't send it again).
Smoothing is the devices' own, over c-µdsp's new smooth.h (a glide of
a fixed 20 ms whatever the distance, landing on the target exactly):
utrk.gain per sample, the filter's cutoff / resonance, the delay's
feedback / mix and the drive retuned every 32 frames while they glide;
a settled device takes its d0 path, so the goldens didn't move by a
bit. Tests: param 21 (scales, text, the split's order, a level glided to
0 live in 20 ms with no new song, the transport after a tempo change).

**Checks.** The engine plays both goldens bit for bit at 256 frames a
cycle, and at 333 with the same project installed again every 7th
cycle (instances and held notes carried over: still every sample).
tests/rt_guard.c wraps malloc / calloc / realloc / free /
aligned_alloc / posix_memalign / pthread_mutex_lock for every suite
(-Wl,--wrap), counted while a thread is guarded; the realtime paths run
guarded: zero violations. (The flag had to be volatile: gcc dropped the
store around a malloc, which it assumes reads no globals -- the guard's
own test caught that.) A threaded test runs the engine on the null
driver while the UI thread installs 60 edits and moves the transport:
clean under TSan, six runs out of six. Suites: driver 5 (+5 under
test-pw), engine 30, plan 21, tempo 21, utrk 26, in the default, SAN,
TSAN, clang, AVX2 (gcc and clang) and UDSP_SCALAR builds.

## Session 1 (2026-10-14): d0

The calls before it (notes/daw.md "The calls (session
1)"): resampling / stretch / sounds our own code, on c-µdsp's vector
work; ctui-daw the Linux version and a sibling project's DAW study; the
DSP blocks in c-µdsp; Ableton's groups and racks in the model from the
start.

**c-µdsp's synthesis half** (c-µdsp 427f161): utone's oscillator
(sine, PolyBLEP saw / square, naive triangle, noise; a 32-bit phase
accumulator), utracker's sampler voice (Q32 position, linear
interpolation), its note ramp, Chamberlin SVF, delay (the caller's ring,
no static pool), soft clip and gain / pan; exact equal temperament in
integers. State in caller-owned structs. The oscillators vectorised over
`phase + k * inc` (uint32 lanes), elementwise kernels too, every
vector loop the same bits as its scalar tail. Bench (5800X, ns per 2048
samples, plain C -> gcc AVX2 -> clang AVX2): sine 3926 -> 1010 -> 795,
triangle 1430 -> 279 -> 249, mix_add 456 -> 64; the SVF is the slow
one at 4.7 ns a sample (serial, clamps), for d2's voices-in-lanes.

**The engine** (src/engine/, ~1400 lines): the model (tracks, groups,
chains, devices, racks, clips, notes, samples); the device ABI (size /
init / set_param / note / process over engine-allocated state); the
built-in devices (utrk.voice, utrk.gain, udsp.svf, udsp.delay,
udsp.clip, the two rack kinds); the plan (the tree compiled to CLEAR /
COPY / DEVICE / MIX / SCALE ops over a stack of buffers, note targets
with their zones ANDed through nested racks, mute / solo / selector
applied at build: what isn't heard isn't in the plan); the tempo as
frames-per-tick num / den with floor(tick * num / den) in 128 bits; the
offline render cutting blocks at events (offs before ons).

**The utracker import**: lanes -> MIDI tracks with a utrk.voice and
their fx slots as devices (params converted with utracker's own float
expressions: `700 * 0.001f` isn't `0.7f`), notes to the lane's next
event, one clip per lane, and the tempo kept as utracker's Q16:
num = frames_per_tick_q16, den = 65536 * (960 / ticks_per_beat), so a
tick fires on the frame tracker_core fires it. Automation warned about.

**The golden**: utracker's verify_utracker_export.py checks tracker_core's
export against a numpy reference renderer to the bit; that reference is
copied into tools/utrk_golden.py and renders the same fixture (two
samples and a triangle, 128 BPM at 24 ticks: 937.5 frames a tick,
events off the row grid; and a hot one with 6.7 % of samples clipped).
ctui-daw's render matched **all 276000 samples of both on the first
run**, and does under gcc / clang, SSE2 / AVX2, UDSP_SCALAR and ASan,
at any block size (1, 37, 4096 frames). The control (a lane muted)
differs in ~50 % of samples.

Tests: tempo 8, plan 21 (groups nesting, sums, mute / solo incl.
inside groups, key / velocity zones, the selector, chain solo, effect
racks, nested racks, pan, bypass), utrk 26 (round trip of song.c,
import shape, effects, the goldens). utracker's song.c had a ternary with
identical branches (`-Wduplicated-branches`), simplified in the copy.
