// Stand-in for SpatialObjectWriter.cpp: no audio device, every object's audio is handed to the bench.
#include "audio/SpatialObjectWriter.h"
extern void BenchCapture(int slot, const float *data, uint32_t frames);
namespace MagicSpatial {
const SpatialObjectWriter::ObjectPosition SpatialObjectWriter::kDefaultPositions[OBJ_COUNT] = {};
SpatialObjectWriter::SpatialObjectWriter() {}
SpatialObjectWriter::~SpatialObjectWriter() {}
bool SpatialObjectWriter::Initialize() {
    // As on the owner's endpoint: the LFE and the four height slots are bed channels.
    m_bedMask.store((1u << OBJ_SUBBASS) | (1u << OBJ_TOP_FRONT_L) | (1u << OBJ_TOP_FRONT_R) | (1u << OBJ_TOP_BACK_L) |
                    (1u << OBJ_TOP_BACK_R));
    m_active.store(true);
    return true;
}
void SpatialObjectWriter::SubmitObjectAudio(ObjectSlot slot, const float *data, uint32_t frameCount) {
    BenchCapture(static_cast<int>(slot), data, frameCount);
}
void SpatialObjectWriter::SetObjectPosition(ObjectSlot, float, float, float) {}
void SpatialObjectWriter::ResetObjectPositionsToReference() {}
void SpatialObjectWriter::Shutdown() {}
void SpatialObjectWriter::NotifySuspend() {}
void SpatialObjectWriter::NotifyResume() {}
} // namespace MagicSpatial
