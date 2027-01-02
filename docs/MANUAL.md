# MPCtakt: user manual

**English** · [Français](MANUAL.fr.md) · [Back to the README](../README.md)

Version 0.58. MPCtakt is **in development**: pages and settings can still change. Tested on an MPC Live III only.

- [How the controls work](#how-the-controls-work)
- [Controls that are easy to confuse](#controls-that-are-easy-to-confuse)
- [PAD: EDIT, WAVE, AMP ENV, STRETCH](#pad)
- [FX: FILTER, EQ, FX, LFO](#fx)
- [BROWSE: KITS, GEN, SIMILAR, BROWSE](#browse)
- [MIX: MIXER, MASTER FX, MUTE, SIDECHAIN](#mix)
- [ROUTE: OUT, CHOKE, MONO, SAMPLE, DUCK](#route)
- [SETUP: MIDI, MAIN, COLOR](#setup)
- [Pad banks](#pad-banks)
- [MIDI](#midi)
- [MPCtakt Out](#mpctakt-out)
- [Known limits](#known-limits)

## How the controls work

- **Function keys.** The six keys under the screen open PAD, FX, BROWSE, MIX, ROUTE and SETUP. Press a key again for its
  next page.
- **Cur Pad** is the pad that the PAD and FX pages edit. It normally follows the last pad you hit.
- **Knob:** turn it with a finger, its Q-Link, or the data wheel after touching it. Double-tap a list knob to open its
  menu.
- **Push button** (LOAD, SAVE KIT, GENERATE...): acts once per press and is red while your finger is down.
- **Switch** (REVERSE, MODE, SYNC...): each press goes to the other value. The text on the button is the current state.
- Rows of knobs are Q-Link banks 1, 2, 3 in order. Touching a knob, a switch or a MIXER fader lights its bank. Each
  Q-Link has the name of the control it turns; on a list or a switch it behaves as a plain knob: each of the N values takes
  1/N of the travel, a switch changes half way, and the value never jumps back and forth. Push buttons have no Q-Link, except on GEN (the Q-Links choose the types
  of sound there).
- In Program Mode the Q-Links set Cur Pad: Level, Pan, Pitch, Gain / Cutoff, Reso, Drive, F Type / Attack, Decay,
  Sus Level, Release / Start, End, Dly Send, Rev Send.

The sound of a pad goes through: Sample → SRR / Bits → Filter and Drive → EQ → LFO level and pan → Fader, Mute, Solo,
Pan → Duck → Out. The sends are taken after the fader.

## Controls that are easy to confuse

| These | Difference |
|---|---|
| **Level** / **Gain** | Gain (-24 to +24 dB) comes first and corrects a weak or loud sample. It also drives the effects harder. Level is the pad's fader. |
| **Start, End** / **Start Pos, End Pos** | The same two points. Start Pos and End Pos (WAVE) move inside the visible part of the picture, so zooming in gives finer steps. |
| **Sus Level** / **Sus Time** | How loud the sustain is / how long it lasts before the release starts by itself. |
| **Send 1 to 4** / **Dly, Rev, Cho Send** | Dly, Rev and Cho feed MPCtakt's own effects. Send 1 to 4 go to an MPCtakt Out track, to use the MPC's effects. |
| **Out** / **Send** | Out moves the whole pad to another track. A send adds a copy. |
| **NEW KIT** / **GENERATE** / **SIMILAR** / **RANDOM** | New types and new sounds / new sounds of the same types / a near sound from your library / any sound of that type from your library. |
| **SAVE KIT** / **SAVE AS** | Writes over the current slot / writes to the next free slot, with the name typed. |
| **Load Kit** / **Auto Load** | Opens the bank in the browser / loads a kit as soon as you stop turning Kit Prog. |
| **CC Rx** / **PC Rx** | Listen to Control Changes (settings) / to Program Changes (kits). |
| **Follow** / **Hold (s)** / **Pad Rule** | Which notes can change Cur Pad / how long it stays put after you edit / how a doubtful hit is judged during playback. |
| **Sync** (MAIN) / **LFO Sync**, **Tempo Sync**, **TS Sync** | The one on MAIN is about refreshing the screen, not tempo: leave it on Automate. The others follow the tempo. |

## PAD

### EDIT

| Control | What it does |
|---|---|
| **Cur Pad** | Chooses the pad being edited. |
| **Color** (right of Cur Pad) | Colour of the pad on the screen: Auto (from the type of sound) or one of 12. |
| **Sample** | Chooses a file from the samples folder. |
| **Level** | Volume of the pad. 0.80 by default. |
| **Pitch** | -24 to +24 semitones. The sample plays faster or slower. |
| **Start**, **End** | The part of the sample that plays. |
| **Reverse** | Plays the sample backwards. |
| **Mode** | **One Shot** plays to the end of the sample or envelope. **Gate** stops when you release the pad. |
| **Out** | Main (this track) or Bus 1 to 16 (an MPCtakt Out track). |
| **Pan** | Left / right. |
| **Mute**, **Solo** | Silences the pad / plays only the pads on solo. |
| **Gain** | -24 to +24 dB, before everything else. |
| **Mono** | Adds left and right of a stereo sample. |
| **Choke** | Group 1 to 8: a hit on one pad of a group stops the others (open and closed hats). |
| **Duck** | Off, A, B or A+B: the pad drops when that sidechain starts. |

### WAVE

The sample on a time axis: red is the part that plays, amber the volume envelope, green the play head. The times are written at the bottom of the picture (from Start); likewise on AMP ENV (the envelope's time).

| Control | What it does |
|---|---|
| **Handles S and E** (under the picture) | Drag them to move Start and End. |
| **Strip above the picture** | Put a finger on the point to keep; slide right to zoom in, left to zoom out. |
| **Strip on the right** | Slide up for a taller waveform. |
| **Drag on the picture** | Moves the view. |
| **ZOOM OFF** (top right) | Shows the whole sound again, for Cur Pad. Also on AMP ENV and STRETCH. |
| **Start Pos**, **End Pos** | Start and End within the visible part. |
| **Pitch, Gain, Level, Mode, Reverse, Cur Pad** | As on EDIT. |

**Each pad has its own zoom.** Changing pad does not carry the zoom over: another pad opens on its whole sound, and a pad
you had zoomed is found again as you left it. WAVE and STRETCH share the same view; AMP ENV has its own. ZOOM OFF resets
both. A project keeps only the zoom of the pad shown when it was saved.

### AMP ENV

| Control | Range | What it does |
|---|---|---|
| **Attack** | 0 to 2 s | Rise time. |
| **Decay** | 0 to 5 s | Fall to Sus Level. |
| **Sus Level** | 0 to 1 | Level of the sustain. |
| **Sus Time** | 0 to 10 s, Inf | Length of the sustain. At **Inf**, Gate waits for you to release the pad and One Shot plays the sample to its end. |
| **Release** | 0 to 5 s | Fade at the end. |
| **A / D / R Curve** | -100 to +100 | 0 is a straight line, above 0 starts fast, below 0 starts slowly. |
| **Handles A, D, S, R** (under the picture) | | Drag them to set the times. |
| **Strips on the right** | | Slide up or down: Sus Level and the three curves. |
| **ZOOM OFF** (top right) | | Shows the whole sound again (see [WAVE](#wave)). |

### STRETCH

Makes a loop follow the MPC's tempo without changing its pitch.

| Control | What it does |
|---|---|
| **Stretch** | Turns it on. Speed = MPC tempo ÷ Orig BPM. |
| **Orig BPM** | The loop's own tempo, 40 to 240. |
| **BPM /2**, **BPM \*2** | Halve or double Orig BPM. |
| **Guess BPM** | Reads the tempo in the file name, or works it out from the length (1 to 16 bars). |
| **TS Loop** | The region repeats until the transport stops or you hit the pad again. |
| **TS Sync** | On (**Bar**): a hit joins the loop where it would be if it had started on a bar line. Off (**Free**): it starts from the beginning. |
| **Grain** | 10 to 200 ms: small for drums, larger for held sounds. |
| **ZOOM OFF** (top right) | Shows the whole sound again (see [WAVE](#wave)). |
| **Pitch**, **Cur Pad** | As on EDIT. Pitch no longer changes the speed. |

## FX

### FILTER

The curve is the filter's real response. Behind it, two spectra of the pad: grey (outline) before SRR / BR and the filter, blue after the filter. On EQ, likewise before and after the EQ.

| Control | What it does |
|---|---|
| **F Type** | Off, LP 12, LP 24, HP 12, HP 24, BP, Notch, Ladder, Comb +, Comb -, Vowel, Phaser. |
| **Cutoff** | 20 Hz to 20 kHz. With Vowel, it moves through A E I O U. |
| **Reso** | Resonance. With Comb and Phaser, the feedback; with Vowel, how sharp the vowel is. |
| **Drive** | Saturation, also with the filter Off. |
| **Drv Pos** | **Post** (default) saturates the filtered sound. **Pre** saturates what enters the filter. |
| **Drv Type** | Soft, Tape, Tube, Fold (folds the wave back), Clip (hard). |
| **LEVEL**, **GAIN** (right) | The pad's Level and Gain. |

### EQ

Four bands, one per column. A band at 0 dB costs nothing.

| Control | What it does |
|---|---|
| **EQ Type** | Off, Peak, Lo Shelf, Hi Shelf, HP, LP, BP, Notch. |
| **EQ Freq** | 20 Hz to 20 kHz. |
| **EQ Width** | Q from 0.1 (wide) to 18 (narrow). |
| **EQ Gain** | -18 to +18 dB. No effect on HP, LP, BP and Notch. |

### FX

| Control | What it does |
|---|---|
| **Dly Send**, **Rev Send**, **Cho Send** | Amount sent to MPCtakt's delay, reverb and chorus (set on MIX > MASTER FX). |
| **Send 1 to 4** | Amount sent to an MPCtakt Out track whose Bus is Send 1 to 4. |
| **SRR** | Sample-rate reduction: keeps one sample in N (1 = off, up to 64). |
| **Bits** | Resolution, 16 (clean) to 1. |

### LFO

Three LFOs per pad. **LFO 1 / LFO 2 / LFO 3** at the top choose the one shown. A dot around a knob elsewhere shows that
an LFO is moving it.

| Control | What it does |
|---|---|
| **Dest** | What moves: Pitch, Level, Pan, Cutoff, Reso, Drive, Start, the gain and frequency of the EQ bands, SRR, Bits, the sends, and on the FX LFO Pad only (set on MASTER FX) Dly Time, Dly Fdbk, Rev Size and Cho Depth: other pads do not offer these. **Nxt Speed** and **Nxt Depth** move the next LFO (1 → 2 → 3 → 1). |
| **Depth** | Amount, -64 to 63. Negative turns the wave upside down. |
| **Wave** | Tri, Sine, Square, Saw, Exp, Ramp, Random. |
| **Sync** | On: Speed is a note value at the tempo. Off (Free): a frequency in Hz. |
| **Speed** | 0 stops the LFO; negative values run it backwards. |
| **Mult** | Multiplies Speed, x1/8 to x256. |
| **Mode** | **Free** runs all the time. **Trig** restarts at each hit. **Hold** keeps the value it had at the hit. **One** plays one cycle, **Half** half a cycle. |
| **Phase** | Where the wave starts. |
| **Fade** | Negative: the modulation comes in after each hit. Positive: it goes away. |
| **Polarity** | **Bipolar**: around the setting. **Up**: only above it. **Down**: only below it. |
| **Offset** | Moves the centre, -100 to +100 %. With Depth at 0 it is a fixed shift. |

## BROWSE

### KITS

A kit holds the 16 pads with their samples and settings, plus the shared effects and sidechains.

| Control | What it does |
|---|---|
| **Kit Bank**, **Kit Prog** | Bank 0 to 127 and slot 1 to 128. `-` is an empty slot. |
| **LOAD KIT** | Opens the bank in the browser: tap a kit to hear it, LOAD to use it. |
| **SAVE KIT** | Saves into the current slot, **over the kit already there** (the old file is kept as `.bak`). |
| **SAVE AS** | Saves as a new kit, with the name typed, in the next free slot. Never over a kit. |
| **AUTO LOAD** | A kit loads 0.4 s after you stop turning. **An empty slot empties the pads.** |
| **KIT FX** | On: a kit also brings its delay, reverb, chorus and sidechain settings. Off: yours stay. |
| **PC Rx** | Load Kit: a Program Change loads a kit. Off: ignored. |
| **Kit State** | Display: Loaded, Saved, Empty, Bad file, Missing smp (a sample was not found), No folder, Write err. |
| **RENAME KIT**, **RENAME BANK** | Give the name typed to the kit or to the bank's folder. |
| **Keyboard** | Types the name. DEL deletes, CLR clears, `<` `>` move the cursor, Aa changes case. |

#### Changing kits from the sequence

Kits and banks can change by themselves while the MPC plays: one kit for the verse, another for the drop. There are two
ways:

| | Automation | Program Change |
|---|---|---|
| **Where** | On MPCtakt's own track | In a MIDI track sent to MPCtakt |
| **What to record** | **Kit Bank** and **Kit Prog** | Bank Select, then Program Change |
| **What must be on** | **AUTO LOAD** | **PC Rx** on Load Kit, and **Bank CC** (SETUP > MIDI) on the CC you use |
| **Numbering** | Kit Prog 1 = kit 1 | Program Change 0 = kit 1 |
| **When it loads** | 0.4 s after the last movement | as soon as the message arrives |

- For a change on the beat, prefer Program Change. In both cases the samples are read before the switch, so place the
  change a little early.
- Notes already playing finish with their old sound.
- Do not go through an empty slot: it empties the pads.
- Turn **KIT FX** off to keep the same delay, reverb, chorus and sidechains from one kit to the next.
- Save your kits first: a kit change replaces unsaved settings.

### GEN

Makes sounds by synthesis. The files go to `Samples/Gen`.

| Control | What it does |
|---|---|
| **Gen 01 to 16** | The type of sound for each pad. |
| **CHANGE / KEEP** | KEEP protects the pad from the four buttons below. |
| **Gen Style** | Character of the sounds, and the types NEW KIT gives to the pads. |
| **Gen Key** | Key of the tuned sounds. Auto: NEW KIT draws one. |
| **NEW KIT** | Gives the CHANGE pads the types of the style, then makes their sounds. |
| **GENERATE** | Makes new sounds for the CHANGE pads, with the same types. |
| **SIMILAR** | Gives them the next near sound from your library. |
| **RANDOM** | Gives them a random sound of their type from your library. |
| **Gen Scope** | **Sample Only**: the pad's filter, effects, LFOs and level stay. **Sample + Settings**: they go back to their defaults first. |

**Vocal** and **Break Loop** come from the library; the other types are generated. Press SAVE KIT to keep the result.

### SIMILAR

Finds sounds close to the one on Cur Pad, in folders you choose. Nothing is found until the library holds at least one
folder that has been analysed.

| Control | What it does |
|---|---|
| **ADD** | Adds the folder open on the BROWSE page, with its subfolders. |
| **REMOVE** | Takes the selected folder out of the library (press twice). Your files are not deleted. |
| **ON / OFF** | Keeps the folder but leaves it out of the search. |
| **SCAN** | Looks at every file again. Twice within 3 s: analyses everything again. |
| **Analyse** | **When Stopped**: works only with the transport stopped. **Always**: also during playback. |
| **List** | Tap to hear, tap again to load. **WHEEL** strip: touch it and the data wheel scrolls. |
| **< PREV**, **NEXT >** | Put the previous or next sound straight on the pad. |
| **LOAD** | Loads the selected line. |
| **SET REF** | The pad's current sound becomes the new reference for the search. |
| **UNDO** | Goes back, up to 24 steps. |
| **VARY KIT** | Gives a near sound to every pad on CHANGE (GEN page). |
| **Vary Amt** | How far VARY KIT and GEN's SIMILAR go: Close, Medium, Far. |
| **Same Type** | Only sounds of the same type. |
| **Sim Type** | That type. Auto: the type found for the sound. |
| **Per Folder** | At most this many sounds from one folder. |
| **Timbre, Tone, Shape, Pitch Wt, Length** | How much each criterion counts: colour, brightness and noise, envelope, pitch, duration. |
| **Sim Browse** | Scrolls the list. |

### BROWSE

| Control | What it does |
|---|---|
| **List** (left) | Slide to scroll. Tap a folder to open it, a file to select and hear it. |
| **Places** (right) | Samples folder, kits, favourites (`*`), recent folders (`>`) and drives. |
| **Browse** | One line per step. Touch it once and the data wheel drives it; push the wheel to open or load. |
| **UP** | Parent folder. |
| **LOAD** | Puts the selected file on Cur Pad. A kit goes into the current slot; an MPC kit (`.xpm`) gives its first 16 sounds (see [MPC kits](#mpc-kits)). |
| **PAD LOAD** | On: select a file, then hit the pad that should receive it. That hit loads instead of playing. Stays on until you turn it off. |
| **CLEAR** | Removes the sample from Cur Pad. |
| **FAV** | Adds the open folder to the favourites, or removes it (4 at most). |
| **AUTO PREV** | Plays a file when you select it. |
| **Prev Level** | Volume of that preview. |

Files read: WAV, AIFF, FLAC, MP3, OGG. **Drop folder:** files copied into `Content/Drop` are loaded by themselves and
moved to `Content/Dropped`.

#### MPC kits

MPCtakt loads the MPC's own kits (drum programs, `.xpm`), but **only their first 16 sounds**: pads A01 to A16. Banks B to H
are ignored. Select the `.xpm` on the BROWSE page and press LOAD: it replaces the 16 pads. Then use SAVE AS (KITS) to keep it as an
MPCtakt kit.

| Read from the MPC kit | Not read |
|---|---|
| Sample (the first layer of each pad only), tuning, volume (goes to Gain), pan, start and end, reverse, One Shot or Gate, mono, mute group (becomes Choke) | Pads B01 and after, the other layers, envelopes, filters, LFOs, effects |

- The samples must be next to the `.xpm` or in its `_[ProgramData]` folder, as the MPC saves them. **Kit State** shows
  *Missing smp* if one is not found.
- Older kits (MPC 2 format) give fewer settings: sample, tuning, pan, One Shot or Gate, mute group.

## MIX

### MIXER

One strip per pad: number and name, meter, fader (Level), Pan, Gain, MUTE, SOLO, and the output at the bottom
(double-tap to change it). Touch a fader and the data wheel moves it.

### MASTER FX

The three shared effects. **DELAY / REVERB / CHORUS**, at the right of the picture, choose the one shown. The knobs and
their Q-Links take the names of that effect's settings, packed to the left with no holes. A slot the effect does not use
has no name and its Q-Link does nothing.

**FX LFO Pad** (on all three): the shared effects belong to no pad. This chooses the one pad whose LFOs may move Dly
Time, Dly Fdbk, Rev Size and Cho Depth.

| Delay | What it does |
|---|---|
| **Tempo Sync** | On: Dly Time is a note value. Off: 10 to 2000 ms. |
| **Dly Time** | Time between echoes. |
| **Dly Fdbk** | Number of echoes, 0 to 95 %. |
| **Dly Width** | Stereo width. |
| **Ping Pong** | Echoes go from left to right. |
| **Dly HP**, **Dly LP** | Cut the lows and highs of the echoes. |
| **Dly Level** | Volume of the effect. |
| **Dly>Rev** | Part of the echoes sent to the reverb. |
| **Dly Out** | Main or a bus. |
| **Dly Pre** | Wait before the first echo: 0 to 500 ms, or a note value with Tempo Sync. The next echoes stay Dly Time apart. |

| Reverb | What it does |
|---|---|
| **Rev Type** | Room, Hall, Plate, Spring, Shimmer (the tail rises by an octave). |
| **Rev Size** | Length of the tail. |
| **Rev Pre** | Delay before the reverb starts. |
| **Tempo Sync** | On: Rev Pre and Rev Size become note values and bars. |
| **Rev Damp** | Above this frequency, the tail gets darker. |
| **Rev HP**, **Rev LP** | Cut the lows and highs. |
| **Rev Level**, **Rev Out** | Volume and output. |
| **Freeze** | On: the tail holds without dying and no new sound goes in. Off: it decays as usual. |

| Chorus | What it does |
|---|---|
| **Cho Depth**, **Cho Speed** | Amount and speed of the movement. |
| **Tempo Sync** | On: Cho Speed is a cycle length as a note value (8 bars to 1/64). |
| **Cho Width** | Stereo width (how much later the right voice moves). |
| **Cho HP**, **Cho LP** | Cut the lows and the highs of the chorus. |
| **Cho Mode** | Chorus, Flanger (a very short delay with feedback, the "jet") or Phaser (swept all-pass filters). |
| **Rich** | Chorus: a second pair of voices. Flanger: more feedback. Phaser: 8 stages instead of 4. |
| **Cho Level**, **Cho>Rev**, **Cho Out** | Volume, part sent to the reverb, output. |

If you hear nothing, raise the pad's send on FX > FX first.

### MUTE

MUTE and SOLO for the 16 pads. See also [pad banks](#pad-banks) C, E and G.

### SIDECHAIN

Two sidechains. **SC A / SC B**, at the right of the picture, choose the one shown. To make a pad drop with the kick: set **SC Pad** to the
kick's pad, then **Duck** to A on the pad that should drop.

| Control | What it does |
|---|---|
| **SC Pad** | The pad that starts the curve. Off: never. |
| **SC Curve** | Shape of the return: Linear, Exp, Log, S-Curve, Sine, Gate. |
| **SC Tension** | Bends the return: below 0 sooner, above 0 later. |
| **SC Attack** | Time to go down, 0 to 200 ms. |
| **SC Hold** | Time spent at the bottom. |
| **SC Len Mode**, **SC Length** | Length in ms, or as a note value: the same knob, as SC Len Mode says. |
| **SC Depth** | How far it drops. |
| **SC Vel Sens** | 0: always the same drop. 100: harder hits drop more. |
| **SC Trig Mode** | One Shot: the length decides. Held: stays down while the pad is held. |
| **SC Duck FX** | Also drops the returns of the shared effects. |
| **SC CC Out** | Also sends the curve as a MIDI CC on the port "MPCtakt Midi Out", for MIDI Learn. |
| **SC Out Ch**, **SC Out CC** | Channel and number of that CC. |
| **SC Min**, **SC Max** | CC value at the bottom and at rest. They do not change the ducking inside MPCtakt. |

## ROUTE

One setting for the 16 pads, laid out like the pads.

| Page | What it sets |
|---|---|
| **OUT** | Main or Bus 1 to 16. |
| **CHOKE** | Choke group. |
| **MONO** | Stereo or Mono. |
| **SAMPLE** | The file. |
| **DUCK** | Off, A, B or A+B. |

## SETUP

### MIDI

| Control | What it does |
|---|---|
| **CC Rx** | Control Changes move the settings. |
| **CC Target** | **Channel**: MIDI channel N sets pad N. **Cur Pad**: every channel sets the pad being edited. |
| **CC Map** | Fixed table: MPCtakt's numbers or the Digitakt II's. Both are shown on the page. |
| **MIDI Learn** | Press it, move a control, then send a CC (or the CC first). |
| **Clear Learn** | Forgets every learned CC. |
| **Bank CC** | Which CC chooses the kit bank before a Program Change: CC0, CC32 or both. |
| **MIDI Out** | Experimental: sends the settings as CCs on "MPCtakt Midi Out" when they change. |
| **OXI Colors** | Sends the pad colours to an OXI ONE running [MPCoxiOne](https://github.com/transistor2441/MPCoxiOne). One instance only. |

### COLOR

The colour of each pad on the screen. A plugin cannot light the MPC's own pads.

### MAIN

| Control | What it does | Usual value |
|---|---|---|
| **Proto** | Nothing. The MPC sometimes nudges a plugin's first setting, and this one takes the nudge. | leave it |
| **Base Note** | Note of pad 1. Pad N plays Base Note + N - 1. | 0 (C-2) |
| **Learn Base** | The next pad you hit becomes Base Note. | Off |
| **Master** | Volume of the whole plugin. | 0.80 |
| **Sync** | How the plugin tells the MPC to refresh its screen. Not a tempo setting. | Automate |
| **Samples** | Display: number of samples found. | |
| **Follow** | Which notes change Cur Pad. **Pads**: every pad when stopped, only those that look played by hand during playback. **Always**: every note, the sequence included. **Stopped**: only when stopped. **Locked**: only the Cur Pad knob. | Pads |
| **Hold (s)** | After you choose a pad with Cur Pad or change one of its settings, notes cannot change Cur Pad for this many seconds during playback. | 4 |
| **Align** | Auto: compensates the small delay of the MPCtakt Out tracks. | Auto |
| **Bank Keys** | Pad banks C, E and G act on the page. Off: ignored. | On |
| **Pad Rule** | How a doubtful hit is judged during playback. **Safe** waits for the release. **Fast** accepts it at once if the MPC gives no position. | Safe |
| **Redraw** | How pictures are forced to appear when a page opens. | Flip 1 col |

## Pad banks

Bank A plays the 16 sounds. Banks C, E and G act silently, depending on the page shown, during playback too:

| Page | Bank C | Bank E | Bank G |
|---|---|---|---|
| **GEN** | Keep / Change | new sound for this pad | near sound from the library |
| **MUTE**, **MIXER** | mute | solo | muted while held |
| **KITS** | load kits 1 to 16 | 17 to 32 | 33 to 48 |
| **SIMILAR** | choose this pad | next near sound | previous |
| **Other pages** | choose the pad without playing it | copy its settings | paste them (the sample stays) |

Do not use banks B, D, F and H: they share notes with their neighbours. Notes in a sequence on banks C, E and G act too,
which allows programmed mutes.

## MIDI

- **Kits:** with PC Rx on, Program Change N loads kit N + 1 of the bank.
- **CC order for the EQ:** type, frequency, width, gain, for each band. **For the LFOs:** speed, mult, fade, dest, wave,
  phase, mode, depth.
- CC 0 and 32 are Bank Select; 120 to 127 are ignored. A learned CC comes before the table.
- Settings without a fixed CC (SRR, sends, stretch, shared effects...) can be reached with MIDI Learn.

## MPCtakt Out

Plays one bus of MPCtakt on its own track, with its own insert effects, sends and volume. See also
[the multi-output guide](multiout.md).

| Control | What it does |
|---|---|
| **Bus** | Bus 1 to 16 (pads sent there with Out) or Send 1 to 4. |
| **Level** | Volume. 0.80 is unity. |
| **Mute** | Mutes this output. |
| **Order** | Leave on Auto. After / Before force the track order if the sound crackles. |
| **Phase** | Display: when this track is processed compared with MPCtakt. |
| **Link** | Display: OK, or "No main" when MPCtakt is not running. |
| **Resyncs** | Display: number of re-alignments. It should hardly move after loading. |

Set the track's mute to **Audio** mode: the track receives no MIDI, so an Event mute has no effect.

## Known limits

- **Selecting a pad with bank A during playback is not fully reliable.** The MPC does not tell a plugin whether a note
  comes from a pad or from the sequencer, so MPCtakt has to guess. A pad you hit may not be selected, or a note of the
  sequence may change the pad shown. The sound itself is not affected. **Reliable alternatives:** bank C, which selects a
  pad without playing it; the Cur Pad knob; or Follow on *Stopped* or *Locked*. With the transport stopped, bank A selects
  normally.
- MPC kits (`.xpm`): only the first 16 sounds are loaded, one layer per pad (see [MPC kits](#mpc-kits)).
- One MPCtakt per project.
- 4 voices per pad; files longer than 60 s are cut.
- The MPC keeps Shift for itself, and its own pads cannot be lit by a plugin.
- After an update, an old project can keep its old Q-Link assignments: remove the plugin and add it again.
