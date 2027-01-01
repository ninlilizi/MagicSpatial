// PERSONAL. This file corrects the repository owner's own speakers in the
// owner's own room. It is not part of the MagicSpatial plugin, is not built
// by MagicSpatial.sln, and is of no use on any other system: every figure in
// it was measured with a microphone at one seat. See ../README.md.
//
// One DLL with two faces:
//
//  1. A VST2 plugin for Equalizer APO, placed ahead of MagicSpatial in the
//     chain. It applies the bass voicing to everything that passes, and
//     carries the dials for all three corrections.
//  2. A MagicSpatial speaker correction module (core/SpeakerCorrectionApi.h).
//     MagicSpatial finds the DLL beside itself and passes its front left,
//     front right and centre feeds through it, which is the only place those
//     feeds can be reached one speaker at a time.
//
// Both faces must be the same loaded DLL, since the dials reach the module
// through this file's globals: keep it in MagicSpatial.dll's folder and point
// Equalizer APO at that copy.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commctrl.h>
#include <immintrin.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "core/Log.h"
#include "core/SpeakerCorrectionApi.h"
#include "vst/VstDefs.h"

#pragma comment(lib, "comctl32.lib")

namespace {

using MagicSpatial::LogMsg;

constexpr double kPi = 3.14159265358979323846;

// ---------------------------------------------------------------------------
// Front and centre lifts
// ---------------------------------------------------------------------------
//
// Front lift: the front speakers stand behind the monitors. Measured at the
// seat, one speaker at a time, both fronts read 4 to 7 dB under the surrounds
// from 1.3 to 2.5 kHz and fell away above 10 kHz, while the surrounds, which
// have a clear path, did neither; so the wash sounded brighter than the stage
// it extends. The peak returns most of the presence band and the shelf part
// of the top octave, each deliberately a little short of the measured gap.
//
// Centre lift: the centre stands close behind the main monitor. Measured
// against the two surrounds, which are the same model with a clear path:
// level with them from 3 to 8 kHz, about 4 dB under them at 2 to 2.5 kHz and
// 5 to 7 dB under above 12 kHz. The hollow is narrower than the fronts' and
// sits higher, so the peak is narrower too; the band either side of it reads
// at or above the surrounds and is left alone.
//
// Medium is the measured correction, as written below. The other choices
// scale both gains by kLiftScale, so Low is half of it and High half as much
// again. Dial encoding is choice / 3.
//
// A lift lands on samples that may already be at full scale, and MagicSpatial's
// output stage rounds off anything above 0.9. So the part a lift adds is held
// back, sample by sample, by whatever keeps the sum under kCeiling, and let
// back in over kGuardMs. What the speaker would have played without the lift
// is never turned down.

struct LiftSpec {
    float peakHz, peakQ, peakDb;
    float shelfHz, shelfDb;
};
constexpr LiftSpec kFrontLift  = {1750.0f, 1.4f, 4.0f, 12000.0f, 3.0f};
constexpr LiftSpec kCentreLift = {2250.0f, 2.5f, 4.0f, 12500.0f, 4.5f};

constexpr int   kLiftChoices = 4;
constexpr float kLiftScale[kLiftChoices] = {0.0f, 0.5f, 1.0f, 1.5f};
const char* const kLiftNames[kLiftChoices] = {"Off", "Low", "Medium", "High"};
constexpr float kCeiling = 0.9f;
constexpr float kGuardMs = 5.0f;

// The dials. Global, because they are set on the VST face and read on the
// module face, which MagicSpatial drives. Medium until a VST instance says
// otherwise.
std::atomic<float> g_paramFront{2.0f / 3.0f};
std::atomic<float> g_paramCentre{2.0f / 3.0f};

int LiftChoice(const std::atomic<float>& param) {
    const int idx = static_cast<int>(param.load(std::memory_order_relaxed) * 3.0f + 0.5f);
    return std::clamp(idx, 0, kLiftChoices - 1);
}

// Direct form II transposed, in single precision.
struct Biquad {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
    float z1 = 0.0f, z2 = 0.0f;
    float Tick(float x) {
        const float y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

// Peaking filter: gainDb at centreHz, unity well away from it. The state is
// left alone, so a change of gain does not click.
void DesignPeaking(Biquad& f, float centreHz, float q, float gainDb, float sampleRate) {
    const float A = std::pow(10.0f, gainDb / 40.0f);
    const float w0 = 2.0f * static_cast<float>(kPi) * centreHz / sampleRate;
    const float alpha = std::sin(w0) / (2.0f * q);
    const float a0 = 1.0f + alpha / A;
    f.b0 = (1.0f + alpha * A) / a0;
    f.b1 = (-2.0f * std::cos(w0)) / a0;
    f.b2 = (1.0f - alpha * A) / a0;
    f.a1 = f.b1;
    f.a2 = (1.0f - alpha / A) / a0;
}

// High shelf: gainDb well above cornerHz, half of it (in dB) at the corner,
// unity well below. Shelf slope of 1: the steepest that neither overshoots
// nor dips.
void DesignHighShelf(Biquad& f, float cornerHz, float gainDb, float sampleRate) {
    const float A = std::pow(10.0f, gainDb / 40.0f);
    const float w0 = 2.0f * static_cast<float>(kPi) * cornerHz / sampleRate;
    const float cosw0 = std::cos(w0);
    const float root = 2.0f * std::sqrt(A) * std::sin(w0) / 2.0f * std::sqrt(2.0f);
    const float a0 = (A + 1.0f) - (A - 1.0f) * cosw0 + root;
    f.b0 = A * ((A + 1.0f) + (A - 1.0f) * cosw0 + root) / a0;
    f.b1 = -2.0f * A * ((A - 1.0f) + (A + 1.0f) * cosw0) / a0;
    f.b2 = A * ((A + 1.0f) + (A - 1.0f) * cosw0 - root) / a0;
    f.a1 = 2.0f * ((A - 1.0f) - (A + 1.0f) * cosw0) / a0;
    f.a2 = ((A + 1.0f) - (A - 1.0f) * cosw0 - root) / a0;
}

struct Lift {
    Biquad peak, shelf;
    int   designed = -1;   // the choice the filters are designed for
    float guard = 1.0f;

    void Process(const LiftSpec& spec, int choice, float sampleRate, float* buf, uint32_t frames) {
        if (choice != designed) {
            const float scale = kLiftScale[choice];
            DesignPeaking(peak, spec.peakHz, spec.peakQ, spec.peakDb * scale, sampleRate);
            DesignHighShelf(shelf, spec.shelfHz, spec.shelfDb * scale, sampleRate);
            designed = choice;
        }
        const float recover = 1.0f - std::exp(-1.0f / (kGuardMs * 0.001f * sampleRate));
        for (uint32_t i = 0; i < frames; ++i) {
            const float x = buf[i];
            const float lifted = shelf.Tick(peak.Tick(x));
            if (choice == 0) continue;   // the filters still run, so switching on does not click
            const float add = lifted - x;
            guard += recover * (1.0f - guard);
            const float over = std::fabs(x + add * guard) - kCeiling;
            if (over > 0.0f && std::fabs(add) > 1e-9f) {
                // The most of the added part that fits under the ceiling, or
                // none of it where the signal is over the ceiling by itself.
                const float room = std::max(0.0f, kCeiling - std::fabs(x));
                guard = std::min(guard, room / std::fabs(add));
            }
            buf[i] = x + add * guard;
        }
    }
};

// The module's state for one MagicSpatial instance.
struct Correction {
    float sampleRate = 48000.0f;
    Lift  front[2];
    Lift  centre;
};

void* CorrectionCreate(float sampleRate) {
    auto* c = new Correction;
    c->sampleRate = sampleRate;
    return c;
}

void CorrectionProcess(void* instance, int32_t speaker, float* samples, uint32_t frames) {
    auto* c = static_cast<Correction*>(instance);
    switch (speaker) {
    case 0:
    case 1:
        c->front[speaker].Process(kFrontLift, LiftChoice(g_paramFront), c->sampleRate, samples, frames);
        break;
    case 2:
        c->centre.Process(kCentreLift, LiftChoice(g_paramCentre), c->sampleRate, samples, frames);
        break;
    default:
        break;
    }
}

void CorrectionDestroy(void* instance) {
    delete static_cast<Correction*>(instance);
}

const MagicSpatialSpeakerCorrection kCorrectionTable = {
    kSpeakerCorrectionVersion, CorrectionCreate, CorrectionProcess, CorrectionDestroy};

// ---------------------------------------------------------------------------
// Bass voicing
// ---------------------------------------------------------------------------
//
// Measured with the receiver's omnidirectional calibration microphone at the
// seat, with the receiver's subwoofer distance set to 0.3 m: the response is
// level within 1.5 dB above 180 Hz and the bass is neutral, but for a hollow
// of 6 to 8 dB from 105 to 120 Hz and a peak of 7 dB at 150 Hz. Neutral is
// leaner than the owner likes, so a shelf lifts the whole low end to taste,
// one peak fills the hollow and one cut takes the 150 Hz peak down. The
// preamp makes the headroom the shelf and the fill need, and stays in force
// when the voicing is switched off so that the level does not jump.
//
// These were Equalizer APO filters before they lived here:
//     Preamp: -7 dB
//     Filter: ON LS Fc 120 Hz Gain 5 dB
//     Filter: ON PK Fc 110 Hz Gain 4 dB Q 2.5
//     Filter: ON PK Fc 152 Hz Gain -5 dB Q 4
// and the designs below are Equalizer APO's own (its LS is a shelf of slope
// 0.9 centred on Fc), checked sample for sample against its output.

constexpr double kPreampDb = -7.0;
constexpr double kBassShelfHz = 120.0, kBassShelfDb = 5.0, kBassShelfSlope = 0.9;
constexpr double kBassFillHz = 110.0, kBassFillDb = 4.0, kBassFillQ = 2.5;
constexpr double kBassCutHz = 152.0, kBassCutDb = -5.0, kBassCutQ = 4.0;

// Double precision: at these frequencies a single-precision biquad's state
// carries audible rounding noise.
struct BiquadD {
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    double z1 = 0.0, z2 = 0.0;
    double Tick(double x) {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
    void Set(double nb0, double nb1, double nb2, double na0, double na1, double na2) {
        b0 = nb0 / na0; b1 = nb1 / na0; b2 = nb2 / na0;
        a1 = na1 / na0; a2 = na2 / na0;
    }
};

void DesignPeakingD(BiquadD& f, double centreHz, double q, double gainDb, double sampleRate) {
    const double A = std::pow(10.0, gainDb / 40.0);
    const double w0 = 2.0 * kPi * centreHz / sampleRate;
    const double alpha = std::sin(w0) / (2.0 * q);
    const double cs = std::cos(w0);
    f.Set(1.0 + alpha * A, -2.0 * cs, 1.0 - alpha * A,
          1.0 + alpha / A, -2.0 * cs, 1.0 - alpha / A);
}

void DesignLowShelfD(BiquadD& f, double centreHz, double slope, double gainDb, double sampleRate) {
    const double A = std::pow(10.0, gainDb / 40.0);
    const double w0 = 2.0 * kPi * centreHz / sampleRate;
    const double sn = std::sin(w0), cs = std::cos(w0);
    const double alpha = sn / 2.0 * std::sqrt((A + 1.0 / A) * (1.0 / slope - 1.0) + 2.0);
    const double beta = 2.0 * std::sqrt(A) * alpha;
    f.Set(A * ((A + 1.0) - (A - 1.0) * cs + beta),
          2.0 * A * ((A - 1.0) - (A + 1.0) * cs),
          A * ((A + 1.0) - (A - 1.0) * cs - beta),
          (A + 1.0) + (A - 1.0) * cs + beta,
          -2.0 * ((A - 1.0) + (A + 1.0) * cs),
          (A + 1.0) + (A - 1.0) * cs - beta);
}

struct BassVoicing {
    BiquadD shelf, fill, cut;
    void Design(double sampleRate) {
        DesignLowShelfD(shelf, kBassShelfHz, kBassShelfSlope, kBassShelfDb, sampleRate);
        DesignPeakingD(fill, kBassFillHz, kBassFillQ, kBassFillDb, sampleRate);
        DesignPeakingD(cut, kBassCutHz, kBassCutQ, kBassCutDb, sampleRate);
    }
    double Tick(double x) { return cut.Tick(fill.Tick(shelf.Tick(x))); }
};

// ---------------------------------------------------------------------------
// The VST face
// ---------------------------------------------------------------------------

enum Param { kParamFront = 0, kParamCentre = 1, kParamBass = 2, kNumParams = 3 };
constexpr int kNumChannels = 12;   // as MagicSpatial: every channel the host has passes through

enum EditorCtrlID {
    ID_FRONT_COMBO  = 2001,
    ID_CENTRE_COMBO = 2002,
    ID_BASS_COMBO   = 2003,
};

class OwnerCorrectionVst {
public:
    explicit OwnerCorrectionVst(audioMasterCallback host);

    VstIntPtr Dispatcher(VstInt32 opcode, VstInt32 index, VstIntPtr value, void* ptr, float opt);
    void ProcessReplacing(float** inputs, float** outputs, VstInt32 frames);
    void SetParameter(VstInt32 index, float value);
    float GetParameter(VstInt32 index) const;
    AEffect* GetAEffect() { return &m_effect; }

    bool BassOn() const { return m_paramBass >= 0.5f; }
    float m_paramBass = 1.0f;   // On

private:
    void OpenEditor(HWND parent);

    AEffect m_effect{};
    audioMasterCallback m_host;
    ERect m_editorRect{0, 0, 140, 370};   // top, left, bottom, right
    HWND  m_editorHwnd = nullptr;

    float m_sampleRate = 48000.0f;
    BassVoicing m_bass[kNumChannels];
    int m_loggedKey = -1;
};

LRESULT CALLBACK EditorWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* plugin = reinterpret_cast<OwnerCorrectionVst*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_COMMAND:
        if (plugin && HIWORD(wParam) == CBN_SELCHANGE) {
            // Written straight to the live values, with no audioMasterAutomate:
            // that makes Equalizer APO reload the whole chain, MagicSpatial
            // with it. The host reads the values back when its dialog closes.
            const int sel = static_cast<int>(
                SendMessageW(reinterpret_cast<HWND>(lParam), CB_GETCURSEL, 0, 0));
            switch (LOWORD(wParam)) {
            case ID_FRONT_COMBO:  g_paramFront.store(static_cast<float>(sel) / 3.0f); break;
            case ID_CENTRE_COMBO: g_paramCentre.store(static_cast<float>(sel) / 3.0f); break;
            case ID_BASS_COMBO:   plugin->m_paramBass = (sel == 0) ? 0.0f : 1.0f; break;
            }
        }
        return 0;

    case WM_CTLCOLORSTATIC: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetTextColor(hdc, RGB(220, 220, 220));
        SetBkColor(hdc, RGB(40, 40, 40));
        static HBRUSH bgBrush = CreateSolidBrush(RGB(40, 40, 40));
        return reinterpret_cast<LRESULT>(bgBrush);
    }

    case WM_ERASEBKGND: {
        RECT rc;
        GetClientRect(hwnd, &rc);
        HBRUSH bg = CreateSolidBrush(RGB(40, 40, 40));
        FillRect(reinterpret_cast<HDC>(wParam), &rc, bg);
        DeleteObject(bg);
        return 1;
    }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

VstIntPtr VSTCALLBACK DispatcherCallback(AEffect* effect, VstInt32 opcode, VstInt32 index,
                                         VstIntPtr value, void* ptr, float opt) {
    return static_cast<OwnerCorrectionVst*>(effect->object)->Dispatcher(opcode, index, value, ptr, opt);
}

void VSTCALLBACK ProcessReplacingCallback(AEffect* effect, float** inputs, float** outputs,
                                          VstInt32 frames) {
    static_cast<OwnerCorrectionVst*>(effect->object)->ProcessReplacing(inputs, outputs, frames);
}

void VSTCALLBACK SetParameterCallback(AEffect* effect, VstInt32 index, float value) {
    static_cast<OwnerCorrectionVst*>(effect->object)->SetParameter(index, value);
}

float VSTCALLBACK GetParameterCallback(AEffect* effect, VstInt32 index) {
    return static_cast<OwnerCorrectionVst*>(effect->object)->GetParameter(index);
}

// A host allocates at least the length plus a terminator for these strings,
// and Equalizer APO matches config entries to parameters by name, so the
// terminator must be there.
void CopyParamString(char* dst, const char* src) {
    std::strncpy(dst, src, kVstMaxParamStrLen);
    dst[kVstMaxParamStrLen] = '\0';
}

OwnerCorrectionVst::OwnerCorrectionVst(audioMasterCallback host) : m_host(host) {
    m_effect.magic            = kEffectMagic;
    m_effect.dispatcher       = DispatcherCallback;
    m_effect.processReplacing = ProcessReplacingCallback;
    m_effect.setParameter     = SetParameterCallback;
    m_effect.getParameter     = GetParameterCallback;
    m_effect.numPrograms      = 1;
    m_effect.numParams        = kNumParams;
    m_effect.numInputs        = kNumChannels;
    m_effect.numOutputs       = kNumChannels;
    m_effect.flags            = effFlagsCanReplacing | effFlagsHasEditor;
    m_effect.uniqueID         = 'OwSC';
    m_effect.version          = 1;
    m_effect.object           = this;
    for (auto& b : m_bass) b.Design(m_sampleRate);
}

void OwnerCorrectionVst::SetParameter(VstInt32 index, float value) {
    value = std::clamp(value, 0.0f, 1.0f);
    switch (index) {
    case kParamFront:  g_paramFront.store(value); break;
    case kParamCentre: g_paramCentre.store(value); break;
    case kParamBass:   m_paramBass = value; break;
    }
}

float OwnerCorrectionVst::GetParameter(VstInt32 index) const {
    switch (index) {
    case kParamFront:  return g_paramFront.load();
    case kParamCentre: return g_paramCentre.load();
    case kParamBass:   return m_paramBass;
    default:           return 0.0f;
    }
}

void OwnerCorrectionVst::ProcessReplacing(float** inputs, float** outputs, VstInt32 frames) {
    if (frames <= 0) return;
    // Flush-to-zero and denormals-are-zero, as MagicSpatial sets them: a
    // filter state decaying through the subnormal range stalls the thread.
    _mm_setcsr(_mm_getcsr() | 0x8040u);

    const int key = LiftChoice(g_paramFront) | (LiftChoice(g_paramCentre) << 4) | ((BassOn() ? 1 : 0) << 8);
    if (key != m_loggedKey) {
        m_loggedKey = key;
        LogMsg("owner speaker correction: FrontEQ=%s CentreEQ=%s BassEQ=%s\n",
               kLiftNames[LiftChoice(g_paramFront)], kLiftNames[LiftChoice(g_paramCentre)],
               BassOn() ? "On" : "Off");
    }

    const bool bassOn = BassOn();
    const double preamp = std::pow(10.0, kPreampDb / 20.0);
    for (int ch = 0; ch < kNumChannels; ++ch) {
        const float* in = inputs[ch];
        float* out = outputs[ch];
        if (!in || !out) continue;
        BassVoicing& bass = m_bass[ch];
        for (VstInt32 i = 0; i < frames; ++i) {
            const double x = std::isfinite(in[i]) ? static_cast<double>(in[i]) : 0.0;
            const double voiced = bass.Tick(x);   // always run, so switching on does not click
            out[i] = static_cast<float>((bassOn ? voiced : x) * preamp);
        }
    }
}

void OwnerCorrectionVst::OpenEditor(HWND parent) {
    static bool classRegistered = false;
    if (!classRegistered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = EditorWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"OwnerSpeakerCorrectionEditor";
        RegisterClassW(&wc);
        classRegistered = true;
    }

    const int w = m_editorRect.right - m_editorRect.left;
    const int h = m_editorRect.bottom - m_editorRect.top;
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    HWND hwnd = CreateWindowExW(0, L"OwnerSpeakerCorrectionEditor", L"", WS_CHILD | WS_VISIBLE,
                                0, 0, w, h, parent, nullptr, hInst, nullptr);
    m_editorHwnd = hwnd;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));

    const int labelW = 80, ctrlX = 90, ctrlW = w - ctrlX - 10;
    int y = 10;
    CreateWindowW(L"STATIC", L"Speaker correction (this room only)", WS_CHILD | WS_VISIBLE | SS_LEFT,
                  10, y, w - 20, 20, hwnd, nullptr, hInst, nullptr);
    y += 30;

    auto addCombo = [&](const wchar_t* label, int id, const char* const* names, int count, int sel) {
        CreateWindowW(L"STATIC", label, WS_CHILD | WS_VISIBLE | SS_LEFT,
                      10, y + 2, labelW, 20, hwnd, nullptr, hInst, nullptr);
        HWND combo = CreateWindowW(L"COMBOBOX", L"",
                                   WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                                   ctrlX, y, ctrlW, 140, hwnd,
                                   reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInst, nullptr);
        for (int i = 0; i < count; ++i) {
            wchar_t txt[16];
            swprintf(txt, 16, L"%hs", names[i]);
            SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(txt));
        }
        SendMessageW(combo, CB_SETCURSEL, sel, 0);
        y += 30;
    };
    static const char* const kOffOn[2] = {"Off", "On"};
    addCombo(L"Front lift:", ID_FRONT_COMBO, kLiftNames, kLiftChoices, LiftChoice(g_paramFront));
    addCombo(L"Centre lift:", ID_CENTRE_COMBO, kLiftNames, kLiftChoices, LiftChoice(g_paramCentre));
    addCombo(L"Bass voicing:", ID_BASS_COMBO, kOffOn, 2, BassOn() ? 1 : 0);
}

VstIntPtr OwnerCorrectionVst::Dispatcher(VstInt32 opcode, VstInt32 index, VstIntPtr /*value*/,
                                         void* ptr, float opt) {
    switch (opcode) {
    case effOpen:
        LogMsg("owner speaker correction: effOpen\n");
        return 0;

    case effClose:
        delete this;
        return 0;

    case effSetSampleRate:
        if (opt > 0.0f && opt != m_sampleRate) {
            m_sampleRate = opt;
            for (auto& b : m_bass) b.Design(m_sampleRate);
        }
        return 0;

    case effEditGetRect:
        if (ptr) *reinterpret_cast<ERect**>(ptr) = &m_editorRect;
        return 1;

    case effEditOpen:
        if (!ptr) return 0;
        OpenEditor(static_cast<HWND>(ptr));
        return 1;

    case effEditClose:
        if (m_editorHwnd) {
            DestroyWindow(m_editorHwnd);
            m_editorHwnd = nullptr;
        }
        return 0;

    case effGetEffectName:
        if (ptr) std::strncpy(static_cast<char*>(ptr), "Owner Speaker Correction", kVstMaxEffectNameLen);
        return 1;

    case effGetVendorString:
        if (ptr) std::strncpy(static_cast<char*>(ptr), "Personal", kVstMaxVendorStrLen);
        return 1;

    case effGetProductString:
        if (ptr) std::strncpy(static_cast<char*>(ptr), "Owner Speaker Correction", kVstMaxProductStrLen);
        return 1;

    case effGetVendorVersion:
        return 1000;

    case effGetParamName:
        if (ptr) {
            char* buf = static_cast<char*>(ptr);
            switch (index) {
            case kParamFront:  CopyParamString(buf, "FrontEQ"); break;
            case kParamCentre: CopyParamString(buf, "CentreEQ"); break;
            case kParamBass:   CopyParamString(buf, "BassEQ"); break;
            }
        }
        return 0;

    case effGetParamLabel:
        if (ptr) static_cast<char*>(ptr)[0] = '\0';
        return 0;

    case effGetParamDisplay:
        if (ptr) {
            char* buf = static_cast<char*>(ptr);
            switch (index) {
            case kParamFront:  CopyParamString(buf, kLiftNames[LiftChoice(g_paramFront)]); break;
            case kParamCentre: CopyParamString(buf, kLiftNames[LiftChoice(g_paramCentre)]); break;
            case kParamBass:   CopyParamString(buf, BassOn() ? "On" : "Off"); break;
            }
        }
        return 0;

    default:
        return 0;
    }
}

} // namespace

extern "C" {

// The VST face.
__declspec(dllexport) AEffect* VSTPluginMain(audioMasterCallback audioMaster) {
    if (!audioMaster) return nullptr;
    if (audioMaster(nullptr, audioMasterVersion, 0, 0, nullptr, 0.0f) < 2) return nullptr;
    return (new OwnerCorrectionVst(audioMaster))->GetAEffect();
}

// The MagicSpatial module face (kSpeakerCorrectionEntry).
__declspec(dllexport) const MagicSpatialSpeakerCorrection* MagicSpatialGetSpeakerCorrection(void) {
    return &kCorrectionTable;
}

} // extern "C"
