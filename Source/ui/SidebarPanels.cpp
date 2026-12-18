#include "ui/SidebarPanels.h"
#include "ui/AnalyserPanel.h"
#include "ui/SoundboardBrowser.h"
#include "ui/Widgets.h"
#include "app/Session.h"
#include "app/AppSettings.h"
#include "engine/AppCapture.h"

namespace
{
    constexpr int rowH = 26, gap = 4;

    void drawRow (juce::Graphics& g, juce::Rectangle<int> r, bool lit, bool hovered)
    {
        const auto& t = Theme::p();
        g.setColour (lit ? t.accent : (hovered ? t.raised.brighter (0.08f) : t.raised));
        g.fillRoundedRectangle (r.toFloat(), 4.0f);
        g.setColour (lit ? t.accentEdge : t.line);
        g.drawRoundedRectangle (r.toFloat().reduced (0.5f), 4.0f, 1.0f);
    }

    juce::String dbOrDash (double v) { return std::isfinite (v) && v > -99.0 ? juce::String (v, 1) : juce::String ("--"); }
}

//==============================================================================
ScenesPanel::ScenesPanel (MixerEngine& e, SidebarHooks& h) : SidebarPanel (e, h)
{
    newButton.onClick = [this] { if (hooks.newScene) hooks.newScene(); };
    newButton.setTooltip ("Save the mix as it is now as a new scene.");
    addAndMakeVisible (newButton);
    startTimerHz (5);
}

int ScenesPanel::preferredHeight (int) const
{
    const int n = juce::jmax (1, (int) engine.scenes.size());
    return n * (rowH + gap) + 28;
}

juce::Rectangle<int> ScenesPanel::rowBounds (int i) const { return { 0, i * (rowH + gap), getWidth(), rowH }; }

int ScenesPanel::rowAt (int y) const
{
    const int i = y / (rowH + gap);
    return juce::isPositiveAndBelow (i, (int) engine.scenes.size()) && y >= 0 ? i : -1;
}

void ScenesPanel::resized()
{
    newButton.setBounds (getLocalBounds().removeFromBottom (24));
}

void ScenesPanel::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    const int n = (int) engine.scenes.size();
    if (n == 0)
    {
        g.setColour (t.textFaint);
        g.setFont (Theme::ui (12.0f));
        g.drawText ("No scenes yet.", rowBounds (0), juce::Justification::centredLeft);
    }
    for (int i = 0; i < n; ++i)
    {
        const auto& sc = engine.scenes[(size_t) i];
        auto r = rowBounds (i);
        const bool lit = i == engine.currentScene;
        drawRow (g, r, lit, i == hover || i == dragFrom);
        r.reduce (8, 0);
        g.setFont (Theme::mono (10.0f));
        g.setColour (lit ? t.onAccent : t.textFaint);
        g.drawText (juce::String (i + 1), r.removeFromLeft (16), juce::Justification::centredLeft);
        if (sc.fadeMs >= 0 || sc.autoAppExe.isNotEmpty())
        {
            const auto badge = sc.fadeMs >= 0 ? juce::String (sc.fadeMs / 1000.0, 1) + " s" : juce::String ("auto");
            auto b = r.removeFromRight ((int) std::ceil (juce::GlyphArrangement::getStringWidth (Theme::mono (9.5f), badge)) + 10).reduced (0, 5);
            g.setColour (lit ? t.onAccent.withAlpha (0.2f) : t.selBg);
            g.fillRoundedRectangle (b.toFloat(), 3.0f);
            g.setColour (lit ? t.onAccent : t.textDim);
            g.setFont (Theme::mono (9.5f));
            g.drawText (badge, b, juce::Justification::centred);
        }
        g.setColour (lit ? t.onAccent : t.text);
        g.setFont (Theme::ui (12.0f, lit));
        g.drawText (sc.name, r, juce::Justification::centredLeft, true);
    }
    if (dropAt >= 0 && dropAt != dragFrom)
    {
        g.setColour (t.accent);
        g.fillRect (0, juce::jmin (dropAt, n) * (rowH + gap) - gap / 2 - 1, getWidth(), 2);
    }
}

void ScenesPanel::timerCallback()
{
    if (! isShowing())
        return;
    juce::String names;
    for (auto& s : engine.scenes)
        names << s.name << "|" << s.fadeMs << "|" << s.autoAppExe << "\n";
    if ((int) engine.scenes.size() != shownCount || engine.currentScene != shownCurrent || names != shownNames)
    {
        shownCount = (int) engine.scenes.size();
        shownCurrent = engine.currentScene;
        shownNames = names;
        heightMayHaveChanged();
        repaint();
    }
}

void ScenesPanel::mouseMove (const juce::MouseEvent& e)
{
    const int h = rowAt (e.y);
    if (h != hover)
    {
        hover = h;
        setMouseCursor (h >= 0 ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
        repaint();
    }
}

void ScenesPanel::mouseExit (const juce::MouseEvent&) { hover = -1; repaint(); }

void ScenesPanel::mouseDown (const juce::MouseEvent& e)
{
    const int i = rowAt (e.y);
    dragFrom = -1;
    dropAt = -1;
    if (i < 0)
        return;
    if (e.mods.isPopupMenu())
    {
        juce::PopupMenu m;
        m.addSectionHeader (engine.scenes[(size_t) i].name);
        m.addItem ("Recall", [this, i] { if (hooks.recallScene) hooks.recallScene (i); });
        m.addItem ("Store the mix in this scene", [this, i] { if (hooks.storeScene) hooks.storeScene (i); });
        m.addItem ("Rename...", [this, i] { if (hooks.renameScene) hooks.renameScene (i); });
        m.addSeparator();
        m.addItem ("Move up", i > 0, false, [this, i] { if (hooks.moveScene) hooks.moveScene (i, i - 1); });
        m.addItem ("Move down", i + 1 < (int) engine.scenes.size(), false, [this, i] { if (hooks.moveScene) hooks.moveScene (i, i + 1); });
        m.addSeparator();
        m.addItem ("Delete...", [this, i] { if (hooks.deleteScene) hooks.deleteScene (i); });
        m.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (localAreaToGlobal (rowBounds (i))));
        return;
    }
    dragFrom = i;
}

void ScenesPanel::mouseDrag (const juce::MouseEvent& e)
{
    if (dragFrom < 0 || std::abs (e.getDistanceFromDragStartY()) < 5)
        return;
    dropAt = juce::jlimit (0, (int) engine.scenes.size(), (e.y + (rowH + gap) / 2) / (rowH + gap));
    setMouseCursor (juce::MouseCursor::DraggingHandCursor);
    repaint();
}

void ScenesPanel::mouseUp (const juce::MouseEvent& e)
{
    const int from = dragFrom, to = dropAt;
    dragFrom = dropAt = -1;
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
    repaint();
    if (from < 0 || e.mods.isPopupMenu())
        return;
    if (to >= 0)
    {
        const int target = to > from ? to - 1 : to;   // the gap it was dropped in
        if (target != from && hooks.moveScene)
            hooks.moveScene (from, target);
        return;
    }
    if (rowAt (e.y) == from && hooks.recallScene)
        hooks.recallScene (from);
}

//==============================================================================
RoutingGrid::RoutingGrid (MixerEngine& e, SidebarHooks& h) : SidebarPanel (e, h)
{
    startTimerHz (5);
}

std::vector<int> RoutingGrid::strips() const
{
    std::vector<int> v;
    for (int s : engine.getStripDisplayOrder())
        if (engine.getStrip (s).active.load())
            v.push_back (s);
    return v;
}

std::vector<int> RoutingGrid::buses() const
{
    std::vector<int> v;
    for (int b : engine.getBusDisplayOrder())
        if (engine.getBus (b).active.load())
            v.push_back (b);
    return v;
}

int RoutingGrid::preferredHeight (int) const { return ((int) strips().size() + 1) * 24; }

juce::Rectangle<int> RoutingGrid::cell (int row, int col) const
{
    const int nb = juce::jmax (1, (int) buses().size());
    const int cw = (getWidth() - nameW()) / nb;
    return { nameW() + col * cw, (row + 1) * 24, cw, 24 };
}

void RoutingGrid::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    const auto ss = strips();
    const auto bs = buses();
    g.setFont (Theme::ui (10.0f, true));
    for (int c = 0; c < (int) bs.size(); ++c)
    {
        const auto bar = Theme::busBarColour (bs[(size_t) c], engine.getBus (bs[(size_t) c]).colour);
        g.setColour (bar);
        auto head = cell (-1, c).reduced (2, 4);
        g.fillRoundedRectangle (head.toFloat(), 3.0f);
        g.setColour (Theme::textOn (bar));
        g.drawFittedText (engine.getBusName (bs[(size_t) c]), head.reduced (2, 0), juce::Justification::centred, 1, 0.6f);
    }
    for (int r = 0; r < (int) ss.size(); ++r)
    {
        const auto& strip = engine.getStrip (ss[(size_t) r]);
        auto name = juce::Rectangle<int> (0, (r + 1) * 24, nameW() - 4, 24);
        g.setColour (r == hover.y ? t.text : t.textDim);
        g.setFont (Theme::ui (11.5f));
        g.drawFittedText (engine.getStripName (ss[(size_t) r]), name, juce::Justification::centredLeft, 1, 0.7f);
        for (int c = 0; c < (int) bs.size(); ++c)
        {
            const int b = bs[(size_t) c];
            const int blocked = engine.blockedDestination (ss[(size_t) r], b);
            const bool on = blocked < 0 && strip.busOn[b].load();
            auto box = cell (r, c).withSizeKeepingCentre (18, 18).toFloat();
            g.setColour (on ? t.meterLow : (hover == juce::Point<int> (c, r) ? t.raised.brighter (0.1f) : t.raised));
            g.fillRoundedRectangle (box, 4.0f);
            g.setColour (on ? t.meterLow.darker (0.3f) : t.line);
            g.drawRoundedRectangle (box.reduced (0.5f), 4.0f, 1.0f);
            if (blocked >= 0)
            {
                g.setColour (t.text);
                g.drawText (blocked == b ? "L" : "H", box.toNearestInt(), juce::Justification::centred);
            }
        }
    }
}

void RoutingGrid::timerCallback()
{
    if (! isShowing())
        return;
    uint64_t h = 1469598103934665603ull;
    for (int s : strips())
    {
        h = (h ^ (uint64_t) s) * 1099511628211ull;
        for (int b : buses())
            h = (h ^ (uint64_t) (engine.getStrip (s).busOn[b].load() + 2 * (engine.blockedDestination (s, b) + 1))) * 1099511628211ull;
    }
    if (h != lastHash)
    {
        lastHash = h;
        heightMayHaveChanged();
        repaint();
    }
}

void RoutingGrid::mouseMove (const juce::MouseEvent& e)
{
    juce::Point<int> h { -1, -1 };
    const int ns = (int) strips().size(), nb = (int) buses().size();
    for (int r = 0; r < ns; ++r)
        for (int c = 0; c < nb; ++c)
            if (cell (r, c).contains (e.getPosition()))
                h = { c, r };
    if (h != hover)
    {
        hover = h;
        setMouseCursor (h.x >= 0 ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
        repaint();
    }
}

void RoutingGrid::mouseExit (const juce::MouseEvent&) { hover = { -1, -1 }; repaint(); }

void RoutingGrid::mouseDown (const juce::MouseEvent& e)
{
    mouseMove (e);
    if (hover.x < 0)
        return;
    const int s = strips()[(size_t) hover.y], b = buses()[(size_t) hover.x];
    auto& strip = engine.getStrip (s);
    if (strip.editLocked (ControlLocks::Routing) || engine.blockedDestination (s, b) >= 0)
        return;
    strip.setSend (b, ! strip.busOn[b].load());
    engine.externalChanges.fetch_add (1);   // the desk follows
    Session::save (engine);
    repaint();
}

//==============================================================================
SoundboardBrowserPanel::SoundboardBrowserPanel (MixerEngine& e, SidebarHooks& h) : SidebarPanel (e, h)
{
    browser = std::make_unique<SoundboardBrowser> (e, -1, 0, h.onSoundboardChanged);
    browser->setEmbeddedMode (true, h.openSoundboardBrowser);
    addAndMakeVisible (*browser);
}

SoundboardBrowserPanel::~SoundboardBrowserPanel() = default;
int SoundboardBrowserPanel::preferredHeight (int) const { return 360; }
void SoundboardBrowserPanel::resized() { if (browser != nullptr) browser->setBounds (getLocalBounds()); }

//==============================================================================
RecorderPanel::RecorderPanel (MixerEngine& e, SidebarHooks& h) : SidebarPanel (e, h)
{
    makeLamp (recordButton, "mute");
    recordButton.setClickingTogglesState (false);
    recordButton.onClick = [this] { if (hooks.toggleRecording) hooks.toggleRecording(); };
    replayButton.onClick = [this] { if (hooks.saveReplay) hooks.saveReplay(); };
    folderButton.onClick = [] { Recorder::getRecordingsFolder().createDirectory(); Recorder::getRecordingsFolder().startAsProcess(); };
    markerName.setTitle ("Recording marker label");
    markerName.setTextToShowWhenEmpty ("Optional label", Theme::p().textFaint);
    markerName.setInputRestrictions (120);
    markerButton.setTooltip ("Add a marker to this recording (Ctrl+Shift+M).");
    markerButton.onClick = [this]
    {
        if (hooks.addMarker && hooks.addMarker (markerName.getText()))
            markerName.clear();
    };
    markerName.onReturnKey = markerButton.onClick;
    addAndMakeVisible (markerName);
    markerButton.setEnabled (engine.getRecorder().isRecording());
    for (auto* b : { &recordButton, &replayButton, &folderButton, &markerButton })
        addAndMakeVisible (*b);
    startTimerHz (4);
}

int RecorderPanel::preferredHeight (int) const { return 28 + 6 + 28 + 6 + 22 + 6 + 5 * 22 + 6 + 26; }

void RecorderPanel::resized()
{
    auto r = getLocalBounds();
    auto top = r.removeFromTop (28);
    recordButton.setBounds (top.removeFromLeft (top.getWidth() / 2 - 2));
    top.removeFromLeft (4);
    replayButton.setBounds (top);
    r.removeFromTop (6);
    auto markerRow = r.removeFromTop (28);
    markerButton.setBounds (markerRow.removeFromRight (82));
    markerName.setBounds (markerRow.withTrimmedRight (4));
    r.removeFromTop (6);
    statusArea = r.removeFromTop (22);
    r.removeFromTop (6);
    folderButton.setBounds (r.removeFromBottom (26));
    r.removeFromBottom (6);
    listArea = r;
}

void RecorderPanel::rescan()
{
    // The newest recordings first: each take is a folder (or a file) in the recordings folder.
    recent = Recorder::getRecordingsFolder().findChildFiles (juce::File::findFilesAndDirectories, false);
    std::sort (recent.begin(), recent.end(), [] (const juce::File& a, const juce::File& b)
               { return a.getLastModificationTime() > b.getLastModificationTime(); });
    if (recent.size() > 5)
        recent.removeRange (5, recent.size() - 5);
    int64_t bytes = 0;
    if (auto& rec = engine.getRecorder(); rec.isRecording() && rec.getLastFolder().isDirectory())
        for (const auto& f : rec.getLastFolder().findChildFiles (juce::File::findFiles, true))
            bytes += f.getSize();
    sizeText = bytes > 0 ? juce::File::descriptionOfSizeInBytes (bytes) : juce::String();
}

void RecorderPanel::timerCallback()
{
    if (! isShowing())
        return;
    if (ticks++ % 8 == 0)
        rescan();
    auto& rec = engine.getRecorder();
    markerButton.setEnabled (rec.isRecording());
    markerButton.setButtonText (rec.isRecording() ? "Mark " + juce::String (rec.markerCount() + 1) : juce::String ("Mark"));
    recordButton.setButtonText (rec.isRecording() ? "Stop" : "Record");
    recordButton.setToggleState (rec.isRecording(), juce::dontSendNotification);
    replayButton.setEnabled (engine.getReplay().isEnabled());
    replayButton.setTooltip (engine.getReplay().isEnabled() ? "Save the last " + juce::String ((int) engine.getReplay().getSeconds()) + " s"
                                                            : juce::String ("The replay buffer is off (record options)."));
    repaint();
}

void RecorderPanel::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    auto& rec = engine.getRecorder();
    g.setFont (Theme::mono (12.0f));
    if (rec.isRecording())
    {
        const int s = (int) rec.getElapsedSeconds();
        g.setColour (t.mute);
        g.fillEllipse (statusArea.withWidth (10).withSizeKeepingCentre (8, 8).toFloat());
        g.setColour (t.text);
        g.drawText (juce::String::formatted ("REC %02d:%02d:%02d", s / 3600, (s / 60) % 60, s % 60)
                        + (sizeText.isNotEmpty() ? "   " + sizeText : juce::String()),
                    statusArea.withTrimmedLeft (16), juce::Justification::centredLeft);
    }
    else
    {
        static const char* what[] { "Buses", "Strips", "Buses & strips" };
        static const char* fmts[] { "WAV", "FLAC", "MP3" };
        const auto& st = AppSettings::get();
        const juce::String summary = juce::String (what[juce::jlimit (0, 2, st.recordWhat())])
                                   + (st.recordMixdown() ? " + Mix" : "")
                                   + juce::String::fromUTF8 (" \xc2\xb7 ") + fmts[juce::jlimit (0, 2, st.recordFormat())];
        g.setColour (t.textFaint);
        g.setFont (Theme::ui (11.5f));
        g.drawText (summary, statusArea, juce::Justification::centredLeft, true);
    }

    g.setFont (Theme::ui (11.5f));
    for (int i = 0; i < recent.size(); ++i)
    {
        auto row = listArea.withHeight (22).translated (0, i * 22);
        g.setColour (t.textDim);
        g.drawText (recent[i].getFileName(), row.withTrimmedRight (70), juce::Justification::centredLeft, true);
        g.setColour (t.textFaint);
        g.drawText (recent[i].getLastModificationTime().toString (false, true, false), row.removeFromRight (66),
                    juce::Justification::centredRight);
    }
    if (recent.isEmpty())
    {
        g.setColour (t.textFaint);
        g.drawText ("No recordings yet.", listArea.withHeight (22), juce::Justification::centredLeft);
    }
}

void RecorderPanel::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
    {
        if (hooks.showRecordMenu)
            hooks.showRecordMenu();
        return;
    }
    const int i = (e.y - listArea.getY()) / 22;
    if (listArea.contains (e.getPosition()) && juce::isPositiveAndBelow (i, recent.size()))
        recent[i].revealToUser();
}

//==============================================================================
LoudnessPanel::LoudnessPanel (MixerEngine& e, SidebarHooks& h) : SidebarPanel (e, h)
{
    busBox.onChange = [this] { bus = busBox.getSelectedId() - 1; repaint(); };
    resetButton.onClick = [this]
    {
        if (hooks.analysisFor)
            if (auto a = hooks.analysisFor (bus))
                a->loudness.reset();
        repaint();
    };
    addAndMakeVisible (busBox);
    addAndMakeVisible (resetButton);
    fillBuses();
    startTimerHz (4);
}

void LoudnessPanel::fillBuses()
{
    juce::String ids;
    for (int b : engine.getBusDisplayOrder())
        if (engine.getBus (b).active.load())
            ids << b << engine.getBusName (b) << ",";
    if (ids == lastBuses)
        return;
    lastBuses = ids;
    busBox.clear (juce::dontSendNotification);
    for (int b : engine.getBusDisplayOrder())
        if (engine.getBus (b).active.load())
            busBox.addItem (engine.getBusName (b), b + 1);
    if (busBox.indexOfItemId (bus + 1) < 0 && busBox.getNumItems() > 0)
        bus = busBox.getItemId (0) - 1;
    busBox.setSelectedId (bus + 1, juce::dontSendNotification);
}

void LoudnessPanel::resized()
{
    auto r = getLocalBounds();
    busBox.setBounds (r.removeFromTop (22));
    r.removeFromTop (6);
    numbersArea = r.removeFromTop (44);
    r.removeFromTop (6);
    resetButton.setBounds (r.removeFromBottom (26));
    r.removeFromBottom (6);
    graphArea = r;
}

void LoudnessPanel::timerCallback()
{
    if (! isShowing())
        return;
    fillBuses();
    repaint();
}

void LoudnessPanel::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    auto a = hooks.analysisFor ? hooks.analysisFor (bus) : nullptr;
    const double st = a != nullptr ? a->loudness.shortTerm() : -INFINITY;
    const double in = a != nullptr ? a->loudness.integrated() : -INFINITY;

    auto half = numbersArea.withWidth (numbersArea.getWidth() / 2);
    for (int i = 0; i < 2; ++i)
    {
        auto box = (i == 0 ? half : half.withX (half.getRight())).reduced (i == 0 ? 0 : 2, 0).withTrimmedRight (i == 0 ? 2 : 0);
        g.setColour (t.selBg);
        g.fillRoundedRectangle (box.toFloat(), 4.0f);
        g.setColour (t.textFaint);
        g.setFont (Theme::ui (9.5f, true));
        g.drawText (i == 0 ? "SHORT-TERM" : "INTEGRATED", box.removeFromTop (16).reduced (6, 0), juce::Justification::centredLeft);
        g.setColour (t.text);
        g.setFont (Theme::mono (16.0f));
        g.drawText (dbOrDash (i == 0 ? st : in) + " LUFS", box.reduced (6, 0), juce::Justification::centredLeft);
    }

    // The last hour, -60 .. 0 LUFS, with the -14 and -23 targets.
    g.setColour (t.meterWell);
    g.fillRoundedRectangle (graphArea.toFloat(), 3.0f);
    auto yFor = [this] (float lufs) { return graphArea.getBottom() - (float) graphArea.getHeight() * juce::jlimit (0.0f, 1.0f, (lufs + 60.0f) / 60.0f); };
    g.setFont (Theme::mono (9.0f));
    for (float target : { -14.0f, -23.0f })
    {
        g.setColour (t.textFaint.withAlpha (0.5f));
        g.drawHorizontalLine ((int) yFor (target), (float) graphArea.getX(), (float) graphArea.getRight());
        g.drawText (juce::String ((int) target), graphArea.getX() + 3, (int) yFor (target) - 11, 30, 10, juce::Justification::left);
    }
    if (a != nullptr && ! a->lufsHistory.empty())
    {
        const int n = (int) a->lufsHistory.size(), cap = BusAnalysis::historySeconds * 1000 / BusAnalysis::historyStepMs;
        juce::Path p;
        bool started = false;
        for (int i = 0; i < n; ++i)
        {
            const float v = a->lufsHistory[(size_t) i];
            const float x = graphArea.getX() + (float) graphArea.getWidth() * (float) (cap - n + i) / (float) (cap - 1);
            if (v <= -99.0f) { started = false; continue; }
            if (! started) { p.startNewSubPath (x, yFor (v)); started = true; }
            else           p.lineTo (x, yFor (v));
        }
        g.setColour (t.meterLow);
        g.strokePath (p, juce::PathStrokeType (1.5f));
    }
}

//==============================================================================
MicCheckPanel::MicCheckPanel (MixerEngine& e, SidebarHooks& h) : SidebarPanel (e, h)
{
    startTimerHz (20);
}

MicCheckPanel::~MicCheckPanel()
{
    if (playing >= 0)
        engine.getSoundboard().stopPreview();
}

std::vector<int> MicCheckPanel::mics() const
{
    std::vector<int> v;
    for (int s : engine.getStripDisplayOrder())
    {
        const auto& strip = engine.getStrip (s);
        const int src = strip.sourceType.load();
        if (strip.active.load() && (src == (int) SourceType::Main || src == (int) SourceType::Device))
            v.push_back (s);
    }
    return v;
}

int MicCheckPanel::preferredHeight (int) const
{
    return juce::jmax (1, (int) mics().size()) * 30 + 22;
}

void MicCheckPanel::resized()
{
    for (int i = 0; i < buttons.size(); ++i)
        buttons[i]->setBounds (getWidth() - 74, i * 30 + 2, 74, 24);
}

void MicCheckPanel::start (int s)
{
    if (checking >= 0)
        return;
    if (playing >= 0)
        engine.getSoundboard().stopPreview();
    playing = -1;
    engine.startMicCheck (s, 5.0);
    checking = s;
    message = "Talk now: recording 5 s of " + engine.getStripName (s) + "...";
    repaint();
}

void MicCheckPanel::finish()
{
    // Write the take to a temporary WAV and play it on the monitor bus (the soundboard preview).
    const int s = checking;
    checking = -1;
    checkFile = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("OpenMix-mic-check.wav");
    checkFile.deleteFile();
    bool ok = false;
    {
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (checkFile);
        const auto opts = juce::AudioFormatWriterOptions{}.withSampleRate (engine.getSampleRate()).withNumChannels (2).withBitsPerSample (16);
        if (! static_cast<juce::FileOutputStream*> (stream.get())->failedToOpen())
            if (auto writer = juce::WavAudioFormat().createWriterFor (stream, opts))
                ok = writer->writeFromAudioSampleBuffer (engine.micCheck.buffer, 0, engine.micCheck.written.load());
    }
    juce::String error;
    if (ok && engine.getSoundboard().previewFile (checkFile, error))
    {
        playing = s;
        message = "Playing back " + engine.getStripName (s) + " on the monitor bus.";
    }
    else
        message = "Couldn't play the check back" + (error.isNotEmpty() ? ": " + error : juce::String ("."));
    repaint();
}

void MicCheckPanel::timerCallback()
{
    if (checking >= 0 && engine.micCheck.strip.load() < 0)
        finish();
    if (playing >= 0 && ! engine.getSoundboard().isPreviewPlaying())
    {
        playing = -1;
        message = "Done. Check again any time.";
    }
    if (! isShowing())
        return;

    const auto now = mics();
    if (now != shownMics)
    {
        shownMics = now;
        buttons.clear();
        for (int s : shownMics)
        {
            auto* b = buttons.add (new juce::TextButton ("Check"));
            b->setTooltip ("Record 5 seconds of this mic, then hear it back on the monitor bus.");
            b->onClick = [this, s] { start (s); };
            addAndMakeVisible (b);
        }
        levels.assign (shownMics.size(), 0.0f);
        resized();
        heightMayHaveChanged();
    }
    for (size_t i = 0; i < shownMics.size(); ++i)
    {
        const auto& strip = engine.getStrip (shownMics[i]);
        const float db = juce::Decibels::gainToDecibels (juce::jmax (strip.peakL.load(), strip.peakR.load()), -100.0f);
        levels[i] = juce::jmax (db, levels[i] - 1.5f);
        buttons[(int) i]->setEnabled (checking < 0);
        buttons[(int) i]->setButtonText (checking == shownMics[i] ? "..." : playing == shownMics[i] ? "Playing" : "Check");
    }
    repaint();
}

void MicCheckPanel::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    if (shownMics.empty())
    {
        g.setColour (t.textFaint);
        g.setFont (Theme::ui (12.0f));
        g.drawText ("No mic strips (a device or main-input source).", getLocalBounds().withHeight (24), juce::Justification::centredLeft, true);
    }
    for (size_t i = 0; i < shownMics.size() && i < levels.size(); ++i)
    {
        auto row = juce::Rectangle<int> (0, (int) i * 30, getWidth() - 80, 28);
        g.setColour (t.text);
        g.setFont (Theme::ui (11.5f));
        g.drawText (engine.getStripName (shownMics[i]), row.removeFromTop (14), juce::Justification::centredLeft, true);
        auto bar = row.reduced (0, 3).toFloat();
        g.setColour (t.meterWell);
        g.fillRoundedRectangle (bar, 2.0f);
        const float frac = juce::jlimit (0.0f, 1.0f, (levels[i] + 60.0f) / 60.0f);
        g.setColour (levels[i] > -0.5f ? t.meterHigh : levels[i] > -12.0f ? t.meterMid : t.meterLow);
        g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * frac), 2.0f);
    }
    g.setColour (t.textDim);
    g.setFont (Theme::ui (11.0f));
    g.drawFittedText (message, getLocalBounds().removeFromBottom (20), juce::Justification::centredLeft, 1, 0.8f);
}

//==============================================================================
AppsPanel::AppsPanel (MixerEngine& e, SidebarHooks& h) : SidebarPanel (e, h)
{
    startTimerHz (1);
}

int AppsPanel::preferredHeight (int) const { return juce::jmax (1, (int) rows.size()) * (rowH + gap); }

void AppsPanel::rescan()
{
    std::vector<Row> now;
    for (const auto& app : listAudioApps())
    {
        Row r;
        r.exe = juce::String (app.exeName.c_str());
        r.playing = app.active;
        for (int s = 0; s < kNumStrips; ++s)
        {
            const auto& strip = engine.getStrip (s);
            if (strip.active.load() && strip.sourceType.load() == (int) SourceType::App && strip.findApp (r.exe) != nullptr)
                r.strip = s;
        }
        if (std::none_of (now.begin(), now.end(), [&r] (const Row& o) { return o.exe.equalsIgnoreCase (r.exe); }))
            now.push_back (r);
    }
    std::stable_sort (now.begin(), now.end(), [] (const Row& a, const Row& b) { return a.playing > b.playing; });

    const bool same = now.size() == rows.size()
                   && std::equal (now.begin(), now.end(), rows.begin(), [] (const Row& a, const Row& b)
                                  { return a.exe == b.exe && a.playing == b.playing && a.strip == b.strip; });
    if (same)
        return;
    rows = now;
    buttons.clear();
    for (auto& r : rows)
    {
        auto* b = buttons.add (new juce::TextButton (r.strip >= 0 ? "On a strip" : "Give it a strip"));
        b->setEnabled (r.strip < 0);
        const auto exe = r.exe;
        b->onClick = [this, exe] { if (hooks.giveAppAStrip) hooks.giveAppAStrip (exe); ticks = 0; };
        addAndMakeVisible (b);
    }
    resized();
    heightMayHaveChanged();
    repaint();
}

void AppsPanel::timerCallback()
{
    if (isShowing() && ticks++ % 2 == 0)
        rescan();   // every 2 s: listing audio sessions is not free
}

void AppsPanel::resized()
{
    for (int i = 0; i < buttons.size(); ++i)
        buttons[i]->setBounds (getWidth() - 104, i * (rowH + gap), 104, rowH);
}

void AppsPanel::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    if (rows.empty())
    {
        g.setColour (t.textFaint);
        g.setFont (Theme::ui (12.0f));
        g.drawText ("No apps are making sound.", getLocalBounds().withHeight (rowH), juce::Justification::centredLeft);
    }
    for (size_t i = 0; i < rows.size(); ++i)
    {
        auto r = juce::Rectangle<int> (0, (int) i * (rowH + gap), getWidth() - 110, rowH);
        g.setColour (rows[i].playing ? t.meterLow : t.textFaint);
        g.fillEllipse (r.removeFromLeft (12).withSizeKeepingCentre (6, 6).toFloat());
        g.setColour (t.text);
        g.setFont (Theme::ui (12.0f));
        g.drawText (rows[i].exe.upToLastOccurrenceOf (".", false, true), r, juce::Justification::centredLeft, true);
    }
}

//==============================================================================
NotesPanel::NotesPanel (MixerEngine& e, SidebarHooks& h) : SidebarPanel (e, h)
{
    editor.setMultiLine (true, true);
    editor.setReturnKeyStartsNewLine (true);
    editor.setTextToShowWhenEmpty ("Show notes, segment times... Saved with the session.", Theme::p().textFaint);
    editor.onTextChange = [this]
    {
        engine.sessionNotes = editor.getText();
        startTimer (1500);   // save once typing pauses
    };
    editor.onFocusLost = [this] { Session::save (engine); };
    addAndMakeVisible (editor);
    reload();
}

void NotesPanel::reload()
{
    if (editor.getText() != engine.sessionNotes)
        editor.setText (engine.sessionNotes, false);
}

void NotesPanel::timerCallback()
{
    stopTimer();
    Session::save (engine);
}

//==============================================================================
HotkeysPanelSide::HotkeysPanelSide (MixerEngine& e, SidebarHooks& h, GlobalHotkeys& k) : SidebarPanel (e, h), hotkeys (k)
{
    editButton.onClick = [this] { if (hooks.editHotkeys) hooks.editHotkeys(); };
    addAndMakeVisible (editButton);
    startTimerHz (4);
}

int HotkeysPanelSide::preferredHeight (int) const
{
    return juce::jmax (1, (int) hotkeys.getBindings().size()) * 22 + 6 + 26;
}

void HotkeysPanelSide::resized()
{
    editButton.setBounds (getLocalBounds().removeFromBottom (26));
}

bool HotkeysPanelSide::isOn (const GlobalHotkeys::Binding& b) const
{
    using A = GlobalHotkeys::Action;
    const bool strip = juce::isPositiveAndBelow (b.index, kNumStrips);
    switch (b.action)
    {
        case A::ToggleMute:   return strip && engine.getStrip (b.index).mute.load();
        case A::PushToTalk:   return strip && ! engine.getStrip (b.index).mute.load();
        case A::PlayPad:      return juce::isPositiveAndBelow (b.index, Soundboard::numPads) && engine.getSoundboard().isPlaying (b.index);
        case A::ToggleRecord: return engine.getRecorder().isRecording();
        case A::RecallScene:  return b.index == engine.currentScene;
        case A::Talkback:     return engine.talkbackOn.load();
        default:              return false;
    }
}

void HotkeysPanelSide::timerCallback()
{
    if (! isShowing())
        return;
    const auto now = hotkeys.getBindings();
    if (now.size() != shown.size())
    {
        shown = now;
        heightMayHaveChanged();
    }
    shown = now;
    repaint();
}

void HotkeysPanelSide::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    const auto strips = hooks.stripNames ? hooks.stripNames() : juce::StringArray();
    const auto scenes = hooks.sceneNames ? hooks.sceneNames() : juce::StringArray();
    if (shown.empty())
    {
        g.setColour (t.textFaint);
        g.setFont (Theme::ui (12.0f));
        g.drawText ("No hotkeys yet.", getLocalBounds().withHeight (22), juce::Justification::centredLeft);
    }
    for (size_t i = 0; i < shown.size(); ++i)
    {
        auto r = juce::Rectangle<int> (0, (int) i * 22, getWidth(), 20);
        const bool on = isOn (shown[i]);
        auto keys = r.removeFromLeft (juce::jmin (100, getWidth() / 3));
        g.setColour (on ? t.accent : t.selBg);
        g.fillRoundedRectangle (keys.toFloat(), 3.0f);
        g.setColour (on ? t.onAccent : t.textDim);
        g.setFont (Theme::mono (10.0f));
        g.drawFittedText (GlobalHotkeys::describe (shown[i].keys), keys.reduced (4, 0), juce::Justification::centred, 1, 0.7f);
        r.removeFromLeft (6);
        g.setColour (on ? t.text : t.textDim);
        g.setFont (Theme::ui (11.5f));
        g.drawText (GlobalHotkeys::describeAction (shown[i].action, shown[i].index, strips, scenes), r, juce::Justification::centredLeft, true);
    }
}
