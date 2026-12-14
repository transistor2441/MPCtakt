# Phase 0 findings (measured on MPC Live III, OS >= 3.10.1)

| Question | Result | Source |
|---|---|---|
| Notes / velocity from pads | received | probe 0.1, hardware |
| CC, Bank Select CC0/CC32, Program Change from a MIDI sequence | received by the plugin | probe 0.1, hardware |
| Tempo, block size | readable | probe 0.1, hardware |
| Q-Links move plugin parameters | yes | probe 0.1, hardware |
| Pad -> note numbering | note = 12*octave + 12*bank + (pad-1) with Pad Perform Chromatic / C; default (scale) layout differs | hardware table |
| Live refresh of value TEXT on screen | **no** (re-read when the page is reopened; SDK: only after requestDisplayUpdate) | hardware + docs/host-contract.md |
| Live refresh of GRAPHICS driven by a parameter value | **no** (page ACT of prototype 0.2 did not move) | hardware |
| Tab switching / "back to main" button / tab shown on pad press | no documented mechanism (handlers: Q-Link, Show Overlay, Toggle Switch, Focus Lost) | docs/ui-reference.md 4.2 |
| Step sequencer triggers the plugin | yes | hardware, prototype 0.2 |
| One Shot / Gate | works | hardware, prototype 0.2 |
| Screen follows the played pad (EDIT page + any Sync mode except Off) | **yes**, no latency, no inconsistent jumps | hardware, prototype 0.3 |
| Sequencer notes also move the EDIT page | yes (cannot be told apart from pads) -> Follow / Hold settings in 0.4 | hardware |
| Several audio outputs | documented by the SDK but silent on hardware (confirmed on Live III) | SDK issue #48 |
| Workaround: companion plugins through shared memory | implemented in 0.5 (MPCtakt + MPCtakt Out), tested offline only | docs/multiout.md |
| Sidechain on the MPC | Mother Ducker Input / Mother Ducker inserts with the same bus number | Akai support article |
| Desktop VST2 target | provided by the SDK: `build.py --target desktop` (no touch UI) | tools/build.py |

## Decisions taken
- First note of the 16 instruments = **0** (Digitakt-style numbering), configurable with Base Note / Learn Base.
- Parameters are laid out one page per setting (mixer style) so that no "selected instrument" state is needed
  (the screen cannot refresh values live). Parameter ids are stable; add new ones at the END only.
- Sample loading: worker thread, immutable Sample objects published through an atomic pointer,
  retired samples freed after 2 s once no voice reads them.
