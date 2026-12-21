#pragma once

#include <JuceHeader.h>
#include "engine/MixerEngine.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "ui/AnalyserPanel.h"
#include "ui/InsertRack.h"
#include "ui/Panels.h"

// One output bus, a narrow console column like the strips: output device, processing
// (EQ, compressor), inserts, analyser, limiter gain reduction, loudness (short-term LUFS +
// normalisation), then the shared fader bay: fader + meter, M / MON, latency and the
// coloured name plate. MON is lit on the monitor bus (where soloed strips are heard).
class BusView : public juce::Component, public juce::TooltipClient
{
public:
    BusView (MixerEngine&, int index);
    ~BusView() override;
    juce::String getTooltip() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void paintOverChildren (juce::Graphics&) override;

    enum SectionBit : int
    {
        SecProcessing = 1 << 0,
        SecInserts    = 1 << 1,
        SecAnalyser   = 1 << 2,
        SecLimiter    = 1 << 3,
        SecLoudness   = 1 << 4,

        // "Show on this bus": a hidden part takes no space at all (no header either). Hiding a section
        // only hides it: a true-peak limiter or loudness target that is on keeps working.
        HideProcessing = 1 << 8,
        HideInserts    = 1 << 9,
        HideAnalyser   = 1 << 10,
        HideLimiter    = ProcessorVisibility::busLimiter,
        HideLoudness   = ProcessorVisibility::busLoudness,
        HideMon        = 1 << 13,
        HideLatency    = 1 << 14
    };
    static constexpr int foldedBit = 1 << 5;
    static constexpr int maskBits = foldedBit | 0x1f | 0x7f00 | ProcessorVisibility::busControls;
    bool isHidden (SectionBit s) const noexcept { return (collapsedMask & (int) s) != 0; }

    int getCollapsedMask() const noexcept { return collapsedMask; }
    int getIndex() const noexcept { return index; }
    bool isSectionCollapsed (SectionBit s) const noexcept { return (collapsedMask & (int) s) != 0; }
    void setCollapsedMask (int mask, bool notify = true);
    void toggleSection (SectionBit s, bool allBuses = false);
    int requiredBayTop() const;
    bool isFolded() const noexcept { return Theme::isDeskFolded() || (collapsedMask & foldedBit) != 0; }
    static int foldedWidth() { return 66; }   // minimum folded bus width
    static int foldedWidth (MixerEngine&);

    std::shared_ptr<BusAnalysis> getAnalysis() const { return analysis; }   // loudness, for the meters window
    void refreshDevice();
    void refreshFromBus();
    void tick();

    std::function<void()> onLayoutChanged;   // removed, or the monitor bus changed

    // Column width limits.
    // A bus gets about 3/4 of a strip's width (see ConsoleContent::resized).
    static int minWidth() { return 84; }
    static int maxWidth() { return 200; }

private:
    void showTargetMenu();
    void showBusMenu();
    juce::PopupMenu builtInMenu();
    bool showPadButton() const { return bus.padEnabled.load() && (collapsedMask & ProcessorVisibility::pad) == 0; }
    bool showKey (Processor p) const { return (collapsedMask & ProcessorVisibility::key (p)) == 0; }
    bool hasKeys() const { return (collapsedMask & ProcessorVisibility::busKeys) != ProcessorVisibility::busKeys; }
    void layoutProcessingKeys (juce::Rectangle<int>&, int keyH);
    void showIconBrowser();
    void showColourWheel();
    void showCustomNormTargetPopup();
    void showCustomTpCeilingPopup();
    void showCustomDimLevelPopup();
    void showCustomAlignDelayPopup();
    juce::PopupMenu monitorMenu();   // dim, mono, alt speakers (the monitor bus only)
    void renameBus();
    void editNote();
    void showSectionMenu (SectionBit);
    void openProcessorPanel (Processor);
    void openVoicePad();
    void forLinked (const std::function<void (BusView&)>&);   // other buses sharing the same DCA link group
    void updateKeys();
    void refreshNormGainLabel();
    static bool isVirtualCable (const juce::String& deviceName);
    // Slot-based, never name-based: slots 0-2 are Hardware, 3-5 Virtual.
    // A custom bus name must never move a bus between groups.
    bool isVirtual() const { return engine.isVirtualBus (index); }
    // The bus's own name: the custom name when one is set, else A1..A3 / B1..B3.
    juce::String busName() const { return engine.getBusName (index); }

    MixerEngine& engine;
    Bus& bus;
    const int index;

    TapeLabel tape { true };
    MenuDotsButton menuButton;
    ChipButton targetButton;
    PanKnob panKnob;
    StripKey muteButton { "M" }, monButton { "MON" };
    StripKey eqKey { "EQ" }, compKey { "Comp" }, padButton { "Voice pad" };
    InsertRack inserts;
    int sectionAt (juce::Point<int>) const;
    int collapsedMask = 0;
    int hoveredSection = 0;
    bool inLayout = false;
    bool reordering = false;   // dragging the name plate to move the bus
    bool linking = false;      // re-entrancy guard while propagating fader/mute to linked buses
    int dragGrabX = 0;         // where in the bus the drag started
    int bayTop = 0;
    FaderSection faderSection;

    juce::ComboBox normCombo;   // loudness normalisation: Off / -23 / -16 / -14 LUFS
    juce::Label normGainLabel;  // gain the normaliser is currently applying

    juce::Rectangle<int> outputLegend, panLabelArea, panValueArea, limiterLegend, grHeadArea, grTrackArea, tpBadgeArea,
                         limiterSectionArea, loudnessLegend, loudnessValueArea,
                         processLegend, insertsLegend, latencyArea;
    juce::String latencyText, lastLoudnessText, lastNormGainText, lastCorrText;
    float lastCorrVal = 0.0f;
    std::vector<int> dividerYs;   // y of each 1 px section divider, in strip coords
    std::shared_ptr<BusAnalysis> analysis = std::make_shared<BusAnalysis>();
    MiniSpectrum spectrum { analysis };
    juce::Rectangle<int> spectrumLegend;
    juce::AudioBuffer<float> drainBuffer { 2, 32768 };
    int analysisTicks = 0;
    void drainAnalysis();
    void openAnalyser();
    bool limiting = false;
    int limitHoldFrames = 0;
    float limiterReductionDb = 0.0f;   // smoothed gain reduction of the safety limiter
};
