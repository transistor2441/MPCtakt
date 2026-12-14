# MPCtakt

Drum sampler plugin for Akai MPC standalone (target: MPC Live III), by transistor2441.

**Status: PROTOTYPE 0.16** - 16 sample instruments, played by MIDI notes. Not the final product.

## What it does now
- 16 instruments, 4 voices each, velocity, sample-accurate note-on.
- Instrument *k* (0..15) answers MIDI note **Base Note + k**. Base Note defaults to **0**
  (= pad 1 of Pad Perform "Chromatic, C, lowest octave, bank A"). **Learn Base** sets it from the next pad you hit.
- Per instrument: Sample, Level, Pitch (+-24 st), Start, End, Attack, Decay, Sustain, Release, Reverse, Mode (One Shot / Gate).
- Samples are WAV files read by a worker thread (never the audio thread) from `Content/Samples/`
  (sorted by name; instrument k starts on file k+1). 16 synthetic test sounds are included.
  To use another folder, put its full path on the first line of `Content/samples_path.txt`.
- Changing a Sample knob hot-swaps the sound; voices already playing finish with the old sample.

## Screens
- **EDIT** (first tab): the *current instrument* = the last pad played (or the one chosen with the **Cur Inst** knob).
  Sample, Level, Pitch, Start, End, Reverse, Mode, Attack, Decay, Sustain, Release for that instrument,
  on the 12 first Q-Links (rows of four). Turning a knob edits the real instrument.
- **MAIN**: Base Note, Learn Base, Master, **Sync**, Samples, **Follow**, **Hold (s)**.
  - Follow *Pads* (default): while stopped, every pad moves the page. While playing, only notes that look played by hand:
    VST realtime flag (the MPC does not set it, measured in 0.6), a note at block offset 0 when pads were seen to arrive at
    offset 0 while stopped (sequencer notes are sample accurate), or pad pressure (only if pads sent pressure while stopped). Notes at offset 0 that sit exactly on a tick of the 960 PPQN sequencer grid are treated as sequencer notes. Pad Rule Safe (default) also requires the note-off at offset 0 (selection on release); Fast selects at the note-on. Page DIAG shows the counters, Last Sel (why the page last changed) and Tick Dist.
  - **Sel Notes** (On by default): notes Base+24..Base+39 (pad bank C with Pad Perform Chromatic / C / lowest octave)
    select instrument 1..16 silently, in every Follow mode and even during Hold.
  - Follow *Always*: EDIT follows every pad and every sequencer note. *Stopped* (default): it follows only while the
    transport is stopped, so a running sequence does not drag the page around. *Locked*: only the Cur Inst knob changes it.
  - Hold: after you turn an EDIT knob (or Cur Inst) the page stays on that instrument for this many seconds (default 4),
    even if Follow is Always.
- One mixer-style tab per setting (SAMPLE, LEVEL, PITCH, START, END, ATTACK, DECAY, SUSTAIN, RELEASE, REVERSE, MODE),
  one knob per instrument.

### Sync (MAIN page) - experiment: can the screen follow the pad you play?
The MPC reads parameter values and texts when the plugin screen is opened. The plugin can try to tell it that
values changed. Try the modes in this order, with the EDIT tab displayed, while hitting different pads:
`Off` (reference) / `Automate` (audioMasterAutomate on 12 parameters) / `Display` (requestDisplayUpdate, rebuilds the page,
debounced 300 ms) / `Both` / `Timer` (requestDisplayUpdate twice a second). Save your project first.

## Per instrument (0.11)
Mute, Solo, Pan (L50..C..R50, balance), Choke group (Off, Grp 1..8: a hit fades the other members out in 2 ms),
Mono (sums a stereo sample). Pages MUTE / SOLO / PAN / CHOKE / MONO, and on EDIT (Pan, Mute, Solo) / EDIT 2 (Choke, Mono).

## Pages WAVE and VOL ENV (0.16)
Both pictures read left to right in playing order: with Reverse, WAVE shows the file mirrored (S on the left).
- **WAVE**: the file (red = played region), the volume envelope over it (view only, the same curve as on VOL ENV,
  release included in Gate mode), the Start / End lines. Handles **S** and **E** below the picture.
  Knobs: Cur Inst, Start, End, Pitch, Gain, Level, Mode, Reverse.
- **VOL ENV**: the sound as it is played on a time axis, white lines at its start and its end, and the whole envelope.
  The release is drawn from a nominal note-off: after the decay, a plateau of 20 % of A + D (at least 50 ms); in One Shot
  there is no release. Handles **A**, **D**, **R** below; strips **Sustain** (0..100 %) and **Curve A / D / R**
  (fast / lin / slow) on the right. Knobs: Attack, Decay, Sustain, Release, A / D / R Curve.
- dB scale left of each picture: the top edge and the guide lines at half and quarter height. The waveform is drawn
  after Gain.
- Touch: each handle row / strip has its own touch surface; a handle moves only if the finger lands on it, then follows
  the finger. Zoom strip above: finger down on the point to keep, slide right = zoom +, left = zoom - (x1..x64). Strip
  right of the picture: slide up = taller waveform (x1..x16). Slide sideways on the picture: move the view. The views are
  saved with the project. Two-finger pinch is not used: on the MPC, two fingers in one touch area arrive mixed
  (measured by biomassa's touchProbe on an MPC One G2).
- Refresh: when a page opens (the MPC asks the text of a probe parameter) the whole picture is reported again, and also
  every 3 s.
- **Gain** per instrument (-24..+24 dB, before Level and the pan); pages WAVE, GAIN and EDIT 2.

## Envelope (0.13)
Own envelope (`src/tk_env.h`): exact stage times from **0 ms** (Attack 0 = full level at once), Attack / Decay / Release
up to 2 / 5 / 5 s on a cubic scale, and a **curve** per stage (A / D / R Curve, -100..+100): 0 = linear, + = fast start
(punchy attack, decay that drops then slows), - = slow start (swelling attack, decay that holds then falls).
Defaults: attack linear, decay and release +50. The same code draws the curve on page WAVE.
Page **ENV**: the SDK's Envelope widget (ADSR, release included) for the current instrument; drag its handles to edit
times, sustain and curves. Knobs: Attack, Decay, Sustain, Release, A / D / R Curve, Cur Inst. Curves also on EDIT 2.
Reverse: Start is the point where playing begins, so turning Reverse on or off swaps Start and End (S handle on the right).

## Page WAVE (0.11)
The current instrument: its whole sample (red = the played region, grey = outside), the Start and End markers and the
volume envelope (amber) over the played region, computed with the engine's own ADSR (pitch and reverse included).
In Gate mode the release depends on how long the note is held, so only Attack / Decay / Sustain are drawn.
Drag the handle **S** (above the waveform) to move Start and the handle **E** (below it) to move End; the waveform itself does not react to touch. The envelope is drawn as a continuous line. The Q-Links of the page: Cur Inst, Start, End, Pitch,
Attack, Decay, Sustain, Release. The picture follows changes by itself only with Sync = Automate or Both (default Automate).
Built by `tools/make_skin.py` (see the top of that file): after changing ui.json or the parameter list, run it, then
build again. Technique (film-strip columns, XYPad markers, ResetOnGestureEnd touch surface) learned from biomassa's
driftLoop (github.com/biomassa/mpc-plugins, MIT licence); MPCtakt's code is a new implementation.

## Multi-output (0.5)
Two plugins: **MPCtakt** (the sampler) and **MPCtakt Out** (one per mixer track). Each instrument can be routed to Main or to
one of 16 buses; an Out plugin on another track plays one bus, so that track gets its own inserts, sends and sidechain.
Full description and hardware test table: `docs/multiout.md`. The Out plugin lives in `out/` (build it with
`python3 tools/build.py plugins/MPCtakt/out`).

## Known limits of this prototype
- Sample choice is stored as an index in the sorted file list: adding/removing files changes what a saved project loads.
- The page ACT of 0.2 was removed (it proved that graphics are not redrawn live).
- Not yet: kits and banks (Program Change / Bank Select), MIDI CC mapping and learn, sample browser and preview,
  saving samples by name (today: index in the sorted file list), waveform zoom.
- 4 audible voices per instrument; a 5th hit fades the oldest one out in 2 ms.
- A soft clipper keeps the output below 0 dBFS; it is a safety net, not a mastering limiter.
- Files longer than 60 s are truncated; every sample is kept in RAM as 32-bit float.

## Build and test
```
python3 tools/build.py plugins/MPCtakt                  # MPC (arm32 + arm64) + native test build
python3 tools/build.py plugins/MPCtakt --target desktop # VST2 for a computer (no touch UI)
python3 tools/package.py plugins/MPCtakt                # zip for the MPC
g++ -std=c++17 -O2 -pthread -I<sdk>/framework -I<sdk>/framework/dsp tests/engine_test.cpp -o engine_test
MPC_PLUGIN_FOLDER=$PWD ./engine_test                    # offline engine tests
g++ -std=c++17 -O2 -pthread -DMPCTAKT_NO_ENTRY -I<sdk>/framework -I<sdk>/framework/dsp tests/bus_test.cpp -o bus_test
MPC_PLUGIN_FOLDER=$PWD ./bus_test                       # multi-output tests (both processing orders)
```
Install on the MPC: see `INSTALL.txt` inside the zip.
