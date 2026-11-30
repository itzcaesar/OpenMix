#pragma once

#include <JuceHeader.h>
#include "../driver/shared/OpenMixDriverABI.h"

// User-mode shared-memory bridge for Phase 7 virtual endpoints (OpenMixASIO & future ACX/WaveRT WDM driver).
// Zero blocking or heap allocation in audio callbacks.
class DriverBridge
{
public:
    DriverBridge() = default;
    ~DriverBridge();

    bool open (double sampleRate, int blockSize);
    void close();

    bool isOpen() const noexcept { return section != nullptr; }
    bool isAsioClientConnected() const noexcept;
    bool isWdmDriverConnected() const noexcept;

    // Maps engine bus index (3 -> B1=0, 4 -> B2=1, 5 -> B3=2, 7 -> B4=3), or -1 if hardware bus.
    static int virtualBusIndexForEngineSlot (int engineBusSlot) noexcept;

    // Audio thread methods (non-blocking, allocation-free).
    void beginAudioBlock (double sampleRate, int blockSize) noexcept;
    void writeVirtualBus (int virtualBusIdx, const float* left, const float* right, int numSamples) noexcept;
    bool readVirtualRenderInput (int renderIdx, float* left, float* right, int numSamples) noexcept;

private:
#ifdef _WIN32
    void* mappingHandle = nullptr;
#endif
    omx::drv::OpenMixVirtualSection* section = nullptr;
};
