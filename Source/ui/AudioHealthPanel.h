#pragma once

#include <JuceHeader.h>
#include "engine/MixerEngine.h"

// A live view on the message thread. History is collected even when this window is closed.
class AudioHealthPanel final : public juce::Component, private juce::Timer
{
public:
    AudioHealthPanel (MixerEngine&, std::function<void()> openSettings);
    void paint (juce::Graphics&) override;
    void resized() override;
    void showSignalPaths (bool);
    void inspect (int strip, int bus);
    void showEvents (bool);
    void runPreflight();
    bool showingEvents() const { return eventsVisible; }
    bool showingPaths() const { return links.showPaths; }
    int scrollPosition() const { return viewport.getViewPositionY(); }
    void restoreScroll (int y) { viewport.setViewPosition (0, y); }

private:
    void timerCallback() override;
    void refreshRows();
    void chooseCapture();
    struct Links final : juce::Component
    {
        bool showPaths = false;
        std::vector<MixerEngine::SignalPath> paths;
        std::vector<MixerEngine::BridgeHealthRow> rows;
        void paint (juce::Graphics&) override;
    };

    MixerEngine& engine;
    Links links;
    juce::Viewport viewport;
    juce::TextButton view { "Signal paths" }, retry { "Restart capture..." }, copy { "Copy diagnostics" };
    juce::TextButton exportButton { "Export report" };
    std::unique_ptr<juce::FileChooser> reportChooser;
    juce::TextButton applyBuffer;
    juce::TextButton historyButton { "Events" };
    int focusStrip = -1, focusBus = -1;
    bool focused() const { return focusStrip >= 0 || focusBus >= 0; }
    bool eventsVisible = false, checking = false;
    juce::TextButton check { "Preflight" };
    juce::String checkedAt;
    std::future<MixerEngine::SignalPath> diskCheck;
    void setView (bool paths, bool events);
    int suggested = 0;
    juce::String bufferMessage;
    juce::uint32 messageTime = 0, lastSuggestionTime = 0;
    juce::TextButton settings { "Audio device..." }, reset { "Reset link counters" };
};
