// basscmp.exe <a.wav> <b.wav> : level of each tone of "record.exe 25 x.wav bass" in two recordings, and b minus a.
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <vector>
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
static double level(const std::vector<float> &x, double rate, double hz, double t0,
                    double t1) { // amplitude of the hz component, dB
    size_t a = (size_t)(t0 * rate), b = (size_t)(t1 * rate);
    if (b > x.size()) b = x.size();
    if (a >= b) return -200;
    double re = 0, im = 0, w = 0;
    for (size_t i = a; i < b; ++i) {
        double h = 0.5 - 0.5 * cos(2 * 3.14159265358979 * (i - a) / (double)(b - a));
        double ph = 2 * 3.14159265358979 * hz * i / rate;
        re += h * x[i] * cos(ph);
        im += h * x[i] * sin(ph);
        w += h;
    }
    return 20 * log10(2 * sqrt(re * re + im * im) / w + 1e-12);
}
int main(int argc, char **argv) {
    if (argc < 3) {
        printf("usage: basscmp <a.wav> <b.wav>\n");
        return 2;
    }
    std::vector<float> a, b;
    double ra, rb;
    if (!load(argv[1], a, ra) || !load(argv[2], b, rb)) return 1;
    const double fr[5] = {30, 40, 50, 80, 160};
    printf("   tone      A: level (above room)    B: level (above room)    B minus A\n");
    for (int s = 0; s < 5; ++s) {
        const double t0 = 3.0 + 4.0 * s + 0.8, t1 = t0 + 2.6; // the middle of each tone, clear of any start-up lag
        double la = level(a, ra, fr[s], t0, t1), lb = level(b, rb, fr[s], t0, t1), na = level(a, ra, fr[s], 0.2, 2.6),
               nb = level(b, rb, fr[s], 0.2, 2.6);
        printf("  %4.0f Hz    %7.1f dB (%+5.1f)        %7.1f dB (%+5.1f)        %+6.1f dB\n", fr[s], la, la - na, lb,
               lb - nb, lb - la);
    }
    return 0;
}
