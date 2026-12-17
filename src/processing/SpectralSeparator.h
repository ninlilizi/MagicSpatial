#pragma once

#include <complex>
#include <cstdint>
#include <vector>

namespace MagicSpatial {

// Frequency-domain stereo source separator.
//
// Performs a streaming STFT on a stereo pair, computes a per-bin "centre mask"
// from the phase/magnitude similarity of L and R (Avendano & Jot 2004 style),
// and produces three time-domain output streams:
//
//   - delayedL, delayedR : the input L/R, delayed by exactly kFftSize samples
//                          so they line up with the centre output.
//   - centerMono         : the per-bin centre-locked content, summed to mono.
//                          Subtracting this from delayedL/delayedR yields clean
//                          stereo residuals with the phantom centre peeled out
//                          WITHOUT removing neighbouring-frequency content.
//
//   - ambienceL/R        : optional. The ambience of each channel at the same
//                          delay, with panned direct sound taken out and the
//                          phantom centre held back. See the notes below.
//
// Algorithmic latency: kFftSize samples (= 1024 at 48 kHz -> ~21.3 ms).
// No lookahead beyond that; fully causal.
class SpectralSeparator {
public:
    static constexpr int kFftSize     = 1024;
    static constexpr int kHopSize     = 512;   // 50% overlap
    static constexpr int kNumBins     = kFftSize / 2 + 1;
    static constexpr int kLatencySamples = kFftSize;

    void Initialize(float sampleRate, uint32_t maxFrameCount);

    // Whether any mid is admitted into the ambience pair. With it off the
    // pair is the kept side signal and its inverse throughout. Off by
    // default, see kSteerAdmitMid.
    void SetAdmitMid(bool admit) { m_admitMid = admit; }

    // Process a block. All output buffers must be at least frameCount samples.
    // outAmbienceL/R may both be null, in which case that work is skipped.
    void Process(const float* inputL, const float* inputR, uint32_t frameCount,
                 float* outDelayedL, float* outDelayedR, float* outCenter,
                 float* outAmbienceL = nullptr, float* outAmbienceR = nullptr);

    // --- Ambience pair ---
    // The plain surround feed of a stereo upmix is the side signal, L - R,
    // sent to the left and its inverse to the right. That keeps the phantom
    // centre out perfectly, but it cannot tell a reverb tail from a guitar
    // panned half left, and it makes the two sides one signal.
    //
    // From kSteerStartHz upward each FFT bin is instead taken apart into mid
    // and side, on statistics smoothed over kSteerStatsTau:
    //
    //   - A panned source puts the same waveform in the mid and the side, so
    //     the share of the side's energy that follows the mid is direct
    //     sound, and the bin's side signal is turned down until only
    //     kSteerFloor of that part's amplitude is left. A resemblance weaker
    //     than kSteerSignif is chance and turns nothing down. A source panned
    //     into antiphase is left alone: it has no place in front. The direct
    //     part is turned down rather than subtracted because the mid is the
    //     only reference there is to subtract, and the mid carries the centre
    //     with it: subtracting would put the voice into the surrounds
    //     wherever an instrument shares its bin. Turned down, the side signal
    //     stays what it always was, free of the centre.
    //   - The mid holds the centre, the panned sources and the half of the
    //     ambience that L and R happen to share. Nothing can part them, so
    //     the mid is admitted by a gain: the ambient side energy over the mid
    //     energy, the two halves of the ambience being equal on average,
    //     less kSteerMidKnee so that a bin the centre has any real hold on
    //     admits none. A bin of pure ambience admits everything.
    //
    //   ambienceL = admitted mid + kept side
    //   ambienceR = admitted mid - kept side
    //
    // Where the bin is all ambience these are L and R themselves, unrelated
    // as the recording made them. Where a centred source rules they are the
    // side signal and its inverse, the plain feed exactly.
    //
    // Each bin is then scaled so the pair carries the energy of that bin's
    // kept side signal, sent to both sides as the plain feed sends it.
    // Ambience therefore plays at the level the plain feed gave it, whatever
    // else is sounding, and what the pair loses against the plain feed is
    // the panned direct sound and nothing more. Every gain depends only on
    // the bin's own proportions, so a source starting or stopping does not
    // move the ambience in the bins around it.
    //
    // Below kSteerStartHz the outputs are the plain side pair.
    static constexpr float kSteerStartHz  = 200.0f;
    // 0.25 (-12 dB) left the wash so nearly all reverberation that the room
    // itself sounded reverberant; at 0.40 (-8 dB) enough of the instruments
    // stays in it to keep it dry.
    static constexpr float kSteerFloor    = 0.40f;   // share of direct side signal kept
    static constexpr float kSteerSignif   = 0.20f;   // mid/side coherence taken as chance
    static constexpr float kSteerMidKnee  = 0.25f;   // ambient share of the mid below which none is admitted
    static constexpr float kSteerStatsTau = 0.100f;  // seconds, L/R statistics
    // The mid is not admitted. With it, a sound that differs between L and R
    // (a stereo-miked instrument, a pad, a doubled part) came out of the left
    // surround as 0.69 of the left front's own signal and little else. A
    // copy of one front speaker playing from the surround on the same side
    // pulls the sound out to the side wall, and whatever small time
    // difference there is between the two is heard as an echo there. Without
    // it each surround plays the difference of the two fronts, which is
    // neither front's signal and does not image as a copy of either. The
    // direct-sound steering above is untouched. Everything said above about
    // the admitted mid describes the pair with this on.
    static constexpr bool  kSteerAdmitMid = false;

    // The kept side signal is shared between the two sides by where its
    // sound sits. The plain pair gives both sides the same signal at the
    // same level, so a part panned left plays as loudly behind on the right
    // as on the left and the surrounds never follow the stage. The sign of
    // the side's resemblance to the mid says which side a bin's sound is
    // on, and its strength how far, so the bin's kept side is leaned that
    // way: up to kSteerLeanMax of its energy moves from one side to the
    // other. The two sides together carry the same energy as before and
    // each still plays only side signal, so the centre stays out. A
    // resemblance under kSteerLeanDead is chance and leans nothing, which
    // leaves reverberation level on both sides. Measured on two tracks
    // between 400 Hz and 4 kHz, the surrounds' left-right balance moved
    // 0.2-0.3 dB without this while the fronts' moved 2-3 dB; with it the
    // surrounds move 1.3-2.6 dB and follow the fronts.
    static constexpr float kSteerLeanDead = 0.20f;   // mid/side correlation that leans nothing
    static constexpr float kSteerLeanGain = 2.0f;    // lean per unit of correlation above that
    static constexpr float kSteerLeanMax  = 0.80f;   // most of a bin's energy that changes side

    void Reset();

private:
    // --- FFT machinery (radix-2 Cooley-Tukey) ---
    int m_logFftSize = 0;
    std::vector<uint32_t> m_bitReverse;                 // size kFftSize
    std::vector<std::complex<float>> m_twiddles;        // size kFftSize/2

    void FFTForward(std::complex<float>* data);
    void FFTInverse(std::complex<float>* data);

    // --- STFT state ---
    std::vector<float> m_window;                        // Hann, size kFftSize

    // Circular input history used to feed each FFT frame.
    std::vector<float> m_historyL;                      // size kFftSize
    std::vector<float> m_historyR;
    int m_historyPos = 0;                               // next write position
    int m_hopCounter = 0;                               // counts up to kHopSize

    // FFT scratch buffers.
    std::vector<std::complex<float>> m_fftBufL;
    std::vector<std::complex<float>> m_fftBufR;
    std::vector<std::complex<float>> m_fftBufC;         // centre bins before IFFT

    // Per-bin temporally smoothed centre mask.
    std::vector<float> m_smoothMask;                    // size kNumBins
    float m_smoothAlpha = 0.0f;                         // 0..1, closer to 1 = smoother

    // First FFT bin whose centre frequency is at or above the bass-extract
    // cutoff. Bins below this index have their mask forced to zero so bass
    // content stays in the residual L/R streams (i.e. continues to play
    // through both front speakers as the original phantom image) instead of
    // being concentrated into OBJ_VOCAL — which would render through a
    // single centre channel or phantom and sound noticeably thinner.
    int m_bassMaskCutoffBin = 0;

    // --- Spectral-variance ambience tracking ---
    // Per-bin running mean and mean-of-squares of the mid-channel magnitude.
    // Variance = E[X²] - E[X]² gives a coefficient of variation that
    // distinguishes reverb tails / ambient content (high variance) from
    // steady-state direct signal (low variance).
    std::vector<float> m_binMean;            // size kNumBins
    std::vector<float> m_binMeanSq;          // size kNumBins
    std::vector<float> m_ambienceWeight;     // size kNumBins, normalized [0,1]
    float m_varianceAlpha = 0.0f;            // smoothing (e.g. ~500 ms tau)

public:
    // Per-bin ambience weights [0..1], valid after Process(). Size = kNumBins.
    const float* GetAmbienceWeights() const { return m_ambienceWeight.data(); }

private:

    // Per-frame mask after cross-bin smoothing (applied on top of the
    // per-bin time smoothing). Cross-bin smoothing suppresses the classic
    // "musical noise" artifact where adjacent FFT bins with very different
    // mask values cause micro-discontinuities across frequency — audible
    // as a faint content-tracking buzz in the residuals (delayedL/R − C).
    std::vector<float> m_frameMask;                     // size kNumBins

    // Overlap-add accumulator for the centre output (size kFftSize, linear).
    std::vector<float> m_accCenter;

    // --- Ambience pair state ---
    bool  m_steerWanted = false;
    bool  m_admitMid = kSteerAdmitMid;
    int   m_steerStartBin = 0;                 // bins below this are the plain side pair
    float m_steerStatsAlpha = 0.0f;
    std::vector<float> m_steerLL;              // smoothed |L|^2 per bin
    std::vector<float> m_steerRR;              // smoothed |R|^2
    std::vector<float> m_steerLR;              // smoothed Re{L conj(R)}
    std::vector<float> m_steerSideGain;        // gain on the side signal per bin
    std::vector<float> m_steerMidGain;         // gain on the mid signal per bin
    std::vector<float> m_steerLeanL;           // share of the kept side given to the left, as a gain
    std::vector<float> m_steerLeanR;           // and to the right
    // Both outputs ride one inverse transform: left in the real part, right
    // in the imaginary.
    std::vector<std::complex<float>> m_fftBufA;
    std::vector<float> m_accAmbL, m_accAmbR;   // overlap-add accumulators
    std::vector<float> m_readyAmbL, m_readyAmbR; // share the centre FIFO's indices

    // FIFO of finalized centre samples ready to be handed to the caller.
    // Size is kHopSize * 2 so that a full hop can be pushed even if the caller
    // drained the queue asynchronously across block boundaries.
    std::vector<float> m_readyCenter;
    int m_readyRead  = 0;
    int m_readyWrite = 0;
    int m_readyCount = 0;

    // Delay lines for the pass-through L/R (kFftSize-sample delay, matching OLA).
    std::vector<float> m_delayL;                        // size kFftSize
    std::vector<float> m_delayR;
    int m_delayPos = 0;

    // Do one FFT frame: read the latest kFftSize samples from history, mask,
    // IFFT, OLA into m_accCenter, push the next kHopSize finalized samples
    // into m_readyCenter.
    void ProcessFrame();

    // Update the statistics from the current FFT buffers and build the
    // ambience pair's spectrum in m_fftBufA.
    void BuildAmbience();
};

} // namespace MagicSpatial
