# Phase 0 findings (measured on MPC Live III, OS >= 3.10.1)

| Question | Result | Source |
|---|---|---|
| Notes / velocity from pads | received | probe 0.1, hardware |
| CC, Bank Select CC0/CC32, Program Change from a MIDI sequence | received by the plugin | probe 0.1, hardware |
| Tempo, block size | readable | probe 0.1, hardware |
| Q-Links move plugin parameters | yes | probe 0.1, hardware |
| Pad -> note numbering | note = 12*octave + 12*bank + (pad-1) with Pad Perform Chromatic / C; default (scale) layout differs | hardware table |
| Live refresh of value TEXT on screen | **no** (re-read when the page is reopened; SDK: only after requestDisplayUpdate) | hardware + docs/host-contract.md |
| Live refresh of GRAPHICS driven by a parameter value | to test with page ACT of prototype 0.2 | - |
| Several audio outputs | documented by the SDK but silent on hardware | SDK issue #48 |
| Desktop VST2 target | provided by the SDK: `build.py --target desktop` (no touch UI) | tools/build.py |

## Decisions taken
- First note of the 16 instruments = **0** (Digitakt-style numbering), configurable with Base Note / Learn Base.
- Parameters are laid out one page per setting (mixer style) so that no "selected instrument" state is needed
  (the screen cannot refresh values live). Parameter ids are stable; add new ones at the END only.
- Sample loading: worker thread, immutable Sample objects published through an atomic pointer,
  retired samples freed after 2 s once no voice reads them.
