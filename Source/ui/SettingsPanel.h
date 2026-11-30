#pragma once

#include <JuceHeader.h>
#include "engine/MixerEngine.h"
#include "app/MidiControl.h"

// Tabbed Settings window: General, Console & UI, Audio & Recording, Plugins, Remote & MIDI, Updates & About.
class SettingsPanel : public juce::Component, private juce::ChangeListener, private juce::Timer
{
public:
    enum class Tab
    {
        General = 0,
        Console = 1,
        Audio   = 2,
        Plugins = 3,
        Remote  = 4,
        About   = 5
    };
    static constexpr int numTabs = 6;
    static constexpr int preferredWidth  = 900;
    static constexpr int preferredHeight = 660;

    struct Callbacks
    {
        std::function<void()> applyTheme;             // after Theme::setDark()
        std::function<void()> appearanceChanged;      // compact mode, soundboard, alwaysOnTop, lockControls
        std::function<void()> remoteChanged;          // OSC, WebSocket, MIDI
        std::function<void()> recordingChanged;       // record target/format/folder, replay buffer
        std::function<void()> openAudioSettings;
        std::function<void()> restartAudioEngine;
        std::function<void()> openHotkeys;
        std::function<void()> openRouting;
        std::function<void()> importSession;
        std::function<void()> exportSession;
        std::function<void()> resetSession;
        std::function<void()> checkUpdatesNow;
        std::function<void()> openUpdater;
    };

    SettingsPanel (MixerEngine&, Callbacks callbacks, MidiControl* midi = nullptr,
                   bool updateAvailable = false, juce::String updateVersion = {},
                   Tab initialTab = Tab::General);
    ~SettingsPanel() override;

    void selectTab (Tab tab);
    void setUpdateStatus (const juce::String& status, bool available = false, const juce::String& version = {});

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    class NavButton;

    struct CardBox
    {
        juce::Rectangle<int> bounds;
        juce::Rectangle<int> legend;
        juce::String title;
    };

    struct RowLabel
    {
        juce::Rectangle<int> bounds;
        juce::String title;
        juce::String subtitle;
    };

    struct NoteBlock
    {
        juce::Rectangle<int> bounds;
        juce::String text;
        bool accent = false;
    };

    struct Content : public juce::Component
    {
        SettingsPanel& owner;
        explicit Content (SettingsPanel& o) : owner (o) {}
        void paint (juce::Graphics& g) override { owner.paintContent (g); }
        void resized() override { owner.layoutContent(); }
    };

    void paintContent (juce::Graphics&);
    void layoutContent();
    int measureAndLayout (bool applyBounds);
    void updateVisibilityForTab();

    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;
    void updateScanText();
    void updateMidiText();
    void updatePhoneLinkUi();
    void updateAudioSummary();
    void updateStartupSessionUi();
    void updateRecordingsFolderUi();
    void refreshMidiDevices();
    void refreshReplayBuses();
    int midiBoxHeight() const;

    MixerEngine& engine;
    MidiControl* midiControl;
    Callbacks cb;
    Tab activeTab = Tab::General;

    std::array<std::unique_ptr<NavButton>, numTabs> navButtons;
    juce::Rectangle<int> sidebarArea, headerTitleArea, headerSubtitleArea;

    juce::Viewport viewport;
    Content content { *this };

    // --- Tab 0: General ---
    juce::ToggleButton startWithWindows   { "Start OpenMix automatically when Windows signs in" };
    juce::ToggleButton startMinimized     { "Start minimized in the system tray" };
    juce::ToggleButton closeToTray        { "Keep OpenMix running in the tray when closing the window" };
    juce::ToggleButton alwaysOnTop        { "Keep OpenMix window always on top of other apps" };
    juce::ToggleButton lockControls       { "Lock console faders and knobs against mouse edits" };
    juce::ToggleButton confirmDestructive { "Ask for confirmation before removing a strip or bus" };
    juce::TextEditor startupSessionBox;
    juce::TextButton chooseStartupBtn { "Browse..." }, clearStartupBtn { "Use last mix" };
    juce::TextButton importSessionBtn { "Import session..." }, exportSessionBtn { "Export session..." }, resetSessionBtn { "Reset desk..." };
    std::unique_ptr<juce::FileChooser> fileChooser;

    // --- Tab 1: Console & UI ---
    juce::TextButton darkThemeBtn { "Dark" }, lightThemeBtn { "Light" };
    juce::TextButton standardDeskBtn { "Standard" }, compactDeskBtn { "Compact" };
    juce::TextButton modernFontBtn { "Inter + JB Mono" }, systemFontBtn { "System" };
    juce::TextButton smoothAaBtn { "Smooth AA" }, hintedFontBtn { "Grid-fitted" };
    juce::ToggleButton showSoundboard { "Show Soundboard bar below the console" };
    juce::ComboBox meterHoldBox;
    juce::ToggleButton silenceAlert { "Warn when an unmuted hardware input sends digital silence for 10 s" };
    juce::ComboBox sceneFadeBox;
    juce::TextButton soloAflBtn { "After-fader (AFL)" }, soloPflBtn { "Pre-fader (PFL)" };
    juce::ComboBox monitorDimBox;
    juce::TextButton hotkeysButton { "Configure Hotkeys..." }, routingButton { "Routing Matrix..." };

    // --- Tab 2: Audio & Recording ---
    juce::TextButton audioSettingsBtn { "Audio Device Settings..." }, restartEngineBtn { "Restart Audio Engine" };
    juce::ComboBox autoRestartBox;
    juce::ComboBox recordWhatBox, recordBitDepthBox;
    juce::TextEditor recordingsFolderBox;
    juce::TextButton browseRecFolderBtn { "Browse..." }, resetRecFolderBtn { "Default" }, openRecFolderBtn { "Open" };
    juce::ComboBox replaySecondsBox, replayBusBox;
    juce::String audioDeviceTitle, audioDeviceSpecs;
    bool audioDeviceActive = false;
    juce::Rectangle<int> audioStatusBox;

    // --- Tab 3: Plugins ---
    juce::TextButton scanButton { "Scan for new plugins" }, retryButton { "Retry skipped plugins" };
    juce::TextButton pluginsFolderBtn { "Open VST3 folder" }, presetsFolderBtn { "Open presets folder" };
    juce::ToggleButton pluginProbe   { "Probe plugins in a separate process before loading" };
    juce::ToggleButton pluginSandbox { "Isolate live plugin audio in worker processes (+latency)" };
    juce::Rectangle<int> scanStatusBox;

    // --- Tab 4: Remote & MIDI ---
    juce::ToggleButton wsEnabled { "Enable Phone / Browser Remote & WebSocket API" };
    juce::TextEditor wsPort, wsUrlBox;
    juce::TextButton copyPhoneUrlButton { "Copy link" }, qrPhoneButton { "QR / Open..." };
    juce::ToggleButton oscEnabled { "Enable Open Sound Control (OSC) over UDP" };
    juce::TextEditor oscPort;
    juce::ToggleButton midiEnabled { "Enable MIDI hardware controller" };
    juce::TextButton midiRefreshButton { "Rescan" };
    juce::ComboBox midiDeviceBox;
    juce::Array<juce::MidiDeviceInfo> midiDevices;
    juce::ComboBox midiLearnTarget;
    std::vector<juce::String> midiLearnPaths;
    juce::TextButton midiLearnButton { "Learn..." }, midiClearButton { "Clear all" };
    juce::Rectangle<int> midiTextArea, oscPortLabelArea, wsPortLabelArea;

    // --- Tab 5: Updates & About ---
    juce::ToggleButton checkUpdates { "Automatically check GitHub Releases for new versions" };
    juce::TextButton checkNowButton { "Check for updates" };
    juce::TextButton logsButton { "Open logs & config folder" }, aboutRecFolderBtn { "Open recordings folder" }, githubButton { "GitHub page..." };
    juce::Rectangle<int> updateStatusBox, aboutSummaryBox;

    juce::String scanText, midiText, updateStatusText, availableVersion;
    bool hasAvailableUpdate = false;

    std::vector<CardBox> cards;
    std::vector<RowLabel> rowLabels;
    std::vector<NoteBlock> notes;
};
