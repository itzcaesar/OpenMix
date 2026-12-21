#pragma once

#include <JuceHeader.h>
#include <array>
#include <functional>
#include <vector>
#include "engine/ChannelStrip.h"

class MixerEngine;

// Interactive FabFilter Pro-Q 4 style parametric EQ display + floating band inspector + analyzer bar.
class ProEqVisual final : public juce::Component,
                          public juce::SettableTooltipClient,
                          private juce::Timer
{
public:
    ProEqVisual (MixerEngine& engine, ProcessingParams& fx, bool showStripFilters,
                 std::function<void()> onEdit);
    ~ProEqVisual() override;

    void paint (juce::Graphics& g) override;
    void resized() override;

    void mouseMove (const juce::MouseEvent& e) override;
    void mouseExit (const juce::MouseEvent& e) override;
    void mouseDown (const juce::MouseEvent& e) override;
    void mouseDrag (const juce::MouseEvent& e) override;
    void mouseUp (const juce::MouseEvent& e) override;
    void mouseDoubleClick (const juce::MouseEvent& e) override;
    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override;
    juce::String getTooltip() override;   // the drawn toolbar buttons get their own tips
    bool keyPressed (const juce::KeyPress& key) override;

    void syncFromParams();
    int getSelectedBand() const noexcept { return selectedBand; }
    void selectBand (int band);
    int addBandAt (float hz, float db, omx::EqShape shape);
    void deleteBand (int band);

private:
    static constexpr int kNone = -1, kHpfNode = 100, kLpfNode = 101;
    static constexpr int kFftOrder = 12;          // 4096-pt FFT (~11.7 Hz resolution at 48 kHz)
    static constexpr int kFftSize = 1 << kFftOrder;
    static constexpr int kRtaPoints = 144;
    static constexpr float kFMin = 20.0f, kFMax = 20000.0f;
    static constexpr float kRtaFloorDb = -84.0f;

    struct Snapshot
    {
        bool eqOn = false;
        std::array<float, omx::kEqBands> db {}, hz {}, q {};
        std::array<bool, omx::kEqBands> used {}, bandOn {};
        std::array<int, omx::kEqBands> shape {}, slope {}, placement {};
        std::array<float, omx::kEqBands> dynRange {}, dynThresh {};
        std::array<bool, omx::kEqBands> dynAuto {};
        int character = 0;
        float outDb = 0.0f;
        bool autoGain = false;
        bool operator== (const Snapshot&) const = default;
    };

    enum class DragTarget
    {
        None = 0,
        NodeFreqGain,
        NodeDynRing,
        HudGain,
        HudFreq,
        HudQ,
        HudDynRange,
        HudDynThresh,
        BottomOutGain
    };

    enum class HitZone
    {
        None = 0,
        // Plot
        PlotRangePill,
        // Floating HUD
        HudBypass, HudShape, HudSlope, HudStereo,
        HudGain, HudFreq, HudQ, HudDynRange, HudDynAuto,
        HudSolo, HudDelete,
        // Piano roll
        PianoBar,
        // Bottom utility bar
        BarAdd, BarHpf, BarLpf, BarPresets, BarAB, BarABCopy,
        BarUndo, BarRedo, BarReset,
        BarAnalyzer, BarChar, BarAutoGain, BarOutGain, BarRange,
        BarBandPillBase = 200 // 200..215
    };

    void timerCallback() override;
    void updateRta (const std::array<float, ProcessingParams::kRtaRingSize>& ring,
                    const std::atomic<int>& writePos, std::array<float, kRtaPoints>& destDb,
                    bool& hasSignalFlag, double sr);
    void setCollisionTarget (int targetId);
    ProcessingParams* findCollisionFx() const noexcept;

    Snapshot captureSnapshot() const noexcept;
    void applySnapshot (const Snapshot& s, bool pushUndoState);
    void pushUndo();
    void performUndo();
    void performRedo();
    void loadPresetIndex (int idx);

    juce::Point<float> nodePos (int n) const noexcept;
    int hitTestNode (juce::Point<float> pt, bool* hitDynRingOut = nullptr) const noexcept;
    HitZone hitTestZones (juce::Point<float> pt, int& outBandPill) const noexcept;

    void openShapeMenu();
    void openSlopeMenu();
    void openStereoMenu();
    void openPresetMenu();
    void importAutoEqFile();
    void openAnalyzerMenu();
    void openCharacterMenu();
    void openBandContextMenu (int band);
    void beginInlineEdit (HitZone zone);
    void commitInlineEdit();
    void cancelInlineEdit();

    float activeRangeMaxDb() const noexcept;
    void cycleDisplayRange (int dir = 1);
    float freqToX (float hz) const noexcept;
    float xToFreq (float x) const noexcept;
    float dbToY (float db) const noexcept;
    float yToDb (float y) const noexcept;

    void applyNodeDrag (juce::Point<float> pt, const juce::ModifierKeys& mods);
    void applyHudValueDrag (juce::Point<float> pt, const juce::ModifierKeys& mods);
    int findFirstFreeBand() const noexcept;
    omx::EqShape suggestShapeAt (float hz, float db) const noexcept;

    void drawGrid (juce::Graphics& g) const;
    void drawSpectrum (juce::Graphics& g) const;
    void drawEqCurves (juce::Graphics& g) const;
    void drawNodes (juce::Graphics& g) const;
    void drawFloatingHud (juce::Graphics& g) const;
    void drawPianoRoll (juce::Graphics& g) const;
    void drawBottomBar (juce::Graphics& g) const;
    void drawHoverTag (juce::Graphics& g) const;

    MixerEngine& engine;
    ProcessingParams& fx;
    bool showFilters = false;
    std::function<void()> notifyEdit;

    // Layout geometry updated on resized()
    juce::Rectangle<float> plot, hudRect, pianoRect, bottomBarRect, rangePillRect;
    struct HudZones
    {
        juce::Rectangle<float> bypass, badge, shape, slope, stereo;
        juce::Rectangle<float> gain, freq, q, dynRange, dynAuto, solo, del;
    } hzZones;
    struct BarZones
    {
        juce::Rectangle<float> add, hpf, lpf, presets, ab, abCopy, undo, redo, reset;
        juce::Rectangle<float> analyzer, character, autoGain, outGain, range;
        std::array<juce::Rectangle<float>, omx::kEqBands> bandPills {};
    } barZones;

    // Analyzer preferences
    bool showPostRta = true, showPreRta = true, showPeakHold = true, frozenRta = false, showPianoRoll = false;
    float rtaTiltDbPerOct = 4.5f;   // 0, 3.0, or 4.5 dB/oct
    int displayRangeIdx = 1;        // 0 = +/-6 dB, 1 = +/-12 dB, 2 = +/-30 dB
    int collisionTargetId = -1;     // -1 none, 0..N strip, 100+bus

    // Selected / hover / drag state
    int selectedBand = -1;
    int hoveredNode = kNone;
    bool hoveredDynRing = false;
    DragTarget dragTarget = DragTarget::None;
    int draggingNode = kNone;
    bool altSoloDragging = false;
    HitZone hoveredZone = HitZone::None;
    int hoveredPillBand = -1;

    juce::Point<float> hoverPlotPos {};
    bool mouseInsidePlot = false;
    juce::Point<float> dragStartPos {};
    float dragStartVal = 0.0f;

    // A/B & Undo/Redo
    Snapshot snapA {}, snapB {};
    bool activeSlotB = false;
    std::vector<Snapshot> undoStack, redoStack;
    bool dragPushedUndo = false;

    // Inline numeric editor
    std::unique_ptr<juce::TextEditor> inlineEditor;
    HitZone inlineEditZone = HitZone::None;
    std::unique_ptr<juce::FileChooser> fileChooser;

    // 4096-pt FFT analyzer state
    juce::dsp::FFT rtaFft { kFftOrder };
    juce::dsp::WindowingFunction<float> rtaWindow { (size_t) kFftSize, juce::dsp::WindowingFunction<float>::hann };
    std::array<float, kFftSize * 2> fftData {};
    std::array<float, kRtaPoints> postRtaDb {}, preRtaDb {}, peakHoldDb {}, collRtaDb {};
    bool hasPostRta = false, hasPreRta = false, hasCollRta = false;
    int peakHoldAge = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ProEqVisual)
};
