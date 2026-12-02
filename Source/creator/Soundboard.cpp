#include "creator/Soundboard.h"
#include "creator/MediaDecode.h"
#include <cmath>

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

    const auto maxSamples = (juce::int64) (reader->sampleRate * maxSeconds);
    if (reader->lengthInSamples > maxSamples)
    {
        error = file.getFileName() + " is longer than " + juce::String ((int) maxSeconds) + " seconds.";
        return false;
    }

    const juce::ScopedLock sl (metaLock);
    pad.original.setSize ((int) juce::jlimit (1u, 2u, reader->numChannels), (int) reader->lengthInSamples);
    reader->read (&pad.original, 0, (int) reader->lengthInSamples, 0, true, pad.original.getNumChannels() > 1);
    pad.originalRate = reader->sampleRate;
    pad.info.file = file.getFullPathName();
    pad.info.name = file.getFileNameWithoutExtension();
    pad.info.seconds = reader->lengthInSamples / reader->sampleRate;
    pad.info.trimStartSec = 0.0;
    pad.info.trimEndSec = 0.0;
    pad.info.fadeInMs = 0.0f;
    pad.info.fadeOutMs = 0.0f;
    pad.info.pitchSemitones = 0.0f;
    syncPadAtomics (pad);

    makePlayable (pad, rate);
    return true;
}

bool Soundboard::loadPad (int index, const juce::File& file, juce::String& error)
{
    if (! juce::isPositiveAndBelow (index, numPads))
        return false;

    return decodeToPad (pads[(size_t) index], file, error);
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

    const juce::ScopedLock sl (metaLock);
    auto& pad = pads[(size_t) index];
    pad.original.setSize (0, 0);
    pad.originalRate = 0.0;
    pad.info = {};
    pad.gainLin.store (1.0f);
    pad.mode.store (OneShot);
    syncPadAtomics (pad);
    makePlayable (pad, rate);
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
    pad.command.store (pad.mode.load() != Restart && pad.playingFlag.load() ? 2 : 1, std::memory_order_release);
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

    if (const int cmd = pad.command.exchange (0, std::memory_order_acq_rel); cmd == 1)
    {
        pad.playPos = (double) regStart;
        pad.fadeOut = 0;
        pad.playing = (totalLen > 0 && regEnd > regStart);
    }
    else if (cmd == 2 && pad.playing && pad.fadeOut == 0)
    {
        pad.fadeOut = stopFadeSamples;
    }

    if (! pad.playing || totalLen <= 0 || clip == nullptr)
    {
        pad.playing = false;
        pad.playingFlag.store (false, std::memory_order_relaxed);
        pad.progress.store (0.0f, std::memory_order_relaxed);
        return false;
    }

    const float padGain = pad.gainLin.load (std::memory_order_relaxed);
    const bool loop = pad.mode.load (std::memory_order_relaxed) == Loop;
    const double step = (double) juce::jlimit (0.25f, 4.0f, pad.pitchRatio.load (std::memory_order_relaxed));
    const double fadeInSamps  = (double) pad.fadeInMs.load  (std::memory_order_relaxed) * 0.001 * curRate;
    const double fadeOutSamps = (double) pad.fadeOutMs.load (std::memory_order_relaxed) * 0.001 * curRate;

    const float* srcL = clip->getReadPointer (0);
    const float* srcR = clip->getReadPointer (1);

    // Vectorized fast-path when unpitched, no fades active, and integer-aligned
    if (std::abs (step - 1.0) < 1.0e-6 && fadeInSamps < 1.0 && fadeOutSamps < 1.0 && pad.fadeOut == 0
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
        if (pad.playPos < (double) regStart)
            pad.playPos = (double) regStart;

        for (int i = 0; i < numSamples && pad.playing; ++i)
        {
            const int i0 = juce::jlimit (0, totalLen - 1, (int) pad.playPos);
            const int i1 = juce::jmin (totalLen - 1, i0 + 1);
            const float frac = (float) juce::jlimit (0.0, 1.0, pad.playPos - (double) i0);

            const float sL = srcL[i0] + frac * (srcL[i1] - srcL[i0]);
            const float sR = srcR[i0] + frac * (srcR[i1] - srcR[i0]);

            float env = 1.0f;
            if (fadeInSamps >= 1.0)
                env = juce::jmin (env, (float) ((pad.playPos - (double) regStart) / fadeInSamps));
            if (fadeOutSamps >= 1.0)
                env = juce::jmin (env, (float) (((double) regEnd - pad.playPos) / fadeOutSamps));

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

            pad.playPos += step;
            if (stopAfter)
            {
                pad.playing = false;
                break;
            }
            if (pad.playPos >= (double) regEnd)
            {
                if (loop)
                    pad.playPos = (double) regStart + std::fmod (pad.playPos - (double) regStart, regLen);
                else
                    pad.playing = false;
            }
        }
    }

    pad.playingFlag.store (pad.playing, std::memory_order_relaxed);
    const float prog = pad.playing
                     ? (float) juce::jlimit (0.0, 1.0, (pad.playPos - (double) regStart) / regLen)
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
