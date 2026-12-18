#pragma once

#include <JuceHeader.h>
#include "engine/MixerEngine.h"

struct BusAnalysis;

// Two small always-on-top windows that live outside the desk:
//   Mini       - the meters and mute keys of the strips you pick, for muting mid-game.
//   Big meters - tall meters of the buses you pick, with the peak and short-term loudness,
//                for a second screen.
// Right-click either one to pick its channels or switch "always on top". Each remembers its
// channels and where it was (AppSettings).
class FloatingMetersView : public juce::Component, private juce::Timer
{
public:
    enum class Kind { Mini, BigMeters };
    using AnalysisFor = std::function<std::shared_ptr<BusAnalysis> (int bus)>;

    FloatingMetersView (Kind, MixerEngine&, AnalysisFor busAnalysis = {});
    ~FloatingMetersView() override;

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;

    // The channels shown: picked ones that are active, else every active strip / bus.
    std::vector<int> channels() const;
    void setPicked (const std::vector<int>&);
    juce::Rectangle<int> muteArea (int column) const;   // Mini only
    juce::Point<int> preferredSize() const;

    std::function<void()> onAlwaysOnTopChanged;

private:
    void timerCallback() override;
    void showMenu();
    float peakDb (int channel) const;

    Kind kind;
    MixerEngine& engine;
    AnalysisFor analysisFor;
    std::vector<int> picked;
    std::vector<float> heldDb;   // falling display level per column
    struct Column
    {
        juce::String name;
        juce::Colour plate;
        float db = -100.0f;
        int loudness = 0;
        bool muted = false, locked = false;
        bool operator== (const Column&) const = default;
    };
    std::vector<Column> drawn;
    std::vector<int> lastChannels;
};

class FloatingMetersWindow : public juce::DocumentWindow
{
public:
    FloatingMetersWindow (FloatingMetersView::Kind, MixerEngine&, FloatingMetersView::AnalysisFor = {});
    ~FloatingMetersWindow() override;
    void closeButtonPressed() override;
    void moved() override   { saveState(); }
    void resized() override { juce::DocumentWindow::resized(); saveState(); }

    std::function<void()> onClosed;

private:
    void saveState();
    juce::String key;
};
