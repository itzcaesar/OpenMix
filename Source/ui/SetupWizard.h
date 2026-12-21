#pragma once

#include <JuceHeader.h>
#include "engine/MixerEngine.h"

#include <functional>
#include <vector>

// 3-step guided first-run Setup Wizard:
//   1. Pick microphone and headphones/speakers with a live input level meter.
//   2. Check virtual cable availability for Discord / OBS routing.
//   3. 3-second noise-floor calibration suggesting Gate threshold and NR defaults.
class SetupWizard final : public juce::Component,
                          private juce::Timer
{
public:
    SetupWizard (MixerEngine& engine, std::function<void()> onFinished);
    ~SetupWizard() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    static constexpr int preferredWidth = 560;
    static constexpr int preferredHeight = 430;

private:
    enum Step { Devices = 0, Routing = 1, Calibration = 2 };

    void populateDevices();
    void refreshRoutingStatus();
    void applyDeviceSelections (bool showErrors);
    void startCalibration();
    void finishCalibration();
    void finishWizard (bool applyCalibrationDefaults);
    void goToStep (int nextStep);
    void timerCallback() override;

    MixerEngine& engine;
    std::function<void()> onFinished;
    int step = Devices;

    // Device entries mapped to ComboBox item IDs (index = id - 1).
    struct DeviceChoice
    {
        enum Kind { None = 0, Main = 1, Windows = 2, VirtualBridge = 3 };
        Kind kind = None;
        int mainIndex = -1;
        juce::String deviceName;
    };
    std::vector<DeviceChoice> micChoices, outChoices;
    juce::StringArray foundVirtualCables;

    // Step 1 controls
    juce::Label micLabel { {}, "Microphone (IN 1)" };
    juce::ComboBox micCombo;
    juce::Label outLabel { {}, "Headphones / Speakers (A1)" };
    juce::ComboBox outCombo;
    juce::Label meterNote;

    // Step 2 controls
    juce::ToggleButton routeB1Toggle { "Route Bus B1 to the first detected virtual cable" };

    // Step 3 controls
    juce::TextButton calibrateButton { "Measure noise floor (3 s)" };
    juce::ToggleButton applyGateToggle { "Enable Gate with suggested threshold" };
    juce::ToggleButton applyNrToggle { "Enable Noise Removal (RNNoise)" };
    juce::Label statusNote;

    // Footer buttons
    juce::TextButton skipButton { "Skip" };
    juce::TextButton backButton { "Back" };
    juce::TextButton nextButton { "Next" };

    // Live meter & calibration state
    float livePeakDb = -90.0f;
    bool calibrating = false;
    int calTicks = 0;
    static constexpr int kCalTotalTicks = 90;   // 3.0 s at 30 Hz
    std::vector<float> calSamplesDb;
    bool calDone = false;
    float measuredFloorDb = -70.0f;
    float suggestedGateDb = -52.0f;
    bool suggestNr = false;

    juce::Rectangle<int> meterArea, calBarArea, contentArea;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SetupWizard)
};
