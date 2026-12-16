#include "ui/AudioHealthPanel.h"
#include "ui/Theme.h"

namespace
{
    constexpr int margin = 18, rowHeight = 25, tableTop = 358;

    void drawRow (juce::Graphics& g, juce::Rectangle<int> area, const MixerEngine::BridgeHealthRow* link)
    {
        const auto& t = Theme::p();
        const bool header = link == nullptr;
        g.setFont (header ? Theme::ui (11.5f, true) : Theme::mono (12.0f));
        auto column = [&] (int width, const juce::String& text, bool alert = false)
        {
            g.setColour (alert ? t.mute : header ? t.textDim : t.text);
            g.drawText (text, area.removeFromRight (width), juce::Justification::centredRight);
        };
        column (78, header ? "Overruns" : juce::String (link->overruns), ! header && link->overruns > 0);
        column (84, header ? "Underruns" : juce::String (link->underruns), ! header && link->underruns > 0);
        column (100, header ? "Correction" : juce::String (link->ratioPpm, 0) + " ppm");
        column (82, header ? "Buffer" : juce::String (link->delayMs, 1) + " ms");
        column (110, header ? "Write / read" : juce::String (link->writerBlock) + " / " + juce::String (link->readerBlock));
        g.setFont (Theme::ui (12.5f, true));
        g.drawText (header ? juce::String ("Audio link") : (link->isInput ? "IN    " : "OUT  ") + link->name,
                    area.withTrimmedRight (8), juce::Justification::centredLeft, true);
    }
}

AudioHealthPanel::AudioHealthPanel (MixerEngine& e, std::function<void()> openSettings) : engine (e)
{
    setTitle ("Audio health");
    settings.onClick = std::move (openSettings);
    reset.setTooltip ("Clear link underruns and overruns. Device counters and the timeline are kept.");
    reset.onClick = [this] { engine.resetDropoutCounters(); timerCallback(); };
    applyBuffer.setTitle ("Apply recommended audio buffer size");
    applyBuffer.setTooltip ("Changing the buffer briefly interrupts audio. Disabled during recording.");
    applyBuffer.onClick = [this]
    {
        bufferMessage = engine.applySuggestedBuffer (suggested);
        messageTime = juce::Time::getMillisecondCounter();
        lastSuggestionTime = 0;
        timerCallback();
    };
    addChildComponent (applyBuffer);
    addAndMakeVisible (settings);
    addAndMakeVisible (reset);
    viewport.setScrollBarsShown (true, false);
    viewport.setViewedComponent (&links, false);
    addAndMakeVisible (viewport);
    links.rows = engine.getBridgeHealthRows();
    setSize (770, 536);
    startTimerHz (4);
}

void AudioHealthPanel::timerCallback()
{
    if (! isShowing()) return;
    const auto now = juce::Time::getMillisecondCounter();
    if (lastSuggestionTime == 0 || now - lastSuggestionTime >= 1000u)
    {
        suggested = engine.suggestedBuffer();
        lastSuggestionTime = now;
        applyBuffer.setVisible (suggested > 0);
        applyBuffer.setButtonText ("Use " + juce::String (suggested) + " frames");
    }
    applyBuffer.setEnabled (! engine.getRecorder().isRecording());
    if (now - messageTime > 6000u) bufferMessage.clear();
    links.rows = engine.getBridgeHealthRows();
    links.setSize (viewport.getWidth() - viewport.getScrollBarThickness(),
                   rowHeight * juce::jmax (1, (int) links.rows.size()));
    links.repaint();
    repaint();
}

void AudioHealthPanel::resized()
{
    auto area = getLocalBounds().reduced (margin);
    auto buttons = area.removeFromBottom (28);
    settings.setBounds (buttons.removeFromRight (130));
    reset.setBounds (buttons.removeFromLeft (156));
    applyBuffer.setBounds (buttons.withSizeKeepingCentre (170, buttons.getHeight()));
    viewport.setBounds (area.withTop (tableTop).withTrimmedBottom (10));
    links.setSize (viewport.getWidth() - viewport.getScrollBarThickness(),
                   rowHeight * juce::jmax (1, (int) links.rows.size()));
}

void AudioHealthPanel::Links::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    auto area = getLocalBounds();
    if (rows.empty())
    {
        g.setColour (t.textDim);
        g.setFont (Theme::ui (13.0f));
        g.drawText ("No extra devices or app captures connected.", area, juce::Justification::centredLeft);
    }
    for (const auto& link : rows)
    {
        auto row = area.removeFromTop (rowHeight);
        g.setColour (t.line);
        g.fillRect (row.removeFromTop (1));
        drawRow (g, row, &link);
    }
}

void AudioHealthPanel::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    g.fillAll (t.window);
    auto area = getLocalBounds().reduced (margin);
    auto* device = engine.getDeviceManager().getCurrentAudioDevice();
    const bool live = device != nullptr && device->isPlaying();
    const bool stalled = engine.mainCallbackStalled();
    const double rate = live ? device->getCurrentSampleRate() : 0.0;
    const int frames = live ? device->getCurrentBufferSizeSamples() : 0;
    const int xruns = live ? device->getXRunCount() : -1;
    const auto history = engine.getHealthTimeline();
    const auto now = juce::Time::getMillisecondCounter();
    float peak = 0.0f;
    int deviceDrops = 0, linkDrops = 0;
    for (const auto& point : history)
        if (now - point.timeMs < 10000u)
        {
            peak = juce::jmax (peak, point.peakPct);
            deviceDrops += point.deviceDropoutDelta;
            linkDrops += point.dropoutDelta;
        }

    auto head = area.removeFromTop (26);
    g.setColour (t.textDim);
    g.setFont (Theme::mono (12.0f));
    if (rate > 0)
        g.drawText (juce::String (rate / 1000.0, 1) + " kHz   " + juce::String (frames) + " frames   "
                    + juce::String (1000.0 * frames / rate, 2) + " ms/block",
                    head.removeFromRight (300), juce::Justification::centredRight);
    g.setColour (t.text);
    g.setFont (Theme::ui (16.0f, true));
    g.drawText (live ? device->getName() : juce::String ("Audio offline"), head, juce::Justification::centredLeft, true);

    const auto disconnected = engine.getDisconnectedDevices();
    juce::String advice;
    if (! live) advice = disconnected.isEmpty() ? juce::String ("Choose an audio device to start monitoring.")
                                               : "Reconnect " + disconnected[0] + " or choose another audio device.";
    else if (stalled) advice = "Audio callbacks have stopped. Check your device, then restart audio with Ctrl+R.";
    else if (! disconnected.isEmpty()) advice = "Reconnect " + disconnected.joinIntoString (", ") + ". OpenMix retries automatically.";
    else if (engine.mainDeviceHasSplitClocks()) advice = "Use one main device for both directions. Add the other as a separate input or bus to avoid clock drift.";
    else if (bufferMessage.isNotEmpty()) advice = bufferMessage;
    else if (suggested > 0)
    {
        advice = suggested > frames ? "For more processing time, try " : "Stable timing with spare capacity. For lower latency, try ";
        advice << suggested << " frames (" << juce::String (1000.0 * suggested / juce::jmax (1.0, rate), 2) << " ms). "
               << (engine.getRecorder().isRecording() ? "Available after recording." : "Applying this briefly interrupts audio.");
    }
    else if (deviceDrops > 0 || peak >= 100.0f) advice = "Recent dropouts or late blocks. Keep watching for a buffer recommendation or bypass a demanding insert.";
    else if (linkDrops > 0) advice = "A link dropped audio recently. Check the counters below and try disabling low-latency mode for extra devices.";
    else if (engine.getCpuUsagePercent() >= 80.0) advice = "The mixer is close to its processing limit. Increase the buffer size or reduce processing.";
    else if (history.empty() || history.back().peakPct == 0.0f) advice = "Collecting callback timing and dropout counts...";
    else advice = "No recent dropouts or late blocks detected.";
    auto note = area.removeFromTop (42);
    g.setColour (t.panel);
    g.fillRoundedRectangle (note.toFloat(), 4.0f);
    g.setColour (t.text);
    g.setFont (Theme::ui (13.0f));
    g.drawFittedText (advice, note.reduced (10, 3), juce::Justification::centredLeft, 2);

    area.removeFromTop (10);
    auto values = area.removeFromTop (57);
    const int width = values.getWidth() / 4;
    auto metric = [&] (const juce::String& label, const juce::String& value)
    {
        auto cell = values.removeFromLeft (width);
        g.setColour (t.textDim);
        g.setFont (Theme::ui (12.0f, true));
        g.drawText (label, cell.removeFromTop (18), juce::Justification::centredLeft);
        g.setColour (t.text);
        g.setFont (Theme::mono (18.0f));
        g.drawText (value, cell.removeFromTop (28), juce::Justification::centredLeft);
    };
    const juce::String unavailable ("--");
    const int latency = live ? device->getInputLatencyInSamples() + device->getOutputLatencyInSamples() : 0;
    metric ("Mixer CPU", live && ! stalled ? juce::String (engine.getCpuUsagePercent(), 1) + "%" : unavailable);
    metric ("Peak load / 10 s", live && peak > 0.0f ? juce::String (peak, 1) + "%" : unavailable);
    metric ("Device I/O latency", rate > 0 && latency > 0 ? juce::String (1000.0 * latency / rate, 1) + " ms" : unavailable);
    metric ("Xruns / device + links", (xruns >= 0 ? juce::String (xruns) : unavailable) + " + " + juce::String (engine.getLinkDropouts()));

    auto chart = area.removeFromTop (124);
    g.setColour (t.meterWell);
    g.fillRoundedRectangle (chart.toFloat(), 5.0f);
    chart.reduce (12, 7);
    auto legend = chart.removeFromTop (19);
    g.setFont (Theme::ui (11.5f, true));
    g.setColour (juce::Colours::white);
    g.drawText ("Last 90 s", legend.removeFromLeft (88), juce::Justification::centredLeft);
    g.setColour (t.accent);
    g.drawText ("Mixer CPU", legend.removeFromLeft (94), juce::Justification::centredLeft);
    g.setColour (juce::Colours::lightgrey);
    g.drawText ("Peak load", legend.removeFromLeft (92), juce::Justification::centredLeft);
    g.setColour (t.meterHigh.brighter (0.3f));
    g.drawText ("Dropout", legend, juce::Justification::centredLeft);
    g.setColour (juce::Colours::lightgrey);
    g.drawText ("100% = block deadline", legend, juce::Justification::centredRight);
    auto plot = chart.reduced (0, 3).toFloat();
    auto y = [plot] (float pct) { return plot.getBottom() - plot.getHeight() * juce::jlimit (0.0f, 1.0f, pct / 125.0f); };
    g.setColour (juce::Colours::white.withAlpha (0.32f));
    g.drawHorizontalLine (juce::roundToInt (y (100)), plot.getX(), plot.getRight());
    juce::Path curve;
    bool started = false;
    for (const auto& point : history)
    {
        const auto age = now - point.timeMs;
        if (age > 90000u) continue;
        const float x = plot.getRight() - plot.getWidth() * (float) age / 90000.0f;
        g.setColour (juce::Colours::lightgrey.withAlpha (0.65f));
        g.fillRect (x - 1.5f, y (point.peakPct), 3.0f, plot.getBottom() - y (point.peakPct));
        if (point.dropoutDelta > 0 || point.deviceDropoutDelta > 0)
        {
            g.setColour (t.meterHigh);
            g.fillRect (x - 1.5f, plot.getY(), 3.0f, plot.getHeight());
        }
        if (started) curve.lineTo (x, y (point.cpuPct));
        else curve.startNewSubPath (x, y (point.cpuPct));
        started = true;
    }
    g.setColour (t.accent);
    g.strokePath (curve, juce::PathStrokeType (1.8f));

    g.setColour (t.textDim);
    g.setFont (Theme::ui (12.0f));
    juce::String timing;
    if (live)
        timing << "Since start     99.9th percentile " << juce::String (engine.callbackP999Us() / 1000.0, 2)
               << " ms      Longest block " << juce::String (engine.longestCallbackUs() / 1000.0, 2)
               << " ms      Late blocks " << (juce::int64) engine.callbackOverruns();
    g.drawText (timing, area.removeFromTop (30), juce::Justification::centredLeft);
    g.setColour (t.text);
    g.setFont (Theme::ui (13.5f, true));
    g.drawText ("Device and app connections", area.removeFromTop (24), juce::Justification::centredLeft);
    drawRow (g, juce::Rectangle<int> (margin, tableTop - rowHeight, links.getWidth(), rowHeight), nullptr);
}
