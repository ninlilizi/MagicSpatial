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

    // Bins over which the ambience pair takes over from the plain side pair
    // above kSteerStartHz.
    constexpr int kSteerRampBins = 4;
    // Half-width, in bins, of the triangle over which each bin's statistics
    // are pooled with its neighbours'. A steady tone's energy lies in the
    // window's main lobe but its skirts run on for many bins, and skirts
    // judged on their own get a different verdict from the lobe they belong
    // to; the tone then no longer cancels between frames and leaves a buzz at
    // the hop rate. Pooled, the lobe's energy carries its verdict out over
    // its nearest skirts. Wider pooling quiets the buzz further but lets a
    // voice and an instrument a few bins apart pass for ambience between
    // them, and one bin either side is where the two meet.
    constexpr int kSteerSpread = 1;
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

    // --- Ambience pair ---
    m_fftBufA.assign(kFftSize, std::complex<float>(0.0f, 0.0f));
    m_accAmbL.assign(kFftSize, 0.0f);
    m_accAmbR.assign(kFftSize, 0.0f);
    m_readyAmbL.assign(kHopSize * 2, 0.0f);
    m_readyAmbR.assign(kHopSize * 2, 0.0f);
    m_steerLL.assign(kNumBins, 0.0f);
    m_steerRR.assign(kNumBins, 0.0f);
    m_steerLR.assign(kNumBins, 0.0f);
    m_steerSideGain.assign(kNumBins, 1.0f);
    m_steerMidGain.assign(kNumBins, 0.0f);
    m_steerLeanL.assign(kNumBins, 1.0f);
    m_steerLeanR.assign(kNumBins, 1.0f);
    m_steerStartBin = std::min(kNumBins, static_cast<int>(std::ceil(kSteerStartHz / binSpacingHz)));
    m_steerStatsAlpha = std::exp(-hopSeconds / kSteerStatsTau);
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
    std::fill(m_accAmbL.begin(), m_accAmbL.end(), 0.0f);
    std::fill(m_accAmbR.begin(), m_accAmbR.end(), 0.0f);
    std::fill(m_readyAmbL.begin(), m_readyAmbL.end(), 0.0f);
    std::fill(m_readyAmbR.begin(), m_readyAmbR.end(), 0.0f);
    std::fill(m_steerLL.begin(), m_steerLL.end(), 0.0f);
    std::fill(m_steerRR.begin(), m_steerRR.end(), 0.0f);
    std::fill(m_steerLR.begin(), m_steerLR.end(), 0.0f);
    m_historyPos = 0;
    m_hopCounter = 0;
    m_readyRead = 0;
    m_readyWrite = 0;
    m_readyCount = 0;
    m_delayPos = 0;
}

void SpectralSeparator::Process(const float* inputL, const float* inputR, uint32_t frameCount,
                                 float* outDelayedL, float* outDelayedR, float* outCenter,
                                 float* outAmbienceL, float* outAmbienceR) {
    const int readySize = static_cast<int>(m_readyCenter.size());
    const bool wantAmb = (outAmbienceL != nullptr && outAmbienceR != nullptr);
    m_steerWanted = wantAmb;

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
            if (wantAmb) {
                outAmbienceL[i] = m_readyAmbL[m_readyRead];
                outAmbienceR[i] = m_readyAmbR[m_readyRead];
            }
            m_readyRead = (m_readyRead + 1) % readySize;
            --m_readyCount;
        } else {
            outCenter[i] = 0.0f;
            if (wantAmb) {
                outAmbienceL[i] = 0.0f;
                outAmbienceR[i] = 0.0f;
            }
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

    // 2½. Ambience pair. Independent of the centre work below: the two share
    //     the forward FFT and nothing else.
    if (m_steerWanted) {
        BuildAmbience();
        FFTInverse(m_fftBufA.data());
        for (int n = 0; n < kFftSize; ++n) {
            m_accAmbL[n] += m_fftBufA[n].real();
            m_accAmbR[n] += m_fftBufA[n].imag();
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
        m_readyAmbL[m_readyWrite]   = m_accAmbL[n];
        m_readyAmbR[m_readyWrite]   = m_accAmbR[n];
        m_readyWrite = (m_readyWrite + 1) % readySize;
    }
    m_readyCount += kHopSize;

    // 8. Shift the accumulators left by kHopSize and zero the new tails.
    for (int n = 0; n < kFftSize - kHopSize; ++n) {
        m_accCenter[n] = m_accCenter[n + kHopSize];
        m_accAmbL[n]   = m_accAmbL[n + kHopSize];
        m_accAmbR[n]   = m_accAmbR[n + kHopSize];
    }
    for (int n = kFftSize - kHopSize; n < kFftSize; ++n) {
        m_accCenter[n] = 0.0f;
        m_accAmbL[n]   = 0.0f;
        m_accAmbR[n]   = 0.0f;
    }
}

void SpectralSeparator::BuildAmbience() {
    // Pass 1: statistics, and from them each bin's side gain and mid
    // admittance. Only the real part of the cross-spectrum is kept,
    // so a pair in quadrature reads as unrelated, exactly as it would to a
    // correlation taken on the waveforms.
    //
    // Energies below are in units of four times the mid or side energy.
    const float sa = m_steerStatsAlpha;
    for (int k = 0; k < kNumBins; ++k) {
        const auto L = m_fftBufL[k];
        const auto R = m_fftBufR[k];
        m_steerLL[k] = sa * m_steerLL[k]
            + (1.0f - sa) * (L.real() * L.real() + L.imag() * L.imag());
        m_steerRR[k] = sa * m_steerRR[k]
            + (1.0f - sa) * (R.real() * R.real() + R.imag() * R.imag());
        m_steerLR[k] = sa * m_steerLR[k]
            + (1.0f - sa) * (L.real() * R.real() + L.imag() * R.imag());
    }
    for (int k = m_steerStartBin; k < kNumBins; ++k) {
        float LL = 0.0f, RR = 0.0f, LR = 0.0f;
        for (int d = -kSteerSpread; d <= kSteerSpread; ++d) {
            const int q = k + d;
            if (q < 0 || q >= kNumBins) continue;
            const float w = static_cast<float>(kSteerSpread + 1 - (d < 0 ? -d : d));
            LL += w * m_steerLL[q];
            RR += w * m_steerRR[q];
            LR += w * m_steerLR[q];
        }
        const float total = LL + RR;
        const float mid   = std::max(0.0f, total + 2.0f * LR);
        const float side  = std::max(0.0f, total - 2.0f * LR);
        const float cross = LL - RR;              // Re{side conj(mid)}

        // How much of the side follows the mid: its direct share.
        float direct = 0.0f;
        float lean = 0.0f;
        if (mid > 1e-6f * total && side > 1e-6f * total) {
            const float coherence = std::min(1.0f, cross * cross / (mid * side));
            const float sure = std::clamp((coherence - kSteerSignif) / (1.0f - kSteerSignif),
                                          0.0f, 1.0f);
            float anti = 0.0f;
            if (LR < 0.0f) anti = std::min(1.0f, -LR / (std::sqrt(LL * RR) + kEps));
            direct = coherence * sure * (1.0f - anti);
            // Which side the bin's sound sits on, and how surely: the
            // correlation of side with mid, signed by the louder channel.
            const float rho = std::sqrt(coherence);
            lean = std::min(kSteerLeanMax, std::max(0.0f, rho - kSteerLeanDead) * kSteerLeanGain)
                 * (1.0f - anti) * (cross < 0.0f ? -1.0f : 1.0f);
        }

        // Side energy that is ambience, and what the bin keeps of its side:
        // the ambience whole and kSteerFloor of the direct part's amplitude.
        const float ambient = side * (1.0f - direct);
        const float kept = ambient + kSteerFloor * kSteerFloor * (side - ambient);
        float mask = 0.0f;
        if (m_admitMid && mid > kEps) {
            mask = std::clamp((ambient / mid - kSteerMidKnee) / (1.0f - kSteerMidKnee),
                              0.0f, 1.0f);
        }
        // The admitted mid adds energy the plain feed never had; scale the
        // bin back to the energy of its kept side signal alone.
        const float pair = mask * mask * mid + kept;
        const float scale = (pair > kEps) ? std::sqrt(kept / pair) : 1.0f;
        m_steerSideGain[k] = scale * ((side > kEps) ? std::sqrt(kept / side) : 1.0f);
        m_steerMidGain[k]  = scale * mask;
        m_steerLeanL[k] = std::sqrt(1.0f + lean);
        m_steerLeanR[k] = std::sqrt(1.0f - lean);
    }

    // Pass 2: the pair's spectrum, left in the real part of the inverse
    // transform and right in the imaginary. For two real signals a and b,
    // the spectrum of a + jb is A + jB, whose mirror half is
    // conj(A) + j conj(B).
    const std::complex<float> j(0.0f, 1.0f);
    for (int k = 0; k < kNumBins; ++k) {
        const std::complex<float> M = (m_fftBufL[k] + m_fftBufR[k]) * 0.5f;
        const std::complex<float> S = (m_fftBufL[k] - m_fftBufR[k]) * 0.5f;
        std::complex<float> AL = S, AR = -S;
        if (k >= m_steerStartBin) {
            const std::complex<float> Sa = S * m_steerSideGain[k];
            const std::complex<float> Ma = M * m_steerMidGain[k];
            // Fade in from the plain pair over the first few bins.
            const int into = k - m_steerStartBin + 1;
            const float w = (into > kSteerRampBins) ? 1.0f
                          : static_cast<float>(into) / static_cast<float>(kSteerRampBins + 1);
            AL = S + ((Ma + Sa * m_steerLeanL[k]) - S) * w;
            AR = -S + ((Ma - Sa * m_steerLeanR[k]) + S) * w;
        }
        m_fftBufA[k] = AL + j * AR;
        if (k > 0 && k < kFftSize / 2) {
            m_fftBufA[kFftSize - k] = std::conj(AL) + j * std::conj(AR);
        }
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
