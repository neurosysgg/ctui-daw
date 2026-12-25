# The short names, in plain words

Most names here say what they hold (`track`, `n_frames`, `is_recording`).
Some stay short: the words of MIDI, of the plugin and file formats and of
the libraries, so that the code can be held against them; the letters inside
a formula; and the fields of the structs. This page says what those are, for
a reader who hasn't written audio code before. A struct's own comments say
more about its fields.

- [All over](#all-over)
- [Sound, in a few words](#sound-in-a-few-words)
- [Time](#time)
- [The project](#the-project)
- [The engine](#the-engine)
- [MIDI](#midi)
- [Effects](#effects)
- [Instruments](#instruments)
- [Formulas](#formulas)
- [The screen](#the-screen)
- [Pictures](#pictures)
- [Importers and files](#importers-and-files)
- [Drivers and plugins](#drivers-and-plugins)
- [Tests and tools](#tests-and-tools)
- [Fields with one or two letters](#fields-with-one-or-two-letters)
- [The screen's fields](#the-screens-fields)

## All over

| Name | What it is |
|---|---|
| `DAW_`, `daw_` | this repo's prefix; `CTUI_` is ctui's, `UDSP_`, `udsp_` c-µdsp's (the sound building blocks) |
| `g_...` | one for the whole file, not a function's own |
| `n_...`, `count` | how many of them |
| `cap`, `cap_...`, `..._cap` | how much there's room for |
| `len`, `..._len` | how much there is |
| `at`, `off`, `pos`, `idx`, `slot` | how far into something we are, or which one of a list |
| `[a, b)` in a comment | from a up to b, b itself not in it |
| `i` `j` `k`, `r` `c` | loop counters; a row and a column |
| `a`, `b` | the two things a function compares, or the two ends of a range |
| `x`, `y`, `w`, `h` | on screen: a place and a size. In sound code `x` is what goes in, `y` what comes out |
| `x0`, `y0`, `x1`, `y1` | a box's first corner and its last |
| `dx`, `dy`, `dt` | how far something moved: across, down, in time |
| `lo`, `hi`, `mid` | the lowest and highest, or the low and high part of a sound; the middle |
| `buf`, `out`, `cur`, `tmp` | a buffer; where the result goes; the place being read; something short-lived |
| `src`, `dst` | where a copy comes from, where it goes |
| `from`, `to` | the first one, and where to stop |
| `err`, `errlen`; `warn` | where a function writes why it failed, and the room there; the same for what it had to leave out |
| `why` | the reason, as text |
| `ok`, `bad`, `rc` | a function's result: it went well; it didn't; a number for either |
| `got`, `want` | what a call really gave, what was asked for |
| `was`, `prev`, `old` | what it was before |
| `ctx`, `user`, `arg` | the caller's own pointer: a callback gets it back untouched |
| `state` | a device's memory between blocks (`st` as a field) |
| `self` | the widget a function is called for |
| `seq`, `gen` | goes up with every change, so that a reader notices one |
| `hash`, `key` | a number made from something's content, to find it again |
| `ms`, `ns`, `secs` | milliseconds, nanoseconds, seconds |
| `oom` | out of memory |

## Sound, in a few words

| Name | What it is |
|---|---|
| sample | one number of a sound; also a recorded sound an instrument plays (`DAW_SAMPLE`) |
| `frame`, `frames` | one sample for the left and one for the right; how many of those |
| `rate` | frames a second, 48000 or so |
| block | the few hundred frames worked on at a time |
| `io` | a block that's changed in place: left, right, left, right, ... |
| `ch` | the channel: 0 left, 1 right (in MIDI: 0 to 15; in screen code: a character, or a cell's height) |
| `gain` | what a sound is multiplied by |
| `db` | a gain in decibels: 0 as it is, -6 about half, `-INFINITY` silence |
| `pan` | how far left or right |
| `hz`, `freq` | how many times a second: low is deep, high is bright |
| `peak`, `rms` | the loudest single sample; the average strength |
| `phase` | where in its turn something that repeats is |
| latency, `lat` | how many frames later a sound comes out than it went in |
| `quantum` | the driver's block |

## Time

| Name | What it is |
|---|---|
| `tick` | the project's time: 960 a beat (`DAW_PPQN`), whatever the tempo |
| `beat`, `bar` | what's counted; a group of them |
| `bpm`, `bpm_milli` | beats a minute; the same times 1000, a whole number |
| `tempo`, `map` | the tempo's changes, and the table that turns ticks into frames and back |
| `seg` | a stretch between two changes |
| `ramp` | a value (a tempo, a gain) that goes evenly from one to another |
| `t0`, `t1`; `f0` | a first and a last tick; a first frame |
| `num`, `den` | a time signature's or a fraction's upper and lower number |
| `tr` | the transport: whether it plays, where, how fast |
| `punch`, `loop` | the stretch that's recorded into, the one that's repeated |
| `swing`, `grid` | every second step a little late; the lines things snap to |

## The project

| Name | What it is |
|---|---|
| `project`, `song` | everything that's saved |
| `track`, `clip`, `note` | a row of the Arrangement; a stretch of notes or sound on it; one note |
| `chain` | devices one after another, with a mixer at the end |
| `rack` | a device that holds chains side by side |
| `device`, `type` | an instrument or an effect; what kind, with its functions |
| `param` | which knob, by number; `info` says its name and range |
| `norm`, `plain` | a knob's place from 0 to 1; its value in its own unit |
| `env`, `point` | an automation curve, one of its points (in sound code `env` is a volume's course) |
| `curve`, `shape` | how a line bends between two points; which kind of line |
| `send`, `ret` | how much of a track goes to a return track too; the return |
| `take`, `lane` | one recording of several; the row it or an automation is shown on |
| `ex`, `expr` | a note's own bends, pressure and such, while it sounds |
| `dim` | which of those |
| `mods`, `route` | a rack's modulators; which knob one moves, and how far |
| `warp`, `markers` | a sound stretched to follow the tempo; which place in it belongs to which tick |
| `history`, `merge` | undo and redo; changes with the same number are undone together |

## The engine

It turns the project into a plan, a flat list of steps, and runs that on the
realtime thread, which must never wait.

| Name | What it is |
|---|---|
| `engine` | what the driver calls for the next block |
| `plan` (`pl` as a field) | the list of steps a project comes to |
| `op` | one step: copy, mix, run a device, apply a gain |
| `inst` | a device at work in a plan: its state, its notes, its values |
| `score` | the project's notes and controllers, sorted by time |
| `event` (`ev`) | a note on or off, or a controller's value, at a frame |
| `proc` | all a device gets for one block |
| `shadow`, `live` | a value as the screen knows it; as the realtime thread does |
| `task`, `deps` | steps that belong together, for one thread; what has to be done before them |
| `pool` | the threads that share the work |
| `park` | a task that waits for a plugin in another process, taken up again later |
| `ahead` | tracks worked out before they're heard |
| `late`, `shift` | how many frames behind the rest something runs |
| `mout`, `mq` | MIDI on its way out to hardware |
| `cue` | the start of a sound file kept in memory, so that playing can begin there |
| `stream`, `ring` | a long sample read from disk as it plays; a buffer used round and round |
| `carry` | what's left over from the last block |
| `seed`, `rng` | what random numbers start from, and are made from: the same every time |
| `memo` | the last answer, kept in case the question comes again |
| `cr` | control rate: worked out once every few frames, not for each |
| `stem` | one track's sound on its own |
| `rt` | realtime |

## MIDI

| Name | What it is |
|---|---|
| `cc` | control change: a knob's or pedal's number and value |
| `rpn`, `nrpn` | more knobs, their number sent in two parts first |
| `msb`, `lsb` | a number's upper and lower half |
| `bend` | the pitch wheel |
| `mpe` | a channel for each note, so that each can bend by itself |
| `sysex` (`sx`) | a message only one maker's devices understand |
| `ump` | MIDI 2's packets |
| `d1`, `d2`, `data1`, `data2` | a message's two values: for a note, which key and how hard |
| `pitch`, `velocity` (`vel`) | which key (60 is C3 here), and how hard |
| `running` | a status byte left out because it's the last one again |
| `port`, `channel` | which plug, and which of its 16 channels |

## Effects

| Name | What it is |
|---|---|
| `dry`, `wet`, `mix` | the sound as it came in; as the effect made it; how much of which |
| `drive`, `makeup` | gain before the effect; gain after it, for what it took |
| `key` | in a compressor: the sound it listens to |
| `attack`, `release`, `hold` | how fast it reacts, how fast it lets go, how long it waits in between |
| `reduction` | how many dB it turns down now |
| `ahead` | a lookahead: how many frames early it knows what's coming |
| `line`, `tap` | a delay line: a sound's last moments, kept; a place it's read at |
| `fb` | feedback: how much of the output goes back in |
| `lfo` | a slow wave that moves a knob |
| `inc` | how far a phase moves each frame |
| `lp`, `hp`, `bp`, `ap` | a filter that lets the low, the high or the middle through; one that only shifts phases |
| `eq`, `band` | tone controls; one of them, or one range of pitches |
| `q` | how narrow a band is |
| `svf`, `zdf` | two ways of building a filter |
| `xo`, `cut` | a crossover: where a sound is split into low and high |
| `dc` | a sound's constant offset, which nobody hears and which is best removed |
| `os` | oversampling: working at a higher rate, for cleaner distortion |
| `ir` | impulse response: a room or a box recorded, for the convolver to copy |
| `parts`, `spectra`, `acc` | in the convolver: the response in pieces; those as frequencies; a sum being made |
| `fft` | turns a sound into its frequencies |
| `spread`, `width` | how different the left and the right are |
| `gm`, `gs`; `gl`, `gr` | gains of the middle and the side; of the left and the right |
| `glide` | a knob's change stretched over a few milliseconds, so that it doesn't click |
| `sd`, `sv`, `vd`, `vv` | stereoize: the shares of its delay and its diffuser; the two themselves |

## Instruments

| Name | What it is |
|---|---|
| `voice` | one note sounding |
| `osc`, `o1`, `o2` | an oscillator: what makes the wave; the synth's two |
| `amp`, `adsr` | a note's volume over time: attack, decay, sustain, release |
| `unison`, `detune` | several copies of a wave, a little out of tune |
| `op`, `algorithm`, `pm` | in the FM synth: one of its waves; which one moves which; how far a wave's phase is moved |
| `zone`, `region`, `pad` | the keys a sample is for; a drum's place in a kit |
| `root` | the key at which a sample sounds as it was recorded |
| `choke` | notes of one group stop each other, as an open and a closed hi-hat do |
| `grain` | in the granular synth: a snippet of the sample |
| `dst`, `src` in a matrix | which knob is moved, and by what |

## Formulas

The letters every book on sound uses.

| Name | What it is |
|---|---|
| `x`, `y` | what goes in, what comes out |
| `b0` `b1` `b2`, `a1` `a2` | a filter's factors: for the last three inputs, for the last two outputs |
| `g`, `k` | a filter's two settings: from its frequency, and from how much it rings; elsewhere `g` is a gain, `k` a factor |
| `w` | a frequency as an angle: how far round it goes in a frame |
| `u`, `t` | how far along something is, from 0 to 1 |
| `re`, `im` | a number with two parts, as a cosine and a sine: together a strength and a phase |
| `l`, `r`; `m`, `s` | left and right; what both have in common (the middle), and their difference (the side) |
| `e`, `d` | an envelope or an error; a difference |
| `gi`, `gc` | the gains of the sound itself and of its moved copy (phaser) |
| `t60` | how long a reverb takes to fall by 60 dB |
| `dB` to gain | 10 to the power of dB / 20 |
| `f0`, `f1` | a first and a last frame, or frequency |
| `4294967296.0f` | 2 to the 32: phases are whole numbers of 32 bits, so that a full turn wraps by itself |

## The screen

| Name | What it is |
|---|---|
| `screen` | all the window shows and remembers: the struct `SCREEN` |
| `comp` | the compositor: ctui's grid of characters |
| `row`, `col`, `rows`, `cols` | a place and a size in characters |
| `row0`, `col0`, `x0` | where a box begins |
| `geo` | where the parts of a picture are |
| `lay`, `lo` | a layout: where the devices and their knobs are |
| `sel`, `focus` | what's selected; what the keys go to |
| `drag`, `hit` | what's being dragged; what's under the mouse |
| `act` | what a key or a menu entry does |
| `look`, `pen`, `style` | the theme; what a line is drawn with; a character's colours |
| `fg`, `bg`, `dim` | the text's colour, the background's, a paler text's |
| `glyph` | one character as text (UTF-8) |
| `lanes` | the Arrangement's rows, tracks and automation alike |

## Pictures

| Name | What it is |
|---|---|
| `px`, `py` | a place in pixels |
| `rgba`, `pixels` | a picture, four bytes a pixel: red, green, blue, how solid |
| `cw`, `ch` | a character's width and height in pixels |
| `px_h`, `pw`, `ph` | a picture's height, and its width and height, in pixels |
| `img`, `image` | a picture the terminal holds |
| `peaks` | a waveform made small: the lowest and highest sample of each stretch |
| `lp` | what's drawn of a lane or a sample, and into what |
| `bits` | dots inside a character (braille), a bit each |

## Importers and files

| Name | What it is |
|---|---|
| `flp` | FL Studio's project; `ins` is an insert of its mixer, `pat` a pattern, `chan` a channel |
| `khs` | Kilohearts' plugins' settings |
| `dp`, `dawproject` | the open format several DAWs share: XML in a zip |
| `sfz` | a text file that says which sample goes on which key |
| `smf` | a standard MIDI file (`.mid`) |
| `syx` | a file of SysEx messages |
| `utrk` | utracker's song; `src/import/utrk/` keeps its names |
| `doc`, `node`, `item` | a file as it was read; a part of it |
| `kv` | a name and its value |
| `pid` | FL's number of a setting (elsewhere a process's) |
| `pack`, `tar`, `gz` | a project with its samples in one file |
| `vary`, `library` | an instrument used in several projects with small differences |

## Drivers and plugins

| Name | What it is |
|---|---|
| `pw`, `spa` | PipeWire, Linux's sound server, and its data's names |
| `wasapi`, `winmm` | Windows' sound, Windows' MIDI |
| `driver` | what calls the engine: a sound card, or none |
| `vst3`, `vst2` | the plugins' interfaces; their names are as in Steinberg's headers |
| `cid`, `iid` | which plugin; which interface of it |
| `obj`, `lpVtbl`, `refs` | a plugin's object, its functions, how many hold it |
| `host` | the side that loads plugins; ours runs them in a helper process |
| `bridge`, `link`, `conn` | our end of that; the connection between the two |
| `shm`, `block` | memory both can see |
| `wake`, `futex` | how one side tells the other there's work |
| `comp`, `proc`, `ctl`, `view` | a plugin's four faces: component, processor, controller, window |
| `nx` | note expression |
| `wine`, `winhost` | Windows' plugins on Linux, and the helper for them |

## Tests and tools

| Name | What it is |
|---|---|
| `SAN`, `TSAN` | builds that watch for memory and threading mistakes |
| `golden` | a result kept to compare with |
| `ref`, `worst` | what a result is held against; the largest difference |
| `rig` | what a test sets up to try something in |
| `out_a`, `out_b`, `run_a`, ... | the same thing rendered several ways |
| `path_a`, `path_b` | two files or folders |
| `checks` | how many things were checked |
| `g_sound`, `g_other`, `g_key` | a test's sound, one to compare it with, and the one a compressor listens to |
| `sandbox`, `sb` | a home folder of its own for a run |

## Fields with one or two letters

In the structs; they keep the names they have.

| Name | What it is |
|---|---|
| `n` | how many are in it |
| `p` | a device's settings, as set; elsewhere the project |
| `v` | a value, a modulator's or an instrument's voices |
| `m` | the meter the panel shows; the middle of a sound in the imager |
| `d` | a device, the driver, or a delay's times |
| `c` | a clip, or c-µdsp's compressor |
| `e` | the engine, an envelope, an event |
| `f` | an open file, or a filter |
| `g` | gains |
| `h` | a height, or the history |
| `k` | a compressor's key (`KEY`) |
| `q` | a filter's sections, a queue |
| `s` | the side of a sound; a text |
| `t` | a track, a type, a time |
| `u` | the undo step; the transient shaper's onsets |
| `w` | a width, or where a ring is written next |
| `x` | a place across; an export |
| `st` | a device's state, or an open file's details |
| `sm` | the smoothers, one a knob |
| `ex` | a note's expressions |
| `dt`, `yb`, `th`, `sh` | the delay's times, its band, its tone filters' settings and memory |
| `xf` | a crossfade |
| `ov` | an oversampler |
| `mb`, `cb`; `mf`, `cf` | the vocoder's filter banks for the voice and for the synth; what follows their levels |
| `hs`, `hm`, `os`, `om`, `oh` | the imager's memory of the side and the middle; its filters' outputs |
| `hb` | the phaser's Hilbert filters, which give a sound its second part (`im`) |
| `vs` | reads between two samples |
| `u0`, `f0` | a warped stretch's first tick and frame in the sample |
| `vb` | each voice's sound before its filter |
| `in`, `out` | what comes in, what goes out: buffers, or their smoothed gains |
| `hw` | the hardware inputs a device takes |
| `mo`, `mq` | a device's MIDI for hardware; all of it, waiting to be sent |
| `r0`, `n_r` | the first route of a modulated knob, and how many |
| `tr` | the transport |
| `go` | the threads may start |

## The screen's fields

`SCREEN` (`src/ui/screen/screen_state_internal.h`) holds these; most are a
small struct of their own.

| Name | What it is |
|---|---|
| `p`, `e`, `d`, `h` | the project, the engine, the driver, the history |
| `px` | a character's size in pixels, and whether pictures can be shown |
| `lo` | the device view's layout |
| `br`, `pk`, `pj` | the browser, the device picker, the list of projects |
| `sx` | the SysEx box |
| `cz` | the sample view, zoomed in |
| `fm` | the FM editor |
| `tl`, `td` | the tempo lane, a drag in it |
| `cd`, `nd`, `vd`, `ld` | a drag of a clip, of a note, of a velocity, of a lane's point |
| `ad`, `md`, `he` | a drag of an automation, in the mixer, of a track's height |
| `dp`, `dt` | how far a dragged note went: in pitch, in time |
| `rs`, `rb` | the time selected, the one copied |
| `ex`, `mx`, `nf`, `fz` | the boxes for export, for MIDI export, for the project's info, a freeze going on |
| `st` | the engine's state as last asked |
