#pragma once

#include <windows.h>
#include <cstdint>
#include <mutex>
#include <string>
#include "core/Log.h"
#include "core/SpeakerCorrectionApi.h"

namespace MagicSpatial {

// The plugin's end of core/SpeakerCorrectionApi.h: finds the optional module
// once per process and holds one instance of its state for one plugin
// instance. Every call is a no-op when no module is installed.
class SpeakerCorrection {
public:
    SpeakerCorrection() = default;
    SpeakerCorrection(const SpeakerCorrection&) = delete;
    SpeakerCorrection& operator=(const SpeakerCorrection&) = delete;
    ~SpeakerCorrection() { Release(); }

    // Looks for the module beside this one. Loading a library is not work
    // for the audio thread, so this is called when the plugin is created.
    static void LoadModule() {
        static std::once_flag once;
        std::call_once(once, [] { Table() = Find(); });
    }

    void Prepare(float sampleRate) {
        Release();
        if (const auto* table = Table()) m_instance = table->create(sampleRate);
    }

    void Process(int speaker, float* samples, uint32_t frames) {
        if (m_instance) Table()->process(m_instance, speaker, samples, frames);
    }

private:
    void Release() {
        if (m_instance) Table()->destroy(m_instance);
        m_instance = nullptr;
    }

    static const MagicSpatialSpeakerCorrection*& Table() {
        static const MagicSpatialSpeakerCorrection* table = nullptr;
        return table;
    }

    static const MagicSpatialSpeakerCorrection* Find() {
        static const char anchor = 0;   // an address inside this module
        HMODULE self = nullptr;
        wchar_t selfPath[MAX_PATH];
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                reinterpret_cast<LPCWSTR>(&anchor), &self)) return nullptr;
        const DWORD len = GetModuleFileNameW(self, selfPath, MAX_PATH);
        if (len == 0 || len >= MAX_PATH) return nullptr;
        std::wstring path(selfPath);
        const size_t slash = path.find_last_of(L"\\/");
        if (slash == std::wstring::npos) return nullptr;
        path = path.substr(0, slash + 1) + kSpeakerCorrectionModule;
        if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return nullptr;

        // Held for the life of the process: instances of its state outlive
        // any one plugin instance's view of it.
        HMODULE module = LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!module) {
            LogMsg("Speaker correction module found but not loaded (error %lu)\n", GetLastError());
            return nullptr;
        }
        const auto entry = reinterpret_cast<MagicSpatialSpeakerCorrectionEntry>(
            GetProcAddress(module, kSpeakerCorrectionEntry));
        const MagicSpatialSpeakerCorrection* table = entry ? entry() : nullptr;
        if (!table || table->version != kSpeakerCorrectionVersion ||
            !table->create || !table->process || !table->destroy) {
            LogMsg("Speaker correction module ignored: no usable version %u interface\n",
                   kSpeakerCorrectionVersion);
            FreeLibrary(module);
            return nullptr;
        }
        LogMsg("Speaker correction module loaded\n");
        return table;
    }

    void* m_instance = nullptr;
};

} // namespace MagicSpatial
