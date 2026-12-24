# VST3 plugins

ctui-daw hosts VST3 only. Each plugin instance runs in a helper process of its own,
so a crash takes down that plugin and not the program.

## Where plugins are searched

| Order | Folder |
| --- | --- |
| 1 | `~/.vst3` |
| 2 | `/usr/lib/vst3` |
| 3 | `/usr/local/lib/vst3` |
| 4 | a wine prefix's `drive_c/Program Files/Common Files/VST3`, if there's a prefix |

`VST3_PATH` (colon-separated) replaces the first three; the wine folder still
follows. Folders are searched four levels deep. Anything named `.vst3` counts, a
bundle or a bare module.

On Windows the folders are `%LOCALAPPDATA%\Programs\Common\VST3` and
`%COMMONPROGRAMFILES%\VST3`, and `VST3_PATH` is separated by semicolons.

`ctui-daw plugins` lists what's there.

## The helper

`ctui-daw-vst3` is found beside `ctui-daw`, then in `../lib/ctui-daw/`, or from
`CTUI_DAW_VST3` (on Windows `ctui-daw-vst3.exe`). Without it there's no plugin hosting. It's the only code that
includes VST3's headers or loads a plugin.

Each instance is a `ctui-daw-vst3 host` process, sharing a memory block with the
program. A block is handed over synchronously, so hosting adds no latency.

- **Live**, a block the plugin misses by the block's length goes without it: an
  effect passes its input, an instrument is silent. The next block waits for the
  late answer first.
- **Offline** (render, export, freeze), it waits, so renders are the same every
  time. After 30 s on one block the helper is killed and the render goes on without
  it.

## Scanning and the cache

Each bundle is scanned by the helper in a process of its own, so a plugin crashing
or hanging at load fails only its own scan: it's killed after 20 s without a word.
The results, failures included, are cached in `$CACHE/vst3.json` (see
[config.md](config.md)) by the module's time and size, until the module changes.

At start the cache's plugins are known at once, so a project naming them loads.
On the screen the rest are scanned behind while it runs. `ctui-daw plugins
--rescan` deletes the cache and scans everything.

## In a project

A scanned class is a device, `vst3.CID`. The browser's Plugins place lists them
by Instruments / Effects / MIDI Effects and vendor; Enter puts one on. A plugin just added keeps
its own patch.

The panel's knobs are the parameters picked, in the order picked: all of them for
a plugin of 32 or fewer until it's configured, none for a bigger one. `c` (with the
keyboard off) opens the list of every parameter.

Parameters that VST3's `IMidiMapping` stands in for MIDI controllers are never sent
as values. Live MIDI reaches them instead: CCs, the mod wheel, channel pressure and
pitch bend. `ctui-daw plugins` lists what each maps.

## MIDI to a plugin

Besides its notes, an instrument plugin is sent:

- **Controllers** (a clip's lanes, a controller's CCs, pitch bend and channel
  pressure) as the parameters its `IMidiMapping` names for them, on channel 1.
  RPNs, NRPNs and 14-bit CCs don't reach it.
- **Poly pressure** as VST3's poly pressure events.
- **SysEx** (a clip's, one played in) as VST3's SysEx data events, the bytes
  between `F0` and `F7`, the way JUCE's plugins take them.
- **Program changes** as its program parameter (the one VST3 marks as the
  program change), the program's number its value; the bank is not sent. A
  plugin without one keeps its patch.

## Note expressions

A note's [expressions](manual.md#a-notes-expressions) (its pitch, pressure and
timbre curves, drawn or played from an MPE controller) reach an instrument plugin
in one of two ways. The helper asks the plugin which one when it loads it.

- **VST3 note expressions**, for a plugin that lists them: the pitch goes as
  what the plugin maps a finger's sideways movement to (else tuning, 120
  semitones either way), the timbre as its up-down movement's (else
  brightness), the pressure as its pressure's, else as poly pressure. Each note
  is sent with an id of its own.
- **MPE over MIDI channels**, for a plugin that lists none but maps pitch bend
  on each of the channels 2 to 16 to a parameter of its own, as JUCE's plugins
  do: a note with expressions goes on a channel of its own, its pitch as that
  channel's bend (48 semitones either way: set the plugin's MPE bend range to
  48), its pressure as its aftertouch and its timbre as its CC 74. Notes
  without expressions stay on channel 1, as before. The plugin's own MPE
  setting has to be on.

A plugin that does neither gets the notes alone.

## MIDI effect plugins

A plugin with a MIDI input and output and no audio output (an arpeggiator, a
chord or scale plugin) is a MIDI effect: the Plugins place lists it under MIDI
Effects, and it goes on a MIDI track with the built-in ones. The notes it sends
go on to the devices after it, as a built-in MIDI effect's do: the instrument
after it plays them, and a MIDI Out after it sends them to a hardware synth.
Only its notes are passed on, not its controllers. While it's loading, or if it
stops answering, the notes it's given pass through and the ones it was holding
end.

## Editors

`e` on a plugin's knob, or a click on the ⧉ at its panel's top edge, opens the
plugin's own window. `e` again or the window's close button closes it.

The window is an X11 one of the helper's, through XWayland on Wayland. It needs an
X display (`DISPLAY`). A plugin without an X11 view has no editor here. Windows
plugins under wine have no editor.

On Windows it's a window of the helper's too, apart from the program's own: it can
end up behind it, and has a taskbar button to bring it back.

What's moved in the editor comes back as a knob would: into the project, one undo
step per gesture, recorded to automation while armed. A preset the plugin loads
itself is read back as one undo step.

`ctui-daw plugins --editor NAME [SECONDS]` opens one on its own.

## State

A plugin's state is VST3's component and controller state together. It's taken from
the live instance before a save, a preset, an export, and before an instance goes,
so that an undo brings a removed device back as it was.

- In a project: `plugins/HASH.vst3state`, named by its bytes. Files no longer named
  go at the next save.
- In a preset or an autosave: inline, as base64.

Its picked knobs are saved too. A `.dawproject`'s `.vstpreset` is read for its state.

## When a plugin crashes

The panel's top edge shows the plugin's latency, or one of:

| Shown | Meaning |
| --- | --- |
| `loading…` | its helper is still loading it; unheard until then |
| `✕ crashed · C restarts` | the helper's gone |
| `✕ didn't load · C retries` | it failed to load |

Until restarted it stays that way: an effect passes its input, an instrument is
silent. `shift+C` with the keyboard off, or a click there, starts it again from the
state it last gave. That isn't an edit. On the command line, a plugin that won't
load plays through and says so on stderr.

## When a plugin is missing

A project naming a plugin that isn't installed loads with a warning and keeps it
as a placeholder, shown as "NAME (vst3, missing)", with its state, its parameters'
automation and its place in the chain. Audio passes through a placeholder effect;
a placeholder instrument is silent. It's saved back as it was.

Once the plugin is installed, it's played: opening the project plays every
placeholder whose VST3 is here, from its state. One the scan behind finds later is
loaded too, while nothing has been edited yet.

The same placeholders hold plugins of the formats that aren't hosted (CLAP, VST2,
AU, another DAW's built-ins) from an import. Those stay placeholders.

## Windows VST3s under wine

A bundle holding a Windows module (`Contents/x86_64-win/NAME.vst3`, or a bare PE
`.vst3`) is scanned and hosted by `ctui-daw-vst3.exe` under wine, on the same
bridge. Set up:

1. Build the Windows helper, which needs mingw (`x86_64-w64-mingw32-gcc`):
   `make winhost`. It lands beside `ctui-daw`, and `make install` installs it if
   it's there.

2. Make a prefix for it. The default is `~/.cache/ctui-daw/winhost`, used when it
   has a `drive_c`:

   ```sh
   export WINEPREFIX=~/.cache/ctui-daw/winhost
   WINEDLLOVERRIDES=mscoree,mshtml= wineboot -i
   ```

   For any other prefix, set `CTUI_DAW_WINE=/path/to/prefix`.

3. Install the plugins into that prefix, so that they land in `Program Files/Common
   Files/VST3`. A plugin's installer, licence and sign-in are yours to run.

4. `ctui-daw plugins` lists them.

ctui-daw runs the helper with `WINEPREFIX` set, `WINEDLLOVERRIDES=mscoree,mshtml=`
so that Mono and Gecko never prompt, and `WINEDEBUG=-all` unless you set it.

Helpers under wine get an X display of their own, never the desktop's:
`CTUI_DAW_WINE_DISPLAY`, else an Xvfb that ctui-daw starts the first time one is
wanted and stops at exit. So install Xvfb: some plugins die loading without a
display, and a load failing that way says so. `CTUI_DAW_WINE=off` turns all of this
off.
