#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <vector>

#include "dsp/SincTable.h"

// Carries stereo audio from one clock domain to another (e.g. a WASAPI device or an app
// capture thread -> the main ASIO callback, or the main callback -> a second output device).
//
// One writer thread, one reader thread, lock-free. The reader resamples with a 16-tap
// windowed sinc (clean enough for music, not just voice). Its rate = writerRate / readerRate, nudged by a few hundred ppm so the
// buffer fill stays near a target: that cancels clock drift between devices that both
// claim "48 kHz" but aren't exactly 48 kHz.
class ClockBridge
{
public:
    explicit ClockBridge (int capacityPow2 = 1 << 15, bool lowLatency = false)
        : capacity ((uint64_t) capacityPow2), mask ((uint64_t) capacityPow2 - 1),
          lowLatencyRequested (lowLatency), activeLowLatency (lowLatency),
          margin (lowLatency ? kLowLatInitMargin : kInitMargin)
    {
        for (auto& b : buf)
            b.assign ((size_t) capacityPow2, 0.0f);
    }

    // Sampled off the audio thread. A reopened link starts a fresh counter series.
    inline static std::atomic<uint64_t> nextId { 1 };
    const uint64_t connectionId = nextId.fetch_add (1, std::memory_order_relaxed);
    uint64_t framesWritten() const noexcept { return written.load (std::memory_order_relaxed); }
    bool isIdle() const noexcept { return silenceFrom.load (std::memory_order_relaxed) != UINT64_MAX; }
    void capturePolled() noexcept { lastPollMs.store (nowMs(), std::memory_order_relaxed); }
    bool needsPacket() const noexcept
    {
        return framesWritten() < urgentUntil.load (std::memory_order_relaxed);
    }

    // Before starting either thread. A live virtual mic must keep streaming
    // through a short read without waiting for a larger queue to refill.
    void prepareCableOutput() noexcept { cableOutput = true; }

    // Any thread: switches between tight low-latency headroom (~4-5 ms, ideal for 2.4 GHz
    // wireless / USB IAudioClient3 devices) and conservative shared-mode headroom (~10-20 ms).
    void setLowLatency (bool enabled) noexcept
    {
        lowLatencyRequested.store (enabled, std::memory_order_relaxed);
    }
    bool isLowLatency() const noexcept
    {
        return lowLatencyRequested.load (std::memory_order_relaxed);
    }

    // One producer per direction. Keep the first fault until the health sampler
    // consumes it. Further faults increment the usual counters without waiting.
    struct Fault
    {
        double atMs = 0;
        float fill = 0, target = 0;
        int in = 0, out = 0;
        float packetAgeMs = -1, pollAgeMs = -1;
        double ageMs() const noexcept { return std::max (0.0, nowMs() - atMs); }
    };
    struct FaultSlot
    {
        void publish (Fault f) noexcept
        {
            if (ready.load (std::memory_order_acquire)) return;
            value = f;
            ready.store (true, std::memory_order_release);
        }
        Fault take() noexcept
        {
            if (! ready.load (std::memory_order_acquire)) return {};
            const auto result = value;
            ready.store (false, std::memory_order_release);
            return result;
        }
    private:
        Fault value;
        std::atomic<bool> ready { false };
    };
    FaultSlot firstUnder, firstOver;

    // The main clock can intentionally disappear during device changes. Stop
    // accounting immediately and let the reader discard only the old generation.
    void deviceStopped() noexcept { boundary.store (stopped, std::memory_order_release); }
    void deviceStarting() noexcept
    {
        boundary.store (written.load (std::memory_order_acquire), std::memory_order_release);
    }

    // Writer thread. numChannels 1 (duplicated to both sides) or 2+ (first two used).
    void write (const float* const* data, int numChannels, int numFrames, double rate,
                bool synthetic = false, bool explicitSilence = false) noexcept
    {
        if (numChannels <= 0 || numFrames <= 0 || boundary.load (std::memory_order_acquire) == stopped)
            return;

        writerRate.store (rate, std::memory_order_relaxed);
        if (writerT0.load (std::memory_order_relaxed) == 0.0)
            writerT0.store (nowMs(), std::memory_order_relaxed);
        // Use the peak of two four-second windows. A transient large packet
        // expires after stable traffic. Underrun-based safety margins are independent.
        if (! synthetic)
        {
            // An isolated coalesced Windows packet is backlog, not a new
            // device period. Require two large packets to raise the estimate.
            int period = numFrames;
            if (processLoopback.load (std::memory_order_relaxed))
            {
                period = std::min (numFrames, std::max (480, previousPacket));
                previousPacket = numFrames;
            }
            windowPeak = std::max (windowPeak, period);
            windowFrames += numFrames;
            writerBlock.store (std::max (windowPeak, previousPeak), std::memory_order_relaxed);
            if (windowFrames >= 4.0 * rate)
            {
                previousPeak = windowPeak;
                windowPeak = windowFrames = 0;
            }
        }

        const uint64_t w = written.load (std::memory_order_relaxed);
        const uint64_t used = w - readFloor.load (std::memory_order_acquire);
        if (used + (uint64_t) numFrames + 8 > capacity)
        {
            if (boundary.load (std::memory_order_acquire) != running) return;
            firstOver.publish ({ nowMs(), rate > 0 ? (float) (1000.0 * used / rate) : 0.0f, getDelayMs(),
                                 numFrames, getReaderBlock() });
            overruns.fetch_add (1, std::memory_order_release);
            return;   // reader stalled or gone; drop this block
        }

        const float* l = data[0];
        const float* r = numChannels > 1 ? data[1] : data[0];
        monoWriter.store (numChannels == 1, std::memory_order_relaxed);
        // Copy at most two contiguous spans per side, even across a wrap.
        const auto offset = (size_t) (w & mask);
        const auto first = std::min ((size_t) numFrames, (size_t) capacity - offset);
        const auto rest = (size_t) numFrames - first;
        for (int ch = 0; ch < 2; ++ch)
        {
            const auto* src = ch == 0 ? l : r;
            auto* dest = buf[ch].data();
            if (src)
            {
                std::copy_n (src, first, dest + offset);
                if (rest) std::copy_n (src + first, rest, dest);
            }
            else
            {
                std::fill_n (dest + offset, first, 0.0f);
                if (rest) std::fill_n (dest, rest, 0.0f);
            }
        }
        if (! synthetic && processLoopback.load (std::memory_order_relaxed))
        {
            lastPacketMs.store (nowMs(), std::memory_order_relaxed);
            if (explicitSilence) silentEnd.store (w + (uint64_t) numFrames, std::memory_order_relaxed);
        }

        // The capture timer supplies synthetic silence while an app is idle.
        // Mark the boundary once so the reader can drain the real tail first.
        if (synthetic != writingSilence)
        {
            if (! synthetic)
                resumeAt.store (w, std::memory_order_relaxed);
            else
                lastPause.store (w, std::memory_order_relaxed);
            writingSilence = synthetic;
            silenceFrom.store (synthetic ? w : UINT64_MAX, std::memory_order_relaxed);
        }
        written.store (w + (uint64_t) numFrames, std::memory_order_release);
    }

    // True when the writer has one channel (both outputs carry the same samples).
    bool isMono() const noexcept { return monoWriter.load (std::memory_order_relaxed); }

    // Reader thread. Always fills both outputs (with silence if there's nothing to play).
    void read (float* outL, float* outR, int numFrames, double rate) noexcept
    {
        auto mark = boundary.load (std::memory_order_acquire);
        if (mark != running)
        {
            if (mark == stopped || ! boundary.compare_exchange_strong (mark, running, std::memory_order_acq_rel))
                return silence (outL, outR, numFrames);
            readPos = (double) mark;
            publishReadPosition();
            primed = recoveringApp = ratioAnchored = cableGap = appLowWater = reserveReached = false;
            readerBlock = primeWait = gapFrames = releaseLeft = 0;
            ratioLocked = false;
            rateRatio = 1.0;
            appliedRatio.store (1.0f, std::memory_order_relaxed);
            lastL = lastR = 0.0f;
            margin = activeLowLatency ? kLowLatInitMargin : kInitMargin;
            marginFloor = 0.0;
        }
        const double wr = writerRate.load (std::memory_order_relaxed);
        uint64_t w = written.load (std::memory_order_acquire);
        if (readerT0.load (std::memory_order_relaxed) == 0.0)
            readerT0.store (nowMs(), std::memory_order_relaxed);
        readerFrames.fetch_add ((uint64_t) numFrames, std::memory_order_relaxed);

        if (numFrames > readerBlock)
        {
            readerBlock = numFrames;
            readerBlockSeen.store (readerBlock, std::memory_order_relaxed);
        }
        if (wr <= 0.0 || rate <= 0.0)
            return silence (outL, outR, numFrames);

        const bool wantLowLat = lowLatencyRequested.load (std::memory_order_relaxed);
        if (wantLowLat != activeLowLatency)
        {
            activeLowLatency = wantLowLat;
            margin = wantLowLat ? kLowLatInitMargin : kInitMargin;
            marginFloor = 0.0;
            appLowWater = reserveReached = false;
            primed = false;
        }
        const double step = wr / rate;
        const double packet = writerBlock.load (std::memory_order_relaxed);
        const double outputBlock = readerBlock * step;
        // The mixer and a shared-mode cable commonly use the same 10 ms
        // period. Keep the existing adaptive policy for dissimilar clocks
        // such as a timer-driven VAC pulling 128 frames from a 480-frame mix.
        const bool matchedCable = cableOutput && std::abs (packet - outputBlock) < 1.0;
        const bool process = processLoopback.load (std::memory_order_relaxed);
        if (process && (double) w - readPos < numFrames * step + omx::SincTable::taps)
            w = written.load (std::memory_order_acquire);
        const auto idle = silenceFrom.load (std::memory_order_relaxed);
        const bool silentTail = process && w != 0 && silentEnd.load (std::memory_order_relaxed) == w;
        bool caughtUp = false;
        if (gapFrames > 0)
        {
            // Loopback stops delivering packets on pause. Give its timer a chance to
            // confirm silence before treating the gap as a clock or buffer failure.
            const double grace = process ? appPauseSeconds + 0.02 : 0.04;
            if (w == gapAt && gapFrames < rate * grace)
            {
                gapFrames += numFrames;
                return drainTail (outL, outR, numFrames, step, w);
            }
            // A pause and its next attack can both arrive between two reads.
            const bool paused = w > gapAt && (idle == gapAt || (process && lastPause.load (std::memory_order_relaxed) == gapAt));
            if (! paused)
            {
                recordUnderrun (step, gapFault);
                caughtUp = w > gapAt && idle >= w;
                recoveringApp = process;
            }
            gapFrames = 0;
        }
        if (idle < w)
        {
            appLowWater = recoveringApp = reserveReached = false; // a pause is not evidence of jitter
            if (process)
            {
                margin = std::min (margin, activeLowLatency ? kLowLatInitMargin : kInitMargin);
                if (ratioLocked)
                {
                    rateRatio = 1.0;
                    ratioLocked = false;
                    appliedRatio.store (1.0f, std::memory_order_relaxed);
                }
            }
        }
        if (idle < w && (idle == 0 || readPos >= (double) idle))
        {
            // Timer packets are not a source clock. Keep enough zeros for
            // interpolation when audio resumes, without growing the margin
            // to cover timer gaps or letting silence fill the ring.
            const double keep = readerBlock * step + margin;
            readPos = std::max (readPos, (double) w - keep);
            publishReadPosition();
            primed = false;
            primeWait = 0;
            ratioAnchored = false;
            fillMs.store (0, std::memory_order_relaxed);
            return silence (outL, outR, numFrames);
        }
        // Compare two packet arrivals. Measuring in the middle of a packet
        // gap can mistake the start of an app pause for persistent clock drift.
        if (idle < w)
            ratioAnchored = false;
        else if (w != lastObservedWrite)
        {
            trackRateRatio (w, step, rate, matchedCable);
            if (appLowWater && ! silentTail)
            {
                // The next real packet confirmed a near miss. Keep one packet
                // plus interpolation headroom in reserve, then let the existing
                // drift controller build it gradually without inserting silence.
                const double reserve = std::min (packet, 0.010 * wr) + kLowLatMinMargin;
                if (margin < reserve) reserveReached = false;
                margin = std::max (margin, reserve);
                framesSinceUnderrun = 0;
                appLowWater = false;
            }
            if (silentTail) appLowWater = false;
        }
        lastObservedWrite = w;

        // Anti-alias cutoff follows the conversion ratio (only recomputed when it changes).
        if (std::abs (step - designedStep) > 0.01)
        {
            sinc.design (0.45 * std::min (1.0, 1.0 / step));
            designedStep = step;
        }

        // Enough to cover one block from each side plus scheduling jitter.
        // A short producer cannot cover a large output waking half a
        // period early. Count the writer packet towards that reserve.
        const bool shortWriter = activeLowLatency && packet * 2 < outputBlock;
        const double minMargin = activeLowLatency
            ? std::clamp (0.5 * outputBlock + omx::SincTable::taps - packet,
                          kLowLatMinMargin, kLowLatInitMargin)
            : kMinMargin;
        margin = std::max (margin, minMargin);
        const double target = packet + outputBlock + margin;
        if (process)
            urgentUntil.store ((uint64_t) (readPos + (numFrames * step) + std::max (packet, outputBlock)
                                          + omx::SincTable::taps), std::memory_order_relaxed);
        delayFrames.store ((float) (target / step), std::memory_order_relaxed);
        delayMs.store ((float) (1000.0 * target / wr), std::memory_order_relaxed);
        double fill = (double) w - readPos;
        fillMs.store ((float) (1000.0 * std::max (0.0, fill) / wr), std::memory_order_relaxed);

        if (! primed)
        {
            // Short writers can see two callbacks close together at startup.
            // A recovering process already has a known read position and can
            // restart even when only a short fragment has arrived.
            const double prime = recoveringApp ? numFrames * step
                               : caughtUp ? std::min (target, packet + outputBlock + kLowLatMinMargin)
                               : shortWriter ? std::clamp (2 * outputBlock, target, target + kLowLatInitMargin)
                                             : target;
            if ((double) w < prime || fill < prime)
            {
                // A short notification may never fill the target. Start it
                // within the normal pre-roll even if no next packet arrives.
                if (! process || fill <= 0.0 || (! recoveringApp && primeWait * step < target))
                {
                    if (process && ! recoveringApp && fill > 0.0) primeWait += numFrames;
                    return silence (outL, outR, numFrames);
                }
            }

            primeWait = 0;
            primed = true;
            // A short pre-roll can require a second packet to prime. Do not
            // discard the attack of the first packet or replay consumed audio.
            const auto resume = resumeAt.load (std::memory_order_relaxed);
            appTimerSeen = process || resume != 0;
            const auto start = process ? std::max (readPos, (double) w - prime) : (double) w - prime;
            if (! caughtUp && ! recoveringApp)
                readPos = appTimerSeen && readPos <= (double) resume ? std::min (start, (double) resume) : start;
            recoveringApp = false;
            avgFill = target;
            previousFill = target;
            fill = (double) w - readPos;
            cableGap = false;
            fadeFromL = lastL * (float) releaseLeft / releaseLength;
            fadeFromR = lastR * (float) releaseLeft / releaseLength;
            fadeInPos = 0;   // resume with a short fade instead of a click
        }

        const double required = numFrames * step * 1.01 + 12.0;   // includes sinc look-ahead
        if (appTimerSeen && idle < w && readPos + numFrames * step >= (double) idle)
        {
            primed = false;
            return drainTail (outL, outR, numFrames, step, idle);
        }

        // A 10 ms app packet and a 10 ms mixer callback can slip past
        // each other even though neither is a short writer. Learn from a
        // shallow read only after we know it wasn't the end of playback.
        if (appTimerSeen && activeLowLatency && idle >= w && ! silentTail
            && (! process || reserveReached) && fill - required < 0.75 * std::min (packet, outputBlock))
            appLowWater = true;

        // A virtual output uses the actual resampling step below. It can
        // safely finish a block even if just the sinc look-ahead is missing.
        if (! cableOutput && fill < required)
        {
            // We may be missing only the sinc guard, not any audio. The
            // bounded tail reader can finish this block without a restart.
            if (appTimerSeen && idle >= w && fill >= numFrames * step * 0.997)
                return drainTail (outL, outR, numFrames, step * 0.997, w); // rebuild the guard within the normal 0.3% limit

            primed = false;
            if (silentTail)
            {
                // Windows explicitly ended in silence. Drain its ramp and
                // resume at the next packet without waiting for a new pre-roll.
                recoveringApp = true;
                ratioAnchored = appLowWater = reserveReached = false;
                return drainTail (outL, outR, numFrames, step, w);
            }
            if (appTimerSeen && idle >= w)
            {
                gapFault = readFault (numFrames);
                gapAt = w;
                gapFrames = numFrames;
                ratioAnchored = false;
                return drainTail (outL, outR, numFrames, step, w, process);
            }
            recordUnderrun (step, readFault (numFrames));
            return silence (outL, outR, numFrames);
        }

        // A near miss on a short producer is evidence of jitter even if the
        // reader just managed to finish the block.
        constexpr double marginStep = 64.0;
        if (shortWriter && fill - required < 2 * marginStep)
        {
            framesSinceUnderrun = 0;
            if (fill - required < marginStep)
                margin = std::max (margin, kLowLatInitMargin + marginStep);
        }
        else
            framesSinceUnderrun += numFrames;
        const double floor = std::max (minMargin, marginFloor);
        // Browser bursts can be tens of seconds apart. Retire their extra
        // reserve more slowly than the ordinary startup margin.
        const double settleSeconds = appTimerSeen && activeLowLatency && margin > kLowLatInitMargin ? 45.0 : 8.0;
        if (framesSinceUnderrun > (int64_t) (rate * settleSeconds) && margin > floor)
        {
            margin = std::max (floor, margin - marginStep);
            framesSinceUnderrun = 0;
        }

        if (fill > target * 4.0 + 4096.0 || fill > (double) capacity * 0.75)
        {
            readPos = (double) w - target;   // way behind (e.g. after a stall): jump forward
            avgFill = target;
        }

        // Slow, gentle correction: real clock drift is well under 0.1%, so a small, smoothed
        // nudge keeps the fill steady without audible pitch wobble. A clock too far off for it
        // (rateRatio, e.g. a timer-driven VAC cable) is scaled out first.
        // A drifting VAC clock also wobbles: once locked, a wider and firmer nudge follows it.
        const bool followCable = ratioLocked && ! process;
        const double nudge = followCable ? 0.01 : 0.003;
        const double gain = followCable ? 2.0e-5 : 1.0e-5;
        // With long callbacks a fixed 0.002 average lags behind the new
        // target and can drain the reserve it just built. For a correction
        // gain g per block the critically damped average is 4g / (1+g)^2.
        const double feedback = numFrames * step * gain;
        const double alpha = (appTimerSeen || matchedCable) && activeLowLatency && ! followCable
                           ? std::clamp (4.0 * feedback / ((1.0 + feedback) * (1.0 + feedback)), 0.002, 0.04)
                           : 0.002;
        avgFill += alpha * (fill - avgFill);
        if (process && ! silentTail && std::min (fill, previousFill) >= target - omx::SincTable::taps)
            reserveReached = true;
        // An app or virtual output can wake twice before another writer
        // packet arrives. When two readings both lack that reserve, use
        // the smaller deficit as an early brake while the average catches
        // up. One out-of-order packet alone never changes this term.
        double brake = 0.0;
        if ((matchedCable || process) && activeLowLatency && ! ratioLocked && ! cableGap)
        {
            const double reserve = std::min (target, 2.0 * outputBlock + omx::SincTable::taps / 2);
            const double deficit = reserve - std::max (fill, previousFill);
            if (deficit > 0)
            {
                // Stop a stale high average from speeding up a shrinking queue.
                avgFill = std::min (avgFill, target);
                brake = std::min (deficit * gain, 0.001);
            }
        }
        previousFill = fill;
        const double correction = rateRatio * std::clamp (1.0 + (avgFill - target) * gain - brake, 1.0 - nudge, 1.0 + nudge);
        // Include the fine fill adjustment, excluding sample rate conversion.
        correctionPpm.store ((float) ((correction - 1.0) * 1.0e6), std::memory_order_relaxed);
        const double s = step * correction;

        if (cableOutput)
        {
            // Recheck once in case the main callback just published a block.
            // Never wait on the mixer and never read unpublished ring slots.
            const double guarded = numFrames * s + omx::SincTable::taps / 2;
            const auto end = fill < guarded ? written.load (std::memory_order_acquire) : w;
            const double ready = (double) end - readPos;
            if (cableGap && ready > 0.0)
            {
                // A very short gap can end in the middle of the release ramp.
                const float tail = (float) releaseLeft / releaseLength;
                fadeFromL = lastL * tail;
                fadeFromR = lastR * tail;
                fadeInPos = 0;
            }
            if (ready < guarded)
            {
                // Only borrow samples within the existing drift tolerance.
                // If that cannot cover the callback, preserve all real audio
                // and taper only the missing portion. Keep the normal target.
                const double slowest = step * rateRatio * (1.0 - nudge);
                const double increment = ready >= numFrames * slowest ? slowest : step * rateRatio;
                correctionPpm.store ((float) ((increment / step - 1.0) * 1.0e6), std::memory_order_relaxed);
                drainTail (outL, outR, numFrames, increment, end, ! cableGap);
                // An unlocked timer-driven VAC can run over 1% fast, outside
                // the normal correction range. Keep its existing acquisition
                // policy only after real loss, never for missing filter taps.
                if (cableGap && ! matchedCable && ! ratioLocked)
                {
                    primed = false;
                    raiseDeviceMargin (step);
                }
                return;
            }
            cableGap = false;
        }

        for (int i = 0; i < numFrames; ++i)
        {
            const auto idx = (int64_t) std::floor (readPos);
            const float t = (float) (readPos - (double) idx);
            outL[i] = sinc.at (buf[0].data(), mask, idx, t);
            outR[i] = sinc.at (buf[1].data(), mask, idx, t);
            readPos += s;

            fadeIn (outL[i], outR[i]);
        }

        if ((appTimerSeen || cableOutput) && numFrames > 0)
            rememberEnd (outL[numFrames - 1], outR[numFrames - 1]);
        publishReadPosition();
    }

    // Any thread: the delay this bridge adds, in reader samples (writer block + reader block + margin).
    float getDelayFrames() const noexcept { return delayFrames.load (std::memory_order_relaxed); }

    // Diagnostics
    std::atomic<int> underruns { 0 }, overruns { 0 };
    int lastMissingFrames() const noexcept { return missingFrames.load (std::memory_order_relaxed); }
    std::atomic<int> pendingDiscontinuities { 0 }; // Windows packet flags, separate from bridge xruns
    static constexpr double appPauseSeconds = 0.100;
    std::atomic<bool> processLoopback { false };
    float getDelayMs() const noexcept { return delayMs.load (std::memory_order_relaxed); }
    float getFillMs() const noexcept { return fillMs.load (std::memory_order_relaxed); }
    int getWriterBlock() const noexcept { return writerBlock.load (std::memory_order_relaxed); }
    float getMeasuredRatio() const noexcept { return ratioSeen.load (std::memory_order_relaxed); }
    float getCorrectionPpm() const noexcept { return correctionPpm.load (std::memory_order_relaxed); }
    float getAppliedRatio() const noexcept { return appliedRatio.load (std::memory_order_relaxed); }
    int getReaderBlock() const noexcept { return readerBlockSeen.load (std::memory_order_relaxed); }
    // Samples per wall-clock second each side has really moved since it started (0 until 1 s).
    double measuredWriterRate() const noexcept { return measured ((double) written.load(), writerT0.load()); }
    double measuredReaderRate() const noexcept { return measured ((double) readerFrames.load(), readerT0.load()); }

private:
    static double nowMs() noexcept
    {
        return std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    static double measured (double frames, double t0) noexcept
    {
        const double secs = (nowMs() - t0) / 1000.0;
        return t0 > 0.0 && secs >= 1.0 ? frames / secs : 0.0;
    }
    void fadeIn (float& l, float& r) noexcept
    {
        if (fadeInPos >= fadeInLength) return;
        const float g = (float) fadeInPos++ / (float) fadeInLength;
        l = l * g + fadeFromL * (1.0f - g);
        r = r * g + fadeFromR * (1.0f - g);
    }
    void rememberEnd (float l, float r) noexcept
    {
        lastL = l;
        lastR = r;
        releaseLeft = releaseLength;
    }

    void silence (float* l, float* r, int n) noexcept
    {
        // Only missing samples are replaced. Preserve every real sample and
        // taper the boundary over 0.67 ms at 48 kHz, including across callbacks.
        int i = 0;
        while (i < n && releaseLeft > 0)
        {
            const float g = (float) --releaseLeft / (float) releaseLength;
            l[i] = lastL * g;
            r[i] = lastR * g;
            ++i;
        }
        std::fill (l + i, l + n, 0.0f);
        std::fill (r + i, r + n, 0.0f);
    }

    Fault readFault (int frames) const noexcept
    {
        Fault f { nowMs(), getFillMs(), getDelayMs(), getWriterBlock(), frames };
        const auto packet = lastPacketMs.load (std::memory_order_relaxed);
        const auto poll = lastPollMs.load (std::memory_order_relaxed);
        if (packet > 0) f.packetAgeMs = (float) std::max (0.0, f.atMs - packet);
        if (poll > 0) f.pollAgeMs = (float) std::max (0.0, f.atMs - poll);
        return f;
    }
    Fault gapFault;
    void recordUnderrun (double step, Fault fault) noexcept
    {
        if (boundary.load (std::memory_order_acquire) != running) return;
        firstUnder.publish (fault);
        underruns.fetch_add (1, std::memory_order_release);
        if (processLoopback.load (std::memory_order_relaxed))
        {
            // Repeated late packets must not permanently train a browser up
            // to the 8192-frame device limit. Decay the reserve after recovery.
            const double packet = std::clamp ((double) writerBlock.load (std::memory_order_relaxed), 96.0, 480.0);
            const double limit = (activeLowLatency ? kLowLatMinMargin : kMinMargin) + 2 * packet;
            // Repeated short reads during recovery do not justify another
            // packet of delay until the existing reserve has actually filled.
            if (margin < limit - packet || reserveReached)
                margin = std::max (margin, std::min (margin + packet, limit));
            reserveReached = false;
        }
        else
            raiseDeviceMargin (step);
        framesSinceUnderrun = 0;
    }

    void raiseDeviceMargin (double step) noexcept
    {
        margin = std::min (margin + std::max (activeLowLatency ? 160.0 : 256.0, readerBlock * step), 8192.0);
        marginFloor = std::max (marginFloor, margin);
        framesSinceUnderrun = 0;
    }

    // For a first, unexpected gap in steady pitched audio, fade a matched
    // cycle instead of a held sample. Never consume future packets or repeat
    // across callbacks. Reject noise, transients and short/quiet histories.
    static constexpr int history = 1024;
    int extendTone (float* l, float* r, int n, uint64_t w) noexcept
    {
        if (n < 64 || capacity < 4096 || w < resumeAt.load (std::memory_order_relaxed) + history)
            return 0;

        constexpr int window = 48;
        float energy = 0.0f;
        for (int j = 1; j <= window; ++j)
        {
            const auto k = (w - j) & mask;
            energy += buf[0][k] * buf[0][k] + buf[1][k] * buf[1][k];
        }
        if (energy < 1.0e-6f) return 0;
        const auto error = [&] (int lag, int length, float limit)
        {
            float sum = 0.0f;
            for (int j = 1; j <= length && sum < limit; ++j)
            {
                const auto k = (w - j) & mask, p = (w - j - lag) & mask;
                const float dl = buf[0][k] - buf[0][p], dr = buf[1][k] - buf[1][p];
                sum += dl * dl + dr * dr;
            }
            return sum;
        };
        int period = 0;
        float best = 0.01f * energy;
        for (int lag = window; lag <= 480; ++lag)
        {
            const float e = error (lag, window, best);
            if (e < best) { best = e; period = lag; }
        }
        if (period == 0) return 0;
        const float limit = 0.02f * energy * (float) period / window;
        if (error (period, period, limit) >= limit) return 0;

        const int count = std::min (n, 480);
        for (int j = 0; j < count; ++j)
        {
            const auto k = (w - period + j % period) & mask;
            const float mix = std::min (1.0f, (j + 1) / 8.0f);
            const float gain = (float) (count - 1 - j) / (float) count;
            l[j] = gain * (lastL + mix * (buf[0][k] - lastL));
            r[j] = gain * (lastR + mix * (buf[1][k] - lastR));
        }
        releaseLeft = 0;
        return count;
    }

    // Finish the last partial packet without reading any unpublished ring slots.
    // Extend the last published value through the sinc look-ahead. Padding
    // with zeros would introduce a step before the release can start.
    void drainTail (float* l, float* r, int n, double step, uint64_t w, bool firstGap = false) noexcept
    {
        int i = 0;
        for (; i < n && readPos < (double) w; ++i, readPos += step)
        {
            const auto idx = (int64_t) readPos;
            const auto t = (float) (readPos - (double) idx);
            if (idx + 8 < (int64_t) w)
            {
                l[i] = sinc.at (buf[0].data(), mask, idx, t);
                r[i] = sinc.at (buf[1].data(), mask, idx, t);
            }
            else
            {
                float a[16], b[16];
                for (int j = 0; j < 16; ++j)
                {
                    const auto k = (uint64_t) std::min (idx - 7 + j, (int64_t) w - 1) & mask;
                    a[j] = buf[0][k];
                    b[j] = buf[1][k];
                }
                l[i] = sinc.at (a, 15, 7, t);
                r[i] = sinc.at (b, 15, 7, t);
            }
            fadeIn (l[i], r[i]);
        }
        if (cableOutput)
        {
            // Count a continuous starvation episode once. A missing filter
            // guard alone has not cost the listener any samples.
            if (i < n && ! cableGap && boundary.load (std::memory_order_acquire) == running)
            {
                missingFrames.store (n - i, std::memory_order_relaxed);
                firstUnder.publish (readFault (n));
                underruns.fetch_add (1, std::memory_order_release);
            }
            cableGap = i < n;
        }
        if (i > 0) rememberEnd (l[i - 1], r[i - 1]);
        if (firstGap && step == 1.0)
            i += extendTone (l + i, r + i, n - i, w);
        silence (l + i, r + i, n - i);
        readPos = std::min (readPos, (double) w);
        publishReadPosition();
    }

    void publishReadPosition() noexcept
    {
        // Retaining past samples affects the ring's free space, not playback delay.
        const int keep = capacity >= 4096 && (cableOutput || processLoopback.load (std::memory_order_relaxed))
                       ? history : 10;
        readFloor.store ((uint64_t) std::max<int64_t> (0, (int64_t) std::floor (readPos) - keep),
                         std::memory_order_release);
    }

    const uint64_t capacity, mask;
    std::vector<float> buf[2];

    static constexpr uint64_t running = UINT64_MAX, stopped = running - 1;
    std::atomic<uint64_t> boundary { running };
    std::atomic<uint64_t> written { 0 }, silenceFrom { UINT64_MAX }, resumeAt { 0 };
    std::atomic<uint64_t> silentEnd { 0 }, lastPause { UINT64_MAX }, urgentUntil { 0 };
    std::atomic<double> lastPollMs { 0 }, lastPacketMs { 0 };
    bool writingSilence = false;
    std::atomic<uint64_t> readFloor { 0 };
    std::atomic<double> writerRate { 0.0 };
    int windowFrames = 0, windowPeak = 0, previousPeak = 0, previousPacket = 0;  // writer only
    std::atomic<int> writerBlock { 0 };
    std::atomic<float> fillMs { 0 };
    std::atomic<bool> lowLatencyRequested { false };
    std::atomic<bool> monoWriter { false };
    std::atomic<float> delayFrames { 0.0f }, delayMs { 0.0f };
    std::atomic<int> readerBlockSeen { 0 };
    std::atomic<float> ratioSeen { 0.0f }, appliedRatio { 1.0f }, correctionPpm { 0.0f };
    std::atomic<double> writerT0 { 0.0 }, readerT0 { 0.0 };
    std::atomic<uint64_t> readerFrames { 0 };

    // Reader-only state
    omx::SincTable sinc;
    double designedStep = 1.0;
    double readPos = 0.0;
    double avgFill = 0.0;
    static constexpr double kInitMargin       = 960.0;   // ~20 ms @ 48 kHz conservative shared WASAPI
    static constexpr double kMinMargin        = 480.0;   // ~10 ms @ 48 kHz
    static constexpr double kLowLatInitMargin = 240.0;   //  ~5.0 ms @ 48 kHz low-latency mode
    static constexpr double kLowLatMinMargin  = 96.0;    //  ~2.0 ms @ 48 kHz
    bool activeLowLatency = false;
    double margin = kInitMargin;
    double previousFill = 0.0;
    double marginFloor = 0.0;   // the margin after the last underrun: shrinking stops here
    // Writer-vs-reader clock ratio, measured over windows of samples each side moved (the first
    // second is skipped: startup bursts). Used only once it's past what the nudge covers, so
    // hardware links never see its measurement noise (about 0.25% on a 4 s window), and then
    // kept following it, since a timer-driven VAC cable's speed wanders while apps attach.
    double rateRatio = 1.0, previousWindowRatio = 1.0;
    bool ratioAnchored = false, ratioLocked = false;
    uint64_t anchorWritten = 0, anchorRead = 0, lastObservedWrite = 0;

    void trackRateRatio (uint64_t w, double step, double rate, bool matchedCable) noexcept
    {
        const uint64_t r = readerFrames.load (std::memory_order_relaxed);
        if (! ratioAnchored)
        {
            if ((double) r >= rate)
            {
                anchorWritten = w;
                anchorRead = r;
                previousWindowRatio = 1.0;
                ratioAnchored = true;
            }
            return;
        }
        const double span = (double) (r - anchorRead);
        if (span < rate * 2.0)
            return;

        const double measured = (double) (w - anchorWritten) / span / step;
        const double off = std::abs (measured - 1.0);
        // Equal-period Windows output and mixer callbacks can also bunch
        // at a clock boundary. Keep the fast VAC tracker for shorter pulls.
        if (processLoopback.load (std::memory_order_relaxed) || (matchedCable && ! ratioLocked))
        {
            // Two packets crossing a 2 s measurement boundary look like a 1%
            // clock error, then a 1% error in the opposite direction. Require
            // two consecutive windows to agree before changing the base rate.
            // Keep the jitter reserve and damped controller in either case.
            const double delta = measured - 1.0, prior = previousWindowRatio - 1.0;
            if (off > 0.004 && off < 0.03 && std::abs (prior) > 0.004 && std::abs (prior) < 0.03
                && delta * prior > 0.0)
            {
                rateRatio = (measured + previousWindowRatio) * 0.5;
                ratioLocked = true;
            }
            else if (ratioLocked && std::abs ((delta + prior) * 0.5) < 0.003)
            {
                rateRatio = 1.0;
                ratioLocked = false;
            }
            previousWindowRatio = measured;
        }
        else if (! ratioLocked)
        {
            // A big offset shows after 2 s; a small one needs a 4 s window to rise above the noise.
            const bool clearlyOff = off > 0.008 || (span >= rate * 4.0 && off > 0.004);
            if (clearlyOff && off < 0.03)
            {
                ratioLocked = true;
                rateRatio = measured;
                margin = activeLowLatency ? kLowLatInitMargin : kInitMargin;   // earlier underruns were the drift
                marginFloor = 0.0;
            }
            else if (span < rate * 4.0)
            {
                return;   // keep widening this window
            }
        }
        else if (span < rate * 8.0)
        {
            return;   // once locked, longer windows: half the measurement noise
        }
        else
        {
            rateRatio = std::clamp (rateRatio + 0.5 * (measured - rateRatio), 0.97, 1.03);
        }
        anchorWritten = w;
        anchorRead = r;
        ratioSeen.store ((float) measured, std::memory_order_relaxed);
        appliedRatio.store ((float) rateRatio, std::memory_order_relaxed);
    }

public:
    // Before the reader starts: carry a ratio learned by an earlier bridge on the same device.
    void seedRateRatio (double ratio) noexcept
    {
        if (std::abs (ratio - 1.0) > 0.003 && std::abs (ratio - 1.0) < 0.03)
        {
            rateRatio = ratio;
            ratioLocked = true;
            appliedRatio.store ((float) ratio, std::memory_order_relaxed);
        }
    }

private:
    bool cableOutput = false, cableGap = false;
    std::atomic<int> missingFrames { 0 };
    float fadeFromL = 0.0f, fadeFromR = 0.0f;
    int readerBlock = 0;
    bool primed = false, appTimerSeen = false, appLowWater = false, recoveringApp = false;
    bool reserveReached = false;
    static constexpr int releaseLength = 32;
    int releaseLeft = 0;
    float lastL = 0.0f, lastR = 0.0f;
    uint64_t gapAt = 0;
    int gapFrames = 0, primeWait = 0;
    int64_t framesSinceUnderrun = 0;
    static constexpr int fadeInLength = 64;   // ~1.3 ms at 48 kHz
    int fadeInPos = fadeInLength;
};
