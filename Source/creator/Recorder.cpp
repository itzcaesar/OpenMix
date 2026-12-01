#include "creator/Recorder.h"
#include "app/AppSettings.h"

namespace
{
    std::unique_ptr<juce::AudioFormatWriter> openAudioFile (const juce::File& file,
                                                            double sampleRate,
                                                            Recorder::Format fmt,
                                                            int requestedBits)
    {
        file.deleteFile();
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
        if (static_cast<juce::FileOutputStream*> (stream.get())->failedToOpen())
            return {};

        if (fmt == Recorder::Format::Flac)
        {
            const int flacBits = (requestedBits == 16) ? 16 : 24;
            auto opts = juce::AudioFormatWriterOptions{}
                            .withSampleRate (sampleRate)
                            .withNumChannels (2)
                            .withBitsPerSample (flacBits)
                            .withQualityOptionIndex (5);
            return juce::FlacAudioFormat().createWriterFor (stream, opts);
        }

        const int wavBits = (requestedBits == 16 || requestedBits == 32) ? requestedBits : 24;
        auto opts = juce::AudioFormatWriterOptions{}
                        .withSampleRate (sampleRate)
                        .withNumChannels (2)
                        .withBitsPerSample (wavBits);
        if (wavBits == 32)
            opts = opts.withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);

        return juce::WavAudioFormat().createWriterFor (stream, opts);
    }

    const char* extForFormat (Recorder::Format fmt) noexcept
    {
        return fmt == Recorder::Format::Flac ? ".flac" : ".wav";
    }
}

//==============================================================================
// Recorder

Recorder::Recorder()
{
    diskThread.startThread (juce::Thread::Priority::normal);
}

Recorder::~Recorder()
{
    stop();
    diskThread.stopThread (5000);
}

juce::File Recorder::getRecordingsFolder()
{
    const auto custom = AppSettings::get().recordingsFolder();
    if (custom != juce::File())
        return custom;
    return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("OpenMix Recordings");
}

bool Recorder::openPartWriters (int partNumber, juce::String& error)
{
    const juce::String suffix = partNumber > 1 ? ("_part" + juce::String (partNumber)) : juce::String();
    const juce::String ext = extForFormat (activeFormat);

    std::vector<Slot> opened;
    for (const auto& t : activeTargets)
    {
        if ((int) opened.size() >= maxTargets)
            break;

        const auto cleanName = juce::File::createLegalFileName (t.name);
        const auto file = lastFolder.getChildFile (cleanName + suffix + ext);
        auto writer = openAudioFile (file, startedAtRate, activeFormat, activeBits);
        if (writer == nullptr)
        {
            error = "Couldn't write " + file.getFullPathName();
            continue;
        }

        Slot s;
        s.cleanStemName = cleanName;
        s.isBus = t.isBus;
        s.index = t.index;
        s.framesInPart.store (0, std::memory_order_relaxed);
        s.writer = std::make_unique<juce::AudioFormatWriter::ThreadedWriter> (
            writer.release(), diskThread, juce::jmax (4096, (int) (startedAtRate * 3.0)));
        opened.push_back (std::move (s));
    }

    if (opened.empty())
    {
        if (error.isEmpty())
            error = "Nothing selected to record.";
        return false;
    }

    std::vector<Slot> previous;
    {
        const juce::ScopedLock sl (lock);
        previous = std::move (slots);
        slots = std::move (opened);
        currentPart = partNumber;
    }
    previous.clear();   // flush and close previous segment outside the audio-contended lock
    return true;
}

bool Recorder::start (const std::vector<Target>& targets, double sampleRate, juce::String& error)
{
    stop();

    const auto rootDir = getRecordingsFolder();
    rootDir.createDirectory();
    const int64_t freeBytes = rootDir.getBytesFreeOnVolume();
    if (freeBytes > 0 && freeBytes < kStopFreeBytes)
    {
        error = "Less than 128 MB of free disk space on " + rootDir.getFullPathName() + ".";
        return false;
    }

    const auto folder = rootDir.getNonexistentChildFile (juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H-%M-%S"), {}, true);
    if (! folder.createDirectory())
    {
        error = "Couldn't create " + folder.getFullPathName();
        return false;
    }

    activeTargets = targets;
    lastFolder = folder;
    startedAtRate = sampleRate > 0.0 ? sampleRate : 48000.0;
    activeFormat = AppSettings::get().recordFormat() == 1 ? Format::Flac : Format::Wav;
    activeBits = AppSettings::get().recordBitDepth();
    warnedLowDisk = false;

    if (! openPartWriters (1, error))
        return false;

    startedAtMs = juce::Time::getMillisecondCounter();
    recording.store (true, std::memory_order_release);
    return true;
}

void Recorder::stop()
{
    recording.store (false, std::memory_order_release);
    std::vector<Slot> old;
    {
        const juce::ScopedLock sl (lock);
        std::swap (old, slots);
    }
    old.clear();   // deleting a ThreadedWriter flushes and closes its file
}

bool Recorder::checkMaintenance (juce::String& message, bool& stoppedOut)
{
    message.clear();
    stoppedOut = false;
    if (! recording.load (std::memory_order_acquire))
        return false;

    const int64_t freeBytes = lastFolder.getBytesFreeOnVolume();
    if (freeBytes > 0 && freeBytes < kStopFreeBytes)
    {
        stop();
        stoppedOut = true;
        message = "Recording stopped safely: less than 128 MB free on disk.";
        return true;
    }

    bool emitted = false;
    if (! warnedLowDisk && freeBytes > 0 && freeBytes < kWarnFreeBytes)
    {
        warnedLowDisk = true;
        message = "Low disk space: under 1 GB remaining on recordings drive.";
        emitted = true;
    }

    // Seamless WAV segment split before hitting the 32-bit RIFF ~4 GB boundary
    if (activeFormat == Format::Wav)
    {
        const uint64_t maxBytes = maxWavBytesOverride > 0 ? maxWavBytesOverride : kDefaultMaxWavBytes;
        const uint64_t bytesPerFrame = (uint64_t) (2 * (activeBits / 8));
        uint64_t maxFramesSeen = 0;
        {
            const juce::ScopedLock sl (lock);
            for (const auto& s : slots)
                maxFramesSeen = std::max (maxFramesSeen, s.framesInPart.load (std::memory_order_relaxed));
        }
        if (bytesPerFrame > 0 && maxFramesSeen * bytesPerFrame >= maxBytes)
        {
            juce::String splitErr;
            const int nextPart = currentPart + 1;
            if (openPartWriters (nextPart, splitErr))
            {
                message = "Recording continued in part " + juce::String (nextPart) + " (4 GB WAV split).";
                emitted = true;
            }
            else
            {
                stop();
                stoppedOut = true;
                message = "Recording stopped during file split: " + splitErr;
                return true;
            }
        }
    }
    return emitted;
}

double Recorder::getElapsedSeconds() const
{
    return recording.load() ? (juce::Time::getMillisecondCounter() - startedAtMs) / 1000.0 : 0.0;
}

void Recorder::write (bool isBus, int index, const float* left, const float* right, int numSamples) noexcept
{
    if (! recording.load (std::memory_order_relaxed) || numSamples <= 0)
        return;

    const juce::ScopedTryLock sl (lock);
    if (! sl.isLocked())
        return;

    for (auto& s : slots)
        if (s.isBus == isBus && s.index == index && s.writer != nullptr)
        {
            const float* chans[2] { left, right };
            s.writer->write (chans, numSamples);
            s.framesInPart.fetch_add ((uint64_t) numSamples, std::memory_order_relaxed);
        }
}

void Recorder::writeBus (int bus, const float* l, const float* r, int n) noexcept     { write (true, bus, l, r, n); }
void Recorder::writeStrip (int strip, const float* l, const float* r, int n) noexcept { write (false, strip, l, r, n); }

//==============================================================================
// ReplayBuffer (wait-free audio push)

void ReplayBuffer::configure (double sampleRate, double newSeconds)
{
    const juce::ScopedLock sl (configLock);
    configuredSeconds = newSeconds;

    if (newSeconds <= 0.0 || sampleRate <= 0.0)
    {
        enabled.store (false, std::memory_order_release);
        activeSlot.store (-1, std::memory_order_release);
        return;
    }

    const int cur = activeSlot.load (std::memory_order_relaxed);
    const int next = (cur == 0) ? 1 : 0;
    auto& slot = slots[(size_t) next];

    slot.keepSamples = juce::jmax (1, (int) std::llround (sampleRate * newSeconds));
    const int totalCap = slot.keepSamples + kGuardSamples;
    slot.ring.setSize (2, totalCap);
    slot.ring.clear();
    slot.rate = sampleRate;
    slot.totalWritten.store (0, std::memory_order_relaxed);

    activeSlot.store (next, std::memory_order_release);
    enabled.store (true, std::memory_order_release);
}

void ReplayBuffer::push (const float* left, const float* right, int numSamples) noexcept
{
    if (! enabled.load (std::memory_order_relaxed) || numSamples <= 0)
        return;

    const int idx = activeSlot.load (std::memory_order_acquire);
    if (idx < 0 || idx >= 2)
        return;

    auto& slot = slots[(size_t) idx];
    const int cap = slot.ring.getNumSamples();
    if (cap <= 0)
        return;

    const uint64_t wrStart = slot.totalWritten.load (std::memory_order_relaxed);
    int writePos = (int) (wrStart % (uint64_t) cap);
    int done = 0;
    while (done < numSamples)
    {
        const int chunk = juce::jmin (numSamples - done, cap - writePos);
        slot.ring.copyFrom (0, writePos, left + done, chunk);
        slot.ring.copyFrom (1, writePos, right + done, chunk);
        writePos = (writePos + chunk) % cap;
        done += chunk;
    }
    slot.totalWritten.store (wrStart + (uint64_t) numSamples, std::memory_order_release);
}

void ReplayBuffer::save (std::function<void (juce::File, juce::String)> onDone)
{
    auto copy = std::make_shared<juce::AudioBuffer<float>>();
    double sr = 48000.0;
    {
        const juce::ScopedLock sl (configLock);
        const int idx = activeSlot.load (std::memory_order_acquire);
        if (! enabled.load (std::memory_order_acquire) || idx < 0 || idx >= 2)
        {
            juce::MessageManager::callAsync ([onDone] { onDone ({}, "The replay buffer is empty or switched off."); });
            return;
        }

        const auto& slot = slots[(size_t) idx];
        const int cap = slot.ring.getNumSamples();
        const uint64_t wr = slot.totalWritten.load (std::memory_order_acquire);
        const int filled = (int) std::min<uint64_t> (wr, (uint64_t) slot.keepSamples);
        if (cap <= 0 || filled <= 0)
        {
            juce::MessageManager::callAsync ([onDone] { onDone ({}, "The replay buffer is empty or switched off."); });
            return;
        }

        copy->setSize (2, filled);
        const int endPos = (int) (wr % (uint64_t) cap);
        const int start = (endPos - filled + cap) % cap;
        const int first = juce::jmin (filled, cap - start);
        for (int c = 0; c < 2; ++c)
        {
            copy->copyFrom (c, 0, slot.ring, c, start, first);
            if (first < filled)
                copy->copyFrom (c, first, slot.ring, c, 0, filled - first);
        }
        sr = slot.rate;
    }

    const auto fmt = AppSettings::get().recordFormat() == 1 ? Recorder::Format::Flac : Recorder::Format::Wav;
    const int bits = AppSettings::get().recordBitDepth();
    const auto folder = Recorder::getRecordingsFolder();
    folder.createDirectory();
    const auto file = folder.getNonexistentChildFile ("Replay " + juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H-%M-%S"),
                                                      extForFormat (fmt), true);
    file.create();

    juce::Thread::launch ([copy, sr, fmt, bits, file, onDone]
    {
        file.getParentDirectory().createDirectory();
        juce::String error;
        if (auto writer = openAudioFile (file, sr, fmt, bits))
        {
            if (! writer->writeFromAudioSampleBuffer (*copy, 0, copy->getNumSamples()))
                error = "Couldn't write " + file.getFullPathName();
        }
        else
        {
            error = "Couldn't create " + file.getFullPathName();
        }

        juce::MessageManager::callAsync ([onDone, file, error] { onDone (error.isEmpty() ? file : juce::File(), error); });
    });
}
