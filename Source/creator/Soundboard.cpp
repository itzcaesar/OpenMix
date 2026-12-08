#include "creator/Soundboard.h"
#include "creator/MediaDecode.h"
#include <cmath>

double Soundboard::effectiveSeconds (const PadInfo& info) noexcept
{
    if (info.seconds <= 0.0)
        return 0.0;
    const double s0 = juce::jlimit (0.0, info.seconds * 0.99, info.trimStartSec);
    const double s1 = (info.trimEndSec <= 0.0 || info.trimEndSec > info.seconds)
                        ? info.seconds
                        : juce::jlimit (s0 + juce::jmin (0.01, info.seconds * 0.01), info.seconds, info.trimEndSec);
    const double baseSpeed = (double) juce::jlimit (0.25f, 2.0f, info.speed);
    if (info.regions.empty() || s1 <= s0)
        return std::max (0.0, s1 - s0) / baseSpeed;

    std::vector<double> cuts { s0, s1 };
    for (const auto& r : info.regions)
    {
        if (r.endSec > s0 && r.startSec < s1 && r.endSec > r.startSec)
        {
            cuts.push_back (juce::jlimit (s0, s1, r.startSec));
            cuts.push_back (juce::jlimit (s0, s1, r.endSec));
        }
    }
    std::sort (cuts.begin(), cuts.end());
    cuts.erase (std::unique (cuts.begin(), cuts.end(), [] (double a, double b) { return std::abs (a - b) < 1.0e-6; }), cuts.end());

    double total = 0.0;
    for (size_t i = 0; i + 1 < cuts.size(); ++i)
    {
        const double mid = 0.5 * (cuts[i] + cuts[i + 1]);
        double mul = 1.0;
        for (const auto& r : info.regions)
            if (mid >= r.startSec && mid <= r.endSec && r.endSec > r.startSec)
                mul = (double) juce::jlimit (0.25f, 4.0f, r.speed);
        const double segRate = juce::jlimit (0.25, 4.0, baseSpeed * mul);
        total += (cuts[i + 1] - cuts[i]) / segRate;
    }
    return total;
}

Soundboard::Soundboard()
{
    formats.registerBasicFormats();   // WAV, AIFF, FLAC, Ogg Vorbis, MP3 (JUCE_USE_MP3AUDIOFORMAT)
    busOn[0].store (true);            // A1: you hear it
    busOn[3].store (true);            // B1: your stream/call hears it
    gain.setCurrentAndTargetValue (1.0f);
    previewGain.setCurrentAndTargetValue (1.0f);
}

void Soundboard::syncPadAtomics (Pad& pad) noexcept
{
    const double dur = pad.info.seconds;
    if (dur > 1.0e-4)
    {
        const double s0 = juce::jlimit (0.0, dur * 0.99, pad.info.trimStartSec);
        const double rawEnd = pad.info.trimEndSec <= 0.0 ? dur : pad.info.trimEndSec;
        const double s1 = juce::jlimit (s0 + juce::jmin (0.005, dur * 0.01), dur, rawEnd);
        pad.trimStartNorm.store ((float) (s0 / dur), std::memory_order_relaxed);
        pad.trimEndNorm.store   ((float) (s1 / dur), std::memory_order_relaxed);
    }
    else
    {
        pad.trimStartNorm.store (0.0f, std::memory_order_relaxed);
        pad.trimEndNorm.store   (1.0f, std::memory_order_relaxed);
    }
    pad.fadeInMs.store  (juce::jlimit (0.0f, 2000.0f, pad.info.fadeInMs),  std::memory_order_relaxed);
    pad.fadeOutMs.store (juce::jlimit (0.0f, 2000.0f, pad.info.fadeOutMs), std::memory_order_relaxed);
    pad.pitchRatio.store (std::pow (2.0f, juce::jlimit (-12.0f, 12.0f, pad.info.pitchSemitones) / 12.0f),
                          std::memory_order_relaxed);
    pad.speedRatio.store (juce::jlimit (0.25f, 2.0f, pad.info.speed), std::memory_order_relaxed);
    pad.reversed.store   (pad.info.reversed, std::memory_order_relaxed);
    pad.customBuses.store (pad.info.customBuses, std::memory_order_relaxed);
    pad.busMask.store     (pad.info.busMask, std::memory_order_relaxed);
    pad.duckTarget.store  (pad.info.duckTarget, std::memory_order_relaxed);
    pad.duckDb.store      (juce::jlimit (-24.0f, -3.0f, pad.info.duckDb), std::memory_order_relaxed);

    const int nextTbl = pad.nextRegionSlot;
    pad.nextRegionSlot = (pad.nextRegionSlot + 1) % 2;
    if (dur > 1.0e-4 && ! pad.info.regions.empty())
    {
        if (pad.regionTables[(size_t) nextTbl] == nullptr)
            pad.regionTables[(size_t) nextTbl] = std::make_unique<Pad::RegionTable>();
        auto& tbl = *pad.regionTables[(size_t) nextTbl];
        tbl.count = 0;
        for (const auto& r : pad.info.regions)
        {
            if (tbl.count >= maxRegions)
                break;
            if (r.endSec <= r.startSec + 1.0e-3)
                continue;
            auto& dst = tbl.items[(size_t) tbl.count++];
            dst.startNorm  = (float) juce::jlimit (0.0, 1.0, r.startSec / dur);
            dst.endNorm    = (float) juce::jlimit (0.0, 1.0, r.endSec / dur);
            dst.speed      = juce::jlimit (0.25f, 4.0f, r.speed);
            dst.pitchRatio = std::pow (2.0f, juce::jlimit (-12.0f, 12.0f, r.pitchSemitones) / 12.0f);
        }
        pad.activeRegionTable.store (tbl.count > 0 ? &tbl : nullptr, std::memory_order_release);
    }
    else
    {
        pad.activeRegionTable.store (nullptr, std::memory_order_release);
    }
}

void Soundboard::makePlayable (Pad& pad, double targetRate)
{
    juce::AudioBuffer<float> out;
    const bool hasAudio = pad.original.getNumSamples() > 0 && pad.originalRate > 0.0 && targetRate > 0.0;
    if (hasAudio)
    {
        const double ratio = pad.originalRate / targetRate;
        const int srcLen = pad.original.getNumSamples();
        const int outLen = juce::jmax (1, (int) std::ceil (srcLen / ratio));
        out.setSize (2, outLen);
        out.clear();

        // Zero-pad a scratch copy of the source channel so WindowedSincInterpolator
        // never reads past the buffer end, even on very short clips (< 8 samples).
        juce::HeapBlock<float> padded;
        const bool needResample = std::abs (ratio - 1.0) >= 1.0e-9;
        const int paddedLen = srcLen + 32;
        if (needResample)
            padded.calloc ((size_t) paddedLen);

        for (int c = 0; c < 2; ++c)
        {
            const int src = juce::jmin (c, pad.original.getNumChannels() - 1);   // mono files: both sides
            if (! needResample)
            {
                out.copyFrom (c, 0, pad.original, src, 0, juce::jmin (outLen, srcLen));
            }
            else
            {
                juce::FloatVectorOperations::copy (padded.get(), pad.original.getReadPointer (src), srcLen);
                juce::WindowedSincInterpolator interp;
                interp.process (ratio, padded.get(), out.getWritePointer (c), outLen);
            }
        }
    }

    const int slot = pad.nextWriteSlot;
    pad.nextWriteSlot = (pad.nextWriteSlot + 1) % kClipSlots;
    std::swap (pad.clipSlots[(size_t) slot], out);
    pad.activeSlot.store (hasAudio ? slot : -1, std::memory_order_release);
    pad.clipEpoch.fetch_add (1, std::memory_order_release);
    pad.playingFlag.store (false, std::memory_order_relaxed);
    pad.progress.store (0.0f, std::memory_order_relaxed);
}

bool Soundboard::decodeToPad (Pad& pad, const juce::File& file, juce::String& error)
{
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    if (reader == nullptr)
        reader = createMediaFoundationReader (file);
    if (reader == nullptr)
    {
        error = file.getFileName() + " isn't an audio file OpenMix can read (WAV, MP3, FLAC, Ogg, AIFF or AAC).";
        return false;
    }

    if (reader->sampleRate <= 0.0 || reader->lengthInSamples <= 0)
    {
        error = file.getFileName() + " contains no readable audio samples.";
        return false;
    }

    const auto maxSamples = (juce::int64) (reader->sampleRate * maxSeconds);
    if (reader->lengthInSamples > maxSamples)
    {
        error = file.getFileName() + " is longer than " + juce::String ((int) maxSeconds) + " seconds.";
        return false;
    }

    juce::AudioBuffer<float> decoded ((int) juce::jlimit (1u, 2u, reader->numChannels), (int) reader->lengthInSamples);
    if (! reader->read (&decoded, 0, (int) reader->lengthInSamples, 0, true, decoded.getNumChannels() > 1))
    {
        error = file.getFileName() + " failed to decode audio.";
        return false;
    }

    const juce::ScopedLock sl (metaLock);
    pad.original = std::move (decoded);
    pad.originalRate = reader->sampleRate;
    pad.info.file = file.getFullPathName();
    pad.info.name = file.getFileNameWithoutExtension();
    pad.info.seconds = reader->lengthInSamples / reader->sampleRate;
    pad.info.trimStartSec = 0.0;
    pad.info.trimEndSec = 0.0;
    pad.info.fadeInMs = 0.0f;
    pad.info.fadeOutMs = 0.0f;
    pad.info.pitchSemitones = 0.0f;
    pad.info.speed = 1.0f;
    pad.info.reversed = false;
    pad.info.regions.clear();
    syncPadAtomics (pad);

    makePlayable (pad, rate);
    return true;
}

bool Soundboard::loadPad (int index, const juce::File& file, juce::String& error)
{
    if (! juce::isPositiveAndBelow (index, numPads))
        return false;

    juce::String oldFile;
    {
        const juce::ScopedLock sl (metaLock);
        oldFile = pads[(size_t) index].info.file;
    }
    const bool ok = decodeToPad (pads[(size_t) index], file, error);
    if (ok && oldFile.isNotEmpty() && oldFile != file.getFullPathName())
    {
        const juce::File oldF (oldFile);
        if (oldF.getParentDirectory().getFileName() == "SoundboardSlices" && oldF.getFileName().startsWith ("slice_"))
        {
            const juce::ScopedLock sl (metaLock);
            bool usedElsewhere = false;
            for (const auto& p : pads)
                if (p.info.file == oldFile) { usedElsewhere = true; break; }
            if (! usedElsewhere)
                oldF.deleteFile();
        }
    }
    return ok;
}

bool Soundboard::previewFile (const juce::File& file, juce::String& error)
{
    if (! decodeToPad (previewPad, file, error))
        return false;

    previewPad.mode.store (OneShot);
    previewPad.gainLin.store (1.0f);
    previewPad.command.store (1, std::memory_order_release);
    return true;
}

void Soundboard::stopPreview()
{
    if (isPreviewPlaying())
        previewPad.command.store (2, std::memory_order_release);
}

void Soundboard::clearPad (int index)
{
    if (! juce::isPositiveAndBelow (index, numPads))
        return;

    juce::String oldFile;
    {
        const juce::ScopedLock sl (metaLock);
        auto& pad = pads[(size_t) index];
        oldFile = pad.info.file;
        pad.original.setSize (0, 0);
        pad.originalRate = 0.0;
        pad.info = {};
        pad.gainLin.store (1.0f);
        pad.mode.store (OneShot);
        syncPadAtomics (pad);
        makePlayable (pad, rate);
    }
    if (oldFile.isNotEmpty())
    {
        const juce::File oldF (oldFile);
        if (oldF.getParentDirectory().getFileName() == "SoundboardSlices" && oldF.getFileName().startsWith ("slice_"))
        {
            const juce::ScopedLock sl (metaLock);
            bool usedElsewhere = false;
            for (const auto& p : pads)
                if (p.info.file == oldFile) { usedElsewhere = true; break; }
            if (! usedElsewhere)
                oldF.deleteFile();
        }
    }
}

void Soundboard::setPadVolume (int index, float db)
{
    if (! juce::isPositiveAndBelow (index, numPads))
        return;
    const juce::ScopedLock sl (metaLock);
    auto& pad = pads[(size_t) index];
    pad.info.volumeDb = juce::jlimit (-60.0f, 12.0f, db);
    pad.gainLin.store (juce::Decibels::decibelsToGain (pad.info.volumeDb, -60.0f));
}

void Soundboard::setPadMode (int index, int mode)
{
    if (! juce::isPositiveAndBelow (index, numPads))
        return;
    const juce::ScopedLock sl (metaLock);
    auto& pad = pads[(size_t) index];
    pad.info.mode = juce::jlimit (0, numModes - 1, mode);
    pad.mode.store (pad.info.mode);
}

void Soundboard::setPadColour (int index, int colour)
{
    if (! juce::isPositiveAndBelow (index, numPads))
        return;
    const juce::ScopedLock sl (metaLock);
    pads[(size_t) index].info.colour = colour;
}

void Soundboard::setPadTrim (int index, double startSec, double endSec)
{
    if (! juce::isPositiveAndBelow (index, numPads))
        return;
    const juce::ScopedLock sl (metaLock);
    auto& pad = pads[(size_t) index];
    const double dur = pad.info.seconds;
    if (dur <= 0.0)
    {
        pad.info.trimStartSec = std::max (0.0, startSec);
        pad.info.trimEndSec = std::max (0.0, endSec);
    }
    else
    {
        pad.info.trimStartSec = juce::jlimit (0.0, dur * 0.99, startSec);
        pad.info.trimEndSec   = endSec <= 0.0 ? 0.0 : juce::jlimit (pad.info.trimStartSec + juce::jmin (0.01, dur * 0.01), dur, endSec);
    }
    syncPadAtomics (pad);
}

void Soundboard::setPadFades (int index, float fadeInMsVal, float fadeOutMsVal)
{
    if (! juce::isPositiveAndBelow (index, numPads))
        return;
    const juce::ScopedLock sl (metaLock);
    auto& pad = pads[(size_t) index];
    pad.info.fadeInMs  = juce::jlimit (0.0f, 2000.0f, fadeInMsVal);
    pad.info.fadeOutMs = juce::jlimit (0.0f, 2000.0f, fadeOutMsVal);
    syncPadAtomics (pad);
}

void Soundboard::setPadPitch (int index, float semitones)
{
    if (! juce::isPositiveAndBelow (index, numPads))
        return;
    const juce::ScopedLock sl (metaLock);
    auto& pad = pads[(size_t) index];
    pad.info.pitchSemitones = juce::jlimit (-12.0f, 12.0f, semitones);
    syncPadAtomics (pad);
}

void Soundboard::setPadSpeed (int index, float speedVal)
{
    if (! juce::isPositiveAndBelow (index, numPads))
        return;
    const juce::ScopedLock sl (metaLock);
    auto& pad = pads[(size_t) index];
    pad.info.speed = juce::jlimit (0.25f, 2.0f, speedVal);
    syncPadAtomics (pad);
}

void Soundboard::setPadReversed (int index, bool rev)
{
    if (! juce::isPositiveAndBelow (index, numPads))
        return;
    const juce::ScopedLock sl (metaLock);
    auto& pad = pads[(size_t) index];
    pad.info.reversed = rev;
    syncPadAtomics (pad);
}

void Soundboard::setPadRegions (int index, const std::vector<PadInfo::Region>& regions)
{
    if (! juce::isPositiveAndBelow (index, numPads))
        return;
    const juce::ScopedLock sl (metaLock);
    auto& pad = pads[(size_t) index];
    pad.info.regions.clear();
    const double dur = pad.info.seconds;
    for (const auto& r : regions)
    {
        if ((int) pad.info.regions.size() >= maxRegions)
            break;
        PadInfo::Region clean = r;
        if (dur > 0.0)
        {
            clean.startSec = juce::jlimit (0.0, dur, r.startSec);
            clean.endSec   = juce::jlimit (clean.startSec, dur, r.endSec);
        }
        clean.speed = juce::jlimit (0.25f, 4.0f, r.speed);
        clean.pitchSemitones = juce::jlimit (-12.0f, 12.0f, r.pitchSemitones);
        if (clean.endSec > clean.startSec + 1.0e-3)
            pad.info.regions.push_back (clean);
    }
    syncPadAtomics (pad);
}

void Soundboard::setPadBuses (int index, bool custom, uint32_t mask)
{
    if (! juce::isPositiveAndBelow (index, numPads))
        return;
    const juce::ScopedLock sl (metaLock);
    auto& pad = pads[(size_t) index];
    pad.info.customBuses = custom;
    pad.info.busMask = mask & ((1u << kNumBuses) - 1u);
    syncPadAtomics (pad);
}

void Soundboard::setPadDuck (int index, int target, float duckDb)
{
    if (! juce::isPositiveAndBelow (index, numPads))
        return;
    const juce::ScopedLock sl (metaLock);
    auto& pad = pads[(size_t) index];
    pad.info.duckTarget = (target == -2 || juce::isPositiveAndBelow (target, kNumStrips)) ? target : -1;
    pad.info.duckDb = juce::jlimit (-24.0f, -3.0f, duckDb);
    syncPadAtomics (pad);
}

void Soundboard::getStripDuckGains (std::array<float, kNumStrips>& outGains, int talkStrip) const noexcept
{
    outGains.fill (1.0f);
    for (const auto& pad : pads)
    {
        const bool isStarting = pad.command.load (std::memory_order_relaxed) == 1;
        const bool isActive = pad.playingFlag.load (std::memory_order_relaxed) || isStarting;
        if (! isActive)
            continue;
        const int tgt = pad.duckTarget.load (std::memory_order_relaxed);
        if (tgt == -1)
            continue;
        const float g = juce::Decibels::decibelsToGain (pad.duckDb.load (std::memory_order_relaxed), -60.0f);
        if (tgt == -2)
        {
            for (int s = 0; s < kNumStrips; ++s)
                if (s != talkStrip)
                    outGains[(size_t) s] = juce::jmin (outGains[(size_t) s], g);
        }
        else if (juce::isPositiveAndBelow (tgt, kNumStrips))
        {
            outGains[(size_t) tgt] = juce::jmin (outGains[(size_t) tgt], g);
        }
    }
}

float Soundboard::normalizePad (int index, float targetDbfs)
{
    if (! juce::isPositiveAndBelow (index, numPads))
        return 0.0f;
    const juce::ScopedLock sl (metaLock);
    auto& pad = pads[(size_t) index];
    const int total = pad.original.getNumSamples();
    const int chs = pad.original.getNumChannels();
    if (total <= 0 || chs <= 0)
        return pad.info.volumeDb;

    const float t0 = pad.trimStartNorm.load (std::memory_order_relaxed);
    const float t1 = pad.trimEndNorm.load (std::memory_order_relaxed);
    const int s0 = juce::jlimit (0, total - 1, (int) std::floor (t0 * (float) total));
    const int s1 = juce::jlimit (s0 + 1, total, (int) std::ceil (t1 * (float) total));

    float peak = 0.0f;
    for (int c = 0; c < chs; ++c)
    {
        const auto range = juce::FloatVectorOperations::findMinAndMax (pad.original.getReadPointer (c) + s0, s1 - s0);
        peak = juce::jmax (peak, -range.getStart(), range.getEnd());
    }
    if (peak <= 1.0e-6f)
        return pad.info.volumeDb;

    const float peakDb = juce::Decibels::gainToDecibels (peak, -60.0f);
    const float newDb = juce::jlimit (-60.0f, 12.0f, targetDbfs - peakDb);
    pad.info.volumeDb = newDb;
    pad.gainLin.store (juce::Decibels::decibelsToGain (newDb, -60.0f));
    return newDb;
}

bool Soundboard::getWaveformPeaks (int index, std::vector<float>& minPeaks, std::vector<float>& maxPeaks, int numPoints) const
{
    minPeaks.clear();
    maxPeaks.clear();
    if (! juce::isPositiveAndBelow (index, numPads) || numPoints <= 0)
        return false;

    const juce::ScopedLock sl (metaLock);
    const auto& orig = pads[(size_t) index].original;
    const int total = orig.getNumSamples();
    const int chs = orig.getNumChannels();
    if (total <= 0 || chs <= 0)
        return false;

    minPeaks.assign ((size_t) numPoints, 0.0f);
    maxPeaks.assign ((size_t) numPoints, 0.0f);
    const float* ch0 = orig.getReadPointer (0);
    const float* ch1 = chs > 1 ? orig.getReadPointer (1) : nullptr;

    for (int p = 0; p < numPoints; ++p)
    {
        const int s0 = (int) ((int64_t) p * total / numPoints);
        const int s1 = juce::jmax (s0 + 1, (int) ((int64_t) (p + 1) * total / numPoints));
        float lo = 1.0f, hi = -1.0f;
        const int stride = juce::jmax (1, (s1 - s0) / 64);
        for (int i = s0; i < juce::jmin (total, s1); i += stride)
        {
            const float v = ch1 != nullptr ? 0.5f * (ch0[i] + ch1[i]) : ch0[i];
            lo = juce::jmin (lo, v);
            hi = juce::jmax (hi, v);
        }
        minPeaks[(size_t) p] = lo <= hi ? lo : 0.0f;
        maxPeaks[(size_t) p] = lo <= hi ? hi : 0.0f;
    }
    return true;
}

void Soundboard::renamePad (int index, const juce::String& name)
{
    if (! juce::isPositiveAndBelow (index, numPads))
        return;
    const juce::ScopedLock sl (metaLock);
    pads[(size_t) index].info.name = name;
}

Soundboard::PadInfo Soundboard::getPadInfo (int index) const
{
    if (! juce::isPositiveAndBelow (index, numPads))
        return {};
    const juce::ScopedLock sl (metaLock);
    return pads[(size_t) index].info;
}

void Soundboard::trigger (int index)
{
    if (! juce::isPositiveAndBelow (index, numPads))
        return;

    auto& pad = pads[(size_t) index];
    const bool activelyPlaying = pad.playingFlag.load (std::memory_order_relaxed)
                              && ! pad.stoppingFlag.load (std::memory_order_relaxed);
    const int cmd = (pad.mode.load (std::memory_order_relaxed) != Restart && activelyPlaying) ? 2 : 1;
    pad.stoppingFlag.store (cmd == 2, std::memory_order_relaxed);
    pad.command.store (cmd, std::memory_order_release);
}

void Soundboard::release (int index)
{
    if (juce::isPositiveAndBelow (index, numPads) && pads[(size_t) index].mode.load() == Hold)
        pads[(size_t) index].command.store (2, std::memory_order_release);
}

void Soundboard::stopAll()
{
    for (auto& pad : pads)
        if (pad.playingFlag.load())
            pad.command.store (2, std::memory_order_release);
    stopPreview();
}

void Soundboard::prepare (double sampleRate)
{
    const juce::ScopedLock sl (metaLock);
    gain.reset (sampleRate, 0.02);
    previewGain.reset (sampleRate, 0.02);
    rmsMeterL.prepare (sampleRate);
    rmsMeterR.prepare (sampleRate);
    if (std::abs (sampleRate - rate) > 0.5)
    {
        rate = sampleRate;
        atomicRate.store (sampleRate, std::memory_order_release);
        for (auto& pad : pads)
            makePlayable (pad, rate);
        makePlayable (previewPad, rate);
    }
    rate = sampleRate;
    atomicRate.store (sampleRate, std::memory_order_release);
}

bool Soundboard::hasActivePads() const noexcept
{
    if (gain.isSmoothing())
        return true;
    for (const auto& pad : pads)
        if (pad.playing || pad.command.load (std::memory_order_relaxed) != 0
            || pad.clipEpoch.load (std::memory_order_relaxed) != pad.audioSeenEpoch)
            return true;
    return false;
}

bool Soundboard::hasActivePreview() const noexcept
{
    return previewGain.isSmoothing()
        || previewPad.playing
        || previewPad.command.load (std::memory_order_relaxed) != 0
        || previewPad.clipEpoch.load (std::memory_order_relaxed) != previewPad.audioSeenEpoch;
}

bool Soundboard::renderPad (Pad& pad, float* left, float* right, int numSamples) noexcept
{
    // Lock-free read-only fast exit when pad is completely idle (avoids LOCK XCHG + floor/ceil on 33 pads/block).
    const uint32_t curEpoch = pad.clipEpoch.load (std::memory_order_acquire);
    if (! pad.playing && curEpoch == pad.audioSeenEpoch && pad.command.load (std::memory_order_relaxed) == 0)
        return false;

    const double curRate = std::max (8000.0, atomicRate.load (std::memory_order_relaxed));
    const int stopFadeSamples = juce::jmax (1, (int) (curRate * 0.005));   // 5 ms anti-click stop fade

    if (curEpoch != pad.audioSeenEpoch)
    {
        pad.audioSeenEpoch = curEpoch;
        pad.playPos = 0.0;
        pad.grainPhase = 0.0;
        pad.fadeOut = 0;
        pad.playing = false;
    }

    const int slot = pad.activeSlot.load (std::memory_order_acquire);
    const auto* clip = (slot >= 0 && slot < kClipSlots) ? &pad.clipSlots[(size_t) slot] : nullptr;
    const int totalLen = (clip != nullptr) ? clip->getNumSamples() : 0;

    const float t0 = juce::jlimit (0.0f, 0.999f, pad.trimStartNorm.load (std::memory_order_relaxed));
    const float t1 = juce::jlimit (t0 + 0.0005f, 1.0f, pad.trimEndNorm.load (std::memory_order_relaxed));
    const int regStart = totalLen > 0 ? juce::jlimit (0, totalLen - 1, (int) std::floor (t0 * (float) totalLen)) : 0;
    const int regEnd   = totalLen > 0 ? juce::jlimit (regStart + 1, totalLen, (int) std::ceil (t1 * (float) totalLen)) : 0;
    const double regLen = (double) juce::jmax (1, regEnd - regStart);
    const bool rev = pad.reversed.load (std::memory_order_relaxed);
    const double startPos = rev ? (double) (regEnd - 1) : (double) regStart;

    if (const int cmd = pad.command.exchange (0, std::memory_order_acq_rel); cmd == 1)
    {
        pad.playPos = startPos;
        pad.grainPhase = 0.0;
        pad.fadeOut = 0;
        pad.stoppingFlag.store (false, std::memory_order_relaxed);
        pad.playing = (totalLen > 0 && regEnd > regStart);
    }
    else if (cmd == 2 && pad.playing && pad.fadeOut == 0)
    {
        pad.fadeOut = stopFadeSamples;
        pad.stoppingFlag.store (true, std::memory_order_relaxed);
    }

    if (! pad.playing || totalLen <= 0 || clip == nullptr)
    {
        pad.playing = false;
        pad.stoppingFlag.store (false, std::memory_order_relaxed);
        pad.playingFlag.store (false, std::memory_order_relaxed);
        pad.progress.store (0.0f, std::memory_order_relaxed);
        return false;
    }

    const float padGain = pad.gainLin.load (std::memory_order_relaxed);
    const bool loop = pad.mode.load (std::memory_order_relaxed) == Loop;
    const double basePitch = (double) juce::jlimit (0.5f, 2.0f, pad.pitchRatio.load (std::memory_order_relaxed));
    const double baseSpeed = (double) juce::jlimit (0.25f, 2.0f, pad.speedRatio.load (std::memory_order_relaxed));
    const auto* rt = pad.activeRegionTable.load (std::memory_order_acquire);
    const bool hasRegions = (rt != nullptr && rt->count > 0);
    const double dir = rev ? -1.0 : 1.0;
    const double fadeInSamps  = (double) pad.fadeInMs.load  (std::memory_order_relaxed) * 0.001 * curRate;
    const double fadeOutSamps = (double) pad.fadeOutMs.load (std::memory_order_relaxed) * 0.001 * curRate;

    const float* srcL = clip->getReadPointer (0);
    const float* srcR = clip->getReadPointer (1);
    const double loopFade = (loop && regLen >= 64.0)
                          ? juce::jmin (curRate * 0.015, regLen * 0.25)
                          : 0.0;

    // Vectorized fast-path when unpitched, 1.0x speed, forward, no regions, no fades active, non-looping (or tiny), and integer-aligned
    if (! rev && ! hasRegions && loopFade < 8.0 && std::abs (baseSpeed - 1.0) < 1.0e-5 && std::abs (basePitch - 1.0) < 1.0e-5
        && fadeInSamps < 1.0 && fadeOutSamps < 1.0 && pad.fadeOut == 0
        && std::abs (pad.playPos - std::round (pad.playPos)) < 1.0e-6)
    {
        int posInt = juce::jlimit (regStart, regEnd, (int) std::llround (pad.playPos));
        int done = 0;
        while (done < numSamples && pad.playing)
        {
            const int n = juce::jmin (numSamples - done, regEnd - posInt);
            if (n > 0)
            {
                juce::FloatVectorOperations::addWithMultiply (left + done,  srcL + posInt, padGain, n);
                juce::FloatVectorOperations::addWithMultiply (right + done, srcR + posInt, padGain, n);
                posInt += n;
                done += n;
            }
            if (posInt >= regEnd)
            {
                if (loop)
                    posInt = regStart;
                else
                    pad.playing = false;
            }
        }
        pad.playPos = (double) posInt;
    }
    else
    {
        pad.playPos = juce::jlimit ((double) regStart, (double) (regEnd - 1), pad.playPos);
        const double grainLen = juce::jmax (64.0, curRate * 0.045);
        const double grainStep = 1.0 / grainLen;
        const double smoothAlpha = juce::jmin (1.0, 1.0 / (0.006 * curRate));
        constexpr double twoPi = 6.28318530717958647692;

        auto regionParamsAt = [&] (double pos, double& outSpeed, double& outPitch) noexcept
        {
            outSpeed = baseSpeed;
            outPitch = basePitch;
            if (! hasRegions || totalLen <= 0)
                return;
            const float norm = (float) (pos / (double) totalLen);
            for (int r = rt->count - 1; r >= 0; --r)
            {
                const auto& item = rt->items[(size_t) r];
                if (norm >= item.startNorm && norm <= item.endNorm)
                {
                    outSpeed = juce::jlimit (0.25, 4.0, baseSpeed * (double) item.speed);
                    outPitch = juce::jlimit (0.25, 4.0, basePitch * (double) item.pitchRatio);
                    return;
                }
            }
        };

        if (pad.fadeOut == 0 && (pad.playPos == startPos))
            regionParamsAt (pad.playPos, pad.smoothSpeed, pad.smoothPitch);

        auto readInterp = [&] (double pos, float& outL, float& outR) noexcept
        {
            const double clamped = juce::jlimit ((double) regStart, (double) (regEnd - 1), pos);
            const int i0 = juce::jlimit (0, totalLen - 1, (int) clamped);
            const int i1 = juce::jmin (totalLen - 1, i0 + 1);
            const float frac = (float) juce::jlimit (0.0, 1.0, clamped - (double) i0);
            outL = srcL[i0] + frac * (srcL[i1] - srcL[i0]);
            outR = srcR[i0] + frac * (srcR[i1] - srcR[i0]);
        };

        for (int i = 0; i < numSamples && pad.playing; ++i)
        {
            double targetSpeed = baseSpeed, targetPitch = basePitch;
            if (hasRegions)
            {
                regionParamsAt (pad.playPos, targetSpeed, targetPitch);
                pad.smoothSpeed += smoothAlpha * (targetSpeed - pad.smoothSpeed);
                pad.smoothPitch += smoothAlpha * (targetPitch - pad.smoothPitch);
            }
            else
            {
                pad.smoothSpeed = baseSpeed;
                pad.smoothPitch = basePitch;
            }
            const double speed = pad.smoothSpeed;
            const double pitchFactor = pad.smoothPitch;
            const double grainDelta = dir * (pitchFactor - speed);

            float sL = 0.0f, sR = 0.0f;
            if (std::abs (grainDelta) < 1.0e-4)
            {
                readInterp (pad.playPos, sL, sR);
            }
            else
            {
                const double phA = pad.grainPhase;
                double phB = phA + 0.5;
                if (phB >= 1.0) phB -= 1.0;

                const float wA = 0.5f * (1.0f - (float) std::cos (twoPi * phA));
                const float wB = 1.0f - wA;

                float aL = 0.0f, aR = 0.0f, bL = 0.0f, bR = 0.0f;
                readInterp (pad.playPos + (phA - 0.5) * grainLen * grainDelta, aL, aR);
                readInterp (pad.playPos + (phB - 0.5) * grainLen * grainDelta, bL, bR);
                sL = aL * wA + bL * wB;
                sR = aR * wA + bR * wB;

                pad.grainPhase += grainStep;
                if (pad.grainPhase >= 1.0)
                    pad.grainPhase -= 1.0;
            }

            if (loopFade >= 8.0)
            {
                if (! rev && pad.playPos >= (double) regEnd - loopFade)
                {
                    const double offsetIntoFade = pad.playPos - ((double) regEnd - loopFade);
                    const float t = juce::jlimit (0.0f, 1.0f, (float) (offsetIntoFade / loopFade));
                    float mL = 0.0f, mR = 0.0f;
                    readInterp ((double) regStart + offsetIntoFade, mL, mR);
                    sL += (mL - sL) * t;
                    sR += (mR - sR) * t;
                }
                else if (rev && pad.playPos <= (double) regStart + loopFade)
                {
                    const double offsetIntoFade = ((double) regStart + loopFade) - pad.playPos;
                    const float t = juce::jlimit (0.0f, 1.0f, (float) (offsetIntoFade / loopFade));
                    float mL = 0.0f, mR = 0.0f;
                    readInterp ((double) (regEnd - 1) - offsetIntoFade, mL, mR);
                    sL += (mL - sL) * t;
                    sR += (mR - sR) * t;
                }
            }

            const double elapsedOut = (rev ? (double) (regEnd - 1) - pad.playPos : pad.playPos - (double) regStart) / speed;
            const double remainOut  = (rev ? pad.playPos - (double) regStart : (double) (regEnd - 1) - pad.playPos) / speed;
            float env = 1.0f;
            if (fadeInSamps >= 1.0)
                env = juce::jmin (env, (float) (elapsedOut / fadeInSamps));
            if (fadeOutSamps >= 1.0)
                env = juce::jmin (env, (float) (remainOut / fadeOutSamps));

            bool stopAfter = false;
            if (pad.fadeOut > 0)
            {
                env *= (float) pad.fadeOut / (float) stopFadeSamples;
                if (--pad.fadeOut == 0)
                    stopAfter = true;
            }
            env = juce::jlimit (0.0f, 1.0f, env);

            left[i]  += sL * (padGain * env);
            right[i] += sR * (padGain * env);

            pad.playPos += dir * speed;
            if (stopAfter)
            {
                pad.playing = false;
                break;
            }
            if (! rev && pad.playPos >= (double) regEnd)
            {
                if (loop)
                {
                    const double fadeLen = loopFade >= 8.0 ? loopFade : 0.0;
                    const double period  = juce::jmax (1.0, regLen - fadeLen);
                    pad.playPos = (double) regStart + fadeLen + std::fmod (pad.playPos - (double) regEnd, period);
                }
                else
                    pad.playing = false;
            }
            else if (rev && pad.playPos < (double) regStart)
            {
                if (loop)
                {
                    const double fadeLen = loopFade >= 8.0 ? loopFade : 0.0;
                    const double period  = juce::jmax (1.0, regLen - fadeLen);
                    pad.playPos = (double) (regEnd - 1) - fadeLen - std::fmod ((double) regStart - pad.playPos, period);
                }
                else
                    pad.playing = false;
            }
        }
    }

    pad.playingFlag.store (pad.playing, std::memory_order_relaxed);
    if (! pad.playing)
        pad.stoppingFlag.store (false, std::memory_order_relaxed);
    const float prog = pad.playing
                     ? (float) juce::jlimit (0.0, 1.0, (rev ? ((double) (regEnd - 1) - pad.playPos) : (pad.playPos - (double) regStart)) / regLen)
                     : 0.0f;
    pad.progress.store (prog, std::memory_order_relaxed);
    return true;
}

bool Soundboard::render (float* left, float* right, int numSamples) noexcept
{
    bool any = false;
    for (auto& pad : pads)
        any = renderPad (pad, left, right, numSamples) || any;

    if (! any)
    {
        gain.setTargetValue (juce::Decibels::decibelsToGain (volumeDb.load (std::memory_order_relaxed), -60.0f));
        gain.skip (numSamples);
        return false;
    }

    gain.setTargetValue (juce::Decibels::decibelsToGain (volumeDb.load (std::memory_order_relaxed), -60.0f));
    if (gain.isSmoothing())
    {
        for (int i = 0; i < numSamples; ++i)
        {
            const float g = gain.getNextValue();
            left[i] *= g;
            right[i] *= g;
        }
    }
    else if (const float g = gain.getCurrentValue(); g != 1.0f)
    {
        juce::FloatVectorOperations::multiply (left, g, numSamples);
        juce::FloatVectorOperations::multiply (right, g, numSamples);
    }

    const auto rangeL = juce::FloatVectorOperations::findMinAndMax (left, numSamples);
    const auto rangeR = juce::FloatVectorOperations::findMinAndMax (right, numSamples);
    const float pl = juce::jmax (-rangeL.getStart(), rangeL.getEnd());
    const float pr = juce::jmax (-rangeR.getStart(), rangeR.getEnd());
    if (pl > peakL.load()) peakL.store (pl);
    if (pr > peakR.load()) peakR.store (pr);
    rmsL.store (rmsMeterL.push (left, numSamples));
    rmsR.store (rmsMeterR.push (right, numSamples));
    return any;
}

bool Soundboard::renderToBuses (float* mixL, float* mixR, float* scratchL, float* scratchR,
                                const std::array<float*, kNumBuses>& busL,
                                const std::array<float*, kNumBuses>& busR,
                                const std::array<float, kNumBuses>& defaultBusStartGain,
                                const std::array<float, kNumBuses>& defaultBusEndGain,
                                int numSamples) noexcept
{
    bool anyCustom = false;
    for (const auto& pad : pads)
    {
        if (pad.customBuses.load (std::memory_order_relaxed)
            && (pad.playing || pad.command.load (std::memory_order_relaxed) != 0))
        {
            anyCustom = true;
            break;
        }
    }

    if (! anyCustom)
    {
        if (! render (mixL, mixR, numSamples))
            return false;

        for (int b = 0; b < kNumBuses; ++b)
        {
            if (busL[(size_t) b] == nullptr || busR[(size_t) b] == nullptr)
                continue;
            const float gs = defaultBusStartGain[(size_t) b];
            const float ge = defaultBusEndGain[(size_t) b];
            if (gs == 0.0f && ge == 0.0f)
                continue;
            const float inv = numSamples > 1 ? 1.0f / (float) (numSamples - 1) : 0.0f;
            float* dL = busL[(size_t) b];
            float* dR = busR[(size_t) b];
            if (std::abs (gs - ge) < 1.0e-6f)
            {
                juce::FloatVectorOperations::addWithMultiply (dL, mixL, gs, numSamples);
                juce::FloatVectorOperations::addWithMultiply (dR, mixR, gs, numSamples);
            }
            else
            {
                for (int i = 0; i < numSamples; ++i)
                {
                    const float w = gs + (ge - gs) * ((float) i * inv);
                    dL[i] += mixL[i] * w;
                    dR[i] += mixR[i] * w;
                }
            }
        }
        return true;
    }

    // At least one playing pad uses per-pad bus routing: render each active pad into
    // scratch and route it individually while still summing everything into mixL/mixR.
    gain.setTargetValue (juce::Decibels::decibelsToGain (volumeDb.load (std::memory_order_relaxed), -60.0f));
    const float gStart = gain.getCurrentValue();
    const bool smoothingGain = gain.isSmoothing();
    gain.skip (numSamples);
    const float gEnd = gain.getCurrentValue();
    const float inv = numSamples > 1 ? 1.0f / (float) (numSamples - 1) : 0.0f;

    bool any = false;
    for (auto& pad : pads)
    {
        juce::FloatVectorOperations::clear (scratchL, numSamples);
        juce::FloatVectorOperations::clear (scratchR, numSamples);
        if (! renderPad (pad, scratchL, scratchR, numSamples))
            continue;
        any = true;

        if (smoothingGain)
        {
            for (int i = 0; i < numSamples; ++i)
            {
                const float g = gStart + (gEnd - gStart) * ((float) i * inv);
                scratchL[i] *= g;
                scratchR[i] *= g;
            }
        }
        else if (gEnd != 1.0f)
        {
            juce::FloatVectorOperations::multiply (scratchL, gEnd, numSamples);
            juce::FloatVectorOperations::multiply (scratchR, gEnd, numSamples);
        }

        juce::FloatVectorOperations::add (mixL, scratchL, numSamples);
        juce::FloatVectorOperations::add (mixR, scratchR, numSamples);

        const bool isCustom = pad.customBuses.load (std::memory_order_relaxed);
        const uint32_t mask = pad.busMask.load (std::memory_order_relaxed);
        for (int b = 0; b < kNumBuses; ++b)
        {
            if (busL[(size_t) b] == nullptr || busR[(size_t) b] == nullptr)
                continue;
            float* dL = busL[(size_t) b];
            float* dR = busR[(size_t) b];
            if (isCustom)
            {
                if ((mask & (1u << b)) != 0)
                {
                    juce::FloatVectorOperations::add (dL, scratchL, numSamples);
                    juce::FloatVectorOperations::add (dR, scratchR, numSamples);
                }
            }
            else
            {
                const float gs = defaultBusStartGain[(size_t) b];
                const float ge = defaultBusEndGain[(size_t) b];
                if (gs == 0.0f && ge == 0.0f)
                    continue;
                if (std::abs (gs - ge) < 1.0e-6f)
                {
                    juce::FloatVectorOperations::addWithMultiply (dL, scratchL, gs, numSamples);
                    juce::FloatVectorOperations::addWithMultiply (dR, scratchR, gs, numSamples);
                }
                else
                {
                    for (int i = 0; i < numSamples; ++i)
                    {
                        const float w = gs + (ge - gs) * ((float) i * inv);
                        dL[i] += scratchL[i] * w;
                        dR[i] += scratchR[i] * w;
                    }
                }
            }
        }
    }

    if (any)
    {
        const auto rangeL = juce::FloatVectorOperations::findMinAndMax (mixL, numSamples);
        const auto rangeR = juce::FloatVectorOperations::findMinAndMax (mixR, numSamples);
        const float pl = juce::jmax (-rangeL.getStart(), rangeL.getEnd());
        const float pr = juce::jmax (-rangeR.getStart(), rangeR.getEnd());
        if (pl > peakL.load()) peakL.store (pl);
        if (pr > peakR.load()) peakR.store (pr);
        rmsL.store (rmsMeterL.push (mixL, numSamples));
        rmsR.store (rmsMeterR.push (mixR, numSamples));
    }
    return any;
}

bool Soundboard::renderPreview (float* left, float* right, int numSamples) noexcept
{
    const bool any = renderPad (previewPad, left, right, numSamples);
    if (! any)
    {
        previewGain.setTargetValue (juce::Decibels::decibelsToGain (volumeDb.load (std::memory_order_relaxed), -60.0f));
        previewGain.skip (numSamples);
        return false;
    }

    previewGain.setTargetValue (juce::Decibels::decibelsToGain (volumeDb.load (std::memory_order_relaxed), -60.0f));
    if (previewGain.isSmoothing())
    {
        for (int i = 0; i < numSamples; ++i)
        {
            const float g = previewGain.getNextValue();
            left[i] *= g;
            right[i] *= g;
        }
    }
    else if (const float g = previewGain.getCurrentValue(); g != 1.0f)
    {
        juce::FloatVectorOperations::multiply (left, g, numSamples);
        juce::FloatVectorOperations::multiply (right, g, numSamples);
    }
    return true;
}
