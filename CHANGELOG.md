# MPCtakt: history

Newest first. The oldest notes are at the end. Page and control names are those of the version described.

## 0.58.1
- **MAIN**: only the useful settings are left (Base Note, Learn Base, Master, Follow, Hold, Bank Keys). The test
  settings Proto, Sync, Samples, Align, Pad Rule and Redraw are hidden and keep their usual values (saved projects are
  unchanged).

## 0.58
- **New look**, after TerraContour, in **blue**: two-choice settings as two segments with their names, the chosen one blue
  (Pre / Post, Free / Sync, One Shot / Gate...); on / off settings as a pill toggle with the setting's name and value;
  selectors (DELAY / REVERB / CHORUS, SC A / B, LFO 1 / 2 / 3) and keys as TerraContour's; texts in Titillium Web (the
  MPC's own font), larger (knob names and values too), centred in their boxes.
- **FILTER / EQ**: two spectra: **before** the stage (grey outline) and **after** it (blue bars). FILTER: before SRR / BR
  and the filter, after the filter; EQ: before and after the EQ. Two small FFTs every 80 ms, only while the page is shown.
- **SETUP**: COLOR comes before MAIN.

## 0.57.4
- **LFO Speed** in Sync (LFO page and EDIT): its Q-Link (and the data wheel) goes through the note values in order, each
  taking the same share of the travel; it used to jump one note value per tick. A value set elsewhere goes to the
  nearest note value.

## 0.57.3
- **Dly Time** in Tempo Sync: its Q-Link (and the data wheel) now steps through the 13 note values like the other lists
  (each takes 1/13 of the travel); it used to jump one note value per tick of the Q-Link.

## 0.57.2
- **Q-Links on lists and switches** behave as a plain knob would (each of the N values takes 1/N of the Q-Link's travel,
  as in StepFX or Loop-SaboteurXXL): a switch changes past half the travel. MPCtakt keeps the knob's position itself, so
  the setting always sits exactly on a value and never jumps back and forth. The data wheel goes through the same path.
- **CHORUS**: Cho Mode (Chorus / Flanger / Phaser) and Rich (chorus: a second pair of voices; flanger: more feedback;
  phaser: 8 stages instead of 4) take the place of 0.57's Flanger switch. The picture shows the phaser's sweep.
- **WAVE / AMP ENV**: a time axis inside the bottom of the picture (9 times, as on STRETCH).

## 0.57.1
- **Q-Link steps** rebuilt: the turn is measured from the MPC's own moves and added up; a setting with a few values
  moves one value per 10 % of the travel (was 3 %, and the value could jump back and forth when the MPC keeps its own
  value). Between steps the setting stays exactly on its value.
- **MASTER FX**: the knobs that show different settings (FX Main ... FX Extra, LFO Dest, SC Length) no longer get a
  fixed list from the build: Dly Time and Dly Pre go back to ms with Tempo Sync off (and turn smoothly), Rev Pre / Rev
  Size likewise, CHORUS no longer shows note values on Cho Depth.
- **DELAY** layout: Time, Fdbk, Width, Pre / Level, HP, LP, Dly>Rev / Tempo Sync, Ping Pong, Out, FX LFO Pad.

## 0.57
- **Q-Links step** on lists and switches: a short turn moves a setting with a few values one value (about 3 % of a turn
  per value; a switch turns on or off). The MPC turns Q-Links as continuous knobs whatever the skin says; MPCtakt now
  does the steps itself (only once the audio runs).
- **MIXER**: touching a fader lights its Q-Link bank.
- **MASTER FX** packed to the left, no holes; row 3: Tempo Sync, then Ping Pong (DELAY) / Freeze (REVERB) / Flanger
  (CHORUS), then the rest. New: **Dly Pre** (pre-delay before the first echo: ms, or a note value with Tempo Sync),
  **Freeze** (the reverb's tail holds), **Cho HP / Cho LP**, **Tempo Sync** for the chorus (Cho Speed as a note value,
  8 bars .. 1/64), **Flanger** (a short delay with feedback). **FX LFO Pad** moved from FX to MASTER FX. A slot an
  effect does not use has no name and its Q-Link does nothing. The CHORUS picture: the voice's delay over a time ruler.
- **LFO Dest**: Dly Time, Dly Fdbk, Rev Size and Cho Depth are offered only on the FX LFO Pad (no menu on this knob any
  more: its list depends on the pad).
- **SIDECHAIN**: one **SC Length** knob, in ms or as a note value (SC Len Mode); no small extra knob.
- Selectors (DELAY / REVERB / CHORUS, SC A / B, LFO 1 / 2 / 3) 160 x 44: stacked at the right of the picture on MASTER
  FX and SIDECHAIN, in the top line on LFO.
- FILTER / EQ: the spectrum starts empty (its bars were all at 0 dB the first time the page opened).
- New parameters at the end of the list: projects and automation made before are not shifted.

## 0.56.1
- **Q-Links**: touching a knob or a switch on the screen lights its Q-Link bank on every page (the on/off switches too);
  each Q-Link has the name of the control it turns; lists and switches step through their values (a switch has 2 steps);
  push buttons have no Q-Link any more, except on GEN (the Q-Links choose the types of sound there).
- **Program Mode** Q-Links: Level, Pan, Pitch, Gain / Cutoff, Reso, Drive, F Type / Attack, Decay, Sus Level, Release /
  Start, End, Dly Send, Rev Send of Cur Pad.
- **MASTER FX**: the knobs and their Q-Links take the names of the chosen effect (Dly Time, Rev Size, Cho Depth...); the
  picture follows every change of a knob and shows the chosen effect (REVERB could show DELAY's bars).
- Test on a **new project**: a project saved before keeps its old Q-Links.

## 0.56
- **Zoom per pad**: zooming on WAVE, AMP ENV or STRETCH applies to Cur Pad only. Another pad opens on its whole sound; a pad
  zoomed before is found again as it was left (until 0.55.1 the zoom stayed when the pad changed).
- **ZOOM OFF**, top right on WAVE, AMP ENV and STRETCH: the whole sound of Cur Pad again.
- **BROWSE** key: the pages are now KITS, GEN, SIMILAR, BROWSE.
- Manual: MPC kits (`.xpm`) load, only their first 16 sounds; what is read and what is not.
- Repository: the two MPC programs used by the tests have neutral names; personal kits and samples are ignored by git.
- The parameter Zoom Off is new, at the end of the list: automation and projects made before are not shifted.

## 0.55.1
- MASTER FX: no LFO rings on the first two knobs (with them, those knobs did not light their Q-Link bank nor gave the
  Q-Links their name); Out in row 2 (CHORUS: Cho>Rev and Cho Out side by side), Ping Pong / Tempo Sync / Rev Type in row 3.
- Rev Type (MASTER FX) steps through its 5 types again (the parameter dump saw no choices while DELAY was chosen).
- Rev Sync / Dly Sync turned off: the knobs show times again (the MPC kept the note values: the texts are now nudged).

## 0.55
- **Q-Links**: a page's rows of knobs are banks 1, 2, 3... in order (until 0.54 they kept the banks of their screen
  rows and the empty banks repeated the others: a knob touched on WAVE, AMP ENV, STRETCH, FILTER, BROWSE lit bank 3 or 4;
  on FX, LFO and the effect pages the first row lit bank 3 and bank 4 showed the first row).
- **MASTER FX** (MIX): DELAY, REVERB and CHORUS on one page (DELAY / REVERB / CHORUS at the top), as LFO: the knobs are
  views of the chosen effect, each with its own name; the picture follows. **SIDECHAIN** moved to MIX.
- **Rev Sync** (Tempo Sync with REVERB chosen): Rev Pre as a note value (0 .. 1/4), Rev Size as the decay's length
  (1/2 beat .. 8 bars) at the tempo; the picture's ruler in bars.beats.ticks (1, 2, 4 or 8 bars).
- **FILTER / EQ**: Level and Gain of Cur Pad at the right of the meter (touch, then the data wheel).
- **SIMILAR**: Same Type narrower, **Sim Type** beside it = the pad's type (Gen NN on GEN): Same Type searches that
  type (Auto = the type the library found for the sound). Fix: after RANDOM (or GENERATE of Vocal / Break Loop),
  SIMILAR went on from the pad's previous sound; the new sound is now its reference.
- **STRETCH**: BPM /2, BPM *2; TS Loop and TS Sync taller.

## 0.54
- **Pages: 5 at most per key** (26 instead of 29). **LFO**: one page for LFO 1, 2 and 3 (LFO 1 / LFO 2 / LFO 3 at the
  top); **SIDECHAIN**: one page for A and B (SC A / SC B at the top). Their knobs are views of the chosen LFO (of Cur
  Pad) or sidechain; the wave, dot, rings, curve, lamp and play head follow the choice. MUTE moved to MIX, COLOR to SETUP.
- **Spectrum** of Cur Pad (after its filter and EQ) behind the FILTER and EQ curves: 30 bands of 1/3 octave on the same
  logarithmic ruler (20 Hz..20 kHz), -72..0 dB, about 12 times a second, only while one of these pages is shown.
- **MIXER**: the faders are sliders that take the focus: the data wheel moves the touched one.
- **SC Pad, Out Ch, Out CC: Off** (Pad Off: the sidechain never starts; Out Ch / Out CC Off: no CC).
- **STRETCH**: **/2** and **x2** beside Orig BPM (40..240), **Pitch** (Cur Pad), TS Loop and TS Sync smaller.
- **GEN**: new types **808, Shaker, Lead** (generated) and **Vocal, Break Loop** (from the library); **RANDOM**: each pad
  that is not Keep gets a sound of its type from the library, at random (Gen Scope applies; UNDO on SIMILAR).
- Fix: GENERATE with Gen Scope Sample Only kept the sample but set the pad's level to the sound's suggested level (0.55
  to 0.85): the level now stays; Sample + Settings still gives the suggested level.
- Diagnostic: the follow log (Content/follow-log.txt) no longer fills with the sequencer's notes; it keeps the pads hit
  by hand, with the transport stopped too, and says when a pad was seen but not followed, and why.

## 0.53.5
- **Fix: the sidechain play heads (SC A, SC B) stood still for sequencer notes** and only moved for pads hit by hand.
  A note inside a 16-frame chunk (sequencer notes arrive at their sample offset) left the count of frames since the hit
  negative for good; hits by hand arrive at offset 0. The curves themselves always ran; only the head was wrong.
- DUCK: the knobs in the same order as MUTE, OUT, COLOR (pads 1-4 on the bottom row).
- SC A / SC B: Pad, Out Ch, Out CC, Min and Max move one whole number per click.

## 0.53.4
- **Fix: the MPC froze when the kit changed while playing** (sound, pads, buttons and screen stopped; Kit Prog with Auto
  Load). With Sync = Automate, a kit load told the MPC about its ~1300 settings one by one, at once; the black box
  showed that MPCtakt's own calls had all returned and that the MPC then stopped calling it. Sync = Display did not
  freeze. Now a kit load, an empty slot, a kit file, an MPC program, GEN, paste and pad defaults tell nothing setting
  by setting, whatever Sync is: one display update follows, as with Sync = Display.

## 0.53.3
- **Black box** (src/tk_blackbox.h): on a crash (SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT), Content/blackbox.txt gets
  the signal, the program counter and the call stack (file + offset), what each MPCtakt thread was doing and the last
  events (kit loads, saves, page changes...); then the MPC's own handler runs as before. A watchdog writes the same when
  a thread stays too long in one of MPCtakt's calls (audio 1.5 s, host 3 s, worker 20 s), with that thread's stack.
  Every 5 s, Content/blackbox-alive.txt shows the state. tests/blackbox_test.cpp, tests/stress_test.cpp (sanitizers).

## 0.53.2
- Diagnostic: while playing, every note-on (and every pressure or note-off that confirms a pad) is written with how
  it was judged, and every change of the selected pad, to Content/follow-log.txt (the last 400 lines, every 2 s): the
  selected pad sometimes follows sequencer notes on WAVE / AMP ENV.

## 0.53.1
- UP taken off the SIMILAR page again (ADD takes the folder open in BROWSE).

## 0.53
- **SIMILAR: the list goes on.** It used to stop at 96 sounds; near its end it now takes the next 96, as far as the
  library goes (the first ones stay in place). NEXT >, the wheel, the touch list and VARY KIT go on down instead of
  starting again from the top. The count shows "+" while more is to come.
- **Library: quick checks.** After a complete pass, Content/Similar/folders.bin keeps each folder's date. The passes
  at start and every 30 s then only look at the folders: a folder whose date has not changed (nothing added, removed
  or renamed in it) is not listed again. New sounds, new folders and removed sounds are found as before. SCAN lists
  every file again (a sound changed in place under the same name: only SCAN sees it); SCAN twice analyses everything.
  The first start after the update lists everything once more, to write folders.bin.
- The library holds up to 1 000 000 files (was 200 000).

## 0.52
- **OXI Colors, by page** (OXI firmware 1.3, script 1.11): MPCtakt sends 4 banks of colours (format 2, 199 bytes).
  Bank A: the sounds, dimmer when muted, not soloed or held. Banks C, E, G after the page shown: GEN Keep (bright when
  kept) / new sound / near sound; MUTE and MIXER mute (red) / solo (yellow) / held mute; KITS slots 1-48 of the bank
  (current white, used teal, empty dark); SIMILAR the pad shown / next / previous; elsewhere select / copy (the copied
  pad white) / paste (dark until something is copied). An older OXI firmware ignores format 2.

## 0.51
- **OXI Colors** (MIDI page, Off by default): the 16 pad colours go to an OXI ONE MK1 running the firmware
  "OXI ONE MPC" 1.2 with its controller script 1.10 ([MPCoxiOne](https://github.com/transistor2441/MPCoxiOne)).
  MPCtakt connects a port of its own to the OXI's USB port and sends the colours as SysEx (F0 7D 4F 58 0B 01, 16 x RGB,
  F7) when they change and every 2 s. On a track whose name contains "MPCtakt", the OXI's Pads page shows them: bank A
  in full (the sounds), C, E and G dimmer (the actions), B, D, F and H dark. It falls back to the MPC's colours 5 s after
  the last message. Without the OXI nothing is sent. The state shows after the MIDI Out state. The MPC's own pads still
  cannot be lit by a plugin (no SDK function): the screen colours of 0.50 are unchanged.
- Turn it on in one instance only (two would send in turn).

## 0.50.2
- Pad colours never wait for the SIMILAR library any more (a big index can keep it busy for seconds, and the colours
  were looked up with the state lock held: a project's loading could wait). Each pad's colour is worked out again only
  when its sample or Color changes.
- The MIDI port survey runs in a thread of its own; `Content/midiports.txt` says "survey started" until it is done.

## 0.50.1
- **MIDI port survey** (for the OXI ONE): 8 s after it loads, MPCtakt writes `Content/midiports.txt`: every client and
  port of the MPC's ALSA sequencer, and for the ports named "OXI" a connection test from a port of its own (made and
  undone at once, nothing sent). It tells whether MPCtakt could send its pad colours straight to the OXI ONE.

## 0.50
- **Pad colours, on the screen** (a plugin cannot light the MPC's pads: the SDK has nothing for them and the MPC drops
  a plugin's MIDI output). A pad without a sound has no colour. A pad with one is on **Auto**: the colour of its type
  (the library's type when the file is indexed, else from its name): kick red; snare, clap, rim orange; hats and
  shakers yellow; percussion green; loops teal; vocals cyan; cymbals blue; toms purple; bass and 808 magenta;
  chords, pads, leads, keys pink; fx and the rest white. **Color NN** (Auto or one of 12) chooses another one; it is
  kept in kits.
- Where: the new page **ROUTE > COLOR** (the 16 pads, a menu each, Q-Links), and **EDIT** (the Color menu, on the pad's
  colour, at the right of Cur Pad). Shown: MIXER (behind each pad number), MUTE, GEN, the ROUTE pages (a bar under
  each pad), and a tile before the pad's name on the pad and FX pages.

## 0.49
- **KITS**: an on-screen **keyboard** for names (4 rows: digits, letters, `-` `_` `.`, DEL, CLR, cursor < >, Aa for
  lower / upper case, SPACE; a key acts when the finger leaves it; the cursor starts after the kit's name) replaces
  Name Pos / Name Chr. **SAVE AS** saves the 16 pads as a new kit, with the name typed, in the first free slot of the
  bank from Kit Prog on (never over a kit), and Kit Prog goes there. Rename Kit / Rename Bank use the same name.
- **MIXER**: the name under the pad number no longer repeats the number.

## 0.48
- **MIXER**: the pad number on top of each strip (big, red); meters a little shorter, MUTE / SOLO / Out buttons lower.
- **Kits from BROWSE (or the drop folder) load into the current slot**: Kit Bank / Kit Prog stay where they are, so
  Save Kit stores the kit there (before, they jumped to the slot of the kit loaded).
- **Longer list lines** (BROWSE, SIMILAR): the SDK framework wrote at most 31 characters of a value text; it now
  writes up to 127 (framework patch in our SDK copy; the MPC reads value texts into a 256-byte buffer).
- **GEN > SIMILAR and VARY KIT walk down the list**: each press takes the next sound after the pad's current one
  (Close: the next, Medium: 2 further, Far: 5 further), never a sound already on another pad, and starts again at the
  end of the list. Before, they drew at random among the same few nearest sounds.

## 0.47
- **Pad banks.** On a plugin track each MPC bank is one octave above the previous one, so only A, C, E and G never
  share notes. **Bank A always plays** (GEN and MUTE no longer take bank A while stopped). **C, E, G** act on the page
  shown, silently, transport stopped or running (notes of a sequence on these banks act too: programmed mutes):
  - GEN: C = Keep / Change, E = a new sound for this pad (even on Keep; Gen Scope applies), G = a near sound from the library.
  - MUTE and MIXER: C = mute, E = solo, G = muted while held.
  - KITS: C, E, G load kits 1-16, 17-32, 33-48 of the current Kit Bank (an empty slot is skipped).
  - SIMILAR: C = this pad (its neighbours in the list), E = next near sound on this pad, G = previous.
  - Every other page: C = select the pad without playing it (as Sel Notes did), E = copy the pad's settings, G =
    paste them on this pad (the sample stays).
- **Sel Notes** is now **Bank Keys** (MIDI page): Off = banks C, E, G ignored.

## 0.46.1
- **SIMILAR, the data wheel** (again): a control takes the wheel's focus when it is touched, and the list's focus frame
  lay under the touch surface, so it never got it. A **scroll strip** (arrows, WHEEL) now sits at the right edge of the
  list: touch it and the wheel scrolls the list; a drag on it scrolls too. The small Sim Browse knob takes the focus
  again as well.
- Pad banks measured on the MPC Live III (plugin track): each bank is one octave above the previous one (A pad 1 =
  C-2, B = C-1, C = C0, D = C1), so neighbouring banks share 4 notes (A 13-16 = B 1-4). Banks A, C, E, G never overlap.

## 0.46
- **LFO Polarity and Offset** (per LFO and pad, on the LFO pages and in kits): **Polarity** Bipolar (the wave around the
  knob's value, as before), **Up** (only above) or **Down** (only below); **Offset** (-100..+100 %) moves the centre of
  the modulation, in Depth's units. With Depth at 0, Offset alone sets a fixed shift. The scope moved under the third row.
- **GEN**: **SIMILAR** beside NEW KIT and GENERATE gives the pads that are not Keep a near sound from the library;
  **Gen Scope** chooses what changes for all three: **Sample Only** (the pad's filter, effects, LFOs ... stay; a
  generated sound still sets how it plays) or **Sample + Settings** (every setting of the changed pads back to its
  default first). SAME KIT left KITS (its parameters keep their numbers).
- **EDIT**: **Duck** (Off / A / B / A+B, as on ROUTE > DUCK) in the free place.
- **SIMILAR**: the data wheel now scrolls the list (0.45 gave the list the focus but nothing to turn).
- **Types**: **vocal** again (rather than voice); **tonal** splits into **chord** (chord, stab), **pad** (pad, strings),
  **lead** (lead, pluck, arp, synth, brass) and **keys** (keys, piano, rhodes, organ, bell, mallets); **loop** into
  **drum loop** and **music loop** (loops are recognised first: "Kick Loop 120bpm" is a drum loop). Same Type takes the
  general type with its precise ones. The index sorts itself again at start (rules version 3), no new analysis.
- **MIDI page**: the last note received ("note 52 = Base+16"), to see which notes the pad banks B, C, D send.

## 0.45
- **SIMILAR**: the data wheel scrolls the list (the list itself takes the focus, framed); the analysis keeps how long it
  took ("last: 12 034 files in 41 min, 20 ms each", kept in `sources.json`) and shows the time spent while it runs;
  **Length** (5th weight, 50 %): the file's whole duration read from its header (WAV, AIFF, FLAC, OGG; MP3 from its
  bit rate), compared in log scale.
- **Types**: "vocal" is now **voice** (vox, vocal, voice, chant, choir, adlib ...), and **rim**, **shaker**, **crash**,
  **ride**, **808**, **riser**, **impact**, **texture** are new. Same Type takes a type with its general one or its
  precise ones (a crash finds crashes and cymbals; a cymbal finds cymbals, crashes and rides; hats and open hats).
- **No new analysis needed**: the index (version 2) records the version of the rules from names; a new one sorts the
  sounds again when the plugin starts (names, rules, neighbours' votes), and the lengths an older index lacks are read
  from the files' headers by the next pass (quick). Only a change of the analysis itself analyses everything again.
- **KITS > SAME KIT**: a new kit like this one, by **Generate** (GEN, its style and types) or **Similar** (the library,
  Vary Amt), changing the **Sounds** only or the **Sounds + Settings** (the changed pads' settings back to their
  defaults; Generate then sets its own levels and envelopes). Keep pads (GEN) are left alone.
- **Pads while playing**: a note at a block start that is not on a tick of the 960 PPQN grid is followed at once (it
  cannot come from the sequencer), also with Pad Rule Safe; one on a tick waits for its release or its pressure; the
  pressure alone no longer selects (a sequence recorded on the pads plays its pressure back: the page switched by itself).
- **MIXER**: the whole height, bigger texts (name, level, pan, gain, output), big MUTE and SOLO; "+0.0 dB dB" fixed.
  The LEVEL, PITCH, PAN and GAIN pages are gone (28 pages).
- **SDK 1.2 display** (checked again: MPCtakt is built on the latest SDK, 1.2): texts under 22 px enlarged where there
  was room; KITS Q-Link frames computed from the controls; no caption over a button any more.
- 2999 parameters.

## 0.44.2
- SIMILAR, big libraries: a **progress bar** under the list (an empty track while the files are listed, then the share
  analysed) and a status line with the **time left** ("Analysing 12 034 / 98 211 (12 %) - about 34 min left"), the
  pause while the transport runs, and the sorting of types at the end.
- Lighter for tens of thousands of files: the index is read by the analysis thread (the plugin no longer waits for
  it), written every 2 minutes and at the end (was every 250 files: the whole index each time); the types of unnamed
  sounds are voted at the end of a pass only, for the new sounds only, 256 at a time (searches go on meanwhile), with
  1500 named sounds at most as voters. Measured on a desktop CPU: 20 800 files in 49 s, index 6.7 MB, a search in
  4 ms, a pass with nothing new in 56 ms.
- 2994 parameters.

## 0.44.1
- SIMILAR: **ADD takes the folder open in BROWSE with all its subfolders** (16 levels). It used to take the selected
  entry when it was a folder, and opening a folder often selects its first subfolder: only that one was added. Each
  folder line shows its subfolders ("4210 (+37 sub)"); the status line counts files and folders while listing.
- **LFO Speed and Dly Time in Sync move one note value per step**: the knob is continuous for the MPC, so a value it
  leaves now goes on to the next note value in the direction it turned (1 bar, 1/2D, 1/2, 1/2T ...); Mult and the
  pad change are taken into account. Free stays continuous (Hz, ms).

## 0.44
- **SIMILAR** (BROWSE key, new page): the sounds nearest to Cur Pad's sample, from a library of folders you choose.
  - **Library** (right of the page): ADD takes the folder open (or the folder selected) in BROWSE; REMOVE (press twice)
    takes it out with its sounds; ON / OFF keeps it but leaves it out of the search; SCAN looks for new and changed files
    (twice within 3 s: analyses everything again). Analyse = When Stopped (default: the analysis waits while the
    transport runs) or Always. A folder inside one already there is refused; one that holds others takes their place.
  - **Analysis**: the first 2 s of each file after its onset, 66 numbers in 4 groups: Timbre (MFCC of the attack, body
    and tail), Tone (brightness, noisiness, bands), Shape (length, attack, decay, level over time, bursts) and Pitch
    (YIN pitch, how tonal, pitch drop, lowest peak). About 2 ms per file on a desktop CPU; on its own low-priority
    thread. The index lives in `Content/Similar` (`index.bin`, `sources.json`): a file is analysed again only when its
    size or date changes; the sounds of an unplugged drive stay (offline) and come back with it.
  - **Types**: kick, snare, clap, hat, open hat, cymbal, tom, perc, bass, tonal, fx, vocal, loop, other, from the file
    and folder names ("Kicks/BD 03" is a kick); a sound whose name says nothing gets the type of its 9 nearest named
    sounds (the library labels itself), else a rule of thumb. Same Type On (default) keeps the list to the reference's
    type (hats and open hats together).
  - **List**: 96 sounds at most, nearest first, with a match % (100 = the same sound, 0 = as far as a typical sound of
    the library); Per Folder (All, 1, 2, 3, 5; default 3) avoids ten variants of one pack in a row; copies of a file are
    left out. Timbre, Tone, Shape, Pitch Wt weigh the four groups (100, 70, 70, 40 %).
  - **Gestures**: each pad keeps a reference (its sample when the walk began). < PREV / NEXT > put the previous / next
    sound on the pad (heard in the groove, like Live 12's "swap to similar sample"); a tap on a line plays it, a second
    tap (or LOAD, or the data-wheel push) loads it; SET REF makes the pad's sound the new reference (to drift away);
    VARY KIT gives every pad that is not Keep (GEN page) a near sound (Vary Amt: Close = ranks 1-3, Medium 3-10, Far
    9-30, never the same sound on two pads); UNDO goes back (24 steps, by file path). A reference outside the library
    (a GEN sound) works too: it is analysed on the spot.
  - Tested on 356 real one-shots (808, Linn, acoustic kits): the 5 nearest are of the same kind 84 % of the time (89 %
    with Same Type), and 77 % of the unnamed sounds get the right type from their named neighbours.
- 2993 parameters (40 more, at the end: projects keep their values). 32 pages (the maximum).

## 0.43
- **BEAT removed** (the rhythm generator of 0.42): its notes stayed in the plugin, and a plugin cannot write into the
  MPC's sequencer (the SDK drops a plugin's MIDI output), so they could only reach the grid and the step sequencer
  through a detour (Export MIDI, or recording the MIDI port). The MPC's own sequencer stays the place for notes.
  The BROWSE key has BROWSE, KITS and GEN again; 42 parameters fewer (2952). A 0.42 project still loads (its BEAT
  lines are ignored).
- Everything else of 0.42.1 stays: desktop version, drop folder, GEN, MUTE.

## 0.42.1
- **Desktop version** (MPC software on a computer): the plugin folder now also holds `VST/macOS-arm64`,
  `VST/macOS-intel64` (`MPCtakt.vst`), `VST/windows-intel64` and `VST/windows-arm64` (`mpctakt.dll`), for MPCtakt and
  MPCtakt Out. Install the same folder in the desktop software's `VST2 Plugins` folder (on a Mac
  `~/Documents/MPC 3/VST2 Plugins` by default). The Mac bundles are signed ad hoc only; the Windows DLLs are unsigned.
- **Desktop layouts** (`GUI-Popout.json` for the plugin window, 960 x 573 on screen; `GUI-ProgramEdit.json` for the
  Program Edit panel, 602 x 359): one window with the six groups (PAD, FX, BROWSE, MIX, ROUTE, SETUP) as buttons along
  the top, the open group's pages as a second row, and the touch page under them. The lists open as pop-up menus. A
  layout drawn for the mouse comes with the cosmetic pass.
- **Drop folder** `Content/Drop`: a plugin made with the SDK has no window of its own (the MPC draws its pages), so
  files cannot be dragged onto it. Drop them in this folder instead (in the Finder or the MPC's browser): within a
  second or two MPCtakt takes them and moves them to `Content/Dropped/<date>/`. A kit `.json` is loaded; an MPC
  program `.xpm` (alone, or in a folder with its samples) is imported; audio files go on the pads from Cur Pad on, in
  name order. The result shows on the BROWSE page.
- **Beat Out** works without Beat Play: the notes go out on "MPCtakt Midi Out" without MPCtakt playing them, to
  record them in an MPC track and edit them in the grid and step sequencer.
- GEN: Gen Style and Gen Key step through their choices (they turned like continuous knobs).
- Windows builds: `localtime_r`, `dirent` and `_mkdir` replacements; `windows.h` included before the decoders
  (stb_vorbis redefines `__forceinline`, `L`, `C`, `R`).
- MIDI out (ALSA) stays MPC-only: on a computer the port is not opened.

## 0.42
- **BEAT** (BROWSE key), a rhythm generator: one note line per pad (16 steps per bar, 1, 2 or 4 bars) made from
  Beat Style (the 10 styles) and the pad's instrument (read from its file name: kick, BD, snare, clap, hat open / OH,
  hat / HH, rim, tom, ride, crash, rumble, bass, chord, stab, pad, riser, FX, perc ...; otherwise its GEN type).
  Kicks first (four on the floor, two-step, one drop, boom bap, electro ...); basses and rumbles placed around them;
  snares with ghost notes, hats with accents, Euclidean percussion, offbeat chords and skanks; fills in the last bar.
  Beat Density adds or removes notes, Beat Swing delays the odd 16ths (50-75 %).
- The page: settings on the left, the 16 lines on the right (first bar: X accent, o note, . rest) with a
  Change / Keep button each; on this page a **pad press toggles Change / Keep**. **Beat Gen** remakes the lines on
  Change. **Beat Play**: MPCtakt plays the lines on the host's grid while the transport runs (Gate pads hold for the
  note's length). **Beat Out**: the notes also go out on "MPCtakt Midi Out" (note Base Note + pad, channel 1), to be
  recorded in an MPC track. **Export MIDI** writes `Content/Patterns/<style> <date>.mid` (type 0, 96 ticks per
  quarter, swing included) to load in the MPC.
- The lines are saved with the project. Page DIAG removed (the MPC allows 32 tabs).
- **Pads on GEN, MUTE and BEAT act on the page only with the transport stopped.** While it runs, the sequencer's notes
  cannot be told reliably from pad hits (0.41 toggled mutes on its own with notes in the step sequencer): every note
  plays, and the on-screen Mute / Solo and Change / Keep buttons still work.

## 0.41
- **GEN in one page**: Style, Key, New Kit, Generate and the 16 pad types as small knobs laid out like the pads, each
  with a Change / Keep button. On this page a **pad press toggles Change / Keep** (silent); New Kit and Generate leave
  the pads on Keep alone. GEN PADS removed.
- **MUTE** (ROUTE key, the MIX key holds 8 tabs at most): the 16 pads with their names, Mute and Solo. On this page a
  pad tap toggles Mute, a hold (400 ms or more) toggles Solo. Pages GEN and MUTE take the pads only while shown (the
  probe is re-asked every 400 ms; any other page gives the pads back at once).
- **LFO**: Speed stays in place and follows Sync: Free = Hz (continuous, x Mult), Sync = Speed x Mult snapped to a note
  value (8 bars .. 1/64, dotted, triplets; Speed 16 x1 = 1 bar). Mult is back, as a multiplier x1/8 .. x256.
- **DELAY**: one Dly Time knob: ms in Free (10 .. 2000), a note value in Sync (the knob's travel in 13 steps).
- **Rumble**: one shot, rumble only (no kick), silent under the kick and swelling after it, 1/2 to 4 beats.
- **Generator**: style signatures on most sounds (techno tape and mono low end, hardtek clipping and 1-2 kHz bite,
  trance air and width, dnb transients, dub tape, wow and springs, ambient soft attacks and halls, hip hop vinyl,
  crush and tape, electro ring mod, industrial fold, ring mod and gated reverb); more engine settings (kick: second
  pitch drop, body saturation, knock, noise colour; snare: up to 4 shell modes, noise colour, second tail; hats:
  sizzle tail, ring pair; bass: 12 / 24 dB / band-pass, grit, sub octave, pre / post drive, pitch blip; chords:
  inversions, open voicings, octave doubling, unison).
- Text labels on the skin now show (their handle is valid).

## 0.40
- **Generator rebuilt** (`src/tk_synth*.h`): every type has several models picked with weights that depend on the
  style (10 kick models, 9 snares, 6 claps, 6 hats, 10 basses, 10 chord / stab / pad models, 9 percussions, 5 risers,
  8 effects ...), each made of layers (kick: click, body with a shaped pitch sweep, sub, tok, noise; snare: body,
  noise, snap, wires, ring ...) and a processing chain drawn from the style's character (grit, lo-fi, space,
  brightness, length, tightness): 6 kinds of drive that keep the envelope, EQ, filters, bit crush, compression,
  room / plate / spring / hall reverb, tempo echo. Styles are much further apart, and sounds of one type vary far more.
- **Rumble** (new type, GEN PADS): kicks on every beat into a long reverb, a dark delay, a tuned resonator or a
  synthetic sub, low-passed, distorted and ducked by the kick; a seamless loop of 1, 2 or 4 beats at the host tempo
  (optionally with the kick). In the new kits of Techno, Hardtek, Dub and Industrial.
- Long basses and pads are set to Gate. Lengths are capped per type.
- **Lists** (double tap / wheel click on a list): our own list overlay, the choices with a marker on the current one.
- **LFO**: Free = Speed in Hz (0.05 to 28 Hz, continuous, exponential); Speed and L Rate in their own slots (Mult
  left out: it no longer changes anything). Twins no longer share a slot (Dly Ms in its own slot, SC Length as a
  small knob beside the curve).
- **STRETCH**: a looping stretched pad stops when TS Loop or Stretch is turned off, and on release when the transport
  is stopped.

## 0.39
- **GEN** (BROWSE > GEN, GEN PADS): sounds made by synthesis (kick, snare, clap, hats, rim, tom, perc, short / long bass,
  chord, stab, pad, riser, FX, crash, ride) in 10 styles (Techno, Hardtek, Trance, Drum and Bass, Dub, Ambient, Hip Hop,
  House, Electro, Industrial) and a key (Auto or C..B). **New Kit** gives the 16 pads the style's types and new sounds
  (pads 1-2 kick, 3-4 snare, 5 short bass, 6 long bass, 7-8 open / closed hat, 9-16 a mix for the style); **Generate**
  renews only the pads whose type is not Keep. Files go to `Samples/Gen/<style> <date>/`; Save Kit keeps the kit.
- **35 kits** made the same way (banks 100-106: Techno, Hardtek, Trance, Drum and Bass, Dub, Ambient, Hip Hop, 5 each),
  with their samples in `Samples/Gen/`. Kits store samples under the samples folder as relative paths.
- **Reverb types**: Room, Hall, Plate, Spring, Shimmer (Rev Type on REVERB, saved in kits).
- **LFO**: Sync is a Free / Sync button; in Sync, **L Rate** replaces Speed in the same place, in steps
  (8 bars .. 1/64 with dotted and triplet values). Free: Speed with its rate in Hz.
- **DELAY**: Dly Time (note values, Sync) and Dly Ms (Free) share one place. Repeat marks now regular (96 columns, 12 per beat).
- **Sidechain**: all 16 settings on SC A / SC B (ROUTE > SIDECHAIN removed), trigger lamp, play head over the curve,
  Min / Max at the side of the curve, and the CC line says whether the CC is also used (other sidechain, MIDI Learn,
  CC table).
- **Meters** of Cur Pad on WAVE, FILTER and EQ. FX page: chain picture redrawn (send bus, Dly>Rev, Cho>Rev, returns).
- **VOL ENV renamed AMP ENV**. **Q-Links**: SubTab from 1 (0.38 at 0 shifted every page by one: the MPC counts from 1;
  test in a new project, the MPC keeps the old assignments in a project).
- **Lists**: the MPC's own list overlay stays empty, so a double tap / wheel click on a list opens the knob overlay,
  which shows the choice's name.
- 2934 parameters.

## 0.38
- **Sidechain A / B** (FX > SC A, SC B; ROUTE > SIDECHAIN, DUCK), after transistor2441's MIDIsidechain: a pad starts a
  curve (Linear, Exp, Log, S-Curve, Sine, Gate; Tension, Attack, Hold, Length in ms or Sync, Depth, Vel Sens, One Shot /
  Held). Each sidechain can: send it as a **MIDI CC** (Min..Max, Out Ch, Out CC) on the port "MPCtakt Midi Out" (opened as
  soon as a sidechain's CC Out is on), **duck pads** (Duck 01..16 = A, B or A+B: after the fader, sends included) and
  **duck the effect returns** (Duck FX). The SC pages draw the CC curve over 2 bars (or a time ruler). Saved in kits.
- **LFO rings**: a blue dot around each knob an LFO of Cur Pad moves (Pitch, Level, Pan, Start, filter, EQ, SRR, Bits,
  sends, next LFO's Speed / Depth, Dly Fdbk / Rev Size / Cho Depth for the FX LFO Pad), at the modulated value.
- **LFO Sync**: Free / Sync / **Trip** (triplets). Speed shows the cycle ("1 bar", "1/4", "1/8T"; Free: value and Hz)
  and follows Sync, Mult and the tempo at once.
- **STRETCH**: the waveform (same view as WAVE) with a ruler: time from Start, or bar.beat.tick at Orig BPM when
  stretched. The settings move under it.
- **WAVE**: Reverse is a button, as on EDIT. Page **SENDS** renamed **FX**, with a picture of the order of the effects.
- **Q-Links**: SubTab from 0 again (0.37 at 1 gave EDIT the Q-Links of WAVE). Grain no longer shown as an LFO speed.
- 2850 parameters.

## 0.37 (SDK 1.2)
- Built with the MPC Plugin SDK **1.2** (sub-tab grouping ported onto it); `plugin.json` records `"sdk-version": "1.2"`.
- **Q-Links**: SubTab written from 1 again, as the SDK 1.2 writes it for its own sub-pages (fnKeySubIndex 1 = SubTab 2).
  0.32 to 0.36 counted from 0, which put the knobs of each page on the wrong sub-tab.
- **No empty picture names** in the skin (SDK 1.2: an Image with `""` can crash the MPC); colour-only areas use `"Invalid"`.
- **Sounds mode tile** and **Track Edit icon** (`browser_images/`): MPCtakt shows up as a tile in Sounds > Plugins.
- Readability / touch (SDK 1.2 checks): MIXER Mute / Solo 70 x 48, faders 48 wide, values 22 px; effect texts 22 px.
- Pad names without the file's leading number ("01 Kick", not "01 01 Kick"); the header of the PAD / FX pages says
  "Pad 01   Kick".

## 0.36.1
- The MIDI port is named "MPCtakt Midi Out".

## 0.36
- **Kits carry the shared effects**: DELAY, REVERB and CHORUS settings (with Dly>Rev, Cho>Rev, Dly Sync / Ms) are saved
  in each kit (`"effects"` in the JSON) and set when the kit loads, Program Change included. **Kit FX** (KITS) Off
  keeps the current effects. Running tails are not cut.
- **LFO destinations Dly Time** (+-1 octave), **Dly Fdbk**, **Rev Size**, **Cho Depth**: the shared effects follow the
  LFOs of one pad, **FX LFO Pad** (SENDS, default pad 1); on other pads these destinations do nothing (the LFO page says so).
- **MIDI Out** (page MIDI, experimental): the plugin opens its own ALSA sequencer port "MPCtakt Midi Out" (libasound
  loaded at run time) and sends the settings of the CC table (CC Map) as Control Changes on the pad's channel when they
  change (no burst at start, at most 64 per 5 ms, CCs received are not echoed). The state of the port is shown on the
  page. Whether the MPC lists this port as a MIDI input is to be checked on the hardware.
- **Bank CC** moves to the MIDI page (its place on KITS goes to Kit FX). 2758 parameters.

## 0.35
- **Send 1..4** per pad (page SENDS): post-fader sends to four new outputs. On the MPC, an **MPCtakt Out** track with
  Bus = **Send n** plays that send: route the track to a submix with the effect at 100 % wet (or use its send knob to an
  MPC return with its fader down). No more doubling of the pads' outputs. The shared bus has 20 outputs (Bus 1..16 for
  the pads and the effects, Send 1..4); MPCtakt and MPCtakt Out must both be 0.35.
- Dly / Rev / Cho **Route** leave the pages (still read, for 0.34 projects); **Dly Out / Rev Out / Cho Out** stay.
- **DELAY**: **Dly Sync** (in time: Dly Time 1/32..1 bar) or Free (**Dly Ms**, 1..2000 ms).
- **Rulers** under the DELAY and REVERB pictures: 2 bars in bar.beat (delay in Sync), else seconds (0.25 to 32 s).
- **Drive Pre** now drives the filter itself (input and resonating state saturated: the resonance growls and
  compresses); before, Pre and Post sounded almost the same (about -25 dB of difference on LP filters).
- **EQ**: each band's shape above its column, knobs with larger names and values.
- LFO page: live text for the destinations SRR, Bits and the sends.
- 2754 parameters.

## 0.34
- **Sends to the MPC's returns**: Dly / Rev / Cho **Route** = MPCtakt (its own effect) or Bus 1..16: the dry send then
  goes to that bus; an MPCtakt Out on a track picks it up and the track's send feeds an MPC return (its fader down).
  **Dly / Rev / Cho Out** = Main or Bus 1..16: where MPCtakt's own effect comes out. **Dly>Rev**, **Cho>Rev**: part of
  the delay / chorus goes into the reverb. 16 buses are kept (several pads can share one).
- Pages **DELAY**, **REVERB**, **CHORUS** (MIX key), each with a live picture above its knobs: the echoes over 2 bars at
  the tempo, the decay to -60 dB with the pre-delay, the chorus voice's delay over its LFO; and a line of figures.
- Reverb: Dattorro-style diffusion, two slowly modulated lines, decorrelated left / right outputs.
- **STRETCH**: the Start-End region as bars, beats and ticks (4/4, 960 ticks a beat) at Orig BPM, live.
- **FILTER**: the curve and the ruler above the knobs; the live cutoff on the top line.
- **EQ**: type pictures taller, each shape stretched to its frame (they show what the type does, not to scale).
- **MIXER**: Out as large centred text; a double tap opens the list of outputs.
- FX key order: FILTER, EQ, SENDS, LFO 1..3. 2683 parameters.

## 0.33
- **Effects**:
  - per pad, page SENDS (FX key): **Dly Send, Rev Send, Cho Send** (after the pad's fader), **SRR** (1..64, keep one
    sample in n) and **Bits** (16..1), before the filter, as on the Digitakt;
  - FILTER: **Drv Type** Soft, Tape, Tube (asymmetric), Fold (sine wavefolder), Clip;
  - shared effects on the main output, pages DLY CHO and REVERB (MIX key): a tempo-synced stereo **delay** (1/32 to
    1 bar, feedback, ping-pong, width, HP / LP in the loop, level), an 8-line FDN **reverb** (size, pre-delay, damping,
    HP, LP, level), a stereo **chorus** (depth, speed, width, level). Each runs while it gets a send and during its tail.
  - LFO destinations SRR, Bits, Dly Send, Rev Send, Cho Send.
- **Time-stretch**, page STRETCH (PAD key), per pad: Stretch On, Orig BPM, TS Loop, TS Sync (Bar: a hit starts the loop
  where it would be had it started on a bar line), Grain (10..200 ms), Guess BPM (from the file name, "138 BPM" /
  "loop_128_", else from the region's length in 1..16 bars), and the speed ratio shown live. WSOLA-style grains: the
  content follows the host tempo, Pitch stays independent. Loops stop with the transport (and when the pad is hit
  again). `src/tk_stretch.h`.
- **Buttons with words**: every two-state control is a button that says what it does (REVERSE, MUTE, SOLO, SYNC...;
  two-choice settings show their value, e.g. Mode ONE SHOT / GATE). Mono on EDIT too.
- **MIXER**: Pan and Gain as small knobs, Out as text, larger MUTE / SOLO stacked, shorter meter and fader.
- **EQ**: bands start as Lo Shelf, Peak, Peak, Hi Shelf (Gain works at once; a band at 0 dB costs nothing). Before,
  they started Off, so Gain changed nothing, on the curve or in the sound.
- Thinner lines on the VOL ENV / WAVE envelope and on the FILTER / EQ curves.
- MUTE and SOLO pages removed (on MIXER now). 2580 parameters.
- To do after validation: the MIDI CC map for the new settings.

## 0.32
- **MIXER** (first page of MIX): 16 strips, pad 1 on the left: name, live meter (-48..+3 dB, after the effects, falling
  ~35 dB/s), Level fader, Pan, Gain, Mute / Solo buttons, Out. Faders and sliders are touch surfaces bound to the pads'
  own parameters; the Q-Links turn the 16 levels (bank 1 = pads 1..4).
- **Q-Links**: SubTab is written counted from 0 (as the MPC's sub-tab index). Before, each sub-tab got the Q-Links of
  the one before it (WAVE had EDIT's, EQ had FILTER's...).
- **EDIT**: Cur Pad, Sample, Level, Pitch / Start, End, Reverse, Mode / Out, Pan, Mute, Solo / Gain, Mono, Choke
  (the envelope stays on VOL ENV); EDIT 2 removed.
- **FILTER**: **Drv Pos** Pre / Post (default Post: the drive saturates the filtered sound, as on the Digitakt; Pre
  drives the filter's input, Moog style); the drive also works with the filter Off. The picture is now the filter's
  real response (exact, from the same coefficients) on the 20 Hz..20 kHz ruler, redrawn live with the modulated cutoff
  and resonance; the yellow mark shows the cutoff.
- **EQ**: smaller knobs, the four bands as columns, type picture beside Type, the EQ's response curve (live with the
  LFOs) over the ruler.
- **LFO**: Sync is a button that says SYNC ON / SYNC OFF; the small wave picture is gone (the scope shows it).
- **KITS**: Load Kit opens the bank's folder in the browser (BROWSE shows the kits: a kit previews its pads' samples in
  pad order, Load loads it and Kit Bank / Kit Prog follow). The browser has a "Kits (MPCtakt)" place. **Renaming**:
  Name Pos (cursor) and Name Chr (character) edit the name shown under the kit name; Rename Kit renames the selected
  kit ("005 Name.json" and its name inside), Rename Bank renames the bank's folder ("Bank 002 Name"). The MPC has no text
  entry for plugins, hence the two knobs.
- **MIDI**: the CC table has a 4th column (filter, EQ, LFO 1..3, Sync).
- **Crackles when opening WAVE / VOL ENV while playing**: display notifications go through a queue (24 per 5 ms) and
  the pictures' 3 s safety resend happens only while their page is shown; every page now has a probe so the plugin
  knows which page is open (FILTER / EQ / LFO / MIXER pictures are computed only for their page).
- 2374 parameters.

## 0.31
- **LFO 3** (page LFO 3 on the FX key; CC 49..56 in both maps).
- **Sync** per LFO (default Sync): Speed snaps to +-1, 2, 4, 8, 16, 32, 64, so Speed x Mult is always in time (the
  Digitakt's FUNC + Speed). The Speed value shows "16 sync". CC 118 / 119 = Sync of LFO 1 / 2.
- **Pictures**: small pictures of the type under F Type, the four EQ types and each LFO wave; FILTER shows the
  filter's shape, the **live cutoff** on a 20 Hz..20 kHz ruler (it moves with the LFOs) and the **audio path**
  (Sample -> Drive -> Filter -> EQ -> LFO Level / Pan -> Mute / Solo / Pan -> Out / Bus); each LFO page shows one cycle of
  its wave with a **dot that follows the LFO**, and the **modulated destination live** ("-> Pitch +3.20 st",
  "-> Cutoff 1.25 kHz"...). Film strips are resent 0.25 s / 0.9 s after an FX page opens (page probes), like WAVE.
- "Oth Speed / Oth Depth" are now **Nxt Speed / Nxt Depth**: LFO 1 -> 2 -> 3 -> 1.
- 2154 parameters.

## 0.30
Effects per pad, edited for Cur Pad on the new **FX** key (FILTER, EQ, LFO 1, LFO 2), saved in projects and kits,
automatable per pad (`fcut05`, `eq2gn11`, `l1spd03`...) and reachable by CC on the pad's channel.
- **Filter** (`src/tk_fx.h`): Off, LP 12, LP 24, HP 12, HP 24, BP, Notch (state-variable, trapezoidal), Ladder (4 poles,
  tanh feedback), Comb + / Comb - (tuned to Cutoff, Reso = feedback), Vowel (3 formants, Cutoff walks A E I O U, Reso
  narrows them), Phaser (6 all-passes at Cutoff, Reso = feedback). Cutoff 20 Hz..20 kHz, Reso 0..100 %, Drive 0..100 %
  (tanh before the filter).
- **EQ** 4 bands: Off, Peak, Lo Shelf, Hi Shelf, HP, LP, BP, Notch; Freq 20 Hz..20 kHz, Width (Q 0.1..18), Gain +-18 dB.
- **LFO 1 / LFO 2**, after the Digitakt: waves Tri, Sine, Square, Saw, Exp, Ramp, Random; Speed -64..63 x Mult
  1..2k (cycles per bar = Speed x Mult / 128 at the host tempo, 120 BPM without one; negative runs backward); modes
  Free, Trig (restart at each hit), Hold (keeps the value of the hit), One (one cycle), Half; Fade -64..63 (negative
  fades in, positive fades out after each hit); Phase (start phase); Depth -64..63. Destinations: Pitch (+-1 octave),
  Level, Pan, Cutoff (+-5 octaves), Reso, Drive, Start (at the hit), EQ1..4 Gain (+-18 dB), EQ1..4 Freq (+-3 octaves),
  Oth Speed / Oth Depth (one LFO modulates the other).
- Order: voices -> drive -> filter -> EQ -> LFO level / pan -> Mute / Solo / Pan -> main or bus. An effect costs nothing
  while it is Off; a pad stops being processed 2.5 s after its last voice.
- **CCs** (both maps): EQ 33..48, LFO 1 102..109 and LFO 2 110..117 (speed, mult, fade, dest, wave, phase, mode, depth);
  filter 70 / 74 / 71 / 75 (MPCtakt) or 76 / 74 / 75 / 57 (Digitakt). Digitakt map: Solo, Mode, Choke, Mono and the
  curves moved to 84..88, 91, 92.
- **Keys**: PAD (EDIT, WAVE, VOL ENV) · FX (FILTER, EQ, LFO 1, LFO 2) · BROWSE (BROWSE, KITS) · MIX · ROUTE · SETUP.
- Push buttons smaller (190 x 58).
- 1943 parameters (was 1331).

## 0.29
- **Push buttons that show the press**: red while the finger is down, grey again when it lifts (Button
  `gestureBehaviour` Hold + `ResetOnGestureEnd`). Presses are counted as they arrive (parameterChanged), so a tap
  shorter than the worker's pass is no longer lost (UP did nothing in 0.28).
- **CC Map** (page MIDI): MPCtakt (the 0.19 table) or **Digitakt** (Digitakt II numbers: Tune 16, Start 20, Length 21,
  Sample Level 23 -> Gain, Amp Attack 79, Hold 80 -> Sus Time, Decay 81, Sustain 82, Release 83, Volume 89, Pan 90,
  Mute 94; Play 17 -> Reverse, Slot 19 -> Sample; Solo 102, Mode 103, Choke 104, Mono 105, curves 106..108). The page
  shows both tables.
- **Function keys**: PAD (EDIT, WAVE, VOL ENV) · BROWSE · KITS · MIX (LEVEL, PITCH, PAN, GAIN, MUTE, SOLO) ·
  ROUTE (OUT, CHOKE, MONO, SAMPLE) · SETUP (MIDI, MAIN, EDIT 2, DIAG).
- The data wheel still needs a touch on Browse (or a cursor key) when BROWSE opens: a skin cannot choose which control
  has the focus when a page opens.

## 0.28
- **Push buttons look like buttons**: Load Kit, Save Kit, MIDI Learn, Clear Learn, Up, Load, Fav, Clear are drawn as
  plain keys (image Button, `gestureBehaviour` Instant, handle in `ResetOnGestureEnd`) instead of on/off switches;
  the key never looks latched. Feedback: Kit State, the browser's info line, Learn Info.
- **DIAG / Last CC** shows the channel, the controller and the value of the last CC received (`ch13 cc18 = 64`).
- MIDI out: not possible, the MPC discards MIDI sent by plugins (SDK: host-contract, FAQ).

## 0.27
- **MPC program import (.xpm)**: the browser lists `.xpm` files; selecting one shows how many pads it holds, **Load**
  (or the wheel push) puts pads A01..A16 into the 16 instruments: sample, tune (coarse + fine), volume (as Gain), pan,
  start / end, reverse, one shot / gate, mono / poly, mute group (as Choke). Envelopes, filters and the other banks of
  the program are not read; the other settings go back to their defaults. Samples are looked for next to the .xpm, in
  `<program>_[ProgramData]`, in a `*_[ProjectData]` folder next to it (or one level up), then in the samples folder.
  Save Kit keeps the result as an MPCtakt kit. MPC 3 programs (gzip + json) and MPC 2 programs (xml) are read.
- **Cur Pad** (was Cur Inst): shows `Pad 01`..`Pad 16` only; the sample's name is on the Inst Name line.
- **Push buttons**: Load Kit, Save Kit, MIDI Learn, Clear Learn, Up, Load, Fav, Clear act once per press and go back
  to off when the finger lifts (skin `ResetOnGestureEnd`). A button left on for more than 1.5 s (Q-Link, automation,
  an older skin) still acts when it is turned off again, so no press is lost.

## Function keys and sub-tabs (0.25)
The 20 pages now sit on the MPC's six function keys; pressing a key again steps to its next page (sub-tabs):
EDIT (EDIT, EDIT 2) · WAVE (WAVE, VOL ENV) · BROWSE · KITS (KITS, MIDI, MAIN, DIAG) ·
MIX (SAMPLE, LEVEL, PITCH, PAN, GAIN) · ROUTE (OUT, MUTE, SOLO, CHOKE, MONO).
Built with the `"key"` page field of gen_ui from inMusic's SDK pull request #40 (Kamil Kisiel, "group ui.json pages
onto one function key as sub-tabs"), applied to the local copy of the SDK 1.1 until it is merged. The Q-Links of each
page follow it (Tab / SubTab).

## File formats (0.24)
WAV (also ADPCM, A-law, mu-law... through dr_wav), AIFF / AIFC (8 to 32-bit, sowt, 32 / 64-bit float), FLAC, MP3 and
Ogg Vorbis, at any sample rate (resampled when loaded). Only the first 60 s of a file are read (30 s for a preview), so
a long MP3 never fills the memory. The browser lists every format; its info line names it.
Decoders: dr_flac, dr_mp3, dr_wav (David Reid, public domain or MIT-0) and stb_vorbis (Sean Barrett, public domain or
MIT), in `src/third_party/`.

## Page BROWSE 2 (0.24, after XLN Audio's XO)
The same list as BROWSE on the left (shared: same folder, same selection), and the **16 pads** on the right, laid out
like the MPC's pads (pad 1 bottom left), each with its sample's name; the Cur Inst pad is highlighted. **A tap on a pad
loads the selected file into it** (no Pad Load, no hardware pad to hit) and makes it Cur Inst; with a folder selected
the tap only selects the pad. BROWSE stays as it was.

## Q-Links (0.24)
The pages with empty slots used to leave Q-Links 9..16 unused. They now reach what is otherwise only touched: WAVE:
W Zoom, W Pos, W Y Zoom, Start, End, Attack, Decay, Release; VOL ENV: E Zoom, E Pos, E Y Zoom, Level, Gain, Pitch,
Start Pos, End Pos; BROWSE / BROWSE 2 / KITS / MIDI: Sample, Level, Pitch, Gain, Pan, Kit Bank / Prog, Master...

## MIDI CC and MIDI Learn (0.19)
Page **MIDI**: CC Rx (On / Off), CC Target, MIDI Learn, Clear Learn; the state of Learn and the CC table are shown on
the page.
- Fixed table: CC 7 Level, 9 Mute, 10 Pan, 14 Sample (value = sample number), 15 Solo, 16 Start, 17 End, 18 Pitch,
  19 Gain, 20 Attack, 21 Decay, 22 Sus Level, 23 Sus Time, 24 Release, 25 / 26 / 27 A / D / R Curve, 28 Reverse,
  29 Mode, 30 Choke, 31 Mono. CC 0 / 32 stay Bank Select, 120..127 are ignored.
- CC Target **Channel** (default): MIDI channel n changes instrument n. **Cur Inst**: any channel changes the instrument
  shown by EDIT.
- **MIDI Learn**: press it, move any control (knob, Q-Link, switch), then send a CC, or send the CC first. The page
  shows `CC 74 -> Release 03`. A learnt CC comes before the table; one CC per control. **Clear Learn** forgets them all.
  Learnt CCs are saved with the project (by parameter id).
- The values go straight to the parameters (no smoothing yet): fast CC sweeps of Level can click.

## Kits, banks and Program Change (0.18)
A **kit** is the sound of the 16 instruments: sample (by file name), Level, Pitch, Start, End, Attack, Decay, Sus Level,
Sus Time, Release, Reverse, Mode, the three curves, Gain, Pan, Choke, Mono. Not the mixer state (Out, Mute, Solo).
- Files: `Content/Kits/Bank 000/001 Name.json` (bank 0..127, kit 1..128, the name after the number). The same files work
  on the desktop and on the MPC: copy the `Kits` folder to move kits. Another folder can be set on the first line of
  `Content/kits_path.txt`. The files are plain JSON and can be edited; unknown keys are ignored, missing keys keep their
  current value, `"sus_time": "inf"` = Inf, `"mode": "Gate"` / `"One Shot"`. Three demo kits are in bank 0.
- Page **KITS**: Kit Bank, Kit Prog (shows the kit name, `-` = empty slot), **Load Kit**, **Save Kit**, PC Rx, Bank CC,
  Kit State (Loaded / Saved / Empty / Bad file / Missing smp / No folder / Write err, with the kit number), **Auto Load**.
  Kit Prog / Kit Bank step one by one (0.18.2: the MPC turned them in 1/100ths of the range and skipped kits); the
  name of the selected kit is shown in big under the knobs.
  Auto Load On (default, 0.18.1): turning Kit Prog or Kit Bank loads that kit when the knob rests for 0.4 s.
  Load Kit / Save Kit act on every press (0.18.1: each change of the button counts, so no press is lost).
  Save Kit overwrites the kit of that slot (its previous file is kept as `.json.bak`) or creates `NNN Kit NNN.json`;
  rename the file on the desktop to name the kit (keep the number in front).
- Loading an **empty slot** (Auto Load, Load Kit or Program Change) empties the 16 instruments and puts every kit
  setting back to its default (0.22), to start a new kit.
- **Program Change** n loads kit n+1 of the bank given by **Bank Select**: CC0 (default), CC32, or CC0 x 128 + CC32
  (setting Bank CC). PC Rx Off ignores Program Change. During playback the samples of the new kit are read first, then
  all settings and samples switch together; notes already playing finish with their old sample (hot swap).
- A missing sample leaves the instrument empty and Kit State says Missing smp.
- Projects now store the sample of each instrument by **file name** too: adding or removing files in the samples folder
  no longer changes what a saved project plays (projects saved before 0.18 still load by number).
- DIAG shows PC In, CC In, Last CC (what the MPC really sends to the plugin) and Probes.

## Redraw of the pictures (0.18 .. 0.19.5)
The MPC draws WAVE / VOL ENV before their pictures are ready and then redraws only what changes, so when a page opens
(the MPC asks the text of a probe parameter) the plugin changes the pictures for 0.1 s and back. MAIN > **Redraw**:
- *Flip 1 col* (default, 0.19.6): 0.25 s and 0.9 s after the page opens, a single waveform column goes one step lower
  for 0.1 s; the MPC then redraws the whole picture, with nothing visible blinking (measured on the MPC Live III).
- *Flip x1*: every non-empty waveform column, once, 0.5 s after the page opens (blinks once).
- *Flip x2*: every non-empty waveform column, 0.25 s and 0.9 s after (blinks twice).
- *Hair*: values sent again with a hair of change (0.17; did not redraw).
1.2 s after a project is loaded, the pictures saved with it are checked against the sound and recomputed if they
differ (0.19.1). DIAG > **Probes** counts the page openings the MPC reported.

## Pages WAVE and VOL ENV (0.17)
Both pictures read left to right in playing order: with Reverse, WAVE shows the file mirrored (S on the left).
- **WAVE**: the file on a **time axis**: Pitch up squeezes the waveform, Pitch down stretches it (zoom x0.25..x64).
  Red = played region, the volume envelope over it (amber, release included), the Start / End lines and amber lines
  at the ends of the attack, decay, sustain and release (0.19.6). Handles **S** and **E** on one row below the picture.
  Knobs: Cur Inst, **Start Pos**, **End Pos**, Pitch, Gain, Level, Mode, Reverse. Start Pos / End Pos place Start / End
  inside the visible part of the WAVE picture: zoom in for finer steps (at x64, one knob step is 64 times smaller than at
  x1). Their value reads the position in the file (ms or s).
- **VOL ENV**: the sound as it is played on a time axis, white lines at its start and its end, amber lines at the ends of
  the attack, decay, sustain and release (0.19.6), and the whole envelope. Handles **A**, **D**, **S** (end of the sustain) and **R** on one row below,
  always in this order (each one is the previous one plus its time). Strips on the right, with their letters:
  **S** = Sus Level (0..100 %), **A / D / R** = curves (fast / lin / slow).
  Knobs: Attack, Decay, **Sus Time**, Release / A Curve, D Curve, **Sus Level**, R Curve.
- **Sus Time** (0..10 s, top = **Inf**, default Inf): how long the sustain lasts before the release starts by itself,
  in Gate (unless the note-off comes first) and in One Shot. At Inf: Gate waits for the note-off (the pictures draw a
  nominal note-off: a plateau of 20 % of A + D, at least 50 ms), One Shot plays the sample to its end with no release.
  Also on EDIT 2 and page SUS TIME (one knob per instrument).
- dB scale left of each picture (bigger in 0.17): the top edge and the guide lines at half and quarter height. The
  waveform is drawn after Gain.
- Touch: one touch surface per handle row; the handle nearest to where the finger lands (within ~4 % of the width) is
  taken, then follows the finger. When two handles sit on top of each other (Decay 0: D on A), the first move decides:
  to the right the later one, to the left the earlier one. Zoom strip above: finger down on the point to keep, slide
  right = zoom +, left = zoom -. Strip right of the picture: slide up = taller waveform (x1..x16). Slide sideways on the
  picture: move the view. The views are saved with the project. Two-finger pinch is not used: on the MPC, two fingers in
  one touch area arrive mixed (measured by biomassa's touchProbe on an MPC One G2).
- Refresh: when a page opens (the MPC asks the text of a probe parameter) and every 3 s, every column, handle and label
  is reported again with a hair of change (1 or 2 millionths of its range), because the MPC seems to redraw only values
  that really change. What is shown stays the same.
- All fixed texts are drawn in the images: the MPC does not draw static Text labels.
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


# Early notes (0.5 - 0.26)

## What it does now
- 16 instruments, 4 voices each, velocity, sample-accurate note-on.
- Instrument *k* (0..15) answers MIDI note **Base Note + k**. Base Note defaults to **0**
  (= pad 1 of Pad Perform "Chromatic, C, lowest octave, bank A"). **Learn Base** sets it from the next pad you hit.
- Per instrument: Sample, Level, Pitch (+-24 st), Start, End, Attack, Decay, Sus Level, **Sus Time** (0.17), Release, Reverse, Mode (One Shot / Gate).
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
- Mixer-style tabs with one knob per instrument: SAMPLE, LEVEL, PITCH, OUT, PAN, MUTE, SOLO, CHOKE, MONO, GAIN (0.23:
  START, END, ATTACK, DECAY, SUSTAIN, SUS TIME, RELEASE, REVERSE, MODE removed; those settings are on EDIT, WAVE and
  VOL ENV, and stay in projects, kits and automation).
- WAVE / VOL ENV show the instrument number and its sample's name, or `empty` (0.23). The pictures of long files are
  drawn from a peak table made when the file is loaded, so switching pads redraws faster (0.23).
- BROWSE: the selected file's info is written bigger (0.23).

### Sync (MAIN page) - experiment: can the screen follow the pad you play?
The MPC reads parameter values and texts when the plugin screen is opened. The plugin can try to tell it that
values changed. Try the modes in this order, with the EDIT tab displayed, while hitting different pads:
`Off` (reference) / `Automate` (audioMasterAutomate on 12 parameters) / `Display` (requestDisplayUpdate, rebuilds the page,
debounced 300 ms) / `Both` / `Timer` (requestDisplayUpdate twice a second). Save your project first.

## Per instrument (0.11)
Mute, Solo, Pan (L50..C..R50, balance), Choke group (Off, Grp 1..8: a hit fades the other members out in 2 ms),
Mono (sums a stereo sample). Pages MUTE / SOLO / PAN / CHOKE / MONO, and on EDIT (Pan, Mute, Solo) / EDIT 2 (Choke, Mono).

## Sample browser and preview (0.20, reworked after the MPC's own browser in 0.21)
Page **BROWSE** (after VOL ENV). On top: the current folder, and the selected file (length, rate, channels) or what was
just done. Left: 8 lines: `..` (the parent folder), the folders in brackets, then the .wav files, with a blue bar on the
selected line. Right: 8 **places**: the samples folder, favourite folders (`*`), recent folders (`>`, the last ones a
file was loaded from) and the drives (`/media/*` on the MPC, `/Volumes/*` on a Mac).
- **Touch**: sliding the finger up or down scrolls the list (0.22); a tap (no slide) on a folder (or on `..`) opens it,
  on a file selects it and plays it at once; a tap on a place goes there. The **UP** button (top left, always on
  screen) goes to the parent folder.
- **Browse** knob (or the data wheel once Browse is selected; touching the list does not take the wheel away): one line
  per step; the file plays once the knob rests (0.25 s). **Pushing the data wheel** on Browse opens the selected folder
  or loads the selected file into Cur Inst (0.22). **Open** does the same; **Up** = the UP button.
- **Preview** (Auto Prev On): played once at Prev Level on the main output, without touching any instrument or the notes
  playing (the first 30 s of a file). Moving to another line stops it.
- **Load**: the selected file goes into Cur Inst.
- Bigger texts (0.22): lines 30 pt, places 27 pt.
- The MPC's Shift key is not sent to plugins, so Shift + wheel / Shift + pad cannot be used.
- **Pad Load** On: after a file was selected, the next pad hit loads it into that pad instead of playing (the
  following hits play it). So: turn the knob or tap a file, hear it, hit the pad it should go to; repeat. Pad Load stays
  On until switched off. Bank C pads (Sel Notes) work too, silently.
- **Fav**: the current folder in / out of the favourites (4 at most). Favourites, recent folders and the last folder
  opened are kept in `Content/browser.json` (the browser opens where it was left).
- Loading is a hot swap: the file is read first, then switched; notes already playing finish with the old sample. A file
  outside the samples folder joins the list of samples (the Sample setting) after the folder's own files, up to 127 in
  all; projects and kits keep its full path.
- Not yet: cold swap (prepare several changes, then apply), replacing several instruments at once, other formats than
  WAV, a search by similarity.

## 0.26
- **Pads of bank A**: with the transport stopped, every pad moves WAVE / VOL ENV / EDIT to its instrument at once,
  even during Hold (Hold now only keeps a running sequence from pulling the page away). Bank C (Sel Notes) as before.
- **Playhead**: a green line runs over WAVE and VOL ENV while the current pad plays, transport stopped.
- **Q-Links**: each page's knobs reach only that page's controls; on pages with 8 or 4 controls the empty banks repeat
  the filled ones, so the Q-Link button never lands on an empty bank (the skin format cannot skip a bank).
- **Pad order**: the 16-knob pages (SAMPLE, LEVEL, PITCH, PAN, GAIN, OUT, MUTE, SOLO, CHOKE, MONO) are laid out like
  the pads: 1..4 on the bottom row, 13..16 on the top row.
- **BROWSE**: Browse is the only control of the page that takes the data wheel; **Clear** (in place of Open) leaves
  the current pad without sample. Cur Inst shows `-` when its pad has no sample. Page BROWSE 2 removed (its code stays).
