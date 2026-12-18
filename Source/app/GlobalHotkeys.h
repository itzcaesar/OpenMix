#pragma once

#include <JuceHeader.h>
#include <atomic>
#include <mutex>
#include <thread>

// System-wide hotkeys: they work while any app has focus (a game, OBS, Discord).
//
// Uses a low-level keyboard hook that only listens: the keys still reach the app in front, and
// key releases are seen too, which push-to-talk needs. The hook runs on its own thread with its
// own message loop, so a busy UI thread never delays typing in other apps (Windows waits for a
// low-level hook on every key press, and silently removes one that keeps timing out). It is
// installed only while there is something to listen for (bindings, or a key being captured).
class GlobalHotkeys
{
public:
    enum class Action : int
    {
        ToggleMute = 0,     // index = strip
        PushToTalk,         // index = strip: unmuted while held, muted when released
        PlayPad,            // index = soundboard pad
        StopSounds,
        ToggleRecord,
        SaveReplay,
        RecallScene,        // index = scene
        Talkback,           // talkback on while held
        ToggleDim,          // dim the monitor bus on/off
        RecallPadSnapshot,  // index = encodeStripPadSnapshot / encodeBusPadSnapshot (S1..S4)
        Macro,              // executes macroSteps in order
        MediaPlayPause,     // toggle play/pause on Media Player
        MediaNext,          // skip to next track in Media Player
        MediaPrev,          // jump to previous track in Media Player
        MediaDmcaToggle,    // toggle DMCA safe mode (mute media on virtual B buses)
        AddMarker           // append only: action numbers persist in saved bindings
    };

    enum class MediaKey { PlayPause = 0, Next, Prev, Stop };

    static constexpr int kPadSnapBusOffset = 1000;
    static constexpr int encodeStripPadSnapshot (int strip, int snap) noexcept { return strip * 4 + snap; }
    static constexpr int encodeBusPadSnapshot   (int bus,   int snap) noexcept { return kPadSnapBusOffset + bus * 4 + snap; }
    static constexpr void decodePadSnapshot (int encoded, bool& isBus, int& targetIndex, int& snap) noexcept
    {
        if (encoded >= kPadSnapBusOffset)
        {
            isBus = true;
            const int v = encoded - kPadSnapBusOffset;
            targetIndex = v / 4;
            snap = v % 4;
        }
        else
        {
            isBus = false;
            const int v = encoded < 0 ? 0 : encoded;
            targetIndex = v / 4;
            snap = v % 4;
        }
    }

    struct Keys
    {
        int vk = 0;   // Windows virtual-key code of the main key
        bool ctrl = false, shift = false, alt = false, win = false;
        bool operator== (const Keys& o) const { return vk == o.vk && ctrl == o.ctrl && shift == o.shift && alt == o.alt && win == o.win; }
        bool isValid() const { return vk != 0; }
    };

    struct MacroStep
    {
        Action action = Action::ToggleMute;
        int index = 0;
        bool operator== (const MacroStep& o) const noexcept { return action == o.action && index == o.index; }
    };

    struct Binding
    {
        Keys keys;
        Action action = Action::ToggleRecord;
        int index = 0;
        juce::String macroName;
        std::vector<MacroStep> macroSteps;
    };

    GlobalHotkeys();
    ~GlobalHotkeys();

    // Bindings (message thread). Saved in AppSettings.
    std::vector<Binding> getBindings() const { const std::lock_guard<std::mutex> l (lock); return bindings; }
    void setBindings (std::vector<Binding>);
    void load();
    void save() const;

    // Called on the message thread. down = key pressed, false = released (only sent for
    // push-to-talk bindings).
    std::function<void (const Binding&, bool down)> onAction;
    std::function<void (MediaKey)> onMediaKey;
    void setMediaKeysEnabled (bool enabled);

    // Capture the next key combination (for setting a binding). Escape alone cancels (keys.vk = 0).
    void captureNext (std::function<void (Keys)> callback);
    void cancelCapture();

    // When a binding fired last (ms counter): lets in-window shortcuts skip a duplicate.
    juce::uint32 getLastFireMs() const noexcept { return lastFireMs.load(); }

    // Advisory only. The keyboard hook deliberately shares keys with other apps.
    static juce::String shortcutWarning (const Keys&, const std::vector<Binding>&, int self);
    static juce::String describe (const Keys&);
    static juce::String describeAction (Action, int index, const juce::StringArray& stripNames,
                                        const juce::StringArray& sceneNames,
                                        const juce::StringArray& busNames = {});
    static juce::String describeBinding (const Binding&, const juce::StringArray& stripNames,
                                         const juce::StringArray& sceneNames,
                                         const juce::StringArray& busNames = {});

    // Hook entry point (internal, hook thread).
    bool handleKey (int vk, bool down);

private:
    void updateHook();       // message thread: starts or stops the hook thread
    void stopHookThread();

    mutable std::mutex lock;   // bindings, captureCallback and held: message thread vs hook thread
    std::vector<Binding> bindings;
    std::function<void (Keys)> captureCallback;
    std::vector<int> held;   // vks currently down that fired a binding (to ignore auto-repeat)
    std::atomic<juce::uint32> lastFireMs { 0 };
    std::atomic<bool> mediaKeysEnabled { false };
    std::thread hookThread;
    std::atomic<unsigned long> hookThreadId { 0 };
};
