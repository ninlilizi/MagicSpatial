// wideresp.exe <a.wav> [b.wav ...] : the response of one speaker at the microphone, 50 Hz - 16 kHz in third
// octaves, from recordings made with "record.exe 27 x.wav wideN". Levels are against the first recording's typical
// 300 Hz - 3 kHz level, so recordings of different speakers at one volume setting compare directly.
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include "basssweep.h"
using namespace basssweep;
typedef std::complex<double> cplx;
static bool load(const char *path, std::vector<float> &x, double &rate) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        printf("cannot open %s\n", path);
        return false;
    }
    char id[4];
    uint32_t len;
    fread(id, 1, 4, f);
    fread(&len, 4, 1, f);
    fread(id, 1, 4, f);
    uint16_t fmt = 0, ch = 0, bits = 0;
    uint32_t sr = 0;
    while (fread(id, 1, 4, f) == 4 && fread(&len, 4, 1, f) == 1) {
        if (!memcmp(id, "fmt ", 4)) {
            std::vector<uint8_t> h(len);
            fread(h.data(), 1, len, f);
            memcpy(&fmt, &h[0], 2);
            memcpy(&ch, &h[2], 2);
            memcpy(&sr, &h[4], 4);
            memcpy(&bits, &h[14], 2);
        } else if (!memcmp(id, "data", 4)) {
            if (ch != 1 || bits != 32) {
                printf("%s: expected mono float\n", path);
                fclose(f);
                return false;
            }
            x.resize(len / 4);
            fread(x.data(), 4, x.size(), f);
            break;
        } else
            fseek(f, len + (len & 1), SEEK_CUR);
    }
    fclose(f);
    rate = sr;
    return !x.empty();
}
static void fft(std::vector<cplx> &a, bool inverse) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const double ang = 2 * kPi / (double)len * (inverse ? 1 : -1);
        const cplx wl(cos(ang), sin(ang));
        for (size_t i = 0; i < n; i += len) {
            cplx w(1);
            for (size_t k = 0; k < len / 2; ++k) {
                const cplx u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= wl;
            }
        }
    }
    if (inverse)
        for (auto &v : a) v /= (double)n;
}
static const int kBands = 26; // third octaves from 50 Hz to 16 kHz
static double bandHz(int b) { return 50.0 * pow(2.0, b / 3.0); }
struct Take {
    std::vector<double> level, noise; // power per band
    double markerAt = 0, markerOver = 0;
};
static bool analyse(const char *path, Take &t) {
    std::vector<float> x;
    double rate;
    if (!load(path, x, rate)) return false;
    const int M = (int)(kMarkerLen * rate);
    std::vector<double> ref(M);
    for (int i = 0; i < M; ++i) ref[i] = marker(i / rate);
    const size_t s1 = (size_t)(0.5 * rate), s2 = std::min((size_t)((kQuiet + 1.5) * rate), x.size() - M);
    double best = 0, quiet = 0;
    size_t bestAt = 0, quietN = 0;
    for (size_t s = s1; s < s2; ++s) {
        double c = 0;
        for (int i = 0; i < M; ++i) c += x[s + i] * ref[i];
        if (s >= (size_t)(kQuiet * rate) && fabs(c) > best) {
            best = fabs(c);
            bestAt = s;
        }
        if (s < (size_t)(2.0 * rate)) {
            quiet += c * c;
            ++quietN;
        }
    }
    t.markerAt = bestAt / rate;
    t.markerOver = 20 * log10(best / (sqrt(quiet / quietN) + 1e-20));
    const double s0 = bestAt + kSweepAt * rate;
    size_t N = 1;
    while (N < x.size() + (size_t)(kWideLen * rate)) N <<= 1;
    std::vector<cplx> Y(N), X(N);
    for (size_t i = 0; i < x.size(); ++i) Y[i] = x[i];
    for (size_t i = 0; i < (size_t)(kWideLen * rate); ++i) X[i] = kWideLevel * wideSweep(i / rate);
    fft(Y, false);
    fft(X, false);
    const double top = std::min(kWideF2, 0.46 * rate);
    for (size_t i = 0; i < N; ++i) {
        const double hz = (i <= N / 2 ? i : N - i) * rate / N;
        double w = 0;
        if (hz > 30 && hz < 0.9 * top)
            w = 1;
        else if (hz > kWideF1 && hz <= 30)
            w = 0.5 - 0.5 * cos(kPi * (hz - kWideF1) / (30 - kWideF1));
        else if (hz >= 0.9 * top && hz < top)
            w = 0.5 + 0.5 * cos(kPi * (hz - 0.9 * top) / (0.1 * top));
        Y[i] = w > 0 ? w * Y[i] * std::conj(X[i]) / std::norm(X[i]) : 0;
    }
    fft(Y, true);
    // Band powers of the 0.6 s of impulse response that starts 50 ms before `at` seconds from the sweep's arrival:
    // the speaker's sound together with the room's reply, which is what a listener hears of a steady sound.
    size_t W = 1;
    while (W < (size_t)(0.6 * rate)) W <<= 1;
    auto bands = [&](double at, std::vector<double> &out) {
        std::vector<cplx> w(W);
        const long long n = (long long)(0.6 * rate), rise = (long long)(0.03 * rate), fall = (long long)(0.2 * rate);
        for (long long i = 0; i < n; ++i) {
            const double win = i < rise       ? 0.5 - 0.5 * cos(kPi * i / (double)rise)
                               : i > n - fall ? 0.5 - 0.5 * cos(kPi * (n - i) / (double)fall)
                                              : 1.0;
            long long idx = llround(s0 + (at - 0.05) * rate) + i;
            idx = ((idx % (long long)N) + (long long)N) % (long long)N;
            w[i] = Y[(size_t)idx].real() * win;
        }
        fft(w, false);
        out.assign(kBands, 0);
        for (int b = 0; b < kBands; ++b) {
            const double lo = bandHz(b) * pow(2.0, -1.0 / 6), hi = bandHz(b) * pow(2.0, 1.0 / 6);
            for (size_t k = (size_t)ceil(lo * W / rate); k < W / 2 && k * rate / W < hi; ++k) out[b] += std::norm(w[k]);
        }
    };
    bands(0, t.level);
    bands(1.5, t.noise);
    return true;
}
int main(int argc, char **argv) {
    if (argc < 2) {
        printf("usage: wideresp <a.wav> [b.wav ...]   (recordings from: record 27 <x.wav> wideN)\n");
        return 2;
    }
    std::vector<Take> takes;
    for (int i = 1; i < argc; ++i) {
        Take t;
        if (!analyse(argv[i], t)) return 1;
        printf("%c = %s: marker at %.3f s, %.0f dB over the quiet before it%s\n", 'A' + i - 1, argv[i], t.markerAt,
               t.markerOver, t.markerOver < 15 ? "  ** WEAK: was the speaker playing? **" : "");
        takes.push_back(t);
    }
    std::vector<double> mid;
    for (int b = 0; b < kBands; ++b)
        if (bandHz(b) >= 300 && bandHz(b) <= 3000) mid.push_back(takes[0].level[b] / pow(2.0, b / 3.0));
    std::sort(mid.begin(), mid.end());
    const double ref = mid[mid.size() / 2];
    printf("\nPower in each third octave, dB against A's typical 300 Hz - 3 kHz level. (n) = dB above the room's noise.\n");
    printf("\n     Hz ");
    for (size_t i = 0; i < takes.size(); ++i) printf("      %c  (n) ", 'A' + (int)i);
    if (takes.size() == 2) printf("   B minus A");
    printf("\n");
    for (int b = 0; b < kBands; ++b) {
        // A flat speaker puts the same power in every hertz, so a third octave holds more of it the higher it
        // sits. Dividing that out makes a flat response read level.
        const double width = pow(2.0, b / 3.0);
        printf("  %6.0f", bandHz(b));
        for (const Take &t : takes)
            printf("   %+5.1f (%2.0f) ", 10 * log10(t.level[b] / width / ref + 1e-20),
                   10 * log10(t.level[b] / (t.noise[b] + 1e-30)));
        if (takes.size() == 2) printf("   %+5.1f", 10 * log10(takes[1].level[b] / takes[0].level[b]));
        printf("\n");
    }
    printf("\nAverage 300 Hz - 3 kHz against A:");
    for (size_t i = 0; i < takes.size(); ++i) {
        double a = 0, r = 0;
        for (int b = 0; b < kBands; ++b)
            if (bandHz(b) >= 300 && bandHz(b) <= 3000) {
                a += takes[i].level[b] / pow(2.0, b / 3.0);
                r += takes[0].level[b] / pow(2.0, b / 3.0);
            }
        printf("  %c %+.1f dB", 'A' + (int)i, 10 * log10(a / r));
    }
    printf("\n");
    return 0;
}
