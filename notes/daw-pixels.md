# ctui-daw in pixels

(Moved from the repo ctui-daw grew in; session numbers are
HISTORY.md's.)

Asked for (session 99): actual 1:1 pixel graphics and interaction,
snapped optionally, for waveforms and automation -- tight automation and
telling sections of a waveform apart -- and ideas from other DAWs. Nothing
here is a technical source; it's for collecting ideas.

## What held it back

At 120 BPM and the default zoom a cell is 125 ms. A point's drag took its
time from the cell even with snap off, its value from braille dots (8 in
a 2-row lane); one point a column could be grabbed. The line was sampled
at half columns, so a pulse under 62 ms could vanish. The waveform: min /
max of both channels merged, two bars a cell -- pixels alone wouldn't tell
loud sections apart, hence RMS and bands. The Arrangement ignored fades;
the detail view can't zoom.

## Seen elsewhere

| Idea | Where |
|---|---|
| Spectral peaks / spectrogram colouring | REAPER (5.32), FL 21.1's waveforms (unconfirmed by frequency) |
| Log scale, rectified shape | Ardour |
| Vertical waveform zoom | REAPER, Cubase, Logic, Studio One (forum) |
| Sample-level view | Ardour; REAPER with sinc |
| One lane enlarged | Bitwig 6 Auto Zoom |
| A time range of automation | Bitwig 6, REAPER razor edits |
| Shapes, typed values, guide on a snap | Ableton |
| Pencil turned into curves | Bitwig 6 |
| Zero-crossing snap | Logic, WaveLab |

## The order, and what was decided

1. Upload test. 2. Pixel automation. 3. Pixel waveforms. 4. RMS and band
colours. 5. Per-track height with auto-enlarge. 6. Detail view zoom to
samples. 7. Automation
ranges, copy / paste, shapes. 8. Log scale, vertical zoom. (All built:
session 99.)

Decided: band colours, the track's colour the header / background as FL's;
a clash just gets another colour for now. Sample-level stays in the
detail view. Zoom is whole ticks a column and clips start on ticks (25
frames at 120 BPM, 48 kHz): sample-level needs a fractional zoom; exact
zero-crossing cuts would need the model changed, left alone.

## Measured

ctui's t=s images in kitty, 3444x2040 px of timeline, headless sway: a
lane 60 fps at 6 % of a core, every lane or one image 60 fps at 85 %, 30
fps at 44 %. The app must ask for CTUI_GFX_KITTY: otherwise no shm probe,
t=d, 7 fps.
