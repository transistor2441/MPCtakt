# MPCtakt

An instrument plugin for Akai MPC standalone hardware, by transistor2441.

_Describe what the plugin does here. This file is included in the distributable zip._

## Build

```
python tools/build.py plugins/MPCtakt
python tools/package.py plugins/MPCtakt
```

## Project layout

- `plugin.json` - manifest (name, manufacturer, uid). The `uid` must match the C++ `uniqueId`.
- `src/MPCtakt.cpp` - the plugin source (parameters, MIDI handling, DSP).
- `ui.json` - which parameters appear on the MPC screen, in which order.
- `build/` - build output (the deployable `transistor2441 - VST - MPCtakt` folder lives here).
- `dist/` - zips produced by `package.py`.
