#pragma once

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <atomic>
#include <string>
#include "vst/VstDefs.h"
#include "processing/UpmixEngine.h"
#include "processing/ChannelLayout.h"
#include "processing/MultibandSplitter.h"
#include "processing/SpectralSeparator.h"
#include "processing/TransientDetector.h"
#include "processing/StereoCorrelationAnalyzer.h"
#include "processing/Decorrelator.h"
#include "processing/FeedbackDiffuser.h"
#include "processing/Biquad.h"
#include "audio/SpatialObjectWriter.h"
#include "core/Types.h"

namespace MagicSpatial {

// Physical speaker layouts supported by the plugin.
// Determines which output channels are active (rest are zeroed).
enum class SpeakerLayout {
    Layout_20,   // 2.0: Headphones — FL,FR only (all others folded down)
    Layout_51,   // 5.1: FL,FR,C,LFE,SL,SR (no heights)
    Layout_512,  // 5.1.2: FL,FR,C,LFE,SL,SR + TFL,TFR
    Layout_514,  // 5.1.4: FL,FR,C,LFE,SL,SR + TFL,TFR,TBL,TBR
    Layout_71,   // 7.1: FL,FR,C,LFE,SL,SR,BL,BR (no heights)
    Layout_712,  // 7.1.2: FL,FR,C,LFE,SL,SR,BL,BR + TFL,TFR
    Layout_714,  // 7.1.4: all 12 channels
};

// VST2 plugin: upmixes stereo/5.1/7.1 to Atmos bed for a given speaker layout.
// 12 inputs, 12 outputs. Unused input channels should be silent.
//
// Parameters:
//   0 - Mode:     Auto / Stereo / 5.1 / 7.1 / Passthrough
//   1 - Speakers:  2.0 / 5.1.2 / 5.1.4 / 7.1.2 / 7.1.4
//   2 - SurroundPos: Side / Rear
//   3 - Volume:   -12..+12 dB
//   4 - LfeCut:   40 / 65 / 80 / 100 / 120 Hz sub-bass crossover
//   5 - SubLevel: -12..+6 dB of sub weight around a level match with bypass
//   6 - BassMgmt: Plugin / Receiver - who owns the speaker crossovers
//   7 - Heights:  0..+12 dB on the height speakers of the stereo upmix
//   8 - Rears:    0..+6 dB on the surround speakers of the stereo upmix
//   9 - Monitor:  All, or one speaker group of the stereo upmix muted or alone
//  10 - Clarity:  Off / Low / Medium / High presence lift on the attacks of the fronts and centre
//  11 - FrontEQ:  Off / Low / Medium / High fixed lift for front speakers that stand behind monitors
//  12 - CentreEQ: Off / Low / Medium / High fixed lift for a centre speaker that stands behind a monitor
//                 (both lifts apply to the stereo upmix and to a multichannel source's own channels)
//  13 - RearLead: Off / 1 / 2 / 3 ms by which the surrounds' ambience sounds ahead of everything else
class MagicSpatialVst {
public:
    static constexpr int kNumInputs  = 12;
    static constexpr int kNumOutputs = 12;
    static constexpr int kNumParams  = 14;

    static constexpr VstInt32 kUniqueID = 'MgSp';

    // EditorWndProc needs direct member access to avoid SetParameter
    // (which causes E-APO to reload the plugin)
    friend LRESULT CALLBACK EditorWndProc(HWND, UINT, WPARAM, LPARAM);

    MagicSpatialVst(audioMasterCallback hostCallback);

    VstIntPtr Dispatcher(VstInt32 opcode, VstInt32 index, VstIntPtr value, void* ptr, float opt);
    void ProcessReplacing(float** inputs, float** outputs, VstInt32 sampleFrames);
    void SetParameter(VstInt32 index, float value);
    float GetParameter(VstInt32 index);

    AEffect* GetAEffect() { return &m_effect; }

private:
    void UpdateEngine();
    // Spawns the spatial writer on first audio processing. Deferred out of
    // effOpen so that ONLY the audio-engine instance activates spatial audio —
    // E-APO also loads the plugin in its editor GUI process, and a second
    // writer there would contend for the single per-endpoint spatial stream.
    void EnsureSpatialWriterStarted();
    InputLayout DetectLayoutFromInputs(float** inputs, VstInt32 sampleFrames);
    SpeakerLayout SpeakerLayoutFromParam() const;
    void ZeroUnusedChannels(float** outputs, VstInt32 sampleFrames, SpeakerLayout layout);
    // Linear multiplier derived from m_paramMasterGain (1.0 at the 0.5 centre).
    float MasterGainLinear() const;
    // Scale every output channel by the master gain (unity = cheap no-op).
    void ApplyMasterGainToOutputs(float** outputs, VstInt32 sampleFrames);
    void EditorRedraw();

    AEffect m_effect{};
    audioMasterCallback m_hostCallback;

    // Editor
    // top, left, bottom, right: 370 wide, and tall enough for every row down
    // to the volume slider (eleven 30-pixel rows from y = 10, then label and slider).
    ERect m_editorRect{0, 0, 490, 370};
    void* m_editorHwnd = nullptr;  // HWND of our child window

    // Parameters
    float m_paramMode        = 0.0f;  // Auto
    float m_paramSpeakers    = 0.30f; // 5.1.2 (default)
    // Surround speaker physical position. 0.0 = Side (±90°, ITU reference),
    // 1.0 = Rear (±135°, useful when the user has placed their 5.1 surrounds
    // behind the listener position rather than to the sides). Only takes effect
    // when m_paramSpeakers selects 5.1, 5.1.2, or 5.1.4. Default is Rear since
    // that's the most common atypical setup we want to fix; users with true
    // side surrounds can switch back to Side.
    float m_paramSurroundPos = 1.0f;  // Rear (default)

    // Master output gain (shared-mode only). Normalized 0..1 maps linearly to
    // -12..+12 dB with 0.5 = unity (0 dB), so the default is a true no-op that
    // preserves the existing sound. Applied to every path we emit: spatial
    // objects (via SpatialObjectWriter::SetMasterGain, soft-clipped) and the
    // channel-based fallback outputs. Has NO effect on exclusive-mode or
    // bitstream-passthrough audio, which bypasses the Windows mixer entirely.
    float m_paramMasterGain = 0.5f;

    // Sub-bass crossover: the frequency below which the mid signal is handed
    // to the LFE bed. Set it to the front pair's own low-frequency limit so
    // the sub takes over exactly where the fronts stop. Combo encoding is
    // sel * 0.2 over kLfeCutChoices; decoded at the midpoints.
    static constexpr int   kLfeCutCount = 5;
    static constexpr float kLfeCutChoices[kLfeCutCount] = {40.0f, 65.0f, 80.0f, 100.0f, 120.0f};
    float m_paramLfeCut = 0.2f;  // 65 Hz
    int   LfeCutIndex() const;
    float LfeCutoffHz() const { return kLfeCutChoices[LfeCutIndex()]; }

    // Who owns the crossovers. An AV receiver rendering the Atmos stream
    // applies its own speaker-size bass management to the speaker feeds it
    // renders, after the plugin has already done the same to the objects. Two
    // LR4 highpasses at one corner leave the speaker 12 dB down there instead
    // of 6, and the receiver's redirect then finds nothing left to hand the
    // sub, so the acoustic sum has a hole of about 4 dB around every corner.
    // It has to be done on one side only, and it cannot be split: if the
    // plugin kept its redirect while dropping its highpass, the receiver would
    // redirect the same bass again and the sub would carry it twice.
    //
    // Receiver: every object leaves full range, nothing is redirected and the
    // LFE bed carries only what a multichannel source put there. The one
    // exception is the low-mid body feed, which is a copy of the mid on six
    // speakers; the receiver would redirect all six copies' bass to the sub
    // on top of the fronts' own, so that feed alone still takes its object's
    // corner inside the plugin. LfeCut and SubLevel are inert in this mode;
    // the receiver's crossover and level settings take their place.
    float m_paramBassMgmt = 1.0f;  // Receiver
    bool  ReceiverBassMgmt() const { return m_paramBassMgmt >= 0.5f; }

    // Level of the height objects in the stereo upmix, applied after the
    // energy budget and outside it, as SubLevel is for the sub. The budget
    // shares power out as if every speaker delivered it to the seat equally,
    // and a pair that reaches the seat by way of the ceiling does not: the
    // bounce costs level that only the listener can judge. A source's own
    // height channels (5.1.2 and up) are never touched. The low-mid body feed
    // is exempt and stays at its own level: see submitWash. Combo encoding is
    // sel / 4 over kHeightLevelChoicesDb; decoded at the midpoints.
    static constexpr int   kHeightLevelCount = 5;
    static constexpr float kHeightLevelChoicesDb[kHeightLevelCount] =
        {0.0f, 3.0f, 6.0f, 9.0f, 12.0f};
    float m_paramHeights = 0.5f;  // +6 dB
    int   HeightLevelIndex() const;
    float HeightLevelDb() const { return kHeightLevelChoicesDb[HeightLevelIndex()]; }
    float HeightLevelLinear() const { return std::pow(10.0f, HeightLevelDb() / 20.0f); }

    // The same for the side and back objects of the stereo upmix. It starts
    // at 0 dB: a louder rear wash has been heard as an echo of the fronts
    // before, so this is for the listener to raise, not a new voicing.
    // Combo encoding is sel / 4 over kRearLevelChoicesDb.
    static constexpr int   kRearLevelCount = 5;
    static constexpr float kRearLevelChoicesDb[kRearLevelCount] =
        {0.0f, 1.5f, 3.0f, 4.5f, 6.0f};
    float m_paramRears = 0.0f;  // 0 dB
    int   RearLevelIndex() const;
    float RearLevelDb() const { return kRearLevelChoicesDb[RearLevelIndex()]; }
    float RearLevelLinear() const { return std::pow(10.0f, RearLevelDb() / 20.0f); }

    // Clarity: definition for the fronts and centre of the stereo upmix. A
    // broad band around kClarityHz, where the edge of a note and the
    // consonants of a voice sit, is lifted on each attack and let go
    // kClarityReleaseMs after it, so attacks stand out of a dense mix while
    // sustained tone is left as it was recorded. The choice is the lift at the
    // peak of a full transient; the lift goes as the square of the transient
    // reading, so the small readings a dense mix gives all the time lift
    // next to nothing.
    //
    // The lift lands on the very samples that are already the loudest. On a
    // loudly mastered track, whose peaks sit at full scale, the 4 dB choice
    // took the fronts to 1.5 and the output stage's soft knee was rounding
    // them off for half a second in every two and a half minutes. So the
    // added band is held back, sample by sample, by whatever it takes to keep
    // the sum under kClarityCeiling, and let back in over
    // kClarityGuardMs. Only the added part is ever turned down: what the
    // fronts would have played without Clarity passes untouched. The surrounds and heights are not touched:
    // an attack made brighter there is an attack made easier to hear as an
    // echo. Combo encoding is sel / 3 over kClarityChoicesDb.
    static constexpr int   kClarityCount = 4;
    static constexpr float kClarityChoicesDb[kClarityCount] = {0.0f, 2.0f, 4.0f, 6.0f};
    static constexpr float kClarityHz        = 2500.0f;
    static constexpr float kClarityQ         = 0.7f;
    static constexpr float kClarityAttackMs  = 1.0f;
    static constexpr float kClarityCeiling   = 0.9f;
    static constexpr float kClarityGuardMs   = 5.0f;
    static constexpr float kClarityReleaseMs = 15.0f;
    float m_paramClarity = 1.0f / 3.0f;  // Low
    int   ClarityIndex() const;
    BiquadFilter m_clarityBand[3];   // left, right, centre
    std::vector<float> m_sClarityGain, m_sClarityBand;
    float m_clarityHold = 0.0f, m_clarityEnv = 0.0f;
    float m_clarityGuard[3] = {1.0f, 1.0f, 1.0f};
    void ApplyClarity(int which, float* buf, uint32_t frames);

    // Front lift: a fixed correction for front speakers that stand behind the
    // listener's monitors. Measured at the seat, one speaker at a time, both
    // fronts read 4 to 7 dB under the surrounds from 1.3 to 2.5 kHz and fell
    // away above 10 kHz, while the surrounds, which have a clear path, did
    // neither; so the wash sounded brighter than the stage it extends. The
    // peak returns most of the presence band and the shelf part of the top
    // octave, each deliberately a little short of the measured gap. The
    // correction belongs to the speakers, not to the upmix, so a multichannel
    // source's own front channels take it as well as the stereo upmix's
    // fronts. The added part is held under kClarityCeiling in the same way as
    // Clarity's, for the same reason.
    //
    // Medium is the measured correction: kFrontLiftPeakDb and
    // kFrontLiftShelfDb as written. The other choices scale both by
    // kFrontLiftScale, so Low is half of it and High half as much again.
    // Combo encoding is sel / 3.
    static constexpr int   kFrontLiftCount = 4;
    static constexpr float kFrontLiftScale[kFrontLiftCount] = {0.0f, 0.5f, 1.0f, 1.5f};
    static constexpr float kFrontLiftPeakHz  = 1750.0f;
    static constexpr float kFrontLiftPeakQ   = 1.4f;
    static constexpr float kFrontLiftPeakDb  = 4.0f;
    static constexpr float kFrontLiftShelfHz = 12000.0f;
    static constexpr float kFrontLiftShelfDb = 3.0f;
    float m_paramFrontLift = 2.0f / 3.0f;  // Medium
    int   FrontLiftIndex() const;
    int   m_frontLiftApplied = -1;    // the choice the filters are designed for
    BiquadFilter m_frontLift[2][2];   // [left/right][peak, shelf]
    std::vector<float> m_sFrontLift;
    float m_frontLiftGuard[2] = {1.0f, 1.0f};
    void ApplyFrontLift(int which, float* buf, uint32_t frames);

    // Centre lift: the same kind of correction for a centre speaker that
    // stands close behind a monitor. Measured against the two surrounds, which
    // are the same model with a clear path: level with them from 3 to 8 kHz,
    // about 4 dB under them at 2 to 2.5 kHz and 5 to 7 dB under above 12 kHz.
    // The hollow is narrower than the fronts' and sits higher, so the peak is
    // narrower too; the band either side of it reads at or above the
    // surrounds and is left alone. Like the front lift it is applied to a
    // multichannel source's own channel as well as to the stereo upmix's
    // centre; that channel is where a film or a game puts its speech, and the
    // upmix's centre is only a small part of what it plays.
    // Choices and encoding as for the front lift.
    static constexpr float kCentreLiftPeakHz  = 2250.0f;
    static constexpr float kCentreLiftPeakQ   = 2.5f;
    static constexpr float kCentreLiftPeakDb  = 4.0f;
    static constexpr float kCentreLiftShelfHz = 12500.0f;
    static constexpr float kCentreLiftShelfDb = 4.5f;
    float m_paramCentreLift = 2.0f / 3.0f;  // Medium
    int   CentreLiftIndex() const;
    int   m_centreLiftApplied = -1;
    BiquadFilter m_centreLift[2];     // [peak, shelf]
    float m_centreLiftGuard = 1.0f;

    // Rear lead: when two speakers play related sound a few milliseconds
    // apart, the ear places the whole of it at the one that sounds first and
    // hears the other only as added level (the precedence effect). The
    // surrounds' ambience is always part of what the fronts play, sits some
    // 5 dB under them, and leaves the plugin after them: its phase chains
    // hold it back about 2.3 ms at 180 Hz, 1.3 ms at 350 Hz, 0.7 ms at 700 Hz
    // and 0.45 ms at 1.4 kHz, on top of a fixed 0.15 to 0.23 ms. Later,
    // quieter and the same sound, it has every reason to be placed at the
    // fronts. Listening has not confirmed that reversing the order moves it:
    // on the reference rig 2 ms was preferred for a slight chorus quality
    // with no echo, and the surrounds were still not heard as behind.
    //
    // This holds everything else back instead, so that the surrounds'
    // ambience is the first to sound: the fronts, centre, sub and heights
    // are delayed by the chosen time, and so are the body and snap feeds
    // inside the surround objects, which are copies of the mid and must stay
    // in step with the fronts or the drums would be drawn backwards with the
    // ambience. The heights move with the fronts so that their own timing
    // against the fronts, which the height attack duck is built around, is
    // unchanged. The plugin's latency grows by the chosen time.
    //
    // Only the ambience above kRearLeadSplitHz runs ahead. Below it the
    // surrounds and the fronts add as waves, in the room and, with the
    // receiver managing the bass, electrically in the sub, and a shift of
    // 2 ms turns that sum around: with the whole band leading, the sum of
    // all feeds lost 2 to 5 dB from 125 to 200 Hz and gained 4 to 6 dB at
    // 250 Hz on two rock mixes. So the surrounds' blend is split there
    // (LR4) and its lower part is held back with everything else. At the
    // 2 ms setting the surrounds were in any case only ahead of the fronts
    // from about 500 Hz up, their chains holding the low mids back by more.
    // Combo encoding is sel / 3.
    static constexpr float kRearLeadSplitHz = 450.0f;
    static constexpr int   kRearLeadCount = 4;
    static constexpr float kRearLeadMs[kRearLeadCount] = {0.0f, 1.0f, 2.0f, 3.0f};
    float m_paramRearLead = 0.0f;  // Off
    int   RearLeadIndex() const;
    struct LeadDelay {
        std::vector<float> ring;
        size_t pos = 0;
        void Resize(size_t n) { ring.assign(n, 0.0f); pos = 0; }
        // out may be the same buffer as in. delay must be under ring.size().
        void Process(const float* in, float* out, uint32_t frames, size_t delay) {
            const size_t n = ring.size();
            for (uint32_t i = 0; i < frames; ++i) {
                ring[pos] = in[i];
                out[i] = ring[(pos + n - delay) % n];
                pos = (pos + 1) % n;
            }
        }
    };
    LeadDelay m_leadObject[SpatialObjectWriter::OBJ_COUNT];  // every object but the surrounds
    LeadDelay m_leadBody[4], m_leadSnap[4];                  // the surrounds' body and snap feeds
    LeadDelay m_leadLow[4];                                  // the surrounds' ambience below the split
    BiquadFilter m_leadLp[4][2], m_leadHp[4][2];             // the split, per surround object
    std::vector<float> m_sLead, m_sLeadLow;
    void ApplyCentreLift(float* buf, uint32_t frames);
    void UpdateSpeakerLifts();
    void ApplyLift(BiquadFilter* pair, float& guard, bool on, float* buf, uint32_t frames);

    // A listening aid, not a voicing: plays the stereo upmix with one group
    // of speakers silenced, or with one group alone, so a fault heard in the
    // room can be traced to the speakers that make it. The four groups are
    // the fronts (with the sub), the centre, the rears (side and back
    // objects) and the heights. Nothing upstream changes, so each group
    // plays exactly what it plays under All. The last choice is a
    // measurement, not a listening aid: see EmitTimingTest. Combo encoding
    // is sel / 8.
    static constexpr int kMonitorCount = 9;
    static constexpr int kMonitorTimingTest = 8;

    // Timing test. The upmix is replaced by a short sweep sent to one speaker
    // at a time: front left, front right, centre, surround left, surround
    // right, top-front left, top-front right, then one slot of silence that
    // marks the start of the round. Slots are kTestSlotMs apart to the
    // sample, so a recording made at the seat gives each speaker's arrival
    // time against the front left, and its level, from the spacing and height
    // of the arrivals. The sweep runs kTestSweepLoHz to kTestSweepHiHz, which
    // every speaker in the set can voice, and compresses to a sharp peak when
    // the recording is matched against it.
    static constexpr float kTestSlotMs    = 400.0f;
    static constexpr float kTestSweepMs   = 20.0f;
    static constexpr float kTestSweepLoHz = 500.0f;
    static constexpr float kTestSweepHiHz = 8000.0f;
    static constexpr float kTestLevel     = 0.25f;
    std::vector<float> m_testSweep;
    uint64_t m_testPos = 0;
    void EmitTimingTest(float** outputs, uint32_t frames);
    float m_paramMonitor = 0.0f;  // All
    int   MonitorIndex() const;


    // Processing state
    UpmixEngine m_engine;
    float m_sampleRate = 48000.0f;
    VstInt32 m_blockSize = 4096;
    bool m_engineInitialized = false;
    InputLayout m_currentLayout = InputLayout::Unknown;

    // Diagnostics written from the render entry point, on change only: the
    // parameter set this instance is rendering with, and whether it is
    // rendering spatial objects or has fallen back to channel output.
    long long m_loggedParamKey = -1;
    int  m_loggedRenderState = -1;
    void LogRenderState(InputLayout layout);

    // Layout-detection hysteresis. Once committed to a layout, we require the
    // raw signal-energy detection to report a DIFFERENT layout for
    // kLayoutHysteresisBlocks consecutive blocks before switching. Prevents
    // rapid flip-flop between stereo and multichannel code paths when audio
    // briefly quiets on some channels (e.g. during a focus change, a quiet
    // game scene, or Windows-level audio routing shifts). Each switch would
    // otherwise cause DSP-state discontinuities perceived as crackles.
    InputLayout m_committedLayout = InputLayout::Stereo;
    InputLayout m_pendingLayout   = InputLayout::Stereo;
    int m_pendingSamples = 0; // samples of consistent pending-layout evidence
    // Time-based hysteresis: commit to a new layout after this many samples of
    // consistent detection. Keeps responsiveness stable across host block sizes
    // (20-block constant drifted between 53 ms @ 128-sample and 1.7 s @ 4096).
    static constexpr int kLayoutHysteresisMs = 200;
    // Releasing a layout for a smaller one is held far longer. A game that
    // drops its native surround stream for a second between maps would
    // otherwise drag any concurrent stereo audio (music, a video) into the
    // upmix path and straight back out again, and a 7.1 game whose side pair
    // falls quiet for a moment would be re-read as 5.1, which relabels its
    // back pair as sides and discards the side channels until they carry
    // signal again, so the attack of the next side-only sound was lost.
    // Acquiring a larger layout stays on the short constant above, so
    // surround still engages promptly.
    static constexpr int kLayoutReleaseHoldMs = 5000;

    // In-process spatial object output via ISpatialAudioClient
    SpatialObjectWriter m_spatialWriter;
    // Guards one-time spawn of the spatial writer. Atomic because it is touched
    // from both the control thread (effMainsChanged) and the audio thread
    // (ProcessReplacing) — whichever processing signal arrives first.
    std::atomic<bool> m_spatialInitAttempted{false};

    // Spatial decomposition DSP (used when spatial objects are active)
    SpectralSeparator m_spatialSeparator;
    MultibandSplitter m_spatialSplitter;
    // The wash is built from the separator's ambience pair rather than from a
    // plain L - R: the left objects from the left ambience and the right
    // objects from the right, with panned direct sound turned down in both.
    // Where a centred source rules, the pair is the side signal and its
    // inverse, which is what every wash pair was fed before; where the
    // recording's own ambience rules, the two sides are unrelated, as they
    // were recorded. Split by its own instance of the same crossovers, so
    // every band of it lines up with the L/R bands above.
    MultibandSplitter m_ambSplitter;
    std::vector<float> m_sAmbSrcL, m_sAmbSrcR;
    std::vector<float> m_sAmbBandL[4], m_sAmbBandR[4];
    StereoCorrelationAnalyzer m_spatialCorrelation;
    TransientDetector m_spatialTransients;
    // --- Bass management at LfeCutoffHz(), shared by both spatial paths ---
    // LR4 lowpass/highpass pairs, complementary so the acoustic sum is flat.
    // Stereo path: OBJ_SUBBASS carries the lowpassed mid, the fronts are
    // highpassed. Multichannel path: every non-LFE channel is highpassed on
    // its way out and its lowpassed remainder is summed into the LFE channel, so a
    // game's rear or height bass reaches the sub even where the renderer's
    // own bass management does not. Each pair is complementary, so every
    // frequency is reproduced exactly once and the acoustic sum is flat.
    //
    // The multichannel path uses TWO corners. Its front three hand over at
    // LfeCutoffHz() like the stereo fronts, while its surrounds and heights -
    // channels 4 and up in every layout accepted - hand over at the higher
    // kWashCutHz, because those are smaller drivers crossed higher and the
    // octave between is excursion they spend without making sound. All
    // coefficients are re-designed on the audio thread when the selector moves;
    // m_lfeCutoffApplied records the frequency currently held.
    BiquadFilter m_spatialLfeLowpass[2];
    BiquadFilter m_frontHp[2][2];              // [L/R][stage]
    BiquadFilter m_mcHp[kNumInputs][2];
    BiquadFilter m_mcLp[kNumInputs][2];
    std::vector<float> m_mcHpOut;
    std::vector<float> m_mcBedSum;
    float m_lfeCutoffApplied = 0.0f;
    void ApplyLfeCutoff();
    // Level at which redirected bass joins the LFE bed: 10 dB down, because
    // the receiver plays the bed 10 dB up, as it does the LFE channel of any
    // Dolby stream. Measured at the seat with steady tones on a receiver
    // whose speakers are Small: a 50 Hz tone sent on the bed at unity came
    // out of the sub 12 dB louder than the same tone left in the fronts for
    // the receiver's own crossover to redirect, where 1 dB was expected had
    // there been no lift, and a 160 Hz tone that no bass management touches
    // held within 1 dB between the two.
    //
    // This stood at unity for a while on the reasoning that an
    // ISpatialAudioClient bed takes linear PCM and has no decode step to
    // apply the lift, supported by listening done while the plugin's
    // crossovers were stacked on the receiver's and the bass had holes in it
    // for that reason. The renderer encodes the bed as the stream's LFE
    // channel and the receiver treats it as one.
    static constexpr float kBassRedirectGain = 0.316f;
    // Sub weight above a level match with the effect bypassed. Parity itself is
    // derived, not guessed: see the OBJ_SUBBASS submission. This is the single
    // knob for subwoofer level in the stereo path, and 0 dB means the sub puts
    // exactly as much bass into the room as the untouched stereo pair did.
    // Combo encoding is sel / 6 over kSubLevelChoicesDb; decoded at the
    // midpoints.
    // The range spans both directions on purpose. Match is the derived parity,
    // and it now rests on kBassRedirectGain being right; should that judgement
    // prove wrong, the negative steps reach back to where the sub sat before
    // without another rebuild.
    static constexpr int   kSubLevelCount = 7;
    static constexpr float kSubLevelChoicesDb[kSubLevelCount] =
        {-12.0f, -9.0f, -6.0f, -3.0f, 0.0f, 3.0f, 6.0f};
    float m_paramSubLevel = 4.0f / 6.0f;  // Match
    int   SubLevelIndex() const;
    float SubLevelDb() const { return kSubLevelChoicesDb[SubLevelIndex()]; }
    float SubLevelLinear() const { return std::pow(10.0f, SubLevelDb() / 20.0f); }
    // [0]SL [1]SR [2]BL [3]BR [4]TFL [5]TFR [6]TBL [7]TBR. Wherever a pair's
    // two blends are the side signal and its inverse, which is wherever a
    // centred source rules and everywhere below 200 Hz, they are in antiphase,
    // so each pair runs allpass chains held ~180 degrees apart from below its
    // wash corner upward and the two copies add at the seat instead of
    // cancelling wherever the head sums them.
    Decorrelator m_spatialDecorr[8];
    bool m_spatialDspInitialized = false;

    // Pre-allocated scratch buffers (avoids heap allocation on audio thread)
    std::vector<float> m_sBandL[4], m_sBandR[4];
    std::vector<float> m_sSideL[4], m_sSideR[4];   // wash source bands, trimmed
    std::vector<float> m_sFullMid, m_sTransients, m_sScratch;
    std::vector<float> m_sSurrL, m_sSurrR, m_sHeightL, m_sHeightR;
    std::vector<float> m_sAmbL, m_sAmbR;

    // Spectral separator outputs + residuals (delayed L/R with per-bin centre peeled)
    std::vector<float> m_sDelayedL, m_sDelayedR, m_sCenter;
    std::vector<float> m_sResidualL, m_sResidualR;

    // Smoothed surround weights (per-band, smoothed across blocks)
    float m_smoothSW[4] = {0.5f, 0.5f, 0.5f, 0.5f};
    static constexpr float kSWSmoothing = 0.05f; // smoothing factor per block

    // Smoothed spectral brightness (0 = all bass, 1 = all treble). Drives the
    // elevation of OBJ_HEIGHT_LEFT/RIGHT via the Pratt effect: bright content
    // floats upward, dark content settles back toward the reference 45°.
    float m_smoothHeightBrightness = 0.25f;
    static constexpr float kBrightnessSmoothing = 0.08f; // ~150ms ramp at 48k/480-sample blocks

    // Smoothed vocal pitch estimate (0 = low/chest voice, 1 = soprano/head voice).
    // Drives OBJ_VOCAL elevation so a head-voice soars slightly upward while a
    // deep male narrator sits at ear level. Derived from the zero-crossing rate
    // of the spectral centre stream, energy-gated so silence holds the last
    // value instead of drifting.
    float m_smoothVocalPitch = 0.0f;
    static constexpr float kPitchSmoothing = 0.10f; // ~100ms

    // Smoothed L/R energy balance (-1 = fully left, +1 = fully right). Drives
    // the horizontal steering of OBJ_LEFT/RIGHT around the reference ±30° base.
    // Smoothed so abrupt pans do not produce per-block position zippering.
    // IMPORTANT: this scalar only affects POSITION, never gain or surround
    // weighting, so it cannot mute the rear channels.
    float m_smoothBalance = 0.0f;
    static constexpr float kBalanceSmoothing = 0.06f; // ~120ms ramp at block rate

    // --- Feature 1: Early-reflection pre-delay on rear objects ---
    // Ring-buffer delay applied to OBJ_SIDE and OBJ_BACK before submit. It
    // was meant to open a gap between the front image and the surround wash,
    // but on the reference rig every millisecond of it reads as the rear pair
    // lagging the fronts, so it now sits at zero and the ring is bypassed.
    // Raise it only if the wash needs to sit behind the fronts again.
    static constexpr int kRearPreDelayMs = 0;
    static constexpr int kRearPreDelayMaxSamples = 1024; // >= ceil(15ms @ 48k)
    std::vector<float> m_rearDelayRing[4]; // [0]=sideL [1]=sideR [2]=backL [3]=backR
    int m_rearDelayLength = 0;
    int m_rearDelaySidePos = 0;
    int m_rearDelayBackPos = 0;

    // --- Feature 4: Feedback diffusion on rear objects ---
    FeedbackDiffuser m_rearDiffuser[4]; // [0]=sideL [1]=sideR [2]=backL [3]=backR

    // --- Feature 2: Correlation-adaptive spatial extension gain ---
    float m_smoothSpatialExtGain = 0.60f;
    static constexpr float kSpatialExtGainSmoothing = 0.04f; // ~200 ms ramp
    static constexpr float kSpatialExtGainMin = 0.45f;
    static constexpr float kSpatialExtGainMax = 0.75f;

    // --- Feature 5: Low-mid envelopment feed ---
    // Bass and low-mids are mono in nearly every mix, so the L-R side signal
    // that drives every surround/height object is empty below ~300 Hz and the
    // wash carries presence only. This feed takes the body of the MID signal
    // below kLowMidEnvHighHz, offsets each copy by a delay of a millisecond
    // or so, and adds it IN PHASE to the sides, backs and heights. In-phase
    // copies never null at the seat, and at these wavelengths the delays are
    // a small fraction of a period, so the copies sum coherently there.
    //
    // It has no highpass of its own. Each copy joins its object after the
    // bass redirect is taken and before that object's wash corner, so the
    // corner alone sets the feed's bottom (120 Hz on the surrounds, 100 Hz on
    // the heights) at full strength, and none of the copies reach the sub.
    // A highpass here stacked on the corner used to shave 1-3 dB off the
    // 120-180 Hz region, the very part of the range that keeps the satellites
    // from sounding bright, and the sub was receiving six coherent copies of
    // the mid's 100-120 Hz on top of the bass it already carries.
    //
    // The top corner sits below the 300-700 Hz region where the same copies
    // read as mud: at 500 Hz the surrounds were thick and the mids blurred,
    // at 250 the surround feeling went with the mud.
    BiquadFilter m_lowMidLp[2];   // LR4 lowpass at kLowMidEnvHighHz
    Decorrelator m_lowMidDecorr[8]; // [0]SL [1]SR [2]BL [3]BR [4]TFL [5]TFR [6]TBL [7]TBR
    std::vector<float> m_sLowMid;
    static constexpr float kLowMidEnvHighHz = 350.0f;
    // Gain relative to the delayed mid, before spatialExtGain. Surround pairs
    // receive the full amount, heights half.
    static constexpr float kLowMidEnvGain       = 0.55f;
    static constexpr float kLowMidEnvHeightGain = 0.5f;

    // --- Feature 6: Transient-keyed snap feed ---
    // The low-mid feed stops at kLowMidEnvHighHz, and above it the wash is
    // side signal only: pre-delayed, diffused and transient-ducked so the
    // surrounds do not echo every hit. That keeps the room polite, and it
    // also keeps it out of the beat. This feed takes the mid from
    // kLowMidEnvHighHz up to kSnapHighHz (LR4 at both ends, so it butts
    // against the low-mid feed with no seam), multiplies it by the square of
    // the transient envelope so only the first few milliseconds of each hit
    // pass, and adds a decorrelated copy IN PHASE to every wash object on
    // the low-mid feed's pattern: after the pre-delay and diffuser, so it
    // lands with the fronts. Sustained content stays out, which is what kept
    // the same region from turning to mud when the low-mid feed reached it.
    // Its decorrelators break inside the band so the copies scatter in phase
    // rather than comb against one another. It is keyed on the hit itself,
    // not on stereo width, so it works on narrow and mono material too, and
    // for that reason it is not scaled by spatialExtGain. Counted in the
    // wash budget like everything else that leaves through submitWash.
    BiquadFilter m_snapHp[2];      // LR4 highpass at kLowMidEnvHighHz
    BiquadFilter m_snapLp[2];      // LR4 lowpass at kSnapHighHz
    Decorrelator m_snapDecorr[8];  // same slot order as m_lowMidDecorr
    std::vector<float> m_sSnap;
    static constexpr float kSnapHighHz = 4000.0f;
    // Gain relative to the delayed mid at the peak of a hit. Surround pairs
    // receive the full amount, heights kLowMidEnvHeightGain of it.
    static constexpr float kSnapGain = 0.5f;

    // --- Wash bass management ---
    // The surround and height speakers are smaller than the fronts and crossed
    // higher, so whatever the wash carries below kWashCutHz is excursion those
    // drivers spend without making sound - and a small driver pushed on notes
    // it cannot reproduce hands back intermodulation, which reads as harshness
    // rather than as bass. Every wash object is highpassed here and the summed
    // remainder joins the LFE bed, so that energy arrives from the sub instead
    // of being lost in the surrounds. The multichannel path has always done
    // exactly this for its own channels; the stereo path did it only for the
    // fronts.
    //
    // Antiphase content cancels in the sum, and that is correct rather than a
    // loss: the side signal is inverted between left and right, and at these
    // wavelengths a symmetric pair cancels it at the seat in any case. The
    // low-mid envelopment feed joins each object after this sum is taken, so
    // its copies of the mid, whose bass the sub already carries, stay out.
    //
    // The heights have their own corner. The up-firing pair reaches 100 Hz
    // where the satellites stop at 120, so the height objects hand over at
    // kHeightCutHz and their redirect is lowpassed there, separately, so each
    // frequency is still reproduced exactly once.
    static constexpr float kWashCutHz   = 120.0f;   // sides and backs
    static constexpr float kHeightCutHz = 100.0f;   // top objects
    BiquadFilter m_washHp[8][2];          // [object][stage]; objects 4-7 at kHeightCutHz
    BiquadFilter m_washLp[2];             // on the summed surround redirect
    BiquadFilter m_washLpHeight[2];       // on the summed height redirect
    std::vector<float> m_sWashLow;        // surround wash sum awaiting its lowpass
    std::vector<float> m_sWashLowHeight;  // height wash sum awaiting its lowpass
    std::vector<float> m_sSubOut;   // sub feed, held until the wash folds in
    std::vector<float> m_sWashBody; // one object's body feed, held while its snap is made

    // --- Height attack duck (see the top-front blend) ---
    static constexpr float kHeightDuckDepth     = 0.75f;  // 0.75 leaves a quarter: -12 dB
    // Detector reading that gives the full duck is 1 / this. At 2.0 the duck
    // was down most of the time on busy music and cost about 6 dB of average
    // height level; 1.0 suppresses attacks equally and gives back about 3 dB.
    static constexpr float kHeightDuckSens      = 1.0f;
    static constexpr float kHeightDuckReleaseMs = 30.0f;
    static constexpr float kHeightLookaheadMs   = 2.0f;
    TransientDetector m_heightSideTransients;   // hears the side signal above 200 Hz
    std::vector<float> m_sSideTransients;
    std::vector<float> m_heightLook[2];

    // --- Height peak guard ---
    // The wash is not limited the way a loud master's fronts are, so its
    // peaks stand far above its level: on such a track the height feeds
    // reached 1.65 and the output stage's soft knee, which starts at 0.9,
    // was rounding them off about twice a second. The height pair is instead
    // turned down for the moment of each such peak. It is delayed by
    // kHeightGuardLookMs so the gain is already down when the peak arrives
    // and comes back over kHeightGuardReleaseMs; both sides take the same
    // gain, so the pair's balance does not move. The delay also takes a
    // little more off the head start an up-firing pair has on the fronts.
    // The surrounds are left alone: each of their objects alone stays under
    // the knee but for a few samples in a track.
    static constexpr float kHeightGuardCeiling   = 0.9f;
    static constexpr float kHeightGuardLookMs    = 1.0f;
    static constexpr float kHeightGuardReleaseMs = 50.0f;
    struct PeakGuard {
        std::vector<float> delayL, delayR, need;
        int   pos = 0;
        float gain = 1.0f;
    };
    PeakGuard m_heightGuard[2];   // top front, top back
    void GuardHeightPair(int pair, float* left, float* right, uint32_t frames);
    int   m_heightLookPos = 0;
    float m_heightDuckEnv = 0.0f;

    // --- Spatial energy budget ---
    // The upmix sprays one stereo pair across up to eight further speakers.
    // Summed around the room that is a great deal more acoustic power than the
    // front pair alone would have made, and because every surround and height
    // object is built from the L-R SIDE signal - which is mid and treble heavy,
    // bass being mono in nearly every mix - the surplus lands almost entirely
    // above the bass. The image lifts and brightens, and the sub, still just
    // one driver's worth of output, is left outgunned.
    //
    // These two shares divide the stereo bypass power between the direct front
    // pair and the surround/height wash, so the total in the room comes back to
    // what the fronts alone would have given. They should sum to 1. The sub is
    // deliberately outside the budget: holding it still while everything around
    // it comes down is exactly how it regains its footing.
    static constexpr float kDirectShare = 0.75f;
    static constexpr float kWashShare   = 0.25f;
    // The wash cannot be measured until it has been built, so each block is
    // scaled by the ratio the previous block computed and the result is
    // smoothed over kWashNormTau. Ceilinged at unity so this only ever reins
    // in: near-mono material, whose side signal is already faint, keeps the
    // voicing it has rather than being hauled up to fill the budget.
    static constexpr float kWashNormMin = 0.10f;
    static constexpr float kWashNormTau = 0.5f;  // seconds
    float m_washNormGain = 1.0f;

    // The budget is divided BAND BY BAND as well as in total. A broadband quota
    // is drawn from the whole spectrum, which in music is dominated by the bass,
    // yet the wash spends it wherever the side signal happens to live - and in
    // most mixes that is the presence band, since the low end is mono and lead
    // vocals are centred while reverb and wide synths are not. Measured on real
    // programme, a broadband quota alone lands about +2.7 dB at 4 kHz against a
    // stereo bypass while the extremes sit near +1, which is heard as the image
    // brightening.
    //
    // m_washBandGain corrects that where the side bands are formed, which is
    // where kBandBalance already applies a per-band multiply, so it costs one
    // further scalar. Each band is weighed against ITS OWN bypass energy rather
    // than the spectrum's, and the set is renormalised afterwards to leave the
    // total untouched - that keeps m_washNormGain above in charge of the level
    // and inside the range it already occupied, rather than driving it into its
    // ceiling and quietly costing envelopment.
    //
    // kBandBalance and this do different jobs. kBandBalance flattens the wash's
    // TRANSFER FUNCTION, and measurement says it manages that to within 1.3 dB
    // from 250 Hz to 16 kHz. This flattens the wash's ENERGY against the
    // programme, which no fixed constant can do, because it moves with the mix.
    static constexpr float kWashBandMin = 0.25f;
    static constexpr float kWashBandMax = 2.50f;
    float m_washBandGain[4] = {1.0f, 1.0f, 1.0f, 1.0f};

    // --- Feature 3: Spectral-variance ambience extraction ---
    int m_ambBinCount[4] = {0, 0, 0, 0};        // precomputed bin counts per band
    float m_smoothAmbFactor[4] = {0.f, 0.f, 0.f, 0.f};
    static constexpr float kAmbFactorSmoothing = 0.06f;

    void InitSpatialDsp();
    void ProcessSpatialObjects(float** inputs, float** outputs, VstInt32 sampleFrames);

    // When m_paramSpeakers is 5.1/5.1.2/5.1.4 AND m_paramSurroundPos is "Rear",
    // override OBJ_SIDE_LEFT/RIGHT positions to the back-surround coordinates
    // (±0.707, 0, 0.707). This causes the Dolby renderer to map "side" content
    // onto the user's physically rear-placed surround speakers. Cheap (2
    // SetObjectPosition calls); safe to call every audio block. Stereo upmix
    // only: a multichannel source travels on the channel bed, not as objects.
    void ApplySurroundPositionOverride();

    // Multichannel path. For 5.1/7.1/Passthrough input each channel leaves
    // on the output of the same index, so the renderer receives the channel
    // bed it would have had without the plugin, with zero added latency; the
    // only processing is the bass management above, and none at all when the
    // receiver owns the crossovers. The spatial objects stay silent. Used
    // only when m_spatialWriter.IsActive().
    void ProcessMultichannelBed(float** inputs, float** outputs,
                                VstInt32 sampleFrames, InputLayout layout);

    // Pre-zeroed buffer reused as the "silence" source for OBJ_* slots that
    // the speaker layout does not feed. Sized in dispatch when block size
    // is known.
    std::vector<float> m_silenceBuffer;
};

} // namespace MagicSpatial
