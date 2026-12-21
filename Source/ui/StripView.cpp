#include "ui/StripView.h"
#include "ui/ControlLockMenu.h"
#include "ui/LatencyDetails.h"
#include "ui/WindowsAppsPanel.h"
#include "ui/Theme.h"
#include "app/Session.h"
#include "app/AppSettings.h"
#include "engine/AppCapture.h"
#include "ui/BusView.h"
#include "ui/DeskEvents.h"
#include "ui/VisibilityMenu.h"
#include "engine/FactoryPresets.h"

// A small rotary knob for the narrow strip (green value ring, see OpenMixLookAndFeel).
static void setupKnob (DbSlider& k, double lo, double hi, double mid, double home)
{
    k.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    k.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
    k.setRange (lo, hi, 0.1);
    k.setSkewFactorFromMidPoint (mid);
    k.setDoubleClickReturnValue (true, home);
    k.homeValue = home;
    k.setMouseDragSensitivity (160);
    k.setWantsKeyboardFocus (true);
    makeClickable (k);
}

static juce::String echoStatusText (const ChannelStrip& strip)
{
    const int status = strip.echoStatus.load();
    switch (status)
    {
        case ChannelStrip::SelfRoute: return "Paused. Remove the mic from the speaker mix, including feeds and solo.";
        case ChannelStrip::NeedMono:  return "Paused. Select one microphone channel or switch on MONO.";
        case ChannelStrip::NoMic:     return "Paused. Choose a hardware microphone.";
        case ChannelStrip::NoSpeaker: return "Paused. Connect the selected bus to speakers.";
        case ChannelStrip::Waiting:   return "Listening for matching speaker audio.";
        default:                      return "Tracking speaker echo at " + juce::String (status) + " ms.";
    }
}

static juce::String dbText (double v)
{
    return v <= -60.0 ? juce::String ("-inf") : (v > 0.05 ? "+" : "") + juce::String (v, 1);
}

namespace
{
    std::array<StripView*, kNumStrips> allStrips {};   // for selection, linked edits and dragging keys
    int selectAnchor = -1;                              // the strip a Shift-click range starts from
    bool linking = false;                               // applying an edit to the other selected strips
    std::unique_ptr<juce::XmlElement> stripClipboard;   // Copy strip
}

static juce::String hzText (double hz)
{
    return hz >= 1000.0 ? juce::String (hz / 1000.0, hz >= 10000.0 ? 0 : 1) + "k" : juce::String (juce::roundToInt (hz));
}

static juce::String panKnobText (int mode, double balPct, double leftPct, double rightPct)
{
    if (mode == ChannelStrip::PanDual)
    {
        if (std::abs (leftPct + 100.0) < 0.5 && std::abs (rightPct - 100.0) < 0.5)
            return "0";
        if (std::abs (leftPct) < 0.5 && std::abs (rightPct) < 0.5)
            return "M";
        if (leftPct >= 99.5 && rightPct <= -99.5)
            return "X";
        const double mid = (leftPct + rightPct) * 0.5;
        const int pct = juce::roundToInt (std::abs (mid));
        return pct == 0 ? juce::String ("0") : (mid < 0.0 ? "L" : "R") + juce::String (pct);
    }
    const int pct = juce::roundToInt (std::abs (balPct));
    if (pct == 0)
        return "0";
    return (balPct < 0.0 ? "L" : "R") + juce::String (pct);
}

StripView::StripView (MixerEngine& e, int i)
    : engine (e), strip (e.getStrip (i)), index (i),
      inserts (e, strip.inserts),
      faderSection (strip.peakL, strip.peakR, strip.rmsL, strip.rmsR, e.getStripName (i))
{
    allStrips[(size_t) i] = this;

    // Tab moves through this strip top to bottom before moving to the next strip.
    setFocusContainerType (FocusContainerType::keyboardFocusContainer);

    menuButton.onClick = [this] { showStripMenu(); };
    addAndMakeVisible (menuButton);

    sourceButton.onClick = [this] { showSourceMenu(); };
    addAndMakeVisible (sourceButton);

    // Input gain, -24..+24 dB. Double-click or Home resets to 0 dB; right-click sets a custom value.
    setupKnob (gainKnob, -24.0, 24.0, 0.0, 0.0);
    gainKnob.getProperties().set ("bipolar", true);
    gainKnob.customRangeHint = "-24 .. +24 dB";
    gainKnob.textFromValueFunction = [] (double v) { return dbText (v) + " dB"; };
    gainKnob.valueFromTextFunction = [] (const juce::String& s) { return s.trim().trimCharactersAtStart ("+ ").getDoubleValue(); };
    gainKnob.setTooltip ("Input gain. Drag, scroll, right-click to type a value, or double-click / Home for 0 dB.");
    gainKnob.onValueChange = [this]
    {
        if (! gainKnob.isEnabled()) { refreshFromStrip(); return; }
        const float before = strip.gainDb.load();
        strip.gainDb.store ((float) gainKnob.getValue());
        repaint (gainLabel);
        forOtherSelected ([d = strip.gainDb.load() - before] (StripView& o)
        {
            if (! o.gainKnob.isEnabled()) return;
            o.gainKnob.setValue (juce::jlimit (-24.0, 24.0, o.gainKnob.getValue() + d), juce::sendNotificationSync);
        });
    };
    addAndMakeVisible (gainKnob);

    // High-pass: all the way left is off. Low-pass: all the way right is off.
    setupKnob (hpfKnob, 20.0, 1000.0, 120.0, 20.0);
    hpfKnob.keyStep = 10.0; hpfKnob.pageStep = 100.0;
    hpfKnob.customRangeHint = "20 .. 1000 Hz (off)";
    hpfKnob.textFromValueFunction = [] (double v) { return v <= 20.5 ? juce::String ("off") : hzText (v) + " Hz"; };
    hpfKnob.valueFromTextFunction = [] (const juce::String& s)
    {
        const auto t = s.trim();
        if (t.equalsIgnoreCase ("off")) return 20.0;
        const double v = t.getDoubleValue();
        return t.containsIgnoreCase ("k") ? v * 1000.0 : v;
    };
    hpfKnob.setTooltip ("High-pass filter: cuts rumble below this frequency. Right-click to type a value, double-click for off.");
    hpfKnob.onValueChange = [this]
    {
        if (! hpfKnob.isEnabled()) { refreshFromStrip(); return; }
        const double v = hpfKnob.getValue();
        strip.setHpfCutoff ((float) v);
        strip.setHpfEnabled (v > 20.5);
        hpfKnob.getProperties().set ("off", v <= 20.5);
        repaint (hpfLabel);
        forOtherSelected ([v] (StripView& o) { if (o.hpfKnob.isEnabled()) o.hpfKnob.setValue (v, juce::sendNotificationSync); });
    };
    addAndMakeVisible (hpfKnob);

    setupKnob (lpfKnob, 1000.0, 20000.0, 6000.0, 20000.0);
    lpfKnob.keyStep = 500.0; lpfKnob.pageStep = 2000.0;
    lpfKnob.customRangeHint = "1k .. 20k Hz (off)";
    lpfKnob.textFromValueFunction = [] (double v) { return v >= 19990.0 ? juce::String ("off") : hzText (v) + " Hz"; };
    lpfKnob.valueFromTextFunction = [] (const juce::String& s)
    {
        const auto t = s.trim();
        if (t.equalsIgnoreCase ("off")) return 20000.0;
        const double v = t.getDoubleValue();
        return (t.containsIgnoreCase ("k") || (v > 0.0 && v < 100.0)) ? v * 1000.0 : v;
    };
    lpfKnob.setTooltip ("Low-pass filter: cuts hiss above this frequency. Right-click to type a value, double-click for off.");
    lpfKnob.onValueChange = [this]
    {
        if (! lpfKnob.isEnabled()) { refreshFromStrip(); return; }
        const double v = lpfKnob.getValue();
        strip.setLpfCutoff ((float) v);
        strip.setLpfEnabled (v < 19990.0);
        lpfKnob.getProperties().set ("off", v >= 19990.0);
        repaint (lpfLabel);
        forOtherSelected ([v] (StripView& o) { if (o.lpfKnob.isEnabled()) o.lpfKnob.setValue (v, juce::sendNotificationSync); });
    };
    addAndMakeVisible (lpfKnob);

    // Pan: GP Mix-Lite style Balance (single knob synced with Voice Pad Pan X) or Stereo Pan
    // (dual independent L/R endpoint dots on the ring). Right-click for mode and pan law.
    panKnob.setTooltip ("Stereo Pan: drag either white L/R dot directly around the ring, click the PAN readout for separate Left & Right sliders, or right-click for Balance mode, pan law (-3 / -4.5 / -6 dB), swap L/R, or typed values.");
    panKnob.onChange = [this] (int pMode, int pLaw, double balPct, double leftPct, double rightPct)
    {
        if (! panKnob.isEnabled()) { refreshFromStrip(); return; }
        strip.panMode.store (pMode);
        strip.panLaw.store (pLaw);
        strip.panL.store ((float) juce::jlimit (-1.0, 1.0, leftPct / 100.0));
        strip.panR.store ((float) juce::jlimit (-1.0, 1.0, rightPct / 100.0));
        if (pMode == ChannelStrip::PanBalance)
        {
            const float px = (float) juce::jlimit (-1.0, 1.0, balPct / 100.0);
            strip.pad.setModePosition (VoicePadParams::Pan, px, strip.pad.modeY[VoicePadParams::Pan].load());
        }
        repaint (panLabel);
        forOtherSelected ([pMode, pLaw, balPct, leftPct, rightPct] (StripView& o)
        {
            if (! o.panKnob.isEnabled()) return;
            o.strip.panMode.store (pMode);
            o.strip.panLaw.store (pLaw);
            o.strip.panL.store ((float) juce::jlimit (-1.0, 1.0, leftPct / 100.0));
            o.strip.panR.store ((float) juce::jlimit (-1.0, 1.0, rightPct / 100.0));
            if (pMode == ChannelStrip::PanBalance)
                o.strip.pad.setModePosition (VoicePadParams::Pan, (float) juce::jlimit (-1.0, 1.0, balPct / 100.0),
                                             o.strip.pad.modeY[VoicePadParams::Pan].load());
            o.panKnob.setState (pMode, pLaw, balPct, leftPct, rightPct);
            o.repaint (o.panLabel);
        });
    };
    addAndMakeVisible (panKnob);

    // Polarity invert and mono (also in the strip menu).
    makeLamp (invertButton, "key");
    invertButton.setTitle ("Invert polarity");
    invertButton.setTooltip (juce::String::fromUTF8 ("Invert the polarity of this strip (\xc3\x98)."));
    invertButton.onClick = [this]
    {
        strip.invertPolarity.store (! strip.invertPolarity.load());
        refreshFromStrip();
        forOtherSelected ([on = strip.invertPolarity.load()] (StripView& o) { if (! o.invertButton.isEnabled()) return; o.strip.invertPolarity.store (on); o.refreshFromStrip(); });
    };
    addAndMakeVisible (invertButton);

    makeLamp (monoButton, "key");
    monoButton.setTitle ("Mono");
    monoButton.setTooltip ("Sum this strip to mono.");
    monoButton.onClick = [this]
    {
        strip.mono.store (! strip.mono.load());
        refreshFromStrip();
        forOtherSelected ([on = strip.mono.load()] (StripView& o) { if (! o.monoButton.isEnabled()) return; o.strip.mono.store (on); o.refreshFromStrip(); });
    };
    addAndMakeVisible (monoButton);

    // The session's copy wins; settings.xml is the fallback for sessions saved before it had one.
    collapsedMask = (strip.viewMask >= 0 ? strip.viewMask : AppSettings::get().stripCollapsedMask (index)) & maskBits;
    strip.viewMask = collapsedMask;

    inserts.onRowCountChanged = [this]
    {
        if (! inLayout && getHeight() > 0)
        {
            resized();
            repaint();
            if (onLayoutChanged)
                onLayoutChanged();
        }
    };
    addAndMakeVisible (inserts);

    // Processing keys: click opens the panel, Space switches the processor on/off directly.
    for (int k = 0; k < (int) processKeys.size(); ++k)
    {
        auto& key = processKeys[(size_t) k];
        const auto proc = (Processor) k;
        key.setButtonText (processorShortName (proc));
        makeLamp (key, "key");
        key.onClick = [this, k] { openProcessorPanel (k); };
        VisibilityMenu::attachProcessorMenu (key, *this, allStrips, "strip",
                                             processorName (proc), ProcessorVisibility::key (proc),
                                             [this, p = proc] { resetBuiltIns (*this, strip.fx, false, (int) p, [this] { refreshFromStrip(); }); });
        key.onSpace = [this, proc]
        {
            auto& flag = processorOn (strip.fx, proc);
            flag.store (! flag.load());
            updateKeys();
        };
        addAndMakeVisible (key);
    }

    // Sends: the key switches the send, the knob sets its level; right-click / M on the key
    // opens level and pre/post.
    for (int b = 0; b < kNumBuses; ++b)
    {
        auto& btn = sendButtons[(size_t) b];
        makeLamp (btn, "key");
        btn.setClickingTogglesState (true);
        btn.onClick = [this, b]
        {
            const bool on = sendButtons[(size_t) b].getToggleState();
            if (strip.editLocked (ControlLocks::Routing)) { updateKeys(); return; }
            if (engine.blockedDestination (index, b) >= 0)
            {
                updateKeys();
                DeskEvents::showToast ("Routing protected. Change Never send to in the strip menu.");
                return;
            }
            strip.setSend (b, on);
            updateKeys();
            forOtherSelected ([b, on] (StripView& o) { if (! o.sendButtons[(size_t) b].isEnabled()) return; o.sendButtons[(size_t) b].setToggleState (on, juce::sendNotification); });
        };
        btn.onSecondary = [this, b] { openSendPanel (b); };
        addChildComponent (btn);

        auto& knob = sendKnobs[(size_t) b];
        setupKnob (knob, -60.0, 12.0, -12.0, 0.0);
        knob.customRangeHint = "-60 .. +12 dB";
        knob.textFromValueFunction = [] (double v) { return dbText (v) + " dB"; };
        knob.valueFromTextFunction = [] (const juce::String& s)
        {
            return s.trim().startsWithIgnoreCase ("-inf") ? -60.0 : s.trim().trimCharactersAtStart ("+ ").getDoubleValue();
        };
        knob.onValueChange = [this, b]
        {
            if (! sendKnobs[(size_t) b].isEnabled()) { updateKeys(); return; }
            const double v = sendKnobs[(size_t) b].getValue();
            strip.sendDb[b].store ((float) v);
            sendKnobs[(size_t) b].setTooltip ("Send level " + dbText (v) + " dB. Right-click to type a value, double-click for 0 dB.");
            forOtherSelected ([b, v] (StripView& o) { if (o.sendKnobs[(size_t) b].isEnabled()) o.sendKnobs[(size_t) b].setValue (v, juce::sendNotificationSync); });
        };
        addChildComponent (knob);
    }

    makeLamp (padButton, "key");
    padButton.setTooltip ("Voice pad for tone, echo, pan, colour, space and 3D 7.1 binaural. Right-click to hide.");
    padButton.onClick = [this] { openVoicePad(); };
    VisibilityMenu::attachProcessorMenu (padButton, *this, allStrips, "strip", "Voice pad", ProcessorVisibility::pad,
                                         [this] { resetVoicePad (*this, strip.pad, [this] { refreshFromStrip(); }); });
    addAndMakeVisible (padButton);

    makeLamp (muteButton, "mutekey");
    muteButton.setClickingTogglesState (true);
    muteButton.onClick = [this]
    {
        strip.mute.store (muteButton.getToggleState());
        forLinked ([on = muteButton.getToggleState()] (StripView& o) { if (! o.muteButton.isEnabled()) return; o.muteButton.setToggleState (on, juce::sendNotification); });
    };
    muteButton.addMouseListener (this, false);   // drag across strips
    addAndMakeVisible (muteButton);

    makeLamp (soloButton, "solokey");
    soloButton.setClickingTogglesState (true);
    soloButton.onClick = [this]
    {
        strip.solo.store (soloButton.getToggleState());
        forOtherSelected ([on = soloButton.getToggleState()] (StripView& o) { if (! o.soloButton.isEnabled()) return; o.soloButton.setToggleState (on, juce::sendNotification); });
    };
    soloButton.addMouseListener (this, false);
    addAndMakeVisible (soloButton);

    makeLamp (safeButton, "key");
    safeButton.setClickingTogglesState (true);
    safeButton.setTooltip ("Solo-safe: while anything is soloed, this strip keeps playing on the monitor bus.");
    safeButton.onClick = [this]
    {
        strip.setSoloSafe (safeButton.getToggleState());
        forOtherSelected ([on = safeButton.getToggleState()] (StripView& o) { if (! o.safeButton.isEnabled()) return; o.safeButton.setToggleState (on, juce::sendNotification); });
    };
    safeButton.addMouseListener (this, false);
    addAndMakeVisible (safeButton);

    faderSection.fader.onValueChange = [this]
    {
        if (! faderSection.fader.isEnabled()) { refreshFromStrip(); return; }
        const float before = strip.faderDb.load();
        strip.faderDb.store ((float) faderSection.fader.getValue());
        forLinked ([d = strip.faderDb.load() - before] (StripView& o)
        {
            auto& f = o.faderSection.fader;
            if (! f.isEnabled()) return;
            f.setValue (juce::jlimit (f.getMinimum(), f.getMaximum(), f.getValue() + d), juce::sendNotificationSync);
        });
    };
    addAndMakeVisible (faderSection);

    tape.onRename = [this] (const juce::String& text)
    {
        const auto defName = isReservedVirtualStrip (index) ? juce::String ("Virtual Cable")
                                                            : "Input " + juce::String (engine.getStripNumber (index));
        strip.name = text == defName ? juce::String() : text;
        refreshFromStrip();
        if (isFolded() && onLayoutChanged)
            onLayoutChanged();
        Session::save (engine);
    };
    tape.onContextMenu = [this] { showStripMenu(); };
    tape.onIconDoubleClick = [this] { showIconBrowser(); };
    addAndMakeVisible (tape);
    tape.addMouseListener (this, true);   // clicking the name plate selects the strip; dragging it sideways moves the strip

    refreshFromStrip();
}

StripView::~StripView()
{
    allStrips[(size_t) index] = nullptr;
}

//==============================================================================
// Selection and linked edits

void StripView::setSelected (bool b)
{
    if (selected != b)
    {
        selected = b;
        repaint();
    }
}

void StripView::clearSelection()
{
    for (auto* v : allStrips)
        if (v != nullptr)
            v->setSelected (false);
}

void StripView::select (const juce::ModifierKeys& mods)
{
    if (mods.isShiftDown() && selectAnchor >= 0)
    {
        // By position on the desk, since strips can be reordered.
        auto* anchor = allStrips[(size_t) selectAnchor];
        const int ax = anchor != nullptr ? anchor->getX() : getX();
        const int lo = juce::jmin (ax, getX()), hi = juce::jmax (ax, getX());
        for (auto* v : allStrips)
            if (v != nullptr)
                v->setSelected (v->isVisible() && v->getX() >= lo && v->getX() <= hi);
        return;
    }
    selectAnchor = index;
    if (mods.isCommandDown())
    {
        setSelected (! selected);
        return;
    }
    // A plain click selects only this strip; clicking the only selected strip deselects it.
    int count = 0;
    for (auto* v : allStrips)
        count += (v != nullptr && v->selected) ? 1 : 0;
    const bool only = selected && count == 1;
    for (auto* v : allStrips)
        if (v != nullptr)
            v->setSelected (v == this && ! only);
}

void StripView::forOtherSelected (const std::function<void (StripView&)>& fn)
{
    if (! selected || linking)
        return;
    const juce::ScopedValueSetter<bool> guard (linking, true);
    for (auto* v : allStrips)
        if (v != nullptr && v != this && v->selected && v->isVisible() && ! v->strip.locked.load())
            fn (*v);
}

void StripView::forLinked (const std::function<void (StripView&)>& fn)
{
    if (linking)
        return;
    const juce::ScopedValueSetter<bool> guard (linking, true);
    const int group = strip.linkGroup.load();
    for (auto* v : allStrips)
        if (v != nullptr && v != this && v->isVisible() && ! v->strip.locked.load()
            && ((selected && v->selected) || (group > 0 && v->strip.linkGroup.load() == group)))
            fn (*v);
}

void StripView::showSyncDelayDialog()
{
    if (strip.editLocked (ControlLocks::Processing)) return;
    const auto anchorRect = ! latencyArea.isEmpty() ? localAreaToGlobal (latencyArea) : menuButton.getScreenBounds();
    juce::Component::SafePointer<StripView> safe (this);
    showCustomValuePopup (
        this, anchorRect,
        displayName() + " sync delay",
        juce::String (strip.syncDelayMs.load(), 1) + " ms",
        "0 .. " + juce::String ((int) ChannelStrip::maxSyncDelayMs) + " ms",
        [safe] (const juce::String& txt)
        {
            if (safe == nullptr)
                return;
            const float ms = juce::jlimit (0.0f, ChannelStrip::maxSyncDelayMs, txt.trim().getFloatValue());
            safe->strip.syncDelayMs.store (ms);
            Session::save (safe->engine);
        },
        [safe]
        {
            if (safe == nullptr)
                return;
            safe->strip.syncDelayMs.store (0.0f);
            Session::save (safe->engine);
        });
}

int StripView::sectionAt (juce::Point<int> p) const
{
    if (inputLegend.expanded (0, 2).contains (p))   return SecTrim;
    if (processLegend.expanded (0, 2).contains (p)) return SecProcessing;
    if (insertsLegend.expanded (0, 2).contains (p)) return SecInserts;
    if (sendsLegend.expanded (0, 2).contains (p))   return SecSends;
    return 0;
}

void StripView::setCollapsedMask (int mask, bool notify)
{
    mask &= maskBits;
    if (collapsedMask == mask)
        return;

    collapsedMask = mask;
    strip.viewMask = mask;   // saved with the session (autosave notices the change)
    AppSettings::get().setStripCollapsedMask (index, collapsedMask);
    updateKeys();
    if (getHeight() > 0)
        resized();
    repaint();
    if (notify && onLayoutChanged)
        onLayoutChanged();
}

void StripView::toggleSection (SectionBit s, bool allStripsFlag)
{
    const bool collapse = ! isSectionCollapsed (s);
    DeskEvents::LayoutSnapshot before;
    auto apply = [s, collapse, &before] (StripView& v, bool notify)
    {
        before.add (v);
        const int next = collapse ? (v.collapsedMask | (int) s) : (v.collapsedMask & ~(int) s);
        v.setCollapsedMask (next, notify);
    };

    if (allStripsFlag)
    {
        for (auto* v : allStrips)
            if (v != nullptr && v != this)
                apply (*v, false);
    }
    else
    {
        forOtherSelected ([&apply] (StripView& o) { apply (o, false); });
    }
    apply (*this, true);
    before.slide();
}

int StripView::foldedWidth (MixerEngine& eng)
{
    int w = foldedWidth();
    for (int s = 0; s < kNumStrips; ++s)
    {
        const auto& st = eng.getStrip (s);
        if (st.active.load() && (Theme::isDeskFolded() || (st.viewMask >= 0 && (st.viewMask & foldedBit) != 0)))
            w = juce::jmax (w, TapeLabel::requiredWidth (eng.getStripName (s), st.icon));
    }
    return juce::jmin (w, maxWidth());
}

int StripView::requiredBayTop() const
{
    if (isFolded())
    {
        constexpr int pad = 4, legendH = 15, divH = 9;
        const int sendH = 20;
        const int knobD = 24;
        const int nSends = engine.getNumActiveBuses();
        const int trimH = trimSectionHeight (juce::jmax (1, getWidth() - 8), knobD);
        int topH = pad + 16 + 2 + 22 + 3 + trimH + divH;
        if (! isHidden (HideSends) && nSends > 0)
            topH += legendH + 2 + nSends * sendH + divH;
        return topH;
    }
    constexpr int legendH = 15, gap = 3, divH = 9;
    const int keyH = 19;
    const int sendH = 20;
    const int knobD = 26;
    const int nSends = engine.getNumActiveBuses();
    const int visRows = juce::jlimit (1, kNumSlots, inserts.getVisibleRowCount());

    int topH = 5;
    topH += 16 + 2 + 22;
    if (! isSectionCollapsed (SecTrim))
        topH += gap + trimSectionHeight (juce::jmax (1, getWidth() - 10), knobD) + gap + keyH;
    topH += divH;

    const int rows = (ProcessorVisibility::stripKeyCount (collapsedMask) + 1) / 2;
    if (! isHidden (HideProcessing) && rows > 0)
        topH += legendH + (isSectionCollapsed (SecProcessing) ? 0 : rows * (keyH + 2)) + divH;
    if (! isHidden (HideInserts))
        topH += legendH + (isSectionCollapsed (SecInserts) ? 0 : (2 + InsertRack::heightForRows (visRows))) + divH;
    if (! isHidden (HideSends))
        topH += legendH + (isSectionCollapsed (SecSends) ? 0 : (2 + nSends * sendH));
    topH += (showPadButton() ? 5 + keyH : 0) + 11;   // Voice pad + fader-bay divider
    return topH;
}

juce::String StripView::getTooltip()
{
    return latencyArea.contains (getMouseXYRelative()) ? LatencyDetails::stripTip (strip, engine.getSampleRate())
                                                      : juce::String();
}

void StripView::mouseMove (const juce::MouseEvent& e)
{
    const int s = e.eventComponent == this && ! isFolded() ? sectionAt (e.getPosition()) : 0;
    if (s != hoveredSection)
    {
        hoveredSection = s;
        setMouseCursor (s != 0 ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
        repaint();
    }
}

void StripView::mouseExit (const juce::MouseEvent&)
{
    if (DeskEvents::hoverStrip == index && ! isMouseOver (true))
        DeskEvents::setHover (-1, -1);
    if (hoveredSection != 0)
    {
        hoveredSection = 0;
        setMouseCursor (juce::MouseCursor::NormalCursor);
        repaint();
    }
}

void StripView::mouseDown (const juce::MouseEvent& e)
{
    if (e.eventComponent == this && ! e.mods.isPopupMenu())
    {
        if (clipShown && clipArea.contains (e.getPosition()))
        {
            strip.inputClipped.store (false);
            return;
        }
    }

    if (e.eventComponent == this && e.mods.isPopupMenu())
    {
        if (! isSectionCollapsed (SecTrim))
        {
            if (gainLabel.contains (e.getPosition())) { if (gainKnob.isEnabled()) gainKnob.showCustomValueEditor(); return; }
            if (hpfLabel.contains  (e.getPosition())) { if (hpfKnob.isEnabled()) hpfKnob.showCustomValueEditor();  return; }
            if (lpfLabel.contains  (e.getPosition())) { if (lpfKnob.isEnabled()) lpfKnob.showCustomValueEditor();  return; }
            if (panLabel.contains  (e.getPosition())) { if (panKnob.isEnabled()) panKnob.showMenu();  return; }
        }
        if (latencyArea.contains (e.getPosition()))
        {
            showSyncDelayDialog();
            return;
        }
        if (const int sec = isFolded() ? 0 : sectionAt (e.getPosition()); sec != 0)
        {
            showSectionMenu ((SectionBit) sec);
            return;
        }
        if (abArea.contains (e.getPosition()) && ! strip.editLocked (ControlLocks::Processing))
        {
            juce::PopupMenu ab;
            ab.addItem ("Copy " + juce::String (strip.processingIsB ? "B to A" : "A to B"), strip.processingOther != nullptr, false, [this]
            {
                strip.processingOther.reset();   // the next swap starts the other side as a copy of this one
                swapProcessingAB();
            });
            ab.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (localAreaToGlobal (abArea)));
            return;
        }
        showStripMenu();
        return;
    }

    if (e.eventComponent == this && ! e.mods.isPopupMenu() && ! isSectionCollapsed (SecTrim)
        && panLabel.contains (e.getPosition()))
    {
        if (panKnob.isEnabled()) panKnob.showSliders();
        return;
    }
    if (e.eventComponent == this && latencyArea.contains (e.getPosition()))
    {
        showLatencyBreakdown();
        return;
    }
    if (e.eventComponent == this && abArea.contains (e.getPosition()) && ! strip.editLocked (ControlLocks::Processing))
    {
        swapProcessingAB();
        return;
    }

    if (e.eventComponent == this)
    {
        if (const int sec = sectionAt (e.getPosition()); sec != 0)
        {
            toggleSection ((SectionBit) sec, e.mods.isAltDown());
            return;
        }
    }

    for (int k = 0; k < 3; ++k)
        if (e.eventComponent == &paintKey (k) && paintKey (k).isEnabled())
        {
            paintKind = k;
            paintValue = ! paintKey (k).getToggleState();
            painting = false;
            lastPaintAt = e.getScreenPosition();
            return;
        }
    paintKind = -1;
    if (! e.mods.isPopupMenu() && (e.eventComponent == this || e.eventComponent == &tape || tape.isParentOf (e.eventComponent)))
        select (e.mods);
}

void StripView::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (e.eventComponent == this && ! e.mods.isPopupMenu() && ! isSectionCollapsed (SecTrim))
    {
        if (gainLabel.contains (e.getPosition())) { if (gainKnob.isEnabled()) gainKnob.showCustomValueEditor(); return; }
        if (hpfLabel.contains  (e.getPosition())) { if (hpfKnob.isEnabled()) hpfKnob.showCustomValueEditor();  return; }
        if (lpfLabel.contains  (e.getPosition())) { if (lpfKnob.isEnabled()) lpfKnob.showCustomValueEditor();  return; }
        if (panLabel.contains  (e.getPosition())) { if (panKnob.isEnabled()) panKnob.showValueEditor();  return; }
    }
}

void StripView::mouseDrag (const juce::MouseEvent& e)
{
    // Dragging the name plate sideways moves this strip; it takes the place of the strip under the cursor.
    const bool onTape = e.eventComponent == &tape || tape.isParentOf (e.eventComponent);
    if (! reordering && paintKind < 0 && onTape && index < kNumUserStrips && e.mods.isLeftButtonDown()
        && std::abs (e.getDistanceFromDragStartX()) > 6)
    {
        reordering = true;
        DeskEvents::setHover (-1, -1);   // the lifted look takes over
        dragGrabX = e.getEventRelativeTo (this).getMouseDownX();
        getProperties().set ("dragging", true);   // the console leaves its x to the mouse
        toFront (false);
        tape.setMouseCursor (juce::MouseCursor::DraggingHandCursor);
        repaint();
    }
    if (reordering)
    {
        // The lifted strip follows the mouse; when its middle passes over another strip's resting
        // place they swap, and the others slide aside (ConsoleContent::place animates them).
        if (auto* parent = getParentComponent())
        {
            const int left = parent->getLocalPoint (nullptr, e.getScreenPosition()).x - dragGrabX;
            setTopLeftPosition (juce::jlimit (0, juce::jmax (0, parent->getWidth() - getWidth()), left), getY());

            // Over a bus: letting go there routes this strip to it (or stops it).
            int over = -1;
            for (auto* c : parent->getChildren())
                if (auto* b = dynamic_cast<BusView*> (c); b != nullptr && b->isVisible() && b->getScreenBounds().contains (e.getScreenPosition()))
                    over = b->getIndex();
            DeskEvents::setDropBus (over);
            if (over >= 0)
                return;
        }
        const int mid = getScreenBounds().getCentreX();
        for (int s = 0; s < kNumUserStrips; ++s)
            if (auto* v = allStrips[(size_t) s]; v != nullptr && v != this && v->isVisible())
            {
                const auto rest = v->getParentComponent()->localAreaToGlobal (
                    juce::Desktop::getInstance().getAnimator().getComponentDestination (v));
                if (rest.getHorizontalRange().contains (mid))
                {
                    engine.moveStrip (index, s);
                    if (onLayoutChanged)
                        onLayoutChanged();   // relayout, and default names renumber by position
                    break;
                }
            }
        return;
    }

    if (paintKind < 0)
        return;
    const auto at = e.getScreenPosition();
    auto& origin = paintKey (paintKind);
    if (! painting && ! origin.getScreenBounds().contains (at))
    {
        painting = true;   // left the key: from now on it is a drag across strips
        origin.setToggleState (paintValue, juce::sendNotification);
    }
    if (painting)
    {
        // Every key along the path since the last event: a fast drag skips over keys.
        const juce::Line<int> path (lastPaintAt, at);
        for (auto* v : allStrips)
            if (v != nullptr && v->isVisible())
            {
                auto& key = v->paintKey (paintKind);
                if (key.isEnabled() && key.getToggleState() != paintValue && key.getScreenBounds().intersects (path))
                    key.setToggleState (paintValue, juce::sendNotification);
            }
    }
    lastPaintAt = at;
}

void StripView::mouseUp (const juce::MouseEvent&)
{
    if (reordering)
    {
        reordering = false;
        getProperties().remove ("dragging");
        setPlateCursor();
        if (const int b = DeskEvents::dropBus; b >= 0)
        {
            DeskEvents::setDropBus (-1);
            if (strip.editLocked (ControlLocks::Routing))
            {
                DeskEvents::showToast ("Sends locked. Open Control locks in the strip menu.");
                if (onLayoutChanged) onLayoutChanged();
                return;
            }
            if (const int blocked = engine.blockedDestination (index, b); blocked >= 0)
            {
                DeskEvents::showToast ("Routing protected. This send would reach " + engine.getBusName (blocked) + ".");
                if (onLayoutChanged) onLayoutChanged();
                repaint();
                return;
            }
            const bool on = ! strip.busOn[b].load();
            strip.setSend (b, on);
            engine.externalChanges.fetch_add (1);
            refreshFromStrip();
            juce::Component::SafePointer<StripView> safe (this);
            DeskEvents::showToast (displayName() + (on ? " now goes to " : " no longer goes to ") + engine.getBusName (b), [safe, b, on]
            {
                if (safe == nullptr)
                    return;
                safe->strip.setSend (b, ! on);
                safe->engine.externalChanges.fetch_add (1);
                safe->refreshFromStrip();
                Session::save (safe->engine);
            });
        }
        if (onLayoutChanged)
            onLayoutChanged();   // drops into its place with a slide
        repaint();
        Session::save (engine);
    }
    // Released back on the first key: its own click toggled it again, so set it back.
    if (paintKind >= 0 && painting && paintKey (paintKind).getToggleState() != paintValue)
        paintKey (paintKind).setToggleState (paintValue, juce::sendNotification);
    paintKind = -1;
    painting = false;
}

void StripView::paintOverChildren (juce::Graphics& g)
{
    if (reordering)
    {
        // Lifted while dragged: an accent outline and a light veil.
        g.setColour (Theme::p().accent.withAlpha (0.10f));
        g.fillRoundedRectangle (getLocalBounds().toFloat(), 6.0f);
        g.setColour (Theme::p().accent);
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (1.0f), 6.0f, 2.5f);
        return;
    }
    if (selected)
    {
        g.setColour (Theme::p().accent);
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (1.0f), 6.0f, 2.0f);
    }
}

void StripView::copyStrip()
{
    stripClipboard = Session::copyStrip (engine, index);
}

void StripView::pasteStrip()
{
    if (stripClipboard == nullptr || strip.editLocked (ControlLocks::stripMask & ~ControlLocks::Device))
        return;
    std::vector<StripView*> targets { this };
    forOtherSelected ([&targets] (StripView& o) { if (! o.strip.controls.has (ControlLocks::stripMask & ~ControlLocks::Device)) targets.push_back (&o); });
    juce::Array<int> indices;
    for (auto* v : targets)
        indices.add (v->index);
    if (onPasteStep)
        onPasteStep (indices, false);
    for (auto* v : targets)
    {
        v->inserts.closeAllEditors();   // their plugins are about to be replaced
        Session::pasteStrip (*stripClipboard, engine, v->index);
        v->refreshFromStrip();
    }
    if (onPasteStep)
        onPasteStep (indices, true);
    Session::save (engine);
}

juce::String StripView::displayName() const
{
    return engine.getStripName (index);
}

void StripView::refreshFromStrip()
{
    if (strip.viewMask >= 0)
        setCollapsedMask (strip.viewMask, true);   // a paste, loaded session or rig may carry another view

    setPlateCursor();
    const auto name = displayName();
    tape.setText (name);
    tape.setTapeColour (strip.colour);
    tape.setIcon (strip.icon);
    const juce::String hint = index < kNumUserStrips ? "Drag sideways to move the strip. Double-click to rename."
                                                     : "Double-click to rename.";
    const bool isLocked = strip.locked.load();
    tape.setTooltip ((isLocked ? juce::String ("Locked: unlock it from the strip menu.\n\n") : juce::String())
                     + (strip.note.isNotEmpty() ? strip.note + "\n\n" + hint : hint));
    setTitle (name + " strip" + (isLocked ? " (locked)" : ""));
    // Locked: every control but the name plate and the menu dots is greyed and ignores the mouse.
    for (auto* c : getChildren())
        if (c != &tape && c != &menuButton)
            c->setEnabled (! isLocked);
    const bool partial = strip.controls.mask.load() != 0;
    menuButton.setToggleState (isLocked || partial, juce::dontSendNotification);
    menuButton.setTitle (name + ((partial || isLocked) ? " options, controls locked" : " options"));
    menuButton.setTooltip (isLocked ? "Unlock this strip in its menu." : partial ? "Open Control locks to unlock individual controls."
                          : "Control locks, rename, presets, copy and paste, remove.");
    sourceButton.setEnabled (! strip.editLocked (ControlLocks::Device));
    gainKnob.setEnabled (! strip.editLocked (ControlLocks::Gain));
    faderSection.fader.setEnabled (! strip.editLocked (ControlLocks::Fader));
    muteButton.setEnabled (! strip.editLocked (ControlLocks::Mute));
    soloButton.setEnabled (! strip.editLocked (ControlLocks::Solo));
    safeButton.setEnabled (! strip.editLocked (ControlLocks::Solo));
    const bool fxEditable = ! strip.editLocked (ControlLocks::Processing);
    hpfKnob.setEnabled (fxEditable);
    lpfKnob.setEnabled (fxEditable);
    panKnob.setEnabled (fxEditable);
    monoButton.setEnabled (fxEditable);
    invertButton.setEnabled (fxEditable);
    for (auto& key : processKeys) key.setEnabled (fxEditable);
    inserts.setEnabled (fxEditable);
    padButton.setEnabled (fxEditable);
    for (auto& button : sendButtons) button.setEnabled (! strip.editLocked (ControlLocks::Routing));

    gainKnob.setTitle (name + " gain");
    gainKnob.setValue (strip.gainDb.load(), juce::dontSendNotification);
    hpfKnob.setTitle (name + " high-pass filter");
    hpfKnob.setValue (strip.fx.hpfOn.load() ? strip.fx.hpfHz.load() : 20.0, juce::dontSendNotification);
    hpfKnob.getProperties().set ("off", ! strip.fx.hpfOn.load());
    lpfKnob.setTitle (name + " low-pass filter");
    lpfKnob.setValue (strip.fx.lpfOn.load() ? strip.fx.lpfHz.load() : 20000.0, juce::dontSendNotification);
    lpfKnob.getProperties().set ("off", ! strip.fx.lpfOn.load());
    panKnob.setTitle (name + " pan");
    panKnob.setState (strip.panMode.load(), strip.panLaw.load(),
                      strip.pad.modeX[VoicePadParams::Pan].load() * 100.0,
                      strip.panL.load() * 100.0, strip.panR.load() * 100.0);

    invertButton.setToggleState (strip.invertPolarity.load(), juce::dontSendNotification);
    monoButton.setToggleState (strip.mono.load(), juce::dontSendNotification);

    faderSection.fader.setTitle (name + " fader");
    faderSection.fader.setValue (strip.faderDb.load(), juce::dontSendNotification);
    faderSection.meter.setTitle (name + " meter");
    padButton.setTitle (name + " voice pad");

    muteButton.setTitle ("Mute " + name);
    muteButton.setTooltip ("Mute " + name + " on every bus.");
    soloButton.setTitle ("Solo " + name);
    soloButton.setTooltip ("Listen to " + name + " alone on the monitor bus. Other buses (stream, calls) are not affected.");
    safeButton.setTitle ("Solo-safe " + name);

    updateKeys();
    inserts.refresh();
    updateSourceButton();
    repaint();
}

void StripView::refreshDevice()
{
    updateSourceButton();
}

void StripView::tick()
{
    if (! reordering && isMouseOver (true) && ! juce::ModifierKeys::getCurrentModifiers().isAnyMouseButtonDown())
        DeskEvents::setHover (index, -1, this);
    faderSection.tick();
    inserts.tick();

    if (const bool clip = strip.inputClipped.load(); clip != clipShown)
    {
        clipShown = clip;
        repaint (clipArea);
    }

    bool padActive = false;
    for (int m = 0; m < VoicePadParams::numModes && ! padActive; ++m)
        padActive = strip.pad.isModeActive (m);
    if (padActive != padButton.getToggleState())
    {
        padButton.setToggleState (padActive, juce::dontSendNotification);
        padButton.setTitle (displayName() + " voice pad" + (padActive ? ", active" : ""));
    }

    if (! panKnob.isDraggingAny())
    {
        const int pMode = strip.panMode.load();
        const int pLaw = strip.panLaw.load();
        const double balPct = std::round (strip.pad.modeX[VoicePadParams::Pan].load() * 100.0);
        const double lPct = std::round (strip.panL.load() * 100.0);
        const double rPct = std::round (strip.panR.load() * 100.0);
        if (pMode != panKnob.getMode() || pLaw != panKnob.getLaw()
            || std::abs (balPct - panKnob.getBalance()) >= 0.5
            || std::abs (lPct - panKnob.getLeft()) >= 0.5
            || std::abs (rPct - panKnob.getRight()) >= 0.5)
        {
            panKnob.setState (pMode, pLaw, balPct, lPct, rPct);
            repaint (panLabel);
        }
    }

    const double sr = engine.getSampleRate();
    const char* prefix = strip.echoBus.load() < 0 ? "LATENCY "
                       : strip.echoStatus.load() >= 0 ? "AEC  " : strip.echoStatus.load() == ChannelStrip::Waiting ? "AEC...  " : "AEC PAUSED  ";
    const auto text = prefix + juce::String (sr > 0.0 ? 1000.0 * strip.latencySamples.load() / sr : 0.0, 1) + " ms";
    if (text != latencyText)
    {
        latencyText = text;
        repaint (latencyArea);
    }
}

//==============================================================================
// Keys, panels, strip menu

void StripView::updateKeys()
{
    const auto name = displayName();
    muteButton.setToggleState (strip.mute.load(), juce::dontSendNotification);
    soloButton.setToggleState (strip.solo.load(), juce::dontSendNotification);
    safeButton.setToggleState (strip.soloSafe.load(), juce::dontSendNotification);

    bool padActive = false;
    for (int m = 0; m < VoicePadParams::numModes && ! padActive; ++m)
        padActive = strip.pad.isModeActive (m);
    padButton.setToggleState (padActive, juce::dontSendNotification);
    padButton.setTitle (name + " voice pad" + (padActive ? ", active" : ""));

    for (int k = 0; k < (int) processKeys.size(); ++k)
    {
        const auto proc = (Processor) k;
        const bool on = processorOn (strip.fx, proc).load() || (proc == Processor::Denoise && strip.fx.anyCleanup());
        auto& key = processKeys[(size_t) k];
        key.setToggleState (on, juce::dontSendNotification);
        key.setTitle (processorName (proc) + (on ? ", on" : ", off"));
        key.setTooltip (processorName (proc) + (on ? " (on)" : " (off)") + ". Click for settings, right-click to hide, Space to switch on or off.");
    }

    for (int b = 0; b < kNumBuses; ++b)
    {
        auto& btn = sendButtons[(size_t) b];
        auto& knob = sendKnobs[(size_t) b];
        const bool busActive = engine.getBus (b).active.load();
        const int blocked = engine.blockedDestination (index, b);
        const bool on = blocked < 0 && strip.busOn[b].load();
        const bool pre = strip.sendPre[b].load();

        // The bus's own name is shown, so a renamed bus reads correctly here.
        const auto busName = engine.getBusName (b);
        btn.setButtonText (blocked >= 0 ? engine.getBusId (b) + (blocked == b ? " LOCK" : " HELD")
                                       : busName + (pre ? " P" : ""));
        btn.setToggleState (on, juce::dontSendNotification);
        btn.setTitle ("Send " + name + " to " + busName);
        btn.setTooltip (blocked >= 0 ? "This send would reach " + engine.getBusName (blocked)
                                       + ". Change Never send to in the strip menu."
                        : "Send " + name + " to " + busName + ". Right-click (or M) for level and pre-fader."
                        + (pre ? " Pre-fader." : ""));
        const bool showSend = busActive && ! isSectionCollapsed (SecSends);
        btn.setVisible (showSend);

        knob.setValue (strip.sendDb[b].load(), juce::dontSendNotification);
        knob.setEnabled (blocked < 0 && ! strip.editLocked (ControlLocks::Routing));
        knob.setTitle ("Send level " + name + " to " + busName);
        knob.setTooltip ("Send level " + dbText (strip.sendDb[b].load()) + " dB. Double-click or Home for 0 dB.");
        knob.getProperties().set ("off", ! on);
        knob.setVisible (showSend);
        knob.repaint();
    }
}

void StripView::applyPreset (const juce::String& name)
{
    if (name.isEmpty() || engine.findStripPreset (name) == nullptr)
        return;

    selectedPreset = name;
    // The preset replaces the insert chain: close the plugin windows first, or they would
    // keep pointing at plugins that are about to be deleted.
    inserts.closeAllEditors();
    const int missing = engine.applyStripPreset (name, index);
    refreshFromStrip();
    Session::save (engine);

    if (missing > 0)
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Preset applied",
            "Preset \"" + name + "\" was applied, but " + juce::String (missing)
            + (missing == 1 ? " plugin" : " plugins")
            + " could not be found and were skipped. The rest of the settings were applied.");
}

void StripView::deletePreset (const juce::String& name)
{
    if (name.isEmpty() || engine.findStripPreset (name) == nullptr)
        return;
    if (engine.deleteStripPreset (name))
    {
        if (selectedPreset == name)
            selectedPreset.clear();
        Session::save (engine);
    }
}

void StripView::showSavePresetDialog()
{
    auto* w = new juce::AlertWindow ("Save strip preset",
                                     "Saves this strip's sound (gain, fader, processing, inserts, sends, "
                                     "VoicePad) under a name. It never saves the name, source or mute state, "
                                     "so you can recall it on any strip.",
                                     juce::MessageBoxIconType::NoIcon, this);
    w->addTextEditor ("name", selectedPreset.isNotEmpty() ? selectedPreset : displayName() + " preset", "Preset name");
    w->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));

    juce::Component::SafePointer<StripView> safe (this);
    w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w] (int result)
    {
        if (safe == nullptr || result != 1)
            return;
        const auto name = w->getTextEditorContents ("name").trim();
        if (name.isEmpty())
            return;
        if (safe->engine.saveStripPreset (name, safe->index))
        {
            safe->selectedPreset = name;
            Session::save (safe->engine);
        }
    }), true);
}

juce::Component* StripView::popupParent()
{
    return getTopLevelComponent();
}

void StripView::openProcessorPanel (int k)
{
    auto panel = std::make_unique<ProcessorPanel> (engine, strip.fx, (Processor) k, index);
    juce::Component::SafePointer<StripView> safe (this);
    panel->onChange = [safe] { if (safe != nullptr) safe->refreshFromStrip(); };   // HPF/LPF knobs too

    auto& key = processKeys[(size_t) k];
    auto* top = popupParent();
    juce::CallOutBox::launchAsynchronously (std::move (panel), top->getLocalArea (&key, key.getLocalBounds()), top);
}

void StripView::openSendPanel (int b)
{
    if (strip.editLocked (ControlLocks::Routing)) return;
    if (engine.blockedDestination (index, b) >= 0)
    {
        DeskEvents::showToast ("Routing protected. Change Never send to in the strip menu.");
        return;
    }
    auto panel = std::make_unique<SendPanel> (engine, index, b);
    juce::Component::SafePointer<StripView> safe (this);
    panel->onChange = [safe] { if (safe != nullptr) safe->updateKeys(); };

    auto& key = sendButtons[(size_t) b];
    auto* top = popupParent();
    juce::CallOutBox::launchAsynchronously (std::move (panel), top->getLocalArea (&key, key.getLocalBounds()), top);
}

// What the LATENCY readout is made of. Read-only list; the parts are the same ones the strip adds up.
void StripView::showLatencyBreakdown()
{
    const double sr = engine.getSampleRate();
    if (sr <= 0.0)
        return;

    const auto ms = [sr] (int samples) { return juce::String (1000.0 * samples / sr, 1) + " ms"; };
    juce::PopupMenu menu;
    menu.addSectionHeader ("Latency: " + displayName());
    if (strip.echoBus.load() >= 0)
        menu.addItem (-1, "Echo cancellation. " + echoStatusText (strip), false);
    for (const auto& part : LatencyDetails::parts (strip.fx, strip.inserts, strip.fx.limiterOn.load(), sr, &strip))
        menu.addItem (-1, part, false);
    menu.addItem (-1, "Strip total: " + ms (strip.latencySamples.load()), false);

    strip.forEachExternalSource ([&] (ExternalSource& src, const juce::String& exe)
    {
        menu.addItem (-1, (exe.isEmpty() ? juce::String ("Source") : exe) + " buffer target "
                          + ms ((int) src.bridge.getDelayFrames()) + ", fill "
                          + juce::String (src.bridge.getFillMs(), 1) + " ms", false);
    });
    for (int b : kBusOrder)
    {
        const auto& bus = engine.getBus (b);
        if (! bus.active.load() || ! strip.busOn[b].load() || engine.blockedDestination (index, b) >= 0) continue;
        const bool direct = strip.directMonitor.load() && bus.monitor.load();
        const int stripDelay = direct ? 0 : strip.latencySamples.load() + strip.alignDelay.load();
        const int busDelay = bus.processingDelaySamples (sr);
        menu.addItem (-1, engine.getBusName (b) + (direct ? " direct" : "") + " processing "
                          + ms (stripDelay + busDelay) + " (bus " + ms (busDelay) + ")", false);
    }

    if (const int align = strip.alignDelay.load(); align > 0)
        menu.addItem (-1, "Alignment and sync delay: " + ms (align), false);

    if (auto* dev = engine.getDeviceManager().getCurrentAudioDevice())
        menu.addItem (-1, "Main device: in " + ms (dev->getInputLatencyInSamples())
                          + ", out " + ms (dev->getOutputLatencyInSamples())
                          + ", buffer " + ms (dev->getCurrentBufferSizeSamples()), false);

    menu.addSeparator();
    menu.addItem ("Set sync delay...", ! strip.editLocked (ControlLocks::Processing), false, [this] { showSyncDelayDialog(); });
    menu.addItem (-1, strip.directMonitor.load() ? "Direct monitoring is on: the monitor bus skips the strip delay"
                                                 : "Direct monitoring (strip menu) lets the monitor bus skip the strip delay", false);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this)
                                                  .withTargetScreenArea (localAreaToGlobal (latencyArea)));
}

void StripView::showColourWheel()
{
    juce::Component::SafePointer<StripView> safe (this);
    showColourPickerPopup (tape, Theme::tapeColour (strip.colour), [safe] (juce::Colour picked)
    {
        if (safe == nullptr)
            return;
        const int packed = Theme::packCustomTapeColour (picked);
        safe->strip.colour = packed;
        safe->refreshFromStrip();
        safe->forOtherSelected ([packed] (StripView& o) { o.strip.colour = packed; o.refreshFromStrip(); });
        Session::save (safe->engine);
    });
}

void StripView::showIconBrowser()
{
    juce::Component::SafePointer<StripView> safe (this);
    showIconBrowserPopup (tape, strip.icon, [safe] (int i)
    {
        if (safe == nullptr)
            return;
        safe->strip.icon = i;
        safe->refreshFromStrip();
        safe->forOtherSelected ([i] (StripView& o) { o.strip.icon = i; o.refreshFromStrip(); });
        Session::save (safe->engine);
    });
}

juce::PopupMenu StripView::builtInMenu()
{
    return processorVisibilityMenu (false, collapsedMask, [this] (int bits, bool hide)
    {
        forOtherSelected ([=] (StripView& v)
        {
            v.setCollapsedMask (ProcessorVisibility::setHidden (v.collapsedMask, bits, hide), false);
        });
        setCollapsedMask (ProcessorVisibility::setHidden (collapsedMask, bits, hide), false);
        if (onLayoutChanged) onLayoutChanged();
    });
}

void StripView::showStripMenu()
{
    juce::PopupMenu menu;
    if (DeskEvents::inspect)
        menu.addItem ("Why is this silent?", [id = index]
        {
            if (DeskEvents::inspect) DeskEvents::inspect (id, -1);
        });
    addControlLockMenu (menu, engine, strip.controls, true, [this]
    {
        if (strip.controls.has (ControlLocks::Processing)) inserts.closeAllEditors();
        refreshFromStrip();
    });
    const bool fxEditable = ! strip.editLocked (ControlLocks::Processing);
    const bool routeEditable = ! strip.editLocked (ControlLocks::Routing);
    const bool canPaste = ! strip.editLocked (ControlLocks::stripMask & ~ControlLocks::Device);
    if (Theme::isDeskFolded())
        menu.addItem ("Unfold the desk first (Ctrl+Shift+F)", false, false, nullptr);
    else
        menu.addItem (isFolded() ? "Unfold this strip" : "Fold this strip",
                      [this] { setCollapsedMask (collapsedMask ^ foldedBit); });
    menu.addSectionHeader ("Identity");
    menu.addItem ("Rename", [this] { tape.showInlineEditor(); });

    juce::PopupMenu colours;
    for (int c = 0; c < Theme::numTapeColours; ++c)
    {
        juce::PopupMenu::Item item (Theme::tapeColours[c].name);
        item.isTicked = (strip.colour == c);
        item.image = makeColourSwatchDrawable (Theme::tapeColour (c));
        item.action = [this, c]
        {
            strip.colour = c;
            refreshFromStrip();
            forOtherSelected ([c] (StripView& o) { o.strip.colour = c; o.refreshFromStrip(); });
            Session::save (engine);
        };
        colours.addItem (std::move (item));
    }
    colours.addSeparator();
    {
        const bool isCustom = Theme::isCustomTapeColour (strip.colour);
        juce::PopupMenu::Item customItem (isCustom
                                              ? ("Custom (#" + Theme::tapeColour (strip.colour).toDisplayString (false).toUpperCase() + ")...")
                                              : juce::String ("Custom colour..."));
        customItem.isTicked = isCustom;
        if (isCustom)
            customItem.image = makeColourSwatchDrawable (Theme::tapeColour (strip.colour));
        customItem.action = [this] { showColourWheel(); };
        colours.addItem (std::move (customItem));
    }
    {
        // Hover the row for the list; click it for the colour wheel.
        juce::PopupMenu::Item row ("Colour");
        row.subMenu = std::make_unique<juce::PopupMenu> (std::move (colours));
        row.image = makeColourSwatchDrawable (Theme::tapeColour (strip.colour));
        row.action = [this] { showColourWheel(); };
        menu.addItem (std::move (row));
    }

    juce::PopupMenu icons;
    icons.addItem ("Browse...", [this] { showIconBrowser(); });
    icons.addSeparator();
    for (int i = 0; i < StripIcons::count; ++i)
    {
        juce::PopupMenu::Item item (StripIcons::name (i));
        item.isTicked = (strip.icon == i);
        item.image = StripIcons::makeDrawable (i);
        item.action = [this, i]
        {
            strip.icon = i;
            refreshFromStrip();
            forOtherSelected ([i] (StripView& o) { o.strip.icon = i; o.refreshFromStrip(); });
            Session::save (engine);
        };
        icons.addItem (std::move (item));
    }
    {
        juce::PopupMenu::Item row ("Icon");
        row.subMenu = std::make_unique<juce::PopupMenu> (std::move (icons));
        row.image = StripIcons::makeDrawable (strip.icon);
        row.action = [this] { showIconBrowser(); };
        menu.addItem (std::move (row));
    }

    menu.addSeparator();
    menu.addSectionHeader ("Signal & Monitoring");
    menu.addItem ("Mono", fxEditable, strip.mono.load(), [this]
    {
        strip.mono.store (! strip.mono.load());
        refreshFromStrip();
    });
    menu.addItem ("Invert polarity", fxEditable, strip.invertPolarity.load(), [this]
    {
        strip.invertPolarity.store (! strip.invertPolarity.load());
        refreshFromStrip();
    });
    menu.addItem ("Solo-safe", ! strip.editLocked (ControlLocks::Solo), strip.isSoloSafe(), [this]
    {
        strip.setSoloSafe (! strip.isSoloSafe());
        refreshFromStrip();
    });
    const int speaker = strip.echoBus.load();
    juce::PopupMenu echoMenu;
    echoMenu.addSectionHeader ("Choose the bus playing through your speakers");
    echoMenu.addItem ("Off", true, speaker < 0, [this]
    {
        strip.echoBus.store (-1);
        Session::save (engine);
    });
    for (int b : engine.getBusDisplayOrder())
        if (engine.getBus (b).active.load() && ! engine.isVirtualBus (b))
            echoMenu.addItem (engine.getBusName (b), true, speaker == b, [this, b]
            {
                strip.echoBus.store (b);
                Session::save (engine);
                if (strip.busOn[b].load())
                    DeskEvents::showToast ("Remove the mic send to " + engine.getBusName (b) + " to start echo cancellation.");
            });
    if (speaker >= 0)
    {
        echoMenu.addSectionHeader ("Cancellation strength");
        for (int percent : { 50, 75, 100 })
            echoMenu.addItem (juce::String (percent) + "%", true, strip.echoStrength.load() == percent, [this, percent]
            {
                strip.echoStrength.store (percent);
                Session::save (engine);
            });
        echoMenu.addSeparator();
        echoMenu.addItem (-1, echoStatusText (strip), false);
    }
    menu.addSubMenu (speaker < 0 ? juce::String ("Acoustic echo cancellation")
                                 : "Acoustic echo cancellation (" + engine.getBusName (speaker) + ")", echoMenu, fxEditable);
    const int syncMs = juce::roundToInt (strip.syncDelayMs.load());
    menu.addItem (syncMs > 0 ? "Sync delay (" + juce::String (syncMs) + " ms)..." : juce::String ("Sync delay..."),
                  fxEditable, syncMs > 0, [this] { showSyncDelayDialog(); });
    menu.addItem ("Automix (share level with other automix mics)", fxEditable, strip.automix.load(), [this]
    {
        strip.automix.store (! strip.automix.load());
        Session::save (engine);
    });
    menu.addItem ("Direct monitoring (monitor bus hears the mic before processing)", routeEditable, strip.directMonitor.load(), [this]
    {
        strip.directMonitor.store (! strip.directMonitor.load());
        Session::save (engine);
    });

    juce::PopupMenu groups;
    for (int g = 0; g <= ChannelStrip::numLinkGroups; ++g)
        groups.addItem (g == 0 ? juce::String ("None") : "Group " + juce::String (g), true, strip.linkGroup.load() == g, [this, g]
        {
            strip.linkGroup.store (g);
            Session::save (engine);
        });
    menu.addSubMenu ("Link group (fader and mute move together)", groups);
    menu.addSeparator();
    menu.addSectionHeader ("Routing & Talkback");

    juce::PopupMenu protection;
    for (int b : engine.getBusDisplayOrder())
        if (engine.getBus (b).active.load())
            protection.addItem (engine.getBusName (b), true, strip.protects (b), [this, b]
            {
                engine.setRouteProtected (index, b, ! strip.protects (b));
                Session::save (engine);
            });
    menu.addSubMenu ("Never send to", protection, routeEditable);

    // Mix-minus: this strip is a caller; the chosen bus gets everyone but them.
    juce::PopupMenu minus;
    for (int b : engine.getBusDisplayOrder())
        if (engine.getBus (b).active.load())
            minus.addItem (engine.getBusName (b), [this, b]
            {
                if (! engine.applyMixMinus (b, index))
                {
                    DeskEvents::showToast ("Unlock the affected routes before applying mix-minus.");
                    return;
                }
                engine.externalChanges.fetch_add (1);   // every strip's send keys change
                Session::save (engine);
            });
    menu.addSubMenu ("Make a mix-minus for this caller on", minus, routeEditable);
    menu.addItem ("Talkback mic", routeEditable, engine.talkbackStrip.load() == index, [this]
    {
        engine.talkbackOn.store (false);
        engine.talkbackStrip.store (engine.talkbackStrip.load() == index ? -1 : index);
        engine.externalChanges.fetch_add (1);   // the header shows or hides Talk
        Session::save (engine);
    });
    menu.addItem ("Level history...", [this]
    {
        auto* top = popupParent();
        juce::CallOutBox::launchAsynchronously (std::make_unique<StripHistoryPanel> (strip, displayName()),
                                                top->getLocalArea (this, getLocalBounds()), top);
    });
    menu.addSeparator();
    menu.addSectionHeader ("Presets & Templates");

    // Strip presets live here now (no PRESET section on the strip): save the
    // current settings under a name, or recall / delete a saved one.
    juce::PopupMenu presets;
    presets.addItem ("Save preset...", [this] { showSavePresetDialog(); });
    const auto presetNames = engine.getStripPresetNames();
    if (! presetNames.isEmpty())
    {
        presets.addSeparator();
        for (const auto& name : presetNames)
            presets.addItem (name, canPaste, selectedPreset == name, [this, name] { applyPreset (name); });
        juce::PopupMenu del;
        for (const auto& name : presetNames)
            del.addItem (name, true, false, [this, name] { deletePreset (name); });
        presets.addSubMenu ("Delete preset", del);
    }
    menu.addSubMenu ("Strip presets", presets);

    // Factory presets: processing only (fader, sends, VoicePad and inserts stay), undo in the toast.
    juce::PopupMenu factory;
    for (const auto& fp : omx::factoryPresets())
        factory.addItem (juce::String (fp.name) + "  -  " + fp.description, fxEditable, false, [this, &fp]
        {
            std::shared_ptr<juce::XmlElement> before (Session::copyStrip (engine, index));
            engine.getStrip (index).loadProcessing (omx::makeFactoryPreset (fp));
            selectedPreset.clear();
            refreshFromStrip();
            Session::save (engine);
            juce::Component::SafePointer<StripView> safe (this);
            DeskEvents::showToast ("\"" + juce::String (fp.name) + "\" applied", [safe, before]
            {
                if (safe == nullptr || before == nullptr)
                    return;
                safe->inserts.closeAllEditors();
                Session::pasteStrip (*before, safe->engine, safe->index);
                safe->refreshFromStrip();
                Session::save (safe->engine);
            });
        });
    menu.addSubMenu ("Factory presets", factory);

    // Templates: the whole strip (plugins and sends too) as a file, for a new strip.
    juce::PopupMenu templates;
    templates.addItem ("Save as template...", [this] { saveTemplateDialog(); });
    const auto files = Session::getTemplateFolder().findChildFiles (juce::File::findFiles, false, "*.xml");
    if (! files.isEmpty())
    {
        templates.addSeparator();
        for (const auto& file : files)
            templates.addItem (file.getFileNameWithoutExtension(), canPaste, false, [this, file]
            {
                std::shared_ptr<juce::XmlElement> before (Session::copyStrip (engine, index));
                inserts.closeAllEditors();
                if (! Session::applyStripTemplate (file, engine, index))
                    return;
                refreshFromStrip();
                Session::save (engine);
                juce::Component::SafePointer<StripView> safe (this);
                DeskEvents::showToast ("Template \"" + file.getFileNameWithoutExtension() + "\" applied", [safe, before]
                {
                    if (safe == nullptr || before == nullptr)
                        return;
                    safe->inserts.closeAllEditors();
                    Session::pasteStrip (*before, safe->engine, safe->index);
                    safe->refreshFromStrip();
                    Session::save (safe->engine);
                });
            });
    }
    templates.addSeparator();
    templates.addItem ("Open the templates folder", [] { Session::getTemplateFolder().createDirectory(); Session::getTemplateFolder().startAsProcess(); });
    menu.addSubMenu ("Strip templates", templates);

    // Ducking preset: quieter while another strip (usually the mic) has signal.
    juce::PopupMenu duck;
    for (int s : engine.getStripDisplayOrder())
        if (s != index && engine.getStrip (s).active.load())
            duck.addItem ("Under " + engine.getStripName (s), fxEditable,
                          strip.fx.duckOn.load() && strip.fx.duckSource.load() == s, [this, s] { applyDuckPreset (s); });
    duck.addSeparator();
    duck.addItem ("Don't duck", fxEditable && strip.fx.duckOn.load(), false, [this] { applyDuckPreset (-1); });
    menu.addSubMenu ("Duck this strip", duck);
    menu.addItem ("Copy strip", [this] { copyStrip(); });
    menu.addItem (selected ? "Paste strip to the selected strips" : "Paste strip", canPaste && stripClipboard != nullptr, false, [this] { pasteStrip(); });

    menu.addSeparator();
    menu.addSectionHeader ("Appearance & Desk");

    {
        juce::PopupMenu secs;
        secs.addItem ("Trim & filters", true, ! isSectionCollapsed (SecTrim), [this] { toggleSection (SecTrim); });
        secs.addItem ("Processing",     true, ! isSectionCollapsed (SecProcessing), [this] { toggleSection (SecProcessing); });
        secs.addItem ("Inserts",        true, ! isSectionCollapsed (SecInserts), [this] { toggleSection (SecInserts); });
        secs.addItem ("Sends",          true, ! isSectionCollapsed (SecSends), [this] { toggleSection (SecSends); });
        secs.addSeparator();
        secs.addItem ("Expand all sections", (collapsedMask & 0x0f) != 0, false, [this] { setCollapsedMask (collapsedMask & ~0x0f); });
        menu.addSubMenu ("Sections (click header or Alt+click for all)", secs);
    }
    {
        // Per-strip parts; also applies to the other selected strips. A hidden part takes no space.
        juce::PopupMenu show;
        const auto part = [this, &show] (const char* name, SectionBit bit)
        {
            show.addItem (name, true, ! isHidden (bit), [this, bit] { toggleSection (bit); });
        };
        part ("Processing", HideProcessing);
        show.addSubMenu ("Built-in controls", builtInMenu());
        part ("Inserts", HideInserts);
        part ("Sends", HideSends);
        show.addItem ("Voice pad (off bypasses it)", fxEditable, strip.padEnabled.load(), [this]
        {
            const bool on = ! strip.padEnabled.load();
            strip.padEnabled.store (on);
            forOtherSelected ([on] (StripView& o) { if (o.strip.controls.has (ControlLocks::Processing)) return; o.strip.padEnabled.store (on); o.resized(); });
            resized();
            if (onLayoutChanged)
                onLayoutChanged();
            Session::save (engine);
        });
        part ("Solo and SAFE keys", HideSoloSafe);
        part ("Latency readout", HideLatency);
        part ("Input CLIP lamp", HideClip);
        menu.addSubMenu ("Show on this strip", show);
    }
    {
        juce::PopupMenu width;
        const int current = collapsedMask & (WidthNarrow | WidthWide);
        const auto choice = [this, &width, current] (const char* name, int bits)
        {
            width.addItem (name, true, current == bits, [this, bits]
            {
                const auto set = [bits] (StripView& v, bool notify)
                {
                    v.setCollapsedMask ((v.collapsedMask & ~(WidthNarrow | WidthWide)) | bits, notify);
                };
                forOtherSelected ([&set] (StripView& o) { set (o, false); });
                set (*this, true);
            });
        };
        choice ("Narrow", WidthNarrow);
        choice ("Normal", 0);
        choice ("Wide", WidthWide);
        menu.addSubMenu ("Width", width);
    }
    {
        int others = 0;
        forOtherSelected ([&others] (StripView&) { ++others; });
        menu.addItem ("Copy this strip's look to the selected strips", others > 0, false, [this]
        {
            // Look = shown parts, width, collapsed sections, colour, icon and the voice pad switch; not the fold.
            forOtherSelected ([this] (StripView& o)
            {
                o.strip.colour = strip.colour;
                o.strip.icon = strip.icon;
                if (! o.strip.controls.has (ControlLocks::Processing)) o.strip.padEnabled.store (strip.padEnabled.load());
                o.setCollapsedMask ((o.collapsedMask & ~lookBits) | (collapsedMask & lookBits), false);
                o.refreshFromStrip();
            });
            if (onLayoutChanged)
                onLayoutChanged();
            Session::save (engine);
        });
    }
    menu.addItem (strip.note.isEmpty() ? "Add a note..." : "Edit note...", [this] { editNote(); });
    menu.addItem ("Lock this strip", true, strip.locked.load(), [this]
    {
        strip.locked.store (! strip.locked.load());
        if (strip.locked.load()) inserts.closeAllEditors();
        engine.externalChanges.fetch_add (1);
        refreshFromStrip();
        Session::save (engine);
    });

    menu.addSeparator();
    menu.addItem (isReservedVirtualStrip (index) ? "Hide Virtual Cable..." : "Remove strip...",
                  engine.getNumActiveStrips() > 1, false, [this] { confirmRemove(); });

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (menuButton));
}

void StripView::confirmRemove()
{
    if (! AppSettings::get().confirmDestructiveActions())
    {
        removeWithUndo();
        return;
    }

    const auto name = displayName();
    const bool reserved = isReservedVirtualStrip (index);
    juce::Component::SafePointer<StripView> safe (this);
    juce::AlertWindow::showAsync (
        juce::MessageBoxOptions().withIconType (juce::MessageBoxIconType::QuestionIcon)
                .withTitle ((reserved ? "Hide " : "Remove ") + name + "?")
                .withMessage (reserved
                    ? "Its plugins, virtual-cable source and settings are cleared. You can re-enable it anytime under Mixer > Virtual Cable strip."
                    : "Its plugins, source and settings are cleared. Undo shows for a few seconds after.")
                .withButton (reserved ? "Hide" : "Remove", 1).withButton ("Cancel", 0).withAssociatedComponent (this),
        [safe] (int result)
        {
            if (safe == nullptr || result != 1)
                return;

            safe->removeWithUndo();
        });
}

void StripView::applyDuckPreset (int source)
{
    // "Music under voice": -15 dB while the source is above -40 dBFS, quick in, gentle out.
    auto& fx = strip.fx;
    const bool wasOn = fx.duckOn.load();
    const int wasSource = fx.duckSource.load();
    const float wasDepth = fx.duckDepthDb.load(), wasThresh = fx.duckThresholdDb.load(),
                wasAttack = fx.duckAttackMs.load(), wasHold = fx.duckHoldMs.load(), wasRelease = fx.duckReleaseMs.load();
    if (source < 0)
        fx.duckOn.store (false);
    else
    {
        fx.duckSource.store (source);
        fx.duckDepthDb.store (-15.0f);
        fx.duckThresholdDb.store (-40.0f);
        fx.duckAttackMs.store (10.0f);
        fx.duckHoldMs.store (300.0f);
        fx.duckReleaseMs.store (600.0f);
        fx.duckOn.store (true);
    }
    engine.externalChanges.fetch_add (1);
    refreshFromStrip();
    Session::save (engine);
    juce::Component::SafePointer<StripView> safe (this);
    DeskEvents::showToast (source < 0 ? displayName() + " no longer ducks"
                                      : displayName() + " ducks 15 dB under " + engine.getStripName (source),
                           [safe, wasOn, wasSource, wasDepth, wasThresh, wasAttack, wasHold, wasRelease]
    {
        if (safe == nullptr)
            return;
        auto& f = safe->strip.fx;
        f.duckSource.store (wasSource);
        f.duckDepthDb.store (wasDepth);
        f.duckThresholdDb.store (wasThresh);
        f.duckAttackMs.store (wasAttack);
        f.duckHoldMs.store (wasHold);
        f.duckReleaseMs.store (wasRelease);
        f.duckOn.store (wasOn);
        safe->engine.externalChanges.fetch_add (1);
        safe->refreshFromStrip();
        Session::save (safe->engine);
    });
}

void StripView::saveTemplateDialog()
{
    auto* w = new juce::AlertWindow ("Save strip template",
                                     "Saves this strip's whole sound: processing, plugins, sends and fader. Apply it to any strip "
                                     "from its menu (Strip templates); that strip keeps its own name, colour and source.",
                                     juce::MessageBoxIconType::NoIcon, this);
    w->addTextEditor ("name", displayName(), "Name");
    w->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    juce::Component::SafePointer<StripView> safe (this);
    w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w] (int result)
    {
        if (safe == nullptr || result != 1)
            return;
        const auto name = w->getTextEditorContents ("name").trim();
        const bool ok = Session::saveStripTemplate (safe->engine, safe->index, name);
        DeskEvents::showToast (ok ? "Template \"" + name + "\" saved" : juce::String ("Couldn't save the template"));
    }), true);
}

void StripView::removeWithUndo()
{
    const auto name = displayName();
    const int s = index;
    std::shared_ptr<juce::XmlElement> copy (Session::copyStrip (engine, s));
    inserts.closeAllEditors();
    engine.removeStrip (s);
    if (onLayoutChanged)
        onLayoutChanged();
    if (isReservedVirtualStrip (s) || copy == nullptr)
        return;
    juce::Component::SafePointer<StripView> safe (this);
    DeskEvents::showToast (name + " removed", [safe, s, copy]
    {
        if (safe == nullptr || safe->strip.active.load())
            return;
        safe->strip.active.store (true);
        Session::pasteStrip (*copy, safe->engine, s);
        safe->refreshFromStrip();
        if (safe->onLayoutChanged)
            safe->onLayoutChanged();
        Session::save (safe->engine);
    });
}

//==============================================================================
// Source

void StripView::updateSourceButton()
{
    juce::String caption, text, tooltip;
    bool problem = false, waiting = false;

    switch ((SourceType) strip.sourceType.load())
    {
        case SourceType::None:
            caption = isReservedVirtualStrip (index) ? "VCABLE" : "OFF";
            text = isReservedVirtualStrip (index) ? "Pick virtual cable" : "No input";
            break;

        case SourceType::AsioReturn:
            caption = "ASIO";
            text = "DAW " + juce::String (strip.inputChannel.load() + 1);
            tooltip = "OpenMix In " + juce::String (strip.inputChannel.load() + 1) + " stereo return from your DAW";
            break;

        case SourceType::Main:
        {
            caption = "MAIN";
            const auto names = engine.getActiveInputNames();
            const int ch = strip.inputChannel.load();
            problem = ! juce::isPositiveAndBelow (ch, names.size());
            const int right = strip.inputChannelRight.load();
            text = ! problem ? (juce::isPositiveAndBelow (right, names.size()) ? names[ch] + " + " + names[right] : names[ch])
                 : names.isEmpty() ? juce::String ("Choose a source")
                                   : juce::String ("Channel missing");
            break;
        }

        case SourceType::Device:
            caption = "DEVICE";
            problem = strip.getExternalSource() == nullptr;
            text = strip.sourceDeviceName + (problem ? " (unplugged)" : "");
            break;

        case SourceType::App:
        {
            const bool missing = strip.getExternalSource() == nullptr;
            const auto outputs = engine.liveBusOutputs();
            const int count = (int) strip.getApps().size();
            waiting = missing;
            text = count > 1 ? juce::String (count) + " Windows apps"
                             : strip.firstAppExe().upToLastOccurrenceOf (".", false, true);
            for (const auto& input : strip.getApps())
            {
                tooltip << input->exe;
                if (input->capture() == nullptr) tooltip << " (waiting)";
                if (input->mute.load()) tooltip << " (muted)";
                if (input->isolationChanged)
                    tooltip << " (playing on " << input->otherOutput << ", choose Isolate > Restore)";
                if (input->routeFailed) tooltip << " (isolation failed)";
                if (const int b = engine.appPlaybackOverlap (index, *input, outputs); b >= 0)
                {
                    problem = true;
                    tooltip << " - Windows and " << kBusNames[b] << " both play to " << outputs[(size_t) b];
                }
                tooltip << "\n";
            }
            caption = missing ? "WAIT" : problem ? "APP 2X" : count > 1 ? "APPS" : "APP";
            if (problem) tooltip << "To keep your send, choose Mix Windows apps > Isolate and pick an unused output.";
            else if (missing) tooltip << "OpenMix reconnects automatically when the app starts.";
            else tooltip << "Choose Mix Windows apps to add apps or adjust volume and mute.";
            break;
        }

        case SourceType::Loopback:
            caption = "LOOP";
            problem = strip.getExternalSource() == nullptr;
            text = strip.loopbackName + (problem ? " (unavailable)" : "");
            break;

        case SourceType::Desktop:
            caption = "DESKTOP";
            problem = strip.getExternalSource() == nullptr;
            text = problem ? "All apps (unavailable)" : "All other apps";
            break;
    }

    sourceButton.setContent (caption, text, problem, waiting, tooltip);
    sourceButton.setTitle (displayName() + " source: " + text);
    if ((SourceType) strip.sourceType.load() == SourceType::Desktop && strip.getExternalSource() != nullptr)
    {
        sourceButton.setTooltip ("Captures all Windows desktop apps while excluding OpenMix itself (zero virtual cable needed, no feedback loop). "
                                 "Turn off A1 on this strip if you already hear desktop apps directly on your Windows speakers and only send Desktop to B1 (OBS / Discord).");
    }
    else if (isReservedVirtualStrip (index))
    {
        sourceButton.setTooltip ("Workaround #1 input reserved for a virtual audio cable (or zero-cable Desktop exclude-self capture) until EV driver signing.");
    }
}

void StripView::showSourceMenu()
{
    juce::PopupMenu menu;
    const auto current = (SourceType) strip.sourceType.load();

    if (isReservedVirtualStrip (index))
    {
        menu.addSectionHeader ("Virtual cable input (until EV driver signing)");
        menu.addItem ("No input", true, current == SourceType::None, [this]
        {
            engine.setStripSourceNone (index);
            updateSourceButton();
        });
        menu.addItem ("All desktop audio (except OpenMix - no cable needed)", true, current == SourceType::Desktop, [this]
        {
            juce::String error;
            if (! engine.setStripSourceDesktop (index, error))
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Couldn't capture desktop audio", error);
            updateSourceButton();
        });

        // Workaround #1: Windows Default Playback -> virtual cable playback side -> loopback into OpenMix.
        const auto own = engine.getOwnOutputDeviceNames();
        int found = 0;
        menu.addSectionHeader ("Virtual cable playback loopback (Workaround #1)");
        for (const auto& d : listRenderDevices())
        {
            const juce::String id (d.id.c_str()), name (d.name.c_str());
            if (! isVirtualCableDeviceName (name))
                continue;
            ++found;
            const bool usedByOpenMix = own.contains (name);
            menu.addItem (usedByOpenMix ? name + "  (OpenMix plays here: would feed back)" : name, ! usedByOpenMix,
                          current == SourceType::Loopback && strip.loopbackId == id, [this, id, name]
            {
                juce::String error;
                if (! engine.setStripSourceLoopback (index, id, name, error))
                    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Couldn't capture " + name, error);
                updateSourceButton();
            });
        }

        menu.addSectionHeader ("Virtual cable capture (Windows input)");
        for (const auto& name : engine.getWindowsInputNames())
        {
            if (! isVirtualCableDeviceName (name))
                continue;
            ++found;
            menu.addItem (name, true, current == SourceType::Device && strip.sourceDeviceName == name, [this, name]
            {
                juce::String error;
                if (! engine.setStripSourceDevice (index, name, error))
                    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Couldn't open " + name, error);
                updateSourceButton();
            });
        }

        if (found == 0)
            menu.addItem ("No virtual cable found. Install VB-Audio Virtual Cable (until EV signing).", false, false, nullptr);

        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (sourceButton).withMinimumWidth (sourceButton.getWidth()));
        return;
    }

    menu.addItem ("No input", true, current == SourceType::None, [this]
    {
        engine.setStripSourceNone (index);
        updateSourceButton();
    });

    const auto safe = juce::Component::SafePointer<StripView> (this);
    auto changed = [safe] { if (safe != nullptr) safe->updateSourceButton(); };
    auto mixApps = [safe, changed]
    {
        if (safe == nullptr) return;
        auto& button = safe->sourceButton;
        auto* top = safe->popupParent();
        auto panel = makeWindowsAppsPanel (safe->engine, safe->index, changed);
        juce::CallOutBox::launchAsynchronously (std::move (panel), top->getLocalArea (&button, button.getLocalBounds()), top);
    };
    menu.addItem ("Mix Windows apps...", mixApps);

    juce::PopupMenu returns;
    for (int pair = 0; pair < omx::drv::kNumVirtualRenderInputs; ++pair)
        returns.addItem ("OpenMix In " + juce::String (pair + 1) + " (stereo)", true,
                         current == SourceType::AsioReturn && strip.inputChannel.load() == pair, [this, pair]
        {
            engine.setStripSourceAsioReturn (index, pair);
            updateSourceButton();
        });
    menu.addSubMenu ("ASIO returns from DAW", returns);

    // Named, so an ASIO interface's inputs are easy to spot (Voicemeeter calls this "patching ASIO inputs").
    const auto* mainDevice = engine.getDeviceManager().getCurrentAudioDevice();
    menu.addSectionHeader (mainDevice != nullptr ? "Main device: " + mainDevice->getName() : juce::String ("Main device"));
    const auto mainInputs = engine.getActiveInputNames();
    if (mainInputs.isEmpty())
        menu.addItem ("No inputs enabled. Turn some on in Audio settings.", false, false, nullptr);

    const bool isStereo = strip.inputChannelRight.load() >= 0;
    for (int i = 0; i < mainInputs.size(); ++i)
        menu.addItem (mainInputs[i], true, current == SourceType::Main && ! isStereo && strip.inputChannel.load() == i, [this, i]
        {
            engine.setStripSourceMain (index, i);
            updateSourceButton();
        });

    if (mainInputs.size() >= 2)
    {
        juce::PopupMenu pairs;
        for (int i = 0; i + 1 < mainInputs.size(); i += 2)
            pairs.addItem (mainInputs[i] + " + " + mainInputs[i + 1], true,
                           current == SourceType::Main && isStereo && strip.inputChannel.load() == i, [this, i]
            {
                engine.setStripSourceMain (index, i, i + 1);
                updateSourceButton();
            });
        menu.addSubMenu ("Stereo pair", pairs);
    }

    menu.addSectionHeader ("Other sources");

    juce::PopupMenu devices;
    const auto inputNames = engine.getWindowsInputNames();
    if (inputNames.isEmpty())
        devices.addItem ("No Windows input devices found", false, false, nullptr);
    for (const auto& name : inputNames)
        devices.addItem (name, true, current == SourceType::Device && strip.sourceDeviceName == name, [this, name]
        {
            juce::String error;
            if (! engine.setStripSourceDevice (index, name, error))
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Couldn't open " + name, error);
            updateSourceButton();
        });
    menu.addSubMenu ("Windows input device", devices);

    juce::PopupMenu apps;
    apps.addItem ("Mix Windows apps...", mixApps);
    apps.addSeparator();
    apps.addSectionHeader ("Replace the input");
    apps.addItem ("All desktop audio (except OpenMix - no cable needed)", true, current == SourceType::Desktop, [this]
    {
        juce::String error;
        if (! engine.setStripSourceDesktop (index, error))
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Couldn't capture desktop audio", error);
        updateSourceButton();
    });
    apps.addSeparator();

    const auto rawRunning = listAudioApps();
    std::vector<AudioApp> running;
    for (const auto& a : rawRunning)
    {
        auto it = std::find_if (running.begin(), running.end(), [&] (const AudioApp& e)
        {
            return _wcsicmp (e.exeName.c_str(), a.exeName.c_str()) == 0;
        });
        if (it != running.end())
            it->active = it->active || a.active;
        else
            running.push_back (a);
    }
    if (running.empty())
        apps.addItem ("No apps are playing sound. Start one, then open this menu again.", false, false, nullptr);

    for (const auto& app : running)
    {
        const juce::String exe (app.exeName.c_str());
        const auto label = exe.upToLastOccurrenceOf (".", false, true) + (app.active ? "  (playing)" : "");
        apps.addItem (label, true, current == SourceType::App && strip.getApps().size() == 1 && strip.findApp (exe) != nullptr, [this, exe]
        {
            const bool sameApp = strip.getApps().size() == 1 && strip.findApp (exe) != nullptr;
            std::shared_ptr<juce::XmlElement> before (Session::copyStrip (engine, index));
            juce::String error;
            if (! engine.setStripSourceApp (index, exe, error))
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Couldn't capture " + exe, error);
            else if (! sameApp && ! strip.controls.mask.load() && Session::recallAppMemory (engine, index))
            {
                // This app had a strip before: its settings come back (Undo keeps this strip's own).
                refreshFromStrip();
                juce::Component::SafePointer<StripView> safe (this);
                DeskEvents::showToast (exe.upToLastOccurrenceOf (".", false, true) + "'s settings from last time are back", [safe, before]
                {
                    if (safe == nullptr || before == nullptr)
                        return;
                    Session::pasteStrip (*before, safe->engine, safe->index);
                    safe->refreshFromStrip();
                    Session::save (safe->engine);
                });
                Session::save (engine);
            }
            updateSourceButton();
        });
    }
    menu.addSubMenu ("Application audio", apps);

    // Everything an output device plays. Devices OpenMix plays into are left out: capturing
    // them on a strip that feeds the same bus would loop the sound back (howling feedback).
    juce::PopupMenu loops;
    const auto own = engine.getOwnOutputDeviceNames();
    loops.addSectionHeader ("Capture everything a device plays");
    for (const auto& d : listRenderDevices())
    {
        const juce::String id (d.id.c_str()), name (d.name.c_str());
        const bool usedByOpenMix = own.contains (name);
        loops.addItem (usedByOpenMix ? name + "  (OpenMix plays here: would feed back)" : name, ! usedByOpenMix,
                       current == SourceType::Loopback && strip.loopbackId == id, [this, id, name]
        {
            juce::String error;
            if (! engine.setStripSourceLoopback (index, id, name, error))
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Couldn't capture " + name, error);
            updateSourceButton();
        });
    }
    menu.addSubMenu ("Windows output (loopback)", loops);

    if (current == SourceType::App)
        menu.addSubMenu ("Isolate app's own output", appOutputMenu (engine, index, changed));

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (sourceButton).withMinimumWidth (sourceButton.getWidth()));
}

//==============================================================================
// Paint + layout

// The input CLIP lamp: red with white text (4.5:1, the same pair as the mute key).
static void drawClipLamp (juce::Graphics& g, juce::Rectangle<int> area)
{
    if (area.isEmpty())   // hidden in "Show on this strip"
        return;
    const auto& t = Theme::p();
    g.setColour (t.mute);
    g.fillRoundedRectangle (area.toFloat(), 3.0f);
    g.setColour (t.onMute);
    g.setFont (Theme::ui (9.5f, true));
    g.drawText ("CLIP", area, juce::Justification::centred);
}

void StripView::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    Theme::drawFaceplate (g, getLocalBounds().toFloat());
    if (clipShown)
        drawClipLamp (g, clipArea);

    auto drawTrimText = [&]
    {
        auto knobText = [&] (juce::Rectangle<int> area, const char* name, const juce::String& value, bool off)
        {
            if (area.isEmpty())
                return;
            g.setFont (Theme::ui (9.5f, true));
            g.setColour (t.textFaint);
            g.drawText (name, area.removeFromTop (11), juce::Justification::centred);
            area.removeFromTop (gainKnob.getHeight());
            g.setFont (Theme::mono (9.5f));
            g.setColour (off ? t.textFaint : t.textDim);
            g.drawText (value, area, juce::Justification::centred);
        };
        knobText (gainLabel, "GAIN", dbText (strip.gainDb.load()), false);
        knobText (hpfLabel, "HPF", strip.fx.hpfOn.load() ? hzText (strip.fx.hpfHz.load()) : juce::String ("off"), ! strip.fx.hpfOn.load());
        knobText (lpfLabel, "LPF", strip.fx.lpfOn.load() ? hzText (strip.fx.lpfHz.load()) : juce::String ("off"), ! strip.fx.lpfOn.load());
        const int pMode = strip.panMode.load();
        const double balPct = strip.pad.modeX[VoicePadParams::Pan].load() * 100.0;
        const double lPct = strip.panL.load() * 100.0;
        const double rPct = strip.panR.load() * 100.0;
        const bool panCentered = pMode == ChannelStrip::PanDual
            ? (std::abs (lPct + 100.0) < 0.5 && std::abs (rPct - 100.0) < 0.5)
            : std::abs (balPct) < 0.5;
        knobText (panLabel, "PAN", panKnobText (pMode, balPct, lPct, rPct), panCentered);
    };

    if (isFolded())
    {
        if (! sendsLegend.isEmpty())
            Theme::drawLegend (g, "Sends", sendsLegend);
        g.setColour (t.line);
        for (const int y : dividerYs)
            g.fillRect (1, y, juce::jmax (0, getWidth() - 2), 1);
        drawTrimText();
        return;
    }

    bool procActive = false;
    for (int p = 0; p < (int) processKeys.size() && ! procActive; ++p)
        procActive = processorOn (strip.fx, (Processor) p).load() || (p == (int) Processor::Denoise && strip.fx.anyCleanup());
    const bool insActive = strip.inserts.getNumPlugins() > 0;
    bool sendsActive = false;
    for (int b = 0; b < kNumBuses && ! sendsActive; ++b)
        sendsActive = engine.getBus (b).active.load() && strip.busOn[b].load() && engine.blockedDestination (index, b) < 0;

    Theme::drawCollapsibleLegend (g, isReservedVirtualStrip (index) ? juce::String ("Virtual Cable")
                                                                    : (inputLegend.getWidth() < 105 ? "IN " : "Input ") + juce::String (engine.getStripNumber (index)),
                                  inputLegend, isSectionCollapsed (SecTrim), hoveredSection == SecTrim, false, getWidth() / 2);   // gain, filters, polarity and mono never light it
    if (! processLegend.isEmpty())
        Theme::drawCollapsibleLegend (g, "Processing", processLegend, isSectionCollapsed (SecProcessing), hoveredSection == SecProcessing, procActive,
                                      getWidth() / 2);   // centred on the column like the other headers, even with the A/B key beside it
    if (! abArea.isEmpty())
    {
        // A/B compare key: which processing setup is playing. Click to swap.
        const bool b = strip.processingIsB;
        g.setColour (b ? t.accent : t.selBg);
        g.fillRoundedRectangle (abArea.toFloat(), 3.0f);
        g.setColour (b ? t.accentEdge : t.line);
        g.drawRoundedRectangle (abArea.toFloat().reduced (0.5f), 3.0f, 1.0f);
        g.setColour (b ? t.onAccent : (strip.processingOther != nullptr ? t.text : t.textFaint));
        g.setFont (Theme::ui (9.5f, true));
        g.drawText (b ? "B" : "A", abArea, juce::Justification::centred);
    }
    if (! insertsLegend.isEmpty())
        Theme::drawCollapsibleLegend (g, "Insert",     insertsLegend, isSectionCollapsed (SecInserts),    hoveredSection == SecInserts,    insActive);
    if (! sendsLegend.isEmpty())
        Theme::drawCollapsibleLegend (g, "Sends",      sendsLegend,   isSectionCollapsed (SecSends),      hoveredSection == SecSends,      sendsActive);

    g.setColour (t.line);
    for (const int y : dividerYs)
        g.fillRect (1, y, juce::jmax (0, getWidth() - 2), 1);

    // Knob captions above, values below.
    if (! isSectionCollapsed (SecTrim))
        drawTrimText();

    g.setFont (Theme::ui (9.5f, true));
    g.setColour (t.textFaint);
    g.drawText (latencyText, latencyArea, juce::Justification::centred);
}

int StripView::trimKnobCount() const
{
    return 2 + (int) ((collapsedMask & ProcessorVisibility::highPass) == 0)
             + (int) ((collapsedMask & ProcessorVisibility::lowPass) == 0);
}

int StripView::trimSectionHeight (int rowWidth, int diameter) const
{
    const int count = trimKnobCount();
    const int rowH = 11 + diameter + 9;
    // Wrap 4 knobs onto 2x2 rows when narrow (e.g. folded / min-width strips).
    const bool wrap = count > 3 && rowWidth < count * 27;
    if (! wrap)
        return 11 + juce::jmin (diameter, juce::jmax (20, rowWidth / juce::jmax (1, count) - 4)) + 9;
    return rowH * 2 + 2;
}

void StripView::layoutTrimKnobs (juce::Rectangle<int> row, int diameter)
{
    gainKnob.setVisible (true);
    hpfKnob.setVisible ((collapsedMask & ProcessorVisibility::highPass) == 0);
    lpfKnob.setVisible ((collapsedMask & ProcessorVisibility::lowPass) == 0);
    panKnob.setVisible (true);

    std::array<std::pair<juce::Component*, juce::Rectangle<int>*>, 4> items {};
    int total = 0;
    items[(size_t) total++] = { &gainKnob, &gainLabel };
    if (hpfKnob.isVisible()) items[(size_t) total++] = { &hpfKnob, &hpfLabel };
    if (lpfKnob.isVisible()) items[(size_t) total++] = { &lpfKnob, &lpfLabel };
    items[(size_t) total++] = { &panKnob, &panLabel };
    gainLabel = hpfLabel = lpfLabel = panLabel = {};

    const bool wrap = total > 3 && row.getWidth() < total * 27;
    const int colsPerRow = wrap ? 2 : total;
    const int rowH = 11 + diameter + 9;
    const int fitD = wrap ? diameter : juce::jmin (diameter, juce::jmax (20, row.getWidth() / juce::jmax (1, colsPerRow) - 4));

    auto placeRow = [&] (juce::Rectangle<int> band, int start, int count)
    {
        int remaining = count;
        for (int i = 0; i < count; ++i)
        {
            auto& [knob, label] = items[(size_t) (start + i)];
            *label = band.removeFromLeft (band.getWidth() / remaining--);
            knob->setBounds (label->withTrimmedTop (11).withHeight (fitD).withSizeKeepingCentre (fitD, fitD));
        }
    };

    if (wrap)
    {
        placeRow (row.removeFromTop (rowH), 0, 2);
        row.removeFromTop (2);
        placeRow (row.removeFromTop (rowH), 2, total - 2);
    }
    else
    {
        placeRow (row, 0, total);
    }
}

void StripView::resized()
{
    const juce::ScopedValueSetter<bool> layoutGuard (inLayout, true);
    constexpr int sidePad = 5, legendH = 15, gap = 3, divH = 9;
    const int keyH = 19;
    const int sendH = 20;
    const int knobD = 26;
    const int minBayH = 178;
    auto r = getLocalBounds().reduced (sidePad, sidePad);
    dividerYs.clear();

    if (isFolded())
    {
        // Fold mode: CLIP + menu, GAIN/HPF/LPF/PAN knobs, SENDS, fader + meter, name plate and M key.
        for (auto* c : getChildren())
        {
            c->setBounds ({});
            if (c != &menuButton && c != &tape && c != &muteButton && c != &faderSection)
                c->setVisible (false);
        }
        inputLegend = processLegend = insertsLegend = sendsLegend = gainLabel = hpfLabel = lpfLabel = panLabel = latencyArea = abArea = {};
        auto f = getLocalBounds().reduced (4, 4);
        auto top = f.removeFromTop (16);
        menuButton.setBounds (top.removeFromRight (18));
        clipArea = isHidden (HideClip) ? juce::Rectangle<int>() : top.reduced (0, 2);
        f.removeFromTop (2);
        sourceButton.setVisible (true);
        sourceButton.setBounds (f.removeFromTop (22));
        f.removeFromTop (3);

        const int fKnobD = 24;
        layoutTrimKnobs (f.removeFromTop (trimSectionHeight (f.getWidth(), fKnobD)), fKnobD);

        f.removeFromTop (4);
        dividerYs.push_back (f.getY());
        f.removeFromTop (5);

        const int nSends = engine.getNumActiveBuses();
        if (! isHidden (HideSends) && nSends > 0)
        {
            sendsLegend = f.removeFromTop (legendH);
            f.removeFromTop (2);
            for (int b : engine.getBusDisplayOrder())
            {
                if (! engine.getBus (b).active.load())
                    continue;
                sendButtons[(size_t) b].setVisible (true);
                sendKnobs[(size_t) b].setVisible (true);
                auto row = f.removeFromTop (sendH);
                sendKnobs[(size_t) b].setBounds (row.removeFromRight (sendH));
                row.removeFromRight (3);
                sendButtons[(size_t) b].setBounds (row.reduced (0, 1));
            }
            f.removeFromTop (4);
            dividerYs.push_back (f.getY());
            f.removeFromTop (5);
        }

        muteButton.setBounds (f.removeFromBottom (keyH));
        f.removeFromBottom (3);
        tape.setBounds (f.removeFromBottom (24));
        f.removeFromBottom (4);
        faderSection.setBounds (f);
        return;
    }

    auto addDivider = [&]
    {
        r.removeFromTop (4);
        dividerYs.push_back (r.getY());
        r.removeFromTop (5);   // 1 px line + 4 px clear margin below
    };

    // 1. INPUT n (legend) + options, source, optional knobs + polarity / mono.
    {
        auto row = r.removeFromTop (16);
        menuButton.setBounds (row.removeFromRight (18));
        clipArea = isHidden (HideClip) ? juce::Rectangle<int>() : row.removeFromRight (30).reduced (0, 2);
        inputLegend = row;
    }
    r.removeFromTop (2);
    sourceButton.setVisible (true);
    sourceButton.setBounds (r.removeFromTop (22));

    const bool showTrim = ! isSectionCollapsed (SecTrim);
    invertButton.setVisible (showTrim);
    monoButton.setVisible (showTrim);
    if (showTrim)
    {
        r.removeFromTop (gap);
        layoutTrimKnobs (r.removeFromTop (trimSectionHeight (r.getWidth(), knobD)), knobD);
        r.removeFromTop (gap);
        {
            auto row = r.removeFromTop (keyH);
            const int bw = (row.getWidth() - 3) / 2;
            invertButton.setBounds (row.removeFromLeft (bw));
            row.removeFromLeft (3);
            monoButton.setBounds (row);
        }
    }
    else
    {
        gainKnob.setVisible (false);
        hpfKnob.setVisible (false);
        lpfKnob.setVisible (false);
        panKnob.setVisible (false);
        gainLabel = hpfLabel = lpfLabel = panLabel = {};
    }
    addDivider();

    // Parts switched off in "Show on this strip" take no space, header and divider included.
    const int count = ProcessorVisibility::stripKeyCount (collapsedMask);
    const bool hideProc = isHidden (HideProcessing) || count == 0;
    const bool hideInserts = isHidden (HideInserts), hideSends = isHidden (HideSends);
    const bool showPad = showPadButton();
    padButton.setVisible (showPad);

    // 2. Pack visible keys in processor order. Give an odd last key the full row.
    processLegend = hideProc ? juce::Rectangle<int>() : r.removeFromTop (legendH);
    abArea = hideProc ? juce::Rectangle<int>() : processLegend.removeFromRight (22).reduced (0, 1);
    const bool showProc = ! hideProc && ! isSectionCollapsed (SecProcessing);
    int placed = 0;
    juce::Rectangle<int> row;
    for (int i = 0; i < (int) processKeys.size(); ++i)
    {
        auto& button = processKeys[(size_t) i];
        const bool visible = showProc && (collapsedMask & ProcessorVisibility::key ((Processor) i)) == 0;
        button.setVisible (visible);
        if (! visible) continue;
        if (placed % 2 == 0)
        {
            r.removeFromTop (2);
            row = r.removeFromTop (keyH);
        }
        if (placed % 2 == 0 && placed + 1 < count)
        {
            button.setBounds (row.removeFromLeft ((row.getWidth() - 3) / 2));
            row.removeFromLeft (3);
        }
        else
            button.setBounds (row);
        ++placed;
    }
    if (! hideProc)
        addDivider();

    // 3. INSERT: exact height for visible rows (1..6), leaving zero empty gap below it.
    const int nSends = engine.getNumActiveBuses();
    const bool showSends = ! hideSends && ! isSectionCollapsed (SecSends);
    const bool showInserts = ! hideInserts && ! isSectionCollapsed (SecInserts);
    insertsLegend = hideInserts ? juce::Rectangle<int>() : r.removeFromTop (legendH);
    inserts.setVisible (showInserts);
    if (showInserts)
    {
        const int belowNeed = (hideSends ? 0 : divH + legendH) + (showSends ? 2 + nSends * sendH : 0)
                            + (showPad ? 5 + keyH : 0) + 11 + minBayH;
        const int visRows = juce::jlimit (1, kNumSlots, inserts.getVisibleRowCount());
        const int wantRackH = InsertRack::heightForRows (visRows);
        const int maxAvail = juce::jmax (InsertRack::heightForRows (1), r.getHeight() - 2 - belowNeed);
        const int rackH = juce::jmin (wantRackH, maxAvail);
        r.removeFromTop (2);
        inserts.setBounds (r.removeFromTop (rackH));
    }
    else
    {
        inserts.setBounds ({});
    }
    if (! hideInserts && ! hideSends)
        addDivider();

    // 4. SENDS + Voice pad, stacked directly below INSERT.
    sendsLegend = hideSends ? juce::Rectangle<int>() : r.removeFromTop (legendH);
    for (int b : engine.getBusDisplayOrder())
    {
        const bool active = engine.getBus (b).active.load();
        sendButtons[(size_t) b].setVisible (active && showSends);
        sendKnobs[(size_t) b].setVisible (active && showSends);
    }
    if (showSends && nSends > 0)
    {
        r.removeFromTop (2);
        for (int b : engine.getBusDisplayOrder())
        {
            if (! engine.getBus (b).active.load())
                continue;
            auto sendRow = r.removeFromTop (sendH);
            sendKnobs[(size_t) b].setBounds (sendRow.removeFromRight (sendH));
            sendRow.removeFromRight (3);
            sendButtons[(size_t) b].setBounds (sendRow.reduced (0, 1));
        }
    }
    if (showPad)
    {
        r.removeFromTop (5);
        padButton.setBounds (r.removeFromTop (keyH));
    }

    // 5. Fader-bay divider + Fader bay taking all remaining height down to the strip bottom.
    r.removeFromTop (5);
    dividerYs.push_back (r.getY());
    r.removeFromTop (6);

    tape.setBounds (r.removeFromBottom (22));
    latencyArea = isHidden (HideLatency) ? juce::Rectangle<int>() : r.removeFromBottom (13);
    auto keys = r.removeFromBottom (keyH);
    const bool showSoloSafe = ! isHidden (HideSoloSafe);
    soloButton.setVisible (showSoloSafe);
    safeButton.setVisible (showSoloSafe);
    if (showSoloSafe)
    {
        const int w = (keys.getWidth() - 6) / 3;
        muteButton.setBounds (keys.removeFromLeft (w));
        keys.removeFromLeft (3);
        soloButton.setBounds (keys.removeFromLeft (w));
        keys.removeFromLeft (3);
        safeButton.setBounds (keys);
    }
    else
    {
        muteButton.setBounds (keys);
    }
    r.removeFromBottom (3);
    faderSection.setBounds (r);
}

void StripView::editNote()
{
    auto* w = new juce::AlertWindow ("Note for " + displayName(),
                                     "Shown when you hover over the name plate, e.g. who is on this mic. "
                                     "Leave it empty to remove the note.",
                                     juce::MessageBoxIconType::NoIcon, this);
    w->addTextEditor ("note", strip.note, "Note");
    w->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    juce::Component::SafePointer<StripView> safe (this);
    w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w] (int result)
    {
        if (safe == nullptr || result != 1)
            return;
        safe->strip.note = w->getTextEditorContents ("note").trim().substring (0, 200);
        safe->refreshFromStrip();
        Session::save (safe->engine);
    }), true);
}

void StripView::swapProcessingAB()
{
    Session::swapProcessingAB (strip);
    refreshFromStrip();
    updateKeys();
    repaint();
    Session::save (engine);
}

void StripView::setPlateCursor()
{
    // A grab hand on the name plate says it can be dragged (the pinned virtual cable strip can't).
    const auto plateCursor = index < kNumUserStrips ? juce::MouseCursor::DraggingHandCursor : juce::MouseCursor::NormalCursor;
    tape.setMouseCursor (plateCursor);
    for (auto* c : tape.getChildren())
        c->setMouseCursor (plateCursor);
}

void StripView::showSectionMenu (SectionBit sec)
{
    // Right-click on a section header: collapse or hide it, here or on every strip.
    const juce::String name = sec == SecTrim ? "Input" : sec == SecProcessing ? "Processing" : sec == SecInserts ? "Inserts" : "Sends";
    const bool collapsed = isSectionCollapsed (sec);
    juce::PopupMenu menu;
    menu.addSectionHeader (name);
    menu.addItem (collapsed ? "Expand" : "Collapse", [this, sec] { toggleSection (sec); });
    menu.addItem (collapsed ? "Expand on every strip" : "Collapse on every strip", [this, sec] { toggleSection (sec, true); });
    if (sec != SecTrim)
    {
        const int hideBit = (int) sec << 7;   // SecProcessing -> HideProcessing, Inserts -> HideInserts, Sends -> HideSends
        VisibilityMenu::addHideItems (menu, *this, allStrips, "strip", name, hideBit);
        menu.addItem ("Bring it back from the strip menu: Show on this strip", false, false, [] {});
    }
    if (sec == SecProcessing || sec == SecTrim)
        menu.addSubMenu ("Built-in controls", builtInMenu());
    if (sec == SecProcessing)
    {
        menu.addSeparator();
        menu.addItem ("Reset processing on this strip", ! strip.editLocked (ControlLocks::Processing), false, [this]
        {
            resetBuiltIns (*this, strip.fx, false, -1, [this] { refreshFromStrip(); });
        });
    }
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withDeletionCheck (*this).withMousePosition());
}

void StripView::openVoicePad()
{
    auto padView = std::make_unique<VoicePadComponent> (strip.pad, displayName());
    enableVoicePadPresets (*padView, strip.pad);
    padView->setSize (VoicePadComponent::preferredWidth, VoicePadComponent::preferredHeight);
    auto* top = popupParent();
    juce::CallOutBox::launchAsynchronously (std::move (padView), top->getLocalArea (&padButton, padButton.getLocalBounds()), top);
}
