#pragma once

#include <cstdint>

// Interface between the plugin and an optional speaker correction module.
//
// A correction for one speaker has to act on that speaker's feed alone. In
// the stereo upmix those feeds exist only inside the plugin: they leave it as
// spatial objects, not on outputs that a later filter in the host's chain
// could reach, and a filter ahead of the plugin would colour every speaker
// the upmix derives from the source. So the plugin offers the feeds to a
// module instead. If a DLL named kSpeakerCorrectionModule sits in the
// plugin's own folder and exports kSpeakerCorrectionEntry, every speaker feed
// but the subwoofer's is passed through it on its way out, in the stereo
// upmix and on a multichannel source's own channels alike. With no such DLL
// the feeds are left exactly as they are.
//
// The plugin ships no module and needs none. What a module does is its
// author's business: a room's speakers are not the plugin's to know about.

extern "C" {

struct MagicSpatialSpeakerCorrection {
    // kSpeakerCorrectionVersion. A module reporting anything else is ignored.
    uint32_t version;

    // Makes the state for one plugin instance. Called again, after destroy,
    // whenever the sample rate or block size changes. May return null, in
    // which case that plugin instance applies no correction.
    void* (*create)(float sampleRate);

    // Corrects one block of one speaker's feed in place, on the audio thread.
    // speaker is an AtmosChannel index (core/Types.h): 0 front left, 1 front
    // right, 2 centre, 4 and 5 the side surrounds, 6 and 7 the back
    // surrounds, 8 and 9 top front, 10 and 11 top back; never 3, the
    // subwoofer. A module must leave untouched any index it does not know.
    //
    // The index names the feed, not the box. Where a layout has no back
    // surrounds, or no top-back pair, the renderer plays those feeds from the
    // surrounds or the top-front pair, and the module is still handed them
    // under their own index: it should treat them as it treats the speakers
    // that will play them. Each index is a separate signal and needs its own
    // filter state.
    //
    // The plugin's output stage rounds off anything above 0.9, so whatever a
    // module adds should give way where the sum would pass that.
    void (*process)(void* instance, int32_t speaker, float* samples, uint32_t frames);

    void (*destroy)(void* instance);
};

// The module's one export, under the name kSpeakerCorrectionEntry. The table
// it returns must stay valid for as long as the module is loaded; the plugin
// never unloads it.
typedef const MagicSpatialSpeakerCorrection* (*MagicSpatialSpeakerCorrectionEntry)(void);

} // extern "C"

inline constexpr uint32_t kSpeakerCorrectionVersion = 1;
inline constexpr wchar_t kSpeakerCorrectionModule[] = L"MagicSpatial.SpeakerCorrection.dll";
inline constexpr char kSpeakerCorrectionEntry[] = "MagicSpatialGetSpeakerCorrection";
