// record.exe <seconds> <out.wav> [play|bass|tone|sweep] : records the default Windows recording device to a mono float
// WAV. With a third argument it also plays a test signal on the default playback device, so nothing else is needed
// to make the sound:
//   play  stereo test sweeps in 400 ms slots: centred, left, right, antiphase, then four silent. Record 24 s.
//   bass  steady centred tones at 30, 40, 50, 80 and 160 Hz, 4 s each, after 3 s of quiet. Record 25 s.
//   tone  6 s of quiet, then 20 s each of centred, wide and mixed pink noise; the same noise every run. Record 71 s.
//   sweep 3 s of quiet, a marker chirp, then a 24 s sweep from 12 to 700 Hz, centred, for bassresp.exe. Record 31 s.
//         sweepl and sweepr play it on the left or the right channel alone.
//   wideN 3 s of quiet, a marker chirp, then a 20 s sweep from 20 Hz to 20 kHz on output channel N alone (0 front
//         left, 1 front right, 2 centre, 4 surround left, 5 surround right), for wideresp.exe. Record 27 s.
//         wide0s and wide1s play it as a stereo source, so it goes through the upmix.
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <endpointvolume.h>
#include <functiondiscoverykeys_devpkey.h>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <vector>
#include "basssweep.h"
static const GUID kFloat = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
int main(int argc, char **argv) {
    if (argc < 3) {
        printf("usage: record <seconds> <out.wav> [play|bass|tone|sweep|sweepl|sweepr|wideN]\n");
        return 2;
    }
    const bool play = argc > 3;
    const bool tone = play && strcmp(argv[3], "tone") == 0;
    const bool bass =
        play && strcmp(argv[3], "bass") ==
                    0; // steady centred tones at 30, 40, 50, 80 and 160 Hz, 4 s each, after 3 s of quiet. Record 25 s.
    const bool sweep = play && strncmp(argv[3], "sweep", 5) == 0;
    const char sweepSide = sweep ? argv[3][5] : 0; // 0 both, 'l' or 'r'
    const bool wide = play && strncmp(argv[3], "wide", 4) == 0;
    const int wideCh = wide ? atoi(argv[3] + 4) : -1;
    const bool wideUpmix = wide && argv[3][strlen(argv[3]) - 1] == 's'; // "wide0s": no hold, through the upmix
    const double seconds = atof(argv[1]);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IMMDeviceEnumerator *en = nullptr;
    IMMDevice *dev = nullptr;
    IAudioClient *ac = nullptr;
    IAudioCaptureClient *cc = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                (void **)&en))) {
        printf("no enumerator\n");
        return 1;
    }
    if (FAILED(en->GetDefaultAudioEndpoint(eCapture, eConsole, &dev))) {
        printf("no default recording device\n");
        return 1;
    }
    IPropertyStore *ps = nullptr;
    if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &ps))) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(ps->GetValue(PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR)
            printf("recording device: %ls\n", v.pwszVal);
        PropVariantClear(&v);
        ps->Release();
    }
    if (FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void **)&ac))) {
        printf("activate failed\n");
        return 1;
    }
    // Ask for the unprocessed signal, so that the driver's noise suppression, gating and automatic gain stay out
    // of the measurement. Devices that cannot provide it refuse, and the recording goes on as before.
    IAudioClient2 *ac2 = nullptr;
    if (SUCCEEDED(ac->QueryInterface(__uuidof(IAudioClient2), (void **)&ac2))) {
        AudioClientProperties props = {};
        props.cbSize = sizeof props;
        props.eCategory = AudioCategory_Other;
        props.Options = AUDCLNT_STREAMOPTIONS_RAW;
        printf("unprocessed capture: %s\n", SUCCEEDED(ac2->SetClientProperties(&props)) ? "yes" : "not offered");
        ac2->Release();
    }
    IAudioEndpointVolume *ev = nullptr;
    if (SUCCEEDED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, (void **)&ev))) {
        float db = 0, lo = 0, hi = 0, step = 0;
        BOOL muted = FALSE;
        ev->GetMasterVolumeLevel(&db);
        ev->GetVolumeRange(&lo, &hi, &step);
        ev->GetMute(&muted);
        printf("recording level: %+.1f dB in a range of %+.1f to %+.1f dB%s\n", db, lo, hi, muted ? ", MUTED" : "");
        ev->Release();
    }
    WAVEFORMATEX *wf = nullptr;
    ac->GetMixFormat(&wf);
    bool isFloat =
        wf->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
        (wf->wFormatTag == WAVE_FORMAT_EXTENSIBLE && IsEqualGUID(((WAVEFORMATEXTENSIBLE *)wf)->SubFormat, kFloat));
    const int ch = wf->nChannels, bits = wf->wBitsPerSample, rate = wf->nSamplesPerSec;
    printf("format: %d Hz, %d channel(s), %d-bit %s\n", rate, ch, bits, isFloat ? "float" : "integer");
    HRESULT hr = ac->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 10000000, 0, wf, nullptr);
    if (FAILED(hr)) {
        printf("initialize failed 0x%08lx\n", hr);
        return 1;
    }
    ac->GetService(__uuidof(IAudioCaptureClient), (void **)&cc);
    std::vector<float> mono;
    mono.reserve((size_t)(seconds * rate) + rate);
    // --- optional playback of the test sweeps ---
    IMMDevice *rdev = nullptr;
    IAudioClient *rc = nullptr;
    IAudioRenderClient *rr = nullptr;
    WAVEFORMATEX *rf = nullptr;
    UINT32 rbuf = 0;
    bool rFloat = true;
    long long rpos = 0;
    if (play) {
        if (FAILED(en->GetDefaultAudioEndpoint(eRender, eConsole, &rdev))) {
            printf("no default playback device\n");
            return 1;
        }
        IPropertyStore *p2 = nullptr;
        if (SUCCEEDED(rdev->OpenPropertyStore(STGM_READ, &p2))) {
            PROPVARIANT v;
            PropVariantInit(&v);
            if (SUCCEEDED(p2->GetValue(PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR)
                printf("playing %s on: %ls\n", tone ? "tone-test noise" : sweep ? "the bass sweep" : "test sweeps", v.pwszVal);
            PropVariantClear(&v);
            p2->Release();
        }
        if (FAILED(rdev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void **)&rc))) {
            printf("playback activate failed\n");
            return 1;
        }
        rc->GetMixFormat(&rf);
        rFloat =
            rf->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
            (rf->wFormatTag == WAVE_FORMAT_EXTENSIBLE && IsEqualGUID(((WAVEFORMATEXTENSIBLE *)rf)->SubFormat, kFloat));
        printf("playback format: %lu Hz, %d channel(s), %d-bit %s\n", rf->nSamplesPerSec, rf->nChannels,
               rf->wBitsPerSample, rFloat ? "float" : "integer");
        if (!rFloat && rf->wBitsPerSample != 16) {
            printf("unsupported playback format\n");
            return 1;
        }
        HRESULT h2 = rc->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 2000000, 0, rf, nullptr);
        if (FAILED(h2)) {
            printf("playback initialize failed 0x%08lx\n", h2);
            return 1;
        }
        rc->GetBufferSize(&rbuf);
        rc->GetService(__uuidof(IAudioRenderClient), (void **)&rr);
    }
    // Pink noise sources for the tone test: fixed seeds, so every run plays the same thing.
    struct Pink {
        uint32_t st;
        double b0 = 0, b1 = 0, b2 = 0;
        double next() {
            st ^= st << 13;
            st ^= st >> 17;
            st ^= st << 5;
            double w = (double)(int32_t)st / 2147483648.0;
            b0 = 0.99765 * b0 + w * 0.0990460;
            b1 = 0.96300 * b1 + w * 0.2965164;
            b2 = 0.57000 * b2 + w * 1.0526913;
            return (b0 + b1 + b2 + w * 0.1848) * 0.09;
        }
    };
    Pink pc{0x1234567u}, pl{0x89abcdeu}, pr{0x2468aceu};
    auto feed = [&]() {
        if (!play) return;
        UINT32 pad = 0;
        rc->GetCurrentPadding(&pad);
        UINT32 n = rbuf - pad;
        if (!n) return;
        BYTE *d = nullptr;
        if (FAILED(rr->GetBuffer(n, &d))) return;
        const double PI = 3.14159265358979323846;
        const long long R = rf->nSamplesPerSec, slotLen = (long long)(0.4 * R), L = (long long)(0.020 * R);
        const double k = 7500.0 / 0.020;
        for (UINT32 i = 0; i < n; ++i, ++rpos) {
            double l = 0, r = 0, one = 0, hold = 0;
            long long pos = rpos - R; // one second of lead-in
            if (wide) {
                const double t = (double)rpos / R - basssweep::kQuiet;
                one = basssweep::marker(t) + basssweep::kWideLevel * basssweep::wideSweep(t - basssweep::kSweepAt);
                hold = wideUpmix ? 0.0 : basssweep::bedHold(t);
            } else if (sweep) {
                const double t = (double)rpos / R - basssweep::kQuiet;
                const double v = basssweep::marker(t) + basssweep::kLevel * basssweep::sweep(t - basssweep::kSweepAt);
                l = sweepSide == 'r' ? 0 : v;
                r = sweepSide == 'l' ? 0 : v;
            } else if (bass) {
                pos -= 2 * R;
                const long long segLen = 4 * R;
                static const double fr[5] = {30, 40, 50, 80, 160};
                if (pos >= 0 && pos < 5 * segLen) {
                    const int seg = (int)(pos / segLen);
                    const long long into = pos % segLen;
                    const long long fd = R / 10;
                    double fade = into < fd              ? (double)into / fd
                                  : (segLen - into) < fd ? (double)(segLen - into) / fd
                                                         : 1.0;
                    l = r = 0.1 * fade * sin(2 * PI * fr[seg] * (double)into / R);
                }
            } else if (tone) {
                const long long lead = 5 * R, segLen = 20 * R;
                pos -= lead; // six seconds of quiet first, to measure the room
                if (pos >= 0 && pos < 3 * segLen) {
                    const int seg = (int)(pos / segLen);
                    const long long into = pos % segLen;
                    double c = pc.next(), a = pl.next(), b = pr.next();
                    double fade = into < R / 20              ? (double)into / (R / 20)
                                  : (segLen - into) < R / 20 ? (double)(segLen - into) / (R / 20)
                                                             : 1.0;
                    if (seg == 0) {
                        l = r = c;
                    } else if (seg == 1) {
                        l = a;
                        r = b;
                    } else {
                        l = 0.8 * c + 0.45 * a;
                        r = 0.8 * c + 0.45 * b;
                    }
                    l *= fade;
                    r *= fade;
                }
            } else if (pos >= 0) {
                long long sl = (pos / slotLen) % 8, off = pos % slotLen;
                if (sl <= 3 && off < L) {
                    double t = (double)off / R, v = 0.25 * (0.5 - 0.5 * cos(2 * PI * off / (double)(L - 1))) *
                                                    sin(2 * PI * (500 * t + 0.5 * k * t * t));
                    l = (sl == 0 || sl == 1 || sl == 3) ? v : 0;
                    r = (sl == 0 || sl == 2) ? v : (sl == 3 ? -v : 0);
                }
            }
            for (int c = 0; c < rf->nChannels; ++c) {
                double v = c == 0 ? l : c == 1 ? r : 0.0;
                if (c == wideCh) v += one;
                if (c == 4 || c == 5) v += hold;
                BYTE *p = d + (size_t)i * rf->nBlockAlign + (size_t)c * (rf->wBitsPerSample / 8);
                if (rFloat) {
                    float fv = (float)v;
                    memcpy(p, &fv, 4);
                } else {
                    int16_t iv = (int16_t)lrint(v * 32767);
                    memcpy(p, &iv, 2);
                }
            }
        }
        rr->ReleaseBuffer(n, 0);
    };
    if (play) {
        feed();
        rc->Start();
    }
    ac->Start();
    const size_t want = (size_t)(seconds * rate);
    while (mono.size() < want) {
        Sleep(10);
        feed();
        UINT32 pkt = 0;
        while (SUCCEEDED(cc->GetNextPacketSize(&pkt)) && pkt > 0) {
            BYTE *data;
            UINT32 frames;
            DWORD flags;
            if (FAILED(cc->GetBuffer(&data, &frames, &flags, nullptr, nullptr))) break;
            for (UINT32 f = 0; f < frames; ++f) {
                double s = 0;
                if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT))
                    for (int c = 0; c < ch; ++c) {
                        const BYTE *p = data + (size_t)f * wf->nBlockAlign + (size_t)c * (bits / 8);
                        if (isFloat) {
                            float v;
                            memcpy(&v, p, 4);
                            s += v;
                        } else if (bits == 16) {
                            int16_t v;
                            memcpy(&v, p, 2);
                            s += v / 32768.0;
                        } else if (bits == 24) {
                            int32_t v = (p[0] | (p[1] << 8) | ((int8_t)p[2] << 16));
                            s += v / 8388608.0;
                        } else if (bits == 32) {
                            int32_t v;
                            memcpy(&v, p, 4);
                            s += v / 2147483648.0;
                        }
                    }
                mono.push_back((float)(s / ch));
            }
            cc->ReleaseBuffer(frames);
        }
    }
    ac->Stop();
    if (play) rc->Stop();
    double peak = 0, sq = 0;
    for (float v : mono) {
        if (fabs(v) > peak) peak = fabs(v);
        sq += (double)v * v;
    }
    printf("captured %.1f s, peak %.1f dBFS, rms %.1f dBFS\n", mono.size() / (double)rate, 20 * log10(peak + 1e-12),
           10 * log10(sq / mono.size() + 1e-20));
    FILE *f = fopen(argv[2], "wb");
    if (!f) {
        printf("cannot write %s\n", argv[2]);
        return 1;
    }
    uint32_t dataBytes = (uint32_t)(mono.size() * 4), riff = 36 + dataBytes, fmtLen = 16, r = rate, byteRate = rate * 4;
    uint16_t tag = 3, c1 = 1, align = 4, b32 = 32;
    fwrite("RIFF", 1, 4, f);
    fwrite(&riff, 4, 1, f);
    fwrite("WAVEfmt ", 1, 8, f);
    fwrite(&fmtLen, 4, 1, f);
    fwrite(&tag, 2, 1, f);
    fwrite(&c1, 2, 1, f);
    fwrite(&r, 4, 1, f);
    fwrite(&byteRate, 4, 1, f);
    fwrite(&align, 2, 1, f);
    fwrite(&b32, 2, 1, f);
    fwrite("data", 1, 4, f);
    fwrite(&dataBytes, 4, 1, f);
    fwrite(mono.data(), 4, mono.size(), f);
    fclose(f);
    printf("wrote %s\n", argv[2]);
    return 0;
}
