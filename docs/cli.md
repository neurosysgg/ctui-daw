# Command line

`ctui-daw` opens the screen; the words below do one job and exit. `ctui-daw
--help` prints the summary.

## Exit codes

| Code | Meaning |
| --- | --- |
| 0 | done |
| 1 | it failed: a file wouldn't load or write, a plugin wasn't found, no click was heard, and so on. The reason is on stderr |
| 2 | bad usage: an unknown flag, a missing argument or a quantum out of range. The usage is on stderr |

`--help`, `-h`, `--version` and `-V` exit 0.

## SONG

Most commands take a SONG, which is any of:

| SONG | What happens |
| --- | --- |
| a project's folder, or its `project.json` | loaded |
| `NAME.tar.gz`, `NAME.tgz` | a package: unpacked into the cache and read from there. On the screen it's unpacked into the folder beside it, which then is the project |
| `NAME.dawproject` | imported each time, into the cache ([import.md](import.md)) |
| `NAME.flp`, or a zip holding one | imported the same way |
| `NAME.mid`, `.midi`, `.smf`, `.kar` | a MIDI file, imported the same way |
| `NAME.utrk` | imported the same way |

What didn't come across goes to stderr, whichever command loaded it. See
[formats.md](formats.md) for the project folder.

## The screen

```
ctui-daw [SONG] [--driver pipewire|null] [--quantum N] [-w | --ctui-host]
```

| Flag | Default | Meaning |
| --- | --- | --- |
| `--driver` | `pipewire` | the audio driver. `null` paces cycles by the clock and drops the output. Windows has `wasapi` (its default) and `wasapi-exclusive` (the output device to itself) instead of `pipewire` |
| `--quantum N` | 256 | frames a cycle asked of the graph while playing, 16 to 8192 |
| `-w`, `--window` | off | a window of its own on the GPU (Vulkan), with its own frame: one it opens itself on Wayland, else the desktop's ctui-host's ([ctui-wm](https://github.com/neurosysgg/ctui-wm)) when there's one; the terminal when neither can be had |
| `--ctui-host` | off | `-w`, but ctui-host's window first (the compositor's frame round it) |

It needs a running PipeWire unless `--driver null` is given, which runs without sound.

Without a SONG it opens the start screen (recent projects, New, Open) if there's
a recent project or one in the projects folder, else a starter project. Run in kitty for the full display and key releases.

On [ctui-wm](https://github.com/neurosysgg/ctui-wm)'s desktop it needn't be kitty: inside a ctui-term pane it's drawn
over the pane's link (`$CTUI_TERM_LINK`), and `--ctui-host` (or `-w` when it
can't open a window itself) asks ctui-host for a window
(`$CTUI_WM_HOST_SOCKET`, else `ctui-wm/ctui-host.sock` in the runtime
directory). Both show what kitty shows, pixels included, for a fraction of
the CPU: measured on a full project playing, the display took 1.2-1.6 % of
a core there against kitty's 7.5-12.9 %.

`-w` opens a Wayland window itself (when built with
Vulkan, glslc, xxd, wayland-client and its protocols, xkbcommon and
fontconfig at hand: `make` finds them, `make HOST=` leaves the window out).
Its menu bar is the window's title bar, a line under it: close, minimize and
maximize at the left, then the menus; in the middle the transport (▶ playing,
● recording, ■ stopped), the bar and beat and the project's name (a dot after
it while unsaved; the name alone when the window is narrow); the audio load at
the right. A drag on
the bar's empty part or the name moves the window and a double click
maximizes it; the window's outer 4 pixels resize it. Close asks about
unsaved changes as quit does. A compositor that insists on its own frame
gets its own, and fullscreen has none.

```sh
ctui-daw ~/Music/ctui-daw/song --quantum 128
```

A first word that isn't a command is taken as a SONG. A command missing an
argument (`ctui-daw export SONG` without OUT) prints the usage and exits 2.
An option's value that isn't a number in its range exits 2 too, saying the
range: `--quantum` 16-8192, `--tail-ms` 0-60000, `--rate` 8000-768000,
`--peak` / `--lufs` -96-0, `--bits` 16-32, `--ahead` 0-10000, `--seconds` 0 or
more, `--gap` 0-10000, `--idle` 0-3600, an editor's seconds 1-86400, a `--input`
channel 1-64.

## render

```
ctui-daw render SONG OUT.wav [--tail-ms N] [--float] [--threads N]
```

Offline, start to end plus a tail, as a WAV at the project's rate.

| Flag | Default | Meaning |
| --- | --- | --- |
| `--tail-ms N` | 1000 | ms past the song's end |
| `--float` | off | 32-bit float, else 16-bit PCM |
| `--threads N` | config's `threads` | 0 a thread per physical core, 1 one thread, at most twice the physical cores |

```sh
ctui-daw render song out.wav --float --tail-ms 4000
```

## export

`render` and `export` replace OUT without asking. They write beside it and rename
when they've finished, so ctrl+C or a failure leaves what was there.

```
ctui-daw export SONG OUT.wav|OUT.flac [--range BAR-BAR] [--bits 16|24|32]
                [--rate HZ] [--no-dither] [--peak DBFS | --lufs LUFS]
                [--stems] [--tail-ms N] [--threads N] [--tag KEY=VALUE]
```

The file's kind comes from its extension: `.flac` is FLAC, `.mid` (`.midi`,
`.smf`, `.kar`) a MIDI file (below), anything else WAV.

| Flag | Default | Meaning |
| --- | --- | --- |
| `--range A-B` | the whole song, with its tail | bar A through bar B, inclusive, so `1-4` is four bars. If B is before A, or A is under 1, the whole song |
| `--bits` | 24 | 16, 24, or 32 for float, which is WAV only |
| `--rate HZ` | the project's | converted to this rate |
| `--no-dither` | dither on | TPDF dither applies at 16 and 24 bits |
| `--peak DBFS` | off | the loudest sample at this level |
| `--lufs LUFS` | off | integrated loudness at this level, never past 0 dBFS |
| `--stems` | off | also a file for every track, group and return, named `OUT N NAME.ext` |
| `--tail-ms N` | 1000 | the song's only: ms past its end |
| `--threads N` | config's `threads` | as `render` |
| `--tag KEY=VALUE` | the song's info | one of the files' tags in place of the song's (KEY as for `info`, below; empty unsets it); repeatable |

Normalizing renders twice: once to measure. It prints each file written, with
the gain normalizing gave it.

```sh
ctui-daw export song master.flac --bits 24 --lufs -14 --stems
```

```
ctui-daw export SONG OUT.mid [--range BAR-BAR]
```

The song's MIDI as a Standard MIDI File, the way File > Export MIDI... writes it
([manual.md](manual.md#midi-files)). `--range` works as above. Nothing is
rendered, and no other flag applies. What was left out (muted clips, audio
tracks, automation with no learned CC, MIDI effects not applied) goes to stderr
a line each, and the file's path to stdout. Exit 1 if there is no MIDI to write.

```sh
ctui-daw export song song.mid --range 9-16
```

## tree

```
ctui-daw tree SONG
```

Prints the rate and length, the tracks with their devices and racks, and the
size of the plan. Exit 1 if the plan won't build.

```sh
ctui-daw tree song
```

## info

```
ctui-daw info SONG [KEY=VALUE...]
```

Prints the song's [project info](manual.md#project-info), a `key: value` line
for each field set. KEY is `title`, `artist`, `album`, `genre`, `year`, `track`,
`comment`, `copyright` or `url`. Given KEY=VALUEs, it sets those (an empty value
unsets one), saves the project in place and prints the result. Setting needs a
project's folder, not a file to import. Exit 2 for a KEY that isn't one.

```sh
ctui-daw info song title="Night Bus" artist=me year=2026
```

## save

```
ctui-daw save SONG FOLDER
```

SONG as a project folder. This is how a `.utrk` becomes a project. An import's
report is written beside it as `import.txt`.

```sh
ctui-daw save tune.utrk tune
```

## import

```
ctui-daw import FILE.dawproject|FILE.flp|FL.zip|FILE.mid FOLDER
ctui-daw import [--keep-plugins] [--live] FILE.flp|FL.zip FOLDER
ctui-daw import --map MAP.json FILE.flp|FL.zip FOLDER
```

As `save`, for those formats ([import.md](import.md)). The flags are FL Studio's
only.

| Flag | Meaning |
| --- | --- |
| `--keep-plugins` | its Kilohearts and iZotope VST3s stay as themselves, rather than the built-in devices that stand in for them. They play if installed, under wine for a Windows one |
| `--live` | consolidated parts played from their MIDI, the renders muted |
| `--map MAP.json` | also writes what FL's mixer and channels became, for `tools/flp_verify.py`. It can't be combined with the other two |

```sh
ctui-daw import --live song.flp song
```

## pack, unpack

```
ctui-daw pack FOLDER [OUT.tar.gz]
ctui-daw unpack PACKAGE.tar.gz FOLDER
```

`pack` writes `FOLDER.tar.gz` beside the folder unless OUT is named. `unpack`'s
FOLDER must be empty or not there.

```sh
ctui-daw pack ~/Music/ctui-daw/song
ctui-daw unpack song.tar.gz song
```

## take

```
ctui-daw take FOLDER FROM TRACK...
```

Another project's tracks brought whole into FOLDER's project, which is then
saved. FROM must be a project folder. TRACK is a name or an index in FROM; a group
brings its tracks.

```sh
ctui-daw take song other-song Bass 3
```

## library

```
ctui-daw library scan [ROOT]
ctui-daw library list [--kind KIND] [ROOT]
ctui-daw library save N NAME [--kind KIND] [ROOT]
```

What recurs through a folder of projects, ranked. KIND is `tracks`, `racks`,
`devices` or `runs`; anything else means all of them. ROOT defaults to the
projects folder: config.json's `projects`, else `~/Music/ctui-daw`. `save`
writes the N-th row of `list`, for the same KIND, as a preset, with what varies
on macros.

```sh
ctui-daw library list --kind racks
ctui-daw library save 1 "Bass rack" --kind racks
```

## map

```
ctui-daw map FILE.sfz|FOLDER
```

Prints what an SFZ or a folder of samples becomes: regions, roots, layers, or a
kit's pads.

```sh
ctui-daw map ~/Samples/Piano
```

## plugins

```
ctui-daw plugins [--rescan]
ctui-daw plugins --try NAME|CID
ctui-daw plugins --editor NAME|CID [SECONDS]
```

| Form | What it does |
| --- | --- |
| no flag | lists every VST3 found, each with its classes, scanning what's new |
| `--rescan` | deletes the cache first, so everything is scanned |
| `--try` | plays one offline for 2 s, a note or a sweep, and prints its load time, buses, latency, block times, levels (a MIDI effect: the notes it sent on) and state size |
| `--editor` | opens its own editor until the window is closed or SECONDS pass (600 by default), printing what its helper tells |

NAME ignores case; CID is the class id in hex. See [plugins.md](plugins.md).

```sh
ctui-daw plugins --try "Vital"
```

## play

```
ctui-daw play SONG [--driver pipewire|null] [--quantum N] [--loop BAR-BAR]
              [--metronome] [--seconds S] [--threads N] [--ahead MS] [--stats]
```

The engine live from the terminal, with no screen. This makes sound.

| Flag | Default | Meaning |
| --- | --- | --- |
| `--driver`, `--quantum` | `pipewire`, 256 | as the screen's |
| `--loop A-B` | off | loops bar A through bar B, inclusive |
| `--metronome` | off | the click |
| `--seconds S` | until quit | stops after S seconds |
| `--threads N` | config's `threads` as a limit | N threads all along; without it the count follows the load |
| `--ahead MS` | config's `ahead` | playing ahead, 0 off |
| `--stats` | off | prints the cycles' processing times when it ends |

On a terminal: space play / stop, `0` to the start, `,` `.` a bar back / on, `l`
the loop, `m` the click, `q` quit. The status line shows the position, the time,
the quantum and threads, load, xruns and the master's peaks.

```sh
ctui-daw play song --loop 5-8 --metronome
```

## impulses

```
ctui-daw impulses
```

Writes whichever factory impulse responses are missing into the Impulses folder
([config.md](config.md)).

## sysex

```
ctui-daw sysex ports [--driver D]
ctui-daw sysex send FILE.syx PORT [--gap MS] [--driver D]
ctui-daw sysex receive FILE.syx PORT [--idle S] [--driver D]
```

A synth's SysEx, without opening a project. `ports` lists the MIDI outputs (to
send to) and inputs (to receive from) by their aliases. PORT is an alias, or a
part of exactly one alias or description, in any case (`TD-3`).

`send` sends the file's messages one at a time, each once the one before has
gone and `--gap` ms after it (config.json's `sysex_gap_ms`, else 20), and
prints how many went. ctrl+C stops after the message going out. Exit 1 if the
file has no message, the port isn't there, or it was stopped.

`receive` listens to the port and writes what comes into FILE.syx: start the
dump on the synth after it says it's listening. It ends on ctrl+C, or `--idle`
seconds (default 3; 0 never) after the last message. Exit 1 if nothing came.

```sh
ctui-daw sysex receive td3-patterns.syx TD-3
ctui-daw sysex send td3-patterns.syx TD-3 --gap 50
```

## latency

```
ctui-daw latency [--input SOURCE[:CHANNEL]] [--driver D] [--quantum N]
```

Plays 8 clicks and listens for them on an input, so the output must be cabled to
it or a microphone held to the speaker. This makes sound. It prints the latency
the graph reports, the round trip heard, and the difference as a
`record_offset_ms` for [config.md](config.md). `--input` defaults to the default
source's first channel; CHANNEL counts from 1. Exit 1 if no click was heard.

```sh
ctui-daw latency --input alsa_input.usb-Interface:1
```
