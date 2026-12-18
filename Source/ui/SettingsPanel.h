#pragma once

#include <JuceHeader.h>
#include "engine/MixerEngine.h"

// Tabbed Settings window: General, Console & UI, Audio & Recording, Plugins, Phone Remote, Updates & About.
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
        std::function<void()> appearanceChanged;      // soundboard, alwaysOnTop, lockControls
        std::function<void()> remoteChanged;          // WebSocket remote, OBS
        std::function<void()> recordingChanged;       // record target/format/folder, replay buffer
        std::function<void()> openAudioSettings;
        std::function<void()> restartAudioEngine;
        std::function<void()> openHotkeys;
        std::function<void()> openRouting;
        std::function<void()> importSession;
        std::function<void()> exportSession;
        std::function<void()> importRigBundle;
        std::function<void()> exportRigBundle;
        std::function<void()> resetSession;
        std::function<void()> checkUpdatesNow;
        std::function<void()> openUpdater;
        std::function<void()> obsChanged;
        std::function<void()> mediaKeysChanged;
        std::function<std::tuple<juce::String, juce::String, bool, bool>()> getObsStatus;
    };

    SettingsPanel (MixerEngine&, Callbacks callbacks,
                   bool updateAvailable = false, juce::String updateVersion = {},
                   Tab initialTab = Tab::General);
    ~SettingsPanel() override;

    void selectTab (Tab tab);
    bool searchSettings (const juce::String&);
    void setUpdateStatus (const juce::String& status, bool available = false, const juce::String& version = {});

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;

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
    void updateScanPathsUi();
    void confirmAndAddScanPaths (const juce::StringArray& paths);
    void updatePhoneLinkUi();
    void updateAudioSummary();
    void updateStartupSessionUi();
    void updateRecordingsFolderUi();
    void refreshReplayBuses();
    void syncCustomComboValues();
    void showCustomSceneFadePopup();
    void showCustomMonitorDimPopup();
    void showCustomReplaySecondsPopup();
    void updateAsioDriverUi();
    void runAsioRegsvr (bool unregister);

    MixerEngine& engine;
    Callbacks cb;
    struct SearchEntry { Tab tab; juce::String title, keywords; };
    std::vector<SearchEntry> searchIndex;
    juce::TextEditor search;
    juce::String highlighted;
    juce::Component results;
    juce::Viewport resultView;
    std::vector<std::unique_ptr<juce::Button>> hits;
    void indexSettings();
    void filterSettings();
    void layoutResults();
    void reveal (const SearchEntry&);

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
    juce::TextButton importSessionBtn { "Import XML..." }, exportSessionBtn { "Export XML..." }, resetSessionBtn { "Reset desk..." };
    juce::TextButton importRigBtn { "Import Rig (.openmix)..." }, exportRigBtn { "Export Rig (.openmix)..." };
    std::unique_ptr<juce::FileChooser> fileChooser;

    // --- Tab 1: Console & UI ---
    juce::TextButton darkThemeBtn { "Dark" }, lightThemeBtn { "Light" };
    juce::TextButton modernFontBtn { "Inter + JB Mono" }, systemFontBtn { "System" };
    juce::TextButton smoothAaBtn { "Smooth AA" }, hintedFontBtn { "Grid-fitted" };
    juce::ToggleButton showSoundboard { "Show Soundboard in the sidebar" };
    juce::ComboBox meterHoldBox;
    juce::ToggleButton silenceAlert { "Warn when an unmuted hardware input sends digital silence for 10 s" };
    juce::ComboBox sceneFadeBox;
    juce::TextButton soloAflBtn { "After-fader (AFL)" }, soloPflBtn { "Pre-fader (PFL)" };
    juce::ComboBox monitorDimBox;
    juce::TextButton hotkeysButton { "Configure Hotkeys..." }, routingButton { "Routing Matrix..." };

    // --- Tab 2: Audio & Recording ---
    juce::TextButton audioSettingsBtn { "Audio Device Settings..." }, restartEngineBtn { "Restart Audio Engine" };
    juce::ComboBox autoRestartBox;
    juce::ToggleButton lowLatencyExtToggle { "Low-latency mode for extra devices and app capture" };
    juce::TextButton registerAsioBtn { "Register ASIO Driver" }, unregisterAsioBtn { "Unregister" };
    juce::String asioStatusTitle, asioStatusDetail;
    bool asioRegistered = false;
    juce::Rectangle<int> asioStatusBox;
    juce::ComboBox recordWhatBox, recordFormatBox, recordBitDepthBox;
    juce::ToggleButton recordMixdownToggle { "Also record single combined Mix file alongside separated stems" };
    juce::TextEditor recordingsFolderBox;
    juce::TextButton browseRecFolderBtn { "Browse..." }, resetRecFolderBtn { "Default" }, openRecFolderBtn { "Open" };
    juce::ComboBox replaySecondsBox, replayBusBox;
    juce::ToggleButton replayMultiTrackToggle { "Multi-track replay folder (Mix + active strips & buses)" };
    juce::TextButton resetDropoutsBtn { "Reset dropout counters" };
    juce::ToggleButton showDropoutsToggle { "Show the dropout (xrun) count in the status bar" };
    juce::Rectangle<int> healthChartBox, healthRowsBox;
    juce::String audioDeviceTitle, audioDeviceSpecs;
    bool audioDeviceActive = false;
    juce::Rectangle<int> audioStatusBox;

    // --- Tab 3: Plugins ---
    class ScanPathsList;
    std::unique_ptr<ScanPathsList> scanPathsList;
    juce::TextEditor scanPathInput;
    juce::TextButton addScanPathBtn { "Add" }, browseScanPathBtn { "Add folder..." };
    juce::TextButton removeScanPathBtn { "Remove" }, openScanFolderBtn { "Open folder" }, resetScanPathsBtn { "Reset defaults" };
    juce::TextButton scanButton { "Scan for new plugins" }, retryButton { "Retry skipped plugins" };
    juce::TextButton presetsFolderBtn { "Open presets folder" };
    juce::ToggleButton pluginProbe   { "Probe plugins in a separate process before loading" };
    juce::ToggleButton pluginSandbox { "Isolate live plugin audio in worker processes (+latency)" };
    juce::Rectangle<int> scanStatusBox;

    // --- Tab 4: Phone Remote & Integrations ---
    juce::ToggleButton wsEnabled { "Enable Phone / Browser Remote & WebSocket API" };
    juce::ToggleButton wsRequirePin { "Require 6-digit Pairing PIN (auto-embedded in QR link)" };
    bool phoneFirewallBlocked = false;   // Windows Firewall would stop phones reaching the remote
    juce::TextEditor wsPort, wsPinBox, wsUrlBox;
    juce::TextButton regenPinButton { "New PIN" };
    juce::TextButton copyPhoneUrlButton { "Copy link" }, qrPhoneButton { "QR / Open..." };
    juce::Rectangle<int> wsPortLabelArea, wsPinLabelArea;

    juce::ToggleButton obsEnabledToggle { "Connect to OBS WebSocket v5" };
    juce::ToggleButton obsAutoDmcaToggle { "Auto-enable DMCA Safe when OBS goes live (restores when stream stops)" };
    juce::ToggleButton obsSyncScenesToggle { "Sync Program scene changes between OBS and OpenMix by matching scene name" };
    juce::TextEditor obsHostBox, obsPortBox, obsPassBox;
    juce::Rectangle<int> obsStatusBox, obsHostLabelArea, obsPortLabelArea, obsPassLabelArea;

    juce::ToggleButton mediaKeysToggle { "Enable Windows Media Keys (Play/Pause, Next, Prev, Stop) & SMTC overlay" };

    // --- Tab 5: Updates & About ---
    juce::ToggleButton checkUpdates { "Automatically check GitHub Releases for new versions" };
    juce::TextButton checkNowButton { "Check for updates" };
    juce::TextButton logsButton { "Open logs & config folder" }, aboutRecFolderBtn { "Open recordings folder" },
                     githubButton { "OpenMix GitHub Repository (github.com/itzcaesar/OpenMix)" },
                     authorGithubButton { "Author Profile (@itzcaesar - github.com/itzcaesar)" },
                     releasesButton { "GitHub Releases & Version Changelogs" };
    juce::Rectangle<int> updateStatusBox, aboutSummaryBox;

    juce::String scanText, updateStatusText, availableVersion;
    bool hasAvailableUpdate = false;

    std::vector<CardBox> cards;
    std::vector<RowLabel> rowLabels;
    std::vector<NoteBlock> notes;
};
