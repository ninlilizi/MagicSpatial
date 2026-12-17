#include "processing/SpectralSeparator.h"

#include <algorithm>
#include <cmath>

namespace MagicSpatial {

namespace {
    constexpr float kPi = 3.14159265358979323846f;
    constexpr float kEps = 1e-12f;
    // Temporal smoothing time constant for the per-bin mask. Long enough to
    // kill musical noise, short enough to track vocal onsets.
    // Mask smoothing time constant. Longer = less frame-to-frame mask
    // variation, which suppresses OLA-boundary artifacts. The mechanism:
    // at the 93.75 Hz hop rate (48k / 512), per-frame mask changes modulate
    // content amplitude, creating sidebands at freq ± 94 Hz around active
    // frequencies. For a 3 kHz riff note this manifests as faint buzz
    // "riding" on the note. 200 ms gives ~5% per-frame change — enough
    // smoothing that the sidebands drop below audibility for typical
    // music, while vocal onsets still respond in well under ¼ second.
    constexpr float kMaskTauSeconds = 0.200f; // 200 ms (was 100, was 30)

    // Lower edges of the steering bands; the last band runs to Nyquist.
    // Roughly third-octave, opened out at the bottom so every band holds
    // several bins, and placed so that 200 Hz, 2 kHz and 8 kHz, the
    // MultibandSplitter's crossovers, are all edges.
    constexpr float kSteerEdgesHz[] = {
        200.0f, 340.0f, 480.0f, 630.0f, 800.0f, 1000.0f, 1260.0f, 1590.0f,
        2000.0f, 2520.0f, 3170.0f, 4000.0f, 5040.0f, 6350.0f,
        8000.0f, 10080.0f, 12700.0f, 16000.0f
    };
    constexpr int kSteerEdgeCount = sizeof(kSteerEdgesHz) / sizeof(kSteerEdgesHz[0]);
    constexpr int kSteerMinBins = 2;
    constexpr float kSteerRegionHz[] = {2000.0f, 8000.0f};
}

void SpectralSeparator::Initialize(float sampleRate, uint32_t /*maxFrameCount*/) {
    // --- FFT tables ---
    m_logFftSize = 0;
    while ((1 << m_logFftSize) < kFftSize) ++m_logFftSize;

    m_bitReverse.assign(kFftSize, 0u);
    for (int i = 0; i < kFftSize; ++i) {
        uint32_t rev = 0;
        uint32_t x = static_cast<uint32_t>(i);
        for (int b = 0; b < m_logFftSize; ++b) {
            rev = (rev << 1) | (x & 1u);
            x >>= 1;
        }
        m_bitReverse[i] = rev;
    }

    m_twiddles.assign(kFftSize / 2, std::complex<float>(0.0f, 0.0f));
    for (int i = 0; i < kFftSize / 2; ++i) {
        float angle = -2.0f * kPi * static_cast<float>(i) / static_cast<float>(kFftSize);
        m_twiddles[i] = std::complex<float>(std::cos(angle), std::sin(angle));
    }

    // --- Hann analysis window (synthesis is rectangular; 50% OLA sums to 1) ---
    m_window.assign(kFftSize, 0.0f);
    for (int n = 0; n < kFftSize; ++n) {
        m_window[n] = 0.5f * (1.0f - std::cos(2.0f * kPi * static_cast<float>(n) / static_cast<float>(kFftSize)));
    }

    // --- Buffers ---
    m_historyL.assign(kFftSize, 0.0f);
    m_historyR.assign(kFftSize, 0.0f);
    m_fftBufL.assign(kFftSize, std::complex<float>(0.0f, 0.0f));
    m_fftBufR.assign(kFftSize, std::complex<float>(0.0f, 0.0f));
    m_fftBufC.assign(kFftSize, std::complex<float>(0.0f, 0.0f));
    m_smoothMask.assign(kNumBins, 0.0f);
    m_frameMask.assign(kNumBins, 0.0f);
    m_accCenter.assign(kFftSize, 0.0f);
    m_readyCenter.assign(kHopSize * 2, 0.0f);
    m_delayL.assign(kFftSize, 0.0f);
    m_delayR.assign(kFftSize, 0.0f);

    // --- Smoothing coefficient at frame rate ---
    float hopSeconds = static_cast<float>(kHopSize) / sampleRate;
    m_smoothAlpha = std::exp(-hopSeconds / kMaskTauSeconds);

    // --- Spectral-variance ambience tracking ---
    m_binMean.assign(kNumBins, 0.0f);
    m_binMeanSq.assign(kNumBins, 0.0f);
    m_ambienceWeight.assign(kNumBins, 0.0f);
    {
        // ~500 ms time constant at the hop rate for stable variance estimate.
        constexpr float kVarianceTauSeconds = 0.500f;
        float hopSec = static_cast<float>(kHopSize) / sampleRate;
        m_varianceAlpha = std::exp(-hopSec / kVarianceTauSeconds);
    }

    // --- Bass-mask cutoff: bins covering [0, ~120 Hz) skip centre extraction ---
    // Below this frequency, the per-bin mask is forced to zero so bass stays
    // in the residual L/R streams (playing through both front speakers as the
    // original phantom image). Above it, centre-correlated content is
    // extracted to OBJ_VOCAL. 120 Hz keeps sub-bass on the user's fronts
    // (which typically reach 60 Hz) while allowing vocal fundamentals
    // (120–250 Hz) through to the centre for a full-bodied image.
    constexpr float kBassCutoffHz = 120.0f;
    float binSpacingHz = sampleRate / static_cast<float>(kFftSize);
    m_bassMaskCutoffBin = static_cast<int>(std::ceil(kBassCutoffHz / binSpacingHz));
    if (m_bassMaskCutoffBin > kNumBins) m_bassMaskCutoffBin = kNumBins;

    // --- Steering bands ---
    // An edge that would leave the band before it narrower than
    // kSteerMinBins is dropped, which at high sample rates merges the lowest
    // bands rather than leaving one to be judged on a single bin.
    m_fftBufS.assign(kFftSize, std::complex<float>(0.0f, 0.0f));
    m_accSide.assign(kFftSize, 0.0f);
    m_readySide.assign(kHopSize * 2, 0.0f);
    m_steerLL.assign(kNumBins, 0.0f);
    m_steerRR.assign(kNumBins, 0.0f);
    m_steerLR.assign(kNumBins, 0.0f);
    m_steerBandCount = 0;
    m_steerStartBin = kNumBins;
    {
        int lo = -1;
        for (int e = 0; e < kSteerEdgeCount && m_steerBandCount < kMaxSteerBands; ++e) {
            int bin = static_cast<int>(std::ceil(kSteerEdgesHz[e] / binSpacingHz));
            if (bin > kNumBins - kSteerMinBins) break;
            if (lo < 0) { lo = bin; continue; }
            if (bin - lo < kSteerMinBins) continue;
            m_steerLo[m_steerBandCount] = lo;
            m_steerHi[m_steerBandCount] = bin;
            ++m_steerBandCount;
            lo = bin;
        }
        if (lo >= 0 && m_steerBandCount < kMaxSteerBands) {
            m_steerLo[m_steerBandCount] = lo;
            m_steerHi[m_steerBandCount] = kNumBins;
            ++m_steerBandCount;
        }
        for (int b = 0; b < m_steerBandCount; ++b) {
            // Edges were rounded up to whole bins, so a band that starts on a
            // region boundary reads at or just above it.
            const float loHz = static_cast<float>(m_steerLo[b]) * binSpacingHz;
            m_steerRegion[b] = (loHz < kSteerRegionHz[0]) ? 0
                             : (loHz < kSteerRegionHz[1]) ? 1 : 2;
        }
        if (m_steerBandCount > 0) m_steerStartBin = m_steerLo[0];

        m_steerBinNode.assign(kNumBins, 0);
        m_steerBinFrac.assign(kNumBins, 0.0f);
        int node = 0;
        for (int k = m_steerStartBin; k < kNumBins; ++k) {
            auto nodePos = [&](int n) {
                return (n == 0) ? static_cast<float>(m_steerStartBin - 1)
                                : 0.5f * static_cast<float>(m_steerLo[n - 1] + m_steerHi[n - 1] - 1);
            };
            const float pos = static_cast<float>(k);
            while (node < m_steerBandCount - 1 && pos >= nodePos(node + 1)) ++node;
            if (node >= m_steerBandCount || pos >= nodePos(m_steerBandCount)) {
                m_steerBinNode[k] = m_steerBandCount;   // hold the last band
                m_steerBinFrac[k] = 0.0f;
            } else {
                const float a = nodePos(node), b = nodePos(node + 1);
                m_steerBinNode[k] = node;
                m_steerBinFrac[k] = (pos - a) / (b - a);
            }
        }
        m_steerStatsAlpha = std::exp(-hopSeconds / kSteerStatsTau);
        m_steerGainAlpha  = std::exp(-hopSeconds / kSteerGainTau);
    }

    Reset();
}

void SpectralSeparator::Reset() {
    std::fill(m_historyL.begin(), m_historyL.end(), 0.0f);
    std::fill(m_historyR.begin(), m_historyR.end(), 0.0f);
    std::fill(m_accCenter.begin(), m_accCenter.end(), 0.0f);
    std::fill(m_readyCenter.begin(), m_readyCenter.end(), 0.0f);
    std::fill(m_smoothMask.begin(), m_smoothMask.end(), 0.0f);
    std::fill(m_frameMask.begin(), m_frameMask.end(), 0.0f);
    std::fill(m_delayL.begin(), m_delayL.end(), 0.0f);
    std::fill(m_delayR.begin(), m_delayR.end(), 0.0f);
    std::fill(m_binMean.begin(), m_binMean.end(), 0.0f);
    std::fill(m_binMeanSq.begin(), m_binMeanSq.end(), 0.0f);
    std::fill(m_ambienceWeight.begin(), m_ambienceWeight.end(), 0.0f);
    std::fill(m_accSide.begin(), m_accSide.end(), 0.0f);
    std::fill(m_readySide.begin(), m_readySide.end(), 0.0f);
    std::fill(m_steerLL.begin(), m_steerLL.end(), 0.0f);
    std::fill(m_steerRR.begin(), m_steerRR.end(), 0.0f);
    std::fill(m_steerLR.begin(), m_steerLR.end(), 0.0f);
    for (int b = 0; b < kMaxSteerBands; ++b) {
        m_steerGain[b] = 1.0f;
        m_steerAmbience[b] = 0.5f;
    }
    m_historyPos = 0;
    m_hopCounter = 0;
    m_readyRead = 0;
    m_readyWrite = 0;
    m_readyCount = 0;
    m_delayPos = 0;
}

void SpectralSeparator::Process(const float* inputL, const float* inputR, uint32_t frameCount,
                                 float* outDelayedL, float* outDelayedR, float* outCenter,
                                 float* outSteeredSide) {
    const int readySize = static_cast<int>(m_readyCenter.size());
    m_steerWanted = (outSteeredSide != nullptr);

    for (uint32_t i = 0; i < frameCount; ++i) {
        // --- Delay line: fetch-then-store yields exactly kFftSize-sample delay ---
        outDelayedL[i] = m_delayL[m_delayPos];
        outDelayedR[i] = m_delayR[m_delayPos];
        m_delayL[m_delayPos] = inputL[i];
        m_delayR[m_delayPos] = inputR[i];
        m_delayPos = (m_delayPos + 1) % kFftSize;

        // --- Centre from the OLA queue (silence during initial kFftSize warmup) ---
        if (m_readyCount > 0) {
            outCenter[i] = m_readyCenter[m_readyRead];
            if (outSteeredSide) outSteeredSide[i] = m_readySide[m_readyRead];
            m_readyRead = (m_readyRead + 1) % readySize;
            --m_readyCount;
        } else {
            outCenter[i] = 0.0f;
            if (outSteeredSide) outSteeredSide[i] = 0.0f;
        }

        // --- Push input into circular history ---
        m_historyL[m_historyPos] = inputL[i];
        m_historyR[m_historyPos] = inputR[i];
        m_historyPos = (m_historyPos + 1) % kFftSize;

        // --- Fire a frame every kHopSize input samples ---
        ++m_hopCounter;
        if (m_hopCounter >= kHopSize) {
            m_hopCounter = 0;
            ProcessFrame();
        }
    }
}

void SpectralSeparator::ProcessFrame() {
    // 1. Copy the latest kFftSize samples from the circular history into the
    //    FFT buffers, applying the Hann analysis window in the same pass.
    for (int n = 0; n < kFftSize; ++n) {
        int idx = (m_historyPos + n) % kFftSize;
        float wn = m_window[n];
        m_fftBufL[n] = std::complex<float>(m_historyL[idx] * wn, 0.0f);
        m_fftBufR[n] = std::complex<float>(m_historyR[idx] * wn, 0.0f);
    }

    // 2. Forward FFT both channels.
    FFTForward(m_fftBufL.data());
    FFTForward(m_fftBufR.data());

    // 2½. Steered side signal. Independent of the centre work below: the two
    //     share the forward FFT and nothing else.
    if (m_steerWanted) {
        SteerSide();
        for (int k = 1; k < kFftSize / 2; ++k) {
            m_fftBufS[kFftSize - k] = std::conj(m_fftBufS[k]);
        }
        FFTInverse(m_fftBufS.data());
        for (int n = 0; n < kFftSize; ++n) {
            m_accSide[n] += m_fftBufS[n].real();
        }
    }

    // 3a. Per-bin centre mask with temporal smoothing.
    //     phi   = 2·Re{L·conj(R)} / (|L|² + |R|²)   in [-1,1]  (phase alignment)
    //     bal   = sqrt(min/max of energies)          in [0,1]   (amplitude match)
    //     mask  = max(0, phi) · bal                              (centred confidence)
    for (int k = 0; k < kNumBins; ++k) {
        float raw;
        if (k < m_bassMaskCutoffBin) {
            // Bass bin — skip centre extraction so low frequencies stay in
            // the residuals (and thus reach both front speakers as the
            // original phantom image, preserving low-end punch).
            raw = 0.0f;
        } else {
            auto L = m_fftBufL[k];
            auto R = m_fftBufR[k];
            float ampL2 = L.real() * L.real() + L.imag() * L.imag();
            float ampR2 = R.real() * R.real() + R.imag() * R.imag();
            float crossRe = L.real() * R.real() + L.imag() * R.imag();

            float phi = 2.0f * crossRe / (ampL2 + ampR2 + kEps);
            if (phi < 0.0f) phi = 0.0f;

            float ampMin = (ampL2 < ampR2) ? ampL2 : ampR2;
            float ampMax = (ampL2 > ampR2) ? ampL2 : ampR2;
            float balance = std::sqrt(ampMin / (ampMax + kEps));

            raw = phi * balance;
        }

        // One-pole temporal smoothing at frame rate.
        m_smoothMask[k] = m_smoothAlpha * m_smoothMask[k] + (1.0f - m_smoothAlpha) * raw;
    }

    // 3a½. Per-bin spectral-variance ambience tracking.
    //       Track running mean and mean-of-squares of |M(k)| (mid magnitude).
    //       Bins with high coefficient of variation → ambient / reverberant;
    //       low CV → steady-state / direct. Exposed via GetAmbienceWeights().
    for (int k = 0; k < kNumBins; ++k) {
        std::complex<float> M = (m_fftBufL[k] + m_fftBufR[k]) * 0.5f;
        float mag = std::sqrt(M.real() * M.real() + M.imag() * M.imag());

        m_binMean[k]   = m_varianceAlpha * m_binMean[k]   + (1.0f - m_varianceAlpha) * mag;
        m_binMeanSq[k] = m_varianceAlpha * m_binMeanSq[k] + (1.0f - m_varianceAlpha) * mag * mag;

        float variance = m_binMeanSq[k] - m_binMean[k] * m_binMean[k];
        if (variance < 0.0f) variance = 0.0f;

        // Coefficient of variation squared, normalized to [0,1].
        // cv2 ~= 0 → steady tone, cv2 ~= 0.5+ → reverb/transient decay.
        float cv2 = variance / (m_binMeanSq[k] + kEps);
        float w = cv2 * 2.0f;
        if (w > 1.0f) w = 1.0f;
        m_ambienceWeight[k] = w;
    }

    // 3b. Cross-bin [1, 2, 1]/4 smoothing of the mask. Reduces "musical noise"
    //     where adjacent FFT bins with very different mask values produce
    //     micro-discontinuities across frequency. Those discontinuities get
    //     amplified in the residual (delayedL/R − centerMono) and manifest
    //     as a faint content-tracking buzz in the upper-mid range.
    m_frameMask[0] = 0.75f * m_smoothMask[0] + 0.25f * m_smoothMask[1];
    for (int k = 1; k < kNumBins - 1; ++k) {
        m_frameMask[k] = 0.25f * m_smoothMask[k - 1]
                        + 0.5f  * m_smoothMask[k]
                        + 0.25f * m_smoothMask[k + 1];
    }
    m_frameMask[kNumBins - 1] =
        0.25f * m_smoothMask[kNumBins - 2] + 0.75f * m_smoothMask[kNumBins - 1];

    // 3c. Apply the cross-bin-smoothed mask to build the centre-extraction
    //     spectrum: C(k) = mask(k) · (L + R) / 2.
    for (int k = 0; k < kNumBins; ++k) {
        std::complex<float> M = (m_fftBufL[k] + m_fftBufR[k]) * 0.5f;
        m_fftBufC[k] = M * m_frameMask[k];
    }

    // 4. Hermitian mirror the negative frequencies so the IFFT yields a real signal.
    for (int k = 1; k < kFftSize / 2; ++k) {
        m_fftBufC[kFftSize - k] = std::conj(m_fftBufC[k]);
    }

    // 5. Inverse FFT (time-domain centre frame).
    FFTInverse(m_fftBufC.data());

    // 6. Overlap-add into the centre accumulator.
    for (int n = 0; n < kFftSize; ++n) {
        m_accCenter[n] += m_fftBufC[n].real();
    }

    // 7. Push the first kHopSize (now-finalized) samples into the ready FIFO.
    const int readySize = static_cast<int>(m_readyCenter.size());
    for (int n = 0; n < kHopSize; ++n) {
        m_readyCenter[m_readyWrite] = m_accCenter[n];
        m_readySide[m_readyWrite]   = m_accSide[n];
        m_readyWrite = (m_readyWrite + 1) % readySize;
    }
    m_readyCount += kHopSize;

    // 8. Shift the accumulators left by kHopSize and zero the new tails.
    for (int n = 0; n < kFftSize - kHopSize; ++n) {
        m_accCenter[n] = m_accCenter[n + kHopSize];
        m_accSide[n]   = m_accSide[n + kHopSize];
    }
    for (int n = kFftSize - kHopSize; n < kFftSize; ++n) {
        m_accCenter[n] = 0.0f;
        m_accSide[n]   = 0.0f;
    }
}

void SpectralSeparator::SteerSide() {
    // The statistics are kept per bin and only the verdicts are gathered into
    // bands. Judged a band at a time, a centred voice and a panned instrument
    // sharing the band are two sources, and two sources leave the covariance
    // with a second eigenvalue exactly as ambience does; bin by bin their
    // harmonics seldom coincide, and each bin is close to one source.
    //
    // Only the real part of the cross-spectrum is kept, so a pair in
    // quadrature reads as unrelated, exactly as it would to a correlation
    // taken on the waveforms.
    float want[kMaxSteerBands];
    float sideE[kMaxSteerBands];
    const float sa = m_steerStatsAlpha;
    for (int b = 0; b < m_steerBandCount; ++b) {
        float bandSide = 0.0f, bandAmb = 0.0f;
        for (int k = m_steerLo[b]; k < m_steerHi[b]; ++k) {
            const auto L = m_fftBufL[k];
            const auto R = m_fftBufR[k];
            const float LL = m_steerLL[k] = sa * m_steerLL[k]
                + (1.0f - sa) * (L.real() * L.real() + L.imag() * L.imag());
            const float RR = m_steerRR[k] = sa * m_steerRR[k]
                + (1.0f - sa) * (R.real() * R.real() + R.imag() * R.imag());
            const float LR = m_steerLR[k] = sa * m_steerLR[k]
                + (1.0f - sa) * (L.real() * R.real() + L.imag() * R.imag());

            // All three in units of four times the side energy.
            const float total = LL + RR;
            const float side = std::max(0.0f, total - 2.0f * LR);
            const float mid = total + 2.0f * LR;
            // What is left of the side signal once the part that follows the
            // mid is taken out: det(covariance) / mid energy.
            float amb = side;
            if (mid > 1e-6f * total) {
                amb = std::clamp(4.0f * (LL * RR - LR * LR) / mid, 0.0f, side);
            }
            if (LR < 0.0f) {
                const float anti = std::min(1.0f, -LR / (std::sqrt(LL * RR) + kEps));
                amb += (side - amb) * anti;
            }
            bandSide += side;
            bandAmb  += amb;
        }
        // A band with no side signal has nothing to steer and its gain is of
        // no account; it is given the middle of the range.
        const float share = (bandSide > kEps) ? std::min(1.0f, bandAmb / bandSide) : 0.5f;
        m_steerAmbience[b] = share;
        want[b] = kSteerFloor + (1.0f - kSteerFloor) * share;
        sideE[b] = bandSide;
    }

    // Hold each region's side energy where it was.
    float plain[kSteerRegions] = {}, shaped[kSteerRegions] = {};
    for (int b = 0; b < m_steerBandCount; ++b) {
        plain[m_steerRegion[b]]  += sideE[b];
        shaped[m_steerRegion[b]] += want[b] * want[b] * sideE[b];
    }
    for (int b = 0; b < m_steerBandCount; ++b) {
        const int r = m_steerRegion[b];
        const float norm = (shaped[r] > kEps) ? std::sqrt(plain[r] / shaped[r]) : 1.0f;
        const float target = want[b] * norm;
        m_steerGain[b] = m_steerGainAlpha * m_steerGain[b] + (1.0f - m_steerGainAlpha) * target;
    }

    for (int k = 0; k < kNumBins; ++k) {
        float g = 1.0f;
        if (k >= m_steerStartBin) {
            const int node = m_steerBinNode[k];
            const float a = (node == 0) ? 1.0f : m_steerGain[node - 1];
            const float b = (node >= m_steerBandCount) ? a : m_steerGain[node];
            g = a + (b - a) * m_steerBinFrac[k];
        }
        m_fftBufS[k] = (m_fftBufL[k] - m_fftBufR[k]) * (0.5f * g);
    }
}

// -------- Radix-2 Cooley-Tukey FFT (in-place) --------

void SpectralSeparator::FFTForward(std::complex<float>* data) {
    // Bit-reverse permutation.
    for (int i = 0; i < kFftSize; ++i) {
        uint32_t j = m_bitReverse[i];
        if (static_cast<uint32_t>(i) < j) {
            std::swap(data[i], data[j]);
        }
    }
    // Butterflies.
    for (int half = 1; half < kFftSize; half <<= 1) {
        int fullSize = half << 1;
        int twiddleStride = kFftSize / fullSize;
        for (int group = 0; group < kFftSize; group += fullSize) {
            for (int j = 0; j < half; ++j) {
                std::complex<float> w = m_twiddles[j * twiddleStride];
                std::complex<float> t = data[group + j + half] * w;
                std::complex<float> u = data[group + j];
                data[group + j]        = u + t;
                data[group + j + half] = u - t;
            }
        }
    }
}

void SpectralSeparator::FFTInverse(std::complex<float>* data) {
    // IFFT via conjugate-FFT-conjugate trick, with 1/N scaling.
    for (int i = 0; i < kFftSize; ++i) {
        data[i] = std::conj(data[i]);
    }
    FFTForward(data);
    float inv = 1.0f / static_cast<float>(kFftSize);
    for (int i = 0; i < kFftSize; ++i) {
        data[i] = std::conj(data[i]) * inv;
    }
}

} // namespace MagicSpatial
