#include "creator/Recorder.h"
#include "app/AppSettings.h"

#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

namespace
{
    bool ensureMediaFoundation()
    {
        struct Com
        {
            Com() : ok (SUCCEEDED (CoInitializeEx (nullptr, COINIT_MULTITHREADED))) {}
            ~Com() { if (ok) CoUninitialize(); }
            bool ok;
        };
        thread_local Com com;
        static const bool mf = SUCCEEDED (MFStartup (MF_VERSION, MFSTARTUP_LITE));
        return mf;
    }

    class MediaFoundationMp3Writer final : public juce::AudioFormatWriter
    {
    public:
        MediaFoundationMp3Writer (const juce::File& file, double sr, unsigned int chans,
                                  Microsoft::WRL::ComPtr<IMFSinkWriter> sw, DWORD streamIdx)
            : AudioFormatWriter (nullptr, "MP3", sr, chans, 16),
              targetFile (file), sinkWriter (std::move (sw)), streamIndex (streamIdx)
        {
            usesFloatingPointData = false;
        }

        ~MediaFoundationMp3Writer() override
        {
            ensureMediaFoundation();
            if (sinkWriter != nullptr)
                sinkWriter->Finalize();
            sinkWriter.Reset();
        }

        bool write (const int** samplesToWrite, int numSamples) override
        {
            if (sinkWriter == nullptr || numSamples <= 0)
                return numSamples == 0;
            ensureMediaFoundation();

            const DWORD byteCount = (DWORD) numSamples * 4u;
            Microsoft::WRL::ComPtr<IMFMediaBuffer> buf;
            if (FAILED (MFCreateMemoryBuffer (byteCount, &buf)))
                return false;

            BYTE* dstBytes = nullptr;
            if (FAILED (buf->Lock (&dstBytes, nullptr, nullptr)))
                return false;

            auto* dst = reinterpret_cast<int16_t*> (dstBytes);
            const int* l = samplesToWrite[0];
            const int* r = getNumChannels() > 1 && samplesToWrite[1] != nullptr ? samplesToWrite[1] : l;
            for (int i = 0; i < numSamples; ++i)
            {
                dst[i * 2]     = (int16_t) (l[i] >> 16);
                dst[i * 2 + 1] = (int16_t) (r[i] >> 16);
            }
            buf->Unlock();
            buf->SetCurrentLength (byteCount);

            Microsoft::WRL::ComPtr<IMFSample> sample;
            if (FAILED (MFCreateSample (&sample)))
                return false;
            sample->AddBuffer (buf.Get());
            const LONGLONG pts = (LONGLONG) ((framesWritten * 10000000LL) / (int64_t) sampleRate);
            const LONGLONG dur = (LONGLONG) (((int64_t) numSamples * 10000000LL) / (int64_t) sampleRate);
            sample->SetSampleTime (pts);
            sample->SetSampleDuration (dur);
            framesWritten += numSamples;
            return SUCCEEDED (sinkWriter->WriteSample (streamIndex, sample.Get()));
        }

    private:
        juce::File targetFile;
        Microsoft::WRL::ComPtr<IMFSinkWriter> sinkWriter;
        DWORD streamIndex = 0;
        int64_t framesWritten = 0;
    };

    std::unique_ptr<juce::AudioFormatWriter> openMp3Writer (const juce::File& file, double sampleRate)
    {
        if (! ensureMediaFoundation())
            return {};

        file.deleteFile();
        const UINT32 sr = (UINT32) juce::jlimit (32000, 48000, juce::roundToInt (sampleRate));
        Microsoft::WRL::ComPtr<IMFSinkWriter> sw;
        if (FAILED (MFCreateSinkWriterFromURL (file.getFullPathName().toWideCharPointer(), nullptr, nullptr, &sw)))
            return {};

        Microsoft::WRL::ComPtr<IMFMediaType> outType;
        if (FAILED (MFCreateMediaType (&outType))
            || FAILED (outType->SetGUID (MF_MT_MAJOR_TYPE, MFMediaType_Audio))
            || FAILED (outType->SetGUID (MF_MT_SUBTYPE, MFAudioFormat_MP3))
            || FAILED (outType->SetUINT32 (MF_MT_AUDIO_NUM_CHANNELS, 2))
            || FAILED (outType->SetUINT32 (MF_MT_AUDIO_SAMPLES_PER_SECOND, sr))
            || FAILED (outType->SetUINT32 (MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 320000u / 8u)))
            return {};

        DWORD streamIdx = 0;
        if (FAILED (sw->AddStream (outType.Get(), &streamIdx)))
            return {};

        Microsoft::WRL::ComPtr<IMFMediaType> inType;
        if (FAILED (MFCreateMediaType (&inType))
            || FAILED (inType->SetGUID (MF_MT_MAJOR_TYPE, MFMediaType_Audio))
            || FAILED (inType->SetGUID (MF_MT_SUBTYPE, MFAudioFormat_PCM))
            || FAILED (inType->SetUINT32 (MF_MT_AUDIO_NUM_CHANNELS, 2))
            || FAILED (inType->SetUINT32 (MF_MT_AUDIO_SAMPLES_PER_SECOND, sr))
            || FAILED (inType->SetUINT32 (MF_MT_AUDIO_BITS_PER_SAMPLE, 16))
            || FAILED (inType->SetUINT32 (MF_MT_AUDIO_BLOCK_ALIGNMENT, 4))
            || FAILED (inType->SetUINT32 (MF_MT_AUDIO_AVG_BYTES_PER_SECOND, sr * 4u)))
            return {};

        if (FAILED (sw->SetInputMediaType (streamIdx, inType.Get(), nullptr))
            || FAILED (sw->BeginWriting()))
            return {};

        return std::make_unique<MediaFoundationMp3Writer> (file, (double) sr, 2u, std::move (sw), streamIdx);
    }

    std::unique_ptr<juce::AudioFormatWriter> openAudioFile (const juce::File& file,
                                                            double sampleRate,
                                                            Recorder::Format fmt,
                                                            int requestedBits)
    {
        if (fmt == Recorder::Format::Mp3)
            return openMp3Writer (file, sampleRate);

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
        if (fmt == Recorder::Format::Flac) return ".flac";
        if (fmt == Recorder::Format::Mp3)  return ".mp3";
        return ".wav";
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
        s.isMix = t.isMix;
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
    const int fmtSetting = AppSettings::get().recordFormat();
    activeFormat = fmtSetting == 1 ? Format::Flac : fmtSetting == 2 ? Format::Mp3 : Format::Wav;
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
        // No lock: slots is only replaced on this (message) thread, and the audio thread's write() only
        // try-locks, so holding the lock here made it drop whole blocks from one stem but not the others.
        uint64_t maxFramesSeen = 0;
        for (const auto& s : slots)
            maxFramesSeen = std::max (maxFramesSeen, s.framesInPart.load (std::memory_order_relaxed));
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

void Recorder::write (bool isBus, int index, bool isMix, const float* left, const float* right, int numSamples) noexcept
{
    if (! recording.load (std::memory_order_relaxed) || numSamples <= 0)
        return;

    const juce::ScopedTryLock sl (lock);
    if (! sl.isLocked())
        return;

    for (auto& s : slots)
        if (s.isMix == isMix && (isMix || (s.isBus == isBus && s.index == index)) && s.writer != nullptr)
        {
            const float* chans[2] { left, right };
            s.writer->write (chans, numSamples);
            s.framesInPart.fetch_add ((uint64_t) numSamples, std::memory_order_relaxed);
        }
}

void Recorder::writeBus (int bus, const float* l, const float* r, int n) noexcept     { write (true, bus, false, l, r, n); }
void Recorder::writeStrip (int strip, const float* l, const float* r, int n) noexcept { write (false, strip, false, l, r, n); }
void Recorder::writeMix (const float* l, const float* r, int n) noexcept              { write (false, -1, true, l, r, n); }

//==============================================================================
// ReplayBuffer (wait-free audio push, single-bus or multi-track isolated stems)

void ReplayBuffer::configure (double sampleRate, double newSeconds, std::vector<StemTarget> multiStems)
{
    const juce::ScopedLock sl (configLock);
    configuredSeconds = newSeconds;

    if (newSeconds <= 0.0 || sampleRate <= 0.0)
    {
        multiTrack.store (false, std::memory_order_release);
        enabled.store (false, std::memory_order_release);
        activeSlot.store (-1, std::memory_order_release);
        return;
    }

    const bool useMulti = ! multiStems.empty();
    const double effSeconds = useMulti ? juce::jmin (kMaxMultiTrackSeconds, newSeconds) : newSeconds;

    const int cur = activeSlot.load (std::memory_order_relaxed);
    const int next = (cur == 0) ? 1 : 0;
    auto& slot = slots[(size_t) next];

    // Two quick reconfigures make `next` the slot the audio thread was writing a moment ago: wait for any
    // in-flight push to leave it before reallocating its rings (at most one audio block).
    while (slot.users.load (std::memory_order_seq_cst) != 0)
        juce::Thread::yield();

    slot.keepSamples = juce::jmax (1, (int) std::llround (sampleRate * effSeconds));
    const int totalCap = slot.keepSamples + kGuardSamples;
    slot.rate = sampleRate;
    slot.isMulti = useMulti;

    if (useMulti)
    {
        slot.ring.setSize (0, 0);
        slot.totalWritten.store (0, std::memory_order_relaxed);
        slot.stems.clear();
        slot.stems.reserve (multiStems.size());
        for (const auto& t : multiStems)
        {
            auto sr = std::make_unique<StemRing>();
            sr->kind = t.kind;
            sr->index = t.index;
            auto safeName = juce::File::createLegalFileName (t.name.trim());
            if (safeName.isEmpty())
                safeName = (t.kind == StemTarget::Mix ? "Mix" : (t.kind == StemTarget::Strip ? "Strip" : "Bus") + juce::String (t.index + 1));
            sr->fileStemName = t.kind == StemTarget::Mix
                ? juce::String ("Mix")
                : (t.kind == StemTarget::Strip ? ("Strip_" + juce::String (t.index + 1) + "_" + safeName)
                                               : ("Bus_" + safeName));
            sr->ring.setSize (2, totalCap);
            sr->ring.clear();
            sr->totalWritten.store (0, std::memory_order_relaxed);
            slot.stems.push_back (std::move (sr));
        }
    }
    else
    {
        slot.stems.clear();
        slot.ring.setSize (2, totalCap);
        slot.ring.clear();
        slot.totalWritten.store (0, std::memory_order_relaxed);
    }

    multiTrack.store (useMulti, std::memory_order_release);
    activeSlot.store (next, std::memory_order_seq_cst);
    enabled.store (true, std::memory_order_release);
}

// Marks a slot in use for one push; refuses if configure() switched away from it after we read activeSlot.
struct ReplayBuffer::SlotUse
{
    SlotUse (RingSlot& s, const std::atomic<int>& active, int idx) noexcept : slot (s)
    {
        slot.users.fetch_add (1, std::memory_order_seq_cst);
        ok = active.load (std::memory_order_seq_cst) == idx;
    }
    ~SlotUse() { slot.users.fetch_sub (1, std::memory_order_seq_cst); }
    RingSlot& slot;
    bool ok = false;
};

void ReplayBuffer::pushToBuffer (juce::AudioBuffer<float>& buf, std::atomic<uint64_t>& totalWr,
                                 const float* left, const float* right, int numSamples) noexcept
{
    const int cap = buf.getNumSamples();
    if (cap <= 0 || numSamples <= 0 || left == nullptr)
        return;

    const float* r = (right != nullptr) ? right : left;
    const uint64_t wrStart = totalWr.load (std::memory_order_relaxed);
    int writePos = (int) (wrStart % (uint64_t) cap);
    int done = 0;
    while (done < numSamples)
    {
        const int chunk = juce::jmin (numSamples - done, cap - writePos);
        buf.copyFrom (0, writePos, left + done, chunk);
        buf.copyFrom (1, writePos, r + done, chunk);
        writePos = (writePos + chunk) % cap;
        done += chunk;
    }
    totalWr.store (wrStart + (uint64_t) numSamples, std::memory_order_release);
}

void ReplayBuffer::push (const float* left, const float* right, int numSamples) noexcept
{
    if (! enabled.load (std::memory_order_relaxed) || multiTrack.load (std::memory_order_relaxed) || numSamples <= 0)
        return;

    const int idx = activeSlot.load (std::memory_order_acquire);
    if (idx < 0 || idx >= 2)
        return;

    auto& slot = slots[(size_t) idx];
    const SlotUse use (slot, activeSlot, idx);
    if (use.ok)
        pushToBuffer (slot.ring, slot.totalWritten, left, right, numSamples);
}

void ReplayBuffer::pushStem (int kind, int index, const float* left, const float* right, int numSamples) noexcept
{
    if (! enabled.load (std::memory_order_relaxed) || ! multiTrack.load (std::memory_order_relaxed) || numSamples <= 0)
        return;

    const int idx = activeSlot.load (std::memory_order_acquire);
    if (idx < 0 || idx >= 2)
        return;

    auto& slot = slots[(size_t) idx];
    const SlotUse use (slot, activeSlot, idx);
    if (! use.ok)
        return;
    for (auto& st : slot.stems)
    {
        if (st->kind == kind && (kind == StemTarget::Mix || st->index == index))
        {
            pushToBuffer (st->ring, st->totalWritten, left, right, numSamples);
            break;
        }
    }
}

void ReplayBuffer::pushStrip (int strip, const float* l, const float* r, int n) noexcept { pushStem (StemTarget::Strip, strip, l, r, n); }
void ReplayBuffer::pushBus (int bus, const float* l, const float* r, int n) noexcept     { pushStem (StemTarget::Bus, bus, l, r, n); }
void ReplayBuffer::pushMix (const float* l, const float* r, int n) noexcept              { pushStem (StemTarget::Mix, 0, l, r, n); }

void ReplayBuffer::save (std::function<void (juce::File, juce::String)> onDone)
{
    struct SnapshotStem
    {
        juce::String stemName;
        juce::AudioBuffer<float> audio;
    };

    std::vector<SnapshotStem> multiSnaps;
    auto singleCopy = std::make_shared<juce::AudioBuffer<float>>();
    bool savingMulti = false;
    double sr = 48000.0;

    auto snapshotRing = [] (const juce::AudioBuffer<float>& ring, uint64_t wr, int keep, juce::AudioBuffer<float>& dst) -> bool
    {
        const int cap = ring.getNumSamples();
        const int filled = (int) std::min<uint64_t> (wr, (uint64_t) keep);
        if (cap <= 0 || filled <= 0)
            return false;
        dst.setSize (2, filled);
        const int endPos = (int) (wr % (uint64_t) cap);
        const int start = (endPos - filled + cap) % cap;
        const int first = juce::jmin (filled, cap - start);
        for (int c = 0; c < 2; ++c)
        {
            dst.copyFrom (c, 0, ring, c, start, first);
            if (first < filled)
                dst.copyFrom (c, first, ring, c, 0, filled - first);
        }
        return true;
    };

    {
        const juce::ScopedLock sl (configLock);
        const int idx = activeSlot.load (std::memory_order_acquire);
        if (! enabled.load (std::memory_order_acquire) || idx < 0 || idx >= 2)
        {
            juce::MessageManager::callAsync ([onDone] { onDone ({}, "The replay buffer is empty or switched off."); });
            return;
        }

        const auto& slot = slots[(size_t) idx];
        sr = slot.rate;
        savingMulti = slot.isMulti;

        if (savingMulti)
        {
            for (const auto& st : slot.stems)
            {
                SnapshotStem snap;
                snap.stemName = st->fileStemName;
                if (snapshotRing (st->ring, st->totalWritten.load (std::memory_order_acquire), slot.keepSamples, snap.audio))
                    multiSnaps.push_back (std::move (snap));
            }
            if (multiSnaps.empty())
            {
                juce::MessageManager::callAsync ([onDone] { onDone ({}, "The replay buffer is empty."); });
                return;
            }
        }
        else if (! snapshotRing (slot.ring, slot.totalWritten.load (std::memory_order_acquire), slot.keepSamples, *singleCopy))
        {
            juce::MessageManager::callAsync ([onDone] { onDone ({}, "The replay buffer is empty or switched off."); });
            return;
        }
    }

    const auto fmt = AppSettings::get().recordFormat() == 1 ? Recorder::Format::Flac : Recorder::Format::Wav;
    const int bits = AppSettings::get().recordBitDepth();
    const auto baseFolder = Recorder::getRecordingsFolder();
    baseFolder.createDirectory();
    const auto stamp = "Replay " + juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H-%M-%S");

    if (savingMulti)
    {
        const auto targetDir = baseFolder.getNonexistentChildFile (stamp, "", true);
        targetDir.createDirectory();
        auto sharedSnaps = std::make_shared<std::vector<SnapshotStem>> (std::move (multiSnaps));
        juce::Thread::launch ([sharedSnaps, sr, fmt, bits, targetDir, onDone]
        {
            targetDir.createDirectory();
            juce::String error;
            int writtenCount = 0;
            for (const auto& snap : *sharedSnaps)
            {
                const auto stemFile = targetDir.getChildFile (snap.stemName + extForFormat (fmt));
                if (auto writer = openAudioFile (stemFile, sr, fmt, bits))
                {
                    if (writer->writeFromAudioSampleBuffer (snap.audio, 0, snap.audio.getNumSamples()))
                        ++writtenCount;
                    else
                        error = "Couldn't write " + stemFile.getFileName();
                }
                else
                {
                    error = "Couldn't create " + stemFile.getFileName();
                }
            }
            if (writtenCount == 0 && error.isEmpty())
                error = "No stems could be written.";
            juce::MessageManager::callAsync ([onDone, targetDir, error, writtenCount]
            {
                onDone (writtenCount > 0 ? targetDir : juce::File(), writtenCount > 0 ? juce::String() : error);
            });
        });
        return;
    }

    const auto file = baseFolder.getNonexistentChildFile (stamp, extForFormat (fmt), true);
    file.create();

    juce::Thread::launch ([singleCopy, sr, fmt, bits, file, onDone]
    {
        file.getParentDirectory().createDirectory();
        juce::String error;
        if (auto writer = openAudioFile (file, sr, fmt, bits))
        {
            if (! writer->writeFromAudioSampleBuffer (*singleCopy, 0, singleCopy->getNumSamples()))
                error = "Couldn't write " + file.getFullPathName();
        }
        else
        {
            error = "Couldn't create " + file.getFullPathName();
        }

        juce::MessageManager::callAsync ([onDone, file, error] { onDone (error.isEmpty() ? file : juce::File(), error); });
    });
}
