#include "creator/Soundboard.h"
#include "creator/MediaDecode.h"

Soundboard::Soundboard()
{
    formats.registerBasicFormats();   // WAV, AIFF, FLAC, Ogg Vorbis, MP3 (JUCE_USE_MP3AUDIOFORMAT)
    busOn[0].store (true);            // A1: you hear it
    busOn[3].store (true);            // B1: your stream/call hears it
    gain.setCurrentAndTargetValue (1.0f);
    previewGain.setCurrentAndTargetValue (1.0f);
}

void Soundboard::makePlayable (Pad& pad, double targetRate)
{
    juce::AudioBuffer<float> out;
    if (pad.original.getNumSamples() > 0 && pad.originalRate > 0.0)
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

    const juce::ScopedLock sl (lock);
    std::swap (pad.playable, out);
    pad.pos = 0;
    pad.playing = false;
    pad.playingFlag = false;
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

    pad.original.setSize ((int) juce::jlimit (1u, 2u, reader->numChannels), (int) reader->lengthInSamples);
    reader->read (&pad.original, 0, (int) reader->lengthInSamples, 0, true, pad.original.getNumChannels() > 1);
    pad.originalRate = reader->sampleRate;
    pad.info.file = file.getFullPathName();
    pad.info.name = file.getFileNameWithoutExtension();
    pad.info.seconds = reader->lengthInSamples / reader->sampleRate;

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
    previewPad.command.store (1);
    return true;
}

void Soundboard::stopPreview()
{
    if (isPreviewPlaying())
        previewPad.command.store (2);
}

void Soundboard::clearPad (int index)
{
    if (! juce::isPositiveAndBelow (index, numPads))
        return;

    auto& pad = pads[(size_t) index];
    pad.original.setSize (0, 0);
    pad.originalRate = 0.0;
    pad.info = {};
    pad.gainLin.store (1.0f);
    pad.mode.store (OneShot);
    makePlayable (pad, rate);
}

void Soundboard::setPadVolume (int index, float db)
{
    if (! juce::isPositiveAndBelow (index, numPads))
        return;
    auto& pad = pads[(size_t) index];
    pad.info.volumeDb = juce::jlimit (-60.0f, 12.0f, db);
    pad.gainLin.store (juce::Decibels::decibelsToGain (pad.info.volumeDb, -60.0f));
}

void Soundboard::setPadMode (int index, int mode)
{
    if (! juce::isPositiveAndBelow (index, numPads))
        return;
    auto& pad = pads[(size_t) index];
    pad.info.mode = juce::jlimit (0, numModes - 1, mode);
    pad.mode.store (pad.info.mode);
}

void Soundboard::setPadColour (int index, int colour)
{
    if (juce::isPositiveAndBelow (index, numPads))
        pads[(size_t) index].info.colour = colour;
}

void Soundboard::renamePad (int index, const juce::String& name)
{
    if (juce::isPositiveAndBelow (index, numPads))
        pads[(size_t) index].info.name = name;
}

Soundboard::PadInfo Soundboard::getPadInfo (int index) const
{
    return juce::isPositiveAndBelow (index, numPads) ? pads[(size_t) index].info : PadInfo {};
}

void Soundboard::trigger (int index)
{
    if (! juce::isPositiveAndBelow (index, numPads))
        return;

    auto& pad = pads[(size_t) index];
    // Restart always starts over; the others stop when pressed while playing (for Hold that
    // is Enter / a second press without a release, e.g. from the keyboard or MIDI).
    pad.command.store (pad.mode.load() != Restart && pad.playingFlag.load() ? 2 : 1);
}

void Soundboard::release (int index)
{
    if (juce::isPositiveAndBelow (index, numPads) && pads[(size_t) index].mode.load() == Hold)
        pads[(size_t) index].command.store (2);
}

void Soundboard::stopAll()
{
    for (auto& pad : pads)
        if (pad.playingFlag.load())
            pad.command.store (2);
    stopPreview();
}

void Soundboard::prepare (double sampleRate)
{
    gain.reset (sampleRate, 0.02);
    previewGain.reset (sampleRate, 0.02);
    rmsMeterL.prepare (sampleRate);
    rmsMeterR.prepare (sampleRate);
    if (std::abs (sampleRate - rate) > 0.5)
    {
        rate = sampleRate;
        for (auto& pad : pads)
            makePlayable (pad, rate);
        makePlayable (previewPad, rate);
    }
    rate = sampleRate;
}

bool Soundboard::renderPad (Pad& pad, float* left, float* right, int numSamples) noexcept
{
    const int fadeLength = juce::jmax (1, (int) (rate * 0.005));   // 5 ms: stopping mid-sound doesn't click
    if (const int cmd = pad.command.exchange (0); cmd == 1)
    {
        pad.pos = 0;
        pad.fadeOut = 0;
        pad.playing = pad.playable.getNumSamples() > 0;
    }
    else if (cmd == 2 && pad.playing && pad.fadeOut == 0)
    {
        pad.fadeOut = fadeLength;
    }

    if (! pad.playing)
    {
        pad.playingFlag.store (false, std::memory_order_relaxed);
        pad.progress.store (0.0f, std::memory_order_relaxed);
        return false;
    }

    const int len = pad.playable.getNumSamples();
    const float padGain = pad.gainLin.load (std::memory_order_relaxed);
    const bool loop = pad.mode.load (std::memory_order_relaxed) == Loop;
    int done = 0;
    while (done < numSamples && pad.playing)
    {
        int n = juce::jmin (numSamples - done, len - pad.pos);
        const auto* srcL = pad.playable.getReadPointer (0, pad.pos);
        const auto* srcR = pad.playable.getReadPointer (1, pad.pos);
        if (pad.fadeOut > 0)
        {
            n = juce::jmin (n, pad.fadeOut);
            for (int i = 0; i < n; ++i)
            {
                const float g = padGain * (float) (pad.fadeOut - i) / (float) fadeLength;
                left[done + i] += srcL[i] * g;
                right[done + i] += srcR[i] * g;
            }
            pad.fadeOut -= n;
            if (pad.fadeOut == 0)
                pad.playing = false;
        }
        else
        {
            juce::FloatVectorOperations::addWithMultiply (left + done, srcL, padGain, n);
            juce::FloatVectorOperations::addWithMultiply (right + done, srcR, padGain, n);
        }
        pad.pos += n;
        done += n;
        if (pad.pos >= len)
        {
            pad.pos = 0;
            pad.playing = pad.playing && loop;   // a loop goes round; anything else ends
        }
    }

    pad.playingFlag.store (pad.playing, std::memory_order_relaxed);
    pad.progress.store (pad.playing ? (float) pad.pos / (float) len : 0.0f, std::memory_order_relaxed);
    return true;
}

bool Soundboard::render (float* left, float* right, int numSamples) noexcept
{
    const juce::ScopedTryLock sl (lock);
    if (! sl.isLocked())
        return false;

    bool any = false;
    for (auto& pad : pads)
        any = renderPad (pad, left, right, numSamples) || any;

    gain.setTargetValue (juce::Decibels::decibelsToGain (volumeDb.load(), -60.0f));
    if (! any && ! gain.isSmoothing())
        return false;

    for (int i = 0; i < numSamples; ++i)
    {
        const float g = gain.getNextValue();
        left[i] *= g;
        right[i] *= g;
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
    const juce::ScopedTryLock sl (lock);
    if (! sl.isLocked())
        return false;

    const bool any = renderPad (previewPad, left, right, numSamples);
    previewGain.setTargetValue (juce::Decibels::decibelsToGain (volumeDb.load(), -60.0f));
    if (! any && ! previewGain.isSmoothing())
        return false;

    for (int i = 0; i < numSamples; ++i)
    {
        const float g = previewGain.getNextValue();
        left[i] *= g;
        right[i] *= g;
    }
    return any;
}
