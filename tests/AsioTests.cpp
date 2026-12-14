// Exercise the private IASIO implementation without registration or a live mixer.
#include "../driver/OpenMixASIO/OpenMixAsio.cpp"

namespace
{
    struct Stamp { uint64_t frames, ns; };
    std::array<Stamp, 129> stamps;
    std::atomic<size_t> count { 0 };

    ASIOTime* __cdecl capture (ASIOTime* time, long, ASIOBool)
    {
        const auto i = count.load (std::memory_order_relaxed);
        if (i < stamps.size())
        {
            const auto unpack = [] (auto v) { return (uint64_t (v.hi) << 32) | v.lo; };
            stamps[i] = { unpack (time->timeInfo.samplePosition), unpack (time->timeInfo.systemTime) };
            count.store (i + 1, std::memory_order_release);
        }
        return time;
    }

    bool checkClock (int rate, int frames)
    {
        wchar_t name[96] {};
        std::swprintf (name, 96, L"Local\\OpenMix-clock-test-%lu-%llu", GetCurrentProcessId(), GetTickCount64());
        OpenMixAsioDriver driver (name);
        ASIOCallbacks callbacks {};
        callbacks.bufferSwitchTimeInfo = capture;
        ASIOBufferInfo input {};
        input.isInput = ASIOTrue;
        count = 0;
        if (! driver.init (nullptr) || driver.setSampleRate (rate) != ASE_OK
            || driver.createBuffers (&input, 1, frames, &callbacks) != ASE_OK || driver.start() != ASE_OK)
            return false;
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds (5);
        while (count.load (std::memory_order_acquire) < stamps.size() && std::chrono::steady_clock::now() < end)
            Sleep (5);
        if (driver.stop() != ASE_OK || count != stamps.size())
            return false;

        std::array<double, stamps.size() - 1> gaps {};
        for (size_t i = 1; i < stamps.size(); ++i)
        {
            if (stamps[i].frames - stamps[i - 1].frames != (uint64_t) frames
                || stamps[i].ns <= stamps[i - 1].ns)
                return false;
            gaps[i - 1] = (double) (stamps[i].ns - stamps[i - 1].ns) / 1000.0;
        }
        std::sort (gaps.begin(), gaps.end());
        const double period = 1.0e6 * frames / rate;
        const double median = gaps[gaps.size() / 2];
        std::printf ("%d Hz, %d frames: expected %.1f us, median %.1f us, max %.1f us\n",
                     rate, frames, period, median, gaps.back());
        // Catch coarse Windows sleeps and back-to-back bursts. An isolated scheduling
        // outlier on a busy CI machine should not fail the cadence test.
        return median > 0.5 * period && median < 1.5 * period;
    }
}

int main()
{
    omx::drv::StereoRingStream bus;
    bus.writeFrame = 3072;
    primeCapture (bus, 64, 64);
    if (bus.readFrame != 3072 - 128)
        return 1;
    bus.readFrame = 0;
    primeCapture (bus, 480, 64);
    if (bus.readFrame != 3072 - 544)
        return 1;
    bus.readFrame = 3072 - 32;
    primeCapture (bus, 64, 64);
    if (bus.readFrame != 3072 - 32)
        return 1;

    for (int rate : { 44100, 48000 })
        for (int frames : { 64, 128, 256 })
            if (! checkClock (rate, frames))
            {
                std::fprintf (stderr, "ASIO clock failed at %d Hz, %d frames\n", rate, frames);
                return 1;
            }
    return 0;
}
