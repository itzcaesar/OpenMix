#include "ui/BusView.h"
#include "ui/ControlLockMenu.h"
#include "ui/LatencyDetails.h"
#include "ui/Theme.h"
#include "ui/OpenMixLookAndFeel.h"
#include "app/Session.h"
#include "app/AppSettings.h"
#include "ui/DeskEvents.h"
#include "ui/VisibilityMenu.h"

namespace
{
    std::array<BusView*, kNumBuses> allBuses {};
}

BusView::BusView (MixerEngine& e, int i)
    : engine (e), bus (e.getBus (i)), index (i),
      inserts (e, e.getBus (i).inserts),
      faderSection (bus.peakL, bus.peakR, bus.rmsL, bus.rmsR, "Bus " + engine.getBusName (i))
{
    allBuses[(size_t) i] = this;
    collapsedMask = (bus.viewMask >= 0 ? bus.viewMask : AppSettings::get().busCollapsedMask (i)) & maskBits;
    bus.viewMask = collapsedMask;
    setFocusContainerType (FocusContainerType::keyboardFocusContainer);
    setTitle ("Bus " + engine.getBusName (i));

    tape.setText (engine.getBusName (i));
    tape.setBarColour (Theme::busBarColour (i, bus.colour));
    tape.setIcon (bus.icon);
    tape.onRename = [this] (const juce::String& text)
    {
        engine.setBusName (index, text.equalsIgnoreCase (kBusNames[index]) ? juce::String() : text);
        refreshFromBus();
        Session::save (engine);
        if (onLayoutChanged)
            onLayoutChanged();
    };
    tape.onContextMenu = [this] { showBusMenu(); };
    tape.onIconDoubleClick = [this] { showIconBrowser(); };
    addAndMakeVisible (tape);
    tape.addMouseListener (this, true);   // dragging the name plate sideways moves the bus within its group

    menuButton.setTitle ("Bus " + engine.getBusName (i) + " options");
    menuButton.setTooltip ("Rename, colour, icon, analyser and loudness, monitor, remove bus.");
    menuButton.onClick = [this] { showBusMenu(); };
    addAndMakeVisible (menuButton);

    targetButton.onClick = [this] { showTargetMenu(); };
    addAndMakeVisible (targetButton);

    panKnob.setTitle ("Bus " + engine.getBusName (i) + " pan");
    panKnob.setTooltip ("Stereo Pan: drag the white L/R dots to pan each channel left or right, or drag the knob to shift both. Right-click for Balance mode, pan law (-3 / -4.5 / -6 dB), swap L/R, or typed values.");
    panKnob.onChange = [this] (int pMode, int pLaw, double balPct, double leftPct, double rightPct)
    {
        if (! panKnob.isEnabled()) { refreshFromBus(); return; }
        bus.panMode.store (pMode);
        bus.panLaw.store (pLaw);
        bus.panL.store ((float) juce::jlimit (-1.0, 1.0, leftPct / 100.0));
        bus.panR.store ((float) juce::jlimit (-1.0, 1.0, rightPct / 100.0));
        if (pMode == ChannelStrip::PanBalance)
        {
            const float px = (float) juce::jlimit (-1.0, 1.0, balPct / 100.0);
            bus.pad.setModePosition (VoicePadParams::Pan, px, bus.pad.modeY[VoicePadParams::Pan].load());
        }
        repaint (panValueArea);
    };
    addAndMakeVisible (panKnob);

    makeLamp (muteButton, "mutekey");
    muteButton.setClickingTogglesState (true);
    muteButton.setTitle ("Mute bus " + engine.getBusName (i));
    muteButton.setTooltip ("Mute everything going out of " + engine.getBusName (i) + ".");
    muteButton.onClick = [this]
    {
        const bool muted = muteButton.getToggleState();
        bus.mute.store (muted);
        forLinked ([muted] (BusView& o) { if (! o.muteButton.isEnabled()) return; o.muteButton.setToggleState (muted, juce::sendNotification); });
    };
    addAndMakeVisible (muteButton);

    makeLamp (monButton, "key");
    monButton.setClickingTogglesState (true);
    monButton.setTooltip ("Monitor bus: the bus you listen on. Soloed strips are heard here. "
                          "Right-click for dim, mono and alt speakers.");
    monButton.onSecondary = [this]
    {
        if (bus.monitor.load())
            monitorMenu().showMenuAsync (juce::PopupMenu::Options().withTargetComponent (monButton));
    };
    monButton.onClick = [this]
    {
        engine.setMonitorBus (monButton.getToggleState() ? index : -1);
        engine.externalChanges.fetch_add (1);
        if (onLayoutChanged) onLayoutChanged();
    };
    addAndMakeVisible (monButton);

    faderSection.fader.onValueChange = [this]
    {
        if (bus.controls.has (ControlLocks::Fader)) { refreshFromBus(); return; }
        const float before = bus.faderDb.load();
        const float next = (float) faderSection.fader.getValue();
        bus.faderDb.store (next);
        forLinked ([d = next - before] (BusView& o)
        {
            auto& f = o.faderSection.fader;
            if (! f.isEnabled()) return;
            f.setValue (juce::jlimit (f.getMinimum(), f.getMaximum(), f.getValue() + d), juce::sendNotificationSync);
        });
    };
    addAndMakeVisible (faderSection);

    // Processing keys: click opens the settings, Space switches on/off (same as on a strip).
    for (auto [key, proc] : { std::pair { &eqKey, Processor::Eq }, std::pair { &compKey, Processor::Comp } })
    {
        makeLamp (*key, "key");
        key->onClick = [this, p = proc] { openProcessorPanel (p); };
        VisibilityMenu::attachProcessorMenu (*key, *this, allBuses, "bus",
                                             processorName (proc), ProcessorVisibility::key (proc),
                                             [this, p = proc] { resetBuiltIns (*this, bus.fx, true, (int) p, [this] { refreshFromBus(); }); });
        key->onSpace = [this, p = proc]
        {
            auto& flag = processorOn (bus.fx, p);
            flag.store (! flag.load());
            updateKeys();
        };
        addAndMakeVisible (*key);
    }

    makeLamp (padButton, "key");
    padButton.onClick = [this] { openVoicePad(); };
    VisibilityMenu::attachProcessorMenu (padButton, *this, allBuses, "bus", "Voice pad", ProcessorVisibility::pad,
                                         [this] { resetVoicePad (*this, bus.pad, [this] { refreshFromBus(); }); });
    padButton.onSpace = [this] { openVoicePad(); };
    addAndMakeVisible (padButton);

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

    spectrum.setTitle ("Bus " + engine.getBusName (i) + " spectrum. Opens the analyser.");
    spectrum.onClick = [this] { openAnalyser(); };
    addAndMakeVisible (spectrum);

    // Loudness normalisation, in the LOUDNESS section (mockup style): a slow gain
    // that pulls this bus towards the target. Same choices as the bus menu.
    normCombo.addItem ("Off", 1);   // the LOUDNESS header says what it is
    normCombo.addItem ("-23 LUFS", 2);
    normCombo.addItem ("-16 LUFS", 3);
    normCombo.addItem ("-14 LUFS", 4);
    normCombo.addItem ("Custom...", 5);
    normCombo.setTitle ("Loudness normalisation for bus " + engine.getBusName (i));
    normCombo.setTooltip ("Pull this bus towards a loudness target (streaming level). Right-click or choose Custom to type any LUFS target.");
    makeClickable (normCombo);
    normCombo.addMouseListener (this, true);
    normCombo.onChange = [this]
    {
        const int id = normCombo.getSelectedId();
        if (id == 5)
        {
            refreshFromBus();
            showCustomNormTargetPopup();
            return;
        }
        if (id <= 1)
        {
            bus.normOn.store (false);
        }
        else
        {
            static constexpr float targets[] { -23.0f, -16.0f, -14.0f };
            bus.normTargetLufs.store (targets[(size_t) (id - 2)]);
            bus.normOn.store (true);
        }
        Session::save (engine);
        refreshNormGainLabel();
        if (getHeight() > 0)
            resized();
        repaint();
        if (onLayoutChanged)
            onLayoutChanged();
    };
    addAndMakeVisible (normCombo);

    normGainLabel.setFont (Theme::ui (11.0f));
    normGainLabel.setColour (juce::Label::textColourId, Theme::p().textDim);
    normGainLabel.setJustificationType (juce::Justification::centred);
    addAndMakeVisible (normGainLabel);

    refreshFromBus();
}

BusView::~BusView()
{
    normCombo.removeMouseListener (this);
    allBuses[(size_t) index] = nullptr;
}

void BusView::forLinked (const std::function<void (BusView&)>& fn)
{
    if (linking)
        return;
    const juce::ScopedValueSetter<bool> guard (linking, true);
    const int group = bus.linkGroup.load();
    if (group <= 0)
        return;
    for (auto* v : allBuses)
        if (v != nullptr && v != this && v->isVisible() && v->bus.linkGroup.load() == group)
            fn (*v);
}

int BusView::sectionAt (juce::Point<int> p) const
{
    if (processLegend.expanded (0, 2).contains (p))  return SecProcessing;
    if (insertsLegend.expanded (0, 2).contains (p))  return SecInserts;
    if (spectrumLegend.expanded (0, 2).contains (p)) return SecAnalyser;
    if (limiterLegend.expanded (0, 2).contains (p))  return SecLimiter;
    if (loudnessLegend.expanded (0, 2).contains (p)) return SecLoudness;
    return 0;
}

void BusView::setCollapsedMask (int mask, bool notify)
{
    mask &= maskBits;
    if (collapsedMask == mask)
        return;

    collapsedMask = mask;
    bus.viewMask = mask;   // saved with the session (autosave notices the change)
    AppSettings::get().setBusCollapsedMask (index, collapsedMask);
    if (getHeight() > 0)
        resized();
    repaint();
    if (notify && onLayoutChanged)
        onLayoutChanged();
}

void BusView::toggleSection (SectionBit s, bool allBusesFlag)
{
    const bool collapse = ! isSectionCollapsed (s);
    DeskEvents::LayoutSnapshot before;
    auto apply = [s, collapse, &before] (BusView& v, bool notify)
    {
        before.add (v);
        const int next = collapse ? (v.collapsedMask | (int) s) : (v.collapsedMask & ~(int) s);
        v.setCollapsedMask (next, notify);
    };

    if (allBusesFlag)
    {
        for (auto* v : allBuses)
            if (v != nullptr && v != this)
                apply (*v, false);
    }
    apply (*this, true);
    before.slide();
}

int BusView::foldedWidth (MixerEngine& eng)
{
    int w = foldedWidth();
    for (int b = 0; b < kNumBuses; ++b)
    {
        const auto& bus = eng.getBus (b);
        if (bus.active.load() && (Theme::isDeskFolded() || (bus.viewMask >= 0 && (bus.viewMask & foldedBit) != 0)))
            w = juce::jmax (w, TapeLabel::requiredWidth (eng.getBusName (b), bus.icon));
    }
    return juce::jmin (w, maxWidth());
}

int BusView::requiredBayTop() const
{
    if (isFolded())
    {
        const int keyH = 19;
        const bool stack = (collapsedMask & ProcessorVisibility::busKeys) == 0 && foldedWidth (engine) - 8 < 76;
        return 4 + 16 + 2 + 22 + (isHidden (HideProcessing) || ! hasKeys() ? 4 : 9 + keyH + (stack ? keyH + 3 : 0) + 9);
    }
    constexpr int legendH = 15, divH = 9;
    const int keyH = 19;
    const int visRows = juce::jlimit (1, kNumSlots, inserts.getVisibleRowCount());
    const int plotH = 60;
    const int loudExtra = bus.normOn.load() ? (2 + 11) : 0;

    const int rows = (int) hasKeys() + (int) showPadButton();

    int topH = 5;
    topH += 16 + 2 + 22 + 4 + 30 + divH;
    int sections = 0;
    const auto add = [&] (SectionBit hide, SectionBit sec, int body)
    {
        if (isHidden (hide))
            return;
        topH += (sections++ > 0 ? divH : 0) + legendH + (isSectionCollapsed (sec) ? 0 : body);
    };
    if (rows > 0) add (HideProcessing, SecProcessing, rows * (keyH + 3) - 1);
    add (HideInserts,    SecInserts,    2 + InsertRack::heightForRows (visRows));
    add (HideAnalyser,   SecAnalyser,   2 + plotH);
    add (HideLimiter,    SecLimiter,    2 + 14 + 2 + 6);
    add (HideLoudness,   SecLoudness,   2 + 20 + 3 + 20 + loudExtra);
    return topH + 11;   // fader-bay divider
}

juce::String BusView::getTooltip()
{
    return latencyArea.contains (getMouseXYRelative()) ? LatencyDetails::busTip (bus, engine.getSampleRate())
                                                      : juce::String();
}

void BusView::mouseMove (const juce::MouseEvent& e)
{
    const int s = e.eventComponent == this && ! isFolded() ? sectionAt (e.getPosition()) : 0;
    if (s != hoveredSection)
    {
        hoveredSection = s;
        setMouseCursor (s != 0 ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
        repaint();
    }
}

void BusView::mouseExit (const juce::MouseEvent&)
{
    if (DeskEvents::hoverBus == index && ! isMouseOver (true))
        DeskEvents::setHover (-1, -1);
    if (hoveredSection != 0)
    {
        hoveredSection = 0;
        setMouseCursor (juce::MouseCursor::NormalCursor);
        repaint();
    }
}

void BusView::mouseDrag (const juce::MouseEvent& e)
{
    // Dragging the name plate sideways moves this bus; it takes the place of the bus under the cursor.
    const bool onTape = e.eventComponent == &tape || tape.isParentOf (e.eventComponent);
    if (! reordering && onTape && e.mods.isLeftButtonDown() && std::abs (e.getDistanceFromDragStartX()) > 6)
    {
        reordering = true;
        DeskEvents::setHover (-1, -1);
        dragGrabX = e.getEventRelativeTo (this).getMouseDownX();
        getProperties().set ("dragging", true);   // the console leaves its x to the mouse
        toFront (false);
        tape.setMouseCursor (juce::MouseCursor::DraggingHandCursor);
        repaint();
    }
    if (! reordering)
        return;
    // The lifted bus follows the mouse within its group; the others slide aside when it passes them.
    if (auto* parent = getParentComponent())
    {
        const int left = parent->getLocalPoint (nullptr, e.getScreenPosition()).x - dragGrabX;
        setTopLeftPosition (juce::jlimit (0, juce::jmax (0, parent->getWidth() - getWidth()), left), getY());
    }
    const int mid = getScreenBounds().getCentreX();
    for (auto* v : allBuses)
        if (v != nullptr && v != this && v->isVisible() && v->isVirtual() == isVirtual())
        {
            const auto rest = v->getParentComponent()->localAreaToGlobal (
                juce::Desktop::getInstance().getAnimator().getComponentDestination (v));
            if (rest.getHorizontalRange().contains (mid))
            {
                engine.moveBus (index, v->index);
                if (onLayoutChanged)
                    onLayoutChanged();
                break;
            }
        }
}

void BusView::mouseUp (const juce::MouseEvent&)
{
    if (! reordering)
        return;
    reordering = false;
    getProperties().remove ("dragging");
    tape.setMouseCursor (juce::MouseCursor::DraggingHandCursor);
    for (auto* c : tape.getChildren())
        c->setMouseCursor (juce::MouseCursor::DraggingHandCursor);
    if (onLayoutChanged)
        onLayoutChanged();   // drops into its place with a slide
    repaint();
    Session::save (engine);
}

void BusView::paintOverChildren (juce::Graphics& g)
{
    if (! reordering) return;
    g.setColour (Theme::p().accent.withAlpha (0.10f));
    g.fillRoundedRectangle (getLocalBounds().toFloat(), 6.0f);
    g.setColour (Theme::p().accent);
    g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (1.0f), 6.0f, 2.5f);
}

void BusView::mouseDown (const juce::MouseEvent& e)
{
    if (normCombo.isEnabled() && e.mods.isPopupMenu() && (e.eventComponent == &normCombo || normCombo.isParentOf (e.eventComponent)))
    {
        showCustomNormTargetPopup();
        return;
    }

    if (e.eventComponent == this)
    {
        if (e.mods.isPopupMenu())
        {
            if (! bus.controls.has (ControlLocks::Processing) && ! isSectionCollapsed (SecLimiter) && tpBadgeArea.contains (e.getPosition()))
            {
                showCustomTpCeilingPopup();
                return;
            }
            if (! bus.controls.has (ControlLocks::Processing) && ! isSectionCollapsed (SecLoudness) && loudnessValueArea.contains (e.getPosition()))
            {
                showCustomNormTargetPopup();
                return;
            }
            if (const int sec = isFolded() ? 0 : sectionAt (e.getPosition()); sec != 0)
            {
                showSectionMenu ((SectionBit) sec);
                return;
            }
            showBusMenu();
            return;
        }

        if (! bus.controls.has (ControlLocks::Processing) && ! isSectionCollapsed (SecLimiter) && tpBadgeArea.contains (e.getPosition()))
        {
            bus.tpLimitOn.store (! bus.tpLimitOn.load());
            Session::save (engine);
            repaint (limiterSectionArea);
            return;
        }
        if (const int sec = sectionAt (e.getPosition()); sec != 0)
            toggleSection ((SectionBit) sec, e.mods.isAltDown());
    }
}

void BusView::showSectionMenu (SectionBit sec)
{
    // Right-click on a section header: collapse or hide it, here or on every bus.
    const juce::String name = sec == SecProcessing ? "Processing" : sec == SecInserts ? "Inserts" : sec == SecAnalyser ? "Analyser"
                            : sec == SecLimiter ? "Limiter" : "Loudness";
    const bool collapsed = isSectionCollapsed (sec);
    const int hideBit = (int) sec << 8;   // SecProcessing -> HideProcessing ... SecLoudness -> HideLoudness
    juce::PopupMenu menu;
    menu.addSectionHeader (name);
    menu.addItem (collapsed ? "Expand" : "Collapse", [this, sec] { toggleSection (sec); });
    menu.addItem (collapsed ? "Expand on every bus" : "Collapse on every bus", [this, sec] { toggleSection (sec, true); });
    VisibilityMenu::addHideItems (menu, *this, allBuses, "bus", name, hideBit);
    menu.addItem ("Bring it back from the bus menu: Show on this bus", false, false, [] {});
    if (sec == SecProcessing)
        menu.addSubMenu ("Built-in controls", builtInMenu());
    if (sec == SecProcessing)
    {
        menu.addSeparator();
        menu.addItem ("Reset processing on this bus", ! bus.controls.has (ControlLocks::Processing), false, [this]
        {
            resetBuiltIns (*this, bus.fx, true, -1, [this] { refreshFromBus(); });
        });
    }
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withDeletionCheck (*this).withMousePosition());
}

void BusView::showCustomNormTargetPopup()
{
    const auto anchorRect = normCombo.isVisible() ? normCombo.getScreenBounds() : menuButton.getScreenBounds();
    juce::Component::SafePointer<BusView> safe (this);
    showCustomValuePopup (
        this, anchorRect,
        "Bus " + busName() + " loudness target",
        juce::String (bus.normTargetLufs.load(), 1) + " LUFS",
        "-40 .. -5 LUFS (off)",
        [safe] (const juce::String& txt)
        {
            if (safe == nullptr)
                return;
            const auto t = txt.trim();
            if (t.equalsIgnoreCase ("off"))
            {
                safe->bus.normOn.store (false);
            }
            else
            {
                const float lufs = juce::jlimit (-40.0f, -5.0f, t.getFloatValue());
                safe->bus.normTargetLufs.store (lufs);
                safe->bus.normOn.store (true);
            }
            Session::save (safe->engine);
            safe->refreshFromBus();
            if (safe->getHeight() > 0)
                safe->resized();
            safe->repaint();
            if (safe->onLayoutChanged)
                safe->onLayoutChanged();
        },
        [safe]
        {
            if (safe == nullptr)
                return;
            safe->bus.normTargetLufs.store (-14.0f);
            safe->bus.normOn.store (true);
            Session::save (safe->engine);
            safe->refreshFromBus();
            if (safe->getHeight() > 0)
                safe->resized();
            safe->repaint();
            if (safe->onLayoutChanged)
                safe->onLayoutChanged();
        });
}

void BusView::showCustomTpCeilingPopup()
{
    const auto anchorRect = (! isSectionCollapsed (SecLimiter) && ! tpBadgeArea.isEmpty())
                          ? localAreaToGlobal (tpBadgeArea)
                          : menuButton.getScreenBounds();
    juce::Component::SafePointer<BusView> safe (this);
    showCustomValuePopup (
        this, anchorRect,
        "Bus " + busName() + " true-peak ceiling",
        juce::String (bus.tpCeilingDb.load(), 1) + " dBTP",
        "-24.0 .. -0.1 dBTP",
        [safe] (const juce::String& txt)
        {
            if (safe == nullptr)
                return;
            const auto t = txt.trim();
            if (t.equalsIgnoreCase ("off"))
            {
                safe->bus.tpLimitOn.store (false);
            }
            else
            {
                const float ceil = juce::jlimit (-24.0f, -0.1f, t.getFloatValue());
                safe->bus.tpCeilingDb.store (ceil);
                safe->bus.tpLimitOn.store (true);
            }
            Session::save (safe->engine);
            safe->repaint (safe->limiterSectionArea);
        },
        [safe]
        {
            if (safe == nullptr)
                return;
            safe->bus.tpCeilingDb.store (-1.0f);
            safe->bus.tpLimitOn.store (true);
            Session::save (safe->engine);
            safe->repaint (safe->limiterSectionArea);
        });
}

void BusView::showCustomDimLevelPopup()
{
    const auto anchorRect = monButton.isVisible() ? monButton.getScreenBounds() : menuButton.getScreenBounds();
    juce::Component::SafePointer<BusView> safe (this);
    showCustomValuePopup (
        this, anchorRect,
        "Monitor dim level",
        juce::String (engine.monitorDimDb.load(), 1) + " dB",
        "-60 .. -3 dB",
        [safe] (const juce::String& txt)
        {
            if (safe == nullptr)
                return;
            float db = txt.trim().getFloatValue();
            if (db > 0.0f) db = -db;
            safe->engine.monitorDimDb.store (juce::jlimit (-60.0f, -3.0f, db));
            Session::save (safe->engine);
            safe->refreshFromBus();
        },
        [safe]
        {
            if (safe == nullptr)
                return;
            safe->engine.monitorDimDb.store (-20.0f);
            Session::save (safe->engine);
            safe->refreshFromBus();
        });
}

void BusView::showCustomAlignDelayPopup()
{
    const auto anchorRect = menuButton.getScreenBounds();
    juce::Component::SafePointer<BusView> safe (this);
    showCustomValuePopup (
        this, anchorRect,
        "Bus " + busName() + " output delay",
        juce::String (bus.alignDelayMs.load(), 1) + " ms",
        "0 .. 500 ms",
        [safe] (const juce::String& txt)
        {
            if (safe == nullptr)
                return;
            const auto t = txt.trim();
            const float ms = t.equalsIgnoreCase ("off") ? 0.0f : juce::jlimit (0.0f, Bus::maxAlignDelayMs, t.getFloatValue());
            safe->engine.setBusAlignDelayMs (safe->index, ms);
            Session::save (safe->engine);
            safe->repaint (safe->latencyArea);
        },
        [safe]
        {
            if (safe == nullptr)
                return;
            safe->engine.setBusAlignDelayMs (safe->index, 0.0f);
            Session::save (safe->engine);
            safe->repaint (safe->latencyArea);
        });
}

void BusView::drainAnalysis()
{
    const double sr = engine.getSampleRate();
    if (sr != analysis->sampleRate)
    {
        analysis->sampleRate = sr;
        analysis->loudness.prepare (sr);
    }

    auto& fifo = bus.analysisFifo;
    for (int ready = fifo.getNumReady(); ready > 0; ready = fifo.getNumReady())
    {
        const auto scope = fifo.read (juce::jmin (ready, drainBuffer.getNumSamples()));
        int done = 0;
        for (const auto [start, size] : { std::pair { scope.startIndex1, scope.blockSize1 }, std::pair { scope.startIndex2, scope.blockSize2 } })
        {
            if (size <= 0)
                continue;
            drainBuffer.copyFrom (0, done, bus.analysisBuffer, 0, start, size);
            drainBuffer.copyFrom (1, done, bus.analysisBuffer, 1, start, size);
            done += size;
        }
        analysis->push (drainBuffer.getReadPointer (0), drainBuffer.getReadPointer (1), done);
    }
    analysis->recordHistory (juce::Time::getMillisecondCounter());
}

void BusView::updateKeys()
{
    const auto name = busName();
    eqKey.setToggleState (bus.fx.eqOn.load(), juce::dontSendNotification);
    compKey.setToggleState (bus.fx.compOn.load(), juce::dontSendNotification);
    eqKey.setTitle ("Bus " + name + " EQ, " + (bus.fx.eqOn.load() ? "on" : "off"));
    compKey.setTitle ("Bus " + name + " compressor, " + (bus.fx.compOn.load() ? "on" : "off"));
    eqKey.setTooltip ("EQ on " + name + ". Click for settings, right-click to hide, Space to switch on or off.");
    compKey.setTooltip ("Compressor on " + name + ". Click for settings, right-click to hide, Space to switch on or off.");

    bool padActive = false;
    for (int m = 0; m < VoicePadParams::numModes && ! padActive; ++m)
        padActive = bus.pad.isModeActive (m);
    padButton.setToggleState (padActive, juce::dontSendNotification);
    padButton.setTitle ("Bus " + name + " voice pad" + (padActive ? ", active" : ""));
    padButton.setTooltip ("Voice pad on " + name + ". Adjust tone, echo, pan, colour, space and 3D 7.1 binaural. Right-click to hide.");
}

void BusView::openVoicePad()
{
    auto padView = std::make_unique<VoicePadComponent> (bus.pad, "Bus " + busName());
    enableVoicePadPresets (*padView, bus.pad);
    padView->setSize (VoicePadComponent::preferredWidth, VoicePadComponent::preferredHeight);
    auto* top = getTopLevelComponent();
    juce::CallOutBox::launchAsynchronously (std::move (padView), top->getLocalArea (&padButton, padButton.getLocalBounds()), top);
}

void BusView::openProcessorPanel (Processor p)
{
    auto panel = std::make_unique<ProcessorPanel> (engine, bus.fx, p);
    juce::Component::SafePointer<BusView> safe (this);
    panel->onChange = [safe] { if (safe != nullptr) safe->updateKeys(); };

    auto& key = p == Processor::Eq ? eqKey : compKey;
    auto* top = getTopLevelComponent();
    juce::CallOutBox::launchAsynchronously (std::move (panel), top->getLocalArea (&key, key.getLocalBounds()), top);
}

void BusView::openAnalyser()
{
    auto panel = std::make_unique<AnalyserPanel> ("Bus " + engine.getBusName (index), analysis);
    auto* top = getTopLevelComponent();
    juce::CallOutBox::launchAsynchronously (std::move (panel), top->getLocalArea (&menuButton, menuButton.getLocalBounds()), top);
}

void BusView::tick()
{
    if (! reordering && isMouseOver (true) && ! juce::ModifierKeys::getCurrentModifiers().isAnyMouseButtonDown())
        DeskEvents::setHover (-1, index, this);
    faderSection.tick();
    inserts.tick();

    bool padActive = false;
    for (int m = 0; m < VoicePadParams::numModes && ! padActive; ++m)
        padActive = bus.pad.isModeActive (m);
    if (padActive != padButton.getToggleState())
    {
        padButton.setToggleState (padActive, juce::dontSendNotification);
        padButton.setTitle ("Bus " + busName() + " voice pad" + (padActive ? ", active" : ""));
    }

    const double sr = engine.getSampleRate();
    const auto lat = "BUS FX " + juce::String (sr > 0.0 ? 1000.0 * bus.processingDelaySamples (sr) / sr : 0.0, 1) + " ms";
    if (lat != latencyText)
    {
        latencyText = lat;
        repaint (latencyArea);
    }

    if (! panKnob.isDraggingAny())
    {
        const int pm = bus.panMode.load();
        const int pl = bus.panLaw.load();
        const double bPct = (double) bus.pad.modeX[VoicePadParams::Pan].load() * 100.0;
        const double lPct = (double) bus.panL.load() * 100.0;
        const double rPct = (double) bus.panR.load() * 100.0;
        if (panKnob.getMode() != pm || panKnob.getLaw() != pl
            || std::abs (panKnob.getBalance() - bPct) > 0.05
            || std::abs (panKnob.getLeft() - lPct) > 0.05
            || std::abs (panKnob.getRight() - rPct) > 0.05)
        {
            panKnob.setState (pm, pl, bPct, lPct, rPct);
            repaint (panValueArea);
        }
    }

    drainAnalysis();
    if (++analysisTicks % 10 == 0)
    {
        refreshNormGainLabel();
        const double st = analysis->loudness.shortTerm();
        const auto nextLoudness = std::isfinite (st) ? juce::String (st, 1) : juce::String ("--");
        if (nextLoudness != lastLoudnessText)
        {
            lastLoudnessText = nextLoudness;
            repaint (loudnessValueArea);
        }
        const float corr = juce::jlimit (-1.0f, 1.0f, (float) analysis->correlation.value());
        bus.correlation.store (corr, std::memory_order_relaxed);
        const auto nextCorr = (corr > 0.05f ? "+" : "") + juce::String (corr, 1);
        if (nextCorr != lastCorrText || (corr < 0.0f) != (lastCorrVal < 0.0f))
        {
            lastCorrText = nextCorr;
            lastCorrVal = corr;
            repaint (spectrumLegend);
        }
    }
    if (spectrum.isVisible() && analysisTicks % 3 == 0)
        spectrum.update();

    // The safety limiter lamp: lit while it reduces gain by more than 0.5 dB (held 1 s).
    // limiterReductionDb is the smoothed reduction for the gain-reduction meter.
    const float g = bus.limiterGain.exchange (1.0f);
    const float reduction = g >= 1.0f ? 0.0f : -juce::Decibels::gainToDecibels (g, -60.0f);
    limiterReductionDb = juce::jmax (reduction, limiterReductionDb * 0.85f);
    if (g < 0.944f)
        limitHoldFrames = 30;
    else if (limitHoldFrames > 0)
        --limitHoldFrames;

    if (const bool now = limitHoldFrames > 0; now != limiting)
    {
        limiting = now;
        repaint (limiterSectionArea);
    }
    else if (limiterReductionDb > 0.05f)
    {
        repaint (limiterSectionArea);
    }
}

void BusView::refreshNormGainLabel()
{
    if (! bus.normOn.load())
    {
        if (lastNormGainText.isNotEmpty() || normGainLabel.getText().isNotEmpty())
        {
            lastNormGainText.clear();
            normGainLabel.setColour (juce::Label::textColourId, Theme::p().textDim);
            normGainLabel.setText ({}, juce::dontSendNotification);   // the box already says it's off
        }
        return;
    }
    const float normDb = juce::Decibels::gainToDecibels (bus.normGain.load(), -100.0f);
    const auto nextText = "Norm " + juce::String (normDb > 0.05f ? "+" : "") + juce::String (normDb, 1) + " dB";
    if (nextText != lastNormGainText)
    {
        lastNormGainText = nextText;
        normGainLabel.setFont (Theme::mono (10.5f));
        normGainLabel.setColour (juce::Label::textColourId, Theme::p().accent);
        normGainLabel.setText (nextText, juce::dontSendNotification);
    }
}

void BusView::showColourWheel()
{
    juce::Component::SafePointer<BusView> safe (this);
    showColourPickerPopup (tape, Theme::busBarColour (index, bus.colour), [safe] (juce::Colour picked)
    {
        if (safe == nullptr)
            return;
        safe->bus.colour = Theme::packCustomTapeColour (picked);
        safe->refreshFromBus();
        Session::save (safe->engine);
    });
}

void BusView::showIconBrowser()
{
    juce::Component::SafePointer<BusView> safe (this);
    showIconBrowserPopup (tape, bus.icon, [safe] (int i)
    {
        if (safe == nullptr)
            return;
        safe->bus.icon = i;
        safe->refreshFromBus();
        Session::save (safe->engine);
    });
}

juce::PopupMenu BusView::builtInMenu()
{
    return processorVisibilityMenu (true, collapsedMask, [this] (int bits, bool hide)
    {
        setCollapsedMask (ProcessorVisibility::setHidden (collapsedMask, bits, hide));
    });
}

void BusView::showBusMenu()
{
    juce::PopupMenu menu;
    if (DeskEvents::inspect)
        menu.addItem ("Why is this silent?", [id = index]
        {
            if (DeskEvents::inspect) DeskEvents::inspect (-1, id);
        });
    addControlLockMenu (menu, engine, bus.controls, false, [this]
    {
        if (bus.controls.has (ControlLocks::Processing)) inserts.closeAllEditors();
        refreshFromBus();
    });
    const bool fxEditable = ! bus.controls.has (ControlLocks::Processing);
    if (Theme::isDeskFolded())
        menu.addItem ("Unfold the desk first (Ctrl+Shift+F)", false, false, nullptr);
    else
        menu.addItem (isFolded() ? "Unfold this bus" : "Fold this bus",
                      [this] { setCollapsedMask (collapsedMask ^ foldedBit); });
    menu.addSectionHeader ("Identity");
    menu.addItem ("Rename bus...", [this] { renameBus(); });

    {
        juce::PopupMenu colours;
        {
            juce::PopupMenu::Item defItem ("Default");
            defItem.isTicked = (bus.colour == -1);
            defItem.image = makeColourSwatchDrawable (Theme::busColour (index));
            defItem.action = [this]
            {
                bus.colour = -1;
                refreshFromBus();
                Session::save (engine);
            };
            colours.addItem (std::move (defItem));
        }
        colours.addSeparator();
        for (int c = 0; c < Theme::numTapeColours; ++c)
        {
            juce::PopupMenu::Item item (Theme::tapeColours[c].name);
            item.isTicked = (bus.colour == c);
            item.image = makeColourSwatchDrawable (Theme::tapeColour (c));
            item.action = [this, c]
            {
                bus.colour = c;
                refreshFromBus();
                Session::save (engine);
            };
            colours.addItem (std::move (item));
        }
        colours.addSeparator();
        {
            const bool isCustom = Theme::isCustomTapeColour (bus.colour);
            juce::PopupMenu::Item customItem (isCustom
                                                  ? ("Custom (#" + Theme::busBarColour (index, bus.colour).toDisplayString (false).toUpperCase() + ")...")
                                                  : juce::String ("Custom colour..."));
            customItem.isTicked = isCustom;
            if (isCustom)
                customItem.image = makeColourSwatchDrawable (Theme::busBarColour (index, bus.colour));
            customItem.action = [this] { showColourWheel(); };
            colours.addItem (std::move (customItem));
        }
        // Hover the row for the list; click it for the colour wheel.
        juce::PopupMenu::Item row ("Colour");
        row.subMenu = std::make_unique<juce::PopupMenu> (std::move (colours));
        row.image = makeColourSwatchDrawable (Theme::busBarColour (index, bus.colour));
        row.action = [this] { showColourWheel(); };
        menu.addItem (std::move (row));
    }

    {
        juce::PopupMenu icons;
        icons.addItem ("Browse...", [this] { showIconBrowser(); });
        icons.addSeparator();
        for (int i = 0; i < StripIcons::count; ++i)
        {
            juce::PopupMenu::Item item (StripIcons::name (i));
            item.isTicked = (bus.icon == i);
            item.image = StripIcons::makeDrawable (i);
            item.action = [this, i]
            {
                bus.icon = i;
                refreshFromBus();
                Session::save (engine);
            };
            icons.addItem (std::move (item));
        }
        juce::PopupMenu::Item row ("Icon");
        row.subMenu = std::make_unique<juce::PopupMenu> (std::move (icons));
        row.image = StripIcons::makeDrawable (bus.icon);
        row.action = [this] { showIconBrowser(); };
        menu.addItem (std::move (row));
    }
    {
        // Per-bus parts. A hidden part takes no space; hiding Limiter or Loudness does not switch them off.
        juce::PopupMenu show;
        const auto part = [this, &show] (const char* name, SectionBit bit)
        {
            show.addItem (name, true, ! isHidden (bit), [this, bit] { toggleSection (bit); });
        };
        part ("Processing", HideProcessing);
        show.addSubMenu ("Built-in controls", builtInMenu());
        part ("Inserts", HideInserts);
        part ("Analyser", HideAnalyser);
        part ("Limiter", HideLimiter);
        part ("Loudness", HideLoudness);
        show.addItem ("Voice pad (off bypasses it)", fxEditable, bus.padEnabled.load(), [this]
        {
            bus.padEnabled.store (! bus.padEnabled.load());
            resized();
            if (onLayoutChanged)
                onLayoutChanged();
            Session::save (engine);
        });
        part ("MON key", HideMon);
        part ("Latency readout", HideLatency);
        menu.addSubMenu ("Show on this bus", show);
    }
    menu.addItem (bus.note.isEmpty() ? "Add a note..." : "Edit note...", [this] { editNote(); });

    menu.addSeparator();
    menu.addSectionHeader ("Audio & Loudness");
    menu.addItem ("Analyser and loudness...", [this] { openAnalyser(); });

    // Loudness normalisation: a slow gain that pulls this bus towards the target,
    // so a quiet mic and a loud game end up at the same streaming level.
    juce::PopupMenu normMenu;
    const float curTarget = bus.normTargetLufs.load();
    const bool customNorm = bus.normOn.load()
                         && std::abs (curTarget - (-23.0f)) >= 0.05f
                         && std::abs (curTarget - (-16.0f)) >= 0.05f
                         && std::abs (curTarget - (-14.0f)) >= 0.05f;
    normMenu.addItem ("Off", true, ! bus.normOn.load(), [this]
    {
        bus.normOn.store (false);
        Session::save (engine);
        refreshFromBus();
        if (getHeight() > 0) resized();
        repaint();
    });
    for (const float target : { -23.0f, -16.0f, -14.0f })
        normMenu.addItem (juce::String ((int) target) + " LUFS", true,
                          bus.normOn.load() && std::abs (curTarget - target) < 0.05f, [this, target]
                          {
                              bus.normTargetLufs.store (target);
                              bus.normOn.store (true);
                              Session::save (engine);
                              refreshFromBus();
                              if (getHeight() > 0) resized();
                              repaint();
                          });
    normMenu.addSeparator();
    normMenu.addItem (customNorm ? ("Custom (" + juce::String (curTarget, 1) + " LUFS)...") : juce::String ("Custom target..."),
                      true, customNorm, [this] { showCustomNormTargetPopup(); });
    menu.addSubMenu ("Loudness normalisation", normMenu, fxEditable);
    menu.addSeparator();
    menu.addSectionHeader ("Monitor & Talkback");
    // The monitor bus is shown on the strip only by its accent outline and lit name
    // bar -- there is no "monitor" text on the strip itself.
    menu.addItem ("Monitor bus", monButton.isEnabled(), bus.monitor.load(), [this]
    {
        engine.setMonitorBus (bus.monitor.load() ? -1 : index);
        engine.externalChanges.fetch_add (1);
        if (onLayoutChanged) onLayoutChanged();
    });
    if (bus.monitor.load())
        menu.addSubMenu ("Monitor controls", monitorMenu(), monButton.isEnabled());
    {
        const float ceil = bus.tpCeilingDb.load();
        const auto ceilStr = (std::abs (ceil - std::round (ceil)) < 0.05f
                                ? juce::String ((int) std::round (ceil))
                                : juce::String (ceil, 1)) + " dBTP";
        menu.addItem ("True-peak limiter (" + ceilStr + ")", fxEditable, bus.tpLimitOn.load(), [this]
        {
            bus.tpLimitOn.store (! bus.tpLimitOn.load());
            Session::save (engine);
            repaint (limiterSectionArea);
        });
        menu.addItem ("True-peak ceiling...", fxEditable, false, [this] { showCustomTpCeilingPopup(); });
    }
    {
        const float delayMs = bus.alignDelayMs.load();
        menu.addItem (delayMs > 0.05f
                          ? ("Output delay (" + juce::String (delayMs, 1) + " ms)...")
                          : juce::String ("Output delay..."),
                      fxEditable, delayMs > 0.05f, [this] { showCustomAlignDelayPopup(); });
    }
    menu.addItem ("Talkback goes to this bus", ! bus.controls.has (ControlLocks::Routing) && engine.talkbackStrip.load() >= 0,
                  engine.talkbackBus[(size_t) index].load(), [this]
    {
        engine.talkbackBus[(size_t) index].store (! engine.talkbackBus[(size_t) index].load());
        Session::save (engine);
    });
    {
        juce::PopupMenu groups;
        for (int g = 0; g <= ChannelStrip::numLinkGroups; ++g)
            groups.addItem (g == 0 ? juce::String ("None") : "Bus Group " + juce::String (g), true, bus.linkGroup.load() == g, [this, g]
            {
                bus.linkGroup.store (g);
                Session::save (engine);
            });
        menu.addSubMenu ("Link group (fader and mute move together)", groups);
    }
    menu.addSeparator();
    menu.addSectionHeader ("Appearance & Desk");
    {
        juce::PopupMenu secs;
        secs.addItem ("Processing", true, ! isSectionCollapsed (SecProcessing), [this] { toggleSection (SecProcessing); });
        secs.addItem ("Inserts",    true, ! isSectionCollapsed (SecInserts),    [this] { toggleSection (SecInserts); });
        secs.addItem ("Analyser",   true, ! isSectionCollapsed (SecAnalyser),   [this] { toggleSection (SecAnalyser); });
        secs.addItem ("Limiter",    true, ! isSectionCollapsed (SecLimiter),    [this] { toggleSection (SecLimiter); });
        secs.addItem ("Loudness",   true, ! isSectionCollapsed (SecLoudness),   [this] { toggleSection (SecLoudness); });
        secs.addSeparator();
        secs.addItem ("Expand all sections", (collapsedMask & 0x1f) != 0, false, [this] { setCollapsedMask (collapsedMask & ~0x1f); });
        menu.addSubMenu ("Sections (click header or Alt+click for all)", secs);
    }
    menu.addSeparator();
    menu.addItem ("Remove bus...", engine.getNumActiveBuses() > 1, false, [this]
    {
        if (! AppSettings::get().confirmDestructiveActions())
        {
            inserts.closeAllEditors();
            engine.removeBus (index);
            if (onLayoutChanged)
                onLayoutChanged();
            return;
        }

        const auto name = busName();
        juce::Component::SafePointer<BusView> safe (this);
        juce::AlertWindow::showAsync (
            juce::MessageBoxOptions().withIconType (juce::MessageBoxIconType::QuestionIcon).withTitle ("Remove bus " + name + "?")
                .withMessage ("Its output is disconnected and every strip stops sending to it.").withButton ("Remove", 1).withButton ("Cancel", 0).withAssociatedComponent (this),
            [safe] (int result)
            {
                if (safe == nullptr || result != 1)
                    return;
                safe->inserts.closeAllEditors();
                safe->engine.removeBus (safe->index);
                if (safe->onLayoutChanged)
                    safe->onLayoutChanged();
            });
    });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (menuButton));
}

juce::PopupMenu BusView::monitorMenu()
{
    juce::PopupMenu m;
    juce::Component::SafePointer<BusView> safe (this);
    auto toggle = [safe] (std::atomic<bool>& flag)
    {
        return [safe, &flag]
        {
            flag.store (! flag.load());
            if (safe != nullptr) safe->refreshFromBus();
        };
    };
    m.addItem ("Dim (" + juce::String ((int) engine.monitorDimDb.load()) + " dB)", true, engine.monitorDim.load(), toggle (engine.monitorDim));
    m.addItem ("Mono check", true, engine.monitorMono.load(), toggle (engine.monitorMono));

    const auto pairs = engine.getActiveOutputPairNames();
    const int alt = engine.monitorAltPair.load();
    const bool canAlt = bus.target.load() == (int) BusTarget::MainPair && juce::isPositiveAndBelow (alt, pairs.size());
    m.addItem (canAlt ? "Alt speakers (" + pairs[alt] + ")" : juce::String ("Alt speakers"), canAlt, engine.monitorAlt.load(), toggle (engine.monitorAlt));

    juce::PopupMenu altMenu;
    altMenu.addItem ("None", true, alt < 0, [&eng = engine] { eng.monitorAlt.store (false); eng.monitorAltPair.store (-1); Session::save (eng); });
    for (int i = 0; i < pairs.size(); ++i)
        altMenu.addItem (pairs[i], true, alt == i, [&eng = engine, i] { eng.monitorAltPair.store (i); Session::save (eng); });
    if (pairs.isEmpty())
        altMenu.addItem ("No outputs enabled on the main device", false, false, nullptr);
    m.addSubMenu ("Alt speakers output (main device)", altMenu);

    juce::PopupMenu dimMenu;
    const float curDim = engine.monitorDimDb.load();
    bool customDim = true;
    for (const float db : { -10.0f, -20.0f, -30.0f, -40.0f })
    {
        const bool match = std::abs (curDim - db) < 0.05f;
        if (match) customDim = false;
        dimMenu.addItem (juce::String ((int) db) + " dB", true, match, [&eng = engine, db, safe]
        {
            eng.monitorDimDb.store (db);
            Session::save (eng);
            if (safe != nullptr) safe->refreshFromBus();
        });
    }
    dimMenu.addSeparator();
    dimMenu.addItem (customDim ? ("Custom (" + juce::String (curDim, 1) + " dB)...") : juce::String ("Custom level..."),
                     true, customDim, [safe] { if (safe != nullptr) safe->showCustomDimLevelPopup(); });
    m.addSubMenu ("Dim level", dimMenu);
    return m;
}

void BusView::editNote()
{
    auto* w = new juce::AlertWindow ("Note for " + busName(),
                                     "Shown when you hover over the name plate, e.g. what this output feeds. "
                                     "Leave it empty to remove the note.",
                                     juce::MessageBoxIconType::NoIcon, this);
    w->addTextEditor ("note", bus.note, "Note");
    w->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    juce::Component::SafePointer<BusView> safe (this);
    w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w] (int result)
    {
        if (safe == nullptr || result != 1)
            return;
        safe->bus.note = w->getTextEditorContents ("note").trim().substring (0, 200);
        safe->refreshFromBus();
        Session::save (safe->engine);
    }), true);
}

void BusView::renameBus()
{
    auto* w = new juce::AlertWindow ("Rename bus",
                                     "A custom name is shown on the strip and on the strips' send keys. "
                                     "Leave it empty for the default name (" + juce::String (kBusNames[index]) + "). "
                                     "The bus stays in its group -- renaming can never move it between "
                                     "Hardware and Virtual.",
                                     juce::MessageBoxIconType::NoIcon, this);
    w->addTextEditor ("name", busName(), "Bus name");
    w->addButton ("Rename", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));

    juce::Component::SafePointer<BusView> safe (this);
    w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w] (int result)
    {
        if (safe == nullptr || result != 1)
            return;
        safe->engine.setBusName (safe->index, w->getTextEditorContents ("name"));
        safe->refreshFromBus();
        Session::save (safe->engine);
        if (safe->onLayoutChanged)
            safe->onLayoutChanged();   // the strips' send keys show the new name
    }), true);
}

void BusView::refreshFromBus()
{
    if (bus.viewMask >= 0)
        setCollapsedMask (bus.viewMask, true);   // a loaded session or rig may carry another view

    tape.setMouseCursor (juce::MouseCursor::DraggingHandCursor);   // the plate drags the bus
    for (auto* c : tape.getChildren())
        c->setMouseCursor (juce::MouseCursor::DraggingHandCursor);
    tape.setText (busName());
    tape.setBarColour (Theme::busBarColour (index, bus.colour));
    tape.setIcon (bus.icon);
    const juce::String hint ("Drag sideways to move the bus within its group. Double-click to rename.");
    tape.setTooltip (bus.note.isNotEmpty() ? bus.note + "\n\n" + hint : hint);
    setTitle ("Bus " + busName());
    const bool partial = bus.controls.mask.load() != 0;
    menuButton.setToggleState (partial, juce::dontSendNotification);
    menuButton.setTitle ("Bus " + busName() + (partial ? " options, controls locked" : " options"));
    menuButton.setTooltip (partial ? "Open Control locks to unlock individual controls." : "Bus options and control locks.");
    targetButton.setEnabled (! bus.controls.has (ControlLocks::Device));
    muteButton.setEnabled (! bus.controls.has (ControlLocks::Mute));
    faderSection.fader.setEnabled (! bus.controls.has (ControlLocks::Fader));
    const auto monitor = engine.getMonitorBus();
    monButton.setEnabled (! bus.controls.has (ControlLocks::Routing)
                          && (monitor < 0 || ! engine.getBus (monitor).controls.has (ControlLocks::Routing)));
    const bool fxEditable = ! bus.controls.has (ControlLocks::Processing);
    panKnob.setEnabled (fxEditable);
    panKnob.setState (bus.panMode.load(), bus.panLaw.load(),
                      (double) bus.pad.modeX[VoicePadParams::Pan].load() * 100.0,
                      (double) bus.panL.load() * 100.0, (double) bus.panR.load() * 100.0);
    eqKey.setEnabled (fxEditable);
    compKey.setEnabled (fxEditable);
    padButton.setEnabled (fxEditable);
    inserts.setEnabled (fxEditable);
    normCombo.setEnabled (fxEditable);
    muteButton.setTitle ("Mute bus " + busName());
    muteButton.setTooltip ("Mute everything going out of " + busName() + ".");
    spectrum.setTitle ("Bus " + busName() + " spectrum. Opens the analyser.");
    faderSection.fader.setTitle ("Bus " + busName() + " fader");
    faderSection.meter.setTitle ("Bus " + busName() + " meter");
    faderSection.fader.setValue (bus.faderDb.load(), juce::dontSendNotification);
    muteButton.setToggleState (bus.mute.load(), juce::dontSendNotification);
    monButton.setToggleState (bus.monitor.load(), juce::dontSendNotification);
    const bool dim = bus.monitor.load() && engine.monitorDim.load(), mono = bus.monitor.load() && engine.monitorMono.load();
    monButton.setButtonText (dim ? "DIM" : mono ? "MONO" : "MON");
    monButton.setTitle ("Monitor bus " + busName() + (bus.monitor.load() ? ", on" : ", off")
                        + (dim ? ", dimmed" : "") + (mono ? ", mono" : "")
                        + (bus.monitor.load() && engine.monitorAlt.load() ? ", alt speakers" : ""));
    updateKeys();
    inserts.refresh();
    refreshDevice();

    const float targetLufs = bus.normTargetLufs.load();
    if (! bus.normOn.load())
        normCombo.setSelectedId (1, juce::dontSendNotification);
    else if (std::abs (targetLufs - (-23.0f)) < 0.05f)
        normCombo.setSelectedId (2, juce::dontSendNotification);
    else if (std::abs (targetLufs - (-16.0f)) < 0.05f)
        normCombo.setSelectedId (3, juce::dontSendNotification);
    else if (std::abs (targetLufs - (-14.0f)) < 0.05f)
        normCombo.setSelectedId (4, juce::dontSendNotification);
    else
        normCombo.setText (juce::String (targetLufs, 1) + " LUFS", juce::dontSendNotification);
    refreshNormGainLabel();
}

void BusView::refreshDevice()
{
    juce::String caption, text;
    bool problem = false;

    switch ((BusTarget) bus.target.load())
    {
        case BusTarget::Off:
            caption = "OFF";
            text = "Not connected";
            break;

        case BusTarget::MainPair:
        {
            caption = "MAIN";
            const auto pairs = engine.getActiveOutputPairNames();
            const int pair = bus.outputPair.load();
            problem = ! juce::isPositiveAndBelow (pair, pairs.size());
            text = problem ? juce::String ("Output missing") : pairs[pair];
            break;
        }

        case BusTarget::Device:
            caption = engine.isBusSinkExclusive (index) ? "EXCLUSIVE" : "DEVICE";
            problem = bus.sink == nullptr;
            text = bus.deviceName + (problem ? " (unplugged)" : "");
            break;

        case BusTarget::VirtualDriver:
            caption = "DRIVER";
            text = "OpenMix Virtual (" + juce::String (kBusNames[index]) + ")";
            break;
    }

    targetButton.setContent (caption, text, problem);
    targetButton.setTitle (engine.getBusName (index) + " output: " + text);

    // B buses: say what to pick in Discord/OBS, or what B buses are for.
    if (isVirtual())
    {
        const bool onCable = (BusTarget) bus.target.load() == BusTarget::Device && isVirtualCable (bus.deviceName);
        juce::String hint;
        if (onCable)
        {
            // Virtual cables pair an "Input" (what OpenMix plays into) with an "Output" (the mic side).
            const auto otherEnd = bus.deviceName.containsIgnoreCase ("Input")
                                    ? bus.deviceName.replaceFirstOccurrenceOf ("Input", "Output", true)
                                    : juce::String ("this cable's other end");
            hint = "In Discord or OBS, choose " + otherEnd + " as the microphone to hear this bus there.";
        }
        else
        {
            hint = "B buses are meant for a virtual cable: pick one here, then choose its other end "
                   "(for example CABLE Output) as the microphone in Discord or OBS.";
        }
        targetButton.setTooltip (engine.getBusName (index) + " output: " + text + ". " + hint);
        targetButton.setDescription (hint);
    }
}

void BusView::showTargetMenu()
{
    juce::PopupMenu menu;
    const auto current = (BusTarget) bus.target.load();

    menu.addItem ("Not connected", true, current == BusTarget::Off, [this]
    {
        engine.setBusOff (index);
        refreshDevice();
    });

    if (DriverBridge::virtualBusIndexForEngineSlot (index) >= 0)
    {
        menu.addItem ("OpenMix Virtual Bridge (" + juce::String (kBusNames[index]) + " -> OpenMixASIO)",
                      true, current == BusTarget::VirtualDriver, [this]
        {
            engine.setBusVirtualDriver (index);
            refreshDevice();
        });
    }

    auto* mainDev = engine.getDeviceManager().getCurrentAudioDevice();
    const juce::String mainDevName = mainDev != nullptr ? mainDev->getName() : juce::String();
    const bool mainIsAsio = mainDev != nullptr && mainDev->getTypeName().containsIgnoreCase ("ASIO");

    menu.addSectionHeader (mainDevName.isNotEmpty() ? ("Main device (" + mainDevName + ")") : juce::String ("Main device"));
    const auto pairs = engine.getActiveOutputPairNames();
    if (pairs.isEmpty())
        menu.addItem ("No outputs enabled. Turn some on in Audio settings.", false, false, nullptr);
    for (int i = 0; i < pairs.size(); ++i)
        menu.addItem (pairs[i], true, current == BusTarget::MainPair && bus.outputPair.load() == i, [this, i]
        {
            engine.setBusMainPair (index, i);
            refreshDevice();
        });

    // Split Windows outputs into virtual cables and real devices. B buses are meant for virtual
    // cables (their other end is what Discord/OBS use as a microphone), A buses for real devices.
    juce::StringArray cables, physical;
    for (const auto& name : engine.getWindowsOutputNames())
        (isVirtualCable (name) ? cables : physical).add (name);

    auto addDevice = [this, current, &mainDevName, mainIsAsio] (juce::PopupMenu& m, const juce::String& name)
    {
        const bool sameAsMain = ! mainIsAsio && mainDevName.isNotEmpty() && name == mainDevName;
        const auto label = sameAsMain ? (name + " (already Main output - prefer Main pair above)") : name;
        m.addItem (label, true, current == BusTarget::Device && bus.deviceName == name, [this, name, sameAsMain]
        {
            if (sameAsMain && engine.getActiveOutputPairNames().size() > 0)
            {
                engine.setBusMainPair (index, 0);
                refreshDevice();
                return;
            }
            juce::String error;
            if (! engine.setBusDevice (index, name, error, MixerEngine::DeviceChange::Select))
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Couldn't open " + name,
                                                        error + "\nThe previous output selection is unchanged.");
            refreshDevice();
        });
    };

    if (isVirtual())
    {
        menu.addSectionHeader ("Virtual cable (recommended): then pick its other end as the mic in Discord or OBS");
        if (cables.isEmpty())
            menu.addItem ("No virtual cable found. Install one (for example VB-Audio Virtual Cable), then open this menu again.",
                          false, false, nullptr);
        for (const auto& name : cables)
            addDevice (menu, name);

        menu.addSectionHeader ("Other Windows outputs");
        if (physical.isEmpty())
            menu.addItem ("No other output devices found", false, false, nullptr);
        for (const auto& name : physical)
            addDevice (menu, name);
    }
    else
    {
        menu.addSectionHeader ("Windows output device");
        if (physical.isEmpty())
            menu.addItem ("No output devices found", false, false, nullptr);
        for (const auto& name : physical)
            addDevice (menu, name);

        if (! cables.isEmpty())
        {
            menu.addSectionHeader ("Virtual cables (usually for B buses)");
            for (const auto& name : cables)
                addDevice (menu, name);
        }
    }

    if (current == BusTarget::Device && ! isVirtualCable (bus.deviceName))
    {
        menu.addSeparator();
        menu.addItem ("Exclusive mode (other apps lose direct playback)", true, bus.exclusive, [this]
        {
            const bool on = ! bus.exclusive;
            if (! engine.setBusExclusive (index, on))
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Output mode unavailable",
                    bus.deviceName + (bus.sink == nullptr ? " is disconnected. Check the device and sample rate."
                        : engine.isBusSinkExclusive (index) ? " is still in exclusive mode." : " is using shared audio."));
            refreshDevice();
        });
    }

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (targetButton).withMinimumWidth (260));
}

bool BusView::isVirtualCable (const juce::String& deviceName)
{
    return isVirtualCableDeviceName (deviceName);
}

void BusView::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    Theme::drawFaceplate (g, getLocalBounds().toFloat());
    if (isFolded())
    {
        g.setColour (t.line);
        for (const int y : dividerYs)
            g.fillRect (1, y, juce::jmax (0, getWidth() - 2), 1);
        return;
    }

    const bool procActive = bus.fx.eqOn.load() || bus.fx.compOn.load() || padButton.getToggleState();
    const bool insActive  = bus.inserts.getNumPlugins() > 0;
    const bool limActive  = limiting || limiterReductionDb > 0.1f || bus.tpLimitOn.load();
    const bool loudActive = bus.normOn.load();

    // The ID tells same-kind buses apart at the top of the column (the name plate is at the bottom).
    Theme::drawLegend (g, engine.getBusId (index) + juce::String (juce::CharPointer_UTF8 (" \xc2\xb7 ")) + (isVirtual() ? "Virtual out" : "Output"),
                       outputLegend, juce::Justification::centred);
    const auto legend = [&] (const char* name, juce::Rectangle<int> area, SectionBit sec, bool active)
    {
        if (! area.isEmpty())   // empty = hidden in "Show on this bus"
            Theme::drawCollapsibleLegend (g, name, area, isSectionCollapsed (sec), hoveredSection == sec, active);
    };
    legend ("Processing", processLegend,  SecProcessing, procActive);
    legend ("Insert",     insertsLegend,  SecInserts,    insActive);
    legend ("Analyser",   spectrumLegend, SecAnalyser,   false);
    if (! spectrumLegend.isEmpty() && ! isSectionCollapsed (SecAnalyser) && lastCorrText.isNotEmpty() && spectrumLegend.getWidth() >= 86)
    {
        g.setFont (Theme::mono (9.0f));
        g.setColour (lastCorrVal < 0.0f ? t.mute : t.textFaint);
        g.drawText (lastCorrText, spectrumLegend.withTrimmedRight (2), juce::Justification::centredRight);
    }
    legend ("Limiter",    limiterLegend,  SecLimiter,    limActive);
    legend ("Loudness",   loudnessLegend, SecLoudness,   loudActive);

    if (! panLabelArea.isEmpty())
    {
        g.setFont (Theme::ui (9.0f, true));
        g.setColour (t.textFaint);
        g.drawText ("PAN", panLabelArea, juce::Justification::centredLeft);

        const int pm = panKnob.getMode();
        const double b = panKnob.getBalance(), l = panKnob.getLeft(), r = panKnob.getRight();
        const bool isDef = pm == ChannelStrip::PanBalance
                             ? (std::abs (b) < 0.5)
                             : (std::abs (l + 100.0) < 0.5 && std::abs (r - 100.0) < 0.5);
        auto fmt1 = [] (double v)
        {
            const int iv = juce::roundToInt (v);
            return iv == 0 ? juce::String ("0") : (iv < 0 ? "L" + juce::String (-iv) : "R" + juce::String (iv));
        };
        juce::String readout;
        if (pm == ChannelStrip::PanBalance)
            readout = fmt1 (b);
        else if (isDef)
            readout = "0";
        else if (std::abs (l - r) < 0.5)
            readout = std::abs (l) < 0.5 ? juce::String ("M") : fmt1 (l);
        else if (std::abs (l - 100.0) < 0.5 && std::abs (r + 100.0) < 0.5)
            readout = "X";
        else
            readout = fmt1 (l) + " " + fmt1 (r);

        g.setFont (Theme::mono (9.5f));
        g.setColour (isDef ? t.textFaint : t.text);
        g.drawText (readout, panValueArea, juce::Justification::centredLeft);
    }

    g.setColour (t.line);
    for (const int y : dividerYs)
        g.fillRect (1, y, juce::jmax (0, getWidth() - 2), 1);

    // LIMITER: gain reduction of the safety limiter (red while it is limiting hard) + clickable -1 dBTP badge.
    if (! isSectionCollapsed (SecLimiter) && ! grTrackArea.isEmpty())
    {
        g.setFont (Theme::ui (9.5f, true));
        g.setColour (limiting ? t.mute : t.textFaint);
        g.drawText (limiting ? "LIMIT" : "GR", grHeadArea.withRight (tpBadgeArea.getX()), juce::Justification::centredLeft);

        const bool tpOn = bus.tpLimitOn.load();
        const float tpCeil = bus.tpCeilingDb.load();
        const auto tpText = (std::abs (tpCeil - std::round (tpCeil)) < 0.05f
                                ? juce::String ((int) std::round (tpCeil))
                                : juce::String (tpCeil, 1)) + " dBTP";
        const auto bf = tpBadgeArea.toFloat().reduced (0.5f);
        g.setColour (tpOn ? t.accent : t.selBg);
        g.fillRoundedRectangle (bf, 2.5f);
        g.setColour (tpOn ? t.accentEdge : t.line);
        g.drawRoundedRectangle (bf, 2.5f, 1.0f);
        g.setFont (Theme::mono (8.5f));
        g.setColour (tpOn ? t.onAccent : t.textFaint);
        g.drawText (tpOn ? tpText : juce::String ("SAFE"), tpBadgeArea, juce::Justification::centred);

        g.setFont (Theme::mono (10.0f));
        g.setColour (limiterReductionDb > 0.05f ? t.text : t.textFaint);
        g.drawText (limiterReductionDb < 0.05f ? juce::String ("0.0") : "-" + juce::String (limiterReductionDb, 1),
                    grHeadArea.withLeft (tpBadgeArea.getRight()), juce::Justification::centredRight);

        auto bar = grTrackArea.toFloat();
        g.setColour (t.meterWell);
        g.fillRoundedRectangle (bar, 2.0f);
        const float frac = juce::jlimit (0.0f, 1.0f, limiterReductionDb / 12.0f);
        if (frac > 0.0f)
        {
            auto inner = bar.reduced (1.0f);
            g.setColour (limiting ? t.meterHigh : t.meterMid);
            g.fillRoundedRectangle (inner.withWidth (inner.getWidth() * frac), 1.5f);
        }
    }

    // LOUDNESS: short-term LUFS in a recessed readout.
    if (! isSectionCollapsed (SecLoudness) && ! loudnessValueArea.isEmpty())
    {
        auto box = loudnessValueArea.toFloat();
        g.setColour (t.selBg);
        g.fillRoundedRectangle (box, Theme::controlRadius);
        g.setColour (t.line);
        g.drawRoundedRectangle (box.reduced (0.5f), Theme::controlRadius, 1.0f);

        const double st = analysis->loudness.shortTerm();
        auto inner = loudnessValueArea.reduced (5, 0);
        g.setFont (Theme::ui (9.5f, true));
        g.setColour (t.textFaint);
        g.drawText ("LUFS", inner, juce::Justification::centredRight);
        g.setFont (Theme::mono (11.5f));
        g.setColour (std::isfinite (st) ? t.text : t.textFaint);
        g.drawText (std::isfinite (st) ? juce::String (st, 1) : juce::String ("--"),
                    inner.withTrimmedRight (26), juce::Justification::centredLeft);
    }

    g.setFont (Theme::ui (9.5f, true));
    g.setColour (t.textFaint);
    g.drawText (latencyText, latencyArea, juce::Justification::centred);
}

void BusView::layoutProcessingKeys (juce::Rectangle<int>& area, int keyH)
{
    const bool eq = showKey (Processor::Eq), comp = showKey (Processor::Comp);
    eqKey.setVisible (eq);
    compKey.setVisible (comp);
    if (! eq && ! comp) return;
    auto row = area.removeFromTop (keyH);
    if (eq && comp && isFolded() && row.getWidth() < 76)
    {
        // Two half-width keys truncate "Comp" on the narrowest folded buses.
        eqKey.setBounds (row);
        area.removeFromTop (3);
        compKey.setBounds (area.removeFromTop (keyH));
    }
    else if (eq && comp)
    {
        eqKey.setBounds (row.removeFromLeft ((row.getWidth() - 3) / 2));
        row.removeFromLeft (3);
        compKey.setBounds (row);
    }
    else
        (eq ? eqKey : compKey).setBounds (row);
}

void BusView::resized()
{
    const juce::ScopedValueSetter<bool> layoutGuard (inLayout, true);
    constexpr int pad = 5, legendH = 15, divH = 9;
    const int keyH = 19;
    const int minBayH = 178;
    auto r = getLocalBounds().reduced (pad, pad);
    dividerYs.clear();

    if (isFolded())
    {
        // Fold mode: the menu dots, the real fader and meter, the name plate and M key.
        for (auto* c : getChildren())
        {
            c->setBounds ({});
            if (c != &menuButton && c != &tape && c != &muteButton && c != &faderSection)
                c->setVisible (false);
        }
        outputLegend = panLabelArea = panValueArea = limiterLegend = grHeadArea = grTrackArea = tpBadgeArea = limiterSectionArea = loudnessLegend
            = loudnessValueArea = processLegend = insertsLegend = latencyArea = spectrumLegend = {};
        auto f = getLocalBounds().reduced (4, 4);
        menuButton.setBounds (f.removeFromTop (16).removeFromRight (18));
        f.removeFromTop (2);
        targetButton.setVisible (true);
        targetButton.setBounds (f.removeFromTop (22));
        if (! isHidden (HideProcessing) && hasKeys())
        {
            f.removeFromTop (4);
            dividerYs.push_back (f.getY());
            f.removeFromTop (5);
            layoutProcessingKeys (f, keyH);
            f.removeFromTop (4);
            dividerYs.push_back (f.getY());
            f.removeFromTop (5);
        }
        else
        {
            f.removeFromTop (4);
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
        r.removeFromTop (5);
    };

    // 1. OUTPUT (legend) + options, then the device this bus plays into.
    {
        auto row = r.removeFromTop (16);
        menuButton.setBounds (row.removeFromRight (18));
        outputLegend = row.withTrimmedLeft (18);
    }
    r.removeFromTop (2);
    targetButton.setVisible (true);
    targetButton.setBounds (r.removeFromTop (22));
    r.removeFromTop (4);
    {
        auto panRow = r.removeFromTop (30);
        panKnob.setVisible (true);
        panKnob.setBounds (panRow.removeFromLeft (30));
        panRow.removeFromLeft (6);
        panLabelArea = panRow.removeFromTop (12);
        panValueArea = panRow;
    }
    addDivider();

    // Parts switched off in "Show on this bus" take no space, header and divider included.
    // A divider goes between two shown sections (the one after OUTPUT is already there).
    bool needDivider = false;
    const auto beginSection = [&] { if (needDivider) addDivider(); needDivider = true; };
    const bool showPad = showPadButton();
    const bool hideProc = isHidden (HideProcessing) || (! hasKeys() && ! showPad);
    const bool hideInserts = isHidden (HideInserts), hideAnalyser = isHidden (HideAnalyser),
               hideLimiter = isHidden (HideLimiter), hideLoudness = isHidden (HideLoudness);

    // 2. PROCESSING: EQ / Comp keys, plus Voice pad below them.
    const bool showProc = ! hideProc && ! isSectionCollapsed (SecProcessing);
    if (! showProc)
    {
        eqKey.setVisible (false);
        compKey.setVisible (false);
    }
    padButton.setVisible (showProc && showPad);
    processLegend = {};
    if (! hideProc)
    {
        beginSection();
        processLegend = r.removeFromTop (legendH);
    }
    if (showProc)
    {
        r.removeFromTop (2);
        layoutProcessingKeys (r, keyH);
        if (showPad)
        {
            if (hasKeys()) r.removeFromTop (3);
            padButton.setBounds (r.removeFromTop (keyH));
        }
    }

    const bool showInserts  = ! hideInserts  && ! isSectionCollapsed (SecInserts);
    const bool showAnalyser = ! hideAnalyser && ! isSectionCollapsed (SecAnalyser);
    const bool showLimiter  = ! hideLimiter  && ! isSectionCollapsed (SecLimiter);
    const bool showLoudness = ! hideLoudness && ! isSectionCollapsed (SecLoudness);
    const bool hasNormGain  = bus.normOn.load();

    // 3. INSERT: exact height for visible rows (1..6), leaving zero empty gap below it.
    insertsLegend = {};
    inserts.setVisible (showInserts);
    if (! hideInserts)
    {
        beginSection();
        insertsLegend = r.removeFromTop (legendH);
    }
    if (showInserts)
    {
        const int plotBody = showAnalyser ? (2 + 60) : 0;
        const int limBody  = showLimiter  ? (2 + 14 + 2 + 6) : 0;
        const int loudBody = showLoudness ? (2 + 20 + 3 + 20 + (hasNormGain ? 2 + 11 : 0)) : 0;
        const int belowNeed = (hideAnalyser ? 0 : divH + legendH + plotBody)
                            + (hideLimiter  ? 0 : divH + legendH + limBody)
                            + (hideLoudness ? 0 : divH + legendH + loudBody)
                            + 11 + minBayH;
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

    // 4. ANALYSER
    spectrumLegend = {};
    if (! hideAnalyser)
    {
        beginSection();
        spectrumLegend = r.removeFromTop (legendH);
    }
    if (showAnalyser)
    {
        const int plotH = 60;
        r.removeFromTop (2);
        spectrum.setVisible (true);
        spectrum.setBounds (r.removeFromTop (plotH));
    }
    else
    {
        spectrum.setVisible (false);
        spectrum.setBounds ({});
    }

    // 5. LIMITER
    limiterLegend = {};
    if (! hideLimiter)
    {
        beginSection();
        limiterLegend = r.removeFromTop (legendH);
    }
    if (showLimiter)
    {
        r.removeFromTop (2);
        grHeadArea = r.removeFromTop (14);
        tpBadgeArea = grHeadArea.withSizeKeepingCentre (juce::jmin (44, juce::jmax (34, grHeadArea.getWidth() - 48)), 13);
        r.removeFromTop (2);
        grTrackArea = r.removeFromTop (6);
        limiterSectionArea = limiterLegend.getUnion (grTrackArea);
    }
    else
    {
        grHeadArea = tpBadgeArea = grTrackArea = {};
        limiterSectionArea = limiterLegend;
    }

    // 6. LOUDNESS
    loudnessLegend = {};
    if (! hideLoudness)
    {
        beginSection();
        loudnessLegend = r.removeFromTop (legendH);
    }
    normCombo.setVisible (showLoudness);
    normGainLabel.setVisible (showLoudness && hasNormGain);
    if (showLoudness)
    {
        r.removeFromTop (2);
        loudnessValueArea = r.removeFromTop (20);
        r.removeFromTop (3);
        normCombo.setBounds (r.removeFromTop (20));
        if (hasNormGain)
        {
            r.removeFromTop (2);
            normGainLabel.setBounds (r.removeFromTop (11));
        }
        else
        {
            normGainLabel.setBounds ({});
        }
    }
    else
    {
        loudnessValueArea = {};
    }

    // 7. Fader-bay divider + Fader bay taking all remaining height down to the bus bottom.
    r.removeFromTop (5);
    dividerYs.push_back (r.getY());
    r.removeFromTop (6);

    tape.setBounds (r.removeFromBottom (22));
    latencyArea = isHidden (HideLatency) ? juce::Rectangle<int>() : r.removeFromBottom (13);
    auto keys = r.removeFromBottom (keyH);
    const bool showMon = ! isHidden (HideMon);
    monButton.setVisible (showMon);
    if (showMon)
    {
        const int w = (keys.getWidth() - 3) / 2;
        muteButton.setBounds (keys.removeFromLeft (w));
        keys.removeFromLeft (3);
        monButton.setBounds (keys);
    }
    else
    {
        muteButton.setBounds (keys);
    }
    r.removeFromBottom (3);
    faderSection.setBounds (r);
}
