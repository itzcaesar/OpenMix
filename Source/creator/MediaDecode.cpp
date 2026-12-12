#include "creator/MediaDecode.h"
#include "creator/StreamResolver.h"

#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <propsys.h>
#include <propkey.h>
#include <shobjidl.h>
#include <wrl/client.h>

#pragma comment (lib, "mfplat.lib")
#pragma comment (lib, "mfreadwrite.lib")
#pragma comment (lib, "mfuuid.lib")
#pragma comment (lib, "ole32.lib")
#pragma comment (lib, "propsys.lib")
#pragma comment (lib, "shell32.lib")

using Microsoft::WRL::ComPtr;

namespace
{
// COM on the calling thread (once per thread), then Media Foundation (once per process).
bool startMediaFoundation()
{
    struct Com
    {
        Com() : ok (SUCCEEDED (CoInitializeEx (nullptr, COINIT_MULTITHREADED))) {}
        ~Com() { if (ok) CoUninitialize(); }
        bool ok;   // false on the message thread, which already runs COM: that's fine
    };
    thread_local Com com;
    static const bool mf = SUCCEEDED (MFStartup (MF_VERSION, MFSTARTUP_LITE));
    return mf;
}

ComPtr<IMFSourceReader> openUrlReader (const juce::String& url, bool video, bool allowHwTransforms = true)
{
    if (url.isEmpty() || ! startMediaFoundation())
        return {};

    auto tryOpen = [&] (bool hw) -> ComPtr<IMFSourceReader>
    {
        ComPtr<IMFAttributes> attrs;
        if (video)
        {
            if (FAILED (MFCreateAttributes (&attrs, hw ? 2 : 1))
                || FAILED (attrs->SetUINT32 (MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE)))
                return {};
            if (hw)
                attrs->SetUINT32 (MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
        }

        ComPtr<IMFSourceReader> reader;
        if (FAILED (MFCreateSourceReaderFromURL (url.toWideCharPointer(), attrs.Get(), &reader)))
            return {};

        const auto stream = (DWORD) (video ? MF_SOURCE_READER_FIRST_VIDEO_STREAM : MF_SOURCE_READER_FIRST_AUDIO_STREAM);
        ComPtr<IMFMediaType> type;
        if (FAILED (reader->SetStreamSelection ((DWORD) MF_SOURCE_READER_ALL_STREAMS, FALSE))
            || FAILED (reader->SetStreamSelection (stream, TRUE))
            || FAILED (MFCreateMediaType (&type))
            || FAILED (type->SetGUID (MF_MT_MAJOR_TYPE, video ? MFMediaType_Video : MFMediaType_Audio))
            || FAILED (type->SetGUID (MF_MT_SUBTYPE, video ? MFVideoFormat_RGB32 : MFAudioFormat_Float))
            || FAILED (reader->SetCurrentMediaType (stream, nullptr, type.Get())))
            return {};
        return reader;
    };

    if (video && allowHwTransforms)
        if (auto hw = tryOpen (true))
            return hw;
    return tryOpen (false);
}

// A source reader on the file's first audio (32-bit float) or video (RGB32) stream.
ComPtr<IMFSourceReader> openReader (const juce::File& file, bool video, bool allowHwTransforms = true)
{
    if (! file.existsAsFile())
        return {};
    return openUrlReader (file.getFullPathName(), video, allowHwTransforms);
}

double durationSeconds (IMFSourceReader* reader)
{
    PROPVARIANT v;
    PropVariantInit (&v);
    double seconds = 0.0;
    if (SUCCEEDED (reader->GetPresentationAttribute ((DWORD) MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &v)) && v.vt == VT_UI8)
        seconds = (double) v.uhVal.QuadPart / 1.0e7;
    PropVariantClear (&v);
    return seconds;
}

bool seekReader (IMFSourceReader* reader, double seconds)
{
    PROPVARIANT v;
    PropVariantInit (&v);
    v.vt = VT_I8;
    v.hVal.QuadPart = (LONGLONG) (juce::jmax (0.0, seconds) * 1.0e7);
    const bool ok = SUCCEEDED (reader->SetCurrentPosition (GUID_NULL, v));
    PropVariantClear (&v);
    return ok;
}

juce::String readPropString (IPropertyStore* store, REFPROPERTYKEY key)
{
    if (store == nullptr)
        return {};
    PROPVARIANT pv;
    PropVariantInit (&pv);
    juce::String out;
    if (SUCCEEDED (store->GetValue (key, &pv)))
    {
        if (pv.vt == VT_LPWSTR && pv.pwszVal != nullptr)
            out = juce::String (pv.pwszVal).trim();
        else if (pv.vt == (VT_VECTOR | VT_LPWSTR) && pv.calpwstr.cElems > 0 && pv.calpwstr.pElems != nullptr)
            out = juce::String (pv.calpwstr.pElems[0]).trim();
    }
    PropVariantClear (&pv);
    return out;
}

juce::Image readPropArtwork (IPropertyStore* store)
{
    if (store == nullptr)
        return {};
    PROPVARIANT pv;
    PropVariantInit (&pv);
    juce::Image img;
    if (SUCCEEDED (store->GetValue (PKEY_ThumbnailStream, &pv)) && pv.vt == VT_STREAM && pv.pStream != nullptr)
    {
        STATSTG st {};
        if (SUCCEEDED (pv.pStream->Stat (&st, STATFLAG_NONAME)) && st.cbSize.QuadPart > 0 && st.cbSize.QuadPart <= 8 * 1024 * 1024)
        {
            juce::MemoryBlock mb ((size_t) st.cbSize.QuadPart);
            ULONG got = 0;
            if (SUCCEEDED (pv.pStream->Read (mb.getData(), (ULONG) mb.getSize(), &got)) && got > 0)
                img = juce::ImageFileFormat::loadFrom (mb.getData(), (size_t) got);
        }
    }
    PropVariantClear (&pv);
    return img;
}

constexpr DWORD readFailed = MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR;

class MediaFoundationReader final : public juce::AudioFormatReader
{
public:
    explicit MediaFoundationReader (ComPtr<IMFSourceReader> r)
        : AudioFormatReader (nullptr, "Media Foundation"), reader (std::move (r)) {}

    bool init (bool allowUnknownLength = false)
    {
        ComPtr<IMFMediaType> type;
        if (FAILED (reader->GetCurrentMediaType ((DWORD) MF_SOURCE_READER_FIRST_AUDIO_STREAM, &type)))
            return false;
        const auto rate = MFGetAttributeUINT32 (type.Get(), MF_MT_AUDIO_SAMPLES_PER_SECOND, 0);
        const auto channels = MFGetAttributeUINT32 (type.Get(), MF_MT_AUDIO_NUM_CHANNELS, 0);
        if (rate == 0 || channels == 0)
            return false;
        sampleRate = rate;
        numChannels = channels;
        bitsPerSample = 32;
        usesFloatingPointData = true;
        lengthInSamples = (juce::int64) (durationSeconds (reader.Get()) * rate);
        if (lengthInSamples <= 0 && allowUnknownLength)
        {
            liveStream = true;
            lengthInSamples = (juce::int64) rate * 86400;   // 24h continuous sentinel for live streams
        }
        return lengthInSamples > 0;
    }

    bool readSamples (int* const* dest, int numDest, int offset, juce::int64 start, int num) override
    {
        startMediaFoundation();   // COM on the read-ahead or waveform thread
        auto silence = [&] (int n)
        {
            for (int c = 0; c < numDest; ++c)
                if (dest[c] != nullptr)
                    juce::FloatVectorOperations::clear (reinterpret_cast<float*> (dest[c]) + offset, n);
            start += n; offset += n; num -= n;
        };

        bool seekAttempted = false;
        while (num > 0)
        {
            const auto end = bufStart + bufFrames;
            if (start >= bufStart && start < end)
            {
                const auto ch = (int) numChannels;   // per block: a mid-stream format change can alter it
                const int n = (int) juce::jmin ((juce::int64) num, end - start);
                const float* src = buf.data() + (start - bufStart) * ch;
                for (int c = 0; c < numDest; ++c)
                {
                    if (dest[c] == nullptr)
                        continue;
                    auto* d = reinterpret_cast<float*> (dest[c]) + offset;
                    if (ch >= 6 && numDest == 2)
                    {
                        // Fold surround layouts (5.1 / 7.1: FL, FR, FC, LFE, BL, BR, [SL, SR]) cleanly to stereo.
                        const float sideFactor = ch >= 8 ? 0.35f : 0.0f;
                        for (int i = 0; i < n; ++i)
                        {
                            const float* frame = src + i * ch;
                            const float side = sideFactor > 0.0f ? sideFactor * frame[c == 0 ? 6 : 7] : 0.0f;
                            d[i] = 0.65f * frame[c] + 0.46f * frame[2] + 0.25f * frame[3] + 0.42f * frame[c == 0 ? 4 : 5] + side;
                        }
                    }
                    else if (ch > 2 && numDest == 2)
                    {
                        const float extraGain = 1.0f / (float) (ch - 1);
                        for (int i = 0; i < n; ++i)
                        {
                            float sum = src[i * ch + c];
                            for (int ec = 2; ec < ch; ++ec)
                                sum += src[i * ch + ec] * extraGain;
                            d[i] = sum * 0.75f;
                        }
                    }
                    else if (c < ch)
                    {
                        for (int i = 0; i < n; ++i)
                            d[i] = src[i * ch + c];
                    }
                    else
                    {
                        juce::FloatVectorOperations::clear (d, n);
                    }
                }
                start += n; offset += n; num -= n;
                continue;
            }

            // Not buffered: decode sequentially when at or near cursor; seek at most once per read
            // (AAC/M4A keyframe seeks can land > 1 s prior to `start`, so we must advance forward cleanly
            // rather than looping seekTo() forever!).
            if (! liveStream && ! seekAttempted && (start < bufStart || start > end + (juce::int64) sampleRate * 2))
            {
                seekAttempted = true;
                if (! seekTo (start))
                    return false;
            }
            if (! decodeNext())
            {
                if (decodeErrored || liveStream)
                    return false;
                break;
            }
            if (! liveStream && afterSeek == false && bufFrames > 0 && bufStart + bufFrames <= start)
                continue;   // still catching up from an earlier seek keyframe
            if (! liveStream && start < bufStart)
                silence ((int) juce::jmin ((juce::int64) num, bufStart - start));   // the decoder resumed just past it
            else if (liveStream && bufFrames > 0)
                bufStart = start;   // continuous live stream slides cleanly along caller cursor
        }
        if (num > 0)
            silence (num);   // end of the file
        return true;
    }

private:
    bool seekTo (juce::int64 sample)
    {
        bufFrames = 0;
        bufStart = sample;
        afterSeek = true;
        decodeErrored = false;
        return seekReader (reader.Get(), (double) sample / sampleRate);
    }

    bool decodeNext()
    {
        DWORD flags = 0;
        LONGLONG time = 0;
        ComPtr<IMFSample> sample;
        if (FAILED (reader->ReadSample ((DWORD) MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, nullptr, &flags, &time, &sample))
            || (flags & MF_SOURCE_READERF_ERROR) != 0)
        {
            decodeErrored = true;
            return false;
        }
        if ((flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) != 0)
        {
            ComPtr<IMFMediaType> type;
            if (SUCCEEDED (reader->GetCurrentMediaType ((DWORD) MF_SOURCE_READER_FIRST_AUDIO_STREAM, &type)))
            {
                const auto rate = MFGetAttributeUINT32 (type.Get(), MF_MT_AUDIO_SAMPLES_PER_SECOND, 0);
                const auto channels = MFGetAttributeUINT32 (type.Get(), MF_MT_AUDIO_NUM_CHANNELS, 0);
                if (rate > 0) sampleRate = rate;
                if (channels > 0) numChannels = channels;
            }
        }
        if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0)
            return false;
        if (sample == nullptr)
        {
            if (++nullTickCount > 8)
            {
                decodeErrored = true;
                return false;
            }
            return true;   // a brief gap in the stream: wait for next sample
        }
        nullTickCount = 0;

        bufStart = afterSeek ? (juce::int64) std::llround ((double) time * sampleRate / 1.0e7) : bufStart + bufFrames;
        afterSeek = false;
        bufFrames = 0;

        ComPtr<IMFMediaBuffer> mb;
        BYTE* data = nullptr;
        DWORD bytes = 0;
        if (FAILED (sample->ConvertToContiguousBuffer (&mb)) || FAILED (mb->Lock (&data, nullptr, &bytes)))
        {
            decodeErrored = true;
            return false;
        }
        bufFrames = (int) (bytes / (sizeof (float) * numChannels));
        const auto* f = reinterpret_cast<const float*> (data);
        buf.assign (f, f + (size_t) bufFrames * numChannels);
        mb->Unlock();
        return true;
    }

    ComPtr<IMFSourceReader> reader;
    std::vector<float> buf;   // interleaved
    juce::int64 bufStart = 0;
    int bufFrames = 0;
    int nullTickCount = 0;
    bool afterSeek = true;    // take the next block's position from its timestamp
    bool liveStream = false;
    bool decodeErrored = false;
};
} // namespace

bool inspectMediaFile (const juce::File& file, MediaMetadata& out, bool loadArtwork)
{
    out = {};
    if (! file.existsAsFile())
        return false;

    startMediaFoundation();

    // Parse Windows property store for tags + embedded thumbnail/artwork quickly.
    {
        ComPtr<IPropertyStore> store;
        if (SUCCEEDED (SHGetPropertyStoreFromParsingName (file.getFullPathName().toWideCharPointer(), nullptr, GPS_DEFAULT, IID_PPV_ARGS (&store))))
        {
            out.title  = readPropString (store.Get(), PKEY_Title);
            out.artist = readPropString (store.Get(), PKEY_Music_Artist);
            if (out.artist.isEmpty())
                out.artist = readPropString (store.Get(), PKEY_Author);
            out.album  = readPropString (store.Get(), PKEY_Music_AlbumTitle);
            if (loadArtwork)
                out.artwork = readPropArtwork (store.Get());
        }
    }

    // Open reader cleanly to query exact duration & verify at least one decodable video frame
    // (filters out unplayable YouTube DASH fmp4 containers where Windows MF returns ENDOFSTREAM at t=0).
    if (auto vid = openReader (file, true))
    {
        ComPtr<IMFMediaType> type;
        if (SUCCEEDED (vid->GetCurrentMediaType ((DWORD) MF_SOURCE_READER_FIRST_VIDEO_STREAM, &type)))
        {
            DWORD vFlags = 0;
            LONGLONG vTs = 0;
            ComPtr<IMFSample> probeSample;
            bool canDecodeFrame = false;
            for (int tries = 0; tries < 4; ++tries)
            {
                if (FAILED (vid->ReadSample ((DWORD) MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &vFlags, &vTs, &probeSample))
                    || (vFlags & readFailed) != 0)
                    break;
                if (probeSample != nullptr)
                {
                    canDecodeFrame = true;
                    break;
                }
            }

            UINT32 w = 0, h = 0, num = 0, den = 0;
            MFGetAttributeSize (type.Get(), MF_MT_FRAME_SIZE, &w, &h);
            MFGetAttributeRatio (type.Get(), MF_MT_FRAME_RATE, &num, &den);
            if (canDecodeFrame && w > 0 && h > 0)
            {
                out.hasVideo = true;
                out.videoWidth = (int) w;
                out.videoHeight = (int) h;
                if (den > 0)
                    out.fps = (double) num / (double) den;
                MFVideoArea area {};
                if (SUCCEEDED (type->GetBlob (MF_MT_MINIMUM_DISPLAY_APERTURE, (UINT8*) &area, sizeof (area), nullptr)))
                {
                    out.videoWidth  = juce::jlimit (1, (int) w, (int) area.Area.cx);
                    out.videoHeight = juce::jlimit (1, (int) h, (int) area.Area.cy);
                }
                const UINT32 rot = MFGetAttributeUINT32 (type.Get(), MF_MT_VIDEO_ROTATION, 0);
                if (rot == 90 || rot == 270)
                    std::swap (out.videoWidth, out.videoHeight);
            }
            out.durationSec = durationSeconds (vid.Get());
        }
    }

    if (out.durationSec <= 0.0)
    {
        if (auto aud = createMediaFoundationReader (file))
            out.durationSec = (double) aud->lengthInSamples / juce::jmax (1.0, aud->sampleRate);
    }

    if (out.durationSec <= 0.0)
    {
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        if (std::unique_ptr<juce::AudioFormatReader> r { fm.createReaderFor (file) })
            out.durationSec = (double) r->lengthInSamples / juce::jmax (1.0, r->sampleRate);
    }

    if (out.title.isEmpty())
    {
        const auto base = file.getFileNameWithoutExtension();
        const int sep = base.indexOf (" - ");
        if (sep > 0 && sep + 3 < base.length() && out.artist.isEmpty())
        {
            out.artist = base.substring (0, sep).trim();
            out.title  = base.substring (sep + 3).trim();
        }
        else
        {
            out.title = base;
        }
    }

    return out.durationSec > 0.0;
}

std::unique_ptr<juce::AudioFormatReader> createMediaFoundationReader (const juce::File& file)
{
    auto source = openReader (file, false);
    if (source == nullptr)
        return {};
    auto reader = std::make_unique<MediaFoundationReader> (std::move (source));
    if (! reader->init (false))
        return {};
    return reader;
}

std::unique_ptr<juce::AudioFormatReader> createMediaFoundationUrlReader (const juce::String& url)
{
    if (StreamResolver::isOffline())
        return {};
    auto source = openUrlReader (url, false);
    if (source == nullptr)
        return {};
    auto reader = std::make_unique<MediaFoundationReader> (std::move (source));
    if (! reader->init (true))
        return {};
    return reader;
}

//==============================================================================
struct VideoFrames::Reader
{
    ComPtr<IMFSourceReader> source;
    int width = 0, height = 0;   // the visible picture, inside the decoded frame
    int rotation = 0;            // clockwise rotation degrees from MF_MT_VIDEO_ROTATION
    LONG stride = 0;
    ComPtr<IMFSample> pending;   // decoded, but not due yet
    double pendingTime = 0.0;
    bool ended = false;
};

// Frame size, stride, visible aperture and rotation of the reader's current video type.
bool VideoFrames::readGeometry (Reader& r)
{
    ComPtr<IMFMediaType> type;
    if (FAILED (r.source->GetCurrentMediaType ((DWORD) MF_SOURCE_READER_FIRST_VIDEO_STREAM, &type)))
        return false;
    UINT32 w = 0, h = 0;
    MFGetAttributeSize (type.Get(), MF_MT_FRAME_SIZE, &w, &h);
    if (w == 0 || h == 0)
        return false;
    r.width = (int) w;
    r.height = (int) h;
    r.stride = (LONG) (INT32) MFGetAttributeUINT32 (type.Get(), MF_MT_DEFAULT_STRIDE, w * 4);

    // Decoders pad the frame (1080 lines come out as 1088): show only the picture.
    MFVideoArea area {};
    if (SUCCEEDED (type->GetBlob (MF_MT_MINIMUM_DISPLAY_APERTURE, (UINT8*) &area, sizeof (area), nullptr)))
    {
        r.width = juce::jlimit (1, (int) w, (int) area.Area.cx);
        r.height = juce::jlimit (1, (int) h, (int) area.Area.cy);
    }
    r.rotation = (int) MFGetAttributeUINT32 (type.Get(), MF_MT_VIDEO_ROTATION, 0);
    return true;
}

VideoFrames::VideoFrames() : juce::Thread ("OpenMix video frames") {}

VideoFrames::~VideoFrames()
{
    close();
}

bool VideoFrames::open (const juce::File& file)
{
    close();
    auto source = openReader (file, true, true);
    if (source == nullptr)
        return false;

    auto r = std::make_unique<Reader>();
    r->source = std::move (source);
    if (! readGeometry (*r))
        return false;
    const bool swapped = (r->rotation == 90 || r->rotation == 270);
    naturalW.store (swapped ? r->height : r->width, std::memory_order_relaxed);
    naturalH.store (swapped ? r->width  : r->height, std::memory_order_relaxed);
    durationSec.store (durationSeconds (r->source.Get()), std::memory_order_relaxed);

    reader = std::move (r);
    target.store (0.0, std::memory_order_relaxed);
    forceSeek.store (true, std::memory_order_release);
    startThread (juce::Thread::Priority::low);
    return true;
}

void VideoFrames::close()
{
    stopThread (2000);
    reader.reset();
    naturalW.store (0, std::memory_order_relaxed);
    naturalH.store (0, std::memory_order_relaxed);
    durationSec.store (0.0, std::memory_order_relaxed);
    const juce::ScopedLock sl (frameLock);
    frame = {};
}

void VideoFrames::seek (double seconds) noexcept
{
    target.store (juce::jmax (0.0, seconds), std::memory_order_relaxed);
    forceSeek.store (true, std::memory_order_release);
    notify();
}

juce::Image VideoFrames::getFrame() const
{
    const juce::ScopedLock sl (frameLock);
    return frame;
}

void VideoFrames::run()
{
    startMediaFoundation();   // COM on this thread
    auto& r = *reader;
    ComPtr<IMFSample> latest;
    double lastTarget = 0.0;
    bool needPublishOne = true;

    auto publish = [&] (IMFSample* sample)
    {
        ComPtr<IMFMediaBuffer> mb;
        if (FAILED (sample->GetBufferByIndex (0, &mb)))
            return;
        ComPtr<IMF2DBuffer> mb2;
        BYTE* top = nullptr;
        LONG pitch = 0;
        const bool locked2d = SUCCEEDED (mb.As (&mb2)) && SUCCEEDED (mb2->Lock2D (&top, &pitch));
        if (! locked2d)
        {
            DWORD bytes = 0;
            if (FAILED (mb->Lock (&top, nullptr, &bytes)))
                return;
            pitch = r.stride;
            if (pitch < 0)
                top += (size_t) (r.height - 1) * (size_t) -pitch;   // bottom-up: the top line is last
        }

        const int maxW = maxDisplayWidth.load (std::memory_order_relaxed);
        const bool swapped = (r.rotation == 90 || r.rotation == 270);
        const int dispRefW = swapped ? r.height : r.width;
        const int step = juce::jmax (1, dispRefW / juce::jmax (160, maxW));
        const int sampleW = juce::jmax (1, r.width / step);
        const int sampleH = juce::jmax (1, r.height / step);
        const int outW = swapped ? sampleH : sampleW;
        const int outH = swapped ? sampleW : sampleH;
        juce::Image img (juce::Image::ARGB, outW, outH, false);
        {
            juce::Image::BitmapData out (img, juce::Image::BitmapData::writeOnly);
            if (r.rotation == 90)
            {
                for (int y = 0; y < outH; ++y)
                {
                    auto* line = reinterpret_cast<juce::uint32*> (out.getLinePointer (y));
                    const int sx = y;
                    for (int x = 0; x < outW; ++x)
                    {
                        const int sy = sampleH - 1 - x;
                        const auto* in = reinterpret_cast<const juce::uint32*> (top + (ptrdiff_t) sy * step * pitch);
                        line[x] = in[sx * step] | 0xff000000u;
                    }
                }
            }
            else if (r.rotation == 180)
            {
                for (int y = 0; y < outH; ++y)
                {
                    const int sy = sampleH - 1 - y;
                    const auto* in = reinterpret_cast<const juce::uint32*> (top + (ptrdiff_t) sy * step * pitch);
                    auto* line = reinterpret_cast<juce::uint32*> (out.getLinePointer (y));
                    for (int x = 0; x < outW; ++x)
                        line[x] = in[(sampleW - 1 - x) * step] | 0xff000000u;
                }
            }
            else if (r.rotation == 270)
            {
                for (int y = 0; y < outH; ++y)
                {
                    auto* line = reinterpret_cast<juce::uint32*> (out.getLinePointer (y));
                    const int sx = sampleW - 1 - y;
                    for (int x = 0; x < outW; ++x)
                    {
                        const int sy = x;
                        const auto* in = reinterpret_cast<const juce::uint32*> (top + (ptrdiff_t) sy * step * pitch);
                        line[x] = in[sx * step] | 0xff000000u;
                    }
                }
            }
            else if (step >= 2)
            {
                const int half = step / 2;
                for (int y = 0; y < outH; ++y)
                {
                    const auto* in0 = reinterpret_cast<const juce::uint32*> (top + (ptrdiff_t) (y * step) * pitch);
                    const auto* in1 = reinterpret_cast<const juce::uint32*> (top + (ptrdiff_t) (y * step + half) * pitch);
                    auto* line = reinterpret_cast<juce::uint32*> (out.getLinePointer (y));
                    for (int x = 0; x < outW; ++x)
                    {
                        const int sx = x * step;
                        const juce::uint32 p0 = (in0[sx] & 0xfcfcfcu) >> 2;
                        const juce::uint32 p1 = (in0[sx + half] & 0xfcfcfcu) >> 2;
                        const juce::uint32 p2 = (in1[sx] & 0xfcfcfcu) >> 2;
                        const juce::uint32 p3 = (in1[sx + half] & 0xfcfcfcu) >> 2;
                        line[x] = (p0 + p1 + p2 + p3) | 0xff000000u;
                    }
                }
            }
            else
            {
                for (int y = 0; y < outH; ++y)
                {
                    const auto* in = reinterpret_cast<const juce::uint32*> (top + (ptrdiff_t) y * step * pitch);
                    auto* line = reinterpret_cast<juce::uint32*> (out.getLinePointer (y));
                    for (int x = 0; x < outW; ++x)
                        line[x] = in[x * step] | 0xff000000u;   // BGRX to opaque ARGB
                }
            }
        }
        locked2d ? mb2->Unlock2D() : mb->Unlock();

        {
            const juce::ScopedLock sl (frameLock);
            frame = img;
        }
        frameSeq.fetch_add (1, std::memory_order_release);
    };

    while (! threadShouldExit())
    {
        const double t = target.load (std::memory_order_relaxed);
        const bool explicitSeek = forceSeek.exchange (false, std::memory_order_acq_rel);
        // Explicit seeks or jumps trigger instant keyframe seek; small steps decode sequentially.
        if (explicitSeek || t < lastTarget - 0.15 || t > lastTarget + 0.75)
        {
            seekReader (r.source.Get(), t);
            r.pending.Reset();
            r.ended = false;
            latest.Reset();
            needPublishOne = true;
        }
        lastTarget = t;

        if (r.pending == nullptr && ! r.ended)
        {
            DWORD flags = 0;
            LONGLONG time = 0;
            ComPtr<IMFSample> sample;
            if (FAILED (r.source->ReadSample ((DWORD) MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &flags, &time, &sample))
                || (flags & readFailed) != 0)
            {
                r.ended = true;
            }
            else if ((flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) != 0 && ! readGeometry (r))
            {
                r.ended = true;   // new frame layout unknown: stop rather than read past the buffer
            }
            else if (sample != nullptr)
            {
                r.pending = std::move (sample);
                r.pendingTime = (double) time / 1.0e7;
            }
        }

        // Advance sequentially up to t (or force-publish the very first decoded frame after a seek).
        if (r.pending != nullptr && (r.pendingTime <= t || needPublishOne))
        {
            latest = std::move (r.pending);
            needPublishOne = false;
            if (r.pendingTime <= t)
                continue;
        }
        if (latest != nullptr)
        {
            publish (latest.Get());
            latest.Reset();
        }
        wait (r.ended ? 100 : 8);
    }
}
