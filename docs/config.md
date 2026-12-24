# Configuration

Everything here is optional: ctui-daw runs with no config file.

## config.json

`$XDG_CONFIG_HOME/ctui-daw/config.json`, else `~/.config/ctui-daw/config.json`.
It's read when the program starts. File → Settings... in the screen writes it: only
the changed key's text, the comments and the rest of the file kept, the file before
the change kept as `config.json.bak` ([manual.md](manual.md#settings)). A file
that doesn't parse isn't written.

| Key | Type | Default | Meaning |
| --- | --- | --- | --- |
| `projects` | string | `~/Music/ctui-daw` | the projects folder. `~` is home |
| `threads` | number | 0 | threads for renders, exports, freezes, bounces and live play. 0 is one per physical core, 1 is a single thread, and more than twice the physical cores counts as that. Live, this is a limit: the count follows the load |
| `ahead` | number | 50 | ms that tracks which can are rendered ahead of the realtime cycle, at most 200. 0 is off |
| `autosave` | number | 60 | seconds between autosaves of unsaved changes. 0 is off |
| `record_offset_ms` | number | 0 | added to the recording latency; `ctui-daw latency` prints the value |
| `sysex_gap_ms` | number | 20 | ms between two SysEx messages sent from a `.syx` (the librarian's box starts there; `ctui-daw sysex send` too) |
| `browser` | object | none | `{"places": [{"name": "...", "path": "..."}]}`, extra places in the browser. `~` is home; without a name, the folder's. At most 16 places in all |
| `theme` | string | `default` | a theme: the look and the DAW's own colours ([Themes](#themes)) |
| `look` | string or object | see below | how the panels are drawn, over the theme's |
| `driver` | string | `pipewire` | the audio driver the screen starts with: `pipewire` or `null` (Windows: `wasapi`, its default, `wasapi-exclusive` or `null`). `--driver` overrides it |
| `quantum` | number | 256 | frames a cycle the screen asks for, 16 to 8192. `--quantum` overrides it |
| `window` | true / false | false | start in a window of its own, as `-w`. `--terminal` overrides it |
| `desktop_scaling` | true / false | true | in a window of its own (`-w`), the text at the desktop's scale for the screen; false draws it at 100 %, more of it fitting. View → Desktop scaling changes it for the session |
| `keys` | object | none | the global commands' keys: `{"save": ["ctrl+w"], "play": "space", "metronome": []}`, a key or a list of up to 3 (none: the command has no key). A key is written as the help writes it, case aside: `ctrl+shift+s`, `alt+=`, `shift+f9`, `T` (shift+t), `?`; names `space`, `tab`, `enter`, `esc`, `del`, `backspace`, `home`, `end`, `pgup`, `pgdn`, `up`, `down`, `left`, `right`, `f1` to `f12`. The commands and their defaults: [keys.md](keys.md#the-commands-configjson-rebinds). An unknown command or a key that isn't one is said at the start and skipped |

```json
{
  "projects": "~/Music/ctui-daw",
  "threads": 0,
  "autosave": 120,
  "look": "win95",
  "browser": {"places": [{"name": "Samples", "path": "~/Samples"}]}
}
```

### Shared with the desktop shell

The desktop shell is [ctui-wm](https://github.com/neurosysgg/ctui-wm). If `look` or `browser.places` isn't in ctui-daw's file, ctui-daw reads that key
from `$XDG_CONFIG_HOME/ctui-wm/config.json`, else
`~/.config/ctui-wm/config.json`. The other keys are ctui-daw's alone.

### The look

`look` is the name of a built-in look (`win95`, `nt-dark`, `flat`), or an object
with a `base` name, `colors` by role (`face`, `highlight`, `light`, `shadow`,
`dark`, `accent`, `accent_text`, `groove`, `disabled`, `text`, `warm`), `filter`
and the look's other fields (ctui's `src/look/lookconf.c`). The look used is
ctui-daw's config's `look`, else the theme's, else ctui-wm's, else `nt-dark`.

## Themes

A theme is a look and the DAW's own colours: the device pictures, the meters,
the track colours, the piano keys. `theme` in config.json names one (File →
Settings... → Look). The built-ins are `default` (no look of its own, the
colours as they've always been), `classic` (win95's look), `flat`, `dusk`
(violet) and `ember` (amber).

Yours are the `.json` files in `$XDG_DATA_HOME/ctui-daw/themes/` (by default
`~/.local/share/ctui-daw/themes/`), named by the file; one named like a built-in
is used in its place. A theme has a `look` (as config.json's) and a `palette`:
colours by name, `"#rrggbb"`, over the default ones, and `tracks`, a list of up
to eight for the tracks that have no colour of their own. Comments and trailing
commas are allowed.

```json
{
  "look": {"base": "nt-dark", "colors": {"accent": "#8a6ad8"}},
  "palette": {"bg": "#100c16", "grid": "#241e2e", "cold": "#8a6ad8",
              "tracks": ["#e08a4f", "#d9b84a"]}
}
```

| Colour | Default | Where |
| --- | --- | --- |
| `bg` | `#0c0e12` | the pictures' background |
| `grid` | `#1e222a` | their grid |
| `mid` | `#3a404c` | zero and unity lines, a picture's tracks |
| `line` | `#c8d0dc` | light lines |
| `white` | `#f4f4f4` | the focused, the lit, the Arrangement's cursor |
| `dark` | `#101014` | edges and halos, text on a light colour |
| `panel` | `#18181c` | a clip's waveform background |
| `grey` | `#6c6c74` | the muted |
| `off` | `#5c6270` | a part switched off or taken |
| `cold` | `#3090e0` | lift, handles, the pictures' accent |
| `deep` | `#306090` | darker blue lines |
| `hot` | `#d06040` | cut, squash |
| `amber` | `#e8b040` | handles, response lines |
| `orange` | `#e8a048` | the EQ's curve |
| `green` | `#48c060` | the meters' safe zone, notes |
| `yellow` | `#e8c038` | the meters' warm zone, a gate |
| `red` | `#f04838` | the meters' hot zone |
| `limit` | `#e03858` | a limiter's ceiling |
| `frozen` | `#a8d8f0` | a frozen track's clips |

A colour used in one place only follows the one nearest it in this table, moved
by as much as that one moved, so a theme that changes `bg` brings the pictures'
darker shades along.

## Environment

| Variable | Meaning |
| --- | --- |
| `VST3_PATH` | folders to search for VST3s, separated by colons (Windows: semicolons), instead of the default ones ([plugins.md](plugins.md)) |
| `CTUI_DAW_VST3` | the helper, instead of the installed `ctui-daw-vst3` |
| `CTUI_DAW_VST3_LOG` | a file that plugin helpers' stdout and stderr append to, instead of `/dev/null` |
| `CTUI_DAW_VST3_EXE` | the Windows helper, instead of the installed `ctui-daw-vst3.exe` |
| `CTUI_DAW_WINE` | the wine prefix for Windows VST3s. Must be an absolute path; anything else, such as `off`, turns wine off |
| `CTUI_DAW_WINE_BIN` | the wine program, instead of `wine` on `PATH` |
| `CTUI_DAW_WINE_DISPLAY` | the X display for helpers under wine (`:N`), instead of an Xvfb of ctui-daw's own |
| `WINEDEBUG` | passed on to helpers under wine; `-all` if unset |
| `CTUI_DAW_FACTORY` | the factory presets' folder, instead of the installed one |
| `CTUI_DAW_IMPULSES` | the Impulses folder, an absolute path |
| `CTUI_DAW_SYSEX` | the SysEx folder, an absolute path |
| `DISPLAY` | the X server plugin editors open on |
| `HOME` | where the defaults below are |
| `XDG_CONFIG_HOME`, `XDG_STATE_HOME`, `XDG_DATA_HOME`, `XDG_CACHE_HOME` | see the next table |

## Paths

A relative `XDG_*` value is ignored and the fallback is used, as the XDG spec says;
so is a relative `CTUI_DAW_IMPULSES` or `CTUI_DAW_SYSEX`. `$CACHE` is
`$XDG_CACHE_HOME/ctui-daw`, else `~/.cache/ctui-daw`.

| Path | Fallback | Read / written | What |
| --- | --- | --- | --- |
| `$XDG_CONFIG_HOME/ctui-daw/config.json` | `~/.config/ctui-daw/config.json` | both | the config; the settings write it, `config.json.bak` beside it |
| `$XDG_CONFIG_HOME/ctui-wm/config.json` | `~/.config/ctui-wm/config.json` | read | `look` and `browser.places` |
| `$XDG_STATE_HOME/ctui-daw/ctui.log` | `~/.local/state/ctui-daw/ctui.log` | written | the screen's log; removed at start past 16 MiB |
| `$XDG_STATE_HOME/ctui-daw/autosave/` | `~/.local/state/ctui-daw/autosave/` | both | autosaves ([formats.md](formats.md)) |
| `$XDG_STATE_HOME/ctui-daw/recent.json` | `~/.local/state/ctui-daw/recent.json` | both | the start screen's recent projects: `{"recent": [{"path": ..., "name": ..., "when": SECONDS}]}`, newest first, at most 20 |
| `$XDG_DATA_HOME/ctui-daw/themes/` | `~/.local/share/ctui-daw/themes/` | read | your themes ([Themes](#themes)) |
| `$XDG_DATA_HOME/ctui-daw/templates/` | `~/.local/share/ctui-daw/templates/` | both | your templates: a project's folder each, named by the folder (File → Save as template..., the start screen) |
| `$XDG_DATA_HOME/ctui-daw/presets/` | `~/.local/share/ctui-daw/presets/` | both | your presets, by device id; `tracks/` for track presets |
| `$XDG_DATA_HOME/ctui-daw/recorded/` | `~/.local/share/ctui-daw/recorded/` | written | takes before a project has a folder |
| `$XDG_DATA_HOME/ctui-daw/frozen/`, `bounced/`, `cropped/` | `~/.local/share/ctui-daw/` the same | written | freezes, bounces and cropped clips' files before a project has a folder |
| the config's `projects` | `~/Music/ctui-daw/` | both | the projects folder |
| `$CTUI_DAW_IMPULSES` | `~/Documents/ctui-daw/Impulses/` | both | impulse responses: `Factory/` written where missing when the screen starts, `User/` yours. `User/Kilohearts` is where the FL import looks for that factory content |
| `$CTUI_DAW_SYSEX` | `~/Documents/ctui-daw/SysEx/` | both | `.syx` files: the SysEx lane's list, the dumps Edit > SysEx... receives |
| `$CACHE/vst3.json` | | both | the plugin scan ([plugins.md](plugins.md)) |
| `$CACHE/resampled/` | | both | audio files converted to a project's rate |
| `$CACHE/dawproject/`, `flp/` | | both | an import's work folder, one per file |
| `$CACHE/packages/` | | both | a package opened as a SONG, unpacked |
| `$CACHE/library.json` | | both | the library's scan |
| `$CACHE/live/` | | both | the thread count each project was left on, per quantum; only a hint |
| `$CACHE/winhost/` | | read | the default wine prefix, used when it has a `drive_c` |

The program finds its own files beside the binary, else under its prefix as `make
install` lays them out: `lib/ctui-daw/ctui-daw-vst3` and `.exe`,
`share/ctui-daw/presets/`.
