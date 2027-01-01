# MPCtakt

**English** · [Français](README.fr.md)

![MPCtakt tile](docs/images/tile.png) ![MPCtakt Out tile](docs/images/tile-out.png)

A 16-pad drum sampler plugin for standalone Akai MPCs, with per-pad effects, a sound generator and multiple outputs.

![The EDIT page](docs/images/edit.png)

> **In development, beta 0.57.1.** Tested on an **MPC Live III** only. It changes quickly: save your projects often, and keep a
> copy before you update.

**[Download the latest version](https://github.com/transistor2441/MPCtakt/raw/main/download/mpctakt-0.57.1-mpc.zip)** ·
**[User manual](docs/MANUAL.md)** · [Changelog](CHANGELOG.md) · [Multi-output guide](docs/multiout.md)

## What it does

- **16 sample pads**, 4 voices each: velocity, choke groups, One Shot / Gate, Start / End, Reverse, pitch, an amp
  envelope with curves, and time-stretch that can follow the tempo.
- **Effects on every pad**: filter (11 types) with drive, 4-band EQ, sample-rate and bit reduction, 3 LFOs.
- **Shared effects**: delay, reverb (Room, Hall, Plate, Spring, Shimmer) and chorus.
- **Sidechain A / B**: a pad ducks other pads and the effect returns, and can send its curve as a MIDI CC.
- **GEN**: makes drum sounds and whole kits by synthesis, in 10 styles. No samples needed.
- **SIMILAR**: finds sounds in your own library that are close to the one on a pad.
- **Browser and kits**: preview, favourites, WAV / AIFF / FLAC / MP3 / OGG, 128 banks of kits.
- **Loads MPC kits** (drum programs, `.xpm`), but **only their first 16 sounds** (pads A01 to A16)
  ([what is read](docs/MANUAL.md#mpc-kits)).
- **Kit changes in your sequence**: automate the kit and the bank, or send Bank Select and Program Change, to move from
  one kit to another while the MPC plays ([how to](docs/MANUAL.md#changing-kits-from-the-sequence)).
- **MIDI**: a CC table modelled on the Digitakt II (one channel per pad) and MIDI Learn.
- **Multi-output**: send each pad to one of 16 buses, played on other MPC tracks by the companion plugin
  **MPCtakt Out**.

| GEN: generate a kit | MIXER |
|---|---|
| ![The GEN page](docs/images/gen.png) | ![The MIXER page](docs/images/mixer.png) |

*Pictures drawn by the SDK's preview tool, not photos of the MPC.*

## Install

You need **MPC OS 3.10.1** or later.

1. Download [`mpctakt-0.57.1-mpc.zip`](https://github.com/transistor2441/MPCtakt/raw/main/download/mpctakt-0.57.1-mpc.zip)
   and unzip it.
2. Copy the two folders `transistor2441 - VST - MPCtakt` and `transistor2441 - VST - MPCtakt Out` into a folder named
   `VST2 Plugins` at the root of a drive the MPC uses (internal, SSD, SD card or USB).
3. On the MPC, in **Preferences > Enhancements (Beta)**, turn on **Enable Enhancements** and **External Plugin Support**.
4. Restart the MPC. MPCtakt is under **External Plugins**.

**Updating:** copy the new folders over the old ones. Your own kits stay in place, but back up `Content/Kits` first.

### Which MPCs?

| Generation | Models | State |
|---|---|---|
| Gen 2 (64-bit) | MPC Live III | Tested |
| Gen 2 (64-bit) | Other 64-bit MPCs | Same build, not tried |
| Gen 1 (32-bit) | Live, Live II, One, X, Key 61, Force... | Built and included, **not tried on a machine** |

If you try it on another model, please [open an issue](https://github.com/transistor2441/MPCtakt/issues) with the
model, the MPC OS version and what happened, even if everything works.

## First steps

1. Load MPCtakt on a plugin track. In Pad Perform choose *Chromatic*, *C*, lowest octave, bank A: the 16 pads play the
   16 sounds. If they do not, use **Learn Base** (SETUP > MAIN) and hit pad 1.
2. **BROWSE** loads your samples; **GEN** > *New Kit* makes a kit from nothing.
3. The pages follow **Cur Pad**, the last pad played, and the Q-Links follow the page.
4. Save the result in **BROWSE > KITS**.

## Pages

| Key | Pages |
| --- | --- |
| PAD | EDIT, WAVE, AMP ENV, STRETCH |
| FX | FILTER, EQ, FX, LFO |
| BROWSE | KITS, GEN, SIMILAR, BROWSE |
| MIX | MIXER, MASTER FX, MUTE, SIDECHAIN |
| ROUTE | OUT, CHOKE, MONO, SAMPLE, DUCK |
| SETUP | MIDI, MAIN, COLOR |

Press a key again to step through its pages. **Every control is described in the [user manual](docs/MANUAL.md).**

## Known limits
- **Selecting a pad with bank A during playback is not fully reliable.** The MPC does not tell a plugin whether a note comes
  from a pad or from the sequencer, so the pad shown can be wrong. The sound is not affected. Use bank C (it selects
  without playing) or the Cur Pad knob instead; see the [manual](docs/MANUAL.md#known-limits).
- MPC kits (`.xpm`): only the first 16 sounds (pads A01 to A16) are loaded, one sample per pad.
- 4 voices per pad (a 5th hit fades the oldest out in 2 ms); files longer than 60 s are truncated; samples are kept
  in RAM as 32-bit float.
- The MPC's own list overlay stays empty for plugins: lists of up to 40 choices open our own list (knob overlay +
  the list + a marker); longer lists open the knob overlay alone.
- SHIFT is not passed to plugins on the Live III.
- A soft clipper keeps the output below 0 dBFS; it is a safety net, not a limiter.
- Use one MPCtakt per project: several would share the same output buses.

What is still waiting for a check on the machine is listed in [docs/WISHLIST.md](docs/WISHLIST.md) (in French).

## Feedback and help

Bug reports, usage notes, advice and pull requests are welcome in the
[issues](https://github.com/transistor2441/MPCtakt/issues). After a crash or a freeze, attach `Content/blackbox.txt` if
the file exists.

## Build and test

Clone this repository into `plugins/MPCtakt` of the
[MPC Plugin SDK](https://github.com/inmusic-software/mpc-plugin-builder-sdk) 1.2, then apply
`docs/sdk-framework-patch-0.48.diff` to the SDK (without it, long texts are cut in the browser and SIMILAR).
`make_skin.py` also needs the `"key"` page field of `gen_ui.py`: take `tools/gen_ui.py` and `schemas/ui.schema.json` from the
[sdk-1.2-subtabs](https://github.com/transistor2441/mpc-plugin-builder-sdk/tree/sdk-1.2-subtabs) branch.

```
python3 tools/build.py plugins/MPCtakt                  # MPC (arm32 + arm64) + native test build
python3 plugins/MPCtakt/tools/make_skin.py .            # touch UI (pictures, extra widgets, Q-Links), then build again
python3 tools/build.py plugins/MPCtakt/out              # MPCtakt Out
python3 tools/package.py plugins/MPCtakt                # zip for the MPC
g++ -std=c++17 -O2 -c -I<sdk>/framework src/tk_decoders.cpp -o dec.o
g++ -std=c++17 -O2 -pthread -DMPCTAKT_NO_ENTRY -I<sdk>/framework -I<sdk>/framework/dsp tests/engine_test.cpp dec.o -o engine_test -ldl
MPC_PLUGIN_FOLDER=$PWD ./engine_test                    # offline engine tests
g++ -std=c++17 -O2 -pthread -DMPCTAKT_NO_ENTRY -I<sdk>/framework -I<sdk>/framework/dsp tests/bus_test.cpp dec.o -o bus_test -ldl
MPC_PLUGIN_FOLDER=$PWD ./bus_test                       # multi-output tests (both processing orders)
g++ -std=c++17 -O2 -Isrc tools/genkits.cpp -o genkits && ./genkits <Content folder> 5   # the generated kits
```

## Licence

MIT, see [LICENSE](LICENSE). The decoders and `stb_image.h` in `src/third_party/` keep their own licences (public domain, MIT-0 or MIT).
