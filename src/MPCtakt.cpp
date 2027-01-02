// MPCtakt - PROTOTYPE 0.16: 16-instrument sample player with a "current instrument" editor page.
//
// Goals of this prototype (see docs/phase0.md):
//   * validate the audio engine design on the MPC: 16 instruments, polyphony, velocity,
//     Start/End, Reverse, pitch, ADSR, Gate/One Shot, hot swap of samples without blocking audio;
//   * validate that WAV files can be read from the plugin's Content/Samples folder (or from a
//     folder named in Content/samples_path.txt) by a worker thread, never by the audio thread;
//   * test what the MPC screen can show live (page ACT: 16 activity knobs driven by parameter values).
//
// Parameter layout (fixed; ids never change, see docs/phase0.md):
//   [0..15]   page MAIN : Proto, Base Note, Learn Base, Master, Refresh, Samples
//   [16..31]  page ACT  : Act 01..16   (display-only, set by the audio thread)
//   [32..207] one page per setting, 16 knobs each = one knob per instrument:
//             Sample, Level, Pitch, Start, End, Attack, Decay, Sustain, Release, Reverse, Mode
//   [208..220] EDIT page: Cur Inst + one proxy per setting. The proxies always show/edit the instrument
//             that was played last (or chosen with Cur Inst); a worker thread copies values both ways.
//   [223..238] Out 01..16: where each instrument goes (Main = this plugin's own output, Bus 1..16 = shared-memory bus
//             read by a "MPCtakt Out" plugin on another track), [239] EDIT proxy of Out, [240] Align.
//   [221]     Sync: how the plugin tells the MPC that the proxies changed (Off / Automate / Display / Both / Timer).
//
// Notes: instrument k answers to MIDI note (Base Note + k), k = 0..15. Base Note defaults to 0
// (the first pad of Pad Perform "Chromatic, C, lowest octave, bank A").

#include "mpc_plugin.h"
#include "tk_env.h"
#include "tk_kit.h"
#include "tk_audio.h"
#include "tk_xpm.h"
#include "tk_similar.h"
#include <array>
#include "tk_fx.h"
#include "tk_sendfx.h"
#include "tk_stretch.h"
#include "tk_midiout.h"
#include "tk_blackbox.h"
#include "tk_sidechain.h"
#include "tk_synth.h"
#if defined(_WIN32)
static inline struct tm* localtime_r(const time_t* t, struct tm* out) { return localtime_s(out, t) == 0 ? out : nullptr; }   // 0.42.1: desktop (Windows)
#endif
#include <ctime>
#include "dsp/wav.h"
#include "../common/mpctakt_bus.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <complex>
#include <random>

#if !defined(_WIN32) || defined(__MINGW32__)
  #include <dirent.h>
  #include <sys/stat.h>
#endif

namespace {

constexpr int   kInst            = 16;
constexpr int   kVoicesPerInst   = 6;        // voice slots per instrument (4 audible + 2 for stolen voices fading out)
constexpr int   kMaxAudible      = 4;
constexpr int   kStealFrames     = 96;       // fade-out of a stolen voice (2 ms): no click when a pad is hit fast
constexpr int   kMaxSamples      = 127;       // size of the Sample parameter range (0 = none)
constexpr int   kFadeFrames      = 64;        // fade-out at the end of the played region (no click)
constexpr double kMaxSampleSec   = 60.0;      // longer files are truncated (RAM budget)

// ---- parameter layout -------------------------------------------------------------------------
enum Global { gProto = 0, gBase, gLearn, gMaster, gRefresh, gSamples, kNumGlobal = 16 };
[[maybe_unused]] constexpr int kActBase = kNumGlobal;   // 16..31 (reserved, unused since 0.3)
constexpr int kPageBase = kNumGlobal + kInst;         // 32..
enum Page { pSample = 0, pLevel, pPitch, pStart, pEnd, pAttack, pDecay, pSustain, pRelease, pReverse, pMode, kNumPages };
constexpr int kEditBase  = kPageBase + kNumPages * kInst;   // 208: "current instrument" editor, appended (ids stay stable)
constexpr int kCurInst   = kEditBase;                       // 1..16: instrument shown by the editor page
constexpr int kSync      = kEditBase + 1 + kNumPages;       // how the plugin tells the MPC that values changed
constexpr int kFollow    = kSync + 1;                       // does the EDIT page follow the played pads? (Always / Stopped / Locked)
constexpr int kHold      = kSync + 2;                       // seconds the EDIT page stays on an instrument after you touched it
constexpr int kOutBase   = kHold + 1;                       // 223..238: Out 01..16 (0 = Main, 1..16 = Bus 1..16)
constexpr int kEOut      = kOutBase + kInst;                // 239: EDIT proxy of the Out setting
constexpr int kAlign     = kEOut + 1;                       // 240: delay the direct output by one block when buses are used (Auto / Off)
constexpr int kLiveCnt   = kAlign + 1;                      // 241: note-ons flagged "played live" by the host (diagnostic)
constexpr int kSeqCnt    = kAlign + 2;                      // 242: note-ons without that flag (diagnostic)
constexpr int kPlayZero  = kAlign + 3;                      // 243: note-ons at block offset 0 while playing (diagnostic)
constexpr int kPlayOther = kAlign + 4;                      // 244: note-ons at another offset while playing (diagnostic)
constexpr int kPressCnt  = kAlign + 5;                      // 245: aftertouch / pressure messages (diagnostic)
constexpr int kSelNotes  = kAlign + 6;                      // 246: notes Base+24..Base+39 select an instrument without playing it
constexpr int kOnTick    = kAlign + 7;                      // 247: offset-0 notes rejected because they sit exactly on a sequencer tick
constexpr int kLastWhy   = kAlign + 8;                      // 248: why the EDIT page last changed instrument (diagnostic)
constexpr int kPadRule   = kAlign + 9;                      // 249: Fast = select on note-on at offset 0, Safe = also require the note-off at offset 0
constexpr int kTickDist  = kAlign + 10;                     // 250: distance of the last offset-0 note to a 960 PPQN tick, 1/10 sample (9999 = no ppq)
constexpr int kOffZero   = kAlign + 11;                     // 251: note-offs at offset 0 while playing (diagnostic)
constexpr int kOffOther  = kAlign + 12;                     // 252: note-offs at another offset while playing (diagnostic)
// 0.11: per-instrument Mute, Solo, Pan, Choke group, Mono (16 each), then their EDIT proxies
enum Extra { xMute = 0, xSolo, xPan, xChoke, xMono, kNumExtras };
constexpr int kExtraBase = kAlign + 13;                     // 253..332
inline int xidx(Extra x, int inst) { return kExtraBase + (int)x * 16 + inst; }
constexpr int kEExtra    = kExtraBase + kNumExtras * 16;    // 333..337: EDIT proxies of the extras
// 0.11: page WAVE (display only, recomputed by the worker thread, see updateWave())
constexpr int kWaveX     = kEExtra + kNumExtras;            // 338: (0.11 touch surface, unused since 0.12: Start / End have their own handles)
constexpr int kWaveY     = kWaveX + 1;                      // 339: (unused since 0.12)
constexpr int kWCols     = 192;                             // waveform columns (skin: 6 px each)
constexpr int kWLevels   = 28;                              // bar heights per colour (frame = colour * kWLevels + height)
constexpr int kELevels   = 24;                              // envelope heights; a column draws a vertical segment lo..hi
constexpr int kEFrames   = 1 + kELevels * (kELevels + 1) / 2; // frame 0 = nothing, then one frame per (lo, hi) pair
constexpr int kWaveCol0  = kWaveY + 1;                      // 340..531: waveform columns
constexpr int kEnvCol0   = kWaveCol0 + kWCols;              // 532..723: envelope columns
// 0.13: envelope curves (-1..+1) per instrument for Attack / Decay / Release, then their EDIT mirrors
enum Curve { cAttack = 0, cDecay, cRelease, kNumCurves };
constexpr int kCurveBase = kEnvCol0 + kWCols;              // 724..771
inline int cidx(Curve c, int inst) { return kCurveBase + (int)c * 16 + inst; }
constexpr int kECurve    = kCurveBase + kNumCurves * 16;   // 772..774: EDIT mirrors
// 0.14: page WAVE zoom and handles (the handles are view positions 0..1 that the worker converts both ways)
constexpr int kZoom      = kECurve + kNumCurves;            // 775: 1x .. 32x
[[maybe_unused]] constexpr int kZoomOn = kZoom + 1;                       // 776: zoom centred on Start / End
constexpr int kHS        = kZoom + 2;                       // 777: handle S (Start), view position
[[maybe_unused]] constexpr int kHE = kZoom + 3;                       // 778: handle E (End)
[[maybe_unused]] constexpr int kHA = kZoom + 4;                       // 779: handle A (end of the attack)
[[maybe_unused]] constexpr int kHD = kZoom + 5;                       // 780: handle D (end of the decay)
// 0.15: Gain per instrument, two pictures (WAVE: file, ENV: time) with their views, touch surfaces, ENV columns.
// (kZoom / kZoomOn of 0.14 are kept for saved projects but no longer used.)
constexpr int kGainBase  = kZoom + 6;                       // 781..796: Gain 01..16 (dB, before Level)
constexpr int kEGain     = kGainBase + kInst;               // 797: EDIT mirror of Gain
constexpr int kWZoom     = kEGain + 1;                      // 798: WAVE zoom x (1..64)
constexpr int kWPos      = kWZoom + 1;                      // 799: WAVE view centre (fraction of the file)
constexpr int kWYZoom    = kWPos + 1;                       // 800: WAVE zoom y (1..16)
constexpr int kEZoom     = kWYZoom + 1;                     // 801: ENV zoom x
constexpr int kEPos      = kEZoom + 1;                      // 802: ENV view centre (fraction of the time span)
constexpr int kEYZoom    = kEPos + 1;                       // 803: ENV zoom y (waveform only)
constexpr int kHR        = kEYZoom + 1;                     // 804: handle R (end of the release), ENV view position
constexpr int kTouchPads = 22; /* 21: KITS keyboard (0.49) */                              // WAVE: zoom x, zoom y, S, E; ENV: zoom x, zoom y, A, D, R, Sus, A/D/R curve; 13, 14: pan (0.16)
constexpr int kTouch0    = kHR + 1;                         // 805..830: touch X / Y of surfaces 0..12 (ResetOnGestureEnd)
constexpr int kEGWave0   = kTouch0 + 2 * 13;                 // 831..1022: ENV page waveform columns
constexpr int kEGEnv0    = kEGWave0 + kWCols;               // 1023..1214: ENV page envelope columns
// 0.16: pan surfaces, VOL ENV start / end lines, dB labels, page probes
constexpr int kTouchB0   = kEGEnv0 + kWCols;                // 1215..1218: touch X / Y of surfaces 13, 14 (pan WAVE / VOL ENV)
constexpr int kHES       = kTouchB0 + 4;                    // 1219: VOL ENV line at the start of the sound (view position)
constexpr int kHEE       = kHES + 1;                        // 1220: VOL ENV line at the end of the sound
constexpr int kDbW0      = kHEE + 1;                        // 1221..1223: WAVE dB at the top edge, half and quarter height
constexpr int kDbE0      = kDbW0 + 3;                       // 1224..1226: VOL ENV dB labels
constexpr int kProbeW    = kDbE0 + 3;                       // 1227: the MPC asks its text when page WAVE opens
constexpr int kProbeE    = kProbeW + 1;                     // 1228: same for page VOL ENV
// 0.17: sustain time per instrument, sustain-end marker, fine Start / End (relative to the WAVE view)
constexpr int kSusTime0  = kProbeE + 1;                     // 1229..1244: Sus Time 01..16 (ms, top of the range = Inf)
constexpr int kESusTime  = kSusTime0 + kInst;               // 1245: EDIT mirror of Sus Time
constexpr int kHSus      = kESusTime + 1;                   // 1246: VOL ENV handle / line at the end of the sustain (view position)
constexpr int kWSus      = kHSus + 1;                       // 1247: WAVE line at the end of the sustain (view position)
constexpr int kSFine     = kWSus + 1;                       // 1248: Start Pos: Start as a position in the WAVE view (0..1)
constexpr int kEFine     = kSFine + 1;                      // 1249: End Pos
// 0.18: kits (Bank / Program Change), MIDI counters, redraw method of the pictures
constexpr int kKitBank   = kEFine + 1;                      // 1250: bank of kits 0..127 (folder "Kits/Bank 000")
constexpr int kKitProg   = kKitBank + 1;                    // 1251: kit 1..128 in the bank (= Program Change + 1)
constexpr int kKitLoad   = kKitBank + 2;                    // 1252: momentary: load kit Bank / Prog
constexpr int kKitSave   = kKitBank + 3;                    // 1253: momentary: save the 16 instruments as kit Bank / Prog
constexpr int kPcRx      = kKitBank + 4;                    // 1254: Program Change loads a kit (Off / On)
constexpr int kBankCC    = kKitBank + 5;                    // 1255: which Bank Select gives the bank: CC0 / CC32 / CC0*128+CC32
constexpr int kKitState  = kKitBank + 6;                    // 1256: result of the last kit action (display)
constexpr int kPcIn      = kKitBank + 7;                    // 1257: Program Changes received (diagnostic)
constexpr int kCcIn      = kKitBank + 8;                    // 1258: controllers received (diagnostic)
constexpr int kLastCc    = kKitBank + 9;                    // 1259: number of the last controller received (diagnostic)
constexpr int kProbes    = kKitBank + 10;                   // 1260: how many times the MPC asked a page probe (diagnostic)
constexpr int kRedraw    = kKitBank + 11;                   // 1261: how the pictures are pushed again when a page opens
constexpr int kAutoLoad  = kRedraw + 1;                     // 1262 (0.18.1): turning Kit Prog / Kit Bank loads the kit
constexpr int kKitName   = kAutoLoad + 1;                   // 1263 (0.18.2): display: bank * 129 + prog, its text = the kit's name
// 0.19: MIDI CC -> parameters (fixed table + MIDI Learn)
constexpr int kCcRx      = kKitName + 1;                    // 1264: controllers change parameters (Off / On)
constexpr int kCcTarget  = kCcRx + 1;                       // 1265: table CCs act on: the instrument of the MIDI channel / Cur Inst
constexpr int kLearn     = kCcRx + 2;                       // 1266: toggle: arm MIDI Learn (move a control, then send a CC)
constexpr int kLearnClr  = kCcRx + 3;                       // 1267: toggle: forget every learnt CC
constexpr int kLearnInfo = kCcRx + 4;                       // 1268: display: number of learnt CCs, text = state / last mapping
// 0.19.6: WAVE lines at the end of the attack, of the decay and of the release (as the sustain line)
constexpr int kWAtt      = kLearnInfo + 1;                  // 1269
constexpr int kWDec      = kWAtt + 1;                       // 1270
constexpr int kWRel      = kWAtt + 2;                       // 1271
// 0.20: sample browser with preview
constexpr int kBrwRows   = 8;                               // lines shown by page BROWSE
constexpr int kBrwRow0   = kWRel + 1;                       // 1272..1279: display, text = one line of the list
constexpr int kBrwSel    = kBrwRow0 + kBrwRows;             // 1280: display: highlight bar position (1 = top line)
constexpr int kBrwPath   = kBrwSel + 1;                     // 1281: display, text = current folder
constexpr int kBrwInfo   = kBrwSel + 2;                     // 1282: display, text = the selected file (length, rate, channels)
constexpr int kBrwKnob   = kBrwSel + 3;                     // 1283: Browse: one step = one line (recentred by the plugin)
constexpr int kBrwUp     = kBrwSel + 4;                     // 1284: toggle: parent folder
constexpr int kBrwOpen   = kBrwSel + 5;                     // 1285: toggle: open the folder / play the file again
constexpr int kBrwLoad   = kBrwSel + 6;                     // 1286: toggle: load the selected file into Cur Inst
constexpr int kPrevLvl   = kBrwSel + 7;                     // 1287: preview level
constexpr int kAutoPrev  = kBrwSel + 8;                     // 1288: selecting a file plays it
constexpr int kTouchL    = kBrwSel + 9;                     // 1289 / 1290: touch surface of the list (X, Y)
// 0.21: browser after the MPC's own: places / favourites / recent folders on the right, ".." line, pad load
constexpr int kPlaces    = 8;
constexpr int kPlace0    = kTouchL + 2;                     // 1291..1298: display, text = a place (drive, favourite, recent)
constexpr int kTouchP    = kPlace0 + kPlaces;               // 1299 / 1300: touch surface of the places
constexpr int kPadLoad   = kTouchP + 2;                     // 1301: Pad Load: the next pad hit loads the selected file into its pad
constexpr int kBrwFav    = kTouchP + 3;                     // 1302: toggle: the current folder in / out of the favourites
constexpr int kBrwEnter  = kBrwFav + 1;                     // 1303 (0.22): toggle, the data-wheel push on Browse: open the folder / load the file
constexpr int kTouchU    = kBrwEnter + 1;                   // 1304 / 1305: touch surface of the UP button
constexpr int kInstName  = kTouchU + 2;                     // 1306 (0.23): display, text = "05  HatO" (or "empty") on WAVE / VOL ENV
// 0.24: page BROWSE 2 (after XO): the list and a 4 x 4 grid of the pads; a tap on a pad loads the selected file there
constexpr int kPadName0  = kInstName + 1;                   // 1307..1322: display, text = "05 HatO" (pad 5 and its sample)
constexpr int kGridX     = kPadName0 + kInst;               // 1323: display: column of Cur Inst in the grid (0..1)
constexpr int kGridY     = kGridX + 1;                      // 1324: display: row of Cur Inst (0 = bottom row, pads 1..4)
constexpr int kTouchG    = kGridX + 2;                      // 1325 / 1326: touch surface of the grid
// 0.26
constexpr int kBrwClear  = kTouchG + 2;                     // 1327: toggle: Cur Inst without sample
constexpr int kWPlay     = kBrwClear + 1;                   // 1328: display: playhead on WAVE (view position)
constexpr int kEPlay     = kBrwClear + 2;                   // 1329: display: playhead on VOL ENV
// 0.29
constexpr int kCcMap     = kEPlay + 1;                      // 1330: CC numbers of the table: MPCtakt / Digitakt II
// 0.30: per-instrument effects (filter, 4-band EQ, 2 LFOs): kNumFx settings x 16 instruments, then their EDIT mirrors
enum FxSet {
    fsType = 0, fsCut, fsRes, fsDrive,                                       // filter
    fsEq0 = 4,                                                              // band b: fsEq0 + 4b + (type, freq, width, gain)
    fsLfo0 = 20,                                                            // LFO l: fsLfo0 + 9l + (wave, speed, mult, depth, dest, mode, fade, phase, sync)
    fsDrvPos = 47,                                                          // 0.32: Drive before / after the filter
    fsSrr = 48, fsBits, fsDrvType, fsSndDly, fsSndRev, fsSndCho,            // 0.33: SRR / BR, drive character, sends
    fsTsMode, fsTsBpm, fsTsLoop, fsTsGrain, fsTsSync,                       // 0.33: time-stretch
    fsSnd1, fsSnd2, fsSnd3, fsSnd4,                                         // 0.35: post-fader sends to the outputs Send 1..4
    fsRate0, fsRate1, fsRate2,                                              // 0.39: LFO 1..3 rate when Sync is on (note values)
    kNumFx };                                                          // 0.31: 3 LFOs, Sync
enum LfoField { lfWave = 0, lfSpeed, lfMult, lfDepth, lfDest, lfMode, lfFade, lfPhase, lfSync, kNumLfoFields };
constexpr int kNumLfo = 3;
inline int lfoSet(int l, int f) { return fsLfo0 + kNumLfoFields * l + f; }
enum LfoDest { ldOff = 0, ldPitch, ldLevel, ldPan, ldCut, ldRes, ldDrive, ldStart, ldEq1G, ldEq2G, ldEq3G, ldEq4G,
               ldEq1F, ldEq2F, ldEq3F, ldEq4F, ldNxtSpeed, ldNxtDepth, ldSrr, ldBits, ldSndDly, ldSndRev, ldSndCho,
               ldDlyTime, ldDlyFb, ldRevSize, ldChoDepth, kNumLfoDests };   // 0.36: shared effects (FX LFO Pad only)
constexpr int kFxBase    = kCcMap + 1;                       // 1331..: 47 settings x 16
constexpr int kEFx       = kFxBase + kNumFx * kInst;         // their EDIT mirrors
inline int fxIdx(int s, int inst) { return kFxBase + s * kInst + inst; }
// 0.31: display parameters of the FX pages (Cur Pad): type pictures, live LFO dot / cutoff marker, live texts, probes
constexpr int kIcFType   = kEFx + kNumFx;                    // filter type picture (frame = type)
constexpr int kIcEq0     = kIcFType + 1;                     // 4: EQ band type pictures
constexpr int kIcWave0   = kIcEq0 + 4;                       // 3: LFO wave pictures
constexpr int kCutMark   = kIcWave0 + kNumLfo;               // live cutoff on the frequency ruler (0..1, log)
constexpr int kCutLive   = kCutMark + 1;                     // text: live cutoff
constexpr int kLfoX0     = kCutLive + 1;                     // 3: live phase of each LFO (dot x)
constexpr int kLfoY0     = kLfoX0 + kNumLfo;                 // 3: live value (dot y)
constexpr int kLfoLive0  = kLfoY0 + kNumLfo;                 // 3: text: destination and its modulated value
constexpr int kProbeF    = kLfoLive0 + kNumLfo;              // FILTER page opened
constexpr int kProbeQ    = kProbeF + 1;                      // EQ
constexpr int kProbeL0   = kProbeQ + 1;                      // 3: LFO pages
// 0.32: FILTER / EQ curves (columns on the frequency ruler), mixer meters, page probes, kit / bank renaming
constexpr int kGCols     = 90;                               // columns of a curve (10 px each, 900 px = the ruler)
constexpr int kGLevels   = 24;                               // heights per column
constexpr int kGFrames   = 1 + kGLevels * (kGLevels + 1) / 2; // frame 0 = nothing, then (lo, hi) pairs (like VOL ENV)
constexpr int kFCol0     = kProbeL0 + kNumLfo;               // FILTER curve
constexpr int kQCol0     = kFCol0 + kGCols;                  // EQ curve
constexpr int kMeter0    = kQCol0 + kGCols;                  // 16: mixer meters (frame 0..kMeterFrames-1)
constexpr int kMeterFrames = 32;
constexpr int kProbeO    = kMeter0 + kInst;                  // every page without a picture
constexpr int kProbeM    = kProbeO + 1;                      // MIXER
constexpr int kNamePos   = kProbeM + 1;                      // KITS: renaming, cursor 1..24
constexpr int kNameChr   = kNamePos + 1;                     // character under the cursor
constexpr int kRenKit    = kNameChr + 1;                     // push: give the name to the selected kit
constexpr int kRenBank   = kRenKit + 1;                      // push: give the name to the selected bank
constexpr int kEditName  = kRenBank + 1;                     // text: the name being edited
// 0.33: send effects (global) and time-stretch helpers
constexpr int kDlyTime   = kEditName + 1;
constexpr int kDlyFb = kDlyTime + 1, kDlyPing = kDlyTime + 2, kDlyWidth = kDlyTime + 3, kDlyHp = kDlyTime + 4, kDlyLp = kDlyTime + 5, kDlyLevel = kDlyTime + 6;
constexpr int kRevSize   = kDlyTime + 7;
constexpr int kRevPre = kRevSize + 1, kRevDamp = kRevSize + 2, kRevHp = kRevSize + 3, kRevLp = kRevSize + 4, kRevLevel = kRevSize + 5;
constexpr int kChoDepth  = kRevSize + 6;
constexpr int kChoSpeed = kChoDepth + 1, kChoWidth = kChoDepth + 2, kChoLevel = kChoDepth + 3;
constexpr int kTsGuess   = kChoDepth + 4;                    // push: Orig BPM of Cur Pad from the file name or the length
constexpr int kTsInfo    = kTsGuess + 1;                     // text: stretch ratio of Cur Pad
// 0.34: send routing (an effect of MPCtakt, or the dry send to a bus: an MPCtakt Out sent to an MPC return), effect
// outputs (main or bus), delay / chorus into the reverb, pictures of the effects, the region's length on STRETCH
constexpr int kDlyRoute  = kTsInfo + 1;                      // 0 = MPCtakt's delay, 1..16 = the send goes to bus n
constexpr int kRevRoute = kDlyRoute + 1, kChoRoute = kDlyRoute + 2;
constexpr int kDlyOut = kDlyRoute + 3, kRevOut = kDlyRoute + 4, kChoOut = kDlyRoute + 5;   // 0 = main, 1..16 = bus n
constexpr int kDlyToRev = kDlyRoute + 6, kChoToRev = kDlyRoute + 7;                       // 0..100 %
constexpr int kProbeD = kDlyRoute + 8, kProbeR = kDlyRoute + 9, kProbeC = kDlyRoute + 10;
constexpr int kXCol0 = kDlyRoute + 11;                       // 90 columns: the picture of DELAY / REVERB / CHORUS
constexpr int kTsRegion = kXCol0 + kGCols;                   // text: the region in bars.beats.ticks at Orig BPM
constexpr int kXInfo = kTsRegion + 1;                        // text: what the effect picture shows
// 0.35: delay in time with the tempo or free (ms), time ruler under the effect pictures
constexpr int kDlySync = kXInfo + 1;                         // Free / Sync
constexpr int kDlyMs = kDlySync + 1;                         // delay time when Free (ms)
constexpr int kXRuler = kDlyMs + 1;                          // frame of the ruler: 0 none, 1 = 2 bars, 2.. = kRulerSec
// 0.36: kits carry the shared effects; LFOs of one pad modulate them; MIDI out through a virtual ALSA port
constexpr int kKitFx = kXRuler + 1;                          // loading a kit sets DELAY / REVERB / CHORUS too (Off / On)
constexpr int kFxPad = kKitFx + 1;                           // the pad (1..16) whose LFOs may modulate the shared effects
constexpr int kMidiOut = kFxPad + 1;                         // Off / On: CCs of the table sent on a virtual MIDI port
constexpr int kMidiOutState = kMidiOut + 1;                  // text: state of the port (diagnostic)
// 0.38: sidechain A / B (a curve started by a pad: MIDI CC, ducked pads, ducked effect returns)
enum ScField { scPad = 0, scCurveF, scTension, scAttack, scHold, scLenMode, scLenMs, scLenSync, scDepth, scVelSens, scTrigMode,
               scMin, scMax, scCcOn, scOutCh, scOutCc, scDuckFx, kNumScFields };
constexpr int kSc0 = kMidiOutState + 1;                       // 2 x kNumScFields
inline int scIdx(int g, int f) { return kSc0 + g * kNumScFields + f; }
constexpr int kDuck0 = kSc0 + 2 * kNumScFields;               // Duck 01..16: Off / A / B / A+B
constexpr int kProbeS = kDuck0 + 16;                          // probe of the STRETCH page
constexpr int kProbeSa = kProbeS + 1, kProbeSb = kProbeSa + 1; // probes of the SC A / SC B pages
constexpr int kNumRulerT = 9;
constexpr int kRulerT0 = kProbeSb + 1;                        // texts under the STRETCH picture (time or bar.beat.tick)
constexpr int kNumRings = 30;
constexpr int kRing0 = kRulerT0 + kNumRulerT;                 // 0.38: LFO rings: where the modulated value is (0 = none)
constexpr int kRingFrames = 64;
// 0.39: kit generator, meter of Cur Pad, sidechain lamps and play heads, reverb types, 6 more columns for the effect pictures
constexpr int kGenStyle = kRing0 + kNumRings;
constexpr int kGenKey = kGenStyle + 1;                         // Auto, C .. B
constexpr int kGenNew = kGenKey + 1;                           // push: new kit (style's pads) and generate all
constexpr int kGenGo = kGenNew + 1;                            // push: generate the pads that are not Keep
constexpr int kGenInfo = kGenGo + 1;                           // text
constexpr int kGen0 = kGenInfo + 1;                            // Gen 01..16: Keep / Kick / ... (tk::syn::Type)
constexpr int kMeterCur = kGen0 + 16;                          // meter of Cur Pad (WAVE, FILTER, EQ)
constexpr int kScLamp0 = kMeterCur + 1;                        // 2: lamp of sidechain A / B (0 / 1)
constexpr int kScHead0 = kScLamp0 + 2;                         // 2: play head over the curve (0..1)
constexpr int kRevType = kScHead0 + 2;                         // Room, Hall, Plate, Spring, Shimmer
constexpr int kXColX0 = kRevType + 1;                          // columns 90..95 of the effect pictures
constexpr int kXCols = 96;
constexpr int kProbeG = kXColX0 + (kXCols - 90);                // 0.41: page GEN shown (pads toggle Change / Keep)
constexpr int kProbeMu = kProbeG + 1;                             // 0.41: page MUTE shown (pads mute, long press solo)
constexpr int kGenKeep0 = kProbeMu + 1;                           // 0.41: Gen Keep 01..16 (Change / Keep)
// (0.42 had BEAT here, the rhythm generator, removed in 0.43: a plugin cannot write into the MPC's sequencer)
// 0.44: SIMILAR, the similar-sample search, and its library of folders (tk_similar.h)
constexpr int kSimRows = 8, kSrcRows = 4;
constexpr int kSimRow0 = kGenKeep0 + 16;                          // 8 displays: the nearest sounds of Cur Pad's reference
constexpr int kSimSel = kSimRow0 + kSimRows;                      // display: bar on the selected line (1 = top)
constexpr int kSimQuery = kSimSel + 1;                            // text: the reference, its type, the position
constexpr int kSimInfo = kSimQuery + 1;                           // text: the library (or the last action)
constexpr int kSimKnob = kSimInfo + 1;                            // Sim Browse: one step = one line
constexpr int kSimEnter = kSimKnob + 1;                           // the data-wheel push on Sim Browse: load the line
constexpr int kSimTouch = kSimEnter + 1;                          // 2: touch surface of the list (X, Y)
constexpr int kSimPrev = kSimTouch + 2, kSimNext = kSimPrev + 1, kSimLoad = kSimPrev + 2, kSimVary = kSimPrev + 3,
              kSimUndo = kSimPrev + 4, kSimRef = kSimPrev + 5;   // push buttons
constexpr int kSimW0 = kSimRef + 1;                               // 4: Timbre, Tone, Shape, Pitch (0..100 %)
constexpr int kSimType = kSimW0 + 4;                              // Same Type: Off / On
constexpr int kSimFolder = kSimType + 1;                          // Per Folder: All, 1, 2, 3, 5
constexpr int kSimAmt = kSimFolder + 1;                           // Vary: Close, Medium, Far
constexpr int kSimScan = kSimAmt + 1;                             // Analyse: When Stopped / Always
constexpr int kSrcRow0 = kSimScan + 1;                            // 4 displays: the library's folders
constexpr int kSrcSel = kSrcRow0 + kSrcRows;                      // display: bar
constexpr int kSrcTouch = kSrcSel + 1;                            // 2: touch surface of the folders
constexpr int kSrcAdd = kSrcTouch + 2, kSrcRemove = kSrcAdd + 1, kSrcOn = kSrcAdd + 2, kSrcScan = kSrcAdd + 3;   // push
constexpr int kSrcInfo = kSrcScan + 1;                            // text: what Add would add
constexpr int kSimProg = kSrcInfo + 1;                            // 0.44.2: progress bar (0 = hidden, 1/40 = listing, up to 1)
constexpr int kSimLen = kSimProg + 1;                             // 0.45: Length, the weight of the file's duration (0..100 %)
constexpr int kKitSame = kSimLen + 1;                             // 0.45: KITS: Same Kit (push): a new kit like this one
constexpr int kKitVia = kKitSame + 1;                             //   by Generate (GEN) or Similar (the library)
constexpr int kKitScope = kKitVia + 1;                            //   changing the Sounds, or the Sounds + Settings
constexpr int kSameInfo = kKitScope + 1;                          //   text: what SAME KIT did
// 0.46: LFO Polarity (Bipolar / Up / Down) and Offset (-100..+100 %), per LFO and pad, and their EDIT mirrors;
// the EDIT page's Duck mirror. Appended here: the parameters before them keep their numbers.
constexpr int kLfoPol0 = kSameInfo + 1;                           // [lfo * 16 + pad]
constexpr int kLfoOfs0 = kLfoPol0 + 3 * 16;
constexpr int kELfoPol0 = kLfoOfs0 + 3 * 16;                       // 3 mirrors
constexpr int kELfoOfs0 = kELfoPol0 + 3;                           // 3 mirrors
constexpr int kEDuck = kELfoOfs0 + 3;                              // mirror of Duck NN
// 0.47: page probes of KITS and SIMILAR (the pad banks C, E, G act on the page shown)
constexpr int kProbeK = kEDuck + 1, kProbeSi = kEDuck + 2;
// 0.49: MIXER names without the pad number; KITS: SAVE AS and the on-screen keyboard (a touch surface, X / Y)
constexpr int kMixName0 = kProbeSi + 1;                          // [16] display: the sample name of pad k
constexpr int kKitSaveAs = kMixName0 + kInst;                    // push: save the pads as a new kit (first free slot), named
constexpr int kKbTouch = kKitSaveAs + 1;                         // 2: the keyboard's touch surface
// 0.50: pad colours (on the screen: the MPC's pads cannot be lit by a plugin). Color NN: Auto (by the type of sound)
// or one of 12; Pad Hue NN: what is shown (0 = no sound = no colour); Cur Hue: the edited pad's; Color: EDIT's mirror.
constexpr int kNumHues = 12;
constexpr int kPadColor0 = kKbTouch + 2;                         // [16] choice: Auto, Red ... White
constexpr int kPadHue0 = kPadColor0 + kInst;                     // [16] display 0..12
constexpr int kCurHue = kPadHue0 + kInst;                        // display 0..12
constexpr int kEColor = kCurHue + 1;                             // EDIT mirror of Color NN
// 0.51: the pad colours on the OXI ONE's pads (its firmware "OXI ONE MPC" 1.2 and script 1.10), Off / On
constexpr int kOxiColors = kEColor + 1;
// 0.54: one LFO page and one SIDECHAIN page instead of LFO 1-3 and SC A / SC B. Their knobs are views: each shows and
// edits the same setting of the LFO (of Cur Pad) or the sidechain chosen by LFO Sel / SC Sel (see syncViews).
constexpr int kLfoSel = kOxiColors + 1;                          // LFO 1 / 2 / 3
constexpr int kNumLv = 11;                                       // Speed, Mult, Fade, Dest, Wave, Phase, Mode, Depth, Sync, Polarity, Offset
constexpr int kLv0 = kLfoSel + 1;
constexpr int kLvProbe = kLv0 + kNumLv;                          // probe of the LFO page
constexpr int kLvWave = kLvProbe + 1;                            // picture of the wave (= Ic WaveN)
constexpr int kLvX = kLvWave + 1, kLvY = kLvX + 1;               // live dot (= H LNX / H LNY)
constexpr int kLvLive = kLvY + 1;                                // text (= LN Live)
constexpr int kLvRing0 = kLvLive + 1;                            // 2: rings of LFO Speed / LFO Depth (= Ring LN Speed / Depth)
constexpr int kScSel = kLvRing0 + 2;                             // A / B
constexpr int kScV0 = kScSel + 1;                                // kNumScFields views
constexpr int kScVProbe = kScV0 + kNumScFields;
constexpr int kScVLamp = kScVProbe + 1, kScVHead = kScVLamp + 1;
// 0.54: STRETCH: Orig BPM halved / doubled (push); GEN: RANDOM (push): each pad that is not Keep gets a sound of its
// type from the library, at random; FILTER / EQ: the spectrum of Cur Pad (after its filter and EQ), 30 bands of 1/3 octave
constexpr int kBpmHalf = kScVHead + 1, kBpmDouble = kBpmHalf + 1;
constexpr int kGenRandom = kBpmDouble + 1;
constexpr int kSpecBands = 30, kSpecLevels = 16;
constexpr int kSpec0 = kGenRandom + 1;                           // 30 displays: 0 = nothing, 1..16 = height
// 0.55: MASTER FX: DELAY, REVERB and CHORUS on one page (MFX Sel), as LFO: views of the chosen effect's settings.
// Slots 0..6 are 0..1 views (the effect's own range, text and unit); 7..10 copy the definition they show.
constexpr int kMfxSel = kSpec0 + kSpecBands;                    // Delay / Reverb / Chorus
constexpr int kNumMv = 11;
constexpr int kMv0 = kMfxSel + 1;
constexpr int kMvProbe = kMv0 + kNumMv;
constexpr int kMvRing0 = kMvProbe + 1;                          // 2: rings of slot 0 (Rev Size, Cho Depth) and slot 1 (Dly Fdbk)
constexpr int kRevSync = kMvRing0 + 2;                          // 0.55: Free / Sync: pre-delay and decay as note values
// 0.55: SIMILAR: the type of Cur Pad (= its Gen NN on GEN); Same Type searches that type (Keep = the sound's own)
constexpr int kSimPadType = kRevSync + 1;
// 0.56: ZOOM OFF (push): WAVE, AMP ENV and STRETCH
constexpr int kZoomOff = kSimPadType + 1;
// 0.57: Dly Pre (ms, or a note value with Dly Sync), Rev Freeze, Cho HP / LP, Cho Sync (Speed as a note value), Flanger,
// and MASTER FX's 12th slot (the views come first in the list: the new one is at the end so nothing shifts)
constexpr int kDlyPre = kZoomOff + 1;
constexpr int kRevFreeze = kDlyPre + 1;
constexpr int kChoHp = kRevFreeze + 1, kChoLp = kChoHp + 1;
constexpr int kChoSync = kChoLp + 1, kChoFlanger = kChoSync + 1;
constexpr int kMvX = kChoFlanger + 1;
constexpr int kQlStep = kMvX + 1;   // 0.57.2: Q-Link speed on lists and switches, % of a plain knob's (100 = each value 1/N of the travel)
constexpr int kChoMode = kQlStep + 1, kChoRich = kChoMode + 1;   // 0.57.2: Chorus / Flanger / Phaser, Rich
constexpr int kSpecPre0 = kChoRich + 1;   // 0.58: 30 displays, the spectrum before the filter (FILTER) / before the EQ (EQ)
constexpr int kNumParams = kSpecPre0 + 30;
// 0.55: what view i of MASTER FX shows for effect e (0 Delay, 1 Reverb, 2 Chorus); -1 = nothing. 0.57: 12 views (the
// 12th is kMvX), no holes: each effect's settings are packed to the left, row by row. On the page: row 1 views 0-3,
// row 2 views 4-7, row 3: view 9 (Tempo Sync, a switch), view 8 (Ping Pong / Freeze / Flanger, a switch), views 10, 11.
constexpr int kNumMvAll = kNumMv + 1;
inline int mvIdx(int i) { return i < kNumMv ? kMv0 + i : kMvX; }
inline int mvOfIdx(int index) { return index >= kMv0 && index < kMv0 + kNumMv ? index - kMv0 : index == kMvX ? kNumMv : -1; }
inline int mvTarget(int i, int e)
{
    static const int t[kNumMvAll][3] = {
        // 0.57.1: DELAY: Time, Fdbk, Width, Pre / Level, HP, LP, >Rev / Sync, Ping, Out, FX LFO Pad
        {kDlyMs, kRevSize, kChoDepth}, {kDlyFb, kRevPre, kChoSpeed}, {kDlyWidth, kRevDamp, kChoWidth}, {kDlyPre, kRevLevel, kChoLevel},
        {kDlyLevel, kRevHp, kChoHp}, {kDlyHp, kRevLp, kChoLp}, {kDlyLp, kRevOut, kChoToRev}, {kDlyToRev, kRevType, kChoOut},
        {kDlyPing, kRevFreeze, kChoRich}, {kDlySync, kRevSync, kChoSync}, {kDlyOut, kFxPad, kChoMode}, {kFxPad, -1, kFxPad} };   // 0.57.2: CHORUS: Rich, Mode
    return i >= 0 && i < kNumMvAll && e >= 0 && e < 3 ? t[i][e] : -1;
}
// 0.54: what view i of the LFO page shows for LFO l (EDIT mirrors: the LFOs of Cur Pad)
inline int lvTarget(int i, int l)
{
    static const int f[9] = {lfSpeed, lfMult, lfFade, lfDest, lfWave, lfPhase, lfMode, lfDepth, lfSync};
    return i < 9 ? kEFx + lfoSet(l, f[i]) : i == 9 ? kELfoPol0 + l : kELfoOfs0 + l;
}
// 0.51: the 12 colours for LEDs (7 bits, more saturated than the screen's, which look washed out on a pad)
const uint8_t kHueLed[kNumHues + 1][3] = { {0, 0, 0}, {127, 0, 0}, {127, 40, 0}, {127, 100, 0}, {70, 127, 0}, {0, 127, 0},
    {0, 127, 60}, {0, 110, 127}, {0, 30, 127}, {70, 0, 127}, {127, 0, 90}, {127, 30, 50}, {100, 100, 100} };
const char* const kLfoRateNames[] = { "8 bars", "4 bars", "2 bars", "1 bar", "1/2D", "1/2", "1/2T", "1/4D", "1/4", "1/4T",
                                      "1/8D", "1/8", "1/8T", "1/16D", "1/16", "1/16T", "1/32", "1/32T", "1/64" };
const double kLfoRateBars[] = { 8, 4, 2, 1, 0.75, 0.5, 1.0 / 3, 0.375, 0.25, 1.0 / 6, 0.1875, 0.125, 1.0 / 12, 0.09375, 0.0625,
                                1.0 / 24, 1.0 / 32, 1.0 / 48, 1.0 / 64 };
constexpr int kNumLfoRates = 19;
const char* const kScSyncNames[] = { "1/64", "1/32", "1/16T", "1/16", "1/8T", "1/8", "1/8D", "1/4T", "1/4", "1/4D", "1/2", "1 Bar" };
const double kScSyncQuarters[] = { 1.0 / 16, 1.0 / 8, 1.0 / 6, 1.0 / 4, 1.0 / 3, 1.0 / 2, 3.0 / 4, 2.0 / 3, 1.0, 1.5, 2.0, 4.0 };
constexpr int kNumScSync = 12;
// 0.38: the knobs that show where an LFO moves their value (ring names = parameter names on the pages)
const char* const kRingNames[kNumRings] = { "Pitch", "Level", "Pan", "Start", "Start Pos", "Cutoff", "Reso", "Drive",
    "EQ1 Gain", "EQ2 Gain", "EQ3 Gain", "EQ4 Gain", "EQ1 Freq", "EQ2 Freq", "EQ3 Freq", "EQ4 Freq", "SRR", "Bits",
    "Dly Send", "Rev Send", "Cho Send", "L1 Speed", "L2 Speed", "L3 Speed", "L1 Depth", "L2 Depth", "L3 Depth",
    "Dly Fdbk", "Rev Size", "Cho Depth" };
const double kRulerSec[] = {0.25, 0.5, 1.0, 2.0, 4.0, 8.0, 16.0, 32.0};   // spans of the time rulers (frames 2..9)
// 0.55: rulers in bars.beats.ticks (frames 10..13): 1, 2, 4, 8 bars of 4/4
const int kRulerBars[] = {1, 2, 4, 8};
constexpr int kRulerBar0 = 2 + (int)(sizeof(kRulerSec) / sizeof(kRulerSec[0]));
constexpr int kNumRulers = kRulerBar0 + 4;
const double kDlyBeats[] = {0.125, 1.0 / 6.0, 0.25, 1.0 / 3.0, 0.375, 0.5, 2.0 / 3.0, 0.75, 1.0, 1.5, 2.0, 3.0, 4.0};
const char kNameChars[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.";
constexpr int kNumNameChars = (int)sizeof(kNameChars) - 1;
constexpr int kNameLen = 24;
constexpr double kPrevMaxSec = 30.0;                        // preview: the first 30 s of a file
constexpr int kNoParam   = -1;
enum KitState { ksNone = 0, ksLoaded, ksSaved, ksEmpty, ksBadFile, ksMissing, ksNoFolder, ksWriteErr };
constexpr float kSusInf  = 10000.0f;                        // Sus Time at the top of its range = until the note-off / the end
constexpr int kSyncCount = 11 + 1 + 5 + 3 + 1 + 1 + kNumFx + 8; /* 0.50: + Color */ // settings mirrored by the EDIT page: 11 pages + Out + 5 extras + 3 curves + Gain + Sus Time + effects (0.30) + Duck, LFO Polarity x3, Offset x3 (0.46)
constexpr int kMaxBlock  = 1024;                            // largest block routed to buses (hosts use 32..512)
inline int pidx(Page p, int inst) { return kPageBase + (int)p * kInst + inst; }
inline int eidx(Page p) { return kEditBase + 1 + (int)p; }  // editor proxy of a setting


inline int realIdx(int j, int inst)
{
    if (j < kNumPages) return pidx((Page)j, inst);
    if (j == kNumPages) return kOutBase + inst;
    if (j < kNumPages + 6) return kAlign + 13 + (j - kNumPages - 1) * 16 + inst;            // extras
    if (j < kNumPages + 9) return kCurveBase + (j - kNumPages - 6) * 16 + inst;              // curves
    if (j == kNumPages + 9) return kGainBase + inst;                                           // gain
    if (j == kNumPages + 10) return kSusTime0 + inst;                                          // sustain time
    if (j < kNumPages + 11 + kNumFx) return fxIdx(j - kNumPages - 11, inst);                   // effects (0.30)
    const int x = j - (kNumPages + 11 + kNumFx);                                               // 0.46
    if (x == 0) return kDuck0 + inst;
    if (x <= 3) return kLfoPol0 + (x - 1) * 16 + inst;
    if (x <= 6) return kLfoOfs0 + (x - 4) * 16 + inst;
    return kPadColor0 + inst;                                                                  // 0.50
}
inline int proxyIdx(int j)
{
    if (j < kNumPages) return eidx((Page)j);
    if (j == kNumPages) return kEOut;
    if (j < kNumPages + 6) return kAlign + 13 + 5 * 16 + (j - kNumPages - 1);
    if (j < kNumPages + 9) return kECurve + (j - kNumPages - 6);                             // curve mirrors
    if (j == kNumPages + 9) return kEGain;
    if (j == kNumPages + 10) return kESusTime;
    if (j < kNumPages + 11 + kNumFx) return kEFx + (j - kNumPages - 11);
    const int x = j - (kNumPages + 11 + kNumFx);                                               // 0.46
    if (x == 0) return kEDuck;
    if (x <= 3) return kELfoPol0 + (x - 1);
    if (x <= 6) return kELfoOfs0 + (x - 4);
    return kEColor;                                                                            // 0.50
}
constexpr int kSyncFx0 = kNumPages + 11;   // sync index of the first effect setting

const char* const kPageShort[kNumPages] = { "Sample", "Level", "Pitch", "Start", "End", "Attack", "Decay",
                                            "Sustain", "Release", "Reverse", "Mode" };
const char* const kPageId[kNumPages]    = { "smp", "lvl", "pit", "sta", "end", "atk", "dec", "sus", "rel", "rev", "mode" };

// ---- a loaded sample (immutable once published) -----------------------------------------------
struct Sample
{
    std::vector<float> l, r;          // r empty for mono
    std::vector<float> pk;            // 0.23: max |x| of each block of kPkBlock frames (both channels), for the pictures
    float peak = 1e-6f;               // max |x| of the whole file
    int frames = 0;
    std::atomic<int> refs{0};         // voices currently reading from it
};

constexpr int kPkBlock = 256;
inline void buildPeaks(Sample& s)   // worker thread, when a file is loaded
{
    s.pk.assign((size_t)((s.frames + kPkBlock - 1) / kPkBlock), 0.0f);
    float all = 1e-6f;
    for (int i = 0; i < s.frames; ++i)
    {
        float v = std::fabs(s.l[(size_t)i]);
        if (!s.r.empty()) v = std::max(v, std::fabs(s.r[(size_t)i]));
        float& b = s.pk[(size_t)(i / kPkBlock)]; b = std::max(b, v); all = std::max(all, v);
    }
    s.peak = all;
}

struct BrwEntry { std::string name, path; bool dir; int kind = 0; };   // one line of the browser (0.20); kind: 1 = "..", 2 = drive, 3 = favourite, 4 = recent

struct Voice
{
    bool    active = false;
    Sample* smp = nullptr;
    double  pos = 0, inc = 1, regStart = 0, regEnd = 0;
    bool    reverse = false, gate = false;
    int     bus = 0;                  // 0 = main output, 1..8 = shared-memory bus
    int     stealLeft = 0;            // > 0: voice was stolen and is fading out
    float   gain = 0;
    uint32_t age = 0;
    tk::Env env;
    bool    ts = false, tsLoop = false;   // 0.33: time-stretched voice (WSOLA grains), looping inside its region
    tk::Stretch st;
};

} // namespace

class MPCtakt : public mpc::Plugin
{
public:
    MPCtakt() : mpc::Plugin(makeInfo())
    {
        addParam(mpc::intParam ("proto",   "Proto",     0, 9, 2));            // param 0: harmless (MPC nudges it)
        addParam(mpc::intParam ("baseNote","Base Note", 0, 111, 0));
        addParam(mpc::boolParam("learn",   "Learn Base", false));
        addParam(mpc::floatParam("master", "Master",    0.0f, 1.0f, 0.8f, "", 2));
        addParam(mpc::boolParam("refresh", "Refresh",   false));
        addParam(mpc::intParam ("samples", "Samples",   0, 999, 0));
        for (int i = (int)gSamples + 1; i < kNumGlobal; ++i)
        {
            char id[16], nm[16]; std::snprintf(id, sizeof id, "spare%02d", i); std::snprintf(nm, sizeof nm, "Spare %02d", i);
            addParam(mpc::intParam(id, nm, 0, 1, 0));
        }
        for (int i = 0; i < kInst; ++i)
        {
            char id[24], nm[24]; std::snprintf(id, sizeof id, "act%02d", i + 1); std::snprintf(nm, sizeof nm, "Act %02d", i + 1);
            mpc::Param p = mpc::floatParam(id, nm, 0.0f, 1.0f, 0.0f, "", 2);
            p.automatable = false;
            addParam(p);
        }
        for (int pg = 0; pg < kNumPages; ++pg)
            for (int i = 0; i < kInst; ++i)
            {
                char id[24], nm[24];
                std::snprintf(id, sizeof id, "%s%02d", kPageId[pg], i + 1);
                std::snprintf(nm, sizeof nm, "%s %02d", kPageShort[pg], i + 1);
                addParam(makePageParam((Page)pg, id, nm, i));
            }

        {
            addParam(mpc::intParam("curInst", "Cur Pad", 1, kInst, 1));   // 0.27: was "Cur Inst" (same id, states keep it)
            for (int pg = 0; pg < kNumPages; ++pg)
            {
                char id[24]; std::snprintf(id, sizeof id, "e_%s", kPageId[pg]);
                addParam(makePageParam((Page)pg, id, pg == pSustain ? "Sus Level" : kPageShort[pg], 0));   // 0.17: the sustain level (Sus Time is its own setting)
            }
            addParam(mpc::choiceParam("sync", "Sync", {"Off", "Automate", "Display", "Both", "Timer"}, 1));
            addParam(mpc::choiceParam("follow", "Follow", {"Always", "Stopped", "Locked", "Pads"}, 3));
            addParam(mpc::intParam("hold", "Hold (s)", 0, 10, 4));
            std::vector<std::string> outNames = {"Main"};
            for (int b = 1; b <= tktbus::kPadBuses; ++b) outNames.push_back("Bus " + std::to_string(b));
            for (int i = 0; i < kInst; ++i)
            {
                char id[24], nm[24]; std::snprintf(id, sizeof id, "out%02d", i + 1); std::snprintf(nm, sizeof nm, "Out %02d", i + 1);
                addParam(mpc::choiceParam(id, nm, outNames, 0));
            }
            addParam(mpc::choiceParam("e_out", "Out", outNames, 0));
            addParam(mpc::choiceParam("align", "Align", {"Auto", "Off"}, 0));
            { mpc::Param q = mpc::intParam("liveCnt", "Live Notes", 0, 9999, 0); q.automatable = false; addParam(q); }
            { mpc::Param q = mpc::intParam("seqCnt",  "Seq Notes",  0, 9999, 0); q.automatable = false; addParam(q); }
            { mpc::Param q = mpc::intParam("playZero",  "Ofs0 Play", 0, 9999, 0); q.automatable = false; addParam(q); }
            { mpc::Param q = mpc::intParam("playOther", "OfsX Play", 0, 9999, 0); q.automatable = false; addParam(q); }
            { mpc::Param q = mpc::intParam("pressCnt",  "Pressure",  0, 9999, 0); q.automatable = false; addParam(q); }
            addParam(mpc::choiceParam("selNotes", "Bank Keys", {"Off", "On"}, 1));   // 0.47: pad banks C, E, G (was Sel Notes: bank C only)
            { mpc::Param q = mpc::intParam("onTick", "On Tick", 0, 9999, 0); q.automatable = false; addParam(q); }
            { mpc::Param q = mpc::choiceParam("lastWhy", "Last Sel", {"-", "Stopped", "Ofs 0", "Pressure", "Sel Note", "Flag", "Always", "Cur Pad", "Release"}, 0); q.automatable = false; addParam(q); }
            addParam(mpc::choiceParam("padRule", "Pad Rule", {"Fast", "Safe"}, 1));
            { mpc::Param q = mpc::intParam("tickDist", "Tick Dist", 0, 9999, 9999); q.automatable = false; addParam(q); }
            { mpc::Param q = mpc::intParam("offZero",  "Off0 Play", 0, 9999, 0); q.automatable = false; addParam(q); }
            { mpc::Param q = mpc::intParam("offOther", "OffX Play", 0, 9999, 0); q.automatable = false; addParam(q); }
            const char* xid[kNumExtras] = {"mute", "solo", "pan", "choke", "mono"};
            const char* xnm[kNumExtras] = {"Mute", "Solo", "Pan", "Choke", "Mono"};
            std::vector<std::string> chokes = {"Off"};
            for (int g = 1; g <= 8; ++g) chokes.push_back("Grp " + std::to_string(g));
            auto makeExtra = [&](int x, const char* id, const char* nm) -> mpc::Param {
                switch (x)
                {
                    case xMute:  return mpc::choiceParam(id, nm, {"Off", "Muted"}, 0);
                    case xSolo:  return mpc::choiceParam(id, nm, {"Off", "Solo"}, 0);
                    case xPan:   return mpc::floatParam(id, nm, -1.0f, 1.0f, 0.0f, "", 2);
                    case xChoke: return mpc::choiceParam(id, nm, chokes, 0);
                    default:     return mpc::choiceParam(id, nm, {"Stereo", "Mono"}, 0);
                }
            };
            for (int x = 0; x < kNumExtras; ++x)
                for (int i = 0; i < kInst; ++i)
                {
                    char id[24], nm[24]; std::snprintf(id, sizeof id, "%s%02d", xid[x], i + 1); std::snprintf(nm, sizeof nm, "%s %02d", xnm[x], i + 1);
                    addParam(makeExtra(x, id, nm));
                }
            for (int x = 0; x < kNumExtras; ++x)
            {
                char id[24]; std::snprintf(id, sizeof id, "e_%s", xid[x]);
                addParam(makeExtra(x, id, xnm[x]));
            }
            auto disp = [&](mpc::Param q) { q.automatable = false; addParam(q); };
            disp(mpc::floatParam("wavex", "Wave X", 0.0f, 1.0f, 0.0f, "", 3));
            disp(mpc::floatParam("wavey", "Wave Y", 0.0f, 1.0f, 0.0f, "", 3));
            for (int c = 0; c < kWCols; ++c) { char id[16], nm[16]; std::snprintf(id, sizeof id, "wc%03d", c); std::snprintf(nm, sizeof nm, "WC%03d", c); disp(mpc::intParam(id, nm, 0, 2 * kWLevels - 1, 0)); }
            for (int c = 0; c < kWCols; ++c) { char id[16], nm[16]; std::snprintf(id, sizeof id, "ec%03d", c); std::snprintf(nm, sizeof nm, "EC%03d", c); disp(mpc::intParam(id, nm, 0, kEFrames - 1, 0)); }
            const char* cid[kNumCurves] = {"acrv", "dcrv", "rcrv"};
            const char* cnm[kNumCurves] = {"A Curve", "D Curve", "R Curve"};
            const float cdef[kNumCurves] = {0.0f, 0.5f, 0.5f};   // linear attack; decay / release fall fast then slow
            for (int c = 0; c < kNumCurves; ++c)
                for (int i = 0; i < kInst; ++i)
                {
                    char id[24], nm[24]; std::snprintf(id, sizeof id, "%s%02d", cid[c], i + 1); std::snprintf(nm, sizeof nm, "%s %02d", cnm[c], i + 1);
                    addParam(mpc::floatParam(id, nm, -1.0f, 1.0f, cdef[c], "", 2));
                }
            for (int c = 0; c < kNumCurves; ++c)
            {
                char id[24]; std::snprintf(id, sizeof id, "e_%s", cid[c]);
                addParam(mpc::floatParam(id, cnm[c], -1.0f, 1.0f, cdef[c], "", 2));
            }
            addParam(mpc::choiceParam("zoom", "Zoom", {"1x", "2x", "4x", "8x", "16x", "32x"}, 0));
            addParam(mpc::choiceParam("zoomOn", "Zoom On", {"Start", "End"}, 0));
            disp(mpc::floatParam("hs", "H Start", 0.0f, 1.0f, 0.0f, "", 4));
            disp(mpc::floatParam("he", "H End", 0.0f, 1.0f, 1.0f, "", 4));
            disp(mpc::floatParam("ha", "H Attack", 0.0f, 1.0f, 0.0f, "", 4));
            disp(mpc::floatParam("hd", "H Decay", 0.0f, 1.0f, 0.0f, "", 4));
            for (int i = 0; i < kInst; ++i)
            {
                char id[24], nm[24]; std::snprintf(id, sizeof id, "gain%02d", i + 1); std::snprintf(nm, sizeof nm, "Gain %02d", i + 1);
                addParam(mpc::floatParam(id, nm, -24.0f, 24.0f, 0.0f, "dB", 1));
            }
            addParam(mpc::floatParam("e_gain", "Gain", -24.0f, 24.0f, 0.0f, "dB", 1));
            { mpc::Param q = mpc::logParam("wzoom", "W Zoom", 0.25f, 64.0f, 1.0f, "x", 2); q.automatable = false; addParam(q); }
            { mpc::Param q = mpc::floatParam("wpos", "W Pos", 0.0f, 4.0f, 0.5f, "", 4); q.automatable = false; addParam(q); }
            { mpc::Param q = mpc::logParam("wyzoom", "W Y Zoom", 1.0f, 16.0f, 1.0f, "x", 1); q.automatable = false; addParam(q); }
            { mpc::Param q = mpc::logParam("ezoom", "E Zoom", 1.0f, 64.0f, 1.0f, "x", 1); q.automatable = false; addParam(q); }
            { mpc::Param q = mpc::floatParam("epos", "E Pos", 0.0f, 1.0f, 0.5f, "", 4); q.automatable = false; addParam(q); }
            { mpc::Param q = mpc::logParam("eyzoom", "E Y Zoom", 1.0f, 16.0f, 1.0f, "x", 1); q.automatable = false; addParam(q); }
            disp(mpc::floatParam("hr", "H Release", 0.0f, 1.0f, 0.0f, "", 4));
            for (int t = 0; t < 13; ++t)   // surfaces 0..12 (13, 14 come later, after the VOL ENV columns)
            {
                char id[16], nm[16];
                std::snprintf(id, sizeof id, "t%02dx", t); std::snprintf(nm, sizeof nm, "T%02d X", t); disp(mpc::floatParam(id, nm, 0.0f, 1.0f, 0.0f, "", 4));
                std::snprintf(id, sizeof id, "t%02dy", t); std::snprintf(nm, sizeof nm, "T%02d Y", t); disp(mpc::floatParam(id, nm, 0.0f, 1.0f, 0.0f, "", 4));
            }
            for (int c = 0; c < kWCols; ++c) { char id[16], nm[16]; std::snprintf(id, sizeof id, "gw%03d", c); std::snprintf(nm, sizeof nm, "GW%03d", c); disp(mpc::intParam(id, nm, 0, 2 * kWLevels - 1, 0)); }
            for (int c = 0; c < kWCols; ++c) { char id[16], nm[16]; std::snprintf(id, sizeof id, "ge%03d", c); std::snprintf(nm, sizeof nm, "GE%03d", c); disp(mpc::intParam(id, nm, 0, kEFrames - 1, 0)); }
            for (int t = 13; t < 15; ++t)
            {
                char id[16], nm[16];
                std::snprintf(id, sizeof id, "t%02dx", t); std::snprintf(nm, sizeof nm, "T%02d X", t); disp(mpc::floatParam(id, nm, 0.0f, 1.0f, 0.0f, "", 4));
                std::snprintf(id, sizeof id, "t%02dy", t); std::snprintf(nm, sizeof nm, "T%02d Y", t); disp(mpc::floatParam(id, nm, 0.0f, 1.0f, 0.0f, "", 4));
            }
            disp(mpc::floatParam("hes", "H EStart", 0.0f, 1.0f, 0.0f, "", 4));
            disp(mpc::floatParam("hee", "H EEnd", 0.0f, 1.0f, 1.0f, "", 4));
            const char* dbn[6] = {"dB W Top", "dB W Half", "dB W Qtr", "dB E Top", "dB E Half", "dB E Qtr"};
            for (int k = 0; k < 6; ++k) { char id[16]; std::snprintf(id, sizeof id, "db%d", k); disp(mpc::floatParam(id, dbn[k], -150.0f, 50.0f, 0.0f, "dB", 1)); }
            disp(mpc::intParam("probew", "Probe W", 0, 1, 0));
            disp(mpc::intParam("probee", "Probe E", 0, 1, 0));
            for (int i = 0; i < kInst; ++i)
            {
                char id[24], nm[24]; std::snprintf(id, sizeof id, "sust%02d", i + 1); std::snprintf(nm, sizeof nm, "Sus Time %02d", i + 1);
                addParam(mpc::floatParam(id, nm, 0.0f, kSusInf, kSusInf, "ms", 0, 1.0f / 3.0f));
            }
            addParam(mpc::floatParam("e_sust", "Sus Time", 0.0f, kSusInf, kSusInf, "ms", 0, 1.0f / 3.0f));
            disp(mpc::floatParam("hsus", "H Sus", 0.0f, 1.0f, 0.0f, "", 4));
            disp(mpc::floatParam("wsus", "H WSus", 0.0f, 1.0f, 0.0f, "", 4));
            addParam(mpc::floatParam("spos", "Start Pos", 0.0f, 1.0f, 0.0f, "", 4));
            addParam(mpc::floatParam("epos2", "End Pos", 0.0f, 1.0f, 1.0f, "", 4));
            addParam(mpc::intParam("kitBank", "Kit Bank", 0, 127, 0));
            addParam(mpc::intParam("kitProg", "Kit Prog", 1, 128, 1));
            addParam(mpc::boolParam("kitLoad", "Load Kit", false));
            addParam(mpc::boolParam("kitSave", "Save Kit", false));
            addParam(mpc::choiceParam("pcRx", "PC Rx", {"Off", "Load Kit"}, 1));
            addParam(mpc::choiceParam("bankCC", "Bank CC", {"CC0", "CC32", "CC0+32"}, 0));
            disp(mpc::choiceParam("kitState", "Kit State", {"-", "Loaded", "Saved", "Empty", "Bad file", "Missing smp", "No folder", "Write err"}, 0));
            disp(mpc::intParam("pcIn", "PC In", 0, 9999, 0));
            disp(mpc::intParam("ccIn", "CC In", 0, 9999, 0));
            disp(mpc::intParam("lastCc", "Last CC", 0, 127, 0));
            disp(mpc::intParam("probes", "Probes", 0, 9999, 0));
            addParam(mpc::choiceParam("redraw", "Redraw", {"Hair", "Flip 1 col", "Flip x1", "Flip x2"}, 1));   // 0.19.6: Flip 1 col measured best
            addParam(mpc::choiceParam("autoLoad", "Auto Load", {"Off", "On"}, 1));
            disp(mpc::intParam("kitName", "Kit Name", 0, 128 * 129, 1));
            addParam(mpc::choiceParam("ccRx", "CC Rx", {"Off", "On"}, 1));
            addParam(mpc::choiceParam("ccTarget", "CC Target", {"Channel", "Cur Pad"}, 0));
            addParam(mpc::boolParam("midiLearn", "MIDI Learn", false));
            addParam(mpc::boolParam("learnClr", "Clear Learn", false));
            disp(mpc::intParam("learnInfo", "Learn Info", 0, 100000, 0));
            disp(mpc::floatParam("watt", "H WAtt", 0.0f, 1.0f, 0.0f, "", 4));
            disp(mpc::floatParam("wdec", "H WDec", 0.0f, 1.0f, 0.0f, "", 4));
            disp(mpc::floatParam("wrel", "H WRel", 0.0f, 1.0f, 0.0f, "", 4));
            for (int k = 0; k < kBrwRows; ++k)
            {
                char id[16], nm[16]; std::snprintf(id, sizeof id, "brow%d", k + 1); std::snprintf(nm, sizeof nm, "Row %d", k + 1);
                disp(mpc::intParam(id, nm, 0, 100000, 0));
            }
            disp(mpc::floatParam("brsel", "Brw Sel", 0.0f, 1.0f, 1.0f, "", 4));
            disp(mpc::intParam("brpath", "Brw Path", 0, 100000, 0));
            disp(mpc::intParam("brinfo", "Brw Info", 0, 100000, 0));
            addParam(mpc::intParam("brknob", "Browse", 0, 127, 64));
            addParam(mpc::boolParam("brup", "Up", false));
            addParam(mpc::boolParam("bropen", "Open", false));
            addParam(mpc::boolParam("brload", "Load", false));
            addParam(mpc::floatParam("prevlvl", "Prev Level", 0.0f, 1.0f, 0.7f, "", 2));
            addParam(mpc::choiceParam("autoprev", "Auto Prev", {"Off", "On"}, 1));
            disp(mpc::floatParam("tlx", "TL X", 0.0f, 1.0f, 0.0f, "", 4));
            disp(mpc::floatParam("tly", "TL Y", 0.0f, 1.0f, 0.0f, "", 4));
            for (int k = 0; k < kPlaces; ++k)
            {
                char id[16], nm[16]; std::snprintf(id, sizeof id, "bplace%d", k + 1); std::snprintf(nm, sizeof nm, "Place %d", k + 1);
                disp(mpc::intParam(id, nm, 0, 100000, 0));
            }
            disp(mpc::floatParam("tpx", "TP X", 0.0f, 1.0f, 0.0f, "", 4));
            disp(mpc::floatParam("tpy", "TP Y", 0.0f, 1.0f, 0.0f, "", 4));
            addParam(mpc::choiceParam("padload", "Pad Load", {"Off", "On"}, 0));
            addParam(mpc::boolParam("brfav", "Fav", false));
            addParam(mpc::boolParam("brenter", "Brw Enter", false));
            disp(mpc::floatParam("tux", "TU X", 0.0f, 1.0f, 0.0f, "", 4));
            disp(mpc::floatParam("tuy", "TU Y", 0.0f, 1.0f, 0.0f, "", 4));
            disp(mpc::intParam("instname", "Inst Name", 0, 100000, 0));
            for (int k = 0; k < kInst; ++k)
            {
                char id[16], nm[16]; std::snprintf(id, sizeof id, "padname%02d", k + 1); std::snprintf(nm, sizeof nm, "Pad Name %02d", k + 1);
                disp(mpc::intParam(id, nm, 0, 100000, 0));
            }
            disp(mpc::floatParam("gridx", "Grid X", 0.0f, 1.0f, 0.0f, "", 4));
            disp(mpc::floatParam("gridy", "Grid Y", 0.0f, 1.0f, 0.0f, "", 4));
            disp(mpc::floatParam("tgx", "TG X", 0.0f, 1.0f, 0.0f, "", 4));
            disp(mpc::floatParam("tgy", "TG Y", 0.0f, 1.0f, 0.0f, "", 4));
            addParam(mpc::boolParam("brclear", "Clear", false));
            disp(mpc::floatParam("wplay", "H WPlay", 0.0f, 1.0f, 0.0f, "", 4));
            disp(mpc::floatParam("eplay", "H EPlay", 0.0f, 1.0f, 0.0f, "", 4));
            addParam(mpc::choiceParam("ccMap", "CC Map", {"MPCtakt", "Digitakt"}, 0));
            for (int fs = 0; fs < kNumFx; ++fs)
                for (int i = 0; i < kInst; ++i) addParam(fxParam(fs, i));
            for (int fs = 0; fs < kNumFx; ++fs) addParam(fxParam(fs, -1));
            disp(mpc::intParam("icfty", "Ic FType", 0, tk::kNumFilterTypes - 1, 0));
            for (int b = 0; b < 4; ++b) { char id[16], nm[16]; std::snprintf(id, sizeof id, "iceq%d", b + 1); std::snprintf(nm, sizeof nm, "Ic EQ%d", b + 1); disp(mpc::intParam(id, nm, 0, tk::kNumEqTypes - 1, 0)); }
            for (int l = 0; l < kNumLfo; ++l) { char id[16], nm[16]; std::snprintf(id, sizeof id, "icwav%d", l + 1); std::snprintf(nm, sizeof nm, "Ic Wave%d", l + 1); disp(mpc::intParam(id, nm, 0, tk::kNumLfoWaves - 1, 0)); }
            disp(mpc::floatParam("cutmark", "H Cut", 0.0f, 1.0f, 0.0f, "", 4));
            disp(mpc::intParam("cutlive", "Cut Live", 0, 100000, 0));
            for (int l = 0; l < kNumLfo; ++l) { char id[16], nm[16]; std::snprintf(id, sizeof id, "lfox%d", l + 1); std::snprintf(nm, sizeof nm, "H L%dX", l + 1); disp(mpc::floatParam(id, nm, 0.0f, 1.0f, 0.0f, "", 4)); }
            for (int l = 0; l < kNumLfo; ++l) { char id[16], nm[16]; std::snprintf(id, sizeof id, "lfoy%d", l + 1); std::snprintf(nm, sizeof nm, "H L%dY", l + 1); disp(mpc::floatParam(id, nm, 0.0f, 1.0f, 0.5f, "", 4)); }
            for (int l = 0; l < kNumLfo; ++l) { char id[16], nm[16]; std::snprintf(id, sizeof id, "lfolive%d", l + 1); std::snprintf(nm, sizeof nm, "L%d Live", l + 1); disp(mpc::intParam(id, nm, 0, 100000, 0)); }
            disp(mpc::intParam("probef", "Probe F", 0, 1, 0));
            disp(mpc::intParam("probeq", "Probe Q", 0, 1, 0));
            for (int l = 0; l < kNumLfo; ++l) { char id[16], nm[16]; std::snprintf(id, sizeof id, "probel%d", l + 1); std::snprintf(nm, sizeof nm, "Probe L%d", l + 1); disp(mpc::intParam(id, nm, 0, 1, 0)); }
            for (int c = 0; c < kGCols; ++c) { char id[16], nm[16]; std::snprintf(id, sizeof id, "fc%02d", c); std::snprintf(nm, sizeof nm, "FC%02d", c); disp(mpc::intParam(id, nm, 0, kGFrames - 1, 0)); }
            for (int c = 0; c < kGCols; ++c) { char id[16], nm[16]; std::snprintf(id, sizeof id, "qc%02d", c); std::snprintf(nm, sizeof nm, "QC%02d", c); disp(mpc::intParam(id, nm, 0, kGFrames - 1, 0)); }
            for (int i = 0; i < kInst; ++i) { char id[16], nm[16]; std::snprintf(id, sizeof id, "meter%02d", i + 1); std::snprintf(nm, sizeof nm, "Meter %02d", i + 1); disp(mpc::intParam(id, nm, 0, kMeterFrames - 1, 0)); }
            disp(mpc::intParam("probeo", "Probe O", 0, 1, 0));
            disp(mpc::intParam("probem", "Probe M", 0, 1, 0));
            { mpc::Param q = mpc::intParam("namepos", "Name Pos", 1, kNameLen, 1); q.automatable = false; addParam(q); }
            { mpc::Param q = mpc::intParam("namechr", "Name Chr", 0, kNumNameChars - 1, 0); q.automatable = false; addParam(q); }
            { mpc::Param q = mpc::boolParam("renkit", "Rename Kit", false); q.automatable = false; addParam(q); }
            { mpc::Param q = mpc::boolParam("renbank", "Rename Bank", false); q.automatable = false; addParam(q); }
            disp(mpc::intParam("editname", "Edit Name", 0, 100000, 0));
            addParam(mpc::choiceParam("dlytime", "Dly Div", {"1/32", "1/16T", "1/16", "1/8T", "1/16D", "1/8", "1/4T", "1/8D", "1/4", "1/4D", "1/2", "1/2D", "1 bar"}, 7));   // 0.41: kept in step with Dly Time (kits, older projects)
            addParam(mpc::floatParam("dlyfb", "Dly Fdbk", 0.0f, 95.0f, 40.0f, "%", 0));
            addParam(mpc::choiceParam("dlyping", "Dly Ping", {"Off", "On"}, 1));
            addParam(mpc::floatParam("dlywidth", "Dly Width", 0.0f, 100.0f, 100.0f, "%", 0));
            { mpc::Param q = mpc::floatParam("dlyhp", "Dly HP", 20.0f, 2000.0f, 150.0f, "Hz", 0); q.logarithmic = true; addParam(q); }
            { mpc::Param q = mpc::floatParam("dlylp", "Dly LP", 500.0f, 20000.0f, 6000.0f, "Hz", 0); q.logarithmic = true; addParam(q); }
            addParam(mpc::floatParam("dlylevel", "Dly Level", 0.0f, 100.0f, 70.0f, "%", 0));
            addParam(mpc::floatParam("revsize", "Rev Size", 0.0f, 100.0f, 50.0f, "%", 0));
            addParam(mpc::floatParam("revpre", "Rev Pre", 0.0f, 200.0f, 20.0f, "ms", 0));
            { mpc::Param q = mpc::floatParam("revdamp", "Rev Damp", 500.0f, 20000.0f, 6000.0f, "Hz", 0); q.logarithmic = true; addParam(q); }
            { mpc::Param q = mpc::floatParam("revhp", "Rev HP", 20.0f, 2000.0f, 200.0f, "Hz", 0); q.logarithmic = true; addParam(q); }
            { mpc::Param q = mpc::floatParam("revlp", "Rev LP", 500.0f, 20000.0f, 9000.0f, "Hz", 0); q.logarithmic = true; addParam(q); }
            addParam(mpc::floatParam("revlevel", "Rev Level", 0.0f, 100.0f, 60.0f, "%", 0));
            addParam(mpc::floatParam("chodepth", "Cho Depth", 0.0f, 100.0f, 50.0f, "%", 0));
            { mpc::Param q = mpc::floatParam("chospeed", "Cho Speed", 0.05f, 8.0f, 0.6f, "Hz", 2); q.logarithmic = true; addParam(q); }
            addParam(mpc::floatParam("chowidth", "Cho Width", 0.0f, 100.0f, 100.0f, "%", 0));
            addParam(mpc::floatParam("cholevel", "Cho Level", 0.0f, 100.0f, 70.0f, "%", 0));
            { mpc::Param q = mpc::boolParam("tsguess", "Guess BPM", false); q.automatable = false; addParam(q); }
            disp(mpc::intParam("tsinfo", "TS Info", 0, 100000, 0));
            {
                std::vector<std::string> route = {"MPCtakt"}, out = {"Main"};
                for (int b = 1; b <= tktbus::kPadBuses; ++b) { route.push_back("Bus " + std::to_string(b)); out.push_back("Bus " + std::to_string(b)); }
                addParam(mpc::choiceParam("dlyroute", "Dly Route", route, 0));
                addParam(mpc::choiceParam("revroute", "Rev Route", route, 0));
                addParam(mpc::choiceParam("choroute", "Cho Route", route, 0));
                addParam(mpc::choiceParam("dlyout", "Dly Out", out, 0));
                addParam(mpc::choiceParam("revout", "Rev Out", out, 0));
                addParam(mpc::choiceParam("choout", "Cho Out", out, 0));
            }
            addParam(mpc::floatParam("dlytorev", "Dly>Rev", 0.0f, 100.0f, 0.0f, "%", 0));
            addParam(mpc::floatParam("chotorev", "Cho>Rev", 0.0f, 100.0f, 0.0f, "%", 0));
            disp(mpc::intParam("probed", "Probe D", 0, 1, 0));
            disp(mpc::intParam("prober", "Probe R", 0, 1, 0));
            disp(mpc::intParam("probec", "Probe C", 0, 1, 0));
            for (int c = 0; c < kGCols; ++c) { char id[16], nm[16]; std::snprintf(id, sizeof id, "xc%02d", c); std::snprintf(nm, sizeof nm, "XC%02d", c); disp(mpc::intParam(id, nm, 0, kGFrames - 1, 0)); }
            disp(mpc::intParam("tsregion", "TS Region", 0, 100000, 0));
            disp(mpc::intParam("xinfo", "FX Info", 0, 100000, 0));
            addParam(mpc::choiceParam("dlysync", "Dly Sync", {"Free", "Sync"}, 1));
            { mpc::Param q = mpc::floatParam("dlyms", "Dly Time", 10.0f, 2000.0f, 219.0f, "ms", 0); q.logarithmic = true; addParam(q); }   // 0.41: the one Dly Time knob: ms (Free) or a note value (Sync)
            disp(mpc::intParam("xruler", "X Ruler", 0, kNumRulers - 1, 0));
            addParam(mpc::choiceParam("kitfx", "Kit FX", {"Off", "On"}, 1));
            addParam(mpc::intParam("fxpad", "FX LFO Pad", 1, 16, 1));
            addParam(mpc::choiceParam("midiout", "MIDI Out", {"Off", "On"}, 0));
            disp(mpc::intParam("midioutst", "MIDI Out St", 0, 100000, 0));
            // 0.38: sidechain A / B
            for (int g = 0; g < 2; ++g)
            {
                const char G = (char)('A' + g), gl = (char)('a' + g);
                auto id = [&](const char* f) { return std::string("sc") + gl + f; };
                auto nm = [&](const char* f) { return std::string("SC") + G + " " + f; };
                std::vector<std::string> sync(std::begin(kScSyncNames), std::end(kScSyncNames));
                addParam(mpc::intParam(id("pad").c_str(), nm("Pad").c_str(), 0, 16, g == 0 ? 1 : 2));   // 0.54: 0 = Off
                addParam(mpc::choiceParam(id("curve").c_str(), nm("Curve").c_str(), {"Linear", "Exp", "Log", "S-Curve", "Sine", "Gate"}, tk::scExp));
                addParam(mpc::floatParam(id("tens").c_str(), nm("Tension").c_str(), -100.0f, 100.0f, 0.0f, "", 0));
                addParam(mpc::floatParam(id("att").c_str(), nm("Attack").c_str(), 0.0f, 200.0f, 2.0f, "ms", 0));
                addParam(mpc::floatParam(id("hold").c_str(), nm("Hold").c_str(), 0.0f, 1000.0f, 0.0f, "ms", 0));
                addParam(mpc::choiceParam(id("lmode").c_str(), nm("Len Mode").c_str(), {"ms", "Sync"}, 1));
                { mpc::Param q = mpc::floatParam(id("len").c_str(), nm("Length").c_str(), 10.0f, 4000.0f, 250.0f, "ms", 0); q.logarithmic = true; addParam(q); }
                addParam(mpc::choiceParam(id("lsync").c_str(), nm("Len Sync").c_str(), sync, 8));
                addParam(mpc::floatParam(id("depth").c_str(), nm("Depth").c_str(), 0.0f, 100.0f, 100.0f, "%", 0));
                addParam(mpc::floatParam(id("vel").c_str(), nm("Vel Sens").c_str(), 0.0f, 100.0f, 0.0f, "%", 0));
                addParam(mpc::choiceParam(id("trig").c_str(), nm("Trig Mode").c_str(), {"One Shot", "Held"}, 0));
                addParam(mpc::intParam(id("min").c_str(), nm("Min").c_str(), 0, 127, 0));
                addParam(mpc::intParam(id("max").c_str(), nm("Max").c_str(), 0, 127, 127));
                addParam(mpc::choiceParam(id("ccon").c_str(), nm("CC Out").c_str(), {"Off", "On"}, 0));
                addParam(mpc::intParam(id("ch").c_str(), nm("Out Ch").c_str(), 0, 16, 1));   // 0.54: 0 = Off (no CC)
                addParam(mpc::intParam(id("cc").c_str(), nm("Out CC").c_str(), -1, 119, g == 0 ? 20 : 21));   // 0.54: -1 = Off (no CC)
                addParam(mpc::choiceParam(id("dfx").c_str(), nm("Duck FX").c_str(), {"Off", "Dly", "Rev", "Cho", "Dly+Rev", "All"}, 0));
            }
            for (int k = 0; k < kInst; ++k)
            {
                char id[16], nm[16]; std::snprintf(id, sizeof id, "duck%02d", k + 1); std::snprintf(nm, sizeof nm, "Duck %02d", k + 1);
                addParam(mpc::choiceParam(id, nm, {"Off", "A", "B", "A+B"}, 0));
            }
            disp(mpc::intParam("probestr", "Probe S", 0, 1, 0));
            disp(mpc::intParam("probesa", "Probe SA", 0, 1, 0));
            disp(mpc::intParam("probesb", "Probe SB", 0, 1, 0));
            for (int i = 0; i < kNumRulerT; ++i) { char id[16], nm[16]; std::snprintf(id, sizeof id, "rult%d", i); std::snprintf(nm, sizeof nm, "Ruler T%d", i); disp(mpc::intParam(id, nm, 0, 100000, 0)); }
            for (int i = 0; i < kNumRings; ++i) { char id[16]; std::snprintf(id, sizeof id, "ring%02d", i); disp(mpc::intParam(id, (std::string("Ring ") + kRingNames[i]).c_str(), 0, kRingFrames - 1, 0)); }
            // 0.39
            { std::vector<std::string> st; for (int i = 0; i < tk::syn::kNumStyles; ++i) st.push_back(tk::syn::styleName(i)); addParam(mpc::choiceParam("genstyle", "Gen Style", st, 0)); }
            addParam(mpc::choiceParam("genkey", "Gen Key", {"Auto", "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"}, 0));
            addParam(mpc::boolParam("gennew", "New Kit", false));
            addParam(mpc::boolParam("gengo", "Generate", false));
            disp(mpc::intParam("geninfo", "Gen Info", 0, 100000, 0));
            for (int k = 0; k < kInst; ++k)
            {
                std::vector<std::string> ty; for (int i = 0; i < tk::syn::kNumTypes; ++i) ty.push_back(tk::syn::typeName(i));
                char id[16], nm[16]; std::snprintf(id, sizeof id, "gen%02d", k + 1); std::snprintf(nm, sizeof nm, "Gen %02d", k + 1);
                addParam(mpc::choiceParam(id, nm, ty, tk::syn::defaultType(0, k)));
            }
            disp(mpc::intParam("metercur", "Meter Cur", 0, kMeterFrames - 1, 0));
            disp(mpc::intParam("sclampa", "SC Lamp A", 0, 1, 0)); disp(mpc::intParam("sclampb", "SC Lamp B", 0, 1, 0));
            disp(mpc::floatParam("scheada", "H SC A", 0.0f, 1.0f, 0.0f, "", 3)); disp(mpc::floatParam("scheadb", "H SC B", 0.0f, 1.0f, 0.0f, "", 3));
            addParam(mpc::choiceParam("revtype", "Rev Type", {"Room", "Hall", "Plate", "Spring", "Shimmer"}, 1));
            for (int c = 90; c < kXCols; ++c) { char id[16], nm[16]; std::snprintf(id, sizeof id, "xc%02d", c); std::snprintf(nm, sizeof nm, "XC%02d", c); disp(mpc::intParam(id, nm, 0, kGFrames - 1, 0)); }
            disp(mpc::intParam("probeg", "Probe G", 0, 1, 0));    // 0.41
            disp(mpc::intParam("probemu", "Probe Mu", 0, 1, 0));
            for (int k = 0; k < kInst; ++k) { char id[16], nm[24]; std::snprintf(id, sizeof id, "genk%02d", k + 1); std::snprintf(nm, sizeof nm, "Gen Keep %02d", k + 1); addParam(mpc::choiceParam(id, nm, {"Change", "Keep"}, 0)); }
            {   // 0.44: SIMILAR
                auto shown = [&](mpc::Param q) { q.automatable = false; addParam(q); };
                for (int k = 0; k < kSimRows; ++k) { char id[16], nm[16]; std::snprintf(id, sizeof id, "simrow%d", k + 1); std::snprintf(nm, sizeof nm, "Sim Row %d", k + 1); shown(mpc::intParam(id, nm, 0, 100000, 0)); }
                shown(mpc::floatParam("simsel", "Sim Sel", 0.0f, 1.0f, 1.0f, "", 4));
                shown(mpc::intParam("simquery", "Sim Query", 0, 100000, 0));
                shown(mpc::intParam("siminfo", "Sim Info", 0, 100000, 0));
                addParam(mpc::intParam("simknob", "Sim Browse", 0, 127, 64));
                shown(mpc::boolParam("simenter", "Sim Enter", false));
                shown(mpc::floatParam("slx", "SL X", 0.0f, 1.0f, 0.0f, "", 4));
                shown(mpc::floatParam("sly", "SL Y", 0.0f, 1.0f, 0.0f, "", 4));
                for (const char* n : {"Sim Prev", "Sim Next", "Sim Load", "Sim Vary", "Sim Undo", "Sim Ref"})
                { std::string id = "s" + tk::lower(std::string(n + 4)); addParam(mpc::boolParam(id.c_str(), n, false)); }
                addParam(mpc::floatParam("simwt", "Timbre", 0.0f, 100.0f, 100.0f, "%", 0));
                addParam(mpc::floatParam("simwn", "Tone", 0.0f, 100.0f, 70.0f, "%", 0));
                addParam(mpc::floatParam("simws", "Shape", 0.0f, 100.0f, 70.0f, "%", 0));
                addParam(mpc::floatParam("simwp", "Pitch Wt", 0.0f, 100.0f, 40.0f, "%", 0));
                addParam(mpc::choiceParam("simtype", "Same Type", {"Off", "On"}, 1));
                addParam(mpc::choiceParam("simfold", "Per Folder", {"All", "1", "2", "3", "5"}, 3));
                addParam(mpc::choiceParam("simamt", "Vary Amt", {"Close", "Medium", "Far"}, 1));
                addParam(mpc::choiceParam("simscan", "Analyse", {"When Stopped", "Always"}, 0));
                for (int k = 0; k < kSrcRows; ++k) { char id[16], nm[16]; std::snprintf(id, sizeof id, "srcrow%d", k + 1); std::snprintf(nm, sizeof nm, "Src Row %d", k + 1); shown(mpc::intParam(id, nm, 0, 100000, 0)); }
                shown(mpc::floatParam("srcsel", "Src Sel", 0.0f, 1.0f, 1.0f, "", 4));
                shown(mpc::floatParam("srx", "SR X", 0.0f, 1.0f, 0.0f, "", 4));
                shown(mpc::floatParam("sry", "SR Y", 0.0f, 1.0f, 0.0f, "", 4));
                for (const char* n : {"Src Add", "Src Remove", "Src On", "Src Scan"})
                { std::string id = "s" + tk::lower(std::string(n + 4)) + "x"; addParam(mpc::boolParam(id.c_str(), n, false)); }
                shown(mpc::intParam("srcinfo", "Src Info", 0, 100000, 0));
                shown(mpc::floatParam("simprog", "Sim Prog", 0.0f, 1.0f, 0.0f, "", 3));
                addParam(mpc::floatParam("simwl", "Length", 0.0f, 100.0f, 50.0f, "%", 0));
                // 0.45 KITS > SAME KIT, 0.46 on the GEN page: SIMILAR (push) and what changes (ids kept)
                addParam(mpc::boolParam("samekit", "Gen Similar", false));
                addParam(mpc::choiceParam("samevia", "Same Via", {"Generate", "Similar"}, 1));   // 0.46: unused
                addParam(mpc::choiceParam("samescope", "Gen Scope", {"Sample Only", "Sample + Settings"}, 0));
                shown(mpc::intParam("sameinfo", "Same Info", 0, 100000, 0));
                // 0.46: LFO Polarity / Offset (per LFO and pad), then the EDIT mirrors, then Duck's
                for (int l = 0; l < 3; ++l) for (int k = 0; k < kInst; ++k)
                { char id[16], nm[20]; std::snprintf(id, sizeof id, "l%dpol%02d", l + 1, k + 1); std::snprintf(nm, sizeof nm, "L%d Polarity %02d", l + 1, k + 1); addParam(mpc::choiceParam(id, nm, {"Bipolar", "Up", "Down"}, 0)); }
                for (int l = 0; l < 3; ++l) for (int k = 0; k < kInst; ++k)
                { char id[16], nm[20]; std::snprintf(id, sizeof id, "l%dofs%02d", l + 1, k + 1); std::snprintf(nm, sizeof nm, "L%d Offset %02d", l + 1, k + 1); addParam(mpc::floatParam(id, nm, -100.0f, 100.0f, 0.0f, "%", 0)); }
                for (int l = 0; l < 3; ++l) { char id[16], nm[20]; std::snprintf(id, sizeof id, "e_l%dpol", l + 1); std::snprintf(nm, sizeof nm, "L%d Polarity", l + 1); addParam(mpc::choiceParam(id, nm, {"Bipolar", "Up", "Down"}, 0)); }
                for (int l = 0; l < 3; ++l) { char id[16], nm[20]; std::snprintf(id, sizeof id, "e_l%dofs", l + 1); std::snprintf(nm, sizeof nm, "L%d Offset", l + 1); addParam(mpc::floatParam(id, nm, -100.0f, 100.0f, 0.0f, "%", 0)); }
                addParam(mpc::choiceParam("e_duck", "Duck", {"Off", "A", "B", "A+B"}, 0));
                shown(mpc::intParam("probek", "Probe K", 0, 100000, 0));    // 0.47
                shown(mpc::intParam("probesi", "Probe Si", 0, 100000, 0));
                for (int k = 0; k < kInst; ++k) { char id[16], nm[20]; std::snprintf(id, sizeof id, "mixname%02d", k + 1); std::snprintf(nm, sizeof nm, "Mix Name %02d", k + 1); shown(mpc::intParam(id, nm, 0, 100000, 0)); }   // 0.49
                addParam(mpc::boolParam("kitsaveas", "Save Kit As", false));
                shown(mpc::floatParam("kbx", "KB X", 0.0f, 1.0f, 0.0f, "", 4));
                shown(mpc::floatParam("kby", "KB Y", 0.0f, 1.0f, 0.0f, "", 4));
                {   // 0.50: pad colours
                    static const std::vector<std::string> cols = {"Auto", "Red", "Orange", "Yellow", "Lime", "Green", "Teal", "Cyan", "Blue", "Purple", "Magenta", "Pink", "White"};
                    for (int k = 0; k < kInst; ++k) { char id[16], nm[20]; std::snprintf(id, sizeof id, "color%02d", k + 1); std::snprintf(nm, sizeof nm, "Color %02d", k + 1); addParam(mpc::choiceParam(id, nm, cols, 0)); }
                    for (int k = 0; k < kInst; ++k) { char id[16], nm[20]; std::snprintf(id, sizeof id, "hue%02d", k + 1); std::snprintf(nm, sizeof nm, "Pad Hue %02d", k + 1); shown(mpc::intParam(id, nm, 0, kNumHues, 0)); }
                    shown(mpc::intParam("curhue", "Cur Hue", 0, kNumHues, 0));
                    addParam(mpc::choiceParam("e_color", "Color", cols, 0));
                }
                addParam(mpc::choiceParam("oxicolors", "OXI Colors", {"Off", "On"}, 0));   // 0.51
                // 0.54: the LFO page's and the SIDECHAIN page's views (same ranges as what they show), selectors, pictures
                addParam(mpc::choiceParam("lfosel", "LFO Sel", {"LFO 1", "LFO 2", "LFO 3"}, 0));
                for (int i = 0; i < kNumLv; ++i)
                {
                    static const char* vn[kNumLv] = {"Speed", "Mult", "Fade", "Dest", "Wave", "Phase", "Mode", "Depth", "Sync", "Polarity", "Offset"};
                    mpc::Param q = param(lvTarget(i, 0));
                    if (i == 3) q = mpc::floatParam("x", "x", 0.0f, 1.0f, 0.0f, "", 3);   // 0.57: Dest: the FX destinations only on the FX LFO Pad
                    q.id = std::string("lv_") + vn[i]; q.name = std::string("LFO ") + vn[i]; addParam(q);
                }
                shown(mpc::intParam("probelv", "Probe LV", 0, 1, 0));
                { mpc::Param q = param(kIcWave0); q.id = "icwavv"; q.name = "Ic WaveV"; shown(q); }
                { mpc::Param q = param(kLfoX0); q.id = "lfoxv"; q.name = "H LVX"; shown(q); }
                { mpc::Param q = param(kLfoY0); q.id = "lfoyv"; q.name = "H LVY"; shown(q); }
                { mpc::Param q = param(kLfoLive0); q.id = "lfolivev"; q.name = "LV Live"; shown(q); }
                shown(mpc::intParam("ringlvs", "Ring LFO Speed", 0, kRingFrames - 1, 0));
                shown(mpc::intParam("ringlvd", "Ring LFO Depth", 0, kRingFrames - 1, 0));
                addParam(mpc::choiceParam("scsel", "SC Sel", {"A", "B"}, 0));
                for (int f = 0; f < kNumScFields; ++f)
                {
                    mpc::Param q = param(scIdx(0, f));
                    const std::string id = "scv" + q.id.substr(3), nm = "SC " + q.name.substr(4);
                    if (f == scLenSync) q = mpc::floatParam("x", "x", 0.0f, 1.0f, 0.0f, "", 3);   // 0.57: Length in ms or as a note value (Len Mode)
                    q.id = id; q.name = nm; addParam(q);
                }
                shown(mpc::intParam("probesv", "Probe SV", 0, 1, 0));
                { mpc::Param q = param(kScLamp0); q.id = "sclampv"; q.name = "SC Lamp V"; shown(q); }
                { mpc::Param q = param(kScHead0); q.id = "scheadv"; q.name = "H SC V"; shown(q); }
                addParam(mpc::boolParam("bpmhalf", "BPM /2", false));
                addParam(mpc::boolParam("bpmdouble", "BPM x2", false));
                addParam(mpc::boolParam("genrandom", "Gen Random", false));
                for (int b = 0; b < kSpecBands; ++b) { char id[16], nm[16]; std::snprintf(id, sizeof id, "spec%02d", b); std::snprintf(nm, sizeof nm, "Spec %02d", b); shown(mpc::intParam(id, nm, 0, kSpecLevels, 0)); }
                // 0.55: MASTER FX
                addParam(mpc::choiceParam("mfxsel", "MFX Sel", {"Delay", "Reverb", "Chorus"}, 0));
                {
                    static const char* vn[kNumMv] = {"FX Main", "FX Second", "FX Third", "FX Level", "FX HP", "FX LP", "FX To Rev", "FX Out", "Ping Pong", "Tempo Sync", "FX Type"};
                    static const char* vi[kNumMv] = {"mv_a", "mv_b", "mv_c", "mv_lvl", "mv_hp", "mv_lp", "mv_torev", "mv_out", "mv_ping", "mv_sync", "mv_type"};
                    // 0.57: 0..1 (each slot shows different settings); the two switches stay two-state (their targets all are)
                    for (int i = 0; i < kNumMv; ++i)
                        addParam(i == 8 ? mpc::choiceParam(vi[i], vn[i], {"Off", "On"}, 0) : i == 9 ? mpc::choiceParam(vi[i], vn[i], {"Free", "Sync"}, 0)
                                        : mpc::floatParam(vi[i], vn[i], 0.0f, 1.0f, 0.5f, "", 3));
                }
                shown(mpc::intParam("probemv", "Probe MV", 0, 1, 0));
                shown(mpc::intParam("ringmva", "Ring FX Main", 0, kRingFrames - 1, 0));
                shown(mpc::intParam("ringmvb", "Ring FX Second", 0, kRingFrames - 1, 0));
                addParam(mpc::choiceParam("revsync", "Rev Sync", {"Free", "Sync"}, 0));
                {   // 0.55: SIMILAR's Type: the choices of Gen NN
                    mpc::Param q = param(kGen0); q.id = "simptype"; q.name = "Sim Type"; addParam(q);
                }
                addParam(mpc::boolParam("zoomoff", "Zoom Off", false));   // 0.56
                // 0.57
                addParam(mpc::floatParam("dlypre", "Dly Pre", 0.0f, 500.0f, 0.0f, "ms", 0));
                addParam(mpc::choiceParam("revfreeze", "Rev Freeze", {"Off", "On"}, 0));
                { mpc::Param q = mpc::floatParam("chohp", "Cho HP", 20.0f, 2000.0f, 20.0f, "Hz", 0); q.logarithmic = true; addParam(q); }
                { mpc::Param q = mpc::floatParam("cholp", "Cho LP", 500.0f, 20000.0f, 20000.0f, "Hz", 0); q.logarithmic = true; addParam(q); }
                addParam(mpc::choiceParam("chosync", "Cho Sync", {"Free", "Sync"}, 0));
                addParam(mpc::choiceParam("choflanger", "Flanger", {"Off", "On"}, 0));
                addParam(mpc::floatParam("mv_x", "FX Extra", 0.0f, 1.0f, 0.5f, "", 3));
                addParam(mpc::intParam("qlstep", "QL Speed", 25, 200, 100));   // 0.57.2 (0.57.1: QL Step)
                addParam(mpc::choiceParam("chomode", "Cho Mode", {"Chorus", "Flanger", "Phaser"}, 0));
                addParam(mpc::choiceParam("chorich", "Rich", {"Off", "On"}, 0));
                for (int b = 0; b < kSpecBands; ++b) { char id[16], nm[16]; std::snprintf(id, sizeof id, "specp%02d", b); std::snprintf(nm, sizeof nm, "Spec Pre %02d", b); shown(mpc::intParam(id, nm, 0, kSpecLevels, 0)); }   // 0.58
            }
            for (bool& a : touchArmed_) a = true;
            for (auto& m : ccMap_) m.store(kNoParam);
        }

        bus_ = tktbus::open();
        scanSamples();
        {   // built-in preset = defaults (instrument k plays file k+1 when it exists)
            std::vector<float> d; for (int i = 0; i < kNumParams; ++i) d.push_back(param(i).def);
            addProgram("Default", d);
        }
        for (int i = 0; i < kInst; ++i) { for (int v = 0; v < kVoicesPerInst; ++v) voices_[i][v].env.setSampleRate(44100.0); }
        running_.store(true);
        tk::bb::install(mpc::contentPath("blackbox.txt"), mpc::contentPath("blackbox-alive.txt"), "0.58.1");   // 0.53.3
        tk::bb::event(tk::bb::thHost, "plugin created");
        worker_ = std::thread([this] { workerLoop(); });
    }

    ~MPCtakt() override
    {
        lib_.stop();   // 0.44: the analysis thread first
        running_.store(false);
        if (worker_.joinable()) worker_.join();
        if (surveyThread_.joinable()) surveyThread_.join();   // 0.50.2
        for (int i = 0; i < kInst; ++i) { delete published_[i].load(); }
        tktbus::close(bus_);
        for (auto& r : retired_) delete r.first;
        tk::bb::event(tk::bb::thHost, "plugin deleted");
        tk::bb::uninstall();   // 0.53.3
    }

    void prepare(double sampleRate, int maxBlockSize) override
    {
        (void)maxBlockSize;
        sampleRate_.store((float)sampleRate);
        for (int i = 0; i < kInst; ++i) for (int v = 0; v < kVoicesPerInst; ++v) voices_[i][v].env.setSampleRate(sampleRate);
        set(gSamples, (float)files_.size());
        // Wait (bounded, NOT on the audio thread) for the first load pass, so that notes played right after the
        // project opens are not silent. Later sample changes are always loaded in the background.
        for (int i = 0; i < 400 && !initialLoadDone_.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        reset();
    }

    void reset() override
    {
        for (int i = 0; i < kInst; ++i)
            for (int v = 0; v < kVoicesPerInst; ++v) killVoice(voices_[i][v]);
        snapRamps_ = true;
        for (int k = 0; k < kInst; ++k) { filt_[k].clear(); eq_[k].clear(); crush_[k].clear(); tail_[k] = 0; pitchMod_[k] = 1.0f; }
        dly_.clear(); rev_.clear(); cho_.clear(); fxTail_[0] = fxTail_[1] = fxTail_[2] = 0;
        for (int l = 0; l < kNumLfo; ++l) { livePhase_[l].store(0.0f); liveRaw_[l].store(0.0f); liveVal_[l].store(0.0f); }
        for (auto& m : liveMod_) m.store(0.0f);
        std::memset(delayL_, 0, sizeof delayL_); std::memset(delayR_, 0, sizeof delayR_); delayN_ = 0;
    }

    // A 4-byte marker in the saved state, only so that the framework calls loadExtraState() at the end of every state
    // load (project, preset, undo): the worker then takes the loaded values as they are (see syncEditor()).
    // Held by the entry wrapper for the whole of a state load (effSetChunk, UI thread), and by the worker for each
    // editor pass: the worker never sees half a load and never writes into one. Not used by the audio thread.
    std::mutex& stateMutex() { return stateMutex_; }
    void quietFor(std::chrono::milliseconds d) { quietUntil_.store((std::chrono::steady_clock::now() + d).time_since_epoch().count()); }
    // 0.18: "TK02" then, per instrument, the sample's file name (2-byte length + bytes): a project finds its samples by
    // name even if files were added to or removed from the samples folder since it was saved ("TK01" = 0.10..0.17).
    void saveExtraState(std::vector<uint8_t>& out) override
    {
        tk::bb::Scope bbScope(tk::bb::thHost); tk::bb::phase(tk::bb::thHost, "save state (project)"); tk::bb::event(tk::bb::thHost, "save state (project)");
        const uint8_t m[4] = {'T', 'K', '0', '2'}; out.insert(out.end(), m, m + 4);
        for (int i = 0; i < kInst; ++i)
        {
            const int k = (int)std::lround(get(pidx(pSample, i)));
            const std::string f = (k >= 1 && k <= (int)files_.size()) ? files_[(size_t)k - 1] : std::string();
            const size_t n = std::min<size_t>(f.size(), 1000);
            out.push_back((uint8_t)(n & 0xFF)); out.push_back((uint8_t)(n >> 8));
            out.insert(out.end(), f.begin(), f.begin() + (long)n);
        }
        // 0.19: learnt CCs, "LRN1", count, then (CC, parameter id) pairs; ids are permanent, indices are not used
        const uint8_t l[4] = {'L', 'R', 'N', '1'}; out.insert(out.end(), l, l + 4);
        std::vector<std::pair<int, int>> maps;
        for (int cc = 0; cc < 128; ++cc) { const int t = ccMap_[cc].load(); if (t >= 0 && t < numParams()) maps.push_back({cc, t}); }
        out.push_back((uint8_t)maps.size());
        for (auto& m : maps)
        {
            const std::string& id = param(m.second).id;
            out.push_back((uint8_t)m.first); out.push_back((uint8_t)std::min<size_t>(id.size(), 255));
            out.insert(out.end(), id.begin(), id.begin() + (long)std::min<size_t>(id.size(), 255));
        }
    }
    void loadExtraState(const uint8_t* data, size_t size) override
    {
        tk::bb::Scope bbScope(tk::bb::thHost); tk::bb::phase(tk::bb::thHost, "load state (project)", (int)size);
        if (data && size >= 4 && std::memcmp(data, "TK02", 4) == 0)
        {
            size_t pos = 4;
            for (int i = 0; i < kInst && pos + 2 <= size; ++i)
            {
                const size_t n = (size_t)data[pos] | ((size_t)data[pos + 1] << 8); pos += 2;
                if (pos + n > size) break;
                const std::string f((const char*)data + pos, n); pos += n;
                if (f.empty()) continue;                        // no sample: keep the loaded index (0)
                const int k = sampleIndexOf(f);
                if (k > 0) { if ((int)std::lround(get(pidx(pSample, i))) != k) set(pidx(pSample, i), (float)k); }   // the same file, wherever it now sits in the list
                else mpc::log("MPCtakt: sample %s of instrument %d not found", f.c_str(), i + 1);
            }
            // learnt CCs (0.19); a state without them clears them
            for (auto& m : ccMap_) m.store(kNoParam);
            if (pos + 5 <= size && std::memcmp(data + pos, "LRN1", 4) == 0)
            {
                pos += 4; const int count = data[pos++];
                for (int q = 0; q < count && pos + 2 <= size; ++q)
                {
                    const int cc = data[pos] & 0x7F; const size_t n = data[pos + 1]; pos += 2;
                    if (pos + n > size) break;
                    const std::string id((const char*)data + pos, n); pos += n;
                    for (int i = 0; i < numParams(); ++i) if (param(i).id == id) { ccMap_[cc].store(i); break; }
                }
            }
            // 0.42 projects may end with the BEAT lines ("BT01"): ignored since 0.43
        }
        stateLoaded_.store(true, std::memory_order_release);
        viewsReload_.store(true, std::memory_order_release);   // 0.54
        tk::bb::event(tk::bb::thHost, "state loaded", (int)size);
    }
    // 1-based index of a file in the samples list (case-insensitive), 0 if absent
    int sampleIndexOf(const std::string& file)
    {
        const std::string l = tk::lower(file);
        for (size_t k = 0; k < files_.size(); ++k) if (tk::lower(files_[k]) == l) return (int)k + 1;
        if (!file.empty() && file[0] == '/') return addSamplePath(file);   // a file from elsewhere (browser)
        // 0.39: a path inside the samples folder ("Gen/Techno/Techno 01 A/01 Kick.wav"), as the generated kits write it
        if (file.find('/') != std::string::npos && !samplesDir_.empty()) return addSamplePath(samplesDir_ + "/" + file);
        return 0;
    }
    // The list of samples (the Sample parameter's values): the samples folder, then files loaded from elsewhere by the
    // browser (absolute paths, appended; the list only grows, up to 127). Returns the file's number, 0 if impossible.
    int addSamplePath(const std::string& path)
    {
        std::lock_guard<std::mutex> l(filesMx_);
        const size_t slash = path.find_last_of('/');
        const std::string dir = slash == std::string::npos ? std::string() : path.substr(0, slash), base = path.substr(slash + 1);
        for (size_t k = 0; k < files_.size(); ++k)
            if (files_[k] == path || (dir == samplesDir_ && tk::lower(files_[k]) == tk::lower(base))) return (int)k + 1;
        FILE* f = std::fopen(path.c_str(), "rb"); if (!f) return 0; std::fclose(f);
        if ((int)files_.size() >= kMaxSamples)
        {   // 0.39: the list is full: reuse an entry added by the browser / a kit / the generator that no pad uses
            for (int k = (int)files_.size() - 1; k >= 0; --k)
            {
                if (files_[(size_t)k].empty() || files_[(size_t)k][0] != '/') continue;   // keep the samples folder's own files
                bool used = false;
                for (int i = 0; i < kInst && !used; ++i) used = (int)std::lround(get(pidx(pSample, i))) == k + 1 || loadedIdx_[i] == k + 1;
                if (used) continue;
                names_[(size_t)k] = tk::stripExt(base);
                files_[(size_t)k] = path;
                return k + 1;
            }
            return 0;
        }
        names_.push_back(tk::stripExt(base));   // names_ first: formatValue reads it
        files_.push_back(path);
        return (int)files_.size();
    }

    // Custom value text (read by the MPC once when the page is opened).
    // Kit Name follows Kit Bank / Kit Prog at once (any thread), so a state saved right after they change is consistent;
    // the worker only tells the MPC.
    void parameterChanged(int index, float plain) override
    {
        { const int ps = pushSlot(index); if (ps >= 0) { pushChanged(ps, plain); return; } }
        if (!tInternal() && learnArmed_.load(std::memory_order_relaxed) && learnable(index)) lastTouched_.store(index, std::memory_order_release);
        if (index != kKitBank && index != kKitProg) return;
        const int b = index == kKitBank ? (int)std::lround(plain) : (int)std::lround(get(kKitBank));
        const int k = index == kKitProg ? (int)std::lround(plain) : (int)std::lround(get(kKitProg));
        set(kKitName, (float)(b * 129 + k));
    }

    // 0.57: the text of a 0..1 view that shows parameter t (its own text, with the unit of a plain number)
    bool viewText(int t, float norm, std::string& out)
    {
        const mpc::Param& tp = param(t);
        const float v = tp.toPlain(norm);
        if (!formatValue(t, v, out)) { out = tp.display(v); if (!tp.unit.empty() && tp.kind == mpc::Param::Kind::Float) out += " " + tp.unit; }
        return true;
    }
    bool formatValue(int index, float plain, std::string& out) override
    {
        tk::bb::Scope bbScope(tk::bb::thHost); tk::bb::phase(tk::bb::thHost, "parameter text", index);   // 0.53.3
        {   // 0.54: Off positions of the sidechains' Pad, Out Ch and Out CC (and of the SIDECHAIN page's views)
            const int f = index >= kScV0 && index < kScV0 + kNumScFields ? index - kScV0
                        : index >= kSc0 && index < kSc0 + 2 * kNumScFields ? (index - kSc0) % kNumScFields : -1;
            if (f == scPad || f == scOutCh || f == scOutCc)
            {
                const int v = (int)std::lround(plain);
                if (v < (f == scOutCc ? 0 : 1)) { out = "Off"; return true; }
                out = std::to_string(v); return true;
            }
        }
        if (index >= kLv0 && index < kLv0 + kNumLv && index != kLv0 + 3)   // 0.54: a view says what it shows says
        {
            const int l = std::min(std::max((int)std::lround(get(kLfoSel)), 0), kNumLfo - 1);
            return formatValue(lvTarget(index - kLv0, l), plain, out);
        }
        if (!dynNames_.load(std::memory_order_acquire) && ((mvOfIdx(index) >= 0 && mvOfIdx(index) != 8 && mvOfIdx(index) != 9) || index == kLv0 + 3 || index == kScV0 + scLenSync))
        {   // 0.57.1: before the audio runs (the build's dump) these views say a plain number: they show different settings
            // (a list here or there), and the dump took them for lists, so the skin fixed their texts and steps (Dly Time
            // stayed in note values with Tempo Sync off, Cho Depth showed note values)
            char b[24]; std::snprintf(b, sizeof b, "%.3f", plain); out = b; return true;
        }
        if (mvOfIdx(index) >= 0)   // 0.55: MASTER FX: the text of what the slot shows, with its unit (0.57: all views are 0..1)
        {
            const int mv = mvOfIdx(index), e = std::min(std::max((int)std::lround(get(kMfxSel)), 0), 2);
            int t = mvTarget(mv, e);
            if (t < 0 && dynNames_.load(std::memory_order_acquire)) { out = " "; return true; }   // 0.57: unused slot: nothing
            for (int k = 0; t < 0 && k < 3; ++k) t = mvTarget(mv, k);   // 0.55.1: (the build's dump) a text all the same
            if (t < 0) { out = " "; return true; }
            return viewText(t, plain, out);
        }
        if (index == kLv0 + 3)   // 0.57: LFO Dest (0..1 over the destinations the pad can use)
        {
            const int l = std::min(std::max((int)std::lround(get(kLfoSel)), 0), kNumLfo - 1), nd = destCount();
            const int t = lvTarget(3, l), ti = std::min(std::max((int)std::lround(get(t)), 0), kNumLfoDests - 1);
            const int vi = std::min(std::max((int)std::lround(plain * (nd - 1)), 0), nd - 1);
            const mpc::Param& tp = param(t);
            if (ti >= nd && vi == nd - 1) { out = tp.choices[(size_t)ti] + " (FX pad only)"; return true; }
            out = tp.choices[(size_t)vi]; return true;
        }
        if (index == kScV0 + scLenSync)   // 0.57: SC Length: ms or a note value
        {
            const int g = std::min(std::max((int)std::lround(get(kScSel)), 0), 1);
            return viewText(scIdx(g, get(scIdx(g, scLenMode)) >= 0.5f ? scLenSync : scLenMs), plain, out);
        }
        if (index == kSimPadType)   // 0.55: Keep = no type of its own: the sound's (what the library says it is)
        {
            const int t = (int)std::lround(plain);
            if (t > tk::syn::stKeep) { out = tk::syn::typeName(t); return true; }
            out = "Auto"; return true;
        }
        if (index == kMvProbe)
        {
            const int e = std::min(std::max((int)std::lround(get(kMfxSel)), 0), 2);
            page_.store(e == 0 ? pgDelay : e == 1 ? pgReverb : pgChorus, std::memory_order_release);
            fxPageOpened_.store(true, std::memory_order_release); viewOpenedAt_.store(nowMs(), std::memory_order_release);
            out = " "; return true;
        }
        if (index == kLvLive) { out = liveLfoText(std::min(std::max((int)std::lround(get(kLfoSel)), 0), kNumLfo - 1)); return true; }
        if (index == kLvProbe || index == kScVProbe)
        {
            const int sel = (int)std::lround(get(index == kLvProbe ? kLfoSel : kScSel));
            page_.store(index == kLvProbe ? pgLfo1 + std::min(std::max(sel, 0), 2) : (sel >= 1 ? pgScB : pgScA), std::memory_order_release);
            fxPageOpened_.store(true, std::memory_order_release); probeAsks_.fetch_add(1, std::memory_order_relaxed);
            viewOpenedAt_.store(nowMs(), std::memory_order_release);
            out = " "; return true;
        }
        if (index == kRevPre && revSync()) { out = revPreName(revPreDivOf(plain)); return true; }    // 0.55
        if (index == kDlyPre && get(kDlySync) >= 0.5f) { out = revPreName(dlyPreDivOf(plain)); return true; }   // 0.57
        if (index == kChoSpeed && get(kChoSync) >= 0.5f) { out = kLfoRateNames[choRateOf(plain)]; return true; }
        if (index == kRevSize && revSync()) { out = revDecName(revDecDivOf(plain)); return true; }
        if (index == kDlyMs && get(kDlySync) >= 0.5f)   // 0.41: Dly Time in Sync shows its note value
        {
            static const char* nm[13] = {"1/32", "1/16T", "1/16", "1/8T", "1/16D", "1/8", "1/4T", "1/8D", "1/4", "1/4D", "1/2", "1/2D", "1 bar"};
            out = nm[dlyDivOf(plain)]; return true;
        }
        if (index == kProbeF || index == kProbeQ || (index >= kProbeL0 && index < kProbeL0 + kNumLfo))
        {
            page_.store(index == kProbeF ? pgFilter : index == kProbeQ ? pgEq : pgLfo1 + (index - kProbeL0), std::memory_order_release);
            fxPageOpened_.store(true, std::memory_order_release); probeAsks_.fetch_add(1, std::memory_order_relaxed); out = " "; return true;
        }
        if (index == kProbeD || index == kProbeR || index == kProbeC)   // 0.34: effect pages
        {
            page_.store(index == kProbeD ? pgDelay : index == kProbeR ? pgReverb : pgChorus, std::memory_order_release);
            fxPageOpened_.store(true, std::memory_order_release); out = " "; return true;
        }
        if (index == kTsRegion) { out = tsRegionText(); return true; }
        if (index == kProbeS) { page_.store(pgStretch, std::memory_order_release); pageOpened_.store(true, std::memory_order_release); out = " "; return true; }
        if (index == kProbeSa || index == kProbeSb)
        {
            page_.store(index == kProbeSa ? pgScA : pgScB, std::memory_order_release);
            fxPageOpened_.store(true, std::memory_order_release); out = " "; return true;
        }
        if (index >= kRulerT0 && index < kRulerT0 + kNumRulerT) { std::lock_guard<std::mutex> l(kitMx_); out = rulerText_[index - kRulerT0]; return true; }
        if (index == kGenInfo) { std::lock_guard<std::mutex> l(kitMx_); out = genInfo_.empty() ? std::string("New Kit, Generate or Similar") : genInfo_; return true; }
        if (index == kXInfo) { std::lock_guard<std::mutex> l(kitMx_); out = xInfo_; return true; }
        if (index == kMidiOutState)
        {
            std::lock_guard<std::mutex> l(kitMx_); out = midiOutShown_.empty() ? std::string("off") : midiOutShown_;
            if (!oxiShown_.empty()) out += "  |  " + oxiShown_;   // 0.51
            return true;
        }
        if (index == kProbeG || index == kProbeMu || index == kProbeK || index == kProbeSi)   // 0.41: GEN / MUTE shown (0.47: + KITS, SIMILAR): banks C, E, G act on the page (see padMode_)
        {
            page_.store(index == kProbeG ? pgGen : index == kProbeMu ? pgMute : index == kProbeK ? pgKits : pgSim, std::memory_order_release);
            probeFetchMs_.store(nowMs(), std::memory_order_release);
            out = " "; return true;
        }
        if (index == kProbeO || index == kProbeM)   // 0.32: which page is shown (the MPC asks these texts when a page opens)
        {
            page_.store(index == kProbeM ? pgMixer : pgOther, std::memory_order_release);
            if (index == kProbeM) probeFetchMs_.store(nowMs(), std::memory_order_release);   // 0.47: MIXER: banks C, E, G mute / solo
            if (index == kProbeM) fxPageOpened_.store(true, std::memory_order_release);
            out = " "; return true;
        }
        if (index == kEditName) { std::lock_guard<std::mutex> l(kitMx_); out = editNameText_; return true; }
        if (index == kTsInfo) { out = tsInfoText(); return true; }
        if (index == kNameChr) { const int c = std::min(std::max((int)std::lround(plain), 0), kNumNameChars - 1); out = c == 0 ? std::string("(space)") : std::string(1, kNameChars[c]); return true; }
        if (index == kCutLive) { out = liveCutText(); return true; }
        if (index >= kLfoLive0 && index < kLfoLive0 + kNumLfo) { out = liveLfoText(index - kLfoLive0); return true; }
        if (index >= kFxBase && index < kIcFType)   // 0.31: Speed with Sync on shows the speed in use
        {
            const int fs = index < kEFx ? (index - kFxBase) / kInst : index - kEFx;
            const int inst = index < kEFx ? (index - kFxBase) % kInst : std::min(std::max(curInst_.load(), 0), kInst - 1);
            if (fs >= fsLfo0 && fs < fsLfo0 + kNumLfo * kNumLfoFields && (fs - fsLfo0) % kNumLfoFields == lfSpeed)   // 0.38: not Grain
            {
                const int l = (fs - fsLfo0) / kNumLfoFields;
                const bool sync = get(index < kEFx ? fxIdx(lfoSet(l, lfSync), inst) : kEFx + lfoSet(l, lfSync)) >= 0.5f;
                out = lfoSpeedText(l, inst, index >= kEFx, plain, sync);
                return true;
            }
        }
        if (index == kProbeW || index == kProbeE) { page_.store(index == kProbeW ? pgWave : pgEnv, std::memory_order_release); pageOpened_.store(true, std::memory_order_release); probeAsks_.fetch_add(1, std::memory_order_relaxed); out = " "; return true; }
        if (index == kKitProg)
        {
            const int k = std::min(std::max((int)std::lround(plain), 1), 128);
            std::string nm; { std::lock_guard<std::mutex> l(kitMx_); nm = kitNames_[k - 1]; }
            char b[64]; std::snprintf(b, sizeof b, "%03d %s", k, nm.empty() ? "-" : nm.substr(0, 14).c_str()); out = b; return true;
        }
        if (index == kPcIn || index == kCcIn || index == kLastCc || index == kProbes)
        {
            if (index == kLastCc)   // 0.28: "ch13 cc18 = 64" (MIDI channel 1..16)
            {
                const int l = lastCc_.load(); char b[40];
                if (ccIn_.load() == 0) std::snprintf(b, sizeof b, "-");
                else std::snprintf(b, sizeof b, "ch%d cc%d = %d", ((l >> 16) & 15) + 1, (l >> 8) & 127, l & 127);
                out = b;
                const int nn = lastNote_.load();   // 0.46: and the last note: "note 52 = Base+16"
                if (nn) { char c[48]; std::snprintf(c, sizeof c, "  note %d = Base%+d", nn & 127, (nn & 127) - base_); out += c; }
                return true;
            }
            const unsigned v = index == kPcIn ? pcIn_.load() : index == kCcIn ? ccIn_.load() : probeAsks_.load();
            out = std::to_string(v % 10000); return true;
        }
        if (index == kKitState)
        {
            static const char* t[] = {"-", "Loaded", "Saved", "Empty", "Bad file", "Missing smp", "No folder", "Write err"};
            const int st = std::min(std::max((int)std::lround(plain), 0), 7), k = kitStateProg_.load();
            char b[32]; if (k > 0 && st > 0) std::snprintf(b, sizeof b, "%s %03d", t[st], k); else std::snprintf(b, sizeof b, "%s", t[st]);
            out = b; return true;
        }
        if (index >= kBrwRow0 && index < kBrwRow0 + kBrwRows) { out = brwRowText(index - kBrwRow0); return true; }
        if ((index >= kSimRow0 && index < kSimRow0 + kSimRows) || index == kSimQuery || index == kSimInfo
            || (index >= kSrcRow0 && index < kSrcRow0 + kSrcRows) || index == kSrcInfo || index == kSameInfo)   // 0.44
        {
            std::lock_guard<std::mutex> l(simMx_);
            const std::string& t = index == kSimQuery ? simQueryText_ : index == kSimInfo ? simInfoText_ : index == kSrcInfo ? srcInfoText_ : index == kSameInfo ? sameInfo_
                                 : index >= kSrcRow0 ? srcRowText_[index - kSrcRow0] : simRowText_[index - kSimRow0];
            out = t.empty() ? std::string(" ") : t;
            return true;
        }
        if (index >= kPlace0 && index < kPlace0 + kPlaces) { out = brwPlaceText(index - kPlace0); return true; }
        if (index == kBrwPath)
        {
            std::lock_guard<std::mutex> l(brwMx_);
            out = brwDir_.empty() ? std::string("Drives") : (brwDir_.size() > 60 ? "..." + brwDir_.substr(brwDir_.size() - 57) : brwDir_);
            return true;
        }
        if (index == kBrwInfo) { std::lock_guard<std::mutex> l(brwMx_); out = brwInfo_.empty() ? std::string(" ") : brwInfo_; return true; }
        if (index == kLearnInfo)
        {
            std::string t; { std::lock_guard<std::mutex> l(kitMx_); t = learnText_; }
            char b[128]; std::snprintf(b, sizeof b, "%s  (%d learnt)", t.empty() ? "MIDI Learn off" : t.c_str(), learntCount()); out = b;
            const int nn = lastNote_.load();   // 0.46: the last note in, as the pad banks send it: "note 52 = Base+16"
            if (nn) { char c[48]; std::snprintf(c, sizeof c, "   note %d = Base%+d", nn & 127, (nn & 127) - base_); out += c; }
            return true;
        }
        if (index == kKitName)
        {
            const int v = (int)std::lround(plain), b = v / 129, k = std::min(std::max(v % 129, 1), 128);
            std::string nm, bn; { std::lock_guard<std::mutex> l(kitMx_); if (b == kitNamesBank_) { nm = kitNames_[k - 1]; bn = kitBankName_; } }
            char t[128]; std::snprintf(t, sizeof t, "Bank %03d%s%s  -  %03d  %s", b, bn.empty() ? "" : " ", bn.substr(0, 24).c_str(), k, nm.empty() ? "(empty)" : nm.substr(0, 40).c_str());
            out = t; return true;
        }
        if (index == kKitBank) { char b[16]; std::snprintf(b, sizeof b, "Bank %03d", (int)std::lround(plain)); out = b; return true; }
        if (index >= kDbW0 && index < kDbE0 + 3)
        {
            char b[16]; if (plain < -99.0f) std::snprintf(b, sizeof b, "-inf"); else std::snprintf(b, sizeof b, "%.0f", plain);
            out = b; return true;
        }
        if ((index >= kGainBase && index < kGainBase + kInst) || index == kEGain)
        {
            char b[16]; std::snprintf(b, sizeof b, "%+.1f", plain); out = b; return true;   // 0.45: the label adds "dB" (the unit)
        }
        if (index == kWZoom || index == kWYZoom || index == kEZoom || index == kEYZoom)
        {
            char b[16]; std::snprintf(b, sizeof b, "x%.1f", plain); out = b; return true;
        }
        if ((index >= kCurveBase && index < kECurve + kNumCurves))
        {
            const int v = (int)std::lround(plain * 100.0f);
            char b[16]; if (v == 0) std::snprintf(b, sizeof b, "Lin"); else std::snprintf(b, sizeof b, "%+d", v);
            out = b; return true;
        }
        auto fmtMs = [](double ms, std::string& o) {
            char b[24];
            if (ms >= 1000.0) std::snprintf(b, sizeof b, "%.3f s", ms / 1000.0);
            else if (ms >= 100.0) std::snprintf(b, sizeof b, "%.1f ms", ms);
            else std::snprintf(b, sizeof b, "%.2f ms", ms);
            o = b; };
        if ((index >= kSusTime0 && index < kSusTime0 + kInst) || index == kESusTime)
        {
            if (plain >= kSusInf - 0.5f) { out = "Inf"; return true; }
            fmtMs(plain, out); return true;
        }
        // Start / End: where they are in the file, in ms (0.17)
        {
            int inst = -1; double f = -1.0;
            if (index >= pidx(pStart, 0) && index < pidx(pStart, 0) + kInst) { inst = index - pidx(pStart, 0); f = plain; }
            else if (index >= pidx(pEnd, 0) && index < pidx(pEnd, 0) + kInst) { inst = index - pidx(pEnd, 0); f = plain; }
            else if (index == eidx(pStart) || index == eidx(pEnd)) { inst = curInst_.load() ; f = plain; }
            else if (index == kSFine) { inst = curInst_.load(); f = get(pidx(pStart, std::min(std::max(inst, 0), kInst - 1))); }
            else if (index == kEFine) { inst = curInst_.load(); f = get(pidx(pEnd, std::min(std::max(inst, 0), kInst - 1))); }
            if (inst >= 0)
            {
                inst = std::min(inst, kInst - 1);
                const double len = lenFrames_[inst].load(std::memory_order_relaxed) / 44.1;
                if (len > 0.0) { fmtMs(f * len, out); return true; }
            }
        }
        {
            const bool isTime = index == eidx(pAttack) || index == eidx(pDecay) || index == eidx(pRelease) ||
                                (index >= pidx(pAttack, 0) && index < pidx(pAttack, 0) + kInst) ||
                                (index >= pidx(pDecay, 0) && index < pidx(pDecay, 0) + kInst) ||
                                (index >= pidx(pRelease, 0) && index < pidx(pRelease, 0) + kInst);
            if (isTime)
            {
                char b[16];
                if (plain >= 1000.0f) std::snprintf(b, sizeof b, "%.2f s", plain / 1000.0f);
                else if (plain >= 10.0f) std::snprintf(b, sizeof b, "%d ms", (int)std::lround(plain));
                else std::snprintf(b, sizeof b, "%.1f ms", plain);
                out = b; return true;
            }
        }
        if ((index >= xidx(xPan, 0) && index < xidx(xPan, 0) + kInst) || index == kEExtra + xPan)
        {
            char b[16]; const int v = (int)std::lround(plain * 50.0f);
            if (v == 0) std::snprintf(b, sizeof b, "C"); else std::snprintf(b, sizeof b, "%s%d", v < 0 ? "L" : "R", std::abs(v));
            out = b; return true;
        }
        if (index >= kMixName0 && index < kMixName0 + kInst)   // 0.49: MIXER: the name alone (the number is above)
        {
            const int k = (int)std::lround(get(pidx(pSample, index - kMixName0)));
            out = k >= 1 && k <= (int)names_.size() ? stripNumber(names_[(size_t)k - 1]).substr(0, 24) : std::string("-");
            return true;
        }
        if (index >= kPadName0 && index < kPadName0 + kInst)
        {
            const int i = index - kPadName0;
            const int k = (int)std::lround(get(pidx(pSample, i)));
            char b[64];
            if (k >= 1 && k <= (int)names_.size()) std::snprintf(b, sizeof b, "%02d %s", i + 1, stripNumber(names_[(size_t)k - 1]).substr(0, 24).c_str());   // 0.37: "01 01 Kick" -> "01 Kick"
            else std::snprintf(b, sizeof b, "%02d  -", i + 1);
            out = b; return true;
        }
        if (index == kInstName)
        {
            const int ci = std::min(std::max(curInst_.load(), 0), kInst - 1);
            const int k = (int)std::lround(get(pidx(pSample, ci)));
            char b[96];
            if (k >= 1 && k <= (int)names_.size()) std::snprintf(b, sizeof b, "Pad %02d   %s", ci + 1, stripNumber(names_[(size_t)k - 1]).substr(0, 40).c_str());
            else std::snprintf(b, sizeof b, "Pad %02d   empty", ci + 1);
            out = b; return true;
        }
        if (index == kCurInst)
        {
            const int ci = std::min(std::max((int)std::lround(plain) - 1, 0), kInst - 1);
            char b[32];
            std::snprintf(b, sizeof b, "Pad %02d", ci + 1);   // 0.27: the pad only (the sample is shown by Inst Name)
            out = b; return true;
        }
        if (index > kEditBase && index < kSync)
        {
            const Page pg = (Page)(index - kEditBase - 1);
            const int ci = std::min(std::max(curInst_.load(), 0), kInst - 1);
            char b[32];
            if (pg == pSample)
            {
                const int k = (int)std::lround(plain);
                out = (k >= 1 && k <= (int)names_.size()) ? names_[(size_t)k - 1].substr(0, 8) : std::string("-");
                return true;
            }
            if (pg == pStart || pg == pEnd)
            {
                const double ms = (double)plain * (double)lenFrames_[ci].load() * 1000.0 / 44100.0;
                if (ms >= 10000.0) std::snprintf(b, sizeof b, "%.1f s", ms / 1000.0);
                else               std::snprintf(b, sizeof b, "%d ms", (int)std::lround(ms));
                out = b; return true;
            }
            return false;
        }
        if (index < kPageBase || index >= kEditBase) return false;
        const int rel = index - kPageBase;
        const Page pg = (Page)(rel / kInst);
        const int inst = rel % kInst;
        char buf[32];
        if (pg == pSample)
        {
            const int k = (int)std::lround(plain);
            if (k <= 0 || k > (int)names_.size()) { out = "-"; return true; }
            out = names_[(size_t)k - 1].substr(0, 8); return true;
        }
        if (pg == pStart || pg == pEnd)
        {
            const double ms = (double)plain * (double)lenFrames_[inst].load() * 1000.0 / 44100.0;
            if (ms >= 10000.0) std::snprintf(buf, sizeof buf, "%.1f s", ms / 1000.0);
            else               std::snprintf(buf, sizeof buf, "%d ms", (int)std::lround(ms));
            out = buf; return true;
        }
        return false;
    }

    void process(mpc::ProcessContext& ctx) override
    {
        tk::bb::Scope bbScope(tk::bb::thAudio); tk::bb::phase(tk::bb::thAudio, "process", ctx.numMidiEvents);   // 0.53.3
        struct Internal { Internal() { tInternal() = true; } ~Internal() { tInternal() = false; } } internal;   // changes made while processing are not "the user touched a control" (MIDI Learn)
        const int n = ctx.numFrames;
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : ctx.outputs[0];
        {   // 0.33: the transport stops: stretched loops stop too (released in Gate, faded in One Shot)
            const bool nowPlaying = ctx.transport.valid && ctx.transport.playing;
            if (wasPlaying_ && !nowPlaying)
                for (auto& row : voices_) for (Voice& v : row)
                    if (v.active && v.ts && v.tsLoop) { if (v.gate) v.env.noteOff(); else if (v.stealLeft == 0) v.stealLeft = kStealFrames; }
            wasPlaying_ = nowPlaying;
        }
        playing_.store(ctx.transport.valid && ctx.transport.playing, std::memory_order_relaxed);
        blockPpqValid_ = ctx.transport.valid && ctx.transport.ppqValid && ctx.transport.tempoValid && ctx.transport.bpm > 1.0;
        ++blkCount_;   // 0.53.2 diagnostic
        blockPpq_ = ctx.transport.ppqPos; blockBpm_ = ctx.transport.bpm; blockSr_ = ctx.sampleRate > 0 ? ctx.sampleRate : 44100.0;
        blockTempo_ = ctx.transport.valid && ctx.transport.tempoValid && ctx.transport.bpm > 1.0 ? ctx.transport.bpm : 120.0;
        base_ = (int)std::lround(get(gBase));
        const float masterTarget = get(gMaster);

        // Buses: always stamp the block so that Out plugins know the instrument is alive, even without routing.
        busOk_ = bus_ != nullptr && n <= kMaxBlock;
        uint64_t busPos = 0;
        if (busOk_)
        {
            busPos = tktbus::begin(bus_, n, tktbus::nowNs());
            for (int b = 0; b < tktbus::kBuses; ++b) { std::memset(busL_[b], 0, sizeof(float) * (size_t)n); std::memset(busR_[b], 0, sizeof(float) * (size_t)n); }
        }

        // Per-instrument gain (mute / solo, smoothed) and pan, as per-frame ramps used by render().
        {
            bool anySolo = false;
            for (int k = 0; k < kInst; ++k) if (get(xidx(xSolo, k)) >= 0.5f) { anySolo = true; break; }
            const int m = std::min(n, kMaxBlock);
            for (int k = 0; k < kInst; ++k)
            {
                const bool on = get(xidx(xMute, k)) < 0.5f && (!anySolo || get(xidx(xSolo, k)) >= 0.5f) && !(momMute_ & (1u << k));   // 0.47: + held mute
                const float pan = std::min(std::max(get(xidx(xPan, k)), -1.0f), 1.0f);
                const float tl = (on ? 1.0f : 0.0f) * std::min(1.0f, 1.0f - pan), tr = (on ? 1.0f : 0.0f) * std::min(1.0f, 1.0f + pan);
                float gl = instL_[k], gr = instR_[k];
                const float a = snapRamps_ ? 1.0f : 0.005f;   // ~5 ms; jumps straight to the target after a reset
                for (int i = 0; i < m; ++i)
                {
                    gl += (tl - gl) * a; gr += (tr - gr) * a;
                    if (std::fabs(gl - tl) < 1e-6f) gl = tl;      // land exactly on the target (no denormals)
                    if (std::fabs(gr - tr) < 1e-6f) gr = tr;
                    rampL_[k][i] = gl; rampR_[k][i] = gr;
                }
                instL_[k] = gl; instR_[k] = gr;
                mono_[k] = get(xidx(xMono, k)) >= 0.5f;
            }
            snapRamps_ = false;
        }

        // 0.30: voices are rendered per instrument into scratch buffers, then each instrument goes through its effects
        {
            const int m = std::min(n, kMaxBlock);
            for (int k = 0; k < kInst; ++k) { std::memset(scrL_[k], 0, sizeof(float) * (size_t)m); std::memset(scrR_[k], 0, sizeof(float) * (size_t)m); voiced_[k] = false; }
        }
        int cursor = 0;
        for (int e = 0; e < ctx.numMidiEvents; ++e)
        {
            const mpc::MidiEvent& ev = ctx.midi[e];
            const int at = std::min(std::max(ev.sampleOffset, 0), n);
            if (at > cursor) { render(outL, outR, cursor, at); cursor = at; }
            evAt_ = at;
            tk::bb::phase(tk::bb::thAudio, "midi", ev.data[0] | (ev.data[1] << 8));
            handleMidi(ev, takeLive(ev));
            tk::bb::phase(tk::bb::thAudio, "render");
        }
        if (cursor < n) render(outL, outR, cursor, n);
        tk::bb::phase(tk::bb::thAudio, "effects");
        samplesDone_ += (uint64_t)n;   // 0.41: running sample clock (MUTE page long press)
        fxStage(outL, outR, std::min(n, kMaxBlock));

        tk::bb::phase(tk::bb::thAudio, "preview");
        renderPreview(outL, outR, n);

        // master gain (smoothed) + safety clip on the direct output and on every bus
        float m = master_;
        for (int i = 0; i < n; ++i)
        {
            m += (masterTarget - m) * 0.002f;
            outL[i] = softClip(outL[i] * m);
            if (outR != outL) outR[i] = softClip(outR[i] * m);
            if (busOk_)
                for (int b = 0; b < tktbus::kBuses; ++b) { busL_[b][i] = softClip(busL_[b][i] * m); busR_[b][i] = softClip(busR_[b][i] * m); }
        }
        master_ = m;

        for (int k = 0; k < kInst; ++k) if (candidateFrames_[k] > 0) candidateFrames_[k] = std::max(0, candidateFrames_[k] - n);
        liveCount_.store(0, std::memory_order_release);
        {   // 0.26: playhead of the newest voice of Cur Inst (file frame, time since its note), for WAVE / VOL ENV
            const int ci = std::min(std::max(curInst_.load(std::memory_order_relaxed), 0), kInst - 1);
            const Voice* best = nullptr;
            for (const Voice& v : voices_[ci]) if (v.active && v.stealLeft == 0 && (!best || v.age > best->age)) best = &v;
            if (best)
            {
                if (best->age != playAge_) { playAge_ = best->age; playFrames_ = 0; }
                else playFrames_ += (uint32_t)n;
                playPos_.store((float)best->pos, std::memory_order_relaxed);
                playMs_.store((float)playFrames_ * 1000.0f / (float)blockSr_, std::memory_order_relaxed);
                playOn_.store(true, std::memory_order_release);
            }
            else playOn_.store(false, std::memory_order_release);
        }
        if (busOk_)
        {
            for (int b = 0; b < tktbus::kBuses; ++b) tktbus::put(bus_, b, busPos, busL_[b], busR_[b], n);
            tktbus::commit(bus_, busPos, n);

            // Align: the Out plugins play the instrument's audio one block late, so the direct output is delayed by one
            // block too whenever at least one instrument is routed to a bus. Then every instrument has the same latency.
            bool anyBus = false;
            for (int k = 0; k < kInst; ++k) if (get(kOutBase + k) >= 0.5f) { anyBus = true; break; }
            for (int q : {kDlyRoute, kRevRoute, kChoRoute, kDlyOut, kRevOut, kChoOut}) anyBus = anyBus || get(q) >= 0.5f;   // 0.34
            for (int k = 0; k < kInst && !anyBus; ++k)   // 0.35: Send 1..4 used
                for (int q = 0; q < tktbus::kSends; ++q) if (get(fxIdx(fsSnd1 + q, k)) > 0.0f) { anyBus = true; break; }
            const bool align = anyBus && get(kAlign) < 0.5f && n <= kMaxBlock;
            if (align)
            {
                for (int i = 0; i < n; ++i)
                {
                    const float l = outL[i], r = outR[i];
                    outL[i] = (delayN_ == n) ? delayL_[i] : 0.0f;
                    if (outR != outL) outR[i] = (delayN_ == n) ? delayR_[i] : 0.0f;
                    delayL_[i] = l; delayR_[i] = r;
                }
                delayN_ = n;
            }
            else delayN_ = 0;
        }
    }

private:
    // 0.30: one effect setting, for instrument inst (0..15) or the EDIT mirror (-1)
    static void fxName(int fs, char* id, char* nm)
    {
        static const char* fid[4] = {"fty", "fcut", "fres", "fdrv"}, *fnm[4] = {"F Type", "Cutoff", "Reso", "Drive"};
        static const char* eid[4] = {"ty", "fq", "wd", "gn"}, *enm[4] = {"Type", "Freq", "Width", "Gain"};
        static const char* lid[9] = {"wav", "spd", "mul", "dep", "dst", "mod", "fad", "sph", "syn"};
        static const char* lnm[9] = {"Wave", "Speed", "Mult", "Depth", "Dest", "Mode", "Fade", "Phase", "Sync"};
        static const char* xid[18] = {"fsrr", "fbits", "fdtyp", "sdly", "srev", "scho", "tsmode", "tsbpm", "tsloop", "tsgrain", "tssync", "snd1", "snd2", "snd3", "snd4", "l1rate", "l2rate", "l3rate"};
        static const char* xnm[18] = {"SRR", "Bits", "Drv Type", "Dly Send", "Rev Send", "Cho Send", "Stretch", "Orig BPM", "TS Loop", "Grain", "TS Sync", "Send 1", "Send 2", "Send 3", "Send 4", "L1 Rate", "L2 Rate", "L3 Rate"};
        if (fs >= fsSrr) { std::snprintf(id, 16, "%s", xid[fs - fsSrr]); std::snprintf(nm, 16, "%s", xnm[fs - fsSrr]); }
        else if (fs == fsDrvPos) { std::snprintf(id, 16, "fdpos"); std::snprintf(nm, 16, "Drv Pos"); }
        else if (fs < fsEq0) { std::snprintf(id, 16, "%s", fid[fs]); std::snprintf(nm, 16, "%s", fnm[fs]); }
        else if (fs < fsLfo0) { const int b = (fs - fsEq0) / 4, f = (fs - fsEq0) % 4; std::snprintf(id, 16, "eq%d%s", b + 1, eid[f]); std::snprintf(nm, 16, "EQ%d %s", b + 1, enm[f]); }
        else { const int l = (fs - fsLfo0) / kNumLfoFields, f = (fs - fsLfo0) % kNumLfoFields; std::snprintf(id, 16, "l%d%s", l + 1, lid[f]); std::snprintf(nm, 16, "L%d %s", l + 1, lnm[f]); }
    }
    static mpc::Param fxParam(int fs, int inst)
    {
        char id[16], nm[16]; fxName(fs, id, nm);
        char pid[24], pnm[24];
        if (inst >= 0) { std::snprintf(pid, sizeof pid, "%s%02d", id, inst + 1); std::snprintf(pnm, sizeof pnm, "%s %02d", nm, inst + 1); }
        else { std::snprintf(pid, sizeof pid, "e_%s", id); std::snprintf(pnm, sizeof pnm, "%s", nm); }
        auto logf = [&](float lo, float hi, float def, const char* unit, int dec) { mpc::Param q = mpc::floatParam(pid, pnm, lo, hi, def, unit, dec); q.logarithmic = true; return q; };
        if (fs == fsType)  return mpc::choiceParam(pid, pnm, {"Off", "LP 12", "LP 24", "HP 12", "HP 24", "BP", "Notch", "Ladder", "Comb +", "Comb -", "Vowel", "Phaser"}, 0);
        if (fs == fsCut)   return logf(20.0f, 20000.0f, 20000.0f, "Hz", 0);
        if (fs == fsRes)   return mpc::floatParam(pid, pnm, 0.0f, 100.0f, 0.0f, "%", 0);
        if (fs == fsDrive) return mpc::floatParam(pid, pnm, 0.0f, 100.0f, 0.0f, "%", 0);
        if (fs == fsDrvPos) return mpc::choiceParam(pid, pnm, {"Pre", "Post"}, 1);
        switch (fs)
        {
            case fsSrr:     return mpc::floatParam(pid, pnm, 1.0f, 64.0f, 1.0f, "", 1, 0.5f);
            case fsBits:    return mpc::floatParam(pid, pnm, 1.0f, 16.0f, 16.0f, "bit", 1);
            case fsDrvType: return mpc::choiceParam(pid, pnm, {"Soft", "Tape", "Tube", "Fold", "Clip"}, 0);
            case fsSndDly: case fsSndRev: case fsSndCho:
            case fsSnd1: case fsSnd2: case fsSnd3: case fsSnd4: return mpc::floatParam(pid, pnm, 0.0f, 100.0f, 0.0f, "%", 0);
            case fsRate0: case fsRate1: case fsRate2:
            {   std::vector<std::string> r; for (int i = 0; i < kNumLfoRates; ++i) r.push_back(kLfoRateNames[i]);
                return mpc::choiceParam(pid, pnm, r, 3); }
            case fsTsMode:  return mpc::choiceParam(pid, pnm, {"Off", "On"}, 0);
            case fsTsBpm:   return mpc::floatParam(pid, pnm, 40.0f, 240.0f, 120.0f, "BPM", 1);
            case fsTsLoop:  return mpc::choiceParam(pid, pnm, {"Off", "On"}, 1);
            case fsTsGrain: return mpc::floatParam(pid, pnm, 10.0f, 200.0f, 60.0f, "ms", 0);
            case fsTsSync:  return mpc::choiceParam(pid, pnm, {"Free", "Bar"}, 1);
            default: break;
        }
        if (fs < fsLfo0)
        {
            static const float defF[4] = {80.0f, 400.0f, 2000.0f, 8000.0f};
            const int b = (fs - fsEq0) / 4, f = (fs - fsEq0) % 4;
            // 0.33: bands ready to use (Lo Shelf, Peak, Peak, Hi Shelf): Gain works at once; flat at 0 dB costs nothing
            if (f == 0) return mpc::choiceParam(pid, pnm, {"Off", "Peak", "Lo Shelf", "Hi Shelf", "HP", "LP", "BP", "Notch"}, b == 0 ? 2 : b == 3 ? 3 : 1);
            if (f == 1) return logf(20.0f, 20000.0f, defF[b], "Hz", 0);
            if (f == 2) return logf(0.1f, 18.0f, 0.71f, "Q", 2);
            return mpc::floatParam(pid, pnm, -18.0f, 18.0f, 0.0f, "dB", 1);
        }
        const int f = (fs - fsLfo0) % kNumLfoFields;
        switch (f)
        {
            case lfWave:  return mpc::choiceParam(pid, pnm, {"Tri", "Sine", "Square", "Saw", "Exp", "Ramp", "Random"}, 0);
            case lfSpeed: return mpc::floatParam(pid, pnm, -64.0f, 63.0f, 16.0f, "", 1);
            case lfMult:  return mpc::choiceParam(pid, pnm, {"x1/8", "x1/4", "x1/2", "x1", "x2", "x4", "x8", "x16", "x32", "x64", "x128", "x256"}, 3);   // 0.41: a multiplier of the speed (x1 = the old 8)
            case lfDepth: return mpc::floatParam(pid, pnm, -64.0f, 63.0f, 0.0f, "", 1);
            case lfDest:  return mpc::choiceParam(pid, pnm, {"Off", "Pitch", "Level", "Pan", "Cutoff", "Reso", "Drive", "Start",
                                                             "EQ1 Gain", "EQ2 Gain", "EQ3 Gain", "EQ4 Gain", "EQ1 Freq", "EQ2 Freq",
                                                             "EQ3 Freq", "EQ4 Freq", "Nxt Speed", "Nxt Depth", "SRR", "Bits",
                                                             "Dly Send", "Rev Send", "Cho Send", "Dly Time", "Dly Fdbk", "Rev Size", "Cho Depth"}, 0);
            case lfMode:  return mpc::choiceParam(pid, pnm, {"Free", "Trig", "Hold", "One", "Half"}, 0);
            case lfFade:  return mpc::floatParam(pid, pnm, -64.0f, 63.0f, 0.0f, "", 1);
            case lfSync:  return mpc::choiceParam(pid, pnm, {"Free", "Sync"}, 1);   // 0.39: Sync = the L Rate note values (Speed / Mult: Free)
            default:      return mpc::floatParam(pid, pnm, 0.0f, 127.0f, 0.0f, "", 0);
        }
    }

    // Transparent below 0.9, smoothly limited to +-1.0 above (no digital overs when many pads play together).
    // browser preview (0.20): one sample played once on the main output, at Prev Level, with 2 ms fades; the sample is
    // posted by the worker (a reference is already held for this voice) and given back to the worker's retired list.
    void renderPreview(float* outL, float* outR, int n)
    {
        if (prevStop_.exchange(false) && prevSmp_) prevFadeDir_ = -1;   // a stop concerns what was playing before
        if (Sample* s = prevNew_.exchange(nullptr, std::memory_order_acq_rel))
        {
            if (prevSmp_) prevSmp_->refs.fetch_sub(1);   // the worker frees it once no one reads it
            prevSmp_ = s; prevPos_ = 0.0; prevFade_ = 0.0f; prevFadeDir_ = 1;
        }
        if (!prevSmp_) return;
        const float lvl = get(kPrevLvl);
        const float step = 1.0f / 96.0f;
        const Sample* s = prevSmp_;
        for (int i = 0; i < n; ++i)
        {
            const int p = (int)prevPos_;
            if (p >= s->frames || (prevFadeDir_ < 0 && prevFade_ <= 0.0f)) { prevSmp_->refs.fetch_sub(1); prevSmp_ = nullptr; return; }
            prevFade_ = std::min(1.0f, std::max(0.0f, prevFade_ + step * (float)prevFadeDir_));
            const float g = lvl * prevFade_;
            const float l = s->l[(size_t)p], r = s->r.empty() ? l : s->r[(size_t)p];
            outL[i] += l * g;
            if (outR != outL) outR[i] += r * g; else outL[i] += 0.0f;
            prevPos_ += 1.0;
        }
    }

    static float softClip(float x)
    {
        const float a = std::fabs(x);
        if (a <= 0.9f) return x;
        const float y = 0.9f + 0.1f * std::tanh((a - 0.9f) * 10.0f);
        return x < 0.0f ? -y : y;
    }

    // ---- construction helpers ----------------------------------------------------------------
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "MPCtakt"; info.vendor = "transistor2441";
        info.uniqueId = MPC_FOURCC(kUid[0], kUid[1], kUid[2], kUid[3]);
        info.version = 16000; info.isInstrument = true;
        info.numInputs = 0; info.numOutputs = 2; info.tailSamples = 0;
        return info;
    }
    static constexpr char kUid[5] = "Tzdu";

    static mpc::Param makePageParam(Page pg, const char* id, const char* nm, int inst)
    {
        switch (pg)
        {
            case pSample:  return mpc::intParam(id, nm, 0, kMaxSamples, inst + 1);
            case pLevel:   return mpc::floatParam(id, nm, 0.0f, 1.0f, 0.8f, "", 2);
            case pPitch:   return mpc::floatParam(id, nm, -24.0f, 24.0f, 0.0f, "st", 1);
            case pStart:   return mpc::floatParam(id, nm, 0.0f, 1.0f, 0.0f, "", 3);
            case pEnd:     return mpc::floatParam(id, nm, 0.0f, 1.0f, 1.0f, "", 3);
            // 0.13: times start at 0 ms (cubic scale: fine control of short times). Saved ms values load unchanged.
            case pAttack:  return mpc::floatParam(id, nm, 0.0f, 2000.0f, 0.0f, "ms", 0, 1.0f / 3.0f);
            case pDecay:   return mpc::floatParam(id, nm, 0.0f, 5000.0f, 300.0f, "ms", 0, 1.0f / 3.0f);
            case pSustain: return mpc::floatParam(id, nm, 0.0f, 1.0f, 1.0f, "", 2);
            case pRelease: return mpc::floatParam(id, nm, 0.0f, 5000.0f, 30.0f, "ms", 0, 1.0f / 3.0f);
            case pReverse: return mpc::boolParam(id, nm, false);
            case pMode:    return mpc::choiceParam(id, nm, {"One Shot", "Gate"}, 0);
            default:       return mpc::floatParam(id, nm, 0.0f, 1.0f, 0.0f);
        }
    }

    void scanSamples()
    {
        std::string root = mpc::contentPath("Samples");
        std::string cfg;
        if (mpc::readTextFile(mpc::contentPath("samples_path.txt"), cfg))
        {
            while (!cfg.empty() && (cfg.back() == '\n' || cfg.back() == '\r' || cfg.back() == ' ')) cfg.pop_back();
            size_t nl = cfg.find('\n'); if (nl != std::string::npos) cfg = cfg.substr(0, nl);
            if (!cfg.empty()) root = cfg;
        }
        samplesDir_ = root;
#if !defined(_WIN32) || defined(__MINGW32__)
        if (DIR* d = opendir(root.c_str()))
        {
            std::vector<std::string> list;
            while (dirent* e = readdir(d))
            {
                std::string nm = e->d_name;
                if (nm.size() > 4 && nm[0] != '.' && tk::isAudioFile(nm)) list.push_back(nm);   // 0.24: more formats
            }
            closedir(d);
            std::sort(list.begin(), list.end(), [](const std::string& a, const std::string& b) {
                std::string x = a, y = b;
                for (char& c : x) c = (char)std::tolower((unsigned char)c);
                for (char& c : y) c = (char)std::tolower((unsigned char)c);
                return x < y; });
            if ((int)list.size() > kMaxSamples) list.resize(kMaxSamples);
            files_.reserve(kMaxSamples); names_.reserve(kMaxSamples);   // append-only afterwards (browser): no reallocation
            files_.assign(list.begin(), list.end());
        }
#endif
        files_.reserve(kMaxSamples); names_.reserve(kMaxSamples);
        for (const std::string& f : files_)
        {
            names_.push_back(tk::stripExt(f));
        }
        mpc::log("MPCtakt: %d samples in %s", (int)files_.size(), root.c_str());
    }

    // ---- sample browser (0.20 / 0.21, worker thread) ---------------------------------------------
    // Page BROWSE, after the MPC's own browser. Left: the current folder and 8 lines: ".." (the parent folder), the folders
    // in brackets, then the .wav files. Right: 8 places: the samples folder, favourite folders (*), recent folders (the
    // last ones a file was loaded from) and the drives (/media/* on the MPC, /Volumes/* on a Mac).
    // A tap on a folder opens it, on a file selects and plays it (preview), on a place goes there. The Browse knob (or the
    // data wheel) moves one line per step and plays the file once it rests. Load puts the file into Cur Inst; with Pad
    // Load On, the next pad hit after a new selection loads the file into that pad instead of playing (then the pad plays
    // normally). Favourites, recent folders and the last folder are kept in Content/browser.json.
    static bool isWav(const std::string& n) { return tk::isAudioFile(n) || isXpm(n) || tk::extOf(n) == "json"; }   // 0.24: every format; 0.27: MPC programs; 0.32: kits
    static bool isXpm(const std::string& n) { return tk::extOf(n) == "xpm"; }
    static std::string baseName(const std::string& p) { const size_t k = p.find_last_of('/'); return k == std::string::npos ? p : p.substr(k + 1); }
    static std::string parentOf(const std::string& p) { const size_t k = p.find_last_of('/'); return (k == std::string::npos || k == 0) ? std::string() : p.substr(0, k); }
    static bool isDir(const std::string& p)
    {
#if !defined(_WIN32) || defined(__MINGW32__)
        struct stat st; return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
#else
        (void)p; return false;
#endif
    }
    std::vector<std::string> drives() const
    {
        std::vector<std::string> v;
        for (const char* root : {"/media", "/Volumes"})
            for (const std::string& n : tk::listDir(root)) { const std::string p = std::string(root) + "/" + n; if (isDir(p)) v.push_back(p); }
        return v;
    }
    // the top of a folder tree: "Up" from there goes to the drives
    bool isTop(const std::string& dir) const
    {
        if (dir == samplesDir_) return true;
        const std::string pa = parentOf(dir);
        return pa == "/media" || pa == "/Volumes" || pa.empty();
    }
    void brwRead(const std::string& dir)
    {
        std::vector<BrwEntry> v;
        if (dir.empty())   // the drives (and the samples folder)
        {
            v.push_back({"Samples (MPCtakt)", samplesDir_, true, 2});
        if (!kitsDir_.empty()) v.push_back({"Kits (MPCtakt)", kitsDir_, true, 2});   // 0.32
            for (const std::string& d : drives()) v.push_back({baseName(d), d, true, 2});
        }
        else
        {
            v.push_back({"..", isTop(dir) ? std::string() : parentOf(dir), true, 1});
            std::vector<BrwEntry> dirs, wavs;
            for (const std::string& n : tk::listDir(dir))
            {
                if (dirs.size() + wavs.size() >= 4000) break;
                const std::string p = dir + "/" + n;
                if (isDir(p)) { dirs.push_back({n, p, true}); continue; }
                if (isWav(n)) wavs.push_back({n, p, false});
            }
            auto byName = [](const BrwEntry& x, const BrwEntry& y) { return tk::lower(x.name) < tk::lower(y.name); };
            std::sort(dirs.begin(), dirs.end(), byName); std::sort(wavs.begin(), wavs.end(), byName);
            v.insert(v.end(), dirs.begin(), dirs.end()); v.insert(v.end(), wavs.begin(), wavs.end());
        }
        std::lock_guard<std::mutex> l(brwMx_);
        brwList_.swap(v); brwDir_ = dir; brwSelIdx_ = (dir.empty() || brwList_.size() < 2) ? 0 : 1; brwTop_ = 0; brwInfo_.clear();
    }
    // places: samples folder, favourites, recent folders, drives (8 at most)
    void brwPlaces()
    {
        std::vector<BrwEntry> v;
        v.push_back({"Samples (MPCtakt)", samplesDir_, true, 2});
        for (const std::string& f : brwFavs_) if ((int)v.size() < kPlaces) v.push_back({baseName(f), f, true, 3});
        for (const std::string& f : brwRecent_)
        {
            if ((int)v.size() >= kPlaces) break;
            bool dup = false; for (const auto& e : v) dup = dup || e.path == f;
            if (!dup) v.push_back({baseName(f), f, true, 4});
        }
        for (const std::string& d : drives()) if ((int)v.size() < kPlaces) v.push_back({baseName(d), d, true, 2});
        { std::lock_guard<std::mutex> l(brwMx_); brwPlaces_.swap(v); }
        brwSeqP_ = (brwSeqP_ + 1) % 100000;
        for (int k = 0; k < kPlaces; ++k) { set(kPlace0 + k, (float)brwSeqP_); notifyHostParameterChanged(kPlace0 + k); }
    }
    std::string brwConfigPath() const { return mpc::contentPath("browser.json"); }
    void brwLoadConfig()
    {
        std::string t; tk::Json j;
        if (!tk::readFile(brwConfigPath(), t) || !tk::JsonReader(t).parse(j) || j.t != tk::Json::T::Obj) return;
        brwLast_ = j.str("last");
        for (const char* key : {"favourites", "recent"})
            if (const tk::Json* a = j.get(key))
                if (a->t == tk::Json::T::Arr)
                    for (const auto& e : a->a) if (e.t == tk::Json::T::Str && !e.s.empty()) (key[0] == 'f' ? brwFavs_ : brwRecent_).push_back(e.s);
    }
    void brwSaveConfig()
    {
        std::string t = "{\n  \"last\": " + tk::jsonQuote(brwLast_) + ",\n  \"favourites\": [";
        for (size_t k = 0; k < brwFavs_.size(); ++k) t += (k ? ", " : "") + tk::jsonQuote(brwFavs_[k]);
        t += "],\n  \"recent\": [";
        for (size_t k = 0; k < brwRecent_.size(); ++k) t += (k ? ", " : "") + tk::jsonQuote(brwRecent_[k]);
        t += "]\n}\n";
        if (!tk::writeFile(brwConfigPath(), t)) mpc::log("MPCtakt: cannot write %s", brwConfigPath().c_str());
    }
    void brwGo(const std::string& dir, const std::string& selectPath = std::string(), bool remember = true)
    {
        prevStop_.store(true);
        brwRead(dir);
        if (!selectPath.empty())
        {
            std::lock_guard<std::mutex> l(brwMx_);
            for (size_t k = 0; k < brwList_.size(); ++k) if (brwList_[k].path == selectPath && brwList_[k].kind != 1) { brwSelIdx_ = (int)k; break; }
        }
        if (remember && !dir.empty() && dir != brwLast_) { brwLast_ = dir; brwSaveConfig(); }
        padLoadArmed_.store(false);
        brwShow(true);
    }
    void brwShow(bool force)   // the 8 lines, the bar, the folder and the info: new values so the MPC asks their texts
    {
        int n, sel, top;
        { std::lock_guard<std::mutex> l(brwMx_);
          n = (int)brwList_.size(); sel = brwSelIdx_;
          if (sel < brwTop_) brwTop_ = sel;
          if (sel >= brwTop_ + kBrwRows) brwTop_ = sel - kBrwRows + 1;
          brwTop_ = std::max(0, std::min(brwTop_, std::max(0, n - kBrwRows))); top = brwTop_; }
        brwSeq_ = (brwSeq_ + 1) % 100000;
        for (int k = 0; k < kBrwRows; ++k) { set(kBrwRow0 + k, (float)brwSeq_); notifyHostParameterChanged(kBrwRow0 + k); }
        set(kBrwPath, (float)brwSeq_); notifyHostParameterChanged(kBrwPath);
        set(kBrwInfo, (float)brwSeq_); notifyHostParameterChanged(kBrwInfo);
        const float bar = n > 0 ? 1.0f - (float)(sel - top) / (float)(kBrwRows - 1) : 1.0f;
        if (force || std::fabs(get(kBrwSel) - bar) > 1e-5f) { set(kBrwSel, bar); notifyHostParameterChanged(kBrwSel); }
    }
    bool brwSelected(BrwEntry& e)
    {
        std::lock_guard<std::mutex> l(brwMx_);
        if (brwSelIdx_ < 0 || brwSelIdx_ >= (int)brwList_.size()) return false;
        e = brwList_[(size_t)brwSelIdx_]; return true;
    }
    void brwSelect(int idx, bool previewNow)
    {
        { std::lock_guard<std::mutex> l(brwMx_);
          const int n = (int)brwList_.size(); if (n == 0) return;
          brwSelIdx_ = std::max(0, std::min(n - 1, idx)); brwInfo_.clear(); }
        prevStop_.store(true);
        padLoadArmed_.store(false);
        brwShow(false);
        if (previewNow) { brwPrevPending_ = false; brwPreview(); }
        else { brwSelAt_ = std::chrono::steady_clock::now(); brwPrevPending_ = true; }   // knob: once it rests
    }
    void brwPreview()
    {
        BrwEntry e; if (!brwSelected(e) || e.dir) return;
        if (isXpm(e.name))   // an MPC program: what it holds; Load (or the wheel push) imports it as the kit
        {
            std::vector<tk::XpmPad> pads; std::string name; int n = 0;
            const bool ok = tk::readXpm(e.path, pads, name, 0);
            for (const auto& p : pads) n += !p.file.empty();
            { std::lock_guard<std::mutex> l(brwMx_); char b[96]; std::snprintf(b, sizeof b, ok ? "MPC program: %d pads, Load = import" : "not a readable MPC program", n); brwInfo_ = b; }
            padLoadArmed_.store(false);
            brwShow(false);
            return;
        }
        if (tk::extOf(e.name) == "json")   // 0.32: a kit: its name, and its pads' samples played in pad order
        {
            std::vector<std::string> smp = kitSamples(e.path);
            int n = 0; for (const auto& f : smp) n += !f.empty();
            { std::lock_guard<std::mutex> l(brwMx_); char b[96]; std::snprintf(b, sizeof b, smp.empty() ? "not an MPCtakt kit" : "kit: %d pads, Load = load the kit", n); brwInfo_ = b; }
            padLoadArmed_.store(false);
            kitPrev_.clear(); kitPrevStep_ = 0;
            if (get(kAutoPrev) >= 0.5f) for (const auto& f : smp) if (!f.empty()) kitPrev_.push_back(f);
            kitPrevAt_ = std::chrono::steady_clock::now();
            brwShow(false);
            return;
        }
        kitPrev_.clear();
        std::string info;
        Sample* s = loadFile(e.path, kPrevMaxSec, &info);
        { std::lock_guard<std::mutex> l(brwMx_); brwInfo_ = s ? info : std::string("cannot read this file"); }
        if (s)
        {
            padLoadArmed_.store(true);   // Pad Load: the next pad hit takes this file
            if (get(kAutoPrev) >= 0.5f)
            {
                // one reference for the preview voice; the sample sits in retired_ from now on and is freed once that
                // reference is given back (end of the preview, or replaced before the audio thread took it)
                s->refs.fetch_add(1);
                retired_.push_back({s, std::chrono::steady_clock::now()});
                if (Sample* old = prevNew_.exchange(s)) old->refs.fetch_sub(1);
            }
            else delete s;
        }
        brwShow(false);
    }
    void brwOpen()   // Open / a tap on a folder or on ".."
    {
        BrwEntry e; if (!brwSelected(e)) return;
        if (e.kind == 1) { brwUp(); return; }
        if (e.dir) brwGo(e.path);
        else brwLoadInto(std::min(std::max(curInst_.load(), 0), kInst - 1));   // 0.22: a file is loaded (a tap plays it)
    }
    void brwUp()
    {
        std::string dir; { std::lock_guard<std::mutex> l(brwMx_); dir = brwDir_; }
        if (dir.empty()) return;
        brwGo(isTop(dir) ? std::string() : parentOf(dir), dir);
    }
    void brwLoadInto(int inst)
    {
        BrwEntry e; if (!brwSelected(e) || e.dir) return;
        if (tk::extOf(e.name) == "json")   // 0.32: load the kit; inside the kits folder Kit Bank / Kit Prog follow it
        {
            kitPrev_.clear();
            const KitState st = loadKitFile(e.path);
            { std::lock_guard<std::mutex> l(brwMx_); brwInfo_ = st == ksBadFile ? "not an MPCtakt kit" : st == ksMissing ? "kit loaded, samples missing" : "kit loaded"; }
            brwShow(false);
            return;
        }
        if (isXpm(e.name))   // 0.27: the whole program becomes the kit (pads A01..A16)
        {
            int nf = 0, nt = 0;
            const KitState st = importXpm(e.path, &nf, &nt);
            { std::lock_guard<std::mutex> l(brwMx_); char b[96];
              if (st == ksBadFile) std::snprintf(b, sizeof b, "not a readable MPC program");
              else std::snprintf(b, sizeof b, "imported: %d of %d samples found", nf, nt);
              brwInfo_ = b; }
            brwShow(false);
            return;
        }
        const int k = addSamplePath(e.path);
        if (k <= 0) { std::lock_guard<std::mutex> l(brwMx_); brwInfo_ = "list of samples full (127)"; brwShow(false); return; }
        set(gSamples, (float)files_.size());
        set(pidx(pSample, inst), (float)k);   // the loader reads it, then publishes it: hot swap
        notifyHostParameterChanged(pidx(pSample, inst));
        { std::lock_guard<std::mutex> l(brwMx_); char b[48]; std::snprintf(b, sizeof b, "loaded into pad %02d", inst + 1); brwInfo_ = b; }
        // recent folders: the folder of the file, first
        const std::string dir = parentOf(e.path);
        brwRecent_.erase(std::remove(brwRecent_.begin(), brwRecent_.end(), dir), brwRecent_.end());
        brwRecent_.insert(brwRecent_.begin(), dir);
        if (brwRecent_.size() > 4) brwRecent_.resize(4);
        brwSaveConfig(); brwPlaces();
        brwShow(false);
    }
    void brwToggleFav()
    {
        std::string dir; { std::lock_guard<std::mutex> l(brwMx_); dir = brwDir_; }
        if (dir.empty()) return;
        auto it = std::find(brwFavs_.begin(), brwFavs_.end(), dir);
        if (it != brwFavs_.end()) brwFavs_.erase(it);
        else { brwFavs_.push_back(dir); if (brwFavs_.size() > 4) brwFavs_.erase(brwFavs_.begin()); }
        brwSaveConfig(); brwPlaces(); brwShow(false);
    }
    void processBrowser(std::chrono::steady_clock::time_point now)
    {
        if (!brwInited_)
        {
            brwInited_ = true; brwLoadConfig(); brwPlaces();
            brwGo(!brwLast_.empty() && isDir(brwLast_) ? brwLast_ : samplesDir_, std::string(), false);   // nothing written at start
        }
        const float b[6] = { get(kBrwUp), get(kBrwOpen), get(kBrwLoad), get(kBrwFav), get(kBrwEnter), get(kBrwClear) };
        const int knob = (int)std::lround(get(kBrwKnob));
        if (stateLoaded_.load(std::memory_order_acquire) || !brwBaseline_)
        { brwBaseline_ = true; for (int q = 0; q < 6; ++q) brwBtn_[q] = b[q]; pushSync(psUp, psClear); brwKnobLast_ = knob; return; }
        if (took(psUp)) brwUp();
        if (took(psOpen)) brwOpen();
        if (took(psLoad)) brwLoadInto(std::min(std::max(curInst_.load(), 0), kInst - 1));
        if (took(psFav)) brwToggleFav();
        if (b[4] != brwBtn_[4]) { brwBtn_[4] = b[4]; brwOpen(); }   // data-wheel push: the MPC flips it, every change counts
        if (took(psClear))   // 0.26: Clear: the current pad without sample
        {
            const int ci = std::min(std::max(curInst_.load(), 0), kInst - 1);
            set(pidx(pSample, ci), 0.0f); notifyHostParameterChanged(pidx(pSample, ci));
            { std::lock_guard<std::mutex> l(brwMx_); char t[48]; std::snprintf(t, sizeof t, "pad %02d cleared", ci + 1); brwInfo_ = t; }
            brwShow(false);
        }
        stepKitPreview(now);
        // Pad Load: a pad hit posted by the audio thread
        const int pl = padLoadHit_.exchange(-1);
        if (pl >= 0) brwLoadInto(pl);
        // Browse knob (or the data wheel): one step = one line; put back in the middle when it rests near an end
        if (knob != brwKnobLast_)
        {
            int cur; { std::lock_guard<std::mutex> l(brwMx_); cur = brwSelIdx_; }
            brwSelect(cur + knob - brwKnobLast_, false); brwKnobLast_ = knob; brwKnobAt_ = now;
        }
        else if ((knob < 24 || knob > 103) && now - brwKnobAt_ > std::chrono::milliseconds(500))
        { set(kBrwKnob, 64.0f); notifyHostParameterChanged(kBrwKnob); brwKnobLast_ = 64; }
        // touch on the list (0.22): sliding the finger scrolls the list; a tap (no slide) opens a folder or plays a file
        readTouch(15, brwTouch_);
        if (brwTouch_.pressed)
        {
            brwDragging_ = false;
            brwPressRow_ = std::min(kBrwRows - 1, std::max(0, (int)((1.0f - brwTouch_.y) * kBrwRows)));
            std::lock_guard<std::mutex> l(brwMx_); brwTop0_ = brwTop_;
        }
        if (brwTouch_.down)
        {
            const float rows = (brwTouch_.y - brwTouch_.y0) * (float)kBrwRows;   // finger up = positive = the list goes up
            if (!brwDragging_ && std::fabs(rows) >= 0.6f) brwDragging_ = true;
            if (brwDragging_)
            {
                bool changed = false;
                { std::lock_guard<std::mutex> l(brwMx_);
                  const int n = (int)brwList_.size();
                  const int top = std::max(0, std::min(std::max(0, n - kBrwRows), brwTop0_ + (int)std::lround(rows)));
                  if (top != brwTop_)
                  {
                      brwTop_ = top; changed = true;
                      brwSelIdx_ = std::max(top, std::min(top + kBrwRows - 1, brwSelIdx_));   // the bar stays in the window
                  } }
                if (changed) { prevStop_.store(true); padLoadArmed_.store(false); brwShow(false); }
            }
        }
        else if (brwWasDown_ && !brwDragging_)   // released without sliding: a tap
        {
            int idx; bool dir = false;
            { std::lock_guard<std::mutex> l(brwMx_); idx = brwTop_ + brwPressRow_; if (idx >= (int)brwList_.size()) idx = -1; else dir = brwList_[(size_t)idx].dir; }
            if (idx >= 0) { if (dir) { brwSelect(idx, false); brwPrevPending_ = false; brwOpen(); } else brwSelect(idx, true); }
        }
        brwWasDown_ = brwTouch_.down;
        // UP button (always on screen)
        readTouch(17, upTouch_);
        if (upTouch_.pressed) brwUp();
        // BROWSE 2 (0.24): the pad grid. A tap on a pad loads the selected file there (a folder: the pad just becomes Cur
        // Inst); the pad becomes Cur Inst either way. The grid is laid out like the MPC's pads: pad 1 bottom left.
        readTouch(18, gridTouch_);
        if (gridTouch_.down && std::fabs(gridTouch_.x - gridTouch_.x0) + std::fabs(gridTouch_.y - gridTouch_.y0) > 0.08f) gridMoved_ = true;
        if (gridTouch_.pressed) gridMoved_ = false;
        if (!gridTouch_.down && gridWasDown_ && !gridMoved_)
        {
            const int col = std::min(3, std::max(0, (int)(gridTouch_.x0 * 4.0f)));
            const int rowTop = std::min(3, std::max(0, (int)((1.0f - gridTouch_.y0) * 4.0f)));
            const int pad = (3 - rowTop) * 4 + col;
            BrwEntry e;
            if (brwSelected(e) && !e.dir) brwLoadInto(pad);
            set(kCurInst, (float)(pad + 1)); notifyHostParameterChanged(kCurInst);
        }
        gridWasDown_ = gridTouch_.down;
        {   // grid texts and the Cur Inst highlight, rewritten when a sample or Cur Inst changes
            int key = std::min(std::max(curInst_.load(), 0), kInst - 1);
            for (int i = 0; i < kInst; ++i) key = key * 31 + (int)std::lround(get(pidx(pSample, i)));
            if (key != gridKey_ || force_grid_)
            {
                gridKey_ = key; force_grid_ = false; gridSeq_ = (gridSeq_ + 1) % 100000;
                for (int i = 0; i < kInst; ++i) { set(kPadName0 + i, (float)gridSeq_); notifyHostParameterChanged(kPadName0 + i); set(kMixName0 + i, (float)gridSeq_); notifyHostParameterChanged(kMixName0 + i); }
                const int ci = std::min(std::max(curInst_.load(), 0), kInst - 1);
                set(kGridX, (float)(ci % 4) / 3.0f); notifyHostParameterChanged(kGridX);
                set(kGridY, (float)(ci / 4) / 3.0f); notifyHostParameterChanged(kGridY);   // pad 1..4 = bottom row = 0
            }
        }
        // touch on the places
        readTouch(16, plcTouch_);
        if (plcTouch_.pressed)
        {
            const int row = std::min(kPlaces - 1, std::max(0, (int)((1.0f - plcTouch_.y) * kPlaces)));
            std::string path; { std::lock_guard<std::mutex> l(brwMx_); if (row < (int)brwPlaces_.size()) path = brwPlaces_[(size_t)row].path; }
            if (!path.empty() && isDir(path)) brwGo(path);
        }
        if (brwPrevPending_ && now - brwSelAt_ > std::chrono::milliseconds(250)) { brwPrevPending_ = false; brwPreview(); }
    }
    std::string brwRowText(int k)
    {
        std::lock_guard<std::mutex> l(brwMx_);
        const int i = brwTop_ + k;
        if (i < 0 || i >= (int)brwList_.size()) return " ";
        const BrwEntry& e = brwList_[(size_t)i];
        if (e.kind == 1) return "..   (up)";
        return e.dir ? "[" + e.name + "]" : e.name;
    }
    std::string brwPlaceText(int k)
    {
        std::lock_guard<std::mutex> l(brwMx_);
        if (k < 0 || k >= (int)brwPlaces_.size()) return " ";
        const BrwEntry& e = brwPlaces_[(size_t)k];
        const char* tag = e.kind == 3 ? "* " : e.kind == 4 ? "> " : "";
        return std::string(tag) + e.name;
    }

    // ---- MIDI CC (0.19) ---------------------------------------------------------------------------
    // Fixed table (CC -> setting), acting on the instrument of the MIDI channel (channel 1 = instrument 1) or, with
    // CC Target = Cur Inst, on the instrument shown by EDIT. MIDI Learn: turn MIDI Learn, move any control (knob, Q-Link)
    // then send a CC, or the other way round; a learnt CC comes before the table. Learnt CCs are saved with the project.
    // CC 0 / 32 stay Bank Select; 120..127 are channel mode messages.
    static int tableSync(int cc)   // sync index j (see realIdx / proxyIdx) of a CC in the fixed table, -1 if none
    {
        switch (cc)
        {
            case 14: return 0;  case 7: return 1;   case 18: return 2;  case 16: return 3;  case 17: return 4;
            case 20: return 5;  case 21: return 6;  case 22: return 7;  case 24: return 8;  case 28: return 9;
            case 29: return 10; case 9: return 12;  case 15: return 13; case 10: return 14; case 30: return 15;
            case 31: return 16; case 25: return 17; case 26: return 18; case 27: return 19; case 19: return 20;
            case 23: return 21;
            case 70: return kSyncFx0 + fsType; case 74: return kSyncFx0 + fsCut; case 71: return kSyncFx0 + fsRes; case 75: return kSyncFx0 + fsDrive;
            default: return fxCc(cc);
        }
    }
    // 0.30: shared by both maps: EQ on 33..48 (band 1..4: type, freq, width, gain), LFO 1 on 102..109 and LFO 2 on
    // 110..117 in the Digitakt's order (speed, mult, fade, dest, wave, start phase, mode, depth)
    static int fxCc(int cc)
    {
        if (cc >= 33 && cc <= 48) return kSyncFx0 + fsEq0 + (cc - 33);
        static const int order[8] = {lfSpeed, lfMult, lfFade, lfDest, lfWave, lfPhase, lfMode, lfDepth};
        if (cc >= 102 && cc <= 117) return kSyncFx0 + lfoSet((cc - 102) / 8, order[(cc - 102) % 8]);
        if (cc >= 49 && cc <= 56) return kSyncFx0 + lfoSet(2, order[cc - 49]);   // 0.31: LFO 3
        if (cc == 118 || cc == 119) return kSyncFx0 + lfoSet(cc - 118, lfSync);  // 0.31: Sync of LFO 1 / 2
        return -1;
    }
    // 0.29: the same settings on the Digitakt II's CC numbers where it has them (Tune 16, Start 20, Length 21,
    // Sample Level 23, Amp Attack 79 / Hold 80 / Decay 81 / Sustain 82 / Release 83, Volume 89, Pan 90, Mute 94),
    // the others on free numbers (Play 17 = Reverse, Slot 19 = Sample, 84..88, 91, 92); 0.30: filter 74 / 75 / 76 as on the Digitakt, drive 57.
    static int tableSyncDt(int cc)
    {
        switch (cc)
        {
            case 19: return 0;  case 89: return 1;  case 16: return 2;  case 20: return 3;  case 21: return 4;
            case 79: return 5;  case 81: return 6;  case 82: return 7;  case 83: return 8;  case 17: return 9;
            case 85: return 10; case 94: return 12; case 84: return 13; case 90: return 14; case 86: return 15;
            case 87: return 16; case 88: return 17; case 91: return 18; case 92: return 19; case 23: return 20;
            case 80: return 21;
            case 76: return kSyncFx0 + fsType; case 74: return kSyncFx0 + fsCut; case 75: return kSyncFx0 + fsRes; case 57: return kSyncFx0 + fsDrive;
            default: return fxCc(cc);
        }
    }
    static bool& tInternal() { static thread_local bool t = false; return t; }
    bool learnable(int index) const
    {
        if (index < 0 || index >= numParams() || !param(index).automatable) return false;
        return index != kLearn && index != kLearnClr && index != kKitLoad && index != kKitSave && index != kCcRx && index != kCcTarget && index != kCcMap && index != gProto;
    }
    static bool ccUsable(int cc) { return cc != 0 && cc != 32 && cc < 120; }
    // audio thread: only atomic stores (setNormalised), no allocation
    void applyCc(int ch, int cc, int value)
    {
        if (get(kCcRx) < 0.5f || !ccUsable(cc)) return;
        const float v = (float)value / 127.0f;
        const int learnt = ccMap_[cc].load(std::memory_order_acquire);
        if (learnt >= 0) { setNormalised(learnt, v); return; }
        const int j = get(kCcMap) >= 0.5f ? tableSyncDt(cc) : tableSync(cc);
        if (j < 0) return;
        setNormalised(get(kCcTarget) >= 0.5f ? proxyIdx(j) : realIdx(j, ch), v);
        if (get(kCcTarget) < 0.5f) ccOutLast_[ch & 15][cc].store((int16_t)value, std::memory_order_relaxed);   // 0.36: no echo on MIDI out
    }
    // 0.36: MIDI out (worker thread). The settings of the CC table (MPCtakt or Digitakt, as CC Map) are sent as Control
    // Changes on the pad's channel (pad n = channel n) whenever they change, on the virtual port "MPCtakt". Values that
    // came in as CCs are not sent back.
    void processMidiOut(std::chrono::steady_clock::time_point now)
    {
        if (const int nn = lastNote_.load(std::memory_order_relaxed); nn != lastNoteShown_ && now >= lastNoteAt_)   // 0.46: MIDI page: the last note
        { lastNoteShown_ = nn; lastNoteAt_ = now + std::chrono::milliseconds(150); set(kLearnInfo, (float)(++learnSeq_ % 100000)); notifyHostParameterChanged(kLearnInfo); }
        const bool table = get(kMidiOut) >= 0.5f;
        const bool want = table || get(scIdx(0, scCcOn)) >= 0.5f || get(scIdx(1, scCcOn)) >= 0.5f;   // 0.38: the sidechains use the port too
        if (!want && midiOut_.isOpen()) { midiOut_.close(); midiOutText("off"); }
        if (!want) { if (midiOutShown_.empty()) midiOutText("off"); return; }
        if (!midiOut_.isOpen())
        {
            if (now < midiOutRetry_) return;
            midiOutRetry_ = now + std::chrono::seconds(5);
            if (!midiOut_.open("MPCtakt", "MPCtakt Midi Out")) { midiOutText(midiOut_.state()); return; }
            for (int k = 0; k < kInst; ++k) for (int c = 0; c < 128; ++c) ccOutLast_[k][c].store(-1, std::memory_order_relaxed);
            midiOutPrimed_ = false;
        }
        if (!table) { midiOutPrimed_ = false; if (now >= midiOutTextAt_) { midiOutTextAt_ = now + std::chrono::milliseconds(500); midiOutText(midiOut_.state() + " (sidechain only), " + std::to_string(midiOut_.sent()) + " CC sent"); } return; }
        const bool dt = get(kCcMap) >= 0.5f;
        int sentNow = 0;
        for (int c = 1; c < 120; ++c)
        {
            if (!ccUsable(c)) continue;
            const int j = dt ? tableSyncDt(c) : tableSync(c);
            if (j < 0) continue;
            for (int k = 0; k < kInst; ++k)
            {
                const int v = (int)std::lround(getNormalised(realIdx(j, k)) * 127.0f);
                const int last = ccOutLast_[k][c].load(std::memory_order_relaxed);
                if (v == last) continue;
                ccOutLast_[k][c].store((int16_t)v, std::memory_order_relaxed);
                if (midiOutPrimed_ && sentNow < 64) { midiOut_.cc(k, c, v); ++sentNow; }   // at most 64 a pass (5 ms)
                else if (midiOutPrimed_) ccOutLast_[k][c].store(-1, std::memory_order_relaxed);   // the next pass sends it
            }
        }
        midiOutPrimed_ = true;   // the first pass only takes the current values (no burst of 1000 CCs when it opens)
        if (now >= midiOutTextAt_)
        {
            midiOutTextAt_ = now + std::chrono::milliseconds(500);
            midiOutText(midiOut_.state() + ", " + std::to_string(midiOut_.sent()) + " CC sent");
        }
    }
    void midiOutText(const std::string& t)
    {
        if (t == midiOutShown_) return;
        { std::lock_guard<std::mutex> l(kitMx_); midiOutShown_ = t; }
        midiOutSeq_ = (midiOutSeq_ + 1) % 100000; set(kMidiOutState, (float)midiOutSeq_); notifyHostParameterChanged(kMidiOutState);
    }
    void setLearnText(const std::string& t)
    {
        { std::lock_guard<std::mutex> l(kitMx_); learnText_ = t; }
        set(kLearnInfo, (float)(++learnSeq_ % 100000)); notifyHostParameterChanged(kLearnInfo);
    }
    int learntCount() const { int n = 0; for (const auto& m : ccMap_) if (m.load() >= 0) ++n; return n; }
    // worker thread
    void processLearn()
    {
        const float bl = get(kLearn), bc = get(kLearnClr);
        if (stateLoaded_.load(std::memory_order_acquire) || !learnBaseline_)
        { learnBaseline_ = true; lastLearnBtn_[0] = bl; lastLearnBtn_[1] = bc; pushSync(psLearn, psLearnClr); return; }
        lastLearnBtn_[0] = bl; lastLearnBtn_[1] = bc;
        if (took(psLearnClr))
        {
            for (auto& m : ccMap_) m.store(kNoParam);
            learnArmed_.store(false);
            setLearnText("Learn cleared");
        }
        if (took(psLearn))
        {
            const bool arm = !learnArmed_.load();
            learnArmed_.store(arm);
            lastTouched_.store(kNoParam); pendingCc_ = -1; learnCcCount_ = ccEventCount_.load();
            setLearnText(arm ? "Learn: move a control and send a CC" : "Learn off");
        }
        if (!learnArmed_.load()) return;
        const uint32_t cnt = ccEventCount_.load(std::memory_order_acquire);
        if (cnt != learnCcCount_)
        {
            learnCcCount_ = cnt;
            const int cc = ccEvent_.load() >> 8;
            if (ccUsable(cc)) pendingCc_ = cc;
        }
        const int touched = lastTouched_.load(std::memory_order_acquire);
        if (touched >= 0 && pendingCc_ >= 0)
        {
            for (auto& m : ccMap_) if (m.load() == touched) m.store(kNoParam);   // one CC per control
            ccMap_[pendingCc_].store(touched, std::memory_order_release);
            learnArmed_.store(false);
            char b[96]; std::snprintf(b, sizeof b, "CC %d -> %s", pendingCc_, param(touched).name.c_str());
            pendingCc_ = -1;
            setLearnText(b);
        }
    }

    // ---- kits (0.18, worker thread) -------------------------------------------------------------
    // Folder: Content/Kits (or the path on the first line of Content/kits_path.txt). One file per kit:
    // "Bank 000/001 Name.json" (see tk_kit.h). Program Change n loads kit n+1 of the bank set by Bank Select.
    // A kit holds the sound of the 16 instruments (sample by file name, level, pitch, start / end, envelope, curves,
    // gain, pan, choke, mono); not the mixer state (Out, Mute, Solo).
    struct KitKey
    {
        const char* key; int (*fn)(int inst); int fx = -1;   // fx >= 0: an effect setting (0.30)
        int index(int inst) const { return fx >= 0 ? fxIdx(fx, inst) : fn(inst); }
    };
    static const KitKey* kitKeys(int& n)
    {
        static const KitKey base[] = {
            {"level",     [](int i) { return pidx(pLevel, i); }},    {"pitch",     [](int i) { return pidx(pPitch, i); }},
            {"start",     [](int i) { return pidx(pStart, i); }},    {"end",       [](int i) { return pidx(pEnd, i); }},
            {"attack",    [](int i) { return pidx(pAttack, i); }},   {"decay",     [](int i) { return pidx(pDecay, i); }},
            {"sus_level", [](int i) { return pidx(pSustain, i); }},  {"sus_time",  [](int i) { return kSusTime0 + i; }},
            {"release",   [](int i) { return pidx(pRelease, i); }},  {"reverse",   [](int i) { return pidx(pReverse, i); }},
            {"mode",      [](int i) { return pidx(pMode, i); }},     {"a_curve",   [](int i) { return cidx(cAttack, i); }},
            {"d_curve",   [](int i) { return cidx(cDecay, i); }},    {"r_curve",   [](int i) { return cidx(cRelease, i); }},
            {"gain",      [](int i) { return kGainBase + i; }},      {"pan",       [](int i) { return xidx(xPan, i); }},
            {"choke",     [](int i) { return xidx(xChoke, i); }},    {"mono",      [](int i) { return xidx(xMono, i); }},
            // 0.46: LFO Polarity / Offset
            {"l1pol", [](int i) { return kLfoPol0 + i; }}, {"l2pol", [](int i) { return kLfoPol0 + 16 + i; }}, {"l3pol", [](int i) { return kLfoPol0 + 32 + i; }},
            {"l1ofs", [](int i) { return kLfoOfs0 + i; }}, {"l2ofs", [](int i) { return kLfoOfs0 + 16 + i; }}, {"l3ofs", [](int i) { return kLfoOfs0 + 32 + i; }},
            {"color", [](int i) { return kPadColor0 + i; }} };   // 0.50
        constexpr int nb = (int)(sizeof base / sizeof base[0]);
        // 0.30: the effect settings, keyed by their parameter id without the instrument number ("fcut", "eq2gn", "l1spd")
        static char names[kNumFx][16];
        static KitKey all[nb + kNumFx];
        static const bool built = [] {
            for (int q = 0; q < nb; ++q) all[q] = base[q];
            for (int fs = 0; fs < kNumFx; ++fs)
            {
                char nm[16]; fxName(fs, names[fs], nm);
                all[nb + fs] = KitKey{names[fs], nullptr, fs};
            }
            return true;
        }();
        (void)built;
        n = nb + kNumFx; return all;
    }

    void setupKits()
    {
        std::string root = mpc::contentPath("Kits"), cfg;
        if (mpc::readTextFile(mpc::contentPath("kits_path.txt"), cfg))
        {
            size_t nl = cfg.find_first_of("\r\n"); if (nl != std::string::npos) cfg = cfg.substr(0, nl);
            while (!cfg.empty() && cfg.back() == ' ') cfg.pop_back();
            if (!cfg.empty()) root = cfg;
        }
        kitsDir_ = root;
        refreshKitNames((int)std::lround(get(kKitBank)));
        mpc::log("MPCtakt: kits in %s", root.c_str());
    }
    void refreshKitNames(int bank)
    {
        tk::bb::event(tk::bb::thWorker, "kit names of bank", bank);
        const std::string dir = bankDir(bank);
        std::string names[128];
        for (int k = 1; k <= 128; ++k) { std::string nm; if (!tk::findKitFile(dir, k, &nm).empty()) names[k - 1] = nm.empty() ? std::string("(kit)") : nm; }
        std::string bn; tk::findBankFolder(kitsDir_, bank, &bn);
        std::lock_guard<std::mutex> l(kitMx_);
        for (int k = 0; k < 128; ++k) kitNames_[k] = names[k];
        kitNamesBank_ = bank; kitNamesDirty_ = true; kitBankName_ = bn;
    }

    // ---- 0.32: renaming a kit / a bank with two knobs (the MPC has no text entry for plugins) -------------------
    // Name Pos moves the cursor, Name Chr changes the character under it; Rename Kit / Rename Bank give the name.
    void updateEditText()
    {
        std::string t = "Name:  ";
        const int pos = lastNamePos_ < 1 ? 1 : lastNamePos_;
        int last = (int)editName_.size(); while (last > 0 && editName_[(size_t)last - 1] == ' ') --last;
        last = std::max(last, pos);
        for (int i = 0; i < last; ++i)
        {
            const char c = editName_[(size_t)i];
            if (i + 1 == pos) { t += '['; t += c == ' ' ? '_' : c; t += ']'; } else t += c;
        }
        t += kbLower_ ? "      abc" : "      ABC";   // 0.49: the keyboard's case
        { std::lock_guard<std::mutex> l(kitMx_); editNameText_ = t; }
        editSeq_ = (editSeq_ + 1) % 100000; set(kEditName, (float)editSeq_); notifyHostParameterChanged(kEditName);
    }
    static int charIndex(char c) { for (int i = 0; i < kNumNameChars; ++i) if (kNameChars[i] == c) return i; return 0; }
    std::string trimmedName() const
    {
        std::string n = editName_;
        while (!n.empty() && n.back() == ' ') n.pop_back();
        while (!n.empty() && n.front() == ' ') n.erase(n.begin());
        return n;
    }
    void setRenameInfo(const char* msg)
    {
        { std::lock_guard<std::mutex> l(kitMx_); editNameText_ = msg; }
        editSeq_ = (editSeq_ + 1) % 100000; set(kEditName, (float)editSeq_); notifyHostParameterChanged(kEditName);
        renInfoUntil_ = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    }
    void updateRename()
    {
        if (stateLoaded_.load(std::memory_order_acquire) || !renBaseline_) { renBaseline_ = true; pushSync(psRenKit, psRenBank); pushSync(psKitSaveAs, psKitSaveAs); }
        const int bank = (int)std::lround(get(kKitBank)), prog = (int)std::lround(get(kKitProg));
        const int sel = (bank << 8) | prog;
        if (sel != renSel_)
        {   // another kit selected: its name becomes the name being edited, cursor at the start
            renSel_ = sel;
            std::string nm; tk::findKitFile(bankDir(bank), prog, &nm);
            if (nm.empty()) { char b[16]; std::snprintf(b, sizeof b, "Kit %03d", prog); nm = b; }
            editName_.assign((size_t)kNameLen, ' ');
            for (size_t i = 0; i < nm.size() && i < (size_t)kNameLen; ++i) editName_[i] = kNameChars[charIndex(nm[i])] == nm[i] ? nm[i] : '_';
            lastNamePos_ = -1;
            // 0.49: the cursor after the name (typing on the keyboard adds to it)
            const float endPos = (float)std::min((int)trimmedName().size() + 1, kNameLen);
            set(kNamePos, endPos); notifyHostParameterChanged(kNamePos);
        }
        const int pos = std::min(std::max((int)std::lround(get(kNamePos)), 1), kNameLen);
        const int chr = std::min(std::max((int)std::lround(get(kNameChr)), 0), kNumNameChars - 1);
        if (pos != lastNamePos_)
        {
            lastNamePos_ = pos;
            lastNameChr_ = charIndex(editName_[(size_t)pos - 1]);
            set(kNameChr, (float)lastNameChr_); notifyHostParameterChanged(kNameChr);
            updateEditText();
        }
        else if (chr != lastNameChr_)
        {
            lastNameChr_ = chr; editName_[(size_t)pos - 1] = kNameChars[chr];
            updateEditText();
        }
        else if (renInfoUntil_.time_since_epoch().count() != 0 && std::chrono::steady_clock::now() >= renInfoUntil_)
        { renInfoUntil_ = {}; updateEditText(); }
        // 0.49: the keyboard: a key acts when the finger leaves it (the key under the finger's first touch)
        readTouch(21, kbTouch_);
        if (!kbTouch_.down && kbWasDown_)
            kbKey(std::min(3, std::max(0, (int)((1.0f - kbTouch_.y0) * 4.0f))), std::min(11, std::max(0, (int)(kbTouch_.x0 * 12.0f))));
        kbWasDown_ = kbTouch_.down;
        if (took(psRenKit)) renameKit(bank, prog);
        if (took(psRenBank)) renameBank(bank);
        if (took(psKitSaveAs)) saveKitAs(bank, prog);
    }
    // 0.49: the KITS keyboard, 4 rows of 12 keys (= the picture drawn by make_skin.py). \b back, \1 clear, \2 / \3 cursor
    // left / right, \4 lower / upper case; the four last keys of the bottom row are one space bar.
    static constexpr const char* kKbRows[4] = {"1234567890-\b", "QWERTYUIOP_\1", "ASDFGHJKL.\2\3", "\4ZXCVBNM    "};
    void kbKey(int row, int col)
    {
        const char c = kKbRows[row][col];
        int pos = std::min(std::max(lastNamePos_ < 1 ? (int)std::lround(get(kNamePos)) : lastNamePos_, 1), kNameLen);
        if (c == '\b') { if (pos > 1) { editName_.erase((size_t)pos - 2, 1); editName_.push_back(' '); --pos; } }
        else if (c == '\1') { editName_.assign((size_t)kNameLen, ' '); pos = 1; }
        else if (c == '\2') pos = std::max(1, pos - 1);
        else if (c == '\3') pos = std::min(kNameLen, pos + 1);
        else if (c == '\4') kbLower_ = !kbLower_;
        else
        {
            const char w = (kbLower_ && c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
            editName_.insert((size_t)pos - 1, 1, w); editName_.resize((size_t)kNameLen);
            pos = std::min(kNameLen, pos + 1);
        }
        lastNamePos_ = pos; set(kNamePos, (float)pos); notifyHostParameterChanged(kNamePos);
        lastNameChr_ = charIndex(editName_[(size_t)pos - 1]); set(kNameChr, (float)lastNameChr_); notifyHostParameterChanged(kNameChr);
        updateEditText();
    }
  public:
    void kbKeyForTest(int row, int col) { kbKey(row, col); }
    std::string editNameForTest() const { return trimmedName(); }
    // 0.49: SAVE AS: the pads as a new kit, named as typed, in the first free slot of the bank from Kit Prog on
    KitState saveKitAs(int bank, int prog)
    {
        tk::bb::event(tk::bb::thWorker, "save kit as (bank*1000+prog)", bank * 1000 + prog);
        const std::string dir = bankDir(bank);
        int slot = -1;
        for (int t = 0; t < 128 && slot < 0; ++t) { const int p = (prog - 1 + t) % 128 + 1; if (tk::findKitFile(dir, p).empty()) slot = p; }
        if (slot < 0) { setRenameInfo("SAVE AS: the bank is full (128 kits)"); return ksWriteErr; }
        std::string nm = trimmedName();
        if (nm.empty()) { char b[16]; std::snprintf(b, sizeof b, "Kit %03d", slot); nm = b; }
        const KitState st = saveKit(bank, slot, &nm);
        if (st == ksSaved)
        {
            lastSel_ = (bank << 8) | slot; selPending_ = false;   // no Auto Load of what was just saved
            renSel_ = lastSel_;                                     // the name being edited stays
            set(kKitProg, (float)slot); notifyHostParameterChanged(kKitProg);
            char b[64]; std::snprintf(b, sizeof b, "saved as %03d %s", slot, nm.c_str()); setRenameInfo(b);
        }
        return st;
    }
  private:
  public:
    bool renameKit(int bank, int prog)
    {
        const std::string dir = bankDir(bank);
        const std::string file = tk::findKitFile(dir, prog);
        if (file.empty()) { setRenameInfo("no kit in this slot: Save Kit first"); return false; }
        const std::string name = tk::safeName(trimmedName());
        char f[96]; std::snprintf(f, sizeof f, "%03d %s.json", prog, name.c_str());
        std::string text;
        if (tk::readFile(dir + "/" + file, text))
        {   // the "name" inside the file too
            const size_t k = text.find("\"name\":");
            if (k != std::string::npos)
            {
                const size_t q0 = text.find('"', k + 7);
                size_t q1 = q0 == std::string::npos ? q0 : q0 + 1;
                while (q1 != std::string::npos && q1 < text.size() && text[q1] != '"') q1 += text[q1] == '\\' ? 2 : 1;
                if (q0 != std::string::npos && q1 < text.size()) text = text.substr(0, q0) + tk::jsonQuote(name) + text.substr(q1 + 1);
            }
            if (!tk::writeFile(dir + "/" + f, text)) { setRenameInfo("cannot write the kit"); return false; }
            if (std::string(f) != file) std::remove((dir + "/" + file).c_str());
        }
        else { setRenameInfo("cannot read the kit"); return false; }
        refreshKitNames(bank);
        set(kKitName, (float)(bank * 129 + prog)); notifyHostParameterChanged(kKitName); notifyHostParameterChanged(kKitProg);
        setRenameInfo("kit renamed");
        return true;
    }
    bool renameBank(int bank)
    {
        tk::makeDir(kitsDir_);
        const std::string cur = tk::findBankFolder(kitsDir_, bank);
        const std::string name = trimmedName();
        const std::string target = tk::bankFolder(bank) + (name.empty() ? std::string() : " " + tk::safeName(name));
        bool ok;
        if (cur.empty()) ok = tk::makeDir(kitsDir_ + "/" + target);
        else ok = cur == target || std::rename((kitsDir_ + "/" + cur).c_str(), (kitsDir_ + "/" + target).c_str()) == 0;
        if (!ok) { setRenameInfo("cannot rename the bank"); return false; }
        refreshKitNames(bank);
        notifyHostParameterChanged(kKitName); notifyHostParameterChanged(kKitBank);
        setRenameInfo("bank renamed");
        return true;
    }
  private:
    void setKitState(KitState st, int prog = 0) { kitStateProg_.store(prog); set(kKitState, (float)st); notifyHostParameterChanged(kKitState); }
    bool notifying() const { const int m = (int)std::lround(get(kSync)); return m == 1 || m == 3; }

    void processKits()
    {
        // diagnostics PC In / CC In / Last CC / Probes: their values stay 0 (nothing to save), the counts are in their
        // texts (formatValue), read by the MPC when page DIAG opens.

        const int bank = (int)std::lround(get(kKitBank)), prog = (int)std::lround(get(kKitProg));
        const float btnLoad = get(kKitLoad), btnSave = get(kKitSave);
        const auto now = std::chrono::steady_clock::now();
        if (bank != kitNamesBank_) refreshKitNames(bank);
        // A project / preset was just loaded: its values are the new reference, nothing is triggered by them.
        if (stateLoaded_.load(std::memory_order_acquire) || !kitBaseline_)
        {
            kitBaseline_ = true; lastBtn_[0] = btnLoad; lastBtn_[1] = btnSave; pushSync(psKitLoad, psKitSave); lastSel_ = (bank << 8) | prog; selPending_ = false;
            kitNameSel_ = lastSel_; kitNamesDirty_ = false;   // Kit Name is taken as loaded too
            return;
        }
        {   // Kit Name follows the selection (its text is the kit's name); written only when the selection or the list changed
            const int sel = (bank << 8) | prog;
            if (sel != kitNameSel_ || kitNamesDirty_)
            {
                kitNameSel_ = sel; kitNamesDirty_ = false;
                set(kKitName, (float)(bank * 129 + prog)); notifyHostParameterChanged(kKitName);
            }
        }
        const int pk = pendingKit_.exchange(-1, std::memory_order_acq_rel);
        if (pk >= 0 && (pk & (1 << 20)) && tk::findKitFile(bankDir((pk >> 8) & 0xFFF), pk & 0xFF).empty())
        { lastSel_ = (bank << 8) | prog; return; }   // 0.47: a bank key on KITS over an empty slot does nothing (a Program Change empties the kit)
        if (pk >= 0)
        {
            const int b = (pk >> 8) & 0xFFF, p = pk & 0xFF;
            set(kKitBank, (float)b); set(kKitProg, (float)p);
            if (notifying()) { notifyHostParameterChanged(kKitBank); notifyHostParameterChanged(kKitProg); }
            if (b != kitNamesBank_) refreshKitNames(b);
            lastSel_ = pk; selPending_ = false;
            loadKit(b, p);
            return;
        }
        // Load Kit / Save Kit: every change of the button counts (pressed or released, on / off): the MPC's toggle
        // buttons do not always take back a value the plugin resets, so a press is never lost (0.18.1).
        lastBtn_[0] = btnLoad; lastBtn_[1] = btnSave;
        if (took(psKitLoad))   // 0.32: Load Kit opens the bank's folder in the browser (BROWSE shows the kits; Load loads)
        {
            const std::string d = tk::findBankFolder(kitsDir_, bank).empty() ? kitsDir_ : bankDir(bank);
            tk::makeDir(kitsDir_);
            const std::string file = tk::findKitFile(bankDir(bank), prog);
            brwGo(d, file.empty() ? std::string() : bankDir(bank) + "/" + file);
            { std::lock_guard<std::mutex> l(brwMx_); brwInfo_ = "kits: choose one, Load = load the kit"; }
            brwShow(false);
        }
        if (took(psKitSave)) saveKit(bank, prog);
        // Auto Load: turning Kit Prog / Kit Bank loads that kit once the knob rests for 0.4 s
        const int sel = (bank << 8) | prog;
        if (sel != lastSel_) { lastSel_ = sel; selPending_ = true; selAt_ = now; }
        if (selPending_ && now - selAt_ >= std::chrono::milliseconds(400))
        {
            selPending_ = false;
            if (get(kAutoLoad) >= 0.5f) loadKit(bank, prog);
        }
    }

  public:
    // Load kit (bank, prog 1..128): samples are read first, then every setting and every sample of the 16 instruments
    // switch together. Voices already playing finish with their old sample (hot swap). Worker thread (or tests).
    // 0.53.4: a kit, a paste, GEN... change hundreds of settings at once (about 1300 for a kit). Told to the MPC one by
    // one (Sync = Automate), they froze it while playing (MPC Live III, 3.x: sound, pads and screen stopped; MPCtakt's
    // own calls had all returned). Inside such a change nothing is told one by one: one display update follows,
    // whatever Sync is (as Sync = Display, which did not freeze). Per thread: the host's own calls are not held back.
    static int& bulkDepth() { static thread_local int d = 0; return d; }
    bool bulkTouched_ = false;
    std::atomic<int> automates_{0}, displayUpdates_{0};   // for the tests
    struct Bulk
    {
        MPCtakt& p;
        explicit Bulk(MPCtakt& q) : p(q) { ++bulkDepth(); }
        ~Bulk() { if (--bulkDepth() == 0 && p.bulkTouched_) { p.bulkTouched_ = false; ++p.displayUpdates_; p.requestDisplayUpdate(); tk::bb::event(tk::bb::thWorker, "bulk change: one display update"); } }
    };
    void notifyHostParameterChanged(int i)   // hides mpc::Plugin's: every call in MPCtakt comes here
    {
        if (bulkDepth() > 0) { bulkTouched_ = true; return; }
        automates_.fetch_add(1, std::memory_order_relaxed);
        mpc::Plugin::notifyHostParameterChanged(i);
    }
    KitState loadKit(int bank, int prog)
    {
        Bulk bulk(*this);
        tk::bb::event(tk::bb::thWorker, "load kit (bank*1000+prog)", bank * 1000 + prog);
        const std::string dir = bankDir(bank);
        const std::string file = tk::findKitFile(dir, prog);
        if (file.empty()) { clearKit(); setKitState(ksEmpty, prog); return ksEmpty; }   // 0.22: an empty slot = empty instruments
        std::string text; tk::Json j;
        if (!tk::readFile(dir + "/" + file, text) || !tk::JsonReader(text).parse(j) || j.t != tk::Json::T::Obj)
        { mpc::log("MPCtakt: kit %s: not a kit file", file.c_str()); setKitState(ksBadFile, prog); return ksBadFile; }
        const tk::Json* ins = j.get("instruments");
        if (!ins || ins->t != tk::Json::T::Arr) { setKitState(ksBadFile, prog); return ksBadFile; }
        applyKitFx(j);
        return applyKit(ins, file, prog);
    }
    // 0.36: the shared effects saved with a kit (by parameter id); with Kit FX Off they stay as they are. The running
    // tails are not cleared: the delay glides to its new time, the reverb rings on with its new size.
    static const std::vector<int>& kitFxParams()
    {
        static const std::vector<int> v = { kDlyTime, kDlyFb, kDlyPing, kDlyWidth, kDlyHp, kDlyLp, kDlyLevel, kRevSize, kRevPre, kRevDamp, kRevHp,
                                            kRevLp, kRevLevel, kChoDepth, kChoSpeed, kChoWidth, kChoLevel, kDlyToRev, kChoToRev, kDlySync, kDlyMs, kRevType, kRevSync,
                                            kDlyPre, kRevFreeze, kChoHp, kChoLp, kChoSync, kChoFlanger, kChoMode, kChoRich };   // 0.57
        static const std::vector<int> all = [] { std::vector<int> a = v; for (int i = kSc0; i < kDuck0 + 16; ++i) a.push_back(i); return a; }();   // 0.38: sidechains and Duck
        return all;
    }
    void applyKitFx(const tk::Json& root)
    {
        if (get(kKitFx) < 0.5f) return;
        const tk::Json* fx = root.get("effects");
        if (!fx || fx->t != tk::Json::T::Obj) return;
        const bool notify = notifying();
        for (int idx : kitFxParams())
        {
            const tk::Json* v = fx->get(param(idx).id.c_str());
            if (!v || v->t != tk::Json::T::Num) continue;
            setPlain(idx, (float)v->n);
            if (notify) notifyHostParameterChanged(idx);
        }
        // 0.41: one Dly Time knob. A kit in Sync takes its note value from Dly Div (older kits and genkits write only that)
        if (get(kDlySync) >= 0.5f && fx->get("dlytime"))
        {
            const int d = (int)std::lround(get(kDlyTime));
            if (dlyDivOf(get(kDlyMs)) != d) { setPlain(kDlyMs, dlyMsOfDiv(d)); if (notify) notifyHostParameterChanged(kDlyMs); }
        }
    }
    // the 16 instruments of a kit (kit file or imported MPC program): samples read first, then all switched (0.27)
    KitState applyKit(const tk::Json* ins, const std::string& file, int prog)
    {
        bool missing = false;
        int  want[kInst]; Sample* fresh[kInst] = {};
        for (int i = 0; i < kInst; ++i)
        {
            want[i] = (int)std::lround(get(pidx(pSample, i)));
            if (i >= (int)ins->a.size() || ins->a[(size_t)i].t != tk::Json::T::Obj) continue;
            const tk::Json& o = ins->a[(size_t)i];
            if (const tk::Json* sj = o.get("sample"))
            {
                if (sj->t == tk::Json::T::Str && !sj->s.empty())
                {
                    want[i] = sampleIndexOf(sj->s);
                    if (want[i] == 0) { missing = true; mpc::log("MPCtakt: kit %s: sample %s not found", file.c_str(), sj->s.c_str()); }
                }
                else want[i] = 0;
            }
            if (want[i] != loadedIdx_[i] && want[i] > 0) fresh[i] = loadFile(files_[(size_t)want[i] - 1]);
        }
        // switch: settings, then the samples (the loader sees indices already published and leaves them)
        const bool notify = notifying();
        int nk = 0; const KitKey* keys = kitKeys(nk);
        for (int i = 0; i < kInst && i < (int)ins->a.size(); ++i)
        {
            const tk::Json& o = ins->a[(size_t)i];
            if (o.t != tk::Json::T::Obj) continue;
            for (int q = 0; q < nk; ++q)
            {
                const tk::Json* v = o.get(keys[q].key);
                if (!v) continue;
                const int idx = keys[q].index(i);
                float x;
                if (v->t == tk::Json::T::Num) x = (float)v->n;
                else if (v->t == tk::Json::T::Bool) x = v->b ? 1.0f : 0.0f;
                else if (v->t == tk::Json::T::Str && std::strcmp(keys[q].key, "mode") == 0) x = tk::lower(v->s) == "gate" ? 1.0f : 0.0f;
                else if (v->t == tk::Json::T::Str && std::strcmp(keys[q].key, "sus_time") == 0) x = kSusInf;   // "inf"
                else continue;
                if (idx == kSusTime0 + i && x < 0.0f) x = kSusInf;
                setPlain(idx, x);
                if (notify) notifyHostParameterChanged(idx);
            }
            lastRev_[i] = get(pidx(pReverse, i)) >= 0.5f;   // a kit's Start / End are already in playing order
        }
        for (int i = 0; i < kInst; ++i)
        {
            if (want[i] == (int)std::lround(get(pidx(pSample, i))) && want[i] == loadedIdx_[i]) continue;
            set(pidx(pSample, i), (float)want[i]);
            if (notify) notifyHostParameterChanged(pidx(pSample, i));
            if (want[i] == loadedIdx_[i]) continue;
            tk::bb::event(tk::bb::thWorker, "kit: new sample on pad", i + 1);
            Sample* old = published_[i].exchange(fresh[i], std::memory_order_acq_rel);
            lenFrames_[i].store(fresh[i] ? fresh[i]->frames : 0);
            loadedIdx_[i] = want[i]; fresh[i] = nullptr;
            if (old) retired_.push_back({old, std::chrono::steady_clock::now()});
        }
        for (Sample* f : fresh) delete f;
        const KitState st = missing ? ksMissing : ksLoaded;
        setKitState(st, prog);
        return st;
    }

    // ---- MPC drum program import (0.27) ---------------------------------------------------------
    // The 16 pads of bank A of a .xpm become the 16 instruments (sample, tune, level, pan, start / end, reverse,
    // one shot / gate, mono, mute group -> choke). Envelopes and filters of the MPC program are not read. The samples
    // are looked for next to the .xpm, in "<program>_[ProgramData]", in any "*_[ProjectData]" folder next to it or one
    // level up, then in MPCtakt's samples folder. Save Kit then keeps the result as an MPCtakt kit.
    std::string findProgramSample(const std::string& xpm, const std::string& file)
    {
        if (file.empty()) return "";
        const std::string dir = tk::lower(xpm).size() && xpm.find('/') != std::string::npos ? xpm.substr(0, xpm.find_last_of('/')) : std::string(".");
        std::string base = xpm.substr(xpm.find_last_of('/') + 1); base = tk::stripExt(base);
        std::vector<std::string> dirs = { dir, dir + "/" + base + "_[ProgramData]" };
        for (const std::string& d : { dir, parentOf(dir) })
            for (const std::string& n : tk::listDir(d))
                if (n.size() > 14 && n.substr(n.size() - 14) == "_[ProjectData]") dirs.push_back(d + "/" + n);
        dirs.push_back(samplesDir_);
        for (const std::string& d : dirs)
        {
            const std::string p = d + "/" + file;
            if (FILE* f = std::fopen(p.c_str(), "rb")) { std::fclose(f); return p; }
        }
        return "";
    }
    KitState importXpm(const std::string& path, int* found = nullptr, int* total = nullptr)
    {
        Bulk bulk(*this);
        std::vector<tk::XpmPad> pads; std::string name;
        if (!tk::readXpm(path, pads, name, 0)) { mpc::log("MPCtakt: %s is not a readable MPC program", path.c_str()); return ksBadFile; }
        tk::Json kit; kit.t = tk::Json::T::Arr;
        int nf = 0, nt = 0, nk = 0; const KitKey* keys = kitKeys(nk);
        for (const tk::XpmPad& p : pads)
        {
            tk::Json o; o.t = tk::Json::T::Obj;
            // every kit setting at its default first (envelopes, curves... are not read from the program)
            for (int q = 0; q < nk; ++q) { tk::Json x; x.t = tk::Json::T::Num; x.n = param(keys[q].index(0)).def; o.o.emplace_back(keys[q].key, x); }
            auto num = [&](const char* k, double v) {
                for (auto& kv : o.o) if (kv.first == k) { kv.second.n = v; return; }
                tk::Json x; x.t = tk::Json::T::Num; x.n = v; o.o.emplace_back(k, x); };
            auto str = [&](const char* k, const std::string& v) { tk::Json x; x.t = tk::Json::T::Str; x.s = v; o.o.emplace_back(k, x); };
            std::string full;
            if (!p.file.empty()) { ++nt; full = findProgramSample(path, p.file); if (!full.empty()) ++nf; else mpc::log("MPCtakt: %s: sample %s not found", path.c_str(), p.file.c_str()); }
            str("sample", full);
            num("pitch", std::max(-24.0, std::min(24.0, p.semis)));
            num("gain", std::max(-24.0, std::min(24.0, p.gainDb)));
            num("pan", std::max(-1.0, std::min(1.0, p.pan)));
            double a = 0.0, b = 1.0;
            if (!full.empty() && (p.start > 0 || p.end > 0))
            {
                dsp::WavData w;
                if (tk::loadAudio(full, w, 600.0) && w.numFrames() > 1)
                {
                    const double F = (double)w.numFrames();
                    a = std::min(1.0, (double)p.start / F);
                    b = p.end > 0 ? std::min(1.0, (double)p.end / F) : 1.0;
                }
            }
            if (p.reverse) std::swap(a, b);   // MPCtakt: Start is where playing begins
            num("start", a); num("end", b);
            num("reverse", p.reverse ? 1.0 : 0.0);
            num("mode", p.oneShot ? 0.0 : 1.0);
            num("mono", p.mono ? 1.0 : 0.0);
            num("choke", (double)std::max(0, std::min((int)param(xidx(xChoke, 0)).max, p.choke)));
            kit.a.push_back(o);
        }
        if (found) *found = nf;
        if (total) *total = nt;
        mpc::log("MPCtakt: program %s imported: %d of %d samples found", name.c_str(), nf, nt);
        const KitState st = applyKit(&kit, path, 0);
        if (st == ksLoaded && nf < nt) { setKitState(ksMissing, 0); return ksMissing; }
        return st;
    }

    // An empty kit slot (0.22): every instrument without sample, every kit setting back to its default. Notes playing
    // finish with their old sample.
    void clearKit()
    {
        Bulk bulk(*this);
        tk::bb::event(tk::bb::thWorker, "clear kit");
        const bool notify = notifying();
        int nk = 0; const KitKey* keys = kitKeys(nk);
        for (int i = 0; i < kInst; ++i)
        {
            for (int q = 0; q < nk; ++q) { const int idx = keys[q].index(i); set(idx, param(idx).def); if (notify) notifyHostParameterChanged(idx); }
            lastRev_[i] = false;
            set(pidx(pSample, i), 0.0f); if (notify) notifyHostParameterChanged(pidx(pSample, i));
            Sample* old = published_[i].exchange(nullptr, std::memory_order_acq_rel);
            lenFrames_[i].store(0); loadedIdx_[i] = 0;
            if (old) retired_.push_back({old, std::chrono::steady_clock::now()});
        }
    }

    // Save the 16 instruments as kit (bank, prog): overwrites the kit in that slot (its old file is kept as .bak),
    // or creates "NNN Kit NNN.json".
    // 0.32: the samples of a kit file, pad by pad (full paths, "" when none / not found)
    std::vector<std::string> kitSamples(const std::string& path)
    {
        std::vector<std::string> out;
        std::string text; tk::Json j;
        if (!tk::readFile(path, text) || !tk::JsonReader(text).parse(j) || j.t != tk::Json::T::Obj) return out;
        const tk::Json* ins = j.get("instruments");
        if (!ins || ins->t != tk::Json::T::Arr) return out;
        for (const tk::Json& o : ins->a)
        {
            std::string f = o.t == tk::Json::T::Obj ? o.str("sample") : std::string();
            if (!f.empty() && f[0] != '/') f = samplesDir_ + "/" + f;
            out.push_back(f);
        }
        return out;
    }
    KitState loadKitFile(const std::string& path)
    {
        Bulk bulk(*this);   // 0.53.4
        std::string text; tk::Json j;
        if (!tk::readFile(path, text) || !tk::JsonReader(text).parse(j) || j.t != tk::Json::T::Obj) { setKitState(ksBadFile, 0); return ksBadFile; }
        const tk::Json* ins = j.get("instruments");
        if (!ins || ins->t != tk::Json::T::Arr) { setKitState(ksBadFile, 0); return ksBadFile; }
        applyKitFx(j);
        // 0.48: a kit loaded from a file (BROWSE, drop folder) comes into the current slot: Kit Bank / Kit Prog stay where
        // they are, so Save Kit stores it there (0.37..0.47 jumped to the kit's own slot)
        const int p = 0;
        return applyKit(ins, baseName(path), p);
    }
    // worker: the kit preview plays its pads' samples one after the other (0.35 s apart)
    void stepKitPreview(std::chrono::steady_clock::time_point now)
    {
        if (kitPrev_.empty() || now < kitPrevAt_) return;
        if (kitPrevStep_ >= kitPrev_.size()) { kitPrev_.clear(); return; }
        const std::string f = kitPrev_[kitPrevStep_++];
        kitPrevAt_ = now + std::chrono::milliseconds(350);
        if (Sample* s = loadFile(f, 2.0, nullptr))
        {
            s->refs.fetch_add(1);
            retired_.push_back({s, now});
            if (Sample* old = prevNew_.exchange(s)) old->refs.fetch_sub(1);
        }
    }
    // 0.32: the folder of a bank (renamed or not)
    std::string bankDir(int bank) const
    {
        const std::string f = tk::findBankFolder(kitsDir_, bank);
        return kitsDir_ + "/" + (f.empty() ? tk::bankFolder(bank) : f);
    }
    KitState saveKit(int bank, int prog, const std::string* newName = nullptr)   // 0.49: newName: SAVE AS into an empty slot
    {
        tk::bb::event(tk::bb::thWorker, "save kit (bank*1000+prog)", bank * 1000 + prog);
        tk::makeDir(kitsDir_);
        const std::string dir = bankDir(bank);
        if (!tk::makeDir(dir)) { setKitState(ksNoFolder, prog); return ksNoFolder; }
        std::string name;
        std::string file = newName ? std::string() : tk::findKitFile(dir, prog, &name);
        if (file.empty()) { char b[32]; std::snprintf(b, sizeof b, "Kit %03d", prog); name = newName ? *newName : std::string(b); char f[96]; std::snprintf(f, sizeof f, "%03d %s.json", prog, name.c_str()); file = f; }
        else { std::string old; if (tk::readFile(dir + "/" + file, old)) tk::writeFile(dir + "/" + file + ".bak", old); }
        int nk = 0; const KitKey* keys = kitKeys(nk);
        std::string t = "{\n  \"format\": \"MPCtakt kit\",\n  \"version\": 1,\n  \"name\": " + tk::jsonQuote(name) + ",\n  \"instruments\": [\n";
        for (int i = 0; i < kInst; ++i)
        {
            const int k = (int)std::lround(get(pidx(pSample, i)));
            std::string sf = k >= 1 && k <= (int)files_.size() ? files_[(size_t)k - 1] : std::string();
            if (!samplesDir_.empty() && sf.size() > samplesDir_.size() + 1 && sf.compare(0, samplesDir_.size() + 1, samplesDir_ + "/") == 0)
                sf = sf.substr(samplesDir_.size() + 1);   // 0.39: inside the samples folder: relative (works from any drive)
            t += "    { \"sample\": " + tk::jsonQuote(sf);
            for (int q = 0; q < nk; ++q)
            {
                const int idx = keys[q].index(i);
                const float v = get(idx);
                t += ", \"" + std::string(keys[q].key) + "\": ";
                if (idx == pidx(pMode, i)) t += v >= 0.5f ? "\"Gate\"" : "\"One Shot\"";
                else if (idx == pidx(pReverse, i) || idx == xidx(xMono, i)) t += v >= 0.5f ? "true" : "false";
                else if (idx == kSusTime0 + i && v >= kSusInf - 0.5f) t += "\"inf\"";
                else t += tk::jsonNum(v);
            }
            t += i + 1 < kInst ? " },\n" : " }\n";
        }
        t += "  ],\n  \"effects\": {";   // 0.36
        if (get(kDlySync) >= 0.5f) setPlain(kDlyTime, (float)dlyDivOf(get(kDlyMs)));   // 0.41: Dly Div follows the knob
        { bool first = true; for (int idx : kitFxParams()) { t += (first ? " \"" : ", \"") + param(idx).id + "\": " + tk::jsonNum(get(idx)); first = false; } }
        t += " }\n}\n";
        if (!tk::writeFile(dir + "/" + file, t)) { setKitState(ksWriteErr, prog); return ksWriteErr; }
        refreshKitNames(bank);
        if (notifying()) notifyHostParameterChanged(kKitProg);
        setKitState(ksSaved, prog);
        return ksSaved;
    }
    const std::string& kitsDir() const { return kitsDir_; }
    static double bpmFromNameForTest(const std::string& n) { return bpmFromName(n); }
    const float* busForTest(int b) const { return busL_[b]; }
    unsigned scQueuedForTest() const { return scQWrite_.load(); }
    std::string scCcUseForTest(int g, int ch, int num) const { return scCcUse(g, ch, num); }
    tk::sim::Library& simLibForTest() { return lib_; }   // 0.44
    int simListForTest(int pad) const { return (int)simPad_[pad].list.size(); }
    std::string simPathForTest(int pad, int k) const { return k >= 0 && k < (int)simPad_[pad].list.size() ? simPad_[pad].list[(size_t)k].path : std::string(); }
    int simClsForTest(int pad, int k) const { return k < 0 ? simPad_[pad].refCls : k < (int)simPad_[pad].list.size() ? simPad_[pad].list[(size_t)k].cls : -1; }
    int simPosForTest(int pad) const { return simPad_[pad].pos; }
    void simStepForTest(int st) { std::lock_guard<std::mutex> l(stateMutex_); simStep_ = st; for (auto& sp : simPad_) { sp.limit = st; sp.key = 0; } }   // 0.53
    bool simMoreForTest(int pad) const { return simPad_[pad].more; }
    void simGrowForTest(int pad, int upTo) { std::lock_guard<std::mutex> l(stateMutex_); simGrow(pad, upTo); }
    void simRefreshForTest(int pad) { std::lock_guard<std::mutex> l(stateMutex_); simRefresh(pad, false); }
    std::string padPathForTest(int pad) { return padPath(pad); }
    void loadFileForTest(int pad, const std::string& path)
    {
        const int k = addSamplePath(path); if (k <= 0) return;
        set(gSamples, (float)files_.size()); set(pidx(pSample, pad), (float)k); notifyHostParameterChanged(pidx(pSample, pad));
    }
    std::string sampleFileForTest(int pad) const
    {
        std::lock_guard<std::mutex> l(const_cast<std::mutex&>(filesMx_));
        const int k = (int)std::lround(get(pidx(pSample, pad)));
        return (k >= 1 && k <= (int)files_.size()) ? files_[(size_t)k - 1] : std::string();
    }
    void browseForTest(const std::string& d) { std::lock_guard<std::mutex> l(stateMutex_); brwRead(d); brwShow(true); }
    void setKitsDirForTest(const std::string& d) { std::lock_guard<std::mutex> l(stateMutex_); kitsDir_ = d; kitNamesBank_ = -1; }
  private:

    // ---- worker thread: loads samples, frees retired ones, optional display refresh -----------
    void workerLoop()
    {
        tInternal() = true;
        for (int& v : loadedIdx_) v = -1;
        setupKits();
        auto lastRefresh = std::chrono::steady_clock::now();
        auto lastDisplay = lastRefresh;
        float lastProxy[kSyncCount];
        for (int j = 0; j < kSyncCount; ++j) lastProxy[j] = getNormalised(proxyIdx(j));
        bool displayPending = false;
        while (running_.load())
        {
            tk::bb::enter(tk::bb::thWorker); tk::bb::phase(tk::bb::thWorker, "samples");   // 0.53.3
            for (int i = 0; i < kInst; ++i)
            {
                const int want = (int)std::lround(get(pidx(pSample, i)));
                if (want != loadedIdx_[i])
                {
                    loadedIdx_[i] = want;
                    Sample* s = (want > 0 && want <= (int)files_.size()) ? loadFile(files_[(size_t)want - 1]) : nullptr;
                    Sample* old = published_[i].exchange(s, std::memory_order_acq_rel);
                    lenFrames_[i].store(s ? s->frames : 0);
                    if (old) retired_.push_back({old, std::chrono::steady_clock::now()});
                }
            }
            initialLoadDone_.store(true);
            const auto now = std::chrono::steady_clock::now();
            for (size_t k = 0; k < retired_.size();)
            {
                const bool old = now - retired_[k].second > std::chrono::seconds(2);
                if (old && retired_[k].first->refs.load() == 0) { if (retired_[k].first == peakSample_) peakSample_ = nullptr; if (retired_[k].first == pwSample_) pwSample_ = nullptr; if (retired_[k].first == peSample_) peSample_ = nullptr; if (retired_[k].first == graphSample_) graphSample_ = reinterpret_cast<const Sample*>(1); if (retired_[k].first == waveSample_) waveSample_ = reinterpret_cast<const Sample*>(1); delete retired_[k].first; retired_.erase(retired_.begin() + (long)k); }
                else ++k;
            }
            if (now.time_since_epoch().count() >= quietUntil_.load())   // not just after a state save (see quietFor)
            {
                std::lock_guard<std::mutex> lock(stateMutex_);   // never during a state load (see lockForStateLoad)
                tk::bb::phase(tk::bb::thWorker, "kits"); processKits();
                tk::bb::phase(tk::bb::thWorker, "learn"); processLearn();
                tk::bb::phase(tk::bb::thWorker, "midi out"); processMidiOut(now);
                tk::bb::phase(tk::bb::thWorker, "browser"); processBrowser(now);
                tk::bb::phase(tk::bb::thWorker, "similar"); processSimilar(now);
                {   // the instrument's name on WAVE / VOL ENV (0.23)
                    const int ci = std::min(std::max(curInst_.load(), 0), kInst - 1);
                    const int key = ci * 1000 + (int)std::lround(get(pidx(pSample, ci)));
                    if (key != instNameKey_ && !stateLoaded_.load())
                    {
                        instNameKey_ = key; instNameSeq_ = (instNameSeq_ + 1) % 100000;
                        set(kInstName, (float)instNameSeq_); notifyHostParameterChanged(kInstName);
                        notifyHostParameterChanged(kCurInst);   // 0.26: its text shows the sample's name (or "-")
                    }
                }
                tk::bb::phase(tk::bb::thWorker, "editor"); syncEditor(now, lastRefresh, lastDisplay, lastProxy, displayPending);
                tk::bb::phase(tk::bb::thWorker, "views"); syncViews(now);           // 0.54
                if (qlAny_.exchange(false, std::memory_order_acq_rel))               // 0.57: Q-Link steps told to the MPC
                    for (int i = 0; i < kNumParams; ++i) if (qlPending_[(size_t)i].exchange(0, std::memory_order_acq_rel)) queueNotify(i);
                tk::bb::phase(tk::bb::thWorker, "spectrum"); updateSpectrum(now);   // 0.54
                tk::bb::phase(tk::bb::thWorker, "follow log"); followDrain(now);   // 0.53.2 diagnostic
                tk::bb::phase(tk::bb::thWorker, "wave"); updateWave(now);
                tk::bb::phase(tk::bb::thWorker, "fx display"); updateFxDisplay(now);
                tk::bb::phase(tk::bb::thWorker, "live"); updateLive038(now);
                tk::bb::phase(tk::bb::thWorker, "gen"); updateGen(now);
                tk::bb::phase(tk::bb::thWorker, "colours"); updateHues(now);
                tk::bb::phase(tk::bb::thWorker, "oxi"); processOxi(now);   // 0.51
#ifndef MPCTAKT_NO_ENTRY
                if (!surveyDone_ && now - startedAt_ > std::chrono::seconds(8))   // 0.50.1: the MIDI ports, once, in Content/midiports.txt
                {   // 0.50.2: in a thread of its own, with a fresh ALSA handle: nothing here waits for it
                    surveyDone_ = true;
                    tk::writeFile(mpc::contentPath("midiports.txt"), "survey started\n");
                    surveyThread_ = std::thread([] {
                        tk::AlsaMidiOut probe;
                        const std::string rep = probe.survey("OXI");
                        tk::writeFile(mpc::contentPath("midiports.txt"), rep);
                        mpc::log("MPCtakt: MIDI ports surveyed (Content/midiports.txt)");
                    });
                }
#endif
                tk::bb::phase(tk::bb::thWorker, "rename"); updateRename();
                tk::bb::phase(tk::bb::thWorker, "stretch"); updateStretch(now);
                tk::bb::phase(tk::bb::thWorker, "notify host"); drainNotify();
            }
            tk::bb::leave(tk::bb::thWorker);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }

    // "03 Clap" -> "Clap" (file names often start with their number)
    static std::string stripNumber(const std::string& n)
    {
        size_t i = 0; while (i < n.size() && std::isdigit((unsigned char)n[i])) ++i;
        while (i < n.size() && (n[i] == ' ' || n[i] == '_' || n[i] == '-')) ++i;
        return i < n.size() ? n.substr(i) : n;
    }

    // Keeps the EDIT page proxies and the real parameters of the current instrument identical.
    // Runs on the worker thread only (never on the audio thread); the audio thread only posts pendingPad_.
    void syncEditor(std::chrono::steady_clock::time_point now, std::chrono::steady_clock::time_point& lastTimer,
                    std::chrono::steady_clock::time_point& lastDisplay, float* lastProxy, bool& displayPending)
    {
        const int mode = (int)std::lround(get(kSync));      // 0 Off, 1 Automate, 2 Display, 3 Both, 4 Timer
        if (stateLoaded_.exchange(false, std::memory_order_acq_rel))
        {
            // A state was just loaded: every value (instruments, EDIT mirrors, Cur Inst) is already consistent.
            // Take it as the new reference and copy nothing, so the load can never be overwritten.
            const int c = std::min(std::max((int)std::lround(get(kCurInst)) - 1, 0), kInst - 1);
            curInst_.store(c);
            for (int j = 0; j < kSyncCount; ++j) lastProxy[j] = getNormalised(proxyIdx(j));
            pendingPad_.store(-1, std::memory_order_release);
            for (int k = 0; k < kInst; ++k) lastRev_[k] = get(pidx(pReverse, k)) >= 0.5f;
            for (int t = 0; t < kTouchPads; ++t) { touchArmed_[t] = false; touch_[t] = Touch(); }
            waveFromLoad_ = true;
            return;
        }
        // Reverse turned on or off: swap Start and End, so that Start stays the point where playing begins
        // (the S handle moves to the right when the sample plays backwards).
        for (int k = 0; k < kInst; ++k)
        {
            const bool r = get(pidx(pReverse, k)) >= 0.5f;
            if (r == lastRev_[k]) continue;
            lastRev_[k] = r;
            const float a = getNormalised(pidx(pStart, k)), b = getNormalised(pidx(pEnd, k));
            if ((r && a < b) || (!r && a > b)) { setNormalised(pidx(pStart, k), b); setNormalised(pidx(pEnd, k), a); }
        }
        int ci = curInst_.load();
        bool switched = false, realChanged = false;

        // Does the EDIT page follow the pads / the sequencer right now?
        //   Follow: 0 Always, 1 only while the transport is stopped, 2 Locked (only the Cur Inst knob changes it).
        //   After you touch an EDIT knob it also stays put for "Hold (s)" seconds, so a running sequence
        //   cannot pull the page away from what you are editing.
        const int follow = (int)std::lround(get(kFollow));
        const bool held = now < holdUntil_;
        const int raw = pendingPad_.exchange(-1, std::memory_order_acq_rel);
        const int pad = raw < 0 ? -1 : (raw & 0xFF);
        const int why = raw < 0 ? 0 : ((raw >> 12) & 0xF);
        const bool padIsLive = raw >= 0 && (raw & kLiveBit) != 0;
        const bool stopped = !playing_.load(std::memory_order_relaxed);
        // Pads: follow only notes the host flagged as played live. If the host never flags any note (flag not
        // supported), behave like Stopped so the page still follows the pads while the transport is stopped.
        const bool selectNote = raw >= 0 && (raw & kSelBit) != 0;
        // Pads: follow every note while stopped; while playing only the notes that look played by hand
        // (VST realtime flag, or block offset 0 when pads were seen to arrive at offset 0, or pad pressure).
        // 0.26: with the transport stopped every note is a pad (or a keyboard): followed at once, even during Hold
        // (Hold is there to keep a running sequence from pulling the page away), unless Follow is Locked.
        const bool mayFollow = selectNote || (stopped && raw >= 0 && follow != 2) ||
                               (!held && (follow == 0 || (follow == 1 && stopped) || (follow == 3 && (stopped || padIsLive))));
        {   // diagnostics: written only when they change, so that a loaded state is left alone
            const int vals[9] = { (int)(liveSeen_.load(std::memory_order_relaxed) % 10000), (int)(seqSeen_.load(std::memory_order_relaxed) % 10000),
                                  (int)(playZero_ % 10000), (int)(playOther_ % 10000), (int)(pressCnt_ % 10000), (int)(onTickCnt_ % 10000),
                                  tickDist_, (int)(offZero_ % 10000), (int)(offOther_ % 10000) };
            const int ids[9] = { kLiveCnt, kSeqCnt, kPlayZero, kPlayOther, kPressCnt, kOnTick, kTickDist, kOffZero, kOffOther };
            for (int q = 0; q < 9; ++q) if (vals[q] != diagLast_[q]) { diagLast_[q] = vals[q]; set(ids[q], (float)vals[q]); }
        }
        {   // let the DIAG page refresh by itself (Sync Automate / Both), 4 times a second at most
            const uint32_t sig = liveSeen_.load() + seqSeen_.load() * 7u + playZero_ * 13u + playOther_ * 17u + pressCnt_ * 19u + onTickCnt_ * 23u + (uint32_t)tickDist_ * 29u + offZero_ * 31u + offOther_ * 37u;
            if (sig != diagSig_ && (mode == 1 || mode == 3) && now - lastDiag_ > std::chrono::milliseconds(250))
            {
                diagSig_ = sig; lastDiag_ = now;
                for (int q : {kLiveCnt, kSeqCnt, kPlayZero, kPlayOther, kPressCnt, kOnTick, kLastWhy, kTickDist, kOffZero, kOffOther}) notifyHostParameterChanged(q);
            }
        }
        const auto holdFor = std::chrono::milliseconds(1000 * (int)std::lround(get(kHold)));
        if (pad >= 0 && pad != ci && !mayFollow)   // 0.54 diagnostic: a pad seen but not followed, and why
            followLine(std::string(stopped ? "[stopped] " : "") + "--- pad " + std::to_string(pad + 1) + " NOT followed (Cur Pad " + std::to_string(ci + 1) + "), Follow "
                       + std::to_string(follow) + (held ? ", Hold running" : "") + (padIsLive ? ", live" : ", not live") + ", why " + std::to_string(why));
        if (pad >= 0 && pad != ci && mayFollow)
        {
            followLine(std::string(stopped ? "[stopped] " : "") + ">>> SELECTED pad " + std::to_string(pad + 1) + " (was " + std::to_string(ci + 1) + "), why " + std::to_string(why) + (selectNote ? " sel-note" : "") + (held ? " held" : ""));
            ci = pad; switched = true; set(kCurInst, (float)(ci + 1)); set(kLastWhy, (float)(follow == 0 && !selectNote ? kWhyAlways : (why ? why : kWhyStopped)));
        }
        else
        {
            const int user = (int)std::lround(get(kCurInst)) - 1;
            if (user >= 0 && user < kInst && user != ci) { ci = user; switched = true; holdUntil_ = now + holdFor; set(kLastWhy, (float)kWhyCur); }
        }
        if (switched)
        {
            curInst_.store(ci);
            for (int j = 0; j < kSyncCount; ++j)
            {
                const float v = getNormalised(realIdx(j, ci));
                setNormalised(proxyIdx(j), v); lastProxy[j] = v;
            }
        }
        else
        {
            for (int j = 0; j < kSyncCount; ++j)
            {
                const float proxy = getNormalised(proxyIdx(j));
                const float real  = getNormalised(realIdx(j, ci));
                if (stateLoaded_.load(std::memory_order_acquire)) return;   // a load arrived during this pass
                if (proxy != lastProxy[j])      { setNormalised(realIdx(j, ci), proxy); lastProxy[j] = proxy; holdUntil_ = now + holdFor; }   // user turned a Q-Link on EDIT
                else if (real != lastProxy[j])  { setNormalised(proxyIdx(j), real);     lastProxy[j] = real; realChanged = true; } // changed elsewhere
            }
        }

        if ((switched || realChanged) && (mode == 1 || mode == 3))
        {
            notifyHostParameterChanged(kCurInst);
            for (int j = 0; j < kSyncCount; ++j) notifyHostParameterChanged(proxyIdx(j));
        }
        if ((switched || realChanged) && (mode == 2 || mode == 3)) displayPending = true;
        if (displayPending && now - lastDisplay > std::chrono::milliseconds(120))
        { requestDisplayUpdate(); lastDisplay = now; displayPending = false; }
        if (mode == 4 && now - lastTimer > std::chrono::milliseconds(500)) { requestDisplayUpdate(); lastTimer = now; }
    }

    // ---- page WAVE (worker thread) ------------------------------------------------------------
    // ---- pages WAVE and VOL ENV (worker thread, under stateMutex_) -----------------------------
    //
    // Both pictures read from left to right in playing order: with Reverse, WAVE shows the file mirrored, so S is on the
    // left as on VOL ENV.
    // WAVE: x = playing time of the (mirrored if Reverse) file at the instrument's Pitch: Pitch up squeezes the waveform,
    //       Pitch down stretches it (0.17). The played region in red, the volume envelope in amber (the same curve as on
    //       VOL ENV, release included). Handles S / E on one row below the picture.
    // VOL ENV: x = time since the note started (ms); the sound as it is played and the whole envelope. Handles A / D / R
    //       S (end of the sustain, 0.17) and R on one row below, strips Sustain level and the three curves on the right;
    //       white lines at the start and the end of the sound, an amber line at the end of the sustain.
    //       Sus Time sets when the release starts; at Inf the release is drawn from a nominal note-off (see relStartMs) in
    //       Gate, and not at all in One Shot (the sound plays to its end).
    // The waveform height includes the instrument's Gain; the dB labels on the left say what the top edge and the guide
    // lines are worth.
    // Views are parameters (zoom x, centre, zoom y), saved with the project.
    // Touch: every handle row / strip has its own touch surface (ResetOnGestureEnd). A handle moves only when the finger
    // goes down ON it, then it follows the finger. Zoom strip above: finger down on the point to keep, slide right to zoom
    // in. Strip right of the picture: slide up = taller waveform. Picture: slide sideways to move the view.

    // relStart: where the release starts on the pictures (handle S); relOn: the release is really heard (else One Shot
    // with an infinite sustain: the sound simply plays to its end)
    struct EnvShape { double a, d, s, r, ac, dc, rc, relStart, regionMs; bool oneShot, relOn, susInf; };

    static double envLevelAt(const EnvShape& e, double t)
    {
        auto lvlHeld = [&](double u) {
            if (u < e.a) return (double)tk::Env::shape((float)(u / e.a), (float)e.ac);
            if (u < e.a + e.d) return 1.0 - (1.0 - e.s) * tk::Env::shape((float)((u - e.a) / e.d), (float)e.dc);
            return e.s; };
        if (t < 0.0) return 0.0;
        if (!e.relOn || t < e.relStart) return lvlHeld(t);
        const double l0 = lvlHeld(e.relStart);
        if (e.r <= 0.0) return 0.0;
        if (t >= e.relStart + e.r) return 0.0;
        return l0 * (1.0 - tk::Env::shape((float)((t - e.relStart) / e.r), (float)e.rc));
    }
    // is the envelope still sounding at t (ms)? One Shot: until the end of the region; Gate: until the end of the release
    static bool envSounding(const EnvShape& e, double t)
    {
        const double envEnd = e.relOn ? std::max(e.relStart + e.r, e.a + e.d) : 1e300;
        return e.oneShot ? t < std::min(e.regionMs, envEnd) : t < envEnd;
    }

    EnvShape envOf(int ci, double regionMs) const
    {
        EnvShape e;
        e.a = get(pidx(pAttack, ci)); e.d = get(pidx(pDecay, ci)); e.s = get(pidx(pSustain, ci)); e.r = get(pidx(pRelease, ci));
        e.ac = get(cidx(cAttack, ci)); e.dc = get(cidx(cDecay, ci)); e.rc = get(cidx(cRelease, ci));
        e.oneShot = get(pidx(pMode, ci)) < 0.5f;
        const double h = get(kSusTime0 + ci);
        e.susInf = h >= kSusInf - 0.5;
        e.relStart = e.susInf ? relStartMs(e.a, e.d) : e.a + e.d + h;
        e.relOn = !(e.oneShot && e.susInf);
        e.regionMs = regionMs;
        return e;
    }
    // Nominal note-off on the pictures: after the decay, a sustain plateau of 20 % of A + D (at least 50 ms).
    static double relStartMs(double a, double d) { return a + d + std::max(50.0, 0.2 * (a + d)); }

    struct Region { double a, b, playStart, dir, inc, F, outMs; bool rev; };
    Region regionOf(int ci, const Sample* sm) const
    {
        Region g;
        g.F = sm && sm->frames > 1 ? (double)sm->frames : 1.0;
        const double st = std::min(std::max((double)get(pidx(pStart, ci)), 0.0), 1.0), en = std::min(std::max((double)get(pidx(pEnd, ci)), 0.0), 1.0);
        g.a = std::min(st, en); g.b = std::max(st, en);
        g.rev = get(pidx(pReverse, ci)) >= 0.5f;
        g.dir = g.rev ? -1.0 : 1.0;
        g.playStart = g.rev ? g.b : g.a;
        g.inc = std::pow(2.0, (double)get(pidx(pPitch, ci)) / 12.0);
        g.outMs = (g.b - g.a) * g.F / g.inc / 44.1;
        return g;
    }
    // WAVE axis (0.17: in time): u = (mirrored file fraction) / pitch ratio; the file spans 0..1/inc (1 at Pitch 0)
    static double fileOf(const Region& g, double u) { const double m = u * g.inc; return g.rev ? 1.0 - m : m; }
    static double axisOf(const Region& g, double f) { return (g.rev ? 1.0 - f : f) / g.inc; }
    static double spanOf(const Region& g) { return 1.0 / g.inc; }
    // VOL ENV time axis length: the region and the whole envelope, plus 5 %; frozen while a handle is held.
    double envSpanMs(const EnvShape& e, double regionMs) const
    {
        return 1.05 * std::max({ regionMs, e.relOn ? e.relStart + e.r : e.a + e.d, 20.0 });
    }

    // View of an axis whose content spans 0..span: width 1/zoom (it may be wider than the content: WAVE at low Pitch
    // zoomed out), start clamped so the view stays on the content.
    double zmin(int zoomP) const { return zoomP == kWZoom ? 0.25 : 1.0; }
    void viewOf(int zoomP, int posP, double& v0, double& vw, double span = 1.0) const
    {
        const double z = std::min(64.0, std::max(zmin(zoomP), (double)get(zoomP)));
        vw = 1.0 / z;
        v0 = std::min(std::max((double)get(posP) - vw / 2.0, 0.0), std::max(0.0, span - vw));
    }
    void setView(int zoomP, int posP, double z, double v0, double span = 1.0)
    {
        z = std::min(64.0, std::max(zmin(zoomP), z));
        const double vw = 1.0 / z;
        v0 = std::min(std::max(v0, 0.0), std::max(0.0, span - vw));
        setPlain(zoomP, (float)z); setPlain(posP, (float)(v0 + vw / 2.0));
        notifyHostParameterChanged(zoomP); notifyHostParameterChanged(posP);
    }

    // 0.56: each pad has its own zoom (WAVE / STRETCH and AMP ENV: zoom x, position, zoom y). The six view parameters show
    // Cur Pad's; the others wait here (not saved: a project keeps the view of the pad shown). ZOOM OFF: the whole sound.
    static constexpr int kViewParams[6] = { kWZoom, kWPos, kWYZoom, kEZoom, kEPos, kEYZoom };
    static constexpr float kViewWhole[6] = { 1.0f, 0.5f, 1.0f, 1.0f, 0.5f, 1.0f };
    std::array<std::array<float, 6>, kInst> padView_ = [] { std::array<std::array<float, 6>, kInst> a{}; for (auto& v : a) for (int i = 0; i < 6; ++i) v[(size_t)i] = kViewWhole[i]; return a; }();
    int viewPad_ = -1;
    void showView(const std::array<float, 6>& v)
    {
        for (int i = 0; i < 6; ++i) { setPlain(kViewParams[i], v[(size_t)i]); notifyHostParameterChanged(kViewParams[i]); }
        lastFine_[0] = lastFine_[1] = -1.0f;   // Start Pos / End Pos are positions in the view: written again, not read
    }
    void padViews(int ci)
    {
        if (viewPad_ < 0) { pushSync(psZoomOff, psZoomOff); viewPad_ = ci; }   // first pass, or a project loaded: the view it has is this pad's
        if (ci != viewPad_)
        {
            for (int i = 0; i < 6; ++i) padView_[(size_t)viewPad_][(size_t)i] = get(kViewParams[i]);
            viewPad_ = ci;
            for (int t : {0, 1, 4, 5, 13, 14}) touch_[t].grabbed = false;   // a finger still on the picture must not carry the old zoom over
            showView(padView_[(size_t)ci]);
        }
        if (took(psZoomOff))
        {
            std::array<float, 6> w; std::copy(std::begin(kViewWhole), std::end(kViewWhole), w.begin());
            const Sample* sm = published_[ci].load(std::memory_order_acquire);
            if (sm != nullptr) w[0] = (float)std::max(0.25, std::min(1.0, 1.0 / spanOf(regionOf(ci, sm))));   // pitched down, the sound is longer than x1 shows
            showView(w);
        }
    }

    // touch surfaces: pads 0..12 at kTouch0, 13..14 at kTouchB0 (added in 0.16)
    struct Touch { bool down = false, pressed = false, grabbed = false; int which = -1; float x = 0, y = 0, x0 = 0, y0 = 0, h0 = 0; double z0 = 0, v00 = 0, p0 = 0; };
    static int touchIndex(int pad) { return pad < 13 ? kTouch0 + 2 * pad : pad < 15 ? kTouchB0 + 2 * (pad - 13) : pad == 15 ? kTouchL : pad == 16 ? kTouchP : pad == 17 ? kTouchU : pad == 18 ? kTouchG : pad == 19 ? kSimTouch : pad == 20 ? kSrcTouch : kKbTouch; }   // 19 / 20: SIMILAR (0.44)   // 15: BROWSE list (0.20), 16: places (0.21)
    void readTouch(int pad, Touch& t)
    {
        const float x = get(touchIndex(pad)), y = get(touchIndex(pad) + 1);
        const bool down = (x > 0.0f || y > 0.0f) && touchArmed_[pad];
        if (!(x > 0.0f || y > 0.0f)) touchArmed_[pad] = true;   // a value restored by a load is not a finger
        t.pressed = down && !t.down;
        if (!down) t.grabbed = false;
        t.down = down; t.x = x; t.y = y;
        if (t.pressed) { t.x0 = x; t.y0 = y; }
    }
    static constexpr float kGrabX = 0.045f, kGrabY = 0.14f;   // how close (fraction of the row / strip) a finger must land

    // One row holds several handles (0.17), in playing order. The finger takes the nearest one within kGrabX. When
    // several sit together (Decay 0: D on A), the first move decides: to the right the last of them, to the left the
    // first, so they can always be pulled apart. Returns the new position of the handle taken (t.which), or -1.
    double dragRow(Touch& t, const double* hx, int n)
    {
        if (t.pressed)
        {
            t.which = -1; t.grabbed = false;
            double best = kGrabX + 1e-9;
            for (int k = 0; k < n; ++k) best = std::min(best, std::fabs(t.x - hx[k]));
            if (best <= kGrabX) { t.grabbed = true; t.which = -2; t.h0 = 0.0f; }   // -2: not decided yet
        }
        if (!t.down || !t.grabbed) return -1.0;
        if (t.which == -2)
        {
            const float dx = t.x - t.x0;
            if (std::fabs(dx) < 0.004f) return -1.0;
            double best = 1e9; for (int k = 0; k < n; ++k) best = std::min(best, std::fabs(t.x0 - hx[k]));
            int first = -1, last = -1;
            for (int k = 0; k < n; ++k) if (std::fabs(t.x0 - hx[k]) <= best + 0.003) { if (first < 0) first = k; last = k; }
            t.which = dx > 0.0f ? last : first;
            t.h0 = (float)hx[t.which];
        }
        return std::min(1.0, std::max(0.0, (double)t.h0 + (t.x - t.x0)));
    }
    double dragY(Touch& t, double hy)
    {
        if (t.pressed) { t.grabbed = std::fabs(t.y - hy) <= kGrabY; t.h0 = (float)hy; }
        if (!t.down || !t.grabbed) return -1.0;
        return std::min(1.0, std::max(0.0, (double)t.h0 + (t.y - t.y0)));
    }
    // zoom strip x: the point under the first touch stays under the finger; slide right = zoom in
    void zoomX(Touch& t, int zoomP, int posP, double span = 1.0)
    {
        double v0, vw; viewOf(zoomP, posP, v0, vw, span);
        if (t.pressed) { t.z0 = 1.0 / vw; t.p0 = v0 + t.x * vw; t.grabbed = true; }
        if (!t.down || !t.grabbed) return;
        const double nz = std::min(64.0, std::max(zmin(zoomP), t.z0 * std::pow(2.0, (t.x - t.x0) * 6.0)));
        setView(zoomP, posP, nz, t.p0 - t.x0 / nz, span);
    }
    // picture: slide sideways to move the view (the content follows the finger)
    void panX(Touch& t, int zoomP, int posP, double span = 1.0)
    {
        double v0, vw; viewOf(zoomP, posP, v0, vw, span);
        if (t.pressed) { t.v00 = v0; t.z0 = 1.0 / vw; t.grabbed = true; }
        if (!t.down || !t.grabbed) return;
        setView(zoomP, posP, t.z0, t.v00 - (t.x - t.x0) * (1.0 / t.z0), span);
    }
    void zoomY(Touch& t, int yzP)
    {
        if (t.pressed) { t.z0 = get(yzP); t.grabbed = true; }
        if (!t.down || !t.grabbed) return;
        setPlain(yzP, (float)std::min(16.0, std::max(1.0, t.z0 * std::pow(2.0, (t.y - t.y0) * 4.0))));
        notifyHostParameterChanged(yzP);
    }

    // The MPC seems to redraw a picture only when the value really changes, so a forced resend (page opened, safety
    // resend) moves the value by a hair: 1 or 2 millionths of the range, towards the middle, alternately. What is shown
    // (frame, handle, text) stays the same.
    void nudgeAndNotify(int index)
    {
        const float n = getNormalised(index), eps = forceFlip_ ? 1e-6f : 2e-6f;
        const float base = (float)std::round(n * 1e5f) / 1e5f;   // remove an earlier hair
        values_hair(index, base + (base > 0.5f ? -eps : eps));
        queueNotify(index);
    }
    // 0.32: display notifications are queued and sent at most kNotifyPerPass per worker pass (5 ms), so opening a page
    // with hundreds of picture columns no longer sends them all at once (audible crackles during playback).
    static constexpr int kNotifyPerPass = 24;
    void queueNotify(int index)
    {
        if (index < 0 || index >= kNumParams) return;
        if (notifyQueued_.empty()) notifyQueued_.assign((size_t)kNumParams, 0);
        if (notifyQueued_[(size_t)index]) return;
        notifyQueued_[(size_t)index] = 1; notifyQ_.push_back(index);
    }
    // 0.54: spectrum of Cur Pad on FILTER and EQ: while one of them is shown, the audio thread copies the pad's sound
    // (after its filter and EQ) into a ring; 12 times a second the worker takes the last 2048 samples (Hann window, FFT)
    // and sums them into 30 bands of 1/3 octave from 20 Hz to 20 kHz, the curves' ruler. -72..0 dB in 16 steps, falling
    // 24 dB/s. Only the bands that changed are sent; nothing at all while another page is shown.
    static constexpr int kSpecRing = 4096, kSpecN = 2048;
    float specRing_[kSpecRing] = {}, specRingPre_[kSpecRing] = {};   // 0.58: after / before the stage the page shows
    std::atomic<uint32_t> specW_{0};
    float specDbPre_[kSpecBands] = {-200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f,
        -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f};
    std::atomic<bool> specOn_{false};
    uint32_t specSeen_ = 0; int64_t specAt_ = 0; float specDb_[kSpecBands] = {-200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f,
        -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f, -200.0f};
    static void fftInPlace(std::vector<std::complex<float>>& a)
    {
        const size_t n = a.size();
        for (size_t i = 1, j = 0; i < n; ++i) { size_t bit = n >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) std::swap(a[i], a[j]); }
        for (size_t len = 2; len <= n; len <<= 1)
        {
            const float ang = -2.0f * 3.14159265358979f / (float)len;
            const std::complex<float> wl(std::cos(ang), std::sin(ang));
            for (size_t i = 0; i < n; i += len)
            {
                std::complex<float> w(1.0f, 0.0f);
                for (size_t k = 0; k < len / 2; ++k) { const std::complex<float> u = a[i + k], v = a[i + k + len / 2] * w; a[i + k] = u + v; a[i + k + len / 2] = u - v; w *= wl; }
            }
        }
    }
    // the levels (dB) of the 30 bands for the last kSpecN samples of x (oldest first)
    static void spectrumBands(const float* x, double sr, float* db)
    {
        static std::vector<float> win;
        if (win.size() != (size_t)kSpecN) { win.resize(kSpecN); for (int i = 0; i < kSpecN; ++i) win[(size_t)i] = 0.5f - 0.5f * std::cos(2.0f * 3.14159265358979f * (float)i / (float)(kSpecN - 1)); }
        std::vector<std::complex<float>> a((size_t)kSpecN);
        for (int i = 0; i < kSpecN; ++i) a[(size_t)i] = std::complex<float>(x[i] * win[(size_t)i], 0.0f);
        fftInPlace(a);
        const double norm = 2.0 / (0.5 * kSpecN);          // a full-scale sine reads 0 dB (Hann: coherent gain 0.5)
        const double bin = sr / kSpecN;
        for (int b = 0; b < kSpecBands; ++b)
        {
            const double f0 = 20.0 * std::pow(1000.0, (double)b / kSpecBands), f1 = 20.0 * std::pow(1000.0, (double)(b + 1) / kSpecBands);
            const int k0 = std::max(1, (int)std::ceil(f0 / bin)), k1 = std::min(kSpecN / 2 - 1, (int)std::floor(f1 / bin));
            double p = 0.0;
            if (k1 >= k0) for (int k = k0; k <= k1; ++k) p += std::norm(a[(size_t)k]) * norm * norm;
            else
            {   // a band narrower than a bin (the lowest ones): the bin it falls in, its share of it
                const int k = std::min(kSpecN / 2 - 1, std::max(1, (int)std::lround(std::sqrt(f0 * f1) / bin)));
                p = std::norm(a[(size_t)k]) * norm * norm * std::min(1.0, (f1 - f0) / bin);
            }
            db[b] = (float)(10.0 * std::log10(std::max(p * 0.5, 1e-12)));   // 0.5: power of a sine of amplitude 1
        }
    }
    void updateSpectrum(std::chrono::steady_clock::time_point now)
    {
        (void)now;
        const int pg = page_.load(std::memory_order_acquire);
        const bool on = pg == pgFilter || pg == pgEq;
        if (!on) { if (specOn_.exchange(false)) { for (float& d : specDb_) d = -200.0f; for (float& d : specDbPre_) d = -200.0f; } return; }
        if (!specOn_.exchange(true, std::memory_order_relaxed))
        {   // 0.57: the page opens: no bars until the pad plays (the levels started at 0 dB, and old sound was shown)
            for (float& d : specDb_) d = -200.0f;
            for (float& d : specDbPre_) d = -200.0f;
            specSeen_ = specW_.load(std::memory_order_acquire); specAt_ = 0;
        }
        const int64_t ms = nowMs();
        if (ms - specAt_ < 80) return;
        const double dt = specAt_ ? std::min(0.5, (double)(ms - specAt_) / 1000.0) : 0.08;
        specAt_ = ms;
        const uint32_t w = specW_.load(std::memory_order_acquire);
        float db[kSpecBands], dbp[kSpecBands];
        if (w != specSeen_)
        {   // 0.58: after, and before (two FFTs every 80 ms, on this thread, only while FILTER or EQ is shown)
            specSeen_ = w;
            std::vector<float> x((size_t)kSpecN);
            const float sr = sampleRate_.load() > 0.0f ? sampleRate_.load() : 44100.0f;
            for (int i = 0; i < kSpecN; ++i) x[(size_t)i] = specRing_[(w - (uint32_t)kSpecN + (uint32_t)i) & (kSpecRing - 1)];
            spectrumBands(x.data(), sr, db);
            for (int i = 0; i < kSpecN; ++i) x[(size_t)i] = specRingPre_[(w - (uint32_t)kSpecN + (uint32_t)i) & (kSpecRing - 1)];
            spectrumBands(x.data(), sr, dbp);
        }
        else for (int b = 0; b < kSpecBands; ++b) db[b] = dbp[b] = -200.0f;   // the pad is silent
        auto levelOf = [](float d) { return d <= -72.0f ? 0 : std::min(kSpecLevels, std::max(1, (int)std::lround((d + 72.0f) / 72.0f * kSpecLevels))); };
        for (int b = 0; b < kSpecBands; ++b)
        {
            specDb_[b] = std::max(db[b], specDb_[b] - (float)(24.0 * dt));
            specDbPre_[b] = std::max(dbp[b], specDbPre_[b] - (float)(24.0 * dt));
            const int fr = levelOf(specDb_[b]), fp = levelOf(specDbPre_[b]);
            if ((int)std::lround(get(kSpec0 + b)) != fr) { set(kSpec0 + b, (float)fr); queueNotify(kSpec0 + b); }
            if ((int)std::lround(get(kSpecPre0 + b)) != fp) { set(kSpecPre0 + b, (float)fp); queueNotify(kSpecPre0 + b); }
        }
    }

    // 0.54: the LFO page and the SIDECHAIN page show views of the LFO / sidechain chosen by LFO Sel / SC Sel. As the EDIT
    // page's mirrors (syncEditor): a view turned on the page writes what it shows; what changed elsewhere (or another
    // selection) is copied into the views. The pictures (wave, dot, rings, lamp, play head) are copied from the chosen one.
    std::atomic<bool> viewsReload_{true}, fxRedrawNow_{false};
    std::atomic<int64_t> viewOpenedAt_{0};
    int lvSelLast_ = -1, scSelLast_ = -1; int64_t viewOpenSeen_ = 0, viewNudge1_ = 0, viewNudge2_ = 0;
    float lvLast_[kNumLv] = {}, scvLast_[kNumScFields] = {};
    bool viewTurned_ = false;
    int mvSelLast_ = -1, stPadLast_ = -1; float mvLast_[kNumMvAll] = {}, stLast_ = 0.0f;   // 0.55
    int destN_ = -1, scLenModeLast_ = -1;   // 0.57
    void syncViews(std::chrono::steady_clock::time_point now)
    {
        (void)now;
        if (viewsReload_.exchange(false, std::memory_order_acq_rel)) { lvSelLast_ = -1; scSelLast_ = -1; mvSelLast_ = -1; stPadLast_ = -1; }
        const int l = std::min(std::max((int)std::lround(get(kLfoSel)), 0), kNumLfo - 1);
        const int g = std::min(std::max((int)std::lround(get(kScSel)), 0), 1);
        bool force = false;
        auto mirror = [&](int view, int target, float& last, bool fresh) {
            const float t = getNormalised(target);
            if (fresh) { if (getNormalised(view) != t) { setNormalised(view, t); queueNotify(view); } last = t; return; }
            const float v = getNormalised(view);
            // 0.55.1: a hair (nudgeAndNotify, to make the MPC read a text again) is not a turn
            if (std::fabs(v - last) > 5e-6f) { setNormalised(target, v); last = v; queueNotify(target); viewTurned_ = true; }   // turned on the page
            else if (std::fabs(t - last) > 5e-6f) { setNormalised(view, t); last = t; queueNotify(view); }   // changed elsewhere
        };
        const bool lvNew = l != lvSelLast_, scNew = g != scSelLast_;
        {   // 0.55: MASTER FX (slots the chosen effect does not have are left alone) and SIMILAR's Type
            const int e = std::min(std::max((int)std::lround(get(kMfxSel)), 0), 2);
            const bool mvNew = e != mvSelLast_;
            for (int i = 0; i < kNumMvAll; ++i) { const int t = mvTarget(i, e); if (t >= 0) mirror(mvIdx(i), t, mvLast_[i], mvNew); }
            if (mvNew && mvSelLast_ >= 0)
            {
                const int pg = page_.load(std::memory_order_acquire);
                if (pg == pgDelay || pg == pgReverb || pg == pgChorus)
                { page_.store(e == 0 ? pgDelay : e == 1 ? pgReverb : pgChorus, std::memory_order_release); fxPageOpened_.store(true, std::memory_order_release); }
                force = true;
                // 0.55.2: the names and texts of the slots change with the effect: the MPC reads them again on a display update
                requestDisplayUpdate();
            }
            mvSelLast_ = e;
            if (!dynNames_.load(std::memory_order_relaxed) && blkCount_ > 0) { dynNames_.store(true, std::memory_order_release); requestDisplayUpdate(); }
            {   // 0.55.2: the picture is the chosen effect's even if the selection changed while another page was shown
                const int pg = page_.load(std::memory_order_acquire), want = e == 0 ? pgDelay : e == 1 ? pgReverb : pgChorus;
                if ((pg == pgDelay || pg == pgReverb || pg == pgChorus) && pg != want)
                { page_.store(want, std::memory_order_release); fxPageOpened_.store(true, std::memory_order_release); }
            }
            static const int ringOf[3][2] = { {-1, 27}, {28, -1}, {29, -1} };   // = kRingNames: Dly Fdbk 27, Rev Size 28, Cho Depth 29
            for (int k = 0; k < 2; ++k) setDisplay(kMvRing0 + k, ringOf[e][k] >= 0 ? get(kRing0 + ringOf[e][k]) : 0.0f, force);
            const int ci = std::min(std::max(curInst_.load(), 0), kInst - 1);
            mirror(kSimPadType, kGen0 + ci, stLast_, ci != stPadLast_);
            if (ci != stPadLast_) queueNotify(kSimPadType);
            stPadLast_ = ci;
        }
        for (int i = 0; i < kNumLv; ++i) if (i != 3) mirror(kLv0 + i, lvTarget(i, l), lvLast_[i], lvNew);
        {   // 0.57: LFO Dest: the FX destinations (Dly Time ... Cho Depth) only on the FX LFO Pad; the view's travel is the
            // destinations the pad can use
            const int nd = destCount(), t = lvTarget(3, l), v = kLv0 + 3;
            const int ti = std::min(std::max((int)std::lround(get(t)), 0), kNumLfoDests - 1);
            const bool fresh = lvNew || nd != destN_;
            const float want = (float)std::min(ti, nd - 1) / (float)(nd - 1);
            if (fresh) { if (getNormalised(v) != want) setNormalised(v, want); lvLast_[3] = getNormalised(v); if (destN_ >= 0) nudgeAndNotify(v); destN_ = nd; }
            else
            {
                const float vv = getNormalised(v);
                const int vi = std::min(std::max((int)std::lround(vv * (nd - 1)), 0), nd - 1);
                if (std::fabs(vv - lvLast_[3]) > 5e-6f)
                {   // turned on the page
                    lvLast_[3] = vv;
                    if (vi != std::min(ti, nd - 1) || ti >= nd) { set(t, (float)vi); queueNotify(t); viewTurned_ = true; }
                }
                else if (std::fabs(want - (float)std::min(std::max((int)std::lround(vv * (nd - 1)), 0), nd - 1) / (float)(nd - 1)) > 1e-6f)
                { setNormalised(v, want); lvLast_[3] = want; queueNotify(v); }   // changed elsewhere
            }
        }
        {   // 0.57: SC Length: the SIDECHAIN page's one length knob, in ms or as a note value (Len Mode)
            const int mode = get(scIdx(g, scLenMode)) >= 0.5f ? 1 : 0;
            const bool fresh = scNew || mode != scLenModeLast_;
            for (int f = 0; f < kNumScFields; ++f)
                mirror(kScV0 + f, f == scLenSync ? scIdx(g, mode ? scLenSync : scLenMs) : scIdx(g, f), scvLast_[f], f == scLenSync ? fresh : scNew);
            if (fresh && scLenModeLast_ >= 0 && !scNew) nudgeAndNotify(kScV0 + scLenSync);
            scLenModeLast_ = mode;
        }
        if (lvNew && lvSelLast_ >= 0)
        {
            const int pg = page_.load(std::memory_order_acquire);
            if (pg >= pgLfo1 && pg <= pgLfo3) { page_.store(pgLfo1 + l, std::memory_order_release); fxPageOpened_.store(true, std::memory_order_release); }
            force = true;
        }
        if (scNew && scSelLast_ >= 0)
        {
            const int pg = page_.load(std::memory_order_acquire);
            if (pg == pgScA || pg == pgScB) { page_.store(g ? pgScB : pgScA, std::memory_order_release); fxPageOpened_.store(true, std::memory_order_release); }
            force = true;
        }
        lvSelLast_ = l; scSelLast_ = g;
        if (viewTurned_) { viewTurned_ = false; fxRedrawNow_.store(true, std::memory_order_release); }   // 0.55.2
        // film strips are drawn only when their value changes: resent 0.25 s and 0.9 s after the page opens
        const int64_t ms = nowMs(), op = viewOpenedAt_.load(std::memory_order_acquire);
        if (op != viewOpenSeen_) { viewOpenSeen_ = op; viewNudge1_ = op + 250; viewNudge2_ = op + 900; force = true; }
        if (viewNudge1_ && ms >= viewNudge1_) { viewNudge1_ = 0; force = true; }
        if (viewNudge2_ && ms >= viewNudge2_) { viewNudge2_ = 0; force = true; }
        setDisplay(kLvWave, get(kIcWave0 + l), force);
        setDisplay(kLvX, get(kLfoX0 + l), false); setDisplay(kLvY, get(kLfoY0 + l), false);
        if (std::fabs(get(kLvLive) - get(kLfoLive0 + l)) > 1e-5f || force) { set(kLvLive, get(kLfoLive0 + l)); queueNotify(kLvLive); }
        setDisplay(kLvRing0, get(kRing0 + 21 + l), force);       // Ring L1..3 Speed
        setDisplay(kLvRing0 + 1, get(kRing0 + 24 + l), force);   // Ring L1..3 Depth
        setDisplay(kScVLamp, get(kScLamp0 + g), force);
        setDisplay(kScVHead, get(kScHead0 + g), false);
    }

    void drainNotify()
    {
        int sent = 0;
        while (notifyHead_ < notifyQ_.size() && sent < kNotifyPerPass)
        {
            const int i = notifyQ_[notifyHead_++];
            notifyQueued_[(size_t)i] = 0; notifyHostParameterChanged(i); ++sent;
        }
        if (notifyHead_ >= notifyQ_.size()) { notifyQ_.clear(); notifyHead_ = 0; }
    }
    void values_hair(int index, float norm) { setNormalised(index, std::min(1.0f, std::max(0.0f, norm))); }
    // force: report the value again with a hair of change; else write it when it changed
    void setDisplay(int index, double v, bool force)
    {
        const float f = (float)v;
        if (std::fabs(get(index) - f) > 1e-5f) { set(index, f); queueNotify(index); }
        else if (force) nudgeAndNotify(index);
    }
    void setHandle(int index, double x, bool force) { setDisplay(index, std::min(1.0, std::max(0.0, x)), force); }

    // 0.31: pictures and live values of the FX pages, for Cur Pad. Type pictures are film strips: written when the
    // type changes, and resent with a hair of change 0.25 s and 0.9 s after an FX page opens (and every 3 s), because
    // the MPC draws a film strip only when its value changes. The live dot / cutoff marker / texts follow the audio
    // thread about 30 times a second.
    std::string liveCutText() const
    {
        const float f = liveCut_.load(std::memory_order_relaxed);
        char b[48];
        if (f >= 1000.0f) std::snprintf(b, sizeof b, "Cutoff now %.2f kHz", f / 1000.0f); else std::snprintf(b, sizeof b, "Cutoff now %.0f Hz", f);
        return b;
    }
    std::string liveLfoText(int l) const
    {
        const int ci = std::min(std::max(curInst_.load(), 0), kInst - 1);
        const int d = (int)std::lround(get(fxIdx(lfoSet(l, lfDest), ci)));
        const float v = liveVal_[l].load(std::memory_order_relaxed);
        static const char* nm[kNumLfoDests] = {"Off", "Pitch", "Level", "Pan", "Cutoff", "Reso", "Drive", "Start", "EQ1 Gain", "EQ2 Gain",
                                               "EQ3 Gain", "EQ4 Gain", "EQ1 Freq", "EQ2 Freq", "EQ3 Freq", "EQ4 Freq", "LFO Speed", "LFO Depth"};
        char b[64];
        auto hz = [&](double f) { char t[24]; if (f >= 1000.0) std::snprintf(t, sizeof t, "%.2f kHz", f / 1000.0); else std::snprintf(t, sizeof t, "%.0f Hz", f); return std::string(t); };
        switch (d)
        {
            case ldOff:   std::snprintf(b, sizeof b, "-> Off"); break;
            case ldPitch: std::snprintf(b, sizeof b, "-> Pitch %+.2f st", (double)get(pidx(pPitch, ci)) + 12.0 * v); break;
            case ldLevel: std::snprintf(b, sizeof b, "-> Level %+.1f", 100.0 * v); break;
            case ldPan:   { const double p = std::min(1.0, std::max(-1.0, (double)get(xidx(xPan, ci)) + v));
                            std::snprintf(b, sizeof b, "-> Pan %s %.0f", p < -0.005 ? "L" : p > 0.005 ? "R" : "C", std::fabs(p) * 100.0); break; }
            case ldCut:   std::snprintf(b, sizeof b, "-> Cutoff %s", hz(get(fxIdx(fsCut, ci)) * std::exp2(5.0 * v)).c_str()); break;
            case ldRes:   std::snprintf(b, sizeof b, "-> Reso %.0f %%", std::min(100.0, std::max(0.0, (double)get(fxIdx(fsRes, ci)) + 100.0 * v))); break;
            case ldDrive: std::snprintf(b, sizeof b, "-> Drive %.0f %%", std::min(100.0, std::max(0.0, (double)get(fxIdx(fsDrive, ci)) + 100.0 * v))); break;
            case ldStart: std::snprintf(b, sizeof b, "-> Start %+.1f %% (at the hit)", 50.0 * v); break;
            case ldEq1G: case ldEq2G: case ldEq3G: case ldEq4G:
                std::snprintf(b, sizeof b, "-> %s %+.1f dB", nm[d], (double)get(fxIdx(fsEq0 + 4 * (d - ldEq1G) + 3, ci)) + 18.0 * v); break;
            case ldEq1F: case ldEq2F: case ldEq3F: case ldEq4F:
                std::snprintf(b, sizeof b, "-> %s %s", nm[d], hz(get(fxIdx(fsEq0 + 4 * (d - ldEq1F) + 1, ci)) * std::exp2(3.0 * v)).c_str()); break;
            case ldNxtSpeed: std::snprintf(b, sizeof b, "-> LFO %d Speed x%.2f", (l + 1) % kNumLfo + 1, std::exp2(2.0 * v)); break;
            case ldNxtDepth: std::snprintf(b, sizeof b, "-> LFO %d Depth x%.2f", (l + 1) % kNumLfo + 1, 1.0 + v); break;
            case ldSrr:   std::snprintf(b, sizeof b, "-> SRR %.1f", std::min(64.0, std::max(1.0, (double)get(fxIdx(fsSrr, ci)) + 32.0 * v))); break;
            case ldBits:  std::snprintf(b, sizeof b, "-> Bits %.1f", std::min(16.0, std::max(1.0, (double)get(fxIdx(fsBits, ci)) + 8.0 * v))); break;
            case ldDlyTime: case ldDlyFb: case ldRevSize: case ldChoDepth:
            {
                const int fp = std::min(std::max((int)std::lround(get(kFxPad)) - 1, 0), kInst - 1);
                if (fp != ci) { std::snprintf(b, sizeof b, "-> only the FX LFO Pad (%d) moves the effects", fp + 1); break; }
                if (d == ldDlyTime) std::snprintf(b, sizeof b, "-> Dly Time %.0f ms", dlySeconds() * 1000.0 * std::exp2((double)v));
                else if (d == ldDlyFb) std::snprintf(b, sizeof b, "-> Dly Fdbk %.0f %%", std::min(95.0, std::max(0.0, (double)get(kDlyFb) + 100.0 * v)));
                else if (d == ldRevSize) std::snprintf(b, sizeof b, "-> Rev Size %.0f %%", std::min(100.0, std::max(0.0, (double)get(kRevSize) + 100.0 * v)));
                else std::snprintf(b, sizeof b, "-> Cho Depth %.0f %%", std::min(100.0, std::max(0.0, (double)get(kChoDepth) + 100.0 * v)));
                break;
            }
            case ldSndDly: case ldSndRev: case ldSndCho:
            {   static const char* sn[3] = {"Dly Send", "Rev Send", "Cho Send"};
                const int e = d - ldSndDly;
                std::snprintf(b, sizeof b, "-> %s %.0f %%", sn[e], std::min(100.0, std::max(0.0, (double)get(fxIdx(fsSndDly + e, ci)) + 100.0 * v))); break; }
            default: std::snprintf(b, sizeof b, "-"); break;
        }
        return b;
    }
    // a curve over the 20 Hz..20 kHz ruler: column c covers the line from the middle with its left neighbour to the
    // middle with its right one (frame = (lo, hi) pair, as on VOL ENV)
    template <typename F> void drawCurve(int col0, F db, double top, double bot, bool force)
    {
        double y[kGCols];
        for (int c = 0; c < kGCols; ++c)
        {
            const double f = 20.0 * std::pow(1000.0, (c + 0.5) / kGCols);
            const double v = std::min(top, std::max(bot, db(f)));
            y[c] = (v - bot) / (top - bot) * (kGLevels - 1);
        }
        for (int c = 0; c < kGCols; ++c)
        {
            const double a = c > 0 ? 0.5 * (y[c - 1] + y[c]) : y[c], b = c + 1 < kGCols ? 0.5 * (y[c] + y[c + 1]) : y[c];
            int lo = (int)std::lround(std::min({a, b, y[c]})), hi = (int)std::lround(std::max({a, b, y[c]}));
            lo = std::min(std::max(lo, 0), kGLevels - 1); hi = std::min(std::max(hi, lo), kGLevels - 1);
            setDisplay(col0 + c, 1 + hi * (hi + 1) / 2 + lo, force);
        }
    }
    // 0.33: time-stretch helpers: Guess BPM (from the file name, else from the region's length: the number of bars,
    // 1..16, that puts the tempo nearest 120), and the ratio shown on STRETCH
    static double bpmFromName(const std::string& name)
    {
        const std::string l = tk::lower(name);
        auto numAt = [&](size_t i, size_t& len) { size_t j = i; while (j < l.size() && std::isdigit((unsigned char)l[j])) ++j; len = j - i; return len ? std::atof(l.substr(i, len).c_str()) : 0.0; };
        const size_t p = l.find("bpm");
        if (p != std::string::npos)
        {
            size_t e = p; while (e > 0 && (l[e - 1] == ' ' || l[e - 1] == '_' || l[e - 1] == '-')) --e;
            size_t b = e; while (b > 0 && (std::isdigit((unsigned char)l[b - 1]) || l[b - 1] == '.')) --b;
            if (b < e) { const double v = std::atof(l.substr(b, e - b).c_str()); if (v >= 40.0 && v <= 240.0) return v; }
            size_t a = p + 3; while (a < l.size() && (l[a] == ' ' || l[a] == '_' || l[a] == '-')) ++a;
            size_t len; const double v = numAt(a, len); if (v >= 40.0 && v <= 240.0) return v;
        }
        for (size_t i = 0; i < l.size(); ++i)   // a lone number 60..200 ("loop_128_...")
            if (std::isdigit((unsigned char)l[i]) && (i == 0 || !std::isalnum((unsigned char)l[i - 1])))
            {
                size_t len; const double v = numAt(i, len);
                if (len >= 2 && len <= 3 && (i + len >= l.size() || !std::isalnum((unsigned char)l[i + len])) && v >= 60.0 && v <= 200.0) return v;
                i += len;
            }
        return 0.0;
    }
    void updateStretch(std::chrono::steady_clock::time_point now)
    {
        if (stateLoaded_.load(std::memory_order_acquire) || !tsBaseline_) { tsBaseline_ = true; pushSync(psTsGuess, psTsGuess); pushSync(psBpmHalf, psBpmDouble); }
        const int ci = std::min(std::max(curInst_.load(), 0), kInst - 1);
        for (int h = 0; h < 2; ++h)   // 0.54: Orig BPM / 2, x 2 (40..240 BPM)
        {
            if (!took(h == 0 ? psBpmHalf : psBpmDouble)) continue;
            const float o = get(fxIdx(fsTsBpm, ci)), v = h == 0 ? o * 0.5f : o * 2.0f;
            char t[96];
            if (v < 40.0f || v > 240.0f) std::snprintf(t, sizeof t, "Orig BPM %.1f: %s would leave 40..240", o, h == 0 ? "/ 2" : "x 2");
            else
            {
                setPlain(fxIdx(fsTsBpm, ci), v); notifyHostParameterChanged(fxIdx(fsTsBpm, ci));
                std::snprintf(t, sizeof t, "Orig BPM %.1f -> %.1f", o, v);
            }
            { std::lock_guard<std::mutex> l(kitMx_); tsGuessText_ = t; }
            tsGuessUntil_ = now + std::chrono::seconds(3);
        }
        if (took(psTsGuess))
        {
            const int k = (int)std::lround(get(pidx(pSample, ci)));
            double bpm = k >= 1 && k <= (int)files_.size() ? bpmFromName(baseName(files_[(size_t)k - 1])) : 0.0;
            char how[48] = "from the name";
            if (bpm <= 0.0)
            {
                const Sample* sm = published_[ci].load(std::memory_order_acquire);
                const double sr = sampleRate_.load() > 0.0f ? (double)sampleRate_.load() : 44100.0;
                if (sm && sm->frames > 0)
                {
                    const double len = std::fabs((double)get(pidx(pEnd, ci)) - (double)get(pidx(pStart, ci))) * sm->frames / sr;
                    double best = 0.0;
                    for (int bars = 1; bars <= 16; bars *= 2)
                    {
                        const double v = 240.0 * bars / std::max(0.05, len);
                        if (v >= 40.0 && v <= 240.0 && (best == 0.0 || std::fabs(v - 120.0) < std::fabs(best - 120.0))) { best = v; std::snprintf(how, sizeof how, "= %d bar%s", bars, bars > 1 ? "s" : ""); }
                    }
                    bpm = best;
                }
            }
            if (bpm > 0.0) { setPlain(fxIdx(fsTsBpm, ci), (float)bpm); notifyHostParameterChanged(fxIdx(fsTsBpm, ci)); }
            char t[96]; if (bpm > 0.0) std::snprintf(t, sizeof t, "Orig BPM %.1f (%s)", bpm, how); else std::snprintf(t, sizeof t, "no tempo found");
            { std::lock_guard<std::mutex> l(kitMx_); tsGuessText_ = t; }
            tsGuessUntil_ = now + std::chrono::seconds(3);
        }
        if (now < tsTextAt_) return;
        tsTextAt_ = now + std::chrono::milliseconds(300);
        const std::string t = tsInfoText();
        if (t != tsLastText_) { tsLastText_ = t; tsSeq_ = (tsSeq_ + 1) % 100000; set(kTsInfo, (float)tsSeq_); notifyHostParameterChanged(kTsInfo); }
        const std::string r = tsRegionText();
        if (r != tsLastRegion_) { tsLastRegion_ = r; tsSeq_ = (tsSeq_ + 1) % 100000; set(kTsRegion, (float)tsSeq_); notifyHostParameterChanged(kTsRegion); }
    }
    std::string tsInfoText() const
    {
        if (std::chrono::steady_clock::now() < tsGuessUntil_) { std::lock_guard<std::mutex> l(kitMx_); return tsGuessText_; }
        const int ci = std::min(std::max(curInst_.load(), 0), kInst - 1);
        if (get(fxIdx(fsTsMode, ci)) < 0.5f) return "Stretch Off: the pad plays at its own speed";
        const double o = std::max(20.0, (double)get(fxIdx(fsTsBpm, ci)));
        char b[96]; std::snprintf(b, sizeof b, "Tempo %.1f / Orig %.1f = speed x%.3f", blockTempo_, o, blockTempo_ / o);
        return b;
    }
    // 0.34: the picture of the effect page shown (90 columns, heights 0..1; bars from the floor, or a line)
    static int xcolIdx(int c) { return c < 90 ? kXCol0 + c : kXColX0 + (c - 90); }   // 0.39: 96 columns (12 per beat)
    void drawCols(const double* y, bool bars, bool force)
    {
        for (int c = 0; c < kXCols; ++c)
        {
            const double v = std::min(1.0, std::max(0.0, y[c])) * (kGLevels - 1);
            int lo, hi;
            if (bars) { if (y[c] <= 0.0) { setDisplay(xcolIdx(c), 0, force); continue; } lo = 0; hi = (int)std::lround(v); }
            else
            {
                const double a = c > 0 ? 0.5 * (std::min(1.0, std::max(0.0, y[c - 1])) * (kGLevels - 1) + v) : v;
                const double b = c + 1 < kXCols ? 0.5 * (std::min(1.0, std::max(0.0, y[c + 1])) * (kGLevels - 1) + v) : v;
                lo = (int)std::lround(std::min({a, b, v})); hi = (int)std::lround(std::max({a, b, v}));
            }
            lo = std::min(std::max(lo, 0), kGLevels - 1); hi = std::min(std::max(hi, lo), kGLevels - 1);
            setDisplay(xcolIdx(c), 1 + hi * (hi + 1) / 2 + lo, force);
        }
    }
    void drawEffect(int pg, bool force)
    {
        double y[kXCols] = {};
        char info[192];
        const double bpm = blockTempo_;
        int ruler = 0;
        // smallest time ruler that holds `need` seconds
        auto pickSpan = [&](double need) { int f = 0; while (f + 1 < (int)(sizeof(kRulerSec) / sizeof(kRulerSec[0])) && kRulerSec[f] < need) ++f; ruler = 2 + f; return kRulerSec[f]; };
        if (pg == pgDelay)
        {   // echoes: bar height = echo level (dB scale, -48..0). Sync: over 2 bars (ruler in bars.beats); Free: a time ruler
            const bool sync = get(kDlySync) >= 0.5f;
            const double sec = dlySeconds(), fb = get(kDlyFb) * 0.01, lv = get(kDlyLevel) * 0.01, pre = dlyPreMsNow() * 0.001;   // 0.57: pre-delay
            int audible = 1; for (double a = lv * std::max(fb, 0.0); a > 0.004 && audible < 64; a *= std::max(fb, 0.0)) ++audible;
            double span;
            if (sync) { span = 8.0 * 60.0 / std::max(20.0, bpm); ruler = 1; }
            else span = pickSpan(pre + sec * (std::min(audible, 8) + 0.5));
            double a = lv; int n = 0;
            for (double t = pre + sec; t < span && a > 0.004; t += sec, a *= std::max(fb, 0.0), ++n)
            {
                const int c = std::min(kXCols - 1, (int)std::lround(t / span * kXCols));
                y[c] = std::max(y[c], 1.0 + 20.0 * std::log10(std::max(a, 1e-6)) / 48.0);
                if (fb <= 0.0) { ++n; break; }
            }
            static const char* nm[13] = {"1/32", "1/16T", "1/16", "1/8T", "1/16D", "1/8", "1/4T", "1/8D", "1/4", "1/4D", "1/2", "1/2D", "1 bar"};
            const int ti = dlyDivOf(get(kDlyMs));
            char pres[48] = "";
            if (pre > 0.0005) { if (sync) std::snprintf(pres, sizeof pres, "   pre %s", revPreName(dlyPreDivOf(get(kDlyPre)))); else std::snprintf(pres, sizeof pres, "   pre %.0f ms", pre * 1000.0); }
            if (sync)
                std::snprintf(info, sizeof info, "%s = %.0f ms at %.1f BPM%s   %d echoes over 2 bars%s", nm[ti], sec * 1000.0, bpm, pres, n, get(kDlyPing) >= 0.5f ? "   ping-pong" : "");
            else
                std::snprintf(info, sizeof info, "%.0f ms (= %.2f beat at %.1f BPM)%s   %d echoes over %.2g s%s", sec * 1000.0, sec * bpm / 60.0, bpm, pres, n, span,
                              get(kDlyPing) >= 0.5f ? "   ping-pong" : "");
            drawCols(y, true, force);
        }
        else if (pg == pgScA || pg == pgScB)
        {   // 0.38: the CC value (Min..Max) after one hit at the start, over 2 bars (Len Mode Sync) or a time ruler (ms)
            const int g = pg == pgScA ? 0 : 1;
            const double sr = 44100.0;
            const tk::ScSettings st = scSettings(g, sr);
            const bool sync = get(scIdx(g, scLenMode)) >= 0.5f;
            const double span = sync ? 8.0 * 60.0 / std::max(20.0, bpm) : pickSpan(st.total / sr * 1.1);
            scSpanSec_[g] = span;
            if (sync) ruler = 1;
            const double mn = get(scIdx(g, scMin)), mx = get(scIdx(g, scMax));
            for (int c = 0; c < kXCols; ++c)
            {
                const double t = (c + 0.5) / kXCols * span;
                y[c] = (mx + (mn - mx) * tk::scCurveAt(st, t, sr)) / 127.0;
            }
            const int pad = (int)std::lround(get(scIdx(g, scPad)));
            int ducked = 0; for (int k = 0; k < kInst; ++k) { const int d = (int)std::lround(get(kDuck0 + k)); if (d == 3 || d == g + 1) ++ducked; }
            static const char* fxn[6] = {"no effect", "Delay", "Reverb", "Chorus", "Delay + Reverb", "all effects"};
            const bool cc = scCcActive(g);
            char ccs[96];
            if (cc)
            {
                const int num = (int)std::lround(get(scIdx(g, scOutCc))), ch = (int)std::lround(get(scIdx(g, scOutCh)));
                std::string used = scCcUse(g, ch, num);
                std::snprintf(ccs, sizeof ccs, "CC %d ch %d %s", num, ch, used.empty() ? "(free)" : ("(ALSO " + used + ")").c_str());
            }
            else std::snprintf(ccs, sizeof ccs, "no CC");
            if (pad <= 0) std::snprintf(info, sizeof info, "Pad Off: the sidechain never starts");
            else std::snprintf(info, sizeof info, "pad %d, %.0f ms -> %s, %d pad%s ducked, %s", pad, st.total / sr * 1000.0, ccs, ducked, ducked == 1 ? "" : "s",
                          fxn[std::min(std::max((int)std::lround(get(scIdx(g, scDuckFx))), 0), 5)]);
            drawCols(y, false, force);
        }
        else if (pg == pgReverb)
        {   // level of the tail (dB, 0..-60) over a time ruler that holds the pre-delay and the decay
            const double size = revSizeNow(), rt = tk::FdnReverb::rt60Of(std::min(std::max((int)std::lround(get(kRevType)), 0), 4), size), pre = revPreMsNow() * 0.001;
            double span;
            if (revSync())   // 0.55: a ruler in bars.beats.ticks: 1, 2, 4 or 8 bars
            {
                const double beat = 60.0 / std::max(20.0, bpm), need = (pre + rt * 1.05) / beat;
                int k = 0; while (k < 3 && kRulerBars[k] * 4.0 < need) ++k;
                span = kRulerBars[k] * 4.0 * beat; ruler = kRulerBar0 + k;
            }
            else span = pickSpan(pre + rt * 1.05);
            const bool frozen = get(kRevFreeze) >= 0.5f;   // 0.57: the tail holds
            for (int c = 0; c < kXCols; ++c)
            {
                const double t = (c + 0.5) / kXCols * span;
                y[c] = t < pre ? 0.0 : frozen ? 1.0 : 1.0 - (t - pre) / rt;   // -60 dB at RT60
            }
            if (frozen) std::snprintf(info, sizeof info, "FREEZE: the tail holds (no new sound goes in)   decay when released %.2f s", rt);
            else if (revSync()) std::snprintf(info, sizeof info, "Sync: decay %s (%.2f s at %.1f BPM)   pre-delay %s (%.0f ms)", revDecName(revDecDivOf(get(kRevSize))), rt, bpm, revPreName(revPreDivOf(get(kRevPre))), pre * 1000.0);
            else std::snprintf(info, sizeof info, "decay to -60 dB in %.2f s (%.1f beats at %.1f BPM)   pre-delay %.0f ms", rt, rt * bpm / 60.0, bpm, pre * 1000.0);
            drawCols(y, true, force);
        }
        else
        {   // 0.57: the delay of the left voice (0 at the bottom, the top = the most it can reach) over a time ruler that holds
            // two cycles (Sync: a ruler in bars), as the delay and the reverb
            const int mode = choModeNow();
            const bool fl = mode == 1, sync = get(kChoSync) >= 0.5f;
            const double base = tk::StereoChorus::baseMs(fl), dep = tk::StereoChorus::depthMs(fl) * get(kChoDepth) * 0.01, hz = choHzNow();
            const double cyc = 1.0 / std::max(0.01, hz), top = tk::StereoChorus::baseMs(fl) + tk::StereoChorus::depthMs(fl);
            double span;
            if (sync)
            {
                const double beat = 60.0 / std::max(20.0, bpm), need = 2.0 * cyc / beat;
                int k = 0; while (k < 3 && kRulerBars[k] * 4.0 < need) ++k;
                span = kRulerBars[k] * 4.0 * beat; ruler = kRulerBar0 + k;
            }
            else span = pickSpan(2.0 * cyc);
            const double lo = tk::StereoChorus::phaserLoHz(), hi = tk::StereoChorus::phaserHiHz(get(kChoDepth) * 0.01f), hiMax = tk::StereoChorus::phaserHiHz(1.0f);
            for (int c = 0; c < kXCols; ++c)
            {
                const double t = (c + 0.5) / kXCols * span, sv = std::sin(2.0 * tk::kPi * t * hz);
                if (mode == 2)   // the all-pass corner, on a log scale from 200 Hz to the most it can reach
                    y[c] = std::min(1.0, std::max(0.02, std::log(lo * std::pow(hi / lo, 0.5 + 0.5 * sv) / lo) / std::log(hiMax / lo)));
                else y[c] = std::min(1.0, std::max(0.02, (base + dep * sv) / top));
            }
            char sp[40];
            if (sync) std::snprintf(sp, sizeof sp, "%s (%.2f s)", kLfoRateNames[choRateOf(get(kChoSpeed))], cyc); else std::snprintf(sp, sizeof sp, "%.2f s", cyc);
            const bool rich = get(kChoRich) >= 0.5f;
            if (mode == 2)
                std::snprintf(info, sizeof info, "PHASER%s: %d stages, notches swept %.0f Hz .. %.0f Hz, one cycle %s   right %.0f deg later", rich ? " rich" : "", rich ? 8 : 4, lo, hi, sp, 90.0 * get(kChoWidth) * 0.01);
            else
                std::snprintf(info, sizeof info, "%s%s: voice %.1f ms +- %.1f ms, one cycle %s   right voice %.0f deg later", fl ? "FLANGER" : "CHORUS", rich ? " rich" : "", base, dep, sp, 90.0 * get(kChoWidth) * 0.01);
            drawCols(y, false, force);
        }
        setDisplay(kXRuler, ruler, force);
        bool changed;
        { std::lock_guard<std::mutex> l(kitMx_); changed = xInfo_ != info; if (changed) xInfo_ = info; }
        if (changed || force) { xSeq_ = (xSeq_ + 1) % 100000; set(kXInfo, (float)xSeq_); notifyHostParameterChanged(kXInfo); }
    }
    // 0.34: the region between Start and End as bars . beats . ticks (4/4, 960 ticks a beat) at Orig BPM
    std::string tsRegionText() const
    {
        const int ci = std::min(std::max(curInst_.load(), 0), kInst - 1);
        const Sample* sm = published_[ci].load(std::memory_order_acquire);
        const double sr = sampleRate_.load() > 0.0f ? (double)sampleRate_.load() : 44100.0;
        if (!sm || sm->frames <= 0) return "no sample";
        const double sec = std::fabs((double)get(pidx(pEnd, ci)) - (double)get(pidx(pStart, ci))) * sm->frames / sr;
        const double bpm = std::max(20.0, (double)get(fxIdx(fsTsBpm, ci)));
        const long ticks = std::lround(sec * bpm / 60.0 * 960.0);
        const long bars = ticks / (4 * 960), beats = (ticks / 960) % 4, tk = ticks % 960;
        char b[128];
        std::snprintf(b, sizeof b, "Start-End: %ld bar%s %ld beat%s %ld ticks  (%ld.%ld.%03ld)  %.3f s at %.1f BPM",
                      bars, bars == 1 ? "" : "s", beats, beats == 1 ? "" : "s", tk, bars, beats, tk, sec, bpm);
        return b;
    }
    void updateFxDisplay(std::chrono::steady_clock::time_point now)
    {
        if (stateLoaded_.load(std::memory_order_acquire)) return;
        bool force = false;
        if (fxPageOpened_.exchange(false, std::memory_order_acq_rel))
        { force = true; fxFlipAt_[0] = now + std::chrono::milliseconds(250); fxFlipAt_[1] = now + std::chrono::milliseconds(900); }
        for (auto& t : fxFlipAt_) if (t.time_since_epoch().count() != 0 && now >= t) { t = {}; force = true; }
        const bool redrawNow = fxRedrawNow_.exchange(false, std::memory_order_acq_rel);   // 0.55.2: a view turned
        const int pg = page_.load(std::memory_order_acquire);
        const bool onFx = pg >= pgFilter && pg <= pgScB;
        if (now >= fxResend_) { if (onFx) force = true; fxResend_ = now + std::chrono::seconds(3); }
        if (force) forceFlip_ = !forceFlip_;
        const int ci = std::min(std::max(curInst_.load(), 0), kInst - 1);
        // 0.32: curves and meters, only for the page shown (about 15 times a second)
        if (force || redrawNow || now >= fxCurveAt_)
        {
            fxCurveAt_ = now + std::chrono::milliseconds(66);
            const bool freshC = liveInst_.load(std::memory_order_acquire) == ci;
            const double sr = sampleRate_.load() > 0.0f ? (double)sampleRate_.load() : 44100.0;
            if (pg == pgFilter || pg == pgUnknown)
            {
                const int ft = (int)std::lround(get(fxIdx(fsType, ci)));
                const double fcut = freshC ? (double)liveCut_.load() : (double)get(fxIdx(fsCut, ci));
                const float rs = freshC ? liveRes_.load() : get(fxIdx(fsRes, ci)) * 0.01f;
                drawCurve(kFCol0, [&](double f) { return ft == tk::ftOff ? 0.0 : tk::Filter::responseDb(ft, fcut, rs, f, sr); }, 24.0, -36.0, force);
            }
            if (pg == pgEq || pg == pgUnknown)
            {
                for (int b = 0; b < 4; ++b)
                {
                    const float mf = freshC ? liveMod_[ldEq1F + b].load() : 0.0f, mg = freshC ? liveMod_[ldEq1G + b].load() : 0.0f;
                    eqView_.set(b, (int)std::lround(get(fxIdx(fsEq0 + 4 * b, ci))), (double)get(fxIdx(fsEq0 + 4 * b + 1, ci)) * std::exp2(3.0 * mf),
                                (double)get(fxIdx(fsEq0 + 4 * b + 2, ci)), std::min(24.0, std::max(-24.0, (double)get(fxIdx(fsEq0 + 4 * b + 3, ci)) + 18.0 * mg)), sr);
                }
                drawCurve(kQCol0, [&](double f) { return eqView_.responseDb(f, sr); }, 18.0, -18.0, force);
            }
            if (pg == pgDelay || pg == pgReverb || pg == pgChorus || pg == pgScA || pg == pgScB) drawEffect(pg, force);
            if (pg == pgMixer || pg == pgUnknown)
                for (int k = 0; k < kInst; ++k)
                {
                    const float pk = meterVal_[k].load(std::memory_order_relaxed);
                    const double db = pk > 1e-6f ? 20.0 * std::log10((double)pk) : -120.0;
                    const int fr = db <= -48.0 ? 0 : std::min(kMeterFrames - 1, 1 + (int)((db + 48.0) / 51.0 * (kMeterFrames - 2)));
                    setDisplay(kMeter0 + k, fr, force && pg == pgMixer);
                }
        }
        setDisplay(kIcFType, std::lround(get(fxIdx(fsType, ci))), force);
        for (int b = 0; b < 4; ++b) setDisplay(kIcEq0 + b, std::lround(get(fxIdx(fsEq0 + 4 * b, ci))), force);
        for (int l = 0; l < kNumLfo; ++l) setDisplay(kIcWave0 + l, std::lround(get(fxIdx(lfoSet(l, lfWave), ci))), force);
        if (now < fxLiveAt_ && !force) return;
        fxLiveAt_ = now + std::chrono::milliseconds(33);
        const bool fresh = liveInst_.load(std::memory_order_acquire) == ci;
        // live cutoff: position on a 20 Hz..20 kHz log ruler
        const float fc = fresh ? liveCut_.load() : get(fxIdx(fsCut, ci));
        setHandle(kCutMark, std::log(std::max(20.0f, std::min(20000.0f, fc)) / 20.0f) / std::log(1000.0f), force);
        for (int l = 0; l < kNumLfo; ++l)
        {
            const float ph = fresh ? livePhase_[l].load() : 0.0f, raw = fresh ? liveRaw_[l].load() : 0.0f;
            setHandle(kLfoX0 + l, ph, force);
            setHandle(kLfoY0 + l, 0.5 * (1.0 + std::min(1.0f, std::max(-1.0f, raw))), force);
        }
        // live texts (10 a second): a new value (a counter) when the text changes, so that the MPC asks for it again
        if (now < fxTextAt_ && !force) return;
        fxTextAt_ = now + std::chrono::milliseconds(100);
        std::string t = liveCutText();
        if (t != liveText_[0] || force) { liveText_[0] = t; liveSeq_ = (liveSeq_ + 1) % 100000; set(kCutLive, (float)liveSeq_); notifyHostParameterChanged(kCutLive); }
        for (int l = 0; l < kNumLfo; ++l)
        {
            t = liveLfoText(l);
            if (t != liveText_[1 + l] || force) { liveText_[1 + l] = t; liveSeq_ = (liveSeq_ + 1) % 100000; set(kLfoLive0 + l, (float)liveSeq_); notifyHostParameterChanged(kLfoLive0 + l); }
        }
    }

    void updateWave(std::chrono::steady_clock::time_point now)
    {
        const int ci = std::min(std::max(curInst_.load(), 0), kInst - 1);
        const Sample* sm = published_[ci].load(std::memory_order_acquire);
        if (stateLoaded_.load(std::memory_order_acquire)) return;   // a state was just loaded: wait for syncEditor to take it

        if (waveFromLoad_)
        {
            // After a state load: take the picture and the handles as they are; recompute only when something changes.
            waveFromLoad_ = false;
            viewPad_ = -1;   // 0.56: the view in the state is the one of the pad shown; the others start on the whole sound
            for (auto& v : padView_) std::copy(std::begin(kViewWhole), std::end(kViewWhole), v.begin());
            for (int c = 0; c < kWCols; ++c)
            {
                shownCol_[c] = (int)std::lround(get(kWaveCol0 + c)); shownCol_[kWCols + c] = (int)std::lround(get(kEnvCol0 + c));
                shownEnvG_[c] = (int)std::lround(get(kEGWave0 + c)); shownEnvG_[kWCols + c] = (int)std::lround(get(kEGEnv0 + c));
                wantWave_[c] = shownCol_[c]; wantEnv_[c] = shownCol_[kWCols + c];
                wantEGWave_[c] = shownEnvG_[c]; wantEGEnv_[c] = shownEnvG_[kWCols + c];
            }
            lastFine_[0] = getNormalised(kSFine); lastFine_[1] = getNormalised(kEFine);
            loadKeyPending_ = true;
            nextResend_ = now + std::chrono::milliseconds(800);
            recheckAt_ = now + std::chrono::milliseconds(1200);   // then check the pictures against the sound (0.19.1)
            flipAt_[0] = flipAt_[1] = {}; flipping_ = false;
            return;
        }

        // a page was opened (the MPC asked for its probe text), or the safety resend is due: report the whole picture
        // Redraw (0.18): Hair = report again with a hair of change; Flip = when a page opens, every column first shows
        // another frame for 60 ms, then its own (the MPC redraws what really changes); Flip 3s = also every 3 s;
        // Rebuild = when a page opens, ask the MPC to rebuild the page (once, then quiet for 2 s).
        const int redraw = (int)std::lround(get(kRedraw));
        bool force = false, flip = false;
        // 0.19.1: the pictures taken from a loaded project may be stale (saved by another version, or before a sample
        // was there): 1.2 s after a load they are computed again; only the columns that differ are rewritten.
        if (recheckAt_.time_since_epoch().count() != 0 && now >= recheckAt_ && sm == nullptr && get(pidx(pSample, ci)) >= 0.5f)
            recheckAt_ = now + std::chrono::milliseconds(300);   // its sample is still loading: check once it is there
        if (recheckAt_.time_since_epoch().count() != 0 && now >= recheckAt_)
        {
            recheckAt_ = {};
            graphKey_[0].clear(); graphKey_[1].clear(); dispKey_.clear(); pwSample_ = nullptr; pwW_ = -1.0;
            for (double& k : peKey_) k = -1.0;
        }
        // 0.19.1: the MPC seems to draw a page before its pictures are ready and then only redraws what changes, so
        // the flip is done 0.25 s and 0.9 s after the page opened (not at once).
        for (auto& t : flipAt_)
            if (t.time_since_epoch().count() != 0 && now >= t) { t = {}; flip = true; force = true; }
        if (pageOpened_.exchange(false, std::memory_order_acq_rel))
        {
            force = true;
            // Flip x2: 0.25 s and 0.9 s after the page opens; Flip x1: once, 0.5 s after; Flip 1 col (default): x2 but a single
            // column of each picture (if the MPC then redraws the whole picture, nothing visible blinks)
            if (redraw == 1 || redraw == 3) { flipAt_[0] = now + std::chrono::milliseconds(250); flipAt_[1] = now + std::chrono::milliseconds(900); }
            if (redraw == 2) flipAt_[0] = now + std::chrono::milliseconds(500);
        }
        if (now >= nextResend_)   // 0.32: only while WAVE / VOL ENV is the page shown (or not known yet)
        {
            const int pg = page_.load(std::memory_order_acquire);
            if (pg == pgUnknown || pg == pgWave || pg == pgEnv || pg == pgStretch) force = true;
            nextResend_ = now + std::chrono::seconds(3);
        }
        if (force) forceFlip_ = !forceFlip_;
        if (flip) { flipping_ = true; flipUntil_ = now + std::chrono::milliseconds(100); }

        Region g = regionOf(ci, sm);
        EnvShape e = envOf(ci, g.outMs);

        padViews(ci);   // 0.56

        // ---- Start Pos / End Pos knobs: Start / End as positions in the WAVE view (finer when zoomed in) ----
        {
            double v0, vw; viewOf(kWZoom, kWPos, v0, vw, spanOf(g));
            const int fp[2] = { kSFine, kEFine }; const Page pp[2] = { pStart, pEnd };
            for (int k = 0; k < 2; ++k)
            {
                const float n = getNormalised(fp[k]);
                if (lastFine_[k] >= 0.0f && std::fabs(n - lastFine_[k]) > 5e-6f)   // turned by the user
                {
                    const double u = v0 + (double)n * vw;
                    setPlain(pidx(pp[k], ci), (float)std::min(1.0, std::max(0.0, fileOf(g, std::min(u, spanOf(g))))));
                    lastFine_[k] = n;
                }
            }
            g = regionOf(ci, sm); e = envOf(ci, g.outMs);
        }

        // ---- touches, page WAVE (time axis, mirrored file with Reverse) ----
        for (int p = 0; p < 15; ++p) readTouch(p, touch_[p]);   // pad 15 is read by the browser
        const double spanW = spanOf(g);
        zoomX(touch_[0], kWZoom, kWPos, spanW);
        zoomY(touch_[1], kWYZoom);
        panX(touch_[13], kWZoom, kWPos, spanW);
        {
            double v0, vw; viewOf(kWZoom, kWPos, v0, vw, spanW);
            const double hx[2] = { (axisOf(g, get(pidx(pStart, ci))) - v0) / vw, (axisOf(g, get(pidx(pEnd, ci))) - v0) / vw };
            // S and E share a row; S first when it is on the left (normal), E first with Reverse
            const bool sFirst = hx[0] <= hx[1];
            const double ord[2] = { sFirst ? hx[0] : hx[1], sFirst ? hx[1] : hx[0] };
            const double nx = dragRow(touch_[2], ord, 2);
            if (nx >= 0.0)
            {
                const bool isS = (touch_[2].which == 0) == sFirst;
                const double f = std::min(1.0, std::max(0.0, fileOf(g, std::min(v0 + nx * vw, spanW))));
                setPlain(pidx(isS ? pStart : pEnd, ci), (float)f);
            }
        }
        // ---- touches, page VOL ENV (time axis frozen while something is held) ----
        zoomY(touch_[5], kEYZoom);
        g = regionOf(ci, sm); e = envOf(ci, g.outMs);
        const bool holding = touch_[4].grabbed || touch_[6].grabbed || touch_[14].grabbed;
        if (!holding || envSpan_ <= 0.0) envSpan_ = envSpanMs(e, g.outMs);
        zoomX(touch_[4], kEZoom, kEPos);
        panX(touch_[14], kEZoom, kEPos);
        {
            double v0, vw; viewOf(kEZoom, kEPos, v0, vw);
            const double T = envSpan_;
            auto toX = [&](double ms) { return (ms / T - v0) / vw; };
            auto toMs = [&](double x) { return (v0 + x * vw) * T; };
            // A, D, S (end of the sustain), R on one row, always in this order: each is the previous plus its time
            const double hx[4] = { toX(e.a), toX(e.a + e.d), toX(e.relStart), toX(e.relStart + e.r) };
            const double nx = dragRow(touch_[6], hx, 4);
            if (nx >= 0.0)
            {
                const double ms = toMs(nx);
                switch (touch_[6].which)
                {
                    case 0: setPlain(pidx(pAttack, ci), (float)std::max(0.0, ms)); break;
                    case 1: setPlain(pidx(pDecay, ci), (float)std::max(0.0, ms - e.a)); break;
                    case 2: setPlain(kSusTime0 + ci, (float)std::min((double)kSusInf - 1.0, std::max(0.0, ms - e.a - e.d))); break;
                    case 3: setPlain(pidx(pRelease, ci), (float)std::max(0.0, ms - e.relStart)); break;
                    default: break;
                }
                e = envOf(ci, g.outMs);
            }
            const double ns = dragY(touch_[9], e.s);
            if (ns >= 0.0) setPlain(pidx(pSustain, ci), (float)ns);
            const int cp[3] = { cidx(cAttack, ci), cidx(cDecay, ci), cidx(cRelease, ci) };
            for (int k = 0; k < 3; ++k)
            {
                const double nc = dragY(touch_[10 + k], (get(cp[k]) + 1.0) * 0.5);
                if (nc >= 0.0) setPlain(cp[k], (float)(nc * 2.0 - 1.0));
            }
        }

        // ---- handles, lines, dB labels and Start / End Pos (display): rewritten only when what they show changed ----
        g = regionOf(ci, sm); e = envOf(ci, g.outMs);
        const double gainLin = std::pow(10.0, (double)get(kGainBase + ci) / 20.0);
        if (sm && sm->frames >= 2) filePeakOf(sm);
        std::vector<double> dk = { (double)ci, (double)get(pidx(pStart, ci)), (double)get(pidx(pEnd, ci)), g.dir, g.inc, e.a, e.d, e.r, e.relStart,
                                   (double)get(kWZoom), (double)get(kWPos), (double)get(kEZoom), (double)get(kEPos),
                                   (double)get(kWYZoom), (double)get(kEYZoom), envSpan_, (double)filePeak_, (double)(sm != nullptr), (double)e.relOn };
        if (loadKeyPending_) dispKey_ = dk;
        if (force || dk != dispKey_)
        {
            const bool f2 = force && dk == dispKey_;   // nothing changed: only report again
            dispKey_ = dk;
            double v0, vw; viewOf(kWZoom, kWPos, v0, vw, spanOf(g));
            const double xs = (axisOf(g, get(pidx(pStart, ci))) - v0) / vw, xe = (axisOf(g, get(pidx(pEnd, ci))) - v0) / vw;
            setHandle(kHS, xs, f2);
            setHandle(kHE, xe, f2);
            // Start Pos / End Pos follow the handles (unless the user is turning them: then they already match)
            for (int k = 0; k < 2; ++k)
            {
                const int fp = k ? kEFine : kSFine;
                const double x = std::min(1.0, std::max(0.0, k ? xe : xs));
                if (std::fabs(getNormalised(fp) - (float)x) > 2e-5f) { setNormalised(fp, (float)x); notifyHostParameterChanged(fp); }
                else if (f2) notifyHostParameterChanged(fp);
                lastFine_[k] = getNormalised(fp);
            }
            double w0, ww; viewOf(kEZoom, kEPos, w0, ww);
            const double T = envSpan_;
            setHandle(kHA, (e.a / T - w0) / ww, f2);
            setHandle(kHD, ((e.a + e.d) / T - w0) / ww, f2);
            setHandle(kHSus, (e.relStart / T - w0) / ww, f2);
            setHandle(kHR, ((e.relStart + e.r) / T - w0) / ww, f2);
            setHandle(kHES, (0.0 - w0) / ww, f2);
            setHandle(kHEE, (g.outMs / T - w0) / ww, f2);
            // WAVE: ends of the attack, decay, sustain and release inside the played region (off to the left otherwise)
            {
                // a line with nothing to show hides under the white Start line (drawn over the amber ones)
                auto wx = [&](double ms, bool on) {
                    if (!on || ms >= g.outMs) return xs;
                    const double f = g.playStart + g.dir * ms * 44.1 * g.inc / g.F;
                    return (axisOf(g, f) - v0) / vw;
                };
                setHandle(kWAtt, wx(e.a, e.a > 0.0), f2);
                setHandle(kWDec, wx(e.a + e.d, e.d > 0.0), f2);
                setHandle(kWSus, wx(e.relStart, e.relOn), f2);
                setHandle(kWRel, wx(e.relStart + e.r, e.relOn), f2);
            }
            // dB at the top edge of the picture, and at the guide lines (half and quarter of the height)
            // the waveform is drawn after Gain, so the top edge is worth the file's peak / zoom, in level after Gain
            const double peak = sm && sm->frames >= 2 ? filePeak_ : 1.0;
            const double topW = 20.0 * std::log10(std::max(1e-6, peak / (double)get(kWYZoom)));
            const double topE = 20.0 * std::log10(std::max(1e-6, peak / (double)get(kEYZoom)));
            for (int k = 0; k < 3; ++k)
            {
                setDisplay(kDbW0 + k, topW - 6.0206 * k, f2);
                setDisplay(kDbE0 + k, topE - 6.0206 * k, f2);
            }
        }

        // ---- playhead (0.26): where the newest voice of Cur Inst is, while the transport is stopped ----------------
        if (now - lastPlayDraw_ >= std::chrono::milliseconds(30))
        {
            lastPlayDraw_ = now;
            const bool on = playOn_.load(std::memory_order_acquire) && !playing_.load(std::memory_order_relaxed) && sm && sm->frames > 1;
            double xw, xe;
            double pv0, pvw; viewOf(kWZoom, kWPos, pv0, pvw, spanOf(g));
            double pw0, pww; viewOf(kEZoom, kEPos, pw0, pww);
            if (on)
            {
                xw = (axisOf(g, (double)playPos_.load() / (double)sm->frames) - pv0) / pvw;
                xe = ((double)playMs_.load() / envSpan_ - pw0) / pww;
            }
            else   // hidden under the white start lines
            {
                xw = (axisOf(g, get(pidx(pStart, ci))) - pv0) / pvw;
                xe = (0.0 - pw0) / pww;
            }
            setHandle(kWPlay, xw, false);
            setHandle(kEPlay, xe, false);
        }

        // ---- the two pictures ----
        const float yzW = get(kWYZoom) / (float)gainLin, yzE = get(kEYZoom) / (float)gainLin;   // height factor of a peak
        double v0, vw; viewOf(kWZoom, kWPos, v0, vw, spanOf(g));
        double w0, ww; viewOf(kEZoom, kEPos, w0, ww);
        std::vector<double> kw = { (double)ci, g.a, g.b, g.dir, g.inc, e.a, e.d, e.s, e.r, e.ac, e.dc, e.rc, (double)e.oneShot, v0, vw, yzW, e.relStart, (double)e.relOn };
        std::vector<double> ke = { (double)ci, g.a, g.b, g.dir, g.inc, e.a, e.d, e.s, e.r, e.ac, e.dc, e.rc, (double)e.oneShot, w0, ww, yzE, envSpan_, e.relStart, (double)e.relOn };
        if (loadKeyPending_) { graphKey_[0] = kw; graphKey_[1] = ke; graphSample_ = sm; loadKeyPending_ = false; }
        const bool sampleChanged = sm != graphSample_;
        if ((sampleChanged || kw != graphKey_[0]) && now - lastWaveCalc_ > std::chrono::milliseconds(12))
        {
            graphKey_[0] = kw; computeWavePage(sm, g, e, v0, vw, (float)(get(kWYZoom) * gainLin));
            lastWaveCalc_ = now;
        }
        if ((sampleChanged || ke != graphKey_[1]) && now - lastEnvCalc_ > std::chrono::milliseconds(12))
        {
            graphKey_[1] = ke; computeEnvPage(sm, g, e, w0, ww, (float)(get(kEYZoom) * gainLin), envSpan_);
            lastEnvCalc_ = now;
        }
        if (sampleChanged && graphKey_[0] == kw && graphKey_[1] == ke) graphSample_ = sm;

        // ---- report the columns that changed (all of them, with a hair of change, when forced) ----
        if (flipping_ && !flip && now < flipUntil_) return;   // columns show the other frame for a moment
        flipping_ = flipping_ && flip;
        // the flip shows a neighbour frame (one step of height, same colour), not an empty column: barely visible
        // (0.19.2: the 0.19.1 flip to an empty frame made the pictures blink)
        // 0.19.3: an empty column is left alone (nothing to draw; flipping it drew a dot or bar along the whole picture),
        // an envelope segment (frame = 1 + hi*(hi+1)/2 + lo) grows by one step at one end, never wraps.
        auto neighbour = [](int f, int levels) {
            if (levels > 0) { const int h = f % levels; return h > 0 ? f - 1 : -1; }      // wave: colour * levels + height
            if (f <= 0) return -1;                                                          // envelope: frame 0 = nothing
            int hi = 0; while ((hi + 1) * (hi + 2) / 2 <= f - 1) ++hi;
            int lo = f - 1 - hi * (hi + 1) / 2;
            if (lo > 0) --lo; else if (hi < kELevels - 1) ++hi; else return -1;
            return 1 + hi * (hi + 1) / 2 + lo;
        };
        // 0.19.4: the envelope strips lie over the waveform strips; when a waveform column is flipped the MPC redraws
        // that spot, envelope included, so an envelope column is flipped only where its waveform column is empty.
        const bool oneCol = redraw == 1;
        auto push = [&](int base, int n, const int* want, int* shown, int levels, const int* under) {
            bool flipped = false;
            for (int c = 0; c < n; ++c)
            {
                if (flip && ((under && under[c] % kWLevels > 0) || (oneCol && (flipped || under))))
                {
                    if (want[c] != shown[c]) { shown[c] = want[c]; set(base + c, (float)want[c]); notifyHostParameterChanged(base + c); }
                }
                else if (flip)   // another frame now; the real one at the next pass after flipUntil_ (shown = -1)
                {
                    const int nb = neighbour(want[c], levels);
                    if (nb < 0) { if (want[c] != shown[c]) { shown[c] = want[c]; set(base + c, (float)want[c]); notifyHostParameterChanged(base + c); } continue; }
                    set(base + c, (float)nb); notifyHostParameterChanged(base + c); shown[c] = -1; flipped = true;
                }
                else if (want[c] != shown[c]) { shown[c] = want[c]; set(base + c, (float)want[c]); notifyHostParameterChanged(base + c); }
                else if (force) nudgeAndNotify(base + c);
            }
        };
        push(kWaveCol0, kWCols, wantWave_, shownCol_, kWLevels, nullptr);
        push(kEnvCol0, kWCols, wantEnv_, shownCol_ + kWCols, 0, wantWave_);
        push(kEGWave0, kWCols, wantEGWave_, shownEnvG_, kWLevels, nullptr);
        push(kEGEnv0, kWCols, wantEGEnv_, shownEnvG_ + kWCols, 0, wantEGWave_);
    }

    void setPlain(int index, float plain) { set(index, std::min(param(index).max, std::max(param(index).min, plain))); }

    static int waveFrame(float peak, bool inside)
    {
        int h = (int)std::lround(std::min(1.0f, peak) * (kWLevels - 1));
        if (peak > 0.001f) h = std::max(h, 1);
        return (inside ? kWLevels : 0) + h;
    }
    // continuous curve: each column draws a segment from its level towards half-way to each neighbour
    static void envFrames(const int* lv, int* out)
    {
        for (int c = 0; c < kWCols; ++c)
        {
            out[c] = 0;
            if (lv[c] < 0) continue;
            int lo = lv[c], hi = lv[c];
            for (int d : {-1, 1})
            {
                const int n = c + d;
                if (n < 0 || n >= kWCols || lv[n] < 0) continue;
                const int half = (lv[c] + lv[n] + (lv[n] > lv[c] ? 1 : 0)) / 2;
                lo = std::min(lo, half); hi = std::max(hi, half);
            }
            out[c] = 1 + hi * (hi + 1) / 2 + lo;
        }
    }
    static int envLevelIndex(double l) { return (int)std::lround(std::min(1.0, std::max(0.0, l)) * (kELevels - 1)); }

    float peakOf(const Sample* sm, double fa, double fb)   // max |x| between two file fractions, over the file's peak
    {
        if (fb < fa) std::swap(fa, fb);
        const int F = sm->frames;
        const int a = std::max(0, (int)(fa * F)), b = std::min(F, std::max(a + 1, (int)(fb * F)));
        float pk = 0.0f;
        auto raw = [&](int i0, int i1) {
            for (int i = i0; i < i1; ++i)
            {
                pk = std::max(pk, std::fabs(sm->l[(size_t)i]));
                if (!sm->r.empty()) pk = std::max(pk, std::fabs(sm->r[(size_t)i]));
            }
        };
        // 0.23: whole blocks from the peak table (a long file no longer costs a full scan per column)
        const int ba = (a + kPkBlock - 1) / kPkBlock, bb = b / kPkBlock;
        if (!sm->pk.empty() && bb > ba)
        {
            raw(a, ba * kPkBlock);
            for (int k = ba; k < bb; ++k) pk = std::max(pk, sm->pk[(size_t)k]);
            raw(bb * kPkBlock, b);
        }
        else raw(a, b);
        return pk / filePeak_;
    }
    void filePeakOf(const Sample* sm)
    {
        if (sm == peakSample_) return;
        peakSample_ = sm;
        filePeak_ = sm->peak;   // 0.23: computed once, when the file is loaded
    }

    // WAVE: the axis u from v0 to v0 + vw (u = time, see axisOf); envelope over the played region
    void computeWavePage(const Sample* sm, const Region& g, const EnvShape& e, double v0, double vw, float yz)
    {
        if (!sm || sm->frames < 2) { for (int c = 0; c < kWCols; ++c) { wantWave_[c] = 0; wantEnv_[c] = 0; } return; }
        filePeakOf(sm);
        const double U = spanOf(g);
        if (sm != pwSample_ || v0 != pwV0_ || vw != pwW_ || g.rev != pwRev_ || g.inc != pwInc_)   // peaks: only when the file, the pitch or the view changes
        {
            pwSample_ = sm; pwV0_ = v0; pwW_ = vw; pwRev_ = g.rev; pwInc_ = g.inc;
            for (int c = 0; c < kWCols; ++c)
            {
                const double ua = v0 + (double)c / kWCols * vw, ub = std::min(U, v0 + (double)(c + 1) / kWCols * vw);
                peaksW_[c] = ua < U ? peakOf(sm, fileOf(g, ua), fileOf(g, ub)) : -1.0f;   // -1: after the end of the file
            }
        }
        int lv[kWCols];
        for (int c = 0; c < kWCols; ++c)
        {
            if (peaksW_[c] < 0.0f) { wantWave_[c] = 0; lv[c] = -1; continue; }
            const double f = fileOf(g, v0 + ((double)c + 0.5) / kWCols * vw);
            const bool inside = f >= g.a && f < g.b;
            wantWave_[c] = waveFrame(peaksW_[c] * yz, inside);
            const double t = g.dir * (f - g.playStart) * g.F / g.inc / 44.1;   // ms since the note started
            lv[c] = inside && envSounding(e, t) ? envLevelIndex(envLevelAt(e, t)) : -1;
        }
        envFrames(lv, wantEnv_);
    }

    // VOL ENV: time 0..T ms (view w0..w0 + ww of it); the sound as it is played and the whole envelope.
    void computeEnvPage(const Sample* sm, const Region& g, const EnvShape& e, double w0, double ww, float yz, double T)
    {
        const double pkey[8] = { g.playStart, g.dir, g.inc, g.outMs, w0, ww, T, g.F };
        bool samePk = sm == peSample_;
        for (int i = 0; i < 8; ++i) samePk = samePk && pkey[i] == peKey_[i];
        if (!samePk)   // peaks of the sound as played: only when the region, the pitch or the view changes
        {
            peSample_ = sm; for (int i = 0; i < 8; ++i) peKey_[i] = pkey[i];
            for (int c = 0; c < kWCols; ++c)
            {
                const double ta = (w0 + (double)c / kWCols * ww) * T, tb = (w0 + (double)(c + 1) / kWCols * ww) * T;
                float pk = 0.0f;
                if (sm && sm->frames >= 2 && ta < g.outMs)
                {
                    filePeakOf(sm);
                    const double fa = g.playStart + g.dir * ta * 44.1 * g.inc / g.F;
                    const double fb = g.playStart + g.dir * std::min(tb, g.outMs) * 44.1 * g.inc / g.F;
                    pk = peakOf(sm, std::max(0.0, std::min(fa, fb)), std::min(1.0, std::max(fa, fb)));
                }
                peaksE_[c] = pk;
            }
        }
        int lv[kWCols];
        for (int c = 0; c < kWCols; ++c)
        {
            const double tm = (w0 + ((double)c + 0.5) / kWCols * ww) * T;
            wantEGWave_[c] = waveFrame(peaksE_[c] * yz, tm < g.outMs);
            lv[c] = envSounding(e, tm) ? envLevelIndex(envLevelAt(e, tm)) : -1;
        }
        envFrames(lv, wantEGEnv_);
    }

    // a file of the list: a name in the samples folder, or an absolute path (added by the browser, 0.20)
    Sample* loadFile(const std::string& file, double maxSec = kMaxSampleSec, std::string* info = nullptr)
    {
        dsp::WavData w;
        const std::string path = !file.empty() && file[0] == '/' ? file : samplesDir_ + "/" + file;
        // 0.24: WAV, AIFF, FLAC, MP3, Ogg Vorbis (tk_audio.h); only the first maxSec seconds are decoded
        if (!tk::loadAudio(path, w, maxSec + 0.1) || w.numFrames() == 0) { mpc::log("MPCtakt: cannot load %s", path.c_str()); return nullptr; }
        if (info)
        {
            std::string fmt = tk::extOf(path); for (char& c : fmt) c = (char)std::toupper((unsigned char)c);
            char b[96]; std::snprintf(b, sizeof b, "%s   %.2f s   %.1f kHz   %s", fmt.c_str(), (double)w.numFrames() / w.sampleRate, w.sampleRate / 1000.0, w.numChannels() >= 2 ? "stereo" : "mono");
            *info = b;
        }
        const double sr = (double)sampleRate_.load();
        const double ratio = w.sampleRate / sr;
        size_t srcFrames = w.numFrames();
        const size_t maxSrc = (size_t)(maxSec * w.sampleRate);
        if (srcFrames > maxSrc) srcFrames = maxSrc;
        const size_t outFrames = (size_t)((double)srcFrames / ratio);
        if (outFrames < 2) return nullptr;
        std::unique_ptr<Sample> s(new Sample());
        const int nch = w.numChannels() >= 2 ? 2 : 1;
        s->l.resize(outFrames); if (nch == 2) s->r.resize(outFrames);
        for (size_t i = 0; i < outFrames; ++i)
        {
            const double p = (double)i * ratio; size_t i0 = (size_t)p; const double f = p - (double)i0;
            size_t i1 = std::min(i0 + 1, srcFrames - 1); if (i0 >= srcFrames) i0 = srcFrames - 1;
            s->l[i] = (float)(w.channels[0][i0] * (1.0 - f) + w.channels[0][i1] * f);
            if (nch == 2) s->r[i] = (float)(w.channels[1][i0] * (1.0 - f) + w.channels[1][i1] * f);
        }
        s->frames = (int)outFrames;
        buildPeaks(*s);
        return s.release();
    }

    // ---- audio thread -------------------------------------------------------------------------
    void killVoice(Voice& v)
    {
        if (v.active && v.smp) v.smp->refs.fetch_sub(1);
        v.active = false; v.smp = nullptr; v.env.reset(); v.stealLeft = 0;
    }

public:
    // Called by the entry wrapper (bottom of file) with the raw VST events, before the framework converts them:
    // remembers which note-ons the host flagged kVstMidiEventIsRealtime ("played live, not from a sequencer track").
    void noteRawEvents(const VstEvents* ev)
    {
        if (!ev) return;
        for (int i = 0; i < ev->numEvents; ++i)
        {
            const VstEvent* e = ev->events[i];
            if (!e || e->type != kVstMidiType) continue;
            const VstMidiEvent* m = reinterpret_cast<const VstMidiEvent*>(e);
            const uint8_t st = (uint8_t)m->midiData[0];
            if ((st & 0xF0) != 0x90 || m->midiData[2] == 0) continue;
            if (m->flags & kVstMidiEventIsRealtime)
            {
                const int c = liveCount_.load(std::memory_order_relaxed);
                if (c < kMaxLive) { live_[c].note = (uint8_t)m->midiData[1]; live_[c].offset = m->deltaFrames < 0 ? 0 : m->deltaFrames; live_[c].used = false; liveCount_.store(c + 1, std::memory_order_release); }
                liveSeen_.fetch_add(1, std::memory_order_relaxed);
            }
            else seqSeen_.fetch_add(1, std::memory_order_relaxed);
        }
    }
private:
    // 0.53.2 diagnostic: why the selected pad follows a note while playing. The audio thread fills a ring, the worker
    // writes the last 400 lines to Content/follow-log.txt (every 2 s when new). kind 0 note-on, 1 pressure, 2 note-off.
    struct FollowEv { uint32_t blk; int16_t pad, off, tickDist; uint8_t kind, why, onTick, live, playing, atZero; double ppq; };
    std::array<FollowEv, 256> fev_{}; std::atomic<uint32_t> fevW_{0}; uint32_t fevR_ = 0, blkCount_ = 0;
    std::vector<std::string> followLines_; bool followDirty_ = false; std::chrono::steady_clock::time_point followWriteAt_{}, followT0_ = std::chrono::steady_clock::now();
    void followLog(int kind, int pad, int off, int why, bool onTick, bool live, bool atZero)
    {
        const uint32_t w = fevW_.load(std::memory_order_relaxed);
        FollowEv& f = fev_[w % 256];
        f.blk = blkCount_; f.pad = (int16_t)pad; f.off = (int16_t)std::min(off, 32767); f.tickDist = (int16_t)tickDist_; f.kind = (uint8_t)kind; f.why = (uint8_t)why;
        f.onTick = onTick; f.live = live; f.playing = playing_.load(std::memory_order_relaxed); f.atZero = atZero; f.ppq = blockPpqValid_ ? blockPpq_ : -1.0;
        fevW_.store(w + 1, std::memory_order_release);
    }
    void followLine(const std::string& t)
    {
        char ts[24]; std::snprintf(ts, sizeof ts, "%9.3f ", std::chrono::duration<double>(std::chrono::steady_clock::now() - followT0_).count());
        followLines_.push_back(ts + t); if (followLines_.size() > 400) followLines_.erase(followLines_.begin(), followLines_.begin() + 100);
        followDirty_ = true;
    }
    void followDrain(std::chrono::steady_clock::time_point now)   // worker
    {
        static const char* const kWhyNames[9] = {"-", "Stopped", "Ofs 0", "Pressure", "Sel Note", "Flag", "Always", "Cur Pad", "Release"};
        const uint32_t w = fevW_.load(std::memory_order_acquire);
        if (w - fevR_ > 256) fevR_ = w - 256;
        for (; fevR_ != w; ++fevR_)
        {
            const FollowEv& f = fev_[fevR_ % 256];
            char b[200];   // 0.54: stopped too (the selection was said to be capricious)
            std::snprintf(b, sizeof b, "%s%s pad %02d  block %u  offset %d  ppq %.4f  tickDist %.1f  onTick %d  flag %d  padsAt0 %d  -> %s",
                          f.playing ? "" : "[stopped] ", f.kind == 0 ? "note on " : f.kind == 1 ? "pressure" : "note off", f.pad + 1, f.blk, f.off, f.ppq, f.tickDist / 10.0,
                          f.onTick, f.live, f.atZero, f.why < 9 ? kWhyNames[f.why] : "?");
            followLine(b);
        }
        if (followDirty_ && now >= followWriteAt_)
        {
            followWriteAt_ = now + std::chrono::seconds(2); followDirty_ = false;
            std::string t = "MPCtakt 0.54 follow diagnostic. Follow " + std::to_string((int)std::lround(get(kFollow)))
                            + " (0 Always, 1 Stopped, 2 Locked, 3 Pads), Pad Rule " + std::to_string((int)std::lround(get(kPadRule))) + " (0 Fast, 1 Safe)\n";
            for (const auto& l : followLines_) t += l + "\n";
#ifndef MPCTAKT_NO_ENTRY
            tk::writeFile(mpc::contentPath("follow-log.txt"), t);
#endif
        }
    }
    bool takeLive(const mpc::MidiEvent& e)
    {
        if (!e.isNoteOn()) return false;
        const int c = liveCount_.load(std::memory_order_acquire);
        for (int i = 0; i < c; ++i)
            if (!live_[i].used && live_[i].note == e.note() && std::abs(live_[i].offset - e.sampleOffset) <= 1) { live_[i].used = true; return true; }
        return false;
    }

    void handleMidi(const mpc::MidiEvent& e, bool live)
    {
        if (e.isNoteOn())
        {
            if (get(gLearn) >= 0.5f) { base_ = e.note(); set(gBase, (float)base_); set(gLearn, 0.0f); }
            const int k = e.note() - base_;
            lastNote_.store(0x10000 | (e.channel() << 8) | e.note(), std::memory_order_relaxed);   // 0.46: shown with Last CC (which notes do banks B, C, D send?)
            const bool playing = playing_.load(std::memory_order_relaxed);
            const bool zero = e.sampleOffset == 0;
            // Learn how pads arrive: with the transport stopped every note comes from a pad (or a keyboard).
            if (!playing) { ++stopTotal_; if (zero) ++stopZero_; }
            else          { if (zero) ++playZero_; else ++playOther_; }
            const bool padsAtZero = stopTotal_ >= 4 && stopZero_ * 10 >= stopTotal_ * 9;
            // A sequencer note that happens to fall on a block start sits exactly on a tick of the MPC's 960 PPQN grid.
            // A pad hit lands there only by chance (about 1 time in 10 at 120 BPM): those hits are not followed.
            bool onTick = false;
            if (playing && zero && blockPpqValid_)
            {
                const double ticks = blockPpq_ * 960.0;
                const double dist = std::fabs(ticks - std::floor(ticks + 0.5));                  // in ticks
                const double tickFrames = 60.0 * blockSr_ / (blockBpm_ * 960.0);
                onTick = dist * tickFrames <= 1.0;
                if (onTick) ++onTickCnt_;
                tickDist_ = (int)std::min(9998.0, std::floor(dist * tickFrames * 10.0 + 0.5));
            }
            else if (playing && zero) tickDist_ = 9999;
            int why = 0;
            if (live) why = kWhyFlag;
            // 0.45: a note at the start of a block that is NOT on a tick of the 960 PPQN grid cannot come from the
            // sequencer (its notes sit on ticks): followed at once, in Safe as in Fast (Safe used to wait for the release).
            else if (playing && padsAtZero && zero && blockPpqValid_ && !onTick) why = kWhyOfs0;
            else if (playing && padsAtZero && zero && !blockPpqValid_ && get(kPadRule) < 0.5f) why = kWhyOfs0;   // Fast, no grid known
            else if (playing && padsAtZero && zero)
            {
                // On a tick (about 1 pad hit in 10, or a sequencer note), or no grid known with Safe: a candidate,
                // confirmed by the release at offset 0 or by the pad's pressure (both come at block starts only from a hand).
                if (k >= 0 && k < kInst) candidateFrames_[k] = kCandidateFrames;
            }
            else if (!playing) why = kWhyStopped;
            const int bits = why ? (kLiveBit | (why << 12)) : 0;
            // 0.53.2 diagnostic; 0.54: not the sequencer's notes inside a block (they filled the log: no pad hit by hand was left)
            if (k >= 0 && k < kInst && (zero || why || !playing)) followLog(0, k, e.sampleOffset, why, onTick, live, padsAtZero);
            if (k >= 0 && k < kInst && bits && get(kPadLoad) >= 0.5f && padLoadArmed_.exchange(false))
            {   // Pad Load (0.21): this hit loads the selected file into the pad (silent); the next hits play it
                padLoadHit_.store(k, std::memory_order_release); pendingPad_.store(k | bits, std::memory_order_release);
            }
            else if (k >= 0 && k < kInst) { trigger(k, e.velocity()); pendingPad_.store(k | bits, std::memory_order_release); }   // bank A always plays (0.47)
            else if (const int bk = bankKey(k); bk >= 0 && get(kSelNotes) >= 0.5f)
                bankAction(bk >> 4, bk & 15);   // 0.47: banks C, E, G: silent, by page
        }
        else if (e.isController())
        {
            ccIn_.fetch_add(1, std::memory_order_relaxed);
            lastCc_.store((e.channel() << 16) | (e.controller() << 8) | e.controllerValue(), std::memory_order_relaxed);   // 0.28: channel, CC, value
            ccEvent_.store((e.controller() << 8) | (e.channel() << 4) | 1, std::memory_order_release);   // for MIDI Learn
            ccEventCount_.fetch_add(1, std::memory_order_acq_rel);
            applyCc(e.channel(), e.controller(), e.controllerValue());
            if (e.controller() == 0) bankMsb_ = e.controllerValue();
            else if (e.controller() == 32) bankLsb_ = e.controllerValue();
        }
        else if (e.isProgramChange())
        {
            pcIn_.fetch_add(1, std::memory_order_relaxed);
            if (get(kPcRx) >= 0.5f)
            {
                const int mode = (int)std::lround(get(kBankCC));
                const int bank = std::min(127, mode == 0 ? bankMsb_ : mode == 1 ? bankLsb_ : bankMsb_ * 128 + bankLsb_);
                pendingKit_.store((bank << 8) | (e.data[1] + 1), std::memory_order_release);   // loaded by the worker
            }
        }
        else if (e.status() == 0xA0 || e.status() == 0xD0)
        {
            // Pressure exists only while a pad is held: a hint that the note was played by hand.
            ++pressCnt_;
            if (!playing_.load(std::memory_order_relaxed)) ++pressStopped_;   // pads do send pressure: learnt while stopped
            if (e.status() == 0xA0 && pressStopped_ > 0)
            {   // 0.45: pressure only confirms a candidate (a note-on at a block start, waiting): a sequence recorded on
                // the pads plays its pressure back too, and that switched the pad on its own while playing
                const int k = e.note() - base_;
                if (k >= 0 && k < kInst && playing_.load(std::memory_order_relaxed) && candidateFrames_[k] > 0 && e.sampleOffset == 0)
                {
                    candidateFrames_[k] = 0;
                    pendingPad_.store(k | kLiveBit | (kWhyPress << 12), std::memory_order_release);
                    followLog(1, k, e.sampleOffset, kWhyPress, false, false, true);
                }
            }
        }
        else if (e.isNoteOff())
        {
            const int k = e.note() - base_;
            if (const int bk = bankKey(k); bk >= 0 && (bk >> 4) == 2 && (momMute_ & (1u << (bk & 15))))
            {   // 0.47: MUTE / MIXER, bank G: the pad is muted while held
                momMute_ &= ~(1u << (bk & 15)); return;
            }
            if (playing_.load(std::memory_order_relaxed)) { if (e.sampleOffset == 0) ++offZero_; else ++offOther_; }
            // A pad released by hand: its note-off also arrives at the start of a block. A note-off at another offset
            // (the sequencer releasing the same note) does NOT cancel the pending pad: it only expires after 4 s.
            if (k >= 0 && k < kInst && candidateFrames_[k] > 0 && e.sampleOffset == 0)
            {
                candidateFrames_[k] = 0;
                pendingPad_.store(k | kLiveBit | (kWhyRelease << 12), std::memory_order_release);
                followLog(2, k, e.sampleOffset, kWhyRelease, false, false, true);
            }
            if (k >= 0 && k < kInst)
            {
                if (scEvN_ < 64) scEv_[scEvN_++] = { evAt_, k, 0, false };   // 0.38: Held sidechains return
                const bool stopped = !playing_.load(std::memory_order_relaxed);
                for (int v = 0; v < kVoicesPerInst; ++v)
                {
                    Voice& vv = voices_[k][v];
                    if (!vv.active) continue;
                    if (vv.gate) vv.env.noteOff();
                    else if (vv.ts && vv.tsLoop && stopped && vv.stealLeft == 0) vv.stealLeft = kStealFrames;   // 0.40: a stretched loop hit with the transport stopped plays while the pad is held
                }
            }
        }
    }

    void trigger(int k, int velocity)
    {
        if (scEvN_ < 64) scEv_[scEvN_++] = { evAt_, k, velocity, true };   // 0.38: may start a sidechain
        Sample* s = published_[k].load(std::memory_order_acquire);
        if (!s || s->frames < 4) return;
        // At most kMaxAudible voices sound; the oldest one is faded out over kStealFrames instead of being cut.
        int audible = 0, oldestAudible = -1, freeSlot = -1, oldestFading = -1;
        uint32_t oa = 0xFFFFFFFFu, of = 0xFFFFFFFFu;
        for (int v = 0; v < kVoicesPerInst; ++v)
        {
            const Voice& x = voices_[k][v];
            if (!x.active) { if (freeSlot < 0) freeSlot = v; continue; }
            if (x.stealLeft > 0) { if (x.age < of) { of = x.age; oldestFading = v; } continue; }
            ++audible; if (x.age < oa) { oa = x.age; oldestAudible = v; }
        }
        if (audible >= kMaxAudible && oldestAudible >= 0) voices_[k][oldestAudible].stealLeft = kStealFrames;
        const int slot = freeSlot >= 0 ? freeSlot : oldestFading >= 0 ? oldestFading : (oldestAudible >= 0 ? oldestAudible : 0);
        Voice& vo = voices_[k][slot];
        killVoice(vo);
        vo.stealLeft = 0;
        // Choke group: a new hit fades out (2 ms) the other instruments of the same group (open / closed hat).
        const int grp = (int)std::lround(get(xidx(xChoke, k)));
        if (grp > 0)
            for (int j = 0; j < kInst; ++j)
                if (j != k && (int)std::lround(get(xidx(xChoke, j))) == grp)
                    for (int v = 0; v < kVoicesPerInst; ++v)
                        if (voices_[j][v].active && voices_[j][v].stealLeft == 0) voices_[j][v].stealLeft = kStealFrames;

        double st = (double)get(pidx(pStart, k)), en = (double)get(pidx(pEnd, k));
        for (int l = 0; l < kNumLfo; ++l)   // 0.30: LFO -> Start moves the start point (half the file at full depth)
        {
            if ((int)std::lround(get(fxIdx(lfoSet(l, lfDest), k))) == ldStart) st += 0.5 * (double)lfoVal_[k][l];
            lfoTrig_[k][l] = true;
        }
        st = std::min(std::max(st, 0.0), 1.0); en = std::min(std::max(en, 0.0), 1.0);
        // Start is where playing begins: Start < End forwards; with Reverse, Start is the right-hand point (0.13).
        double a = std::min(st, en) * s->frames, b = std::max(st, en) * s->frames;
        if (b < a + 32.0) { if (a + 32.0 <= s->frames) b = a + 32.0; else { b = s->frames; a = b - 32.0; } }

        s->refs.fetch_add(1);
        vo.smp = s; vo.active = true; vo.age = ++ageCounter_;
        vo.regStart = a; vo.regEnd = b;
        vo.bus = busOk_ ? std::min(std::max((int)std::lround(get(kOutBase + k)), 0), tktbus::kPadBuses) : 0;
        vo.reverse = get(pidx(pReverse, k)) >= 0.5f;
        vo.gate = get(pidx(pMode, k)) >= 0.5f;
        vo.pos = vo.reverse ? b - 1.0 : a;
        vo.inc = std::pow(2.0, (double)get(pidx(pPitch, k)) / 12.0);
        const float lvl = get(pidx(pLevel, k));
        vo.gain = lvl * lvl * ((float)velocity / 127.0f) * std::pow(10.0f, get(kGainBase + k) / 20.0f);   // Gain (dB) then Level
        const float sust = get(kSusTime0 + k);
        vo.env.set(get(pidx(pAttack, k)), get(pidx(pDecay, k)), get(pidx(pSustain, k)), get(pidx(pRelease, k)),
                   get(cidx(cAttack, k)), get(cidx(cDecay, k)), get(cidx(cRelease, k)), sust >= kSusInf - 0.5f ? -1.0f : sust);
        vo.env.reset(); vo.env.noteOn();
        // 0.33: time-stretch
        vo.ts = get(fxIdx(fsTsMode, k)) >= 0.5f;
        if (vo.ts)
        {
            vo.tsLoop = get(fxIdx(fsTsLoop, k)) >= 0.5f;
            for (int v = 0; v < kVoicesPerInst; ++v)   // a new hit replaces the loop that plays
                if (&voices_[k][v] != &vo && voices_[k][v].active && voices_[k][v].ts && voices_[k][v].stealLeft == 0) voices_[k][v].stealLeft = kStealFrames;
            double startAt = vo.reverse ? b - 1.0 : a;
            if (get(fxIdx(fsTsSync, k)) >= 0.5f && blockPpqValid_ && playing_.load(std::memory_order_relaxed))
            {   // Bar: start where the loop would be if it had started on a bar line
                const double sr = blockSr_;
                const double beats = (b - a) / sr * std::max(20.0, (double)get(fxIdx(fsTsBpm, k))) / 60.0;
                if (beats > 0.25)
                {
                    const double ph = std::fmod(std::max(0.0, blockPpq_), beats) / beats;
                    startAt = vo.reverse ? b - 1.0 - ph * (b - a) : a + ph * (b - a);
                }
            }
            vo.st.start(startAt, (int)(get(fxIdx(fsTsGrain, k)) * 0.001 * blockSr_));
            vo.pos = startAt;
        }
    }

    // 0.30: effects of each instrument, in control chunks of 16 frames: LFOs, then filter (drive first), EQ, LFO level
    // and pan, then Mute / Solo / Pan ramps, into the main output or the instrument's bus.
    void fxStage(float* outL, float* outR, int n)
    {
        const double sr = blockSr_;
        const double barSec = 240.0 / blockTempo_;
        const int ci = std::min(std::max(curInst_.load(std::memory_order_relaxed), 0), kInst - 1);
        const int specTapNow = !specOn_.load(std::memory_order_relaxed) ? -1 : page_.load(std::memory_order_relaxed) == pgEq ? 1 : 0;   // 0.58
        const float meterFall = (float)std::exp(-(double)n / (0.25 * sr));   // meters fall ~35 dB/s
        const int fxPad = std::min(std::max((int)std::lround(get(kFxPad)) - 1, 0), kInst - 1);   // 0.36
        runSidechains(n, sr);   // 0.38: amounts per 16-frame chunk, CCs queued
        int duckOf[kInst];
        for (int k = 0; k < kInst; ++k) duckOf[k] = std::min(std::max((int)std::lround(get(kDuck0 + k)), 0), 3);
        for (int k = 0; k < kInst; ++k)
        {
            // settings of this block
            const int ftype = (int)std::lround(get(fxIdx(fsType, k)));
            const float cut = get(fxIdx(fsCut, k)), res = get(fxIdx(fsRes, k)) * 0.01f, drv = get(fxIdx(fsDrive, k)) * 0.01f;
            const bool drvPost = get(fxIdx(fsDrvPos, k)) >= 0.5f;
            const int dtype = (int)std::lround(get(fxIdx(fsDrvType, k)));
            const float srrV = get(fxIdx(fsSrr, k)), bitsV = get(fxIdx(fsBits, k));
            const float sndV[3] = { get(fxIdx(fsSndDly, k)) * 0.01f, get(fxIdx(fsSndRev, k)) * 0.01f, get(fxIdx(fsSndCho, k)) * 0.01f };
            float outSnd[tktbus::kSends]; bool anyOutSnd = false;   // 0.35: post-fader sends to the outputs Send 1..4
            for (int q = 0; q < tktbus::kSends; ++q) { outSnd[q] = busOk_ ? get(fxIdx(fsSnd1 + q, k)) * 0.01f : 0.0f; anyOutSnd |= outSnd[q] > 0.0f; }
            int eqT[4]; float eqF[4], eqQ[4], eqG[4]; bool anyEq = false, eqOn[4] = {};
            for (int b = 0; b < 4; ++b)
            {
                eqT[b] = (int)std::lround(get(fxIdx(fsEq0 + 4 * b, k)));
                eqF[b] = get(fxIdx(fsEq0 + 4 * b + 1, k)); eqQ[b] = get(fxIdx(fsEq0 + 4 * b + 2, k)); eqG[b] = get(fxIdx(fsEq0 + 4 * b + 3, k));
            }
            int lw[kNumLfo], lm[kNumLfo], ld[kNumLfo], lpol[kNumLfo]; double lhz[kNumLfo]; float ldep[kNumLfo], lfad[kNumLfo], lsph[kNumLfo], lofs[kNumLfo];
            for (int l = 0; l < kNumLfo; ++l)
            {
                lw[l] = (int)std::lround(get(fxIdx(lfoSet(l, lfWave), k)));
                lpol[l] = (int)std::lround(get(kLfoPol0 + l * 16 + k));          // 0.46: 0 bipolar, 1 up, 2 down
                lofs[l] = get(kLfoOfs0 + l * 16 + k) / 100.0f;                    // 0.46: the centre moved, in Depth's units
                {   // 0.41: one Speed knob. Sync: Speed x Mult snapped to a note value (dotted, triplets); Free: Hz x Mult, continuous
                    const float spd = get(fxIdx(lfoSet(l, lfSpeed), k));
                    const int mi = (int)std::lround(get(fxIdx(lfoSet(l, lfMult), k)));
                    if (get(fxIdx(lfoSet(l, lfSync), k)) >= 0.5f)
                    {
                        const int ri = lfoRateIndex(spd, mi);
                        lhz[l] = ri < 0 ? 0.0 : 1.0 / (kLfoRateBars[ri] * barSec) * (spd < 0.0f ? -1.0 : 1.0);
                    }
                    else lhz[l] = lfoFreeHz(spd) * multFactor(mi);
                }
                ldep[l] = get(fxIdx(lfoSet(l, lfDepth), k)) / 64.0f; ld[l] = (int)std::lround(get(fxIdx(lfoSet(l, lfDest), k)));
                lm[l] = (int)std::lround(get(fxIdx(lfoSet(l, lfMode), k))); lfad[l] = get(fxIdx(lfoSet(l, lfFade), k)) / 64.0f;
                lsph[l] = get(fxIdx(lfoSet(l, lfPhase), k)) / 128.0f;
                if (lfoTrig_[k][l]) { lfoTrig_[k][l] = false; lfoEver_[k][l] = true; lfo_[k][l].trig(lm[l], lw[l], lsph[l]); }
            }
            bool eqMod = false;
            for (int l = 0; l < kNumLfo; ++l) eqMod |= ld[l] >= ldEq1G && ld[l] <= ldEq4F;
            for (int b = 0; b < 4; ++b)   // 0.33: a Peak / shelf band at 0 dB is flat: skipped (unless an LFO moves it)
            {
                const bool gainType = eqT[b] == tk::eqPeak || eqT[b] == tk::eqLowShelf || eqT[b] == tk::eqHighShelf;
                eqOn[b] = eqT[b] != tk::eqOff && (!gainType || std::fabs(eqG[b]) > 0.01f || eqMod);
                anyEq |= eqOn[b];
            }
            const bool crushOn = srrV > 1.01f || bitsV < 15.99f;
            const bool hasFx = ftype != tk::ftOff || anyEq || drv > 0.0f || crushOn;
            if (voiced_[k]) tail_[k] = (int)(sr * 2.5);
            else tail_[k] = std::max(0, tail_[k] - n);
            float mods[kNumLfoDests] = {};
            if (!voiced_[k] && (tail_[k] == 0 || !hasFx))
            {   // silent: the LFOs keep running (phase continuity), nothing else to do
                for (int l = 0; l < kNumLfo; ++l)
                {
                    const float raw = lfoShape(lfo_[k][l].advance(lm[l], lw[l], lhz[l], (double)n / sr, lfoEver_[k][l]), lpol[l]);
                    lfoVal_[k][l] = raw * ldep[l] * lfo_[k][l].fadeGain(lfad[l]) + (ld[l] > ldOff ? lofs[l] : 0.0f);
                    if (ld[l] > ldOff && ld[l] < kNumLfoDests) mods[ld[l]] += lfoVal_[k][l];
                }
                pitchMod_[k] = std::exp2(mods[ldPitch]);
                if (tail_[k] == 0 && tailWas_[k]) { filt_[k].clear(); eq_[k].clear(); crush_[k].clear(); }
                meterVal_[k].store(meterVal_[k].load(std::memory_order_relaxed) * meterFall, std::memory_order_relaxed);
                tailWas_[k] = tail_[k] > 0;
                if (k == fxPad) for (int q = 0; q < 4; ++q) fxMods_[q] = mods[ldDlyTime + q];
                if (k == ci) publishLive(k, cut, mods);
                continue;
            }
            tailWas_[k] = true;
            const int busN = busOk_ ? std::min(std::max((int)std::lround(get(kOutBase + k)), 0), tktbus::kPadBuses) : 0;
            float* tl = busN > 0 ? busL_[busN - 1] : outL;
            float* tr = busN > 0 ? busR_[busN - 1] : outR;
            float* sl = scrL_[k]; float* srr = scrR_[k];
            float blockPk = 0.0f;
            for (int c0 = 0; c0 < n; c0 += 16)
            {
                const int cn = std::min(16, n - c0);
                std::fill(mods, mods + kNumLfoDests, 0.0f);
                float levelF = 1.0f;
                float nxtS[kNumLfo] = {}, nxtD[kNumLfo] = {};
                for (int l = 0; l < kNumLfo; ++l)
                {
                    const double hz = lhz[l] * std::exp2(2.0 * (double)othSpeed_[k][l]);
                    const float raw = lfoShape(lfo_[k][l].advance(lm[l], lw[l], hz, (double)cn / sr, lfoEver_[k][l]), lpol[l]);
                    const float dep = std::min(std::max(ldep[l] * (1.0f + othDepth_[k][l]), -1.0f), 1.0f) * lfo_[k][l].fadeGain(lfad[l]);
                    const float v = raw * dep + (ld[l] > ldOff ? lofs[l] : 0.0f);   // 0.46: Polarity, Offset
                    lfoVal_[k][l] = v;
                    if (ld[l] > ldOff && ld[l] < kNumLfoDests) mods[ld[l]] += v;
                    if (ld[l] == ldLevel) levelF *= std::max(0.0f, 1.0f + 0.5f * (v - std::fabs(dep)));
                    const int nx = (l + 1) % kNumLfo;   // Nxt Speed / Nxt Depth: LFO 1 -> 2 -> 3 -> 1
                    if (ld[l] == ldNxtSpeed) nxtS[nx] += v;
                    if (ld[l] == ldNxtDepth) nxtD[nx] += v;
                }
                for (int l = 0; l < kNumLfo; ++l) { othSpeed_[k][l] = nxtS[l]; othDepth_[k][l] = nxtD[l]; }
                // 0.58: the spectrum of Cur Pad before and after the stage its page shows (FILTER: SRR / BR + filter; EQ: the EQ)
                const bool spec = k == ci && specTapNow >= 0;
                const uint32_t sw0 = spec ? specW_.load(std::memory_order_relaxed) + (uint32_t)c0 : 0u;
                auto specTap = [&](float* ring) { for (int i = 0; i < cn; ++i) ring[(sw0 + (uint32_t)i) & (kSpecRing - 1)] = 0.5f * (sl[c0 + i] + srr[c0 + i]); };
                if (spec && specTapNow == 0) specTap(specRingPre_);
                if (crushOn || mods[ldSrr] != 0.0f || mods[ldBits] != 0.0f)   // 0.33: SRR / BR before the filter
                    crush_[k].process(sl + c0, srr + c0, cn, std::min(64.0f, std::max(1.0f, srrV + 32.0f * mods[ldSrr])),
                                      std::min(16.0f, std::max(1.0f, bitsV + 8.0f * mods[ldBits])));
                if (ftype != tk::ftOff || drv + mods[ldDrive] > 0.0f)
                {
                    const float target = std::log2(std::max(cut, 20.0f)) + 5.0f * mods[ldCut];
                    logCut_[k] = filtOn_[k] ? logCut_[k] + (target - logCut_[k]) * 0.3f : target;
                    filtOn_[k] = true;
                    filt_[k].set(ftype, std::exp2((double)logCut_[k]), res + mods[ldRes], drv + mods[ldDrive], sr, drvPost, dtype);
                    filt_[k].process(sl + c0, srr + c0, cn);
                }
                else if (filtOn_[k]) { filtOn_[k] = false; filt_[k].set(tk::ftOff, 20000.0, 0.0f, 0.0f, sr); }
                if (spec) specTap(specTapNow == 0 ? specRing_ : specRingPre_);   // after the filter = FILTER's "after", EQ's "before"
                if (anyEq)
                {
                    for (int b = 0; b < 4; ++b)
                        eq_[k].set(b, eqOn[b] ? eqT[b] : (int)tk::eqOff, (double)eqF[b] * std::exp2(3.0 * (double)mods[ldEq1F + b]), (double)eqQ[b],
                                   std::min(24.0, std::max(-24.0, (double)eqG[b] + 18.0 * (double)mods[ldEq1G + b])), sr);
                    eq_[k].process(sl + c0, srr + c0, cn);
                }
                if (spec && specTapNow == 1) specTap(specRing_);
                const float pm = std::min(std::max(mods[ldPan], -1.0f), 1.0f);
                float duckF = 1.0f;   // 0.38: ducked by sidechain A / B
                if (duckOf[k] & 1) duckF *= 1.0f - scAmt_[0][c0 / 16];
                if (duckOf[k] & 2) duckF *= 1.0f - scAmt_[1][c0 / 16];
                const float pl = levelF * duckF * std::min(1.0f, 1.0f - pm), pr = levelF * duckF * std::min(1.0f, 1.0f + pm);
                float sv[3]; bool anySend = false;
                for (int e = 0; e < 3; ++e) { sv[e] = std::min(1.0f, std::max(0.0f, sndV[e] + mods[ldSndDly + e])); anySend |= sv[e] > 0.0f; }
                for (int i = c0; i < c0 + cn; ++i)
                {
                    const float a = sl[i] * rampL_[k][i] * pl, b = srr[i] * rampR_[k][i] * pr;
                    tl[i] += a;
                    if (tr != tl) tr[i] += b;
                    blockPk = std::max(blockPk, std::max(std::fabs(a), std::fabs(b)));
                }
                if (anyOutSnd)   // 0.35: Send 1..4, after the fader, to the outputs read by MPCtakt Out (Bus = Send n)
                    for (int q = 0; q < tktbus::kSends; ++q)
                        if (outSnd[q] > 0.0f)
                        {
                            float* bl = busL_[tktbus::kPadBuses + q]; float* br = busR_[tktbus::kPadBuses + q];
                            for (int i = c0; i < c0 + cn; ++i) { bl[i] += sl[i] * rampL_[k][i] * pl * outSnd[q]; br[i] += srr[i] * rampR_[k][i] * pr * outSnd[q]; }
                        }
                if (anySend)   // 0.33: sends, after the pad's fader (Mute / Solo / Pan), into the shared effects
                {
                    for (int e = 0; e < 3; ++e)
                        if (sv[e] > 0.0f)
                            for (int i = c0; i < c0 + cn; ++i) { sendL_[e][i] += sl[i] * rampL_[k][i] * pl * sv[e]; sendR_[e][i] += srr[i] * rampR_[k][i] * pr * sv[e]; }
                    sendFed_ = true;
                }
            }
            meterVal_[k].store(std::max(blockPk, meterVal_[k].load(std::memory_order_relaxed) * meterFall), std::memory_order_relaxed);
            if (k == ci && specTapNow >= 0) specW_.store(specW_.load(std::memory_order_relaxed) + (uint32_t)n, std::memory_order_release);   // 0.58
            pitchMod_[k] = std::exp2(mods[ldPitch]);   // +-1 octave at full depth, for the next block's voices
            if (k == fxPad) for (int q = 0; q < 4; ++q) fxMods_[q] = mods[ldDlyTime + q];
            if (k == ci) publishLive(k, cut, mods);
        }
        sendEffects(outL, outR, n);
    }
    // 0.33: delay, reverb and chorus on the sends, returned on the main output. Each runs while it has input and
    // during its tail afterwards (delay 12 s, reverb 15 s, chorus 0.1 s), then stops costing anything.
    // 0.38: the two sidechains over this block: events (pad hits / releases) at their frame, amounts per 16 frames,
    // CC values queued for the worker when they change
    void runSidechains(int n, double sr)
    {
        for (int g = 0; g < 2; ++g)
        {
            const tk::ScSettings st = scSettings(g, sr);
            const int pad = std::min((int)std::lround(get(scIdx(g, scPad))) - 1, kInst - 1);   // 0.54: -1 = Off (never starts)
            const bool cc = scCcActive(g);
            const int ch = std::min(std::max((int)std::lround(get(scIdx(g, scOutCh))) - 1, 0), 15);
            const int num = std::min(std::max((int)std::lround(get(scIdx(g, scOutCc))), 0), 119);
            const float mn = get(scIdx(g, scMin)), mx = get(scIdx(g, scMax));
            int e = 0;
            for (int c0 = 0, ci = 0; c0 < n; c0 += 16, ++ci)
            {
                const int cn = std::min(16, n - c0);
                bool hit = false;
                for (; e < scEvN_ && scEv_[e].at < c0 + cn; ++e)
                {
                    if (scEv_[e].pad != pad) continue;
                    // 0.53.5: frames since the hit at the end of this chunk. Before, a hit inside the chunk (a sequencer
                    // note, at its sample offset) left the count negative for good: the play head only moved for hits on a
                    // chunk boundary (pads hit by hand arrive at offset 0)
                    if (scEv_[e].on) { sc_[g].trigger(st, scEv_[e].vel); scTrigN_[g].fetch_add(1, std::memory_order_relaxed); scElapsed_[g] = c0 + cn - std::max(scEv_[e].at, c0); hit = true; }
                    else sc_[g].release();
                }
                sc_[g].advance(cn);
                if (!hit && scElapsed_[g] >= 0) scElapsed_[g] += cn;
                const float a = sc_[g].amount();
                scAmt_[g][ci] = a;
                if (cc)
                {
                    const int v = std::min(127, std::max(0, (int)std::lround(mx + (mn - mx) * a)));
                    if (v != scLastCc_[g])
                    {
                        const unsigned w = scQWrite_.load(std::memory_order_relaxed);
                        if (w - scQRead_.load(std::memory_order_acquire) < kScQ) { scQ_[w & (kScQ - 1)] = ((uint32_t)ch << 16) | ((uint32_t)num << 8) | (uint32_t)v; scQWrite_.store(w + 1, std::memory_order_release); scLastCc_[g] = v; }
                    }
                }
                else scLastCc_[g] = -1;
            }
        }
        scEvN_ = 0;
        for (int g = 0; g < 2; ++g) scPosSec_[g].store(scElapsed_[g] < 0 ? -1.0f : (float)(scElapsed_[g] / sr), std::memory_order_relaxed);
    }
    // 0.38: gain of an effect return (0 Dly, 1 Rev, 2 Cho) at frame i: Duck FX of A and B
    float fxDuck(int e, int i) const
    {
        static const int mask[6] = {0, 1, 2, 4, 3, 7};
        float f = 1.0f;
        for (int g = 0; g < 2; ++g)
            if (mask[std::min(std::max((int)std::lround(get(scIdx(g, scDuckFx))), 0), 5)] & (1 << e)) f *= 1.0f - scAmt_[g][i / 16];
        return f;
    }
    void sendEffects(float* outL, float* outR, int n)
    {
        const double sr = blockSr_;
        if (fxRate_ != sr) { dly_.prepare(sr); rev_.prepare(sr); cho_.prepare(sr); fxRate_ = sr; }
        auto dest = [&](int param, float*& l, float*& r) {
            const int b = std::min(std::max((int)std::lround(get(param)), 0), tktbus::kPadBuses);
            if (b > 0 && busOk_) { l = busL_[b - 1]; r = busR_[b - 1]; } else { l = outL; r = outR; }
        };
        // 0.34: a send routed to a bus leaves MPCtakt dry (for an MPC return); otherwise it feeds MPCtakt's effect
        static const int routeP[3] = {kDlyRoute, kRevRoute, kChoRoute};
        bool internal[3];
        for (int e = 0; e < 3; ++e)
        {
            const int b = std::min(std::max((int)std::lround(get(routeP[e])), 0), tktbus::kPadBuses);
            internal[e] = b == 0 || !busOk_;
            if (!internal[e] && sendFed_)
                for (int i = 0; i < n; ++i) { busL_[b - 1][i] += sendL_[e][i]; busR_[b - 1][i] += sendR_[e][i]; }
        }
        auto tail = [&](int e) {
            bool in = false;
            if (internal[e]) for (int i = 0; i < n && !in; ++i) in = sendL_[e][i] != 0.0f || sendR_[e][i] != 0.0f;
            static const double tailSec[3] = {12.0, 15.0, 0.1};
            if (e == 1 && get(kRevFreeze) >= 0.5f) in = true;   // 0.57: a frozen tail rings on
            if (e == 2 && choModeNow() > 0) { if (in) fxTail_[e] = (int)(0.5 * sr); }   // flanger / phaser feedback rings a little
            if (in) fxTail_[e] = std::max(fxTail_[e], (int)(tailSec[e] * sr)); else fxTail_[e] = std::max(0, fxTail_[e] - n);
            return fxTail_[e] > 0;
        };
        const float toRev[2] = { get(kDlyToRev) * 0.01f, get(kChoToRev) * 0.01f };
        float* dl; float* dr;
        if (tail(0))
        {
            std::memset(fxTmpL_, 0, sizeof(float) * (size_t)n); std::memset(fxTmpR_, 0, sizeof(float) * (size_t)n);
            const float t = (float)(dlySeconds() * std::exp2((double)fxMods_[0]) * sr);   // 0.36: LFO -> Dly Time: +-1 octave
            dly_.process(sendL_[0], sendR_[0], fxTmpL_, fxTmpR_, n, sr, t, std::min(0.95f, std::max(0.0f, get(kDlyFb) * 0.01f + fxMods_[1])), get(kDlyPing) >= 0.5f, get(kDlyWidth) * 0.01f,
                         get(kDlyHp), get(kDlyLp), get(kDlyLevel) * 0.01f, (float)(dlyPreMsNow() * 0.001 * sr));
            dest(kDlyOut, dl, dr);
            for (int i = 0; i < n; ++i) { const float dk = fxDuck(0, i); dl[i] += dk * fxTmpL_[i]; dr[i] += dk * fxTmpR_[i]; sendL_[1][i] += toRev[0] * fxTmpL_[i]; sendR_[1][i] += toRev[0] * fxTmpR_[i]; }
            if (toRev[0] > 0.0f) sendFed_ = true;
        }
        if (tail(2))
        {
            std::memset(fxTmpL_, 0, sizeof(float) * (size_t)n); std::memset(fxTmpR_, 0, sizeof(float) * (size_t)n);
            cho_.process(sendL_[2], sendR_[2], fxTmpL_, fxTmpR_, n, sr, std::min(1.0f, std::max(0.0f, get(kChoDepth) * 0.01f + fxMods_[3])), (float)choHzNow(), get(kChoWidth) * 0.01f, get(kChoLevel) * 0.01f,
                         get(kChoHp), get(kChoLp), choModeNow(), get(kChoRich) >= 0.5f);
            dest(kChoOut, dl, dr);
            for (int i = 0; i < n; ++i) { const float dk = fxDuck(2, i); dl[i] += dk * fxTmpL_[i]; dr[i] += dk * fxTmpR_[i]; sendL_[1][i] += toRev[1] * fxTmpL_[i]; sendR_[1][i] += toRev[1] * fxTmpR_[i]; }
            if (toRev[1] > 0.0f) sendFed_ = true;
        }
        if (tail(1))
        {
            dest(kRevOut, dl, dr);
            std::memset(fxTmpL_, 0, sizeof(float) * (size_t)n); std::memset(fxTmpR_, 0, sizeof(float) * (size_t)n);
            rev_.process(sendL_[1], sendR_[1], fxTmpL_, fxTmpR_, n, std::min(1.0f, std::max(0.0f, (float)revSizeNow() + fxMods_[2])), (float)revPreMsNow(), get(kRevDamp), get(kRevHp), get(kRevLp), get(kRevLevel) * 0.01f, std::min(std::max((int)std::lround(get(kRevType)), 0), 4), get(kRevFreeze) >= 0.5f);
            for (int i = 0; i < n; ++i) { const float dk = fxDuck(1, i); dl[i] += dk * fxTmpL_[i]; dr[i] += dk * fxTmpR_[i]; }
        }
        if (sendFed_) { for (int e = 0; e < 3; ++e) { std::memset(sendL_[e], 0, sizeof(float) * (size_t)n); std::memset(sendR_[e], 0, sizeof(float) * (size_t)n); } sendFed_ = false; }
    }
    // 0.54: CC Out On, with a channel and a CC number (Out Ch / Out CC can be Off)
    bool scCcActive(int g) const
    {
        return get(scIdx(g, scCcOn)) >= 0.5f && (int)std::lround(get(scIdx(g, scOutCh))) >= 1 && (int)std::lround(get(scIdx(g, scOutCc))) >= 0;
    }
    // 0.39: what else uses CC num on channel ch (1-based): MIDI Learn, the CC table, the other sidechain ("" = free)
    std::string scCcUse(int g, int ch, int num) const
    {
        const int o = 1 - g;
        if (scCcActive(o) && (int)std::lround(get(scIdx(o, scOutCc))) == num && (int)std::lround(get(scIdx(o, scOutCh))) == ch)
            return std::string("sidechain ") + (o == 0 ? "A" : "B");
        const int learnt = ccMap_[num & 127].load(std::memory_order_relaxed);
        if (learnt >= 0 && learnt < kNumParams) return "MIDI Learn: " + param(learnt).name;
        if (get(kCcRx) >= 0.5f || get(kMidiOut) >= 0.5f)
        {
            const int j = get(kCcMap) >= 0.5f ? tableSyncDt(num) : tableSync(num);
            if (j >= 0) return "CC table: " + param(proxyIdx(j)).name;
        }
        return "";
    }
    // 0.39: kit generator (worker). New Kit: the 16 pads get the style's types and new sounds; Generate: the pads whose
    // Gen type is not Keep get new sounds. The sounds are written as WAV files in <samples>/Gen/<style> <date>/ and loaded
    // like any sample (the kit can then be saved).
    // 0.50: the colour shown for each pad: none without a sound; else its Color, or on Auto the colour of its type
    // (the library's type when the file is indexed, else from its name). 1 Red 2 Orange 3 Yellow 4 Lime 5 Green 6 Teal
    // 7 Cyan 8 Blue 9 Purple 10 Magenta 11 Pink 12 White.
    static int autoHue(int cls)
    {
        using namespace tk::sim;
        switch (cls)
        {
        case cKick: return 1;
        case cSnare: case cClap: case cRim: return 2;
        case cHat: case cOpenHat: case cShaker: return 3;
        case cPerc: return 5;
        case cLoop: case cDrumLoop: case cMusicLoop: return 6;
        case cVocal: return 7;
        case cCymbal: case cCrash: case cRide: return 8;
        case cTom: return 9;
        case cBass: case c808: return 10;
        case cTonal: case cChord: case cPadSnd: case cLead: case cKeys: return 11;
        default: return 12;   // fx, riser, impact, texture, other
        }
    }
    int hueOf(int k, bool* retry = nullptr)
    {
        const std::string path = padPath(k);
        if (path.empty()) return 0;
        const int c = (int)std::lround(get(kPadColor0 + k));
        if (c >= 1 && c <= kNumHues) return c;
        int cls = -1;
        // 0.50.2: never wait for the library (it can be busy for seconds with a big index, and the worker holds the
        // state lock: a project's loading waited on it); its type comes on a later pass
        if (!lib_.clsOfFileTry(path, cls) && retry) *retry = true;
        if (cls < 0 || cls == tk::sim::cOther) cls = tk::sim::clsOfPath(path);
        return autoHue(cls);
    }
    void updateHues(std::chrono::steady_clock::time_point now)
    {
        if (now < huesAt_ || stateLoaded_.load(std::memory_order_acquire)) return;
        huesAt_ = now + std::chrono::milliseconds(150);
        for (int k = 0; k < kInst; ++k)
        {
            // 0.50.2: only when the pad's sample or Color changed (or the library was busy last time)
            const int key = (int)std::lround(get(pidx(pSample, k))) * 32 + (int)std::lround(get(kPadColor0 + k));
            if (key == hueKey_[k] && !hueRetry_[k]) continue;
            bool retry = false;
            const int h = hueOf(k, &retry);
            hueKey_[k] = key; hueRetry_[k] = retry;
            if (h != hue_[k]) { hue_[k] = h; set(kPadHue0 + k, (float)h); notifyHostParameterChanged(kPadHue0 + k); }
        }
        const int ch = hue_[std::min(std::max(curInst_.load(), 0), kInst - 1)];
        if (ch != curHue_) { curHue_ = ch; set(kCurHue, (float)ch); notifyHostParameterChanged(kCurHue); }
    }
    // 0.51: OXI Colors. The MPC's pads cannot be lit by a plugin; the OXI ONE's can. With its firmware "OXI ONE MPC"
    // 1.2 and script 1.10, a port of our own is connected to the OXI's USB port (the MPC uses it too: the ALSA
    // sequencer merges both, each message whole) and the 16 colours go out as SysEx whenever they change and every
    // 2 s; the script shows them on its Pads page for a track whose name contains "MPCtakt" (bank A: the sounds;
    // C, E, G: the actions, dimmer). The firmware drops them 5 s after the last one. Without the OXI nothing is sent.
    // 0.52: format 2 = 4 x 16 colours: bank A (the sounds, dimmer when silenced) and banks C, E, G drawn after what
    // they do on the page shown (padMode_): GEN Keep / new / similar, MUTE mute / solo / held, KITS the slots, SIMILAR
    // this pad / next / previous, elsewhere select / copy / paste.
    static constexpr size_t kOxiPacket = 6 + 4 * kInst * 3 + 1;
    using Rgb = std::array<uint8_t, 3>;
    static Rgb rgbScale(const Rgb& c, int pct) { return {(uint8_t)(c[0] * pct / 100), (uint8_t)(c[1] * pct / 100), (uint8_t)(c[2] * pct / 100)}; }
    void oxiColours(Rgb (&out)[4][kInst]) const
    {
        static const Rgb off{0, 0, 0}, white{100, 100, 100}, red{127, 0, 0}, yellow{127, 100, 0}, orange{127, 40, 0},
                         cyan{0, 100, 127}, green{0, 127, 0}, blue{0, 30, 127}, teal{0, 127, 60};
        constexpr int kDim = 22;   // percent: a pad that offers an action
        Rgb snd[kInst];
        bool anySolo = false;
        for (int k = 0; k < kInst; ++k) anySolo |= get(xidx(xSolo, k)) >= 0.5f;
        const uint32_t held = momMute_;
        const int cur = std::min(std::max(curInst_.load(), 0), kInst - 1);
        for (int k = 0; k < kInst; ++k)
        {
            const int h = hue_[k] >= 1 && hue_[k] <= kNumHues ? hue_[k] : 0;
            snd[k] = {kHueLed[h][0], kHueLed[h][1], kHueLed[h][2]};
            const bool silent = get(xidx(xMute, k)) >= 0.5f || (anySolo && get(xidx(xSolo, k)) < 0.5f) || (held & (1u << k));
            out[0][k] = silent ? rgbScale(snd[k], kDim) : snd[k];
        }
        const int mode = padMode_.load(std::memory_order_acquire);
        for (int k = 0; k < kInst; ++k)
        {
            Rgb& c = out[1][k]; Rgb& e = out[2][k]; Rgb& g = out[3][k];
            switch (mode)
            {
            case 1:   // GEN: Keep (the pad's colour, bright when kept), a new sound, a near sound
                c = get(kGenKeep0 + k) >= 0.5f ? (hue_[k] > 0 ? snd[k] : white) : rgbScale(hue_[k] > 0 ? snd[k] : white, kDim);
                e = rgbScale(orange, kDim); g = rgbScale(cyan, kDim);
                break;
            case 2:   // MUTE, MIXER: mute, solo, mute while held
                c = get(xidx(xMute, k)) >= 0.5f ? red : rgbScale(red, 12);
                e = get(xidx(xSolo, k)) >= 0.5f ? yellow : rgbScale(yellow, 12);
                g = (held & (1u << k)) ? red : rgbScale(red, 12);
                break;
            case 3:   // KITS: slots 1..48 of the bank: the current one white, the others with a kit teal, empty ones dark
                break;
            case 4:   // SIMILAR: this pad (the pad shown bright), next, previous
                c = k == cur ? (hue_[k] > 0 ? snd[k] : white) : rgbScale(hue_[k] > 0 ? snd[k] : white, kDim);
                e = rgbScale(green, kDim); g = rgbScale(blue, kDim);
                break;
            default:  // select (the pad shown bright), copy (the copied pad white), paste
                c = k == cur ? (hue_[k] > 0 ? snd[k] : white) : rgbScale(hue_[k] > 0 ? snd[k] : off, kDim);
                e = !padClip_.empty() && k == padClipFrom_ ? white : rgbScale(white, 12);
                g = !padClip_.empty() ? rgbScale(cyan, kDim) : off;   // nothing to paste yet: dark
                break;
            }
        }
        if (mode == 3)
        {
            const int bank = (int)std::lround(get(kKitBank)), prog = (int)std::lround(get(kKitProg));
            std::lock_guard<std::mutex> l(kitMx_);
            for (int s = 0; s < 48; ++s)
            {
                const bool used = bank == kitNamesBank_ && !kitNames_[s].empty();
                out[1 + s / 16][s % 16] = s + 1 == prog ? white : used ? rgbScale(teal, 40) : off;
            }
        }
    }
    std::array<uint8_t, kOxiPacket> oxiPacket() const
    {
        std::array<uint8_t, kOxiPacket> p{}; size_t n = 0;
        for (int b : {0xF0, 0x7D, 0x4F, 0x58, 0x0B, 0x02}) p[n++] = (uint8_t)b;   // CMD_EXT_COLOURS, format 2 (proto.h)
        Rgb c[4][kInst]; oxiColours(c);
        for (int b = 0; b < 4; ++b) for (int k = 0; k < kInst; ++k) for (int i = 0; i < 3; ++i) p[n++] = (uint8_t)(c[b][k][i] & 127);
        p[n++] = 0xF7;
        return p;
    }
    void processOxi(std::chrono::steady_clock::time_point now)
    {
        if (get(kOxiColors) < 0.5f)
        {
            if (oxiOut_.isOpen()) { oxiOut_.close(); oxiAddr_.clear(); }
            oxiText("");
            return;
        }
        if (!oxiOut_.isOpen())
        {
            if (now < oxiRetry_) return;
            oxiRetry_ = now + std::chrono::seconds(5);
            if (!oxiOut_.open("MPCtakt OXI", "MPCtakt OXI Colors", true)) { oxiText("OXI: " + oxiOut_.state()); return; }
            oxiLinkAt_ = now; oxiAddr_.clear();
        }
        if (now >= oxiLinkAt_)   // look again: unplugged and plugged back, the OXI comes back as a new client
        {
            oxiLinkAt_ = now + std::chrono::seconds(2);
            const std::string a = oxiOut_.connectByName("OXI");
            if (a != oxiAddr_) { oxiAddr_ = a; oxiSendAt_ = now; }
        }
        if (oxiAddr_.empty()) { oxiText("OXI ONE not found"); return; }
        const auto pk = oxiPacket();
        if ((pk != oxiLast_ || now >= oxiSendAt_) && oxiOut_.sysex(pk.data(), pk.size()))
        { oxiLast_ = pk; oxiSendAt_ = now + std::chrono::seconds(2); }
        oxiText("OXI " + oxiAddr_ + ", " + std::to_string(oxiOut_.sysexSent()) + " sent");
    }
    void oxiText(const std::string& t)
    {
        if (t == oxiShown_) return;
        { std::lock_guard<std::mutex> l(kitMx_); oxiShown_ = t; }
        midiOutSeq_ = (midiOutSeq_ + 1) % 100000; set(kMidiOutState, (float)midiOutSeq_); notifyHostParameterChanged(kMidiOutState);
    }
  public:
    int automateCountForTest() const { return automates_.load(); }
    float scPosForTest(int g) const { return scPosSec_[g].load(); }
    // 0.55.2: MASTER FX: each slot is named after what it shows (the Q-Links and the knob labels say "Rev Size", not
    // "FX Main"). Only once the audio runs: the build's parameter dump reads the declared names.
    // 0.57: Q-Links by steps. The MPC turns a Q-Link by small amounts, whatever the skin says (replacementStrings make
    // the data wheel and the screen step, not the Q-Links), so a setting with a few values needed a long turn per value.
    // A value from the host that is not one of the steps is a knob turn: past a small amount (3 % of the travel, less than
    // half a step) the setting goes one step that way, and the MPC is told the new value. Values on a step (screen, data
    // wheel, presets) and big jumps (automation) are taken as they come.
    int destCount() const
    {
        const int ci = std::min(std::max(curInst_.load(), 0), kInst - 1);
        const int fp = std::min(std::max((int)std::lround(get(kFxPad)) - 1, 0), kInst - 1);
        return ci == fp ? (int)kNumLfoDests : (int)ldDlyTime;
    }
    int stepsOf(int index) const
    {
        if (index < 0 || index >= kNumParams || pushSlot(index) >= 0) return 0;
        const int mv = mvOfIdx(index);
        if (mv >= 0) { const int t = mvTarget(mv, std::min(std::max((int)std::lround(get(kMfxSel)), 0), 2)); return t >= 0 ? stepsOf(t) : 0; }
        if (index == kLv0 + 3) return destCount();
        if (index >= kLv0 && index < kLv0 + kNumLv) return stepsOf(lvTarget(index - kLv0, std::min(std::max((int)std::lround(get(kLfoSel)), 0), kNumLfo - 1)));
        if (index >= kScV0 && index < kScV0 + kNumScFields)
        {
            const int g = std::min(std::max((int)std::lround(get(kScSel)), 0), 1), f = index - kScV0;
            if (f == scLenSync) return get(scIdx(g, scLenMode)) >= 0.5f ? stepsOf(scIdx(g, scLenSync)) : 0;
            return stepsOf(scIdx(g, f));
        }
        if (index == kSimPadType) return stepsOf(kGen0 + std::min(std::max(curInst_.load(), 0), kInst - 1));
        // 0.57.3: Dly Time in Sync: its 13 note values sit evenly on the knob (10 ms x 200^(d/12)), so it is a list like the
        // others (0.44.1 moved it one note value per tick of the Q-Link: far too fast). (LFO Speeds keep 0.44.1's steps.)
        if (index == kDlyMs && get(kDlySync) >= 0.5f) return 13;
        if (index == kChoSpeed && get(kChoSync) >= 0.5f) return kNumLfoRates;
        if ((index == kRevPre || index == kRevSize) && revSync()) return index == kRevPre ? kRevPreDivs : kRevDecDivs;
        if (index == kDlyPre && get(kDlySync) >= 0.5f) return kRevPreDivs;
        const mpc::Param& p = param(index);
        switch (p.kind)
        {
            case mpc::Param::Kind::Bool: return 2;
            case mpc::Param::Kind::Choice: return (int)p.choices.size();
            case mpc::Param::Kind::Int: return (int)std::lround(p.max - p.min) + 1;
            default: return 0;
        }
    }
    // 0.57.2: a Q-Link on a list or a switch behaves as a plain knob would (each of the N values takes 1/N of the travel,
    // like StepFX or Loop-SaboteurXXL), times QL Speed %. The knob's position is kept here: the host's moves are added
    // to it (measured from the last value it sent, or from ours if it reads ours back: the smaller of the two; the same
    // value again = its tick added to ours), so it works whether the MPC keeps its own value or reads ours. The setting
    // always sits exactly on its value and never jumps back and forth. 0.57 / 0.57.1 stepped after 3 % / 10 %: too fast.
    // 0.57.4: LFO Speed in Sync: its note values (0.44.1's list, which depends on Mult) in order, each taking the same
    // share of the knob's travel (0.44.1 went one note value per tick of the Q-Link: far too fast)
    bool lfoSpeedList(int index, std::vector<float>& L) const
    {
        int l = -1;
        for (int k = 0; k < kNumLfo; ++k) if (index == kEFx + lfoSet(k, lfSpeed)) l = k;
        if (index == kLv0) l = std::min(std::max((int)std::lround(get(kLfoSel)), 0), kNumLfo - 1);   // the LFO page's Speed
        if (l < 0 || get(kEFx + lfoSet(l, lfSync)) < 0.5f) return false;
        const int mi = (int)std::lround(get(kEFx + lfoSet(l, lfMult)));
        L.clear(); L.push_back(0.0f);
        for (int i = 0; i < kNumLfoRates; ++i)
        {
            const float sp = std::min(63.0f, (float)(16.0 / (kLfoRateBars[i] * multFactor(mi))));
            if (sp >= 0.05f && lfoRateIndex(sp, mi) == i) { L.push_back(sp); L.push_back(-sp); }
        }
        std::sort(L.begin(), L.end());
        L.erase(std::unique(L.begin(), L.end()), L.end());
        return L.size() >= 2;
    }
    float fromHost(int index, float v) override
    {
        if (index < 0 || index >= kNumParams || qlPending_.empty()) return v;
        if (!dynNames_.load(std::memory_order_acquire)) return v;   // only once the audio runs (the build's dump sweeps values)
        {
            std::vector<float> L;
            if (lfoSpeedList(index, L))
            {
                const mpc::Param& p = param(index);
                const int N = (int)L.size();
                const float cur = p.toPlain(getNormalised(index));
                int k = 0; for (int j = 1; j < N; ++j) if (std::fabs(L[(size_t)j] - cur) < std::fabs(L[(size_t)k] - cur)) k = j;
                float& last = qlHost_[(size_t)index]; float& pos = qlAcc_[(size_t)index];
                const float vp = p.toPlain(v);
                for (int j = 0; j < N; ++j) if (std::fabs(L[(size_t)j] - vp) < 1e-3f) { last = v; pos = (float)j / (float)(N - 1); return v; }   // on a note
                const float dPrev = v - last, dCur = v - p.toNormalised(L[(size_t)k]);
                const float d = std::fabs(dPrev) < 1e-7f ? dCur : std::fabs(dPrev) <= std::fabs(dCur) ? dPrev : dCur;
                last = v;
                if (std::fabs(d) > 0.25f) { pos = -1.0f; return v; }                  // a jump (0.44.1 puts it on the nearest note)
                if (pos < -0.5f || (int)std::lround(std::min(std::max(pos, 0.0f), 1.0f) * (N - 1)) != k) pos = (float)k / (float)(N - 1);
                pos = std::min(1.0f, std::max(0.0f, pos + d * std::max(0.25f, get(kQlStep) * 0.01f)));
                const int k2 = std::min(std::max((int)std::lround(pos * (N - 1)), 0), N - 1);
                if (k2 != k) { qlPending_[(size_t)index].store(1, std::memory_order_release); qlAny_.store(true, std::memory_order_release); }
                return p.toNormalised(L[(size_t)k2]);
            }
        }
        const int n = stepsOf(index);
        if (n < 2 || n > 32) return v;
        const float st = 1.0f / (float)(n - 1);
        float& last = qlHost_[(size_t)index]; float& pos = qlAcc_[(size_t)index];
        if (std::fabs(v - std::round(v / st) * st) < 2e-4f) { last = v; pos = v; return v; }   // on a step: screen, wheel, preset
        const int k = std::min(std::max((int)std::lround(getNormalised(index) / st), 0), n - 1);
        const float dPrev = v - last, dCur = v - (float)k * st;
        const float d = std::fabs(dPrev) < 1e-7f ? dCur : std::fabs(dPrev) <= std::fabs(dCur) ? dPrev : dCur;
        last = v;
        if (std::fabs(d) > 0.25f) { pos = v; return v; }                               // a jump (automation)
        // the knob's position, from where the setting is (moved elsewhere since: start again from its value)
        if (pos < -0.5f || (int)std::lround(std::min(std::max(pos, 0.0f), 1.0f) / st) != k) pos = (float)k * st;
        pos = std::min(1.0f, std::max(0.0f, pos + d * std::max(0.25f, get(kQlStep) * 0.01f)));
        const int k2 = std::min(std::max((int)std::lround(pos / st), 0), n - 1);
        if (k2 != k) { qlPending_[(size_t)index].store(1, std::memory_order_release); qlAny_.store(true, std::memory_order_release); qlSteps_.fetch_add(1, std::memory_order_relaxed); }
        return (float)k2 * st;
    }
    std::vector<float> qlHost_ = std::vector<float>((size_t)kNumParams, -10.0f), qlAcc_ = std::vector<float>((size_t)kNumParams, -1.0f);
    std::vector<std::atomic<uint8_t>> qlPending_ = std::vector<std::atomic<uint8_t>>((size_t)kNumParams);
    std::atomic<bool> qlAny_{false};
    std::atomic<int> qlSteps_{0};
    const char* dynamicName(int index) const override
    {
        if (!dynNames_.load(std::memory_order_acquire)) return nullptr;
        if (index == kScV0 + scLenSync) return "SC Length";   // 0.57: ms or a note value
        const int mv = mvOfIdx(index);
        if (mv < 0) return nullptr;
        // 0.57: 12 slots packed to the left; a slot the effect does not use has no name (its Q-Link does nothing)
        static const char* n[3][kNumMvAll] = {
            {"Dly Time", "Dly Fdbk", "Dly Width", "Dly Pre", "Dly Level", "Dly HP", "Dly LP", "Dly>Rev", "Ping Pong", "Tempo Sync", "Dly Out", "FX LFO Pad"},
            {"Rev Size", "Rev Pre", "Rev Damp", "Rev Level", "Rev HP", "Rev LP", "Rev Out", "Rev Type", "Freeze", "Tempo Sync", "FX LFO Pad", " "},
            {"Cho Depth", "Cho Speed", "Cho Width", "Cho Level", "Cho HP", "Cho LP", "Cho>Rev", "Cho Out", "Rich", "Tempo Sync", "Cho Mode", "FX LFO Pad"} };
        const int e = std::min(std::max((int)std::lround(get(kMfxSel)), 0), 2);
        return n[e][mv];
    }
    std::atomic<bool> dynNames_{false};
    std::string simRefForTest(int pad) const { return simPad_[pad].ref; }
    int displayUpdatesForTest() const { return displayUpdates_.load(); }
    void loadKitForTest(int bank, int prog) { std::lock_guard<std::mutex> l(stateMutex_); loadKit(bank, prog); }
    int hueForTest(int k) { return hueOf(k); }
    std::vector<uint8_t> oxiPacketForTest() const { const auto p = oxiPacket(); return std::vector<uint8_t>(p.begin(), p.end()); }
    std::string oxiStateForTest() const { return oxiShown_; }
  private:
    // 0.47: pad banks. On a plugin track each MPC bank is one octave above the previous one (A pad 1 = Base, B = +12,
    // C = +24, D = +36 ...), so neighbouring banks share 4 notes; A, C, E, G never overlap. A plays; C, E, G (Base+24,
    // +48, +72) act on the page shown, silently. Returns (bank 0 = C, 1 = E, 2 = G) * 16 + pad, or -1.
    static int bankKey(int k)
    {
        for (int b = 0; b < 3; ++b) if (k >= 24 * (b + 1) && k < 24 * (b + 1) + kInst) return b * 16 + (k - 24 * (b + 1));
        return -1;
    }
    void bankAction(int bank, int pad)   // audio thread: only flags; the worker acts
    {
        const uint32_t bit = 1u << pad;
        const int pmd = padMode_.load(std::memory_order_acquire);
        auto select = [&] {
            if (get(kPadLoad) >= 0.5f && padLoadArmed_.exchange(false)) padLoadHit_.store(pad, std::memory_order_release);
            pendingPad_.store(pad | kLiveBit | kSelBit | (kWhySel << 12), std::memory_order_release);   // select only, silent
        };
        switch (pmd)
        {
        case 1:   // GEN: Keep / Change, new sound for this pad, a near sound from the library
            if (bank == 0) genToggle_.fetch_xor(bit, std::memory_order_acq_rel);
            else (bank == 1 ? bankRegen_ : bankSimilar_).fetch_or(bit, std::memory_order_acq_rel);
            break;
        case 2:   // MUTE, MIXER: mute, solo, mute while held
            if (bank == 0) muteToggle_.fetch_xor(bit, std::memory_order_acq_rel);
            else if (bank == 1) soloToggle_.fetch_xor(bit, std::memory_order_acq_rel);
            else momMute_ |= bit;
            break;
        case 3:   // KITS: load kit 1..16 (C), 17..32 (E), 33..48 (G) of the bank
        {
            const int b = std::min(std::max((int)std::lround(get(kKitBank)), 0), 127);
            pendingKit_.store((1 << 20) | (b << 8) | (bank * 16 + pad + 1), std::memory_order_release);   // bit 20: an empty slot is skipped
            break;
        }
        case 4:   // SIMILAR: this pad (its neighbours in the list), next, previous
            if (bank == 0) select();
            else (bank == 1 ? bankSimNext_ : bankSimPrev_).fetch_or(bit, std::memory_order_acq_rel);
            break;
        default:  // the other pages: select the pad without playing it, copy its settings, paste them
            if (bank == 0) select();
            else if (bank == 1) bankCopy_.store(pad, std::memory_order_release);
            else bankPaste_.fetch_or(bit, std::memory_order_acq_rel);
            break;
        }
    }
    // 0.47: copy / paste of a pad's settings (everything a kit keeps for the pad, but its sample)
    void bankCopyPaste()
    {
        Bulk bulk(*this);
        int nk = 0; const KitKey* keys = kitKeys(nk);
        const int c = bankCopy_.exchange(-1, std::memory_order_acq_rel);
        if (c >= 0 && c < kInst)
        {
            padClip_.assign((size_t)nk, 0.0f);
            for (int q = 0; q < nk; ++q) padClip_[(size_t)q] = get(keys[q].index(c));
            padClipFrom_ = c;
        }
        const uint32_t pm = bankPaste_.exchange(0, std::memory_order_acq_rel);
        if (!pm) return;
        if (padClip_.size() != (size_t)nk) return;   // nothing copied yet
        for (int k = 0; k < kInst; ++k)
        {
            if (!(pm & (1u << k))) continue;
            for (int q = 0; q < nk; ++q)
            {
                const int idx = keys[q].index(k);
                if (idx == pidx(pSample, k)) continue;   // the sample stays
                set(idx, padClip_[(size_t)q]); notifyHostParameterChanged(idx);
            }
        }
    }
    void updatePadMode()
    {   // 0.41: GEN / MUTE take the pads while their page is shown. The MPC asks a page's texts when it opens and when
        // they are notified while it shows: the probe is notified every 400 ms and the page counts as shown while the
        // MPC keeps asking (1.5 s). Another page's probe ends it at once.
        const int pg = page_.load(std::memory_order_acquire);
        const int64_t t = nowMs();
        int mode = 0;
        if (pg == pgGen || pg == pgMute || pg == pgMixer || pg == pgKits || pg == pgSim)   // 0.47: + MIXER, KITS, SIMILAR
        {
            if (t - padProbeAskMs_ >= 400)
            { padProbeAskMs_ = t; queueNotify(pg == pgGen ? kProbeG : pg == pgMute ? kProbeMu : pg == pgMixer ? kProbeM : pg == pgKits ? kProbeK : kProbeSi); }
            if (t - probeFetchMs_.load(std::memory_order_acquire) < 1500)
                mode = pg == pgGen ? 1 : (pg == pgMute || pg == pgMixer) ? 2 : pg == pgKits ? 3 : 4;
        }
        if (mode != padMode_.load(std::memory_order_relaxed)) tk::bb::event(tk::bb::thWorker, "page mode", mode);
        padMode_.store(mode, std::memory_order_release);
        const uint32_t gt = genToggle_.exchange(0, std::memory_order_acq_rel), mt = muteToggle_.exchange(0, std::memory_order_acq_rel),
                       stg = soloToggle_.exchange(0, std::memory_order_acq_rel);
        for (int k = 0; k < kInst; ++k)
        {
            auto flip = [&](int idx) { set(idx, get(idx) >= 0.5f ? 0.0f : 1.0f); notifyHostParameterChanged(idx); };
            if (gt & (1u << k)) flip(kGenKeep0 + k);
            if (mt & (1u << k)) flip(xidx(xMute, k));
            if (stg & (1u << k)) flip(xidx(xSolo, k));
        }
    }
    // ---- 0.44: SIMILAR ---------------------------------------------------------------------------------------------
    // Each pad keeps a reference (its sample when the walk began) and the sounds nearest to it. < PREV / NEXT > put the
    // previous / next one on the pad (heard in the groove, as Live's "swap to similar sample"), a tap on a line plays it,
    // a second tap (or LOAD, or the data-wheel push) puts it on the pad, SET REF makes the pad's sound the new reference,
    // VARY KIT gives every pad that is not Keep (the GEN page's Keep) a near sound, UNDO goes back (24 steps).
    struct SimRes { std::string path, name, folder; float match = 0.0f; int cls = -1; };
    // 0.53: limit = how far down the list goes now; more = the library has more (the list grows on the way down)
    struct SimPad { std::string ref, lastSet; std::vector<SimRes> list; uint64_t key = 0; int pos = -1, refCls = -1, refSrc = 0, limit = 96; bool refOk = false, more = false; };
    int simStep_ = 96;   // how many more sounds each time the list grows
    struct SimUndo { std::array<std::string, kInst> paths, refs; };

    std::string padPath(int pad)
    {
        const int idx = (int)std::lround(get(pidx(pSample, pad)));
        std::lock_guard<std::mutex> l(filesMx_);
        if (idx <= 0 || idx > (int)files_.size()) return std::string();
        const std::string& f = files_[(size_t)idx - 1];
        return !f.empty() && f[0] == '/' ? f : samplesDir_ + "/" + f;
    }
    static std::string simShort(const std::string& path, int parts)   // the last folders of a path: "Drums/909"
    {
        std::string r = path;
        size_t k = std::string::npos; int n = 0;
        for (size_t i = path.size(); i-- > 0;) if (path[i] == '/' && ++n == parts) { k = i; break; }
        if (k != std::string::npos) r = path.substr(k + 1);
        return r.size() > 46 ? "..." + r.substr(r.size() - 43) : r;
    }
    static std::string simName(const std::string& path)
    {
        std::string b = baseName(path); const size_t d = b.find_last_of('.'); if (d != std::string::npos && d > 0) b = b.substr(0, d);
        return b.size() > 34 ? b.substr(0, 33) + "~" : b;
    }
    tk::sim::Options simOptions(int refCls, int pad = -1)
    {
        tk::sim::Options o;
        for (int g = 0; g < 4; ++g) o.w[g] = std::max(0.0f, get(kSimW0 + g)) / 100.0f;
        o.w[4] = std::max(0.0f, get(kSimLen)) / 100.0f;
        if (o.w[0] + o.w[1] + o.w[2] + o.w[3] + o.w[4] <= 0.0f) o.w[0] = 1.0f;
        o.cls = get(kSimType) >= 0.5f ? refCls : -1;
        if (o.cls >= 0 && pad >= 0)   // 0.55: the pad's type (Gen NN, SIMILAR's Type) when it has one, else the sound's own
        {
            const int c = clsOfGenType((int)std::lround(get(kGen0 + pad)));
            if (c >= 0) o.cls = c;
        }
        static const int pf[5] = {0, 1, 2, 3, 5};
        o.perFolder = pf[std::min(std::max((int)std::lround(get(kSimFolder)), 0), 4)];
        o.limit = simStep_;
        return o;
    }
    uint64_t simKey(int pad)
    {
        uint64_t k = simGen_ * 31 + (uint64_t)std::lround(get(kGen0 + pad));   // 0.55: the pad's type
        for (int g = 0; g < 4; ++g) k = k * 131 + (uint64_t)std::lround(get(kSimW0 + g));
        k = k * 131 + (uint64_t)std::lround(get(kSimLen));
        k = k * 7 + (uint64_t)std::lround(get(kSimType)); k = k * 7 + (uint64_t)std::lround(get(kSimFolder));
        return k;
    }
    // the pad's reference and list, again if the options, the library or the pad's sound (changed elsewhere) changed
    void simRefresh(int pad, bool force)
    {
        SimPad& sp = simPad_[pad];
        const std::string cur = padPath(pad);
        if (cur.empty()) { if (!sp.ref.empty() || !sp.list.empty()) { sp = SimPad(); simDirty_ = true; } return; }
        if (cur != sp.ref && cur != sp.lastSet) { sp.ref = cur; sp.lastSet.clear(); sp.key = 0; sp.pos = -1; sp.limit = simStep_; }   // a new sound: the new reference
        const uint64_t key = simKey(pad);
        if (force || key != sp.key)
        {
            if (key != sp.key) sp.limit = simStep_;   // other options or library: from the top again
            sp.key = key; sp.list.clear(); sp.refOk = false; sp.more = false;
            if (simSounds_ > 0)
            {
                tk::sim::Query q;
                sp.refOk = lib_.featuresOf(sp.ref, q);
                if (sp.refOk)
                {
                    sp.refCls = q.f.cls; sp.refSrc = q.f.src;
                    tk::sim::Options o = simOptions(q.f.cls, pad); o.limit = sp.limit;
                    const auto hits = lib_.search(q, o);
                    sp.more = (int)hits.size() >= sp.limit;
                    for (const auto& h : hits)
                    {
                        SimRes r; r.path = lib_.pathOf(h.entry);
                        if (r.path.empty()) continue;
                        r.name = simName(r.path); r.folder = simShort(parentOf(r.path), 2); r.match = h.match; r.cls = lib_.clsOf(h.entry);
                        sp.list.push_back(std::move(r));
                    }
                }
            }
            simDirty_ = true;
        }
        int pos = -1;
        if (cur != sp.ref) for (size_t k = 0; k < sp.list.size(); ++k) if (sp.list[k].path == cur) { pos = (int)k; break; }
        if (pos != sp.pos) { sp.pos = pos; simDirty_ = true; }
    }
    // 0.53: the list goes on as far as the library does: near its end, the next 96 (the first ones stay where they are)
    void simGrow(int pad, int upTo)
    {
        SimPad& sp = simPad_[pad];
        if (!sp.more || upTo < (int)sp.list.size() - 8) return;
        sp.limit = std::max(sp.limit + simStep_, upTo + simStep_);
        const uint64_t key = sp.key; const int pos = sp.pos;
        simRefresh(pad, true);
        sp.key = key; if (sp.pos < 0) sp.pos = pos;
    }
    std::string simCount(const SimPad& sp) const { return std::to_string(sp.list.size()) + (sp.more ? "+" : ""); }
    void simMsg(const std::string& m, std::chrono::steady_clock::time_point now) { simMsg_ = m; simMsgUntil_ = now + std::chrono::seconds(4); simDirty_ = true; }
    void srcMsg(const std::string& m, std::chrono::steady_clock::time_point now) { srcMsg_ = m; srcMsgUntil_ = now + std::chrono::seconds(4); simDirty_ = true; }
    bool simPut(int pad, const std::string& path, std::chrono::steady_clock::time_point now)
    {
        if (path.empty()) { set(pidx(pSample, pad), 0.0f); notifyHostParameterChanged(pidx(pSample, pad)); return true; }
        const int k = addSamplePath(path);
        if (k <= 0) { simMsg("cannot load (list of samples full, or file missing)", now); return false; }
        set(gSamples, (float)files_.size());
        set(pidx(pSample, pad), (float)k); notifyHostParameterChanged(pidx(pSample, pad));
        simPad_[pad].lastSet = path;
        return true;
    }
    void simUndoPush()
    {
        SimUndo u;
        for (int i = 0; i < kInst; ++i) { u.paths[(size_t)i] = padPath(i); u.refs[(size_t)i] = simPad_[i].ref; }
        simUndo_.push_back(u);
        if (simUndo_.size() > 24) simUndo_.erase(simUndo_.begin());
    }
    void simPreview(const std::string& path)
    {
        if (get(kAutoPrev) < 0.5f || path.empty()) return;
        prevStop_.store(true);
        if (Sample* smp = loadFile(path, kPrevMaxSec, nullptr))
        {
            smp->refs.fetch_add(1);
            retired_.push_back({smp, std::chrono::steady_clock::now()});
            if (Sample* old = prevNew_.exchange(smp)) old->refs.fetch_sub(1);
        }
    }
    void simStep(int ci, int dir, std::chrono::steady_clock::time_point now)   // < PREV / NEXT >
    {
        simRefresh(ci, false);
        SimPad& sp = simPad_[ci];
        if (sp.list.empty()) { simMsg(sp.ref.empty() ? "this pad has no sample" : "no similar sound in the library", now); return; }
        const int np = sp.pos + dir;
        simGrow(ci, np);
        if (np >= (int)sp.list.size()) { simMsg("end of the list", now); return; }
        if (np < -1) { simMsg("this is the reference", now); return; }
        simUndoPush();
        const std::string& p = np < 0 ? sp.ref : sp.list[(size_t)np].path;
        if (!simPut(ci, p, now)) { simUndo_.pop_back(); return; }
        sp.pos = np; simSel_ = std::max(np, 0);
        char b[160];
        if (np < 0) std::snprintf(b, sizeof b, "pad %02d: back to the reference", ci + 1);
        else std::snprintf(b, sizeof b, "pad %02d <- %s  (%d / %s)", ci + 1, sp.list[(size_t)np].name.c_str(), np + 1, simCount(sp).c_str());
        simMsg(b, now);
    }
    void simLoadSel(int ci, std::chrono::steady_clock::time_point now)
    {
        simRefresh(ci, false);
        SimPad& sp = simPad_[ci];
        if (simSel_ < 0 || simSel_ >= (int)sp.list.size()) return;
        simUndoPush();
        if (!simPut(ci, sp.list[(size_t)simSel_].path, now)) { simUndo_.pop_back(); return; }
        sp.pos = simSel_;
        char b[160]; std::snprintf(b, sizeof b, "pad %02d <- %s  (%d / %s)", ci + 1, sp.list[(size_t)simSel_].name.c_str(), simSel_ + 1, simCount(sp).c_str());
        simMsg(b, now);
    }
    int simVary(std::chrono::steady_clock::time_point now, bool settings)   // settings (0.45, Same Kit): the changed pads' settings go back to their defaults
    {
        // 0.48: each press goes further down the reference's list from the pad's current sound (Close: the next one,
        // Medium: 2 further, Far: 5 further; from the reference: rank 1, 3, 9), never a sound on another pad; at the end
        // of the list it starts again (0.53: the list grows with the library first; only its very end starts again). (0.44..0.47 drew at random among ranks 1-3 / 3-10 / 9-30: a few sounds over and over.)
        static const int lo[3] = {0, 2, 8}, step[3] = {1, 2, 5};
        const int a = std::min(std::max((int)std::lround(get(kSimAmt)), 0), 2);
        simUndoPush();
        std::vector<std::string> used;
        for (int i = 0; i < kInst; ++i) if (get(kGenKeep0 + i) >= 0.5f) used.push_back(padPath(i));
        int changed = 0, kept = 0, none = 0;
        for (int i = 0; i < kInst; ++i)
        {
            if (get(kGenKeep0 + i) >= 0.5f) { ++kept; continue; }
            if (padPath(i).empty()) continue;
            simRefresh(i, false);
            SimPad& sp = simPad_[i];
            simGrow(i, sp.pos < 0 ? lo[a] : sp.pos + step[a] + kInst);   // 0.53: further down rather than back to the top
            const int n = (int)sp.list.size();
            auto free_ = [&](int k) { return k != sp.pos && std::find(used.begin(), used.end(), sp.list[(size_t)k].path) == used.end(); };
            int k = -1;
            if (n > 0)
            {
                int start = sp.pos < 0 ? lo[a] : sp.pos + step[a];   // from the sound the pad has now (after NEXT > too)
                if (start >= n) start = std::min(lo[a], n - 1);   // the end of the list: again from the top
                for (int t = 0; t < n && k < 0; ++t) { const int c = (start + t) % n; if (free_(c)) k = c; }
            }
            if (k < 0) { ++none; continue; }
            if (settings) padDefaults(i);
            if (simPut(i, sp.list[(size_t)k].path, now)) { sp.pos = k; used.push_back(sp.list[(size_t)k].path); ++changed; }
        }
        if (!changed) simUndo_.pop_back();
        char b[160]; std::snprintf(b, sizeof b, "VARY KIT: %d pads changed%s%s", changed, kept ? ", Keep pads left alone" : "", none ? ", some have nothing near" : "");
        simMsg(changed ? std::string(b) : std::string("VARY KIT: nothing to change (no library, or every pad is Keep)"), now);
        simDirty_ = true;
        return changed;
    }
    // 0.54: the library's type for a GEN type (-1: none)
    static int clsOfGenType(int t)
    {
        using namespace tk::syn; namespace sm = tk::sim;
        switch (t)
        {
            case stKick: return sm::cKick; case stSnare: return sm::cSnare; case stClap: return sm::cClap; case stHatC: return sm::cHat;
            case stHatO: return sm::cOpenHat; case stRim: return sm::cRim; case stTom: return sm::cTom; case stPerc: return sm::cPerc;
            case stBassShort: case stBassLong: return sm::cBass; case stChord: case stStab: return sm::cChord; case stPad: return sm::cPadSnd;
            case stRiser: return sm::cRiser; case stFx: return sm::cFx; case stCrash: return sm::cCrash; case stRide: return sm::cRide;
            case stRumble: return sm::cTexture; case st808: return sm::c808; case stShaker: return sm::cShaker; case stLead: return sm::cLead;
            case stVocal: return sm::cVocal; case stBreak: return sm::cDrumLoop;
            default: return -1;
        }
    }
    // a sound of the library of GEN type t, not one of `used`: of that exact type if there is one, else of a near type
    std::string randomOfType(int t, const std::vector<std::string>& used, uint32_t seed)
    {
        const int c = clsOfGenType(t);
        if (c < 0) return std::string();
        for (int loose = 0; loose < 2; ++loose)
        {
            std::vector<std::string> v = lib_.ofClass(c, loose != 0);
            v.erase(std::remove_if(v.begin(), v.end(), [&](const std::string& p) { return std::find(used.begin(), used.end(), p) != used.end(); }), v.end());
            if (!v.empty()) { std::mt19937 rng(seed ^ (uint32_t)nowMs()); return v[(size_t)(rng() % v.size())]; }
        }
        return std::string();
    }
    // 0.54: GEN > RANDOM: each pad that is not Keep gets a sound of its type (Gen NN) from the library, at random
    int genRandom(std::chrono::steady_clock::time_point now, bool settings, int& none)
    {
        simUndoPush();
        std::vector<std::string> used;
        for (int i = 0; i < kInst; ++i) if (get(kGenKeep0 + i) >= 0.5f) used.push_back(padPath(i));
        int changed = 0; none = 0;
        for (int i = 0; i < kInst; ++i)
        {
            if (get(kGenKeep0 + i) >= 0.5f) continue;
            const int t = (int)std::lround(get(kGen0 + i));
            if (t <= tk::syn::stKeep) continue;
            const std::string p = randomOfType(t, used, (uint32_t)i * 2654435761u + (uint32_t)changed);
            if (p.empty()) { ++none; continue; }
            if (settings) padDefaults(i);
            // 0.55: the sound RANDOM chose is the pad's new reference for SIMILAR (it stayed the one before: SIMILAR
            // then went on from that old sound)
            if (simPut(i, p, now)) { used.push_back(p); simPad_[i].lastSet.clear(); ++changed; }
        }
        if (!changed) simUndo_.pop_back();
        simDirty_ = true;
        return changed;
    }
    void simUndoPop(std::chrono::steady_clock::time_point now)
    {
        if (simUndo_.empty()) { simMsg("nothing to undo", now); return; }
        const SimUndo u = simUndo_.back(); simUndo_.pop_back();
        int n = 0;
        for (int i = 0; i < kInst; ++i)
        {
            if (padPath(i) != u.paths[(size_t)i]) { simPut(i, u.paths[(size_t)i], now); ++n; }
            simPad_[i].ref = u.refs[(size_t)i]; simPad_[i].lastSet = u.paths[(size_t)i]; simPad_[i].key = 0;
        }
        char b[96]; std::snprintf(b, sizeof b, "undone (%d pad%s), %d more step%s", n, n == 1 ? "" : "s", (int)simUndo_.size(), simUndo_.size() == 1 ? "" : "s");
        simMsg(b, now);
    }
    std::string srcCandidate()   // what ADD adds: the folder open in BROWSE, with all its subfolders
    {   // (0.44.1: no longer the selected subfolder: opening a folder often selects its first subfolder)
        std::lock_guard<std::mutex> l(brwMx_);
        return brwDir_;
    }
    void simTexts(std::chrono::steady_clock::time_point now)
    {
        const int ci = std::min(std::max(curInst_.load(), 0), kInst - 1);
        const SimPad& sp = simPad_[ci];
        const tk::sim::Library::Status st = lib_.status();
        const int n = (int)sp.list.size();
        simSel_ = std::max(0, std::min(simSel_, std::max(0, n - 1)));
        if (simSel_ < simTop_) simTop_ = simSel_;
        if (simSel_ >= simTop_ + kSimRows) simTop_ = simSel_ - kSimRows + 1;
        simTop_ = std::max(0, std::min(simTop_, std::max(0, n - kSimRows)));
        std::array<std::string, kSimRows> rows;
        if (n == 0)
        {
            if (simSources_ == 0) { rows[0] = "The library is empty. To fill it:"; rows[1] = "1. page BROWSE: open a folder of samples"; rows[2] = "2. here: ADD (right). The analysis starts,";
                                    rows[3] = "   in the background, while the transport is stopped."; }
            else if (sp.ref.empty()) rows[0] = "Pad " + std::to_string(ci + 1) + " has no sample: play or choose a pad with one.";
            else if (simSounds_ == 0) rows[0] = "The library has no sound yet: analysis to come.";
            else if (!sp.refOk) rows[0] = "Cannot read or analyse this pad's sample.";
            else { rows[0] = "Nothing similar in the library."; if (get(kSimType) >= 0.5f) rows[1] = "Same Type Off widens the search to every type."; }
        }
        for (int k = 0; k < kSimRows && n > 0; ++k)
        {
            const int i = simTop_ + k;
            if (i >= n) break;
            const SimRes& r = sp.list[(size_t)i];
            char b[200];
            std::snprintf(b, sizeof b, "%s%2d  %3d%%  %s   (%s)%s%s", i == sp.pos ? ">" : " ", i + 1, (int)std::lround(r.match), r.name.c_str(), r.folder.c_str(),
                          r.cls != sp.refCls && r.cls >= 0 ? "  " : "", r.cls != sp.refCls && r.cls >= 0 ? tk::sim::clsName(r.cls) : "");
            rows[(size_t)k] = b;
        }
        std::string query;
        if (!sp.ref.empty())
        {
            char b[200];
            std::snprintf(b, sizeof b, "Pad %02d  ref: %s  (%s%s)   %s", ci + 1, simName(sp.ref).c_str(), sp.refCls >= 0 ? tk::sim::clsName(sp.refCls) : "?",
                          sp.refSrc == tk::sim::csName ? "" : ", by ear", sp.pos < 0 ? "now: the reference" : ("now: " + std::to_string(sp.pos + 1) + " / " + simCount(sp)).c_str());
            query = b;
        }
        else query = "Pad " + std::to_string(ci + 1) + ": no sample";
        std::string info;
        if (now < simMsgUntil_) info = simMsg_;
        else if (simSources_ == 0) info = "Library: no folder yet";
        else if (st.scanning && st.learning) info = "Library: sorting the types (from the named sounds)";
        else if (st.scanning && st.lengths) info = "Library: reading the files' lengths " + std::to_string(st.done) + " / " + std::to_string(st.todo);
        else if (st.scanning && st.todo == 0 && st.quick) info = "Library: checking the folders (" + std::to_string(st.folders + 1) + ")";
        else if (st.scanning && st.todo == 0) info = "Library: looking for files (" + std::to_string(st.listed) + " in " + std::to_string(st.folders + 1) + " folders)";
        else if (st.scanning && st.waiting)
            info = "Analysis paused while the transport runs (Analyse: When Stopped)  " + std::to_string(st.done) + " / " + std::to_string(st.todo);
        else if (st.scanning)
        {
            const int pct = st.todo > 0 ? (int)(100.0 * st.done / st.todo) : 0;
            std::string eta;
            if (st.etaSec >= 0.0)
            {
                const int m = (int)std::lround(st.etaSec / 60.0);
                eta = st.etaSec < 60.0 ? "  -  under a minute left" : m < 60 ? "  -  about " + std::to_string(m) + " min left"
                    : "  -  about " + std::to_string(m / 60) + " h " + (m % 60 < 10 ? "0" : "") + std::to_string(m % 60) + " left";
            }
            const int so = (int)(st.busySec / 60.0);
            info = "Analysing " + std::to_string(st.done) + " / " + std::to_string(st.todo) + " (" + std::to_string(pct) + " %)"
                 + (so >= 1 ? "  " + std::to_string(so) + " min done" : std::string()) + eta;
        }
        else
        {
            info = std::to_string(st.active) + " sounds, " + std::to_string(simSources_) + " folder" + (simSources_ > 1 ? "s" : "")
                 + (st.offline ? " (" + std::to_string(st.offline) + " offline)" : "");
            if (st.lastFiles > 0)   // 0.45: how long the last analysis took
            {
                const int m = (int)std::lround(st.lastSec / 60.0);
                const std::string took = st.lastSec < 60.0 ? std::to_string((int)std::lround(st.lastSec)) + " s"
                                       : m < 60 ? std::to_string(m) + " min" : std::to_string(m / 60) + " h " + (m % 60 < 10 ? "0" : "") + std::to_string(m % 60);
                info += "  |  last: " + std::to_string(st.lastFiles) + " files in " + took + ", "
                      + std::to_string((int)std::lround(1000.0 * st.lastSec / st.lastFiles)) + " ms each";
            }
        }
        // the library's folders
        const int ns = (int)simSrc_.size();
        srcSel_ = std::max(0, std::min(srcSel_, std::max(0, ns - 1)));
        if (srcSel_ < srcTop_) srcTop_ = srcSel_;
        if (srcSel_ >= srcTop_ + kSrcRows) srcTop_ = srcSel_ - kSrcRows + 1;
        srcTop_ = std::max(0, std::min(srcTop_, std::max(0, ns - kSrcRows)));
        std::array<std::string, kSrcRows> srows;
        for (int k = 0; k < kSrcRows; ++k)
        {
            const int i = srcTop_ + k;
            if (i >= ns) { if (ns == 0 && k == 0) srows[0] = "(no folder)"; break; }
            const tk::sim::Source& so = simSrc_[(size_t)i];
            char b[160];
            const std::string cnt = !so.mounted ? std::string("offline")
                                  : std::to_string(so.count) + (so.folders > 0 ? " (+" + std::to_string(so.folders) + " sub)" : std::string());
            std::snprintf(b, sizeof b, "%s  %s  %s", !so.mounted ? "--" : so.on ? "ON" : "OFF", simShort(so.path, 2).c_str(), cnt.c_str());
            srows[(size_t)k] = b;
        }
        std::string sinfo;
        if (now < srcMsgUntil_) sinfo = srcMsg_;
        else { const std::string c = srcCandidate(); sinfo = c.empty() ? "ADD: open a folder in BROWSE first" : "ADD: " + simShort(c, 2) + " + subfolders"; }
        // only what changed is announced (the MPC then asks the new text)
        std::lock_guard<std::mutex> l(simMx_);
        auto upd = [&](std::string& dst, const std::string& v, int index) { if (dst != v) { dst = v; set(index, (float)(++simSeq_ % 100000)); notifyHostParameterChanged(index); } };
        for (int k = 0; k < kSimRows; ++k) upd(simRowText_[k], rows[(size_t)k], kSimRow0 + k);
        upd(simQueryText_, query, kSimQuery); upd(simInfoText_, info, kSimInfo);
        for (int k = 0; k < kSrcRows; ++k) upd(srcRowText_[k], srows[(size_t)k], kSrcRow0 + k);
        upd(srcInfoText_, sinfo, kSrcInfo);
        const float bar = n > 0 ? 1.0f - (float)(simSel_ - simTop_) / (float)(kSimRows - 1) : 1.0f;
        if (std::fabs(get(kSimSel) - bar) > 1e-5f) { set(kSimSel, bar); notifyHostParameterChanged(kSimSel); }
        // the bar: hidden when idle, an empty track while listing, then the share analysed
        const float prog = !st.scanning || (st.quick && st.todo <= 0 && !st.learning) ? 0.0f : (st.todo <= 0 || st.learning) ? 1.0f / 40.0f
                         : (1.0f + std::floor(39.0f * (float)st.done / (float)st.todo)) / 40.0f;
        if (std::fabs(get(kSimProg) - prog) > 1e-4f) { set(kSimProg, prog); notifyHostParameterChanged(kSimProg); }
        const float sbar = ns > 0 ? 1.0f - (float)(srcSel_ - srcTop_) / (float)(kSrcRows - 1) : 1.0f;
        if (std::fabs(get(kSrcSel) - sbar) > 1e-5f) { set(kSrcSel, sbar); notifyHostParameterChanged(kSrcSel); }
    }
    void processSimilar(std::chrono::steady_clock::time_point now)
    {
        simBusy_.store(playing_.load(std::memory_order_relaxed) && get(kSimScan) < 0.5f);
        if (!simStarted_)
        {
            simStarted_ = true;
            lib_.start(mpc::contentPath("Similar"),
                       [](const std::string& path, double sec, tk::sim::Audio& a) {
                           dsp::WavData w;
                           if (!tk::loadAudio(path, w, sec) || w.numFrames() == 0) return false;
                           a.sr = w.sampleRate; a.mono.assign(w.numFrames(), 0.0f);
                           const float g = 1.0f / (float)w.numChannels();
                           for (const auto& c : w.channels) for (size_t i = 0; i < a.mono.size() && i < c.size(); ++i) a.mono[i] += c[i] * g;
                           return true; },
                       [](const std::string& d) { return tk::listDir(d); },
                       [this] { return simBusy_.load(); });
        }
        const float b[2] = {get(kSimEnter), 0.0f};
        const int knob = (int)std::lround(get(kSimKnob));
        if (stateLoaded_.load(std::memory_order_acquire) || !simBaseline_)
        { simBaseline_ = true; simEnter_ = b[0]; pushSync(psSimPrev, psSameKit); pushSync(psGenRandom, psGenRandom); simKnobLast_ = knob; return; }
        // the library: every 1.5 s (generation, folders, counts)
        if (now - simPollAt_ > std::chrono::milliseconds(1500))
        {
            simPollAt_ = now;
            const uint64_t g = lib_.generation();
            const tk::sim::Library::Status st = lib_.status();
            std::vector<tk::sim::Source> so = lib_.sources();
            bool same = so.size() == simSrc_.size();
            for (size_t k = 0; same && k < so.size(); ++k) same = so[k].path == simSrc_[k].path && so[k].on == simSrc_[k].on && so[k].count == simSrc_[k].count && so[k].mounted == simSrc_[k].mounted && so[k].folders == simSrc_[k].folders;
            if (!same) { simSrc_.swap(so); simDirty_ = true; }
            simSources_ = (int)simSrc_.size();
            if (st.active != simSounds_) { simSounds_ = st.active; simDirty_ = true; }
            if (g != simLibGen_) { simLibGen_ = g; simGen_ = g; simDirty_ = true; }
            simDirty_ = true;   // the status line moves while analysing
        }
        const int ci = std::min(std::max(curInst_.load(), 0), kInst - 1);
        if (ci != simCur_) { simCur_ = ci; simSel_ = std::max(simPad_[ci].pos, 0); simTop_ = 0; simDirty_ = true; }
        simRefresh(ci, false);
        if (took(psSimNext)) simStep(ci, +1, now);
        if (took(psSimPrev)) simStep(ci, -1, now);
        if (took(psSimLoad)) simLoadSel(ci, now);
        if (b[0] != simEnter_) { simEnter_ = b[0]; simLoadSel(ci, now); }
        if (took(psSimRef))
        {
            SimPad& sp = simPad_[ci]; const std::string cur = padPath(ci);
            if (cur.empty()) simMsg("this pad has no sample", now);
            else { sp.ref = cur; sp.lastSet.clear(); sp.key = 0; sp.pos = -1; simSel_ = 0; simRefresh(ci, true); simMsg("new reference: " + simName(cur), now); }
        }
        if (took(psSimVary)) simVary(now, false);
        if (took(psSameKit))   // 0.46: GEN > SIMILAR: the pads that are not Keep get a near sound from the library
        {
            const bool settings = get(kKitScope) >= 0.5f;
            const int n = simVary(now, settings);
            const std::string m = n > 0 ? "Similar: " + std::to_string(n) + " pads new" + (settings ? ", settings reset" : "")
                                : "Similar: nothing near (is the library filled?)";
            { std::lock_guard<std::mutex> l(kitMx_); genInfo_ = m; }
            genSeq_ = (genSeq_ + 1) % 100000; set(kGenInfo, (float)genSeq_); notifyHostParameterChanged(kGenInfo);
        }
        if (took(psGenRandom))   // 0.54
        {
            const bool settings = get(kKitScope) >= 0.5f;
            int none = 0;
            const int n = genRandom(now, settings, none);
            char m[160];
            if (n > 0) std::snprintf(m, sizeof m, "Random: %d pads new%s%s", n, settings ? ", settings reset" : "", none ? (", " + std::to_string(none) + " types not in the library").c_str() : "");
            else std::snprintf(m, sizeof m, "Random: nothing of these types in the library (is it filled?)");
            { std::lock_guard<std::mutex> l(kitMx_); genInfo_ = m; }
            genSeq_ = (genSeq_ + 1) % 100000; set(kGenInfo, (float)genSeq_); notifyHostParameterChanged(kGenInfo);
        }
        if (took(psSimUndo)) simUndoPop(now);
        // the list: knob (one step = one line, plays it once it rests), touch (slide = scroll, tap = play, tap again = load)
        if (simSel_ >= (int)simPad_[ci].list.size() - 8) simGrow(ci, simSel_ + 1);   // 0.53: near the end, the next sounds
        const int nl = (int)simPad_[ci].list.size();
        if (knob != simKnobLast_)
        {
            simSel_ = std::max(0, std::min(nl - 1, simSel_ + knob - simKnobLast_)); simKnobLast_ = knob; simKnobAt_ = now; simPrevPending_ = true; simDirty_ = true;
        }
        else if ((knob < 24 || knob > 103) && now - simKnobAt_ > std::chrono::milliseconds(500))
        { set(kSimKnob, 64.0f); notifyHostParameterChanged(kSimKnob); simKnobLast_ = 64; }
        if (simPrevPending_ && now - simKnobAt_ > std::chrono::milliseconds(250))
        { simPrevPending_ = false; if (simSel_ < nl) simPreview(simPad_[ci].list[(size_t)simSel_].path); }
        readTouch(19, simTouch_);
        if (simTouch_.pressed) { simDrag_ = false; simPressRow_ = std::min(kSimRows - 1, std::max(0, (int)((1.0f - simTouch_.y) * kSimRows))); simTop0_ = simTop_; }
        if (simTouch_.down)
        {
            const float rows = (simTouch_.y - simTouch_.y0) * (float)kSimRows;
            if (!simDrag_ && std::fabs(rows) >= 0.6f) simDrag_ = true;
            if (simDrag_)
            {
                const int top = std::max(0, std::min(std::max(0, nl - kSimRows), simTop0_ + (int)std::lround(rows)));
                if (top != simTop_) { simTop_ = top; simSel_ = std::max(top, std::min(top + kSimRows - 1, simSel_)); simDirty_ = true; }
            }
        }
        else if (simWasDown_ && !simDrag_)
        {
            const int idx = simTop_ + simPressRow_;
            if (idx < nl)
            {
                if (idx == simSel_ && now - simTapAt_ < std::chrono::seconds(4)) simLoadSel(ci, now);   // the same line again: load
                else { simSel_ = idx; simPreview(simPad_[ci].list[(size_t)idx].path); }
                simTapAt_ = now; simDirty_ = true;
            }
        }
        simWasDown_ = simTouch_.down;
        // the library's folders
        readTouch(20, srcTouch_);
        if (!srcTouch_.down && srcWasDown_)
        {
            const int idx = srcTop_ + std::min(kSrcRows - 1, std::max(0, (int)((1.0f - srcTouch_.y0) * kSrcRows)));
            if (idx < (int)simSrc_.size()) { srcSel_ = idx; simDirty_ = true; }
        }
        srcWasDown_ = srcTouch_.down;
        const bool haveSel = srcSel_ >= 0 && srcSel_ < (int)simSrc_.size();
        if (took(psSrcAdd))
        {
            const std::string c = srcCandidate();
            if (c.empty()) srcMsg("open a folder in BROWSE first", now);
            else { srcMsg(simShort(c, 2) + ": " + lib_.addSource(c), now); simPollAt_ = {}; }
        }
        if (took(psSrcRemove))
        {
            if (!haveSel) srcMsg("choose a folder (touch it) first", now);
            else if (srcRemoveArm_ != simSrc_[(size_t)srcSel_].path || now - srcRemoveAt_ > std::chrono::seconds(4))
            { srcRemoveArm_ = simSrc_[(size_t)srcSel_].path; srcRemoveAt_ = now; srcMsg("REMOVE again: " + simShort(srcRemoveArm_, 2) + " leaves the library", now); }
            else { srcMsg(lib_.removeSource(srcRemoveArm_), now); srcRemoveArm_.clear(); simPollAt_ = {}; }
        }
        if (took(psSrcOn) && haveSel)
        {
            const tk::sim::Source& so = simSrc_[(size_t)srcSel_];
            lib_.setSourceOn(so.path, !so.on);
            srcMsg(simShort(so.path, 2) + (so.on ? ": off (kept, not searched)" : ": on"), now); simPollAt_ = {};
        }
        if (took(psSrcScan))
        {
            const bool full = now - srcScanAt_ < std::chrono::seconds(3);   // twice: analyse everything again
            srcScanAt_ = now; lib_.requestScan(full, true);   // 0.53: every file listed again (the automatic passes only look at the folders)
            srcMsg(full ? "analysing every file again" : "listing every file again (SCAN twice: analyse everything)", now);
        }
        if (simDirty_ || now - simTextAt_ > std::chrono::milliseconds(500)) { simDirty_ = false; simTextAt_ = now; simTexts(now); }
    }

    // 0.42.1: drop folder. SDK plugins have no window of their own (the MPC draws them), so files cannot be dropped on
    // the plugin itself; instead, files dropped (in the Finder, the Explorer, or the MPC's browser) into Content/Drop
    // are taken in: samples go on the pads from Cur Pad on (in name order), an MPC program (.xpm, alone or in its
    // folder with its samples) becomes the kit, an MPCtakt kit (.json) is loaded. Taken files move to
    // Content/Dropped/<date>/, where the kit then finds them. Checked every second; a file still being copied (changed
    // in the last 2 s) waits.
    void updateDrop(std::chrono::steady_clock::time_point now)
    {
        if (now < dropAt_) return;
        dropAt_ = now + std::chrono::seconds(1);
        const std::string drop = mpc::contentPath("Drop");
        if (!dropMade_) { tk::makeDir(drop); dropMade_ = true; }
        std::vector<std::string> names = tk::listDir(drop);
        if (names.empty()) return;
        std::sort(names.begin(), names.end());
        const std::time_t tnow = std::time(nullptr);
        auto settled = [&](const std::string& p) {
            struct stat st; if (stat(p.c_str(), &st) != 0) return false;
            if (tnow - st.st_mtime < 2) return false;
            if (S_ISDIR(st.st_mode)) for (const std::string& n : tk::listDir(p)) { struct stat s2; if (stat((p + "/" + n).c_str(), &s2) == 0 && tnow - s2.st_mtime < 2) return false; }
            return true;
        };
        char stamp[32]; { std::time_t t = std::time(nullptr); std::tm tmv; localtime_r(&t, &tmv); std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tmv); }
        const std::string dest = mpc::contentPath("Dropped") + "/" + stamp;
        bool madeDest = false;
        auto moveIn = [&](const std::string& name) -> std::string {
            if (!madeDest) { tk::makeDir(mpc::contentPath("Dropped")); tk::makeDir(dest); madeDest = true; }
            const std::string to = dest + "/" + name;
            return std::rename((drop + "/" + name).c_str(), to.c_str()) == 0 ? to : std::string();
        };
        std::vector<std::string> audio;
        std::string msg;
        for (const std::string& n : names)
        {
            const std::string p = drop + "/" + n;
            if (!settled(p)) continue;
            if (isDir(p))
            {
                std::vector<std::string> inner = tk::listDir(p); std::sort(inner.begin(), inner.end());
                std::string xpm; for (const std::string& f : inner) if (isXpm(f)) { xpm = f; break; }
                const std::string to = moveIn(n); if (to.empty()) continue;
                if (!xpm.empty())
                {
                    int nf = 0, nt = 0; const KitState st = importXpm(to + "/" + xpm, &nf, &nt);
                    char b[128]; std::snprintf(b, sizeof b, st == ksBadFile ? "dropped %s: not a readable MPC program" : "dropped %s: %d of %d samples", xpm.c_str(), nf, nt); msg = b;
                }
                else for (const std::string& f : inner) if (tk::isAudioFile(f)) audio.push_back(to + "/" + f);
                continue;
            }
            const std::string ext = tk::extOf(n);
            if (ext == "xpm")
            {
                const std::string to = moveIn(n); if (to.empty()) continue;
                int nf = 0, nt = 0; const KitState st = importXpm(to, &nf, &nt);
                char b[128]; std::snprintf(b, sizeof b, st == ksBadFile ? "dropped %s: not a readable MPC program" : "dropped %s: %d of %d samples (drop its folder for all)", n.c_str(), nf, nt); msg = b;
            }
            else if (ext == "json")
            {
                const std::string to = moveIn(n); if (to.empty()) continue;
                kitPrev_.clear();
                const KitState st = loadKitFile(to);
                msg = "dropped " + n + (st == ksBadFile ? ": not an MPCtakt kit" : st == ksMissing ? ": kit loaded, samples missing" : ": kit loaded");
            }
            else if (tk::isAudioFile(n)) { const std::string to = moveIn(n); if (!to.empty()) audio.push_back(to); }
        }
        if (!audio.empty())
        {
            const int c0 = std::min(std::max(curInst_.load(), 0), kInst - 1);
            int put = 0;
            for (size_t i = 0; i < audio.size() && c0 + put < kInst; ++i)
            {
                const int k = addSamplePath(audio[i]);
                if (k <= 0) break;
                set(gSamples, (float)files_.size());
                set(pidx(pSample, c0 + put), (float)k); notifyHostParameterChanged(pidx(pSample, c0 + put));
                ++put;
            }
            char b[96]; std::snprintf(b, sizeof b, put == 1 ? "dropped: 1 sample on pad %02d" : "dropped: %d samples on pads %02d to %02d", put, c0 + 1, c0 + put);
            msg = b;
        }
        if (!msg.empty()) { std::lock_guard<std::mutex> l(brwMx_); brwInfo_ = msg; }
        if (!msg.empty()) brwShow(false);
    }
    std::chrono::steady_clock::time_point dropAt_{};
    bool dropMade_ = false;
    void updateGen(std::chrono::steady_clock::time_point now)
    {
        updatePadMode();
        if (!stateLoaded_.load(std::memory_order_acquire)) updateDrop(now);
        if (stateLoaded_.load(std::memory_order_acquire)) return;
        // 0.47: pad banks E / G on GEN (a new sound, a near sound for that pad), on SIMILAR (next / previous), copy / paste
        bankCopyPaste();
        if (const uint32_t rg = bankRegen_.exchange(0, std::memory_order_acq_rel)) genRun(false, get(kKitScope) >= 0.5f ? 2 : 0, rg);
        if (const uint32_t sm = bankSimilar_.exchange(0, std::memory_order_acq_rel) | bankSimNext_.exchange(0, std::memory_order_acq_rel))
            for (int k = 0; k < kInst; ++k) if (sm & (1u << k)) simStep(k, +1, now);
        if (const uint32_t sp = bankSimPrev_.exchange(0, std::memory_order_acq_rel))
            for (int k = 0; k < kInst; ++k) if (sp & (1u << k)) simStep(k, -1, now);
        const bool fresh = took(psGenNew);
        const bool go = took(psGenGo);
        if (!fresh && !go) return;
        // 0.46: Gen Scope. Sample Only: the new sound and how it plays (level, start / end, envelope, mode: a generated sound
        // needs them), the pad's filter, effects, LFOs ... stay. Sample + Settings: every setting back to its default first.
        genRun(fresh, get(kKitScope) >= 0.5f ? 2 : 0);
    }
    // the GEN generator: the pads that are not Keep get a new sound. scope (0.45, Same Kit): 0 = as GEN does it (the
    // sound and how it plays: level, start / end, envelope, mode), 1 = the sound only, 2 = every setting of the pad back
    // to its default, then as 0. Returns the number of pads made.
    int genRun(bool fresh, int scope, uint32_t only = 0xFFFFu)   // 0.47: only = these pads (bank E on GEN: even on Keep)
    {
        Bulk bulk(*this);
        const bool forced = only != 0xFFFFu;
        const int style = std::min(std::max((int)std::lround(get(kGenStyle)), 0), tk::syn::kNumStyles - 1);
        if (fresh)   // 0.41: pads on Keep are left alone
            for (int k = 0; k < kInst; ++k)
                if (get(kGenKeep0 + k) < 0.5f) { set(kGen0 + k, (float)tk::syn::defaultType(style, k)); notifyHostParameterChanged(kGen0 + k); }
        const uint32_t seed = (uint32_t)std::time(nullptr) * 2654435761u + (++genRun_) * 40503u;
        const int keySel = (int)std::lround(get(kGenKey));
        static int lastRoot = -1;
        int root = keySel > 0 ? 28 + (keySel - 1) : (fresh || lastRoot < 0 ? tk::syn::rootFor(seed) : lastRoot);
        if (root < 28) root += 12;
        lastRoot = root;
        char stamp[32]; { std::time_t t = std::time(nullptr); std::tm tmv; localtime_r(&t, &tmv); std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tmv); }
        const std::string dir = samplesDir_ + "/Gen/" + tk::syn::styleName(style) + " " + stamp + "-" + std::to_string(genRun_ % 1000);   // 0.41: never the folder of an earlier run
        tk::makeDir(samplesDir_ + "/Gen"); tk::makeDir(dir);
        int made = 0, failed = 0, libMissing = 0;
        for (int k = 0; k < kInst; ++k)
        {
            const int type = (int)std::lround(get(kGen0 + k));
            if (!(only & (1u << k)) || (!forced && get(kGenKeep0 + k) >= 0.5f) || type <= tk::syn::stKeep || type >= tk::syn::kNumTypes) continue;
            if (tk::syn::libraryOnly(type))   // 0.54: Vocal, Break Loop: a sound of the library, as RANDOM
            {
                std::vector<std::string> used;
                for (int i = 0; i < kInst; ++i) if (i != k) used.push_back(padPath(i));
                const std::string pth = randomOfType(type, used, seed + (uint32_t)k * 7919u);
                if (pth.empty()) { ++libMissing; continue; }
                if (scope == 2) padDefaults(k);
                if (simPut(k, pth, std::chrono::steady_clock::now())) { simPad_[k].lastSet.clear(); ++made; } else ++failed;
                continue;
            }
            const tk::syn::Sound snd = tk::syn::render(type, style, seed + (uint32_t)k * 7919u, 44100.0, root, blockTempo_ > 20.0 ? blockTempo_ : 0.0);
            char fn[96]; std::snprintf(fn, sizeof fn, "%02d %s.wav", k + 1, snd.name.c_str());
            const std::string path = dir + "/" + fn;
            if (snd.l.empty() || !tk::syn::writeWav(path, snd, 44100)) { ++failed; continue; }
            const int idx = addSamplePath(path);
            if (idx <= 0) { ++failed; continue; }
            if (scope == 1) { setPlain(pidx(pSample, k), (float)idx); notifyHostParameterChanged(pidx(pSample, k)); ++made; continue; }
            if (scope == 2) padDefaults(k);
            // the pad plays the whole sound; 0.54: at the pad's own level with Sample Only (a new sound changed it to the
            // sound's suggested level, 0.55 to 0.85), at the sound's level with Sample + Settings
            const std::pair<int, float> set1[] = { {pidx(pSample, k), (float)idx}, {pidx(pLevel, k), scope == 2 ? snd.level : get(pidx(pLevel, k))}, {pidx(pPitch, k), 0.0f},
                {pidx(pStart, k), 0.0f}, {pidx(pEnd, k), 1.0f}, {pidx(pReverse, k), 0.0f}, {pidx(pMode, k), snd.gate ? 1.0f : 0.0f},
                {pidx(pAttack, k), 0.0f}, {kSusTime0 + k, kSusInf}, {pidx(pSustain, k), 1.0f},
                {xidx(xChoke, k), (type == tk::syn::stHatO || type == tk::syn::stHatC) ? 1.0f : get(xidx(xChoke, k))} };
            for (const auto& q : set1) { setPlain(q.first, q.second); notifyHostParameterChanged(q.first); }
            ++made;
        }
        char b[160];
        std::snprintf(b, sizeof b, "%s %s: %d new%s%s", tk::syn::styleName(style), tk::syn::keyName(root), made, failed ? ", errors" : "",
                      libMissing ? ", Vocal / Break Loop: none in the library" : "");
        { std::lock_guard<std::mutex> l(kitMx_); genInfo_ = b; }
        genSeq_ = (genSeq_ + 1) % 100000; set(kGenInfo, (float)genSeq_); notifyHostParameterChanged(kGenInfo);
        return made;
    }
    // 0.45: every setting a kit keeps (level, envelope, filter, effects, LFOs ...) back to its default, for pad i
    void padDefaults(int i)
    {
        Bulk bulk(*this);
        int nk = 0; const KitKey* keys = kitKeys(nk);
        for (int q = 0; q < nk; ++q) { const int idx = keys[q].index(i); set(idx, param(idx).def); notifyHostParameterChanged(idx); }
        lastRev_[i] = false;
    }
    // 0.38: settings of sidechain g, lengths in samples at sr
    tk::ScSettings scSettings(int g, double sr) const
    {
        tk::ScSettings st;
        st.curve = std::min(std::max((int)std::lround(get(scIdx(g, scCurveF))), 0), tk::kNumScCurves - 1);
        st.tension = get(scIdx(g, scTension));
        st.attack = (int)std::lround(get(scIdx(g, scAttack)) * 0.001 * sr);
        st.hold = (int)std::lround(get(scIdx(g, scHold)) * 0.001 * sr);
        if (get(scIdx(g, scLenMode)) >= 0.5f)
        {
            const int i = std::min(std::max((int)std::lround(get(scIdx(g, scLenSync))), 0), kNumScSync - 1);
            st.total = (int)std::lround(kScSyncQuarters[i] * 60.0 / std::max(20.0, blockTempo_) * sr);
        }
        else st.total = (int)std::lround(get(scIdx(g, scLenMs)) * 0.001 * sr);
        st.held = get(scIdx(g, scTrigMode)) >= 0.5f;
        st.depth = get(scIdx(g, scDepth)) * 0.01f;
        st.velSens = get(scIdx(g, scVelSens)) * 0.01f;
        return st;
    }
    // 0.38: worker: LFO rings, LFO speed texts, STRETCH ruler, sidechain CCs
    void updateLive038(std::chrono::steady_clock::time_point now)
    {
        if (stateLoaded_.load(std::memory_order_acquire)) return;
        if (!ringInit_)
        {
            ringInit_ = true;
            for (int i = 0; i < kNumRings; ++i)
            {
                ringParam_[i] = -1;
                for (int q = 0; q < kNumParams; ++q) if (param(q).name == kRingNames[i]) { ringParam_[i] = q; break; }
            }
        }
        // sidechain CCs (queued by the audio thread), sent on the MIDI port
        for (;;)
        {
            const unsigned r = scQRead_.load(std::memory_order_relaxed);
            if (r == scQWrite_.load(std::memory_order_acquire)) break;
            const uint32_t m = scQ_[r & (kScQ - 1)];
            scQRead_.store(r + 1, std::memory_order_release);
            if (midiOut_.isOpen()) midiOut_.cc((int)(m >> 16) & 15, (int)(m >> 8) & 127, (int)m & 127);
        }
        if (now < liveAt_) return;
        liveAt_ = now + std::chrono::milliseconds(40);
        const int ci = std::min(std::max(curInst_.load(), 0), kInst - 1);
        {   // 0.39: meter of Cur Pad (WAVE, FILTER, EQ); sidechain lamps and play heads
            const float pk = meterVal_[ci].load(std::memory_order_relaxed);
            const double db = 20.0 * std::log10(std::max(pk, 1e-6f));
            const int fr = pk < 1e-4f ? 0 : std::min(kMeterFrames - 1, std::max(1, (int)std::lround((db + 48.0) / 48.0 * (kMeterFrames - 1))));
            setDisplay(kMeterCur, fr, false);
            for (int g = 0; g < 2; ++g)
            {
                const uint32_t tn = scTrigN_[g].load(std::memory_order_relaxed);
                if (tn != scTrigSeen_[g]) { scTrigSeen_[g] = tn; scLampOff_[g] = now + std::chrono::milliseconds(120); }
                setDisplay(kScLamp0 + g, now < scLampOff_[g] ? 1 : 0, false);
                const float pos = scPosSec_[g].load(std::memory_order_relaxed);
                const double h = pos < 0.0f ? 0.0 : std::min(1.0, pos / std::max(0.05, scSpanSec_[g]));
                if (std::fabs(get(kScHead0 + g) - h) > 0.004) { set(kScHead0 + g, (float)h); queueNotify(kScHead0 + g); }
            }
        }
        const bool fresh = liveInst_.load(std::memory_order_acquire) == ci;
        {   // 0.41: Dly Time's text follows Dly Sync
            const float dk = get(kDlySync);
            // 0.55.1: nudged: with only a notification the MPC kept the texts of the other mode (Rev Sync turned off still
            // showed note values)
            if (dk != dlyKey_) { const bool first = dlyKey_ < 0.0f; dlyKey_ = dk; if (!first) { nudgeAndNotify(kDlyMs); nudgeAndNotify(kMv0); } }
            const float rk = get(kRevSync);   // 0.55: Rev Pre / Rev Size texts follow Rev Sync
            if (rk != revKey_) { const bool first = revKey_ < 0.0f; revKey_ = rk; if (!first) { nudgeAndNotify(kRevPre); nudgeAndNotify(kRevSize); nudgeAndNotify(kMv0); nudgeAndNotify(kMv0 + 1); } }
            // 0.57: Dly Pre follows Dly Sync, Cho Speed follows Cho Sync
            if (dk != dlyPreKey_) { const bool first = dlyPreKey_ < 0.0f; dlyPreKey_ = dk; if (!first) { nudgeAndNotify(kDlyPre); nudgeAndNotify(mvIdx(3)); } }
            const float ck = get(kChoSync);
            if (ck != choKey_) { const bool first = choKey_ < 0.0f; choKey_ = ck; if (!first) { nudgeAndNotify(kChoSpeed); nudgeAndNotify(kMv0 + 1); } }
        }
        // 0.44.1: in Sync, Speed (LFO 1-3, Cur Pad) and Dly Time move one note value per step: a value the knob left
        // goes on to the next note value in the direction it turned (the MPC turns them as continuous knobs)
        if (!stateLoaded_.load(std::memory_order_acquire))
        {
            for (int l = 0; l < kNumLfo; ++l)
            {
                const int si = kEFx + lfoSet(l, lfSpeed);
                const bool sync = get(kEFx + lfoSet(l, lfSync)) >= 0.5f;
                const int mi = (int)std::lround(get(kEFx + lfoSet(l, lfMult)));
                const float key = (sync ? 1000.0f : 0.0f) + (float)mi + (float)ci * 1e5f;
                const float v = get(si);
                if (!sync) { lfoSnapKey_[l] = key; lfoSnap_[l] = v; continue; }
                std::vector<float> st; st.push_back(0.0f);
                for (int i = 0; i < kNumLfoRates; ++i)
                {
                    const float sp = std::min(63.0f, (float)(16.0 / (kLfoRateBars[i] * multFactor(mi))));
                    if (sp >= 0.05f && lfoRateIndex(sp, mi) == i) { st.push_back(sp); st.push_back(-sp); }
                }
                std::sort(st.begin(), st.end());
                float t = v;
                t = snapNearest(v, st);   // 0.57.4: a value set elsewhere goes on the nearest note; the knob steps in fromHost
                lfoSnapKey_[l] = key;
                if (std::fabs(t - v) > 2e-3f) { set(si, t); notifyHostParameterChanged(si); }
                lfoSnap_[l] = get(si);
            }
            const bool dsync = get(kDlySync) >= 0.5f;
            const float dv = get(kDlyMs);
            if (!dsync) { dlySnap_ = dv; dlySnapOn_ = false; }
            else
            {
                std::vector<float> st; for (int d = 0; d <= 12; ++d) st.push_back(dlyMsOfDiv(d));
                float t = dv;
                t = snapNearest(dv, st);   // 0.57.3: only puts a value set elsewhere (Sync turned on, a kit) on a note; the knob steps in fromHost
                dlySnapOn_ = true;
                if (std::fabs(t - dv) > 0.05f) { set(kDlyMs, t); notifyHostParameterChanged(kDlyMs); }
                dlySnap_ = get(kDlyMs);
            }
        }
        // LFO speed texts follow Sync, Mult and the tempo
        for (int l = 0; l < kNumLfo; ++l)
        {
            const float key = get(kEFx + lfoSet(l, lfSync)) * 1000.0f + get(kEFx + lfoSet(l, lfMult)) + (float)ci * 1e5f + (float)blockTempo_ * 1e-3f;
            if (key != speedKey_[l]) { speedKey_[l] = key; queueNotify(kEFx + lfoSet(l, lfSpeed)); queueNotify(fxIdx(lfoSet(l, lfSpeed), ci)); if (l == (int)std::lround(get(kLfoSel))) queueNotify(kLv0); }
        }
        // rings: where the LFOs of Cur Pad move each value (0 = no LFO on it)
        int destOf[kNumLfo]; float valOf[kNumLfo];
        for (int l = 0; l < kNumLfo; ++l) { destOf[l] = (int)std::lround(get(fxIdx(lfoSet(l, lfDest), ci))); valOf[l] = fresh ? liveVal_[l].load(std::memory_order_relaxed) : 0.0f; }
        const int fxPad = std::min(std::max((int)std::lround(get(kFxPad)) - 1, 0), kInst - 1);
        for (int i = 0; i < kNumRings; ++i)
        {
            const int pidxR = ringParam_[i];
            int frame = 0;
            if (pidxR >= 0)
            {
                static const int destOfRing[kNumRings] = { ldPitch, ldLevel, ldPan, ldStart, ldStart, ldCut, ldRes, ldDrive, ldEq1G, ldEq2G, ldEq3G, ldEq4G,
                    ldEq1F, ldEq2F, ldEq3F, ldEq4F, ldSrr, ldBits, ldSndDly, ldSndRev, ldSndCho, ldNxtSpeed, ldNxtSpeed, ldNxtSpeed,
                    ldNxtDepth, ldNxtDepth, ldNxtDepth, ldDlyFb, ldRevSize, ldChoDepth };
                const int d = destOfRing[i];
                float v = 0.0f; bool any = false;
                for (int l = 0; l < kNumLfo; ++l)
                {
                    if (destOf[l] != d) continue;
                    if (d == ldNxtSpeed || d == ldNxtDepth) { const int tgt = (i - (d == ldNxtSpeed ? 21 : 24)); if ((l + 1) % kNumLfo != tgt) continue; }
                    if ((d == ldDlyFb || d == ldRevSize || d == ldChoDepth) && ci != fxPad) continue;
                    v += valOf[l]; any = true;
                }
                if (any)
                {
                    const mpc::Param& pr = param(pidxR);
                    const double base = get(pidxR), range = (double)pr.max - (double)pr.min;
                    double m;
                    switch (d)
                    {
                        case ldPitch: m = base + 12.0 * v; break;
                        case ldLevel: m = base * (1.0 + 0.5 * v); break;
                        case ldPan: m = base + 0.5 * range * v; break;
                        case ldStart: m = base + 0.5 * range * v; break;
                        case ldCut: case ldEq1F: case ldEq2F: case ldEq3F: case ldEq4F: m = base * std::exp2((d == ldCut ? 5.0 : 3.0) * v); break;
                        case ldEq1G: case ldEq2G: case ldEq3G: case ldEq4G: m = base + 18.0 * v; break;
                        case ldSrr: m = base + 32.0 * v; break;
                        case ldBits: m = base + 8.0 * v; break;
                        case ldNxtSpeed: m = base * std::exp2(2.0 * v); break;
                        case ldNxtDepth: m = base * (1.0 + v); break;
                        default: m = base + range * v; break;   // % values: Reso, Drive, sends, Dly Fdbk, Rev Size, Cho Depth
                    }
                    m = std::min((double)pr.max, std::max((double)pr.min, m));
                    frame = 1 + (int)std::lround(pr.toNormalised((float)m) * (kRingFrames - 2));
                }
            }
            if ((int)std::lround(get(kRing0 + i)) != frame) { set(kRing0 + i, (float)frame); queueNotify(kRing0 + i); }
        }
        // STRETCH ruler: 9 texts across the WAVE view, time from Start (or bar.beat.tick at Orig BPM with Stretch on)
        // 0.57.2: the same 9 texts under WAVE's picture (time from Start) and AMP ENV's (time of the envelope)
        const int rpg = page_.load(std::memory_order_acquire);
        if (rpg == pgStretch || rpg == pgUnknown || rpg == pgWave || rpg == pgEnv)
        {
            const Sample* sm = published_[ci].load(std::memory_order_acquire);
            std::string t[kNumRulerT];
            if (rpg == pgEnv && envSpan_ > 0.0)
            {
                double w0, ww; viewOf(kEZoom, kEPos, w0, ww);
                const double T = envSpan_, spanMs = ww * T;
                for (int i = 0; i < kNumRulerT; ++i)
                {
                    const double ms = (w0 + ww * i / (kNumRulerT - 1)) * T;
                    char b[32];
                    if (spanMs < 2000.0) std::snprintf(b, sizeof b, "%.0f ms", ms); else std::snprintf(b, sizeof b, "%.2f s", ms * 0.001);
                    t[i] = b;
                }
            }
            else if (sm && sm->frames > 1)
            {
                const Region g = regionOf(ci, sm);
                double v0, vw; viewOf(kWZoom, kWPos, v0, vw, spanOf(g));
                const bool ts = rpg != pgWave && get(fxIdx(fsTsMode, ci)) >= 0.5f;
                const double bpm = std::max(20.0, (double)get(fxIdx(fsTsBpm, ci)));
                const double u0 = axisOf(g, g.playStart);
                for (int i = 0; i < kNumRulerT; ++i)
                {
                    const double u = v0 + vw * i / (kNumRulerT - 1);
                    char b[32];
                    if (ts)
                    {   // source time from Start -> beats at Orig BPM
                        const double srcSec = (u - u0) * g.inc * g.F / 44100.0;
                        const long ticks = std::lround(srcSec * bpm / 60.0 * 960.0);
                        const long a = std::labs(ticks);
                        std::snprintf(b, sizeof b, "%s%ld.%ld.%03ld", ticks < 0 ? "-" : "", a / 3840 + 1, (a / 960) % 4 + 1, a % 960);
                    }
                    else
                    {
                        const double sec = (u - u0) * g.F / 44100.0;
                        if (std::fabs(vw * g.F / 44100.0) < 2.0) std::snprintf(b, sizeof b, "%.0f ms", sec * 1000.0); else std::snprintf(b, sizeof b, "%.2f s", sec);
                    }
                    t[i] = b;
                }
            }
            for (int i = 0; i < kNumRulerT; ++i)
            {
                bool ch;
                { std::lock_guard<std::mutex> l(kitMx_); ch = rulerText_[i] != t[i]; if (ch) rulerText_[i] = t[i]; }
                if (ch) { rulerSeq_ = (rulerSeq_ + 1) % 100000; set(kRulerT0 + i, (float)rulerSeq_); queueNotify(kRulerT0 + i); }
            }
        }
    }
    // 0.35: the delay time in seconds: a note value at the tempo (Sync) or Dly Ms (Free)
    // 0.55: Rev Sync: Rev Pre and Rev Size as note values (the knobs keep their ranges: 11 and 10 steps)
    static constexpr int kRevPreDivs = 11, kRevDecDivs = 10;
    static const char* revPreName(int i) { static const char* n[kRevPreDivs] = {"0", "1/128", "1/64", "1/32T", "1/32", "1/16T", "1/16", "1/8T", "1/8", "1/8D", "1/4"}; return n[std::min(std::max(i, 0), kRevPreDivs - 1)]; }
    static double revPreQuarters(int i) { static const double q[kRevPreDivs] = {0, 1.0 / 32, 1.0 / 16, 1.0 / 12, 1.0 / 8, 1.0 / 6, 1.0 / 4, 1.0 / 3, 1.0 / 2, 3.0 / 4, 1.0}; return q[std::min(std::max(i, 0), kRevPreDivs - 1)]; }
    static const char* revDecName(int i) { static const char* n[kRevDecDivs] = {"1/2 beat", "1 beat", "2 beats", "3 beats", "1 bar", "6 beats", "2 bars", "3 bars", "4 bars", "8 bars"}; return n[std::min(std::max(i, 0), kRevDecDivs - 1)]; }
    static double revDecBeats(int i) { static const double b[kRevDecDivs] = {0.5, 1, 2, 3, 4, 6, 8, 12, 16, 32}; return b[std::min(std::max(i, 0), kRevDecDivs - 1)]; }
    static int revPreDivOf(float ms) { return std::min(kRevPreDivs - 1, std::max(0, (int)std::lround(ms / 200.0f * (kRevPreDivs - 1)))); }
    static int revDecDivOf(float pct) { return std::min(kRevDecDivs - 1, std::max(0, (int)std::lround(pct / 100.0f * (kRevDecDivs - 1)))); }
    bool revSync() const { return get(kRevSync) >= 0.5f; }
    float revKey_ = -1.0f, dlyPreKey_ = -1.0f, choKey_ = -1.0f;
    // 0.57: Dly Pre (Free: ms; Sync: the note values of Rev Pre over the knob's travel), Cho Speed in Sync (the LFO rates,
    // 8 bars .. 1/64, over the knob's travel)
    static int dlyPreDivOf(float ms) { return std::min(kRevPreDivs - 1, std::max(0, (int)std::lround(ms / 500.0f * (kRevPreDivs - 1)))); }
    double dlyPreMsNow() const
    {
        if (get(kDlySync) < 0.5f) return get(kDlyPre);
        return std::min(1000.0, revPreQuarters(dlyPreDivOf(get(kDlyPre))) * 60000.0 / revBpm());
    }
    static int choRateOf(float hz)
    {
        const double norm = std::log(std::min(8.0, std::max(0.05, (double)hz)) / 0.05) / std::log(160.0);
        return std::min(kNumLfoRates - 1, std::max(0, (int)std::lround(norm * (kNumLfoRates - 1))));
    }
    int choModeNow() const
    {
        const int m = std::min(std::max((int)std::lround(get(kChoMode)), 0), 2);
        return m == 0 && get(kChoFlanger) >= 0.5f ? 1 : m;   // 0.57's Flanger switch
    }
    double choHzNow() const
    {
        if (get(kChoSync) < 0.5f) return get(kChoSpeed);
        return 1.0 / (kLfoRateBars[choRateOf(get(kChoSpeed))] * 4.0 * 60.0 / revBpm());
    }
    double revBpm() const { return blockTempo_ > 20.0 ? blockTempo_ : 120.0; }
    // what the reverb runs with: Size 0..1 and the pre-delay (ms)
    double revSizeNow() const
    {
        if (!revSync()) return get(kRevSize) * 0.01;
        const int type = std::min(std::max((int)std::lround(get(kRevType)), 0), 4);
        return tk::FdnReverb::sizeOfRt60(type, revDecBeats(revDecDivOf(get(kRevSize))) * 60.0 / revBpm());
    }
    double revPreMsNow() const
    {
        if (!revSync()) return get(kRevPre);
        return std::min(1000.0, revPreQuarters(revPreDivOf(get(kRevPre))) * 60000.0 / revBpm());
    }

    double dlySeconds() const
    {
        if (get(kDlySync) < 0.5f) return std::min(2.0, std::max(0.001, (double)get(kDlyMs) * 0.001));
        return kDlyBeats[dlyDivOf(get(kDlyMs))] * 60.0 / std::max(20.0, blockTempo_);
    }
    // 0.41: Dly Time in Sync: the knob's travel (10..2000 ms, log) in 13 equal steps of note values (219 ms = 1/8D)
    static int dlyDivOf(float ms)
    {
        const double norm = std::log(std::min(2000.0, std::max(10.0, (double)ms)) / 10.0) / std::log(200.0);
        return std::min(12, std::max(0, (int)std::lround(norm * 12.0)));
    }
    static float dlyMsOfDiv(int d) { return (float)(10.0 * std::pow(200.0, std::min(std::max(d, 0), 12) / 12.0)); }
    // 0.38: Speed as the MPC shows it. Sync: the length of one cycle in bars / notes ("1 bar", "1/4", "1/8T", "2 bars"),
    // with Mult; Free: the value and its rate in Hz at the tempo.
    std::string lfoSpeedText(int l, int inst, bool proxy, float plain, bool sync) const
    {
        auto at = [&](int f) { return get(proxy ? kEFx + lfoSet(l, f) : fxIdx(lfoSet(l, f), inst)); };
        char b[48];
        const int mi = (int)std::lround(at(lfMult));
        if (std::fabs(plain) < 0.01f) { std::snprintf(b, sizeof b, "0 (stopped)"); return b; }
        if (sync)
        {   // 0.41: Speed x Mult as a note value
            const int ri = lfoRateIndex(plain, mi);
            std::snprintf(b, sizeof b, "%s%s", ri < 0 ? "0" : kLfoRateNames[ri], plain < 0 ? " rev" : ""); return b;
        }
        const double hz = std::fabs(lfoFreeHz(plain)) * multFactor(mi);
        std::snprintf(b, sizeof b, hz < 1.0 ? "%.3f Hz%s" : hz < 10.0 ? "%.2f Hz%s" : "%.1f Hz%s", hz, plain < 0 ? " rev" : "");
        return b;
    }
    // 0.46: LFO Polarity: Bipolar = the wave as it is (-1..1), Up = 0..1 (above the knob's value), Down = -1..0
    static float lfoShape(float raw, int pol) { return pol == 1 ? 0.5f * (raw + 1.0f) : pol == 2 ? -0.5f * (raw + 1.0f) : raw; }
    // 0.44.1: steps of a knob in Sync: the nearest allowed value, or the next one from `last` in the direction of `v`
    static float snapNearest(float v, const std::vector<float>& st)
    {
        float best = st.front();
        for (float x : st) if (std::fabs(x - v) < std::fabs(best - v)) best = x;
        return best;
    }
    static float snapStep(float v, float last, const std::vector<float>& st)
    {
        if (v > last) { for (float x : st) if (x > last + 1e-4f && x >= v - 1e-4f) return x; return st.back(); }
        for (auto it = st.rbegin(); it != st.rend(); ++it) if (*it < last - 1e-4f && *it <= v + 1e-4f) return *it;
        return st.front();
    }
    // 0.41: Mult as a factor: x1/8 .. x256 (index 3 = x1)
    static double multFactor(int mi) { return std::exp2((double)(std::min(std::max(mi, 0), 11) - 3)); }
    // 0.41: Sync: Speed 16 x1 = one cycle per bar (as the Digitakt: Speed x Mult / 128 cycles per beat... per bar here),
    // the period snapped (in log) to the nearest note value of kLfoRateNames; -1 = stopped
    static int lfoRateIndex(float spd, int mi)
    {
        const double a = std::fabs((double)spd) * multFactor(mi);
        if (a < 0.01) return -1;
        const double bars = 16.0 / a;
        int best = 0; double bd = 1e9;
        for (int i = 0; i < kNumLfoRates; ++i) { const double d = std::fabs(std::log(kLfoRateBars[i] / bars)); if (d < bd) { bd = d; best = i; } }
        return best;
    }
    // 0.40: Speed with Sync off: 0 stops, +-1..64 = 0.05 Hz .. about 30 Hz on an exponential scale (continuous)
    static double lfoFreeHz(float spd)
    {
        const double a = std::fabs((double)spd);
        if (a < 0.01) return 0.0;
        const double hz = 0.05 * std::exp2((a - 1.0) / 6.8);
        return spd < 0 ? -hz : hz;
    }
    // Speed with Sync on: the nearest of +-1, 2, 4, 8, 16, 32, 64 (0 stays 0), so Speed x Mult is always in time (0.31)
    static float lfoSpeed(float spd, bool sync)
    {
        if (!sync || std::fabs(spd) < 0.5f) return spd;
        const float a = std::min(64.0f, std::exp2(std::round(std::log2(std::fabs(spd)))));
        return spd < 0 ? -a : a;
    }
    // 0.31: what the FX pages show live for Cur Pad (audio thread -> worker)
    void publishLive(int k, float cut, const float* mods)
    {
        for (int l = 0; l < kNumLfo; ++l)
        {
            livePhase_[l].store((float)lfo_[k][l].phase, std::memory_order_relaxed);
            liveRaw_[l].store(lfo_[k][l].out, std::memory_order_relaxed);
            liveVal_[l].store(lfoVal_[k][l], std::memory_order_relaxed);
        }
        for (int d = 0; d < kNumLfoDests; ++d) liveMod_[d].store(mods[d], std::memory_order_relaxed);
        liveCut_.store(std::exp2(std::log2(std::max(cut, 20.0f)) + 5.0f * mods[ldCut]), std::memory_order_relaxed);
        liveRes_.store(get(fxIdx(fsRes, k)) * 0.01f + mods[ldRes], std::memory_order_relaxed);
        liveInst_.store(k, std::memory_order_release);
    }

    void render(float* outL, float* outR, int from, int to)
    {
        (void)outL; (void)outR;
        for (int k = 0; k < kInst; ++k)
            for (int v = 0; v < kVoicesPerInst; ++v)
            {
                Voice& vo = voices_[k][v];
                if (!vo.active) continue;
                const Sample* s = vo.smp;
                const float* L = s->l.data();
                const float* R = s->r.empty() ? L : s->r.data();
                const int last = s->frames - 1;
                float* tl = scrL_[k];
                float* tr = scrR_[k];
                const double inc = vo.inc * (double)pitchMod_[k];   // 0.30: LFO -> Pitch (updated once per block)
                voiced_[k] = true;
                if (vo.ts)
                {   // 0.40: Stretch or TS Loop turned off while the loop plays: the loop ends (fade / runs to the region's end)
                    if (vo.tsLoop && get(fxIdx(fsTsLoop, k)) < 0.5f) vo.tsLoop = false;
                    if (get(fxIdx(fsTsMode, k)) < 0.5f && vo.stealLeft == 0) vo.stealLeft = kStealFrames;
                }
                if (vo.ts)
                {   // 0.33: time-stretch: the content follows the host tempo, the grains the pitch
                    const double rate = blockTempo_ / std::max(20.0, (double)get(fxIdx(fsTsBpm, k)));
                    const int dir = vo.reverse ? -1 : 1;
                    for (int i = from; i < to; ++i)
                    {
                        const float env = vo.env.process();
                        if (!vo.env.isActive()) { killVoice(vo); break; }
                        float sl, sr;
                        if (!vo.st.tick(L, R, s->frames, vo.regStart, vo.regEnd, vo.tsLoop, rate, inc, dir, sl, sr)) { killVoice(vo); break; }
                        float steal = 1.0f;
                        if (vo.stealLeft > 0) { steal = (float)vo.stealLeft / (float)kStealFrames; if (--vo.stealLeft == 0) { killVoice(vo); break; } }
                        const float g = env * vo.gain * steal;
                        const int ri = i < kMaxBlock ? i : kMaxBlock - 1;
                        float xl = sl, xr = sr;
                        if (mono_[k]) xl = xr = 0.5f * (sl + sr);
                        tl[ri] += xl * g; tr[ri] += xr * g;
                    }
                    if (vo.active) vo.pos = vo.st.content;   // the playhead of WAVE / VOL ENV
                    continue;
                }
                for (int i = from; i < to; ++i)
                {
                    const double remaining = vo.reverse ? (vo.pos - vo.regStart) : (vo.regEnd - vo.pos);
                    if (remaining <= 0.0) { killVoice(vo); break; }
                    const float env = vo.env.process();
                    if (!vo.env.isActive()) { killVoice(vo); break; }
                    int i0 = (int)vo.pos; if (i0 < 0) i0 = 0; if (i0 > last) i0 = last;
                    const int i1 = i0 < last ? i0 + 1 : last;
                    const float f = (float)(vo.pos - (double)i0);
                    const float sl = L[i0] + (L[i1] - L[i0]) * f;
                    const float sr = R[i0] + (R[i1] - R[i0]) * f;
                    const float fade = remaining < (double)kFadeFrames ? (float)(remaining / kFadeFrames) : 1.0f;
                    float steal = 1.0f;
                    if (vo.stealLeft > 0) { steal = (float)vo.stealLeft / (float)kStealFrames; if (--vo.stealLeft == 0) { killVoice(vo); break; } }
                    const float g = env * fade * vo.gain * steal;
                    const int ri = i < kMaxBlock ? i : kMaxBlock - 1;
                    float xl = sl, xr = sr;
                    if (mono_[k]) xl = xr = 0.5f * (sl + sr);
                    tl[ri] += xl * g; tr[ri] += xr * g;
                    vo.pos += vo.reverse ? -inc : inc;
                }
            }
    }

    // ---- state ---------------------------------------------------------------------------------
    Voice voices_[kInst][kVoicesPerInst];
    // 0.30: effects (audio thread)
    float scrL_[kInst][kMaxBlock] = {}, scrR_[kInst][kMaxBlock] = {};
    tk::Filter filt_[kInst];
    tk::Eq     eq_[kInst];
    tk::Crush  crush_[kInst];
    tk::StereoDelay dly_; tk::FdnReverb rev_; tk::StereoChorus cho_;
    double fxRate_ = 0.0; int fxTail_[3] = {};
    bool  wasPlaying_ = false;
    float sendL_[3][kMaxBlock] = {}, sendR_[3][kMaxBlock] = {}, fxTmpL_[kMaxBlock] = {}, fxTmpR_[kMaxBlock] = {};
    bool  sendFed_ = false;
    tk::Lfo    lfo_[kInst][kNumLfo];
    bool  lfoTrig_[kInst][kNumLfo] = {}, lfoEver_[kInst][kNumLfo] = {}, voiced_[kInst] = {}, tailWas_[kInst] = {}, filtOn_[kInst] = {};
    float lfoVal_[kInst][kNumLfo] = {}, othSpeed_[kInst][kNumLfo] = {}, othDepth_[kInst][kNumLfo] = {}, logCut_[kInst] = {};
    std::atomic<float> livePhase_[kNumLfo], liveRaw_[kNumLfo], liveVal_[kNumLfo], liveMod_[kNumLfoDests], liveCut_{20000.0f}, liveRes_{0.0f};
    std::atomic<int>   liveInst_{-1};
    float pitchMod_[kInst] = {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1};
    int   tail_[kInst] = {};
    double blockTempo_ = 120.0;
    uint32_t ageCounter_ = 0;
    uint32_t playAge_ = 0, playFrames_ = 0;              // audio thread
    std::atomic<float> playPos_{0.0f}, playMs_{0.0f};
    std::atomic<bool>  playOn_{false};
    int   base_ = 0;
    float master_ = 0.8f;
    std::atomic<int> curInst_{0}, pendingPad_{-1};
    // page WAVE (worker thread only)
    int   diagLast_[9] = {0, 0, 0, 0, 0, 0, 9999, 0, 0};
    std::atomic<bool> stateLoaded_{false};
    std::atomic<long long> quietUntil_{0};
    int instNameKey_ = -1, instNameSeq_ = 0;
    std::chrono::steady_clock::time_point lastPlayDraw_{};
    std::mutex stateMutex_;
    const Sample* waveSample_ = reinterpret_cast<const Sample*>(1);   // forces a first computation
    const Sample* peakSample_ = nullptr;
    bool  lastRev_[kInst] = {};
    float  filePeak_ = 1.0f;
    bool   waveFromLoad_ = false, loadKeyPending_ = false;
    Touch  touch_[kTouchPads];
    bool   touchArmed_[kTouchPads] = {};
    std::atomic<bool> pageOpened_{false};
    std::atomic<bool> fxPageOpened_{false};
    std::vector<std::string> kitPrev_; size_t kitPrevStep_ = 0; std::chrono::steady_clock::time_point kitPrevAt_{};
    std::string editName_, editNameText_; int renSel_ = -1, lastNamePos_ = -1, lastNameChr_ = -1, editSeq_ = 0;
    Touch kbTouch_; bool kbWasDown_ = false, kbLower_ = false;   // 0.49: the KITS keyboard
    bool renBaseline_ = false; std::chrono::steady_clock::time_point renInfoUntil_{};
    bool tsBaseline_ = false; std::chrono::steady_clock::time_point tsGuessUntil_{}, tsTextAt_{};
    std::string tsGuessText_, tsLastText_, tsLastRegion_, xInfo_; int tsSeq_ = 0, xSeq_ = 0;
    enum PageId { pgUnknown = 0, pgOther, pgWave, pgEnv, pgFilter, pgEq, pgLfo1, pgLfo2, pgLfo3, pgMixer, pgDelay, pgReverb, pgChorus,
                  pgScA, pgScB, pgStretch, pgGen, pgMute, pgKits, pgSim };
    std::atomic<int> page_{pgUnknown};
    std::vector<int> notifyQ_; size_t notifyHead_ = 0; std::vector<char> notifyQueued_;
    std::chrono::steady_clock::time_point fxFlipAt_[2]{}, fxResend_{}, fxLiveAt_{}, fxTextAt_{}, fxCurveAt_{};
    tk::Eq eqView_;                                       // worker: the EQ of Cur Pad, for the EQ page's curve
    std::atomic<float> meterVal_[kInst] = {};             // audio thread: peak of each pad after its effects, falling
    std::string liveText_[1 + kNumLfo];
    int liveSeq_ = 0;
    bool   forceFlip_ = false;
    float  lastFine_[2] = {-1.0f, -1.0f};   // Start Pos / End Pos as the worker last wrote them (normalised)
    bool   pwRev_ = false;
    std::chrono::steady_clock::time_point nextResend_{};
    double envSpan_ = 0.0;
    std::vector<double> graphKey_[2], dispKey_;
    const Sample* graphSample_ = reinterpret_cast<const Sample*>(1);
    const Sample* pwSample_ = nullptr;
    const Sample* peSample_ = nullptr;
    double pwV0_ = -1.0, pwW_ = -1.0, pwInc_ = -1.0, peKey_[8] = {};
    float  peaksW_[kWCols] = {}, peaksE_[kWCols] = {};
    int    wantEGWave_[kWCols] = {}, wantEGEnv_[kWCols] = {}, shownEnvG_[2 * kWCols] = {};
    std::chrono::steady_clock::time_point lastEnvCalc_{};
    int   wantWave_[kWCols] = {}, wantEnv_[kWCols] = {}, shownCol_[2 * kWCols] = {};
    std::chrono::steady_clock::time_point lastWaveCalc_{};
    static constexpr int kLiveBit = 0x100, kSelBit = 0x200, kMaxLive = 64;
    enum { kWhyStopped = 1, kWhyOfs0 = 2, kWhyPress = 3, kWhySel = 4, kWhyFlag = 5, kWhyAlways = 6, kWhyCur = 7, kWhyRelease = 8 };
    static constexpr int kCandidateFrames = 4 * 44100;
    int  candidateFrames_[kInst] = {};
    uint32_t offZero_ = 0, offOther_ = 0;
    int  tickDist_ = 9999;
    uint32_t onTickCnt_ = 0, pressStopped_ = 0, diagSig_ = 0;
    std::chrono::steady_clock::time_point lastDiag_{};
    bool   blockPpqValid_ = false;
    double blockPpq_ = 0.0, blockBpm_ = 120.0, blockSr_ = 44100.0;
    uint32_t stopTotal_ = 0, stopZero_ = 0, playZero_ = 0, playOther_ = 0, pressCnt_ = 0;   // written by the audio thread, read for display
    struct LiveNote { uint8_t note; int offset; bool used; };
    LiveNote live_[kMaxLive] = {};
    std::atomic<int> liveCount_{0};
    std::atomic<uint32_t> liveSeen_{0}, seqSeen_{0};
    std::atomic<bool> playing_{false}, initialLoadDone_{false};
    tktbus::Segment* bus_ = nullptr;
    bool  busOk_ = false;
    float busL_[tktbus::kBuses][kMaxBlock] = {}, busR_[tktbus::kBuses][kMaxBlock] = {};
    tk::AlsaMidiOut midiOut_;                                  // 0.36 (worker thread)
    std::atomic<int16_t> ccOutLast_[kInst][128];               // last value sent / received per pad and CC
    bool midiOutPrimed_ = false;
    std::chrono::steady_clock::time_point midiOutRetry_{}, midiOutTextAt_{};
    std::string midiOutShown_;
    int midiOutSeq_ = 0;
    float fxMods_[4] = {};
    // 0.38
    std::chrono::steady_clock::time_point liveAt_{};
    float speedKey_[kNumLfo] = {-1.0f, -1.0f, -1.0f};
    int ringParam_[kNumRings]; bool ringInit_ = false;
    std::string rulerText_[kNumRulerT];
    int rulerSeq_ = 0;
    tk::Sidechain sc_[2];
    float scAmt_[2][kMaxBlock / 16 + 1] = {};     // per 16-frame chunk of the block
    int scLastCc_[2] = {-1, -1};
    long scElapsed_[2] = {-1, -1};                       // audio: frames since the last trigger (-1 never)
    std::atomic<float> scPosSec_[2] = {{-1.0f}, {-1.0f}};
    std::atomic<uint32_t> scTrigN_[2] = {{0}, {0}};
    uint32_t scTrigSeen_[2] = {0, 0};
    std::chrono::steady_clock::time_point scLampOff_[2]{};
    double scSpanSec_[2] = {2.0, 2.0};
    std::string genInfo_;
    float dlyKey_ = -1.0f;
    float lfoSnap_[kNumLfo] = {NAN, NAN, NAN}, lfoSnapKey_[kNumLfo] = {-1.0f, -1.0f, -1.0f}, dlySnap_ = NAN;   // 0.44.1: Sync steps
    bool dlySnapOn_ = false;
    // 0.41: pages GEN and MUTE take the pads (audio thread reads padMode_: 0 play, 1 GEN, 2 MUTE; the worker sets it)
    std::atomic<int> padMode_{0};
    std::atomic<int64_t> probeFetchMs_{0};
    std::atomic<uint32_t> genToggle_{0}, muteToggle_{0}, soloToggle_{0};
    // 0.47: pad banks C, E, G
    std::atomic<uint32_t> bankRegen_{0}, bankSimilar_{0}, bankSimNext_{0}, bankSimPrev_{0}, bankPaste_{0};
    std::atomic<int> bankCopy_{-1};
    uint32_t momMute_ = 0;
    int hue_[kInst] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1}, curHue_ = -1;   // 0.50
    int hueKey_[kInst] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1}; bool hueRetry_[kInst] = {};   // 0.50.2
    tk::AlsaMidiOut oxiOut_;                                   // 0.51 (worker thread)
    std::string oxiShown_, oxiAddr_;
    std::array<uint8_t, kOxiPacket> oxiLast_{};
    std::chrono::steady_clock::time_point oxiRetry_{}, oxiLinkAt_{}, oxiSendAt_{};
    std::thread surveyThread_;   // 0.50.2: the MIDI port survey runs apart (no lock held)
    std::chrono::steady_clock::time_point huesAt_{};
    bool surveyDone_ = false; std::chrono::steady_clock::time_point startedAt_ = std::chrono::steady_clock::now();   // 0.50.1                 // audio thread: pads muted while their bank G key is held
    std::vector<float> padClip_; int padClipFrom_ = 0;
    uint64_t mutePressAt_[16] = {};
    uint32_t mutePressed_ = 0;
    uint64_t samplesDone_ = 0;
    int64_t padProbeAskMs_ = 0;
    int genSeq_ = 0;
    uint32_t genRun_ = 0;
    struct ScEv { int at, pad, vel; bool on; };
    ScEv scEv_[64]; int scEvN_ = 0; int evAt_ = 0;
    static constexpr unsigned kScQ = 256;
    uint32_t scQ_[kScQ] = {};
    std::atomic<unsigned> scQWrite_{0}, scQRead_{0};   // 0.36: LFO values of the FX LFO Pad for Dly Time, Dly Fdbk, Rev Size, Cho Depth (audio thread)
    float rampL_[kInst][kMaxBlock] = {}, rampR_[kInst][kMaxBlock] = {};
    float instL_[kInst] = {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1}, instR_[kInst] = {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1};
    bool  mono_[kInst] = {};
    bool  snapRamps_ = true;
    float delayL_[kMaxBlock] = {}, delayR_[kMaxBlock] = {};
    int   delayN_ = 0;
    std::chrono::steady_clock::time_point holdUntil_{};   // worker thread only
    std::atomic<Sample*> published_[kInst] = {};
    std::atomic<int>     lenFrames_[kInst] = {};
    std::atomic<float>   sampleRate_{44100.0f};
    std::atomic<bool>    running_{false};
    std::thread          worker_;
    std::vector<std::pair<Sample*, std::chrono::steady_clock::time_point>> retired_;  // worker thread only
    std::string samplesDir_;
    std::vector<std::string> files_, names_;
    std::mutex filesMx_;                                // appends to files_ / names_ (browser, state, kits)
    // browser (0.20)
    std::mutex brwMx_;                                  // brwList_, brwDir_, brwInfo_, brwTop_ (formatValue reads them)
    // 0.44: SIMILAR (worker thread; the texts under simMx_ for formatValue)
    std::mutex simMx_;
    std::string simRowText_[kSimRows], simQueryText_, simInfoText_, srcRowText_[kSrcRows], srcInfoText_;
    uint32_t simSeq_ = 0;
    SimPad simPad_[kInst];
    std::vector<SimUndo> simUndo_;
    std::vector<tk::sim::Source> simSrc_;
    int simSel_ = 0, simTop_ = 0, simTop0_ = 0, simPressRow_ = 0, simCur_ = -1, simKnobLast_ = 64, srcSel_ = 0, srcTop_ = 0;
    int simSources_ = 0, simSounds_ = 0;
    uint64_t simGen_ = 0, simLibGen_ = 0;
    uint32_t simRng_ = 12345u;
    bool simStarted_ = false, simBaseline_ = false, simDirty_ = true, simDrag_ = false, simWasDown_ = false, srcWasDown_ = false, simPrevPending_ = false;
    float simEnter_ = 0.0f;
    std::string simMsg_, srcMsg_, srcRemoveArm_, sameInfo_;
    std::chrono::steady_clock::time_point simMsgUntil_{}, srcMsgUntil_{}, simPollAt_{}, simKnobAt_{}, simTapAt_{}, simTextAt_{}, srcRemoveAt_{}, srcScanAt_{};
    Touch simTouch_, srcTouch_;
    std::atomic<bool> simBusy_{false};
    std::vector<BrwEntry> brwList_;
    std::string brwDir_, brwInfo_;                      // brwDir_ "" = places
    int   brwSelIdx_ = 0, brwTop_ = 0, brwKnobLast_ = 64, brwSeq_ = 0;
    float brwBtn_[6] = {0, 0, 0, 0, 0, 0};
    bool  brwDragging_ = false, brwWasDown_ = false;
    int   brwTop0_ = 0, brwPressRow_ = 0;
    Touch upTouch_, gridTouch_;
    bool  gridWasDown_ = false, gridMoved_ = false, force_grid_ = true;
    int   gridKey_ = -1, gridSeq_ = 0;
    std::vector<BrwEntry> brwPlaces_;                   // under brwMx_
    std::vector<std::string> brwFavs_, brwRecent_;      // worker thread
    std::string brwLast_;
    int   brwSeqP_ = 0;
    Touch plcTouch_;
    std::atomic<bool> padLoadArmed_{false};             // a file was previewed: the next pad hit may take it (Pad Load)
    std::atomic<int>  padLoadHit_{-1};
    bool  brwBaseline_ = false, brwPrevPending_ = false, brwInited_ = false;
    std::chrono::steady_clock::time_point brwKnobAt_{}, brwSelAt_{};
    Touch brwTouch_;
    // preview voice: the worker posts a sample, the audio thread plays it once
    std::atomic<Sample*> prevNew_{nullptr};
    std::atomic<bool>    prevStop_{false};
    Sample* prevSmp_ = nullptr;                          // audio thread
    double  prevPos_ = 0.0; float prevFade_ = 0.0f; int prevFadeDir_ = 0;
    // kits (0.18)
    int   loadedIdx_[kInst] = {};                       // worker thread: sample index published for each instrument
    std::string kitsDir_;
    mutable std::mutex kitMx_;                                 // kitNames_ (read by formatValue on the UI thread)
    std::string kitNames_[128], kitBankName_;
    int   kitNamesBank_ = -1;
    bool  kitNamesDirty_ = false;
    int   kitNameSel_ = -1;
    // MIDI CC / Learn (0.19)
    std::atomic<int> ccMap_[128];                       // learnt: CC -> parameter index (kNoParam = none)
    std::atomic<int> ccEvent_{0}, lastTouched_{kNoParam};
    std::atomic<uint32_t> ccEventCount_{0};
    std::atomic<bool> learnArmed_{false};
    bool  learnBaseline_ = false;
    float lastLearnBtn_[2] = {0.0f, 0.0f};
    uint32_t learnCcCount_ = 0;
    int   pendingCc_ = -1, learnSeq_ = 0;
    std::string learnText_;
    std::atomic<int> pendingKit_{-1};                   // bank << 8 | prog, posted by a Program Change
    int   bankMsb_ = 0, bankLsb_ = 0;                   // audio thread
    std::atomic<uint32_t> pcIn_{0}, ccIn_{0}, probeAsks_{0};
    std::atomic<int> lastCc_{0}, lastNote_{0};
    int lastNoteShown_ = 0; std::chrono::steady_clock::time_point lastNoteAt_{};
    bool  kitBaseline_ = false, selPending_ = false;
    float lastBtn_[2] = {0.0f, 0.0f};
    // 0.28: push buttons. The skin draws them as keys whose handle is wrapped in ResetOnGestureEnd, so a tap is
    // 0 -> 1 -> 0 within a few milliseconds: too fast for the worker to see by reading the value. Every change is
    // therefore counted as it arrives (parameterChanged, any thread): a press is 0 -> 1; a release does nothing, unless
    // the button stayed on for more than 1.5 s (it is latching: an old skin, a Q-Link, automation), then it counts too.
    // The worker takes the presses with took(); a state load or the first pass only records the count.
    enum PushSlot { psKitLoad = 0, psKitSave, psLearn, psLearnClr, psUp, psOpen, psLoad, psFav, psClear, psRenKit, psRenBank, psTsGuess, psGenNew, psGenGo,
                    psSimPrev, psSimNext, psSimLoad, psSimVary, psSimUndo, psSimRef, psSrcAdd, psSrcRemove, psSrcOn, psSrcScan, psSameKit, psKitSaveAs, psBpmHalf, psBpmDouble, psGenRandom, psZoomOff, kNumPush };
    static int pushSlot(int index)
    {
        switch (index)
        {
            case kKitLoad: return psKitLoad; case kKitSave: return psKitSave; case kLearn: return psLearn;
            case kLearnClr: return psLearnClr; case kBrwUp: return psUp; case kBrwOpen: return psOpen;
            case kBrwLoad: return psLoad; case kBrwFav: return psFav; case kBrwClear: return psClear;
            case kRenKit: return psRenKit; case kRenBank: return psRenBank; case kTsGuess: return psTsGuess;
            case kGenNew: return psGenNew; case kGenGo: return psGenGo;
            case kSimPrev: return psSimPrev; case kSimNext: return psSimNext; case kSimLoad: return psSimLoad; case kSimVary: return psSimVary;
            case kSimUndo: return psSimUndo; case kSimRef: return psSimRef; case kSrcAdd: return psSrcAdd; case kSrcRemove: return psSrcRemove;
            case kSrcOn: return psSrcOn; case kSrcScan: return psSrcScan; case kKitSame: return psSameKit; case kKitSaveAs: return psKitSaveAs;
            case kBpmHalf: return psBpmHalf; case kBpmDouble: return psBpmDouble; case kGenRandom: return psGenRandom; case kZoomOff: return psZoomOff;
            default: return -1;
        }
    }
    struct PushState { std::atomic<int> on{0}; std::atomic<int64_t> riseMs{0}; std::atomic<uint32_t> count{0}; uint32_t seen = 0; };
    PushState push_[kNumPush];
    static int64_t nowMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
    void pushChanged(int slot, float plain)
    {
        PushState& b = push_[slot];
        const int v = plain >= 0.5f ? 1 : 0, prev = b.on.exchange(v);
        if (v == prev) return;
        const int64_t t = nowMs();
        if (v) { b.riseMs.store(t); b.count.fetch_add(1); }
        else if (t - b.riseMs.load() > 1500) b.count.fetch_add(1);
    }
    bool took(int slot) { const uint32_t c = push_[slot].count.load(); if (c == push_[slot].seen) return false; push_[slot].seen = c; return true; }
    void pushSync(int first, int last) { for (int k = first; k <= last; ++k) push_[k].seen = push_[k].count.load(); }
    int   lastSel_ = 0;
    std::chrono::steady_clock::time_point selAt_{};
    std::atomic<int> kitStateProg_{0};
    // redraw (0.18): columns flipped to another frame, then restored
    std::chrono::steady_clock::time_point flipUntil_{}, rebuildQuiet_{};
    bool  flipping_ = false;
    std::chrono::steady_clock::time_point flipAt_[2]{}, recheckAt_{};
    tk::sim::Library lib_;   // 0.44: last, so it is destroyed (its thread stopped) before what its callbacks use
};

#ifndef MPCTAKT_NO_ENTRY
// Entry point: the framework's own one, plus a thin wrapper around its dispatcher that shows MPCtakt the raw MIDI
// events (the framework keeps only the 3 MIDI bytes and drops the VST "realtime" flag). Everything else is forwarded.
static VstIntPtr mpctaktDispatcher(AEffect* e, VstInt32 op, VstInt32 idx, VstIntPtr val, void* ptr, float opt)
{
    if (op == effProcessEvents && e && e->object)
        static_cast<MPCtakt*>(static_cast<mpc::Plugin*>(e->object))->noteRawEvents(static_cast<const VstEvents*>(ptr));
    if (op == effGetChunk && e && e->object)   // 0.20: the worker does not write while the state is being saved,
    {                                          // 0.21: nor for 0.3 s after (the host may read the values around it)
        MPCtakt* pl = static_cast<MPCtakt*>(static_cast<mpc::Plugin*>(e->object));
        std::lock_guard<std::mutex> lock(pl->stateMutex());
        pl->quietFor(std::chrono::milliseconds(300));
        return mpc::detail::dispatcher(e, op, idx, val, ptr, opt);
    }
    if ((op == effSetChunk || op == effSetProgram) && e && e->object)
    {
        MPCtakt* pl = static_cast<MPCtakt*>(static_cast<mpc::Plugin*>(e->object));
        std::lock_guard<std::mutex> lock(pl->stateMutex());
        const VstIntPtr r = mpc::detail::dispatcher(e, op, idx, val, ptr, opt);
        pl->loadExtraState(nullptr, 0);   // a program change loads values too: take them as they are
        return r;
    }
    return mpc::detail::dispatcher(e, op, idx, val, ptr, opt);
}
extern "C" MPC_EXPORT AEffect* VSTPluginMain(audioMasterCallback host)
{
    if (host != nullptr && host(nullptr, audioMasterVersion, 0, 0, nullptr, 0.0f) == 0) return nullptr;
    AEffect* e = mpc::detail::createEffect(new MPCtakt(), host);
    if (e) e->dispatcher = &mpctaktDispatcher;
    return e;
}
#if defined(__APPLE__)
extern "C" MPC_EXPORT AEffect* main_macho(audioMasterCallback host) { return VSTPluginMain(host); }
#endif
#endif
