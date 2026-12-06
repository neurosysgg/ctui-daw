# Importing

Each format is read once into a project; the native format stays `project.json`.
The command line imports at 48 kHz, the browser at the open project's rate. There
are three ways in, the same for each file:

- as SONG on any command ([cli.md](cli.md)), which imports into the cache each time;
- `ctui-daw import FILE FOLDER` (`save` for a `.utrk`);
- the browser's Enter, which imports into a new folder under the projects folder
  and opens it. A MIDI file is the exception: Enter puts it into the open song
  (below).

## import.txt

What doesn't come across is a line of a report, so nothing goes quietly. It's
printed on stderr, and saved as `import.txt` in the project's folder.

## .dawproject

A zip holding `project.xml`, its audio and its plugins' states.

| Comes across | How |
| --- | --- |
| Tracks | nested ones as groups, the master, effect tracks as returns (up to 12). One inside a group becomes a return into that group; sends to it from outside the group are reported and dropped |
| Mixer | volume, pan, mute, solo, sends to return tracks |
| Tempo and time signature | with changes; linear points as ramps |
| Markers | on the ruler |
| `metadata.xml` | the [project info](manual.md#project-info): title, artist, album, genre, year, comment, copyright, website (others, such as the composer, are left out) |
| MIDI clips | nested clips flattened into the outer one's window, loops unrolled |
| Per-note expressions | transpose, pressure (and poly pressure) and timbre as the note's [curves](manual.md#a-notes-expressions); a hold point a step, the rest linear |
| Audio clips | placed, with gain and fades (linear), converted to the project's rate. Warped ones play Re-Pitch |
| Automation | a mixer's volume, pan and sends, as lanes |
| Equalizer, Compressor, NoiseGate, Limiter | Parametric EQ, Compressor, Gate, Limiter |
| VST3 plugins | played if installed, their state read from the file's `.vstpreset` |
| CLAP, VST2, AU, another DAW's built-ins | placeholders keeping name, id and state file ([plugins.md](plugins.md)) |

| Doesn't | What happens |
| --- | --- |
| Other automation, the master's clips and automation | not imported |
| A clip's own envelopes | not imported; a gain envelope gives its first value |
| Other per-note expressions (gain, pan, formant, pitch bend) | not imported |
| Pitch-keeping warps | played Re-Pitch |
| A looped audio clip's repeats | played once |
| A loop repeated more than 4096 times, or past 262144 repeats over the whole file | cut there, and reported |
| Disabled clips, video, clip slots, scenes | dropped |
| An Equalizer past 8 bands | the first 8 |
| A Compressor's auto makeup | off |
| Sends into something other than a return | dropped |

## FL Studio

An `.flp`, or FL's zipped package of one with its samples.

Samples are looked for by file name in the zip, then beside the `.flp`, then at
FL's own path re-rooted below each folder the `.flp` is in, with the drive letter
dropped.

| Comes across | How |
| --- | --- |
| Tempo, time signature and its changes, markers | |
| Project info | the [project info](manual.md#project-info): title, author as the artist, genre, URL, the comments as text |
| Channels | a track each |
| Patterns on the first arrangement's playlist | a MIDI clip per channel; a layer's notes on each of its channels |
| Audio clip channels | audio tracks: offset, fades (linear), gain; a stretched one as a warped clip |
| Muted playlist items | muted clips |
| Sampler channels | the Sampler, one-shot unless it loops or its volume envelope is on |
| Mixer inserts | group tracks; one fed by a single channel is flattened onto that track; send buses as returns (up to 12) |
| Slots | the chain. A slot that's off is bypassed; a mix below 100 % is a dry / wet FX Rack |
| Faders, pans, mute, solo, route levels, sends | a second route as a Receive |
| Sidechain routes | keying the target's first effect that takes one |
| The inserts' own EQ | Parametric EQ |
| Automation clips, patterns' recorded values | lanes: a channel's volume and pan, a fader, a send, a plugin's parameter, a slot's switch or mix |
| Tempo automation | the tempo map |
| VST3 plugins not replaced below | played if installed; the state kept as a `.vstpreset` |

| Doesn't | What happens |
| --- | --- |
| The master's automation | left out |
| Other arrangements | only the first is imported |
| Slides, per-note pan, fine pitch, mod X / Y | left out |
| An audio clip's pitch | left out |
| Reversed audio clips and samples | play forwards |
| A stretch that keeps pitch | played re-pitched, at the right speed |
| An insert's stereo separation, polarity, L-R swap | left out |
| VST2s and FL's own plugins not replaced below | placeholders keeping their state |
| A sampler channel's volume envelope | the Sampler's own envelope |

### Consolidated parts

`ctui-daw import --live` plays a consolidated render from its MIDI: a render named
"NAME (consolidated).wav" with muted pattern items under it is muted and they play.
A render with nothing under it plays as it was.

### Plugins replaced by built-in devices

The state is read and the plugin becomes these devices, parameters mapped, their
automation carried over. What can't be mapped is a line of `import.txt`, and a state
that's past what the device can do stays a placeholder.

`ctui-daw import --keep-plugins` keeps Kilohearts' and iZotope's VST3s as themselves.

The plugins below are named here; elsewhere -- commit messages, the device
names on screen -- they are "the reference plugin" ("the reference multiband
compressor", ...), and this table is the key.

FL Studio's own:

| Plugin | Becomes |
| --- | --- |
| Fruity Parametric EQ 2 | Parametric EQ |
| Fruity Limiter | Limiter, or Compressor in its compressor mode |
| Fruity Reeverb 2 | Reverb in a dry / wet rack |
| Fruity Delay 2 | Delay in a dry / wet rack |
| Fruity Compressor | Compressor |
| Fruity Soft Clipper | Saturation |
| Fruity Balance, Fruity Stereo Enhancer | Gain Tool |
| Vocodex | Vocoder, and a Limiter for its Soundgoodizer |
| Patcher | FX Rack, a chain per way through; a graph past chains side by side stays a placeholder |

Others:

| Plugin | Becomes |
| --- | --- |
| Xfer OTT | Multiband Compressor |
| Xfer LFOTool | Duck, keyed by a kick's audio, for a plain volume duck in a project with a kick. Otherwise an FX Rack whose drawn LFO moves a Gain Tool's level or pan. A retriggered one takes its notes from the FL MIDI Out channel on its port |
| Xfer SerumFX | Multi FX |
| mda Overdrive | Saturation |
| iZotope Ozone Imager 2, Imager 1 | Gain Tool |
| iZotope Ozone 11 Imager | Stereo Width |
| iZotope Ozone 11, its Equalizer | a rack of its modules: Parametric EQ, Multiband Compressor LP, Feedback Compressor, Mastering Limiter. Other modules are placeholders |

Kilohearts, as plugins or as snap-ins inside a container:

| Plugin | Becomes |
| --- | --- |
| Multipass, Snap Heap | FX Racks, with their macros |
| Disperser | Dispersion |
| Limiter | Limiter |
| Distortion | Saturation |
| Bitcrush | Bitcrush |
| Convolver | Convolver |
| Gain, Stereo | Gain Tool |
| Dynamics | Dynamics |
| Filter, Formant Filter | Parametric EQ |
| Delay | Delay |
| Chorus | Chorus |
| Ensemble | Ensemble |
| Reverb | Reverb |
| 3-Band EQ | 3-Band EQ |
| Carve EQ | Graphic EQ |
| Phaser, Flanger | Phaser-Flanger |
| Reverser | Reverser |
| Frequency Shifter | Shifter |
| Transient Shaper | Transient Shaper |
| Pitch Shifter | Pitch Shifter |

The rest of Kilohearts' modules stay placeholders: Clipper, Comb Filter, Compactor,
Slice EQ, Faturator, Phase Distortion, Phase Plant, Resonator, Shaper, Trance Gate,
Shaper Table. A Convolver's factory impulse is looked for under the Impulses folder's
`User/Kilohearts`, by its factory path; not found, it stays a placeholder.

## SFZ

A parser of its own for the part of SFZ that maps samples, loaded onto the Sampler.
`ctui-daw map FILE.sfz` prints what it becomes.

| Comes across | |
| --- | --- |
| Headers | `<control>`, `<global>`, `<master>`, `<group>`, `<region>`, each level's opcodes inherited |
| Preprocessor | `#define $NAME`, `#include` (8 deep, 256 in all), comments |
| Mapping | `sample`, `default_path`, `key`, `lokey`, `hikey`, `pitch_keycenter`, `lovel`, `hivel` |
| Pitch | `transpose`, `tune`, `pitch_keytrack` |
| Level | `volume`, `pan`, `amp_veltrack`, `ampeg_attack`, `ampeg_decay`, `ampeg_sustain`, `ampeg_release` |
| Playback | `offset`, `end`, `loop_mode`, `loop_start`, `loop_end` |
| Round robins and layers | `group`, `off_by`, `seq_length`, `seq_position`, `lorand`, `hirand`, `trigger` |

`loopmode`, `loopstart`, `loopend` and `offby` are read too. Note names are SFZ's:
`c4` is 60. The envelope is the first region's. A sample's own loop plays continuously
when the file doesn't set `loop_mode`.

Everything else (modulation, CC triggers, effects, curves) is skipped and counted.

## Folders of samples

`shift+Enter` in the browser, or `ctui-daw map FOLDER`. File names are read as tokens:
`v3`, `vel3` or `#3` a velocity layer; `rr2` a round robin; `C4` or `F#2` a note; a last
number an index; words like `soft` or `pp` a layer. One sound becomes one instrument
across the keys, its roots from the files' `smpl` chunks or found by pitch detection.
Several sounds become a kit, on General MIDI's notes by name, for a Pad Rack.

## MIDI files

A Standard MIDI File (`.mid`, `.midi`, `.smf`, `.kar`), format 0, 1 or 2.

- **Tracks.** Each of the file's tracks that plays something becomes a MIDI track
  with the built-in Synth on it, named by the track's name (else its instrument's
  name, else "Track N"). A format 0 file is split by channel ("Channel N"). In a
  format 1 file a track's channels play as one, and the report says so. A track
  of tempos and markers alone (a conductor track) makes no track.
- **Clips.** One clip a track, from the start to the end of the bar its last
  event is in.
- **Notes.** A note off ends the earliest note on of its pitch and channel, and
  an on at velocity 0 is an off. While the sustain pedal (CC 64) is down, notes
  are held to its release, the way recording does it; CC 120 and 123 end what's
  sounding. A note still on at its track's end ends there.
- **Controllers.** CCs (not the pedal or the channel modes, 120 and up), pitch
  bend, channel pressure and program changes go into the clip's
  [controller lanes](manual.md#controller-lanes), each value held to the next.
  Bank select is CC 0 and 32 lanes. A CC 0-31 with its LSB (32 up) straight
  after it is one 14-bit lane. An RPN's or NRPN's number (CC 101 / 100, 99 / 98)
  and its data entry (CC 6, its LSB 38 straight after it) are that parameter's
  lane, as [recording](manual.md#recording-midi) reads them. Poly pressure isn't
  taken (the report counts it).
- **MPE.** A file that has MPE's configuration message (RPN 6 on channel 1 or 16)
  is read as that zone: the zone's note channels' pitch bend (over the bend range
  an RPN 0 on one of them sets, else 48), pressure (channel or poly) and CC 74
  become the [curves](manual.md#a-notes-expressions) of the notes sounding there,
  starting from the channel's values at each note's on. The master channel's
  messages are lanes as above, and the configuration makes none. A format 0
  file's zone is one track ("MPE"). The report names the zone.
- **SysEx** goes into the clip's SysEx lane. A message sent in packets (an `F0`
  event, then `F7` ones) is joined; other `F7` events (escapes) are skipped.
- **Time.** The tempo map comes across exactly, with its time signatures. Markers
  become markers. A file timed in SMPTE frames plays at 120 BPM, its tempos
  ignored.
- **Key.** The first key signature becomes the song's
  [key](manual.md#the-songs-key), major or minor. The song has one key, so a
  later change of key is left out, and the report counts it.
- **Damage.** A track cut short keeps what came before the cut. Bytes that make no
  event are skipped. The report counts both.

From the browser, Enter puts the file into the open song at the cursor. A file of
one track becomes a clip on the selected MIDI track, or on a new track if none is
selected. The Synth goes on the track if its chain is empty. A file with more tracks
adds each as a new track. The song's tempo and key stay: the notes keep their beats.
shift+Enter imports the file as a project of its own, with its tempo map and key,
into a new folder under the projects folder, and opens it. From the command line,
`ctui-daw import FILE.mid FOLDER` makes the project in FOLDER.

The other way, File > Export MIDI... and `ctui-daw export SONG OUT.mid` write a
MIDI file ([manual.md](manual.md#midi-files)). Read back in, it gives the same
notes, controllers, SysEx, note expressions, tempo map and key, though a lane's first
value now comes at its clip's start.

## .utrk

utracker's songs. A MIDI track per lane with a tracker voice (oscillator or
sample), the lane's effects as devices, its gain as the track's volume, and the order's
patterns as one clip per lane. The tempo is kept exactly, so a render at 48 kHz is the
same, to the bit, as `tracker_core SONG --export`. Automation isn't taken, and a lane's
sample that doesn't load leaves the lane silent; both are warned about.

Tracker voices and tracker gain are devices for this format only, and aren't offered
on the screen.
