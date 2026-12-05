#pragma once

#include <JuceHeader.h>
#include <deque>
#include "dsp/Loudness.h"
#include "dsp/TruePeak.h"

// Analysis state of one bus, fed by BusView from the bus's analysis FIFO (message thread).
struct BusAnalysis
{
    omx::LoudnessMeter loudness;
    omx::TruePeakMeter truePeak;         // highest since the panel's reset
    omx::CorrelationMeter correlation;
    std::vector<float> history = std::vector<float> (4096, 0.0f);   // mono, for the spectrum
    int historyPos = 0;
    double sampleRate = 0.0;
    std::atomic<int> activeAnalysers { 0 };

    // Loudness history: short-term LUFS every 5 s for the last hour, oldest first
    // (-100 while silent). Message thread.
    static constexpr int historySeconds = 3600, historyStepMs = 5000;
    std::deque<float> lufsHistory;
    juce::uint32 lastHistoryMs = 0;
    void recordHistory (juce::uint32 nowMs)
    {
        if (lastHistoryMs != 0 && nowMs - lastHistoryMs < (juce::uint32) historyStepMs)
            return;
        lastHistoryMs = nowMs;
        const double st = loudness.shortTerm();
        lufsHistory.push_back (std::isfinite (st) ? (float) juce::jmax (-100.0, st) : -100.0f);
        while ((int) lufsHistory.size() > historySeconds * 1000 / historyStepMs)
            lufsHistory.pop_front();
    }

    void push (const float* left, const float* right, int numSamples)
    {
        loudness.push (left, right, numSamples);
        if (activeAnalysers.load (std::memory_order_relaxed) > 0)
        {
            truePeak.push (left, right, numSamples);
            correlation.push (left, right, numSamples, sampleRate);
        }
        const int cap = (int) history.size();
        const int mask = cap - 1;
        for (int i = 0; i < numSamples; ++i)
        {
            history[(size_t) historyPos] = 0.5f * (left[i] + right[i]);
            historyPos = (historyPos + 1) & mask;
        }
    }
};

// Small live spectrum shown inside a bus (32 log-spaced bands, 30 Hz to 18 kHz). Click, Enter
// or Space opens the full analyser.
class MiniSpectrum : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit MiniSpectrum (std::shared_ptr<BusAnalysis>);

    void update();   // ~10 Hz from the owner's timer
    void paint (juce::Graphics&) override;
    void mouseUp (const juce::MouseEvent&) override  { if (onClick) onClick(); }
    bool keyPressed (const juce::KeyPress&) override;
    void focusGained (FocusChangeType) override      { repaint(); }
    void focusLost (FocusChangeType) override        { repaint(); }

    std::function<void()> onClick;

private:
    static constexpr int fftOrder = 10, fftSize = 1 << fftOrder, numBands = 32;

    std::shared_ptr<BusAnalysis> analysis;
    juce::dsp::FFT fft { fftOrder };
    juce::dsp::WindowingFunction<float> window { (size_t) fftSize, juce::dsp::WindowingFunction<float>::hann };
    std::array<float, fftSize * 2> fftData {};
    std::array<float, numBands> bands {};   // dB, with decay
    double cachedSr = 0.0;
    std::array<int, numBands> binLo {}, binHi {};
    bool wasSilent = false;
};

// Pop-over: spectrum of the bus plus momentary / short-term / integrated loudness.
class AnalyserPanel : public juce::Component, private juce::Timer
{
public:
    AnalyserPanel (const juce::String& busName, std::shared_ptr<BusAnalysis>);
    ~AnalyserPanel() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;

    static constexpr int fftOrder = 11, fftSize = 1 << fftOrder;

    juce::String title;
    std::shared_ptr<BusAnalysis> analysis;
    juce::dsp::FFT fft { fftOrder };
    juce::dsp::WindowingFunction<float> window { (size_t) fftSize, juce::dsp::WindowingFunction<float>::hann };
    std::array<float, fftSize * 2> fftData {};
    std::array<float, fftSize / 2> levels {};   // dB, with decay
    juce::TextButton resetButton { "Reset integrated" };
    juce::Rectangle<int> titleArea, plotArea, numbersArea, historyArea;
};
