#include "creator/WindowsMediaKeys.h"

#ifdef _WIN32

#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>
#include <roapi.h>
#include <winstring.h>
#include <wrl/client.h>
#include <wrl/implements.h>
#include <wrl/event.h>
#include <windows.media.h>
#include <systemmediatransportcontrolsinterop.h>

namespace
{
    namespace AbMedia = ABI::Windows::Media;
    namespace AbFound = ABI::Windows::Foundation;
    using Microsoft::WRL::ComPtr;

    struct CombaseFns
    {
        using RoGetActFn = HRESULT (WINAPI*) (HSTRING, REFIID, void**);
        using WinCreateStrRefFn = HRESULT (WINAPI*) (PCWSTR, UINT32, HSTRING_HEADER*, HSTRING*);

        RoGetActFn roGetAct = nullptr;
        WinCreateStrRefFn winCreateRef = nullptr;
        HMODULE mod = nullptr;
        bool attempted = false;

        bool load()
        {
            if (attempted)
                return roGetAct != nullptr && winCreateRef != nullptr;
            attempted = true;
            mod = LoadLibraryW (L"combase.dll");
            if (mod != nullptr)
            {
                roGetAct = reinterpret_cast<RoGetActFn> (GetProcAddress (mod, "RoGetActivationFactory"));
                winCreateRef = reinterpret_cast<WinCreateStrRefFn> (GetProcAddress (mod, "WindowsCreateStringReference"));
            }
            return roGetAct != nullptr && winCreateRef != nullptr;
        }
    };

    CombaseFns& getCombase()
    {
        static CombaseFns fns;
        return fns;
    }

    struct HStringView
    {
        HSTRING_HEADER header {};
        HSTRING handle = nullptr;

        explicit HStringView (const juce::String& text)
        {
            if (auto* fn = getCombase().winCreateRef)
            {
                const auto* w = text.toWideCharPointer();
                const auto len = (UINT32) wcslen (w);
                fn (w, len, &header, &handle);
            }
        }
    };
}

struct WindowsMediaKeys::Impl
{
    WindowsMediaKeys& owner;
    HWND attachedHwnd = nullptr;
    ComPtr<AbMedia::ISystemMediaTransportControls> smtc;
    ComPtr<AbMedia::ISystemMediaTransportControlsDisplayUpdater> updater;
    EventRegistrationToken token {};
    bool hasToken = false;
    std::shared_ptr<bool> alive = std::make_shared<bool> (true);

    explicit Impl (WindowsMediaKeys& o) : owner (o) {}
    ~Impl()
    {
        *alive = false;
        releaseSmtc();
    }

    void releaseSmtc()
    {
        if (smtc != nullptr)
        {
            if (hasToken)
            {
                smtc->remove_ButtonPressed (token);
                hasToken = false;
            }
            smtc->put_IsEnabled (FALSE);
        }
        updater.Reset();
        smtc.Reset();
        attachedHwnd = nullptr;
    }

    bool bindToHwnd (HWND hwnd)
    {
        if (hwnd == nullptr || ! IsWindow (hwnd))
            return false;
        if (attachedHwnd == hwnd && smtc != nullptr)
            return true;

        releaseSmtc();
        if (! getCombase().load())
            return false;

        const HStringView classId ("Windows.Media.SystemMediaTransportControls");
        if (classId.handle == nullptr)
            return false;

        ComPtr<ISystemMediaTransportControlsInterop> interop;
        if (FAILED (getCombase().roGetAct (classId.handle, IID_PPV_ARGS (&interop))) || interop == nullptr)
            return false;

        if (FAILED (interop->GetForWindow (hwnd, IID_PPV_ARGS (&smtc))) || smtc == nullptr)
            return false;

        smtc->put_IsEnabled (TRUE);
        smtc->put_IsPlayEnabled (TRUE);
        smtc->put_IsPauseEnabled (TRUE);
        smtc->put_IsStopEnabled (TRUE);
        smtc->put_IsNextEnabled (TRUE);
        smtc->put_IsPreviousEnabled (TRUE);
        smtc->get_DisplayUpdater (&updater);

        using HandlerT = AbFound::ITypedEventHandler<AbMedia::SystemMediaTransportControls*,
                                                    AbMedia::SystemMediaTransportControlsButtonPressedEventArgs*>;
        auto aliveWeak = alive;
        auto cb = Microsoft::WRL::Callback<HandlerT> (
            [this, aliveWeak] (AbMedia::ISystemMediaTransportControls*,
                               AbMedia::ISystemMediaTransportControlsButtonPressedEventArgs* args) -> HRESULT
            {
                if (args == nullptr || ! *aliveWeak)
                    return S_OK;
                AbMedia::SystemMediaTransportControlsButton btn {};
                if (SUCCEEDED (args->get_Button (&btn)))
                {
                    std::optional<Command> cmd;
                    switch (btn)
                    {
                        case AbMedia::SystemMediaTransportControlsButton_Play:     cmd = Command::Play; break;
                        case AbMedia::SystemMediaTransportControlsButton_Pause:    cmd = Command::Pause; break;
                        case AbMedia::SystemMediaTransportControlsButton_Stop:     cmd = Command::Stop; break;
                        case AbMedia::SystemMediaTransportControlsButton_Next:     cmd = Command::Next; break;
                        case AbMedia::SystemMediaTransportControlsButton_Previous: cmd = Command::Previous; break;
                        default: break;
                    }
                    if (cmd.has_value())
                    {
                        const auto val = *cmd;
                        juce::MessageManager::callAsync ([this, aliveWeak, val]
                        {
                            if (*aliveWeak && owner.onCommand)
                                owner.onCommand (val);
                        });
                    }
                }
                return S_OK;
            });

        if (SUCCEEDED (smtc->add_ButtonPressed (cb.Get(), &token)))
            hasToken = true;

        attachedHwnd = hwnd;
        return true;
    }

    void update (const juce::String& title, const juce::String& artist,
                 const juce::String& album, bool hasTrack, bool isPlaying)
    {
        if (smtc == nullptr)
            return;

        smtc->put_PlaybackStatus (! hasTrack ? AbMedia::MediaPlaybackStatus_Stopped
                                             : (isPlaying ? AbMedia::MediaPlaybackStatus_Playing
                                                          : AbMedia::MediaPlaybackStatus_Paused));
        if (updater == nullptr)
            return;

        if (! hasTrack)
        {
            updater->ClearAll();
            updater->Update();
            return;
        }

        updater->put_Type (AbMedia::MediaPlaybackType_Music);
        ComPtr<AbMedia::IMusicDisplayProperties> props;
        if (SUCCEEDED (updater->get_MusicProperties (&props)) && props != nullptr)
        {
            const HStringView tStr (title.isNotEmpty() ? title : juce::String ("OpenMix"));
            const HStringView aStr (artist);
            const HStringView alStr (album);
            if (tStr.handle != nullptr) props->put_Title (tStr.handle);
            if (aStr.handle != nullptr) props->put_Artist (aStr.handle);
            if (alStr.handle != nullptr)
            {
                ComPtr<AbMedia::IMusicDisplayProperties2> props2;
                if (SUCCEEDED (props.As (&props2)) && props2 != nullptr)
                    props2->put_AlbumTitle (alStr.handle);
            }
        }
        updater->Update();
    }
};

#else

struct WindowsMediaKeys::Impl
{
    explicit Impl (WindowsMediaKeys&) {}
    bool bindToHwnd (void*) { return false; }
    void releaseSmtc() {}
    void update (const juce::String&, const juce::String&, const juce::String&, bool, bool) {}
    void* attachedHwnd = nullptr;
};

#endif

WindowsMediaKeys::WindowsMediaKeys() : impl (std::make_unique<Impl> (*this)) {}
WindowsMediaKeys::~WindowsMediaKeys() = default;

void WindowsMediaKeys::attach (void* nativeWindowHandle, bool enabled)
{
    if (! enabled || nativeWindowHandle == nullptr)
    {
        impl->releaseSmtc();
        return;
    }
#ifdef _WIN32
    impl->bindToHwnd (static_cast<HWND> (nativeWindowHandle));
#else
    juce::ignoreUnused (nativeWindowHandle);
#endif
}

void WindowsMediaKeys::detach()
{
    impl->releaseSmtc();
}

void WindowsMediaKeys::updateMetadata (const juce::String& title, const juce::String& artist,
                                       const juce::String& album, bool hasTrack, bool isPlaying)
{
    impl->update (title, artist, album, hasTrack, isPlaying);
}

bool WindowsMediaKeys::isAttached() const noexcept
{
#ifdef _WIN32
    return impl->smtc != nullptr;
#else
    return false;
#endif
}
