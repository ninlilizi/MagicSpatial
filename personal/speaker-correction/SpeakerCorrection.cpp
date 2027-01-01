// PERSONAL. This file corrects the repository owner's own speakers in the
// owner's own room. It is not part of the MagicSpatial plugin, is not built
// by MagicSpatial.sln, and is of no use on any other system: every figure in
// it was measured with a microphone at one seat. See ../README.md.
//
// One DLL with two faces:
//
//  1. A VST2 plugin for Equalizer APO, placed ahead of MagicSpatial in the
//     chain. It applies the bass voicing to everything that passes, and
//     carries the dials for everything.
//  2. A MagicSpatial speaker correction module (core/SpeakerCorrectionApi.h).
//     MagicSpatial finds the DLL beside itself and passes every speaker feed
//     but the subwoofer's through it, which is the only place those feeds
//     can be reached one speaker at a time.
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
// Filters
// ---------------------------------------------------------------------------

// Direct form II transposed, in double precision: at bass frequencies a
// single-precision biquad's state carries audible rounding noise.
struct Biquad {
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    double z1 = 0.0, z2 = 0.0;
    double Tick(double x) {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
    // The state is left alone, so a change of gain does not click.
    void Set(double nb0, double nb1, double nb2, double na0, double na1, double na2) {
        b0 = nb0 / na0; b1 = nb1 / na0; b2 = nb2 / na0;
        a1 = na1 / na0; a2 = na2 / na0;
    }
};

// Peaking filter: gainDb at centreHz, unity well away from it.
void DesignPeaking(Biquad& f, double centreHz, double q, double gainDb, double sampleRate) {
    const double A = std::pow(10.0, gainDb / 40.0);
    const double w0 = 2.0 * kPi * centreHz / sampleRate;
    const double alpha = std::sin(w0) / (2.0 * q);
    const double cs = std::cos(w0);
    f.Set(1.0 + alpha * A, -2.0 * cs, 1.0 - alpha * A,
          1.0 + alpha / A, -2.0 * cs, 1.0 - alpha / A);
}

// Low shelf of the given slope centred on centreHz, as Equalizer APO's LS.
void DesignLowShelf(Biquad& f, double centreHz, double slope, double gainDb, double sampleRate) {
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

// High shelf: gainDb well above cornerHz, half of it (in dB) at the corner,
// unity well below. Slope 1, the steepest that neither overshoots nor dips.
void DesignHighShelf(Biquad& f, double cornerHz, double gainDb, double sampleRate) {
    const double A = std::pow(10.0, gainDb / 40.0);
    const double w0 = 2.0 * kPi * cornerHz / sampleRate;
    const double cs = std::cos(w0);
    const double beta = std::sqrt(2.0 * A) * std::sin(w0);
    f.Set(A * ((A + 1.0) + (A - 1.0) * cs + beta),
          -2.0 * A * ((A - 1.0) + (A + 1.0) * cs),
          A * ((A + 1.0) + (A - 1.0) * cs - beta),
          (A + 1.0) - (A - 1.0) * cs + beta,
          2.0 * ((A - 1.0) - (A + 1.0) * cs),
          (A + 1.0) - (A - 1.0) * cs - beta);
}

// ---------------------------------------------------------------------------
// The speaker profile
// ---------------------------------------------------------------------------
//
// Measured on 2027-01-01 with the receiver's calibration microphone: a 20 Hz
// to 20 kHz sweep through each of the seven speakers alone, two takes at each
// of three microphone positions (the seat, and a hand's width either side of
// it), with the receiver's own room equaliser running, as it always is. The
// takes repeat within half a decibel. The three positions differ by as much
// as 5 dB in single third-octave bands, which is reflections moving with the
// microphone, so the profile is designed from their mean and only corrects
// what is broad and what the positions agree on. If the receiver's
// calibration is ever run again, or its equaliser switched off, all of this
// has to be measured again.
//
// The target is the tone of the two surrounds, which have a clear path to the
// seat, drawn as a smooth line: level to 1.6 kHz, then falling gently to
// -6.5 dB at 16 kHz. Each speaker is brought towards it from its own
// crossover upwards (fronts 80 Hz, centre and surrounds 160 Hz, heights
// 120 Hz); below that its sound comes from the subwoofer.
//
// What the measurements showed, and what each filter is for:
//
//   Front left and right stand behind the monitors. Both ring at 160 Hz
//   (left 9.6 dB over its own mid level, right 6.4), are hollow between 1.3
//   and 2.5 kHz at slightly different frequencies, and fall to -14 dB at
//   16 kHz. The 160 Hz cut here replaces one that used to be applied to
//   everything: the centre and the surrounds never had that peak.
//   Centre, close behind the main monitor: 5 dB hollow at 2 to 2.5 kHz,
//   5 dB proud at 1.3 kHz, -13 to -16 dB above 12 kHz.
//   Surround left: 3 dB hollow at 400 to 500 Hz, 3.5 dB proud at 1 kHz,
//   and the only speaker that does not fall away at 16 kHz.
//   Surround right: close to the target but for a hole 8 dB deep at 200 Hz,
//   which is a cancellation and is left alone: no filter fills one.
//   Heights (up-firing, on the fronts): the same 160 Hz ring as the fronts
//   beneath them, and 8 to 11 dB brighter than the target above 8 kHz. They
//   are heard partly by way of the ceiling, so they get the bass cut and a
//   treble shelf of about half the measured excess, and nothing finer.
//
// Boosts are held to 5 dB, and to 4 dB from 8 kHz up. The trims bring the
// five ear-level speakers' corrected 300 Hz to 3 kHz level to the quietest
// one's; the heights' level is left to MagicSpatial's Heights dial.
//
// Medium is the profile as written. The other choices scale every gain and
// trim in dB by kProfileScale, so Low is half of it and High half as much
// again. Dial encoding is choice / 3.
//
// A boost lands on samples that may already be at full scale, and
// MagicSpatial's output stage rounds off anything above 0.9. So whatever the
// profile changes is held back, sample by sample, by whatever keeps the
// result under kCeiling, and let back in over kGuardMs. What the speaker
// would have played without the profile is never turned down by the guard.

struct Band {
    enum Kind { Peak, HighShelf } kind;
    double hz, q, db;   // q is unused for a shelf
};
constexpr int kMaxBands = 5;
struct SpeakerSpec {
    double trimDb;
    int    count;
    Band   bands[kMaxBands];
};

constexpr SpeakerSpec kFrontLeft = {0.0, 4, {
    {Band::Peak, 165.0, 3.0, -8.0}, {Band::Peak, 930.0, 2.0, -2.0},
    {Band::Peak, 1860.0, 2.0, 3.0}, {Band::HighShelf, 11250.0, 0.0, 4.0}}};
constexpr SpeakerSpec kFrontRight = {-0.6, 5, {
    {Band::Peak, 165.0, 3.4, -3.3}, {Band::Peak, 590.0, 1.8, -3.0}, {Band::Peak, 1270.0, 2.0, 2.0},
    {Band::Peak, 1800.0, 2.0, 2.6}, {Band::HighShelf, 12500.0, 0.0, 4.0}}};
constexpr SpeakerSpec kCentre = {-0.85, 5, {
    {Band::Peak, 415.0, 2.0, -1.6}, {Band::Peak, 1320.0, 2.0, -2.7}, {Band::Peak, 2350.0, 2.0, 4.9},
    {Band::Peak, 5700.0, 1.3, -2.8}, {Band::HighShelf, 8200.0, 0.0, 4.0}}};
constexpr SpeakerSpec kSurroundLeft = {-1.2, 3, {
    {Band::Peak, 433.0, 2.0, 4.7}, {Band::Peak, 970.0, 1.0, -2.2}, {Band::HighShelf, 13500.0, 0.0, -4.25}}};
constexpr SpeakerSpec kSurroundRight = {-1.2, 2, {
    {Band::Peak, 6150.0, 1.6, 1.7}, {Band::HighShelf, 14600.0, 0.0, 4.0}}};
constexpr SpeakerSpec kHeightLeft = {0.0, 2, {
    {Band::Peak, 168.0, 2.8, -7.5}, {Band::HighShelf, 6000.0, 0.0, -5.0}}};
constexpr SpeakerSpec kHeightRight = {0.0, 2, {
    {Band::Peak, 150.0, 3.4, -7.0}, {Band::HighShelf, 6000.0, 0.0, -5.0}}};

constexpr int   kProfileChoices = 4;
constexpr double kProfileScale[kProfileChoices] = {0.0, 0.5, 1.0, 1.5};
const char* const kProfileNames[kProfileChoices] = {"Off", "Low", "Medium", "High"};
constexpr float kCeiling = 0.9f;
constexpr float kGuardMs = 5.0f;

// The dials, one per group of speakers. Global, because they are set on the
// VST face and read on the module face, which MagicSpatial drives. Medium
// until a VST instance says otherwise.
enum Group { kGroupFront, kGroupCentre, kGroupSurround, kGroupHeight, kNumGroups };
std::atomic<float> g_paramGroup[kNumGroups] = {
    {2.0f / 3.0f}, {2.0f / 3.0f}, {2.0f / 3.0f}, {2.0f / 3.0f}};

int ProfileChoice(Group group) {
    const float v = g_paramGroup[group].load(std::memory_order_relaxed);
    return std::clamp(static_cast<int>(v * 3.0f + 0.5f), 0, kProfileChoices - 1);
}

// Which profile and which dial a feed takes, by MagicSpatial's channel index.
// This rig has no back surrounds and no top-back pair: the renderer plays
// those feeds from the surrounds and the top-front pair, so they take those
// speakers' profiles.
constexpr int kNumFeeds = 12;
struct FeedMap { const SpeakerSpec* spec; Group group; };
constexpr FeedMap kFeeds[kNumFeeds] = {
    {&kFrontLeft, kGroupFront},       {&kFrontRight, kGroupFront},       // 0, 1  front
    {&kCentre, kGroupCentre},         {nullptr, kGroupFront},            // 2 centre, 3 subwoofer
    {&kSurroundLeft, kGroupSurround}, {&kSurroundRight, kGroupSurround}, // 4, 5  side
    {&kSurroundLeft, kGroupSurround}, {&kSurroundRight, kGroupSurround}, // 6, 7  back
    {&kHeightLeft, kGroupHeight},     {&kHeightRight, kGroupHeight},     // 8, 9  top front
    {&kHeightLeft, kGroupHeight},     {&kHeightRight, kGroupHeight},     // 10, 11 top back
};

struct FeedEq {
    Biquad bands[kMaxBands];
    double trim = 1.0;
    int    designed = -1;   // the choice the filters are designed for
    float  guard = 1.0f;

    void Process(const SpeakerSpec& spec, int choice, float sampleRate, float* buf, uint32_t frames) {
        if (choice != designed) {
            const double scale = kProfileScale[choice];
            for (int b = 0; b < spec.count; ++b) {
                const Band& band = spec.bands[b];
                if (band.kind == Band::Peak) DesignPeaking(bands[b], band.hz, band.q, band.db * scale, sampleRate);
                else                         DesignHighShelf(bands[b], band.hz, band.db * scale, sampleRate);
            }
            trim = std::pow(10.0, spec.trimDb * scale / 20.0);
            designed = choice;
        }
        const float recover = 1.0f - std::exp(-1.0f / (kGuardMs * 0.001f * sampleRate));
        for (uint32_t i = 0; i < frames; ++i) {
            const float x = buf[i];
            double y = x;
            for (int b = 0; b < spec.count; ++b) y = bands[b].Tick(y);
            if (choice == 0) continue;   // the filters still run, so switching on does not click
            const float add = static_cast<float>(y * trim) - x;
            guard += recover * (1.0f - guard);
            const float over = std::fabs(x + add * guard) - kCeiling;
            if (over > 0.0f && std::fabs(add) > 1e-9f && std::fabs(x + add) > std::fabs(x)) {
                // The most of the change that fits under the ceiling, or none
                // of it where the signal is over the ceiling by itself.
                const float room = std::max(0.0f, kCeiling - std::fabs(x));
                guard = std::min(guard, room / std::fabs(add));
            }
            buf[i] = x + add * guard;
        }
    }
};

// The module's state for one MagicSpatial instance.
struct Correction {
    float  sampleRate = 48000.0f;
    FeedEq feeds[kNumFeeds];
};

void* CorrectionCreate(float sampleRate) {
    auto* c = new Correction;
    c->sampleRate = sampleRate;
    return c;
}

void CorrectionProcess(void* instance, int32_t speaker, float* samples, uint32_t frames) {
    if (speaker < 0 || speaker >= kNumFeeds || !kFeeds[speaker].spec) return;
    auto* c = static_cast<Correction*>(instance);
    c->feeds[speaker].Process(*kFeeds[speaker].spec, ProfileChoice(kFeeds[speaker].group),
                              c->sampleRate, samples, frames);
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
// seat, with the receiver's subwoofer distance set to 0.3 m: the bass is
// neutral, which is leaner than the owner likes, and every speaker's sweep
// shows the same shallow hollow around 100 Hz, where the subwoofer and the
// room are the common part. So a shelf lifts the whole low end to taste and
// one peak fills the hollow, on everything that passes. The preamp makes the
// headroom they need, and stays in force when the voicing is switched off so
// that the level does not jump.
//
// These were Equalizer APO filters before they lived here:
//     Preamp: -7 dB
//     Filter: ON LS Fc 120 Hz Gain 5 dB
//     Filter: ON PK Fc 110 Hz Gain 4 dB Q 2.5
// and the designs are Equalizer APO's own (its LS is a shelf of slope 0.9
// centred on Fc), checked sample for sample against its output. A third
// filter, a cut at 152 Hz, stood here until the speakers were measured one at
// a time: the peak it answered belongs to the fronts and the heights alone,
// and is now cut in their profiles.

constexpr double kPreampDb = -7.0;
constexpr double kBassShelfHz = 120.0, kBassShelfDb = 5.0, kBassShelfSlope = 0.9;
constexpr double kBassFillHz = 110.0, kBassFillDb = 4.0, kBassFillQ = 2.5;

struct BassVoicing {
    Biquad shelf, fill;
    void Design(double sampleRate) {
        DesignLowShelf(shelf, kBassShelfHz, kBassShelfSlope, kBassShelfDb, sampleRate);
        DesignPeaking(fill, kBassFillHz, kBassFillQ, kBassFillDb, sampleRate);
    }
    double Tick(double x) { return fill.Tick(shelf.Tick(x)); }
};

// ---------------------------------------------------------------------------
// The VST face
// ---------------------------------------------------------------------------

// FrontEQ, CentreEQ and BassEQ keep the indices and names they have always
// had, so an existing Equalizer APO line still means what it meant.
enum Param { kParamFront = 0, kParamCentre = 1, kParamBass = 2, kParamSurround = 3, kParamHeight = 4, kNumParams = 5 };
constexpr Group kParamGroup[kNumParams] = {kGroupFront, kGroupCentre, kNumGroups, kGroupSurround, kGroupHeight};
const char* const kParamNames[kNumParams] = {"FrontEQ", "CentreEQ", "BassEQ", "SurrEQ", "HeightEQ"};
constexpr int kNumChannels = 12;   // as MagicSpatial: every channel the host has passes through

enum EditorCtrlID {
    ID_FRONT_COMBO    = 2001,
    ID_CENTRE_COMBO   = 2002,
    ID_BASS_COMBO     = 2003,
    ID_SURROUND_COMBO = 2004,
    ID_HEIGHT_COMBO   = 2005,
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
    ERect m_editorRect{0, 0, 200, 370};   // top, left, bottom, right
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
            case ID_FRONT_COMBO:    g_paramGroup[kGroupFront].store(static_cast<float>(sel) / 3.0f); break;
            case ID_CENTRE_COMBO:   g_paramGroup[kGroupCentre].store(static_cast<float>(sel) / 3.0f); break;
            case ID_SURROUND_COMBO: g_paramGroup[kGroupSurround].store(static_cast<float>(sel) / 3.0f); break;
            case ID_HEIGHT_COMBO:   g_paramGroup[kGroupHeight].store(static_cast<float>(sel) / 3.0f); break;
            case ID_BASS_COMBO:     plugin->m_paramBass = (sel == 0) ? 0.0f : 1.0f; break;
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
    if (index < 0 || index >= kNumParams) return;
    if (index == kParamBass) m_paramBass = value;
    else g_paramGroup[kParamGroup[index]].store(value);
}

float OwnerCorrectionVst::GetParameter(VstInt32 index) const {
    if (index < 0 || index >= kNumParams) return 0.0f;
    return index == kParamBass ? m_paramBass : g_paramGroup[kParamGroup[index]].load();
}

void OwnerCorrectionVst::ProcessReplacing(float** inputs, float** outputs, VstInt32 frames) {
    if (frames <= 0) return;
    // Flush-to-zero and denormals-are-zero, as MagicSpatial sets them: a
    // filter state decaying through the subnormal range stalls the thread.
    _mm_setcsr(_mm_getcsr() | 0x8040u);

    const int key = ProfileChoice(kGroupFront) | (ProfileChoice(kGroupCentre) << 4)
                  | (ProfileChoice(kGroupSurround) << 8) | (ProfileChoice(kGroupHeight) << 12)
                  | ((BassOn() ? 1 : 0) << 16);
    if (key != m_loggedKey) {
        m_loggedKey = key;
        LogMsg("owner speaker correction: FrontEQ=%s CentreEQ=%s SurrEQ=%s HeightEQ=%s BassEQ=%s\n",
               kProfileNames[ProfileChoice(kGroupFront)], kProfileNames[ProfileChoice(kGroupCentre)],
               kProfileNames[ProfileChoice(kGroupSurround)], kProfileNames[ProfileChoice(kGroupHeight)],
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
    addCombo(L"Fronts:", ID_FRONT_COMBO, kProfileNames, kProfileChoices, ProfileChoice(kGroupFront));
    addCombo(L"Centre:", ID_CENTRE_COMBO, kProfileNames, kProfileChoices, ProfileChoice(kGroupCentre));
    addCombo(L"Surrounds:", ID_SURROUND_COMBO, kProfileNames, kProfileChoices, ProfileChoice(kGroupSurround));
    addCombo(L"Heights:", ID_HEIGHT_COMBO, kProfileNames, kProfileChoices, ProfileChoice(kGroupHeight));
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
            if (index >= 0 && index < kNumParams) CopyParamString(buf, kParamNames[index]);
        }
        return 0;

    case effGetParamLabel:
        if (ptr) static_cast<char*>(ptr)[0] = '\0';
        return 0;

    case effGetParamDisplay:
        if (ptr) {
            char* buf = static_cast<char*>(ptr);
            if (index == kParamBass) CopyParamString(buf, BassOn() ? "On" : "Off");
            else if (index >= 0 && index < kNumParams)
                CopyParamString(buf, kProfileNames[ProfileChoice(kParamGroup[index])]);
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
