#include "ui/AudioHealthPanel.h"
#include "app/AppSettings.h"
#include "ui/Theme.h"

namespace
{
    constexpr int margin = 18, rowHeight = 25, tableTop = 396, pathTop = 137, pathHeight = 58;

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
    reset.onClick = [this]
    {
        if (checking) { setView (false, false); return; }
        if (eventsVisible) engine.clearAudioEvents();
        else engine.resetDropoutCounters();
        timerCallback();
    };
    applyBuffer.setTitle ("Apply recommended audio buffer size");
    applyBuffer.setTooltip ("Changing the buffer briefly interrupts audio. Disabled during recording.");
    applyBuffer.onClick = [this]
    {
        bufferMessage = engine.applySuggestedBuffer (suggested);
        messageTime = juce::Time::getMillisecondCounter();
        lastSuggestionTime = 0;
        timerCallback();
    };
    check.onClick = [this] { runPreflight(); };
    check.setTooltip ("Check devices, routing, mic mutes and recording readiness without changing the mix.");
    addAndMakeVisible (check);
    view.onClick = [this] { showSignalPaths (checking || focused() || ! links.showPaths || eventsVisible); };
    historyButton.onClick = [this] { showEvents (! eventsVisible); };
    retry.onClick = [this] { chooseCapture(); };
    retry.setTooltip ("Reopen one Windows app capture. Only that app may pause briefly.");
    copy.setTooltip ("Copy device and app names, routes, timing counters and saved events to the clipboard.");
    copy.onClick = [this]
    {
        juce::SystemClipboard::copyTextToClipboard (engine.diagnostics());
        bufferMessage = "Copied audio diagnostics. Review app and device names before sharing.";
        messageTime = juce::Time::getMillisecondCounter();
        repaint();
    };
    exportButton.setTooltip ("Save a local text report without device names, app names, paths, audio or event text.");
    exportButton.onClick = [this]
    {
        reportChooser = std::make_unique<juce::FileChooser> ("Save anonymous audio report",
            juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("OpenMix-diagnostics.txt"), "*.txt");
        reportChooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                                  | juce::FileBrowserComponent::warnAboutOverwriting,
            [safe = juce::Component::SafePointer<AudioHealthPanel> (this)] (const juce::FileChooser& fc)
            {
                const auto file = fc.getResult();
                if (safe == nullptr || file == juce::File()) return;
                safe->bufferMessage = file.replaceWithText (safe->engine.privateReport())
                    ? "Report saved without names, paths or audio." : "Could not save the report. Try another folder.";
                safe->messageTime = juce::Time::getMillisecondCounter();
                safe->repaint();
            });
    };
    for (auto* button : { &view, &historyButton, &retry, &copy, &exportButton }) addAndMakeVisible (*button);
    addChildComponent (applyBuffer);
    addAndMakeVisible (settings);
    addAndMakeVisible (reset);
    viewport.setScrollBarsShown (true, false);
    viewport.setViewedComponent (&links, false);
    addAndMakeVisible (viewport);
    setSize (790, 580);
    refreshRows();
    startTimerHz (4);
}

void AudioHealthPanel::inspect (int strip, int bus)
{
    setView (true, false);
    focusStrip = strip;
    focusBus = bus;
    view.setButtonText ("All signal paths");
    bufferMessage.clear();
    refreshRows();
}

void AudioHealthPanel::showSignalPaths (bool show)
{
    setView (show, false);
}

void AudioHealthPanel::showEvents (bool show)
{
    setView (false, show);
}

void AudioHealthPanel::runPreflight()
{
    if (diskCheck.valid())
    {
        refreshRows();
        if (diskCheck.valid()) return;
    }
    setView (true, false);
    checking = true;
    bufferMessage.clear();
    checkedAt = juce::Time::getCurrentTime().formatted ("%H:%M:%S");
    view.setButtonText ("Signal paths");
    reset.setVisible (true);
    reset.setButtonText ("Audio overview");
    reset.setTooltip ("Return to the CPU graph and connection counters.");
    check.setButtonText ("Run again");
    const auto& settingsNow = AppSettings::get();
    links.paths = engine.preflight (settingsNow.recordWhat(), settingsNow.recordMixdown());
    const auto folder = Recorder::getRecordingsFolder();
    // Network and removable volumes may take time to respond. The worker
    // owns only the path and the promise, never the window or the engine.
    if (! diskCheck.valid())
    {
        auto result = std::make_shared<std::promise<MixerEngine::SignalPath>>();
        diskCheck = result->get_future();
        if (! juce::Thread::launch ([folder, result]
        {
            result->set_value (MixerEngine::recordingStorageCheck (folder));
        }))
            result->set_value ({ "Recording folder", "Review", "Could not start the storage check. Try again." });
    }
    check.setEnabled (false);
    links.paths.insert (links.paths.begin(), { "Recording folder", "Checking", "Checking free space and write access..." });
    refreshRows();
}

void AudioHealthPanel::setView (bool paths, bool events)
{
    checking = false;
    check.setButtonText ("Preflight");
    check.setEnabled (! diskCheck.valid());
    focusStrip = focusBus = -1;
    eventsVisible = events;
    const bool show = paths || events;
    links.showPaths = show;
    view.setButtonText (paths ? "Audio overview" : "Signal paths");
    historyButton.setButtonText (events ? "Overview" : "Events");
    reset.setButtonText (events ? "Clear history" : "Reset link counters");
    reset.setTooltip (events ? "Clear saved events on this computer. Counters are kept."
                             : "Clear link underruns and overruns. Device counters and the timeline are kept.");
    reset.setVisible (! paths);
    applyBuffer.setVisible (! show && suggested > 0);
    viewport.setViewPosition (0, 0);
    resized();
    refreshRows();
}

void AudioHealthPanel::chooseCapture()
{
    juce::PopupMenu menu;
    juce::Component::SafePointer<AudioHealthPanel> safe (this);
    for (const auto& row : engine.getSignalPaths (focusStrip, focusBus))
        if (row.exe.isNotEmpty())
            menu.addItem (row.name, [safe, index = row.strip, exe = row.exe]
            {
                if (safe == nullptr) return;
                safe->bufferMessage = safe->engine.restartCapture (index, exe);
                safe->messageTime = juce::Time::getMillisecondCounter();
                safe->refreshRows();
            });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&retry));
}

void AudioHealthPanel::timerCallback()
{
    if (! isShowing()) return;
    if (checking && ! diskCheck.valid() && bufferMessage.isEmpty()) return;
    const auto now = juce::Time::getMillisecondCounter();
    if (lastSuggestionTime == 0 || now - lastSuggestionTime >= 1000u)
    {
        suggested = engine.suggestedBuffer();
        lastSuggestionTime = now;
        applyBuffer.setVisible (! links.showPaths && suggested > 0);
        applyBuffer.setButtonText ("Use " + juce::String (suggested) + " frames");
    }
    applyBuffer.setEnabled (! engine.getRecorder().isRecording());
    if (now - messageTime > 6000u) bufferMessage.clear();
    refreshRows();
}

void AudioHealthPanel::refreshRows()
{
    if (diskCheck.valid() && diskCheck.wait_for (std::chrono::seconds (0)) == std::future_status::ready)
    {
        const auto storage = diskCheck.get();
        check.setEnabled (true);
        if (checking)
        {
            links.paths.front() = storage;
            std::stable_partition (links.paths.begin(), links.paths.end(), [] (const auto& row) { return row.state != "OK"; });
        }
    }
    if (eventsVisible)
    {
        const auto& events = engine.getAudioEvents();
        links.paths.clear();
        for (auto it = events.rbegin(); it != events.rend(); ++it)
            links.paths.push_back ({ it->source, it->time.replaceCharacter (' ', '\n'), (it->coincident ? "Multiple links within 50 ms  /  " : "") + it->details, {} });
        if (events.empty())
            links.paths.push_back ({ "No events yet", {}, "Dropouts and capture recovery attempts will appear here.", {} });
    }
    else if (links.showPaths && ! checking)
    {
        links.paths = engine.getSignalPaths (focusStrip, focusBus);
        if (focused() && links.paths.size() == 1)
            links.paths.push_back ({ "Channel no longer active", "Unavailable", "Choose All signal paths to see the current mix." });
    }
    else if (! checking) links.rows = engine.getBridgeHealthRows();
    bool hasApps = false;
    for (int i = 0; i < kNumStrips; ++i)
        if (engine.getStrip (i).active.load() && ! engine.getStrip (i).getApps().empty()) hasApps = true;
    if (focused()) hasApps = std::any_of (links.paths.begin(), links.paths.end(), [] (const auto& p) { return p.exe.isNotEmpty(); });
    retry.setEnabled (hasApps);
    links.setSize (viewport.getWidth() - viewport.getScrollBarThickness(),
                   links.showPaths ? pathHeight * (int) links.paths.size() : rowHeight * juce::jmax (1, (int) links.rows.size()));
    links.repaint();
    repaint();
}

void AudioHealthPanel::resized()
{
    auto area = getLocalBounds().reduced (margin);
    auto buttons = area.removeFromBottom (28);
    settings.setBounds (buttons.removeFromRight (130));
    buttons.removeFromRight (8);
    check.setBounds (buttons.removeFromRight (114));
    reset.setBounds (buttons.removeFromLeft (156));
    applyBuffer.setBounds (buttons.withSizeKeepingCentre (170, buttons.getHeight()));
    auto tools = area.withY (94).withHeight (28);
    const bool compact = tools.getWidth() < 732;
    view.setBounds (tools.removeFromLeft (compact ? 120 : 146));
    tools.removeFromLeft (8);
    historyButton.setBounds (tools.removeFromLeft (compact ? 78 : 100));
    tools.removeFromLeft (8);
    retry.setBounds (tools.removeFromLeft (compact ? 135 : 166));
    exportButton.setBounds (tools.removeFromRight (compact ? 109 : 130));
    tools.removeFromRight (8);
    copy.setBounds (tools.removeFromRight (compact ? 132 : 158));
    viewport.setBounds (area.withTop (links.showPaths ? pathTop : tableTop).withTrimmedBottom (10));
    links.setSize (viewport.getWidth() - viewport.getScrollBarThickness(),
                   links.showPaths ? pathHeight * (int) links.paths.size() : rowHeight * juce::jmax (1, (int) links.rows.size()));
}

void AudioHealthPanel::Links::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    auto area = getLocalBounds();
    if (showPaths)
    {
        for (const auto& path : paths)
        {
            auto row = area.removeFromTop (pathHeight);
            g.setColour (t.line);
            g.fillRect (row.removeFromTop (1));
            auto state = row.removeFromLeft (114);
            g.setFont (Theme::ui (12.0f, true));
            g.setColour (path.state == "Blocked" || path.state == "Disconnected" ? t.mute
                         : path.state == "Review" || path.state == "Recovering" ? t.accent
                         : path.state == "Idle" ? t.textDim : t.text);
            g.drawFittedText (path.state, state, juce::Justification::centredLeft, 2);
            g.setColour (t.text);
            g.setFont (Theme::ui (13.0f, true));
            g.drawText (path.name, row.removeFromTop (23), juce::Justification::centredLeft, true);
            g.setColour (t.textDim);
            g.setFont (Theme::ui (12.0f));
            g.drawFittedText (path.detail, row, juce::Justification::topLeft, 2);
        }
        return;
    }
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
    const int xruns = live ? engine.deviceDropouts() : -1;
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
    if (bufferMessage.isNotEmpty()) advice = bufferMessage;
    else if (checking)
    {
        int blocked = 0, review = 0;
        for (const auto& row : links.paths)
        {
            blocked += row.state == "Blocked";
            review += row.state == "Review";
        }
        advice << "Preflight at " << checkedAt << "   /   " << blocked << " blocked   /   " << review << " to review.  "
               << (diskCheck.valid() ? "Checking storage..." : "Run again after making changes.");
    }
    else if (eventsVisible) advice = "Last 7 days, up to 100 events. Times are local. Clear history also removes the saved file.";
    else if (focused()) advice = "Why is " + (focusStrip >= 0 ? engine.getStripName (focusStrip) : engine.getBusName (focusBus))
                               + " silent? Check the device, source and sends below.";
    else if (! live) advice = disconnected.isEmpty() ? juce::String ("Choose an audio device to start monitoring.")
                                               : "Reconnect " + disconnected[0] + " or choose another audio device.";
    else if (stalled) advice = "Audio callbacks have stopped. Check your device, then restart audio with Ctrl+R.";
    else if (! disconnected.isEmpty()) advice = "Reconnect " + disconnected.joinIntoString (", ") + ". OpenMix retries automatically.";
    else if (engine.mainDeviceHasSplitClocks()) advice = "Use one main device for both directions. Add the other as a separate input or bus to avoid clock drift.";
    else if (links.showPaths) advice = "Check each source and its sends below. Restart capture reopens just the selected Windows app.";
    else if (engine.memoryTrend().growing)
        advice = "Private memory has risen for 15 minutes. Check recent media or plug-in loads in your session.";
    else if (suggested > 0)
    {
        advice = suggested > frames ? "For more processing time, try " : "Stable timing with spare capacity. For lower latency, try ";
        advice << suggested << " frames (" << juce::String (1000.0 * suggested / juce::jmax (1.0, rate), 2) << " ms). "
               << (engine.getRecorder().isRecording() ? "Available after recording." : "Applying this briefly interrupts audio.");
    }
    else if (deviceDrops > 0 || peak >= 100.0f) advice = "Recent dropouts or late blocks. Keep watching for a buffer recommendation or bypass a demanding insert.";
    else if (linkDrops > 0) advice = "A connection dropped audio. Check its counters below or open Signal paths to inspect the route.";
    else if (engine.getCpuUsagePercent() >= 80.0) advice = "The mixer is close to its processing limit. Increase the buffer size or reduce processing.";
    else if (history.empty() || history.back().peakPct == 0.0f) advice = "Collecting callback timing and dropout counts...";
    else advice = "No recent dropouts or late blocks detected.";
    auto note = area.removeFromTop (42);
    g.setColour (t.panel);
    g.fillRoundedRectangle (note.toFloat(), 4.0f);
    g.setColour (t.text);
    g.setFont (Theme::ui (13.0f));
    g.drawFittedText (advice, note.reduced (10, 3), juce::Justification::centredLeft, 2);

    if (links.showPaths) return;
    area.removeFromTop (48);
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
    const auto& memory = engine.memoryTrend();
    if (memory.size)
    {
        juce::String reading;
        reading << "Memory " << memory.current() << " MiB";
        if (memory.size > 1)
            reading << " (" << (memory.change() >= 0 ? "+" : "") << memory.change() << " / " << memory.size - 1 << " min)";
        if (memory.growing) g.setColour (t.accent);
        g.drawText (reading, legend.removeFromRight (195), juce::Justification::centredRight);
    }
    g.drawText ("100% = deadline", legend, juce::Justification::centredRight);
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
