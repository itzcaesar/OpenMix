#include "creator/MediaPlayer.h"
#include <unordered_map>
#include "creator/Soundboard.h"
#include "creator/StreamResolver.h"
#include "app/AppSettings.h"
#include <algorithm>
#include <cmath>

namespace
{
    inline float evalFade (float norm, int curve) noexcept
    {
        const float u = juce::jlimit (0.0f, 1.0f, norm);
        switch (curve)
        {
            case MediaPlayer::FadeLinear: return u;
            case MediaPlayer::FadeLog:    return std::sin (u * juce::MathConstants<float>::halfPi);
            case MediaPlayer::FadeSCurve:
            default:                      return 0.5f - 0.5f * std::cos (u * juce::MathConstants<float>::pi);
        }
    }

    juce::String cacheKeyForFile (const juce::File& file)
    {
        const auto s = file.getFullPathName() + "|" + juce::String (file.getSize())
                     + "|" + juce::String (file.getLastModificationTime().toMilliseconds());
        return juce::SHA256 (s.toUTF8()).toHexString().substring (0, 24);
    }

    juce::File getMediaCacheFolder()
    {
        return AppSettings::getLogFolder().getChildFile ("MediaCache");
    }

    // Lightweight beat estimator: 10 ms onset energy envelope autocorrelation on [60..190 BPM].
    double estimateBpmFromReader (juce::AudioFormatReader& reader)
    {
        if (reader.sampleRate <= 0.0 || reader.lengthInSamples <= (juce::int64) (reader.sampleRate * 4.0))
            return 0.0;

        const double sr = reader.sampleRate;
        const int hopSamples = juce::jmax (1, (int) std::llround (sr * 0.01));   // 100 Hz envelope
        const double totalSec = (double) reader.lengthInSamples / sr;
        const double scanSec = juce::jmin (45.0, totalSec);
        const double startSec = totalSec > 60.0 ? (totalSec - scanSec) * 0.35 : 0.0;
        const juce::int64 startSample = (juce::int64) std::llround (startSec * sr);
        const int totalFrames = (int) std::floor ((scanSec * sr) / (double) hopSamples);
        if (totalFrames < 300)
            return 0.0;

        std::vector<float> env ((size_t) totalFrames, 0.0f);
        juce::AudioBuffer<float> buf (2, hopSamples);
        for (int f = 0; f < totalFrames; ++f)
        {
            const juce::int64 pos = startSample + (juce::int64) f * hopSamples;
            reader.read (&buf, 0, hopSamples, pos, true, reader.numChannels > 1);
            const float* l = buf.getReadPointer (0);
            const float* r = buf.getNumChannels() > 1 ? buf.getReadPointer (1) : l;
            double e = 0.0;
            for (int i = 0; i < hopSamples; i += 4)
            {
                const double m = 0.5 * ((double) l[i] + (double) r[i]);
                e += m * m;
            }
            env[(size_t) f] = (float) std::sqrt (e / (double) juce::jmax (1, hopSamples / 4));
        }

        // Half-wave rectified onset novelty
        std::vector<float> onset ((size_t) totalFrames, 0.0f);
        double meanOnset = 0.0;
        for (int f = 1; f < totalFrames; ++f)
        {
            const float d = juce::jmax (0.0f, env[(size_t) f] - env[(size_t) f - 1]);
            onset[(size_t) f] = d;
            meanOnset += d;
        }
        meanOnset /= (double) totalFrames;
        if (meanOnset < 1.0e-5)
            return 0.0;

        const double envRate = sr / (double) hopSamples;   // ~100 Hz
        const int minLag = juce::jmax (10, (int) std::floor (envRate * 60.0 / 190.0));
        const int maxLag = juce::jmin (totalFrames / 2, (int) std::ceil (envRate * 60.0 / 60.0));
        if (maxLag <= minLag)
            return 0.0;

        int bestLag = minLag;
        double bestScore = -1.0;
        for (int lag = minLag; lag <= maxLag; ++lag)
        {
            double corr = 0.0;
            for (int f = 1; f + lag < totalFrames; ++f)
                corr += (double) onset[(size_t) f] * (double) onset[(size_t) (f + lag)];

            // Mild Gaussian weight centered near 118 BPM to reduce half/double-time octave flips.
            const double candBpm = (60.0 * envRate) / (double) lag;
            const double octBias = 1.0 + 0.22 * std::exp (-0.5 * std::pow ((candBpm - 118.0) / 36.0, 2.0));
            const double score = corr * octBias;
            if (score > bestScore)
            {
                bestScore = score;
                bestLag = lag;
            }
        }
        return std::round (((60.0 * envRate) / (double) bestLag) * 10.0) / 10.0;
    }

    // Dual-channel WSOLA overlap-add time scaler used only when independent pitch shifting is active.
    // Stretches source PCM by pitchRatio at original pitch so downstream resampling at pitchRatio*speed
    // achieves independent tempo (speed) and pitch (pitchRatio) cleanly without metallic phasing.
    class WsolaStretcher
    {
    public:
        static constexpr int kWin = 2048;        // ~42 ms at 48 kHz
        static constexpr int kHopSyn = 512;      // 75% overlap
        static constexpr int kSearch = 160;      // +/-3.3 ms search radius
        static constexpr int kInCap = 16384;

        WsolaStretcher()
        {
            hann.resize ((size_t) kWin);
            float normSum = 0.0f;
            for (int i = 0; i < kWin; ++i)
            {
                const float w = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) kWin);
                hann[(size_t) i] = w;
            }
            for (int i = 0; i < kWin; i += kHopSyn)
                normSum += hann[(size_t) i] * hann[(size_t) i];
            invNorm = normSum > 0.0f ? (1.0f / normSum) : 1.0f;

            inL.assign ((size_t) kInCap, 0.0f);
            inR.assign ((size_t) kInCap, 0.0f);
            inTime.assign ((size_t) kInCap, 0.0);
            olaL.assign ((size_t) kWin, 0.0f);
            olaR.assign ((size_t) kWin, 0.0f);
            refTail.assign ((size_t) kWin, 0.0f);
            outL.assign ((size_t) kHopSyn, 0.0f);
            outR.assign ((size_t) kHopSyn, 0.0f);
            outTime.assign ((size_t) kHopSyn, 0.0);
        }

        void reset()
        {
            inWrite = inConsumed = 0;
            std::fill (olaL.begin(), olaL.end(), 0.0f);
            std::fill (olaR.begin(), olaR.end(), 0.0f);
            std::fill (refTail.begin(), refTail.end(), 0.0f);
            firstFrame = true;
            inCursor = 0.0;
        }

        int availableInput() const noexcept { return (int) (inWrite - inConsumed); }
        int freeInputSpace() const noexcept { return kInCap - availableInput() - 1; }

        void pushInput (const float* l, const float* r, double startTimeSec, double dtSec, int n)
        {
            for (int i = 0; i < n; ++i)
            {
                const size_t idx = (size_t) (inWrite % kInCap);
                inL[idx] = l[i];
                inR[idx] = r[i];
                inTime[idx] = startTimeSec + (double) i * dtSec;
                ++inWrite;
            }
        }

        void pushSilence (int n, double startTimeSec, double dtSec)
        {
            const int toPush = juce::jmin (n, freeInputSpace());
            for (int i = 0; i < toPush; ++i)
            {
                const size_t idx = (size_t) (inWrite % kInCap);
                inL[idx] = 0.0f;
                inR[idx] = 0.0f;
                inTime[idx] = startTimeSec + (double) i * dtSec;
                ++inWrite;
            }
        }

        bool canProduce() const noexcept
        {
            return availableInput() >= kWin + kSearch + 64;
        }

        int produceHop (double pitchRatio)
        {
            const int avail = availableInput();
            const double stepIn = (double) kHopSyn / juce::jlimit (0.4, 2.5, pitchRatio);
            int baseOff = firstFrame ? 0 : juce::jlimit (0, juce::jmax (0, avail - kWin), (int) std::llround (inCursor));

            int bestOff = baseOff;
            if (! firstFrame && avail >= baseOff + kWin + kSearch)
            {
                const int lo = juce::jmax (0, baseOff - kSearch);
                const int hi = juce::jmin (avail - kWin, baseOff + kSearch);
                double bestCorr = -1.0e18;
                const int cmpLen = kWin - kHopSyn;
                for (int cand = lo; cand <= hi; cand += 2)
                {
                    double dot = 0.0;
                    for (int k = 0; k < cmpLen; k += 4)
                    {
                        const size_t idx = (size_t) ((inConsumed + cand + k) % kInCap);
                        const float mono = 0.5f * (inL[idx] + inR[idx]);
                        dot += (double) mono * (double) refTail[(size_t) k];
                    }
                    if (dot > bestCorr)
                    {
                        bestCorr = dot;
                        bestOff = cand;
                    }
                }
            }

            // Overlap-add Hann-windowed analysis grain onto ola buffer.
            for (int i = 0; i < kWin; ++i)
            {
                const size_t idx = (size_t) ((inConsumed + bestOff + i) % kInCap);
                const float w = hann[(size_t) i] * invNorm;
                olaL[(size_t) i] += inL[idx] * w;
                olaR[(size_t) i] += inR[idx] * w;
            }

            // Emit kHopSyn samples and remember reference tail for next WSOLA correlation.
            for (int i = 0; i < kHopSyn; ++i)
            {
                outL[(size_t) i] = olaL[(size_t) i];
                outR[(size_t) i] = olaR[(size_t) i];
                const size_t idx = (size_t) ((inConsumed + bestOff + i) % kInCap);
                outTime[(size_t) i] = inTime[idx];
            }
            for (int i = 0; i < kWin - kHopSyn; ++i)
            {
                olaL[(size_t) i] = olaL[(size_t) (i + kHopSyn)];
                olaR[(size_t) i] = olaR[(size_t) (i + kHopSyn)];
                const size_t idx = (size_t) ((inConsumed + bestOff + kHopSyn + i) % kInCap);
                refTail[(size_t) i] = 0.5f * (inL[idx] + inR[idx]) * hann[(size_t) i];
            }
            for (int i = kWin - kHopSyn; i < kWin; ++i)
                olaL[(size_t) i] = olaR[(size_t) i] = 0.0f;

            firstFrame = false;
            inCursor = (double) bestOff + stepIn;
            const int drop = juce::jmax (0, (int) std::floor (inCursor) - kSearch);
            if (drop > 0)
            {
                inConsumed += drop;
                inCursor -= (double) drop;
            }
            return kHopSyn;
        }

        std::vector<float> outL, outR;
        std::vector<double> outTime;

    private:
        std::vector<float> hann, inL, inR, olaL, olaR, refTail;
        std::vector<double> inTime;
        float invNorm = 1.0f;
        juce::int64 inWrite = 0, inConsumed = 0;
        double inCursor = 0.0;
        bool firstFrame = true;
    };
}

//==============================================================================
struct MediaPlayer::Deck
{
    static constexpr juce::uint64 kRingCap = 131072;   // ~2.7 s stereo @ 48 kHz
    static constexpr juce::uint64 kRingMask = kRingCap - 1;

    Deck()
    {
        bufL.assign ((size_t) kRingCap, 0.0f);
        bufR.assign ((size_t) kRingCap, 0.0f);
        timeRing.assign ((size_t) kRingCap, 0.0);
    }

    // Lock-free SPSC ring read on audio thread, written on DecodeThread.
    std::vector<float> bufL, bufR;
    std::vector<double> timeRing;
    std::atomic<juce::uint64> writePos { 0 };
    std::atomic<juce::uint64> readPos { 0 };       // written only by the audio thread
    std::atomic<juce::uint64> discardBefore { 0 }; // decoder's flush marker: everything before it is stale
    std::atomic<bool> active { false };

    // Effective read cursor: the decoder never writes readPos, it flushes by advancing discardBefore.
    juce::uint64 readCursor() const noexcept
    {
        return juce::jmax (readPos.load (std::memory_order_acquire), discardBefore.load (std::memory_order_acquire));
    }

    // Decoder thread: drop buffered audio without racing the audio thread's readPos store.
    // shortcut: new writes may overwrite stale slots the audio thread is mid-reading, a one-block blip at a seek point only.
    void flush() noexcept
    {
        discardBefore.store (writePos.load (std::memory_order_relaxed), std::memory_order_release);
    }
    std::atomic<bool> endOfStream { false };

    // Live track parameters mirrored atomically so audio thread computes fades/gains glitch-free.
    std::atomic<double> trimStartSec { 0.0 }, trimEndSec { 0.0 };
    std::atomic<float> fadeInSec { 0.0f }, fadeOutSec { 0.0f }, trackGainLin { 1.0f };
    std::atomic<int> fadeCurve { FadeSCurve };
    juce::String loadedTrackId;
    juce::uint64 paramGeneration = 0;
};

//==============================================================================
class MediaPlayer::DecodeThread : public juce::Thread
{
public:
    explicit DecodeThread (MediaPlayer& o) : juce::Thread ("OpenMix media decode"), owner (o) {}

    struct Request
    {
        bool pending = false;
        int deckIndex = 0;
        juce::String trackId;
        double startSec = -1.0;
        bool clearRing = true;
    };

    void requestLoad (int deckIdx, const juce::String& trackId, double startSec, bool clearRing = true)
    {
        {
            const juce::ScopedLock sl (reqLock);
            requests[(size_t) deckIdx] = { true, deckIdx, trackId, startSec, clearRing };
        }
        notify();
    }

    void requestSeek (int deckIdx, double sec)
    {
        {
            const juce::ScopedLock sl (reqLock);
            seekTargets[(size_t) deckIdx] = sec;
            seekFlags[(size_t) deckIdx] = true;
        }
        notify();
    }

    void requestRetime (int deckIdx)
    {
        {
            const juce::ScopedLock sl (reqLock);
            retimeFlags[(size_t) deckIdx] = true;
        }
        notify();
    }

    void requestClear (int deckIdx)
    {
        {
            const juce::ScopedLock sl (reqLock);
            clearFlags[(size_t) deckIdx] = true;
            requests[(size_t) deckIdx].pending = false;
        }
        notify();
    }

private:
    struct DeckDecoder
    {
        std::unique_ptr<juce::AudioFormatReader> reader;
        Track track;
        juce::AudioBuffer<float> chunk;
        std::vector<float> monoInL, monoInR;
        WsolaStretcher wsola;
        std::vector<float> resampSrcL, resampSrcR;
        std::vector<double> resampSrcT;
        juce::int64 nextSample = 0;
        double fracPos = 0.0;
        double activeCrossfadeJumpTarget = -1.0;
        juce::String preloadedNextForId;
        bool reachedTrimEnd = false;
        bool triggeredXfade = false;
        bool triggeredPrefetch = false;
        bool wsolaFlushed = false;

        // Crossfade target whose stream is being opened off-thread (network opens can take seconds).
        struct PendingOpen
        {
            Track track;
            std::unique_ptr<juce::AudioFormatReader> reader;
            std::atomic<bool> done { false };
        };
        std::shared_ptr<PendingOpen> pendingXf;

        void close()
        {
            reader.reset();
            pendingXf.reset();
            resampSrcL.clear();
            resampSrcR.clear();
            resampSrcT.clear();
            wsola.reset();
            nextSample = 0;
            fracPos = 0.0;
            reachedTrimEnd = false;
            triggeredXfade = false;
            triggeredPrefetch = false;
            wsolaFlushed = false;
            preloadedNextForId.clear();
        }
    };

    bool loadDeck (int idx, const juce::String& trackId, double startSec, bool clearRing)
    {
        auto& d = *owner.decks[(size_t) idx];
        auto& dec = decs[(size_t) idx];
        dec.close();

        auto tr = owner.getTrack (trackId);
        if (! tr.has_value())
        {
            d.active.store (false, std::memory_order_release);
            return false;
        }

        auto reader = owner.openTrackReader (*tr);
        if (! isUsable (reader))
        {
            if (tr->isStreamUrl)
            {
                if (idx == owner.primaryDeck.load (std::memory_order_acquire))
                {
                    if (StreamResolver::isWebPageUrl (tr->streamUrl))
                        owner.enqueueAnalysisPriority (trackId);
                    else
                        owner.notifyError ("Cannot decode stream audio (link expired or install Web Media Extensions for WebM/Opus).");
                }
            }
            else
            {
                {
                    const juce::ScopedLock sl (owner.lock);
                    for (auto& item : owner.library)
                        if (item.id == trackId)
                            item.missing = true;
                }
                owner.notifyStateChanged();
            }
            d.endOfStream.store (true, std::memory_order_release);
            d.active.store (false, std::memory_order_release);
            return false;
        }

        return attachDeck (idx, *tr, std::move (reader), startSec, clearRing);
    }

    static bool isUsable (const std::unique_ptr<juce::AudioFormatReader>& r)
    {
        return r != nullptr && r->sampleRate > 0.0 && r->lengthInSamples > 0;
    }

    bool attachDeck (int idx, const Track& tr, std::unique_ptr<juce::AudioFormatReader> reader, double startSec, bool clearRing)
    {
        auto& d = *owner.decks[(size_t) idx];
        auto& dec = decs[(size_t) idx];
        const auto& trackId = tr.id;
        dec.close();
        dec.track = tr;
        dec.reader = std::move (reader);
        dec.chunk.setSize (2, 4096);
        const bool liveStream = dec.track.isStreamUrl && dec.track.durationSec <= 0.0;
        const double readerDur = (double) dec.reader->lengthInSamples / dec.reader->sampleRate;
        if (! liveStream && dec.track.durationSec <= 0.0 && readerDur > 0.0)
            dec.track.durationSec = readerDur;
        const double t0 = liveStream ? 0.0 : MediaPlayer::effectiveTrimStart (dec.track);
        const double t1 = liveStream ? readerDur : MediaPlayer::effectiveTrimEnd (dec.track);
        const double seekT = (! liveStream && startSec >= 0.0) ? juce::jlimit (t0, t1, startSec) : t0;
        dec.nextSample = (juce::int64) std::llround (seekT * dec.reader->sampleRate);

        if (clearRing)
            d.flush();

        d.loadedTrackId = trackId;
        d.trimStartSec.store (t0, std::memory_order_relaxed);
        d.trimEndSec.store (t1, std::memory_order_relaxed);
        d.fadeInSec.store (tr.fadeInMs * 0.001f, std::memory_order_relaxed);
        d.fadeOutSec.store (tr.fadeOutMs * 0.001f, std::memory_order_relaxed);
        d.fadeCurve.store (tr.fadeCurve, std::memory_order_relaxed);
        const float lufs = owner.autoLufs.load (std::memory_order_relaxed) ? tr.lufsGainDb : 0.0f;
        d.trackGainLin.store (dbToGain (tr.gainDb + lufs), std::memory_order_relaxed);
        d.endOfStream.store (false, std::memory_order_release);
        d.active.store (true, std::memory_order_release);
        return true;
    }

    void seekDeck (int idx, double sec)
    {
        syncTrackParameters (idx);
        auto& d = *owner.decks[(size_t) idx];
        auto& dec = decs[(size_t) idx];
        if (dec.reader == nullptr)
            return;

        if (dec.track.isStreamUrl && dec.track.durationSec <= 0.0)
            return;   // live HTTP streams cannot seek meaningfully

        const double t0 = MediaPlayer::effectiveTrimStart (dec.track);
        const double t1 = MediaPlayer::effectiveTrimEnd (dec.track);
        const double clamped = juce::jlimit (t0, t1, sec);
        dec.resampSrcL.clear();
        dec.resampSrcR.clear();
        dec.resampSrcT.clear();
        dec.wsola.reset();
        dec.fracPos = 0.0;
        dec.reachedTrimEnd = false;
        dec.triggeredXfade = false;
        dec.pendingXf.reset();
        dec.wsolaFlushed = false;
        dec.nextSample = (juce::int64) std::llround (clamped * dec.reader->sampleRate);

        d.flush();
        d.endOfStream.store (false, std::memory_order_release);
    }

    // Live edit while playing: keep ~200 ms of what is already buffered (longer than any audio block, so the
    // audio thread never reads a slot being rewritten) and re-decode the rest with the new track settings.
    // Only the producer's writePos moves; readPos stays owned by the audio thread.
    void retimeDeck (int idx)
    {
        syncTrackParameters (idx);
        auto& d = *owner.decks[(size_t) idx];
        auto& dec = decs[(size_t) idx];
        if (dec.reader == nullptr || (dec.track.isStreamUrl && dec.track.durationSec <= 0.0))
            return;

        const auto keep = (juce::uint64) (owner.outputSampleRate.load (std::memory_order_relaxed) * 0.2);
        const auto rp = d.readCursor();
        const auto wp = d.writePos.load (std::memory_order_relaxed);
        if (wp - rp <= keep)
            return;

        const auto newWrite = rp + keep;
        const double resumeSec = d.timeRing[(size_t) ((newWrite - 1) & Deck::kRingMask)];
        dec.resampSrcL.clear();
        dec.resampSrcR.clear();
        dec.resampSrcT.clear();
        dec.wsola.reset();
        dec.fracPos = 0.0;
        dec.reachedTrimEnd = false;
        dec.wsolaFlushed = false;
        dec.nextSample = (juce::int64) std::llround (juce::jlimit (MediaPlayer::effectiveTrimStart (dec.track),
                                                                   MediaPlayer::effectiveTrimEnd (dec.track), resumeSec)
                                                     * dec.reader->sampleRate);
        d.writePos.store (newWrite, std::memory_order_release);
        d.endOfStream.store (false, std::memory_order_release);
    }

    void syncTrackParameters (int idx)
    {
        auto& dec = decs[(size_t) idx];
        auto& d = *owner.decks[(size_t) idx];
        if (dec.reader == nullptr)
            return;
        if (auto updated = owner.getTrack (dec.track.id))
        {
            dec.track = *updated;
            d.trimStartSec.store (MediaPlayer::effectiveTrimStart (dec.track), std::memory_order_relaxed);
            d.trimEndSec.store (MediaPlayer::effectiveTrimEnd (dec.track), std::memory_order_relaxed);
            d.fadeInSec.store (dec.track.fadeInMs * 0.001f, std::memory_order_relaxed);
            d.fadeOutSec.store (dec.track.fadeOutMs * 0.001f, std::memory_order_relaxed);
            d.fadeCurve.store (dec.track.fadeCurve, std::memory_order_relaxed);
            const float lufs = owner.autoLufs.load (std::memory_order_relaxed) ? dec.track.lufsGainDb : 0.0f;
            d.trackGainLin.store (dbToGain (dec.track.gainDb + lufs), std::memory_order_relaxed);
        }
    }

    void fillDeck (int idx)
    {
        auto& dec = decs[(size_t) idx];
        auto& d = *owner.decks[(size_t) idx];
        if (dec.reader == nullptr || dec.reachedTrimEnd)
            return;

        const double outRate = juce::jmax (8000.0, owner.outputSampleRate.load (std::memory_order_relaxed));
        const double srcRate = juce::jmax (8000.0, dec.reader->sampleRate);
        const bool liveStream = dec.track.isStreamUrl && dec.track.durationSec <= 0.0;
        const double t0 = liveStream ? 0.0 : MediaPlayer::effectiveTrimStart (dec.track);
        const double t1 = liveStream ? ((double) dec.reader->lengthInSamples / srcRate)
                                     : MediaPlayer::effectiveTrimEnd (dec.track);

        // Keep at least ~1.8 s buffered, never overflowing kRingCap.
        const auto targetFill = (juce::uint64) juce::jmin ((double) Deck::kRingCap - 4096.0, outRate * 1.8);

        while (! threadShouldExit())
        {
            const auto wp = d.writePos.load (std::memory_order_relaxed);
            const auto rp = d.readCursor();
            if (wp - rp >= targetFill)
                break;

            const double curSec = ! dec.resampSrcT.empty() ? dec.resampSrcT.front()
                                                           : ((double) dec.nextSample / srcRate);

            // Section overrides & rules at curSec.
            double secSpeed = (double) dec.track.speed;
            double secPitch = (double) dec.track.pitchSemitones;
            double secGainDb = 0.0;
            double skipTo = -1.0;
            double loopStart = dec.track.abLoopA;
            double loopEnd = dec.track.abLoopB;
            for (const auto& s : dec.track.sections)
            {
                if (curSec >= s.startSec && curSec < s.endSec && s.endSec > s.startSec)
                {
                    if (s.action == MediaPlayer::SectionAutoSkip)
                    {
                        skipTo = juce::jlimit (t0, t1, s.endSec);
                        break;
                    }
                    secSpeed *= (double) juce::jlimit (0.25f, 2.0f, s.speed);
                    secPitch += (double) s.pitchSemitones;
                    secGainDb += (double) s.gainDb;
                    if (s.action == MediaPlayer::SectionLoop && loopEnd <= loopStart)
                    {
                        loopStart = juce::jlimit (t0, t1, s.startSec);
                        loopEnd = juce::jlimit (loopStart + 0.05, t1, s.endSec);
                    }
                }
            }

            if (skipTo > curSec + 0.01)
            {
                dec.nextSample = (juce::int64) std::llround (skipTo * srcRate);
                dec.resampSrcL.clear();
                dec.resampSrcR.clear();
                dec.resampSrcT.clear();
                dec.wsola.reset();
                dec.wsolaFlushed = false;
                dec.fracPos = 0.0;
                continue;
            }

            if (loopStart >= t0 && loopEnd > loopStart + 0.05 && curSec >= loopEnd)
            {
                dec.nextSample = (juce::int64) std::llround (loopStart * srcRate);
                dec.resampSrcL.clear();
                dec.resampSrcR.clear();
                dec.resampSrcT.clear();
                dec.wsola.reset();
                dec.wsolaFlushed = false;
                dec.fracPos = 0.0;
                continue;
            }

            const bool hasAbOrSecLoop = (loopStart >= t0 && loopEnd > loopStart + 0.05);

            // Background-prefetch the upcoming track ~20 s before track end so YouTube/stream tracks crossfade gaplessly.
            if (! liveStream && idx == owner.primaryDeck.load (std::memory_order_acquire) && ! dec.triggeredPrefetch && ! hasAbOrSecLoop
                && (t1 - curSec <= 20.0 || (t1 - t0) <= 22.0))
            {
                dec.triggeredPrefetch = true;
                if (const auto upcomingId = owner.peekNextTrackId(); upcomingId.isNotEmpty() && upcomingId != dec.track.id)
                {
                    if (const auto upcoming = owner.getTrack (upcomingId);
                        upcoming.has_value() && upcoming->isStreamUrl && StreamResolver::isWebPageUrl (upcoming->streamUrl)
                        && ! StreamResolver::findCachedAudio (upcoming->streamUrl).existsAsFile())
                    {
                        owner.enqueueAnalysisPrefetch (upcomingId);
                    }
                }
            }

            // Trigger DJ pre-crossfade when primary deck nears trimEnd (disabled while A-B / section loop active or live stream).
            if (! liveStream && idx == owner.primaryDeck.load (std::memory_order_acquire) && ! dec.triggeredXfade && ! hasAbOrSecLoop)
            {
                const float xfSec = owner.crossfadeSec.load (std::memory_order_relaxed);
                const bool repeatOne = owner.repeatMode.load (std::memory_order_relaxed) == MediaPlayer::RepeatTrack;
                if (! repeatOne && xfSec > 0.05f && (t1 - t0) > xfSec * 1.5
                    && curSec >= t1 - (double) xfSec)
                {
                    dec.triggeredXfade = true;
                    // Peek only: the Up Next item is consumed when the crossfade commits, so a seek or
                    // Next press in this window does not silently drop it.
                    const auto upcoming = owner.getTrack (owner.pickNextTrackId (false, false, false));
                    if (upcoming.has_value())
                    {
                        const int other = 1 - idx;
                        if (auto r = owner.openTrackReader (*upcoming, false); isUsable (r))
                        {
                            if (attachDeck (other, *upcoming, std::move (r), -1.0, true))
                                owner.crossfadeDeck.store (other, std::memory_order_release);
                        }
                        else if (upcoming->isStreamUrl)
                        {
                            // Network open off this thread so the playing deck keeps filling.
                            auto job = std::make_shared<DeckDecoder::PendingOpen>();
                            job->track = *upcoming;
                            dec.pendingXf = job;
                            juce::Thread::launch ([job]
                            {
                                job->reader = MediaPlayer::openNetworkReader (job->track);
                                job->done.store (true, std::memory_order_release);
                            });
                        }
                    }
                }
            }

            const double readCapSec = hasAbOrSecLoop ? juce::jmin (t1, loopEnd) : t1;
            const juce::int64 endSample = juce::jmin (dec.reader->lengthInSamples,
                                                      (juce::int64) std::llround (readCapSec * srcRate));
            const double clampedSpeed = juce::jlimit (0.25, 2.5, secSpeed);
            const double clampedPitch = juce::jlimit (-12.0, 12.0, secPitch);
            const bool useWsola = ! dec.track.linkPitchToSpeed && std::abs (clampedPitch) >= 0.05;
            const double pitchRatio = std::pow (2.0, clampedPitch / 12.0);
            const double step = (srcRate / outRate) * clampedSpeed * (dec.track.linkPitchToSpeed || useWsola ? pitchRatio : 1.0);

            // Feed source samples into resampler queue (via WSOLA when pitch is decoupled).
            while (dec.resampSrcL.size() < 2048)
            {
                if (dec.nextSample >= endSample)
                {
                    if (hasAbOrSecLoop)
                    {
                        dec.nextSample = (juce::int64) std::llround (loopStart * srcRate);
                        dec.wsola.reset();
                        dec.wsolaFlushed = false;
                    }
                    else if (owner.repeatMode.load (std::memory_order_relaxed) == MediaPlayer::RepeatTrack)
                    {
                        dec.nextSample = (juce::int64) std::llround (t0 * srcRate);
                        dec.wsola.reset();
                        dec.wsolaFlushed = false;
                    }
                    else
                    {
                        dec.reachedTrimEnd = true;
                        if (useWsola && ! dec.wsolaFlushed)
                        {
                            dec.wsolaFlushed = true;
                            dec.wsola.pushSilence (WsolaStretcher::kWin + WsolaStretcher::kSearch + 64,
                                                   (double) endSample / srcRate, 1.0 / srcRate);
                            while (dec.wsola.canProduce())
                            {
                                const int got = dec.wsola.produceHop (pitchRatio);
                                for (int i = 0; i < got; ++i)
                                {
                                    dec.resampSrcL.push_back (dec.wsola.outL[(size_t) i]);
                                    dec.resampSrcR.push_back (dec.wsola.outR[(size_t) i]);
                                    dec.resampSrcT.push_back (dec.wsola.outTime[(size_t) i]);
                                }
                            }
                        }
                        break;
                    }
                }

                const int want = (int) juce::jmin ((juce::int64) 2048, endSample - dec.nextSample);
                if (want <= 0)
                    break;
                if (! dec.reader->read (&dec.chunk, 0, want, dec.nextSample, true, dec.reader->numChannels > 1))
                {
                    dec.reachedTrimEnd = true;
                    if (dec.track.isStreamUrl && dec.nextSample == 0)
                        owner.notifyError ("Cannot decode stream audio (connection dropped or unsupported format).");
                    break;
                }
                const float* l = dec.chunk.getReadPointer (0);
                const float* r = dec.chunk.getNumChannels() > 1 ? dec.chunk.getReadPointer (1) : l;
                const double tStart = (double) dec.nextSample / srcRate;
                const double dt = 1.0 / srcRate;
                dec.nextSample += want;

                if (! useWsola)
                {
                    for (int i = 0; i < want; ++i)
                    {
                        dec.resampSrcL.push_back (l[i]);
                        dec.resampSrcR.push_back (r[i]);
                        dec.resampSrcT.push_back (tStart + (double) i * dt);
                    }
                }
                else
                {
                    dec.wsola.pushInput (l, r, tStart, dt, want);
                    while (dec.wsola.canProduce())
                    {
                        const int got = dec.wsola.produceHop (pitchRatio);
                        for (int i = 0; i < got; ++i)
                        {
                            dec.resampSrcL.push_back (dec.wsola.outL[(size_t) i]);
                            dec.resampSrcR.push_back (dec.wsola.outR[(size_t) i]);
                            dec.resampSrcT.push_back (dec.wsola.outTime[(size_t) i]);
                        }
                    }
                }
            }

            if (dec.resampSrcL.size() < 4)
            {
                if (dec.reachedTrimEnd)
                    d.endOfStream.store (true, std::memory_order_release);
                break;
            }

            // Produce output frames from resampSrc into lock-free ring.
            juce::uint64 curWrite = d.writePos.load (std::memory_order_relaxed);
            const juce::uint64 maxAdd = juce::jmin ((juce::uint64) 1024, Deck::kRingCap - (curWrite - rp) - 1);
            const float secGainMul = dbToGain ((float) juce::jlimit (-24.0, 24.0, secGainDb));
            juce::uint64 added = 0;
            while (added < maxAdd && dec.fracPos + 2.0 < (double) dec.resampSrcL.size())
            {
                const size_t i0 = (size_t) dec.fracPos;
                const float frac = (float) (dec.fracPos - (double) i0);
                const float sL = dec.resampSrcL[i0] + frac * (dec.resampSrcL[i0 + 1] - dec.resampSrcL[i0]);
                const float sR = dec.resampSrcR[i0] + frac * (dec.resampSrcR[i0 + 1] - dec.resampSrcR[i0]);
                const size_t slot = (size_t) (curWrite & Deck::kRingMask);
                d.bufL[slot] = sL * secGainMul;
                d.bufR[slot] = sR * secGainMul;
                d.timeRing[slot] = dec.resampSrcT[i0];
                ++curWrite;
                ++added;
                dec.fracPos += step;
            }
            d.writePos.store (curWrite, std::memory_order_release);

            const size_t drop = juce::jmin (dec.resampSrcL.size(), (size_t) std::floor (dec.fracPos));
            if (drop > 0)
            {
                dec.resampSrcL.erase (dec.resampSrcL.begin(), dec.resampSrcL.begin() + (ptrdiff_t) drop);
                dec.resampSrcR.erase (dec.resampSrcR.begin(), dec.resampSrcR.begin() + (ptrdiff_t) drop);
                dec.resampSrcT.erase (dec.resampSrcT.begin(), dec.resampSrcT.begin() + (ptrdiff_t) drop);
                dec.fracPos -= (double) drop;
            }
            if (added == 0)
                break;
        }

        if (dec.reachedTrimEnd && dec.resampSrcL.size() < 4)
            d.endOfStream.store (true, std::memory_order_release);
    }

    void run() override
    {
        juce::uint64 seenChange = owner.changeCounter.load (std::memory_order_acquire);
        while (! threadShouldExit())
        {
            for (int i = 0; i < 2; ++i)
            {
                bool doClear = false;
                bool doSeek = false;
                bool doRetime = false;
                double seekSec = 0.0;
                Request req;
                {
                    const juce::ScopedLock sl (reqLock);
                    doClear = clearFlags[(size_t) i];
                    clearFlags[(size_t) i] = false;
                    doSeek = seekFlags[(size_t) i];
                    seekFlags[(size_t) i] = false;
                    // Throttled: a slider drag sends dozens of edits a second; re-render at most every 120 ms
                    // (the flag stays set, so the last edit is always applied).
                    const auto nowMs = juce::Time::getMillisecondCounter();
                    doRetime = retimeFlags[(size_t) i] && nowMs - lastRetimeMs[(size_t) i] >= 120;
                    if (doRetime)
                    {
                        retimeFlags[(size_t) i] = false;
                        lastRetimeMs[(size_t) i] = nowMs;
                    }
                    seekSec = seekTargets[(size_t) i];
                    req = requests[(size_t) i];
                    requests[(size_t) i].pending = false;
                }
                if (doClear)
                {
                    decs[(size_t) i].close();
                    owner.decks[(size_t) i]->active.store (false, std::memory_order_release);
                    owner.decks[(size_t) i]->endOfStream.store (true, std::memory_order_release);
                }
                if (req.pending)
                    loadDeck (req.deckIndex, req.trackId, req.startSec, req.clearRing);
                else if (doSeek)
                    seekDeck (i, seekSec);
                else if (doRetime)
                    retimeDeck (i);
            }

            for (int i = 0; i < 2; ++i)
            {
                auto& dec = decs[(size_t) i];
                if (dec.pendingXf == nullptr || ! dec.pendingXf->done.load (std::memory_order_acquire))
                    continue;
                const auto job = std::move (dec.pendingXf);
                const auto& pd = *owner.decks[(size_t) i];
                const int curXf = owner.crossfadeDeck.load (std::memory_order_acquire);
                const bool stillPlaying = i == owner.primaryDeck.load (std::memory_order_acquire)
                                       && (curXf < 0 || ! owner.decks[(size_t) curXf]->active.load (std::memory_order_acquire))
                                       && pd.readCursor() < pd.writePos.load (std::memory_order_acquire);
                if (stillPlaying && isUsable (job->reader)
                    && attachDeck (1 - i, job->track, std::move (job->reader), -1.0, true))
                    owner.crossfadeDeck.store (1 - i, std::memory_order_release);
            }

            const auto chg = owner.changeCounter.load (std::memory_order_acquire);
            if (chg != seenChange)
            {
                seenChange = chg;
                for (int i = 0; i < 2; ++i)
                    syncTrackParameters (i);
            }

            if (owner.playingFlag.load (std::memory_order_acquire))
            {
                for (int i = 0; i < 2; ++i)
                    if (owner.decks[(size_t) i]->active.load (std::memory_order_acquire))
                        fillDeck (i);
            }

            // Detect natural track end when audio thread emptied active deck and didn't crossfade.
            const int pri = owner.primaryDeck.load (std::memory_order_acquire);
            if (owner.playingFlag.load (std::memory_order_acquire) && juce::isPositiveAndBelow (pri, 2)
                && ! owner.isWaitingStreamResolve())
            {
                const auto& pd = *owner.decks[(size_t) pri];
                if (pd.endOfStream.load (std::memory_order_acquire)
                    && pd.readCursor() >= pd.writePos.load (std::memory_order_acquire))
                {
                    const int xf = owner.crossfadeDeck.load (std::memory_order_acquire);
                    if (xf >= 0 && owner.decks[(size_t) xf]->active.load (std::memory_order_acquire))
                    {
                        decs[(size_t) pri].close();
                        owner.decks[(size_t) pri]->active.store (false, std::memory_order_release);
                        owner.primaryDeck.store (xf, std::memory_order_release);
                        owner.crossfadeDeck.store (-1, std::memory_order_release);
                        const auto nextTrack = owner.decks[(size_t) xf]->loadedTrackId;
                        {
                            const juce::ScopedLock sl (owner.lock);
                            owner.activeTrackId = nextTrack;
                            if (nextTrack.isNotEmpty())
                                owner.playHistory.push_back (nextTrack);
                            owner.consumeQueuedLocked (nextTrack);
                        }
                        owner.notifyStateChanged();
                    }
                    else
                    {
                        decs[(size_t) pri].pendingXf.reset();
                        const juce::String nextId = owner.pickNextTrackId (false, true);
                        if (nextId.isNotEmpty())
                        {
                            owner.advanceFromDecoder (nextId);
                        }
                        else
                        {
                            owner.playingFlag.store (false, std::memory_order_release);
                            decs[(size_t) pri].close();
                            owner.decks[(size_t) pri]->active.store (false, std::memory_order_release);
                            owner.notifyStateChanged();
                        }
                    }
                }
            }

            wait (owner.playingFlag.load (std::memory_order_acquire) ? 8 : 40);
        }
    }

    MediaPlayer& owner;
    juce::CriticalSection reqLock;
    std::array<Request, 2> requests;
    std::array<bool, 2> seekFlags { false, false };
    std::array<double, 2> seekTargets { 0.0, 0.0 };
    std::array<bool, 2> clearFlags { false, false };
    std::array<bool, 2> retimeFlags { false, false };
    std::array<juce::uint32, 2> lastRetimeMs { 0, 0 };
    std::array<DeckDecoder, 2> decs;
};

//==============================================================================
class MediaPlayer::AnalysisThread : public juce::Thread
{
public:
    explicit AnalysisThread (MediaPlayer& o) : juce::Thread ("OpenMix media analysis"), owner (o) {}

    void enqueue (const juce::String& trackId)
    {
        {
            const juce::ScopedLock sl (qLock);
            if (! queue.contains (trackId))
                queue.add (trackId);
        }
        notify();
    }

    void enqueuePriority (const juce::String& trackId)
    {
        {
            const juce::ScopedLock sl (qLock);
            queue.removeString (trackId);
            queue.insert (0, trackId);
        }
        notify();
    }

private:
    void run() override
    {
        while (! threadShouldExit())
        {
            juce::String id;
            {
                const juce::ScopedLock sl (qLock);
                if (! queue.isEmpty())
                {
                    id = queue[0];
                    queue.remove (0);
                }
            }
            if (id.isEmpty())
            {
                wait (250);
                continue;
            }

            auto tr = owner.getTrack (id);
            if (! tr.has_value())
                continue;

            if (tr->isStreamUrl)
            {
                if (! StreamResolver::isWebPageUrl (tr->streamUrl))
                {
                    if (auto r = createMediaFoundationUrlReader (tr->streamUrl))
                    {
                        const juce::ScopedLock sl (owner.lock);
                        for (auto& dst : owner.library)
                            if (dst.id == id) { dst.analysed = true; dst.missing = false; break; }
                        owner.notifyStateChanged();
                        continue;
                    }
                }

                auto launchVideoFetch = [this, trackId = id, pageUrl = tr->streamUrl]
                {
                    if (! StreamResolver::canHaveVideo (pageUrl)
                        || StreamResolver::findCachedVideo (pageUrl).existsAsFile())
                        return;
                    const int reqHeight = MediaPlayer::maxStreamHeightForPreview (
                        owner.previewQuality.load (std::memory_order_relaxed));
                    auto alive = owner.aliveFlag;
                    auto* player = &owner;   // only dereferenced while `alive` is held and true
                    std::thread ([player, alive, trackId, pageUrl, reqHeight]
                    {
                        juce::String vidErr;
                        const auto vidFile = StreamResolver::downloadVideoToCache (pageUrl, vidErr, reqHeight);
                        if (! vidFile.existsAsFile())
                            return;
                        MediaMetadata vmeta;
                        if (! inspectMediaFile (vidFile, vmeta, false) || ! vmeta.hasVideo)
                            return;
                        const std::lock_guard<std::mutex> lk (alive->m);
                        if (! alive->alive)
                            return;
                        {
                            const juce::ScopedLock sl (player->lock);
                            for (auto& dst : player->library)
                            {
                                if (dst.id == trackId)
                                {
                                    dst.hasVideo = true;
                                    dst.videoWidth = vmeta.videoWidth;
                                    dst.videoHeight = vmeta.videoHeight;
                                    dst.fps = vmeta.fps;
                                    break;
                                }
                            }
                        }
                        player->notifyStateChanged();
                    }).detach();
                };

                bool isWaitingToPlay = false;
                {
                    const juce::ScopedLock sl (owner.lock);
                    isWaitingToPlay = (owner.pendingPlayAfterResolveId == id || owner.activeTrackId == id);
                }

                juce::String dlErr;
                juce::File cachedAud = StreamResolver::findCachedAudio (tr->streamUrl);
                bool fetchedPlaylist = false;
                bool resolveSucceeded = false;

                // Resolve URL metadata / playlist expansion when unknown or still unexpanded.
                if (! cachedAud.existsAsFile()
                    && (! tr->analysed || tr->durationSec <= 0.0 || tr->allowPlaylistExpand))
                {
                    const auto res = StreamResolver::resolve (tr->streamUrl, tr->allowPlaylistExpand);
                    if (threadShouldExit())
                        continue;

                    if (res.ok && ! res.entries.empty())
                    {
                        resolveSucceeded = true;
                        fetchedPlaylist = res.isPlaylist && res.entries.size() > 1;
                        juce::Image art;
                        if (res.entries[0].thumbnailUrl.isNotEmpty())
                            art = StreamResolver::fetchThumbnail (res.entries[0].thumbnailUrl);

                        const auto nowMs = juce::Time::currentTimeMillis();
                        const auto& first = res.entries[0];
                        {
                            const juce::ScopedLock sl (owner.lock);
                            for (auto& dst : owner.library)
                            {
                                if (dst.id == id)
                                {
                                    if (fetchedPlaylist && first.pageUrl.isNotEmpty())
                                        dst.streamUrl = first.pageUrl;
                                    if (first.title.isNotEmpty())  dst.title = first.title;
                                    if (first.artist.isNotEmpty()) dst.artist = first.artist;
                                    if (first.album.isNotEmpty())  dst.album = first.album;
                                    dst.durationSec         = first.durationSec;
                                    dst.thumbnailUrl        = first.thumbnailUrl;
                                    dst.resolvedStreamUrl   = first.directAudioUrl;
                                    dst.resolvedAtMs        = first.directAudioUrl.isNotEmpty() ? nowMs : 0;
                                    dst.allowPlaylistExpand = false;
                                    dst.missing             = false;
                                    dst.analysed            = true;
                                    if (art.isValid())
                                        dst.artwork = art;
                                    *tr = dst;
                                    break;
                                }
                            }

                            if (fetchedPlaylist)
                            {
                                // Remove placeholder id from any custom playlist addUrl pre-tagged before playlist expansion.
                                for (auto& existing : owner.playlists)
                                    existing.trackIds.erase (std::remove (existing.trackIds.begin(), existing.trackIds.end(), id),
                                                             existing.trackIds.end());

                                Playlist pl;
                                pl.id = juce::Uuid().toString();
                                pl.name = res.playlistTitle.isNotEmpty() ? res.playlistTitle : juce::String ("Web Playlist");
                                pl.colourArgb = sectionAccents[owner.playlists.size() % 8];
                                pl.trackIds.push_back (id);

                                for (size_t i = 1; i < res.entries.size(); ++i)
                                {
                                    const auto& e = res.entries[i];
                                    Track extra;
                                    extra.id = juce::Uuid().toString();
                                    extra.isStreamUrl = true;
                                    extra.allowPlaylistExpand = false;
                                    extra.streamUrl = e.pageUrl;
                                    extra.resolvedStreamUrl = e.directAudioUrl;
                                    extra.resolvedAtMs = e.directAudioUrl.isNotEmpty() ? nowMs : 0;
                                    extra.thumbnailUrl = e.thumbnailUrl;
                                    extra.title = e.title.isNotEmpty() ? e.title : ("Track " + juce::String ((int) i + 1));
                                    extra.artist = e.artist.isNotEmpty() ? e.artist : juce::String ("Stream");
                                    extra.album = e.album;
                                    extra.durationSec = e.durationSec;
                                    extra.analysed = e.directAudioUrl.isNotEmpty();
                                    extra.addedOrder = owner.nextAddedOrder++;
                                    pl.trackIds.push_back (extra.id);
                                    owner.library.push_back (std::move (extra));
                                }
                                owner.playlists.push_back (std::move (pl));
                                // Only follow the new playlist when it is what's playing; otherwise leave the user's view alone.
                                if (owner.activeTrackId == id || owner.pendingPlayAfterResolveId == id)
                                {
                                    owner.activePlaylistId = owner.playlists.back().id;
                                    owner.rebuildShuffleOrderLocked();
                                }
                            }
                            isWaitingToPlay = (owner.pendingPlayAfterResolveId == id || owner.activeTrackId == id);
                        }
                        owner.notifyStateChanged();
                    }
                    else
                    {
                        dlErr = res.error;
                    }
                }

                // For non-live VODs up to 30 min, download local cached audio so playback is 100% seekable & drop-free.
                const bool wantVodDownload = ! cachedAud.existsAsFile()
                                          && tr->durationSec > 0.0 && tr->durationSec <= 1800.0
                                          && (isWaitingToPlay || ! fetchedPlaylist);
                if (wantVodDownload && ! threadShouldExit())
                {
                    if (tr->resolvedStreamUrl.isNotEmpty())
                        cachedAud = StreamResolver::downloadDirectToCache (tr->resolvedStreamUrl, tr->streamUrl, dlErr);
                    if (! cachedAud.existsAsFile() && ! threadShouldExit())
                        cachedAud = StreamResolver::downloadAudioToCache (tr->streamUrl, dlErr);
                }

                if (threadShouldExit())
                    continue;

                if (cachedAud.existsAsFile())
                {
                    // Load cached peak/BPM/art XML if already scanned for this cached audio file.
                    loadCachedAnalysis (*tr, cachedAud);

                    bool hasVid = tr->hasVideo;
                    int vidW = tr->videoWidth, vidH = tr->videoHeight;
                    double vidFps = tr->fps;
                    if (! hasVid)
                    {
                        if (auto cachedVid = StreamResolver::findCachedVideo (tr->streamUrl); cachedVid.existsAsFile())
                        {
                            MediaMetadata vmeta;
                            if (inspectMediaFile (cachedVid, vmeta, false) && vmeta.hasVideo)
                            {
                                hasVid = true;
                                vidW = vmeta.videoWidth;
                                vidH = vmeta.videoHeight;
                                vidFps = vmeta.fps;
                            }
                        }
                    }

                    // Start audio playback IMMEDIATELY before waiting on thumbnail, waveform peaks, or BPM analysis!
                    bool shouldAutoPlay = false;
                    double autoPlayStartSec = -1.0;
                    int autoPlayPri = 0;
                    {
                        const juce::ScopedLock sl (owner.lock);
                        for (auto& dst : owner.library)
                        {
                            if (dst.id == id)
                            {
                                if (tr->durationSec > 0.0) dst.durationSec = tr->durationSec;
                                if (tr->minPeaks.size() == kPeakBuckets)
                                {
                                    dst.lufsGainDb = tr->lufsGainDb;
                                    dst.bpm        = tr->bpm;
                                    dst.minPeaks   = tr->minPeaks;
                                    dst.maxPeaks   = tr->maxPeaks;
                                }
                                if (tr->artwork.isValid()) dst.artwork = tr->artwork;
                                if (hasVid)
                                {
                                    dst.hasVideo = true;
                                    dst.videoWidth = vidW;
                                    dst.videoHeight = vidH;
                                    dst.fps = vidFps;
                                }
                                dst.allowPlaylistExpand = false;
                                dst.missing  = false;
                                dst.analysed = true;
                                break;
                            }
                        }
                        if (owner.pendingPlayAfterResolveId == id && owner.activeTrackId == id)
                        {
                            shouldAutoPlay = true;
                            autoPlayStartSec = owner.pendingPlayAfterResolveStartSec;
                            autoPlayPri = owner.primaryDeck.load (std::memory_order_acquire);
                            owner.pendingPlayAfterResolveId.clear();
                        }
                    }

                    if (shouldAutoPlay)
                    {
                        owner.decoder->requestLoad (autoPlayPri, id, autoPlayStartSec, true);
                        owner.notifyStateChanged();
                    }

                    if (! hasVid && (shouldAutoPlay || isWaitingToPlay))
                        launchVideoFetch();

                    // Yield immediately if user already clicked a newer track to play.
                    const bool supersededByPriority = [&, this]
                    {
                        const juce::ScopedLock sl (owner.lock);
                        return owner.pendingPlayAfterResolveId.isNotEmpty() && owner.pendingPlayAfterResolveId != id;
                    }();
                    if (supersededByPriority || threadShouldExit())
                        continue;

                    // Background artwork & peak/BPM/LUFS scan runs cleanly while track already plays.
                    bool updatedBg = false;
                    if (! tr->artwork.isValid() && tr->thumbnailUrl.isNotEmpty())
                    {
                        tr->artwork = StreamResolver::fetchThumbnail (tr->thumbnailUrl);
                        updatedBg = tr->artwork.isValid();
                    }
                    if ((tr->minPeaks.size() != kPeakBuckets || tr->bpm <= 0.0) && ! threadShouldExit())
                    {
                        if (auto reader = owner.openAudioReader (cachedAud))
                        {
                            if (tr->durationSec <= 0.0 && reader->sampleRate > 0.0)
                                tr->durationSec = (double) reader->lengthInSamples / reader->sampleRate;
                            const juce::int64 total = reader->lengthInSamples;
                            if (total > 0)
                            {
                                tr->minPeaks.assign ((size_t) kPeakBuckets, 0.0f);
                                tr->maxPeaks.assign ((size_t) kPeakBuckets, 0.0f);
                                juce::AudioBuffer<float> buf (2, 4096);
                                double sumSq = 0.0;
                                juce::int64 count = 0;
                                for (int b = 0; b < kPeakBuckets && ! threadShouldExit(); ++b)
                                {
                                    const juce::int64 bStart = (juce::int64) b * total / kPeakBuckets;
                                    const juce::int64 bEnd   = (juce::int64) (b + 1) * total / kPeakBuckets;
                                    float mn = 1.0f, mx = -1.0f;
                                    const int n = (int) juce::jmin ((juce::int64) 4096, juce::jmax ((juce::int64) 1, bEnd - bStart));
                                    if (reader->read (&buf, 0, n, bStart, true, reader->numChannels > 1))
                                    {
                                        const float* l = buf.getReadPointer (0);
                                        const float* r = buf.getNumChannels() > 1 ? buf.getReadPointer (1) : l;
                                        const int step = (int) juce::jmax ((juce::int64) 1, (juce::int64) n / 64);
                                        for (int k = 0; k < n; k += step)
                                        {
                                            const float s = 0.5f * (l[k] + r[k]);
                                            mn = juce::jmin (mn, s);
                                            mx = juce::jmax (mx, s);
                                            sumSq += (double) s * (double) s;
                                            ++count;
                                        }
                                    }
                                    tr->minPeaks[(size_t) b] = mn <= mx ? mn : 0.0f;
                                    tr->maxPeaks[(size_t) b] = mn <= mx ? mx : 0.0f;
                                }
                                if (count > 0 && sumSq > 1.0e-12)
                                {
                                    const double rmsDb = 10.0 * std::log10 (sumSq / (double) count);
                                    tr->lufsGainDb = juce::jlimit (-12.0f, 12.0f, (float) (-14.0 - (rmsDb + 3.0)));
                                }
                                if (tr->bpm <= 0.0)
                                    tr->bpm = estimateBpmFromReader (*reader);
                                saveCachedAnalysis (*tr, cachedAud);
                                updatedBg = true;
                            }
                        }
                    }
                    if (updatedBg)
                    {
                        const juce::ScopedLock sl (owner.lock);
                        for (auto& dst : owner.library)
                        {
                            if (dst.id == id)
                            {
                                if (tr->durationSec > 0.0) dst.durationSec = tr->durationSec;
                                dst.lufsGainDb = tr->lufsGainDb;
                                dst.bpm        = tr->bpm;
                                dst.minPeaks   = std::move (tr->minPeaks);
                                dst.maxPeaks   = std::move (tr->maxPeaks);
                                if (tr->artwork.isValid()) dst.artwork = tr->artwork;
                                break;
                            }
                        }
                    }
                }
                else if (resolveSucceeded && tr->resolvedStreamUrl.isNotEmpty())
                {
                    bool shouldAutoPlay = false;
                    double autoPlayStartSec = -1.0;
                    int autoPlayPri = 0;
                    {
                        const juce::ScopedLock sl (owner.lock);
                        if (owner.pendingPlayAfterResolveId == id && owner.activeTrackId == id)
                        {
                            shouldAutoPlay = true;
                            autoPlayStartSec = owner.pendingPlayAfterResolveStartSec;
                            autoPlayPri = owner.primaryDeck.load (std::memory_order_acquire);
                            owner.pendingPlayAfterResolveId.clear();
                        }
                    }
                    if (shouldAutoPlay)
                        owner.decoder->requestLoad (autoPlayPri, id, autoPlayStartSec, true);
                }
                else
                {
                    const juce::ScopedLock sl (owner.lock);
                    for (auto& dst : owner.library)
                    {
                        if (dst.id == id)
                        {
                            dst.missing = true;
                            dst.analysed = true;
                            if (dlErr.isNotEmpty())
                                dst.artist = dlErr;
                            break;
                        }
                    }
                    if (owner.pendingPlayAfterResolveId == id)
                    {
                        owner.pendingPlayAfterResolveId.clear();
                        if (owner.activeTrackId == id)
                            owner.playingFlag.store (false, std::memory_order_release);
                    }
                    owner.notifyError ("Stream unavailable: " + (dlErr.isNotEmpty() ? dlErr : juce::String ("extraction failed")));
                }
                owner.notifyStateChanged();
                continue;
            }

            // 1. Check disk peak cache first.
            loadCachedAnalysis (*tr);
            bool needMeta = tr->durationSec <= 0.0;
            bool needPeaks = tr->minPeaks.size() != kPeakBuckets || tr->bpm <= 0.0;

            if (needMeta)
            {
                MediaMetadata meta;
                if (inspectMediaFile (tr->file, meta, true))
                {
                    if (tr->title.isEmpty())  tr->title  = meta.title;
                    if (tr->artist.isEmpty()) tr->artist = meta.artist;
                    if (tr->album.isEmpty())  tr->album  = meta.album;
                    tr->durationSec = meta.durationSec;
                    tr->hasVideo    = meta.hasVideo;
                    tr->videoWidth  = meta.videoWidth;
                    tr->videoHeight = meta.videoHeight;
                    tr->fps         = meta.fps;
                    if (meta.artwork.isValid())
                        tr->artwork = meta.artwork;
                }
            }

            if (needPeaks && ! threadShouldExit())
            {
                if (auto reader = owner.openAudioReader (tr->file))
                {
                    if (tr->durationSec <= 0.0 && reader->sampleRate > 0.0)
                        tr->durationSec = (double) reader->lengthInSamples / reader->sampleRate;

                    const juce::int64 total = reader->lengthInSamples;
                    if (total > 0)
                    {
                        tr->minPeaks.assign ((size_t) kPeakBuckets, 0.0f);
                        tr->maxPeaks.assign ((size_t) kPeakBuckets, 0.0f);
                        juce::AudioBuffer<float> buf (2, 4096);
                        double sumSq = 0.0;
                        juce::int64 count = 0;

                        const juce::int64 stride = juce::jmax ((juce::int64) 1, total / ((juce::int64) kPeakBuckets * 16));
                        for (int b = 0; b < kPeakBuckets && ! threadShouldExit(); ++b)
                        {
                            const juce::int64 bStart = (juce::int64) b * total / kPeakBuckets;
                            const juce::int64 bEnd   = (juce::int64) (b + 1) * total / kPeakBuckets;
                            float mn = 1.0f, mx = -1.0f;
                            const juce::int64 pos = bStart;
                            const int n = (int) juce::jmin ((juce::int64) 4096, juce::jmax ((juce::int64) 1, bEnd - bStart));
                            if (reader->read (&buf, 0, n, pos, true, reader->numChannels > 1))
                            {
                                const float* l = buf.getReadPointer (0);
                                const float* r = buf.getNumChannels() > 1 ? buf.getReadPointer (1) : l;
                                const int step = (int) juce::jmax ((juce::int64) 1, (juce::int64) n / 64);
                                for (int k = 0; k < n; k += step)
                                {
                                    const float s = 0.5f * (l[k] + r[k]);
                                    mn = juce::jmin (mn, s);
                                    mx = juce::jmax (mx, s);
                                    sumSq += (double) s * (double) s;
                                    ++count;
                                }
                            }
                            juce::ignoreUnused (stride);
                            tr->minPeaks[(size_t) b] = mn <= mx ? mn : 0.0f;
                            tr->maxPeaks[(size_t) b] = mn <= mx ? mx : 0.0f;
                        }

                        if (count > 0 && sumSq > 1.0e-12)
                        {
                            const double rmsDb = 10.0 * std::log10 (sumSq / (double) count);
                            tr->lufsGainDb = juce::jlimit (-12.0f, 12.0f, (float) (-14.0 - (rmsDb + 3.0)));
                        }
                        if (tr->bpm <= 0.0)
                            tr->bpm = estimateBpmFromReader (*reader);
                        tr->analysed = true;
                        saveCachedAnalysis (*tr);
                    }
                }
                else
                {
                    if (tr->durationSec <= 0.0 && ! tr->hasVideo)
                        tr->missing = true;
                }
            }
            else if (tr->minPeaks.size() == kPeakBuckets)
            {
                tr->analysed = true;
            }

            {
                const juce::ScopedLock sl (owner.lock);
                for (auto& dst : owner.library)
                {
                    if (dst.id == id)
                    {
                        if (dst.title.isEmpty()) dst.title = tr->title;
                        if (dst.artist.isEmpty()) dst.artist = tr->artist;
                        if (dst.album.isEmpty()) dst.album = tr->album;
                        dst.durationSec = tr->durationSec;
                        dst.hasVideo = tr->hasVideo;
                        dst.videoWidth = tr->videoWidth;
                        dst.videoHeight = tr->videoHeight;
                        dst.fps = tr->fps;
                        dst.lufsGainDb = tr->lufsGainDb;
                        dst.bpm = tr->bpm;
                        dst.minPeaks = std::move (tr->minPeaks);
                        dst.maxPeaks = std::move (tr->maxPeaks);
                        if (tr->artwork.isValid())
                            dst.artwork = tr->artwork;
                        dst.analysed = tr->analysed;
                        dst.missing = tr->missing;
                        break;
                    }
                }
            }
            owner.notifyStateChanged();
        }
    }

    MediaPlayer& owner;
    juce::CriticalSection qLock;
    juce::StringArray queue;
};

//==============================================================================
bool MediaPlayer::isSupportedMediaFile (const juce::File& file)
{
    if (! file.existsAsFile())
        return false;
    static const juce::StringArray exts {
        ".wav", ".flac", ".mp3", ".ogg", ".aiff", ".aif",
        ".mp4", ".m4a", ".m4v", ".aac", ".wma", ".opus",
        ".mov", ".mkv", ".avi", ".wmv", ".webm"
    };
    const auto ext = file.getFileExtension().toLowerCase();
    return exts.contains (ext);
}

bool MediaPlayer::isSupportedStreamUrl (const juce::String& url) noexcept
{
    const auto lower = url.trim().toLowerCase();
    return lower.startsWith ("http://") || lower.startsWith ("https://");
}

double MediaPlayer::effectiveTrimStart (const Track& t) noexcept
{
    if (t.durationSec <= 0.0)
        return 0.0;
    return juce::jlimit (0.0, t.durationSec * 0.99, t.trimStartSec);
}

double MediaPlayer::effectiveTrimEnd (const Track& t) noexcept
{
    if (t.durationSec <= 0.0)
        return 0.0;
    const double s0 = effectiveTrimStart (t);
    return (t.trimEndSec <= 0.0 || t.trimEndSec > t.durationSec)
        ? t.durationSec
        : juce::jlimit (s0 + juce::jmin (0.05, t.durationSec * 0.01), t.durationSec, t.trimEndSec);
}

double MediaPlayer::effectiveDuration (const Track& t) noexcept
{
    return std::max (0.0, effectiveTrimEnd (t) - effectiveTrimStart (t)) / (double) juce::jlimit (0.25f, 2.0f, t.speed);
}

bool MediaPlayer::isTrimmed (const Track& t) noexcept
{
    return t.durationSec > 0.0 && (t.trimStartSec > 0.02 || (t.trimEndSec > 0.0 && t.trimEndSec < t.durationSec - 0.02));
}

MediaPlayer::MediaPlayer()
{
    formats.registerBasicFormats();
    busOn[0].store (true);   // A1 monitor headphones by default (DMCA safe default)
    masterGain.setCurrentAndTargetValue (dbToGain (volumeDb.load()));
    decks[0] = std::make_unique<Deck>();
    decks[1] = std::make_unique<Deck>();
    decoder  = std::make_unique<DecodeThread> (*this);
    analyzer = std::make_unique<AnalysisThread> (*this);
    decoder->startThread (juce::Thread::Priority::normal);
    analyzer->startThread (juce::Thread::Priority::background);
}

MediaPlayer::~MediaPlayer()
{
    if (aliveFlag)
    {
        const std::lock_guard<std::mutex> lk (aliveFlag->m);
        aliveFlag->alive = false;
    }
    playingFlag.store (false, std::memory_order_release);
    if (decoder != nullptr)
        decoder->stopThread (2000);
    if (analyzer != nullptr)
        analyzer->stopThread (2000);
    video.close();
}

std::unique_ptr<juce::AudioFormatReader> MediaPlayer::openAudioReader (const juce::File& file) const
{
    if (! file.existsAsFile())
        return {};
    const auto ext = file.getFileExtension().toLowerCase();
    static const juce::StringArray videoContainers { ".mp4", ".m4v", ".mov", ".mkv", ".avi", ".wmv", ".webm", ".m4a", ".aac", ".wma" };
    if (! videoContainers.contains (ext))
    {
        if (auto* r = formats.createReaderFor (file))
            return std::unique_ptr<juce::AudioFormatReader> (r);
    }
    if (auto mf = createMediaFoundationReader (file))
        return mf;
    return std::unique_ptr<juce::AudioFormatReader> (formats.createReaderFor (file));
}

std::unique_ptr<juce::AudioFormatReader> MediaPlayer::openTrackReader (const Track& tr, bool allowNetwork) const
{
    if (tr.isStreamUrl)
    {
        if (! isSupportedStreamUrl (tr.streamUrl))
            return {};

        if (auto cachedFile = StreamResolver::findCachedAudio (tr.streamUrl); cachedFile.existsAsFile())
        {
            if (auto r = openAudioReader (cachedFile))
                return r;
        }

        return allowNetwork ? openNetworkReader (tr) : nullptr;
    }
    return openAudioReader (tr.file);
}

std::unique_ptr<juce::AudioFormatReader> MediaPlayer::openNetworkReader (const Track& tr)
{
    const auto nowMs = juce::Time::currentTimeMillis();
    if (tr.resolvedStreamUrl.isNotEmpty() && (nowMs - tr.resolvedAtMs) < 5400000)
    {
        if (auto cachedReader = createMediaFoundationUrlReader (tr.resolvedStreamUrl))
            return cachedReader;
    }

    if (! StreamResolver::isWebPageUrl (tr.streamUrl))
        return createMediaFoundationUrlReader (tr.streamUrl);

    return {};   // webpage resolution always runs off DecodeThread inside AnalysisThread
}

void MediaPlayer::prepare (double sampleRate)
{
    outputSampleRate.store (juce::jmax (8000.0, sampleRate), std::memory_order_relaxed);
    masterGain.reset (sampleRate, 0.02);
    masterGain.setCurrentAndTargetValue (muted.load() ? 0.0f : dbToGain (volumeDb.load()));
    playPauseEnv = 0.0f;
    meterL.prepare (sampleRate);
    meterR.prepare (sampleRate);
    peakL.store (0.0f); peakR.store (0.0f);
    rmsL.store (0.0f); rmsR.store (0.0f);
}

bool MediaPlayer::hasActiveAudio() const noexcept
{
    if (! playingFlag.load (std::memory_order_acquire) && playPauseEnv <= 0.0f)
        return false;
    const int pri = primaryDeck.load (std::memory_order_acquire);
    const int xf = crossfadeDeck.load (std::memory_order_acquire);
    return (juce::isPositiveAndBelow (pri, 2) && decks[(size_t) pri]->active.load (std::memory_order_acquire))
        || (juce::isPositiveAndBelow (xf, 2) && decks[(size_t) xf]->active.load (std::memory_order_acquire));
}

bool MediaPlayer::renderToBuses (float* mixL, float* mixR,
                                 const std::array<float*, kNumBuses>& busL,
                                 const std::array<float*, kNumBuses>& busR,
                                 const std::array<float, kNumBuses>& busStartGain,
                                 const std::array<float, kNumBuses>& busEndGain,
                                 float duckGainStart, float duckGainEnd,
                                 int numSamples) noexcept
{
    const float targetPlay = playingFlag.load (std::memory_order_acquire) ? 1.0f : 0.0f;
    if (numSamples <= 0 || (targetPlay == 0.0f && playPauseEnv <= 0.0f))
    {
        peakL.store (0.0f, std::memory_order_relaxed); peakR.store (0.0f, std::memory_order_relaxed);
        rmsL.store  (0.0f, std::memory_order_relaxed); rmsR.store  (0.0f, std::memory_order_relaxed);
        return false;
    }

    const int pri = primaryDeck.load (std::memory_order_acquire);
    const int xf  = crossfadeDeck.load (std::memory_order_acquire);
    if (! juce::isPositiveAndBelow (pri, 2))
        return false;

    auto& d1 = *decks[(size_t) pri];
    const auto r1 = d1.readCursor();
    const auto w1 = d1.writePos.load (std::memory_order_acquire);
    const int avail1 = (int) juce::jmin ((juce::uint64) numSamples, w1 > r1 ? w1 - r1 : 0);

    bool hasXf = juce::isPositiveAndBelow (xf, 2) && decks[(size_t) xf]->active.load (std::memory_order_acquire);
    int avail2 = 0;
    juce::uint64 r2 = 0;
    if (hasXf)
    {
        auto& d2 = *decks[(size_t) xf];
        r2 = d2.readCursor();
        const auto w2 = d2.writePos.load (std::memory_order_acquire);
        avail2 = (int) juce::jmin ((juce::uint64) numSamples, w2 > r2 ? w2 - r2 : 0);
        if (avail2 == 0)
            hasXf = false;
    }

    if (avail1 == 0 && ! hasXf)
    {
        peakL.store (0.0f, std::memory_order_relaxed); peakR.store (0.0f, std::memory_order_relaxed);
        rmsL.store  (0.0f, std::memory_order_relaxed); rmsR.store  (0.0f, std::memory_order_relaxed);
        return false;
    }

    masterGain.setTargetValue (muted.load (std::memory_order_relaxed) ? 0.0f : dbToGain (volumeDb.load (std::memory_order_relaxed)));

    const double t0_1 = d1.trimStartSec.load (std::memory_order_relaxed);
    const double t1_1 = d1.trimEndSec.load (std::memory_order_relaxed);
    const float fi_1  = d1.fadeInSec.load (std::memory_order_relaxed);
    const float fo_1  = d1.fadeOutSec.load (std::memory_order_relaxed);
    const int fc_1    = d1.fadeCurve.load (std::memory_order_relaxed);
    const float tg_1  = d1.trackGainLin.load (std::memory_order_relaxed);

    double xfSpan = juce::jmax (0.1, (double) crossfadeSec.load (std::memory_order_relaxed));
    double lastTime = playbackPosSec.load (std::memory_order_relaxed);
    const float playStep = 1.0f / (float) juce::jmax (1.0, outputSampleRate.load (std::memory_order_relaxed) * 0.005);

    float maxL = 0.0f, maxR = 0.0f;
    int used2 = 0;
    for (int i = 0; i < numSamples; ++i)
    {
        float outL = 0.0f, outR = 0.0f;
        float wMain = 1.0f, wNext = 0.0f;
        double curT1 = lastTime;

        if (i < avail1)
        {
            const size_t idx = (size_t) ((r1 + (juce::uint64) i) & Deck::kRingMask);
            curT1 = d1.timeRing[idx];
            lastTime = curT1;

            float env = tg_1;
            if (fi_1 > 0.001f && curT1 - t0_1 < fi_1)
                env *= evalFade ((float) ((curT1 - t0_1) / fi_1), fc_1);
            if (fo_1 > 0.001f && t1_1 - curT1 < fo_1)
                env *= evalFade ((float) ((t1_1 - curT1) / fo_1), fc_1);

            if (hasXf)
            {
                const double rem = juce::jlimit (0.0, xfSpan, t1_1 - curT1);
                const float u = (float) (1.0 - rem / xfSpan);
                wMain = std::cos (u * juce::MathConstants<float>::halfPi);
                wNext = u > 0.0001f ? std::sin (u * juce::MathConstants<float>::halfPi) : 0.0f;
            }
            outL += d1.bufL[idx] * env * wMain;
            outR += d1.bufR[idx] * env * wMain;
        }
        else if (hasXf)
        {
            wNext = 1.0f;
        }

        if (hasXf && wNext > 0.0001f && used2 < avail2)
        {
            auto& d2 = *decks[(size_t) xf];
            const size_t idx2 = (size_t) ((r2 + (juce::uint64) used2) & Deck::kRingMask);
            ++used2;
            const double curT2 = d2.timeRing[idx2];
            const double t0_2 = d2.trimStartSec.load (std::memory_order_relaxed);
            const double t1_2 = d2.trimEndSec.load (std::memory_order_relaxed);
            const float fi_2 = d2.fadeInSec.load (std::memory_order_relaxed);
            const float fo_2 = d2.fadeOutSec.load (std::memory_order_relaxed);
            const int fc_2 = d2.fadeCurve.load (std::memory_order_relaxed);
            float env2 = d2.trackGainLin.load (std::memory_order_relaxed);
            if (fi_2 > 0.001f && curT2 - t0_2 < fi_2)
                env2 *= evalFade ((float) ((curT2 - t0_2) / fi_2), fc_2);
            if (fo_2 > 0.001f && t1_2 - curT2 < fo_2)
                env2 *= evalFade ((float) ((t1_2 - curT2) / fo_2), fc_2);

            if (i >= avail1)
                lastTime = curT2;

            // Fade the incoming deck by its own elapsed time, so a deck that attached late (slow stream
            // open) still rises from silence instead of entering partway up the curve.
            const float uNext = (float) juce::jlimit (0.0, 1.0, (curT2 - t0_2) / xfSpan);
            wNext = std::sin (uNext * juce::MathConstants<float>::halfPi);

            outL += d2.bufL[idx2] * env2 * wNext;
            outR += d2.bufR[idx2] * env2 * wNext;
        }

        if (playPauseEnv < targetPlay)
            playPauseEnv = juce::jmin (targetPlay, playPauseEnv + playStep);
        else if (playPauseEnv > targetPlay)
            playPauseEnv = juce::jmax (targetPlay, playPauseEnv - playStep);

        const float duck = duckGainStart + (duckGainEnd - duckGainStart) * ((float) i / (float) numSamples);
        const float mg = masterGain.getNextValue() * duck * playPauseEnv;
        outL *= mg;
        outR *= mg;
        mixL[i] = outL;
        mixR[i] = outR;
        maxL = juce::jmax (maxL, std::abs (outL));
        maxR = juce::jmax (maxR, std::abs (outR));
    }

    if (avail1 > 0) d1.readPos.store (r1 + (juce::uint64) avail1, std::memory_order_release);
    if (hasXf && used2 > 0) decks[(size_t) xf]->readPos.store (r2 + (juce::uint64) used2, std::memory_order_release);
    playbackPosSec.store (lastTime, std::memory_order_relaxed);

    // Lightweight 24-band visualizer envelope derived cleanly without heap alloc.
    if (spectrumOn.load (std::memory_order_relaxed))
    {
        for (int b = 0; b < kSpectrumBins; ++b)
        {
            const int idx = (b * juce::jmax (1, numSamples - 1)) / kSpectrumBins;
            const float lvl = juce::jlimit (0.0f, 1.0f, 0.5f * (std::abs (mixL[idx]) + std::abs (mixR[idx])) * 2.5f);
            const float prev = spectrumBins[(size_t) b].load (std::memory_order_relaxed);
            spectrumBins[(size_t) b].store (lvl > prev ? lvl : prev * 0.86f + lvl * 0.14f, std::memory_order_relaxed);
        }
    }

    peakL.store (maxL, std::memory_order_relaxed);
    peakR.store (maxR, std::memory_order_relaxed);
    rmsL.store  (meterL.push (mixL, numSamples), std::memory_order_relaxed);
    rmsR.store  (meterR.push (mixR, numSamples), std::memory_order_relaxed);

    for (int b = 0; b < kNumBuses; ++b)
    {
        if (busL[(size_t) b] == nullptr || busR[(size_t) b] == nullptr)
            continue;
        const float gs = busStartGain[(size_t) b], ge = busEndGain[(size_t) b];
        if (gs <= 0.0f && ge <= 0.0f)
            continue;
        if (std::abs (gs - ge) < 1.0e-5f)
        {
            juce::FloatVectorOperations::addWithMultiply (busL[(size_t) b], mixL, gs, numSamples);
            juce::FloatVectorOperations::addWithMultiply (busR[(size_t) b], mixR, gs, numSamples);
        }
        else
        {
            const float step = (ge - gs) / (float) numSamples;
            float g = gs;
            for (int i = 0; i < numSamples; ++i)
            {
                busL[(size_t) b][i] += mixL[i] * g;
                busR[(size_t) b][i] += mixR[i] * g;
                g += step;
            }
        }
    }
    return true;
}

void MediaPlayer::startTransitionLocked (const juce::String& trackId, double startAtSec, bool /*xf*/)
{
    activeTrackId = trackId;
    if (trackId.isEmpty())
    {
        playingFlag.store (false, std::memory_order_release);
        decoder->requestClear (0);
        decoder->requestClear (1);
        return;
    }

    double tStart = startAtSec;
    bool needsAsyncResolve = false;
    const auto nowMs = juce::Time::currentTimeMillis();
    for (auto& t : library)
    {
        if (t.id == trackId)
        {
            if (tStart < 0.0)
                tStart = effectiveTrimStart (t);
            const bool hasLocalCache = t.isStreamUrl && StreamResolver::findCachedAudio (t.streamUrl).existsAsFile();
            if (t.isStreamUrl && StreamResolver::isWebPageUrl (t.streamUrl) && ! hasLocalCache
                && (t.resolvedStreamUrl.isEmpty() || (nowMs - t.resolvedAtMs) >= 5400000))
            {
                needsAsyncResolve = true;
                t.missing = false;
            }
            break;
        }
    }
    playbackPosSec.store (juce::jmax (0.0, tStart), std::memory_order_relaxed);

    const int pri = primaryDeck.load (std::memory_order_acquire);
    crossfadeDeck.store (-1, std::memory_order_release);
    decoder->requestClear (1 - pri);
    if (needsAsyncResolve)
    {
        decoder->requestClear (pri);
        pendingPlayAfterResolveId = trackId;
        pendingPlayAfterResolveStartSec = startAtSec;
        analyzer->enqueuePriority (trackId);
    }
    else
    {
        pendingPlayAfterResolveId.clear();
        decoder->requestLoad (pri, trackId, startAtSec, true);
    }
    playingFlag.store (true, std::memory_order_release);
}

bool MediaPlayer::isWaitingStreamResolve() const
{
    const juce::ScopedLock sl (lock);
    return pendingPlayAfterResolveId.isNotEmpty();
}

void MediaPlayer::advanceFromDecoder (const juce::String& trackId)
{
    {
        const juce::ScopedLock sl (lock);
        if (trackId.isEmpty())
            return;
        if (playHistory.empty() || playHistory.back() != trackId)
            playHistory.push_back (trackId);
        startTransitionLocked (trackId, -1.0, false);
    }
    notifyStateChanged();
}

void MediaPlayer::playTrack (const juce::String& trackId, double startAtSec)
{
    {
        const juce::ScopedLock sl (lock);
        if (trackId.isEmpty())
            return;
        if (playHistory.empty() || playHistory.back() != trackId)
            playHistory.push_back (trackId);
        startTransitionLocked (trackId, startAtSec, false);
    }
    notifyStateChanged();
}

void MediaPlayer::togglePlayPause()
{
    if (isPlaying())
        pause();
    else
        play();
}

void MediaPlayer::play()
{
    const auto activeId = getActiveTrackId();
    if (activeId.isEmpty())
    {
        const auto list = getTracksForPlaylist (getActivePlaylistId());
        if (! list.empty())
            playTrack (list.front().id);
        return;
    }

    const int pri = primaryDeck.load (std::memory_order_acquire);
    const auto& pd = *decks[(size_t) pri];
    const auto tr = getTrack (activeId);
    const bool atEnd = pd.endOfStream.load (std::memory_order_acquire)
                    || (tr && tr->durationSec > 0.1
                        && playbackPosSec.load (std::memory_order_relaxed) >= effectiveTrimEnd (*tr) - 0.05);
    if (! pd.active.load (std::memory_order_acquire) || atEnd)
    {
        const double startPos = (atEnd && tr) ? effectiveTrimStart (*tr) : playbackPosSec.load (std::memory_order_relaxed);
        playTrack (activeId, startPos);
    }
    else
    {
        playingFlag.store (true, std::memory_order_release);
        notifyStateChanged();
    }
}

void MediaPlayer::pause()
{
    {
        const juce::ScopedLock sl (lock);
        pendingPlayAfterResolveId.clear();
    }
    playingFlag.store (false, std::memory_order_release);
    notifyStateChanged();
}

void MediaPlayer::stop()
{
    playingFlag.store (false, std::memory_order_release);
    {
        const juce::ScopedLock sl (lock);
        if (auto tr = getTrack (activeTrackId))
            playbackPosSec.store (effectiveTrimStart (*tr), std::memory_order_relaxed);
        else
            playbackPosSec.store (0.0, std::memory_order_relaxed);
    }
    decoder->requestClear (0);
    decoder->requestClear (1);
    crossfadeDeck.store (-1, std::memory_order_release);
    if (videoOpen)
        video.seek (playbackPosSec.load (std::memory_order_relaxed));
    notifyStateChanged();
}

void MediaPlayer::seek (double seconds)
{
    const auto tr = getActiveTrack();
    if (! tr.has_value() || (tr->isStreamUrl && tr->durationSec <= 0.0))
        return;
    const double t0 = effectiveTrimStart (*tr), t1 = effectiveTrimEnd (*tr);
    const double clamped = juce::jlimit (t0, t1, seconds);
    playbackPosSec.store (clamped, std::memory_order_relaxed);
    const int pri = primaryDeck.load (std::memory_order_acquire);
    crossfadeDeck.store (-1, std::memory_order_release);
    decoder->requestClear (1 - pri);
    if (decks[(size_t) pri]->active.load (std::memory_order_acquire))
        decoder->requestSeek (pri, clamped);
    if (videoOpen && videoTrackId == tr->id)
        video.seek (clamped);
    notifyStateChanged();
}

void MediaPlayer::next (bool userInitiated)
{
    const auto nextId = pickNextTrackId (userInitiated, ! userInitiated);
    if (nextId.isNotEmpty())
        playTrack (nextId);
    else if (! userInitiated)
        stop();
}

void MediaPlayer::previous()
{
    if (auto tr = getActiveTrack())
    {
        const double t0 = effectiveTrimStart (*tr);
        if (playbackPosSec.load (std::memory_order_relaxed) - t0 > 3.5)
        {
            seek (t0);
            return;
        }
    }
    const auto prevId = pickPreviousTrackId();
    if (prevId.isNotEmpty())
        playTrack (prevId);
}

bool MediaPlayer::isPlayableLocked (const juce::String& trackId) const
{
    for (const auto& t : library)
        if (t.id == trackId)
            return ! t.missing;
    return false;
}

void MediaPlayer::consumeQueuedLocked (const juce::String& trackId)
{
    while (! manualQueue.empty() && manualQueue.front() != trackId && ! isPlayableLocked (manualQueue.front()))
        manualQueue.erase (manualQueue.begin());
    if (! manualQueue.empty() && manualQueue.front() == trackId)
        manualQueue.erase (manualQueue.begin());
}

juce::String MediaPlayer::pickNextTrackId (bool userInitiated, bool allowRepeatTrack, bool consumeQueue)
{
    const juce::ScopedLock sl (lock);
    if (allowRepeatTrack && repeatMode.load (std::memory_order_relaxed) == RepeatTrack && activeTrackId.isNotEmpty())
        return activeTrackId;

    for (const auto& queued : manualQueue)
    {
        if (isPlayableLocked (queued))
        {
            const auto id = queued;   // copy: consuming erases the element `queued` refers to
            if (consumeQueue)
                consumeQueuedLocked (id);
            return id;
        }
    }
    if (consumeQueue)
        manualQueue.clear();   // only unplayable entries were left

    const auto list = getTracksForPlaylist (activePlaylistId);
    if (list.empty())
        return {};

    if (shuffleEnabled.load (std::memory_order_relaxed))
    {
        if (shuffleOrder.empty())
            rebuildShuffleOrderLocked();
        for (size_t i = 0; i < shuffleOrder.size(); ++i)
        {
            if (shuffleOrder[i] == activeTrackId)
            {
                if (i + 1 < shuffleOrder.size())
                    return shuffleOrder[i + 1];
                break;
            }
        }
        if (repeatMode.load (std::memory_order_relaxed) == RepeatPlaylist || userInitiated)
        {
            rebuildShuffleOrderLocked();
            return shuffleOrder.empty() ? juce::String() : shuffleOrder.front();
        }
        return {};
    }

    int curIdx = -1;
    for (int i = 0; i < (int) list.size(); ++i)
        if (list[(size_t) i].id == activeTrackId) { curIdx = i; break; }

    if (curIdx + 1 < (int) list.size())
        return list[(size_t) (curIdx + 1)].id;
    if (repeatMode.load (std::memory_order_relaxed) == RepeatPlaylist || userInitiated)
        return list.front().id;
    return {};
}

juce::String MediaPlayer::peekNextTrackId() const
{
    const juce::ScopedLock sl (lock);
    for (const auto& id : manualQueue)
        for (const auto& t : library)
            if (t.id == id && ! t.missing)
                return id;

    const auto list = getTracksForPlaylist (activePlaylistId);
    if (list.empty())
        return {};

    if (shuffleEnabled.load (std::memory_order_relaxed))
    {
        for (size_t i = 0; i < shuffleOrder.size(); ++i)
            if (shuffleOrder[i] == activeTrackId && i + 1 < shuffleOrder.size())
                return shuffleOrder[i + 1];
        return (repeatMode.load (std::memory_order_relaxed) == RepeatPlaylist && ! shuffleOrder.empty())
            ? shuffleOrder.front() : juce::String();
    }

    int curIdx = -1;
    for (int i = 0; i < (int) list.size(); ++i)
        if (list[(size_t) i].id == activeTrackId) { curIdx = i; break; }
    if (curIdx + 1 < (int) list.size())
        return list[(size_t) (curIdx + 1)].id;
    return (repeatMode.load (std::memory_order_relaxed) == RepeatPlaylist) ? list.front().id : juce::String();
}

juce::String MediaPlayer::pickPreviousTrackId()
{
    const juce::ScopedLock sl (lock);
    if (playHistory.size() >= 2)
    {
        playHistory.pop_back();
        const auto id = playHistory.back();
        playHistory.pop_back();
        return id;
    }
    const auto list = getTracksForPlaylist (activePlaylistId);
    if (list.empty())
        return {};
    for (int i = 0; i < (int) list.size(); ++i)
        if (list[(size_t) i].id == activeTrackId)
            return list[(size_t) ((i - 1 + (int) list.size()) % (int) list.size())].id;
    return list.front().id;
}

void MediaPlayer::rebuildShuffleOrderLocked()
{
    shuffleOrder.clear();
    const auto list = getTracksForPlaylist (activePlaylistId);
    for (const auto& t : list)
        shuffleOrder.push_back (t.id);
    if (shuffleOrder.size() > 1)
    {
        auto& rng = juce::Random::getSystemRandom();
        for (int i = (int) shuffleOrder.size() - 1; i > 0; --i)
            std::swap (shuffleOrder[(size_t) i], shuffleOrder[(size_t) rng.nextInt (i + 1)]);
    }
}

void MediaPlayer::setActivePlaylist (const juce::String& playlistId)
{
    {
        const juce::ScopedLock sl (lock);
        activePlaylistId = playlistId.isEmpty() ? juce::String (kAllPlaylistId) : playlistId;
        rebuildShuffleOrderLocked();
    }
    notifyStateChanged();
}

void MediaPlayer::setRepeatMode (int mode)
{
    repeatMode.store (juce::jlimit (0, 2, mode), std::memory_order_relaxed);
    notifyStateChanged();
}

void MediaPlayer::setShuffle (bool enabled)
{
    {
        const juce::ScopedLock sl (lock);
        shuffleEnabled.store (enabled, std::memory_order_relaxed);
        if (enabled)
            rebuildShuffleOrderLocked();
    }
    notifyStateChanged();
}

juce::String MediaPlayer::addFile (const juce::File& file, const juce::String& playlistId, int insertIndex)
{
    if (! isSupportedMediaFile (file))
        return {};

    Track tr;
    tr.id = juce::Uuid().toString();
    tr.file = file;
    tr.title = file.getFileNameWithoutExtension();
    const int sep = tr.title.indexOf (" - ");
    if (sep > 0 && sep + 3 < tr.title.length())
    {
        tr.artist = tr.title.substring (0, sep).trim();
        tr.title  = tr.title.substring (sep + 3).trim();
    }

    {
        const juce::ScopedLock sl (lock);
        tr.addedOrder = nextAddedOrder++;
        library.push_back (tr);

        const auto targetPl = playlistId.isEmpty() ? activePlaylistId : playlistId;
        if (targetPl != kAllPlaylistId && targetPl != kFavoritesPlaylistId && targetPl != kVideosPlaylistId)
        {
            for (auto& pl : playlists)
            {
                if (pl.id == targetPl)
                {
                    if (insertIndex >= 0 && insertIndex <= (int) pl.trackIds.size())
                        pl.trackIds.insert (pl.trackIds.begin() + insertIndex, tr.id);
                    else
                        pl.trackIds.push_back (tr.id);
                    break;
                }
            }
        }
        else if (targetPl == kFavoritesPlaylistId)
        {
            library.back().liked = true;
        }
        rebuildShuffleOrderLocked();
    }

    analyzer->enqueue (tr.id);
    notifyStateChanged();
    return tr.id;
}

juce::String MediaPlayer::addUrl (const juce::String& url, const juce::String& title,
                                  const juce::String& playlistId, int insertIndex)
{
    const auto cleanUrl = url.trim();
    if (! isSupportedStreamUrl (cleanUrl))
        return {};

    const bool webPage = StreamResolver::isWebPageUrl (cleanUrl);
    Track tr;
    tr.id = juce::Uuid().toString();
    tr.isStreamUrl = true;
    tr.streamUrl = cleanUrl;
    if (title.trim().isNotEmpty())
    {
        tr.title = title.trim();
    }
    else
    {
        const juce::URL u (cleanUrl);
        const auto tail = u.getSubPath().fromLastOccurrenceOf ("/", false, false).upToFirstOccurrenceOf ("?", false, false);
        tr.title = tail.isNotEmpty() ? juce::URL::removeEscapeChars (tail) : u.getDomain();
        if (tr.title.isEmpty()) tr.title = cleanUrl;
        if (webPage) tr.title << " (resolving...)";
    }
    tr.artist = webPage ? "Resolving link..." : "Live Stream";
    tr.durationSec = 0.0;

    {
        const juce::ScopedLock sl (lock);
        tr.addedOrder = nextAddedOrder++;
        library.push_back (tr);

        const auto targetPl = playlistId.isEmpty() ? activePlaylistId : playlistId;
        if (targetPl != kAllPlaylistId && targetPl != kFavoritesPlaylistId && targetPl != kVideosPlaylistId)
        {
            for (auto& pl : playlists)
            {
                if (pl.id == targetPl)
                {
                    if (insertIndex >= 0 && insertIndex <= (int) pl.trackIds.size())
                        pl.trackIds.insert (pl.trackIds.begin() + insertIndex, tr.id);
                    else
                        pl.trackIds.push_back (tr.id);
                    break;
                }
            }
        }
        else if (targetPl == kFavoritesPlaylistId)
        {
            library.back().liked = true;
        }
        rebuildShuffleOrderLocked();
    }

    if (webPage)
        analyzer->enqueue (tr.id);

    notifyStateChanged();
    return tr.id;
}

int MediaPlayer::addFiles (const juce::Array<juce::File>& files, const juce::String& playlistId, int insertIndex)
{
    int added = 0;
    int idx = insertIndex;
    for (const auto& f : files)
    {
        if (f.isDirectory())
            added += addFolder (f, playlistId);
        else if (addFile (f, playlistId, idx).isNotEmpty())
        {
            ++added;
            if (idx >= 0) ++idx;
        }
    }
    return added;
}

int MediaPlayer::addFolder (const juce::File& folder, const juce::String& playlistId)
{
    if (! folder.isDirectory())
        return 0;
    int added = 0;
    for (const auto& f : folder.findChildFiles (juce::File::findFiles, true))
        if (addFile (f, playlistId).isNotEmpty())
            ++added;
    return added;
}

void MediaPlayer::removeTrack (const juce::String& trackId)
{
    bool wasActive = false;
    {
        const juce::ScopedLock sl (lock);
        wasActive = (activeTrackId == trackId);
        library.erase (std::remove_if (library.begin(), library.end(),
                                       [&trackId] (const Track& t) { return t.id == trackId; }),
                       library.end());
        for (auto& pl : playlists)
            pl.trackIds.erase (std::remove (pl.trackIds.begin(), pl.trackIds.end(), trackId), pl.trackIds.end());
        manualQueue.erase (std::remove (manualQueue.begin(), manualQueue.end(), trackId), manualQueue.end());
        if (wasActive)
            startTransitionLocked ({}, 0.0, false);
        rebuildShuffleOrderLocked();
    }
    notifyStateChanged();
}

juce::String MediaPlayer::duplicateVirtualTrack (const juce::String& trackId, const juce::String& newTitle, double startSec, double endSec)
{
    juce::String newId;
    {
        const juce::ScopedLock sl (lock);
        for (const auto& src : library)
        {
            if (src.id == trackId)
            {
                Track copy = src;
                copy.id = newId = juce::Uuid().toString();
                copy.title = newTitle.isNotEmpty() ? newTitle : (src.title + " (clip)");
                copy.trimStartSec = juce::jmax (0.0, startSec);
                copy.trimEndSec = endSec > copy.trimStartSec ? endSec : src.trimEndSec;
                copy.addedOrder = nextAddedOrder++;
                library.push_back (copy);
                for (auto& pl : playlists)
                {
                    auto it = std::find (pl.trackIds.begin(), pl.trackIds.end(), trackId);
                    if (it != pl.trackIds.end())
                        pl.trackIds.insert (it + 1, newId);
                }
                rebuildShuffleOrderLocked();
                break;
            }
        }
    }
    if (newId.isNotEmpty())
        notifyStateChanged();
    return newId;
}

int MediaPlayer::splitTrackBySections (const juce::String& trackId)
{
    std::optional<Track> src = getTrack (trackId);
    if (! src.has_value() || src->sections.empty())
        return 0;
    int created = 0;
    for (const auto& sec : src->sections)
    {
        if (sec.endSec > sec.startSec + 0.05 && sec.action != SectionAutoSkip)
        {
            const auto name = src->title + " - " + (sec.name.isNotEmpty() ? sec.name : juce::String ("Part ") + juce::String (created + 1));
            if (duplicateVirtualTrack (trackId, name, sec.startSec, sec.endSec).isNotEmpty())
                ++created;
        }
    }
    return created;
}

juce::String MediaPlayer::createPlaylist (const juce::String& name)
{
    juce::String id = juce::Uuid().toString();
    {
        const juce::ScopedLock sl (lock);
        Playlist pl;
        pl.id = id;
        pl.name = name.trim().isEmpty() ? juce::String ("Playlist ") + juce::String ((int) playlists.size() + 1) : name.trim();
        pl.colourArgb = sectionAccents[playlists.size() % 8];
        playlists.push_back (pl);
    }
    notifyStateChanged();
    return id;
}

juce::String MediaPlayer::duplicatePlaylist (const juce::String& playlistId)
{
    juce::String newId;
    {
        const juce::ScopedLock sl (lock);
        for (const auto& pl : playlists)
        {
            if (pl.id == playlistId)
            {
                Playlist copy;
                copy.id = newId = juce::Uuid().toString();
                copy.name = pl.name + " (Copy)";
                copy.colourArgb = sectionAccents[playlists.size() % 8];
                copy.trackIds = pl.trackIds;
                playlists.push_back (std::move (copy));
                break;
            }
        }
    }
    if (newId.isNotEmpty())
        notifyStateChanged();
    return newId;
}

void MediaPlayer::renamePlaylist (const juce::String& playlistId, const juce::String& newName)
{
    {
        const juce::ScopedLock sl (lock);
        for (auto& pl : playlists)
            if (pl.id == playlistId && newName.trim().isNotEmpty())
                pl.name = newName.trim();
    }
    notifyStateChanged();
}

void MediaPlayer::deletePlaylist (const juce::String& playlistId, bool removeTracksFromLibrary)
{
    bool stoppedActive = false;
    {
        const juce::ScopedLock sl (lock);
        juce::StringArray candidateTrackIds;
        if (removeTracksFromLibrary)
        {
            for (const auto& pl : playlists)
                if (pl.id == playlistId)
                    for (const auto& tid : pl.trackIds)
                        candidateTrackIds.addIfNotAlreadyThere (tid);
        }

        playlists.erase (std::remove_if (playlists.begin(), playlists.end(),
                                         [&playlistId] (const Playlist& p) { return p.id == playlistId; }),
                         playlists.end());
        if (activePlaylistId == playlistId)
            activePlaylistId = kAllPlaylistId;

        if (removeTracksFromLibrary && ! candidateTrackIds.isEmpty())
        {
            juce::StringArray keptInOtherPlaylists;
            for (const auto& pl : playlists)
                for (const auto& tid : pl.trackIds)
                    keptInOtherPlaylists.addIfNotAlreadyThere (tid);

            juce::StringArray toDelete;
            for (const auto& tid : candidateTrackIds)
                if (! keptInOtherPlaylists.contains (tid))
                    toDelete.add (tid);

            if (! toDelete.isEmpty())
            {
                library.erase (std::remove_if (library.begin(), library.end(),
                                               [&toDelete] (const Track& t) { return toDelete.contains (t.id); }),
                               library.end());
                manualQueue.erase (std::remove_if (manualQueue.begin(), manualQueue.end(),
                                                   [&toDelete] (const juce::String& id) { return toDelete.contains (id); }),
                                   manualQueue.end());
                playHistory.erase (std::remove_if (playHistory.begin(), playHistory.end(),
                                                   [&toDelete] (const juce::String& id) { return toDelete.contains (id); }),
                                   playHistory.end());
                if (toDelete.contains (activeTrackId))
                {
                    startTransitionLocked ({}, 0.0, false);
                    stoppedActive = true;
                }
            }
        }
        rebuildShuffleOrderLocked();
    }
    juce::ignoreUnused (stoppedActive);
    notifyStateChanged();
}

void MediaPlayer::addTrackToPlaylist (const juce::String& trackId, const juce::String& playlistId, int insertIndex)
{
    {
        const juce::ScopedLock sl (lock);
        for (auto& pl : playlists)
        {
            if (pl.id == playlistId)
            {
                if (insertIndex >= 0 && insertIndex <= (int) pl.trackIds.size())
                    pl.trackIds.insert (pl.trackIds.begin() + insertIndex, trackId);
                else if (std::find (pl.trackIds.begin(), pl.trackIds.end(), trackId) == pl.trackIds.end())
                    pl.trackIds.push_back (trackId);
                break;
            }
        }
    }
    notifyStateChanged();
}

void MediaPlayer::removeTrackFromPlaylist (int idx, const juce::String& playlistId)
{
    {
        const juce::ScopedLock sl (lock);
        for (auto& pl : playlists)
        {
            if (pl.id == playlistId && juce::isPositiveAndBelow (idx, (int) pl.trackIds.size()))
            {
                pl.trackIds.erase (pl.trackIds.begin() + idx);
                break;
            }
        }
    }
    notifyStateChanged();
}

void MediaPlayer::moveTrackInPlaylist (const juce::String& playlistId, int fromIndex, int toIndex)
{
    {
        const juce::ScopedLock sl (lock);
        if (playlistId == kAllPlaylistId)
        {
            if (juce::isPositiveAndBelow (fromIndex, (int) library.size()) && juce::isPositiveAndBelow (toIndex, (int) library.size()) && fromIndex != toIndex)
            {
                auto item = std::move (library[(size_t) fromIndex]);
                library.erase (library.begin() + fromIndex);
                library.insert (library.begin() + toIndex, std::move (item));
            }
        }
        else
        {
            for (auto& pl : playlists)
            {
                if (pl.id == playlistId && juce::isPositiveAndBelow (fromIndex, (int) pl.trackIds.size())
                    && juce::isPositiveAndBelow (toIndex, (int) pl.trackIds.size()) && fromIndex != toIndex)
                {
                    auto id = pl.trackIds[(size_t) fromIndex];
                    pl.trackIds.erase (pl.trackIds.begin() + fromIndex);
                    pl.trackIds.insert (pl.trackIds.begin() + toIndex, id);
                }
            }
        }
    }
    notifyStateChanged();
}

bool MediaPlayer::importM3U (const juce::File& m3u, const juce::String& playlistName)
{
    if (! m3u.existsAsFile())
        return false;
    juce::StringArray lines;
    m3u.readLines (lines);
    const auto plName = playlistName.isNotEmpty() ? playlistName : m3u.getFileNameWithoutExtension();
    const auto plId = createPlaylist (plName);
    int added = 0;
    juce::String extTitle;
    for (const auto& raw : lines)
    {
        const auto line = raw.trim();
        if (line.isEmpty())
            continue;
        if (line.startsWith ("#EXTINF:"))
        {
            const int comma = line.indexOfChar (',');
            if (comma >= 0)
                extTitle = line.substring (comma + 1).trim();
            continue;
        }
        if (line.startsWithChar ('#'))
            continue;
        if (isSupportedStreamUrl (line))
        {
            if (addUrl (line, extTitle, plId).isNotEmpty())
                ++added;
            extTitle.clear();
            continue;
        }
        extTitle.clear();
        const juce::File target = juce::File::isAbsolutePath (line) ? juce::File (line)
                                                                    : m3u.getParentDirectory().getChildFile (line);
        if (addFile (target, plId).isNotEmpty())
            ++added;
    }
    return added > 0;
}

bool MediaPlayer::exportM3U (const juce::File& out, const juce::String& playlistId) const
{
    const auto list = getTracksForPlaylist (playlistId);
    juce::String text ("#EXTM3U\n");
    for (const auto& t : list)
    {
        text << "#EXTINF:" << juce::roundToInt (t.durationSec) << ","
             << (t.artist.isNotEmpty() ? (t.artist + " - " + t.title) : t.title) << "\n"
             << t.file.getFullPathName() << "\n";
    }
    return out.replaceWithText (text);
}

MediaPlayer::PlaylistCounts MediaPlayer::getPlaylistCounts() const
{
    const juce::ScopedLock sl (lock);
    PlaylistCounts c;
    c.all = (int) library.size();
    for (const auto& t : library)
    {
        if (t.liked) ++c.favorites;
        if (t.hasVideo) ++c.videos;
    }
    return c;
}

std::vector<MediaPlayer::Playlist> MediaPlayer::getPlaylists() const
{
    const juce::ScopedLock sl (lock);
    return playlists;
}

std::vector<MediaPlayer::Track> MediaPlayer::getAllTracks() const
{
    const juce::ScopedLock sl (lock);
    return library;
}

// Snapshot without waveform peaks (~8 KB per track): lists and next-track picking never draw them.
static MediaPlayer::Track listCopy (const MediaPlayer::Track& t)
{
    MediaPlayer::Track c;
    static_cast<MediaPlayer::TrackInfo&> (c) = t;
    return c;
}

std::vector<MediaPlayer::Track> MediaPlayer::getTracksForPlaylist (const juce::String& playlistId, const juce::String& filter) const
{
    const juce::ScopedLock sl (lock);
    std::vector<Track> out;
    const auto q = filter.trim();
    auto matches = [&] (const Track& t)
    {
        if (q.isEmpty()) return true;
        return t.title.containsIgnoreCase (q) || t.artist.containsIgnoreCase (q)
            || t.album.containsIgnoreCase (q) || t.file.getFileName().containsIgnoreCase (q);
    };

    if (playlistId == kAllPlaylistId || playlistId.isEmpty())
    {
        out.reserve (library.size());
        for (const auto& t : library)
            if (matches (t)) out.push_back (listCopy (t));
    }
    else if (playlistId == kFavoritesPlaylistId)
    {
        for (const auto& t : library)
            if (t.liked && matches (t)) out.push_back (listCopy (t));
    }
    else if (playlistId == kVideosPlaylistId)
    {
        for (const auto& t : library)
            if (t.hasVideo && matches (t)) out.push_back (listCopy (t));
    }
    else
    {
        for (const auto& pl : playlists)
        {
            if (pl.id == playlistId)
            {
                // Preserve playlist order and repeated entries. The lock keeps
                // the ID index and the referenced library in the same revision.
                std::unordered_map<juce::String, const Track*> byId;
                byId.reserve (library.size());
                for (const auto& t : library) byId.emplace (t.id, &t);
                out.reserve (pl.trackIds.size());
                for (const auto& id : pl.trackIds)
                    if (auto it = byId.find (id); it != byId.end() && matches (*it->second))
                        out.push_back (listCopy (*it->second));
                break;
            }
        }
    }
    return out;
}

std::optional<MediaPlayer::Track> MediaPlayer::getTrack (const juce::String& trackId) const
{
    const juce::ScopedLock sl (lock);
    for (const auto& t : library)
        if (t.id == trackId)
            return t;
    return std::nullopt;
}

bool MediaPlayer::isResolvingActiveTrack() const
{
    const juce::ScopedLock sl (lock);
    return pendingPlayAfterResolveId.isNotEmpty() && pendingPlayAfterResolveId == activeTrackId;
}

juce::String MediaPlayer::getActiveTrackId() const { const juce::ScopedLock sl (lock); return activeTrackId; }
std::optional<MediaPlayer::Track> MediaPlayer::getActiveTrack() const { return getTrack (getActiveTrackId()); }
juce::String MediaPlayer::getActivePlaylistId() const { const juce::ScopedLock sl (lock); return activePlaylistId; }

void MediaPlayer::enqueueTrack (const juce::String& trackId, bool playNext)
{
    {
        const juce::ScopedLock sl (lock);
        if (playNext)
            manualQueue.insert (manualQueue.begin(), trackId);
        else
            manualQueue.push_back (trackId);
    }
    notifyStateChanged();
}

void MediaPlayer::moveQueueItem (int fromIndex, int toIndex)
{
    {
        const juce::ScopedLock sl (lock);
        if (juce::isPositiveAndBelow (fromIndex, (int) manualQueue.size())
            && juce::isPositiveAndBelow (toIndex, (int) manualQueue.size()) && fromIndex != toIndex)
        {
            auto id = manualQueue[(size_t) fromIndex];
            manualQueue.erase (manualQueue.begin() + fromIndex);
            manualQueue.insert (manualQueue.begin() + toIndex, id);
        }
    }
    notifyStateChanged();
}

void MediaPlayer::removeQueueItem (int index)
{
    {
        const juce::ScopedLock sl (lock);
        if (juce::isPositiveAndBelow (index, (int) manualQueue.size()))
            manualQueue.erase (manualQueue.begin() + index);
    }
    notifyStateChanged();
}

void MediaPlayer::clearQueue()
{
    {
        const juce::ScopedLock sl (lock);
        manualQueue.clear();
    }
    notifyStateChanged();
}

std::vector<juce::String> MediaPlayer::getManualQueue() const
{
    const juce::ScopedLock sl (lock);
    return manualQueue;
}

std::vector<MediaPlayer::Track> MediaPlayer::getUpNextTracks (int limit) const
{
    const juce::ScopedLock sl (lock);
    std::vector<Track> out;
    for (const auto& id : manualQueue)
    {
        if ((int) out.size() >= limit) return out;
        for (const auto& t : library)
            if (t.id == id) { out.push_back (listCopy (t)); break; }
    }
    const auto list = getTracksForPlaylist (activePlaylistId);
    if (list.empty())
        return out;
    int cur = -1;
    for (int i = 0; i < (int) list.size(); ++i)
        if (list[(size_t) i].id == activeTrackId) { cur = i; break; }
    for (int step = 1; step < (int) list.size() && (int) out.size() < limit; ++step)
    {
        const int idx = (cur + step) % (int) list.size();
        out.push_back (list[(size_t) idx]);
    }
    return out;
}

void MediaPlayer::markTrackUpdated (const juce::String& trackId, bool affectsDecode)
{
    notifyStateChanged();
    if (affectsDecode && getActiveTrackId() == trackId)
    {
        const int pri = primaryDeck.load (std::memory_order_acquire);
        if (juce::isPositiveAndBelow (pri, 2) && decks[(size_t) pri]->active.load (std::memory_order_acquire))
        {
            if (isPlaying())
                decoder->requestRetime (pri);   // re-render the buffered audio with the new speed/pitch/loops
            else
                decoder->requestSeek (pri, playbackPosSec.load (std::memory_order_relaxed));
        }
    }
}

void MediaPlayer::setTrackMetadata (const juce::String& id, const juce::String& title, const juce::String& artist)
{
    {
        const juce::ScopedLock sl (lock);
        for (auto& t : library)
            if (t.id == id) { t.title = title; t.artist = artist; break; }
    }
    notifyStateChanged();
}

void MediaPlayer::setTrackLiked (const juce::String& id, bool liked)
{
    {
        const juce::ScopedLock sl (lock);
        for (auto& t : library)
            if (t.id == id) { t.liked = liked; break; }
    }
    notifyStateChanged();
}

void MediaPlayer::setTrackFile (const juce::String& id, const juce::File& newFile)
{
    {
        const juce::ScopedLock sl (lock);
        for (auto& t : library)
            if (t.id == id) { t.file = newFile; t.missing = ! newFile.existsAsFile(); t.analysed = false; break; }
    }
    analyzer->enqueue (id);
    notifyStateChanged();
}

void MediaPlayer::setTrackTrim (const juce::String& id, double startSec, double endSec)
{
    {
        const juce::ScopedLock sl (lock);
        for (auto& t : library)
            if (t.id == id) { t.trimStartSec = juce::jmax (0.0, startSec); t.trimEndSec = juce::jmax (0.0, endSec); break; }
    }
    markTrackUpdated (id, true);
}

void MediaPlayer::setTrackFades (const juce::String& id, float fadeInMs, float fadeOutMs, int curve)
{
    {
        const juce::ScopedLock sl (lock);
        for (auto& t : library)
            if (t.id == id)
            {
                t.fadeInMs = juce::jlimit (0.0f, 10000.0f, fadeInMs);
                t.fadeOutMs = juce::jlimit (0.0f, 10000.0f, fadeOutMs);
                t.fadeCurve = juce::jlimit (0, 2, curve);
                break;
            }
    }
    markTrackUpdated (id, false);   // fades are applied live on the audio thread
}

void MediaPlayer::setTrackGain (const juce::String& id, float gainDb)
{
    {
        const juce::ScopedLock sl (lock);
        for (auto& t : library)
            if (t.id == id) { t.gainDb = juce::jlimit (-36.0f, 12.0f, gainDb); break; }
    }
    markTrackUpdated (id, false);   // gain is applied live on the audio thread
}

float MediaPlayer::normalizeTrack (const juce::String& id, float targetLufs)
{
    float outDb = 0.0f;
    {
        const juce::ScopedLock sl (lock);
        for (auto& t : library)
        {
            if (t.id == id)
            {
                const float delta = t.lufsGainDb + (targetLufs - (-14.0f));
                t.gainDb = juce::jlimit (-24.0f, 12.0f, delta);
                outDb = t.gainDb;
                break;
            }
        }
    }
    markTrackUpdated (id, false);   // gain is applied live on the audio thread
    return outDb;
}

void MediaPlayer::setTrackSpeedPitch (const juce::String& id, float speed, float pitchSemitones, bool linkPitch)
{
    {
        const juce::ScopedLock sl (lock);
        for (auto& t : library)
            if (t.id == id)
            {
                t.speed = juce::jlimit (0.25f, 2.0f, speed);
                t.pitchSemitones = juce::jlimit (-12.0f, 12.0f, pitchSemitones);
                t.linkPitchToSpeed = linkPitch;
                break;
            }
    }
    markTrackUpdated (id, true);
}

void MediaPlayer::setTrackAbLoop (const juce::String& id, double loopA, double loopB)
{
    {
        const juce::ScopedLock sl (lock);
        for (auto& t : library)
            if (t.id == id) { t.abLoopA = loopA; t.abLoopB = loopB; break; }
    }
    markTrackUpdated (id, true);
}

void MediaPlayer::setTrackHotCue (const juce::String& trackId, int slotIndex, double timeSec)
{
    if (! juce::isPositiveAndBelow (slotIndex, 4))
        return;
    {
        const juce::ScopedLock sl (lock);
        for (auto& t : library)
        {
            if (t.id == trackId)
            {
                t.hotCues[(size_t) slotIndex] = timeSec >= 0.0
                    ? juce::jlimit (0.0, t.durationSec > 0.0 ? t.durationSec : timeSec, timeSec)
                    : -1.0;
                break;
            }
        }
    }
    notifyStateChanged();
}

void MediaPlayer::triggerHotCue (int slotIndex)
{
    if (! juce::isPositiveAndBelow (slotIndex, 4))
        return;
    const auto tr = getActiveTrack();
    if (! tr.has_value())
        return;
    if (tr->isStreamUrl && tr->durationSec <= 0.0)
        return;

    const double cueSec = tr->hotCues[(size_t) slotIndex];
    if (cueSec < 0.0)
    {
        setTrackHotCue (tr->id, slotIndex, playbackPosSec.load (std::memory_order_relaxed));
        return;
    }
    if (isPlaying())
        seek (cueSec);
    else
        playTrack (tr->id, cueSec);
}

void MediaPlayer::setTrackSections (const juce::String& id, const std::vector<Section>& sections)
{
    {
        const juce::ScopedLock sl (lock);
        for (auto& t : library)
        {
            if (t.id == id)
            {
                t.sections = sections;
                if ((int) t.sections.size() > maxSections)
                    t.sections.resize ((size_t) maxSections);
                break;
            }
        }
    }
    markTrackUpdated (id, true);
}

bool MediaPlayer::sendSliceToSoundboard (const juce::String& trackId, double startSec, double endSec,
                                         Soundboard& board, int padIndex, juce::String& error)
{
    auto tr = getTrack (trackId);
    if (! tr.has_value())
    {
        error = "Track not found.";
        return false;
    }
    auto reader = openAudioReader (tr->file);
    if (reader == nullptr || reader->sampleRate <= 0.0)
    {
        error = "Could not open audio from this media file.";
        return false;
    }
    const double s0 = juce::jmax (0.0, startSec);
    const double s1 = juce::jmin ((double) reader->lengthInSamples / reader->sampleRate,
                                  endSec > s0 ? endSec : (s0 + Soundboard::maxSeconds));
    const double dur = juce::jlimit (0.05, Soundboard::maxSeconds, s1 - s0);
    const juce::int64 startSample = (juce::int64) std::llround (s0 * reader->sampleRate);
    const int numSamples = (int) std::llround (dur * reader->sampleRate);
    if (numSamples <= 0)
    {
        error = "Empty selection.";
        return false;
    }

    const auto sliceDir = AppSettings::getLogFolder().getChildFile ("SoundboardSlices");
    sliceDir.createDirectory();
    const auto outFile = sliceDir.getChildFile ("slice_" + juce::Uuid().toString().substring (0, 8) + ".wav");

    {
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (outFile);
        const auto opts = juce::AudioFormatWriterOptions{}
                              .withSampleRate (reader->sampleRate)
                              .withNumChannels ((int) juce::jlimit (1u, 2u, reader->numChannels))
                              .withBitsPerSample (16);
        auto writer = juce::WavAudioFormat().createWriterFor (stream, opts);
        if (writer == nullptr)
        {
            error = "Could not write slice WAV.";
            return false;
        }
        juce::AudioBuffer<float> buf (opts.getNumChannels(), 8192);
        juce::int64 pos = startSample;
        int rem = numSamples;
        while (rem > 0)
        {
            const int take = juce::jmin (rem, 8192);
            reader->read (&buf, 0, take, pos, true, opts.getNumChannels() > 1);
            writer->writeFromAudioSampleBuffer (buf, 0, take);
            pos += take;
            rem -= take;
        }
    }

    if (! board.loadPad (padIndex, outFile, error))
    {
        outFile.deleteFile();
        return false;
    }

    board.renamePad (padIndex, tr->title);
    board.setPadFades (padIndex, juce::jlimit (0.0f, 2000.0f, tr->fadeInMs), juce::jlimit (0.0f, 2000.0f, tr->fadeOutMs));
    board.setPadSpeed (padIndex, tr->speed);
    board.setPadPitch (padIndex, tr->pitchSemitones);
    board.setPadVolume (padIndex, tr->gainDb);
    return true;
}

bool MediaPlayer::exportEditedTrack (const juce::String& trackId, const juce::File& outFile, bool isFlac,
                                     std::function<void (double)> progressCb,
                                     std::function<void (juce::File, juce::String)> doneCb)
{
    auto tr = getTrack (trackId);
    if (! tr.has_value() || tr->isStreamUrl)
    {
        if (doneCb)
            juce::MessageManager::callAsync ([cb = std::move (doneCb)] { cb (juce::File(), "Cannot export live stream URL."); });
        return false;
    }

    auto reader = openTrackReader (*tr);
    if (reader == nullptr || reader->sampleRate <= 0.0 || reader->lengthInSamples <= 0)
    {
        if (doneCb)
            juce::MessageManager::callAsync ([cb = std::move (doneCb)] { cb (juce::File(), "Could not open source track audio."); });
        return false;
    }

    const Track trackCopy = *tr;
    const bool applyLufs = autoLufs.load (std::memory_order_relaxed);
    std::shared_ptr<juce::AudioFormatReader> sharedReader (reader.release());

    std::thread ([trackCopy, outFile, isFlac, applyLufs, sharedReader,
                  progressCb = std::move (progressCb), doneCb = std::move (doneCb)]
    {
        juce::String error;
        const double sr = juce::jmax (8000.0, sharedReader->sampleRate);
        const double t0 = effectiveTrimStart (trackCopy);
        const double t1 = effectiveTrimEnd (trackCopy);
        const juce::int64 endSample = juce::jmin (sharedReader->lengthInSamples,
                                                  (juce::int64) std::llround (t1 * sr));
        juce::int64 cursorSample = (juce::int64) std::llround (t0 * sr);
        if (endSample <= cursorSample)
            error = "Trimmed region is empty.";

        outFile.getParentDirectory().createDirectory();
        outFile.deleteFile();
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (outFile);
        if (error.isEmpty() && static_cast<juce::FileOutputStream*> (stream.get())->failedToOpen())
            error = "Couldn't open output file for writing.";

        std::unique_ptr<juce::AudioFormatWriter> writer;
        if (error.isEmpty())
        {
            if (isFlac)
            {
                auto opts = juce::AudioFormatWriterOptions{}
                                .withSampleRate (sr)
                                .withNumChannels (2)
                                .withBitsPerSample (24)
                                .withQualityOptionIndex (5);
                writer = juce::FlacAudioFormat().createWriterFor (stream, opts);
            }
            else
            {
                auto opts = juce::AudioFormatWriterOptions{}
                                .withSampleRate (sr)
                                .withNumChannels (2)
                                .withBitsPerSample (24);
                writer = juce::WavAudioFormat().createWriterFor (stream, opts);
            }
            if (writer == nullptr)
                error = "Failed to initialize audio encoder.";
        }

        if (writer != nullptr)
        {
            WsolaStretcher wsola;
            std::vector<float> srcL, srcR;
            std::vector<double> srcT;
            double fracPos = 0.0;
            bool ended = false, flushed = false;

            const double baseGainDb = (double) trackCopy.gainDb + (applyLufs ? (double) trackCopy.lufsGainDb : 0.0);
            const float fadeInSec = trackCopy.fadeInMs * 0.001f;
            const float fadeOutSec = trackCopy.fadeOutMs * 0.001f;
            const int fadeCurve = trackCopy.fadeCurve;

            juce::AudioBuffer<float> inChunk (2, 2048);
            juce::AudioBuffer<float> outBlock (2, 2048);
            const juce::int64 totalSrc = juce::jmax ((juce::int64) 1, endSample - cursorSample);
            const juce::int64 startRef = cursorSample;
            int progressCounter = 0;

            while (! (ended && srcL.size() < 4))
            {
                const double curSec = ! srcT.empty() ? srcT.front() : ((double) cursorSample / sr);
                double secSpeed = (double) trackCopy.speed;
                double secPitch = (double) trackCopy.pitchSemitones;
                double secGainDb = 0.0;
                double skipTo = -1.0;

                for (const auto& s : trackCopy.sections)
                {
                    if (curSec >= s.startSec && curSec < s.endSec && s.endSec > s.startSec)
                    {
                        if (s.action == SectionAutoSkip)
                        {
                            skipTo = juce::jlimit (t0, t1, s.endSec);
                            break;
                        }
                        secSpeed *= (double) juce::jlimit (0.25f, 2.0f, s.speed);
                        secPitch += (double) s.pitchSemitones;
                        secGainDb += (double) s.gainDb;
                    }
                }

                if (skipTo > curSec + 0.01)
                {
                    cursorSample = (juce::int64) std::llround (skipTo * sr);
                    srcL.clear(); srcR.clear(); srcT.clear();
                    wsola.reset(); flushed = false; fracPos = 0.0;
                    continue;
                }

                const double clampedSpeed = juce::jlimit (0.25, 2.5, secSpeed);
                const double clampedPitch = juce::jlimit (-12.0, 12.0, secPitch);
                const bool useWsola = ! trackCopy.linkPitchToSpeed && std::abs (clampedPitch) >= 0.05;
                const double pitchRatio = std::pow (2.0, clampedPitch / 12.0);
                const double step = clampedSpeed * (trackCopy.linkPitchToSpeed || useWsola ? pitchRatio : 1.0);

                while (! ended && srcL.size() < 2048)
                {
                    if (cursorSample >= endSample)
                    {
                        ended = true;
                        if (useWsola && ! flushed)
                        {
                            flushed = true;
                            wsola.pushSilence (WsolaStretcher::kWin + WsolaStretcher::kSearch + 64, (double) endSample / sr, 1.0 / sr);
                            while (wsola.canProduce())
                            {
                                const int got = wsola.produceHop (pitchRatio);
                                for (int i = 0; i < got; ++i)
                                {
                                    srcL.push_back (wsola.outL[(size_t) i]);
                                    srcR.push_back (wsola.outR[(size_t) i]);
                                    srcT.push_back (wsola.outTime[(size_t) i]);
                                }
                            }
                        }
                        break;
                    }
                    const int want = (int) juce::jmin ((juce::int64) 2048, endSample - cursorSample);
                    if (! sharedReader->read (&inChunk, 0, want, cursorSample, true, sharedReader->numChannels > 1))
                    {
                        ended = true;
                        break;
                    }
                    const float* l = inChunk.getReadPointer (0);
                    const float* r = inChunk.getNumChannels() > 1 ? inChunk.getReadPointer (1) : l;
                    const double tStart = (double) cursorSample / sr;
                    const double dt = 1.0 / sr;
                    cursorSample += want;
                    if (! useWsola)
                    {
                        for (int i = 0; i < want; ++i)
                        {
                            srcL.push_back (l[i]);
                            srcR.push_back (r[i]);
                            srcT.push_back (tStart + (double) i * dt);
                        }
                    }
                    else
                    {
                        wsola.pushInput (l, r, tStart, dt, want);
                        while (wsola.canProduce())
                        {
                            const int got = wsola.produceHop (pitchRatio);
                            for (int i = 0; i < got; ++i)
                            {
                                srcL.push_back (wsola.outL[(size_t) i]);
                                srcR.push_back (wsola.outR[(size_t) i]);
                                srcT.push_back (wsola.outTime[(size_t) i]);
                            }
                        }
                    }
                }

                if (srcL.size() < 4)
                    break;

                const float secGainLin = dbToGain ((float) (baseGainDb + secGainDb));
                int outCount = 0;
                float* oL = outBlock.getWritePointer (0);
                float* oR = outBlock.getWritePointer (1);
                while (outCount < 2048)
                {
                    const int i0 = (int) fracPos;
                    if (i0 + 2 >= (int) srcL.size())
                        break;
                    const float frac = (float) (fracPos - (double) i0);
                    const double st = srcT[(size_t) i0] + (srcT[(size_t) (i0 + 1)] - srcT[(size_t) i0]) * frac;
                    float env = secGainLin;
                    if (fadeInSec > 0.001f && (st - t0) < (double) fadeInSec)
                        env *= evalFade ((float) ((st - t0) / (double) fadeInSec), fadeCurve);
                    if (fadeOutSec > 0.001f && (t1 - st) < (double) fadeOutSec)
                        env *= evalFade ((float) ((t1 - st) / (double) fadeOutSec), fadeCurve);
                    oL[outCount] = juce::jlimit (-1.0f, 1.0f, (srcL[(size_t) i0] + (srcL[(size_t) (i0 + 1)] - srcL[(size_t) i0]) * frac) * env);
                    oR[outCount] = juce::jlimit (-1.0f, 1.0f, (srcR[(size_t) i0] + (srcR[(size_t) (i0 + 1)] - srcR[(size_t) i0]) * frac) * env);
                    ++outCount;
                    fracPos += step;
                }

                const int consumed = (int) std::floor (fracPos);
                if (consumed > 0)
                {
                    const int drop = juce::jmin (consumed, (int) srcL.size());
                    srcL.erase (srcL.begin(), srcL.begin() + drop);
                    srcR.erase (srcR.begin(), srcR.begin() + drop);
                    srcT.erase (srcT.begin(), srcT.begin() + drop);
                    fracPos -= (double) drop;
                }

                if (outCount > 0)
                    writer->writeFromAudioSampleBuffer (outBlock, 0, outCount);

                if (progressCb && (++progressCounter % 16 == 0))
                {
                    const double p = juce::jlimit (0.0, 0.99, (double) (cursorSample - startRef) / (double) totalSrc);
                    juce::MessageManager::callAsync ([progressCb, p] { progressCb (p); });
                }
            }
            writer.reset();
        }

        if (progressCb)
            juce::MessageManager::callAsync ([progressCb] { progressCb (1.0); });
        if (doneCb)
        {
            const juce::File saved = error.isEmpty() ? outFile : juce::File();
            juce::MessageManager::callAsync ([doneCb, saved, error] { doneCb (saved, error); });
        }
    }).detach();
    return true;
}

int MediaPlayer::maxWidthForPreview (int quality, int displayWidth, bool cinema) noexcept
{
    switch (quality)
    {
        case PreviewLow360:  return 640;
        case PreviewMed480:  return 854;
        case PreviewHigh720: return 1280;
        case PreviewFull:    return 3840;
        case PreviewAuto:
        default:             return cinema ? 1280 : juce::jlimit (720, 1280, displayWidth * 2);
    }
}

int MediaPlayer::maxStreamHeightForPreview (int quality) noexcept
{
    switch (quality)
    {
        case PreviewLow360:  return 360;
        case PreviewMed480:  return 480;
        case PreviewHigh720: return 720;
        case PreviewFull:    return 1080;
        case PreviewAuto:
        default:             return 720;
    }
}

void MediaPlayer::syncVideoToPlayback (bool isViewingVideo, int maxDisplayWidth, bool highPriority, double audioLatencySec)
{
    spectrumOn.store (isViewingVideo, std::memory_order_relaxed);
    const int cappedWidth = maxWidthForPreview (previewQuality.load (std::memory_order_relaxed),
                                                maxDisplayWidth, highPriority);
    const auto now = juce::Time::currentTimeMillis();
    if (highPriority)
    {
        lastHighPriVideoSyncMs = now;
        video.setMaxDisplayWidth (cappedWidth);
    }
    else if (now - lastHighPriVideoSyncMs > 250)
    {
        video.setMaxDisplayWidth (cappedWidth);
    }
    if (! isViewingVideo)
        return;

    const auto tr = getActiveTrack();
    if (tr.has_value() && tr->hasVideo && videoOpen && videoTrackId == tr->id)
    {
        // Hot path (30x/s from the UI timer): skip the cache lookup, which stats and opens files.
        video.setTime (juce::jmax (effectiveTrimStart (*tr),
                                   playbackPosSec.load (std::memory_order_relaxed) - juce::jmax (0.0, audioLatencySec)));
        return;
    }
    const juce::File videoFile = (tr && tr->hasVideo) ? (tr->isStreamUrl ? StreamResolver::findCachedVideo (tr->streamUrl) : tr->file) : juce::File();
    if (! tr.has_value() || ! tr->hasVideo || ! videoFile.existsAsFile())
    {
        if (videoOpen)
        {
            video.close();
            videoOpen = false;
            videoTrackId.clear();
        }
        return;
    }

    const double t0 = effectiveTrimStart (*tr);
    const double syncTime = juce::jmax (t0, playbackPosSec.load (std::memory_order_relaxed) - juce::jmax (0.0, audioLatencySec));
    if (! videoOpen || videoTrackId != tr->id)
    {
        videoOpen = video.open (videoFile);
        videoTrackId = tr->id;
        if (videoOpen)
            video.seek (syncTime);
    }
    if (videoOpen)
        video.setTime (syncTime);
}

void MediaPlayer::clearLibrary()
{
    stop();
    {
        const juce::ScopedLock sl (lock);
        library.clear();
        playlists.clear();
        manualQueue.clear();
        shuffleOrder.clear();
        playHistory.clear();
        activeTrackId.clear();
        activePlaylistId = kAllPlaylistId;
    }
    notifyStateChanged();
}

void MediaPlayer::restoreState (std::vector<Track> tracks, std::vector<Playlist> pls,
                                std::vector<juce::String> queue, const juce::String& activePl,
                                const juce::String& activeTr)
{
    stop();
    {
        const juce::ScopedLock sl (lock);
        library = std::move (tracks);
        playlists = std::move (pls);
        manualQueue = std::move (queue);
        activePlaylistId = activePl.isEmpty() ? juce::String (kAllPlaylistId) : activePl;
        activeTrackId = activeTr;
        double initPos = 0.0;
        for (auto& t : library)
        {
            if (t.isStreamUrl)
            {
                t.allowPlaylistExpand = false;
                if (auto cached = StreamResolver::findCachedAudio (t.streamUrl); cached.existsAsFile())
                    loadCachedAnalysis (t, cached);
            }
            t.missing = (! t.isStreamUrl) && ! t.file.existsAsFile();
            if (! t.isStreamUrl)
                loadCachedAnalysis (t);
            if (t.id == activeTrackId)
                initPos = effectiveTrimStart (t);
            // Do NOT bulk-download all playlist web URLs on app startup; only resolve tracks missing metadata, or local files missing peaks.
            if ((t.isStreamUrl && StreamResolver::isWebPageUrl (t.streamUrl) && t.durationSec <= 0.0)
                || (! t.isStreamUrl && ! t.missing && (t.durationSec <= 0.0 || t.minPeaks.size() != kPeakBuckets || t.bpm <= 0.0)))
                analyzer->enqueue (t.id);
        }
        playbackPosSec.store (initPos, std::memory_order_relaxed);
        rebuildShuffleOrderLocked();
    }
    notifyStateChanged();
}

void MediaPlayer::notifyStateChanged()
{
    changeCounter.fetch_add (1, std::memory_order_release);
    if (onStateChanged && juce::MessageManager::getInstanceWithoutCreating() != nullptr)
    {
        auto cb = onStateChanged;
        juce::MessageManager::callAsync ([cb] { cb(); });
    }
}

void MediaPlayer::notifyError (const juce::String& message)
{
    if (message.isEmpty())
        return;
    if (onError && juce::MessageManager::getInstanceWithoutCreating() != nullptr)
    {
        auto cb = onError;
        juce::MessageManager::callAsync ([cb, message] { cb (message); });
    }
}

void MediaPlayer::enqueueAnalysisPriority (const juce::String& trackId)
{
    if (analyzer != nullptr)
        analyzer->enqueuePriority (trackId);
}

void MediaPlayer::enqueueAnalysisPrefetch (const juce::String& trackId)
{
    if (analyzer != nullptr)
        analyzer->enqueue (trackId);
}

void MediaPlayer::loadCachedAnalysis (Track& track, const juce::File& sourceFile)
{
    const auto& src = sourceFile.existsAsFile() ? sourceFile : track.file;
    if (! src.existsAsFile())
        return;
    const auto dir = getMediaCacheFolder();
    const auto key = cacheKeyForFile (src);
    const auto peakFile = dir.getChildFile (key + ".xml");
    if (peakFile.existsAsFile())
    {
        if (auto xml = juce::parseXML (peakFile))
        {
            track.durationSec = xml->getDoubleAttribute ("dur", track.durationSec);
            track.hasVideo    = xml->getBoolAttribute ("vid", track.hasVideo);
            track.videoWidth  = xml->getIntAttribute ("vw", track.videoWidth);
            track.videoHeight = xml->getIntAttribute ("vh", track.videoHeight);
            track.fps         = xml->getDoubleAttribute ("fps", track.fps);
            track.lufsGainDb  = (float) xml->getDoubleAttribute ("lufsGain", track.lufsGainDb);
            track.bpm         = xml->getDoubleAttribute ("bpm", track.bpm);
            if (track.title.isEmpty())  track.title  = xml->getStringAttribute ("title");
            if (track.artist.isEmpty()) track.artist = xml->getStringAttribute ("artist");
            if (track.album.isEmpty())  track.album  = xml->getStringAttribute ("album");

            juce::MemoryBlock mb;
            if (mb.fromBase64Encoding (xml->getStringAttribute ("peaks")) && mb.getSize() == (size_t) kPeakBuckets * 2 * sizeof (float))
            {
                const auto* f = static_cast<const float*> (mb.getData());
                track.minPeaks.assign (f, f + kPeakBuckets);
                track.maxPeaks.assign (f + kPeakBuckets, f + kPeakBuckets * 2);
                track.analysed = true;
            }
        }
    }
    const auto artFile = dir.getChildFile (key + ".png");
    if (artFile.existsAsFile() && ! track.artwork.isValid())
        track.artwork = juce::ImageFileFormat::loadFrom (artFile);
}

void MediaPlayer::saveCachedAnalysis (const Track& track, const juce::File& sourceFile)
{
    const auto& src = sourceFile.existsAsFile() ? sourceFile : track.file;
    if (! src.existsAsFile() || track.minPeaks.size() != kPeakBuckets)
        return;
    const auto dir = getMediaCacheFolder();
    if (! dir.createDirectory())
        return;
    const auto key = cacheKeyForFile (src);

    juce::XmlElement xml ("MediaCache");
    xml.setAttribute ("dur", track.durationSec);
    xml.setAttribute ("vid", track.hasVideo);
    xml.setAttribute ("vw", track.videoWidth);
    xml.setAttribute ("vh", track.videoHeight);
    xml.setAttribute ("fps", track.fps);
    xml.setAttribute ("lufsGain", (double) track.lufsGainDb);
    if (track.bpm > 0.0)
        xml.setAttribute ("bpm", track.bpm);
    xml.setAttribute ("title", track.title);
    xml.setAttribute ("artist", track.artist);
    xml.setAttribute ("album", track.album);

    juce::MemoryBlock mb ((size_t) kPeakBuckets * 2 * sizeof (float));
    auto* f = static_cast<float*> (mb.getData());
    std::copy (track.minPeaks.begin(), track.minPeaks.end(), f);
    std::copy (track.maxPeaks.begin(), track.maxPeaks.end(), f + kPeakBuckets);
    xml.setAttribute ("peaks", mb.toBase64Encoding());
    xml.writeTo (dir.getChildFile (key + ".xml"));

    if (track.artwork.isValid())
    {
        const auto artFile = dir.getChildFile (key + ".png");
        if (! artFile.existsAsFile())
        {
            juce::FileOutputStream out (artFile);
            if (out.openedOk())
                juce::PNGImageFormat().writeImageToStream (track.artwork, out);
        }
    }
}
