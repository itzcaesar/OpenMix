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

private:
    void timerCallback() override;
    struct Links final : juce::Component
    {
        std::vector<MixerEngine::BridgeHealthRow> rows;
        void paint (juce::Graphics&) override;
    };

    MixerEngine& engine;
    Links links;
    juce::Viewport viewport;
    juce::TextButton settings { "Audio device..." }, reset { "Reset link counters" };
};
