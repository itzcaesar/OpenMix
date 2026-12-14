#include "engine/DriverBridge.h"
#include "app/AppSettings.h"

#ifdef _WIN32
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
#endif

DriverBridge::~DriverBridge()
{
    close();
}

int DriverBridge::virtualBusIndexForEngineSlot (int engineBusSlot) noexcept
{
    switch (engineBusSlot)
    {
        case 3: return 0; // B1
        case 4: return 1; // B2
        case 5: return 2; // B3
        case 7: return 3; // B4
        default: return -1;
    }
}

bool DriverBridge::open (double sampleRate, int blockSize)
{
#ifdef _WIN32
    if (section != nullptr)
    {
        beginAudioBlock (sampleRate, blockSize);
        return true;
    }

    const auto name = AppSettings::hasTemporaryProfile()
        ? "Local\\" + AppSettings::getLogFolder().getFileName()
        : juce::String (omx::drv::kSharedMemoryNameLocal);
    const DWORD size = (DWORD) sizeof (omx::drv::OpenMixVirtualSection);
    HANDLE h = CreateFileMappingW (INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, size,
                                   name.toWideCharPointer());
    if (h == nullptr)
        return false;

    const bool alreadyExisted = (GetLastError() == ERROR_ALREADY_EXISTS);
    void* ptr = MapViewOfFile (h, FILE_MAP_ALL_ACCESS, 0, 0, size);
    if (ptr == nullptr)
    {
        CloseHandle (h);
        return false;
    }

    mappingHandle = h;
    section = static_cast<omx::drv::OpenMixVirtualSection*> (ptr);

    if (! alreadyExisted || ! omx::drv::isSectionValid (*section))
        omx::drv::initSection (*section,
                               (uint32_t) std::lround (sampleRate > 0.0 ? sampleRate : 48000.0),
                               (uint32_t) juce::jmax (32, blockSize));

    beginAudioBlock (sampleRate, blockSize);
    section->engineOnline.store (1u, std::memory_order_release);
    section->heartbeatMs.store ((uint64_t) GetTickCount64(), std::memory_order_release);
    return true;
#else
    juce::ignoreUnused (sampleRate, blockSize);
    return false;
#endif
}

void DriverBridge::close()
{
#ifdef _WIN32
    if (section != nullptr)
    {
        section->engineOnline.store (0u, std::memory_order_release);
        UnmapViewOfFile (section);
        section = nullptr;
    }
    if (mappingHandle != nullptr)
    {
        CloseHandle ((HANDLE) mappingHandle);
        mappingHandle = nullptr;
    }
#endif
}

bool DriverBridge::isAsioClientConnected() const noexcept
{
    return section != nullptr && omx::drv::isSectionValid (*section)
        && section->asioConnected.load (std::memory_order_acquire) != 0u;
}

bool DriverBridge::isWdmDriverConnected() const noexcept
{
    return section != nullptr && omx::drv::isSectionValid (*section)
        && section->wdmConnected.load (std::memory_order_acquire) != 0u;
}

void DriverBridge::beginAudioBlock (double sampleRate, int blockSize) noexcept
{
    if (section == nullptr)
        return;

    section->sampleRate.store ((uint32_t) std::lround (sampleRate > 0.0 ? sampleRate : 48000.0),
                               std::memory_order_relaxed);
    section->blockFrames.store ((uint32_t) juce::jmax (32, blockSize), std::memory_order_relaxed);
    section->engineOnline.store (1u, std::memory_order_relaxed);
#ifdef _WIN32
    section->heartbeatMs.store ((uint64_t) GetTickCount64(), std::memory_order_release);
#endif
}

void DriverBridge::writeVirtualBus (int virtualBusIdx, const float* left, const float* right, int numSamples) noexcept
{
    if (section == nullptr || ! juce::isPositiveAndBelow (virtualBusIdx, omx::drv::kNumVirtualCaptureBuses)
        || numSamples <= 0)
        return;

    omx::drv::writeCaptureFrames (section->captureBuses[(size_t) virtualBusIdx],
                                  left, right, (uint64_t) numSamples);
}

bool DriverBridge::readVirtualRenderInput (int renderIdx, float* left, float* right, int numSamples) noexcept
{
    if (section == nullptr || ! juce::isPositiveAndBelow (renderIdx, omx::drv::kNumVirtualRenderInputs)
        || numSamples <= 0)
        return false;

    auto& stream = section->renderInputs[(size_t) renderIdx];
    if (stream.activeClients.load (std::memory_order_acquire) == 0u)
        return false;

    omx::drv::readRenderFrames (stream, left, right, (uint64_t) numSamples);
    return true;
}
