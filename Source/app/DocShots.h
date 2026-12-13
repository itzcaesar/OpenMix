#pragma once

#include <JuceHeader.h>
#include <functional>

// Dev aid: OpenMix.exe --doc-shots <folder> renders the docs website's screenshots from a staged desk:
// a stand-in audio interface, named sources and buses, loaded soundboard pads, and a few seconds of
// real audio through the engine, so meters, analysers, loudness and gain reduction show real values.
// It opens no window, real audio device, session or remote server, and writes only to <folder>
// (plus generated pad sounds in the temp folder, deleted again), so a running OpenMix is unaffected.
class DocShots : private juce::Timer
{
public:
    static constexpr const char* flag = "--doc-shots";

    DocShots (juce::File folder, std::function<void (int exitCode)> onDone);
    ~DocShots() override;

private:
    struct Staging;
    std::unique_ptr<Staging> s;
    juce::File dir;
    std::function<void (int)> done;
    int ticks = 0;

    void timerCallback() override;
    bool renderAll();
};
