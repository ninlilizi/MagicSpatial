// bands.exe <music.wav> [seconds] [<param index> <value> ...] : runs the real plugin on a stereo WAV with no
// audio device and reports, per third-octave band, the power it sends to each group of speakers against plain
// stereo, then each feed's peak. With the environment variable PEAKS set it instead reports where each feed
// goes over the output stage's soft knee and what that costs. NOSHAPE drops the bar chart.
#include "vst/MagicSpatialVst.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <vector>
using namespace MagicSpatial;
static const double PI = 3.14159265358979323846;
static const int kBlock = 480, kRate = 48000;
static std::vector<float> g_obj[SpatialObjectWriter::OBJ_COUNT];
static std::vector<float> g_keep[8];
void BenchCapture(int slot, const float *data, uint32_t frames) {
    g_obj[slot].assign(data, data + frames);
}

static void fft(std::vector<std::complex<double>> &a) {
    size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        double ang = -2 * PI / len;
        std::complex<double> wl(cos(ang), sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<double> w(1);
            for (size_t j = 0; j < len / 2; ++j) {
                auto u = a[i + j], v = a[i + j + len / 2] * w;
                a[i + j] = u + v;
                a[i + j + len / 2] = u - v;
                w *= wl;
            }
        }
    }
}
struct Welch {
    static const size_t N = 8192;
    std::vector<float> buf;
    std::vector<double> psd = std::vector<double>(N / 2, 0.0);
    long frames = 0;
    void push(const float *x, size_t n) {
        buf.insert(buf.end(), x, x + n);
        while (buf.size() >= N) {
            std::vector<std::complex<double>> a(N);
            for (size_t i = 0; i < N; ++i) a[i] = buf[i] * (0.5 - 0.5 * cos(2 * PI * i / N));
            fft(a);
            for (size_t i = 0; i < N / 2; ++i) psd[i] += std::norm(a[i]);
            ++frames;
            buf.erase(buf.begin(), buf.begin() + N / 2);
        }
    }
};
static const int NB = 26;
static double centre(int b) {
    return 50.0 * pow(2.0, b / 3.0);
}
static std::vector<double> bands(const Welch &w) {
    std::vector<double> out(NB, 0.0);
    for (int b = 0; b < NB; ++b) {
        double lo = centre(b) / pow(2.0, 1.0 / 6), hi = centre(b) * pow(2.0, 1.0 / 6);
        size_t i0 = (size_t)ceil(lo * Welch::N / kRate), i1 = (size_t)floor(hi * Welch::N / kRate);
        if (i1 >= Welch::N / 2) i1 = Welch::N / 2 - 1;
        if (i0 > i1) i0 = i1;
        double e = 0;
        for (size_t i = i0; i <= i1; ++i) e += w.psd[i];
        out[b] = e / std::max(1L, w.frames);
    }
    return out;
}
static double dB(double r) {
    return 10 * log10(r + 1e-30);
}
static VstIntPtr VSTCALLBACK host(AEffect *, VstInt32, VstInt32, VstIntPtr, void *, float) {
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        printf("usage: bands <music.wav> [seconds] [<param index> <value> ...]\n");
        return 2;
    }
    FILE *f = fopen(argv[1], "rb");
    if (!f) {
        printf("cannot open %s\n", argv[1]);
        return 1;
    }
    // minimal RIFF reader: PCM 16/24-bit or float32, stereo
    uint8_t hd[12];
    fread(hd, 1, 12, f);
    uint16_t tag = 0, ch = 0, bits = 0;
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
            memcpy(&tag, &b[0], 2);
            memcpy(&ch, &b[2], 2);
            memcpy(&rate, &b[4], 4);
            memcpy(&bits, &b[14], 2);
            if (tag == 0xFFFE && len >= 26) memcpy(&tag, &b[24], 2);
            if (len & 1) fseek(f, 1, SEEK_CUR);
        } else if (!memcmp(ck, "data", 4)) {
            dataLen = len;
            dataPos = ftell(f);
            break;
        } else
            fseek(f, len + (len & 1), SEEK_CUR);
    }
    if (!dataPos || ch != 2) {
        printf("need a stereo PCM WAV (found %u channels)\n", ch);
        return 1;
    }
    const int bps = bits / 8;
    size_t frames = dataLen / (bps * ch);
    double maxSec = argc > 2 ? atof(argv[2]) : 1e9;
    if (frames > (size_t)(maxSec * rate)) frames = (size_t)(maxSec * rate);
    std::vector<uint8_t> raw(frames * bps * ch);
    fseek(f, dataPos, SEEK_SET);
    frames = fread(raw.data(), bps * ch, frames, f);
    fclose(f);
    std::vector<float> inL(frames), inR(frames);
    for (size_t i = 0; i < frames; ++i)
        for (int c = 0; c < 2; ++c) {
            const uint8_t *p = &raw[(i * 2 + c) * bps];
            float v = 0;
            if (tag == 3 && bits == 32)
                memcpy(&v, p, 4);
            else if (bits == 16) {
                int16_t s;
                memcpy(&s, p, 2);
                v = s / 32768.0f;
            } else if (bits == 24) {
                int32_t s = p[0] | (p[1] << 8) | ((int8_t)p[2] << 16);
                v = s / 8388608.0f;
            } else if (bits == 32) {
                int32_t s;
                memcpy(&s, p, 4);
                v = s / 2147483648.0f;
            }
            (c ? inR : inL)[i] = v;
        }
    printf("%s\n%.1f s, %u Hz, %u-bit\n", argv[1], frames / (double)rate, rate, bits);
    // to 48 kHz, where the plugin runs on the owner's endpoint (windowed-sinc, 32 taps a side)
    std::vector<float> L, R;
    if (rate == (uint32_t)kRate) {
        L = inL;
        R = inR;
    } else {
        const double ratio = (double)rate / kRate, cut = std::min(1.0, (double)kRate / rate) * 0.97;
        size_t n = (size_t)(frames / ratio);
        L.resize(n);
        R.resize(n);
        const int H = 32;
        for (size_t i = 0; i < n; ++i) {
            double t = i * ratio;
            long c0 = (long)floor(t);
            double al = 0, ar = 0, ws = 0;
            for (long k = c0 - H + 1; k <= c0 + H; ++k) {
                if (k < 0 || k >= (long)frames) continue;
                double x = (t - k) * cut;
                double s = fabs(x) < 1e-9 ? 1.0 : sin(PI * x) / (PI * x);
                double u = (t - k) / H;
                double w = fabs(u) < 1 ? 0.5 + 0.5 * cos(PI * u) : 0;
                double g = s * w * cut;
                al += g * inL[k];
                ar += g * inR[k];
                ws += g;
            }
            L[i] = (float)al;
            R[i] = (float)ar;
            (void)ws;
        }
    }
    const size_t n = L.size() / kBlock * kBlock;

    MagicSpatialVst plug(host);
    plug.Dispatcher(effSetSampleRate, 0, 0, nullptr, (float)kRate);
    plug.Dispatcher(effSetBlockSize, 0, kBlock, nullptr, 0);
    plug.Dispatcher(effMainsChanged, 0, 1, nullptr, 0);
    for (int a = 3; a + 1 < argc; a += 2)
        plug.SetParameter(atoi(argv[a]), (float)atof(argv[a + 1])); // optional: <index> <value> pairs
    std::vector<float> inBuf[12], outBuf[12];
    float *ins[12];
    float *outs[12];
    for (int c = 0; c < 12; ++c) {
        inBuf[c].assign(kBlock, 0.0f);
        outBuf[c].assign(kBlock, 0.0f);
        ins[c] = inBuf[c].data();
        outs[c] = outBuf[c].data();
    }
    enum { FL, FR, CE, RL, RR, HL, HR, SUB, NSPK };
    const char *spk[NSPK] = {"front L", "front R", "centre", "rear L", "rear R", "height L", "height R", "sub bed"};
    double pkv[NSPK] = {0};
    long pko[NSPK] = {0}, pkn = 0;
    Welch w[NSPK], wIn[2];
    std::vector<float> tmp(kBlock);
    const size_t lat = 1024; // the plugin's delay, so both are measured over the same music
    for (size_t pos = 0; pos + kBlock <= n; pos += kBlock) {
        memcpy(ins[0], &L[pos], kBlock * 4);
        memcpy(ins[1], &R[pos], kBlock * 4);
        for (auto &o : g_obj) o.assign(kBlock, 0.0f);
        plug.ProcessReplacing(ins, outs, kBlock);
        if (pos < (size_t)kRate * 3) continue; // let the plugin's slow followers settle
        auto sum2 = [&](int a, int b) {
            for (int i = 0; i < kBlock; ++i) tmp[i] = g_obj[a][i] + g_obj[b][i];
            return tmp.data();
        };
        using W = SpatialObjectWriter;
        w[FL].push(g_obj[W::OBJ_LEFT].data(), kBlock);
        w[FR].push(g_obj[W::OBJ_RIGHT].data(), kBlock);
        w[CE].push(g_obj[W::OBJ_VOCAL].data(), kBlock);
        w[RL].push(sum2(W::OBJ_SIDE_LEFT, W::OBJ_BACK_LEFT), kBlock);
        w[RR].push(sum2(W::OBJ_SIDE_RIGHT, W::OBJ_BACK_RIGHT), kBlock); // one rear pair carries both on a 5.1.2 rig
        w[HL].push(sum2(W::OBJ_TOP_FRONT_L, W::OBJ_TOP_BACK_L), kBlock);
        w[HR].push(sum2(W::OBJ_TOP_FRONT_R, W::OBJ_TOP_BACK_R), kBlock);
        w[SUB].push(g_obj[W::OBJ_SUBBASS].data(), kBlock);
        {
            const float *src[NSPK] = {g_obj[W::OBJ_LEFT].data(),
                                      g_obj[W::OBJ_RIGHT].data(),
                                      g_obj[W::OBJ_VOCAL].data(),
                                      nullptr,
                                      nullptr,
                                      nullptr,
                                      nullptr,
                                      g_obj[W::OBJ_SUBBASS].data()};
            for (int i = 0; i < kBlock; ++i) {
                double v[NSPK];
                for (int q = 0; q < NSPK; ++q) v[q] = src[q] ? src[q][i] : 0.0;
                v[RL] = g_obj[W::OBJ_SIDE_LEFT][i] + g_obj[W::OBJ_BACK_LEFT][i];
                v[RR] = g_obj[W::OBJ_SIDE_RIGHT][i] + g_obj[W::OBJ_BACK_RIGHT][i];
                v[HL] = g_obj[W::OBJ_TOP_FRONT_L][i] + g_obj[W::OBJ_TOP_BACK_L][i];
                v[HR] = g_obj[W::OBJ_TOP_FRONT_R][i] + g_obj[W::OBJ_TOP_BACK_R][i];
                for (int q = 0; q < NSPK; ++q) g_keep[q].push_back((float)v[q]);
                for (int q = 0; q < NSPK; ++q) {
                    double a = fabs(v[q]);
                    if (a > pkv[q]) pkv[q] = a;
                    if (a > 0.9) ++pko[q];
                }
                ++pkn;
            }
        }
        if (pos >= lat) {
            wIn[0].push(&L[pos - lat], kBlock);
            wIn[1].push(&R[pos - lat], kBlock);
        }
    }
    if (getenv("PEAKS")) {
        printf("\nWhere each feed goes over 0.90, what the output stage's rounding then does to it, and what the overs "
               "are made of.\n");
        for (int q = 0; q < NSPK; ++q) {
            const std::vector<float> &x = g_keep[q];
            const size_t N = x.size();
            if (!N) continue;
            // below-200 Hz part, filtered forward and backward so it lines up in time with the whole
            std::vector<double> lo(N);
            {
                const double a = exp(-2 * PI * 200.0 / kRate);
                double s1 = 0, s2 = 0;
                for (size_t i = 0; i < N; ++i) {
                    s1 = a * s1 + (1 - a) * x[i];
                    s2 = a * s2 + (1 - a) * s1;
                    lo[i] = s2;
                }
                s1 = s2 = 0;
                for (size_t i = N; i-- > 0;) {
                    s1 = a * s1 + (1 - a) * lo[i];
                    s2 = a * s2 + (1 - a) * s1;
                    lo[i] = s2;
                }
            }
            double e = 0, de = 0, pk = 0, loShare = 0;
            size_t over = 0, events = 0, last = 0;
            bool any = false;
            std::vector<double> when;
            for (size_t i = 0; i < N; ++i) {
                double v = x[i], a = fabs(v);
                e += v * v;
                if (a > pk) pk = a;
                if (a > 0.9) {
                    double o = a - 0.9, c = 0.9 + 0.1 * o / (o + 0.1);
                    de += (a - c) * (a - c);
                    ++over;
                    loShare += fabs(lo[i]) / a;
                    if (!any || i - last > (size_t)(0.05 * kRate)) {
                        ++events;
                        when.push_back(i / (double)kRate + 3.0);
                    }
                    last = i;
                    any = true;
                }
            }
            printf("  %-8s peak %.2f, level %.1f dB RMS, crest %.1f dB; over 0.90 for %.1f ms in all, in %zu separate "
                   "moments; rounding error %.1f dB under the feed's own level; bass below 200 Hz makes up %.0f%% of "
                   "the overs\n",
                   spk[q], pk, 10 * log10(e / N + 1e-30), 20 * log10(pk / sqrt(e / N + 1e-30)), 1000.0 * over / kRate,
                   events, over ? 10 * log10(e / (de + 1e-30)) : 999.0, over ? 100 * loShare / over : 0.0);
            if (events) {
                printf("            at (s into the track):");
                for (size_t k = 0; k < when.size() && k < 14; ++k) printf(" %.1f", when[k]);
                if (when.size() > 14) printf(" ...");
                printf("\n");
            }
        }
        return 0;
    }
    std::vector<double> b[NSPK], bi0 = bands(wIn[0]), bi1 = bands(wIn[1]);
    for (int s = 0; s < NSPK; ++s) b[s] = bands(w[s]);
    printf("\nPower sent to the speakers, dB relative to plain stereo (both fronts) in the same band.\n");
    printf("   band      TOTAL   fronts  centre   rears  heights   sub bed\n");
    double tb = 0, tt = 0, tg[5] = {0, 0, 0, 0, 0};
    for (int k = 0; k < NB; ++k) {
        double by = bi0[k] + bi1[k];
        double g[5] = {b[FL][k] + b[FR][k], b[CE][k], b[RL][k] + b[RR][k], b[HL][k] + b[HR][k], b[SUB][k]};
        double tot = g[0] + g[1] + g[2] + g[3] + g[4];
        double fc = centre(k);
        if (fc >= 1000)
            printf("%5.1f kHz", fc / 1000);
        else
            printf("%5.0f Hz ", fc);
        printf("   %+5.1f   %+5.1f   %+5.1f   %+5.1f   %+5.1f   %+6.1f\n", dB(tot / by), dB(g[0] / by), dB(g[1] / by),
               dB(g[2] / by), dB(g[3] / by), dB(g[4] / by));
        tb += by;
        tt += tot;
        for (int i = 0; i < 5; ++i) tg[i] += g[i];
    }
    printf(" whole      %+5.1f   %+5.1f   %+5.1f   %+5.1f   %+5.1f   %+6.1f\n", dB(tt / tb), dB(tg[0] / tb),
           dB(tg[1] / tb), dB(tg[2] / tb), dB(tg[3] / tb), dB(tg[4] / tb));
    printf("PEAKS (rounding starts above 0.90):");
    for (int sp2 = 0; sp2 < NSPK; ++sp2)
        printf(" %s %.2f/%.3f%%", spk[sp2], pkv[sp2], 100.0 * pko[sp2] / std::max(1L, pkn));
    printf("\n");
    if (getenv("NOSHAPE")) return 0;
    printf("\nTOTAL, as a shape. Each # is half a decibel.\n");
    for (int k = 0; k < NB; ++k) {
        double by = bi0[k] + bi1[k],
               tot = b[FL][k] + b[FR][k] + b[CE][k] + b[RL][k] + b[RR][k] + b[HL][k] + b[HR][k] + b[SUB][k];
        double d = dB(tot / by), fc = centre(k);
        if (fc >= 1000)
            printf("%5.1f kHz ", fc / 1000);
        else
            printf("%5.0f Hz  ", fc);
        int m = (int)lround(d * 2);
        m = std::max(-24, std::min(24, m));
        char line[64];
        memset(line, ' ', 49);
        line[49] = 0;
        line[24] = '|';
        if (m > 0)
            for (int i = 1; i <= m; ++i) line[24 + i] = '#';
        else
            for (int i = 1; i <= -m; ++i) line[24 - i] = '#';
        printf("%s %+5.1f\n", line, d);
    }
    return 0;
}
