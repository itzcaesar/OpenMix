#include "ui/SetupWizard.h"
#include "app/AppSettings.h"
#include "app/Session.h"
#include "engine/ExternalIO.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

#include <algorithm>
#include <cmath>

SetupWizard::SetupWizard (MixerEngine& e, std::function<void()> onDone)
    : engine (e), onFinished (std::move (onDone))
{
    setSize (preferredWidth, preferredHeight);

    micLabel.setFont (Theme::ui (12.0f, true));
    addAndMakeVisible (micLabel);
    micCombo.setTitle ("Microphone input for IN 1");
    addAndMakeVisible (micCombo);

    outLabel.setFont (Theme::ui (12.0f, true));
    addAndMakeVisible (outLabel);
    outCombo.setTitle ("Headphones or speakers output for Bus A1");
    addAndMakeVisible (outCombo);

    meterNote.setFont (Theme::ui (11.5f));
    meterNote.setColour (juce::Label::textColourId, Theme::p().textDim);
    meterNote.setText ("Speak into your microphone after clicking Next, or preview live once IN 1 is assigned.", juce::dontSendNotification);
    addAndMakeVisible (meterNote);

    addChildComponent (routeB1Toggle);

    calibrateButton.onClick = [this] { startCalibration(); };
    addChildComponent (calibrateButton);

    applyGateToggle.setToggleState (true, juce::dontSendNotification);
    addChildComponent (applyGateToggle);
    applyNrToggle.setToggleState (false, juce::dontSendNotification);
    addChildComponent (applyNrToggle);

    statusNote.setFont (Theme::ui (11.5f));
    statusNote.setColour (juce::Label::textColourId, Theme::p().textDim);
    statusNote.setText ("Stay quiet for 3 seconds so OpenMix can measure room noise and suggest clean defaults.", juce::dontSendNotification);
    addChildComponent (statusNote);

    skipButton.onClick = [this] { finishWizard (false); };
    addAndMakeVisible (skipButton);

    backButton.onClick = [this] { goToStep (juce::jmax (0, step - 1)); };
    addAndMakeVisible (backButton);

    nextButton.onClick = [this]
    {
        if (step == Devices)
        {
            applyDeviceSelections (true);
            refreshRoutingStatus();
            goToStep (Routing);
        }
        else if (step == Routing)
        {
            if (routeB1Toggle.isEnabled() && routeB1Toggle.getToggleState() && ! foundVirtualCables.isEmpty())
            {
                juce::String err;
                engine.setBusDevice (3, foundVirtualCables[0], err, MixerEngine::DeviceChange::Select);
            }
            goToStep (Calibration);
        }
        else
        {
            finishWizard (calDone);
        }
    };
    addAndMakeVisible (nextButton);

    populateDevices();
    refreshRoutingStatus();
    goToStep (Devices);
    startTimerHz (30);
}

SetupWizard::~SetupWizard()
{
    stopTimer();
}

void SetupWizard::populateDevices()
{
    micChoices.clear();
    outChoices.clear();
    micCombo.clear (juce::dontSendNotification);
    outCombo.clear (juce::dontSendNotification);

    auto addMic = [this] (const juce::String& label, DeviceChoice::Kind kind, int idx, const juce::String& name)
    {
        micChoices.push_back ({ kind, idx, name });
        micCombo.addItem (label, (int) micChoices.size());
    };

    auto addOut = [this] (const juce::String& label, DeviceChoice::Kind kind, int idx, const juce::String& name)
    {
        outChoices.push_back ({ kind, idx, name });
        outCombo.addItem (label, (int) outChoices.size());
    };

    addMic ("Leave unassigned", DeviceChoice::None, -1, {});
    const auto activeIns = engine.getActiveInputNames();
    for (int i = 0; i < activeIns.size(); ++i)
        addMic ("Main: " + activeIns[i], DeviceChoice::Main, i, activeIns[i]);
    const auto winIns = engine.getWindowsInputNames();
    for (const auto& name : winIns)
        addMic ("Windows: " + name, DeviceChoice::Windows, -1, name);

    addOut ("Leave unchanged", DeviceChoice::None, -1, {});
    const auto outPairs = engine.getActiveOutputPairNames();
    for (int i = 0; i < outPairs.size(); ++i)
        addOut ("Main: " + outPairs[i], DeviceChoice::Main, i, outPairs[i]);
    const auto winOuts = engine.getWindowsOutputNames();
    for (const auto& name : winOuts)
        if (! isVirtualCableDeviceName (name))
            addOut ("Windows: " + name, DeviceChoice::Windows, -1, name);

    // Preselect Strip 0 current source or first available mic.
    const auto& mic = engine.getStrip (0);
    int micSel = 1;
    if (mic.sourceType.load() == (int) SourceType::Main && mic.inputChannel.load() >= 0)
    {
        for (size_t i = 0; i < micChoices.size(); ++i)
            if (micChoices[i].kind == DeviceChoice::Main && micChoices[i].mainIndex == mic.inputChannel.load())
                { micSel = (int) i + 1; break; }
    }
    else if (mic.sourceType.load() == (int) SourceType::Device && mic.sourceDeviceName.isNotEmpty())
    {
        for (size_t i = 0; i < micChoices.size(); ++i)
            if (micChoices[i].kind == DeviceChoice::Windows && micChoices[i].deviceName == mic.sourceDeviceName)
                { micSel = (int) i + 1; break; }
    }
    else if (micChoices.size() > 1)
    {
        micSel = 2;
    }
    micCombo.setSelectedId (micSel, juce::dontSendNotification);

    // Preselect Bus A1 current target or first main output pair.
    const auto& a1 = engine.getBus (0);
    int outSel = 1;
    if (a1.target.load() == (int) BusTarget::MainPair)
    {
        for (size_t i = 0; i < outChoices.size(); ++i)
            if (outChoices[i].kind == DeviceChoice::Main && outChoices[i].mainIndex == a1.outputPair.load())
                { outSel = (int) i + 1; break; }
    }
    else if (a1.target.load() == (int) BusTarget::Device && a1.deviceName.isNotEmpty())
    {
        for (size_t i = 0; i < outChoices.size(); ++i)
            if (outChoices[i].kind == DeviceChoice::Windows && outChoices[i].deviceName == a1.deviceName)
                { outSel = (int) i + 1; break; }
    }
    else if (outChoices.size() > 1)
    {
        outSel = 2;
    }
    outCombo.setSelectedId (outSel, juce::dontSendNotification);
}

void SetupWizard::refreshRoutingStatus()
{
    foundVirtualCables.clear();
    for (const auto& name : engine.getWindowsOutputNames())
        if (isVirtualCableDeviceName (name))
            foundVirtualCables.add (name);

    const bool hasCable = ! foundVirtualCables.isEmpty();
    routeB1Toggle.setEnabled (hasCable);
    routeB1Toggle.setToggleState (hasCable, juce::dontSendNotification);
}

void SetupWizard::applyDeviceSelections (bool showErrors)
{
    auto& mic = engine.getStrip (0);
    if (! mic.active.load())
        mic.active.store (true);
    mic.name = mic.name.isEmpty() ? juce::String ("Mic") : mic.name;

    const int micIdx = micCombo.getSelectedId() - 1;
    if (juce::isPositiveAndBelow (micIdx, (int) micChoices.size()))
    {
        const auto& c = micChoices[(size_t) micIdx];
        if (c.kind == DeviceChoice::Main)
            engine.setStripSourceMain (0, c.mainIndex, -1);
        else if (c.kind == DeviceChoice::Windows)
        {
            juce::String err;
            if (! engine.setStripSourceDevice (0, c.deviceName, err) && showErrors)
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                                        "Couldn't open microphone", err);
        }
        mic.setSend (0, true);
    }

    auto& a1 = engine.getBus (0);
    if (! a1.active.load())
        engine.addBus (0, false);

    const int outIdx = outCombo.getSelectedId() - 1;
    if (juce::isPositiveAndBelow (outIdx, (int) outChoices.size()))
    {
        const auto& c = outChoices[(size_t) outIdx];
        if (c.kind == DeviceChoice::Main)
            engine.setBusMainPair (0, c.mainIndex);
        else if (c.kind == DeviceChoice::Windows)
        {
            juce::String err;
            if (! engine.setBusDevice (0, c.deviceName, err, MixerEngine::DeviceChange::Select) && showErrors)
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                                        "Couldn't open output", err);
        }
    }
    engine.setMonitorBus (0);
    engine.externalChanges.fetch_add (1);
}

void SetupWizard::startCalibration()
{
    calSamplesDb.clear();
    calSamplesDb.reserve (kCalTotalTicks);
    calTicks = 0;
    calDone = false;
    calibrating = true;
    engine.getStrip (0).inputPeak.store (-1.0f);
    calibrateButton.setEnabled (false);
    statusNote.setText ("Measuring... please stay quiet for 3 seconds.", juce::dontSendNotification);
    repaint();
}

void SetupWizard::finishCalibration()
{
    calibrating = false;
    calibrateButton.setEnabled (true);
    calDone = true;

    if (calSamplesDb.empty())
    {
        measuredFloorDb = -70.0f;
    }
    else
    {
        std::sort (calSamplesDb.begin(), calSamplesDb.end());
        const size_t idx = std::min (calSamplesDb.size() - 1, (calSamplesDb.size() * 75) / 100);
        measuredFloorDb = juce::jlimit (-90.0f, -15.0f, calSamplesDb[idx]);
    }

    suggestedGateDb = juce::jlimit (-70.0f, -20.0f, std::round (measuredFloorDb + 8.0f));
    suggestNr = measuredFloorDb > -62.0f;

    applyGateToggle.setButtonText ("Enable Gate at " + juce::String (juce::roundToInt (suggestedGateDb)) + " dB");
    applyGateToggle.setToggleState (measuredFloorDb > -85.0f, juce::dontSendNotification);
    applyNrToggle.setButtonText (suggestNr ? "Enable Noise Removal (RNNoise - recommended for room noise)"
                                           : "Enable Noise Removal (RNNoise - optional, room is quiet)");
    applyNrToggle.setToggleState (suggestNr, juce::dontSendNotification);

    statusNote.setText ("Measured floor: " + juce::String (measuredFloorDb, 1) + " dBFS. "
                        "You can adjust Gate, EQ, or switch to DeepFilterNet 3 anytime from the strip.",
                        juce::dontSendNotification);
    nextButton.setButtonText ("Apply & Finish");
    repaint();
}

void SetupWizard::finishWizard (bool applyCalibrationDefaults)
{
    if (applyCalibrationDefaults)
    {
        auto& mic = engine.getStrip (0);
        if (applyGateToggle.getToggleState())
        {
            mic.fx.gateThresholdDb.store (suggestedGateDb);
            mic.fx.gateOn.store (true);
        }
        if (applyNrToggle.getToggleState())
        {
            mic.fx.denoiseModel.store ((int) omx::Denoiser::Model::RNNoise);
            mic.fx.denoiseOn.store (true);
        }
        engine.externalChanges.fetch_add (1);
    }

    AppSettings::get().setSetupWizardCompleted (true);
    AppSettings::get().setFloatingValue ("hintsShown", "1");
    Session::save (engine);

    if (onFinished)
        onFinished();
}

void SetupWizard::goToStep (int nextStep)
{
    step = juce::jlimit ((int) Devices, (int) Calibration, nextStep);
    calibrating = false;
    calibrateButton.setEnabled (true);

    const bool s0 = step == Devices;
    const bool s1 = step == Routing;
    const bool s2 = step == Calibration;

    micLabel.setVisible (s0);
    micCombo.setVisible (s0);
    outLabel.setVisible (s0);
    outCombo.setVisible (s0);
    meterNote.setVisible (s0);

    routeB1Toggle.setVisible (s1);

    calibrateButton.setVisible (s2);
    applyGateToggle.setVisible (s2);
    applyNrToggle.setVisible (s2);
    statusNote.setVisible (s2);

    backButton.setEnabled (! s0);
    nextButton.setButtonText (s2 ? (calDone ? "Apply & Finish" : "Finish") : "Next");
    repaint();
}

void SetupWizard::timerCallback()
{
    auto& mic = engine.getStrip (0);
    const float raw = mic.inputPeak.exchange (-1.0f);
    const float db = raw >= 0.0f ? juce::Decibels::gainToDecibels (juce::jmax (raw, 1.0e-5f), -90.0f) : -90.0f;

    if (db > livePeakDb)
        livePeakDb = db;
    else
        livePeakDb = juce::jmax (-90.0f, livePeakDb - 1.8f);

    if (calibrating)
    {
        ++calTicks;
        if (calTicks > 5 && raw >= 0.0f)   // skip first ~150 ms settle
            calSamplesDb.push_back (db);
        if (calTicks >= kCalTotalTicks)
            finishCalibration();
        else
            repaint (calBarArea);
    }

    if (step == Devices)
        repaint (meterArea);
}

void SetupWizard::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    g.fillAll (t.window);

    // Step indicator header
    auto header = getLocalBounds().reduced (22, 16).removeFromTop (44);
    static const char* const labels[3] { "1  Devices", "2  Routing", "3  Calibration" };
    const int sw = header.getWidth() / 3;
    for (int i = 0; i < 3; ++i)
    {
        auto cell = header.removeFromLeft (sw).reduced (4, 6);
        const bool active = (i == step);
        const bool done = (i < step);
        g.setColour (active ? t.accent : done ? t.panel : t.selBg);
        g.fillRoundedRectangle (cell.toFloat(), 5.0f);
        g.setColour (active ? t.accentEdge : t.line);
        g.drawRoundedRectangle (cell.toFloat().reduced (0.5f), 5.0f, 1.0f);
        g.setFont (Theme::ui (11.5f, active));
        g.setColour (active ? t.onAccent : done ? t.text : t.textDim);
        g.drawText (labels[i], cell, juce::Justification::centred);
    }

    // Content card
    g.setColour (t.panel);
    g.fillRoundedRectangle (contentArea.toFloat(), 7.0f);
    g.setColour (t.line);
    g.drawRoundedRectangle (contentArea.toFloat().reduced (0.5f), 7.0f, 1.0f);

    if (step == Devices)
    {
        g.setColour (t.meterWell);
        g.fillRoundedRectangle (meterArea.toFloat(), 3.0f);
        const float frac = juce::jlimit (0.0f, 1.0f, (livePeakDb + 60.0f) / 60.0f);
        if (frac > 0.0f)
        {
            g.setColour (livePeakDb > -3.0f ? t.meterHigh : livePeakDb > -12.0f ? t.meterMid : t.meterLow);
            g.fillRoundedRectangle (meterArea.toFloat().reduced (1.0f).withWidth ((meterArea.getWidth() - 2.0f) * frac), 2.0f);
        }
        g.setFont (Theme::mono (10.0f));
        g.setColour (t.textDim);
        g.drawText (livePeakDb <= -89.0f ? "No signal yet" : juce::String (livePeakDb, 1) + " dBFS",
                    meterArea.reduced (6, 0), juce::Justification::centredRight);
    }
    else if (step == Routing)
    {
        auto area = contentArea.reduced (20, 18);
        const bool hasCable = ! foundVirtualCables.isEmpty();

        auto drawRow = [&] (const juce::String& title, const juce::String& detail, juce::Colour dotCol)
        {
            auto row = area.removeFromTop (68);
            g.setColour (t.selBg);
            g.fillRoundedRectangle (row.toFloat(), 5.0f);
            g.setColour (t.line);
            g.drawRoundedRectangle (row.toFloat().reduced (0.5f), 5.0f, 1.0f);
            g.setColour (dotCol);
            g.fillEllipse ((float) row.getX() + 14.0f, (float) row.getY() + 18.0f, 10.0f, 10.0f);
            g.setFont (Theme::ui (12.5f, true));
            g.setColour (t.text);
            g.drawText (title, row.getX() + 34, row.getY() + 10, row.getWidth() - 48, 20, juce::Justification::centredLeft);
            g.setFont (Theme::ui (11.5f));
            g.setColour (t.textDim);
            g.drawFittedText (detail, row.getX() + 34, row.getY() + 30, row.getWidth() - 48, 30,
                              juce::Justification::topLeft, 2);
            area.removeFromTop (10);
        };

        drawRow ("Virtual Cable (OBS / Discord)",
                 hasCable ? ("Detected: " + foundVirtualCables.joinIntoString (", "))
                          : "Not detected. Install VB-Audio Virtual Cable (free) or use OpenMixASIO for DAWs.",
                 hasCable ? t.meterLow : t.accent);

        drawRow ("How to connect OBS Studio or Discord",
                 "In Discord or OBS, select the virtual cable's Output (e.g. CABLE Output) as your Microphone input.",
                 t.textDim);
    }
    else if (step == Calibration)
    {
        g.setColour (t.meterWell);
        g.fillRoundedRectangle (calBarArea.toFloat(), 4.0f);
        const float frac = calibrating ? juce::jlimit (0.0f, 1.0f, (float) calTicks / (float) kCalTotalTicks)
                                       : (calDone ? 1.0f : 0.0f);
        if (frac > 0.0f)
        {
            g.setColour (calDone ? t.meterLow : t.accent);
            g.fillRoundedRectangle (calBarArea.toFloat().reduced (1.0f).withWidth ((calBarArea.getWidth() - 2.0f) * frac), 3.0f);
        }
    }
}

void SetupWizard::resized()
{
    auto r = getLocalBounds().reduced (22, 16);
    r.removeFromTop (44 + 12);

    auto footer = r.removeFromBottom (34);
    skipButton.setBounds (footer.removeFromLeft (80));
    nextButton.setBounds (footer.removeFromRight (136));
    footer.removeFromRight (8);
    backButton.setBounds (footer.removeFromRight (86));

    r.removeFromBottom (12);
    contentArea = r;

    auto inner = contentArea.reduced (20, 18);

    // Step 1
    micLabel.setBounds (inner.removeFromTop (18));
    inner.removeFromTop (4);
    micCombo.setBounds (inner.removeFromTop (28));
    inner.removeFromTop (14);
    outLabel.setBounds (inner.removeFromTop (18));
    inner.removeFromTop (4);
    outCombo.setBounds (inner.removeFromTop (28));
    inner.removeFromTop (20);
    meterArea = inner.removeFromTop (18);
    inner.removeFromTop (8);
    meterNote.setBounds (inner.removeFromTop (38));

    // Step 2
    auto s2 = contentArea.reduced (20, 18);
    s2.removeFromTop (156);
    routeB1Toggle.setBounds (s2.removeFromTop (28));

    // Step 3
    auto s3 = contentArea.reduced (20, 18);
    calibrateButton.setBounds (s3.removeFromTop (32).withWidth (220));
    s3.removeFromTop (14);
    calBarArea = s3.removeFromTop (16);
    s3.removeFromTop (14);
    statusNote.setBounds (s3.removeFromTop (44));
    s3.removeFromTop (10);
    applyGateToggle.setBounds (s3.removeFromTop (28));
    s3.removeFromTop (6);
    applyNrToggle.setBounds (s3.removeFromTop (28));
}
