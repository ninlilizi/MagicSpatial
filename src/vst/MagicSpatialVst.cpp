#include "vst/MagicSpatialVst.h"
#include "core/Log.h"

#include <windows.h>
#include <commctrl.h>
#include <immintrin.h>  // _mm_setcsr / _mm_getcsr for FTZ/DAZ
#include <cstring>
#include <cstdio>
#include <algorithm>
#include <cmath>
#include <vector>

#pragma comment(lib, "comctl32.lib")

namespace MagicSpatial {


// --- Editor control IDs ---
enum EditorCtrlID {
    ID_MODE_COMBO         = 1001,
    ID_SPEAKERS_COMBO     = 1002,
    ID_SURROUND_POS_LABEL = 1003,
    ID_SURROUND_POS_COMBO = 1004,
    ID_GAIN_LABEL         = 1005,
    ID_GAIN_SLIDER        = 1006,
    ID_LFE_CUT_COMBO      = 1007,
    ID_SUB_LEVEL_COMBO    = 1008,
    ID_BASS_MGMT_COMBO    = 1009,
    ID_HEIGHTS_COMBO      = 1010,
    ID_REARS_COMBO        = 1011,
    ID_MONITOR_COMBO      = 1012,
    ID_CLARITY_COMBO      = 1013,
    ID_FRONT_LIFT_COMBO   = 1014,
    ID_CENTRE_LIFT_COMBO  = 1015,
    ID_REAR_LEAD_COMBO    = 1016,
};

// Monitor choices: the name shown in the editor, the 8-character form a host
// shows, and which of the four speaker groups each one lets through.
static const char* const kClarityNames[] = {"Off", "Low", "Medium", "High"};
static const char* const kRearLeadNames[] = {"Off", "1 ms", "2 ms", "3 ms"};

static constexpr int kMonitorChoices = 9;
static const char* const kMonitorNames[kMonitorChoices] = {
    "All", "Mute heights", "Mute rears", "Mute centre",
    "Heights only", "Rears only", "Centre only", "Fronts only",
    "Timing test"
};
static const char* const kMonitorShort[kMonitorChoices] = {
    "All", "NoHeight", "NoRears", "NoCentre", "Heights", "Rears", "Centre", "Fronts",
    "TimeTest"
};
struct MonitorGroups { float front, centre, rear, height; };
static constexpr MonitorGroups kMonitorGroups[kMonitorChoices] = {
    {1, 1, 1, 1}, {1, 1, 1, 0}, {1, 1, 0, 1}, {1, 0, 1, 1},
    {0, 0, 0, 1}, {0, 0, 1, 0}, {0, 1, 0, 0}, {1, 0, 0, 0},
    {1, 1, 1, 1}    // Timing test: the upmix is not run at all
};

// Master-gain parameter mapping. Normalized 0..1 ↔ -12..+12 dB, 0.5 = unity.
static constexpr float kGainRangeDb = 24.0f; // total span (±12 dB)
static inline float GainNormToDb(float norm) { return (norm - 0.5f) * kGainRangeDb; }

// Helper: show or hide the SurroundPos combo + label based on the current
// speakers parameter. Only relevant for 5.1 / 5.1.2 / 5.1.4 layouts where the
// physical surround speaker placement might be at the back rather than the side.
static void UpdateSurroundPosVisibility(HWND parent, float speakersParam) {
    bool isFiveOne = (speakersParam >= 0.075f) && (speakersParam < 0.525f); // 5.1, 5.1.2, 5.1.4
    int show = isFiveOne ? SW_SHOW : SW_HIDE;
    if (HWND lbl   = GetDlgItem(parent, ID_SURROUND_POS_LABEL)) ShowWindow(lbl,   show);
    if (HWND combo = GetDlgItem(parent, ID_SURROUND_POS_COMBO)) ShowWindow(combo, show);
}

// --- Editor WndProc ---
static LRESULT CALLBACK EditorWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* plugin = reinterpret_cast<MagicSpatialVst*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
    case WM_COMMAND:
        if (!plugin) break;
        if (HIWORD(wParam) == CBN_SELCHANGE) {
            int id = LOWORD(wParam);
            int sel = static_cast<int>(SendMessageW(reinterpret_cast<HWND>(lParam), CB_GETCURSEL, 0, 0));
            // Combo changes write directly to the live parameter members
            // (immediate audio effect). We deliberately do NOT call
            // audioMasterAutomate — it triggers E-APO to reload the plugin
            // and the new instance fails to recover the spatial audio stream
            // (the plugin stops rendering until the user toggles the filter
            // off and on). Tradeoff: E-APO's outer Cancel button cannot
            // revert session changes. Persistence across E-APO restarts
            // still works via effGetChunk/effSetChunk.
            if (id == ID_MODE_COMBO) {
                plugin->m_paramMode = static_cast<float>(sel) * 0.25f;
                plugin->m_engineInitialized = false;
            }
            else if (id == ID_SPEAKERS_COMBO) {
                // Spacing 0.15 per slot keeps decoder midpoints clean.
                plugin->m_paramSpeakers = static_cast<float>(sel) * 0.15f;
                UpdateSurroundPosVisibility(hwnd, plugin->m_paramSpeakers);
            }
            else if (id == ID_SURROUND_POS_COMBO) {
                // sel: 0 = Side, 1 = Rear
                plugin->m_paramSurroundPos = (sel == 0) ? 0.0f : 1.0f;
            }
            else if (id == ID_LFE_CUT_COMBO) {
                plugin->m_paramLfeCut = static_cast<float>(sel) * 0.2f;
            }
            else if (id == ID_SUB_LEVEL_COMBO) {
                plugin->m_paramSubLevel = static_cast<float>(sel) / 6.0f;
            }
            else if (id == ID_BASS_MGMT_COMBO) {
                // sel: 0 = Plugin, 1 = Receiver
                plugin->m_paramBassMgmt = (sel == 0) ? 0.0f : 1.0f;
            }
            else if (id == ID_HEIGHTS_COMBO) {
                plugin->m_paramHeights = static_cast<float>(sel) / 4.0f;
            }
            else if (id == ID_REARS_COMBO) {
                plugin->m_paramRears = static_cast<float>(sel) / 4.0f;
            }
            else if (id == ID_MONITOR_COMBO) {
                plugin->m_paramMonitor = static_cast<float>(sel) / 8.0f;
            }
            else if (id == ID_CLARITY_COMBO) {
                plugin->m_paramClarity = static_cast<float>(sel) / 3.0f;
            }
            else if (id == ID_FRONT_LIFT_COMBO) {
                plugin->m_paramFrontLift = static_cast<float>(sel) / 3.0f;
            }
            else if (id == ID_CENTRE_LIFT_COMBO) {
                plugin->m_paramCentreLift = static_cast<float>(sel) / 3.0f;
            }
            else if (id == ID_REAR_LEAD_COMBO) {
                plugin->m_paramRearLead = static_cast<float>(sel) / 3.0f;
            }
        }
        return 0;

    case WM_HSCROLL:
        // The master-volume trackbar. Like the combos, it writes straight to
        // the live parameter member (no audioMasterAutomate — see note above).
        if (plugin) {
            HWND ctrl = reinterpret_cast<HWND>(lParam);
            if (ctrl && GetDlgCtrlID(ctrl) == ID_GAIN_SLIDER) {
                int pos = static_cast<int>(SendMessageW(ctrl, TBM_GETPOS, 0, 0));
                plugin->m_paramMasterGain = std::clamp(pos / 240.0f, 0.0f, 1.0f);
                wchar_t txt[32];
                swprintf(txt, 32, L"Volume: %+.1f dB",
                         GainNormToDb(plugin->m_paramMasterGain));
                if (HWND lbl = GetDlgItem(hwnd, ID_GAIN_LABEL)) SetWindowTextW(lbl, txt);
            }
        }
        return 0;

    case WM_CTLCOLORSTATIC: {
        HDC hdcStatic = reinterpret_cast<HDC>(wParam);
        SetTextColor(hdcStatic, RGB(220, 220, 220));
        SetBkColor(hdcStatic, RGB(40, 40, 40));
        static HBRUSH bgBrush = CreateSolidBrush(RGB(40, 40, 40));
        return reinterpret_cast<LRESULT>(bgBrush);
    }

    case WM_ERASEBKGND: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        RECT rc;
        GetClientRect(hwnd, &rc);
        HBRUSH bg = CreateSolidBrush(RGB(40, 40, 40));
        FillRect(hdc, &rc, bg);
        DeleteObject(bg);
        return 1;
    }
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// --- Static VST2 callbacks ---

static VstIntPtr VSTCALLBACK dispatcherCallback(AEffect* effect, VstInt32 opcode,
    VstInt32 index, VstIntPtr value, void* ptr, float opt)
{
    auto* plugin = static_cast<MagicSpatialVst*>(effect->object);
    return plugin->Dispatcher(opcode, index, value, ptr, opt);
}

static void VSTCALLBACK processReplacingCallback(AEffect* effect,
    float** inputs, float** outputs, VstInt32 sampleFrames)
{
    auto* plugin = static_cast<MagicSpatialVst*>(effect->object);
    plugin->ProcessReplacing(inputs, outputs, sampleFrames);
}

// Parameter names and displays. kVstMaxParamStrLen is 8, and a bare strncpy
// of eight characters leaves no terminator, so a host reading the name into
// its own larger buffer (E-APO uses 256 bytes) sees the name followed by
// whatever the stack held. "BassMgmt" and "SubLevel" are exactly eight
// characters and "SurroundPos" truncates to eight, and E-APO matches config
// entries to parameters by that name, so whether those three applied at all
// depended on a stray zero byte. Hosts allocate at least the length plus a
// terminator, as the SDK's own vst_strncpy assumes, so the terminator is
// written at index kVstMaxParamStrLen.
static void CopyParamString(char* dst, const char* src) {
    std::strncpy(dst, src, kVstMaxParamStrLen);
    dst[kVstMaxParamStrLen] = '\0';
}

static void VSTCALLBACK setParameterCallback(AEffect* effect, VstInt32 index, float value) {
    auto* plugin = static_cast<MagicSpatialVst*>(effect->object);
    plugin->SetParameter(index, value);
}

static float VSTCALLBACK getParameterCallback(AEffect* effect, VstInt32 index) {
    auto* plugin = static_cast<MagicSpatialVst*>(effect->object);
    return plugin->GetParameter(index);
}

// --- Constructor ---

MagicSpatialVst::MagicSpatialVst(audioMasterCallback hostCallback)
    : m_hostCallback(hostCallback)
{
    std::memset(&m_effect, 0, sizeof(m_effect));

    m_effect.magic            = kEffectMagic;
    m_effect.dispatcher       = dispatcherCallback;
    m_effect.processReplacing = processReplacingCallback;
    m_effect.setParameter     = setParameterCallback;
    m_effect.getParameter     = getParameterCallback;
    m_effect.numPrograms      = 1;
    m_effect.numParams        = kNumParams;
    m_effect.numInputs        = kNumInputs;
    m_effect.numOutputs       = kNumOutputs;
    m_effect.flags            = effFlagsCanReplacing | effFlagsHasEditor;
    m_effect.uniqueID         = kUniqueID;
    m_effect.version          = 3;
    m_effect.object           = this;

    m_effect.DEPRECATED_process = nullptr;
    m_effect.processDoubleReplacing = nullptr;
}

// --- Dispatcher ---

VstIntPtr MagicSpatialVst::Dispatcher(VstInt32 opcode, VstInt32 index,
    VstIntPtr value, void* ptr, float opt)
{
    switch (opcode) {
    case effOpen:
        // Deliberately do NOT activate spatial audio here. E-APO loads the
        // plugin in BOTH its editor GUI process and the audio engine; if the
        // editor instance spawned a writer it would contend with the engine
        // for the single per-endpoint spatial stream. The writer is instead
        // started on first real processing (see EnsureSpatialWriterStarted),
        // which the editor instance never reaches.
        LogMsg("effOpen\n");
        return 0;

    case effClose:
        m_spatialWriter.Shutdown();
        delete this;
        return 0;

    case effSetSampleRate:
        m_sampleRate = opt;
        // Mark BOTH the channel engine and the spatial DSP dirty so they
        // re-initialize with the new rate on the next audio block. (Most
        // hosts call this only once at startup, but some do change it
        // mid-session.)
        m_engineInitialized = false;
        m_spatialDspInitialized = false;
        return 0;

    case effSetBlockSize:
        m_blockSize = static_cast<VstInt32>(value);
        m_engineInitialized = false;
        m_spatialDspInitialized = false;
        // Pre-zero the silence buffer submitted to OBJ_* slots that the
        // speaker layout doesn't feed.
        m_silenceBuffer.assign(static_cast<size_t>(m_blockSize), 0.0f);
        return 0;

    case effMainsChanged:
        if (value != 0) {
            // Resume = this instance is about to process audio, so it is the
            // real audio-engine instance. Safe place (control thread, not the
            // audio thread) to spawn the spatial writer. NotifyResume re-arms the
            // writer if a prior suspend parked it; it is a no-op on a fresh start.
            EnsureSpatialWriterStarted();
            m_spatialWriter.NotifyResume();
        } else {
            m_engine.Reset();
            // Suspend = the host is stopping the engine (system sleep, format
            // change, config reload). Relinquish the spatial stream now, while
            // audiodg is still healthy, rather than clutching it across the
            // transition. The writer also catches the OS suspend signal itself,
            // but this fires first when the host forwards it.
            m_spatialWriter.NotifySuspend();
        }
        return 0;

    case effEditGetRect:
        if (ptr) *reinterpret_cast<ERect**>(ptr) = &m_editorRect;
        return 1;

    case effEditOpen: {
        HWND parent = static_cast<HWND>(ptr);
        if (!parent) return 0;

        // Init common controls for trackbar
        INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_BAR_CLASSES};
        InitCommonControlsEx(&icc);

        // Register window class (once)
        static bool classRegistered = false;
        if (!classRegistered) {
            WNDCLASSW wc{};
            wc.lpfnWndProc = EditorWndProc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = L"MagicSpatialEditor";
            RegisterClassW(&wc);
            classRegistered = true;
        }

        int w = m_editorRect.right - m_editorRect.left;
        int h = m_editorRect.bottom - m_editorRect.top;

        HWND hwnd = CreateWindowExW(0, L"MagicSpatialEditor", L"",
            WS_CHILD | WS_VISIBLE, 0, 0, w, h,
            parent, nullptr, GetModuleHandleW(nullptr), nullptr);
        m_editorHwnd = hwnd;

        // Store plugin pointer for WndProc
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));

        HINSTANCE hInst = GetModuleHandleW(nullptr);
        int y = 10;
        int labelW = 80;
        int ctrlX = 90;
        int ctrlW = w - ctrlX - 10;

        // --- Title ---
        CreateWindowW(L"STATIC", L"MagicSpatial Upmixer",
            WS_CHILD | WS_VISIBLE | SS_LEFT,
            10, y, w - 20, 20, hwnd, nullptr, hInst, nullptr);
        y += 30;

        // --- Mode combo ---
        CreateWindowW(L"STATIC", L"Mode:",
            WS_CHILD | WS_VISIBLE | SS_LEFT,
            10, y + 2, labelW, 20, hwnd, nullptr, hInst, nullptr);
        HWND modeCombo = CreateWindowW(L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            ctrlX, y, ctrlW, 200, hwnd, reinterpret_cast<HMENU>(ID_MODE_COMBO), hInst, nullptr);
        SendMessageW(modeCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Auto"));
        SendMessageW(modeCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Stereo"));
        SendMessageW(modeCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"5.1"));
        SendMessageW(modeCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"7.1"));
        SendMessageW(modeCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Passthrough"));
        // Select current
        int modeSel = (m_paramMode < 0.125f) ? 0 : (m_paramMode < 0.375f) ? 1 :
                      (m_paramMode < 0.625f) ? 2 : (m_paramMode < 0.875f) ? 3 : 4;
        SendMessageW(modeCombo, CB_SETCURSEL, modeSel, 0);
        y += 30;

        // --- Speakers combo ---
        CreateWindowW(L"STATIC", L"Speakers:",
            WS_CHILD | WS_VISIBLE | SS_LEFT,
            10, y + 2, labelW, 20, hwnd, nullptr, hInst, nullptr);
        HWND spkCombo = CreateWindowW(L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            ctrlX, y, ctrlW, 200, hwnd, reinterpret_cast<HMENU>(ID_SPEAKERS_COMBO), hInst, nullptr);
        SendMessageW(spkCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"2.0 (Headphones)"));
        SendMessageW(spkCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"5.1"));
        SendMessageW(spkCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"5.1.2"));
        SendMessageW(spkCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"5.1.4"));
        SendMessageW(spkCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"7.1"));
        SendMessageW(spkCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"7.1.2"));
        SendMessageW(spkCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"7.1.4"));
        int spkSel = (m_paramSpeakers < 0.075f) ? 0 :
                     (m_paramSpeakers < 0.225f) ? 1 :
                     (m_paramSpeakers < 0.375f) ? 2 :
                     (m_paramSpeakers < 0.525f) ? 3 :
                     (m_paramSpeakers < 0.675f) ? 4 :
                     (m_paramSpeakers < 0.825f) ? 5 : 6;
        SendMessageW(spkCombo, CB_SETCURSEL, spkSel, 0);
        y += 30;

        // --- Surround Position combo (only shown for 5.1 / 5.1.2 / 5.1.4) ---
        // Lets the user tell the plugin that their physical surround speakers
        // are placed behind them rather than at the sides — common mismatch
        // with the ITU reference layout. When set to "Rear", OBJ_SIDE_LEFT/RIGHT
        // are positioned at ±135° so the Dolby renderer maps side content onto
        // the user's physical rear speakers.
        CreateWindowW(L"STATIC", L"Surround:",
            WS_CHILD | WS_VISIBLE | SS_LEFT,
            10, y + 2, labelW, 20, hwnd,
            reinterpret_cast<HMENU>(ID_SURROUND_POS_LABEL), hInst, nullptr);
        HWND surrPosCombo = CreateWindowW(L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            ctrlX, y, ctrlW, 100, hwnd,
            reinterpret_cast<HMENU>(ID_SURROUND_POS_COMBO), hInst, nullptr);
        SendMessageW(surrPosCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Side (90\u00B0)"));
        SendMessageW(surrPosCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Rear (135\u00B0)"));
        SendMessageW(surrPosCombo, CB_SETCURSEL,
                     (m_paramSurroundPos < 0.5f) ? 0 : 1, 0);

        // Match initial visibility to the speakers selection.
        UpdateSurroundPosVisibility(hwnd, m_paramSpeakers);
        y += 30;

        // --- LFE cutoff combo ---
        CreateWindowW(L"STATIC", L"LFE cut:",
            WS_CHILD | WS_VISIBLE | SS_LEFT,
            10, y + 2, labelW, 20, hwnd, nullptr, hInst, nullptr);
        HWND lfeCombo = CreateWindowW(L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            ctrlX, y, ctrlW, 160, hwnd,
            reinterpret_cast<HMENU>(ID_LFE_CUT_COMBO), hInst, nullptr);
        for (int i = 0; i < kLfeCutCount; ++i) {
            wchar_t txt[16];
            swprintf(txt, 16, L"%d Hz", static_cast<int>(kLfeCutChoices[i]));
            SendMessageW(lfeCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(txt));
        }
        SendMessageW(lfeCombo, CB_SETCURSEL, LfeCutIndex(), 0);
        y += 30;

        // --- Sub level combo ---
        // 0 dB is a level match with the effect bypassed, so the readings are
        // an honest "how much more sub than stereo gave me".
        CreateWindowW(L"STATIC", L"Sub level:",
            WS_CHILD | WS_VISIBLE | SS_LEFT,
            10, y + 2, labelW, 20, hwnd, nullptr, hInst, nullptr);
        HWND subCombo = CreateWindowW(L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            ctrlX, y, ctrlW, 160, hwnd,
            reinterpret_cast<HMENU>(ID_SUB_LEVEL_COMBO), hInst, nullptr);
        for (int i = 0; i < kSubLevelCount; ++i) {
            wchar_t txt[16];
            if (kSubLevelChoicesDb[i] == 0.0f) swprintf(txt, 16, L"Match");
            else swprintf(txt, 16, L"%+d dB", static_cast<int>(kSubLevelChoicesDb[i]));
            SendMessageW(subCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(txt));
        }
        SendMessageW(subCombo, CB_SETCURSEL, SubLevelIndex(), 0);
        y += 30;

        // --- Bass management owner combo ---
        // Receiver: the AV receiver's speaker-size crossovers do the whole
        // job and the plugin sends every object full range, so no corner is
        // crossed twice.
        CreateWindowW(L"STATIC", L"Bass mgmt:",
            WS_CHILD | WS_VISIBLE | SS_LEFT,
            10, y + 2, labelW, 20, hwnd, nullptr, hInst, nullptr);
        HWND bassCombo = CreateWindowW(L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            ctrlX, y, ctrlW, 100, hwnd,
            reinterpret_cast<HMENU>(ID_BASS_MGMT_COMBO), hInst, nullptr);
        SendMessageW(bassCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Plugin"));
        SendMessageW(bassCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Receiver"));
        SendMessageW(bassCombo, CB_SETCURSEL, ReceiverBassMgmt() ? 1 : 0, 0);
        y += 30;

        // --- Height level combo ---
        // Extra level on the upmix's height speakers, for pairs that reach
        // the seat by way of the ceiling and lose level doing it.
        CreateWindowW(L"STATIC", L"Heights:",
            WS_CHILD | WS_VISIBLE | SS_LEFT,
            10, y + 2, labelW, 20, hwnd, nullptr, hInst, nullptr);
        HWND heightCombo = CreateWindowW(L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            ctrlX, y, ctrlW, 140, hwnd,
            reinterpret_cast<HMENU>(ID_HEIGHTS_COMBO), hInst, nullptr);
        for (int i = 0; i < kHeightLevelCount; ++i) {
            wchar_t txt[16];
            swprintf(txt, 16, L"%+d dB", static_cast<int>(kHeightLevelChoicesDb[i]));
            SendMessageW(heightCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(txt));
        }
        SendMessageW(heightCombo, CB_SETCURSEL, HeightLevelIndex(), 0);
        y += 30;

        // --- Rear level combo ---
        CreateWindowW(L"STATIC", L"Rears:",
            WS_CHILD | WS_VISIBLE | SS_LEFT,
            10, y + 2, labelW, 20, hwnd, nullptr, hInst, nullptr);
        HWND rearCombo = CreateWindowW(L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            ctrlX, y, ctrlW, 140, hwnd,
            reinterpret_cast<HMENU>(ID_REARS_COMBO), hInst, nullptr);
        for (int i = 0; i < kRearLevelCount; ++i) {
            wchar_t txt[16];
            swprintf(txt, 16, L"%+.1f dB", kRearLevelChoicesDb[i]);
            SendMessageW(rearCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(txt));
        }
        SendMessageW(rearCombo, CB_SETCURSEL, RearLevelIndex(), 0);
        y += 30;

        // --- Clarity combo ---
        CreateWindowW(L"STATIC", L"Clarity:",
            WS_CHILD | WS_VISIBLE | SS_LEFT,
            10, y + 2, labelW, 20, hwnd, nullptr, hInst, nullptr);
        HWND clarityCombo = CreateWindowW(L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            ctrlX, y, ctrlW, 140, hwnd,
            reinterpret_cast<HMENU>(ID_CLARITY_COMBO), hInst, nullptr);
        for (int i = 0; i < kClarityCount; ++i) {
            wchar_t txt[16];
            swprintf(txt, 16, L"%hs", kClarityNames[i]);
            SendMessageW(clarityCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(txt));
        }
        SendMessageW(clarityCombo, CB_SETCURSEL, ClarityIndex(), 0);
        y += 30;

        // --- Front lift combo ---
        // A fixed presence and top-octave lift for front speakers that stand
        // behind the listener's monitors. Medium is the measured correction.
        CreateWindowW(L"STATIC", L"Front lift:",
            WS_CHILD | WS_VISIBLE | SS_LEFT,
            10, y + 2, labelW, 20, hwnd, nullptr, hInst, nullptr);
        HWND frontLiftCombo = CreateWindowW(L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            ctrlX, y, ctrlW, 140, hwnd,
            reinterpret_cast<HMENU>(ID_FRONT_LIFT_COMBO), hInst, nullptr);
        for (int i = 0; i < kFrontLiftCount; ++i) {
            wchar_t txt[16];
            swprintf(txt, 16, L"%hs", kClarityNames[i]);
            SendMessageW(frontLiftCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(txt));
        }
        SendMessageW(frontLiftCombo, CB_SETCURSEL, FrontLiftIndex(), 0);
        y += 30;

        // --- Centre lift combo ---
        // The same for a centre speaker that stands behind a monitor.
        CreateWindowW(L"STATIC", L"Centre lift:",
            WS_CHILD | WS_VISIBLE | SS_LEFT,
            10, y + 2, labelW, 20, hwnd, nullptr, hInst, nullptr);
        HWND centreLiftCombo = CreateWindowW(L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            ctrlX, y, ctrlW, 140, hwnd,
            reinterpret_cast<HMENU>(ID_CENTRE_LIFT_COMBO), hInst, nullptr);
        for (int i = 0; i < kFrontLiftCount; ++i) {
            wchar_t txt[16];
            swprintf(txt, 16, L"%hs", kClarityNames[i]);
            SendMessageW(centreLiftCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(txt));
        }
        SendMessageW(centreLiftCombo, CB_SETCURSEL, CentreLiftIndex(), 0);
        y += 30;

        // --- Rear lead combo ---
        // Lets the surrounds' ambience sound a little ahead of the fronts, so
        // that it is heard from the surrounds instead of merging into the front.
        CreateWindowW(L"STATIC", L"Rear lead:",
            WS_CHILD | WS_VISIBLE | SS_LEFT,
            10, y + 2, labelW, 20, hwnd, nullptr, hInst, nullptr);
        HWND rearLeadCombo = CreateWindowW(L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            ctrlX, y, ctrlW, 140, hwnd,
            reinterpret_cast<HMENU>(ID_REAR_LEAD_COMBO), hInst, nullptr);
        for (int i = 0; i < kRearLeadCount; ++i) {
            wchar_t txt[16];
            swprintf(txt, 16, L"%hs", kRearLeadNames[i]);
            SendMessageW(rearLeadCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(txt));
        }
        SendMessageW(rearLeadCombo, CB_SETCURSEL, RearLeadIndex(), 0);
        y += 30;

        // --- Monitor combo ---
        // Listening aid: silence one speaker group of the upmix, or hear one
        // alone. Leave on All for normal use.
        CreateWindowW(L"STATIC", L"Monitor:",
            WS_CHILD | WS_VISIBLE | SS_LEFT,
            10, y + 2, labelW, 20, hwnd, nullptr, hInst, nullptr);
        HWND monCombo = CreateWindowW(L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            ctrlX, y, ctrlW, 220, hwnd,
            reinterpret_cast<HMENU>(ID_MONITOR_COMBO), hInst, nullptr);
        for (int i = 0; i < kMonitorCount; ++i) {
            wchar_t txt[24];
            swprintf(txt, 24, L"%hs", kMonitorNames[i]);
            SendMessageW(monCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(txt));
        }
        SendMessageW(monCombo, CB_SETCURSEL, MonitorIndex(), 0);
        y += 30;

        // --- Master Volume (shared-mode output gain) ---
        // Continuous -12..+12 dB trim on everything we emit. Helpful when
        // shared-mode Atmos arrives quieter than stereo. Does NOT touch
        // exclusive-mode / bitstream passthrough, which bypass the mixer.
        wchar_t gainText[32];
        swprintf(gainText, 32, L"Volume: %+.1f dB", GainNormToDb(m_paramMasterGain));
        CreateWindowW(L"STATIC", gainText,
            WS_CHILD | WS_VISIBLE | SS_LEFT,
            10, y, w - 20, 18, hwnd,
            reinterpret_cast<HMENU>(ID_GAIN_LABEL), hInst, nullptr);
        y += 20;
        HWND gainSlider = CreateWindowW(TRACKBAR_CLASSW, L"",
            WS_CHILD | WS_VISIBLE | TBS_HORZ | TBS_NOTICKS,
            10, y, w - 20, 28, hwnd,
            reinterpret_cast<HMENU>(ID_GAIN_SLIDER), hInst, nullptr);
        SendMessageW(gainSlider, TBM_SETRANGE, TRUE, MAKELONG(0, 240));
        SendMessageW(gainSlider, TBM_SETPAGESIZE, 0, 12); // ~1.2 dB per page
        SendMessageW(gainSlider, TBM_SETPOS, TRUE,
            static_cast<LPARAM>(m_paramMasterGain * 240.0f + 0.5f));

        return 1;
    }

    case effEditClose:
        if (m_editorHwnd) {
            DestroyWindow(static_cast<HWND>(m_editorHwnd));
            m_editorHwnd = nullptr;
        }
        return 0;

    case effEditIdle:
        return 0;

    case effGetEffectName:
        if (ptr) std::strncpy(static_cast<char*>(ptr), "MagicSpatial", kVstMaxEffectNameLen);
        return 1;

    case effGetVendorString:
        if (ptr) std::strncpy(static_cast<char*>(ptr), "MagicSpatial", kVstMaxVendorStrLen);
        return 1;

    case effGetProductString:
        if (ptr) std::strncpy(static_cast<char*>(ptr), "MagicSpatial Upmixer", kVstMaxProductStrLen);
        return 1;

    case effGetVendorVersion:
        return 3000;

    case effGetParamName:
        if (ptr) {
            char* buf = static_cast<char*>(ptr);
            switch (index) {
            case 0: CopyParamString(buf, "Mode"); break;
            case 1: CopyParamString(buf, "Speakers"); break;
            case 2: CopyParamString(buf, "SurroundPos"); break;
            case 3: CopyParamString(buf, "Volume"); break;
            case 4: CopyParamString(buf, "LfeCut"); break;
            case 5: CopyParamString(buf, "SubLevel"); break;
            case 6: CopyParamString(buf, "BassMgmt"); break;
            case 7: CopyParamString(buf, "Heights"); break;
            case 8: CopyParamString(buf, "Rears"); break;
            case 9: CopyParamString(buf, "Monitor"); break;
            case 10: CopyParamString(buf, "Clarity"); break;
            case 11: CopyParamString(buf, "FrontEQ"); break;
            case 12: CopyParamString(buf, "CentreEQ"); break;
            case 13: CopyParamString(buf, "RearLead"); break;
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
            case 0:
                if      (m_paramMode < 0.125f) CopyParamString(buf, "Auto");
                else if (m_paramMode < 0.375f) CopyParamString(buf, "Stereo");
                else if (m_paramMode < 0.625f) CopyParamString(buf, "5.1");
                else if (m_paramMode < 0.875f) CopyParamString(buf, "7.1");
                else                           CopyParamString(buf, "Pass");
                break;
            case 1:
                if      (m_paramSpeakers < 0.075f) CopyParamString(buf, "2.0");
                else if (m_paramSpeakers < 0.225f) CopyParamString(buf, "5.1");
                else if (m_paramSpeakers < 0.375f) CopyParamString(buf, "5.1.2");
                else if (m_paramSpeakers < 0.525f) CopyParamString(buf, "5.1.4");
                else if (m_paramSpeakers < 0.675f) CopyParamString(buf, "7.1");
                else if (m_paramSpeakers < 0.825f) CopyParamString(buf, "7.1.2");
                else                               CopyParamString(buf, "7.1.4");
                break;
            case 2:
                if (m_paramSurroundPos < 0.5f) CopyParamString(buf, "Side");
                else                           CopyParamString(buf, "Rear");
                break;
            case 3:
                std::snprintf(buf, kVstMaxParamStrLen + 1, "%+.1f dB",
                              GainNormToDb(m_paramMasterGain));
                break;
            case 4:
                std::snprintf(buf, kVstMaxParamStrLen + 1, "%d Hz",
                              static_cast<int>(LfeCutoffHz()));
                break;
            case 5:
                if (SubLevelDb() == 0.0f) CopyParamString(buf, "Match");
                else std::snprintf(buf, kVstMaxParamStrLen + 1, "%+d dB",
                                   static_cast<int>(SubLevelDb()));
                break;
            case 6:
                CopyParamString(buf, ReceiverBassMgmt() ? "Receiver" : "Plugin");
                break;
            case 7:
                std::snprintf(buf, kVstMaxParamStrLen + 1, "%+d dB",
                              static_cast<int>(HeightLevelDb()));
                break;
            case 8:
                std::snprintf(buf, kVstMaxParamStrLen + 1, "%+.1f dB", RearLevelDb());
                break;
            case 9:
                CopyParamString(buf, kMonitorShort[MonitorIndex()]);
                break;
            case 10:
                CopyParamString(buf, kClarityNames[ClarityIndex()]);
                break;
            case 11:
                CopyParamString(buf, kClarityNames[FrontLiftIndex()]);
                break;
            case 12:
                CopyParamString(buf, kClarityNames[CentreLiftIndex()]);
                break;
            case 13:
                CopyParamString(buf, kRearLeadNames[RearLeadIndex()]);
                break;
            }
        }
        return 0;

    case effCanDo:
    case effGetTailSize:
        return 0;

    default:
        return 0;
    }
}

// --- Parameters ---

void MagicSpatialVst::SetParameter(VstInt32 index, float value) {
    value = std::clamp(value, 0.0f, 1.0f);
    switch (index) {
    case 0:
        m_paramMode = value;
        m_engineInitialized = false;
        break;
    case 1:
        m_paramSpeakers = value;
        break;
    case 2:
        m_paramSurroundPos = value;
        break;
    case 3:
        m_paramMasterGain = value;
        break;
    case 4:
        m_paramLfeCut = value;
        break;
    case 5:
        m_paramSubLevel = value;
        break;
    case 6:
        m_paramBassMgmt = value;
        break;
    case 7:
        m_paramHeights = value;
        break;
    case 8:
        m_paramRears = value;
        break;
    case 9:
        m_paramMonitor = value;
        break;
    case 10:
        m_paramClarity = value;
        break;
    case 11:
        m_paramFrontLift = value;
        break;
    case 12:
        m_paramCentreLift = value;
        break;
    case 13:
        m_paramRearLead = value;
        break;
    }
}

void MagicSpatialVst::LogRenderState(InputLayout layout) {
    const long long key = (static_cast<long long>(RearLevelIndex()) << 32)
                  | (static_cast<long long>(MonitorIndex()) << 36)
                  | (static_cast<long long>(ClarityIndex()) << 40)
                  | (static_cast<long long>(FrontLiftIndex()) << 44)
                  | (static_cast<long long>(CentreLiftIndex()) << 48)
                  | (static_cast<long long>(RearLeadIndex()) << 52)
                  | (LfeCutIndex() << 0) | (SubLevelIndex() << 4)
                  | ((ReceiverBassMgmt() ? 1 : 0) << 8)
                  | (static_cast<int>(m_paramMode * 4.0f + 0.5f) << 9)
                  | (static_cast<int>(m_paramSpeakers * 100.0f + 0.5f) << 12)
                  | ((m_paramSurroundPos >= 0.5f ? 1 : 0) << 19)
                  | (static_cast<int>(m_paramMasterGain * 100.0f + 0.5f) << 20)
                  | (HeightLevelIndex() << 27);
    if (key != m_loggedParamKey) {
        m_loggedParamKey = key;
        LogMsg("params: Mode=%.2f Speakers=%.2f Surround=%s BassMgmt=%s LfeCut=%d Hz "
               "SubLevel=%+d dB Heights=%+d dB Rears=%+.1f dB Clarity=%s FrontEQ=%s CentreEQ=%s RearLead=%s Monitor=%s Volume=%.2f\n",
               m_paramMode, m_paramSpeakers, m_paramSurroundPos >= 0.5f ? "Rear" : "Side",
               ReceiverBassMgmt() ? "Receiver" : "Plugin",
               static_cast<int>(LfeCutoffHz()), static_cast<int>(SubLevelDb()),
               static_cast<int>(HeightLevelDb()), RearLevelDb(), kClarityNames[ClarityIndex()],
               kClarityNames[FrontLiftIndex()], kClarityNames[CentreLiftIndex()],
               kRearLeadNames[RearLeadIndex()], kMonitorNames[MonitorIndex()], m_paramMasterGain);
    }
    const int state = (m_spatialWriter.IsActive() ? 1 : 0) | (static_cast<int>(layout) << 1);
    if (state != m_loggedRenderState) {
        m_loggedRenderState = state;
        LogMsg("render: layout=%d spatial=%s\n", static_cast<int>(layout),
               !m_spatialWriter.IsActive() ? "INACTIVE (channel fallback)"
               : layout == InputLayout::Stereo ? "active (objects)" : "active (channel bed)");
    }
}

int MagicSpatialVst::LfeCutIndex() const {
    int idx = static_cast<int>(m_paramLfeCut / 0.2f + 0.5f);
    return std::clamp(idx, 0, kLfeCutCount - 1);
}

int MagicSpatialVst::SubLevelIndex() const {
    int idx = static_cast<int>(m_paramSubLevel * 6.0f + 0.5f);
    return std::clamp(idx, 0, kSubLevelCount - 1);
}

int MagicSpatialVst::HeightLevelIndex() const {
    int idx = static_cast<int>(m_paramHeights * 4.0f + 0.5f);
    return std::clamp(idx, 0, kHeightLevelCount - 1);
}

int MagicSpatialVst::MonitorIndex() const {
    static_assert(kMonitorCount == kMonitorChoices, "Monitor tables out of step");
    int idx = static_cast<int>(m_paramMonitor * 8.0f + 0.5f);
    return std::clamp(idx, 0, kMonitorCount - 1);
}

// Holds a finished height pair under the output stage's soft knee. Each
// sample's wanted gain is the one that would bring the louder side to the
// ceiling; the gain applied to the delayed pair moves toward the smallest
// wanted gain among the samples still inside the delay, quickly enough to be
// there when the peak comes out of it, and returns slowly afterwards.
void MagicSpatialVst::GuardHeightPair(int pair, float* left, float* right, uint32_t frames) {
    PeakGuard& g = m_heightGuard[pair];
    const int look = static_cast<int>(g.need.size());
    // The master gain is applied after this, ahead of the knee.
    const float ceiling = kHeightGuardCeiling / std::max(MasterGainLinear(), 1e-3f);
    const float attack  = 1.0f - std::exp(-4.0f / static_cast<float>(look));
    const float release = 1.0f - std::exp(-1.0f / (kHeightGuardReleaseMs * 0.001f * m_sampleRate));
    for (uint32_t i = 0; i < frames; ++i) {
        const float peak = std::max(std::fabs(left[i]), std::fabs(right[i]));
        const float outL = g.delayL[g.pos], outR = g.delayR[g.pos];
        g.delayL[g.pos] = left[i];
        g.delayR[g.pos] = right[i];
        g.need[g.pos] = (peak > ceiling) ? ceiling / peak : 1.0f;
        g.pos = (g.pos + 1) % look;
        float target = 1.0f;
        for (int k = 0; k < look; ++k) target = std::min(target, g.need[k]);
        g.gain += (target < g.gain ? attack : release) * (target - g.gain);
        left[i]  = outL * g.gain;
        right[i] = outR * g.gain;
    }
}

int MagicSpatialVst::ClarityIndex() const {
    int idx = static_cast<int>(m_paramClarity * 3.0f + 0.5f);
    return std::clamp(idx, 0, kClarityCount - 1);
}

int MagicSpatialVst::FrontLiftIndex() const {
    int idx = static_cast<int>(m_paramFrontLift * 3.0f + 0.5f);
    return std::clamp(idx, 0, kFrontLiftCount - 1);
}

int MagicSpatialVst::CentreLiftIndex() const {
    int idx = static_cast<int>(m_paramCentreLift * 3.0f + 0.5f);
    return std::clamp(idx, 0, kFrontLiftCount - 1);
}

int MagicSpatialVst::RearLeadIndex() const {
    int idx = static_cast<int>(m_paramRearLead * 3.0f + 0.5f);
    return std::clamp(idx, 0, kRearLeadCount - 1);
}

// Designs the front and centre lifts' filters for the present choices. Their
// state is kept across a change, so turning a dial does not click.
void MagicSpatialVst::UpdateSpeakerLifts() {
    const int front = FrontLiftIndex();
    if (front != m_frontLiftApplied) {
        const float scale = kFrontLiftScale[front];
        for (auto& side : m_frontLift) {
            side[0].SetCoeffs(DesignPeaking(kFrontLiftPeakHz, kFrontLiftPeakQ, kFrontLiftPeakDb * scale, m_sampleRate));
            side[1].SetCoeffs(DesignHighShelf(kFrontLiftShelfHz, kFrontLiftShelfDb * scale, m_sampleRate));
        }
        m_frontLiftApplied = front;
    }
    const int centre = CentreLiftIndex();
    if (centre != m_centreLiftApplied) {
        const float scale = kFrontLiftScale[centre];
        m_centreLift[0].SetCoeffs(DesignPeaking(kCentreLiftPeakHz, kCentreLiftPeakQ, kCentreLiftPeakDb * scale, m_sampleRate));
        m_centreLift[1].SetCoeffs(DesignHighShelf(kCentreLiftShelfHz, kCentreLiftShelfDb * scale, m_sampleRate));
        m_centreLiftApplied = centre;
    }
}

void MagicSpatialVst::ApplyFrontLift(int which, float* buf, uint32_t frames) {
    ApplyLift(m_frontLift[which], m_frontLiftGuard[which], FrontLiftIndex() != 0, buf, frames);
}

void MagicSpatialVst::ApplyCentreLift(float* buf, uint32_t frames) {
    ApplyLift(m_centreLift, m_centreLiftGuard, CentreLiftIndex() != 0, buf, frames);
}

// Applies a fixed speaker lift, a peak and a shelf, to buf. What the filters
// add is held back, sample by sample, wherever the sum would pass
// kClarityCeiling, and let back in over kClarityGuardMs; what the speaker
// would have played without the lift is never turned down.
void MagicSpatialVst::ApplyLift(BiquadFilter* pair, float& guardState, bool on, float* buf, uint32_t frames) {
    pair[0].Process(buf, m_sFrontLift.data(), frames);
    pair[1].Process(m_sFrontLift.data(), m_sFrontLift.data(), frames);
    if (!on) return;   // the filters still run, so switching on does not click
    const float recover = 1.0f - std::exp(-1.0f / (kClarityGuardMs * 0.001f * m_sampleRate));
    float guard = guardState;
    for (uint32_t i = 0; i < frames; ++i) {
        const float x = buf[i];
        const float add = m_sFrontLift[i] - x;
        guard += recover * (1.0f - guard);
        const float over = std::fabs(x + add * guard) - kClarityCeiling;
        if (over > 0.0f && std::fabs(add) > 1e-9f) {
            const float room = std::max(0.0f, kClarityCeiling - std::fabs(x));
            guard = std::min(guard, room / std::fabs(add));
        }
        buf[i] = x + add * guard;
    }
    guardState = guard;
}

// Adds the presence band of buf back to it, scaled by the lift already worked
// out for each sample of this block in m_sClarityGain. The band is a bandpass
// with unity gain and zero phase at its centre, so the sum is a peaking lift
// and takes nothing away either side of it.
void MagicSpatialVst::ApplyClarity(int which, float* buf, uint32_t frames) {
    m_clarityBand[which].Process(buf, m_sClarityBand.data(), frames);
    if (ClarityIndex() == 0) return;   // the filters still run, so switching on does not click
    const float recover = 1.0f - std::exp(-1.0f / (kClarityGuardMs * 0.001f * m_sampleRate));
    float guard = m_clarityGuard[which];
    for (uint32_t i = 0; i < frames; ++i) {
        const float x = buf[i];
        const float add = m_sClarityBand[i] * m_sClarityGain[i];
        guard += recover * (1.0f - guard);
        const float over = std::fabs(x + add * guard) - kClarityCeiling;
        if (over > 0.0f && std::fabs(add) > 1e-9f) {
            // The most of the added part that fits under the ceiling, or
            // none of it where the signal is over the ceiling by itself.
            const float room = std::max(0.0f, kClarityCeiling - std::fabs(x));
            guard = std::min(guard, room / std::fabs(add));
        }
        buf[i] = x + add * guard;
    }
    m_clarityGuard[which] = guard;
}

int MagicSpatialVst::RearLevelIndex() const {
    int idx = static_cast<int>(m_paramRears * 4.0f + 0.5f);
    return std::clamp(idx, 0, kRearLevelCount - 1);
}

float MagicSpatialVst::GetParameter(VstInt32 index) {
    switch (index) {
    case 0: return m_paramMode;
    case 1: return m_paramSpeakers;
    case 2: return m_paramSurroundPos;
    case 3: return m_paramMasterGain;
    case 4: return m_paramLfeCut;
    case 5: return m_paramSubLevel;
    case 6: return m_paramBassMgmt;
    case 7: return m_paramHeights;
    case 8: return m_paramRears;
    case 9: return m_paramMonitor;
    case 10: return m_paramClarity;
    case 11: return m_paramFrontLift;
    case 12: return m_paramCentreLift;
    case 13: return m_paramRearLead;
    default: return 0.0f;
    }
}

float MagicSpatialVst::MasterGainLinear() const {
    return std::pow(10.0f, GainNormToDb(m_paramMasterGain) / 20.0f);
}

void MagicSpatialVst::ApplyMasterGainToOutputs(float** outputs, VstInt32 sampleFrames) {
    const float g = MasterGainLinear();
    if (g == 1.0f) return;  // unity — nothing to do
    for (int ch = 0; ch < kNumOutputs; ++ch) {
        float* out = outputs[ch];
        if (!out) continue;
        for (VstInt32 i = 0; i < sampleFrames; ++i) out[i] *= g;
    }
}



// --- Processing ---

void MagicSpatialVst::ApplySurroundPositionOverride() {
    // Only applies for 5.1 / 5.1.2 / 5.1.4 layouts where the user might have
    // physical surrounds at the back rather than the side. For 7.1.x layouts
    // the user has both side AND back physical speakers, so the OBJ_SIDE_*
    // objects rightly belong at ±90° (default).
    SpeakerLayout sl = SpeakerLayoutFromParam();
    bool isFiveOne = (sl == SpeakerLayout::Layout_51 ||
                      sl == SpeakerLayout::Layout_512 ||
                      sl == SpeakerLayout::Layout_514);
    bool wantsRear = (m_paramSurroundPos >= 0.5f);
    if (isFiveOne && wantsRear) {
        // Move OBJ_SIDE_* to the back-surround coordinates so the Dolby
        // renderer routes "side" content onto the user's physical rear pair.
        m_spatialWriter.SetObjectPosition(SpatialObjectWriter::OBJ_SIDE_LEFT,  -0.707f, 0.0f, 0.707f);
        m_spatialWriter.SetObjectPosition(SpatialObjectWriter::OBJ_SIDE_RIGHT,  0.707f, 0.0f, 0.707f);
    }
    // Else: leave at whatever defaults were last applied (±1.0, 0, 0 by ITU).
}

SpeakerLayout MagicSpatialVst::SpeakerLayoutFromParam() const {
    // Combo encoding: sel * 0.15 → 0.0, 0.15, 0.30, 0.45, 0.60, 0.75, 0.90.
    // Decode at the midpoints.
    if      (m_paramSpeakers < 0.075f) return SpeakerLayout::Layout_20;
    else if (m_paramSpeakers < 0.225f) return SpeakerLayout::Layout_51;
    else if (m_paramSpeakers < 0.375f) return SpeakerLayout::Layout_512;
    else if (m_paramSpeakers < 0.525f) return SpeakerLayout::Layout_514;
    else if (m_paramSpeakers < 0.675f) return SpeakerLayout::Layout_71;
    else if (m_paramSpeakers < 0.825f) return SpeakerLayout::Layout_712;
    else                               return SpeakerLayout::Layout_714;
}

void MagicSpatialVst::ZeroUnusedChannels(float** outputs, VstInt32 sampleFrames, SpeakerLayout layout) {
    auto zeroChannel = [&](int ch) {
        std::memset(outputs[ch], 0, static_cast<size_t>(sampleFrames) * sizeof(float));
    };

    switch (layout) {
    case SpeakerLayout::Layout_20:
        // Headphones: fold all channels down into FL/FR, then zero the rest.
        // Mix center, surrounds, backs, and heights into the front pair.
        for (VstInt32 i = 0; i < sampleFrames; ++i) {
            outputs[CH_FL][i] += outputs[CH_C][i]   * 0.707f
                              +  outputs[CH_SL][i]  * 0.5f
                              +  outputs[CH_BL][i]  * 0.35f
                              +  outputs[CH_TFL][i] * 0.35f
                              +  outputs[CH_TBL][i] * 0.25f
                              +  outputs[CH_LFE][i] * 0.5f;
            outputs[CH_FR][i] += outputs[CH_C][i]   * 0.707f
                              +  outputs[CH_SR][i]  * 0.5f
                              +  outputs[CH_BR][i]  * 0.35f
                              +  outputs[CH_TFR][i] * 0.35f
                              +  outputs[CH_TBR][i] * 0.25f
                              +  outputs[CH_LFE][i] * 0.5f;
        }
        // Zero everything except FL/FR
        for (int ch = CH_C; ch < kAtmosChannelCount; ++ch) {
            zeroChannel(ch);
        }
        break;
    case SpeakerLayout::Layout_51:
        zeroChannel(CH_BL);
        zeroChannel(CH_BR);
        zeroChannel(CH_TFL);
        zeroChannel(CH_TFR);
        zeroChannel(CH_TBL);
        zeroChannel(CH_TBR);
        break;
    case SpeakerLayout::Layout_512:
        zeroChannel(CH_BL);
        zeroChannel(CH_BR);
        zeroChannel(CH_TBL);
        zeroChannel(CH_TBR);
        break;
    case SpeakerLayout::Layout_514:
        zeroChannel(CH_BL);
        zeroChannel(CH_BR);
        break;
    case SpeakerLayout::Layout_71:
        zeroChannel(CH_TFL);
        zeroChannel(CH_TFR);
        zeroChannel(CH_TBL);
        zeroChannel(CH_TBR);
        break;
    case SpeakerLayout::Layout_712:
        zeroChannel(CH_TBL);
        zeroChannel(CH_TBR);
        break;
    case SpeakerLayout::Layout_714:
        break;
    }
}

void MagicSpatialVst::ProcessReplacing(float** inputs, float** outputs, VstInt32 sampleFrames) {
    if (sampleFrames <= 0) return;

    // Safety net: if the host never sent effMainsChanged(resume), start the
    // writer on the first real audio block. Only this (the audio-engine)
    // instance ever reaches here; the editor instance does not process audio.
    EnsureSpatialWriterStarted();

    // --- Crackle defenses on audio-thread entry ---
    //
    // 1) Enable flush-to-zero (FTZ) and denormals-are-zero (DAZ) on the SSE
    //    control register. Our IIR-heavy pipeline (correlation/transient/
    //    surround-weight/balance/brightness/pitch smoothers, decorrelator
    //    allpass cascades, biquad lowpass) can decay state values into
    //    subnormal float range during quiet passages. Subnormals stall the
    //    CPU by orders of magnitude, which causes the audio thread to miss
    //    deadlines and produces random per-session crackling. Setting this
    //    once per block is enough — the bits persist for the thread.
    _mm_setcsr(_mm_getcsr() | 0x8040u);

    // 2) Defensively sanitize inputs: replace any NaN/Inf samples with 0.
    //    A misbehaving upstream (or a glitched device) can inject non-finite
    //    floats which would then poison every IIR filter state in our chain
    //    permanently for the session. We modify in place since VST2 input
    //    buffers are owned by the host per-block and not re-read after we
    //    return. Cost ~12·blockSize cheap branches per block — negligible.
    for (int ch = 0; ch < kNumInputs; ++ch) {
        float* in = inputs[ch];
        if (!in) continue;
        for (VstInt32 i = 0; i < sampleFrames; ++i) {
            if (!std::isfinite(in[i])) in[i] = 0.0f;
        }
    }

    // Hand the master gain to the spatial writer for this block. It applies it
    // (with soft-clip) to every object's audio inside SubmitObjectAudio. The
    // channel-based paths below apply the same gain to their outputs directly.
    m_spatialWriter.SetMasterGain(MasterGainLinear());

    // Detect input layout first — needed to decide spatial vs channel path.
    // In Auto mode, apply hysteresis: the committed layout only changes after
    // the raw detection has consistently reported a new value for N blocks.
    // This absorbs transient silences and prevents rapid ping-pong between
    // the stereo DSP path and the multichannel bed path, which would
    // otherwise cause DSP-state discontinuities audible as crackling.
    InputLayout targetLayout;
    if (m_paramMode < 0.125f) {
        InputLayout raw = DetectLayoutFromInputs(inputs, sampleFrames);
        // Evidence required before committing. Dropping to a smaller layout
        // (7.1 to 5.1 as much as anything to stereo) needs the long grace
        // period; growing into a larger one keeps the short one.
        auto holdSamplesFor = [&](InputLayout candidate) {
            int ms = (candidate < m_committedLayout)
                         ? kLayoutReleaseHoldMs
                         : kLayoutHysteresisMs;
            return static_cast<int>(m_sampleRate * ms / 1000.0f);
        };
        if (raw == m_committedLayout) {
            // Raw matches the committed layout — reset any pending change.
            m_pendingLayout = raw;
            m_pendingSamples = 0;
        } else if (raw == m_pendingLayout) {
            // Consistent with what we're watching — accumulate evidence in
            // samples (time-based, so responsiveness is stable across host
            // block sizes).
            m_pendingSamples += sampleFrames;
            if (m_pendingSamples >= holdSamplesFor(m_pendingLayout)) {
                m_committedLayout = m_pendingLayout;
                m_pendingSamples = 0;
            }
        } else {
            // A third value appeared — reset and start counting from this one.
            m_pendingLayout = raw;
            m_pendingSamples = sampleFrames;
        }
        targetLayout = m_committedLayout;
    }
    else if (m_paramMode < 0.375f) {
        targetLayout = InputLayout::Stereo;
    }
    else if (m_paramMode < 0.625f) {
        targetLayout = InputLayout::Surround51;
    }
    else if (m_paramMode < 0.875f) {
        targetLayout = InputLayout::Surround71;
    }
    else {
        targetLayout = InputLayout::Passthrough;
    }

    LogRenderState(targetLayout);

    // --- Spatial-object mode dispatch ---
    //
    // The stereo path runs heavy DSP (spectral separator + multiband +
    // decorrelation), writes spatial objects and is gated independently so it
    // can also fall back to channel output during writer warmup. The
    // multichannel path writes no objects: it hands the source's channels to
    // the endpoint's channel bed. It engages when the writer is active;
    // otherwise it falls through to the existing m_engine channel path below.

    // 1) Stereo input → spatial DSP path (always enters in Auto/Stereo mode;
    //    has its own internal channel-output fallback for writer warmup).
    if (targetLayout == InputLayout::Stereo &&
        (m_paramMode < 0.125f || m_paramMode < 0.375f)) { // Auto or Stereo
        ProcessSpatialObjects(inputs, outputs, sampleFrames);

        if (m_spatialWriter.IsActive()) {
            for (int ch = 0; ch < kAtmosChannelCount; ++ch) {
                std::memset(outputs[ch], 0, sampleFrames * sizeof(float));
            }
        } else {
            // Writer still warming up — ProcessSpatialObjects wrote a channel
            // fallback into outputs, so apply the master gain to it here.
            ApplyMasterGainToOutputs(outputs, sampleFrames);
        }
        return;
    }

    // 2) Multichannel input → channel-bed path (only when writer ready).
    //    Each channel leaves on its own output, as it would with the plugin
    //    absent. Zero added latency, no remixing beyond bass management —
    //    the renderer folds the bed onto the physical speakers. Falls through
    //    to m_engine if the writer is inactive.
    if ((targetLayout == InputLayout::Surround51 ||
         targetLayout == InputLayout::Surround71 ||
         targetLayout == InputLayout::Passthrough) &&
        m_spatialWriter.IsActive()) {
        ProcessMultichannelBed(inputs, outputs, sampleFrames, targetLayout);
        ApplyMasterGainToOutputs(outputs, sampleFrames);
        return;
    }

    if (!m_engineInitialized || targetLayout != m_currentLayout) {
        m_currentLayout = targetLayout;
        m_engine.Initialize(
            m_currentLayout,
            static_cast<uint32_t>(m_sampleRate),
            static_cast<uint32_t>(m_blockSize));
        m_engineInitialized = true;
    }

    int inputChCount;
    switch (m_currentLayout) {
    case InputLayout::Stereo:      inputChCount = 2;  break;
    case InputLayout::Surround51:  inputChCount = 6;  break;
    case InputLayout::Surround71:  inputChCount = 8;  break;
    case InputLayout::Passthrough: inputChCount = 12; break;
    default:                       inputChCount = 2;  break;
    }

    m_engine.Process(
        const_cast<const float* const*>(inputs),
        inputChCount,
        static_cast<uint32_t>(sampleFrames),
        outputs);

    // Zero channels with no physical speakers (fallback channel-based path)
    ZeroUnusedChannels(outputs, sampleFrames, SpeakerLayoutFromParam());

    // Master gain on the channel-based output (the spatial paths apply it via
    // the writer instead, and have already returned by this point).
    ApplyMasterGainToOutputs(outputs, sampleFrames);
}

InputLayout MagicSpatialVst::DetectLayoutFromInputs(float** inputs, VstInt32 sampleFrames) {
    auto hasSignal = [&](int channel) -> bool {
        if (channel >= kNumInputs) return false;
        float energy = 0.0f;
        int step = std::max(1, sampleFrames / 64);
        for (VstInt32 i = 0; i < sampleFrames; i += step) {
            energy += inputs[channel][i] * inputs[channel][i];
        }
        // Threshold must be well above E-APO residual noise on unused channels.
        // 1e-4 ≈ -40 dBFS — real audio signals are far above this.
        return energy > 1e-4f;
    };

    if (hasSignal(8) || hasSignal(9) || hasSignal(10) || hasSignal(11)) {
        return InputLayout::Passthrough;
    }
    if (hasSignal(6) || hasSignal(7)) {
        return InputLayout::Surround71;
    }
    if (hasSignal(2) || hasSignal(3) || hasSignal(4) || hasSignal(5)) {
        return InputLayout::Surround51;
    }
    return InputLayout::Stereo;
}

void MagicSpatialVst::UpdateEngine() {
    m_engineInitialized = false;
}

// E-APO's Configuration Editor runs the whole filter chain in its own process
// for the analysis panel, so it does process audio, and its instance used to
// start a writer of its own. Two writers on one endpoint take turns seizing
// the single spatial stream, each seizure reads as an endpoint change to the
// other, E-APO recreates the chain on every change, and the two chase each
// other several times a second until the audio service gives out. The
// editor's instance gets the channel fallback instead, which is all the
// analysis panel needs.
static bool IsEapoToolProcess() {
    wchar_t path[MAX_PATH];
    DWORD len = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return false;
    const wchar_t* name = path;
    for (const wchar_t* p = path; *p; ++p) {
        if (*p == L'\\' || *p == L'/') name = p + 1;
    }
    return _wcsicmp(name, L"Editor.exe") == 0 || _wcsicmp(name, L"Benchmark.exe") == 0;
}

void MagicSpatialVst::EnsureSpatialWriterStarted() {
    // compare_exchange ensures exactly one spawn even if effMainsChanged and
    // ProcessReplacing race on the first block. Initialize() itself is also
    // idempotent, but the atomic keeps us from ever calling it twice.
    bool expected = false;
    if (m_spatialInitAttempted.compare_exchange_strong(expected, true)) {
        if (IsEapoToolProcess()) {
            LogMsg("Spatial writer withheld: E-APO tool process, channel fallback only\n");
            return;
        }
        m_spatialWriter.Initialize();
        LogMsg("Spatial writer started\n");
    }
}

void MagicSpatialVst::EditorRedraw() {
    // No longer needed — controls handle themselves
}

void MagicSpatialVst::InitSpatialDsp() {
    if (m_spatialDspInitialized) return;

    float sr = m_sampleRate;
    uint32_t maxFrames = static_cast<uint32_t>(m_blockSize);

    m_spatialSeparator.Initialize(sr, maxFrames);
    m_spatialSplitter.Initialize(sr, maxFrames);
    m_ambSplitter.Initialize(sr, maxFrames);
    m_sAmbSrcL.resize(maxFrames); m_sAmbSrcR.resize(maxFrames);
    for (auto& v : m_sAmbBandL) v.resize(maxFrames);
    for (auto& v : m_sAmbBandR) v.resize(maxFrames);
    for (auto& v : m_sSideL) v.resize(maxFrames);
    for (auto& v : m_sSideR) v.resize(maxFrames);
    {
        const size_t ring = static_cast<size_t>(kRearLeadMs[kRearLeadCount - 1] * 0.001f * sr) + 2;
        for (auto& d : m_leadObject) d.Resize(ring);
        for (auto& d : m_leadBody) d.Resize(ring);
        for (auto& d : m_leadSnap) d.Resize(ring);
        for (auto& d : m_leadLow) d.Resize(ring);
        const auto lp = DesignLowpass(kRearLeadSplitHz, sr);
        const auto hp = DesignHighpass(kRearLeadSplitHz, sr);
        for (int i = 0; i < 4; ++i) {
            for (auto& f : m_leadLp[i]) { f.SetCoeffs(lp); f.Reset(); }
            for (auto& f : m_leadHp[i]) { f.SetCoeffs(hp); f.Reset(); }
        }
        m_sLead.resize(maxFrames);
        m_sLeadLow.resize(maxFrames);
    }
    m_spatialCorrelation.Initialize(sr);
    m_spatialTransients.Initialize(sr);
    for (auto& f : m_clarityBand) { f.SetCoeffs(DesignBandpass(kClarityHz, kClarityQ, sr)); f.Reset(); }
    m_sClarityGain.resize(maxFrames); m_sClarityBand.resize(maxFrames);
    m_clarityHold = m_clarityEnv = 0.0f;
    for (float& g : m_clarityGuard) g = 1.0f;
    for (auto& side : m_frontLift) { side[0].Reset(); side[1].Reset(); }
    for (auto& f : m_centreLift) f.Reset();
    m_frontLiftApplied = m_centreLiftApplied = -1;   // forces a design on the first block
    m_centreLiftGuard = 1.0f;
    m_sFrontLift.resize(maxFrames);
    for (float& g : m_frontLiftGuard) g = 1.0f;
    m_lfeCutoffApplied = 0.0f;  // forces a coefficient design on the first block
    m_mcHpOut.resize(maxFrames);
    m_mcBedSum.resize(maxFrames);

    // Every surround and height pair radiates its blend in antiphase, and a
    // symmetric pair doing so cancels at the seat wherever the two copies are
    // still in step, which is everywhere the head does not shadow: below
    // roughly 1.5 kHz the ears hear the sum of both speakers. The stock
    // presets only move phase above ~2 kHz, so with them the sides and backs
    // nulled the whole mid band at the seat (modelled at -21 dB at 200 Hz,
    // -13 at 500 and -7 at 1 kHz), leaving presence and hiss. Each pair now
    // runs a chain with one more section on the left than the right, breaks
    // interleaved, so the two chains sit close to 180 degrees apart from
    // below the pair's wash corner upward; with the inversion the copies add
    // at the seat through the mid range (+3 dB over an uncorrelated pair, no
    // null anywhere the head does not shadow). Held 180 degrees apart at
    // every frequency, though, the two speakers of a pair play the SAME
    // signal, treble included, and a coherent treble phantom from behind and
    // above was heard as the whole image lifting and brightening. The stock
    // presets had left the treble diffuse, so each pair keeps a small delay
    // offset (four samples on the surrounds, six on the heights): measured
    // on the real chains the seat sum stays within 1 dB of coherent to
    // 2 kHz and is uncorrelated by 3 kHz, with the first seat null at 6 kHz
    // (4 kHz for the heights), above the head shadow where the ears hear
    // each speaker on its own.
    //
    // The sides and backs share one design and one delay, since on a 5.1
    // layout both land on the same rear speakers, and identical chains let
    // the two blends simply sum there rather than comb. The surround set is
    // designed for the 120 Hz corner; the height set holds from 150 Hz up
    // against its 100 Hz corner, which was the design accepted for the
    // top-front pair.
    {
        static constexpr float kSurroundBreaksL[6] = {55.0f, 55.0f, 340.0f, 990.0f, 4110.0f, 9340.0f};
        static constexpr float kSurroundBreaksR[5] = {185.0f, 215.0f, 1150.0f, 3750.0f, 9805.0f};
        static constexpr float kHeightBreaksL[5] = {120.0f, 300.0f, 750.0f, 2340.0f, 4960.0f};
        static constexpr float kHeightBreaksR[4] = {390.0f, 1050.0f, 2900.0f, 6870.0f};
        float sl[6], srr[5], hl[5], hr[4];
        for (int c = 0; c < 6; ++c) sl[c]  = AllpassCoeffForBreakHz(kSurroundBreaksL[c], sr);
        for (int c = 0; c < 5; ++c) srr[c] = AllpassCoeffForBreakHz(kSurroundBreaksR[c], sr);
        for (int c = 0; c < 5; ++c) hl[c]  = AllpassCoeffForBreakHz(kHeightBreaksL[c], sr);
        for (int c = 0; c < 4; ++c) hr[c]  = AllpassCoeffForBreakHz(kHeightBreaksR[c], sr);
        m_spatialDecorr[0].Initialize(sl, 6, 7);    // SL
        m_spatialDecorr[1].Initialize(srr, 5, 11);  // SR
        m_spatialDecorr[2].Initialize(sl, 6, 7);    // BL
        m_spatialDecorr[3].Initialize(srr, 5, 11);  // BR
        m_spatialDecorr[4].Initialize(hl, 5, 23);   // TFL
        m_spatialDecorr[5].Initialize(hr, 4, 29);   // TFR
        m_spatialDecorr[6].Initialize(sl, 6, 23);   // TBL
        m_spatialDecorr[7].Initialize(srr, 5, 29);  // TBR
    }

    // Pre-allocate all scratch buffers (#1: no heap allocation on audio thread)
    for (int b = 0; b < 4; ++b) {
        m_sBandL[b].resize(maxFrames);
        m_sBandR[b].resize(maxFrames);
    }
    m_sFullMid.resize(maxFrames); m_sTransients.resize(maxFrames);
    m_sScratch.resize(maxFrames);
    m_sSurrL.resize(maxFrames); m_sSurrR.resize(maxFrames);
    m_sHeightL.resize(maxFrames); m_sHeightR.resize(maxFrames);
    m_sAmbL.resize(maxFrames); m_sAmbR.resize(maxFrames);
    m_sDelayedL.resize(maxFrames); m_sDelayedR.resize(maxFrames);
    m_sCenter.resize(maxFrames);
    m_sResidualL.resize(maxFrames); m_sResidualR.resize(maxFrames);
    m_sWashLow.resize(maxFrames); m_sWashLowHeight.resize(maxFrames);
    m_sSubOut.resize(maxFrames);
    m_sWashBody.resize(maxFrames);
    {
        m_heightSideTransients.Initialize(sr);
        m_sSideTransients.resize(maxFrames);
        const int look = std::max(1, static_cast<int>(kHeightLookaheadMs * 0.001f * sr + 0.5f));
        for (auto& ring : m_heightLook) ring.assign(look, 0.0f);
        m_heightLookPos = 0;
        const int guardLook = std::max(1, static_cast<int>(kHeightGuardLookMs * 0.001f * sr + 0.5f));
        for (auto& g : m_heightGuard) {
            g.delayL.assign(guardLook, 0.0f);
            g.delayR.assign(guardLook, 0.0f);
            g.need.assign(guardLook, 1.0f);
            g.pos = 0;
            g.gain = 1.0f;
        }
        m_heightDuckEnv = 0.0f;
    }

    // Timing-test sweep: linear in frequency under a Hann window.
    {
        const int len = static_cast<int>(kTestSweepMs * sr / 1000.0f + 0.5f);
        m_testSweep.assign(len, 0.0f);
        const double T = static_cast<double>(len) / sr;
        const double rate = (kTestSweepHiHz - kTestSweepLoHz) / T;
        for (int i = 0; i < len; ++i) {
            const double t = static_cast<double>(i) / sr;
            const double phase = 2.0 * 3.14159265358979323846 * (kTestSweepLoHz * t + 0.5 * rate * t * t);
            const double window = 0.5 - 0.5 * std::cos(2.0 * 3.14159265358979323846 * i / (len - 1));
            m_testSweep[i] = static_cast<float>(kTestLevel * window * std::sin(phase));
        }
    }

    // Wash bass management. Fixed corners that track the surround and height
    // speakers' own crossovers, not the fronts' LfeCut selector.
    {
        const auto washHp   = DesignHighpass(kWashCutHz, sr);
        const auto washLp   = DesignLowpass(kWashCutHz, sr);
        const auto heightHp = DesignHighpass(kHeightCutHz, sr);
        const auto heightLp = DesignLowpass(kHeightCutHz, sr);
        for (int obj = 0; obj < 8; ++obj)
            for (auto& f : m_washHp[obj]) f.SetCoeffs(obj >= 4 ? heightHp : washHp);
        for (auto& f : m_washLp) f.SetCoeffs(washLp);
        for (auto& f : m_washLpHeight) f.SetCoeffs(heightLp);
    }

    // --- Feature 1: Early-reflection pre-delay (kRearPreDelayMs) ---
    m_rearDelayLength = static_cast<int>(sr * static_cast<float>(kRearPreDelayMs) / 1000.0f);
    if (m_rearDelayLength > kRearPreDelayMaxSamples)
        m_rearDelayLength = kRearPreDelayMaxSamples;
    if (m_rearDelayLength < 0)
        m_rearDelayLength = 0;
    for (int i = 0; i < 4; ++i)
        m_rearDelayRing[i].assign(m_rearDelayLength, 0.0f);
    m_rearDelaySidePos = 0;
    m_rearDelayBackPos = 0;

    // --- Feature 4: Feedback diffusion ---
    for (int i = 0; i < 4; ++i)
        m_rearDiffuser[i].Initialize(sr);

    // --- Feature 5: Low-mid envelopment feed ---
    {
        auto lp = DesignLowpass(kLowMidEnvHighHz, sr);
        for (int i = 0; i < 2; ++i) m_lowMidLp[i].SetCoeffs(lp);
        m_sLowMid.resize(maxFrames);

        // This feed is a copy of the MID, the dominant content of the mix, so
        // any audible time offset from the fronts reads as an echo rather than
        // as room body. Delays stay around a millisecond, purely to break
        // symmetry between the copies. There is no allpass stage: these
        // copies were voiced and accepted as plain delays (the allpass
        // sections they once carried were transparent, see
        // AllpassCoeffForBreakHz), and at these wavelengths coherent copies
        // are what give the body its weight at the seat.
        static constexpr float kLowMidDelayMs[8] = {
            0.7f, 1.3f, 1.6f, 1.0f, 1.4f, 0.5f, 1.8f, 0.9f
        };
        for (int i = 0; i < 8; ++i) {
            size_t delay = static_cast<size_t>(kLowMidDelayMs[i] * sr / 1000.0f + 0.5f);
            m_lowMidDecorr[i].Initialize(nullptr, 0, delay);
        }
    }

    // --- Feature 6: Transient-keyed snap feed ---
    {
        const auto hp = DesignHighpass(kLowMidEnvHighHz, sr);
        const auto lp = DesignLowpass(kSnapHighHz, sr);
        for (int i = 0; i < 2; ++i) {
            m_snapHp[i].SetCoeffs(hp);
            m_snapLp[i].SetCoeffs(lp);
        }
        m_sSnap.resize(maxFrames);

        // Breaks inside the band and delays under 1.2 ms. Chosen by search so
        // that the copies reaching a 5.1.2 or 5.1.4 seat never sum below
        // their power sum anywhere from 300 Hz to 6 kHz.
        struct SnapPreset { float delayMs; float breakHz[3]; };
        static constexpr SnapPreset kPresets[8] = {
            {1.1f, {2420.0f, 2665.0f, 3347.0f}},   // SL
            {1.0f, { 609.0f, 1351.0f, 1369.0f}},   // SR
            {1.0f, {1476.0f, 2536.0f, 3027.0f}},   // BL
            {1.0f, { 585.0f, 1548.0f, 2167.0f}},   // BR
            {0.6f, { 594.0f,  924.0f, 2854.0f}},   // TFL
            {1.1f, {1177.0f, 2557.0f, 3156.0f}},   // TFR
            {0.5f, { 551.0f,  790.0f, 2467.0f}},   // TBL
            {1.1f, { 807.0f,  892.0f, 2953.0f}},   // TBR
        };
        for (int i = 0; i < 8; ++i) {
            float coeffs[3];
            for (int c = 0; c < 3; ++c)
                coeffs[c] = AllpassCoeffForBreakHz(kPresets[i].breakHz[c], sr);
            size_t delay = static_cast<size_t>(kPresets[i].delayMs * sr / 1000.0f + 0.5f);
            m_snapDecorr[i].Initialize(coeffs, 3, delay);
        }
    }

    // --- Feature 3: Ambience bin counts per band ---
    {
        float binHz = sr / static_cast<float>(SpectralSeparator::kFftSize);
        for (int b = 0; b < 4; ++b) m_ambBinCount[b] = 0;
        for (int k = 0; k < SpectralSeparator::kNumBins; ++k) {
            float freq = static_cast<float>(k) * binHz;
            int band = (freq < 200.0f) ? 0 : (freq < 2000.0f) ? 1 : (freq < 8000.0f) ? 2 : 3;
            m_ambBinCount[band]++;
        }
    }

    m_spatialDspInitialized = true;
}

void MagicSpatialVst::ApplyLfeCutoff() {
    const float wantHz = LfeCutoffHz();
    if (wantHz == m_lfeCutoffApplied) return;
    const auto lp = DesignLowpass(wantHz, m_sampleRate);
    const auto hp = DesignHighpass(wantHz, m_sampleRate);
    for (auto& f : m_spatialLfeLowpass) f.SetCoeffs(lp);
    for (auto& pair : m_frontHp) for (auto& f : pair) f.SetCoeffs(hp);

    // The multichannel path crosses its channels at three corners, not one. In
    // every layout the plugin accepts, channels 0-2 are the front three, channel 3
    // is the source's own LFE (never filtered - it is read straight into the bed),
    // channels 4-7 are surrounds and channels 8-11 are heights. Those are the smaller
    // drivers, crossed higher, so they hand over at kWashCutHz and kHeightCutHz
    // and the remainder joins the bed, exactly as the stereo path's wash
    // objects do. Left at LfeCut they would spend excursion on notes they
    // cannot voice and give it back as intermodulation, which is heard as
    // harshness rather than bass.
    const auto washLp   = DesignLowpass(kWashCutHz, m_sampleRate);
    const auto washHp   = DesignHighpass(kWashCutHz, m_sampleRate);
    const auto heightLp = DesignLowpass(kHeightCutHz, m_sampleRate);
    const auto heightHp = DesignHighpass(kHeightCutHz, m_sampleRate);
    for (int ch = 0; ch < kNumInputs; ++ch) {
        const bool wideDriver = (ch < 4);   // fronts and the LFE slot
        const bool height = (ch >= 8);
        for (auto& f : m_mcHp[ch]) f.SetCoeffs(wideDriver ? hp : height ? heightHp : washHp);
        for (auto& f : m_mcLp[ch]) f.SetCoeffs(wideDriver ? lp : height ? heightLp : washLp);
    }
    m_lfeCutoffApplied = wantHz;
}

void MagicSpatialVst::EmitTimingTest(float** outputs, uint32_t frames) {
    static const SpatialObjectWriter::ObjectSlot kOrder[7] = {
        SpatialObjectWriter::OBJ_LEFT, SpatialObjectWriter::OBJ_RIGHT,
        SpatialObjectWriter::OBJ_VOCAL,
        SpatialObjectWriter::OBJ_SIDE_LEFT, SpatialObjectWriter::OBJ_SIDE_RIGHT,
        SpatialObjectWriter::OBJ_TOP_FRONT_L, SpatialObjectWriter::OBJ_TOP_FRONT_R
    };
    static const SpatialObjectWriter::ObjectSlot kSilent[5] = {
        SpatialObjectWriter::OBJ_SUBBASS,
        SpatialObjectWriter::OBJ_BACK_LEFT, SpatialObjectWriter::OBJ_BACK_RIGHT,
        SpatialObjectWriter::OBJ_TOP_BACK_L, SpatialObjectWriter::OBJ_TOP_BACK_R
    };
    const uint64_t slotLen = static_cast<uint64_t>(kTestSlotMs * m_sampleRate / 1000.0f + 0.5f);
    const uint64_t sweepLen = m_testSweep.size();
    float* buf = m_sScratch.data();
    for (int k = 0; k < 7; ++k) {
        for (uint32_t i = 0; i < frames; ++i) {
            const uint64_t pos = m_testPos + i;
            const uint64_t slot = (pos / slotLen) % 8;      // slot 7 is the silent marker
            const uint64_t off = pos % slotLen;
            buf[i] = (slot == static_cast<uint64_t>(k) && off < sweepLen) ? m_testSweep[off] : 0.0f;
        }
        m_spatialWriter.SubmitObjectAudio(kOrder[k], buf, frames);
    }
    std::memset(buf, 0, frames * sizeof(float));
    for (auto slot : kSilent) m_spatialWriter.SubmitObjectAudio(slot, buf, frames);
    m_testPos += frames;
    for (int ch = 0; ch < kAtmosChannelCount; ++ch) {
        std::memset(outputs[ch], 0, frames * sizeof(float));
    }
}

void MagicSpatialVst::ProcessSpatialObjects(float** inputs, float** outputs, VstInt32 sampleFrames) {
    InitSpatialDsp();
    ApplyLfeCutoff();
    const bool receiverBass = ReceiverBassMgmt();

    // Apply user's surround-position override (Side vs Rear). Cheap (2
    // SetObjectPosition calls when the override is active, zero calls when
    // not).
    ApplySurroundPositionOverride();

    if (MonitorIndex() == kMonitorTimingTest) {
        EmitTimingTest(outputs, static_cast<uint32_t>(sampleFrames));
        return;
    }

    // Feature 2: Correlation-adaptive spatial extension gain (replaces fixed
    // 0.60). Computed after per-band correlation below — declared here so it
    // is in scope for all four submit sites.
    float spatialExtGain = 0.60f; // overwritten below after corr[] is computed

    const float* inL = inputs[0];
    const float* inR = inputs[1];
    uint32_t frames = static_cast<uint32_t>(sampleFrames);

    // --- Step 0: Frequency-domain separation ---
    // Per-bin phase/amplitude mask peels the phantom centre cleanly out of the
    // stereo field without touching overlapping neighbour frequencies. All
    // downstream analysis runs on the delayed signals so nothing desyncs.
    m_spatialSeparator.Process(inL, inR, frames,
                               m_sDelayedL.data(), m_sDelayedR.data(), m_sCenter.data(),
                               m_sAmbSrcL.data(), m_sAmbSrcR.data());

    // Global output normalization: scale all three separator outputs so the
    // total acoustic energy from ~8 active speakers matches the 2-speaker
    // bypass level. Applied here at the source so every downstream path
    // (residuals, band splits, side signals, all objects) inherits the
    // attenuation automatically. Analysis passes (correlation, transients,
    // brightness, pitch) all use energy ratios and are unaffected.
    constexpr float kGlobalOutputGain = 0.65f;
    for (uint32_t i = 0; i < frames; ++i) {
        m_sDelayedL[i] *= kGlobalOutputGain;
        m_sDelayedR[i] *= kGlobalOutputGain;
        m_sCenter[i]   *= kGlobalOutputGain;
        m_sAmbSrcL[i]  *= kGlobalOutputGain;
        m_sAmbSrcR[i]  *= kGlobalOutputGain;
    }

    const float* L = m_sDelayedL.data();
    const float* R = m_sDelayedR.data();
    const float* C = m_sCenter.data();

    // Stereo bypass power for this block: what the front pair alone would have
    // put into the room. L/R already carry kGlobalOutputGain, so undo it to get
    // back to the untouched source level. This is the whole budget that the
    // fronts and the surround/height wash divide between them.
    float refEnergy = 0.0f;
    for (uint32_t i = 0; i < frames; ++i) {
        refEnergy += L[i] * L[i] + R[i] * R[i];
    }
    const float bypassPower = refEnergy / (kGlobalOutputGain * kGlobalOutputGain);

    // --- Residuals = delayed L/R, FULL (centre NOT subtracted) ---
    // The centred midrange stays on the full-range front pair (which reach
    // 65 Hz here) as a natural phantom, rather than being extracted off to the
    // thinner centre speaker — so the fronts lose no energy. The surround/height
    // feeds below are L-R differences, where centred content cancels regardless,
    // so they are unaffected by keeping the centre in the fronts.
    for (uint32_t i = 0; i < frames; ++i) {
        m_sResidualL[i] = L[i];
        m_sResidualR[i] = R[i];
    }
    const float* rL = m_sResidualL.data();
    const float* rR = m_sResidualR.data();

    // --- Multiband split on RESIDUALS ---
    float* bandL[4] = {m_sBandL[0].data(), m_sBandL[1].data(), m_sBandL[2].data(), m_sBandL[3].data()};
    float* bandR[4] = {m_sBandR[0].data(), m_sBandR[1].data(), m_sBandR[2].data(), m_sBandR[3].data()};
    m_spatialSplitter.Process(rL, rR, frames, bandL, bandR);

    // The ambience pair through the same crossovers. Where a centred source
    // rules, and everywhere below 200 Hz, ambBandL is (bandL - bandR) / 2 and
    // ambBandR its inverse.
    float* ambBandL[4] = {m_sAmbBandL[0].data(), m_sAmbBandL[1].data(),
                          m_sAmbBandL[2].data(), m_sAmbBandL[3].data()};
    float* ambBandR[4] = {m_sAmbBandR[0].data(), m_sAmbBandR[1].data(),
                          m_sAmbBandR[2].data(), m_sAmbBandR[3].data()};
    m_ambSplitter.Process(m_sAmbSrcL.data(), m_sAmbSrcR.data(), frames, ambBandL, ambBandR);

    // Aliases for readability (residual bands)
    float* bL1 = bandL[1]; float* bL2 = bandL[2]; float* bL3 = bandL[3];
    float* bR1 = bandR[1]; float* bR2 = bandR[2]; float* bR3 = bandR[3];

    // --- Per-band correlation ---
    float corr[4];
    for (int b = 0; b < 4; ++b) {
        corr[b] = m_spatialCorrelation.ProcessBand(b, bandL[b], bandR[b], frames);
    }

    // Smoothed surround weights per band: correlation-driven attenuation
    // floored at 0.5 so highly-correlated music (vocals + centred instruments)
    // still drives the surrounds at a useful level. The previous unfloored
    // mapping collapsed sw to ~0.15 for typical pop/rock and stacked on top
    // of the already-quiet side signal, leaving the rear pair barely audible.
    // The SpectralSeparator already peels the phantom centre out at the
    // source, so the gate's only remaining job is to soften any leak — a
    // half-strength floor is plenty.
    float sw[4];
    for (int b = 0; b < 4; ++b) {
        float target = 1.0f - (corr[b] + 1.0f) * 0.5f; // 0..1
        if (target < 0.5f) target = 0.5f;              // floor: never below half
        m_smoothSW[b] += kSWSmoothing * (target - m_smoothSW[b]);
        sw[b] = m_smoothSW[b];
    }

    // --- Transient detection ---
    // The detector hears the mid above 200 Hz only. On the full mid a kick's
    // thump was the largest thing in the signal, so every beat fired the duck
    // and the wash dipped in time with the sub. The duck exists to keep snare
    // cracks and plucks from echoing out of the pre-delayed surrounds, and
    // those live in the upper bands, which the residual split already holds.
    for (uint32_t i = 0; i < frames; ++i) {
        m_sFullMid[i] = (L[i] + R[i]) * 0.5f;
        m_sScratch[i] = (bL1[i] + bR1[i] + bL2[i] + bR2[i] + bL3[i] + bR3[i]) * 0.5f;
    }
    m_spatialTransients.Process(m_sScratch.data(), m_sTransients.data(), frames);

    // A second detector on the SIDE signal, for the height duck alone. The
    // one above hears the mid, and a sound in antiphase between the channels
    // has no mid at all: measured, such a sound went to the heights unducked
    // and came back from the room as loud as it arrived.
    for (uint32_t i = 0; i < frames; ++i) {
        m_sScratch[i] = (bL1[i] - bR1[i] + bL2[i] - bR2[i] + bL3[i] - bR3[i]) * 0.5f;
    }
    m_heightSideTransients.Process(m_sScratch.data(), m_sSideTransients.data(), frames);

    // --- Feature 5: body of the mid below kLowMidEnvHighHz (LR4 lowpass) ---
    // Its bottom is set later by each wash object's own corner.
    m_lowMidLp[0].Process(m_sFullMid.data(), m_sScratch.data(), frames);
    m_lowMidLp[1].Process(m_sScratch.data(), m_sLowMid.data(), frames);

    // --- Feature 6: the hits in the mid from kLowMidEnvHighHz to kSnapHighHz ---
    // Keyed by the square of the transient envelope: a hit opens it fully for
    // its first few milliseconds, while the small ratio a dense sustained
    // passage leaves on the detector is squared down to nothing.
    m_snapHp[0].Process(m_sFullMid.data(), m_sScratch.data(), frames);
    m_snapHp[1].Process(m_sScratch.data(), m_sSnap.data(), frames);
    m_snapLp[0].Process(m_sSnap.data(), m_sScratch.data(), frames);
    m_snapLp[1].Process(m_sScratch.data(), m_sSnap.data(), frames);
    for (uint32_t i = 0; i < frames; ++i) {
        const float t = m_sTransients[i];
        m_sSnap[i] *= t * t;
    }

    // --- Feature 2: Correlation-adaptive spatial extension gain ---
    // Average correlation across bands (weighted by perceptual importance) to
    // modulate how aggressively spatial content wraps the listener. Reverberant
    // recordings expand; dry studio mixes stay intimate.
    {
        float avgCorr = 0.25f * corr[0] + 0.35f * corr[1]
                      + 0.25f * corr[2] + 0.15f * corr[3];
        float targetGain = kSpatialExtGainMax
                         - (avgCorr + 1.0f) * 0.5f * (kSpatialExtGainMax - kSpatialExtGainMin);
        if (targetGain < kSpatialExtGainMin) targetGain = kSpatialExtGainMin;
        if (targetGain > kSpatialExtGainMax) targetGain = kSpatialExtGainMax;
        m_smoothSpatialExtGain += kSpatialExtGainSmoothing * (targetGain - m_smoothSpatialExtGain);
        spatialExtGain = m_smoothSpatialExtGain;
    }

    // --- Per-band wash sources (the ambience pair -> already centre-free) ---
    // All four bands precomputed so each spatial object can carry the full
    // bandwidth (and Dolby's bass management can then route low frequencies
    // to LFE / capable speakers per the user's physical layout).
    // Per-band energy balance. Every surround/height object is built from these
    // side bands, and summing their gains across all objects gives an uneven
    // per-band total that peaks hard in the 2-8 kHz presence band (~15.5) versus
    // the others (~10.5-12.3) — a built-in presence/brightness boost that reads
    // as tinny/scratchy. These factors flatten every band's aggregate spatial
    // gain to ~11.5, so the added wash is tonally neutral and the source's own
    // balance is preserved. (Derived for the 5.1.2 reference layout.)
    //
    // Bands 2 and 3 were 0.74 and 1.00 until the height blend was moved up
    // into the band an up-firing speaker can throw at the ceiling. The extra
    // the heights now carry there is taken back here, across every object, so
    // the wash's total power per band is what it was: presence moves from the
    // rear pair to the ceiling rather than being added to the room.
    constexpr float kBandBalance[4] = {1.10f, 0.94f, 0.61f, 0.97f};

    // Per-band budget: weigh each band's raw side energy against that band's own
    // bypass energy. Measured here BEFORE kBandBalance and the trim so the two
    // stay separable, and used at the end of the block to size the next one.
    float bandSideE[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    float bandBypassE[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    for (int b = 0; b < 4; ++b) {
        const float* bl = bandL[b];
        const float* br = bandR[b];
        const float* al = ambBandL[b];
        const float* ar = ambBandR[b];
        float es = 0.0f, eb = 0.0f;
        for (uint32_t i = 0; i < frames; ++i) {
            // Mean of the two sides, which for a side signal and its inverse
            // is the side energy itself.
            es += 0.5f * (al[i] * al[i] + ar[i] * ar[i]);
            eb += bl[i] * bl[i] + br[i] * br[i];
        }
        bandSideE[b] = es;
        bandBypassE[b] = eb;
    }

    for (int b = 0; b < 4; ++b) {
        const float g = kBandBalance[b] * m_washBandGain[b];
        for (uint32_t i = 0; i < frames; ++i) {
            m_sSideL[b][i] = ambBandL[b][i] * g;
            m_sSideR[b][i] = ambBandR[b][i] * g;
        }
    }
    // Every wash pair below takes its left blend from sideL and its right
    // from sideR. The right bands already carry the inversion wherever the
    // pair is side-like, so the blends are not negated again.
    float* sideL[4] = {m_sSideL[0].data(), m_sSideL[1].data(), m_sSideL[2].data(), m_sSideL[3].data()};
    float* sideR[4] = {m_sSideR[0].data(), m_sSideR[1].data(), m_sSideR[2].data(), m_sSideR[3].data()};

    // --- Feature 3: Per-band ambience factors from spectral variance ---
    float ambFactor[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    {
        const float* ambW = m_spatialSeparator.GetAmbienceWeights();
        float binHz = m_sampleRate / static_cast<float>(SpectralSeparator::kFftSize);
        float ambSum[4] = {0.f, 0.f, 0.f, 0.f};
        for (int k = 0; k < SpectralSeparator::kNumBins; ++k) {
            float freq = static_cast<float>(k) * binHz;
            int band = (freq < 200.0f) ? 0 : (freq < 2000.0f) ? 1 : (freq < 8000.0f) ? 2 : 3;
            ambSum[band] += ambW[k];
        }
        for (int b = 0; b < 4; ++b) {
            float avg = ambSum[b] / static_cast<float>(m_ambBinCount[b] > 0 ? m_ambBinCount[b] : 1);
            // Map ambience [0,1] to a boost factor [1.0, 1.3]: high ambience
            // → up to +30% more routing to spatial extension objects.
            float target = 1.0f + avg * 0.3f;
            m_smoothAmbFactor[b] += kAmbFactorSmoothing * (target - m_smoothAmbFactor[b]);
            ambFactor[b] = m_smoothAmbFactor[b];
        }
    }

    // Dynamic L/R position steering: compute energy balance on the delayed mid
    // range and slide the dominant side's object slightly further outward.
    // Base angles are the ±45° room-corner positions; the sway only ever widens
    // (at most 0.08), never narrows, so neither object drifts inward toward
    // the centre speaker's panning zone.
    float energyL = 0.0f, energyR = 0.0f;
    int step = std::max(1, sampleFrames / 64);
    for (VstInt32 i = 0; i < sampleFrames; i += step) {
        energyL += L[i] * L[i];
        energyR += R[i] * R[i];
    }
    float totalEnergy = energyL + energyR + 1e-10f;
    float rawBalance = (energyR - energyL) / totalEnergy; // -1 = all left, +1 = all right

    // One-pole smoothing so sudden panning (e.g. a hard-left effect) slides
    // the front pair across the stage rather than teleporting.
    m_smoothBalance += kBalanceSmoothing * (rawBalance - m_smoothBalance);

    float leftX  = -0.707f + std::min(0.0f, m_smoothBalance) * 0.08f;
    float rightX =  0.707f + std::max(0.0f, m_smoothBalance) * 0.08f;
    m_spatialWriter.SetObjectPosition(SpatialObjectWriter::OBJ_LEFT,  leftX,  0.0f, -0.707f);
    m_spatialWriter.SetObjectPosition(SpatialObjectWriter::OBJ_RIGHT, rightX, 0.0f, -0.707f);

    // Vocal head-lock with pitch-tracked elevation.
    //
    // Azimuth is rock-locked at 0° (centre image never wobbles). Elevation
    // instead tracks a rough fundamental-frequency estimate derived from the
    // zero-crossing rate of the spectral centre stream: low voices (narrators,
    // chest voice) sit at y=0; high voices (soprano, head voice, emphatic
    // dialogue) float slightly upward.  The distance is pulled in to z=-0.7
    // for an intimate "head in the room" feel, matching how Dolby encodes
    // dialogue objects in mixed content.
    //
    // The pitch update is energy-gated: during silence, m_smoothVocalPitch
    // holds its previous value rather than drifting back to zero, so the
    // very first syllable after a pause enters at a sensible elevation.
    {
        float centerEnergy = 0.0f;
        int crossings = 0;
        float prev = 0.0f;
        for (uint32_t i = 0; i < frames; ++i) {
            float s = C[i];
            centerEnergy += s * s;
            if ((s >= 0.0f) != (prev >= 0.0f)) ++crossings;
            prev = s;
        }

        // Gate: require at least -60 dBFS average level before trusting the ZCR.
        float meanEnergy = centerEnergy / static_cast<float>(frames);
        if (meanEnergy > 1e-6f) {
            // ZCR ≈ 2·f0 for a mostly-periodic signal. Convert to Hz and
            // divide by 2 to estimate fundamental.
            float zcr = static_cast<float>(crossings) * m_sampleRate
                      / static_cast<float>(frames);
            float estF0 = zcr * 0.5f;

            // Map [100..400] Hz → [0..1]. Below 100 Hz treats as low voice,
            // above 400 Hz as full soprano.
            float target = (estF0 - 100.0f) / 300.0f;
            if (target < 0.0f) target = 0.0f;
            if (target > 1.0f) target = 1.0f;

            m_smoothVocalPitch += kPitchSmoothing * (target - m_smoothVocalPitch);
        }

        // Subtle elevation swing up to +0.15 units, kept small so dialogue
        // never detaches from the front image.
        float vy = m_smoothVocalPitch * 0.15f;
        m_spatialWriter.SetObjectPosition(SpatialObjectWriter::OBJ_VOCAL, 0.0f, vy, -0.7f);
    }

    // Dynamic height elevation via the Pratt effect (ignored by the writer on
    // endpoints that carry the heights as static beds): bright residual content
    // floats all four overhead objects upward; dark/bass-heavy content settles
    // them back. Brightness is computed from residual band energies (band 3 /
    // total), smoothed at block rate, and mapped to an elevation angle.
    // Top-front and top-back share the same elevation but have different
    // azimuths (±30° front, ±150° back).
    float hy, hxMag, hzFront, hzBack;
    {
        float e0 = 0.0f, e1 = 0.0f, e2 = 0.0f, e3 = 0.0f;
        for (uint32_t i = 0; i < frames; ++i) {
            e0 += bandL[0][i] * bandL[0][i] + bandR[0][i] * bandR[0][i];
            e1 += bandL[1][i] * bandL[1][i] + bandR[1][i] * bandR[1][i];
            e2 += bandL[2][i] * bandL[2][i] + bandR[2][i] * bandR[2][i];
            e3 += bandL[3][i] * bandL[3][i] + bandR[3][i] * bandR[3][i];
        }
        float total = e0 + e1 + e2 + e3 + 1e-10f;
        float rawBrightness = e3 / total;

        float target = std::min(1.0f, rawBrightness * 4.0f);
        m_smoothHeightBrightness += kBrightnessSmoothing * (target - m_smoothHeightBrightness);

        constexpr float kPi = 3.14159265f;
        constexpr float kMinElevRad = 35.0f * kPi / 180.0f;
        constexpr float kMaxElevRad = 70.0f * kPi / 180.0f;
        float elev = kMinElevRad + m_smoothHeightBrightness * (kMaxElevRad - kMinElevRad);
        hy = std::sin(elev);
        float horiz = std::cos(elev);
        constexpr float kSin30 = 0.5f;
        constexpr float kCos30 = 0.8660254f;
        hxMag   = horiz * kSin30;
        hzFront = -horiz * kCos30;  // negative Z = forward
        hzBack  =  horiz * kCos30;  // positive Z = behind

        m_spatialWriter.SetObjectPosition(SpatialObjectWriter::OBJ_TOP_FRONT_L, -hxMag, hy, hzFront);
        m_spatialWriter.SetObjectPosition(SpatialObjectWriter::OBJ_TOP_FRONT_R, +hxMag, hy, hzFront);
        m_spatialWriter.SetObjectPosition(SpatialObjectWriter::OBJ_TOP_BACK_L,  -hxMag, hy, hzBack);
        m_spatialWriter.SetObjectPosition(SpatialObjectWriter::OBJ_TOP_BACK_R,  +hxMag, hy, hzBack);
    }

    // --- OBJ_SUBBASS: LR4 lowpass (LfeCutoffHz) of the DELAYED ORIGINAL mid ---
    // Level is derived rather than guessed. Bass is mono in nearly every mix,
    // so with the effect bypassed BOTH front speakers radiate it coherently and
    // the seat hears their SUM. m_sFullMid is their AVERAGE and still wears the
    // global trim, so undo both to recover the level the stereo pair delivered.
    // kBassRedirectGain then sets the bed's send level, 10 dB down to meet
    // the +10 dB the receiver gives the bed as an LFE channel. The
    // multichannel path arrives at the same place by summing its channels
    // outright, which is what this now matches: it was averaging where that
    // path sums, and ran 2.9 dB light for it.
    // Held in m_sSubOut rather than submitted here: the wash has not been built
    // yet, and its own redirected bass has to join this before the object goes.
    // With the receiver managing bass the fronts leave full range and the
    // receiver's own redirect feeds the sub, so Match sends nothing here.
    // SubLevel keeps its steps above Match as a lift: the bed carries the
    // mid's bass below LfeCut scaled by the step's surplus over unity, so it
    // adds to the receiver's redirect rather than replacing it and no corner
    // is crossed twice. The steps below Match stay silent, since nothing the
    // plugin sends can take away what the receiver redirects on its own.
    {
        const float lift = receiverBass ? std::max(SubLevelLinear() - 1.0f, 0.0f)
                                        : SubLevelLinear();
        if (lift <= 0.0f) {
            std::memset(m_sSubOut.data(), 0, frames * sizeof(float));
        } else {
            m_spatialLfeLowpass[0].Process(m_sFullMid.data(), m_sSubOut.data(), frames);
            m_spatialLfeLowpass[1].Process(m_sSubOut.data(), m_sSubOut.data(), frames);
            const float subGain = lift * (2.0f / kGlobalOutputGain)
                                * (m_spatialWriter.IsLfeBed() ? kBassRedirectGain : 1.0f);
            for (uint32_t i = 0; i < frames; ++i) m_sSubOut[i] *= subGain;
        }
    }

    // --- OBJ_VOCAL: discrete centre mixed IN ON TOP of the phantom ---
    // The fronts already carry the full centred content as a phantom (residuals
    // keep the whole L/R), and we ALSO send the extracted centre to the centre
    // speaker. In a distance-calibrated setup the centre arrives time-aligned
    // with the phantom, so it reinforces coherently — solidifying the image and
    // restoring the presence a bare phantom loses — rather than draining the
    // fronts. kCenterSend sets how much discrete centre to add.
    constexpr float kCenterSend = 0.6f;
    const MonitorGroups monitor = kMonitorGroups[MonitorIndex()];
    // Clarity's lift for each sample of this block: the transient reading,
    // held and let go over kClarityReleaseMs, eased in over kClarityAttackMs
    // so the gain does not step, and squared.
    {
        const float sr = static_cast<float>(m_sampleRate);
        const float release = std::exp(-1.0f / (kClarityReleaseMs * 0.001f * sr));
        const float attack  = 1.0f - std::exp(-1.0f / (kClarityAttackMs * 0.001f * sr));
        const float lift = std::pow(10.0f, kClarityChoicesDb[ClarityIndex()] / 20.0f) - 1.0f;
        for (uint32_t i = 0; i < frames; ++i) {
            m_clarityHold = std::max(m_sTransients[i], m_clarityHold * release);
            m_clarityEnv += attack * (m_clarityHold - m_clarityEnv);
            m_sClarityGain[i] = lift * m_clarityEnv * m_clarityEnv;
        }
    }
    UpdateSpeakerLifts();
    // Rear lead: every object but the surrounds leaves through here, held
    // back by the chosen time. The delay lines run at zero delay too, so that
    // a change of the setting finds them full.
    const size_t leadSamples =
        static_cast<size_t>(kRearLeadMs[RearLeadIndex()] * 0.001f * m_sampleRate + 0.5f);
    auto submitLate = [&](SpatialObjectWriter::ObjectSlot slot, const float* buf) {
        m_leadObject[slot].Process(buf, m_sLead.data(), frames, leadSamples);
        m_spatialWriter.SubmitObjectAudio(slot, m_sLead.data(), frames);
    };
    // The surrounds' ambience blend, before its chain: the part below the
    // split is held back with everything else and only the rest runs ahead.
    // With no lead the blend is left exactly as it was.
    auto holdLowBack = [&](int idx, float* buf) {
        if (leadSamples == 0) return;
        float* low = m_sLeadLow.data();
        m_leadLp[idx][0].Process(buf, low, frames);
        m_leadLp[idx][1].Process(low, low, frames);
        m_leadLow[idx].Process(low, low, frames, leadSamples);
        m_leadHp[idx][0].Process(buf, buf, frames);
        m_leadHp[idx][1].Process(buf, buf, frames);
        for (uint32_t i = 0; i < frames; ++i) buf[i] += low[i];
    };
    for (uint32_t i = 0; i < frames; ++i) m_sScratch[i] = C[i] * kCenterSend * monitor.centre;
    ApplyCentreLift(m_sScratch.data(), frames);
    ApplyClarity(2, m_sScratch.data(), frames);
    submitLate(SpatialObjectWriter::OBJ_VOCAL, m_sScratch.data());

    // --- OBJ_LEFT / OBJ_RIGHT: full delayed L/R, level-restored ---
    // The direct front content carries the midrange core but inherits the
    // global trim, which would leave the mids recessed behind the surround
    // wash. kFrontGain lifts them back out. Undoing the trim outright would put
    // the fronts at the full bypass level and leave the wash nothing to add but
    // surplus; the square root of kDirectShare holds them a shade under it
    // instead, so the wash fits inside the budget rather than beyond it.
    // Applied in place AFTER the band split, so the surround/height feeds
    // (already derived) keep their balance - only the fronts move.
    const float kFrontGain = (1.0f / kGlobalOutputGain) * std::sqrt(kDirectShare);
    for (uint32_t i = 0; i < frames; ++i) {
        m_sResidualL[i] *= kFrontGain;
        m_sResidualR[i] *= kFrontGain;
    }
    // Hand everything below LfeCut to the sub, whose lowpass is complementary
    // to this highpass, so the fronts play down to their own limit and no
    // further and each frequency is reproduced exactly once.
    if (!receiverBass) {
        for (auto& f : m_frontHp[0]) f.Process(m_sResidualL.data(), m_sResidualL.data(), frames);
        for (auto& f : m_frontHp[1]) f.Process(m_sResidualR.data(), m_sResidualR.data(), frames);
    }
    ApplyFrontLift(0, m_sResidualL.data(), frames);
    ApplyFrontLift(1, m_sResidualR.data(), frames);
    ApplyClarity(0, m_sResidualL.data(), frames);
    ApplyClarity(1, m_sResidualR.data(), frames);
    if (monitor.front == 0.0f) {
        std::memset(m_sResidualL.data(), 0, frames * sizeof(float));
        std::memset(m_sResidualR.data(), 0, frames * sizeof(float));
    }
    submitLate(SpatialObjectWriter::OBJ_LEFT, rL);
    submitLate(SpatialObjectWriter::OBJ_RIGHT, rR);

    // Every surround and height object leaves through here. Its untouched power
    // is accumulated to size the NEXT block's share, and the ratio the previous
    // block arrived at is applied on the way out. One block of lag on a value
    // already smoothed over half a second is inaudible.
    float washRawEnergy = 0.0f;
    const float washGain = m_washNormGain;
    const float heightLevel = HeightLevelLinear();
    const float rearLevel = RearLevelLinear();
    std::memset(m_sWashLow.data(), 0, frames * sizeof(float));
    std::memset(m_sWashLowHeight.data(), 0, frames * sizeof(float));
    // Energy is taken BEFORE the highpass on purpose. The redirected bass still
    // reaches the room, by way of the sub, so it remains the wash's to pay for.
    // Measuring after the cut would have the normalizer read a quieter wash and
    // open it up to fill the budget, making the surrounds brighter for exactly
    // the change meant to settle them.
    //
    // The low-mid body joins here, between the redirect and the corner: a
    // decorrelated copy of the mid, in phase, at lowMidGain. It is added after
    // the pre-delay and diffuser (it must arrive with the fronts, and must not
    // be combed by the diffuser's short delays) and is not transient-ducked
    // (a kick from behind reinforces rather than echoes). The corner then
    // sets its bottom, and it is counted in the budget but kept off the sub.
    //
    // The snap feed joins at the same point and for the same reasons; it is
    // scaled by the same height factor as the low-mid feed so the two meet at
    // kLowMidEnvHighHz at matching weight on every object.
    auto submitWash = [&](SpatialObjectWriter::ObjectSlot slot, float* buf, int idx,
                          float lowMidGain, float snapGain, bool submit = true) {
        float* low = (idx >= 4) ? m_sWashLowHeight.data() : m_sWashLow.data();
        if (!receiverBass) {
            for (uint32_t i = 0; i < frames; ++i) low[i] += buf[i] * washGain;
        }
        m_lowMidDecorr[idx].Process(m_sLowMid.data(), m_sScratch.data(), frames);
        if (receiverBass) {
            // The receiver redirects whatever bass reaches this object, and
            // six coherent copies of the mid's bass would land on the sub on
            // top of the fronts' own. The body feed alone takes the corner,
            // and only one stage of it: the receiver's own highpass on a
            // Small speaker is a second-order Butterworth (the THX recipe,
            // 12 dB/oct up, 24 dB/oct down to the sub), so this stage and
            // the receiver's together form exactly the LR4 the Plugin path
            // applies. Both stages here would leave the feed 12 dB down at
            // the corner and 3 dB down at 150 Hz, which is the very body
            // the feed exists to supply.
            m_washHp[idx][0].Process(m_sScratch.data(), m_sScratch.data(), frames);
        }
        const float g = lowMidGain * spatialExtGain * ambFactor[1];
        float* body = m_sWashBody.data();
        for (uint32_t i = 0; i < frames; ++i) body[i] = m_sScratch[i] * g;
        m_snapDecorr[idx].Process(m_sSnap.data(), m_sScratch.data(), frames);
        // Rear lead: in the surround objects the body and snap feeds stay in
        // step with the fronts, and only the ambience runs ahead. The height
        // objects are held back whole when they are sent.
        if (idx < 4) {
            m_leadBody[idx].Process(body, body, frames, leadSamples);
            m_leadSnap[idx].Process(m_sScratch.data(), m_sScratch.data(), frames, leadSamples);
        }
        // The body feed is kept out of reach of the Heights level. Run on the
        // owner's reference track, the heights were at their loudest from
        // 126 to 317 Hz, which was this feed doubled by the level, and that
        // is the one range an up-firing driver cannot throw at the ceiling:
        // it only comes out of the boxes. It is divided by the level here so
        // that the multiply at the end leaves it where it was voiced. The
        // energy is counted with it at that voiced level.
        const float bodyScale = (idx >= 4) ? 1.0f / heightLevel : 1.0f;
        for (uint32_t i = 0; i < frames; ++i) {
            const float snap = m_sScratch[i] * snapGain;
            const float whole = buf[i] + body[i] + snap;
            washRawEnergy += whole * whole;
            buf[i] += body[i] * bodyScale + snap;
        }
        if (!receiverBass) {
            m_washHp[idx][0].Process(buf, buf, frames);
            m_washHp[idx][1].Process(buf, buf, frames);
        }
        // The Heights and Rears levels ride on their objects after everything
        // the budget has measured, so the budget does not take them back.
        const float outGain = washGain * ((idx >= 4) ? heightLevel * monitor.height
                                                     : rearLevel * monitor.rear);
        for (uint32_t i = 0; i < frames; ++i) buf[i] *= outGain;
        if (submit) m_spatialWriter.SubmitObjectAudio(slot, buf, frames);
    };

    // ================================================================
    // SURROUND SPLIT: each frequency band feeds exactly ONE object pair.
    // Band 1 + band 3 → SIDES (±90°), band 2 → BACKS (±135°).
    // No audio content is duplicated — zero echo risk.
    // ================================================================

    // Layout-aware: when no physical top-back exists (everything other than
    // 5.1.4 / 7.1.4) the top-back side blend gets folded TWO ways: into the
    // top-front feed (already there) AND into the surround blend below. The
    // latter reinforces the "behind-and-above" perceptual cue: the user's
    // rear physical pair carries what would have come from the missing rear
    // ceiling speakers.
    SpeakerLayout sl_h = SpeakerLayoutFromParam();
    const bool hasTopBack = (sl_h == SpeakerLayout::Layout_514 ||
                             sl_h == SpeakerLayout::Layout_714);

    // Band 3 on the sides and backs: every term was about 3 dB higher (3.75,
    // 3.50 folded, 1.25 on the backs). Summed on one rear pair that left the
    // pair's treble some 4 dB over its own mids, so any rise in the rear
    // level was heard first as brightness. Trimmed, the pair's top sits
    // within about 1 dB of its mids and the level can come up as a whole.
    //
    // --- OBJ_SIDE_LEFT/RIGHT: full-bandwidth side signal ---
    // Band 1 + band 3 form the spectral character (room warmth + treble
    // shimmer); bands 0 and 2 fill at modest gains so the object carries all
    // four. The whole blend is built first and then sent through the paired
    // chains [0]/[1] in antiphase, so every band, not only band 1, arrives at
    // the seat adding rather than cancelling. The duck applies to the terms
    // it always did: band 1 and the top-back fold, which carry the plucks and
    // cracks that would otherwise echo out of the pre-delay.
    {
        for (uint32_t i = 0; i < frames; ++i) {
            const float tDuck = 1.0f - m_sTransients[i] * 0.5f;
            auto blendOf = [&](float* const* s) {
                float blend = s[1][i] * 3.50f * ambFactor[1] * sw[1] * tDuck
                            + s[3][i] * 2.65f * ambFactor[3] * sw[3]
                            + s[0][i] * 1.50f * ambFactor[0]
                            + s[2][i] * 1.50f * ambFactor[2];
                // Top-back fold (only when no physical top-back pair): the rear
                // physical pair receives every band of the would-be top-back
                // content. It rides the same chains as the rest of the blend;
                // the top-front fold has its own chain design, so the two
                // remain distinct cues.
                if (!hasTopBack) {
                    blend += (s[0][i] * 1.50f + s[1][i] * 1.50f
                            + s[2][i] * 2.50f + s[3][i] * 2.50f) * tDuck;
                }
                return blend;
            };
            m_sAmbL[i] = blendOf(sideL);
            m_sAmbR[i] = blendOf(sideR);
        }
        holdLowBack(0, m_sAmbL.data());
        holdLowBack(1, m_sAmbR.data());
        m_spatialDecorr[0].Process(m_sAmbL.data(), m_sSurrL.data(), frames);
        m_spatialDecorr[1].Process(m_sAmbR.data(), m_sSurrR.data(), frames);

        for (uint32_t i = 0; i < frames; ++i) {
            m_sSurrL[i] *= spatialExtGain;
            m_sSurrR[i] *= spatialExtGain;
        }
        // Feature 1+4: pre-delay + diffusion on sides
        {
            const int len = m_rearDelayLength;
            for (uint32_t i = 0; len > 0 && i < frames; ++i) {
                float tmpL = m_rearDelayRing[0][m_rearDelaySidePos];
                float tmpR = m_rearDelayRing[1][m_rearDelaySidePos];
                m_rearDelayRing[0][m_rearDelaySidePos] = m_sSurrL[i];
                m_rearDelayRing[1][m_rearDelaySidePos] = m_sSurrR[i];
                m_sSurrL[i] = tmpL;
                m_sSurrR[i] = tmpR;
                m_rearDelaySidePos = (m_rearDelaySidePos + 1) % len;
            }
            m_rearDiffuser[0].Process(m_sSurrL.data(), frames);
            m_rearDiffuser[1].Process(m_sSurrR.data(), frames);
        }
        submitWash(SpatialObjectWriter::OBJ_SIDE_LEFT,  m_sSurrL.data(), 0, kLowMidEnvGain, kSnapGain);
        submitWash(SpatialObjectWriter::OBJ_SIDE_RIGHT, m_sSurrR.data(), 1, kLowMidEnvGain, kSnapGain);
    }

    // --- OBJ_BACK_LEFT/RIGHT: band 2 (presence depth, 2k-8k) ---
    // Reuses m_sSurrL/R (safe: SubmitObjectAudio already copied the side data).
    // Bands 0 + 1 + 3 fill at modest gain, same full-bandwidth principle as
    // the sides. The blend takes the same sign convention and the same chains
    // as the sides, so on a layout where both pairs land on one rear pair of
    // speakers the two blends sum cleanly instead of combing.
    {
        for (uint32_t i = 0; i < frames; ++i) {
            const float tDuck = 1.0f - m_sTransients[i] * 0.5f;
            auto blendOf = [&](float* const* s) {
                const float blend = s[2][i] * 5.00f * sw[2] * tDuck
                                  + s[0][i] * 1.50f + s[1][i] * 1.25f + s[3][i] * 0.90f;
                return blend;
            };
            m_sAmbL[i] = blendOf(sideL);
            m_sAmbR[i] = blendOf(sideR);
        }
        holdLowBack(2, m_sAmbL.data());
        holdLowBack(3, m_sAmbR.data());
        m_spatialDecorr[2].Process(m_sAmbL.data(), m_sSurrL.data(), frames);
        m_spatialDecorr[3].Process(m_sAmbR.data(), m_sSurrR.data(), frames);

        for (uint32_t i = 0; i < frames; ++i) {
            m_sSurrL[i] *= spatialExtGain;
            m_sSurrR[i] *= spatialExtGain;
        }
        // Feature 1+4: pre-delay + diffusion on backs
        {
            const int len = m_rearDelayLength;
            for (uint32_t i = 0; len > 0 && i < frames; ++i) {
                float tmpL = m_rearDelayRing[2][m_rearDelayBackPos];
                float tmpR = m_rearDelayRing[3][m_rearDelayBackPos];
                m_rearDelayRing[2][m_rearDelayBackPos] = m_sSurrL[i];
                m_rearDelayRing[3][m_rearDelayBackPos] = m_sSurrR[i];
                m_sSurrL[i] = tmpL;
                m_sSurrR[i] = tmpR;
                m_rearDelayBackPos = (m_rearDelayBackPos + 1) % len;
            }
            m_rearDiffuser[2].Process(m_sSurrL.data(), frames);
            m_rearDiffuser[3].Process(m_sSurrR.data(), frames);
        }
        submitWash(SpatialObjectWriter::OBJ_BACK_LEFT,  m_sSurrL.data(), 2, kLowMidEnvGain, kSnapGain);
        submitWash(SpatialObjectWriter::OBJ_BACK_RIGHT, m_sSurrR.data(), 3, kLowMidEnvGain, kSnapGain);
    }

    // ================================================================
    // HEIGHT SPLIT: side-signal driven (cancels mask-leak buzz exactly).
    // Top-front blend = bands 1+2 side; top-back blend = bands 2+3 side.
    //
    // Layout-aware folding: when the user's physical layout has no rear
    // height pair (anything other than 5.1.4 / 7.1.4), the top-back blend
    // is mixed INTO the top-front feed so all overhead bands (1+2+3) reach
    // the physical ceiling-front pair. Otherwise the renderer either drops
    // OBJ_TOP_BACK or folds it itself in an opaque way — better to handle
    // it deterministically here.
    // ================================================================
    {
        // hasTopBack was computed earlier (used by both surround-fold and
        // here). Layout_514 / Layout_714 are the only layouts with a real
        // physical top-back pair.

        const float heightDuckRelease =
            std::exp(-1.0f / (kHeightDuckReleaseMs * 0.001f * m_sampleRate));

        // --- OBJ_TOP_FRONT_L/R: bands 1+2 residual SIDE (+ bands 2+3 when
        //     no physical top-back exists). Side cancels the per-bin
        //     mask-variation residue (same mask·M subtracted from both L
        //     and R, so (L_resid - R_resid)/2 erases it). Generous gain
        //     compensates for side being ~6–12 dB quieter than mid.
        for (uint32_t i = 0; i < frames; ++i) {
            // Full-bandwidth side blend. Band 0 (0–200 Hz) contributes the
            // 100–200 Hz warmth small ceiling drivers can actually play
            // (sub-100 Hz harmlessly rolls off in the driver itself). Band
            // 1 anchors the low-mid; band 2 the presence; band 3 included
            // gently so the spectrum is complete but the small drivers
            // don't over-emphasise the top. The (!hasTopBack) fold adds
            // extra band 2/3 to substitute for the missing physical
            // top-back pair.
            //
            // Gated by the per-band correlation weight like the sides and
            // backs. Without it, on correlated music the sides' main terms
            // were halved by the floor while these stayed at full, and the
            // height pair alone carried two thirds of the wash power: the
            // ceiling bounce of two small drivers at nearly the fronts' level
            // in the low-mids, which is heard as the whole image lifting and
            // brightening.
            auto blendOf = [&](float* const* s) {
                //
                // Bands 2 and 3 carry the weight. A small driver firing at the
                // ceiling only throws a beam from about 1 kHz up; below that
                // it radiates in every direction and is heard from the box.
                // With the old weights (4.5 and 1.5, plus 2.0 and 1.5 folded)
                // the pair sat 6 dB under the rear pair at 2-8 kHz and 13 dB
                // under it above, so the one band that can reach the seat by
                // way of the ceiling was the band it had least of, and the
                // heights could be heard only with an ear at the cone. These
                // put it about 1 dB under the rear pair at 2-8 kHz and 10 dB
                // under it above. Band 3 was first raised to 6 dB under the
                // rear pair, and with the Heights level up that read as
                // bright and tinny, treble without a body beneath it.
                //
                // Band 0 is held to 3.5. At 6.0, with the Heights level
                // applied on top, the wash carried about 5 dB more gain below
                // 200 Hz than in any other band. On a track with wide bass
                // that put 3 dB too much power into the room at 160 Hz and
                // drove the height objects past the output soft knee, with
                // content a small up-firing driver cannot send to the ceiling.
                float frontBlend = s[0][i] * 3.5f + s[1][i] * 6.0f * sw[1]
                                 + s[2][i] * 8.0f * sw[2] + s[3][i] * 2.25f * sw[3];
                if (!hasTopBack) {
                    frontBlend += s[2][i] * 4.0f * sw[2] + s[3][i] * 2.25f * sw[3];
                }
                return frontBlend;
            };
            // The attack of every sound is kept out of the heights. Measured
            // at the seat with a sweep panned to one side, an up-firing pair
            // delivers what it is sent twice over and neither time with the
            // fronts: its boxes are heard directly about 4 ms BEFORE the
            // fronts, the receiver sending them early for the ceiling path,
            // and the room returns it again 17-19 ms after. On a sustained
            // sound neither is noticed; on an attack the first makes the
            // fronts sound like the repeat and the second is a plain echo.
            // So the blend is turned down by kHeightDuckDepth from just
            // before each attack until kHeightDuckReleaseMs after it, and the
            // heights carry the sustained ambience only. The blend runs
            // kHeightLookaheadMs behind the detector so the duck is already
            // down when the attack arrives; that small delay also takes a
            // little off the boxes' head start.
            const float hit = std::min(1.0f, std::max(m_sTransients[i], m_sSideTransients[i])
                                                 * kHeightDuckSens);
            m_heightDuckEnv = std::max(hit, m_heightDuckEnv * heightDuckRelease);
            const float duck = 1.0f - kHeightDuckDepth * m_heightDuckEnv;
            const float inL = blendOf(sideL), inR = blendOf(sideR);
            m_sAmbL[i] = m_heightLook[0][m_heightLookPos] * duck;
            m_sAmbR[i] = m_heightLook[1][m_heightLookPos] * duck;
            m_heightLook[0][m_heightLookPos] = inL;
            m_heightLook[1][m_heightLookPos] = inR;
            m_heightLookPos = (m_heightLookPos + 1) % static_cast<int>(m_heightLook[0].size());
        }
        m_spatialDecorr[4].Process(m_sAmbL.data(), m_sHeightL.data(), frames);
        m_spatialDecorr[5].Process(m_sAmbR.data(), m_sHeightR.data(), frames);
        for (uint32_t i = 0; i < frames; ++i) {
            m_sHeightL[i] *= spatialExtGain;
            m_sHeightR[i] *= spatialExtGain;
        }
        // Finished but not yet sent: the pair goes through the peak guard
        // together, so both sides take the same gain.
        submitWash(SpatialObjectWriter::OBJ_TOP_FRONT_L, m_sHeightL.data(), 4,
                   kLowMidEnvGain * kLowMidEnvHeightGain, kSnapGain * kLowMidEnvHeightGain, false);
        submitWash(SpatialObjectWriter::OBJ_TOP_FRONT_R, m_sHeightR.data(), 5,
                   kLowMidEnvGain * kLowMidEnvHeightGain, kSnapGain * kLowMidEnvHeightGain, false);
        GuardHeightPair(0, m_sHeightL.data(), m_sHeightR.data(), frames);
        submitLate(SpatialObjectWriter::OBJ_TOP_FRONT_L, m_sHeightL.data());
        submitLate(SpatialObjectWriter::OBJ_TOP_FRONT_R, m_sHeightR.data());

        // --- OBJ_TOP_BACK_L/R: only fed when the layout has a physical
        //     rear-height pair. Otherwise submit silence (its content was
        //     already folded into top-front above).
        if (hasTopBack) {
            // Bands 0+1+2+3 — full-bandwidth so Dolby can bass-manage the
            // physical top-back drivers (which may have their own crossover
            // to LFE just like any other speaker pair).
            for (uint32_t i = 0; i < frames; ++i) {
                auto blendOf = [&](float* const* s) {
                    float backBlend = s[0][i] * 2.0f + s[1][i] * 2.0f * sw[1]
                                    + s[2][i] * 3.5f * sw[2] + s[3][i] * 5.0f * sw[3];
                    return backBlend;
                };
                m_sAmbL[i] = blendOf(sideL);
                m_sAmbR[i] = blendOf(sideR);
            }
            m_spatialDecorr[6].Process(m_sAmbL.data(), m_sHeightL.data(), frames);
            m_spatialDecorr[7].Process(m_sAmbR.data(), m_sHeightR.data(), frames);
            for (uint32_t i = 0; i < frames; ++i) {
                m_sHeightL[i] *= spatialExtGain;
                m_sHeightR[i] *= spatialExtGain;
            }
            submitWash(SpatialObjectWriter::OBJ_TOP_BACK_L, m_sHeightL.data(), 6,
                       kLowMidEnvGain * kLowMidEnvHeightGain, kSnapGain * kLowMidEnvHeightGain, false);
            submitWash(SpatialObjectWriter::OBJ_TOP_BACK_R, m_sHeightR.data(), 7,
                       kLowMidEnvGain * kLowMidEnvHeightGain, kSnapGain * kLowMidEnvHeightGain, false);
            GuardHeightPair(1, m_sHeightL.data(), m_sHeightR.data(), frames);
            submitLate(SpatialObjectWriter::OBJ_TOP_BACK_L, m_sHeightL.data());
            submitLate(SpatialObjectWriter::OBJ_TOP_BACK_R, m_sHeightR.data());
        } else {
            const float* silence = m_silenceBuffer.data();
            // Defensive: m_silenceBuffer should be sized in effSetBlockSize,
            // but if a host pushed an oversized block we use m_sScratch
            // (already zero-able) as fallback.
            if (m_silenceBuffer.size() >= frames) {
                m_spatialWriter.SubmitObjectAudio(SpatialObjectWriter::OBJ_TOP_BACK_L, silence, frames);
                m_spatialWriter.SubmitObjectAudio(SpatialObjectWriter::OBJ_TOP_BACK_R, silence, frames);
            } else {
                std::memset(m_sScratch.data(), 0, frames * sizeof(float));
                m_spatialWriter.SubmitObjectAudio(SpatialObjectWriter::OBJ_TOP_BACK_L, m_sScratch.data(), frames);
                m_spatialWriter.SubmitObjectAudio(SpatialObjectWriter::OBJ_TOP_BACK_R, m_sScratch.data(), frames);
            }
        }
    }

    // --- OBJ_SUBBASS: the mid's own bass plus everything the wash gave up ---
    // Summing the objects first and filtering once is the same arithmetic as
    // filtering each and summing, and costs two biquads per corner instead of
    // sixteen. The redirect is deliberately outside SubLevel: that knob is
    // your taste in subwoofer weight, whereas this is bass management putting
    // back what the surrounds were never able to voice.
    if (!receiverBass) {
        m_washLp[0].Process(m_sWashLow.data(), m_sWashLow.data(), frames);
        m_washLp[1].Process(m_sWashLow.data(), m_sWashLow.data(), frames);
        m_washLpHeight[0].Process(m_sWashLowHeight.data(), m_sWashLowHeight.data(), frames);
        m_washLpHeight[1].Process(m_sWashLowHeight.data(), m_sWashLowHeight.data(), frames);
        const float redirect = m_spatialWriter.IsLfeBed() ? kBassRedirectGain : 1.0f;
        for (uint32_t i = 0; i < frames; ++i)
            m_sSubOut[i] += (m_sWashLow[i] + m_sWashLowHeight[i]) * redirect;
    }
    if (monitor.front == 0.0f) std::memset(m_sSubOut.data(), 0, frames * sizeof(float));
    submitLate(SpatialObjectWriter::OBJ_SUBBASS, m_sSubOut.data());

    // --- Per-band share: shape the wash for the next block ---
    // Each band wants its wash energy in proportion to its own bypass energy,
    // so the trim goes as sqrt(bypass_b / side_b), with c putting the set on the
    // right scale. Renormalising afterwards leaves the total side energy where
    // it was, so this only ever REDISTRIBUTES: the broadband gain below keeps
    // charge of how loud the wash is, this decides only its colour.
    {
        float sumSide = 0.0f, sumBypass = 0.0f;
        for (int b = 0; b < 4; ++b) { sumSide += bandSideE[b]; sumBypass += bandBypassE[b]; }
        if (sumSide > 1e-12f && sumBypass > 1e-12f) {
            const float c = sumSide / sumBypass;
            float want[4];
            float shaped = 0.0f;
            for (int b = 0; b < 4; ++b) {
                float t = 1.0f;
                if (bandSideE[b] > 1e-12f) {
                    t = std::sqrt(c * bandBypassE[b] / bandSideE[b]);
                    t = std::clamp(t, kWashBandMin, kWashBandMax);
                }
                want[b] = t;
                shaped += t * t * bandSideE[b];
            }
            if (shaped > 1e-12f) {
                const float r = std::sqrt(sumSide / shaped);
                for (int b = 0; b < 4; ++b) want[b] *= r;
            }
            float alpha = static_cast<float>(frames) / (kWashNormTau * m_sampleRate);
            alpha = std::clamp(alpha, 0.0f, 1.0f);
            for (int b = 0; b < 4; ++b)
                m_washBandGain[b] += alpha * (want[b] - m_washBandGain[b]);
        }
    }

    // --- Spatial energy budget: size the wash for the next block ---
    // kWashShare of the bypass power is what the surround and height objects
    // are allowed between them; washRawEnergy is what they actually wanted.
    // The ratio of the two, square-rooted into a gain, is the correction. It is
    // never allowed above unity, so quiet or near-mono passages are left alone.
    if (washRawEnergy > 1e-12f && bypassPower > 1e-12f) {
        float want = std::sqrt(kWashShare * bypassPower / washRawEnergy);
        want = std::clamp(want, kWashNormMin, 1.0f);
        float alpha = static_cast<float>(frames) / (kWashNormTau * m_sampleRate);
        alpha = std::clamp(alpha, 0.0f, 1.0f);
        m_washNormGain += alpha * (want - m_washNormGain);
    }

    // Write original L/R to channel outputs as fallback. The caller
    // (ProcessReplacing) will zero these if the spatial writer is active.
    std::memcpy(outputs[CH_FL], L, sampleFrames * sizeof(float));
    std::memcpy(outputs[CH_FR], R, sampleFrames * sizeof(float));
    for (int ch = CH_C; ch < kAtmosChannelCount; ++ch) {
        std::memset(outputs[ch], 0, sampleFrames * sizeof(float));
    }
}

// ============================================================================
// Multichannel path - the source's channels leave on the endpoint's channel bed.
//
// For 5.1, 7.1 and 7.1.4 (Passthrough) input each channel goes out on the
// output of the same index, which is where it would have gone had the plugin
// not been loaded. The renderer therefore receives the very bed Windows would
// have handed it and folds it onto the physical speakers by its own rules. A
// bed channel is a speaker feed: nothing pans it, so a game's or film's
// directional cues arrive as they were mixed. The spatial objects fall silent
// meanwhile, since the writer plays silence for any object not submitted to.
//
// No spectral separation, no delay, no remixing. The one thing added is bass
// management, and only when the plugin owns the crossovers (BassMgmt =
// Plugin): each channel is highpassed and the remainder is summed into the
// LFE channel beside the source's own LFE, so bass from every direction
// reaches the sub. The fronts hand over at LfeCut and the surrounds and
// heights at the higher kWashCutHz and kHeightCutHz, since those are smaller
// drivers crossed higher. With BassMgmt = Receiver the outputs are the inputs,
// sample for sample.
//
// Any stereo content that Windows mixed into the front pair stays there - the
// tradeoff: stereo apps lose spatial enhancement while a multichannel source
// is active, but multichannel fidelity is preserved.
// ============================================================================
void MagicSpatialVst::ProcessMultichannelBed(float** inputs, float** outputs,
                                             VstInt32 sampleFrames, InputLayout layout) {
    const uint32_t frames = static_cast<uint32_t>(sampleFrames);
    const size_t bytes = static_cast<size_t>(frames) * sizeof(float);

    // Every layout the plugin accepts keeps the front three in channels 0-2
    // and the LFE in channel 3; only the count differs.
    int channelCount = 0;
    switch (layout) {
        case InputLayout::Surround51:  channelCount = 6;  break;
        case InputLayout::Surround71:  channelCount = 8;  break;
        case InputLayout::Passthrough: channelCount = 12; break;
        default: break;
    }

    // Put back whatever the stereo path steered, so it starts from the
    // reference positions when it next runs.
    m_spatialWriter.ResetObjectPositionsToReference();

    if (ReceiverBassMgmt()) {
        // The receiver crosses its own speakers over: hand the bed on untouched.
        for (int ch = 0; ch < channelCount; ++ch) {
            if (outputs[ch] != inputs[ch]) std::memcpy(outputs[ch], inputs[ch], bytes);
        }
    } else {
        InitSpatialDsp();
        ApplyLfeCutoff();
        std::memset(m_mcBedSum.data(), 0, bytes);
        for (int ch = 0; ch < channelCount; ++ch) {
            if (ch == CH_LFE) continue;   // joined with the redirected bass below
            // Lowpass first: the output may be the input buffer itself.
            m_mcLp[ch][0].Process(inputs[ch], m_sScratch.data(), frames);
            m_mcLp[ch][1].Process(m_sScratch.data(), m_sScratch.data(), frames);
            for (uint32_t i = 0; i < frames; ++i) m_mcBedSum[i] += m_sScratch[i];
            m_mcHp[ch][0].Process(inputs[ch], m_mcHpOut.data(), frames);
            m_mcHp[ch][1].Process(m_mcHpOut.data(), outputs[ch], frames);
        }

        // LFE = the source's own LFE plus every channel's redirected bass.
        // SubLevel scales the redirected part and ONLY the redirected part. That
        // bass is ours, moved by our own bass management, so it follows the knob
        // the way the stereo path's sub does. The source's LFE channel is not ours:
        // a film's mixer put that level there deliberately, and a taste control has
        // no business overruling it.
        const float redirect = kBassRedirectGain * SubLevelLinear();
        const float* lfeIn = inputs[CH_LFE];
        float* lfeOut = outputs[CH_LFE];
        for (uint32_t i = 0; i < frames; ++i) {
            lfeOut[i] = lfeIn[i] + m_mcBedSum[i] * redirect;
        }
    }

    // The front and centre corrections belong to the speakers, not to the
    // upmix: a source's own front three channels take them too.
    InitSpatialDsp();
    UpdateSpeakerLifts();
    ApplyFrontLift(0, outputs[CH_FL], frames);
    ApplyFrontLift(1, outputs[CH_FR], frames);
    ApplyCentreLift(outputs[CH_C], frames);

    for (int ch = channelCount; ch < kAtmosChannelCount; ++ch) {
        std::memset(outputs[ch], 0, bytes);
    }
}

} // namespace MagicSpatial
