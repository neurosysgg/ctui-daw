#!/usr/bin/env python3
"""The golden renders of tests/utrk_test.c: utracker, rendered by an
independent implementation.

utracker's tools/verify_utracker_export.py checks `tracker_core --export`
against a reference renderer of its own -- numpy float32, the Q32 phase
accumulator, the linear interpolation, the 144-frame envelope, the lane
gains, the mixer's clamp, the 16-bit quantizer, reimplemented from the C
rather than shared with it -- and the export matches it **bit for bit**.
That reference is copied here unchanged (between the two markers), so
the same fixture song rendered by ctui-daw's engine can be held to the
same standard: tests/utrk_test.c imports tests/data/utrk/fixture.utrk,
renders it and compares every sample with fixture.pcm.

Two fixtures, as utracker's has: GAINS (nothing clips: a clipped sample is
32767 whatever produced it, so the comparison would go blind where the
signal is largest) and HOT_GAINS (9 % of the samples in the clamp,
which a render has to reproduce too).

Run it only to regenerate the files (needs numpy):
    tools/utrk_golden.py [tests/data/utrk]
"""
import os
import struct
import sys

import numpy as np

RATE = 48000
CHANNELS = 2
ENV_FRAMES = 144

f32 = np.float32

# ---- copied from utracker's tools/verify_utracker_export.py ---------------

# 128 BPM at 24 ticks/beat is 937.5 frames per tick -- deliberately NOT a
# whole number. A tempo that divided evenly would let a renderer that
# threw the Q16 remainder away agree with one that carried it, and the
# carry is exactly the kind of thing an offline path can get wrong on its
# own while the live path stays right.
BPM = 128
TICKS_PER_BEAT = 24
ROWS_PER_BEAT = 4
ROWS = 16
TICKS_PER_ROW = TICKS_PER_BEAT // ROWS_PER_BEAT       # 6
PATTERN_TICKS = ROWS * TICKS_PER_ROW                  # 96
FPT_Q16 = (60 * RATE << 16) // (BPM * TICKS_PER_BEAT)  # 61440000

# relative to the .utrk: tests/data/utrk/, copied from utracker's samples
SINE = "sine1k.wav"
KICK = "kick.wav"

# `root` is the note at which a sample plays unpitched.
LANES = [
    {"name": "sine", "sample": SINE, "root": 60},
    {"name": "kick", "sample": KICK, "root": 60},
    {"name": "tri", "wave": "triangle"},
]

# Two gain sets, in milli-units as the file writes them, because they
# test different halves of the mix.
#
# GAINS is chosen so the three lanes together never reach full scale.
# That is not politeness: a clipped sample is 32767 whatever produced
# it, so every clipped region matches trivially and the comparison goes
# blind exactly where the signal is largest.
#
# HOT_GAINS then drives the same song into the clamp on purpose, because
# the clamp is part of what an export has to reproduce -- kernel/audio.c
# clamps a group's sum before the master mix sees it, so a bounce that
# summed without clamping would be a bounce that is louder and cleaner
# than what the speakers played.
GAINS = [400, 350, 250]
HOT_GAINS = [1000, 1000, 1000]

# (lane, tick, note, volume). Ticks deliberately off the row grid in
# places: the transport counts frames, so a note at tick 17 lands at
# frame 15937 and not at a multiple of anything. A renderer that
# quantized events to rows -- or to its own block -- would pass every
# spectral test and fail this.
EVENTS = [
    (0, 0, "C-4", 100),   # at root: step is exactly 1.0
    (1, 0, "C-4", 100),
    (2, 0, "A-3", 80),
    (0, 17, "G-4", 75),   # +7 semitones, and off the row grid
    (1, 24, "C-3", 100),  # -12: step exactly 0.5
    (2, 24, "off", 0),    # a real note-off, not an empty cell
    (0, 41, "C-5", 50),   # +12: step exactly 2.0
    (2, 48, "E-4", 100),
    (1, 55, "C-4", 90),
    (0, 66, "off", 0),
    (2, 72, "A-4", 60),
    (1, 84, "C-2", 100),  # -24: step exactly 0.25
]

NOTE_LETTER = "CCDDEFFGGAAB"
NOTE_SHARP = "-#-#--#-#-#-"
SEMITONE_Q20 = [1048576, 1110928, 1176987, 1246974, 1321123, 1399681,
                1482910, 1571089, 1664511, 1763488, 1868350, 1979448]
C_MINUS1_UHZ = 8175799


def note_number(text):
    """utrk_note_parse(): "C-4" -> 60, "off" -> 255."""
    if text == "off":
        return 255
    for pc in range(12):
        if NOTE_LETTER[pc] == text[0] and NOTE_SHARP[pc] == text[1]:
            return (int(text[2]) + 1) * 12 + pc
    raise ValueError(f"not a note: {text!r}")


def note_millihz(note):
    """user/utracker/song.c's utrk_note_millihz(), integer for integer."""
    v = (C_MINUS1_UHZ * SEMITONE_Q20[note % 12]) >> 20
    v <<= note // 12
    return v // 1000


def pitch_ratio_q32(semitones):
    """utrk_pitch_ratio_q32(): floor division on the octave, table on the
    pitch class, so an octave is an exact shift."""
    oct_, pc = divmod(semitones, 12)  # Python's divmod already floors
    ratio = SEMITONE_Q20[pc] << 12
    if oct_ > 0:
        ratio <<= min(oct_, 20)
    elif oct_ < 0:
        ratio >>= min(-oct_, 40)
    return ratio


def song_text(gains=None):
    """The .utrk the guest parses. Generated rather than checked in: a
    hand-kept copy of the table above is a copy that drifts, and the
    drift would show up as a test that quietly stopped checking the
    song it claims to."""
    out = [
        "# Generated by tools/utrk_golden.py (from utracker's",
        "# tools/verify_utracker_export.py). Every number here also feeds",
        "# the reference render beside it, which is the point.",
        "",
        "utracker 1",
        f"bpm {BPM}",
        f"ticks_per_beat {TICKS_PER_BEAT}",
        f"rows_per_beat {ROWS_PER_BEAT}",
        "",
    ]
    gains = gains or GAINS
    for i, ln in enumerate(LANES):
        bits = [f"lane {i}", f"name={ln['name']}"]
        if "sample" in ln:
            bits.append(f"sample={ln['sample']}")
            bits.append(f"root={note_name(ln['root'])}")
            bits.append("loop=off")
        else:
            bits.append(f"wave={ln['wave']}")
        bits.append(f"gain={gains[i]}")
        out.append(" ".join(bits))
    out += ["", f"pattern 0 rows={ROWS}"]
    for lane, tick, note, vol in EVENTS:
        out.append(f"  ev {lane} {tick} {note} {vol}")
    out += ["", "order 0", ""]
    return "\n".join(out)


def note_name(n):
    return f"{NOTE_LETTER[n % 12]}{NOTE_SHARP[n % 12]}{n // 12 - 1}"


# --------------------------------------------------------------------------
# The reference renderer: user/utracker/{sampler,engine}.c and
# user/utone/osc.c, reimplemented in numpy float32.
# --------------------------------------------------------------------------

def read_wav(path):
    """Canonical PCM only, and int16 -> float exactly as
    user/umus/decoders/wav.c's convert_sample() does it: `(float)v /
    32768.0f`. Both halves matter -- a reference that scaled by 32767
    would be off by one part in 32768 on every single sample."""
    with open(path, "rb") as f:
        data = f.read()
    if data[:4] != b"RIFF" or data[8:12] != b"WAVE":
        raise ValueError(f"{path}: not a RIFF/WAVE file")
    pos, fmt, pcm = 12, None, None
    while pos + 8 <= len(data):
        cid = data[pos:pos + 4]
        clen = struct.unpack("<I", data[pos + 4:pos + 8])[0]
        body = data[pos + 8:pos + 8 + clen]
        if cid == b"fmt ":
            fmt = struct.unpack("<HHIIHH", body[:16])
        elif cid == b"data":
            pcm = body
        pos += 8 + clen + (clen & 1)
    if fmt is None or pcm is None:
        raise ValueError(f"{path}: missing fmt or data")
    tag, channels, rate, _byte_rate, _align, bits = fmt
    if tag != 1 or bits != 16:
        raise ValueError(f"{path}: only 16-bit canonical PCM here (tag {tag}, "
                         f"{bits} bits)")
    ints = np.frombuffer(pcm, dtype="<i2")
    frames = len(ints) // channels
    frames_f = ints[:frames * channels].astype(f32) / f32(32768.0)
    return {"frames": frames_f.reshape(frames, channels),
            "frame_count": frames, "rate": rate, "channels": channels}


def render_sampler(smp, note, root, n):
    """utrk_sample_render() for a one-shot, vectorised.

    The stepping is integer Q32, so it is exact; only the interpolation
    is float, and it is written in the source's own order --
    `a + (b - a) * frac`, two roundings, not one fused one."""
    out = np.zeros((n, 2), dtype=f32)
    if n == 0:
        return out, 0
    # utrk_sample_note_on(): the transposition and the rate conversion
    # are a multiply and a divide in that order, NOT folded into one
    # shifted expression -- sampler.c's own comment records the 64-bit
    # overflow that spelling caused.
    step = pitch_ratio_q32(note - root) * smp["rate"] // RATE
    step = min(step, 64 << 32)
    if step == 0:
        return out, n
    pos = np.arange(n, dtype=np.int64) * np.int64(step)
    idx = pos >> 32
    # The one-shot end test, verbatim: `(pos >> 32) + 1 >= frame_count`.
    live = idx + 1 < smp["frame_count"]
    n_live = int(np.count_nonzero(live))
    if n_live == 0:
        return out, 0
    idx = idx[:n_live]
    frac = (pos[:n_live] & 0xFFFFFFFF).astype(f32) * f32(1.0 / 4294967296.0)
    src = smp["frames"]
    a = src[idx, 0]
    b = src[idx + 1, 0]
    left = a + (b - a) * frac
    if smp["channels"] == 2:
        a1, b1 = src[idx, 1], src[idx + 1, 1]
        right = a1 + (b1 - a1) * frac
    else:
        right = left
    out[:n_live, 0] = left
    out[:n_live, 1] = right
    return out, n_live


def render_triangle(note, phase0, n):
    """utone_bank_render() for a triangle at amplitude 1000 in a bank at
    amplitude 1000 -- which is what engine.c's init_lanes() sets.

    Triangle and not sine on purpose: osc.c band-limits the saw and the
    square with a polyBLEP and approximates the sine with a five-term
    polynomial, and reproducing either here would be reproducing an
    implementation rather than checking one. The triangle is naive by
    design (osc.c says why), so its exact value is two multiplies."""
    inc = (note_millihz(note) << 32) // (RATE * 1000)
    # int64 and not uint64: numpy silently promotes a uint64 mixed with a
    # Python int to float64, which would quietly cost the low bits of a
    # 32-bit phase. The values here (n * inc < 2^41) never come near the
    # int64 ceiling, and the mask below is what makes it a uint32 again.
    k = np.arange(n, dtype=np.int64)
    phase = (np.int64(phase0) + k * np.int64(inc)) & np.int64(0xFFFFFFFF)
    t = phase.astype(np.uint32).astype(f32) * f32(1.0 / 4294967296.0)
    v = np.where(t < f32(0.5), f32(4.0) * t - f32(1.0), f32(3.0) - f32(4.0) * t)
    v = v.astype(f32)
    # osc_amplitude 1000 -> `(float)1000 * 0.001f`, then the bank's own.
    v = v * (f32(1000.0) * f32(0.001))
    v = v * (f32(1000.0) * f32(0.001))
    v = np.clip(v, f32(-1.0), f32(1.0)).astype(f32)
    next_phase = (phase0 + n * inc) & 0xFFFFFFFF
    return np.stack([v, v], axis=1).astype(f32), next_phase


def envelope(env0, target, n):
    """render_lane()'s per-sample ramp, scalar float32 and in its order.

    Not `env0 + k*step` vectorised: 144 float32 additions of 1/144 do
    not land where one multiply does, and the whole point of this file
    is to be the same arithmetic rather than the same intent. It is only
    ever ~144 steps before the value settles, so the loop below runs the
    ramp and then fills."""
    step = f32(1.0) / f32(ENV_FRAMES)
    out = np.empty(n, dtype=f32)
    env = f32(env0)
    tgt = f32(target)
    i = 0
    while i < n and env != tgt:
        if env < tgt:
            env = f32(env + step)
            if env > tgt:
                env = tgt
        else:
            env = f32(env - step)
            if env < tgt:
                env = tgt
        out[i] = env
        i += 1
    out[i:] = env
    return out, float(env)


def render_reference(samples, loops=1, tail_ms=1000, gains=None,
                     ignore_gain=False, ignore_pitch=False, ignore_env=False):
    """The whole song, as export_song() renders it.

    The three `ignore_*` switches exist to be WRONG. Each disables one
    thing the export does, so the caller can assert that the resulting
    reference does not match the guest's file -- which is what turns
    "the two agree" from a statement about two programs into a statement
    about one of them being right."""
    gains = gains or GAINS
    song_ticks = PATTERN_TICKS * loops
    song_frames = (song_ticks * FPT_Q16) >> 16
    total = song_frames + tail_ms * RATE // 1000

    # Every event, as an absolute frame. Tick t fires at
    # floor(t * frames_per_tick_q16 / 65536) -- the transport's own
    # arithmetic, not an approximation of it (see export_song()).
    sched = [[] for _ in LANES]
    for t in range(song_ticks):
        pt = t % PATTERN_TICKS
        frame = (t * FPT_Q16) >> 16
        for lane, tick, note, vol in EVENTS:
            if tick == pt:
                sched[lane].append((frame, note, vol))
    # The song's end releases every lane, exactly as the tail does.
    for lane in range(len(LANES)):
        sched[lane].append((song_frames, "off", 0))

    mix = np.zeros(total * 2, dtype=f32)
    for li, cfg in enumerate(LANES):
        buf = np.zeros((total, 2), dtype=f32)
        env, target = 0.0, 0.0
        voice = None       # (note, frames_played) for a sampler lane
        phase = 0
        smp = samples.get(cfg.get("sample"))

        marks = sched[li] + [(total, None, None)]
        for (start, note, vol), (nxt, _, _) in zip(marks, marks[1:], strict=False):
            if note == "off":
                target = 0.0
            elif note is not None:
                n = note_number(note)
                # `(float)e->volume * 0.01f`, in float32 and in that
                # order. Spelling it `vol * 0.01` in Python's float64
                # and narrowing afterwards is a different number for
                # volumes 80 and 60 -- one ULP, which is invisible
                # everywhere except in a comparison that demands
                # bit-equality, where it cost twenty samples.
                target = 1.0 if ignore_env else f32(vol) * f32(0.01)
                if smp is not None:
                    voice = (n, 0)
                else:
                    phase = 0
                    voice = (n, 0)
            span = nxt - start
            if span <= 0:
                continue

            if smp is not None:
                if voice is None:
                    src = np.zeros((span, 2), dtype=f32)
                else:
                    n, played = voice
                    root = n if ignore_pitch else cfg["root"]
                    # Rendered from the voice's own start so the Q32
                    # position is continuous across an event boundary
                    # that did not restart it, then sliced.
                    whole, _ = render_sampler(smp, n, root, played + span)
                    src = whole[played:played + span]
                    voice = (n, played + span)
            else:
                if voice is None:
                    src = np.zeros((span, 2), dtype=f32)
                else:
                    src, phase = render_triangle(voice[0], phase, span)

            if ignore_env:
                env_arr = np.ones(span, dtype=f32)
                env = 1.0
            else:
                env_arr, env = envelope(env, target, span)
            buf[start:nxt] = src * env_arr[:, None]

        gain = f32(1.0) if ignore_gain else f32(gains[li]) * f32(0.001)
        mix += (buf * gain).reshape(-1)

    mix = np.clip(mix, f32(-1.0), f32(1.0)).astype(f32)
    return quantize(mix), total


def quantize(mix):
    """user/utracker/wavout.c's utrk_wav_pcm16(): scale by 32767, round
    ties away from zero, truncate toward zero, clamp."""
    v = mix * f32(32767.0)
    v = v + np.where(v >= f32(0.0), f32(0.5), f32(-0.5)).astype(f32)
    q = v.astype(np.int32)
    return np.clip(q, -32768, 32767).astype(np.int16)



# ---- end of the copy -------------------------------------------------------


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "..", "tests", "data", "utrk")
    samples = {p: read_wav(os.path.join(out, p)) for p in (SINE, KICK)}
    for name, gains in (("fixture", GAINS), ("fixture-hot", HOT_GAINS)):
        with open(os.path.join(out, name + ".utrk"), "w") as f:
            f.write(song_text(gains))
        pcm, frames = render_reference(samples, gains=gains)
        pcm.astype("<i2").tofile(os.path.join(out, name + ".pcm"))
        clipped = int(np.count_nonzero(np.abs(pcm.astype(np.int32)) >= 32767))
        print(f"{name}: {frames} frames, {clipped} samples at full scale")


if __name__ == "__main__":
    main()
