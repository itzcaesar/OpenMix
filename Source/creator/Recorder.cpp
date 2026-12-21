#include "creator/Recorder.h"
#include <bit>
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
        if (file.exists()) return {};
        if (fmt == Recorder::Format::Mp3)
            return openMp3Writer (file, sampleRate);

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
    if (AppSettings::hasTemporaryProfile()) return AppSettings::getLogFolder().getChildFile ("Recordings");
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

        const auto cleanName = juce::File::createLegalFileName (t.name).substring (0, 120);
        const auto file = lastFolder.getNonexistentChildFile (cleanName + suffix, ext, true);
        auto writer = openAudioFile (file, startedAtRate, activeFormat, activeBits);
        if (writer == nullptr)
        {
            error = "Couldn't write " + file.getFullPathName();
            return false;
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

int64_t Recorder::availableBytes (const juce::File& folder) const
{
    if (freeBytesOverride >= 0)
        return freeBytesOverride;

    return diskSpace (folder);
}

int64_t Recorder::diskSpace (const juce::File& folder)
{
    // JUCE reports zero on query failure too. Keep unknown space distinct from a full volume.
    ULARGE_INTEGER bytes {};
    const auto path = folder.getFullPathName() + "\\";
    return GetDiskFreeSpaceExW (path.toWideCharPointer(), &bytes, nullptr, nullptr)
               ? (int64_t) bytes.QuadPart : -1;
}

bool Recorder::start (const std::vector<Target>& targets, double sampleRate, juce::String& error)
{
    stop();

    const auto rootDir = getRecordingsFolder();
    rootDir.createDirectory();
    const int64_t freeBytes = availableBytes (rootDir);
    if (freeBytes >= 0 && freeBytes < kStopFreeBytes)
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

    if (targets.size() > maxTargets)
    {
        error = "Too many recording tracks selected.";
        return false;
    }
    for (const auto& t : targets)
        if (! t.isMix && ! juce::isPositiveAndBelow (t.index, maxTargets))
        {
            error = "Invalid recording source.";
            return false;
        }
    for (auto& count : rejected) count.store (0);
    activeTargets = targets;
    lastFolder = folder;
    startedAtRate = sampleRate > 0.0 ? sampleRate : 48000.0;
    const int fmtSetting = AppSettings::get().recordFormat();
    activeFormat = fmtSetting == 1 ? Format::Flac : fmtSetting == 2 ? Format::Mp3 : Format::Wav;
    activeBits = AppSettings::get().recordBitDepth();
    warnedLowDisk = false;

    if (! openPartWriters (1, error))
        return false;

    markers = 0;
    startedAtMs = juce::Time::getMillisecondCounter();
    recording.store (true, std::memory_order_release);
    return true;
}

bool Recorder::addMarker (const juce::String& label, juce::String& error)
{
    error.clear();
    if (! isRecording() || slots.empty())
    {
        error = "Start recording before adding a marker.";
        return false;
    }

    // Do not take the writer lock. The message thread owns the slots, and the
    // longest accepted stem keeps time even if a different source disappears.
    uint64_t frames = 0;
    for (const auto& s : slots)
        frames = std::max (frames, s.framesInPart.load (std::memory_order_relaxed));
    const auto stamp = juce::String ((double) frames / startedAtRate, 6);
    auto name = label.replaceCharacters ("\t\r\n", "   ").trim().substring (0, 120);
    if (name.isEmpty()) name = "Marker " + juce::String (markers + 1);
    const auto file = lastFolder.getChildFile (currentPart == 1 ? juce::String ("Markers.txt")
                                            : "Markers_part" + juce::String (currentPart) + ".txt");
    const auto line = stamp + "\t" + stamp + "\t" + name + "\n";
    if (! file.appendData (line.toRawUTF8(), line.getNumBytesAsUTF8()))
    {
        error = "Could not save a marker in " + file.getFileName();
        return false;
    }
    ++markers;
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

    const int64_t freeBytes = availableBytes (lastFolder);
    if (freeBytes >= 0 && freeBytes < kStopFreeBytes)
    {
        stop();
        stoppedOut = true;
        message = "Recording stopped safely: less than 128 MB free on disk.";
        return true;
    }

    bool emitted = false;
    if (! warnedLowDisk && freeBytes >= 0 && freeBytes < kWarnFreeBytes)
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

juce::String Recorder::lostAudioReport() const
{
    juce::StringArray losses;
    for (const auto& t : activeTargets)
    {
        auto count = rejected[(size_t) keyFor (t.isBus, t.index, t.isMix)].load();
        if (count != 0) losses.add (t.name + " (" + juce::String ((juce::int64) count) + " frames)");
    }
    return losses.isEmpty() ? juce::String() : "Audio dropped in " + losses.joinIntoString (", ");
}

double Recorder::getElapsedSeconds() const
{
    return recording.load() ? (juce::Time::getMillisecondCounter() - startedAtMs) / 1000.0 : 0.0;
}

void Recorder::write (bool isBus, int index, bool isMix, const float* left, const float* right, int numSamples) noexcept
{
    if (! recording.load (std::memory_order_relaxed) || numSamples <= 0)
        return;

    const int key = keyFor (isBus, index, isMix);
    if (! juce::isPositiveAndBelow (key, (int) rejected.size())) return;
    const auto lost = [&] { rejected[(size_t) key].fetch_add ((uint64_t) numSamples, std::memory_order_relaxed); };
    const juce::ScopedTryLock sl (lock);
    if (! sl.isLocked())
    {
        lost();
        return;
    }

    for (auto& s : slots)
        if (s.isMix == isMix && (isMix || (s.isBus == isBus && s.index == index)) && s.writer != nullptr)
        {
            const float* chans[2] { left, right };
            if (s.writer->write (chans, numSamples))
                s.framesInPart.fetch_add ((uint64_t) numSamples, std::memory_order_relaxed);
            else
                lost();
        }
}

void Recorder::writeBus (int bus, const float* l, const float* r, int n) noexcept     { write (true, bus, false, l, r, n); }
void Recorder::writeStrip (int strip, const float* l, const float* r, int n) noexcept { write (false, strip, false, l, r, n); }
void Recorder::writeMix (const float* l, const float* r, int n) noexcept              { write (false, -1, true, l, r, n); }

//==============================================================================
// ReplayBuffer (wait-free audio push, single-bus or multi-track isolated stems)

void ReplayBuffer::prepareAfterRestart (double sampleRate)
{
    const juce::ScopedLock sl (configLock);
    if (! isEnabled()) return;
    configure (sampleRate, getSeconds(), configuredStems);
    restarted.store (true);
}

void ReplayBuffer::configure (double sampleRate, double newSeconds, std::vector<StemTarget> multiStems)
{
    const juce::ScopedLock sl (configLock);
    configuredSeconds = newSeconds;
    configuredStems = multiStems;

    // Unpublish the old bank before dropping its rings. A push that already
    // claimed it can finish, and exports own references to the rings they read.
    auto publish = [this] (int next)
    {
        const int previous = activeSlot.exchange (next, std::memory_order_seq_cst);
        if (previous < 0) return;
        auto& retired = slots[(size_t) previous];
        while (retired.users.load (std::memory_order_seq_cst) != 0)
            juce::Thread::yield();
        retired.stems.clear();
    };

    if (newSeconds <= 0.0 || sampleRate <= 0.0)
    {
        multiTrack.store (false, std::memory_order_release);
        enabled.store (false, std::memory_order_release);
        publish (-1);
        return;
    }

    const bool useMulti = ! multiStems.empty();
    const double effSeconds = useMulti ? juce::jmin (kMaxMultiTrackSeconds, newSeconds) : newSeconds;

    const int cur = activeSlot.load (std::memory_order_relaxed);
    const int next = (cur == 0) ? 1 : 0;
    auto& slot = slots[(size_t) next];

    slot.keepSamples = juce::jmax (1, (int) std::llround (sampleRate * effSeconds));
    const int totalCap = slot.keepSamples + kGuardSamples;
    slot.rate = sampleRate;
    slot.isMulti = useMulti;

    slot.stems.clear();
    if (useMulti)
    {
        slot.stems.reserve (multiStems.size());
        for (const auto& t : multiStems)
        {
            auto sr = std::make_shared<StemRing> (totalCap);
            sr->kind = t.kind;
            sr->index = t.index;
            auto safeName = juce::File::createLegalFileName (t.name.trim()).substring (0, 120);
            if (safeName.isEmpty())
                safeName = (t.kind == StemTarget::Mix ? "Mix" : (t.kind == StemTarget::Strip ? "Strip" : "Bus") + juce::String (t.index + 1));
            sr->fileStemName = t.kind == StemTarget::Mix
                ? juce::String ("Mix")
                : (t.kind == StemTarget::Strip ? ("Strip_" + juce::String (t.index + 1) + "_" + safeName)
                                               : ("Bus_" + juce::String (t.index + 1) + "_" + safeName));
            slot.stems.push_back (std::move (sr));
        }
    }
    else
        slot.stems.push_back (std::make_shared<StemRing> (totalCap));

    multiTrack.store (useMulti, std::memory_order_release);
    publish (next);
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

void ReplayBuffer::StemRing::push (const float* left, const float* right, int n) noexcept
{
    static_assert (std::atomic<uint64_t>::is_always_lock_free);
    if (left == nullptr || n <= 0) return;
    if (right == nullptr) right = left;
    const auto start = totalWritten.load (std::memory_order_relaxed);
    auto pos = (int) (start % (uint64_t) size);
    writingThrough.store (start + n, std::memory_order_release);
    for (int i = 0; i < n; ++i)
    {
        const std::array<float, 2> pair { left[i], right[i] };
        frames[(size_t) pos].store (std::bit_cast<uint64_t> (pair), std::memory_order_release);
        if (++pos == size) pos = 0;
    }
    totalWritten.store (start + n, std::memory_order_release);
}

bool ReplayBuffer::StemRing::read (uint64_t start, int count, juce::AudioBuffer<float>& dest) const noexcept
{
    auto pos = (int) (start % (uint64_t) size);
    auto* l = dest.getWritePointer (0);
    auto* r = dest.getWritePointer (1);
    for (int i = 0; i < count; ++i)
    {
        const auto pair = std::bit_cast<std::array<float, 2>> (frames[(size_t) pos].load (std::memory_order_acquire));
        l[i] = pair[0];
        r[i] = pair[1];
        if (++pos == size) pos = 0;
    }
    return writingThrough.load (std::memory_order_acquire) <= start + (uint64_t) size;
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
    if (use.ok && ! slot.isMulti)
        slot.stems.front()->push (left, right, numSamples);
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
    if (! use.ok || ! slot.isMulti)
        return;
    for (auto& st : slot.stems)
    {
        if (st->kind == kind && (kind == StemTarget::Mix || st->index == index))
        {
            st->push (left, right, numSamples);
            break;
        }
    }
}

void ReplayBuffer::pushStrip (int strip, const float* l, const float* r, int n) noexcept { pushStem (StemTarget::Strip, strip, l, r, n); }
void ReplayBuffer::pushBus (int bus, const float* l, const float* r, int n) noexcept     { pushStem (StemTarget::Bus, bus, l, r, n); }
void ReplayBuffer::pushMix (const float* l, const float* r, int n) noexcept              { pushStem (StemTarget::Mix, 0, l, r, n); }

void ReplayBuffer::save (std::function<void (juce::File, juce::String)> onDone)
{
    if (saving->exchange (true))
    {
        juce::MessageManager::callAsync ([onDone] { onDone ({}, "A replay is already being saved."); });
        return;
    }

    // Only the worker holds extra references. Reconfiguration can immediately
    // replace either bank without affecting an outstanding export.
    std::vector<std::shared_ptr<StemRing>> stems;
    juce::StringArray missing;
    bool multi = false;
    double rate = 0;
    int keep = 0;
    uint64_t end = UINT64_MAX;
    {
        const juce::ScopedLock sl (configLock);
        const int idx = activeSlot.load();
        if (idx >= 0 && enabled.load())
        {
            const auto& slot = slots[(size_t) idx];
            multi = slot.isMulti;
            rate = slot.rate;
            keep = slot.keepSamples;
            for (const auto& stem : slot.stems)
            {
                const auto written = stem->totalWritten.load (std::memory_order_acquire);
                if (written == 0)
                    missing.add (stem->fileStemName);
                else
                {
                    end = std::min (end, written);
                    stems.push_back (stem);
                }
            }
        }
    }
    if (stems.empty())
    {
        saving->store (false);
        juce::MessageManager::callAsync ([onDone] { onDone ({}, "The replay buffer is empty or switched off."); });
        return;
    }

    const auto fmt = AppSettings::get().recordFormat() == 1 ? Recorder::Format::Flac : Recorder::Format::Wav;
    const int bits = AppSettings::get().recordBitDepth();
    const auto base = Recorder::getRecordingsFolder();
    const auto stamp = "Replay " + juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H-%M-%S");
    auto busy = saving;
    juce::Thread::launch ([=]() mutable
    {
        const auto dir = multi ? base.getNonexistentChildFile (stamp, "", true) : base;
        dir.createDirectory();
        struct Output
        {
            juce::File file;
            std::unique_ptr<juce::AudioFormatWriter> writer;
        };
        std::vector<Output> outputs;
        for (const auto& stem : stems)
        {
            const auto file = dir.getNonexistentChildFile (multi ? stem->fileStemName : stamp, extForFormat (fmt), true);
            outputs.push_back ({ file, openAudioFile (file, rate, fmt, bits) });
        }

        // Interleave stems oldest-first so every reader advances beyond the
        // overwrite guard together. Do not allocate an entire take per stem.
        constexpr int chunk = 4096;
        juce::AudioBuffer<float> audio (2, chunk);
        const auto start = end - std::min (end, (uint64_t) keep);
        for (auto frame = start; frame < end; frame += chunk)
        {
            const auto n = (int) std::min<uint64_t> (end - frame, chunk);
            for (size_t i = 0; i < stems.size(); ++i)
            {
                auto& out = outputs[i];
                if (out.writer && (! stems[i]->read (frame, n, audio)
                                 || ! out.writer->writeFromAudioSampleBuffer (audio, 0, n)))
                {
                    out.writer.reset();
                    out.file.deleteFile();
                }
            }
        }
        int written = 0;
        for (auto& out : outputs)
        {
            const bool ok = out.writer != nullptr;
            out.writer.reset();
            if (ok && out.file.getSize() > 0) ++written;
            else missing.add (out.file.getFileName());
        }
        const auto result = written == 0 ? juce::File() : (multi ? dir : outputs.front().file);
        const auto error = missing.isEmpty() ? juce::String() : "Missing or incomplete tracks: " + missing.joinIntoString (", ");
        busy->store (false);
        juce::MessageManager::callAsync ([onDone, result, error] { onDone (result, error); });
    });
}
