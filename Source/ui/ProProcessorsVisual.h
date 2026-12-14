#pragma once

#include <JuceHeader.h>
#include <array>
#include <functional>
#include <vector>
#include "engine/ChannelStrip.h"

class MixerEngine;

// Shared Pro-series visual base class matching ProEqVisual's dark-glass workflow:
// scrolling real-time telemetry, drag/wheel/double-click numeric parameter pills,
// Style/Mode chips, Presets menu, A/B compare, and Undo/Redo.
class ProSuiteVisual : public juce::Component,
                       public juce::SettableTooltipClient,
                       protected juce::Timer
{
public:
    ProSuiteVisual (ProcessingParams& fx, std::function<void()> onEdit);
    ~ProSuiteVisual() override;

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

protected:
    struct ParamPill
    {
        juce::String label;
        std::atomic<float>* target = nullptr;
        float minVal = 0.0f, maxVal = 1.0f, step = 0.1f, defaultVal = 0.0f;
        float scale = 1.0f;         // display unit scale (e.g. 100 for %)
        bool logDrag = false;
        std::function<juce::String (float)> formatFn;
        std::function<bool()> enabledFn;
        juce::Rectangle<float> bounds;
    };

    struct BarChip
    {
        juce::String id;
        std::function<juce::String()> textFn;
        std::function<bool()> activeFn;
        std::function<void (juce::Rectangle<int>)> onClick;
        float width = 62.0f;
        juce::Rectangle<float> bounds;
    };

    using Snapshot = std::vector<float>;

    void addPill (ParamPill p);
    void addChip (BarChip c);
    void pushHistory (bool force = false);
    void performUndo();
    void performRedo();
    void notifyChanged();
    void toggleAB();
    void copyAB();

    virtual Snapshot captureState() const = 0;
    virtual void restoreState (const Snapshot& s) = 0;
    virtual void buildPresetsMenu (juce::PopupMenu& menu) = 0;
    virtual void applyPresetId (int id) = 0;
    virtual void resetToDefaults() = 0;

    virtual void paintPlot (juce::Graphics& g, juce::Rectangle<float> area) const = 0;
    virtual void tickTelemetry() {}
    virtual bool handlePlotMouseDown (const juce::MouseEvent&) { return false; }
    virtual bool handlePlotMouseDrag (const juce::MouseEvent&) { return false; }
    virtual void handlePlotMouseUp (const juce::MouseEvent&) {}
    virtual bool handlePlotDoubleClick (const juce::MouseEvent&) { return false; }
    virtual bool handlePlotMouseMove (const juce::MouseEvent&) { return false; }
    virtual void drawOverviewItems (juce::Graphics& g, juce::Rectangle<float> header) const = 0;

    static void drawMetricChips (juce::Graphics& g, juce::Rectangle<float> header,
                                 std::initializer_list<std::tuple<juce::String, juce::String, bool>> items,
                                 bool moduleActive);
    static void drawScrollingTrace (juce::Graphics& g, juce::Rectangle<float> area,
                                    const std::array<float, 140>& traceA, const std::array<float, 140>& traceB,
                                    int head, float minDb, float maxDb,
                                    juce::Colour colA, juce::Colour colB, bool drawBAsReductionDown = true);
    static void drawNodeDot (juce::Graphics& g, juce::Point<float> pt, const juce::String& tag,
                             juce::Colour col, bool active, bool hovered, bool dragging);
    static void drawTagPill (juce::Graphics& g, juce::Rectangle<float> bounds, juce::Point<float> anchor,
                             const juce::String& text);
    static juce::String fmtSigned (float v, int dec = 1);

    ProcessingParams& fx;
    std::function<void()> notifyEdit;

    juce::Rectangle<float> headerRect, plotRect, pillRowRect, bottomBarRect;
    juce::Rectangle<float> presetRect, abRect, abCopyRect, undoRect, redoRect, resetRect;

private:
    void timerCallback() override;
    void layoutKeyboardControls();
    void syncKeyboardControls();
    void activateUtility (int index);
    std::vector<std::unique_ptr<juce::Slider>> keyboardValues;
    std::vector<std::unique_ptr<juce::Button>> keyboardButtons;
    void beginInlineEdit (int pillIndex);
    void commitInlineEdit();
    void cancelInlineEdit();
    int hitTestPill (juce::Point<float> pt) const noexcept;
    int hitTestChip (juce::Point<float> pt) const noexcept;

    std::vector<ParamPill> pills;
    std::vector<BarChip> chips;

    int hoveredPill = -1, hoveredChip = -1;
    int hoveredUtil = -1; // 0 preset, 1 ab, 2 copy, 3 undo, 4 redo, 5 reset
    int draggingPill = -1;
    bool draggingPlot = false;
    bool dragPushedUndo = false;
    float dragStartVal = 0.0f;
    juce::Point<float> dragStartPos {};

    Snapshot snapA, snapB;
    bool activeSlotB = false;
    bool snapInitialized = false;
    std::vector<Snapshot> undoStack, redoStack;

    std::unique_ptr<juce::TextEditor> inlineEditor;
    int inlineEditPill = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ProSuiteVisual)
};

//==============================================================================
class ProCompVisual final : public ProSuiteVisual
{
public:
    ProCompVisual (ProcessingParams& fx, std::function<float()> grFn, std::function<void()> onEdit);

protected:
    Snapshot captureState() const override;
    void restoreState (const Snapshot& s) override;
    void buildPresetsMenu (juce::PopupMenu& m) override;
    void applyPresetId (int id) override;
    void resetToDefaults() override;
    void tickTelemetry() override;
    void drawOverviewItems (juce::Graphics& g, juce::Rectangle<float> header) const override;
    void paintPlot (juce::Graphics& g, juce::Rectangle<float> area) const override;
    bool handlePlotMouseDown (const juce::MouseEvent& e) override;
    bool handlePlotMouseDrag (const juce::MouseEvent& e) override;
    void handlePlotMouseUp (const juce::MouseEvent&) override;
    bool handlePlotDoubleClick (const juce::MouseEvent& e) override;
    bool handlePlotMouseMove (const juce::MouseEvent& e) override;

private:
    static const char* styleName (int st) noexcept;
    juce::Point<float> threshPos() const noexcept;
    juce::Point<float> ratioPos() const noexcept;
    void getCurvesArea (juce::Rectangle<float> area, juce::Rectangle<float>& xferOut,
                        juce::Rectangle<float>& scopeOut, juce::Rectangle<float>& grColOut) const noexcept;

    std::function<float()> getGrDb;
    std::array<float, 140> inHist {}, grHist {};
    std::array<float, 3> smoothedBandDb {};
    int histHead = 0;
    float smoothedInDb = -60.0f, smoothedGrDb = 0.0f;
    int plotHover = 0, plotDrag = 0; // 1 = thresh, 2 = ratio
    float dragStartRatio = 3.0f, dragStartY = 0.0f;
};

//==============================================================================
class ProGateVisual final : public ProSuiteVisual
{
public:
    ProGateVisual (ProcessingParams& fx, std::function<float()> grFn, std::function<void()> onEdit);

protected:
    Snapshot captureState() const override;
    void restoreState (const Snapshot& s) override;
    void buildPresetsMenu (juce::PopupMenu& m) override;
    void applyPresetId (int id) override;
    void resetToDefaults() override;
    void tickTelemetry() override;
    void drawOverviewItems (juce::Graphics& g, juce::Rectangle<float> header) const override;
    void paintPlot (juce::Graphics& g, juce::Rectangle<float> area) const override;
    bool handlePlotMouseDown (const juce::MouseEvent& e) override;
    bool handlePlotMouseDrag (const juce::MouseEvent& e) override;
    void handlePlotMouseUp (const juce::MouseEvent&) override;
    bool handlePlotDoubleClick (const juce::MouseEvent& e) override;
    bool handlePlotMouseMove (const juce::MouseEvent& e) override;

private:
    void getSubRects (juce::Rectangle<float> area, juce::Rectangle<float>& xfer,
                      juce::Rectangle<float>& scope, juce::Rectangle<float>& bar) const noexcept;
    juce::Point<float> threshPos (juce::Rectangle<float> xfer) const noexcept;
    juce::Point<float> rangePos (juce::Rectangle<float> xfer) const noexcept;

    std::function<float()> getGrDb;
    std::array<float, 140> inHist {}, attenHist {};
    int histHead = 0;
    float smoothedInDb = -80.0f, smoothedAttenDb = 0.0f;
    int plotHover = 0, plotDrag = 0; // 1 = thresh, 2 = range
    float dragStartRange = -40.0f, dragStartY = 0.0f;
};

//==============================================================================
class ProDeEssVisual final : public ProSuiteVisual
{
public:
    ProDeEssVisual (MixerEngine& engine, ProcessingParams& fx, std::function<float()> grFn, std::function<void()> onEdit);
    ~ProDeEssVisual() override;

protected:
    Snapshot captureState() const override;
    void restoreState (const Snapshot& s) override;
    void buildPresetsMenu (juce::PopupMenu& m) override;
    void applyPresetId (int id) override;
    void resetToDefaults() override;
    void tickTelemetry() override;
    void drawOverviewItems (juce::Graphics& g, juce::Rectangle<float> header) const override;
    void paintPlot (juce::Graphics& g, juce::Rectangle<float> area) const override;
    bool handlePlotMouseDown (const juce::MouseEvent& e) override;
    bool handlePlotMouseDrag (const juce::MouseEvent& e) override;
    void handlePlotMouseUp (const juce::MouseEvent&) override;
    bool handlePlotDoubleClick (const juce::MouseEvent& e) override;
    bool handlePlotMouseMove (const juce::MouseEvent& e) override;

private:
    void getSubRects (juce::Rectangle<float> area, juce::Rectangle<float>& thrLane,
                      juce::Rectangle<float>& freqPlot, juce::Rectangle<float>& scope) const noexcept;
    juce::Point<float> detectorNodePos (juce::Rectangle<float> freqPlot) const noexcept;

    MixerEngine& engine;
    std::function<float()> getGrDb;
    std::array<float, 140> scHist {}, cutHist {};
    int histHead = 0;
    float smoothedScDb = -80.0f, smoothedCutDb = 0.0f;
    int plotHover = 0, plotDrag = 0; // 1 = thresh lane, 2 = freq/maxCut node
};

//==============================================================================
class ProDuckVisual final : public ProSuiteVisual
{
public:
    ProDuckVisual (MixerEngine& engine, ProcessingParams& fx, std::function<float()> grFn, std::function<void()> onEdit);

protected:
    Snapshot captureState() const override;
    void restoreState (const Snapshot& s) override;
    void buildPresetsMenu (juce::PopupMenu& m) override;
    void applyPresetId (int id) override;
    void resetToDefaults() override;
    void tickTelemetry() override;
    void drawOverviewItems (juce::Graphics& g, juce::Rectangle<float> header) const override;
    void paintPlot (juce::Graphics& g, juce::Rectangle<float> area) const override;
    bool handlePlotMouseDown (const juce::MouseEvent& e) override;
    bool handlePlotMouseDrag (const juce::MouseEvent& e) override;
    void handlePlotMouseUp (const juce::MouseEvent&) override;
    bool handlePlotDoubleClick (const juce::MouseEvent& e) override;
    bool handlePlotMouseMove (const juce::MouseEvent& e) override;

private:
    void getSubRects (juce::Rectangle<float> area, juce::Rectangle<float>& xfer,
                      juce::Rectangle<float>& scope, juce::Rectangle<float>& bar) const noexcept;
    juce::Point<float> duckNodePos (juce::Rectangle<float> xfer) const noexcept;

    MixerEngine& engine;
    std::function<float()> getGrDb;
    std::array<float, 140> scHist {}, duckHist {};
    int histHead = 0;
    float smoothedScDb = -80.0f, smoothedDuckDb = 0.0f;
    bool plotHover = false, plotDrag = false;
};

//==============================================================================
class ProReverbVisual final : public ProSuiteVisual
{
public:
    ProReverbVisual (ProcessingParams& fx, std::function<void()> onEdit);

protected:
    Snapshot captureState() const override;
    void restoreState (const Snapshot& s) override;
    void buildPresetsMenu (juce::PopupMenu& m) override;
    void applyPresetId (int id) override;
    void resetToDefaults() override;
    void drawOverviewItems (juce::Graphics& g, juce::Rectangle<float> header) const override;
    void paintPlot (juce::Graphics& g, juce::Rectangle<float> area) const override;
    bool handlePlotMouseDown (const juce::MouseEvent& e) override;
    bool handlePlotMouseDrag (const juce::MouseEvent& e) override;
    void handlePlotMouseUp (const juce::MouseEvent&) override;
    bool handlePlotDoubleClick (const juce::MouseEvent& e) override;
    bool handlePlotMouseMove (const juce::MouseEvent& e) override;

private:
    juce::Point<float> nodePos (juce::Rectangle<float> area) const noexcept;
    bool plotHover = false, plotDrag = false;
};

//==============================================================================
class ProLimiterVisual final : public ProSuiteVisual
{
public:
    ProLimiterVisual (ProcessingParams& fx, std::function<float()> grFn, std::function<void()> onEdit);
    ~ProLimiterVisual() override;

protected:
    Snapshot captureState() const override;
    void restoreState (const Snapshot& s) override;
    void buildPresetsMenu (juce::PopupMenu& m) override;
    void applyPresetId (int id) override;
    void resetToDefaults() override;
    void tickTelemetry() override;
    void drawOverviewItems (juce::Graphics& g, juce::Rectangle<float> header) const override;
    void paintPlot (juce::Graphics& g, juce::Rectangle<float> area) const override;
    bool handlePlotMouseDown (const juce::MouseEvent& e) override;
    bool handlePlotMouseDrag (const juce::MouseEvent& e) override;
    void handlePlotMouseUp (const juce::MouseEvent&) override;
    bool handlePlotDoubleClick (const juce::MouseEvent& e) override;
    bool handlePlotMouseMove (const juce::MouseEvent& e) override;

private:
    static const char* styleName (int st) noexcept;
    void getSubRects (juce::Rectangle<float> area, juce::Rectangle<float>& xfer,
                      juce::Rectangle<float>& scope, juce::Rectangle<float>& bar) const noexcept;
    juce::Point<float> driveNodePos (juce::Rectangle<float> xfer) const noexcept;

    std::function<float()> getGrDb;
    std::array<float, 140> outHist {}, grHist {};
    int histHead = 0;
    float smoothedOutDb = -60.0f, smoothedGrDb = 0.0f;
    bool plotHover = false, plotDrag = false;
};

//==============================================================================
class ProDenoiseVisual final : public ProSuiteVisual
{
public:
    ProDenoiseVisual (ProcessingParams& fx, std::function<void()> onEdit);

protected:
    Snapshot captureState() const override;
    void restoreState (const Snapshot& s) override;
    void buildPresetsMenu (juce::PopupMenu& m) override;
    void applyPresetId (int id) override;
    void resetToDefaults() override;
    void tickTelemetry() override;
    void drawOverviewItems (juce::Graphics& g, juce::Rectangle<float> header) const override;
    void paintPlot (juce::Graphics& g, juce::Rectangle<float> area) const override;
    bool handlePlotMouseDown (const juce::MouseEvent& e) override;
    bool handlePlotMouseDrag (const juce::MouseEvent& e) override;
    void handlePlotMouseUp (const juce::MouseEvent&) override;
    bool handlePlotDoubleClick (const juce::MouseEvent& e) override;

private:
    std::array<float, 140> voiceHist {};
    int histHead = 0;
    bool dragAmt = false;
    juce::Rectangle<float> lastAmtLane;
};
