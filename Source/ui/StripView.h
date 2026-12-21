#pragma once

#include <JuceHeader.h>
#include "engine/MixerEngine.h"
#include "engine/VoicePad.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "ui/Panels.h"
#include "ui/InsertRack.h"

// One input channel strip, a narrow console column (top to bottom): INPUT (source, gain /
// HPF / LPF / pan knobs, polarity and mono), PROCESSING keys, INSERTS (VST3), SENDS (a key and
// a level knob per bus), the voice pad button, then the fader bay shared by every column:
// fader + meter, M / S / SAFE, latency, and the coloured name plate at the bottom.
// Presets live in the strip menu.
class StripView : public juce::Component, public juce::TooltipClient
{
public:
    StripView (MixerEngine&, int index);
    ~StripView() override;
    juce::String getTooltip() override;

    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    void resized() override;
    void visibilityChanged() override { if (! isVisible()) setSelected (false); }

    // Selection (click the strip or its name plate; Shift for a range, Ctrl to add or remove).
    // An edit on a selected strip is applied to every selected strip: faders and gain move by
    // the same amount, keys and other knobs take the same setting.
    static void clearSelection();
    void selectOnly() { clearSelection(); select ({}); }   // keyboard mixing
    bool isSelected() const noexcept { return selected; }
    int getIndex() const noexcept { return index; }

    void mouseDown (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

    enum SectionBit : int
    {
        SecTrim       = 1 << 0,
        SecProcessing = 1 << 1,
        SecInserts    = 1 << 2,
        SecSends      = 1 << 3,

        // "Show on this strip": a hidden part takes no space at all (no header either).
        HideProcessing = 1 << 8,
        HideInserts    = 1 << 9,
        HideSends      = 1 << 10,
        HideSoloSafe   = 1 << 11,
        HideLatency    = 1 << 12,
        HideClip       = 1 << 13,   // the input CLIP lamp (it still latches; it is just not shown)

        // Column width: neither bit = normal.
        WidthNarrow    = 1 << 14,
        WidthWide      = 1 << 15
    };
    static constexpr int foldedBit = 1 << 5;
    static constexpr int maskBits = foldedBit | 0x0f | 0xff00 | ProcessorVisibility::stripControls;
    // The look a strip can copy to others: everything in the mask.
    static constexpr int lookBits = maskBits;
    // This strip's column width, given the desk's normal strip width.
    int columnWidth (int normalWidth, int foldedW = foldedWidth()) const
    {
        if (isFolded())                     return foldedW;
        if (isHidden (WidthNarrow))         return minWidth();
        if (isHidden (WidthWide))           return juce::jmin (maxWidth() * 3 / 2, normalWidth * 3 / 2);
        return normalWidth;
    }
    bool isFolded() const noexcept { return Theme::isDeskFolded() || (collapsedMask & foldedBit) != 0; }
    bool isHidden (SectionBit s) const noexcept { return (collapsedMask & (int) s) != 0; }
    static int foldedWidth() { return 92; }   // room for GAIN/HPF/LPF/PAN (wrapped 2x2), SENDS, fader + meter
    static int foldedWidth (MixerEngine&);

    int getCollapsedMask() const noexcept { return collapsedMask; }
    bool isSectionCollapsed (SectionBit s) const noexcept { return (collapsedMask & (int) s) != 0; }
    void setCollapsedMask (int mask, bool notify = true);
    void toggleSection (SectionBit s, bool allStrips = false);
    int requiredBayTop() const;

    void refreshDevice();
    void refreshFromStrip();
    void closePluginEditors() { inserts.closeAllEditors(); }
    void tick();

    std::function<void()> onLayoutChanged;
    // Around a paste: the strips about to change (after = false), then the same strips again.
    static inline std::function<void (const juce::Array<int>& strips, bool after)> onPasteStep;   // the strip was removed, or buses changed

    // Column width limits.
    static int minWidth() { return 84; }
    static int maxWidth() { return 200; }

private:
    // Source + strip menu
    void showSourceMenu();
    void updateSourceButton();
    void showStripMenu();
    juce::PopupMenu builtInMenu();
    int trimKnobCount() const;
    int trimSectionHeight (int rowWidth, int diameter) const;
    void layoutTrimKnobs (juce::Rectangle<int> row, int diameter);
    bool showPadButton() const { return strip.padEnabled.load() && (collapsedMask & ProcessorVisibility::pad) == 0; }
    void showIconBrowser();
    void showColourWheel();
    void editNote();
    void showSectionMenu (SectionBit);
    void setPlateCursor();
    int dragGrabX = 0;   // where in the strip the drag started, so it follows the mouse from that point
    void swapProcessingAB();
    void confirmRemove();

    // Processing + sends + voice pad
    void openProcessorPanel (int index);
    void openSendPanel (int bus);
    void openVoicePad();
    void updateKeys();
    juce::Component* popupParent();

    // Strip presets (MixerEngine::stripPresets, saved in the session file).
    void applyPreset (const juce::String& name);
    void deletePreset (const juce::String& name);
    void showSavePresetDialog();

    juce::String displayName() const;
    void removeWithUndo();
    void applyDuckPreset (int sourceStrip);   // -1 = stop ducking
    void saveTemplateDialog();

    void select (const juce::ModifierKeys&);
    void setSelected (bool);
    void forOtherSelected (const std::function<void (StripView&)>&);
    void forLinked (const std::function<void (StripView&)>&);   // selected strips plus this strip's link group
    void showSyncDelayDialog();
    void showLatencyBreakdown();
    void copyStrip();
    void pasteStrip();
    StripKey& paintKey (int kind) { return kind == 0 ? muteButton : kind == 1 ? soloButton : safeButton; }

    MixerEngine& engine;
    ChannelStrip& strip;
    const int index;

    TapeLabel tape { true };
    MenuDotsButton menuButton;
    ChipButton sourceButton;
    DbSlider gainKnob, hpfKnob, lpfKnob;
    PanKnob panKnob;
    StripKey invertButton { juce::String::fromUTF8 ("\xc3\x98") }, monoButton { "MONO" };
    std::array<StripKey, ProcessorVisibility::keyCount> processKeys;
    juce::String selectedPreset;
    InsertRack inserts;
    std::array<StripKey, kNumBuses> sendButtons;
    std::array<DbSlider, kNumBuses> sendKnobs;
    StripKey padButton { "Voice pad" };
    StripKey muteButton { "M" }, soloButton { "S" }, safeButton { "SAFE" };
    FaderSection faderSection;

    juce::Rectangle<int> inputLegend, processLegend, insertsLegend, sendsLegend,
                         gainLabel, hpfLabel, lpfLabel, panLabel, latencyArea,
                         clipArea,          // the input CLIP lamp in the INPUT legend (click clears it)
                         abArea;            // the A/B compare key in the Processing legend
    bool clipShown = false;
    std::vector<int> dividerYs;   // y of each 1 px section divider, in strip coords
    juce::String latencyText;
    int sectionAt (juce::Point<int>) const;
    int collapsedMask = 0;
    int hoveredSection = 0;
    int bayTop = 0;
    bool inLayout = false;
    bool selected = false;
    // Dragging from M, S or SAFE across other strips sets theirs too.
    int paintKind = -1;   // 0 mute, 1 solo, 2 safe; -1 not dragging a key
    bool paintValue = false, painting = false;
    juce::Point<int> lastPaintAt;
    bool reordering = false;   // dragging the name plate to move the strip

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (StripView)
};
