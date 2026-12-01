#pragma once

#include <JuceHeader.h>
#include <array>
#include <functional>
#include "engine/ChannelStrip.h"

class MixerEngine;

// Classic v0.2.8 "Simple" processor visuals preserved for quick rotary-knob workflow
// when the Simple UI toggle is enabled in ProcessorPanel.

class SimpleEqVisual final : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
{
public:
    SimpleEqVisual (MixerEngine&, ProcessingParams&, bool showStripFilters,
                    std::function<void()> onEdit, std::function<void (int)> onSelectBand);
    ~SimpleEqVisual() override;

    void setSelected (int band);
    void paint (juce::Graphics& g) override;
    void mouseMove (const juce::MouseEvent& e) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent& e) override;
    void mouseDrag (const juce::MouseEvent& e) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override;
    void mouseDoubleClick (const juce::MouseEvent& e) override;

private:
    static constexpr int kNone = -1, kHpf = 100, kLpf = 101;
    static constexpr int kFftOrder = 11, kFftSize = 1 << kFftOrder, kRtaPoints = 96;
    static constexpr float kFMin = 20.0f, kFMax = 20000.0f, kDbMin = -16.0f, kDbMax = 16.0f;
    static constexpr float kRtaFloorDb = -78.0f;

    void timerCallback() override;
    void select (int band);
    juce::Point<float> nodePos (int n) const noexcept;
    int hitTestNode (juce::Point<float> pt) const noexcept;
    void applyDrag (juce::Point<float> pt);

    MixerEngine& engine;
    ProcessingParams& fx;
    bool showFilters;
    std::function<void()> notifyEdit;
    std::function<void (int)> onSelect;
    juce::Rectangle<float> plot;
    int hovered = kNone, dragging = kNone, selected = omx::kEqLegacyMid;
    juce::dsp::FFT rtaFft { kFftOrder };
    juce::dsp::WindowingFunction<float> rtaWindow { (size_t) kFftSize, juce::dsp::WindowingFunction<float>::hann };
    std::array<float, kFftSize * 2> fftData {};
    std::array<float, kRtaPoints> rtaDb {};
    bool hasRtaSignal = false;
};

class SimpleCompVisual final : public juce::Component, public juce::SettableTooltipClient
{
public:
    SimpleCompVisual (ProcessingParams&, std::function<float()> grFn, std::function<void()> onEdit);

    void paint (juce::Graphics& g) override;
    void mouseMove (const juce::MouseEvent& e) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent& e) override;
    void mouseDrag (const juce::MouseEvent& e) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent& e) override;

private:
    enum class Node { None, Thresh, Ratio };
    static constexpr float kInMin = -60.0f, kInMax = 0.0f, kOutMin = -60.0f, kOutMax = 12.0f;

    float evalOutDb (float inDb) const noexcept;
    juce::Point<float> threshNodePos() const noexcept;
    juce::Point<float> ratioNodePos() const noexcept;
    Node hitTestNode (juce::Point<float> pt) const noexcept;
    void applyDrag (juce::Point<float> pt);

    ProcessingParams& fx;
    std::function<float()> getGrDb;
    std::function<void()> notifyEdit;
    juce::Rectangle<float> plot;
    Node hovered = Node::None, dragging = Node::None;
    float dragStartY = 0.0f, dragStartRatio = 3.0f;
};

class SimpleGateVisual final : public juce::Component, public juce::SettableTooltipClient
{
public:
    SimpleGateVisual (ProcessingParams&, std::function<float()> grFn, std::function<void()> onEdit);

    void paint (juce::Graphics& g) override;
    void mouseMove (const juce::MouseEvent& e) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent& e) override;
    void mouseDrag (const juce::MouseEvent& e) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent& e) override;

private:
    enum class Node { None, Thresh, Range };
    static constexpr float kMinDb = -80.0f, kMaxDb = 0.0f;

    juce::Point<float> threshPos() const noexcept;
    juce::Point<float> rangePos() const noexcept;
    Node hitTestNode (juce::Point<float> pt) const noexcept;
    void applyDrag (juce::Point<float> pt);

    ProcessingParams& fx;
    std::function<float()> getGrDb;
    std::function<void()> notifyEdit;
    juce::Rectangle<float> plot;
    Node hovered = Node::None, dragging = Node::None;
    float dragStartY = 0.0f, dragStartRange = -40.0f;
};

class SimpleDeEssVisual final : public juce::Component, public juce::SettableTooltipClient
{
public:
    SimpleDeEssVisual (MixerEngine&, ProcessingParams&, std::function<float()> grFn, std::function<void()> onEdit);

    void paint (juce::Graphics& g) override;
    void mouseMove (const juce::MouseEvent& e) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent& e) override;
    void mouseDrag (const juce::MouseEvent& e) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent& e) override;

private:
    enum class DragPart { None, Thresh, MaxCut };
    static constexpr float kFMin = 500.0f, kFMax = 20000.0f, kDbMin = -22.0f, kDbMax = 4.0f;

    juce::Point<float> maxPos() const noexcept;
    void applyDrag (juce::Point<float> pt);

    MixerEngine& engine;
    ProcessingParams& fx;
    std::function<float()> getGrDb;
    std::function<void()> notifyEdit;
    juce::Rectangle<float> plot, threshLane;
    bool hovered = false;
    DragPart dragging = DragPart::None;
};

class SimpleDuckVisual final : public juce::Component, public juce::SettableTooltipClient
{
public:
    SimpleDuckVisual (MixerEngine&, ProcessingParams&, std::function<float()> grFn, std::function<void()> onEdit);

    void paint (juce::Graphics& g) override;
    void mouseMove (const juce::MouseEvent& e) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent& e) override;
    void mouseDrag (const juce::MouseEvent& e) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent& e) override;

private:
    juce::Point<float> nodePos() const noexcept;
    void applyDrag (juce::Point<float> pt);

    MixerEngine& engine;
    ProcessingParams& fx;
    std::function<float()> getGrDb;
    std::function<void()> notifyEdit;
    juce::Rectangle<float> plot;
    bool hovered = false, dragging = false;
};

class SimpleReverbVisual final : public juce::Component, public juce::SettableTooltipClient
{
public:
    SimpleReverbVisual (ProcessingParams&, std::function<void()> onEdit);

    void paint (juce::Graphics& g) override;
    void mouseMove (const juce::MouseEvent& e) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent& e) override;
    void mouseDrag (const juce::MouseEvent& e) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent& e) override;

private:
    juce::Point<float> nodePos() const noexcept;
    void applyDrag (juce::Point<float> pt);

    ProcessingParams& fx;
    std::function<void()> notifyEdit;
    juce::Rectangle<float> plot;
    bool hovered = false, dragging = false;
};

class SimpleLimiterVisual final : public juce::Component, public juce::SettableTooltipClient
{
public:
    SimpleLimiterVisual (ProcessingParams&, std::function<float()> grFn, std::function<void()> onEdit);

    void paint (juce::Graphics& g) override;
    void mouseMove (const juce::MouseEvent& e) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent& e) override;
    void mouseDrag (const juce::MouseEvent& e) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent& e) override;

private:
    juce::Point<float> nodePos() const noexcept;
    void applyDrag (juce::Point<float> pt);

    ProcessingParams& fx;
    std::function<float()> getGrDb;
    std::function<void()> notifyEdit;
    juce::Rectangle<float> plot;
    bool hovered = false, dragging = false;
};

class SimpleDenoiseVisual final : public juce::Component, public juce::SettableTooltipClient
{
public:
    SimpleDenoiseVisual (ProcessingParams&, std::function<void()> onEdit);

    void pushSample();
    void paint (juce::Graphics& g) override;
    void mouseDown (const juce::MouseEvent& e) override;
    void mouseDrag (const juce::MouseEvent& e) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;

private:
    void applyDrag (juce::Point<float> pt);

    static constexpr int kHist = 96;
    ProcessingParams& fx;
    std::function<void()> notifyEdit;
    std::array<float, kHist> history {};
    int head = 0;
    juce::Rectangle<float> plot, amountLane;
    bool dragging = false;
};
