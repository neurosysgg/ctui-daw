# Changelog

What changed from one release to the next, for people using ctui-daw. The
project's working log, session by session, is [HISTORY.md](HISTORY.md).

## Unreleased

### New

- **Windows.** ctui-daw runs on Windows 10 (1903 or newer) and 11: a zip to
  unpack, nothing to install, with Windows' sound (WASAPI) and MIDI, and VST3
  plugins with their own editors. See [docs/windows.md](docs/windows.md).

## 0.2.1-beta (2026-12-06)

The sample editor: an audio clip's fades, start and end, cropping, Tonal warping
and transposing. Also project info, and smoother scrolling.

### New

- **Fade curves.** An audio clip's fades bend fuller or slower, with handles on
  the waveform in the clip view, and in kitty or a window of its own on the
  selected clip in the Arrangement: drag a handle for the fade's length, up or
  down inside a fade for its curve.
- **The whole sample.** shift+W in the clip view shows the whole file, what the
  clip plays lit, with its start and end dragged.
- **Crop.** shift+C in the clip view, or Crop to what it plays in a clip's menu,
  writes what the clip plays to a new file (`samples/cropped/`) and plays that,
  sounding the same; the original isn't touched, and it's one undo step.
- **Tonal, Pitch and Formants.** A warped clip's Mode can be Tonal: its pitch
  kept whatever the tempo, rendered offline at high quality in the background.
  Pitch transposes a clip by semitones and cents with its speed kept, and
  Formants keeps the voice's character through it. The Arrangement and the clip
  view draw the render's waveform, and the clip's title shows its mode and pitch.
- **Project info.** File > Project info... holds the song's title, artist,
  album, genre, year, track, comment, copyright and URL. Exports carry them as
  tags (WAV's LIST/INFO, FLAC's Vorbis comments), `export --tag KEY=VALUE`
  overrides one, `ctui-daw info` reads and sets them, and the `.dawproject` and
  FL Studio imports fill them in.
- **The automation lane's chooser.** alt+E, a click on the lane's name in the
  track's header, or Choose its automation lane... in its menu lists every lane
  of the track: those with points first, then the mixer and each device's
  parameters.
- **Smoother scrolling.** In a window of its own or in ctui-wm, a hi-res wheel's
  or a touchpad's finer steps scroll by less than a row, scrolling sideways
  works, and the Arrangement and the devices' row glide to where they scroll.
  Tilting the wheel moves along the timeline, the devices, the Mixer, the notes
  and a clip's waveform.

### Changed

- Dialogs and menus sit on a background of their own, with the look still
  drawn behind them.
- Export, freeze and bounce wait for samples and renders still loading with the
  screen answering, saying how many are left; Esc cancels before they start.
  They used to hold the screen meanwhile.
- `ctui-daw sysex` with no subcommand prints the usage and exits 2; it used to
  open the screen with "sysex" as the song. The usage lists `--window`,
  `--version`, `--help` and sysex's `--driver`.
- The help writes `e` for the LFO editor and FM's view (it said `E`), and lists
  Formants among an audio clip's controls.

### Fixed

- A `.dawproject` with loops nested inside looped clips took seconds to open.
  Loops are now limited across the whole file, and a cut is reported.
- When the audio driver stops running ctui-daw, the status line says so, with
  the driver's state, instead of "The engine is busy".
- The quit prompt no longer names `q` alone: any quit (ctrl+Q, File > Quit, the
  window's close) asked again leaves without saving.

## 0.2.0-beta (2026-12-02)

The MIDI update: hardware synths, MIDI files, MPE and controllers. Also a window
of its own.

### New

- **MIDI out to hardware.** A MIDI Out device sends a track's notes and
  controllers to a synth, lined up with what's heard; MIDI clock (start, stop,
  song position) per output port; an External Instrument plays a hardware synth
  as an instrument, its audio back through an input with the round trip as its
  latency.
- **MIDI in per track.** A MIDI track takes a port and channel (all by default),
  so several tracks hear and record different keyboards or channels at once.
- **Controller lanes in MIDI clips.** CC, pitch bend, pressure, program, 14-bit
  CC, RPN and NRPN lanes, drawn in the piano roll under the notes and recorded
  from a controller.
- **SysEx.** Edit > SysEx... (or `ctui-daw sysex`) receives a synth's dump into a
  `.syx` and sends one back a message at a time; SysEx markers in clips, recorded
  and played to MIDI Outs.
- **MIDI files.** `.mid` files open as projects, import into the song from the
  browser or `ctui-daw import`, and export with `ctui-daw export SONG OUT.mid`,
  File > Export MIDI... or a clip's menu.
- **MPE.** Per-note pitch, pressure and timbre curves in clips, edited in the
  piano roll, played by the Synth, FM, Sampler and Granular; recorded from an MPE
  controller; sent to MIDI Outs and plugins (VST3 note expressions, else MPE); in
  MIDI files both ways and read from `.dawproject`.
- **Plugins' MIDI.** Poly pressure, SysEx and program changes reach plugins;
  note-effect plugins work as MIDI effects.
- **A window of its own.** `-w` opens a Wayland window with ctui-daw's own frame:
  close, minimize and maximize, the menus, the transport and project in the
  middle, the audio load; kitty's colours when kitty is installed.

### Changed

- `export --range A-B` includes bar B, as `play --loop A-B` does: four bars from
  the top are `1-4` (they were `1-5`). A single bar, `A-A`, is a range for both.
- `ctui-daw library` without a ROOT reads the config's `projects` folder, as the
  screen does.
- A track that sends to hardware (a MIDI Out or External Instrument with a port)
  no longer freezes; it froze silence. A bounce of one says the hardware is
  missing from the file.
- A 14-bit controller lane written to a MIDI file reads back as one lane, not
  two.
- RPN and NRPN lanes in MIDI clips: recorded from a controller, read from and
  written to MIDI files, drawn in the piano roll ("CC, RPN or NRPN number..."
  takes `rpn 0` or `nrpn 9:82`; `cc14 1` makes a 14-bit CC lane by hand too), and
  sent to MIDI Outs. A controller's or file's CC 99 / 98 / 101 / 100 and data
  entry no longer make separate CC lanes.
- With `-w`, closing the window from the desktop asks about unsaved changes
  first, as quitting does, and the window's title follows the project.
- With `-w`, ctui-daw opens a window of its own first, with its own frame (the
  desktop's ctui-host window with `--ctui-host` instead, or when it can't open
  one).


## 0.1.0-beta (2026-11-28)

The first public release: a beta. It's been used daily for real projects, but it
hasn't met many other machines yet.

### What's in it

- **Arranging.** An Arrangement of audio, MIDI, group and return tracks (up to 12
  returns), clips that move, trim, split and duplicate without losing what's
  trimmed, time selections across tracks, and 500 steps of undo.
- **MIDI.** A piano roll with draw mode, velocities, quantize, a rubber band and a
  song key that can lock notes to a scale. MIDI recording with overdub and step
  input, from every keyboard PipeWire sees, hot plugged.
- **Audio.** Clips that stream from disk, with gain, fades, reverse, invert, swap,
  mono and normalize, none of which touch the file; warping by re-pitching, with
  warp markers; recording with latency correction, count-in and punch, and
  `ctui-daw latency` to measure an interface's round trip.
- **Takes.** Take lanes and comping, for audio and MIDI.
- **Mixing.** A mixer with faders, pans, meters, sends and pre / post returns;
  returns into groups; delay compensation over the whole graph.
- **Automation.** Lanes drawn or recorded from a knob, with shapes and eight
  curve types; tempo and meter changes, with ramps and a tempo lane.
- **Devices.** A synth, a four-operator FM synth, a sampler that reads SFZ, a
  granular instrument and a pad rack; EQs, dynamics, delay, reverb, a convolver
  with factory impulse responses, modulation, saturation, a vocoder and more;
  MIDI effects; five monitors (loudness, spectrum, notes and key, oscilloscope,
  vectorscope). The EQs, dynamics, multibands and others draw their parameters as
  handles in a picture. The full list is [docs/devices.md](docs/devices.md).
- **Racks.** Parallel chains, a chain selector, 8 macros and 8 modulators; audio
  racks split by band, mid / side or left / right; racks nest.
- **Plugins.** VST3 hosting, each plugin in a process of its own so a crash stays
  there, with its own editor; Windows VST3s under wine.
- **Import.** `.dawproject` and FL Studio projects (`.flp` and FL's zipped
  packages), with samples, mixers, plugins' states and automation where they
  carry over, and a report of what didn't.
- **Projects.** Plain JSON folders, an autosave every minute with recovery, packages
  (`.tar.gz`) to move them, presets for devices, racks and tracks, and a library
  that finds the racks and chains you reuse across projects.
- **Freeze, bounce, export.** Freezing, flattening and bouncing tracks; export to
  WAV or FLAC with stems, dither, sample rate conversion and peak or LUFS
  normalizing.
- **The command line.** Rendering, exporting, importing, packing and playing
  without the screen ([docs/cli.md](docs/cli.md)), and a man page.

### Compatibility

- The project format is version 1, promised for the 0.x series: later 0.x
  releases read every version 1 file ([docs/formats.md](docs/formats.md)). This build refuses a file from a newer
  format, or one naming a device it doesn't know, without touching it.
- A render is the same bits on every compiler and on both builds (AVX2 and
  `make ARCH=`'s SSE2).

### Known issues

- Only VST3 plugins are hosted. CLAP, VST2 and AU plugins in an imported project
  stay placeholders that keep their data and pass audio through.
- `.dawproject` is import only. Export writes WAV and FLAC only.
- The engine runs at the project's sample rate: a PipeWire graph held at another
  rate plays the song at the wrong speed.
- ctui-daw doesn't reconnect after PipeWire restarts.
- Keys can't be rebound.
- The master track's devices aren't shown on the screen.
- `export --range A-B` stops at the start of bar B, while `play --loop A-B` plays
  bar B too.
- `ctui-daw library` reads `~/Music/ctui-daw`, not the config's `projects`, unless
  given a ROOT.
- A plugin's state in an autosave is the last one it reported. What changed only
  in its editor isn't in an autosave until it reports a change.
