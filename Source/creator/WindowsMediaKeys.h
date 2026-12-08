#pragma once

#include <JuceHeader.h>
#include <functional>

// Bridges OpenMix's Media Player to Windows System Media Transport Controls (SMTC)
// so Windows 10/11 volume flyout & lock-screen cards show now-playing track info and
// Play/Pause/Next/Prev/Stop buttons control the player seamlessly.
class WindowsMediaKeys
{
public:
    enum class Command { Play = 0, Pause, Stop, Next, Previous };

    WindowsMediaKeys();
    ~WindowsMediaKeys();

    // Safe to call repeatedly as HWND becomes available or enabled state toggles.
    void attach (void* nativeWindowHandle, bool enabled);
    void detach();
    void updateMetadata (const juce::String& title, const juce::String& artist,
                         const juce::String& album, bool hasTrack, bool isPlaying);

    bool isAttached() const noexcept;
    std::function<void (Command)> onCommand;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
