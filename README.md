# MPCtakt

Drum sampler plugin for Akai MPC standalone (target: MPC Live III), by transistor2441.

**Status: PROTOTYPE 0.2** - 16 sample instruments, played by MIDI notes. Not the final product.

## What it does now
- 16 instruments, 4 voices each, velocity, sample-accurate note-on.
- Instrument *k* (0..15) answers MIDI note **Base Note + k**. Base Note defaults to **0**
  (= pad 1 of Pad Perform "Chromatic, C, lowest octave, bank A"). **Learn Base** sets it from the next pad you hit.
- Per instrument: Sample, Level, Pitch (+-24 st), Start, End, Attack, Decay, Sustain, Release, Reverse, Mode (One Shot / Gate).
- Samples are WAV files read by a worker thread (never the audio thread) from `Content/Samples/`
  (sorted by name; instrument k starts on file k+1). 16 synthetic test sounds are included.
  To use another folder, put its full path on the first line of `Content/samples_path.txt`.
- Changing a Sample knob hot-swaps the sound; voices already playing finish with the old sample.

## Screens (one page per setting, one knob per instrument - mixer style)
MAIN, ACT, SAMPLE, LEVEL, PITCH, START, END, ATTACK, DECAY, SUSTAIN, RELEASE, REVERSE, MODE.
Q-Links follow the page. Page ACT shows an activity knob per instrument: it tests whether the MPC
redraws graphics that depend on a parameter value live (the text of a value is NOT live).
The MAIN knob **Refresh** (off by default) asks the MPC to re-read texts twice a second. EXPERIMENTAL: save your project first.

## Known limits of this prototype
- Sample choice is stored as an index in the sorted file list: adding/removing files changes what a saved project loads.
- No Mute/Solo, Pan, Choke, outputs routing, kits, banks, waveform, browser yet (planned, see docs/phase0.md).
- Voice stealing inside one instrument is abrupt (oldest of 4 voices).
- 16 instruments at full level can exceed 0 dBFS (no limiter yet); Master defaults to 0.8.
- Files longer than 60 s are truncated; every sample is kept in RAM as 32-bit float.

## Build and test
```
python3 tools/build.py plugins/MPCtakt                  # MPC (arm32 + arm64) + native test build
python3 tools/build.py plugins/MPCtakt --target desktop # VST2 for a computer (no touch UI)
python3 tools/package.py plugins/MPCtakt                # zip for the MPC
g++ -std=c++17 -O2 -pthread -I<sdk>/framework -I<sdk>/framework/dsp tests/engine_test.cpp -o engine_test
MPC_PLUGIN_FOLDER=$PWD ./engine_test                    # offline engine tests (26 checks)
```
Install on the MPC: see `INSTALL.txt` inside the zip.
