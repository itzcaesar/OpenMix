#pragma once

#include <JuceHeader.h>
#include "engine/MixerEngine.h"
#include "app/MidiControl.h"

// Contents of the Settings window: startup, tray, theme, plugins, remote control, about.
class SettingsPanel : public juce::Component, private juce::ChangeListener, private juce::Timer
{
public:
    static constexpr int preferredWidth = 880;   // two columns
    SettingsPanel (MixerEngine&, std::function<void()> toggleTheme, std::function<void()> oscChanged = {},
                   std::function<void()> openHotkeys = {}, MidiControl* midi = nullptr,
                   std::function<void()> appearanceChanged = {},
                   std::function<void()> checkUpdatesNow = {},
                   std::function<void()> openUpdater = {},
                   bool updateAvailable = false,
                   juce::String updateVersion = {});
    ~SettingsPanel() override;

    void setUpdateStatus (const juce::String& status, bool available = false, const juce::String& version = {});

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    struct Content : public juce::Component
    {
        SettingsPanel& owner;
        explicit Content (SettingsPanel& o) : owner (o) {}
        void paint (juce::Graphics& g) override { owner.paintContent (g); }
        void resized() override { owner.layoutContent(); }
    };

    void paintContent (juce::Graphics&);
    void layoutContent();

    void changeListenerCallback (juce::ChangeBroadcaster*) override { updateScanText(); }
    void timerCallback() override;
    void updateScanText();
    void updateMidiText();
    void updatePhoneLinkUi();
    void refreshMidiDevices();
    int midiBoxHeight() const;
    int contentHeight() const;   // both columns laid out, for the dialog size

    MixerEngine& engine;
    MidiControl* midiControl;
    std::function<void()> toggleTheme, oscChanged, openHotkeys, appearanceChanged, checkUpdatesNow, openUpdater;

    juce::Viewport viewport;
    Content content { *this };

    juce::TextButton hotkeysButton { "Hotkeys..." };

    juce::ToggleButton startWithWindows { "Start OpenMix when Windows starts" };
    juce::ToggleButton startMinimized   { "Start minimized to the tray" };
    juce::ToggleButton closeToTray      { "Closing the window keeps OpenMix running in the tray" };
    juce::TextButton themeButton;
    juce::ToggleButton compactMode { "Compact mode: narrower strips and buses, tighter spacing" };
    juce::TextButton scanButton   { "Scan for new plugins" };
    juce::TextButton retryButton  { "Retry skipped plugins" };
    juce::TextButton presetsButton { "Open presets folder" };
    juce::TextButton pluginsButton { "Open plugin folders" };
    juce::ToggleButton pluginProbe { "Probe plugins in a separate process before loading them" };
    juce::ToggleButton pluginSandbox { "Isolate plugin audio in separate worker processes (+latency)" };
    juce::ToggleButton checkUpdates { "Automatically check GitHub for new releases" };
    juce::TextButton checkNowButton { "Check for updates" };
    juce::ToggleButton oscEnabled { "Remote control over OSC, UDP port" };
    juce::TextEditor oscPort;
    juce::ToggleButton wsEnabled { "Phone / browser remote and WebSocket API, TCP port" };
    juce::TextEditor wsPort;
    juce::TextEditor wsUrlBox;
    juce::TextButton copyPhoneUrlButton { "Copy link" };
    juce::TextButton qrPhoneButton { "QR / Open..." };
    juce::ToggleButton midiEnabled { "MIDI controller" };
    juce::ComboBox midiDeviceBox;
    juce::Array<juce::MidiDeviceInfo> midiDevices;
    juce::ComboBox midiLearnTarget;
    std::vector<juce::String> midiLearnPaths;
    juce::TextButton midiLearnButton { "Learn..." };
    juce::TextButton midiClearButton { "Clear mappings" };
    juce::TextButton logsButton { "Open log folder" };

    juce::String scanText, midiText, updateStatusText, availableVersion;
    bool hasAvailableUpdate = false;
    juce::Rectangle<int> startupCard, themeCard, pluginsCard, networkCard, aboutCard, updatesCard,
                         startupLegend, themeLegend, pluginsLegend, networkLegend, aboutLegend, updatesLegend,
                         oscNoteArea, scanTextArea, aboutArea, wsNoteArea, midiTextArea,
                         oscPortLabelArea, wsPortLabelArea, updateStatusArea;
};
