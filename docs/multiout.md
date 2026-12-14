# Multi-output: one MPC track per instrument (or group)

The MPC (standalone, OS 3.10.x) only sends the first stereo pair of a plugin to its track; outputs 3..N are discarded
(SDK issue #48, confirmed on Live III). MPCtakt therefore carries up to **16 stereo buses** to other tracks:

```
 track 1: MPCtakt  ──shared memory──►  track 2: MPCtakt Out (Bus 1) ─► inserts, sends, Mother Ducker, volume, output
 (16 instruments)                  └─►  track 3: MPCtakt Out (Bus 2) ─► ...
        └─ instruments set to "Main" stay on track 1's own output
```

## Set up
1. Install both plugins: folders `transistor2441 - VST - MPCtakt` and `transistor2441 - VST - MPCtakt Out` in `VST2 Plugins`.
2. Track 1: a plugin track with **MPCtakt**. Choose the track number so that the Out tracks come **after** it (see "Order").
3. Choose where each instrument goes: page **OUT** (16 knobs, Main / Bus 1..16) or the knob **Out** of the page EDIT (the
   instrument that was played last). Several instruments can share a bus (= a group).
4. Add a plugin track per bus with **MPCtakt Out**, and set its **Bus**. No notes or sequence are needed on that track.
5. Use the track like any other: insert effects, sends, volume, mute/solo, output.

## Sidechain with the MPC's Mother Ducker (Akai support article "MPC Series | Sidechain Compression")
- Out track of the trigger (for instance the kick): insert **Mother Ducker Input**.
- Out track of what must duck (bass, pads...): insert **Mother Ducker**.
- Set the same bus number in both effects.

## Latency and alignment
- An Out track plays what MPCtakt produced **one process cycle earlier** (one audio block: 128 frames = 2.9 ms; 256 = 5.8 ms).
- When at least one instrument is routed to a bus, MPCtakt delays its own direct output by the same block (**Align = Auto**),
  so all instruments stay aligned with each other. Set **Align = Off** if you prefer 0 latency on the direct output.
- Against other tracks (audio, other plugins) the whole instrument is one block late.
- The Out plugin keeps its own read position (one block per call), so it does not care in which order, or on which core,
  the MPC processes the tracks, even if that order changes from one block to the next (this is what made 0.5 crackle at
  first). **Resyncs** counts the rare re-anchorings (crossfaded); it should stay at 0 or rise only at load.
- Track mute of an Out track must be in **Audio** mode: the track receives no MIDI, so Event mute has nothing to mute.
- **Order** (Auto / After / Before) is only a manual override; leave it on Auto.
- (old 0.5 note) **Order**: the MPC processes the tracks in some order. The Out plugin finds out by itself whether its track is processed
  after or before the MPCtakt track (Order = Auto, display **Phase**: near 0 % = after, near 100 % = before). If Phase jumps
  around, set Order by hand (After / Before).

## Limits
- One MPCtakt instrument per project (they would share the same buses).
- Muting or deleting the MPCtakt track silences the Out tracks after 250 ms (Link = "No main").
- Blocks larger than 1024 frames are not routed (everything plays on Main); the MPC uses 32..512.
- Out plugins show Phase and Link as text read when the screen is opened.

## Hardware tests to run (Live III)
| # | Test | Expected |
|---|---|---|
| 1 | Out track with nothing routed | silence, Link = OK once MPCtakt plays |
| 2 | Instrument 1 -> Bus 1, Out on Bus 1, play pad 1 | kick only on the Out track, nothing on the MPCtakt track |
| 3 | Read Phase on the Out screen | note value; move the Out track before/after MPCtakt and read again |
| 4 | Insert an effect (filter, delay) on the Out track | only that instrument is affected |
| 5 | Mother Ducker Input on the kick Out track, Mother Ducker on the bass/other Out track | the other track ducks with the kick |
| 6 | Kick on Bus 1 and snare on Main, play both together | no audible flam |
| 7 | Save, close, reload the project | routing restored, Out tracks play without touching anything |
| 8 | 16 buses, 16 instruments at the same time | stable, no dropouts |
