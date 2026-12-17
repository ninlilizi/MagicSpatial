// compare.exe <off.wav> <on.wav> : what the upmix adds, in time, to each kind of stereo sound at the microphone.
// Both are recordings made with "record.exe 24 <file> play": off = plugin disabled, on = plugin running.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <vector>
static const double PI = 3.14159265358979323846;
struct Rec {
    std::vector<std::vector<double>> prof;
    bool ok = false;
    double snr = 0;
};
static const long kPre = 40, kPost = 120; // ms kept around each main arrival
static Rec load(const char *path) {
    Rec R;
    FILE *f = fopen(path, "rb");
    if (!f) {
        printf("cannot open %s\n", path);
        return R;
    }
    uint8_t h[44];
    fread(h, 1, 44, f);
    uint32_t rate;
    memcpy(&rate, h + 24, 4);
    std::vector<float> x;
    {
        float b[4096];
        size_t n;
        while ((n = fread(b, 4, 4096, f)) > 0) x.insert(x.end(), b, b + n);
    }
    fclose(f);
    const long N = (long)x.size();
    const int L = (int)(0.020 * rate + 0.5);
    const long slot = (long)(0.4 * rate + 0.5), cyc = 8 * slot;
    const double T = (double)L / rate, k = 7500.0 / T;
    std::vector<double> s(L), c(L);
    double norm = 0;
    for (int i = 0; i < L; ++i) {
        double t = (double)i / rate, ph = 2 * PI * (500 * t + 0.5 * k * t * t),
               w = 0.5 - 0.5 * cos(2 * PI * i / (L - 1));
        s[i] = w * sin(ph);
        c[i] = w * cos(ph);
        norm += s[i] * s[i];
    }
    std::vector<double> fold(cyc, 0.0);
    std::vector<int> cnt(cyc, 0);
    // the first two seconds are skipped: streams starting up put a click there
    for (long n = 2L * rate; n + L < N; ++n) {
        double a = 0, b = 0;
        for (int i = 0; i < L; ++i) {
            a += x[n + i] * s[i];
            b += x[n + i] * c[i];
        }
        fold[n % cyc] += (a * a + b * b) / (norm * norm);
        ++cnt[n % cyc];
    }
    for (long i = 0; i < cyc; ++i) fold[i] /= std::max(1, cnt[i]);
    // slot energies -> find the run of four silent slots; the active four follow it
    std::vector<double> ph(slot, 0.0);
    for (long i = 0; i < cyc; ++i) ph[i % slot] += fold[i];
    long p0 = (long)(std::max_element(ph.begin(), ph.end()) - ph.begin());
    long base = ((p0 - (long)(0.045 * rate)) % slot + slot) % slot;
    double e[8];
    for (int sl = 0; sl < 8; ++sl) {
        e[sl] = 0;
        for (long i = 0; i < slot; ++i) e[sl] = std::max(e[sl], fold[(base + sl * slot + i) % cyc]);
    }
    int first = 0;
    double best = -1;
    for (int st = 0; st < 8; ++st) {
        double a = 0, q = 0;
        for (int j = 0; j < 4; ++j) {
            a += e[(st + j) % 8];
            q += e[(st + 4 + j) % 8];
        }
        if (a / (q + 1e-30) > best) {
            best = a / (q + 1e-30);
            first = st;
        }
    }
    R.snr = 10 * log10(best);
    if (best < 10) return R;
    const long pre = kPre * rate / 1000, post = kPost * rate / 1000;
    R.prof.resize(4);
    for (int j = 0; j < 4; ++j) {
        int sl = (first + j) % 8;
        long pk = 0;
        double pv = -1;
        for (long i = 0; i < slot; ++i) {
            double v = fold[(base + sl * slot + i) % cyc];
            if (v > pv) {
                pv = v;
                pk = i;
            }
        }
        // 0.25 ms cells from -kPre to +kPost around the main arrival
        int cells = (int)((kPre + kPost) * 4);
        R.prof[j].assign(cells, 0.0);
        for (int cidx = 0; cidx < cells; ++cidx) {
            long a = pk - pre + (long)(cidx * 0.25 * rate / 1000.0),
                 b = pk - pre + (long)((cidx + 1) * 0.25 * rate / 1000.0);
            double m = 0;
            for (long i = a; i < b; ++i) m = std::max(m, fold[((base + sl * slot + i) % cyc + cyc) % cyc]);
            R.prof[j][cidx] = m;
        }
    }
    R.ok = true;
    return R;
}
static double dB(double r) {
    return 10 * log10(r + 1e-30);
}
int main(int argc, char **argv) {
    if (argc < 3) {
        printf("usage: compare <off.wav> <on.wav>\n");
        return 2;
    }
    Rec off = load(argv[1]), on = load(argv[2]);
    if (!off.ok || !on.ok) {
        printf("test signal not found (off: %.0f dB, on: %.0f dB above the silent slots)\n", off.snr, on.snr);
        return 1;
    }
    printf("signal above the silent slots: plugin off %.0f dB, plugin on %.0f dB\n", off.snr, on.snr);
    const char *kind[4] = {"CENTRED sound (L = R)", "LEFT-only sound", "RIGHT-only sound", "ANTIPHASE sound (L = -R)"};
    const double win[][2] = {{-40, -15}, {-15, -6}, {-6, -1.5}, {-1.5, 1.5}, {1.5, 6},
                             {6, 15},    {15, 30},  {30, 60},   {60, 120}};
    for (int j = 0; j < 4; ++j) {
        double mOff = *std::max_element(off.prof[j].begin(), off.prof[j].end()),
               mOn = *std::max_element(on.prof[j].begin(), on.prof[j].end());
        printf(
            "\n%s   (main arrival with the plugin on is %+.1f dB re plugin off)\n   ms from the main arrival    plugin "
            "off    plugin on     (strongest arrival in the window, dB under that recording's main arrival)\n",
            kind[j], dB(mOn / mOff));
        for (auto &w : win) {
            double a = 0, b = 0;
            for (int c = (int)((w[0] + kPre) * 4); c < (int)((w[1] + kPre) * 4); ++c) {
                a = std::max(a, off.prof[j][c]);
                b = std::max(b, on.prof[j][c]);
            }
            printf("   %6.1f .. %6.1f           %6.1f        %6.1f%s\n", w[0], w[1], dB(a / mOff), dB(b / mOn),
                   (dB(b / mOn) - dB(a / mOff) > 6 && dB(b / mOn) > -20 && (w[0] < -1.5 || w[0] >= 1.5))
                       ? "   <-- added by the plugin"
                       : "");
        }
    }
    return 0;
}
