// analyse.exe <recording.wav> : arrival time and level of each speaker from a Timing test recording.
// Expects the mono float WAV that record.exe writes. Must match MagicSpatialVst's kTest* constants.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <vector>
static const double PI = 3.14159265358979323846;
static const double kSlotMs = 400.0, kSweepMs = 20.0, kLo = 500.0, kHi = 8000.0;
static const char *kNames[7] = {"front left",     "front right", "centre",      "surround left",
                                "surround right", "height left", "height right"};
static double dB(double r) {
    return 20 * log10(r + 1e-30);
}
int main(int argc, char **argv) {
    if (argc < 2) {
        printf("usage: analyse <recording.wav>\n");
        return 2;
    }
    FILE *f = fopen(argv[1], "rb");
    if (!f) {
        printf("cannot open %s\n", argv[1]);
        return 1;
    }
    uint8_t h[44];
    if (fread(h, 1, 44, f) != 44) return 1;
    uint32_t rate;
    memcpy(&rate, h + 24, 4);
    uint16_t tag;
    memcpy(&tag, h + 20, 2);
    if (tag != 3) {
        printf("expected the float WAV written by record.exe\n");
        return 1;
    }
    std::vector<float> x;
    {
        float buf[4096];
        size_t n;
        while ((n = fread(buf, 4, 4096, f)) > 0) x.insert(x.end(), buf, buf + n);
    }
    fclose(f);
    const long N = (long)x.size();
    const int L = (int)(kSweepMs * rate / 1000.0 + 0.5);
    const long slot = (long)(kSlotMs * rate / 1000.0 + 0.5);
    std::vector<double> s(L), c(L);
    {
        double T = (double)L / rate, k = (kHi - kLo) / T;
        for (int i = 0; i < L; ++i) {
            double t = (double)i / rate, ph = 2 * PI * (kLo * t + 0.5 * k * t * t),
                   w = 0.5 - 0.5 * cos(2 * PI * i / (L - 1));
            s[i] = w * sin(ph);
            c[i] = w * cos(ph);
        }
    }
    double norm = 0;
    for (int i = 0; i < L; ++i) norm += s[i] * s[i];
    std::vector<float> env(N > L ? N - L : 0);
    for (long n = 0; n + L < N; ++n) {
        double a = 0, b = 0;
        const float *p = &x[n];
        for (int i = 0; i < L; ++i) {
            a += p[i] * s[i];
            b += p[i] * c[i];
        }
        env[n] = (float)(sqrt(a * a + b * b) / norm);
    }
    const long M = (long)env.size();
    if (M < 10 * slot) {
        printf("recording too short: need at least 10 s\n");
        return 1;
    }
    // slot phase: where in the 400 ms grid the arrivals fall
    std::vector<double> fold(slot, 0.0);
    for (long n = 0; n < M; ++n) fold[n % slot] += (double)env[n] * env[n];
    long p0 = (long)(std::max_element(fold.begin(), fold.end()) - fold.begin());
    const long pre = (long)(0.030 * rate), post = (long)(0.080 * rate);
    long first = p0 - pre;
    while (first < 0) first += slot;
    std::vector<long> start;
    for (long t = first; t + pre + post < M; t += slot) start.push_back(t);
    const int S = (int)start.size();
    std::vector<double> pk(S);
    std::vector<long> at(S);
    for (int m = 0; m < S; ++m) {
        long b = start[m];
        long best = b;
        for (long n = b; n < b + pre + post; ++n)
            if (env[n] > env[best]) best = n;
        pk[m] = env[best];
        at[m] = best;
    }
    if (getenv("VERBOSE")) {
        double mx = *std::max_element(pk.begin(), pk.end());
        printf("rate %u, slot phase %.1f ms, per-slot peak (dB re loudest) and position in window (ms):\n", rate,
               p0 * 1000.0 / rate);
        for (int m = 0; m < S; ++m)
            printf("%s%5.1f@%5.1f", (m % 8 == 0) ? "\n  " : "  ", dB(pk[m] / mx), (at[m] - start[m]) * 1000.0 / rate);
        printf("\n");
        double raw = 0, sq = 0;
        for (float v : x) {
            if (fabs(v) > raw) raw = fabs(v);
            sq += (double)v * v;
        }
        printf("raw peak %.1f dBFS rms %.1f dBFS\n", dB(raw), 10 * log10(sq / x.size() + 1e-30));
    }
    // which slot of every eight is the silent one
    int silent = 0;
    double low = 1e30;
    for (int c8 = 0; c8 < 8; ++c8) {
        double e = 0;
        int cnt = 0;
        for (int m = c8; m < S; m += 8) {
            e += pk[m];
            ++cnt;
        }
        if (cnt && e / cnt < low) {
            low = e / cnt;
            silent = c8;
        }
    }
    double floorLevel = low;
    struct Acc {
        double dt = 0, dt2 = 0, lv = 0;
        int n = 0;
        std::vector<double> prof;
    } acc[7];
    const long profPre = (long)(0.010 * rate), profPost = (long)(0.040 * rate);
    for (auto &a : acc) a.prof.assign(profPre + profPost, 0.0);
    int rounds = 0;
    for (int m0 = (silent + 1) % 8; m0 + 6 < S; m0 += 8) {
        // sub-sample peak by parabola
        auto fine = [&](int m) {
            long n = at[m];
            if (n <= 0 || n + 1 >= M) return (double)n;
            double a = env[n - 1], b = env[n], cc = env[n + 1], d = a - 2 * b + cc;
            return n + (fabs(d) > 1e-20 ? 0.5 * (a - cc) / d : 0.0);
        };
        double t0 = fine(m0);
        if (pk[m0] < 4 * floorLevel) continue;
        ++rounds;
        for (int k = 0; k < 7; ++k) {
            int m = m0 + k;
            double dt = (fine(m) - t0 - (double)k * slot) * 1000.0 / rate;
            acc[k].dt += dt;
            acc[k].dt2 += dt * dt;
            acc[k].lv += pk[m] / pk[m0];
            ++acc[k].n;
            for (long i = -profPre; i < profPost; ++i) {
                long n = at[m] + i;
                if (n >= 0 && n < M) acc[k].prof[i + profPre] += (double)env[n] * env[n];
            }
        }
    }
    if (!rounds) {
        printf("no clear test signal found (peak %.1f dB above the quiet slot). Is the Timing test playing, and loud "
               "enough?\n",
               dB(*std::max_element(pk.begin(), pk.end()) / (floorLevel + 1e-30)));
        return 1;
    }
    printf("%d rounds read. Signal stands %.0f dB above the room's noise.\n\n", rounds,
           dB((acc[0].lv / acc[0].n) * 1.0 * (pk[(silent + 1) % 8]) / (floorLevel + 1e-30)));
    printf("speaker           arrives (ms after front left)   spread    level (dB re front left)   other arrivals (ms "
           "after its main one, dB under it)\n");
    for (int k = 0; k < 7; ++k) {
        Acc &a = acc[k];
        double mean = a.dt / a.n, sd = sqrt(std::max(0.0, a.dt2 / a.n - mean * mean));
        printf("%-16s  %+8.2f                        %5.2f     %+6.1f                    ", kNames[k], mean, sd,
               dB(a.lv / a.n));
        double main = a.prof[profPre];
        int shown = 0;
        for (long i = 2; i + 2 < (long)a.prof.size() && shown < 4; ++i) {
            double v = a.prof[i];
            long off = i - profPre;
            if (labs(off) < (long)(0.0006 * rate)) continue;
            bool peak = v > a.prof[i - 1] && v >= a.prof[i + 1] && v > a.prof[i - 2] && v >= a.prof[i + 2];
            if (peak && v > main * 0.03) {
                printf("%+.1f ms %.0f dB   ", off * 1000.0 / rate, 10 * log10(v / main));
                ++shown;
            }
        }
        if (!shown) printf("none above -15 dB");
        printf("\n");
    }
    return 0;
}
