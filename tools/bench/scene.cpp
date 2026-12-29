// scene.exe [music.wav [<param index> <value> ...]] : audit of what the real plugin sends each speaker group.
// Part 1 (always): a synthetic mix whose ingredients are known - a centred voice, centred drum hits, a plucked lead
// panned left, and unrelated left/right reverberation - so each ingredient can be traced into every speaker feed. Part
// 2 (if a WAV is given): the real track - level of each group, how much the heights are ducked, and peak levels.
// Index and value pairs after the WAV set plugin parameters for both parts, for example 13 0.6667 for RearLead = 2 ms.
#include "vst/MagicSpatialVst.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <random>
#include <utility>
#include <vector>
using namespace MagicSpatial;
static const double PI = 3.14159265358979323846;
static const int kBlock = 480, kRate = 48000, kLat = 1024;
typedef std::vector<float> V;
typedef std::complex<double> C;
static V g_obj[SpatialObjectWriter::OBJ_COUNT];
static std::vector<std::pair<int, float>> g_params;
void BenchCapture(int slot, const float *d, uint32_t n) {
    g_obj[slot].assign(d, d + n);
}
static VstIntPtr VSTCALLBACK host(AEffect *, VstInt32, VstInt32, VstIntPtr, void *, float) {
    return 0;
}
static void fft(std::vector<C> &a) {
    size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        double ang = -2 * PI / len;
        C wl(cos(ang), sin(ang));
        for (size_t i = 0; i < n; i += len) {
            C w(1);
            for (size_t j = 0; j < len / 2; ++j) {
                C u = a[i + j], v = a[i + j + len / 2] * w;
                a[i + j] = u + v;
                a[i + j + len / 2] = u - v;
                w *= wl;
            }
        }
    }
}
static double dB(double r) {
    return 10 * log10(r + 1e-30);
}
enum { FL, FR, CE, RL, RR, HL, HR, SUB, NSPK };
// run the plugin; returns the eight physical feeds, time-aligned with the (delayed) input
static std::vector<V> render(const V &L, const V &R) {
    MagicSpatialVst plug(host);
    plug.Dispatcher(effSetSampleRate, 0, 0, nullptr, (float)kRate);
    plug.Dispatcher(effSetBlockSize, 0, kBlock, nullptr, 0);
    plug.Dispatcher(effMainsChanged, 0, 1, nullptr, 0);
    for (auto &pv : g_params) plug.SetParameter(pv.first, pv.second);
    V ib[12], ob[12];
    float *ins[12];
    float *outs[12];
    for (int c = 0; c < 12; ++c) {
        ib[c].assign(kBlock, 0.0f);
        ob[c].assign(kBlock, 0.0f);
        ins[c] = ib[c].data();
        outs[c] = ob[c].data();
    }
    size_t n = L.size() / kBlock * kBlock;
    std::vector<V> out(NSPK, V(n, 0.0f));
    using W = SpatialObjectWriter;
    for (size_t pos = 0; pos + kBlock <= n; pos += kBlock) {
        memcpy(ins[0], &L[pos], kBlock * 4);
        memcpy(ins[1], &R[pos], kBlock * 4);
        for (auto &o : g_obj) o.assign(kBlock, 0.0f);
        plug.ProcessReplacing(ins, outs, kBlock);
        for (int i = 0; i < kBlock; ++i) {
            size_t p = pos + i;
            if (p < (size_t)kLat) continue;
            size_t q = p - kLat; // undo the plugin's delay
            out[FL][q] = g_obj[W::OBJ_LEFT][i];
            out[FR][q] = g_obj[W::OBJ_RIGHT][i];
            out[CE][q] = g_obj[W::OBJ_VOCAL][i];
            out[RL][q] = g_obj[W::OBJ_SIDE_LEFT][i] + g_obj[W::OBJ_BACK_LEFT][i];
            out[RR][q] = g_obj[W::OBJ_SIDE_RIGHT][i] + g_obj[W::OBJ_BACK_RIGHT][i];
            out[HL][q] = g_obj[W::OBJ_TOP_FRONT_L][i] + g_obj[W::OBJ_TOP_BACK_L][i];
            out[HR][q] = g_obj[W::OBJ_TOP_FRONT_R][i] + g_obj[W::OBJ_TOP_BACK_R][i];
            out[SUB][q] = g_obj[W::OBJ_SUBBASS][i];
        }
    }
    return out;
}
// power of `x` that is coherent with reference `r` (any filtering of r counts), 200 Hz - 8 kHz, over frames chosen by
// `use`
template <class F> static double coherentPower(const V &x, const V &r, size_t N, F use) {
    std::vector<C> sxr(N / 2, 0.0);
    std::vector<double> srr(N / 2, 0.0);
    long cnt = 0;
    for (size_t s = 3 * kRate; s + N <= x.size(); s += N / 2) {
        if (!use(s, N)) continue;
        std::vector<C> a(N), b(N);
        for (size_t i = 0; i < N; ++i) {
            double w = 0.5 - 0.5 * cos(2 * PI * i / N);
            a[i] = x[s + i] * w;
            b[i] = r[s + i] * w;
        }
        fft(a);
        fft(b);
        for (size_t i = 0; i < N / 2; ++i) {
            sxr[i] += a[i] * std::conj(b[i]);
            srr[i] += std::norm(b[i]);
        }
        ++cnt;
    }
    if (!cnt) return 0;
    double e = 0;
    for (size_t i = (size_t)(200.0 * N / kRate); i < (size_t)(8000.0 * N / kRate); ++i)
        e += std::norm(sxr[i]) / (srr[i] + 1e-30);
    return e / cnt;
}
static double power(const V &x, size_t from) {
    double e = 0;
    for (size_t i = from; i < x.size(); ++i) e += (double)x[i] * x[i];
    return e / std::max<size_t>(1, x.size() - from);
}

int main(int argc, char **argv) {
    for (int a = 2; a + 1 < argc; a += 2) g_params.push_back({atoi(argv[a]), (float)atof(argv[a + 1])});
    // ---------------- Part 1: synthetic mix with known ingredients ----------------
    const size_t n = (size_t)kRate * 45;
    std::mt19937 rng(17);
    std::normal_distribution<float> nd(0, 1);
    V voice(n, 0), hits(n, 0), lead(n, 0), bedL(n), bedR(n);
    std::vector<size_t> pluckAt;
    {
        double ph[10] = {0};
        for (size_t i = 0; i < n; ++i) {
            double t = (double)i / kRate,
                   f0 = 180 * (1 + 0.012 * sin(2 * PI * 5.3 * t)) * (fmod(t, 4.0) < 2 ? 1.0 : 1.26),
                   amp = 0.5 + 0.5 * sin(2 * PI * 0.4 * t);
            double s = 0;
            for (int h = 1; h <= 10; ++h) {
                ph[h - 1] += 2 * PI * f0 * h / kRate;
                s += sin(ph[h - 1]) / h;
            }
            voice[i] = (float)(0.10 * amp * s);
        }
    }
    for (size_t t = kRate / 2; t + 6000 < n; t += kRate / 2)
        for (int k = 0; k < 6000; ++k) hits[t + k] += 0.30f * nd(rng) * std::exp(-k / 400.0f);
    {
        const double notes[5] = {330, 392, 440, 523, 587};
        int j = 0;
        for (size_t t = (size_t)(0.11 * kRate); t + kRate / 2 < n; t += (size_t)(0.37 * kRate), ++j) {
            pluckAt.push_back(t);
            double f = notes[j % 5];
            for (int k = 0; k < kRate / 2; ++k) {
                double env = std::min(1.0, k / 48.0) * exp(-k / (0.12 * kRate)), s = 0;
                for (int h = 1; h <= 8; ++h) s += sin(2 * PI * f * h * k / kRate + h) / h;
                lead[t + k] += (float)(0.16 * env * s);
            }
        }
    }
    {
        float zl = 0, zr = 0;
        for (size_t i = 0; i < n; ++i) {
            zl += 0.25f * (nd(rng) - zl);
            zr += 0.25f * (nd(rng) - zr);
            bedL[i] = 0.035f * zl;
            bedR[i] = 0.035f * zr;
        }
    }
    V L(n), R(n);
    for (size_t i = 0; i < n; ++i) {
        L[i] = voice[i] + hits[i] + 0.9f * lead[i] + bedL[i];
        R[i] = voice[i] + hits[i] + 0.35f * lead[i] + bedR[i];
    }
    std::vector<V> o = render(L, R);
    auto all = [](size_t, size_t) { return true; };
    struct Ref {
        const char *name;
        const V *r;
    } refs[4] = {{"centred voice", &voice},
                 {"centred drum hits", &hits},
                 {"lead panned left", &lead},
                 {"reverb (left part)", &bedL}};
    printf("PART 1 - synthetic mix. Where each ingredient goes: dB relative to that ingredient's level in the two "
           "fronts.\n");
    printf("   ingredient            centre   rear L   rear R   height L  height R\n");
    for (auto &rf : refs) {
        double fr = coherentPower(o[FL], *rf.r, 4096, all) + coherentPower(o[FR], *rf.r, 4096, all);
        printf("   %-20s", rf.name);
        for (int s : {CE, RL, RR, HL, HR}) printf("  %+6.1f ", dB(coherentPower(o[s], *rf.r, 4096, all) / fr));
        printf("\n");
    }
    // attack vs sustain of the lead in rears and heights (short frames placed by the pluck times)
    auto inWindow = [&](double a, double b) {
        return [&, a, b](size_t s, size_t N) {
            size_t mid = s + N / 2;
            for (size_t p : pluckAt) {
                if (mid >= p + (size_t)(a * kRate) && mid < p + (size_t)(b * kRate)) return true;
            }
            return false;
        };
    };
    printf("\n   the panned lead, attack (first 25 ms) against sustain (60-250 ms), dB re its level in the fronts in "
           "the same window:\n");
    for (int pass = 0; pass < 2; ++pass) {
        auto use = pass ? inWindow(0.060, 0.250) : inWindow(-0.004, 0.025);
        double fr = coherentPower(o[FL], lead, 1024, use) + coherentPower(o[FR], lead, 1024, use);
        printf("   %-9s rears %+6.1f   heights %+6.1f\n", pass ? "sustain:" : "attack:",
               dB((coherentPower(o[RL], lead, 1024, use) + coherentPower(o[RR], lead, 1024, use)) / fr),
               dB((coherentPower(o[HL], lead, 1024, use) + coherentPower(o[HR], lead, 1024, use)) / fr));
    }
    {
        double by = power(L, 3 * kRate) + power(R, 3 * kRate);
        printf(
            "\n   whole mix, power re plain stereo: fronts %+.1f  centre %+.1f  rears %+.1f  heights %+.1f  total "
            "%+.1f dB\n",
            dB((power(o[FL], 3 * kRate) + power(o[FR], 3 * kRate)) / by), dB(power(o[CE], 3 * kRate) / by),
            dB((power(o[RL], 3 * kRate) + power(o[RR], 3 * kRate)) / by),
            dB((power(o[HL], 3 * kRate) + power(o[HR], 3 * kRate)) / by),
            dB((power(o[FL], 3 * kRate) + power(o[FR], 3 * kRate) + power(o[CE], 3 * kRate) + power(o[RL], 3 * kRate) +
                power(o[RR], 3 * kRate) + power(o[HL], 3 * kRate) + power(o[HR], 3 * kRate)) /
               by));
    }
    if (argc < 2) return 0;
    // ---------------- Part 2: the real track ----------------
    FILE *f = fopen(argv[1], "rb");
    if (!f) {
        printf("cannot open %s\n", argv[1]);
        return 1;
    }
    uint8_t hd[12];
    fread(hd, 1, 12, f);
    uint16_t ch = 0, bits = 0;
    uint32_t rate = 0, dataLen = 0;
    long dataPos = 0;
    for (;;) {
        uint8_t ck[8];
        if (fread(ck, 1, 8, f) != 8) break;
        uint32_t len;
        memcpy(&len, ck + 4, 4);
        if (!memcmp(ck, "fmt ", 4)) {
            std::vector<uint8_t> b(len);
            fread(b.data(), 1, len, f);
            memcpy(&ch, &b[2], 2);
            memcpy(&rate, &b[4], 4);
            memcpy(&bits, &b[14], 2);
        } else if (!memcmp(ck, "data", 4)) {
            dataLen = len;
            dataPos = ftell(f);
            break;
        } else
            fseek(f, len + (len & 1), SEEK_CUR);
    }
    if (ch != 2 || bits != 16) {
        printf("part 2 needs a 16-bit stereo WAV\n");
        return 1;
    }
    size_t frames = dataLen / 4;
    std::vector<int16_t> raw(frames * 2);
    fseek(f, dataPos, SEEK_SET);
    frames = fread(raw.data(), 4, frames, f);
    fclose(f);
    const double ratio = (double)rate / kRate;
    size_t m = (size_t)(frames / ratio);
    V ML(m), MR(m); // linear interpolation is enough for level statistics
    for (size_t i = 0; i < m; ++i) {
        double t = i * ratio;
        size_t k = (size_t)t;
        double fr = t - k;
        if (k + 1 >= frames) break;
        ML[i] = (float)((raw[2 * k] * (1 - fr) + raw[2 * k + 2] * fr) / 32768.0);
        MR[i] = (float)((raw[2 * k + 1] * (1 - fr) + raw[2 * k + 3] * fr) / 32768.0);
    }
    std::vector<V> t = render(ML, MR);
    const size_t from = 3 * kRate;
    double by = power(ML, from) + power(MR, from);
    printf("\nPART 2 - the real track (%.0f s)\n   power re plain stereo: fronts %+.1f  centre %+.1f  rears %+.1f  "
           "heights %+.1f dB\n",
           m / (double)kRate, dB((power(t[FL], from) + power(t[FR], from)) / by), dB(power(t[CE], from) / by),
           dB((power(t[RL], from) + power(t[RR], from)) / by), dB((power(t[HL], from) + power(t[HR], from)) / by));
    // short-term level of heights against rears: 20 ms frames, to see how far the heights dip
    {
        std::vector<double> diff;
        const size_t W = 960;
        for (size_t s = from; s + W <= m; s += W) {
            double h = 0, r = 0;
            for (size_t i = s; i < s + W; ++i) {
                h += (double)t[HL][i] * t[HL][i] + (double)t[HR][i] * t[HR][i];
                r += (double)t[RL][i] * t[RL][i] + (double)t[RR][i] * t[RR][i];
            }
            if (r > 1e-9) diff.push_back(dB(h / r));
        }
        std::sort(diff.begin(), diff.end());
        auto q = [&](double p) { return diff[(size_t)(p * (diff.size() - 1))]; };
        printf("   heights against rears over 20 ms slices, dB: lowest tenth %+.1f, median %+.1f, highest tenth %+.1f  "
               "(spread %.1f dB)\n",
               q(0.1), q(0.5), q(0.9), q(0.9) - q(0.1));
    }
    {
        const size_t W = 4800;
        auto spread = [&](int a, int c) {
            std::vector<double> d;
            for (size_t s = from; s + W <= m; s += W) {
                double x = 0, y = 0;
                for (size_t i = s; i < s + W; ++i) {
                    x += (double)t[a][i] * t[a][i];
                    y += (double)t[c][i] * t[c][i];
                }
                if (x > 1e-8 && y > 1e-8) d.push_back(dB(x / y));
            }
            std::sort(d.begin(), d.end());
            return d[(size_t)(0.9 * (d.size() - 1))] - d[(size_t)(0.1 * (d.size() - 1))];
        };
        printf("   left against right level over 100 ms slices, spread between lowest and highest tenth: fronts %.1f "
               "dB  rears %.1f dB  heights %.1f dB\n",
               spread(FL, FR), spread(RL, RR), spread(HL, HR));
    }
    { // the same in the 400 Hz - 4 kHz range only, where panning is heard, and whether the rears and heights lean the
      // way the fronts do
        auto bp = [&](int ch) {
            std::vector<float> o(m);
            double h1 = 0, h2 = 0, l1 = 0, l2 = 0, x1 = 0, y1 = 0;
            const double ah = exp(-2 * 3.14159265 * 400.0 / kRate), al = exp(-2 * 3.14159265 * 4000.0 / kRate);
            for (size_t i = 0; i < m; ++i) {
                double x = t[ch][i];
                h1 = ah * h1 + (1 - ah) * x;
                double a = x - h1;
                h2 = ah * h2 + (1 - ah) * a;
                a -= h2;
                l1 = al * l1 + (1 - al) * a;
                l2 = al * l2 + (1 - al) * l1;
                o[i] = (float)l2;
            }
            return o;
        };
        const size_t W = 4800;
        auto series = [&](int a, int c) {
            auto A = bp(a), C = bp(c);
            std::vector<double> d;
            for (size_t s = from; s + W <= m; s += W) {
                double x = 1e-9, y = 1e-9;
                for (size_t i = s; i < s + W; ++i) {
                    x += (double)A[i] * A[i];
                    y += (double)C[i] * C[i];
                }
                d.push_back(dB(x / y));
            }
            return d;
        };
        auto sp = [&](std::vector<double> d) {
            std::sort(d.begin(), d.end());
            return d[(size_t)(0.9 * (d.size() - 1))] - d[(size_t)(0.1 * (d.size() - 1))];
        };
        auto cor = [&](const std::vector<double> &a, const std::vector<double> &c) {
            double ma = 0, mc = 0;
            for (size_t i = 0; i < a.size(); ++i) {
                ma += a[i];
                mc += c[i];
            }
            ma /= a.size();
            mc /= a.size();
            double sab = 0, saa = 0, scc = 0;
            for (size_t i = 0; i < a.size(); ++i) {
                sab += (a[i] - ma) * (c[i] - mc);
                saa += (a[i] - ma) * (a[i] - ma);
                scc += (c[i] - mc) * (c[i] - mc);
            }
            return sab / sqrt(saa * scc + 1e-12);
        };
        auto f = series(FL, FR), r = series(RL, RR), h = series(HL, HR);
        printf("   400 Hz-4 kHz, left against right over 100 ms slices: spread fronts %.1f dB  rears %.1f dB  heights "
               "%.1f dB;  agreement with the fronts' lean (1 = follows, 0 = unrelated): rears %.2f  heights %.2f\n",
               sp(f), sp(r), sp(h), cor(f, r), cor(f, h));
    }
    { // how alike two feeds are, per octave. Cross-spectra averaged over the whole track (Hann frames, half overlap).
      // "sum" is the plain correlation of the two feeds in the band: +1 the same signal, 0 unrelated, -1 inverted; it
      // is what two equidistant speakers do at a point midway between them. "tie" is the coherence: 1 when one feed
      // is any fixed filtering of the other (a phase chain or a delay does not lower it), 0 when they are unrelated.
        const size_t N = 4096;
        const int used[6] = {FL, FR, RL, RR, HL, HR};
        struct Pair {
            const char *name;
            int a, b;
            std::vector<C> sxy;
        } pairs[5] = {{"front L/R", FL, FR, {}},
                      {"rear L/R", RL, RR, {}},
                      {"height L/R", HL, HR, {}},
                      {"rear L/front L", RL, FL, {}},
                      {"rear R/front R", RR, FR, {}}};
        for (auto &p : pairs) p.sxy.assign(N / 2, 0.0);
        std::vector<std::vector<double>> sxx(NSPK, std::vector<double>(N / 2, 0.0));
        std::vector<std::vector<C>> X(NSPK, std::vector<C>(N));
        std::vector<double> win(N);
        for (size_t i = 0; i < N; ++i) win[i] = 0.5 - 0.5 * cos(2 * PI * i / N);
        for (size_t s = from; s + N <= m; s += N / 2) {
            for (int c : used) {
                for (size_t i = 0; i < N; ++i) X[c][i] = t[c][s + i] * win[i];
                fft(X[c]);
                for (size_t i = 0; i < N / 2; ++i) sxx[c][i] += std::norm(X[c][i]);
            }
            for (auto &p : pairs)
                for (size_t i = 0; i < N / 2; ++i) p.sxy[i] += X[p.a][i] * std::conj(X[p.b][i]);
        }
        printf("   likeness of two feeds per octave: sum = correlation (+1 same signal, 0 unrelated, -1 inverted), tie = "
               "coherence (1 = one is a fixed filtering of the other)\n");
        printf("   %-13s", "octave");
        for (auto &p : pairs) printf("  %-15s", p.name);
        printf("\n   %-13s", "");
        for (int k = 0; k < 5; ++k) printf("  %-15s", "  sum    tie");
        printf("\n");
        const double edges[8] = {125, 250, 500, 1000, 2000, 4000, 8000, 16000};
        for (int b = 0; b < 7; ++b) {
            size_t lo = (size_t)(edges[b] * N / kRate), hi = (size_t)(edges[b + 1] * N / kRate);
            char label[32];
            if (edges[b] < 1000)
                snprintf(label, sizeof label, "%.0f-%.0f Hz", edges[b], edges[b + 1]);
            else
                snprintf(label, sizeof label, "%.0f-%.0f kHz", edges[b] / 1000, edges[b + 1] / 1000);
            printf("   %-13s", label);
            for (auto &p : pairs) {
                double re = 0, cross = 0, pa = 0, pb = 0, papb = 0;
                for (size_t i = lo; i < hi; ++i) {
                    re += p.sxy[i].real();
                    cross += std::norm(p.sxy[i]);
                    pa += sxx[p.a][i];
                    pb += sxx[p.b][i];
                    papb += sxx[p.a][i] * sxx[p.b][i];
                }
                printf("  %+5.2f  %5.2f  ", re / sqrt(pa * pb + 1e-30), sqrt(cross / (papb + 1e-30)));
            }
            printf("\n");
        }
    }
    printf("   peak level per feed (the output stage starts to round off above 0.90):");
    const char *nm[NSPK] = {"front L", "front R", "centre", "rear L", "rear R", "height L", "height R", "sub"};
    for (int s = 0; s < NSPK; ++s) {
        double pk = 0;
        size_t over = 0;
        for (size_t i = from; i < m; ++i) {
            double a = fabs(t[s][i]);
            if (a > pk) pk = a;
            if (a > 0.9) ++over;
        }
        printf("  %s %.2f (%.3f%% over)", nm[s], pk, 100.0 * over / (m - from));
    }
    printf("\n");
    return 0;
}
