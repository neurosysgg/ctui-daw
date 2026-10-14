# ctui-daw -- history

The session log, newest first. The study behind it: ctui-wm's
`notes/daw.md`; ctui-wm's HISTORY.md has the matching entries (its
session numbers in brackets).

## Session 1 (2026-10-14) [ctui-wm 215]: d0

The user's calls before it (notes/daw.md "The user's calls (session
215)"): resampling / stretch / sounds our own code, on c-µdsp's vector
work; ctui-daw the Linux version and µOS's DAW's study; the DSP blocks
in c-µdsp; Ableton's groups and racks in the model from the start.

**c-µdsp's synthesis half** (c-µdsp 427f161): µOS's utone oscillator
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

**The golden**: µOS's verify_utracker_export.py checks tracker_core's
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
import shape, effects, the goldens). µOS's song.c had a ternary with
identical branches (`-Wduplicated-branches`), simplified in the copy.
