# ctui-daw

A digital audio workstation for Linux that runs in a terminal, written in C.
It has an Arrangement view with audio and MIDI tracks, groups, returns and
automation; racks with macros and modulators; its own instruments and effects
for sound design; a piano roll and a mixer; recording with take lanes; and it
hosts VST3 plugins, each in a process of its own so a crash stays there. You
drive it with the keyboard and the mouse, and it can read `.dawproject` files,
FL Studio projects and MIDI files, and write MIDI files.

![The Arrangement: groups folded, a synth track's arpeggiator and synth below](docs/images/arrangement.png)

![The Mixer playing, the drum bus's EQ with its spectrum and its compressor's transfer curve below](docs/images/mixer.png)

Version 0.2.1-beta. The screenshots are kitty, playing a project made up by
`tools/genproj.c`.

## Status

This is a beta. It is used for real projects, but it hasn't met many other
machines yet.

**What works:** arranging, MIDI and audio clips, warping (re-pitched or tonal),
recording audio and MIDI, comping, the mixer, automation, tempo and meter
changes, freezing and bouncing, export, the built-in instruments and effects,
racks, presets, the project library, VST3 plugins, importing `.dawproject`
files, FL Studio projects and MIDI files, and exporting MIDI files.

**What's rough:**

- Only VST3 plugins are hosted. CLAP, VST2 and AU plugins named in an imported
  project stay as placeholders, which keep their data and pass audio through
  (an instrument stays silent).
- Imports are never complete. What didn't come across is listed in `import.txt`
  in the new project's folder.
- `.dawproject` is import only.
- Export writes WAV and FLAC only.
- The engine runs at the project's sample rate. If your PipeWire graph is held
  at another rate, the song plays at the wrong speed.
- ctui-daw doesn't reconnect after PipeWire restarts. Restart it too.
- Keys can't be rebound.
- The master track's devices aren't shown on the screen.
- A plugin's state in an autosave is the last one it reported, so a change made
  only in its editor isn't in an autosave until the plugin reports one.

What changed in each release is in [CHANGELOG.md](CHANGELOG.md).

**Project files carry a version.** `project.json` has a `"version"` field, 1 in
this release. A build refuses a file from a newer format rather than misreading
it, and a project that names a device the build doesn't know is refused too,
without touching the file. Details are in [docs/formats.md](docs/formats.md).

## Requirements

- Linux on x86-64. A Windows build is in the works for the next release:
  [docs/windows.md](docs/windows.md).
- PipeWire. The build needs libpipewire 1.0 or newer; UMP MIDI input needs 1.1
  (`src/io/pw_midi.c`), and older libraries read plain MIDI 1.0 events only.
- A CPU with AVX2 for the default build (x86-64-v3). On an older CPU, glibc
  refuses to start that binary; build with `make ARCH=` instead, which gives a
  portable SSE2 build and the same audio output, bit for bit.
- A terminal with mouse reporting. [kitty](https://sw.kovidgoyal.net/kitty/) is
  recommended.
- Optional: wine and Xvfb, to run Windows VST3 plugins
  ([docs/plugins.md](docs/plugins.md)).

### What you lose outside kitty

ctui-daw recognises kitty by `TERM=xterm-kitty` or `KITTY_WINDOW_ID`. Everywhere
else it still runs, with less on screen:

- **No pixels.** In kitty the lanes are images: waveforms coloured by frequency
  band, automation you can drag by the pixel, an audio clip's detail view that
  zooms down to single samples, and drawn knobs, meters and frames. Elsewhere
  waveforms are braille, knobs are text bars, the monitors use half blocks, and
  clips and automation points move by whole cells.

It also matters whether the terminal implements the kitty keyboard protocol.
ctui-daw asks for it on start, and terminals without it lose this:

- **No key releases.** A note played on the computer keyboard lasts 300 ms
  however long you hold the key, and the keys go by the characters they type
  rather than their place on the keyboard.
- **No ctrl+shift.** ctrl+shift+letter arrives as ctrl+letter, so it does the
  plain command instead. shift+Space and ctrl+Enter reach the program as Space
  and Enter.

kitty keeps some chords for itself whatever a program asks, by default ctrl+shift
with E, O, R, S, T, V, X, Z and Delete, and shift+click, which starts its own text
selection. So ctui-daw's global commands use ctrl+alt (ctrl+alt+E exports,
ctrl+alt+S saves elsewhere) and live in the menu bar too (F10, or click a title),
and a run of tracks is alt+click.

## Build and install

Clone with its submodules:

```sh
git clone --recursive https://github.com/neurosysgg/ctui-daw
cd ctui-daw
```

Install the build dependencies. ctui-daw is built and tested on Ubuntu 24.04,
Debian 13, Fedora 44 and Arch:

```sh
# Ubuntu / Debian
sudo apt install build-essential git pkg-config libsndfile1-dev libflac-dev \
  libopusfile-dev libvorbis-dev libpipewire-0.3-dev libxcb1-dev

# Fedora
sudo dnf install gcc git make pkgconf-pkg-config libsndfile-devel flac-devel \
  opusfile-devel libvorbis-devel pipewire-devel libxcb-devel

# Arch
sudo pacman -S base-devel git libsndfile flac opusfile libvorbis libpipewire \
  libxcb
```

libxcb is for the plugin helper only (a plugin's editor window): `ctui-daw` itself
doesn't link it. Optional, for `-w`'s window of its own on Wayland (without them
`make` leaves it out):

```sh
sudo apt install libvulkan-dev glslc libwayland-dev wayland-protocols \
  libxkbcommon-dev libfontconfig-dev xxd                # Ubuntu / Debian
sudo dnf install vulkan-loader-devel glslc wayland-devel \
  wayland-protocols-devel libxkbcommon-devel fontconfig-devel xxd  # Fedora
sudo pacman -S vulkan-headers vulkan-icd-loader shaderc wayland \
  wayland-protocols libxkbcommon fontconfig vim         # Arch (vim: xxd)
```

The window takes kitty's colours when kitty is installed (asked of it at
start) and the symbols its font lacks from the system's TrueType fonts
(fontconfig's).

At run time, add the terminal and, for Windows plugins, wine
and Xvfb:

```sh
sudo apt install kitty wine xvfb                        # Ubuntu / Debian
sudo dnf install kitty wine xorg-x11-server-Xvfb        # Fedora
sudo pacman -S kitty wine xorg-server-xvfb              # Arch
```

Build:

```sh
make -j$(nproc)          # ./ctui-daw and ./ctui-daw-vst3
make ARCH= -j$(nproc)    # the same, for CPUs without AVX2
```

Both programs run from the build tree. To install them:

```sh
sudo make install                  # under /usr/local
make install PREFIX=$HOME/.local   # or anywhere else
```

This puts `ctui-daw` in `bin/`, the plugin helper in `lib/ctui-daw/`, the
factory presets in `share/ctui-daw/`, this README and the docs in
`share/doc/ctui-daw/`, and a man page, `man ctui-daw`. `DESTDIR` works, and
`make uninstall` takes them out again.

**Release tarballs.** GitHub's "Source code" archives have empty `vendor/`
folders and won't build. Use the `ctui-daw-VERSION.tar.gz` attached to a release,
which includes the submodules. `make dist` makes one from a clone.

## Quick start

Start it in kitty:

```sh
./ctui-daw
```

With no projects yet, it opens a starter project: a track called Synth, which
is selected, and one called Layers. Once you have projects, it shows them first;
Esc gets you to the starter project.

**Play a sound.** The computer keyboard is a piano: `a s d f g h j k l` are
white keys and `w e t y u o p` black ones. `z` and `x` change the octave, `c`
and `v` the velocity.

**Make a clip.** Double click on the Synth track's lane to make a MIDI clip, then
press Enter to open it in the piano roll. Move with the arrows, press Enter to
put a note at the cursor, and press Space to play. Esc goes back to the
Arrangement.

**Find the keys.** `?` shows every key, and right-clicking almost anything opens
a menu. While the keyboard plays notes, letters don't work as commands; shift+M
switches it off and on. With it off, `a` adds a device and `q` quits. ctrl+Q
always quits.

**Save.** ctrl+S asks for a folder the first time and offers one under
`~/Music/ctui-daw`. ctui-daw also autosaves unsaved changes every minute.

**Open something else.** Pass a project's folder, or a `.dawproject`, an `.flp`,
FL Studio's zipped package or a MIDI file:

```sh
./ctui-daw "$HOME/Music/ctui-daw/My Song"
./ctui-daw import song.dawproject "$HOME/Music/ctui-daw/song"   # keeps a report
./ctui-daw import song.flp "$HOME/Music/ctui-daw/song"
```

On the screen, ctrl+O lists your projects, and ctrl+B opens the browser, where
Enter on a `.dawproject`, an `.flp` or an FL zip imports it into a new project
and opens it.

If something goes wrong, the log is at `$XDG_STATE_HOME/ctui-daw/ctui.log`
(`~/.local/state/ctui-daw/ctui.log` by default).

## Features

- Arrangement view: tracks down, time across, clips that move, trim, split and
  duplicate. Trimming never loses notes or audio.
- Time selections across tracks: copy, cut, loop, and cutting, inserting or
  duplicating time.
- Audio, MIDI, group and return tracks, up to 12 returns, each track with its
  own colour and height.
- Undo for every edit, 500 steps.
- Piano roll with draw mode, velocities, quantize, a rubber band and a song key
  that can lock notes to a scale.
- Audio clips that stream from disk, with gain, fades with curves, reverse,
  invert, swap, mono, normalize, a start and end in the sample, and a transpose
  that can keep the formants. None of these touch the file; cropping a clip to
  what it plays writes a new one.
- Warping by re-pitching, or Tonal (the pitch kept, the clip stretched in time),
  with warp markers.
- Audio recording with latency correction, count-in, punch, and a tool that
  measures your interface's round trip.
- MIDI recording with overdub and step input.
- Take lanes and comping, for audio and MIDI.
- MIDI input from every keyboard PipeWire sees, with hot plugging.
- A mixer with faders, pans, meters, sends and pre / post returns.
- Automation lanes, drawn or recorded by moving a knob, with shapes and curves.
- Tempo and meter changes, with ramps and a tempo lane.
- Delay compensation over the whole graph.
- Freezing a track, flattening it, and bouncing to a new track.
- Export to WAV or FLAC with stems, dither, sample rate conversion and peak or
  LUFS normalizing.
- Project info (title, artist, album and the rest), set in a window or with
  `ctui-daw info`, written into exports as tags and read from imports.
- Instruments: a synth, a four-operator FM synth, a sampler with SFZ support, a
  granular instrument and a pad rack.
- Effects: EQs, dynamics, delay, reverb, a convolver with factory impulse
  responses, modulation, saturation, a vocoder and more. See
  [docs/devices.md](docs/devices.md).
- MIDI effects: arpeggiator, chord, scale and others.
- Monitors: loudness meter, spectrum, notes and key, oscilloscope, vectorscope.
- Racks with parallel chains, a chain selector, 8 macros and 8 modulators. Audio
  racks can split by band, mid / side or left / right.
- MIDI learn, sidechains, and presets for devices, racks and tracks.
- VST3 hosting with the plugin's own editor, and Windows VST3s under wine.
- Import of `.dawproject` and FL Studio projects, with samples, mixers, plugins'
  states and automation where they can be carried over, and of MIDI files.
- A library: bring tracks and devices in from other projects, and scan your
  projects for the racks and chains you reuse.
- Plain JSON project folders, packed into `.tar.gz` packages to move them.
- A command line for rendering, exporting, importing and packing without the
  screen.

## Performance

On a made-up 48-track song (groups, returns, racks, sidechains, an EQ on nearly
every track), the engine takes about 11 % of one core at 256 frames, and under
4 % on 4 threads, on a Ryzen 7 5800X. A render is the same bits on gcc and
clang, AVX2 and SSE2, at any block size and thread count. That's what lets
every optimization be checked: the engine roughly halved its cost on those
songs without moving a sample. ctui-daw's own devices cost less CPU than the
third-party plugins its FL Studio import replaces with them.

[docs/performance.md](docs/performance.md) has the numbers and the method,
including what it doesn't do well yet. The full studies are in
[notes/](notes/).

## Documentation

- [docs/manual.md](docs/manual.md): the manual, by task
- `man ctui-daw`: the command line and the essential keys, once installed
- [docs/keys.md](docs/keys.md): every key
- [docs/devices.md](docs/devices.md): the instruments and effects
- [docs/cli.md](docs/cli.md): the command line
- [docs/config.md](docs/config.md): `config.json`, environment, paths
- [docs/formats.md](docs/formats.md): project files, presets, packages
- [docs/plugins.md](docs/plugins.md): VST3 and Windows plugins
- [docs/import.md](docs/import.md): importing `.dawproject`, FL Studio and MIDI files
- [docs/development.md](docs/development.md): building, testing, the code
- [docs/performance.md](docs/performance.md): the benchmarks and how they're measured
- [docs/philosophy.md](docs/philosophy.md): what ctui-daw holds to, and how it's made

## How it's made

ctui-daw is written by one person working with an AI model, Claude (made by
Anthropic), through Claude Code. The person sets the direction, designs the
architecture and its rules, makes the calls, starts most of the research
tangents and drives it every day. The model writes nearly all of the code, the
tests and the docs, runs the measurements and writes up the studies, and
proposes designs for the person to accept, change or turn down. Every commit
carries a `Co-Authored-By: Claude` line.

What makes that trustworthy is the same as for any code: the tests. Renders are
compared bit for bit against goldens, the realtime path runs under a wrapper
that fails on any allocation or lock, and the suites also run under sanitizers,
fuzzing and a strict lint. More in [docs/philosophy.md](docs/philosophy.md).

## Contributing

Bug reports and patches are welcome. [docs/development.md](docs/development.md)
covers the test suites, the checks to run before sending a change and how the
code is organised.

## License and credits

ctui-daw is released under the MIT license; see [LICENSE](LICENSE).

It is built on:

- [ctui](https://github.com/neurosysgg/ctui), the terminal UI library (MIT)
- [ctui-wm](https://github.com/neurosysgg/ctui-wm), the desktop shell it was made in: its look, ctui-host's
  windows and ctui-term's panes (MIT; optional, not built in)
- [c-µdsp](https://github.com/neurosysgg/c-udsp), the DSP library (MIT)
- [minimp3](https://github.com/lieff/minimp3), MP3 decoding (public domain, CC0)
- Steinberg's [VST3 C API](https://github.com/steinbergmedia/vst3_c_api), under
  its own license (`vendor/vst3_c_api/LICENSE.txt`)
- [JetBrains Mono](https://www.jetbrains.com/lp/mono/), the font of the `-w`
  window, embedded in builds that have it (SIL Open Font License 1.1,
  `vendor/ctui/src/vk/fonts/LICENSE.jetbrains-mono`)

Two parts are lifted from the author's own projects, written the same way (with
an AI model) and under the same MIT license: `src/import/utrk/`, utracker's song
model from a hobby OS, and `src/io/decode/`, the audio decoders from a music
player.

Third-party product names belong to their owners and are used here only to
describe compatibility.
