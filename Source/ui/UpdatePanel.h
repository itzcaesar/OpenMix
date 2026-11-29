#pragma once

#include <JuceHeader.h>
#include "app/UpdateChecker.h"

// Dialog content shown when the user clicks the Update button or checks from Settings.
class UpdatePanel : public juce::Component
{
public:
    UpdatePanel (const UpdateReleaseInfo& release, std::function<void()> onClose);
    ~UpdatePanel() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    static constexpr int preferredWidth  = 500;
    static constexpr int preferredHeight = 360;

private:
    UpdateReleaseInfo release;
    UpdateInstaller installer;
    std::function<void()> closeCallback;

    double progressValue = -1.0;
    juce::ProgressBar progressBar { progressValue };
    juce::TextEditor notesBox;
    juce::Label statusLabel;
    juce::TextButton installButton { "Download & install" };
    juce::TextButton browserButton { "Release page" };
    juce::TextButton closeButton   { "Later" };

    bool installing = false;
    juce::Rectangle<int> headerArea, metaArea, notesLegend;
};
