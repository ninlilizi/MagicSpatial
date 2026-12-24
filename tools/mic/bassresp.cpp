// bassresp.exe <a.wav> [b.wav ...] : the bass response at the microphone, 20-400 Hz, from recordings made with
// "record.exe 31 x.wav sweep". Per twelfth-octave band: level against the first recording's typical level, how far
// it stands above the room's noise, and the speakers' second and third harmonic distortion.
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
static const int kPerOctave = 12, kFine = 4; // bands per octave, and analysis points per band
static const double kLo = 20.0;
static const int kBands = 4 * kPerOctave + 5; // 20 Hz to about 425 Hz
static double bandHz(int b) { return kLo * pow(2.0, b / (double)kPerOctave); }
struct Take {
    std::vector<double> level, noise, h2, h3; // power per band; h2/h3 are filed under the fundamental's band
    std::vector<double> fineHz, fine;         // power on the fine grid, for finding narrow dips
    double markerAt = 0, markerOver = 0;
    std::vector<double> strayHz; // sweep frequencies during which some other sound was picked up
};
static bool analyse(const char *path, Take &t) {
    std::vector<float> x;
    double rate;
    if (!load(path, x, rate)) return false;
    // The marker chirp gives the moment the main speakers' sound reached the microphone.
    const int M = (int)(kMarkerLen * rate);
    std::vector<double> ref(M);
    for (int i = 0; i < M; ++i) ref[i] = marker(i / rate);
    // It is looked for only where it can be, so that a louder sound elsewhere is not mistaken for it.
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
    const double s0 = bestAt + kSweepAt * rate; // where the sweep starts in the recording, in samples
    // Stray sounds: in each quarter second, whatever is not at the sweep's own frequency should be no louder than
    // the quiet before the marker.
    {
        const int n = (int)(0.25 * rate);
        std::vector<double> q;
        for (size_t s = (size_t)(0.3 * rate); s + n < (size_t)(bestAt - 0.1 * rate); s += n) {
            double p = 0;
            for (int i = 0; i < n; ++i) p += (double)x[s + i] * x[s + i];
            q.push_back(p / n);
        }
        std::sort(q.begin(), q.end());
        const double quietPower = q.empty() ? 0 : q[q.size() / 2];
        const double L = kSweepLen / log(kF2 / kF1);
        for (double at = 0.5; at + 0.25 < kSweepLen; at += 0.25) {
            const size_t s = (size_t)(s0 + at * rate);
            if (s + n >= x.size()) break;
            double re = 0, im = 0, tot = 0;
            for (int i = 0; i < n; ++i) {
                const double ph = 2 * kPi * kF1 * L * (exp((at + i / rate) / L) - 1.0);
                re += x[s + i] * cos(ph);
                im += x[s + i] * sin(ph);
                tot += (double)x[s + i] * x[s + i];
            }
            const double tracked = 2 * (re * re + im * im) / ((double)n * n);
            if (tot / n - tracked > 4 * quietPower) t.strayHz.push_back(kF1 * exp((at + 0.125) / L));
        }
    }
    // Divide the recording by the sweep to obtain the impulse response.
    size_t N = 1;
    while (N < x.size() + (size_t)(kSweepLen * rate)) N <<= 1;
    std::vector<cplx> Y(N), X(N);
    for (size_t i = 0; i < x.size(); ++i) Y[i] = x[i];
    for (size_t i = 0; i < (size_t)(kSweepLen * rate); ++i) X[i] = kLevel * sweep(i / rate);
    fft(Y, false);
    fft(X, false);
    for (size_t i = 0; i < N; ++i) {
        const double hz = (i <= N / 2 ? i : N - i) * rate / N;
        double w = 0;
        if (hz > 16 && hz < 560)
            w = 1;
        else if (hz > kF1 && hz <= 16)
            w = 0.5 - 0.5 * cos(kPi * (hz - kF1) / (16 - kF1));
        else if (hz >= 560 && hz < kF2)
            w = 0.5 + 0.5 * cos(kPi * (hz - 560) / (kF2 - 560));
        Y[i] = w > 0 ? w * Y[i] * std::conj(X[i]) / std::norm(X[i]) : 0;
    }
    fft(Y, true);
    // The magnitude at one frequency of the stretch of impulse response from 0.2 s before to 1.0 s after `at`
    // seconds from the sweep's own arrival. The response is band-limited, so every `step`-th sample is enough.
    const int step = std::max(1, (int)(rate / 4000));
    auto power = [&](double at, double hz) {
        double re = 0, im = 0;
        for (double tau = -0.2; tau < 1.0; tau += step / rate) {
            const double win = tau < -0.1  ? 0.5 - 0.5 * cos(kPi * (tau + 0.2) / 0.1)
                               : tau > 0.6 ? 0.5 + 0.5 * cos(kPi * (tau - 0.6) / 0.4)
                                           : 1.0;
            long long idx = llround(s0 + (at + tau) * rate);
            idx = ((idx % (long long)N) + (long long)N) % (long long)N;
            const double v = Y[(size_t)idx].real() * win, ph = 2 * kPi * hz * tau;
            re += v * cos(ph);
            im -= v * sin(ph);
        }
        return (re * re + im * im) * step * step;
    };
    t.level.assign(kBands, 0);
    t.noise.assign(kBands, 0);
    t.h2.assign(kBands, 0);
    t.h3.assign(kBands, 0);
    for (int b = 0; b < kBands; ++b) {
        for (int k = 0; k < kFine; ++k) {
            const double hz = bandHz(b) * pow(2.0, ((k + 0.5) / kFine - 0.5) / kPerOctave);
            const double p = power(0, hz);
            t.fineHz.push_back(hz);
            t.fine.push_back(p);
            t.level[b] += p / kFine;
            t.noise[b] += power(2.2, hz) / kFine;
            if (2 * hz < 540) t.h2[b] += std::max(0.0, power(-harmonicLead(2), 2 * hz) - power(2.2, 2 * hz)) / kFine;
            if (3 * hz < 540) t.h3[b] += std::max(0.0, power(-harmonicLead(3), 3 * hz) - power(2.2, 3 * hz)) / kFine;
        }
    }
    return true;
}
static double median(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}
static double typical(const Take &t) { // the median band power from 40 to 300 Hz
    std::vector<double> v;
    for (int b = 0; b < kBands; ++b)
        if (bandHz(b) >= 40 && bandHz(b) <= 300) v.push_back(t.level[b]);
    return median(v);
}
int main(int argc, char **argv) {
    if (argc < 2) {
        printf("usage: bassresp <a.wav> [b.wav ...]   (recordings from: record 31 <x.wav> sweep)\n");
        return 2;
    }
    std::vector<Take> takes;
    for (int i = 1; i < argc; ++i) {
        Take t;
        if (!analyse(argv[i], t)) return 1;
        printf("%c = %s: marker at %.3f s, %.0f dB over the quiet before it%s\n", 'A' + i - 1, argv[i], t.markerAt,
               t.markerOver, t.markerOver < 15 ? "  ** WEAK: timing and distortion figures unreliable **" : "");
        if (!t.strayHz.empty()) {
            printf("    ** another sound was picked up while the sweep passed:");
            for (double hz : t.strayHz)
                if (hz >= 18 && hz <= 450) printf(" %.0f", hz);
            printf(" Hz **\n");
        }
        takes.push_back(t);
    }
    const double ref = typical(takes[0]);
    printf("\nLevels in dB against the typical 40-300 Hz level of A. (n) = dB above the room's noise.\n");
    if (takes.size() == 1) {
        printf("\n    Hz   level  (noise)  2nd+3rd harm.   -24 dB %*s0 %*s+12\n", 13, "", 5, "");
        for (int b = 0; b < kBands; ++b) {
            const Take &t = takes[0];
            const double db = 10 * log10(t.level[b] / ref + 1e-20);
            const double over = 10 * log10(t.level[b] / (t.noise[b] + 1e-30));
            char dist[24] = "      -";
            if (2 * bandHz(b) < 520) {
                const double pct = 100 * sqrt((t.h2[b] + t.h3[b]) / t.level[b]);
                snprintf(dist, sizeof dist, "%6.1f%%%s", pct, 3 * bandHz(b) < 520 ? "" : " (2nd)");
            }
            int bar = (int)lrint((db + 24) / 1.5);
            bar = std::max(0, std::min(24, bar));
            char line[32];
            memset(line, ' ', 25);
            for (int i = 0; i < bar; ++i) line[i] = '#';
            if (bar < 16) line[16] = '|';
            line[25] = 0;
            printf("  %5.1f  %+5.1f   (%2.0f)   %-14s  %s\n", bandHz(b), db, over, dist, line);
        }
    } else {
        printf("\n    Hz ");
        for (size_t i = 0; i < takes.size(); ++i) printf("      %c  (n) ", 'A' + (int)i);
        if (takes.size() == 2) printf("   B minus A");
        printf("\n");
        for (int b = 0; b < kBands; ++b) {
            printf("  %5.1f", bandHz(b));
            for (const Take &t : takes)
                printf("   %+5.1f (%2.0f) ", 10 * log10(t.level[b] / ref + 1e-20),
                       10 * log10(t.level[b] / (t.noise[b] + 1e-30)));
            if (takes.size() == 2) printf("   %+5.1f", 10 * log10(takes[1].level[b] / takes[0].level[b]));
            printf("\n");
        }
    }
    // Narrow dips, which the band averages can hide.
    for (size_t i = 0; i < takes.size(); ++i) {
        const Take &t = takes[i];
        const double own = typical(t);
        printf("\n%c: dips more than 8 dB under its own typical level:", 'A' + (int)i);
        bool any = false;
        const int reach = kFine * 2; // a sixth of an octave either side
        for (int k = 0; k < (int)t.fine.size(); ++k) {
            if (t.fineHz[k] < 30 || t.fineHz[k] > 400) continue;
            const double db = 10 * log10(t.fine[k] / own + 1e-20);
            if (db > -8) continue;
            bool lowest = true;
            for (int j = std::max(0, k - reach); j <= std::min((int)t.fine.size() - 1, k + reach); ++j)
                if (t.fine[j] < t.fine[k]) lowest = false;
            if (!lowest) continue;
            printf("%s %.0f Hz (%.0f dB)", any ? "," : "", t.fineHz[k], db);
            any = true;
        }
        printf(any ? "\n" : " none\n");
    }
    return 0;
}
